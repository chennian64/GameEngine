#include "RenderCore/RenderDevice.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace wce::rhi {

std::unique_ptr<IRenderDevice> CreateGLRenderDevice();
std::unique_ptr<IRenderDevice> CreateD3D11RenderDevice();
std::unique_ptr<IRenderDevice> CreateD3D12RenderDevice();
std::unique_ptr<IRenderDevice> CreateVulkanRenderDevice();

const char* BackendName(Backend b) noexcept {
    switch (b) {
        case Backend::OpenGL: return "OpenGL";
        case Backend::D3D11: return "D3D11";
        case Backend::D3D12: return "D3D12";
        case Backend::Vulkan: return "Vulkan";
    }
    return "OpenGL";
}

static std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

bool ParseBackendName(std::string_view name, Backend& out) noexcept {
    const std::string l = ToLowerAscii(name);
    if (l == "gl" || l == "opengl" || l == "opengl3" || l == "ogl" || l == "gl33") { out = Backend::OpenGL; return true; }
    if (l == "d3d11" || l == "dx11" || l == "directx11" || l == "direct3d11") { out = Backend::D3D11; return true; }
    if (l == "d3d12" || l == "dx12" || l == "directx12" || l == "direct3d12") { out = Backend::D3D12; return true; }
    if (l == "vk" || l == "vulkan") { out = Backend::Vulkan; return true; }
    return false;
}

Backend ResolveBackendFromArgs(int argc, char** argv) noexcept {
    for (int i = 1; i < argc; ++i) {
        const char* a = argv[i];
        if (!a) continue;
        const char* value = nullptr;
        if (std::strcmp(a, "--backend") == 0 && i + 1 < argc) {
            value = argv[i + 1];
        } else if (std::strncmp(a, "--backend=", 10) == 0) {
            value = a + 10;
        }
        if (!value) continue;
        Backend b;
        if (ParseBackendName(value, b)) return b;
        std::fprintf(stderr, "[RenderCore] unknown --backend '%s' (expected gl | d3d11 | d3d12 | vulkan)\n", value);
    }
    if (const char* env = std::getenv("WCE_BACKEND"); env && *env) {
        Backend b;
        if (ParseBackendName(env, b)) return b;
        std::fprintf(stderr, "[RenderCore] unknown WCE_BACKEND '%s' (expected gl | d3d11 | d3d12 | vulkan)\n", env);
    }
    return Backend::OpenGL;
}

int FilterBackendArgs(int argc, char** argv, char** outArgv) noexcept {
    int n = 0;
    for (int i = 0; i < argc; ++i) {
        const char* a = argv[i];
        if (i > 0 && a) {
            if (std::strcmp(a, "--backend") == 0) {
                if (i + 1 < argc) ++i;
                continue;
            }
            if (std::strncmp(a, "--backend=", 10) == 0) continue;
        }
        outArgv[n++] = argv[i];
    }
    outArgv[n] = nullptr;
    return n;
}

std::unique_ptr<IRenderDevice> CreateRenderDevice(Backend backend) {
    switch (backend) {
        case Backend::OpenGL: return CreateGLRenderDevice();
        case Backend::D3D11: return CreateD3D11RenderDevice();
        case Backend::D3D12: return CreateD3D12RenderDevice();
        case Backend::Vulkan: return CreateVulkanRenderDevice();
    }
    return nullptr;
}

} // namespace wce::rhi