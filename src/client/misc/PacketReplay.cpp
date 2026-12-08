#include "pch.h"
#include "PacketReplay.h"
#include "PacketProbe.h"
#include "client/Ma4.h"
#include "client/misc/Notifications.h"
#include "client/event/Eventing.h"
#include "client/event/events/KeyUpdateEvent.h"
#include "util/logger.h"
#include "util/Util.h"
#include "mc/common/world/level/Level.h"
#include "mc/common/world/actor/Actor.h"
#include "mc/common/world/actor/player/Player.h"
#include "mc/common/entity/component/RuntimeIDComponent.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <compressapi.h>
#include <deque>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>

#pragma comment(lib, "Cabinet.lib")

namespace PacketReplay {
    namespace {
        constexpr uint16_t kSelfPose = 0xF001; // pseudo packet: float x, y, z (feet), yaw, pitch, headYaw
        constexpr uint32_t kMagic = 0x4B50344Du; // "M4PK"
        constexpr uint32_t kVersion = 1;
        constexpr size_t kChunkMirrorCap = 160u * 1024u * 1024u;
        constexpr size_t kStreamCap = 600u * 1024u * 1024u;
        constexpr uint32_t kMaxPacket = 32u * 1024u * 1024u;

        struct Pkt {
            uint32_t t = 0; // ms
            uint16_t id = 0;
            std::string b;
        };

        // ------------------------------------------------------------------------------ varint helpers
        bool rdVar(const uint8_t* d, size_t n, size_t& p, uint64_t& v) {
            v = 0;
            for (int s = 0; s < 70 && p < n; s += 7) {
                uint8_t b = d[p++];
                v |= static_cast<uint64_t>(b & 0x7F) << s;
                if (!(b & 0x80)) return true;
            }
            return false;
        }
        void wrVar(std::string& out, uint64_t v) {
            while (v >= 0x80) {
                out.push_back(static_cast<char>((v & 0x7F) | 0x80));
                v >>= 7;
            }
            out.push_back(static_cast<char>(v));
        }
        int64_t unzz(uint64_t v) { return static_cast<int64_t>(v >> 1) ^ -static_cast<int64_t>(v & 1); }
        uint64_t zz(int64_t v) { return (static_cast<uint64_t>(v) << 1) ^ static_cast<uint64_t>(v >> 63); }

        bool isChunkId(int id) { return id == 0x3A || id == 0xAE || id == 0x15 || id == 0x38 || id == 0x6E || id == 0xAB; }

        bool isStreamId(int id) {
            switch (id) {
            case 0x0A: case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x11: case 0x12: case 0x13: case 0x15:
            case 0x19: case 0x1B: case 0x1C: case 0x1F: case 0x20: case 0x27: case 0x28: case 0x29: case 0x2C:
            case 0x38: case 0x3A: case 0x3F: case 0x6E: case 0x6F: case 0x76: case 0x7B: case 0xAB: case 0xAE:
                return true;
            default:
                return false;
            }
        }

        // What the entity packets of this type start with (same table as PacketProbe's remapper).
        // Returns the unique id (AddActor / AddItemActor / RemoveActor) or -1.
        bool parseAddUid(int id, const uint8_t* d, size_t n, int64_t& uid, uint64_t& rid, size_t& posOff) {
            size_t p = 0;
            uint64_t v;
            if (!rdVar(d, n, p, v)) return false;
            if (!rdVar(d, n, p, v)) return false;
            uid = unzz(v);
            if (!rdVar(d, n, p, rid)) return false;
            posOff = 0;
            if (id == 0x0D) {
                uint64_t len;
                if (!rdVar(d, n, p, len) || p + len + 12 > n) return false;
                posOff = p + static_cast<size_t>(len);
            }
            return true;
        }

        // ------------------------------------------------------------------------------ mirror
        struct Ent {
            uint16_t addId = 0;
            std::string add;
            uint64_t rid = 0;
            size_t posOff = 0;
            std::map<uint16_t, std::string> extras; // latest SetActorData / MobEquipment / MobArmorEquipment
        };

        struct Mirror {
            std::deque<Pkt> chunks;
            size_t chunkBytes = 0;
            std::vector<Pkt> playerList;
            size_t playerListBytes = 0;
            std::string setTime;
            std::map<int64_t, Ent> byUid;
            std::unordered_map<uint64_t, int64_t> ridToUid;
            void clear() {
                chunks.clear();
                chunkBytes = 0;
                playerList.clear();
                playerListBytes = 0;
                setTime.clear();
                byUid.clear();
                ridToUid.clear();
            }
        } g_mirror;

        // ------------------------------------------------------------------------------ recorder
        struct Recorder {
            bool on = false;
            bool wantSnapshot = false;
            ULONGLONG t0 = 0;
            ULONGLONG lastSelf = 0;
            std::vector<Pkt> snapshot;
            std::vector<Pkt> stream;
            size_t bytes = 0;
        } g_rec;

        std::atomic<bool> g_recording { false };

        // ------------------------------------------------------------------------------ playback
        struct SelfPose {
            uint32_t t;
            float x, y, z, yaw, pitch;
        };

        struct Loaded {
            std::vector<Pkt> pkts;
            std::vector<SelfPose> self;
            uint32_t duration = 0;
            size_t snapCount = 0;
            std::wstring name;
        };

        struct Play {
            bool active = false;
            std::vector<Pkt> pkts;
            std::vector<SelfPose> self;
            uint32_t duration = 0;
            size_t cursor = 0;
            double curT = 0;
            bool playing = true;
            float speed = 1.f;
            double seekTarget = -1;
            bool follow = false;
            std::set<int64_t> live;
            ULONGLONG last = 0;
            std::wstring name;
            size_t snapCount = 0;
            size_t injected = 0;
            size_t failed = 0;
            bool snapLogged = false;
            // true once the world already holds the recorded chunks: re-injecting LevelChunk / SubChunk into chunks the
            // client already has leaves holes (verified in game), so a restart / back seek only re-adds the entities
            bool skipChunks = false;
        } g_play;
        bool g_chunksInjected = false; // reset by StartGame / ChangeDimension
        std::wstring g_chunksFor;      // the recording whose chunks the world holds

        std::mutex g_loadMutex;
        std::shared_ptr<Loaded> g_loaded; // result of the worker thread
        std::atomic<bool> g_loading { false };
        std::mutex g_stMutex;
        Status g_status;

        SDK::Level* g_level = nullptr;
        bool g_inited = false;

        // ------------------------------------------------------------------------------ files
        bool compressBuf(std::string const& raw, std::string& out) {
            COMPRESSOR_HANDLE h = nullptr;
            if (!CreateCompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &h)) return false;
            SIZE_T need = 0;
            Compress(h, raw.data(), raw.size(), nullptr, 0, &need);
            out.resize(need ? need : 16);
            SIZE_T used = 0;
            bool ok = Compress(h, raw.data(), raw.size(), out.data(), out.size(), &used) != FALSE;
            CloseCompressor(h);
            if (!ok) return false;
            out.resize(used);
            return true;
        }

        bool decompressBuf(const char* src, size_t n, size_t rawSize, std::string& out) {
            DECOMPRESSOR_HANDLE h = nullptr;
            if (!CreateDecompressor(COMPRESS_ALGORITHM_XPRESS_HUFF, nullptr, &h)) return false;
            out.resize(rawSize);
            SIZE_T used = 0;
            bool ok = Decompress(h, src, n, out.data(), out.size(), &used) != FALSE && used == rawSize;
            CloseDecompressor(h);
            return ok;
        }

        void putU32(std::string& s, uint32_t v) { s.append(reinterpret_cast<const char*>(&v), 4); }
        void putU64(std::string& s, uint64_t v) { s.append(reinterpret_cast<const char*>(&v), 8); }

        bool writeFile(std::filesystem::path const& path, std::vector<Pkt> const& all, size_t snapCount, uint32_t duration) {
            std::string raw;
            size_t total = 0;
            for (auto& p : all) total += p.b.size() + 10;
            raw.reserve(total);
            for (auto& p : all) {
                putU32(raw, p.t);
                raw.append(reinterpret_cast<const char*>(&p.id), 2);
                putU32(raw, static_cast<uint32_t>(p.b.size()));
                raw += p.b;
            }
            std::string comp;
            if (!compressBuf(raw, comp)) return false;
            std::error_code ec;
            std::filesystem::create_directories(path.parent_path(), ec);
            auto tmp = path;
            tmp += L".tmp";
            {
                std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
                if (!f) return false;
                std::string head;
                putU32(head, kMagic);
                putU32(head, kVersion);
                putU32(head, static_cast<uint32_t>(snapCount));
                putU32(head, static_cast<uint32_t>(all.size()));
                putU32(head, duration);
                putU64(head, raw.size());
                putU64(head, comp.size());
                f.write(head.data(), static_cast<std::streamsize>(head.size()));
                f.write(comp.data(), static_cast<std::streamsize>(comp.size()));
                if (!f) return false;
            }
            std::filesystem::rename(tmp, path, ec);
            return !ec;
        }

        std::shared_ptr<Loaded> readFile(std::filesystem::path const& path, size_t* snapCount) {
            std::ifstream f(path, std::ios::binary);
            if (!f) return nullptr;
            char head[36];
            if (!f.read(head, sizeof(head))) return nullptr;
            uint32_t magic, ver, snap, count, dur;
            uint64_t rawSize, compSize;
            memcpy(&magic, head, 4);
            memcpy(&ver, head + 4, 4);
            memcpy(&snap, head + 8, 4);
            memcpy(&count, head + 12, 4);
            memcpy(&dur, head + 16, 4);
            memcpy(&rawSize, head + 20, 8);
            memcpy(&compSize, head + 28, 8);
            if (magic != kMagic || ver != kVersion || rawSize > (2048ull << 20) || compSize > (2048ull << 20)) return nullptr;
            std::string comp(static_cast<size_t>(compSize), '\0');
            if (!f.read(comp.data(), static_cast<std::streamsize>(compSize))) return nullptr;
            std::string raw;
            if (!decompressBuf(comp.data(), comp.size(), static_cast<size_t>(rawSize), raw)) return nullptr;
            auto out = std::make_shared<Loaded>();
            out->duration = dur;
            out->pkts.reserve(count);
            size_t p = 0;
            while (p + 10 <= raw.size()) {
                Pkt pk;
                uint32_t len;
                memcpy(&pk.t, raw.data() + p, 4);
                memcpy(&pk.id, raw.data() + p + 4, 2);
                memcpy(&len, raw.data() + p + 6, 4);
                p += 10;
                if (len > kMaxPacket || p + len > raw.size()) break;
                pk.b.assign(raw.data() + p, len);
                p += len;
                if (pk.id == kSelfPose && pk.b.size() >= 20) {
                    SelfPose sp {};
                    sp.t = pk.t;
                    memcpy(&sp.x, pk.b.data(), 20);
                    out->self.push_back(sp);
                    pk.b.clear();
                    pk.b.shrink_to_fit();
                    continue; // never injected
                }
                out->pkts.push_back(std::move(pk));
            }
            out->name = path.stem().wstring();
            out->snapCount = std::min<size_t>(snap, out->pkts.size());
            if (snapCount) *snapCount = out->snapCount;
            return out;
        }

        // ------------------------------------------------------------------------------ guarded game reads
        struct ActorPos {
            uint64_t rid;
            float x, y, z;
        };

        void collectActorsImpl(void* ctx) {
            auto* out = static_cast<std::vector<ActorPos>*>(ctx);
            SDK::Level* level = g_level;
            if (!level) return;
            for (auto* actor : level->getRuntimeActorList()) {
                if (!actor || !actor->stateVector) continue;
                auto* rid = actor->tryGetComponent<SDK::RuntimeIDComponent>();
                if (!rid) continue;
                auto p = actor->stateVector->pos;
                out->push_back({ rid->runtimeID, p.x, p.y - (actor->isPlayer() ? 1.62f : 0.f), p.z });
            }
        }

        bool runGuarded(void (*fn)(void*), void* ctx) {
            __try {
                fn(ctx);
                return true;
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return false;
            }
        }

        bool readSelf(SelfPose& sp) {
            auto* ci = SDK::ClientInstance::get();
            auto* plr = ci ? ci->getLocalPlayer() : nullptr;
            if (!plr || !plr->stateVector) return false;
            auto p = plr->stateVector->pos;
            sp.x = p.x;
            sp.y = p.y - 1.62f;
            sp.z = p.z;
            sp.yaw = plr->actorRotation ? plr->actorRotation->rotation.y : 0.f;
            sp.pitch = plr->actorRotation ? plr->actorRotation->rotation.x : 0.f;
            return true;
        }

        // ------------------------------------------------------------------------------ recorder logic
        void buildSnapshot() {
            g_rec.snapshot.clear();
            g_rec.stream.clear();
            g_rec.bytes = 0;
            g_rec.snapshot.reserve(g_mirror.chunks.size() + 64);
            if (!g_mirror.setTime.empty()) g_rec.snapshot.push_back({ 0, 0x0A, g_mirror.setTime });
            for (auto& p : g_mirror.chunks) g_rec.snapshot.push_back(p);
            for (auto& p : g_mirror.playerList) g_rec.snapshot.push_back(p);

            std::vector<ActorPos> actors;
            runGuarded(&collectActorsImpl, &actors);
            std::unordered_map<uint64_t, ActorPos> byRid;
            for (auto& a : actors) byRid[a.rid] = a;

            for (auto& [uid, e] : g_mirror.byUid) {
                Pkt add { 0, e.addId, e.add };
                auto it = byRid.find(e.rid);
                if (it != byRid.end() && e.posOff && e.posOff + 12 <= add.b.size()) {
                    float xyz[3] = { it->second.x, it->second.y, it->second.z };
                    memcpy(add.b.data() + e.posOff, xyz, 12);
                }
                g_rec.snapshot.push_back(std::move(add));
                for (auto& [xid, bytes] : e.extras) g_rec.snapshot.push_back({ 0, xid, bytes });
            }
            Logger::Info("PacketReplay: snapshot {} packets", g_rec.snapshot.size());
        }

        void streamAdd(int id, const uint8_t* d, size_t n) {
            if (g_rec.bytes + n > kStreamCap) return;
            Pkt p;
            p.t = static_cast<uint32_t>(GetTickCount64() - g_rec.t0);
            p.id = static_cast<uint16_t>(id);
            p.b.assign(reinterpret_cast<const char*>(d), n);
            g_rec.bytes += n + 10;
            g_rec.stream.push_back(std::move(p));
        }

        // ------------------------------------------------------------------------------ playback logic
        void clearDropsAndLive() {
            for (int id : { 0x3A, 0xAE, 0xA1 }) PacketProbe::setDrop(id, false);
        }

        void removeLive() {
            for (int64_t uid : g_play.live) {
                std::string raw;
                wrVar(raw, 0x0E);
                wrVar(raw, zz(uid));
                PacketProbe::injectRaw(0x0E, reinterpret_cast<const uint8_t*>(raw.data()), raw.size());
            }
            g_play.live.clear();
        }

        void injectOne(Pkt const& p) {
            const auto* d = reinterpret_cast<const uint8_t*>(p.b.data());
            if (p.id == 0x0D || p.id == 0x0F || p.id == 0x0C) {
                if (p.id != 0x0C) {
                    int64_t uid;
                    uint64_t rid;
                    size_t off;
                    if (parseAddUid(p.id, d, p.b.size(), uid, rid, off)) g_play.live.insert(uid);
                }
            } else if (p.id == 0x0E) {
                size_t pos = 0;
                uint64_t v;
                if (rdVar(d, p.b.size(), pos, v) && rdVar(d, p.b.size(), pos, v)) g_play.live.erase(unzz(v));
            }
            if (PacketProbe::injectRaw(p.id, d, p.b.size())) ++g_play.injected;
            else ++g_play.failed;
        }

        void startPlayback(std::shared_ptr<Loaded> ld) {
            if (g_play.active) {
                removeLive();
            }
            g_play = Play {};
            g_play.active = true;
            g_play.pkts = std::move(ld->pkts);
            g_play.self = std::move(ld->self);
            g_play.duration = ld->duration;
            g_play.snapCount = ld->snapCount;
            g_play.name = ld->name;
            g_play.last = GetTickCount64();
            g_play.skipChunks = g_chunksInjected && g_chunksFor == g_play.name;
            // Level chunks first, their sub chunks a few ticks later: the client needs time between the two (a burst of
            // both in one go leaves the sub chunks without a chunk to land in).
            std::stable_partition(g_play.pkts.begin(), g_play.pkts.begin() + static_cast<std::ptrdiff_t>(g_play.snapCount),
                                  [](Pkt const& p) { return p.id != 0xAE; });
            for (int id : { 0x3A, 0xAE, 0xA1 }) PacketProbe::setDrop(id, true);
            // the camera starts where the recorder was
            if (!g_play.self.empty()) {
                auto& s = g_play.self.front();
                PacketProbe::teleport(s.x, s.y, s.z, s.yaw, s.pitch, false);
            }
            Ma4::getNotifications().push(std::wstring(L"\u30EA\u30D7\u30EC\u30A4\u518D\u751F\u4E2D  P:\u4E00\u6642\u505C\u6B62  \u2190\u2192:\u00B110\u79D2  \u2191\u2193:\u901F\u5EA6  F:\u8FFD\u5F93"));
            Logger::Info("PacketReplay: playing '{}' ({} packets, {} s)", util::WStrToStr(g_play.name), g_play.pkts.size(),
                         g_play.duration / 1000);
        }

        void endPlayback() {
            if (!g_play.active) return;
            removeLive();
            clearDropsAndLive();
            g_play = Play {};
            Logger::Info("PacketReplay: stopped");
        }

        const SelfPose* poseAt(double tMs) {
            if (g_play.self.empty()) return nullptr;
            auto it = std::upper_bound(g_play.self.begin(), g_play.self.end(), tMs,
                                       [](double t, SelfPose const& s) { return t < s.t; });
            if (it == g_play.self.begin()) return &g_play.self.front();
            return &*(it - 1);
        }

        void tickPlayback() {
            ULONGLONG now = GetTickCount64();
            double dt = static_cast<double>(std::min<ULONGLONG>(now - g_play.last, 250));
            g_play.last = now;

            bool seeking = g_play.seekTarget >= 0;
            double desired = g_play.curT;
            if (seeking) {
                if (g_play.seekTarget < g_play.curT) {
                    // back in time: take the replayed entities away and start from the snapshot again
                    removeLive();
                    g_play.cursor = 0;
                    g_play.curT = 0;
                    g_play.skipChunks = true; // curT > 0 means the snapshot is already through
                }
                desired = g_play.seekTarget;
            } else if (g_play.playing) {
                desired = g_play.curT + dt * g_play.speed;
            }
            desired = std::min<double>(desired, g_play.duration);

            const ULONGLONG budgetEnd = now + (seeking || g_play.cursor < g_play.snapCount ? 14 : 8);
            bool budgetHit = false;
            size_t snapThisTick = 0;
            while (g_play.cursor < g_play.pkts.size() && g_play.pkts[g_play.cursor].t <= desired) {
                const bool inSnapshot = g_play.cursor < g_play.snapCount;
                if (inSnapshot && g_play.skipChunks && (g_play.pkts[g_play.cursor].id == 0x3A || g_play.pkts[g_play.cursor].id == 0xAE)) {
                    ++g_play.cursor; // the chunks are still in the world
                    continue;
                }
                injectOne(g_play.pkts[g_play.cursor]);
                ++g_play.cursor;
                if (inSnapshot && ++snapThisTick >= 96) { // spread the snapshot over a few ticks
                    budgetHit = true;
                    break;
                }
                if ((g_play.cursor & 7) == 0 && GetTickCount64() > budgetEnd) {
                    budgetHit = true;
                    break;
                }
            }
            if (!g_play.snapLogged && g_play.cursor >= g_play.snapCount) {
                g_play.snapLogged = true;
                g_chunksInjected = true;
                g_chunksFor = g_play.name;
                Logger::Info("PacketReplay: snapshot injected ({} ok, {} failed so far)", g_play.injected, g_play.failed);
            }
            if (budgetHit && g_play.cursor < g_play.pkts.size()) {
                // injected up to the last packet we got to; the rest follows next tick
                g_play.curT = std::max<double>(g_play.curT, g_play.pkts[g_play.cursor - 1].t);
            } else {
                g_play.curT = desired;
                if (seeking) g_play.seekTarget = -1;
            }
            if (g_play.curT >= g_play.duration && !seeking) g_play.playing = false;

            if (g_play.follow) {
                if (auto* s = poseAt(g_play.curT)) PacketProbe::teleport(s->x, s->y, s->z, s->yaw, s->pitch, true);
            }
        }

        void refreshStatus() {
            std::lock_guard lk(g_stMutex);
            Status s;
            s.loading = g_loading.load();
            s.active = g_play.active;
            if (g_play.active) {
                s.playing = g_play.playing && g_play.curT < g_play.duration;
                s.followSelf = g_play.follow;
                s.hasSelf = !g_play.self.empty();
                s.time = static_cast<float>(g_play.curT / 1000.0);
                s.duration = static_cast<float>(g_play.duration / 1000.0);
                s.speed = g_play.speed;
                s.name = g_play.name;
                s.progress = g_play.seekTarget >= 0 ? 0.f : 1.f;
            }
            g_status = std::move(s);
        }

        class KeyListener : public Listener {
        public:
            void onKey(Event& evG) {
                auto& ev = reinterpret_cast<KeyUpdateEvent&>(evG);
                if (!ev.isDown() || ev.inUI()) return;
                PacketReplay::onKey(ev.getKey(), true);
            }
            bool shouldListen() override { return !Ma4::get().isEjectQueued(); }
        };

        void init() {
            if (g_inited) return;
            g_inited = true;
            static KeyListener* kl = new KeyListener();
            Eventing::get().listen<KeyUpdateEvent>(kl, (EventListenerFunc)&KeyListener::onKey, 0, true);
        }

        std::filesystem::path pendingPath() { return util::GetMa4Path() / "pending-replay.txt"; }

        // The menu / key handlers run on other threads: they queue, the level tick executes.
        std::mutex g_cmdMutex;
        std::vector<std::function<void()>> g_cmds;
        void post(std::function<void()> fn) {
            std::lock_guard lk(g_cmdMutex);
            g_cmds.push_back(std::move(fn));
        }
        void runCmds() {
            std::vector<std::function<void()>> v;
            {
                std::lock_guard lk(g_cmdMutex);
                v.swap(g_cmds);
            }
            for (auto& fn : v) fn();
        }

        void seekImpl(double seconds) {
            if (!g_play.active) return;
            g_play.seekTarget = std::clamp(seconds * 1000.0, 0.0, static_cast<double>(g_play.duration));
        }
        void skipImpl(double seconds) {
            if (!g_play.active) return;
            seekImpl((g_play.seekTarget >= 0 ? g_play.seekTarget : g_play.curT) / 1000.0 + seconds);
        }
        void setPlayingImpl(bool playing) {
            if (!g_play.active) return;
            if (playing && g_play.curT >= g_play.duration) g_play.seekTarget = 0;
            g_play.playing = playing;
        }
        void setSpeedImpl(float speed) {
            if (g_play.active) g_play.speed = std::clamp(speed, 0.125f, 32.f);
        }
        void setFollowImpl(bool follow) {
            if (g_play.active) g_play.follow = follow && !g_play.self.empty();
        }
    } // namespace

    // ====================================================================================== public API

    void onPacket(int id, const uint8_t* d, size_t n) {
        if (!d || n == 0 || id <= 0) return;
        if (id == 0x0B || id == 0x3D) { // StartGame / ChangeDimension: a different world, the mirror is stale
            g_mirror.clear();
            g_chunksInjected = false;
            if (id == 0x0B && g_play.active) endPlayback();
            return;
        }
        if (g_play.active) return; // never record while replaying

        if (id == 0x0A) {
            g_mirror.setTime.assign(reinterpret_cast<const char*>(d), n);
        } else if (isChunkId(id)) {
            g_mirror.chunks.push_back({ 0, static_cast<uint16_t>(id), std::string(reinterpret_cast<const char*>(d), n) });
            g_mirror.chunkBytes += n;
            while (g_mirror.chunkBytes > kChunkMirrorCap && !g_mirror.chunks.empty()) {
                g_mirror.chunkBytes -= g_mirror.chunks.front().b.size();
                g_mirror.chunks.pop_front();
            }
        } else if (id == 0x3F) {
            if (g_mirror.playerListBytes + n < 8u * 1024u * 1024u) {
                g_mirror.playerList.push_back({ 0, 0x3F, std::string(reinterpret_cast<const char*>(d), n) });
                g_mirror.playerListBytes += n;
            }
        } else if (id == 0x0D || id == 0x0C || id == 0x0F) {
            int64_t uid = 0;
            uint64_t rid = 0;
            size_t posOff = 0;
            bool ok = false;
            if (id == 0x0C) {
                // AddPlayer: uuid(16) + name, then the runtime id; tracked by runtime id only (unique id unknown here)
                size_t p = 0;
                uint64_t v;
                if (rdVar(d, n, p, v) && p + 16 <= n) {
                    p += 16;
                    uint64_t len;
                    if (rdVar(d, n, p, len) && p + len < n) {
                        p += static_cast<size_t>(len);
                        if (rdVar(d, n, p, rid)) {
                            uid = static_cast<int64_t>(rid) | (1ll << 62); // synthetic key, never injected as a uid
                            ok = true;
                        }
                    }
                }
            } else {
                ok = parseAddUid(id, d, n, uid, rid, posOff);
            }
            if (ok) {
                Ent e;
                e.addId = static_cast<uint16_t>(id);
                e.add.assign(reinterpret_cast<const char*>(d), n);
                e.rid = rid;
                e.posOff = posOff;
                g_mirror.byUid[uid] = std::move(e);
                g_mirror.ridToUid[rid] = uid;
            }
        } else if (id == 0x0E) {
            size_t p = 0;
            uint64_t v;
            if (rdVar(d, n, p, v) && rdVar(d, n, p, v)) {
                int64_t uid = unzz(v);
                auto it = g_mirror.byUid.find(uid);
                if (it != g_mirror.byUid.end()) {
                    g_mirror.ridToUid.erase(it->second.rid);
                    g_mirror.byUid.erase(it);
                }
            }
        } else if (id == 0x27 || id == 0x1F || id == 0x20) {
            size_t p = 0;
            uint64_t v, rid;
            if (rdVar(d, n, p, v) && rdVar(d, n, p, rid)) {
                auto it = g_mirror.ridToUid.find(rid);
                if (it != g_mirror.ridToUid.end() && n < 4096) {
                    auto& e = g_mirror.byUid[it->second];
                    // SetActorData is a partial update: keep it under a key per distinct id, last one wins
                    e.extras[static_cast<uint16_t>(id)].assign(reinterpret_cast<const char*>(d), n);
                }
            }
        }

        if (g_rec.on && isStreamId(id)) streamAdd(id, d, n);
    }

    void onTick(SDK::Level* level) {
        init();
        g_level = level;
        consumePending();
        runCmds();

        // finished loading in the background? start once a world is joined (we are ticking, so one is)
        {
            std::shared_ptr<Loaded> ld;
            {
                std::lock_guard lk(g_loadMutex);
                ld = std::move(g_loaded);
            }
            if (ld) startPlayback(ld);
        }

        if (g_rec.wantSnapshot && !g_play.active) {
            g_rec.wantSnapshot = false;
            buildSnapshot();
            g_rec.t0 = GetTickCount64();
            g_rec.lastSelf = 0;
            g_rec.on = true;
            g_recording = true;
        }
        if (g_rec.on) {
            ULONGLONG el = GetTickCount64() - g_rec.t0;
            if (el - g_rec.lastSelf >= 50) {
                g_rec.lastSelf = el;
                SelfPose sp {};
                if (readSelf(sp) && g_rec.bytes + 64 < kStreamCap) {
                    Pkt p;
                    p.t = static_cast<uint32_t>(el);
                    p.id = kSelfPose;
                    float v[6] = { sp.x, sp.y, sp.z, sp.yaw, sp.pitch, sp.yaw };
                    p.b.assign(reinterpret_cast<const char*>(v), sizeof(v));
                    g_rec.bytes += 34;
                    g_rec.stream.push_back(std::move(p));
                }
            }
        }

        if (g_play.active) tickPlayback();
        refreshStatus();
    }

    void beginRecording() {
        if (g_rec.on || g_rec.wantSnapshot) return;
        g_rec.wantSnapshot = true; // built on the next level tick (the mirror belongs to the client thread)
    }

    void endRecording(std::filesystem::path const& path, bool save) {
        g_rec.wantSnapshot = false;
        if (!g_rec.on) return;
        g_rec.on = false;
        g_recording = false;
        auto snapshot = std::make_shared<std::vector<Pkt>>(std::move(g_rec.snapshot));
        auto stream = std::make_shared<std::vector<Pkt>>(std::move(g_rec.stream));
        g_rec.snapshot.clear();
        g_rec.stream.clear();
        g_rec.bytes = 0;
        if (!save) return;
        std::thread([snapshot, stream, path]() {
            std::vector<Pkt> all;
            all.reserve(snapshot->size() + stream->size());
            const size_t snapCount = snapshot->size();
            uint32_t dur = 0;
            for (auto& p : *snapshot) all.push_back(std::move(p));
            for (auto& p : *stream) {
                dur = std::max(dur, p.t);
                all.push_back(std::move(p));
            }
            bool ok = writeFile(path, all, snapCount, dur);
            Logger::Info("PacketReplay: {} {} ({} packets)", ok ? "saved" : "FAILED to save", util::WStrToStr(path.wstring()),
                         all.size());
        }).detach();
    }

    bool isRecording() { return g_recording.load(); }

    std::filesystem::path packetFileFor(std::filesystem::path const& replayFile) {
        auto p = replayFile;
        p.replace_extension(L".ma4pkt");
        return p;
    }

    bool play(std::filesystem::path const& file) {
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) return false;
        if (g_loading.exchange(true)) return false;
        std::thread([file]() {
            size_t snap = 0;
            auto ld = readFile(file, &snap);
            if (ld) {
                // the snapshot packets are the ones before the first stream packet that has t > 0; the engine only needs the count
                std::lock_guard lk(g_loadMutex);
                g_loaded = ld;
            } else {
                Logger::Warn("PacketReplay: could not read {}", util::WStrToStr(file.wstring()));
            }
            g_loading = false;
        }).detach();
        return true;
    }

    void stop() {
        post([] { endPlayback(); });
    }
    void setPlaying(bool playing) {
        post([playing] { setPlayingImpl(playing); });
    }
    void setSpeed(float speed) {
        post([speed] { setSpeedImpl(speed); });
    }
    void setFollowSelf(bool follow) {
        post([follow] { setFollowImpl(follow); });
    }
    void seek(double seconds) {
        post([seconds] { seekImpl(seconds); });
    }
    void skip(double seconds) {
        post([seconds] { skipImpl(seconds); });
    }

    Status status() {
        std::lock_guard lk(g_stMutex);
        return g_status;
    }

    void writePending(std::filesystem::path const& file) {
        std::error_code ec;
        std::filesystem::create_directories(pendingPath().parent_path(), ec);
        std::ofstream f(pendingPath(), std::ios::binary | std::ios::trunc);
        f << util::WStrToStr(file.wstring()) << "\n"
          << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()
          << "\n"
          << GetCurrentProcessId() << "\n"; // the request is for the game that is started next, not for this one
    }

    void consumePending() {
        static ULONGLONG nextCheck = 0;
        ULONGLONG now = GetTickCount64();
        if (now < nextCheck) return;
        nextCheck = now + 500;
        std::error_code ec;
        if (!std::filesystem::exists(pendingPath(), ec)) return;
        std::string path, stamp, writer;
        {
            std::ifstream f(pendingPath(), std::ios::binary);
            std::getline(f, path);
            std::getline(f, stamp);
            std::getline(f, writer);
        }
        // "Play now" writes the request and then restarts the game: the game that wrote it must leave it for the next one
        // (it used to consume it itself and the restarted game found nothing)
        if (!writer.empty() && writer == std::to_string(GetCurrentProcessId())) return;
        std::filesystem::remove(pendingPath(), ec);
        int64_t at = 0;
        try {
            at = std::stoll(stamp);
        } catch (...) {
        }
        int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
        if (path.empty() || nowMs - at > 5 * 60 * 1000) return; // a stale request must not start a replay out of the blue
        Logger::Info("PacketReplay: pending request '{}'", path);
        play(std::filesystem::path(util::StrToWStr(path)));
    }

    bool onKey(int vk, bool down) {
        if (!down || !g_status.active) return false; // g_status is read racily on purpose: worst case one key press is ignored
        switch (vk) {
        case 0x50: // P
            post([] { setPlayingImpl(!g_play.playing); });
            return true;
        case 0x25: // left
            post([] { skipImpl(-10); });
            return true;
        case 0x27: // right
            post([] { skipImpl(10); });
            return true;
        case 0x26: // up
            post([] { setSpeedImpl(g_play.speed * 2.f); });
            return true;
        case 0x28: // down
            post([] { setSpeedImpl(g_play.speed * 0.5f); });
            return true;
        case 0x46: // F
            post([] { setFollowImpl(!g_play.follow); });
            return true;
        default:
            return false;
        }
    }
} // namespace PacketReplay
