#include "ReplayWorldExport.h"

#include "ReplayBlockStandIn.h"
#include "ReplayWorldTemplate.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <system_error>
#include <vector>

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

        // ------------------------------------------------------------------ chunks
        constexpr int32_t kBlockStateVersion = 18168865; // the "version" of every block palette entry the game wrote
        constexpr int kMinY = -64;

        bool isAirName(std::string const& n) { return n == "air" || (n.size() > 4 && n.compare(n.size() - 4, 4, "_air") == 0); }

        struct Chunk {
            std::map<int, std::vector<uint8_t>> sub; // subchunk index (y >> 4) -> encoded record
            std::array<int16_t, 256> height {};      // index x + 16 * z; topmost block y + 1 - minY (0 = empty column)
        };

        int bitsFor(size_t paletteSize) {
            if (paletteSize <= 2) return 1;
            if (paletteSize <= 4) return 2;
            if (paletteSize <= 8) return 3;
            if (paletteSize <= 16) return 4;
            if (paletteSize <= 32) return 5;
            if (paletteSize <= 64) return 6;
            if (paletteSize <= 256) return 8;
            return 16;
        }

        bool isLeavesName(std::string const& n) {
            return n.size() > 7 && n.compare(n.size() - 7, 7, "_leaves") == 0;
        }

        void writePaletteEntry(Bytes& b, std::string const& name) {
            b.u8(10); // compound
            b.str16("");
            b.u8(8);
            b.str16("name");
            b.str16(name);
            b.u8(10);
            b.str16("states");
            if (isLeavesName(name)) {
                // a replay world has no logs next to the leaves: without persistent_bit they would decay while you watch
                b.u8(1);
                b.str16("persistent_bit");
                b.u8(1);
                b.u8(1);
                b.str16("update_bit");
                b.u8(0);
            }
            b.u8(0);
            b.u8(3);
            b.str16("version");
            b.u32(static_cast<uint32_t>(kBlockStateVersion));
            b.u8(0);
        }

        /// One 16x16x16 section as a "version 9" SubChunkPrefix record. Returns false when it only holds air.
        bool encodeSubchunk(ios::ReplayWorld const& world, ios::ReplayWorldSection const& s, std::array<int16_t, 256>& height, Bytes& out,
                            uint64_t& blocks) {
            std::vector<std::string> names; // local palette (Bedrock block names)
            std::vector<int> localOf(world.palette.size(), -1);
            std::array<uint16_t, 4096> idx {};
            bool any = false;
            for (int lz = 0; lz < 16; ++lz) {
                for (int lx = 0; lx < 16; ++lx) {
                    for (int ly = 0; ly < 16; ++ly) {
                        const uint16_t id = s.ids[static_cast<size_t>((lz * 16 + lx) * 16 + ly)];
                        if (id == 0 || id >= world.palette.size() || localOf[id] == -2) continue;
                        if (localOf[id] < 0) {
                            if (isAirName(world.palette[id].name)) {
                                localOf[id] = -2;
                                continue;
                            }
                            std::string n = world.palette[id].name;
                            if (n.find(':') == std::string::npos) n = "minecraft:" + n;
                            if (n.compare(0, 10, "minecraft:") != 0) {
                                // a block of a server / add-on: the game would draw its "unknown block"; use a look-alike
                                n = standInFor(n).name;
                                if (n == "minecraft:air") {
                                    localOf[id] = -2;
                                    continue;
                                }
                            }
                            auto same = std::find(names.begin(), names.end(), n); // several look-alikes may share one block
                            if (same == names.end()) {
                                names.push_back(std::move(n));
                                same = names.end() - 1;
                            }
                            localOf[id] = static_cast<int>(same - names.begin()) + 1; // 0 is air
                        }
                        idx[static_cast<size_t>(lx * 256 + lz * 16 + ly)] = static_cast<uint16_t>(localOf[id]);
                        any = true;
                        ++blocks;
                        const int top = s.sy * 16 + ly + 1 - kMinY;
                        auto& h = height[static_cast<size_t>(lx + 16 * lz)];
                        if (top > h) h = static_cast<int16_t>(top);
                    }
                }
            }
            if (!any) return false;

            const size_t paletteSize = names.size() + 1;
            const int bits = bitsFor(paletteSize);
            const int per = 32 / bits;
            const size_t words = (4096 + static_cast<size_t>(per) - 1) / static_cast<size_t>(per);
            out.u8(9); // storage version
            out.u8(1); // one block storage
            out.u8(static_cast<uint32_t>(static_cast<int8_t>(s.sy)));
            out.u8(static_cast<uint32_t>(bits) << 1); // persistent (not runtime) palette
            for (size_t w = 0; w < words; ++w) {
                uint32_t word = 0;
                for (int k = 0; k < per; ++k) {
                    const size_t i = w * static_cast<size_t>(per) + static_cast<size_t>(k);
                    if (i < 4096) word |= static_cast<uint32_t>(idx[i]) << (k * bits);
                }
                out.u32(word);
            }
            out.u32(static_cast<uint32_t>(paletteSize));
            writePaletteEntry(out, "minecraft:air");
            for (auto const& n : names) writePaletteEntry(out, n);
            return true;
        }

        std::vector<uint8_t> chunkKey(int32_t cx, int32_t cz, uint8_t tag, int sub = -1000) {
            Bytes k;
            k.u32(static_cast<uint32_t>(cx));
            k.u32(static_cast<uint32_t>(cz));
            k.u8(tag);
            if (sub != -1000) k.u8(static_cast<uint32_t>(static_cast<int8_t>(sub)));
            return std::move(k.v);
        }

        std::string hex(uint64_t v) {
            char b[24];
            std::snprintf(b, sizeof b, "%llx", static_cast<unsigned long long>(v));
            return b;
        }

        // ------------------------------------------------------------------ playback pack (behavior pack with a script)
        // The recorded mobs and players are not stored in the world: a small @minecraft/server script spawns them and moves them along
        // the recorded paths (teleport every tick), so the replay runs inside the game with its own renderer.
        constexpr const char* kPackUuid = "5d8e2f94-3b1c-4a7e-9c60-1f2a8b7d4e03";
        constexpr size_t kMaxTracks = 160;
        constexpr float kSampleGap = 0.099f; // at most ~10 samples per second per entity
        constexpr float kLostGap = 1.5f;     // an entity that was not seen for this long starts a new track
        constexpr uint32_t kSelfId = 0xFFFFFFFFu;

        struct Sample {
            float t, x, y, z, yaw, pitch;
            // what the player entities need for their animation: walk amplitude 0..1, walk cycle angle (degrees, counted up without
            // wrapping so that it can be interpolated), and pose + 8 * "using an item" (see poseCode)
            float walk = 0.f, phase = 0.f;
            int pose = 0;
        };

        // pose codes of the `ma4:pose` property of the player entities
        constexpr int kPoseStand = 0, kPoseSneaking = 1, kPoseSprinting = 2, kPoseLying = 3, kPoseSitting = 4, kPoseUseBit = 8;

        int poseCode(uint8_t bits) {
            int c = kPoseStand;
            if (bits & ios::kPoseGlide || bits & ios::kPoseSwim) c = kPoseLying;
            else if (bits & ios::kPoseRide) c = kPoseSitting;
            else if (bits & ios::kPoseSneak) c = kPoseSneaking;
            else if (bits & ios::kPoseSprint) c = kPoseSprinting;
            if (bits & ios::kPoseUsing) c |= kPoseUseBit;
            return c;
        }
        struct Track {
            std::string type;
            std::string name;
            bool player = false;
            bool skinned = false; // `type` is one of the ma4:player_* entities (custom model + skin + walk animation)
            std::vector<Sample> s;
        };

        std::string jsString(std::string const& in) {
            std::string out = "\"";
            for (unsigned char c : in) {
                if (c == '"' || c == '\\') {
                    out += '\\';
                    out += static_cast<char>(c);
                } else if (c < 0x20) {
                    char b[8];
                    std::snprintf(b, sizeof b, "\\u%04x", c);
                    out += b;
                } else {
                    out += static_cast<char>(c);
                }
            }
            return out + "\"";
        }

        std::vector<Track> buildTracks(ios::ReplayClip const& clip) {
            std::map<uint32_t, std::string> typeName;
            for (auto const& [id, n] : clip.entityTypes) typeName[id] = n;
            const std::string selfName = toUtf8(clip.selfName.empty() ? L"Player" : clip.selfName);

            std::vector<Track> tracks;
            std::map<uint32_t, size_t> openTrack; // entity id -> index in `tracks`
            auto push = [&](uint32_t id, std::string const& type, std::string const& name, bool player, Sample const& smp) {
                auto it = openTrack.find(id);
                if (it != openTrack.end()) {
                    Track& tr = tracks[it->second];
                    const float last = tr.s.back().t;
                    if (smp.t - last <= kLostGap && tr.type == type) {
                        if (smp.t - last >= kSampleGap) tr.s.push_back(smp);
                        return;
                    }
                }
                Track tr;
                tr.type = type;
                tr.name = name;
                tr.player = player;
                tr.s.push_back(smp);
                tracks.push_back(std::move(tr));
                openTrack[id] = tracks.size() - 1;
            };
            for (auto const& f : clip.frames) {
                push(kSelfId, "minecraft:armor_stand", selfName, true, { f.t, f.px, f.py, f.pz, f.yaw, f.pitch, 0.f, 0.f, poseCode(f.selfPose) });
                for (auto const& e : f.entities) {
                    std::string type = "minecraft:armor_stand";
                    std::string name;
                    if (e.player) {
                        name = toUtf8(e.name);
                    } else if (auto it = typeName.find(e.type); it != typeName.end()) {
                        type = it->second;
                        // a server's own entity types (hive:..., an add-on's) have no definition in the replay world: leaving them out
                        // is better than showing armor stands in their place
                        if (type.compare(0, 10, "minecraft:") != 0) continue;
                    } else {
                        continue; // the type name was not recorded (older recordings)
                    }
                    push(e.id, type, name, e.player, { f.t, e.x, e.y, e.z, e.yaw, 0.f, 0.f, 0.f, poseCode(e.pose) });
                }
            }
            // the walk animation of the player entities: how far the entity moved between two samples drives the swing amplitude and
            // the cycle angle (teleported entities have no walk animation of their own); recordings without pose data still get the
            // sprint pose from the speed
            for (auto& tr : tracks) {
                float w = 0.f, ph = 0.f;
                for (size_t i = 1; i < tr.s.size(); ++i) {
                    Sample const& p = tr.s[i - 1];
                    Sample& s = tr.s[i];
                    float d = std::hypot(s.x - p.x, s.z - p.z);
                    if (d > 6.f) d = 0.f; // a jump in the recording (respawn, teleport), not a step
                    const float v = d / std::max(0.02f, s.t - p.t);
                    if ((s.pose & 7) == kPoseStand && v > 5.1f) s.pose = (s.pose & kPoseUseBit) | kPoseSprinting;
                    const bool sits = (s.pose & 7) == kPoseSitting;
                    const float target = sits ? 0.f : std::min(1.f, v / 4.3f);
                    w += (target - w) * 0.5f;
                    ph += sits ? 0.f : d * 130.f;
                    s.walk = w;
                    s.phase = ph;
                }
                if (tr.s.size() > 1) tr.s[0].phase = 0.f, tr.s[0].walk = 0.f;
            }
            // drop single-sample flickers, keep the longest tracks when there are too many
            tracks.erase(std::remove_if(tracks.begin(), tracks.end(), [](Track const& t) { return t.s.size() < 2; }), tracks.end());
            if (tracks.size() > kMaxTracks) {
                std::stable_sort(tracks.begin(), tracks.end(), [](Track const& a, Track const& b) {
                    if (a.player != b.player) return a.player;
                    return a.s.size() > b.s.size();
                });
                tracks.resize(kMaxTracks);
            }
            return tracks;
        }

        // ------------------------------------------------------------------ player skins
        // A recorded player is shown by a custom entity `ma4:player_<n>`: a behavior pack entity (name tag, two float properties that
        // the script drives for the walk animation) + a world resource pack with the player model, the skin as a PNG and the walk /
        // look animations. Players whose skin was not recorded wear the game's own Steve / Alex.
        struct SkinKind {
            std::string id;      // entity identifier
            std::string texture; // texture path inside a resource pack, without extension
            bool slim = false;
            std::vector<uint8_t> png; // empty: the texture is one of the game's own
        };

        uint32_t crc32png(const uint8_t* p, size_t n) {
            static const std::array<uint32_t, 256> table = [] {
                std::array<uint32_t, 256> t {};
                for (uint32_t i = 0; i < 256; ++i) {
                    uint32_t c = i;
                    for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
                    t[i] = c;
                }
                return t;
            }();
            uint32_t crc = 0xFFFFFFFFu;
            for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
            return ~crc;
        }

        void be32(Bytes& b, uint32_t x) {
            b.u8(x >> 24), b.u8(x >> 16), b.u8(x >> 8), b.u8(x);
        }

        void pngChunk(Bytes& out, const char type[4], std::vector<uint8_t> const& data) {
            be32(out, static_cast<uint32_t>(data.size()));
            const size_t start = out.v.size();
            out.raw(type, 4);
            out.raw(data.data(), data.size());
            be32(out, crc32png(out.v.data() + start, out.v.size() - start));
        }

        /// 8 bit RGBA PNG with uncompressed (stored) deflate blocks: a 64 x 64 skin is 16 KB, which is fine.
        std::vector<uint8_t> makePng(int w, int h, std::vector<uint32_t> const& argb) {
            Bytes raw;
            for (int y = 0; y < h; ++y) {
                raw.u8(0); // filter: none
                for (int x = 0; x < w; ++x) {
                    const uint32_t p = argb[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
                    raw.u8(p >> 16), raw.u8(p >> 8), raw.u8(p), raw.u8(p >> 24);
                }
            }
            Bytes z;
            z.u8(0x78), z.u8(0x01);
            size_t pos = 0;
            do {
                const size_t n = std::min<size_t>(65535, raw.v.size() - pos);
                const bool last = pos + n >= raw.v.size();
                z.u8(last ? 1 : 0);
                z.u16(static_cast<uint32_t>(n));
                z.u16(static_cast<uint32_t>(~n) & 0xFFFFu);
                z.raw(raw.v.data() + pos, n);
                pos += n;
            } while (pos < raw.v.size());
            uint32_t a = 1, b = 0;
            for (uint8_t c : raw.v) {
                a = (a + c) % 65521u;
                b = (b + a) % 65521u;
            }
            be32(z, (b << 16) | a);

            Bytes out;
            static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
            out.raw(sig, 8);
            Bytes ihdr;
            be32(ihdr, static_cast<uint32_t>(w)), be32(ihdr, static_cast<uint32_t>(h));
            ihdr.u8(8), ihdr.u8(6), ihdr.u8(0), ihdr.u8(0), ihdr.u8(0);
            pngChunk(out, "IHDR", ihdr.v);
            pngChunk(out, "IDAT", z.v);
            pngChunk(out, "IEND", {});
            return out.v;
        }

        /// The recorded skin as a 64 x 64 image (the model of the resource pack uses that layout): the old 64 x 32 layout is
        /// converted, HD skins are averaged down.
        bool normalizeSkin64(ios::ReplaySkin const& skin, std::vector<uint32_t>& out) {
            const int w = skin.width, h = skin.height;
            if (w < 32 || h < 16 || skin.px.size() < static_cast<size_t>(w) * static_cast<size_t>(h)) return false;
            const int unit = std::max(1, w / 64);
            const int big = 64 * unit;
            std::vector<uint32_t> img(static_cast<size_t>(big) * static_cast<size_t>(big), 0u);
            auto px = [&](int x, int y) -> uint32_t& { return img[static_cast<size_t>(y) * static_cast<size_t>(big) + static_cast<size_t>(x)]; };
            for (int y = 0; y < std::min(h, big); ++y) {
                for (int x = 0; x < std::min(w, big); ++x) px(x, y) = skin.px[static_cast<size_t>(y) * static_cast<size_t>(w) + static_cast<size_t>(x)];
            }
            if (h * 2 <= w + 1 && h * 2 >= w - 1) {
                // old 64 x 32 skin: the left arm and leg are the right ones, mirrored
                auto copyFlipped = [&](int sx, int sy, int dx, int dy, int rw, int rh) {
                    for (int y = 0; y < rh; ++y) {
                        for (int x = 0; x < rw; ++x) px(dx + x, dy + y) = px(sx + rw - 1 - x, sy + y);
                    }
                };
                auto limb = [&](int su, int sv, int du, int dv) {
                    const int d4 = 4 * unit, h12 = 12 * unit;
                    copyFlipped((su + 4) * unit, sv * unit, (du + 4) * unit, dv * unit, d4, d4);
                    copyFlipped((su + 8) * unit, sv * unit, (du + 8) * unit, dv * unit, d4, d4);
                    copyFlipped(su * unit, (sv + 4) * unit, (du + 8) * unit, (dv + 4) * unit, d4, h12);
                    copyFlipped((su + 8) * unit, (sv + 4) * unit, du * unit, (dv + 4) * unit, d4, h12);
                    copyFlipped((su + 4) * unit, (sv + 4) * unit, (du + 4) * unit, (dv + 4) * unit, d4, h12);
                    copyFlipped((su + 12) * unit, (sv + 4) * unit, (du + 12) * unit, (dv + 4) * unit, d4, h12);
                };
                limb(0, 16, 16, 48);
                limb(40, 16, 32, 48);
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
                for (auto& p : img) p |= 0xFF000000u;
            }
            if (unit == 1) {
                out = std::move(img);
                return true;
            }
            out.assign(64u * 64u, 0u);
            const uint32_t cells = static_cast<uint32_t>(unit * unit);
            for (int y = 0; y < 64; ++y) {
                for (int x = 0; x < 64; ++x) {
                    uint64_t sa = 0, sr = 0, sg = 0, sb = 0;
                    for (int v = 0; v < unit; ++v) {
                        for (int u = 0; u < unit; ++u) {
                            const uint32_t p = px(x * unit + u, y * unit + v);
                            const uint32_t al = p >> 24;
                            sa += al;
                            sr += ((p >> 16) & 255u) * al;
                            sg += ((p >> 8) & 255u) * al;
                            sb += (p & 255u) * al;
                        }
                    }
                    if (sa == 0) continue;
                    const uint32_t al = static_cast<uint32_t>((sa + cells / 2) / cells);
                    out[static_cast<size_t>(y) * 64u + static_cast<size_t>(x)] = (al << 24) | (static_cast<uint32_t>(sr / sa) << 16) |
                                                                                    (static_cast<uint32_t>(sg / sa) << 8) | static_cast<uint32_t>(sb / sa);
                }
            }
            return true;
        }

        /// Gives every player track the entity that wears its skin; returns the entities that are used.
        std::vector<SkinKind> assignSkins(ios::ReplayClip const& clip, std::vector<Track>& tracks) {
            std::vector<SkinKind> kinds;
            std::map<std::string, size_t> byName;
            int steve = -1, alex = -1, recorded = 0;
            auto defaultKind = [&](bool slim) {
                int& slot = slim ? alex : steve;
                if (slot < 0) {
                    SkinKind k;
                    k.id = slim ? "ma4:player_alex" : "ma4:player_steve";
                    k.texture = slim ? "textures/entity/alex" : "textures/entity/steve";
                    k.slim = slim;
                    kinds.push_back(std::move(k));
                    slot = static_cast<int>(kinds.size()) - 1;
                }
                return static_cast<size_t>(slot);
            };
            for (auto& tr : tracks) {
                if (!tr.player) continue;
                auto it = byName.find(tr.name);
                size_t idx = 0;
                if (it != byName.end()) {
                    idx = it->second;
                } else {
                    bool found = false;
                    for (auto const& sk : clip.skins) {
                        if (toUtf8(sk.name) != tr.name) continue;
                        std::vector<uint32_t> img;
                        if (!normalizeSkin64(sk, img)) break;
                        SkinKind k;
                        k.id = "ma4:player_" + std::to_string(recorded);
                        k.texture = "textures/entity/ma4/skin_" + std::to_string(recorded);
                        k.slim = sk.slim;
                        k.png = makePng(64, 64, img);
                        ++recorded;
                        kinds.push_back(std::move(k));
                        idx = kinds.size() - 1;
                        found = true;
                        break;
                    }
                    if (!found) {
                        uint32_t hash = 2166136261u; // FNV-1a: the same name always gets the same default skin
                        for (unsigned char c : tr.name) hash = (hash ^ c) * 16777619u;
                        idx = defaultKind((hash & 1u) != 0);
                    }
                    byName[tr.name] = idx;
                }
                tr.type = kinds[idx].id;
                tr.skinned = true;
            }
            return kinds;
        }

        std::string subst(std::string text, std::string const& key, std::string const& value) {
            for (size_t at = text.find(key); at != std::string::npos; at = text.find(key, at + value.size())) text.replace(at, key.size(), value);
            return text;
        }

        std::string fileStem(SkinKind const& k) { // "ma4:player_3" -> "ma4_player_3"
            std::string s = k.id;
            std::replace(s.begin(), s.end(), ':', '_');
            return s;
        }

        std::string kindBehaviorJson(SkinKind const& k) {
            return subst(R"JS({
  "format_version": "1.21.90",
  "minecraft:entity": {
    "description": {
      "identifier": "%ID%",
      "is_spawnable": false,
      "is_summonable": true,
      "is_experimental": false,
      "properties": {
        "ma4:walk": { "type": "float", "default": 0.0, "range": [0.0, 1.0], "client_sync": true },
        "ma4:phase": { "type": "float", "default": 0.0, "range": [0.0, 360.0], "client_sync": true },
        "ma4:pose": { "type": "int", "default": 0, "range": [0, 4], "client_sync": true },
        "ma4:use": { "type": "int", "default": 0, "range": [0, 1], "client_sync": true }
      }
    },
    "components": {
      "minecraft:type_family": { "family": [ "ma4_replay" ] },
      "minecraft:collision_box": { "width": 0.6, "height": 1.8 },
      "minecraft:health": { "value": 20, "max": 20 },
      "minecraft:fire_immune": {},
      "minecraft:persistent": {},
      "minecraft:nameable": { "always_show": true, "allow_name_tag_renaming": false }
    },
    "events": {}
  }
}
)JS", "%ID%", k.id);
        }

        std::string kindClientJson(SkinKind const& k) {
            std::string t = R"JS({
  "format_version": "1.10.0",
  "minecraft:client_entity": {
    "description": {
      "identifier": "%ID%",
      "materials": { "default": "entity_alphatest" },
      "textures": { "default": "%TEX%" },
      "geometry": { "default": "%GEO%" },
      "animations": { "look": "animation.ma4.player.look", "walk": "animation.ma4.player.walk", "pose": "animation.ma4.player.pose" },
      "scripts": { "scale": "0.9375", "animate": [ "look", "walk", "pose" ] },
      "render_controllers": [ "controller.render.default" ],
      "enable_attachables": false
    }
  }
}
)JS";
            t = subst(t, "%ID%", k.id);
            t = subst(t, "%TEX%", k.texture);
            return subst(t, "%GEO%", k.slim ? "geometry.ma4.player_slim" : "geometry.ma4.player");
        }

        std::string geometryJson() {
            auto one = [](const char* id, int armW) {
                std::string t = R"JS(    {
      "description": { "identifier": "%ID%", "texture_width": 64, "texture_height": 64,
                       "visible_bounds_width": 3, "visible_bounds_height": 3, "visible_bounds_offset": [0, 1.25, 0] },
      "bones": [
        { "name": "root", "pivot": [0, 0, 0] },
        { "name": "body", "parent": "root", "pivot": [0, 24, 0], "cubes": [ { "origin": [-4, 12, -2], "size": [8, 12, 4], "uv": [16, 16] } ] },
        { "name": "jacket", "parent": "body", "pivot": [0, 24, 0], "cubes": [ { "origin": [-4, 12, -2], "size": [8, 12, 4], "uv": [16, 32], "inflate": 0.25 } ] },
        { "name": "head", "parent": "body", "pivot": [0, 24, 0], "cubes": [ { "origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [0, 0] } ] },
        { "name": "hat", "parent": "head", "pivot": [0, 24, 0], "cubes": [ { "origin": [-4, 24, -4], "size": [8, 8, 8], "uv": [32, 0], "inflate": 0.5 } ] },
        { "name": "rightArm", "parent": "body", "pivot": [-5, 22, 0], "cubes": [ { "origin": [%RX%, 12, -2], "size": [%AW%, 12, 4], "uv": [40, 16] } ] },
        { "name": "rightSleeve", "parent": "rightArm", "pivot": [-5, 22, 0], "cubes": [ { "origin": [%RX%, 12, -2], "size": [%AW%, 12, 4], "uv": [40, 32], "inflate": 0.25 } ] },
        { "name": "leftArm", "parent": "body", "pivot": [5, 22, 0], "cubes": [ { "origin": [4, 12, -2], "size": [%AW%, 12, 4], "uv": [32, 48] } ] },
        { "name": "leftSleeve", "parent": "leftArm", "pivot": [5, 22, 0], "cubes": [ { "origin": [4, 12, -2], "size": [%AW%, 12, 4], "uv": [48, 48], "inflate": 0.25 } ] },
        { "name": "rightLeg", "parent": "root", "pivot": [-2, 12, 0], "cubes": [ { "origin": [-4, 0, -2], "size": [4, 12, 4], "uv": [0, 16] } ] },
        { "name": "rightPants", "parent": "rightLeg", "pivot": [-2, 12, 0], "cubes": [ { "origin": [-4, 0, -2], "size": [4, 12, 4], "uv": [0, 32], "inflate": 0.25 } ] },
        { "name": "leftLeg", "parent": "root", "pivot": [2, 12, 0], "cubes": [ { "origin": [0, 0, -2], "size": [4, 12, 4], "uv": [16, 48] } ] },
        { "name": "leftPants", "parent": "leftLeg", "pivot": [2, 12, 0], "cubes": [ { "origin": [0, 0, -2], "size": [4, 12, 4], "uv": [0, 48], "inflate": 0.25 } ] }
      ]
    })JS";
                t = subst(t, "%ID%", id);
                t = subst(t, "%RX%", std::to_string(-4 - armW));
                return subst(t, "%AW%", std::to_string(armW));
            };
            return "{\n  \"format_version\": \"1.12.0\",\n  \"minecraft:geometry\": [\n" + one("geometry.ma4.player", 4) + ",\n" +
                   one("geometry.ma4.player_slim", 3) + "\n  ]\n}\n";
        }

        const char* kAnimationJson = R"JS({
  "format_version": "1.8.0",
  "animations": {
    "animation.ma4.player.look": {
      "loop": true,
      "bones": { "head": { "rotation": [ "q.target_x_rotation", "q.target_y_rotation", 0 ] } }
    },
    "animation.ma4.player.walk": {
      "loop": true,
      "bones": {
        "rightArm": { "rotation": [ "Math.cos(q.property('ma4:phase')) * (q.property('ma4:pose') == 2 ? 58 : 45) * q.property('ma4:walk')", 0, 0 ] },
        "leftArm": { "rotation": [ "-Math.cos(q.property('ma4:phase')) * (q.property('ma4:pose') == 2 ? 58 : 45) * q.property('ma4:walk')", 0, 0 ] },
        "rightLeg": { "rotation": [ "-Math.cos(q.property('ma4:phase')) * (q.property('ma4:pose') == 2 ? 62 : 50) * q.property('ma4:walk')", 0, 0 ] },
        "leftLeg": { "rotation": [ "Math.cos(q.property('ma4:phase')) * (q.property('ma4:pose') == 2 ? 62 : 50) * q.property('ma4:walk')", 0, 0 ] }
      }
    },
    "animation.ma4.player.pose": {
      "loop": true,
      "bones": {
        "root": {
          "rotation": [ "q.property('ma4:pose') == 3 ? 82 : 0", 0, 0 ],
          "position": [ 0, "q.property('ma4:pose') == 3 ? 9 : (q.property('ma4:pose') == 4 ? -10 : 0)", "q.property('ma4:pose') == 3 ? 16 : 0" ]
        },
        "body": { "rotation": [ "q.property('ma4:pose') == 1 ? 28 : 0", 0, 0 ] },
        "head": { "rotation": [ "q.property('ma4:pose') == 1 ? -28 : 0", 0, 0 ] },
        "rightLeg": { "rotation": [ "q.property('ma4:pose') == 4 ? -80 : 0", 0, "q.property('ma4:pose') == 4 ? 8 : 0" ] },
        "leftLeg": { "rotation": [ "q.property('ma4:pose') == 4 ? -80 : 0", 0, "q.property('ma4:pose') == 4 ? -8 : 0" ] },
        "rightArm": { "rotation": [ "q.property('ma4:use') == 1 ? -70 : (q.property('ma4:pose') == 1 ? 25 : 0)", 0, 0 ] },
        "leftArm": { "rotation": [ "q.property('ma4:pose') == 1 ? 25 : 0", 0, 0 ] }
      }
    }
  }
}
)JS";

        constexpr const char* kResourcePackUuid = "7b3e9a41-2c5d-4f68-8e17-d0a4c6f19b52";

        /// The world resource pack that carries the models + skins of the player entities.
        /// Pack version written into every manifest + world pack list. Keep it [1, 0, 0]: a per-export version (tried:
        /// [1, 0, <unix seconds>]) made the game drop both packs on a cold start (no script, no player models).
        constexpr const char* kPackVersion = "[1, 0, 0]";

        bool writeResourcePack(fs::path const& folder, std::vector<SkinKind> const& kinds) {
            std::error_code ec;
            const fs::path pack = folder / "resource_packs" / "ma4_replay_rp";
            fs::create_directories(pack / "models" / "entity", ec);
            fs::create_directories(pack / "animations", ec);
            fs::create_directories(pack / "entity", ec);
            fs::create_directories(pack / "textures" / "entity" / "ma4", ec);
            if (ec) return false;
            const std::string manifest =
                "{\n  \"format_version\": 2,\n  \"header\": {\n    \"name\": \"ma4 Replay skins\",\n    \"description\": \"Player models and skins of a replay recorded with ma4 Client\",\n"
                "    \"uuid\": \"" + std::string(kResourcePackUuid) + "\",\n    \"version\": " + kPackVersion + ",\n    \"min_engine_version\": [1, 21, 90]\n  },\n"
                "  \"modules\": [\n    { \"type\": \"resources\", \"uuid\": \"e2a8d5c7-4b19-4306-97fe-3c81a5b0d6f4\", \"version\": [1, 0, 0] }\n  ],\n"
                "  \"metadata\": { \"authors\": [ \"ma4 Client\" ] }\n}\n";
            bool ok = writeFile(pack / "manifest.json", manifest.data(), manifest.size());
            {
                // an icon + a language list, like every pack the game's own tools write
                std::vector<uint32_t> icon(64u * 64u);
                for (uint32_t y = 0; y < 64; ++y) {
                    for (uint32_t x = 0; x < 64; ++x) icon[y * 64u + x] = 0xFF000000u | ((40u + x * 2u) << 16) | ((90u + y) << 8) | 200u;
                }
                const std::vector<uint8_t> png = makePng(64, 64, icon);
                ok &= writeFile(pack / "pack_icon.png", png.data(), png.size());
                fs::create_directories(pack / "texts", ec);
                const std::string langs = "[\n  \"en_US\"\n]\n";
                ok &= writeFile(pack / "texts" / "languages.json", langs.data(), langs.size());
                const std::string lang = "pack.name=ma4 Replay skins\npack.description=Player models and skins of a replay recorded with ma4 Client\n";
                ok &= writeFile(pack / "texts" / "en_US.lang", lang.data(), lang.size());
            }
            const std::string geo = geometryJson();
            ok &= writeFile(pack / "models" / "entity" / "ma4_player.geo.json", geo.data(), geo.size());
            ok &= writeFile(pack / "animations" / "ma4_player.animation.json", kAnimationJson, std::strlen(kAnimationJson));
            for (auto const& k : kinds) {
                const std::string client = kindClientJson(k);
                ok &= writeFile(pack / "entity" / (fileStem(k) + ".entity.json"), client.data(), client.size());
                if (!k.png.empty()) {
                    const std::string name = k.texture.substr(k.texture.rfind('/') + 1) + ".png";
                    ok &= writeFile(pack / "textures" / "entity" / "ma4" / name, k.png.data(), k.png.size());
                }
            }
            const std::string list = std::string("[\n  { \"pack_id\": \"") + kResourcePackUuid + "\", \"version\": " + kPackVersion + " }\n]\n";
            ok &= writeFile(folder / "world_resource_packs.json", list.data(), list.size());
            return ok;
        }

        std::string num(float v, int decimals) {
            char b[40];
            std::snprintf(b, sizeof b, "%.*f", decimals, static_cast<double>(v));
            std::string s = b;
            if (s.find('.') != std::string::npos) {
                while (!s.empty() && s.back() == '0') s.pop_back();
                if (!s.empty() && s.back() == '.') s.pop_back();
            }
            return s.empty() || s == "-0" ? "0" : s;
        }

        const char* kScriptBody = R"JS(
const OVERWORLD = "overworld";
let T = 0;
let playing = true;
let speed = 1;
let ready = false;
let lastHud = -1;
const live = new Map();
const retryAt = new Map();
const anim = new Map();
// this run's tag: replay entities that an earlier run saved with the world carry another one
const SID = "ma4s" + Math.floor(Math.random() * 1000000000);

// Teleported entities do not walk as far as the game's own animations are concerned: the animation of the player entities is
// driven from here. Walk amplitude, cycle angle and pose are worked out when the world is written and interpolated like the
// position, so a paused replay holds the pose of that moment and seeking shows the right stride.
function animate(i, e, p) {
    let st = anim.get(i);
    if (!st) { st = { w: -1, ph: -1, pose: -1, use: -1 }; anim.set(i, st); }
    const w = Math.round(Math.max(0, Math.min(1, p.w)) * 100) / 100;
    const ph = Math.round(((p.ph % 360) + 360) % 360);
    const pose = p.pose & 7, use = (p.pose >> 3) & 1;
    try {
        if (st.w !== w) { e.setProperty("ma4:walk", w); st.w = w; }
        if (st.ph !== ph) { e.setProperty("ma4:phase", ph); st.ph = ph; }
        if (st.pose !== pose) { e.setProperty("ma4:pose", pose); st.pose = pose; }
        if (st.use !== use) { e.setProperty("ma4:use", use); st.use = use; }
    } catch (err) {}
}

function valid(e) {
    try { return typeof e.isValid === "function" ? e.isValid() : !!e.isValid; } catch (err) { return false; }
}

function lerpYaw(a, b, u) {
    let d = ((b - a + 540) % 360) - 180;
    return a + d * u;
}

// Samples are 6 numbers (time, x, y, z, yaw, pitch), or 9 for the player entities (+ walk amplitude, cycle angle, pose).
function sampleAt(tr, t) {
    const s = tr.s, K = tr.p ? 9 : 6, n = s.length / K;
    let lo = 0, hi = n - 1;
    while (lo < hi) {
        const mid = (lo + hi + 1) >> 1;
        if (s[mid * K] <= t) lo = mid; else hi = mid - 1;
    }
    const a = lo * K;
    const pw = tr.p ? s[a + 6] : 0, pph = tr.p ? s[a + 7] : 0, ppose = tr.p ? s[a + 8] : 0;
    if (lo >= n - 1) return { x: s[a + 1], y: s[a + 2], z: s[a + 3], yaw: s[a + 4], pitch: s[a + 5], w: pw, ph: pph, pose: ppose };
    const b = a + K;
    const span = s[b] - s[a];
    const u = span > 0 ? Math.min(1, Math.max(0, (t - s[a]) / span)) : 0;
    return {
        x: s[a + 1] + (s[b + 1] - s[a + 1]) * u,
        y: s[a + 2] + (s[b + 2] - s[a + 2]) * u,
        z: s[a + 3] + (s[b + 3] - s[a + 3]) * u,
        yaw: lerpYaw(s[a + 4], s[b + 4], u),
        pitch: s[a + 5] + (s[b + 5] - s[a + 5]) * u,
        w: tr.p ? pw + (s[b + 6] - pw) * u : 0,
        ph: tr.p ? pph + (s[b + 7] - pph) * u : 0,
        pose: ppose,
    };
}

function spawnFor(tr, p, dim, tick) {
    let e;
    const where = { x: p.x, y: p.y, z: p.z };
    try { e = dim.spawnEntity(tr.n, where); }
    catch (err) {
        // an entity type that cannot be spawned (or the chunk is not loaded yet): try again later, shown as nothing meanwhile
        retryAt.set(tr, tick + (tr.p ? 40 : 200));
        return undefined;
    }
    try { if (tr.name) e.nameTag = tr.name; } catch (err) {}
    try { e.addEffect("fire_resistance", 20000000, { showParticles: false }); } catch (err) {}
    try { e.addEffect("resistance", 20000000, { amplifier: 4, showParticles: false }); } catch (err) {}
    try { e.addTag("ma4_replay"); e.addTag(SID); } catch (err) {}
    return e;
}

function clearAll() {
    for (const e of live.values()) { try { if (valid(e)) e.remove(); } catch (err) {} }
    live.clear();
    anim.clear();
}

// The recorded entities are saved with the world, and an entity whose chunk is not loaded for a moment looks invalid, so a copy
// could be spawned next to it: everything tagged as a replay entity that this script is not driving is removed again.
function sweep(dim) {
    const keep = new Set();
    for (const e of live.values()) { try { keep.add(e.id); } catch (err) {} }
    let list = [];
    try { list = dim.getEntities({ tags: ["ma4_replay"] }); } catch (err) { return; }
    let failed = 0;
    for (const e of list) {
        try { if (!keep.has(e.id)) e.remove(); } catch (err) { failed++; }
    }
    // an entity in a chunk that is not ticking cannot be removed by the script: the command can
    if (failed > 0) { try { dim.runCommand("kill @e[tag=ma4_replay,tag=!" + SID + "]"); } catch (err) {} }
}

const pad2 = (v) => (v < 10 ? "0" : "") + v;
const clock = (t) => pad2(Math.floor(t / 60)) + ":" + pad2(Math.floor(t % 60));

function hud(tick) {
    const S = "\u00a7";
    const text = (playing ? S + "aPLAY " : S + "ePAUSE ") + S + "f" + clock(T) + " / " + clock(END) + "  " + S + "7x" + speed +
        (follow.i >= 0 ? "  " + S + "b" + (follow.first ? "POV " : "FOLLOW ") + (TRACKS[follow.i].name || "") : "") + "  " + S + "8[" + ITEM_LABEL + "]";
    for (const p of world.getAllPlayers()) {
        try { p.onScreenDisplay.setActionBar(text); } catch (err) {}
    }
}

// ---- controls: a clock in the hotbar opens a menu (no commands needed)
const ITEM_TYPE = "minecraft:clock";
const ITEM_NAME = "\u00a7b\u00a7lReplay controls";
const ITEM_LABEL = "clock = menu";
const SPEEDS = [0.25, 0.5, 1, 2, 4, 8, 16];
const follow = { i: -1, first: false };
const menuBusy = new Set();

function giveItem(p) {
    try {
        const inv = p.getComponent("inventory").container;
        for (let k = 0; k < inv.size; k++) {
            const it = inv.getItem(k);
            if (it && it.typeId === ITEM_TYPE && it.nameTag === ITEM_NAME) return;
        }
        const it = new ItemStack(ITEM_TYPE, 1);
        it.nameTag = ITEM_NAME;
        try { it.setLore(["Use it to open the replay controls"]); } catch (err) {}
        inv.setItem(8, it);
    } catch (err) {}
}

const sleep = (ticks) => new Promise((res) => system.runTimeout(res, ticks));

function statusText() {
    return (playing ? "Playing " : "Paused ") + clock(T) + " / " + clock(END) + "   speed x" + speed +
        (follow.i >= 0 ? "\n" + (follow.first ? "Seeing through " : "Following ") + (TRACKS[follow.i].name || "?") : "");
}

function jumpTo(t) {
    T = Math.min(END, Math.max(0, t));
    clearAll();
}

// shows a form; waits while another screen (chat, the pause menu) is open
async function showForm(form, player) {
    for (let tries = 0; tries < 60; tries++) {
        const r = await form.show(player);
        if (!r.canceled) return r;
        if (r.cancelationReason !== "UserBusy") return undefined;
        await sleep(10);
    }
    return undefined;
}

async function speedMenu(player) {
    const f = new ActionFormData().title("Playback speed").body("Now x" + speed);
    for (const s of SPEEDS) f.button("x" + s + (s === speed ? "  <" : ""));
    const r = await showForm(f, player);
    if (r) speed = SPEEDS[r.selection];
}

async function seekMenu(player) {
    const f = new ModalFormData().title("Jump to a time");
    const max = Math.max(1, Math.floor(END));
    const cur = Math.min(max, Math.floor(T));
    try { f.slider("Seconds (0 - " + max + ")", 0, max, { valueStep: 1, defaultValue: cur }); }
    catch (err) { f.slider("Seconds (0 - " + max + ")", 0, max, 1, cur); }
    const r = await showForm(f, player);
    if (r && r.formValues && typeof r.formValues[0] === "number") jumpTo(r.formValues[0]);
}

async function playerMenu(player) {
    const f = new ActionFormData().title("Camera").body(statusText());
    const ids = [];
    f.button("Free camera");
    for (let i = 0; i < TRACKS.length; i++) {
        if (!TRACKS[i].p) continue;
        ids.push(i);
        f.button("Follow " + (TRACKS[i].name || "player " + i));
        ids.push(-1 - i);
        f.button("Through the eyes of " + (TRACKS[i].name || "player " + i));
    }
    const r = await showForm(f, player);
    if (!r) return;
    if (r.selection === 0) { follow.i = -1; return; }
    const v = ids[r.selection - 1];
    if (v >= 0) { follow.i = v; follow.first = false; }
    else { follow.i = -1 - v; follow.first = true; }
}

async function openMenu(player) {
    if (menuBusy.has(player.id)) return;
    menuBusy.add(player.id);
    try {
        for (let guard = 0; guard < 500; guard++) {
            const f = new ActionFormData().title("ma4 Replay").body(statusText())
                .button(playing ? "Pause" : "Play")
                .button("-10 s")
                .button("+10 s")
                .button("-60 s")
                .button("+60 s")
                .button("Speed")
                .button("Jump to a time")
                .button("Camera")
                .button("Restart")
                .button("Close");
            const r = await showForm(f, player);
            if (!r) break;
            const k = r.selection;
            if (k === 0) { if (T >= END) T = 0; playing = !playing; }
            else if (k === 1) jumpTo(T - 10);
            else if (k === 2) jumpTo(T + 10);
            else if (k === 3) jumpTo(T - 60);
            else if (k === 4) jumpTo(T + 60);
            else if (k === 5) await speedMenu(player);
            else if (k === 6) await seekMenu(player);
            else if (k === 7) await playerMenu(player);
            else if (k === 8) { T = 0; playing = true; clearAll(); }
            else break;
        }
    } catch (err) {}
    menuBusy.delete(player.id);
}

world.afterEvents.itemUse.subscribe((ev) => {
    const it = ev.itemStack;
    if (it && it.typeId === ITEM_TYPE && it.nameTag === ITEM_NAME) openMenu(ev.source);
});

function setup(dim) {
    ready = true;
    for (let i = 0; i < AREAS.length; i++) {
        try { dim.runCommand("tickingarea add circle " + AREAS[i][0] + " 0 " + AREAS[i][1] + " 4 ma4_area_" + i); } catch (err) {}
    }
    for (const p of world.getAllPlayers()) {
        try { p.teleport({ x: START.x, y: START.y, z: START.z }, { rotation: { x: START.pitch, y: START.yaw } }); } catch (err) {}
    }
}

system.runInterval(() => {
    const players = world.getAllPlayers();
    if (players.length === 0) return;
    const tick = system.currentTick;
    const dim = world.getDimension(OVERWORLD);
    if (!ready) setup(dim);

    if (playing) {
        T += speed / 20;
        if (T >= END) { T = END; playing = false; }
        if (T < 0) T = 0;
    }

    for (let i = 0; i < TRACKS.length; i++) {
        const tr = TRACKS[i];
        const first = tr.s[0], last = tr.s[tr.s.length - (tr.p ? 9 : 6)];
        const active = T >= first && T <= last + 0.05;
        let e = live.get(i);
        if (!active) {
            if (e) { try { if (valid(e)) e.remove(); } catch (err) {} live.delete(i); anim.delete(i); }
            continue;
        }
        const p = sampleAt(tr, T);
        if (!e || !valid(e)) {
            if ((retryAt.get(tr) || 0) > tick) continue;
            e = spawnFor(tr, p, dim, tick);
            if (!e) continue;
            live.set(i, e);
        }
        try { e.teleport({ x: p.x, y: p.y, z: p.z }, { rotation: { x: p.pitch, y: p.yaw } }); } catch (err) {
            try { e.remove(); } catch (err2) {}
            live.delete(i);
            continue;
        }
        if (tr.p) animate(i, e, p);
        if (follow.i === i) {
            // the camera rides along: behind the player, or at the eyes of the player
            const yawRad = p.yaw * Math.PI / 180;
            for (const pl of players) {
                try {
                    if (follow.first) {
                        pl.teleport({ x: p.x, y: p.y + 1.62, z: p.z }, { rotation: { x: p.pitch, y: p.yaw } });
                    } else {
                        pl.teleport({ x: p.x + Math.sin(yawRad) * 4, y: p.y + 2.2, z: p.z - Math.cos(yawRad) * 4 },
                            { facingLocation: { x: p.x, y: p.y + 1.4, z: p.z } });
                    }
                } catch (err) {}
            }
        }
    }

    if (tick % 40 === 0) sweep(dim);
    if (tick % 4 === 0) hud(tick);
    if (tick % 20 === 0) {
        for (const p of players) {
            try { if (follow.i < 0 && p.location.y < FLOOR) p.teleport({ x: START.x, y: START.y, z: START.z }); } catch (err) {}
            giveItem(p);
        }
    }
}, 1);

system.afterEvents.scriptEventReceive.subscribe((ev) => {
    if (!ev.id.startsWith("ma4:")) return;
    const cmd = ev.id.substring(4);
    const arg = parseFloat(ev.message);
    if (cmd === "pause") playing = false;
    else if (cmd === "play") { if (T >= END) T = 0; playing = true; }
    else if (cmd === "toggle") { if (T >= END) T = 0; playing = !playing; }
    else if (cmd === "restart") { T = 0; playing = true; clearAll(); }
    else if (cmd === "seek" && !isNaN(arg)) { T = Math.min(END, Math.max(0, arg)); clearAll(); }
    else if (cmd === "speed" && !isNaN(arg) && arg > 0 && arg <= 16) speed = arg;
    else if (cmd === "skip" && !isNaN(arg)) { T = Math.min(END, Math.max(0, T + arg)); clearAll(); }
    else if (cmd === "menu" && ev.sourceEntity) openMenu(ev.sourceEntity);
    else if (cmd === "follow") { const n = Math.round(arg); follow.i = (!isNaN(n) && n >= 0 && n < TRACKS.length) ? n : -1; follow.first = ev.message.indexOf("pov") >= 0; }
});
)JS";

        std::string buildScript(ios::ReplayClip const& clip, std::vector<Track> const& tracks, std::vector<std::pair<int, int>> const& areas, int sx,
                                int sy, int sz, float floorY) {
            std::string js = "import { world, system, ItemStack } from \"@minecraft/server\";\nimport { ActionFormData, ModalFormData } from \"@minecraft/server-ui\";\n"
                             "// Generated by ma4 Client: the recorded entities of the replay and a player that moves them.\n";
            float end = 0.f;
            for (auto const& f : clip.frames) end = std::max(end, f.t);
            for (auto const& t : tracks) end = std::max(end, t.s.back().t);
            js += "const END = " + num(end, 2) + ";\n";
            js += "const FLOOR = " + num(floorY, 0) + ";\n";
            // where the viewer starts: at the recording player's first position, looking the way they looked
            float yaw = 0.f, pitch = 0.f;
            if (!clip.frames.empty()) yaw = clip.frames.front().yaw, pitch = clip.frames.front().pitch;
            js += "const START = { x: " + num(static_cast<float>(sx) + 0.5f, 2) + ", y: " + num(static_cast<float>(sy) + 0.2f, 2) + ", z: " +
                  num(static_cast<float>(sz) + 0.5f, 2) + ", yaw: " + num(yaw, 0) + ", pitch: " + num(pitch, 0) + " };\n";
            js += "const AREAS = [";
            for (size_t i = 0; i < areas.size(); ++i) js += (i ? "," : "") + std::string("[") + std::to_string(areas[i].first) + "," + std::to_string(areas[i].second) + "]";
            js += "];\nconst TRACKS = [\n";
            for (size_t i = 0; i < tracks.size(); ++i) {
                auto const& t = tracks[i];
                js += "{n:" + jsString(t.type) + ",name:" + jsString(t.name) + (t.skinned ? ",p:1" : "") + ",s:[";
                for (size_t k = 0; k < t.s.size(); ++k) {
                    auto const& s = t.s[k];
                    if (k) js += ",";
                    js += num(s.t, 2) + "," + num(s.x, 2) + "," + num(s.y, 2) + "," + num(s.z, 2) + "," + num(s.yaw, 0) + "," + num(s.pitch, 0);
                    if (t.skinned) js += "," + num(s.walk, 2) + "," + num(s.phase, 0) + "," + std::to_string(s.pose);
                }
                js += "]}" + std::string(i + 1 < tracks.size() ? ",\n" : "\n");
            }
            js += "];\n";
            js += kScriptBody;
            return js;
        }

        // The preset the game saved for "The Void" would put a stone platform into the world; the replay world wants nothing at all
        // where no block was recorded.
        const char* kVoidLayers = "{\"biome_id\":1,\"block_layers\":[{\"block_name\":\"minecraft:air\",\"count\":1}],\"encoding_version\":6,"
                                  "\"structure_options\":null,\"structure_version\":1,\"world_version\":\"version.post_1_18\"}\n";
    } // namespace

    Result writeWorld(ios::ReplayClip const& clip, fs::path const& worldsDir, Options const& opt) {
        Result res;
        std::error_code ec;
        const auto nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        const int64_t nowSec = nowMs / 1000;
        fs::path folder = worldsDir / ("Ma4Replay_" + hex(static_cast<uint64_t>(nowMs)));
        if (!opt.folderName.empty()) {
            if (opt.folderName.find_first_of(L"/\\:") != std::wstring::npos) {
                res.error = "invalid folder name";
                return res;
            }
            folder = worldsDir / opt.folderName;
            // an earlier replay in the same folder: only ever overwrite what this code wrote
            if (fs::exists(folder, ec) && !isReplayWorld(folder)) {
                res.error = "refusing to overwrite a folder that is not a replay world";
                return res;
            }
            fs::remove_all(folder / "db", ec);
        }
        fs::create_directories(folder / "db", ec);
        if (ec) {
            res.error = "cannot create " + folder.string() + ": " + ec.message();
            return res;
        }
        res.folder = folder;

        // ---- blocks -> chunks
        std::map<std::pair<int32_t, int32_t>, Chunk> chunks;
        const bool hasWorld = !clip.world.sections.empty();
        for (auto const& s : clip.world.sections) {
            Chunk& c = chunks[{ s.cx, s.cz }];
            Bytes rec;
            if (encodeSubchunk(clip.world, s, c.height, rec, res.blocks)) {
                c.sub[s.sy] = std::move(rec.v);
                ++res.subchunks;
            }
        }
        for (auto it = chunks.begin(); it != chunks.end();) {
            it = it->second.sub.empty() ? chunks.erase(it) : std::next(it);
        }
        res.chunks = static_cast<int>(chunks.size());

        // ---- spawn
        int sx = opt.spawnX, sy = opt.spawnY, sz = opt.spawnZ;
        if (opt.spawnFromClip && !clip.frames.empty()) {
            auto const& f = clip.frames.front();
            sx = static_cast<int>(std::floor(f.px));
            sy = static_cast<int>(std::floor(f.py));
            sz = static_cast<int>(std::floor(f.pz));
        }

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
            const std::string name = toUtf8(opt.levelName);
            setString(root, "LevelName", name);
            setInt(root, "LastPlayed", 4, nowSec);
            setInt(root, "RandomSeed", 4, opt.seed);
            setInt(root, "SpawnX", 3, sx);
            setInt(root, "SpawnY", 3, sy);
            setInt(root, "SpawnZ", 3, sz);
            setInt(root, "Time", 4, 6000);
            setInt(root, "currentTick", 4, 6000);
            setInt(root, "GameType", 3, 1);
            // easy, not peaceful: peaceful removes every hostile mob the replay spawns (they are creative-safe anyway)
            setInt(root, "Difficulty", 3, opt.playback ? 1 : 0);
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
        std::vector<Track> tracks = opt.playback ? buildTracks(clip) : std::vector<Track> {};
        const std::vector<SkinKind> kinds = opt.playback && opt.playerSkins ? assignSkins(clip, tracks) : std::vector<SkinKind> {};
        if (kinds.empty() || !writeResourcePack(folder, kinds)) {
            writeFile(folder / "world_resource_packs.json", emptyList, 3);
        } else {
            for (auto const& k : kinds) res.skins += k.png.empty() ? 0 : 1;
        }
        if (tracks.empty()) {
            writeFile(folder / "world_behavior_packs.json", emptyList, 3);
        } else {
            // chunk tiles (4 x 4 chunks) that hold blocks -> ticking areas, nearest to the spawn first (the game allows ten)
            std::map<std::pair<int, int>, bool> tiles;
            int lowest = 1 << 20;
            for (auto const& [pos, c] : chunks) {
                tiles[{ pos.first >> 2, pos.second >> 2 }] = true;
                for (auto const& [sub, rec] : c.sub) lowest = std::min(lowest, sub * 16);
            }
            std::vector<std::pair<int, int>> areas;
            for (auto const& [tile, unused] : tiles) areas.emplace_back((tile.first * 4 + 2) * 16, (tile.second * 4 + 2) * 16);
            std::sort(areas.begin(), areas.end(), [&](auto const& a, auto const& b) {
                auto d = [&](auto const& p) { return std::abs(p.first - sx) + std::abs(p.second - sz); };
                return d(a) < d(b);
            });
            if (areas.size() > 10) areas.resize(10);

            const fs::path pack = folder / "behavior_packs" / "ma4_replay";
            fs::create_directories(pack / "scripts", ec);
            const std::string manifest =
                "{\n  \"format_version\": 2,\n  \"header\": {\n    \"name\": \"ma4 Replay\",\n    \"description\": \"Plays back a replay recorded with ma4 Client\",\n"
                "    \"uuid\": \"" + std::string(kPackUuid) + "\",\n    \"version\": " + kPackVersion + ",\n    \"min_engine_version\": [1, 21, 90]\n  },\n"
                "  \"modules\": [\n    { \"type\": \"data\", \"uuid\": \"a3c1e7b2-8d4f-4c19-b5a6-2e9f0d718c45\", \"version\": [1, 0, 0] },\n"
                "    { \"type\": \"script\", \"language\": \"javascript\", \"uuid\": \"c7f40b9d-1e26-4d83-a05b-6b3d9e2f7a18\", \"version\": [1, 0, 0], "
                "\"entry\": \"scripts/main.js\" }\n  ],\n"
                "  \"dependencies\": [\n" +
                std::string(kinds.empty() ? "" : std::string("    { \"uuid\": \"") + kResourcePackUuid + "\", \"version\": " + kPackVersion + " },\n") +
                "    { \"module_name\": \"@minecraft/server\", \"version\": \"2.0.0\" },\n"
                "    { \"module_name\": \"@minecraft/server-ui\", \"version\": \"2.0.0\" }\n  ],\n"
                "  \"metadata\": { \"authors\": [ \"ma4 Client\" ] }\n}\n";
            writeFile(pack / "manifest.json", manifest.data(), manifest.size());
            if (!kinds.empty()) {
                fs::create_directories(pack / "entities", ec);
                for (auto const& k : kinds) {
                    const std::string json = kindBehaviorJson(k);
                    writeFile(pack / "entities" / (fileStem(k) + ".json"), json.data(), json.size());
                }
            }
            const std::string script = buildScript(clip, tracks, areas, sx, sy, sz, static_cast<float>(lowest == (1 << 20) ? -48 : lowest - 32));
            writeFile(pack / "scripts" / "main.js", script.data(), script.size());
            const std::string list = std::string("[\n  { \"pack_id\": \"") + kPackUuid + "\", \"version\": " + kPackVersion + " }\n]\n";
            writeFile(folder / "world_behavior_packs.json", list.data(), list.size());
            res.tracks = static_cast<int>(tracks.size());
        }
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
                static const uint8_t kFinalized[4] = { 2, 0, 0, 0 };
                static const uint8_t kTag3f[8] = { 0x49, 0x61, 0x4d, 0xed, 0x3f, 0x0d, 0x04, 0x9e };
                static const uint8_t kTag40[2] = { 0x00, 0x0a };
                static const uint8_t kTag41[1] = { 0x00 };
                for (auto const& [pos, c] : chunks) {
                    Bytes d3; // Data3D: height map + one biome palette (plains) shared by every subchunk
                    for (int16_t h : c.height) d3.u16(static_cast<uint16_t>(h));
                    d3.u8(1), d3.u32(1);
                    d3.v.insert(d3.v.end(), 23, 0xFF);
                    sink.put(chunkKey(pos.first, pos.second, 0x2B), d3.v);
                    static const uint8_t kVersion[1] = { 0x2A };
                    sink.put(chunkKey(pos.first, pos.second, 0x2C), kVersion, 1);
                    for (auto const& [sy, rec] : c.sub) sink.put(chunkKey(pos.first, pos.second, 0x2F, sy), rec);
                    sink.put(chunkKey(pos.first, pos.second, 0x36), kFinalized, 4);
                    sink.put(chunkKey(pos.first, pos.second, 0x3F), kTag3f, 8);
                    sink.put(chunkKey(pos.first, pos.second, 0x40), kTag40, 2);
                    sink.put(chunkKey(pos.first, pos.second, 0x41), kTag41, 1);
                }
            }
            if (!writeFile(folder / "db" / "000003.log", log.out.data(), log.out.size())) {
                res.error = "cannot write the world database";
                return res;
            }
            res.bytes = log.out.size();
        }
        (void)hasWorld;
        res.ok = true;
        return res;
    }

    bool isReplayWorld(fs::path const& folder) {
        std::error_code ec;
        return fs::is_regular_file(folder / "ma4_replay.json", ec) && fs::is_regular_file(folder / "level.dat", ec);
    }

    bool removeWorld(fs::path const& folder) {
        if (!isReplayWorld(folder)) return false;
        std::error_code ec;
        const auto n = fs::remove_all(folder, ec);
        return !ec && n > 0;
    }

    int removeAllReplayWorlds(fs::path const& worldsDir) {
        int removed = 0;
        std::error_code ec;
        std::vector<fs::path> victims;
        for (fs::directory_iterator it(worldsDir, ec), end; !ec && it != end; it.increment(ec)) {
            if (it->is_directory(ec) && isReplayWorld(it->path())) victims.push_back(it->path());
        }
        for (auto const& v : victims) removed += removeWorld(v) ? 1 : 0;
        return removed;
    }

    static std::wstring envVar(const wchar_t* name) {
        wchar_t* raw = nullptr;
        size_t len = 0;
        std::wstring out;
        if (_wdupenv_s(&raw, &len, name) == 0 && raw) out = raw;
        std::free(raw);
        return out;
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
