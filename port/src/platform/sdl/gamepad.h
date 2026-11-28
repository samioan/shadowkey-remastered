#pragma once
#include <cstdint>

#include "engine/gamepad_map.h"

namespace sk {

// M119: the connected controller, read once per loop iteration -- the same
// reader the Win32 build uses (platform/win32/gamepad.h), with the sticks
// and triggers folded into digital controls here rather than by the caller:
// every action a pad reaches in this game is an N-Gage key, and an N-Gage
// key is either down or up.
//
// This one reads through SDL2's game-controller API instead of XInput. On
// the Vita the front panel *is* the pad (SDL's own driver names it "PSVita
// Controller" and ships a mapping for it), so D-pad, face buttons, L/R,
// Start/Select and both sticks all arrive as ordinary controller inputs and
// nothing downstream has to know the host changed.
//
// What each control does is engine/gamepad_map.h's business, not this
// file's -- this only answers "which controls are held right now".
class Gamepad {
public:
    Gamepad();
    ~Gamepad();

    Gamepad(const Gamepad&) = delete;
    Gamepad& operator=(const Gamepad&) = delete;

    // Opens the first controller SDL knows about (re-scanning at most once
    // a second while none is connected -- polling an absent device is slow
    // enough to matter at 1000 polls a second) and reads it, or a
    // not-connected frame if there is none.
    PadFrame Poll();

private:
    // SDL_GameController*, kept opaque so this header stays free of SDL.
    void* controller_ = nullptr;
    std::int64_t lastAttemptMs_ = 0;
};

}  // namespace sk
