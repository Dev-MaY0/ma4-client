#include "IosWorldAssets.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <regex>
#include <set>
#include <thread>
#include <unordered_map>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <nlohmann/json.hpp>

namespace ios {

    namespace fs = std::filesystem;
    using Microsoft::WRL::ComPtr;

    // ======================================================================================== classification
    namespace {

        bool has(std::string const& s, char const* token) { return s.find(token) != std::string::npos; }

        bool endsWith(std::string const& s, char const* suffix) {
            const size_t n = std::strlen(suffix);
            return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
        }

        bool startsWith(std::string const& s, char const* prefix) {
            const size_t n = std::strlen(prefix);
            return s.size() >= n && s.compare(0, n, prefix) == 0;
        }

        template <size_t N>
        bool oneOf(std::string const& s, char const* const (&list)[N]) {
            for (auto const* item : list) {
                if (s == item) return true;
            }
            return false;
        }

        template <size_t N>
        bool anyToken(std::string const& s, char const* const (&list)[N]) {
            for (auto const* item : list) {
                if (has(s, item)) return true;
            }
            return false;
        }

        constexpr char const* kNone[] = { "air", "cave_air", "void_air", "barrier", "light_block", "structure_void", "structure_block", "moving_block",
                                          "bubble_column", "border_block", "allow", "deny", "jigsaw", "command_block",
                                          "invisible_bedrock", "info_update", "info_update2", "reserved6", "unknown", "client_request_placeholder_block" };
        constexpr char const* kNoneTokens[] = { "_sign", "sign_", "banner", "_button", "lever", "ladder", "tripwire", "item_frame", "_head", "_skull",
                                                "_hanging_sign" };
        constexpr char const* kCrossExact[] = { "short_grass", "tall_grass", "tallgrass", "fern", "large_fern", "deadbush", "dead_bush", "seagrass",
                                                "tall_seagrass", "sugar_cane", "reeds", "kelp", "web", "cobweb", "fire", "soul_fire", "vine", "glow_lichen",
                                                "sculk_vein", "hanging_roots", "spore_blossom", "nether_sprouts", "crimson_roots", "warped_roots",
                                                "crimson_fungus", "warped_fungus", "brown_mushroom", "red_mushroom", "sweet_berry_bush", "wheat",
                                                "carrots", "potatoes", "beetroot", "pumpkin_stem", "melon_stem", "nether_wart", "cave_vines",
                                                "twisting_vines", "weeping_vines", "pitcher_plant", "pitcher_crop", "torchflower", "torchflower_crop",
                                                "bush", "firefly_bush", "cactus_flower", "double_plant", "yellow_flower", "red_flower", "small_dripleaf_block",
                                                "mangrove_propagule", "bamboo_sapling", "sea_pickle", "kelp_plant", "unknown_plant", "sweet_berry",
                                                "oak_sapling" };
        constexpr char const* kCrossTokens[] = { "sapling", "dandelion", "poppy", "orchid", "allium", "bluet", "tulip", "oxeye", "cornflower",
                                                 "lily_of_the_valley", "rose_bush", "peony", "lilac", "sunflower", "coral_fan", "propagule", "eyeblossom",
                                                 "wither_rose", "cave_vines", "_crop" };
        constexpr char const* kFlatTokens[] = { "carpet", "snow_layer", "pressure_plate", "rail", "waterlily", "lily_pad", "pink_petals", "leaf_litter",
                                                "wildflowers", "redstone_wire", "trapdoor", "frogspawn" };
        constexpr char const* kTorchTokens[] = { "torch", "lantern", "candle", "flower_pot" };
        constexpr char const* kPostTokens[] = { "glass_pane", "iron_bars", "_bars", "chain", "bamboo", "end_rod", "lightning_rod", "_fence", "fence_gate",
                                                "_pane" };
        constexpr char const* kEmissiveTokens[] = { "lava", "glowstone", "sea_lantern", "shroomlight", "froglight", "lit_", "magma", "beacon", "torch",
                                                    "lantern", "fire", "jack_o_lantern", "redstone_lamp", "end_rod" };
        constexpr char const* kGrassTint[] = { "grass_block", "short_grass", "tall_grass", "tallgrass", "fern", "sugar_cane", "reeds", "vine", "grass" };

        uint32_t packRgb(uint8_t const rgb[3]) { return 0xFF000000u | (uint32_t(rgb[0]) << 16) | (uint32_t(rgb[1]) << 8) | uint32_t(rgb[2]); }
    } // namespace

    WMaterial classifyWorldBlock(ReplayWorldBlock const& block) {
        WMaterial m;
        m.flat = packRgb(block.rgb);
        std::string n = block.name;
        for (auto& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (startsWith(n, "minecraft:")) n.erase(0, 10);

        if (block.kind == 0 || oneOf(n, kNone) || anyToken(n, kNoneTokens)) {
            m.shape = WShape::None;
            return m;
        }
        if (block.kind == 2 || n == "water" || n == "flowing_water" || n == "lava" || n == "flowing_lava") {
            m.shape = WShape::Liquid;
            if (has(n, "lava")) {
                m.cls = WClass::Emissive;
            } else {
                m.cls = WClass::Translucent;
                m.tint = 3;
                m.alpha = 0.66f;
            }
            return m;
        }

        // leaves: cut-out textures, tinted by the biome (a fixed plains colour here)
        if (has(n, "leaves") && !has(n, "litter")) {
            m.cls = WClass::Cutout;
            if (startsWith(n, "spruce")) m.tint = 4;
            else if (startsWith(n, "birch")) m.tint = 5;
            else if (!has(n, "cherry") && !has(n, "azalea") && !has(n, "pale")) m.tint = 2;
            return m;
        }

        if (oneOf(n, kCrossExact) || (anyToken(n, kCrossTokens) && !has(n, "flowering") && !has(n, "pot") && !has(n, "block"))) {
            m.shape = WShape::Cross;
            m.cls = WClass::Cutout;
            if (anyToken(n, kGrassTint) && !has(n, "block") && !has(n, "path")) m.tint = 1;
            if (n == "fire" || n == "soul_fire") m.cls = WClass::Emissive;
            return m;
        }

        if (anyToken(n, kFlatTokens)) {
            m.shape = WShape::Flat;
            if (has(n, "waterlily") || has(n, "lily_pad")) m.tint = 2;
            return m;
        }
        if (endsWith(n, "_slab") || n == "stone_slab" || has(n, "_slab") || has(n, "slab_")) {
            if (!has(n, "double")) {
                m.shape = WShape::Slab;
                return m;
            }
        }
        if (n == "cactus") {
            m.shape = WShape::Cactus;
            return m;
        }
        if (has(n, "_wall") && !has(n, "sign") && !has(n, "banner")) {
            m.shape = WShape::Wall;
            return m;
        }
        if (anyToken(n, kTorchTokens)) {
            m.shape = WShape::Torch;
            if (anyToken(n, kEmissiveTokens)) m.cls = WClass::Emissive;
            return m;
        }
        if (anyToken(n, kPostTokens) && !has(n, "command")) {
            m.shape = WShape::Post;
            if (has(n, "glass") || has(n, "bars")) m.cls = WClass::Cutout;
            return m;
        }

        // transparent full blocks
        if (has(n, "glass")) {
            m.cls = WClass::Translucent;
            m.alpha = has(n, "tinted") ? 0.9f : (has(n, "stained") || has(n, "glass_") ? 0.62f : 0.f);
            return m;
        }
        if (n == "ice" || n == "frosted_ice") {
            m.cls = WClass::Translucent;
            m.alpha = 0.74f;
            return m;
        }
        if (has(n, "slime") || has(n, "honey")) {
            m.cls = WClass::Translucent;
            m.alpha = 0.8f;
            return m;
        }
        if (anyToken(n, kEmissiveTokens)) m.cls = WClass::Emissive;
        if (anyToken(n, kGrassTint) && (n == "grass_block" || n == "grass")) m.tint = 1;
        return m;
    }

    // ======================================================================================== folders
    fs::path findPacksDir() {
        std::error_code ec;
        wchar_t env[1024] = {};
        if (GetEnvironmentVariableW(L"MA4_PACKS", env, 1024) > 0 && fs::is_directory(env, ec)) return env;

        wchar_t exe[1024] = {};
        if (GetModuleFileNameW(nullptr, exe, 1024) > 0) {
            fs::path p = fs::path(exe).parent_path() / L"data" / L"resource_packs";
            if (fs::is_directory(p, ec)) return p;
        }
        for (wchar_t d = L'C'; d <= L'Z'; ++d) {
            fs::path p = fs::path(std::wstring(1, d) + L":\\XboxGames\\Minecraft for Windows\\Content\\data\\resource_packs");
            if (fs::is_directory(p, ec)) return p;
        }
        return {};
    }

    // ======================================================================================== pack index
    namespace {

        struct Blob {
            fs::path file;
            uint64_t offset = 0; // absolute
            uint32_t size = 0;
            bool tga = false;
            bool inArchive = true;
        };

        std::string lower(std::string s) {
            for (auto& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            return s;
        }

        // blocks.json / terrain_texture.json carry // comments and trailing commas
        std::string cleanJson(std::string const& in) {
            std::string out;
            out.reserve(in.size());
            size_t i = 0;
            if (in.size() >= 3 && static_cast<unsigned char>(in[0]) == 0xEF && static_cast<unsigned char>(in[1]) == 0xBB &&
                static_cast<unsigned char>(in[2]) == 0xBF) {
                i = 3;
            }
            bool inString = false;
            for (; i < in.size(); ++i) {
                const char c = in[i];
                if (inString) {
                    out.push_back(c);
                    if (c == '\\' && i + 1 < in.size()) {
                        out.push_back(in[++i]);
                    } else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == '"') {
                    inString = true;
                    out.push_back(c);
                } else if (c == '/' && i + 1 < in.size() && in[i + 1] == '/') {
                    while (i < in.size() && in[i] != '\n') ++i;
                    if (i < in.size()) out.push_back('\n');
                } else if (c == '/' && i + 1 < in.size() && in[i + 1] == '*') {
                    i += 2;
                    while (i + 1 < in.size() && !(in[i] == '*' && in[i + 1] == '/')) ++i;
                    ++i;
                } else {
                    out.push_back(c);
                }
            }
            // trailing commas: a comma whose next significant character closes the object / array
            std::string fixed;
            fixed.reserve(out.size());
            inString = false;
            for (size_t k = 0; k < out.size(); ++k) {
                const char c = out[k];
                if (inString) {
                    fixed.push_back(c);
                    if (c == '\\' && k + 1 < out.size()) {
                        fixed.push_back(out[++k]);
                    } else if (c == '"') {
                        inString = false;
                    }
                    continue;
                }
                if (c == '"') {
                    inString = true;
                    fixed.push_back(c);
                } else if (c == ',') {
                    size_t j = k + 1;
                    while (j < out.size() && std::isspace(static_cast<unsigned char>(out[j]))) ++j;
                    if (j < out.size() && (out[j] == '}' || out[j] == ']')) continue; // drop it
                    fixed.push_back(c);
                } else {
                    fixed.push_back(c);
                }
            }
            return fixed;
        }

        bool readFile(fs::path const& p, std::string& out) {
            std::ifstream in(p, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const auto size = static_cast<size_t>(in.tellg());
            if (size > 64u * 1024u * 1024u) return false;
            out.resize(size);
            in.seekg(0);
            in.read(out.data(), static_cast<std::streamsize>(size));
            return in.good() || in.eof();
        }

        nlohmann::json loadJson(fs::path const& p) {
            std::string text;
            if (!readFile(p, text)) return nullptr;
            return nlohmann::json::parse(cleanJson(text), nullptr, false);
        }

        void indexBrarchive(fs::path const& file, std::unordered_map<std::string, Blob>& blobs) {
            std::ifstream in(file, std::ios::binary);
            if (!in) return;
            uint8_t head[16];
            in.read(reinterpret_cast<char*>(head), 16);
            if (!in || std::memcmp(head, "\x31\xF0\x83\xEF", 0) != 0) {
                // the magic is not checked: the layout (count at byte 8) is what identifies the container
            }
            uint32_t count = 0;
            std::memcpy(&count, head + 8, 4);
            if (count == 0 || count > 200000u) return;
            std::vector<uint8_t> index(static_cast<size_t>(count) * 256u);
            in.read(reinterpret_cast<char*>(index.data()), static_cast<std::streamsize>(index.size()));
            if (!in) return;
            const uint64_t base = 16ull + static_cast<uint64_t>(count) * 256ull;
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* e = index.data() + static_cast<size_t>(i) * 256u;
                const size_t n = std::min<size_t>(e[0], 247u);
                std::string name = lower(std::string(reinterpret_cast<const char*>(e + 1), n));
                uint32_t off = 0, size = 0;
                std::memcpy(&off, e + 248, 4);
                std::memcpy(&size, e + 252, 4);
                bool tga = false;
                if (endsWith(name, ".png")) {
                    name.resize(name.size() - 4);
                } else if (endsWith(name, ".tga")) {
                    name.resize(name.size() - 4);
                    tga = true;
                } else {
                    continue;
                }
                if (endsWith(name, "_mers") || endsWith(name, "_normal") || endsWith(name, "_heightmap")) continue;
                auto found = blobs.find(name);
                if (found != blobs.end() && tga && !found->second.tga) continue; // keep the PNG
                blobs[name] = Blob { file, base + off, size, tga, true };
            }
        }

        struct Index {
            std::unordered_map<std::string, Blob> blobs;               // "grass_top", "deepslate/deepslate"
            std::unordered_map<std::string, nlohmann::json> blocks;    // blocks.json entries
            std::unordered_map<std::string, std::string> terrain;      // terrain_texture key -> texture path stem
            int packs = 0;
        };

        std::array<int, 3> packVersion(std::string const& dir, bool& ok) {
            ok = false;
            std::smatch m;
            if (dir == "vanilla") {
                ok = true;
                return { 0, 0, 0 };
            }
            static const std::regex re("^vanilla_(\\d+)\\.(\\d+)(?:\\.(\\d+))?$");
            if (std::regex_match(dir, m, re)) {
                ok = true;
                return { std::stoi(m[1]), std::stoi(m[2]), m[3].matched ? std::stoi(m[3]) : 0 };
            }
            return { 0, 0, 0 };
        }

        std::string textureStem(std::string path) {
            for (auto& c : path) {
                if (c == '\\') c = '/';
            }
            path = lower(path);
            const std::string prefix = "textures/blocks/";
            if (startsWith(path, prefix.c_str())) path.erase(0, prefix.size());
            for (char const* ext : { ".png", ".tga" }) {
                if (endsWith(path, ext)) path.resize(path.size() - 4);
            }
            return path;
        }

        fs::path pathFromUtf8(std::string const& u8) {
            const int n = MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), nullptr, 0);
            if (n <= 0) return fs::path(u8);
            std::wstring w(static_cast<size_t>(n), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, u8.data(), static_cast<int>(u8.size()), w.data(), n);
            return fs::path(w);
        }

        /// The texture file `path` (no extension) inside a loose pack folder, registered under `stem`.
        void registerLoose(fs::path const& dir, std::string const& path, std::string const& stem, Index& idx) {
            std::error_code ec;
            for (char const* ext : { ".png", ".tga" }) {
                fs::path f = dir / pathFromUtf8(path + ext);
                if (fs::is_regular_file(f, ec)) {
                    idx.blobs[stem] = Blob { f, 0, 0, std::strcmp(ext, ".tga") == 0, false };
                    return;
                }
            }
        }

        /// One resource pack folder (the game's own or somebody's): textures, blocks.json, terrain_texture.json.
        void indexOnePack(fs::path const& dir, Index& idx) {
            std::error_code ec;
            ++idx.packs;
            // textures: archive first, loose files after (they win)
            indexBrarchive(dir / L"__brarchive" / L"textures" / L"blocks.brarchive", idx.blobs);
            fs::path loose = dir / L"textures" / L"blocks";
            if (fs::is_directory(loose, ec)) {
                for (auto it = fs::recursive_directory_iterator(loose, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                    if (!it->is_regular_file(ec)) continue;
                    std::string ext = lower(it->path().extension().string());
                    if (ext != ".png" && ext != ".tga") continue;
                    std::string rel = textureStem(fs::relative(it->path(), loose, ec).generic_string());
                    if (endsWith(rel, "_mers") || endsWith(rel, "_normal") || endsWith(rel, "_heightmap")) continue;
                    auto found = idx.blobs.find(rel);
                    if (found != idx.blobs.end() && ext == ".tga" && !found->second.tga && !found->second.inArchive) continue;
                    idx.blobs[rel] = Blob { it->path(), 0, 0, ext == ".tga", false };
                }
            }
            // blocks.json
            auto blocks = loadJson(dir / L"blocks.json");
            if (blocks.is_object()) {
                for (auto it = blocks.begin(); it != blocks.end(); ++it) {
                    if (it.key() == "format_version" || !it.value().is_object()) continue;
                    idx.blocks[lower(it.key())] = it.value();
                }
            }
            auto terrain = loadJson(dir / L"textures" / L"terrain_texture.json");
            if (terrain.is_object() && terrain.contains("texture_data") && terrain["texture_data"].is_object()) {
                for (auto it = terrain["texture_data"].begin(); it != terrain["texture_data"].end(); ++it) {
                    if (!it.value().is_object()) continue;
                    auto const& tex = it.value().contains("textures") ? it.value()["textures"] : nlohmann::json();
                    std::string path;
                    auto take = [&](nlohmann::json const& v) {
                        if (v.is_string()) path = v.get<std::string>();
                        else if (v.is_object() && v.contains("path") && v["path"].is_string()) path = v["path"].get<std::string>();
                    };
                    if (tex.is_array() && !tex.empty()) take(tex[0]);
                    else take(tex);
                    if (path.empty()) continue;
                    const std::string stem = textureStem(path);
                    idx.terrain[lower(it.key())] = stem;
                    // add-on textures do not have to live in textures/blocks
                    if (!startsWith(lower(path).c_str(), "textures/blocks/")) {
                        std::string clean = path;
                        for (char const* ext : { ".png", ".tga" }) {
                            if (endsWith(lower(clean), ext)) clean.resize(clean.size() - 4);
                        }
                        registerLoose(dir, clean, stem, idx);
                    }
                }
            }
        }

        /// Custom blocks of a behavior pack: the texture short names of "minecraft:material_instances" become a blocks.json style
        /// entry (the short names are resolved through the terrain_texture.json files of the resource packs).
        void indexBehaviorPack(fs::path const& dir, Index& idx) {
            std::error_code ec;
            fs::path blocksDir = dir / L"blocks";
            if (!fs::is_directory(blocksDir, ec)) return;
            int files = 0;
            for (auto it = fs::recursive_directory_iterator(blocksDir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".json") continue;
                if (++files > 600) break;
                auto j = loadJson(it->path());
                if (!j.is_object() || !j.contains("minecraft:block") || !j["minecraft:block"].is_object()) continue;
                auto const& blk = j["minecraft:block"];
                if (!blk.contains("description") || !blk["description"].is_object() || !blk["description"].contains("identifier") ||
                    !blk["description"]["identifier"].is_string()) {
                    continue;
                }
                const std::string id = lower(blk["description"]["identifier"].get<std::string>());
                if (idx.blocks.count(id)) continue; // blocks.json of a resource pack is more exact
                if (!blk.contains("components") || !blk["components"].is_object()) continue;
                auto const& comps = blk["components"];
                if (!comps.contains("minecraft:material_instances") || !comps["minecraft:material_instances"].is_object()) continue;
                auto const& mi = comps["minecraft:material_instances"];
                auto instTexture = [&](char const* key) -> std::string {
                    // the "mappings" of newer formats are ignored; instances are named by face or "*"
                    auto look = [&](char const* k) -> std::string {
                        if (mi.contains("mappings") && mi["mappings"].is_object() && mi["mappings"].contains(k) && mi["mappings"][k].is_string()) {
                            auto const& m = mi["mappings"][k].get<std::string>();
                            if (mi.contains("materials") && mi["materials"].is_object() && mi["materials"].contains(m)) {
                                auto const& inst = mi["materials"][m];
                                if (inst.is_object() && inst.contains("texture") && inst["texture"].is_string()) return inst["texture"].get<std::string>();
                            }
                        }
                        if (mi.contains(k) && mi[k].is_object() && mi[k].contains("texture") && mi[k]["texture"].is_string()) {
                            return mi[k]["texture"].get<std::string>();
                        }
                        return {};
                    };
                    return look(key);
                };
                std::string all = instTexture("*");
                nlohmann::json entry;
                auto setIf = [&](char const* face, std::string const& v) {
                    if (!v.empty()) entry["textures"][face] = v;
                };
                setIf("up", instTexture("up"));
                setIf("down", instTexture("down"));
                setIf("north", instTexture("north"));
                setIf("south", instTexture("south"));
                setIf("west", instTexture("west"));
                setIf("east", instTexture("east"));
                setIf("side", instTexture("side").empty() ? all : instTexture("side"));
                if (!all.empty()) {
                    if (!entry["textures"].contains("up")) entry["textures"]["up"] = all;
                    if (!entry["textures"].contains("down")) entry["textures"]["down"] = all;
                }
                if (entry.contains("textures")) idx.blocks[id] = std::move(entry);
            }
        }

        struct PackLists {
            std::vector<fs::path> gap;      // resource packs found in the user's folders: they fill in what the game does not know
            std::vector<fs::path> active;   // resource packs the player activated: applied on top of the game's own
            std::vector<fs::path> behavior; // behavior packs (custom block definitions)
        };

        // pack root = a folder with a manifest.json (or one whose only sub folder has it: some zips unpack that way)
        fs::path packRoot(fs::path const& dir) {
            std::error_code ec;
            if (fs::is_regular_file(dir / L"manifest.json", ec)) return dir;
            fs::path only;
            int n = 0;
            for (auto const& e : fs::directory_iterator(dir, ec)) {
                if (!e.is_directory(ec)) continue;
                if (++n > 3) return {};
                only = e.path();
            }
            if (n >= 1 && n <= 3 && !only.empty() && fs::is_regular_file(only / L"manifest.json", ec)) return only;
            return {};
        }

        // header.uuid + whether the pack is a resource ("resources") or behavior ("data") pack
        bool readManifest(fs::path const& root, std::string& uuid, bool& resource, bool& behavior) {
            auto j = loadJson(root / L"manifest.json");
            if (!j.is_object() || !j.contains("header") || !j["header"].is_object()) return false;
            uuid = j["header"].contains("uuid") && j["header"]["uuid"].is_string() ? lower(j["header"]["uuid"].get<std::string>()) : std::string();
            resource = behavior = false;
            if (j.contains("modules") && j["modules"].is_array()) {
                for (auto const& m : j["modules"]) {
                    if (!m.is_object() || !m.contains("type") || !m["type"].is_string()) continue;
                    const std::string t = lower(m["type"].get<std::string>());
                    if (t == "resources") resource = true;
                    if (t == "data") behavior = true;
                }
            }
            return true;
        }

        std::vector<fs::path> comMojangRoots() {
            std::vector<fs::path> roots;
            std::error_code ec;
            wchar_t buf[1024] = {};
            if (GetEnvironmentVariableW(L"APPDATA", buf, 1024) > 0) {
                fs::path users = fs::path(buf) / L"Minecraft Bedrock" / L"Users";
                for (auto const& e : fs::directory_iterator(users, ec)) {
                    if (e.is_directory(ec)) roots.push_back(e.path() / L"games" / L"com.mojang");
                }
            }
            if (GetEnvironmentVariableW(L"LOCALAPPDATA", buf, 1024) > 0) {
                roots.push_back(fs::path(buf) / L"Packages" / L"Microsoft.MinecraftUWP_8wekyb3d8bbwe" / L"LocalState" / L"games" / L"com.mojang");
            }
            return roots;
        }

        PackLists discoverUserPacks() {
            PackLists out;
            std::error_code ec;
            std::set<std::string> seen;
            std::vector<fs::path> folders;      // folders that contain packs
            std::vector<fs::path> activeJsons;
            std::vector<std::pair<fs::file_time_type, fs::path>> worlds;
            for (auto const& root : comMojangRoots()) {
                if (!fs::is_directory(root, ec)) continue;
                for (wchar_t const* sub : { L"resource_packs", L"development_resource_packs", L"behavior_packs", L"development_behavior_packs" }) {
                    if (fs::is_directory(root / sub, ec)) folders.push_back(root / sub);
                }
                fs::path gj = root / L"minecraftpe" / L"global_resource_packs.json";
                if (fs::is_regular_file(gj, ec)) activeJsons.push_back(gj);
                fs::path wdir = root / L"minecraftWorlds";
                if (fs::is_directory(wdir, ec)) {
                    int count = 0;
                    for (auto const& w : fs::directory_iterator(wdir, ec)) {
                        if (!w.is_directory(ec) || ++count > 2000) continue;
                        worlds.emplace_back(w.last_write_time(ec), w.path());
                    }
                }
            }
            // the packs inside the most recently played worlds (the recording is probably from one of them)
            std::sort(worlds.begin(), worlds.end(), [](auto const& a, auto const& b) { return a.first > b.first; });
            for (size_t i = 0; i < worlds.size() && i < 30; ++i) {
                for (wchar_t const* sub : { L"resource_packs", L"behavior_packs" }) {
                    if (fs::is_directory(worlds[i].second / sub, ec)) folders.push_back(worlds[i].second / sub);
                }
            }
            // $MA4_EXTRA_PACKS: a pack folder or a folder of packs (the harness and the world test use it)
            wchar_t env[2048] = {};
            if (GetEnvironmentVariableW(L"MA4_EXTRA_PACKS", env, 2048) > 0) {
                std::wstring list = env;
                size_t at = 0;
                while (at <= list.size()) {
                    size_t semi = list.find(L';', at);
                    if (semi == std::wstring::npos) semi = list.size();
                    fs::path one = list.substr(at, semi - at);
                    if (!one.empty() && fs::is_directory(one, ec)) {
                        if (!packRoot(one).empty()) folders.push_back(one.parent_path());
                        else folders.push_back(one);
                    }
                    at = semi + 1;
                }
            }

            // uuid -> resource pack root, for the "active" lookup
            std::map<std::string, fs::path> resourceByUuid;
            int scanned = 0;
            for (auto const& folder : folders) {
                for (auto const& e : fs::directory_iterator(folder, ec)) {
                    if (!e.is_directory(ec) || ++scanned > 800) continue;
                    std::string nm = lower(e.path().filename().string());
                    if (startsWith(nm, "vanilla") || nm == "chemistry" || nm == "editor") continue;
                    fs::path root = packRoot(e.path());
                    if (root.empty() || !seen.insert(lower(root.generic_string())).second) continue;
                    std::string uuid;
                    bool res = false, beh = false;
                    if (!readManifest(root, uuid, res, beh)) continue;
                    if (res) {
                        out.gap.push_back(root);
                        if (!uuid.empty()) resourceByUuid[uuid] = root;
                    }
                    if (beh) out.behavior.push_back(root);
                }
            }
            // the activated ones, in the order of the game's list (the first entry wins): applied last, so reversed
            std::vector<fs::path> activeOrdered;
            for (auto const& gj : activeJsons) {
                auto j = loadJson(gj);
                if (!j.is_array()) continue;
                for (auto const& entry : j) {
                    if (!entry.is_object() || !entry.contains("pack_id") || !entry["pack_id"].is_string()) continue;
                    auto it = resourceByUuid.find(lower(entry["pack_id"].get<std::string>()));
                    if (it != resourceByUuid.end() && std::find(activeOrdered.begin(), activeOrdered.end(), it->second) == activeOrdered.end()) {
                        activeOrdered.push_back(it->second);
                    }
                }
                if (!activeOrdered.empty()) break; // one list is enough: the first user that has one
            }
            for (auto const& a : activeOrdered) {
                out.gap.erase(std::remove(out.gap.begin(), out.gap.end(), a), out.gap.end());
            }
            out.active.assign(activeOrdered.rbegin(), activeOrdered.rend());
            return out;
        }

        void buildIndex(fs::path const& packsDir, PackLists const& lists, Index& idx) {
            std::error_code ec;
            struct Pack {
                std::array<int, 3> v;
                fs::path dir;
            };
            std::vector<Pack> packs;
            if (!packsDir.empty()) {
                for (auto const& entry : fs::directory_iterator(packsDir, ec)) {
                    if (!entry.is_directory(ec)) continue;
                    bool ok = false;
                    auto v = packVersion(entry.path().filename().string(), ok);
                    if (ok) packs.push_back({ v, entry.path() });
                }
                std::sort(packs.begin(), packs.end(), [](Pack const& a, Pack const& b) { return a.v < b.v; });
            }

            // lowest priority first: other packs < the game's own packs < the packs the player activated
            for (auto const& g : lists.gap) indexOnePack(g, idx);
            for (auto const& pk : packs) indexOnePack(pk.dir, idx);
            for (auto const& a : lists.active) indexOnePack(a, idx);
            for (auto const& b : lists.behavior) indexBehaviorPack(b, idx);
        }

        // ---- image decoding
        bool readBlob(Blob const& b, std::vector<uint8_t>& out) {
            std::ifstream in(b.file, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const auto total = static_cast<uint64_t>(in.tellg());
            uint64_t off = b.inArchive ? b.offset : 0;
            uint64_t size = b.inArchive ? b.size : total;
            if (size == 0 || off + size > total || size > 32ull * 1024ull * 1024ull) return false;
            out.resize(static_cast<size_t>(size));
            in.seekg(static_cast<std::streamoff>(off));
            in.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
            return static_cast<bool>(in);
        }

        bool decodeTga(std::vector<uint8_t> const& d, std::vector<uint32_t>& px, int& w, int& h) {
            if (d.size() < 18) return false;
            const uint8_t idLen = d[0], type = d[2];
            w = d[12] | (d[13] << 8);
            h = d[14] | (d[15] << 8);
            const int bpp = d[16];
            const bool topDown = (d[17] & 0x20) != 0;
            if (w <= 0 || h <= 0 || w > 4096 || h > 8192 || (bpp != 24 && bpp != 32) || (type != 2 && type != 10) || d[1] != 0) return false;
            const int bytes = bpp / 8;
            size_t pos = 18u + idLen;
            std::vector<uint32_t> raw(static_cast<size_t>(w) * static_cast<size_t>(h));
            size_t n = 0;
            auto put = [&](const uint8_t* p) {
                if (n < raw.size()) raw[n++] = (bpp == 32 ? uint32_t(p[3]) : 255u) << 24 | uint32_t(p[2]) << 16 | uint32_t(p[1]) << 8 | uint32_t(p[0]);
            };
            if (type == 2) {
                while (n < raw.size() && pos + static_cast<size_t>(bytes) <= d.size()) {
                    put(&d[pos]);
                    pos += static_cast<size_t>(bytes);
                }
            } else {
                while (n < raw.size() && pos < d.size()) {
                    const uint8_t hdr = d[pos++];
                    const int cnt = (hdr & 0x7F) + 1;
                    if (hdr & 0x80) {
                        if (pos + static_cast<size_t>(bytes) > d.size()) break;
                        for (int i = 0; i < cnt; ++i) put(&d[pos]);
                        pos += static_cast<size_t>(bytes);
                    } else {
                        for (int i = 0; i < cnt && pos + static_cast<size_t>(bytes) <= d.size(); ++i) {
                            put(&d[pos]);
                            pos += static_cast<size_t>(bytes);
                        }
                    }
                }
            }
            if (n < raw.size()) return false;
            px.resize(raw.size());
            for (int y = 0; y < h; ++y) {
                const int sy = topDown ? y : h - 1 - y;
                std::memcpy(&px[static_cast<size_t>(y) * static_cast<size_t>(w)], &raw[static_cast<size_t>(sy) * static_cast<size_t>(w)],
                            static_cast<size_t>(w) * 4u);
            }
            return true;
        }

        bool decodePng(IWICImagingFactory* factory, std::vector<uint8_t> const& d, std::vector<uint32_t>& px, int& w, int& h) {
            ComPtr<IWICStream> stream;
            if (FAILED(factory->CreateStream(&stream))) return false;
            if (FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(d.data()), static_cast<DWORD>(d.size())))) return false;
            ComPtr<IWICBitmapDecoder> dec;
            if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &dec))) return false;
            ComPtr<IWICBitmapFrameDecode> frame;
            if (FAILED(dec->GetFrame(0, &frame))) return false;
            ComPtr<IWICBitmapSource> conv;
            if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &conv))) return false;
            UINT uw = 0, uh = 0;
            if (FAILED(conv->GetSize(&uw, &uh)) || uw == 0 || uh == 0 || uw > 4096 || uh > 16384) return false;
            w = static_cast<int>(uw);
            h = static_cast<int>(uh);
            px.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
            return SUCCEEDED(conv->CopyPixels(nullptr, uw * 4u, static_cast<UINT>(px.size() * 4u), reinterpret_cast<BYTE*>(px.data())));
        }

        /// 16 x 16 texture from the top square of an image (animated textures are strips of frames).
        void toTexture16(std::vector<uint32_t> const& px, int w, int h, WTexture& out) {
            const int s = std::min(w, h);
            for (int ty = 0; ty < 16; ++ty) {
                for (int tx = 0; tx < 16; ++tx) {
                    const int x0 = tx * s / 16, x1 = std::max(x0 + 1, (tx + 1) * s / 16);
                    const int y0 = ty * s / 16, y1 = std::max(y0 + 1, (ty + 1) * s / 16);
                    double a = 0, r = 0, g = 0, b = 0;
                    int cnt = 0;
                    for (int y = y0; y < y1 && y < s; ++y) {
                        for (int x = x0; x < x1 && x < s; ++x) {
                            const uint32_t p = px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                            const double pa = (p >> 24) & 255u;
                            a += pa;
                            r += pa * ((p >> 16) & 255u);
                            g += pa * ((p >> 8) & 255u);
                            b += pa * (p & 255u);
                            ++cnt;
                        }
                    }
                    uint32_t o = 0;
                    if (cnt > 0 && a > 0.5) {
                        o = (static_cast<uint32_t>(std::lround(a / cnt)) << 24) | (static_cast<uint32_t>(std::lround(r / a)) << 16) |
                            (static_cast<uint32_t>(std::lround(g / a)) << 8) | static_cast<uint32_t>(std::lround(b / a));
                    }
                    out.px[static_cast<size_t>(ty * 16 + tx)] = o;
                }
            }
            double sa = 0, sr = 0, sg = 0, sb = 0;
            out.hasAlpha = false;
            for (uint32_t p : out.px) {
                const double pa = (p >> 24) & 255u;
                if (pa < 250.0) out.hasAlpha = true;
                sa += pa;
                sr += pa * ((p >> 16) & 255u);
                sg += pa * ((p >> 8) & 255u);
                sb += pa * (p & 255u);
            }
            if (sa > 0.5) {
                out.avg = (static_cast<uint32_t>(std::lround(sa / 256.0)) << 24) | (static_cast<uint32_t>(std::lround(sr / sa)) << 16) |
                          (static_cast<uint32_t>(std::lround(sg / sa)) << 8) | static_cast<uint32_t>(std::lround(sb / sa));
            } else {
                out.avg = 0x00808080u;
            }
        }

        uint32_t tintColor(uint8_t tint) {
            switch (tint) {
            case 1: return 0x79C05Au;
            case 2: return 0x77AB2Fu;
            case 3: return 0x3F76E4u;
            case 4: return 0x619961u;
            case 5: return 0x80A755u;
            default: return 0xFFFFFFu;
            }
        }

        void applyTint(WTexture& t, uint8_t tint) {
            if (!tint) return;
            const uint32_t tc = tintColor(tint);
            const float tr = static_cast<float>((tc >> 16) & 255u) / 255.f, tg = static_cast<float>((tc >> 8) & 255u) / 255.f,
                        tb = static_cast<float>(tc & 255u) / 255.f;
            const float boost = tint == 3 ? 1.55f : 1.f; // the grey water texture is dark
            auto one = [&](uint32_t p) {
                const int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
                const int span = std::max({ r, g, b }) - std::min({ r, g, b });
                if (span > 16) return p; // coloured texel (dirt under the grass fringe, flowers on leaves): keep it
                const auto c = [&](int v, float k) { return static_cast<uint32_t>(std::clamp(static_cast<float>(v) * k * boost, 0.f, 255.f)); };
                return (p & 0xFF000000u) | (c(r, tr) << 16) | (c(g, tg) << 8) | c(b, tb);
            };
            double sa = 0, sr = 0, sg = 0, sb = 0;
            for (auto& p : t.px) {
                p = one(p);
                const double pa = (p >> 24) & 255u;
                sa += pa;
                sr += pa * ((p >> 16) & 255u);
                sg += pa * ((p >> 8) & 255u);
                sb += pa * (p & 255u);
            }
            if (sa > 0.5) {
                t.avg = (static_cast<uint32_t>(std::lround(sa / 256.0)) << 24) | (static_cast<uint32_t>(std::lround(sr / sa)) << 16) |
                        (static_cast<uint32_t>(std::lround(sg / sa)) << 8) | static_cast<uint32_t>(std::lround(sb / sa));
            }
        }

        // face order: up, down, north (-z), south (+z), west (-x), east (+x)
        using FaceNames = std::array<std::string, 6>;

        std::string textureValue(nlohmann::json const& v) {
            if (v.is_string()) return v.get<std::string>();
            if (v.is_object() && v.contains("path") && v["path"].is_string()) return v["path"].get<std::string>();
            return {};
        }

        FaceNames facesFromBlockJson(nlohmann::json const& entry) {
            FaceNames f;
            if (!entry.contains("textures")) return f;
            auto const& t = entry["textures"];
            if (t.is_string()) {
                for (auto& s : f) s = t.get<std::string>();
                return f;
            }
            if (!t.is_object()) return f;
            auto get = [&](char const* key) { return t.contains(key) ? textureValue(t[key]) : std::string(); };
            const std::string side = get("side"), up = get("up"), down = get("down");
            f[0] = up;
            f[1] = down;
            for (int i = 2; i < 6; ++i) f[static_cast<size_t>(i)] = side;
            if (std::string v = get("north"); !v.empty()) f[2] = v;
            if (std::string v = get("south"); !v.empty()) f[3] = v;
            if (std::string v = get("west"); !v.empty()) f[4] = v;
            if (std::string v = get("east"); !v.empty()) f[5] = v;
            // missing faces borrow from the others
            std::string any = !side.empty() ? side : (!up.empty() ? up : down);
            if (f[0].empty()) f[0] = any;
            if (f[1].empty()) f[1] = f[0].empty() ? any : f[0];
            for (int i = 2; i < 6; ++i) {
                if (f[static_cast<size_t>(i)].empty()) f[static_cast<size_t>(i)] = any;
            }
            return f;
        }

        struct Loader {
            Index idx;
            IWICImagingFactory* wic = nullptr;
            MaterialSet* out = nullptr;
            std::map<std::string, int> cache; // "stem|tint" -> texture index (-1 = not found)

            Blob const* blobFor(std::string const& stem) const {
                auto it = idx.blobs.find(stem);
                return it == idx.blobs.end() ? nullptr : &it->second;
            }

            /// terrain_texture key (or a file name) -> blob stem that exists, or empty
            std::string stemFor(std::string const& key) const {
                if (key.empty()) return {};
                const std::string k = lower(key);
                if (auto it = idx.terrain.find(k); it != idx.terrain.end() && blobFor(it->second)) return it->second;
                const std::string direct = textureStem(k);
                if (blobFor(direct)) return direct;
                return {};
            }

            int textureIndex(std::string const& stem, uint8_t tint) {
                const std::string ck = stem + "|" + std::to_string(tint);
                if (auto it = cache.find(ck); it != cache.end()) return it->second;
                int result = -1;
                Blob const* blob = blobFor(stem);
                std::vector<uint8_t> data;
                std::vector<uint32_t> px;
                int w = 0, h = 0;
                if (blob && readBlob(*blob, data) && (blob->tga ? decodeTga(data, px, w, h) : decodePng(wic, data, px, w, h))) {
                    WTexture t;
                    toTexture16(px, w, h, t);
                    applyTint(t, tint);
                    out->textures.push_back(t);
                    result = static_cast<int>(out->textures.size()) - 1;
                }
                cache[ck] = result;
                return result;
            }

            FaceNames faces(std::string const& name) const {
                static const std::unordered_map<std::string, std::string> alias = {
                    { "grass_block", "grass" }, { "short_grass", "tallgrass" }, { "tall_grass", "double_plant" }, { "dirt_path", "grass_path" },
                    { "oak_sapling", "sapling" }, { "cobweb", "web" }, { "lily_pad", "waterlily" }, { "bush", "short_bush" }
                };
                std::vector<std::string> names { name };
                if (auto it = alias.find(name); it != alias.end()) names.push_back(it->second);
                for (auto const& n : names) {
                    if (auto it = idx.blocks.find(n); it != idx.blocks.end()) {
                        FaceNames f = facesFromBlockJson(it->second);
                        bool any = false;
                        for (auto& s : f) {
                            if (!stemFor(s).empty()) any = true;
                        }
                        if (any) return f;
                    }
                }
                // flat names that have a file of the same name: oak_planks.png, oak_log_top.png ...
                FaceNames f;
                for (auto const& n : names) {
                    const std::string top = blobFor(n + "_top") ? n + "_top" : (blobFor(n + "_up") ? n + "_up" : "");
                    const std::string side = blobFor(n + "_side") ? n + "_side" : (blobFor(n + "_front") ? n + "_front" : (blobFor(n) ? n : ""));
                    const std::string bottom = blobFor(n + "_bottom") ? n + "_bottom" : "";
                    if (top.empty() && side.empty()) continue;
                    f[0] = top.empty() ? side : top;
                    f[1] = bottom.empty() ? (top.empty() ? side : top) : bottom;
                    for (int i = 2; i < 6; ++i) f[static_cast<size_t>(i)] = side.empty() ? f[0] : side;
                    return f;
                }
                return f;
            }
        };

        struct ComScope {
            bool inited = false;
            ComScope() {
                const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                inited = SUCCEEDED(hr);
            }
            ~ComScope() {
                if (inited) CoUninitialize();
            }
        };

    } // namespace

    // ======================================================================================== public
    std::shared_ptr<MaterialSet> buildMaterials(std::vector<ReplayWorldBlock> const& palette, fs::path packs) {
        auto set = std::make_shared<MaterialSet>();
        set->mats.resize(palette.size());
        for (size_t i = 0; i < palette.size(); ++i) set->mats[i] = classifyWorldBlock(palette[i]);

        try {
            ComScope com;
            if (packs.empty()) packs = findPacksDir();
            std::error_code ec;
            PackLists lists;
            try {
                lists = discoverUserPacks();
            } catch (...) {
            }
            const bool haveGame = !packs.empty() && fs::is_directory(packs, ec);
            if (haveGame || !lists.gap.empty() || !lists.active.empty() || !lists.behavior.empty()) {
                if (!haveGame) packs.clear();
                ComPtr<IWICImagingFactory> wic;
                if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                    Loader ld;
                    ld.wic = wic.Get();
                    ld.out = set.get();
                    buildIndex(packs, lists, ld.idx);
                    set->texturesFound = !ld.idx.blobs.empty();

                    for (size_t i = 0; i < palette.size(); ++i) {
                        WMaterial& m = set->mats[i];
                        if (m.shape == WShape::None) continue;
                        std::string n = lower(palette[i].name);
                        if (startsWith(n, "minecraft:")) n.erase(0, 10);
                        FaceNames faces = ld.faces(n);
                        if (m.shape == WShape::Liquid) {
                            // water / lava: the still texture on every face
                            const bool lava = m.cls == WClass::Emissive;
                            std::string stem = ld.stemFor(lava ? "lava_still" : "still_water_grey");
                            if (stem.empty()) stem = ld.stemFor(lava ? "lava_still" : "water_still_grey");
                            if (stem.empty()) stem = ld.stemFor(lava ? "lava_still" : "water_still");
                            for (auto& f : faces) f = stem;
                        }
                        bool any = false;
                        for (size_t f = 0; f < 6; ++f) {
                            const std::string stem = ld.stemFor(faces[f]);
                            if (stem.empty()) continue;
                            const int ti = ld.textureIndex(stem, m.tint);
                            if (ti >= 0) {
                                m.tex[f] = ti;
                                any = true;
                            }
                        }
                        if (any) {
                            ++set->resolved;
                            // opaque blocks whose texture has see-through texels (iron trapdoor, scaffolding, azalea ...)
                            if (m.cls == WClass::Opaque) {
                                for (int ti : m.tex) {
                                    if (ti < 0) continue;
                                    int holes = 0;
                                    for (uint32_t p : set->textures[static_cast<size_t>(ti)].px) {
                                        if (((p >> 24) & 255u) < 128u) ++holes;
                                    }
                                    if (holes > 6) {
                                        m.cls = WClass::Cutout;
                                        break;
                                    }
                                }
                            }
                            // texture-driven blocks without a hand-set strength: take the texture's own alpha
                            if (m.cls == WClass::Translucent && m.alpha <= 0.f) m.alpha = 1.f;
                        } else if (m.cls == WClass::Translucent && m.alpha <= 0.f) {
                            m.alpha = 0.5f;
                        }
                    }
                }
            }
        } catch (...) {
            // textures are optional: the flat colours already in `mats` are used
        }
        for (auto& m : set->mats) {
            if (m.cls == WClass::Translucent && m.alpha <= 0.f) m.alpha = 0.6f;
        }
        set->done.store(true, std::memory_order_release);
        return set;
    }

    std::shared_ptr<MaterialSet> buildMaterialsAsync(std::vector<ReplayWorldBlock> palette, fs::path packs) {
        // the thread owns the palette; the result is handed over through the shared set (its `done` flag)
        auto set = std::make_shared<MaterialSet>(); // stays empty until `done`: callers use their own flat materials meanwhile
        std::thread([set, palette = std::move(palette), packs = std::move(packs)]() mutable {
            auto built = buildMaterials(palette, packs);
            set->textures = std::move(built->textures);
            set->mats = std::move(built->mats);
            set->texturesFound = built->texturesFound;
            set->resolved = built->resolved;
            set->done.store(true, std::memory_order_release);
        }).detach();
        return set;
    }

    // ======================================================================================== entity models
    namespace {

        struct M3 {
            float m[9] { 1, 0, 0, 0, 1, 0, 0, 0, 1 };
        };

        M3 mul(M3 const& a, M3 const& b) {
            M3 r;
            for (int i = 0; i < 3; ++i) {
                for (int j = 0; j < 3; ++j) {
                    r.m[i * 3 + j] = a.m[i * 3 + 0] * b.m[0 * 3 + j] + a.m[i * 3 + 1] * b.m[1 * 3 + j] + a.m[i * 3 + 2] * b.m[2 * 3 + j];
                }
            }
            return r;
        }

        void apply(M3 const& a, float const v[3], float out[3]) {
            for (int i = 0; i < 3; ++i) out[i] = a.m[i * 3] * v[0] + a.m[i * 3 + 1] * v[1] + a.m[i * 3 + 2] * v[2];
        }

        /// The rotation the model files describe ([x, y, z] degrees) as a right-handed rotation of the y-up model space: the
        /// files inherit the y-down convention of the old Java models, so x and z are negated; x is applied first, z last.
        M3 fileRotation(float rx, float ry, float rz) {
            constexpr float d = 3.14159265f / 180.f;
            const float ax = -rx * d, ay = ry * d, az = -rz * d;
            const float cx = std::cos(ax), sx = std::sin(ax), cy = std::cos(ay), sy = std::sin(ay), cz = std::cos(az), sz = std::sin(az);
            M3 X { { 1, 0, 0, 0, cx, -sx, 0, sx, cx } };
            M3 Y { { cy, 0, sy, 0, 1, 0, -sy, 0, cy } };
            M3 Z { { cz, -sz, 0, sz, cz, 0, 0, 0, 1 } };
            return mul(Z, mul(Y, X));
        }

        struct ArcEntry {
            std::string name;
            uint64_t offset = 0;
            uint32_t size = 0;
        };

        bool listArchive(fs::path const& file, std::vector<ArcEntry>& out) {
            std::ifstream in(file, std::ios::binary);
            if (!in) return false;
            uint8_t head[16];
            in.read(reinterpret_cast<char*>(head), 16);
            if (!in) return false;
            uint32_t count = 0;
            std::memcpy(&count, head + 8, 4);
            if (count == 0 || count > 200000u) return false;
            std::vector<uint8_t> index(static_cast<size_t>(count) * 256u);
            in.read(reinterpret_cast<char*>(index.data()), static_cast<std::streamsize>(index.size()));
            if (!in) return false;
            const uint64_t base = 16ull + static_cast<uint64_t>(count) * 256ull;
            for (uint32_t i = 0; i < count; ++i) {
                const uint8_t* e = index.data() + static_cast<size_t>(i) * 256u;
                ArcEntry a;
                a.name = std::string(reinterpret_cast<const char*>(e + 1), std::min<size_t>(e[0], 247u));
                uint32_t off = 0;
                std::memcpy(&off, e + 248, 4);
                std::memcpy(&a.size, e + 252, 4);
                a.offset = base + off;
                out.push_back(std::move(a));
            }
            return true;
        }

        bool readRange(fs::path const& file, uint64_t off, uint64_t size, std::string& out) {
            std::ifstream in(file, std::ios::binary | std::ios::ate);
            if (!in) return false;
            const auto total = static_cast<uint64_t>(in.tellg());
            if (size == 0 || off + size > total || size > 64ull * 1024ull * 1024ull) return false;
            out.resize(static_cast<size_t>(size));
            in.seekg(static_cast<std::streamoff>(off));
            in.read(out.data(), static_cast<std::streamsize>(size));
            return static_cast<bool>(in);
        }

        struct GeoDef {
            nlohmann::json bones;
            float texW = 0.f, texH = 0.f; // 0: not given (the size of the texture it is used with)
            std::string parent;
        };

        struct EntDef {
            std::string geometry, texture;
            std::vector<std::string> layers; // textures drawn over `texture` (the villager's clothes come from a biome layer)
            fs::path packDir;
            bool legacy = false;
        };

        struct EntIndex {
            std::unordered_map<std::string, GeoDef> geo;
            std::unordered_map<std::string, EntDef> ents;
            std::unordered_map<std::string, Blob> tex; // "textures/entity/pig/pig"
        };

        float jnum(nlohmann::json const& j, char const* key, float def) {
            if (j.is_object() && j.contains(key) && j[key].is_number()) return j[key].get<float>();
            return def;
        }

        bool jvec(nlohmann::json const& j, char const* key, float out[3]) {
            if (!j.is_object() || !j.contains(key) || !j[key].is_array() || j[key].size() < 3) return false;
            for (int i = 0; i < 3; ++i) {
                if (!j[key][static_cast<size_t>(i)].is_number()) return false;
                out[i] = j[key][static_cast<size_t>(i)].get<float>();
            }
            return true;
        }

        void parseGeometryJson(nlohmann::json const& j, EntIndex& ix) {
            if (!j.is_object()) return;
            for (auto it = j.begin(); it != j.end(); ++it) {
                const std::string key = lower(it.key());
                if (key == "format_version") continue;
                if (key == "minecraft:geometry" && it.value().is_array()) {
                    for (auto const& g : it.value()) {
                        if (!g.is_object() || !g.contains("description") || !g.contains("bones")) continue;
                        auto const& d = g["description"];
                        if (!d.is_object() || !d.contains("identifier") || !d["identifier"].is_string()) continue;
                        GeoDef def;
                        def.bones = g["bones"];
                        def.texW = jnum(d, "texture_width", 0.f);
                        def.texH = jnum(d, "texture_height", 0.f);
                        std::string id = lower(d["identifier"].get<std::string>());
                        const size_t colon = id.find(':');
                        if (colon != std::string::npos) {
                            def.parent = id.substr(colon + 1);
                            id.resize(colon);
                        }
                        ix.geo[id] = std::move(def);
                    }
                } else if (startsWith(key, "geometry.") && it.value().is_object() && it.value().contains("bones")) {
                    GeoDef def;
                    def.bones = it.value()["bones"];
                    def.texW = jnum(it.value(), "texturewidth", 0.f);
                    def.texH = jnum(it.value(), "textureheight", 0.f);
                    std::string id = key;
                    const size_t colon = id.find(':');
                    if (colon != std::string::npos) {
                        def.parent = id.substr(colon + 1);
                        id.resize(colon);
                    }
                    ix.geo[id] = std::move(def);
                }
            }
        }

        std::string firstString(nlohmann::json const& v) {
            if (v.is_string()) return v.get<std::string>();
            if (v.is_object()) {
                if (v.contains("default") && v["default"].is_string()) return v["default"].get<std::string>();
                for (auto it = v.begin(); it != v.end(); ++it) {
                    if (it.value().is_string()) return it.value().get<std::string>();
                }
            }
            return {};
        }

        /// The body texture of a client entity: "default", else "base...", else the first one that is not an overlay (armor, markings,
        /// profession / level layers, ...), else the first one. (JSON objects are sorted by key, so "first" is alphabetical.)
        std::string bodyTexture(nlohmann::json const& v) {
            if (!v.is_object()) return firstString(v);
            auto str = [&](char const* k) -> std::string {
                if (v.contains(k) && v[k].is_string()) return v[k].get<std::string>();
                return {};
            };
            if (auto s = str("default"); !s.empty()) return s;
            if (auto s = str("base"); !s.empty()) return s;
            std::string firstBase, firstPlain, first;
            for (auto it = v.begin(); it != v.end(); ++it) {
                if (!it.value().is_string()) continue;
                const std::string k = lower(it.key());
                if (first.empty()) first = it.value().get<std::string>();
                if (firstBase.empty() && startsWith(k, "base")) firstBase = it.value().get<std::string>();
                bool overlay = false;
                for (char const* o : { "armor", "marking", "level", "overlay", "profession", "biome", "saddle", "angry", "tame", "sheared" }) {
                    if (k.find(o) != std::string::npos) overlay = true;
                }
                if (firstPlain.empty() && !overlay) firstPlain = it.value().get<std::string>();
            }
            if (!firstBase.empty()) return firstBase;
            if (!firstPlain.empty()) return firstPlain;
            return first;
        }

        void parseEntityJson(nlohmann::json const& j, fs::path const& packDir, bool legacy, EntIndex& ix) {
            if (!j.is_object() || !j.contains("minecraft:client_entity") || !j["minecraft:client_entity"].is_object()) return;
            auto const& ce = j["minecraft:client_entity"];
            if (!ce.contains("description") || !ce["description"].is_object()) return;
            auto const& d = ce["description"];
            if (!d.contains("identifier") || !d["identifier"].is_string()) return;
            nlohmann::json none;
            EntDef def;
            def.geometry = lower(firstString(d.contains("geometry") ? d["geometry"] : none));
            def.texture = lower(bodyTexture(d.contains("textures") ? d["textures"] : none));
            def.packDir = packDir;
            def.legacy = legacy;
            if (def.geometry.empty()) return;
            const std::string id = lower(d["identifier"].get<std::string>());
            if ((id == "minecraft:villager_v2" || id == "minecraft:zombie_villager_v2") && d.contains("textures") && d["textures"].is_object() &&
                d["textures"].contains("plains") && d["textures"]["plains"].is_string()) {
                def.layers.push_back(lower(d["textures"]["plains"].get<std::string>()));
            }
            auto found = ix.ents.find(id);
            if (found != ix.ents.end() && legacy && !found->second.legacy) return; // keep the newer definition
            ix.ents[id] = std::move(def);
        }

        bool looksLegacy(std::string const& fileName) {
            return lower(fileName).find("v1.0") != std::string::npos;
        }

        /// The entity related files of one pack: geometry, client entity definitions, entity textures.
        void indexEntitiesOfPack(fs::path const& dir, EntIndex& ix) {
            std::error_code ec;
            auto fromArchive = [&](fs::path const& archive, bool geometry) {
                std::vector<ArcEntry> entries;
                if (!listArchive(archive, entries)) return;
                for (auto const& e : entries) {
                    if (!endsWith(lower(e.name), ".json")) continue;
                    std::string text;
                    if (!readRange(archive, e.offset, e.size, text)) continue;
                    try {
                        auto j = nlohmann::json::parse(cleanJson(text), nullptr, false);
                        if (geometry) parseGeometryJson(j, ix);
                        else parseEntityJson(j, dir, looksLegacy(e.name), ix);
                    } catch (...) {
                    }
                }
            };
            auto fromFolder = [&](fs::path const& folder, bool geometry, bool recursive) {
                if (!fs::is_directory(folder, ec)) return;
                int n = 0;
                if (recursive) {
                    for (auto it = fs::recursive_directory_iterator(folder, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                        if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".json") continue;
                        if (++n > 1500) break;
                        try {
                            auto j = loadJson(it->path());
                            if (geometry) parseGeometryJson(j, ix);
                            else parseEntityJson(j, dir, looksLegacy(it->path().filename().string()), ix);
                        } catch (...) {
                        }
                    }
                } else {
                    for (auto it = fs::directory_iterator(folder, ec); !ec && it != fs::directory_iterator(); it.increment(ec)) {
                        if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".json") continue;
                        if (++n > 1500) break;
                        try {
                            auto j = loadJson(it->path());
                            if (geometry) parseGeometryJson(j, ix);
                        } catch (...) {
                        }
                    }
                }
            };
            fromArchive(dir / L"__brarchive" / L"models" / L"entity.brarchive", true);
            fromFolder(dir / L"models" / L"entity", true, true);
            fromFolder(dir / L"models", true, false); // a few packs keep geometry directly in models/
            fromArchive(dir / L"__brarchive" / L"entity.brarchive", false);
            fromFolder(dir / L"entity", false, true);

            // textures: archives mirror the folders (textures/entity.brarchive = textures/entity/*, entity/pig.brarchive = entity/pig/*)
            fs::path texArc = dir / L"__brarchive" / L"textures";
            auto indexTexArchive = [&](fs::path const& archive, std::string const& prefix) {
                std::vector<ArcEntry> entries;
                if (!listArchive(archive, entries)) return;
                for (auto const& e : entries) {
                    std::string name = lower(e.name);
                    bool tga = false;
                    if (endsWith(name, ".png")) {
                        name.resize(name.size() - 4);
                    } else if (endsWith(name, ".tga")) {
                        name.resize(name.size() - 4);
                        tga = true;
                    } else {
                        continue;
                    }
                    const std::string key = prefix + name;
                    auto found = ix.tex.find(key);
                    if (found != ix.tex.end() && tga && !found->second.tga) continue;
                    ix.tex[key] = Blob { archive, e.offset, e.size, tga, true };
                }
            };
            if (fs::is_directory(texArc, ec)) {
                indexTexArchive(texArc / L"entity.brarchive", "textures/entity/");
                fs::path entArc = texArc / L"entity";
                if (fs::is_directory(entArc, ec)) {
                    for (auto it = fs::recursive_directory_iterator(entArc, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                        if (!it->is_regular_file(ec) || lower(it->path().extension().string()) != ".brarchive") continue;
                        std::string rel = fs::relative(it->path(), entArc, ec).generic_string();
                        rel.resize(rel.size() - std::string(".brarchive").size());
                        indexTexArchive(it->path(), "textures/entity/" + lower(rel) + "/");
                    }
                }
            }
            // loose entity textures
            fs::path looseTex = dir / L"textures" / L"entity";
            if (fs::is_directory(looseTex, ec)) {
                int n = 0;
                for (auto it = fs::recursive_directory_iterator(looseTex, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
                    if (!it->is_regular_file(ec)) continue;
                    std::string ext = lower(it->path().extension().string());
                    if (ext != ".png" && ext != ".tga") continue;
                    if (++n > 6000) break;
                    std::string rel = lower(fs::relative(it->path(), dir, ec).generic_string());
                    rel.resize(rel.size() - 4);
                    auto found = ix.tex.find(rel);
                    if (found != ix.tex.end() && ext == ".tga" && !found->second.tga && !found->second.inArchive) continue;
                    ix.tex[rel] = Blob { it->path(), 0, 0, ext == ".tga", false };
                }
            }
        }

        // ---- geometry -> model
        struct BoneX {
            M3 r;                      // the bone's own transform (what its cubes use)
            float t[3] { 0, 0, 0 };
            M3 pr;                     // what its children inherit: a bind pose rotation is baked into the bone only, `rotation` is inherited
            float pt[3] { 0, 0, 0 };
            bool done = false, busy = false;
        };

        struct ModelBuilder {
            WModel model;
            float k = 1.f / 16.f; // model pixels -> blocks

            void addCube(float const o[3], float const sz[3], float inflate, float const uv[2], nlohmann::json const* uvFaces, bool mirror, M3 const& R,
                         float const t[3], float const* cubeRot, float const* cubePivot) {
                float c0[3] = { o[0] + sz[0] * 0.5f, o[1] + sz[1] * 0.5f, o[2] + sz[2] * 0.5f };
                float c1[3] = { c0[0], c0[1], c0[2] };
                M3 Rt = R;
                if (cubeRot) {
                    const M3 Rc = fileRotation(cubeRot[0], cubeRot[1], cubeRot[2]);
                    const float cp[3] = { cubePivot ? cubePivot[0] : c0[0], cubePivot ? cubePivot[1] : c0[1], cubePivot ? cubePivot[2] : c0[2] };
                    const float rel[3] = { c0[0] - cp[0], c0[1] - cp[1], c0[2] - cp[2] };
                    float rr[3];
                    apply(Rc, rel, rr);
                    for (int i = 0; i < 3; ++i) c1[i] = cp[i] + rr[i];
                    Rt = mul(R, Rc);
                }
                float c2[3];
                apply(R, c1, c2);
                for (int i = 0; i < 3; ++i) c2[i] += t[i];

                WModelCube cube;
                cube.c[0] = c2[0] * k;
                cube.c[1] = c2[1] * k;
                cube.c[2] = -c2[2] * k; // the entity frame faces +z: the model files face -z
                for (int i = 0; i < 3; ++i) cube.h[i] = (sz[i] * 0.5f + inflate) * k;
                // R_e = S R S with S = diag(1, 1, -1); m = R_e^T
                float Re[9];
                const float sgn[3] = { 1.f, 1.f, -1.f };
                for (int i = 0; i < 3; ++i) {
                    for (int j = 0; j < 3; ++j) Re[i * 3 + j] = sgn[i] * Rt.m[i * 3 + j] * sgn[j];
                }
                for (int i = 0; i < 3; ++i) {
                    for (int j = 0; j < 3; ++j) cube.m[i * 3 + j] = Re[j * 3 + i];
                }

                const float u = uv[0], v = uv[1], w = sz[0], h = sz[1], d = sz[2];
                float rects[6][4] = {
                    { u + d + w, v + d, d, h },     // +x: the entity's left
                    { u, v + d, d, h },             // -x: the entity's right
                    { u + d, v, w, d },             // +y
                    { u + d + w, v, w, d },         // -y
                    { u + d, v + d, w, h },         // +z: front
                    { u + 2 * d + w, v + d, w, h }  // -z: back
                };
                if (uvFaces && uvFaces->is_object()) {
                    std::memset(rects, 0, sizeof rects);
                    const char* names[6] = { "east", "west", "up", "down", "north", "south" };
                    for (int f = 0; f < 6; ++f) {
                        if (!uvFaces->contains(names[f])) continue;
                        auto const& fj = (*uvFaces)[names[f]];
                        if (!fj.is_object() || !fj.contains("uv") || !fj["uv"].is_array() || fj["uv"].size() < 2) continue;
                        rects[f][0] = fj["uv"][0].get<float>();
                        rects[f][1] = fj["uv"][1].get<float>();
                        if (fj.contains("uv_size") && fj["uv_size"].is_array() && fj["uv_size"].size() >= 2) {
                            rects[f][2] = fj["uv_size"][0].get<float>();
                            rects[f][3] = fj["uv_size"][1].get<float>();
                        } else {
                            rects[f][2] = f < 2 ? d : w;
                            rects[f][3] = f < 2 ? h : (f < 4 ? d : h);
                        }
                    }
                } else if (mirror) {
                    for (int q = 0; q < 4; ++q) std::swap(rects[0][q], rects[1][q]);
                    for (auto& r : rects) {
                        r[0] += r[2];
                        r[2] = -r[2];
                    }
                }
                std::memcpy(cube.uv, rects, sizeof rects);
                model.cubes.push_back(cube);
            }
        };

        /// Bones of a geometry with the bones of its parent geometry merged in (a child bone replaces the parent's of the same name).
        std::vector<nlohmann::json> collectBones(EntIndex const& ix, GeoDef const& g, int depth = 0) {
            std::vector<nlohmann::json> out;
            if (!g.parent.empty() && depth < 4) {
                auto p = ix.geo.find(g.parent);
                if (p != ix.geo.end()) out = collectBones(ix, p->second, depth + 1);
            }
            if (!g.bones.is_array()) return out;
            // a bone whose cubes are all inflated is an outer layer (the sheep's wool): it is drawn on top of the parent's bone, not instead of it
            auto layered = [](nlohmann::json const& bone) {
                if (!bone.contains("cubes") || !bone["cubes"].is_array() || bone["cubes"].empty()) return false;
                const bool boneInflate = bone.contains("inflate") && bone["inflate"].is_number() && bone["inflate"].get<float>() > 0.f;
                for (auto const& c : bone["cubes"]) {
                    const bool cubeInflate = c.is_object() && c.contains("inflate") && c["inflate"].is_number() && c["inflate"].get<float>() > 0.f;
                    if (!cubeInflate && !boneInflate) return false;
                }
                return true;
            };
            for (auto const& b : g.bones) {
                if (!b.is_object() || !b.contains("name") || !b["name"].is_string()) continue;
                const std::string nm = lower(b["name"].get<std::string>());
                bool replaced = false;
                for (auto& o : out) {
                    if (lower(o["name"].get<std::string>()) == nm) {
                        if (layered(b) && !layered(o) && o.contains("cubes") && o["cubes"].is_array() && !o["cubes"].empty()) break; // keep both
                        o = b;
                        replaced = true;
                        break;
                    }
                }
                if (!replaced) out.push_back(b);
            }
            return out;
        }

        /// Parts the game only shows in some situations (saddle, bridle, chests, mule ears, armour ...). The recording has no such state, so they stay out.
        bool conditionalBone(std::string const& n) {
            for (char const* part : { "saddle", "bridle", "reins", "mule", "armor", "helmet", "leash", "brim" }) {
                if (n.find(part) != std::string::npos) return true;
            }
            for (char const* exact : { "bagl", "bagr", "bitl", "bitr", "chest1", "chest2", "chestl", "chestr" }) {
                if (n == exact) return true;
            }
            return false;
        }

        bool buildModelFromGeometry(EntIndex const& ix, GeoDef const& g, float scale, WModel& out) {
            auto bones = collectBones(ix, g);
            if (bones.empty() || bones.size() > 400) return false;
            std::vector<BoneX> bx(bones.size());
            std::map<std::string, int> byName;
            for (size_t i = 0; i < bones.size(); ++i) byName[lower(bones[i]["name"].get<std::string>())] = static_cast<int>(i);

            std::function<void(int, int)> resolve = [&](int i, int depth) {
                BoneX& b = bx[static_cast<size_t>(i)];
                if (b.done) return;
                if (b.busy || depth > 24) {
                    b.done = true; // a cycle: treated as a root
                    return;
                }
                b.busy = true;
                auto const& bj = bones[static_cast<size_t>(i)];
                M3 P;
                float pt[3] = { 0, 0, 0 };
                if (bj.contains("parent") && bj["parent"].is_string()) {
                    auto it = byName.find(lower(bj["parent"].get<std::string>()));
                    if (it != byName.end() && it->second != i) {
                        resolve(it->second, depth + 1);
                        P = bx[static_cast<size_t>(it->second)].pr;
                        std::memcpy(pt, bx[static_cast<size_t>(it->second)].pt, sizeof pt);
                    }
                }
                float pv[3] = { 0, 0, 0 }, rot[3] = { 0, 0, 0 };
                jvec(bj, "pivot", pv);
                const bool inherited = jvec(bj, "rotation", rot);
                if (!inherited) jvec(bj, "bind_pose_rotation", rot);
                const M3 Rb = fileRotation(rot[0], rot[1], rot[2]);
                float rp[3];
                apply(Rb, pv, rp);
                const float local[3] = { pv[0] - rp[0], pv[1] - rp[1], pv[2] - rp[2] };
                b.r = mul(P, Rb);
                float lt[3];
                apply(P, local, lt);
                for (int q = 0; q < 3; ++q) b.t[q] = lt[q] + pt[q];
                if (inherited) {
                    b.pr = b.r;
                    std::memcpy(b.pt, b.t, sizeof b.pt);
                } else {
                    b.pr = P;
                    std::memcpy(b.pt, pt, sizeof b.pt);
                }
                b.done = true;
                b.busy = false;
            };

            ModelBuilder mb;
            mb.k = scale / 16.f;
            float tw = g.texW, th = g.texH;
            for (GeoDef const* p = &g; (tw <= 0.f || th <= 0.f) && !p->parent.empty();) { // a child without a size takes its parent's
                auto it = ix.geo.find(p->parent);
                if (it == ix.geo.end()) break;
                p = &it->second;
                if (tw <= 0.f) tw = p->texW;
                if (th <= 0.f) th = p->texH;
            }
            mb.model.texW = tw > 0.f ? tw : 0.f; // 0: filled in with the texture's own size
            mb.model.texH = th > 0.f ? th : 0.f;
            for (size_t i = 0; i < bones.size(); ++i) {
                auto const& bj = bones[i];
                if (bj.contains("neverRender") && bj["neverRender"].is_boolean() && bj["neverRender"].get<bool>()) continue;
                if (!bj.contains("cubes") || !bj["cubes"].is_array()) continue;
                if (conditionalBone(lower(bones[i]["name"].get<std::string>()))) continue;
                resolve(static_cast<int>(i), 0);
                // villagers / illagers / witches: the "arms" bone holds the folded arms and, as extra cubes, the raised ones (hidden at rest)
                const size_t cubeLimit = (lower(bones[i]["name"].get<std::string>()) == "arms" && bj["cubes"].size() >= 3) ? 1u : bj["cubes"].size();
                const bool boneMirror = bj.contains("mirror") && bj["mirror"].is_boolean() && bj["mirror"].get<bool>();
                const float boneInflate = jnum(bj, "inflate", 0.f);
                size_t cubeNo = 0;
                for (auto const& cj : bj["cubes"]) {
                    if (cubeNo++ >= cubeLimit) break;
                    float o[3], sz[3];
                    if (!jvec(cj, "origin", o) || !jvec(cj, "size", sz)) continue;
                    float uv[2] = { 0, 0 };
                    nlohmann::json const* faces = nullptr;
                    if (cj.contains("uv")) {
                        if (cj["uv"].is_array() && cj["uv"].size() >= 2 && cj["uv"][0].is_number()) {
                            uv[0] = cj["uv"][0].get<float>();
                            uv[1] = cj["uv"][1].get<float>();
                        } else if (cj["uv"].is_object()) {
                            faces = &cj["uv"];
                        }
                    }
                    const bool mirror = (cj.contains("mirror") && cj["mirror"].is_boolean()) ? cj["mirror"].get<bool>() : boneMirror;
                    float cr[3] = { 0, 0, 0 }, cp[3] = { 0, 0, 0 };
                    const bool hasRot = jvec(cj, "rotation", cr);
                    const bool hasPivot = jvec(cj, "pivot", cp);
                    mb.addCube(o, sz, jnum(cj, "inflate", boneInflate), uv, faces, mirror, bx[i].r, bx[i].t, hasRot ? cr : nullptr,
                               hasPivot ? cp : nullptr);
                }
            }
            if (mb.model.cubes.empty() || mb.model.cubes.size() > 600) return false;

            float rad = 0.f, hgt = 0.f;
            for (auto const& c : mb.model.cubes) {
                for (int sx = -1; sx <= 1; sx += 2) {
                    for (int sy = -1; sy <= 1; sy += 2) {
                        for (int sz2 = -1; sz2 <= 1; sz2 += 2) {
                            const float q[3] = { sx * c.h[0], sy * c.h[1], sz2 * c.h[2] };
                            float p[3];
                            for (int i = 0; i < 3; ++i) p[i] = c.c[i] + c.m[0 * 3 + i] * q[0] + c.m[1 * 3 + i] * q[1] + c.m[2 * 3 + i] * q[2];
                            rad = std::max(rad, std::sqrt(p[0] * p[0] + p[2] * p[2]));
                            hgt = std::max(hgt, p[1]);
                        }
                    }
                }
            }
            mb.model.radius = std::max(0.3f, rad);
            mb.model.height = std::max(0.3f, hgt);
            out = std::move(mb.model);
            return true;
        }

        void addPlayerBox(WModel& model, float const o[3], float const sz[3], float u, float v, float inflate) {
            ModelBuilder mb;
            mb.k = 0.9375f / 16.f; // players are drawn at 15/16 of the model size
            const float uv[2] = { u, v };
            const M3 identity;
            const float t0[3] = { 0, 0, 0 };
            mb.addCube(o, sz, inflate, uv, nullptr, false, identity, t0, nullptr, nullptr);
            model.cubes.push_back(mb.model.cubes.back());
        }

        std::string stripExt(std::string path) {
            path = lower(path);
            for (auto& c : path) {
                if (c == '\\') c = '/';
            }
            for (char const* ext : { ".png", ".tga" }) {
                if (endsWith(path, ext)) path.resize(path.size() - 4);
            }
            return path;
        }

    } // namespace

    WModel buildPlayerModel(bool slim) {
        WModel m;
        m.texW = 64.f;
        m.texH = 64.f;
        const float armW = slim ? 3.f : 4.f;
        struct Part {
            float o[3], sz[3], u, v, inflate;
        };
        const Part parts[] = {
            { { -4, 24, -4 }, { 8, 8, 8 }, 0, 0, 0.f },                   // head
            { { -4, 12, -2 }, { 8, 12, 4 }, 16, 16, 0.f },                // body
            { { -4 - armW, 12, -2 }, { armW, 12, 4 }, 40, 16, 0.f },      // right arm
            { { 4, 12, -2 }, { armW, 12, 4 }, 32, 48, 0.f },              // left arm
            { { -4, 0, -2 }, { 4, 12, 4 }, 0, 16, 0.f },                  // right leg
            { { 0, 0, -2 }, { 4, 12, 4 }, 16, 48, 0.f },                  // left leg
            { { -4, 24, -4 }, { 8, 8, 8 }, 32, 0, 0.5f },                 // hat
            { { -4, 12, -2 }, { 8, 12, 4 }, 16, 32, 0.25f },              // jacket
            { { -4 - armW, 12, -2 }, { armW, 12, 4 }, 40, 32, 0.25f },    // right sleeve
            { { 4, 12, -2 }, { armW, 12, 4 }, 48, 48, 0.25f },            // left sleeve
            { { -4, 0, -2 }, { 4, 12, 4 }, 0, 32, 0.25f },                // right trousers
            { { 0, 0, -2 }, { 4, 12, 4 }, 0, 48, 0.25f },                 // left trousers
        };
        for (auto const& p : parts) addPlayerBox(m, p.o, p.sz, p.u, p.v, p.inflate);
        m.radius = 0.6f;
        m.height = 32.f * 0.9375f / 16.f + 0.1f;
        return m;
    }

    WImage normalizeSkin(ReplaySkin const& skin) {
        WImage out;
        const int w = skin.width, h = skin.height;
        if (w < 32 || h < 16 || skin.px.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) return out;
        const int unit = std::max(1, w / 64);
        out.w = 64 * unit;
        out.h = 64 * unit;
        out.px.assign(static_cast<size_t>(out.w) * static_cast<size_t>(out.h), 0u);
        const int copyH = std::min(h, out.h);
        for (int y = 0; y < copyH; ++y) {
            std::memcpy(&out.px[static_cast<size_t>(y) * static_cast<size_t>(out.w)], &skin.px[static_cast<size_t>(y) * static_cast<size_t>(w)],
                        static_cast<size_t>(std::min(w, out.w)) * sizeof(uint32_t));
        }
        auto px = [&](int x, int y) -> uint32_t& { return out.px[static_cast<size_t>(y) * static_cast<size_t>(out.w) + static_cast<size_t>(x)]; };
        const bool legacy = h * 2 <= w + 1 && h * 2 >= w - 1;
        if (legacy) {
            // old 64 x 32 skin: the left arm and leg are the right ones, mirrored
            auto copyFlipped = [&](int sx, int sy, int dx, int dy, int rw, int rh) {
                for (int y = 0; y < rh; ++y) {
                    for (int x = 0; x < rw; ++x) px(dx + x, dy + y) = px(sx + rw - 1 - x, sy + y);
                }
            };
            auto limb = [&](int su, int sv, int du, int dv) {
                const int d4 = 4 * unit, h12 = 12 * unit;
                copyFlipped((su + 4) * unit, sv * unit, (du + 4) * unit, dv * unit, d4, d4);                 // top
                copyFlipped((su + 8) * unit, sv * unit, (du + 8) * unit, dv * unit, d4, d4);                 // bottom
                copyFlipped(su * unit, (sv + 4) * unit, (du + 8) * unit, (dv + 4) * unit, d4, h12);          // right side -> left side
                copyFlipped((su + 8) * unit, (sv + 4) * unit, du * unit, (dv + 4) * unit, d4, h12);          // left side -> right side
                copyFlipped((su + 4) * unit, (sv + 4) * unit, (du + 4) * unit, (dv + 4) * unit, d4, h12);    // front
                copyFlipped((su + 12) * unit, (sv + 4) * unit, (du + 12) * unit, (dv + 4) * unit, d4, h12);  // back
            };
            limb(0, 16, 16, 48);  // leg
            limb(40, 16, 32, 48); // arm
        }
        // a skin whose face is entirely transparent stores no alpha channel at all: make everything opaque then
        bool faceEmpty = true;
        for (int y = 8 * unit; y < 16 * unit && faceEmpty; ++y) {
            for (int x = 8 * unit; x < 16 * unit; ++x) {
                if ((px(x, y) >> 24) != 0) {
                    faceEmpty = false;
                    break;
                }
            }
        }
        if (faceEmpty) {
            for (auto& p : out.px) p |= 0xFF000000u;
        }
        return out;
    }

    std::shared_ptr<ModelSet> buildModels(std::vector<std::pair<uint32_t, std::string>> const& types, fs::path packs) {
        auto set = std::make_shared<ModelSet>();
        try {
            ComScope com;
            ComPtr<IWICImagingFactory> wic;
            if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
                set->done.store(true, std::memory_order_release);
                return set;
            }
            if (packs.empty()) packs = findPacksDir();
            std::error_code ec;
            PackLists lists;
            try {
                lists = discoverUserPacks();
            } catch (...) {
            }

            EntIndex ix;
            for (auto const& g : lists.gap) indexEntitiesOfPack(g, ix);
            if (!packs.empty() && fs::is_directory(packs, ec)) {
                struct Pack {
                    std::array<int, 3> v;
                    fs::path dir;
                };
                std::vector<Pack> vanilla;
                for (auto const& entry : fs::directory_iterator(packs, ec)) {
                    if (!entry.is_directory(ec)) continue;
                    bool ok = false;
                    auto v = packVersion(entry.path().filename().string(), ok);
                    if (ok) vanilla.push_back({ v, entry.path() });
                }
                std::sort(vanilla.begin(), vanilla.end(), [](Pack const& a, Pack const& b) { return a.v < b.v; });
                for (auto const& pk : vanilla) indexEntitiesOfPack(pk.dir, ix);
            }
            for (auto const& a : lists.active) indexEntitiesOfPack(a, ix);

            std::map<std::string, int> imageCache;
            auto loadImage = [&](Blob const& blob) -> WImage {
                WImage img;
                std::vector<uint8_t> data;
                std::vector<uint32_t> px;
                int w = 0, h = 0;
                if (readBlob(blob, data) && (blob.tga ? decodeTga(data, px, w, h) : decodePng(wic.Get(), data, px, w, h))) {
                    img.w = w;
                    img.h = h;
                    img.px = std::move(px);
                }
                return img;
            };
            auto locate = [&](std::string const& key, fs::path const& packDir, Blob& blob) -> bool {
                if (auto it = ix.tex.find(key); it != ix.tex.end()) {
                    blob = it->second;
                    return true;
                }
                for (char const* ext : { ".png", ".tga" }) {
                    fs::path f = packDir / pathFromUtf8(key + ext);
                    if (fs::is_regular_file(f, ec)) {
                        blob = Blob { f, 0, 0, std::strcmp(ext, ".tga") == 0, false };
                        return true;
                    }
                }
                return false;
            };
            auto textureFor = [&](EntDef const& def) -> int {
                if (def.texture.empty()) return -1;
                std::string key = stripExt(def.texture);
                for (auto const& l : def.layers) key += "+" + stripExt(l);
                if (auto it = imageCache.find(key); it != imageCache.end()) return it->second;
                Blob blob;
                int result = -1;
                if (locate(stripExt(def.texture), def.packDir, blob)) {
                    WImage img = loadImage(blob);
                    if (img.w > 0 && img.h > 0) {
                        for (auto const& l : def.layers) {
                            Blob lb;
                            if (!locate(stripExt(l), def.packDir, lb)) continue;
                            WImage over = loadImage(lb);
                            if (over.w != img.w || over.h != img.h) continue;
                            for (size_t p = 0; p < img.px.size(); ++p) { // source-over
                                const uint32_t s = over.px[p], d = img.px[p];
                                const uint32_t sa = s >> 24;
                                if (sa == 0) continue;
                                if (sa == 255 || (d >> 24) == 0) {
                                    img.px[p] = s;
                                    continue;
                                }
                                const uint32_t da = d >> 24;
                                const uint32_t oa = sa + da * (255 - sa) / 255;
                                uint32_t out = oa << 24;
                                for (int sh = 0; sh <= 16; sh += 8) {
                                    const uint32_t sc = (s >> sh) & 255, dc = (d >> sh) & 255;
                                    out |= ((sc * sa + dc * da * (255 - sa) / 255) / std::max(1u, oa)) << sh;
                                }
                                img.px[p] = out;
                            }
                        }
                        set->images.push_back(std::move(img));
                        result = static_cast<int>(set->images.size()) - 1;
                    }
                }
                imageCache[key] = result;
                return result;
            };

            // the game's own default skins for players without a recorded one
            for (int i = 0; i < 2; ++i) {
                // current game: entity/steve + entity/alex; older ones: entity/char
                auto it = ix.tex.find(i == 0 ? "textures/entity/steve" : "textures/entity/alex");
                if (i == 0 && it == ix.tex.end()) it = ix.tex.find("textures/entity/char");
                if (it == ix.tex.end()) continue;
                WImage img = loadImage(it->second);
                if (img.w < 32 || img.h < 16) continue;
                ReplaySkin sk;
                sk.width = static_cast<uint16_t>(img.w);
                sk.height = static_cast<uint16_t>(img.h);
                sk.px = std::move(img.px);
                WImage n = normalizeSkin(sk);
                if (n.w > 0) {
                    set->images.push_back(std::move(n));
                    set->defaultSkin[i] = static_cast<int32_t>(set->images.size()) - 1;
                }
            }

            std::map<std::string, int> modelCache; // entity identifier -> model
            for (auto const& [type, rawName] : types) {
                std::string name = lower(rawName);
                if (name.find(':') == std::string::npos) name = "minecraft:" + name;
                if (auto c = modelCache.find(name); c != modelCache.end()) {
                    set->byType.emplace_back(type, c->second);
                    continue;
                }
                int modelIndex = -1;
                auto ent = ix.ents.find(name);
                if (ent != ix.ents.end()) {
                    auto geo = ix.geo.find(ent->second.geometry);
                    if (geo != ix.geo.end()) {
                        WModel model;
                        if (buildModelFromGeometry(ix, geo->second, 1.f, model)) {
                            model.image = textureFor(ent->second);
                            if (model.image >= 0) {
                                auto const& tex = set->images[static_cast<size_t>(model.image)];
                                if (model.texW <= 0.f) model.texW = static_cast<float>(tex.w); // the geometry gives no size: uv are texture pixels
                                if (model.texH <= 0.f) model.texH = static_cast<float>(tex.h);
                                set->models.push_back(std::move(model));
                                modelIndex = static_cast<int>(set->models.size()) - 1;
                                ++set->resolvedTypes;
                            }
                        }
                    }
                }
                modelCache[name] = modelIndex;
                set->byType.emplace_back(type, modelIndex);
            }
            std::sort(set->byType.begin(), set->byType.end());
        } catch (...) {
            // models are optional: the viewer draws boxes for what is missing
        }
        set->done.store(true, std::memory_order_release);
        return set;
    }

    std::shared_ptr<ModelSet> buildModelsAsync(std::vector<std::pair<uint32_t, std::string>> types, fs::path packs) {
        auto set = std::make_shared<ModelSet>();
        std::thread([set, types = std::move(types), packs = std::move(packs)]() mutable {
            auto built = buildModels(types, packs);
            set->models = std::move(built->models);
            set->images = std::move(built->images);
            set->byType = std::move(built->byType);
            set->defaultSkin[0] = built->defaultSkin[0];
            set->defaultSkin[1] = built->defaultSkin[1];
            set->resolvedTypes = built->resolvedTypes;
            set->done.store(true, std::memory_order_release);
        }).detach();
        return set;
    }


} // namespace ios
