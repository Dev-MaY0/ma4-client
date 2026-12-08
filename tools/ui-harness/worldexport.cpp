// Writes a real Minecraft world folder from the harness' synthetic world (the same code the client uses for a recorded replay).
//   worldexport.exe <worlds-dir> [radiusInChunks] [folder]  -> <worlds-dir>\Ma4Replay_<time>\ (level.dat + db), or rewrites <folder>
//   worldexport.exe <worlds-dir> --clean               -> removes every Ma4Replay_* world of that folder
#include "client/misc/ReplayFile.h"
#include "client/misc/ReplayWorldExport.h"
#include "world_synth.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

int main(int argc, char** argv) {
    if (argc < 2) {
        std::printf("usage: worldexport <worlds-dir> [radius | --clean]\n");
        return 2;
    }
    const std::filesystem::path dir = argv[1];
    if (argc > 2 && std::strcmp(argv[2], "--clean") == 0) {
        std::printf("removed %d replay world(s)\n", replayexport::removeAllReplayWorlds(dir));
        return 0;
    }
    // --clip <file.ma4replay>: export one of the user's real recordings instead of the synthetic world
    std::filesystem::path clipPath;
    for (int i = 2; i + 1 < argc; ++i) {
        if (std::strcmp(argv[i], "--clip") == 0) clipPath = argv[i + 1];
    }
    const int radius = argc > 2 && std::atoi(argv[2]) > 0 ? std::atoi(argv[2]) : 3;

    ios::ReplayClip clip;
    if (!clipPath.empty()) {
        auto loaded = replayfile::load(clipPath);
        if (!loaded) {
            std::printf("could not read %s\n", clipPath.string().c_str());
            return 1;
        }
        clip = *loaded;
        std::printf("loaded %s: %zu frames, %.1f s, %zu palette entries, %zu sections, %zu skins\n", clipPath.string().c_str(), clip.frames.size(),
                    static_cast<double>(clip.duration), clip.world.palette.size(), clip.world.sections.size(), clip.skins.size());
    } else {
        clip.title = L"Harness world";
        clip.world = *synth::makeWorld(radius);
        clip.selfName = L"Recorder";
        // the recorded skins (made-up test skins): the recording player (slim) and "Alpha"; "Beta" has none and wears the game's default skin
        clip.skins.push_back(synth::makeSkin(1, true, L"Recorder"));
        clip.skins.push_back(synth::makeSkin(0, false, L"Alpha"));
        clip.entityTypes = { { 1, "minecraft:pig" }, { 2, "minecraft:cow" }, { 3, "minecraft:zombie" }, { 4, "minecraft:sheep" }, { 5, "minecraft:chicken" } };
        auto ground = [](float x, float z) { return static_cast<float>(synth::terrainHeight(static_cast<int>(std::floor(x)), static_cast<int>(std::floor(z))) + 1); };
        // 60 seconds, 10 samples per second: the recording player walks a circle, a few mobs and another player move about
        for (int i = 0; i <= 600; ++i) {
            const float t = static_cast<float>(i) * 0.1f;
            ios::ReplayFrame f;
            f.t = t;
            const float a = t * 0.12f;
            f.px = 0.5f + 8.f * std::cos(a);
            f.pz = 0.5f + 8.f * std::sin(a);
            f.py = ground(f.px, f.pz);
            f.yaw = (a * 57.29578f) + 180.f; // looking along the way it walks (Bedrock yaw: 0 = +Z, 90 = -X)
            auto add = [&](uint32_t id, uint32_t type, bool player, float x, float z, float yaw, std::wstring const& name = L"", uint8_t pose = 0) {
                ios::ReplayEntity e;
                e.id = id, e.type = type, e.player = player;
                e.x = x, e.z = z, e.y = ground(x, z), e.yaw = yaw, e.name = name, e.pose = pose;
                f.entities.push_back(e);
            };
            // "Alpha" goes through every pose, ten seconds each: walking, sneaking, sprinting, swimming, riding, using an item
            const int slot = static_cast<int>(t / 10.f);
            const uint8_t alphaPose = slot == 1 ? ios::kPoseSneak : slot == 2 ? ios::kPoseSprint : slot == 3 ? ios::kPoseSwim : slot == 4 ? ios::kPoseRide : slot == 5 ? ios::kPoseUsing : 0;
            f.selfPose = (t >= 5.f && t < 15.f) ? ios::kPoseSneak : 0;
            add(1, 1, false, 4.f + 5.f * std::cos(-t * 0.3f), 4.f + 5.f * std::sin(-t * 0.3f), t * 17.f);                   // pig circling
            add(2, 2, false, -10.f + 20.f * std::fabs(std::fmod(t * 0.2f, 2.f) - 1.f), 6.f, 270.f);                          // cow pacing along x
            add(3, 4, false, -6.f, -6.f, t * 40.f);                                                                          // sheep turning on the spot
            add(4, 3, false, 9.f * std::cos(t * 0.15f + 3.f), 9.f * std::sin(t * 0.15f + 3.f), 90.f);                        // zombie
            add(5, 319, true, 7.f * std::cos(t * 0.6f), 7.f * std::sin(t * 0.6f), t * 34.f, L"Alpha", alphaPose);             // another player
            add(7, 319, true, -12.f + 4.3f * std::fmod(t, 5.f), -3.f, 270.f, L"Beta");                                                         // a player without a recorded skin, walking
            if (t >= 20.f && t <= 40.f) add(6, 5, false, 2.f + (t - 20.f) * 0.4f, -2.f, 0.f);                                // a chicken that is only there for a while
            clip.frames.push_back(std::move(f));
        }
    }

    replayexport::Options opt;
    opt.levelName = L"Ma4 Replay (harness)";
    if (argc > 3 && std::strcmp(argv[3], "--clip") != 0) {
        opt.folderName = std::filesystem::path(argv[3]).wstring(); // (re)write this replay world in place
        opt.levelName = opt.folderName;                           // the folder name is the name in the world list
    }
    auto r = replayexport::writeWorld(clip, dir, opt);
    if (!r.ok) {
        std::printf("FAILED: %s\n", r.error.c_str());
        return 1;
    }
    std::printf("wrote %s\n  %d chunks, %d subchunks, %llu blocks, log %llu bytes, %d entity paths, %d skins\n", r.folder.string().c_str(), r.chunks,
                r.subchunks, static_cast<unsigned long long>(r.blocks), static_cast<unsigned long long>(r.bytes), r.tracks, r.skins);
    return 0;
}
