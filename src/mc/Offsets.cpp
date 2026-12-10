#include "pch.h"
#include "Offsets.h"

#include <atomic>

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
