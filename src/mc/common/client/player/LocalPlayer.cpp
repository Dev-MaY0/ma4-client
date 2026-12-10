#include "pch.h"

void SDK::LocalPlayer::applyTurnDelta(const Vec2& delta) {
    if (!Signatures::LocalPlayer_applyTurnDelta.result) return; // signature not found on this game version
    reinterpret_cast<void (*)(LocalPlayer*, const Vec2&)>(Signatures::LocalPlayer_applyTurnDelta.result)(this, delta);
}
