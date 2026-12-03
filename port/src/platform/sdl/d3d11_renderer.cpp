#include "platform/sdl/d3d11_renderer.h"

// The stub implementation behind platform/sdl/d3d11_renderer.h. Every
// entry point answers the same way: there is no Direct3D 11 on this
// platform, so nothing can be created, drawn or presented. The methods
// still have to exist because main.cpp references them in code that is
// only ever *reached* when the GPU path is active -- and it never is,
// because Window::SetGpuRenderer() in platform/sdl/window.cpp returns
// false before any of this can be asked for a device.

namespace sk {

struct D3D11Renderer::Impl {
    std::string error = "Direct3D 11 is not available on this platform";
    std::string adapter;  // no adapter to name
};

D3D11Renderer::D3D11Renderer() : impl_(new Impl()) {}

D3D11Renderer::~D3D11Renderer() { delete impl_; }

bool D3D11Renderer::ready() const { return false; }

const std::string& D3D11Renderer::lastError() const { return impl_->error; }

const std::string& D3D11Renderer::adapterName() const { return impl_->adapter; }

bool D3D11Renderer::hasWindow() const { return false; }

D3D11Renderer::Stats D3D11Renderer::lastStats() const { return Stats{}; }

bool D3D11Renderer::Init(bool /*warp*/) { return false; }

bool D3D11Renderer::AttachWindow(void* /*hwnd*/) { return false; }

void D3D11Renderer::DetachWindow() {}

void D3D11Renderer::FlushCaches() {}

bool D3D11Renderer::DrawScene(const GpuFrame& /*frame*/, Filter /*filter*/) { return false; }

bool D3D11Renderer::ReadScene(std::vector<uint32_t>& /*pixels*/, int* width, int* height) {
    if (width) *width = 0;
    if (height) *height = 0;
    return false;
}

bool D3D11Renderer::PresentBackbuffer(const Backbuffer& /*frame*/,
                                      const GdiOverlay& /*overlay*/) {
    return false;
}

bool D3D11Renderer::PresentScene(const Backbuffer& /*layer*/, const Backbuffer& /*under*/,
                                 const GdiOverlay& /*overlay*/) {
    return false;
}

}  // namespace sk
