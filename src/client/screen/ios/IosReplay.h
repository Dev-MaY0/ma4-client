#pragma once
// Data model shared between the packet replay (game side) and the Replay pages of the iOS shell.

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ios {

    /// One recording (a ".ma4pkt" file) of the Replay list.
    struct ReplayEntry {
        uint64_t id = 0;
        std::wstring title;     // "2026-12-08 15:03"
        std::wstring subtitle;  // "0:29  .  12.3 MB  .  flags"
        float duration = 0.f;   // seconds
        std::wstring sizeText;  // "12.3 MB"
        int markers = 0;
    };

    /// Everything the replay pages need from the host. Rebuilt every frame.
    struct ReplayHost {
        bool available = false;
        bool recording = false;
        float recordingSeconds = 0.f;
        int recordingMarkers = 0;
        std::vector<ReplayEntry> list;
        std::function<void()> toggleRecording;
        std::function<void()> addMarker;
        std::function<void(uint64_t)> remove;
        /// "Play now": writes the empty Ma4Replay world, asks Ma4 Launcher to restart Minecraft into it and plays the recording
        /// there (`openStatus` reports progress).
        std::function<void(uint64_t)> playNow;
        bool openBusy = false;
        std::wstring openStatus; // empty when there is nothing to say
        bool openFailed = false;

        /// The replay that is playing inside the real game; the controls card shows while `active` or `loading`.
        struct PacketPlayback {
            bool active = false;
            bool loading = false;
            bool playing = false;
            bool follow = false;
            bool hasSelf = false;
            float time = 0.f;
            float duration = 0.f;
            float speed = 1.f;
            std::wstring name;
            std::vector<float> markers; // seconds
            std::function<void(bool)> setPlaying;
            std::function<void(float)> setSpeed;
            std::function<void(double)> seek;
            std::function<void(double)> skip;
            std::function<void(bool)> setFollow;
            std::function<void()> stop;
        } packet;
    };

} // namespace ios
