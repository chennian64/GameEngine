#pragma once

#include "AssetPacker/Campaign.hpp"
#include "CoreBase/Vfs.hpp"
#include "ObjectDB/ObjectDatabase.hpp"
#include "ScriptRuntime/EcaAst.hpp"
#include "ScriptRuntime/TriggerApiRegistry.hpp"
#include "SimCore/SimWorld.hpp"
#include "SimCore/TerrainMap.hpp"

#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace wce {

enum class ValidationSeverity : uint8_t {
    Info = 0,
    Warning,
    Error
};

struct MapValidationIssue {
    ValidationSeverity severity = ValidationSeverity::Warning;
    std::string category;  // "Map", "Unit", "Doodad", "Region", "ObjectDB", "Trigger", "Lua"
    std::string message;
    std::string targetId;
    int32_t targetIndex = -1;
    Vec2 focusPos{-1.0f, -1.0f};
};

struct ImportedAssetRef {
    std::string virtualPath; // archive path inside .wmap, e.g. "imported/foo.glb"
    std::string hostPath;    // author-side disk path used at pack time
    std::string kind;        // "gltf", "texture", "audio"
};

// Authoring-side player slot (Warcraft-style Player/Force properties).
// `id` is the runtime player index (1..N) used by triggers, units and economy APIs.
struct PlayerSlotDef {
    int32_t id = 1;
    std::string name = "玩家";
    std::string colorHex = "FF3B30";   // RRGGBB
    std::string race = "human";        // human / orc / undead / nightelf / random
    int32_t team = 1;
    bool computer = false;
    bool active = true;
    Vec2 startPos{16.0f, 16.0f};
    int32_t handicapPct = 100;         // 50..100, applied to health/damage at runtime
};

// Hero hall class card (name / role / resource / armor / description / accent color).
// `id` is the HeroClass key ("mage", "warrior", ...); the runtime resolves it to HeroClass.
struct HeroClassCardDef {
    std::string id = "mage";
    std::string modelKind = "mage";
    std::string nameZh = "法师";
    std::string roleTag = "远程法系爆发";
    std::string resourceTag = "法力";
    std::string armorTag = "布甲";
    std::string desc;
    std::string colorHex = "40C7FF"; // RRGGBB accent color
};

// Built-in 9-class card table used when a map authors none.
std::vector<HeroClassCardDef> DefaultHeroClassCards();

struct MapProject {
    std::string name = "Untitled Map";
    std::string author = "WorldEditor";
    std::string description = "自定义类魔兽地图工程";
    uint64_t rngSeed = 0x57434532303236ULL;
    int32_t maxPlayers = 4;
    int32_t teamCount = 2;
    int32_t startingGold = 500;
    int32_t startingLumber = 200;
    std::string victoryCondition = "defeat_boss"; // "defeat_boss", "survive_waves", "destroy_base", "custom"

    // Gameplay rules (WE: Gameplay Constants). Consumed by SimWorld::setMapRules at runtime.
    int32_t heroMaxLevel = 60;
    int32_t openWorldHeroMaxLevel = 40;
    int32_t maxPartyCompanions = 4;
    int32_t creepUpgradeIntervalSec = 90;
    int32_t startingSkillPoints = 1;
    int32_t startingTalentPoints = 2;
    int32_t skillPointsPerLevel = 1;
    int32_t talentPointsPerLevel = 1;
    int32_t talentResetCostGold = 0; // 0 = free respec
    float cameraThirdPersonDistance = 10.5f;
    float cameraPanSpeed = 16.0f;
    bool forceClassHall = true;
    bool allowCheats = true;
    bool enableFogOfWar = true;
    bool showMinimap = true;
    std::string dungeonReviveClass = "paladin";
    MapRules toMapRules() const;

    // Map options (WE: Map Properties / Map Size & Camera Bounds / Loading Screen)
    std::string loadingScreenText = "正在载入战场……";
    std::string loadingScreenImage; // imported-asset virtual path used as the loading backdrop (empty = text only)
    std::string hdArtPackPath;      // empty = default assets/wce_hd_art.wmap, "none" = disable HD pack
    SandboxConfig sandboxConfig;    // Map-level Lua VM memory / instruction / recursion quota
    Rect playableRect{0.0f, 0.0f, 0.0f, 0.0f}; // zero rect = whole terrain
    Rect cameraBounds{0.0f, 0.0f, 0.0f, 0.0f}; // zero rect = playable rect
    float initialTimeOfDay = 10.0f;            // 0..24h applied on map start
    float initialDayLengthSec = 120.0f;        // real seconds per 24h cycle
    bool initialTimePaused = false;            // freeze day/night clock on map start
    int32_t initialWeather = 0;                // 0=clear 1=rain 2=snow 3=fog
    std::vector<PlayerSlotDef> playerSlots;    // empty = generated defaults
    bool hasCustomAlliances = false;           // true = apply `alliances` over team-derived matrix
    AllianceMatrix alliances;

    ObjectDatabase objectDb;
    TriggerApiRegistry apiRegistry;
    TerrainMap terrain;
    TriggerDocument triggers;
    std::string customLua; // Optional extra hand-written Lua appended after ECA triggers
    std::vector<QuestDef> quests;
    std::vector<CinematicTrackDef> cinematics;
    std::vector<CustomUiWidgetDef> customUiWidgets;
    std::vector<NavBridgeLink> navBridges;
    std::vector<DialogueTreeDef> dialogues;
    std::vector<InteractableDef> interactables;
    std::vector<CreepCampDef> creepCamps;
    std::vector<WaveDef> waves;
    std::vector<AiPlayerDef> aiPlayers;
    std::vector<BgmZoneDef> bgmZones;
    std::vector<ImportedAssetRef> importedAssets;
    // Per-theme dungeon definitions (empty = built-in defaults). Edited in the editor's dungeon tab.
    std::vector<DungeonThemeDef> dungeonThemes;
    // Hero hall class cards (empty = built-in defaults). Edited in the editor's players tab.
    std::vector<HeroClassCardDef> heroClassCards;
    // Per-class starting kits (empty = DefaultHeroClassKits()). Edited next to the class cards.
    std::vector<HeroClassKitDef> heroClassKits;
    // Dungeon scaling / difficulty knobs (WE: Gameplay Constants).
    GameBalanceConfig balance;
    // PvP combat balance, optional custom arena layout & reward catalog/milestones (saved in extras.json and packed into .wmap).
    PvpBalanceConfig pvpBalance;
    PvpCustomArenaConfig pvpCustomArena;
    PvpRewardConfig pvpRewards;
    // Persisted visual AI rule blocks (tag -> rows). Regenerates custom.lua blocks deterministically on load.
    struct VisualAiRuleRowDef {
        int32_t condType = 0;
        float condVal = 40.0f;
        int32_t actionType = 0;
        std::string abilityId;
        bool takeOver = false;
    };
    std::vector<std::pair<std::string, std::vector<VisualAiRuleRowDef>>> visualAiRules;
    // Optional per-player disabled proto ids (tech-tree availability: WE Scenario - Techtree Availability).
    std::map<int32_t, std::vector<std::string>> techAvailabilityDisabled;
    std::string minimapImage; // optional imported image virtual path used as custom minimap background
    // Optional campaign definition embedded into this map project (also mirrored to campaign.json and packed into .wmap).
    CampaignDef campaign;
    bool hasCampaign = false;

    bool loadSchemas(const std::filesystem::path& schemaDir, std::string* outError = nullptr);
    bool saveToDirectory(const std::filesystem::path& dir, std::string* outError = nullptr) const;
    bool loadFromDirectory(const std::filesystem::path& dir, const std::filesystem::path& schemaDir, std::string* outError = nullptr);

    // Comprehensive map integrity & dependency check (dangling protoId, OOB objects/regions, broken refs, Lua/ECA errors)
    std::vector<MapValidationIssue> validate() const;

    // Player slots with Warcraft-style corner defaults when the project has none authored yet.
    std::vector<PlayerSlotDef> effectivePlayerSlots() const;
    void ensureDefaultPlayerSlots();
    Rect effectivePlayableRect() const;  // falls back to the whole terrain
    Rect effectiveCameraBounds() const;  // falls back to the playable rect

    // Builds a clean customizable blank map for the New Map Wizard
    static MapProject CreateBlankMap(const std::filesystem::path& schemaDir,
                                     const std::string& mapName,
                                     int32_t width = 32,
                                     int32_t height = 32,
                                     int terrainPreset = 0,
                                     int envPreset = 0,
                                     bool addBorderWall = false);

    // Builds a rich playable Warcraft-style Tower Defense & Hero Arena demo map
    static MapProject CreateDemoTowerDefenseMap(const std::filesystem::path& schemaDir);

    // Builds an epic playable HD Art Showcase Demo featuring all 8 class GLB heroes, 5 HD terrain biomes,
    // animated water, HD doodads, active combat waves, Raid Boss & VFX showcase (for assets/wce_hd_art.wmap!)
    static MapProject CreateHdShowcaseDemoMap(const std::filesystem::path& schemaDir);
};

struct PackReport {
    bool ok = false;
    std::string outputPath;
    std::string compiledLua;
    SourceMap sourceMap;
    std::vector<std::string> warnings;
    std::vector<std::string> errors;
    std::size_t archiveBytes = 0;
};

struct LoadedWmapMetadata {
    std::string name;
    std::string author;
    uint64_t rngSeed = 0;
    std::string generatedLua;
    SourceMap sourceMap;
    std::string loadingScreenText;
    std::string loadingScreenImage;
    std::vector<uint8_t> loadingScreenImageBytes;
    std::string hdArtPackPath;
    SandboxConfig sandboxConfig;
    // Offline minimap preview (RGBA8, square). Omitted if the packer could not build one.
    std::vector<uint8_t> minimapBytes;
    int32_t minimapSize = 0;
    float initialTimeOfDay = 10.0f;
    float initialDayLengthSec = 120.0f;
    bool initialTimePaused = false;
    int32_t initialWeather = 0;
    Rect playableRect{0.0f, 0.0f, 0.0f, 0.0f};
    Rect cameraBounds{0.0f, 0.0f, 0.0f, 0.0f};
    std::vector<PlayerSlotDef> playerSlots;
    bool hasCustomAlliances = false;
    AllianceMatrix alliances;
    std::vector<HeroClassCardDef> heroClassCards;
    MapRules rules;
    int32_t formatVersion = 1;
    std::map<std::string, int32_t> entryVersions;
};

class MapPacker {
public:
    // Compiles Authoring MapProject -> Single verified binary .wmap file
    static PackReport PackToWmap(const MapProject& project, const std::filesystem::path& outWmapPath);

    // Loads & verifies a .wmap archive directly into a headless SimWorld
    static bool LoadWmapIntoSim(const WmapArchive& archive,
                                SimWorld& outSim,
                                LoadedWmapMetadata* outMeta = nullptr,
                                std::string* outError = nullptr,
                                const SandboxConfig& sandboxCfg = {});
    static bool LoadWmapIntoSim(const std::filesystem::path& wmapPath,
                                SimWorld& outSim,
                                LoadedWmapMetadata* outMeta = nullptr,
                                std::string* outError = nullptr,
                                const SandboxConfig& sandboxCfg = {});

    // Extracts the embedded authoring sources (source/*.json) from a .wmap into a project directory.
    // Returns false for legacy archives packed before authoring sources were embedded.
    static bool ExtractWmapSources(const std::filesystem::path& wmapPath,
                                   const std::filesystem::path& destDir,
                                   std::string* outError = nullptr);

    // Compiles and boots MapProject directly in-memory for Play-In-Editor (PIE)
    static bool BootProjectInMemory(const MapProject& project,
                                    SimWorld& outSim,
                                    TranspileResult* outTranspile = nullptr,
                                    std::string* outError = nullptr,
                                    const SandboxConfig& sandboxCfg = {});
};

} // namespace wce
