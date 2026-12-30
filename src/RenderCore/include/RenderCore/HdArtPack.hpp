#pragma once

#include "CoreBase/Math.hpp"
#include "CoreBase/Vfs.hpp"
#include "SimCore/RenderSnapshot.hpp"

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace wce {

struct RgbaImage {
    int32_t width = 0;
    int32_t height = 0;
    std::vector<uint8_t> pixels; // RGBA8

    bool valid() const noexcept { return width > 0 && height > 0 && pixels.size() >= static_cast<std::size_t>(width * height * 4); }
};

struct Quat {
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 1.0f;
};

struct SkinnedVertex {
    float px = 0.0f, py = 0.0f, pz = 0.0f;
    float nx = 0.0f, ny = 1.0f, nz = 0.0f;
    float u = 0.0f, v = 0.0f;
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
    float j0 = 0.0f, j1 = 0.0f, j2 = 0.0f, j3 = 0.0f;
    float w0 = 1.0f, w1 = 0.0f, w2 = 0.0f, w3 = 0.0f;
};

struct GlbNode {
    std::string name;
    int32_t parent = -1;
    std::vector<int32_t> children;
    Vec3 restT{0.0f, 0.0f, 0.0f};
    Quat restR{0.0f, 0.0f, 0.0f, 1.0f};
    Vec3 restS{1.0f, 1.0f, 1.0f};
};

struct GlbAnimChannel {
    int32_t targetNode = -1;
    enum class Path : uint8_t { Translation, Rotation, Scale } path = Path::Rotation;
    std::vector<float> times;
    std::vector<float> values; // 3 floats per key (T/S) or 4 floats per key (R)
};

struct GlbAnimClip {
    std::string name;
    float duration = 1.0f;
    std::vector<GlbAnimChannel> channels;
};

// Upper-body overlay layer used by evaluateSkinMatricesSplit and SceneRenderer::drawSkinnedModel.
struct UpperLayerParams {
    bool enabled = false;
    AnimState anim = AnimState::Idle;
    float phaseSec = 0.0f;
    AnimState fromAnim = AnimState::Idle;
    float fromPhaseSec = 0.0f;
    float blendAlpha = 1.0f;  // cross-fade between fromAnim and anim on the upper layer
    float weight = 0.0f;      // overall upper-body influence [0..1]
};

// Seated straddle pose override applied to mounted humanoid riders (pelvis sits on saddle, legs straddle still).
struct MountPoseParams {
    bool enabled = false;
    bool moving = false;
    float gallopPhaseSec = 0.0f;
    bool isWolf = false;
};

struct SkinnedGlbData;

// Animated world transforms (in model-local space) of key attachment sockets + full joint pose for modular armor retargeting.
struct SkeletonSocketCache {
    bool valid = false;
    Mat4 hips = Mat4::identity();
    Mat4 spine = Mat4::identity();
    Mat4 chest = Mat4::identity();
    Mat4 handR = Mat4::identity();
    Mat4 handL = Mat4::identity();
    Mat4 forearmL = Mat4::identity();
    std::array<Mat4, 32> jointWorld{};
    uint32_t jointCount = 0;
    const SkinnedGlbData* sourceModel = nullptr;
};

struct SkinnedGlbData {
    static constexpr int kMaxJoints = 32;

    std::string id;
    std::string virtualPath;
    std::vector<SkinnedVertex> vertices;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> bodyIndices; // Triangles excluding baked class weapon_vertex_ranges (empty = use indices)
    std::string sharedTextureModelId;  // Non-empty on extracted weapon meshes that borrow a class model's PBR textures
    RgbaImage baseColorImage;
    RgbaImage metalRoughImage;
    std::vector<GlbNode> nodes;
    std::vector<int32_t> rootNodes;
    std::vector<int32_t> jointNodes;
    std::vector<Mat4> inverseBindMatrices;
    std::unordered_map<std::string, int32_t> jointIndexByName;
    std::unordered_map<std::string, GlbAnimClip> clips;

    // Cached Y bounds (computed during ParseGlb) so character preview avoids scanning CPU vertices.
    float boundsMinY = 0.0f;
    float boundsMaxY = 1.85f;

    // Lazy O(1) animation caches (mutable so const evaluate methods remain thread-safe after warmup)
    mutable std::vector<uint8_t> cachedUpperBodyMask_;
    mutable std::array<const GlbAnimClip*, 12> clipByState_{};
    mutable bool clipByStateReady_ = false;
    mutable std::array<Mat4, kMaxJoints> staticBindMats_{};
    mutable bool staticBindReady_ = false;
    struct RetargetRemapEntry {
        const SkinnedGlbData* src = nullptr;
        std::size_t srcJointCount = 0;
        std::array<int8_t, kMaxJoints> map{};
    };
    mutable std::array<RetargetRemapEntry, 4> retargetCache_{};
    mutable uint8_t retargetCacheNext_ = 0;

    const GlbAnimClip* findClipFor(AnimState anim) const noexcept;

    // Cached node indices for fast socket attachment, mounted straddle pose & ground-contact foot clamping
    int32_t nodeHips = -1;
    int32_t nodeSpine = -1;
    int32_t nodeChest = -1;
    int32_t nodeHandR = -1;
    int32_t nodeHandL = -1;
    int32_t nodeArmL = -1;
    int32_t nodeArmR = -1;
    int32_t nodeForearmL = -1;
    int32_t nodeForearmR = -1;
    int32_t nodeThighL = -1;
    int32_t nodeThighR = -1;
    int32_t nodeShinL = -1;
    int32_t nodeShinR = -1;
    int32_t nodeFootL = -1;
    int32_t nodeFootR = -1;
    int32_t nodeToeL = -1;
    int32_t nodeToeR = -1;
    int32_t nodeCape1 = -1;
    int32_t nodeCape2 = -1;
    int32_t nodeCape3 = -1;
    float restHipsY = 0.98f;
    float restFootLY = 0.0f;
    float restFootRY = 0.0f;
    float restToeLY = 0.0f;
    float restToeRY = 0.0f;

    // Retargets a modular skinned armor/body mesh onto another character's live animated skeleton pose.
    void computeRetargetedSkinMatrices(const SkeletonSocketCache& heroPose, Mat4 outMats[kMaxJoints]) const;

    // Evaluates skinning matrices (worldNode[joint] * IBM[j]) into outMats[0..kMaxJoints-1]
    void evaluateSkinMatrices(AnimState anim, float phaseSec, Mat4 outMats[kMaxJoints],
                              SkeletonSocketCache* outSockets = nullptr,
                              const MountPoseParams* mountPose = nullptr) const;
    // Duration in seconds of the clip backing `anim` (falls back to "Attack" for AttackCrit); 0 if missing.
    float clipDurationFor(AnimState anim) const;
    // Cross-fade blended skinning evaluation between two animation clips (blendAlpha in [0..1]: 0=from, 1=to)
    void evaluateSkinMatricesBlended(AnimState fromAnim, float fromPhaseSec,
                                     AnimState toAnim, float toPhaseSec,
                                     float blendAlpha, Mat4 outMats[kMaxJoints],
                                     SkeletonSocketCache* outSockets = nullptr,
                                     const MountPoseParams* mountPose = nullptr) const;
    // Layered evaluation: lower body (Hips/legs/Root) plays blended locomotion (`lowerFromAnim`->`lowerAnim`
    // by `lowerBlendAlpha`), while Spine subtree (torso/head/arms/cape) plays `upperAnim` weighted by
    // `upperWeight` in [0..1]. Hips rotation twists partially; Hips/Root translation stays on lower body.
    void evaluateSkinMatricesSplit(AnimState lowerFromAnim, float lowerFromPhaseSec,
                                   AnimState lowerAnim, float lowerPhaseSec, float lowerBlendAlpha,
                                   const UpperLayerParams& upper,
                                   Mat4 outMats[kMaxJoints],
                                   SkeletonSocketCache* outSockets = nullptr,
                                   const MountPoseParams* mountPose = nullptr) const;
};

struct ClassArtEntry {
    std::string classId;
    std::string nameZh;
    std::string heroNameZh;
    std::string modelKind;
    std::string portraitPath;
    std::string emblemPath;
    std::string armorMasteryIcon;
    std::array<std::string, 4> qwerSkillIcons;
    std::array<std::string, 4> qwerAbilityIds;
};

// Loads and caches the WCE HD Art Pack (assets/wce_hd_art.wmap) directly via WmapArchive!
class HdArtPack {
public:
    static bool DecodeImageFromMemory(std::span<const uint8_t> bytes, RgbaImage& outImg);
    static bool ParseGlbFromMemory(std::string_view id, std::string_view virtualPath,
                                   std::span<const uint8_t> bytes, SkinnedGlbData& outModel,
                                   std::string* outError = nullptr);

    bool loadFromWmap(const std::filesystem::path& wmapPath, bool verifyChecksums = true, std::string* outError = nullptr);
    bool isLoaded() const noexcept { return loaded_; }

    const WmapArchive& archive() const noexcept { return archive_; }
    std::optional<std::span<const uint8_t>> getRawFile(std::string_view virtualPath) const;

    const SkinnedGlbData* findModel(std::string_view kind) const;
    const std::unordered_map<std::string, SkinnedGlbData>& models() const noexcept { return models_; }
    const SkinnedGlbData* findExtractedWeapon(std::string_view key) const;
    const std::unordered_map<std::string, SkinnedGlbData>& extractedWeapons() const noexcept { return extractedWeapons_; }
    const SkinnedGlbData* findArmorModel(std::string_view key) const;
    const std::unordered_map<std::string, SkinnedGlbData>& armorModels() const noexcept { return armorModels_; }

    // Terrain textures: "grass", "dirt", "stone", "snow", "cliff", "water"
    // Custom material sets keep their virtual sub-directory: "my_pack/grass".
    const RgbaImage* findTerrainTexture(std::string_view name) const;
    // Terrain tangent-space normal maps: "grass", "dirt", "stone", "snow", "cliff", "water"
    const RgbaImage* findTerrainNormalTexture(std::string_view name) const;
    // Add one terrain texture/normal decoded from memory (used for map-local imported assets).
    bool addTerrainTextureBytes(std::string_view key, std::span<const uint8_t> bytes, bool normal);
    // Merge every textures/terrain/**.png from a map .wmap into the cached terrain maps.
    bool loadTerrainTexturesFromArchive(const WmapArchive& mapArchive);
    bool loadTerrainTexturesFromWmap(const std::filesystem::path& wmapPath, std::string* outError = nullptr);
    // Release CPU-side vertex/index/RGBA buffers & already-parsed archive entries after GPU upload (~500 MB RAM saved).
    void releaseUploadedCpuData();

    // UI portrait / skill / item / class emblem / armor mastery / set icon path resolution
    std::string resolvePortraitPath(std::string_view modelKind) const;
    std::string resolveAbilityIconPath(std::string_view abilityId, std::string_view heroClassId = "") const;
    std::string resolveItemIconPath(std::string_view itemId) const;
    std::string resolveClassEmblemPath(std::string_view heroClassId) const;
    std::string resolveArmorMasteryPath(ArmorClass armorClass) const;
    std::string resolveSetIconPath(std::string_view setId) const;
    std::string resolveTalentIconPath(std::string_view talentId) const;
    std::string resolveVfxSheetPath(std::string_view vfxKind) const;
    const std::unordered_map<std::string, ClassArtEntry>& classArt() const noexcept { return classArt_; }
    const std::unordered_map<std::string, std::string>& modelCategories() const noexcept { return modelCategories_; }
    std::string modelCategory(std::string_view modelKind) const {
        auto it = modelCategories_.find(std::string(modelKind));
        return it != modelCategories_.end() ? it->second : std::string("other");
    }

private:
    void parseClassArtRegistry();
    void extractClassWeaponsAndStripBodies();

    WmapArchive archive_;
    bool loaded_ = false;
    std::unordered_map<std::string, SkinnedGlbData> models_;
    std::unordered_map<std::string, SkinnedGlbData> extractedWeapons_;
    std::unordered_map<std::string, SkinnedGlbData> armorModels_;
    std::unordered_map<std::string, std::string> modelCategories_;
    std::unordered_map<std::string, RgbaImage> terrainTextures_;
    std::unordered_map<std::string, RgbaImage> terrainNormals_;
    std::unordered_map<std::string, ClassArtEntry> classArt_;
    std::unordered_map<std::string, std::string> abilityIconById_;
    std::unordered_map<std::string, std::string> itemIconById_;
};

} // namespace wce
