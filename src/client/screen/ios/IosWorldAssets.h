#pragma once
// Block materials for the replay viewer's World view: how every block of a recording looks (shape, transparency, tint,
// face textures).
//
// The textures are read from the installed game (data\resource_packs\vanilla*): the packs' blocks.json says which
// terrain texture a block uses, terrain_texture.json which file that is, and the file sits in a .brarchive container
// (or loose). Nothing is copied or shipped. Blocks whose textures cannot be found (add-on blocks, a viewer that runs
// outside the game folder) are drawn with the flat colour the recorder stored in the palette.
//
// Game independent (WIC for the PNG files, no Direct2D). The loader runs on its own thread: nothing here may be called
// from the render thread except the cheap accessors.

#include "IosReplay.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace ios {

    enum class WShape : uint8_t {
        None,   // not drawn (air, light blocks, signs ...)
        Full,   // a whole cube (stairs, doors, chests ... are approximated by one: block states are not recorded)
        Slab,   // lower half
        Flat,   // a thin layer on the floor (carpet, snow, rails, lily pad)
        Post,   // thin pillar over the full height (fence, glass pane, bars, bamboo)
        Wall,   // thicker pillar (cobblestone wall)
        Torch,  // small pillar (torch, candle, lantern, end rod)
        Cactus, // full height, slightly inset
        Cross,  // two crossed planes with a cut-out texture (grass, flowers, crops)
        Liquid  // water / lava: a cube whose top sits slightly lower
    };

    enum class WClass : uint8_t {
        Opaque,
        Cutout,      // texture alpha decides per pixel (leaves, glass, plants)
        Translucent, // blended over what is behind (water, stained glass, ice)
        Emissive     // not shaded (lava, fire, glowstone ...)
    };

    /// 16 x 16 texels, 0xAARRGGBB with straight alpha.
    struct WTexture {
        std::array<uint32_t, 256> px {};
        uint32_t avg = 0xFF808080u;
        bool hasAlpha = false;
    };

    struct WMaterial {
        WShape shape = WShape::Full;
        WClass cls = WClass::Opaque;
        uint8_t tint = 0;        // 0 none, 1 grass, 2 foliage, 3 water (applied to the grey texels of the texture)
        float alpha = 1.f;       // Translucent: strength when the texture itself is opaque
        uint32_t flat = 0xFF808080u; // colour when there is no texture
        std::array<int32_t, 6> tex { -1, -1, -1, -1, -1, -1 }; // up, down, north (-z), south (+z), west (-x), east (+x)
    };

    struct MaterialSet {
        std::vector<WMaterial> mats; // parallel to the palette it was built for
        std::vector<WTexture> textures;
        std::atomic<bool> done { false };
        bool texturesFound = false; // false: only flat colours (game folder not found)
        int resolved = 0;           // palette entries that got at least one texture
    };

    /// Shape / class / tint of a block from its name (no textures).
    WMaterial classifyWorldBlock(ReplayWorldBlock const& block);

    /// The game's resource_packs folder: next to the running exe (inside the game), $MA4_PACKS, or the usual install path.
    std::filesystem::path findPacksDir();

    /// Builds the materials on the calling thread (COM is initialised inside).
    std::shared_ptr<MaterialSet> buildMaterials(std::vector<ReplayWorldBlock> const& palette, std::filesystem::path packs = {});
    /// Same on a worker thread; `done` flips when the result is complete.
    std::shared_ptr<MaterialSet> buildMaterialsAsync(std::vector<ReplayWorldBlock> palette, std::filesystem::path packs = {});

} // namespace ios
