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
- `launcher/` - `Ma4Launcher.exe` (lock-screen style launcher: clock, "Ma4" title, wallpaper, Play). It must stay
  **outside `src/`** (everything in `src/` is compiled into the DLL). It compiles `IosUi.cpp` + `IosGlass.cpp` for its
  controls, reads the version from `src/client/Ma4.h` (CMake), and its resources (icon, logo) are compiled by a custom
  `rc.exe` command because the MSYS2 CMake has no `cmcldeps` for Ninja + RC. `Ma4Launcher.exe --render out.png` draws
  a frame without a window (use it to check the launcher visually). `launcher/OpenWorld.*` restarts the game straight into
  a world (`--open-world <folder> [--no-inject]`, `--serve` = windowless helper, `ma4launcher:` protocol registered in HKCU);
  it is driven by the Replay page's "Play now" through `src/client/misc/OpenWorldRequest.h` (header-only request / ack
  files in `%LOCALAPPDATA%\ma4\Launcher`, shared by DLL and launcher). The `minecraft://?load=<folder>` link only works on
  a cold start (ignored while the game runs), which is why the game has to be closed and started again.
- `src/client/misc/ReplayWorldExport.*`, `ReplayWorldTemplate.h` - only `writeEmptyWorld` (+ `isReplayWorld`,
  `activeWorldsDir`): the empty `Ma4Replay` world the packets are replayed into (level.dat 8-byte header + LE NBT, an
  empty LevelDB written as a WAL, a marker file; it refuses to overwrite a folder that is not marked as a replay world).
  `ReplayWorldTemplate.h` is generated from a game-made world (see the comments in the file, do not hand edit). The
  world is always the fixed folder `Ma4Replay` (refilled in place, the game only lists folders that existed at start).
  Game independent; the launcher compiles it too.
- `src/client/misc/PacketProbe.*`, `PacketReplay.*` - **packet replay**, the only replay (v1.11; the 2D map / 3D / World
  viewers and the `.ma4replay` recorder are gone): the recording is played by the game itself. `PacketProbe` hooks the
  `read` vtable slot of every packet class (ids 1..255; `Packet` vtable [1] getId, [5] write, [9] read(Result*,
  ReadOnlyBinaryStream&, ctx); stream +0x28 data ptr, +0x30 size, +0x38 read pos), feeds the bytes to
  `PacketReplay::onPacket` and can **inject** a packet: `injectRaw(id, bytes)` = createPacket + `remapIds` (entity ids
  +0x10000000; PlayerList / AddPlayer UUIDs are salted, see ReplayCodec) + read from a fake stream (copied from the
  template of a real one) + the original per-id `PacketHandlerDispatcherInstance_handle` called directly (so our own
  drop filter does not see it).
  `PacketReplay` keeps an always-on mirror (chunk packets <=160 MB, player list per UUID, SetTime, live entities by
  unique id with their AddActor bytes, the raw StartGame and ItemRegistry), snapshots it when a recording starts, stores
  the stream of selected ids + pseudo packets and writes `<clip>.ma4pkt`: **format v2** = 44-byte header ("M4PK",
  version, snapCount, count, durationMs, rawSize u64, compSize u64, markers u32, reserved; v1 = 36 bytes is still read)
  + XPRESS_HUFF (Cabinet.lib) records `[t u32][id u16][len u32][bytes]`. Pseudo packets (id >= 0xF000, never injected):
  0xF001 recorder pose every 50 ms (x y z feet, yaw, pitch, headYaw, u32 mask: sneak 1, sprint 2, use 4, glide 8, swim
  16), 0xF002 marker, 0xF003 recorder ids, 0xF010 raw StartGame, 0xF011 raw ItemRegistry.
  Playback runs on the level tick (`onTick` from `MultiPlayerLevel__subTick`): drops the local server's 0x3A / 0xAE /
  0xA1, injects the snapshot (LevelChunk first, SubChunk 0xAE last, <=96 packets per tick; chunks are never re-injected
  into a world that already holds them in this session - that leaves holes), then the stream. Every packet goes through
  `rcodec::Rewriter` (items by name into the local registry, server-only blocks to a vanilla stand-in). The recorder
  gets an **avatar** (PlayerList entry + AddPlayer from his own record, SetActorData flags, MoveActorAbsolute from the
  pose stream; invisible while the camera follows). Seeking back or stopping removes everything the replay added
  (`removeLive`: RemoveActor + PlayerList remove) and starts from the snapshot again. play / pause / speed / seek /
  follow-camera / marker commands come through a mutex-protected queue (card in `IosShellReplay.cpp` `drawPacketCard`
  with marker flags on the seek bar, keys P / arrows / F, `ReplayRecorder` module keys record / marker). `Play now` =
  `writeEmptyWorld` + `pending-replay.txt` (path, ms, writer pid: only the *next* game process consumes it) + the
  launcher restarts the game into `Ma4Replay`.
  Dev commands exist only with `%LOCALAPPDATA%\ma4\probe.flag` (`probe.cmd`: stat, capon/capoff, save/load, tp, drop,
  rec, pkplay <path>, pkstop, pkseek <s>); `pkplay` works in any singleplayer world, which is the quick way to test
  playback. Packet ids seen on 1.26.65: 0x0A SetTime, 0x0B StartGame, 0x0C AddPlayer, 0x0D AddActor, 0x0E RemoveActor,
  0x12 MoveActorAbsolute, 0x3A LevelChunk (sub-chunk request mode), 0x3F PlayerList, 0x6F MoveActorDelta, 0xA1
  CorrectPlayerMovePrediction, 0xA2 ItemRegistry, 0xAE SubChunk. Verified in the game (singleplayer): record, list, Play
  now (also from inside `Ma4Replay`), terrain, mobs, avatar walking, seek back / stop cleanup, a recording of the Hive
  hub with ~30 players with skins and name tags. A crash found there: two players with one UUID (the recorder replaying
  his own recording) - hence the salt.
- `src/client/misc/ReplayCodec.*`, `ReplayBlockStandIn.h`, `ReplayBlockTable.h` - game independent knowledge of the
  packets a replay edits (layouts of 1.26.x taken from real recordings): PlayerList / AddPlayer (split per record, ids
  shifted, UUID salted: XOR 0xA5 of its last 8 bytes, an involution), ItemV4 stacks (MobEquipment, MobArmorEquipment,
  AddItemActor, AddPlayer held item: numeric item ids are per server, so recorded id -> name -> local id through both
  ItemRegistry packets; an item the local game lacks becomes a vanilla stand-in chosen from its name, paper by default,
  armor without a match becomes air), blocks (LevelChunk 0x3A, SubChunk 0xAE, UpdateBlock 0x15, UpdateBlockSynced 0x6E,
  UpdateSubChunkBlocks 0xAC: a runtime id is the FNV-1a32 of the little-endian NBT of {name, states sorted}; only ids
  that are provably unknown (|id| >= 65536 and not in `kKnownBlocks`, or a persistent palette name with a server
  namespace) are replaced, by `ReplayBlockStandIn.h`), StartGame / ItemRegistry parsing, builders for the avatar
  packets. `ReplayBlockTable.h` (340 KB) is generated by `tools/replay-codec-test/gen/gentable.py` from
  PrismarineJS/minecraft-data `data/bedrock/<version>/blockStates.json` (put it next to the script) plus the ids seen in
  1.26.65 singleplayer packets: never edit it by hand, regenerate it when the game's blocks change (a vanilla block
  missing from the table would be replaced by stone). `tools/replay-codec-test` (`build.bat` from a VS prompt ->
  `out\codectest.exe`) runs the codec over every `%LOCALAPPDATA%\ma4\Replays\*.ma4pkt`: every packet it understands must
  parse to its last byte, survive the shift round trip, the rewriter must be idempotent; run it after touching the
  codec.
- `src/client/misc/ReplayPacks.*` - **pack sets** (DLL only, v1.12): the resource / behavior packs a recorded server needs.
  A set is a folder `%LOCALAPPDATA%\ma4\Packs\<name>` (`set.txt` = name / format / source / fixes / stamp / packs / blocks /
  `namespace=` / `experiment=` lines, `blocks.txt` = the custom block ids, `resource_packs`, `behavior_packs`).
  `rpacks::importFromWorlds(allWorldsDirs())` builds the "hive" set from a world that already holds Hive's packs (a BP with
  header name `geo.hivebedrock`; Hive's own pack is not available to the client, so this is the user's community world copy;
  never commit a pack set to the repo), `rpacks::detect` picks the set from the decompressed recording (>= 3 hits of a
  `ns:` name), `loadBlocks` feeds `Rewriter::setCustomBlocks` (blocks of the set are not replaced by stand-ins). The import
  rewrites float entity properties written as integers (`fixFloatProperties`: "default": 0 / "range": [0, 1] make the game
  report "failed to load a behavior pack"); bump `kSetFormat` when the import changes. `ReplayWorldExport` installs the
  set (`installPackSet`: NTFS hard links with `\?\` long paths, `ma4_packs.txt` stamp, world_*_packs.json, level.dat
  `experiments`), `activePackSet()` (`active.txt`) tells the launcher which set to install, and the restarted game gets the
  set name as the 4th line of `pending-replay.txt`. Gotchas: a persistent palette name **without a namespace is vanilla**
  (`air`, `dark_oak_stairs`; `currentNameOf` renames `chain` -> `iron_chain`); the game reads worlds from the account folder
  `Users\<id>\games\com.mojang\minecraftWorlds` of the signed-in account, and `activeWorldsDir()` takes the newest
  options.txt, which is a stale account when the game is not running. The game's content log (pack errors) is
  `%APPDATA%\Minecraft Bedrock\logs\ContentLog*.txt` (empty = the packs load fine).
- `launcher/OpenWorld.*` also owns `ensureReplayPlaceholder(force)` (empty `Ma4Replay` world written before the game
  starts, also `Ma4Launcher.exe --ensure-placeholder`). With `force` it is written again once the game has been closed
  for a restart into `Ma4Replay`: "Play now" pressed inside the replay world itself wrote the world while the game still
  had it open, and the game's save on exit brought the old replayed chunks back.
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
- **Game updates** (v1.12.1 / v1.13.0): a game version outside `Ma4::supportedMinecraftVersions` makes `startThreadImpl` stop right
  after the version check (no signatures, no hooks, a message box, `g_inert` so DllMain detach has nothing to undo): the fixed
  offsets and vtable indices crash the game on a layout that moved (1.26.70 did). Developer override:
  `%LOCALAPPDATA%\ma4\allow-unsupported.flag` (+ `probe.flag` = dev commands and the `GameLayoutProbe` `LAYOUT ...` log lines,
  `probe.nohooks` = ma4 idle, only the probe runs). Add the new version to `supportedMinecraftVersions` only after it was run in
  singleplayer. **Generations** (v1.13.0): `SDK::layout::pick(v65, v70)` (`src/mc/Layout.h`, `gen70` set from the exe version in
  `Ma4.cpp`) chooses an offset / vtable slot at run time (`CLASS_FIELD(type, name, expr)` takes a run-time expression), so one DLL
  serves 1.26.6x and 1.26.70; a third layout means a third argument or a table. `SDK::GameLocator` finds `MinecraftGame` / its
  client map / the real `ClientInstance` by structure, `CLASS_FIELD_DYN` + `Offsets.*` look a field up at run time (first user
  `Player::packetSender`). `SDK::layout::moduleVerified(name)` (`Offsets.cpp`): on 1.26.70 a module whose name is not in that list
  refuses to turn on (`Module::layoutSupported`); add a name only after the module ran in the game. `signature_store::altSignature`
  / `SigImpl(..., alt)` = second pattern for code the compiler changed (used for `Mouse::processInputQueue` + `MouseDevice`).
  Direct calls of signatures that can be dead must null-check (`GuiData::displayClientMessage`, `applyTurnDelta`, Molang,
  `setNameTag` do). **1.26.70 facts** (found by live read-only memory exploration of a singleplayer game with Python ctypes +
  MinGW `objdump -d` of `C:\Program Files\WindowsApps\Microsoft.MinecraftUWP_*\Minecraft.Windows.exe`, vtable slots identified by the
  shape of the function bodies): window application global by signature `4C 89 3D ? ? ? ? 4D 85 FF`; `MinecraftGame =
  [[[app+0x10]+0x100]+0x18]`, client map at +0x9F8, the map holds an interface pointer 0xA0 bytes into the `ClientInstance` object
  (game at +0x1D0); `ClientInstance` minecraft 0x1E0, levelRenderer 0x1F0, packetSender 0x200, inputHandler 0x210, getLocalPlayer
  slot 0xD, getRegion 0xC, GuiData 0x678, options 0xEB0; `Minecraft` gameSession 0xE0, timer 0xF8; `LevelRenderer` player 0x488;
  `Actor` stateVector 0x248, aabbShape 0x250, rotation 0x258; `Player` +0x18 for supplies 0x5F8, gameMode 0xAE0, skin 0xAF0, name
  0xC00, packetSender 0x838; `MinecraftGame` cursor-grabbed 0x200, fonts 0x760; the `Level` vtable (exe+1045B040) kept its slots
  around 0xBD..0x150 (0x145 `getRuntimeActorList` matched by code), the `Level` pointer is at Actor +0x200; `MouseDevice` instance =
  the dword `mov [rip+x], -1` of `Mouse::processInputQueue`. **v1.14.0 additions**: `HashedString` is 0x38
  bytes on gen70 (string-compare writes `[key+0x30]`; ma4's 0x30 struct overran the stack, /GS fast-fail in
  `MaterialPtr::getUIColor` = the crash of 10 modules; fixed with `lastMatchGen70`); `Level` player list map at +0x4E0 (gen65 0x4E8,
  vtable slot 0x13F returns it), level name at +0x258 (gen65 0x260), `levelData` still +0x90; alt signatures: `LocalPlayer::
  applyTurnDelta` RVA 35ABF60, `GuiData::displayClientMessage` RVA 1C0CBF0 (`GuiData::messages` = pick(0x150, 0x190)),
  `GameMode::attack` RVA 3A75300 (vtable slot 0xF; `hkGameModeAttack`, local player = GameMode+8); NetherNet connector vtable slot 3
  returns `connector+0x238`, `GameConnectionInfo*` = that + 0x18 (RakNet connector unverified, returns none); `ClientInstance`
  `getResourcePackManager` slot 0x4E (its `load` asserted, so `util::TryGetGameTextureBuffer` returns false on gen70) and no sound
  player getter found (`getSoundEngine` returns empty on gen70, so ma4's own UI / kill sounds are silent there). Vtable RVAs: local
  player 0x10428D40, GameMode 0x10447940, ClientInstance 0x105B31B0, NetherNetConnector 0x103BBDC0, Level 0x1045B040. Still dead on
  1.26.70: signatures of overlay colour (hit flash), ping (`RakPeer::GetAveragePing`, multiplayer only), Molang variable lookup,
  `Actor::setNameTag`, sound subtitles. Not checked: multiplayer in general, the RakNet connection info, the `GameMode::attack` hook
  on a real entity (ReachDisplay / ComboCounter / KillNotification), Paperdoll (draws nothing) and ChunkBorders (nothing drawn).
  **Dev tools (v1.14.0)**: `probe.flag` commands `tr`/`trv`/`trd`/`trclear`/`troff` (`CallTracer`: call counters of hooks / vtable
  slots), `mm dx dy [n]` / `mi action data` (inject mouse movement / button into the game's input queue), `snd <hexslot>` (call a
  `ClientInstance` vtable slot as a `NonOwnerPointer` getter and describe the result), `modlist`, `mod <Name> on|off`, `modset
  A,B,C` (exactly these modules on), `modsoak [secs]` / `modsoakstop` / `modsoakreset` (`ModuleSoak`: turns every module on one
  after the other, results in `soak.txt`: `try X` without result on the next start = the game crashed and X is skipped as `crash`;
  `fault X` = caught fault). All module commands need `modules-all.flag` in the same folder (otherwise only `kVerified` modules may
  run, `SDK::layout::devMode()`). `DEV_TRACE("label")` (`util/DevTrace.h`) logs enter / leave of the first calls of a call site in
  dev mode. **Fault isolation**: `Listener::isolateFaults()` (true for `Module`) makes `Eventing` dispatch through an SEH wrapper
  (`Eventing::invokeIsolated`); an access violation / illegal instruction / ... in a module's handler switches the module off
  (`MODULE FAULT <name>` in the log + one chat line) instead of crashing the game. Fast-fail crashes (/GS cookie, `abort`) cannot be
  isolated; find them with a debugger that logs exception 0xC0000409 and the ma4.dll return addresses on the stack (a ctypes
  `WaitForDebugEvent` loop worked well; `ExceptionInformation[0]` 2 = /GS, 7 = abort). Checked in the game on 1.26.70
  (singleplayer): ma4 menu, Replay page, recorder (`rec`), playback (`pkplay` and "Play now" with the Hive set), HUD modules (screenshots
  and values compared with the game's own coordinates): CPS, FPS, Clock, Ping (0 ms), Keystrokes, Speed, Direction, CustomCoordinates,
  DebugInfo, PlayerList (Tab), ComboCounter, ReachDisplay, ItemCounter, EnvironmentChanger; the other modules in `kVerified` only ran
  for a few seconds without a crash.
