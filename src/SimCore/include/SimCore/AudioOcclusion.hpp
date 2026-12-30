#pragma once

#include "SimCore/TerrainMap.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace wce {

// A dynamic acoustic occluder: units, gates, trees and other props that are not
// part of the static pathing texture but should muffle sound that passes through them.
struct AudioOccluder {
    Vec2 pos;
    float radius = 1.0f;
    float strength = 1.0f; // 0..~1.5; gates/portals use a stronger value than a single unit
};

// Approximate room-volume gain for reverb: small rooms get more early-reflection
// energy, large halls get a longer/looser tail. 8m x 8m x 4m is the neutral reference.
inline float ReverbVolumeGain(const Rect& bounds) {
    const float w = std::max(0.5f, bounds.maxX - bounds.minX);
    const float h = std::max(0.5f, bounds.maxY - bounds.minY);
    const float volume = std::max(1.0f, w * h * 4.0f);
    return std::clamp(std::cbrt(256.0f / volume), 0.45f, 2.0f);
}

// Cheap acoustic occlusion estimate for 3D sound: samples the terrain pathing layer
// along the listener->source segment and counts blocked/cliff tiles. Water and plain
// ground are transparent; walls, cliffs and explicitly blocked tiles muffle the source.
// Dynamic occluders (units/props/gates) are tested as vertical capsules along the same
// segment, so moving armies and closed gates also low-pass the source.
inline float AudioOcclusionBetween(const TerrainMap& terrain, Vec3 listener, Vec3 source,
                                   const std::vector<AudioOccluder>* occluders = nullptr) {
    const float dx = source.x - listener.x;
    const float dz = source.z - listener.z;
    const float dist = std::sqrt(dx * dx + dz * dz);
    if (dist < 0.01f) return 0.0f;
    // High cap keeps the sample spacing at ~0.6 units even on long distances, so thin walls are not skipped.
    const int steps = std::clamp(static_cast<int>(std::ceil(dist / 0.6f)), 1, 512);
    int blocked = 0;
    for (int i = 1; i < steps; ++i) {
        const float t = static_cast<float>(i) / static_cast<float>(steps);
        const float x = listener.x + dx * t;
        const float z = listener.z + dz * t;
        const uint8_t flags = terrain.pathingAtWorld(x, z);
        if ((flags & (PathingFlags::Blocked | PathingFlags::Cliff)) != 0) ++blocked;
    }

    float occluderStrength = 0.0f;
    if (occluders != nullptr && !occluders->empty()) {
        const Vec2 p{listener.x, listener.z};
        const Vec2 q{source.x, source.z};
        const Vec2 seg = q - p;
        const float len2 = seg.lengthSq();
        const float invLen2 = (len2 > 1e-6f) ? (1.0f / len2) : 0.0f;
        const float segMinX = std::min(p.x, q.x);
        const float segMaxX = std::max(p.x, q.x);
        const float segMinY = std::min(p.y, q.y);
        const float segMaxY = std::max(p.y, q.y);
        for (const auto& occ : *occluders) {
            if (occ.radius <= 0.01f) continue;
            if (occ.pos.x + occ.radius < segMinX || occ.pos.x - occ.radius > segMaxX ||
                occ.pos.y + occ.radius < segMinY || occ.pos.y - occ.radius > segMaxY) {
                continue;
            }
            float t = 0.0f;
            if (invLen2 > 0.0f) t = std::clamp(Vec2::dot(occ.pos - p, seg) * invLen2, 0.0f, 1.0f);
            // Ignore occluders the listener/source is standing inside; only crossings count.
            if (t <= 0.02f || t >= 0.98f) continue;
            const Vec2 closest = p + seg * t;
            if (Vec2::distanceSq(closest, occ.pos) <= occ.radius * occ.radius) occluderStrength += occ.strength;
        }
    }

    float result = 0.0f;
    if (blocked > 0) result = 0.45f + 0.08f * static_cast<float>(blocked);
    if (occluderStrength > 0.0f) {
        result = std::max(result, 0.28f + 0.14f * std::min(occluderStrength, 4.0f));
    }
    return std::clamp(result, 0.0f, 0.95f);
}

} // namespace wce
