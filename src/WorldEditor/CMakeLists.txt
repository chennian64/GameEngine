add_executable(WorldEditor
    src/main.cpp
    src/LuaCodeEditor.cpp
    src/EditorWorkflow.cpp
    src/EditorToolsAndViewport.cpp
    src/EditorObjectAndTrigger.cpp
    src/EditorVisualSystems.cpp
    src/EditorAiVisual.cpp
    src/EditorAuxiliaryPanels.cpp
)
if(WIN32)
    target_sources(WorldEditor PRIVATE resources/worldeditor.rc)
    target_include_directories(WorldEditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/resources)
endif()
target_include_directories(WorldEditor PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(WorldEditor PRIVATE CoreBase ObjectDB ScriptRuntime SimCore AssetPacker RenderCore WowUi imgui glfw opengl32)
if(WIN32)
    target_link_libraries(WorldEditor PRIVATE comdlg32)
endif()
target_compile_definitions(WorldEditor PRIVATE WCE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
