#pragma once
// Packet replay: records the packets the server sent to this client (chunks, entities, players, sounds ...) and plays
// them back into an empty local world through the game's own client network stack, so a replay is drawn by the real
// renderer (real terrain, real mob / player models and animations, real skins, real sounds).
//
// Layers:
//   PacketProbe   the hooks: reads every clientbound packet (read hook), injects raw packets, drops the local server's
//                 own packets of chosen types, remaps entity ids so replayed ids never collide with the local world.
//   PacketReplay  (this) an always-on mirror of the world state (so a recording can start at any moment), the recorder,
//                 the ".ma4pkt" file (zlib-like compression through the Windows Compression API), the playback engine
//                 (play / pause / speed / seek / follow camera) and the hand-over to the game restart ("Play now").
//
// Everything here runs on the game's client thread (packet hooks, level tick); the status snapshot is mutex protected so
// the menu (render thread) can read it.

#include <cstdint>
#include <filesystem>
#include <string>

namespace SDK {
    class Level;
}

namespace PacketReplay {

    struct Status {
        bool active = false;      // a replay is loaded and being played (or paused)
        bool loading = false;     // reading / decompressing the file
        bool playing = false;
        bool followSelf = true;   // the camera follows the recorded player
        bool hasSelf = false;     // the recording has the recorder's own path
        float time = 0.f;         // seconds
        float duration = 0.f;     // seconds
        float speed = 1.f;
        float progress = 0.f;     // 0..1 of the snapshot / catching up after a seek, 1 when idle
        std::wstring name;        // file name without extension
    };

    // ---- packet feed (called by PacketProbe on the client thread, `data` is only valid during the call)
    void onPacket(int id, const uint8_t* data, size_t size);
    void onTick(SDK::Level* level);

    // ---- recording (driven by ReplayStore: the packet recording lives and dies with the data recording)
    void beginRecording();
    /// Stops and writes `path` (".ma4pkt") on a worker thread. `save` false = discard.
    void endRecording(std::filesystem::path const& path, bool save);
    [[nodiscard]] bool isRecording();
    /// ".ma4replay" path -> the ".ma4pkt" next to it.
    [[nodiscard]] std::filesystem::path packetFileFor(std::filesystem::path const& replayFile);

    // ---- playback
    /// Loads on a worker thread and starts as soon as a local world is joined. Returns false when the file is missing.
    bool play(std::filesystem::path const& file);
    void stop();
    void setPlaying(bool playing);
    void setSpeed(float speed);
    void setFollowSelf(bool follow);
    void seek(double seconds);
    void skip(double seconds);
    [[nodiscard]] Status status();

    // ---- hand-over across the game restart: "Play now" writes a pending request, the restarted game consumes it
    void writePending(std::filesystem::path const& file);
    /// Called every tick: starts the pending replay once a world is joined.
    void consumePending();

    // ---- key handling while a replay is active; returns true when the key was used
    bool onKey(int vk, bool down);
}
