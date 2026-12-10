#include "pch.h"
#include "MinecraftGame.h"
#include "mc/Addresses.h"
#include "GameLocator.h"

namespace {
    struct ClientInterface {
        void* clientInterface;
        void* unk;
        std::shared_ptr<SDK::ClientInstance> clientInstance;
    };

    static_assert(offsetof(ClientInterface, clientInstance) == 0x10);
    static_assert(sizeof(ClientInterface) == 0x20);
}

bool SDK::MinecraftGame::isCursorGrabbed() {
    return hat::member_at<bool>(this, layout::pick(0x1F8, 0x200));
}

SDK::FontRepository* SDK::MinecraftGame::getFontRepository() {
    return hat::member_at<FontRepository*>(this, layout::pick(0x758, 0x760));
}

SDK::ClientInstance* SDK::MinecraftGame::getPrimaryClientInstance() {
    // the offset of the map moved between game versions (0x9D0 in 1.26.65, 0x9F8 in 1.26.70): GameLocator finds it
    const size_t mapOffset = GameLocator::clientMapOffset();
    if (!mapOffset || GameLocator::minecraftGame() != reinterpret_cast<uintptr_t>(this)) return nullptr;
    const auto& clients = hat::member_at<std::map<uint8_t, ClientInterface>>(this, mapOffset);
    const auto primary = clients.find(0);
    if (primary == clients.end()) return nullptr;
    auto* entry = primary->second.clientInstance.get();
    return reinterpret_cast<ClientInstance*>(
        GameLocator::clientInstanceObject(reinterpret_cast<uintptr_t>(entry), reinterpret_cast<uintptr_t>(this)));
}
