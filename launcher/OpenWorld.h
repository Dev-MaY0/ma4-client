#pragma once
// ma4 Launcher - "restart Minecraft straight into a world": close the running game, start it again with the
// `minecraft://?load=<folder>` link (the only way to open a local world from outside, and it only works on a cold start)
// and load ma4.dll again. Triggered by the replay's "Play now" button (request file, see client/misc/OpenWorldRequest.h)
// or from the command line: `Ma4Launcher.exe --open-world <folder> [--no-inject] [--dll <path>]`.
// Plain Win32, no Direct2D.

#include "Injector.h"
#include "client/misc/OpenWorldRequest.h"

#include <atomic>
#include <functional>
#include <string>

namespace openworld {

    enum class Step { Closing, Starting, Waiting, Injecting, Done };

    /// Appends a line to %LOCALAPPDATA%\ma4\Launcher\open-world.log (and prints it when a console is attached).
    void log(std::wstring const& line);

    /// Runs the whole sequence (blocking, up to a couple of minutes). `configuredDll` is the launcher setting, used when the
    /// request does not name a DLL. `cancel` may be null. On failure `error` says why.
    bool run(ma4req::Request const& req, std::wstring const& configuredDll, std::atomic<bool> const* cancel,
             std::function<void(Step)> const& onStep, std::wstring& error);

    /// Makes sure the world folder `Ma4Replay` exists before the game is started. Minecraft lists only the world folders it saw
    /// when it started, so with this empty placeholder in place the replay viewer can later write a replay into the very same
    /// folder while the game runs and the world is simply opened from the world list - no restart. Does nothing when the folder
    /// is already there (its content is never touched) unless `force`; failures are only logged.
    void ensureReplayPlaceholder(bool force = false);

    /// Registers `ma4launcher:` for the current user (HKCU) so the DLL can wake a closed launcher up: the game may not start
    /// processes itself, but it can open a link.
    void registerProtocol();

    /// Starts `Ma4Launcher.exe --serve` without a window (it stays while the game runs, so a closed launcher window still
    /// hears the request). False when the process could not be created.
    bool spawnBackgroundServer();

} // namespace openworld
