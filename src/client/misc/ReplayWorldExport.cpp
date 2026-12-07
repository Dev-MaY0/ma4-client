#include "ReplayWorldExport.h"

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

        void writePaletteEntry(Bytes& b, std::string const& name) {
            b.u8(10); // compound
            b.str16("");
            b.u8(8);
            b.str16("name");
            b.str16(name);
            b.u8(10);
            b.str16("states");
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
                        if (id == 0 || id >= world.palette.size() || isAirName(world.palette[id].name)) continue;
                        if (localOf[id] < 0) {
                            localOf[id] = static_cast<int>(names.size()) + 1; // 0 is air
                            std::string n = world.palette[id].name;
                            if (n.find(':') == std::string::npos) n = "minecraft:" + n;
                            names.push_back(std::move(n));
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
        };
        struct Track {
            std::string type;
            std::string name;
            bool player = false;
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
                push(kSelfId, "minecraft:armor_stand", selfName, true, { f.t, f.px, f.py, f.pz, f.yaw, f.pitch });
                for (auto const& e : f.entities) {
                    std::string type = "minecraft:armor_stand";
                    std::string name;
                    if (e.player) {
                        name = toUtf8(e.name);
                    } else if (auto it = typeName.find(e.type); it != typeName.end()) {
                        type = it->second;
                    }
                    push(e.id, type, name, e.player, { f.t, e.x, e.y, e.z, e.yaw, 0.f });
                }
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

function valid(e) {
    try { return typeof e.isValid === "function" ? e.isValid() : !!e.isValid; } catch (err) { return false; }
}

function lerpYaw(a, b, u) {
    let d = ((b - a + 540) % 360) - 180;
    return a + d * u;
}

function sampleAt(tr, t) {
    const s = tr.s, n = s.length / 6;
    let lo = 0, hi = n - 1;
    while (lo < hi) {
        const mid = (lo + hi + 1) >> 1;
        if (s[mid * 6] <= t) lo = mid; else hi = mid - 1;
    }
    const a = lo * 6;
    if (lo >= n - 1) return { x: s[a + 1], y: s[a + 2], z: s[a + 3], yaw: s[a + 4], pitch: s[a + 5] };
    const b = a + 6;
    const span = s[b] - s[a];
    const u = span > 0 ? Math.min(1, Math.max(0, (t - s[a]) / span)) : 0;
    return {
        x: s[a + 1] + (s[b + 1] - s[a + 1]) * u,
        y: s[a + 2] + (s[b + 2] - s[a + 2]) * u,
        z: s[a + 3] + (s[b + 3] - s[a + 3]) * u,
        yaw: lerpYaw(s[a + 4], s[b + 4], u),
        pitch: s[a + 5] + (s[b + 5] - s[a + 5]) * u,
    };
}

function spawnFor(tr, p, dim, tick) {
    let e;
    const where = { x: p.x, y: p.y, z: p.z };
    try { e = dim.spawnEntity(tr.n, where); }
    catch (err) {
        try { e = dim.spawnEntity("minecraft:armor_stand", where); if (!tr.name) tr.name = tr.n.replace("minecraft:", ""); }
        catch (err2) { retryAt.set(tr, tick + 40); return undefined; }
    }
    try { if (tr.name) e.nameTag = tr.name; } catch (err) {}
    try { e.addEffect("fire_resistance", 20000000, { showParticles: false }); } catch (err) {}
    try { e.addEffect("resistance", 20000000, { amplifier: 4, showParticles: false }); } catch (err) {}
    try { e.addTag("ma4_replay"); } catch (err) {}
    return e;
}

function clearAll() {
    for (const e of live.values()) { try { if (valid(e)) e.remove(); } catch (err) {} }
    live.clear();
}

function hud(tick) {
    const m = Math.floor(T / 60), s = Math.floor(T % 60);
    const em = Math.floor(END / 60), es = Math.floor(END % 60);
    const pad = (v) => (v < 10 ? "0" : "") + v;
    const S = "§";
    const text = (playing ? S + "aPLAY " : S + "ePAUSE ") + S + "f" + pad(m) + ":" + pad(s) + " / " + pad(em) + ":" + pad(es) + "  " + S + "7x" + speed;
    for (const p of world.getAllPlayers()) {
        try { p.onScreenDisplay.setActionBar(text); } catch (err) {}
    }
}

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
        const first = tr.s[0], last = tr.s[tr.s.length - 6];
        const active = T >= first && T <= last + 0.05;
        let e = live.get(i);
        if (!active) {
            if (e) { try { if (valid(e)) e.remove(); } catch (err) {} live.delete(i); }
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
            live.delete(i);
        }
    }

    if (tick % 4 === 0) hud(tick);
    if (tick % 20 === 0) {
        for (const p of players) {
            try { if (p.location.y < FLOOR) p.teleport({ x: START.x, y: START.y, z: START.z }); } catch (err) {}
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
});
)JS";

        std::string buildScript(ios::ReplayClip const& clip, std::vector<Track> const& tracks, std::vector<std::pair<int, int>> const& areas, int sx,
                                int sy, int sz, float floorY) {
            std::string js = "import { world, system } from \"@minecraft/server\";\n// Generated by ma4 Client: the recorded entities of the replay and a player that moves them.\n";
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
                js += "{n:" + jsString(t.type) + ",name:" + jsString(t.name) + ",s:[";
                for (size_t k = 0; k < t.s.size(); ++k) {
                    auto const& s = t.s[k];
                    if (k) js += ",";
                    js += num(s.t, 2) + "," + num(s.x, 2) + "," + num(s.y, 2) + "," + num(s.z, 2) + "," + num(s.yaw, 0) + "," + num(s.pitch, 0);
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
        writeFile(folder / "world_resource_packs.json", emptyList, 3);
        fs::remove_all(folder / "behavior_packs", ec);
        const std::vector<Track> tracks = opt.playback ? buildTracks(clip) : std::vector<Track> {};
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
                "    \"uuid\": \"" + std::string(kPackUuid) + "\",\n    \"version\": [1, 0, 0],\n    \"min_engine_version\": [1, 21, 0]\n  },\n"
                "  \"modules\": [\n    { \"type\": \"data\", \"uuid\": \"a3c1e7b2-8d4f-4c19-b5a6-2e9f0d718c45\", \"version\": [1, 0, 0] },\n"
                "    { \"type\": \"script\", \"language\": \"javascript\", \"uuid\": \"c7f40b9d-1e26-4d83-a05b-6b3d9e2f7a18\", \"version\": [1, 0, 0], "
                "\"entry\": \"scripts/main.js\" }\n  ],\n"
                "  \"dependencies\": [\n    { \"module_name\": \"@minecraft/server\", \"version\": \"2.0.0\" }\n  ]\n}\n";
            writeFile(pack / "manifest.json", manifest.data(), manifest.size());
            const std::string script = buildScript(clip, tracks, areas, sx, sy, sz, static_cast<float>(lowest == (1 << 20) ? -48 : lowest - 32));
            writeFile(pack / "scripts" / "main.js", script.data(), script.size());
            const std::string list = std::string("[\n  { \"pack_id\": \"") + kPackUuid + "\", \"version\": [1, 0, 0] }\n]\n";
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
