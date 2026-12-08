#pragma once
// Stand-ins for blocks the game does not know: a recorded server (Hive ...) uses its own blocks ("hive:stone_gradient_2",
// "founder_ad:eldergrass"). Their definitions and textures live in the server's resource / behavior pack, which a replay world
// does not have - the game draws every such name as its "unknown block" (the bug block). The export therefore writes a
// vanilla block that looks about right instead, chosen from the words in the block's name (colour, material, shape).
//
// Game independent, header only, ASCII only. Every name used here was checked against the game's own blocks.json.

#include <string>
#include <utility>
#include <vector>

namespace replayexport {

    struct StandIn {
        std::string name;      // full vanilla name ("minecraft:stone"), "minecraft:air" = leave the block out
        bool leaves = false;   // needs persistent_bit, otherwise the leaves decay in a world without logs
    };

    namespace standin_detail {
        inline bool has(std::string const& n, char const* token) {
            return n.find(token) != std::string::npos;
        }

        inline bool hasAny(std::string const& n, std::initializer_list<char const*> tokens) {
            for (auto t : tokens) {
                if (has(n, t)) return true;
            }
            return false;
        }

        /// The dye colour a name talks about ("roof_tile_crimson_5" -> "red"), empty when there is none.
        inline std::string colorOf(std::string const& n) {
            static const std::vector<std::pair<char const*, char const*>> words = {
                { "light_blue", "light_blue" }, { "light_gray", "light_gray" }, { "light_grey", "light_gray" }, { "magenta", "magenta" },
                { "crimson", "red" },           { "ruby", "red" },              { "red", "red" },                 { "orange", "orange" },
                { "ochre", "yellow" },          { "yellow", "yellow" },         { "gold", "yellow" },             { "lime", "lime" },
                { "emerald", "green" },         { "green", "green" },           { "aqua", "cyan" },               { "teal", "cyan" },
                { "cyan", "cyan" },             { "navy", "blue" },             { "blue", "blue" },               { "violet", "purple" },
                { "purple", "purple" },         { "pink", "pink" },             { "sakura", "pink" },             { "brown", "brown" },
                { "black", "black" },           { "gray", "gray" },             { "grey", "gray" },               { "white", "white" },
            };
            for (auto const& w : words) {
                if (has(n, w.first)) return w.second;
            }
            return {};
        }

        /// The wood a name talks about ("vertical_dark_oak_planks" -> "dark_oak"), empty when there is none.
        inline std::string woodOf(std::string const& n) {
            static const std::vector<std::pair<char const*, char const*>> words = {
                { "dark_oak", "dark_oak" }, { "spruce", "spruce" }, { "birch", "birch" }, { "jungle", "jungle" }, { "acacia", "acacia" },
                { "sakura", "cherry" },     { "cherry", "cherry" }, { "mangrove", "mangrove" }, { "bamboo", "bamboo" }, { "oak", "oak" },
            };
            for (auto const& w : words) {
                if (has(n, w.first)) return w.second;
            }
            return {};
        }

        inline std::string mc(std::string const& n) {
            return "minecraft:" + n;
        }

        inline int lastDigit(std::string const& n) {
            for (size_t i = n.size(); i-- > 0;) {
                if (n[i] >= '0' && n[i] <= '9') return n[i] - '0';
            }
            return -1;
        }
    } // namespace standin_detail

    /// `fullName` is a recorded block name with its namespace ("hive:plaster"). Returns the vanilla block to write instead.
    inline StandIn standInFor(std::string fullName) {
        using namespace standin_detail;
        std::string n = fullName;
        if (const size_t colon = n.find(':'); colon != std::string::npos) n.erase(0, colon + 1);
        for (auto& c : n) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        }
        const std::string color = colorOf(n);
        const std::string wood = woodOf(n);
        StandIn out;
        auto set = [&](std::string const& vanilla) {
            out.name = mc(vanilla);
            return out;
        };

        // --- things too small / too thin to be a block of their own: left out
        if (hasAny(n, { "pebble", "coin", "cookie", "tankard", "spool", "fabric", "spyglass", "treasure_map", "dummy", "sewing", "particle",
                        "marker", "hitbox", "collision", "invisible", "_sign", "sign_", "ivy", "vine", "attachment", "creeping", "thyme",
                        "stepping_stone", "book_stack", "map_" })) {
            return set("air");
        }

        // --- leaves (persistent: a replay world has no logs next to them)
        if (has(n, "leaves")) {
            out.leaves = true;
            if (has(n, "azalea") || has(n, "aqua")) return set("azalea_leaves");
            if (has(n, "lilac") || has(n, "flower") || has(n, "sakura") || has(n, "cherry")) return set("cherry_leaves");
            if (has(n, "spruce")) return set("spruce_leaves");
            if (has(n, "birch") || has(n, "willow")) return set("birch_leaves");
            if (has(n, "jungle")) return set("jungle_leaves");
            if (has(n, "dark_oak")) return set("dark_oak_leaves");
            if (has(n, "eldertree") || has(n, "mangrove")) return set("mangrove_leaves");
            return set("oak_leaves");
        }

        // --- ground cover and plants
        if (has(n, "path")) return set("grass_path");
        if (hasAny(n, { "snapdragon", "flower_patch", "daffodil", "popcorn", "red_patch", "rose", "lilac", "feybloom", "tulip", "orchid" })) {
            if (has(n, "daffodil") || color == "yellow") return set("dandelion");
            if (color == "red" || has(n, "rose")) return set("poppy");
            if (color == "white" || has(n, "popcorn")) return set("white_tulip");
            if (color == "pink") return set("pink_tulip");
            return set("azure_bluet");
        }
        if (hasAny(n, { "grass", "fern", "shrub", "bush", "cat_tail", "swamp_plant", "moss_upper", "moss_lower", "glimmermoss", "eldermoss", "spore",
                        "caps", "feylina", "plant" })) {
            return set(has(n, "fern") ? "fern" : "short_grass");
        }

        // --- furniture and props
        if (has(n, "gift")) return set(color.empty() ? "red_wool" : color + "_wool");
        if (hasAny(n, { "crate", "keg", "barrel", "cardboard", "box" })) return set("barrel");
        if (has(n, "lamp_post")) return set("iron_bars");
        if (has(n, "lamp") || has(n, "ceiling_light") || (n.size() > 6 && n.compare(n.size() - 6, 6, "_light") == 0)) return set("lantern");
        if (hasAny(n, { "stool", "table", "rack", "fence" })) return set("oak_fence");
        if (has(n, "_pot") || n.rfind("pot", 0) == 0 || has(n, "thin_pot")) return set("flower_pot");
        if (has(n, "bookshelf")) return set("bookshelf");
        if (has(n, "stump") || has(n, "_log") || has(n, "wood")) {
            const std::string kind = wood.empty() || wood == "bamboo" ? "oak" : wood; // there is no bamboo log
            return set(kind + (has(n, "stump") || has(n, "_log") || !has(n, "wooden") ? "_log" : "_planks"));
        }
        if (has(n, "wallpaper")) return set((color.empty() ? "white" : color) + "_wool");
        if (has(n, "studio_floor")) return set((color.empty() ? "gray" : color) + "_concrete");

        // --- building materials
        if (has(n, "awning") && !wood.empty()) return set(wood + "_planks");
        if (hasAny(n, { "shutter", "lattice", "skirting", "panelling", "planks", "plank" }) && !hasAny(n, { "terracotta", "stone", "brick" })) {
            return set((wood.empty() ? "oak" : wood) + "_planks");
        }
        if (has(n, "stone_gradient")) {
            switch (lastDigit(n)) {
            case 1: return set("polished_andesite");
            case 3: return set("andesite");
            case 4: return set("cobblestone");
            default: return set("stone");
            }
        }
        if (has(n, "sand_gradient")) return set(lastDigit(n) >= 4 ? "sand" : "smooth_sandstone");
        if (has(n, "sandstone")) return set("cut_sandstone");
        if (has(n, "plaster")) {
            if (has(n, "ochre")) return set("yellow_terracotta");
            if (has(n, "stone_plaster")) return set("calcite");
            if (has(n, "plastered") && has(n, "cream")) return set("smooth_sandstone");
            if (has(n, "plastered")) return set("brick_block");
            if (has(n, "terracotta")) return set("orange_terracotta");
            return set("white_terracotta");
        }
        if (hasAny(n, { "roof", "shingle" })) {
            if (has(n, "shingle")) return set("orange_terracotta");
            if (has(n, "stone")) return set("stone_bricks");
            return set(color.empty() ? "red_terracotta" : color + "_terracotta");
        }
        if (has(n, "terracotta")) {
            if (has(n, "dark")) return set("brown_terracotta");
            if (!color.empty()) return set(color + "_terracotta");
            return set("hardened_clay");
        }
        if (has(n, "granite")) return set("polished_granite");
        if (has(n, "andesite")) return set("polished_andesite");
        if (has(n, "diorite")) return set("polished_diorite");
        if (has(n, "deepslate")) return set(has(n, "tile") ? "deepslate_tiles" : "deepslate_bricks");
        if (has(n, "prismarine")) return set("dark_prismarine");
        if (has(n, "cobb")) return set(has(n, "mossy") ? "mossy_cobblestone" : "cobblestone");
        if (has(n, "smooth_stone")) return set("smooth_stone");
        if (has(n, "cyan_stone")) return set("cyan_terracotta");
        if (hasAny(n, { "stone_brick", "brick_tiles", "brick_pillar", "stone_pillar", "mixed_stone", "diamond" })) {
            if (has(n, "mossy")) return set("mossy_stone_bricks");
            if (hasAny(n, { "dirty", "broken", "decayed", "withered" })) return set("cracked_stone_bricks");
            return set("stone_bricks");
        }
        if (hasAny(n, { "cream", "tan_brick" })) return set("smooth_sandstone");
        if (has(n, "orange_brick")) return set("orange_terracotta");
        if (has(n, "brick")) return set("brick_block");
        if (has(n, "dirt")) return set(has(n, "mossy") ? "moss_block" : "dirt");
        if (has(n, "sand")) return set("sand");
        if (has(n, "snow")) return set("snow");
        if (has(n, "glass")) return set("glass");
        if (has(n, "stone") || has(n, "rock") || has(n, "pillar")) return set("stone");
        if (!color.empty()) return set(color + "_terracotta");
        return set("stone");
    }

} // namespace replayexport
