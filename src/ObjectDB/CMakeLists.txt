add_library(ObjectDB STATIC
    src/ObjectDatabase.cpp
    src/Reputation.cpp
)
target_include_directories(ObjectDB PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(ObjectDB PUBLIC CoreBase nlohmann_json::nlohmann_json)
