#pragma once
#include "mc/common/world/actor/Mob.h"
#include "mc/common/entity/component/MoveInputComponent.h"
#include "PlayerInventory.h"
#include "mc/common/network/PacketSender.h"
#include "GameMode.h"
#include "mc/Offsets.h"
#include "SerializedSkinRef.h"
#include <string>

namespace SDK {
    class Player : public Mob {
    public:
        void displayClientMessage(std::string const& message);

        MoveInputComponent* getMoveInputComponent();
        std::string getXUID();

        SerializedSkinRef* getSkin() const {
            return *reinterpret_cast<SerializedSkinRef* const*>(reinterpret_cast<uintptr_t>(this) + SDK::layout::pick(0xAD8, 0xAF0));
        }

        // @dump-wbds Player::getSupplies, 3
        CLASS_FIELD(PlayerInventory*, supplies, SDK::layout::pick(0x5E0, 0x5F8)); // xref: getSupplies
        // @dump-wbds Player::getGameMode, 3
        CLASS_FIELD(GameMode*, gameMode, SDK::layout::pick(0xAC8, 0xAE0)); // xref: getGameMode
        // @dump-wbds Player::getName, 3
        CLASS_FIELD(std::string, playerName, SDK::layout::pick(0xBE8, 0xC00)); // xref: getName
        // @dump-wbds ServerPlayer::sendNetworkPacket, 18
        CLASS_FIELD_DYN(PacketSender*, packetSender, SDK::offsets::playerPacketSender(this)); // 0x820 in 1.26.65, found at run time
    };
}
