# ma4 Client - notes for Claude

Minecraft Bedrock (Windows) client DLL, a rename + redesign of Latite Client (GPLv3). Remote:
https://github.com/Dev-MaY0/ma4-client (branch `main`).

## Release rule (the owner asked for this, it is pre-authorised)

After **every update you finish in this project**:

1. Bump the version (semver, e.g. 1.0.1 -> 1.0.2) and add a section for it at the top of `CHANGELOG.md`.
2. Make sure `cmake --preset x64-release && cmake --build out/build/x64-release` succeeds (see "Build").
3. Commit + tag locally with `tools/publish.ps1 -Version X.Y.Z -Message "<summary>" -NoPush` (add the usual
   `Co-Authored-By` trailer to the message). It commits everything, tags `vX.Y.Z`, refuses to run if the git top-level
   is not this folder and never force-pushes.
4. Push from the **user's Terminal panel** (`run_in_terminal`, cwd = this folder): `git push origin main --tags`.
   The Bash / PowerShell tools of a session have no GitHub credentials (push fails with "could not read Username");
   the user's own terminal has Git Credential Manager and works. If even that asks for a sign-in, tell the user and
   wait. Never bypass it with `--force`.

Do not commit build output (`out/` is git-ignored) or personal files. The folder lives inside the user's home folder,
which is itself a git repository - always work with the repository in this folder (`git -C <this folder>`).

## Build

Run from a VS developer prompt (or via `vcvars64.bat`) with MinGW's `ld.exe` on `PATH`:

    cmake --preset x64-release
    cmake --build out/build/x64-release     # -> out/build/x64-release/ma4.dll

CMake caches absolute paths: if this folder is moved / renamed, delete `out/` first.

## Layout

- `src/client/screen/ios/` - game-independent iOS 26 "Liquid Glass" UI toolkit (`IosUi` controls, `IosGlass.cpp` glass
  material / springs / glass buttons / scroll edge), the Settings-app shell (`IosShell`, replay pages in
  `IosShellReplay.cpp`, shared layout in `IosShellCommon.h`), data model + text input. `IosBridge` connects it to the
  renderer / settings. HUD plates use `feature/module/GlassPlate.h` (works with a bare device context).
- `src/client/screen/screens/ClickGUI.*` - adapter between modules / settings / plugins and the shell.
- `src/client/misc/ReplayStore.*`, `ReplayTerrain.*` - replay recorder, `.ma4replay` files, terrain map sampler.
- `launcher/` - `Ma4Launcher.exe` (lock-screen style launcher: clock, "Ma4" title, wallpaper, Play). It must stay
  **outside `src/`** (everything in `src/` is compiled into the DLL). It compiles `IosUi.cpp` + `IosGlass.cpp` for its
  controls, reads the version from `src/client/Ma4.h` (CMake), and its resources (icon, logo) are compiled by a custom
  `rc.exe` command because the MSYS2 CMake has no `cmcldeps` for Ninja + RC. `Ma4Launcher.exe --render out.png` draws
  a frame without a window (use it to check the launcher visually). `launcher/OpenWorld.*` restarts the game straight into
  a world (`--open-world <folder> [--no-inject]`, `--serve` = windowless helper, `ma4launcher:` protocol registered in HKCU);
  it is driven by the replay viewer's "Play now" through `src/client/misc/OpenWorldRequest.h` (header-only request / ack
  files in `%LOCALAPPDATA%\ma4\Launcher`, shared by DLL and launcher). The `minecraft://?load=<folder>` link only works on
  a cold start (ignored while the game runs), which is why the game has to be closed and started again.
- `src/client/screen/ios/IosReplay3D.*`, `IosShellReplay3D.cpp` - the replay viewer's 3D page: a software height-field renderer
  (voxel-space rays, parallel columns) over the recorded terrain chunks + projection of the path / players on top. Game
  independent; `harness --bench3d` times it, scenes 22-24 show it.
- `src/client/screen/ios/IosWorldAssets.*`, `IosReplayWorld.*`, `IosShellReplayWorld.cpp` - the replay viewer's **World**
  view: block classification + texture loader (reads the user's installed `vanilla*` resource packs, the active / other
  resource packs and behavior-pack custom blocks, async), the entity model loader (`buildModels`: Bedrock geometry + client
  entity + texture of every recorded entity type, player model for skins), the CPU voxel ray caster (`WorldScene`, textured
  model boxes for players / mobs) and the viewer page with the Chase / POV / Free cameras. `client/misc/ReplayWorld.*` is
  the recorder (16^3 sections via `BlockSource::getBlock`, SEH guarded, per-tick budget); skins + entity type names are
  recorded by `ReplayStore` (file format v4). Game independent except the recorders; `tools/ui-harness/worldtest.exe` renders
  a synthetic world with made-up skins and real models, harness scenes 25-27 the viewer. Do not name variables `near` /
  `far` (windows.h macros): the harness does not include windows.h in those files, the DLL does. Bedrock model gotchas:
  `bind_pose_rotation` is not inherited by child bones, `rotation` is; a geometry without a texture size uses the texture's
  own size; pick the body texture of a client entity ("default" / "base...", not the alphabetically first key).
- `src/client/misc/ReplayWorldExport.*`, `ReplayWorldTemplate.h` - "Open in Minecraft": writes a recording as a real Bedrock
  world folder (level.dat 8-byte header + LE NBT, LevelDB written as a WAL: MANIFEST + one `000003.log` of WriteBatch
  records, chunk keys 0x2B Data3D / 0x2F subchunks v9, a script behavior pack that spawns / teleports the recorded mobs,
  a world resource pack + custom entities `ma4:player_<n>` for the recorded player skins; the packs must keep the
  working add-on format: entity `format_version` 1.21.90, `min_engine_version` [1,21,90], `events`, `entity_alphatest`,
  pack icon + texts, BP -> RP dependency, otherwise the game silently drops them).
  `ReplayWorldTemplate.h` is generated from a game-made world (level.dat + bookkeeping keys; see the comments in the
  file, do not hand edit). The world is always the fixed folder `Ma4Replay` (refilled in place, the game only lists
  folders that existed at start). Game independent; `tools/ui-harness/worldexport.exe` writes one from a synthetic clip.
  `ClickGUI::startReplayOpen` runs it on a worker thread. Playback controls: a clock item (hotbar slot 8) opens an
  `@minecraft/server-ui` menu (play/pause, skip, speed, seek, follow camera), or `/scriptevent ma4:pause|play|toggle|restart|
  seek <s>|skip <s>|speed <x>|menu|follow <track> [pov]`. Player animation: the exporter precomputes walk amplitude / phase /
  pose per sample (`Sample`), the script interpolates them into the entity properties `ma4:walk` / `ma4:phase` (**float
  defaults must be written `0.0`**, an integer default makes the game drop the whole property set) and `ma4:pose` / `ma4:use`;
  additive animations look / walk / pose in `kindClientJson`. Pack versions stay `[1, 0, 0]` (a per-export version made the
  game drop both packs on a cold start). Entities are tagged `ma4_replay` + a per-run id and stale ones are swept at start.
  The script body is ~13 KB inside one MSVC string literal (limit ~16380) - split it before adding more.
- `src/client/misc/PacketProbe.*`, `PacketReplay.*` - **packet replay** (v1.10): the recording is played by the game itself.
  `PacketProbe` hooks the `read` vtable slot of every packet class (ids 1..255; `Packet` vtable [1] getId, [5] write, [9]
  read(Result*, ReadOnlyBinaryStream&, ctx); stream +0x28 data ptr, +0x30 size, +0x38 read pos), feeds the bytes to
  `PacketReplay::onPacket` and can **inject** a packet: `injectRaw(id, bytes)` = createPacket + read from a fake stream
  (copied from the template of a real one) + the original per-id `PacketHandlerDispatcherInstance_handle` called directly
  (so our own drop filter does not see it). `PacketReplay` keeps an always-on mirror (chunk packets <=160 MB, player list,
  latest SetTime, live entities by unique id with their AddActor bytes), snapshots it when a recording starts, stores the
  stream of selected ids + self-pose pseudo packets (id 0xF001, 50 ms) and writes `<clip>.ma4pkt` (36-byte header "M4PK" +
  XPRESS_HUFF records `[t u32][id u16][len u32][bytes]`, Cabinet.lib). Playback runs on the level tick (`onTick` from
  `MultiPlayerLevel__subTick`): drops the local server's 0x3A / 0xAE / 0xA1, injects the snapshot (LevelChunk first, SubChunk
  0xAE last, <=96 packets per tick; chunks are never re-injected into a world that already holds them - that leaves holes),
  then the stream; entity ids are shifted by 0x10000000 (`remapIds`); play / pause / speed / seek / follow-camera commands
  come through a mutex-protected queue (menu card in `IosShellReplay.cpp` `drawPacketCard`, keys P / arrows / F). `Play now`
  = empty Ma4Replay world + `pending-replay.txt` (path, ms, writer pid: only the *next* game process consumes it) + restart.
  Layouts of AddPlayer / Animate remaps are assumed from the protocol (not verified in game, no player data was recorded).
  Dev commands exist only with `%LOCALAPPDATA%\ma4\probe.flag` (`probe.cmd`: stat, capon/capoff, save/load, tp, drop, rec,
  pkplay <path>, pkstop, pkseek <s>). Packet ids seen on 1.26.65: 0x0A SetTime, 0x0B StartGame, 0x0D AddActor, 0x0E RemoveActor,
  0x3A LevelChunk (sub-chunk request mode), 0x6F MoveActorDelta, 0xA1 CorrectPlayerMovePrediction, 0xAE SubChunk.
- `src/client/misc/ReplayFile.*` - `.ma4replay` file I/O (format v5: per-frame `selfPose`, per-entity `pose`; reads v1-v4);
  `ReplayStore` only records. `ReplayBlockStandIn.h` maps server-only blocks to a vanilla look-alike for the export.
  Poses come from `Actor::getStatusFlag` (ids are Bedrock ActorFlags: 1 sneak, 2 riding, 3 sprint, 4 using item, 11 baby,
  32 gliding, 56 swimming - not verified in game) and the local `MoveInputComponent`.
- `launcher/OpenWorld.*` also owns `ensureReplayPlaceholder()` (empty `Ma4Replay` world written before the game starts, also
  `Ma4Launcher.exe --ensure-placeholder`) so "Open in Minecraft" can fill it in place without a restart; this is why the
  launcher compiles `ReplayWorldExport.cpp`. Testing without the DLL: `tools/ui-harness/worldexport.exe <worlds-dir> 3
  Ma4Replay [--clip file]` with the game closed (the game saves the open world on exit and would mix old entities in).
- `src/client/misc/HomeReplayButton.*` - the "Replay" button over Minecraft's home screen (member of `ScreenManager`): the
  RenderLayerEvent names the screens drawn this frame (`start_screen` = home, logged once per name), the RenderOverlayEvent
  draws `ios::drawHomeReplayButton` (IosCards.cpp), a left press on it is swallowed in the ClickEvent and opens
  `ClickGUI::openReplaySection()`. The cursor comes from Win32 (GetCursorPos + ScreenToClient), not from SDK offsets.
  `ScreenManager::exitCurrentScreen` only grabs the cursor when a local player exists (never on the home screen).
- `src/client/screen/ios/IosCards.*` - game independent cards for HUD modules (Spotify "Now Playing", Tab player list).
  They take plain data so the harness renders them; the modules (`modules/hud/SpotifyHUD.*`, `TabList.*`) only gather the
  data. `client/misc/NowPlaying.*` (Windows media controls via C++/WinRT, thread) and `client/misc/Lyrics.*` (LRCLIB,
  thread, injectable fetch) are game independent too: `tools/nowplaying-probe` builds them standalone.
- `tools/ui-harness/` - renders every screen to PNG without Minecraft (`build.bat`, then `out\harness.exe <dir>`).
  Use it to check UI changes visually; it links the same sources as the DLL. `out\harness.exe --bench [W H]` prints
  the frame cost and the layers / layouts / gradients per frame: run it after touching the UI toolkit.
- Source files must stay ASCII or have a BOM (MSVC reads BOM-less files as the system code page): use `\uXXXX` escapes
  for non-ASCII characters in string literals.
- UI performance rules (the menu is drawn on the game's render thread every frame): no clip layer per row (use
  `Ui::beginCard` / `fillCell`), no network or disk work in `ClickGUI::onRender` (the plugin registry is fetched on a
  thread), create gradient brushes through `Ui::linearBrush` (cached) and text through `Ui::text` (layouts cached).
- Never block the render thread or the key handlers: network, WinRT calls and directory scans live on their own threads
  (SpotifyHUD, the plugin registry). Code that draws from inside another toolkit frame (a HUD preview in the menu) must
  check `Ui::inFrame()` instead of calling `beginFrame()` again.
- Game hooks / signatures (`src/mc`, `src/client/memory`) are version specific and cannot be verified without the game.
