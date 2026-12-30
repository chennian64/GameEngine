add_library(WowUi STATIC
    src/WowCharacterSheet.cpp
    src/WowBagWindow.cpp
    src/WowTalentTree.cpp
    src/WowSpellbook.cpp
    src/WowShopWindow.cpp
    src/WowEnchanterWindow.cpp
    src/WowQuestLog.cpp
    src/WowDungeonFinder.cpp
    src/WowRtsCommandWindow.cpp
    src/WowDialogueWindow.cpp
    src/WowProgressionWindows.cpp
    src/WowBuffBar.cpp
    src/WowPvpWindow.cpp
)
target_include_directories(WowUi PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(WowUi PUBLIC CoreBase ObjectDB SimCore RenderCore imgui)
