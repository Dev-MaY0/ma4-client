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

    std::vector<WorldEntityDraw> ents;
    {
        WorldEntityDraw p;
        p.x = 0.f;
        p.z = -6.f;
        p.y = static_cast<float>(synth::terrainHeight(0, -6)) + 1.f;
        p.yaw = 160.f;
        p.player = true;
        p.color = worldEntityColor(1, true);
        ents.push_back(p);
        p.x = 4.f;
        p.z = -3.f;
        p.y = static_cast<float>(synth::terrainHeight(4, -3)) + 1.f;
        p.yaw = 70.f;
        p.color = worldEntityColor(7, true);
        ents.push_back(p);
        WorldEntityDraw m;
        m.x = -4.f;
        m.z = -2.f;
        m.y = static_cast<float>(synth::terrainHeight(-4, -2)) + 1.f;
        m.yaw = 20.f;
        m.color = worldEntityColor(300, false);
        ents.push_back(m);
    }

    struct View {
        char const* name;
        float x, y, z, yaw, pitch;
    };
    const View views[] = {
        { "world_a_overview", -22.f, 92.f, -48.f, 30.f, -28.f },
        { "world_b_ground", -8.f, 66.f, -16.f, 25.f, -4.f },
        { "world_c_house", 4.f, 68.f, -26.f, -10.f, -8.f },
        { "world_d_lake", -12.f, 62.5f, 12.f, 100.f, -3.f },
        { "world_e_underwater", -30.f, 52.f, 20.f, 40.f, 8.f },
        { "world_f_lava", 22.f, 70.f, 22.f, -45.f, -22.f },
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
        scene.render(cam, img, 150.f, ents);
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
