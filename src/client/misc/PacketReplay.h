#pragma once
// Packet replay: records the packets the server sent to this client (chunks, entities, players, sounds ...) and plays
// them back into an empty local world through the game's own client network stack, so a replay is drawn by the real
// renderer (real terrain, real mob / player models and animations, real skins, real sounds).
//
// Layers:
//   PacketProbe   the hooks: reads every clientbound packet (read hook), injects raw packets, drops the local server's
//                 own packets of chosen types, remaps entity ids so replayed ids never collide with the local world.
//   ReplayCodec   (game independent) knows the layouts of the packets we have to edit: PlayerList, AddPlayer, items,
//                 sub chunks, block palettes. Used to remap player ids and to swap server-only blocks / items for stand-ins.
//   PacketReplay  (this) an always-on mirror of the world state (so a recording can start at any moment), the recorder
//                 and the recording list, the ".ma4pkt" file (XPRESS_HUFF through the Windows Compression API), the
//                 playback engine (play / pause / speed / seek / follow camera) and the hand-over to the game restart
//                 ("Play now").
//
// Everything here runs on the game's client thread (packet hooks, level tick); the menu (render thread) talks to it
// through a command queue and a mutex protected status snapshot.

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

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
        std::vector<float> markers; // seconds
        // recorder
        bool recording = false;
        float recordSeconds = 0.f;
        int recordMarkers = 0;
    };

    /// One recording of the list (read from the file header, no packet is decoded).
    struct Entry {
        uint64_t id = 0;
        std::filesystem::path path;
        std::wstring title;     // "2026-12-08  15:03:21"
        float duration = 0.f;   // seconds
        uint64_t bytes = 0;
        int markers = 0;
    };

    struct Config {
        float maxMinutes = 10.f; // a recording is saved automatically when it reaches this length
    };
    Config& config();

    // ---- packet feed (called by PacketProbe on the client thread, `data` is only valid during the call)
    void onPacket(int id, const uint8_t* data, size_t size);
    void onTick(SDK::Level* level);

    // ---- recording (any thread; the work happens on the next level tick)
    /// False when no world is joined or a replay is playing.
    bool startRecording();
    void stopRecording(bool save = true);
    /// Starts or stops; returns the new state (true = recording).
    bool toggleRecording();
    void addMarker();
    [[nodiscard]] bool isRecording();
    /// True once (per occurrence) when a recording could not be written.
    [[nodiscard]] bool consumeError();
    [[nodiscard]] std::filesystem::path directory();

    // ---- the list of recordings (render thread; cached, rescanned after a save / delete)
    [[nodiscard]] std::vector<Entry> const& list();
    void remove(uint64_t id);
    void markListDirty();
    [[nodiscard]] std::filesystem::path pathFor(uint64_t id);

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
    /// The pack set (ReplayPacks.h) a recording needs, "" when none: its blocks / items / entities by namespace. Reads and
    /// decompresses the file, so call it from a worker thread.
    [[nodiscard]] std::string detectPackSet(std::filesystem::path const& file);
    /// `packSet` = the set the replay world was written with: the restarted game then keeps its blocks instead of replacing
    /// them with stand-ins.
    void writePending(std::filesystem::path const& file, std::string const& packSet = {});
    /// Called every tick: starts the pending replay once a world is joined.
    void consumePending();

    // ---- key handling while a replay is active; returns true when the key was used
    bool onKey(int vk, bool down);
}
