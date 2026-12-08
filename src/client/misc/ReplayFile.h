#pragma once
// The ".ma4replay" file format: reading and writing a ReplayClip. Game independent (no SDK, no client headers), so the UI
// harness and the world export tool can open the user's real recordings: `worldexport.exe <worlds> --clip <file>`.
//
// Versions: 1 path + entities, 2 adds the terrain map, 3 adds the world (blocks), 4 adds entity type names + player skins,
// 5 adds a pose byte per entity (sneaking, sprinting, swimming, gliding, riding, baby ...).

#include "client/screen/ios/IosReplay.h"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace replayfile {

    inline constexpr uint32_t kMagic = 0x5052344Du; // "M4RP"
    inline constexpr uint32_t kVersion = 5;

    /// Writes `clip`; false when the file could not be written.
    bool save(std::filesystem::path const& path, ios::ReplayClip const& clip);

    /// Reads a recording. Null when the file is missing, damaged or has fewer than two frames. A damaged optional section
    /// (world, skins) does not cost the rest of the recording.
    std::shared_ptr<ios::ReplayClip> load(std::filesystem::path const& path);

    /// Header only: duration in seconds and the number of markers. False when it is not a recording.
    bool readHeader(std::filesystem::path const& path, float& duration, uint32_t& markers);

    /// "ma4-replay-20261207-210411.ma4replay" -> "2026-12-07  21:04:11" (other names: the file name without extension).
    std::wstring niceTitle(std::filesystem::path const& path);

    std::string toUtf8(std::wstring const& w);
    std::wstring fromUtf8(std::string const& s);

} // namespace replayfile
