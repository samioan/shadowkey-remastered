#include "platform/sdl/gamepad.h"

#include <chrono>

#include <SDL.h>

namespace sk {

namespace {

// The same numbers platform/win32/gamepad.cpp uses, so a stick feels the
// same on both: 10000 of 32767 (~30%) of deflection is a direction, and a
// trigger past ~12% (30 of 255, in XInput's byte scale) is pressed.
constexpr Sint16 kStickDeadzone = 10000;
constexpr Sint16 kTriggerThreshold = 3855;

std::int64_t NowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

// Axis value -> "held in this direction", deadzone applied symmetrically
// so a stick at rest never reports a direction.
bool AxisPast(Sint16 value, Sint16 sign) {
    return sign > 0 ? value > kStickDeadzone : value < -kStickDeadzone;
}

}  // namespace

Gamepad::Gamepad() = default;

Gamepad::~Gamepad() {
    if (controller_) SDL_GameControllerClose(static_cast<SDL_GameController*>(controller_));
}

PadFrame Gamepad::Poll() {
    PadFrame frame;

    if (!controller_) {
        // Rescan at most once a second while nothing is connected (the
        // rationale the Win32 reader has -- see the header).
        const std::int64_t now = NowMs();
        if (now - lastAttemptMs_ >= 1000) {
            lastAttemptMs_ = now;
            SDL_GameControllerUpdate();
            // SDL_NumJoysticks(), not SDL_NumGameControllers(): the latter
            // was a one-line wrapper that SDL 2.33 dropped (it only ever
            // returned this same count), and the enumeration contract is
            // unchanged -- index every device, ask SDL which of them are
            // controllers.
            const int count = SDL_NumJoysticks();
            for (int i = 0; i < count; ++i) {
                if (!SDL_IsGameController(i)) continue;
                if (SDL_GameController* c = SDL_GameControllerOpen(i)) {
                    controller_ = c;
                    break;
                }
            }
        }
        if (!controller_) return frame;  // connected stays false
    }

    SDL_GameController* c = static_cast<SDL_GameController*>(controller_);
    if (!SDL_GameControllerGetAttached(c)) {
        // Yanked mid-run: let go of everything rather than leaving the last
        // state latched (gamepad_map.h's ReleaseAll is driven by the caller
        // seeing connected == false).
        SDL_GameControllerClose(c);
        controller_ = nullptr;
        lastAttemptMs_ = NowMs();
        return frame;
    }

    frame.connected = true;
    auto button = [&](SDL_GameControllerButton b) {
        return SDL_GameControllerGetButton(c, b) != 0;
    };
    auto axis = [&](SDL_GameControllerAxis a) { return SDL_GameControllerGetAxis(c, a); };

    // --- d-pad and face buttons -----------------------------------------
    frame.held[static_cast<size_t>(PadControl::DpadUp)] = button(SDL_CONTROLLER_BUTTON_DPAD_UP);
    frame.held[static_cast<size_t>(PadControl::DpadDown)] = button(SDL_CONTROLLER_BUTTON_DPAD_DOWN);
    frame.held[static_cast<size_t>(PadControl::DpadLeft)] = button(SDL_CONTROLLER_BUTTON_DPAD_LEFT);
    frame.held[static_cast<size_t>(PadControl::DpadRight)] = button(SDL_CONTROLLER_BUTTON_DPAD_RIGHT);
    frame.held[static_cast<size_t>(PadControl::A)] = button(SDL_CONTROLLER_BUTTON_A);
    frame.held[static_cast<size_t>(PadControl::B)] = button(SDL_CONTROLLER_BUTTON_B);
    frame.held[static_cast<size_t>(PadControl::X)] = button(SDL_CONTROLLER_BUTTON_X);
    frame.held[static_cast<size_t>(PadControl::Y)] = button(SDL_CONTROLLER_BUTTON_Y);
    frame.held[static_cast<size_t>(PadControl::Back)] = button(SDL_CONTROLLER_BUTTON_BACK);
    frame.held[static_cast<size_t>(PadControl::Start)] = button(SDL_CONTROLLER_BUTTON_START);
    frame.held[static_cast<size_t>(PadControl::L3)] = button(SDL_CONTROLLER_BUTTON_LEFTSTICK);
    frame.held[static_cast<size_t>(PadControl::R3)] = button(SDL_CONTROLLER_BUTTON_RIGHTSTICK);

    // --- the shoulders, and why L/R are the *hands* ----------------------
    //
    // A modern pad has four shoulder controls (LB/RB/LT/RT) and a Vita has
    // two buttons. engine/gamepad_map.h gives LT/RT the two hand actions
    // (swing left/right) and LB/RB the queue cycling, so the two that exist
    // take the two that cannot be played without: L swings the left hand, R
    // the right. Cycling a hand's queue is still reachable from the
    // character manager, where it lives as a menu row anyway.
    //
    // The trigger *axes* are OR'd in as well: SDL's mapping for this pad
    // names both, and a build driving this layer from a desktop controller
    // gets real triggers that must press the same two controls.
    const bool lt = button(SDL_CONTROLLER_BUTTON_LEFTSHOULDER) ||
                    axis(SDL_CONTROLLER_AXIS_TRIGGERLEFT) > kTriggerThreshold;
    const bool rt = button(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) ||
                    axis(SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > kTriggerThreshold;
    frame.held[static_cast<size_t>(PadControl::LT)] = lt;
    frame.held[static_cast<size_t>(PadControl::RT)] = rt;
    frame.held[static_cast<size_t>(PadControl::LB)] = false;
    frame.held[static_cast<size_t>(PadControl::RB)] = false;

    // --- sticks, folded to digital --------------------------------------
    const Sint16 lx = axis(SDL_CONTROLLER_AXIS_LEFTX);
    const Sint16 ly = axis(SDL_CONTROLLER_AXIS_LEFTY);
    const Sint16 rx = axis(SDL_CONTROLLER_AXIS_RIGHTX);
    const Sint16 ry = axis(SDL_CONTROLLER_AXIS_RIGHTY);
    frame.held[static_cast<size_t>(PadControl::LStickLeft)] = AxisPast(lx, -1);
    frame.held[static_cast<size_t>(PadControl::LStickRight)] = AxisPast(lx, +1);
    frame.held[static_cast<size_t>(PadControl::LStickUp)] = AxisPast(ly, -1);
    frame.held[static_cast<size_t>(PadControl::LStickDown)] = AxisPast(ly, +1);
    frame.held[static_cast<size_t>(PadControl::RStickLeft)] = AxisPast(rx, -1);
    frame.held[static_cast<size_t>(PadControl::RStickRight)] = AxisPast(rx, +1);
    frame.held[static_cast<size_t>(PadControl::RStickUp)] = AxisPast(ry, -1);
    frame.held[static_cast<size_t>(PadControl::RStickDown)] = AxisPast(ry, +1);

    return frame;
}

}  // namespace sk
