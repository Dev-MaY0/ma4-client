#pragma once
// Turns a recorded replay (ios::ReplayClip) into a real Minecraft Bedrock world folder: level.dat + a LevelDB with the recorded
// blocks as ordinary chunks. The game then renders the replay with its own renderer. Game independent (the harness has a tool
// that writes a world from a synthetic clip), and the format follows a world created by Minecraft 1.26.65 itself.

#include "client/screen/ios/IosReplay.h"

#include <cstdint>
#include <filesystem>
#include <string>

namespace replayexport {

    struct Options {
        std::wstring levelName = L"Ma4 Replay";
        /// true: the world spawn is the first recorded camera position of the clip, otherwise spawnX/Y/Z.
        bool spawnFromClip = true;
        int spawnX = 0, spawnY = 100, spawnZ = 0;
        int64_t seed = 0;
        /// Adds a behavior pack with a script that spawns the recorded mobs / players and moves them along their recorded paths.
        bool playback = true;
        /// Players are custom entities with the recorded skin (a world resource pack + entity definitions) instead of armor stands.
        bool playerSkins = true;
        /// Empty: a new folder `Ma4Replay_<time>`. Otherwise this folder name inside the worlds directory is (re)written in place -
        /// the game only lists world folders that existed when it started, so a fixed folder that already shows up in the world list
        /// can be refilled with a new replay while the game sits on the title screen.
        std::wstring folderName;
    };

    struct Result {
        bool ok = false;
        std::filesystem::path folder; // the new world folder (inside the worlds directory)
        std::string error;
        int chunks = 0;
        int subchunks = 0;
        int tracks = 0;               // recorded entity paths the playback script moves
        int skins = 0;                // recorded player skins written as textures
        uint64_t blocks = 0;         // non-air blocks written
        uint64_t bytes = 0;           // size of the database log
    };

    /// Writes a new world folder `Ma4Replay_<time>` into `worldsDir` (the game's minecraftWorlds folder). The folder contains a
    /// `ma4_replay.json` marker so that only worlds made here are ever removed again.
    Result writeWorld(ios::ReplayClip const& clip, std::filesystem::path const& worldsDir, Options const& options = {});

    /// True when `folder` is a world written by writeWorld.
    bool isReplayWorld(std::filesystem::path const& folder);

    /// Deletes a world written by writeWorld (refuses any other folder). Returns false when nothing was removed.
    bool removeWorld(std::filesystem::path const& folder);

    /// Deletes every leftover replay world of `worldsDir`. Returns how many were removed.
    int removeAllReplayWorlds(std::filesystem::path const& worldsDir);

    /// The minecraftWorlds folder of the account the game is currently signed in with (newest options.txt of
    /// %APPDATA%\Minecraft Bedrock\Users\*, or the old UWP folder). Empty when no Minecraft data folder exists.
    std::filesystem::path activeWorldsDir();

} // namespace replayexport
