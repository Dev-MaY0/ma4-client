#pragma once
#include "mc/Util.h"
#include "mc/common/utility/NonOwnerPointer.h"
#include "util/LMath.h"

namespace SDK {
    class ClientInstance {
    public:
        // 1.26.65: a field at 0x1C8, moved in 1.26.70: GameLocator finds the game by what is inside it
        __declspec(property(get = __get_minecraftGame)) class MinecraftGame* minecraftGame;
        class MinecraftGame* __get_minecraftGame();
        CLASS_FIELD(class Minecraft*, minecraft, SDK::layout::pick(0x1D0, 0x1E0));
        CLASS_FIELD(class LevelRenderer*, levelRenderer, SDK::layout::pick(0x1E0, 0x1F0));
        CLASS_FIELD(class PacketSender*, packetSender, SDK::layout::pick(0x1F0, 0x200));
        CLASS_FIELD(class ClientInputHandler*, inputHandler, SDK::layout::pick(0x200, 0x210));
        CLASS_FIELD(struct Vec2, cursorPos, SDK::layout::pick(0x5A0, 0x5B0));

        static ClientInstance* get();
        class BlockSource* getRegion();
        class LocalPlayer* getLocalPlayer();
        class GuiData* getGuiData();
        class Options* getOptions();
        NonOwnerPointer<class SoundPlayerInterface> getSoundEngine();
        class ResourcePackManager& getResourcePackManager();
        // class ClientHMDState* getClientHMDState(); Removed in 1.21.111

        void grabCursor();
        void releaseCursor();

    private:
        static ClientInstance* instance;
    };
}
