#include "pch.h"
#include "ScreenViewHooks.h"
#include "PacketHooks.h"
#include "client/event/Eventing.h"
#include "client/event/events/RenderLayerEvent.h"
#include "client/event/events/RenderGameEvent.h"
#include "mc/common/client/gui/controls/VisualTree.h"
#include "mc/common/client/gui/controls/UIControl.h"
#include "../Hooks.h"
#include <client/script/PluginManager.h>

namespace {
    std::shared_ptr<Hook> setupAndRenderHook;
}

void __fastcall ScreenViewHooks::setupAndRender(SDK::ScreenView* view, void* ctx) {
    setupAndRenderHook->oFunc<decltype(&setupAndRender)>()(view, ctx);
    RenderLayerEvent ev { view, reinterpret_cast<SDK::MinecraftUIRenderContext*>(ctx) };
    Eventing::get().dispatch(ev);

    if (view->visualTree->rootControl->name == "debug_screen") {
        PluginManager::Event ev { L"render2d", {}, false };
        Ma4::getPluginManager().dispatchEvent(ev);
    }

    static bool hasInitPacketSender = false;
    if (!hasInitPacketSender) {
        if (auto* lp = SDK::ClientInstance::get()->getLocalPlayer()) {
            // null when the offset is not known for this game version: try again next frame instead of crashing
            if (auto* sender = lp->packetSender) {
                Ma4::getHooks().get<PacketHooks>().initPacketSender(sender);
                hasInitPacketSender = true;
            }
        }
    }

    RenderGameEvent evt {};
    Eventing::get().dispatch(evt);
}

ScreenViewHooks::ScreenViewHooks()
    : HookGroup("ScreenView") {
    setupAndRenderHook =
        addHook(Signatures::ScreenView_setupAndRender.result, setupAndRender, "ScreenView::setupAndRender");
}
