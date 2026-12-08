#pragma once
// The empty "Ma4Replay" world that packet replay plays in. The game renders the replay itself (the recorded packets are fed through
// its own network stack), so the world only has to exist: level.dat + a LevelDB with the bookkeeping keys. Game independent (the
// launcher compiles it too, to create the world before the game starts).

#include <filesystem>
#include <string>

namespace replayexport {

    struct Result {
        bool ok = false;
        std::filesystem::path folder; // the world folder (inside the worlds directory)
        std::string error;
    };

    /// (Re)writes the empty world `folderName` inside `worldsDir` (the game's minecraftWorlds folder). The folder gets a
    /// `ma4_replay.json` marker; a folder without that marker is never overwritten.
    Result writeEmptyWorld(std::filesystem::path const& worldsDir, std::wstring const& folderName, std::wstring const& levelName);

    /// True when `folder` is a world written by writeEmptyWorld.
    bool isReplayWorld(std::filesystem::path const& folder);

    /// The minecraftWorlds folder of the account the game is currently signed in with (newest options.txt of
    /// %APPDATA%\Minecraft Bedrock\Users\*, or the old UWP folder). Empty when no Minecraft data folder exists.
    std::filesystem::path activeWorldsDir();

} // namespace replayexport
