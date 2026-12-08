#include "pch.h"
#include "ReplayStore.h"
#include "ReplayFile.h"
#include "PacketReplay.h"
#include "client/Ma4.h"
#include "client/screen/ios/IosUi.h"
#include "client/event/events/LeaveGameEvent.h"
#include "client/event/events/TickEvent.h"
#include "mc/common/world/actor/Actor.h"
#include "mc/common/world/actor/player/Player.h"
#include "mc/common/entity/component/ActorTypeComponent.h"
#include "mc/common/entity/component/RuntimeIDComponent.h"
#include "mc/common/entity/component/MoveInputComponent.h"
#include "mc/common/world/Minecraft.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>

namespace {
    constexpr uint32_t kItemEntityType = 64;

    std::wstring niceSize(uintmax_t bytes) {
        char buf[48];
        if (bytes >= 1024ull * 1024ull) {
            std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
        } else {
            std::snprintf(buf, sizeof(buf), "%.0f KB", std::max(1.0, static_cast<double>(bytes) / 1024.0));
        }
        return util::StrToWStr(buf);
    }

    std::wstring niceDuration(float secs) {
        int s = static_cast<int>(secs);
        wchar_t b[32];
        swprintf(b, 32, L"%d:%02d", s / 60, s % 60);
        return b;
    }
} // namespace

ReplayStore& ReplayStore::get() {
    // intentionally leaked: the event system may already be gone when static destructors run on unload
    static ReplayStore* instance = new ReplayStore();
    return *instance;
}

ReplayStore::ReplayStore() {
    Eventing::get().listen<TickEvent>(this, (EventListenerFunc)&ReplayStore::onTick, 0, true);
    Eventing::get().listen<LeaveGameEvent>(this, (EventListenerFunc)&ReplayStore::onLeave, 0, true);
}

bool ReplayStore::shouldListen() {
    return !Ma4::get().isEjectQueued();
}

std::filesystem::path ReplayStore::directory() {
    return util::GetMa4Path() / "Replays";
}

namespace {
    // Runs fn(ctx) and turns an access violation into `false`. Kept free of objects with destructors so that
    // __try is allowed here; everything that allocates lives in the callee.
    bool runGuarded(void (*fn)(void*), void* ctx) {
        __try {
            fn(ctx);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    /// What an actor is doing, from the game's data flags (the numbers are the ones the network protocol uses). A wrong
    /// number in another game version only shows a wrong pose in the replay, it cannot crash: the flags are a bitset
    /// lookup. Call it inside runGuarded.
    uint8_t readPose(SDK::Actor* a) {
        uint8_t p = 0;
        if (a->getStatusFlag(1)) p |= ios::kPoseSneak;
        if (a->getStatusFlag(2)) p |= ios::kPoseRide;
        if (a->getStatusFlag(3)) p |= ios::kPoseSprint;
        if (a->getStatusFlag(4)) p |= ios::kPoseUsing;
        if (a->getStatusFlag(11)) p |= ios::kPoseBaby;
        if (a->getStatusFlag(32)) p |= ios::kPoseGlide;
        if (a->getStatusFlag(56)) p |= ios::kPoseSwim;
        return p;
    }
} // namespace

float ReplayStore::recordingSeconds() const {
    std::lock_guard lock(mutex);
    if (!recording) return 0.f;
    return std::chrono::duration<float>(std::chrono::steady_clock::now() - startTime).count();
}

bool ReplayStore::startRecording() {
    std::lock_guard lock(mutex);
    if (recording) return true;
    auto* ci = SDK::ClientInstance::get();
    if (!ci || !ci->getLocalPlayer()) return false;

    current = ios::ReplayClip {};
    terrainRec.reset();
    worldRec.reset();
    current.frames.reserve(4096);
    startTime = std::chrono::steady_clock::now();
    entitiesFaulted = false;
    skinsFaulted = false;
    knownTypes.clear();
    skinAttempts.clear();
    pendingSkins.clear();
    nextSkinTry = {};
    recording = true;
    PacketReplay::beginRecording();
    Logger::Info("Replay: recording started (entities: {}, map: {}, world: {})", config.recordEntities, config.recordTerrain,
                 config.recordWorld);
    return true;
}

void ReplayStore::stopRecording(bool save) {
    std::lock_guard lock(mutex);
    if (!recording) return;
    recording = false;
    bool packetsHandled = false;
    if (save && current.frames.size() >= 2) {
        packetsHandled = true; // saveCurrent() hands the packet recording its file
        current.duration = current.frames.back().t;
        current.terrain = terrainRec.snapshot();
        if (config.recordWorld) current.world = worldRec.snapshot();
        if (saveCurrent()) {
            Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.saved").value());
        }
        listDirty = true;
    }
    if (!packetsHandled) PacketReplay::endRecording({}, false);
    current = ios::ReplayClip {};
    terrainRec.reset();
    worldRec.reset();
}

void ReplayStore::toggleRecording() {
    if (recording) {
        stopRecording(true);
    } else if (startRecording()) {
        Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.started").value());
    } else {
        Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.notInWorld").value());
    }
}

void ReplayStore::addMarker() {
    std::lock_guard lock(mutex);
    if (!recording) return;
    auto* ci = SDK::ClientInstance::get();
    auto* lp = ci ? ci->getLocalPlayer() : nullptr;
    ios::ReplayMarker m;
    m.t = recordingSeconds();
    if (lp) {
        auto pos = lp->getPos();
        m.x = pos.x;
        m.z = pos.z;
    }
    current.markers.push_back(m);
    Ma4::getNotifications().push(LocalizeString::get("client.ui.replay.markerAdded").value());
}

void ReplayStore::onLeave(Event&) {
    if (recording) stopRecording(true);
}

void ReplayStore::onTick(Event& evG) {
    if (!recording) return;

    // The recorder only reads game memory. If a read ever faults, stop recording instead of taking the game down.
    struct Ctx {
        ReplayStore* self;
        Event* ev;
    } ctx { this, &evG };
    bool ok = runGuarded(
        [](void* p) {
            auto* c = static_cast<Ctx*>(p);
            c->self->tickImpl(*c->ev);
        },
        &ctx);
    if (!ok) {
        recording = false;
        stoppedByError = true;
        Logger::Warn("Replay: reading the game faulted while recording - the recording was stopped");
    }
}

bool ReplayStore::sampleEntities(SDK::Level* level, SDK::Actor* lp, float px, float pz, ios::ReplayFrame& fr) {
    struct Candidate {
        float dist2;
        SDK::Actor* actor;
    };
    pendingSkins.clear();
    std::vector<Candidate> nearby;
    for (auto* actor : level->getRuntimeActorList()) {
        if (!actor || actor == lp || !actor->stateVector) continue;
        auto* type = actor->tryGetComponent<SDK::ActorTypeComponent>();
        if (!type || type->type == kItemEntityType) continue;
        auto p = actor->stateVector->pos;
        float dx = p.x - px, dz = p.z - pz;
        float d2 = dx * dx + dz * dz;
        if (d2 > config.radius * config.radius) continue;
        nearby.push_back({ d2, actor });
    }
    std::sort(nearby.begin(), nearby.end(), [](Candidate const& a, Candidate const& b) { return a.dist2 < b.dist2; });
    if (nearby.size() > config.entityLimit) nearby.resize(config.entityLimit);

    // the name tag function is signature based - only call it if the signature resolved
    const bool canReadNames = Signatures::Actor_getNameTag.result != 0;

    for (auto& c : nearby) {
        auto* actor = c.actor;
        auto* type = actor->tryGetComponent<SDK::ActorTypeComponent>();
        auto* runtimeId = actor->tryGetComponent<SDK::RuntimeIDComponent>();
        if (!type) continue;

        ios::ReplayEntity e;
        auto p = actor->stateVector->pos;
        e.id = runtimeId ? static_cast<uint32_t>(runtimeId->runtimeID & 0xFFFFFFFFull) : 0u;
        e.type = type->type;
        e.player = type->type == 319;
        // the identifier of every entity type that shows up ("minecraft:pig", an add-on's "myaddon:robot"): the viewer
        // looks the model and the texture up by it
        if (!e.player && knownTypes.insert(e.type).second) {
            std::string typeName = actor->getEntityTypeName();
            if (auto lt = typeName.find('<'); lt != std::string::npos) typeName.resize(lt); // "minecraft:cow<event>" -> "minecraft:cow"
            if (!typeName.empty() && typeName.find(':') == std::string::npos) {
                std::string ns = actor->getEntityNamespace();
                typeName = (ns.empty() ? std::string("minecraft") : ns) + ":" + typeName;
            }
            if (typeName.size() > 120) typeName.resize(120);
            if (!typeName.empty()) current.entityTypes.emplace_back(e.type, std::move(typeName));
        }
        e.x = p.x;
        e.y = p.y;
        e.z = p.z;
        e.yaw = actor->actorRotation ? actor->actorRotation->rotation.y : 0.f;
        e.pose = readPose(actor);
        if (e.player && canReadNames) {
            std::wstring name = util::StrToWStr(actor->getNameTag());
            if (name.size() > 24) name.resize(24);
            e.name = std::move(name);
            auto tries = skinAttempts.find(e.name);
            if (!e.name.empty() && (tries == skinAttempts.end() || (tries->second >= 0 && tries->second < 3))) pendingSkins.emplace_back(actor, e.name);
        }
        fr.entities.push_back(std::move(e));
    }
    return true;
}

bool ReplayStore::captureSkin(SDK::Actor* actor, std::wstring const& name) {
    auto* player = static_cast<SDK::Player*>(actor);
    SDK::SerializedSkinRef* ref = player->getSkin();
    if (!ref) return false;
    SDK::SkinImage const* image = ref->getSkinImage();
    if (!image || !image->hasRgbaBytes()) return false;
    const uint32_t w = image->width, h = image->height;
    // classic 64 x 32 / 64 x 64 and the HD multiples; capes, persona pieces and garbage are not stored
    if (w < 32 || w > 512 || h < 16 || h > 512 || (w % 32) != 0 || (h % 16) != 0) return false;
    const uint8_t* src = image->bytes.data();
    if (!src) return false;

    ios::ReplaySkin skin;
    skin.name = name;
    skin.width = static_cast<uint16_t>(w);
    skin.height = static_cast<uint16_t>(h);
    skin.px.resize(static_cast<size_t>(w) * h);
    for (size_t i = 0; i < skin.px.size(); ++i) {
        const uint8_t* p = src + i * 4;
        skin.px[i] = (static_cast<uint32_t>(p[3]) << 24) | (static_cast<uint32_t>(p[0]) << 16) | (static_cast<uint32_t>(p[1]) << 8) | p[2];
    }
    // slim (3 pixel) arms leave the 4th column of the arm textures empty: the right arm's front is at x = 44..47 (64 wide)
    if (h >= w) {
        const uint32_t unit = w / 64u;
        const uint32_t sx = 47u * unit + unit / 2u, sy = 20u * unit + unit / 2u;
        if (sx < w && sy < h) skin.slim = (skin.px[static_cast<size_t>(sy) * w + sx] >> 24) < 16u;
    }
    for (auto& s : current.skins) {
        if (s.name == name) {
            s = std::move(skin);
            return true;
        }
    }
    if (current.skins.size() < 64) current.skins.push_back(std::move(skin));
    return true;
}

void ReplayStore::captureSkins(SDK::Actor* localPlayer) {
    // the recording player first (its name is the title of the first-person view), then the players around, a few per second
    struct Job {
        ReplayStore* self;
        SDK::Actor* actor;
        std::wstring const* name;
        bool ok;
    };
    auto run = [&](SDK::Actor* actor, std::wstring const& name) {
        Job job { this, actor, &name, false };
        const bool fine = runGuarded(
            [](void* p) {
                auto* j = static_cast<Job*>(p);
                j->ok = j->self->captureSkin(j->actor, *j->name);
            },
            &job);
        if (!fine) {
            skinsFaulted = true;
            Logger::Warn("Replay: reading a player skin faulted - skins are not recorded any more in this recording");
        }
        auto& tries = skinAttempts[name];
        if (job.ok) tries = -1;
        else if (tries >= 0) ++tries;
    };

    if (current.selfName.empty() && localPlayer) {
        std::string nm;
        struct NameJob {
            SDK::Actor* actor;
            std::string* out;
        } nj { localPlayer, &nm };
        runGuarded([](void* p) { auto* j = static_cast<NameJob*>(p); *j->out = static_cast<SDK::Player*>(j->actor)->playerName; }, &nj);
        if (nm.size() > 24) nm.resize(24);
        current.selfName = util::StrToWStr(nm);
    }
    if (!current.selfName.empty() && !skinsFaulted) {
        auto tries = skinAttempts.find(current.selfName);
        if (tries == skinAttempts.end() || (tries->second >= 0 && tries->second < 3)) run(localPlayer, current.selfName);
    }
    int budget = 2;
    for (auto& [actor, name] : pendingSkins) {
        if (budget <= 0 || skinsFaulted) break;
        auto tries = skinAttempts.find(name);
        if (tries != skinAttempts.end() && (tries->second < 0 || tries->second >= 3)) continue;
        run(actor, name);
        --budget;
    }
    pendingSkins.clear();
}

void ReplayStore::tickImpl(Event&) {
    std::lock_guard lock(mutex);
    if (!recording) return;

    auto* ci = SDK::ClientInstance::get();
    auto* lp = ci ? ci->getLocalPlayer() : nullptr;
    if (!lp || !lp->stateVector || !lp->actorRotation) return;

    float t = recordingSeconds();
    if (t > config.maxMinutes * 60.f) {
        stopRecording(true);
        return;
    }

    ios::ReplayFrame fr;
    fr.t = t;
    Vec3 pos = lp->stateVector->pos;
    Vec2 rot = lp->actorRotation->rotation;
    fr.px = pos.x;
    fr.py = pos.y;
    fr.pz = pos.z;
    fr.pitch = rot.x;
    fr.yaw = rot.y;

    if (!entitiesFaulted) {
        // the recording player's own pose: the data flags, plus the input the player is holding down (sneak / sprint)
        struct PoseCtx {
            SDK::LocalPlayer* lp;
            uint8_t pose;
        } pc { lp, 0 };
        const bool ok = runGuarded(
            [](void* p) {
                auto* c = static_cast<PoseCtx*>(p);
                c->pose = readPose(c->lp);
                if (auto* in = c->lp->getMoveInputComponent()) {
                    if (in->sneaking) c->pose |= ios::kPoseSneak;
                    if (in->sprinting) c->pose |= ios::kPoseSprint;
                }
            },
            &pc);
        if (ok) fr.selfPose = pc.pose;
    }

    // same way Hitboxes / WAILA get the level
    SDK::Level* level = ci->minecraft ? ci->minecraft->getLevel() : nullptr;

    if (config.recordEntities && level && !entitiesFaulted) {
        struct Ctx {
            ReplayStore* self;
            SDK::Level* level;
            SDK::Actor* lp;
            float px, pz;
            ios::ReplayFrame* frame;
        } ctx { this, level, lp, pos.x, pos.z, &fr };
        bool ok = runGuarded(
            [](void* p) {
                auto* c = static_cast<Ctx*>(p);
                c->self->sampleEntities(c->level, c->lp, c->px, c->pz, *c->frame);
            },
            &ctx);
        if (!ok) {
            entitiesFaulted = true;
            fr.entities.clear();
            Logger::Warn("Replay: reading nearby entities faulted - entity recording is switched off for this recording");
        }
    }

    // skins: a few attempts per second at most, and only while the recording is young or players come and go
    if (config.recordEntities && !skinsFaulted) {
        const auto nowSkin = std::chrono::steady_clock::now();
        if (nowSkin >= nextSkinTry) {
            nextSkinTry = nowSkin + std::chrono::milliseconds(400);
            captureSkins(lp);
        } else {
            pendingSkins.clear(); // the pointers must not live longer than this tick
        }
    }

    const bool wantTerrain = config.recordTerrain && !terrainRec.isDisabled();
    const bool wantWorld = config.recordWorld && !worldRec.isDisabled();
    if (wantTerrain || wantWorld) {
        struct RegionCtx {
            SDK::ClientInstance* ci;
            SDK::BlockSource* region;
        } rctx { ci, nullptr };
        bool ok = runGuarded(
            [](void* p) {
                auto* c = static_cast<RegionCtx*>(p);
                c->region = c->ci->getRegion();
            },
            &rctx);
        if (ok && rctx.region) {
            if (wantTerrain) {
                TerrainRecorder::Config tc;
                tc.radiusChunks = config.terrainRadius;
                terrainRec.update(rctx.region, pos, tc);
                if (terrainRec.isDisabled()) {
                    Logger::Warn("Replay: reading blocks faulted - the map is switched off for this recording");
                }
            }
            if (wantWorld) {
                WorldRecorder::Config wc;
                wc.radiusChunks = config.worldRadius;
                worldRec.update(rctx.region, pos, wc);
                if (worldRec.isDisabled()) {
                    Logger::Warn("Replay: reading blocks faulted - the world is switched off for this recording");
                }
            }
        } else if (!ok) {
            Logger::Warn("Replay: could not get the block source - the map and the world are not recorded");
            config.recordTerrain = false;
            config.recordWorld = false;
        }
    }

    current.frames.push_back(std::move(fr));
}

bool ReplayStore::saveCurrent() {
    std::error_code ec;
    std::filesystem::create_directories(directory(), ec);

    std::time_t now = std::time(nullptr);
    std::tm tmv {};
    localtime_s(&tmv, &now);
    char name[96];
    std::strftime(name, sizeof(name), "ma4-replay-%Y%m%d-%H%M%S.ma4replay", &tmv);
    auto path = directory() / name;

    const bool ok = replayfile::save(path, current);
    PacketReplay::endRecording(PacketReplay::packetFileFor(path), ok);
    return ok;
}

std::vector<ios::ReplayEntry> const& ReplayStore::list() {
    if (!listDirty) return cachedList;
    listDirty = false;
    cachedList.clear();
    files.clear();

    // Nothing in here may throw: it runs on the render thread every time the menu shows the list. The non-throwing
    // overloads are used throughout (a OneDrive placeholder or a file in use makes the throwing ones raise).
    std::error_code ec;
    std::vector<std::filesystem::path> paths;
    std::filesystem::directory_iterator dirIt(directory(), ec), dirEnd;
    for (; !ec && dirIt != dirEnd; dirIt.increment(ec)) {
        std::error_code entryEc;
        if (dirIt->is_regular_file(entryEc) && dirIt->path().extension() == L".ma4replay") paths.push_back(dirIt->path());
    }
    std::sort(paths.begin(), paths.end(), std::greater<>());

    for (auto const& p : paths) {
        ios::ReplayEntry e;
        e.id = ios::Ui::hashId(util::WStrToStr(p.filename().wstring()));
        e.title = replayfile::niceTitle(p);

        float duration = 0.f;
        uint32_t markers = 0;
        replayfile::readHeader(p, duration, markers);
        std::wstring sub = niceDuration(duration) + L"  \u00B7  " + niceSize(std::filesystem::file_size(p, ec));
        if (markers > 0) sub += L"  \u00B7  \u2691 " + std::to_wstring(markers);
        if (std::filesystem::exists(PacketReplay::packetFileFor(p), ec)) sub += L"  \u00B7  \u25B6 \u30D1\u30B1\u30C3\u30C8";
        e.subtitle = sub;
        cachedList.push_back(e);
        files.push_back({ e.id, p });
    }
    return cachedList;
}

std::shared_ptr<ios::ReplayClip> ReplayStore::load(uint64_t id) {
    list();
    for (auto const& f : files) {
        if (f.id == id) {
            auto clip = replayfile::load(f.path);
            if (clip) clip->sourceFile = f.path.wstring();
            return clip;
        }
    }
    return nullptr;
}

void ReplayStore::remove(uint64_t id) {
    list();
    for (auto const& f : files) {
        if (f.id == id) {
            std::error_code ec;
            std::filesystem::remove(f.path, ec);
            std::filesystem::remove(PacketReplay::packetFileFor(f.path), ec);
            break;
        }
    }
    listDirty = true;
}
