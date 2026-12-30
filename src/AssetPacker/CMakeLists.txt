add_library(AssetPacker STATIC
    src/MapPacker.cpp
    src/Campaign.cpp
)
target_include_directories(AssetPacker PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(AssetPacker PUBLIC CoreBase ObjectDB ScriptRuntime SimCore nlohmann_json::nlohmann_json)

add_executable(AssetPackerCli src/main_cli.cpp)
target_link_libraries(AssetPackerCli PRIVATE AssetPacker)
