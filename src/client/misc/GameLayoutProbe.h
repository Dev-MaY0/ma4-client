#pragma once
// Diagnostics for a game update: logs the memory layout of the objects ma4 reaches the game through (the window's
// application object, Platform_GameCore, MinecraftGame, the ClientInstance map), so the offsets of a new game version can be
// found from a log instead of from a crash. Only runs when %LOCALAPPDATA%\ma4\probe.flag exists (the same flag as the packet
// probe), never touches memory it has not checked with VirtualQuery.

#include <cstddef>
#include <cstdint>

namespace layoutprobe {

    /// True when [p, p + size) is committed, readable memory.
    bool readable(const void* p, size_t size);

    /// True when p points into the main module's image (code, vtables, globals).
    bool inImage(uintptr_t p);

    /// With probe.flag: starts the checks of the SDK offsets against the running game (log lines "LAYOUT ..."), on a thread.
    void dumpFromGlobal(uintptr_t globalAddr);

} // namespace layoutprobe
