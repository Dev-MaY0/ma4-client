#pragma once
// World recorder for the replay: the blocks around the player, read 16 x 16 x 16 blocks (one "section") at a time,
// nearest first, a couple of sections per game tick. The sections become the replay viewer's "World" view (every block
// with the game's texture). It is a snapshot of the world - sections near the player are read again every few seconds so
// that builds and broken blocks show up, but there is no per-tick block history.
//
// Read-only: it only asks the game's BlockSource which block is where (like the terrain map sampler). Access violations
// are caught and switch the recorder off instead of crashing the game.

#include "client/screen/ios/IosReplay.h"
#include "util/LMath.h"

#include <chrono>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace SDK {
    class BlockSource;
    class BlockLegacy;
} // namespace SDK

class WorldRecorder {
public:
    struct Config {
        int radiusChunks = 5;    // chunks around the player that are recorded (1..8)
        int blocksDown = 32;     // how far below the player the world is recorded
        int blocksUp = 48;       // ... and above
        float msBudget = 1.5f;   // most time spent on reading blocks in one tick
        int sectionBudget = 3;   // most sections read in one tick
    };

    void reset();
    /// Reads a few sections around `playerPos`. Call once per game tick.
    void update(SDK::BlockSource* region, Vec3 const& playerPos, Config const& cfg);
    /// The recorded world (palette + non-empty sections).
    [[nodiscard]] ios::ReplayWorld snapshot() const;

    [[nodiscard]] size_t sectionCount() const { return sections.size(); }
    [[nodiscard]] bool isDisabled() const { return disabled; }

private:
    struct Section {
        ios::ReplayWorldSection data;
        bool scanned = false;
        bool anySolid = false;
    };
    struct Chunk {
        int passes = 0; // how often every section of the chunk was read while the whole chunk looked empty
        std::chrono::steady_clock::time_point retryAt {};
        bool settled = false;
    };

    uint16_t paletteIndex(SDK::BlockLegacy* legacy);
    bool scanSection(SDK::BlockSource* region, Section& s);
    bool scanSectionGuarded(SDK::BlockSource* region, Section& s);

    std::unordered_map<int64_t, Section> sections; // key: (cx, sy, cz)
    std::unordered_map<int64_t, Chunk> chunks;     // key: (cx, cz)
    std::vector<ios::ReplayWorldBlock> palette;
    std::unordered_map<std::string, uint16_t> byName;
    struct Cached {
        int64_t hash = 0;
        uint16_t index = 0;
    };
    std::unordered_map<const void*, Cached> byLegacy;
    bool disabled = false;
    size_t refreshCursor = 0;
    std::vector<int64_t> refreshOrder;
    std::chrono::steady_clock::time_point lastRefreshBuild {};
};
