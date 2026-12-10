#include "pch.h"
#include "PacketProbe.h"
#include "util/logger.h"
#include "util/Util.h"
#include "mc/common/network/MinecraftPackets.h"
#include "vhook/vtable_hook.h"
#include "PacketReplay.h"
#include "CallTracer.h"
#include "ModuleSoak.h"
#include "mc/common/client/game/ClientInstance.h"
#include "mc/common/client/sound/SoundPlayerInterface.h"
#include "client/memory/hook/hooks/GeneralHooks.h"
#include "ReplayCodec.h"
#include "client/Ma4.h"
#include "mc/common/world/level/Level.h"
#include "mc/common/world/actor/Actor.h"
#include "mc/common/world/actor/player/Player.h"
#include "mc/common/entity/component/ActorRotationComponent.h"
#include "mc/common/entity/component/StateVectorComponent.h"
#include "mc/common/entity/component/AABBShapeComponent.h"
#include <atomic>

namespace {
    // dev helper (no C++ objects, so it may use SEH): a NonOwnerPointer {control block, count, T*} is valid when the control
    // block's flag is set; vt receives the vtable of T when the pointer reads
    bool describeNonOwner(const uintptr_t* out, uintptr_t& vt) {
        bool valid = false;
        __try {
            valid = out[0] && *reinterpret_cast<uint8_t*>(out[0]) != 0;
            if (out[2]) vt = *reinterpret_cast<uintptr_t*>(out[2]);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
        return valid;
    }
    // the first slots of a vtable as exe-relative addresses (dev)
    bool readSlots(uintptr_t vt, uintptr_t* dst, int count) {
        __try {
            for (int i = 0; i < count; ++i) dst[i] = reinterpret_cast<uintptr_t*>(vt)[i];
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }
    std::string vtableSlots(uintptr_t vt, int count) {
        std::string s;
        uintptr_t slots[16] {};
        if (count > 16) count = 16;
        if (!readSlots(vt, slots, count)) return s;
        const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
        for (int i = 0; i < count; ++i) {
            char buf[24];
            sprintf_s(buf, "%llX ", static_cast<unsigned long long>(slots[i] > base ? slots[i] - base : slots[i]));
            s += buf;
        }
        return s;
    }
}
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>
#include <unordered_map>
#include <vector>

// Defined in PacketHooks.cpp (needs the per packet type dispatcher hooks).
bool PacketHooks_callDispatcher(int packetId, void* instanceHint, void* networkIdentifier, void* netEventCallback,
                                std::shared_ptr<SDK::Packet>& packet);

namespace {
    constexpr size_t kStreamData = 0x28;
    constexpr size_t kStreamSize = 0x30;
    constexpr size_t kStreamReadPos = 0x38;
    constexpr size_t kStreamOverflow = 0x40;
    constexpr size_t kTemplateBytes = 0x100;
    constexpr int kReadSlot = 9;
    constexpr size_t kCaptureCap = 256u * 1024u * 1024u;

    using ReadFn = void* (*)(void*, void*, void*, void*);

    struct Cap {
        uint64_t t;
        uint16_t id;
        std::string bytes;
    };

    std::vector<Cap> g_cap;
    std::mutex g_capMutex;
    size_t g_capBytes = 0;
    ULONGLONG g_t0 = 0;

    std::atomic<DWORD> g_clientTid { 0 };
    std::unordered_map<void*, void*> g_origRead;       // packet vtable -> original read
    uint8_t g_streamTemplate[kTemplateBytes] {};
    std::atomic<bool> g_haveTemplate { false };
    std::atomic<void*> g_lastReadC { nullptr };
    std::atomic<void*> g_netId { nullptr };
    std::atomic<void*> g_netCb { nullptr };
    std::unordered_map<int, void*> g_instanceById;     // dispatcher instance seen per packet id
    std::mutex g_instMutex;
    thread_local bool t_injecting = false;

    std::once_flag g_flagOnce;
    bool g_enabled = false;
    ULONGLONG g_lastCmd = 0;
    std::atomic<bool> g_capOn { true };
    std::atomic<bool> g_drop[256];

    // timed playback (client thread only)
    std::vector<Cap> g_playList;
    size_t g_playIdx = 0;
    ULONGLONG g_playStart = 0;
    bool g_playing = false;

    // SEH only: no C++ objects with destructors in these helpers.
    bool safeCopy(const void* p, void* out, size_t n) {
        __try {
            memcpy(out, p, n);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    // The packet feed reads game memory that may be gone: a fault only loses that packet.
    void safeFeed(int id, const uint8_t* data, size_t size) {
        __try {
            PacketReplay::onPacket(id, data, size);
        } __except (EXCEPTION_EXECUTE_HANDLER) {
        }
    }

    bool safeCallRead(void* fn, void* self, void* ret, void* stream, void* c) {
        __try {
            reinterpret_cast<ReadFn>(fn)(self, ret, stream, c);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    size_t varintLen(const uint8_t* d, size_t n) {
        size_t i = 0;
        while (i < n && i < 5) {
            if (!(d[i++] & 0x80)) break;
        }
        return i;
    }

    // ---- entity id remapping (replayed ids must not collide with the local world's ids) ----
    std::atomic<bool> g_remap { true };
    constexpr int64_t kIdOffset = 0x10000000;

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

    // which packets start with ids: 1 = rid (uvarlong) first, 2 = uid (zigzag varlong) first,
    // 3 = uid + rid (AddActor, AddItemActor), 4 = two uids (SetActorLink)
    int idLayout(int id) {
        switch (id) {
        case 0x12: case 0x13: case 0x1B: case 0x1C: case 0x1D: case 0x1F: case 0x20:
        case 0x27: case 0x28: case 0x6F:
            return 1;
        case 0x0E:
            return 2;
        case 0x0D: case 0x0F:
            return 3;
        case 0x29:
            return 4;
        case 0x2C:
            return 5; // Animate: action (varint), then the runtime id
        case 0x0C:
            return 6; // AddPlayer: uuid (16), name (string), then the runtime id (and the unique id further in)
        case 0x11:
            return 7; // TakeItemActor: the item's runtime id, then the collector's
        default:
            return 0;
        }
    }

    // Returns the packet with shifted entity ids (empty string = not applicable / parse error).
    std::string remapIds(int id, const uint8_t* d, size_t n) {
        if (id == 0x3F) return rcodec::shiftPlayerList(d, n, kIdOffset); // PlayerList: the unique ids of the entries
        if (id == 0x0C) {
            // AddPlayer: runtime id and the unique id (li64 inside the packet) both move, so RemoveActor / PlayerList match
            std::string full = rcodec::shiftAddPlayer(d, n, kIdOffset);
            if (!full.empty()) return full;
        }
        int layout = idLayout(id);
        if (!layout) return {};
        size_t p = 0;
        uint64_t v = 0;
        if (!rdVar(d, n, p, v)) return {};  // header
        std::string out(reinterpret_cast<const char*>(d), p);
        auto putUid = [&](bool& ok) {
            uint64_t raw;
            if (!rdVar(d, n, p, raw)) { ok = false; return; }
            wrVar(out, zz(unzz(raw) + kIdOffset));
        };
        auto putRid = [&](bool& ok) {
            uint64_t raw;
            if (!rdVar(d, n, p, raw)) { ok = false; return; }
            wrVar(out, raw + static_cast<uint64_t>(kIdOffset));
        };
        bool ok = true;
        auto copyRaw = [&](size_t from, size_t to) { out.append(reinterpret_cast<const char*>(d) + from, to - from); };
        if (layout == 5) {
            size_t q = p;
            uint64_t skip;
            if (!rdVar(d, n, p, skip)) return {};
            copyRaw(q, p);
            layout = 1;
        } else if (layout == 6) {
            size_t q = p;
            if (p + 16 > n) return {};
            p += 16;
            uint64_t len;
            if (!rdVar(d, n, p, len) || p + len > n) return {};
            p += static_cast<size_t>(len);
            copyRaw(q, p);
            layout = 1;
        }
        switch (layout) {
        case 1: putRid(ok); break;
        case 2: putUid(ok); break;
        case 3: putUid(ok); if (ok) putRid(ok); break;
        case 4: putUid(ok); if (ok) putUid(ok); break;
        case 7: putRid(ok); if (ok) putRid(ok); break;
        }
        if (!ok) return {};
        out.append(reinterpret_cast<const char*>(d) + p, n - p);
        return out;
    }

    void* spyRead(void* self, void* ret, void* stream, void* c) {
        void** vft = *reinterpret_cast<void***>(self);
        auto it = g_origRead.find(vft);
        if (it == g_origRead.end()) return nullptr;
        void* orig = it->second;

        if (!t_injecting && stream) {
            DWORD tid = GetCurrentThreadId();
            int id = static_cast<int>(static_cast<SDK::Packet*>(self)->getID());
            if ((id == 0x0B || id == 0x8F || id == 0x0A) && g_clientTid.load() == 0) g_clientTid = tid;
            if (id == 0x0B && tid == g_clientTid.load()) {
                // new connection: dispatcher instances of the old one are dangling
                std::lock_guard lk(g_instMutex);
                g_instanceById.clear();
            }
            if (tid == g_clientTid.load()) {
                safeCopy(stream, g_streamTemplate, kTemplateBytes);
                g_haveTemplate = true;
                g_lastReadC = c;
                uint64_t dataPtr = 0, size = 0;
                if (safeCopy(reinterpret_cast<char*>(stream) + kStreamData, &dataPtr, 8) &&
                    safeCopy(reinterpret_cast<char*>(stream) + kStreamSize, &size, 8) && dataPtr && size > 0 && size < (16u << 20)) {
                    safeFeed(id, reinterpret_cast<const uint8_t*>(dataPtr), static_cast<size_t>(size));
                    if (PacketProbe::enabled() && g_capOn.load()) {
                        std::string bytes(size, '\0');
                        if (safeCopy(reinterpret_cast<void*>(dataPtr), bytes.data(), size)) {
                            std::lock_guard lk(g_capMutex);
                            if (g_capBytes + size < kCaptureCap) {
                                if (g_cap.empty()) g_t0 = GetTickCount64();
                                g_capBytes += size;
                                g_cap.push_back({ GetTickCount64() - g_t0, static_cast<uint16_t>(id), std::move(bytes) });
                            }
                        }
                    }
                }
            }
        }
        return reinterpret_cast<ReadFn>(orig)(self, ret, stream, c);
    }

    std::filesystem::path dataDir() {
        wchar_t* base = nullptr;
        size_t len = 0;
        std::filesystem::path p;
        if (_wdupenv_s(&base, &len, L"LOCALAPPDATA") == 0 && base) {
            p = std::filesystem::path(base) / L"ma4";
            free(base);
        }
        return p;
    }

    void logStats() {
        std::map<int, std::pair<int, size_t>> per;
        size_t total = 0;
        uint64_t last = 0;
        {
            std::lock_guard lk(g_capMutex);
            for (auto& c : g_cap) {
                per[c.id].first++;
                per[c.id].second += c.bytes.size();
                total += c.bytes.size();
                last = c.t;
            }
        }
        std::string s;
        for (auto& [id, v] : per) s += std::format("0x{:02X}:{}x/{}B ", id, v.first, v.second);
        Logger::Info("PROBE capture: {} packets, {} bytes, span {} ms | {}", g_cap.size(), total, last, s);
    }

    std::vector<int> parseIds(std::string const& rest) {
        std::vector<int> ids;
        std::stringstream ss(rest);
        std::string tok;
        while (std::getline(ss, tok, ',')) {
            try {
                ids.push_back(std::stoi(tok, nullptr, 16));
            } catch (...) {
            }
        }
        return ids;
    }

    void doInject(std::vector<int> const& ids) {
        std::vector<Cap> copy;
        {
            std::lock_guard lk(g_capMutex);
            copy = g_cap;
        }
        int ok = 0, fail = 0, skipped = 0;
        std::map<int, int> okById, failById;
        for (auto& c : copy) {
            bool want = false;
            for (int id : ids) want = want || id == c.id;
            if (!want) {
                skipped++;
                continue;
            }
            if (PacketProbe::injectRaw(c.id, reinterpret_cast<const uint8_t*>(c.bytes.data()), c.bytes.size())) {
                ok++;
                okById[c.id]++;
            } else {
                fail++;
                failById[c.id]++;
            }
        }
        std::string s;
        for (auto& [id, n] : okById) s += std::format("ok 0x{:02X}x{} ", id, n);
        for (auto& [id, n] : failById) s += std::format("FAIL 0x{:02X}x{} ", id, n);
        Logger::Info("PROBE inject done: ok={} fail={} skipped={} | {}", ok, fail, skipped, s);
    }

    // Dev helper: put the local player at a position (feet coordinates).
    void teleportLocal(float x, float y, float z) {
        auto* ci = SDK::ClientInstance::get();
        auto* plr = ci ? ci->getLocalPlayer() : nullptr;
        if (!plr || !plr->stateVector || !plr->aabbShape) {
            Logger::Info("PROBE tp: no local player");
            return;
        }
        const float eye = 1.62f;
        plr->stateVector->pos = Vec3(x, y + eye, z);
        plr->stateVector->posOld = Vec3(x, y + eye, z);
        plr->stateVector->velocity = Vec3(0.f, 0.f, 0.f);
        plr->aabbShape->boundingBox = AABB(Vec3(x - 0.3f, y, z - 0.3f), Vec3(x + 0.3f, y + 1.8f, z + 0.3f));
        Logger::Info("PROBE tp: ({}, {}, {})", x, y, z);
    }

    void saveCapture() {
        std::vector<Cap> copy;
        {
            std::lock_guard lk(g_capMutex);
            copy = g_cap;
        }
        std::ofstream f(dataDir() / L"probe.cap", std::ios::binary | std::ios::trunc);
        for (auto& c : copy) {
            uint64_t t = c.t;
            uint16_t id = c.id;
            uint32_t n = static_cast<uint32_t>(c.bytes.size());
            f.write(reinterpret_cast<char*>(&t), 8);
            f.write(reinterpret_cast<char*>(&id), 2);
            f.write(reinterpret_cast<char*>(&n), 4);
            f.write(c.bytes.data(), n);
        }
        Logger::Info("PROBE saved {} packets", copy.size());
    }

    void loadCapture() {
        std::ifstream f(dataDir() / L"probe.cap", std::ios::binary);
        std::vector<Cap> loaded;
        size_t bytes = 0;
        while (f) {
            uint64_t t = 0;
            uint16_t id = 0;
            uint32_t n = 0;
            if (!f.read(reinterpret_cast<char*>(&t), 8)) break;
            if (!f.read(reinterpret_cast<char*>(&id), 2)) break;
            if (!f.read(reinterpret_cast<char*>(&n), 4)) break;
            if (n > (32u << 20)) break;
            std::string b(n, '\0');
            if (n && !f.read(b.data(), n)) break;
            bytes += n;
            loaded.push_back({ t, id, std::move(b) });
        }
        std::lock_guard lk(g_capMutex);
        g_cap = std::move(loaded);
        g_capBytes = bytes;
        Logger::Info("PROBE loaded {} packets", g_cap.size());
    }

    void startPlay(std::vector<int> const& ids) {
        std::vector<Cap> list;
        {
            std::lock_guard lk(g_capMutex);
            for (auto& c : g_cap) {
                for (int id : ids) {
                    if (id == c.id) {
                        list.push_back(c);
                        break;
                    }
                }
            }
        }
        g_playList = std::move(list);
        g_playIdx = 0;
        g_playStart = GetTickCount64();
        g_playing = !g_playList.empty();
        Logger::Info("PROBE play start: {} packets", g_playList.size());
    }

    void stepPlay() {
        if (!g_playing) return;
        uint64_t el = GetTickCount64() - g_playStart;
        int ok = 0, fail = 0;
        while (g_playIdx < g_playList.size() && g_playList[g_playIdx].t <= el) {
            auto& c = g_playList[g_playIdx++];
            if (PacketProbe::injectRaw(c.id, reinterpret_cast<const uint8_t*>(c.bytes.data()), c.bytes.size())) ok++;
            else fail++;
        }
        if (fail) Logger::Info("PROBE play step: ok={} fail={}", ok, fail);
        if (g_playIdx >= g_playList.size()) {
            g_playing = false;
            Logger::Info("PROBE play finished");
        }
    }

    void pollCommands() {
        ULONGLONG now = GetTickCount64();
        if (now - g_lastCmd < 400) return;
        g_lastCmd = now;
        auto cmdPath = dataDir() / L"probe.cmd";
        std::error_code ec;
        if (!std::filesystem::exists(cmdPath, ec)) return;
        std::string line;
        {
            std::ifstream f(cmdPath);
            std::getline(f, line);
        }
        std::filesystem::remove(cmdPath, ec);
        Logger::Info("PROBE command: '{}'", line);
        if (CallTracer::command(line) || ModuleSoak::command(line)) {
            // handled by the call tracer (tr / trv / trd / trclear / troff) or the module soak (mod*)
        } else if (line.rfind("mm", 0) == 0) {
            int dx = 0, dy = 0, n = 1;
            if (sscanf_s(line.c_str(), "mm %d %d %d", &dx, &dy, &n) >= 2) {
                for (int i = 0; i < (n > 1 ? n : 1); ++i) GenericHooks::injectMouse(0, 0, dx, dy);
                Logger::Info("PROBE mouse move {} {} x{}", dx, dy, n);
            }
        } else if (line.rfind("snd", 0) == 0) {
            // dev: call a ClientInstance vtable slot as `void get(NonOwnerPointer<T>& out)` ({control block, count, T*}) and
            // describe what came back; "snd 14D play" also plays a UI sound through it
            unsigned slot = 0;
            if (sscanf_s(line.c_str(), "snd %x", &slot) == 1) {
                if (auto* ci = SDK::ClientInstance::get()) {
                    alignas(16) uintptr_t out[8] {};
                    using Fn = void* (*)(void*, void*);
                    auto fn = reinterpret_cast<Fn*>(*reinterpret_cast<void***>(ci))[slot];
                    fn(ci, out);
                    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
                    uintptr_t vt = 0;
                    const bool valid = describeNonOwner(out, vt);
                    Logger::Info("PROBE snd slot {:X}: ctrl={:X} count={:X} ptr={:X} valid={} vtable rva {:X} slots {}", slot, out[0],
                                 out[1], out[2], valid, vt ? vt - base : 0, vt ? vtableSlots(vt, 6) : std::string {});
                    if (line.find("play") != std::string::npos && valid && out[2]) {
                        auto* obj = reinterpret_cast<SDK::SoundPlayerInterface*>(out[2]);
                        const auto r = obj->playUI("random.click", 1.f, 1.f);
                        Logger::Info("PROBE snd playUI returned {}", r);
                    }
                }
            }
        } else if (line.rfind("mi", 0) == 0) {
            int action = 0, data = 0;
            if (sscanf_s(line.c_str(), "mi %d %d", &action, &data) == 2) {
                GenericHooks::injectMouse(action, data, 0, 0);
                Logger::Info("PROBE mouse input action {} data {}", action, data);
            }
        } else if (line.rfind("clear", 0) == 0) {
            std::lock_guard lk(g_capMutex);
            g_cap.clear();
            g_capBytes = 0;
        } else if (line.rfind("stat", 0) == 0) {
            logStats();
        } else if (line.rfind("capoff", 0) == 0) {
            g_capOn = false;
            Logger::Info("PROBE capture off");
        } else if (line.rfind("capon", 0) == 0) {
            g_capOn = true;
            Logger::Info("PROBE capture on");
        } else if (line.rfind("save", 0) == 0) {
            saveCapture();
        } else if (line.rfind("load", 0) == 0) {
            loadCapture();
        } else if (line.rfind("rec", 0) == 0) {
            const bool now = PacketReplay::toggleRecording();
            Logger::Info("PROBE rec toggled, recording now: {}", now);
        } else if (line.rfind("pkplay", 0) == 0) {
            std::string path = line.size() > 7 ? line.substr(7) : std::string();
            Logger::Info("PROBE pkplay: {}", PacketReplay::play(std::filesystem::path(path)));
        } else if (line.rfind("pkstop", 0) == 0) {
            PacketReplay::stop();
        } else if (line.rfind("pkseek", 0) == 0) {
            PacketReplay::seek(atof(line.c_str() + 6));
        } else if (line.rfind("remapoff", 0) == 0) {
            g_remap = false;
            Logger::Info("PROBE remap off");
        } else if (line.rfind("remapon", 0) == 0) {
            g_remap = true;
            Logger::Info("PROBE remap on");
        } else if (line.rfind("tp", 0) == 0) {
            float x = 0, y = 0, z = 0;
            if (sscanf_s(line.c_str(), "tp %f %f %f", &x, &y, &z) == 3) teleportLocal(x, y, z);
        } else if (line.rfind("dropoff", 0) == 0) {
            for (auto& d : g_drop) d = false;
            Logger::Info("PROBE drop cleared");
        } else if (line.rfind("drop", 0) == 0) {
            std::string rest = line.size() > 5 ? line.substr(5) : std::string();
            for (int id : parseIds(rest)) {
                if (id >= 0 && id < 256) g_drop[id] = true;
            }
            Logger::Info("PROBE drop set: {}", rest);
        } else if (line.rfind("stop", 0) == 0) {
            g_playing = false;
            Logger::Info("PROBE play stopped");
        } else if (line.rfind("play", 0) == 0) {
            std::string rest = line.size() > 5 ? line.substr(5) : std::string();
            startPlay(parseIds(rest));
        } else if (line.rfind("inject", 0) == 0) {
            std::string rest = line.size() > 7 ? line.substr(7) : std::string();
            doInject(parseIds(rest));
        }
    }
}

bool PacketProbe::shouldDrop(int packetId) {
    return packetId > 0 && packetId < 256 && g_drop[packetId].load(std::memory_order_relaxed);
}

void PacketProbe::setDrop(int packetId, bool drop) {
    if (packetId > 0 && packetId < 256) g_drop[packetId] = drop;
}

void PacketProbe::teleport(float x, float y, float z, float yaw, float pitch, bool applyRotation) {
    auto* ci = SDK::ClientInstance::get();
    auto* plr = ci ? ci->getLocalPlayer() : nullptr;
    if (!plr || !plr->stateVector || !plr->aabbShape) return;
    const float eye = 1.62f;
    plr->stateVector->pos = Vec3(x, y + eye, z);
    plr->stateVector->posOld = Vec3(x, y + eye, z);
    plr->stateVector->velocity = Vec3(0.f, 0.f, 0.f);
    plr->aabbShape->boundingBox = AABB(Vec3(x - 0.3f, y, z - 0.3f), Vec3(x + 0.3f, y + 1.8f, z + 0.3f));
    if (applyRotation && plr->actorRotation) {
        plr->actorRotation->rotation = Vec2(pitch, yaw);
        plr->actorRotation->rotationOld = Vec2(pitch, yaw);
    }
}

void PacketProbe::onTick(void* level) {
    if (GetCurrentThreadId() != g_clientTid.load()) return;
    PacketReplay::onTick(static_cast<SDK::Level*>(level));
    if (!enabled()) return;
    pollCommands();
    stepPlay();
    ModuleSoak::onTick();
}

bool PacketProbe::enabled() {
    std::call_once(g_flagOnce, [] {
        try {
            g_enabled = std::filesystem::exists(dataDir() / L"probe.flag");
        } catch (...) {
            g_enabled = false;
        }
    });
    return g_enabled;
}

void PacketProbe::install() {
    int hooked = 0;
    for (int id = 1; id < 256; id++) {
        auto pkt = SDK::MinecraftPackets::createPacket(static_cast<SDK::PacketID>(id));
        if (!pkt) continue;
        auto** vft = *reinterpret_cast<void***>(pkt.get());
        if (g_origRead.count(vft)) continue;
        void* orig = nullptr;
        if (vh::hook(reinterpret_cast<LPVOID*>(&vft[kReadSlot]), reinterpret_cast<LPVOID>(&spyRead), &orig) == 0 && orig) {
            g_origRead[vft] = orig;
            hooked++;
        }
    }
    Logger::Info("PROBE read hooks installed for {} packet types", hooked);
}

void PacketProbe::onDispatch(int packetId, void* instance, void* networkIdentifier, void* netEventCallback, void* packet) {
    DWORD tid = GetCurrentThreadId();
    if (tid != g_clientTid.load()) return;
    g_netId = networkIdentifier;
    g_netCb = netEventCallback;
    {
        std::lock_guard lk(g_instMutex);
        g_instanceById[packetId] = instance;
    }
}

bool PacketProbe::injectRaw(int packetId, const uint8_t* data, size_t size) {
    if (!g_haveTemplate.load() || !data || size == 0) return false;
    auto pkt = SDK::MinecraftPackets::createPacket(static_cast<SDK::PacketID>(packetId));
    if (!pkt) return false;
    void** vft = *reinterpret_cast<void***>(pkt.get());
    auto it = g_origRead.find(vft);
    if (it == g_origRead.end()) return false;

    std::string remapped;
    if (g_remap.load()) remapped = remapIds(packetId, data, size);
    if (!remapped.empty()) {
        data = reinterpret_cast<const uint8_t*>(remapped.data());
        size = remapped.size();
    }

    alignas(16) uint8_t sb[kTemplateBytes];
    memcpy(sb, g_streamTemplate, kTemplateBytes);
    // an empty small string as owned buffer, the real bytes are referenced
    memset(sb + 0x08, 0, 0x20);
    *reinterpret_cast<uint64_t*>(sb + 0x20) = 0xF;
    *reinterpret_cast<const uint8_t**>(sb + kStreamData) = data;
    *reinterpret_cast<uint64_t*>(sb + kStreamSize) = size;
    *reinterpret_cast<uint64_t*>(sb + kStreamReadPos) = varintLen(data, size);
    sb[kStreamOverflow] = 0;

    alignas(16) uint8_t result[0x100] {};
    t_injecting = true;
    bool read = safeCallRead(it->second, pkt.get(), result, sb, g_lastReadC.load());
    t_injecting = false;
    if (!read) return false;

    void* inst = nullptr;
    {
        std::lock_guard lk(g_instMutex);
        auto ii = g_instanceById.find(packetId);
        if (ii != g_instanceById.end()) inst = ii->second;
    }
    return PacketHooks_callDispatcher(packetId, inst, g_netId.load(), g_netCb.load(), pkt);
}
