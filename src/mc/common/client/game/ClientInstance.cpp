#include "pch.h"
#include "ClientInstance.h"

#include "GameLocator.h"
#include "Platform_GameCore.h"

SDK::ClientInstance* SDK::ClientInstance::instance = nullptr;

SDK::ClientInstance* SDK::ClientInstance::get() {
    if (!instance) {
        // MinecraftGame is found by what is inside it (the client map), not by a chain of offsets: see GameLocator.h
        const auto mcgame = reinterpret_cast<MinecraftGame*>(GameLocator::minecraftGame());
        if (!mcgame) {
            return nullptr;
        }

        instance = mcgame->getPrimaryClientInstance();
    }
    return instance;
}

SDK::MinecraftGame* SDK::ClientInstance::__get_minecraftGame() {
    return reinterpret_cast<MinecraftGame*>(GameLocator::minecraftGame());
}

SDK::BlockSource* SDK::ClientInstance::getRegion() {
    return memory::callVirtual<BlockSource*>(this, layout::pick(0x1D, 0xC));
}

SDK::LocalPlayer* SDK::ClientInstance::getLocalPlayer() {
    return memory::callVirtual<LocalPlayer*>(this, layout::pick(0x1E, 0xD));
}

SDK::GuiData* SDK::ClientInstance::getGuiData() {
    return hat::member_at<GuiData*>(this, layout::pick(0x668, 0x678));
}

SDK::Options* SDK::ClientInstance::getOptions() {
    return hat::member_at<Options*>(this, layout::pick(0xE00, 0xEB0));
}

SDK::NonOwnerPointer<SDK::SoundPlayerInterface> SDK::ClientInstance::getSoundEngine() {
    NonOwnerPointer<SoundPlayerInterface> soundEngine;

    memory::callVirtual<void, NonOwnerPointer<SoundPlayerInterface>&>(this, 0x13A, soundEngine);
    return soundEngine;
}

SDK::ResourcePackManager& SDK::ClientInstance::getResourcePackManager() {
    return *memory::callVirtual<ResourcePackManager*>(this, 0x5F);
}

void SDK::ClientInstance::grabCursor() {
    reinterpret_cast<void(__fastcall*)(void*)>(Signatures::ClientInstance_grabCursor.result)(this);
}

// vtable call:
// 48 8b 80 ? ? ? ? 48 8b ce ff 15 ? ? ? ? 84 db
void SDK::ClientInstance::releaseCursor() {
    reinterpret_cast<void(__fastcall*)(void*)>(Signatures::ClientInstance_releaseCursor.result)(this);
}
