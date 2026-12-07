// Standalone test of the replay World view renderer: builds the synthetic world, loads the game's real block textures and
// writes a few pictures. No Direct2D, no UI. Build: build_worldtest.bat
//   worldtest.exe <out-dir>           pictures
//   worldtest.exe --bench             render times
#include "client/screen/ios/IosReplayWorld.h"
#include "client/screen/ios/IosWorldAssets.h"
#include "world_synth.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <vector>

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
using namespace ios;

static bool savePng(std::wstring const& path, Image3D const& img) {
    ComPtr<IWICImagingFactory> f;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&f)))) return false;
    ComPtr<IWICStream> stream;
    f->CreateStream(&stream);
    if (FAILED(stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return false;
    ComPtr<IWICBitmapEncoder> enc;
    f->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc);
    enc->Initialize(stream.Get(), WICBitmapEncoderNoCache);
    ComPtr<IWICBitmapFrameEncode> fr;
    enc->CreateNewFrame(&fr, nullptr);
    fr->Initialize(nullptr);
    fr->SetSize(static_cast<UINT>(img.w), static_cast<UINT>(img.h));
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    fr->SetPixelFormat(&pf);
    fr->WritePixels(static_cast<UINT>(img.h), static_cast<UINT>(img.w) * 4u, static_cast<UINT>(img.px.size() * 4u),
                    reinterpret_cast<BYTE*>(const_cast<uint32_t*>(img.px.data())));
    fr->Commit();
    enc->Commit();
    return true;
}

static double nowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

int wmain(int argc, wchar_t** argv) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool bench = argc > 1 && std::wstring(argv[1]) == L"--bench";
    std::wstring out = (!bench && argc > 1) ? argv[1] : L".";

    auto world = synth::makeWorld();
    std::printf("world: %zu palette entries, %zu sections\n", world->palette.size(), world->sections.size());

    double t0 = nowMs();
    auto set = buildMaterials(world->palette);
    std::printf("materials: %.1f ms, textures found: %d, %d of %zu palette entries have textures, %zu textures\n", nowMs() - t0, set->texturesFound ? 1 : 0,
                set->resolved, world->palette.size(), set->textures.size());
    for (size_t i = 1; i < world->palette.size(); ++i) {
        auto const& m = set->mats[i];
        int n = 0;
        for (int t : m.tex) n += t >= 0 ? 1 : 0;
        std::printf("  %-22s shape %d class %d tint %d textures %d/6\n", world->palette[i].name.c_str(), static_cast<int>(m.shape), static_cast<int>(m.cls),
                    static_cast<int>(m.tint), n);
    }

    WorldScene scene;
    t0 = nowMs();
    scene.build(*world);
    std::printf("scene build: %.1f ms\n", nowMs() - t0);
    scene.setMaterials(set);
    std::printf("textured: %d\n", scene.textured() ? 1 : 0);

    // skins (original test skins, see world_synth.h) and the game's own models for a few mobs
    const std::vector<ReplaySkin> skins = { synth::makeSkin(0, false, L"Alpha"), synth::makeSkin(1, true, L"Beta") };
    scene.setSkins(skins);
    const std::vector<std::pair<uint32_t, std::string>> types = {
        { 11, "minecraft:pig" },      { 12, "minecraft:zombie" }, { 13, "minecraft:cow" },      { 14, "minecraft:creeper" },
        { 15, "minecraft:sheep" },    { 16, "minecraft:skeleton" }, { 17, "minecraft:chicken" }, { 18, "minecraft:villager_v2" },
        { 19, "minecraft:spider" },   { 20, "minecraft:wolf" },     { 21, "minecraft:horse" },   { 22, "minecraft:enderman" },
        { 23, "minecraft:not_a_real_mob" },
    };
    t0 = nowMs();
    auto models = buildModels(types);
    std::printf("models: %.1f ms, %d of %zu types resolved, %zu models, %zu images, default skins %d / %d\n", nowMs() - t0, models->resolvedTypes, types.size(),
                models->models.size(), models->images.size(), models->defaultSkin[0], models->defaultSkin[1]);
    for (auto const& t : types) {
        const int32_t mi = models->modelFor(t.first);
        if (mi < 0) {
            std::printf("  %-26s no model\n", t.second.c_str());
        } else {
            auto const& m = models->models[static_cast<size_t>(mi)];
            std::printf("  %-26s %3zu cubes, texture %s (%dx%d), radius %.2f height %.2f\n", t.second.c_str(), m.cubes.size(), m.image >= 0 ? "yes" : "no",
                        m.image >= 0 ? models->images[static_cast<size_t>(m.image)].w : 0, m.image >= 0 ? models->images[static_cast<size_t>(m.image)].h : 0,
                        m.radius, m.height);
        }
    }
    scene.setModels(models);
    if (std::getenv("MA4_DUMP_TYPE")) { // MA4_DUMP_TYPE=18: print the cubes of that recorded type
        const int32_t mi = models->modelFor(static_cast<uint32_t>(std::atoi(std::getenv("MA4_DUMP_TYPE"))));
        if (mi >= 0) {
            auto const& tex = models->images[static_cast<size_t>(models->models[static_cast<size_t>(mi)].image)];
            Image3D dump;
            dump.resize(tex.w, tex.h);
            for (size_t i = 0; i < tex.px.size(); ++i) { // alpha 0 -> magenta so that holes are visible
                dump.px[i] = (tex.px[i] >> 24) == 0 ? 0xFFFF00FFu : (tex.px[i] | 0xFF000000u);
            }
            savePng(out + L"\\dump_texture.png", dump);
            for (auto const& c : models->models[static_cast<size_t>(mi)].cubes) {
                std::printf("  cube c(%.2f %.2f %.2f) h(%.2f %.2f %.2f) uv+z(%.0f %.0f %.0f %.0f)\n", c.c[0], c.c[1], c.c[2], c.h[0], c.h[1], c.h[2], c.uv[4][0],
                            c.uv[4][1], c.uv[4][2], c.uv[4][3]);
            }
        }
    }

    // a copy of the world with a flat, empty stage (grass at y 63, air above) so that the lineup is not hidden by hills / trees
    ReplayWorld stageWorld = *world;
    {
        auto idOf = [&](char const* n) {
            for (size_t i = 0; i < stageWorld.palette.size(); ++i) {
                if (stageWorld.palette[i].name == n) return static_cast<uint16_t>(i);
            }
            return static_cast<uint16_t>(0);
        };
        const uint16_t grass = idOf("grass_block"), dirt = idOf("dirt");
        for (int x = -24; x <= 24; ++x) {
            for (int z = -12; z <= 12; ++z) {
                for (int y = 58; y <= 79; ++y) {
                    const uint16_t id = y < 63 ? dirt : (y == 63 ? grass : static_cast<uint16_t>(0));
                    ReplayWorldSection* sec = nullptr;
                    for (auto& s : stageWorld.sections) {
                        if (s.cx == (x >> 4) && s.cz == (z >> 4) && s.sy == (y >> 4)) {
                            sec = &s;
                            break;
                        }
                    }
                    if (!sec) {
                        stageWorld.sections.emplace_back();
                        sec = &stageWorld.sections.back();
                        sec->cx = x >> 4;
                        sec->cz = z >> 4;
                        sec->sy = static_cast<int16_t>(y >> 4);
                    }
                    sec->ids[static_cast<size_t>(((((z & 15) << 4) | (x & 15)) << 4) | (y & 15))] = id;
                }
            }
        }
    }
    WorldScene stage;
    stage.build(stageWorld);
    stage.setMaterials(set);
    stage.setSkins(skins);
    stage.setModels(models);

    auto stand = [&](float x, float z, float yaw, uint32_t type, bool player, wchar_t const* name, bool onStage = false) {
        WorldEntityDraw e;
        e.x = x;
        e.z = z;
        e.y = onStage ? 64.f : static_cast<float>(synth::terrainHeight(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(z)))) + 1.f;
        e.yaw = yaw;
        e.player = player;
        e.color = worldEntityColor(type, player);
        scene.assignModel(e, type, name);
        return e;
    };

    std::vector<WorldEntityDraw> ents;
    ents.push_back(stand(0.f, -6.f, 160.f, 0, true, L"Alpha"));
    ents.push_back(stand(4.f, -3.f, 70.f, 0, true, L"Beta"));
    ents.push_back(stand(-4.f, -2.f, 20.f, 14, false, L""));

    // a row of everything, all facing the camera (yaw 0 looks along +z, the camera at z > 0 looks toward -z with yaw 180), then the same
    // from behind (entities yaw 180) / the side (yaw 90)
    // (players: Alpha = classic arms, Beta = slim arms, Nobody = no recorded skin -> the game's default one; then the mobs)
    struct Slot {
        uint32_t type;
        bool player;
        wchar_t const* name;
        float width; // room it needs
    };
    std::vector<Slot> slots = { { 0, true, L"Alpha", 1.7f }, { 0, true, L"Beta", 1.7f }, { 0, true, L"Nobody", 1.7f } };
    for (auto const& t : types) slots.push_back({ t.first, false, L"", (t.second == "minecraft:horse" || t.second == "minecraft:cow") ? 2.6f : 2.0f });
    auto lineupIdx = [&](float yaw, std::vector<size_t> const& idx) {
        std::vector<WorldEntityDraw> row;
        float total = 0.f;
        for (size_t i : idx) total += slots[i].width;
        float x = -total * 0.5f;
        for (size_t i : idx) {
            row.push_back(stand(x + slots[i].width * 0.5f, 0.f, yaw, slots[i].type, slots[i].player, slots[i].name, true));
            x += slots[i].width;
        }
        return row;
    };
    auto lineup = [&](float yaw, size_t from, size_t to) {
        std::vector<size_t> idx;
        for (size_t i = from; i < to && i < slots.size(); ++i) idx.push_back(i);
        return lineupIdx(yaw, idx);
    };
    std::vector<WorldEntityDraw> rowV = lineupIdx(0.f, { 10 }), rowVSide = lineupIdx(90.f, { 10 }), rowC = lineupIdx(0.f, { 7, 10, 11, 12 }), rowD = lineupIdx(0.f, { 13, 14, 15 }), rowCSide = lineupIdx(90.f, { 7, 10, 11, 12 });
    std::vector<WorldEntityDraw> rowA = lineup(0.f, 0, 8), rowB = lineup(0.f, 8, 16), rowABack = lineup(180.f, 0, 8), rowBBack = lineup(180.f, 8, 16),
                                 rowASide = lineup(90.f, 0, 8), rowBSide = lineup(90.f, 8, 16), rowPlayers = lineup(0.f, 0, 3), rowPlayersBack = lineup(180.f, 0, 3);

    struct View {
        char const* name;
        float x, y, z, yaw, pitch;
        std::vector<WorldEntityDraw> const* ents;
        WorldScene const* sc;
    };
    const View views[] = {
        { "world_a_overview", -22.f, 92.f, -48.f, 30.f, -28.f, &ents, &scene },
        { "world_b_ground", -8.f, 66.f, -16.f, 25.f, -4.f, &ents, &scene },
        { "world_c_house", 4.f, 68.f, -26.f, -10.f, -8.f, &ents, &scene },
        { "world_d_lake", -12.f, 62.5f, 12.f, 100.f, -3.f, &ents, &scene },
        { "world_e_underwater", -30.f, 52.f, 20.f, 40.f, 8.f, &ents, &scene },
        { "world_f_lava", 22.f, 70.f, 22.f, -45.f, -22.f, &ents, &scene },
        { "world_g_lineup_a_front", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowA, &stage },
        { "world_g_lineup_b_front", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowB, &stage },
        { "world_h_lineup_a_back", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowABack, &stage },
        { "world_h_lineup_b_back", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowBBack, &stage },
        { "world_i_lineup_a_side", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowASide, &stage },
        { "world_i_lineup_b_side", 0.f, 65.9f, 10.5f, 180.f, 6.f, &rowBSide, &stage },
        { "world_j_players_front", 0.f, 65.9f, 4.6f, 180.f, 4.f, &rowPlayers, &stage },
        { "world_m_villager", 0.f, 65.4f, 4.2f, 180.f, 4.f, &rowV, &stage },
        { "world_m_villager_side", 0.f, 65.4f, 4.2f, 180.f, 4.f, &rowVSide, &stage },
        { "world_l_mobs_c",0.f, 65.6f, 6.5f, 180.f, 6.f, &rowC, &stage },
        { "world_l_mobs_c_side", 0.f, 65.6f, 6.5f, 180.f, 6.f, &rowCSide, &stage },
        { "world_l_mobs_d", 0.f, 65.9f, 7.5f, 180.f, 6.f, &rowD, &stage },
        { "world_k_players_back",0.f, 65.9f, 4.6f, 180.f, 4.f, &rowPlayersBack, &stage },
    };
    const int W = 960, H = 540;
    Image3D img;
    img.resize(W, H);
    for (auto const& v : views) {
        Cam3D cam;
        cam.x = v.x;
        cam.y = v.y;
        cam.z = v.z;
        cam.yaw = v.yaw;
        cam.pitch = v.pitch;
        cam.fovX = 78.f;
        v.sc->render(cam, img, 150.f, *v.ents);
        if (!bench) {
            std::wstring name(v.name, v.name + std::strlen(v.name));
            savePng(out + L"\\" + name + L".png", img);
        }
    }

    if (bench) {
        const int sizes[][2] = { { 480, 270 }, { 640, 360 }, { 800, 450 }, { 960, 540 } };
        for (auto& sz : sizes) {
            Image3D im;
            im.resize(sz[0], sz[1]);
            Cam3D cam;
            cam.x = -8.f;
            cam.y = 66.f;
            cam.z = -16.f;
            cam.pitch = -4.f;
            cam.fovX = 78.f;
            scene.render(cam, im, 150.f, ents);
            double total = 0, worst = 0;
            const int n = 40;
            for (int i = 0; i < n; ++i) {
                cam.yaw = 25.f + static_cast<float>(i) * 9.f;
                const double a = nowMs();
                scene.render(cam, im, 150.f, ents);
                const double ms = nowMs() - a;
                total += ms;
                worst = std::max(worst, ms);
            }
            std::printf("render %dx%d: avg %.2f ms, worst %.2f ms\n", sz[0], sz[1], total / n, worst);
        }
    }
    return 0;
}
