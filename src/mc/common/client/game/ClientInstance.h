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
        CLASS_FIELD(class Minecraft*, minecraft, 0x1D0);
        CLASS_FIELD(class LevelRenderer*, levelRenderer, 0x1E0);
        CLASS_FIELD(class PacketSender*, packetSender, 0x1F0);
        CLASS_FIELD(class ClientInputHandler*, inputHandler, 0x200);
        CLASS_FIELD(struct Vec2, cursorPos, 0x5A0);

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
