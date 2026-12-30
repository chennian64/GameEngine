// Direct3D 11 render device. Uses the shared HLSL shaders compiled to SM5.0 DXBC (fxc) and
// ImGui's DX11 backend.

#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "RenderDeviceUtil.hpp"
#include "CoreBase/Logger.hpp"

#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_dx11.h>

#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "shader_blobs_d3d11.inc"

namespace wce::rhi {
namespace {

template <class T>
void SafeRelease(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

constexpr int kNumPrograms = static_cast<int>(Program::Count);

uint32_t ProgramUniformSize(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return sizeof(TerrainUniforms);
        case Program::Entity: return sizeof(EntityUniforms);
        case Program::Shadow: return sizeof(ShadowUniforms);
        case Program::Skinned: return sizeof(SkinnedUniforms);
        case Program::SkinnedShadow: return sizeof(SkinnedShadowUniforms);
        case Program::FxQuad: return sizeof(FxQuadUniforms);
        case Program::Sky: return sizeof(SkyUniforms);
        case Program::Post: return sizeof(PostUniforms);
        case Program::EntityInstanced: return sizeof(EntityInstancedUniforms);
        default: return 0;
    }
}

int ProgramTextureCount(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return 16;
        case Program::Skinned: return 4;
        case Program::FxQuad: return 1;
        case Program::Post: return 1;
        default: return 0;
    }
}

struct D3D11Program {
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11Buffer* cb = nullptr;
    uint32_t cbSize = 0;
    std::vector<uint8_t> cpu;
    int texUnits = 0;
};

struct D3D11Tex {
    ID3D11Texture2D* tex = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    int w = 0;
    int h = 0;
    SamplerKind sampler = SamplerKind::LinearClamp;
    bool mipmap = false;
    TextureFormat format = TextureFormat::Rgba8;
};

struct D3D11Target {
    D3D11Tex color;
    ID3D11RenderTargetView* rtv = nullptr;
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    D3D11Tex depthTex;  // shadow only (srv)
    int w = 0;
    int h = 0;
    bool shadow = false;
};

struct D3D11VB {
    ID3D11Buffer* buf = nullptr;
    UINT stride = 0;
    VertexFormat fmt = VertexFormat::Simple;
};

class D3D11RenderDevice final : public IRenderDevice {
public:
    ~D3D11RenderDevice() override { shutdown(); }

    Backend backend() const noexcept override { return Backend::D3D11; }
    const char* backendLabel() const noexcept override { return "Direct3D 11"; }

    bool init(void* nativeWindow, int width, int height) override;
    void shutdown() override;

    void beginFrame(int width, int height, const float clearColor[4]) override;
    void newFrameImGui() override;
    void presentFrame(ImDrawData* drawData) override;
    bool hasImGui() const noexcept override { return imGuiInited_; }

    void requestCapture() override { captureRequested_ = true; }
    bool fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) override;

    ProgramHandle program(Program p) const noexcept override { return static_cast<ProgramHandle>(p) + 1; }
    void* uniformData(ProgramHandle prog) noexcept override;
    void useProgram(ProgramHandle prog) override;
    void setTextureUnit(int unit, TextureHandle tex) override;
    void setBlend(BlendMode mode) override { blend_ = mode; }
    void setDepthTest(bool enabled) override { depthTest_ = enabled; }
    void setDepthWrite(bool enabled) override { depthWrite_ = enabled; }
    void draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) override;
    void drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                       const void* instanceData, size_t instanceStride, uint32_t instanceCount) override;

    BufferHandle createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) override;
    BufferHandle createIndexBuffer(const void* data, size_t bytes) override;
    void destroyVertexBuffer(BufferHandle h) override;
    void destroyIndexBuffer(BufferHandle h) override;

    TextureHandle createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                TextureFormat format = TextureFormat::Rgba8) override;
    TextureHandle updateTexture(TextureHandle tex, int width, int height, const void* pixels) override;
    void destroyTexture(TextureHandle tex) override;

    RenderTargetHandle createRenderTarget(int width, int height) override;
    void destroyRenderTarget(RenderTargetHandle rt) override;
    TextureHandle renderTargetTexture(RenderTargetHandle rt) const override;
    RenderTargetHandle createShadowTarget(int size) override;
    void destroyShadowTarget(RenderTargetHandle rt) override;
    TextureHandle shadowTargetTexture(RenderTargetHandle rt) const override;

    bool beginPass(const PassDesc& desc) override;
    void endPass() override;
    void setVSync(bool enabled) override { vsync_ = enabled; }

private:
    bool createDeviceAndSwapchain(HWND hwnd, int width, int height);
    void createBackbufferRtv();
    void createStates();
    void createInputLayouts();
    void createPrograms();
    D3D11Tex createTextureObject(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap, bool renderTarget,
                                 TextureFormat format = TextureFormat::Rgba8);
    void destroyTex(D3D11Tex& t);
    void doCapture();

    GLFWwindow* window_ = nullptr;
    HWND hwnd_ = nullptr;
    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    IDXGISwapChain* swap_ = nullptr;
    ID3D11RenderTargetView* rtvBack_ = nullptr;
    int swapW_ = 0, swapH_ = 0;

    D3D11Program programs_[kNumPrograms];
    ID3D11InputLayout* layouts_[5]{};  // indexed by VertexFormat
    ID3D11Buffer* instanceVb_ = nullptr;
    size_t instanceVbCap_ = 0;
    ID3D11BlendState* blendAlpha_ = nullptr;
    ID3D11BlendState* blendAdd_ = nullptr;
    ID3D11DepthStencilState* depthStates_[2][2]{};  // [depthTest][depthWrite]
    ID3D11RasterizerState* raster_ = nullptr;
    ID3D11SamplerState* samplers_[3]{};  // LinearRepeat, LinearClamp, PointClamp

    std::unordered_map<BufferHandle, D3D11VB> vbs_;
    std::unordered_map<BufferHandle, ID3D11Buffer*> ibs_;
    BufferHandle nextBuffer_ = 1;

    std::unordered_map<TextureHandle, D3D11Tex> textures_;  // key = (TextureHandle)srv
    std::unordered_map<RenderTargetHandle, D3D11Target> targets_;
    std::unordered_map<RenderTargetHandle, TextureHandle> rtTextures_;
    RenderTargetHandle nextTarget_ = 1;

    bool imGuiInited_ = false;
    float clearColor_[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    bool backbufferUsed_ = false;
    bool inShadowPass_ = false;

    ProgramHandle curProg_ = 0;
    TextureHandle units_[16]{};
    BlendMode blend_ = BlendMode::Alpha;
    bool depthTest_ = true;
    bool depthWrite_ = true;
    bool vsync_ = true;

    // Cached pipeline state per pass to eliminate redundant COM state calls on every draw
    int boundProgIdx_ = -1;
    int boundLayoutIdx_ = -1;
    BufferHandle boundVbo_ = 0;
    BufferHandle boundIbo_ = 0;
    int boundBlend_ = -1;
    int boundDepthTest_ = -1;
    int boundDepthWrite_ = -1;
    TextureHandle boundSrvs_[16]{};
    bool boundSrvsValid_ = false;
    bool uniformDirty_[kNumPrograms]{};

    bool captureRequested_ = false;
    std::vector<uint8_t> captureData_;
    int captureW_ = 0, captureH_ = 0;
};

bool D3D11RenderDevice::createDeviceAndSwapchain(HWND hwnd, int width, int height) {
    DXGI_SWAP_CHAIN_DESC scd{};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = static_cast<UINT>(width);
    scd.BufferDesc.Height = static_cast<UINT>(height);
    scd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd;
    scd.SampleDesc.Count = 1;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL got{};
    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2, D3D11_SDK_VERSION,
        &scd, &swap_, &dev_, &got, &ctx_);
    if (FAILED(hr) || !swap_ || !dev_) {
        Logger::Instance().error("RenderCore", "D3D11CreateDeviceAndSwapChain failed (hr=0x{:08x})", static_cast<unsigned>(hr));
        return false;
    }
    swapW_ = width;
    swapH_ = height;
    createBackbufferRtv();
    return rtvBack_ != nullptr;
}

void D3D11RenderDevice::createBackbufferRtv() {
    SafeRelease(rtvBack_);
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) return;
    dev_->CreateRenderTargetView(back, nullptr, &rtvBack_);
    back->Release();
}

void D3D11RenderDevice::createStates() {
    // Blend states
    {
        D3D11_BLEND_DESC bd{};
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        dev_->CreateBlendState(&bd, &blendAlpha_);  // placeholder replaced below
        SafeRelease(blendAlpha_);
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_SRC_ALPHA;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        dev_->CreateBlendState(&bd, &blendAlpha_);
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
        dev_->CreateBlendState(&bd, &blendAdd_);
    }
    // Depth-stencil states
    for (int t = 0; t < 2; ++t) {
        for (int w = 0; w < 2; ++w) {
            D3D11_DEPTH_STENCIL_DESC ds{};
            ds.DepthEnable = t ? TRUE : FALSE;
            ds.DepthWriteMask = w ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
            ds.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
            dev_->CreateDepthStencilState(&ds, &depthStates_[t][w]);
        }
    }
    // Rasterizer: no culling (matches GL default), depth clip on
    {
        D3D11_RASTERIZER_DESC rd{};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = TRUE;
        dev_->CreateRasterizerState(&rd, &raster_);
    }
    // Samplers: 0=LinearRepeat, 1=LinearClamp, 2=PointClamp
    {
        D3D11_SAMPLER_DESC sd{};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        dev_->CreateSamplerState(&sd, &samplers_[0]);
        sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        dev_->CreateSamplerState(&sd, &samplers_[1]);
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
        dev_->CreateSamplerState(&sd, &samplers_[2]);
    }
}

void D3D11RenderDevice::createInputLayouts() {
    // Simple: pos3 + norm3 (24 B)
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev_->CreateInputLayout(el, 2, kShaderPrograms_D3D11[static_cast<int>(Program::Entity)][0].data,
                                kShaderPrograms_D3D11[static_cast<int>(Program::Entity)][0].size, &layouts_[static_cast<int>(VertexFormat::Simple)]);
    }
    // Skinned: pos3 norm3 uv2 color4 joints4 weights4 (80 B)
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev_->CreateInputLayout(el, 6, kShaderPrograms_D3D11[static_cast<int>(Program::Skinned)][0].data,
                                kShaderPrograms_D3D11[static_cast<int>(Program::Skinned)][0].size, &layouts_[static_cast<int>(VertexFormat::Skinned)]);
    }
    // Terrain: pos3 norm3 splatLo4 splatHi4 walkable blight (64 B)
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 56, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT, 0, 60, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev_->CreateInputLayout(el, 6, kShaderPrograms_D3D11[static_cast<int>(Program::Terrain)][0].data,
                                kShaderPrograms_D3D11[static_cast<int>(Program::Terrain)][0].size, &layouts_[static_cast<int>(VertexFormat::Terrain)]);
    }
    // FxQuad: pos3 + uv2 (20 B)
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0},
        };
        dev_->CreateInputLayout(el, 2, kShaderPrograms_D3D11[static_cast<int>(Program::FxQuad)][0].data,
                                kShaderPrograms_D3D11[static_cast<int>(Program::FxQuad)][0].size, &layouts_[static_cast<int>(VertexFormat::FxQuad)]);
    }
    // SimpleInstanced: slot 0 pos3+norm3 (24 B) + slot 1 EntityInstanceData (96 B per instance)
    {
        D3D11_INPUT_ELEMENT_DESC el[] = {
            {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D11_INPUT_PER_VERTEX_DATA,   0},
            {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D11_INPUT_PER_VERTEX_DATA,   0},
            {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1,  0, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1},
            {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 80, D3D11_INPUT_PER_INSTANCE_DATA, 1},
        };
        dev_->CreateInputLayout(el, 8, kShaderPrograms_D3D11[static_cast<int>(Program::EntityInstanced)][0].data,
                                kShaderPrograms_D3D11[static_cast<int>(Program::EntityInstanced)][0].size,
                                &layouts_[static_cast<int>(VertexFormat::SimpleInstanced)]);
    }
}

void D3D11RenderDevice::createPrograms() {
    for (int i = 0; i < kNumPrograms; ++i) {
        D3D11Program& P = programs_[i];
        const WceShaderBlob& vsb = kShaderPrograms_D3D11[i][0];
        const WceShaderBlob& psb = kShaderPrograms_D3D11[i][1];
        if (vsb.data && vsb.size) {
            if (FAILED(dev_->CreateVertexShader(vsb.data, vsb.size, nullptr, &P.vs))) {
                Logger::Instance().error("RenderCore", "D3D11 CreateVertexShader failed (program {})", i);
            }
        }
        if (psb.data && psb.size) {
            if (FAILED(dev_->CreatePixelShader(psb.data, psb.size, nullptr, &P.ps))) {
                Logger::Instance().error("RenderCore", "D3D11 CreatePixelShader failed (program {})", i);
            }
        }
        P.cbSize = ProgramUniformSize(i);
        P.cpu.assign(P.cbSize, 0);
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = (P.cbSize + 15u) & ~15u;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, &P.cb))) {
            Logger::Instance().error("RenderCore", "D3D11 CreateBuffer (cbuffer) failed (program {})", i);
        }
        P.texUnits = ProgramTextureCount(i);
    }
}

bool D3D11RenderDevice::init(void* nativeWindow, int width, int height) {
    window_ = static_cast<GLFWwindow*>(nativeWindow);
    hwnd_ = glfwGetWin32Window(window_);
    if (!hwnd_) {
        Logger::Instance().error("RenderCore", "D3D11: failed to get HWND from GLFW window");
        return false;
    }
    if (!createDeviceAndSwapchain(hwnd_, width > 0 ? width : 1280, height > 0 ? height : 720)) return false;
    createStates();
    createInputLayouts();
    createPrograms();

    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplGlfw_InitForOther(window_, true);
        if (!ImGui_ImplDX11_Init(dev_, ctx_)) return false;
        imGuiInited_ = true;
    }
    return true;
}

void D3D11RenderDevice::shutdown() {
    if (imGuiInited_) {
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        imGuiInited_ = false;
    }
    for (int i = 0; i < kNumPrograms; ++i) {
        SafeRelease(programs_[i].vs);
        SafeRelease(programs_[i].ps);
        SafeRelease(programs_[i].cb);
        programs_[i] = D3D11Program{};
    }
    for (auto& l : layouts_) SafeRelease(l);
    SafeRelease(instanceVb_);
    instanceVbCap_ = 0;
    SafeRelease(blendAlpha_);
    SafeRelease(blendAdd_);
    for (auto& row : depthStates_) for (auto& d : row) SafeRelease(d);
    SafeRelease(raster_);
    for (auto& s : samplers_) SafeRelease(s);
    for (auto& [_, vb] : vbs_) SafeRelease(vb.buf);
    vbs_.clear();
    for (auto& [_, ib] : ibs_) SafeRelease(ib);
    ibs_.clear();
    for (auto& [_, t] : textures_) destroyTex(t);
    textures_.clear();
    for (auto& [_, t] : targets_) {
        SafeRelease(t.rtv);
        destroyTex(t.color);
        SafeRelease(t.dsv);
        if (t.shadow) {
            t.depthTex.tex = t.depth;
            t.depth = nullptr;
            destroyTex(t.depthTex);
        } else {
            SafeRelease(t.depth);
        }
    }
    targets_.clear();
    SafeRelease(rtvBack_);
    SafeRelease(swap_);
    SafeRelease(ctx_);
    SafeRelease(dev_);
    hwnd_ = nullptr;
    window_ = nullptr;
}

void D3D11RenderDevice::beginFrame(int width, int height, const float clearColor[4]) {
    for (int i = 0; i < 4; ++i) clearColor_[i] = clearColor[i];
    backbufferUsed_ = false;
    if (width > 0 && height > 0 && (width != swapW_ || height != swapH_)) {
        if (rtvBack_) { ctx_->OMSetRenderTargets(0, nullptr, nullptr); ctx_->Flush(); }
        SafeRelease(rtvBack_);
        if (SUCCEEDED(swap_->ResizeBuffers(0, static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_UNKNOWN, 0))) {
            swapW_ = width;
            swapH_ = height;
            createBackbufferRtv();
        }
    }
}

void D3D11RenderDevice::newFrameImGui() {
    if (!imGuiInited_) return;
    ImGui_ImplDX11_NewFrame();
    ImGui_ImplGlfw_NewFrame();
}

void D3D11RenderDevice::presentFrame(ImDrawData* drawData) {
    if (!swap_ || !rtvBack_) return;
    if (!backbufferUsed_) {
        ID3D11RenderTargetView* rtvs[1] = {rtvBack_};
        ctx_->OMSetRenderTargets(1, rtvs, nullptr);
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(swapW_), static_cast<float>(swapH_), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        RECT sc{0, 0, swapW_, swapH_};
        ctx_->RSSetScissorRects(1, &sc);
        ctx_->ClearRenderTargetView(rtvBack_, clearColor_);
    }
    if (drawData && imGuiInited_) {
        ID3D11RenderTargetView* rtvs[1] = {rtvBack_};
        ctx_->OMSetRenderTargets(1, rtvs, nullptr);
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(swapW_), static_cast<float>(swapH_), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        RECT sc{0, 0, swapW_, swapH_};
        ctx_->RSSetScissorRects(1, &sc);
        ImGui_ImplDX11_RenderDrawData(drawData);
    }
    if (captureRequested_) {
        doCapture();
        captureRequested_ = false;
    }
    swap_->Present(vsync_ ? 1 : 0, 0);
}

void D3D11RenderDevice::doCapture() {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap_->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) return;
    D3D11_TEXTURE2D_DESC desc{};
    back->GetDesc(&desc);
    D3D11_TEXTURE2D_DESC sd = desc;
    sd.Usage = D3D11_USAGE_STAGING;
    sd.BindFlags = 0;
    sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    sd.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (SUCCEEDED(dev_->CreateTexture2D(&sd, nullptr, &staging)) && staging) {
        ctx_->CopyResource(staging, back);
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(ctx_->Map(staging, 0, D3D11_MAP_READ, 0, &ms))) {
            captureW_ = static_cast<int>(desc.Width);
            captureH_ = static_cast<int>(desc.Height);
            captureData_.resize(static_cast<size_t>(captureW_) * static_cast<size_t>(captureH_) * 4u);
            const uint8_t* src = static_cast<const uint8_t*>(ms.pData);
            for (int y = 0; y < captureH_; ++y) {
                const int srcRow = captureH_ - 1 - y;  // bottom-up rows (GL convention)
                std::memcpy(&captureData_[static_cast<size_t>(y) * captureW_ * 4u],
                            src + static_cast<size_t>(srcRow) * ms.RowPitch,
                            static_cast<size_t>(captureW_) * 4u);
            }
            ctx_->Unmap(staging, 0);
        }
        staging->Release();
    }
    back->Release();
    ctx_->Flush();
}

bool D3D11RenderDevice::fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) {
    if (captureData_.empty()) return false;
    outRgba = std::move(captureData_);
    outW = captureW_;
    outH = captureH_;
    captureData_.clear();
    return true;
}

void* D3D11RenderDevice::uniformData(ProgramHandle prog) noexcept {
    const int idx = static_cast<int>(prog) - 1;
    if (idx < 0 || idx >= kNumPrograms) return nullptr;
    uniformDirty_[idx] = true;
    return programs_[idx].cpu.data();
}

void D3D11RenderDevice::useProgram(ProgramHandle prog) {
    curProg_ = prog;
}

void D3D11RenderDevice::setTextureUnit(int unit, TextureHandle tex) {
    if (unit >= 0 && unit < 16) units_[unit] = tex;
}

void D3D11RenderDevice::draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) {
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms || indexCount <= 0) return;
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;

    D3D11Program& P = programs_[idx];
    if (P.cb && uniformDirty_[idx]) {
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(ctx_->Map(P.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            std::memcpy(ms.pData, P.cpu.data(), P.cbSize);
            ctx_->Unmap(P.cb, 0);
        }
        uniformDirty_[idx] = false;
    }
    if (boundProgIdx_ != idx) {
        ctx_->VSSetConstantBuffers(0, 1, &P.cb);
        ctx_->PSSetConstantBuffers(0, 1, &P.cb);
        ctx_->VSSetShader(P.vs, nullptr, 0);
        ctx_->PSSetShader(P.ps, nullptr, 0);
        boundProgIdx_ = idx;
    }

    const int layoutIdx = static_cast<int>(vbIt->second.fmt);
    if (boundLayoutIdx_ != layoutIdx) {
        ctx_->IASetInputLayout(layouts_[layoutIdx]);
        boundLayoutIdx_ = layoutIdx;
    }
    if (boundVbo_ != vbo) {
        ID3D11Buffer* vb = vbIt->second.buf;
        UINT stride = vbIt->second.stride;
        UINT offset = 0;
        ctx_->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
        boundVbo_ = vbo;
    }
    if (boundIbo_ != ibo) {
        ctx_->IASetIndexBuffer(ibIt->second, DXGI_FORMAT_R32_UINT, 0);
        boundIbo_ = ibo;
    }

    if (P.texUnits > 0) {
        bool srvChanged = !boundSrvsValid_;
        if (!srvChanged) {
            for (int u = 0; u < P.texUnits; ++u) {
                if (boundSrvs_[u] != units_[u]) { srvChanged = true; break; }
            }
        }
        if (srvChanged) {
            ID3D11ShaderResourceView* srvs[16] = {};
            for (int u = 0; u < P.texUnits; ++u) {
                srvs[u] = reinterpret_cast<ID3D11ShaderResourceView*>(static_cast<uintptr_t>(units_[u]));
                boundSrvs_[u] = units_[u];
            }
            ctx_->PSSetShaderResources(0, static_cast<UINT>(P.texUnits), srvs);
            boundSrvsValid_ = true;
        }
    }
    const int bInt = static_cast<int>(blend_);
    if (boundBlend_ != bInt) {
        ID3D11BlendState* bs = (blend_ == BlendMode::Additive) ? blendAdd_ : (blend_ == BlendMode::Alpha ? blendAlpha_ : nullptr);
        ctx_->OMSetBlendState(bs, nullptr, 0xFFFFFFFF);
        boundBlend_ = bInt;
    }
    const int dtInt = depthTest_ ? 1 : 0;
    const int dwInt = depthWrite_ ? 1 : 0;
    if (boundDepthTest_ != dtInt || boundDepthWrite_ != dwInt) {
        ctx_->OMSetDepthStencilState(depthStates_[dtInt][dwInt], 0);
        boundDepthTest_ = dtInt;
        boundDepthWrite_ = dwInt;
    }
    ctx_->DrawIndexed(static_cast<UINT>(indexCount), 0, 0);
}

void D3D11RenderDevice::drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                                      const void* instanceData, size_t instanceStride, uint32_t instanceCount) {
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms || indexCount <= 0 || !instanceData ||
        instanceStride != sizeof(EntityInstanceData) || instanceCount == 0) {
        return;
    }
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;

    const size_t bytes = instanceStride * static_cast<size_t>(instanceCount);
    if (!instanceVb_ || bytes > instanceVbCap_) {
        SafeRelease(instanceVb_);
        instanceVbCap_ = std::max<size_t>(bytes, std::max<size_t>(instanceVbCap_ * 2u, 65536u));
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = static_cast<UINT>(instanceVbCap_);
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(dev_->CreateBuffer(&bd, nullptr, &instanceVb_))) {
            instanceVbCap_ = 0;
            return;
        }
    }
    {
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (FAILED(ctx_->Map(instanceVb_, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) return;
        std::memcpy(ms.pData, instanceData, bytes);
        ctx_->Unmap(instanceVb_, 0);
    }

    D3D11Program& P = programs_[idx];
    if (P.cb && uniformDirty_[idx]) {
        D3D11_MAPPED_SUBRESOURCE ms{};
        if (SUCCEEDED(ctx_->Map(P.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &ms))) {
            std::memcpy(ms.pData, P.cpu.data(), P.cbSize);
            ctx_->Unmap(P.cb, 0);
        }
        uniformDirty_[idx] = false;
    }
    if (boundProgIdx_ != idx) {
        ctx_->VSSetConstantBuffers(0, 1, &P.cb);
        ctx_->PSSetConstantBuffers(0, 1, &P.cb);
        ctx_->VSSetShader(P.vs, nullptr, 0);
        ctx_->PSSetShader(P.ps, nullptr, 0);
        boundProgIdx_ = idx;
    }

    const int layoutIdx = static_cast<int>(VertexFormat::SimpleInstanced);
    if (boundLayoutIdx_ != layoutIdx) {
        ctx_->IASetInputLayout(layouts_[layoutIdx]);
        boundLayoutIdx_ = layoutIdx;
    }
    ID3D11Buffer* bufs[2] = {vbIt->second.buf, instanceVb_};
    UINT strides[2] = {vbIt->second.stride, static_cast<UINT>(instanceStride)};
    UINT offsets[2] = {0, 0};
    ctx_->IASetVertexBuffers(0, 2, bufs, strides, offsets);
    boundVbo_ = 0; // Reset cached single-slot VBO so subsequent draw() rebinds slot 0 cleanly
    if (boundIbo_ != ibo) {
        ctx_->IASetIndexBuffer(ibIt->second, DXGI_FORMAT_R32_UINT, 0);
        boundIbo_ = ibo;
    }

    const int bInt = static_cast<int>(blend_);
    if (boundBlend_ != bInt) {
        ID3D11BlendState* bs = (blend_ == BlendMode::Additive) ? blendAdd_ : (blend_ == BlendMode::Alpha ? blendAlpha_ : nullptr);
        ctx_->OMSetBlendState(bs, nullptr, 0xFFFFFFFF);
        boundBlend_ = bInt;
    }
    const int dtInt = depthTest_ ? 1 : 0;
    const int dwInt = depthWrite_ ? 1 : 0;
    if (boundDepthTest_ != dtInt || boundDepthWrite_ != dwInt) {
        ctx_->OMSetDepthStencilState(depthStates_[dtInt][dwInt], 0);
        boundDepthTest_ = dtInt;
        boundDepthWrite_ = dwInt;
    }
    ctx_->DrawIndexedInstanced(static_cast<UINT>(indexCount), static_cast<UINT>(instanceCount), 0, 0, 0);
}

BufferHandle D3D11RenderDevice::createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(bytes);
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = data;
    D3D11VB vb;
    vb.fmt = fmt;
    switch (fmt) {
        case VertexFormat::Simple:
        case VertexFormat::SimpleInstanced: vb.stride = 24; break;
        case VertexFormat::Skinned: vb.stride = 80; break;
        case VertexFormat::Terrain: vb.stride = 64; break;
        case VertexFormat::FxQuad: vb.stride = 20; break;
    }
    if (FAILED(dev_->CreateBuffer(&bd, &sd, &vb.buf))) return 0;
    const BufferHandle h = nextBuffer_++;
    vbs_[h] = vb;
    return h;
}

BufferHandle D3D11RenderDevice::createIndexBuffer(const void* data, size_t bytes) {
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(bytes);
    bd.Usage = D3D11_USAGE_IMMUTABLE;
    bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
    D3D11_SUBRESOURCE_DATA sd{};
    sd.pSysMem = data;
    ID3D11Buffer* buf = nullptr;
    if (FAILED(dev_->CreateBuffer(&bd, &sd, &buf))) return 0;
    const BufferHandle h = nextBuffer_++;
    ibs_[h] = buf;
    return h;
}

void D3D11RenderDevice::destroyVertexBuffer(BufferHandle h) {
    auto it = vbs_.find(h);
    if (it != vbs_.end()) {
        SafeRelease(it->second.buf);
        vbs_.erase(it);
    }
}

void D3D11RenderDevice::destroyIndexBuffer(BufferHandle h) {
    auto it = ibs_.find(h);
    if (it != ibs_.end()) {
        SafeRelease(it->second);
        ibs_.erase(it);
    }
}

void D3D11RenderDevice::destroyTex(D3D11Tex& t) {
    SafeRelease(t.srv);
    SafeRelease(t.tex);
    t.w = t.h = 0;
}

D3D11Tex D3D11RenderDevice::createTextureObject(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap, bool renderTarget,
                                                TextureFormat format) {
    D3D11Tex out;
    out.w = width;
    out.h = height;
    out.sampler = sampler;
    const bool isR8 = (format == TextureFormat::R8) && !renderTarget;
    out.mipmap = mipmap && !isR8;
    out.format = isR8 ? TextureFormat::R8 : TextureFormat::Rgba8;

    const DXGI_FORMAT dxFmt = isR8 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = dxFmt;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (renderTarget ? D3D11_BIND_RENDER_TARGET : 0);
    td.CPUAccessFlags = 0;
    td.MiscFlags = 0;

    if (renderTarget) {
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &out.tex))) return out;
        if (FAILED(dev_->CreateShaderResourceView(out.tex, nullptr, &out.srv))) return out;
        return out;
    }

    if (isR8) {
        td.MipLevels = 1;
        td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(dev_->CreateTexture2D(&td, nullptr, &out.tex))) return out;
        ctx_->UpdateSubresource(out.tex, 0, nullptr, pixels, static_cast<UINT>(width), 0);
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R8_UNORM;
        sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sd.Texture2D.MostDetailedMip = 0;
        sd.Texture2D.MipLevels = 1;
        if (FAILED(dev_->CreateShaderResourceView(out.tex, &sd, &out.srv))) return out;
        return out;
    }

    // CPU mip chain (identical mip data across non-GL backends)
    auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, mipmap);
    td.MipLevels = static_cast<UINT>(levels.size());
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev_->CreateTexture2D(&td, nullptr, &out.tex))) return out;
    for (size_t i = 0; i < levels.size(); ++i) {
        ctx_->UpdateSubresource(out.tex, static_cast<UINT>(i), nullptr, levels[i].rgba.data(),
                                static_cast<UINT>(levels[i].width) * 4u, 0);
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MostDetailedMip = 0;
    sd.Texture2D.MipLevels = static_cast<UINT>(levels.size());
    if (FAILED(dev_->CreateShaderResourceView(out.tex, &sd, &out.srv))) return out;
    return out;
}

TextureHandle D3D11RenderDevice::createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                               TextureFormat format) {
    D3D11Tex t = createTextureObject(width, height, pixels, sampler, mipmap, false, format);
    if (!t.srv) {
        destroyTex(t);
        return 0;
    }
    const TextureHandle h = reinterpret_cast<TextureHandle>(t.srv);
    textures_[h] = t;
    return h;
}

TextureHandle D3D11RenderDevice::updateTexture(TextureHandle tex, int width, int height, const void* pixels) {
    auto it = textures_.find(tex);
    if (it == textures_.end()) return tex;
    D3D11Tex& t = it->second;
    const UINT bpp = (t.format == TextureFormat::R8) ? 1u : 4u;
    if (t.w == width && t.h == height && !t.mipmap) {
        ctx_->UpdateSubresource(t.tex, 0, nullptr, pixels, static_cast<UINT>(width) * bpp, 0);
        return tex;
    }
    // Size changed: recreate (handle is the SRV pointer, so it changes).
    D3D11Tex old = t;
    D3D11Tex fresh = createTextureObject(width, height, pixels, old.sampler, old.mipmap, false, old.format);
    if (!fresh.srv) {
        destroyTex(fresh);
        return tex;
    }
    textures_.erase(it);
    destroyTex(old);
    const TextureHandle h = reinterpret_cast<TextureHandle>(fresh.srv);
    textures_[h] = fresh;
    return h;
}

void D3D11RenderDevice::destroyTexture(TextureHandle tex) {
    auto it = textures_.find(tex);
    if (it == textures_.end()) return;
    destroyTex(it->second);
    textures_.erase(it);
}

RenderTargetHandle D3D11RenderDevice::createRenderTarget(int width, int height) {
    D3D11Target rt;
    rt.w = width;
    rt.h = height;
    rt.shadow = false;
    rt.color = createTextureObject(width, height, nullptr, SamplerKind::LinearClamp, false, true);
    if (!rt.color.srv) {
        destroyTex(rt.color);
        return 0;
    }
    dev_->CreateRenderTargetView(rt.color.tex, nullptr, &rt.rtv);
    // Depth (D32_FLOAT)
    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = static_cast<UINT>(width);
    dd.Height = static_cast<UINT>(height);
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(dev_->CreateTexture2D(&dd, nullptr, &rt.depth)) || FAILED(dev_->CreateDepthStencilView(rt.depth, nullptr, &rt.dsv))) {
        SafeRelease(rt.rtv);
        destroyTex(rt.color);
        SafeRelease(rt.depth);
        SafeRelease(rt.dsv);
        return 0;
    }
    const RenderTargetHandle h = nextTarget_++;
    const TextureHandle texHandle = reinterpret_cast<TextureHandle>(rt.color.srv);
    targets_[h] = rt;
    rtTextures_[h] = texHandle;
    return h;
}

void D3D11RenderDevice::destroyRenderTarget(RenderTargetHandle h) {
    auto it = targets_.find(h);
    if (it == targets_.end()) return;
    D3D11Target& rt = it->second;
    SafeRelease(rt.rtv);
    SafeRelease(rt.dsv);
    if (rt.shadow) {
        rt.depthTex.tex = rt.depth;
        rt.depth = nullptr;
        destroyTex(rt.depthTex);
    } else {
        SafeRelease(rt.depth);
    }
    destroyTex(rt.color);
    targets_.erase(it);
    rtTextures_.erase(h);
}

TextureHandle D3D11RenderDevice::renderTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

RenderTargetHandle D3D11RenderDevice::createShadowTarget(int size) {
    D3D11Target rt;
    rt.w = size;
    rt.h = size;
    rt.shadow = true;
    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = static_cast<UINT>(size);
    dd.Height = static_cast<UINT>(size);
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_R32_TYPELESS;
    dd.SampleDesc.Count = 1;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(dev_->CreateTexture2D(&dd, nullptr, &rt.depth))) return 0;
    D3D11_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
    dev_->CreateDepthStencilView(rt.depth, &dsvd, &rt.dsv);
    D3D11_SHADER_RESOURCE_VIEW_DESC srvd{};
    srvd.Format = DXGI_FORMAT_R32_FLOAT;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MostDetailedMip = 0;
    srvd.Texture2D.MipLevels = 1;
    dev_->CreateShaderResourceView(rt.depth, &srvd, &rt.depthTex.srv);
    rt.depthTex.tex = rt.depth;
    rt.depthTex.w = size;
    rt.depthTex.h = size;
    const RenderTargetHandle h = nextTarget_++;
    const TextureHandle texHandle = reinterpret_cast<TextureHandle>(rt.depthTex.srv);
    targets_[h] = rt;
    rtTextures_[h] = texHandle;
    return h;
}

void D3D11RenderDevice::destroyShadowTarget(RenderTargetHandle h) {
    destroyRenderTarget(h);
}

TextureHandle D3D11RenderDevice::shadowTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

bool D3D11RenderDevice::beginPass(const PassDesc& d) {
    if (!ctx_) return false;
    inShadowPass_ = false;
    if (d.target == 0) {
        ID3D11RenderTargetView* rtvs[1] = {rtvBack_};
        ctx_->OMSetRenderTargets(1, rtvs, nullptr);
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(d.width > 0 ? d.width : swapW_), static_cast<float>(d.height > 0 ? d.height : swapH_), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        RECT sc{0, 0, d.width > 0 ? d.width : swapW_, d.height > 0 ? d.height : swapH_};
        ctx_->RSSetScissorRects(1, &sc);
        if (d.clearColor) ctx_->ClearRenderTargetView(rtvBack_, d.color);
        backbufferUsed_ = true;
    } else {
        auto it = targets_.find(d.target);
        if (it == targets_.end()) return false;
        D3D11Target& t = it->second;
        if (t.shadow) {
            inShadowPass_ = true;
            ctx_->OMSetRenderTargets(0, nullptr, t.dsv);
            if (d.clearDepth) ctx_->ClearDepthStencilView(t.dsv, D3D11_CLEAR_DEPTH, d.depth, 0);
        } else {
            ID3D11RenderTargetView* rtvs[1] = {t.rtv};
            ctx_->OMSetRenderTargets(1, rtvs, t.dsv);
            if (d.clearColor) ctx_->ClearRenderTargetView(t.rtv, d.color);
            if (d.clearDepth) ctx_->ClearDepthStencilView(t.dsv, D3D11_CLEAR_DEPTH, d.depth, 0);
        }
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(t.w), static_cast<float>(t.h), 0.0f, 1.0f};
        ctx_->RSSetViewports(1, &vp);
        RECT sc{0, 0, t.w, t.h};
        ctx_->RSSetScissorRects(1, &sc);
    }
    depthTest_ = true;
    depthWrite_ = true;
    blend_ = BlendMode::Alpha;
    curProg_ = 0;
    for (auto& u : units_) u = 0;
    boundProgIdx_ = -1;
    boundLayoutIdx_ = -1;
    boundVbo_ = 0;
    boundIbo_ = 0;
    boundBlend_ = -1;
    boundDepthTest_ = -1;
    boundDepthWrite_ = -1;
    boundSrvsValid_ = false;
    for (int i = 0; i < kNumPrograms; ++i) uniformDirty_[i] = true;
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->RSSetState(raster_);
    ctx_->PSSetSamplers(0, 3, samplers_);
    return true;
}

void D3D11RenderDevice::endPass() {
    if (!ctx_) return;
    // Unbind the render target and all PS SRV slots so the next pass can sample the textures.
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    ID3D11ShaderResourceView* nulls[16] = {};
    ctx_->PSSetShaderResources(0, 16, nulls);
}

} // namespace

std::unique_ptr<IRenderDevice> CreateD3D11RenderDevice() {
    return std::make_unique<D3D11RenderDevice>();
}

} // namespace wce::rhi