#include "pch.h"
#include "PlayerHooks.h"

static std::shared_ptr<Hook> ActorAttackHook;

void* PlayerHooks::hkActorAttack(SDK::Actor* obj, void* ret, SDK::Actor* target, void* cause, void* a4) {
    if (obj == SDK::ClientInstance::get()->getLocalPlayer()) {
        AttackEvent ev { target };
        Eventing::get().dispatch(ev);
    }

    return ActorAttackHook->oFunc<decltype(&hkActorAttack)>()(obj, ret, target, cause, a4);
}

uintptr_t PlayerHooks::hkGameModeAttack(void* gameMode, SDK::Actor* target, uintptr_t a3, uintptr_t a4) {
    // GameMode + 0x8 = the player this game mode belongs to (the local server's remote players have their own objects)
    auto* ci = SDK::ClientInstance::get();
    auto* self = ci ? ci->getLocalPlayer() : nullptr;
    if (self && target && gameMode && *reinterpret_cast<SDK::Actor**>(reinterpret_cast<uintptr_t>(gameMode) + 0x8) == self) {
        AttackEvent ev { target };
        Eventing::get().dispatch(ev);
    }
    return ActorAttackHook->oFunc<decltype(&hkGameModeAttack)>()(gameMode, target, a3, a4);
}

PlayerHooks::PlayerHooks() {
    if (Signatures::Actor_attack.matchedAlt)
        ActorAttackHook = this->addHook(Signatures::Actor_attack.result, &hkGameModeAttack, "GameMode::attack");
    else
        ActorAttackHook = this->addHook(Signatures::Actor_attack.result, &hkActorAttack, "Actor::attack");
}
