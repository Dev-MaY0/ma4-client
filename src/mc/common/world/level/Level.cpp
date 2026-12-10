#include "pch.h"
#include "Level.h"

void SDK::Level::playSoundEvent(std::string const& text, Vec3 const& pos, float vol, float pitch) {
    float unk[4] {};
    memory::callVirtual<void>(this, 0xBD, text, pos, vol, pitch, unk);
}

std::vector<SDK::Actor*> SDK::Level::getRuntimeActorList() {
    std::vector<Actor*> list;

    // The native method returns the vector by value through the hidden output buffer in RDX.
    memory::callVirtual<void, std::vector<Actor*>&>(this, 0x145, list);
    return list;
}

std::unordered_map<UUID, SDK::PlayerListEntry>* SDK::Level::getPlayerList() {
    // 1.26.70: the map pointer moved from 0x4E8 to 0x4E0 (vtable slot 0x13F returns it too)
    return *reinterpret_cast<std::unordered_map<UUID, SDK::PlayerListEntry>**>(reinterpret_cast<uintptr_t>(this) +
                                                                               SDK::layout::pick(0x4E8, 0x4E0));
}

SDK::HitResult* SDK::Level::getHitResult() {
    return memory::callVirtual<HitResult*>(this, 0x14F);
}

SDK::HitResult* SDK::Level::getLiquidHitResult() {
    return memory::callVirtual<HitResult*>(this, 0x150);
}

bool SDK::Level::isClientSide() {
    return memory::callVirtual<bool>(this, 0x13E);
}

const std::string& SDK::Level::getLevelName() {
    return levelData->levelName;
}
