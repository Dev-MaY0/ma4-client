#pragma once
#include "client/event/Event.h"
#include "client/event/Listener.h"
#include <atomic>
#include <cstdint>
#include <set>
#include <string>

/// A "Replay" button drawn over Minecraft's home (title) screen. Pressing it opens the ma4 menu on the Replay page, where
/// the recordings are listed and "Open in Minecraft" turns one into a world.
///
/// How it works (no game UI is touched):
///  - RenderLayerEvent tells which screens the game draws this frame (the root control name of every ScreenView). The home
///    screen is "start_screen"; the button is only drawn while it is the top screen.
///  - RenderOverlayEvent (the Direct2D overlay, once per frame) draws the button with the iOS toolkit.
///  - ClickEvent: a left press that lands on the button is swallowed so the game does not click through it.
/// The cursor position is read from Win32 (GetCursorPos + ScreenToClient), which does not depend on SDK offsets.
class HomeReplayButton : public Listener {
public:
    HomeReplayButton();

    [[nodiscard]] bool shouldListen() override;

private:
    void onRenderLayer(Event& ev);
    void onRenderOverlay(Event& ev);
    void onClick(Event& ev);

    /// True when the cursor is inside the button of the last drawn frame.
    [[nodiscard]] bool cursorOnButton() const;
    [[nodiscard]] bool clientCursor(float& x, float& y) const;
    void openReplayPage();

    // written by the render layer hook, read by the overlay (one frame apart, same thread in practice)
    bool startSeen_ = false;     // "start_screen" was drawn since the last overlay frame
    std::string lastScreen_;     // the last (top most) screen drawn since the last overlay frame
    std::set<std::string> loggedScreens_;

    // button state shared between the input hook and the overlay
    std::atomic<bool> visible_ { false }; // the button was drawn last frame (so presses may land on it)
    std::atomic<float> rect_[4] = {};     // left, top, right, bottom of the button in client pixels
    std::atomic<bool> held_ { false };    // left button is down (a press that started on the button)
    std::atomic<bool> pressEdge_ { false };
    std::atomic<bool> releaseEdge_ { false };
    std::atomic<bool> captured_ { false }; // the press that is in progress started on the button
};
