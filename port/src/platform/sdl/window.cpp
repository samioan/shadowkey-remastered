#include "platform/sdl/window.h"

#include <cstdio>
#include <cstdint>
#include <string>
#include <vector>

#include "engine/pc_key_map.h"
#include "graphics/viewport.h"

#include <SDL.h>

// The SDL2 platform layer. See window.h for what this class is and why it
// exists alongside platform/win32/window.cpp -- the interface is identical,
// only the host underneath differs.

namespace sk {

namespace {

// SDL scancode -> the Windows virtual-key code the engine's key map speaks.
//
// This is the one place the two vocabularies meet. engine/pc_key_map.h is
// the single source of truth for "which N-Gage key is this physical key",
// and it is written in VK codes because that is what the original port (and
// the user's own N-Gage-emulator binding sheet) was written against -- so
// rather than fork that table, the scancode is translated into it here.
// Anything with no VK equivalent returns 0 and is dropped: it is not a key
// the game has a slot for.
//
// Letters and digits need no table at all -- a Windows VK code for 'W' *is*
// 'W' -- so the only real mapping is the punctuation, the keypad and the
// navigation cluster.
int ScancodeToVk(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) {
        return 'A' + (sc - SDL_SCANCODE_A);
    }
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) {
        return '1' + (sc - SDL_SCANCODE_1);
    }
    if (sc == SDL_SCANCODE_0) return '0';
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) {
        return VK_NUMPAD1 + (sc - SDL_SCANCODE_KP_1);
    }
    switch (sc) {
        case SDL_SCANCODE_KP_0: return VK_NUMPAD0;
        case SDL_SCANCODE_KP_ENTER: return VK_RETURN;
        case SDL_SCANCODE_KP_PERIOD: return VK_DECIMAL;
        case SDL_SCANCODE_RETURN: return VK_RETURN;
        case SDL_SCANCODE_ESCAPE: return VK_ESCAPE;
        case SDL_SCANCODE_BACKSPACE: return VK_BACK;
        case SDL_SCANCODE_TAB: return VK_TAB;
        case SDL_SCANCODE_SPACE: return VK_SPACE;
        case SDL_SCANCODE_UP: return VK_UP;
        case SDL_SCANCODE_DOWN: return VK_DOWN;
        case SDL_SCANCODE_LEFT: return VK_LEFT;
        case SDL_SCANCODE_RIGHT: return VK_RIGHT;
        // The N-Gage sheet's punctuation, so the multiplayer address line
        // (main.cpp's mpAddressKey) can be typed: '-' and '.' unshifted,
        // ':' as shifted ';' -- which is exactly VK_OEM_1 on the US layout.
        case SDL_SCANCODE_MINUS: return VK_OEM_MINUS;
        case SDL_SCANCODE_PERIOD: return VK_OEM_PERIOD;
        case SDL_SCANCODE_SEMICOLON: return VK_OEM_1;
        default: return 0;
    }
}

// UTF-8 -> code point, for SDL_TEXTINPUT. The game's alphabet is ASCII, so
// anything outside the BMP is dropped rather than mangled.
uint32_t NextUtf8(const char** p) {
    const unsigned char* s = reinterpret_cast<const unsigned char*>(*p);
    if (!s[0]) return 0;
    uint32_t cp = 0;
    int extra = 0;
    if (s[0] < 0x80) {
        cp = s[0];
    } else if ((s[0] & 0xE0) == 0xC0) {
        cp = s[0] & 0x1F;
        extra = 1;
    } else if ((s[0] & 0xF0) == 0xE0) {
        cp = s[0] & 0x0F;
        extra = 2;
    } else if ((s[0] & 0xF8) == 0xF0) {
        cp = s[0] & 0x07;
        extra = 3;
    } else {
        ++s;
        *p = reinterpret_cast<const char*>(s);
        return 0xFFFD;
    }
    for (int i = 1; i <= extra; ++i) {
        if ((s[i] & 0xC0) != 0x80) {
            *p = reinterpret_cast<const char*>(s + i);
            return 0xFFFD;
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *p = reinterpret_cast<const char*>(s + extra + 1);
    return cp;
}

}  // namespace

struct Window::Impl {
    SDL_Window* window = nullptr;
    SDL_Renderer* renderer = nullptr;
    // The backbuffer as a streaming texture, recreated whenever the frame
    // changes shape (the Resolution and Aspect Ratio settings can both do
    // that between frames).
    SDL_Texture* frame = nullptr;
    int frameWidth = 0;
    int frameHeight = 0;
    // Set when the renderer has no RGB565 texture support: the frame then
    // goes up as 32-bit, widened once per present (same trade the Win32 GDI
    // path makes for a high-resolution frame -- see platform/win32/
    // window.cpp). Empty until that happens.
    bool frameIs32 = false;
    std::vector<uint32_t> wide;
    // SDL's own idea of what the renderer below turned out to be -- see
    // Window::RendererName().
    std::string rendererName;

    // The size asked for at construction, used only while the real window
    // does not exist so ClientSize() never reports a dead 0x0 to code that
    // divides by it.
    int fallbackWidth = 0;
    int fallbackHeight = 0;

    bool closed = false;
    bool foreground = true;
    bool fullscreen = true;  // always, on the Vita

    Window::KeyCallback keyCallback;
    Window::CharCallback charCallback;
    Window::FocusLostCallback focusLostCallback;
    Window::OverlayCallback overlayCallback;
    bool overlayWarned = false;

    // Mouse look -- see window.h.
    bool mouseLook = false;
    long mouseDx = 0;
    long mouseDy = 0;
};

Window::Window(int clientWidth, int clientHeight, const std::wstring& title) {
    impl_ = new Impl();
    impl_->fallbackWidth = clientWidth;
    impl_->fallbackHeight = clientHeight;

    // This port provides its own main(); SDL must not expect to find
    // SDL_main's wrapper (SDL_main.h would otherwise have renamed it, and
    // SDL would refuse to initialize before SDL_SetMainReady).
    SDL_SetMainReady();
    // Nearest-neighbour only: the whole point of the presentation is that
    // 176x208 pixel art stays blocky when it is scaled up.
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        std::printf("shadowkey-port: SDL_Init failed: %s\n", SDL_GetError());
        return;  // every method below degrades to a no-op; no screen, no input
    }

    // On the Vita the window *is* the display: created at the display's own
    // mode and fullscreen, so ClientSize() reports the real 960x544 and
    // Present() has the whole panel to letterbox into.
    SDL_DisplayMode mode{};
    int width = clientWidth;
    int height = clientHeight;
    Uint32 flags = SDL_WINDOW_SHOWN;
    if (SDL_GetCurrentDisplayMode(0, &mode) == 0 && mode.w > 0 && mode.h > 0) {
        width = mode.w;
        height = mode.h;
    }
    flags |= SDL_WINDOW_FULLSCREEN;

    // std::wstring in, UTF-8 out. The title is a literal in main.cpp and
    // therefore pure ASCII; this is the general conversion anyway.
    std::string utf8;
    utf8.reserve(title.size());
    for (wchar_t c : title) {
        const uint32_t cp = static_cast<uint32_t>(c);
        if (cp < 0x80) {
            utf8.push_back(static_cast<char>(cp));
        } else if (cp < 0x800) {
            utf8.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            utf8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            utf8.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            utf8.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            utf8.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    impl_->window = SDL_CreateWindow(utf8.c_str(), SDL_WINDOWPOS_CENTERED,
                                     SDL_WINDOWPOS_CENTERED, width, height, flags);
    if (!impl_->window) {
        // Fullscreen can be refused (a desktop build of this layer, say);
        // try again as an ordinary window rather than running blind.
        std::printf("shadowkey-port: fullscreen window failed (%s) -- retrying windowed\n",
                    SDL_GetError());
        impl_->window = SDL_CreateWindow(utf8.c_str(), SDL_WINDOWPOS_CENTERED,
                                         SDL_WINDOWPOS_CENTERED, clientWidth, clientHeight,
                                         SDL_WINDOW_SHOWN | SDL_WINDOW_RESIZABLE);
        impl_->fullscreen = false;
    }
    if (!impl_->window) {
        std::printf("shadowkey-port: SDL_CreateWindow failed: %s\n", SDL_GetError());
        return;
    }

    // Hardware (the Vita's GXM renderer), V-Sync on: the present is then
    // the frame wait, which is what the Frame Rate setting's V-Sync row
    // asks for and a harmless ceiling for every other row. Software is the
    // fallback, which on the Vita is slow but still draws.
    impl_->renderer = SDL_CreateRenderer(impl_->window, -1,
                                         SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!impl_->renderer) {
        impl_->renderer = SDL_CreateRenderer(impl_->window, -1, SDL_RENDERER_ACCELERATED);
    }
    if (!impl_->renderer) {
        impl_->renderer = SDL_CreateRenderer(impl_->window, -1, 0);
    }
    if (!impl_->renderer) {
        std::printf("shadowkey-port: SDL_CreateRenderer failed: %s\n", SDL_GetError());
        return;
    }

    // Which one it actually got -- the frame counter shows this on screen,
    // because "software" here means every present is a CPU copy and that is
    // worth knowing before blaming anything else.
    {
        SDL_RendererInfo rinfo{};
        if (SDL_GetRendererInfo(impl_->renderer, &rinfo) == 0 && rinfo.name) {
            impl_->rendererName = rinfo.name;
            impl_->rendererName += (rinfo.flags & SDL_RENDERER_ACCELERATED) ? " GPU" : " SW";
        }
    }

    // Character input. Without this SDL emits no SDL_TEXTINPUT, and the
    // name-entry screen (and the multiplayer address line) would have
    // nothing to read. The Vita has no keyboard of its own, but SDL's HID
    // keyboard driver feeds this too, and a desktop build of the layer
    // needs it either way.
    SDL_StartTextInput();
}

Window::~Window() {
    if (impl_) {
        if (impl_->frame) SDL_DestroyTexture(impl_->frame);
        if (impl_->renderer) SDL_DestroyRenderer(impl_->renderer);
        if (impl_->window) SDL_DestroyWindow(impl_->window);
        // Deliberately no SDL_Quit(): AudioEngine owns the audio subsystem
        // and is destroyed *after* this window (it is declared earlier in
        // main()), so tearing SDL down here would close its device out from
        // under it. The process is exiting anyway.
        delete impl_;
    }
}

void Window::SetKeyCallback(KeyCallback callback) { impl_->keyCallback = std::move(callback); }

void Window::SetCharCallback(CharCallback callback) { impl_->charCallback = std::move(callback); }

void Window::SetFocusLostCallback(FocusLostCallback callback) {
    impl_->focusLostCallback = std::move(callback);
}

// SK_DEBUG_SUITE (M68). Stored so the call site compiles, but never run:
// the debug suite is off in this build (port/CMakeLists.txt forces
// SK_DEBUG_SUITE=OFF for the Vita) and drawing it would need a text
// renderer this layer does not have. Say so once rather than silently
// dropping the console if someone turns the suite back on.
void Window::SetOverlayCallback(OverlayCallback callback) {
    impl_->overlayCallback = std::move(callback);
    if (impl_->overlayCallback && !impl_->overlayWarned) {
        impl_->overlayWarned = true;
        std::printf("shadowkey-port: the debug overlay is not drawn by the SDL backend\n");
    }
}

bool Window::IsForeground() const { return impl_->foreground; }

bool Window::WaitForCompositor() {
    // Nothing to wait for: the renderer was made with PRESENTVSYNC, so the
    // present above already blocked on the display. See window.h.
    return false;
}

void Window::ClientSize(int* width, int* height) const {
    int w = impl_->fallbackWidth;
    int h = impl_->fallbackHeight;
    if (impl_->window) SDL_GetWindowSize(impl_->window, &w, &h);
    if (width) *width = w;
    if (height) *height = h;
}

void Window::SetFullscreen(bool on) {
    // On the Vita this is a request with nowhere to go -- the display is
    // always the whole screen -- but the flag is what main.cpp's Aspect
    // Ratio bookkeeping reads, and a desktop build of this layer really can
    // switch, so ask SDL and only believe the answer.
    if (!impl_->window) {
        impl_->fullscreen = on;
        return;
    }
    if (on == impl_->fullscreen) return;
    if (SDL_SetWindowFullscreen(impl_->window, on ? SDL_WINDOW_FULLSCREEN : 0) == 0) {
        impl_->fullscreen = on;
    }
}

bool Window::IsFullscreen() const { return impl_->fullscreen; }

bool Window::IsMaximized() const { return false; }

void Window::SetClientSize(int, int) {
    // Ignored: fullscreen, which here is permanent. main.cpp resizes only
    // when it is not fullscreen, so this is a belt-and-braces no-op rather
    // than a path that gets exercised.
}

void Window::SetFineTimer(bool) {
    // No Win32 scheduler tick to ask for -- see window.h.
}

void Window::SetMouseLook(bool on) {
    on = on && impl_->foreground && impl_->window != nullptr;
    if (on == impl_->mouseLook) return;
    if (on) {
        if (SDL_SetRelativeMouseMode(SDL_TRUE) != 0) {
            // No relative pointer here (the Vita reports its touchscreen as
            // an absolute device), so mouse look cannot engage at all and
            // the game behaves exactly as it does with the setting off.
            impl_->mouseLook = false;
            return;
        }
        impl_->mouseLook = true;
        impl_->mouseDx = impl_->mouseDy = 0;
    } else {
        impl_->mouseLook = false;
        impl_->mouseDx = impl_->mouseDy = 0;
        SDL_SetRelativeMouseMode(SDL_FALSE);
    }
}

bool Window::MouseLookActive() const { return impl_->mouseLook; }

void Window::TakeMouseDelta(int* dx, int* dy) {
    PeekMouseDelta(dx, dy);
    impl_->mouseDx = impl_->mouseDy = 0;
}

void Window::PeekMouseDelta(int* dx, int* dy) const {
    if (dx) *dx = impl_->mouseLook ? static_cast<int>(impl_->mouseDx) : 0;
    if (dy) *dy = impl_->mouseLook ? static_cast<int>(impl_->mouseDy) : 0;
}

void Window::Close() {
    // The Win32 path posted WM_CLOSE, which set the flag the pump watches.
    // Same two flags, set directly: there is no queue to post through.
    impl_->closed = true;
    shouldClose_ = true;
}

void Window::RunMessageLoop(const IdleCallback& onIdle) {
    while (impl_ && !impl_->closed) {
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            switch (event.type) {
                case SDL_QUIT:
                    impl_->closed = true;
                    break;

                case SDL_KEYDOWN:
                case SDL_KEYUP: {
                    const SDL_Scancode sc = event.key.keysym.scancode;
                    const int vk = ScancodeToVk(sc);
                    if (vk == 0) break;
                    const bool down = event.type == SDL_KEYDOWN;
                    if (impl_->keyCallback) impl_->keyCallback(vk, down);
                    // WM_CHAR carried these two as characters and SDL does
                    // not (it sends only printable text), but the name
                    // entry and the address line read them from the char
                    // callback -- so put them back, in the same order the
                    // Win32 pump produced them: key first, then char.
                    if (down && impl_->charCallback) {
                        if (sc == SDL_SCANCODE_BACKSPACE) {
                            impl_->charCallback(0x08);
                        } else if (sc == SDL_SCANCODE_RETURN ||
                                   sc == SDL_SCANCODE_KP_ENTER) {
                            impl_->charCallback(0x0D);
                        }
                    }
                    break;
                }

                case SDL_TEXTINPUT: {
                    if (!impl_->charCallback) break;
                    const char* p = event.text.text;
                    while (*p) {
                        const uint32_t cp = NextUtf8(&p);
                        if (cp == 0) break;
                        if (cp <= 0xFFFF) impl_->charCallback(static_cast<wchar_t>(cp));
                    }
                    break;
                }

                // The right-hand attack is bound to the left mouse button on
                // the PC (engine/pc_key_map.h, VK_LBUTTON) and delivered
                // through the *key* callback there too, so a tap on the
                // touchscreen -- SDL reports it as a mouse device -- reaches
                // the same single table with no second input path.
                case SDL_MOUSEBUTTONDOWN:
                case SDL_MOUSEBUTTONUP:
                    if (event.button.button != SDL_BUTTON_LEFT) break;
                    if (impl_->keyCallback) {
                        impl_->keyCallback(VK_LBUTTON, event.type == SDL_MOUSEBUTTONDOWN);
                    }
                    break;

                case SDL_MOUSEMOTION:
                    if (impl_->mouseLook) {
                        impl_->mouseDx += event.motion.xrel;
                        impl_->mouseDy += event.motion.yrel;
                    }
                    break;

                case SDL_WINDOWEVENT:
                    switch (event.window.event) {
                        case SDL_WINDOWEVENT_FOCUS_LOST:
                        case SDL_WINDOWEVENT_MINIMIZED:
                            // No key-up will arrive for anything held -- the
                            // host has to be told, or the game keeps walking.
                            if (impl_->mouseLook) {
                                impl_->mouseLook = false;
                                impl_->mouseDx = impl_->mouseDy = 0;
                                SDL_SetRelativeMouseMode(SDL_FALSE);
                            }
                            impl_->foreground = false;
                            if (impl_->focusLostCallback) impl_->focusLostCallback();
                            break;
                        case SDL_WINDOWEVENT_FOCUS_GAINED:
                        case SDL_WINDOWEVENT_RESTORED:
                            impl_->foreground = true;
                            break;
                        case SDL_WINDOWEVENT_SIZE_CHANGED:
                            impl_->fallbackWidth = event.window.data1;
                            impl_->fallbackHeight = event.window.data2;
                            break;
                        default:
                            break;
                    }
                    break;

                default:
                    break;
            }
        }
        if (impl_->closed) break;
        if (onIdle) onIdle();
        // Same reason as Win32's 1ms message wait: the tick callback returns
        // immediately whenever the fixed 40ms tick is not due, so without a
        // short sleep the loop spins a core flat out between frames.
        SDL_Delay(1);
    }
    shouldClose_ = true;
}

bool Window::SetGpuRenderer(bool) {
    // No Direct3D on the Vita -- see window.h. main.cpp prints gpuError()
    // once, marks the Renderer row unavailable and keeps drawing in
    // software, which is the only path that exists here.
    return false;
}

bool Window::GpuRendererActive() const { return false; }

D3D11Renderer* Window::gpu() { return nullptr; }

const std::string& Window::gpuError() const {
    static const std::string kReason = "Direct3D 11 is not available on this platform";
    return kReason;
}

bool Window::PresentGpuScene(const Backbuffer&, const Backbuffer&) { return false; }

void Window::Present(const Backbuffer& backbuffer) {
    if (!impl_->renderer || !impl_->window) return;
    const int srcW = backbuffer.width();
    const int srcH = backbuffer.height();
    if (srcW <= 0 || srcH <= 0) return;

    int destW = 0;
    int destH = 0;
    ClientSize(&destW, &destH);
    if (destW <= 0 || destH <= 0) return;  // nothing to draw into

    // (Re)build the streaming texture when the frame changes shape -- the
    // Resolution and Aspect Ratio settings both can, mid-run.
    if (!impl_->frame || impl_->frameWidth != srcW || impl_->frameHeight != srcH) {
        if (impl_->frame) SDL_DestroyTexture(impl_->frame);
        impl_->frame = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_RGB565,
                                         SDL_TEXTUREACCESS_STREAMING, srcW, srcH);
        impl_->frameIs32 = false;
        if (!impl_->frame) {
            impl_->frame = SDL_CreateTexture(impl_->renderer, SDL_PIXELFORMAT_ARGB8888,
                                             SDL_TEXTUREACCESS_STREAMING, srcW, srcH);
            impl_->frameIs32 = impl_->frame != nullptr;
        }
        impl_->frameWidth = srcW;
        impl_->frameHeight = srcH;
        if (!impl_->frame) {
            std::printf("shadowkey-port: no streaming texture: %s\n", SDL_GetError());
            return;
        }
    }

    if (impl_->frameIs32) {
        impl_->wide.resize(static_cast<size_t>(srcW) * srcH);
        const uint16_t* in = backbuffer.Data();
        uint32_t* out = impl_->wide.data();
        for (size_t i = 0, n = impl_->wide.size(); i < n; ++i) {
            const uint32_t c = in[i];
            const uint32_t r = (c >> 11) & 0x1f, g = (c >> 5) & 0x3f, b = c & 0x1f;
            out[i] = 0xFF000000u | ((r << 3 | r >> 2) << 16) | ((g << 2 | g >> 4) << 8) |
                     (b << 3 | b >> 2);
        }
        SDL_UpdateTexture(impl_->frame, nullptr, impl_->wide.data(), srcW * 4);
    } else {
        SDL_UpdateTexture(impl_->frame, nullptr, backbuffer.Data(), srcW * 2);
    }

    // Letterbox, exactly as the Win32 present does it: the frame keeps the
    // device's own aspect at any window shape, centred, and everything left
    // over is black (graphics/viewport.h). Clearing the whole target is the
    // bars -- cheaper and less flicker-prone than four fill rects, and it
    // covers a strip freshly exposed by a resize on the very next present.
    SDL_SetRenderDrawColor(impl_->renderer, 0, 0, 0, 255);
    SDL_RenderClear(impl_->renderer);

    // The shape is the frame's own, at the native height: 176x208 for a
    // native frame and wider for one the Aspect Ratio setting widened -- the
    // same arithmetic as platform/win32/window.cpp, so both backends put
    // the picture in exactly the same place.
    const int logicalWidth =
        srcH > 0 ? srcW * Backbuffer::kHeight / srcH : Backbuffer::kWidth;
    const Viewport view = FitPreservingAspect(destW, destH, logicalWidth, Backbuffer::kHeight);
    SDL_Rect dst{view.x, view.y, view.width, view.height};
    SDL_RenderCopy(impl_->renderer, impl_->frame, nullptr, &dst);

    // SK_DEBUG_SUITE's overlay would go here -- see SetOverlayCallback.
    SDL_RenderPresent(impl_->renderer);
}

const std::string& Window::RendererName() const {
    static const std::string kNone = "(no renderer)";
    return (impl_ && !impl_->rendererName.empty()) ? impl_->rendererName : kNone;
}

}  // namespace sk
