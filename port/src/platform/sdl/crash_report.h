#pragma once

// M36: a fatal-signal handler that writes a short report to stdout --
// which platform/sdl/console_tee.h has already redirected into
// shadowkey_port.log, so a crash leaves a diagnosable record next to the
// session that produced it. See platform/win32/crash_report.h for why the
// report exists at all; only the mechanism differs here.
//
// What it can say is much less than the Windows version: there is no
// dbghelp and no symbol server on the Vita, so the report names the
// signal and stops there. The address and backtrace would have to come
// from the kernel's own exception data, which newlib's signal API does not
// expose -- an honest "signal 11" beats a stack that cannot be walked.
//
// Whether it ever runs depends on newlib actually delivering signals to a
// handler; InstallCrashReporter() checks each install and stays quiet
// about the ones the platform refuses, so a build where none of this
// works simply crashes the way it always did.

namespace sk {

// Installs the handler for the fatal signals. Call once, as early in
// main() as possible (right after the console tee, so its output is
// captured). Safe to call when there is no debugger and no symbols.
void InstallCrashReporter();

}  // namespace sk
