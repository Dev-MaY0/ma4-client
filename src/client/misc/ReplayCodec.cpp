#include "ReplayCodec.h"
#include "ReplayBlockStandIn.h"
#include "ReplayBlockTable.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace rcodec {

    // ================================================================================================ byte helpers
    bool rdVar(const uint8_t* d, size_t n, size_t& p, uint64_t& v) {
        v = 0;
        for (int s = 0; s < 70 && p < n; s += 7) {
            const uint8_t b = d[p++];
            v |= static_cast<uint64_t>(b & 0x7F) << s;
            if (!(b & 0x80)) return true;
        }
        return false;
    }

    void wrVar(Bytes& out, uint64_t v) {
        while (v >= 0x80) {
            out.push_back(static_cast<char>((v & 0x7F) | 0x80));
            v >>= 7;
        }
        out.push_back(static_cast<char>(v));
    }

    uint8_t Reader::u8() {
        if (p >= n) {
            ok = false;
            return 0;
        }
        return d[p++];
    }
    uint64_t Reader::var() {
        uint64_t v = 0;
        if (!rdVar(d, n, p, v)) ok = false;
        return ok ? v : 0;
    }
    uint16_t Reader::u16() {
        if (left() < 2) {
            ok = false;
            return 0;
        }
        uint16_t v;
        memcpy(&v, d + p, 2);
        p += 2;
        return v;
    }
    uint32_t Reader::u32() {
        if (left() < 4) {
            ok = false;
            return 0;
        }
        uint32_t v;
        memcpy(&v, d + p, 4);
        p += 4;
        return v;
    }
    uint64_t Reader::u64() {
        if (left() < 8) {
            ok = false;
            return 0;
        }
        uint64_t v;
        memcpy(&v, d + p, 8);
        p += 8;
        return v;
    }
    float Reader::f32() {
        const uint32_t v = u32();
        float f;
        memcpy(&f, &v, 4);
        return f;
    }
    void Reader::skip(size_t k) {
        if (left() < k) {
            ok = false;
            p = n;
            return;
        }
        p += k;
    }
    bool Reader::str(size_t& off, size_t& len) {
        const uint64_t l = var();
        if (!ok || l > left()) {
            ok = false;
            return false;
        }
        off = p;
        len = static_cast<size_t>(l);
        p += len;
        return true;
    }

    namespace {
        void put32(Bytes& out, uint32_t v) { out.append(reinterpret_cast<const char*>(&v), 4); }
        void putF(Bytes& out, float v) { out.append(reinterpret_cast<const char*>(&v), 4); }
        void put64(Bytes& out, uint64_t v) { out.append(reinterpret_cast<const char*>(&v), 8); }
        void putStr(Bytes& out, std::string const& s) {
            wrVar(out, s.size());
            out += s;
        }

        void skipStr(Reader& r) {
            size_t o, l;
            r.str(o, l);
        }

        // -------------------------------------------------------------------------------- network NBT
        bool skipNbtValue(Reader& r, uint8_t type, int depth) {
            if (depth > 40 || !r.ok) return false;
            switch (type) {
            case 1: r.skip(1); break;
            case 2: r.skip(2); break;
            case 3: r.var(); break;
            case 4: r.var(); break;
            case 5: r.skip(4); break;
            case 6: r.skip(8); break;
            case 7: {
                const int64_t n = r.zig();
                if (n < 0 || static_cast<uint64_t>(n) > r.left()) return false;
                r.skip(static_cast<size_t>(n));
                break;
            }
            case 8: skipStr(r); break;
            case 9: {
                const uint8_t et = r.u8();
                const int64_t n = r.zig();
                if (n < 0 || n > 1000000) return false;
                if (et == 0 && n > 0) return false;
                for (int64_t i = 0; i < n && r.ok; ++i) {
                    if (!skipNbtValue(r, et, depth + 1)) return false;
                }
                break;
            }
            case 10:
                for (;;) {
                    const uint8_t t = r.u8();
                    if (!r.ok) return false;
                    if (t == 0) break;
                    skipStr(r);
                    if (!skipNbtValue(r, t, depth + 1)) return false;
                }
                break;
            case 11:
            case 12: {
                const int64_t n = r.zig();
                if (n < 0 || n > 1000000) return false;
                for (int64_t i = 0; i < n && r.ok; ++i) r.var();
                break;
            }
            default: return false;
            }
            return r.ok;
        }
    } // namespace

    bool skipNetNbt(Reader& r) {
        const uint8_t t = r.u8();
        if (!r.ok) return false;
        if (t == 0) return true;
        skipStr(r);
        return skipNbtValue(r, t, 0);
    }

    // ================================================================================================ skins / PlayerList
    namespace {
        void skipImage(Reader& r) {
            r.i32();
            r.i32();
            const uint64_t n = r.var();
            if (n > r.left()) {
                r.ok = false;
                return;
            }
            r.skip(static_cast<size_t>(n));
        }

        // Verified against real recordings (all PlayerList packets parse to their last byte).
        bool skipSkin(Reader& r) {
            skipStr(r);
            skipStr(r);
            skipImage(r);
            uint64_t n = r.var();
            if (n > 4096) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                skipImage(r);
                r.var();
                r.f32();
                r.var();
            }
            skipImage(r);
            for (int i = 0; i < 5; ++i) skipStr(r);
            r.u8();
            r.skip(4);
            n = r.var();
            if (n > 4096) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                skipStr(r);
                skipStr(r);
                r.skip(16);
                r.u8();
                skipStr(r);
            }
            n = r.var();
            if (n > 4096) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                skipStr(r);
                r.skip(16);
            }
            for (int i = 0; i < 5; ++i) r.u8();
            skipStr(r);
            skipStr(r);
            return r.ok;
        }
    } // namespace

    bool parsePlayerList(const uint8_t* d, size_t n, std::vector<PlayerRecord>& out) {
        Reader r(d, n);
        r.var(); // header
        const uint64_t count = r.var();
        if (!r.ok || count > 4096) return false;
        for (uint64_t i = 0; i < count; ++i) {
            PlayerRecord rec;
            const size_t start = r.p;
            const uint64_t t = r.var();
            r.u8();
            if (t == 1) {
                rec.add = true;
                if (r.left() < 16) return false;
                rec.uuid.assign(reinterpret_cast<const char*>(d + r.p), 16);
                r.skip(16);
                rec.uidOff = r.p - start;
                rec.uid = r.zig();
                rec.uidEnd = r.p - start;
                size_t so, sl;
                if (!r.str(so, sl)) return false;
                rec.name.assign(reinterpret_cast<const char*>(d + so), sl);
                skipStr(r);
                skipStr(r);
                skipStr(r);
                r.i32();
                if (!skipSkin(r)) return false;
                r.u8();
                r.u8();
                r.u8();
                r.skip(4);
            } else {
                if (r.left() < 16) return false;
                rec.uuid.assign(reinterpret_cast<const char*>(d + r.p), 16);
                r.skip(16);
            }
            if (!r.ok) return false;
            rec.bytes.assign(reinterpret_cast<const char*>(d + start), r.p - start);
            out.push_back(std::move(rec));
        }
        return r.ok && r.left() == 0;
    }

    Bytes buildPlayerList(std::vector<PlayerRecord> const& records) {
        Bytes out;
        wrVar(out, 0x3F);
        wrVar(out, records.size());
        for (auto const& r : records) out += r.bytes;
        return out;
    }

    PlayerRecord makeRemoveRecord(Bytes const& uuid) {
        PlayerRecord rec;
        rec.add = false;
        rec.uuid = uuid;
        rec.bytes.push_back('\0');
        rec.bytes.push_back('\1');
        rec.bytes += uuid;
        return rec;
    }

    PlayerRecord shiftPlayerRecord(PlayerRecord const& rec, int64_t delta) {
        if (!rec.add || rec.uidEnd <= rec.uidOff || rec.uidEnd > rec.bytes.size()) return rec;
        PlayerRecord out = rec;
        Bytes b = rec.bytes.substr(0, rec.uidOff);
        wrVar(b, zz(rec.uid + delta));
        out.uidEnd = b.size();
        b += rec.bytes.substr(rec.uidEnd);
        out.bytes = std::move(b);
        out.uid = rec.uid + delta;
        return out;
    }

    namespace {
        // The UUID of a replayed player is salted (XOR of its last 8 bytes, so applying it twice gives the original): the
        // recorder replays his own recording, so his own UUID is also the one of the local player of the replay world and
        // two players with one UUID make the client's player map / skin cache fall over.
        void saltUuidAt(Bytes& b, size_t off) {
            if (b.size() < off + 16) return;
            for (size_t i = 8; i < 16; ++i) b[off + i] = static_cast<char>(b[off + i] ^ static_cast<char>(0xA5));
        }
    } // namespace

    Bytes shiftPlayerList(const uint8_t* d, size_t n, int64_t delta) {
        std::vector<PlayerRecord> recs;
        if (!parsePlayerList(d, n, recs)) return {};
        for (auto& r : recs) {
            r = shiftPlayerRecord(r, delta);
            saltUuidAt(r.bytes, 2); // [type var][1 byte][uuid]: the type is 0 or 1, one byte
            if (r.uuid.size() == 16) saltUuidAt(r.uuid, 0);
        }
        return buildPlayerList(recs);
    }

    // ================================================================================================ items
    namespace {
        struct ItemSpan {
            size_t begin = 0, end = 0;
            size_t nidOff = 0;
            int16_t nid = 0;
            size_t bridOff = 0, bridEnd = 0;
            uint64_t brid = 0;
        };

        bool readItem(Reader& r, ItemSpan& it) {
            it.begin = r.p;
            it.nidOff = r.p;
            it.nid = r.i16();
            r.u16();
            r.var();
            if (r.u8()) r.var();
            it.bridOff = r.p;
            it.brid = r.var();
            it.bridEnd = r.p;
            const uint64_t len = r.var();
            if (!r.ok || len > r.left()) return false;
            r.skip(static_cast<size_t>(len));
            it.end = r.p;
            return r.ok;
        }

        struct Splice {
            size_t b, e;
            Bytes repl;
        };

        Bytes applySplices(const uint8_t* d, size_t n, std::vector<Splice>& sp) {
            std::sort(sp.begin(), sp.end(), [](Splice const& a, Splice const& b) { return a.b < b.b; });
            Bytes out;
            out.reserve(n + 16);
            size_t pos = 0;
            for (auto const& s : sp) {
                if (s.b < pos || s.e < s.b || s.e > n) continue;
                out.append(reinterpret_cast<const char*>(d) + pos, s.b - pos);
                out += s.repl;
                pos = s.e;
            }
            out.append(reinterpret_cast<const char*>(d) + pos, n - pos);
            return out;
        }

        bool skipMetadata(Reader& r) {
            const uint64_t n = r.var();
            if (n > 512) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                const uint64_t key = r.var();
                const uint64_t typ = r.var();
                r.u8(); // the extra byte every entry of this version carries
                if (key == 0 || key == 92) {
                    r.var();
                    continue;
                }
                switch (typ) {
                case 0: r.u8(); break;
                case 1: r.u16(); break;
                case 2: r.var(); break;
                case 3: r.f32(); break;
                case 4: skipStr(r); break;
                case 6: r.var(); r.var(); r.var(); break;
                case 7: r.var(); break;
                case 8: r.skip(12); break;
                default: return false; // NBT / unknown: not supported
                }
            }
            return r.ok;
        }

        bool skipProperties(Reader& r) {
            uint64_t n = r.var();
            if (n > 512) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                r.var();
                r.var();
            }
            n = r.var();
            if (n > 512) return false;
            for (uint64_t i = 0; i < n && r.ok; ++i) {
                r.var();
                r.f32();
            }
            return r.ok;
        }
    } // namespace

    // ================================================================================================ AddPlayer
    bool parseAddPlayer(const uint8_t* d, size_t n, AddPlayerInfo& out) {
        Reader r(d, n);
        r.var();
        if (r.left() < 16) return false;
        out.uuid.assign(reinterpret_cast<const char*>(d + r.p), 16);
        r.skip(16);
        size_t so, sl;
        if (!r.str(so, sl)) return false;
        out.name.assign(reinterpret_cast<const char*>(d + so), sl);
        out.ridOff = r.p;
        out.rid = r.var();
        out.ridEnd = r.p;
        skipStr(r);
        out.posOff = r.p;
        r.skip(12 + 12 + 12);
        ItemSpan it;
        out.itemOff = r.p;
        if (!readItem(r, it)) return false;
        out.itemEnd = r.p;
        r.var(); // game mode
        if (!skipMetadata(r) || !skipProperties(r)) return false;
        out.uidOff = r.p;
        out.uid = static_cast<int64_t>(r.u64());
        return r.ok;
    }

    Bytes shiftAddPlayer(const uint8_t* d, size_t n, int64_t delta) {
        AddPlayerInfo a;
        if (!parseAddPlayer(d, n, a)) return {};
        Bytes out(reinterpret_cast<const char*>(d), a.ridOff);
        {
            Reader hr(d, n);
            hr.var(); // header
            saltUuidAt(out, hr.p);
        }
        wrVar(out, a.rid + static_cast<uint64_t>(delta));
        out.append(reinterpret_cast<const char*>(d) + a.ridEnd, a.uidOff - a.ridEnd);
        put64(out, static_cast<uint64_t>(a.uid + delta));
        out.append(reinterpret_cast<const char*>(d) + a.uidOff + 8, n - (a.uidOff + 8));
        return out;
    }

    Bytes buildAddPlayer(Bytes const& uuid, std::string const& name, uint64_t rid, int64_t uid, float x, float y, float z, float pitch,
                         float yaw, float headYaw) {
        Bytes o;
        wrVar(o, 0x0C);
        o += uuid.size() == 16 ? uuid : Bytes(16, '\0');
        putStr(o, name);
        wrVar(o, rid);
        putStr(o, "");           // platform chat id
        putF(o, x);
        putF(o, y);
        putF(o, z);
        putF(o, 0.f);
        putF(o, 0.f);
        putF(o, 0.f);            // velocity
        putF(o, pitch);
        putF(o, yaw);
        putF(o, headYaw);
        o.append(8, '\0');       // held item: air
        wrVar(o, zz(0));         // game mode
        // metadata: the flags every player has (can climb, breathing, has collision, affected by gravity)
        wrVar(o, 1);
        wrVar(o, 0);             // key: flags
        wrVar(o, 7);             // type: long
        o.push_back('\0');
        const uint64_t flags = (1ull << 19) | (1ull << 35) | (1ull << 48) | (1ull << 49);
        wrVar(o, zz(static_cast<int64_t>(flags)));
        wrVar(o, 0);             // int properties
        wrVar(o, 0);             // float properties
        put64(o, static_cast<uint64_t>(uid));
        o.push_back('\1');       // permission level: member
        o.push_back('\0');       // command permission
        o.push_back('\0');       // ability layers
        wrVar(o, 0);             // links
        o.push_back('\0');       // passenger of block
        putStr(o, "");           // device id
        put32(o, 7);             // device os
        return o;
    }

    Bytes buildMoveActorAbsolute(uint64_t rid, float x, float y, float z, float pitch, float yaw, float headYaw, bool onGround, bool teleport) {
        Bytes o;
        wrVar(o, 0x12);
        wrVar(o, rid);
        o.push_back(static_cast<char>((onGround ? 1 : 0) | (teleport ? 2 : 0)));
        putF(o, x);
        putF(o, y);
        putF(o, z);
        auto ang = [](float deg) { return static_cast<char>(static_cast<int>(std::lround(deg * (256.f / 360.f))) & 0xFF); };
        o.push_back(ang(pitch));
        o.push_back(ang(yaw));
        o.push_back(ang(headYaw));
        return o;
    }

    Bytes buildSetFlags(uint64_t rid, uint64_t flags) {
        Bytes o;
        wrVar(o, 0x27);
        wrVar(o, rid);
        wrVar(o, 1);
        wrVar(o, 0);
        wrVar(o, 7);
        o.push_back('\0');
        wrVar(o, zz(static_cast<int64_t>(flags)));
        wrVar(o, 0);
        wrVar(o, 0);
        wrVar(o, 0); // tick
        return o;
    }

    Bytes buildAnimate(uint8_t action, uint64_t rid) {
        Bytes o;
        wrVar(o, 0x2C);
        o.push_back(static_cast<char>(action));
        wrVar(o, rid);
        putF(o, 0.f);
        o.push_back('\0'); // no swing source
        o.push_back('\0'); // hand
        return o;
    }

    // ================================================================================================ StartGame
    bool parseStartGameIds(const uint8_t* d, size_t n, int64_t& uid, uint64_t& rid) {
        Reader r(d, n);
        r.var();
        uid = r.zig();
        rid = r.var();
        return r.ok;
    }

    bool parseStartGameHashes(const uint8_t* d, size_t n, bool& hashes) {
        Reader r(d, n);
        r.var();
        r.zig();
        r.var();
        r.zig();
        r.skip(12 + 8 + 8 + 2);
        skipStr(r);
        r.zig(); r.zig(); r.zig();
        r.u8(); r.zig();
        r.zig(); r.var(); r.zig();
        r.u8(); r.zig(); r.u8(); r.u8(); r.u8();
        r.zig(); r.var(); r.u8(); skipStr(r);
        r.skip(8);
        r.u8(); r.u8(); r.u8(); r.var(); r.var(); r.u8(); r.u8();
        uint64_t ng = r.var();
        if (ng > 4096) return false;
        for (uint64_t i = 0; i < ng && r.ok; ++i) {
            skipStr(r);
            r.u8();
            const uint64_t t = r.var();
            r.skip(t == 1 ? 1 : 4);
        }
        const int32_t ne = r.i32();
        if (ne < 0 || ne > 4096) return false;
        for (int32_t i = 0; i < ne && r.ok; ++i) {
            skipStr(r);
            r.u8();
        }
        r.u8(); r.u8(); r.u8();
        r.u8();
        r.skip(4);
        for (int i = 0; i < 10; ++i) r.u8();
        skipStr(r);
        r.skip(8);
        r.u8();
        skipStr(r);
        skipStr(r);
        r.u8(); r.u8(); r.u8(); r.zig(); r.u8();
        for (int i = 0; i < 3; ++i) skipStr(r);
        r.u8(); r.zig(); r.u8(); r.skip(8); r.zig();
        const uint64_t nbp = r.var();
        if (nbp > 100000) return false;
        for (uint64_t i = 0; i < nbp && r.ok; ++i) {
            skipStr(r);
            if (!skipNetNbt(r)) return false;
        }
        skipStr(r);
        r.u8();
        skipStr(r);
        if (!skipNetNbt(r)) return false;
        r.skip(8 + 16);
        r.u8();
        const uint8_t h = r.u8();
        if (!r.ok) return false;
        hashes = h != 0;
        return true;
    }

    // ================================================================================================ item registry
    bool parseItemRegistry(const uint8_t* d, size_t n, ItemRegistry& out) {
        Reader r(d, n);
        r.var();
        const uint64_t count = r.var();
        if (!r.ok || count > 100000) return false;
        for (uint64_t i = 0; i < count; ++i) {
            size_t so, sl;
            if (!r.str(so, sl)) return false;
            const int16_t id = r.i16();
            r.u8();
            r.zig();
            if (!skipNetNbt(r)) return false;
            if (!r.ok) return false;
            std::string name(reinterpret_cast<const char*>(d + so), sl);
            out.byName[name] = id;
            out.byId[id] = std::move(name);
        }
        return true;
    }

    // ================================================================================================ block ids
    bool isCustomBlockHash(int32_t id) {
        if (id > -65536 && id < 65536) return false; // sequential ids of a server without hashes
        const int32_t* b = table::kKnownBlocks;
        const int32_t* e = b + sizeof(table::kKnownBlocks) / sizeof(int32_t);
        return !std::binary_search(b, e, id);
    }

    bool vanillaBlockHash(std::string const& name, int32_t& hash) {
        const table::NameHash* b = table::kBlockDefaults;
        const table::NameHash* e = b + sizeof(table::kBlockDefaults) / sizeof(table::NameHash);
        const table::NameHash* it = std::lower_bound(b, e, name, [](table::NameHash const& a, std::string const& n) {
            return strcmp(a.name, n.c_str()) < 0;
        });
        if (it == e || name != it->name) return false;
        hash = it->hash;
        return true;
    }

    // ================================================================================================ rewriter
    namespace {
        constexpr uint64_t kBlockHashMask = 0xFFFFFFFFull;

        int32_t asId(uint64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v & kBlockHashMask)); }
        uint64_t fromId(int32_t id) { return static_cast<uint64_t>(static_cast<uint32_t>(id)); }

        int32_t standInHash(std::string const& fullName) {
            std::string n = fullName;
            if (n.rfind("minecraft:", 0) == 0) n.erase(0, 10);
            int32_t h = 0;
            if (vanillaBlockHash(n, h)) return h;
            vanillaBlockHash("stone", h);
            return h;
        }

        /// A persistent palette entry (network NBT {name, states, version}) of the stand-in block.
        Bytes standInNbt(std::string const& name, bool leaves, bool hasVersion, int64_t version) {
            Bytes o;
            o.push_back('\x0a');
            o.push_back('\0');
            o.push_back('\x08');
            putStr(o, "name");
            putStr(o, name);
            o.push_back('\x0a');
            putStr(o, "states");
            if (leaves) {
                o.push_back('\x01');
                putStr(o, "persistent_bit");
                o.push_back('\1');
                o.push_back('\x01');
                putStr(o, "update_bit");
                o.push_back('\0');
            }
            o.push_back('\0');
            if (hasVersion) {
                o.push_back('\x03');
                putStr(o, "version");
                wrVar(o, zz(version));
            }
            o.push_back('\0');
            return o;
        }

        /// Reads one palette entry; reports its block name and version tag.
        bool scanBlockNbt(Reader& r, std::string& name, bool& hasVersion, int64_t& version, size_t* nameBegin = nullptr, size_t* nameEnd = nullptr) {
            const uint8_t root = r.u8();
            if (!r.ok || root != 10) return false;
            skipStr(r); // root name
            for (;;) {
                const uint8_t t = r.u8();
                if (!r.ok) return false;
                if (t == 0) break;
                size_t so, sl;
                if (!r.str(so, sl)) return false;
                std::string tag(reinterpret_cast<const char*>(r.d + so), sl);
                if (t == 8 && tag == "name") {
                    size_t vo, vl;
                    const size_t ps = r.p;
                    if (!r.str(vo, vl)) return false;
                    if (nameBegin) *nameBegin = ps;
                    if (nameEnd) *nameEnd = r.p;
                    name.assign(reinterpret_cast<const char*>(r.d + vo), vl);
                } else if (t == 3 && tag == "version") {
                    version = r.zig();
                    hasVersion = true;
                } else if (!skipNbtValue(r, t, 1)) {
                    return false;
                }
            }
            return r.ok;
        }

        /// A vanilla block name of a persistent palette. Bedrock takes a name without a namespace as "minecraft:<name>", and
        /// some servers (the Hive hub) write their palettes that way ("air", "dark_oak_stairs"): those are vanilla blocks, not
        /// server blocks. A short name the vanilla table does not know is not vanilla.
        bool isVanillaBlockName(std::string const& n) {
            if (n.rfind("minecraft:", 0) == 0) return true;
            if (n.find(':') != std::string::npos) return false;
            int32_t h = 0;
            return vanillaBlockHash(n, h);
        }

        /// Vanilla blocks that were renamed after the version a server records with: the current name, empty when the name is not
        /// one of them. The block states are the same, so only the name is rewritten.
        std::string currentNameOf(std::string const& n) {
            static const std::pair<const char*, const char*> renamed[] = {
                { "chain", "minecraft:iron_chain" }, // 1.21.9: chain -> iron_chain (pillar_axis unchanged)
            };
            for (auto const& r : renamed) {
                if (n == r.first) return r.second;
            }
            return {};
        }

        struct BlockCtx {
            bool hashed = true;
            RewriteStats* stats = nullptr;
            bool changed = false;
            std::unordered_set<std::string> const* custom = nullptr; // names the local world defines itself (pack set)
            std::unordered_map<std::string, uint64_t>* log = nullptr; // diagnostics: stand-in names
        };

        int32_t mapHash(int32_t id, BlockCtx& c) {
            if (!c.hashed || !isCustomBlockHash(id)) return id;
            c.changed = true;
            if (c.stats) ++c.stats->blocks, ++c.stats->blocksHashed;
            return standInHash("minecraft:stone");
        }

        /// One sub chunk (version 1 / 8 / 9) at r.p -> `out`. False when the layout is not understood.
        bool rewriteSubChunkData(Reader& r, Bytes& out, BlockCtx& c) {
            const uint8_t ver = r.u8();
            if (!r.ok || (ver != 1 && ver != 8 && ver != 9)) return false;
            out.push_back(static_cast<char>(ver));
            uint8_t layers = 1;
            if (ver != 1) {
                layers = r.u8();
                out.push_back(static_cast<char>(layers));
            }
            if (ver == 9) out.push_back(static_cast<char>(r.u8()));
            if (layers > 8) return false;
            for (uint8_t k = 0; k < layers; ++k) {
                const uint8_t hdr = r.u8();
                if (!r.ok) return false;
                out.push_back(static_cast<char>(hdr));
                const int bpb = hdr >> 1;
                const bool runtime = (hdr & 1) != 0;
                if (bpb != 0) {
                    if (bpb != 1 && bpb != 2 && bpb != 3 && bpb != 4 && bpb != 5 && bpb != 6 && bpb != 8 && bpb != 16) return false;
                    const int per = 32 / bpb;
                    const size_t words = static_cast<size_t>((4096 + per - 1) / per);
                    if (r.left() < words * 4) return false;
                    out.append(reinterpret_cast<const char*>(r.d) + r.p, words * 4);
                    r.skip(words * 4);
                }
                int64_t pc = 1;
                if (bpb != 0) {
                    pc = r.zig();
                    if (pc < 0 || pc > 4096) return false;
                    wrVar(out, zz(pc));
                }
                for (int64_t i = 0; i < pc; ++i) {
                    if (runtime) {
                        const int32_t id = static_cast<int32_t>(r.zig());
                        if (!r.ok) return false;
                        wrVar(out, zz(mapHash(id, c)));
                    } else {
                        const size_t b = r.p;
                        std::string name;
                        bool hasV = false;
                        int64_t ver2 = 0;
                        size_t nb = 0, ne = 0;
                        if (!scanBlockNbt(r, name, hasV, ver2, &nb, &ne)) return false;
                        const size_t e = r.p;
                        const std::string current = name.empty() || name.find(':') != std::string::npos ? std::string() : currentNameOf(name);
                        if (!current.empty() && ne > nb) {
                            // renamed vanilla block: the same NBT with the current name
                            out.append(reinterpret_cast<const char*>(r.d) + b, nb - b);
                            wrVar(out, current.size());
                            out += current;
                            out.append(reinterpret_cast<const char*>(r.d) + ne, e - ne);
                            c.changed = true;
                        } else if (!name.empty() && !isVanillaBlockName(name) && !(c.custom && c.custom->count(name))) {
                            const auto st = replayexport::standInFor(name);
                            out += standInNbt(st.name, st.leaves, hasV, ver2);
                            c.changed = true;
                            if (c.stats) ++c.stats->blocks;
                            if (c.log) ++(*c.log)[name];
                        } else {
                            out.append(reinterpret_cast<const char*>(r.d) + b, e - b);
                        }
                    }
                }
            }
            return r.ok;
        }
    } // namespace

    void Rewriter::clear() {
        itemsActive_ = false;
        customBlocks_.clear();
        itemMap_.clear();
        itemStandIn_.clear();
        itemStandInArmor_.clear();
        stats_ = {};
    }

    namespace {
        bool hasTok(std::string const& n, char const* t) { return n.find(t) != std::string::npos; }

        /// A vanilla item that looks about right for a server-only item (by words in its name).
        std::string itemStandInName(std::string name, bool armorSlot, int slot) {
            if (const size_t c = name.find(':'); c != std::string::npos) name.erase(0, c + 1);
            if (armorSlot) {
                if (hasTok(name, "helmet") || hasTok(name, "hat") || hasTok(name, "crown") || hasTok(name, "mask") || hasTok(name, "cap") ||
                    hasTok(name, "head"))
                    return "minecraft:leather_helmet";
                if (hasTok(name, "chest") || hasTok(name, "tunic") || hasTok(name, "robe") || hasTok(name, "jacket") || hasTok(name, "shirt"))
                    return "minecraft:leather_chestplate";
                if (hasTok(name, "legging") || hasTok(name, "pants")) return "minecraft:leather_leggings";
                if (hasTok(name, "boots") || hasTok(name, "shoe")) return "minecraft:leather_boots";
                return {}; // a cosmetic of a server: better nothing than a wrong piece of armour
            }
            (void)slot;
            if (hasTok(name, "pickaxe")) return "minecraft:iron_pickaxe";
            if (hasTok(name, "sword") || hasTok(name, "blade")) return "minecraft:iron_sword";
            if (hasTok(name, "axe")) return "minecraft:iron_axe";
            if (hasTok(name, "shovel")) return "minecraft:iron_shovel";
            if (hasTok(name, "hoe")) return "minecraft:iron_hoe";
            if (hasTok(name, "bow")) return "minecraft:bow";
            if (hasTok(name, "compass")) return "minecraft:compass";
            if (hasTok(name, "star")) return "minecraft:nether_star";
            if (hasTok(name, "book")) return "minecraft:book";
            if (hasTok(name, "key")) return "minecraft:tripwire_hook";
            if (hasTok(name, "potion")) return "minecraft:potion";
            if (hasTok(name, "apple") || hasTok(name, "food")) return "minecraft:apple";
            if (hasTok(name, "stick") || hasTok(name, "wand") || hasTok(name, "rod")) return "minecraft:stick";
            if (hasTok(name, "helmet") || hasTok(name, "hat") || hasTok(name, "crown")) return "minecraft:leather_helmet";
            return "minecraft:paper";
        }
    } // namespace

    void Rewriter::setItems(Bytes const& recordedPacket, Bytes const& localPacket) {
        itemsActive_ = false;
        itemMap_.clear();
        itemStandIn_.clear();
        itemStandInArmor_.clear();
        ItemRegistry rec, loc;
        if (recordedPacket.empty() || localPacket.empty()) return;
        if (!parseItemRegistry(reinterpret_cast<const uint8_t*>(recordedPacket.data()), recordedPacket.size(), rec)) return;
        if (!parseItemRegistry(reinterpret_cast<const uint8_t*>(localPacket.data()), localPacket.size(), loc)) return;
        for (auto const& [rid, name] : rec.byId) {
            auto it = loc.byName.find(name);
            if (it != loc.byName.end()) {
                if (it->second != rid) itemMap_[rid] = it->second;
                continue;
            }
            auto stand = [&](bool armor) -> int16_t {
                const std::string sn = itemStandInName(name, armor, 0);
                if (sn.empty()) return 0;
                auto s = loc.byName.find(sn);
                return s == loc.byName.end() ? static_cast<int16_t>(0) : s->second;
            };
            itemStandIn_[rid] = stand(false);
            itemStandInArmor_[rid] = stand(true);
        }
        itemsActive_ = true;
    }

    int16_t Rewriter::mapItem(int16_t id, int slotKind, bool& standIn) const {
        standIn = false;
        if (id == 0) return 0;
        if (auto it = itemMap_.find(id); it != itemMap_.end()) return it->second;
        auto const& st = slotKind >= 1 ? itemStandInArmor_ : itemStandIn_;
        if (auto it = st.find(id); it != st.end()) {
            standIn = true;
            return it->second;
        }
        return id;
    }

    int32_t Rewriter::mapBlock(int32_t id, bool& changed) const {
        if (!hashedBlocks_ || !isCustomBlockHash(id)) return id;
        changed = true;
        return standInHash("minecraft:stone");
    }

    bool Rewriter::rewriteItems(int packetId, const uint8_t* d, size_t n, Bytes& out) {
        Reader r(d, n);
        r.var();
        std::vector<std::pair<ItemSpan, int>> items; // span, slot kind (0 = hand, >= 1 armor)
        auto take = [&](int kind) {
            ItemSpan it;
            if (!readItem(r, it)) return false;
            items.push_back({ it, kind });
            return true;
        };
        if (packetId == 0x0C) {
            AddPlayerInfo a;
            if (!parseAddPlayer(d, n, a)) return false;
            Reader ir(d, n, a.itemOff);
            ItemSpan it;
            if (!readItem(ir, it)) return false;
            items.push_back({ it, 0 });
        } else if (packetId == 0x0F) {
            r.zig();
            r.var();
            if (!take(0)) return false;
        } else if (packetId == 0x1F) {
            r.var();
            if (!take(0)) return false;
        } else if (packetId == 0x20) {
            r.var();
            for (int i = 1; i <= 5; ++i) {
                if (!take(i)) return false;
            }
        } else {
            return false;
        }
        std::vector<Splice> sp;
        bool changed = false;
        for (auto const& [it, kind] : items) {
            if (it.nid == 0) continue;
            bool standIn = false;
            const int16_t nid = mapItem(it.nid, kind, standIn);
            if (nid != it.nid) {
                Bytes repl;
                repl.append(reinterpret_cast<const char*>(&nid), 2);
                sp.push_back({ it.nidOff, it.nidOff + 2, std::move(repl) });
                changed = true;
                ++stats_.items;
                if (standIn) ++stats_.itemsStandIn;
                if (nid == 0) {
                    // the item became "nothing": an air stack has no count, meta, stack id or extra data worth keeping, but a
                    // stack of nothing with a count is accepted too - keep the layout, only the id changes
                }
            }
            if (it.brid != 0) {
                bool bc = false;
                const int32_t nb = mapBlock(asId(it.brid), bc);
                if (bc) {
                    Bytes repl;
                    wrVar(repl, fromId(nb));
                    sp.push_back({ it.bridOff, it.bridEnd, std::move(repl) });
                    changed = true;
                    ++stats_.blocks;
                }
            }
        }
        if (!changed) return false;
        out = applySplices(d, n, sp);
        return true;
    }

    bool Rewriter::rewriteUpdateBlock(int /*packetId*/, const uint8_t* d, size_t n, Bytes& out) {
        Reader r(d, n);
        r.var();
        r.zig();
        r.var();
        r.zig();
        const size_t off = r.p;
        const uint64_t v = r.var();
        const size_t end = r.p;
        if (!r.ok) return false;
        bool changed = false;
        const int32_t nb = mapBlock(asId(v), changed);
        if (!changed) return false;
        ++stats_.blocks;
        Bytes repl;
        wrVar(repl, fromId(nb));
        out.assign(reinterpret_cast<const char*>(d), off);
        out += repl;
        out.append(reinterpret_cast<const char*>(d) + end, n - end);
        return true;
    }

    bool Rewriter::rewriteBlockUpdates(const uint8_t* d, size_t n, Bytes& out) {
        Reader r(d, n);
        r.var();
        r.zig();
        r.zig();
        r.zig();
        std::vector<Splice> sp;
        bool changed = false;
        for (int list = 0; list < 2; ++list) {
            const uint64_t count = r.var();
            if (!r.ok || count > 1000000) return false;
            for (uint64_t i = 0; i < count; ++i) {
                r.zig();
                r.var();
                r.zig();
                const size_t off = r.p;
                const uint64_t v = r.var();
                const size_t end = r.p;
                r.var();
                r.zig();
                r.var();
                if (!r.ok) return false;
                bool bc = false;
                const int32_t nb = mapBlock(asId(v), bc);
                if (bc) {
                    Bytes repl;
                    wrVar(repl, fromId(nb));
                    sp.push_back({ off, end, std::move(repl) });
                    changed = true;
                    ++stats_.blocks;
                }
            }
        }
        if (!changed) return false;
        out = applySplices(d, n, sp);
        return true;
    }

    bool Rewriter::rewriteSubChunkPacket(const uint8_t* d, size_t n, Bytes& out) {
        Reader r(d, n);
        r.var();
        const uint8_t cache = r.u8();
        if (cache) return false; // payloads are blobs the client holds, nothing to edit here
        r.var();
        r.skip(12);
        const uint64_t count = r.var();
        if (!r.ok || count > 4096) return false;
        BlockCtx c;
        c.hashed = hashedBlocks_;
        c.stats = &stats_;
        c.custom = &customBlocks_;
        c.log = standInLog_;
        Bytes o;
        size_t copied = 0;
        auto copyUpTo = [&](size_t to) {
            o.append(reinterpret_cast<const char*>(d) + copied, to - copied);
            copied = to;
        };
        for (uint64_t i = 0; i < count; ++i) {
            r.skip(4);
            const uint8_t has = r.u8();
            if (has) {
                const size_t lstart = r.p; // where the payload length varint begins
                const uint64_t len = r.var();
                if (!r.ok || len > r.left()) return false;
                const size_t pstart = r.p;
                Reader pr(d, pstart + static_cast<size_t>(len), pstart);
                Bytes sub;
                BlockCtx local = c;
                local.changed = false;
                const bool ok = rewriteSubChunkData(pr, sub, local);
                if (ok && local.changed) {
                    sub.append(reinterpret_cast<const char*>(d) + pr.p, pstart + static_cast<size_t>(len) - pr.p);
                    copyUpTo(lstart);
                    wrVar(o, sub.size());
                    o += sub;
                    copied = pstart + static_cast<size_t>(len);
                    c.changed = true;
                }
                r.skip(static_cast<size_t>(len));
            }
            r.u8();
            if (r.u8()) {
                for (int k = 0; k < 16; ++k) {
                    const uint64_t l = r.var();
                    if (l > r.left()) return false;
                    r.skip(static_cast<size_t>(l));
                }
            }
            r.u8();
            if (r.u8()) {
                for (int k = 0; k < 16; ++k) {
                    const uint64_t l = r.var();
                    if (l > r.left()) return false;
                    r.skip(static_cast<size_t>(l));
                }
            }
            if (r.u8()) r.skip(8);
            if (!r.ok) return false;
        }
        if (!c.changed) return false;
        copyUpTo(n);
        out = std::move(o);
        return true;
    }

    bool Rewriter::rewriteLevelChunk(const uint8_t* d, size_t n, Bytes& out) {
        Reader r(d, n);
        r.var();
        r.zig();
        r.zig();
        r.zig();
        const uint64_t cnt = r.var();
        if (r.u8()) r.zig();
        const uint8_t cache = r.u8();
        if (cache) return false;
        const uint64_t blobs = r.var();
        if (blobs != 0) return false;
        const size_t lenOff = r.p;
        const uint64_t plen = r.var();
        const size_t pstart = r.p;
        if (!r.ok || plen > r.left()) return false;
        if (cnt == 0 || cnt > 64) return false; // request mode / no sub chunks in the payload
        Reader pr(d, pstart + static_cast<size_t>(plen), pstart);
        BlockCtx c;
        c.hashed = hashedBlocks_;
        c.stats = &stats_;
        c.custom = &customBlocks_;
        c.log = standInLog_;
        Bytes sub;
        for (uint64_t i = 0; i < cnt; ++i) {
            if (!rewriteSubChunkData(pr, sub, c)) return false;
        }
        if (!c.changed) return false;
        const size_t pend = pstart + static_cast<size_t>(plen);
        sub.append(reinterpret_cast<const char*>(d) + pr.p, pend - pr.p);
        out.assign(reinterpret_cast<const char*>(d), lenOff);
        wrVar(out, sub.size());
        out += sub;
        out.append(reinterpret_cast<const char*>(d) + pend, n - pend);
        return true;
    }

    bool Rewriter::rewrite(int packetId, const uint8_t* d, size_t n, Bytes& out) {
        bool changed = false;
        switch (packetId) {
        case 0x0C:
        case 0x0F:
        case 0x1F:
        case 0x20:
            if (!itemsActive_ && !hashedBlocks_) return false;
            changed = rewriteItems(packetId, d, n, out);
            break;
        case 0x15:
        case 0x6E:
            if (!hashedBlocks_) return false;
            changed = rewriteUpdateBlock(packetId, d, n, out);
            break;
        case 0xAC:
            if (!hashedBlocks_) return false;
            changed = rewriteBlockUpdates(d, n, out);
            break;
        case 0xAE:
            changed = rewriteSubChunkPacket(d, n, out);
            break;
        case 0x3A:
            changed = rewriteLevelChunk(d, n, out);
            break;
        default:
            return false;
        }
        if (changed) ++stats_.packets;
        return changed;
    }

} // namespace rcodec
