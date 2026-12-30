#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"
#include "SimCore/TerrainMap.hpp"

#include <cstdint>
#include <vector>

namespace wce {

// Explicit multi-elevation Ramp / Bridge portal connecting two NavMesh layers
struct NavBridgeLink {
    Vec2 fromPos;
    Vec2 toPos;
    uint8_t fromLayer = 0;
    uint8_t toLayer = 1;
    float width = 2.0f;
    bool bidirectional = true;
};

struct NavPolyCell {
    int32_t id = 0;
    int32_t minX = 0, minY = 0, maxX = 0, maxY = 0; // Grid rectangle merged into convex nav region
    uint8_t layer = 0;
    Vec2 center;
    std::vector<int32_t> neighbors;
};

// Multi-layer Convex Region NavMesh supporting bridges & ramps across cliff elevations
class NavMesh {
public:
    void buildFromTerrain(const TerrainMap& terrain, const std::vector<NavBridgeLink>& links = {});
    int32_t findPolyAt(Vec2 worldPos) const noexcept;
    std::vector<Vec2> findSmoothPath(Vec2 startWorld, Vec2 goalWorld) const;

    const std::vector<NavPolyCell>& polys() const noexcept { return polys_; }
    const std::vector<NavBridgeLink>& bridgeLinks() const noexcept { return links_; }

private:
    std::vector<NavPolyCell> polys_;
    std::vector<NavBridgeLink> links_;
    int32_t gridW_ = 0;
    int32_t gridH_ = 0;
    float tileSize_ = 1.0f;
    std::vector<int32_t> tileToPoly_;
};

// Deterministic RVO2-style Local Velocity Avoidance (Reciprocal Velocity Obstacles)
struct RvoAgent {
    EntityHandle handle;
    Vec2 pos;
    Vec2 vel;
    Vec2 prefVel;
    float radius = 0.45f;
    float maxSpeed = 4.0f;
};

class RvoAvoidance {
public:
    // Computes collision-free new velocity for agent[selfIdx] considering neighbors (sorted deterministically!)
    static Vec2 ComputeSafeVelocity(const RvoAgent& self,
                                    const std::vector<RvoAgent>& neighbors,
                                    float timeHorizonSec = 1.2f);
};

} // namespace wce
