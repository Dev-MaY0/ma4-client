#pragma once

#include <string>

// Developer tool (only reachable with `%LOCALAPPDATA%\ma4\probe.flag`): turns every module on for a few seconds, one after the other,
// so a module whose game offsets are wrong on a new game version shows up as a crash, and writes what it saw to
// `%LOCALAPPDATA%\ma4\soak.txt` (`try <name>` before a module is switched on, `ok <name>` after it ran, `crash <name>` when the
// game died while it was on, found in the next run).
//
//   modlist             log every module name and whether it is enabled
//   mod <name> on|off   switch one module
//   modsoak [seconds]   start / resume the soak (default 4 s per module); a crashed game is simply started again and continues
//   modsoakstop         stop it
//   modsoakreset        forget soak.txt
//
// With `%LOCALAPPDATA%\ma4\modules-all.flag` the game generation gate (`SDK::layout::moduleVerified`) lets every module run.
namespace ModuleSoak {
    // false when the line is not a module command
    bool command(const std::string& line);
    // from the level tick
    void onTick();
}
