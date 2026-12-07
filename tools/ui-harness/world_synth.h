#pragma once
// A made-up recorded world for the UI harness: rolling terrain with a lake, trees, a house, flowers, a fence and a few
// block kinds the game's tables do not know (to exercise the colour fallback). Header only.

#include "client/screen/ios/IosReplay.h"

#include <cmath>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <tuple>
#include <vector>

namespace synth {

    inline float hash2(int x, int z) {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(z) * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return static_cast<float>((h ^ (h >> 16)) & 0xFFFFu) / 65535.f;
    }

    inline int terrainHeight(int x, int z) {
        const float fx = static_cast<float>(x), fz = static_cast<float>(z);
        float h = 62.f + 5.f * std::sin(fx * 0.065f) * std::cos(fz * 0.05f) + 3.f * std::sin((fx + fz) * 0.11f) + 2.f * hash2(x >> 1, z >> 1);
        // a lake around (-30, 20)
        const float dl = std::sqrt((fx + 30.f) * (fx + 30.f) + (fz - 20.f) * (fz - 20.f));
        if (dl < 22.f) h -= (22.f - dl) * 0.55f;
        // flat ground for the house
        const float dh = std::sqrt((fx - 14.f) * (fx - 14.f) + (fz + 8.f) * (fz + 8.f));
        if (dh < 11.f) h = 63.f + (h - 63.f) * (dh / 11.f) * (dh / 11.f);
        return static_cast<int>(std::floor(h));
    }

    struct Builder {
        ios::ReplayWorld world;
        std::map<std::string, uint16_t> ids;
        std::map<std::tuple<int, int, int>, size_t> secIndex;

        Builder() { add("air", 0, 0, 0, 0); }

        uint16_t add(std::string const& name, int r, int g, int b, int kind) {
            auto it = ids.find(name);
            if (it != ids.end()) return it->second;
            ios::ReplayWorldBlock blk;
            blk.name = name;
            blk.rgb[0] = static_cast<uint8_t>(r);
            blk.rgb[1] = static_cast<uint8_t>(g);
            blk.rgb[2] = static_cast<uint8_t>(b);
            blk.kind = static_cast<uint8_t>(kind);
            world.palette.push_back(blk);
            const auto id = static_cast<uint16_t>(world.palette.size() - 1);
            ids[name] = id;
            return id;
        }

        void set(int x, int y, int z, uint16_t id) {
            const int cx = x >> 4, cz = z >> 4, sy = y >> 4;
            auto key = std::make_tuple(cx, sy, cz);
            auto it = secIndex.find(key);
            if (it == secIndex.end()) {
                ios::ReplayWorldSection s;
                s.cx = cx;
                s.cz = cz;
                s.sy = static_cast<int16_t>(sy);
                world.sections.push_back(s);
                it = secIndex.emplace(key, world.sections.size() - 1).first;
            }
            world.sections[it->second].ids[static_cast<size_t>(((((z & 15) << 4) | (x & 15)) << 4) | (y & 15))] = id;
        }
    };

    inline std::shared_ptr<ios::ReplayWorld> makeWorld(int radiusChunks = 5) {
        Builder b;
        const uint16_t grass = b.add("grass_block", 98, 142, 60, 1), dirt = b.add("dirt", 134, 96, 67, 1), stone = b.add("stone", 125, 125, 125, 1),
                       water = b.add("water", 52, 96, 180, 2), sand = b.add("sand", 219, 207, 163, 1), log = b.add("oak_log", 109, 85, 50, 1),
                       leaves = b.add("oak_leaves", 52, 110, 30, 1), planks = b.add("oak_planks", 162, 130, 78, 1), glass = b.add("glass", 200, 225, 235, 1),
                       cobble = b.add("cobblestone", 122, 122, 122, 1), slab = b.add("oak_slab", 162, 130, 78, 1), fence = b.add("oak_fence", 162, 130, 78, 1),
                       tallgrass = b.add("short_grass", 90, 140, 55, 1), dandelion = b.add("dandelion", 240, 220, 60, 1), poppy = b.add("poppy", 200, 40, 40, 1),
                       torch = b.add("torch", 255, 200, 90, 1), deepslate = b.add("deepslate", 80, 80, 86, 1), tuff = b.add("tuff", 108, 109, 102, 1),
                       copper = b.add("copper_block", 192, 107, 79, 1), blue = b.add("blue_stained_glass", 60, 80, 200, 1),
                       neon = b.add("hive:neon_block", 255, 60, 220, 1), bricks = b.add("stone_bricks", 120, 120, 120, 1), table = b.add("crafting_table", 150, 110, 60, 1),
                       snow = b.add("snow_layer", 245, 250, 250, 1), ice = b.add("ice", 160, 190, 240, 1), shelf = b.add("bookshelf", 140, 100, 60, 1),
                       lava = b.add("lava", 230, 100, 20, 2), spruceLeaves = b.add("spruce_leaves", 40, 90, 50, 1), spruceLog = b.add("spruce_log", 60, 45, 25, 1),
                       carpet = b.add("red_carpet", 160, 40, 40, 1), pane = b.add("glass_pane", 200, 225, 235, 1), cactus = b.add("cactus", 40, 130, 50, 1),
                       coal = b.add("coal_ore", 100, 100, 100, 1), bedrock = b.add("bedrock", 70, 70, 70, 1);

        const int R = radiusChunks * 16;
        for (int x = -R; x < R; ++x) {
            for (int z = -R; z < R; ++z) {
                const int h = terrainHeight(x, z);
                for (int y = 32; y <= std::max(h, 58); ++y) {
                    uint16_t id = 0;
                    if (y > h) id = water;                                   // lake / sea up to 58
                    else if (y == h) id = h <= 59 ? sand : grass;
                    else if (y > h - 4) id = h <= 59 ? sand : dirt;
                    else if (y < 40) id = hash2(x, y * 7 + z) > 0.97f ? coal : deepslate;
                    else id = hash2(x * 3, z + y) > 0.985f ? coal : (hash2(x, z * 5 + y) > 0.9f ? tuff : stone);
                    if (y == 32) id = bedrock;
                    if (y == h && y > 58 && h > 70) id = snow;
                    b.set(x, y, z, id);
                }
                const int top = std::max(h, 58) + 1;
                if (h > 59 && hash2(x * 7, z * 13) < 0.22f) b.set(x, top, z, tallgrass);
                else if (h > 59 && hash2(x * 11, z * 3) < 0.03f) b.set(x, top, z, hash2(x, z) > 0.5f ? dandelion : poppy);
                if (h <= 59 && h > 57 && hash2(x * 5, z * 17) < 0.02f) b.set(x, top, z, cactus);
            }
        }
        // trees
        for (int t = 0; t < 70; ++t) {
            const int tx = static_cast<int>((hash2(t, 1) - 0.5f) * 2.f * (R - 6)), tz = static_cast<int>((hash2(t, 2) - 0.5f) * 2.f * (R - 6));
            const int h = terrainHeight(tx, tz);
            if (h <= 60 || (tx - 14) * (tx - 14) + (tz + 8) * (tz + 8) < 200) continue;
            const bool spruce = t % 3 == 0;
            const int height = 4 + static_cast<int>(hash2(t, 3) * 3.f);
            for (int y = 1; y <= height; ++y) b.set(tx, h + y, tz, spruce ? spruceLog : log);
            for (int dy = height - 2; dy <= height + 2; ++dy) {
                const int rad = spruce ? std::max(0, (height + 3 - dy) / 2) : (dy > height ? 1 : 2);
                for (int dx = -rad; dx <= rad; ++dx) {
                    for (int dz = -rad; dz <= rad; ++dz) {
                        if (std::abs(dx) == rad && std::abs(dz) == rad && hash2(dx + tx, dz + tz + dy) > 0.5f) continue;
                        if (dx == 0 && dz == 0 && dy <= height) continue;
                        b.set(tx + dx, h + dy, tz + dz, spruce ? spruceLeaves : leaves);
                    }
                }
            }
        }
        // a house at (14, -8)
        {
            const int hx = 8, hz = -14, w = 12, d = 12, h0 = 63;
            for (int x = 0; x < w; ++x) {
                for (int z = 0; z < d; ++z) {
                    for (int y = 0; y < 6; ++y) {
                        const bool edge = x == 0 || z == 0 || x == w - 1 || z == d - 1;
                        uint16_t id = 0;
                        if (y == 0) id = cobble;
                        else if (edge) {
                            id = (y == 1 || y == 5) ? planks : planks;
                            const bool corner = (x == 0 || x == w - 1) && (z == 0 || z == d - 1);
                            if (corner) id = log;
                            else if (y == 2 || y == 3) {
                                if (z == 0 && x == 5) id = 0;                   // door opening
                                else if ((x % 4 == 2 || z % 4 == 2) && !(z == 0 && x == 5)) id = (x + z) % 8 < 4 ? glass : blue;
                            }
                        }
                        b.set(hx + x, h0 + y, hz + z, id);
                    }
                    b.set(hx + x, h0 + 6, hz + z, slab); // flat roof of slabs
                    if (x > 2 && x < 8 && z > 2 && z < 8) b.set(hx + x, h0 + 1, hz + z, carpet);
                }
            }
            b.set(hx + 3, h0 + 1, hz + 9, table);
            b.set(hx + 9, h0 + 1, hz + 9, shelf);
            b.set(hx + 9, h0 + 2, hz + 9, shelf);
            b.set(hx + 1, h0 + 2, hz + 1, torch);
            b.set(hx + 10, h0 + 2, hz + 10, torch);
            // a neon sign made of an add-on block, a copper block and a bricks wall
            for (int i = 0; i < 5; ++i) b.set(hx - 2, h0 + 1 + i, hz + 3, neon);
            b.set(hx - 2, h0 + 1, hz + 7, copper);
            for (int i = 0; i < 12; ++i) b.set(hx + i, h0 + 1, hz - 3, bricks);
            // a fence in front
            for (int i = 0; i < 14; ++i) b.set(hx - 1 + i, h0 + 1, hz - 6, fence);
            for (int i = 0; i < 6; ++i) b.set(hx + 12, h0 + 1 + i % 2, hz + 2 + i, pane);
        }
        // an ice patch and a lava pool
        for (int x = -4; x < 4; ++x) {
            for (int z = -4; z < 4; ++z) {
                b.set(-40 + x, terrainHeight(-40 + x, 20 + z) + 1, 20 + z, ice);
            }
        }
        for (int x = 0; x < 4; ++x) {
            for (int z = 0; z < 4; ++z) {
                const int px = 30 + x, pz = 30 + z, h = terrainHeight(px, pz);
                b.set(px, h, pz, lava);
            }
        }
        (void)snow;
        return std::make_shared<ios::ReplayWorld>(std::move(b.world));
    }

    // ---- original test skins (64 x 64 layout). They are made up for the harness: two colour schemes, a mark on the character's
    // right cheek, a red cuff on the right arm and a blue one on the left, so that a mirrored model is easy to spot.
    struct SkinCanvas {
        std::vector<uint32_t> px = std::vector<uint32_t>(64 * 64, 0u);
        void rect(int x, int y, int w, int h, uint32_t c) {
            for (int j = 0; j < h; ++j) {
                for (int i = 0; i < w; ++i) {
                    if (x + i >= 0 && x + i < 64 && y + j >= 0 && y + j < 64) px[static_cast<size_t>(y + j) * 64u + static_cast<size_t>(x + i)] = c;
                }
            }
        }
        // the six faces of a box of w x h x d pixels whose texture starts at (u, v)
        void box(int u, int v, int w, int h, int d, uint32_t top, uint32_t bottom, uint32_t right, uint32_t front, uint32_t left, uint32_t back) {
            rect(u + d, v, w, d, top);
            rect(u + d + w, v, w, d, bottom);
            rect(u, v + d, d, h, right);
            rect(u + d, v + d, w, h, front);
            rect(u + d + w, v + d, d, h, left);
            rect(u + 2 * d + w, v + d, w, h, back);
        }
    };

    inline ios::ReplaySkin makeSkin(int variant, bool slim, std::wstring const& name) {
        const uint32_t skin = variant == 0 ? 0xFFE0B48Au : 0xFFB9855Cu;
        const uint32_t hair = variant == 0 ? 0xFF3A2A20u : 0xFFD8B24Cu;
        const uint32_t shirt = variant == 0 ? 0xFF2E8B8Bu : 0xFF8E3B8Eu;
        const uint32_t trousers = variant == 0 ? 0xFF39415Cu : 0xFF55633Au;
        const uint32_t shoes = 0xFF4A4A52u;
        const uint32_t red = 0xFFD43A32u, blue = 0xFF3A62D4u, white = 0xFFF2F2F2u, dark = 0xFF1B1B2Au, band = 0xFFF2A431u;
        SkinCanvas c;
        const int arm = slim ? 3 : 4;
        // head (0,0): hair on top / back / the sides above the ears, skin elsewhere
        c.box(0, 0, 8, 8, 8, hair, skin, skin, skin, skin, hair);
        c.rect(0, 8, 8, 3, hair);   // right side, upper rows
        c.rect(16, 8, 8, 3, hair);  // left side, upper rows
        c.rect(8, 8, 8, 2, hair);   // fringe
        c.rect(9, 12, 2, 1, white); // eyes (the character's right eye is at the left of the picture)
        c.rect(13, 12, 2, 1, white);
        c.rect(10, 12, 1, 1, dark);
        c.rect(14, 12, 1, 1, dark);
        c.rect(11, 15, 2, 1, 0xFF8C4A3Cu); // mouth
        c.rect(9, 14, 2, 1, red);           // a mark on the right cheek
        // body (16,16): shirt with a white chest stripe, belt line
        c.box(16, 16, 8, 12, 4, shirt, trousers, shirt, shirt, shirt, shirt);
        c.rect(20, 22, 8, 1, white);
        c.rect(20, 27, 8, 1, 0xFF70491Fu);
        // right arm (40,16): red cuff at the hand end; left arm (32,48): blue cuff
        c.box(40, 16, arm, 12, 4, shirt, skin, shirt, shirt, shirt, shirt);
        c.rect(40, 16 + 4 + 9, 4 + arm + 4 + arm, 3, red);
        c.rect(40 + 4, 16 + 4 + 11, arm, 1, skin);
        c.box(32, 48, arm, 12, 4, shirt, skin, shirt, shirt, shirt, shirt);
        c.rect(32, 48 + 4 + 9, 4 + arm + 4 + arm, 3, blue);
        // legs: right (0,16), left (16,48)
        c.box(0, 16, 4, 12, 4, trousers, shoes, trousers, trousers, trousers, trousers);
        c.rect(0, 16 + 4 + 10, 16, 2, shoes);
        c.box(16, 48, 4, 12, 4, trousers, shoes, trousers, trousers, trousers, trousers);
        c.rect(16, 48 + 4 + 10, 16, 2, shoes);
        // second layer: a head band, a jacket hem, sleeve cuffs (everything else stays transparent)
        c.rect(32 + 0, 8 + 1, 32, 2, band); // all four sides of the hat layer, rows 1..2 (above the eyes)
        c.rect(32 + 8, 0, 8, 8, 0x00000000u);
        c.rect(32 + 16, 0, 8, 8, 0x00000000u);
        c.rect(16, 32 + 4 + 10, 24, 2, 0xFF1F5C5Cu);
        c.rect(40, 32 + 4 + 8, 16, 1, 0xFFE8E8E8u);
        c.rect(48, 48 + 4 + 8, 16, 1, 0xFFE8E8E8u);

        ios::ReplaySkin out;
        out.name = name;
        out.width = 64;
        out.height = 64;
        out.slim = slim;
        out.px = std::move(c.px);
        return out;
    }

} // namespace synth
