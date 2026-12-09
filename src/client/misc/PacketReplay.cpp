#include "pch.h"
#include "PacketReplay.h"
#include "PacketProbe.h"
#include "ReplayCodec.h"
#include "ReplayPacks.h"
#include "client/Ma4.h"
#include "client/misc/Notifications.h"
#include "client/event/Eventing.h"
#include "client/event/events/KeyUpdateEvent.h"
#include "client/event/events/LeaveGameEvent.h"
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
#include <ctime>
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
        using rcodec::rdVar;
        using rcodec::unzz;
        using rcodec::wrVar;
        using rcodec::zz;

        // Pseudo packets (never injected, they carry information about the recording):
        constexpr uint16_t kSelfPose = 0xF001;     // float x, y, z (feet), yaw, pitch, headYaw, u32 pose mask
        constexpr uint16_t kMarker = 0xF002;       // empty body, `t` is the marker time
        constexpr uint16_t kSelfInfo = 0xF003;     // i64 unique id, u64 runtime id of the recorder (from StartGame)
        constexpr uint16_t kStartGameRaw = 0xF010; // the recorded StartGame packet
        constexpr uint16_t kItemRegRaw = 0xF011;   // the recorded ItemRegistry packet
        constexpr uint32_t kMagic = 0x4B50344Du;   // "M4PK"
        constexpr uint32_t kVersion = 2;           // 2: header has a marker count (44 bytes), pseudo packets above
        constexpr size_t kHeaderV1 = 36;
        constexpr size_t kHeaderV2 = 44;
        constexpr size_t kSelfPoseBytes = 28;
        constexpr size_t kChunkMirrorCap = 160u * 1024u * 1024u;
        constexpr size_t kStreamCap = 600u * 1024u * 1024u;
        constexpr uint32_t kMaxPacket = 32u * 1024u * 1024u;
        constexpr int64_t kIdOffset = 0x10000000; // same as PacketProbe: replayed entity ids are moved by this

        // what the recorder's pose mask means
        constexpr uint32_t kPoseSneak = 1, kPoseSprint = 2, kPoseUse = 4, kPoseGlide = 8, kPoseSwim = 16;

        struct Pkt {
            uint32_t t = 0; // ms
            uint16_t id = 0;
            std::string b;
        };

        bool isChunkId(int id) { return id == 0x3A || id == 0xAE || id == 0x15 || id == 0x38 || id == 0x6E || id == 0xAC; }

        bool isStreamId(int id) {
            switch (id) {
            case 0x0A: case 0x0C: case 0x0D: case 0x0E: case 0x0F: case 0x11: case 0x12: case 0x13: case 0x15:
            case 0x19: case 0x1B: case 0x1C: case 0x1F: case 0x20: case 0x27: case 0x28: case 0x29: case 0x2C:
            case 0x38: case 0x3A: case 0x3F: case 0x6E: case 0x6F: case 0x76: case 0x7B: case 0xAC: case 0xAE:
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
            std::vector<rcodec::PlayerRecord> players; // everybody who is in the player list, in join order
            std::string setTime;
            std::string startGame;    // the StartGame of this connection (kept across dimension changes)
            std::string itemRegistry; // the ItemRegistry of this connection
            bool haveSelf = false;
            int64_t selfUid = 0;
            uint64_t selfRid = 0;
            std::map<int64_t, Ent> byUid;
            std::unordered_map<uint64_t, int64_t> ridToUid;
            void clearWorld() {
                chunks.clear();
                chunkBytes = 0;
                players.clear();
                setTime.clear();
                byUid.clear();
                ridToUid.clear();
            }
            void clearAll() {
                clearWorld();
                startGame.clear();
                itemRegistry.clear();
                haveSelf = false;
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
            uint32_t markers = 0;
        } g_rec;

        std::atomic<bool> g_recWanted { false }; // requested (instant feedback for the menu)
        std::atomic<bool> g_playActive { false };
        std::atomic<bool> g_saveError { false };
        Config g_cfg;

        // ------------------------------------------------------------------------------ playback
        struct SelfPose {
            uint32_t t;
            float x, y, z, yaw, pitch, headYaw;
            uint32_t mask;
        };

        struct Loaded {
            std::vector<Pkt> pkts;
            std::vector<SelfPose> self;
            std::vector<float> markers; // seconds
            uint32_t duration = 0;
            size_t snapCount = 0;
            std::wstring name;
            // info from the recording
            std::string startGame, itemRegistry;
            bool hasSelfInfo = false;
            int64_t selfUid = 0;
            uint64_t selfRid = 0;
            std::string avatarUuid; // the recorder's own player list record, when it has one
            std::string avatarName;
        };

        struct Play {
            bool active = false;
            std::vector<Pkt> pkts;
            std::vector<SelfPose> self;
            std::vector<float> markers;
            uint32_t duration = 0;
            size_t cursor = 0;
            double curT = 0;
            bool playing = true;
            float speed = 1.f;
            double seekTarget = -1;
            bool follow = false;
            std::set<int64_t> live;           // unique ids of replayed entities (recorded ids)
            std::set<std::string> livePlayers; // uuids in the replayed player list
            ULONGLONG last = 0;
            std::wstring name;
            size_t snapCount = 0;
            size_t injected = 0;
            size_t failed = 0;
            bool snapLogged = false;
            // true once the world already holds the recorded chunks: re-injecting LevelChunk / SubChunk into chunks the
            // client already has leaves holes (verified in game), so a restart / back seek only re-adds the entities
            bool skipChunks = false;
            // the recorder's own avatar
            bool hasAvatar = false;
            int64_t selfUid = 0;
            uint64_t selfRid = 0;
            std::string avatarUuid, avatarName;
            bool avatarOn = false;
            bool avatarTeleport = true;
            bool avatarLogged = false; // the first steps of the avatar are logged once (a crash in there is hard to place)
            int64_t avatarFlags = -1;
            bool avatarInvisible = false;
        } g_play;
        bool g_chunksInjected = false; // reset by StartGame / ChangeDimension
        std::wstring g_chunksFor;      // the recording whose chunks the world holds
        rcodec::Rewriter g_rewriter;   // server-only blocks / items -> vanilla stand-ins
        std::string g_packSet;         // the pack set the replay world was written with ("" = none, e.g. pkplay in another world)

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

        bool writeFile(std::filesystem::path const& path, std::vector<Pkt> const& all, size_t snapCount, uint32_t duration,
                       uint32_t markers) {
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
                putU32(head, markers);
                putU32(head, 0);
                f.write(head.data(), static_cast<std::streamsize>(head.size()));
                f.write(comp.data(), static_cast<std::streamsize>(comp.size()));
                if (!f) return false;
            }
            std::filesystem::rename(tmp, path, ec);
            return !ec;
        }

        struct Header {
            uint32_t ver = 0, snap = 0, count = 0, dur = 0, markers = 0;
            uint64_t rawSize = 0, compSize = 0;
            size_t size = kHeaderV1;
        };

        bool readHeader(std::ifstream& f, Header& h) {
            char head[kHeaderV2] = {};
            if (!f.read(head, kHeaderV1)) return false;
            uint32_t magic;
            memcpy(&magic, head, 4);
            memcpy(&h.ver, head + 4, 4);
            memcpy(&h.snap, head + 8, 4);
            memcpy(&h.count, head + 12, 4);
            memcpy(&h.dur, head + 16, 4);
            memcpy(&h.rawSize, head + 20, 8);
            memcpy(&h.compSize, head + 28, 8);
            if (magic != kMagic || h.ver < 1 || h.ver > kVersion) return false;
            h.size = kHeaderV1;
            if (h.ver >= 2) {
                if (!f.read(head + kHeaderV1, kHeaderV2 - kHeaderV1)) return false;
                memcpy(&h.markers, head + 36, 4);
                h.size = kHeaderV2;
            }
            return h.rawSize <= (2048ull << 20) && h.compSize <= (2048ull << 20);
        }

        std::shared_ptr<Loaded> readFile(std::filesystem::path const& path) {
            std::ifstream f(path, std::ios::binary);
            if (!f) return nullptr;
            Header h;
            if (!readHeader(f, h)) return nullptr;
            std::string comp(static_cast<size_t>(h.compSize), '\0');
            if (!f.read(comp.data(), static_cast<std::streamsize>(h.compSize))) return nullptr;
            std::string raw;
            if (!decompressBuf(comp.data(), comp.size(), static_cast<size_t>(h.rawSize), raw)) return nullptr;
            auto out = std::make_shared<Loaded>();
            out->duration = h.dur;
            out->pkts.reserve(h.count);
            size_t p = 0;
            size_t index = 0, pseudoInSnapshot = 0;
            while (p + 10 <= raw.size()) {
                Pkt pk;
                uint32_t len;
                memcpy(&pk.t, raw.data() + p, 4);
                memcpy(&pk.id, raw.data() + p + 4, 2);
                memcpy(&len, raw.data() + p + 6, 4);
                p += 10;
                if (len > kMaxPacket || p + len > raw.size()) break;
                const bool inSnapshot = index++ < h.snap;
                if (pk.id >= 0xF000) { // pseudo packet: information, never injected
                    if (inSnapshot) ++pseudoInSnapshot;
                    const char* b = raw.data() + p;
                    if (pk.id == kSelfPose && len >= 20) {
                        SelfPose sp {};
                        sp.t = pk.t;
                        memcpy(&sp.x, b, 20);
                        sp.headYaw = len >= 24 ? *reinterpret_cast<const float*>(b + 20) : sp.yaw;
                        sp.mask = len >= kSelfPoseBytes ? *reinterpret_cast<const uint32_t*>(b + 24) : 0;
                        out->self.push_back(sp);
                    } else if (pk.id == kMarker) {
                        out->markers.push_back(static_cast<float>(pk.t) / 1000.f);
                    } else if (pk.id == kSelfInfo && len >= 16) {
                        memcpy(&out->selfUid, b, 8);
                        memcpy(&out->selfRid, b + 8, 8);
                        out->hasSelfInfo = true;
                    } else if (pk.id == kStartGameRaw) {
                        out->startGame.assign(b, len);
                    } else if (pk.id == kItemRegRaw) {
                        out->itemRegistry.assign(b, len);
                    }
                    p += len;
                    continue;
                }
                pk.b.assign(raw.data() + p, len);
                p += len;
                out->pkts.push_back(std::move(pk));
            }
            out->name = path.stem().wstring();
            out->snapCount = std::min<size_t>(h.snap >= pseudoInSnapshot ? h.snap - pseudoInSnapshot : 0, out->pkts.size());
            // the recorder's own player list entry (skin, uuid) so its avatar can be shown
            if (out->hasSelfInfo) {
                for (auto const& pk : out->pkts) {
                    if (pk.id != 0x3F) continue;
                    std::vector<rcodec::PlayerRecord> recs;
                    if (!rcodec::parsePlayerList(reinterpret_cast<const uint8_t*>(pk.b.data()), pk.b.size(), recs)) continue;
                    for (auto const& r : recs) {
                        if (r.add && r.uid == out->selfUid) {
                            out->avatarUuid = r.uuid;
                            out->avatarName = r.name;
                        }
                    }
                    if (!out->avatarUuid.empty()) break;
                }
            }
            return out;
        }

        // ------------------------------------------------------------------------------ guarded game reads
        struct ActorPos {
            uint64_t rid;
            float x, y, z; // the position as the game stores it (eye position for players)
            bool player;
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
                out->push_back({ rid->runtimeID, p.x, p.y, p.z, actor->isPlayer() });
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

        struct SelfRead {
            SelfPose sp {};
            bool ok = false;
        };

        void readSelfImpl(void* ctx) {
            auto* out = static_cast<SelfRead*>(ctx);
            auto* ci = SDK::ClientInstance::get();
            auto* plr = ci ? ci->getLocalPlayer() : nullptr;
            if (!plr || !plr->stateVector) return;
            auto p = plr->stateVector->pos;
            out->sp.x = p.x;
            out->sp.y = p.y - 1.62f;
            out->sp.z = p.z;
            out->sp.yaw = plr->actorRotation ? plr->actorRotation->rotation.y : 0.f;
            out->sp.pitch = plr->actorRotation ? plr->actorRotation->rotation.x : 0.f;
            out->sp.headYaw = out->sp.yaw;
            // pose: Bedrock actor flags (1 sneaking, 3 sprinting, 4 using item, 32 gliding, 57 swimming); a wrong number in
            // another game version only shows a wrong pose, it cannot fault (bitset lookup)
            uint32_t mask = 0;
            if (plr->getStatusFlag(1)) mask |= kPoseSneak;
            if (plr->getStatusFlag(3)) mask |= kPoseSprint;
            if (plr->getStatusFlag(4)) mask |= kPoseUse;
            if (plr->getStatusFlag(32)) mask |= kPoseGlide;
            if (plr->getStatusFlag(57)) mask |= kPoseSwim;
            out->sp.mask = mask;
            out->ok = true;
        }

        bool readSelf(SelfPose& sp) {
            SelfRead r;
            if (!runGuarded(&readSelfImpl, &r) || !r.ok) return false;
            sp = r.sp;
            return true;
        }

        bool localPlayerPresent() {
            auto* ci = SDK::ClientInstance::get();
            return ci && ci->getLocalPlayer();
        }

        // ------------------------------------------------------------------------------ recorder logic
        std::string playerListPacket(std::vector<rcodec::PlayerRecord> const& recs) {
            return rcodec::buildPlayerList(recs);
        }

        void buildSnapshot() {
            g_rec.snapshot.clear();
            g_rec.stream.clear();
            g_rec.bytes = 0;
            g_rec.markers = 0;
            g_rec.snapshot.reserve(g_mirror.chunks.size() + 64);
            // information first: where the player started, which numbers the server's items / blocks have
            if (!g_mirror.startGame.empty()) g_rec.snapshot.push_back({ 0, kStartGameRaw, g_mirror.startGame });
            if (!g_mirror.itemRegistry.empty()) g_rec.snapshot.push_back({ 0, kItemRegRaw, g_mirror.itemRegistry });
            if (g_mirror.haveSelf) {
                std::string b;
                b.append(reinterpret_cast<const char*>(&g_mirror.selfUid), 8);
                b.append(reinterpret_cast<const char*>(&g_mirror.selfRid), 8);
                g_rec.snapshot.push_back({ 0, kSelfInfo, std::move(b) });
            }
            if (!g_mirror.setTime.empty()) g_rec.snapshot.push_back({ 0, 0x0A, g_mirror.setTime });
            for (auto& p : g_mirror.chunks) g_rec.snapshot.push_back(p);
            if (!g_mirror.players.empty()) g_rec.snapshot.push_back({ 0, 0x3F, playerListPacket(g_mirror.players) });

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

        std::filesystem::path newRecordingPath() {
            std::time_t now = std::time(nullptr);
            std::tm tmv {};
            localtime_s(&tmv, &now);
            char name[96];
            std::strftime(name, sizeof(name), "ma4-replay-%Y%m%d-%H%M%S.ma4pkt", &tmv);
            return directory() / name;
        }

        std::atomic<bool> g_listDirty { true };

        void finishRecording(bool save) {
            g_rec.wantSnapshot = false;
            g_recWanted = false;
            if (!g_rec.on) return;
            g_rec.on = false;
            auto snapshot = std::make_shared<std::vector<Pkt>>(std::move(g_rec.snapshot));
            auto stream = std::make_shared<std::vector<Pkt>>(std::move(g_rec.stream));
            const uint32_t markers = g_rec.markers;
            g_rec.snapshot.clear();
            g_rec.stream.clear();
            g_rec.bytes = 0;
            g_rec.markers = 0;
            if (!save) return;
            const auto path = newRecordingPath();
            if (stream->size() < 2) {
                Logger::Info("PacketReplay: recording too short, not saved");
                return;
            }
            Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.saved").value());
            std::thread([snapshot, stream, path, markers]() {
                std::vector<Pkt> all;
                all.reserve(snapshot->size() + stream->size());
                const size_t snapCount = snapshot->size();
                uint32_t dur = 0;
                for (auto& p : *snapshot) all.push_back(std::move(p));
                for (auto& p : *stream) {
                    dur = std::max(dur, p.t);
                    all.push_back(std::move(p));
                }
                bool ok = writeFile(path, all, snapCount, dur, markers);
                if (!ok) g_saveError = true;
                g_listDirty = true;
                Logger::Info("PacketReplay: {} {} ({} packets)", ok ? "saved" : "FAILED to save", util::WStrToStr(path.wstring()),
                             all.size());
            }).detach();
        }

        // ------------------------------------------------------------------------------ playback logic
        void clearDrops() {
            for (int id : { 0x3A, 0xAE, 0xA1 }) PacketProbe::setDrop(id, false);
        }

        void injectBytes(int id, std::string const& b) {
            PacketProbe::injectRaw(id, reinterpret_cast<const uint8_t*>(b.data()), b.size());
        }

        void removeLive() {
            for (int64_t uid : g_play.live) {
                std::string raw;
                wrVar(raw, 0x0E);
                wrVar(raw, zz(uid));
                injectBytes(0x0E, raw);
            }
            g_play.live.clear();
            if (!g_play.livePlayers.empty()) {
                std::vector<rcodec::PlayerRecord> recs;
                for (auto const& uuid : g_play.livePlayers) recs.push_back(rcodec::makeRemoveRecord(uuid));
                injectBytes(0x3F, rcodec::buildPlayerList(recs));
                g_play.livePlayers.clear();
            }
            g_play.avatarOn = false;
            g_play.avatarFlags = -1;
        }

        void injectOne(Pkt const& p) {
            const auto* d = reinterpret_cast<const uint8_t*>(p.b.data());
            size_t n = p.b.size();
            // bookkeeping for the cleanup: which entities / players this replay has put into the world
            if (p.id == 0x0D || p.id == 0x0F) {
                int64_t uid;
                uint64_t rid;
                size_t off;
                if (parseAddUid(p.id, d, n, uid, rid, off)) g_play.live.insert(uid);
            } else if (p.id == 0x0C) {
                rcodec::AddPlayerInfo a;
                if (rcodec::parseAddPlayer(d, n, a)) g_play.live.insert(a.uid);
            } else if (p.id == 0x0E) {
                size_t pos = 0;
                uint64_t v;
                if (rdVar(d, n, pos, v) && rdVar(d, n, pos, v)) g_play.live.erase(unzz(v));
            } else if (p.id == 0x3F) {
                std::vector<rcodec::PlayerRecord> recs;
                if (rcodec::parsePlayerList(d, n, recs)) {
                    for (auto const& r : recs) {
                        if (r.add) g_play.livePlayers.insert(r.uuid);
                        else g_play.livePlayers.erase(r.uuid);
                    }
                }
            }
            std::string rewritten;
            if (g_rewriter.rewrite(p.id, d, n, rewritten)) {
                d = reinterpret_cast<const uint8_t*>(rewritten.data());
                n = rewritten.size();
            }
            if (PacketProbe::injectRaw(p.id, d, n)) ++g_play.injected;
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
            g_play.markers = std::move(ld->markers);
            g_play.duration = ld->duration;
            g_play.snapCount = ld->snapCount;
            g_play.name = ld->name;
            g_play.last = GetTickCount64();
            g_play.skipChunks = g_chunksInjected && g_chunksFor == g_play.name;
            if (ld->hasSelfInfo && !ld->avatarUuid.empty() && !g_play.self.empty()) {
                g_play.hasAvatar = true;
                g_play.selfUid = ld->selfUid;
                g_play.selfRid = ld->selfRid;
                g_play.avatarUuid = ld->avatarUuid;
                g_play.avatarName = ld->avatarName;
            }
            // server-only blocks and items -> vanilla stand-ins; the numbers of the recorded server's items are translated
            // into this game's item registry (the local session's registry is the one the mirror holds)
            g_rewriter.clear();
            g_rewriter.setItems(ld->itemRegistry, g_mirror.itemRegistry);
            bool hashed = true;
            if (!ld->startGame.empty() && !rcodec::parseStartGameHashes(reinterpret_cast<const uint8_t*>(ld->startGame.data()),
                                                                        ld->startGame.size(), hashed)) {
                hashed = true;
            }
            g_rewriter.setBlocks(hashed);
            // the world's own packs define the server's custom blocks: they stay what they are
            if (!g_packSet.empty()) g_rewriter.setCustomBlocks(rpacks::loadBlocks(g_packSet));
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
            g_playActive = true;
            Ma4::getNotifications().push(std::wstring(L"\u30EA\u30D7\u30EC\u30A4\u518D\u751F\u4E2D  P:\u4E00\u6642\u505C\u6B62  \u2190\u2192:\u00B110\u79D2  \u2191\u2193:\u901F\u5EA6  F:\u8FFD\u5F93"));
            Logger::Info("PacketReplay: playing '{}' ({} packets, {} s, items {}, avatar {}, pack set '{}' with {} blocks)",
                         util::WStrToStr(g_play.name), g_play.pkts.size(), g_play.duration / 1000,
                         g_rewriter.itemsActive() ? "translated" : "as recorded", g_play.hasAvatar ? "yes" : "no", g_packSet,
                         g_rewriter.customBlockCount());
        }

        void endPlayback() {
            if (!g_play.active) return;
            removeLive();
            clearDrops();
            g_play = Play {};
            g_playActive = false;
            Logger::Info("PacketReplay: stopped");
        }

        const SelfPose* poseAt(double tMs) {
            if (g_play.self.empty()) return nullptr;
            auto it = std::upper_bound(g_play.self.begin(), g_play.self.end(), tMs,
                                       [](double t, SelfPose const& s) { return t < s.t; });
            if (it == g_play.self.begin()) return &g_play.self.front();
            return &*(it - 1);
        }

        uint64_t avatarFlagBits(uint32_t mask, bool invisible) {
            uint64_t f = (1ull << 19) | (1ull << 35) | (1ull << 48) | (1ull << 49); // can climb, breathing, collision, gravity
            if (mask & kPoseSneak) f |= 1ull << 1;
            if (mask & kPoseSprint) f |= 1ull << 3;
            if (mask & kPoseUse) f |= 1ull << 4;
            if (mask & kPoseGlide) f |= 1ull << 32;
            if (mask & kPoseSwim) f |= 1ull << 57;
            if (invisible) f |= 1ull << 5;
            return f;
        }

        // The recorder's own avatar: the server never sends the recording player to himself, so it is made up from his
        // player list entry (skin) and the per tick pose the recorder stored.
        void tickAvatar(bool seeking) {
            if (!g_play.hasAvatar || g_play.cursor < g_play.snapCount) return;
            const SelfPose* s = poseAt(g_play.curT);
            if (!s) return;
            const float eye = s->y + 1.62f;
            if (!g_play.avatarOn) {
                Logger::Info("PacketReplay: avatar AddPlayer (rid {}, uid {})", g_play.selfRid, g_play.selfUid);
                injectBytes(0x0C, rcodec::buildAddPlayer(g_play.avatarUuid, g_play.avatarName, g_play.selfRid, g_play.selfUid, s->x, eye,
                                                         s->z, s->pitch, s->yaw, s->headYaw));
                g_play.live.insert(g_play.selfUid);
                g_play.avatarOn = true;
                g_play.avatarTeleport = true;
                g_play.avatarFlags = -1;
            }
            // while the camera follows the recorder it sits inside the avatar: make it invisible then
            const bool invisible = g_play.follow;
            const int64_t flags = static_cast<int64_t>(avatarFlagBits(s->mask, invisible));
            if (flags != g_play.avatarFlags || invisible != g_play.avatarInvisible) {
                g_play.avatarFlags = flags;
                g_play.avatarInvisible = invisible;
                if (!g_play.avatarLogged) Logger::Info("PacketReplay: avatar flags {:#x}", flags);
                injectBytes(0x27, rcodec::buildSetFlags(g_play.selfRid, static_cast<uint64_t>(flags)));
            }
            if (g_play.playing || seeking || g_play.avatarTeleport) {
                if (!g_play.avatarLogged) {
                    g_play.avatarLogged = true;
                    Logger::Info("PacketReplay: avatar move ({:.1f} {:.1f} {:.1f})", s->x, eye, s->z);
                }
                injectBytes(0x12, rcodec::buildMoveActorAbsolute(g_play.selfRid, s->x, eye, s->z, s->pitch, s->yaw, s->headYaw, true,
                                                                 seeking || g_play.avatarTeleport));
                g_play.avatarTeleport = false;
            }
        }

        void tickPlayback() {
            ULONGLONG now = GetTickCount64();
            double dt = static_cast<double>(std::min<ULONGLONG>(now - g_play.last, 250));
            g_play.last = now;

            bool seeking = g_play.seekTarget >= 0;
            double desired = g_play.curT;
            if (seeking) {
                if (g_play.seekTarget < g_play.curT) {
                    // back in time: take the replayed entities / players away and start from the snapshot again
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
                Logger::Info("PacketReplay: snapshot injected ({} ok, {} failed so far; rewritten: {} blocks, {} items, {} stand-in items)",
                             g_play.injected, g_play.failed, g_rewriter.stats().blocks, g_rewriter.stats().items,
                             g_rewriter.stats().itemsStandIn);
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
            tickAvatar(seeking);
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
                s.markers = g_play.markers;
            }
            s.recording = g_recWanted.load();
            if (g_rec.on) {
                s.recordSeconds = static_cast<float>(GetTickCount64() - g_rec.t0) / 1000.f;
                s.recordMarkers = static_cast<int>(g_rec.markers);
            }
            g_status = std::move(s);
        }

        class Listeners : public Listener {
        public:
            void onKey(Event& evG) {
                auto& ev = reinterpret_cast<KeyUpdateEvent&>(evG);
                if (!ev.isDown() || ev.inUI()) return;
                PacketReplay::onKey(ev.getKey(), true);
            }
            void onLeave(Event&) {
                // leaving the world ends a recording (and saves it); the playback is torn down by the next StartGame
                stopRecording(true);
            }
            bool shouldListen() override { return !Ma4::get().isEjectQueued(); }
        };

        void init() {
            if (g_inited) return;
            g_inited = true;
            static Listeners* kl = new Listeners();
            Eventing::get().listen<KeyUpdateEvent>(kl, (EventListenerFunc)&Listeners::onKey, 0, true);
            Eventing::get().listen<LeaveGameEvent>(kl, (EventListenerFunc)&Listeners::onLeave, 0, true);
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

        // ------------------------------------------------------------------------------ the list
        std::mutex g_listMutex;
        std::vector<Entry> g_list;

        std::wstring niceTitle(std::filesystem::path const& p) {
            // ma4-replay-YYYYMMDD-HHMMSS (wstring on purpose: path::string() throws for names that are not representable in
            // the ANSI code page, e.g. a recording somebody copied into the folder)
            const std::wstring stem = p.stem().wstring();
            const auto pos = stem.rfind(L"replay-");
            if (pos != std::wstring::npos && stem.size() >= pos + 7 + 15) {
                const std::wstring d = stem.substr(pos + 7, 8);
                const std::wstring t = stem.substr(pos + 7 + 9, 6);
                return d.substr(0, 4) + L"-" + d.substr(4, 2) + L"-" + d.substr(6, 2) + L"  " + t.substr(0, 2) + L":" +
                       t.substr(2, 2) + L":" + t.substr(4, 2);
            }
            return stem;
        }

        uint64_t hashName(std::wstring const& s) {
            uint64_t h = 1469598103934665603ull;
            for (wchar_t c : s) {
                h ^= static_cast<uint64_t>(c);
                h *= 1099511628211ull;
            }
            return h ? h : 1;
        }
    } // namespace

    // ====================================================================================== public API

    Config& config() { return g_cfg; }

    void onPacket(int id, const uint8_t* d, size_t n) {
        if (!d || n == 0 || id <= 0) return;
        if (id == 0x0B || id == 0x3D) { // StartGame / ChangeDimension: a different world, the mirror is stale
            if (id == 0x0B) {
                if (g_rec.on || g_rec.wantSnapshot) finishRecording(true); // the recording belongs to the world we just left
                g_mirror.clearAll();
                g_mirror.startGame.assign(reinterpret_cast<const char*>(d), n);
                int64_t uid = 0;
                uint64_t rid = 0;
                if (rcodec::parseStartGameIds(d, n, uid, rid)) {
                    g_mirror.haveSelf = true;
                    g_mirror.selfUid = uid;
                    g_mirror.selfRid = rid;
                }
            } else {
                g_mirror.clearWorld();
            }
            g_chunksInjected = false;
            if (id == 0x0B && g_play.active) endPlayback();
            return;
        }
        if (id == 0xA2 && !g_play.active) {
            g_mirror.itemRegistry.assign(reinterpret_cast<const char*>(d), n);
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
            std::vector<rcodec::PlayerRecord> recs;
            if (rcodec::parsePlayerList(d, n, recs)) {
                for (auto& r : recs) {
                    auto it = std::find_if(g_mirror.players.begin(), g_mirror.players.end(),
                                           [&](rcodec::PlayerRecord const& x) { return x.uuid == r.uuid; });
                    if (r.add) {
                        if (it != g_mirror.players.end()) *it = std::move(r);
                        else if (g_mirror.players.size() < 4096) g_mirror.players.push_back(std::move(r));
                    } else if (it != g_mirror.players.end()) {
                        g_mirror.players.erase(it);
                    }
                }
            }
        } else if (id == 0x0D || id == 0x0C || id == 0x0F) {
            int64_t uid = 0;
            uint64_t rid = 0;
            size_t posOff = 0;
            bool ok = false;
            if (id == 0x0C) {
                rcodec::AddPlayerInfo a;
                if (rcodec::parseAddPlayer(d, n, a)) {
                    uid = a.uid;
                    rid = a.rid;
                    posOff = a.posOff;
                    ok = true;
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
            if (ld) {
                if (g_rec.on || g_rec.wantSnapshot) finishRecording(true);
                startPlayback(ld);
            }
        }

        if (g_rec.wantSnapshot && !g_play.active) {
            g_rec.wantSnapshot = false;
            buildSnapshot();
            g_rec.t0 = GetTickCount64();
            g_rec.lastSelf = 0;
            g_rec.on = true;
        }
        if (g_rec.on) {
            ULONGLONG el = GetTickCount64() - g_rec.t0;
            if (el > static_cast<ULONGLONG>(g_cfg.maxMinutes * 60.f * 1000.f)) {
                Logger::Info("PacketReplay: maximum length reached, saving");
                finishRecording(true);
            } else if (el - g_rec.lastSelf >= 50) {
                g_rec.lastSelf = el;
                SelfPose sp {};
                if (readSelf(sp) && g_rec.bytes + 64 < kStreamCap) {
                    Pkt p;
                    p.t = static_cast<uint32_t>(el);
                    p.id = kSelfPose;
                    float v[7] = { sp.x, sp.y, sp.z, sp.yaw, sp.pitch, sp.headYaw, 0.f };
                    memcpy(&v[6], &sp.mask, 4);
                    p.b.assign(reinterpret_cast<const char*>(v), sizeof(v));
                    g_rec.bytes += kSelfPoseBytes + 10;
                    g_rec.stream.push_back(std::move(p));
                }
            }
        }

        if (g_play.active) tickPlayback();
        refreshStatus();
    }

    // ---- recording

    bool startRecording() {
        if (g_recWanted.load()) return true;
        if (g_playActive.load() || g_loading.load() || !localPlayerPresent()) return false;
        g_recWanted = true;
        post([] {
            if (g_rec.on || g_rec.wantSnapshot) return;
            if (!g_recWanted.load() || g_play.active) {
                g_recWanted = false;
                return;
            }
            g_rec.wantSnapshot = true; // built on this tick (the mirror belongs to the client thread)
        });
        return true;
    }

    void stopRecording(bool save) {
        if (!g_recWanted.load() && !g_rec.on && !g_rec.wantSnapshot) return;
        g_recWanted = false;
        post([save] {
            if (g_rec.on) finishRecording(save);
            else g_rec.wantSnapshot = false;
        });
    }

    bool toggleRecording() {
        if (g_recWanted.load()) {
            stopRecording(true);
            return false;
        }
        if (startRecording()) {
            Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.started").value());
            return true;
        }
        Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.notInWorld").value());
        return false;
    }

    void addMarker() {
        if (!g_recWanted.load()) return;
        post([] {
            if (!g_rec.on) return;
            Pkt p;
            p.t = static_cast<uint32_t>(GetTickCount64() - g_rec.t0);
            p.id = kMarker;
            g_rec.stream.push_back(std::move(p));
            ++g_rec.markers;
            Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.markerAdded").value());
        });
    }

    bool isRecording() { return g_recWanted.load(); }

    bool consumeError() { return g_saveError.exchange(false); }

    std::filesystem::path directory() { return util::GetMa4Path() / "Replays"; }

    // ---- the list

    std::vector<Entry> const& list() {
        std::lock_guard lk(g_listMutex);
        if (!g_listDirty.exchange(false)) return g_list;
        g_list.clear();
        // Nothing in here may throw: it runs on the render thread every time the menu shows the list. The non-throwing
        // overloads are used throughout (a OneDrive placeholder or a file in use makes the throwing ones raise).
        std::error_code ec;
        std::vector<std::filesystem::path> paths;
        std::filesystem::directory_iterator it(directory(), ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            std::error_code e2;
            if (it->is_regular_file(e2) && it->path().extension() == L".ma4pkt") paths.push_back(it->path());
        }
        std::sort(paths.begin(), paths.end(), std::greater<>());
        for (auto const& p : paths) {
            std::ifstream f(p, std::ios::binary);
            Header h;
            if (!f || !readHeader(f, h)) continue;
            Entry e;
            e.path = p;
            e.id = hashName(p.filename().wstring());
            e.title = niceTitle(p);
            e.duration = static_cast<float>(h.dur) / 1000.f;
            e.markers = static_cast<int>(h.markers);
            std::error_code se;
            e.bytes = std::filesystem::file_size(p, se);
            g_list.push_back(std::move(e));
        }
        return g_list;
    }

    void markListDirty() { g_listDirty = true; }

    std::filesystem::path pathFor(uint64_t id) {
        for (auto const& e : list()) {
            if (e.id == id) return e.path;
        }
        return {};
    }

    void remove(uint64_t id) {
        auto path = pathFor(id);
        if (path.empty()) return;
        std::error_code ec;
        std::filesystem::remove(path, ec);
        auto legacy = path;
        legacy.replace_extension(L".ma4replay"); // recordings of the old viewer
        std::filesystem::remove(legacy, ec);
        g_listDirty = true;
    }

    // ---- playback

    bool play(std::filesystem::path const& file) {
        std::error_code ec;
        if (!std::filesystem::exists(file, ec)) return false;
        if (g_loading.exchange(true)) return false;
        std::thread([file]() {
            auto ld = readFile(file);
            if (ld) {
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

    std::string detectPackSet(std::filesystem::path const& file) {
        std::ifstream f(file, std::ios::binary);
        if (!f) return {};
        Header h;
        if (!readHeader(f, h)) return {};
        std::string comp(static_cast<size_t>(h.compSize), '\0');
        if (!f.read(comp.data(), static_cast<std::streamsize>(h.compSize))) return {};
        std::string raw;
        if (!decompressBuf(comp.data(), comp.size(), static_cast<size_t>(h.rawSize), raw)) return {};
        return rpacks::detect(raw.data(), raw.size());
    }

    void writePending(std::filesystem::path const& file, std::string const& packSet) {
        std::error_code ec;
        std::filesystem::create_directories(pendingPath().parent_path(), ec);
        std::ofstream f(pendingPath(), std::ios::binary | std::ios::trunc);
        f << util::WStrToStr(file.wstring()) << "\n"
          << std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()
          << "\n"
          << GetCurrentProcessId() << "\n" // the request is for the game that is started next, not for this one
          << packSet << "\n";
    }

    void consumePending() {
        static ULONGLONG nextCheck = 0;
        ULONGLONG now = GetTickCount64();
        if (now < nextCheck) return;
        nextCheck = now + 500;
        std::error_code ec;
        if (!std::filesystem::exists(pendingPath(), ec)) return;
        std::string path, stamp, writer, packSet;
        {
            std::ifstream f(pendingPath(), std::ios::binary);
            std::getline(f, path);
            std::getline(f, stamp);
            std::getline(f, writer);
            std::getline(f, packSet);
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
        while (!packSet.empty() && (packSet.back() == '\r' || packSet.back() == ' ')) packSet.pop_back();
        g_packSet = packSet; // the world was written with these packs (Play now): their blocks are real here
        Logger::Info("PacketReplay: pending request '{}' (pack set '{}')", path, g_packSet);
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
