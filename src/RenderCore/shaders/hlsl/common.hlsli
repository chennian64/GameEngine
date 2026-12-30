#ifndef WCE_COMMON_HLSLI
#define WCE_COMMON_HLSLI

// When compiling to SPIR-V (Vulkan) via dxc -spirv the build script defines WCE_VK so the
// vertex inputs get explicit locations (VkVertexInputAttributeDescription uses the same numbers).
#ifdef WCE_VK
#define VK_LOC(n) [[vk::location(n)]]
#else
#define VK_LOC(n)
#endif

#endif // WCE_COMMON_HLSLI