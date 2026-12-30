#pragma once

// Thin multi-backend render abstraction used by SceneRenderer and the host programs.
//
// Backends: OpenGL 3.3 (default), Direct3D 11, Direct3D 12, Vulkan 1.1+.
// All backends share one RHI command model:
//   beginFrame -> [beginPass ... set state ... useProgram/uniformData/setTextureUnit/draw ... endPass]* ->
//   newFrameImGui (host) -> ImGui::NewFrame/Render (host) -> presentFrame
//
// TextureHandle values are backend-native and can be cast directly to ImTextureID
// (GL texture name / ID3D11ShaderResourceView* / D3D12 GPU descriptor handle / VkDescriptorSet).

#include "CoreBase/Math.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

struct ImDrawData;

namespace wce::rhi {

using TextureHandle = uint64_t;       // 0 = null; usable directly as ImTextureID
using RenderTargetHandle = uint32_t;  // 0 = backbuffer (window)
using ProgramHandle = uint32_t;       // 0 = invalid
using BufferHandle = uint32_t;        // 0 = invalid

enum class Backend : uint8_t { OpenGL = 0, D3D11, D3D12, Vulkan };

enum class Program : uint8_t {
    Terrain = 0,
    Entity,
    Shadow,
    Skinned,
    SkinnedShadow,
    FxQuad,
    Sky,
    Post,
    EntityInstanced,
    Count
};

enum class VertexFormat : uint8_t { Simple = 0, Skinned, Terrain, FxQuad, SimpleInstanced };

enum class TextureFormat : uint8_t { Rgba8 = 0, R8 };

enum class BlendMode : uint8_t { None = 0, Alpha, Additive };

enum class SamplerKind : uint8_t {
    LinearRepeat = 0,  // terrain / tiling textures (linear mip + repeat)
    LinearClamp = 1,   // UI / model / post-process textures (linear + clamp)
    PointClamp = 2     // shadow map depth (nearest + clamp)
};

// ---- Backend selection helpers ----
const char* BackendName(Backend b) noexcept;              // "OpenGL" / "D3D11" / "D3D12" / "Vulkan"
bool ParseBackendName(std::string_view name, Backend& out) noexcept;
// Priority: --backend <name> / --backend=<name> on the command line, then WCE_BACKEND env var, else OpenGL.
Backend ResolveBackendFromArgs(int argc, char** argv) noexcept;
// Copies argv without "--backend <name>" / "--backend=<name>" entries; outArgv needs room for argc+1 pointers.
int FilterBackendArgs(int argc, char** argv, char** outArgv) noexcept;

struct PassDesc {
    RenderTargetHandle target = 0;  // 0 = backbuffer
    int width = 0;
    int height = 0;
    bool clearColor = true;
    bool clearDepth = true;
    float color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    float depth = 1.0f;
};

class IRenderDevice {
public:
    virtual ~IRenderDevice() = default;

    virtual Backend backend() const noexcept = 0;
    virtual const char* backendLabel() const noexcept = 0;  // human readable, e.g. "Direct3D 11"

    // Creates queues/swapchain/ImGui renderer backend. nativeWindow is a GLFWwindow*.
    // When an ImGui context exists its renderer backend + GLFW backend are initialised here.
    virtual bool init(void* nativeWindow, int width, int height) = 0;
    virtual void shutdown() = 0;

    // ---- Frame lifecycle ----
    // Starts a new frame and (re)acquires the backbuffer at width x height:
    //  - records nothing yet, but resets per-frame command/descriptor state
    //  - recreates the swapchain if the size changed
    virtual void beginFrame(int width, int height, const float clearColor[4]) = 0;
    // Calls the ImGui renderer NewFrame + ImGui_ImplGlfw_NewFrame (no-op without ImGui context).
    virtual void newFrameImGui() = 0;
    // Finishes the pending command list: draws ImGuiDrawData on the backbuffer, presents, (captures).
    virtual void presentFrame(ImDrawData* drawData) = 0;
    virtual bool hasImGui() const noexcept = 0;
    virtual void setVSync(bool enabled) { (void)enabled; }

    // Coalesces out-of-frame resource uploads (startup art pack / terrain rebuilds) into a single
    // GPU submit + fence wait on explicit backends (D3D12/Vulkan) instead of one stall per resource.
    virtual void beginResourceUploadBatch() {}
    virtual void endResourceUploadBatch() {}

    // ---- Offscreen capture (used by the regression screenshot tool) ----
    // Capture reads back the backbuffer right before present; rows are returned bottom-up
    // (GL glReadPixels convention) for every backend.
    virtual void requestCapture() = 0;
    virtual bool fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) = 0;

    // ---- Programs & uniforms ----
    virtual ProgramHandle program(Program p) const noexcept = 0;
    virtual void* uniformData(ProgramHandle prog) noexcept = 0;  // CPU staging struct (see RenderUniforms.hpp)
    virtual void useProgram(ProgramHandle prog) = 0;
    virtual void setTextureUnit(int unit, TextureHandle tex) = 0;  // unit 0..15
    virtual void setBlend(BlendMode mode) = 0;
    virtual void setDepthTest(bool enabled) = 0;
    virtual void setDepthWrite(bool enabled) = 0;
    virtual void draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) = 0;
    // GPU-instanced draw using per-instance stream data (e.g., EntityInstanceData, 96 B/instance).
    virtual void drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                               const void* instanceData, size_t instanceStride, uint32_t instanceCount) = 0;

    // ---- Buffers ----
    virtual BufferHandle createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) = 0;
    virtual BufferHandle createIndexBuffer(const void* data, size_t bytes) = 0;
    virtual void destroyVertexBuffer(BufferHandle h) = 0;
    virtual void destroyIndexBuffer(BufferHandle h) = 0;

    // ---- Textures (RGBA8 or single-channel R8, row 0 = top) ----
    virtual TextureHandle createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                        TextureFormat format = TextureFormat::Rgba8) = 0;
    // Updates pixel data in the texture's creation format; returns the (possibly recreated) texture handle.
    virtual TextureHandle updateTexture(TextureHandle tex, int width, int height, const void* pixels) = 0;
    virtual void destroyTexture(TextureHandle tex) = 0;

    // ---- Render targets ----
    virtual RenderTargetHandle createRenderTarget(int width, int height) = 0;  // RGBA8 color + depth
    virtual void destroyRenderTarget(RenderTargetHandle rt) = 0;
    virtual TextureHandle renderTargetTexture(RenderTargetHandle rt) const = 0;
    virtual RenderTargetHandle createShadowTarget(int size) = 0;  // depth-only target
    virtual void destroyShadowTarget(RenderTargetHandle rt) = 0;
    virtual TextureHandle shadowTargetTexture(RenderTargetHandle rt) const = 0;

    // ---- Passes ----
    virtual bool beginPass(const PassDesc& desc) = 0;
    virtual void endPass() = 0;
};

std::unique_ptr<IRenderDevice> CreateRenderDevice(Backend backend);

} // namespace wce::rhi