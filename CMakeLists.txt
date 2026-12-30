cmake_minimum_required(VERSION 3.24)
project(CustomGameEngine VERSION 1.0.0 LANGUAGES C CXX)

if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(MSVC)
    add_compile_options(/W3 /utf-8 /permissive- /EHsc /bigobj /MP)
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS NOMINMAX WIN32_LEAN_AND_MEAN)
else()
    add_compile_options(-Wall -Wextra)
endif()

option(WCE_BUILD_GUI "Build RenderCore, WorldEditor, and GameClient" ON)
option(WCE_BUILD_TESTS "Build CTest automated regression suite" ON)
option(WCE_ENABLE_LTO "Enable Release Interprocedural Optimization (LTO/IPO)" OFF)
if(WCE_ENABLE_LTO)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT _wce_ipo_ok)
    if(_wce_ipo_ok)
        set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
    endif()
endif()

include(cmake/Dependencies.cmake)

# Layer 1: CoreBase (pure C++20 STL only)
add_subdirectory(src/CoreBase)

# Layer 2: ObjectDB (depends on CoreBase + nlohmann_json)
add_subdirectory(src/ObjectDB)

# Layer 3: ScriptRuntime (depends on CoreBase, ObjectDB, Lua 5.4)
add_subdirectory(src/ScriptRuntime)

# Layer 4: SimCore (PURE HEADLESS - zero graphics/UI dependencies!)
add_subdirectory(src/SimCore)

# Layer 5: AssetPacker (map compiler & .wmap single-file packager)
add_subdirectory(src/AssetPacker)

# Layer 6 & 7: RenderCore, WowUi, GameClient, WorldEditor
if(WCE_BUILD_GUI)
    add_subdirectory(src/RenderCore)
    add_subdirectory(src/WowUi)
    add_subdirectory(src/GameClient)
    add_subdirectory(src/WorldEditor)

    # Offscreen dungeon screenshot tool (hidden window, no focus stealing)
    add_executable(dungeon_shot tools/dungeon_shot.cpp)
    target_link_libraries(dungeon_shot PRIVATE RenderCore SimCore AssetPacker CoreBase WowUi imgui)
    target_compile_definitions(dungeon_shot PRIVATE WCE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
endif()

# Automated CTest suite
if(WCE_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
