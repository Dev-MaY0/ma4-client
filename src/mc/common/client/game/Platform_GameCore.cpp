#include "Platform_GameCore.h"
#include "GameLocator.h"

SDK::MinecraftGame* SDK::Platform_GameCore::getMinecraftGame() {
    const auto gameHolder = hat::member_at<void*>(this, 0x20);
    return gameHolder ? hat::member_at<MinecraftGame*>(gameHolder, 0x48) : nullptr;
}

SDK::GameCore* SDK::Platform_GameCore::getGameCore() {
    return hat::member_at<GameCore*>(this, 0x78);
}

SDK::Platform_GameCore* SDK::Platform_GameCore::get() {
    const auto winMain = *reinterpret_cast<void**>(Signatures::Misc::Platform_GameCore.result);
    if (!winMain) return nullptr;
    const auto platform = hat::member_at<Platform_GameCore*>(winMain, 0x8);
    // 1.26.70: the application object no longer holds a pointer here (the slot is the vtable of an embedded base): not found
    return GameLocator::inImage(reinterpret_cast<uintptr_t>(platform)) ? nullptr : platform;
}
