include(FetchContent)
set(FETCHCONTENT_QUIET OFF)

# 1. Lua 5.4.7 (official upstream C source)
FetchContent_Declare(
    lua_src
    GIT_REPOSITORY https://github.com/lua/lua.git
    GIT_TAG        v5.4.7
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(lua_src)

set(LUA_CORE_SOURCES
    ${lua_src_SOURCE_DIR}/lapi.c
    ${lua_src_SOURCE_DIR}/lcode.c
    ${lua_src_SOURCE_DIR}/lctype.c
    ${lua_src_SOURCE_DIR}/ldebug.c
    ${lua_src_SOURCE_DIR}/ldo.c
    ${lua_src_SOURCE_DIR}/ldump.c
    ${lua_src_SOURCE_DIR}/lfunc.c
    ${lua_src_SOURCE_DIR}/lgc.c
    ${lua_src_SOURCE_DIR}/llex.c
    ${lua_src_SOURCE_DIR}/lmem.c
    ${lua_src_SOURCE_DIR}/lobject.c
    ${lua_src_SOURCE_DIR}/lopcodes.c
    ${lua_src_SOURCE_DIR}/lparser.c
    ${lua_src_SOURCE_DIR}/lstate.c
    ${lua_src_SOURCE_DIR}/lstring.c
    ${lua_src_SOURCE_DIR}/ltable.c
    ${lua_src_SOURCE_DIR}/ltm.c
    ${lua_src_SOURCE_DIR}/lundump.c
    ${lua_src_SOURCE_DIR}/lvm.c
    ${lua_src_SOURCE_DIR}/lzio.c
    ${lua_src_SOURCE_DIR}/lauxlib.c
    ${lua_src_SOURCE_DIR}/lbaselib.c
    ${lua_src_SOURCE_DIR}/lcorolib.c
    ${lua_src_SOURCE_DIR}/ldblib.c
    ${lua_src_SOURCE_DIR}/lmathlib.c
    ${lua_src_SOURCE_DIR}/lstrlib.c
    ${lua_src_SOURCE_DIR}/ltablib.c
    ${lua_src_SOURCE_DIR}/lutf8lib.c
    ${lua_src_SOURCE_DIR}/linit.c
)
# Note: liolib.c, loslib.c, loadlib.c intentionally omitted from sandboxed build
# Wait: linit.c references luaopen_io/os/package; we compile liolib/loslib/loadlib
# only so luaL_openlibs links if ever needed, while our SandboxVM NEVER opens them!
list(APPEND LUA_CORE_SOURCES
    ${lua_src_SOURCE_DIR}/liolib.c
    ${lua_src_SOURCE_DIR}/loslib.c
    ${lua_src_SOURCE_DIR}/loadlib.c
)

add_library(lua54 STATIC ${LUA_CORE_SOURCES})
target_include_directories(lua54 PUBLIC ${lua_src_SOURCE_DIR})
if(MSVC)
    target_compile_options(lua54 PRIVATE /W0)
else()
    target_compile_options(lua54 PRIVATE -w)
endif()

# 2. EnTT (Header-only C++20 ECS)
FetchContent_Declare(
    entt
    GIT_REPOSITORY https://github.com/skypjack/entt.git
    GIT_TAG        v3.14.0
    GIT_SHALLOW    TRUE
)
FetchContent_MakeAvailable(entt)

# 3. nlohmann_json (Single-header release archive — ~150 KB, instant download!)
FetchContent_Declare(
    nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
set(JSON_BuildTests OFF CACHE INTERNAL "")
FetchContent_MakeAvailable(nlohmann_json)

# 4. GUI dependencies (only for RenderCore / WorldEditor / GameClient)
if(WCE_BUILD_GUI)
    FetchContent_Declare(
        glfw
        URL https://github.com/glfw/glfw/archive/refs/tags/3.4.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(glfw)

    FetchContent_Declare(
        imgui_src
        URL https://github.com/ocornut/imgui/archive/refs/tags/v1.91.8-docking.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(imgui_src)

    # 4b. Vulkan headers only (no SDK required): the Vulkan backend loads vulkan-1.dll dynamically,
    #     and dxc.exe (third_party/dxc) compiles the HLSL shaders to SPIR-V at build time.
    FetchContent_Declare(
        vulkan_headers
        URL https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.3.296.tar.gz
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(vulkan_headers)

    add_library(imgui STATIC
        ${imgui_src_SOURCE_DIR}/imgui.cpp
        ${imgui_src_SOURCE_DIR}/imgui_draw.cpp
        ${imgui_src_SOURCE_DIR}/imgui_tables.cpp
        ${imgui_src_SOURCE_DIR}/imgui_widgets.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_glfw.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_win32.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_dx11.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_dx12.cpp
        ${imgui_src_SOURCE_DIR}/backends/imgui_impl_vulkan.cpp
    )
    target_include_directories(imgui PUBLIC
        ${imgui_src_SOURCE_DIR}
        ${imgui_src_SOURCE_DIR}/backends
    )
    # Vulkan backend uses our own dynamic loader (vulkan-1.dll via LoadLibrary) instead of linking an import lib.
    target_compile_definitions(imgui PUBLIC IMGUI_IMPL_VULKAN_NO_PROTOTYPES VK_NO_PROTOTYPES)
    target_link_libraries(imgui PUBLIC glfw opengl32 d3d11 d3d12 dxgi d3dcompiler Vulkan::Headers)
    if(MSVC)
        target_compile_options(imgui PRIVATE /W0)
    endif()
endif()
