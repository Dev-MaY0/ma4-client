#pragma once
// Finds the MinecraftGame object (and the std::map of ClientInstances inside it) without trusting struct offsets.
//
// The path from the window's application object (a global found by signature) to MinecraftGame has changed between game
// versions (1.26.65: app+8 -> +0x20 -> +0x48, 1.26.70: app+0x10 -> +0x100 -> +0x18) and so did the offset of the client map
// inside MinecraftGame (0x9D0 -> 0x9F8). Instead of one hard-coded chain this looks for the thing that never changes: a
// std::map<uint8_t, ClientInterface> with exactly one entry (key 0) whose ClientInstance pointer starts with a vtable. The
// known chains are only tried first because they are quick.
//
// Game independent apart from the signature's global address; every read is checked with VirtualQuery.

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace SDK::GameLocator {

    /// True when [p, p + size) is committed, readable memory (user mode only).
    bool readable(const void* p, size_t size);

    /// True when p points into the main module's image (code, vtables, globals).
    bool inImage(uintptr_t p);
    uintptr_t imageBase();

    /// Does a std::map<uint8_t, ClientInterface> with exactly one entry (key 0) start at `at`? Returns that entry's
    /// ClientInstance pointer, 0 when not.
    uintptr_t clientMapAt(uintptr_t at);

    struct Hit {
        uintptr_t object = 0;         // the object that holds the map (MinecraftGame)
        size_t mapOffset = 0;         // offset of the map inside it
        uintptr_t clientInstance = 0; // the entry's ClientInstance
        std::string path;             // how it was reached from the application object (for the log)
    };

    /// Searches from `appObject` (the value of the window application global). Tries the known chains, then walks the objects
    /// reachable through pointers that start with a vtable (depth <= 4). At most `maxHits` hits, shallowest first.
    std::vector<Hit> search(uintptr_t appObject, size_t maxHits = 1);

    /// The real ClientInstance object for the pointer the client map holds. In 1.26.70 the map holds a pointer to a secondary base
    /// (the interface, 0xA0 bytes into the object), while the SDK's offsets and vtable indices are those of the object itself:
    /// the object is the pointer below it that holds `game` in its field (0x1C8 in 1.26.65, 0x1D0 in 1.26.70). `entry` unchanged
    /// when it already is the object.
    uintptr_t clientInstanceObject(uintptr_t entry, uintptr_t game);

    /// MinecraftGame and the offset of its client map, cached once found. 0 / nullptr until the game has created its
    /// ClientInstance (the caller polls).
    uintptr_t minecraftGame();
    size_t clientMapOffset();

} // namespace SDK::GameLocator
