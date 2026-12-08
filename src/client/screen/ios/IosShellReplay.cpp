// Replay pages of the iOS shell: recorder card + recordings list, the controls card of a replay that is playing inside the
// game (seek bar, transport, speed, camera) and the detail page of one recording (Play now / delete).
#include "IosShell.h"
#include "IosShellCommon.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ios {

    namespace {
        std::wstring mmss(float secs) {
            int s = static_cast<int>(secs);
            wchar_t b[32];
            swprintf(b, 32, L"%02d:%02d", s / 60, s % 60);
            return b;
        }
    } // namespace


    namespace {
        // Controls of a packet replay that is playing inside the real game: seek bar, transport, speed, camera, stop.
        float drawPacketCard(Ui& ui, Frame& f, float x, float y, float w, bool interactive) {
            auto S = [&](float v) { return ui.S(v); };
            const Palette& pal = ui.pal;
            auto& pb = f.replay.packet;
            const bool active = pb.active;
            const float h = active ? S(198.f) : S(76.f);
            Rect card(x, y, x + w, y + h);
            drawCard(ui, card);
            ui.beginCard(card, S(kGroupR));

            Rect tile(card.left + S(16.f), card.top + S(16.f), card.left + S(16.f) + S(44.f), card.top + S(16.f) + S(44.f));
            ui.iconTile(tile, pal.indigo, active && pb.playing ? Glyph::Play : Glyph::Pause);
            std::wstring title = active ? pb.name : L"\u8AAD\u307F\u8FBC\u307F\u4E2D...";
            wchar_t spd[24];
            swprintf(spd, 24, L"%g\u00D7", pb.speed);
            std::wstring sub = active ? mmss(pb.time) + L" / " + mmss(pb.duration) + L"  \u00B7  " + spd
                                      : L"\u30D1\u30B1\u30C3\u30C8\u30EA\u30D7\u30EC\u30A4";
            ui.text(Rect(tile.right + S(14.f), card.top + S(16.f), card.right - S(16.f), card.top + S(38.f)), title,
                    TextStyle(Font::Semibold, S(18.f), pal.label, HAlign::Leading, VAlign::Center));
            ui.text(Rect(tile.right + S(14.f), card.top + S(40.f), card.right - S(16.f), card.top + S(60.f)), sub,
                    TextStyle(Font::Regular, S(14.f), pal.secondaryLabel, HAlign::Leading, VAlign::Center));
            if (!active) {
                ui.endCard();
                return h;
            }

            // seek bar
            {
                Rect track(card.left + S(20.f), card.top + S(86.f) - S(2.f), card.right - S(20.f), card.top + S(86.f) + S(2.f));
                float v = std::min(pb.time, std::max(pb.duration, 0.1f));
                if (ui.slider(Ui::hashId("pk.seek"), track, v, 0.f, std::max(pb.duration, 0.1f), 0.1f) && pb.seek) {
                    pb.seek(static_cast<double>(v));
                }
                // markers set while recording: a small flag tick above the track, a press on it jumps there
                for (size_t i = 0; i < pb.markers.size(); ++i) {
                    const float u = std::clamp(pb.markers[i] / std::max(pb.duration, 0.1f), 0.f, 1.f);
                    const float mx = track.left + (track.getWidth()) * u;
                    Rect hit(mx - S(9.f), track.top - S(20.f), mx + S(9.f), track.top - S(4.f));
                    auto cr = ui.click(Ui::hashId("pk.mark") ^ (static_cast<uint64_t>(i + 1) * 0x9E3779B97F4A7C15ull), hit, interactive);
                    ui.glyph(Glyph::Flag, hit, cr.pressed ? pal.label : pal.accent, 1.f);
                    if (cr.clicked && pb.seek) pb.seek(static_cast<double>(pb.markers[i]));
                }
            }

            // transport + speed
            const float ry = card.top + S(106.f);
            const float bh = S(34.f);
            float bx = card.left + S(16.f);
            auto btn = [&](const char* key, std::wstring const& label, float bw) {
                Rect r(bx, ry, bx + bw, ry + bh);
                bx += bw + S(8.f);
                return ui.button(Ui::hashId(key), r, label, ButtonKind::Tinted, 15.f, interactive);
            };
            if (btn("pk.back", L"\u221210\u79D2", S(76.f)) && pb.skip) pb.skip(-10.0);
            if (btn("pk.play", pb.playing ? L"\u4E00\u6642\u505C\u6B62" : L"\u518D\u751F", S(104.f)) && pb.setPlaying) pb.setPlaying(!pb.playing);
            if (btn("pk.fwd", L"+10\u79D2", S(76.f)) && pb.skip) pb.skip(10.0);

            {
                const float speeds[4] = { 0.5f, 1.f, 2.f, 4.f };
                int cur = 1;
                float best = 1e9f;
                for (int i = 0; i < 4; ++i) {
                    float d = std::fabs(speeds[i] - pb.speed);
                    if (d < best) {
                        best = d;
                        cur = i;
                    }
                }
                Rect sr(card.right - S(16.f) - S(200.f), ry, card.right - S(16.f), ry + bh);
                int sel = ui.segmented(Ui::hashId("pk.speed"), sr, { L"0.5\u00D7", L"1\u00D7", L"2\u00D7", L"4\u00D7" }, cur);
                if (sel != cur && interactive && pb.setSpeed) pb.setSpeed(speeds[sel]);
            }

            // camera follow + stop
            const float by = card.top + S(156.f);
            ui.text(Rect(card.left + S(20.f), by, card.left + S(150.f), by + S(30.f)),
                    L"\u8A18\u9332\u8005\u3092\u8FFD\u5F93",
                    TextStyle(Font::Regular, S(15.f), pb.hasSelf ? pal.label : pal.tertiaryLabel, HAlign::Leading, VAlign::Center));
            Rect sw(card.left + S(156.f), by + S(15.f) - S(kSwitchH * 0.5f), card.left + S(156.f) + S(kSwitchW), by + S(15.f) + S(kSwitchH * 0.5f));
            bool follow = pb.follow;
            if (ui.toggle(Ui::hashId("pk.follow"), sw, follow, interactive && pb.hasSelf) && pb.setFollow) pb.setFollow(follow);

            Rect stopR(card.right - S(16.f) - S(96.f), by, card.right - S(16.f), by + S(32.f));
            if (ui.button(Ui::hashId("pk.stop"), stopR, L"\u505C\u6B62", ButtonKind::Tinted, 15.f, interactive) && pb.stop) pb.stop();
            ui.endCard();
            return h;
        }
    } // namespace

    // ---------------------------------------------------------------------------------- recorder + list
    float Shell::drawReplayRoot(Ui& ui, Frame& f, float x, float y, float w, Rect const& view, bool interactive) {
        auto S = [&](float v) { return ui.S(v); };
        const Palette& pal = ui.pal;
        ReplayHost& rp = f.replay;

        if (rp.packet.active || rp.packet.loading) y += drawPacketCard(ui, f, x, y, w, interactive) + S(22.f);

        // ---- recorder card
        const float rowH = S(84.f);
        const float cardH = rowH + (rp.recording ? S(kRowH) : 0.f);
        Rect card(x, y, x + w, y + cardH);
        drawCard(ui, card);
        ui.beginCard(card, S(kGroupR));

        Rect tile(card.left + S(16.f), card.top + rowH * 0.5f - S(24.f), card.left + S(16.f) + S(48.f),
                  card.top + rowH * 0.5f + S(24.f));
        float pulse = 1.f;
        if (rp.recording) pulse = 0.7f + 0.3f * std::sin(rp.recordingSeconds * 5.f);
        ui.iconTile(tile, rp.recording ? mulAlpha(pal.red, pulse) : pal.gray, Glyph::Record);

        std::wstring title = rp.recording ? f.str.recordingNow : f.str.recorder;
        std::wstring sub;
        if (rp.recording) {
            sub = mmss(rp.recordingSeconds);
            if (rp.recordingMarkers > 0) {
                std::wstring mk = f.str.markersCount;
                size_t p = mk.find(L"%d");
                if (p != std::wstring::npos) mk.replace(p, 2, std::to_wstring(rp.recordingMarkers));
                sub += L"  \u00B7  " + mk;
            }
        } else {
            sub = f.str.recordReady;
        }

        std::wstring btnLabel = rp.recording ? f.str.stopRecording : f.str.startRecording;
        float bw = std::max(S(120.f), ui.textWidth(btnLabel, TextStyle(Font::Semibold, S(16.f), pal.label)) + S(64.f));
        Rect btn(card.right - S(16.f) - bw, card.top + rowH * 0.5f - S(18.f), card.right - S(16.f),
                 card.top + rowH * 0.5f + S(18.f));

        Rect labelR(tile.right + S(14.f), card.top, btn.left - S(12.f), card.top + rowH);
        float blockH = S(22.f) + S(2.f) + S(18.f);
        float top = labelR.centerY() - blockH * 0.5f;
        ui.text(Rect(labelR.left, top, labelR.right, top + S(22.f)), title,
                TextStyle(Font::Semibold, S(18.f), pal.label, HAlign::Leading, VAlign::Center));
        ui.text(Rect(labelR.left, top + S(24.f), labelR.right, top + S(24.f) + S(18.f)), sub,
                TextStyle(Font::Regular, S(14.f), pal.secondaryLabel, HAlign::Leading, VAlign::Center));

        {
            uint64_t id = Ui::hashId("rec.toggle");
            auto cr = ui.click(id, btn, interactive);
            float pr = clamp01(ui.pressSpring(id ^ 0x1ull, cr.pressed));
            float hot = ui.anim(id ^ 0x2ull, cr.hovered ? 1.f : 0.f, 0.08f);
            ui.pushScale(btn, 1.f + 0.07f * pr);
            GlassStyle gs;
            gs.tint = withAlpha(pal.red, 0.93f);
            gs.backing = 0.f;
            gs.press = pr;
            gs.lift = hot;
            ui.glass(btn, btn.getHeight() * 0.5f, gs);
            ui.glyph(rp.recording ? Glyph::Stop : Glyph::Record,
                     Rect(btn.left + S(14.f), btn.centerY() - S(9.f), btn.left + S(14.f) + S(18.f), btn.centerY() + S(9.f)),
                     Col(1.f, 1.f, 1.f, 1.f), 1.f);
            ui.text(Rect(btn.left + S(30.f), btn.top, btn.right - S(8.f), btn.bottom), btnLabel,
                    TextStyle(Font::Semibold, S(16.f), Col(1.f, 1.f, 1.f, 1.f), HAlign::Center, VAlign::Center));
            ui.popScale();
            if (cr.clicked && rp.toggleRecording) rp.toggleRecording();
        }

        if (rp.recording) {
            Rect mr(card.left, card.top + rowH, card.right, card.bottom);
            ui.hairlineH(mr.left + S(16.f), mr.right, mr.top, pal.separator);
            uint64_t id = Ui::hashId("rec.marker");
            auto cr = ui.click(id, mr, interactive);
            if (cr.pressed) ui.fillCell(mr, pal.cellPressed);
            float tw = ui.textWidth(f.str.addMarker, TextStyle(Font::Regular, S(17.f), pal.accent));
            float cx = mr.centerX();
            ui.glyph(Glyph::Flag,
                     Rect(cx - tw * 0.5f - S(30.f), mr.centerY() - S(10.f), cx - tw * 0.5f - S(10.f), mr.centerY() + S(10.f)),
                     pal.accent, 1.f);
            ui.text(Rect(cx - tw * 0.5f - S(4.f), mr.top, cx + tw * 0.5f + S(8.f), mr.bottom), f.str.addMarker,
                    TextStyle(Font::Regular, S(17.f), pal.accent, HAlign::Leading, VAlign::Center));
            if (cr.clicked && rp.addMarker) rp.addMarker();
        }
        ui.endCard();
        y = card.bottom + S(26.f);

        // ---- recordings
        ui.text(Rect(x + S(16.f), y, x + w, y + S(20.f)), f.str.recordings,
                TextStyle(Font::Regular, S(13.f), pal.secondaryLabel, HAlign::Leading, VAlign::Center));
        y += S(24.f);

        if (rp.list.empty()) {
            Rect empty(x, y, x + w, y + S(120.f));
            drawCard(ui, empty);
            ui.text(Rect(empty.left, empty.top + S(26.f), empty.right, empty.top + S(56.f)), f.str.noRecordings,
                    TextStyle(Font::Semibold, S(18.f), pal.secondaryLabel, HAlign::Center, VAlign::Center));
            ui.text(Rect(empty.left + S(24.f), empty.top + S(58.f), empty.right - S(24.f), empty.bottom - S(14.f)),
                    f.str.noRecordingsHint,
                    TextStyle(Font::Regular, S(14.f), pal.tertiaryLabel, HAlign::Center, VAlign::Top, true));
            return empty.bottom + S(24.f);
        }

        const float lrh = S(64.f);
        Rect list(x, y, x + w, y + lrh * static_cast<float>(rp.list.size()));
        drawCard(ui, list);
        ui.beginCard(list, S(kGroupR));
        for (size_t i = 0; i < rp.list.size(); ++i) {
            auto& e = rp.list[i];
            Rect rc(x, y + lrh * static_cast<float>(i), x + w, y + lrh * static_cast<float>(i + 1));
            if (rc.bottom < view.top - S(2.f) || rc.top > view.bottom + S(2.f)) continue;
            auto cr = ui.click(e.id ^ 0x4E71ull, rc, interactive);
            if (cr.pressed) ui.fillCell(rc, pal.cellPressed);
            Rect t(rc.left + S(14.f), rc.centerY() - S(19.f), rc.left + S(14.f) + S(38.f), rc.centerY() + S(19.f));
            ui.iconTile(t, pal.indigo, Glyph::Play);
            float th = S(22.f), sh = S(17.f);
            float tp = rc.centerY() - (th + sh) * 0.5f;
            ui.text(Rect(t.right + S(13.f), tp, rc.right - S(40.f), tp + th), e.title,
                    TextStyle(Font::Medium, S(17.f), pal.label, HAlign::Leading, VAlign::Center));
            ui.text(Rect(t.right + S(13.f), tp + th, rc.right - S(40.f), tp + th + sh), e.subtitle,
                    TextStyle(Font::Regular, S(13.f), pal.secondaryLabel, HAlign::Leading, VAlign::Top));
            ui.glyph(Glyph::ChevronRight,
                     Rect(rc.right - S(24.f), rc.centerY() - S(8.f), rc.right - S(14.f), rc.centerY() + S(8.f)),
                     pal.tertiaryLabel, 1.1f);
            if (i + 1 < rp.list.size()) {
                ui.hairlineH(t.right + S(13.f), rc.right, rc.bottom - std::max(1.f, std::round(ui.scale * 0.5f)),
                             pal.separator);
            }
            if (cr.clicked) pushReplay(e.id);
        }
        ui.endCard();
        return list.bottom + S(24.f);
    }

    // ---------------------------------------------------------------------------------- detail page of one recording
    void Shell::drawReplayDetail(Ui& ui, Frame& f, Rect const& content, float offX, bool interactive) {
        auto S = [&](float v) { return ui.S(v); };
        const Palette& pal = ui.pal;
        ReplayHost& rp = f.replay;

        const ReplayEntry* entry = nullptr;
        for (auto const& e : rp.list) {
            if (e.id == detailId_) entry = &e;
        }
        if (!entry) { // deleted (or the list was rescanned without it)
            detailOpen_ = false;
            return;
        }
        applyScroll(ui, detailScroll_, content, interactive);

        // opaque base while the page slides over the list
        {
            float pushT = ui.anim(kIdPush, detailOpen_ ? 1.f : 0.f, 0.11f);
            Rect page(content.left + offX, content.top, content.right + offX, content.bottom);
            float baseA = clamp01(1.f - pushT) * 0.98f;
            if (baseA > 0.01f) {
                ui.fillRect(page, solidBase(ui).asAlpha(baseA));
                ui.hairlineV(page.left, page.top, page.bottom, mulAlpha(pal.separator, baseA));
            }
        }
        D2D1::Matrix3x2F old;
        ui.ctx()->GetTransform(&old);
        if (std::fabs(offX) > 0.01f) {
            ui.ctx()->SetTransform(D2D1::Matrix3x2F::Translation(offX, 0.f) * D2D1::Matrix3x2F(old));
        }
        ui.pushClip(content);

        const float x = content.left + S(kMargin);
        const float w = content.getWidth() - S(kMargin) * 2.f;
        float y = content.top + S(kNavH) + S(2.f) - detailScroll_.pos;

        // ---- header card
        {
            Rect card(x, y, x + w, y + S(88.f));
            drawCard(ui, card);
            Rect tile(card.left + S(16.f), card.centerY() - S(32.f), card.left + S(16.f) + S(64.f), card.centerY() + S(32.f));
            ui.iconTile(tile, pal.indigo, Glyph::Play);
            ui.text(Rect(tile.right + S(14.f), card.centerY() - S(26.f), card.right - S(16.f), card.centerY() + S(2.f)), entry->title,
                    TextStyle(Font::Bold, S(21.f), pal.label, HAlign::Leading, VAlign::Center));
            ui.text(Rect(tile.right + S(14.f), card.centerY() + S(2.f), card.right - S(16.f), card.centerY() + S(24.f)), entry->subtitle,
                    TextStyle(Font::Regular, S(14.f), pal.secondaryLabel, HAlign::Leading, VAlign::Center));
            y = card.bottom + S(18.f);
        }

        // ---- facts
        {
            struct Fact {
                std::wstring label, value;
            };
            std::vector<Fact> facts;
            facts.push_back({ f.str.detailLength, mmss(entry->duration) });
            facts.push_back({ f.str.detailSize, entry->sizeText });
            if (entry->markers > 0) facts.push_back({ f.str.detailMarkers, std::to_wstring(entry->markers) });
            const float rh = S(kRowH);
            Rect card(x, y, x + w, y + rh * static_cast<float>(facts.size()));
            drawCard(ui, card);
            for (size_t i = 0; i < facts.size(); ++i) {
                Rect rc(card.left, card.top + rh * static_cast<float>(i), card.right, card.top + rh * static_cast<float>(i + 1));
                ui.text(Rect(rc.left + S(16.f), rc.top, rc.centerX(), rc.bottom), facts[i].label,
                        TextStyle(Font::Regular, S(17.f), pal.label, HAlign::Leading, VAlign::Center));
                ui.text(Rect(rc.centerX(), rc.top, rc.right - S(16.f), rc.bottom), facts[i].value,
                        TextStyle(Font::Regular, S(17.f), pal.secondaryLabel, HAlign::Trailing, VAlign::Center));
                if (i + 1 < facts.size()) {
                    ui.hairlineH(rc.left + S(16.f), rc.right, rc.bottom - std::max(1.f, std::round(ui.scale * 0.5f)), pal.separator);
                }
            }
            y = card.bottom + S(22.f);
        }

        // ---- play now (restarts Minecraft into the empty replay world and plays this recording there)
        if (rp.playNow) {
            Rect btn(x, y, x + w, y + S(48.f));
            if (ui.button(Ui::hashId("replay.playnow"), btn, f.str.playNow, ButtonKind::Filled, 17.f, interactive && !rp.openBusy)) {
                rp.playNow(detailId_);
            }
            y = btn.bottom + S(10.f);
            if (!rp.openStatus.empty()) {
                ui.text(Rect(x + S(8.f), y, x + w - S(8.f), y + S(36.f)), rp.openStatus,
                        TextStyle(Font::Regular, S(13.f), rp.openFailed ? pal.red : pal.secondaryLabel, HAlign::Center, VAlign::Top, true));
                y += S(40.f);
            }
            ui.text(Rect(x + S(8.f), y, x + w - S(8.f), y + S(54.f)), f.str.playNowHint,
                    TextStyle(Font::Regular, S(13.f), pal.tertiaryLabel, HAlign::Center, VAlign::Top, true));
            y += S(62.f);
        }

        // ---- delete
        {
            Rect btn(x, y, x + w, y + S(46.f));
            if (ui.button(Ui::hashId("replay.delete"), btn, f.str.deleteReplay, ButtonKind::Destructive, 16.f, interactive)) {
                if (rp.remove) rp.remove(detailId_);
                detailOpen_ = false;
            }
            y = btn.bottom + S(24.f);
        }

        const float contentH = (y + detailScroll_.pos) - content.top + S(28.f);
        detailScroll_.max = std::max(0.f, contentH - content.getHeight());
        ui.popClip();
        ui.scrollIndicator(Ui::idOf(&detailScroll_), Rect(content.left, content.top + S(kNavH), content.right, content.bottom),
                           detailScroll_.pos, detailScroll_.max, detailScroll_.moving);
        drawNavBar(ui, f, content, entry->title, std::max(0.f, detailScroll_.pos - S(46.f)), true, f.str.replay);
        ui.ctx()->SetTransform(old);
    }

} // namespace ios
