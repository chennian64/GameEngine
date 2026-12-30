add_library(CoreBase STATIC
    src/CoreBase.cpp
)
target_include_directories(CoreBase PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
# Strictly C++20 STL only — zero external dependencies!
