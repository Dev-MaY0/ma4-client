#pragma once
// Pack sets for the replay world. A server like The Hive draws its lobby with custom blocks, items and entities that live in
// its resource packs (models, textures) and in "server content" definitions; the local singleplayer game knows none of them, so a
// replay of the Hive hub showed stone / paper / nothing. A pack set is a copy of such packs kept in %LOCALAPPDATA%\ma4\Packs\<set>
// (layout: see ReplayWorldExport.h); writing the Ma4Replay world installs the active set as the world's own resource / behaviour
// packs, so the real renderer draws the recorded content.
//
// Where a set comes from: the game has no copy of the Hive packs on disk (it downloads them from the server into a cache it
// does not expose), but a world that was made with the community "geo.hivebedrock.network" data pack carries the blocks / items /
// entities as a behaviour pack and every resource pack. `importFromWorlds` finds such a world in the player's own minecraftWorlds
// folder and copies the packs into the library once. Nothing of it is shipped with ma4.
//
// Game independent (tools may compile it).

#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace rpacks {

    struct Set {
        std::string name;                    // folder name inside the library ("hive")
        std::filesystem::path dir;
        std::vector<std::string> namespaces; // namespaces its blocks / items / entities use ("hive", "hivehub")
        int blocks = 0;
        int packs = 0;
        int format = 1;                      // how the import prepared it (older formats are imported again)
    };

    /// The complete sets of the library (those with a set.txt).
    std::vector<Set> scan();

    /// Every minecraftWorlds folder of this PC: one per account (%APPDATA%\Minecraft Bedrock\Users\*, the world with the
    /// packs may belong to another account than the one signed in now), the shared one and the older locations.
    std::vector<std::filesystem::path> allWorldsDirs();

    /// Looks through `roots` (minecraftWorlds folders) for a world made with a known server content pack and imports it into
    /// the library (once: nothing happens when the set exists). Returns a one-line log text, empty when there was nothing to
    /// do. Slow (copies thousands of files): call it from a worker thread.
    std::string importFromWorlds(std::vector<std::filesystem::path> const& roots);

    /// The set a recording belongs to, by the namespaces it mentions ("hive:..." blocks / items / entities). `data` is the
    /// decompressed record stream. Empty when no set fits.
    std::string detect(const char* data, size_t n);

    /// The block names (with namespace) a set defines.
    std::unordered_set<std::string> loadBlocks(std::string const& name);

} // namespace rpacks
