#include "platform/sdl/crash_report.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>

namespace sk {
namespace {

// Set on entry, so a fault *during* the report (printf allocating, say)
// does not recurse into itself forever -- the second entry just dies.
volatile sig_atomic_t reporting = 0;

const char* SignalName(int sig) {
    switch (sig) {
        case SIGSEGV: return "SIGSEGV (invalid memory access)";
        case SIGBUS: return "SIGBUS (bad memory address)";
        case SIGILL: return "SIGILL (illegal instruction)";
        case SIGFPE: return "SIGFPE (arithmetic fault)";
        case SIGABRT: return "SIGABRT (abort called)";
        default: return "unknown signal";
    }
}

void OnFatalSignal(int sig) {
    if (reporting) {
        std::_Exit(sig);  // already reporting -- do not re-enter it
    }
    reporting = 1;

    std::printf("\n=== shadowkey-port CRASH ===\n");
    std::printf("%s (%d)\n", SignalName(sig), sig);
    std::printf("no backtrace available on this platform -- see the\n");
    std::printf("addresses in the ELF if a debugger is attached.\n");
    std::printf("=== end crash report ===\n");
    std::fflush(stdout);

    // Restore the default and re-raise, so the process still terminates
    // the way the OS expects (and anything waiting on it sees the real
    // signal rather than an exit code we invented).
    std::signal(sig, SIG_DFL);
    std::raise(sig);
    std::_Exit(sig);  // not reached if the raise worked
}

}  // namespace

void InstallCrashReporter() {
    // newlib's signal() reports SIG_ERR when the platform has no delivery
    // mechanism for a given signal; those are skipped rather than
    // pretended at, and a build that supports none of them installs
    // nothing at all (see the header).
    const int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    int installed = 0;
    for (int sig : signals) {
        if (std::signal(sig, OnFatalSignal) != SIG_ERR) ++installed;
    }
    if (installed == 0) {
        std::printf("shadowkey-port: fatal signals cannot be caught here -- "
                    "no crash report will be written\n");
    }
}

}  // namespace sk
