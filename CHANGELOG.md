# Changelog

All notable changes to ma4 Client. Versions follow `MAJOR.MINOR.PATCH`; the current version lives in
`src/client/Ma4.h` (`Ma4::version`).

## [1.14.0] - 2026-12-11

**Minecraft 1.26.70: nearly every module runs again.** The HUD modules, the player list, the nick name / skin tools and the
Discord presence were checked in a singleplayer game (see Known for what could not be).

### Fixed
- **Crash of ten modules on 1.26.70** (Health warning, Chunk borders, Armor HUD, Paperdoll, Hitboxes, Movable scoreboard / boss bar /
  coordinates, Item counter, WAILA): the game's `HashedString` grew by 8 bytes, ma4's copy was too small and the stack check of
  `MaterialPtr::getUIColor` ended the game.
- **Player list / level name** (Player list, Skin stealer, Replay folder names) read the wrong `Level` offsets on 1.26.70 and ended
  in `bad_alloc`; both are found again.
- **Free look / zoom / gyro** (turn delta), **chat messages from ma4** (`displayClientMessage`) and **combo / reach / kill messages**
  (`GameMode::attack`) have alternative signatures for 1.26.70.
- **Connection info** (server name / address for Server display and Discord presence) is read again from the NetherNet connector on
  1.26.70 (checked: the strings are valid; a RakNet server shows none yet).
- **`ClientInstance::getResourcePackManager`** uses the new vtable slot; the texture helper `util::TryGetGameTextureBuffer` reports
  "not found" on 1.26.70 because the game asserts in `ResourcePackManager::load` (nothing in ma4 uses it).

### Added
- **A module that crashes inside its event handler no longer takes the game down**: access violations, illegal instructions and
  C++ exceptions in a module's handlers are caught, the module is switched off and ma4 says so in the chat and the log
  (`MODULE FAULT <name>`).
- **Modules allowed on 1.26.70** (`SDK::layout::moduleVerified`): 17 modules were run and looked at, 31 more ran for several seconds
  without a crash or a caught fault. Paperdoll and Chunk borders stay off on 1.26.70 (they draw nothing there).
- Developer tools (only with `%LOCALAPPDATA%\ma4\probe.flag`): call counters (`tr`, `trv`, `trd`), mouse injection (`mm`, `mi`),
  sound getter probe (`snd`), module switching (`modlist`, `mod`, `modset`) and the module soak test (`modsoak`, needs
  `modules-all.flag`), trace points (`DEV_TRACE`).

### Known (1.26.70)
- Not checked in the game: multiplayer (ma4 was never injected into a server on 1.26.70), the RakNet connection info, the
  `GameMode::attack` hook on a real mob / player (Reach display, Combo counter, Kill notification), what Armor HUD, Bow indicator,
  WAILA, Hitboxes, Block outline, Fullbright, Zoom, Free look and the other modules in the second group of the list draw or change
  (they only ran without a crash).
- Still dead signatures: overlay colour (hit flash), ping (`RakPeer::GetAveragePing`, server only), Molang variables, `Actor::
  setNameTag`, sound subtitles. ma4's own UI sounds and kill sounds stay silent (no sound player getter found).
- Paperdoll and Chunk borders do not draw and cannot be turned on.

## [1.13.0] - 2026-12-10

**Minecraft 1.26.70 is supported** (checked in singleplayer): the game starts with ma4, the menu / launcher / Replay page work and
the packet replay records and plays (also "Play now" with the Hive pack set). Most HUD modules stay off on 1.26.70 until they have
been checked there (see Known).

### Added
- **Game layouts per generation**: `SDK::layout::pick(v65, v70)` (`src/mc/Layout.h`) chooses the offset / vtable index of the
  running game; `Ma4::gameVersion` selects the generation. Ported for 1.26.70: `ClientInstance` (minecraft, level renderer, packet
  sender, input handler, GuiData, options, cursor position, `getLocalPlayer` / `getRegion` vtable slots), `MinecraftGame`
  (cursor grabbed, font repository), `Minecraft` (game session, timer), `LevelRenderer` (player), `Actor` (state vector, AABB shape,
  rotation components), `Player` (supplies, game mode, name, skin; packet sender is looked up at run time), the window handle
  (`GameCore` falls back to the process' main window).
- **Alternative signature patterns** (`signature_store::altSignature`, `SigImpl(..., alt)`): `Mouse::processInputQueue` and the
  `MouseDevice` instance are found again on 1.26.70 (the compiler changed the register use of the same code); the hook forwards
  its 4th argument as well.
- **Modules are verified per generation** (`SDK::layout::moduleVerified`): on 1.26.70 only Clock, FPS, CPS, Frame time, Spotify and
  the Replay recorder run, every other module refuses to turn on instead of reading memory at an offset nobody checked. Add a name
  to the list in `src/mc/Offsets.cpp` once it was run in the game.
- 1.26.70 is in `Ma4::supportedMinecraftVersions`; `allow-unsupported.flag` stays a developer switch for newer versions.

### Fixed
- Direct calls of signatures that may be dead (`GuiData::displayClientMessage`, `LocalPlayer::applyTurnDelta`, Molang variable
  lookup, `Actor::setNameTag`) return quietly when the signature was not found.
- `RemoteConnectorComposite::getConnectionInfo()` returns no connection on 1.26.70 (the old offsets read garbage and the Discord
  presence crashed on it).
- CHANGELOG: the 1.12.1 entry had a BEL character where the `\a` of the flag path was.

### Known (1.26.70)
- Still dead signatures: overlay colour (hit flash), ping, turn delta (freelook / zoom), Molang variables, `Actor::attack`
  (combo / reach), `Actor::setNameTag` (nickname), `GuiData::displayClientMessage`, sound subtitles.
- Not checked in the game on 1.26.70, so off or unreliable: every module not listed above, server detection / Discord presence
  (connection info), the `Level` fields (level data, name, player list) and vtable slots other than the ones the replay uses
  (`getRuntimeActorList` was matched by its code, not run with live mobs), Molang, ScreenContext / Tessellator based modules,
  multiplayer in general (ma4 was never injected into a server on 1.26.70).
- The module list still shows a module that was on before as "on" although it is held off.

## [1.12.1] - 2026-12-10

Minecraft 1.26.70 came out and moved the game's internal structures: ma4 crashed it. ma4 now refuses to touch a game version it
does not know, and the groundwork for finding the new layout is in.

### Fixed
- **No more crashes on an unsupported game.** ma4 read game memory through fixed offsets and hooks, which on 1.26.70 (the game's
  `ClientInstance`, `MinecraftGame` and `Player` moved, ten signatures are gone) ended in an access violation inside the game. On
  a game version outside `Ma4::supportedMinecraftVersions` (1.26.6x) ma4 now installs nothing, logs it and shows a message box
  that says so. Developer override: `%LOCALAPPDATA%\ma4\allow-unsupported.flag`.

### Added
- `GameLocator` (`src/mc/common/client/game`): finds `MinecraftGame` and its `std::map` of client instances by what is inside
  (a one-entry map, key 0, a pointer that starts with a vtable) instead of a chain of offsets (1.26.65: app+8 -> +0x20 -> +0x48,
  1.26.70: app+0x10 -> +0x100 -> +0x18, map at 0x9D0 -> 0x9F8), and resolves the real `ClientInstance` object behind the pointer
  the map holds (1.26.70: an interface 0xA0 bytes into the object). `CLASS_FIELD_DYN` + `src/mc/Offsets.*`: a field whose offset
  is looked up at run time (first user: `Player::packetSender`, found by the pointer the `ClientInstance` also holds).
- Dead signatures are always logged at startup ("Signature #n did not resolve").
- `GameLayoutProbe` (developer only, `probe.flag` / `probe.nohooks`): logs where the SDK's fields really are in the running game
  (`LAYOUT ...` lines in the ma4 log), plus offline tools used to find them.

### Known
- 1.26.70 is **not supported yet**: the layout of ClientInstance / Player / Level and the signatures of the mouse input, the
  overlay colour, ping, turn delta, name tags and a few more have to be found again.

## [1.12.0] - 2026-12-09

The Hive replay world now uses Hive's own resource / behavior packs and no longer shows vanilla blocks as stand-ins.

### Fixed
- **Vanilla blocks were replaced by stand-ins.** Some servers (the Hive hub) write their persistent block palettes with
  names that have no namespace (`air`, `dark_oak_stairs`, `stone`). The rewriter took everything that did not start with
  `minecraft:` for a server block and swapped ~25,000 ordinary blocks of a hub recording for look-alikes, which is why the
  replayed world looked gray and broken. A name without a namespace is now vanilla; a vanilla block that was renamed since
  (`chain` -> `iron_chain`, same states) gets its current name. Only genuinely unknown server blocks stay replaced
  (123 of ~25,000 in the Hive hub recording).
- **"One of the resource / behavior packs failed to load".** The community Hive behavior pack has float entity properties
  written as integers (`"default": 0`, `"range": [0, 1]`), which this game version refuses (`hivemounts:cubee_balloon`). The
  import rewrites them as real numbers; the red banner is gone.

### Added
- **Pack sets.** `%LOCALAPPDATA%\ma4\Packs\<set>` holds the resource / behavior packs a server needs (`set.txt`,
  `blocks.txt`, `resource_packs`, `behavior_packs`). The "Hive" set is imported once from a world the user already has that
  contains Hive's packs (`geo.hivebedrock`, searched in every account folder; 24 packs, 735 custom blocks) and is imported
  again when the import format (`format=` in `set.txt`) is older than the code's.
- **The replay world carries the packs.** `writeEmptyWorld` installs the active set into `Ma4Replay` (packs hard-linked, not
  copied: ~5 s -> instant; `ma4_packs.txt` stamp skips a second install), lists them in `world_resource_packs.json` /
  `world_behavior_packs.json` and turns on the experiments the behavior pack needs (`data_driven_items`,
  `upcoming_creator_features`) in level.dat. Custom blocks, entities and items are drawn with their real models and textures.
- **The set is chosen from the recording** (`rpacks::detect` counts `namespace:` names in the recorded stream), stored in
  `active.txt` so the launcher (which rewrites the world after the game closes) installs the same set, and passed to the
  restarted game as the 4th line of `pending-replay.txt`. Blocks of the set are kept by the rewriter (allow-list) instead of
  being replaced by stand-ins.
- `tools/replay-codec-test`: a recording can be played with a pack set's `blocks.txt` (2nd argument); prints the stand-in
  names; fails when a vanilla block is replaced; `gen/pk.py` reads v2 recordings.

### Not verified
- Recordings made on the live server with this version (the Hive packs come from the user's community "Hive Games" world
  copy, not from the live server's own pack), swimming / gliding poses and held items of other players.
- `founder_ad:*` (founders' hub) blocks are not part of the set and still become stand-ins.

## [1.11.0] - 2026-12-08

The packet replay is now the only replay, and everything that was missing from it is in.

### Removed
- The old replay: the 2D map viewer, the 3D viewer, the World viewer, the `.ma4replay` recorder and the "Open in
  Minecraft" world export are gone (code, pages, texts and harness scenes). Old `.ma4replay` files are left alone on disk
  but are no longer listed. The Replay page, the home-screen Replay button and the Replay Recorder module now only deal
  with packet recordings (`.ma4pkt`).

### Added
- **Other players.** Players that were in the world are replayed with their skin, name tag, held item and armor (PlayerList,
  AddPlayer, MobEquipment, MobArmorEquipment, Animate and the entity flags), and they are taken away again when you seek
  back or stop. A recording of the Hive hub with ~30 players plays back with all of them.
- **The recorder's own avatar.** The server never shows you to yourself, so the recording now stores your pose every
  50 ms (position, look direction, sneak / sprint / use item / glide / swim) together with the StartGame / ItemRegistry
  packets, and the replay spawns you as a player that walks, sneaks and sprints. It is invisible while the camera
  follows the recorder.
- **Server-only blocks and items.** Blocks the vanilla game does not know (custom Hive blocks) become a vanilla look-alike
  instead of the "unknown block"; items are translated by name into the local item registry and items the local game does
  not have become a vanilla stand-in (paper by default, armor without a match disappears).
- **Markers.** A marker key / button while recording; the markers show as flags on the seek bar of the controls card and a
  click jumps to them.
- `.ma4pkt` format v2 (44-byte header with marker count, StartGame and ItemRegistry pseudo packets); v1 files still play.
- `tools/replay-codec-test`: runs the packet codec over every recording (parse to the last byte, round trips, idempotent
  rewriter) and `gen/gentable.py` regenerates the vanilla block table.
- UI harness scenes for the replay detail page and for the controls card (playing, fast + follow, loading, light).

### Fixed
- The game crashed as soon as a recording was played by the account that made it (two players with the same UUID): the
  UUIDs of replayed players are now salted.
- "Play now" pressed inside the replay world itself brought old replayed chunks back (the game's save on exit overwrote the
  freshly written world): the launcher now writes the empty world again once the game is closed.

### Known limits
- Resource-pack models / textures of a server are not reproduced: custom blocks and items are vanilla look-alikes.
- Verified in a singleplayer world only: a recording made on a live server with this version (the Hive hub recording used
  for the test was made by 1.10), the swim / glide poses and item translation of server-only items in the game itself
  (the codec test covers them on real packets).

## [1.10.0] - 2026-12-08

### Added
- **Packet replay: the recording is played back by Minecraft itself.** The custom replay server cannot work any more on
  1.26.65 (NetherNet), so the replay now goes through the game's own client network stack: while you play, ma4 keeps a
  mirror of the world packets (chunks / sub chunks, player list, live entities) and a recording stores that snapshot plus
  the stream that follows (entities appearing / moving / animating, block changes, effects, time, ...) and your own pose
  every 50 ms (`.ma4pkt` next to the `.ma4replay`, XPRESS-compressed). Playing it injects the packets through the game's
  own packet dispatcher, so the real renderer shows the real chunks, mob models, skins and animations - no export, no
  stand-in blocks. Entity ids are shifted so recorded entities never collide with the local player's world.
- **Replay controls in the menu and on the keyboard.** The Replay page shows a card while a packet replay plays: seek bar,
  play / pause, -10 s / +10 s, speed 0.5x - 4x, "follow the recorder" camera and stop. In the world: **P** pause / play,
  **Left / Right** -/+ 10 s, **Up / Down** speed x2 / :2, **F** follow the recorder. Seeking back restarts from the snapshot
  (the replayed entities are removed and added again; the chunks stay).
- **Play now works for packet recordings.** The list marks them (`packet`), "Play now" writes an empty `Ma4Replay` world,
  restarts the game into it and the replay starts by itself (a pending request file that only the *next* game consumes).
- Developer helper (needs `%LOCALAPPDATA%\ma4\probe.flag`, off by default): `probe.cmd` commands to capture / save / inject
  packets and to start / seek a packet replay.

### Fixed
- Terrain did not appear when a packet replay started: LevelChunk and SubChunk packets are now injected in order with a
  pause between them (96 packets per tick), the local server's own chunk / sub chunk / movement-correction packets are
  dropped during the replay, and the camera is moved to the recorder's start pose.
- Restarting or seeking back made distant chunks and mobs disappear: re-injecting chunks the client already holds leaves
  holes, so only the entities are added again.

## [1.9.0] - 2026-12-08

### Added
- **Replay controls inside the world - no commands needed.** The replay world now hands out a **clock** (hotbar slot 8, named
  "Replay controls"); using it opens a menu (Play / Pause, Restart, Skip back / forward 5 / 10 / 30 s, Speed 0.25x - 8x, Seek
  to a time, Follow a player / Free camera). A HUD line in the action bar shows state, time / length, speed and the followed
  player. The `/scriptevent ma4:...` commands still work (`menu`, `follow <track> [pov]` are new).
- **Player animation.** Recorded players now walk (arm / leg swing scaled by the speed they actually moved), sneak, sprint,
  swim / glide (lying) and ride (sitting); using an item raises the arm. The motion is precomputed in the exporter and
  interpolated by the replay script, so a paused or seeked replay shows a frozen frame instead of a running animation.
- **The recorder now stores the pose** of every player / mob and of yourself (replay file format v5, `ReplayFile.*` now owns
  the file I/O): sneaking, sprinting, swimming, gliding, riding, baby, using an item.
- **A Ma4Replay world exists before Minecraft starts.** Ma4 Launcher writes an empty `Ma4Replay` world into the active account
  before it starts the game (`Ma4Launcher.exe --ensure-placeholder` does only that), so the game lists it from the start and
  **Open in Minecraft** can fill it while the game runs: no restart, just open the world from Singleplayer.

### Fixed
- **Server-only blocks / items no longer show as the black-and-purple "unknown block".** Blocks that do not exist in the
  vanilla palette (custom server blocks) are exported as a similar-looking vanilla stand-in; leaves / stairs / slabs keep
  their recorded state; entities with a non-`minecraft:` type (server NPC / custom mobs) are skipped instead of spawning
  broken entities.
- **Player walk animation never played** and the content log filled with Molang errors ("called on an actor without a
  property component"): the float entity properties (`ma4:walk`, `ma4:phase`) had integer defaults, which makes Bedrock drop
  the whole property set. They are real floats now.
- **Duplicated mobs / players after re-exporting.** The game saves the open world when it closes, which mixed old replay
  entities into a fresh export. The script now tags its entities per run and sweeps stale ones when it starts.

### Verified / not verified
- Verified with the real Minecraft (without the DLL, worlds written by `worldexport.exe`): the replay controls menu (play /
  pause, skip, speed, seek, follow camera) through `/scriptevent ma4:menu`, walking players with arm swing, no duplicated
  entities, the content log without errors, a cold start straight into `Ma4Replay`, the empty placeholder world opening, and
  rewriting `Ma4Replay` while the game sits in the world list followed by opening it (the replay plays).
- **Not verified in the game** (needs the DLL injected): the recorder's pose flags (`Actor::getStatusFlag` numbers 1/2/3/4/11/
  32/56 and `MoveInputComponent`), using the clock by a real right click (the menu was opened by command), lying / sitting
  poses on a real recording, and `ReplayFile` reading old v1-v4 recordings in the DLL.
- **Not done**: joining the world from the title screen with one click. Minecraft has no way to open a world from outside
  while it runs (the `minecraft://?load=` link only works on a cold start), so the choices are **Open in Minecraft** (world
  rewritten in place, then open it from Singleplayer) or **Play now** (restart into the world). Clicking through the title
  screen from inside the game would need the DLL injected to be checked, so it is not shipped.
- Known gaps of the replay world: held items and armor of other players, time of day / weather, block states other than
  leaves / stairs / slabs, mob animations (mobs are teleported only), chests / signs, and deleting the world when you leave it.
- On the test machine Minecraft shows "failed to load one or more resource or behavior packs" twice when a replay world
  opens. It also appears for the empty placeholder world (which has no packs) and the content log has no error, so it does not
  come from the replay packs (most likely from a pack installed on that machine). A per-export pack version was tried against
  it and made the game drop both replay packs on a cold start, so the packs stay at version 1.0.0.

## [1.8.0] - 2026-12-07

### Added
- **"Play now" in the replay viewer: one press and you are inside the replay.** Next to **Open in Minecraft** the viewer has a
  new filled button. It writes the replay world and then has Ma4 Launcher close Minecraft, start it again straight into the
  world and load the client again, so the replay plays without opening Singleplayer by hand. A restart is unavoidable: the
  `minecraft://?load=<world>` link only opens a local world on a cold start (with the game running every link is ignored,
  checked with the real game), so expect about half a minute.
- **Ma4 Launcher can restart the game into a world** (`launcher/OpenWorld.*`): `Ma4Launcher.exe --open-world <folder>
  [--no-inject] [--dll <path>]` closes the game (WM_CLOSE, never killed), opens the link, waits for the renderer and loads
  `ma4.dll`. Everything it does is logged to `%LOCALAPPDATA%\ma4\Launcher\open-world.log`.
- **Request / acknowledge protocol between the game and the launcher** (`client/misc/OpenWorldRequest.h`, header only): the
  DLL writes `%LOCALAPPDATA%\ma4\Launcher\open-world.request` (temp file + rename), the launcher takes it by renaming it (so
  two launchers never both run it), answers with `open-world.ack` and only then closes the game. Nothing destructive happens
  before the acknowledgement; an unanswered request is withdrawn after ~9 s, and a request older than 60 s is ignored.
- **`Ma4Launcher.exe --serve`**: a windowless helper that answers those requests while the game runs and ends by itself 20 s
  after the game is gone. It is started by the new `ma4launcher:` link (registered for the current user whenever the launcher
  runs; the game opens it when no launcher answers) and by the launcher itself when "close after launch" closes its window,
  so "Play now" also works after the launcher window is gone.

### Changed
- The launcher's Play button and the request poller share one "busy" guard, so a request can never start while a launch runs.

### Verified / not verified
- Verified with the real Minecraft (without the DLL): `--open-world V_bp --no-inject` closed the running game in ~5 s,
  restarted it and it landed in the world with the replay script playing; the same through a hand-written request file and
  `--serve` (ack written, request consumed, a 2-minute-old request ignored); `ma4launcher://open` starts `--serve`.
- **Not verified in the game** (needs the DLL injected): the DLL writing the request and seeing the ack, the game process being
  allowed to open the `ma4launcher:` link from its sandbox (if not, keep Ma4 Launcher open or let it close itself after launch
  so its helper stays), and loading the DLL while the game is already loading a world. If the world is opened while the game
  is inside the `Ma4Replay` world itself, the restart would overwrite what the game saves on exit: press the button from the
  home screen or another world.

## [1.7.0] - 2026-12-07

### Added
- **A "Replay" button on Minecraft's home screen.** A Liquid Glass capsule (play disc, "Replay" label, a badge with the number
  of saved recordings) is drawn over the title screen. Pressing it opens the ma4 menu directly on the **Replay** page: pick a
  recording, press **Open in Minecraft** and the replay world is written, all without entering a world first (the menu
  could only be opened in a world before, because the menu key is ignored while the cursor is free).
- New client setting **Replay button on the home screen** (Settings > the behaviour group): hidden / top centre (default) /
  top left / top right / bottom centre / bottom left / bottom right.
- `client/misc/HomeReplayButton.*` (game side: the screen detection, the cursor and the swallowed mouse press) and
  `ios::drawHomeReplayButton` in `IosCards.*` (game independent drawing). Harness scenes 30-33 render it over a made-up title
  screen, scene 32 presses and releases it and prints whether the click registered.

### Changed
- Closing the menu on the home screen no longer grabs the mouse (that is only done in a world), so the game's own menu stays
  clickable afterwards.

### Not verified in the game
- The home screen is recognised by the root control name `start_screen` of the game's ScreenView. That name could not be
  checked without the game: every screen name the game draws is written once to `%LOCALAPPDATA%\ma4\Logs\latest.log`
  ("HomeReplayButton: screen drawn: ..."), so if the button does not show up the log tells which name the title screen has.

## [1.6.1] - 2026-12-07

### Added
- **Player skins in the real Minecraft replay world.** "Open in Minecraft" now writes a resource pack next to the behavior
  pack: every recorded player with a skin gets its own custom entity (`ma4:player_<n>`, classic or slim model, the recorded
  skin PNG re-encoded as 64x64; HD skins are downsampled) so the game renders the real player model instead of an armor
  stand. Recorded players without a skin use `ma4:player_steve` / `ma4:player_alex` (the game's own textures). The
  nameplate shows the player name.
- **Walking animation + head look.** The playback script drives the arm / leg swing through the entity properties
  `ma4:walk` and `ma4:phase` (teleported entities do not trigger the vanilla walk queries); the head follows the recorded
  pitch / yaw. `Options::playerSkins` (default on) turns the custom entities off again (armor stands as in 1.6.0).
- `worldexport.exe` writes two skinned test players and prints the skin count.

### Fixed
- The world packs now use the same format as a working add-on of the game (entity `format_version` 1.21.90,
  `min_engine_version` 1.21.90, `events`, `entity_alphatest`, pack icon + texts, behavior pack -> resource pack
  dependency). With the older 1.21.0 format the game did not register the custom entities and reset the world's
  resource pack list.
- Action-bar playback HUD uses plain ASCII "PLAY / PAUSE" text with `§` colour codes (no missing glyphs).

### Known limits
- The game may still show its "failed to load a resource / behavior pack" notice when the replay world is opened; the
  packs and entities load anyway (cause not found). Skins only for recorded players, walking is a generic swing, block
  states and a home-screen Replay button are still not done.

## [1.6.0] - 2026-12-07

### Added
- **Experimental: play a recording back inside the real Minecraft** ("Open in Minecraft" in the replay viewer). The
  recorded blocks are written as an ordinary Bedrock world (`level.dat` + a LevelDB log with the chunks, in the format of a
  world made by 1.26.65 itself), so the game renders the replay with its own renderer, lighting and textures. The world is a
  creative, void-generator world named **Ma4 Replay** (no mob spawning, no daylight / weather cycle, cheats on) written
  to the minecraftWorlds folder of the account the game is signed in with. The first export creates the world folder,
  Minecraft only lists folders that existed when it started, so restart the game once; later exports refill the same
  folder in place (while the game sits on the title screen / world list).
- **Mobs and players move again.** The world carries a behavior pack with a `@minecraft/server` script that spawns every
  recorded entity (pig, cow, zombie ... the recorded type, an armor stand named after the player for players and unknown
  types) and teleports it along its recorded path every tick. Playback controls are chat commands:
  `/scriptevent ma4:pause`, `ma4:play`, `ma4:toggle`, `ma4:restart`, `ma4:seek <seconds>`, `ma4:skip <seconds>`,
  `ma4:speed <x>`; an action bar shows the playback time. Mobs get fire and damage resistance so they survive walls.
- `client/misc/ReplayWorldExport.*` (game independent) and `tools/ui-harness/worldexport.exe`, which writes a world from a
  synthetic clip (`worldexport.exe <minecraftWorlds> [radius] [folder]`, `--clean` removes the replay worlds again).
- The viewer shows the status of the export under the transport buttons; the camera-path hint is hidden when it does not
  fit next to the new button.

### Not done yet (known limits)
- Player skins (players are armor stands), block states (stairs / doors / slabs come out as their default state), walking
  animations (mobs slide), automatic joining / a Replay button on the Minecraft home screen. Only verified on the GDK
  build 1.26.65 (Windows); a new world folder needs one game restart.

## [1.5.1] - 2026-12-07

### Fixed
- **The buttons over the replay canvas could not be pressed** (3D, World, Chase / POV / Free, Map, Follow): the canvas'
  own drag (pan the map / turn the camera) took the mouse press before the buttons saw it, so a click on **3D** only
  panned the map and switched *Follow* off. The buttons are now excluded from the canvas drag (`Ui::drag` got a list of
  "holes"), so pressing them works while dragging anywhere else still pans / turns.
- The harness can now simulate a complete click (press + release): scenes 28 (3D chip) and 29 (camera chip) check it.

## [1.5.0] - 2026-12-07

### Added
- **Player skins in the replay World view.** The recorder now stores the skin of the recorded player and of every player
  that comes near (64 x 64 / 64 x 32 / HD up to 512 px, classic or slim arms, run-length encoded; `.ma4replay` format
  version 4, older files keep loading). The viewer draws the real 64 x 64 player model with it: head, body, arms, legs and
  the second layer (hat / jacket / sleeves / trousers). A player whose skin was not read gets the game's own default Steve /
  Alex skin (by name), the old 64 x 32 layout is converted.
- **The game's own mob models and textures.** The recorder stores the identifier of every entity type that shows up
  (`minecraft:pig`, an add-on's `myaddon:robot`); the viewer reads the model (`models\entity`, both the old and the new
  geometry format, parent geometries, wool / outer layers), the client entity definition and the texture from the
  installed game and from your packs, and draws the mob in its rest pose. Villager clothes (biome layer) are composed;
  parts the game only shows sometimes (saddle, bridle, chests, hats) are left out. No model found: the coloured box as before.
- **Add-on / custom blocks get their textures.** Beyond the vanilla packs the viewer now indexes the active resource packs
  (`global_resource_packs.json`, they override vanilla), the other packs in all `resource_packs` /
  `development_resource_packs` folders (they fill the gaps), the packs of your recent worlds and `$MA4_EXTRA_PACKS`;
  behavior-pack blocks are matched through `minecraft:material_instances` and `terrain_texture.json`.
- The harness `worldtest.exe` shows a lineup of players (two made-up skins and the default one) and 12 vanilla mobs from
  the front, back and side; `MA4_EXTRA_PACKS` test pack: a made-up add-on block with its own texture.

### Not possible / not verified
- A real game-renderer replay is not possible from a client DLL (no shaders / lighting / block states / animations of the
  game); this is still a CPU render of the recorded blocks. Server-only and encrypted packs that are not on disk cannot be
  drawn. Custom block *geometry* is drawn as a cube.
- Reading the skin / entity identifier from the running game uses the existing SDK offsets and could only be checked by
  compiling; a mismatch switches that part off for the recording (guarded) and the viewer falls back to default skins / boxes.

## [1.4.0] - 2026-12-07

### Added
- **World view in the Replay viewer**: the replay now shows the *real blocks* that were around you, not only the
  recorded surface. Open a recording, press **3D**, and the **World** chip (on by default) draws the recorded world with
  the game's own textures, translucent water / glass / ice, tinted grass and leaves, crossed-plane plants, slabs / fences /
  panes / torches / carpets as partial boxes, glowing lava, fog and a sky. Players (a Steve-like model with a face, yaw and
  a name tag), mobs (boxes) and your markers (flags) stand in it.
  - Three cameras (the chip next to **3D**): **Chase** orbits the recorded player (it stops in front of hills),
    **POV** looks through the recorded player's eyes (drag to look around on top of the recorded view), **Free** flies
    anywhere: **WASD** move, **Space** / **Shift** up / down, **Ctrl** fast, drag to look, wheel = flying speed.
  - New recorder: **Record World** (on by default) and **World Radius** (1-8 chunks, 5 by default) in *Modules > Replay*.
    It reads 16 x 16 x 16 sections nearest-first, a few per game tick under a 1.5 ms budget (every read is guarded), keeps
    the nearby sections fresh every few seconds so building and digging shows up, and stores them run-length encoded in
    the `.ma4replay` file (format version 3; older files and older builds' files keep loading, they just have no world).
  - Textures come from the installed game (`data\resource_packs\vanilla*` next to the running game, `$MA4_PACKS` or the
    usual Microsoft Store / Xbox folders). Nothing is copied or shipped. Blocks without a texture (add-on / server blocks)
    use the flat colour the recorder stored.
  - It is a CPU ray caster on a worker thread (the menu never waits for it; it lowers its resolution when the machine is
    slow), so it needs no shaders and cannot disturb the game's renderer. 9 ms for a 960 x 540 picture on the development PC.
  - Not included: block states (stair direction, slab half, door / log orientation are approximated), per-block light (an
    "open sky" estimate is used), entity skins / models (boxes and a simple player), and a per-tick block history (the world is
    a snapshot that is refreshed near you).
- `tools/ui-harness/worldtest.exe` (`build_worldtest.bat`) renders a made-up world with the real textures without the game;
  harness scenes 25-27 show the three cameras.

### Fixed
- The terrain recorder never counted the columns it had read (`known` stayed 0), which made it re-sample columns
  that were already complete.

## [1.3.0] - 2026-12-07

### Added
- **3D view in the Replay viewer** (the new **3D** chip on the map). The recorded surface of the world - the top block
  colour and height of every column around you, which the recorder already stored - is drawn as blocky terrain in
  perspective with fog and a sky, and the recorded path, markers, players (with names) and mobs stand in it.
  - Camera: it circles the recorded player. **Drag** turns it (left / right) and tilts it (up / down), the **wheel** moves
    it closer or further away, **Chase** makes it follow the way the recorded player looks (off = a fixed heading).
    Playback, speed and the scrubber work as in 2D; a compass shows where north is.
  - Players behind hills or trees stay visible as faint figures, so nobody is lost.
  - Recordings made before this version already work: no new data is needed. Hills and trees show as they were at
    recording time, caves, interiors and block models do not exist - it is the recorded surface, not the game's renderer.
  - It is a software renderer (about 0.6 ms for a 720 x 405 picture on several threads, re-rendered only when the camera
    or the playback moves), so it costs the game almost nothing.

## [1.2.0] - 2026-11-12

### Added
- **Spotify HUD** (new module, *HUD* tab): an iOS "Now Playing" card for the song playing in Spotify - artwork, title,
  artist, a progress bar with elapsed / total time, and the **synced lyrics** (the current line in the middle, the
  neighbours fading out above and below, sliding up with a spring when the line changes). The glass is tinted with the
  colour of the artwork.
  - The song, play state, length and position come from the Windows media controls (the data behind the volume flyout),
    so they are exact: the position is the reported position plus the time that has passed since, and follows seeks,
    pauses and track changes. If Windows cannot be asked, the title of the Spotify window is used (title / artist only,
    position estimated).
  - Lyrics come from [LRCLIB](https://lrclib.net) (free, no account). A background thread sends the title, artist, album
    and length of the song and nothing else, and only while *Show Lyrics* is on; the render thread never waits for the
    network. *Lyrics Offset* shifts the lines for fine adjustment.
  - Settings: artwork, progress, lyrics, offset, hide when idle, any media player (browser, Apple Music, ...), width.
    The editor and the menu preview show a sample card, so it can be placed without playing anything.

### Changed
- **Player list (Tab) is an iOS card.** A glass panel with the server name and the player count, one rounded list per
  column, the face of every player as a rounded avatar (drawn from the skin, no game texture needed), and the name with
  its Minecraft colour codes (dark colours are lifted so they stay readable). It pops in with a spring, fits itself to
  the screen and still follows the *Text Size*, *Background Color* and *Hide Modules* settings.

### Fixed
- **Replay map: new blocks and add-on blocks.** The block colours come from the block id. Blocks of 1.20 / 1.21 and
  everything else the tables did not know fell back to a random pastel, add-on blocks (Hive and other servers) were often
  mistaken for plants and skipped (`bz:tall_grass`, `campfire`, `jack_o_lantern`, ...). The tables are much bigger
  (copper family, tuff / mud / resin / pale oak / sculk / froglights / corals / mushrooms ...), plant detection is exact
  for vanilla and careful for add-ons, unknown ids are coloured from the words in their name (`red_`, `_brick`, `_ore`,
  `wood`, ...), and every block that still had to be guessed is written to the log once so the tables can grow.
  The block cache is now validated against the block id: when a server re-registers its blocks, an address that now
  belongs to another block no longer gets the colour of the old one.
- **Menu that does not open or shows nothing on some PCs.** A frame that throws (or a font that could not be created, a
  NaN time step, an unreadable replay folder / file name with characters outside the ANSI code page) no longer kills
  the menu or the HUD: the frame is abandoned, the toolkit is unwound, caches are rebuilt after repeated failures, and a
  system font is substituted for any weight the renderer could not create. The first lines of the problem go to
  `Logs/latest.log`, which also gets a "ClickGUI opened: screen WxH, scale" line when the menu opens.

## [1.1.0] - 2026-11-12

### Added
- **Ma4 Launcher** (`Ma4Launcher.exe`, built next to `ma4.dll`): an iOS lock-screen style window with the date, a big
  clock, the **Ma4** title and Liquid Glass buttons over a wallpaper.
  - **Play** starts Minecraft Bedrock, waits until the game has created its renderer, gives the sandboxed game access
    to `ma4.dll` (the "ALL APPLICATION PACKAGES" ACL) and loads it. With the game already running the button reads
    *Inject*, once loaded *Active*. A status chip shows what it is doing and what went wrong.
  - **Wallpaper**: choose any picture in *Settings* (png, jpg, bmp, gif, tif, webp ...). It is copied to
    `%LocalAppData%\ma4\Launcher`, drawn "aspect fill" with a little parallax, with adjustable **dim** and **blur**;
    *Reset* returns to the built-in aurora.
  - The glass controls show a **real blurred backdrop** of the wallpaper (new `Ui::setBackdrop`); the in-game menu
    keeps its frosted backing because it has no such picture.
  - Settings: wallpaper, dim, blur, 12 / 24 hour clock, close after launching, location of `ma4.dll`. Japanese and
    English UI (follows Windows).
  - Command line: `Ma4Launcher.exe --inject <pid> <dll>` and `--render out.png [W H] [--sheet] [--state ...]`
    (screenshots without a window).

### Fixed
- **Opening the menu lagged and froze the game.**
  - The plugin registry (one download for the index plus one per plugin) was fetched **on the render thread** the first
    time the menu was drawn and again whenever the plugin list changed, so the game stood still for as long as the
    network took. It now downloads on a background thread; the list appears when it arrives, and an offline start
    retries after two minutes instead of blocking.
  - The glass UI is about twice as cheap per frame (UI harness, RTX 4070 SUPER: 1080p 4.2 -> 2.1 ms, 4K 7 - 15 ->
    3.5 ms; UI CPU time 2.9 -> 0.9 ms): DirectWrite text layouts and gradient brushes are cached instead of created
    for every string / surface every frame, the clip layer behind every row icon (about 20 layers per frame) is gone,
    grouped cards no longer use a clip layer, a fully opaque opacity layer is skipped, remaining layers have tight
    bounds, and shadows use rounded-rectangle primitives instead of a tessellated path.
  - HUD plates no longer create two gradient brushes per module per frame.

### Changed
- The data folder is `%LocalAppData%\ma4` (the README still said Roaming).
- `tools/ui-harness` has a `--bench [W H]` mode that prints the frame cost and the number of layers / layouts /
  gradients per frame.

## [1.0.5] - 2026-11-11

### Changed
- **The whole UI is now Liquid Glass (iOS 26).** Menu, HUD editor, HUD plates, banners and replay viewer were
  redesigned after the screen structure, state handling and animations of the SwiftUI *Liquid Glass Examples*
  gallery (nothing was copied: SwiftUI is not usable from C++, the ideas were rebuilt in Direct2D).
  - **Glass material** (`Ui::glass`): soft two-layer shadow, frosted backing, lit sheen, gradient specular rim and a
    top glint; `regular` / `clear` variants, `tint`, interactive press / hover light-up (mirrors `glassEffect`).
  - **Springs with overshoot** (`Ui::spring`, SwiftUI `response` / `dampingFraction` model) drive the window, popovers,
    sheets, banners, switches, sliders and the selection capsule. Interactive glass swells and bounces back on press.
  - **Floating sidebar** with concentric corners and a single selection capsule (tinted glass) that springs to the
    chosen row and stretches while it travels. Search is a floating glass capsule at the bottom of the sidebar; while
    typing it splits off a round glass cancel button.
  - **Navigation**: no bar any more. Round floating glass back / close buttons, the inline title fades in on scroll,
    and content fades into the page colour under the controls (scroll edge effect).
  - **Controls**: 63x28 switch with an oval knob that turns into glass while touched, 6 pt slider track with a capsule
    knob, glass segmented control whose selection stretches, glass / prominent-glass / tinted capsule buttons,
    capsule text fields and 24 pt grouped cards.
  - **Popover** is a glass menu with capsule highlights; the **colour picker** is a floating bottom sheet with a
    grabber, circular close / confirm buttons and pull-down-to-dismiss.
  - **Replay viewer**: full-bleed map with a floating glass transport panel; the three transport buttons merge like a
    `GlassEffectContainer` and pull apart while one is pressed; capsule scrubber knob.
  - **HUD**: text modules and keystroke keys get the glass sheen + rim, editor name labels are glass chips, the
    *Mod Settings* button is interactive glass, notification banners drop in on a spring.

## [1.0.4] - 2026-11-10

### Added
- **Discord shows "Playing Ma4".** Discord Presence now uses the Ma4 Discord application
  (id `1569672619685453834`) instead of Latite's, and it is **on by default**: the first time a config sees the module
  it is switched on once (turn it off in the menu and that stays off). The presence uses the "ma4" art asset only
  (see README > Discord Presence). `docs/discord/ma4.png` is the 1024px icon to upload.

### Changed
- Presence images no longer reference Latite's art keys (server logos, "minecraft", "latite"); the large image is the
  `ma4` asset with the text "Ma4 Client v<version>".

## [1.0.3] - 2026-11-10

### Changed
- HUD editor (opened with the menu key): the hint line "drag to move / scroll to resize / right-click for settings /
  middle-click to hide" is gone; only the *Mod Settings* button is left.
- The menu no longer shows module descriptions: the grey line under every module in the list and under the module name
  on the detail page are removed (plugin rows keep their "by author" line, per-setting descriptions are unchanged).
  List rows are a little shorter as a result.
- **Bigger replay map.** Default map radius 3 -> 6 chunks, up to 12 (slider *Map Radius*, new setting key so the old
  saved value does not override it), 256 columns per tick (was 160), the scan reaches 32 blocks above you (was 24),
  and chunks that were not loaded yet are retried up to 8 times with growing delays; fully unloaded chunks are skipped
  cheaply.

## [1.0.2] - 2026-11-10

### Fixed
- **Game crash when a replay recording started.** The map sampler called `BlockSource::getBlock(x, y, z)`, which lands
  in the wrong vtable slot on this build (the game read the x coordinate as a pointer -> access violation). It now uses
  the `getBlock(BlockPos)` overload that WAILA already relies on.
- Replay hardening: every read of game memory (nearby entities, block source, blocks) is guarded; if one ever faults the
  recording is stopped (or the map switched off) with a log line and a notification instead of crashing the game.
  Actor components are null-checked, the level comes from `Minecraft::getLevel()` like in the other modules, and the
  recorder is protected against the menu (render thread) and the game tick racing each other.

### Changed
- Docs: the data folder is `%LocalAppData%\ma4` (logs and crash dumps are in `%LocalAppData%\ma4\Logs`).

## [1.0.1] - 2026-11-10

### Added
- **Replay map.** The replay recorder now also records the terrain around you (top block colour + height of every
  column, nearest chunks first, a few hundred columns per tick). The replay viewer draws it as a top-down map with hill
  shading under the path, players and markers. A **Map** button in the viewer toggles it.
  - New module options: *Record Map* and *Map Radius (chunks)*.
  - `.ma4replay` file format v2 (v1 recordings still open, they just have no map).
- New ma4 icon (circular watercolour "Ma4" logo) in the menu and notification banners.
- `tools/publish.ps1`: one command that commits, tags and pushes a release to
  https://github.com/Dev-MaY0/ma4-client.

### Changed
- Version numbering restarts at the ma4 line: **1.0.1** (the inherited Latite 2.9.x numbers are gone).

## [1.0.0] - 2026-11-10

### Added
- Renamed from Latite Client to **ma4 Client** (`ma4.dll`, `%AppData%\Roaming\ma4`).
- iOS styled mod menu (iPadOS "Settings app" layout), HUD editor, notification banners and HUD defaults.
- Replay (beta): data recorder (path, nearby players / mobs, markers) and a top-down viewer with scrubber, speed
  control, pan / zoom and a keyframed camera path.
- Dark / Light appearance and menu scale settings, right-to-left mirroring.
