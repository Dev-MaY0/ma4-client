# UI harness

Renders every screen of the iOS style UI (module list, module detail, settings, popover, colour sheet, replay
recorder and viewer; dark / light / right-to-left) to PNG files **without starting Minecraft**. The harness links the
same `src/client/screen/ios/*` sources that the DLL uses; only the data (fake modules / settings / replay clip) and the
procedural background are fake.

    build.bat
    out\harness.exe <output-dir> ..\..\assets\logo.png

It is not part of the CMake build.

`out\harness.exe --bench [width height]` does not write PNGs: it draws the fake game scene (optionally with the menu
blur) and every menu page 150 times, waits for the GPU after each frame and prints the frame time (average, median,
95th percentile, slowest) plus how many text layouts, gradients, path geometries and layers the UI created per frame.

The harness also renders the HUD cards (Spotify "Now Playing", the Tab player list) from fake data: `18_nowplaying.png`,
`19_tablist.png` and two more states.

`out\harness.exe --bench3d` times the software renderer of the replay viewer's 3D page at four picture sizes.

The replay **World** view has its own harness: `build_worldtest.bat` builds `out\worldtest.exe`, which renders a made-up world
(terrain, lake, trees, house, glass, ice, lava, an add-on block) with the real textures to PNG files; `worldtest.exe --bench`
times the ray caster. Scenes 25-27 of the main harness show the viewer with the Chase / POV / Free cameras.

Since 1.5.0 `worldtest.exe` also writes lineups on a flat stage (`world_g_*` front, `world_h_*` back, `world_i_*` side,
`world_j_*` / `world_k_*` the players close up, `world_l_*` / `world_m_*` single mobs): two made-up skins (`synth::makeSkin`:
red cuff + cheek mark on the character's right, blue cuff on the left, so a mirrored model is obvious), the game's default skin
and 12 vanilla mobs loaded at run time from the installed game. Environment: `MA4_EXTRA_PACKS` (semicolon list of pack folders,
e.g. a made-up add-on to see its block texture), `MA4_DUMP_TYPE=<id>` (prints the cubes of that model and writes
`dump_texture.png`, holes in magenta). Model loading takes about 2 s (13 s with a cold disk cache) on a worker thread in the game.
