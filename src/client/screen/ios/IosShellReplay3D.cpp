#include "IosShell.h"
#include "IosShellCommon.h"

#include <algorithm>
#include <cmath>

// The 3D page of the replay viewer: the recorded surface rendered as a perspective height field (IosReplay3D.*) with the
// recorded path, markers and players / mobs projected on top. It is a map in 3D, not the game's renderer.

namespace ios {

    void Shell::drawReplay3D(Ui& ui, Rect const& canvas, Rect const& view, ReplayClip& clip, ReplayFrame const& fa,
                             ReplayFrame const& fb, float a, float pX, float pY, float pZ, float pYaw, bool /*interactive*/) {
        auto S = [&](float v) { return ui.S(v); };
        const Palette& pal = ui.pal;
        constexpr float kDeg = 0.017453292519943295f;

        if (!viewer_.scene3d) {
            viewer_.scene3d = std::make_shared<Viewer::Scene3D>();
            viewer_.scene3d->terrain.build(clip.terrain);
        }
        Viewer::Scene3D& sc = *viewer_.scene3d;
        if (sc.terrain.empty()) return;

        // ---- the point the camera circles: the recorded player, eased so the picture glides
        if (!viewer_.tInit) {
            viewer_.tx = pX;
            viewer_.ty = pY;
            viewer_.tz = pZ;
            viewer_.tyaw = pYaw;
            viewer_.tInit = true;
        } else {
            const float k = clamp01(ui.dt * 10.f);
            viewer_.tx += (pX - viewer_.tx) * k;
            viewer_.ty += (pY - viewer_.ty) * k;
            viewer_.tz += (pZ - viewer_.tz) * k;
            viewer_.tyaw += (std::fmod(pYaw - viewer_.tyaw + 540.f, 360.f) - 180.f) * k;
        }

        // ---- camera: behind and above the player, looking at them
        const float camYaw = viewer_.chase ? viewer_.tyaw + viewer_.yaw3d : viewer_.yaw3d;
        const float pitchDown = std::clamp(viewer_.pitch3d, 6.f, 82.f);
        const float dist = std::clamp(viewer_.dist3d, 5.f, 260.f);
        const float yr = camYaw * kDeg;
        const float horiz = dist * std::cos(pitchDown * kDeg);
        Cam3D cam;
        cam.x = viewer_.tx + std::sin(yr) * horiz; // forward is (-sin, cos): the camera sits the other way
        cam.z = viewer_.tz - std::cos(yr) * horiz;
        cam.y = viewer_.ty + 1.6f + dist * std::sin(pitchDown * kDeg);
        {
            const int ground = sc.terrain.heightAt(static_cast<int>(std::floor(cam.x)), static_cast<int>(std::floor(cam.z)), -100000);
            if (ground > -100000) cam.y = std::max(cam.y, static_cast<float>(ground) + 2.5f);
        }
        cam.yaw = camYaw;
        cam.pitch = -pitchDown;
        cam.fovX = 70.f;
        cam.px = 0.5f;
        // the player stays in the middle of the part of the canvas that is not under the floating transport panel
        cam.py = std::clamp((view.centerY() - canvas.top) / std::max(1.f, canvas.getHeight()), 0.2f, 0.8f);

        // ---- the picture (re-rendered only when the camera moved)
        const int iw = std::clamp(static_cast<int>(canvas.getWidth() * 0.62f), 420, 1000);
        const int ih = std::max(16, static_cast<int>(static_cast<float>(iw) * canvas.getHeight() / std::max(1.f, canvas.getWidth())));
        auto q = [](float v) { return static_cast<int64_t>(std::llround(v * 16.f)); };
        uint64_t key = 1469598103934665603ull;
        for (int64_t v : { q(cam.x), q(cam.y), q(cam.z), q(cam.yaw), q(cam.pitch), q(cam.py), static_cast<int64_t>(iw), static_cast<int64_t>(ih),
                           static_cast<int64_t>(pal.dark ? 1 : 0) }) {
            key = (key ^ static_cast<uint64_t>(v)) * 1099511628211ull;
        }
        if (key != sc.key || !sc.bitmap || sc.bw != iw || sc.bh != ih) {
            sc.img.resize(iw, ih);
            render3D(sc.terrain, cam, sc.img, 340.f, pal.dark);
            if (!sc.bitmap || sc.bw != iw || sc.bh != ih) {
                sc.bitmap.Reset();
                ComPtr<ID2D1Bitmap1> bmp;
                D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(ui.ctx()->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(iw), static_cast<UINT32>(ih)), nullptr, 0, props,
                                                     bmp.GetAddressOf()))) {
                    bmp.As(&sc.bitmap);
                    sc.bw = iw;
                    sc.bh = ih;
                }
            }
            if (sc.bitmap) sc.bitmap->CopyFromMemory(nullptr, sc.img.px.data(), static_cast<UINT32>(iw) * 4u);
            sc.key = key;
            sc.cam = cam;
        }
        if (sc.bitmap) ui.ctx()->DrawBitmap(sc.bitmap.Get(), canvas.get(), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);

        // ---- things in the world, projected with the camera the picture was rendered with
        const float sx = canvas.getWidth() / static_cast<float>(iw), sy = canvas.getHeight() / static_cast<float>(ih);
        struct P {
            Vec2 s;
            float depth;
            float px; // pixels per block at this depth
            bool visible;
        };
        auto project = [&](float wx, float wy, float wz) {
            P out { {}, 0.f, 0.f, false };
            Proj3D p = project3D(cam, iw, ih, wx, wy, wz);
            if (!p.ok) return out;
            out.s = Vec2(canvas.left + p.x * sx, canvas.top + p.y * sy);
            out.depth = p.depth;
            const float focal = (static_cast<float>(iw) * 0.5f) / std::tan(cam.fovX * 0.5f * kDeg);
            out.px = focal / p.depth * sx;
            const int ix = static_cast<int>(p.x), iy = static_cast<int>(p.y);
            if (ix < 0 || iy < 0 || ix >= iw || iy >= ih) return out;
            // hidden behind terrain that is nearer than the thing itself
            out.visible = sc.img.depth[static_cast<size_t>(iy) * static_cast<size_t>(iw) + static_cast<size_t>(ix)] >= p.depth - 1.5f;
            return out;
        };
        auto fade = [](float depth) { return std::clamp(1.f - (depth - 90.f) / 140.f, 0.25f, 1.f); };

        // path: faint where it is still to come, accent where it was played
        {
            const size_t stride = std::max<size_t>(1, clip.frames.size() / 500);
            P prev {};
            bool havePrev = false;
            for (size_t i = 0; i < clip.frames.size(); i += stride) {
                auto const& fr = clip.frames[i];
                P cur = project(fr.px, fr.py + 0.25f, fr.pz);
                if (havePrev && prev.visible && cur.visible) {
                    const bool played = fr.t <= viewer_.time;
                    ui.line(prev.s, cur.s, played ? withAlpha(pal.accent, 0.95f * fade(cur.depth)) : withAlpha(Col(1.f, 1.f, 1.f, 1.f), 0.22f * fade(cur.depth)),
                            played ? std::max(S(1.6f), cur.px * 0.22f) : S(1.2f), false);
                }
                prev = cur;
                havePrev = cur.depth > 0.f;
            }
        }

        // markers: a flag on a pole standing on the ground
        for (auto const& m : clip.markers) {
            const int g = sc.terrain.heightAt(static_cast<int>(std::floor(m.x)), static_cast<int>(std::floor(m.z)), static_cast<int>(pY));
            P base = project(m.x, static_cast<float>(g) + 1.f, m.z);
            P tip = project(m.x, static_cast<float>(g) + 7.f, m.z);
            if (!base.visible && !tip.visible) continue;
            const float al = fade(base.depth);
            ui.line(base.s, tip.s, withAlpha(pal.orange, 0.85f * al), std::max(S(1.4f), base.px * 0.12f), true);
            const float fs = std::clamp(base.px * 3.2f, S(10.f), S(26.f));
            ui.glyph(Glyph::Flag, Rect(tip.s.x - fs * 0.2f, tip.s.y - fs * 0.5f, tip.s.x + fs * 0.8f, tip.s.y + fs * 0.5f), withAlpha(pal.orange, al), 1.0f);
        }

        // players and mobs, far to near
        struct Mark {
            float wx, wy, wz;
            bool player;
            bool self;
            std::wstring name;
            float yaw;
            float depth;
        };
        std::vector<Mark> marks;
        for (auto const& e : fa.entities) {
            float ex = e.x, ey = e.y, ez = e.z;
            for (auto const& e2 : fb.entities) {
                if (e2.id == e.id) {
                    ex = e.x + (e2.x - e.x) * a;
                    ey = e.y + (e2.y - e.y) * a;
                    ez = e.z + (e2.z - e.z) * a;
                    break;
                }
            }
            marks.push_back({ ex, ey, ez, e.player, false, e.name, e.yaw, 0.f });
        }
        marks.push_back({ pX, pY, pZ, true, true, L"", pYaw, 0.f });
        for (auto& mk : marks) {
            Proj3D p = project3D(cam, iw, ih, mk.wx, mk.wy, mk.wz);
            mk.depth = p.ok ? p.depth : -1.f;
        }
        std::sort(marks.begin(), marks.end(), [](Mark const& l, Mark const& r) { return l.depth > r.depth; });

        for (auto const& mk : marks) {
            if (mk.depth <= 0.f) continue;
            P foot = project(mk.wx, mk.wy, mk.wz);
            P head = project(mk.wx, mk.wy + 1.8f, mk.wz);
            if (!foot.depth) continue;
            // behind a hill or a forest: mobs vanish, players (and always the recorded player) stay as a faint figure so
            // that nobody is lost
            const bool seen = foot.visible || head.visible;
            if (!seen && !mk.player) continue;
            const float al = fade(foot.depth) * (seen ? 1.f : (mk.self ? 0.55f : 0.32f));
            const float h = std::max(S(5.f), std::fabs(foot.s.y - head.s.y));
            const float w = h * 0.42f;
            Rect body(head.s.x - w * 0.5f, std::min(foot.s.y, head.s.y), head.s.x + w * 0.5f, std::min(foot.s.y, head.s.y) + h);
            Col fill = mk.self ? pal.accent : (mk.player ? pal.green : withAlpha(pal.orange, 0.95f));
            fill = withAlpha(fill, al);
            ui.shadow(body, w * 0.5f, S(6.f), S(2.f), Col(0.f, 0.f, 0.f, 0.30f * al));
            ui.rrect(body, w * 0.5f, fill);
            if (mk.player || mk.self) ui.rrectStroke(body, w * 0.5f, Col(1.f, 1.f, 1.f, 0.9f * al), std::max(1.f, S(1.2f)));
            if (mk.self) {
                // a short line out of the head: where the recorded player is looking
                const float yw = mk.yaw * kDeg;
                P nose = project(mk.wx - std::sin(yw) * 2.2f, mk.wy + 1.5f, mk.wz + std::cos(yw) * 2.2f);
                if (nose.depth > 0.f) ui.line(Vec2(head.s.x, body.top + h * 0.2f), nose.s, Col(1.f, 1.f, 1.f, 0.95f), std::max(S(1.6f), w * 0.18f), true);
            }
            if (mk.player && !mk.self && !mk.name.empty() && foot.depth < 75.f && h >= S(14.f)) {
                ui.text(Rect(body.centerX() - S(70.f), body.top - S(18.f), body.centerX() + S(70.f), body.top - S(2.f)), mk.name,
                        TextStyle(Font::Semibold, S(11.f), Col(1.f, 1.f, 1.f, 0.95f * al), HAlign::Center, VAlign::Bottom));
            }
        }

        // a compass: which way the camera looks
        {
            const float cx = canvas.right - S(46.f), cy = canvas.top + S(76.f), r = S(22.f);
            ui.circle({ cx, cy }, r, Col(0.f, 0.f, 0.f, 0.28f));
            ui.circleStroke({ cx, cy }, r, Col(1.f, 1.f, 1.f, 0.30f), std::max(1.f, S(1.f)));
            // north is -Z. In the camera's frame (forward / right) it lies at (-cos yaw, sin yaw), so the needle is drawn
            // that far from the centre (screen y grows downwards)
            const Vec2 n(cx + std::sin(camYaw * kDeg) * r * 0.62f, cy + std::cos(camYaw * kDeg) * r * 0.62f);
            ui.line({ cx, cy }, n, pal.red, S(2.4f), true);
            ui.circle(n, S(2.6f), pal.red);
        }
    }

} // namespace ios
