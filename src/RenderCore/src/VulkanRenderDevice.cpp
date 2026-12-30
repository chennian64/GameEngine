// Vulkan 1.1 render device (dynamic loading of vulkan-1.dll, no link dependency).
// - Shaders: shared HLSL compiled to SPIR-V (dxc -spirv)
// - Descriptor set 0: binding 0 UBO (dynamic), 1000..1015 sampled images, 2000..2002 samplers
// - Classic render passes (swap render / swap ui / offscreen RT / shadow depth)
// - Per-frame command buffer + descriptor pool + UBO ring; 2 frames in flight
// - ImGui via ImGui_ImplVulkan (loads its function table through our loader)

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#define VK_USE_PLATFORM_WIN32_KHR
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <vulkan/vulkan.h>

#include <GLFW/glfw3.h>

#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "RenderDeviceUtil.hpp"
#include "CoreBase/Logger.hpp"

#include <backends/imgui_impl_glfw.h>
#include <backends/imgui_impl_vulkan.h>

#include <windows.h>

#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "shader_blobs_vulkan.inc"

namespace wce::rhi {
namespace {

constexpr int kNumPrograms = static_cast<int>(Program::Count);
constexpr int kFramesInFlight = 2;
constexpr size_t kUboPerSlot = 16u * 1024u * 1024u;
constexpr size_t kStagingRingPerSlot = 8u * 1024u * 1024u;
constexpr uint32_t kFramePoolSets = 2048;
constexpr uint32_t kUiPoolSets = 2048;

uint32_t ProgramUniformSizeVk(int idx) {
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

int ProgramTextureCountVk(int idx) {
    switch (static_cast<Program>(idx)) {
        case Program::Terrain: return 16;
        case Program::Skinned: return 4;
        case Program::FxQuad: return 1;
        case Program::Post: return 1;
        default: return 0;
    }
}

uint32_t VertexStrideVk(VertexFormat fmt) {
    switch (fmt) {
        case VertexFormat::Simple:
        case VertexFormat::SimpleInstanced: return 24;
        case VertexFormat::Skinned: return 80;
        case VertexFormat::Terrain: return 64;
        case VertexFormat::FxQuad: return 20;
    }
    return 24;
}

// Attributes must match the shaders' [[vk::location(n)]] numbers.
struct AttrDef { uint32_t loc; uint32_t binding; uint32_t offset; VkFormat fmt; };

int BuildAttrDefs(VertexFormat fmt, AttrDef* out) {
    switch (fmt) {
        case VertexFormat::Simple:
            out[0] = {0, 0, 0, VK_FORMAT_R32G32B32_SFLOAT};
            out[1] = {1, 0, 12, VK_FORMAT_R32G32B32_SFLOAT};
            return 2;
        case VertexFormat::Skinned:
            out[0] = {0, 0, 0, VK_FORMAT_R32G32B32_SFLOAT};
            out[1] = {1, 0, 12, VK_FORMAT_R32G32B32_SFLOAT};
            out[2] = {2, 0, 24, VK_FORMAT_R32G32_SFLOAT};
            out[3] = {3, 0, 32, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[4] = {4, 0, 48, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[5] = {5, 0, 64, VK_FORMAT_R32G32B32A32_SFLOAT};
            return 6;
        case VertexFormat::Terrain:
            out[0] = {0, 0, 0, VK_FORMAT_R32G32B32_SFLOAT};
            out[1] = {1, 0, 12, VK_FORMAT_R32G32B32_SFLOAT};
            out[2] = {2, 0, 24, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[3] = {3, 0, 40, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[4] = {4, 0, 56, VK_FORMAT_R32_SFLOAT};
            out[5] = {5, 0, 60, VK_FORMAT_R32_SFLOAT};
            return 6;
        case VertexFormat::FxQuad:
            out[0] = {0, 0, 0, VK_FORMAT_R32G32B32_SFLOAT};
            out[1] = {1, 0, 12, VK_FORMAT_R32G32_SFLOAT};
            return 2;
        case VertexFormat::SimpleInstanced:
            out[0] = {0, 0,  0, VK_FORMAT_R32G32B32_SFLOAT};
            out[1] = {1, 0, 12, VK_FORMAT_R32G32B32_SFLOAT};
            out[2] = {2, 1,  0, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[3] = {3, 1, 16, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[4] = {4, 1, 32, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[5] = {5, 1, 48, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[6] = {6, 1, 64, VK_FORMAT_R32G32B32A32_SFLOAT};
            out[7] = {7, 1, 80, VK_FORMAT_R32G32B32A32_SFLOAT};
            return 8;
    }
    return 0;
}

uint32_t AlignUp(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }

#define WCE_VK_FUNC_LIST(X) \
    X(vkCreateInstance) \
    X(vkEnumerateInstanceExtensionProperties) \
    X(vkDestroyInstance) \
    X(vkEnumeratePhysicalDevices) \
    X(vkGetPhysicalDeviceProperties) \
    X(vkGetPhysicalDeviceQueueFamilyProperties) \
    X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) \
    X(vkGetPhysicalDeviceSurfaceFormatsKHR) \
    X(vkGetPhysicalDeviceSurfacePresentModesKHR) \
    X(vkDestroySurfaceKHR) \
    X(vkCreateDevice) \
    X(vkDestroyDevice) \
    X(vkGetDeviceQueue) \
    X(vkDeviceWaitIdle) \
    X(vkCreateSwapchainKHR) \
    X(vkDestroySwapchainKHR) \
    X(vkGetSwapchainImagesKHR) \
    X(vkAcquireNextImageKHR) \
    X(vkQueuePresentKHR) \
    X(vkQueueSubmit) \
    X(vkQueueWaitIdle) \
    X(vkCreateImage) \
    X(vkDestroyImage) \
    X(vkGetImageMemoryRequirements) \
    X(vkBindImageMemory) \
    X(vkCreateImageView) \
    X(vkDestroyImageView) \
    X(vkCreateBuffer) \
    X(vkDestroyBuffer) \
    X(vkGetBufferMemoryRequirements) \
    X(vkBindBufferMemory) \
    X(vkAllocateMemory) \
    X(vkFreeMemory) \
    X(vkMapMemory) \
    X(vkUnmapMemory) \
    X(vkCreateCommandPool) \
    X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) \
    X(vkFreeCommandBuffers) \
    X(vkResetCommandPool) \
    X(vkResetCommandBuffer) \
    X(vkBeginCommandBuffer) \
    X(vkEndCommandBuffer) \
    X(vkCreateFence) \
    X(vkDestroyFence) \
    X(vkResetFences) \
    X(vkWaitForFences) \
    X(vkCreateSemaphore) \
    X(vkDestroySemaphore) \
    X(vkCreateRenderPass) \
    X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) \
    X(vkDestroyFramebuffer) \
    X(vkCreateShaderModule) \
    X(vkDestroyShaderModule) \
    X(vkCreateDescriptorSetLayout) \
    X(vkDestroyDescriptorSetLayout) \
    X(vkCreatePipelineLayout) \
    X(vkDestroyPipelineLayout) \
    X(vkCreateDescriptorPool) \
    X(vkDestroyDescriptorPool) \
    X(vkAllocateDescriptorSets) \
    X(vkFreeDescriptorSets) \
    X(vkUpdateDescriptorSets) \
    X(vkResetDescriptorPool) \
    X(vkCreateGraphicsPipelines) \
    X(vkDestroyPipeline) \
    X(vkCreateSampler) \
    X(vkDestroySampler) \
    X(vkCmdBeginRenderPass) \
    X(vkCmdEndRenderPass) \
    X(vkCmdBindPipeline) \
    X(vkCmdBindDescriptorSets) \
    X(vkCmdBindVertexBuffers) \
    X(vkCmdBindIndexBuffer) \
    X(vkCmdDrawIndexed) \
    X(vkCmdCopyBuffer) \
    X(vkCmdCopyBufferToImage) \
    X(vkCmdCopyImageToBuffer) \
    X(vkCmdPipelineBarrier) \
    X(vkCmdSetViewport) \
    X(vkCmdSetScissor)

struct VkFns {
#define WCE_VK_DECL_FN(name) PFN_##name name = nullptr;
    WCE_VK_FUNC_LIST(WCE_VK_DECL_FN)
#undef WCE_VK_DECL_FN
    PFN_vkGetInstanceProcAddr GetInstanceProcAddr = nullptr;
};

struct VkImageObj {
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
    VkFormat fmt = VK_FORMAT_UNDEFINED;
    uint32_t w = 0;
    uint32_t h = 0;
    uint32_t mips = 1;
};

struct VkBufferObj {
    VkBuffer buf = VK_NULL_HANDLE;
    VkDeviceMemory mem = VK_NULL_HANDLE;
    VkDeviceSize size = 0;
};

struct VkTextureRec {
    VkImageObj image;
    uint32_t mips = 1;
    SamplerKind sampler = SamplerKind::LinearClamp;
    TextureFormat format = TextureFormat::Rgba8;
    TextureHandle handle = 0;
};

struct VkTargetRec {
    TextureHandle colorHandle = 0;
    VkImageObj color;
    VkImageObj depth;
    VkFramebuffer fb = VK_NULL_HANDLE;
    int w = 0;
    int h = 0;
};

struct VkShadowRec {
    VkImageObj depth;
    VkFramebuffer fb = VK_NULL_HANDLE;
    TextureHandle handle = 0;
    int size = 0;
};

struct VkProgramRec {
    uint32_t cbSize = 0;
    std::vector<uint8_t> cpu;
};

enum class VkPassKind : uint8_t { None = 0, Swap = 1, Target = 2, Shadow = 3 };

class VulkanRenderDevice final : public IRenderDevice {
public:
    ~VulkanRenderDevice() override { shutdown(); }

    Backend backend() const noexcept override { return Backend::Vulkan; }
    const char* backendLabel() const noexcept override { return "Vulkan"; }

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
    void setVSync(bool enabled) override {
        if (vsync_ != enabled) {
            vsync_ = enabled;
            swapDirty_ = true;
        }
    }
    void beginResourceUploadBatch() override;
    void endResourceUploadBatch() override;

private:
    struct RetiredImage { VkImage img; VkDeviceMemory mem; VkImageView view; };

    // --- loading ---
    bool loadLibrary();
    bool loadInstanceLevel();
    bool loadAllFunctions();

    // --- setup ---
    bool createInstance();
    bool createSurface(void* nativeWindow);
    bool pickPhysicalDevice();
    bool createDevice();
    bool createRenderPasses();
    bool createDescriptorLayouts();
    bool createSamplers();
    bool createSwapchain(int width, int height);
    bool recreateSwapchain(int width, int height);
    void destroySwapchain();
    bool createFrameResources();
    void createFallbackTexture();
    void destroyFramebuffersAndViews();

    // --- resource helpers ---
    uint32_t findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const;
    bool createImageObj(VkImageObj& out, VkFormat fmt, uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags usage, VkImageAspectFlags aspect);
    void destroyImageObj(VkImageObj& obj);
    bool createBufferObj(VkBufferObj& out, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props);
    void destroyBufferObj(VkBufferObj& obj);
    VkFramebuffer createFramebuffer(VkRenderPass rp, const VkImageView* views, uint32_t count, uint32_t w, uint32_t h);
    VkDescriptorSet allocUiSet(VkImageView view, VkSampler sampler, VkImageLayout layout);
    VkSampler samplerForKind(SamplerKind kind) const;
    bool oneShotSubmit(const std::function<void(VkCommandBuffer)>& record);
    void recordUploadImage(VkImage img, uint32_t w, uint32_t h, const std::vector<util::MipLevel>& levels, bool restoreSampledLayout);
    void recordUploadImageSingleMip(VkImage img, uint32_t w, uint32_t h, const void* pixels, uint32_t bpp, bool restoreSampledLayout);
    void recordCopyBuffer(VkBuffer dst, VkDeviceSize size, const void* data);
    void flushUploadBatchNow();
    void reclaimFrameSlot(uint32_t slot);
    void retireImage(const VkImageObj& obj);
    void retireFramebuffer(VkFramebuffer fb);
    void retireUiSet(VkDescriptorSet ds);
    void retireBuffer(const VkBufferObj& obj);

    // --- commands ---
    void cmdBarrier(VkImage img, VkImageLayout oldL, VkImageLayout newL, VkAccessFlags srcAccess, VkAccessFlags dstAccess, VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage, uint32_t baseMip = 0, uint32_t mipCount = 1, VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT);
    void setViewportFlipY(int w, int h);
    VkPipeline getPipeline(int progIdx, VertexFormat fmt, VkPassKind kind, BlendMode blend, bool depthTest, bool depthWrite);
    VkDescriptorSet allocFrameSet();
    bool createFramePool(uint32_t sets, VkDescriptorPool& out);
    const VkTextureRec* findTexture(TextureHandle h) const;
    TextureHandle makeTexture(int w, int h, const std::vector<util::MipLevel>& levels, SamplerKind sampler);
    TextureHandle makeR8Texture(int w, int h, const void* pixels, SamplerKind sampler);
    void destroyTextureHandleNow(TextureHandle h, const VkTextureRec& rec);
    void waitDeviceIdle();

    static PFN_vkVoidFunction ImGuiLoader(const char* name, void* user);

    VkFns f_;
    HMODULE module_ = nullptr;

    GLFWwindow* window_ = nullptr;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice phys_ = VK_NULL_HANDLE;
    uint32_t queueFamily_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memProps_{};
    VkPhysicalDeviceProperties devProps_{};
    VkCommandPool uploadPool_ = VK_NULL_HANDLE;
    VkCommandBuffer uploadCmd_ = VK_NULL_HANDLE;
    VkFence uploadFence_ = VK_NULL_HANDLE;

    // swapchain
    VkFormat swapFormat_ = VK_FORMAT_B8G8R8A8_UNORM;
    VkColorSpaceKHR swapColorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> swapImages_;
    std::vector<VkImageView> swapViews_;
    std::vector<VkFramebuffer> fbSwapScene_;
    std::vector<VkFramebuffer> fbSwapUi_;
    std::vector<VkSemaphore> renderDoneSems_;
    VkImageObj backDepth_;
    uint32_t minSwapImages_ = 2;
    int swapW_ = 0;
    int swapH_ = 0;
    int reqW_ = 0;
    int reqH_ = 0;
    bool swapDirty_ = false;
    uint32_t imgIdx_ = 0;

    // render passes (persistent, not tied to swapchain instance)
    VkRenderPass rpSwapScene_ = VK_NULL_HANDLE;
    VkRenderPass rpSwapUi_ = VK_NULL_HANDLE;
    VkRenderPass rpScene_ = VK_NULL_HANDLE;
    VkRenderPass rpShadow_ = VK_NULL_HANDLE;

    // descriptors
    VkDescriptorSetLayout setLayout0_ = VK_NULL_HANDLE;   // engine: UBO + images + samplers
    VkPipelineLayout pipeLayout_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout uiSetLayout_ = VK_NULL_HANDLE;  // single combined image sampler
    VkDescriptorPool uiPool_ = VK_NULL_HANDLE;
    VkDescriptorPool framePools_[kFramesInFlight]{};
    uint32_t framePoolCap_[kFramesInFlight]{};
    std::vector<VkDescriptorPool> retiredFramePools_[kFramesInFlight];
    uint32_t frameDraws_ = 0;

    VkSampler sampLinearRepeat_ = VK_NULL_HANDLE;
    VkSampler sampLinearClamp_ = VK_NULL_HANDLE;
    VkSampler sampPointClamp_ = VK_NULL_HANDLE;

    // programs / pipelines
    VkProgramRec programs_[kNumPrograms];
    VkShaderModule modules_[kNumPrograms][2]{};
    std::unordered_map<uint32_t, VkPipeline> pipeCache_;

    // frame state
    VkCommandPool cmdPools_[kFramesInFlight]{};
    VkCommandBuffer cmdBufs_[kFramesInFlight]{};
    VkFence fences_[kFramesInFlight]{};
    VkSemaphore imgAvailSems_[kFramesInFlight]{};
    VkCommandBuffer cmd_ = VK_NULL_HANDLE;
    uint32_t frameSlot_ = 0;
    uint32_t nextFrameSlot_ = 0;
    bool frameActive_ = false;
    bool skipFrame_ = false;

    // UBO ring & persistent staging ring (eliminates per-frame vkAllocateMemory on updateTexture)
    VkBufferObj frameUbos_[kFramesInFlight];
    uint8_t* frameUboMapped_[kFramesInFlight]{};
    size_t frameUboCursor_ = 0;
    uint32_t uboAlign_ = 256;
    VkBufferObj frameStagingRing_[kFramesInFlight];
    uint8_t* frameStagingMapped_[kFramesInFlight]{};
    size_t frameStagingCursor_ = 0;

    // Out-of-frame batch upload state
    int uploadBatchDepth_ = 0;
    bool uploadBatchOpen_ = false;
    std::vector<VkBufferObj> batchStaging_;
    size_t batchStagingBytes_ = 0;
    bool vsync_ = true;

    // Per-frame descriptor set cache & per-pass pipeline/binding state caches
    std::unordered_map<uint64_t, VkDescriptorSet> frameSetCache_;
    VkPipeline boundPipe_ = VK_NULL_HANDLE;
    VkDescriptorSet boundDs_ = VK_NULL_HANDLE;
    uint32_t boundDynOff_ = UINT32_MAX;
    BufferHandle boundVbo_ = 0;
    BufferHandle boundIbo_ = 0;
    bool uniformDirty_[kNumPrograms]{};
    uint32_t lastUboOff_[kNumPrograms]{};
    bool hasLastUboOff_[kNumPrograms]{};

    // resource tables
    std::unordered_map<BufferHandle, VkBufferObj> vbs_;
    std::unordered_map<BufferHandle, VkBufferObj> ibs_;
    std::unordered_map<BufferHandle, VertexFormat> vbFmt_;
    BufferHandle nextBuffer_ = 1;

    std::unordered_map<TextureHandle, VkTextureRec> textures_;
    std::unordered_map<TextureHandle, uint8_t> isDepthTexture_;
    std::unordered_map<RenderTargetHandle, VkTargetRec> targets_;
    std::unordered_map<RenderTargetHandle, VkShadowRec> shadows_;
    std::unordered_map<RenderTargetHandle, TextureHandle> rtTextures_;
    RenderTargetHandle nextTarget_ = 1;

    VkTextureRec fallback_;
    TextureHandle fallbackHandle_ = 0;

    // retired objects (freed when the owning frame slot is reused)
    std::vector<RetiredImage> retiredImages_[kFramesInFlight];
    std::vector<VkFramebuffer> retiredFbs_[kFramesInFlight];
    std::vector<VkDescriptorSet> retiredUiSets_[kFramesInFlight];
    std::vector<VkBufferObj> retiredBuffers_[kFramesInFlight];
    std::vector<VkBufferObj> frameStaging_[kFramesInFlight];

    // state
    bool imGuiInited_ = false;
    bool backbufferUsed_ = false;
    float clearColor_[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    VkPassKind passKind_ = VkPassKind::None;
    RenderTargetHandle curPassTarget_ = 0;
    ProgramHandle curProg_ = 0;
    TextureHandle units_[16]{};
    BlendMode blend_ = BlendMode::Alpha;
    bool depthTest_ = true;
    bool depthWrite_ = true;

    // capture
    bool captureRequested_ = false;
    VkBufferObj captureBuf_;
    std::vector<uint8_t> captureData_;
    int captureW_ = 0;
    int captureH_ = 0;
};

// ---------------------------------------------------------------------------
// Loading
// ---------------------------------------------------------------------------

bool VulkanRenderDevice::loadLibrary() {
    module_ = LoadLibraryA("vulkan-1.dll");
    if (!module_) {
        Logger::Instance().error("RenderCore", "Vulkan: vulkan-1.dll not found (no Vulkan runtime installed)");
        return false;
    }
    f_.GetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(module_, "vkGetInstanceProcAddr"));
    if (!f_.GetInstanceProcAddr) {
        Logger::Instance().error("RenderCore", "Vulkan: vkGetInstanceProcAddr missing");
        return false;
    }
    return true;
}

bool VulkanRenderDevice::loadInstanceLevel() {
    f_.vkCreateInstance = reinterpret_cast<PFN_vkCreateInstance>(f_.GetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
    f_.vkEnumerateInstanceExtensionProperties = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
        f_.GetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties"));
    if (!f_.vkCreateInstance || !f_.vkEnumerateInstanceExtensionProperties) {
        Logger::Instance().error("RenderCore", "Vulkan: failed to load instance creation functions");
        return false;
    }
    return true;
}

bool VulkanRenderDevice::loadAllFunctions() {
    bool ok = true;
#define WCE_VK_LOAD_FN(name) \
    f_.name = reinterpret_cast<PFN_##name>(f_.GetInstanceProcAddr(instance_, #name)); \
    if (!f_.name) { Logger::Instance().error("RenderCore", "Vulkan: missing function {}", #name); ok = false; }
    WCE_VK_FUNC_LIST(WCE_VK_LOAD_FN)
#undef WCE_VK_LOAD_FN
    return ok;
}

// ---------------------------------------------------------------------------
// Setup
// ---------------------------------------------------------------------------

bool VulkanRenderDevice::createInstance() {
    VkApplicationInfo app{};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "WorldCraftEngine";
    app.applicationVersion = 1;
    app.pEngineName = "WCE";
    app.engineVersion = 1;
    app.apiVersion = VK_API_VERSION_1_1;

    const char* exts[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkInstanceCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ci.pApplicationInfo = &app;
    ci.enabledExtensionCount = 2;
    ci.ppEnabledExtensionNames = exts;

    VkResult r = f_.vkCreateInstance(&ci, nullptr, &instance_);
    if (r != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: vkCreateInstance failed ({})", static_cast<int>(r));
        return false;
    }
    if (!loadAllFunctions()) return false;
    return true;
}

bool VulkanRenderDevice::createSurface(void* nativeWindow) {
    GLFWwindow* w = static_cast<GLFWwindow*>(nativeWindow);
    VkResult r = glfwCreateWindowSurface(instance_, w, nullptr, &surface_);
    if (r != VK_SUCCESS || surface_ == VK_NULL_HANDLE) {
        Logger::Instance().error("RenderCore", "Vulkan: glfwCreateWindowSurface failed ({})", static_cast<int>(r));
        return false;
    }
    return true;
}

bool VulkanRenderDevice::pickPhysicalDevice() {
    uint32_t count = 0;
    if (f_.vkEnumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS || count == 0) {
        Logger::Instance().error("RenderCore", "Vulkan: no physical devices");
        return false;
    }
    std::vector<VkPhysicalDevice> devices(count);
    f_.vkEnumeratePhysicalDevices(instance_, &count, devices.data());

    VkPhysicalDevice best = VK_NULL_HANDLE;
    uint32_t bestFamily = 0;
    int bestScore = -1;
    for (VkPhysicalDevice pd : devices) {
        VkPhysicalDeviceProperties props{};
        f_.vkGetPhysicalDeviceProperties(pd, &props);
        uint32_t qcount = 0;
        f_.vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, nullptr);
        std::vector<VkQueueFamilyProperties> qprops(qcount);
        f_.vkGetPhysicalDeviceQueueFamilyProperties(pd, &qcount, qprops.data());
        for (uint32_t qi = 0; qi < qcount; ++qi) {
            if ((qprops[qi].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
            VkBool32 present = VK_FALSE;
            f_.vkGetPhysicalDeviceSurfaceSupportKHR(pd, qi, surface_, &present);
            if (!present) continue;
            int score = (props.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU) ? 100 : 10;
            if (score > bestScore) {
                bestScore = score;
                best = pd;
                bestFamily = qi;
            }
            break;
        }
    }
    if (best == VK_NULL_HANDLE) {
        Logger::Instance().error("RenderCore", "Vulkan: no device with a graphics+present queue");
        return false;
    }
    phys_ = best;
    queueFamily_ = bestFamily;
    f_.vkGetPhysicalDeviceMemoryProperties(phys_, &memProps_);
    f_.vkGetPhysicalDeviceProperties(phys_, &devProps_);
    Logger::Instance().info("RenderCore", "Vulkan device: {} (API {}.{}.{})", devProps_.deviceName,
                            VK_VERSION_MAJOR(devProps_.apiVersion), VK_VERSION_MINOR(devProps_.apiVersion), VK_VERSION_PATCH(devProps_.apiVersion));
    return true;
}

bool VulkanRenderDevice::createDevice() {
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{};
    qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
    qci.queueFamilyIndex = queueFamily_;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;

    const char* exts[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{};
    dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = exts;

    VkResult r = f_.vkCreateDevice(phys_, &dci, nullptr, &device_);
    if (r != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: vkCreateDevice failed ({})", static_cast<int>(r));
        return false;
    }
    f_.vkGetDeviceQueue(device_, queueFamily_, 0, &queue_);

    // Upload command pool + persistent upload command buffer.
    VkCommandPoolCreateInfo pci{};
    pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queueFamily_;
    if (f_.vkCreateCommandPool(device_, &pci, nullptr, &uploadPool_) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo cai{};
    cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    cai.commandPool = uploadPool_;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (f_.vkAllocateCommandBuffers(device_, &cai, &uploadCmd_) != VK_SUCCESS) return false;

    VkFenceCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    if (f_.vkCreateFence(device_, &fci, nullptr, &uploadFence_) != VK_SUCCESS) return false;
    return true;
}

bool VulkanRenderDevice::createRenderPasses() {
    // --- rpSwapScene_: swapchain color (cleared) + depth -> COLOR_ATTACHMENT_OPTIMAL
    {
        VkAttachmentDescription att[2]{};
        att[0].format = swapFormat_;
        att[0].samples = VK_SAMPLE_COUNT_1_BIT;
        att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[0].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att[1].format = VK_FORMAT_D32_SFLOAT;
        att[1].samples = VK_SAMPLE_COUNT_1_BIT;
        att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &colorRef;
        sub.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = 0;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 2;
        rpci.pAttachments = att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;
        if (f_.vkCreateRenderPass(device_, &rpci, nullptr, &rpSwapScene_) != VK_SUCCESS) return false;
    }

    // --- rpSwapUi_: swapchain color (loaded) -> PRESENT_SRC (this is the render pass handed to ImGui)
    {
        VkAttachmentDescription att{};
        att.format = swapFormat_;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &colorRef;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[0].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = 0;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;
        if (f_.vkCreateRenderPass(device_, &rpci, nullptr, &rpSwapUi_) != VK_SUCCESS) return false;
    }

    // --- rpScene_: offscreen RGBA8 + depth -> color SHADER_READ_ONLY_OPTIMAL
    {
        VkAttachmentDescription att[2]{};
        att[0].format = VK_FORMAT_R8G8B8A8_UNORM;
        att[0].samples = VK_SAMPLE_COUNT_1_BIT;
        att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[0].finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        att[1].format = VK_FORMAT_D32_SFLOAT;
        att[1].samples = VK_SAMPLE_COUNT_1_BIT;
        att[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

        VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &colorRef;
        sub.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = 0;
        deps[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 2;
        rpci.pAttachments = att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;
        if (f_.vkCreateRenderPass(device_, &rpci, nullptr, &rpScene_) != VK_SUCCESS) return false;
    }

    // --- rpShadow_: depth only -> DEPTH_STENCIL_READ_ONLY_OPTIMAL
    {
        VkAttachmentDescription att{};
        att.format = VK_FORMAT_D32_SFLOAT;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        att.finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;

        VkAttachmentReference depthRef{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 0;
        sub.pDepthStencilAttachment = &depthRef;

        VkSubpassDependency deps[2]{};
        deps[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        deps[0].dstSubpass = 0;
        deps[0].srcStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
        deps[0].dstStageMask = VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[0].srcAccessMask = 0;
        deps[0].dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].srcSubpass = 0;
        deps[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        deps[1].srcStageMask = VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
        deps[1].dstStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
        deps[1].srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        deps[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;

        VkRenderPassCreateInfo rpci{};
        rpci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
        rpci.attachmentCount = 1;
        rpci.pAttachments = &att;
        rpci.subpassCount = 1;
        rpci.pSubpasses = &sub;
        rpci.dependencyCount = 2;
        rpci.pDependencies = deps;
        if (f_.vkCreateRenderPass(device_, &rpci, nullptr, &rpShadow_) != VK_SUCCESS) return false;
    }
    return true;
}

bool VulkanRenderDevice::createDescriptorLayouts() {
    // Engine set layout: binding 0 dynamic UBO, 1000..1015 sampled images, 2000..2002 samplers.
    VkDescriptorSetLayoutBinding b[20]{};
    b[0].binding = 0;
    b[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    b[0].descriptorCount = 1;
    b[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
    for (uint32_t i = 0; i < 16; ++i) {
        b[1 + i].binding = 1000 + i;
        b[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        b[1 + i].descriptorCount = 1;
        b[1 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    for (uint32_t i = 0; i < 3; ++i) {
        b[17 + i].binding = 2000 + i;
        b[17 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        b[17 + i].descriptorCount = 1;
        b[17 + i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    }
    VkDescriptorSetLayoutCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    ci.bindingCount = 20;
    ci.pBindings = b;
    if (f_.vkCreateDescriptorSetLayout(device_, &ci, nullptr, &setLayout0_) != VK_SUCCESS) return false;

    VkPipelineLayoutCreateInfo pli{};
    pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pli.setLayoutCount = 1;
    pli.pSetLayouts = &setLayout0_;
    if (f_.vkCreatePipelineLayout(device_, &pli, nullptr, &pipeLayout_) != VK_SUCCESS) return false;

    // UI-compatible set layout: binding 0 combined image sampler (same as imgui's own layout).
    VkDescriptorSetLayoutBinding ub{};
    ub.binding = 0;
    ub.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    ub.descriptorCount = 1;
    ub.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    VkDescriptorSetLayoutCreateInfo uci{};
    uci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    uci.bindingCount = 1;
    uci.pBindings = &ub;
    if (f_.vkCreateDescriptorSetLayout(device_, &uci, nullptr, &uiSetLayout_) != VK_SUCCESS) return false;

    VkDescriptorPoolSize uiSizes[1]{};
    uiSizes[0].type = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    uiSizes[0].descriptorCount = kUiPoolSets;
    VkDescriptorPoolCreateInfo upci{};
    upci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    upci.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    upci.maxSets = kUiPoolSets;
    upci.poolSizeCount = 1;
    upci.pPoolSizes = uiSizes;
    if (f_.vkCreateDescriptorPool(device_, &upci, nullptr, &uiPool_) != VK_SUCCESS) return false;

    // Per-frame pools (grown on demand by allocFrameSet when a frame has more draws than sets).
    for (int i = 0; i < kFramesInFlight; ++i) {
        if (!createFramePool(kFramePoolSets, framePools_[i])) return false;
        framePoolCap_[i] = kFramePoolSets;
    }
    return true;
}

bool VulkanRenderDevice::createFramePool(uint32_t sets, VkDescriptorPool& out) {
    out = VK_NULL_HANDLE;
    VkDescriptorPoolSize sizes[3]{};
    sizes[0].type = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    sizes[0].descriptorCount = sets;
    sizes[1].type = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    sizes[1].descriptorCount = sets * 16;
    sizes[2].type = VK_DESCRIPTOR_TYPE_SAMPLER;
    sizes[2].descriptorCount = sets * 3;
    VkDescriptorPoolCreateInfo fci{};
    fci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    fci.maxSets = sets;
    fci.poolSizeCount = 3;
    fci.pPoolSizes = sizes;
    if (f_.vkCreateDescriptorPool(device_, &fci, nullptr, &out) != VK_SUCCESS) {
        out = VK_NULL_HANDLE;
        return false;
    }
    return true;
}

bool VulkanRenderDevice::createSamplers() {
    auto make = [&](VkFilter filt, VkSamplerMipmapMode mip, VkSamplerAddressMode addr, VkSampler& out) -> bool {
        VkSamplerCreateInfo ci{};
        ci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
        ci.magFilter = filt;
        ci.minFilter = filt;
        ci.mipmapMode = mip;
        ci.addressModeU = addr;
        ci.addressModeV = addr;
        ci.addressModeW = addr;
        ci.minLod = 0.0f;
        ci.maxLod = VK_LOD_CLAMP_NONE;
        return f_.vkCreateSampler(device_, &ci, nullptr, &out) == VK_SUCCESS;
    };
    if (!make(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_REPEAT, sampLinearRepeat_)) return false;
    if (!make(VK_FILTER_LINEAR, VK_SAMPLER_MIPMAP_MODE_LINEAR, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, sampLinearClamp_)) return false;
    if (!make(VK_FILTER_NEAREST, VK_SAMPLER_MIPMAP_MODE_NEAREST, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE, sampPointClamp_)) return false;
    return true;
}

VkSampler VulkanRenderDevice::samplerForKind(SamplerKind kind) const {
    switch (kind) {
        case SamplerKind::LinearRepeat: return sampLinearRepeat_;
        case SamplerKind::LinearClamp: return sampLinearClamp_;
        case SamplerKind::PointClamp: return sampPointClamp_;
    }
    return sampLinearClamp_;
}

// ---------------------------------------------------------------------------
// Resource helpers
// ---------------------------------------------------------------------------

uint32_t VulkanRenderDevice::findMemoryType(uint32_t typeBits, VkMemoryPropertyFlags props) const {
    for (uint32_t i = 0; i < memProps_.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) && (memProps_.memoryTypes[i].propertyFlags & props) == props) return i;
    }
    return ~0u;
}

bool VulkanRenderDevice::createImageObj(VkImageObj& out, VkFormat fmt, uint32_t w, uint32_t h, uint32_t mips, VkImageUsageFlags usage, VkImageAspectFlags aspect) {
    VkImageCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent.width = w;
    ci.extent.height = h;
    ci.extent.depth = 1;
    ci.mipLevels = mips;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (f_.vkCreateImage(device_, &ci, nullptr, &out.img) != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan vkCreateImage failed ({}x{}, fmt {})", w, h, static_cast<int>(fmt));
        return false;
    }
    VkMemoryRequirements req{};
    f_.vkGetImageMemoryRequirements(device_, out.img, &req);
    const uint32_t type = findMemoryType(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (type == ~0u) {
        Logger::Instance().error("RenderCore", "Vulkan: no device-local memory type for image");
        return false;
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (f_.vkAllocateMemory(device_, &mai, nullptr, &out.mem) != VK_SUCCESS) return false;
    if (f_.vkBindImageMemory(device_, out.img, out.mem, 0) != VK_SUCCESS) return false;

    VkImageViewCreateInfo vci{};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = out.img;
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt;
    vci.subresourceRange.aspectMask = aspect;
    vci.subresourceRange.baseMipLevel = 0;
    vci.subresourceRange.levelCount = mips;
    vci.subresourceRange.baseArrayLayer = 0;
    vci.subresourceRange.layerCount = 1;
    if (f_.vkCreateImageView(device_, &vci, nullptr, &out.view) != VK_SUCCESS) return false;
    out.fmt = fmt;
    out.w = w;
    out.h = h;
    out.mips = mips;
    return true;
}

void VulkanRenderDevice::destroyImageObj(VkImageObj& obj) {
    if (obj.view) f_.vkDestroyImageView(device_, obj.view, nullptr);
    if (obj.img) f_.vkDestroyImage(device_, obj.img, nullptr);
    if (obj.mem) f_.vkFreeMemory(device_, obj.mem, nullptr);
    obj = VkImageObj{};
}

bool VulkanRenderDevice::createBufferObj(VkBufferObj& out, VkDeviceSize size, VkBufferUsageFlags usage, VkMemoryPropertyFlags props) {
    VkBufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    ci.size = size;
    ci.usage = usage;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (f_.vkCreateBuffer(device_, &ci, nullptr, &out.buf) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    f_.vkGetBufferMemoryRequirements(device_, out.buf, &req);
    const uint32_t type = findMemoryType(req.memoryTypeBits, props);
    if (type == ~0u) {
        Logger::Instance().error("RenderCore", "Vulkan: no memory type for buffer");
        return false;
    }
    VkMemoryAllocateInfo mai{};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = type;
    if (f_.vkAllocateMemory(device_, &mai, nullptr, &out.mem) != VK_SUCCESS) return false;
    if (f_.vkBindBufferMemory(device_, out.buf, out.mem, 0) != VK_SUCCESS) return false;
    out.size = size;
    return true;
}

void VulkanRenderDevice::destroyBufferObj(VkBufferObj& obj) {
    if (obj.buf) f_.vkDestroyBuffer(device_, obj.buf, nullptr);
    if (obj.mem) f_.vkFreeMemory(device_, obj.mem, nullptr);
    obj = VkBufferObj{};
}

VkFramebuffer VulkanRenderDevice::createFramebuffer(VkRenderPass rp, const VkImageView* views, uint32_t count, uint32_t w, uint32_t h) {
    VkFramebufferCreateInfo ci{};
    ci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
    ci.renderPass = rp;
    ci.attachmentCount = count;
    ci.pAttachments = views;
    ci.width = w;
    ci.height = h;
    ci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    if (f_.vkCreateFramebuffer(device_, &ci, nullptr, &fb) != VK_SUCCESS) return VK_NULL_HANDLE;
    return fb;
}

VkDescriptorSet VulkanRenderDevice::allocUiSet(VkImageView view, VkSampler sampler, VkImageLayout layout) {
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = uiPool_;
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &uiSetLayout_;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (f_.vkAllocateDescriptorSets(device_, &ai, &ds) != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: ui descriptor pool exhausted");
        return VK_NULL_HANDLE;
    }
    VkDescriptorImageInfo ii{sampler, view, layout};
    VkWriteDescriptorSet w{};
    w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    w.dstSet = ds;
    w.dstBinding = 0;
    w.descriptorCount = 1;
    w.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    w.pImageInfo = &ii;
    f_.vkUpdateDescriptorSets(device_, 1, &w, 0, nullptr);
    return ds;
}

void VulkanRenderDevice::cmdBarrier(VkImage img, VkImageLayout oldL, VkImageLayout newL, VkAccessFlags srcAccess, VkAccessFlags dstAccess,
                                    VkPipelineStageFlags srcStage, VkPipelineStageFlags dstStage, uint32_t baseMip, uint32_t mipCount, VkImageAspectFlags aspect) {
    VkImageMemoryBarrier b{};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.oldLayout = oldL;
    b.newLayout = newL;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = aspect;
    b.subresourceRange.baseMipLevel = baseMip;
    b.subresourceRange.levelCount = mipCount;
    b.subresourceRange.baseArrayLayer = 0;
    b.subresourceRange.layerCount = 1;
    f_.vkCmdPipelineBarrier(cmd_, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &b);
}

bool VulkanRenderDevice::oneShotSubmit(const std::function<void(VkCommandBuffer)>& record) {
    VkCommandBuffer cb = uploadCmd_;
    f_.vkResetCommandBuffer(cb, 0);
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (f_.vkBeginCommandBuffer(cb, &bi) != VK_SUCCESS) return false;
    record(cb);
    if (f_.vkEndCommandBuffer(cb) != VK_SUCCESS) return false;
    f_.vkResetFences(device_, 1, &uploadFence_);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    if (f_.vkQueueSubmit(queue_, 1, &si, uploadFence_) != VK_SUCCESS) return false;
    f_.vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, UINT64_MAX);
    return true;
}

void VulkanRenderDevice::beginResourceUploadBatch() {
    ++uploadBatchDepth_;
}

void VulkanRenderDevice::flushUploadBatchNow() {
    if (!uploadBatchOpen_) return;
    f_.vkEndCommandBuffer(uploadCmd_);
    f_.vkResetFences(device_, 1, &uploadFence_);
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &uploadCmd_;
    if (f_.vkQueueSubmit(queue_, 1, &si, uploadFence_) == VK_SUCCESS) {
        f_.vkWaitForFences(device_, 1, &uploadFence_, VK_TRUE, UINT64_MAX);
    }
    for (auto& b : batchStaging_) destroyBufferObj(b);
    batchStaging_.clear();
    batchStagingBytes_ = 0;
    uploadBatchOpen_ = false;
}

void VulkanRenderDevice::endResourceUploadBatch() {
    if (uploadBatchDepth_ <= 0) return;
    --uploadBatchDepth_;
    if (uploadBatchDepth_ == 0) flushUploadBatchNow();
}

void VulkanRenderDevice::recordUploadImageSingleMip(VkImage img, uint32_t w, uint32_t h, const void* pixels, uint32_t bpp, bool restoreSampledLayout) {
    const size_t total = static_cast<size_t>(w) * static_cast<size_t>(h) * static_cast<size_t>(bpp);
    VkBuffer srcBuf = VK_NULL_HANDLE;
    VkDeviceSize srcOff = 0;
    VkBufferObj tempStaging;
    bool usedRing = false;

    if (frameActive_ && frameStagingMapped_[frameSlot_]) {
        const size_t aligned = (frameStagingCursor_ + 15u) & ~size_t(15u);
        if (aligned + total <= kStagingRingPerSlot) {
            std::memcpy(frameStagingMapped_[frameSlot_] + aligned, pixels, total);
            srcBuf = frameStagingRing_[frameSlot_].buf;
            srcOff = static_cast<VkDeviceSize>(aligned);
            frameStagingCursor_ = aligned + total;
            usedRing = true;
        }
    }
    if (!usedRing) {
        if (!createBufferObj(tempStaging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return;
        void* mapped = nullptr;
        if (f_.vkMapMemory(device_, tempStaging.mem, 0, total, 0, &mapped) != VK_SUCCESS) {
            destroyBufferObj(tempStaging);
            return;
        }
        std::memcpy(mapped, pixels, total);
        f_.vkUnmapMemory(device_, tempStaging.mem);
        srcBuf = tempStaging.buf;
        srcOff = 0;
    }

    auto record = [&](VkCommandBuffer cb) {
        VkCommandBuffer saved = cmd_;
        cmd_ = cb;
        if (restoreSampledLayout) {
            cmdBarrier(img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1);
        } else {
            cmdBarrier(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1);
        }
        VkBufferImageCopy region{};
        region.bufferOffset = srcOff;
        region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        region.imageSubresource.mipLevel = 0;
        region.imageSubresource.baseArrayLayer = 0;
        region.imageSubresource.layerCount = 1;
        region.imageExtent = {w, h, 1};
        f_.vkCmdCopyBufferToImage(cb, srcBuf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        cmdBarrier(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 1);
        cmd_ = saved;
    };
    if (frameActive_) {
        record(cmd_);
        if (!usedRing) frameStaging_[frameSlot_].push_back(tempStaging);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            f_.vkResetCommandBuffer(uploadCmd_, 0);
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (f_.vkBeginCommandBuffer(uploadCmd_, &bi) == VK_SUCCESS) uploadBatchOpen_ = true;
        }
        if (uploadBatchOpen_) {
            record(uploadCmd_);
            batchStaging_.push_back(tempStaging);
            batchStagingBytes_ += total;
            if (batchStagingBytes_ >= 128u * 1024u * 1024u) flushUploadBatchNow();
        } else {
            oneShotSubmit(record);
            destroyBufferObj(tempStaging);
        }
    } else {
        oneShotSubmit(record);
        destroyBufferObj(tempStaging);
    }
}

void VulkanRenderDevice::recordUploadImage(VkImage img, uint32_t w, uint32_t h, const std::vector<util::MipLevel>& levels, bool restoreSampledLayout) {
    // Staging buffer (tightly packed rows).
    size_t total = 0;
    std::vector<size_t> offsets(levels.size());
    for (size_t i = 0; i < levels.size(); ++i) {
        offsets[i] = total;
        total += static_cast<size_t>(levels[i].width) * static_cast<size_t>(levels[i].height) * 4u;
    }
    VkBufferObj staging;
    if (!createBufferObj(staging, total, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return;
    void* mapped = nullptr;
    if (f_.vkMapMemory(device_, staging.mem, 0, total, 0, &mapped) != VK_SUCCESS) {
        destroyBufferObj(staging);
        return;
    }
    for (size_t i = 0; i < levels.size(); ++i) {
        std::memcpy(static_cast<uint8_t*>(mapped) + offsets[i], levels[i].rgba.data(), static_cast<size_t>(levels[i].width) * static_cast<size_t>(levels[i].height) * 4u);
    }
    f_.vkUnmapMemory(device_, staging.mem);

    auto record = [&](VkCommandBuffer cb) {
        VkCommandBuffer saved = cmd_;
        cmd_ = cb;
        if (restoreSampledLayout) {
            cmdBarrier(img, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, static_cast<uint32_t>(levels.size()));
        } else {
            cmdBarrier(img, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT,
                       VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, static_cast<uint32_t>(levels.size()));
        }
        for (size_t i = 0; i < levels.size(); ++i) {
            VkBufferImageCopy region{};
            region.bufferOffset = offsets[i];
            region.bufferRowLength = 0;
            region.bufferImageHeight = 0;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = static_cast<uint32_t>(i);
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;
            region.imageExtent.width = static_cast<uint32_t>(levels[i].width);
            region.imageExtent.height = static_cast<uint32_t>(levels[i].height);
            region.imageExtent.depth = 1;
            f_.vkCmdCopyBufferToImage(cb, staging.buf, img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
        cmdBarrier(img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT,
                   VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, static_cast<uint32_t>(levels.size()));
        cmd_ = saved;
    };
    if (frameActive_) {
        record(cmd_);
        frameStaging_[frameSlot_].push_back(staging);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            f_.vkResetCommandBuffer(uploadCmd_, 0);
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (f_.vkBeginCommandBuffer(uploadCmd_, &bi) == VK_SUCCESS) uploadBatchOpen_ = true;
        }
        if (uploadBatchOpen_) {
            record(uploadCmd_);
            batchStaging_.push_back(staging);
            batchStagingBytes_ += total;
            if (batchStagingBytes_ >= 128u * 1024u * 1024u) flushUploadBatchNow();
        } else {
            oneShotSubmit(record);
            destroyBufferObj(staging);
        }
    } else {
        oneShotSubmit(record);
        destroyBufferObj(staging);
    }
}

void VulkanRenderDevice::recordCopyBuffer(VkBuffer dst, VkDeviceSize size, const void* data) {
    VkBufferObj staging;
    if (!createBufferObj(staging, size, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) return;
    void* mapped = nullptr;
    if (f_.vkMapMemory(device_, staging.mem, 0, size, 0, &mapped) != VK_SUCCESS) {
        destroyBufferObj(staging);
        return;
    }
    std::memcpy(mapped, data, static_cast<size_t>(size));
    f_.vkUnmapMemory(device_, staging.mem);

    auto record = [&](VkCommandBuffer cb) {
        VkBufferCopy c{};
        c.srcOffset = 0;
        c.dstOffset = 0;
        c.size = size;
        f_.vkCmdCopyBuffer(cb, staging.buf, dst, 1, &c);
    };
    if (frameActive_) {
        record(cmd_);
        frameStaging_[frameSlot_].push_back(staging);
    } else if (uploadBatchDepth_ > 0) {
        if (!uploadBatchOpen_) {
            f_.vkResetCommandBuffer(uploadCmd_, 0);
            VkCommandBufferBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if (f_.vkBeginCommandBuffer(uploadCmd_, &bi) == VK_SUCCESS) uploadBatchOpen_ = true;
        }
        if (uploadBatchOpen_) {
            record(uploadCmd_);
            batchStaging_.push_back(staging);
            batchStagingBytes_ += static_cast<size_t>(size);
            if (batchStagingBytes_ >= 128u * 1024u * 1024u) flushUploadBatchNow();
        } else {
            oneShotSubmit(record);
            destroyBufferObj(staging);
        }
    } else {
        oneShotSubmit(record);
        destroyBufferObj(staging);
    }
}

void VulkanRenderDevice::retireImage(const VkImageObj& obj) {
    if (obj.img) retiredImages_[frameSlot_].push_back({obj.img, obj.mem, obj.view});
}

void VulkanRenderDevice::retireFramebuffer(VkFramebuffer fb) {
    if (fb) retiredFbs_[frameSlot_].push_back(fb);
}

void VulkanRenderDevice::retireUiSet(VkDescriptorSet ds) {
    if (ds) retiredUiSets_[frameSlot_].push_back(ds);
}

void VulkanRenderDevice::retireBuffer(const VkBufferObj& obj) {
    if (obj.buf) retiredBuffers_[frameSlot_].push_back(obj);
}

void VulkanRenderDevice::reclaimFrameSlot(uint32_t slot) {
    for (auto& r : retiredImages_[slot]) {
        if (r.view) f_.vkDestroyImageView(device_, r.view, nullptr);
        if (r.img) f_.vkDestroyImage(device_, r.img, nullptr);
        if (r.mem) f_.vkFreeMemory(device_, r.mem, nullptr);
    }
    retiredImages_[slot].clear();
    for (VkFramebuffer fb : retiredFbs_[slot]) f_.vkDestroyFramebuffer(device_, fb, nullptr);
    retiredFbs_[slot].clear();
    if (!retiredUiSets_[slot].empty()) {
        f_.vkFreeDescriptorSets(device_, uiPool_, static_cast<uint32_t>(retiredUiSets_[slot].size()), retiredUiSets_[slot].data());
        retiredUiSets_[slot].clear();
    }
    for (auto& b : retiredBuffers_[slot]) destroyBufferObj(b);
    retiredBuffers_[slot].clear();
    for (auto& b : frameStaging_[slot]) destroyBufferObj(b);
    frameStaging_[slot].clear();
    for (VkDescriptorPool p : retiredFramePools_[slot]) if (p) f_.vkDestroyDescriptorPool(device_, p, nullptr);
    retiredFramePools_[slot].clear();
}

void VulkanRenderDevice::waitDeviceIdle() {
    if (device_) f_.vkDeviceWaitIdle(device_);
}

// ---------------------------------------------------------------------------
// Swapchain
// ---------------------------------------------------------------------------

void VulkanRenderDevice::destroySwapchain() {
    for (VkFramebuffer fb : fbSwapScene_) if (fb) f_.vkDestroyFramebuffer(device_, fb, nullptr);
    for (VkFramebuffer fb : fbSwapUi_) if (fb) f_.vkDestroyFramebuffer(device_, fb, nullptr);
    fbSwapScene_.clear();
    fbSwapUi_.clear();
    for (VkSemaphore s : renderDoneSems_) if (s) f_.vkDestroySemaphore(device_, s, nullptr);
    renderDoneSems_.clear();
    for (VkImageView v : swapViews_) if (v) f_.vkDestroyImageView(device_, v, nullptr);
    swapViews_.clear();
    swapImages_.clear();
    if (swapchain_) {
        f_.vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
    }
    destroyImageObj(backDepth_);
}

bool VulkanRenderDevice::createSwapchain(int width, int height) {
    VkSurfaceCapabilitiesKHR caps{};
    if (f_.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps) != VK_SUCCESS) return false;

    VkFormat chosenFormat = swapFormat_;
    VkColorSpaceKHR chosenSpace = swapColorSpace_;
    if (swapchain_ == VK_NULL_HANDLE) {
        uint32_t fcount = 0;
        f_.vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fcount, nullptr);
        std::vector<VkSurfaceFormatKHR> formats(fcount);
        if (fcount > 0) f_.vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fcount, formats.data());
        bool found = false;
        for (const auto& sf : formats) {
            if (sf.format == VK_FORMAT_B8G8R8A8_UNORM) { chosenFormat = sf.format; chosenSpace = sf.colorSpace; found = true; break; }
        }
        if (!found) {
            for (const auto& sf : formats) {
                if (sf.format == VK_FORMAT_R8G8B8A8_UNORM) { chosenFormat = sf.format; chosenSpace = sf.colorSpace; found = true; break; }
            }
        }
        if (!found && !formats.empty()) {
            chosenFormat = (formats[0].format == VK_FORMAT_UNDEFINED) ? VK_FORMAT_B8G8R8A8_UNORM : formats[0].format;
            chosenSpace = formats[0].colorSpace;
        }
        swapFormat_ = chosenFormat;
        swapColorSpace_ = chosenSpace;
    }

    VkExtent2D ext{};
    if (caps.currentExtent.width != 0xFFFFFFFFu) {
        ext = caps.currentExtent;
    } else {
        ext.width = static_cast<uint32_t>(width);
        ext.height = static_cast<uint32_t>(height);
        if (ext.width < caps.minImageExtent.width) ext.width = caps.minImageExtent.width;
        if (ext.width > caps.maxImageExtent.width) ext.width = caps.maxImageExtent.width;
        if (ext.height < caps.minImageExtent.height) ext.height = caps.minImageExtent.height;
        if (ext.height > caps.maxImageExtent.height) ext.height = caps.maxImageExtent.height;
    }

    uint32_t imageCount = caps.minImageCount < 2 ? 2 : caps.minImageCount;
    if (caps.maxImageCount > 0 && imageCount > caps.maxImageCount) imageCount = caps.maxImageCount;
    minSwapImages_ = imageCount;

    VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if ((caps.supportedCompositeAlpha & composite) == 0) composite = VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;

    VkSwapchainCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.surface = surface_;
    ci.minImageCount = imageCount;
    ci.imageFormat = swapFormat_;
    ci.imageColorSpace = swapColorSpace_;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = caps.currentTransform;
    ci.compositeAlpha = composite;
    VkPresentModeKHR chosenPresent = VK_PRESENT_MODE_FIFO_KHR;
    if (!vsync_) {
        uint32_t pmCount = 0;
        if (f_.vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pmCount, nullptr) == VK_SUCCESS && pmCount > 0) {
            std::vector<VkPresentModeKHR> modes(pmCount);
            f_.vkGetPhysicalDeviceSurfacePresentModesKHR(phys_, surface_, &pmCount, modes.data());
            for (auto m : modes) {
                if (m == VK_PRESENT_MODE_MAILBOX_KHR) { chosenPresent = m; break; }
                if (m == VK_PRESENT_MODE_IMMEDIATE_KHR) chosenPresent = m;
            }
        }
    }
    ci.presentMode = chosenPresent;
    ci.clipped = VK_TRUE;
    VkResult r = f_.vkCreateSwapchainKHR(device_, &ci, nullptr, &swapchain_);
    if (r != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: vkCreateSwapchainKHR failed ({})", static_cast<int>(r));
        return false;
    }

    uint32_t count = 0;
    f_.vkGetSwapchainImagesKHR(device_, swapchain_, &count, nullptr);
    swapImages_.resize(count);
    f_.vkGetSwapchainImagesKHR(device_, swapchain_, &count, swapImages_.data());

    swapViews_.resize(count, VK_NULL_HANDLE);
    fbSwapScene_.assign(count, VK_NULL_HANDLE);
    fbSwapUi_.assign(count, VK_NULL_HANDLE);
    renderDoneSems_.resize(count, VK_NULL_HANDLE);

    if (!createImageObj(backDepth_, VK_FORMAT_D32_SFLOAT, ext.width, ext.height, 1, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)) {
        return false;
    }

    for (uint32_t i = 0; i < count; ++i) {
        VkImageViewCreateInfo vci{};
        vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        vci.image = swapImages_[i];
        vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vci.format = swapFormat_;
        vci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        vci.subresourceRange.levelCount = 1;
        vci.subresourceRange.layerCount = 1;
        if (f_.vkCreateImageView(device_, &vci, nullptr, &swapViews_[i]) != VK_SUCCESS) return false;

        VkImageView sceneViews[2] = {swapViews_[i], backDepth_.view};
        fbSwapScene_[i] = createFramebuffer(rpSwapScene_, sceneViews, 2, ext.width, ext.height);
        VkImageView uiViews[1] = {swapViews_[i]};
        fbSwapUi_[i] = createFramebuffer(rpSwapUi_, uiViews, 1, ext.width, ext.height);
        if (!fbSwapScene_[i] || !fbSwapUi_[i]) return false;

        VkSemaphoreCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (f_.vkCreateSemaphore(device_, &sci, nullptr, &renderDoneSems_[i]) != VK_SUCCESS) return false;
    }

    swapW_ = static_cast<int>(ext.width);
    swapH_ = static_cast<int>(ext.height);
    reqW_ = width;
    reqH_ = height;
    swapDirty_ = false;
    return true;
}

bool VulkanRenderDevice::recreateSwapchain(int width, int height) {
    waitDeviceIdle();
    destroySwapchain();
    if (!createSwapchain(width, height)) return false;
    if (imGuiInited_) ImGui_ImplVulkan_SetMinImageCount(minSwapImages_);
    return true;
}

// ---------------------------------------------------------------------------
// Frame resources
// ---------------------------------------------------------------------------

bool VulkanRenderDevice::createFrameResources() {
    for (int i = 0; i < kFramesInFlight; ++i) {
        VkCommandPoolCreateInfo pci{};
        pci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pci.queueFamilyIndex = queueFamily_;
        if (f_.vkCreateCommandPool(device_, &pci, nullptr, &cmdPools_[i]) != VK_SUCCESS) return false;
        VkCommandBufferAllocateInfo cai{};
        cai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        cai.commandPool = cmdPools_[i];
        cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        cai.commandBufferCount = 1;
        if (f_.vkAllocateCommandBuffers(device_, &cai, &cmdBufs_[i]) != VK_SUCCESS) return false;

        VkFenceCreateInfo fci{};
        fci.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        if (f_.vkCreateFence(device_, &fci, nullptr, &fences_[i]) != VK_SUCCESS) return false;

        VkSemaphoreCreateInfo sci{};
        sci.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        if (f_.vkCreateSemaphore(device_, &sci, nullptr, &imgAvailSems_[i]) != VK_SUCCESS) return false;

        if (!createBufferObj(frameUbos_[i], kUboPerSlot, VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            return false;
        }
        if (f_.vkMapMemory(device_, frameUbos_[i].mem, 0, kUboPerSlot, 0, reinterpret_cast<void**>(&frameUboMapped_[i])) != VK_SUCCESS) return false;
        if (createBufferObj(frameStagingRing_[i], kStagingRingPerSlot,
                            VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            if (f_.vkMapMemory(device_, frameStagingRing_[i].mem, 0, kStagingRingPerSlot, 0, reinterpret_cast<void**>(&frameStagingMapped_[i])) != VK_SUCCESS) {
                frameStagingMapped_[i] = nullptr;
            }
        }
    }
    for (int i = 0; i < kNumPrograms; ++i) {
        programs_[i].cbSize = ProgramUniformSizeVk(i);
        programs_[i].cpu.assign(programs_[i].cbSize, 0);
    }
    uboAlign_ = static_cast<uint32_t>(devProps_.limits.minUniformBufferOffsetAlignment);
    if (uboAlign_ < 256) uboAlign_ = 256;
    return true;
}

TextureHandle VulkanRenderDevice::makeTexture(int w, int h, const std::vector<util::MipLevel>& levels, SamplerKind sampler) {
    VkTextureRec rec;
    if (!createImageObj(rec.image, VK_FORMAT_R8G8B8A8_UNORM, static_cast<uint32_t>(w), static_cast<uint32_t>(h), static_cast<uint32_t>(levels.size()),
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
        return 0;
    }
    rec.mips = static_cast<uint32_t>(levels.size());
    rec.sampler = sampler;
    recordUploadImage(rec.image.img, static_cast<uint32_t>(w), static_cast<uint32_t>(h), levels, false);
    VkDescriptorSet ds = allocUiSet(rec.image.view, samplerForKind(sampler), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (ds == VK_NULL_HANDLE) {
        retireImage(rec.image);
        return 0;
    }
    rec.handle = reinterpret_cast<TextureHandle>(ds);
    textures_[rec.handle] = rec;
    return rec.handle;
}

TextureHandle VulkanRenderDevice::makeR8Texture(int w, int h, const void* pixels, SamplerKind sampler) {
    VkTextureRec rec;
    if (!createImageObj(rec.image, VK_FORMAT_R8_UNORM, static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1,
                        VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
        return 0;
    }
    rec.mips = 1;
    rec.sampler = sampler;
    rec.format = TextureFormat::R8;
    recordUploadImageSingleMip(rec.image.img, static_cast<uint32_t>(w), static_cast<uint32_t>(h), pixels, 1u, false);
    VkDescriptorSet ds = allocUiSet(rec.image.view, samplerForKind(sampler), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (ds == VK_NULL_HANDLE) {
        retireImage(rec.image);
        return 0;
    }
    rec.handle = reinterpret_cast<TextureHandle>(ds);
    textures_[rec.handle] = rec;
    return rec.handle;
}

void VulkanRenderDevice::createFallbackTexture() {
    const uint32_t white = 0xFFFFFFFFu;
    auto levels = util::BuildMipChain(reinterpret_cast<const uint8_t*>(&white), 1, 1, false);
    TextureHandle h = makeTexture(1, 1, levels, SamplerKind::LinearClamp);
    if (h != 0) {
        fallbackHandle_ = h;
        fallback_ = textures_[h];
    }
}

const VkTextureRec* VulkanRenderDevice::findTexture(TextureHandle h) const {
    auto it = textures_.find(h);
    if (it == textures_.end()) return &fallback_;
    return &it->second;
}

void VulkanRenderDevice::destroyTextureHandleNow(TextureHandle h, const VkTextureRec& rec) {
    retireImage(rec.image);
    retireUiSet(reinterpret_cast<VkDescriptorSet>(rec.handle));
    textures_.erase(h);
}

// ---------------------------------------------------------------------------
// Init / shutdown
// ---------------------------------------------------------------------------

PFN_vkVoidFunction VulkanRenderDevice::ImGuiLoader(const char* name, void* user) {
    auto* self = static_cast<VulkanRenderDevice*>(user);
    return self->f_.GetInstanceProcAddr(self->instance_, name);
}

bool VulkanRenderDevice::init(void* nativeWindow, int width, int height) {
    window_ = static_cast<GLFWwindow*>(nativeWindow);
    if (!loadLibrary()) return false;
    if (!loadInstanceLevel()) return false;
    if (!createInstance()) return false;
    if (!createSurface(nativeWindow)) return false;
    if (!pickPhysicalDevice()) return false;
    if (!createDevice()) return false;
    if (!createRenderPasses()) return false;
    if (!createDescriptorLayouts()) return false;
    if (!createSamplers()) return false;
    if (!createFrameResources()) return false;
    if (!createSwapchain(width > 0 ? width : 1280, height > 0 ? height : 720)) return false;
    createFallbackTexture();

    // Shader modules.
    for (int i = 0; i < kNumPrograms; ++i) {
        for (int s = 0; s < 2; ++s) {
            const WceShaderBlob& blob = kShaderPrograms_Vulkan[i][s];
            if (!blob.data || !blob.size) continue;
            VkShaderModuleCreateInfo ci{};
            ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
            ci.codeSize = blob.size;
            ci.pCode = reinterpret_cast<const uint32_t*>(blob.data);
            if (f_.vkCreateShaderModule(device_, &ci, nullptr, &modules_[i][s]) != VK_SUCCESS) {
                Logger::Instance().error("RenderCore", "Vulkan: vkCreateShaderModule failed (program {})", i);
                return false;
            }
        }
    }

    if (ImGui::GetCurrentContext() != nullptr) {
        if (!ImGui_ImplVulkan_LoadFunctions(&VulkanRenderDevice::ImGuiLoader, this)) {
            Logger::Instance().error("RenderCore", "Vulkan: ImGui_ImplVulkan_LoadFunctions failed");
            return false;
        }
        ImGui_ImplGlfw_InitForVulkan(window_, true);
        ImGui_ImplVulkan_InitInfo info{};
        info.Instance = instance_;
        info.PhysicalDevice = phys_;
        info.Device = device_;
        info.QueueFamily = queueFamily_;
        info.Queue = queue_;
        info.DescriptorPool = VK_NULL_HANDLE;
        info.RenderPass = rpSwapUi_;
        info.MinImageCount = 2;
        info.ImageCount = static_cast<uint32_t>(swapImages_.size());
        info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
        info.Subpass = 0;
        info.DescriptorPoolSize = 64;
        info.UseDynamicRendering = false;
        if (!ImGui_ImplVulkan_Init(&info)) {
            Logger::Instance().error("RenderCore", "ImGui_ImplVulkan_Init failed");
            return false;
        }
        imGuiInited_ = true;
    }
    return true;
}

void VulkanRenderDevice::shutdown() {
    if (!device_) return;
    waitDeviceIdle();
    if (imGuiInited_) {
        ImGui_ImplVulkan_Shutdown();
        ImGui_ImplGlfw_Shutdown();
        imGuiInited_ = false;
    }
    for (auto& [_, p] : pipeCache_) if (p) f_.vkDestroyPipeline(device_, p, nullptr);
    pipeCache_.clear();
    for (int i = 0; i < kNumPrograms; ++i) {
        for (int s = 0; s < 2; ++s) {
            if (modules_[i][s]) f_.vkDestroyShaderModule(device_, modules_[i][s], nullptr);
            modules_[i][s] = VK_NULL_HANDLE;
        }
    }
    for (auto& [_, rec] : textures_) {
        destroyImageObj(rec.image);
    }
    textures_.clear();
    for (auto& [_, t] : targets_) {
        if (t.fb) f_.vkDestroyFramebuffer(device_, t.fb, nullptr);
        destroyImageObj(t.depth);
    }
    targets_.clear();
    for (auto& [_, s] : shadows_) {
        if (s.fb) f_.vkDestroyFramebuffer(device_, s.fb, nullptr);
        destroyImageObj(s.depth);
    }
    shadows_.clear();
    rtTextures_.clear();
    for (auto& [_, b] : vbs_) destroyBufferObj(b);
    vbs_.clear();
    for (auto& [_, b] : ibs_) destroyBufferObj(b);
    ibs_.clear();
    for (int i = 0; i < kFramesInFlight; ++i) {
        for (auto& b : retiredBuffers_[i]) destroyBufferObj(b);
        retiredBuffers_[i].clear();
        for (auto& b : frameStaging_[i]) destroyBufferObj(b);
        frameStaging_[i].clear();
        for (auto& r : retiredImages_[i]) {
            if (r.view) f_.vkDestroyImageView(device_, r.view, nullptr);
            if (r.img) f_.vkDestroyImage(device_, r.img, nullptr);
            if (r.mem) f_.vkFreeMemory(device_, r.mem, nullptr);
        }
        retiredImages_[i].clear();
        for (VkFramebuffer fb : retiredFbs_[i]) f_.vkDestroyFramebuffer(device_, fb, nullptr);
        retiredFbs_[i].clear();
        for (VkDescriptorSet ds : retiredUiSets_[i]) f_.vkFreeDescriptorSets(device_, uiPool_, 1, &ds);
        retiredUiSets_[i].clear();
        for (VkDescriptorPool p : retiredFramePools_[i]) if (p) f_.vkDestroyDescriptorPool(device_, p, nullptr);
        retiredFramePools_[i].clear();
    }
    if (captureBuf_.buf) destroyBufferObj(captureBuf_);
    for (int i = 0; i < kFramesInFlight; ++i) {
        if (frameUboMapped_[i]) { f_.vkUnmapMemory(device_, frameUbos_[i].mem); frameUboMapped_[i] = nullptr; }
        destroyBufferObj(frameUbos_[i]);
        if (frameStagingMapped_[i]) { f_.vkUnmapMemory(device_, frameStagingRing_[i].mem); frameStagingMapped_[i] = nullptr; }
        destroyBufferObj(frameStagingRing_[i]);
        if (imgAvailSems_[i]) f_.vkDestroySemaphore(device_, imgAvailSems_[i], nullptr);
        if (fences_[i]) f_.vkDestroyFence(device_, fences_[i], nullptr);
        if (cmdPools_[i]) f_.vkDestroyCommandPool(device_, cmdPools_[i], nullptr);
    }
    destroySwapchain();
    if (uploadFence_) f_.vkDestroyFence(device_, uploadFence_, nullptr);
    if (uploadPool_) f_.vkDestroyCommandPool(device_, uploadPool_, nullptr);
    if (sampLinearRepeat_) f_.vkDestroySampler(device_, sampLinearRepeat_, nullptr);
    if (sampLinearClamp_) f_.vkDestroySampler(device_, sampLinearClamp_, nullptr);
    if (sampPointClamp_) f_.vkDestroySampler(device_, sampPointClamp_, nullptr);
    for (int i = 0; i < kFramesInFlight; ++i) if (framePools_[i]) f_.vkDestroyDescriptorPool(device_, framePools_[i], nullptr);
    if (uiPool_) f_.vkDestroyDescriptorPool(device_, uiPool_, nullptr);
    if (uiSetLayout_) f_.vkDestroyDescriptorSetLayout(device_, uiSetLayout_, nullptr);
    if (pipeLayout_) f_.vkDestroyPipelineLayout(device_, pipeLayout_, nullptr);
    if (setLayout0_) f_.vkDestroyDescriptorSetLayout(device_, setLayout0_, nullptr);
    if (rpShadow_) f_.vkDestroyRenderPass(device_, rpShadow_, nullptr);
    if (rpScene_) f_.vkDestroyRenderPass(device_, rpScene_, nullptr);
    if (rpSwapUi_) f_.vkDestroyRenderPass(device_, rpSwapUi_, nullptr);
    if (rpSwapScene_) f_.vkDestroyRenderPass(device_, rpSwapScene_, nullptr);
    f_.vkDestroyDevice(device_, nullptr);
    device_ = VK_NULL_HANDLE;
    if (surface_ && instance_) f_.vkDestroySurfaceKHR(instance_, surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
    if (instance_) f_.vkDestroyInstance(instance_, nullptr);
    instance_ = VK_NULL_HANDLE;
    if (module_) { FreeLibrary(module_); module_ = nullptr; }
    window_ = nullptr;
}

// ---------------------------------------------------------------------------
// Frame lifecycle
// ---------------------------------------------------------------------------

void VulkanRenderDevice::setViewportFlipY(int w, int h) {
    VkViewport vp{};
    vp.x = 0.0f;
    vp.y = static_cast<float>(h);
    vp.width = static_cast<float>(w);
    vp.height = -static_cast<float>(h);  // negative height flips Y: matches D3D framebuffer orientation
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    f_.vkCmdSetViewport(cmd_, 0, 1, &vp);
    VkRect2D sc{{0, 0}, {static_cast<uint32_t>(w), static_cast<uint32_t>(h)}};
    f_.vkCmdSetScissor(cmd_, 0, 1, &sc);
}

void VulkanRenderDevice::beginFrame(int width, int height, const float clearColor[4]) {
    std::memcpy(clearColor_, clearColor, sizeof(clearColor_));
    if (width <= 0 || height <= 0 || !device_ || !swapchain_) {
        skipFrame_ = true;
        frameActive_ = false;
        return;
    }
    skipFrame_ = false;

    if (swapDirty_ || width != reqW_ || height != reqH_) {
        if (!recreateSwapchain(width, height)) {
            skipFrame_ = true;
            return;
        }
    }

    frameSlot_ = nextFrameSlot_;
    f_.vkWaitForFences(device_, 1, &fences_[frameSlot_], VK_TRUE, UINT64_MAX);
    reclaimFrameSlot(frameSlot_);

    VkResult ar = f_.vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, imgAvailSems_[frameSlot_], VK_NULL_HANDLE, &imgIdx_);
    if (ar == VK_ERROR_OUT_OF_DATE_KHR || ar == VK_SUBOPTIMAL_KHR) {
        if (!recreateSwapchain(width, height)) {
            skipFrame_ = true;
            return;
        }
        ar = f_.vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX, imgAvailSems_[frameSlot_], VK_NULL_HANDLE, &imgIdx_);
    }
    if (ar != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: vkAcquireNextImageKHR failed ({})", static_cast<int>(ar));
        skipFrame_ = true;
        return;
    }

    f_.vkResetFences(device_, 1, &fences_[frameSlot_]);
    f_.vkResetCommandPool(device_, cmdPools_[frameSlot_], 0);
    cmd_ = cmdBufs_[frameSlot_];
    VkCommandBufferBeginInfo bi{};
    bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    f_.vkBeginCommandBuffer(cmd_, &bi);
    f_.vkResetDescriptorPool(device_, framePools_[frameSlot_], 0);

    frameUboCursor_ = 0;
    frameStagingCursor_ = 0;
    frameSetCache_.clear();
    frameDraws_ = 0;
    curProg_ = 0;
    for (auto& u : units_) u = 0;
    blend_ = BlendMode::Alpha;
    depthTest_ = true;
    depthWrite_ = true;
    backbufferUsed_ = false;
    passKind_ = VkPassKind::None;
    curPassTarget_ = 0;
    frameActive_ = true;
    nextFrameSlot_ = (frameSlot_ + 1) % kFramesInFlight;
}

void VulkanRenderDevice::newFrameImGui() {
    if (!imGuiInited_) return;
    ImGui_ImplVulkan_NewFrame();
    ImGui_ImplGlfw_NewFrame();
}

void VulkanRenderDevice::presentFrame(ImDrawData* drawData) {
    if (skipFrame_ || !frameActive_) {
        frameActive_ = false;
        return;
    }

    // If nothing rendered to the backbuffer, clear it with a minimal scene pass.
    if (!backbufferUsed_) {
        VkClearValue cv[2]{};
        cv[0].color.float32[0] = clearColor_[0];
        cv[0].color.float32[1] = clearColor_[1];
        cv[0].color.float32[2] = clearColor_[2];
        cv[0].color.float32[3] = clearColor_[3];
        cv[1].depthStencil.depth = 1.0f;
        cv[1].depthStencil.stencil = 0;
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rpSwapScene_;
        bi.framebuffer = fbSwapScene_[imgIdx_];
        bi.renderArea.extent.width = static_cast<uint32_t>(swapW_);
        bi.renderArea.extent.height = static_cast<uint32_t>(swapH_);
        bi.clearValueCount = 2;
        bi.pClearValues = cv;
        f_.vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
        f_.vkCmdEndRenderPass(cmd_);
    }

    // UI pass.
    {
        VkClearValue cv{};
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rpSwapUi_;
        bi.framebuffer = fbSwapUi_[imgIdx_];
        bi.renderArea.extent.width = static_cast<uint32_t>(swapW_);
        bi.renderArea.extent.height = static_cast<uint32_t>(swapH_);
        bi.clearValueCount = 1;
        bi.pClearValues = &cv;
        f_.vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
        if (drawData && imGuiInited_) {
            ImGui_ImplVulkan_RenderDrawData(drawData, cmd_);
        }
        f_.vkCmdEndRenderPass(cmd_);
    }

    // Capture: copy backbuffer into a host visible buffer before present.
    if (captureRequested_) {
        const VkDeviceSize needSize = static_cast<VkDeviceSize>(swapW_) * static_cast<VkDeviceSize>(swapH_) * 4u;
        if (!captureBuf_.buf || captureBuf_.size < needSize) {
            if (captureBuf_.buf) destroyBufferObj(captureBuf_);
            createBufferObj(captureBuf_, needSize, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        }
        if (captureBuf_.buf) {
            cmdBarrier(swapImages_[imgIdx_], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                       VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                       VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT);
            VkBufferImageCopy region{};
            region.bufferOffset = 0;
            region.bufferRowLength = 0;
            region.bufferImageHeight = 0;
            region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            region.imageSubresource.mipLevel = 0;
            region.imageSubresource.baseArrayLayer = 0;
            region.imageSubresource.layerCount = 1;
            region.imageExtent.width = static_cast<uint32_t>(swapW_);
            region.imageExtent.height = static_cast<uint32_t>(swapH_);
            region.imageExtent.depth = 1;
            f_.vkCmdCopyImageToBuffer(cmd_, swapImages_[imgIdx_], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, captureBuf_.buf, 1, &region);
            cmdBarrier(swapImages_[imgIdx_], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                       VK_ACCESS_TRANSFER_READ_BIT, 0, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT);
        }
    }

    f_.vkEndCommandBuffer(cmd_);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSemaphore signalSem = renderDoneSems_[imgIdx_];
    VkSubmitInfo si{};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &imgAvailSems_[frameSlot_];
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd_;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &signalSem;
    VkResult sr = f_.vkQueueSubmit(queue_, 1, &si, fences_[frameSlot_]);
    if (sr != VK_SUCCESS) {
        Logger::Instance().error("RenderCore", "Vulkan: vkQueueSubmit failed ({})", static_cast<int>(sr));
    }

    VkPresentInfoKHR pi{};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &signalSem;
    pi.swapchainCount = 1;
    pi.pSwapchains = &swapchain_;
    pi.pImageIndices = &imgIdx_;
    VkResult pr = f_.vkQueuePresentKHR(queue_, &pi);
    if (pr == VK_ERROR_OUT_OF_DATE_KHR || pr == VK_SUBOPTIMAL_KHR) swapDirty_ = true;

    if (captureRequested_) {
        captureRequested_ = false;
        if (captureBuf_.buf) {
            f_.vkWaitForFences(device_, 1, &fences_[frameSlot_], VK_TRUE, UINT64_MAX);
            void* mapped = nullptr;
            if (f_.vkMapMemory(device_, captureBuf_.mem, 0, VK_WHOLE_SIZE, 0, &mapped) == VK_SUCCESS) {
                captureW_ = swapW_;
                captureH_ = swapH_;
                captureData_.resize(static_cast<size_t>(captureW_) * static_cast<size_t>(captureH_) * 4u);
                const bool bgra = (swapFormat_ == VK_FORMAT_B8G8R8A8_UNORM || swapFormat_ == VK_FORMAT_B8G8R8A8_SRGB);
                const uint8_t* src = static_cast<const uint8_t*>(mapped);
                for (int y = 0; y < captureH_; ++y) {
                    const int srcRow = captureH_ - 1 - y;  // bottom-up (GL convention)
                    const uint8_t* s = src + static_cast<size_t>(srcRow) * static_cast<size_t>(captureW_) * 4u;
                    uint8_t* d = &captureData_[static_cast<size_t>(y) * static_cast<size_t>(captureW_) * 4u];
                    if (bgra) {
                        for (int x = 0; x < captureW_; ++x) {
                            d[x * 4 + 0] = s[x * 4 + 2];
                            d[x * 4 + 1] = s[x * 4 + 1];
                            d[x * 4 + 2] = s[x * 4 + 0];
                            d[x * 4 + 3] = s[x * 4 + 3];
                        }
                    } else {
                        std::memcpy(d, s, static_cast<size_t>(captureW_) * 4u);
                    }
                }
                f_.vkUnmapMemory(device_, captureBuf_.mem);
            }
        }
    }
    frameActive_ = false;
}

bool VulkanRenderDevice::fetchCapture(std::vector<uint8_t>& outRgba, int& outW, int& outH) {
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

void* VulkanRenderDevice::uniformData(ProgramHandle prog) noexcept {
    const int idx = static_cast<int>(prog) - 1;
    if (idx < 0 || idx >= kNumPrograms) return nullptr;
    uniformDirty_[idx] = true;
    return programs_[idx].cpu.data();
}

void VulkanRenderDevice::setTextureUnit(int unit, TextureHandle tex) {
    if (unit >= 0 && unit < 16) units_[unit] = tex;
}

VkDescriptorSet VulkanRenderDevice::allocFrameSet() {
    VkDescriptorSetAllocateInfo ai{};
    ai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    ai.descriptorPool = framePools_[frameSlot_];
    ai.descriptorSetCount = 1;
    ai.pSetLayouts = &setLayout0_;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (f_.vkAllocateDescriptorSets(device_, &ai, &ds) == VK_SUCCESS) return ds;

    // Pool exhausted for this frame: swap in a larger pool for this frame slot. The old pool
    // (and the sets already recorded into this frame's command buffer) stays alive until the
    // slot is reclaimed after its fence signals.
    uint32_t newCap = framePoolCap_[frameSlot_] * 2;
    VkDescriptorPool newPool = VK_NULL_HANDLE;
    for (int attempt = 0; attempt < 8 && newCap <= 262144u; ++attempt) {
        if (createFramePool(newCap, newPool)) break;
        newCap *= 2;
    }
    if (!newPool) return VK_NULL_HANDLE;
    if (framePools_[frameSlot_]) retiredFramePools_[frameSlot_].push_back(framePools_[frameSlot_]);
    framePools_[frameSlot_] = newPool;
    framePoolCap_[frameSlot_] = newCap;
    Logger::Instance().info("RenderCore", "Vulkan: frame descriptor pool grown to {} sets (draw #{})", newCap, frameDraws_);
    ai.descriptorPool = newPool;
    ds = VK_NULL_HANDLE;
    if (f_.vkAllocateDescriptorSets(device_, &ai, &ds) != VK_SUCCESS) return VK_NULL_HANDLE;
    return ds;
}

VkPipeline VulkanRenderDevice::getPipeline(int progIdx, VertexFormat fmt, VkPassKind kind, BlendMode blend, bool depthTest, bool depthWrite) {
    const uint32_t key = static_cast<uint32_t>(progIdx)
                       | (static_cast<uint32_t>(fmt) << 4)
                       | (static_cast<uint32_t>(kind) << 8)
                       | (static_cast<uint32_t>(blend) << 10)
                       | ((depthTest ? 1u : 0u) << 12)
                       | ((depthWrite ? 1u : 0u) << 13);
    auto it = pipeCache_.find(key);
    if (it != pipeCache_.end()) return it->second;

    const VkShaderModule vsMod = modules_[progIdx][0], psMod = modules_[progIdx][1];
    if (!vsMod) return VK_NULL_HANDLE;

    VkPipelineShaderStageCreateInfo stages[2]{};
    uint32_t stageCount = 1;
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vsMod;
    stages[0].pName = "VSMain";
    if (psMod) {
        stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = psMod;
        stages[1].pName = "PSMain";
        stageCount = 2;
    }

    VkVertexInputBindingDescription binds[2]{};
    uint32_t bindCount = 1;
    binds[0].binding = 0;
    binds[0].stride = VertexStrideVk(fmt);
    binds[0].inputRate = VK_VERTEX_INPUT_RATE_VERTEX;
    if (fmt == VertexFormat::SimpleInstanced) {
        bindCount = 2;
        binds[1].binding = 1;
        binds[1].stride = sizeof(EntityInstanceData);
        binds[1].inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;
    }
    AttrDef defs[8];
    const int attrCount = BuildAttrDefs(fmt, defs);
    VkVertexInputAttributeDescription attrs[8]{};
    for (int i = 0; i < attrCount; ++i) {
        attrs[i].location = defs[i].loc;
        attrs[i].binding = defs[i].binding;
        attrs[i].format = defs[i].fmt;
        attrs[i].offset = defs[i].offset;
    }
    VkPipelineVertexInputStateCreateInfo vin{};
    vin.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vin.vertexBindingDescriptionCount = bindCount;
    vin.pVertexBindingDescriptions = binds;
    vin.vertexAttributeDescriptionCount = static_cast<uint32_t>(attrCount);
    vin.pVertexAttributeDescriptions = attrs;

    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    VkPipelineViewportStateCreateInfo vp{};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.depthClampEnable = VK_FALSE;
    rs.rasterizerDiscardEnable = VK_FALSE;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    rs.depthBiasEnable = VK_FALSE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable = depthTest ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable = depthWrite ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp = depthTest ? VK_COMPARE_OP_LESS_OR_EQUAL : VK_COMPARE_OP_ALWAYS;
    ds.minDepthBounds = 0.0f;
    ds.maxDepthBounds = 1.0f;

    VkPipelineColorBlendAttachmentState cba{};
    cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (blend == BlendMode::Alpha || blend == BlendMode::Additive) {
        cba.blendEnable = VK_TRUE;
        cba.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstColorBlendFactor = (blend == BlendMode::Additive) ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.colorBlendOp = VK_BLEND_OP_ADD;
        cba.srcAlphaBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
        cba.dstAlphaBlendFactor = (blend == BlendMode::Additive) ? VK_BLEND_FACTOR_ONE : VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        cba.alphaBlendOp = VK_BLEND_OP_ADD;
    }
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = (kind == VkPassKind::Shadow) ? 0 : 1;
    cb.pAttachments = &cba;

    VkDynamicState dynStates[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dynStates;

    VkGraphicsPipelineCreateInfo gpci{};
    gpci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gpci.stageCount = stageCount;
    gpci.pStages = stages;
    gpci.pVertexInputState = &vin;
    gpci.pInputAssemblyState = &ia;
    gpci.pViewportState = &vp;
    gpci.pRasterizationState = &rs;
    gpci.pMultisampleState = &ms;
    gpci.pDepthStencilState = &ds;
    gpci.pColorBlendState = &cb;
    gpci.pDynamicState = &dyn;
    gpci.layout = pipeLayout_;
    gpci.renderPass = (kind == VkPassKind::Shadow) ? rpShadow_ : ((kind == VkPassKind::Swap) ? rpSwapScene_ : rpScene_);
    gpci.subpass = 0;

    VkPipeline pipe = VK_NULL_HANDLE;
    VkResult r = f_.vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &gpci, nullptr, &pipe);
    if (r != VK_SUCCESS || pipe == VK_NULL_HANDLE) {
        Logger::Instance().error("RenderCore", "Vulkan: vkCreateGraphicsPipelines failed (prog {}, r={})", progIdx, static_cast<int>(r));
        pipeCache_[key] = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
    }
    pipeCache_[key] = pipe;
    return pipe;
}

void VulkanRenderDevice::draw(BufferHandle vbo, BufferHandle ibo, int32_t indexCount) {
    if (!frameActive_ || skipFrame_ || indexCount <= 0 || passKind_ == VkPassKind::None) return;
    ++frameDraws_;
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;
    auto fmtIt = vbFmt_.find(vbo);
    if (fmtIt == vbFmt_.end()) return;

    VkPipeline pipe = getPipeline(idx, fmtIt->second, passKind_, blend_, depthTest_, depthWrite_);
    if (!pipe) return;

    VkProgramRec& P = programs_[idx];
    uint32_t dynOffset = 0;
    if (uniformDirty_[idx] || !hasLastUboOff_[idx]) {
        const size_t alignedOff = (frameUboCursor_ + uboAlign_ - 1) / uboAlign_ * uboAlign_;
        if (alignedOff + P.cbSize > kUboPerSlot) {
            Logger::Instance().error("RenderCore", "Vulkan: per-frame UBO ring exhausted");
            return;
        }
        std::memcpy(frameUboMapped_[frameSlot_] + alignedOff, P.cpu.data(), P.cbSize);
        frameUboCursor_ = alignedOff + P.cbSize;
        dynOffset = static_cast<uint32_t>(alignedOff);
        lastUboOff_[idx] = dynOffset;
        hasLastUboOff_[idx] = true;
        uniformDirty_[idx] = false;
    } else {
        dynOffset = lastUboOff_[idx];
    }

    const int ntex = ProgramTextureCountVk(idx);
    uint64_t dsKey = 14695981039346656037ULL ^ static_cast<uint64_t>(idx) ^ (static_cast<uint64_t>(P.cbSize) << 8);
    dsKey *= 1099511628211ULL;
    for (int u = 0; u < ntex; ++u) {
        dsKey ^= units_[u];
        dsKey *= 1099511628211ULL;
    }
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (auto cit = frameSetCache_.find(dsKey); cit != frameSetCache_.end()) {
        ds = cit->second;
    } else {
        ds = allocFrameSet();
        if (ds == VK_NULL_HANDLE) {
            Logger::Instance().error("RenderCore", "Vulkan: per-frame descriptor pool exhausted");
            return;
        }
        VkDescriptorBufferInfo bufInfo{};
        bufInfo.buffer = frameUbos_[frameSlot_].buf;
        bufInfo.offset = 0;
        bufInfo.range = P.cbSize;
        VkDescriptorImageInfo imgInfos[16]{};
        VkDescriptorImageInfo sampInfos[3]{};
        VkWriteDescriptorSet writes[1 + 16 + 3]{};
        uint32_t wcount = 0;

        writes[wcount].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[wcount].dstSet = ds;
        writes[wcount].dstBinding = 0;
        writes[wcount].descriptorCount = 1;
        writes[wcount].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[wcount].pBufferInfo = &bufInfo;
        ++wcount;

        for (int u = 0; u < ntex; ++u) {
            const VkTextureRec* rec = findTexture(units_[u]);
            const bool depthTex = isDepthTexture_.find(units_[u]) != isDepthTexture_.end();
            imgInfos[u].sampler = VK_NULL_HANDLE;
            imgInfos[u].imageView = rec->image.view;
            imgInfos[u].imageLayout = depthTex ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            writes[wcount].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[wcount].dstSet = ds;
            writes[wcount].dstBinding = 1000 + static_cast<uint32_t>(u);
            writes[wcount].descriptorCount = 1;
            writes[wcount].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            writes[wcount].pImageInfo = &imgInfos[u];
            ++wcount;
        }
        {
            sampInfos[0] = {sampLinearRepeat_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            sampInfos[1] = {sampLinearClamp_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            sampInfos[2] = {sampPointClamp_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
            for (int i = 0; i < 3; ++i) {
                writes[wcount].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
                writes[wcount].dstSet = ds;
                writes[wcount].dstBinding = 2000 + static_cast<uint32_t>(i);
                writes[wcount].descriptorCount = 1;
                writes[wcount].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
                writes[wcount].pImageInfo = &sampInfos[i];
                ++wcount;
            }
        }
        f_.vkUpdateDescriptorSets(device_, wcount, writes, 0, nullptr);
        frameSetCache_[dsKey] = ds;
    }

    if (boundPipe_ != pipe) {
        f_.vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        boundPipe_ = pipe;
    }
    if (boundDs_ != ds || boundDynOff_ != dynOffset) {
        f_.vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &ds, 1, &dynOffset);
        boundDs_ = ds;
        boundDynOff_ = dynOffset;
    }
    if (boundVbo_ != vbo) {
        VkDeviceSize vbOff = 0;
        f_.vkCmdBindVertexBuffers(cmd_, 0, 1, &vbIt->second.buf, &vbOff);
        boundVbo_ = vbo;
    }
    if (boundIbo_ != ibo) {
        f_.vkCmdBindIndexBuffer(cmd_, ibIt->second.buf, 0, VK_INDEX_TYPE_UINT32);
        boundIbo_ = ibo;
    }
    f_.vkCmdDrawIndexed(cmd_, static_cast<uint32_t>(indexCount), 1, 0, 0, 0);
}

void VulkanRenderDevice::drawInstanced(BufferHandle vbo, BufferHandle ibo, int32_t indexCount,
                                       const void* instanceData, size_t instanceStride, uint32_t instanceCount) {
    if (!frameActive_ || skipFrame_ || indexCount <= 0 || passKind_ == VkPassKind::None ||
        !instanceData || instanceStride != sizeof(EntityInstanceData) || instanceCount == 0) {
        return;
    }
    ++frameDraws_;
    const int idx = static_cast<int>(curProg_) - 1;
    if (idx < 0 || idx >= kNumPrograms) return;
    auto vbIt = vbs_.find(vbo);
    auto ibIt = ibs_.find(ibo);
    if (vbIt == vbs_.end() || ibIt == ibs_.end()) return;

    const size_t bytes = instanceStride * static_cast<size_t>(instanceCount);
    VkBuffer instBuf = VK_NULL_HANDLE;
    VkDeviceSize instOff = 0;
    if (frameStagingMapped_[frameSlot_]) {
        const size_t aligned = (frameStagingCursor_ + 15u) & ~size_t(15u);
        if (aligned + bytes <= kStagingRingPerSlot) {
            std::memcpy(frameStagingMapped_[frameSlot_] + aligned, instanceData, bytes);
            instBuf = frameStagingRing_[frameSlot_].buf;
            instOff = static_cast<VkDeviceSize>(aligned);
            frameStagingCursor_ = aligned + bytes;
        }
    }
    if (instBuf == VK_NULL_HANDLE) {
        VkBufferObj tempVb;
        if (!createBufferObj(tempVb, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT,
                             VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) {
            return;
        }
        void* mapped = nullptr;
        if (f_.vkMapMemory(device_, tempVb.mem, 0, bytes, 0, &mapped) != VK_SUCCESS) {
            destroyBufferObj(tempVb);
            return;
        }
        std::memcpy(mapped, instanceData, bytes);
        f_.vkUnmapMemory(device_, tempVb.mem);
        instBuf = tempVb.buf;
        instOff = 0;
        frameStaging_[frameSlot_].push_back(tempVb);
    }

    VkPipeline pipe = getPipeline(idx, VertexFormat::SimpleInstanced, passKind_, blend_, depthTest_, depthWrite_);
    if (!pipe) return;

    VkProgramRec& P = programs_[idx];
    uint32_t dynOffset = 0;
    if (uniformDirty_[idx] || !hasLastUboOff_[idx]) {
        const size_t alignedOff = (frameUboCursor_ + uboAlign_ - 1) / uboAlign_ * uboAlign_;
        if (alignedOff + P.cbSize > kUboPerSlot) {
            Logger::Instance().error("RenderCore", "Vulkan: per-frame UBO ring exhausted");
            return;
        }
        std::memcpy(frameUboMapped_[frameSlot_] + alignedOff, P.cpu.data(), P.cbSize);
        frameUboCursor_ = alignedOff + P.cbSize;
        dynOffset = static_cast<uint32_t>(alignedOff);
        lastUboOff_[idx] = dynOffset;
        hasLastUboOff_[idx] = true;
        uniformDirty_[idx] = false;
    } else {
        dynOffset = lastUboOff_[idx];
    }

    uint64_t dsKey = 14695981039346656037ULL ^ static_cast<uint64_t>(idx) ^ (static_cast<uint64_t>(P.cbSize) << 8);
    dsKey *= 1099511628211ULL;
    VkDescriptorSet ds = VK_NULL_HANDLE;
    if (auto cit = frameSetCache_.find(dsKey); cit != frameSetCache_.end()) {
        ds = cit->second;
    } else {
        ds = allocFrameSet();
        if (ds == VK_NULL_HANDLE) return;
        VkDescriptorBufferInfo bufInfo{frameUbos_[frameSlot_].buf, 0, P.cbSize};
        VkDescriptorImageInfo sampInfos[3] = {
            {sampLinearRepeat_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
            {sampLinearClamp_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
            {sampPointClamp_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
        };
        VkWriteDescriptorSet writes[4]{};
        writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[0].dstSet = ds;
        writes[0].dstBinding = 0;
        writes[0].descriptorCount = 1;
        writes[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
        writes[0].pBufferInfo = &bufInfo;
        for (int i = 0; i < 3; ++i) {
            writes[1 + i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            writes[1 + i].dstSet = ds;
            writes[1 + i].dstBinding = 2000 + static_cast<uint32_t>(i);
            writes[1 + i].descriptorCount = 1;
            writes[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            writes[1 + i].pImageInfo = &sampInfos[i];
        }
        f_.vkUpdateDescriptorSets(device_, 4, writes, 0, nullptr);
        frameSetCache_[dsKey] = ds;
    }

    if (boundPipe_ != pipe) {
        f_.vkCmdBindPipeline(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        boundPipe_ = pipe;
    }
    if (boundDs_ != ds || boundDynOff_ != dynOffset) {
        f_.vkCmdBindDescriptorSets(cmd_, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeLayout_, 0, 1, &ds, 1, &dynOffset);
        boundDs_ = ds;
        boundDynOff_ = dynOffset;
    }
    VkBuffer vbs[2] = {vbIt->second.buf, instBuf};
    VkDeviceSize offs[2] = {0, instOff};
    f_.vkCmdBindVertexBuffers(cmd_, 0, 2, vbs, offs);
    boundVbo_ = 0;
    if (boundIbo_ != ibo) {
        f_.vkCmdBindIndexBuffer(cmd_, ibIt->second.buf, 0, VK_INDEX_TYPE_UINT32);
        boundIbo_ = ibo;
    }
    f_.vkCmdDrawIndexed(cmd_, static_cast<uint32_t>(indexCount), instanceCount, 0, 0, 0);
}

// ---------------------------------------------------------------------------
// Buffers
// ---------------------------------------------------------------------------

BufferHandle VulkanRenderDevice::createVertexBuffer(VertexFormat fmt, const void* data, size_t bytes) {
    VkBufferObj obj;
    if (!createBufferObj(obj, bytes, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return 0;
    recordCopyBuffer(obj.buf, bytes, data);
    const BufferHandle h = nextBuffer_++;
    vbs_[h] = obj;
    vbFmt_[h] = fmt;
    return h;
}

BufferHandle VulkanRenderDevice::createIndexBuffer(const void* data, size_t bytes) {
    VkBufferObj obj;
    if (!createBufferObj(obj, bytes, VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) return 0;
    recordCopyBuffer(obj.buf, bytes, data);
    const BufferHandle h = nextBuffer_++;
    ibs_[h] = obj;
    return h;
}

void VulkanRenderDevice::destroyVertexBuffer(BufferHandle h) {
    auto it = vbs_.find(h);
    if (it == vbs_.end()) return;
    retireBuffer(it->second);
    vbs_.erase(it);
    vbFmt_.erase(h);
}

void VulkanRenderDevice::destroyIndexBuffer(BufferHandle h) {
    auto it = ibs_.find(h);
    if (it == ibs_.end()) return;
    retireBuffer(it->second);
    ibs_.erase(it);
}

// ---------------------------------------------------------------------------
// Textures / targets
// ---------------------------------------------------------------------------

TextureHandle VulkanRenderDevice::createTexture(int width, int height, const void* pixels, SamplerKind sampler, bool mipmap,
                                                TextureFormat format) {
    if (format == TextureFormat::R8) {
        return makeR8Texture(width, height, pixels, sampler);
    }
    auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, mipmap);
    return makeTexture(width, height, levels, sampler);
}

TextureHandle VulkanRenderDevice::updateTexture(TextureHandle tex, int width, int height, const void* pixels) {
    auto it = textures_.find(tex);
    if (it == textures_.end()) {
        return createTexture(width, height, pixels, SamplerKind::LinearClamp, false);
    }
    VkTextureRec rec = it->second;
    const bool isR8 = (rec.format == TextureFormat::R8);
    if (static_cast<int>(rec.image.w) != width || static_cast<int>(rec.image.h) != height) {
        TextureHandle nh = 0;
        if (isR8) {
            nh = makeR8Texture(width, height, pixels, rec.sampler);
        } else {
            auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, false);
            nh = makeTexture(width, height, levels, rec.sampler);
        }
        if (nh == 0) return tex;
        destroyTextureHandleNow(tex, rec);
        return nh;
    }
    if (isR8) {
        recordUploadImageSingleMip(rec.image.img, static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels, 1u, true);
    } else if (rec.mips <= 1) {
        recordUploadImageSingleMip(rec.image.img, static_cast<uint32_t>(width), static_cast<uint32_t>(height), pixels, 4u, true);
    } else {
        auto levels = util::BuildMipChain(static_cast<const uint8_t*>(pixels), width, height, true);
        recordUploadImage(rec.image.img, static_cast<uint32_t>(width), static_cast<uint32_t>(height), levels, true);
    }
    return tex;
}

void VulkanRenderDevice::destroyTexture(TextureHandle tex) {
    if (tex == 0 || tex == fallbackHandle_) return;
    auto it = textures_.find(tex);
    if (it == textures_.end()) return;
    VkTextureRec rec = it->second;
    destroyTextureHandleNow(tex, rec);
}

RenderTargetHandle VulkanRenderDevice::createRenderTarget(int width, int height) {
    VkTargetRec rt;
    if (!createImageObj(rt.color, VK_FORMAT_R8G8B8A8_UNORM, static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1,
                        VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_COLOR_BIT)) {
        return 0;
    }
    if (!createImageObj(rt.depth, VK_FORMAT_D32_SFLOAT, static_cast<uint32_t>(width), static_cast<uint32_t>(height), 1,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)) {
        retireImage(rt.color);
        return 0;
    }
    VkImageView views[2] = {rt.color.view, rt.depth.view};
    rt.fb = createFramebuffer(rpScene_, views, 2, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    if (!rt.fb) {
        retireImage(rt.color);
        retireImage(rt.depth);
        return 0;
    }
    VkDescriptorSet ds = allocUiSet(rt.color.view, sampLinearClamp_, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (ds == VK_NULL_HANDLE) {
        retireFramebuffer(rt.fb);
        retireImage(rt.color);
        retireImage(rt.depth);
        return 0;
    }
    rt.colorHandle = reinterpret_cast<TextureHandle>(ds);
    rt.w = width;
    rt.h = height;

    // Register in textures_ so the engine can sample it like any other texture.
    VkTextureRec trec;
    trec.image = rt.color;
    trec.mips = 1;
    trec.sampler = SamplerKind::LinearClamp;
    trec.handle = rt.colorHandle;
    textures_[rt.colorHandle] = trec;

    const RenderTargetHandle h = nextTarget_++;
    targets_[h] = rt;
    rtTextures_[h] = rt.colorHandle;
    return h;
}

void VulkanRenderDevice::destroyRenderTarget(RenderTargetHandle h) {
    auto it = targets_.find(h);
    if (it == targets_.end()) return;
    VkTargetRec& rt = it->second;
    retireFramebuffer(rt.fb);
    retireImage(rt.depth);
    // The color image is owned by textures_ too; erase both.
    textures_.erase(rt.colorHandle);
    retireImage(rt.color);
    retireUiSet(reinterpret_cast<VkDescriptorSet>(rt.colorHandle));
    targets_.erase(it);
    rtTextures_.erase(h);
}

TextureHandle VulkanRenderDevice::renderTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

RenderTargetHandle VulkanRenderDevice::createShadowTarget(int size) {
    VkShadowRec s;
    if (!createImageObj(s.depth, VK_FORMAT_D32_SFLOAT, static_cast<uint32_t>(size), static_cast<uint32_t>(size), 1,
                        VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, VK_IMAGE_ASPECT_DEPTH_BIT)) {
        return 0;
    }
    VkImageView views[1] = {s.depth.view};
    s.fb = createFramebuffer(rpShadow_, views, 1, static_cast<uint32_t>(size), static_cast<uint32_t>(size));
    if (!s.fb) {
        retireImage(s.depth);
        return 0;
    }
    VkDescriptorSet ds = allocUiSet(s.depth.view, sampPointClamp_, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    if (ds == VK_NULL_HANDLE) {
        retireFramebuffer(s.fb);
        retireImage(s.depth);
        return 0;
    }
    s.handle = reinterpret_cast<TextureHandle>(ds);
    s.size = size;

    // Handle lookup for engine sampling (image view + depth read-only layout, handled in draw via textures_? shadow uses its own layout) 
    VkTextureRec trec;
    trec.image = s.depth;
    trec.mips = 1;
    trec.sampler = SamplerKind::PointClamp;
    trec.handle = s.handle;
    textures_[s.handle] = trec;
    isDepthTexture_[s.handle] = true;

    const RenderTargetHandle h = nextTarget_++;
    shadows_[h] = s;
    rtTextures_[h] = s.handle;
    return h;
}

void VulkanRenderDevice::destroyShadowTarget(RenderTargetHandle h) {
    auto it = shadows_.find(h);
    if (it == shadows_.end()) return;
    VkShadowRec& s = it->second;
    retireFramebuffer(s.fb);
    retireImage(s.depth);
    textures_.erase(s.handle);
    isDepthTexture_.erase(s.handle);
    retireUiSet(reinterpret_cast<VkDescriptorSet>(s.handle));
    shadows_.erase(it);
    rtTextures_.erase(h);
}

TextureHandle VulkanRenderDevice::shadowTargetTexture(RenderTargetHandle rt) const {
    auto it = rtTextures_.find(rt);
    return it == rtTextures_.end() ? 0 : it->second;
}

// ---------------------------------------------------------------------------
// Passes
// ---------------------------------------------------------------------------

bool VulkanRenderDevice::beginPass(const PassDesc& d) {
    if (!frameActive_ || skipFrame_) return false;
    passKind_ = VkPassKind::None;
    curPassTarget_ = 0;

    if (d.target == 0) {
        VkClearValue cv[2]{};
        const float* c = d.clearColor ? d.color : clearColor_;
        cv[0].color.float32[0] = c[0];
        cv[0].color.float32[1] = c[1];
        cv[0].color.float32[2] = c[2];
        cv[0].color.float32[3] = c[3];
        cv[1].depthStencil.depth = d.depth;
        cv[1].depthStencil.stencil = 0;
        VkRenderPassBeginInfo bi{};
        bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        bi.renderPass = rpSwapScene_;
        bi.framebuffer = fbSwapScene_[imgIdx_];
        bi.renderArea.extent.width = static_cast<uint32_t>(swapW_);
        bi.renderArea.extent.height = static_cast<uint32_t>(swapH_);
        bi.clearValueCount = 2;
        bi.pClearValues = cv;
        f_.vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
        setViewportFlipY(d.width > 0 ? d.width : swapW_, d.height > 0 ? d.height : swapH_);
        passKind_ = VkPassKind::Swap;
        backbufferUsed_ = true;
    } else {
        auto sit = shadows_.find(d.target);
        if (sit != shadows_.end()) {
            VkShadowRec& s = sit->second;
            VkClearValue cv{};
            cv.depthStencil.depth = d.depth;
            cv.depthStencil.stencil = 0;
            VkRenderPassBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bi.renderPass = rpShadow_;
            bi.framebuffer = s.fb;
            bi.renderArea.extent.width = static_cast<uint32_t>(s.size);
            bi.renderArea.extent.height = static_cast<uint32_t>(s.size);
            bi.clearValueCount = 1;
            bi.pClearValues = &cv;
            f_.vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
            setViewportFlipY(d.width > 0 ? d.width : s.size, d.height > 0 ? d.height : s.size);
            passKind_ = VkPassKind::Shadow;
            curPassTarget_ = d.target;
        } else {
            auto tit = targets_.find(d.target);
            if (tit == targets_.end()) return false;
            VkTargetRec& t = tit->second;
            VkClearValue cv[2]{};
            const float* c = d.clearColor ? d.color : clearColor_;
            cv[0].color.float32[0] = c[0];
            cv[0].color.float32[1] = c[1];
            cv[0].color.float32[2] = c[2];
            cv[0].color.float32[3] = c[3];
            cv[1].depthStencil.depth = d.depth;
            cv[1].depthStencil.stencil = 0;
            VkRenderPassBeginInfo bi{};
            bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
            bi.renderPass = rpScene_;
            bi.framebuffer = t.fb;
            bi.renderArea.extent.width = static_cast<uint32_t>(t.w);
            bi.renderArea.extent.height = static_cast<uint32_t>(t.h);
            bi.clearValueCount = 2;
            bi.pClearValues = cv;
            f_.vkCmdBeginRenderPass(cmd_, &bi, VK_SUBPASS_CONTENTS_INLINE);
            setViewportFlipY(d.width > 0 ? d.width : t.w, d.height > 0 ? d.height : t.h);
            passKind_ = VkPassKind::Target;
            curPassTarget_ = d.target;
        }
    }
    blend_ = BlendMode::Alpha;
    depthTest_ = true;
    depthWrite_ = true;
    curProg_ = 0;
    for (auto& u : units_) u = 0;
    boundPipe_ = VK_NULL_HANDLE;
    boundDs_ = VK_NULL_HANDLE;
    boundDynOff_ = UINT32_MAX;
    boundVbo_ = 0;
    boundIbo_ = 0;
    for (int i = 0; i < kNumPrograms; ++i) {
        uniformDirty_[i] = true;
        hasLastUboOff_[i] = false;
    }
    return true;
}

void VulkanRenderDevice::endPass() {
    if (!frameActive_ || skipFrame_ || passKind_ == VkPassKind::None) return;
    f_.vkCmdEndRenderPass(cmd_);
    passKind_ = VkPassKind::None;
    curPassTarget_ = 0;
}

} // namespace

std::unique_ptr<IRenderDevice> CreateVulkanRenderDevice() {
    return std::make_unique<VulkanRenderDevice>();
}

} // namespace wce::rhi