#pragma once
// 3D view of a recording, drawn from the data the recorder already stores: the surface of the world around the player
// (top block colour + height of every column) is rendered as a perspective height field - blocky terrain, fog, sky - and
// the players / mobs / path are projected on top of it. It is a stylised map, not the game's renderer: only the surface
// that was recorded exists, no caves, no buildings' undersides, no block models.
//
// Game independent (no Direct2D): it fills a pixel buffer, the viewer page turns that into a bitmap.

#include "IosReplay.h"

#include <cstdint>
#include <vector>

namespace ios {

    /// The recorded chunks as a lookup that is cheap to sample thousands of times per frame.
    class Terrain3D {
    public:
        void build(std::vector<ReplayTerrainChunk> const& chunks);
        [[nodiscard]] bool empty() const { return slots_.empty(); }

        /// Height + lit colour (0x00RRGGBB) of the column at block (bx, bz); false if it was never recorded.
        [[nodiscard]] bool sample(int bx, int bz, int& height, uint32_t& rgb) const {
            const int ix = (bx >> 4) - minCx_, iz = (bz >> 4) - minCz_;
            if (ix < 0 || iz < 0 || ix >= wCx_ || iz >= wCz_) return false;
            const int32_t slot = index_[static_cast<size_t>(iz) * static_cast<size_t>(wCx_) + static_cast<size_t>(ix)];
            if (slot < 0) return false;
            const size_t local = static_cast<size_t>(((bz & 15) << 4) | (bx & 15));
            const Slot& s = slots_[static_cast<size_t>(slot)];
            const int16_t h = s.h[local];
            if (h == ReplayTerrainChunk::kUnknown) return false;
            height = h;
            rgb = s.c[local];
            return true;
        }

        /// Surface height at a block, or `fallback` when unknown.
        [[nodiscard]] int heightAt(int bx, int bz, int fallback) const {
            int h;
            uint32_t c;
            return sample(bx, bz, h, c) ? h : fallback;
        }

    private:
        struct Slot {
            int16_t h[256];
            uint32_t c[256];
        };
        int minCx_ = 0, minCz_ = 0, wCx_ = 0, wCz_ = 0;
        std::vector<int32_t> index_;
        std::vector<Slot> slots_;
    };

    struct Cam3D {
        float x = 0.f, y = 0.f, z = 0.f;
        float yaw = 0.f;    // degrees, the game's convention: 0 looks along +Z, 90 along -X
        float pitch = 0.f;  // degrees, positive looks up
        float fovX = 70.f;  // horizontal field of view, degrees
        float px = 0.5f;    // principal point as a fraction of the image (where the camera "looks")
        float py = 0.5f;
    };

    struct Image3D {
        int w = 0, h = 0;
        std::vector<uint32_t> px;    // 0xAARRGGBB
        std::vector<float> depth;    // distance along the view axis of what each pixel shows (1e9 = sky)
        void resize(int width, int height) {
            if (w == width && h == height) return;
            w = width;
            h = height;
            px.assign(static_cast<size_t>(w) * static_cast<size_t>(h), 0xFF000000u);
            depth.assign(px.size(), 1.0e9f);
        }
    };

    /// Renders the terrain into `img` (resize it first). `maxDist` in blocks; `dark` picks the sky.
    void render3D(Terrain3D const& terrain, Cam3D const& cam, Image3D& img, float maxDist, bool dark);

    struct Proj3D {
        float x = 0.f, y = 0.f; // pixel in the image
        float depth = 0.f;      // distance along the view axis
        bool ok = false;        // in front of the camera
    };
    /// Where a world position lands in an image of w x h pixels rendered with `cam`.
    Proj3D project3D(Cam3D const& cam, int w, int h, float wx, float wy, float wz);

} // namespace ios
