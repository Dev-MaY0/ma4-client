// Standalone visual harness for the ios:: UI toolkit. Renders the shell to PNG files with Direct2D.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#include "client/screen/ios/IosCards.h"
#include "client/screen/ios/IosReplay3D.h"
#include "client/screen/ios/IosShell.h"
#include "world_synth.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <wincodec.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace ios;

struct Env {
    ComPtr<ID3D11Device> d3d;
    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1Device> d2dDevice;
    ComPtr<ID2D1DeviceContext> ctx;
    ComPtr<IDWriteFactory> dwrite;
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<ID2D1SolidColorBrush> brush;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IDWriteTextFormat> fonts[5];
    ComPtr<ID2D1Bitmap1> logo;
    ComPtr<ID2D1Bitmap1> blurCopy;
    ComPtr<ID2D1Effect> blurFx;
    ComPtr<ID3D11DeviceContext> imm;
    ComPtr<ID3D11Query> query;
    UINT w = 1920, h = 1080;
};

static void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        std::printf("FAILED %s hr=0x%08lx\n", what, static_cast<unsigned long>(hr));
        std::exit(1);
    }
}

static bool initEnv(Env& e) {
    check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitialize");
    D3D_FEATURE_LEVEL fl;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                   D3D11_SDK_VERSION, e.d3d.GetAddressOf(), &fl, nullptr);
    if (FAILED(hr)) {
        check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                D3D11_SDK_VERSION, e.d3d.GetAddressOf(), &fl, nullptr),
              "D3D11CreateDevice");
    }
    ComPtr<IDXGIDevice> dxgi;
    check(e.d3d.As(&dxgi), "dxgi");
    {
        ComPtr<IDXGIAdapter> ad;
        DXGI_ADAPTER_DESC desc {};
        if (SUCCEEDED(dxgi->GetAdapter(ad.GetAddressOf())) && SUCCEEDED(ad->GetDesc(&desc))) {
            std::wprintf(L"adapter: %s (%llu MB)%c", desc.Description, static_cast<unsigned long long>(desc.DedicatedVideoMemory >> 20), L'\n');
        }
    }
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_MULTI_THREADED, __uuidof(ID2D1Factory1), nullptr,
                            reinterpret_cast<void**>(e.d2dFactory.GetAddressOf())),
          "D2D1CreateFactory");
    check(e.d2dFactory->CreateDevice(dxgi.Get(), e.d2dDevice.GetAddressOf()), "CreateDevice");
    check(e.d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, e.ctx.GetAddressOf()), "CreateDC");
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                              reinterpret_cast<IUnknown**>(e.dwrite.GetAddressOf())),
          "DWrite");
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IWICImagingFactory),
                           reinterpret_cast<void**>(e.wic.GetAddressOf())),
          "WIC");

    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    check(e.ctx->CreateBitmap(D2D1::SizeU(e.w, e.h), nullptr, 0, bp, e.target.GetAddressOf()), "target");
    e.ctx->SetTarget(e.target.Get());
    check(e.ctx->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), e.brush.GetAddressOf()), "brush");

    std::wstring fam = defaultFontFamily();
    std::wprintf(L"font family: %s\n", fam.c_str());
    const DWRITE_FONT_WEIGHT weights[5] = { DWRITE_FONT_WEIGHT_LIGHT, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_WEIGHT_MEDIUM,
                                            DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_WEIGHT_BOLD };
    for (int i = 0; i < 5; ++i) {
        check(e.dwrite->CreateTextFormat(fam.c_str(), nullptr, weights[i], DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                         10.f, L"en-us", e.fonts[i].GetAddressOf()),
              "textformat");
    }
    return true;
}

static void writePng(Env& e, const wchar_t* path) {
    D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                         D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> cpu;
    check(e.ctx->CreateBitmap(D2D1::SizeU(e.w, e.h), nullptr, 0, bp, cpu.GetAddressOf()), "cpu bitmap");
    check(cpu->CopyFromBitmap(nullptr, e.target.Get(), nullptr), "copy");
    D2D1_MAPPED_RECT mr;
    check(cpu->Map(D2D1_MAP_OPTIONS_READ, &mr), "map");

    ComPtr<IWICBitmap> wb;
    check(e.wic->CreateBitmapFromMemory(e.w, e.h, GUID_WICPixelFormat32bppPBGRA, mr.pitch, mr.pitch * e.h, mr.bits,
                                        wb.GetAddressOf()),
          "wicbitmap");
    ComPtr<IWICStream> stream;
    check(e.wic->CreateStream(stream.GetAddressOf()), "stream");
    check(stream->InitializeFromFilename(path, GENERIC_WRITE), "stream init");
    ComPtr<IWICBitmapEncoder> enc;
    check(e.wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, enc.GetAddressOf()), "encoder");
    check(enc->Initialize(stream.Get(), WICBitmapEncoderNoCache), "enc init");
    ComPtr<IWICBitmapFrameEncode> frame;
    check(enc->CreateNewFrame(frame.GetAddressOf(), nullptr), "frame");
    check(frame->Initialize(nullptr), "frame init");
    check(frame->SetSize(e.w, e.h), "size");
    WICPixelFormatGUID pf = GUID_WICPixelFormat32bppBGRA;
    check(frame->SetPixelFormat(&pf), "pf");
    check(frame->WriteSource(wb.Get(), nullptr), "write");
    check(frame->Commit(), "commit");
    check(enc->Commit(), "enc commit");
    cpu->Unmap();
    std::wprintf(L"wrote %s\n", path);
}

static void drawScene(Env& e, bool bright, bool doBlur = true) {
    auto* c = e.ctx.Get();
    D2D1_SIZE_F sz = c->GetSize();
    // sky gradient
    ComPtr<ID2D1GradientStopCollection> coll;
    D2D1_GRADIENT_STOP stops[3];
    if (bright) {
        stops[0] = { 0.f, D2D1::ColorF(0.45f, 0.70f, 0.98f, 1.f) };
        stops[1] = { 0.6f, D2D1::ColorF(0.75f, 0.88f, 1.0f, 1.f) };
        stops[2] = { 1.f, D2D1::ColorF(0.95f, 0.97f, 1.0f, 1.f) };
    } else {
        stops[0] = { 0.f, D2D1::ColorF(0.02f, 0.03f, 0.10f, 1.f) };
        stops[1] = { 0.6f, D2D1::ColorF(0.06f, 0.10f, 0.22f, 1.f) };
        stops[2] = { 1.f, D2D1::ColorF(0.10f, 0.16f, 0.30f, 1.f) };
    }
    c->CreateGradientStopCollection(stops, 3, coll.GetAddressOf());
    ComPtr<ID2D1LinearGradientBrush> sky;
    c->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, sz.height * 0.62f)),
                                 coll.Get(), sky.GetAddressOf());
    c->FillRectangle(D2D1::RectF(0, 0, sz.width, sz.height), sky.Get());
    // ground
    e.brush->SetColor(bright ? D2D1::ColorF(0.30f, 0.60f, 0.22f) : D2D1::ColorF(0.07f, 0.18f, 0.07f));
    c->FillRectangle(D2D1::RectF(0, sz.height * 0.62f, sz.width, sz.height), e.brush.Get());
    // blocky trees / hills
    unsigned seed = 7;
    auto rnd = [&]() {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<float>((seed >> 8) & 0xFFFF) / 65535.f;
    };
    for (int i = 0; i < 90; ++i) {
        float x = rnd() * sz.width, y = sz.height * 0.55f + rnd() * sz.height * 0.45f;
        float s = 30.f + rnd() * 90.f;
        float shade = 0.15f + rnd() * 0.5f;
        e.brush->SetColor(bright ? D2D1::ColorF(shade * 0.8f, 0.4f + shade * 0.4f, shade * 0.4f) : D2D1::ColorF(shade * 0.2f, shade * 0.5f, shade * 0.2f));
        c->FillRectangle(D2D1::RectF(x, y, x + s, y + s), e.brush.Get());
    }
    // crosshair + hotbar to sell the "in game" look
    e.brush->SetColor(D2D1::ColorF(1, 1, 1, 0.9f));
    c->FillRectangle(D2D1::RectF(sz.width / 2 - 1, sz.height / 2 - 12, sz.width / 2 + 1, sz.height / 2 + 12), e.brush.Get());
    c->FillRectangle(D2D1::RectF(sz.width / 2 - 12, sz.height / 2 - 1, sz.width / 2 + 12, sz.height / 2 + 1), e.brush.Get());
    if (!doBlur) return;
    // blur everything drawn so far (menu blur); same effect settings as the game's menu blur
    if (!e.blurCopy) {
        D2D1_BITMAP_PROPERTIES1 bp = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        c->CreateBitmap(D2D1::SizeU(e.w, e.h), nullptr, 0, bp, e.blurCopy.GetAddressOf());
        c->CreateEffect(CLSID_D2D1GaussianBlur, e.blurFx.GetAddressOf());
    }
    c->Flush();
    e.blurCopy->CopyFromBitmap(nullptr, e.target.Get(), nullptr);
    e.blurFx->SetInput(0, e.blurCopy.Get());
    e.blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_STANDARD_DEVIATION, 18.f);
    e.blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_BORDER_MODE, D2D1_BORDER_MODE_HARD);
    e.blurFx->SetValue(D2D1_GAUSSIANBLUR_PROP_OPTIMIZATION, D2D1_GAUSSIANBLUR_OPTIMIZATION_SPEED);
    c->DrawImage(e.blurFx.Get());
}

// ---------------------------------------------------------------------------------------------------------------
struct Fake {
    bool enabled = true;
    bool boolA = true, boolB = false, boolC = true;
    float sliderA = 0.35f, sliderB = 12.f, sliderC = 140.f;
    int choiceA = 1, choiceB = 2;
    int keyA = 'Z';
    Col colorA = Col(0.04f, 0.52f, 1.f, 1.f), colorB = Col(1.f, 0.62f, 0.f, 0.55f);
    std::wstring textA = L"[%FPS%] FPS";
} fake;

static bool g_recording = false;
static bool g_replayViewer = false;
static bool g_replay3d = false;
static float g_cam3d[3] = { 0.f, 34.f, 28.f }; // yaw offset, pitch down, distance
static bool g_world = false;                   // the clip carries recorded blocks: the viewer's World view
static int g_worldCam = 0;                     // 0 chase, 1 POV, 2 free

// surface height of the synthetic world (the same formula the terrain chunks below are built from)
static float syntheticTop(float wx, float wz) {
    float h = 66.f + 16.f * std::sin(wx * 0.019f) * std::cos(wz * 0.016f) + 7.f * std::sin(wx * 0.06f + wz * 0.045f) +
              2.5f * std::sin(wx * 0.23f) * std::sin(wz * 0.21f);
    return std::max(62.f, std::floor(h));
}

static std::shared_ptr<ReplayClip> makeClip() {
    auto clip = std::make_shared<ReplayClip>();
    clip->title = L"2026-11-10  14:22:05";
    const int n = 1200;
    clip->duration = n * 0.05f;
    for (int i = 0; i < n; ++i) {
        ReplayFrame fr;
        fr.t = i * 0.05f;
        float a = i * 0.012f;
        fr.px = 120.f * std::cos(a) + 30.f * std::cos(a * 3.f);
        fr.pz = 80.f * std::sin(a) + 20.f * std::sin(a * 2.f);
        fr.py = syntheticTop(fr.px, fr.pz) + 1.f; // standing on the surface
        fr.yaw = a * 57.29f + 90.f;
        for (int k = 0; k < 6; ++k) {
            ReplayEntity e;
            e.id = 100 + k;
            e.player = k < 2;
            e.name = k < 2 ? (k == 0 ? L"Steve" : L"Alex") : L"";
            e.x = fr.px + 14.f * std::cos(a * 0.5f + k) + k * 5.f;
            e.z = fr.pz + 12.f * std::sin(a * 0.6f + k * 2.f) - k * 4.f;
            e.y = syntheticTop(e.x, e.z) + 1.f;
            fr.entities.push_back(e);
        }
        clip->frames.push_back(fr);
    }
    // synthetic terrain: rolling hills with water, sand, grass, forest, rock and snow
    for (int cz = -12; cz < 12; ++cz) {
        for (int cx = -14; cx < 14; ++cx) {
            ReplayTerrainChunk ch;
            ch.cx = cx;
            ch.cz = cz;
            for (int lz = 0; lz < 16; ++lz) {
                for (int lx = 0; lx < 16; ++lx) {
                    float wx = static_cast<float>(cx * 16 + lx), wz = static_cast<float>(cz * 16 + lz);
                    float h = 66.f + 16.f * std::sin(wx * 0.019f) * std::cos(wz * 0.016f) + 7.f * std::sin(wx * 0.06f + wz * 0.045f) +
                              2.5f * std::sin(wx * 0.23f) * std::sin(wz * 0.21f);
                    int hi = static_cast<int>(std::floor(h));
                    uint8_t r, g, b;
                    if (h < 62.f) {
                        float depth = std::min(12.f, 62.f - h);
                        float f = 1.f - depth * 0.035f;
                        r = static_cast<uint8_t>(52 * f), g = static_cast<uint8_t>(98 * f), b = static_cast<uint8_t>(214 * f);
                        hi = 62;
                    } else if (h < 64.f) {
                        r = 219, g = 207, b = 142;
                    } else if (h < 84.f) {
                        bool tree = std::sin(wx * 0.9f + wz * 1.3f) * std::sin(wx * 0.37f - wz * 0.5f) > 0.78f;
                        if (tree) {
                            r = 52, g = 120, b = 36;
                            hi += 5;
                        } else {
                            r = 88, g = 148, b = 56;
                        }
                    } else if (h < 92.f) {
                        r = 125, g = 125, b = 125;
                    } else {
                        r = 249, g = 254, b = 254;
                    }
                    size_t i = static_cast<size_t>(lz * 16 + lx);
                    ch.rgb[i * 3] = r;
                    ch.rgb[i * 3 + 1] = g;
                    ch.rgb[i * 3 + 2] = b;
                    ch.height[i] = static_cast<int16_t>(hi);
                }
            }
            clip->terrain.push_back(ch);
        }
    }
    clip->markers.push_back({ 14.f, clip->frames[280].px, clip->frames[280].pz });
    clip->markers.push_back({ 36.f, clip->frames[720].px, clip->frames[720].pz });
    return clip;
}

// A recording with blocks: the player walks a loop around the synthetic world's house (inside the recorded area)
static std::shared_ptr<ReplayClip> makeWorldClip() {
    auto clip = std::make_shared<ReplayClip>();
    clip->title = L"2026-11-10  14:22:05";
    static std::shared_ptr<ReplayWorld> world = synth::makeWorld();
    clip->world = *world;
    clip->terrain = makeClip()->terrain; // so that the 3D / World / Map chips are all there
    // skins of the recorded players (original test skins) and the names of the mob types, as the recorder stores them
    clip->selfName = L"Alpha";
    clip->skins.push_back(synth::makeSkin(0, false, L"Alpha"));
    clip->skins.push_back(synth::makeSkin(1, true, L"Beta"));
    clip->entityTypes = { { 12u, "minecraft:pig" }, { 13u, "minecraft:cow" }, { 14u, "minecraft:zombie" }, { 15u, "minecraft:sheep" } };
    const int n = 1200;
    clip->duration = n * 0.05f;
    for (int i = 0; i < n; ++i) {
        ReplayFrame fr;
        fr.t = i * 0.05f;
        const float a = i * 0.012f;
        fr.px = 12.f + 22.f * std::cos(a);
        fr.pz = -2.f + 22.f * std::sin(a);
        fr.py = static_cast<float>(synth::terrainHeight(static_cast<int>(std::floor(fr.px)), static_cast<int>(std::floor(fr.pz)))) + 1.f;
        fr.yaw = a * 57.29f + 180.f; // walking along the loop: forward is the tangent
        fr.pitch = 8.f;
        for (int k = 0; k < 6; ++k) {
            ReplayEntity e;
            e.id = 100 + k;
            e.type = k < 2 ? 319u : 10u + static_cast<uint32_t>(k);
            e.player = k < 2;
            e.name = k < 2 ? (k == 0 ? L"Beta" : L"Nobody") : L""; // "Nobody" has no recorded skin: the game's default one is used
            e.x = fr.px + 5.f * std::cos(a * 0.5f + k * 1.7f) + k * 1.5f;
            e.z = fr.pz + 5.f * std::sin(a * 0.6f + k * 2.f) - k;
            e.y = static_cast<float>(synth::terrainHeight(static_cast<int>(std::floor(e.x)), static_cast<int>(std::floor(e.z)))) + 1.f;
            e.yaw = 40.f * k;
            fr.entities.push_back(e);
        }
        clip->frames.push_back(fr);
    }
    clip->markers.push_back({ 14.f, 20.f, -6.f });
    return clip;
}

static void buildFrame(Frame& f, Env& e, bool hudPreview) {
    f.replay.available = true;
    f.replay.recording = g_recording;
    f.replay.recordingSeconds = 83.f;
    f.replay.recordingMarkers = g_recording ? 2 : 0;
    f.replay.list = { { 11, L"2026-11-10  14:22:05", L"1:00  \u00B7  1.4 MB  \u00B7  2" }, { 12, L"2026-11-09  21:03:48", L"8:12  \u00B7  9.8 MB" } };
    f.replay.load = [](uint64_t) { return g_world ? makeWorldClip() : makeClip(); };
    f.replay.toggleRecording = [] {};
    f.replay.addMarker = [] {};
    f.replay.remove = [](uint64_t) {};
    f.replay.openInMinecraft = [](std::shared_ptr<ios::ReplayClip>) {};
    f.replay.playInMinecraft = [](std::shared_ptr<ios::ReplayClip>) {};
    f.replay.openStatus = L"Restarting Minecraft into the replay. This takes about half a minute.";
    f.version = L"v1.10.0";
    f.str.appName = L"ma4";
    f.logo = e.logo.Get();
    struct M {
        const char* name;
        const wchar_t* disp;
        const wchar_t* desc;
        bool hud;
        ModuleRow::Trailing tr;
    };
    static const M mods[] = {
        { "Zoom", L"Zoom", L"Zoom in with a key. Scroll to change the zoom level.", false, ModuleRow::Trailing::Toggle },
        { "Fullbright", L"Fullbright", L"See clearly in the dark by raising the gamma.", false, ModuleRow::Trailing::Toggle },
        { "FPS", L"FPS Counter", L"Shows the current frames per second.", true, ModuleRow::Trailing::Toggle },
        { "Keystrokes", L"Keystrokes", L"Displays the keys you press and your mouse clicks.", true, ModuleRow::Trailing::Toggle },
        { "CPS", L"CPS Counter", L"Counts the clicks per second.", true, ModuleRow::Trailing::Toggle },
        { "Ping", L"Ping Display", L"Displays your latency to the server.", true, ModuleRow::Trailing::Toggle },
        { "ToggleSprint", L"Toggle Sprint / Sneak", L"Sprint and sneak without holding the keys.", false, ModuleRow::Trailing::Toggle },
        { "Freelook", L"Freelook", L"Look around without turning your player.", false, ModuleRow::Trailing::HoldKey },
        { "MotionBlur", L"Motion Blur", L"Smooths fast camera motion.", false, ModuleRow::Trailing::Toggle },
        { "Armor", L"Armor HUD", L"Shows your armor durability.", true, ModuleRow::Trailing::Toggle },
        { "Coords", L"Coordinates", L"Displays your position in the world.", true, ModuleRow::Trailing::Toggle },
        { "Hitboxes", L"Hitboxes", L"Draws entity hitboxes.", false, ModuleRow::Trailing::Open },
        { "Clock", L"Clock", L"Shows the current time.", true, ModuleRow::Trailing::Toggle },
        { "Waila", L"WAILA", L"Shows what block or entity you are looking at.", true, ModuleRow::Trailing::Toggle },
        { "Direction", L"Direction HUD", L"A compass that shows your facing direction.", true, ModuleRow::Trailing::Toggle },
    };
    uint64_t idc = 100;
    for (auto& m : mods) {
        ModuleRow r;
        r.id = idc++;
        r.key = m.name;
        r.name = m.disp;
        r.desc = m.desc;
        r.inHud = m.hud;
        r.inGame = true;
        r.trailing = m.tr;
        r.enabled = (idc % 3) != 0;
        r.keyText = L"V";
        f.modules.push_back(r);
    }
    for (int i = 0; i < 3; ++i) {
        ModuleRow r;
        r.id = 900 + i;
        r.key = "plugin" + std::to_string(i);
        static const wchar_t* names[] = { L"Auto Sprint Plus", L"Damage Indicator", L"Mini Map" };
        r.name = names[i];
        r.desc = L"Community plugin";
        r.author = L"someone";
        r.market = true;
        r.inGame = false;
        r.trailing = i == 1 ? ModuleRow::Trailing::Installed : ModuleRow::Trailing::Install;
        f.modules.push_back(r);
    }

    auto row = [](SettingRow::Kind k, uint64_t id, std::wstring title, std::wstring sub = L"") {
        SettingRow r;
        r.kind = k;
        r.id = id;
        r.title = std::move(title);
        r.subtitle = std::move(sub);
        return r;
    };

    f.detail = [&, hudPreview](uint64_t id, ModuleDetail& d) {
        d.name = L"Keystrokes";
        d.desc = L"Displays the keys you press and your mouse clicks on screen.";
        d.key = "Keystrokes";
        d.enabled = fake.enabled;
        d.setEnabled = [](bool v) { fake.enabled = v; };
        if (hudPreview) {
            d.hasPreview = true;
            d.previewSize = Vec2(220.f, 52.f);
            d.drawPreview = [](Rect const& area) {
                Ui& ui = Ui::get();
                Rect pill(area.centerX() - ui.S(80.f), area.centerY() - ui.S(22.f), area.centerX() + ui.S(80.f), area.centerY() + ui.S(22.f));
                ui.rrect(pill, ui.S(14.f), Col(0.11f, 0.11f, 0.12f, 0.78f));
                ui.rrectStroke(pill, ui.S(14.f), Col(1.f, 1.f, 1.f, 0.12f), 1.f);
                ui.text(pill, L"144 FPS", TextStyle(Font::Semibold, ui.S(20.f), Col(1.f, 1.f, 1.f, 1.f), HAlign::Center, VAlign::Center));
            };
        }
        SettingsSection key;
        {
            auto r = row(SettingRow::Kind::Key, 11, L"Keybind", L"The key used to toggle this module.");
            r.keycode = &fake.keyA;
            r.keyText = L"Z";
            key.rows.push_back(r);
        }
        d.sections.push_back(std::move(key));
        SettingsSection main;
        main.header = L"APPEARANCE";
        {
            auto r = row(SettingRow::Kind::Toggle, 21, L"Background", L"Draw a rounded background behind the text.");
            r.boolean = &fake.boolA;
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Toggle, 22, L"Outline");
            r.boolean = &fake.boolB;
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Slider, 23, L"Corner Radius", L"How round the background corners are.");
            r.number = &fake.sliderB;
            r.lo = 0.f;
            r.hi = 20.f;
            r.step = 1.f;
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Slider, 24, L"Size");
            r.number = &fake.sliderA;
            r.lo = 0.f;
            r.hi = 1.f;
            r.step = 0.05f;
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Choice, 25, L"Alignment");
            r.choice = &fake.choiceA;
            r.options = { L"Center", L"Left", L"Right" };
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Choice, 26, L"Language", L"Pick a language for the interface.");
            r.choice = &fake.choiceB;
            r.options = { L"System Default", L"English (US)", L"日本語", L"Español", L"Français", L"Deutsch", L"Русский", L"Português" };
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Color, 27, L"Text Color");
            r.color = fake.colorA;
            r.setColor = [](Col c, bool) { fake.colorA = c; };
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Color, 28, L"Background Color");
            r.color = fake.colorB;
            r.setColor = [](Col c, bool) { fake.colorB = c; };
            main.rows.push_back(r);
        }
        {
            auto r = row(SettingRow::Kind::Text, 29, L"Prefix");
            r.str = &fake.textA;
            main.rows.push_back(r);
        }
        d.sections.push_back(std::move(main));
        d.reset = [] {};
        (void)id;
        return true;
    };

    // client settings
    {
        SettingsSection a;
        a.header = L"GENERAL";
        auto r1 = row(SettingRow::Kind::Key, 301, L"Menu Key", L"The key used to open the menu");
        r1.keycode = &fake.keyA;
        r1.keyText = L"M";
        a.rows.push_back(r1);
        auto r2 = row(SettingRow::Kind::Choice, 302, L"Language", L"Language selection");
        r2.choice = &fake.choiceB;
        r2.options = { L"System Default", L"English (US)", L"日本語", L"Español" };
        a.rows.push_back(r2);
        f.clientSettings.push_back(std::move(a));

        SettingsSection b;
        b.header = L"APPEARANCE";
        auto r3 = row(SettingRow::Kind::Color, 303, L"Accent Color", L"Tint used for controls");
        r3.color = fake.colorA;
        r3.setColor = [](Col c, bool) { fake.colorA = c; };
        b.rows.push_back(r3);
        auto r4 = row(SettingRow::Kind::Toggle, 304, L"Menu Blur", L"Whether blur is enabled or disabled for the menu");
        r4.boolean = &fake.boolC;
        b.rows.push_back(r4);
        auto r5 = row(SettingRow::Kind::Slider, 305, L"Blur Intensity", L"The intensity of the menu blur");
        r5.number = &fake.sliderC;
        r5.lo = 0.f;
        r5.hi = 300.f;
        r5.step = 1.f;
        b.rows.push_back(r5);
        f.clientSettings.push_back(std::move(b));
    }
    f.closeWindow = [] {};
    f.openHudEditor = [] {};
}

static std::wstring g_search;
static bool g_press = false;
static bool g_release = false; // with g_press: the button comes up again 6 frames before the end (a complete click)

static void renderScenario(Env& e, const wchar_t* out, bool light, bool bright, Section sec, bool detail, int popover,
                           bool colorSheet, float mouseX, float mouseY, float scroll, int frames = 90, bool preview = true,
                           bool rtl = false) {
    Shell shell;
    Frame f;
    buildFrame(f, e, preview);
    shell.reset(true);
    shell.selectSection(sec);
    if (!g_search.empty()) {
        auto se = shell.searchEdit();
        se->setText(g_search);
        se->setSelected(true);
        se->setCaretLocation(static_cast<int>(g_search.size()));
    }

    Ui& ui = Ui::get();
    ui.releaseDeviceResources();
    Gfx g;
    g.ctx = e.ctx.Get();
    g.brush = e.brush.Get();
    g.dwrite = e.dwrite.Get();
    ComPtr<ID2D1Factory> fac;
    e.ctx->GetFactory(fac.GetAddressOf());
    g.d2d = fac.Get();
    for (int i = 0; i < 5; ++i) g.fonts[i] = e.fonts[i].Get();

    Rect screen(0, 0, static_cast<float>(e.w), static_cast<float>(e.h));
    float scale = Shell::computeScale(screen);
    Palette pal = Palette::make(light ? Appearance::Light : Appearance::Dark, Col(light ? 0.f : 10.f / 255.f, light ? 122.f / 255.f : 132.f / 255.f, 1.f, 1.f));

    if (detail) shell.pushDetail(102);
    if (g_replayViewer) {
        shell.pushReplay(11);
        if (g_replay3d) shell.viewerSet3D(true, g_cam3d[0], g_cam3d[1], g_cam3d[2]);
        if (g_world) shell.viewerSetWorld(g_worldCam, g_cam3d[0], g_cam3d[1], g_cam3d[2]);
        if (g_world && g_worldCam == 2) shell.viewerSetFreeCam(2.f, 76.f, -40.f, 12.f, -22.f);
    }
    bool didPop = false, didSheet = false;
    for (int i = 0; i < frames; ++i) {
        e.ctx->BeginDraw();
        e.ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        drawScene(e, bright);
        Input in;
        in.mouse = Vec2(mouseX, mouseY);
        in.dt = 1.f / 60.f;
        in.down = g_press && i >= frames - 14 && !(g_release && i >= frames - 6);
        in.pressed = g_press && i == frames - 14;
        in.wheel = (i == frames - 40) ? scroll : 0.f;
        ui.beginFrame(g, in, pal, scale, rtl);
        if (popover >= 0 && !didPop && i == frames - 30) {
            ModuleDetail d;
            f.detail(102, d);
            for (auto& sec2 : d.sections) {
                for (auto& r : sec2.rows) {
                    if (r.kind == SettingRow::Kind::Choice && r.id == static_cast<uint64_t>(popover)) {
                        shell.openPopover(r, Rect(screen.getWidth() * 0.62f, screen.getHeight() * 0.58f, screen.getWidth() * 0.78f, screen.getHeight() * 0.62f));
                        didPop = true;
                    }
                }
            }
        }
        if (colorSheet && !didSheet && i == frames - 30) {
            ModuleDetail d;
            f.detail(102, d);
            for (auto& sec2 : d.sections) {
                for (auto& r : sec2.rows) {
                    if (r.kind == SettingRow::Kind::Color && !didSheet) {
                        shell.openColorSheet(r);
                        didSheet = true;
                    }
                }
            }
        }
        if (g_replayViewer && i == frames - 50) shell.viewerSeek(g_world ? 20.f : 34.f, false);
        if (g_world) Sleep(14); // texture loader and render jobs run on their own threads
        shell.frame(ui, screen, f, true);
        ui.endFrame();
        HRESULT hr = e.ctx->EndDraw();
        if (FAILED(hr)) {
            std::printf("EndDraw failed 0x%08lx at frame %d\n", static_cast<unsigned long>(hr), i);
            break;
        }
    }
    writePng(e, out);
}


// ---------------------------------------------------------------------------------------------------------------
// --bench: frame cost of the menu. Each frame is a fake game scene, optionally the menu blur, optionally the menu;
// the GPU is waited on after every frame so the numbers are what a game frame would pay.
static void syncGpu(Env& e) {
    if (!e.imm) {
        e.d3d->GetImmediateContext(e.imm.GetAddressOf());
        D3D11_QUERY_DESC qd {};
        qd.Query = D3D11_QUERY_EVENT;
        e.d3d->CreateQuery(&qd, e.query.GetAddressOf());
    }
    e.imm->End(e.query.Get());
    e.imm->Flush();
    while (e.imm->GetData(e.query.Get(), nullptr, 0, 0) == S_FALSE) {
    }
}

static void bench(Env& e, const char* label, Section sec, bool detail, bool blur, bool withUi, int frames, bool viewer = false) {
    Shell shell;
    Frame f;
    buildFrame(f, e, true);
    shell.reset(true);
    shell.selectSection(sec);
    Ui& ui = Ui::get();
    ui.releaseDeviceResources();
    Gfx g;
    g.ctx = e.ctx.Get();
    g.brush = e.brush.Get();
    g.dwrite = e.dwrite.Get();
    ComPtr<ID2D1Factory> fac;
    e.ctx->GetFactory(fac.GetAddressOf());
    g.d2d = fac.Get();
    for (int i = 0; i < 5; ++i) g.fonts[i] = e.fonts[i].Get();
    Rect screen(0, 0, static_cast<float>(e.w), static_cast<float>(e.h));
    float scale = Shell::computeScale(screen);
    Palette pal = Palette::make(Appearance::Dark, Col(10.f / 255.f, 132.f / 255.f, 1.f, 1.f));
    if (detail) shell.pushDetail(102);
    if (viewer) shell.pushReplay(11);

    const int warm = 60;
    LARGE_INTEGER fq, t0, t1, c0, c1;
    QueryPerformanceFrequency(&fq);
    double cpuUi = 0.0;
    std::vector<double> times;
    unsigned long long layouts = 0, hits = 0, grads = 0, geos = 0, layers = 0;
    LARGE_INTEGER f0, f1;
    for (int i = 0; i < warm + frames; ++i) {
        if (i == warm) QueryPerformanceCounter(&t0);
        QueryPerformanceCounter(&f0);
        e.ctx->BeginDraw();
        e.ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        drawScene(e, false, blur);
        if (withUi) {
            Input in;
            in.mouse = Vec2(e.w * 0.36f + 200.f * std::sin(i * 0.05f), e.h * 0.35f + 100.f * std::cos(i * 0.07f));
            in.dt = 1.f / 60.f;
            QueryPerformanceCounter(&c0);
            ui.beginFrame(g, in, pal, scale, false);
            shell.frame(ui, screen, f, true);
            ui.endFrame();
            QueryPerformanceCounter(&c1);
            if (i >= warm) {
                cpuUi += static_cast<double>(c1.QuadPart - c0.QuadPart) / static_cast<double>(fq.QuadPart) * 1000.0;
                layouts += ui.stats.layouts;
                hits += ui.stats.layoutHits;
                grads += ui.stats.gradients;
                geos += ui.stats.geometries;
                layers += ui.stats.layers;
            }
        }
        HRESULT hr = e.ctx->EndDraw();
        if (FAILED(hr)) {
            std::printf("EndDraw failed 0x%08lx\n", static_cast<unsigned long>(hr));
            return;
        }
        syncGpu(e);
        QueryPerformanceCounter(&f1);
        if (i >= warm) times.push_back(static_cast<double>(f1.QuadPart - f0.QuadPart) / static_cast<double>(fq.QuadPart) * 1000.0);
    }
    QueryPerformanceCounter(&t1);
    std::sort(times.begin(), times.end());
    const double p50 = times[times.size() / 2], p95 = times[times.size() * 95 / 100], mx = times.back();
    int slow = 0;
    for (double v : times) slow += v > 10.0 ? 1 : 0;
    double total = static_cast<double>(t1.QuadPart - t0.QuadPart) / static_cast<double>(fq.QuadPart) * 1000.0 / frames;
    std::printf("%-34s frame %6.2f ms (p50 %5.2f p95 %5.2f max %5.2f, >10ms: %3d) | ui cpu %5.2f ms | per frame: layouts %5.1f (+%5.1f cached) gradients %5.1f geometries %5.1f layers %4.1f\n",
                label, total, p50, p95, mx, slow, cpuUi / frames, static_cast<double>(layouts) / frames, static_cast<double>(hits) / frames,
                static_cast<double>(grads) / frames, static_cast<double>(geos) / frames, static_cast<double>(layers) / frames);
}

static void runBench(Env& e) {
    const int n = 150;
    std::printf("bench %ux%u\n", e.w, e.h);
    bench(e, "scene only", Section::All, false, false, false, n);
    bench(e, "scene + menu blur", Section::All, false, true, false, n);
    bench(e, "scene + menu (modules)", Section::All, false, false, true, n);
    bench(e, "scene + blur + menu (modules)", Section::All, false, true, true, n);
    bench(e, "scene + blur + menu (detail)", Section::All, true, true, true, n);
    bench(e, "scene + blur + menu (settings)", Section::Settings, false, true, true, n);
    bench(e, "scene + blur + menu (replay)", Section::Replay, false, true, true, n);
    bench(e, "scene + blur + replay viewer", Section::Replay, false, true, true, n, true);
}


// ---------------------------------------------------------------------------------------------------------------
// HUD cards (Spotify "Now Playing" and the Tab key player list) on the fake game scene
static ComPtr<ID2D1BitmapBrush1> pixelBrush(Env& e, std::vector<uint32_t> const& bgra, UINT size, bool nearest) {
    ComPtr<ID2D1Bitmap> bmp;
    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    ComPtr<ID2D1Bitmap1> bmp1;
    if (FAILED(e.ctx->CreateBitmap(D2D1::SizeU(size, size), bgra.data(), size * 4, props, bmp.GetAddressOf()))) return {};
    ComPtr<ID2D1BitmapBrush1> brush;
    D2D1_BITMAP_BRUSH_PROPERTIES1 bp = D2D1::BitmapBrushProperties1(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                                    nearest ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_LINEAR);
    e.ctx->CreateBitmapBrush(bmp.Get(), &bp, nullptr, brush.GetAddressOf());
    return brush;
}

// The "Replay" button over Minecraft's home screen: a made-up title screen (menu buttons + logo text) with the button at
// one of the six anchors. mode 0 = idle, 1 = hovered, 2 = a complete click (press + release): the result is printed.
static void renderHome(Env& e, const wchar_t* out, int anchor, int count, int mode, bool light = false) {
    Ui& ui = Ui::get();
    ui.releaseDeviceResources();
    Gfx g;
    g.ctx = e.ctx.Get();
    g.brush = e.brush.Get();
    g.dwrite = e.dwrite.Get();
    ComPtr<ID2D1Factory> fac;
    e.ctx->GetFactory(fac.GetAddressOf());
    g.d2d = fac.Get();
    for (int i = 0; i < 5; ++i) g.fonts[i] = e.fonts[i].Get();
    Palette pal = Palette::make(light ? Appearance::Light : Appearance::Dark, Col(10.f / 255.f, 132.f / 255.f, 1.f, 1.f));

    const Rect screen(0, 0, static_cast<float>(e.w), static_cast<float>(e.h));
    const float scale = Shell::computeScale(screen);
    Rect btn;
    bool everClicked = false;
    const int frames = 80;
    for (int i = 0; i < frames; ++i) {
        e.ctx->BeginDraw();
        e.ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        drawScene(e, true, false);

        Input in;
        in.dt = 1.f / 60.f;
        in.mouse = Vec2(-10000.f, -10000.f);
        if (mode >= 1 && i >= 20) in.mouse = Vec2(btn.centerX(), btn.centerY());
        if (mode == 2) {
            in.down = i >= 50 && i < 62;
            in.pressed = i == 50;
        }
        ui.beginFrame(g, in, pal, scale, false);

        // made-up title screen: logo text and a column of stone-coloured menu buttons on the left
        {
            const float cx = screen.getWidth() * 0.12f;
            const float bw = screen.getWidth() * 0.24f;
            const float bh = screen.getHeight() * 0.075f;
            const wchar_t* labels[] = { L"Play", L"Settings", L"Marketplace", L"Store" };
            for (int k = 0; k < 4; ++k) {
                const float ty = screen.getHeight() * 0.40f + static_cast<float>(k) * bh * 1.3f;
                Rect r(cx, ty, cx + bw, ty + bh);
                ui.fillRect(r, Col(0.33f, 0.33f, 0.35f, 0.94f));
                ui.rrectStroke(r, 2.f, Col(0.08f, 0.08f, 0.08f, 1.f), 3.f);
                ui.text(r, labels[k], TextStyle(Font::Semibold, ui.S(20.f), Col(1.f, 1.f, 1.f, 1.f), HAlign::Center, VAlign::Center));
            }
            ui.text(Rect(cx, screen.getHeight() * 0.16f, cx + bw * 2.f, screen.getHeight() * 0.32f), L"MINECRAFT",
                    TextStyle(Font::Bold, ui.S(64.f), Col(0.92f, 0.92f, 0.92f, 1.f), HAlign::Leading, VAlign::Center));
        }

        HomeButtonData d;
        d.label = L"Replay";
        d.count = count;
        d.anchor = anchor;
        if (drawHomeReplayButton(ui, screen, d, Ui::hashId("harness.home"), &btn)) everClicked = true;
        ui.endFrame();
        HRESULT hr = e.ctx->EndDraw();
        if (FAILED(hr)) {
            std::printf("EndDraw failed 0x%08lx at frame %d\n", static_cast<unsigned long>(hr), i);
            break;
        }
    }
    if (mode == 2) std::printf("home button click (press + release) %s\n", everClicked ? "registered" : "NOT registered");
    writePng(e, out);
}

static void renderCards(Env& e, const wchar_t* out, bool tab, float posSeconds, bool paused = false, bool noArt = false, bool lyricsLoading = false) {
    Ui& ui = Ui::get();
    ui.releaseDeviceResources();
    Gfx g;
    g.ctx = e.ctx.Get();
    g.brush = e.brush.Get();
    g.dwrite = e.dwrite.Get();
    ComPtr<ID2D1Factory> fac;
    e.ctx->GetFactory(fac.GetAddressOf());
    g.d2d = fac.Get();
    for (int i = 0; i < 5; ++i) g.fonts[i] = e.fonts[i].Get();
    Palette pal = Palette::make(Appearance::Dark, Col(10.f / 255.f, 132.f / 255.f, 1.f, 1.f));

    // artwork: a soft diagonal gradient with a disc, 128 x 128
    std::vector<uint32_t> art(128 * 128);
    for (int y = 0; y < 128; ++y) {
        for (int x = 0; x < 128; ++x) {
            float fx = x / 127.f, fy = y / 127.f;
            float dx = fx - 0.5f, dy = fy - 0.55f;
            float disc = std::sqrt(dx * dx + dy * dy) < 0.26f ? 1.f : 0.f;
            int r = static_cast<int>(40 + 150 * fx + 40 * disc), gg = static_cast<int>(30 + 60 * fy + 120 * disc), b = static_cast<int>(120 + 100 * (1.f - fx));
            art[y * 128 + x] = (255u << 24) | (std::min(255, r) << 16) | (std::min(255, gg) << 8) | std::min(255, b);
        }
    }
    auto artBrush = pixelBrush(e, art, 128, false);

    // faces: 8 x 8 pixel patterns in different colours
    std::vector<ComPtr<ID2D1BitmapBrush1>> faces;
    const uint32_t skin[] = { 0xFFC69B72, 0xFFE0B48C, 0xFF8D5A3B, 0xFFF1C9A0, 0xFFB07A55 };
    const uint32_t hair[] = { 0xFF3B2A1B, 0xFF1F1F1F, 0xFFC9A227, 0xFF7B3F00, 0xFFB5442E };
    for (int i = 0; i < 12; ++i) {
        std::vector<uint32_t> px(64);
        for (int y = 0; y < 8; ++y) {
            for (int x = 0; x < 8; ++x) {
                uint32_t c = skin[i % 5];
                if (y < 2 || (y < 4 && (x < 1 || x > 6))) c = hair[(i * 3) % 5];
                if (y == 4 && (x == 2 || x == 5)) c = 0xFF2B3A67; // eyes
                if (y == 6 && x >= 3 && x <= 4) c = 0xFF8A4B38;   // mouth
                px[y * 8 + x] = c;
            }
        }
        faces.push_back(pixelBrush(e, px, 8, true));
    }

    const float scale = 1.6f;
    const Rect screen(0, 0, static_cast<float>(e.w), static_cast<float>(e.h));
    NowPlayingState npState;
    const int frames = 70;
    for (int i = 0; i < frames; ++i) {
        e.ctx->BeginDraw();
        e.ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        drawScene(e, false, false);
        Input in;
        in.dt = 1.f / 60.f;
        if (tab) {
            ui.beginFrame(g, in, pal, 1.15f, false);
            TabData d;
            d.title = L"The Hive";
            d.subtitle = L"23 players";
            d.screenW = screen.getWidth();
            d.screenH = screen.getHeight();
            const wchar_t* names[] = { L"\u00A7aSteve", L"\u00A7l\u00A7cAlexTheGreat", L"\u00A77[VIP] \u00A7fNotch", L"\u00A7eHerobrine", L"\u00A7bDiamondDan",
                                       L"\u00A78Shadow", L"\u00A71DeepBlue", L"\u00A76GoldenGirl", L"\u00A7dPinkPanda", L"\u00A70Void",
                                       L"\u00A7fplain_name", L"\u00A7a[Mod] \u00A7fWatcher", L"\u00A7cRedstoneRex", L"\u00A73CyanSky", L"\u00A79BlueJay",
                                       L"\u00A72Creeper", L"\u00A74Nether", L"\u00A75Enderling", L"\u00A7qEmeraldEyes", L"\u00A7uAmethyst", L"\u00A7vCopperTop",
                                       L"a_really_long_player_name_that_does_not_fit", L"\u00A7lBoldOne" };
            for (int k = 0; k < 23; ++k) {
                TabRow r;
                r.text = names[k];
                if (k % 7 != 6) {
                    r.face = faces[k % faces.size()].Get();
                    r.faceSize = 8.f;
                }
                d.rows.push_back(r);
            }
            drawTabList(ui, d, Ui::hashId("harness.tab"), i == 0);
            ui.endFrame();
        } else {
            ui.beginFrame(g, in, pal, 1.f, false);
            NowPlayingData d;
            d.width = 320.f;
            d.title = L"Never Gonna Give You Up";
            d.artist = L"Rick Astley";
            d.durationMs = 213000;
            d.positionMs = (posSeconds + (i > 40 ? (i - 40) / 60.f : 0.f)) * 1000.0;
            d.playing = !paused;
            d.artBrush = noArt ? nullptr : artBrush.Get();
            if (!noArt) d.tint = Col(0.42f, 0.30f, 0.52f, 1.f);
            d.textIdle = L"Nothing is playing";
            d.textLoading = L"Looking for lyrics...";
            d.textNone = L"No synced lyrics for this song";
            d.textInstrumental = L"Instrumental";
            static const wchar_t* lines[] = { L"We're no strangers to love", L"You know the rules and so do I", L"A full commitment's what I'm thinking of",
                                              L"You wouldn't get this from any other guy", L"I just wanna tell you how I'm feeling", L"Gotta make you understand" };
            // the line changes 1.0 s after the start of the clip (positions 0.. in 10 s steps)
            int idx = std::min(5, static_cast<int>(d.positionMs / 1000.0 / 4.0));
            if (lyricsLoading) {
                d.lyric = NowPlayingData::Lyric::Loading;
            } else {
                d.lyric = NowPlayingData::Lyric::Ready;
                d.line = idx;
                d.firstLine = std::max(0, idx - 2);
                for (int j = d.firstLine; j <= std::min(5, idx + 2); ++j) d.lines.push_back(lines[j]);
            }
            e.ctx->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(60.f, 60.f));
            drawNowPlaying(ui, d, npState);
            e.ctx->SetTransform(D2D1::Matrix3x2F::Identity());
            ui.endFrame();
        }
        HRESULT hr = e.ctx->EndDraw();
        if (FAILED(hr)) {
            std::printf("EndDraw failed 0x%08lx\n", static_cast<unsigned long>(hr));
            break;
        }
    }
    writePng(e, out);
}

static void loadLogo(Env& e, const wchar_t* path) {
    ComPtr<IWICBitmapDecoder> dec;
    if (FAILED(e.wic->CreateDecoderFromFilename(path, nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, dec.GetAddressOf()))) return;
    ComPtr<IWICBitmapFrameDecode> fr;
    dec->GetFrame(0, fr.GetAddressOf());
    ComPtr<IWICFormatConverter> conv;
    e.wic->CreateFormatConverter(conv.GetAddressOf());
    conv->Initialize(fr.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
    ComPtr<ID2D1Bitmap> bmp;
    e.ctx->CreateBitmapFromWicBitmap(conv.Get(), nullptr, bmp.GetAddressOf());
    if (bmp) bmp.As(&e.logo);
}

// --bench3d: time of one software render of the replay 3D view
static void bench3d() {
    auto clip = makeClip();
    Terrain3D terrain;
    LARGE_INTEGER fq, a, b;
    QueryPerformanceFrequency(&fq);
    QueryPerformanceCounter(&a);
    terrain.build(clip->terrain);
    QueryPerformanceCounter(&b);
    std::printf("terrain build: %zu chunks, %.2f ms\n", clip->terrain.size(), static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(fq.QuadPart));
    const int sizes[][2] = { { 480, 270 }, { 640, 360 }, { 720, 405 }, { 960, 540 } };
    for (auto& sz : sizes) {
        Image3D img;
        img.resize(sz[0], sz[1]);
        Cam3D cam;
        cam.x = 0.f, cam.z = 0.f, cam.y = 90.f, cam.yaw = 20.f, cam.pitch = -30.f;
        render3D(terrain, cam, img, 340.f, true); // warm up the thread pool
        double total = 0.0, worst = 0.0;
        const int n = 60;
        for (int i = 0; i < n; ++i) {
            cam.yaw = 20.f + i * 3.f;
            QueryPerformanceCounter(&a);
            render3D(terrain, cam, img, 340.f, true);
            QueryPerformanceCounter(&b);
            double ms = static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(fq.QuadPart);
            total += ms;
            worst = std::max(worst, ms);
        }
        std::printf("render3D %dx%d: avg %.2f ms, worst %.2f ms\n", sz[0], sz[1], total / n, worst);
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wstring(argv[1]) == L"--bench3d") {
        bench3d();
        return 0;
    }
    Env e;
    if (argc > 1 && std::wstring(argv[1]) == L"--bench") {
        if (argc > 3) {
            e.w = static_cast<UINT>(std::wcstoul(argv[2], nullptr, 10));
            e.h = static_cast<UINT>(std::wcstoul(argv[3], nullptr, 10));
        }
        initEnv(e);
        runBench(e);
        return 0;
    }
    initEnv(e);
    std::wstring outDir = argc > 1 ? argv[1] : L".";
    if (argc > 2) loadLogo(e, argv[2]);
    auto p = [&](const wchar_t* n) { return outDir + L"\\" + n; };

    renderScenario(e, p(L"01_list_dark.png").c_str(), false, false, Section::All, false, -1, false, 700, 380, 0);
    renderScenario(e, p(L"02_detail_dark.png").c_str(), false, false, Section::All, true, -1, false, 1500, 900, 0);
    renderScenario(e, p(L"03_detail_scrolled_dark.png").c_str(), false, false, Section::All, true, -1, false, 1500, 900, 520);
    renderScenario(e, p(L"04_settings_dark.png").c_str(), false, false, Section::Settings, false, -1, false, 1500, 900, 0);
    renderScenario(e, p(L"05_list_light.png").c_str(), true, true, Section::All, false, -1, false, 1500, 900, 0);
    renderScenario(e, p(L"06_detail_light.png").c_str(), true, true, Section::All, true, -1, false, 1500, 900, 0);
    renderScenario(e, p(L"07_popover_dark.png").c_str(), false, false, Section::All, true, 26, false, 1500, 900, 360);
    renderScenario(e, p(L"08_colorsheet_dark.png").c_str(), false, false, Section::All, true, -1, true, 1500, 900, 360);
    renderScenario(e, p(L"09_list_hud_bright.png").c_str(), false, true, Section::Hud, false, -1, false, 1500, 900, 0);
    renderScenario(e, p(L"10_list_rtl.png").c_str(), false, false, Section::All, false, -1, false, 1500, 900, 0, 90, true, true);
    renderScenario(e, p(L"11_replay_root.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0);
    g_recording = true;
    renderScenario(e, p(L"12_replay_recording.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0);
    g_recording = false;
    g_replayViewer = true;
    renderScenario(e, p(L"13_replay_viewer.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0, 120);
    renderScenario(e, p(L"14_replay_viewer_light.png").c_str(), true, true, Section::Replay, false, -1, false, 1500, 900, 0, 120);
    g_replay3d = true;
    g_cam3d[0] = 24.f, g_cam3d[1] = 30.f, g_cam3d[2] = 30.f;
    renderScenario(e, p(L"22_replay3d.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0, 120);
    g_cam3d[0] = 160.f, g_cam3d[1] = 52.f, g_cam3d[2] = 90.f;
    renderScenario(e, p(L"23_replay3d_high.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0, 120);
    renderScenario(e, p(L"24_replay3d_light.png").c_str(), true, true, Section::Replay, false, -1, false, 1500, 900, 0, 120);
    g_replay3d = false;
    g_world = true;
    g_worldCam = 0;
    g_cam3d[0] = 200.f, g_cam3d[1] = 24.f, g_cam3d[2] = 13.f;
    renderScenario(e, p(L"25_world_chase.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0, 150);
    g_worldCam = 1;
    g_cam3d[0] = 0.f, g_cam3d[1] = 18.f, g_cam3d[2] = 9.f;
    renderScenario(e, p(L"26_world_pov.png").c_str(), false, false, Section::Replay, false, -1, false, 1500, 900, 0, 150);
    g_worldCam = 2;
    renderScenario(e, p(L"27_world_free.png").c_str(), true, true, Section::Replay, false, -1, false, 1500, 900, 0, 150);
    g_world = false;
    // a real click (press + release) on the "3D" chip of the 2D viewer must switch it to 3D, and a second click on the
    // camera chip must change the camera (the pan / zoom drag of the canvas must not swallow the click)
    g_press = true;
    g_release = true;
    renderScenario(e, p(L"28_click_3d_chip.png").c_str(), false, false, Section::Replay, false, -1, false, 1521, 247, 0, 120);
    g_world = true;
    g_worldCam = 0;
    g_cam3d[0] = 200.f, g_cam3d[1] = 24.f, g_cam3d[2] = 13.f;
    renderScenario(e, p(L"29_click_camera_chip.png").c_str(), false, false, Section::Replay, false, -1, false, 1446, 247, 0, 150); // Chase -> POV
    g_world = false;
    g_press = false;
    g_release = false;
    g_replayViewer = false;
    g_search = L"c";
    renderScenario(e, p(L"15_search_focus.png").c_str(), false, false, Section::All, false, -1, false, 1500, 900, 0);
    g_search.clear();
    g_press = true;
    renderScenario(e, p(L"16_press_toggle.png").c_str(), false, false, Section::All, false, -1, false, 1486, 313, 0);
    renderScenario(e, p(L"17_press_row.png").c_str(), false, false, Section::All, false, -1, false, 1000, 316, 0);
    g_press = false;
    renderCards(e, p(L"18_nowplaying.png").c_str(), false, 41.f);
    renderCards(e, p(L"19_tablist.png").c_str(), true, 0.f);
    renderCards(e, p(L"20_nowplaying_paused_noart.png").c_str(), false, 130.f, true, true);
    renderCards(e, p(L"21_nowplaying_loading.png").c_str(), false, 12.f, false, false, true);
    renderHome(e, p(L"30_home_button.png").c_str(), 1, 3, 0);
    renderHome(e, p(L"31_home_button_hover.png").c_str(), 1, 3, 1);
    renderHome(e, p(L"32_home_button_click.png").c_str(), 6, 12, 2);
    renderHome(e, p(L"33_home_button_light.png").c_str(), 2, 0, 0, true);
    return 0;
}
