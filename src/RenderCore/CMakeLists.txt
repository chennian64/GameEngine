add_library(RenderCore STATIC
    src/SkeletonAnim.cpp
    src/SpellVfxSystem.cpp
    src/SceneRenderer.cpp
    src/SceneRendererWeapons.cpp
    src/AudioEngine.cpp
    src/AssetLibrary.cpp
    src/HdArtPack.cpp
    src/RenderDeviceFactory.cpp
    src/GLRenderDevice.cpp
    src/D3D11RenderDevice.cpp
    src/D3D12RenderDevice.cpp
    src/VulkanRenderDevice.cpp
)
target_include_directories(RenderCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

# ---------------------------------------------------------------------------
# Shader build: one HLSL source set -> DXBC (fxc, D3D11) / DXIL (dxc, D3D12) /
# SPIR-V (dxc -spirv, Vulkan), emitted as C++ byte arrays.
# ---------------------------------------------------------------------------
set(WCE_SHADER_HLSL_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders/hlsl)
set(WCE_SHADER_GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated_shaders)
file(GLOB WCE_SHADER_HLSL_FILES CONFIGURE_DEPENDS
    ${WCE_SHADER_HLSL_DIR}/*.hlsl
    ${WCE_SHADER_HLSL_DIR}/*.hlsli
)

set(WCE_FXC "" CACHE FILEPATH "fxc.exe (Windows SDK shader compiler for D3D11 SM5.0)")
if(NOT WCE_FXC)
    set(_wce_wsk_ver "${CMAKE_VS_WINDOWS_TARGET_PLATFORM_VERSION}")
    if(NOT _wce_wsk_ver)
        set(_wce_wsk_ver "10.0.26100.0")
    endif()
    set(WCE_FXC "C:/Program Files (x86)/Windows Kits/10/bin/${_wce_wsk_ver}/x64/fxc.exe")
endif()
set(WCE_DXC "${CMAKE_SOURCE_DIR}/third_party/dxc/bin/x64/dxc.exe" CACHE FILEPATH "dxc.exe with SPIR-V codegen (third_party/dxc)")

find_package(Python3 COMPONENTS Interpreter)
if(Python3_Interpreter_FOUND)
    set(WCE_SHADER_PYTHON "${Python3_EXECUTABLE}")
else()
    set(WCE_SHADER_PYTHON "python")
endif()

set(WCE_SHADER_GEN_OUTPUTS
    ${WCE_SHADER_GEN_DIR}/shader_blobs_d3d11.inc
    ${WCE_SHADER_GEN_DIR}/shader_blobs_d3d12.inc
    ${WCE_SHADER_GEN_DIR}/shader_blobs_vulkan.inc
)
add_custom_command(
    OUTPUT ${WCE_SHADER_GEN_OUTPUTS}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${WCE_SHADER_GEN_DIR}
    COMMAND ${WCE_SHADER_PYTHON} ${CMAKE_SOURCE_DIR}/tools/compile_shaders.py
            --hlsl-dir ${WCE_SHADER_HLSL_DIR}
            --out-dir ${WCE_SHADER_GEN_DIR}
            --fxc ${WCE_FXC}
            --dxc ${WCE_DXC}
    DEPENDS ${WCE_SHADER_HLSL_FILES} ${CMAKE_SOURCE_DIR}/tools/compile_shaders.py
    COMMENT "Compiling HLSL shaders -> DXBC (D3D11) / DXIL (D3D12) / SPIR-V (Vulkan)"
    VERBATIM
)
add_custom_target(RenderCoreShaders DEPENDS ${WCE_SHADER_GEN_OUTPUTS})
add_dependencies(RenderCore RenderCoreShaders)
target_include_directories(RenderCore PRIVATE ${WCE_SHADER_GEN_DIR})

target_sources(RenderCore PRIVATE src/CustomUiRenderer.cpp)

target_link_libraries(RenderCore PUBLIC CoreBase SimCore glfw opengl32 nlohmann_json::nlohmann_json imgui)
if(WIN32)
    target_link_libraries(RenderCore PUBLIC winmm windowscodecs ole32 d3d11 d3d12 dxgi d3dcompiler Vulkan::Headers)
endif()
