add_library(SimCore STATIC
    src/TerrainMap.cpp
    src/CollisionSystem.cpp
    src/NavMeshAndRvo.cpp
    src/ReplayAndLockstep.cpp
    src/DungeonSystem.cpp
    src/PvpSystem.cpp
    src/SimWorld.cpp
    src/SimWorldRpgSystems.cpp
    src/SimWorldAutoAI.cpp
    src/SimWorldScriptAI.cpp
    src/SimWorldProgressionSystems.cpp
    src/SimWorldCheats.cpp
)
target_include_directories(SimCore PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# STRICT RED LINE: SimCore links ONLY CoreBase, ObjectDB, ScriptRuntime, EnTT — ZERO graphics/UI!
target_link_libraries(SimCore PUBLIC CoreBase ObjectDB ScriptRuntime EnTT::EnTT nlohmann_json::nlohmann_json)
if(WIN32)
    target_link_libraries(SimCore PUBLIC ws2_32)
endif()
