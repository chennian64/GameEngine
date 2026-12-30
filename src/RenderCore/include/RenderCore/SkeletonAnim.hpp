#pragma once

#include "CoreBase/Math.hpp"
#include "SimCore/RenderSnapshot.hpp"

#include <array>
#include <cstdint>
#include <string_view>

namespace wce {

// 12-Bone Hierarchical Humanoid Skeleton (Forward Kinematics)
enum BoneId : int {
    kBonePelvis = 0,
    kBoneSpine,
    kBoneHead,
    kBoneUpperArmL,
    kBoneForearmL,
    kBoneUpperArmR,
    kBoneForearmR,
    kBoneWeapon,
    kBoneThighL,
    kBoneShinL,
    kBoneThighR,
    kBoneShinR,
    kBoneCount
};

struct BoneDef {
    const char* name = "";
    int parent = -1;
    Vec3 bindPivot;      // Offset from parent joint in local space
    Vec3 meshOffset;     // Center of limb segment relative to joint pivot
    Vec3 meshHalfExt;    // Box half-extents for limb segment
    float tintScale = 1.0f;
    bool isWeapon = false;
    bool isAccent = false;
};

struct BoneLocalPose {
    Vec3 translateOffset{0.0f, 0.0f, 0.0f};
    Vec3 rotEuler{0.0f, 0.0f, 0.0f}; // rx, ry, rz in radians
};

struct EvaluatedSkeleton {
    std::array<Mat4, kBoneCount> jointWorld{};
    std::array<Mat4, kBoneCount> segmentWorld{};
};

class SkeletonSystem {
public:
    static const std::array<BoneDef, kBoneCount>& HumanoidRig(bool isHero) noexcept;

    // Evaluates animation clip (Idle / Move / Attack / Cast / Dead) -> FK world transforms
    static EvaluatedSkeleton EvaluateHumanoid(const Mat4& rootWorld,
                                              AnimState anim,
                                              float phase,
                                              bool isHero,
                                              bool mounted = false) noexcept;
    // Layered 12-bone evaluation: legs/pelvis use `lowerAnim` (and cross-fade `lowerFromAnim` by `lowerBlendAlpha`),
    // upper body (Spine subtree + arms/weapon) uses `upperAnim` when `upperBlend` > 0.
    static EvaluatedSkeleton EvaluateHumanoidSplit(const Mat4& rootWorld,
                                                   AnimState lowerFromAnim, float lowerFromPhase,
                                                   AnimState lowerAnim, float lowerPhase, float lowerBlendAlpha,
                                                   AnimState upperAnim, float upperPhase, float upperBlend,
                                                   bool isHero,
                                                   bool mounted = false) noexcept;
};

} // namespace wce
