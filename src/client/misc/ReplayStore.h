#pragma once
// Replay data recorder / file store.
//
// While recording, the local player and the entities around it are sampled every game tick and kept in memory.
// Stopping the recording writes a compact binary ".ma4replay" file into the ma4 data folder. The iOS style
// "Replay" page lists those files and plays them back in a top-down viewer.
//
// This is a read-only data recorder: it only reads the game (entities, blocks) and does not touch any game state. The
// blocks around the player are stored too, so that the viewer can draw the recorded world again.

#include "client/event/Listener.h"
#include "client/misc/ReplayTerrain.h"
#include "client/misc/ReplayWorld.h"
#include "client/screen/ios/IosReplay.h"

#include <chrono>
#include <filesystem>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace SDK {
    class Level;
    class Actor;
} // namespace SDK

class ReplayStore final : public Listener {
public:
    struct Config {
        float maxMinutes = 10.f;
        bool recordEntities = true;
        bool recordTerrain = true;
        int terrainRadius = 6; // chunks
        bool recordWorld = true; // the blocks themselves (the viewer's World view)
        int worldRadius = 5;     // chunks
        float radius = 64.f;
        size_t entityLimit = 40;
    } config;

    static ReplayStore& get();

    [[nodiscard]] bool isRecording() const { return recording; }
    [[nodiscard]] float recordingSeconds() const;
    [[nodiscard]] int markerCount() const { return static_cast<int>(current.markers.size()); }

    /// Returns false when no world is loaded.
    bool startRecording();
    void stopRecording(bool save = true);
    void toggleRecording();
    void addMarker();

    std::vector<ios::ReplayEntry> const& list();
    std::shared_ptr<ios::ReplayClip> load(uint64_t id);
    void remove(uint64_t id);
    void markListDirty() { listDirty = true; }

    [[nodiscard]] bool shouldListen() override;

    /// True once (per occurrence) when recording had to be stopped because reading the game failed.
    [[nodiscard]] bool consumeError() { return stoppedByError.exchange(false); }

    [[nodiscard]] static std::filesystem::path directory();

private:
    ReplayStore();
    ReplayStore(ReplayStore const&) = delete;

    void onTick(class Event& ev);
    void tickImpl(class Event& ev);
    bool sampleEntities(SDK::Level* level, SDK::Actor* localPlayer, float px, float pz, ios::ReplayFrame& frame);
    /// Copies the skin of a player (the local one or one of the entities) into `current.skins`, once per player name.
    bool captureSkin(SDK::Actor* player, std::wstring const& name);
    void captureSkins(SDK::Actor* localPlayer);
    void onLeave(class Event& ev);
    bool saveCurrent();

    struct FileInfo {
        uint64_t id = 0;
        std::filesystem::path path;
    };

    // game thread (ticks) and render thread (menu) both touch the recording
    mutable std::recursive_mutex mutex;
    std::atomic_bool stoppedByError { false };
    bool entitiesFaulted = false;
    bool skinsFaulted = false;
    std::unordered_set<uint32_t> knownTypes;                                  // entity type ids that have a name in `current`
    std::unordered_map<std::wstring, int> skinAttempts;                        // player name -> tries (-1 = stored)
    std::vector<std::pair<SDK::Actor*, std::wstring>> pendingSkins;            // players seen this tick whose skin is not stored yet
    std::chrono::steady_clock::time_point nextSkinTry;
    bool recording = false;
    std::chrono::steady_clock::time_point startTime;
    ios::ReplayClip current;
    TerrainRecorder terrainRec;
    WorldRecorder worldRec;

    bool listDirty = true;
    std::vector<ios::ReplayEntry> cachedList;
    std::vector<FileInfo> files;
};
