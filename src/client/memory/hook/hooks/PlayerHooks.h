#pragma once

#include "../Hook.h"

class PlayerHooks : public HookGroup {
private:
    static void* hkActorAttack(SDK::Actor* obj, void* ret, SDK::Actor* target, void* cause, void* a4);
    /// 1.26.70: GameMode::attack(Actor& target, bool, void*); GameMode + 8 is the player
    static uintptr_t hkGameModeAttack(void* gameMode, SDK::Actor* target, uintptr_t a3, uintptr_t a4);

public:
    PlayerHooks();
};
