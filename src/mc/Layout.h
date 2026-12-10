#pragma once
// Field offsets and vtable indices of the game's classes moved with 1.26.70 (and nothing says they stay put). Where the two
// generations differ the SDK writes SDK::layout::pick(<1.26.6x value>, <1.26.7x value>); the generation is chosen once from the
// game's file version at startup. Every value for the new generation was read from the running 1.26.70 game (see CLAUDE.md).
#include <cstddef>
#include <string_view>

namespace SDK::layout {
    extern bool gen70; // true for Minecraft 1.26.70 and later

    inline size_t pick(size_t v65, size_t v70) {
        return gen70 ? v70 : v65;
    }

    /// Whether the module of that name was run on the current game generation and found to work. Everything is "verified" on
    /// 1.26.6x (the layout the SDK was written for); on 1.26.70+ only the names listed in Layout.cpp are, the rest stay off
    /// instead of reading memory at offsets nobody checked.
    bool moduleVerified(std::string_view name);

    /// Developer tool (needs `%LOCALAPPDATA%\ma4\modules-all.flag`): lets exactly this module run although it is not verified
    /// ("" = none). The module soak in client/misc/ModuleSoak.cpp uses it to try the modules one at a time.
    void devAllow(std::string_view name);
    /// true when %LOCALAPPDATA%\ma4\modules-all.flag exists (developer soak mode)
    bool devMode();

    /// `major.minor.build` of the game's exe ("1.26.70")
    void setGameVersion(int major, int minor, int build);
}
