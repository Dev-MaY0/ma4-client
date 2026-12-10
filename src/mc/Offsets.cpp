#include "pch.h"
#include "Offsets.h"
#include "Layout.h"

#include <atomic>
#include <mutex>
#include <string>
#include <filesystem>
#include <unordered_set>

#include "mc/common/client/game/ClientInstance.h"
#include "mc/common/client/game/GameLocator.h"
#include "util/Logger.h"

size_t SDK::offsets::playerPacketSender(const void* player) {
    static std::atomic<size_t> found { 0 };
    if (const size_t cached = found.load()) return cached;
    auto* ci = ClientInstance::get();
    if (!ci || !player) return 0;
    const auto sender = reinterpret_cast<uintptr_t>(ci->packetSender);
    constexpr size_t kFrom = 0x300, kTo = 0x1400;
    if (!sender || !GameLocator::readable(player, kTo)) return 0;
    const auto q = static_cast<const uintptr_t*>(player);
    for (size_t i = kFrom / 8; i < kTo / 8; ++i) {
        if (q[i] == sender) {
            found = i * 8;
            Logger::Info("Offsets: Player::packetSender is at +0x{:X}", i * 8);
            return i * 8;
        }
    }
    return 0;
}

bool SDK::layout::gen70 = false;

void SDK::layout::setGameVersion(int major, int minor, int build) {
    gen70 = major > 1 || (major == 1 && (minor > 26 || (minor == 26 && build >= 70)));
}

namespace {
    std::mutex g_devMutex;
    std::string g_devAllowed;
}

void SDK::layout::devAllow(std::string_view name) {
    std::lock_guard lk(g_devMutex);
    g_devAllowed = std::string(name);
}

bool SDK::layout::devMode() {
    // Developer switch: every module may run (the module soak in client/misc/ModuleSoak.cpp uses it to find the ones that crash)
    static const bool devAll = [] {
        wchar_t* base = nullptr;
        size_t len = 0;
        bool found = false;
        if (_wdupenv_s(&base, &len, L"LOCALAPPDATA") == 0 && base) {
            std::error_code ec;
            found = std::filesystem::exists(std::filesystem::path(base) / L"ma4" / L"modules-all.flag", ec);
            free(base);
        }
        return found;
    }();
    return devAll;
}

bool SDK::layout::moduleVerified(std::string_view name) {
    if (!gen70) return true;
    if (devMode()) {
        std::lock_guard lk(g_devMutex);
        // g_devAllowed is one module name or a comma separated list (`modset A,B,C`)
        if (name == g_devAllowed) return true;
        const std::string list = "," + g_devAllowed + ",";
        if (list.find("," + std::string(name) + ",") != std::string::npos) return true;
    }
    // Modules checked on Minecraft 1.26.70 (singleplayer). Add a name here only after it was run in the game.
    static const std::unordered_set<std::string_view> kVerified {
        // Run in the game and the output was looked at (screenshots, values compared with the game's own readout):
        "Clock", "FPS", "CPS", "FrameTimeDisplay", "SpotifyHUD", "Replay", "PingDisplay", "Keystrokes", "SpeedDisplay", "Direction",
        "CustomCoordinates", "DebugInfo", "PlayerList", "ComboCounter", "ReachDisplay", "ItemCounter", "EnvironmentChanger",
        // Enabled in the game for several seconds (module soak, `modsoak`) without a crash or a caught fault; what they draw or
        // change was not compared with the game (no armor / bow / mobs / blocks in the sky world used for the checks, or a
        // multiplayer-only input). Faults inside a module's event handlers switch the module off (`Module::onListenerFault`).
        "Zoom", "Gyro", "Fullbright", "MotionBlur", "ServerDisplay", "ToggleSprintSneak", "BowIndicator", "GUIScaleChanger",
        "CinematicCamera", "HealthWarning", "BreakProgress", "BehindYou", "ArmorHUD", "Hitboxes", "BlockOutline",
        "MovableScoreboard", "Nickname", "MovableBossbar", "ThirdPersonNametag", "CommandShortcuts", "TextHotkey", "Freelook",
        "MovableCoordinates", "WAILA", "AutoGG", "HiveTranslate", "BlockGame", "SkinStealer", "KillNotification", "AutoReQ",
        "DiscordPresence",
        // Not listed on purpose: Paperdoll (draws nothing on 1.26.70) and ChunkBorders (no lines drawn in the checks).
    };
    return kVerified.count(name) != 0;
}
