#pragma once
#include <functional>
#include <string>

#include "graphics/backbuffer.h"
#include "graphics/overlay_surface.h"

namespace sk {

class D3D11Renderer;

// SDL2 window + event pump, presenting a Backbuffer through an SDL renderer
// (a streaming RGB565 texture, nearest-neighbour scaled). This is the same
// class the Win32 build uses -- platform/win32/window.h -- with the same
// interface, so main.cpp compiles against either; only the implementation
// behind it differs. It exists for the PlayStation Vita port, where there is
// no GDI and no message queue of our own: SDL owns the screen (its GXM
// renderer) and the input devices.
//
// The keyboard contract is unchanged and is the interesting part: the
// engine's key map (engine/pc_key_map.h) speaks Windows virtual-key codes,
// so this layer *translates* SDL scancodes into those same codes rather
// than teaching pc_key_map.h a second vocabulary. One table, one meaning.
class Window {
public:
    // Called once per event-pump iteration where no event was pending -- the
    // host drives ticking/presenting from here.
    using IdleCallback = std::function<void()>;
    // vkCode = a Windows virtual-key code (VK_LEFT, '1'..'9', etc.), down =
    // true on the key-down event, false on the key-up. Auto-repeat key-downs
    // are passed through as-is (down=true again) -- callers using edge
    // detection (InputState::JustPressed) are unaffected either way.
    using KeyCallback = std::function<void(int vkCode, bool down)>;
    // The actual typed character (already handling shift/caps/layout),
    // unlike the raw virtual-key code -- used for the name-entry screen
    // (see MenuExecutable::OpenEditText). Includes the control characters
    // the Win32 WM_CHAR path folded in: 0x08 (backspace), 0x0D (enter).
    using CharCallback = std::function<void(wchar_t ch)>;

    // The window lost keyboard focus, so no key-up will arrive for anything
    // currently held. The host clears its held-key state here; without it the
    // game keeps walking forward after the window is left behind.
    using FocusLostCallback = std::function<void()>;

    // SK_DEBUG_SUITE (M68): called from inside Present(), immediately after
    // the game's Backbuffer has been scaled and blitted, with a drawing
    // surface at the window's real client resolution. Null by default.
    // NOTE: the debug suite is compiled out of the Vita build
    // (SK_DEBUG_SUITE=OFF, port/CMakeLists.txt), so this is stored but never
    // invoked here -- see SetOverlayCallback.
    using OverlayCallback = std::function<void(OverlaySurface&)>;

    Window(int clientWidth, int clientHeight, const std::wstring& title);
    ~Window();

    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    void SetKeyCallback(KeyCallback callback);
    void SetCharCallback(CharCallback callback);
    void SetFocusLostCallback(FocusLostCallback callback);
    // SK_DEBUG_SUITE (M68) -- see OverlayCallback above.
    void SetOverlayCallback(OverlayCallback callback);

    // Ends the run: sets the flag RunMessageLoop watches, the same thing the
    // Win32 path's WM_CLOSE did. For native code (QuitGame()) that needs to
    // end the program from outside the loop's own call stack.
    void Close();

    // Runs the event pump until the window is closed. Calls onIdle every
    // time no event was pending (i.e. every "frame").
    void RunMessageLoop(const IdleCallback& onIdle);

    // Presents the backbuffer, nearest-neighbour scaled to the client area.
    void Present(const Backbuffer& backbuffer);

    // SK_VITA diagnostics: SDL's name for the renderer that Present() is
    // actually driving ("GXM", "software", ...) with a GPU/SW suffix. Read
    // by the on-screen frame counter, which has ~29 characters of screen to
    // say it in and so cannot afford a sentence. Empty before SDL starts.
    const std::string& RendererName() const;

    // M129: the Direct3D 11 renderer's side of the frame (platform/win32/
    // d3d11_renderer.h). There is no Direct3D on the Vita, so this always
    // reports the GPU path unavailable and gpu() always returns null --
    // main.cpp then draws in software, which is the only path that exists
    // here. Kept so the call sites need no #ifdef of their own.
    bool SetGpuRenderer(bool on);
    bool GpuRendererActive() const;
    D3D11Renderer* gpu();
    const std::string& gpuError() const;
    bool PresentGpuScene(const Backbuffer& layer, const Backbuffer& under);

    // Whether this window is the one the user is using. A gamepad is read
    // whatever window has focus, so the game ignores it while it is in the
    // background, the same way it gets no keys. On the Vita there is only
    // ever one, so this tracks SDL's focus events and is true otherwise.
    bool IsForeground() const;

    // The Frame Rate setting's V-Sync pacing. SDL's present already blocks
    // on the display when the renderer was made with PRESENTVSYNC (which is
    // how this one is made), so there is nothing extra to wait for and this
    // returns false -- the caller falls back to its own timed rate, which
    // then costs nothing because the present is the wait.
    bool WaitForCompositor();

    // The client area's current size in pixels (0x0 while the window is
    // gone).
    void ClientSize(int* width, int* height) const;

    // Fullscreen is not a mode on the Vita -- the display is always the
    // whole screen -- so this only tracks the request, for main.cpp's
    // Aspect Ratio bookkeeping, and never resizes anything.
    void SetFullscreen(bool on);
    bool IsFullscreen() const;
    // The window is never maximized here (see SetClientSize).
    bool IsMaximized() const;
    // Resizes the windowed client area. A no-op while fullscreen, which on
    // the Vita is always.
    void SetClientSize(int width, int height);

    // The Win32 build asks Windows for a 1ms scheduler tick while a Frame
    // Rate above the original 25 is selected. The Vita's timer has no such
    // coarse default to work around, so this is a no-op kept only so
    // main.cpp's call site compiles unchanged.
    static void SetFineTimer(bool on);

    // Mouse look. While `on` (and the window has focus) SDL is put into
    // relative mouse motion and the motion since the last call accumulates
    // for TakeMouseDelta. On the Vita the "mouse" is the touchscreen through
    // SDL's touch-as-mouse device, so a drag turns the view; with no pointer
    // at all this simply never engages and the game behaves as it does with
    // mouse look off.
    void SetMouseLook(bool on);
    bool MouseLookActive() const;
    // The motion accumulated since the last call, in raw mouse counts
    // (+x right, +y down), and resets it. Both 0 while mouse look is off.
    void TakeMouseDelta(int* dx, int* dy);
    // The same, without resetting it -- what the frame loop adds to an
    // interpolated frame drawn between two ticks.
    void PeekMouseDelta(int* dx, int* dy) const;

    bool ShouldClose() const { return shouldClose_; }

    // Opaque pimpl -- public only so window.cpp can name/define it; callers
    // outside window.cpp still can't do anything with an incomplete type.
    struct Impl;

private:
    Impl* impl_;
    bool shouldClose_ = false;
};

}  // namespace sk
