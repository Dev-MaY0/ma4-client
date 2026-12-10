#include "pch.h"
#include "BaseActorRenderContext.h"
#include "mc/Addresses.h"
#include "util/DevTrace.h"

SDK::BaseActorRenderContext::BaseActorRenderContext(SDK::ScreenContext* ctx, SDK::ClientInstance* cInst,
                                                    SDK::MinecraftGame* game) {
    DEV_TRACE("BaseActorRenderContext::ctor");
    using oFunc_t =
        BaseActorRenderContext* (*)(BaseActorRenderContext*, ScreenContext*, ClientInstance*, MinecraftGame*);
    memset(this, 0, sizeof(SDK::BaseActorRenderContext));
    static auto oFunc = reinterpret_cast<oFunc_t>(Signatures::BaseActorRenderContext_BaseActorRenderContext.result);
    oFunc(this, ctx, cInst, game);
}

SDK::BaseActorRenderContext::~BaseActorRenderContext() {
}
