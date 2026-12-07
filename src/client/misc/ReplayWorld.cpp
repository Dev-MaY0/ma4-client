#include "pch.h"
#include "ReplayWorld.h"
#include "ReplayTerrain.h"
#include "util/Logger.h"

#include "mc/common/world/level/BlockSource.h"
#include "mc/common/world/level/block/Block.h"
#include "mc/common/world/level/block/BlockLegacy.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace {
    constexpr size_t kMaxSections = 5200; // ~42 MB of ids in memory
    constexpr size_t kMaxPalette = 4000;

    int floorDiv16(int v) {
        return v >= 0 ? v / 16 : -((-v + 15) / 16);
    }

    int64_t sectionKey(int cx, int sy, int cz) {
        return (static_cast<int64_t>(cx + (1 << 21)) << 32) | (static_cast<int64_t>(cz + (1 << 21)) << 10) | static_cast<int64_t>(sy + 64);
    }

    int64_t chunkKey(int cx, int cz) {
        return (static_cast<int64_t>(cx + (1 << 21)) << 32) | static_cast<int64_t>(cz + (1 << 21));
    }

    std::vector<std::pair<int, int>> const& offsetsByDistance() {
        static const std::vector<std::pair<int, int>> offsets = [] {
            std::vector<std::pair<int, int>> v;
            const int R = 8;
            for (int dz = -R; dz <= R; ++dz) {
                for (int dx = -R; dx <= R; ++dx) {
                    if (dx * dx + dz * dz <= R * R + R) v.emplace_back(dx, dz);
                }
            }
            std::sort(v.begin(), v.end(), [](auto const& a, auto const& b) {
                return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
            });
            return v;
        }();
        return offsets;
    }

    bool has(std::string const& n, char const* token) {
        return n.find(token) != std::string::npos;
    }

    // blocks that are really "nothing": the viewer never draws them
    bool isAirLike(std::string const& n) {
        return n == "air" || n == "cave_air" || n == "void_air" || n == "structure_void" || n == "light_block" || n == "light" || n == "barrier" ||
               n == "moving_block" || n == "bubble_column" || n == "border_block" || n == "allow" || n == "deny" || n == "invisible_bedrock" ||
               n == "unknown" || has(n, "light_block_") || has(n, "invisible") || has(n, "_air");
    }
} // namespace

void WorldRecorder::reset() {
    sections.clear();
    chunks.clear();
    palette.clear();
    byName.clear();
    byLegacy.clear();
    refreshOrder.clear();
    refreshCursor = 0;
    disabled = false;
    ios::ReplayWorldBlock air;
    air.name = "air";
    air.kind = 0;
    palette.push_back(air);
    byName["air"] = 0;
}

uint16_t WorldRecorder::paletteIndex(SDK::BlockLegacy* legacy) {
    if (!legacy) return 0;
    // Block types are re-created when a world / server is joined, so the address is only trusted together with the id hash.
    const int64_t hash = legacy->namespacedId.hash;
    auto cached = byLegacy.find(legacy);
    if (cached != byLegacy.end() && cached->second.hash == hash) return cached->second.index;

    std::string name = legacy->namespacedId.getString();
    if (name.rfind("minecraft:", 0) == 0) name.erase(0, 10);
    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

    uint16_t index;
    if (auto it = byName.find(name); it != byName.end()) {
        index = it->second;
    } else if (palette.size() >= kMaxPalette) {
        index = 0;
    } else {
        ios::ReplayWorldBlock b;
        b.name = name;
        auto cls = terrain::classifyName(name);
        std::memcpy(b.rgb, cls.rgb, 3);
        if (isAirLike(name)) {
            b.kind = 0;
        } else if (cls.kind == 2) {
            b.kind = 2;
        } else {
            b.kind = 1;
            if (cls.kind == 0) {
                // thin things (plants, torches ...) have no map colour: a rough one for when textures are missing
                if (has(name, "grass") || has(name, "fern") || has(name, "leaf") || has(name, "vine") || has(name, "bush") || has(name, "sapling") ||
                    has(name, "kelp") || has(name, "lichen") || has(name, "moss") || has(name, "sprout") || has(name, "bamboo")) {
                    b.rgb[0] = 70, b.rgb[1] = 130, b.rgb[2] = 50;
                } else if (has(name, "flower") || has(name, "tulip") || has(name, "poppy") || has(name, "dandelion") || has(name, "orchid") ||
                           has(name, "allium") || has(name, "rose") || has(name, "peony") || has(name, "lilac")) {
                    b.rgb[0] = 220, b.rgb[1] = 80, b.rgb[2] = 100;
                } else if (has(name, "torch") || has(name, "lantern") || has(name, "candle") || has(name, "fire")) {
                    b.rgb[0] = 255, b.rgb[1] = 190, b.rgb[2] = 80;
                } else {
                    b.rgb[0] = 150, b.rgb[1] = 130, b.rgb[2] = 100;
                }
            }
        }
        palette.push_back(b);
        index = static_cast<uint16_t>(palette.size() - 1);
        byName[name] = index;
    }
    if (byLegacy.size() > 4096) byLegacy.clear();
    byLegacy[legacy] = Cached { hash, index };
    return index;
}

bool WorldRecorder::scanSection(SDK::BlockSource* region, Section& s) {
    const int x0 = s.data.cx * 16, z0 = s.data.cz * 16, y0 = s.data.sy * 16;
    bool any = false;
    const SDK::BlockLegacy* lastLegacy = nullptr;
    uint16_t lastIndex = 0;
    for (int lz = 0; lz < 16; ++lz) {
        for (int lx = 0; lx < 16; ++lx) {
            uint16_t* column = &s.data.ids[static_cast<size_t>((lz * 16 + lx) * 16)];
            for (int ly = 0; ly < 16; ++ly) {
                SDK::Block* block = region->getBlock(BlockPos(x0 + lx, y0 + ly, z0 + lz));
                SDK::BlockLegacy* legacy = block ? block->legacyBlock : nullptr;
                uint16_t id;
                if (legacy == lastLegacy) {
                    id = lastIndex; // runs of the same block are common: skip the lookup
                } else {
                    id = paletteIndex(legacy);
                    lastLegacy = legacy;
                    lastIndex = id;
                }
                column[ly] = id;
                if (id != 0) any = true;
            }
        }
    }
    s.anySolid = any;
    return true;
}

bool WorldRecorder::scanSectionGuarded(SDK::BlockSource* region, Section& s) {
    // No objects with destructors in this function: it only forwards to scanSection and survives an access violation.
    __try {
        return scanSection(region, s);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        disabled = true;
        return false;
    }
}

void WorldRecorder::update(SDK::BlockSource* region, Vec3 const& playerPos, Config const& cfg) {
    if (!region || disabled) return;
    if (palette.empty()) reset();

    const auto start = std::chrono::steady_clock::now();
    const int px = static_cast<int>(std::floor(playerPos.x));
    const int py = static_cast<int>(std::floor(playerPos.y));
    const int pz = static_cast<int>(std::floor(playerPos.z));
    const int pcx = floorDiv16(px), pcz = floorDiv16(pz);
    const int yLo = std::clamp(py - cfg.blocksDown, -64, 319), yHi = std::clamp(py + cfg.blocksUp, -64, 319);
    const int syLo = floorDiv16(yLo), syHi = floorDiv16(yHi);
    const int radius = std::clamp(cfg.radiusChunks, 1, 8);
    const int budget = std::max(1, cfg.sectionBudget);
    int scannedNow = 0;
    bool timeUp = false;

    for (auto const& [dx, dz] : offsetsByDistance()) {
        if (dx * dx + dz * dz > radius * radius + radius) break; // sorted: everything after is farther
        const int cx = pcx + dx, cz = pcz + dz;
        Chunk& ch = chunks[chunkKey(cx, cz)];
        if (ch.settled || start < ch.retryAt) continue;

        bool allScanned = true;
        for (int sy = syLo; sy <= syHi; ++sy) {
            const int64_t key = sectionKey(cx, sy, cz);
            auto found = sections.find(key);
            if (found == sections.end()) {
                if (sections.size() >= kMaxSections) {
                    allScanned = false;
                    continue;
                }
                found = sections.try_emplace(key).first;
                found->second.data.cx = cx;
                found->second.data.cz = cz;
                found->second.data.sy = static_cast<int16_t>(sy);
            }
            Section& s = found->second;
            if (s.scanned) continue;
            if (timeUp || scannedNow >= budget) {
                allScanned = false;
                continue;
            }
            if (!scanSectionGuarded(region, s)) return; // faulted: disabled
            s.scanned = true;
            ++scannedNow;
            if (std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - start).count() > cfg.msBudget) timeUp = true;
        }

        if (allScanned) {
            // a chunk that is empty from top to bottom is most likely not loaded (yet): look again in a few seconds
            bool any = false;
            for (int sy = syLo; sy <= syHi; ++sy) {
                auto f = sections.find(sectionKey(cx, sy, cz));
                if (f != sections.end() && f->second.anySolid) any = true;
            }
            if (any || ch.passes >= 4) {
                ch.settled = true;
            } else {
                ++ch.passes;
                ch.retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(3 * ch.passes);
                for (int sy = syLo; sy <= syHi; ++sy) {
                    auto f = sections.find(sectionKey(cx, sy, cz));
                    if (f != sections.end()) f->second.scanned = false;
                }
            }
        }
        if (timeUp || scannedNow >= budget) break;
    }

    // nothing new to read: refresh the sections next to the player, so that building and digging shows up in the replay
    if (scannedNow == 0 && !timeUp) {
        if (refreshOrder.empty() || start - lastRefreshBuild > std::chrono::seconds(6)) {
            lastRefreshBuild = start;
            refreshOrder.clear();
            std::vector<std::pair<int, int64_t>> closeBy;
            for (auto const& [key, s] : sections) {
                if (!s.scanned || !s.anySolid) continue;
                const int ddx = s.data.cx - pcx, ddz = s.data.cz - pcz;
                const int dy = std::abs(s.data.sy * 16 + 8 - py);
                if (std::abs(ddx) > 2 || std::abs(ddz) > 2 || dy > 40) continue;
                closeBy.emplace_back(ddx * ddx + ddz * ddz + dy / 16, key);
            }
            std::sort(closeBy.begin(), closeBy.end());
            for (auto const& n : closeBy) refreshOrder.push_back(n.second);
            refreshCursor = 0;
        }
        if (!refreshOrder.empty()) {
            const int64_t key = refreshOrder[refreshCursor % refreshOrder.size()];
            ++refreshCursor;
            auto f = sections.find(key);
            if (f != sections.end()) scanSectionGuarded(region, f->second);
        }
    }
}

ios::ReplayWorld WorldRecorder::snapshot() const {
    ios::ReplayWorld w;
    w.palette = palette;
    w.sections.reserve(sections.size());
    for (auto const& [key, s] : sections) {
        if (s.scanned && s.anySolid) w.sections.push_back(s.data);
    }
    std::sort(w.sections.begin(), w.sections.end(), [](auto const& a, auto const& b) {
        if (a.cz != b.cz) return a.cz < b.cz;
        if (a.cx != b.cx) return a.cx < b.cx;
        return a.sy < b.sy;
    });
    return w;
}
