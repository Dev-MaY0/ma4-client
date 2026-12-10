#include "pch.h"
#include "GameCore.h"

#include "Platform_GameCore.h"

namespace {
    // The game window of this process: the largest visible top-level window it owns.
    struct WindowSearch {
        DWORD pid;
        HWND best = nullptr;
        long long bestArea = 0;
    };

    BOOL CALLBACK enumWindows(HWND hwnd, LPARAM lParam) {
        auto* s = reinterpret_cast<WindowSearch*>(lParam);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        if (pid != s->pid || !IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
        RECT rc {};
        if (!GetWindowRect(hwnd, &rc)) return TRUE;
        const long long area = static_cast<long long>(rc.right - rc.left) * (rc.bottom - rc.top);
        if (area > s->bestArea) {
            s->bestArea = area;
            s->best = hwnd;
        }
        return TRUE;
    }

    // Stand-in for the game's own GameCore object (only `hwnd` is read from it) when the object cannot be located:
    // the field layout is a made-up class anyway, see GameCore.h.
    alignas(16) char g_shim[0x400] = {};
}

SDK::GameCore* SDK::GameCore::get() {
    if (auto* platform = SDK::Platform_GameCore::get()) {
        if (auto* core = platform->getGameCore()) return core;
    }

    // 1.26.70: the application object no longer leads to the window (offsets of 1.26.65 do not fit): find the window itself
    auto* shim = reinterpret_cast<GameCore*>(g_shim);
    if (!shim->hwnd || !IsWindow(shim->hwnd)) {
        WindowSearch s { GetCurrentProcessId() };
        EnumWindows(enumWindows, reinterpret_cast<LPARAM>(&s));
        shim->hwnd = s.best;
    }
    return shim;
}
