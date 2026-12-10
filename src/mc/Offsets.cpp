#include "pch.h"
#include "Offsets.h"
#include "Layout.h"

#include <atomic>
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

bool SDK::layout::moduleVerified(std::string_view name) {
    if (!gen70) return true;
    // Modules checked on Minecraft 1.26.70 (singleplayer). Add a name here only after it was run in the game.
    static const std::unordered_set<std::string_view> kVerified {
        // These only draw / count things the game does not own (frame times, clicks, the clock, the media session) or, for the
        // replay recorder, go through the packet hooks, so they do not depend on game struct offsets.
        "Clock", "FPS", "CPS", "FrameTimeDisplay", "SpotifyHUD", "Replay",
    };
    return kVerified.count(name) != 0;
}
