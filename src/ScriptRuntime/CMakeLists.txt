add_library(ScriptRuntime STATIC
    src/TriggerApiRegistry.cpp
    src/EcaTranspiler.cpp
    src/LuaSandboxVM.cpp
)
target_include_directories(ScriptRuntime PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ScriptRuntime PUBLIC CoreBase ObjectDB lua54 nlohmann_json::nlohmann_json)
