#pragma once

// The log file for a session -- see platform/win32/console_tee.h for why
// this exists at all (every std::printf across the codebase lands in a
// plain text file so a play session's unimplemented-call traces can be
// reviewed afterwards).
//
// The Win32 build implements it as a real OS-level tee, because there the
// live console window has to keep working while the log is written. The
// Vita has no console window: stdout has nowhere to go unless something
// opens it, so here the log file *is* stdout -- a plain `freopen`, which
// is exactly the alternative the Win32 comment rules out for Windows and
// the only sensible option here. There is no background thread and no
// pipe, so nothing has to be torn down at exit.

#include <string>

namespace sk {

// Redirects stdout into `logPath` (truncating). Returns false (logged to
// the console, not fatal) if the file cannot be opened -- output then
// simply goes nowhere, same "optional, non-critical subsystem" tolerance
// as everything else this port treats as non-fatal.
bool StartConsoleTeeLog(const std::string& logPath);

}  // namespace sk
