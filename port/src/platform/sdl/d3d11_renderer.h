#pragma once

// The Direct3D 11 renderer's *declaration*, shared with the Windows build.
//
// The class itself carries no Windows types -- only its implementation
// (platform/win32/d3d11_renderer.cpp) does -- so there is one declaration
// and two implementations, and they cannot drift apart: this build links
// platform/sdl/d3d11_renderer.cpp instead, which is a stub that reports
// "not available" for every entry point. main.cpp therefore never reaches
// the GPU path (Window::SetGpuRenderer returns false and window.gpu()
// returns null) and draws entirely in software, which is the only path
// that exists on the Vita.
//
// Kept rather than #ifdef'd out of main.cpp because the call sites are
// woven through the frame loop (drawGameplayFrameGpu and friends) and
// paying for one always-false branch is far cheaper than a second
// vocabulary for the same frame.

#include "platform/win32/d3d11_renderer.h"
