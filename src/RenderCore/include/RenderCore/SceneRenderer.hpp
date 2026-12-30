#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "CoreBase/Vfs.hpp"
#include "RenderCore/AssetLibrary.hpp"
#include "RenderCore/HdArtPack.hpp"
#include "RenderCore/RenderDevice.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "RenderCore/SpellVfxSystem.hpp"
#include "SimCore/RenderSnapshot.hpp"
#include "SimCore/TerrainMap.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace wce {

using rhi::BufferHandle;
using rhi::IRenderDevice;
using rhi::ProgramHandle;
using rhi::RenderTargetHandle;
using rhi::TextureHandle;

enum class CameraFollowMode : uint8_t {
    FreeRts = 0,
    HeroLock,
    ThirdPersonFollow,
    FirstPerson
};

inline const char* CameraFollowModeNameZh(CameraFollowMode m) noexcept {
    switch (m) {
        case CameraFollowMode::FreeRts:           return "自由RTS";
        case CameraFollowMode::HeroLock:          return "英雄锁定";
        case CameraFollowMode::ThirdPersonFollow: return "第三人称";
        case CameraFollowMode::FirstPerson:       return "第一人称";
    }
    return "自由RTS";
}

struct RtsCamera {
    Vec3 target{16.0f, 0.0f, 16.0f}; // X = worldX, Y = height, Z = worldY
    float distance = 24.0f;
    float pitchRad = 0.88f; // ~50 deg top-down Warcraft angle (or look pitch in FirstPerson: -1.15..+1.15)
    float yawRad = 0.0f;
    float fovRad = 0.78f;   // ~45 deg RTS; widens to ~55 deg Third-Person and ~70 deg First-Person (WoW proportions)
    float rollRad = 0.0f;   // Dutch angle around the view axis
    float nearZ = 0.2f;     // near clip plane (world units)
    float farZ = 420.0f;    // far clip plane (world units)
    float firstPersonEyeHeight = 1.88f;
    float thirdPersonHeightOffset = 1.50f;
    float thirdPersonDistance = 9.5f;
    CameraFollowMode followMode = CameraFollowMode::FreeRts;
    bool orthographicTopDown = false;
    float flySpeed = 16.0f;
    // Playable world bounds in world units (X / Z). Set from the loaded terrain so the camera can
    // roam the whole map and never pans off its edge; defaults preserve the 128x128 legacy frame.
    float worldMinX = 0.0f;
    float worldMinZ = 0.0f;
    float worldMaxX = 128.0f;
    float worldMaxZ = 128.0f;

    // WoW third-person camera feel: spring-arm collision & smart-pivot yaw auto-recenter
    bool autoFollowYaw = true;        // Smoothly recenter yaw behind moving hero when not orbiting
    bool freeOrbitActive = false;     // True while camera was orbited independently via LMB
    bool springArmCollision = true;   // Pull camera in against terrain, cliffs, walls & structures
    float springArmMinDistance = 1.25f;
    float springArmPadding = 0.28f;   // Sphere clearance against terrain & walls (> nearZ)
    float yawRecenterSpeed = 6.5f;    // Exponential recenter rate (1/s) while moving
    float zoomRecoverSpeed = 7.5f;    // Exponential arm recovery rate (1/s) after obstacle clears
    bool hasLastFollowPos = false;
    Vec3 lastFollowPos{0.0f, 0.0f, 0.0f};

    // Lightweight trauma-driven combat Camera Shake (applied in viewMatrix without mutating target/yaw)
    bool enableCameraShake = true;
    float shakeTrauma = 0.0f;         // [0..1], decays exponentially; offset scales quadratically (trauma^2)
    float shakeTimeSec = 0.0f;
    float shakeAmplitude = 0.22f;     // Max translational amplitude at trauma == 1.0 (world units)

    void setWorldBounds(float minX, float minZ, float maxX, float maxZ) noexcept {
        worldMinX = minX;
        worldMinZ = minZ;
        worldMaxX = std::max(minX + 1.0f, maxX);
        worldMaxZ = std::max(minZ + 1.0f, maxZ);
    }

    void resetFollowState() noexcept {
        hasLastFollowPos = false;
        freeOrbitActive = false;
        shakeTrauma = 0.0f;
        if (followMode == CameraFollowMode::ThirdPersonFollow) {
            distance = thirdPersonDistance;
        }
    }

    void addShake(float trauma) noexcept {
        if (!enableCameraShake || trauma <= 0.0f) return;
        shakeTrauma = std::clamp(shakeTrauma + trauma, 0.0f, 1.0f);
    }
    void updateShake(float dt) noexcept;
    Vec3 currentShakeOffset() const noexcept;

    Vec3 eyePosition() const noexcept;
    Vec3 forwardVector() const noexcept;
    Vec3 rightVector() const noexcept;
    Vec2 flatForwardXZ() const noexcept;
    Vec2 flatRightXZ() const noexcept;
    bool isDirectControlMode() const noexcept {
        return followMode == CameraFollowMode::FirstPerson ||
               followMode == CameraFollowMode::ThirdPersonFollow;
    }
    Mat4 viewMatrix() const noexcept;
    Mat4 projMatrix(float aspect) const noexcept;
    void pan(float dx, float dy) noexcept;
    void zoom(float delta) noexcept;
    void orbit(float dYaw, float dPitch) noexcept;
    void setMode(CameraFollowMode mode) noexcept;
    void toggleFirstThirdPerson() noexcept;
    void cycleMode() noexcept;
    void updateFollowHero(Vec3 heroPos, float heroFacing, float dt,
                          bool isMoving = false, bool isUserOrbiting = false) noexcept;
    float computeSpringArmLimit(const TerrainMap& terrain,
                                const RenderSnapshot* snapshot = nullptr) const noexcept;
    void resolveSpringArmCollision(const TerrainMap& terrain,
                                   const RenderSnapshot* snapshot,
                                   float dt) noexcept;
};

struct ActiveFloatingText {
    Vec3 worldPos;
    std::string text;
    Color4 color;
    float age = 0.0f;
    float lifetime = 1.35f;
    bool isCrit = false;
    bool isHeal = false;
    bool isDeflect = false;
    float baseScale = 1.0f;
    float velY = 1.25f;
    float velX = 0.0f;
    float velZ = 0.0f;
    float gravity = 0.0f;
};

struct ActiveEffectRing {
    Vec3 worldPos;
    Color4 color;
    float age = 0.0f;
    float lifetime = 0.75f;
    float maxRadius = 3.5f;
};

struct SceneRenderOptions {
    bool showGrid = true;
    bool showWalkability = false;
    bool showRegions = true;
    bool enableFogOfWar = true;
    bool enableShadows = true;
    bool enableWater = true;
    bool enableSkybox = true;
    bool enablePostProcessing = true;
    float postVignette = 0.42f;
    bool useHdArt = true;
    bool enableHitStop = true;           // Visual-only melee crit/heavy micro-freeze (zero SimCore impact)
    bool enableWeaponSwingArcs = true;   // 3D melee blade crescent slash trails
    bool showColliders = false;
    bool showSkeletonJoints = false;
    bool showMonsterPaths = false;
    bool showBrushPreview = false;
    EntityHandle hideUnitInFirstPerson = kInvalidEntity;
    Vec2 brushWorldPos{0.0f, 0.0f};
    float brushRadius = 2.0f;
    int32_t brushShape = 0; // 0 circle / 1 square / 2 diamond, matches editor brush shape
    int32_t tileset = 0;    // palette grade index (0..3)
    int32_t cliffType = 0;  // cliff palette grade index (0..3)
    float terrainRoughness = 0.72f;     // 0 glossy .. 1 dry
    float terrainNormalStrength = 1.0f; // 0 flat .. 2 exaggerated
    // Per-tileset custom material pack directory under textures/terrain/ (empty = built-in).
    std::array<std::string, 4> tilesetTextureSets{};

    // P0/P2 Editor interactive overlays
    bool showGizmo = false;
    Vec3 gizmoWorldPos{0.0f, 0.0f, 0.0f};
    int32_t gizmoMode = 0; // 0=Translate, 1=Rotate, 2=Scale
    bool showDragRegion = false;
    Rect dragRegionRect{0.0f, 0.0f, 0.0f, 0.0f};
    bool showBuildGhost = false;
    Vec2 buildGhostPos{0.0f, 0.0f};
    bool buildGhostValid = true;

    // Ground AoE ability targeting reticle (e.g. Blizzard / Rain of Fire / Starfall / Pyroblast)
    bool showAbilityReticle = false;
    Vec2 abilityReticlePos{0.0f, 0.0f};
    float abilityReticleRadius = 3.5f;
    Vec2 abilityCasterPos{0.0f, 0.0f};
    float abilityCastRange = 10.0f;
    bool abilityInRange = true;
    Color4 abilityReticleColor{0.35f, 0.85f, 1.0f, 1.0f};

    // Ground click feedback markers (move / attack / cast clicks in 1st & 3rd person)
    struct GroundClickMarkerFx {
        Vec2 pos{0.0f, 0.0f};
        float age = 0.0f;
        float lifetime = 0.55f;
        float radius = 0.95f;
        Color4 color{0.35f, 0.95f, 0.5f, 1.0f};
    };
    std::vector<GroundClickMarkerFx> clickMarkers;
    Color4 hoverHighlightColor{0.45f, 0.85f, 1.0f, 0.82f};

    // P1 Placement ghost, hover highlight, multi-selection rings, ramp & align guides
    bool showPlacementGhost = false;
    Vec2 placementGhostPos{0.0f, 0.0f};
    float placementGhostYaw = 0.0f;
    float placementGhostScale = 1.0f;
    float placementGhostRadius = 0.55f;
    bool placementGhostIsDoodad = false;
    bool placementGhostValid = true;
    std::string placementGhostKind;

    bool showHoverHighlight = false;
    Vec3 hoverWorldPos{0.0f, 0.0f, 0.0f};
    float hoverRadius = 0.7f;
    std::vector<Vec3> multiSelectionHighlights;

    bool showRampPreview = false;
    Vec2 rampStart{0.0f, 0.0f};
    Vec2 rampEnd{0.0f, 0.0f};
    float rampHalfWidth = 1.8f;

    bool showAlignGuides = false;
    Vec2 alignGuidePos{0.0f, 0.0f};

    // Minimap layer toggles
    bool minimapShowUnits = true;
    bool minimapShowRegions = true;
    bool minimapShowCamera = true;
    // Editor-specific visual overrides for terrain.doodads visibility without mutating terrain data.
    std::vector<int32_t> hiddenDoodadIndices;
    bool showPointLights = true;
    bool showWaterBodies = true;
};

struct RenderFrameStats {
    uint32_t drawCalls = 0;
    uint32_t triangles = 0;
    uint32_t skinnedDraws = 0;
    uint32_t culledObjects = 0;
};

struct CharacterPreviewParams {
    std::string modelKind;
    std::string protoId;
    Color4 tint{0.3f, 0.6f, 1.0f, 1.0f};
    AnimState anim = AnimState::Idle;
    float animPhaseSec = 0.0f;
    float yawRad = 0.35f;
    float zoom = 1.0f;
    bool useHdArt = true;
    bool isHero = true;
    uint8_t weaponVisualKind = 0;
    bool hasEquipmentSlots = false;
    WeaponType mainHandWeaponType = WeaponType::None;
    WeaponHandedness mainHandHandedness = WeaponHandedness::None;
    std::string mainHandItemId;
    WeaponType offHandWeaponType = WeaponType::None;
    WeaponHandedness offHandHandedness = WeaponHandedness::None;
    std::string offHandItemId;
    bool weaponsUnsheathed = false;
    bool hasShield = false;
    bool hasWeaponEnchant = false;
    Color4 weaponEnchantGlow{1.0f, 0.55f, 0.18f, 1.0f};
    bool hasOffHandEnchant = false;
    Color4 offHandEnchantGlow{1.0f, 0.55f, 0.18f, 1.0f};
    HeroArmorVisuals armorVisuals;
    bool hideHelm = false;
    // Standalone prop / item / weapon preview (kind: "" = character, "weapon" = single weapon item model, "doodad" = model_kind mesh, "mount" = model).
    std::string previewItemModelKind;
    std::string previewMode; // "" (character default), "doodad" or "weapon_item"
};

struct ArmorAttachmentDescriptor {
    std::string modelKey;
    Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float tintBlend = 0.0f;
    float emissive = 0.0f;
};

enum class WeaponSheathSlot : uint8_t {
    None = 0,
    BackDiagonalBladeDown, // 2H Swords: hilt up over right shoulder, blade down-left
    BackDiagonalHeadUp,    // 2H Axes, 2H Maces, Staves, Polearms: head up over right shoulder
    BackBow,               // Bows / Crossbows / Guns slung diagonally across back
    BackShield,            // Off-hand shields flat on center-back
    HipLeft,               // 1H Main-Hand weapon hanging on left hip (-X)
    HipRight               // 1H Off-Hand weapon hanging on right hip (+X)
};

struct WeaponAttachmentDescriptor {
    std::string modelKey;
    bool isShield = false;
    bool isBow = false;
    bool heldInLeftHand = false;
    WeaponSheathSlot sheathSlot = WeaponSheathSlot::None;
    Mat4 normalizeLocal = Mat4::identity();
    Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float tintBlend = 0.0f;
};

// Pure presentation layer: reads TerrainMap + RenderSnapshot one-way, never mutates SimCore!
class SceneRenderer {
public:
    SceneRenderer();
    ~SceneRenderer();

    // device is owned by the host and must outlive the renderer; it must be init()'d already.
    bool initialize(IRenderDevice* device);
    void shutdown();
    IRenderDevice* device() const noexcept { return dev_; }

    void ensureFramebuffer(int width, int height);
    TextureHandle colorTextureId() const noexcept { return fboColorTex_; }
    TextureHandle minimapTextureId() const noexcept { return minimapTex_; }
    // Optional custom minimap backdrop (128x128 RGBA8). Empty vector restores the terrain-derived base.
    void setCustomMinimapBaseRgba(const std::vector<uint8_t>& rgba, int32_t srcW, int32_t srcH);
    // True when sampling an offscreen colour target in ImGui needs V flipped: OpenGL render targets
    // are bottom-left origin, while D3D11 / D3D12 / Vulkan targets in this RHI are top-left.
    bool uiRtFlipV() const noexcept { return !dev_ || dev_->backend() == rhi::Backend::OpenGL; }
    int viewportWidth() const noexcept { return fbWidth_; }
    int viewportHeight() const noexcept { return fbHeight_; }

    // Upload external glTF ImportedMesh for live 3D rendering
    bool uploadCustomMesh(const std::string& meshId, const ImportedMesh& mesh);
    bool hasCustomMesh(const std::string& meshId) const;

    // Load & upload the full WCE HD Art Pack (assets/wce_hd_art.wmap: 19 skeletal GLBs, HD terrain, VFX & UI icons!)
    bool loadHdArtPack(const std::filesystem::path& wmapPath, std::string* outError = nullptr);
    bool hasHdArtPack() const noexcept { return hdPack_.isLoaded(); }
    const HdArtPack& hdArtPack() const noexcept { return hdPack_; }
    // Resolve the albedo texture used by splat layer 0..7 for a given tileset (0..3).
    // Returns 0 when the HD terrain pack is absent; callers can fall back to flat colors.
    // customSet is a textures/terrain/ sub-directory; non-empty overrides the built-in palette.
    TextureHandle terrainLayerTexture(int layer, int tileset, std::string_view customSet = {});
    TextureHandle terrainLayerNormalTexture(int layer, std::string_view customSet);
    // Feed map-local imported terrain textures (textures/terrain/**.png) into the renderer.
    bool addTerrainTextureOverride(std::string_view key, std::span<const uint8_t> bytes, bool normal);
    bool loadTerrainTexturesFromArchive(const WmapArchive& archive);
    bool loadTerrainTexturesFromWmap(const std::filesystem::path& wmapPath, std::string* outError = nullptr);

    // Lazy GPU texture cache for crisp HD ImGui portraits, class emblems, skill icons & item icons!
    TextureHandle getHdUiTexture(std::string_view virtualPath);
    TextureHandle getHdPortraitTexture(std::string_view modelKind);
    TextureHandle getHdAbilityIconTexture(std::string_view abilityId, std::string_view heroClassId = "");
    TextureHandle getHdItemIconTexture(std::string_view itemId);
    TextureHandle getHdClassEmblemTexture(std::string_view heroClassId);
    TextureHandle getHdArmorMasteryTexture(ArmorClass armorClass);
    TextureHandle getHdSetIconTexture(std::string_view setId);
    TextureHandle getHdTalentIconTexture(std::string_view talentId);
    TextureHandle getHdCommandIconTexture(std::string_view commandName);
    // Upload an arbitrary decoded RGBA image as a UI texture (loading-screen backdrop, previews).
    TextureHandle createUiTexture(const RgbaImage& img);

    // Offscreen 3D rotating hero preview for the WoW-style [C] Character Paperdoll viewer
    void renderCharacterPreview(const CharacterPreviewParams& params, int width, int height);
    TextureHandle characterPreviewTextureId() const noexcept { return charPreviewColorTex_; }

    // Update interactive 128x128 RGBA minimap texture (terrain + water + cliffs + FoW + units + camera)
    void updateMinimap(const TerrainMap& terrain, const RenderSnapshot& snap, const RtsCamera& camera, bool showFog,
                       bool showUnits = true, bool showRegions = true, bool showCameraBox = true);
    RenderFrameStats lastFrameStats() const noexcept { return frameStats_; }

    // Call whenever terrain height/cliff/splat/walkability changes
    void uploadTerrain(const TerrainMap& terrain);
    // Partial chunk-level terrain GPU update for brush strokes (rebuilds only touched 32x32 chunks)
    void uploadTerrainRegion(const TerrainMap& terrain, float minWorldX, float minWorldY, float maxWorldX, float maxWorldY);

    // Advance transient visual effects & ingest new snapshot events
    void consumeVisualEvents(const std::vector<VisualEvent>& events, float frameDt);

    // Render into offscreen FBO (toFbo=true for Editor ImGui pane) or directly to screen (toFbo=false for GameClient)
    void renderScene(const TerrainMap& terrain,
                     const RenderSnapshot& prevSnap,
                     const RenderSnapshot& currSnap,
                     float interpAlpha,
                     const RtsCamera& camera,
                     const std::set<EntityHandle>& selectedUnits,
                     const SceneRenderOptions& opts,
                     bool toFbo = true,
                     int screenW = 1280,
                     int screenH = 720,
                     float frameDt = 1.0f / 60.0f);

    // Raycast from normalized viewport coordinates [0..1]x[0..1] onto terrain plane
    bool screenToWorld(float normX, float normY, const RtsCamera& cam, float aspect, const TerrainMap& terrain, Vec2& outWorld) const;
    // Project 3D world point (wx, height, wy) -> normalized screen [0..1]x[0..1]
    static bool ProjectWorldToScreen(const Mat4& vp, Vec3 worldPos, Vec2& outNorm) noexcept;
    bool worldToScreen(Vec3 worldPos, const RtsCamera& cam, float aspect, Vec2& outNorm) const;

    const std::vector<ActiveFloatingText>& floatingTexts() const noexcept { return floatingTexts_; }
    const SpellVfxSystem& spellVfx() const noexcept { return spellVfx_; }
    SpellVfxSystem& mutableSpellVfx() noexcept { return spellVfx_; }
    // Triggers one-shot VFX into the main scene pass (works even when no combat VisualEvent is firing).
    void playPreviewVfx(std::string_view vfxKind, Vec3 worldPos, DamageSchool school, float radius = 3.0f) {
        spellVfx_.spawn(vfxKind, worldPos, school, radius);
    }
    // Advance scene-only visual effects (preview VFX) without needing a SimWorld snapshot delta.
    void tickEditorEffects(float dt);
    // Returns a short text summary of whether weapon/armor attachment resolved a HD model (for editor badges).
    bool previewHasHdModel(std::string_view modelKind) const;
    // Render a standalone 3D preview (HD skinned model, doodad model, custom glTF mesh or item weapon model)
    // into the offscreen preview framebuffer, readable via characterPreviewTextureId().
    void renderModelPreview(const std::string& modelKind, float yawRad, float pitchRad, float zoom,
                            Color4 tint, int width, int height);
    TextureHandle modelPreviewTextureId() const noexcept { return modelPreviewColorTex_; }
    bool isUnitInHitStop(EntityHandle h) const noexcept;
    float unitHitStopRemainSec(EntityHandle h) const noexcept;

    // Pure-math weapon attachment & WoW sheathing helpers (public for unit testing)
    static bool ResolveWeaponAttachment(std::string_view itemId,
                                        WeaponType weaponType,
                                        WeaponHandedness handedness,
                                        bool isOffHand,
                                        WeaponAttachmentDescriptor& outDesc) noexcept;
    static Mat4 ComputeWeaponWorldMatrix(const Mat4& rootWorld,
                                         const SkeletonSocketCache& sockets,
                                         const WeaponAttachmentDescriptor& desc,
                                         bool unsheathed) noexcept;
    // Modular 3D armor piece resolver (public for unit testing)
    static bool ResolveArmorAttachment(EquipSlot slot,
                                       const ArmorSlotVisual& vis,
                                       ArmorAttachmentDescriptor& outDesc) noexcept;

private:
    struct TerrainChunk {
        BufferHandle vbo = 0;
        BufferHandle ebo = 0;
        BufferHandle lod2Ebo = 0;
        int32_t indexCount = 0;
        int32_t lod2IndexCount = 0;
        Vec3 aabbMin;
        Vec3 aabbMax;
        Vec3 center;
    };

    struct Mesh {
        BufferHandle vbo = 0;
        BufferHandle ebo = 0;
        int32_t indexCount = 0;
        bool valid() const noexcept { return vbo != 0 && ebo != 0; }
    };

    struct GpuSkinnedModel {
        BufferHandle vbo = 0;
        BufferHandle ebo = 0;
        int32_t indexCount = 0;
        BufferHandle bodyEbo = 0;      // Optional EBO with baked class weapon triangles stripped
        int32_t bodyIndexCount = 0;
        TextureHandle baseColorTex = 0;
        TextureHandle metalRoughTex = 0;
        bool ownsTextures = true;
        const SkinnedGlbData* cpu = nullptr;
    };

    struct ActiveVfxSprite {
        std::string vfxKind;
        Vec3 worldPos;
        float radius = 2.8f;
        Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
        float age = 0.0f;
        float lifetime = 0.72f;
    };

    struct UnitAnimBlendState {
        AnimState currentAnim = AnimState::Idle;
        AnimState prevAnim = AnimState::Idle;
        float prevPhaseSec = 0.0f;
        float blendElapsed = 1.0f;
        float blendDuration = 0.14f;
        uint64_t lastSeenFrame = 0;
        // Upper-body overlay (Attack / AttackCrit / Cast) tracked independently from locomotion.
        AnimState currentUpper = AnimState::Idle;
        AnimState prevUpper = AnimState::Idle;
        float upperPrevPhaseSec = 0.0f;
        float upperBlendElapsed = 1.0f;
        float upperBlendDuration = 0.10f;
        float upperWeight = 0.0f; // smoothed upper overlay weight [0..1]
    };

    struct UnitHitStopState {
        float remainSec = 0.0f;
        float totalSec = 0.055f;
        float jitterAmp = 0.0f;
        float jitterPhase = 0.0f;
        bool hasFrozenPose = false;
        AnimState frozenAnim = AnimState::Attack;
        float frozenPhaseSec = 0.0f;
    };

    void createUnitMeshes();
    void createShadowTarget();
    void ensurePostFramebuffer(int width, int height);
    void ensureCharacterPreviewFramebuffer(int width, int height);
    void uploadFogTexture(const RenderSnapshot& snap);
    TextureHandle uploadRgbaTexture(const RgbaImage& img, rhi::SamplerKind sampler, bool mipmap);
    TextureHandle getVfxSheetTexture(std::string_view vfxKind);
    const GpuSkinnedModel* resolveUnitHdModel(const UnitSnapshot& u) const;
    const GpuSkinnedModel* resolveDoodadHdModel(const DoodadPlacement& d) const;
    const GpuSkinnedModel* resolveInteractableHdModel(const InteractableSnapshot& in) const;
    const GpuSkinnedModel* findWeaponGpuModel(std::string_view key) const;
    void drawMesh(const Mesh& m, const Mat4& model, Color4 color, float emissive = 0.0f);
    void flushEntityInstances(const Mesh& m, const Mat4& vp, std::vector<rhi::EntityInstanceData>& batch);
    void drawShadowCaster(const Mesh& m, const Mat4& model);
    void drawSkinnedModelPrecomputed(const GpuSkinnedModel& gm, const Mat4& model,
                                     const Mat4 joints[SkinnedGlbData::kMaxJoints],
                                     Color4 teamTint, float teamBlend, float emissive,
                                     float hitFlash = 0.0f, float procStrength = 0.0f,
                                     Color4 procColor = {1.0f, 0.85f, 0.3f, 1.0f},
                                     bool stripBakedWeapons = false);
    void drawSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model, AnimState anim, float animPhaseSec,
                          Color4 teamTint, float teamBlend, float emissive,
                          AnimState fromAnim = AnimState::Idle, float fromPhaseSec = 0.0f, float blendAlpha = 1.0f,
                          float hitFlash = 0.0f, const UpperLayerParams* upper = nullptr,
                          float procStrength = 0.0f, Color4 procColor = {1.0f, 0.85f, 0.3f, 1.0f},
                          bool stripBakedWeapons = false, SkeletonSocketCache* outSockets = nullptr,
                          const MountPoseParams* mountPose = nullptr);
    void drawSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model, AnimState anim, float animPhaseSec,
                           AnimState fromAnim = AnimState::Idle, float fromPhaseSec = 0.0f, float blendAlpha = 1.0f,
                           const UpperLayerParams* upper = nullptr,
                           bool stripBakedWeapons = false, SkeletonSocketCache* outSockets = nullptr,
                           const MountPoseParams* mountPose = nullptr);
    void drawSkinnedShadowPrecomputed(const GpuSkinnedModel& gm, const Mat4& model,
                                      const Mat4 joints[SkinnedGlbData::kMaxJoints],
                                      bool stripBakedWeapons = false);
    void drawRigidSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model, Color4 teamTint, float teamBlend,
                               float emissive, float hitFlash = 0.0f,
                               float procStrength = 0.0f, Color4 procColor = {1.0f, 0.85f, 0.3f, 1.0f});
    void drawRigidSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model);
    void evaluateSkinnedSockets(const GpuSkinnedModel& gm, AnimState anim, float animPhaseSec,
                                AnimState fromAnim, float fromPhaseSec, float blendAlpha,
                                const UpperLayerParams* upper, SkeletonSocketCache& outSockets,
                                const MountPoseParams* mountPose = nullptr) const;
    void drawRetargetedSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model, const SkeletonSocketCache& heroPose,
                                    Color4 teamTint, float teamBlend, float emissive,
                                    float hitFlash = 0.0f, float procStrength = 0.0f,
                                    Color4 procColor = {1.0f, 0.85f, 0.3f, 1.0f});
    void drawRetargetedSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model, const SkeletonSocketCache& heroPose);
    void drawModularHeroArmorHd(const Mat4& rootWorld, const SkeletonSocketCache& heroPose,
                                const HeroArmorVisuals& armor, Color4 baseTint, bool hideHelm,
                                float hitFlash, float procStrength, Color4 procColor, bool shadowOnly);
    void drawEquippedWeaponsHd(const Mat4& rootWorld, const SkeletonSocketCache& sockets, bool unsheathed,
                               WeaponType mhType, WeaponHandedness mhHand, std::string_view mhItemId,
                               bool hasMhEnchant, Color4 mhEnchantGlow,
                               WeaponType ohType, WeaponHandedness ohHand, std::string_view ohItemId,
                               bool hasShield, bool hasOhEnchant, Color4 ohEnchantGlow,
                               float hitFlash, float procStrength, Color4 procColor, bool shadowOnly);
    void drawFallbackWeapons(const Mat4& weaponJointWorld, const Mat4& forearmLWorld,
                             const Mat4& spineWorld, const Mat4& pelvisWorld,
                             bool isHero, bool hasEquipmentSlots, uint8_t weaponVisualKind,
                             WeaponType mhType, WeaponHandedness mhHand, bool hasMhEnchant, Color4 mhEnchantGlow,
                             WeaponType ohType, bool hasShield, bool hasOhEnchant, Color4 ohEnchantGlow,
                             bool unsheathed, float hitFlash);
    void drawFxQuad(const Mat4& model, TextureHandle texId, Vec2 uvOff, Vec2 uvScale, Color4 tint,
                    bool repeatWrap = false, float radialFeather = 0.0f, float coreGlowBoost = 0.0f);
    std::vector<rhi::EntityInstanceData> instancedScratch_;
    std::vector<rhi::EntityInstanceData> instancedScratch2_;
    std::vector<uint8_t> minimapTerrainBase_;
    std::vector<uint8_t> minimapCustomBase_;
    std::vector<uint8_t> minimapPx_;
    bool minimapBaseDirty_ = true;
    uint64_t lastMinimapTick_ = UINT64_MAX;
    int32_t lastMinimapCamX_ = -1;
    int32_t lastMinimapCamY_ = -1;
    int32_t lastMinimapHalfBox_ = -1;
    uint8_t lastMinimapFlags_ = 0xFF;
    std::size_t lastMinimapUnitCount_ = 0;
    std::size_t lastMinimapRegionCount_ = 0;
    uint64_t minimapAuthoringFrame_ = 0;

    IRenderDevice* dev_ = nullptr;

    ProgramHandle terrainProg_ = 0;
    ProgramHandle entityProg_ = 0;
    ProgramHandle entityInstancedProg_ = 0;
    ProgramHandle shadowProg_ = 0;
    ProgramHandle skinnedProg_ = 0;
    ProgramHandle skinnedShadowProg_ = 0;
    ProgramHandle fxQuadProg_ = 0;
    ProgramHandle skyProg_ = 0;
    ProgramHandle postProg_ = 0;
    TextureHandle fogTex_ = 0;
    int32_t fogTexW_ = 0;
    int32_t fogTexH_ = 0;
    uint64_t lastFogUploadTick_ = UINT64_MAX;
    uint64_t lastFogUploadRev_ = 0;
    RenderTargetHandle shadowRt_ = 0;
    TextureHandle shadowDepthTex_ = 0;
    TextureHandle minimapTex_ = 0;
    float elapsedTimeSec_ = 0.0f;

    // HD Art Pack GPU resources (loaded from assets/wce_hd_art.wmap)
    HdArtPack hdPack_;
    std::unordered_map<std::string, GpuSkinnedModel> hdModels_;
    std::unordered_map<std::string, GpuSkinnedModel> hdWeaponModels_;
    std::unordered_map<std::string, GpuSkinnedModel> hdArmorModels_;
    std::unordered_map<std::string, TextureHandle, TransparentStringHash, std::equal_to<>> hdUiTextures_;
    std::unordered_map<std::string, TextureHandle, TransparentStringHash, std::equal_to<>> hdVfxTextures_;
    TextureHandle terGrassTex_ = 0;
    TextureHandle terDirtTex_ = 0;
    TextureHandle terStoneTex_ = 0;
    TextureHandle terSnowTex_ = 0;
    TextureHandle terAutumnTex_ = 0;
    TextureHandle terCliffTex_ = 0;
    TextureHandle terCliffIceTex_ = 0;
    TextureHandle terCliffLavaTex_ = 0;
    TextureHandle terCliffSandTex_ = 0;
    TextureHandle terWaterTex_ = 0;
    TextureHandle terGrassNormalTex_ = 0;
    TextureHandle terDirtNormalTex_ = 0;
    TextureHandle terStoneNormalTex_ = 0;
    TextureHandle terSnowNormalTex_ = 0;
    TextureHandle terAutumnNormalTex_ = 0;
    TextureHandle terCliffNormalTex_ = 0;
    TextureHandle terCliffIceNormalTex_ = 0;
    TextureHandle terCliffLavaNormalTex_ = 0;
    TextureHandle terCliffSandNormalTex_ = 0;
    // Lazily uploaded custom terrain material textures keyed by "<set>/<material>[_normal]".
    std::unordered_map<std::string, TextureHandle> customTerrainAlbedoTex_;
    std::unordered_map<std::string, TextureHandle> customTerrainNormalTex_;
    TextureHandle fxSelRingTex_ = 0;
    TextureHandle fxCircleArcaneTex_ = 0;
    TextureHandle fxCircleFelTex_ = 0;
    bool hasHdTerrainTex_ = false;
    bool hasHdTerrainNormal_ = false;
    std::vector<ActiveVfxSprite> activeVfxSprites_;

    RenderTargetHandle fbo_ = 0;
    TextureHandle fboColorTex_ = 0;
    int fbWidth_ = 0;
    int fbHeight_ = 0;
    RenderTargetHandle postFbo_ = 0;
    TextureHandle postColorTex_ = 0;
    int postW_ = 0;
    int postH_ = 0;
    RenderTargetHandle charPreviewFbo_ = 0;
    TextureHandle charPreviewColorTex_ = 0;
    int charPreviewW_ = 0;
    int charPreviewH_ = 0;
    RenderTargetHandle modelPreviewFbo_ = 0;
    TextureHandle modelPreviewColorTex_ = 0;
    int modelPreviewW_ = 0;
    int modelPreviewH_ = 0;
    void ensureModelPreviewFramebuffer(int width, int height);
    void drawPreviewModelContent(const std::string& modelKind, float yawRad, float pitchRad, float zoom,
                                 Color4 tint, float aspect);
    float ComputePointLightBoostAt(const TerrainMap& terrain, float wx, float wy, float wz,
                                   Color4* outLightTint = nullptr) const;
    std::unordered_set<const DoodadPlacement*> hiddenDoodadPtrs_;
    bool vfxTickedExternally_ = false;

    std::vector<TerrainChunk> terrainChunks_;
    int32_t terrainW_ = 0;
    int32_t terrainH_ = 0;
    int32_t terrainChunksX_ = 0;
    int32_t terrainChunksY_ = 0;
    float terrainMinY_ = -8.0f;
    float terrainMaxY_ = 16.0f;
    const GpuSkinnedModel* baseHumanoidArmorModel_ = nullptr;

    // 32x32 chunked spatial index for static terrain doodads (eliminates 4-5x full-array scans per frame).
    struct DoodadSpatialEntry {
        const DoodadPlacement* src = nullptr;
        const GpuSkinnedModel* hdModel = nullptr;
        const Mesh* customMesh = nullptr;
        float y = 0.0f;
        Mat4 worldMat{};
        bool isRock = false;
        bool castsShadow = true;
    };
    struct DoodadSpatialChunk {
        std::vector<DoodadSpatialEntry> entries;
        Vec3 aabbMin{0.0f, 0.0f, 0.0f};
        Vec3 aabbMax{0.0f, 0.0f, 0.0f};
    };
    std::vector<DoodadSpatialChunk> doodadChunks_;
    int32_t doodadChunksX_ = 0;
    int32_t doodadChunksY_ = 0;
    uint64_t doodadSpatialSig_ = 0;
    bool doodadSpatialDirty_ = true;
    void syncDoodadSpatialIndex(const TerrainMap& terrain);

    // 8-bucket quantized idle-phase pose cache per HD doodad model (shared by shadow & main passes).
    static constexpr int32_t kDoodadPhaseBuckets = 8;
    struct DoodadPhasePoseSlot {
        uint64_t frameId = 0;
        std::array<Mat4, SkinnedGlbData::kMaxJoints> joints{};
    };
    struct DoodadModelPhaseCache {
        std::array<DoodadPhasePoseSlot, kDoodadPhaseBuckets> slots{};
    };
    std::unordered_map<const GpuSkinnedModel*, DoodadModelPhaseCache> doodadPoseCache_;
    const Mat4* evaluateDoodadQuantizedPose(const GpuSkinnedModel& gm, float phaseSec);

    struct VisibleHdDoodadDraw {
        const GpuSkinnedModel* gm = nullptr;
        const DoodadSpatialEntry* entry = nullptr;
        float phaseSec = 0.0f;
    };
    std::vector<VisibleHdDoodadDraw> visibleHdDoodadsScratch_;

    struct FrameUnitPose {
        std::array<Mat4, SkinnedGlbData::kMaxJoints> joints{};
        SkeletonSocketCache sockets;
        bool hasJoints = false;
        bool hasSockets = false;
    };
    std::unordered_map<uint64_t, FrameUnitPose> frameUnitPoses_;
    std::unordered_map<uint64_t, const UnitSnapshot*> prevByHandle_;
    Mesh unitBoxMesh_;
    Mesh boneCubeMesh_;
    Mesh towerMesh_;
    Mesh heroMesh_;
    Mesh treeMesh_;
    Mesh rockMesh_;
    Mesh sphereMesh_;
    Mesh bubbleSphereMesh_; // True unit-radius UV sphere for WoW-style ellipsoid shield bubbles
    Mesh ringMesh_;
    Mesh slashArcMesh_;
    Mesh beamCylinderMesh_;
    Mesh lootChestMesh_;
    Mesh gateMesh_;
    Mesh barrelMesh_;
    Mesh sparkMesh_;
    Mesh quadMesh_;
    Mesh uvQuadMesh_;
    Mesh fsQuadMesh_;
    std::unordered_map<std::string, Mesh, TransparentStringHash, std::equal_to<>> customMeshes_;

    std::vector<ActiveFloatingText> floatingTexts_;
    std::unordered_map<uint64_t, UnitAnimBlendState> unitAnimBlends_;
    std::unordered_map<uint64_t, UnitHitStopState> unitHitStops_;
    uint64_t renderFrameCounter_ = 0;
    SpellVfxSystem spellVfx_;
    RenderFrameStats frameStats_;
    uint64_t lastEventTick_ = UINT64_MAX;
    Vec3 frameCamEye_{0.0f, 12.0f, 12.0f};
    bool initialized_ = false;
};

} // namespace wce
