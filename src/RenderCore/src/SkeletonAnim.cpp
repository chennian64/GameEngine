#include "RenderCore/SkeletonAnim.hpp"

#include <algorithm>
#include <cmath>

namespace wce {
namespace {

float EaseOutCubic(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    const float inv = 1.0f - t;
    return 1.0f - inv * inv * inv;
}

float EaseInQuad(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t;
}

float SmoothStep01(float t) noexcept {
    t = std::clamp(t, 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::array<BoneLocalPose, kBoneCount> BlendPose(const std::array<BoneLocalPose, kBoneCount>& a,
                                                const std::array<BoneLocalPose, kBoneCount>& b,
                                                float w) noexcept {
    std::array<BoneLocalPose, kBoneCount> out{};
    for (int i = 0; i < kBoneCount; ++i) {
        out[i].translateOffset = a[i].translateOffset * (1.0f - w) + b[i].translateOffset * w;
        out[i].rotEuler = a[i].rotEuler * (1.0f - w) + b[i].rotEuler * w;
    }
    return out;
}

} // namespace

const std::array<BoneDef, kBoneCount>& SkeletonSystem::HumanoidRig(bool isHero) noexcept {
    static const std::array<BoneDef, kBoneCount> kUnitRig = {{
        {"Pelvis",    -1,             { 0.00f, 0.62f, 0.00f}, { 0.00f,  0.00f, 0.00f}, {0.20f, 0.10f, 0.14f}, 0.80f, false, false},
        {"Spine",     kBonePelvis,    { 0.00f, 0.10f, 0.00f}, { 0.00f,  0.22f, 0.00f}, {0.24f, 0.24f, 0.16f}, 1.00f, false, false},
        {"Head",      kBoneSpine,     { 0.00f, 0.48f, 0.00f}, { 0.00f,  0.15f, 0.00f}, {0.16f, 0.16f, 0.16f}, 1.15f, false, true},
        {"UpperArmL", kBoneSpine,     {-0.30f, 0.40f, 0.00f}, { 0.00f, -0.14f, 0.00f}, {0.08f, 0.16f, 0.08f}, 0.92f, false, false},
        {"ForearmL",  kBoneUpperArmL, { 0.00f,-0.28f, 0.00f}, { 0.00f, -0.13f, 0.04f}, {0.07f, 0.15f, 0.11f}, 0.85f, false, true},
        {"UpperArmR", kBoneSpine,     { 0.30f, 0.40f, 0.00f}, { 0.00f, -0.14f, 0.00f}, {0.08f, 0.16f, 0.08f}, 0.92f, false, false},
        {"ForearmR",  kBoneUpperArmR, { 0.00f,-0.28f, 0.00f}, { 0.00f, -0.13f, 0.02f}, {0.07f, 0.14f, 0.07f}, 0.85f, false, false},
        {"Weapon",    kBoneForearmR,  { 0.00f,-0.24f, 0.06f}, { 0.00f,  0.00f, 0.34f}, {0.04f, 0.06f, 0.38f}, 1.35f, true,  false},
        {"ThighL",    kBonePelvis,    {-0.12f,-0.06f, 0.00f}, { 0.00f, -0.16f, 0.00f}, {0.09f, 0.17f, 0.09f}, 0.72f, false, false},
        {"ShinL",     kBoneThighL,    { 0.00f,-0.32f, 0.00f}, { 0.00f, -0.14f, 0.02f}, {0.08f, 0.15f, 0.10f}, 0.58f, false, false},
        {"ThighR",    kBonePelvis,    { 0.12f,-0.06f, 0.00f}, { 0.00f, -0.16f, 0.00f}, {0.09f, 0.17f, 0.09f}, 0.72f, false, false},
        {"ShinR",     kBoneThighR,    { 0.00f,-0.32f, 0.00f}, { 0.00f, -0.14f, 0.02f}, {0.08f, 0.15f, 0.10f}, 0.58f, false, false}
    }};

    static const std::array<BoneDef, kBoneCount> kHeroRig = {{
        {"Pelvis",    -1,             { 0.00f, 0.70f, 0.00f}, { 0.00f,  0.00f, 0.00f}, {0.24f, 0.11f, 0.16f}, 0.85f, false, false},
        {"Spine",     kBonePelvis,    { 0.00f, 0.11f, 0.00f}, { 0.00f,  0.26f, 0.00f}, {0.30f, 0.28f, 0.19f}, 1.00f, false, false},
        {"Head",      kBoneSpine,     { 0.00f, 0.56f, 0.00f}, { 0.00f,  0.17f, 0.00f}, {0.18f, 0.19f, 0.18f}, 1.20f, false, true},
        {"UpperArmL", kBoneSpine,     {-0.38f, 0.46f, 0.00f}, { 0.00f, -0.16f, 0.00f}, {0.12f, 0.18f, 0.11f}, 1.05f, false, true},
        {"ForearmL",  kBoneUpperArmL, { 0.00f,-0.32f, 0.00f}, {-0.04f, -0.14f, 0.08f}, {0.14f, 0.20f, 0.18f}, 0.95f, false, true},
        {"UpperArmR", kBoneSpine,     { 0.38f, 0.46f, 0.00f}, { 0.00f, -0.16f, 0.00f}, {0.12f, 0.18f, 0.11f}, 1.05f, false, true},
        {"ForearmR",  kBoneUpperArmR, { 0.00f,-0.32f, 0.00f}, { 0.00f, -0.15f, 0.03f}, {0.09f, 0.16f, 0.09f}, 0.90f, false, false},
        {"Weapon",    kBoneForearmR,  { 0.00f,-0.28f, 0.08f}, { 0.00f,  0.02f, 0.52f}, {0.06f, 0.08f, 0.58f}, 1.40f, true,  false},
        {"ThighL",    kBonePelvis,    {-0.14f,-0.07f, 0.00f}, { 0.00f, -0.18f, 0.00f}, {0.10f, 0.19f, 0.10f}, 0.78f, false, false},
        {"ShinL",     kBoneThighL,    { 0.00f,-0.36f, 0.00f}, { 0.00f, -0.16f, 0.03f}, {0.09f, 0.17f, 0.11f}, 0.65f, false, false},
        {"ThighR",    kBonePelvis,    { 0.14f,-0.07f, 0.00f}, { 0.00f, -0.18f, 0.00f}, {0.10f, 0.19f, 0.10f}, 0.78f, false, false},
        {"ShinR",     kBoneThighR,    { 0.00f,-0.36f, 0.00f}, { 0.00f, -0.16f, 0.03f}, {0.09f, 0.17f, 0.11f}, 0.65f, false, false}
    }};

    return isHero ? kHeroRig : kUnitRig;
}

namespace {
std::array<BoneLocalPose, kBoneCount> BuildHumanoidLocalPose(AnimState anim, float phase, bool isHero) {
    std::array<BoneLocalPose, kBoneCount> pose{};

    switch (anim) {
        case AnimState::Idle: {
            float breath = std::sin(phase * 1.4f);
            pose[kBonePelvis].translateOffset.y = breath * 0.02f;
            pose[kBoneSpine].rotEuler.x = breath * 0.04f;
            pose[kBoneHead].rotEuler.y = std::sin(phase * 0.6f) * 0.12f;
            pose[kBoneUpperArmL].rotEuler = {0.08f + breath * 0.05f, 0.0f, -0.12f};
            pose[kBoneForearmL].rotEuler.x = -0.35f;
            pose[kBoneUpperArmR].rotEuler = {-0.15f - breath * 0.05f, 0.0f, 0.12f};
            pose[kBoneForearmR].rotEuler.x = -0.45f;
            break;
        }
        case AnimState::Move: {
            float s = std::sin(phase);
            float c = std::cos(phase);
            // Hip bounce & stride twist
            pose[kBonePelvis].translateOffset.y = std::abs(s) * 0.09f;
            pose[kBonePelvis].rotEuler.y = s * 0.14f;
            pose[kBoneSpine].rotEuler = {0.14f, -s * 0.16f, 0.0f};
            // Bipedal legs with realistic knee flexion
            pose[kBoneThighL].rotEuler.x = s * 0.72f;
            pose[kBoneShinL].rotEuler.x = std::max(0.0f, -c) * 0.85f;
            pose[kBoneThighR].rotEuler.x = -s * 0.72f;
            pose[kBoneShinR].rotEuler.x = std::max(0.0f, c) * 0.85f;
            // Counter-swinging arms
            pose[kBoneUpperArmL].rotEuler = {-s * 0.65f, 0.0f, -0.10f};
            pose[kBoneForearmL].rotEuler.x = -0.45f - std::max(0.0f, s) * 0.35f;
            pose[kBoneUpperArmR].rotEuler = {s * 0.65f - 0.15f, 0.0f, 0.10f};
            pose[kBoneForearmR].rotEuler.x = -0.50f - std::max(0.0f, -s) * 0.35f;
            break;
        }
        case AnimState::Jump: {
            const float t = std::clamp(phase, 0.0f, 1.0f);
            const float crouch = (t < 0.3f) ? (1.0f - t / 0.3f) : 0.0f;
            pose[kBonePelvis].translateOffset.y = -0.10f * crouch + 0.03f * (1.0f - crouch);
            pose[kBoneSpine].rotEuler.x = 0.12f * crouch - 0.05f;
            pose[kBoneThighL].rotEuler.x = -0.85f * crouch - 0.75f * (1.0f - crouch);
            pose[kBoneShinL].rotEuler.x = 1.05f * crouch + 0.8f * (1.0f - crouch);
            pose[kBoneThighR].rotEuler.x = -0.75f * crouch - 0.3f * (1.0f - crouch);
            pose[kBoneShinR].rotEuler.x = 0.95f * crouch + 0.4f * (1.0f - crouch);
            pose[kBoneUpperArmL].rotEuler = {-0.7f - 1.4f * (1.0f - crouch), 0.0f, -0.25f};
            pose[kBoneUpperArmR].rotEuler = {-0.7f - 1.3f * (1.0f - crouch), 0.0f, 0.25f};
            pose[kBoneForearmL].rotEuler.x = -0.5f;
            pose[kBoneForearmR].rotEuler.x = -0.45f;
            break;
        }
        case AnimState::Fall: {
            float s = std::sin(phase * 4.2f);
            pose[kBonePelvis].translateOffset.y = 0.04f + s * 0.015f;
            pose[kBoneSpine].rotEuler.x = -0.08f;
            pose[kBoneThighL].rotEuler.x = -0.68f + s * 0.08f;
            pose[kBoneShinL].rotEuler.x = 0.78f;
            pose[kBoneThighR].rotEuler.x = -0.32f - s * 0.08f;
            pose[kBoneShinR].rotEuler.x = 0.85f;
            pose[kBoneUpperArmL].rotEuler = {-1.35f + s * 0.1f, 0.0f, -0.42f};
            pose[kBoneUpperArmR].rotEuler = {-1.3f - s * 0.1f, 0.0f, 0.42f};
            pose[kBoneForearmL].rotEuler.x = -0.5f;
            pose[kBoneForearmR].rotEuler.x = -0.55f;
            break;
        }
        case AnimState::Land: {
            const float t = std::clamp(phase, 0.0f, 1.0f);
            const float absorb = (t < 0.35f) ? (t / 0.35f) : (1.0f - (t - 0.35f) / 0.65f);
            pose[kBonePelvis].translateOffset.y = -0.15f * absorb;
            pose[kBoneSpine].rotEuler.x = 0.30f * absorb;
            pose[kBoneThighL].rotEuler.x = -0.95f * absorb;
            pose[kBoneShinL].rotEuler.x = 1.25f * absorb;
            pose[kBoneThighR].rotEuler.x = -0.9f * absorb;
            pose[kBoneShinR].rotEuler.x = 1.2f * absorb;
            pose[kBoneUpperArmL].rotEuler = {-0.9f * absorb, 0.0f, -0.35f * absorb};
            pose[kBoneUpperArmR].rotEuler = {-0.85f * absorb, 0.0f, 0.35f * absorb};
            break;
        }
        case AnimState::Strafe_L:
        case AnimState::Strafe_R: {
            const float side = (anim == AnimState::Strafe_L) ? 1.0f : -1.0f; // +X for left (A), -X for right (D)
            const float s = std::sin(phase);
            const float c = std::cos(phase);
            pose[kBonePelvis].translateOffset = {side * c * 0.05f, std::abs(s) * 0.04f, 0.0f};
            pose[kBonePelvis].rotEuler.z = side * 0.07f * c;
            pose[kBoneSpine].rotEuler = {0.08f, side * 0.10f, -side * 0.05f};
            pose[kBoneThighL].rotEuler = {-0.12f + side * s * 0.25f, 0.0f, side * (0.26f * std::max(0.0f, side * c) + 0.05f)};
            pose[kBoneThighR].rotEuler = {-0.10f - side * s * 0.25f, 0.0f, side * (-0.26f * std::max(0.0f, -side * c) - 0.05f)};
            pose[kBoneShinL].rotEuler.x = 0.2f + 0.35f * std::max(0.0f, -c);
            pose[kBoneShinR].rotEuler.x = 0.2f + 0.35f * std::max(0.0f, c);
            pose[kBoneUpperArmL].rotEuler = {-0.7f, 0.0f, -0.2f};
            pose[kBoneUpperArmR].rotEuler = {-0.65f, 0.0f, 0.2f};
            pose[kBoneForearmL].rotEuler.x = -0.6f;
            pose[kBoneForearmR].rotEuler.x = -0.5f;
            break;
        }
        case AnimState::Backpedal: {
            const float s = std::sin(phase);
            const float c = std::cos(phase);
            pose[kBonePelvis].translateOffset.y = -0.02f + std::abs(s) * 0.04f;
            pose[kBoneSpine].rotEuler.x = -0.10f;
            pose[kBoneThighL].rotEuler.x = s * 0.40f + 0.05f;
            pose[kBoneThighR].rotEuler.x = -s * 0.40f + 0.05f;
            pose[kBoneShinL].rotEuler.x = 0.2f + std::max(0.0f, c) * 0.45f;
            pose[kBoneShinR].rotEuler.x = 0.2f + std::max(0.0f, -c) * 0.45f;
            pose[kBoneUpperArmL].rotEuler = {-0.85f - s * 0.08f, 0.0f, -0.14f};
            pose[kBoneUpperArmR].rotEuler = {-0.78f + s * 0.08f, 0.0f, 0.14f};
            pose[kBoneForearmL].rotEuler.x = -0.85f;
            pose[kBoneForearmR].rotEuler.x = -0.65f;
            break;
        }
        case AnimState::Attack:
        case AnimState::AttackCrit: {
            // `phase` is normalized progress [0..1]: 0-0.20 coil, 0.20-0.35 strike (impact at 0.35),
            // 0.35-1.0 follow-through then recovery. Crits are amplified and lunge further.
            const bool crit = (anim == AnimState::AttackCrit);
            const float t = std::clamp(phase, 0.0f, 1.0f);
            constexpr float kCoilPeak = 0.20f;
            constexpr float kImpact = 0.35f;

            std::array<BoneLocalPose, kBoneCount> rest{};
            std::array<BoneLocalPose, kBoneCount> coil{};
            std::array<BoneLocalPose, kBoneCount> strike{};

            coil[kBonePelvis].translateOffset = {0.0f, -0.03f, -0.05f};
            coil[kBonePelvis].rotEuler = {0.0f, -0.16f, 0.0f};
            coil[kBoneSpine].rotEuler = {-0.12f, -0.55f, 0.0f};
            coil[kBoneHead].rotEuler = {0.04f, 0.32f, 0.0f};
            coil[kBoneUpperArmR].rotEuler = {-1.85f, 0.16f, 0.30f};
            coil[kBoneForearmR].rotEuler = {-0.85f, 0.0f, 0.0f};
            coil[kBoneWeapon].rotEuler = {0.45f, 0.0f, 0.0f};
            coil[kBoneUpperArmL].rotEuler = {0.42f, 0.0f, -0.35f};
            coil[kBoneForearmL].rotEuler = {-0.70f, 0.0f, 0.0f};
            coil[kBoneThighL].rotEuler = {-0.28f, 0.0f, 0.0f};
            coil[kBoneThighR].rotEuler = {0.32f, 0.0f, 0.0f};
            coil[kBoneShinL].rotEuler = {0.12f, 0.0f, 0.0f};
            coil[kBoneShinR].rotEuler = {0.22f, 0.0f, 0.0f};

            strike[kBonePelvis].translateOffset = {0.0f, -0.05f, 0.16f};
            strike[kBonePelvis].rotEuler = {0.0f, 0.18f, 0.0f};
            strike[kBoneSpine].rotEuler = {0.38f, 0.45f, 0.0f};
            strike[kBoneHead].rotEuler = {0.04f, -0.20f, 0.0f};
            strike[kBoneUpperArmR].rotEuler = {1.05f, -0.10f, 0.15f};
            strike[kBoneForearmR].rotEuler = {-0.10f, 0.0f, 0.0f};
            strike[kBoneWeapon].rotEuler = {-0.10f, 0.0f, 0.0f};
            strike[kBoneUpperArmL].rotEuler = {-0.35f, 0.0f, -0.25f};
            strike[kBoneForearmL].rotEuler = {-0.35f, 0.0f, 0.0f};
            strike[kBoneThighL].rotEuler = {0.35f, 0.0f, 0.0f};
            strike[kBoneThighR].rotEuler = {-0.40f, 0.0f, 0.0f};
            strike[kBoneShinL].rotEuler = {0.05f, 0.0f, 0.0f};
            strike[kBoneShinR].rotEuler = {0.30f, 0.0f, 0.0f};

            if (crit) {
                for (int i = 0; i < kBoneCount; ++i) {
                    coil[i].rotEuler = coil[i].rotEuler * 1.18f;
                    strike[i].rotEuler = strike[i].rotEuler * 1.22f;
                }
                strike[kBonePelvis].translateOffset = {0.0f, 0.02f, 0.24f}; // deeper lunge
            }

            if (t < kCoilPeak) {
                pose = BlendPose(rest, coil, EaseOutCubic(t / kCoilPeak));
            } else if (t < kImpact) {
                pose = BlendPose(coil, strike, EaseInQuad((t - kCoilPeak) / (kImpact - kCoilPeak)));
            } else {
                std::array<BoneLocalPose, kBoneCount> follow = strike;
                for (int i = 0; i < kBoneCount; ++i) follow[i].rotEuler = strike[i].rotEuler * 1.10f;
                follow[kBonePelvis].translateOffset = strike[kBonePelvis].translateOffset * 1.05f;
                const float u = (t - kImpact) / std::max(1e-4f, 1.0f - kImpact);
                constexpr float kFollowEnd = 0.18f;
                if (u < kFollowEnd) {
                    pose = BlendPose(strike, follow, EaseOutCubic(u / kFollowEnd));
                } else {
                    pose = BlendPose(follow, rest, SmoothStep01((u - kFollowEnd) / (1.0f - kFollowEnd)));
                }
            }
            break;
        }
        case AnimState::Cast: {
            float pulse = std::sin(phase * 4.0f) * 0.15f;
            pose[kBonePelvis].translateOffset.y = 0.06f;
            pose[kBoneSpine].rotEuler.x = -0.22f;
            pose[kBoneHead].rotEuler.x = -0.25f;
            pose[kBoneUpperArmL].rotEuler = {-2.15f + pulse, 0.0f, -0.35f};
            pose[kBoneForearmL].rotEuler.x = -0.40f;
            pose[kBoneUpperArmR].rotEuler = {-2.15f - pulse, 0.0f, 0.35f};
            pose[kBoneForearmR].rotEuler.x = -0.40f;
            break;
        }
        case AnimState::Dead: {
            pose[kBonePelvis].translateOffset.y = -0.45f;
            pose[kBonePelvis].rotEuler.x = 1.48f;
            break;
        }
    }

    return pose;
}
} // namespace

namespace {

void ApplyFallbackMountedPose(std::array<BoneLocalPose, kBoneCount>& pose,
                              const std::array<BoneDef, kBoneCount>& rig,
                              bool overrideArms) noexcept {
    // Drop pelvis onto saddle (Y = 0 in rider local space) and lock legs in straddle pose.
    pose[kBonePelvis].translateOffset.y = -rig[kBonePelvis].bindPivot.y + 0.08f;
    pose[kBonePelvis].translateOffset.z = -0.04f;
    pose[kBonePelvis].rotEuler = {0.05f, 0.0f, 0.0f};
    pose[kBoneThighL].rotEuler = {-0.76f, 0.0f, -0.46f};
    pose[kBoneThighR].rotEuler = {-0.76f, 0.0f, +0.46f};
    pose[kBoneShinL].rotEuler  = {+0.92f, 0.0f, +0.32f};
    pose[kBoneShinR].rotEuler  = {+0.92f, 0.0f, -0.32f};
    if (overrideArms) {
        pose[kBoneSpine].rotEuler = {0.10f, 0.0f, 0.0f};
        pose[kBoneUpperArmL].rotEuler = {-0.50f, 0.0f, -0.10f};
        pose[kBoneForearmL].rotEuler  = {-0.62f, 0.0f, 0.0f};
        pose[kBoneUpperArmR].rotEuler = {-0.50f, 0.0f, +0.10f};
        pose[kBoneForearmR].rotEuler  = {-0.62f, 0.0f, 0.0f};
    }
}

void FinalizeHumanoidSkeleton(const Mat4& rootWorld,
                              const std::array<BoneDef, kBoneCount>& rig,
                              const std::array<BoneLocalPose, kBoneCount>& pose,
                              bool clampFeetToGround,
                              EvaluatedSkeleton& out) noexcept {
    std::array<Mat4, kBoneCount> localJoints{};
    for (int i = 0; i < kBoneCount; ++i) {
        const auto& b = rig[i];
        const auto& lp = pose[i];
        Mat4 parentM = (b.parent < 0) ? Mat4::identity() : localJoints[b.parent];
        Mat4 local = Mat4::translate(b.bindPivot + lp.translateOffset) *
                     Mat4::rotateZ(lp.rotEuler.z) *
                     Mat4::rotateY(lp.rotEuler.y) *
                     Mat4::rotateX(lp.rotEuler.x);
        localJoints[i] = parentM * local;
    }

    float liftY = 0.0f;
    if (clampFeetToGround) {
        for (int shinIdx : {kBoneShinL, kBoneShinR}) {
            const auto& sb = rig[shinIdx];
            const Mat4& jm = localJoints[shinIdx];
            const float footLocalY = sb.meshOffset.y - sb.meshHalfExt.y;
            const float footLocalZ = sb.meshOffset.z;
            const float worldFootY = jm.m[5] * footLocalY + jm.m[9] * footLocalZ + jm.m[13];
            if (worldFootY < 0.0f) liftY = std::max(liftY, -worldFootY);
        }
    }

    const Mat4 liftedRoot = (liftY > 1e-4f) ? (rootWorld * Mat4::translate({0.0f, liftY, 0.0f})) : rootWorld;
    for (int i = 0; i < kBoneCount; ++i) {
        const auto& b = rig[i];
        out.jointWorld[i] = liftedRoot * localJoints[i];
        out.segmentWorld[i] = out.jointWorld[i] * Mat4::translate(b.meshOffset) * Mat4::scale(b.meshHalfExt * 2.0f);
    }
}

} // namespace

EvaluatedSkeleton SkeletonSystem::EvaluateHumanoid(const Mat4& rootWorld,
                                                   AnimState anim,
                                                   float phase,
                                                   bool isHero,
                                                   bool mounted) noexcept {
    const auto& rig = HumanoidRig(isHero);
    auto pose = BuildHumanoidLocalPose(mounted && anim != AnimState::Dead ? AnimState::Idle : anim, phase, isHero);
    const bool applyMount = mounted && anim != AnimState::Dead;
    if (applyMount) {
        ApplyFallbackMountedPose(pose, rig, true);
    }
    EvaluatedSkeleton out;
    FinalizeHumanoidSkeleton(rootWorld, rig, pose, !applyMount && anim != AnimState::Dead, out);
    return out;
}

EvaluatedSkeleton SkeletonSystem::EvaluateHumanoidSplit(const Mat4& rootWorld,
                                                        AnimState lowerFromAnim, float lowerFromPhase,
                                                        AnimState lowerAnim, float lowerPhase, float lowerBlendAlpha,
                                                        AnimState upperAnim, float upperPhase, float upperBlend,
                                                        bool isHero,
                                                        bool mounted) noexcept {
    const auto& rig = HumanoidRig(isHero);
    auto pose = BuildHumanoidLocalPose(mounted && lowerAnim != AnimState::Dead ? AnimState::Idle : lowerAnim, lowerPhase, isHero);
    const float lw = std::clamp(lowerBlendAlpha, 0.0f, 1.0f);
    if (!mounted && lw < 0.999f && lowerFromAnim != lowerAnim) {
        pose = BlendPose(BuildHumanoidLocalPose(lowerFromAnim, lowerFromPhase, isHero), pose, lw);
    }
    const float uw = std::clamp(upperBlend, 0.0f, 1.0f);
    if (uw > 0.001f && upperAnim != lowerAnim) {
        const auto up = BuildHumanoidLocalPose(upperAnim, upperPhase, isHero);
        auto blendOne = [](const BoneLocalPose& a, const BoneLocalPose& b, float w) noexcept {
            BoneLocalPose out;
            out.translateOffset = a.translateOffset * (1.0f - w) + b.translateOffset * w;
            out.rotEuler = a.rotEuler * (1.0f - w) + b.rotEuler * w;
            return out;
        };
        // Spine subtree + arms/weapon blend with uw; Pelvis keeps 30% torso lean without disrupting leg stride.
        const int upperBones[] = {kBoneSpine, kBoneHead, kBoneUpperArmL, kBoneForearmL,
                                  kBoneUpperArmR, kBoneForearmR, kBoneWeapon};
        for (int b : upperBones) {
            pose[b] = blendOne(pose[b], up[b], uw);
        }
        pose[kBonePelvis] = blendOne(pose[kBonePelvis], up[kBonePelvis], uw * 0.3f);
    }
    const bool applyMount = mounted && lowerFromAnim != AnimState::Dead && lowerAnim != AnimState::Dead;
    if (applyMount) {
        ApplyFallbackMountedPose(pose, rig, uw <= 0.001f);
    }
    EvaluatedSkeleton out;
    const bool clampFeet = !applyMount && (lowerFromAnim != AnimState::Dead && lowerAnim != AnimState::Dead);
    FinalizeHumanoidSkeleton(rootWorld, rig, pose, clampFeet, out);
    return out;
}

} // namespace wce
