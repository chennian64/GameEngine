#pragma once

#include "CoreBase/Math.hpp"
#include "CoreBase/StringId.hpp"
#include "ObjectDB/ObjectTypes.hpp"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace wce {

struct RegionDef {
    std::string id;
    std::string name;
    Rect bounds;
    Color4 color{0.2f, 0.75f, 1.0f, 0.35f};
    // WE region weather effect: -1 = inherit map weather, 0 = clear, 1 = rain, 2 = snow, 3 = fog.
    int32_t weather = -1;
    std::string ambientSound; // optional looping ambience clip triggered on region enter
    // Region acoustic character: 0 = off, 1 = cave, 2 = forest, 3 = hall.
    int32_t reverb = 0;
    // Per-region reverb tuning multipliers; -1 = use the selected preset's default.
    float reverbWet = -1.0f;   // 0..2, scales the wet send
    float reverbDecay = -1.0f; // 0..1.5, scales delay feedback (tail length)
};

struct UnitPlacement {
    std::string protoId;
    int32_t owner = 1;
    float x = 0.0f;
    float y = 0.0f;
    float facing = 0.0f;
    // Instance-level RPG overrides (no need to clone a prototype for every mob/NPC!)
    int32_t startLevel = 1;
    std::string startItemsCsv;
    std::string overrideLootTable;
    float respawnSec = 0.0f;
    std::string dialogueId;
    std::string questGiverId;
    std::vector<Vec2> patrolWaypoints;
    // Instance-level visual / collision overrides (P2-6): 0 / empty = inherit the prototype
    float scale = 0.0f;
    std::string skinModelKind;  // model_kind override ("皮肤")
    std::string teamColorHex;   // "#rrggbb" or "team" (owner team palette)
    float collisionRadius = 0.0f;
    // Full three-axis visual rotation (radians). Facing/yaw stays the gameplay heading.
    float pitch = 0.0f;
    float roll = 0.0f;
    // Instance-level AI script tag (matched by Engine.RegisterAI(tag, fn); empty = inherit prototype)
    std::string aiScript;
    // Author-assigned stable instance tag so triggers/Lua can reference this specific pre-placed unit.
    std::string instanceTag;
    // Instance-level non-guaranteed loot chance multiplier (1 = unchanged).
    float lootChanceMult = 1.0f;
};

struct DoodadPlacement {
    std::string kind; // "tree", "rock", "pillar"
    float x = 0.0f;
    float y = 0.0f;
    float scale = 1.0f;
    float yaw = 0.0f;
    // Per-placement copies of the ObjectDB doodad prototype fields (editable per instance).
    bool blocksPath = true;
    bool walkableTop = false;
    float collisionRadius = 0.32f;
    bool castsShadow = true;
    float pitch = 0.0f; // X-axis tilt (radians)
    float roll = 0.0f;  // Z-axis tilt (radians)
    std::string colorHex;   // Optional per-instance or prototype tint ("#rrggbb"; empty = white)
    float heightOffset = 0.0f; // Z offset above/below terrain surface in metres
    bool alignToSlope = false; // Align pitch/roll partially to terrain normal
    std::string protoId;    // Source doodad prototype id (preserved for tech-tree / tint / re-propagation)
};

struct ItemPlacement {
    std::string protoId; // ObjectDB "item" prototype id
    float x = 0.0f;
    float y = 0.0f;
    std::string instanceTag; // Optional author tag for referencing a ground item drop trigger target
};

struct CameraPreset {
    std::string id;
    std::string name;
    Vec3 target{16.0f, 0.0f, 16.0f};
    float distance = 22.0f;
    float yaw = 0.0f;
    float pitch = 0.85f;
    float transitionSec = 0.6f;
    int32_t hotkeySlot = 0; // 0=none, 1..9=Alt+1..9 in the editor
    float fovDeg = 45.0f;   // vertical field of view applied while the preset is active
    float rollDeg = 0.0f;   // camera roll (Dutch angle), applied around the view axis
    float nearZ = 0.2f;     // near clip plane in world units
    float farZ = 260.0f;    // far clip plane in world units
};

struct TerrainEnvironment {
    float waterLevel = -0.25f;
    bool enableWater = true;
    Vec3 sunDirection{0.45f, 0.85f, 0.35f};
    Color4 sunColor{1.0f, 0.96f, 0.88f, 1.0f};
    Color4 ambientColor{0.38f, 0.44f, 0.54f, 1.0f};
    Color4 skyTopColor{0.14f, 0.28f, 0.55f, 1.0f};
    Color4 skyHorizonColor{0.50f, 0.65f, 0.82f, 1.0f};
    Color4 fogColor{0.34f, 0.46f, 0.58f, 1.0f};
    Color4 waterColor{0.14f, 0.50f, 0.74f, 0.72f};
    float fogDensity = 0.008f;
    float sunIntensity = 1.0f;
    float ambientIntensity = 0.42f;
    float previewTimeOfDay = 10.0f;
    float terrainRoughness = 0.72f;      // 0 = glossy/wet, 1 = dry rough ground
    float terrainNormalStrength = 1.0f;  // 0 = flat lighting, 1 = full HD normal map
    uint8_t previewWeather = 0; // 0=Clear, 1=Rain, 2=Snow, 3=Fog
    uint8_t tileset = 0;       // 0=Lordaeron, 1=Ashenvale, 2=Northrend, 3=Outland (palette grade)
    uint8_t cliffType = 0;     // 0=Rock, 1=Ice, 2=Volcanic, 3=Sandstone (cliff palette grade)
    // Per-tileset custom terrain material pack. Empty = built-in HD palette. Non-empty is a
    // virtual directory under textures/terrain/ inside the .wmap, e.g. "my_pack" containing
    // grass/dirt/stone/snow/autumn_grass/glacial_ice/lava_rock/sand (+ _normal) and optionally
    // cliff/water, letting a map replace albedo *and* normal maps as one pack.
    std::array<std::string, 4> tilesetTextureSets{};
    const std::string& tilesetTextureSet(int index) const {
        static const std::string kEmpty;
        if (index < 0 || index >= 4) return kEmpty;
        return tilesetTextureSets[static_cast<std::size_t>(index)];
    }
};

// Local water / lava body with its own surface elevation (independent of global waterLevel).
struct WaterBodyDef {
    std::string id;
    Rect bounds{0.0f, 0.0f, 0.0f, 0.0f};
    float surfaceLevel = 0.5f;          // world Y of the water/lava surface
    Color4 color{0.14f, 0.50f, 0.74f, 0.72f};
    uint8_t kind = 0;                   // 0 = water, 1 = lava (emissive + damage tag)
    float flowSpeed = 1.0f;
    bool enabled = true;
    bool blocksGroundWhenDeep = true;   // depth > 0.35m blocks ground movers (amphibious/air still pass)
};

// Placed local point light (torch, brazier, crystal, magic beacon).
struct PointLightDef {
    std::string id;
    Vec2 pos{16.0f, 16.0f};
    float heightOffset = 2.5f;          // metres above terrain height
    Color4 color{1.0f, 0.72f, 0.35f, 1.0f};
    float radius = 12.0f;               // metres
    float intensity = 2.5f;
    bool enabled = true;
    bool castsShadow = false;
    float flicker = 0.0f;               // 0 = steady, 0..1 = flame flicker amount
};

// Spatial looping ambience emitter (waterfall roar, forge fire, wind crystal).
struct AmbientEmitterDef {
    std::string id;
    Vec2 pos{16.0f, 16.0f};
    float heightOffset = 1.2f;
    std::string clipId = "amb.wind";    // clip id in AudioEngine (custom imported clips supported)
    float radius = 18.0f;               // attenuation distance in metres
    float volume = 0.8f;
    float pitch = 1.0f;
    bool loop = true;
    bool enabled = true;
};

struct TerrainGridSnapshot {
    std::vector<float> heights;
    std::vector<uint8_t> cliffs;
    std::vector<uint8_t> blocked;
    std::vector<std::array<uint8_t, 8>> splats;
    std::vector<uint8_t> pathing;
    std::vector<uint8_t> blight;
};

struct TerrainTileDelta {
    int32_t index = 0;
    float beforeHeight = 0.0f;
    float afterHeight = 0.0f;
    uint8_t beforeCliff = 0;
    uint8_t afterCliff = 0;
    uint8_t beforeBlocked = 0;
    uint8_t afterBlocked = 0;
    uint8_t beforePathing = 0;
    uint8_t afterPathing = 0;
    uint8_t beforeBlight = 0;
    uint8_t afterBlight = 0;
    std::array<uint8_t, 8> beforeSplat{};
    std::array<uint8_t, 8> afterSplat{};
};

struct TerrainGridDelta {
    int32_t width = 0;
    int32_t height = 0;
    float minWorldX = 0.0f;
    float minWorldY = 0.0f;
    float maxWorldX = 0.0f;
    float maxWorldY = 0.0f;
    bool affectsWalkability = false;
    std::vector<TerrainTileDelta> tiles;
    bool empty() const noexcept { return tiles.empty(); }
};

struct FlowField {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<Vec2> dirs;
    Vec2 sample(float x, float y) const noexcept;
};

// Per-tile pathing type flags (P2-7 pathing-texture layer; replaces the old single blocked bool)
namespace PathingFlags {
constexpr uint8_t None    = 0u;
constexpr uint8_t Ground  = 1u << 0; // ground-walkable terrain
constexpr uint8_t Water   = 1u << 1; // water / amphibious passable terrain
constexpr uint8_t Blocked = 1u << 2; // impassable (kept in sync with blocked_)
constexpr uint8_t Cliff   = 1u << 3; // cliff-blocked (derived, read-only)
constexpr uint8_t NoBuild = 1u << 4; // walkable, but buildings may not be placed here
constexpr uint8_t AirOnly = 1u << 5; // air-only corridor: ground/amphibious pathing is blocked
} // namespace PathingFlags

enum class BrushShape : uint8_t {
    Circle = 0,
    Square = 1,
    Diamond = 2,
};

class TerrainMap {
public:
    static constexpr uint32_t kBinaryMagic = 0x52455457u; // "WTER"
    static constexpr uint32_t kBinaryVersion = 20;
    static constexpr int32_t kMinDimension = 8;
    static constexpr int32_t kMaxDimension = 1024;

    TerrainMap() { resize(32, 32); }

    void resize(int32_t width, int32_t height);
    void resizePreserve(int32_t width, int32_t height);

    int32_t width() const noexcept { return width_; }
    int32_t height() const noexcept { return height_; }
    float tileSize() const noexcept { return tileSize_; }
    float worldWidth() const noexcept { return static_cast<float>(width_) * tileSize_; }
    float worldHeight() const noexcept { return static_cast<float>(height_) * tileSize_; }

    bool inBounds(int32_t tx, int32_t ty) const noexcept {
        return tx >= 0 && ty >= 0 && tx < width_ && ty < height_;
    }

    float heightAtTile(int32_t tx, int32_t ty) const noexcept;
    void setHeightAtTile(int32_t tx, int32_t ty, float h) noexcept;
    float sampleHeight(float wx, float wy) const noexcept;

    uint8_t cliffAt(int32_t tx, int32_t ty) const noexcept;
    void setCliffAt(int32_t tx, int32_t ty, uint8_t level) noexcept;

    // 4-channel splatmap weights: [grass, dirt, stone, snow/water]
    std::array<uint8_t, 8> splatAt(int32_t tx, int32_t ty) const noexcept;
    void setSplatAt(int32_t tx, int32_t ty, std::array<uint8_t, 8> weights) noexcept;

    bool isWalkable(int32_t tx, int32_t ty) const noexcept;
    void setBlocked(int32_t tx, int32_t ty, bool blocked) noexcept;
    bool isWorldWalkable(float wx, float wy) const noexcept;

    // P2-7 pathing texture types (ground / water / blocked / cliff)
    uint8_t pathingAt(int32_t tx, int32_t ty) const noexcept;
    uint8_t pathingAtWorld(float wx, float wy) const noexcept;
    void setPathingAt(int32_t tx, int32_t ty, uint8_t flags) noexcept;
    void applyPathingBrush(float wx, float wy, float radius, uint8_t flags, bool set = true);
    const std::vector<uint8_t>& pathing() const noexcept { return pathing_; }

    // Blight (腐蚀地表) layer: 0 = healthy, 1 = blighted.
    bool blightAt(int32_t tx, int32_t ty) const noexcept;
    void setBlightAt(int32_t tx, int32_t ty, bool blighted) noexcept;
    void applyBlightBrush(float wx, float wy, float radius, bool blighted);
    const std::vector<uint8_t>& blight() const noexcept { return blight_; }
    void clearBlight() noexcept { blight_.assign(blight_.size(), 0); }

    // Terrain editor brushes & procedural tools
    // Editor-only: shape used by all circular terrain brushes (not serialized, not used by the sim).
    void setBrushShape(BrushShape shape) noexcept { brushShape_ = shape; }
    BrushShape brushShape() const noexcept { return brushShape_; }
    void applyHeightBrush(float wx, float wy, float radius, float delta);
    void applyHeightBrushEx(float wx, float wy, float radius, float delta, float hardness = 0.35f);
    void applySmoothBrush(float wx, float wy, float radius, float strength = 0.45f);
    void applyFlattenBrush(float wx, float wy, float radius, float targetHeight, float strength = 0.5f);
    void applyNoiseBrush(float wx, float wy, float radius, float amplitude = 0.35f, uint32_t seed = 1337u);
    void applyRampBrush(Vec2 startWorld, Vec2 endWorld, float halfWidth = 1.6f);
    void applyCliffBrush(float wx, float wy, float radius, uint8_t cliffLevel);
    void applyCliffDeltaBrush(float wx, float wy, float radius, int32_t delta);
    void applyBorderWall(int32_t marginTiles = 2, uint8_t cliffLevel = 2, bool blockPath = true);
    void applySplatBrush(float wx, float wy, float radius, int layerIndex, float strength);
    void applyBlockBrush(float wx, float wy, float radius, bool blocked);
    void autoSplatByHeightAndSlope();
    void applyTerrainPreset(int presetId);
    void applyEnvironmentPreset(int presetId);
    void rebuildWalkabilityFromCliffs();

    // Deterministic A* (with dynamic obstacle grid + LOS string-pulling smoothing) & FlowField navigation
    bool isTileWalkableEx(int32_t tx, int32_t ty, const std::vector<uint8_t>* dynamicBlocked = nullptr,
                          MovementType moveType = MovementType::Ground) const noexcept;
    bool isWorldWalkableEx(float wx, float wy, const std::vector<uint8_t>* dynamicBlocked = nullptr,
                           MovementType moveType = MovementType::Ground) const noexcept;
    bool hasLineOfSight(Vec2 a, Vec2 b, const std::vector<uint8_t>* dynamicBlocked = nullptr,
                        MovementType moveType = MovementType::Ground,
                        float endpointDynamicExemptRadius = 0.0f) const noexcept;
    Vec2 findNearestWalkable(Vec2 worldPos, int32_t maxSearchRadius = 8,
                             const std::vector<uint8_t>* dynamicBlocked = nullptr,
                             MovementType moveType = MovementType::Ground) const noexcept;
    std::vector<Vec2> findPath(Vec2 startWorld, Vec2 goalWorld) const;
    std::vector<Vec2> findPathEx(Vec2 startWorld, Vec2 goalWorld,
                                 const std::vector<uint8_t>* dynamicBlocked = nullptr,
                                 bool smooth = true,
                                 MovementType moveType = MovementType::Ground) const;
    FlowField buildFlowField(Vec2 goalWorld,
                             const std::vector<uint8_t>* dynamicBlocked = nullptr,
                             MovementType moveType = MovementType::Ground) const;

    // Authoring map elements
    std::vector<RegionDef>& regions() noexcept { return regions_; }
    const std::vector<RegionDef>& regions() const noexcept { return regions_; }
    const RegionDef* findRegion(std::string_view id) const;

    std::vector<UnitPlacement>& unitPlacements() noexcept { return unitPlacements_; }
    const std::vector<UnitPlacement>& unitPlacements() const noexcept { return unitPlacements_; }

    std::vector<DoodadPlacement>& doodads() noexcept { return doodads_; }
    const std::vector<DoodadPlacement>& doodads() const noexcept { return doodads_; }

    std::vector<ItemPlacement>& items() noexcept { return items_; }
    const std::vector<ItemPlacement>& items() const noexcept { return items_; }

    std::vector<CameraPreset>& cameraPresets() noexcept { return cameraPresets_; }
    const std::vector<CameraPreset>& cameraPresets() const noexcept { return cameraPresets_; }

    TerrainEnvironment& environment() noexcept { return env_; }
    const TerrainEnvironment& environment() const noexcept { return env_; }

    std::vector<WaterBodyDef>& waterBodies() noexcept { return waterBodies_; }
    const std::vector<WaterBodyDef>& waterBodies() const noexcept { return waterBodies_; }
    std::vector<PointLightDef>& pointLights() noexcept { return pointLights_; }
    const std::vector<PointLightDef>& pointLights() const noexcept { return pointLights_; }
    std::vector<AmbientEmitterDef>& ambientEmitters() noexcept { return ambientEmitters_; }
    const std::vector<AmbientEmitterDef>& ambientEmitters() const noexcept { return ambientEmitters_; }
    bool sampleLocalWaterSurface(float wx, float wy, float& outSurface, uint8_t& outKind) const noexcept;
    bool importHeightfield(const std::vector<float>& values, int32_t srcW, int32_t srcH, float minH, float maxH);
    std::vector<float> exportNormalizedHeightfield() const;
    void applyHeightStamp(const std::vector<float>& values, int32_t srcW, int32_t srcH,
                          float centerX, float centerY, float sizeWorld, float strength);

    TerrainGridSnapshot captureGridSnapshot() const { return {heights_, cliffs_, blocked_, splats_, pathing_, blight_}; }
    void restoreGridSnapshot(const TerrainGridSnapshot& snap) {
        if (snap.heights.size() == heights_.size()) heights_ = snap.heights;
        if (snap.cliffs.size() == cliffs_.size()) cliffs_ = snap.cliffs;
        if (snap.blocked.size() == blocked_.size()) blocked_ = snap.blocked;
        if (snap.splats.size() == splats_.size()) splats_ = snap.splats;
        if (snap.pathing.size() == pathing_.size()) pathing_ = snap.pathing;
        if (snap.blight.size() == blight_.size()) blight_ = snap.blight;
        rebuildWalkabilityFromCliffs();
    }

    // Sparse diff between `before` and the current terrain grid for compact undo/redo + partial GPU upload.
    TerrainGridDelta captureGridDelta(const TerrainGridSnapshot& before) const {
        TerrainGridDelta delta;
        delta.width = width_;
        delta.height = height_;
        const std::size_t n = heights_.size();
        if (before.heights.size() != n || before.cliffs.size() != n || before.blocked.size() != n ||
            before.splats.size() != n || before.pathing.size() != n || before.blight.size() != n || width_ <= 0) {
            return delta;
        }
        int32_t minTx = width_, minTy = height_, maxTx = -1, maxTy = -1;
        for (std::size_t i = 0; i < n; ++i) {
            const bool hDiff = (heights_[i] != before.heights[i]);
            const bool cDiff = (cliffs_[i] != before.cliffs[i]);
            const bool bDiff = (blocked_[i] != before.blocked[i]);
            const bool pDiff = (pathing_[i] != before.pathing[i]);
            const bool blDiff = (blight_[i] != before.blight[i]);
            const bool sDiff = (splats_[i] != before.splats[i]);
            if (!hDiff && !cDiff && !bDiff && !pDiff && !blDiff && !sDiff) continue;
            if (cDiff || bDiff || pDiff) delta.affectsWalkability = true;
            const int32_t tx = static_cast<int32_t>(i % static_cast<std::size_t>(width_));
            const int32_t ty = static_cast<int32_t>(i / static_cast<std::size_t>(width_));
            if (tx < minTx) minTx = tx;
            if (tx > maxTx) maxTx = tx;
            if (ty < minTy) minTy = ty;
            if (ty > maxTy) maxTy = ty;
            delta.tiles.push_back({
                static_cast<int32_t>(i),
                before.heights[i], heights_[i],
                before.cliffs[i], cliffs_[i],
                before.blocked[i], blocked_[i],
                before.pathing[i], pathing_[i],
                before.blight[i], blight_[i],
                before.splats[i], splats_[i]
            });
        }
        if (!delta.tiles.empty()) {
            delta.minWorldX = static_cast<float>(minTx) * tileSize_;
            delta.minWorldY = static_cast<float>(minTy) * tileSize_;
            delta.maxWorldX = static_cast<float>(maxTx + 1) * tileSize_;
            delta.maxWorldY = static_cast<float>(maxTy + 1) * tileSize_;
        }
        return delta;
    }

    void applyGridDelta(const TerrainGridDelta& delta, bool forward) {
        if (delta.empty() || delta.width != width_ || delta.height != height_) return;
        const std::size_t n = heights_.size();
        for (const auto& td : delta.tiles) {
            if (td.index < 0) continue;
            const std::size_t i = static_cast<std::size_t>(td.index);
            if (i >= n) continue;
            heights_[i] = forward ? td.afterHeight : td.beforeHeight;
            cliffs_[i]  = forward ? td.afterCliff  : td.beforeCliff;
            blocked_[i] = forward ? td.afterBlocked : td.beforeBlocked;
            pathing_[i] = forward ? td.afterPathing : td.beforePathing;
            blight_[i]  = forward ? td.afterBlight  : td.beforeBlight;
            splats_[i]  = forward ? td.afterSplat   : td.beforeSplat;
        }
        if (delta.affectsWalkability) {
            rebuildWalkabilityFromCliffs();
        }
    }

    const std::vector<float>& heights() const noexcept { return heights_; }
    const std::vector<uint8_t>& cliffs() const noexcept { return cliffs_; }
    const std::vector<uint8_t>& blocked() const noexcept { return blocked_; }
    const std::vector<std::array<uint8_t, 8>>& splats() const noexcept { return splats_; }

    // Binary & JSON serialization
    std::vector<uint8_t> serializeBinary() const;
    bool deserializeBinary(std::span<const uint8_t> data);
    std::string toJson() const;
    bool fromJson(std::string_view jsonText, std::string* outError = nullptr);

private:
    int32_t width_ = 32;
    int32_t height_ = 32;
    float tileSize_ = 1.0f;

    std::vector<float> heights_;
    std::vector<uint8_t> cliffs_;
    std::vector<uint8_t> blocked_;
    std::vector<uint8_t> cliffBlocked_;
    std::vector<uint8_t> pathing_;
    std::vector<uint8_t> blight_;
    std::vector<std::array<uint8_t, 8>> splats_;

    std::vector<RegionDef> regions_;
    std::vector<UnitPlacement> unitPlacements_;
    std::vector<DoodadPlacement> doodads_;
    std::vector<ItemPlacement> items_;
    std::vector<CameraPreset> cameraPresets_;
    TerrainEnvironment env_;
    BrushShape brushShape_ = BrushShape::Circle;
    std::vector<WaterBodyDef> waterBodies_;
    std::vector<PointLightDef> pointLights_;
    std::vector<AmbientEmitterDef> ambientEmitters_;
};

} // namespace wce
