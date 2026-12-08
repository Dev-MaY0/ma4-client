#include "ReplayWorldExport.h"

#include "ReplayWorldTemplate.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <system_error>
#include <vector>

// Writes the empty "Ma4Replay" world: level.dat (8-byte header + little endian NBT, from a game-made template) and a LevelDB written
// as a write-ahead log (MANIFEST + one 000003.log of WriteBatch records) that only holds the bookkeeping keys. Packet replay fills
// the world with the recorded chunks / mobs / players at runtime, so the world itself stays empty.

namespace replayexport {
    namespace {
        namespace fs = std::filesystem;

        // ------------------------------------------------------------------ bytes
        struct Bytes {
            std::vector<uint8_t> v;
            void u8(uint32_t x) { v.push_back(static_cast<uint8_t>(x)); }
            void u16(uint32_t x) { u8(x), u8(x >> 8); }
            void u32(uint32_t x) { u16(x), u16(x >> 16); }
            void u64(uint64_t x) { u32(static_cast<uint32_t>(x)), u32(static_cast<uint32_t>(x >> 32)); }
            void raw(const void* p, size_t n) {
                auto* b = static_cast<const uint8_t*>(p);
                v.insert(v.end(), b, b + n);
            }
            void str16(std::string const& s) { u16(static_cast<uint32_t>(s.size())), raw(s.data(), s.size()); }
            void varint(uint32_t x) {
                while (x >= 0x80) u8((x & 0x7F) | 0x80), x >>= 7;
                u8(x);
            }
        };

        std::string toUtf8(std::wstring const& w) {
            std::string out;
            for (size_t i = 0; i < w.size(); ++i) {
                uint32_t c = static_cast<uint32_t>(w[i]);
                if (c >= 0xD800 && c < 0xDC00 && i + 1 < w.size() && static_cast<uint32_t>(w[i + 1]) >= 0xDC00 && static_cast<uint32_t>(w[i + 1]) < 0xE000) {
                    c = 0x10000 + ((c - 0xD800) << 10) + (static_cast<uint32_t>(w[++i]) - 0xDC00);
                }
                if (c < 0x80) {
                    out += static_cast<char>(c);
                } else if (c < 0x800) {
                    out += static_cast<char>(0xC0 | (c >> 6));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                } else if (c < 0x10000) {
                    out += static_cast<char>(0xE0 | (c >> 12));
                    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                } else {
                    out += static_cast<char>(0xF0 | (c >> 18));
                    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
                    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
                    out += static_cast<char>(0x80 | (c & 0x3F));
                }
            }
            return out;
        }

        bool writeFile(fs::path const& p, const void* data, size_t n) {
            std::ofstream f(p, std::ios::binary | std::ios::trunc);
            if (!f) return false;
            f.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
            return static_cast<bool>(f);
        }

        // ------------------------------------------------------------------ NBT tree (Bedrock: little endian)
        struct Tag {
            uint8_t type = 0;
            std::string name;
            int64_t i = 0;             // byte / short / int / long, and the element count of arrays
            double d = 0;              // float / double
            std::string s;
            std::vector<uint8_t> raw;  // payload of byte / int / long arrays
            uint8_t elem = 0;          // element type of a list
            std::vector<Tag> kids;     // compound children / list elements
        };

        struct Reader {
            const uint8_t* p;
            size_t n;
            size_t o = 0;
            bool bad = false;
            bool need(size_t k) {
                if (o + k > n) bad = true;
                return !bad;
            }
            uint64_t le(int bytes) {
                if (!need(static_cast<size_t>(bytes))) return 0;
                uint64_t r = 0;
                for (int k = 0; k < bytes; ++k) r |= static_cast<uint64_t>(p[o + static_cast<size_t>(k)]) << (8 * k);
                o += static_cast<size_t>(bytes);
                return r;
            }
            std::string str() {
                size_t len = static_cast<size_t>(le(2));
                if (!need(len)) return {};
                std::string s(reinterpret_cast<const char*>(p + o), len);
                o += len;
                return s;
            }
        };

        void readPayload(Reader& r, Tag& t, int depth);

        void readCompound(Reader& r, Tag& t, int depth) {
            while (!r.bad) {
                const uint8_t ty = static_cast<uint8_t>(r.le(1));
                if (r.bad || ty == 0) return;
                Tag k;
                k.type = ty;
                k.name = r.str();
                readPayload(r, k, depth + 1);
                t.kids.push_back(std::move(k));
            }
        }

        void readPayload(Reader& r, Tag& t, int depth) {
            if (depth > 64) {
                r.bad = true;
                return;
            }
            switch (t.type) {
            case 1: t.i = static_cast<int8_t>(r.le(1)); break;
            case 2: t.i = static_cast<int16_t>(r.le(2)); break;
            case 3: t.i = static_cast<int32_t>(r.le(4)); break;
            case 4: t.i = static_cast<int64_t>(r.le(8)); break;
            case 5: {
                const uint32_t bits = static_cast<uint32_t>(r.le(4));
                float f;
                std::memcpy(&f, &bits, 4);
                t.d = f;
                break;
            }
            case 6: {
                const uint64_t bits = r.le(8);
                std::memcpy(&t.d, &bits, 8);
                break;
            }
            case 7:
            case 11:
            case 12: {
                const int per = t.type == 7 ? 1 : (t.type == 11 ? 4 : 8);
                t.i = static_cast<int32_t>(r.le(4));
                const size_t len = static_cast<size_t>(std::max<int64_t>(t.i, 0)) * static_cast<size_t>(per);
                if (!r.need(len)) return;
                t.raw.assign(r.p + r.o, r.p + r.o + len);
                r.o += len;
                break;
            }
            case 8: t.s = r.str(); break;
            case 9: {
                t.elem = static_cast<uint8_t>(r.le(1));
                const int32_t count = static_cast<int32_t>(r.le(4));
                for (int32_t k = 0; k < count && !r.bad; ++k) {
                    Tag e;
                    e.type = t.elem;
                    readPayload(r, e, depth + 1);
                    t.kids.push_back(std::move(e));
                }
                break;
            }
            case 10: readCompound(r, t, depth); break;
            default: r.bad = true; break;
            }
        }

        void writePayload(Bytes& b, Tag const& t) {
            switch (t.type) {
            case 1: b.u8(static_cast<uint32_t>(t.i)); break;
            case 2: b.u16(static_cast<uint32_t>(t.i)); break;
            case 3: b.u32(static_cast<uint32_t>(t.i)); break;
            case 4: b.u64(static_cast<uint64_t>(t.i)); break;
            case 5: {
                const float f = static_cast<float>(t.d);
                uint32_t bits;
                std::memcpy(&bits, &f, 4);
                b.u32(bits);
                break;
            }
            case 6: {
                uint64_t bits;
                std::memcpy(&bits, &t.d, 8);
                b.u64(bits);
                break;
            }
            case 7:
            case 11:
            case 12: b.u32(static_cast<uint32_t>(t.i)), b.raw(t.raw.data(), t.raw.size()); break;
            case 8: b.str16(t.s); break;
            case 9:
                b.u8(t.elem);
                b.u32(static_cast<uint32_t>(t.kids.size()));
                for (auto const& e : t.kids) writePayload(b, e);
                break;
            case 10:
                for (auto const& k : t.kids) {
                    b.u8(k.type);
                    b.str16(k.name);
                    writePayload(b, k);
                }
                b.u8(0);
                break;
            default: break;
            }
        }

        Tag* child(Tag& compound, const char* name) {
            for (auto& k : compound.kids) {
                if (k.name == name) return &k;
            }
            return nullptr;
        }

        /// Sets an integer-like tag (creating it with `type` when the template does not have it).
        void setInt(Tag& compound, const char* name, uint8_t type, int64_t value) {
            Tag* t = child(compound, name);
            if (!t) {
                compound.kids.emplace_back();
                t = &compound.kids.back();
                t->name = name;
                t->type = type;
            }
            t->i = value;
        }

        void setString(Tag& compound, const char* name, std::string const& value) {
            Tag* t = child(compound, name);
            if (!t) {
                compound.kids.emplace_back();
                t = &compound.kids.back();
                t->name = name;
                t->type = 8;
            }
            t->s = value;
        }

        // ------------------------------------------------------------------ LevelDB write-ahead log
        uint32_t crc32c(const uint8_t* p, size_t n, uint32_t crc = 0) {
            static const auto table = [] {
                std::array<uint32_t, 256> t {};
                for (uint32_t i = 0; i < 256; ++i) {
                    uint32_t c = i;
                    for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0x82F63B78u : c >> 1;
                    t[i] = c;
                }
                return t;
            }();
            crc ^= 0xFFFFFFFFu;
            for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
            return crc ^ 0xFFFFFFFFu;
        }

        /// The record framing of leveldb/db/log_writer.cc (32 KiB blocks, 7 byte headers).
        class LogWriter {
        public:
            std::vector<uint8_t> out;

            void add(const uint8_t* data, size_t size) {
                constexpr size_t kBlock = 32768, kHeader = 7;
                bool begin = true;
                size_t left = size;
                do {
                    const size_t leftover = kBlock - blockOffset_;
                    if (leftover < kHeader) {
                        out.insert(out.end(), leftover, 0);
                        blockOffset_ = 0;
                    }
                    const size_t avail = kBlock - blockOffset_ - kHeader;
                    const size_t frag = std::min(left, avail);
                    const bool end = frag == left;
                    const uint8_t type = begin && end ? 1 : (begin ? 2 : (end ? 4 : 3)); // full / first / middle / last
                    emit(type, data + (size - left), frag);
                    left -= frag;
                    begin = false;
                } while (left > 0);
            }

        private:
            size_t blockOffset_ = 0;

            void emit(uint8_t type, const uint8_t* p, size_t n) {
                uint32_t crc = crc32c(&type, 1);
                crc = crc32c(p, n, crc);
                crc = ((crc >> 15) | (crc << 17)) + 0xA282EAD8u; // masked
                Bytes h;
                h.u32(crc);
                h.u16(static_cast<uint32_t>(n));
                h.u8(type);
                out.insert(out.end(), h.v.begin(), h.v.end());
                out.insert(out.end(), p, p + n);
                blockOffset_ += 7 + n;
            }
        };

        /// Collects key / value pairs into WriteBatch records (a few hundred KiB each) and appends them to the log.
        class BatchSink {
        public:
            explicit BatchSink(LogWriter& log) : log_(log) {}
            ~BatchSink() { flush(); }

            void put(std::vector<uint8_t> const& key, const uint8_t* value, size_t size) {
                body_.u8(1);
                body_.varint(static_cast<uint32_t>(key.size()));
                body_.raw(key.data(), key.size());
                body_.varint(static_cast<uint32_t>(size));
                body_.raw(value, size);
                ++count_;
                if (body_.v.size() > 256 * 1024) flush();
            }
            void put(std::vector<uint8_t> const& key, std::vector<uint8_t> const& value) { put(key, value.data(), value.size()); }
            void put(std::string const& key, const uint8_t* value, size_t size) { put(std::vector<uint8_t>(key.begin(), key.end()), value, size); }

            void flush() {
                if (count_ == 0) return;
                Bytes rec;
                rec.u64(seq_);
                rec.u32(count_);
                rec.raw(body_.v.data(), body_.v.size());
                log_.add(rec.v.data(), rec.v.size());
                seq_ += count_;
                count_ = 0;
                body_.v.clear();
            }

        private:
            LogWriter& log_;
            Bytes body_;
            uint32_t count_ = 0;
            uint64_t seq_ = 1;
        };

        // The preset the game saved for "The Void" would put a stone platform into the world; the replay world wants nothing at all.
        const char* kVoidLayers = "{\"biome_id\":1,\"block_layers\":[{\"block_name\":\"minecraft:air\",\"count\":1}],\"encoding_version\":6,"
                                  "\"structure_options\":null,\"structure_version\":1,\"world_version\":\"version.post_1_18\"}\n";

        std::wstring envVar(const wchar_t* name) {
            wchar_t* raw = nullptr;
            size_t len = 0;
            std::wstring out;
            if (_wdupenv_s(&raw, &len, name) == 0 && raw) out = raw;
            std::free(raw);
            return out;
        }
    } // namespace

    Result writeEmptyWorld(fs::path const& worldsDir, std::wstring const& folderName, std::wstring const& levelName) {
        Result res;
        std::error_code ec;
        const int64_t nowSec = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (folderName.empty() || folderName.find_first_of(L"/\\:") != std::wstring::npos) {
            res.error = "invalid folder name";
            return res;
        }
        const fs::path folder = worldsDir / folderName;
        // an earlier replay in the same folder: only ever overwrite what this code wrote
        if (fs::exists(folder, ec) && !isReplayWorld(folder)) {
            res.error = "refusing to overwrite a folder that is not a replay world";
            return res;
        }
        fs::remove_all(folder / "db", ec);
        fs::create_directories(folder / "db", ec);
        if (ec) {
            res.error = "cannot create " + folder.string() + ": " + ec.message();
            return res;
        }
        res.folder = folder;

        // ---- level.dat
        {
            Reader r { tmpl::kLevelDatNbt, sizeof tmpl::kLevelDatNbt };
            Tag root;
            root.type = static_cast<uint8_t>(r.le(1));
            root.name = r.str();
            readPayload(r, root, 0);
            if (r.bad || root.type != 10) {
                res.error = "the embedded level.dat template is damaged";
                return res;
            }
            const std::string name = toUtf8(levelName);
            setString(root, "LevelName", name);
            setInt(root, "LastPlayed", 4, nowSec);
            setInt(root, "RandomSeed", 4, 0);
            setInt(root, "SpawnX", 3, 0);
            setInt(root, "SpawnY", 3, 100);
            setInt(root, "SpawnZ", 3, 0);
            setInt(root, "Time", 4, 6000);
            setInt(root, "currentTick", 4, 6000);
            setInt(root, "GameType", 3, 1);
            // easy, not peaceful: peaceful removes every hostile mob of the replay
            setInt(root, "Difficulty", 3, 1);
            setInt(root, "spawnradius", 3, 0);
            setInt(root, "commandsEnabled", 1, 1);
            setInt(root, "cheatsEnabled", 1, 1);
            setInt(root, "hasBeenLoadedInCreative", 1, 1);
            setInt(root, "dodaylightcycle", 1, 0);
            setInt(root, "doweathercycle", 1, 0);
            setInt(root, "domobspawning", 1, 0);
            setInt(root, "spawnMobs", 1, 0);
            setInt(root, "mobgriefing", 1, 0);
            setInt(root, "showcoordinates", 1, 1);
            setInt(root, "rainLevel", 5, 0);
            setInt(root, "lightningLevel", 5, 0);
            setString(root, "FlatWorldLayers", kVoidLayers);

            Bytes body;
            body.u8(root.type);
            body.str16(root.name);
            writePayload(body, root);
            Bytes file;
            file.u32(static_cast<uint32_t>(tmpl::kLevelDatVersion));
            file.u32(static_cast<uint32_t>(body.v.size()));
            file.raw(body.v.data(), body.v.size());
            if (!writeFile(folder / "level.dat", file.v.data(), file.v.size())) {
                res.error = "cannot write level.dat";
                return res;
            }
            if (!writeFile(folder / "levelname.txt", name.data(), name.size())) {
                res.error = "cannot write levelname.txt";
                return res;
            }
        }
        const char* emptyList = "[]\n";
        fs::remove_all(folder / "behavior_packs", ec);
        fs::remove_all(folder / "resource_packs", ec);
        writeFile(folder / "world_resource_packs.json", emptyList, 3);
        writeFile(folder / "world_behavior_packs.json", emptyList, 3);
        {
            const std::string marker = "{\"made_by\":\"ma4 Client\",\"kind\":\"replay\",\"created\":" + std::to_string(nowSec) + "}\n";
            writeFile(folder / "ma4_replay.json", marker.data(), marker.size());
        }

        // ---- db
        {
            const std::string current = "MANIFEST-000002\n";
            writeFile(folder / "db" / "CURRENT", current.data(), current.size());

            LogWriter manifest;
            {
                Bytes cmp;
                cmp.u8(1); // comparator
                const std::string cn = "leveldb.BytewiseComparator";
                cmp.varint(static_cast<uint32_t>(cn.size()));
                cmp.raw(cn.data(), cn.size());
                manifest.add(cmp.v.data(), cmp.v.size());
                Bytes ver;
                ver.u8(2), ver.varint(3); // log number
                ver.u8(9), ver.varint(0); // previous log number
                ver.u8(3), ver.varint(4); // next file number
                ver.u8(4), ver.varint(0); // last sequence
                manifest.add(ver.v.data(), ver.v.size());
            }
            writeFile(folder / "db" / "MANIFEST-000002", manifest.out.data(), manifest.out.size());

            LogWriter log;
            {
                BatchSink sink(log);
                for (auto const& e : tmpl::kDbEntries) sink.put(std::string(e.key), e.data, e.size);
            }
            if (!writeFile(folder / "db" / "000003.log", log.out.data(), log.out.size())) {
                res.error = "cannot write the world database";
                return res;
            }
        }
        res.ok = true;
        return res;
    }

    bool isReplayWorld(fs::path const& folder) {
        std::error_code ec;
        return fs::is_regular_file(folder / "ma4_replay.json", ec) && fs::is_regular_file(folder / "level.dat", ec);
    }

    fs::path activeWorldsDir() {
        std::error_code ec;
        fs::path best;
        fs::file_time_type bestTime {};
        bool have = false;

        // GDK build: %APPDATA%\Minecraft Bedrock\Users\<account>\games\com.mojang. The account the game is signed in with
        // is the one whose options.txt was written last.
        const std::wstring appData = envVar(L"APPDATA");
        if (!appData.empty()) {
            const fs::path users = fs::path(appData) / L"Minecraft Bedrock" / L"Users";
            for (fs::directory_iterator it(users, ec), end; !ec && it != end; it.increment(ec)) {
                std::error_code e2;
                if (!it->is_directory(e2)) continue;
                const fs::path root = it->path() / L"games" / L"com.mojang";
                const fs::path worlds = root / L"minecraftWorlds";
                if (!fs::is_directory(worlds, e2)) continue;
                fs::file_time_type t = fs::last_write_time(root / L"minecraftpe" / L"options.txt", e2);
                if (e2) {
                    e2.clear();
                    t = fs::last_write_time(worlds, e2);
                    if (e2) continue;
                }
                if (!have || t > bestTime) {
                    have = true;
                    bestTime = t;
                    best = worlds;
                }
            }
        }
        if (have) return best;

        // older UWP build
        const std::wstring local = envVar(L"LOCALAPPDATA");
        if (!local.empty()) {
            const fs::path worlds = fs::path(local) / L"Packages" / L"Microsoft.MinecraftUWP_8wekyb3d8bbwe" / L"LocalState" /
                                    L"games" / L"com.mojang" / L"minecraftWorlds";
            if (fs::is_directory(worlds, ec)) return worlds;
        }
        return {};
    }

} // namespace replayexport
