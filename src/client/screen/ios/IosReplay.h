#pragma once
// Data model shared between the replay recorder (game side) and the replay viewer page of the iOS shell.

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ios {

    /// What an entity was doing (version 5 recordings), as bits of `ReplayEntity::pose`.
    enum ReplayPose : uint8_t {
        kPoseSneak = 1,
        kPoseSprint = 2,
        kPoseSwim = 4,
        kPoseGlide = 8,
        kPoseRide = 16,
        kPoseBaby = 32,
        kPoseUsing = 64, // eating, drawing a bow, blocking
    };

    struct ReplayEntity {
        uint32_t id = 0;
        uint32_t type = 0;
        bool player = false;
        float x = 0.f, y = 0.f, z = 0.f;
        float yaw = 0.f;
        uint8_t pose = 0; // ReplayPose bits
        std::wstring name;
    };

    struct ReplayFrame {
        float t = 0.f; // seconds since the recording started
        float px = 0.f, py = 0.f, pz = 0.f;
        float yaw = 0.f, pitch = 0.f;
        uint8_t selfPose = 0; // ReplayPose bits of the recording player
        std::vector<ReplayEntity> entities;
    };

    struct ReplayMarker {
        float t = 0.f;
        float x = 0.f, z = 0.f;
    };

    /// A 16x16 block column map of the surface around the player (top block colour + height per column).
    struct ReplayTerrainChunk {
        static constexpr int16_t kUnknown = -32768;

        int32_t cx = 0, cz = 0; // chunk coordinates (block >> 4)
        std::array<uint8_t, 256 * 3> rgb {};
        std::array<int16_t, 256> height {};

        ReplayTerrainChunk() { height.fill(kUnknown); }
    };

    /// One block type of a recorded world. `kind` and `rgb` come from the recorder's name tables and are what the viewer
    /// falls back to when the game's textures cannot be found (new / add-on blocks, no game folder next to the viewer).
    struct ReplayWorldBlock {
        std::string name;                 // "grass_block" (namespace removed)
        uint8_t rgb[3] = { 128, 128, 128 };
        uint8_t kind = 1;                 // 0 invisible (air, light blocks), 1 solid, 2 liquid
    };

    /// 16 x 16 x 16 blocks of the recorded world. `ids` are palette indices (0 = air); the order is column by column
    /// (index = (lz * 16 + lx) * 16 + ly) so that runs of equal blocks are long.
    struct ReplayWorldSection {
        int32_t cx = 0, cz = 0; // chunk
        int16_t sy = 0;         // section index: blocks y = sy * 16 .. sy * 16 + 15
        std::array<uint16_t, 4096> ids {};
    };

    /// The blocks around the player, as far as the recorder could read them: a snapshot of the world, not a history.
    struct ReplayWorld {
        std::vector<ReplayWorldBlock> palette; // [0] is air
        std::vector<ReplayWorldSection> sections;
        [[nodiscard]] bool empty() const { return sections.empty(); }
    };

    /// A player's skin as it was in the game (version 4 recordings). Pixels are 0xAARRGGBB, width x height (64 x 64,
    /// 128 x 128 ... or the old 64 x 32 layout, which the viewer converts).
    struct ReplaySkin {
        std::wstring name;   // the player name it belongs to
        uint16_t width = 0, height = 0;
        bool slim = false;   // 3 pixel wide arms
        std::vector<uint32_t> px;
    };

    struct ReplayClip {
        std::wstring title;
        float duration = 0.f;
        std::vector<ReplayFrame> frames;
        std::vector<ReplayMarker> markers;
        std::vector<ReplayTerrainChunk> terrain;
        ReplayWorld world;
        /// The game's numeric entity type ids with their identifiers ("minecraft:pig", "myaddon:robot"), version 4.
        std::vector<std::pair<uint32_t, std::string>> entityTypes;
        /// Skins of the players that were around (and the recording player), version 4.
        std::vector<ReplaySkin> skins;
        std::wstring selfName; // the recording player's name (its skin is in `skins`)
        /// The ".ma4replay" file this clip was read from (empty for synthetic clips); a ".ma4pkt" packet recording may sit next to it.
        std::wstring sourceFile;
    };

    struct ReplayEntry {
        uint64_t id = 0;
        std::wstring title;
        std::wstring subtitle;
    };

    /// Everything the replay pages need from the host. Rebuilt every frame.
    struct ReplayHost {
        bool available = false;
        bool recording = false;
        float recordingSeconds = 0.f;
        int recordingMarkers = 0;
        std::vector<ReplayEntry> list;
        std::function<void()> toggleRecording;
        std::function<void()> addMarker;
        std::function<void(uint64_t)> remove;
        std::function<std::shared_ptr<ReplayClip>(uint64_t)> load;
        /// Writes the recording as a real Minecraft world (replayexport) on a worker thread; `openStatus` reports progress.
        std::function<void(std::shared_ptr<ReplayClip>)> openInMinecraft;
        /// "Play now": the same, then asks Ma4 Launcher to restart Minecraft straight into the world (also `openStatus`).
        std::function<void(std::shared_ptr<ReplayClip>)> playInMinecraft;
        bool openBusy = false;
        std::wstring openStatus; // empty when there is nothing to say
        bool openFailed = false;

        /// Packet replay (the recording is played inside the real game); the controls card shows while `active` or `loading`.
        struct PacketPlayback {
            bool active = false;
            bool loading = false;
            bool playing = false;
            bool follow = false;
            bool hasSelf = false;
            float time = 0.f;
            float duration = 0.f;
            float speed = 1.f;
            std::wstring name;
            std::function<void(bool)> setPlaying;
            std::function<void(float)> setSpeed;
            std::function<void(double)> seek;
            std::function<void(double)> skip;
            std::function<void(bool)> setFollow;
            std::function<void()> stop;
        } packet;
    };

} // namespace ios
