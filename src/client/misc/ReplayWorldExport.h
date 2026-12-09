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
        std::string packSet;   // the pack set installed into the world ("" = none)
        std::string packError; // the set could not be installed (the world is still written, without packs)
    };

    /// (Re)writes the empty world `folderName` inside `worldsDir` (the game's minecraftWorlds folder). The folder gets a
    /// `ma4_replay.json` marker; a folder without that marker is never overwritten. The pack set named in
    /// `Packs\active.txt` (see below) is installed into the world as its resource / behaviour packs.
    Result writeEmptyWorld(std::filesystem::path const& worldsDir, std::wstring const& folderName, std::wstring const& levelName);

    // ---- pack sets: the resource / behaviour packs of a server (the Hive packs), installed into the replay world so the
    // game draws the custom blocks, items and entities of a recording. A set is a folder of the library with
    //   resource_packs\<pack>\...  behavior_packs\<pack>\...  world_resource_packs.json  world_behavior_packs.json
    //   set.txt (key=value lines: name, stamp, namespace, experiment)  blocks.txt (one block name per line)
    // `set.txt` is written last: a set without it is incomplete and ignored.

    /// %LOCALAPPDATA%\ma4\Packs
    std::filesystem::path packLibraryDir();
    /// Copies a folder tree (paths over MAX_PATH are fine). False when anything could not be copied.
    bool copyFolderTree(std::filesystem::path const& from, std::filesystem::path const& to);
    /// The set the next writeEmptyWorld installs ("" = none). Kept in `Packs\active.txt` so the launcher, which rewrites the
    /// world after the game has closed, installs the same set as the game did.
    std::string activePackSet();
    void setActivePackSet(std::string const& name);

    /// True when `folder` is a world written by writeEmptyWorld.
    bool isReplayWorld(std::filesystem::path const& folder);

    /// The minecraftWorlds folder of the account the game is currently signed in with (newest options.txt of
    /// %APPDATA%\Minecraft Bedrock\Users\*, or the old UWP folder). Empty when no Minecraft data folder exists.
    std::filesystem::path activeWorldsDir();

} // namespace replayexport
