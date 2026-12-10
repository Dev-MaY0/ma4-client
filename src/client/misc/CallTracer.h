#pragma once

#include <string>

// Developer tool (only reachable through `%LOCALAPPDATA%\ma4\probe.flag` + `probe.cmd`): counts how often functions of the game run,
// without changing what they do. Used to find out which function of a new game version does what: hook every slot of a vtable (or a
// list of addresses), do something in the game (move the mouse, hit a mob, play a sound), dump the counters and see which ones fired.
//
//   tr <rva> [<rva> ...]      hook the functions at these image offsets (hex)
//   trv <vtable rva> <count>  hook every slot of a vtable (the image offset of slot 0, hex; count = number of slots, decimal)
//   trd                       log the counters of every hooked function that ran since the last dump, then clear them
//   trclear                   clear the counters only
//   troff                     remove every hook again
//
// Each stub only does `lock inc [counter]` and jumps to the original, so no register or stack argument changes.
namespace CallTracer {
    // false when the line is not a tracer command
    bool command(const std::string& line);
}
