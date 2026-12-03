#include "platform/sdl/console_tee.h"

#include <cstdio>

namespace sk {

bool StartConsoleTeeLog(const std::string& logPath) {
    FILE* redirected = std::freopen(logPath.c_str(), "w", stdout);
    if (!redirected) {
        // stdout was closed by the failed freopen, so this is the only
        // stream left to report on -- and on the Vita neither of them had
        // anywhere to go before this call anyway (console_tee.h).
        std::fprintf(stderr, "StartConsoleTeeLog: could not open %s -- log disabled\n",
                     logPath.c_str());
        return false;
    }

    // Unbuffered, so a crash (crash_report.h) or a later assert still has
    // its last lines in the file rather than in a libc buffer nobody
    // flushes on the way down. This game prints modest, bursty debug text
    // and never anything close to a volume where buffering would matter.
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    // Now that stdout *is* the log, this line is the log's own header --
    // the first thing a reader sees, and the confirmation that the
    // redirect landed.
    std::printf("StartConsoleTeeLog: logging this session to %s\n", logPath.c_str());
    return true;
}

}  // namespace sk
