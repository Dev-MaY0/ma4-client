#include "IosReplayWorld.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <execution>
#include <limits>
#include <numeric>

namespace ios {

    namespace {
        constexpr float kDeg = 0.017453292519943295f;
        constexpr float kInf = std::numeric_limits<float>::infinity();

        struct Basis {
            float fx, fy, fz;    // forward
            float rx, rz;        // right (no y part)
            float ux, uy, uz;    // up
            float focal, cx, cy; // pixels, principal point
        };

        Basis basisFor(Cam3D const& cam, int w, int h) {
            const float yr = cam.yaw * kDeg, pr = cam.pitch * kDeg;
            const float sy = std::sin(yr), cy = std::cos(yr), sp = std::sin(pr), cp = std::cos(pr);
            Basis b {};
            b.fx = -sy * cp;
            b.fy = sp;
            b.fz = cy * cp;
            b.rx = -cy;
            b.rz = -sy;
            // up = right x forward
            b.ux = sy * sp;
            b.uy = cp;
            b.uz = -cy * sp;
            b.focal = (static_cast<float>(w) * 0.5f) / std::tan(cam.fovX * 0.5f * kDeg);
            b.cx = static_cast<float>(w) * cam.px;
            b.cy = static_cast<float>(h) * cam.py;
            return b;
        }

        inline float clamp01(float v) { return v < 0.f ? 0.f : (v > 1.f ? 1.f : v); }
        inline float fract(float v) { return v - std::floor(v); }

        inline uint32_t hash3(int x, int y, int z, int w = 0) {
            uint32_t h = static_cast<uint32_t>(x) * 73856093u ^ static_cast<uint32_t>(y) * 19349663u ^ static_cast<uint32_t>(z) * 83492791u ^
                         static_cast<uint32_t>(w) * 2654435761u;
            h ^= h >> 13;
            h *= 0x5bd1e995u;
            h ^= h >> 15;
            return h;
        }

        // face index: up 0, down 1, north (-z) 2, south (+z) 3, west (-x) 4, east (+x) 5
        inline int faceIndex(int axis, int normalSign) {
            if (axis == 1) return normalSign > 0 ? 0 : 1;
            if (axis == 2) return normalSign > 0 ? 3 : 2;
            return normalSign > 0 ? 5 : 4;
        }
        constexpr float kFaceShade[6] = { 1.0f, 0.5f, 0.8f, 0.8f, 0.62f, 0.62f };

        struct Box {
            float x0, y0, z0, x1, y1, z1;
        };
        constexpr Box kBoxSlab { 0.f, 0.f, 0.f, 1.f, 0.5f, 1.f };
        constexpr Box kBoxFlat { 0.f, 0.f, 0.f, 1.f, 0.125f, 1.f };
        constexpr Box kBoxPost { 0.4375f, 0.f, 0.4375f, 0.5625f, 1.f, 0.5625f };
        constexpr Box kBoxWall { 0.25f, 0.f, 0.25f, 0.75f, 1.f, 0.75f };
        constexpr Box kBoxTorch { 0.4375f, 0.f, 0.4375f, 0.5625f, 0.625f, 0.5625f };
        constexpr Box kBoxCactus { 0.0625f, 0.f, 0.0625f, 0.9375f, 1.f, 0.9375f };

        bool hitBox(const float o[3], const float d[3], const float inv[3], const float bmin[3], const float bmax[3], float& tEnter, int& axis) {
            float t0 = -kInf, t1 = kInf;
            int ax = -1;
            for (int a = 0; a < 3; ++a) {
                if (d[a] == 0.f) {
                    if (o[a] < bmin[a] || o[a] > bmax[a]) return false;
                    continue;
                }
                float ta = (bmin[a] - o[a]) * inv[a], tb = (bmax[a] - o[a]) * inv[a];
                if (ta > tb) std::swap(ta, tb);
                if (ta > t0) {
                    t0 = ta;
                    ax = a;
                }
                if (tb < t1) t1 = tb;
                if (t0 > t1) return false;
            }
            if (ax < 0 || t0 < 0.f) return false;
            tEnter = t0;
            axis = ax;
            return true;
        }
    } // namespace

    uint32_t worldEntityColor(uint32_t seed, bool player) {
        uint32_t h = seed * 2654435761u;
        h ^= h >> 15;
        h *= 0x2c1b3c6du;
        h ^= h >> 12;
        const float hue = static_cast<float>(h & 1023u) / 1023.f * 6.f;
        const float s = player ? 0.55f : 0.32f, v = player ? 0.78f : 0.62f;
        const int i = static_cast<int>(hue);
        const float f = hue - static_cast<float>(i);
        const float p = v * (1.f - s), q = v * (1.f - s * f), t = v * (1.f - s * (1.f - f));
        float r = v, g = t, b = p;
        switch (i % 6) {
        case 0: r = v; g = t; b = p; break;
        case 1: r = q; g = v; b = p; break;
        case 2: r = p; g = v; b = t; break;
        case 3: r = p; g = q; b = v; break;
        case 4: r = t; g = p; b = v; break;
        default: r = v; g = p; b = q; break;
        }
        auto c = [](float x) { return static_cast<uint32_t>(std::clamp(x * 255.f, 0.f, 255.f)); };
        return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
    }

    WorldProj projectWorld(Cam3D const& cam, int w, int h, float wx, float wy, float wz) {
        WorldProj p;
        const Basis b = basisFor(cam, w, h);
        const float vx = wx - cam.x, vy = wy - cam.y, vz = wz - cam.z;
        const float zf = vx * b.fx + vy * b.fy + vz * b.fz;
        if (zf < 0.2f) return p;
        p.x = b.cx + (vx * b.rx + vz * b.rz) / zf * b.focal;
        p.y = b.cy - (vx * b.ux + vy * b.uy + vz * b.uz) / zf * b.focal;
        p.depth = zf;
        p.ok = true;
        return p;
    }

    // ======================================================================================== scene
    void WorldScene::build(ReplayWorld const& world) {
        secs_.clear();
        grid_.clear();
        colTop_.clear();
        gx_ = gy_ = gz_ = 0;
        palette_ = world.palette;
        if (palette_.empty()) palette_.push_back(ReplayWorldBlock { "air", { 0, 0, 0 }, 0 });
        flatMats_.resize(palette_.size());
        solid_.assign(palette_.size(), 0);
        blocksLight_.assign(palette_.size(), 0);
        for (size_t i = 0; i < palette_.size(); ++i) {
            flatMats_[i] = i == 0 ? WMaterial { WShape::None } : classifyWorldBlock(palette_[i]);
            auto const& m = flatMats_[i];
            const bool s = m.shape == WShape::Full || m.shape == WShape::Cactus || m.shape == WShape::Slab || m.shape == WShape::Wall;
            solid_[i] = s ? 1 : 0;
            blocksLight_[i] = (m.shape == WShape::Full && (m.cls == WClass::Opaque || m.cls == WClass::Cutout || m.cls == WClass::Emissive)) ? 1 : 0;
        }

        if (world.sections.empty()) {
            setMaterials(set_);
            return;
        }
        int minSx = INT32_MAX, minSy = INT32_MAX, minSz = INT32_MAX, maxSx = INT32_MIN, maxSy = INT32_MIN, maxSz = INT32_MIN;
        for (auto const& s : world.sections) {
            minSx = std::min(minSx, s.cx);
            maxSx = std::max(maxSx, s.cx);
            minSz = std::min(minSz, s.cz);
            maxSz = std::max(maxSz, s.cz);
            minSy = std::min<int>(minSy, s.sy);
            maxSy = std::max<int>(maxSy, s.sy);
        }
        // a recording that crossed half the world must not allocate a grid of the world
        constexpr int kMaxSide = 192;
        if (maxSx - minSx + 1 > kMaxSide) {
            minSx = (minSx + maxSx) / 2 - kMaxSide / 2;
            maxSx = minSx + kMaxSide - 1;
        }
        if (maxSz - minSz + 1 > kMaxSide) {
            minSz = (minSz + maxSz) / 2 - kMaxSide / 2;
            maxSz = minSz + kMaxSide - 1;
        }
        minSx_ = minSx;
        minSy_ = minSy;
        minSz_ = minSz;
        gx_ = maxSx - minSx + 1;
        gy_ = maxSy - minSy + 1;
        gz_ = maxSz - minSz + 1;
        grid_.assign(static_cast<size_t>(gx_) * static_cast<size_t>(gy_) * static_cast<size_t>(gz_), -1);
        colTop_.assign(static_cast<size_t>(gx_) * static_cast<size_t>(gz_) * 256u, kNoTop);

        secs_.reserve(world.sections.size());
        for (auto const& s : world.sections) {
            const int ix = s.cx - minSx_, iy = s.sy - minSy_, iz = s.cz - minSz_;
            if (ix < 0 || iy < 0 || iz < 0 || ix >= gx_ || iy >= gy_ || iz >= gz_) continue;
            Sec sec;
            sec.cx = s.cx;
            sec.cz = s.cz;
            sec.sy = s.sy;
            const uint16_t limit = static_cast<uint16_t>(palette_.size());
            bool any = false;
            for (size_t i = 0; i < 4096; ++i) {
                uint16_t id = s.ids[i];
                if (id >= limit) id = 0;
                sec.ids[i] = id;
                if (id != 0 && flatMats_[id].shape != WShape::None) any = true;
            }
            sec.allAir = !any;
            // light: highest light-blocking block of every column
            if (any) {
                int16_t* top = &colTop_[(static_cast<size_t>(iz) * static_cast<size_t>(gx_) + static_cast<size_t>(ix)) * 256u];
                for (int col = 0; col < 256; ++col) {
                    for (int ly = 15; ly >= 0; --ly) {
                        if (blocksLight_[sec.ids[static_cast<size_t>(col * 16 + ly)]]) {
                            const int16_t y = static_cast<int16_t>(s.sy * 16 + ly);
                            if (y > top[col]) top[col] = y;
                            break;
                        }
                    }
                }
            }
            grid_[(static_cast<size_t>(iy) * static_cast<size_t>(gz_) + static_cast<size_t>(iz)) * static_cast<size_t>(gx_) + static_cast<size_t>(ix)] =
                static_cast<int32_t>(secs_.size());
            secs_.push_back(std::move(sec));
        }
        setMaterials(set_);
    }

    void WorldScene::setMaterials(std::shared_ptr<MaterialSet const> set) {
        set_ = std::move(set);
        const bool use = set_ && set_->done.load(std::memory_order_acquire) && set_->mats.size() == palette_.size();
        textured_ = use && set_->resolved > 0;
        mats_.assign(palette_.size(), RMat {});
        for (size_t i = 0; i < palette_.size(); ++i) {
            WMaterial const& wm = use ? set_->mats[i] : flatMats_[i];
            RMat& r = mats_[i];
            r.shape = static_cast<uint8_t>(wm.shape);
            r.cls = static_cast<uint8_t>(wm.cls);
            r.alpha = wm.alpha;
            r.flat = wm.flat;
            for (int f = 0; f < 6; ++f) {
                int32_t t = use ? wm.tex[static_cast<size_t>(f)] : -1;
                if (t >= static_cast<int32_t>(set_ && use ? set_->textures.size() : 0)) t = -1;
                r.tex[f] = t;
                if (t >= 0) {
                    const uint32_t a = set_->textures[static_cast<size_t>(t)].avg;
                    // cut-outs keep their far colour solid (plants / leaves would vanish with their holes averaged in)
                    r.avg[f] = wm.cls == WClass::Translucent ? a : (a | 0xFF000000u);
                } else {
                    r.avg[f] = wm.flat;
                }
            }
        }
    }

    int WorldScene::surfaceAt(int x, int z, int fallback) const {
        const int ix = (x >> 4) - minSx_, iz = (z >> 4) - minSz_;
        if (static_cast<unsigned>(ix) >= static_cast<unsigned>(gx_) || static_cast<unsigned>(iz) >= static_cast<unsigned>(gz_)) return fallback;
        const int16_t t = colTop_[(static_cast<size_t>(iz) * static_cast<size_t>(gx_) + static_cast<size_t>(ix)) * 256u +
                                  static_cast<size_t>(((z & 15) << 4) | (x & 15))];
        return t == kNoTop ? fallback : t;
    }

    float WorldScene::light(int x, int y, int z) const {
        const int ix = (x >> 4) - minSx_, iz = (z >> 4) - minSz_;
        if (static_cast<unsigned>(ix) >= static_cast<unsigned>(gx_) || static_cast<unsigned>(iz) >= static_cast<unsigned>(gz_)) return 1.f;
        const int16_t top = colTop_[(static_cast<size_t>(iz) * static_cast<size_t>(gx_) + static_cast<size_t>(ix)) * 256u +
                                    static_cast<size_t>(((z & 15) << 4) | (x & 15))];
        if (top == kNoTop || y > top) return 1.f;
        const float depth = static_cast<float>(top - y + 1);
        return 1.f - 0.55f * clamp01(depth / 8.f);
    }

    float WorldScene::cast(float ox, float oy, float oz, float dx, float dy, float dz, float maxT) const {
        if (secs_.empty()) return maxT;
        int cell[3] = { static_cast<int>(std::floor(ox)), static_cast<int>(std::floor(oy)), static_cast<int>(std::floor(oz)) };
        const float o[3] = { ox, oy, oz }, d[3] = { dx, dy, dz };
        int step[3];
        float tMax[3], tDelta[3];
        for (int a = 0; a < 3; ++a) {
            step[a] = d[a] > 0.f ? 1 : -1;
            if (d[a] == 0.f) {
                tMax[a] = tDelta[a] = kInf;
            } else {
                const float inv = 1.f / d[a];
                tDelta[a] = std::fabs(inv);
                tMax[a] = ((d[a] > 0.f ? static_cast<float>(cell[a] + 1) : static_cast<float>(cell[a])) - o[a]) * inv;
            }
        }
        const int limit = static_cast<int>(maxT * (std::fabs(dx) + std::fabs(dy) + std::fabs(dz))) + 4;
        float tEntry = 0.f;
        for (int i = 0; i < limit; ++i) {
            if (i > 0 && solidAt(cell[0], cell[1], cell[2])) return tEntry;
            const int axis = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
            if (tMax[axis] > maxT) break;
            tEntry = tMax[axis];
            cell[axis] += step[axis];
            tMax[axis] += tDelta[axis];
        }
        return maxT;
    }

    // ======================================================================================== ray tracing
    struct WorldTracer {
        WorldScene const& S;
        WTexture const* tex = nullptr;
        size_t texCount = 0;
        float fogStart = 60.f, fogEnd = 100.f;
        float skyTop[3] = {}, skyLow[3] = {};
        float lodScale = 0.f; // texels per pixel = t * lodScale

        uint32_t sampleTexture(int ti, float u, float v, float t, uint32_t flat, uint32_t avg) const {
            if (ti < 0) return flat;
            WTexture const& tx = tex[ti];
            const float footprint = t * lodScale;
            if (footprint > 2.4f) return avg;
            int ux = static_cast<int>(u * 16.f), vy = static_cast<int>(v * 16.f);
            ux = ux < 0 ? 0 : (ux > 15 ? 15 : ux);
            vy = vy < 0 ? 0 : (vy > 15 ? 15 : vy);
            const uint32_t px = tx.px[static_cast<size_t>(vy * 16 + ux)];
            if (footprint <= 1.2f) return px;
            // blend towards the average colour while the texels get smaller than a pixel
            const float k = (footprint - 1.2f) / 1.2f;
            auto mix = [&](int sh) {
                const float a = static_cast<float>((px >> sh) & 255u), b = static_cast<float>((avg >> sh) & 255u);
                return static_cast<uint32_t>(a + (b - a) * k);
            };
            return (mix(24) << 24) | (mix(16) << 16) | (mix(8) << 8) | mix(0);
        }

        uint32_t trace(float ox, float oy, float oz, float dx, float dy, float dz, float tLimit, float& depthOut, bool& underwater) const {
            const float len = std::sqrt(dx * dx + dy * dy + dz * dz);
            const float ny = dy / len;
            const float sk = clamp01(ny * 1.7f);
            const float skyR = skyLow[0] + (skyTop[0] - skyLow[0]) * sk, skyG = skyLow[1] + (skyTop[1] - skyLow[1]) * sk,
                        skyB = skyLow[2] + (skyTop[2] - skyLow[2]) * sk;
            auto pack = [](float r, float g, float b) {
                auto c = [](float v) { return static_cast<uint32_t>(v < 0.f ? 0.f : (v > 255.f ? 255.f : v)); };
                return 0xFF000000u | (c(r) << 16) | (c(g) << 8) | c(b);
            };
            depthOut = 1.0e9f;
            underwater = false;

            const float o[3] = { ox, oy, oz }, d[3] = { dx, dy, dz };
            float inv[3];
            for (int a = 0; a < 3; ++a) inv[a] = d[a] == 0.f ? kInf : 1.f / d[a];
            const float bmin[3] = { static_cast<float>(S.minX()), static_cast<float>(S.minY()), static_cast<float>(S.minZ()) };
            const float bmax[3] = { static_cast<float>(S.maxX()), static_cast<float>(S.maxY()), static_cast<float>(S.maxZ()) };

            float t0 = 0.f, t1 = tLimit;
            int faceAxis = -1;
            for (int a = 0; a < 3; ++a) {
                if (d[a] == 0.f) {
                    if (o[a] < bmin[a] || o[a] >= bmax[a]) return pack(skyR, skyG, skyB);
                    continue;
                }
                float ta = (bmin[a] - o[a]) * inv[a], tb = (bmax[a] - o[a]) * inv[a];
                if (ta > tb) std::swap(ta, tb);
                if (ta > t0) {
                    t0 = ta;
                    faceAxis = a;
                }
                if (tb < t1) t1 = tb;
                if (t0 > t1) return pack(skyR, skyG, skyB);
            }

            int cell[3], step[3];
            float tMax[3], tDelta[3];
            {
                const float tt = t0 > 0.f ? t0 + 1.0e-4f : 0.f;
                for (int a = 0; a < 3; ++a) {
                    float p = o[a] + d[a] * tt;
                    int c = static_cast<int>(std::floor(p));
                    const int lo = static_cast<int>(bmin[a]), hi = static_cast<int>(bmax[a]) - 1;
                    cell[a] = c < lo ? lo : (c > hi ? hi : c);
                    step[a] = d[a] > 0.f ? 1 : -1;
                    tDelta[a] = d[a] == 0.f ? kInf : std::fabs(inv[a]);
                    tMax[a] = d[a] == 0.f ? kInf : ((d[a] > 0.f ? static_cast<float>(cell[a] + 1) : static_cast<float>(cell[a])) - o[a]) * inv[a];
                }
            }

            float accR = 0.f, accG = 0.f, accB = 0.f, trans = 1.f;
            float tEntry = t0;
            uint16_t prevId = 0;
            int curSx = INT32_MIN, curSy = INT32_MIN, curSz = INT32_MIN;
            const uint16_t* ids = nullptr;
            bool opaqueHit = false;
            const int maxSteps = static_cast<int>(t1 * (std::fabs(dx) + std::fabs(dy) + std::fabs(dz))) + 16;

            // the camera may start inside water
            {
                const uint16_t sid = S.blockAt(cell[0], cell[1], cell[2]);
                if (sid != 0 && sid < S.mats_.size() && S.mats_[sid].shape == static_cast<uint8_t>(WShape::Liquid) &&
                    S.mats_[sid].cls == static_cast<uint8_t>(WClass::Translucent)) {
                    underwater = true;
                    prevId = sid;
                }
            }

            auto emit = [&](uint32_t c, float alpha, float shade, float tHit) {
                float cr = static_cast<float>((c >> 16) & 255u) * shade, cg = static_cast<float>((c >> 8) & 255u) * shade,
                      cb = static_cast<float>(c & 255u) * shade;
                float f = clamp01((tHit - fogStart) / (fogEnd - fogStart));
                f *= f;
                cr += (skyLow[0] - cr) * f;
                cg += (skyLow[1] - cg) * f;
                cb += (skyLow[2] - cb) * f;
                accR += trans * alpha * cr;
                accG += trans * alpha * cg;
                accB += trans * alpha * cb;
                trans *= 1.f - alpha;
            };

            for (int iter = 0; iter < maxSteps; ++iter) {
                const int sx = cell[0] >> 4, sy = cell[1] >> 4, sz = cell[2] >> 4;
                if (sx != curSx || sy != curSy || sz != curSz) {
                    curSx = sx;
                    curSy = sy;
                    curSz = sz;
                    ids = nullptr;
                    const int gx = sx - S.minSx_, gy = sy - S.minSy_, gz = sz - S.minSz_;
                    if (static_cast<unsigned>(gx) < static_cast<unsigned>(S.gx_) && static_cast<unsigned>(gy) < static_cast<unsigned>(S.gy_) &&
                        static_cast<unsigned>(gz) < static_cast<unsigned>(S.gz_)) {
                        const int32_t si = S.grid_[(static_cast<size_t>(gy) * static_cast<size_t>(S.gz_) + static_cast<size_t>(gz)) * static_cast<size_t>(S.gx_) +
                                                   static_cast<size_t>(gx)];
                        if (si >= 0 && !S.secs_[static_cast<size_t>(si)].allAir) ids = S.secs_[static_cast<size_t>(si)].ids.data();
                    }
                }
                if (!ids) {
                    // nothing in this 16 x 16 x 16 block of space: jump to where the ray leaves it
                    const int sc[3] = { sx, sy, sz };
                    float te[3];
                    for (int a = 0; a < 3; ++a) {
                        const float boundary = static_cast<float>(step[a] > 0 ? (sc[a] + 1) * 16 : sc[a] * 16);
                        te[a] = d[a] == 0.f ? kInf : (boundary - o[a]) * inv[a];
                    }
                    const int ax = te[0] < te[1] ? (te[0] < te[2] ? 0 : 2) : (te[1] < te[2] ? 1 : 2);
                    const float tExit = te[ax];
                    if (!(tExit < t1)) break;
                    for (int a = 0; a < 3; ++a) cell[a] = static_cast<int>(std::floor(o[a] + d[a] * tExit));
                    cell[ax] = step[ax] > 0 ? (sc[ax] + 1) * 16 : sc[ax] * 16 - 1;
                    for (int a = 0; a < 3; ++a) {
                        tMax[a] = d[a] == 0.f ? kInf : ((d[a] > 0.f ? static_cast<float>(cell[a] + 1) : static_cast<float>(cell[a])) - o[a]) * inv[a];
                    }
                    tEntry = tExit;
                    faceAxis = ax;
                    prevId = 0;
                    continue;
                }

                const uint16_t id = ids[static_cast<size_t>((((cell[2] & 15) << 4) | (cell[0] & 15)) << 4 | (cell[1] & 15))];
                if (id != 0 && id < S.mats_.size()) {
                    WorldScene::RMat const& m = S.mats_[id];
                    const WShape shape = static_cast<WShape>(m.shape);
                    const WClass cls = static_cast<WClass>(m.cls);
                    // water next to water / glass next to glass: the face between them is not drawn
                    const bool sameMedium = prevId == id && cls == WClass::Translucent;
                    if (shape != WShape::None) {
                        const int cx = cell[0], cy = cell[1], cz = cell[2];
                        int face = -1;
                        float tHit = 0.f;
                        bool hit = false;
                        float u = 0.f, v = 0.f;

                        if (shape == WShape::Full) {
                            if (faceAxis >= 0 && !sameMedium) {
                                face = faceIndex(faceAxis, -step[faceAxis]);
                                tHit = tEntry;
                                hit = true;
                            }
                        } else if (shape == WShape::Cross) {
                            // two diagonal planes through the cell
                            const float lx = o[0] - static_cast<float>(cx), lz = o[2] - static_cast<float>(cz);
                            float tc[2] = { kInf, kInf };
                            const float a1 = dx - dz, b1 = dx + dz;
                            if (std::fabs(a1) > 1.0e-6f) tc[0] = -((lx - lz) / a1);
                            if (std::fabs(b1) > 1.0e-6f) tc[1] = -((lx + lz - 1.f) / b1);
                            const float tExitCell = std::min(tMax[0], std::min(tMax[1], tMax[2]));
                            if (tc[0] > tc[1]) std::swap(tc[0], tc[1]);
                            for (int k = 0; k < 2 && !hit; ++k) {
                                const float tp = tc[k];
                                if (tp < tEntry - 1.0e-4f || tp > tExitCell + 1.0e-4f) continue;
                                const float px = o[0] + dx * tp - static_cast<float>(cx), py = o[1] + dy * tp - static_cast<float>(cy),
                                            pz = o[2] + dz * tp - static_cast<float>(cz);
                                if (px < 0.f || px > 1.f || pz < 0.f || pz > 1.f) continue;
                                const float cu = px, cvv = 1.f - py;
                                uint32_t c;
                                if (m.tex[2] >= 0) {
                                    c = sampleTexture(m.tex[2], cu, cvv, tp, m.flat, m.avg[2]);
                                    if (((c >> 24) & 255u) < 128u) continue;
                                } else {
                                    // no texture: a tuft pattern in the flat colour
                                    if (!(py < 0.8f && ((static_cast<int>(cu * 8.f) + static_cast<int>(py * 8.f)) & 1) == 0)) continue;
                                    c = m.flat;
                                }
                                const float lt = S.light(cx, cy, cz);
                                emit(c, 1.f, 0.92f * (0.6f + 0.4f * lt), tp);
                                depthOut = tp;
                                opaqueHit = true;
                                hit = true;
                            }
                            if (opaqueHit) break;
                            hit = false;
                        } else {
                            Box b = kBoxSlab;
                            switch (shape) {
                            case WShape::Flat: b = kBoxFlat; break;
                            case WShape::Post: b = kBoxPost; break;
                            case WShape::Wall: b = kBoxWall; break;
                            case WShape::Torch: b = kBoxTorch; break;
                            case WShape::Cactus: b = kBoxCactus; break;
                            case WShape::Liquid:
                                b = Box { 0.f, 0.f, 0.f, 1.f, S.blockAt(cx, cy + 1, cz) == id ? 1.f : 0.89f, 1.f };
                                break;
                            default: break;
                            }
                            const float bmn[3] = { static_cast<float>(cx) + b.x0, static_cast<float>(cy) + b.y0, static_cast<float>(cz) + b.z0 };
                            const float bmx[3] = { static_cast<float>(cx) + b.x1, static_cast<float>(cy) + b.y1, static_cast<float>(cz) + b.z1 };
                            float te;
                            int ax;
                            if (hitBox(o, d, inv, bmn, bmx, te, ax) && !(sameMedium && ax == faceAxis)) {
                                face = faceIndex(ax, d[ax] > 0.f ? -1 : 1);
                                tHit = te;
                                hit = true;
                            }
                        }

                        if (hit && shape != WShape::Cross) {
                            const float px = o[0] + dx * tHit, py = o[1] + dy * tHit, pz = o[2] + dz * tHit;
                            switch (face) {
                            case 0:
                            case 1: u = fract(px); v = fract(pz); break;
                            case 2: u = 1.f - fract(px); v = 1.f - fract(py); break;
                            case 3: u = fract(px); v = 1.f - fract(py); break;
                            case 4: u = fract(pz); v = 1.f - fract(py); break;
                            default: u = 1.f - fract(pz); v = 1.f - fract(py); break;
                            }
                            uint32_t c;
                            float alpha = 1.f;
                            if (m.tex[face] >= 0) {
                                c = sampleTexture(m.tex[face], u, v, tHit, m.flat, m.avg[face]);
                                const float ta = static_cast<float>((c >> 24) & 255u) / 255.f;
                                if (cls == WClass::Cutout) {
                                    if (ta < 0.5f) hit = false;
                                } else if (cls == WClass::Translucent) {
                                    alpha = std::min(m.alpha, ta);
                                    if (alpha < 0.03f) hit = false;
                                } else if (ta < 0.5f && cls == WClass::Opaque) {
                                    // an "opaque" block whose texture has holes was reclassified by the loader; this is a stray texel
                                    hit = false;
                                }
                            } else {
                                // no texture: the flat colour with a little per-texel variation so that blocks still read as blocks
                                c = m.flat;
                                const uint32_t h = hash3(cx, cy, cz, face * 64 + static_cast<int>(u * 4.f) * 4 + static_cast<int>(v * 4.f));
                                const float k = 0.93f + static_cast<float>(h & 15u) * 0.0095f;
                                auto ch = [&](int sh) { return static_cast<uint32_t>(std::min(255.f, static_cast<float>((c >> sh) & 255u) * k)); };
                                c = 0xFF000000u | (ch(16) << 16) | (ch(8) << 8) | ch(0);
                                if (cls == WClass::Translucent) alpha = m.alpha;
                            }
                            if (hit) {
                                float shade = 1.f;
                                if (cls != WClass::Emissive) {
                                    int lx = cx, ly = cy, lz = cz;
                                    if (shape == WShape::Full) {
                                        if (face == 0) ly++;
                                        else if (face == 1) ly--;
                                        else if (face == 2) lz--;
                                        else if (face == 3) lz++;
                                        else if (face == 4) lx--;
                                        else lx++;
                                    }
                                    shade = kFaceShade[face] * S.light(lx, ly, lz);
                                } else {
                                    shade = 0.9f + 0.1f * kFaceShade[face];
                                }
                                emit(c, alpha, shade, tHit);
                                if (alpha >= 0.98f) {
                                    depthOut = std::min(depthOut, tHit);
                                    opaqueHit = true;
                                    break;
                                }
                                if (depthOut > 1.0e8f && cls != WClass::Translucent) depthOut = tHit;
                                if (trans < 0.03f) {
                                    opaqueHit = true;
                                    break;
                                }
                            }
                        }
                    }
                }
                prevId = id;

                const int axis = tMax[0] < tMax[1] ? (tMax[0] < tMax[2] ? 0 : 2) : (tMax[1] < tMax[2] ? 1 : 2);
                const float tn = tMax[axis];
                if (tn > t1) break;
                tEntry = tn;
                cell[axis] += step[axis];
                tMax[axis] += tDelta[axis];
                faceAxis = axis;
            }

            if (trans > 0.002f) {
                // nothing opaque in reach: the sky / the haze the far ground fades into
                const float haze = opaqueHit ? 0.f : 1.f;
                float r = skyR, g = skyG, b = skyB;
                // looking down at the edge of the recorded world: haze rather than a hole
                if (ny < 0.f) {
                    const float k = clamp01(-ny * 3.f);
                    r += (skyLow[0] - r) * k;
                    g += (skyLow[1] - g) * k;
                    b += (skyLow[2] - b) * k;
                }
                accR += trans * r * haze;
                accG += trans * g * haze;
                accB += trans * b * haze;
            }
            if (underwater) {
                const float dist = depthOut > 1.0e8f ? std::min(tLimit, 40.f) : depthOut;
                const float k = std::min(0.92f, 1.f - std::exp(-dist * 0.10f));
                accR += (22.f - accR) * k;
                accG += (66.f - accG) * k;
                accB += (140.f - accB) * k;
            }
            return pack(accR, accG, accB);
        }
    };

    // ---- entities
    namespace {
        struct EBox {
            float x0, y0, z0, x1, y1, z1;
            int kind; // 0 flat colour, 1 head, 2 body, 3 arm, 4 leg, 5 mob body, 6 mob head
        };

        constexpr float kPx = 0.05625f; // one model pixel in blocks (a 32 px tall player is 1.8 blocks)
        const EBox kPlayer[] = {
            { -4 * kPx, 24 * kPx, -4 * kPx, 4 * kPx, 32 * kPx, 4 * kPx, 1 },   // head
            { -4 * kPx, 12 * kPx, -2 * kPx, 4 * kPx, 24 * kPx, 2 * kPx, 2 },   // body
            { 4 * kPx, 12 * kPx, -2 * kPx, 8 * kPx, 24 * kPx, 2 * kPx, 3 },    // arm
            { -8 * kPx, 12 * kPx, -2 * kPx, -4 * kPx, 24 * kPx, 2 * kPx, 3 },  // arm
            { 0 * kPx, 0 * kPx, -2 * kPx, 4 * kPx, 12 * kPx, 2 * kPx, 4 },     // leg
            { -4 * kPx, 0 * kPx, -2 * kPx, 0 * kPx, 12 * kPx, 2 * kPx, 4 },    // leg
        };
        const EBox kMob[] = {
            { -0.35f, 0.f, -0.35f, 0.35f, 1.05f, 0.35f, 5 },
            { -0.22f, 0.7f, 0.30f, 0.22f, 1.18f, 0.60f, 6 },
        };

        uint32_t scaleRgb(uint32_t c, float k) {
            auto ch = [&](int sh) { return static_cast<uint32_t>(std::clamp(static_cast<float>((c >> sh) & 255u) * k, 0.f, 255.f)); };
            return 0xFF000000u | (ch(16) << 16) | (ch(8) << 8) | ch(0);
        }

        /// Colour of a point on a box of the entity model. (lx, ly, lz) is the local hit point, `faceAxis` / `sign` the face.
        uint32_t entityColor(EBox const& b, WorldEntityDraw const& e, float lx, float ly, float lz, int faceAxis, int sign) {
            constexpr uint32_t kSkin = 0xFFC99A78u, kHair = 0xFF4A3220u, kPants = 0xFF3C4A8Cu, kShoe = 0xFF54545Cu;
            switch (b.kind) {
            case 1: { // head: skin with hair on top, back and the fringe, a face on the front (+z)
                const float u = (lx / kPx) + 4.f, v = 32.f - ly / kPx; // 0..8 on the front
                if (faceAxis == 1 && sign > 0) return kHair;
                if (faceAxis == 1) return kSkin;
                if (faceAxis == 2 && sign < 0) return kHair;
                if (v < 2.f) return kHair;
                if (faceAxis == 2 && sign > 0) {
                    const float fu = 8.f - u; // the face seen from the front: mirror x
                    if (v >= 4.f && v < 5.f) {
                        if ((fu >= 1.f && fu < 3.f) || (fu >= 5.f && fu < 7.f)) return (fu >= 2.f && fu < 3.f) || (fu >= 5.f && fu < 6.f) ? 0xFF3B4F9Au : 0xFFFFFFFFu;
                    }
                    if (v >= 6.f && v < 7.f && fu >= 3.f && fu < 5.f) return 0xFF8A5A42u;
                    if (v >= 5.f && v < 6.f && fu >= 3.5f && fu < 4.5f) return 0xFFB38262u;
                }
                return kSkin;
            }
            case 2: return e.color;
            case 3: return (ly / kPx > 18.f) ? e.color : kSkin;
            case 4: return (ly / kPx < 2.f) ? kShoe : kPants;
            case 5: return e.color;
            case 6: return scaleRgb(e.color, 0.78f);
            default: return e.color;
            }
        }

        struct ModelHit {
            float t = kInf;
            uint32_t color = 0;
            float shade = 1.f;
        };

        /// Nearest textured hit of a ray (in the entity's frame) with the cubes of a model. Texels that are mostly transparent
        /// (the second skin layer, leaves of a model ...) are skipped, so the cube behind shows.
        bool hitModel(WModel const& model, WImage const& img, const float lo[3], const float ld[3], float tMax, ModelHit& out) {
            const float sx = static_cast<float>(img.w) / model.texW, sy = static_cast<float>(img.h) / model.texH;
            bool any = false;
            float best = tMax;
            for (auto const& c : model.cubes) {
                const float rel[3] = { lo[0] - c.c[0], lo[1] - c.c[1], lo[2] - c.c[2] };
                float oc[3], dc[3];
                for (int k = 0; k < 3; ++k) {
                    oc[k] = c.m[k * 3] * rel[0] + c.m[k * 3 + 1] * rel[1] + c.m[k * 3 + 2] * rel[2];
                    dc[k] = c.m[k * 3] * ld[0] + c.m[k * 3 + 1] * ld[1] + c.m[k * 3 + 2] * ld[2];
                }
                float t0 = -kInf, t1 = kInf;
                int ax = -1;
                bool miss = false;
                for (int k = 0; k < 3; ++k) {
                    if (std::fabs(dc[k]) < 1.0e-9f) {
                        if (std::fabs(oc[k]) > c.h[k]) {
                            miss = true;
                            break;
                        }
                        continue;
                    }
                    const float inv = 1.f / dc[k];
                    float ta = (-c.h[k] - oc[k]) * inv, tb = (c.h[k] - oc[k]) * inv;
                    if (ta > tb) std::swap(ta, tb);
                    if (ta > t0) {
                        t0 = ta;
                        ax = k;
                    }
                    if (tb < t1) t1 = tb;
                    if (t0 > t1) {
                        miss = true;
                        break;
                    }
                }
                if (miss || ax < 0 || t0 < 0.f || t0 >= best) continue;
                const float p[3] = { oc[0] + dc[0] * t0, oc[1] + dc[1] * t0, oc[2] + dc[2] * t0 };
                const int outward = dc[ax] > 0.f ? -1 : 1;
                const int face = ax * 2 + (outward > 0 ? 0 : 1); // +x -x +y -y +z -z
                const float tx = c.h[0] > 0.f ? clamp01((p[0] + c.h[0]) / (2.f * c.h[0])) : 0.5f;
                const float ty = c.h[1] > 0.f ? clamp01((p[1] + c.h[1]) / (2.f * c.h[1])) : 0.5f;
                const float tz = c.h[2] > 0.f ? clamp01((p[2] + c.h[2]) / (2.f * c.h[2])) : 0.5f;
                float a, b;
                switch (face) {
                case 0: a = 1.f - tz; b = 1.f - ty; break; // +x: the entity's left side, seen from outside the back is on the right
                case 1: a = tz; b = 1.f - ty; break;       // -x: the entity's right side, the front is on the right
                case 2: a = tx; b = tz; break;             // +y: the front is at the bottom of the picture
                case 3: a = tx; b = 1.f - tz; break;
                case 4: a = tx; b = 1.f - ty; break;       // +z: the front
                default: a = 1.f - tx; b = 1.f - ty; break; // -z: the back
                }
                const float* r = c.uv[face];
                if (r[2] == 0.f && r[3] == 0.f) continue;
                const float u = (r[0] + a * r[2]) * sx, v = (r[1] + b * r[3]) * sy;
                const int ix = std::clamp(static_cast<int>(std::floor(u)), 0, img.w - 1);
                const int iy = std::clamp(static_cast<int>(std::floor(v)), 0, img.h - 1);
                const uint32_t col = img.px[static_cast<size_t>(iy) * static_cast<size_t>(img.w) + static_cast<size_t>(ix)];
                if ((col >> 24) < 128u) continue;
                // the face normal in the entity's frame: the box axis `ax` is row `ax` of m
                const float n[3] = { outward * c.m[ax * 3], outward * c.m[ax * 3 + 1], outward * c.m[ax * 3 + 2] };
                best = t0;
                out.t = t0;
                out.color = col;
                out.shade = n[0] * n[0] * 0.62f + n[2] * n[2] * 0.8f + n[1] * n[1] * (n[1] > 0.f ? 1.f : 0.5f);
                any = true;
            }
            return any;
        }
    } // namespace

    void WorldScene::setSkins(std::vector<ReplaySkin> const& skins) {
        skinImgs_.clear();
        skinSlim_.clear();
        skinNames_.clear();
        for (auto const& sk : skins) {
            WImage img = normalizeSkin(sk);
            if (img.w <= 0) continue;
            skinImgs_.push_back(std::move(img));
            skinSlim_.push_back(sk.slim ? 1 : 0);
            skinNames_.push_back(sk.name);
        }
        if (playerModel_[0].cubes.empty()) {
            playerModel_[0] = buildPlayerModel(false);
            playerModel_[1] = buildPlayerModel(true);
        }
    }

    void WorldScene::assignModel(WorldEntityDraw& e, uint32_t type, std::wstring const& playerName) const {
        e.model = nullptr;
        e.image = nullptr;
        if (e.player) {
            if (playerModel_[0].cubes.empty()) return;
            for (size_t i = 0; i < skinNames_.size(); ++i) {
                if (skinNames_[i] == playerName) {
                    e.model = &playerModel_[skinSlim_[i] ? 1 : 0];
                    e.image = &skinImgs_[i];
                    return;
                }
            }
            // no recorded skin: the game's own default one (the same pick for the same name)
            if (models_) {
                uint32_t h = 2166136261u;
                for (wchar_t ch : playerName) h = (h ^ static_cast<uint32_t>(ch)) * 16777619u;
                int which = (h & 1u) ? 1 : 0;
                if (models_->defaultSkin[which] < 0) which = 1 - which;
                if (models_->defaultSkin[which] >= 0 && static_cast<size_t>(models_->defaultSkin[which]) < models_->images.size()) {
                    e.model = &playerModel_[which];
                    e.image = &models_->images[static_cast<size_t>(models_->defaultSkin[which])];
                }
            }
            return;
        }
        if (!models_) return;
        const int32_t mi = models_->modelFor(type);
        if (mi < 0 || static_cast<size_t>(mi) >= models_->models.size()) return;
        WModel const& m = models_->models[static_cast<size_t>(mi)];
        if (m.image < 0 || static_cast<size_t>(m.image) >= models_->images.size()) return;
        e.model = &m;
        e.image = &models_->images[static_cast<size_t>(m.image)];
    }

    void WorldScene::render(Cam3D const& cam, Image3D& img, float maxDist, std::vector<WorldEntityDraw> const& entities, bool night) const {
        const int W = img.w, H = img.h;
        if (W < 8 || H < 8) return;
        const Basis B = basisFor(cam, W, H);

        WorldTracer tr { *this };
        tr.tex = set_ && textured_ ? set_->textures.data() : nullptr;
        tr.texCount = set_ && textured_ ? set_->textures.size() : 0;
        tr.fogEnd = maxDist;
        tr.fogStart = maxDist * 0.50f;
        tr.lodScale = 16.f / B.focal;
        const float dim = night ? 0.28f : 1.f;
        const float top[3] = { 92.f * dim, 150.f * dim, 226.f * dim }, low[3] = { 196.f * dim, 224.f * dim, 250.f * dim };
        std::memcpy(tr.skyTop, top, sizeof top);
        std::memcpy(tr.skyLow, low, sizeof low);

        std::vector<int> rows(static_cast<size_t>(H));
        std::iota(rows.begin(), rows.end(), 0);
        std::for_each(std::execution::par, rows.begin(), rows.end(), [&](int y) {
            const float sy = -((static_cast<float>(y) + 0.5f) - B.cy) / B.focal;
            uint32_t* out = &img.px[static_cast<size_t>(y) * static_cast<size_t>(W)];
            float* dep = &img.depth[static_cast<size_t>(y) * static_cast<size_t>(W)];
            for (int x = 0; x < W; ++x) {
                const float sx = ((static_cast<float>(x) + 0.5f) - B.cx) / B.focal;
                const float dx = B.fx + B.rx * sx + B.ux * sy, dy = B.fy + B.uy * sy, dz = B.fz + B.rz * sx + B.uz * sy;
                float depth;
                bool underwater;
                out[x] = tr.trace(cam.x, cam.y, cam.z, dx, dy, dz, maxDist, depth, underwater);
                dep[x] = depth;
            }
        });

        // ---- entities: drawn into the same picture with the depth buffer (textured models, else coloured boxes)
        for (auto const& e : entities) {
            if (e.hidden) continue;
            const bool textured = e.model && e.image && e.image->w > 0 && !e.model->cubes.empty();
            const float mh = textured ? e.model->height : 1.8f;
            const float cxw = e.x, cyw = e.y + (textured ? mh * 0.5f : 0.9f), czw = e.z;
            WorldProj pc = projectWorld(cam, W, H, cxw, cyw, czw);
            if (!pc.ok) continue;
            const float radius = textured ? std::max(e.model->radius, mh * 0.5f) * 1.15f + 0.1f : (e.player ? 1.35f : 1.0f);
            const float half = radius / pc.depth * B.focal * 1.05f;
            const int x0 = std::max(0, static_cast<int>(std::floor(pc.x - half))), x1 = std::min(W - 1, static_cast<int>(std::ceil(pc.x + half)));
            const int y0 = std::max(0, static_cast<int>(std::floor(pc.y - half))), y1 = std::min(H - 1, static_cast<int>(std::ceil(pc.y + half)));
            if (x0 > x1 || y0 > y1) continue;

            const float yr = e.yaw * kDeg;
            const float ffx = -std::sin(yr), ffz = std::cos(yr);         // entity forward
            const float erx = -std::cos(yr), erz = -std::sin(yr);        // entity right
            const float lt = light(static_cast<int>(std::floor(e.x)), static_cast<int>(std::floor(e.y + 1.f)), static_cast<int>(std::floor(e.z)));
            const EBox* boxes = e.player ? kPlayer : kMob;
            const int nBoxes = e.player ? static_cast<int>(sizeof(kPlayer) / sizeof(kPlayer[0])) : static_cast<int>(sizeof(kMob) / sizeof(kMob[0]));

            // camera in the entity's frame
            const float ox = cam.x - e.x, oy = cam.y - e.y, oz = cam.z - e.z;
            const float lo[3] = { ox * erx + oz * erz, oy, ox * ffx + oz * ffz };
            // the model frame: x to the entity's left, y up, z forward
            const float lom[3] = { -lo[0], lo[1], lo[2] };

            std::vector<int> rowsE;
            for (int y = y0; y <= y1; ++y) rowsE.push_back(y);
            std::for_each(std::execution::par, rowsE.begin(), rowsE.end(), [&](int y) {
                const float sy = -((static_cast<float>(y) + 0.5f) - B.cy) / B.focal;
                for (int x = x0; x <= x1; ++x) {
                    const float sx = ((static_cast<float>(x) + 0.5f) - B.cx) / B.focal;
                    const float dx = B.fx + B.rx * sx + B.ux * sy, dy = B.fy + B.uy * sy, dz = B.fz + B.rz * sx + B.uz * sy;
                    const float ld[3] = { dx * erx + dz * erz, dy, dx * ffx + dz * ffz };
                    const size_t pi = static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x);
                    float best = kInf;
                    uint32_t c = 0;
                    float shade = 1.f;
                    if (textured) {
                        const float ldm[3] = { -ld[0], ld[1], ld[2] };
                        ModelHit mhit;
                        if (!hitModel(*e.model, *e.image, lom, ldm, std::min(img.depth[pi], maxDist), mhit)) continue;
                        best = mhit.t;
                        c = mhit.color;
                        shade = mhit.shade * (0.55f + 0.45f * lt);
                    } else {
                        float inv[3];
                        for (int a = 0; a < 3; ++a) inv[a] = ld[a] == 0.f ? kInf : 1.f / ld[a];
                        int bi = -1, bax = 0;
                        for (int i = 0; i < nBoxes; ++i) {
                            EBox const& b = boxes[i];
                            const float bmn[3] = { b.x0, b.y0, b.z0 }, bmx[3] = { b.x1, b.y1, b.z1 };
                            float te;
                            int ax;
                            if (hitBox(lo, ld, inv, bmn, bmx, te, ax) && te < best) {
                                best = te;
                                bi = i;
                                bax = ax;
                            }
                        }
                        if (bi < 0) continue;
                        if (best >= img.depth[pi] || best > maxDist) continue;
                        EBox const& b = boxes[bi];
                        const float hx = lo[0] + ld[0] * best, hy = lo[1] + ld[1] * best, hz = lo[2] + ld[2] * best;
                        const int sign = ld[bax] > 0.f ? -1 : 1;
                        c = entityColor(b, e, hx, hy, hz, bax, sign);
                        shade = (bax == 1 ? (sign > 0 ? 1.f : 0.5f) : (bax == 2 ? 0.8f : 0.62f)) * (0.55f + 0.45f * lt);
                    }
                    float f = clamp01((best - tr.fogStart) / (tr.fogEnd - tr.fogStart));
                    f *= f;
                    auto mix = [&](int sh, float sky) {
                        const float v = static_cast<float>((c >> sh) & 255u) * shade;
                        return static_cast<uint32_t>(std::clamp(v + (sky - v) * f, 0.f, 255.f));
                    };
                    img.px[pi] = 0xFF000000u | (mix(16, low[0]) << 16) | (mix(8, low[1]) << 8) | mix(0, low[2]);
                    img.depth[pi] = best;
                }
            });
        }
    }

} // namespace ios
