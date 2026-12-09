#include "ReplayPacks.h"

#include "ReplayWorldExport.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <set>
#include <string_view>
#include <system_error>

namespace rpacks {
    namespace fs = std::filesystem;

    namespace {
        struct Known {
            const char* name;  // set name
            const char* token; // text (lower case) in the manifest of the behaviour pack that identifies the source world
        };
        constexpr Known kKnown[] = { { "hive", "geo.hivebedrock" } };
        // Bump when the import changes what ends up in a set (a set of an older format is imported again).
        //   2: float entity defaults rewritten, 3: float ranges as well (see fixFloatProperties)
        constexpr int kSetFormat = 3;

        std::string readText(fs::path const& p, size_t maxBytes = size_t(64) << 20) {
            std::ifstream f(p, std::ios::binary);
            if (!f) return {};
            std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
            if (s.size() > maxBytes) s.resize(maxBytes);
            return s;
        }

        std::wstring envVar(const wchar_t* name) {
            wchar_t* raw = nullptr;
            size_t len = 0;
            std::wstring out;
            if (_wdupenv_s(&raw, &len, name) == 0 && raw) out = raw;
            std::free(raw);
            return out;
        }

        std::string lower(std::string s) {
            for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        bool writeText(fs::path const& p, std::string const& s) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write(s.data(), static_cast<std::streamsize>(s.size()));
            return static_cast<bool>(f);
        }

        /// The first "uuid" of a pack manifest is the one of its header.
        std::string headerUuid(std::string const& manifest) {
            size_t p = manifest.find("\"uuid\"");
            if (p == std::string::npos) return {};
            p = manifest.find('"', p + 6);
            if (p == std::string::npos) return {};
            const size_t e = manifest.find('"', p + 1);
            if (e == std::string::npos) return {};
            return lower(manifest.substr(p + 1, e - p - 1));
        }

        /// The value of the first "identifier" of a definition file ("hive:anchor").
        std::string identifierOf(std::string const& json) {
            size_t p = json.find("\"identifier\"");
            if (p == std::string::npos) return {};
            p = json.find('"', p + 12);
            if (p == std::string::npos) return {};
            const size_t e = json.find('"', p + 1);
            if (e == std::string::npos || e - p > 200) return {};
            return json.substr(p + 1, e - p - 1);
        }

        /// Namespaces of every block / item / entity a behaviour pack defines, and its block names.
        void scanDefinitions(fs::path const& bp, std::set<std::string>& namespaces, std::set<std::string>& blocks) {
            for (const char* kind : { "blocks", "items", "entities" }) {
                std::error_code ec;
                for (fs::recursive_directory_iterator it(bp / kind, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                     it.increment(ec)) {
                    std::error_code e2;
                    if (!it->is_regular_file(e2) || it->path().extension() != ".json") continue;
                    const std::string id = identifierOf(readText(it->path(), size_t(4) << 20));
                    const size_t colon = id.find(':');
                    if (colon == std::string::npos || colon == 0) continue;
                    const std::string ns = id.substr(0, colon);
                    if (ns == "minecraft") continue;
                    namespaces.insert(ns);
                    if (std::string_view(kind) == "blocks") blocks.insert(id);
                }
            }
        }

        bool isDigit(char c) { return c >= '0' && c <= '9'; }

        /// Appends ".0" to every integer literal in s[from, to); returns how many were changed. Literals that already have a
        /// fraction or an exponent are left alone.
        int floatify(std::string& s, size_t from, size_t to) {
            int n = 0;
            size_t i = from;
            while (i < to && i < s.size()) {
                const char c = s[i];
                const bool signedNumber = (c == '-' || c == '+') && i + 1 < to && isDigit(s[i + 1]);
                if (!isDigit(c) && !signedNumber) {
                    ++i;
                    continue;
                }
                if (signedNumber) ++i;
                while (i < s.size() && isDigit(s[i])) ++i;
                if (i < s.size() && (s[i] == '.' || s[i] == 'e' || s[i] == 'E')) { // already a real number
                    ++i;
                    while (i < s.size() && (isDigit(s[i]) || s[i] == '.' || s[i] == 'e' || s[i] == 'E' || s[i] == '-' || s[i] == '+')) ++i;
                } else {
                    s.insert(i, ".0");
                    i += 2;
                    to += 2;
                    ++n;
                }
            }
            return n;
        }

        /// Newer versions of the game refuse integer literals where an entity property of type "float" wants real numbers:
        /// "default": 0 and "range": [0, 1] give "Error loading property", and the game then reports that a behaviour pack
        /// failed to load. Rewrites them as 0.0 / [0.0, 1.0]. Only an object that has "type": "float" is touched.
        std::string fixFloatProperties(std::string const& text, int& fixes) {
            std::string out;
            out.reserve(text.size() + 16);
            size_t pos = 0;
            for (;;) {
                const size_t t = text.find("\"float\"", pos);
                if (t == std::string::npos) break;
                size_t open = text.rfind('{', t);
                const size_t close = text.find('}', t);
                if (open == std::string::npos || close == std::string::npos) break;
                if (open < pos) open = pos;
                out.append(text, pos, open - pos);
                std::string obj = text.substr(open, close + 1 - open);
                // "default": <number>
                if (const size_t d = obj.find("\"default\""); d != std::string::npos) {
                    size_t p = obj.find(':', d + 9);
                    if (p != std::string::npos) {
                        ++p;
                        while (p < obj.size() && (obj[p] == ' ' || obj[p] == '\t' || obj[p] == '\r' || obj[p] == '\n')) ++p;
                        size_t q = p;
                        while (q < obj.size() && (isDigit(obj[q]) || obj[q] == '-' || obj[q] == '+' || obj[q] == '.' || obj[q] == 'e' || obj[q] == 'E')) ++q;
                        fixes += floatify(obj, p, q);
                    }
                }
                // "range": [ <number>, <number> ]
                if (const size_t r = obj.find("\"range\""); r != std::string::npos) {
                    const size_t lb = obj.find('[', r);
                    const size_t rb = lb == std::string::npos ? lb : obj.find(']', lb);
                    if (lb != std::string::npos && rb != std::string::npos) fixes += floatify(obj, lb + 1, rb);
                }
                out += obj;
                pos = close + 1;
            }
            out.append(text, pos, std::string::npos);
            return out;
        }

        /// Fixes the entity definitions of a behaviour pack in place; returns how many numbers were rewritten.
        int sanitizeBehaviorPack(fs::path const& bp) {
            int total = 0;
            std::error_code ec;
            for (fs::recursive_directory_iterator it(bp / "entities", fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
                 it.increment(ec)) {
                std::error_code e2;
                if (!it->is_regular_file(e2) || it->path().extension() != ".json") continue;
                const std::string text = readText(it->path(), size_t(4) << 20);
                int fixes = 0;
                const std::string fixed = fixFloatProperties(text, fixes);
                if (fixes > 0 && writeText(it->path(), fixed)) total += fixes;
            }
            return total;
        }

        std::string importOne(const char* name, fs::path const& world, fs::path const& lib) {
            std::error_code ec;
            const fs::path tmp = lib / (std::string(name) + ".tmp");
            const fs::path dst = lib / name;
            fs::remove_all(tmp, ec);
            fs::create_directories(tmp, ec);
            if (ec) return std::string("pack set '") + name + "': cannot create " + tmp.string();

            bool ok = true;
            int packs = 0;
            for (const char* kind : { "resource_packs", "behavior_packs" }) {
                const std::string listName = std::string("world_") + kind + ".json";
                const std::string list = lower(readText(world / listName, size_t(4) << 20));
                for (fs::directory_iterator it(world / kind, ec), end; !ec && it != end; it.increment(ec)) {
                    std::error_code e2;
                    if (!it->is_directory(e2)) continue;
                    // only the packs the world really uses (its lists), not everything that happens to lie in the folder
                    const std::string uuid = headerUuid(readText(it->path() / "manifest.json", size_t(1) << 20));
                    if (uuid.empty() || list.find(uuid) == std::string::npos) continue;
                    if (replayexport::copyFolderTree(it->path(), tmp / kind / it->path().filename())) ++packs;
                    else ok = false;
                }
                ec.clear();
                fs::copy_file(world / listName, tmp / listName, fs::copy_options::overwrite_existing, ec);
                ec.clear();
            }
            if (!ok || packs == 0) {
                fs::remove_all(tmp, ec);
                return std::string("pack set '") + name + "': could not copy the packs of " + world.string();
            }

            std::set<std::string> namespaces, blocks;
            int fixes = 0;
            for (fs::directory_iterator it(tmp / "behavior_packs", ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code e2;
                if (!it->is_directory(e2)) continue;
                fixes += sanitizeBehaviorPack(it->path());
                scanDefinitions(it->path(), namespaces, blocks);
            }
            ec.clear();
            std::string blockText;
            for (auto const& b : blocks) blockText += b + "\n";
            writeText(tmp / "blocks.txt", blockText);

            const bool hasBehavior = fs::is_directory(tmp / "behavior_packs", ec) && !fs::is_empty(tmp / "behavior_packs", ec);
            std::string info = std::string("name=") + name + "\n";
            info += "format=" + std::to_string(kSetFormat) + "\n";
            info += "source=" + world.filename().string() + "\n";
            info += "fixes=" + std::to_string(fixes) + "\n";
            info += "stamp=" + std::to_string(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count()) + "\n";
            info += "packs=" + std::to_string(packs) + "\n";
            info += "blocks=" + std::to_string(blocks.size()) + "\n";
            for (auto const& n : namespaces) info += "namespace=" + n + "\n";
            if (hasBehavior) { // custom blocks / items of a behaviour pack are experimental features of the world
                info += "experiment=data_driven_items\n";
                info += "experiment=upcoming_creator_features\n";
            }
            if (!writeText(tmp / "set.txt", info)) {
                fs::remove_all(tmp, ec);
                return std::string("pack set '") + name + "': cannot write set.txt";
            }
            fs::remove_all(dst, ec);
            fs::rename(tmp, dst, ec);
            if (ec) return std::string("pack set '") + name + "': cannot move the set into place: " + ec.message();
            return std::string("pack set '") + name + "' imported: " + std::to_string(packs) + " packs, " + std::to_string(blocks.size()) +
                   " blocks, " + std::to_string(fixes) + " float literals fixed";
        }
    } // namespace

    std::vector<Set> scan() {
        std::vector<Set> out;
        std::error_code ec;
        const fs::path lib = replayexport::packLibraryDir();
        if (lib.empty()) return out;
        for (fs::directory_iterator it(lib, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (!it->is_directory(e2)) continue;
            const std::string text = readText(it->path() / "set.txt", size_t(1) << 20);
            if (text.empty()) continue;
            Set s;
            s.name = it->path().filename().string();
            s.dir = it->path();
            size_t pos = 0;
            while (pos < text.size()) {
                size_t eol = text.find('\n', pos);
                if (eol == std::string::npos) eol = text.size();
                std::string line = text.substr(pos, eol - pos);
                pos = eol + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                const size_t eq = line.find('=');
                if (eq == std::string::npos) continue;
                const std::string key = line.substr(0, eq), val = line.substr(eq + 1);
                if (key == "namespace" && !val.empty()) s.namespaces.push_back(val);
                else if (key == "blocks") s.blocks = std::atoi(val.c_str());
                else if (key == "packs") s.packs = std::atoi(val.c_str());
                else if (key == "format") s.format = std::atoi(val.c_str());
            }
            out.push_back(std::move(s));
        }
        return out;
    }

    std::vector<fs::path> allWorldsDirs() {
        std::vector<fs::path> out;
        std::error_code ec;
        auto add = [&](fs::path const& p) {
            std::error_code e;
            if (fs::is_directory(p, e)) out.push_back(p);
        };
        const std::wstring appData = envVar(L"APPDATA");
        if (!appData.empty()) {
            const fs::path mc = fs::path(appData) / L"Minecraft Bedrock";
            for (fs::directory_iterator it(mc / L"Users", ec), end; !ec && it != end; it.increment(ec)) {
                add(it->path() / L"games" / L"com.mojang" / L"minecraftWorlds");
            }
            ec.clear();
            add(mc / L"games" / L"com.mojang" / L"minecraftWorlds");
        }
        const std::wstring local = envVar(L"LOCALAPPDATA");
        if (!local.empty()) {
            add(fs::path(local) / L"Packages" / L"Microsoft.MinecraftUWP_8wekyb3d8bbwe" / L"LocalState" / L"games" / L"com.mojang" /
                L"minecraftWorlds");
        }
        return out;
    }

    std::string importFromWorlds(std::vector<fs::path> const& roots) {
        std::error_code ec;
        const fs::path lib = replayexport::packLibraryDir();
        if (lib.empty() || roots.empty()) return {};
        const auto have = scan();
        for (auto const& k : kKnown) {
            if (std::any_of(have.begin(), have.end(), [&](Set const& s) { return s.name == k.name && s.format >= kSetFormat; })) continue;
            fs::path best;
            fs::file_time_type bestTime {};
            bool found = false;
            for (auto const& root : roots) {
                for (fs::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
                    std::error_code e2;
                    if (!it->is_directory(e2) || replayexport::isReplayWorld(it->path())) continue; // never our own replay world
                    bool hit = false;
                    for (fs::directory_iterator pit(it->path() / "behavior_packs", e2), pend; !e2 && pit != pend; pit.increment(e2)) {
                        if (lower(readText(pit->path() / "manifest.json", size_t(1) << 20)).find(k.token) != std::string::npos) {
                            hit = true;
                            break;
                        }
                    }
                    if (!hit) continue;
                    std::error_code e3;
                    const auto t = fs::last_write_time(it->path() / "level.dat", e3);
                    if (!found || (!e3 && t > bestTime)) {
                        found = true;
                        best = it->path();
                        bestTime = e3 ? fs::file_time_type {} : t;
                    }
                }
                ec.clear();
            }
            if (found) {
                fs::create_directories(lib, ec);
                return importOne(k.name, best, lib);
            }
        }
        return {};
    }

    std::string detect(const char* data, size_t n) {
        const std::string_view hay(data, n);
        for (auto const& s : scan()) {
            size_t hits = 0;
            for (auto const& ns : s.namespaces) {
                const std::string needle = ns + ":";
                size_t pos = 0;
                while (hits < 3 && (pos = hay.find(needle, pos)) != std::string_view::npos) {
                    const unsigned char before = pos > 0 ? static_cast<unsigned char>(hay[pos - 1]) : 0;
                    if (!(std::isalnum(before) || before == '_')) ++hits; // "archive:" is not "hive:"
                    pos += needle.size();
                }
                if (hits >= 3) return s.name;
            }
        }
        return {};
    }

    std::unordered_set<std::string> loadBlocks(std::string const& name) {
        std::unordered_set<std::string> out;
        const fs::path lib = replayexport::packLibraryDir();
        if (lib.empty() || name.empty() || name.find_first_of("/\\:.") != std::string::npos) return out;
        const std::string text = readText(lib / name / "blocks.txt", size_t(16) << 20);
        size_t pos = 0;
        while (pos < text.size()) {
            size_t eol = text.find('\n', pos);
            if (eol == std::string::npos) eol = text.size();
            std::string line = text.substr(pos, eol - pos);
            pos = eol + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) out.insert(std::move(line));
        }
        return out;
    }

} // namespace rpacks
