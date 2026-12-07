#pragma once
// The replay viewer's World view: the blocks the recorder read around the player are drawn as a real voxel world - every
// block with the game's own texture, water / glass / leaves with transparency, plants as crossed planes, slabs / fences /
// panes as partial boxes, fog and a sky - and the recorded players and mobs stand in it. The camera is free (orbit the
// player, see through the player's eyes, or fly).
//
// It is a CPU ray caster (grid traversal, one ray per pixel, rows in parallel) so that it behaves the same inside the game
// and in the UI harness, needs no shaders and no second GPU device, and cannot disturb the game's renderer. It fills a
// pixel buffer; the viewer page uploads that as a bitmap.
//
// Players are drawn with the skin that was recorded (the real 64 x 64 skin layout, second layers, slim arms), mobs with the
// game's own model and texture (rest pose) when the viewer can find them in the installed game / the user's packs; what has
// no model is drawn as a coloured box.
//
// What it is not: the game's renderer. Block states (stair direction, slab half, door / log orientation) are not part of
// the recording, so those blocks are approximated; lighting is a simple "open sky" estimate; models are not animated.

#include "IosReplay.h"
#include "IosReplay3D.h"
#include "IosWorldAssets.h"

#include <cstdint>
#include <memory>
#include <vector>

namespace ios {

    struct WorldEntityDraw {
        float x = 0.f, y = 0.f, z = 0.f; // feet
        float yaw = 0.f;                 // the game's convention
        uint32_t color = 0xFFB0B0B0u;    // body colour (players: shirt)
        bool player = false;
        bool hidden = false;             // the camera is inside it
        WModel const* model = nullptr;   // the textured model (owned by the scene / the model set), null: a coloured box
        WImage const* image = nullptr;   // its texture
    };

    class WorldScene {
    public:
        /// Takes the palette and the sections of a recording. Cheap (a few ms).
        void build(ReplayWorld const& world);
        /// Textures and shapes for the palette (null: flat colours). Call again when the loader finishes.
        void setMaterials(std::shared_ptr<MaterialSet const> set);
        /// Entity models / the game's default skins (null: boxes). Only hand over a finished set (`done`).
        void setModels(std::shared_ptr<ModelSet const> set) { models_ = std::move(set); }
        /// The skins of the recording; players are matched by name.
        void setSkins(std::vector<ReplaySkin> const& skins);
        /// Picks the model + texture for an entity: a player's own skin (else the game's default one), a mob's model by its type.
        void assignModel(WorldEntityDraw& e, uint32_t type, std::wstring const& playerName) const;
        [[nodiscard]] bool hasModels() const { return models_ != nullptr; }

        [[nodiscard]] bool empty() const { return secs_.empty(); }
        [[nodiscard]] bool textured() const { return textured_; }
        [[nodiscard]] size_t sectionCount() const { return secs_.size(); }

        [[nodiscard]] uint16_t blockAt(int x, int y, int z) const {
            const int sx = (x >> 4) - minSx_, sy = (y >> 4) - minSy_, sz = (z >> 4) - minSz_;
            if (static_cast<unsigned>(sx) >= static_cast<unsigned>(gx_) || static_cast<unsigned>(sy) >= static_cast<unsigned>(gy_) ||
                static_cast<unsigned>(sz) >= static_cast<unsigned>(gz_)) {
                return 0;
            }
            const int32_t si = grid_[(static_cast<size_t>(sy) * static_cast<size_t>(gz_) + static_cast<size_t>(sz)) * static_cast<size_t>(gx_) +
                                     static_cast<size_t>(sx)];
            if (si < 0) return 0;
            return secs_[static_cast<size_t>(si)].ids[static_cast<size_t>((((z & 15) << 4) | (x & 15)) << 4 | (y & 15))];
        }
        [[nodiscard]] bool solidAt(int x, int y, int z) const {
            const uint16_t id = blockAt(x, y, z);
            return id != 0 && id < solid_.size() && solid_[id] != 0;
        }
        /// Highest block that is part of the recorded world in the column, or `fallback`.
        [[nodiscard]] int surfaceAt(int x, int z, int fallback) const;

        /// Distance along (dx,dy,dz) (unit length) to the first solid block, `maxT` if there is none.
        [[nodiscard]] float cast(float ox, float oy, float oz, float dx, float dy, float dz, float maxT) const;

        /// Renders into `img` (resize it first). `maxDist` in blocks, `entities` are drawn into the same picture.
        void render(Cam3D const& cam, Image3D& img, float maxDist, std::vector<WorldEntityDraw> const& entities, bool night = false) const;

        // recorded extent in blocks (half open)
        int minX() const { return minSx_ * 16; }
        int maxX() const { return (minSx_ + gx_) * 16; }
        int minY() const { return minSy_ * 16; }
        int maxY() const { return (minSy_ + gy_) * 16; }
        int minZ() const { return minSz_ * 16; }
        int maxZ() const { return (minSz_ + gz_) * 16; }

        struct RMat {
            uint8_t shape = 0;
            uint8_t cls = 0;
            float alpha = 1.f;
            uint32_t flat = 0xFF808080u;
            int32_t tex[6] = { -1, -1, -1, -1, -1, -1 };
            uint32_t avg[6] = {};
        };

    private:
        struct Sec {
            int32_t cx = 0, cz = 0, sy = 0;
            bool allAir = true;
            std::array<uint16_t, 4096> ids {};
        };
        friend struct WorldTracer;

        float light(int x, int y, int z) const;

        std::vector<Sec> secs_;
        std::vector<int32_t> grid_; // section index per (sy, sz, sx) cell, -1 = none
        int minSx_ = 0, minSy_ = 0, minSz_ = 0, gx_ = 0, gy_ = 0, gz_ = 0;
        std::vector<int16_t> colTop_; // per chunk (gz * gx) x 256: highest light-blocking block, kNoTop = none
        static constexpr int16_t kNoTop = -32768;

        std::vector<ReplayWorldBlock> palette_;
        std::vector<WMaterial> flatMats_; // classification only (used until the textures are there)
        std::vector<RMat> mats_;
        std::vector<uint8_t> solid_;
        std::vector<uint8_t> blocksLight_;
        std::shared_ptr<MaterialSet const> set_;
        bool textured_ = false;

        std::shared_ptr<ModelSet const> models_;
        std::vector<WImage> skinImgs_;
        std::vector<uint8_t> skinSlim_;
        std::vector<std::wstring> skinNames_;
        WModel playerModel_[2];
    };

    struct WorldProj {
        float x = 0.f, y = 0.f; // pixel in the image
        float depth = 0.f;      // distance along the view axis
        bool ok = false;
    };
    /// Where a world position lands in an image of w x h pixels rendered with `cam` (true perspective, unlike project3D).
    WorldProj projectWorld(Cam3D const& cam, int w, int h, float wx, float wy, float wz);

    /// A stable shirt colour for a player / mob colour from its name or id.
    uint32_t worldEntityColor(uint32_t seed, bool player);

} // namespace ios
