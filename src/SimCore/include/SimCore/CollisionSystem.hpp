#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "SimCore/SpatialGrid.hpp"
#include "SimCore/TerrainMap.hpp"

#include <cstdint>
#include <vector>

namespace wce {

// Bitmask collision layers for Warcraft/RPG physics
enum CollisionLayer : uint32_t {
    kLayerNone       = 0,
    kLayerGroundUnit = 1u << 0,
    kLayerAirUnit    = 1u << 1,
    kLayerStructure  = 1u << 2,
    kLayerDoodad     = 1u << 3,
    kLayerCliffWall  = 1u << 4,
    kLayerProjectile = 1u << 5,
    kLayerPickupItem = 1u << 6,
    kLayerAllSolid   = kLayerGroundUnit | kLayerStructure | kLayerDoodad | kLayerCliffWall
};

struct DynamicBody {
    EntityHandle handle;
    Vec2 pos;
    float radius = 0.45f;
    float invMass = 1.0f; // 0.0f for immovable structures/towers
    uint32_t layer = kLayerGroundUnit;
    uint32_t mask = kLayerAllSolid;
};

struct StaticAabb {
    Rect box;
    uint32_t layer = kLayerDoodad;
};

struct CollisionContact {
    EntityHandle bodyA;
    EntityHandle bodyB; // kInvalidEntity if static wall/doodad
    Vec2 normal;        // Points from B to A
    float penetration = 0.0f;
};

struct SweepHit {
    bool hit = false;
    float t = 1.0f; // [0..1] fraction along segment
    Vec2 point;
    EntityHandle target;
};

// Deterministic 2D/2.5D Rigid-Body & Trigger Collision Solver
class CollisionSystem {
public:
    // Rebuilds static AABB colliders from terrain cliffs, blocked tiles, and doodads
    void rebuildStaticColliders(const TerrainMap& terrain);

    // Resolves Circle-Circle and Circle-AABB penetrations deterministically across iterations
    // Returns list of unique contact pairs detected this tick
    std::vector<CollisionContact> solveBodies(std::vector<DynamicBody>& bodies,
                                              const TerrainMap& terrain,
                                              int iterations = 3) const;

    // Continuous swept segment vs circle intersection (for fast projectiles / skillshots)
    static bool SweepSegmentCircle(Vec2 segA, Vec2 segB, Vec2 circleCenter, float circleRadius, float& outT) noexcept;

    // Circle vs AABB overlap test & minimum translation vector
    static bool ResolveCircleAabb(Vec2& center, float radius, const Rect& box, Vec2& outNormal, float& outDepth) noexcept;

    const std::vector<StaticAabb>& staticColliders() const noexcept { return staticBoxes_; }

private:
    std::vector<StaticAabb> staticBoxes_;
    float staticCellSize_ = 4.0f;
    int32_t staticCols_ = 1;
    int32_t staticRows_ = 1;
    std::vector<std::vector<uint32_t>> staticGrid_;

    // Reusable dynamic broadphase buffers (avoids O(W*H) per-tick allocation on 720x720+ maps)
    mutable int32_t dynCols_ = 0;
    mutable int32_t dynRows_ = 0;
    mutable std::vector<std::vector<std::size_t>> dynGrid_;
    mutable std::vector<int32_t> dynOccupied_;
    mutable std::vector<int32_t> staticSeenStamp_;
    mutable int32_t staticStampGen_ = 1;
    mutable std::vector<int32_t> bodySeenStamp_;
    mutable std::vector<uint32_t> staticCandidatesScratch_;
};

} // namespace wce
