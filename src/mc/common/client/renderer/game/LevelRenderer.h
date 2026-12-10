#pragma once
#include "mc/Util.h"
#include "LevelRendererPlayer.h"

namespace SDK {
    class LevelRenderer {
        CLASS_FIELD(LevelRendererPlayer*, levelRendererPlayer, SDK::layout::pick(0x480, 0x488));

    public:
        LevelRendererPlayer* getLevelRendererPlayer() { return levelRendererPlayer; }
    };
}
