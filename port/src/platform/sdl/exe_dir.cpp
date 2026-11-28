#include "platform/sdl/exe_dir.h"

#include <SDL.h>

namespace sk {

std::string ExecutableDirectory() {
    // SDL_GetBasePath() allocates with SDL_malloc and hands back a path
    // with a trailing separator ("app0:/"), which the Win32 version does
    // not produce -- callers build paths as `ExecutableDirectory() +
    // "/something"`, so the separator is dropped here to keep the two
    // implementations interchangeable.
    char* base = SDL_GetBasePath();
    if (!base || !*base) {
        SDL_free(base);
        return ".";
    }
    std::string full(base);
    SDL_free(base);

    while (full.size() > 1 && (full.back() == '/' || full.back() == '\\')) {
        full.pop_back();
    }
    // A bare separator would mean "the root", which is not a directory
    // anybody wants to append to -- same guard as the Win32 path's
    // find_last_of failure branch.
    if (full.empty() || full == "/" || full == "\\") {
        return ".";
    }
    return full;
}

}  // namespace sk
