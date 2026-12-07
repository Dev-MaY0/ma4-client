#include "IosReplay3D.h"

#include <algorithm>
#include <cmath>
#include <execution>
#include <numeric>

namespace ios {

    namespace {
        constexpr float kDeg = 0.017453292519943295f;

        uint32_t pack(float r, float g, float b) {
            auto c = [](float v) { return static_cast<uint32_t>(std::clamp(v, 0.f, 255.f)); };
            return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
        }

        struct Rgb {
            float r, g, b;
        };

        Rgb lerp3(Rgb a, Rgb b, float t) {
            return { a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t };
        }
    } // namespace

    // ======================================================================================== terrain lookup
    void Terrain3D::build(std::vector<ReplayTerrainChunk> const& chunks) {
        slots_.clear();
        index_.clear();
        wCx_ = wCz_ = 0;
        if (chunks.empty()) return;

        int minCx = chunks[0].cx, maxCx = chunks[0].cx, minCz = chunks[0].cz, maxCz = chunks[0].cz;
        for (auto const& c : chunks) {
            minCx = std::min(minCx, c.cx);
            maxCx = std::max(maxCx, c.cx);
            minCz = std::min(minCz, c.cz);
            maxCz = std::max(maxCz, c.cz);
        }
        // a recording that crossed half the world must not allocate a map of the world: keep a 1024 x 1024 chunk window
        constexpr int kMaxSide = 1024;
        if (maxCx - minCx + 1 > kMaxSide) {
            minCx = (minCx + maxCx) / 2 - kMaxSide / 2;
            maxCx = minCx + kMaxSide - 1;
        }
        if (maxCz - minCz + 1 > kMaxSide) {
            minCz = (minCz + maxCz) / 2 - kMaxSide / 2;
            maxCz = minCz + kMaxSide - 1;
        }
        minCx_ = minCx;
        minCz_ = minCz;
        wCx_ = maxCx - minCx + 1;
        wCz_ = maxCz - minCz + 1;
        index_.assign(static_cast<size_t>(wCx_) * static_cast<size_t>(wCz_), -1);

        std::vector<ReplayTerrainChunk const*> source;
        slots_.reserve(chunks.size());
        for (auto const& c : chunks) {
            const int ix = c.cx - minCx_, iz = c.cz - minCz_;
            if (ix < 0 || iz < 0 || ix >= wCx_ || iz >= wCz_) continue;
            Slot s {};
            for (int i = 0; i < 256; ++i) {
                s.h[i] = c.height[static_cast<size_t>(i)];
                s.c[i] = 0;
            }
            index_[static_cast<size_t>(iz) * static_cast<size_t>(wCx_) + static_cast<size_t>(ix)] = static_cast<int32_t>(slots_.size());
            slots_.push_back(s);
            source.push_back(&c);
        }

        // hill shading: the slope towards the south-east against the north-west decides how lit a column is (the same
        // rule the 2D map uses), so both views agree
        for (size_t si = 0; si < slots_.size(); ++si) {
            ReplayTerrainChunk const& c = *source[si];
            Slot& s = slots_[si];
            for (int lz = 0; lz < 16; ++lz) {
                for (int lx = 0; lx < 16; ++lx) {
                    const size_t i = static_cast<size_t>(lz * 16 + lx);
                    const int h = s.h[i];
                    if (h == ReplayTerrainChunk::kUnknown) continue;
                    const int bx = c.cx * 16 + lx, bz = c.cz * 16 + lz;
                    const int hse = heightAt(bx + 1, bz + 1, h), hnw = heightAt(bx - 1, bz - 1, h);
                    const float shade = 1.f + std::clamp(static_cast<float>(hse - hnw), -8.f, 8.f) * 0.05f;
                    s.c[i] = pack(c.rgb[i * 3] * shade, c.rgb[i * 3 + 1] * shade, c.rgb[i * 3 + 2] * shade) & 0x00FFFFFFu;
                }
            }
        }
    }

    // ======================================================================================== rendering
    void render3D(Terrain3D const& terrain, Cam3D const& cam, Image3D& img, float maxDist, bool dark) {
        const int W = img.w, H = img.h;
        if (W < 8 || H < 8 || terrain.empty()) return;

        const float yawR = cam.yaw * kDeg;
        const float fx = -std::sin(yawR), fz = std::cos(yawR); // forward on the ground
        const float rx = -std::cos(yawR), rz = -std::sin(yawR); // to the right of it (the game turns clockwise from above)
        const float focal = (static_cast<float>(W) * 0.5f) / std::tan(cam.fovX * 0.5f * kDeg);
        const float horizon = static_cast<float>(H) * cam.py + std::tan(cam.pitch * kDeg) * focal;
        const float centerX = static_cast<float>(W) * cam.px;

        // ---- sky (and the colour distant terrain fades into)
        const Rgb top = dark ? Rgb { 14.f, 22.f, 48.f } : Rgb { 92.f, 150.f, 226.f };
        const Rgb low = dark ? Rgb { 58.f, 84.f, 128.f } : Rgb { 196.f, 224.f, 250.f };
        for (int y = 0; y < H; ++y) {
            const float t = std::clamp((static_cast<float>(y) - (horizon - static_cast<float>(H) * 0.95f)) / (static_cast<float>(H) * 0.95f), 0.f, 1.f);
            const Rgb c = lerp3(top, low, t * t * (3.f - 2.f * t));
            const uint32_t px = pack(c.r, c.g, c.b);
            std::fill_n(img.px.begin() + static_cast<std::ptrdiff_t>(y) * W, W, px);
        }
        std::fill(img.depth.begin(), img.depth.end(), 1.0e9f);
        const Rgb fog = low;
        const float fogStart = maxDist * 0.40f;

        // ---- terrain: one ray per screen column, marched from the camera outwards (the "voxel space" technique): a
        // sample is drawn only where it rises above everything nearer, so each pixel is written about once
        std::vector<int> columns(static_cast<size_t>(W));
        std::iota(columns.begin(), columns.end(), 0);
        std::for_each(std::execution::par, columns.begin(), columns.end(), [&](int x) {
            const float sx = (static_cast<float>(x) + 0.5f - centerX) / focal;
            const float dx = fx + rx * sx, dz = fz + rz * sx;
            int yBuf = H; // everything from here down is already covered by nearer terrain
            float lastH = cam.y - 1000.f;
            for (float z = 0.6f; z < maxDist && yBuf > 0; z += 0.45f + z * 0.0065f) {
                int h;
                uint32_t rgb;
                const int bx = static_cast<int>(std::floor(cam.x + dx * z)), bz = static_cast<int>(std::floor(cam.z + dz * z));
                if (!terrain.sample(bx, bz, h, rgb)) continue;

                const float yTopF = horizon - (static_cast<float>(h) - cam.y) * focal / z;
                const int yTop = std::max(0, static_cast<int>(std::floor(yTopF)));
                const float risen = static_cast<float>(h) - lastH;
                lastH = static_cast<float>(h);
                if (yTop >= yBuf) continue;

                // a column that rises in front of the previous one shows its side: darker, like a block face
                const float side = risen > 1.5f ? 0.78f : 1.f;
                float f = std::clamp((z - fogStart) / (maxDist - fogStart), 0.f, 1.f);
                f *= f;
                const Rgb base { static_cast<float>((rgb >> 16) & 255u) * side, static_cast<float>((rgb >> 8) & 255u) * side,
                                 static_cast<float>(rgb & 255u) * side };
                const Rgb c = lerp3(base, fog, f);
                const uint32_t px = pack(c.r, c.g, c.b);
                for (int y = yTop; y < yBuf; ++y) {
                    img.px[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = px;
                    img.depth[static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)] = z;
                }
                yBuf = yTop;
            }
        });
    }

    Proj3D project3D(Cam3D const& cam, int w, int h, float wx, float wy, float wz) {
        Proj3D p;
        const float yawR = cam.yaw * kDeg;
        const float fx = -std::sin(yawR), fz = std::cos(yawR);
        const float rx = -std::cos(yawR), rz = -std::sin(yawR);
        const float vx = wx - cam.x, vy = wy - cam.y, vz = wz - cam.z;
        const float zf = vx * fx + vz * fz;
        if (zf < 0.25f) return p;
        const float focal = (static_cast<float>(w) * 0.5f) / std::tan(cam.fovX * 0.5f * kDeg);
        p.x = static_cast<float>(w) * cam.px + (vx * rx + vz * rz) / zf * focal;
        p.y = static_cast<float>(h) * cam.py + std::tan(cam.pitch * kDeg) * focal - vy / zf * focal;
        p.depth = zf;
        p.ok = true;
        return p;
    }

} // namespace ios
