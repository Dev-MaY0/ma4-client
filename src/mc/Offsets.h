#pragma once
// Offsets that are found at run time because they moved between game versions (1.26.65 -> 1.26.70). Each function checks the
// running game for the thing it is looking for instead of trusting a number: 0 means "not found" and callers must cope.
#include <cstddef>

namespace SDK::offsets {

    /// Offset of the PacketSender pointer inside a Player: the same pointer the ClientInstance holds is stored there too
    /// (1.26.65: 0x820). `player` is any Player of the running game.
    size_t playerPacketSender(const void* player);

} // namespace SDK::offsets
