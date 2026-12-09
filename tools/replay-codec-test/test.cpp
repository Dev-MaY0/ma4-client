// Offline test of rcodec over real recordings: every packet the codec claims to understand must parse to its last byte,
// survive a shift round trip, and the rewriter must be idempotent.
#include "client/misc/ReplayCodec.h"
#include <windows.h>
#include <compressapi.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <algorithm>
#include <map>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace rcodec;
namespace fs = std::filesystem;

struct Pkt { uint32_t t; uint16_t id; std::string b; };

static bool loadFile(fs::path const& p, std::vector<Pkt>& out) {
    std::ifstream f(p, std::ios::binary);
    char head[36];
    if (!f.read(head, 36)) return false;
    uint32_t magic, ver; uint64_t raw, comp;
    memcpy(&magic, head, 4); memcpy(&ver, head + 4, 4); memcpy(&raw, head + 20, 8); memcpy(&comp, head + 28, 8);
    if (magic != 0x4B50344Du) return false;
    if (ver >= 2) { char extra[8]; f.read(extra, 8); }
    std::string c(comp, '\0');
    f.read(c.data(), comp);
    DECOMPRESSOR_HANDLE h; CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &h);
    std::string r(raw, '\0'); SIZE_T used = 0;
    bool ok = Decompress(h, c.data(), c.size(), r.data(), r.size(), &used) && used == raw;
    CloseDecompressor(h);
    if (!ok) return false;
    size_t q = 0;
    while (q + 10 <= r.size()) {
        Pkt k; uint32_t len;
        memcpy(&k.t, r.data() + q, 4); memcpy(&k.id, r.data() + q + 4, 2); memcpy(&len, r.data() + q + 6, 4); q += 10;
        if (q + len > r.size()) break;
        k.b.assign(r.data() + q, len); q += len; out.push_back(std::move(k));
    }
    return true;
}

static int g_fail = 0;
#define CHECK(c, ...) do { if (!(c)) { ++g_fail; if (g_fail < 40) { printf("FAIL %s:%d ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } } while (0)

static const uint8_t* U(std::string const& s) { return reinterpret_cast<const uint8_t*>(s.data()); }

// a made-up item registry packet: header A2 01, count, entries (name, id li16, component_based, version zz, empty compound)
static std::string makeRegistry(std::vector<std::pair<std::string, int16_t>> const& items) {
    std::string o; wrVar(o, 0xA2); wrVar(o, items.size());
    for (auto& [n, id] : items) {
        wrVar(o, n.size()); o += n; o.append(reinterpret_cast<const char*>(&id), 2); o.push_back(0); wrVar(o, zz(1));
        o.push_back(0x0a); o.push_back(0); o.push_back(0);
    }
    return o;
}

int main(int argc, char** argv) {
    fs::path dir = argc > 1 ? fs::path(argv[1]) : fs::path(getenv("LOCALAPPDATA")) / "ma4" / "Replays";
    // argv[2]: a pack set's blocks.txt (the names its behaviour pack defines): those blocks are kept instead of stood in
    std::unordered_set<std::string> packBlocks;
    if (argc > 2) {
        std::ifstream bf(argv[2]);
        for (std::string line; std::getline(bf, line);) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) packBlocks.insert(line);
        }
        printf("pack set blocks: %zu\n", packBlocks.size());
    }
    std::map<int, int> seen;
    int plPackets = 0, plRecs = 0, apPackets = 0, eqPackets = 0, eqChanged = 0, chunkChanged = 0, subChanged = 0, chunkPackets = 0, subPackets = 0;
    uint64_t blocks = 0;
    for (auto& e : fs::directory_iterator(dir)) {
        if (e.path().extension() != ".ma4pkt") continue;
        std::vector<Pkt> pk;
        if (!loadFile(e.path(), pk)) { printf("cannot load %s\n", e.path().string().c_str()); ++g_fail; continue; }
        printf("%s: %zu packets\n", e.path().filename().string().c_str(), pk.size());
        // fake registries: the recording uses ids 10100..10300 for "hive:item_N" and vanilla ids below; the local one lacks hive items
        std::vector<std::pair<std::string, int16_t>> rec, loc;
        for (int i = 1; i < 600; ++i) { rec.push_back({ "minecraft:v" + std::to_string(i), (int16_t)i }); loc.push_back({ "minecraft:v" + std::to_string(i), (int16_t)(i + 3) }); }
        for (int i = 10000; i < 10400; ++i) rec.push_back({ "hive:item_" + std::to_string(i), (int16_t)i });
        loc.push_back({ "minecraft:paper", 900 }); loc.push_back({ "minecraft:leather_helmet", 901 });
        Rewriter rw;
        rw.setItems(makeRegistry(rec), makeRegistry(loc));
        rw.setBlocks(true);
        rw.setCustomBlocks(packBlocks);
        std::unordered_map<std::string, uint64_t> standIns;
        rw.setStandInLog(&standIns);
        CHECK(rw.itemsActive(), "item registry parse");
        for (auto& p : pk) {
            ++seen[p.id];
            std::string out;
            if (p.id == 0x3F) {
                ++plPackets;
                std::vector<PlayerRecord> recs;
                CHECK(parsePlayerList(U(p.b), p.b.size(), recs), "playerlist parse");
                plRecs += (int)recs.size();
                CHECK(buildPlayerList(recs) == p.b, "playerlist rebuild differs");
                auto s = shiftPlayerList(U(p.b), p.b.size(), 0x10000000);
                CHECK(!s.empty(), "shift");
                auto back = shiftPlayerList(U(s), s.size(), -0x10000000);
                CHECK(back == p.b, "playerlist shift roundtrip");
                {
                    std::vector<PlayerRecord> sr;
                    CHECK(parsePlayerList(U(s), s.size(), sr) && sr.size() == recs.size(), "shifted playerlist parse");
                    for (size_t i = 0; i < sr.size() && i < recs.size(); ++i) CHECK(sr[i].uuid != recs[i].uuid && sr[i].add == recs[i].add, "playerlist uuid is salted");
                }
                for (auto& r : recs) if (r.add) { auto q = shiftPlayerRecord(r, 5); CHECK(q.uid == r.uid + 5, "uid"); }
            } else if (p.id == 0x0C) {
                ++apPackets;
                AddPlayerInfo a;
                CHECK(parseAddPlayer(U(p.b), p.b.size(), a), "addplayer parse");
                auto s = shiftAddPlayer(U(p.b), p.b.size(), 0x10000000);
                AddPlayerInfo b;
                CHECK(!s.empty() && parseAddPlayer(U(s), s.size(), b) && b.rid == a.rid + 0x10000000 && b.uid == a.uid + 0x10000000 && b.name == a.name, "addplayer shift");
                auto back = shiftAddPlayer(U(s), s.size(), -0x10000000);
                CHECK(back == p.b, "addplayer roundtrip");
                CHECK(b.uuid != a.uuid && b.uuid.size() == 16, "addplayer uuid is salted");
                std::string o2;
                if (rw.rewrite(0x0C, U(p.b), p.b.size(), o2)) { ++eqChanged; AddPlayerInfo c; CHECK(parseAddPlayer(U(o2), o2.size(), c), "addplayer after rewrite"); }
                auto built = buildAddPlayer(a.uuid, a.name, a.rid, a.uid, 1, 2, 3, 4, 5, 6);
                AddPlayerInfo d;
                CHECK(parseAddPlayer(U(built), built.size(), d) && d.rid == a.rid && d.uid == a.uid, "built addplayer parse");
            } else if (p.id == 0x1F || p.id == 0x20 || p.id == 0x0F) {
                ++eqPackets;
                if (rw.rewrite(p.id, U(p.b), p.b.size(), out)) {
                    ++eqChanged;
                    std::string again;
                    CHECK(!rw.rewrite(p.id, U(out), out.size(), again) || again != out, "item rewrite not idempotent");
                }
            } else if (p.id == 0x3A) {
                ++chunkPackets;
                if (rw.rewrite(0x3A, U(p.b), p.b.size(), out)) {
                    ++chunkChanged;
                    std::string again;
                    CHECK(!rw.rewrite(0x3A, U(out), out.size(), again), "chunk rewrite not idempotent");
                }
            } else if (p.id == 0xAE) {
                ++subPackets;
                if (rw.rewrite(0xAE, U(p.b), p.b.size(), out)) { ++subChanged; }
            } else if (p.id == 0x15 || p.id == 0x6E || p.id == 0xAC) {
                rw.rewrite(p.id, U(p.b), p.b.size(), out);
            }
        }
        auto st = rw.stats();
        blocks += st.blocks;
        printf("  rewriter: items %llu (stand-in %llu) blocks %llu (hashed ids %llu) packets %llu\n", (unsigned long long)st.items,
               (unsigned long long)st.itemsStandIn, (unsigned long long)st.blocks, (unsigned long long)st.blocksHashed,
               (unsigned long long)st.packets);
        // a palette name without a namespace is a vanilla block ("air", "dark_oak_stairs" in the Hive hub): never a stand-in
        for (auto& [n, c] : standIns) CHECK(n.find(':') != std::string::npos && n.rfind("minecraft:", 0) != 0, "vanilla block '%s' replaced by a stand-in", n.c_str());
        if (!standIns.empty()) {
            std::vector<std::pair<uint64_t, std::string>> top;
            for (auto& [n, c] : standIns) top.push_back({ c, n });
            std::sort(top.rbegin(), top.rend());
            printf("  stand-in block names (%zu distinct):", top.size());
            for (size_t i = 0; i < top.size() && i < 40; ++i) printf(" %s=%llu", top[i].second.c_str(), (unsigned long long)top[i].first);
            printf("\n");
        }
    }
    printf("playerlist packets %d records %d | addplayer %d | equipment %d changed %d | levelchunk %d changed %d | subchunk %d changed %d | blocks replaced %llu\n",
           plPackets, plRecs, apPackets, eqPackets, eqChanged, chunkPackets, chunkChanged, subPackets, subChanged, (unsigned long long)blocks);

    // the probe capture: StartGame + ItemRegistry of the local game
    fs::path cap = fs::path(getenv("LOCALAPPDATA")) / "ma4" / "probe.cap";
    std::ifstream f(cap, std::ios::binary);
    int sg = 0;
    while (f) {
        uint64_t t; uint16_t id; uint32_t n;
        if (!f.read((char*)&t, 8) || !f.read((char*)&id, 2) || !f.read((char*)&n, 4)) break;
        std::string b(n, '\0'); if (n) f.read(b.data(), n);
        if (id == 0x0B) {
            int64_t uid; uint64_t rid; bool hashes = false;
            bool a = parseStartGameIds(U(b), b.size(), uid, rid);
            bool h = parseStartGameHashes(U(b), b.size(), hashes);
            printf("StartGame: ids %d (%lld, %llu) hashes parse %d value %d\n", a, (long long)uid, (unsigned long long)rid, h, hashes);
            CHECK(a && h, "startgame");
            ++sg;
        } else if (id == 0xA2) {
            ItemRegistry r;
            bool ok = parseItemRegistry(U(b), b.size(), r);
            printf("ItemRegistry: parse %d, %zu items, paper=%d, stick=%d\n", ok, r.byName.size(), r.byName.count("minecraft:paper") ? r.byName["minecraft:paper"] : -1, r.byName.count("minecraft:stick") ? r.byName["minecraft:stick"] : -1);
            CHECK(ok, "item registry");
        }
    }
    printf("ids seen:"); for (auto& [k, v] : seen) printf(" %02X:%d", k, v); printf("\n");
    printf(g_fail ? "FAILED (%d)\n" : "OK\n", g_fail);
    return g_fail ? 1 : 0;
}
