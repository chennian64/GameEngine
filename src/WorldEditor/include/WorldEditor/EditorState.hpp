#pragma once

#include "AssetPacker/Campaign.hpp"
#include "AssetPacker/MapPacker.hpp"
#include "CoreBase/Logger.hpp"
#include "RenderCore/AssetLibrary.hpp"
#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "SimCore/ReplayAndLockstep.hpp"
#include "WowUi/WowBagWindow.hpp"
#include "WowUi/WowCharacterSheet.hpp"
#include "WowUi/WowDialogueWindow.hpp"
#include "WowUi/WowDungeonFinder.hpp"
#include "WowUi/WowQuestLog.hpp"
#include "WowUi/WowRtsCommandWindow.hpp"
#include "WowUi/WowShopWindow.hpp"
#include "WowUi/WowEnchanterWindow.hpp"
#include "WowUi/WowSpellbook.hpp"
#include "WowUi/WowTalentTree.hpp"
#include "WowUi/WowProgressionWindows.hpp"
#include "WowUi/WowPvpWindow.hpp"
#include "WorldEditor/EditorCommands.hpp"
#include "WorldEditor/LuaCodeEditor.hpp"

#include <imgui.h>

#include <array>
#include <filesystem>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace wce::editor {

// Tracks a continuous ImGui widget edit (slider drag / text typing) by widget ID instead of a single
// global bool: switching focus directly from widget A to widget B commits A's undo command first using
// the frame-start snapshot (so B's click-frame value is never folded into A), then starts B's snapshot.
template <typename Snapshot, typename CommitFn>
inline void TrackImGuiWidgetEdit(ImGuiID& activeItem, Snapshot& activeBefore, const Snapshot& frameBefore,
                                 const Snapshot& current, CommitFn&& commit) {
    const ImGuiID iid = ImGui::GetItemID();
    if (ImGui::IsItemActivated()) {
        if (activeItem != 0 && activeItem != iid) commit(activeBefore, frameBefore);
        activeItem = iid;
        activeBefore = frameBefore;
    }
    if (ImGui::IsItemDeactivatedAfterEdit() && activeItem == iid) {
        commit(activeBefore, current);
        activeItem = 0;
    }
}

// Unified window titles (used both in ImGui::Begin and DockBuilder)
inline constexpr const char* kWinTools     = "地形与场景工具##Tools";
inline constexpr const char* kWinSelection = "选中对象 / 属性##Selection";
inline constexpr const char* kWinViewport  = "3D 场景与试玩视口##Viewport";
inline constexpr const char* kWinObjectDB  = "物编数据编辑器##ObjectDB";
inline constexpr const char* kWinTrigger   = "ECA 可视化触发器##Triggers";
inline constexpr const char* kWinStoryUi   = "任务/剧情/UI/资产##StoryUiAssets";
inline constexpr const char* kWinDebugger  = "调试/校验/历史/性能##Debugger";
inline constexpr const char* kWinHeroRpg   = "英雄与RTS指挥面板##HeroRpg";
inline constexpr const char* kWinObjectManager = "物体管理器##ObjectManager";
inline constexpr const char* kWinVisualSystems = "可视化系统编辑器 (天赋/物品/套装/掉落/成长)##VisualSystems";

enum class ViewportTool : int {
    Select = 0,
    HeightRaise,
    HeightLower,
    HeightSmooth,
    HeightFlatten,
    HeightNoise,
    HeightRamp,
    CliffRaise,
    CliffLower,
    CliffLevel2,
    CliffFlat,
    SplatGrass,
    SplatDirt,
    SplatStone,
    SplatSnow,
    SplatAutumn,
    SplatMoss,
    SplatScorch,
    SplatIce,
    PaintBlight,
    ClearBlight,
    BlockPath,
    UnblockPath,
    PathingWater,
    PathingShallowWater,
    PathingGround,
    PathingNoBuild,
    PathingAirOnly,
    PlaceUnit,
    PlaceDoodad,
    PlaceDestructible,
    PlaceItem,
    DrawRegion,
    CameraPresetTool,
    AddPatrolWaypoint,
    PlaceStartLocation,
    DrawWaterBody,        // Draw a local water/lava body rectangle on the terrain
    PlacePointLight,      // Place point lights on click
    PlaceAmbientEmitter,  // Place spatial looping ambience emitters on click
    MeasureTool,          // Measure world distances / angles / polygon area
    PathTestTool,         // Click start then goal to test pathfinding along current terrain/navmesh
    PickRouteTool,        // Interactive polyline drawing for routes/patrols (callback driven)
    Count
};

enum class SelectedKind : uint8_t {
    None = 0,
    Unit,
    Doodad,
    Interactable,
    Item,
    Region,
    Camera
};
enum class GizmoMode : int {
    Translate = 0,
    Rotate = 1,
    Scale = 2
};

struct EditorState {
    std::filesystem::path schemaDir;
    std::filesystem::path projectDir;
    std::filesystem::path exportWmapPath;
    std::filesystem::path replayPath;
    std::filesystem::path autosaveDir;
    std::filesystem::path autosaveBaseDir; // root holding one autosave subdir per project
    std::vector<std::filesystem::path> recentProjectDirs;

    MapProject project;
    CampaignDef campaign;
    bool campaignLoaded = false;
    char campaignPathBuf[512]{};
    CommandStack cmdStack;
    bool projectDirty = false;

    // Viewport & Rendering
    SceneRenderer renderer;
    AudioEngine audio;
    AssetLibrary assets;
    RtsCamera camera;
    SceneRenderOptions renderOpts;

    // Camera navigation & smooth preset transitions
    bool cameraFreeFly = false;
    bool cameraEdgeScroll = true;
    bool cinematicPreviewActive = false;
    bool cinematicPreviewScrubbing = false; // manual playhead / keyframe drag: hold time instead of advancing
    std::string cinematicPreviewTrackId;
    float cinematicPreviewTime = 0.0f;
    bool showPathingOverlay = false; // F4: render the pathing-texture layer in the viewport
    bool showContourOverlay = false; // draw height contour lines in the viewport
    bool showBlightOverlay = false;  // highlight blight tiles in the viewport
    float contourInterval = 1.0f;    // contour line spacing in metres
    bool showMapBoundsOverlay = true; // Render playableRect & cameraBounds outlines in 3D viewport
    bool showGameplayRoutesOverlay = true; // Render waves, creep camps, nav bridges & interactable links in 3D viewport
    bool showPvpArenaOverlay = true; // Render custom PvP arena spawns, shadow sight & prep gates in 3D viewport
    float cameraPanSpeed = 20.0f;
    bool camTransitionActive = false;
    Vec3 camFromTarget{16.0f, 0.0f, 16.0f};
    Vec3 camToTarget{16.0f, 0.0f, 16.0f};
    float camFromDist = 22.0f, camToDist = 22.0f;
    float camFromYaw = 0.0f, camToYaw = 0.0f;
    float camFromPitch = 0.85f, camToPitch = 0.85f;
    float camFromFov = 0.78f, camToFov = 0.78f;
    float camFromRoll = 0.0f, camToRoll = 0.0f;
    float camFromNearZ = 0.2f, camToNearZ = 0.2f;
    float camFromFarZ = 420.0f, camToFarZ = 420.0f;
    float camTransitionElapsed = 0.0f;
    float camTransitionDuration = 0.6f;

    // Active tool & brush settings
    ViewportTool activeTool = ViewportTool::Select;
    GizmoMode gizmoMode = GizmoMode::Translate;
    float brushRadius = 2.2f;
    float brushStrength = 0.55f;
    float brushHardness = 0.35f;
    int brushShape = 0; // 0 = circle, 1 = square, 2 = diamond (see BrushShape)
    float flattenTargetHeight = 0.5f;
    int cliffTargetLevel = 2; // 0..4 direct cliff level for the CliffLevel2 tool
    float noiseAmplitude = 0.35f;
    float rampHalfWidth = 1.8f;
    uint32_t noiseStrokeSeed = 1337u;
    int terrainPresetIdx = 0;
    int envPresetIdx = 0;
    int borderWallMargin = 2;

    // Snap & Alignment
    bool snapGridEnabled = false;
    float snapGridSize = 1.0f;
    bool snapAngleEnabled = false;
    float snapAngleStepDeg = 45.0f;
    bool showAlignGuides = true;

    // Layer Visibility & Lock
    bool layerShowUnits = true;
    bool layerLockUnits = false;
    bool layerShowDoodads = true;
    bool layerLockDoodads = false;
    bool layerLockRegions = false;
    bool layerShowInteractables = true;
    bool layerLockInteractables = false;
    bool layerShowItems = true;
    bool layerLockItems = false;
    bool layerShowPointLights = true;
    bool layerShowWaterBodies = true;
    bool layerShowAmbientEmitters = true;

    // Placement Palette & Doodad Library
    std::string placeUnitProto = "unit.custom.frost_tower";
    int placeUnitOwner = 1;
    float placementYaw = 0.0f;
    char unitPaletteSearchBuf[128] = "";
    int unitPaletteCategory = 0; // 0=全部 1=英雄 2=建筑 3=作战单位 4=NPC/中立
    std::string placeDoodadProto = "doodad.base.pine_tree";
    std::string placeDoodadKind = "pine_tree";
    char doodadPaletteSearchBuf[128] = "";
    std::string doodadPaletteCategory; // empty = all category_tag groups
    float doodadDefaultScale = 1.05f;
    bool doodadRandomYaw = true;
    bool doodadRandomScale = true;
    bool unitRandomYaw = false;
    bool unitRandomScale = false;
    float unitScaleMin = 0.9f;
    float unitScaleMax = 1.15f;
    float doodadScaleMin = 0.85f;
    float doodadScaleMax = 1.35f;
    bool doodadBatchBrush = false;
    float doodadBatchSpacing = 1.8f;
    Vec2 lastBatchDoodadPos{-999.0f, -999.0f};
    uint32_t doodadRngState = 0x9E3779B9u;

    // Destructible Placement Palette (synced with ObjectDB "destructible" prototypes)
    std::string placeDestructibleProto = "destructible.base.wooden_gate";
    char destructiblePaletteSearchBuf[128] = "";
    std::string destructiblePaletteCategory;

    // Ground Item Placement Palette (synced with ObjectDB "item" prototypes)
    std::string placeItemProto = "item.base.potion_hp";
    char itemPaletteSearchBuf[128] = "";
    int selectedItemIdx = -1;
    std::set<int> selectedItems;     // multi-selection of ground items (kept in sync with selectedItemIdx)

    // Selection, Multi-Selection, Marquee, Hover & Clipboard
    int selectedPlacedUnitIdx = -1;
    int selectedDoodadIdx = -1;
    int selectedInteractableIdx = -1;
    std::set<int> selectedUnits;
    std::set<int> selectedDoodads;
    std::set<int> selectedInteractables; // viewport / object manager multi-selection for interactables
    std::set<int> objMgrInteractablePicks; // Object Manager batch selection (UI-only)
    std::set<int> objMgrRegionPicks;       // Object Manager batch selection (UI-only)
    std::set<int> objMgrCameraPicks;       // Object Manager batch selection (UI-only)
    int hoveredUnitIdx = -1;
    int hoveredDoodadIdx = -1;
    int hoveredInteractableIdx = -1;
    int hoveredItemIdx = -1;
    Vec2 dragStartItemPos{0.0f, 0.0f};
    Vec2 lastCursorWorld{16.0f, 16.0f};
    bool lastCursorHit = false;

    bool draggingPlacedObj = false;
    Vec2 dragObjStartWorld{0.0f, 0.0f};
    std::vector<std::pair<int, Vec2>> dragStartUnitPositions;
    std::vector<std::pair<int, Vec2>> dragStartDoodadPositions;
    std::vector<std::pair<int, float>> dragStartUnitFacings;
    std::vector<std::pair<int, float>> dragStartUnitPitches;
    std::vector<std::pair<int, float>> dragStartUnitRolls;
    std::vector<std::pair<int, float>> dragStartDoodadYaws;
    std::vector<std::pair<int, float>> dragStartDoodadPitches;
    std::vector<std::pair<int, float>> dragStartDoodadRolls;
    std::vector<std::pair<int, float>> dragStartDoodadScales;
    std::vector<std::pair<int, float>> dragStartUnitScales;
    std::vector<std::pair<int, Vec2>> dragStartInteractablePositions;
    std::vector<std::pair<int, float>> dragStartInteractableYaws;
    std::vector<std::pair<int, float>> dragStartInteractableScales;
    bool draggingInteractable = false;
    Vec2 dragStartInteractablePos{0.0f, 0.0f};
    ImVec2 dragStartMouseScreen{0.0f, 0.0f};

    bool marqueeActive = false;
    ImVec2 marqueeStartScreen{0.0f, 0.0f};
    ImVec2 marqueeEndScreen{0.0f, 0.0f};

    std::vector<UnitPlacement> clipboardUnits;
    std::vector<DoodadPlacement> clipboardDoodads;
    std::vector<InteractableDef> clipboardInteractables;
    std::vector<ItemPlacement> clipboardItems;
    std::vector<RegionDef> clipboardRegions;
    std::vector<CameraPreset> clipboardCameras;

    // Interactive strokes (Terrain / Region / Ramp / Doodad Batch)
    bool terrainStrokeActive = false;
    TerrainGridSnapshot terrainStrokeBefore;
    bool doodadBatchStrokeActive = false;
    std::vector<DoodadPlacement> doodadBatchPlaced;
    bool regionDragging = false;
    Vec2 regionDragStart{0.0f, 0.0f};
    Vec2 regionDragEnd{0.0f, 0.0f};
    int regionHandleDrag = -1;        // 0..7 = NW,N,NE,E,SE,S,SW,W resize handle being dragged
    bool regionMoveDrag = false;      // dragging the body of the selected region
    Rect regionEditBefore{};          // geometry snapshot for the in-progress region edit
    std::vector<std::pair<int, Rect>> regionMultiEditBefore; // multi-select region move snapshot (idx -> bounds)
    int boundsDragTarget = 0;         // 0=none, 1=playableRect, 2=cameraBounds
    int boundsDragCorner = -1;        // 0=minXminY 1=maxXminY 2=maxXmaxY 3=minXmaxY
    Rect boundsDragBefore{};
    bool rampDragging = false;
    Vec2 rampDragStart{0.0f, 0.0f};
    Vec2 rampDragEnd{0.0f, 0.0f};

    // Undo snapshots for continuous widget edits (Environment / Unit Inspector / Doodad Inspector)
    bool envEditActive = false;
    TerrainEnvironment envEditBefore;
    ImGuiID envEditItem = 0;
    bool unitEditActive = false;
    int unitEditIdx = -1;
    UnitPlacement unitEditBefore;
    ImGuiID unitEditItem = 0;
    bool doodadEditActive = false;
    int doodadEditIdx = -1;
    DoodadPlacement doodadEditBefore;
    ImGuiID doodadEditItem = 0;
    bool interEditActive = false;
    int interEditIdx = -1;
    InteractableDef interEditBefore;
    ImGuiID interEditItem = 0;
    bool itemEditActive = false;
    int itemEditIdx = -1;
    ItemPlacement itemEditBefore;
    ImGuiID itemEditItem = 0;
    bool regionPropEditActive = false; // property-panel continuous edit on one region (undo snapshot)
    int regionPropEditIdx = -1;
    std::vector<RegionDef> regionPropEditBefore;
    ImGuiID regionPropEditItem = 0;
    bool camPresetEditActive = false;
    int camPresetEditIdx = -1;
    CameraPreset camPresetEditBefore;
    ImGuiID camPresetEditItem = 0;
    bool objColorEditActive = false;
    std::string objColorEditKey;
    std::string objColorEditBefore;

    // Regions & Camera Presets UI
    char regionSearchBuf[128] = "";
    int selectedRegionIdx = -1;
    std::set<int> selectedRegions;   // viewport/list multi-select (UI only)
    bool regionPickMode = false;     // when true, clicks inside the viewport pick regions
    int selectedCameraIdx = -1;
    std::set<int> selectedCameras;   // viewport/list multi-select (UI only)
    bool cameraPickMode = false;     // when true, clicks on frustum markers pick camera presets
    char newCamNameBuf[64] = "新预设镜头";
    int selectedPlayerSlot = 0; // index into project.effectivePlayerSlots()

    // ---- Generic viewport coordinate / tag picking (used by ECA slot editor & property panels) ----
    // mode: 0=off, 1=world point -> callback(tag="", x, y), 2=unit instance tag -> callback(tag, x, y)
    struct ViewportPickRequest {
        int mode = 0;
        std::string prompt; // banner text shown in viewport while picking
        std::function<void(const std::string& tag, float x, float y)> onPick;
        void reset() { mode = 0; prompt.clear(); onPick = nullptr; }
    } pickRequest;

    // ---- Polyline / multi-point drawing callback (waypoint routes, patrol routes, measurement) ----
    bool multiPointDrawActive = false;
    std::vector<Vec2> multiPointDrawPoints;
    std::string multiPointDrawLabel;
    std::function<void(const std::vector<Vec2>&)> multiPointDrawDone; // Enter / right-click with >=2 points finishes

    // ---- Gizmo axis / ring hit-test & drag state ----
    int hoveredGizmoAxis = 0;       // 0=none, 1=X, 2=Y(vertical), 3=Z, 4=YawRing, 5=PitchRing, 6=RollRing, 7=ScaleUniform
    int activeGizmoAxis = 0;        // non-zero while dragging a gizmo handle
    bool gizmoDragSuppressClick = false;
    Vec3 gizmoDragStartTarget{0.0f, 0.0f, 0.0f};
    float gizmoDragStartParam = 0.0f;
    float gizmoDragAccum = 0.0f;

    // ---- Gameplay route / overlay endpoint drag state ----
    int routeDragType = 0;          // 0=none; 1..16 enumerated in ToolsAndViewport route handling
    int routeDragIndex = -1;
    int routeDragSubIndex = -1;
    Vec2 routeDragBeforeA{0.0f, 0.0f};
    Vec2 routeDragBeforeB{0.0f, 0.0f};
    std::vector<Vec2> routeDragWaypointsBefore;

    // ---- Local water bodies / point lights / ambient emitters selection & creation params ----
    int selectedWaterBodyIdx = -1;
    int selectedPointLightIdx = -1;
    int selectedAmbientEmitterIdx = -1;
    bool waterBodyDragActive = false;
    Vec2 waterBodyDragStart{0.0f, 0.0f};
    Vec2 waterBodyDragEnd{0.0f, 0.0f};
    Rect waterBodyEditBefore{};
    int waterBodyDefaultKind = 0;   // 0=water, 1=lava
    float waterBodyHeightOffset = 0.6f; // surface offset relative to average terrain height in brush center
    Color4 newWaterColor{0.14f, 0.50f, 0.74f, 0.72f};

    // Point light placement params
    Color4 newLightColor{1.0f, 0.72f, 0.35f, 1.0f};
    float newLightRadius = 12.0f;
    float newLightIntensity = 2.5f;
    float newLightHeightOffset = 2.5f;
    bool selectedSceneObjectIsLightOrSound = false;

    // ---- Measurement & pathfinding test tooling ----
    std::vector<Vec2> measurePoints;          // clicked vertices (>=2 distance, >=3 area, >=2 angle from midpoint)
    std::vector<Vec2> pathTestPoints;         // 0..2 points [start, goal]; computed path cached below
    std::vector<Vec2> pathTestResult;
    bool pathTestReachable = false;
    int pathTestMoveTypeIdx = 0;              // 0=Ground, 1=Amphibious, 2=Air
    bool showNavMeshPolysOverlay = false;
    bool showTechDependencyGraph = false;     // draw tech-tree dependency graph overlay in Story/Debugger window
    int selectedTechProtoIdx = 0;             // cached for tech dependency graph

    // ---- Unit / model preview shared params ----
    float modelPreviewYaw = 0.35f;
    float modelPreviewPitch = 0.0f;
    float modelPreviewZoom = 1.0f;
    float modelPreviewPhase = 0.0f;
    bool modelPreviewAutoRotate = true;
    bool showSelectionInspector = true; // independent Selection/Properties window
    bool showVisualSystemsWindow = true; // Visual Talent / Item / Set / Enchant / Loot / Mount / Faction / Glyph / Rune / AI / Buff Editor
    int requestedVisualSystemTab = -1; // 0=Talent 1=Item 2=Set&Enchant 3=LootTable 4=Mount 5=Faction 6=Glyph 7=Rune 8=AI 9=Buff
    int requestedStoryUiTab = -1;      // 0=Quest 1=Cinematic 2=UI 3=Assets 4=Campaign 5=Dialogue
    int requestedEcaTab = -1;          // 0=Tree 1=Globals 2=Lua 3=Preview

    // Visual Systems Editor state
    int visTalentClassIdx = 1; // 0=通用(空), 1..9=九大职业, 10=全部
    std::string visSelectedTalentId;
    std::string visTalentLinkSourceId; // non-empty while picking prereq target on canvas
    char visTalentSearchBuf[128] = "";

    std::string visSelectedItemId;
    char visItemSearchBuf[128] = "";
    int visItemKindFilter = 0; // 0=全部 1=装备 2=消耗品 3=材料
    int visItemRarityFilter = -1; // -1=全部 0..5=稀有度
    int visItemSlotFilter = 0; // 0=全部 1..12=部位
    int visItemClassFilter = 0; // 0=全部 1..9=职业

    std::string visSelectedSetId;
    std::string visSelectedEnchantId;
    std::string visSelectedLootId;
    char visLootAddSearchBuf[128] = "";

    // AI Behavior Visual Editor state
    std::string visAiSelectedUnitId;
    char visAiUnitSearchBuf[128] = "";
    int visAiUnitFilter = 0; // 0=all, 1=monster, 2=boss, 3=hero
    char visAiRuleTagBuf[64] = "hero";
    struct VisualAiRuleRow {
        int condType = 0; // 0=hp<%, 1=mana>=%, 2=dist<=R, 3=nearby>=N, 4=always
        float condVal = 40.0f;
        int actionType = 0; // 0=cast ability, 1=auto cast, 2=hero auto manage, 3=attack nearest
        std::string abilityId;
        bool takeOver = false;
    };
    std::vector<VisualAiRuleRow> visAiRules;

    std::string visSelectedMountId;
    char visMountSearchBuf[128] = "";

    std::string visSelectedFactionId;
    char visFactionSearchBuf[128] = "";

    std::string visSelectedGlyphId;
    char visGlyphSearchBuf[128] = "";
    int visGlyphClassFilter = 0; // 0=全部, 1=通用(空), 2..10=九大职业
    int visGlyphTypeFilter = 0;  // 0=全部, 1=主雕文(major), 2=次级雕文(minor)

    std::string visSelectedRuneId;
    char visRuneSearchBuf[128] = "";
    int visRuneTypeFilter = 0;   // 0=全部, 1=offense, 2=defense, 3=utility, 4=prismatic
    int visRuneTierFilter = 0;   // 0=全部, 1..5=T1..T5

    std::string visSelectedBuffId;
    char visBuffSearchBuf[128] = "";
    int visBuffHarmfulFilter = 0; // 0=全部, 1=增益(Buff), 2=减益(Debuff)
    int visBuffFeatureFilter = 0; // 0=全部, 1=急速相关, 2=控制状态, 3=持续伤害/护盾

    char visIconPickerSearchBuf[128] = "";
    int visIconPickerCatIdx = 0;

    std::string visStatusMsg;

    // Minimap UI
    float minimapSizePx = 190.0f;

    // Authoring skeletal animation preview
    int previewAnimIdx = 1; // 0:待机 1:行走 2:攻击 3:施法
    float previewAnimTime = 0.0f;

    // Layout, Theme, Language & Autosave
    bool needResetLayout = true;
    int themeIdx = 0; // 0=暗夜深蓝 1=艾泽拉斯金蓝 2=经典浅灰
    bool uiEnglish = false;
    bool autosaveEnabled = true;
    float autosaveIntervalSec = 120.0f;
    float autosaveTimerSec = 0.0f;
    std::string lastAutosaveTimeStr;
    bool lastAutosaveFailed = false;
    std::string autosaveErrorMsg;
    bool showCrashRecoveryModal = false;
    bool recoveryBackupPending = false; // autosaveDir holds the backup of a just-restored project; delete after first successful save

    // Modals & Confirmation
    bool showNewMapModal = false;
    char wizMapNameBuf[128] = "新建艾泽拉斯地图";
    int wizWidth = 48;
    int wizHeight = 48;
    int wizTerrainPreset = 1; // 0=空白平原 1=缓坡 2=山地峡谷 3=冰雪高原 4=熔火裂谷 5=湖心岛屿
    int wizEnvPreset = 0;
    bool wizBorderWall = true;

    bool showMapPropsModal = false;
    int resizeMapW = 32;
    int resizeMapH = 32;

    bool showSaveAsModal = false;
    char saveAsDirBuf[260] = "";
    bool showShortcutsModal = false;

    bool showConfirmModal = false;
    std::string confirmTitle;
    std::string confirmMessage;
    std::function<void()> confirmAction;
    bool showExitModal = false;  // dedicated exit prompt (Save / Discard / Cancel)
    bool closeConfirmed = false; // set after the save-on-exit prompt has been resolved

    // Validation & Performance Stats
    std::vector<MapValidationIssue> validationIssues;
    int validationFilterSeverity = -1; // -1=全部, 0=Info, 1=Warn, 2=Error
    std::string validationFilterCategory; // empty = 全部类别
    char validationSearchBuf[128] = "";
    int requestedDebuggerTab = -1; // 0=Console 1=Validation 2=History 3=Perf
    std::array<float, 120> fpsHistory{};
    int fpsHistoryOffset = 0;
    float lastFrameMs = 16.6f;
    bool showViewportPerfHud = true;
    int consoleLevelFilter = 0; // 0=All, 1=Warn+, 2=Error

    // ObjectDB Editor state
    std::string objFilterKind = "unit";
    std::string selectedObjId = "unit.base.hero";
    char objSearchBuf[128] = "";
    char objFieldSearchBuf[128] = ""; // filter schema fields by key/description within the selected object
    bool objOnlyModified = false;
    bool objAbilityDataFilter = false; // ability: only show fields used by the current spell_effect
    bool showObjRawData = false; // Ctrl+D raw-data table (resolved values + override flags)
    char newDerivedIdBuf[128] = "unit.custom.my_unit";
    char objRenameBuf[128] = "";
    std::unordered_map<std::string, FieldValue> objFieldClipboard;
    std::string objFieldClipboardKind;
    float batchStartVal = 60.0f;
    float batchStepOrFactor = 40.0f;
    int batchLevels = 4;
    std::string objStatusMsg;

    // ECA Trigger Editor & Lua Debugger state
    int selectedTriggerIdx = 0;
    char trigSearchBuf[128] = "";
    std::string cachedLuaSource;
    SourceMap cachedSourceMap;
    std::set<std::pair<std::string, uint32_t>> astBreakpoints;
    std::unordered_map<std::string, std::set<int32_t>> lineBreakpoints;
    std::unordered_map<std::string, std::unordered_map<int32_t, std::string>> lineBpConditions;
    int customLuaViewMode = 0;
    std::vector<std::string> watchExpressions = {"Engine.GetGold(1)", "Engine.GetScore(1)"};
    char newWatchBuf[256] = "";
    char replInputBuf[512] = "";
    std::vector<std::pair<std::string, std::string>> replHistory;
    int invPageIdx = 0;
    char newTriggerNameBuf[128] = "新建触发器";
    char newTriggerCatBuf[64] = "玩法逻辑";
    char customLuaBuf[512] = "Engine.Log(\"自定义 Lua 代码已执行\")";
    char trigCommentBuf[256] = "在此填写触发器注释...";
    char mapScriptBuf[16384] = "";
    int32_t luaSyntaxErrLine = -1;
    std::string luaSyntaxErrMsg;
    int addEventApiIdx = 0;
    int addActionApiIdx = 0;
    char newGlobalNameBuf[64] = "g_wave_count";
    int newGlobalTypeIdx = 0;
    char newGlobalInitBuf[64] = "0";
    bool newGlobalIsArray = false;
    std::optional<TriggerDef> triggerClipboard;
    std::optional<StmtNode> stmtClipboard;
    // Strongly-typed slot editor & nested Condition builder
    ExprNode* editingExprSlot = nullptr;
    std::string editingSlotExpectedType = "number";
    char slotLitBuf[256] = "";
    bool openSlotModal = false;
    bool openCondBuilderModal = false;
    int condBuilderTriggerIdx = -1;
    int condBuilderCondIdx = -1;

    // Asset Import Manager state
    char assetSearchBuf[128] = "";
    char objManagerSearchBuf[128] = "";

    // Custom UI WYSIWYG Canvas state
    int selectedCustomUiIdx = -1;
    bool uiCanvasShowGrid = true;
    bool uiCanvasSnapGrid = true;
    float uiCanvasGridStep = 0.02f;
    int uiCanvasDragMode = 0; // 0=none, 1=move, 2=resize-SE
    ImVec2 uiCanvasDragStartMouse{0.0f, 0.0f};
    float uiCanvasStartX = 0.0f, uiCanvasStartY = 0.0f;
    float uiCanvasStartW = 0.0f, uiCanvasStartH = 0.0f;
    std::vector<CustomUiWidgetDef> uiCanvasDragBefore;

    // PIE Play-In-Editor & Replay
    bool pieRunning = false;
    bool pieManualPause = false;
    std::unique_ptr<SimWorld> pieSim;
    uint32_t pieLastTerrainRev = 0;
    uint64_t pieLastVisualEventTick = UINT64_MAX;
    double pieAccum = 0.0;
    float pieUiAnimTimeSec = 0.0f;
    std::set<EntityHandle> pieSelectedUnits;
    int piePendingCastSlot = -1;
    std::string piePendingBuildProto;
    // Shared WoW-style PIE floating viewers ([C] Paperdoll, [I] Bag, [T] Talent Tree, [K] Spellbook, [B] Shop, [J] Quest Log, [P] Dungeon, [N] RTS Command)
    bool pieShowCharSheet = false;
    bool pieShowBag = false;
    bool pieShowTalentTree = false;
    bool pieShowSpellbook = false;
    bool pieShowShop = false;
    bool pieShowEnchanter = false;
    bool pieShowQuestLog = false;
    bool pieShowDungeon = false;
    bool pieShowPvp = false;
    bool pieShowRts = false;
    // v37: [U] Reputation, [Y] Mount Collection, [O] Glyph & Rune
    bool pieShowReputation = false;
    bool pieShowMount = false;
    bool pieShowGlyph = false;
    WowProgressionWindowState pieProgressionState;
    WowCharacterSheetState pieCharSheetState;
    WowBagWindowState pieBagState;
    WowTalentTreeState pieTalentState;
    WowSpellbookState pieSpellbookState;
    WowShopWindowState pieShopState;
    WowEnchanterWindowState pieEnchanterState;
    WowQuestLogState pieQuestLogState;
    WowDungeonFinderState pieDungeonState;
    WowPvpWindowState piePvpState;
    WowRtsCommandState pieRtsState;
    WowDialogueWindowState pieDialogueState;

    // PIE Single-Player Debug Cheat Panel state
    char pieCheatCmdBuf[256] = "";
    char pieCheatFilter[64] = "";
    int pieCheatItemIdx = 0;
    int pieCheatItemCount = 1;
    int pieCheatSetIdx = 0;
    int pieCheatFactionIdx = 0;
    int pieCheatRepDelta = 5000;
    int pieCheatMountIdx = 0;
    int pieCheatGlyphIdx = 0;
    int pieCheatRuneIdx = 0;
    int pieCheatRuneSlot = 0;
    std::string pieCheatFeedback;

    // Random Dungeon & Balance Config
    int dungThemeIdx = 1;
    int dungLevel = 5;
    int dungDiffIdx = 1;
    uint32_t dungAffixes = Affix_Fortified;
    // PvP Arena & Balance Editor state
    int pvpPreviewModeIdx = 0;       // 0=1v1, 1=2v2, 2=3v3
    int pvpPreviewArenaIdx = 0;      // 0=FourPillars, 1=TwinBridges, 2=CentralAltar, 3=Custom
    bool pvpPreviewNormalizeGear = true;
    int pvpPreviewSeed = 20261229;
    int dungSeed = 20261225;
    int wowLearnAbIdx = 0;

    std::string statusBanner = "就绪 - 已加载《艾泽拉斯要塞塔防》示例地图";

    // Cached runtime baked ObjectDB & zero-copy PIE snapshots (avoid per-frame full DB bake + snapshot deep copies)
    BakedObjectDB cachedBakedDb;
    uint64_t cachedBakedDbRev = 0;
    const BakedObjectDB& ensureBakedDb() {
        const uint64_t rev = project.objectDb.revision();
        if (cachedBakedDbRev != rev) {
            cachedBakedDb = project.objectDb.bake();
            cachedBakedDbRev = rev;
        }
        return cachedBakedDb;
    }
    std::shared_ptr<const RenderSnapshot> piePrevSnap = std::make_shared<RenderSnapshot>();
    std::shared_ptr<const RenderSnapshot> pieCurrSnap = std::make_shared<RenderSnapshot>();
    uint64_t pieLastSnapVersion = UINT64_MAX;
    std::vector<AudioOccluder> pieAudioOccluders;

    // Core helpers (implemented in EditorWorkflow.cpp)
    const char* tr(const char* zh, const char* en) const noexcept { return uiEnglish ? en : zh; }
    Vec2 applyGridSnap(Vec2 p) const noexcept;
    float applyAngleSnap(float rad) const noexcept;
    float nextRandomFloat(float lo, float hi) noexcept;

    void clearSelection();
    void selectSingleItem(int idx);
    void selectSingleRegion(int idx, bool additive = false);
    void selectSingleCamera(int idx, bool additive = false);
    bool hasSelectedItems() const noexcept { return !selectedItems.empty() || (selectedItemIdx >= 0); }
    // Centralized project save that syncs embedded campaign data so Ctrl+S, menu Save, Save As,
    // autosave and exit-save all persist campaign.json consistently. Implemented in EditorWorkflow.cpp.
    bool saveProjectTo(const std::filesystem::path& dir, std::string* outError = nullptr, bool asAutosave = false);
    // Re-read imported textures/terrain/**.png assets and push them into the terrain material cache.
    void reloadImportedTerrainTextures();
    void selectSingleUnit(int idx);
    void selectSingleDoodad(int idx);
    void selectSingleInteractable(int idx);
    bool hasAnySelection() const noexcept {
        return !selectedUnits.empty() || !selectedDoodads.empty() || !selectedInteractables.empty() ||
               !selectedItems.empty() ||
               (selectedInteractableIdx >= 0 && selectedInteractableIdx < static_cast<int>(project.interactables.size())) ||
               (selectedItemIdx >= 0 && selectedItemIdx < static_cast<int>(project.terrain.items().size())) ||
               !selectedRegions.empty() ||
               (selectedRegionIdx >= 0 && selectedRegionIdx < static_cast<int>(project.terrain.regions().size())) ||
               !selectedCameras.empty() ||
               (selectedCameraIdx >= 0 && selectedCameraIdx < static_cast<int>(project.terrain.cameraPresets().size()));
    }
    InteractableDef buildDestructibleFromProto(std::string_view protoId, Vec2 worldPos) const;
    void placeDestructibleAt(std::string_view protoId, Vec2 worldPos, const std::string& cmdLabel);
    Vec2 selectionCenterWorld() const;
    void focusCameraOnWorld(Vec2 worldPos, float targetDist = 18.0f);
    void focusCameraOnSelection();
    void setBirdEyeOverview();
    void smoothJumpToCamera(const CameraPreset& cp);
    void updateCameraTransition(float dt);

    void copySelection();
    void pasteSelection(Vec2 anchorWorld);
    void duplicateSelection();
    void deleteSelection();
    void alignSelection(int mode); // 0=AlignX, 1=AlignY, 2=SnapToGrid, 3=DistributeX

    void recompileEcaPreview();
    void syncBreakpointsToPie();
    void toggleLineBreakpoint(const std::string& file, int32_t line);
    void setLineBreakpointCondition(const std::string& file, int32_t line, const std::string& cond);
    void startPie();
    void stopPie();
    void restartPie(); // stop + reboot with the current project (hot reload of scripts/triggers)

    void runValidation();
    void jumpToValidationIssue(const MapValidationIssue& issue);
    void requestConfirm(std::string title, std::string msg, std::function<void()> action);
    void applyProjectLoaded(const std::string& bannerMsg);
    void applyImportedProjectAssets();

    void loadRecentProjects();
    void saveRecentProjects() const;
    void recordRecentProject(const std::filesystem::path& dir);
    void performAutosave();
    void checkCrashRecovery();
    void resolveAutosaveDir(); // map projectDir -> per-project autosave subdir under autosaveBaseDir
    void saveDebugState() const; // persist breakpoints + watch expressions next to the project
    void loadDebugState();
    // Rebindable global shortcuts (action -> ImGuiKey as int)
    std::unordered_map<std::string, int> keyBindings;
    std::string keyCaptureAction; // non-empty while waiting for the next key press
    ImGuiKey boundKey(const char* action, ImGuiKey def) const;
    void setBoundKey(const char* action, int key);
    void saveKeyBindings() const;
    void loadKeyBindings();
    // Call after a successful save: clears dirty and releases the crash-recovery backup kept since a restore.
    void onProjectSaved();
    void applyTheme(int idx);
};

// Shared UI utilities
void HelpTooltip(const char* text);
// Resize-capable ImGui string InputText (never truncates existing std::string values on keystroke).
bool EditorInputStdString(const char* label, std::string& value, ImGuiInputTextFlags flags = 0);
bool EditorInputStdStringMultiline(const char* label, std::string& value, ImVec2 size = ImVec2(0, 0), ImGuiInputTextFlags flags = 0);
// Consumes an active ViewportPickRequest on viewport left-click: returns true if the click was consumed.
// ToolsAndViewport.cpp implements the mouse test; call before default selection/drag logic.
bool TryConsumeViewportPickRequest(EditorState& st, bool leftClicked, const Vec2& hitWorld);
// Starts a single-point viewport pick (mode 1 = world coords, mode 2 = unit tag).
void StartViewportWorldPick(EditorState& st, const std::string& prompt, std::function<void(const std::string& tag, float x, float y)> onPick);
void StartViewportUnitTagPick(EditorState& st, const std::string& prompt, std::function<void(const std::string& tag, float x, float y)> onPick);
void StartMultiPointDraw(EditorState& st, const std::string& label, std::function<void(const std::vector<Vec2>&)> onDone);
void CancelViewportInteractionModes(EditorState& st);
void DrawIconVisualPicker(EditorState& st, const std::string& oid, const char* widgetId, const char* fieldKey);
bool ContainsCaseInsensitive(std::string_view haystack, std::string_view needle);
// Searchable ImGui combo. Returns true and writes value on selection (caller owns undo commit).
bool DrawRefCombo(EditorState& st, const char* label, std::string& value,
                  const std::vector<std::string>& candidates, float width = 200.0f,
                  const char* noneLabel = "(无 / 清空)");
// Shared smoothstep camera interpolation for cinematic preview (used by viewport & timeline scrub).
bool SampleCinematicCamera(const CinematicTrackDef& track, float timeSec, RtsCamera& outCamera);
// Imports one external glb/gltf/png/bmp/tga/ppm/wav file into the editor libraries.
std::string ImportExternalAsset(EditorState& st, const std::filesystem::path& path, bool recordForPack = true);
void SetupChineseThemeAndFonts(EditorState& st);
void BuildDefaultDockLayout(ImGuiID dockspaceId, ImVec2 size);
RenderSnapshot BuildAuthoringPreviewSnapshot(const MapProject& proj, const BakedObjectDB& baked, AnimState previewAnim, float previewPhase);

// Modular panel renderers
void DrawEditorModals(EditorState& st);
void DrawMainMenuBar(EditorState& st);
void DrawStatusBar(EditorState& st);
void DrawToolsAndSceneWindow(EditorState& st);
void DrawSelectionInspectorWindow(EditorState& st);
void DrawViewportWindow(EditorState& st, float dt);
void DrawObjectEditorWindow(EditorState& st);
void DrawVisualSystemsEditorWindow(EditorState& st);
void DrawAiBehaviorVisualTab(EditorState& st);
void DrawEcaTriggerEditorWindow(EditorState& st);
void DrawStoryUiAndAssetsWindow(EditorState& st);
void DrawHeroRpgInspectorWindow(EditorState& st);
void DrawObjectManagerWindow(EditorState& st);
void DrawDebuggerAndConsoleWindow(EditorState& st);
void HandleGlobalEditorHotkeys(EditorState& st, float dt);

// Count literal string arguments matching an id across all triggers (including nested blocks).
inline int CountTriggerLiteralReferences(const TriggerDocument& doc, std::string_view id) {
    if (id.empty()) return 0;
    int count = 0;
    std::function<void(const ExprNode&)> scanExpr = [&](const ExprNode& expr) {
        if (expr.kind == ExprKind::LiteralString && expr.value == id) ++count;
        for (const auto& arg : expr.args) scanExpr(arg);
    };
    std::function<void(const StmtNode&)> scanStmt = [&](const StmtNode& stmt) {
        for (const auto& arg : stmt.args) scanExpr(arg);
        scanExpr(stmt.condition);
        for (const auto& child : stmt.thenBody) scanStmt(child);
        for (const auto& child : stmt.elseBody) scanStmt(child);
    };
    for (const auto& g : doc.globals) scanExpr(g.initialValue);
    for (const auto& trigger : doc.triggers) {
        for (const auto& ev : trigger.events) for (const auto& arg : ev.args) scanExpr(arg);
        for (const auto& cond : trigger.conditions) scanExpr(cond);
        for (const auto& action : trigger.actions) scanStmt(action);
    }
    return count;
}

} // namespace wce::editor
