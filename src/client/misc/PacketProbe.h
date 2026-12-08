#pragma once
#include <cstdint>
#include <cstddef>

// Developer probe for the packet layer (only active when %LOCALAPPDATA%\ma4\probe.flag exists).
//
// Findings about Minecraft 1.26.65 (found with the first version of this probe, see the notes in
// ReplayPackets.h once that exists):
//   Packet vtable: [0] dtor [1] getId [2] getName [3]/[4] size checks (rdx = hidden Result, r8 = size)
//                  [5] write(BinaryStream&)  [9] read(Result* hidden, ReadOnlyBinaryStream&)
//   (Ready)BinaryStream: +0x28 data pointer, +0x30 size, ReadOnly: +0x38 read pointer, +0x40 overflow flag.
//   A received packet's raw bytes (header varint included) are [data, data + size).
namespace PacketProbe {
    bool enabled();
    void install();
    void setDrop(int packetId, bool drop);
    // Local player placement (needs the server correction packet 0xA1 dropped to stick). applyRotation: also yaw / pitch.
    void teleport(float x, float y, float z, float yaw, float pitch, bool applyRotation);
    bool shouldDrop(int packetId);  // true while replaying: the local server's own packet of this type is ignored
    void onTick(void* level);  // client level tick: PacketReplay + (dev) command polling
    void onDispatch(int packetId, void* instance, void* networkIdentifier, void* netEventCallback, void* packet);
    // Re-creates a packet from raw bytes (header included) and hands it to the game's own handler.
    bool injectRaw(int packetId, const uint8_t* data, size_t size);
}
