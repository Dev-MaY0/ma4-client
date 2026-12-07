#include "pch.h"
#include "HomeReplayButton.h"
#include <mutex>
#include "client/Ma4.h"
#include "client/render/Renderer.h"
#include "client/event/Eventing.h"
#include "client/event/events/ClickEvent.h"
#include "client/event/events/RenderLayerEvent.h"
#include "client/event/events/RenderOverlayEvent.h"
#include "client/localization/LocalizeString.h"
#include "client/misc/ReplayStore.h"
#include "client/screen/ScreenManager.h"
#include "client/screen/ios/IosBridge.h"
#include "client/screen/ios/IosCards.h"
#include "mc/common/client/game/GameCore.h"
#include "mc/common/client/gui/controls/VisualTree.h"
#include "mc/common/client/gui/controls/UIControl.h"

namespace {
    std::mutex g_frameMutex; // guards startSeen_ / lastScreen_ (the layer hook and the overlay may run on different threads)

    constexpr char kHomeScreen[] = "start_screen";
}

HomeReplayButton::HomeReplayButton() {
    auto& ev = Eventing::get();
    ev.listen<RenderLayerEvent, &HomeReplayButton::onRenderLayer>(this, 0, true);
    ev.listen<RenderOverlayEvent, &HomeReplayButton::onRenderOverlay>(this, 0, true);
    // before the menu screens (priority 1 - 4), so a press on the button never reaches them
    ev.listen<ClickEvent, &HomeReplayButton::onClick>(this, 5, true);
}

bool HomeReplayButton::shouldListen() {
    return !Ma4::get().isEjectQueued();
}

void HomeReplayButton::onRenderLayer(Event& evG) {
    auto& ev = reinterpret_cast<RenderLayerEvent&>(evG);
    auto* view = ev.getScreenView();
    if (!view || !view->visualTree || !view->visualTree->rootControl) return;

    std::string const& name = view->visualTree->rootControl->name;
    if (name.empty() || name.size() > 80) return;

    std::lock_guard<std::mutex> lock(g_frameMutex);
    // The name of every screen the game draws is written to the log once: the home screen's name is the one thing this
    // feature cannot verify offline, and the log shows the real one if "start_screen" is wrong for a game version.
    if (loggedScreens_.size() < 48 && loggedScreens_.insert(name).second) {
        Logger::Info("HomeReplayButton: screen drawn: {}", name);
    }

    // overlays that sit on top of every screen do not count as "another screen"
    if (name == "debug_screen" || name.find("toast") != std::string::npos) return;

    if (name == kHomeScreen) startSeen_ = true;
    lastScreen_.assign(name);
}

bool HomeReplayButton::clientCursor(float& x, float& y) const {
    auto* core = SDK::GameCore::get();
    if (!core || !core->hwnd) return false;
    if (GetForegroundWindow() != core->hwnd) return false;

    POINT p {};
    RECT cr {};
    if (!GetCursorPos(&p) || !ScreenToClient(core->hwnd, &p) || !GetClientRect(core->hwnd, &cr)) return false;

    const float cw = static_cast<float>(cr.right - cr.left);
    const float ch = static_cast<float>(cr.bottom - cr.top);
    if (!(cw > 8.f && ch > 8.f)) return false;

    // the renderer draws in the pixels of the back buffer, which normally equal the client area
    auto ss = Ma4::getRenderer().getScreenSize();
    x = static_cast<float>(p.x) * (ss.width > 8.f ? ss.width / cw : 1.f);
    y = static_cast<float>(p.y) * (ss.height > 8.f ? ss.height / ch : 1.f);
    return true;
}

bool HomeReplayButton::cursorOnButton() const {
    float x = 0.f, y = 0.f;
    if (!clientCursor(x, y)) return false;
    return x >= rect_[0].load() && x < rect_[2].load() && y >= rect_[1].load() && y < rect_[3].load();
}

void HomeReplayButton::onClick(Event& evG) {
    auto& ev = reinterpret_cast<ClickEvent&>(evG);
    if (ev.getClickType() != ClickEvent::ClickType::Left) return;

    if (ev.isDown()) {
        if (visible_.load() && cursorOnButton()) {
            captured_ = true;
            held_ = true;
            pressEdge_ = true;
            releaseEdge_ = false;
            ev.setCancelled(true);
        }
    } else if (captured_.exchange(false)) {
        // the matching release: swallowed too, and handed to the next frames (the toolkit needs one frame with the
        // button down and one with it up to see a click)
        releaseEdge_ = true;
        ev.setCancelled(true);
    }
}

void HomeReplayButton::openReplayPage() {
    Ma4::getScreenManager().get<ClickGUI>().openReplaySection();
}

void HomeReplayButton::onRenderOverlay(Event&) {
    bool onHome = false;
    {
        std::lock_guard<std::mutex> lock(g_frameMutex);
        onHome = startSeen_ && lastScreen_ == kHomeScreen;
        startSeen_ = false;
        lastScreen_.clear();
    }

    auto hide = [&]() {
        visible_ = false;
        held_ = false;
        captured_ = false;
        pressEdge_ = false;
        releaseEdge_ = false;
    };

    auto& ma4 = Ma4::get();
    const int anchor = ma4.getHomeReplayAnchor();
    auto& rend = Ma4::getRenderer();
    if (!onHome || anchor <= 0 || ma4.isEjectQueued() || Ma4::getScreenManager().getActiveScreen() ||
        !rend.hasInitialized() || !rend.getDeviceContext()) {
        hide();
        return;
    }
    auto ss = rend.getScreenSize();
    if (!(ss.width > 8.f && ss.height > 8.f)) {
        hide();
        return;
    }

    try {
        float mx = -10000.f, my = -10000.f;
        if (!clientCursor(mx, my)) mx = my = -10000.f; // no cursor over the game window: nothing is hovered

        const bool pressedNow = pressEdge_.exchange(false);
        ios::Input in;
        in.mouse.x = mx;
        in.mouse.y = my;
        in.down = held_.load();
        in.pressed = pressedNow;
        in.dt = rend.getDeltaTime() * 0.017f;

        auto& ui = ios::beginGameFrame(in);

        ios::HomeButtonData d;
        d.label = LocalizeString::get("client.ui.clickGui.replay.name").value();
        d.count = static_cast<int>(ReplayStore::get().list().size());
        d.anchor = anchor;

        ios::Rect r;
        const bool clicked = ios::drawHomeReplayButton(ui, ios::Rect(0.f, 0.f, ss.width, ss.height), d,
                                                       ios::Ui::hashId("ma4.home.replay"), &r);
        ui.endFrame();

        rect_[0] = r.left;
        rect_[1] = r.top;
        rect_[2] = r.right;
        rect_[3] = r.bottom;
        visible_ = true;

        // apply a pending release one frame after the press frame
        if (!pressedNow && releaseEdge_.exchange(false)) held_ = false;

        if (clicked) {
            held_ = false;
            captured_ = false;
            openReplayPage();
        }
    } catch (std::exception const& e) {
        static int failures = 0;
        if (++failures <= 3) Logger::Warn("HomeReplayButton: frame failed: {}", e.what());
        ios::Ui::get().endFrame();
        hide();
    } catch (...) {
        ios::Ui::get().endFrame();
        hide();
    }
}
