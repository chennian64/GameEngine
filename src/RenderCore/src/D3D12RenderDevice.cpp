// Direct3D 12 render device.
// - Shaders: shared HLSL compiled to SM6.0 DXIL (third_party/dxc)
// - Root signature: root CBV (b0, ALL) + descriptor table [t0..t15] (PIXEL) + 3 static samplers (s0..s2)
// - One command list recorded per frame; 2 frames in flight; per-frame upload ring + descriptor slice
// - ImGui via ImGui_ImplDX12

#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "RenderDeviceUtil.hpp"
#include "CoreBase/Logger.hpp"

#include <d3d12.h>
#include <dxgi1_4.h>

#include <imgui.h>
#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_dx12.h>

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

#include "shader_blobs_d3d12.inc"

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
constexpr int kBackBuffers = 2;
constexpr UINT kSrvHeapSize = 65536;
constexpr UINT kPersistentSlots = 8192;
constexpr UINT kTempSlotsPerFrame = (kSrvHeapSize - kPersistentSlots) / 2;
constexpr UINT kRtvHeapSize = 128;
constexpr UINT kDsvHeapSize = 64;
constexpr size_t kRingPerSlot = 16u * 1024u * 1024u;
constexpr DXGI_FORMAT kBackbufferFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
constexpr DXGI_FORMAT kDepthFormat = DXGI_FORMAT_D32_FLOAT;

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

UINT VertexStride(VertexFormat fmt) {
    switch (fmt) {
        case VertexFormat::Simple:
        case VertexFormat::SimpleInstanced: return 24;
        case VertexFormat::Skinned: return 80;
        case VertexFormat::Terrain: return 64;
        case VertexFormat::FxQuad: return 20;
    }
    return 24;
}

D3D12_HEAP_PROPERTIES HeapProps(D3D12_HEAP_TYPE type) {
    D3D12_HEAP_PROPERTIES p{};
    p.Type = type;
    return p;
}

D3D12_RESOURCE_DESC BufferDesc(UINT64 bytes) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = bytes;
    d.Height = 1;
    d.DepthOrArraySize = 1;
    d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    return d;
}

D3D12_RESOURCE_DESC TexDesc2D(DXGI_FORMAT fmt, UINT width, UINT height, D3D12_RESOURCE_FLAGS flags, UINT16 mips) {
    D3D12_RESOURCE_DESC d{};
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = width;
    d.Height = height;
    d.DepthOrArraySize = 1;
    d.MipLevels = mips;
    d.Format = fmt;
    d.SampleDesc.Count = 1;
    d.Flags = flags;
    return d;
}

UINT AlignUint(UINT v, UINT a) { return (v + a - 1) / a * a; }

// Input layout element tables, one per vertex format.
struct InputLayoutDef {
    const D3D12_INPUT_ELEMENT_DESC* elems;
    UINT count;
};

const D3D12_INPUT_ELEMENT_DESC kSimpleElems[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};
const D3D12_INPUT_ELEMENT_DESC kSkinnedElems[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"COLOR", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"BLENDINDICES", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"BLENDWEIGHT", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};
const D3D12_INPUT_ELEMENT_DESC kTerrainElems[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 40, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, 56, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 3, DXGI_FORMAT_R32_FLOAT, 0, 60, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};
const D3D12_INPUT_ELEMENT_DESC kFxQuadElems[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0},
};
const D3D12_INPUT_ELEMENT_DESC kSimpleInstancedElems[] = {
    {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT,    0,  0, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,   0},
    {"NORMAL",   0, DXGI_FORMAT_R32G32B32_FLOAT,    0, 12, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA,   0},
    {"TEXCOORD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1,  0, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
    {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
    {"TEXCOORD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
    {"TEXCOORD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
    {"COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
    {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 80, D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA, 1},
};

InputLayoutDef LayoutForFormat(VertexFormat fmt) {
    switch (fmt) {
        case VertexFormat::Simple: return {kSimpleElems, 2};
        case VertexFormat::Skinned: return {kSkinnedElems, 6};
        case VertexFormat::Terrain: return {kTerrainElems, 6};
        case VertexFormat::FxQuad: return {kFxQuadElems, 2};
        case VertexFormat::SimpleInstanced: return {kSimpleInstancedElems, 8};
    }
    return {kSimpleElems, 2};
}

struct D3D12Texture {
    ID3D12Resource* res = nullptr;
    int w = 0;
    int h = 0;
    UINT srvSlot = 0;
    uint32_t mipCount = 1;
    TextureFormat format = TextureFormat::Rgba8;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
};

struct D3D12Target {
    TextureHandle colorHandle = 0;
    ID3D12Resource* depthRes = nullptr;
    D3D12_RESOURCE_STATES depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    UINT rtvSlot = 0;
    UINT dsvSlot = 0;
    int w = 0;
    int h = 0;
};

struct D3D12Shadow {
    ID3D12Resource* res = nullptr;
    D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    UINT srvSlot = 0;
    UINT dsvSlot = 0;
    TextureHandle handle = 0;
    int size = 0;
};

struct D3D12VB {
    ID3D12Resource* res = nullptr;
    D3D12_VERTEX_BUFFER_VIEW view{};
    VertexFormat fmt = VertexFormat::Simple;
};

struct D3D12Program {
    uint32_t cbSize = 0;
    std::vector<uint8_t> cpu;
};

enum class PassKind : uint8_t { None = 0, ColorDepth = 1, Shadow = 2 };

class D3D12RenderDevice final : public IRenderDevice {
public:
    ~D3D12RenderDevice() override { shutdown(); }

    Backend backend() const noexcept override { return Backend::D3D12; }
    const char* backendLabel() const noexcept override { return "Direct3D 12"; }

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
    void useProgram(ProgramHandle prog) override { curProg_ = prog; }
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
    void beginResourceUploadBatch() override;
    void endResourceUploadBatch() override;

private:
    // --- helpers ---
    bool initDevice();
    bool createSwapchain(int width, int height);
    void destroySwapchainBuffers();
    bool resizeSwapchain(int width, int height);
    bool createRootSignature();
    bool createDescriptorHeaps();
    bool createFrameObjects();
    void allocateBackDepth();
    void createFallbackTexture();
    ID3D12Resource* createCommittedBuffer(UINT64 bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags = D3D12_RESOURCE_FLAG_NONE);
    ID3D12Resource* createCommittedTexture2D(DXGI_FORMAT fmt, UINT w, UINT h, D3D12_RESOURCE_FLAGS flags, UINT16 mips, D3D12_RESOURCE_STATES state);
    bool recordUploadBuffer(ID3D12Resource* dst, const void* data, size_t bytes, D3D12_RESOURCE_STATES finalState);
    bool recordUploadTexture(ID3D12Resource* dst, int w, int h, uint32_t mipCount, const std::vector<util::MipLevel>& levels);
    void flushOutOfFrameCommands();
    void releaseOrRetire(ID3D12Resource* res);
    void waitForFence(UINT64 value);
    void waitForAllFrames();
    void signalAndUpdateFence();

    D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu(UINT slot) const;
    D3D12_CPU_DESCRIPTOR_HANDLE dsvCpu(UINT slot) const;
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpu(UINT slot) const;
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpu(UINT slot) const;
    UINT allocPersistentSlot();
    void freePersistentSlot(UINT slot);
    UINT allocTempSlots(UINT count);
    UINT allocRtvSlot();
    UINT allocDsvSlot();
    void writeSrv(UINT slot, ID3D12Resource* res, DXGI_FORMAT fmt, UINT mipCount);
    bool allocRing(size_t size, size_t align, void** outCpu, D3D12_GPU_VIRTUAL_ADDRESS* outGpu);
    void setViewportScissor(int w, int h);
    ID3D12PipelineState* getPipeline(int progIdx, VertexFormat fmt, PassKind kind, BlendMode blend, bool depthTest, bool depthWrite);
    void transitionTex(D3D12Texture& t, D3D12_RESOURCE_STATES after);
    void transitionShadow(D3D12Shadow& s, D3D12_RESOURCE_STATES after);
    void transitionBackbuffer(UINT idx, D3D12_RESOURCE_STATES after);
    void transitionBarrier(ID3D12Resource* res, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after);
    UINT slotOfTexture(TextureHandle h) const;
    TextureHandle makeTextureFromLevels(int w, int h, const std::vector<util::MipLevel>& levels);
    TextureHandle makeR8Texture(int w, int h, const void* pixels);
    void doCapture(ID3D12Resource* readback, UINT64 fenceValue, UINT rowPitch);

    static void ImGuiSrvAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu);
    static void ImGuiSrvFree(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE gpu);

    GLFWwindow* window_ = nullptr;
    HWND hwnd_ = nullptr;

    IDXGIFactory4* factory_ = nullptr;
    ID3D12Device* device_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    IDXGISwapChain3* swap_ = nullptr;
    ID3D12Resource* backBuffers_[kBackBuffers]{};
    D3D12_RESOURCE_STATES backStates_[kBackBuffers]{};
    ID3D12DescriptorHeap* rtvBackHeap_ = nullptr;
    ID3D12Resource* backDepth_ = nullptr;
    UINT backDepthDsvSlot_ = 0;
    bool backDepthDsvAllocated_ = false;
    int swapW_ = 0;
    int swapH_ = 0;
    UINT imgIdx_ = 0;

    ID3D12RootSignature* rootSig_ = nullptr;
    ID3D12DescriptorHeap* srvHeap_ = nullptr;
    ID3D12DescriptorHeap* rtvHeap_ = nullptr;
    ID3D12DescriptorHeap* dsvHeap_ = nullptr;
    UINT srvDescSize_ = 0;
    UINT rtvDescSize_ = 0;
    UINT dsvDescSize_ = 0;
    UINT nextPersistent_ = 0;
    std::vector<UINT> freePersistent_;
    UINT nextRtv_ = 0;
    UINT nextDsv_ = 0;
    std::vector<UINT> freeRtv_;
    std::vector<UINT> freeDsv_;
    UINT tempCursor_[2]{};
    UINT fallbackSlot_ = 0;

    // Out-of-frame resource upload batching (coalesces hundreds of startup GPU fence stalls into 1)
    int uploadBatchDepth_ = 0;
    bool uploadBatchOpen_ = false;
    std::vector<ID3D12Resource*> batchUploads_;
    size_t batchUploadBytes_ = 0;
    bool vsync_ = true;

    // Per-pass pipeline/binding caches
    ID3D12PipelineState* boundPso_ = nullptr;
    BufferHandle boundVbo_ = 0;
    BufferHandle boundIbo_ = 0;
    bool uniformDirty_[kNumPrograms]{};
    D3D12_GPU_VIRTUAL_ADDRESS lastCbGpu_[kNumPrograms]{};
    uint64_t lastSrvHash_ = 0;
    int lastSrvCount_ = -1;
    D3D12_GPU_DESCRIPTOR_HANDLE lastSrvGpu_{};
    bool lastSrvValid_ = false;

    ID3D12CommandAllocator* allocators_[2]{};
    ID3D12GraphicsCommandList* cmd_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    HANDLE fenceEvent_ = nullptr;
    UINT64 nextFenceValue_ = 1;
    UINT64 fenceValues_[2]{};
    UINT nextFrameSlot_ = 0;
    UINT frameSlot_ = 0;
    bool frameActive_ = false;
    bool skipFrame_ = false;

    ID3D12Resource* ring_ = nullptr;
    uint8_t* ringMapped_ = nullptr;
    size_t ringCursor_[2]{};
    D3D12_GPU_VIRTUAL_ADDRESS ringGpuBase_ = 0;

    std::vector<ID3D12Resource*> retired_[2];
    std::vector<ID3D12Resource*> frameUploads_[2];

    D3D12Program programs_[kNumPrograms];
    std::unordered_map<uint32_t, ID3D12PipelineState*> psoCache_;
    std::unordered_map<BufferHandle, D3D12VB> vbs_;
    std::unordered_map<BufferHandle, D3D12VB> ibs_;  // view.BufferLocation / SizeInBytes reused for IB
    BufferHandle nextBuffer_ = 1;

    std::unordered_map<TextureHandle, D3D12Texture> textures_;
    std::unordered_map<TextureHandle, UINT> handleToSlot_;
    std::unordered_map<RenderTargetHandle, D3D12Target> targets_;
    std::unordered_map<RenderTargetHandle, D3D12Shadow> shadows_;
    std::unordered_map<RenderTargetHandle, TextureHandle> rtTextures_;
    RenderTargetHandle nextTarget_ = 1;

    bool imGuiInited_ = false;
    bool backbufferUsed_ = false;
    float clearColor_[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    PassKind passKind_ = PassKind::None;
    RenderTargetHandle curPassTarget_ = 0;

    ProgramHandle curProg_ = 0;
    TextureHandle units_[16]{};
    BlendMode blend_ = BlendMode::Alpha;
    bool depthTest_ = true;
    bool depthWrite_ = true;

    bool captureRequested_ = false;
    std::vector<uint8_t> captureData_;
    int captureW_ = 0;
    int captureH_ = 0;
};

// ---------------------------------------------------------------------------
// Descriptor helpers
// ---------------------------------------------------------------------------

D3D12_CPU_DESCRIPTOR_HANDLE D3D12RenderDevice::rtvCpu(UINT slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * rtvDescSize_;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12RenderDevice::dsvCpu(UINT slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = dsvHeap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * dsvDescSize_;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE D3D12RenderDevice::srvCpu(UINT slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = srvHeap_->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * srvDescSize_;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE D3D12RenderDevice::srvGpu(UINT slot) const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = srvHeap_->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(slot) * srvDescSize_;
    return h;
}

UINT D3D12RenderDevice::allocPersistentSlot() {
    if (!freePersistent_.empty()) {
        UINT s = freePersistent_.back();
        freePersistent_.pop_back();
        return s;
    }
    if (nextPersistent_ >= kPersistentSlots) {
        Logger::Instance().error("RenderCore", "D3D12 persistent SRV heap exhausted");
        return 0;
    }
    return nextPersistent_++;
}

void D3D12RenderDevice::freePersistentSlot(UINT slot) {
    if (slot < kPersistentSlots && slot != 0) freePersistent_.push_back(slot);
}

UINT D3D12RenderDevice::allocTempSlots(UINT count) {
    const UINT slot = frameSlot_;
    const UINT base = kPersistentSlots + slot * kTempSlotsPerFrame;
    if (tempCursor_[slot] + count > kTempSlotsPerFrame) {
        Logger::Instance().error("RenderCore", "D3D12 per-frame SRV descriptor slice exhausted");
        return base;
    }
    const UINT out = base + tempCursor_[slot];
    tempCursor_[slot] += count;
    return out;
}

UINT D3D12RenderDevice::allocRtvSlot() {
    if (!freeRtv_.empty()) {
        const UINT s = freeRtv_.back();
        freeRtv_.pop_back();
        return s;
    }
    if (nextRtv_ >= kRtvHeapSize) {
        Logger::Instance().error("RenderCore", "D3D12 RTV heap exhausted");
        return 0;
    }
    return nextRtv_++;
}

UINT D3D12RenderDevice::allocDsvSlot() {
    if (!freeDsv_.empty()) {
        const UINT s = freeDsv_.back();
        freeDsv_.pop_back();
        return s;
    }
    if (nextDsv_ >= kDsvHeapSize) {
        Logger::Instance().error("RenderCore", "D3D12 DSV heap exhausted");
        return 0;
    }
    return nextDsv_++;
}

void D3D12RenderDevice::beginResourceUploadBatch() {
    ++uploadBatchDepth_;
}

void D3D12RenderDevice::endResourceUploadBatch() {
    if (uploadBatchDepth_ <= 0) return;
    --uploadBatchDepth_;
    if (uploadBatchDepth_ == 0 && uploadBatchOpen_) {
        cmd_->Close();
        ID3D12CommandList* lists[1] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        const UINT64 v = nextFenceValue_++;
        queue_->Signal(fence_, v);
        waitForFence(v);
        for (ID3D12Resource* r : batchUploads_) if (r) r->Release();
        batchUploads_.clear();
        batchUploadBytes_ = 0;
        uploadBatchOpen_ = false;
    }
}

void D3D12RenderDevice::writeSrv(UINT slot, ID3D12Resource* res, DXGI_FORMAT fmt, UINT mipCount) {
    D3D12_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = fmt;
    sd.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sd.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    sd.Texture2D.MostDetailedMip = 0;
    sd.Texture2D.MipLevels = mipCount;
    device_->CreateShaderResourceView(res, &sd, srvCpu(slot));
}

bool D3D12RenderDevice::allocRing(size_t size, size_t align, void** outCpu, D3D12_GPU_VIRTUAL_ADDRESS* outGpu) {
    const UINT slot = frameSlot_;
    size_t cursor = (ringCursor_[slot] + align - 1) / align * align;
    if (cursor + size > kRingPerSlot) {
        Logger::Instance().error("RenderCore", "D3D12 per-frame upload ring exhausted ({} bytes requested)", size);
        return false;
    }
    ringCursor_[slot] = cursor + size;
    *outCpu = ringMapped_ + static_cast<size_t>(slot) * kRingPerSlot + cursor;
    *outGpu = ringGpuBase_ + static_cast<UINT64>(slot) * kRingPerSlot + cursor;
    return true;
}

void D3D12RenderDevice::setViewportScissor(int w, int h) {
    D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
    cmd_->RSSetViewports(1, &vp);
    D3D12_RECT sc{0, 0, w, h};
    cmd_->RSSetScissorRects(1, &sc);
}

UINT D3D12RenderDevice::slotOfTexture(TextureHandle h) const {
    auto it = handleToSlot_.find(h);
    return it == handleToSlot_.end() ? fallbackSlot_ : it->second;
}

void D3D12RenderDevice::transitionBarrier(ID3D12Resource* res, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    if (!res || before == after) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    cmd_->ResourceBarrier(1, &b);
}

void D3D12RenderDevice::transitionTex(D3D12Texture& t, D3D12_RESOURCE_STATES after) {
    if (t.state == after) return;
    transitionBarrier(t.res, t.state, after);
    t.state = after;
}

void D3D12RenderDevice::transitionShadow(D3D12Shadow& s, D3D12_RESOURCE_STATES after) {
    if (s.state == after) return;
    transitionBarrier(s.res, s.state, after);
    s.state = after;
}

void D3D12RenderDevice::transitionBackbuffer(UINT idx, D3D12_RESOURCE_STATES after) {
    if (!backBuffers_[idx] || backStates_[idx] == after) return;
    transitionBarrier(backBuffers_[idx], backStates_[idx], after);
    backStates_[idx] = after;
}

// ---------------------------------------------------------------------------
// Sync
// ---------------------------------------------------------------------------

void D3D12RenderDevice::waitForFence(UINT64 value) {
    if (!fence_ || value == 0) return;
    if (fence_->GetCompletedValue() >= value) return;
    fence_->SetEventOnCompletion(value, fenceEvent_);
    WaitForSingleObject(fenceEvent_, INFINITE);
}

void D3D12RenderDevice::waitForAllFrames() {
    UINT64 maxV = fenceValues_[0] > fenceValues_[1] ? fenceValues_[0] : fenceValues_[1];
    waitForFence(maxV);
}

void D3D12RenderDevice::releaseOrRetire(ID3D12Resource* res) {
    if (!res) return;
    if (frameActive_) retired_[frameSlot_].push_back(res);
    else res->Release();
}

// ---------------------------------------------------------------------------
// Init / shutdown
// ---------------------------------------------------------------------------

bool D3D12RenderDevice::initDevice() {
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory_)))) {
        Logger::Instance().error("RenderCore", "D3D12: CreateDXGIFactory1 failed");
        return false;
    }
    IDXGIAdapter1* chosen = nullptr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory_->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        if (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) { adapter->Release(); continue; }
        if (SUCCEEDED(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_12_0, _uuidof(ID3D12Device), nullptr))) {
            chosen = adapter;
            break;
        }
        adapter->Release();
    }
    HRESULT hr = E_FAIL;
    if (chosen) {
        hr = D3D12CreateDevice(chosen, D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&device_));
    } else {
        hr = D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device_));
    }
    if (chosen) chosen->Release();
    if (FAILED(hr) || !device_) {
        Logger::Instance().error("RenderCore", "D3D12CreateDevice failed (hr=0x{:08x})", static_cast<unsigned>(hr));
        return false;
    }

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&queue_)))) {
        Logger::Instance().error("RenderCore", "D3D12: CreateCommandQueue failed");
        return false;
    }
    return true;
}

bool D3D12RenderDevice::createRootSignature() {
    D3D12_DESCRIPTOR_RANGE range{};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 16;
    range.BaseShaderRegister = 0;
    range.RegisterSpace = 0;
    range.OffsetInDescriptorsFromTableStart = 0;

    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].Descriptor.RegisterSpace = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC samplers[3]{};
    for (int i = 0; i < 3; ++i) {
        samplers[i].Filter = (i == 2) ? D3D12_FILTER_MIN_MAG_MIP_POINT : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        samplers[i].AddressU = (i == 0) ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        samplers[i].AddressV = samplers[i].AddressU;
        samplers[i].AddressW = samplers[i].AddressU;
        samplers[i].MaxAnisotropy = 1;
        samplers[i].ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        samplers[i].BorderColor = D3D12_STATIC_BORDER_COLOR_OPAQUE_BLACK;
        samplers[i].MaxLOD = D3D12_FLOAT32_MAX;
        samplers[i].ShaderRegister = static_cast<UINT>(i);
        samplers[i].RegisterSpace = 0;
        samplers[i].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    }

    D3D12_ROOT_SIGNATURE_DESC rsd{};
    rsd.NumParameters = 2;
    rsd.pParameters = params;
    rsd.NumStaticSamplers = 3;
    rsd.pStaticSamplers = samplers;
    rsd.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    ID3DBlob* sig = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3D12SerializeRootSignature(&rsd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, &err);
    if (FAILED(hr)) {
        Logger::Instance().error("RenderCore", "D3D12SerializeRootSignature failed: {}",
                                 err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        if (err) err->Release();
        return false;
    }
    hr = device_->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&rootSig_));
    sig->Release();
    if (err) err->Release();
    if (FAILED(hr)) {
        Logger::Instance().error("RenderCore", "D3D12 CreateRootSignature failed");
        return false;
    }
    return true;
}

bool D3D12RenderDevice::createDescriptorHeaps() {
    srvDescSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    rtvDescSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    dsvDescSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);

    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.NumDescriptors = kSrvHeapSize;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&srvHeap_)))) return false;
    hd.NumDescriptors = kRtvHeapSize;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvHeap_)))) return false;
    hd.NumDescriptors = kDsvHeapSize;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&dsvHeap_)))) return false;

    backDepthDsvSlot_ = allocDsvSlot();
    backDepthDsvAllocated_ = true;
    return true;
}

bool D3D12RenderDevice::createFrameObjects() {
    for (int i = 0; i < 2; ++i) {
        if (FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators_[i])))) return false;
    }
    if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators_[0], nullptr, IID_PPV_ARGS(&cmd_)))) return false;
    cmd_->Close();
    if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) return false;
    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);

    ring_ = createCommittedBuffer(kRingPerSlot * 2, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!ring_) return false;
    if (FAILED(ring_->Map(0, nullptr, reinterpret_cast<void**>(&ringMapped_)))) return false;
    ringGpuBase_ = ring_->GetGPUVirtualAddress();
    return true;
}

ID3D12Resource* D3D12RenderDevice::createCommittedBuffer(UINT64 bytes, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state, D3D12_RESOURCE_FLAGS flags) {
    D3D12_RESOURCE_DESC d = BufferDesc(bytes);
    d.Flags = flags;
    ID3D12Resource* res = nullptr;
    D3D12_HEAP_PROPERTIES hp = HeapProps(heap);
    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&res));
    if (FAILED(hr)) {
        Logger::Instance().error("RenderCore", "D3D12 CreateCommittedResource(buffer {} bytes) failed (hr=0x{:08x})", bytes, static_cast<unsigned>(hr));
        return nullptr;
    }
    return res;
}

ID3D12Resource* D3D12RenderDevice::createCommittedTexture2D(DXGI_FORMAT fmt, UINT w, UINT h, D3D12_RESOURCE_FLAGS flags, UINT16 mips, D3D12_RESOURCE_STATES state) {
    D3D12_RESOURCE_DESC d = TexDesc2D(fmt, w, h, flags, mips);
    ID3D12Resource* res = nullptr;
    D3D12_HEAP_PROPERTIES hp = HeapProps(D3D12_HEAP_TYPE_DEFAULT);
    HRESULT hr = device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr, IID_PPV_ARGS(&res));
    if (FAILED(hr)) {
        Logger::Instance().error("RenderCore", "D3D12 CreateCommittedResource(tex {}x{}) failed (hr=0x{:08x})", w, h, static_cast<unsigned>(hr));
        return nullptr;
    }
    return res;
}

bool D3D12RenderDevice::createSwapchain(int width, int height) {
    swapW_ = width;
    swapH_ = height;
    if (!swap_) {
        DXGI_SWAP_CHAIN_DESC1 sd{};
        sd.Width = static_cast<UINT>(width);
        sd.Height = static_cast<UINT>(height);
        sd.Format = kBackbufferFormat;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = kBackBuffers;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        IDXGISwapChain1* sc1 = nullptr;
        HRESULT hr = factory_->CreateSwapChainForHwnd(queue_, hwnd_, &sd, nullptr, nullptr, &sc1);
        if (FAILED(hr) || !sc1) {
            Logger::Instance().error("RenderCore", "D3D12 CreateSwapChainForHwnd failed (hr=0x{:08x})", static_cast<unsigned>(hr));
            return false;
        }
        hr = sc1->QueryInterface(IID_PPV_ARGS(&swap_));
        sc1->Release();
        if (FAILED(hr)) return false;
        factory_->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);
    }

    // (Re)create the dedicated backbuffer RTV heap + views.
    destroySwapchainBuffers();
    D3D12_DESCRIPTOR_HEAP_DESC hd{};
    hd.NumDescriptors = kBackBuffers;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (FAILED(device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&rtvBackHeap_)))) return false;
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvBackHeap_->GetCPUDescriptorHandleForHeapStart();
    for (int i = 0; i < kBackBuffers; ++i) {
        if (FAILED(swap_->GetBuffer(static_cast<UINT>(i), IID_PPV_ARGS(&backBuffers_[i])))) return false;
        device_->CreateRenderTargetView(backBuffers_[i], nullptr, rtv);
        backStates_[i] = D3D12_RESOURCE_STATE_COMMON;
        rtv.ptr += rtvDescSize_;
    }
    allocateBackDepth();
    return true;
}

void D3D12RenderDevice::allocateBackDepth() {
    SafeRelease(backDepth_);
    backDepth_ = createCommittedTexture2D(kDepthFormat, static_cast<UINT>(swapW_), static_cast<UINT>(swapH_), D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, 1, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!backDepth_) return;
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = kDepthFormat;
    dsvd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(backDepth_, &dsvd, dsvCpu(backDepthDsvSlot_));
}

void D3D12RenderDevice::destroySwapchainBuffers() {
    for (int i = 0; i < kBackBuffers; ++i) SafeRelease(backBuffers_[i]);
    SafeRelease(rtvBackHeap_);
}

bool D3D12RenderDevice::resizeSwapchain(int width, int height) {
    waitForAllFrames();
    destroySwapchainBuffers();
    HRESULT hr = swap_->ResizeBuffers(kBackBuffers, static_cast<UINT>(width), static_cast<UINT>(height), kBackbufferFormat, 0);
    if (FAILED(hr)) {
        Logger::Instance().error("RenderCore", "D3D12 ResizeBuffers failed (hr=0x{:08x})", static_cast<unsigned>(hr));
        return false;
    }
    swapW_ = width;
    swapH_ = height;
    return createSwapchain(width, height);
}

void D3D12RenderDevice::createFallbackTexture() {
    // 1x1 white texture used for unbound texture units.
    const uint32_t white = 0xFFFFFFFFu;
    auto levels = util::BuildMipChain(reinterpret_cast<const uint8_t*>(&white), 1, 1, false);
    TextureHandle h = makeTextureFromLevels(1, 1, levels);
    if (h != 0) {
        fallbackSlot_ = slotOfTexture(h);
    } else {
        fallbackSlot_ = allocPersistentSlot();
    }
}

TextureHandle D3D12RenderDevice::makeTextureFromLevels(int w, int h, const std::vector<util::MipLevel>& levels) {
    const uint32_t mipCount = static_cast<uint32_t>(levels.size());
    ID3D12Resource* res = createCommittedTexture2D(DXGI_FORMAT_R8G8B8A8_UNORM, static_cast<UINT>(w), static_cast<UINT>(h), D3D12_RESOURCE_FLAG_NONE, static_cast<UINT16>(mipCount), D3D12_RESOURCE_STATE_COPY_DEST);
    if (!res) return 0;

    // Build upload buffer (rows padded to 256).
    UINT64 total = 0;
    std::vector<UINT> rowPitches(levels.size());
    std::vector<UINT64> offsets(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        UINT rp = AlignUint(static_cast<UINT>(levels[i].width) * 4u, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        rowPitches[i] = rp;
        offsets[i] = total;
        total += static_cast<UINT64>(rp) * static_cast<UINT64>(levels[i].height);
    }
    ID3D12Resource* upload = createCommittedBuffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!upload) {
        res->Release();
        return 0;
    }
    uint8_t* mapped = nullptr;
    if (FAILED(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
        upload->Release();
        res->Release();
        return 0;
    }
    for (size_t i = 0; i < levels.size(); ++i) {
        const uint8_t* src = levels[i].rgba.data();
        uint8_t* dst = mapped + offsets[i];
        for (int y = 0; y < levels[i].height; ++y) {
            std::memcpy(dst + static_cast<size_t>(y) * rowPitches[i], src + static_cast<size_t>(y) * levels[i].width * 4u, static_cast<size_t>(levels[i].width) * 4u);
        }
    }
    upload->Unmap(0, nullptr);

    auto recordCopy = [&](ID3D12GraphicsCommandList* cl) {
        for (size_t i = 0; i < levels.size(); ++i) {
            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = res;
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            dstLoc.SubresourceIndex = static_cast<UINT>(i);
            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = upload;
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            srcLoc.PlacedFootprint.Offset = offsets[i];
            srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            srcLoc.PlacedFootprint.Footprint.Width = static_cast<UINT>(levels[i].width);
            srcLoc.PlacedFootprint.Footprint.Height = static_cast<UINT>(levels[i].height);
            srcLoc.PlacedFootprint.Footprint.Depth = 1;
            srcLoc.PlacedFootprint.Footprint.RowPitch = rowPitches[i];
            cl->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
        }
        transitionBarrier(res, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    };

    if (frameActive_) {
        recordCopy(cmd_);
        frameUploads_[frameSlot_].push_back(upload);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            waitForAllFrames();
            allocators_[0]->Reset();
            cmd_->Reset(allocators_[0], nullptr);
            uploadBatchOpen_ = true;
        }
        recordCopy(cmd_);
        batchUploads_.push_back(upload);
        batchUploadBytes_ += static_cast<size_t>(total);
        if (batchUploadBytes_ >= 128u * 1024u * 1024u) {
            cmd_->Close();
            ID3D12CommandList* lists[1] = {cmd_};
            queue_->ExecuteCommandLists(1, lists);
            const UINT64 v = nextFenceValue_++;
            queue_->Signal(fence_, v);
            waitForFence(v);
            for (ID3D12Resource* r : batchUploads_) if (r) r->Release();
            batchUploads_.clear();
            batchUploadBytes_ = 0;
            uploadBatchOpen_ = false;
        }
    } else {
        waitForAllFrames();
        allocators_[0]->Reset();
        cmd_->Reset(allocators_[0], nullptr);
        recordCopy(cmd_);
        cmd_->Close();
        ID3D12CommandList* lists[1] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        const UINT64 v = nextFenceValue_++;
        queue_->Signal(fence_, v);
        waitForFence(v);
        upload->Release();
    }

    const UINT srvSlot = allocPersistentSlot();
    writeSrv(srvSlot, res, DXGI_FORMAT_R8G8B8A8_UNORM, mipCount);
    const TextureHandle handle = srvGpu(srvSlot).ptr;
    D3D12Texture back;
    back.res = res;
    back.w = w;
    back.h = h;
    back.srvSlot = srvSlot;
    back.mipCount = mipCount;
    back.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    textures_[handle] = back;
    handleToSlot_[handle] = srvSlot;
    return handle;
}

TextureHandle D3D12RenderDevice::makeR8Texture(int w, int h, const void* pixels) {
    ID3D12Resource* res = createCommittedTexture2D(DXGI_FORMAT_R8_UNORM, static_cast<UINT>(w), static_cast<UINT>(h),
                                                   D3D12_RESOURCE_FLAG_NONE, 1, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!res) return 0;

    const UINT rowPitch = AlignUint(static_cast<UINT>(w), D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const UINT64 total = static_cast<UINT64>(rowPitch) * static_cast<UINT64>(h);
    ID3D12Resource* upload = createCommittedBuffer(total, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!upload) {
        res->Release();
        return 0;
    }
    uint8_t* mapped = nullptr;
    if (FAILED(upload->Map(0, nullptr, reinterpret_cast<void**>(&mapped)))) {
        upload->Release();
        res->Release();
        return 0;
    }
    const uint8_t* src = static_cast<const uint8_t*>(pixels);
    for (int y = 0; y < h; ++y) {
        std::memcpy(mapped + static_cast<size_t>(y) * rowPitch, src + static_cast<size_t>(y) * static_cast<size_t>(w),
                    static_cast<size_t>(w));
    }
    upload->Unmap(0, nullptr);

    auto recordCopy = [&](ID3D12GraphicsCommandList* cl) {
        D3D12_TEXTURE_COPY_LOCATION dstLoc{};
        dstLoc.pResource = res;
        dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dstLoc.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION srcLoc{};
        srcLoc.pResource = upload;
        srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        srcLoc.PlacedFootprint.Offset = 0;
        srcLoc.PlacedFootprint.Footprint.Format = DXGI_FORMAT_R8_UNORM;
        srcLoc.PlacedFootprint.Footprint.Width = static_cast<UINT>(w);
        srcLoc.PlacedFootprint.Footprint.Height = static_cast<UINT>(h);
        srcLoc.PlacedFootprint.Footprint.Depth = 1;
        srcLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;
        cl->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
        transitionBarrier(res, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    };

    if (frameActive_) {
        recordCopy(cmd_);
        frameUploads_[frameSlot_].push_back(upload);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            waitForAllFrames();
            allocators_[0]->Reset();
            cmd_->Reset(allocators_[0], nullptr);
            uploadBatchOpen_ = true;
        }
        recordCopy(cmd_);
        batchUploads_.push_back(upload);
        batchUploadBytes_ += static_cast<size_t>(total);
    } else {
        waitForAllFrames();
        allocators_[0]->Reset();
        cmd_->Reset(allocators_[0], nullptr);
        recordCopy(cmd_);
        cmd_->Close();
        ID3D12CommandList* lists[1] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        const UINT64 v = nextFenceValue_++;
        queue_->Signal(fence_, v);
        waitForFence(v);
        upload->Release();
    }

    const UINT srvSlot = allocPersistentSlot();
    writeSrv(srvSlot, res, DXGI_FORMAT_R8_UNORM, 1);
    const TextureHandle handle = srvGpu(srvSlot).ptr;
    D3D12Texture back;
    back.res = res;
    back.w = w;
    back.h = h;
    back.srvSlot = srvSlot;
    back.mipCount = 1;
    back.format = TextureFormat::R8;
    back.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    textures_[handle] = back;
    handleToSlot_[handle] = srvSlot;
    return handle;
}

TextureHandle D3D12RenderDevice::createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                               TextureFormat format) {
    (void)sampler;
    if (format == TextureFormat::R8) {
        return makeR8Texture(width, height, pixels);
    }
    auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, mipmap);
    return makeTextureFromLevels(width, height, levels);
}

TextureHandle D3D12RenderDevice::updateTexture(TextureHandle tex, int width, int height, const void* pixels) {
    auto it = textures_.find(tex);
    if (it == textures_.end()) return tex;
    D3D12Texture& t = it->second;
    const bool isR8 = (t.format == TextureFormat::R8);
    if (t.w != width || t.h != height) {
        // Size changed: create a new texture and retire the old one.
        TextureHandle nh = 0;
        if (isR8) {
            nh = makeR8Texture(width, height, pixels);
        } else {
            auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, false);
            nh = makeTextureFromLevels(width, height, levels);
        }
        if (nh == 0) return tex;
        freePersistentSlot(t.srvSlot);
        handleToSlot_.erase(tex);
        releaseOrRetire(t.res);
        textures_.erase(it);
        return nh;
    }

    // Same size: record a copy from the per-frame upload ring into the current command list.
    const UINT bpp = isR8 ? 1u : 4u;
    const UINT rowPitch = AlignUint(static_cast<UINT>(width) * bpp, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
    const size_t total = static_cast<size_t>(rowPitch) * static_cast<size_t>(height);
    void* cpu = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
    if (!allocRing(total, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT, &cpu, &gpu)) return tex;
    const uint8_t* src = static_cast<const uint8_t*>(pixels);
    const size_t srcRowBytes = static_cast<size_t>(width) * bpp;
    for (int y = 0; y < height; ++y) {
        std::memcpy(static_cast<uint8_t*>(cpu) + static_cast<size_t>(y) * rowPitch,
                    src + static_cast<size_t>(y) * srcRowBytes, srcRowBytes);
    }
    transitionTex(t, D3D12_RESOURCE_STATE_COPY_DEST);
    D3D12_TEXTURE_COPY_LOCATION dstLoc{};
    dstLoc.pResource = t.res;
    dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dstLoc.SubresourceIndex = 0;
    D3D12_TEXTURE_COPY_LOCATION srcLoc{};
    srcLoc.pResource = ring_;
    srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    srcLoc.PlacedFootprint.Offset = gpu - ringGpuBase_;
    srcLoc.PlacedFootprint.Footprint.Format = isR8 ? DXGI_FORMAT_R8_UNORM : DXGI_FORMAT_R8G8B8A8_UNORM;
    srcLoc.PlacedFootprint.Footprint.Width = static_cast<UINT>(width);
    srcLoc.PlacedFootprint.Footprint.Height = static_cast<UINT>(height);
    srcLoc.PlacedFootprint.Footprint.Depth = 1;
    srcLoc.PlacedFootprint.Footprint.RowPitch = rowPitch;
    cmd_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
    transitionTex(t, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    return tex;
}

void D3D12RenderDevice::destroyTexture(TextureHandle tex) {
    auto it = textures_.find(tex);
    if (it == textures_.end()) return;
    freePersistentSlot(it->second.srvSlot);
    handleToSlot_.erase(tex);
    releaseOrRetire(it->second.res);
    textures_.erase(it);
}

RenderTargetHandle D3D12RenderDevice::createRenderTarget(int width, int height) {
    ID3D12Resource* color = createCommittedTexture2D(DXGI_FORMAT_R8G8B8A8_UNORM, static_cast<UINT>(width), static_cast<UINT>(height),
                                                      D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, 1, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    if (!color) return 0;
    ID3D12Resource* depth = createCommittedTexture2D(kDepthFormat, static_cast<UINT>(width), static_cast<UINT>(height),
                                                     D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, 1, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!depth) {
        color->Release();
        return 0;
    }
    const UINT srvSlot = allocPersistentSlot();
    writeSrv(srvSlot, color, DXGI_FORMAT_R8G8B8A8_UNORM, 1);
    const TextureHandle texHandle = srvGpu(srvSlot).ptr;

    D3D12Target rt;
    rt.colorHandle = texHandle;
    rt.depthRes = depth;
    rt.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    rt.rtvSlot = allocRtvSlot();
    rt.dsvSlot = allocDsvSlot();
    rt.w = width;
    rt.h = height;
    device_->CreateRenderTargetView(color, nullptr, rtvCpu(rt.rtvSlot));
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = kDepthFormat;
    dsvd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth, &dsvd, dsvCpu(rt.dsvSlot));

    D3D12Texture texRec;
    texRec.res = color;
    texRec.w = width;
    texRec.h = height;
    texRec.srvSlot = srvSlot;
    texRec.mipCount = 1;
    texRec.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    textures_[texHandle] = texRec;
    handleToSlot_[texHandle] = srvSlot;

    const RenderTargetHandle h = nextTarget_++;
    targets_[h] = rt;
    rtTextures_[h] = texHandle;
    return h;
}

void D3D12RenderDevice::destroyRenderTarget(RenderTargetHandle h) {
    auto it = targets_.find(h);
    if (it == targets_.end()) return;
    D3D12Target& rt = it->second;
    auto tit = textures_.find(rt.colorHandle);
    if (tit != textures_.end()) {
        freePersistentSlot(tit->second.srvSlot);
        handleToSlot_.erase(rt.colorHandle);
        releaseOrRetire(tit->second.res);
        textures_.erase(tit);
    }
    releaseOrRetire(rt.depthRes);
    freeRtv_.push_back(rt.rtvSlot);
    freeDsv_.push_back(rt.dsvSlot);
    targets_.erase(it);
    rtTextures_.erase(h);
}

TextureHandle D3D12RenderDevice::renderTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

RenderTargetHandle D3D12RenderDevice::createShadowTarget(int size) {
    ID3D12Resource* depth = createCommittedTexture2D(DXGI_FORMAT_R32_TYPELESS, static_cast<UINT>(size), static_cast<UINT>(size),
                                                     D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, 1, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    if (!depth) return 0;

    D3D12Shadow s;
    s.res = depth;
    s.state = D3D12_RESOURCE_STATE_DEPTH_WRITE;
    s.size = size;
    s.dsvSlot = allocDsvSlot();
    D3D12_DEPTH_STENCIL_VIEW_DESC dsvd{};
    dsvd.Format = DXGI_FORMAT_D32_FLOAT;
    dsvd.ViewDimension = D3D12_DSV_DIMENSION_TEXTURE2D;
    device_->CreateDepthStencilView(depth, &dsvd, dsvCpu(s.dsvSlot));

    s.srvSlot = allocPersistentSlot();
    writeSrv(s.srvSlot, depth, DXGI_FORMAT_R32_FLOAT, 1);
    s.handle = srvGpu(s.srvSlot).ptr;
    handleToSlot_[s.handle] = s.srvSlot;

    const RenderTargetHandle h = nextTarget_++;
    shadows_[h] = s;
    rtTextures_[h] = s.handle;
    return h;
}

void D3D12RenderDevice::destroyShadowTarget(RenderTargetHandle h) {
    auto it = shadows_.find(h);
    if (it == shadows_.end()) return;
    freePersistentSlot(it->second.srvSlot);
    freeDsv_.push_back(it->second.dsvSlot);
    handleToSlot_.erase(it->second.handle);
    releaseOrRetire(it->second.res);
    shadows_.erase(it);
    rtTextures_.erase(h);
}

TextureHandle D3D12RenderDevice::shadowTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

void D3D12RenderDevice::ImGuiSrvAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* outCpu, D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
    auto* self = static_cast<D3D12RenderDevice*>(info->UserData);
    const UINT slot = self->allocPersistentSlot();
    *outCpu = self->srvCpu(slot);
    *outGpu = self->srvGpu(slot);
}

void D3D12RenderDevice::ImGuiSrvFree(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
    auto* self = static_cast<D3D12RenderDevice*>(info->UserData);
    const UINT slot = static_cast<UINT>((cpu.ptr - self->srvHeap_->GetCPUDescriptorHandleForHeapStart().ptr) / self->srvDescSize_);
    self->freePersistentSlot(slot);
}

bool D3D12RenderDevice::init(void* nativeWindow, int width, int height) {
    window_ = static_cast<GLFWwindow*>(nativeWindow);
    hwnd_ = glfwGetWin32Window(window_);
    if (!hwnd_) {
        Logger::Instance().error("RenderCore", "D3D12: failed to get HWND from GLFW window");
        return false;
    }
    if (!initDevice()) return false;
    if (!createRootSignature()) return false;
    if (!createDescriptorHeaps()) return false;
    if (!createFrameObjects()) return false;
    if (!createSwapchain(width > 0 ? width : 1280, height > 0 ? height : 720)) return false;
    createFallbackTexture();
    for (int i = 0; i < kNumPrograms; ++i) {
        programs_[i].cbSize = ProgramUniformSize(i);
        programs_[i].cpu.assign(programs_[i].cbSize, 0);
    }

    if (ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplGlfw_InitForOther(window_, true);
        ImGui_ImplDX12_InitInfo info{};
        info.Device = device_;
        info.CommandQueue = queue_;
        info.NumFramesInFlight = kBackBuffers;
        info.RTVFormat = kBackbufferFormat;
        info.DSVFormat = kDepthFormat;
        info.UserData = this;
        info.SrvDescriptorHeap = srvHeap_;
        info.SrvDescriptorAllocFn = &D3D12RenderDevice::ImGuiSrvAlloc;
        info.SrvDescriptorFreeFn = &D3D12RenderDevice::ImGuiSrvFree;
        if (!ImGui_ImplDX12_Init(&info)) {
            Logger::Instance().error("RenderCore", "ImGui_ImplDX12_Init failed");
            return false;
        }
        imGuiInited_ = true;
    }
    return true;
}

void D3D12RenderDevice::shutdown() {
    if (device_) waitForAllFrames();
    if (imGuiInited_) {
        ImGui_ImplDX12_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        imGuiInited_ = false;
    }
    for (auto& [_, pso] : psoCache_) SafeRelease(pso);
    psoCache_.clear();
    for (auto& [_, vb] : vbs_) SafeRelease(vb.res);
    vbs_.clear();
    for (auto& [_, ib] : ibs_) SafeRelease(ib.res);
    ibs_.clear();
    for (auto& [_, t] : textures_) SafeRelease(t.res);
    textures_.clear();
    for (auto& [_, t] : targets_) SafeRelease(t.depthRes);
    targets_.clear();
    for (auto& [_, s] : shadows_) SafeRelease(s.res);
    shadows_.clear();
    for (auto& v : retired_) for (auto* r : v) if (r) r->Release();
    retired_[0].clear(); retired_[1].clear();
    for (auto& v : frameUploads_) for (auto* r : v) if (r) r->Release();
    frameUploads_[0].clear(); frameUploads_[1].clear();
    if (ring_) { ring_->Unmap(0, nullptr); SafeRelease(ring_); }
    ringMapped_ = nullptr;
    if (fenceEvent_) { CloseHandle(fenceEvent_); fenceEvent_ = nullptr; }
    SafeRelease(fence_);
    SafeRelease(cmd_);
    for (auto& a : allocators_) SafeRelease(a);
    destroySwapchainBuffers();
    SafeRelease(backDepth_);
    SafeRelease(swap_);
    SafeRelease(queue_);
    SafeRelease(device_);
    SafeRelease(rootSig_);
    SafeRelease(srvHeap_);
    SafeRelease(rtvHeap_);
    SafeRelease(dsvHeap_);
    SafeRelease(factory_);
    window_ = nullptr;
    hwnd_ = nullptr;
}

// ---------------------------------------------------------------------------
// Frame lifecycle
// ---------------------------------------------------------------------------

void D3D12RenderDevice::beginFrame(int width, int height, const float clearColor[4]) {
    std::memcpy(clearColor_, clearColor, sizeof(clearColor_));
    if (width <= 0 || height <= 0 || !swap_) {
        skipFrame_ = true;
        frameActive_ = false;
        return;
    }
    skipFrame_ = false;
    frameSlot_ = nextFrameSlot_;
    nextFrameSlot_ = 1 - nextFrameSlot_;

    waitForFence(fenceValues_[frameSlot_]);
    for (auto* r : retired_[frameSlot_]) if (r) r->Release();
    retired_[frameSlot_].clear();
    for (auto* r : frameUploads_[frameSlot_]) if (r) r->Release();
    frameUploads_[frameSlot_].clear();

    if (width != swapW_ || height != swapH_) {
        if (!resizeSwapchain(width, height)) {
            skipFrame_ = true;
            return;
        }
    }

    allocators_[frameSlot_]->Reset();
    cmd_->Reset(allocators_[frameSlot_], nullptr);
    ID3D12DescriptorHeap* heaps[1] = {srvHeap_};
    cmd_->SetDescriptorHeaps(1, heaps);
    cmd_->SetGraphicsRootSignature(rootSig_);

    ringCursor_[frameSlot_] = 0;
    tempCursor_[frameSlot_] = 0;
    curProg_ = 0;
    blend_ = BlendMode::Alpha;
    depthTest_ = true;
    depthWrite_ = true;
    for (auto& u : units_) u = 0;
    backbufferUsed_ = false;
    passKind_ = PassKind::None;
    curPassTarget_ = 0;
    frameActive_ = true;

    imgIdx_ = swap_->GetCurrentBackBufferIndex();
    transitionBackbuffer(imgIdx_, D3D12_RESOURCE_STATE_RENDER_TARGET);
}

void D3D12RenderDevice::newFrameImGui() {
    if (!imGuiInited_) return;
    ImGui_ImplDX12_NewFrame();
    ImGui_ImplGlfw_NewFrame();
}

void D3D12RenderDevice::presentFrame(ImDrawData* drawData) {
    if (skipFrame_ || !frameActive_) return;

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvBackHeap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(imgIdx_) * rtvDescSize_;
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvCpu(backDepthDsvSlot_);

    if (!backbufferUsed_) {
        cmd_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        setViewportScissor(swapW_, swapH_);
        cmd_->ClearRenderTargetView(rtv, clearColor_, 0, nullptr);
        cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, 1.0f, 0, 0, nullptr);
    }
    if (drawData && imGuiInited_) {
        cmd_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        setViewportScissor(swapW_, swapH_);
        ImGui_ImplDX12_RenderDrawData(drawData, cmd_);
    }

    ID3D12Resource* readback = nullptr;
    UINT readbackRowPitch = 0;
    if (captureRequested_) {
        readbackRowPitch = AlignUint(static_cast<UINT>(swapW_) * 4u, D3D12_TEXTURE_DATA_PITCH_ALIGNMENT);
        readback = createCommittedBuffer(static_cast<UINT64>(readbackRowPitch) * static_cast<UINT64>(swapH_), D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        if (readback) {
            transitionBackbuffer(imgIdx_, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION dstLoc{};
            dstLoc.pResource = readback;
            dstLoc.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
            dstLoc.PlacedFootprint.Footprint.Format = kBackbufferFormat;
            dstLoc.PlacedFootprint.Footprint.Width = static_cast<UINT>(swapW_);
            dstLoc.PlacedFootprint.Footprint.Height = static_cast<UINT>(swapH_);
            dstLoc.PlacedFootprint.Footprint.Depth = 1;
            dstLoc.PlacedFootprint.Footprint.RowPitch = readbackRowPitch;
            D3D12_TEXTURE_COPY_LOCATION srcLoc{};
            srcLoc.pResource = backBuffers_[imgIdx_];
            srcLoc.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
            srcLoc.SubresourceIndex = 0;
            cmd_->CopyTextureRegion(&dstLoc, 0, 0, 0, &srcLoc, nullptr);
        }
    }
    transitionBackbuffer(imgIdx_, D3D12_RESOURCE_STATE_PRESENT);

    cmd_->Close();
    ID3D12CommandList* lists[1] = {cmd_};
    queue_->ExecuteCommandLists(1, lists);
    const UINT64 signalValue = nextFenceValue_++;
    queue_->Signal(fence_, signalValue);
    fenceValues_[frameSlot_] = signalValue;

    if (readback) {
        waitForFence(signalValue);
        doCapture(readback, signalValue, readbackRowPitch);
        readback->Release();
        captureRequested_ = false;
    }
    swap_->Present(vsync_ ? 1 : 0, 0);
    frameActive_ = false;
}

void D3D12RenderDevice::doCapture(ID3D12Resource* readback, UINT64, UINT rowPitch) {
    void* mapped = nullptr;
    if (FAILED(readback->Map(0, nullptr, &mapped))) return;
    captureW_ = swapW_;
    captureH_ = swapH_;
    captureData_.resize(static_cast<size_t>(captureW_) * static_cast<size_t>(captureH_) * 4u);
    const uint8_t* src = static_cast<const uint8_t*>(mapped);
    for (int y = 0; y < captureH_; ++y) {
        const int srcRow = captureH_ - 1 - y;  // bottom-up (GL convention)
        std::memcpy(&captureData_[static_cast<size_t>(y) * captureW_ * 4u], src + static_cast<size_t>(srcRow) * rowPitch, static_cast<size_t>(captureW_) * 4u);
    }
    readback->Unmap(0, nullptr);
}

bool D3D12RenderDevice::fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) {
    if (captureData_.empty()) return false;
    outRgba = std::move(captureData_);
    outW = captureW_;
    outH = captureH_;
    captureData_.clear();
    return true;
}

// ---------------------------------------------------------------------------
// Programs / state / draw
// ---------------------------------------------------------------------------

void* D3D12RenderDevice::uniformData(ProgramHandle prog) noexcept {
    const int idx = static_cast<int>(prog) - 1;
    if (idx < 0 || idx >= kNumPrograms) return nullptr;
    uniformDirty_[idx] = true;
    return programs_[idx].cpu.data();
}

void D3D12RenderDevice::setTextureUnit(int unit, TextureHandle tex) {
    if (unit >= 0 && unit < 16) units_[unit] = tex;
}

ID3D12PipelineState* D3D12RenderDevice::getPipeline(int progIdx, VertexFormat fmt, PassKind kind, BlendMode blend, bool depthTest, bool depthWrite) {
    const uint32_t key = static_cast<uint32_t>(progIdx)
                       | (static_cast<uint32_t>(fmt) << 4)
                       | (static_cast<uint32_t>(kind) << 8)
                       | (static_cast<uint32_t>(blend) << 10)
                       | ((depthTest ? 1u : 0u) << 12)
                       | ((depthWrite ? 1u : 0u) << 13);
    auto it = psoCache_.find(key);
    if (it != psoCache_.end()) return it->second;

    const WceShaderBlob& vsb = kShaderPrograms_D3D12[progIdx][0];
    const WceShaderBlob& psb = kShaderPrograms_D3D12[progIdx][1];
    if (!vsb.data || !vsb.size) return nullptr;

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd{};
    pd.pRootSignature = rootSig_;
    pd.VS = {vsb.data, vsb.size};
    if (psb.data && psb.size) pd.PS = {psb.data, psb.size};

    auto& rt = pd.BlendState.RenderTarget[0];
    if (blend == BlendMode::Alpha || blend == BlendMode::Additive) {
        rt.BlendEnable = TRUE;
        rt.SrcBlend = D3D12_BLEND_SRC_ALPHA;
        rt.DestBlend = (blend == BlendMode::Additive) ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = D3D12_BLEND_OP_ADD;
        rt.SrcBlendAlpha = D3D12_BLEND_SRC_ALPHA;
        rt.DestBlendAlpha = (blend == BlendMode::Additive) ? D3D12_BLEND_ONE : D3D12_BLEND_INV_SRC_ALPHA;
        rt.BlendOpAlpha = D3D12_BLEND_OP_ADD;
    }
    rt.RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = 0xFFFFFFFFu;

    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;

    pd.DepthStencilState.DepthEnable = depthTest ? TRUE : FALSE;
    pd.DepthStencilState.DepthWriteMask = depthWrite ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    pd.DepthStencilState.DepthFunc = D3D12_COMPARISON_FUNC_LESS_EQUAL;
    pd.DepthStencilState.StencilEnable = FALSE;

    InputLayoutDef layout = LayoutForFormat(fmt);
    pd.InputLayout = {layout.elems, layout.count};
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.SampleDesc.Count = 1;
    if (kind == PassKind::Shadow) {
        pd.NumRenderTargets = 0;
        pd.DSVFormat = kDepthFormat;
    } else {
        pd.NumRenderTargets = 1;
        pd.RTVFormats[0] = kBackbufferFormat;
        pd.DSVFormat = kDepthFormat;
    }

    ID3D12PipelineState* pso = nullptr;
    HRESULT hr = device_->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso));
    if (FAILED(hr) || !pso) {
        Logger::Instance().error("RenderCore", "D3D12 CreateGraphicsPipelineState failed (prog {}, hr=0x{:08x})", progIdx, static_cast<unsigned>(hr));
        psoCache_[key] = nullptr;
        return nullptr;
    }
    psoCache_[key] = pso;
    return pso;
}

void D3D12RenderDevice::draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) {
    if (!frameActive_ || skipFrame_ || indexCount <= 0 || passKind_ == PassKind::None) return;
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;

    ID3D12PipelineState* pso = getPipeline(idx, vbIt->second.fmt, passKind_, blend_, depthTest_, depthWrite_);
    if (!pso) return;
    if (boundPso_ != pso) {
        cmd_->SetPipelineState(pso);
        boundPso_ = pso;
    }

    D3D12Program& P = programs_[idx];
    if (uniformDirty_[idx] || lastCbGpu_[idx] == 0) {
        void* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        if (allocRing(P.cbSize, 256, &cpu, &gpu)) {
            std::memcpy(cpu, P.cpu.data(), P.cbSize);
            lastCbGpu_[idx] = gpu;
            uniformDirty_[idx] = false;
            cmd_->SetGraphicsRootConstantBufferView(0, gpu);
        }
    } else {
        cmd_->SetGraphicsRootConstantBufferView(0, lastCbGpu_[idx]);
    }

    const int ntex = ProgramTextureCount(idx);
    if (ntex > 0) {
        uint64_t h = 14695981039346656037ULL;
        for (int u = 0; u < ntex; ++u) {
            h ^= units_[u];
            h *= 1099511628211ULL;
        }
        if (!lastSrvValid_ || lastSrvCount_ != ntex || lastSrvHash_ != h) {
            const UINT base = allocTempSlots(static_cast<UINT>(ntex));
            for (int u = 0; u < ntex; ++u) {
                const UINT srcSlot = slotOfTexture(units_[u]);
                device_->CopyDescriptorsSimple(1, srvCpu(base + static_cast<UINT>(u)), srvCpu(srcSlot), D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            }
            lastSrvGpu_ = srvGpu(base);
            lastSrvHash_ = h;
            lastSrvCount_ = ntex;
            lastSrvValid_ = true;
            cmd_->SetGraphicsRootDescriptorTable(1, lastSrvGpu_);
        }
    }

    if (boundVbo_ != vbo) {
        cmd_->IASetVertexBuffers(0, 1, &vbIt->second.view);
        boundVbo_ = vbo;
    }
    if (boundIbo_ != ibo) {
        D3D12_INDEX_BUFFER_VIEW ibView{};
        ibView.BufferLocation = ibIt->second.view.BufferLocation;
        ibView.SizeInBytes = ibIt->second.view.SizeInBytes;
        ibView.Format = DXGI_FORMAT_R32_UINT;
        cmd_->IASetIndexBuffer(&ibView);
        boundIbo_ = ibo;
    }
    cmd_->DrawIndexedInstanced(static_cast<UINT>(indexCount), 1, 0, 0, 0);
}

void D3D12RenderDevice::drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                                      const void* instanceData, size_t instanceStride, uint32_t instanceCount) {
    if (!frameActive_ || skipFrame_ || indexCount <= 0 || passKind_ == PassKind::None ||
        !instanceData || instanceStride != sizeof(EntityInstanceData) || instanceCount == 0) {
        return;
    }
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;

    const size_t bytes = instanceStride * static_cast<size_t>(instanceCount);
    void* instCpu = nullptr;
    D3D12_GPU_VIRTUAL_ADDRESS instGpu = 0;
    if (!allocRing(bytes, 16, &instCpu, &instGpu)) return;
    std::memcpy(instCpu, instanceData, bytes);

    ID3D12PipelineState* pso = getPipeline(idx, VertexFormat::SimpleInstanced, passKind_, blend_, depthTest_, depthWrite_);
    if (!pso) return;
    if (boundPso_ != pso) {
        cmd_->SetPipelineState(pso);
        boundPso_ = pso;
    }

    D3D12Program& P = programs_[idx];
    if (uniformDirty_[idx] || lastCbGpu_[idx] == 0) {
        void* cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpu = 0;
        if (allocRing(P.cbSize, 256, &cpu, &gpu)) {
            std::memcpy(cpu, P.cpu.data(), P.cbSize);
            lastCbGpu_[idx] = gpu;
            uniformDirty_[idx] = false;
            cmd_->SetGraphicsRootConstantBufferView(0, gpu);
        }
    } else {
        cmd_->SetGraphicsRootConstantBufferView(0, lastCbGpu_[idx]);
    }

    D3D12_VERTEX_BUFFER_VIEW views[2]{};
    views[0] = vbIt->second.view;
    views[1].BufferLocation = instGpu;
    views[1].SizeInBytes = static_cast<UINT>(bytes);
    views[1].StrideInBytes = static_cast<UINT>(instanceStride);
    cmd_->IASetVertexBuffers(0, 2, views);
    boundVbo_ = 0;
    if (boundIbo_ != ibo) {
        D3D12_INDEX_BUFFER_VIEW ibView{};
        ibView.BufferLocation = ibIt->second.view.BufferLocation;
        ibView.SizeInBytes = ibIt->second.view.SizeInBytes;
        ibView.Format = DXGI_FORMAT_R32_UINT;
        cmd_->IASetIndexBuffer(&ibView);
        boundIbo_ = ibo;
    }
    cmd_->DrawIndexedInstanced(static_cast<UINT>(indexCount), static_cast<UINT>(instanceCount), 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

bool D3D12RenderDevice::recordUploadBuffer(ID3D12Resource* dst, const void* data, size_t bytes, D3D12_RESOURCE_STATES finalState) {
    ID3D12Resource* upload = createCommittedBuffer(bytes, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (!upload) return false;
    void* mapped = nullptr;
    if (FAILED(upload->Map(0, nullptr, &mapped))) {
        upload->Release();
        return false;
    }
    std::memcpy(mapped, data, bytes);
    upload->Unmap(0, nullptr);

    auto record = [&](ID3D12GraphicsCommandList* cl) {
        cl->CopyBufferRegion(dst, 0, upload, 0, bytes);
        transitionBarrier(dst, D3D12_RESOURCE_STATE_COPY_DEST, finalState);
    };
    if (frameActive_) {
        record(cmd_);
        frameUploads_[frameSlot_].push_back(upload);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            waitForAllFrames();
            allocators_[0]->Reset();
            cmd_->Reset(allocators_[0], nullptr);
            uploadBatchOpen_ = true;
        }
        record(cmd_);
        batchUploads_.push_back(upload);
        batchUploadBytes_ += bytes;
        if (batchUploadBytes_ >= 128u * 1024u * 1024u) {
            cmd_->Close();
            ID3D12CommandList* lists[1] = {cmd_};
            queue_->ExecuteCommandLists(1, lists);
            const UINT64 v = nextFenceValue_++;
            queue_->Signal(fence_, v);
            waitForFence(v);
            for (ID3D12Resource* r : batchUploads_) if (r) r->Release();
            batchUploads_.clear();
            batchUploadBytes_ = 0;
            uploadBatchOpen_ = false;
        }
    } else {
        waitForAllFrames();
        allocators_[0]->Reset();
        cmd_->Reset(allocators_[0], nullptr);
        record(cmd_);
        cmd_->Close();
        ID3D12CommandList* lists[1] = {cmd_};
        queue_->ExecuteCommandLists(1, lists);
        const UINT64 v = nextFenceValue_++;
        queue_->Signal(fence_, v);
        waitForFence(v);
        upload->Release();
    }
    return true;
}

BufferHandle D3D12RenderDevice::createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) {
    const D3D12_RESOURCE_STATES finalState = D3D12_RESOURCE_STATE_VERTEX_AND_CONSTANT_BUFFER;
    ID3D12Resource* res = createCommittedBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!res) return 0;
    if (!recordUploadBuffer(res, data, bytes, finalState)) {
        releaseOrRetire(res);
        return 0;
    }
    D3D12VB vb;
    vb.res = res;
    vb.fmt = fmt;
    vb.view.BufferLocation = res->GetGPUVirtualAddress();
    vb.view.SizeInBytes = static_cast<UINT>(bytes);
    vb.view.StrideInBytes = VertexStride(fmt);
    const BufferHandle h = nextBuffer_++;
    vbs_[h] = vb;
    return h;
}

BufferHandle D3D12RenderDevice::createIndexBuffer(const void* data, size_t bytes) {
    ID3D12Resource* res = createCommittedBuffer(bytes, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST);
    if (!res) return 0;
    if (!recordUploadBuffer(res, data, bytes, D3D12_RESOURCE_STATE_INDEX_BUFFER)) {
        releaseOrRetire(res);
        return 0;
    }
    D3D12VB ib;
    ib.res = res;
    ib.view.BufferLocation = res->GetGPUVirtualAddress();
    ib.view.SizeInBytes = static_cast<UINT>(bytes);
    ib.view.StrideInBytes = 4;
    const BufferHandle h = nextBuffer_++;
    ibs_[h] = ib;
    return h;
}

void D3D12RenderDevice::destroyVertexBuffer(BufferHandle h) {
    auto it = vbs_.find(h);
    if (it == vbs_.end()) return;
    releaseOrRetire(it->second.res);
    vbs_.erase(it);
}

void D3D12RenderDevice::destroyIndexBuffer(BufferHandle h) {
    auto it = ibs_.find(h);
    if (it == ibs_.end()) return;
    releaseOrRetire(it->second.res);
    ibs_.erase(it);
}

// ---------------------------------------------------------------------------
// Passes
// ---------------------------------------------------------------------------

bool D3D12RenderDevice::beginPass(const PassDesc& d) {
    if (!frameActive_ || skipFrame_) return false;
    passKind_ = PassKind::None;
    curPassTarget_ = 0;

    if (d.target == 0) {
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvBackHeap_->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(imgIdx_) * rtvDescSize_;
        D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvCpu(backDepthDsvSlot_);
        cmd_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
        setViewportScissor(d.width > 0 ? d.width : swapW_, d.height > 0 ? d.height : swapH_);
        if (d.clearColor) cmd_->ClearRenderTargetView(rtv, d.color, 0, nullptr);
        if (d.clearDepth) cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, d.depth, 0, 0, nullptr);
        passKind_ = PassKind::ColorDepth;
        backbufferUsed_ = true;
    } else {
        auto sit = shadows_.find(d.target);
        if (sit != shadows_.end()) {
            D3D12Shadow& s = sit->second;
            transitionShadow(s, D3D12_RESOURCE_STATE_DEPTH_WRITE);
            D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvCpu(s.dsvSlot);
            cmd_->OMSetRenderTargets(0, nullptr, FALSE, &dsv);
            setViewportScissor(d.width > 0 ? d.width : s.size, d.height > 0 ? d.height : s.size);
            if (d.clearDepth) cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, d.depth, 0, 0, nullptr);
            passKind_ = PassKind::Shadow;
            curPassTarget_ = d.target;
        } else {
            auto tit = targets_.find(d.target);
            if (tit == targets_.end()) return false;
            D3D12Target& t = tit->second;
            auto texIt = textures_.find(t.colorHandle);
            if (texIt == textures_.end()) return false;
            transitionTex(texIt->second, D3D12_RESOURCE_STATE_RENDER_TARGET);
            if (t.depthState != D3D12_RESOURCE_STATE_DEPTH_WRITE) {
                transitionBarrier(t.depthRes, t.depthState, D3D12_RESOURCE_STATE_DEPTH_WRITE);
                t.depthState = D3D12_RESOURCE_STATE_DEPTH_WRITE;
            }
            D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvCpu(t.rtvSlot);
            D3D12_CPU_DESCRIPTOR_HANDLE dsv = dsvCpu(t.dsvSlot);
            cmd_->OMSetRenderTargets(1, &rtv, FALSE, &dsv);
            setViewportScissor(d.width > 0 ? d.width : t.w, d.height > 0 ? d.height : t.h);
            if (d.clearColor) cmd_->ClearRenderTargetView(rtv, d.color, 0, nullptr);
            if (d.clearDepth) cmd_->ClearDepthStencilView(dsv, D3D12_CLEAR_FLAG_DEPTH, d.depth, 0, 0, nullptr);
            passKind_ = PassKind::ColorDepth;
            curPassTarget_ = d.target;
        }
    }
    blend_ = BlendMode::Alpha;
    depthTest_ = true;
    depthWrite_ = true;
    curProg_ = 0;
    for (auto& u : units_) u = 0;
    boundPso_ = nullptr;
    boundVbo_ = 0;
    boundIbo_ = 0;
    lastSrvValid_ = false;
    for (int i = 0; i < kNumPrograms; ++i) {
        uniformDirty_[i] = true;
        lastCbGpu_[i] = 0;
    }
    cmd_->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    return true;
}

void D3D12RenderDevice::endPass() {
    if (!frameActive_ || skipFrame_ || passKind_ == PassKind::None) return;
    if (passKind_ == PassKind::Shadow) {
        auto it = shadows_.find(curPassTarget_);
        if (it != shadows_.end()) {
            transitionShadow(it->second, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    } else if (curPassTarget_ != 0) {
        auto it = targets_.find(curPassTarget_);
        if (it != targets_.end()) {
            auto texIt = textures_.find(it->second.colorHandle);
            if (texIt != textures_.end()) transitionTex(texIt->second, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }
    }
    passKind_ = PassKind::None;
    curPassTarget_ = 0;
}

} // namespace

std::unique_ptr<IRenderDevice> CreateD3D12RenderDevice() {
    return std::make_unique<D3D12RenderDevice>();
}

} // namespace wce::rhi