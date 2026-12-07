#include "IosShell.h"
#include "IosShellCommon.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <thread>

// The World page of the replay viewer: the blocks the recorder read are drawn as a real voxel world (IosReplayWorld.*)
// with the game's textures (IosWorldAssets.*), the recorded players and mobs stand in it, and the camera is free:
// chase (orbit the recorded player), POV (the recorded player's own eyes) or fly.
//
// The picture is made on a worker thread (the UI never waits for it) and its resolution adapts to how fast the machine
// makes it. Names / markers are drawn on top, projected with the camera the picture was rendered with.

namespace ios {

    namespace {
        uint32_t hashName(std::wstring const& s) {
            uint32_t h = 2166136261u;
            for (wchar_t c : s) h = (h ^ static_cast<uint32_t>(c)) * 16777619u;
            return h;
        }
    } // namespace

    void Shell::drawReplayWorld(Ui& ui, Strings const& str, Rect const& canvas, Rect const& view, ReplayClip& clip, ReplayFrame const& fa,
                                ReplayFrame const& fb, float a, float pX, float pY, float pZ, float pYaw, bool interactive) {
        auto S = [&](float v) { return ui.S(v); };
        const Palette& pal = ui.pal;
        constexpr float kDeg = 0.017453292519943295f;

        if (!viewer_.sceneWorld) {
            auto sw = std::make_shared<Viewer::SceneWorld>();
            sw->scene.build(clip.world);
            sw->scene.setSkins(clip.skins);
            sw->mats = buildMaterialsAsync(clip.world.palette);
            sw->models = buildModelsAsync(clip.entityTypes);
            viewer_.sceneWorld = sw;
        }
        std::shared_ptr<Viewer::SceneWorld> keep = viewer_.sceneWorld;
        Viewer::SceneWorld& sw = *keep;
        if (sw.scene.empty()) return;

        // block textures arrive from the loader thread; they are applied between two renders
        if (!sw.matsApplied && sw.mats && sw.mats->done.load(std::memory_order_acquire) && !sw.job) {
            sw.scene.setMaterials(sw.mats);
            sw.matsApplied = true;
            sw.shownKey = 0;
        }
        if (!sw.modelsApplied && sw.models && sw.models->done.load(std::memory_order_acquire) && !sw.job) {
            sw.scene.setModels(sw.models);
            sw.modelsApplied = true;
            sw.shownKey = 0;
        }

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
        const float pPitchGame = fa.pitch + (fb.pitch - fa.pitch) * a; // the game: positive looks down

        const int mode = std::clamp(viewer_.worldCam, 0, 2);
        Cam3D cam;
        cam.px = 0.5f;
        cam.py = std::clamp((view.centerY() - canvas.top) / std::max(1.f, canvas.getHeight()), 0.2f, 0.8f);
        cam.fovX = mode == 1 ? 84.f : 74.f;

        const float chaseYaw = viewer_.chase ? viewer_.tyaw + viewer_.yaw3d : viewer_.yaw3d;
        const float pitchDown = std::clamp(viewer_.pitch3d, -12.f, 82.f);
        const float dist = std::clamp(viewer_.dist3d, 2.f, 120.f);
        auto chaseCamera = [&](Cam3D& c) {
            const float yr = chaseYaw * kDeg, pr = pitchDown * kDeg;
            const float hx = viewer_.tx, hy = viewer_.ty + 1.7f, hz = viewer_.tz;
            // from the head back and up; the camera stops in front of a hill instead of going into it
            const float dx = std::sin(yr) * std::cos(pr), dy = std::sin(pr), dz = -std::cos(yr) * std::cos(pr);
            const float hit = sw.scene.cast(hx, hy, hz, dx, dy, dz, dist);
            const float d = hit < dist ? std::max(0.6f, hit - 0.45f) : dist;
            c.x = hx + dx * d;
            c.y = hy + dy * d;
            c.z = hz + dz * d;
            c.yaw = chaseYaw;
            c.pitch = -pitchDown;
        };

        if (mode == 0) {
            chaseCamera(cam);
        } else if (mode == 1) {
            cam.x = pX;
            cam.y = pY + 1.62f;
            cam.z = pZ;
            cam.yaw = pYaw + viewer_.povYaw;
            cam.pitch = std::clamp(-pPitchGame + viewer_.povPitch, -89.f, 89.f);
        } else {
            if (!viewer_.freeInit) {
                if (sw.haveShown) {
                    viewer_.freeCam = sw.shownCam;
                } else {
                    chaseCamera(viewer_.freeCam);
                }
                viewer_.freeInit = true;
            }
            Cam3D& fc = viewer_.freeCam;
            if (interactive && ui.in.move != 0) {
                const float yr = fc.yaw * kDeg, pr = fc.pitch * kDeg;
                const float fx = -std::sin(yr) * std::cos(pr), fy = std::sin(pr), fz = std::cos(yr) * std::cos(pr);
                const float rx = -std::cos(yr), rz = -std::sin(yr);
                const float sp = viewer_.freeSpeed * ((ui.in.move & kMoveFast) ? 3.5f : 1.f) * std::min(ui.dt, 0.1f);
                float mx = 0.f, my = 0.f, mz = 0.f;
                if (ui.in.move & kMoveForward) mx += fx, my += fy, mz += fz;
                if (ui.in.move & kMoveBack) mx -= fx, my -= fy, mz -= fz;
                if (ui.in.move & kMoveRight) mx += rx, mz += rz;
                if (ui.in.move & kMoveLeft) mx -= rx, mz -= rz;
                if (ui.in.move & kMoveUp) my += 1.f;
                if (ui.in.move & kMoveDown) my -= 1.f;
                fc.x += mx * sp;
                fc.y += my * sp;
                fc.z += mz * sp;
            }
            cam = fc;
            cam.px = 0.5f;
            cam.py = std::clamp((view.centerY() - canvas.top) / std::max(1.f, canvas.getHeight()), 0.2f, 0.8f);
            cam.fovX = 74.f;
        }

        // ---- who stands in the picture
        std::vector<WorldEntityDraw> ents;
        ents.reserve(fa.entities.size() + 1);
        for (auto const& e : fa.entities) {
            float ex = e.x, ey = e.y, ez = e.z, eyaw = e.yaw;
            for (auto const& e2 : fb.entities) {
                if (e2.id == e.id) {
                    ex = e.x + (e2.x - e.x) * a;
                    ey = e.y + (e2.y - e.y) * a;
                    ez = e.z + (e2.z - e.z) * a;
                    eyaw = e.yaw + (std::fmod(e2.yaw - e.yaw + 540.f, 360.f) - 180.f) * a;
                    break;
                }
            }
            WorldEntityDraw d;
            d.x = ex;
            d.y = ey;
            d.z = ez;
            d.yaw = eyaw;
            d.player = e.player;
            d.color = worldEntityColor(e.player ? hashName(e.name) : e.type, e.player);
            sw.scene.assignModel(d, e.type, e.name);
            ents.push_back(d);
        }
        {
            WorldEntityDraw me;
            me.x = pX;
            me.y = pY;
            me.z = pZ;
            me.yaw = pYaw;
            me.player = true;
            me.color = worldEntityColor(0x4D41594Fu, true);
            sw.scene.assignModel(me, 0, clip.selfName);
            const float ddx = cam.x - pX, ddy = cam.y - (pY + 0.9f), ddz = cam.z - pZ;
            me.hidden = mode == 1 || (ddx * ddx + ddy * ddy + ddz * ddz) < 0.9f * 0.9f;
            ents.push_back(me);
        }

        // ---- the picture: finished jobs are shown, a new one is started when the camera / time moved
        auto q = [](float v) { return static_cast<int64_t>(std::llround(v * 16.f)); };
        const int iw = std::clamp(static_cast<int>(canvas.getWidth() * 0.62f * sw.quality), 300, 960);
        const int ih = std::max(16, static_cast<int>(static_cast<float>(iw) * canvas.getHeight() / std::max(1.f, canvas.getWidth())));
        uint64_t key = 1469598103934665603ull;
        for (int64_t v : { q(cam.x), q(cam.y), q(cam.z), q(cam.yaw), q(cam.pitch), q(cam.py), q(cam.fovX), static_cast<int64_t>(iw), static_cast<int64_t>(ih),
                           static_cast<int64_t>(viewer_.time * 20.f), static_cast<int64_t>(sw.matsApplied ? 1 : 0), static_cast<int64_t>(sw.modelsApplied ? 1 : 0),
                           static_cast<int64_t>(mode) }) {
            key = (key ^ static_cast<uint64_t>(v)) * 1099511628211ull;
        }

        if (sw.job && sw.job->done.load(std::memory_order_acquire)) {
            auto job = sw.job;
            sw.job.reset();
            if (job->ms > 26.0) sw.quality = std::max(0.42f, sw.quality * 0.86f);
            else if (job->ms < 11.0 && sw.quality < 1.f) sw.quality = std::min(1.f, sw.quality * 1.05f);
            sw.shown = std::move(job->img);
            sw.shownCam = job->cam;
            sw.shownKey = job->key;
            sw.haveShown = true;
            sw.bitmapStale = true;
        }
        // (re)create the bitmap when there is none (first picture, size change, or the renderer dropped its resources)
        if (sw.haveShown && (!sw.bitmap || sw.bw != sw.shown.w || sw.bh != sw.shown.h || sw.bitmapStale)) {
            if (!sw.bitmap || sw.bw != sw.shown.w || sw.bh != sw.shown.h) {
                sw.bitmap.Reset();
                ComPtr<ID2D1Bitmap1> bmp;
                D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
                if (SUCCEEDED(ui.ctx()->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(sw.shown.w), static_cast<UINT32>(sw.shown.h)), nullptr, 0, props,
                                                     bmp.GetAddressOf()))) {
                    bmp.As(&sw.bitmap);
                    sw.bw = sw.shown.w;
                    sw.bh = sw.shown.h;
                }
            }
            if (sw.bitmap) {
                sw.bitmap->CopyFromMemory(nullptr, sw.shown.px.data(), static_cast<UINT32>(sw.shown.w) * 4u);
                sw.bitmapStale = false;
            }
        }
        sw.sinceRender += ui.dt;
        if (!sw.job && (key != sw.shownKey || !sw.haveShown) && sw.sinceRender >= 0.02f) {
            sw.sinceRender = 0.f;
            auto job = std::make_shared<Viewer::WorldJob>();
            job->img.resize(iw, ih);
            job->cam = cam;
            job->key = key;
            sw.job = job;
            const float maxDist = 120.f;
            const bool night = false;
            std::thread([keep, job, cam, maxDist, night, ents = std::move(ents)]() {
                const auto t0 = std::chrono::steady_clock::now();
                keep->scene.render(cam, job->img, maxDist, ents, night);
                job->ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                job->done.store(true, std::memory_order_release);
            }).detach();
        }

        if (sw.bitmap) {
            ui.ctx()->DrawBitmap(sw.bitmap.Get(), canvas.get(), 1.f, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        } else {
            ui.fillRect(canvas, Col(0.55f, 0.72f, 0.92f, 1.f));
        }
        if (!sw.haveShown) return;

        // ---- labels on top, projected with the camera the picture was rendered with
        const int pw = sw.shown.w, ph = sw.shown.h;
        const Cam3D& sc = sw.shownCam;
        const float sx = canvas.getWidth() / static_cast<float>(pw), sy = canvas.getHeight() / static_cast<float>(ph);
        auto fade = [](float depth) { return std::clamp(1.f - (depth - 45.f) / 60.f, 0.f, 1.f); };
        auto visibleAt = [&](WorldProj const& p, float slack) {
            const int ix = static_cast<int>(p.x), iy = static_cast<int>(p.y);
            if (ix < 0 || iy < 0 || ix >= pw || iy >= ph) return false;
            return sw.shown.depth[static_cast<size_t>(iy) * static_cast<size_t>(pw) + static_cast<size_t>(ix)] >= p.depth - slack;
        };

        // markers: a flag on a pole standing on the ground
        for (auto const& m : clip.markers) {
            const int g = sw.scene.surfaceAt(static_cast<int>(std::floor(m.x)), static_cast<int>(std::floor(m.z)), static_cast<int>(pY));
            WorldProj base = projectWorld(sc, pw, ph, m.x, static_cast<float>(g) + 1.f, m.z);
            WorldProj tip = projectWorld(sc, pw, ph, m.x, static_cast<float>(g) + 5.f, m.z);
            if (!base.ok || !tip.ok) continue;
            if (!visibleAt(tip, 3.f) && !visibleAt(base, 3.f)) continue;
            const float al = std::max(0.35f, fade(base.depth));
            const Vec2 b(canvas.left + base.x * sx, canvas.top + base.y * sy), t(canvas.left + tip.x * sx, canvas.top + tip.y * sy);
            const float px = (static_cast<float>(pw) * 0.5f) / std::tan(sc.fovX * 0.5f * kDeg) / base.depth * sx;
            ui.line(b, t, withAlpha(pal.orange, 0.9f * al), std::max(S(1.6f), px * 0.12f), true);
            const float fs = std::clamp(px * 2.4f, S(12.f), S(28.f));
            ui.glyph(Glyph::Flag, Rect(t.x - fs * 0.2f, t.y - fs * 0.5f, t.x + fs * 0.8f, t.y + fs * 0.5f), withAlpha(pal.orange, al), 1.0f);
        }

        // player names
        for (size_t i = 0; i < fa.entities.size(); ++i) {
            auto const& e = fa.entities[i];
            if (!e.player || e.name.empty()) continue;
            float ex = e.x, ey = e.y, ez = e.z;
            for (auto const& e2 : fb.entities) {
                if (e2.id == e.id) {
                    ex = e.x + (e2.x - e.x) * a;
                    ey = e.y + (e2.y - e.y) * a;
                    ez = e.z + (e2.z - e.z) * a;
                    break;
                }
            }
            WorldProj p = projectWorld(sc, pw, ph, ex, ey + 2.1f, ez);
            if (!p.ok || p.depth > 80.f || !visibleAt(p, 3.5f)) continue;
            const float al = std::clamp(fade(p.depth) + 0.3f, 0.f, 1.f);
            const float cx = canvas.left + p.x * sx, cy = canvas.top + p.y * sy;
            TextStyle ts(Font::Semibold, S(12.f), Col(1.f, 1.f, 1.f, 0.96f * al), HAlign::Center, VAlign::Center);
            const float w = ui.textWidth(e.name, ts) + S(16.f);
            Rect chip(cx - w * 0.5f, cy - S(22.f), cx + w * 0.5f, cy - S(2.f));
            ui.rrect(chip, chip.getHeight() * 0.5f, Col(0.f, 0.f, 0.f, 0.46f * al));
            ui.text(chip, e.name, ts);
        }

        // a compass: which way the camera looks (north is -Z)
        {
            const float cx = canvas.right - S(46.f), cy = canvas.top + S(76.f), r = S(22.f);
            ui.circle({ cx, cy }, r, Col(0.f, 0.f, 0.f, 0.28f));
            ui.circleStroke({ cx, cy }, r, Col(1.f, 1.f, 1.f, 0.30f), std::max(1.f, S(1.f)));
            const Vec2 n(cx + std::sin(sc.yaw * kDeg) * r * 0.62f, cy + std::cos(sc.yaw * kDeg) * r * 0.62f);
            ui.line({ cx, cy }, n, pal.red, S(2.4f), true);
            ui.circle(n, S(2.6f), pal.red);
        }

        // status chips: block textures still loading / how to fly
        {
            auto chipText = [&](std::wstring const& text, float yOff) {
                TextStyle ts(Font::Medium, S(12.f), Col(1.f, 1.f, 1.f, 0.95f), HAlign::Center, VAlign::Center);
                const float w = ui.textWidth(text, ts) + S(26.f);
                Rect chip(canvas.centerX() - w * 0.5f, view.bottom - S(40.f) - yOff, canvas.centerX() + w * 0.5f, view.bottom - S(12.f) - yOff);
                ui.glass(chip, chip.getHeight() * 0.5f, GlassStyle {});
                ui.text(chip, text, ts);
            };
            float off = 0.f;
            if (!sw.matsApplied) {
                chipText(str.worldLoading, off);
                off += S(36.f);
            }
            if (mode == 2) chipText(str.freeHint, off);
        }
    }

} // namespace ios
