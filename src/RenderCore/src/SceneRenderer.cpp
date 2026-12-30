#include "RenderCore/SceneRenderer.hpp"
#include "CoreBase/Logger.hpp"
#include "RenderCore/RenderUniforms.hpp"
#include "RenderCore/SkeletonAnim.hpp"
#include "SimCore/CollisionSystem.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <unordered_map>

namespace wce {

namespace {

using namespace rhi;

inline Vec4f V4(float x, float y, float z, float w) { return Vec4f{x, y, z, w}; }
inline Vec4f V4(Color4 c, float w = 1.0f) { return Vec4f{c.r, c.g, c.b, w}; }

constexpr float kCamPi    = 3.14159265358979323846f;
constexpr float kCamTwoPi = 6.28318530717958647692f;

inline float WrapAngleRad(float a) noexcept {
    a = std::fmod(a + kCamPi, kCamTwoPi);
    if (a < 0.0f) a += kCamTwoPi;
    return a - kCamPi;
}

inline bool IsSolidCameraObstacleDoodad(std::string_view kind, float& outHeightFactor) noexcept {
    if (kind.empty()) return false;
    if (kind == "cliff_wall" || kind == "ruins_wall" || kind == "pillar" ||
        kind == "stone_arch" || kind == "ancient_obelisk" || kind == "rock_spire" ||
        kind == "ice_spire_cluster" || kind == "crystal_cluster_large" ||
        kind == "giant_redwood") {
        outHeightFactor = 4.2f;
        return true;
    }
    if (kind == "boulder_cluster" || kind == "rock") {
        outHeightFactor = 2.6f;
        return true;
    }
    if (kind.find("wall") != std::string_view::npos ||
        kind.find("pillar") != std::string_view::npos ||
        kind.find("cliff") != std::string_view::npos ||
        kind.find("arch") != std::string_view::npos ||
        kind.find("obelisk") != std::string_view::npos ||
        kind.find("spire") != std::string_view::npos) {
        outHeightFactor = 3.8f;
        return true;
    }
    return false;
}

} // namespace

// ---- RtsCamera (RTS / HeroLock / Third-Person / First-Person) ----
Vec3 RtsCamera::eyePosition() const noexcept {
    if (followMode == CameraFollowMode::FirstPerson) {
        return {target.x, target.y + firstPersonEyeHeight, target.z};
    }
    Vec3 pivot = target;
    if (followMode == CameraFollowMode::ThirdPersonFollow) {
        pivot.y += thirdPersonHeightOffset;
    }
    float horiz = distance * std::cos(pitchRad);
    float dy = distance * std::sin(pitchRad);
    float dx = horiz * std::sin(yawRad);
    float dz = horiz * std::cos(yawRad);
    return {pivot.x + dx, pivot.y + dy, pivot.z + dz};
}

Vec3 RtsCamera::forwardVector() const noexcept {
    if (followMode == CameraFollowMode::FirstPerson) {
        float cp = std::cos(pitchRad);
        return Vec3{-std::sin(yawRad) * cp, -std::sin(pitchRad), -std::cos(yawRad) * cp}.normalized();
    }
    Vec3 pivot = target;
    if (followMode == CameraFollowMode::ThirdPersonFollow) {
        pivot.y += thirdPersonHeightOffset;
    }
    return (pivot - eyePosition()).normalized();
}

Vec3 RtsCamera::rightVector() const noexcept {
    return Vec3::cross(forwardVector(), {0.0f, 1.0f, 0.0f}).normalized();
}

Vec2 RtsCamera::flatForwardXZ() const noexcept {
    return Vec2{-std::sin(yawRad), -std::cos(yawRad)};
}

Vec2 RtsCamera::flatRightXZ() const noexcept {
    return Vec2{std::cos(yawRad), -std::sin(yawRad)};
}

void RtsCamera::updateShake(float dt) noexcept {
    const float safeDt = std::clamp(dt, 0.0f, 0.1f);
    if (!enableCameraShake || shakeTrauma <= 0.0f) {
        shakeTrauma = 0.0f;
        return;
    }
    shakeTimeSec += safeDt;
    // Crisp exponential decay (~0.32s recovery feel)
    shakeTrauma = std::max(0.0f, shakeTrauma - safeDt * 2.4f);
    if (shakeTrauma < 0.002f) shakeTrauma = 0.0f;
}

Vec3 RtsCamera::currentShakeOffset() const noexcept {
    if (!enableCameraShake || shakeTrauma <= 0.002f) return {0.0f, 0.0f, 0.0f};
    const float mag = shakeTrauma * shakeTrauma * shakeAmplitude;
    const float t = shakeTimeSec;
    const float nx = std::sin(t * 47.0f) * 0.65f + std::cos(t * 73.0f) * 0.35f;
    const float ny = std::cos(t * 53.0f) * 0.65f + std::sin(t * 89.0f) * 0.35f;
    const float nz = std::sin(t * 61.0f + 1.1f) * 0.55f + std::cos(t * 41.0f) * 0.45f;
    return {nx * mag, ny * mag * 0.85f, nz * mag};
}

Mat4 RtsCamera::viewMatrix() const noexcept {
    Vec3 shake = currentShakeOffset();
    Vec3 eye = eyePosition();
    Mat4 view;
    if (followMode == CameraFollowMode::FirstPerson) {
        // First-person feels crisper with subtle angular recoil + damped head translation
        eye = eye + shake * 0.45f;
        Vec3 fwd = forwardVector();
        if (enableCameraShake && shakeTrauma > 0.002f) {
            const float angMag = shakeTrauma * shakeTrauma * 0.032f; // up to ~1.8 deg at full trauma
            const float dyaw = (std::sin(shakeTimeSec * 57.0f) * 0.6f + std::cos(shakeTimeSec * 83.0f) * 0.4f) * angMag;
            const float dpitch = (std::cos(shakeTimeSec * 63.0f) * 0.6f + std::sin(shakeTimeSec * 97.0f) * 0.4f) * angMag;
            const float cy = yawRad + dyaw;
            const float cpPitch = std::clamp(pitchRad + dpitch, -1.20f, 1.20f);
            const float cosP = std::cos(cpPitch);
            fwd = Vec3{-std::sin(cy) * cosP, -std::sin(cpPitch), -std::cos(cy) * cosP}.normalized();
        }
        view = Mat4::lookAt(eye, eye + fwd, {0.0f, 1.0f, 0.0f});
    } else {
        eye = eye + shake;
        Vec3 pivot = target + shake * 0.35f;
        if (followMode == CameraFollowMode::ThirdPersonFollow) {
            pivot.y += thirdPersonHeightOffset;
        }
        view = Mat4::lookAt(eye, pivot, {0.0f, 1.0f, 0.0f});
    }
    if (std::fabs(rollRad) > 1e-5f) view = view * Mat4::rotateZ(rollRad);
    return view;
}

Mat4 RtsCamera::projMatrix(float aspect) const noexcept {
    const float zNear = std::clamp(nearZ, 0.05f, 5.0f);
    const float zFar = std::max(zNear + 10.0f, std::clamp(farZ, 50.0f, 2000.0f));
    if (orthographicTopDown) {
        float halfH = std::max(4.0f, distance * 0.52f);
        float halfW = halfH * std::max(0.25f, aspect);
        return Mat4::ortho(-halfW, halfW, -halfH, halfH, zNear, zFar);
    }
    return Mat4::perspective(fovRad, aspect, zNear, zFar);
}

void RtsCamera::pan(float dx, float dy) noexcept {
    float cy = std::cos(yawRad), sy = std::sin(yawRad);
    Vec3 right{cy, 0.0f, -sy};
    Vec3 forward{-sy, 0.0f, -cy};
    target.x = std::clamp(target.x + right.x * dx + forward.x * dy, worldMinX, worldMaxX);
    target.z = std::clamp(target.z + right.z * dx + forward.z * dy, worldMinZ, worldMaxZ);
}

void RtsCamera::zoom(float delta) noexcept {
    if (followMode == CameraFollowMode::FirstPerson) {
        if (delta < 0.0f) {
            // Smooth WoW-style scroll-out from First-Person -> Third-Person!
            followMode = CameraFollowMode::ThirdPersonFollow;
            thirdPersonDistance = 4.5f;
            distance = thirdPersonDistance;
            pitchRad = std::clamp(pitchRad + 0.22f, 0.12f, 1.15f);
            fovRad = 0.96f;
        }
        return;
    }
    if (followMode == CameraFollowMode::ThirdPersonFollow) {
        thirdPersonDistance = std::clamp(thirdPersonDistance - delta * 1.6f, 1.8f, 26.0f);
        if (thirdPersonDistance <= 2.2f && delta > 0.0f) {
            // Smooth WoW-style scroll-in from Third-Person -> First-Person!
            followMode = CameraFollowMode::FirstPerson;
            pitchRad = std::clamp(pitchRad - 0.22f, -0.85f, 0.85f);
            distance = 0.0f;
            fovRad = 1.22f;
        }
        // `distance` is eased toward `thirdPersonDistance` by resolveSpringArmCollision() every frame
        // (and hard-clamped by the spring arm), so the wheel never snaps the arm in or out.
        return;
    }
    // Zoom-out limit scales with the map so large maps can be viewed as a whole battlefield.
    const float mapSpan = std::max(worldMaxX - worldMinX, worldMaxZ - worldMinZ);
    const float maxZoom = std::clamp(mapSpan * 1.55f, 85.0f, 480.0f);
    distance = std::clamp(distance - delta * 2.4f, 6.0f, maxZoom);
}

void RtsCamera::orbit(float dYaw, float dPitch) noexcept {
    yawRad = WrapAngleRad(yawRad + dYaw);
    if (followMode == CameraFollowMode::FirstPerson) {
        pitchRad = std::clamp(pitchRad + dPitch, -1.15f, 1.15f);
    } else if (followMode == CameraFollowMode::ThirdPersonFollow) {
        pitchRad = std::clamp(pitchRad + dPitch, 0.05f, 1.32f);
    } else {
        pitchRad = std::clamp(pitchRad + dPitch, 0.35f, 1.42f);
    }
}

void RtsCamera::setMode(CameraFollowMode mode) noexcept {
    if (followMode == mode) return;
    followMode = mode;
    freeOrbitActive = false;
    hasLastFollowPos = false;
    if (mode == CameraFollowMode::FreeRts) {
        distance = 24.0f;
        pitchRad = 0.88f;
        fovRad = 0.78f;
    } else if (mode == CameraFollowMode::HeroLock) {
        distance = 20.0f;
        pitchRad = 0.82f;
        fovRad = 0.78f;
    } else if (mode == CameraFollowMode::ThirdPersonFollow) {
        thirdPersonDistance = std::clamp(thirdPersonDistance, 4.0f, 18.0f);
        distance = thirdPersonDistance;
        pitchRad = 0.36f;
        fovRad = 0.96f; // ~55 deg vertical (~86 deg horiz 16:9) WoW third-person perspective
    } else if (mode == CameraFollowMode::FirstPerson) {
        distance = 0.0f;
        pitchRad = 0.04f;
        fovRad = 1.22f; // ~70 deg vertical (~102 deg horiz 16:9) WoW first-person perspective
    }
}

void RtsCamera::toggleFirstThirdPerson() noexcept {
    if (followMode == CameraFollowMode::FirstPerson) {
        setMode(CameraFollowMode::ThirdPersonFollow);
    } else {
        setMode(CameraFollowMode::FirstPerson);
    }
}

void RtsCamera::cycleMode() noexcept {
    int next = (static_cast<int>(followMode) + 1) % 4;
    setMode(static_cast<CameraFollowMode>(next));
}

void RtsCamera::updateFollowHero(Vec3 heroPos, float heroFacing, float dt,
                                 bool isMoving, bool isUserOrbiting) noexcept {
    if (followMode == CameraFollowMode::FreeRts) return;
    const float safeDt = std::clamp(dt, 0.0f, 0.1f);
    const float jumpDx = heroPos.x - target.x;
    const float jumpDz = heroPos.z - target.z;
    const bool largeTeleport = (jumpDx * jumpDx + jumpDz * jumpDz > 20.0f * 20.0f);
    if (largeTeleport) {
        target = heroPos;
        lastFollowPos = heroPos;
        hasLastFollowPos = true;
        return;
    }
    if (followMode == CameraFollowMode::FirstPerson) {
        const float blend = 1.0f - std::exp(-24.0f * safeDt);
        target = target * (1.0f - blend) + heroPos * blend;
        lastFollowPos = heroPos;
        hasLastFollowPos = true;
        return;
    }

    // Frame-rate independent exponential smoothing: crisp XZ tracking, slightly gentler Y over terrain bumps/jumps.
    const float xzBlend = 1.0f - std::exp(-18.0f * safeDt);
    const float yBlend  = 1.0f - std::exp(-14.0f * safeDt);
    target.x += (heroPos.x - target.x) * xzBlend;
    target.z += (heroPos.z - target.z) * xzBlend;
    target.y += (heroPos.y - target.y) * yBlend;

    bool movedThisStep = isMoving;
    if (hasLastFollowPos) {
        const float dx = heroPos.x - lastFollowPos.x;
        const float dz = heroPos.z - lastFollowPos.z;
        if (dx * dx + dz * dz > 1e-5f) movedThisStep = true;
    }
    lastFollowPos = heroPos;
    hasLastFollowPos = true;

    if (followMode == CameraFollowMode::ThirdPersonFollow) {
        // When springArmCollision is enabled, resolveSpringArmCollision() owns distance recovery/pull-in.
        if (!springArmCollision) {
            const float distBlend = 1.0f - std::exp(-std::max(1.0f, zoomRecoverSpeed) * safeDt);
            distance += (thirdPersonDistance - distance) * distBlend;
        }
        // Classic WoW Smart-Pivot: when the hero moves and the player is not actively dragging the camera,
        // smoothly swing yaw behind the hero's back (heroFacing + pi -> flatForwardXZ matches hero forward).
        if (autoFollowYaw && movedThisStep && !isUserOrbiting) {
            const float desiredYaw = WrapAngleRad(heroFacing + kCamPi);
            const float deltaYaw = WrapAngleRad(desiredYaw - yawRad);
            if (std::fabs(deltaYaw) < 0.015f) {
                yawRad = desiredYaw;
                freeOrbitActive = false;
            } else {
                const float yawBlend = 1.0f - std::exp(-std::max(0.5f, yawRecenterSpeed) * safeDt);
                yawRad = WrapAngleRad(yawRad + deltaYaw * yawBlend);
                if (std::fabs(WrapAngleRad(desiredYaw - yawRad)) < 0.02f) {
                    freeOrbitActive = false;
                }
            }
        }
    }
}

float RtsCamera::computeSpringArmLimit(const TerrainMap& terrain,
                                       const RenderSnapshot* snapshot) const noexcept {
    const float minDist = std::clamp(springArmMinDistance, 0.5f, 4.0f);
    const float desiredDist = std::clamp(thirdPersonDistance, minDist, 26.0f);
    if (followMode != CameraFollowMode::ThirdPersonFollow || !springArmCollision) {
        return desiredDist;
    }

    const Vec3 pivot{target.x, target.y + thirdPersonHeightOffset, target.z};
    const float cp = std::cos(pitchRad);
    const float sp = std::sin(pitchRad);
    const Vec3 armDir{cp * std::sin(yawRad), sp, cp * std::cos(yawRad)};
    const float pad = std::max(springArmPadding, nearZ + 0.08f);

    float limit = desiredDist;

    // 1. Terrain height & cliff wall sweep (4-point cross probe around the ray + binary search refinement)
    auto terrainFloorAt = [&](float wx, float wz) noexcept -> float {
        float h = terrain.sampleHeight(wx, wz);
        h = std::max(h, terrain.sampleHeight(wx + pad, wz));
        h = std::max(h, terrain.sampleHeight(wx - pad, wz));
        h = std::max(h, terrain.sampleHeight(wx, wz + pad));
        h = std::max(h, terrain.sampleHeight(wx, wz - pad));
        return h;
    };
    auto isTerrainBlocked = [&](float t) noexcept -> bool {
        const Vec3 p = pivot + armDir * t;
        return p.y < terrainFloorAt(p.x, p.z) + pad;
    };

    const float stepSize = 0.22f;
    float prevT = std::min(0.35f, minDist * 0.5f);
    for (float t = prevT + stepSize; t <= limit + 1e-4f; t += stepSize) {
        const float sampleT = std::min(t, limit);
        if (isTerrainBlocked(sampleT)) {
            float lo = prevT;
            float hi = sampleT;
            for (int iter = 0; iter < 6; ++iter) {
                const float mid = 0.5f * (lo + hi);
                if (isTerrainBlocked(mid)) hi = mid;
                else lo = mid;
            }
            limit = std::min(limit, std::max(minDist, lo - pad * 0.25f));
            break;
        }
        prevT = sampleT;
        if (sampleT >= limit) break;
    }

    // 2. Vertical cylinder raycast helper for solid walls, pillars, cliffs, structures & closed gates
    const Vec2 pivotXZ{pivot.x, pivot.z};
    const Vec2 dirXZ{armDir.x, armDir.z};
    const float dirXZLenSq = dirXZ.lengthSq();
    auto clipRayCylinder = [&](Vec2 cPos, float cRadius, float cBaseY, float cTopY) noexcept {
        if (dirXZLenSq < 1e-6f) return;
        const float r = cRadius + pad;
        const Vec2 oc = pivotXZ - cPos;
        const float distSqToCenter = oc.lengthSq();
        // Skip obstacles the pivot is standing inside or too far from the current spring arm
        if (distSqToCenter <= r * r && pivot.y >= cBaseY - pad && pivot.y <= cTopY + pad) return;
        const float maxReach = limit + r;
        if (distSqToCenter > maxReach * maxReach) return;

        const float b = Vec2::dot(oc, dirXZ);
        const float c = distSqToCenter - r * r;
        const float disc = b * b - dirXZLenSq * c;
        if (disc < 0.0f) return;
        const float tEnter = (-b - std::sqrt(disc)) / dirXZLenSq;
        if (tEnter <= 0.05f || tEnter >= limit) return;
        const float hitY = pivot.y + armDir.y * tEnter;
        if (hitY >= cBaseY - pad && hitY <= cTopY + pad) {
            limit = std::min(limit, std::max(minDist, tEnter - 0.05f));
        }
    };

    // 2a. Solid wall/pillar/rock/cliff doodads authored on the terrain
    for (const auto& d : terrain.doodads()) {
        if (!d.blocksPath) continue;
        float hFactor = 0.0f;
        if (!IsSolidCameraObstacleDoodad(d.kind, hFactor)) continue;
        const float sc = std::clamp(d.scale, 0.35f, 4.5f);
        const float baseY = terrain.sampleHeight(d.x, d.y);
        const float rad = std::max(0.45f, d.collisionRadius * std::max(0.6f, sc));
        clipRayCylinder({d.x, d.y}, rad, baseY, baseY + hFactor * sc);
    }

    // 2b. Live structures & intact destructible walls/gates from the current snapshot
    if (snapshot) {
        for (const auto& u : snapshot->units) {
            if (!u.isStructure) continue;
            const float sc = std::clamp(u.scale, 0.4f, 4.0f);
            const float rad = std::max(0.95f, u.radius * std::max(0.8f, sc));
            clipRayCylinder(u.pos, rad, u.height, u.height + 4.4f * sc);
        }
        for (const auto& in : snapshot->interactables) {
            if (in.destroyed) continue;
            const bool isWallOrGate =
                (in.kind == 2) ||
                in.destructibleProtoId.find("wall") != std::string::npos ||
                in.destructibleProtoId.find("gate") != std::string::npos ||
                in.destructibleProtoId.find("barricade") != std::string::npos ||
                in.modelKind.find("wall") != std::string::npos;
            if (!isWallOrGate) continue;
            const float sc = std::clamp(in.scale, 0.4f, 4.0f);
            const float rad = std::max(0.75f, in.radius * 0.85f);
            clipRayCylinder(in.pos, rad, in.height, in.height + 3.6f * sc);
        }
    }

    return std::clamp(limit, minDist, desiredDist);
}

void RtsCamera::resolveSpringArmCollision(const TerrainMap& terrain,
                                          const RenderSnapshot* snapshot,
                                          float dt) noexcept {
    if (followMode != CameraFollowMode::ThirdPersonFollow) return;
    const float minDist = std::clamp(springArmMinDistance, 0.5f, 4.0f);
    const float desiredDist = std::clamp(thirdPersonDistance, minDist, 26.0f);
    const float safeDt = std::clamp(dt, 0.0f, 0.1f);

    if (!springArmCollision) {
        const float blend = 1.0f - std::exp(-std::max(1.0f, zoomRecoverSpeed) * safeDt);
        distance += (desiredDist - distance) * blend;
        return;
    }

    const float allowedDist = computeSpringArmLimit(terrain, snapshot);
    if (allowedDist < distance) {
        // Immediate pull-in on obstacle contact -> zero frames of wall/terrain clipping.
        distance = allowedDist;
    } else {
        // Smooth exponential recovery once the obstacle clears.
        const float targetDist = std::min(desiredDist, allowedDist);
        const float recoverBlend = 1.0f - std::exp(-std::max(1.0f, zoomRecoverSpeed) * safeDt);
        distance += (targetDist - distance) * recoverBlend;
        if (std::fabs(targetDist - distance) < 0.01f) distance = targetDist;
    }
}

// ---- Geometry helpers ----
namespace {

struct SimpleVert {
    float px, py, pz;
    float nx, ny, nz;
};

void AppendBox(std::vector<SimpleVert>& verts, std::vector<uint32_t>& idx,
               Vec3 center, Vec3 halfExt) {
    static constexpr float faces[6][4][3] = {
        {{-1,-1, 1},{ 1,-1, 1},{ 1, 1, 1},{-1, 1, 1}}, // +Z
        {{ 1,-1,-1},{-1,-1,-1},{-1, 1,-1},{ 1, 1,-1}}, // -Z
        {{ 1,-1, 1},{ 1,-1,-1},{ 1, 1,-1},{ 1, 1, 1}}, // +X
        {{-1,-1,-1},{-1,-1, 1},{-1, 1, 1},{-1, 1,-1}}, // -X
        {{-1, 1, 1},{ 1, 1, 1},{ 1, 1,-1},{-1, 1,-1}}, // +Y
        {{-1,-1,-1},{ 1,-1,-1},{ 1,-1, 1},{-1,-1, 1}}  // -Y
    };
    static constexpr float norms[6][3] = {
        {0,0,1},{0,0,-1},{1,0,0},{-1,0,0},{0,1,0},{0,-1,0}
    };
    for (int f = 0; f < 6; ++f) {
        uint32_t base = static_cast<uint32_t>(verts.size());
        for (int c = 0; c < 4; ++c) {
            verts.push_back({
                center.x + faces[f][c][0] * halfExt.x,
                center.y + faces[f][c][1] * halfExt.y,
                center.z + faces[f][c][2] * halfExt.z,
                norms[f][0], norms[f][1], norms[f][2]
            });
        }
        idx.insert(idx.end(), {base, base + 1, base + 2, base, base + 2, base + 3});
    }
}

void AppendCone(std::vector<SimpleVert>& verts, std::vector<uint32_t>& idx,
                Vec3 baseCenter, float radius, float height, int segs = 10) {
    for (int i = 0; i < segs; ++i) {
        float a0 = (2.0f * kPi * i) / segs;
        float a1 = (2.0f * kPi * (i + 1)) / segs;
        Vec3 p0{baseCenter.x + std::cos(a0) * radius, baseCenter.y, baseCenter.z + std::sin(a0) * radius};
        Vec3 p1{baseCenter.x + std::cos(a1) * radius, baseCenter.y, baseCenter.z + std::sin(a1) * radius};
        Vec3 tip{baseCenter.x, baseCenter.y + height, baseCenter.z};
        Vec3 n = Vec3::cross(p1 - p0, tip - p0).normalized();
        uint32_t b = static_cast<uint32_t>(verts.size());
        verts.push_back({p0.x, p0.y, p0.z, n.x, n.y, n.z});
        verts.push_back({p1.x, p1.y, p1.z, n.x, n.y, n.z});
        verts.push_back({tip.x, tip.y, tip.z, n.x, n.y, n.z});
        idx.insert(idx.end(), {b, b + 1, b + 2});
    }
}

} // namespace

SceneRenderer::SceneRenderer() = default;
SceneRenderer::~SceneRenderer() {
    shutdown();
}

bool SceneRenderer::initialize(IRenderDevice* device) {
    if (initialized_) return true;
    if (!device) {
        Logger::Instance().error("RenderCore", "SceneRenderer::initialize: null render device");
        return false;
    }
    dev_ = device;
    terrainProg_ = dev_->program(Program::Terrain);
    entityProg_ = dev_->program(Program::Entity);
    entityInstancedProg_ = dev_->program(Program::EntityInstanced);
    shadowProg_ = dev_->program(Program::Shadow);
    skinnedProg_ = dev_->program(Program::Skinned);
    skinnedShadowProg_ = dev_->program(Program::SkinnedShadow);
    fxQuadProg_ = dev_->program(Program::FxQuad);
    skyProg_ = dev_->program(Program::Sky);
    postProg_ = dev_->program(Program::Post);
    if (!terrainProg_ || !entityProg_ || !entityInstancedProg_ || !shadowProg_ || !skinnedProg_ || !skinnedShadowProg_ ||
        !fxQuadProg_ || !skyProg_ || !postProg_) {
        Logger::Instance().error("RenderCore", "Render device did not provide all core shader programs");
        dev_ = nullptr;
        return false;
    }
    createUnitMeshes();
    createShadowTarget();

    // Fog-of-war lookup texture: 1x1 R8_UNORM white (.r reads 1.0 on every backend; 1/4 upload bandwidth).
    const uint8_t whiteR8 = 255;
    fogTex_ = dev_->createTexture(1, 1, &whiteR8, SamplerKind::LinearClamp, false, rhi::TextureFormat::R8);
    fogTexW_ = 1;
    fogTexH_ = 1;

    std::vector<uint8_t> blankMap(128 * 128 * 4, 30);
    minimapTex_ = dev_->createTexture(128, 128, blankMap.data(), SamplerKind::LinearClamp, false);

    initialized_ = true;
    return true;
}

void SceneRenderer::shutdown() {
    if (!initialized_ || !dev_) return;
    auto delMesh = [&](Mesh& m) {
        if (m.vbo) dev_->destroyVertexBuffer(m.vbo);
        if (m.ebo) dev_->destroyIndexBuffer(m.ebo);
        m = {};
    };
    for (auto& c : terrainChunks_) {
        if (c.vbo) dev_->destroyVertexBuffer(c.vbo);
        if (c.ebo) dev_->destroyIndexBuffer(c.ebo);
        if (c.lod2Ebo) dev_->destroyIndexBuffer(c.lod2Ebo);
    }
    terrainChunks_.clear();
    doodadChunks_.clear();
    doodadChunksX_ = 0;
    doodadChunksY_ = 0;
    doodadSpatialDirty_ = true;
    doodadPoseCache_.clear();
    lastFogUploadRev_ = 0;
    delMesh(unitBoxMesh_);
    delMesh(boneCubeMesh_);
    delMesh(towerMesh_);
    delMesh(heroMesh_);
    delMesh(treeMesh_);
    delMesh(rockMesh_);
    delMesh(sphereMesh_);
    delMesh(bubbleSphereMesh_);
    delMesh(ringMesh_);
    delMesh(slashArcMesh_);
    delMesh(beamCylinderMesh_);
    delMesh(lootChestMesh_);
    delMesh(gateMesh_);
    delMesh(barrelMesh_);
    delMesh(sparkMesh_);
    delMesh(quadMesh_);
    delMesh(uvQuadMesh_);
    delMesh(fsQuadMesh_);
    for (auto& [_, cm] : customMeshes_) delMesh(cm);
    customMeshes_.clear();
    for (auto& [_, gm] : hdArmorModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdArmorModels_.clear();
    for (auto& [_, gm] : hdWeaponModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdWeaponModels_.clear();
    for (auto& [_, gm] : hdModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.bodyEbo) dev_->destroyIndexBuffer(gm.bodyEbo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdModels_.clear();
    for (auto& [_, tid] : hdUiTextures_) if (tid) dev_->destroyTexture(tid);
    hdUiTextures_.clear();
    for (auto& [_, tid] : hdVfxTextures_) if (tid) dev_->destroyTexture(tid);
    hdVfxTextures_.clear();
    TextureHandle hdTexList[] = {terGrassTex_, terDirtTex_, terStoneTex_, terSnowTex_, terCliffTex_, terWaterTex_,
                                 terAutumnTex_, terCliffIceTex_, terCliffLavaTex_, terCliffSandTex_,
                                 terGrassNormalTex_, terDirtNormalTex_, terStoneNormalTex_, terSnowNormalTex_, terCliffNormalTex_,
                                 terAutumnNormalTex_, terCliffIceNormalTex_, terCliffLavaNormalTex_, terCliffSandNormalTex_,
                                 fxSelRingTex_, fxCircleArcaneTex_, fxCircleFelTex_};
    for (TextureHandle t : hdTexList) if (t) dev_->destroyTexture(t);
    terGrassTex_ = terDirtTex_ = terStoneTex_ = terSnowTex_ = terCliffTex_ = terWaterTex_ = 0;
    terAutumnTex_ = terCliffIceTex_ = terCliffLavaTex_ = terCliffSandTex_ = 0;
    terGrassNormalTex_ = terDirtNormalTex_ = terStoneNormalTex_ = terSnowNormalTex_ = terCliffNormalTex_ = 0;
    terAutumnNormalTex_ = terCliffIceNormalTex_ = terCliffLavaNormalTex_ = terCliffSandNormalTex_ = 0;
    fxSelRingTex_ = fxCircleArcaneTex_ = fxCircleFelTex_ = 0;
    for (auto& [_, tid] : customTerrainAlbedoTex_) if (tid) dev_->destroyTexture(tid);
    for (auto& [_, tid] : customTerrainNormalTex_) if (tid) dev_->destroyTexture(tid);
    customTerrainAlbedoTex_.clear();
    customTerrainNormalTex_.clear();
    hasHdTerrainTex_ = false;
    hasHdTerrainNormal_ = false;
    // Programs are owned by the device.
    terrainProg_ = entityProg_ = entityInstancedProg_ = shadowProg_ = skinnedProg_ = skinnedShadowProg_ = fxQuadProg_ = 0;
    skyProg_ = postProg_ = 0;
    instancedScratch_.clear();
    instancedScratch2_.clear();
    if (fbo_) dev_->destroyRenderTarget(fbo_);
    if (postFbo_) dev_->destroyRenderTarget(postFbo_);
    if (charPreviewFbo_) dev_->destroyRenderTarget(charPreviewFbo_);
    if (modelPreviewFbo_) dev_->destroyRenderTarget(modelPreviewFbo_);
    if (shadowRt_) dev_->destroyShadowTarget(shadowRt_);
    if (fogTex_) dev_->destroyTexture(fogTex_);
    if (minimapTex_) dev_->destroyTexture(minimapTex_);
    fbo_ = postFbo_ = charPreviewFbo_ = shadowRt_ = modelPreviewFbo_ = 0;
    fboColorTex_ = postColorTex_ = charPreviewColorTex_ = shadowDepthTex_ = modelPreviewColorTex_ = 0;
    fogTex_ = minimapTex_ = 0;
    fogTexW_ = fogTexH_ = 0;
    postW_ = postH_ = 0;
    charPreviewW_ = charPreviewH_ = modelPreviewW_ = modelPreviewH_ = 0;
    dev_ = nullptr;
    initialized_ = false;
}

void SceneRenderer::createShadowTarget() {
    shadowRt_ = dev_->createShadowTarget(1024);
    shadowDepthTex_ = dev_->shadowTargetTexture(shadowRt_);
    if (!shadowRt_) {
        Logger::Instance().warn("RenderCore", "Shadow render target unavailable; shadows will render without depth");
    }
}

bool SceneRenderer::uploadCustomMesh(const std::string& meshId, const ImportedMesh& mesh) {
    if (!initialized_ || mesh.vertices.empty() || mesh.indices.empty()) return false;
    std::vector<SimpleVert> v;
    v.reserve(mesh.vertices.size());
    for (const auto& iv : mesh.vertices) {
        v.push_back({iv.pos.x, iv.pos.y, iv.pos.z, iv.normal.x, iv.normal.y, iv.normal.z});
    }
    Mesh m;
    m.indexCount = static_cast<int32_t>(mesh.indices.size());
    m.vbo = dev_->createVertexBuffer(VertexFormat::Simple, v.data(), v.size() * sizeof(SimpleVert));
    m.ebo = dev_->createIndexBuffer(mesh.indices.data(), mesh.indices.size() * sizeof(uint32_t));
    // Re-importing the same mesh id must release the previous GPU buffers, not overwrite them.
    if (auto it = customMeshes_.find(meshId); it != customMeshes_.end()) {
        if (it->second.vbo) dev_->destroyVertexBuffer(it->second.vbo);
        if (it->second.ebo) dev_->destroyIndexBuffer(it->second.ebo);
    }
    customMeshes_[meshId] = m;
    return true;
}

bool SceneRenderer::hasCustomMesh(const std::string& meshId) const {
    return customMeshes_.contains(meshId);
}

TextureHandle SceneRenderer::createUiTexture(const RgbaImage& img) {
    return uploadRgbaTexture(img, SamplerKind::LinearClamp, false);
}

TextureHandle SceneRenderer::uploadRgbaTexture(const RgbaImage& img, SamplerKind sampler, bool mipmap) {
    if (!initialized_ || !img.valid()) return 0;
    return dev_->createTexture(img.width, img.height, img.pixels.data(), sampler, mipmap);
}

bool SceneRenderer::loadHdArtPack(const std::filesystem::path& wmapPath, std::string* outError) {
    if (!initialized_) return false;

    // Clean any previously uploaded HD pack resources
    for (auto& [_, gm] : hdArmorModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdArmorModels_.clear();
    for (auto& [_, gm] : hdWeaponModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdWeaponModels_.clear();
    for (auto& [_, gm] : hdModels_) {
        if (gm.vbo) dev_->destroyVertexBuffer(gm.vbo);
        if (gm.ebo) dev_->destroyIndexBuffer(gm.ebo);
        if (gm.bodyEbo) dev_->destroyIndexBuffer(gm.bodyEbo);
        if (gm.ownsTextures) {
            if (gm.baseColorTex) dev_->destroyTexture(gm.baseColorTex);
            if (gm.metalRoughTex) dev_->destroyTexture(gm.metalRoughTex);
        }
    }
    hdModels_.clear();
    for (auto& [_, tid] : hdUiTextures_) if (tid) dev_->destroyTexture(tid);
    hdUiTextures_.clear();
    for (auto& [_, tid] : hdVfxTextures_) if (tid) dev_->destroyTexture(tid);
    hdVfxTextures_.clear();

    // Terrain / decal textures are owned by the pack too: dropping them prevents leaking 22 GPU
    // textures on every reload.
    TextureHandle oldHdTexList[] = {terGrassTex_, terDirtTex_, terStoneTex_, terSnowTex_, terCliffTex_, terWaterTex_,
                                    terAutumnTex_, terCliffIceTex_, terCliffLavaTex_, terCliffSandTex_,
                                    terGrassNormalTex_, terDirtNormalTex_, terStoneNormalTex_, terSnowNormalTex_, terCliffNormalTex_,
                                    terAutumnNormalTex_, terCliffIceNormalTex_, terCliffLavaNormalTex_, terCliffSandNormalTex_,
                                    fxSelRingTex_, fxCircleArcaneTex_, fxCircleFelTex_};
    for (TextureHandle t : oldHdTexList) if (t) dev_->destroyTexture(t);
    terGrassTex_ = terDirtTex_ = terStoneTex_ = terSnowTex_ = terCliffTex_ = terWaterTex_ = 0;
    terAutumnTex_ = terCliffIceTex_ = terCliffLavaTex_ = terCliffSandTex_ = 0;
    terGrassNormalTex_ = terDirtNormalTex_ = terStoneNormalTex_ = terSnowNormalTex_ = terCliffNormalTex_ = 0;
    terAutumnNormalTex_ = terCliffIceNormalTex_ = terCliffLavaNormalTex_ = terCliffSandNormalTex_ = 0;
    fxSelRingTex_ = fxCircleArcaneTex_ = fxCircleFelTex_ = 0;
    for (auto& [_, tid] : customTerrainAlbedoTex_) if (tid) dev_->destroyTexture(tid);
    for (auto& [_, tid] : customTerrainNormalTex_) if (tid) dev_->destroyTexture(tid);
    customTerrainAlbedoTex_.clear();
    customTerrainNormalTex_.clear();
    hasHdTerrainTex_ = false;
    hasHdTerrainNormal_ = false;

    // Local built-in art pack: skip per-entry + whole-archive SHA-256 rehash of ~400 MB on every startup.
    if (!hdPack_.loadFromWmap(wmapPath, false, outError)) {
        return false;
    }

    // Batch all GPU VBO/IBO/texture uploads into a single command list submit on D3D12/Vulkan!
    dev_->beginResourceUploadBatch();

    // 1. Upload all skinned GLB models + embedded PBR textures (plus weapon-stripped body EBOs)
    for (const auto& [kind, mdl] : hdPack_.models()) {
        if (mdl.vertices.empty() || mdl.indices.empty()) continue;
        GpuSkinnedModel gm;
        gm.cpu = &mdl;
        gm.indexCount = static_cast<int32_t>(mdl.indices.size());
        gm.vbo = dev_->createVertexBuffer(VertexFormat::Skinned, mdl.vertices.data(),
                                          mdl.vertices.size() * sizeof(SkinnedVertex));
        gm.ebo = dev_->createIndexBuffer(mdl.indices.data(), mdl.indices.size() * sizeof(uint32_t));
        if (!mdl.bodyIndices.empty()) {
            gm.bodyIndexCount = static_cast<int32_t>(mdl.bodyIndices.size());
            gm.bodyEbo = dev_->createIndexBuffer(mdl.bodyIndices.data(), mdl.bodyIndices.size() * sizeof(uint32_t));
        }
        if (mdl.baseColorImage.valid()) gm.baseColorTex = uploadRgbaTexture(mdl.baseColorImage, SamplerKind::LinearClamp, true);
        if (mdl.metalRoughImage.valid()) gm.metalRoughTex = uploadRgbaTexture(mdl.metalRoughImage, SamplerKind::LinearClamp, true);
        gm.ownsTextures = true;
        hdModels_[kind] = gm;
    }

    // 1b. Upload extracted PBR class weapon & shield meshes (borrowing their source class model's GPU textures)
    for (const auto& [key, mdl] : hdPack_.extractedWeapons()) {
        if (mdl.vertices.empty() || mdl.indices.empty()) continue;
        GpuSkinnedModel gm;
        gm.cpu = &mdl;
        gm.indexCount = static_cast<int32_t>(mdl.indices.size());
        gm.vbo = dev_->createVertexBuffer(VertexFormat::Skinned, mdl.vertices.data(),
                                          mdl.vertices.size() * sizeof(SkinnedVertex));
        gm.ebo = dev_->createIndexBuffer(mdl.indices.data(), mdl.indices.size() * sizeof(uint32_t));
        if (!mdl.sharedTextureModelId.empty()) {
            if (auto itSrc = hdModels_.find(mdl.sharedTextureModelId); itSrc != hdModels_.end()) {
                gm.baseColorTex = itSrc->second.baseColorTex;
                gm.metalRoughTex = itSrc->second.metalRoughTex;
                gm.ownsTextures = false;
            }
        }
        hdWeaponModels_[key] = gm;
    }

    // 1c. Upload all modular 24-bone skinned PBR armor GLBs (base_humanoid + Head/Shoulder/Chest/Legs/Hands/Feet)
    for (const auto& [key, mdl] : hdPack_.armorModels()) {
        if (mdl.vertices.empty() || mdl.indices.empty()) continue;
        GpuSkinnedModel gm;
        gm.cpu = &mdl;
        gm.indexCount = static_cast<int32_t>(mdl.indices.size());
        gm.vbo = dev_->createVertexBuffer(VertexFormat::Skinned, mdl.vertices.data(),
                                          mdl.vertices.size() * sizeof(SkinnedVertex));
        gm.ebo = dev_->createIndexBuffer(mdl.indices.data(), mdl.indices.size() * sizeof(uint32_t));
        if (mdl.baseColorImage.valid()) gm.baseColorTex = uploadRgbaTexture(mdl.baseColorImage, SamplerKind::LinearClamp, true);
        if (mdl.metalRoughImage.valid()) gm.metalRoughTex = uploadRgbaTexture(mdl.metalRoughImage, SamplerKind::LinearClamp, true);
        gm.ownsTextures = true;
        hdArmorModels_[key] = gm;
    }

    // 2. Upload HD Terrain Textures
    auto loadTer = [&](const char* name) -> TextureHandle {
        if (const auto* img = hdPack_.findTerrainTexture(name)) return uploadRgbaTexture(*img, SamplerKind::LinearRepeat, true);
        return 0;
    };
    terGrassTex_ = loadTer("grass");
    terDirtTex_  = loadTer("dirt");
    terStoneTex_ = loadTer("stone");
    terSnowTex_  = loadTer("snow");
    terAutumnTex_ = loadTer("autumn_grass");
    terCliffTex_ = loadTer("cliff");
    terCliffIceTex_ = loadTer("glacial_ice");
    terCliffLavaTex_ = loadTer("lava_rock");
    terCliffSandTex_ = loadTer("sand");
    terWaterTex_ = loadTer("water");
    hasHdTerrainTex_ = (terGrassTex_ && terDirtTex_ && terStoneTex_ && terSnowTex_ && terCliffTex_);
    auto loadTerNormal = [&](const char* name) -> TextureHandle {
        if (const auto* img = hdPack_.findTerrainNormalTexture(name)) return uploadRgbaTexture(*img, SamplerKind::LinearRepeat, true);
        return 0;
    };
    terGrassNormalTex_ = loadTerNormal("grass");
    terDirtNormalTex_  = loadTerNormal("dirt");
    terStoneNormalTex_ = loadTerNormal("stone");
    terSnowNormalTex_  = loadTerNormal("snow");
    terAutumnNormalTex_ = loadTerNormal("autumn_grass");
    terCliffNormalTex_ = loadTerNormal("cliff");
    terCliffIceNormalTex_ = loadTerNormal("glacial_ice");
    terCliffLavaNormalTex_ = loadTerNormal("lava_rock");
    terCliffSandNormalTex_ = loadTerNormal("sand");
    hasHdTerrainNormal_ = (terGrassNormalTex_ && terDirtNormalTex_ && terStoneNormalTex_ && terSnowNormalTex_ && terCliffNormalTex_);

    // 3. Upload Selection Ring & Magic Circle decals
    auto loadDecal = [&](const char* vpath) -> TextureHandle {
        if (auto sp = hdPack_.getRawFile(vpath)) {
            RgbaImage img;
            if (HdArtPack::DecodeImageFromMemory(*sp, img)) return uploadRgbaTexture(img, SamplerKind::LinearClamp, true);
        }
        return 0;
    };
    fxSelRingTex_      = loadDecal("textures/fx/selection_ring.png");
    fxCircleArcaneTex_ = loadDecal("textures/fx/magic_circle_arcane.png");
    fxCircleFelTex_    = loadDecal("textures/fx/magic_circle_fel.png");

    dev_->endResourceUploadBatch();

    auto itBaseArmor = hdArmorModels_.find("base_humanoid");
    baseHumanoidArmorModel_ = (itBaseArmor != hdArmorModels_.end()) ? &itBaseArmor->second : nullptr;

    // Release CPU vertex/index/RGBA buffers & already-parsed archive entries after GPU upload (~500 MB RAM saved).
    hdPack_.releaseUploadedCpuData();

    Logger::Instance().info("SceneRenderer", "HD 美术资源 GPU 上传完成 (GLB骨骼模型: {}, 地形贴图: {})",
                            hdModels_.size(), hasHdTerrainTex_ ? "已启用" : "回退程序色");
    return !hdModels_.empty();
}

TextureHandle SceneRenderer::getHdUiTexture(std::string_view virtualPath) {
    if (!initialized_ || !hdPack_.isLoaded() || virtualPath.empty()) return 0;
    if (auto it = hdUiTextures_.find(virtualPath); it != hdUiTextures_.end()) return it->second;
    TextureHandle tex = 0;
    if (auto sp = hdPack_.getRawFile(virtualPath)) {
        RgbaImage img;
        if (HdArtPack::DecodeImageFromMemory(*sp, img)) tex = uploadRgbaTexture(img, SamplerKind::LinearClamp, false);
    }
    // Paths are derived from arbitrary item/ability/talent ids, so the cache is unbounded in theory.
    if (tex != 0 && hdUiTextures_.size() >= 2048) {
        for (auto& [_, tid] : hdUiTextures_) if (tid) dev_->destroyTexture(tid);
        hdUiTextures_.clear();
    }
    hdUiTextures_.emplace(std::string(virtualPath), tex);
    return tex;
}

TextureHandle SceneRenderer::getHdPortraitTexture(std::string_view modelKind) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolvePortraitPath(modelKind));
}

TextureHandle SceneRenderer::getHdAbilityIconTexture(std::string_view abilityId, std::string_view heroClassId) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveAbilityIconPath(abilityId, heroClassId));
}

TextureHandle SceneRenderer::getHdItemIconTexture(std::string_view itemId) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveItemIconPath(itemId));
}

TextureHandle SceneRenderer::getHdClassEmblemTexture(std::string_view heroClassId) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveClassEmblemPath(heroClassId));
}

TextureHandle SceneRenderer::getHdArmorMasteryTexture(ArmorClass armorClass) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveArmorMasteryPath(armorClass));
}

TextureHandle SceneRenderer::getHdSetIconTexture(std::string_view setId) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveSetIconPath(setId));
}

TextureHandle SceneRenderer::getHdTalentIconTexture(std::string_view talentId) {
    if (!hdPack_.isLoaded()) return 0;
    return getHdUiTexture(hdPack_.resolveTalentIconPath(talentId));
}

TextureHandle SceneRenderer::getHdCommandIconTexture(std::string_view commandName) {
    if (!hdPack_.isLoaded() || commandName.empty()) return 0;
    return getHdUiTexture("ui/icons/commands/" + std::string(commandName) + ".png");
}

TextureHandle SceneRenderer::getVfxSheetTexture(std::string_view vfxKind) {
    if (!initialized_ || !hdPack_.isLoaded() || vfxKind.empty()) return 0;
    if (auto it = hdVfxTextures_.find(vfxKind); it != hdVfxTextures_.end()) return it->second;
    TextureHandle tex = 0;
    std::string vp = hdPack_.resolveVfxSheetPath(vfxKind);
    if (!vp.empty()) {
        if (auto sp = hdPack_.getRawFile(vp)) {
            RgbaImage img;
            if (HdArtPack::DecodeImageFromMemory(*sp, img)) tex = uploadRgbaTexture(img, SamplerKind::LinearClamp, false);
        }
    }
    hdVfxTextures_.emplace(std::string(vfxKind), tex);
    return tex;
}const SceneRenderer::GpuSkinnedModel* SceneRenderer::resolveUnitHdModel(const UnitSnapshot& u) const {
    if (hdModels_.empty()) return nullptr;
    if (auto it = hdModels_.find(u.modelKind); it != hdModels_.end()) return &it->second;
    if (u.protoId == "unit.custom.frost_tower" || u.protoId == "unit.npc.wow_quartermaster") {
        if (auto it = hdModels_.find("frost_tower"); it != hdModels_.end()) return &it->second;
    }
    if (u.protoId == "unit.custom.ghoul" || u.protoId == "unit.wow.ghoul_minion") {
        if (auto it = hdModels_.find("ghoul"); it != hdModels_.end()) return &it->second;
    }
    if (u.protoId == "unit.custom.ogre" || u.protoId == "unit.wow.ragnaros" || u.protoId == "unit.wow.infernal_golem") {
        if (auto it = hdModels_.find("ogre"); it != hdModels_.end()) return &it->second;
    }
    if (u.protoId == "unit.wow.lich_king" || u.protoId == "unit.wow.illidan") {
        if (auto it = hdModels_.find("warlock"); it != hdModels_.end()) return &it->second;
    }
    if (u.isStructure) {
        if (auto it = hdModels_.find("tower"); it != hdModels_.end()) return &it->second;
    }
    if (u.isHero) {
        if (auto it = hdModels_.find("hero"); it != hdModels_.end()) return &it->second;
    }
    if (auto it = hdModels_.find("footman"); it != hdModels_.end()) return &it->second;
    return nullptr;
}

const SceneRenderer::GpuSkinnedModel* SceneRenderer::resolveDoodadHdModel(const DoodadPlacement& d) const {
    if (hdModels_.empty()) return nullptr;
    if (auto it = hdModels_.find(d.kind); it != hdModels_.end()) return &it->second;
    if (d.kind == "tree") {
        bool pickOak = (static_cast<int>(std::floor(d.x * 3.7f + d.y * 5.3f)) & 1) != 0;
        if (auto it = hdModels_.find(pickOak ? "oak_tree" : "pine_tree"); it != hdModels_.end()) return &it->second;
    }
    return nullptr;
}

const SceneRenderer::GpuSkinnedModel* SceneRenderer::resolveInteractableHdModel(const InteractableSnapshot& in) const {
    if (hdModels_.empty() || in.modelKind.empty()) return nullptr;
    // Dedicated procedural shapes for chest/gate/barrel unless a custom HD GLB with that exact key is packed
    if (auto it = hdModels_.find(in.modelKind); it != hdModels_.end()) return &it->second;
    if (in.modelKind == "tree") {
        if (auto it = hdModels_.find("oak_tree"); it != hdModels_.end()) return &it->second;
    }
    return nullptr;
}

void SceneRenderer::setCustomMinimapBaseRgba(const std::vector<uint8_t>& rgba, int32_t srcW, int32_t srcH) {
    if (srcW <= 0 || srcH <= 0 || rgba.size() < static_cast<std::size_t>(srcW) * static_cast<std::size_t>(srcH) * 4u) {
        minimapCustomBase_.clear();
        minimapBaseDirty_ = true;
        return;
    }
    constexpr int32_t kSz = 128;
    minimapCustomBase_.assign(static_cast<std::size_t>(kSz * kSz * 4), 255);
    for (int32_t y = 0; y < kSz; ++y) {
        const int32_t sy = std::min(srcH - 1, static_cast<int32_t>((static_cast<int64_t>(y) * srcH) / kSz));
        for (int32_t x = 0; x < kSz; ++x) {
            const int32_t sx = std::min(srcW - 1, static_cast<int32_t>((static_cast<int64_t>(x) * srcW) / kSz));
            const std::size_t si = (static_cast<std::size_t>(sy) * srcW + sx) * 4u;
            const std::size_t di = (static_cast<std::size_t>(y) * kSz + x) * 4u;
            for (int c = 0; c < 3; ++c) minimapCustomBase_[di + c] = rgba[si + c];
            minimapCustomBase_[di + 3] = 255;
        }
    }
    minimapBaseDirty_ = true;
}

void SceneRenderer::updateMinimap(const TerrainMap& terrain, const RenderSnapshot& snap, const RtsCamera& camera, bool showFog,
                                  bool showUnits, bool showRegions, bool showCameraBox) {
    if (!initialized_ || !minimapTex_) return;
    constexpr int kSz = 128;
    const float mw = std::max(terrain.worldWidth(), 1.0f);
    const float mh = std::max(terrain.worldHeight(), 1.0f);
    const auto& env = terrain.environment();

    const int camX = std::clamp(static_cast<int>((camera.target.x / mw) * kSz), 2, kSz - 3);
    const int camY = std::clamp(static_cast<int>((camera.target.z / mh) * kSz), 2, kSz - 3);
    const int halfBox = std::clamp(static_cast<int>((camera.distance * 0.72f / mw) * kSz), 3, 24);
    const uint8_t flags = static_cast<uint8_t>((showFog ? 1 : 0) | (showUnits ? 2 : 0) |
                                               (showRegions ? 4 : 0) | (showCameraBox ? 8 : 0));

    // Skip redundant CPU compositing & GPU upload when neither sim tick nor camera/overlay state changed.
    if (!minimapBaseDirty_ && !minimapTerrainBase_.empty() &&
        snap.tick == lastMinimapTick_ &&
        snap.units.size() == lastMinimapUnitCount_ &&
        terrain.regions().size() == lastMinimapRegionCount_ &&
        flags == lastMinimapFlags_ &&
        (!showCameraBox || (camX == lastMinimapCamX_ && camY == lastMinimapCamY_ && halfBox == lastMinimapHalfBox_))) {
        if (snap.tick != 0) return;
        // Authoring mode (tick == 0): refresh at ~10 Hz when idle in case units were dragged in-place.
        if ((++minimapAuthoringFrame_ % 6) != 0) return;
    }

    if (minimapBaseDirty_ || minimapTerrainBase_.size() != static_cast<std::size_t>(kSz * kSz * 4)) {
        minimapTerrainBase_.assign(static_cast<std::size_t>(kSz * kSz * 4), 255);
        if (minimapCustomBase_.size() == static_cast<std::size_t>(kSz * kSz * 4)) {
            minimapTerrainBase_ = minimapCustomBase_;
            minimapBaseDirty_ = false;
        } else {
        for (int y = 0; y < kSz; ++y) {
            const float wy = (static_cast<float>(y) + 0.5f) / kSz * mh;
            const int ty = std::clamp(static_cast<int>(wy), 0, terrain.height() - 1);
            for (int x = 0; x < kSz; ++x) {
                const float wx = (static_cast<float>(x) + 0.5f) / kSz * mw;
                const int tx = std::clamp(static_cast<int>(wx), 0, terrain.width() - 1);
                const float h = terrain.heightAtTile(tx, ty);
                const auto sp = terrain.splatAt(tx, ty);

                float r = (0.22f * sp[0] + 0.49f * sp[1] + 0.42f * sp[2] + 0.75f * sp[3]) / 255.0f;
                float g = (0.48f * sp[0] + 0.38f * sp[1] + 0.44f * sp[2] + 0.85f * sp[3]) / 255.0f;
                float b = (0.19f * sp[0] + 0.25f * sp[1] + 0.47f * sp[2] + 0.92f * sp[3]) / 255.0f;
                if (env.enableWater && h < env.waterLevel) {
                    r = 0.10f; g = 0.36f; b = 0.62f;
                } else if (terrain.blightAt(tx, ty)) {
                    r = 0.19f; g = 0.11f; b = 0.22f;
                } else if (terrain.cliffAt(tx, ty) > 0) {
                    r = std::min(1.0f, r * 1.18f);
                    g = std::min(1.0f, g * 1.18f);
                    b = std::min(1.0f, b * 1.18f);
                }
                const std::size_t idx = static_cast<std::size_t>((y * kSz + x) * 4);
                minimapTerrainBase_[idx + 0] = static_cast<uint8_t>(std::clamp(r * 255.0f, 0.0f, 255.0f));
                minimapTerrainBase_[idx + 1] = static_cast<uint8_t>(std::clamp(g * 255.0f, 0.0f, 255.0f));
                minimapTerrainBase_[idx + 2] = static_cast<uint8_t>(std::clamp(b * 255.0f, 0.0f, 255.0f));
                minimapTerrainBase_[idx + 3] = 255;
            }
        }
        }
        minimapBaseDirty_ = false;
    }

    minimapPx_.resize(minimapTerrainBase_.size());
    std::memcpy(minimapPx_.data(), minimapTerrainBase_.data(), minimapTerrainBase_.size());
    auto& px = minimapPx_;

    if (showFog && !snap.fogOfWar.empty() && snap.mapWidth > 0 && snap.mapHeight > 0) {
        const float scaleX = mw / static_cast<float>(kSz);
        const float scaleY = mh / static_cast<float>(kSz);
        for (int y = 0; y < kSz; ++y) {
            const int fty = std::clamp(static_cast<int>((static_cast<float>(y) + 0.5f) * scaleY), 0, snap.mapHeight - 1);
            const std::size_t rowOff = static_cast<std::size_t>(fty * snap.mapWidth);
            for (int x = 0; x < kSz; ++x) {
                const int ftx = std::clamp(static_cast<int>((static_cast<float>(x) + 0.5f) * scaleX), 0, snap.mapWidth - 1);
                const std::size_t fIdx = rowOff + static_cast<std::size_t>(ftx);
                if (fIdx < snap.fogOfWar.size()) {
                    const uint32_t vis = snap.fogOfWar[fIdx];
                    if (vis < 255u) {
                        // Scale [0..255] into [0.28..1.0] in integer math: (71 + (184 * vis) / 255) / 255
                        const uint32_t m = 71u + ((184u * vis) >> 8);
                        const std::size_t idx = static_cast<std::size_t>((y * kSz + x) * 4);
                        px[idx + 0] = static_cast<uint8_t>((px[idx + 0] * m) >> 8);
                        px[idx + 1] = static_cast<uint8_t>((px[idx + 1] * m) >> 8);
                        px[idx + 2] = static_cast<uint8_t>((px[idx + 2] * m) >> 8);
                    }
                }
            }
        }
    }

    auto putDot = [&](int cx, int cy, int rad, uint8_t r, uint8_t g, uint8_t b) {
        for (int dy = -rad; dy <= rad; ++dy) {
            for (int dx = -rad; dx <= rad; ++dx) {
                int xx = cx + dx, yy = cy + dy;
                if (xx < 0 || yy < 0 || xx >= kSz || yy >= kSz) continue;
                std::size_t idx = static_cast<std::size_t>((yy * kSz + xx) * 4);
                px[idx + 0] = r; px[idx + 1] = g; px[idx + 2] = b; px[idx + 3] = 255;
            }
        }
    };

    if (showRegions) {
        for (const auto& r : terrain.regions()) {
            int x0 = std::clamp(static_cast<int>((r.bounds.minX / mw) * kSz), 0, kSz - 1);
            int y0 = std::clamp(static_cast<int>((r.bounds.minY / mh) * kSz), 0, kSz - 1);
            int x1 = std::clamp(static_cast<int>((r.bounds.maxX / mw) * kSz), 0, kSz - 1);
            int y1 = std::clamp(static_cast<int>((r.bounds.maxY / mh) * kSz), 0, kSz - 1);
            uint8_t cr = static_cast<uint8_t>(std::clamp(r.color.r * 255.0f, 0.0f, 255.0f));
            uint8_t cg = static_cast<uint8_t>(std::clamp(r.color.g * 255.0f, 0.0f, 255.0f));
            uint8_t cb = static_cast<uint8_t>(std::clamp(r.color.b * 255.0f, 0.0f, 255.0f));
            for (int x = x0; x <= x1; ++x) { putDot(x, y0, 0, cr, cg, cb); putDot(x, y1, 0, cr, cg, cb); }
            for (int y = y0; y <= y1; ++y) { putDot(x0, y, 0, cr, cg, cb); putDot(x1, y, 0, cr, cg, cb); }
        }
    }

    if (showUnits) {
        for (const auto& u : snap.units) {
            if (u.hiddenFromLocalViewer) continue;
            if (showFog && !snap.fogOfWar.empty() && snap.mapWidth > 0 && snap.mapHeight > 0) {
                int ftx = std::clamp(static_cast<int>(std::floor(u.pos.x)), 0, snap.mapWidth - 1);
                int fty = std::clamp(static_cast<int>(std::floor(u.pos.y)), 0, snap.mapHeight - 1);
                std::size_t fIdx = static_cast<std::size_t>(fty * snap.mapWidth + ftx);
                if (fIdx < snap.fogOfWar.size()) {
                    uint8_t vis = snap.fogOfWar[fIdx];
                    uint8_t reqVis = (u.owner == 0 || u.isStructure) ? 120 : 200;
                    if (vis < reqVis) continue;
                }
            }
            int ux = std::clamp(static_cast<int>((u.pos.x / mw) * kSz), 0, kSz - 1);
            int uy = std::clamp(static_cast<int>((u.pos.y / mh) * kSz), 0, kSz - 1);
            if (u.isHero) putDot(ux, uy, 2, 70, 235, 255);
            else if (u.owner == 0) putDot(ux, uy, 2, 250, 215, 65);
            else if (u.owner == 1) putDot(ux, uy, u.isStructure ? 2 : 1, 65, 240, 95);
            else putDot(ux, uy, 1, 245, 70, 70);
        }
    }

    // Camera viewport box indicator on minimap (scaled proportionally to world size)
    if (showCameraBox) {
        for (int d = -halfBox; d <= halfBox; ++d) {
            putDot(camX + d, camY - halfBox, 0, 255, 255, 255);
            putDot(camX + d, camY + halfBox, 0, 255, 255, 255);
            putDot(camX - halfBox, camY + d, 0, 255, 255, 255);
            putDot(camX + halfBox, camY + d, 0, 255, 255, 255);
        }
    }

    minimapTex_ = dev_->updateTexture(minimapTex_, kSz, kSz, px.data());
    lastMinimapTick_ = snap.tick;
    lastMinimapCamX_ = camX;
    lastMinimapCamY_ = camY;
    lastMinimapHalfBox_ = halfBox;
    lastMinimapFlags_ = flags;
    lastMinimapUnitCount_ = snap.units.size();
    lastMinimapRegionCount_ = terrain.regions().size();
}

void SceneRenderer::createUnitMeshes() {
    auto upload = [&](const std::vector<SimpleVert>& v, const std::vector<uint32_t>& idx) -> Mesh {
        Mesh m;
        m.indexCount = static_cast<int32_t>(idx.size());
        m.vbo = dev_->createVertexBuffer(VertexFormat::Simple, v.data(), v.size() * sizeof(SimpleVert));
        m.ebo = dev_->createIndexBuffer(idx.data(), idx.size() * sizeof(uint32_t));
        return m;
    };    // Unit cube [-0.5..+0.5]^3 used for Hierarchical FK Skeleton bone segments!
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.0f, 0.0f}, {0.5f, 0.5f, 0.5f});
        boneCubeMesh_ = upload(v, i);
    }
    // Footman / Creep unit
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.45f, 0.0f}, {0.28f, 0.45f, 0.22f}); // torso
        AppendBox(v, i, {0.0f, 1.05f, 0.0f}, {0.19f, 0.19f, 0.19f}); // head
        AppendBox(v, i, {0.32f, 0.55f, 0.12f}, {0.08f, 0.08f, 0.35f}); // weapon forward
        unitBoxMesh_ = upload(v, i);
    }
    // Hero unit (wider pauldrons + crown spire + greatsword)
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.55f, 0.0f}, {0.36f, 0.55f, 0.28f});
        AppendBox(v, i, {0.0f, 1.05f, 0.0f}, {0.52f, 0.18f, 0.28f}); // pauldrons
        AppendBox(v, i, {0.0f, 1.32f, 0.0f}, {0.22f, 0.22f, 0.22f}); // helm
        AppendCone(v, i, {0.0f, 1.54f, 0.0f}, 0.24f, 0.35f, 6);       // crown
        AppendBox(v, i, {0.48f, 0.65f, 0.35f}, {0.08f, 0.10f, 0.62f}); // greatsword
        heroMesh_ = upload(v, i);
    }
    // Guard / Frost Tower
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.4f, 0.0f}, {0.62f, 0.4f, 0.62f});   // stone base
        AppendBox(v, i, {0.0f, 1.35f, 0.0f}, {0.42f, 0.7f, 0.42f});  // shaft
        AppendBox(v, i, {0.0f, 2.15f, 0.0f}, {0.56f, 0.2f, 0.56f});  // parapet
        AppendCone(v, i, {0.0f, 2.35f, 0.0f}, 0.55f, 0.9f, 8);       // spire roof
        towerMesh_ = upload(v, i);
    }
    // Pine Tree Doodad
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.45f, 0.0f}, {0.14f, 0.45f, 0.14f});
        AppendCone(v, i, {0.0f, 0.85f, 0.0f}, 0.68f, 1.25f, 8);
        AppendCone(v, i, {0.0f, 1.55f, 0.0f}, 0.52f, 1.05f, 8);
        treeMesh_ = upload(v, i);
    }
    // Rock Doodad
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.32f, 0.0f}, {0.55f, 0.35f, 0.45f});
        AppendBox(v, i, {0.22f, 0.52f, 0.1f}, {0.32f, 0.25f, 0.32f});
        rockMesh_ = upload(v, i);
    }
    // Projectile Orb
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.0f, 0.0f}, {0.18f, 0.18f, 0.18f});
        sphereMesh_ = upload(v, i);
    }
    // Smooth unit UV sphere (radius 1.0, centered at origin) for WoW-style ellipsoid shield bubbles / domes
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        const int lonSegs = 40, latSegs = 28;
        const float piF = static_cast<float>(kPi);
        for (int lat = 0; lat <= latSegs; ++lat) {
            const float theta = static_cast<float>(lat) * piF / static_cast<float>(latSegs);
            const float st = std::sin(theta), ct = std::cos(theta);
            for (int lon = 0; lon <= lonSegs; ++lon) {
                const float phi = 2.0f * piF * static_cast<float>(lon) / static_cast<float>(lonSegs);
                const float nx = st * std::cos(phi), ny = ct, nz = st * std::sin(phi);
                v.push_back({nx, ny, nz, nx, ny, nz});
            }
        }
        const int stride = lonSegs + 1;
        for (int lat = 0; lat < latSegs; ++lat) {
            for (int lon = 0; lon < lonSegs; ++lon) {
                const uint32_t a = static_cast<uint32_t>(lat * stride + lon);
                const uint32_t b = a + 1;
                const uint32_t c = a + static_cast<uint32_t>(stride);
                const uint32_t d = c + 1;
                i.insert(i.end(), {a, c, b, b, c, d});
            }
        }
        bubbleSphereMesh_ = upload(v, i);
    }
    // Smooth 48-Segment Feathered Selection / AoE Shockwave Ring (r in [0.66..1.0])
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        const int segs = 48;
        const float rIn = 0.66f, rOut = 1.0f;
        for (int k = 0; k < segs; ++k) {
            float a0 = (2.0f * kPi * k) / segs;
            float a1 = (2.0f * kPi * (k + 1)) / segs;
            uint32_t b = static_cast<uint32_t>(v.size());
            v.push_back({std::cos(a0) * rIn, 0.05f, std::sin(a0) * rIn, 0, 1, 0});
            v.push_back({std::cos(a0) * rOut, 0.05f, std::sin(a0) * rOut, 0, 1, 0});
            v.push_back({std::cos(a1) * rOut, 0.05f, std::sin(a1) * rOut, 0, 1, 0});
            v.push_back({std::cos(a1) * rIn, 0.05f, std::sin(a1) * rIn, 0, 1, 0});
            i.insert(i.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
        }
        ringMesh_ = upload(v, i);
    }
    // 32-Segment 3D Tapered Crescent Weapon Swing Arc Mesh (spans -75..+75 deg around +Z, double-sided)
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        constexpr int segs = 32;
        constexpr float minAng = -1.30f;
        constexpr float maxAng =  1.30f;
        for (int k = 0; k < segs; ++k) {
            const float u0 = static_cast<float>(k) / static_cast<float>(segs);
            const float u1 = static_cast<float>(k + 1) / static_cast<float>(segs);
            const float a0 = minAng + (maxAng - minAng) * u0;
            const float a1 = minAng + (maxAng - minAng) * u1;
            const float env0 = std::sin(u0 * kPi);
            const float env1 = std::sin(u1 * kPi);
            const float width0 = (0.03f + 0.54f * std::pow(std::max(0.0f, env0), 0.65f)) * (0.30f + 0.70f * u0);
            const float width1 = (0.03f + 0.54f * std::pow(std::max(0.0f, env1), 0.65f)) * (0.30f + 0.70f * u1);
            const float rOut0 = 0.74f + 0.26f * std::pow(std::max(0.0f, env0), 0.35f);
            const float rOut1 = 0.74f + 0.26f * std::pow(std::max(0.0f, env1), 0.35f);
            const float rIn0 = std::max(0.24f, rOut0 - width0);
            const float rIn1 = std::max(0.24f, rOut1 - width1);
            const float y0 = 0.04f * std::sin((u0 - 0.5f) * kPi);
            const float y1 = 0.04f * std::sin((u1 - 0.5f) * kPi);
            const uint32_t b = static_cast<uint32_t>(v.size());
            v.push_back({std::sin(a0) * rIn0,  y0, std::cos(a0) * rIn0,  0, 1, 0});
            v.push_back({std::sin(a0) * rOut0, y0, std::cos(a0) * rOut0, 0, 1, 0});
            v.push_back({std::sin(a1) * rOut1, y1, std::cos(a1) * rOut1, 0, 1, 0});
            v.push_back({std::sin(a1) * rIn1,  y1, std::cos(a1) * rIn1,  0, 1, 0});
            i.insert(i.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
            i.insert(i.end(), {b, b + 2, b + 1, b, b + 3, b + 2});
        }
        slashArcMesh_ = upload(v, i);
    }
    // Smooth 32x8 Subdivided Tapered Cylinder for Volumetric Light Beams (Y in [0..1])
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        const int segs = 32;
        const int rings = 8;
        auto radAt = [](float t) {
            // Subtle flared energy base tapering smoothly upward
            return (1.0f - 0.38f * t) + 0.14f * std::exp(-t * 5.5f);
        };
        for (int r = 0; r < rings; ++r) {
            const float y0 = static_cast<float>(r) / static_cast<float>(rings);
            const float y1 = static_cast<float>(r + 1) / static_cast<float>(rings);
            const float r0 = radAt(y0);
            const float r1 = radAt(y1);
            for (int k = 0; k < segs; ++k) {
                float a0 = (2.0f * kPi * k) / segs;
                float a1 = (2.0f * kPi * (k + 1)) / segs;
                float c0 = std::cos(a0), s0 = std::sin(a0);
                float c1 = std::cos(a1), s1 = std::sin(a1);
                uint32_t b = static_cast<uint32_t>(v.size());
                v.push_back({c0 * r0, y0, s0 * r0, c0, 0.1f, s0});
                v.push_back({c1 * r0, y0, s1 * r0, c1, 0.1f, s1});
                v.push_back({c1 * r1, y1, s1 * r1, c1, 0.1f, s1});
                v.push_back({c0 * r1, y1, s0 * r1, c0, 0.1f, s0});
                i.insert(i.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
                i.insert(i.end(), {b, b + 2, b + 1, b, b + 3, b + 2});
            }
        }
        beamCylinderMesh_ = upload(v, i);
    }
    // Sculpted Ornate RPG Treasure Chest for Dropped Ground Loot
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {0.0f, 0.18f, 0.0f}, {0.42f, 0.18f, 0.28f});   // wooden chest base
        AppendBox(v, i, {0.0f, 0.38f, 0.0f}, {0.44f, 0.09f, 0.30f});   // lower lid rim
        AppendBox(v, i, {0.0f, 0.49f, 0.0f}, {0.38f, 0.07f, 0.23f});   // arched chest top
        AppendBox(v, i, {0.0f, 0.34f, 0.30f}, {0.09f, 0.09f, 0.04f});  // front gold clasp
        AppendBox(v, i, {-0.28f, 0.28f, 0.0f}, {0.04f, 0.24f, 0.31f}); // left iron/gold band
        AppendBox(v, i, { 0.28f, 0.28f, 0.0f}, {0.04f, 0.24f, 0.31f}); // right iron/gold band
        lootChestMesh_ = upload(v, i);
    }
    // Sculpted Reinforced Fortress Gate (twin stone pillars, heavy lintel, double doors & battlements)
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        AppendBox(v, i, {-1.08f, 1.15f, 0.0f}, {0.30f, 1.15f, 0.42f}); // left bastion pillar
        AppendBox(v, i, { 1.08f, 1.15f, 0.0f}, {0.30f, 1.15f, 0.42f}); // right bastion pillar
        AppendBox(v, i, { 0.00f, 2.05f, 0.0f}, {1.38f, 0.26f, 0.44f}); // upper stone lintel
        AppendBox(v, i, {-1.05f, 2.42f, 0.0f}, {0.22f, 0.14f, 0.38f}); // left merlon
        AppendBox(v, i, { 0.00f, 2.42f, 0.0f}, {0.26f, 0.14f, 0.38f}); // center merlon
        AppendBox(v, i, { 1.05f, 2.42f, 0.0f}, {0.22f, 0.14f, 0.38f}); // right merlon
        AppendBox(v, i, {-0.40f, 0.90f, 0.0f}, {0.38f, 0.90f, 0.16f}); // left reinforced door leaf
        AppendBox(v, i, { 0.40f, 0.90f, 0.0f}, {0.38f, 0.90f, 0.16f}); // right reinforced door leaf
        AppendBox(v, i, { 0.00f, 0.55f, 0.0f}, {0.82f, 0.08f, 0.22f}); // lower horizontal brace
        AppendBox(v, i, { 0.00f, 1.32f, 0.0f}, {0.82f, 0.08f, 0.22f}); // upper horizontal brace
        gateMesh_ = upload(v, i);
    }
    // Sculpted 12-Sided Explosive Powder Barrel (bulging wooden staves + top/bottom caps + fuse plug)
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        const int segs = 12;
        const float yLevels[4] = {0.0f, 0.32f, 0.68f, 1.02f};
        const float rLevels[4] = {0.34f, 0.44f, 0.44f, 0.34f};
        for (int s = 0; s < 3; ++s) {
            for (int k = 0; k < segs; ++k) {
                float a0 = (2.0f * kPi * k) / segs;
                float a1 = (2.0f * kPi * (k + 1)) / segs;
                float c0 = std::cos(a0), s0 = std::sin(a0);
                float c1 = std::cos(a1), s1 = std::sin(a1);
                uint32_t b = static_cast<uint32_t>(v.size());
                v.push_back({c0 * rLevels[s],     yLevels[s],     s0 * rLevels[s],     c0, 0.0f, s0});
                v.push_back({c1 * rLevels[s],     yLevels[s],     s1 * rLevels[s],     c1, 0.0f, s1});
                v.push_back({c1 * rLevels[s + 1], yLevels[s + 1], s1 * rLevels[s + 1], c1, 0.0f, s1});
                v.push_back({c0 * rLevels[s + 1], yLevels[s + 1], s0 * rLevels[s + 1], c0, 0.0f, s0});
                i.insert(i.end(), {b, b + 1, b + 2, b, b + 2, b + 3});
            }
        }
        // Top cap disc + protruding fuse plug
        uint32_t topCenter = static_cast<uint32_t>(v.size());
        v.push_back({0.0f, 1.02f, 0.0f, 0.0f, 1.0f, 0.0f});
        for (int k = 0; k < segs; ++k) {
            float a0 = (2.0f * kPi * k) / segs;
            float a1 = (2.0f * kPi * (k + 1)) / segs;
            uint32_t b = static_cast<uint32_t>(v.size());
            v.push_back({std::cos(a0) * 0.34f, 1.02f, std::sin(a0) * 0.34f, 0.0f, 1.0f, 0.0f});
            v.push_back({std::cos(a1) * 0.34f, 1.02f, std::sin(a1) * 0.34f, 0.0f, 1.0f, 0.0f});
            i.insert(i.end(), {topCenter, b + 1, b});
        }
        AppendBox(v, i, {0.0f, 1.12f, 0.0f}, {0.06f, 0.12f, 0.06f}); // fuse stem
        barrelMesh_ = upload(v, i);
    }
    // Smooth 12-Sided Elongated Crystal Spark / Energy Ember for VFX Particles & Loot Gems
    {
        std::vector<SimpleVert> v; std::vector<uint32_t> i;
        const int segs = 12;
        AppendCone(v, i, {0.0f, 0.0f, 0.0f}, 0.50f, 0.90f, segs);
        uint32_t tipIdx = static_cast<uint32_t>(v.size());
        v.push_back({0.0f, -0.90f, 0.0f, 0.0f, -1.0f, 0.0f});
        for (int k = 0; k < segs; ++k) {
            float a0 = (2.0f * kPi * k) / segs;
            float a1 = (2.0f * kPi * (k + 1)) / segs;
            uint32_t b = static_cast<uint32_t>(v.size());
            v.push_back({std::cos(a0) * 0.50f, 0.0f, std::sin(a0) * 0.50f, std::cos(a0), -0.4f, std::sin(a0)});
            v.push_back({std::cos(a1) * 0.50f, 0.0f, std::sin(a1) * 0.50f, std::cos(a1), -0.4f, std::sin(a1)});
            i.insert(i.end(), {tipIdx, b + 1, b});
        }
        sparkMesh_ = upload(v, i);
    }
    // Flat Region Overlay Quad [0..1]x[0..1]
    {
        std::vector<SimpleVert> v = {
            {0, 0.08f, 0, 0, 1, 0}, {1, 0.08f, 0, 0, 1, 0},
            {1, 0.08f, 1, 0, 1, 0}, {0, 0.08f, 1, 0, 1, 0}
        };
        std::vector<uint32_t> i = {0, 1, 2, 0, 2, 3};
        quadMesh_ = upload(v, i);
    }
// Centered UV Quad [-0.5..+0.5] on XZ plane for Water, Selection Rings, Magic Circles & VFX Sprite Sheets
    {
        struct FxQuadVert { float x, y, z, u, v; };
        const FxQuadVert qv[4] = {
            {-0.5f, 0.0f, -0.5f, 0.0f, 0.0f},
            { 0.5f, 0.0f, -0.5f, 1.0f, 0.0f},
            { 0.5f, 0.0f,  0.5f, 1.0f, 1.0f},
            {-0.5f, 0.0f,  0.5f, 0.0f, 1.0f}
        };
        const uint32_t qi[6] = {0, 1, 2, 0, 2, 3};
        uvQuadMesh_.indexCount = 6;
        uvQuadMesh_.vbo = dev_->createVertexBuffer(VertexFormat::FxQuad, qv, sizeof(qv));
        uvQuadMesh_.ebo = dev_->createIndexBuffer(qi, sizeof(qi));
    }
    // Fullscreen NDC Quad for Skybox & Post-Processing Passes (P2-3)
    {
        std::vector<SimpleVert> v;
        std::vector<uint32_t> i = {0, 1, 2, 0, 2, 3};
        v.push_back({-1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
        v.push_back({ 1.0f, -1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
        v.push_back({ 1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
        v.push_back({-1.0f,  1.0f, 0.0f, 0.0f, 0.0f, 1.0f});
        fsQuadMesh_ = upload(v, i);
    }
}

void SceneRenderer::ensureFramebuffer(int width, int height) {
    width = std::max(width, 64);
    height = std::max(height, 64);
    if (fbo_ != 0 && fbWidth_ == width && fbHeight_ == height) return;
    if (fbo_) {
        dev_->destroyRenderTarget(fbo_);
        fbo_ = 0;
        fboColorTex_ = 0;
    }
    fbo_ = dev_->createRenderTarget(width, height);
    if (!fbo_) {
        Logger::Instance().error("RenderCore", "Main framebuffer creation failed ({}x{})", width, height);
        fbWidth_ = fbHeight_ = 0;
        return;
    }
    fboColorTex_ = dev_->renderTargetTexture(fbo_);
    fbWidth_ = width;
    fbHeight_ = height;
}

void SceneRenderer::ensurePostFramebuffer(int width, int height) {
    width = std::max(width, 64);
    height = std::max(height, 64);
    if (postFbo_ != 0 && postW_ == width && postH_ == height) return;
    if (postFbo_) {
        dev_->destroyRenderTarget(postFbo_);
        postFbo_ = 0;
        postColorTex_ = 0;
    }
    postFbo_ = dev_->createRenderTarget(width, height);
    if (!postFbo_) {
        Logger::Instance().error("RenderCore", "Post-process framebuffer creation failed ({}x{})", width, height);
        postW_ = postH_ = 0;
        return;
    }
    postColorTex_ = dev_->renderTargetTexture(postFbo_);
    postW_ = width;
    postH_ = height;
}

void SceneRenderer::ensureCharacterPreviewFramebuffer(int width, int height) {
    width = std::clamp(width, 96, 1024);
    height = std::clamp(height, 96, 1024);
    if (charPreviewFbo_ != 0 && charPreviewW_ == width && charPreviewH_ == height) return;
    if (charPreviewFbo_) {
        dev_->destroyRenderTarget(charPreviewFbo_);
        charPreviewFbo_ = 0;
        charPreviewColorTex_ = 0;
    }
    charPreviewFbo_ = dev_->createRenderTarget(width, height);
    if (!charPreviewFbo_) {
        Logger::Instance().error("RenderCore", "Character preview framebuffer creation failed ({}x{})", width, height);
        charPreviewW_ = charPreviewH_ = 0;
        return;
    }
    charPreviewColorTex_ = dev_->renderTargetTexture(charPreviewFbo_);
    charPreviewW_ = width;
    charPreviewH_ = height;
}

void SceneRenderer::renderCharacterPreview(const CharacterPreviewParams& params, int width, int height) {
    if (!initialized_ || !dev_) return;
    ensureCharacterPreviewFramebuffer(width, height);
    if (!charPreviewFbo_) return;
    const RenderFrameStats savedStats = frameStats_;

    PassDesc pass;
    pass.target = charPreviewFbo_;
    pass.width = charPreviewW_;
    pass.height = charPreviewH_;
    pass.clearColor = true;
    pass.color[0] = 0.055f; pass.color[1] = 0.048f; pass.color[2] = 0.044f; pass.color[3] = 1.0f;
    pass.clearDepth = true;
    if (!dev_->beginPass(pass)) return;

    if (params.previewMode == "doodad" || params.previewMode == "weapon_item") {
        const float aspect = static_cast<float>(charPreviewW_) / static_cast<float>(std::max(1, charPreviewH_));
        const std::string key = (params.previewMode == "weapon_item" && !params.previewItemModelKind.empty())
                                ? params.previewItemModelKind : params.modelKind;
        drawPreviewModelContent(key, params.yawRad, 0.0f, params.zoom, params.tint, aspect);
        dev_->endPass();
        frameStats_ = savedStats;
        return;
    }

    UnitSnapshot dummyUnit;
    dummyUnit.modelKind = params.modelKind;
    dummyUnit.protoId = params.protoId;
    dummyUnit.isHero = params.isHero;
    const GpuSkinnedModel* gm = (params.useHdArt && hdPack_.isLoaded() && !hdModels_.empty())
                                ? resolveUnitHdModel(dummyUnit)
                                : nullptr;

    float minY = 0.0f;
    float maxY = 1.85f;
    if (gm && gm->cpu) {
        minY = gm->cpu->boundsMinY;
        maxY = gm->cpu->boundsMaxY;
    }

    const float modelH = std::clamp(maxY - minY, 0.7f, 4.5f);
    const float aspect = static_cast<float>(charPreviewW_) / static_cast<float>(std::max(1, charPreviewH_));
    const float fov = 0.58f;
    const float zoom = std::clamp(params.zoom, 0.62f, 1.50f);
    const float camDist = (modelH * 0.62f) / std::tan(fov * 0.5f) * zoom;
    const float centerY = modelH * 0.52f;
    const Vec3 eyePos{0.0f, centerY + modelH * 0.08f, camDist};
    const Vec3 targetPos{0.0f, centerY - modelH * 0.02f, 0.0f};
    const Mat4 vp = Mat4::perspective(fov, aspect, 0.1f, 60.0f) *
                    Mat4::lookAt(eyePos, targetPos, {0.0f, 1.0f, 0.0f});

    // 1. Stylized obsidian-bronze pedestal + rotating arcane/enchant rune ring at y = 0
    if (entityProg_) {
        dev_->useProgram(entityProg_);
        if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = vp;
        Mat4 pedM = Mat4::translate({0.0f, -0.055f, 0.0f}) * Mat4::scale({modelH * 0.48f, 0.09f, modelH * 0.48f});
        drawMesh(beamCylinderMesh_, pedM, {0.14f, 0.11f, 0.09f, 1.0f}, 0.12f);
        Mat4 trimM = Mat4::translate({0.0f, -0.005f, 0.0f}) * Mat4::scale({modelH * 0.50f, 1.0f, modelH * 0.50f});
        drawMesh(ringMesh_, trimM, {0.82f, 0.64f, 0.28f, 0.92f}, 0.65f);
        if (params.hasWeaponEnchant) {
            Mat4 enchM = Mat4::translate({0.0f, 0.015f, 0.0f}) *
                         Mat4::scale({modelH * 0.40f, 1.0f, modelH * 0.40f});
            drawMesh(ringMesh_, enchM, params.weaponEnchantGlow, 0.92f);
        }
    }
    if (fxCircleArcaneTex_ && fxQuadProg_) {
        dev_->useProgram(fxQuadProg_);
        if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
        dev_->setDepthWrite(false);
        Color4 runeCol = params.hasWeaponEnchant
                         ? Color4{params.weaponEnchantGlow.r, params.weaponEnchantGlow.g, params.weaponEnchantGlow.b, 0.62f}
                         : Color4{0.92f, 0.76f, 0.36f, 0.45f};
        Mat4 runeM = Mat4::translate({0.0f, 0.01f, 0.0f}) *
                     Mat4::rotateY(params.animPhaseSec * 0.42f) *
                     Mat4::scale({modelH * 1.15f, 1.0f, modelH * 1.15f});
        drawFxQuad(runeM, fxCircleArcaneTex_, {0.0f, 0.0f}, {1.0f, 1.0f}, runeCol);
        dev_->setDepthWrite(true);
    }

    // 2. Hero 3D Model (HD PBR Skinned GLB or 12-bone FK fallback with equipped weapon & shield)
    if (gm && skinnedProg_) {
        dev_->useProgram(skinnedProg_);
        Mat4 ident = Mat4::identity();
        Vec3 studioLight = Vec3{0.42f, 0.72f, 0.56f}.normalized();
        if (auto* su = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
            su->vp = vp;
            su->lightVP = ident;
            su->mapParams = Vec4f{64.0f, 64.0f, 0.0f, 0.0f};   // useFog=0, useShadows=0
            su->sunDir = Vec4f{studioLight.x, studioLight.y, studioLight.z, 0.0f};
            su->camPos = Vec4f{eyePos.x, eyePos.y, eyePos.z, 0.0f};
            su->fogColor = Vec4f{0.06f, 0.05f, 0.05f, 0.0f};
        }
        dev_->setTextureUnit(2, 0);
        dev_->setTextureUnit(3, 0);
        Mat4 modelM = Mat4::translate({0.0f, -minY, 0.0f}) * Mat4::rotateY(params.yawRad);
        float emissive = 0.03f;
        float previewPhase = params.animPhaseSec;
        if (params.anim == AnimState::Attack || params.anim == AnimState::AttackCrit) {
            const float clipDur = gm->cpu ? gm->cpu->clipDurationFor(params.anim) : 0.0f;
            if (clipDur > 1e-4f) previewPhase = std::fmod(previewPhase, clipDur);
        }
        const bool dynamicWeps = params.hasEquipmentSlots && (gm->bodyEbo != 0);
        const bool modularArmor = dynamicWeps && hdArmorModels_.contains("base_humanoid");
        SkeletonSocketCache sockets;
        if (modularArmor) {
            evaluateSkinnedSockets(*gm, params.anim, previewPhase, AnimState::Idle, 0.0f, 1.0f, nullptr, sockets);
            if (sockets.valid) {
                drawModularHeroArmorHd(modelM, sockets, params.armorVisuals, params.tint, params.hideHelm,
                                       0.0f, 0.0f, {1.0f, 0.85f, 0.3f, 1.0f}, false);
            }
        } else {
            drawSkinnedModel(*gm, modelM, params.anim, previewPhase, params.tint, 0.06f, emissive,
                             AnimState::Idle, 0.0f, 1.0f, 0.0f, nullptr, 0.0f, {1.0f, 0.85f, 0.3f, 1.0f},
                             dynamicWeps, dynamicWeps ? &sockets : nullptr);
        }
        if (dynamicWeps && sockets.valid) {
            drawEquippedWeaponsHd(modelM, sockets, params.weaponsUnsheathed,
                                  params.mainHandWeaponType, params.mainHandHandedness, params.mainHandItemId,
                                  params.hasWeaponEnchant, params.weaponEnchantGlow,
                                  params.offHandWeaponType, params.offHandHandedness, params.offHandItemId,
                                  params.hasShield, params.hasOffHandEnchant, params.offHandEnchantGlow,
                                  0.0f, 0.0f, {1.0f, 0.85f, 0.3f, 1.0f}, false);
        }
    } else if (entityProg_) {
        dev_->useProgram(entityProg_);
        if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = vp;
        Mat4 rootWorld = Mat4::rotateY(params.yawRad);
        const auto& rig = SkeletonSystem::HumanoidRig(params.isHero);
        float previewPhase = params.animPhaseSec * 2.4f;
        if (params.anim == AnimState::Attack || params.anim == AnimState::AttackCrit) {
            previewPhase = std::fmod(params.animPhaseSec, 1.0f);
        }
        auto skel = SkeletonSystem::EvaluateHumanoid(rootWorld, params.anim, previewPhase, params.isHero);
        for (int b = 0; b < kBoneCount; ++b) {
            if (rig[b].isWeapon) continue;
            Color4 col = rig[b].isAccent
                ? Color4{1.0f, 0.84f, 0.28f, 1.0f}
                : Color4{params.tint.r * rig[b].tintScale, params.tint.g * rig[b].tintScale, params.tint.b * rig[b].tintScale, 1.0f};
            drawMesh(boneCubeMesh_, skel.segmentWorld[b], col, 0.0f);
        }
        drawFallbackWeapons(skel.jointWorld[kBoneWeapon], skel.jointWorld[kBoneForearmL],
                            skel.jointWorld[kBoneSpine], skel.jointWorld[kBonePelvis],
                            params.isHero, params.hasEquipmentSlots, params.weaponVisualKind,
                            params.mainHandWeaponType, params.mainHandHandedness, params.hasWeaponEnchant, params.weaponEnchantGlow,
                            params.offHandWeaponType, params.hasShield, params.hasOffHandEnchant, params.offHandEnchantGlow,
                            params.weaponsUnsheathed, 0.0f);
    }

    dev_->endPass();
    frameStats_ = savedStats;
}

void SceneRenderer::ensureModelPreviewFramebuffer(int width, int height) {
    width = std::clamp(width, 96, 1024);
    height = std::clamp(height, 96, 1024);
    if (modelPreviewFbo_ != 0 && modelPreviewW_ == width && modelPreviewH_ == height) return;
    if (modelPreviewFbo_) {
        dev_->destroyRenderTarget(modelPreviewFbo_);
        modelPreviewFbo_ = 0;
        modelPreviewColorTex_ = 0;
    }
    modelPreviewFbo_ = dev_->createRenderTarget(width, height);
    if (!modelPreviewFbo_) {
        Logger::Instance().error("RenderCore", "Model preview framebuffer creation failed ({}x{})", width, height);
        modelPreviewW_ = modelPreviewH_ = 0;
        return;
    }
    modelPreviewColorTex_ = dev_->renderTargetTexture(modelPreviewFbo_);
    modelPreviewW_ = width;
    modelPreviewH_ = height;
}

void SceneRenderer::drawPreviewModelContent(const std::string& modelKind, float yawRad, float pitchRad, float zoom,
                                            Color4 tint, float aspect) {
    const GpuSkinnedModel* gm = nullptr;
    const Mesh* customMesh = nullptr;
    bool rigidOnly = false;
    if (auto wit = hdWeaponModels_.find(modelKind); wit != hdWeaponModels_.end()) {
        gm = &wit->second;
        rigidOnly = true;
    } else if (auto mit = hdModels_.find(modelKind); mit != hdModels_.end()) {
        gm = &mit->second;
    } else if (auto cit = customMeshes_.find(modelKind); cit != customMeshes_.end()) {
        customMesh = &cit->second;
    }

    float minY = 0.0f, maxY = 1.85f, cx = 0.0f, cz = 0.0f, spanXZ = 1.85f;
    if (gm && gm->cpu) {
        float minX = 1e9f, maxX = -1e9f, minZ = 1e9f, maxZ = -1e9f;
        float yLo = 1e9f, yHi = -1e9f;
        for (const auto& v : gm->cpu->vertices) {
            minX = std::min(minX, v.px); maxX = std::max(maxX, v.px);
            yLo = std::min(yLo, v.py);   yHi = std::max(yHi, v.py);
            minZ = std::min(minZ, v.pz); maxZ = std::max(maxZ, v.pz);
        }
        if (!gm->cpu->vertices.empty() && yHi > yLo) {
            minY = yLo; maxY = yHi;
            cx = (minX + maxX) * 0.5f;
            cz = (minZ + maxZ) * 0.5f;
            spanXZ = std::max(maxX - minX, maxZ - minZ);
        } else {
            minY = gm->cpu->boundsMinY;
            maxY = gm->cpu->boundsMaxY;
        }
        if (gm->cpu->jointNodes.empty() || gm->cpu->clips.empty()) rigidOnly = true;
    }
    if (customMesh) {
        minY = -0.8f; maxY = 0.8f; spanXZ = 1.6f;
    }

    const float rawH = std::max(0.05f, maxY - minY);
    const float modelH = std::clamp(std::max(rawH, spanXZ), 0.35f, 40.0f);
    const float fov = 0.58f;
    const float zMul = std::clamp(zoom, 0.25f, 4.0f);
    const float camDist = (modelH * 0.78f) / std::tan(fov * 0.5f) * zMul;
    const Vec3 lookTarget{0.0f, modelH * 0.48f, 0.0f};
    const Vec3 eye{0.0f, modelH * 0.72f, std::max(1.2f, camDist)};
    const Mat4 finalVp = Mat4::perspective(fov, aspect, 0.02f, std::max(80.0f, camDist * 6.0f)) *
                         Mat4::lookAt(eye, lookTarget, {0.0f, 1.0f, 0.0f});

    if (entityProg_) {
        dev_->useProgram(entityProg_);
        if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = finalVp;
        Mat4 pedM = Mat4::translate({0.0f, -0.055f, 0.0f}) * Mat4::scale({modelH * 0.45f, 0.09f, modelH * 0.45f});
        drawMesh(beamCylinderMesh_, pedM, {0.14f, 0.11f, 0.09f, 1.0f}, 0.12f);
        Mat4 trimM = Mat4::translate({0.0f, -0.005f, 0.0f}) * Mat4::scale({modelH * 0.47f, 1.0f, modelH * 0.47f});
        drawMesh(ringMesh_, trimM, {0.82f, 0.64f, 0.28f, 0.92f}, 0.65f);
    }

    const float cy = (minY + maxY) * 0.5f;
    Mat4 modelM = Mat4::translate({0.0f, modelH * 0.5f, 0.0f}) *
                  Mat4::rotateY(yawRad) * Mat4::rotateX(pitchRad) *
                  Mat4::translate({-cx, -cy, -cz});
    if (customMesh) {
        drawMesh(*customMesh, modelM, tint, 0.04f);
    } else if (gm && skinnedProg_) {
        dev_->useProgram(skinnedProg_);
        Vec3 studioLight = Vec3{0.42f, 0.72f, 0.56f}.normalized();
        if (auto* su = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
            su->vp = finalVp;
            su->lightVP = Mat4::identity();
            su->mapParams = Vec4f{64.0f, 64.0f, 0.0f, 0.0f};
            su->sunDir = Vec4f{studioLight.x, studioLight.y, studioLight.z, 0.0f};
            su->camPos = Vec4f{eye.x, eye.y, eye.z, 0.0f};
            su->fogColor = Vec4f{0.06f, 0.05f, 0.05f, 0.0f};
        }
        dev_->setTextureUnit(2, 0);
        dev_->setTextureUnit(3, 0);
        if (rigidOnly) {
            drawRigidSkinnedModel(*gm, modelM, tint, 0.35f, 0.04f);
        } else {
            drawSkinnedModel(*gm, modelM, AnimState::Idle, 0.0f, tint, 0.35f, 0.04f);
        }
    }
}

void SceneRenderer::renderModelPreview(const std::string& modelKind, float yawRad, float pitchRad, float zoom,
                                       Color4 tint, int width, int height) {
    if (!initialized_ || !dev_) return;
    ensureModelPreviewFramebuffer(width, height);
    if (!modelPreviewFbo_) return;
    const RenderFrameStats savedStats = frameStats_;

    PassDesc pass;
    pass.target = modelPreviewFbo_;
    pass.width = modelPreviewW_;
    pass.height = modelPreviewH_;
    pass.clearColor = true;
    pass.color[0] = 0.055f; pass.color[1] = 0.048f; pass.color[2] = 0.044f; pass.color[3] = 1.0f;
    pass.clearDepth = true;
    if (!dev_->beginPass(pass)) return;

    const float aspect = static_cast<float>(modelPreviewW_) / static_cast<float>(std::max(1, modelPreviewH_));
    drawPreviewModelContent(modelKind, yawRad, pitchRad, zoom, tint, aspect);
    dev_->endPass();
    frameStats_ = savedStats;
}

void SceneRenderer::tickEditorEffects(float dt) {
    spellVfx_.update(std::clamp(dt, 0.0f, 0.1f));
    vfxTickedExternally_ = true;
}

bool SceneRenderer::previewHasHdModel(std::string_view modelKind) const {
    if (modelKind.empty()) return false;
    if (hdWeaponModels_.contains(std::string(modelKind))) return true;
    if (hdModels_.contains(std::string(modelKind))) return true;
    if (customMeshes_.contains(std::string(modelKind))) return true;
    return false;
}

void SceneRenderer::uploadTerrain(const TerrainMap& terrain) {
    struct TerrainVert {
        float px, py, pz;
        float nx, ny, nz;
        float s0, s1, s2, s3;
        float s4, s5, s6, s7;
        float walkable;
        float blight;
    };
    static_assert(sizeof(TerrainVert) == 64, "TerrainVert must match VertexFormat::Terrain (64 B)");
    static_assert(offsetof(TerrainVert, s0) == 24 && offsetof(TerrainVert, s4) == 40 &&
                  offsetof(TerrainVert, walkable) == 56 && offsetof(TerrainVert, blight) == 60,
                  "TerrainVert layout mismatch");

    for (auto& c : terrainChunks_) {
        if (c.vbo) dev_->destroyVertexBuffer(c.vbo);
        if (c.ebo) dev_->destroyIndexBuffer(c.ebo);
        if (c.lod2Ebo) dev_->destroyIndexBuffer(c.lod2Ebo);
    }
    terrainChunks_.clear();
    lastFogUploadTick_ = UINT64_MAX;
    lastFogUploadRev_ = 0;
    minimapBaseDirty_ = true;
    doodadSpatialDirty_ = true;
    terrainMinY_ = 1e9f;
    terrainMaxY_ = -1e9f;

    const int32_t w = terrain.width();
    const int32_t h = terrain.height();
    constexpr int32_t kChunkTiles = 32;
    const int32_t chunksX = (w + kChunkTiles - 1) / kChunkTiles;
    const int32_t chunksY = (h + kChunkTiles - 1) / kChunkTiles;
    terrainW_ = w;
    terrainH_ = h;
    terrainChunksX_ = chunksX;
    terrainChunksY_ = chunksY;
    terrainChunks_.reserve(static_cast<std::size_t>(chunksX * chunksY));

    dev_->beginResourceUploadBatch();

    std::vector<TerrainVert> verts;
    std::vector<uint32_t> indices;
    std::vector<uint32_t> lod2Indices;
    verts.reserve(static_cast<std::size_t>((kChunkTiles + 1) * (kChunkTiles + 1)));
    indices.reserve(static_cast<std::size_t>(kChunkTiles * kChunkTiles * 6));
    lod2Indices.reserve(static_cast<std::size_t>((kChunkTiles / 2) * (kChunkTiles / 2) * 6));

    for (int32_t cy = 0; cy < chunksY; ++cy) {
        const int32_t y0 = cy * kChunkTiles;
        const int32_t y1 = std::min(h, y0 + kChunkTiles);
        const int32_t ch = y1 - y0;
        for (int32_t cx = 0; cx < chunksX; ++cx) {
            const int32_t x0 = cx * kChunkTiles;
            const int32_t x1 = std::min(w, x0 + kChunkTiles);
            const int32_t cw = x1 - x0;

            verts.clear();
            float minY = 1e9f;
            float maxY = -1e9f;
            for (int32_t ly = 0; ly <= ch; ++ly) {
                const int32_t gy = y0 + ly;
                const int32_t ty = std::clamp(gy, 0, h - 1);
                for (int32_t lx = 0; lx <= cw; ++lx) {
                    const int32_t gx = x0 + lx;
                    const int32_t tx = std::clamp(gx, 0, w - 1);
                    float hv = terrain.heightAtTile(tx, ty);
                    minY = std::min(minY, hv);
                    maxY = std::max(maxY, hv);
                    float hL = terrain.heightAtTile(tx - 1, ty);
                    float hR = terrain.heightAtTile(tx + 1, ty);
                    float hD = terrain.heightAtTile(tx, ty - 1);
                    float hU = terrain.heightAtTile(tx, ty + 1);
                    Vec3 n = Vec3{hL - hR, 2.0f, hD - hU}.normalized();
                    auto sp = terrain.splatAt(tx, ty);
                    verts.push_back({
                        static_cast<float>(gx), hv, static_cast<float>(gy),
                        n.x, n.y, n.z,
                        sp[0] / 255.0f, sp[1] / 255.0f, sp[2] / 255.0f, sp[3] / 255.0f,
                        sp[4] / 255.0f, sp[5] / 255.0f, sp[6] / 255.0f, sp[7] / 255.0f,
                        terrain.isWalkable(tx, ty) ? 1.0f : 0.0f,
                        terrain.blightAt(tx, ty) ? 1.0f : 0.0f
                    });
                }
            }

            indices.clear();
            const uint32_t stride = static_cast<uint32_t>(cw + 1);
            for (int32_t ly = 0; ly < ch; ++ly) {
                for (int32_t lx = 0; lx < cw; ++lx) {
                    uint32_t i00 = static_cast<uint32_t>(ly) * stride + static_cast<uint32_t>(lx);
                    uint32_t i10 = i00 + 1;
                    uint32_t i01 = i00 + stride;
                    uint32_t i11 = i01 + 1;
                    indices.insert(indices.end(), {i00, i01, i10, i10, i01, i11});
                }
            }

            lod2Indices.clear();
            if (cw >= 4 && ch >= 4 && (cw % 2 == 0) && (ch % 2 == 0)) {
                for (int32_t ly = 0; ly < ch; ly += 2) {
                    for (int32_t lx = 0; lx < cw; lx += 2) {
                        uint32_t i00 = static_cast<uint32_t>(ly) * stride + static_cast<uint32_t>(lx);
                        uint32_t i10 = i00 + 2;
                        uint32_t i01 = i00 + stride * 2;
                        uint32_t i11 = i01 + 2;
                        lod2Indices.insert(lod2Indices.end(), {i00, i01, i10, i10, i01, i11});
                    }
                }
            }

            TerrainChunk chunk;
            chunk.aabbMin = {static_cast<float>(x0), minY - 0.5f, static_cast<float>(y0)};
            chunk.aabbMax = {static_cast<float>(x1), maxY + 0.5f, static_cast<float>(y1)};
            chunk.center = (chunk.aabbMin + chunk.aabbMax) * 0.5f;
            chunk.indexCount = static_cast<int32_t>(indices.size());
            chunk.lod2IndexCount = static_cast<int32_t>(lod2Indices.size());
            chunk.vbo = dev_->createVertexBuffer(VertexFormat::Terrain, verts.data(), verts.size() * sizeof(TerrainVert));
            chunk.ebo = dev_->createIndexBuffer(indices.data(), indices.size() * sizeof(uint32_t));
            if (!lod2Indices.empty()) {
                chunk.lod2Ebo = dev_->createIndexBuffer(lod2Indices.data(), lod2Indices.size() * sizeof(uint32_t));
            }
            terrainMinY_ = std::min(terrainMinY_, chunk.aabbMin.y);
            terrainMaxY_ = std::max(terrainMaxY_, chunk.aabbMax.y);
            terrainChunks_.push_back(chunk);
        }
    }
    if (terrainMinY_ > terrainMaxY_) {
        terrainMinY_ = -8.0f;
        terrainMaxY_ = 16.0f;
    }
    dev_->endResourceUploadBatch();
}

void SceneRenderer::uploadTerrainRegion(const TerrainMap& terrain, float minWorldX, float minWorldY, float maxWorldX, float maxWorldY) {
    const int32_t w = terrain.width();
    const int32_t h = terrain.height();
    constexpr int32_t kChunkTiles = 32;
    if (w != terrainW_ || h != terrainH_ || terrainChunks_.empty() ||
        static_cast<int32_t>(terrainChunks_.size()) != terrainChunksX_ * terrainChunksY_) {
        uploadTerrain(terrain);
        return;
    }
    struct TerrainVert {
        float px, py, pz;
        float nx, ny, nz;
        float s0, s1, s2, s3;
        float s4, s5, s6, s7;
        float walkable;
        float blight;
    };
    // Pad by 1 tile on every side because vertex normals read neighbor tiles (tx +- 1, ty +- 1).
    const int32_t minTx = std::clamp(static_cast<int32_t>(std::floor(minWorldX)) - 1, 0, w - 1);
    const int32_t maxTx = std::clamp(static_cast<int32_t>(std::ceil(maxWorldX)) + 1, 0, w - 1);
    const int32_t minTy = std::clamp(static_cast<int32_t>(std::floor(minWorldY)) - 1, 0, h - 1);
    const int32_t maxTy = std::clamp(static_cast<int32_t>(std::ceil(maxWorldY)) + 1, 0, h - 1);
    const int32_t cx0 = std::clamp(minTx / kChunkTiles, 0, terrainChunksX_ - 1);
    const int32_t cx1 = std::clamp(maxTx / kChunkTiles, 0, terrainChunksX_ - 1);
    const int32_t cy0 = std::clamp(minTy / kChunkTiles, 0, terrainChunksY_ - 1);
    const int32_t cy1 = std::clamp(maxTy / kChunkTiles, 0, terrainChunksY_ - 1);

    std::vector<TerrainVert> verts;
    verts.reserve(static_cast<std::size_t>((kChunkTiles + 1) * (kChunkTiles + 1)));

    dev_->beginResourceUploadBatch();
    for (int32_t cy = cy0; cy <= cy1; ++cy) {
        const int32_t y0 = cy * kChunkTiles;
        const int32_t y1 = std::min(h, y0 + kChunkTiles);
        const int32_t ch = y1 - y0;
        for (int32_t cx = cx0; cx <= cx1; ++cx) {
            const int32_t x0 = cx * kChunkTiles;
            const int32_t x1 = std::min(w, x0 + kChunkTiles);
            const int32_t cw = x1 - x0;

            verts.clear();
            float minY = 1e9f;
            float maxY = -1e9f;
            for (int32_t ly = 0; ly <= ch; ++ly) {
                const int32_t gy = y0 + ly;
                const int32_t ty = std::clamp(gy, 0, h - 1);
                for (int32_t lx = 0; lx <= cw; ++lx) {
                    const int32_t gx = x0 + lx;
                    const int32_t tx = std::clamp(gx, 0, w - 1);
                    float hv = terrain.heightAtTile(tx, ty);
                    minY = std::min(minY, hv);
                    maxY = std::max(maxY, hv);
                    float hL = terrain.heightAtTile(tx - 1, ty);
                    float hR = terrain.heightAtTile(tx + 1, ty);
                    float hD = terrain.heightAtTile(tx, ty - 1);
                    float hU = terrain.heightAtTile(tx, ty + 1);
                    Vec3 n = Vec3{hL - hR, 2.0f, hD - hU}.normalized();
                    auto sp = terrain.splatAt(tx, ty);
                    verts.push_back({
                        static_cast<float>(gx), hv, static_cast<float>(gy),
                        n.x, n.y, n.z,
                        sp[0] / 255.0f, sp[1] / 255.0f, sp[2] / 255.0f, sp[3] / 255.0f,
                        sp[4] / 255.0f, sp[5] / 255.0f, sp[6] / 255.0f, sp[7] / 255.0f,
                        terrain.isWalkable(tx, ty) ? 1.0f : 0.0f,
                        terrain.blightAt(tx, ty) ? 1.0f : 0.0f
                    });
                }
            }
            auto& chunk = terrainChunks_[static_cast<std::size_t>(cy * terrainChunksX_ + cx)];
            if (chunk.vbo) dev_->destroyVertexBuffer(chunk.vbo);
            chunk.vbo = dev_->createVertexBuffer(VertexFormat::Terrain, verts.data(), verts.size() * sizeof(TerrainVert));
            chunk.aabbMin = {static_cast<float>(x0), minY - 0.5f, static_cast<float>(y0)};
            chunk.aabbMax = {static_cast<float>(x1), maxY + 0.5f, static_cast<float>(y1)};
            chunk.center = (chunk.aabbMin + chunk.aabbMax) * 0.5f;
        }
    }
    dev_->endResourceUploadBatch();
    minimapBaseDirty_ = true;
    doodadSpatialDirty_ = true;
}

void SceneRenderer::syncDoodadSpatialIndex(const TerrainMap& terrain) {
    const auto& doodads = terrain.doodads();
    const int32_t w = std::max(1, terrain.width());
    const int32_t h = std::max(1, terrain.height());

    // Fast signature catches editor add/remove/move/rotate/scale/kind edits, vector reallocations,
    // and HD pack / custom mesh reloads so cached pointers never dangle.
    uint64_t sig = 14695981039346656037ULL;
    auto mix = [&sig](uint64_t v) { sig ^= v; sig *= 1099511628211ULL; };
    mix(static_cast<uint64_t>(w));
    mix(static_cast<uint64_t>(h));
    mix(static_cast<uint64_t>(doodads.size()));
    mix(static_cast<uint64_t>(reinterpret_cast<std::uintptr_t>(doodads.data())));
    mix(static_cast<uint64_t>(hdModels_.size()));
    mix(static_cast<uint64_t>(customMeshes_.size()));
    for (const auto& d : doodads) {
        mix(static_cast<uint64_t>(std::llround(d.x * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.y * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.scale * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.yaw * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.pitch * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.roll * 64.0f)));
        mix(static_cast<uint64_t>(std::llround(d.heightOffset * 256.0f)));
        mix(static_cast<uint64_t>(d.alignToSlope ? 1ULL : 0ULL));
        mix(static_cast<uint64_t>(d.kind.size()) | (d.castsShadow ? 0x10000ULL : 0ULL));
        if (!d.kind.empty()) {
            mix(static_cast<uint64_t>(static_cast<unsigned char>(d.kind.front())) |
                (static_cast<uint64_t>(static_cast<unsigned char>(d.kind.back())) << 8));
        }
    }

    constexpr int32_t kChunkTiles = 32;
    const int32_t cxCount = (w + kChunkTiles - 1) / kChunkTiles;
    const int32_t cyCount = (h + kChunkTiles - 1) / kChunkTiles;
    if (!doodadSpatialDirty_ && sig == doodadSpatialSig_ &&
        doodadChunksX_ == cxCount && doodadChunksY_ == cyCount &&
        static_cast<int32_t>(doodadChunks_.size()) == cxCount * cyCount) {
        return;
    }

    doodadSpatialSig_ = sig;
    doodadSpatialDirty_ = false;
    doodadPoseCache_.clear();
    doodadChunksX_ = cxCount;
    doodadChunksY_ = cyCount;
    doodadChunks_.assign(static_cast<std::size_t>(cxCount * cyCount), {});
    for (auto& ch : doodadChunks_) {
        ch.aabbMin = {1e9f, 1e9f, 1e9f};
        ch.aabbMax = {-1e9f, -1e9f, -1e9f};
    }

    const float ts = std::max(0.01f, terrain.tileSize());
    const float chunkWorld = static_cast<float>(kChunkTiles) * ts;
    for (const auto& d : doodads) {
        const int32_t cx = std::clamp(static_cast<int32_t>(std::floor(d.x / chunkWorld)), 0, cxCount - 1);
        const int32_t cy = std::clamp(static_cast<int32_t>(std::floor(d.y / chunkWorld)), 0, cyCount - 1);
        auto& chunk = doodadChunks_[static_cast<std::size_t>(cy * cxCount + cx)];

        DoodadSpatialEntry entry;
        entry.src = &d;
        entry.y = terrain.sampleHeight(d.x, d.y) + d.heightOffset;
        float slopePitch = 0.0f, slopeRoll = 0.0f;
        if (d.alignToSlope) {
            constexpr float kEps = 0.5f;
            const float dhdx = (terrain.sampleHeight(d.x + kEps, d.y) - terrain.sampleHeight(d.x - kEps, d.y)) / (2.0f * kEps);
            const float dhdz = (terrain.sampleHeight(d.x, d.y + kEps) - terrain.sampleHeight(d.x, d.y - kEps)) / (2.0f * kEps);
            slopePitch = std::clamp(std::atan(-dhdz) * 0.85f, -0.6f, 0.6f);
            slopeRoll = std::clamp(std::atan(dhdx) * 0.85f, -0.6f, 0.6f);
        }
        entry.worldMat = Mat4::translate({d.x, entry.y, d.y}) *
                         Mat4::rotateX(slopePitch) * Mat4::rotateZ(slopeRoll) *
                         Mat4::rotateY(d.yaw) * Mat4::rotateX(d.pitch) * Mat4::rotateZ(d.roll) *
                         Mat4::scale({d.scale, d.scale, d.scale});
        if (auto cit = customMeshes_.find(d.kind); cit != customMeshes_.end()) {
            entry.customMesh = &cit->second;
        } else {
            entry.hdModel = resolveDoodadHdModel(d);
        }
        entry.isRock = (d.kind == "rock");
        entry.castsShadow = d.castsShadow;

        const float rad = 3.4f * d.scale;
        const Vec3 center{d.x, entry.y + 2.2f * d.scale, d.y};
        chunk.aabbMin.x = std::min(chunk.aabbMin.x, center.x - rad);
        chunk.aabbMin.y = std::min(chunk.aabbMin.y, center.y - rad);
        chunk.aabbMin.z = std::min(chunk.aabbMin.z, center.z - rad);
        chunk.aabbMax.x = std::max(chunk.aabbMax.x, center.x + rad);
        chunk.aabbMax.y = std::max(chunk.aabbMax.y, center.y + rad);
        chunk.aabbMax.z = std::max(chunk.aabbMax.z, center.z + rad);
        chunk.entries.push_back(entry);
    }
}

const Mat4* SceneRenderer::evaluateDoodadQuantizedPose(const GpuSkinnedModel& gm, float phaseSec) {
    if (!gm.cpu) return nullptr;
    float dur = gm.cpu->clipDurationFor(AnimState::Idle);
    if (dur <= 1e-3f) dur = 4.5f;
    float wrapped = std::fmod(phaseSec, dur);
    if (wrapped < 0.0f) wrapped += dur;
    const int32_t bucket = std::clamp(static_cast<int32_t>((wrapped / dur) * static_cast<float>(kDoodadPhaseBuckets)),
                                      0, kDoodadPhaseBuckets - 1);
    auto& slot = doodadPoseCache_[&gm].slots[static_cast<std::size_t>(bucket)];
    if (slot.frameId != renderFrameCounter_) {
        const float qPhase = (static_cast<float>(bucket) + 0.5f) * (dur / static_cast<float>(kDoodadPhaseBuckets));
        gm.cpu->evaluateSkinMatrices(AnimState::Idle, qPhase, slot.joints.data(), nullptr);
        slot.frameId = renderFrameCounter_;
    }
    return slot.joints.data();
}

void SceneRenderer::uploadFogTexture(const RenderSnapshot& snap) {
    if (!dev_ || snap.fogOfWar.empty() || snap.mapWidth <= 0 || snap.mapHeight <= 0) return;
    const std::size_t expected = static_cast<std::size_t>(snap.mapWidth) * static_cast<std::size_t>(snap.mapHeight);
    if (snap.fogOfWar.size() < expected) return; // Short buffer: uploading it would read past the end.
    if (fogTex_ && fogTexW_ == snap.mapWidth && fogTexH_ == snap.mapHeight &&
        ((snap.fogOfWar.revision != 0 && lastFogUploadRev_ == snap.fogOfWar.revision) ||
         lastFogUploadTick_ == snap.tick)) {
        return; // Skip redundant GPU upload when fog revision or sim tick is unchanged
    }
    // Single-channel R8_UNORM fog texture: GPU samples .r identically, avoids 4x CPU RGBA expansion & cuts bandwidth 75%.
    if (!fogTex_) {
        fogTex_ = dev_->createTexture(snap.mapWidth, snap.mapHeight, snap.fogOfWar.data(),
                                      SamplerKind::LinearClamp, false, rhi::TextureFormat::R8);
    } else {
        fogTex_ = dev_->updateTexture(fogTex_, snap.mapWidth, snap.mapHeight, snap.fogOfWar.data());
    }
    fogTexW_ = snap.mapWidth;
    fogTexH_ = snap.mapHeight;
    lastFogUploadTick_ = snap.tick;
    lastFogUploadRev_ = snap.fogOfWar.revision;
}

bool SceneRenderer::isUnitInHitStop(EntityHandle h) const noexcept {
    if (!h.valid()) return false;
    auto it = unitHitStops_.find(h.pack());
    return it != unitHitStops_.end() && it->second.remainSec > 1e-4f;
}

float SceneRenderer::unitHitStopRemainSec(EntityHandle h) const noexcept {
    if (!h.valid()) return 0.0f;
    auto it = unitHitStops_.find(h.pack());
    return (it != unitHitStops_.end()) ? std::max(0.0f, it->second.remainSec) : 0.0f;
}

void SceneRenderer::consumeVisualEvents(const std::vector<VisualEvent>& events, float frameDt) {
    const float safeDt = std::clamp(frameDt, 0.0f, 0.1f);
    for (auto it = unitHitStops_.begin(); it != unitHitStops_.end();) {
        it->second.remainSec -= safeDt;
        it->second.jitterPhase += safeDt;
        if (it->second.remainSec <= 0.0f) it = unitHitStops_.erase(it);
        else ++it;
    }

    auto triggerHitStop = [&](EntityHandle unitH, float durSec, float jitterAmp) {
        if (!unitH.valid() || durSec <= 0.0f) return;
        auto& hs = unitHitStops_[unitH.pack()];
        if (durSec > hs.remainSec) {
            hs.remainSec = durSec;
            hs.totalSec = durSec;
        }
        hs.jitterAmp = std::max(hs.jitterAmp, jitterAmp);
    };

    for (const auto& ev : events) {
        if (ev.kind == VisualEventKind::FloatingText) {
            ActiveFloatingText ft;
            ft.worldPos = {ev.pos.x, ev.height, ev.pos.y};
            ft.text = ev.textOrFx;
            ft.color = ev.color;
            ft.age = 0.0f;

            const std::string_view sv(ft.text);
            ft.isCrit = ev.isCrit ||
                        (sv.find("暴击") != std::string_view::npos ||
                         sv.find("碾压") != std::string_view::npos ||
                         sv.find("斩杀") != std::string_view::npos ||
                         sv.find("满星") != std::string_view::npos);
            ft.isHeal = (!sv.empty() && sv.front() == '+') ||
                        (sv.find("治疗") != std::string_view::npos) ||
                        (sv.find("回血") != std::string_view::npos);
            ft.isDeflect = (sv.find("闪避") != std::string_view::npos ||
                            sv.find("招架") != std::string_view::npos ||
                            sv.find("格挡") != std::string_view::npos ||
                            sv.find("未命中") != std::string_view::npos ||
                            sv.find("偏斜") != std::string_view::npos ||
                            sv.find("免疫") != std::string_view::npos ||
                            sv.find("吸收") != std::string_view::npos);

            // Deterministic lateral scatter so stacked combat numbers fan out cleanly instead of overlapping.
            const uint32_t h = static_cast<uint32_t>(floatingTexts_.size() * 2654435761u) ^
                               static_cast<uint32_t>(std::lround(ev.pos.x * 13.0f) * 374761393u) ^
                               static_cast<uint32_t>(ft.text.size() * 668265263u);
            const float angle = static_cast<float>(h & 0xFFu) * (kCamTwoPi / 256.0f);
            if (ft.isCrit) {
                ft.lifetime = 1.60f;
                ft.baseScale = 2.0f; // WoW crit numbers settle at 2x normal font size
                ft.velY = 3.25f;
                ft.gravity = 5.2f;
                ft.velX = std::cos(angle) * 0.55f;
                ft.velZ = std::sin(angle) * 0.55f;
            } else if (ft.isHeal) {
                ft.lifetime = 1.40f;
                ft.baseScale = 1.06f;
                ft.velY = 1.45f;
                ft.gravity = 0.6f;
                ft.velX = std::cos(angle) * 0.42f;
                ft.velZ = std::sin(angle) * 0.42f;
            } else if (ft.isDeflect) {
                ft.lifetime = 1.25f;
                ft.baseScale = 0.94f;
                ft.velY = 1.80f;
                ft.gravity = 2.8f;
                ft.velX = std::cos(angle) * 0.85f;
                ft.velZ = std::sin(angle) * 0.85f;
            } else {
                ft.lifetime = 1.32f;
                ft.baseScale = 1.0f;
                ft.velY = 2.05f;
                ft.gravity = 2.6f;
                ft.velX = std::cos(angle) * 0.32f;
                ft.velZ = std::sin(angle) * 0.32f;
            }
            floatingTexts_.push_back(std::move(ft));
        } else if (ev.kind == VisualEventKind::AttackSwing) {
            spellVfx_.spawnSlashArc({ev.pos.x, ev.height, ev.pos.y}, ev.yaw, ev.radius, ev.color,
                                    ev.isCrit, ev.isHeavy, ev.textOrFx);
            if (ev.targetUnit.valid()) {
                if (ev.textOrFx == "slash_spin") {
                    // Spin/Whirlwind skills never freeze the moving caster; give victims a crisp micro-stagger
                    triggerHitStop(ev.targetUnit, ev.isCrit ? 0.040f : 0.028f, ev.isCrit ? 0.045f : 0.028f);
                } else if (ev.textOrFx == "slash_cross") {
                    triggerHitStop(ev.sourceUnit, 0.082f, 0.0f);
                    triggerHitStop(ev.targetUnit, 0.092f, 0.070f);
                } else if (ev.isCrit || ev.isHeavy) {
                    triggerHitStop(ev.sourceUnit, ev.isCrit ? 0.075f : 0.038f, 0.0f);
                    triggerHitStop(ev.targetUnit, ev.isCrit ? 0.085f : 0.042f, ev.isCrit ? 0.065f : 0.035f);
                }
            }
        } else if (ev.kind == VisualEventKind::EffectBurst || ev.kind == VisualEventKind::UnitDied) {
            float rad = ev.kind == VisualEventKind::UnitDied ? 1.6f : ev.radius;
            if (ev.textOrFx == "proc_sheen") {
                spellVfx_.spawnColoredBurst(ev.textOrFx, {ev.pos.x, ev.height, ev.pos.y}, ev.color, rad);
            } else {
                spellVfx_.spawn(ev.textOrFx, {ev.pos.x, ev.height, ev.pos.y}, ev.school, rad);
            }
            if (ev.kind == VisualEventKind::EffectBurst && (ev.isCrit || ev.isHeavy) &&
                (ev.textOrFx == "melee_crit_spark" || ev.textOrFx == "melee_heavy_spark")) {
                if (ev.sourceUnit.valid()) {
                    triggerHitStop(ev.sourceUnit, ev.isCrit ? 0.075f : 0.038f, 0.0f);
                }
                triggerHitStop(ev.targetUnit, ev.isCrit ? 0.085f : 0.042f, ev.isCrit ? 0.065f : 0.035f);
            }
            if (hdPack_.isLoaded() && activeVfxSprites_.size() < 48) {
                std::string fxKey = ev.kind == VisualEventKind::UnitDied ? "death" : ev.textOrFx;
                if (!hdPack_.resolveVfxSheetPath(fxKey).empty()) {
                    if (fxKey == "blood_pool") {
                        // Persistent pool pulse: refresh an existing pool sprite in place (no stacking or 0.5s gap flicker).
                        bool refreshedPool = false;
                        for (auto& sp : activeVfxSprites_) {
                            if (sp.vfxKind != "blood_pool") continue;
                            const float dx = sp.worldPos.x - ev.pos.x, dz = sp.worldPos.z - ev.pos.y;
                            if (dx * dx + dz * dz < 0.25f) {
                                sp.age = 0.0f;
                                sp.lifetime = 0.62f;
                                sp.radius = std::max(0.8f, rad);
                                refreshedPool = true;
                                break;
                            }
                        }
                        if (!refreshedPool) {
                            activeVfxSprites_.push_back({fxKey, {ev.pos.x, ev.height + 0.14f, ev.pos.y}, std::max(0.8f, rad), ev.color, 0.0f, 0.62f});
                        }
                    } else {
                        activeVfxSprites_.push_back({fxKey, {ev.pos.x, ev.height + 0.14f, ev.pos.y}, std::max(1.8f, rad * 1.15f), ev.color, 0.0f, 0.65f});
                    }
                }
            }
        }
    }

    for (std::size_t i = 0; i < activeVfxSprites_.size(); ) {
        activeVfxSprites_[i].age += frameDt;
        if (activeVfxSprites_[i].age >= activeVfxSprites_[i].lifetime) {
            activeVfxSprites_[i] = std::move(activeVfxSprites_.back());
            activeVfxSprites_.pop_back();
        } else {
            ++i;
        }
    }

    for (auto it = floatingTexts_.begin(); it != floatingTexts_.end();) {
        it->age += safeDt;
        it->worldPos.x += it->velX * safeDt;
        it->worldPos.y += it->velY * safeDt;
        it->worldPos.z += it->velZ * safeDt;
        it->velY = std::max(-0.45f, it->velY - it->gravity * safeDt);
        const float drag = std::exp(-2.6f * safeDt);
        it->velX *= drag;
        it->velZ *= drag;
        if (it->age >= it->lifetime) it = floatingTexts_.erase(it);
        else ++it;
    }
    if (vfxTickedExternally_) vfxTickedExternally_ = false;
    else spellVfx_.update(frameDt);
}

void SceneRenderer::drawMesh(const Mesh& m, const Mat4& model, Color4 color, float emissive) {
    if (!m.valid()) return;
    dev_->useProgram(entityProg_);
    if (auto* u = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) {
        u->model = model;
        u->color = Vec4f{color.r, color.g, color.b, color.a};
        u->params.x = emissive;
    }
    dev_->draw(m.vbo, m.ebo, m.indexCount);
    frameStats_.drawCalls++;
    frameStats_.triangles += static_cast<uint32_t>(m.indexCount / 3);
}

void SceneRenderer::flushEntityInstances(const Mesh& m, const Mat4& vp, std::vector<rhi::EntityInstanceData>& batch) {
    if (batch.empty()) return;
    if (!m.valid()) {
        batch.clear();
        return;
    }
    if (!entityInstancedProg_) {
        for (const auto& inst : batch) {
            drawMesh(m, inst.model, {inst.color.x, inst.color.y, inst.color.z, inst.color.w}, inst.params.x);
        }
        batch.clear();
        return;
    }
    dev_->useProgram(entityInstancedProg_);
    if (auto* u = static_cast<EntityInstancedUniforms*>(dev_->uniformData(entityInstancedProg_))) {
        u->vp = vp;
        u->camPos = {frameCamEye_.x, frameCamEye_.y, frameCamEye_.z, 1.0f};
    }
    dev_->drawInstanced(m.vbo, m.ebo, m.indexCount,
                        batch.data(), sizeof(rhi::EntityInstanceData),
                        static_cast<uint32_t>(batch.size()));
    frameStats_.drawCalls++;
    frameStats_.triangles += static_cast<uint32_t>(m.indexCount / 3) * static_cast<uint32_t>(batch.size());
    batch.clear();
}

void SceneRenderer::drawShadowCaster(const Mesh& m, const Mat4& model) {
    if (!m.valid()) return;
    dev_->useProgram(shadowProg_);
    if (auto* u = static_cast<ShadowUniforms*>(dev_->uniformData(shadowProg_))) u->model = model;
    dev_->draw(m.vbo, m.ebo, m.indexCount);
}

void SceneRenderer::drawSkinnedModelPrecomputed(const GpuSkinnedModel& gm, const Mat4& model,
                                                const Mat4 joints[SkinnedGlbData::kMaxJoints],
                                                Color4 teamTint, float teamBlend, float emissive,
                                                float hitFlash, float procStrength, Color4 procColor,
                                                bool stripBakedWeapons) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    dev_->useProgram(skinnedProg_);
    if (auto* u = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
        u->model = model;
        std::memcpy(u->joints, joints, sizeof(Mat4) * SkinnedGlbData::kMaxJoints);
        u->fogColor.w = std::clamp(hitFlash, 0.0f, 1.0f);
        u->teamTint = Vec4f{teamTint.r, teamTint.g, teamTint.b, teamTint.a};
        u->params.x = teamBlend;
        u->params.y = emissive;
        u->params.z = gm.baseColorTex ? 1.0f : 0.0f;
        u->params.w = gm.metalRoughTex ? 1.0f : 0.0f;
        u->procParams = Vec4f{std::clamp(procStrength, 0.0f, 1.0f), elapsedTimeSec_, 0.0f, 0.0f};
        u->procColor = Vec4f{procColor.r, procColor.g, procColor.b, 1.0f};
    }
    dev_->setTextureUnit(0, gm.baseColorTex);
    dev_->setTextureUnit(1, gm.metalRoughTex);
    const BufferHandle useEbo = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyEbo : gm.ebo;
    const int32_t useCount = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyIndexCount : gm.indexCount;
    dev_->draw(gm.vbo, useEbo, useCount);
    frameStats_.drawCalls++;
    frameStats_.skinnedDraws++;
    frameStats_.triangles += static_cast<uint32_t>(useCount / 3);
}

void SceneRenderer::drawSkinnedModel(const GpuSkinnedModel& gm, const Mat4& model, AnimState anim, float animPhaseSec,
                                     Color4 teamTint, float teamBlend, float emissive,
                                     AnimState fromAnim, float fromPhaseSec, float blendAlpha,
                                     float hitFlash, const UpperLayerParams* upper,
                                     float procStrength, Color4 procColor,
                                     bool stripBakedWeapons, SkeletonSocketCache* outSockets,
                                     const MountPoseParams* mountPose) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    Mat4 joints[SkinnedGlbData::kMaxJoints];
    if (upper && upper->enabled && upper->weight > 0.001f) {
        gm.cpu->evaluateSkinMatricesSplit(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, *upper, joints, outSockets, mountPose);
    } else if (blendAlpha < 0.999f && fromAnim != anim) {
        gm.cpu->evaluateSkinMatricesBlended(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, joints, outSockets, mountPose);
    } else {
        gm.cpu->evaluateSkinMatrices(anim, animPhaseSec, joints, outSockets, mountPose);
    }
    dev_->useProgram(skinnedProg_);
    if (auto* u = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
        u->model = model;
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = joints[i];
        u->fogColor.w = std::clamp(hitFlash, 0.0f, 1.0f);
        u->teamTint = Vec4f{teamTint.r, teamTint.g, teamTint.b, teamTint.a};
        u->params.x = teamBlend;
        u->params.y = emissive;
        u->params.z = gm.baseColorTex ? 1.0f : 0.0f;
        u->params.w = gm.metalRoughTex ? 1.0f : 0.0f;
        u->procParams = Vec4f{std::clamp(procStrength, 0.0f, 1.0f), elapsedTimeSec_, 0.0f, 0.0f};
        u->procColor = Vec4f{procColor.r, procColor.g, procColor.b, 1.0f};
    }
    dev_->setTextureUnit(0, gm.baseColorTex);
    dev_->setTextureUnit(1, gm.metalRoughTex);
    const BufferHandle useEbo = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyEbo : gm.ebo;
    const int32_t useCount = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyIndexCount : gm.indexCount;
    dev_->draw(gm.vbo, useEbo, useCount);
    frameStats_.drawCalls++;
    frameStats_.skinnedDraws++;
    frameStats_.triangles += static_cast<uint32_t>(useCount / 3);
}

void SceneRenderer::drawSkinnedShadow(const GpuSkinnedModel& gm, const Mat4& model, AnimState anim, float animPhaseSec,
                                      AnimState fromAnim, float fromPhaseSec, float blendAlpha,
                                      const UpperLayerParams* upper,
                                      bool stripBakedWeapons, SkeletonSocketCache* outSockets,
                                      const MountPoseParams* mountPose) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    Mat4 joints[SkinnedGlbData::kMaxJoints];
    if (upper && upper->enabled && upper->weight > 0.001f) {
        gm.cpu->evaluateSkinMatricesSplit(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, *upper, joints, outSockets, mountPose);
    } else if (blendAlpha < 0.999f && fromAnim != anim) {
        gm.cpu->evaluateSkinMatricesBlended(fromAnim, fromPhaseSec, anim, animPhaseSec, blendAlpha, joints, outSockets, mountPose);
    } else {
        gm.cpu->evaluateSkinMatrices(anim, animPhaseSec, joints, outSockets, mountPose);
    }
    dev_->useProgram(skinnedShadowProg_);
    if (auto* u = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) {
        u->model = model;
        for (int i = 0; i < SkinnedGlbData::kMaxJoints; ++i) u->joints[i] = joints[i];
    }
    const BufferHandle useEbo = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyEbo : gm.ebo;
    const int32_t useCount = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyIndexCount : gm.indexCount;
    dev_->draw(gm.vbo, useEbo, useCount);
}

void SceneRenderer::drawSkinnedShadowPrecomputed(const GpuSkinnedModel& gm, const Mat4& model,
                                                 const Mat4 joints[SkinnedGlbData::kMaxJoints],
                                                 bool stripBakedWeapons) {
    if (!gm.vbo || !gm.ebo || !gm.cpu) return;
    dev_->useProgram(skinnedShadowProg_);
    if (auto* u = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) {
        u->model = model;
        std::memcpy(u->joints, joints, sizeof(Mat4) * SkinnedGlbData::kMaxJoints);
    }
    const BufferHandle useEbo = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyEbo : gm.ebo;
    const int32_t useCount = (stripBakedWeapons && gm.bodyEbo != 0) ? gm.bodyIndexCount : gm.indexCount;
    dev_->draw(gm.vbo, useEbo, useCount);
}

void SceneRenderer::drawFxQuad(const Mat4& model, TextureHandle texId, Vec2 uvOff, Vec2 uvScale, Color4 tint,
                               bool repeatWrap, float radialFeather, float coreGlowBoost) {
    if (!texId || !fxQuadProg_ || !uvQuadMesh_.valid()) return;
    dev_->useProgram(fxQuadProg_);
    if (auto* u = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) {
        u->model = model;
        u->uvTransform = Vec4f{uvOff.x, uvOff.y, uvScale.x, uvScale.y};
        u->tint = Vec4f{tint.r, tint.g, tint.b, tint.a};
        u->params = Vec4f{repeatWrap ? 1.0f : 0.0f, radialFeather, coreGlowBoost, 0.0f};
    }
    dev_->setTextureUnit(0, texId);
    dev_->draw(uvQuadMesh_.vbo, uvQuadMesh_.ebo, uvQuadMesh_.indexCount);
    frameStats_.drawCalls++;
    frameStats_.triangles += static_cast<uint32_t>(uvQuadMesh_.indexCount / 3);
}

namespace {

// View-frustum planes extracted from a column-major view-projection matrix (P2-2 culling).
struct FrustumBox {
    struct Plane {
        float a = 0.0f, b = 0.0f, c = 0.0f, d = 0.0f;
    };
    Plane planes[6];

    static FrustumBox fromViewProj(const Mat4& m) noexcept {
        FrustumBox f;
        auto at = [&](int row, int col) { return m.m[col * 4 + row]; };
        // Gribb-Hartmann: inside frustum <=> row3 + sign*rowN >= 0 (row3 is clip w, rowN is clip x/y/z).
        auto build = [&](int idx, int rowN, float sign) {
            Plane p{
                at(3, 0) + sign * at(rowN, 0),
                at(3, 1) + sign * at(rowN, 1),
                at(3, 2) + sign * at(rowN, 2),
                at(3, 3) + sign * at(rowN, 3),
            };
            const float len = std::sqrt(p.a * p.a + p.b * p.b + p.c * p.c);
            if (len > 1e-6f) {
                p.a /= len;
                p.b /= len;
                p.c /= len;
                p.d /= len;
            }
            f.planes[idx] = p;
        };
        build(0, 0, +1.0f); // left  = row3 + row0
        build(1, 0, -1.0f); // right = row3 - row0
        build(2, 1, +1.0f); // bottom
        build(3, 1, -1.0f); // top
        build(4, 2, +1.0f); // near
        build(5, 2, -1.0f); // far
        return f;
    }

    bool sphereVisible(Vec3 center, float radius) const noexcept {
        for (const auto& p : planes) {
            if (p.a * center.x + p.b * center.y + p.c * center.z + p.d < -radius) return false;
        }
        return true;
    }

    bool aabbVisible(Vec3 bmin, Vec3 bmax) const noexcept {
        for (const auto& p : planes) {
            const float px = (p.a >= 0.0f) ? bmax.x : bmin.x;
            const float py = (p.b >= 0.0f) ? bmax.y : bmin.y;
            const float pz = (p.c >= 0.0f) ? bmax.z : bmin.z;
            if (p.a * px + p.b * py + p.c * pz + p.d < 0.0f) return false;
        }
        return true;
    }
};

bool ParseHexRgb(std::string_view s, Color4& out) {
    if (!s.empty() && s.front() == '#') s.remove_prefix(1);
    if (s.size() != 6) return false;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    int vals[6];
    for (int i = 0; i < 6; ++i) {
        vals[i] = hexVal(s[static_cast<std::size_t>(i)]);
        if (vals[i] < 0) return false;
    }
    const float r = static_cast<float>(vals[0] * 16 + vals[1]) / 255.0f;
    const float g = static_cast<float>(vals[2] * 16 + vals[3]) / 255.0f;
    const float b = static_cast<float>(vals[4] * 16 + vals[5]) / 255.0f;
    out = {r, g, b, 1.0f};
    return true;
}

} // namespace

float SceneRenderer::ComputePointLightBoostAt(const TerrainMap& terrain, float wx, float wy, float wz,
                                              Color4* outLightTint) const {
    if (outLightTint) *outLightTint = {0.0f, 0.0f, 0.0f, 0.0f};
    const auto& lights = terrain.pointLights();
    if (lights.empty()) return 0.0f;
    float total = 0.0f, rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
    for (const auto& pl : lights) {
        if (!pl.enabled || pl.radius <= 0.05f) continue;
        const float dx = wx - pl.pos.x;
        const float dz = wz - pl.pos.y;
        const float d2 = dx * dx + dz * dz;
        const float r2 = pl.radius * pl.radius;
        if (d2 >= r2) continue;
        const float dy = std::abs(wy - (terrain.sampleHeight(pl.pos.x, pl.pos.y) + pl.heightOffset));
        const float vertAtten = 1.0f / (1.0f + (dy * dy) / std::max(4.0f, r2 * 0.5f));
        const float rem = 1.0f - d2 / r2;
        const float w = std::max(0.0f, pl.intensity) * rem * rem * vertAtten;
        total += w;
        rSum += pl.color.r * w;
        gSum += pl.color.g * w;
        bSum += pl.color.b * w;
    }
    if (outLightTint && total > 1e-5f) *outLightTint = {rSum / total, gSum / total, bSum / total, 1.0f};
    return std::clamp(total, 0.0f, 1.5f);
}

TextureHandle SceneRenderer::terrainLayerTexture(int layer, int tileset, std::string_view customSet) {
    if (layer < 0 || layer > 7) return 0;
    static constexpr const char* kLowMaterials[4] = {"grass", "dirt", "stone", "snow"};
    static constexpr const char* kHighMaterials[4] = {"autumn_grass", "glacial_ice", "lava_rock", "sand"};
    if (!customSet.empty()) {
        const char* material = layer < 4 ? kLowMaterials[layer] : kHighMaterials[layer - 4];
        std::string key = std::string(customSet) + "/" + material;
        if (auto it = customTerrainAlbedoTex_.find(key); it != customTerrainAlbedoTex_.end()) return it->second;
        if (const auto* img = hdPack_.findTerrainTexture(key)) {
            const TextureHandle tex = uploadRgbaTexture(*img, SamplerKind::LinearRepeat, true);
            customTerrainAlbedoTex_[key] = tex;
            return tex;
        }
    }
    auto pick = [](TextureHandle a, TextureHandle b) { return a ? a : b; };
    const TextureHandle grass = terGrassTex_;
    const TextureHandle dirt = terDirtTex_;
    const TextureHandle stone = terStoneTex_;
    const TextureHandle snow = terSnowTex_;
    const TextureHandle autumn = pick(terAutumnTex_, grass);
    const TextureHandle ice = pick(terCliffIceTex_, stone);
    const TextureHandle lava = pick(terCliffLavaTex_, stone);
    const TextureHandle sand = pick(terCliffSandTex_, dirt);

    TextureHandle low[4] = {grass, dirt, stone, snow};
    TextureHandle high[4] = {autumn, dirt, stone, snow};
    switch (tileset) {
    case 1: // Ashenvale
        low[0] = autumn; low[1] = dirt; low[2] = stone; low[3] = grass;
        high[0] = grass; high[1] = stone; high[2] = dirt; high[3] = autumn;
        break;
    case 2: // Northrend
        low[0] = snow; low[1] = ice; low[2] = stone; low[3] = snow;
        high[0] = snow; high[1] = ice; high[2] = stone; high[3] = snow;
        break;
    case 3: // Outland
        low[0] = sand; low[1] = lava; low[2] = stone; low[3] = dirt;
        high[0] = lava; high[1] = sand; high[2] = dirt; high[3] = stone;
        break;
    default: break;
    }
    return layer < 4 ? low[layer] : high[layer - 4];
}

TextureHandle SceneRenderer::terrainLayerNormalTexture(int layer, std::string_view customSet) {
    if (layer < 0 || layer > 3 || customSet.empty()) return 0;
    static constexpr const char* kMaterials[4] = {"grass", "dirt", "stone", "snow"};
    std::string key = std::string(customSet) + "/" + kMaterials[layer] + "_normal";
    if (auto it = customTerrainNormalTex_.find(key); it != customTerrainNormalTex_.end()) return it->second;
    if (const auto* img = hdPack_.findTerrainNormalTexture(key)) {
        const TextureHandle tex = uploadRgbaTexture(*img, SamplerKind::LinearRepeat, true);
        customTerrainNormalTex_[key] = tex;
        return tex;
    }
    return 0;
}

bool SceneRenderer::addTerrainTextureOverride(std::string_view key, std::span<const uint8_t> bytes, bool normal) {
    if (!hdPack_.addTerrainTextureBytes(key, bytes, normal)) return false;
    const std::string k(key);
    auto& cache = normal ? customTerrainNormalTex_ : customTerrainAlbedoTex_;
    if (auto it = cache.find(k); it != cache.end()) {
        TextureHandle old = it->second;
        if (old && dev_) dev_->destroyTexture(old);
        cache.erase(it);
    }
    return true;
}

bool SceneRenderer::loadTerrainTexturesFromArchive(const WmapArchive& archive) {
    if (!hdPack_.loadTerrainTexturesFromArchive(archive)) return false;
    for (auto& [key, tex] : customTerrainAlbedoTex_) {
        (void)key;
        if (tex && dev_) dev_->destroyTexture(tex);
    }
    for (auto& [key, tex] : customTerrainNormalTex_) {
        (void)key;
        if (tex && dev_) dev_->destroyTexture(tex);
    }
    customTerrainAlbedoTex_.clear();
    customTerrainNormalTex_.clear();
    return true;
}

bool SceneRenderer::loadTerrainTexturesFromWmap(const std::filesystem::path& wmapPath, std::string* outError) {
    if (!hdPack_.loadTerrainTexturesFromWmap(wmapPath, outError)) return false;
    for (auto& [key, tex] : customTerrainAlbedoTex_) {
        (void)key;
        if (tex && dev_) dev_->destroyTexture(tex);
    }
    for (auto& [key, tex] : customTerrainNormalTex_) {
        (void)key;
        if (tex && dev_) dev_->destroyTexture(tex);
    }
    customTerrainAlbedoTex_.clear();
    customTerrainNormalTex_.clear();
    return true;
}void SceneRenderer::renderScene(const TerrainMap& terrain,
                                const RenderSnapshot& prevSnap,
                                const RenderSnapshot& currSnap,
                                float interpAlpha,
                                const RtsCamera& camera,
                                const std::set<EntityHandle>& selectedUnits,
                                const SceneRenderOptions& opts,
                                bool toFbo,
                                int screenW,
                                int screenH,
                                float frameDt) {
    if (!initialized_ || !dev_) return;
    frameStats_ = {};
    elapsedTimeSec_ += frameDt;

    int vw = toFbo ? fbWidth_ : screenW;
    int vh = toFbo ? fbHeight_ : screenH;
    if (vw <= 0 || vh <= 0) return;

    const auto& env = terrain.environment();
    // Dynamic Day/Night sky, sun angle & atmospheric fog color driven by currSnap (or env preview in Edit mode!)
    const bool inLiveSim = (currSnap.tick > 0);
    float activeHour = inLiveSim ? currSnap.timeOfDay : env.previewTimeOfDay;
    bool activeNight = inLiveSim ? currSnap.isNight : (activeHour < 6.0f || activeHour >= 18.0f);
    uint8_t activeWeather = inLiveSim ? currSnap.weather : env.previewWeather;
    float nightBlend = activeNight ? 0.78f : 0.0f;
    float sunAngle = (activeHour - 6.0f) / 12.0f * kPi;
    Vec3 dynSun = activeNight
                  ? Vec3{-0.35f, 0.52f, -0.35f}.normalized()
                  : Vec3{std::cos(sunAngle) * 0.65f, std::max(0.28f, std::sin(sunAngle)), 0.35f}.normalized();
    Vec3 sunDir = inLiveSim ? dynSun : env.sunDirection.normalized();
    Color4 skyCol{
        env.skyTopColor.r * (1.0f - nightBlend) + 0.03f * nightBlend,
        env.skyTopColor.g * (1.0f - nightBlend) + 0.05f * nightBlend,
        env.skyTopColor.b * (1.0f - nightBlend) + 0.14f * nightBlend,
        1.0f
    };
    Color4 fogCol{
        env.fogColor.r * (1.0f - nightBlend) + 0.06f * nightBlend,
        env.fogColor.g * (1.0f - nightBlend) + 0.09f * nightBlend,
        env.fogColor.b * (1.0f - nightBlend) + 0.18f * nightBlend,
        1.0f
    };
    Color4 horizonCol{
        env.skyHorizonColor.r * (1.0f - nightBlend) + 0.04f * nightBlend,
        env.skyHorizonColor.g * (1.0f - nightBlend) + 0.06f * nightBlend,
        env.skyHorizonColor.b * (1.0f - nightBlend) + 0.16f * nightBlend,
        1.0f
    };
    float fogDens = (activeWeather == 3) ? std::max(env.fogDensity, 0.022f) : env.fogDensity;

    // Camera-following directional shadow frustum with light-space texel snapping:
    // Keeps 1024x1024 shadows crisp on 720x720 worlds instead of stretching across the entire map.
    const float maxMapDim = std::max(terrain.worldWidth(), terrain.worldHeight());
    Vec3 shadowFocus{
        std::clamp(camera.target.x, 0.0f, terrain.worldWidth()),
        terrain.sampleHeight(camera.target.x, camera.target.z),
        std::clamp(camera.target.z, 0.0f, terrain.worldHeight())
    };
    const float orthoExt = std::min(maxMapDim * 0.65f, std::clamp(camera.distance * 2.2f + 28.0f, 40.0f, 76.0f));
    const float sunDist = std::max(55.0f, orthoExt * 1.55f);
    {
        Mat4 rawLightView = Mat4::lookAt(shadowFocus + sunDir * sunDist, shadowFocus, {0.0f, 1.0f, 0.0f});
        const float texelWorld = (2.0f * orthoExt) / 1024.0f;
        Vec3 rightL{rawLightView.m[0], rawLightView.m[4], rawLightView.m[8]};
        Vec3 upL{rawLightView.m[1], rawLightView.m[5], rawLightView.m[9]};
        float lsX = Vec3::dot(shadowFocus, rightL);
        float lsY = Vec3::dot(shadowFocus, upL);
        float snapDx = std::floor(lsX / texelWorld + 0.5f) * texelWorld - lsX;
        float snapDy = std::floor(lsY / texelWorld + 0.5f) * texelWorld - lsY;
        shadowFocus = shadowFocus + rightL * snapDx + upL * snapDy;
    }
    Mat4 lightVP = Mat4::ortho(-orthoExt, orthoExt, -orthoExt, orthoExt, 1.0f, sunDist * 2.8f) *
                   Mat4::lookAt(shadowFocus + sunDir * sunDist, shadowFocus, {0.0f, 1.0f, 0.0f});

    const bool useHd = opts.useHdArt && skinnedProg_ && hdPack_.isLoaded() && !hdModels_.empty();
    // View-projection & frustum for view-frustum culling + distance LOD (P2-2)
    const float aspect = static_cast<float>(vw) / static_cast<float>(vh);
    const Mat4 vp = camera.projMatrix(aspect) * camera.viewMatrix();
    const Vec3 eyePos = camera.eyePosition();
    frameCamEye_ = eyePos;
    const FrustumBox viewFrustum = FrustumBox::fromViewProj(vp);
    const FrustumBox lightFrustum = FrustumBox::fromViewProj(lightVP);
    constexpr float kLodDoodadDistSq = 42.0f * 42.0f;   // beyond: skinned GLB doodad -> cheap fallback mesh
    constexpr float kMaxFallbackDoodadDistSq = 185.0f * 185.0f; // beyond: distant doodad culled cleanly
    constexpr float kLodUnitDistSq = 68.0f * 68.0f;     // beyond: skinned unit -> cheap box
    const float shadowRadius = orthoExt + 14.0f;
    const float kShadowMaxDistSq = shadowRadius * shadowRadius;   // beyond shadow box: skip shadow casting
    auto distSqFromEye = [&](Vec2 p, float y) {
        const float dx = p.x - eyePos.x, dy = y - eyePos.y, dz = p.y - eyePos.z;
        return dx * dx + dy * dy + dz * dz;
    };
    auto phaseToSec = [](AnimState st, float phase) -> float {
        switch (st) {
            case AnimState::Idle:   return phase / 2.2f;
            case AnimState::Move:   return phase / 6.2f;
            case AnimState::Attack: return phase / 4.2f;
            case AnimState::Cast:   return phase / 3.5f;
            case AnimState::Dead:   return phase / 2.5f;
            case AnimState::AttackCrit: return phase / 4.2f;
            // New locomotion states already track real seconds in locomotionPhase:
            case AnimState::Jump:
            case AnimState::Fall:
            case AnimState::Land:
            case AnimState::Strafe_L:
            case AnimState::Strafe_R:
            case AnimState::Backpedal: return phase;
        }
        return phase * 0.35f;
    };
    auto unitUsesHd = [&](const UnitSnapshot& u) -> bool {
        return useHd && skinnedProg_ && !u.isPolymorphed && (resolveUnitHdModel(u) != nullptr) &&
               distSqFromEye(u.pos, u.height) <= kLodUnitDistSq;
    };
    // Attack/AttackCrit carry normalized progress in animPhase; HD models map it onto the clip's
    // own duration (so the whole swing plays once), the procedural skeleton consumes it directly.
    auto unitPhaseSec = [&](const UnitSnapshot& u, AnimState st, bool hd) -> float {
        if (st == AnimState::Attack || st == AnimState::AttackCrit) {
            const float progress = std::clamp(u.animPhase, 0.0f, 1.0f);
            if (!hd) return progress;
            const GpuSkinnedModel* gm = resolveUnitHdModel(u);
            const float clipDur = (gm && gm->cpu) ? gm->cpu->clipDurationFor(st) : 0.0f;
            return progress * (clipDur > 0.0f ? clipDur : 0.85f);
        }
        if (u.jumpZ > 0.05f) return 0.22f;
        return phaseToSec(st, u.animPhase);
    };

    // Lower-body state: explicit SimCore locomotion (Move / Backpedal / Strafe_* / Jump / Fall / Land / Idle),
    // with Dead staying full-body. When mounted, rider legs stay seated/idle while the mount plays locomotion.
    auto unitLowerAnim = [](const UnitSnapshot& u) -> AnimState {
        if (u.anim == AnimState::Dead) return AnimState::Dead;
        if (u.isMounted && !u.isStructure) return AnimState::Idle;
        return u.locomotion;
    };
    auto makeMountPose = [](const UnitSnapshot& u) -> MountPoseParams {
        MountPoseParams mp;
        if (u.isMounted && !u.isStructure && u.anim != AnimState::Dead) {
            mp.enabled = true;
            mp.moving = (u.locomotion == AnimState::Move || u.locomotion == AnimState::Backpedal ||
                         u.locomotion == AnimState::Strafe_L || u.locomotion == AnimState::Strafe_R);
            mp.gallopPhaseSec = u.locomotionPhase + static_cast<float>(u.handle.pack() & 7) * 0.13f;
            mp.isWolf = (u.mountModelKind.find("wolf") != std::string::npos);
        }
        return mp;
    };
    auto unitLowerSec = [&](const UnitSnapshot& u, AnimState lowerAnim, bool hd) -> float {
        if (lowerAnim == AnimState::Dead) return unitPhaseSec(u, AnimState::Dead, hd);
        return u.locomotionPhase;
    };
    auto isUpperOverlayAnim = [](AnimState a) -> bool {
        return a == AnimState::Attack || a == AnimState::AttackCrit || a == AnimState::Cast;
    };
    auto unitUpperPhaseSec = [&](const UnitSnapshot& u, AnimState upperAnim, bool hd) -> float {
        if (upperAnim == AnimState::Attack || upperAnim == AnimState::AttackCrit) {
            const float progress = std::clamp(u.animPhase, 0.0f, 1.0f);
            if (!hd) return progress;
            const GpuSkinnedModel* gm = resolveUnitHdModel(u);
            const float clipDur = (gm && gm->cpu) ? gm->cpu->clipDurationFor(upperAnim) : 0.0f;
            return progress * (clipDur > 0.0f ? clipDur : 0.85f);
        }
        return phaseToSec(upperAnim, u.animPhase);
    };

    // Update per-unit skeletal animation Cross-fade blend state once per frame (shared by shadow & main PBR pass)
    ++renderFrameCounter_;
    const float safeBlendDt = std::clamp(frameDt, 0.0f, 0.1f);
    for (const auto& u : currSnap.units) {
        if (u.isStructure) continue;
        const AnimState targetAnim = unitLowerAnim(u);
        const bool hdUnit = unitUsesHd(u);
        const float targetPhaseSec = unitLowerSec(u, targetAnim, hdUnit);
        const bool upperActive = isUpperOverlayAnim(u.anim);
        const AnimState targetUpper = upperActive ? u.anim : AnimState::Idle;
        const float targetUpperPhaseSec = upperActive ? unitUpperPhaseSec(u, u.anim, hdUnit) : 0.0f;
        // Capture & hold visual-only Hit-stop frozen pose without altering SimCore timing
        bool frozenByHitStop = false;
        if (opts.enableHitStop) {
            if (auto hsIt = unitHitStops_.find(u.handle.pack()); hsIt != unitHitStops_.end() && hsIt->second.remainSec > 1e-4f) {
                auto& hs = hsIt->second;
                if (!hs.hasFrozenPose) {
                    hs.frozenAnim = targetAnim;
                    hs.frozenPhaseSec = targetPhaseSec;
                    hs.hasFrozenPose = true;
                }
                frozenByHitStop = true;
            }
        }
        auto it = unitAnimBlends_.find(u.handle.pack());
        if (it == unitAnimBlends_.end()) {
            UnitAnimBlendState bs;
            bs.currentAnim = targetAnim;
            bs.prevAnim = targetAnim;
            bs.prevPhaseSec = targetPhaseSec;
            bs.blendElapsed = 1.0f;
            bs.blendDuration = 0.14f;
            bs.lastSeenFrame = renderFrameCounter_;
            bs.currentUpper = targetUpper;
            bs.prevUpper = targetUpper;
            bs.upperPrevPhaseSec = targetUpperPhaseSec;
            bs.upperWeight = upperActive ? 1.0f : 0.0f;
            unitAnimBlends_.emplace(u.handle.pack(), bs);
        } else {
            auto& bs = it->second;
            bs.lastSeenFrame = renderFrameCounter_;
            // Independent upper-body overlay cross-fade & weight smoothing (works while moving/jumping).
            const float targetWeight = (upperActive && u.anim != AnimState::Dead) ? 1.0f : 0.0f;
            const float wStep = std::min(1.0f, safeBlendDt / 0.10f);
            bs.upperWeight += (targetWeight - bs.upperWeight) * wStep;
            if (bs.upperWeight < 0.002f && !upperActive) bs.upperWeight = 0.0f;
            if (upperActive) {
                if (bs.currentUpper != targetUpper) {
                    bs.prevUpper = bs.currentUpper;
                    bs.upperPrevPhaseSec = targetUpperPhaseSec;
                    bs.currentUpper = targetUpper;
                    bs.upperBlendElapsed = 0.0f;
                    bs.upperBlendDuration = 0.10f;
                } else if (bs.upperBlendElapsed < bs.upperBlendDuration) {
                    bs.upperBlendElapsed = std::min(bs.upperBlendDuration, bs.upperBlendElapsed + safeBlendDt);
                    bs.upperPrevPhaseSec += safeBlendDt;
                }
            }
            if (frozenByHitStop) continue;
            if (bs.currentAnim != targetAnim) {
                bs.prevAnim = bs.currentAnim;
                bs.prevPhaseSec = unitPhaseSec(u, bs.prevAnim, hdUnit);
                bs.currentAnim = targetAnim;
                bs.blendElapsed = 0.0f;
                bs.blendDuration = (targetAnim == AnimState::Attack || targetAnim == AnimState::Cast) ? 0.10f
                                 : ((targetAnim == AnimState::Dead) ? 0.12f : 0.16f);
            } else if (bs.blendElapsed < bs.blendDuration) {
                bs.blendElapsed = std::min(bs.blendDuration, bs.blendElapsed + safeBlendDt);
                bs.prevPhaseSec += safeBlendDt;
            }
        }
    }
    auto applyUnitHitStopPose = [&](EntityHandle uh, AnimState& ioAnim, float& ioSec, Vec2& ioPos) {
        if (!opts.enableHitStop) return;
        if (auto it = unitHitStops_.find(uh.pack()); it != unitHitStops_.end() && it->second.remainSec > 1e-4f) {
            const auto& hs = it->second;
            if (hs.hasFrozenPose) {
                ioAnim = hs.frozenAnim;
                ioSec = hs.frozenPhaseSec;
            }
            if (hs.jitterAmp > 1e-4f && hs.totalSec > 1e-4f) {
                const float decay = std::clamp(hs.remainSec / hs.totalSec, 0.0f, 1.0f);
                const float amp = hs.jitterAmp * decay;
                ioPos.x += std::sin(hs.jitterPhase * 85.0f) * amp;
                ioPos.y += std::cos(hs.jitterPhase * 103.0f) * amp;
            }
        }
    };
    if ((renderFrameCounter_ % 120u) == 0u && unitAnimBlends_.size() > 256u) {
        for (auto it = unitAnimBlends_.begin(); it != unitAnimBlends_.end();) {
            if (renderFrameCounter_ - it->second.lastSeenFrame > 120u) it = unitAnimBlends_.erase(it);
            else ++it;
        }
    }
    auto queryUnitAnimBlend = [&](EntityHandle uh, AnimState visAnim, float visSec,
                                  AnimState& outFromAnim, float& outFromSec, float& outAlpha) {
        outFromAnim = visAnim;
        outFromSec = visSec;
        outAlpha = 1.0f;
        if (auto it = unitAnimBlends_.find(uh.pack()); it != unitAnimBlends_.end()) {
            const auto& bs = it->second;
            if (bs.prevAnim != visAnim && bs.blendDuration > 1e-4f && bs.blendElapsed < bs.blendDuration) {
                const float t = std::clamp(bs.blendElapsed / bs.blendDuration, 0.0f, 1.0f);
                outFromAnim = bs.prevAnim;
                outFromSec = bs.prevPhaseSec;
                outAlpha = t * t * (3.0f - 2.0f * t); // smoothstep cross-fade curve
            }
        }
    };

    auto queryUnitUpperLayer = [&](const UnitSnapshot& u, bool hd, UpperLayerParams& outUpper) -> bool {
        outUpper = UpperLayerParams{};
        if (u.anim == AnimState::Dead) return false;
        auto it = unitAnimBlends_.find(u.handle.pack());
        if (it == unitAnimBlends_.end() || it->second.upperWeight <= 0.002f || it->second.currentUpper == AnimState::Idle) {
            return false;
        }
        const auto& bs = it->second;
        outUpper.enabled = true;
        outUpper.weight = bs.upperWeight;
        outUpper.anim = bs.currentUpper;
        // bs.currentUpper is always Attack / AttackCrit / Cast here; u.animPhase tracks the live normalized progress.
        outUpper.phaseSec = unitUpperPhaseSec(u, bs.currentUpper, hd);
        if (bs.prevUpper != AnimState::Idle && bs.prevUpper != bs.currentUpper &&
            bs.upperBlendDuration > 1e-4f && bs.upperBlendElapsed < bs.upperBlendDuration) {
            const float t = std::clamp(bs.upperBlendElapsed / bs.upperBlendDuration, 0.0f, 1.0f);
            outUpper.fromAnim = bs.prevUpper;
            outUpper.fromPhaseSec = bs.upperPrevPhaseSec;
            outUpper.blendAlpha = t * t * (3.0f - 2.0f * t);
        } else {
            outUpper.fromAnim = outUpper.anim;
            outUpper.fromPhaseSec = outUpper.phaseSec;
            outUpper.blendAlpha = 1.0f;
        }
        return true;
    };

    frameUnitPoses_.clear();
    hiddenDoodadPtrs_.clear();
    if (!opts.hiddenDoodadIndices.empty()) {
        const auto& doodads = terrain.doodads();
        hiddenDoodadPtrs_.reserve(opts.hiddenDoodadIndices.size());
        for (int32_t idx : opts.hiddenDoodadIndices) {
            if (idx >= 0 && static_cast<std::size_t>(idx) < doodads.size()) {
                hiddenDoodadPtrs_.insert(&doodads[static_cast<std::size_t>(idx)]);
            }
        }
    }
    syncDoodadSpatialIndex(terrain);
    const float doodadChunkWorld = 32.0f * std::max(0.01f, terrain.tileSize());
    auto forDoodadChunksInRange = [&](float centerX, float centerZ, float radius, const FrustumBox& frustum, auto&& fn) {
        if (doodadChunks_.empty() || doodadChunksX_ <= 0 || doodadChunksY_ <= 0) return;
        const int32_t cx0 = std::clamp(static_cast<int32_t>(std::floor((centerX - radius) / doodadChunkWorld)), 0, doodadChunksX_ - 1);
        const int32_t cx1 = std::clamp(static_cast<int32_t>(std::floor((centerX + radius) / doodadChunkWorld)), 0, doodadChunksX_ - 1);
        const int32_t cy0 = std::clamp(static_cast<int32_t>(std::floor((centerZ - radius) / doodadChunkWorld)), 0, doodadChunksY_ - 1);
        const int32_t cy1 = std::clamp(static_cast<int32_t>(std::floor((centerZ + radius) / doodadChunkWorld)), 0, doodadChunksY_ - 1);
        for (int32_t cy = cy0; cy <= cy1; ++cy) {
            const int32_t row = cy * doodadChunksX_;
            for (int32_t cx = cx0; cx <= cx1; ++cx) {
                const auto& ch = doodadChunks_[static_cast<std::size_t>(row + cx)];
                if (ch.entries.empty()) continue;
                if (!frustum.aabbVisible(ch.aabbMin, ch.aabbMax)) {
                    frameStats_.culledObjects += static_cast<uint32_t>(ch.entries.size());
                    continue;
                }
                fn(ch);
            }
        }
    };
    // 0. Shadow Map Depth Pass (1024x1024 directional sun shadows, supporting animated HD GLB skeletal shadows!)
    if (opts.enableShadows && shadowRt_ && shadowProg_) {
        PassDesc shadowPass;
        shadowPass.target = shadowRt_;
        shadowPass.width = 1024;
        shadowPass.height = 1024;
        shadowPass.clearColor = false;
        shadowPass.clearDepth = true;
        shadowPass.depth = 1.0f;
        const bool shadowPassActive = dev_->beginPass(shadowPass);

        if (shadowPassActive && useHd && skinnedShadowProg_) {
            dev_->useProgram(skinnedShadowProg_);
            if (auto* su = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) su->lightVP = lightVP;
            forDoodadChunksInRange(shadowFocus.x, shadowFocus.z, shadowRadius + 4.0f, lightFrustum,
                                   [&](const DoodadSpatialChunk& ch) {
                for (const auto& entry : ch.entries) {
                    if (!entry.castsShadow || !entry.hdModel) continue;
                    const auto& d = *entry.src;
                    if (!hiddenDoodadPtrs_.empty() && hiddenDoodadPtrs_.contains(&d)) continue;
                    const float ddx = d.x - shadowFocus.x, ddz = d.y - shadowFocus.z;
                    if (ddx * ddx + ddz * ddz > kShadowMaxDistSq) { ++frameStats_.culledObjects; continue; }
                    if (!lightFrustum.sphereVisible({d.x, entry.y + 2.2f * d.scale, d.y}, 3.4f * d.scale)) {
                        ++frameStats_.culledObjects;
                        continue;
                    }
                    const float phase = elapsedTimeSec_ + d.x * 0.37f + d.y * 0.21f;
                    if (const Mat4* joints = evaluateDoodadQuantizedPose(*entry.hdModel, phase)) {
                        drawSkinnedShadowPrecomputed(*entry.hdModel, entry.worldMat, joints);
                    }
                }
            });
            for (const auto& in : currSnap.interactables) {
                if (in.destroyed) continue;
                if (const auto* gm = resolveInteractableHdModel(in)) {
                    float sc = std::clamp(in.scale, 0.3f, 4.0f);
                    if (!lightFrustum.sphereVisible({in.pos.x, in.height + 1.4f * sc, in.pos.y}, 3.0f * sc) ||
                        distSqFromEye(in.pos, in.height) > kShadowMaxDistSq) {
                        ++frameStats_.culledObjects;
                        continue;
                    }
                    Mat4 model = Mat4::translate({in.pos.x, in.height, in.pos.y}) * Mat4::rotateY(in.yaw) * Mat4::scale({sc, sc, sc});
                    drawSkinnedShadow(*gm, model, AnimState::Idle, elapsedTimeSec_ + in.pos.x * 0.25f);
                }
            }
            for (const auto& u : currSnap.units) {
                if (u.isPolymorphed || u.hiddenFromLocalViewer) continue;
                if (const auto* gm = resolveUnitHdModel(u)) {
                    const float ur = (u.isStructure ? 2.6f : 1.4f) * u.scale;
                    if (!lightFrustum.sphereVisible({u.pos.x, u.height + ur * 0.8f, u.pos.y}, ur) ||
                        distSqFromEye(u.pos, u.height) > kShadowMaxDistSq) {
                        ++frameStats_.culledObjects;
                        continue;
                    }
                    float s = u.scale * (u.isStructure ? 1.10f : 0.92f);
                    Vec2 shadowPos = u.pos;
                    AnimState visAnim = unitLowerAnim(u);
                    float visSec = unitLowerSec(u, visAnim, true);
                    applyUnitHitStopPose(u.handle, visAnim, visSec, shadowPos);
                    const float msShadow = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
                    const float shadowSeat = (u.isMounted && !u.isStructure) ? (u.mountRiderHeight * msShadow) : 0.0f;
                    Mat4 m = Mat4::translate({shadowPos.x, u.height + u.jumpZ + shadowSeat, shadowPos.y}) * Mat4::rotateY(u.facing) * Mat4::rotateX(u.pitch) * Mat4::rotateZ(u.roll) * Mat4::scale({s, s, s});
                    AnimState fromAnim = visAnim;
                    float fromSec = visSec, blendA = 1.0f;
                    queryUnitAnimBlend(u.handle, visAnim, visSec, fromAnim, fromSec, blendA);
                    UpperLayerParams upper;
                    const bool hasUpper = queryUnitUpperLayer(u, true, upper);
                    const MountPoseParams mountPose = makeMountPose(u);
                    const MountPoseParams* mpPtr = mountPose.enabled ? &mountPose : nullptr;
                    const bool dynamicWeps = u.hasEquipmentSlots && (gm->bodyEbo != 0);
                    const bool modularArmor = dynamicWeps && (baseHumanoidArmorModel_ != nullptr);
                    FrameUnitPose& cachedPose = frameUnitPoses_[u.handle.pack()];
                    if (modularArmor) {
                        evaluateSkinnedSockets(*gm, visAnim, visSec, fromAnim, fromSec, blendA,
                                               hasUpper ? &upper : nullptr, cachedPose.sockets, mpPtr);
                        cachedPose.hasSockets = cachedPose.sockets.valid;
                        if (cachedPose.sockets.valid) {
                            drawModularHeroArmorHd(m, cachedPose.sockets, u.armorVisuals, u.tint, false,
                                                   0.0f, 0.0f, {}, true);
                        }
                    } else {
                        if (hasUpper && upper.enabled && upper.weight > 0.001f) {
                            gm->cpu->evaluateSkinMatricesSplit(fromAnim, fromSec, visAnim, visSec, blendA, upper,
                                                               cachedPose.joints.data(), dynamicWeps ? &cachedPose.sockets : nullptr, mpPtr);
                        } else if (blendA < 0.999f && fromAnim != visAnim) {
                            gm->cpu->evaluateSkinMatricesBlended(fromAnim, fromSec, visAnim, visSec, blendA,
                                                                 cachedPose.joints.data(), dynamicWeps ? &cachedPose.sockets : nullptr, mpPtr);
                        } else {
                            gm->cpu->evaluateSkinMatrices(visAnim, visSec, cachedPose.joints.data(),
                                                          dynamicWeps ? &cachedPose.sockets : nullptr, mpPtr);
                        }
                        cachedPose.hasJoints = true;
                        cachedPose.hasSockets = dynamicWeps && cachedPose.sockets.valid;
                        dev_->useProgram(skinnedShadowProg_);
                        if (auto* uSh = static_cast<SkinnedShadowUniforms*>(dev_->uniformData(skinnedShadowProg_))) {
                            uSh->model = m;
                            std::memcpy(uSh->joints, cachedPose.joints.data(), sizeof(Mat4) * SkinnedGlbData::kMaxJoints);
                        }
                        const BufferHandle useEbo = (dynamicWeps && gm->bodyEbo != 0) ? gm->bodyEbo : gm->ebo;
                        const int32_t useCount = (dynamicWeps && gm->bodyEbo != 0) ? gm->bodyIndexCount : gm->indexCount;
                        dev_->draw(gm->vbo, useEbo, useCount);
                    }
                    if (dynamicWeps && cachedPose.sockets.valid) {
                        drawEquippedWeaponsHd(m, cachedPose.sockets, u.weaponsUnsheathed,
                                              u.mainHandWeaponType, u.mainHandHandedness, u.mainHandItemId,
                                              false, {},
                                              u.offHandWeaponType, u.offHandHandedness, u.offHandItemId,
                                              u.hasShield, false, {},
                                              0.0f, 0.0f, {}, true);
                    }
                }
                // HD mount shadow beneath the rider
                if (u.isMounted && !u.isStructure) {
                    auto mit = hdModels_.find(u.mountModelKind);
                    if (mit != hdModels_.end() && distSqFromEye(u.pos, u.height) <= kShadowMaxDistSq) {
                        const float ms = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
                        const bool mMoving = (u.locomotion == AnimState::Move || u.locomotion == AnimState::Backpedal ||
                                              u.locomotion == AnimState::Strafe_L || u.locomotion == AnimState::Strafe_R);
                        AnimState mAnim = mMoving ? AnimState::Move : AnimState::Idle;
                        if (u.anim == AnimState::Dead) mAnim = AnimState::Dead;
                        const float mPhase = u.locomotionPhase + static_cast<float>(u.handle.pack() & 7) * 0.13f;
                        Mat4 mm = Mat4::translate({u.pos.x, u.height + u.jumpZ, u.pos.y}) *
                                  Mat4::rotateY(u.facing) * Mat4::scale({ms, ms, ms});
                        drawSkinnedShadow(mit->second, mm, mAnim, mPhase);
                    }
                }
            }
        } else if (shadowPassActive) {
            dev_->useProgram(shadowProg_);
            if (auto* su = static_cast<ShadowUniforms*>(dev_->uniformData(shadowProg_))) su->lightVP = lightVP;
            forDoodadChunksInRange(shadowFocus.x, shadowFocus.z, shadowRadius + 4.0f, lightFrustum,
                                   [&](const DoodadSpatialChunk& ch) {
                for (const auto& entry : ch.entries) {
                    if (!entry.castsShadow) continue;
                    const auto& d = *entry.src;
                    if (!hiddenDoodadPtrs_.empty() && hiddenDoodadPtrs_.contains(&d)) continue;
                    const float ddx = d.x - shadowFocus.x, ddz = d.y - shadowFocus.z;
                    if (ddx * ddx + ddz * ddz > kShadowMaxDistSq) { ++frameStats_.culledObjects; continue; }
                    if (!lightFrustum.sphereVisible({d.x, entry.y + 2.2f * d.scale, d.y}, 3.4f * d.scale)) {
                        ++frameStats_.culledObjects;
                        continue;
                    }
                    drawShadowCaster(entry.isRock ? rockMesh_ : treeMesh_, entry.worldMat);
                }
            });
            for (const auto& u : currSnap.units) {
                if (u.hiddenFromLocalViewer) continue;
                const float ur = (u.isStructure ? 2.6f : 1.4f) * u.scale;
                if (!lightFrustum.sphereVisible({u.pos.x, u.height + ur * 0.8f, u.pos.y}, ur) ||
                    distSqFromEye(u.pos, u.height) > kShadowMaxDistSq) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                Mat4 m = Mat4::translate({u.pos.x, u.height, u.pos.y}) * Mat4::rotateY(u.facing) * Mat4::rotateX(u.pitch) * Mat4::rotateZ(u.roll) * Mat4::scale({u.scale, u.scale, u.scale});
                drawShadowCaster(u.isStructure ? towerMesh_ : (u.isHero ? heroMesh_ : unitBoxMesh_), m);
            }
        }
        if (shadowPassActive) dev_->endPass();
    }

    const bool usePost = opts.enablePostProcessing && postProg_ && fsQuadMesh_.valid();
    if (usePost) ensurePostFramebuffer(vw, vh);
    const bool postActive = usePost && postFbo_ != 0;
    const bool drawToFbo = toFbo && fbo_ != 0;

    // Main scene pass: sky + terrain + skinned PBR + fallback entities + FX.
    PassDesc mainPass;
    mainPass.target = postActive ? postFbo_ : (drawToFbo ? fbo_ : 0);
    mainPass.width = vw;
    mainPass.height = vh;
    mainPass.clearColor = true;
    mainPass.color[0] = skyCol.r;
    mainPass.color[1] = skyCol.g;
    mainPass.color[2] = skyCol.b;
    mainPass.color[3] = 1.0f;
    mainPass.clearDepth = true;
    dev_->beginPass(mainPass);

    // 1. Render Terrain Chunks (frustum-culled 32x32 chunks + LOD2 stride for distant chunks, opaque no-blend)
    if (!terrainChunks_.empty()) {
        uploadFogTexture(currSnap);
        dev_->setBlend(BlendMode::None);
        dev_->useProgram(terrainProg_);
        TerrainUniforms* tu = static_cast<TerrainUniforms*>(dev_->uniformData(terrainProg_));
        if (tu) {
            tu->vp = vp;
            tu->lightVP = lightVP;
            tu->mapParams = Vec4f{terrain.worldWidth(), terrain.worldHeight(),
                                  (opts.enableFogOfWar && !currSnap.fogOfWar.empty()) ? 1.0f : 0.0f,
                                  opts.enableShadows ? 1.0f : 0.0f};
            tu->flags0 = Vec4f{opts.showGrid ? 1.0f : 0.0f, opts.showWalkability ? 1.0f : 0.0f,
                               opts.showBrushPreview ? 1.0f : 0.0f, static_cast<float>(opts.tileset)};
            tu->flags1 = Vec4f{static_cast<float>(opts.cliffType), std::clamp(opts.terrainRoughness, 0.0f, 1.0f),
                               std::clamp(opts.terrainNormalStrength, 0.0f, 2.0f), 0.0f};
            tu->flags2 = Vec4f{0.0f, static_cast<float>(opts.brushShape),
                               (opts.enableWater && env.enableWater) ? 1.0f : 0.0f, env.waterLevel};
            tu->brush = Vec4f{opts.brushWorldPos.x, opts.brushWorldPos.y, opts.brushRadius, elapsedTimeSec_};
            tu->sunDir = Vec4f{sunDir.x, sunDir.y, sunDir.z, env.sunIntensity * (1.0f - nightBlend * 0.45f)};
            tu->sunColor = Vec4f{env.sunColor.r, env.sunColor.g, env.sunColor.b, env.ambientIntensity};
            tu->ambientColor = Vec4f{env.ambientColor.r, env.ambientColor.g, env.ambientColor.b, 0.0f};
            tu->camPos = Vec4f{eyePos.x, eyePos.y, eyePos.z, fogDens};
            tu->fogColor = Vec4f{fogCol.r, fogCol.g, fogCol.b, 0.0f};
            tu->waterColor = Vec4f{env.waterColor.r, env.waterColor.g, env.waterColor.b, 0.0f};
        }
        dev_->setTextureUnit(0, fogTex_);
        dev_->setTextureUnit(1, shadowDepthTex_);

        bool bindTerTex = useHd && hasHdTerrainTex_;
        // Per-tileset custom material pack: a textures/terrain/<set>/ directory packed in the map
        // replaces both albedo and normal maps for the active tileset.
        std::string_view customSet;
        if (opts.tileset >= 0 && opts.tileset < 4) {
            customSet = opts.tilesetTextureSets[static_cast<std::size_t>(opts.tileset)];
        }
        auto customMaterialTex = [&](const char* material, bool normal, TextureHandle fallback) -> TextureHandle {
            if (customSet.empty()) return fallback;
            std::string key = std::string(customSet) + "/" + material + (normal ? "_normal" : "");
            auto& cache = normal ? customTerrainNormalTex_ : customTerrainAlbedoTex_;
            if (auto it = cache.find(key); it != cache.end()) return it->second;
            const RgbaImage* img = normal ? hdPack_.findTerrainNormalTexture(key) : hdPack_.findTerrainTexture(key);
            if (!img) return fallback;
            const TextureHandle tex = uploadRgbaTexture(*img, SamplerKind::LinearRepeat, true);
            cache[key] = tex;
            return tex;
        };
        auto pickTex = [](TextureHandle preferred, TextureHandle fallback) { return preferred ? preferred : fallback; };
        TextureHandle tg = terrainLayerTexture(0, opts.tileset, customSet);
        TextureHandle td = terrainLayerTexture(1, opts.tileset, customSet);
        TextureHandle ts = terrainLayerTexture(2, opts.tileset, customSet);
        TextureHandle tn = terrainLayerTexture(3, opts.tileset, customSet);
        TextureHandle tgH = terrainLayerTexture(4, opts.tileset, customSet);
        TextureHandle tdH = terrainLayerTexture(5, opts.tileset, customSet);
        TextureHandle tsH = terrainLayerTexture(6, opts.tileset, customSet);
        TextureHandle tnH = terrainLayerTexture(7, opts.tileset, customSet);
        if (!customSet.empty()) {
            // A custom pack may omit detail layers; reuse the matching base material.
            if (!tgH) tgH = tg;
            if (!tdH) tdH = td;
            if (!tsH) tsH = ts;
            if (!tnH) tnH = tn;
            bindTerTex = useHd && tg && td && ts && tn;
        }
        TextureHandle tgn = terGrassNormalTex_, tdn = terDirtNormalTex_, tsn = terStoneNormalTex_, tnn = terSnowNormalTex_;
        if (!customSet.empty()) {
            if (TextureHandle n = terrainLayerNormalTexture(0, customSet)) tgn = n;
            if (TextureHandle n = terrainLayerNormalTexture(1, customSet)) tdn = n;
            if (TextureHandle n = terrainLayerNormalTexture(2, customSet)) tsn = n;
            if (TextureHandle n = terrainLayerNormalTexture(3, customSet)) tnn = n;
        } else if (opts.tileset == 1) {
            tgn = pickTex(terAutumnNormalTex_, terGrassNormalTex_);
            tnn = terGrassNormalTex_;
        } else if (opts.tileset == 2) {
            tgn = terSnowNormalTex_;
            tdn = pickTex(terCliffIceNormalTex_, terDirtNormalTex_);
            tnn = terSnowNormalTex_;
        } else if (opts.tileset == 3) {
            tgn = pickTex(terCliffSandNormalTex_, terGrassNormalTex_);
            tdn = pickTex(terCliffLavaNormalTex_, terDirtNormalTex_);
            tnn = terDirtNormalTex_;
        }
        if (!tgH) tgH = tg;
        if (!tdH) tdH = td;
        if (!tsH) tsH = ts;
        if (!tnH) tnH = tn;
        // Cliff type is global for the map: select one active material and bind it, avoiding
        // texture-unit aliasing between variant albedo and variant normal maps.
        TextureHandle customCliffAlbedo = customMaterialTex("cliff", false, 0);
        TextureHandle customCliffNormal = customMaterialTex("cliff", true, 0);
        TextureHandle cliffAlbedo = customCliffAlbedo ? customCliffAlbedo : terCliffTex_;
        TextureHandle cliffNormal = customCliffNormal ? customCliffNormal : terCliffNormalTex_;
        if (!customCliffAlbedo && opts.cliffType == 1) {
            cliffAlbedo = pickTex(terCliffIceTex_, terCliffTex_);
            cliffNormal = pickTex(terCliffIceNormalTex_, terCliffNormalTex_);
        } else if (!customCliffAlbedo && opts.cliffType == 2) {
            cliffAlbedo = pickTex(terCliffLavaTex_, terCliffTex_);
            cliffNormal = pickTex(terCliffLavaNormalTex_, terCliffNormalTex_);
        } else if (!customCliffAlbedo && opts.cliffType == 3) {
            cliffAlbedo = pickTex(terCliffSandTex_, terCliffTex_);
            cliffNormal = pickTex(terCliffSandNormalTex_, terCliffNormalTex_);
        }
        if (!tgn) tgn = terGrassNormalTex_;
        if (!tdn) tdn = terDirtNormalTex_;
        if (!tsn) tsn = terStoneNormalTex_;
        if (!tnn) tnn = terSnowNormalTex_;
        bool bindTerNormal = useHd && tgn && tdn && tsn && tnn && cliffNormal;
        if (tu) {
            tu->flags1.w = bindTerTex ? 1.0f : 0.0f;
            tu->flags2.x = bindTerNormal ? 1.0f : 0.0f;
        }
        if (bindTerTex) {
            dev_->setTextureUnit(2, tg);
            dev_->setTextureUnit(3, td);
            dev_->setTextureUnit(4, ts);
            dev_->setTextureUnit(5, tn);
            dev_->setTextureUnit(6, cliffAlbedo);
            dev_->setTextureUnit(12, tgH);
            dev_->setTextureUnit(13, tdH);
            dev_->setTextureUnit(14, tsH);
            dev_->setTextureUnit(15, tnH);
        }
        if (bindTerNormal) {
            dev_->setTextureUnit(7, tgn);
            dev_->setTextureUnit(8, tdn);
            dev_->setTextureUnit(9, tsn);
            dev_->setTextureUnit(10, tnn);
            dev_->setTextureUnit(11, cliffNormal);
        }

        constexpr float kChunkLod2DistSq = 135.0f * 135.0f;
        // Conservative XZ frustum window narrows 720x720+ chunk iteration before exact 6-plane AABB tests.
        int32_t tCx0 = 0, tCx1 = terrainChunksX_ - 1;
        int32_t tCy0 = 0, tCy1 = terrainChunksY_ - 1;
        if (terrainChunksX_ > 0 && terrainChunksY_ > 0 &&
            static_cast<int32_t>(terrainChunks_.size()) == terrainChunksX_ * terrainChunksY_) {
            const float zNear = std::clamp(camera.nearZ, 0.05f, 5.0f);
            const float zFar = std::max(zNear + 10.0f, std::clamp(camera.farZ, 50.0f, 2000.0f));
            float minX = eyePos.x, maxX = eyePos.x;
            float minZ = eyePos.z, maxZ = eyePos.z;
            if (camera.orthographicTopDown) {
                const float halfH = std::max(4.0f, camera.distance * 0.52f);
                const float halfW = halfH * std::max(0.25f, aspect);
                const float span = std::hypot(halfW, halfH) + 12.0f;
                minX = camera.target.x - span;
                maxX = camera.target.x + span;
                minZ = camera.target.z - span;
                maxZ = camera.target.z + span;
            } else {
                const Vec3 fwd = camera.forwardVector();
                const Vec3 right = camera.rightVector();
                const Vec3 up = Vec3::cross(right, fwd).normalized();
                const float halfH = std::tan(camera.fovRad * 0.5f) * zFar * 1.12f;
                const float halfW = halfH * std::max(0.25f, aspect);
                const float floorY = terrainMinY_ - 4.0f;
                for (int sx : {-1, 1}) {
                    for (int sy : {-1, 1}) {
                        const Vec3 ray = fwd * zFar + right * (halfW * static_cast<float>(sx)) + up * (halfH * static_cast<float>(sy));
                        float tMax = 1.0f;
                        if (ray.y < -0.05f && eyePos.y > floorY) {
                            tMax = std::clamp((floorY - eyePos.y) / ray.y, 0.0f, 1.0f);
                        }
                        const Vec3 pt = eyePos + ray * tMax;
                        minX = std::min(minX, pt.x);
                        maxX = std::max(maxX, pt.x);
                        minZ = std::min(minZ, pt.z);
                        maxZ = std::max(maxZ, pt.z);
                    }
                }
                // Generous margin covers camera shake, roll, and tall cliffs.
                constexpr float kPad = 14.0f;
                minX -= kPad; maxX += kPad;
                minZ -= kPad; maxZ += kPad;
            }
            const float chunkSpan = 32.0f * std::max(0.01f, terrain.tileSize());
            tCx0 = std::clamp(static_cast<int32_t>(std::floor(minX / chunkSpan)), 0, terrainChunksX_ - 1);
            tCx1 = std::clamp(static_cast<int32_t>(std::floor(maxX / chunkSpan)), 0, terrainChunksX_ - 1);
            tCy0 = std::clamp(static_cast<int32_t>(std::floor(minZ / chunkSpan)), 0, terrainChunksY_ - 1);
            tCy1 = std::clamp(static_cast<int32_t>(std::floor(maxZ / chunkSpan)), 0, terrainChunksY_ - 1);
            const int32_t windowChunks = (tCx1 - tCx0 + 1) * (tCy1 - tCy0 + 1);
            frameStats_.culledObjects += static_cast<uint32_t>(std::max(0, static_cast<int32_t>(terrainChunks_.size()) - windowChunks));
        }
        for (int32_t cy = tCy0; cy <= tCy1; ++cy) {
            const int32_t row = cy * terrainChunksX_;
            for (int32_t cx = tCx0; cx <= tCx1; ++cx) {
                const auto& c = terrainChunks_[static_cast<std::size_t>(row + cx)];
                if (!c.vbo || !c.ebo || c.indexCount <= 0) continue;
                if (!viewFrustum.aabbVisible(c.aabbMin, c.aabbMax)) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                const float dx = c.center.x - eyePos.x;
                const float dy = c.center.y - eyePos.y;
                const float dz = c.center.z - eyePos.z;
                const bool useLod2 = (c.lod2Ebo != 0 && c.lod2IndexCount > 0 && (dx * dx + dy * dy + dz * dz) > kChunkLod2DistSq);
                const int32_t drawCount = useLod2 ? c.lod2IndexCount : c.indexCount;
                dev_->draw(c.vbo, useLod2 ? c.lod2Ebo : c.ebo, drawCount);
                frameStats_.drawCalls++;
                frameStats_.triangles += static_cast<uint32_t>(drawCount / 3);
            }
        }
    }    // Build lookup from prevSnap for smooth position/facing interpolation (reused member map)
    prevByHandle_.clear();
    prevByHandle_.reserve(prevSnap.units.size());
    for (const auto& pu : prevSnap.units) prevByHandle_[pu.handle.pack()] = &pu;
    const auto& prevByHandle = prevByHandle_;
    float alpha = std::clamp(interpAlpha, 0.0f, 1.0f);

    // 1.5 HD Skinned PBR Pass (Doodads + All Units/Heroes/Towers/Bosses from assets/wce_hd_art.wmap!)
    if (useHd && skinnedProg_) {
        dev_->setBlend(BlendMode::None);
        dev_->useProgram(skinnedProg_);
        if (auto* su = static_cast<SkinnedUniforms*>(dev_->uniformData(skinnedProg_))) {
            su->vp = vp;
            su->lightVP = lightVP;
            su->mapParams = Vec4f{terrain.worldWidth(), terrain.worldHeight(),
                                  (opts.enableFogOfWar && !currSnap.fogOfWar.empty()) ? 1.0f : 0.0f,
                                  opts.enableShadows ? 1.0f : 0.0f};
            su->sunDir = Vec4f{sunDir.x, sunDir.y, sunDir.z, 0.0f};
            su->camPos = Vec4f{eyePos.x, eyePos.y, eyePos.z, fogDens};
            su->fogColor = Vec4f{fogCol.r, fogCol.g, fogCol.b, 0.0f};
        }
        dev_->setTextureUnit(2, shadowDepthTex_);
        dev_->setTextureUnit(3, fogTex_);

        visibleHdDoodadsScratch_.clear();
        forDoodadChunksInRange(eyePos.x, eyePos.z, 46.0f, viewFrustum,
                               [&](const DoodadSpatialChunk& ch) {
            for (const auto& entry : ch.entries) {
                if (!entry.hdModel || entry.customMesh) continue;
                const auto& d = *entry.src;
                if (!hiddenDoodadPtrs_.empty() && hiddenDoodadPtrs_.contains(&d)) continue;
                const float ddx = d.x - eyePos.x, ddz = d.y - eyePos.z;
                if (ddx * ddx + ddz * ddz > kLodDoodadDistSq) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                if (!viewFrustum.sphereVisible({d.x, entry.y + 2.2f * d.scale, d.y}, 3.4f * d.scale) ||
                    distSqFromEye({d.x, d.y}, entry.y) > kLodDoodadDistSq) {
                    ++frameStats_.culledObjects; // off-screen or LOD-down to the cheap fallback mesh
                    continue;
                }
                visibleHdDoodadsScratch_.push_back({entry.hdModel, &entry, elapsedTimeSec_ + d.x * 0.37f + d.y * 0.21f});
            }
        });
        if (visibleHdDoodadsScratch_.size() > 1) {
            std::sort(visibleHdDoodadsScratch_.begin(), visibleHdDoodadsScratch_.end(),
                      [](const VisibleHdDoodadDraw& a, const VisibleHdDoodadDraw& b) { return a.gm < b.gm; });
        }
        for (const auto& item : visibleHdDoodadsScratch_) {
            if (const Mat4* joints = evaluateDoodadQuantizedPose(*item.gm, item.phaseSec)) {
                const auto& d = *item.entry->src;
                Color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
                float tintBlend = 0.0f;
                if (!d.colorHex.empty() && ParseHexRgb(d.colorHex, tint)) tintBlend = 0.65f;
                const float lightBoost = ComputePointLightBoostAt(terrain, d.x, item.entry->y + 1.0f * d.scale, d.y);
                drawSkinnedModelPrecomputed(*item.gm, item.entry->worldMat, joints,
                                            tint, tintBlend, lightBoost * 0.28f);
            }
        }
        // Prototype-bound Destructibles mapped to HD GLB models (e.g. ancient_tree -> oak_tree, custom stone/pillar props)
        for (const auto& in : currSnap.interactables) {
            if (in.destroyed) continue;
            bool isDest = (in.kind == 1 || in.kind == 2 || !in.destructibleProtoId.empty());
            if (!isDest || customMeshes_.contains(in.modelKind)) continue;
            if (const auto* gm = resolveInteractableHdModel(in)) {
                float sc = std::clamp(in.scale, 0.3f, 4.0f);
                if (!viewFrustum.sphereVisible({in.pos.x, in.height + 1.4f * sc, in.pos.y}, 3.0f * sc) ||
                    distSqFromEye(in.pos, in.height) > kLodDoodadDistSq) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                float dmgRatio = std::clamp(in.hp / std::max(in.maxHp, 1.0f), 0.0f, 1.0f);
                float wear = 0.65f + 0.35f * dmgRatio;
                Color4 tinted{in.tint.r * wear, in.tint.g * wear, in.tint.b * wear, 1.0f};
                Mat4 model = Mat4::translate({in.pos.x, in.height, in.pos.y}) * Mat4::rotateY(in.yaw) * Mat4::scale({sc, sc, sc});
                drawSkinnedModel(*gm, model, AnimState::Idle, elapsedTimeSec_ + in.pos.x * 0.29f + in.pos.y * 0.17f,
                                 tinted, 0.32f, 0.0f);
            }
        }

        auto isUnitVisibleInFog = [&](const UnitSnapshot& u) -> bool {
            if (!opts.enableFogOfWar || currSnap.fogOfWar.empty() ||
                currSnap.mapWidth <= 0 || currSnap.mapHeight <= 0) {
                return true;
            }
            const int tx = std::clamp(static_cast<int>(std::floor(u.pos.x)), 0, currSnap.mapWidth - 1);
            const int ty = std::clamp(static_cast<int>(std::floor(u.pos.y)), 0, currSnap.mapHeight - 1);
            const std::size_t idx = static_cast<std::size_t>(ty * currSnap.mapWidth + tx);
            if (idx >= currSnap.fogOfWar.size()) return true;
            const uint8_t vis = currSnap.fogOfWar[idx];
            if (u.owner == 0 || u.isStructure) return vis >= 120;
            return vis >= 200;
        };

        for (const auto& u : currSnap.units) {
            if (u.isPolymorphed || u.hiddenFromLocalViewer) continue;
            if (!isUnitVisibleInFog(u)) continue;
            if (camera.isDirectControlMode() &&
                opts.hideUnitInFirstPerson.valid() && u.handle == opts.hideUnitInFirstPerson) {
                continue;
            }
            const auto* gm = resolveUnitHdModel(u);
            if (!gm) continue;
            const float ur = (u.isStructure ? 2.6f : 1.4f) * u.scale;
            if (!viewFrustum.sphereVisible({u.pos.x, u.height + ur * 0.8f, u.pos.y}, ur) ||
                distSqFromEye(u.pos, u.height) > kLodUnitDistSq) {
                ++frameStats_.culledObjects; // off-screen or LOD-down to the cheap fallback box
                continue;
            }
            Vec2 pos = u.pos;
            float facing = u.facing;
            float height = u.height;
            float jumpZ = u.jumpZ;
            float hitFlash = u.hitFlash;
            if (auto it = prevByHandle.find(u.handle.pack()); it != prevByHandle.end()) {
                pos = it->second->pos * (1.0f - alpha) + u.pos * alpha;
                facing = LerpAngle(it->second->facing, u.facing, alpha);
                height = it->second->height * (1.0f - alpha) + u.height * alpha;
                jumpZ = it->second->jumpZ * (1.0f - alpha) + u.jumpZ * alpha;
                hitFlash = it->second->hitFlash * (1.0f - alpha) + u.hitFlash * alpha;
            }
            AnimState visAnim = unitLowerAnim(u);
            float visSec = unitLowerSec(u, visAnim, true);
            applyUnitHitStopPose(u.handle, visAnim, visSec, pos);
            float s = u.scale * (u.isStructure ? 1.10f : 0.92f);
            const float msMain = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
            const float mountSeat = (u.isMounted && !u.isStructure) ? (u.mountRiderHeight * msMain) : 0.0f;
            Mat4 rootWorld = Mat4::translate({pos.x, height + jumpZ + mountSeat, pos.y}) *
                             Mat4::rotateY(facing) *
                             Mat4::scale({s, s, s});
            Color4 tint = u.tint;
            if (u.isStealth) {
                tint.a = 0.42f;
                dev_->setBlend(BlendMode::Alpha);
            }
            float teamBlend = (u.owner == 2 || u.owner == 7) ? 0.22f : (u.protoId.starts_with("unit.wow.") ? 0.28f : 0.06f);
            const bool dynamicWeps = u.hasEquipmentSlots && (gm->bodyEbo != 0);
            float emissive = u.isInvulnerable ? 0.35f : ((!dynamicWeps && u.hasWeaponEnchant) ? 0.08f : 0.0f);
            emissive += ComputePointLightBoostAt(terrain, pos.x, height + 1.0f, pos.y) * 0.28f;
            AnimState fromAnim = visAnim;
            float fromSec = visSec, blendA = 1.0f;
            queryUnitAnimBlend(u.handle, visAnim, visSec, fromAnim, fromSec, blendA);
            UpperLayerParams upper;
            const bool hasUpper = queryUnitUpperLayer(u, true, upper);
            const MountPoseParams mountPose = makeMountPose(u);
            const MountPoseParams* mpPtr = mountPose.enabled ? &mountPose : nullptr;
            const bool modularArmor = dynamicWeps && (baseHumanoidArmorModel_ != nullptr);
            auto poseIt = frameUnitPoses_.find(u.handle.pack());
            SkeletonSocketCache localSockets;
            const SkeletonSocketCache* activeSockets = nullptr;
            if (modularArmor) {
                if (poseIt != frameUnitPoses_.end() && poseIt->second.hasSockets) {
                    activeSockets = &poseIt->second.sockets;
                } else {
                    evaluateSkinnedSockets(*gm, visAnim, visSec, fromAnim, fromSec, blendA,
                                           hasUpper ? &upper : nullptr, localSockets, mpPtr);
                    if (localSockets.valid) activeSockets = &localSockets;
                }
                if (activeSockets && activeSockets->valid) {
                    drawModularHeroArmorHd(rootWorld, *activeSockets, u.armorVisuals, tint, false,
                                           hitFlash, u.procGlowStrength, u.procGlowColor, false);
                }
            } else if (poseIt != frameUnitPoses_.end() && poseIt->second.hasJoints && (!dynamicWeps || poseIt->second.hasSockets)) {
                drawSkinnedModelPrecomputed(*gm, rootWorld, poseIt->second.joints.data(), tint, teamBlend, emissive,
                                            hitFlash, u.procGlowStrength, u.procGlowColor, dynamicWeps);
                if (dynamicWeps && poseIt->second.hasSockets) activeSockets = &poseIt->second.sockets;
            } else {
                drawSkinnedModel(*gm, rootWorld, visAnim, visSec, tint, teamBlend, emissive, fromAnim, fromSec, blendA, hitFlash,
                                 hasUpper ? &upper : nullptr, u.procGlowStrength, u.procGlowColor,
                                 dynamicWeps, dynamicWeps ? &localSockets : nullptr, mpPtr);
                if (dynamicWeps && localSockets.valid) activeSockets = &localSockets;
            }
            if (dynamicWeps && activeSockets && activeSockets->valid) {
                drawEquippedWeaponsHd(rootWorld, *activeSockets, u.weaponsUnsheathed,
                                      u.mainHandWeaponType, u.mainHandHandedness, u.mainHandItemId,
                                      u.hasWeaponEnchant, u.weaponEnchantGlow,
                                      u.offHandWeaponType, u.offHandHandedness, u.offHandItemId,
                                      u.hasShield, u.hasOffHandEnchant, u.offHandEnchantGlow,
                                      hitFlash, u.procGlowStrength, u.procGlowColor, false);
            }
            if (u.isStealth) dev_->setBlend(BlendMode::None);
        }

        // 1.5b HD PBR Ground Item Loot Chests (replaces low-poly lootChestMesh_ when HD chest GLB is packed)
        if (auto itChest = hdModels_.find("chest"); itChest != hdModels_.end()) {
            for (const auto& gi : currSnap.groundItems) {
                if (!viewFrustum.sphereVisible({gi.pos.x, gi.height + 0.5f, gi.pos.y}, 1.2f)) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                const float spin = static_cast<float>(currSnap.tick) * 0.04f;
                const float hover = 0.05f + 0.035f * std::sin(spin * 2.5f);
                const Color4 rCol = ItemRarityColor(gi.rarity);
                const Mat4 chestM = Mat4::translate({gi.pos.x, gi.height + hover, gi.pos.y}) *
                                    Mat4::rotateY(spin * 0.55f) *
                                    Mat4::scale({0.62f, 0.62f, 0.62f});
                drawSkinnedModel(itChest->second, chestM, AnimState::Idle, elapsedTimeSec_, rCol, 0.24f, 0.14f);
            }
        }

        // 1.5c HD PBR 3D Projectiles (arrow / frost bolt / fireball / shadow orb / orb)
        {
            const Vec3 projCamEye = camera.eyePosition();
            const bool projFp = (camera.followMode == CameraFollowMode::FirstPerson);
            const bool projTp = (camera.followMode == CameraFollowMode::ThirdPersonFollow);
            for (const auto& p : currSnap.projectiles) {
                const Vec3 pWorld{p.pos.x, p.height, p.pos.y};
                if (!viewFrustum.sphereVisible(pWorld, std::max(1.0f, p.radius * 3.0f))) {
                    ++frameStats_.culledObjects;
                    continue;
                }
                if (projFp && (pWorld - projCamEye).length() <= 0.85f) continue;
                if (projTp && (pWorld - projCamEye).length() <= 0.55f) continue;

                const GpuSkinnedModel* pgm = nullptr;
                if (!p.modelKind.empty()) {
                    if (auto itP = hdModels_.find(p.modelKind); itP != hdModels_.end()) pgm = &itP->second;
                }
                if (!pgm) {
                    const char* fbKey = (p.school == DamageSchool::Frost) ? "proj_frost_bolt"
                                      : (p.school == DamageSchool::Fire)  ? "proj_fireball"
                                      : (p.school == DamageSchool::Shadow)? "proj_shadow_orb"
                                      : (p.school == DamageSchool::Physical) ? "proj_arrow" : "orb";
                    if (auto itP = hdModels_.find(fbKey); itP != hdModels_.end()) pgm = &itP->second;
                    else if (auto itOrb = hdModels_.find("orb"); itOrb != hdModels_.end()) pgm = &itOrb->second;
                }
                if (!pgm) continue;

                const bool isArrow = (p.modelKind == "proj_arrow" || p.protoId == "projectile.base.arrow");
                float sc = std::clamp(p.radius * (isArrow ? 2.4f : 1.35f), 0.32f, 0.92f);
                if (projFp) sc *= 0.82f;
                const float yaw = std::atan2(p.dir.x, p.dir.y);
                const Mat4 pm = Mat4::translate(pWorld) * Mat4::rotateY(yaw) * Mat4::scale({sc, sc, sc});
                drawSkinnedModel(*pgm, pm, AnimState::Move, elapsedTimeSec_ * 2.2f, p.color,
                                 isArrow ? 0.10f : 0.35f, isArrow ? 0.12f : 0.65f);
            }
        }
    }

    // 1.75 Procedural Skybox (after opaque terrain/HD units at z=1.0 with LEQUAL Early-Z rejection)
    if (opts.enableSkybox && skyProg_ && fsQuadMesh_.valid()) {
        dev_->useProgram(skyProg_);
        const Vec3 fwd = camera.forwardVector();
        const Vec3 right = camera.rightVector();
        const Vec3 up = Vec3::cross(right, fwd).normalized();
        if (auto* su = static_cast<SkyUniforms*>(dev_->uniformData(skyProg_))) {
            su->camForward = Vec4f{fwd.x, fwd.y, fwd.z, 0.0f};
            su->camRight = Vec4f{right.x, right.y, right.z, 0.0f};
            su->camUp = Vec4f{up.x, up.y, up.z, 0.0f};
            su->params = Vec4f{std::tan(std::max(0.05f, camera.fovRad) * 0.5f), aspect,
                               camera.orthographicTopDown ? 1.0f : 0.0f, nightBlend};
            su->sunDir = Vec4f{sunDir.x, sunDir.y, sunDir.z, 0.0f};
            su->skyTop = Vec4f{skyCol.r, skyCol.g, skyCol.b, 0.0f};
            su->skyHorizon = Vec4f{horizonCol.r, horizonCol.g, horizonCol.b, 0.0f};
        }
        dev_->setDepthTest(true);
        dev_->setDepthWrite(false);
        dev_->setBlend(BlendMode::None);
        dev_->draw(fsQuadMesh_.vbo, fsQuadMesh_.ebo, fsQuadMesh_.indexCount);
        dev_->setDepthWrite(true);
        frameStats_.drawCalls++;
        frameStats_.triangles += 2;
    }

    // 2. Render Fallback Entities, Custom Meshes, Water, Gizmos, Regions, Projectiles & Spell VFX
    dev_->setBlend(BlendMode::Alpha);
    dev_->useProgram(entityProg_);
    if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = vp;

    // Animated Translucent Water Plane (uses HD water.png when HD pack loaded!)
    if (opts.enableWater && env.enableWater) {
        float waveY = env.waterLevel + 0.03f * std::sin(elapsedTimeSec_ * 2.2f);
        if (useHd && terWaterTex_ && fxQuadProg_) {
            dev_->useProgram(fxQuadProg_);
            if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
            Mat4 wm = Mat4::translate({terrain.worldWidth() * 0.5f, waveY - 0.06f, terrain.worldHeight() * 0.5f}) *
                      Mat4::scale({terrain.worldWidth(), 1.0f, terrain.worldHeight()});
            drawFxQuad(wm, terWaterTex_, {elapsedTimeSec_ * 0.05f, elapsedTimeSec_ * 0.03f},
                       {terrain.worldWidth() * 0.28f, terrain.worldHeight() * 0.28f},
                       {std::min(1.0f, env.waterColor.r + 0.55f), std::min(1.0f, env.waterColor.g + 0.42f),
                        std::min(1.0f, env.waterColor.b + 0.28f), env.waterColor.a}, true);
            dev_->useProgram(entityProg_);
        } else {
            Mat4 wm = Mat4::translate({0.0f, waveY - 0.08f, 0.0f}) *
                      Mat4::scale({terrain.worldWidth(), 1.0f, terrain.worldHeight()});
            drawMesh(quadMesh_, wm, env.waterColor, 0.25f);
        }
    }

    // Local water / lava bodies defined on the terrain.
    if (opts.showWaterBodies) {
        for (const auto& wb : terrain.waterBodies()) {
            if (!wb.enabled) continue;
            const float spanX = wb.bounds.maxX - wb.bounds.minX;
            const float spanZ = wb.bounds.maxY - wb.bounds.minY;
            if (spanX <= 0.05f || spanZ <= 0.05f) continue;
            const Vec2 center = wb.bounds.center();
            const float flow = elapsedTimeSec_ * wb.flowSpeed;
            const bool isLava = (wb.kind == 1);
            if (isLava) {
                dev_->useProgram(entityProg_);
                dev_->setDepthWrite(false);
                Color4 lc = wb.color;
                if (lc.a < 0.99f) lc.a = 0.95f;
                lc.a = std::min(lc.a, 0.96f);
                const float pulse = 0.88f + 0.12f * std::sin(elapsedTimeSec_ * 2.4f + center.x * 0.3f);
                drawMesh(quadMesh_, Mat4::translate({wb.bounds.minX, wb.surfaceLevel + 0.02f, wb.bounds.minY}) *
                                     Mat4::scale({spanX, 1.0f, spanZ}), lc, pulse);
                drawMesh(quadMesh_, Mat4::translate({wb.bounds.minX + std::fmod(std::abs(flow) * 0.2f, 1.0f), wb.surfaceLevel + 0.04f, wb.bounds.minY}) *
                                     Mat4::scale({spanX * 0.5f, 1.0f, spanZ * 0.5f}),
                         {std::min(1.0f, lc.r + 0.1f), std::min(1.0f, lc.g + 0.25f), lc.b * 0.5f, 0.22f}, 1.0f);
                dev_->setDepthWrite(true);
            } else if (useHd && terWaterTex_ && fxQuadProg_) {
                dev_->useProgram(fxQuadProg_);
                if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
                dev_->setDepthWrite(false);
                const float spd = (wb.flowSpeed == 1.0f) ? 1.0f : (wb.flowSpeed * 0.2f);
                Mat4 wm = Mat4::translate({center.x, wb.surfaceLevel + 0.015f, center.y}) *
                          Mat4::scale({spanX, 1.0f, spanZ});
                drawFxQuad(wm, terWaterTex_, {elapsedTimeSec_ * 0.05f * spd, elapsedTimeSec_ * 0.03f * spd},
                           {spanX * 0.28f, spanZ * 0.28f}, wb.color, true);
                dev_->setDepthWrite(true);
                dev_->useProgram(entityProg_);
            } else {
                dev_->useProgram(entityProg_);
                dev_->setDepthWrite(false);
                drawMesh(quadMesh_, Mat4::translate({wb.bounds.minX, wb.surfaceLevel + 0.015f, wb.bounds.minY}) *
                                     Mat4::scale({spanX, 1.0f, spanZ}), wb.color, 0.25f);
                dev_->setDepthWrite(true);
            }
        }
    }

    // Doodads fallback (only when HD model wasn't drawn or custom glTF mesh is assigned; GPU-instanced for trees & rocks)
    instancedScratch_.clear();
    instancedScratch2_.clear();
    forDoodadChunksInRange(eyePos.x, eyePos.z, 190.0f, viewFrustum,
                           [&](const DoodadSpatialChunk& ch) {
        for (const auto& entry : ch.entries) {
            const auto& d = *entry.src;
            if (!hiddenDoodadPtrs_.empty() && hiddenDoodadPtrs_.contains(&d)) continue;
            const float ddx = d.x - eyePos.x, ddz = d.y - eyePos.z;
            if (ddx * ddx + ddz * ddz > kMaxFallbackDoodadDistSq) {
                ++frameStats_.culledObjects;
                continue;
            }
            if (!viewFrustum.sphereVisible({d.x, entry.y + 2.2f * d.scale, d.y}, 3.4f * d.scale)) {
                ++frameStats_.culledObjects;
                continue;
            }
            const bool skinnedDrawn = useHd && skinnedProg_ && !entry.customMesh && entry.hdModel != nullptr &&
                                      distSqFromEye({d.x, d.y}, entry.y) <= kLodDoodadDistSq;
            Color4 tintMul{1.0f, 1.0f, 1.0f, 1.0f};
            bool tinted = !d.colorHex.empty() && ParseHexRgb(d.colorHex, tintMul);
            auto applyTint = [&](Color4 base) {
                if (!tinted) return base;
                return Color4{base.r * tintMul.r, base.g * tintMul.g, base.b * tintMul.b, base.a};
            };
            const float dEm = ComputePointLightBoostAt(terrain, d.x, entry.y + d.scale, d.y) * 0.28f;
            if (entry.customMesh) {
                drawMesh(*entry.customMesh, entry.worldMat, applyTint({0.62f, 0.78f, 1.0f, 1.0f}), 0.35f + dEm);
            } else if (!skinnedDrawn) {
                if (entry.isRock) {
                    const Color4 rc = applyTint({0.48f, 0.50f, 0.52f, 1.0f});
                    instancedScratch2_.push_back({entry.worldMat, Vec4f{rc.r, rc.g, rc.b, rc.a}, Vec4f{dEm, 0.0f, 0.0f, 0.0f}});
                } else {
                    const Color4 tc = applyTint({0.16f, 0.44f, 0.19f, 1.0f});
                    instancedScratch_.push_back({entry.worldMat, Vec4f{tc.r, tc.g, tc.b, tc.a}, Vec4f{dEm, 0.0f, 0.0f, 0.0f}});
                }
            }
        }
    });
    if (!instancedScratch_.empty() || !instancedScratch2_.empty()) {
        dev_->setBlend(BlendMode::None);
        flushEntityInstances(treeMesh_, vp, instancedScratch_);
        flushEntityInstances(rockMesh_, vp, instancedScratch2_);
        dev_->setBlend(BlendMode::Alpha);
    }

    auto isFallbackUnitVisibleInFog = [&](const UnitSnapshot& u) -> bool {
        if (!opts.enableFogOfWar || currSnap.fogOfWar.empty() ||
            currSnap.mapWidth <= 0 || currSnap.mapHeight <= 0) {
            return true;
        }
        const int tx = std::clamp(static_cast<int>(std::floor(u.pos.x)), 0, currSnap.mapWidth - 1);
        const int ty = std::clamp(static_cast<int>(std::floor(u.pos.y)), 0, currSnap.mapHeight - 1);
        const std::size_t idx = static_cast<std::size_t>(ty * currSnap.mapWidth + tx);
        if (idx >= currSnap.fogOfWar.size()) return true;
        const uint8_t vis = currSnap.fogOfWar[idx];
        if (u.owner == 0 || u.isStructure) return vis >= 120;
        return vis >= 200;
    };

    for (const auto& u : currSnap.units) {
        if (u.hiddenFromLocalViewer) continue;
        if (!isFallbackUnitVisibleInFog(u)) continue;
        if (camera.isDirectControlMode() &&
            opts.hideUnitInFirstPerson.valid() && u.handle == opts.hideUnitInFirstPerson) {
            continue;
        }
        {
            const float ur = (u.isStructure ? 2.6f : 1.4f) * u.scale;
            if (!viewFrustum.sphereVisible({u.pos.x, u.height + ur * 0.8f, u.pos.y}, ur)) {
                ++frameStats_.culledObjects;
                continue;
            }
        }
        Vec2 pos = u.pos;
        float facing = u.facing;
        float height = u.height;
        float jumpZ = u.jumpZ;
        if (auto it = prevByHandle.find(u.handle.pack()); it != prevByHandle.end()) {
            pos = it->second->pos * (1.0f - alpha) + u.pos * alpha;
            facing = LerpAngle(it->second->facing, u.facing, alpha);
            height = it->second->height * (1.0f - alpha) + u.height * alpha;
            jumpZ = it->second->jumpZ * (1.0f - alpha) + u.jumpZ * alpha;
        }

        AnimState fbAnim = u.anim;
        float fbPhaseSec = unitPhaseSec(u, fbAnim, false);
        applyUnitHitStopPose(u.handle, fbAnim, fbPhaseSec, pos);
        AnimState fbLowerAnim = (u.anim == AnimState::Dead) ? AnimState::Dead : u.locomotion;
        float fbLowerSec = u.locomotionPhase;
        float fbAnimPhase = fbPhaseSec;
        if (fbAnim != AnimState::Attack && fbAnim != AnimState::AttackCrit) {
            switch (fbAnim) {
                case AnimState::Idle:   fbAnimPhase = fbPhaseSec * 2.2f; break;
                case AnimState::Move:   fbAnimPhase = fbPhaseSec * 6.2f; break;
                case AnimState::Cast:   fbAnimPhase = fbPhaseSec * 3.5f; break;
                case AnimState::Dead:   fbAnimPhase = fbPhaseSec * 2.5f; break;
                default: break;
            }
        }

        const float msFb = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
        const float mountSeat = (u.isMounted && !u.isStructure) ? (u.mountRiderHeight * msFb) : 0.0f;
        Mat4 rootWorld = Mat4::translate({pos.x, height + jumpZ + mountSeat, pos.y}) *
                         Mat4::rotateY(facing) *
                         Mat4::scale({u.scale, u.scale, u.scale});

        bool drawnHd = useHd && skinnedProg_ && !u.isPolymorphed && (resolveUnitHdModel(u) != nullptr) &&
                       distSqFromEye(u.pos, u.height) <= kLodUnitDistSq;
        float fbFlash = u.hitFlash;
        if (auto it = prevByHandle.find(u.handle.pack()); it != prevByHandle.end()) {
            fbFlash = it->second->hitFlash * (1.0f - alpha) + u.hitFlash * alpha;
        }
        auto applyFlash = [&](Color4 c, float baseEmissive, float& outEmissive) -> Color4 {
            if (fbFlash <= 0.001f) { outEmissive = baseEmissive; return c; }
            const float f = std::clamp(fbFlash * 0.78f, 0.0f, 0.85f);
            outEmissive = std::max(baseEmissive, std::clamp(fbFlash * 0.85f, 0.0f, 0.95f));
            return {c.r * (1.0f - f) + 1.0f * f,
                    c.g * (1.0f - f) + 0.96f * f,
                    c.b * (1.0f - f) + 0.86f * f,
                    c.a};
        };
        if (u.isMounted && !u.isStructure) {
            // Dedicated HD quadruped mount model when packed under its mount model_kind; otherwise
            // the legacy procedural silhouette below is drawn as the distant-LOD fallback.
            const std::string& mkMount = u.mountModelKind;
            const auto itMount = hdModels_.find(mkMount);
            bool drawnMountHd = false;
            if (!mkMount.empty() && itMount != hdModels_.end() &&
                distSqFromEye(u.pos, height) <= kLodUnitDistSq) {
                const float ms = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
                const bool mMoving = (u.locomotion == AnimState::Move || u.locomotion == AnimState::Backpedal ||
                                      u.locomotion == AnimState::Strafe_L || u.locomotion == AnimState::Strafe_R);
                AnimState mAnim = mMoving ? AnimState::Move : AnimState::Idle;
                if (u.anim == AnimState::Dead) mAnim = AnimState::Dead;
                const float mPhase = u.locomotionPhase + static_cast<float>(u.handle.pack() & 7) * 0.13f;
                Mat4 mWorld = Mat4::translate({pos.x, height + jumpZ, pos.y}) *
                              Mat4::rotateY(facing) * Mat4::scale({ms, ms, ms});
                float mem = 0.0f;
                Color4 mCol = applyFlash({1.0f, 1.0f, 1.0f, 1.0f}, 0.0f, mem);
                drawSkinnedModel(itMount->second, mWorld, mAnim, mPhase, mCol, 0.0f, mem);
                drawnMountHd = true;
            }
            if (!drawnMountHd) {
            const float ms = std::clamp(u.mountScale, 0.4f, 3.0f) * std::max(0.55f, u.scale);
            Mat4 mountBase = Mat4::translate({pos.x, height + jumpZ, pos.y}) * Mat4::rotateY(facing) *
                             Mat4::scale({ms, ms, ms});
            const std::string& mk = u.mountModelKind;
            const bool isWolf = mk.find("wolf") != std::string::npos;
            const bool isArmored = mk.find("armored") != std::string::npos || mk.find("warhorse") != std::string::npos;
            const Color4 bodyCol = isWolf ? Color4{0.36f, 0.42f, 0.52f, 1.0f}
                                          : (isArmored ? Color4{0.30f, 0.26f, 0.24f, 1.0f} : Color4{0.52f, 0.33f, 0.18f, 1.0f});
            const Color4 darkCol = isWolf ? Color4{0.20f, 0.24f, 0.31f, 1.0f} : Color4{0.22f, 0.14f, 0.08f, 1.0f};
            const Color4 trimCol = isArmored ? Color4{0.78f, 0.66f, 0.30f, 1.0f}
                                             : (isWolf ? Color4{0.64f, 0.76f, 0.92f, 1.0f} : Color4{0.72f, 0.56f, 0.26f, 1.0f});
            const float bodyLen = isWolf ? 1.24f : 1.18f;
            const float bodyY = isWolf ? 0.68f : 0.84f;
            float mem = 0.0f;
            // torso
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY, 0.0f}) * Mat4::scale({0.38f, 0.42f, bodyLen}),
                     applyFlash(bodyCol, 0.0f, mem), mem);
            // saddle / armor barding
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY + 0.21f, -0.04f}) * Mat4::scale({isArmored ? 0.44f : 0.40f, 0.07f, bodyLen * 0.56f}),
                     applyFlash(trimCol, 0.12f, mem), mem);
            // neck + head (wolf lower & longer)
            const float neckH = isWolf ? 0.34f : 0.50f;
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY + 0.16f + neckH * 0.45f, bodyLen * 0.5f + 0.08f}) *
                                         Mat4::rotateX(-0.36f) * Mat4::scale({0.20f, neckH, 0.22f}),
                     applyFlash(bodyCol, 0.0f, mem), mem);
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY + 0.18f + neckH, bodyLen * 0.5f + (isWolf ? 0.34f : 0.26f)}) *
                                         Mat4::scale({0.20f, 0.20f, isWolf ? 0.42f : 0.38f}),
                     applyFlash(bodyCol, 0.0f, mem), mem);
            // ears
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({-0.07f, bodyY + 0.30f + neckH, bodyLen * 0.5f + 0.12f}) * Mat4::scale({0.055f, 0.12f, 0.055f}),
                     applyFlash(darkCol, 0.0f, mem), mem);
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.07f, bodyY + 0.30f + neckH, bodyLen * 0.5f + 0.12f}) * Mat4::scale({0.055f, 0.12f, 0.055f}),
                     applyFlash(darkCol, 0.0f, mem), mem);
            // tail
            drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY - 0.04f, -bodyLen * 0.5f - 0.08f}) *
                                         Mat4::rotateX(0.42f) * Mat4::scale({0.10f, 0.46f, 0.11f}),
                     applyFlash(darkCol, 0.0f, mem), mem);
            // four legs (subtle gallop swing while moving)
            const bool gallop = (u.locomotion == AnimState::Move) || (u.anim == AnimState::Move) || (u.jumpZ > 0.05f);
            const float legSwing = gallop ? 0.32f * std::sin(elapsedTimeSec_ * 9.0f + static_cast<float>(u.handle.pack() & 7)) : 0.0f;
            const float legX[4] = {-0.20f, 0.20f, -0.20f, 0.20f};
            const float legZ[4] = {bodyLen * 0.38f, bodyLen * 0.38f, -bodyLen * 0.38f, -bodyLen * 0.38f};
            const float legDir[4] = {1.0f, -1.0f, -1.0f, 1.0f};
            const float legH = isWolf ? 0.56f : 0.72f;
            for (int k = 0; k < 4; ++k) {
                const float ang = legSwing * legDir[k];
                drawMesh(boneCubeMesh_, mountBase * Mat4::translate({legX[k], legH * 0.5f, legZ[k]}) * Mat4::rotateX(ang) *
                                             Mat4::scale({0.12f, legH, 0.12f}),
                         applyFlash(k == 0 || k == 1 ? bodyCol : darkCol, 0.0f, mem), mem);
            }
            if (isArmored) {
                // forehead / chest armor plates
                drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY + 0.14f + neckH * 0.95f, bodyLen * 0.5f + 0.17f}) *
                                             Mat4::scale({0.19f, 0.07f, 0.16f}),
                         applyFlash(trimCol, 0.30f, mem), mem);
                drawMesh(boneCubeMesh_, mountBase * Mat4::translate({0.0f, bodyY - 0.02f, bodyLen * 0.5f + 0.02f}) *
                                             Mat4::scale({0.34f, 0.26f, 0.07f}),
                         applyFlash(trimCol, 0.22f, mem), mem);
            }
            }
        }
        if (!drawnHd) {
            const float fbPlBoost = ComputePointLightBoostAt(terrain, pos.x, height + 1.0f, pos.y) * 0.28f;
            if (u.isStructure) {
                float em = 0.0f;
                drawMesh(towerMesh_, rootWorld, applyFlash(u.tint, fbPlBoost, em), em);
            } else if (u.isPolymorphed) {
                // Render hopping fluffy White Sheep 3D model when Polymorphed!
                float hop = std::abs(std::sin(u.animPhase * 2.5f + static_cast<float>(currSnap.tick) * 0.2f)) * 0.22f;
                Mat4 sheepBase = Mat4::translate({pos.x, height + hop, pos.y}) * Mat4::rotateY(facing);
                float em = 0.0f;
                drawMesh(boneCubeMesh_, sheepBase * Mat4::translate({0.0f, 0.45f, 0.0f}) * Mat4::scale({0.58f, 0.44f, 0.78f}),
                         applyFlash({0.96f, 0.96f, 0.98f, 1.0f}, 0.0f, em), em); // wool body
                drawMesh(boneCubeMesh_, sheepBase * Mat4::translate({0.0f, 0.56f, 0.48f}) * Mat4::scale({0.26f, 0.26f, 0.30f}),
                         applyFlash({0.18f, 0.18f, 0.22f, 1.0f}, 0.0f, em), em); // dark sheep head
                const float lx[4] = {-0.18f, 0.18f, -0.18f, 0.18f};
                const float lz[4] = {-0.24f, -0.24f, 0.24f, 0.24f};
                for (int k = 0; k < 4; ++k) {
                    drawMesh(boneCubeMesh_, sheepBase * Mat4::translate({lx[k], 0.15f, lz[k]}) * Mat4::scale({0.10f, 0.30f, 0.10f}),
                             applyFlash({0.20f, 0.20f, 0.22f, 1.0f}, 0.0f, em), em);
                }
            } else {
                // Fallback: Render full 12-bone Forward Kinematics Skeletal Animation!
                const auto& rig = SkeletonSystem::HumanoidRig(u.isHero);
                EvaluatedSkeleton skel;
                if (u.anim != AnimState::Dead && fbLowerAnim != u.anim &&
                    (u.anim == AnimState::Attack || u.anim == AnimState::AttackCrit || u.anim == AnimState::Cast)) {
                    const float upperPhase = (u.anim == AnimState::Cast) ? u.animPhase * 3.5f : u.animPhase;
                    skel = SkeletonSystem::EvaluateHumanoidSplit(rootWorld, fbLowerAnim, u.locomotionPhase,
                                                                 fbLowerAnim, u.locomotionPhase, 1.0f,
                                                                 u.anim, upperPhase, 1.0f, u.isHero, u.isMounted);
                } else {
                    skel = SkeletonSystem::EvaluateHumanoid(rootWorld, u.anim, fbAnimPhase, u.isHero, u.isMounted);
                }
                for (int b = 0; b < kBoneCount; ++b) {
                    if (rig[b].isWeapon) continue;
                    Color4 col = u.tint;
                    float emissive = 0.0f;
                    if (u.procGlowStrength > 0.001f) {
                        const float pulse = 0.65f + 0.35f * std::sin(elapsedTimeSec_ * 8.0f + static_cast<float>(b));
                        const float pg = u.procGlowStrength * pulse * 0.45f;
                        col = {col.r * (1.0f - pg) + u.procGlowColor.r * pg,
                               col.g * (1.0f - pg) + u.procGlowColor.g * pg,
                               col.b * (1.0f - pg) + u.procGlowColor.b * pg, col.a};
                        emissive = std::max(emissive, pg * 0.8f);
                    }
                    if (rig[b].isAccent) {
                        col = u.isHero ? Color4{1.0f, 0.84f, 0.28f, 1.0f}
                                       : Color4{std::min(1.0f, u.tint.r * 1.2f), std::min(1.0f, u.tint.g * 1.2f), std::min(1.0f, u.tint.b * 1.2f), 1.0f};
                    } else {
                        col = {u.tint.r * rig[b].tintScale, u.tint.g * rig[b].tintScale, u.tint.b * rig[b].tintScale, 1.0f};
                    }
                    float finalEm = emissive;
                    drawMesh(boneCubeMesh_, skel.segmentWorld[b], applyFlash(col, emissive, finalEm), finalEm);

                    if (opts.showSkeletonJoints) {
                        Mat4 jM = skel.jointWorld[b] * Mat4::scale({0.45f, 0.45f, 0.45f});
                        drawMesh(sphereMesh_, jM, {1.0f, 0.95f, 0.15f, 1.0f}, 1.0f);
                    }
                }
                drawFallbackWeapons(skel.jointWorld[kBoneWeapon], skel.jointWorld[kBoneForearmL],
                                    skel.jointWorld[kBoneSpine], skel.jointWorld[kBonePelvis],
                                    u.isHero, u.hasEquipmentSlots, u.weaponVisualKind,
                                    u.mainHandWeaponType, u.mainHandHandedness, u.hasWeaponEnchant, u.weaponEnchantGlow,
                                    u.offHandWeaponType, u.hasShield, u.hasOffHandEnchant, u.offHandEnchantGlow,
                                    u.weaponsUnsheathed, fbFlash);
            }
        } else if (opts.showSkeletonJoints) {
            auto skel = SkeletonSystem::EvaluateHumanoid(rootWorld, u.anim, u.animPhase, u.isHero);
            for (int b = 0; b < kBoneCount; ++b) {
                drawMesh(sphereMesh_, skel.jointWorld[b] * Mat4::scale({0.35f, 0.35f, 0.35f}), {1.0f, 0.95f, 0.15f, 1.0f}, 1.0f);
            }
        }

        // Selection ring (uses HD textured selection_ring.png when available!)
        if (selectedUnits.contains(u.handle)) {
            if (useHd && fxSelRingTex_ && fxQuadProg_) {
                dev_->useProgram(fxQuadProg_);
                if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
                dev_->setDepthWrite(false);
                Mat4 rm = Mat4::translate({pos.x, height + 0.09f, pos.y}) *
                          Mat4::rotateY(elapsedTimeSec_ * 0.9f) *
                          Mat4::scale({u.radius * 3.4f, 1.0f, u.radius * 3.4f});
                drawFxQuad(rm, fxSelRingTex_, {0.0f, 0.0f}, {1.0f, 1.0f}, {0.35f, 1.0f, 0.50f, 0.95f});
                dev_->setDepthWrite(true);
                dev_->useProgram(entityProg_);
            } else {
                Mat4 ringM = Mat4::translate({pos.x, height + 0.05f, pos.y}) *
                             Mat4::scale({u.radius * 1.65f, 1.0f, u.radius * 1.65f});
                drawMesh(ringMesh_, ringM, {0.2f, 1.0f, 0.35f, 0.92f}, 0.9f);
            }
        }

        // Entangling Roots visual emerald vine ring around rooted unit!
        if (u.isRooted) {
            Mat4 rootM = Mat4::translate({pos.x, height + 0.14f, pos.y}) *
                         Mat4::scale({u.radius * 1.45f, 1.0f, u.radius * 1.45f});
            drawMesh(ringMesh_, rootM, {0.22f, 0.95f, 0.38f, 0.92f}, 0.95f);
        }
        // Stun halo, WoW-style Invulnerable Golden Bubble & Absorb Shield Ellipsoid (replaces debug boneCubeMesh_ shells)
        if (u.isStunned) {
            Mat4 stunM = Mat4::translate({pos.x, height + 1.85f, pos.y}) * Mat4::scale({0.65f, 1.0f, 0.65f});
            drawMesh(ringMesh_, stunM, {1.0f, 0.9f, 0.15f, 0.95f}, 1.0f);
        }
        if (u.isInvulnerable || u.shieldAmount > 0.1f) {
            const bool divine = u.isInvulnerable;
            const float t = elapsedTimeSec_;
            const float pulse = 1.0f + 0.015f * std::sin(t * 4.2f);
            const float rx = (u.isStructure ? std::max(1.8f, u.radius * 1.35f)
                                            : std::max(0.92f, u.radius * 1.68f)) * pulse;
            const float rz = rx;
            const float ry = u.isStructure ? (rx * 0.92f) : (rx * 1.36f);
            const float cy = height + ry - 0.03f;
            const Color4 rimCol = divine ? Color4{1.0f, 0.88f, 0.38f, 1.0f} : Color4{0.56f, 0.80f, 1.0f, 1.0f};

            dev_->setDepthWrite(false);
            // 1) Translucent shaded ellipsoid membrane (keeps hero & weapon readable inside WoW-style bubble)
            dev_->setBlend(BlendMode::Alpha);
            drawMesh(bubbleSphereMesh_, Mat4::translate({pos.x, cy, pos.y}) * Mat4::scale({rx, ry, rz}),
                     divine ? Color4{1.0f, 0.78f, 0.22f, 0.13f} : Color4{0.36f, 0.62f, 1.0f, 0.11f}, 0.45f);

            // 2) Three concentric additive halo shells: optical path length is longer at grazing angles,
            //    producing a natural soft Fresnel rim glow around a smooth ellipsoid (no wide flat bands).
            dev_->setBlend(BlendMode::Additive);
            drawMesh(bubbleSphereMesh_,
                     Mat4::translate({pos.x, cy, pos.y}) * Mat4::scale({rx * 1.025f, ry * 1.025f, rz * 1.025f}),
                     {rimCol.r, rimCol.g, rimCol.b, divine ? 0.09f : 0.08f}, 1.0f);
            drawMesh(bubbleSphereMesh_,
                     Mat4::translate({pos.x, cy, pos.y}) * Mat4::scale({rx * 1.055f, ry * 1.055f, rz * 1.055f}),
                     {rimCol.r, rimCol.g, rimCol.b, divine ? 0.06f : 0.052f}, 1.0f);
            drawMesh(bubbleSphereMesh_,
                     Mat4::translate({pos.x, cy, pos.y}) * Mat4::scale({rx * 1.095f, ry * 1.095f, rz * 1.095f}),
                     {rimCol.r, rimCol.g, rimCol.b, divine ? 0.035f : 0.03f}, 1.0f);

            // 3) Ground-hugging twin seal rings (ringMesh_ lies flat in XZ natively; never intersects ground)
            const float spin = (divine ? 0.55f : -0.75f) * t;
            Mat4 sealInnerM = Mat4::translate({pos.x, height + 0.06f, pos.y}) * Mat4::rotateY(spin) *
                              Mat4::scale({rx * 1.08f, 1.0f, rz * 1.08f});
            drawMesh(ringMesh_, sealInnerM, {rimCol.r, rimCol.g, rimCol.b, divine ? 0.50f : 0.44f}, 1.0f);
            Mat4 sealOuterM = Mat4::translate({pos.x, height + 0.05f, pos.y}) * Mat4::rotateY(-spin * 0.6f) *
                              Mat4::scale({rx * (1.24f + 0.03f * std::sin(t * 3.0f)), 1.0f,
                                           rz * (1.24f + 0.03f * std::sin(t * 3.0f))});
            drawMesh(ringMesh_, sealOuterM, {rimCol.r, rimCol.g, rimCol.b, divine ? 0.26f : 0.22f}, 1.0f);

            dev_->setBlend(BlendMode::Alpha);
            dev_->setDepthWrite(true);
        }
        if (u.isStealth) {
            Mat4 stlM = Mat4::translate({pos.x, height + 0.10f, pos.y}) * Mat4::scale({0.85f, 1.0f, 0.85f});
            drawMesh(ringMesh_, stlM, {0.55f, 0.35f, 0.95f, 0.55f}, 0.8f);
        }
        // Proc flowing-sheen aura: pulsing waist & shoulder rings + rising shimmer ring (works for HD & fallback).
        if (u.procGlowStrength > 0.001f && !u.isStructure && u.anim != AnimState::Dead) {
            const float pg = std::clamp(u.procGlowStrength, 0.0f, 1.0f);
            const float t = elapsedTimeSec_;
            const Color4 col{u.procGlowColor.r, u.procGlowColor.g, u.procGlowColor.b, 0.55f + 0.35f * pg};
            const float waistR = u.radius * (1.7f + 0.15f * std::sin(t * 7.0f));
            Mat4 r1 = Mat4::translate({pos.x, height + 0.75f + 0.12f * std::sin(t * 4.5f), pos.y}) *
                      Mat4::rotateY(t * 2.8f) * Mat4::scale({waistR, 1.0f, waistR});
            drawMesh(ringMesh_, r1, col, 1.0f);
            const float riseFrac = std::fmod(t * 1.4f, 1.0f);
            const float shoulderR = u.radius * (2.0f - 0.7f * riseFrac);
            Mat4 r2 = Mat4::translate({pos.x, height + 0.25f + riseFrac * 1.5f, pos.y}) *
                      Mat4::scale({shoulderR, 1.0f, shoulderR});
            drawMesh(ringMesh_, r2, {u.procGlowColor.r, u.procGlowColor.g, u.procGlowColor.b,
                                     pg * (1.0f - riseFrac) * 0.85f}, 1.0f);
        }

        // Collision circle debug overlay
        if (opts.showColliders) {
            Mat4 colM = Mat4::translate({pos.x, height + 0.08f, pos.y}) *
                        Mat4::scale({u.radius, 1.0f, u.radius});
            Color4 cc = u.isStructure ? Color4{1.0f, 0.55f, 0.1f, 0.9f} : Color4{0.15f, 0.95f, 1.0f, 0.9f};
            drawMesh(ringMesh_, colM, cc, 1.0f);
        }
    }

    // Ground Items (HD PBR chest drawn in skinned pass; fallback low-poly chest here; rarity crystal, ground halos & sky beacons drawn in Additive Volumetric Pass)
    const bool hasHdLootChest = useHd && skinnedProg_ && hdModels_.contains("chest");
    if (!hasHdLootChest) {
        for (const auto& gi : currSnap.groundItems) {
            float spin = static_cast<float>(currSnap.tick) * 0.04f;
            float hover = 0.06f + 0.04f * std::sin(spin * 2.5f);
            Color4 rCol = ItemRarityColor(gi.rarity);
            Mat4 chestM = Mat4::translate({gi.pos.x, gi.height + hover, gi.pos.y}) *
                          Mat4::rotateY(spin * 0.6f) *
                          Mat4::scale({0.72f, 0.72f, 0.72f});
            Color4 woodTint{
                0.40f * 0.55f + rCol.r * 0.45f,
                0.27f * 0.55f + rCol.g * 0.45f,
                0.15f * 0.55f + rCol.b * 0.45f,
                1.0f
            };
            drawMesh(lootChestMesh_, chestM, woodTint, 0.38f);
        }
    }

    // Static Doodad / Cliff Collider Debug Overlay
    if (opts.showColliders) {
        forDoodadChunksInRange(eyePos.x, eyePos.z, 190.0f, viewFrustum,
                               [&](const DoodadSpatialChunk& ch) {
            for (const auto& entry : ch.entries) {
                if (!hiddenDoodadPtrs_.empty() && hiddenDoodadPtrs_.contains(entry.src)) continue;
                const auto& d = *entry.src;
                float half = entry.isRock ? (0.48f * d.scale) : (0.32f * d.scale);
                float y = entry.y + 0.12f;
                Mat4 boxM = Mat4::translate({d.x - half, y, d.y - half}) * Mat4::scale({half * 2.0f, 1.0f, half * 2.0f});
                drawMesh(quadMesh_, boxM, {1.0f, 0.22f, 0.22f, 0.45f}, 0.9f);
            }
        });
    }

    // Projectiles (WoW-proportioned directional bolt/orb + soft near-camera fade so casting never blinds First-Person!)
    const Vec3 camEyePos = camera.eyePosition();
    const bool isFpView = (camera.followMode == CameraFollowMode::FirstPerson);
    const bool isTpView = (camera.followMode == CameraFollowMode::ThirdPersonFollow);
    auto nearCamAtten = [&](Vec3 p, float cullDist, float fadeSpan) -> float {
        float d = (p - camEyePos).length();
        if (d <= cullDist) return 0.0f;
        float u = std::clamp((d - cullDist) / std::max(fadeSpan, 0.01f), 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    };

    const bool hasHdProjectiles = useHd && skinnedProg_ &&
                                  (hdModels_.contains("proj_arrow") || hdModels_.contains("orb"));
    instancedScratch_.clear();
    for (const auto& p : currSnap.projectiles) {
        Vec3 pWorld{p.pos.x, p.height, p.pos.y};
        float camFade = isFpView ? nearCamAtten(pWorld, 0.85f, 1.65f)
                      : (isTpView ? nearCamAtten(pWorld, 0.55f, 1.05f) : 1.0f);
        if (camFade <= 0.01f) continue;

        float sc = std::clamp(p.radius * 0.72f, 0.16f, 0.42f);
        if (isFpView) sc *= 0.82f;
        float yaw = std::atan2(p.dir.x, p.dir.y);
        if (!hasHdProjectiles) {
            // Core bright orb/bolt stretched slightly along travel direction (fallback when no HD projectile GLB)
            Vec4f coreCol{std::min(1.0f, p.color.r * 0.55f + 0.45f),
                          std::min(1.0f, p.color.g * 0.55f + 0.45f),
                          std::min(1.0f, p.color.b * 0.55f + 0.45f), 0.92f * camFade};
            Mat4 coreM = Mat4::translate(pWorld) *
                         Mat4::rotateY(yaw) *
                         Mat4::scale({sc * 0.78f, sc * 0.78f, sc * 1.35f});
            instancedScratch_.push_back({coreM, coreCol, Vec4f{1.0f, 0.0f, 0.0f, 0.0f}});
        }
        // Subtle outer school-colored halo
        Mat4 haloM = Mat4::translate(pWorld) *
                     Mat4::rotateY(elapsedTimeSec_ * 8.0f) *
                     Mat4::scale({sc * 1.22f, sc * 1.22f, sc * 1.22f});
        instancedScratch_.push_back({haloM, Vec4f{p.color.r, p.color.g, p.color.b, 0.22f * camFade}, Vec4f{1.0f, 0.0f, 0.0f, 0.0f}});
        // 3-segment sleek fading directional trail behind projectile (clamped to startPos)
        float maxTrail = Vec2::distance(p.pos, p.startPos);
        if (maxTrail > 0.20f) {
            constexpr int kTrailSteps = 3;
            for (int ti = 1; ti <= kTrailSteps; ++ti) {
                float frac = static_cast<float>(ti) / static_cast<float>(kTrailSteps);
                float backDist = std::min(maxTrail, frac * 1.45f);
                Vec3 tp{p.pos.x - p.dir.x * backDist, p.height, p.pos.y - p.dir.y * backDist};
                float tFade = isFpView ? nearCamAtten(tp, 0.85f, 1.65f) : camFade;
                if (tFade <= 0.01f) continue;
                float tSc = sc * (1.0f - frac * 0.65f);
                float tAlpha = 0.42f * (1.0f - frac * 0.75f) * tFade;
                Mat4 tm = Mat4::translate(tp) *
                          Mat4::rotateY(yaw) *
                          Mat4::scale({tSc * 0.60f, tSc * 0.60f, tSc * 0.95f});
                instancedScratch_.push_back({tm, Vec4f{p.color.r, p.color.g, p.color.b, tAlpha}, Vec4f{1.0f, 0.0f, 0.0f, 0.0f}});
            }
        }
    }
    flushEntityInstances(sparkMesh_, vp, instancedScratch_);

    // Regions overlay
    if (opts.showRegions) {
        for (const auto& r : terrain.regions()) {
            float y = terrain.sampleHeight(r.bounds.center().x, r.bounds.center().y) + 0.06f;
            float w = std::max(0.2f, r.bounds.maxX - r.bounds.minX);
            float d = std::max(0.2f, r.bounds.maxY - r.bounds.minY);
            Mat4 model = Mat4::translate({r.bounds.minX, y, r.bounds.minY}) * Mat4::scale({w, 1.0f, d});
            drawMesh(quadMesh_, model, {r.color.r, r.color.g, r.color.b, 0.25f}, 0.8f);
        }
    }

    // Editor interactive overlays: 3D XYZ Transform Gizmo, Multi-Selection, Hover, Placement Ghost, Ramp, Align Guides
    if (opts.showGizmo) {
        Vec3 g = opts.gizmoWorldPos;
        if (opts.gizmoMode == 1) {
            // Rotate Gizmo: three axis rings (yaw/pitch/roll) + forward needle
            drawMesh(ringMesh_, Mat4::translate({g.x, g.y + 0.16f, g.z}) * Mat4::scale({1.55f, 1.0f, 1.55f}), {0.25f, 0.90f, 1.0f, 0.95f}, 1.0f);
            drawMesh(ringMesh_, Mat4::translate({g.x, g.y + 0.16f, g.z}) * Mat4::rotateX(1.5707963f) * Mat4::scale({1.55f, 1.0f, 1.55f}), {1.0f, 0.28f, 0.24f, 0.95f}, 1.0f);
            drawMesh(ringMesh_, Mat4::translate({g.x, g.y + 0.16f, g.z}) * Mat4::rotateZ(1.5707963f) * Mat4::scale({1.55f, 1.0f, 1.55f}), {0.28f, 0.55f, 1.0f, 0.95f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 0.20f, g.z + 0.9f}) * Mat4::scale({0.10f, 0.10f, 1.6f}), {1.0f, 0.85f, 0.2f, 1.0f}, 1.0f);
        } else if (opts.gizmoMode == 2) {
            // Scale Gizmo: axes with end cubes
            drawMesh(boneCubeMesh_, Mat4::translate({g.x + 0.9f, g.y + 0.4f, g.z}) * Mat4::scale({1.6f, 0.08f, 0.08f}), {1.0f, 0.25f, 0.25f, 1.0f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x + 1.75f, g.y + 0.4f, g.z}) * Mat4::scale({0.26f, 0.26f, 0.26f}), {1.0f, 0.35f, 0.35f, 1.0f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 1.3f, g.z}) * Mat4::scale({0.08f, 1.6f, 0.08f}), {0.25f, 1.0f, 0.30f, 1.0f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 2.15f, g.z}) * Mat4::scale({0.26f, 0.26f, 0.26f}), {0.35f, 1.0f, 0.35f, 1.0f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 0.4f, g.z + 0.9f}) * Mat4::scale({0.08f, 0.08f, 1.6f}), {0.28f, 0.6f, 1.0f, 1.0f}, 1.0f);
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 0.4f, g.z + 1.75f}) * Mat4::scale({0.26f, 0.26f, 0.26f}), {0.35f, 0.65f, 1.0f, 1.0f}, 1.0f);
        } else {
            drawMesh(boneCubeMesh_, Mat4::translate({g.x + 0.9f, g.y + 0.4f, g.z}) * Mat4::scale({1.8f, 0.10f, 0.10f}), {1.0f, 0.2f, 0.2f, 1.0f}, 1.0f); // +X Red
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 1.3f, g.z}) * Mat4::scale({0.10f, 1.8f, 0.10f}), {0.2f, 1.0f, 0.25f, 1.0f}, 1.0f);       // +Y Green
            drawMesh(boneCubeMesh_, Mat4::translate({g.x, g.y + 0.4f, g.z + 0.9f}) * Mat4::scale({0.10f, 0.10f, 1.8f}), {0.25f, 0.55f, 1.0f, 1.0f}, 1.0f); // +Z Blue
        }
        drawMesh(ringMesh_, Mat4::translate({g.x, g.y + 0.10f, g.z}) * Mat4::scale({1.2f, 1.0f, 1.2f}), {1.0f, 0.92f, 0.2f, 0.95f}, 1.0f);
    }
    for (const auto& mp : opts.multiSelectionHighlights) {
        drawMesh(ringMesh_, Mat4::translate({mp.x, mp.y + 0.09f, mp.z}) * Mat4::scale({1.15f, 1.0f, 1.15f}), {0.22f, 0.96f, 0.55f, 0.92f}, 1.0f);
    }
    if (opts.showHoverHighlight) {
        Vec3 hp = opts.hoverWorldPos;
        float hr = std::max(0.45f, opts.hoverRadius);
        drawMesh(ringMesh_, Mat4::translate({hp.x, hp.y + 0.11f, hp.z}) * Mat4::scale({hr * 1.45f, 1.0f, hr * 1.45f}),
                 {opts.hoverHighlightColor.r, opts.hoverHighlightColor.g, opts.hoverHighlightColor.b, opts.hoverHighlightColor.a}, 1.0f);
    }
    if (opts.showPlacementGhost) {
        float y = terrain.sampleHeight(opts.placementGhostPos.x, opts.placementGhostPos.y);
        Color4 gc = opts.placementGhostValid ? Color4{0.28f, 0.95f, 0.55f, 0.52f} : Color4{0.96f, 0.25f, 0.25f, 0.55f};
        float sc = std::clamp(opts.placementGhostScale, 0.3f, 4.0f);
        Mat4 gm = Mat4::translate({opts.placementGhostPos.x, y, opts.placementGhostPos.y}) *
                  Mat4::rotateY(opts.placementGhostYaw) * Mat4::scale({sc, sc, sc});
        if (opts.placementGhostIsDoodad) {
            if (auto cm = customMeshes_.find(opts.placementGhostKind); cm != customMeshes_.end()) {
                drawMesh(cm->second, gm, gc, 0.85f);
            } else if (opts.placementGhostKind == "gate") {
                drawMesh(gateMesh_, gm, gc, 0.85f);
            } else if (opts.placementGhostKind == "chest") {
                drawMesh(lootChestMesh_, gm, gc, 0.85f);
            } else if (opts.placementGhostKind == "barrel") {
                drawMesh(barrelMesh_, gm, gc, 0.85f);
            } else if (opts.placementGhostKind == "rock") {
                drawMesh(rockMesh_, gm, gc, 0.85f);
            } else if (opts.placementGhostKind == "pillar") {
                drawMesh(towerMesh_, gm * Mat4::scale({0.65f, 0.9f, 0.65f}), gc, 0.85f);
            } else {
                drawMesh(treeMesh_, gm, gc, 0.85f);
            }
        } else {
            const Mesh& m = (opts.placementGhostKind.find("tower") != std::string::npos ||
                             opts.placementGhostKind.find("hall") != std::string::npos ||
                             opts.placementGhostKind.find("barracks") != std::string::npos ||
                             opts.placementGhostKind.find("farm") != std::string::npos) ? towerMesh_ : heroMesh_;
            drawMesh(m, gm, gc, 0.85f);
        }
        // Collision radius ring + forward facing arrow
        float cr = std::max(0.35f, opts.placementGhostRadius);
        drawMesh(ringMesh_, Mat4::translate({opts.placementGhostPos.x, y + 0.08f, opts.placementGhostPos.y}) *
                 Mat4::scale({cr * 2.0f, 1.0f, cr * 2.0f}), gc, 1.0f);
        float fx = std::sin(opts.placementGhostYaw);
        float fz = std::cos(opts.placementGhostYaw);
        drawMesh(boneCubeMesh_, Mat4::translate({opts.placementGhostPos.x + fx * (cr + 0.55f), y + 0.16f, opts.placementGhostPos.y + fz * (cr + 0.55f)}) *
                 Mat4::rotateY(opts.placementGhostYaw) * Mat4::scale({0.14f, 0.08f, 1.1f}), {1.0f, 0.92f, 0.25f, 0.95f}, 1.0f);
    }
    if (opts.showRampPreview) {
        Vec2 diff = opts.rampEnd - opts.rampStart;
        float len = diff.length();
        if (len > 0.2f) {
            Vec2 mid = (opts.rampStart + opts.rampEnd) * 0.5f;
            float yaw = std::atan2(diff.x, diff.y);
            float y = terrain.sampleHeight(mid.x, mid.y) + 0.18f;
            Mat4 rm = Mat4::translate({mid.x, y, mid.y}) * Mat4::rotateY(yaw) *
                      Mat4::scale({opts.rampHalfWidth * 2.0f, 0.12f, len});
            drawMesh(boneCubeMesh_, rm, {0.95f, 0.72f, 0.20f, 0.55f}, 0.95f);
        }
    }
    if (opts.showAlignGuides) {
        float y = terrain.sampleHeight(opts.alignGuidePos.x, opts.alignGuidePos.y) + 0.14f;
        drawMesh(boneCubeMesh_, Mat4::translate({terrain.worldWidth() * 0.5f, y, opts.alignGuidePos.y}) *
                 Mat4::scale({terrain.worldWidth(), 0.04f, 0.06f}), {0.25f, 0.95f, 1.0f, 0.75f}, 1.0f);
        drawMesh(boneCubeMesh_, Mat4::translate({opts.alignGuidePos.x, y, terrain.worldHeight() * 0.5f}) *
                 Mat4::scale({0.06f, 0.04f, terrain.worldHeight()}), {0.25f, 0.95f, 1.0f, 0.75f}, 1.0f);
    }
    if (opts.showDragRegion) {
        float minX = std::min(opts.dragRegionRect.minX, opts.dragRegionRect.maxX);
        float maxX = std::max(opts.dragRegionRect.minX, opts.dragRegionRect.maxX);
        float minY = std::min(opts.dragRegionRect.minY, opts.dragRegionRect.maxY);
        float maxY = std::max(opts.dragRegionRect.minY, opts.dragRegionRect.maxY);
        float y = terrain.sampleHeight((minX + maxX) * 0.5f, (minY + maxY) * 0.5f) + 0.12f;
        Mat4 dm = Mat4::translate({minX, y, minY}) * Mat4::scale({std::max(0.2f, maxX - minX), 1.0f, std::max(0.2f, maxY - minY)});
        drawMesh(quadMesh_, dm, {0.25f, 0.95f, 1.0f, 0.38f}, 1.0f);
    }
    if (opts.showBuildGhost) {
        float y = terrain.sampleHeight(opts.buildGhostPos.x, opts.buildGhostPos.y);
        Color4 gc = opts.buildGhostValid ? Color4{0.25f, 0.95f, 0.35f, 0.55f} : Color4{0.95f, 0.22f, 0.22f, 0.55f};
        drawMesh(towerMesh_, Mat4::translate({opts.buildGhostPos.x, y, opts.buildGhostPos.y}), gc, 0.85f);
        drawMesh(quadMesh_, Mat4::translate({opts.buildGhostPos.x - 1.0f, y + 0.08f, opts.buildGhostPos.y - 1.0f}) * Mat4::scale({2.0f, 1.0f, 2.0f}), gc, 0.95f);
    }

    // Ground AoE Ability Targeting Reticle (magic rune circle + inner spinning ring + caster max-range ring!)
    if (opts.showAbilityReticle) {
        const float r = std::max(0.8f, opts.abilityReticleRadius);
        const float y = terrain.sampleHeight(opts.abilityReticlePos.x, opts.abilityReticlePos.y) + 0.14f;
        const Color4 c = opts.abilityInRange
            ? opts.abilityReticleColor
            : Color4{1.0f, 0.25f, 0.22f, 1.0f};
        const float pulse = 0.96f + 0.05f * std::sin(elapsedTimeSec_ * 5.0f);
        // Outer bright AoE boundary ring (ringMesh_ has radius ~0.5, scale by r*2)
        drawMesh(ringMesh_,
                 Mat4::translate({opts.abilityReticlePos.x, y, opts.abilityReticlePos.y}) *
                 Mat4::rotateY(elapsedTimeSec_ * 0.9f) *
                 Mat4::scale({r * 2.0f * pulse, 1.0f, r * 2.0f * pulse}),
                 {c.r, c.g, c.b, 0.94f}, 1.0f);
        // Middle rotating rune ring
        drawMesh(ringMesh_,
                 Mat4::translate({opts.abilityReticlePos.x, y + 0.02f, opts.abilityReticlePos.y}) *
                 Mat4::rotateY(-elapsedTimeSec_ * 1.4f) *
                 Mat4::scale({r * 1.38f, 1.0f, r * 1.38f}),
                 {c.r, c.g, c.b, 0.58f}, 1.0f);
        // Inner center crosshair ring + crystal marker
        drawMesh(ringMesh_,
                 Mat4::translate({opts.abilityReticlePos.x, y + 0.03f, opts.abilityReticlePos.y}) *
                 Mat4::scale({0.65f, 1.0f, 0.65f}),
                 {1.0f, 0.96f, 0.72f, 0.92f}, 1.0f);
        drawMesh(sparkMesh_,
                 Mat4::translate({opts.abilityReticlePos.x, y + 0.28f + 0.08f * std::sin(elapsedTimeSec_ * 6.0f), opts.abilityReticlePos.y}) *
                 Mat4::rotateY(elapsedTimeSec_ * 3.0f) *
                 Mat4::scale({0.22f, 0.42f, 0.22f}),
                 {c.r, c.g, c.b, 0.95f}, 1.0f);
        // Translucent magic ground fill disk
        drawMesh(quadMesh_,
                 Mat4::translate({opts.abilityReticlePos.x - r * 0.72f, y - 0.02f, opts.abilityReticlePos.y - r * 0.72f}) *
                 Mat4::scale({r * 1.44f, 1.0f, r * 1.44f}),
                 {c.r, c.g, c.b, 0.16f}, 1.0f);
        // Subtle caster max-range indicator ring around the hero
        if (opts.abilityCastRange > 0.5f) {
            float cy = terrain.sampleHeight(opts.abilityCasterPos.x, opts.abilityCasterPos.y) + 0.11f;
            drawMesh(ringMesh_,
                     Mat4::translate({opts.abilityCasterPos.x, cy, opts.abilityCasterPos.y}) *
                     Mat4::scale({opts.abilityCastRange * 2.0f, 1.0f, opts.abilityCastRange * 2.0f}),
                     opts.abilityInRange ? Color4{0.85f, 0.88f, 0.95f, 0.34f} : Color4{1.0f, 0.35f, 0.28f, 0.58f},
                     1.0f);
        }
    }

    // Hostile / Boss Cast AoE Ground Telegraphs: fixed outer danger boundary + expanding countdown fill ring
    for (const auto& tg : currSnap.castTelegraphs) {
        const float r = std::max(1.2f, tg.radius);
        const float p = std::clamp(tg.progress, 0.0f, 1.0f);
        const float y = tg.height + 0.13f;
        const bool urgent = (p >= 0.78f);
        const float urgentFlash = urgent ? (0.72f + 0.28f * std::sin(elapsedTimeSec_ * 26.0f)) : 1.0f;
        const Color4 baseDanger = tg.interruptible
            ? Color4{1.0f, 0.42f, 0.14f, 1.0f}   // interruptible cast: fiery orange-red
            : Color4{0.96f, 0.12f, 0.16f, 1.0f}; // uninterruptible Boss AoE: deep crimson
        const Color4 schoolAccent = DamageSchoolColor(tg.school);

        // 1. Fixed translucent danger zone base disc (ringMesh_ spans [-1..1] -> scale by r)
        drawMesh(quadMesh_,
                 Mat4::translate({tg.pos.x - r * 0.72f, y - 0.03f, tg.pos.y - r * 0.72f}) *
                 Mat4::scale({r * 1.44f, 1.0f, r * 1.44f}),
                 {baseDanger.r, baseDanger.g * 0.45f, baseDanger.b * 0.45f, (0.14f + 0.14f * p) * urgentFlash}, 1.0f);
        // 2. Fixed outer danger perimeter ring (shows exact safe/unsafe boundary)
        drawMesh(ringMesh_,
                 Mat4::translate({tg.pos.x, y + 0.01f, tg.pos.y}) *
                 Mat4::scale({r, 1.0f, r}),
                 {baseDanger.r, baseDanger.g, baseDanger.b, 0.94f * urgentFlash}, 1.0f);
        // 3. Expanding inner countdown sweep ring (0 -> r as cast progress approaches 1.0)
        const float fillR = std::max(0.22f, r * p);
        drawMesh(ringMesh_,
                 Mat4::translate({tg.pos.x, y + 0.025f, tg.pos.y}) *
                 Mat4::scale({fillR, 1.0f, fillR}),
                 {std::min(1.0f, baseDanger.r * 0.65f + schoolAccent.r * 0.45f),
                  std::min(1.0f, baseDanger.g * 0.55f + schoolAccent.g * 0.45f),
                  std::min(1.0f, baseDanger.b * 0.45f + schoolAccent.b * 0.45f),
                  (0.55f + 0.40f * p) * urgentFlash}, 1.0f);
        // 4. Expanding inner fill disc so players can read exact time-to-impact at a glance
        drawMesh(quadMesh_,
                 Mat4::translate({tg.pos.x - fillR * 0.68f, y - 0.01f, tg.pos.y - fillR * 0.68f}) *
                 Mat4::scale({fillR * 1.36f, 1.0f, fillR * 1.36f}),
                 {baseDanger.r, baseDanger.g * 0.35f, baseDanger.b * 0.30f, (0.20f + 0.28f * p) * urgentFlash}, 1.0f);
        // 5. Boss telegraph center pulsing warning pillar/beacon
        if (tg.isBoss) {
            drawMesh(sparkMesh_,
                     Mat4::translate({tg.pos.x, y + 0.35f + 0.12f * std::sin(elapsedTimeSec_ * 10.0f), tg.pos.y}) *
                     Mat4::rotateY(elapsedTimeSec_ * 4.5f) *
                     Mat4::scale({0.26f, 0.50f, 0.26f}),
                     {1.0f, urgent ? 0.95f : 0.55f, urgent ? 0.35f : 0.20f, 0.95f}, 1.0f);
        }
    }

    // Ground click markers: expanding fading ring + center spark, so every click has clear feedback.
    for (const auto& cm : opts.clickMarkers) {
        if (cm.lifetime <= 0.01f) continue;
        const float t = std::clamp(cm.age / cm.lifetime, 0.0f, 1.0f);
        const float alpha = 1.0f - t;
        const float r = cm.radius * (0.45f + 0.95f * t);
        const float y = terrain.sampleHeight(cm.pos.x, cm.pos.y) + 0.16f;
        drawMesh(ringMesh_,
                 Mat4::translate({cm.pos.x, y, cm.pos.y}) * Mat4::scale({r * 2.0f, 1.0f, r * 2.0f}),
                 {cm.color.r, cm.color.g, cm.color.b, 0.95f * alpha}, 1.0f);
        drawMesh(ringMesh_,
                 Mat4::translate({cm.pos.x, y + 0.01f, cm.pos.y}) * Mat4::scale({r * 1.05f, 1.0f, r * 1.05f}),
                 {1.0f, 0.97f, 0.82f, 0.75f * alpha}, 1.0f);
        drawMesh(sparkMesh_,
                 Mat4::translate({cm.pos.x, y + 0.10f + 0.22f * t, cm.pos.y}) *
                 Mat4::rotateY(elapsedTimeSec_ * 4.0f) * Mat4::scale({0.16f, 0.30f, 0.16f}),
                 {cm.color.r, cm.color.g, cm.color.b, 0.85f * alpha}, 1.0f);
    }

    // Render World Interactables (Waygate, Prototype-Driven Destructibles, Healing Fountain, Trap)
    for (const auto& in : currSnap.interactables) {
        if (in.destroyed) continue;
        if (in.kind == 0) { // Waygate Portal
            Mat4 r1 = Mat4::translate({in.pos.x, in.height + 0.12f, in.pos.y}) * Mat4::scale({in.radius, 1.0f, in.radius});
            drawMesh(ringMesh_, r1, {0.35f, 0.72f, 1.0f, 0.95f}, 1.0f);
        } else if (in.kind == 3) { // Healing Fountain
            Mat4 fm = Mat4::translate({in.pos.x, in.height + 0.15f, in.pos.y}) * Mat4::scale({in.radius, 1.0f, in.radius});
            drawMesh(ringMesh_, fm, {0.25f, 0.98f, 0.62f, 0.85f}, 0.95f);
        } else if (in.kind == 4) { // Switch / Trap
            Mat4 tm = Mat4::translate({in.pos.x, in.height + 0.08f, in.pos.y}) * Mat4::scale({in.radius, 1.0f, in.radius});
            drawMesh(ringMesh_, tm, {1.0f, 0.32f, 0.15f, 0.85f}, 0.95f);
        } else if (in.kind == 5) { // v49: PvP Duel Flag + Arena Perimeter Ring
            Mat4 ringM = Mat4::translate({in.pos.x, in.height + 0.10f, in.pos.y}) * Mat4::scale({in.radius, 1.0f, in.radius});
            drawMesh(ringMesh_, ringM, {0.96f, 0.72f, 0.18f, 0.82f}, 0.95f);
            Mat4 poleM = Mat4::translate({in.pos.x, in.height + 1.15f, in.pos.y}) * Mat4::scale({0.14f, 2.3f, 0.14f});
            drawMesh(boneCubeMesh_, poleM, {0.82f, 0.74f, 0.50f, 1.0f}, 0.25f);
            Mat4 bannerM = Mat4::translate({in.pos.x + 0.42f, in.height + 1.85f, in.pos.y}) * Mat4::scale({0.78f, 0.52f, 0.08f});
            drawMesh(boneCubeMesh_, bannerM, {0.88f, 0.16f, 0.18f, 1.0f}, 0.35f);
        } else if (in.kind == 6) { // v49: Arena Shadow Sight Crystal
            const float pulse = 0.85f + 0.15f * std::sin(elapsedTimeSec_ * 5.0f);
            Mat4 ringM = Mat4::translate({in.pos.x, in.height + 0.12f, in.pos.y}) * Mat4::scale({in.radius * pulse, 1.0f, in.radius * pulse});
            drawMesh(ringMesh_, ringM, {0.72f, 0.28f, 0.98f, 0.88f}, 1.0f);
            Mat4 cryM = Mat4::translate({in.pos.x, in.height + 0.95f + 0.12f * std::sin(elapsedTimeSec_ * 3.5f), in.pos.y}) *
                        Mat4::rotateY(elapsedTimeSec_ * 2.4f) * Mat4::scale({0.42f, 0.95f, 0.42f});
            drawMesh(sparkMesh_, cryM, {0.84f, 0.42f, 1.0f, 1.0f}, 1.0f);
        } else {
            // Destructible (Gate, Chest, Ancient Tree, Powder Barrel, or custom derived destructible prototype)
            bool drawnHd = useHd && skinnedProg_ && !customMeshes_.contains(in.modelKind) &&
                           (resolveInteractableHdModel(in) != nullptr) &&
                           distSqFromEye(in.pos, in.height) <= kLodDoodadDistSq;
            if (drawnHd) continue;

            float sc = std::clamp(in.scale, 0.3f, 4.0f);
            float dmgRatio = std::clamp(in.hp / std::max(in.maxHp, 1.0f), 0.0f, 1.0f);
            float wear = 0.62f + 0.38f * dmgRatio;
            Color4 col{in.tint.r * wear, in.tint.g * wear, in.tint.b * wear, 1.0f};
            Mat4 baseM = Mat4::translate({in.pos.x, in.height, in.pos.y}) * Mat4::rotateY(in.yaw) * Mat4::scale({sc, sc, sc});

            if (auto cm = customMeshes_.find(in.modelKind); cm != customMeshes_.end()) {
                drawMesh(cm->second, baseM, col, 0.25f);
            } else if (in.modelKind == "chest" || (in.modelKind.empty() && in.kind == 1)) {
                Mat4 cm = Mat4::translate({in.pos.x, in.height + 0.04f, in.pos.y}) * Mat4::rotateY(in.yaw) * Mat4::scale({sc, sc, sc});
                drawMesh(lootChestMesh_, cm, col, 0.35f);
            } else if (in.modelKind == "gate" || (in.modelKind.empty() && in.kind == 2)) {
                drawMesh(gateMesh_, baseM, col, 0.12f);
                // Iron lock clasp accent in gate center
                Mat4 clasp = Mat4::translate({in.pos.x, in.height + 0.95f * sc, in.pos.y}) *
                             Mat4::scale({0.26f * sc, 0.28f * sc, 0.42f * sc});
                drawMesh(boneCubeMesh_, clasp, {0.22f, 0.24f, 0.28f, 1.0f}, 0.15f);
            } else if (in.modelKind == "barrel") {
                drawMesh(barrelMesh_, baseM, col, 0.18f);
                // Two dark iron hoops + glowing red fuse ember spark
                Mat4 hoopLow = Mat4::translate({in.pos.x, in.height + 0.28f * sc, in.pos.y}) *
                               Mat4::scale({0.46f * sc, 0.09f * sc, 0.46f * sc});
                Mat4 hoopHi  = Mat4::translate({in.pos.x, in.height + 0.72f * sc, in.pos.y}) *
                               Mat4::scale({0.46f * sc, 0.09f * sc, 0.46f * sc});
                drawMesh(ringMesh_, hoopLow, {0.18f, 0.18f, 0.22f, 1.0f}, 0.1f);
                drawMesh(ringMesh_, hoopHi,  {0.18f, 0.18f, 0.22f, 1.0f}, 0.1f);
                float flicker = 0.14f + 0.05f * std::sin(elapsedTimeSec_ * 12.0f + in.pos.x);
                Mat4 sparkM = Mat4::translate({in.pos.x, in.height + 1.24f * sc, in.pos.y}) *
                              Mat4::rotateY(elapsedTimeSec_ * 5.0f) *
                              Mat4::scale({flicker * sc, flicker * sc, flicker * sc});
                drawMesh(sparkMesh_, sparkM, {1.0f, 0.48f, 0.12f, 0.98f}, 1.0f);
            } else if (in.modelKind == "rock") {
                drawMesh(rockMesh_, baseM, col, 0.12f);
            } else if (in.modelKind == "pillar") {
                drawMesh(towerMesh_, baseM * Mat4::scale({0.65f, 0.90f, 0.65f}), col, 0.15f);
            } else {
                drawMesh(treeMesh_, baseM, col, 0.12f);
            }
        }
    }

    // Monster & Unit Pathfinding Route Debug Visualization (color-coded by AI state!)
    if (opts.showMonsterPaths && !currSnap.debugPaths.empty()) {
        for (const auto& dp : currSnap.debugPaths) {
            if (dp.waypoints.size() < 2) continue;
            Color4 pCol{0.25f, 0.95f, 0.45f, 0.90f};
            if (dp.owner == 2 || dp.owner == 7) {
                if (dp.aiState == 2 || dp.aiState == 3) pCol = {1.0f, 0.25f, 0.20f, 0.92f};      // Chase/Combat: Red
                else if (dp.aiState == 4)               pCol = {1.0f, 0.62f, 0.12f, 0.92f};      // Flee: Orange
                else if (dp.aiState == 5)               pCol = {0.25f, 0.85f, 1.0f, 0.92f};      // ReturnLeash: Cyan
                else                                    pCol = {1.0f, 0.88f, 0.22f, 0.88f};      // Patrol: Yellow
            }
            for (std::size_t wi = 0; wi + 1 < dp.waypoints.size(); ++wi) {
                Vec2 a2 = dp.waypoints[wi];
                Vec2 b2 = dp.waypoints[wi + 1];
                Vec2 mid = (a2 + b2) * 0.5f;
                Vec2 diff = b2 - a2;
                float len = diff.length();
                if (len > 0.05f) {
                    float yaw = std::atan2(diff.x, diff.y);
                    float y = terrain.sampleHeight(mid.x, mid.y) + 0.16f;
                    Mat4 segM = Mat4::translate({mid.x, y, mid.y}) *
                                Mat4::rotateY(yaw) *
                                Mat4::scale({0.11f, 0.06f, len});
                    drawMesh(boneCubeMesh_, segM, pCol, 0.95f);
                }
                float wy = terrain.sampleHeight(b2.x, b2.y) + 0.20f;
                drawMesh(sphereMesh_, Mat4::translate({b2.x, wy, b2.y}) * Mat4::scale({0.18f, 0.18f, 0.18f}), pCol, 1.0f);
            }
        }
    }

    // Dynamic 3D Rain / Snow Weather Particles around camera target (GPU-instanced into 1 draw call)
    if (activeWeather == 1 || activeWeather == 2) {
        bool isSnow = (activeWeather == 2);
        Vec4f wc = isSnow ? Vec4f{0.92f, 0.96f, 1.0f, 0.85f} : Vec4f{0.65f, 0.82f, 1.0f, 0.55f};
        float fallSpeed = isSnow ? 3.2f : 16.0f;
        instancedScratch_.clear();
        for (int p = 0; p < 55; ++p) {
            float rx = std::fmod(p * 3.71f + (isSnow ? std::sin(elapsedTimeSec_ + p) * 0.8f : 0.0f), 22.0f) - 11.0f;
            float rz = std::fmod(p * 5.13f, 22.0f) - 11.0f;
            float ry = 14.0f - std::fmod(elapsedTimeSec_ * fallSpeed + p * 1.9f, 14.0f);
            Vec3 wp{camera.target.x + rx, ry, camera.target.z + rz};
            Mat4 pm = Mat4::translate(wp) * Mat4::scale(isSnow ? Vec3{0.12f, 0.12f, 0.12f} : Vec3{0.04f, 0.65f, 0.04f});
            instancedScratch_.push_back({pm, wc, Vec4f{0.9f, 0.0f, 0.0f, 0.0f}});
        }
        flushEntityInstances(sparkMesh_, vp, instancedScratch_);
    }

    // Additive Volumetric Light Pass: Smooth Cylindrical Spell Beams, Loot Beacons, Waygate/Fountain Columns & Crystal Sparks!
    dev_->setDepthWrite(false);
    dev_->setBlend(BlendMode::Additive);

    auto nearCamXZ = [&](float wx, float wz, float cullDist, float fadeSpan) -> float {
        float dx = wx - camEyePos.x;
        float dz = wz - camEyePos.z;
        float d = std::sqrt(dx * dx + dz * dz);
        if (d <= cullDist) return 0.0f;
        float u = std::clamp((d - cullDist) / std::max(fadeSpan, 0.01f), 0.0f, 1.0f);
        return u * u * (3.0f - 2.0f * u);
    };

    const float vfxIntensity = isFpView ? 0.44f : (isTpView ? 0.68f : 0.88f);

    // Batch 1 (Additive): Rarity-Tiered Volumetric Loot Beacons (vfxMode=5) + Waygate/Fountain Columns & Spell Beams (vfxMode=1)
    instancedScratch_.clear();
    for (const auto& gi : currSnap.groundItems) {
        const int rIdx = static_cast<int>(gi.rarity);
        if (rIdx >= static_cast<int>(ItemRarity::Uncommon)) {
            static constexpr float kLootH[6]      = {0.0f, 2.8f, 3.9f, 5.1f, 6.5f, 7.8f};
            static constexpr float kLootOuterR[6] = {0.0f, 0.28f, 0.34f, 0.42f, 0.50f, 0.56f};
            static constexpr float kLootMidR[6]   = {0.0f, 0.14f, 0.17f, 0.21f, 0.25f, 0.28f};
            static constexpr float kLootCoreR[6]  = {0.0f, 0.055f, 0.068f, 0.082f, 0.098f, 0.112f};
            static constexpr float kLootAlpha[6]  = {0.0f, 0.76f, 0.90f, 1.04f, 1.18f, 1.28f};
            const int rc = std::clamp(rIdx, 1, 5);
            const float beamH = kLootH[rc] * (isFpView ? 0.78f : 1.0f);
            if (!viewFrustum.sphereVisible({gi.pos.x, gi.height + beamH * 0.5f, gi.pos.y}, beamH * 0.6f + 0.8f)) {
                ++frameStats_.culledObjects;
                continue;
            }
            const float lf = isFpView ? nearCamXZ(gi.pos.x, gi.pos.y, 1.0f, 1.6f) : 1.0f;
            if (lf <= 0.01f) continue;

            const Color4 rCol = ItemRarityColor(gi.rarity);
            const float itemSeed = gi.pos.x * 1.37f + gi.pos.y * 2.19f;
            const float aMul = kLootAlpha[rc] * lf;

            // Layer 1: Wide soft atmospheric veil (Fresnel-feathered sky mist)
            Mat4 outerB = Mat4::translate({gi.pos.x, gi.height + 0.03f, gi.pos.y}) *
                          Mat4::rotateY(elapsedTimeSec_ * 0.55f + itemSeed) *
                          Mat4::scale({kLootOuterR[rc], beamH * 1.06f, kLootOuterR[rc]});
            instancedScratch_.push_back({outerB,
                                         Vec4f{rCol.r, rCol.g, rCol.b, std::min(0.42f, 0.24f * aMul)},
                                         Vec4f{1.0f, 5.0f, elapsedTimeSec_ + itemSeed, 0.45f}});

            // Layer 2: Counter-rotating fluted luminous mid shaft (Mythic adds golden-crimson radiance)
            const Vec4f midCol = (rc == 5)
                ? Vec4f{1.0f, 0.56f, 0.24f, std::min(0.58f, 0.36f * aMul)}
                : Vec4f{std::min(1.0f, rCol.r * 1.08f + 0.08f),
                        std::min(1.0f, rCol.g * 1.08f + 0.08f),
                        std::min(1.0f, rCol.b * 1.08f + 0.08f),
                        std::min(0.54f, 0.34f * aMul)};
            Mat4 midB = Mat4::translate({gi.pos.x, gi.height + 0.04f, gi.pos.y}) *
                        Mat4::rotateY(-elapsedTimeSec_ * 0.95f + itemSeed * 1.7f) *
                        Mat4::scale({kLootMidR[rc], beamH, kLootMidR[rc]});
            instancedScratch_.push_back({midB, midCol, Vec4f{1.0f, 5.0f, elapsedTimeSec_ * 1.25f + itemSeed, 0.88f}});

            // Layer 3: Incandescent white-tinted axial core spine (triggers soft Bloom)
            Mat4 coreB = Mat4::translate({gi.pos.x, gi.height + 0.04f, gi.pos.y}) *
                         Mat4::rotateY(elapsedTimeSec_ * 1.65f - itemSeed) *
                         Mat4::scale({kLootCoreR[rc], beamH * 0.92f, kLootCoreR[rc]});
            instancedScratch_.push_back({coreB,
                                         Vec4f{std::min(1.0f, rCol.r * 0.45f + 0.55f),
                                               std::min(1.0f, rCol.g * 0.45f + 0.55f),
                                               std::min(1.0f, rCol.b * 0.45f + 0.55f),
                                               std::min(0.72f, 0.46f * aMul)},
                                         Vec4f{1.0f, 5.0f, -elapsedTimeSec_ * 1.4f + itemSeed, 1.25f}});
        }
    }
    for (const auto& in : currSnap.interactables) {
        if (in.destroyed) continue;
        if (!viewFrustum.sphereVisible({in.pos.x, in.height + 1.5f, in.pos.y}, 3.0f)) {
            ++frameStats_.culledObjects;
            continue;
        }
        float inf = isFpView ? nearCamXZ(in.pos.x, in.pos.y, 1.4f, 1.8f) : 1.0f;
        if (inf <= 0.01f) continue;
        if (in.kind == 0) { // Waygate Portal light column
            Mat4 outerP = Mat4::translate({in.pos.x, in.height + 0.08f, in.pos.y}) *
                          Mat4::rotateY(elapsedTimeSec_ * 1.6f) *
                          Mat4::scale({0.58f, 2.6f, 0.58f});
            instancedScratch_.push_back({outerP, Vec4f{0.35f, 0.78f, 1.0f, 0.26f * inf}, Vec4f{1.0f, 1.0f, elapsedTimeSec_, 0.65f}});
            Mat4 innerP = Mat4::translate({in.pos.x, in.height + 0.08f, in.pos.y}) *
                          Mat4::scale({0.24f, 2.2f, 0.24f});
            instancedScratch_.push_back({innerP, Vec4f{0.82f, 0.95f, 1.0f, 0.42f * inf}, Vec4f{1.0f, 1.0f, -elapsedTimeSec_ * 1.4f, 0.95f}});
        } else if (in.kind == 3) { // Healing Fountain emerald water/light mist column
            Mat4 outerF = Mat4::translate({in.pos.x, in.height + 0.08f, in.pos.y}) *
                          Mat4::rotateY(-elapsedTimeSec_ * 1.1f) *
                          Mat4::scale({0.54f, 1.8f, 0.54f});
            instancedScratch_.push_back({outerF, Vec4f{0.25f, 0.96f, 0.68f, 0.24f * inf}, Vec4f{1.0f, 1.0f, elapsedTimeSec_, 0.65f}});
            Mat4 innerF = Mat4::translate({in.pos.x, in.height + 0.08f, in.pos.y}) *
                          Mat4::scale({0.22f, 1.5f, 0.22f});
            instancedScratch_.push_back({innerF, Vec4f{0.72f, 1.0f, 0.90f, 0.38f * inf}, Vec4f{1.0f, 1.0f, -elapsedTimeSec_ * 1.3f, 0.95f}});
        }
    }
    for (const auto& b : spellVfx_.beams()) {
        float t = std::clamp(b.age / b.lifetime, 0.0f, 1.0f);
        float popIn = std::clamp(t / 0.10f, 0.0f, 1.0f);
        float fade = popIn * (1.0f - t) * (1.0f - t * 0.25f);
        float rad = (b.startRadius + (b.endRadius - b.startRadius) * t) * (isFpView ? 0.62f : (isTpView ? 0.78f : 0.96f));
        if (!viewFrustum.sphereVisible({b.pos.x, b.pos.y + b.height * 0.5f, b.pos.z}, std::max(rad, b.height * 0.5f) + 0.5f)) {
            ++frameStats_.culledObjects;
            continue;
        }
        float bf = isFpView ? nearCamXZ(b.pos.x, b.pos.z, rad + 1.85f, 2.4f)
                 : (isTpView ? nearCamXZ(b.pos.x, b.pos.z, rad + 0.9f, 1.5f) : 1.0f);
        if (bf <= 0.01f) continue;
        float bh = b.height * (isFpView ? 0.62f : (isTpView ? 0.78f : 0.96f));
        // Outer volumetric plasma sheath (vfxMode=1: feathered top/bottom + rising helical energy)
        Mat4 outerM = Mat4::translate({b.pos.x, b.pos.y + 0.04f, b.pos.z}) *
                      Mat4::rotateY(elapsedTimeSec_ * 2.2f + b.age * 3.0f) *
                      Mat4::scale({rad * 1.02f, bh, rad * 1.02f});
        instancedScratch_.push_back({outerM,
                                     Vec4f{b.color.r, b.color.g, b.color.b, fade * b.color.a * 0.30f * vfxIntensity * bf},
                                     Vec4f{1.0f, 1.0f, elapsedTimeSec_ + b.age * 2.0f, 0.78f}});
        // Inner white-hot plasma core pillar
        Mat4 innerM = Mat4::translate({b.pos.x, b.pos.y + 0.04f, b.pos.z}) *
                      Mat4::rotateY(-elapsedTimeSec_ * 3.4f) *
                      Mat4::scale({rad * 0.42f, bh * 0.92f, rad * 0.42f});
        instancedScratch_.push_back({innerM,
                                     Vec4f{std::min(1.0f, b.color.r + 0.25f), std::min(1.0f, b.color.g + 0.25f), std::min(1.0f, b.color.b + 0.25f),
                                           fade * b.color.a * 0.48f * vfxIntensity * bf},
                                     Vec4f{1.0f, 1.0f, -elapsedTimeSec_ * 1.5f, 1.15f}});
    }
    flushEntityInstances(beamCylinderMesh_, vp, instancedScratch_);

    // Batch 2 (Additive): Soft Feathered Radial Shockwave Rings & Loot Ground Halos (vfxMode=2 -> 1 DC)
    for (const auto& gi : currSnap.groundItems) {
        const int rIdx = static_cast<int>(gi.rarity);
        const float baseRad = 0.72f + static_cast<float>(rIdx) * 0.09f;
        if (!viewFrustum.sphereVisible({gi.pos.x, gi.height + 0.1f, gi.pos.y}, baseRad + 0.8f)) continue;
        const float lf = isFpView ? nearCamXZ(gi.pos.x, gi.pos.y, 0.75f, 1.3f) : 1.0f;
        if (lf <= 0.01f) continue;
        const Color4 rCol = ItemRarityColor(gi.rarity);
        const float itemSeed = gi.pos.x * 1.37f + gi.pos.y * 2.19f;
        const float breathe = 1.0f + 0.055f * std::sin(elapsedTimeSec_ * 2.6f + itemSeed);
        Mat4 baseRing = Mat4::translate({gi.pos.x, gi.height + 0.07f, gi.pos.y}) *
                        Mat4::rotateY(elapsedTimeSec_ * 0.65f + itemSeed) *
                        Mat4::scale({baseRad * breathe, 1.0f, baseRad * breathe});
        const float baseAlpha = (rIdx == 0 ? 0.45f : std::min(0.88f, 0.56f + rIdx * 0.08f)) * lf;
        instancedScratch_.push_back({baseRing, Vec4f{rCol.r, rCol.g, rCol.b, baseAlpha},
                                     Vec4f{1.0f, 2.0f, elapsedTimeSec_ + itemSeed, 0.75f + rIdx * 0.10f}});

        // Rare+ drops emit a smooth expanding concentric ripple pulse on the ground
        if (rIdx >= static_cast<int>(ItemRarity::Rare)) {
            const float cyc = std::fmod(elapsedTimeSec_ * 0.52f + std::abs(itemSeed * 0.17f), 1.0f);
            const float ease = 1.0f - std::pow(1.0f - cyc, 1.8f);
            const float waveR = 0.52f + (0.78f + rIdx * 0.14f) * ease;
            const float waveAlpha = std::sin(cyc * kPi) * std::pow(1.0f - cyc, 0.9f) * (0.48f + rIdx * 0.06f) * lf;
            Mat4 waveM = Mat4::translate({gi.pos.x, gi.height + 0.08f, gi.pos.y}) *
                         Mat4::rotateY(-elapsedTimeSec_ * 0.8f + itemSeed) *
                         Mat4::scale({waveR, 1.0f, waveR});
            instancedScratch_.push_back({waveM, Vec4f{rCol.r, rCol.g, rCol.b, waveAlpha},
                                         Vec4f{1.0f, 2.0f, elapsedTimeSec_ * 1.4f + itemSeed, 1.05f}});
        }
    }
    for (const auto& r : spellVfx_.rings()) {
        float t = std::clamp(r.age / r.lifetime, 0.0f, 1.0f);
        float ease = 1.0f - std::pow(1.0f - t, 2.0f); // brisk initial burst easing into graceful ring expansion
        float rad = r.startRadius + (r.endRadius - r.startRadius) * ease;
        if (!viewFrustum.sphereVisible(r.pos, rad + 0.5f)) { ++frameStats_.culledObjects; continue; }
        float rf = isFpView ? (0.35f + 0.65f * nearCamXZ(r.pos.x, r.pos.z, 1.0f, 2.2f)) : 1.0f;
        float alphaR = std::pow(1.0f - t, 1.15f) * r.color.a * 0.85f * vfxIntensity * rf;
        Mat4 model = Mat4::translate({r.pos.x, r.pos.y + 0.08f, r.pos.z}) *
                     Mat4::rotateY(r.age * 1.4f) *
                     Mat4::scale({rad, 1.0f, rad});
        instancedScratch_.push_back({model, Vec4f{r.color.r, r.color.g, r.color.b, alphaR},
                                     Vec4f{1.0f, 2.0f, elapsedTimeSec_ + r.age, 0.92f}});
    }
    flushEntityInstances(ringMesh_, vp, instancedScratch_);

    // Batch 3 (Additive): Luminous Tapered Weapon Swing Slash Arcs (vfxMode=3 -> 1 DC)
    if (opts.enableWeaponSwingArcs && slashArcMesh_.valid()) {
        const float arcVfxIntensity = isFpView ? 0.78f : (isTpView ? 0.85f : 0.96f);
        for (const auto& arc : spellVfx_.slashArcs()) {
            if (!viewFrustum.sphereVisible(arc.pos, arc.radius + 0.6f)) { ++frameStats_.culledObjects; continue; }
            const float t = std::clamp(arc.age / std::max(0.01f, arc.lifetime), 0.0f, 1.0f);
            const float sweepU = 1.0f - std::pow(1.0f - t, 2.6f);
            const float popAlpha = (t < 0.14f) ? (0.45f + 0.55f * (t / 0.14f)) : std::pow(1.0f - t, 1.35f);
            const float sweepYaw = arc.yaw + arc.sweepDir * (arc.startAngle + (arc.endAngle - arc.startAngle) * sweepU);
            const float radScale = arc.radius * (0.84f + 0.24f * sweepU);
            const Vec3 bladeCenter = arc.pos + Vec3{std::sin(sweepYaw), 0.0f, std::cos(sweepYaw)} * (radScale * 0.72f);
            const float af = isFpView ? nearCamAtten(bladeCenter, 0.45f, 0.85f) : 1.0f;
            if (af <= 0.01f || popAlpha <= 0.01f) continue;

            const float mirrorX = (arc.sweepDir < 0.0f) ? -radScale : radScale;
            Mat4 arcM = Mat4::translate(arc.pos) *
                        Mat4::rotateY(sweepYaw) *
                        Mat4::rotateZ(arc.tiltZ) *
                        Mat4::scale({mirrorX, 1.0f, radScale});
            const float alphaOut = std::clamp(popAlpha * arc.color.a * (arc.isCrit ? 0.96f : 0.84f) * arcVfxIntensity * af, 0.0f, 1.0f);
            instancedScratch_.push_back({arcM, Vec4f{arc.color.r, arc.color.g, arc.color.b, alphaOut},
                                         Vec4f{1.0f, 3.0f, elapsedTimeSec_ + arc.age * 4.0f, arc.isCrit ? 1.20f : 0.90f}});
        }
        flushEntityInstances(slashArcMesh_, vp, instancedScratch_);
    }

    // Batch 4 (Additive): Velocity-Stretched Glowing Sparks, Loot Crystals & Rising Rarity Motes (vfxMode=4 -> 1 DC)
    for (const auto& gi : currSnap.groundItems) {
        const int rIdx = static_cast<int>(gi.rarity);
        if (!viewFrustum.sphereVisible({gi.pos.x, gi.height + 2.5f, gi.pos.y}, 4.5f)) continue;
        const float lf = isFpView ? nearCamXZ(gi.pos.x, gi.pos.y, 0.8f, 1.4f) : 1.0f;
        if (lf <= 0.01f) continue;
        const Color4 rCol = ItemRarityColor(gi.rarity);
        const float itemSeed = gi.pos.x * 1.37f + gi.pos.y * 2.19f;
        const float spin = static_cast<float>(currSnap.tick) * 0.04f + itemSeed;
        const float hover = 0.06f + 0.04f * std::sin(spin * 2.5f);

        // Luminous floating rarity crystal above each loot chest
        const float gemScale = 0.16f + std::min(rIdx, 5) * 0.016f;
        Mat4 gemM = Mat4::translate({gi.pos.x, gi.height + hover + 0.62f, gi.pos.y}) *
                    Mat4::rotateY(spin * 2.2f) *
                    Mat4::scale({gemScale, gemScale * 1.55f, gemScale});
        instancedScratch_.push_back({gemM, Vec4f{rCol.r, rCol.g, rCol.b, 0.92f * lf},
                                     Vec4f{1.0f, 4.0f, elapsedTimeSec_, 1.05f + rIdx * 0.08f}});

        // Rising helical glowing motes inside Uncommon+ loot beams
        if (rIdx >= static_cast<int>(ItemRarity::Uncommon)) {
            static constexpr int kMoteCount[6] = {0, 3, 5, 7, 10, 12};
            static constexpr float kMoteH[6]   = {0.0f, 2.5f, 3.6f, 4.7f, 6.0f, 7.2f};
            const int rc = std::clamp(rIdx, 1, 5);
            const int count = kMoteCount[rc];
            const float maxH = kMoteH[rc] * (isFpView ? 0.78f : 1.0f);
            for (int k = 0; k < count; ++k) {
                const float fk = static_cast<float>(k);
                const float speed = 0.24f + 0.05f * std::fmod(fk * 1.618f, 1.0f);
                const float u = std::fmod(elapsedTimeSec_ * speed + fk / static_cast<float>(count) + std::abs(itemSeed * 0.13f), 1.0f);
                const float ang = itemSeed + fk * 2.39996f + u * 5.2f;
                const float rad = (0.12f + 0.20f * std::fmod(fk * 0.73f + 0.21f, 1.0f)) * (1.0f - 0.35f * u);
                const float mx = gi.pos.x + std::cos(ang) * rad;
                const float mz = gi.pos.y + std::sin(ang) * rad;
                const float my = gi.height + 0.22f + u * maxH;
                const float fadeM = std::sin(u * kPi) * (1.0f - 0.30f * u);
                const float sz = (0.026f + 0.014f * std::fmod(fk * 0.41f, 1.0f)) * (0.7f + 0.5f * fadeM);
                Mat4 moteM = Mat4::translate({mx, my, mz}) *
                             Mat4::rotateY(ang) *
                             Mat4::scale({sz, sz * 3.6f, sz});
                const Vec4f mCol = (rc == 5 && (k % 2 == 0))
                    ? Vec4f{1.0f, 0.78f, 0.34f, fadeM * 0.92f * lf}
                    : Vec4f{std::min(1.0f, rCol.r * 0.7f + 0.3f),
                            std::min(1.0f, rCol.g * 0.7f + 0.3f),
                            std::min(1.0f, rCol.b * 0.7f + 0.3f),
                            fadeM * 0.88f * lf};
                instancedScratch_.push_back({moteM, mCol, Vec4f{1.0f, 4.0f, elapsedTimeSec_, 1.25f}});
            }
        }
    }
    for (const auto& p : spellVfx_.particles()) {
        const float pf = p.isMeleeSpark
            ? (isFpView ? nearCamAtten(p.pos, 0.55f, 0.85f)
                        : (isTpView ? nearCamAtten(p.pos, 0.45f, 0.75f) : 1.0f))
            : (isFpView ? nearCamAtten(p.pos, 1.45f, 2.35f)
                        : (isTpView ? nearCamAtten(p.pos, 0.85f, 1.35f) : 1.0f));
        if (pf <= 0.01f) continue;
        float t = std::clamp(p.age / p.lifetime, 0.0f, 1.0f);
        float pScaleMul = p.isMeleeSpark
            ? (isFpView ? 0.76f : (isTpView ? 0.86f : 0.96f))
            : (isFpView ? 0.55f : (isTpView ? 0.72f : 0.90f));
        float pIntensity = p.isMeleeSpark
            ? (isFpView ? 0.80f : (isTpView ? 0.88f : 0.96f))
            : vfxIntensity;
        Vec3 sc = (p.startScale * (1.0f - t) + p.endScale * t) * pScaleMul;

        // Align and elongate fast-moving sparks along their velocity vector for sleek energy trails!
        const float spdSq = p.vel.x * p.vel.x + p.vel.y * p.vel.y + p.vel.z * p.vel.z;
        Mat4 model;
        if (spdSq > 0.36f) {
            const float spd = std::sqrt(spdSq);
            const Vec3 up = p.vel * (1.0f / spd); // sparkMesh_ primary axis is local +Y
            const Vec3 ref = (std::abs(up.y) < 0.95f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
            Vec3 right = {ref.y * up.z - ref.z * up.y, ref.z * up.x - ref.x * up.z, ref.x * up.y - ref.y * up.x};
            const float rLen = std::sqrt(right.x * right.x + right.y * right.y + right.z * right.z);
            if (rLen > 1e-5f) right = right * (1.0f / rLen);
            const Vec3 fwd = {up.y * right.z - up.z * right.y, up.z * right.x - up.x * right.z, up.x * right.y - up.y * right.x};
            const float stretch = std::clamp(1.0f + spd * 0.24f, 1.0f, 3.6f);
            const float slim = 1.0f / std::sqrt(stretch * 0.85f + 0.15f);
            Mat4 basis = Mat4::identity();
            basis.m[0] = right.x * sc.x * slim;    basis.m[1] = right.y * sc.x * slim;    basis.m[2] = right.z * sc.x * slim;
            basis.m[4] = up.x * sc.y * stretch;    basis.m[5] = up.y * sc.y * stretch;    basis.m[6] = up.z * sc.y * stretch;
            basis.m[8] = fwd.x * sc.z * slim;      basis.m[9] = fwd.y * sc.z * slim;      basis.m[10] = fwd.z * sc.z * slim;
            basis.m[12] = p.pos.x;                 basis.m[13] = p.pos.y;                 basis.m[14] = p.pos.z;
            model = basis;
        } else {
            model = Mat4::translate(p.pos) * Mat4::rotateY(p.yaw) * Mat4::rotateX(p.yaw * 0.6f) * Mat4::scale(sc);
        }
        const float fadeP = std::pow(1.0f - t, 1.15f);
        instancedScratch_.push_back({model,
                                     Vec4f{p.color.r, p.color.g, p.color.b, fadeP * p.color.a * 0.82f * pIntensity * pf},
                                     Vec4f{1.0f, 4.0f, elapsedTimeSec_, p.isMeleeSpark ? 1.15f : 0.95f}});
    }
    flushEntityInstances(sparkMesh_, vp, instancedScratch_);

    dev_->setBlend(BlendMode::Alpha);
    dev_->setDepthWrite(true);

    // HD 4x4 Animated VFX Sprite Sheets & Glowing Ground Magic Circles (additive blending!)
    if (useHd && fxQuadProg_) {
        dev_->useProgram(fxQuadProg_);
        if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
        dev_->setDepthWrite(false);
        dev_->setBlend(BlendMode::Additive);

        // Glowing Arcane Rune Circles beneath Epic / Legendary / Mythic ground loot chests
        if (fxCircleArcaneTex_) {
            for (const auto& gi : currSnap.groundItems) {
                const int rIdx = static_cast<int>(gi.rarity);
                if (rIdx < static_cast<int>(ItemRarity::Epic)) continue;
                const float cScale = 1.45f + static_cast<float>(rIdx - 3) * 0.28f;
                if (!viewFrustum.sphereVisible({gi.pos.x, gi.height + 0.1f, gi.pos.y}, cScale)) continue;
                const float lf = isFpView ? nearCamXZ(gi.pos.x, gi.pos.y, 0.9f, 1.5f) : 1.0f;
                if (lf <= 0.01f) continue;
                const Color4 rCol = ItemRarityColor(gi.rarity);
                const float itemSeed = gi.pos.x * 1.37f + gi.pos.y * 2.19f;
                const float pulse = 0.88f + 0.12f * std::sin(elapsedTimeSec_ * 2.4f + itemSeed);
                Mat4 cm = Mat4::translate({gi.pos.x, gi.height + 0.09f, gi.pos.y}) *
                          Mat4::rotateY(elapsedTimeSec_ * 0.55f + itemSeed) *
                          Mat4::scale({cScale, 1.0f, cScale});
                drawFxQuad(cm, fxCircleArcaneTex_, {0.0f, 0.0f}, {1.0f, 1.0f},
                           {rCol.r, rCol.g, rCol.b, (0.48f + (rIdx - 3) * 0.12f) * pulse * lf},
                           false, 1.0f, 0.72f);
            }
        }

        // Glowing Arcane / Fel Magic Circles under Waygates & Healing Fountains (feathered + core boosted)
        for (const auto& in : currSnap.interactables) {
            if (in.destroyed) continue;
            if (in.kind == 0 && fxCircleArcaneTex_) {
                Mat4 m = Mat4::translate({in.pos.x, in.height + 0.11f, in.pos.y}) *
                         Mat4::rotateY(elapsedTimeSec_ * 0.8f) *
                         Mat4::scale({in.radius * 2.5f, 1.0f, in.radius * 2.5f});
                drawFxQuad(m, fxCircleArcaneTex_, {0.0f, 0.0f}, {1.0f, 1.0f}, {0.55f, 0.85f, 1.0f, 0.78f}, false, 0.9f, 0.65f);
            } else if (in.kind == 3 && fxCircleArcaneTex_) {
                Mat4 m = Mat4::translate({in.pos.x, in.height + 0.11f, in.pos.y}) *
                         Mat4::rotateY(-elapsedTimeSec_ * 0.5f) *
                         Mat4::scale({in.radius * 2.2f, 1.0f, in.radius * 2.2f});
                drawFxQuad(m, fxCircleArcaneTex_, {0.0f, 0.0f}, {1.0f, 1.0f}, {0.35f, 1.0f, 0.65f, 0.68f}, false, 0.9f, 0.65f);
            } else if (in.kind == 4 && fxCircleFelTex_) {
                Mat4 m = Mat4::translate({in.pos.x, in.height + 0.11f, in.pos.y}) *
                         Mat4::rotateY(elapsedTimeSec_ * 1.1f) *
                         Mat4::scale({in.radius * 2.3f, 1.0f, in.radius * 2.3f});
                drawFxQuad(m, fxCircleFelTex_, {0.0f, 0.0f}, {1.0f, 1.0f}, {1.0f, 0.45f, 0.25f, 0.74f}, false, 0.9f, 0.65f);
            }
        }

        // Animated 4x4 VFX Sprite Sheet bursts: smooth dual-frame crossfade + radial edge feather + upright 3D burst billboard
        auto isGroundOnlyVfx = [](std::string_view k) {
            return k == "blood_pool" || k == "consecration" || k == "defile_ground" || k == "devotion_aura" ||
                   k == "healing_rain" || k == "blizzard" || k == "earthquake" || k == "war_stomp" ||
                   k == "entangling_roots" || k == "hunter_freezing_trap" || k == "summon_portal";
        };
        for (const auto& vs : activeVfxSprites_) {
            TextureHandle tex = getVfxSheetTexture(vs.vfxKind);
            if (!tex) continue;
            float sf = isFpView ? nearCamXZ(vs.worldPos.x, vs.worldPos.z, 1.65f, 2.5f)
                     : (isTpView ? nearCamXZ(vs.worldPos.x, vs.worldPos.z, 0.90f, 1.6f) : 1.0f);
            if (sf <= 0.01f) continue;
            if (vs.vfxKind == "blood_pool") {
                const float poolT = std::clamp(vs.age / 0.50f, 0.0f, 0.999f);
                const int fp = std::clamp(static_cast<int>(poolT * 16.0f), 0, 15);
                const float poolAlpha = vs.age <= 0.50f ? 1.0f : std::clamp(1.0f - (vs.age - 0.50f) / 0.12f, 0.0f, 1.0f);
                const float colp = static_cast<float>(fp % 4) * 0.25f;
                const float rowp = static_cast<float>(fp / 4) * 0.25f;
                const float rPool = isFpView ? std::min(vs.radius, 3.2f) : (isTpView ? std::min(vs.radius, 3.4f) : vs.radius);
                const float scPool = rPool / 0.45f;
                dev_->setBlend(BlendMode::Alpha);
                const Mat4 mp = Mat4::translate(vs.worldPos) * Mat4::scale({scPool, 1.0f, scPool});
                drawFxQuad(mp, tex, {colp, rowp}, {0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, std::clamp(sf * poolAlpha, 0.0f, 1.0f)},
                           false, 0.85f, 0.0f);
                dev_->setBlend(BlendMode::Additive);
                continue;
            }
            float t = std::clamp(vs.age / std::max(vs.lifetime, 0.01f), 0.0f, 0.999f);
            float fPos = t * 15.0f;
            int f0 = std::clamp(static_cast<int>(fPos), 0, 15);
            int f1 = std::min(15, f0 + 1);
            float fBlend = fPos - static_cast<float>(f0);
            float col0 = static_cast<float>(f0 % 4) * 0.25f;
            float row0 = static_cast<float>(f0 / 4) * 0.25f;
            float col1 = static_cast<float>(f1 % 4) * 0.25f;
            float row1 = static_cast<float>(f1 / 4) * 0.25f;

            float clampedR = isFpView ? std::min(vs.radius, 2.3f) : (isTpView ? std::min(vs.radius, 3.0f) : vs.radius);
            float sc = clampedR * (0.68f + 0.34f * t);
            float baseAlpha = isFpView ? 0.38f : (isTpView ? 0.56f : 0.78f);
            float popIn = std::clamp(t / 0.08f, 0.0f, 1.0f);
            float alphaFade = popIn * ((t < 0.76f) ? baseAlpha : baseAlpha * (1.0f - (t - 0.76f) / 0.24f)) * sf;

            // 1) Ground energy burst decal (dual-frame crossfaded, radial feathered + incandescent core boost)
            Mat4 mGround = Mat4::translate(vs.worldPos) * Mat4::scale({sc, 1.0f, sc});
            const float a0 = std::clamp(alphaFade * (1.0f - fBlend), 0.0f, 1.0f);
            const float a1 = std::clamp(alphaFade * fBlend, 0.0f, 1.0f);
            if (a0 > 0.005f) drawFxQuad(mGround, tex, {col0, row0}, {0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, a0}, false, 1.0f, 0.78f);
            if (a1 > 0.005f && f1 != f0) drawFxQuad(mGround, tex, {col1, row1}, {0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, a1}, false, 1.0f, 0.78f);

            // 2) Upright camera-facing 3D volumetric burst billboard for non-ground spells (gives true 3D depth!)
            if (!isGroundOnlyVfx(vs.vfxKind)) {
                const float dx = eyePos.x - vs.worldPos.x;
                const float dz = eyePos.z - vs.worldPos.z;
                const float camYaw = std::atan2(dx, dz);
                const float scV = sc * 0.78f;
                // uvQuadMesh_ lies in XZ; rotateX(+pi/2) stands it upright facing +Z, rotateY(camYaw) faces camera
                Mat4 mBill = Mat4::translate({vs.worldPos.x, vs.worldPos.y + scV * 0.42f, vs.worldPos.z}) *
                             Mat4::rotateY(camYaw) *
                             Mat4::rotateX(1.5707963f) *
                             Mat4::scale({scV, 1.0f, scV});
                const float vbMul = isFpView ? 0.50f : 0.72f;
                if (a0 * vbMul > 0.005f) drawFxQuad(mBill, tex, {col0, row0}, {0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, a0 * vbMul}, false, 1.0f, 0.85f);
                if (a1 * vbMul > 0.005f && f1 != f0) drawFxQuad(mBill, tex, {col1, row1}, {0.25f, 0.25f}, {1.0f, 1.0f, 1.0f, a1 * vbMul}, false, 1.0f, 0.85f);
            }
        }

        dev_->setBlend(BlendMode::Alpha);
        dev_->setDepthWrite(true);
    }

    // Local Point Light ground glow halos + lamp core markers (additive, no custom shader/uniforms needed).
    if (!terrain.pointLights().empty()) {
        struct VisLight {
            const PointLightDef* pl = nullptr;
            Vec3 pos;
            float groundY = 0.0f;
            float flickerMul = 1.0f;
            float distSq = 0.0f;
        };
        std::vector<VisLight> visLights;
        for (const auto& pl : terrain.pointLights()) {
            if (!pl.enabled || pl.radius <= 0.05f) continue;
            const float groundY = terrain.sampleHeight(pl.pos.x, pl.pos.y);
            const Vec3 lpos{pl.pos.x, groundY + pl.heightOffset, pl.pos.y};
            const float dx = lpos.x - eyePos.x, dy = lpos.y - eyePos.y, dz = lpos.z - eyePos.z;
            const float dSq = dx * dx + dy * dy + dz * dz;
            if (dSq > 180.0f * 180.0f) continue;
            const float fl = std::clamp(pl.flicker, 0.0f, 1.0f);
            const float seed = pl.pos.x * 3.17f + pl.pos.y * 7.13f;
            const float flickerMul = 1.0f + fl * (0.14f * std::sin(elapsedTimeSec_ * 11.3f + seed) +
                                                 0.09f * std::sin(elapsedTimeSec_ * 23.7f + seed * 1.7f));
            visLights.push_back({&pl, lpos, groundY, flickerMul, dSq});
        }
        if (!visLights.empty()) {
            std::sort(visLights.begin(), visLights.end(),
                      [](const VisLight& a, const VisLight& b) { return a.distSq < b.distSq; });
            if (visLights.size() > 32) visLights.resize(32);

            dev_->setDepthWrite(false);
            dev_->setBlend(BlendMode::Additive);
            if (fxQuadProg_ && fxCircleArcaneTex_) {
                dev_->useProgram(fxQuadProg_);
                if (auto* fu = static_cast<FxQuadUniforms*>(dev_->uniformData(fxQuadProg_))) fu->vp = vp;
                for (const auto& vl : visLights) {
                    const auto& pl = *vl.pl;
                    const float inten = std::clamp(pl.intensity, 0.2f, 4.0f);
                    const float baseA = std::min(0.22f, 0.10f * inten * vl.flickerMul * 0.65f);
                    for (int layer = 0; layer < 3; ++layer) {
                        const float scaleMul = (layer == 0) ? 2.0f : (layer == 1 ? 1.35f : 0.75f);
                        const float aMul = (layer == 0) ? 0.55f : (layer == 1 ? 0.85f : 1.0f);
                        const float diam = pl.radius * scaleMul;
                        const Mat4 m = Mat4::translate({vl.pos.x, vl.groundY + 0.12f + 0.02f * layer, vl.pos.z}) *
                                        Mat4::rotateY(elapsedTimeSec_ * 0.15f * (layer + 1)) *
                                        Mat4::scale({diam, 1.0f, diam});
                        drawFxQuad(m, fxCircleArcaneTex_, {0.0f, 0.0f}, {1.0f, 1.0f},
                                   {pl.color.r, pl.color.g, pl.color.b, std::clamp(baseA * aMul, 0.01f, 0.35f)});
                    }
                }
                dev_->useProgram(entityProg_);
                if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = vp;
            }
            if (opts.showPointLights) {
                for (const auto& vl : visLights) {
                    const auto& pl = *vl.pl;
                    const float coreR = std::clamp(pl.radius * 0.03f, 0.14f, 0.38f);
                    drawMesh(sphereMesh_,
                             Mat4::translate(vl.pos) * Mat4::scale({coreR, coreR * 1.25f, coreR}),
                             {pl.color.r, pl.color.g, pl.color.b, 0.95f}, 1.5f);
                    drawMesh(ringMesh_,
                             Mat4::translate({vl.pos.x, vl.groundY + 0.15f, vl.pos.z}) *
                             Mat4::scale({pl.radius * 1.6f, 1.0f, pl.radius * 1.6f}),
                             {pl.color.r, pl.color.g, pl.color.b, 0.28f * vl.flickerMul}, 1.0f);
                }
            }
            dev_->setBlend(BlendMode::Alpha);
            dev_->setDepthWrite(true);
            dev_->useProgram(entityProg_);
            if (auto* eu = static_cast<EntityUniforms*>(dev_->uniformData(entityProg_))) eu->vp = vp;
        }
    }

    // Finish the main scene pass before the post-process pass targets the final output.
    dev_->endPass();

    // Post-Processing Pass: mild unsharp mask + contrast S-curve + vignette + night grade
    if (postActive) {
        PassDesc postPass;
        postPass.target = drawToFbo ? fbo_ : 0;
        postPass.width = vw;
        postPass.height = vh;
        postPass.clearColor = false;
        postPass.clearDepth = false;
        if (dev_->beginPass(postPass)) {
            dev_->useProgram(postProg_);
            if (auto* pu = static_cast<PostUniforms*>(dev_->uniformData(postProg_))) {
                pu->params = Vec4f{1.0f / std::max(1.0f, static_cast<float>(vw)),
                                   1.0f / std::max(1.0f, static_cast<float>(vh)),
                                   std::clamp(opts.postVignette, 0.0f, 1.0f), nightBlend};
            }
            dev_->setTextureUnit(0, postColorTex_);
            dev_->setDepthTest(false);
            dev_->setDepthWrite(false);
            dev_->setBlend(BlendMode::None);
            dev_->draw(fsQuadMesh_.vbo, fsQuadMesh_.ebo, fsQuadMesh_.indexCount);
            frameStats_.drawCalls++;
            frameStats_.triangles += 2;
            dev_->endPass();
        }
    }
}

bool SceneRenderer::screenToWorld(float normX, float normY, const RtsCamera& cam, float aspect,
                                  const TerrainMap& terrain, Vec2& outWorld) const {
    // Construct camera ray from NDC coordinates
    float ndcX = normX * 2.0f - 1.0f;
    float ndcY = 1.0f - normY * 2.0f;

    Vec3 eye = cam.eyePosition();
    Vec3 forward = cam.forwardVector();
    Vec3 right = Vec3::cross(forward, {0.0f, 1.0f, 0.0f}).normalized();
    Vec3 up = Vec3::cross(right, forward).normalized();

    Vec3 rayOrigin = eye;
    Vec3 dir = forward;
    if (cam.orthographicTopDown) {
        float halfH = std::max(4.0f, cam.distance * 0.52f);
        float halfW = halfH * std::max(0.25f, aspect);
        rayOrigin = eye + right * (ndcX * halfW) + up * (ndcY * halfH);
    } else {
        float halfH = std::tan(cam.fovRad * 0.5f);
        float halfW = halfH * aspect;
        dir = (forward + right * (ndcX * halfW) + up * (ndcY * halfH)).normalized();
    }

    if (std::abs(dir.y) < 1e-4f) return false;
    // Ray-march refinement against heightmap
    float t = -rayOrigin.y / dir.y;
    if (t < 0.0f) return false;
    Vec3 hit = rayOrigin + dir * t;
    for (int iter = 0; iter < 4; ++iter) {
        float h = terrain.sampleHeight(hit.x, hit.z);
        t = (h - rayOrigin.y) / dir.y;
        // Refinement can walk the hit behind the camera; that is a miss, not a hit at t < 0.
        if (t < 0.0f) return false;
        hit = rayOrigin + dir * t;
    }
    if (hit.x < 0.0f || hit.z < 0.0f || hit.x > terrain.worldWidth() || hit.z > terrain.worldHeight()) {
        return false;
    }
    outWorld = {hit.x, hit.z};
    return true;
}

bool SceneRenderer::ProjectWorldToScreen(const Mat4& m, Vec3 worldPos, Vec2& outNorm) noexcept {
    float cx = m.m[0] * worldPos.x + m.m[4] * worldPos.y + m.m[8]  * worldPos.z + m.m[12];
    float cy = m.m[1] * worldPos.x + m.m[5] * worldPos.y + m.m[9]  * worldPos.z + m.m[13];
    float cw = m.m[3] * worldPos.x + m.m[7] * worldPos.y + m.m[11] * worldPos.z + m.m[15];
    if (cw <= 0.001f) return false;
    outNorm.x = (cx / cw) * 0.5f + 0.5f;
    outNorm.y = 0.5f - (cy / cw) * 0.5f;
    return outNorm.x >= -0.1f && outNorm.x <= 1.1f && outNorm.y >= -0.1f && outNorm.y <= 1.1f;
}

bool SceneRenderer::worldToScreen(Vec3 worldPos, const RtsCamera& cam, float aspect, Vec2& outNorm) const {
    return ProjectWorldToScreen(cam.projMatrix(aspect) * cam.viewMatrix(), worldPos, outNorm);
}

} // namespace wce
