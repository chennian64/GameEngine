add_executable(GameClient
    src/main.cpp
)
if(WIN32)
    target_sources(GameClient PRIVATE resources/gameclient.rc)
    target_include_directories(GameClient PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/resources)
endif()
target_link_libraries(GameClient PRIVATE CoreBase ObjectDB ScriptRuntime SimCore AssetPacker RenderCore WowUi imgui glfw opengl32)
if(WIN32)
    target_link_libraries(GameClient PRIVATE imm32)
endif()
target_compile_definitions(GameClient PRIVATE WCE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
