#pragma once

#include <string>

namespace sk {

// Directory containing the running executable (no trailing slash) -- used
// to resolve this port's default asset paths relative to where the binary
// actually lives rather than the process's current working directory
// (see platform/win32/exe_dir.h for the Windows build's longer version of
// this comment; the contract is the same).
//
// On the Vita "the executable's own directory" is the app's mount point
// (`app0:/`), which SDL reports through SDL_GetBasePath. It is not where
// the writable files go -- those live on the memory card under `ux0:` and
// are chosen by main.cpp, not by this function.
std::string ExecutableDirectory();

}  // namespace sk
