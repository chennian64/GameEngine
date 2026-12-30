#include "SimCore/CollisionSystem.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace wce {

void CollisionSystem::rebuildStaticColliders(const TerrainMap& terrain) {
    staticBoxes_.clear();

    // 1. Doodad colliders (trees & rocks)
    for (const auto& d : terrain.doodads()) {
        if (!d.blocksPath || d.walkableTop) continue;
        const float base = d.collisionRadius > 0.0f
            ? d.collisionRadius
            : ((d.kind == "rock") ? 0.48f : 0.32f);
        const float half = std::max(0.05f, base * std::max(0.05f, d.scale));
        staticBoxes_.push_back({
            Rect{d.x - half, d.y - half, d.x + half, d.y + half},
            kLayerDoodad
        });
    }

    // 2. Non-walkable cliff/blocked tiles adjacent to walkable tiles (boundary walls only for speed!)
    const int32_t w = terrain.width();
    const int32_t h = terrain.height();
    const float ts = terrain.tileSize();
    static constexpr int dx[4] = {1, -1, 0, 0};
    static constexpr int dy[4] = {0, 0, 1, -1};

    for (int32_t y = 0; y < h; ++y) {
        for (int32_t x = 0; x < w; ++x) {
            if (terrain.isWalkable(x, y)) continue;
            bool touchesWalkable = false;
            for (int k = 0; k < 4; ++k) {
                if (terrain.inBounds(x + dx[k], y + dy[k]) && terrain.isWalkable(x + dx[k], y + dy[k])) {
                    touchesWalkable = true;
                    break;
                }
            }
            if (touchesWalkable) {
                staticBoxes_.push_back({
                    Rect{x * ts, y * ts, (x + 1) * ts, (y + 1) * ts},
                    kLayerCliffWall
                });
            }
        }
    }

    // 3. Build persistent spatial grid over staticBoxes_ so solveBodies is O(1) per unit instead of O(staticBoxes_)
    staticCellSize_ = 4.0f;
    staticCols_ = std::max(1, static_cast<int32_t>(std::ceil(terrain.worldWidth() / staticCellSize_)));
    staticRows_ = std::max(1, static_cast<int32_t>(std::ceil(terrain.worldHeight() / staticCellSize_)));
    staticGrid_.assign(static_cast<std::size_t>(staticCols_ * staticRows_), {});
    for (uint32_t i = 0; i < static_cast<uint32_t>(staticBoxes_.size()); ++i) {
        const Rect& b = staticBoxes_[i].box;
        int32_t minX = std::clamp(static_cast<int32_t>(std::floor(b.minX / staticCellSize_)), 0, staticCols_ - 1);
        int32_t maxX = std::clamp(static_cast<int32_t>(std::floor(b.maxX / staticCellSize_)), 0, staticCols_ - 1);
        int32_t minY = std::clamp(static_cast<int32_t>(std::floor(b.minY / staticCellSize_)), 0, staticRows_ - 1);
        int32_t maxY = std::clamp(static_cast<int32_t>(std::floor(b.maxY / staticCellSize_)), 0, staticRows_ - 1);
        for (int32_t cy = minY; cy <= maxY; ++cy) {
            for (int32_t cx = minX; cx <= maxX; ++cx) {
                staticGrid_[static_cast<std::size_t>(cy * staticCols_ + cx)].push_back(i);
            }
        }
    }
    staticSeenStamp_.assign(staticBoxes_.size(), 0);
    staticStampGen_ = 1;
}

bool CollisionSystem::ResolveCircleAabb(Vec2& center, float radius, const Rect& box,
                                        Vec2& outNormal, float& outDepth) noexcept {
    float closestX = std::clamp(center.x, box.minX, box.maxX);
    float closestY = std::clamp(center.y, box.minY, box.maxY);
    float dx = center.x - closestX;
    float dy = center.y - closestY;
    float distSq = dx * dx + dy * dy;

    if (distSq >= radius * radius) return false;

    if (distSq > 1e-8f) {
        float dist = std::sqrt(distSq);
        outNormal = {dx / dist, dy / dist};
        outDepth = radius - dist;
        center += outNormal * outDepth;
        return true;
    }

    // Center is strictly inside the box: push out along shallowest axis
    float left = center.x - box.minX;
    float right = box.maxX - center.x;
    float bottom = center.y - box.minY;
    float top = box.maxY - center.y;
    float minPen = std::min({left, right, bottom, top});
    if (minPen == left) {
        outNormal = {-1.0f, 0.0f};
        outDepth = left + radius;
    } else if (minPen == right) {
        outNormal = {1.0f, 0.0f};
        outDepth = right + radius;
    } else if (minPen == bottom) {
        outNormal = {0.0f, -1.0f};
        outDepth = bottom + radius;
    } else {
        outNormal = {0.0f, 1.0f};
        outDepth = top + radius;
    }
    center += outNormal * outDepth;
    return true;
}

bool CollisionSystem::SweepSegmentCircle(Vec2 segA, Vec2 segB, Vec2 circleCenter, float circleRadius, float& outT) noexcept {
    Vec2 d = segB - segA;
    Vec2 f = segA - circleCenter;
    float a = Vec2::dot(d, d);
    if (a < 1e-8f) {
        if (Vec2::dot(f, f) <= circleRadius * circleRadius) {
            outT = 0.0f;
            return true;
        }
        return false;
    }
    float b = 2.0f * Vec2::dot(f, d);
    float c = Vec2::dot(f, f) - circleRadius * circleRadius;
    float disc = b * b - 4.0f * a * c;
    if (disc < 0.0f) return false;
    float sqrtDisc = std::sqrt(disc);
    float t1 = (-b - sqrtDisc) / (2.0f * a);
    float t2 = (-b + sqrtDisc) / (2.0f * a);
    // The whole segment can lie inside the circle (t1 < 0 && t2 > 1); that must still report a hit.
    if (t2 < 0.0f || t1 > 1.0f) return false;
    outT = std::clamp(t1, 0.0f, 1.0f);
    return true;
}

std::vector<CollisionContact> CollisionSystem::solveBodies(std::vector<DynamicBody>& bodies,
                                                           const TerrainMap& terrain,
                                                           int iterations) const {
    std::vector<CollisionContact> contacts;
    if (bodies.empty()) return contacts;

    // Ensure deterministic ordering by EntityHandle::index
    std::sort(bodies.begin(), bodies.end(), [](const DynamicBody& a, const DynamicBody& b) {
        return a.handle.index < b.handle.index;
    });

    const float maxW = terrain.worldWidth() - 0.5f;
    const float maxH = terrain.worldHeight() - 0.5f;

    // Spatial hash cell buckets for O(N) broadphase (reusable across ticks to avoid 57k vector allocs on 720x720)
    constexpr float kCell = 3.0f;
    const int32_t cols = std::max(1, static_cast<int32_t>(std::ceil(terrain.worldWidth() / kCell)));
    const int32_t rows = std::max(1, static_cast<int32_t>(std::ceil(terrain.worldHeight() / kCell)));
    if (dynCols_ != cols || dynRows_ != rows) {
        dynCols_ = cols;
        dynRows_ = rows;
        dynGrid_.assign(static_cast<std::size_t>(cols * rows), {});
        dynOccupied_.clear();
    }
    if (staticSeenStamp_.size() < staticBoxes_.size()) {
        staticSeenStamp_.assign(staticBoxes_.size(), 0);
    }

    bodySeenStamp_.assign(bodies.size(), -1);
    auto& seenStamp = bodySeenStamp_;
    auto& staticCandidates = staticCandidatesScratch_;
    staticCandidates.reserve(32);

    // Radii are invariant across solver iterations: compute once outside the loop.
    float maxBodyRadius = 0.0f;
    for (const auto& b : bodies) maxBodyRadius = std::max(maxBodyRadius, b.radius);

    for (int iter = 0; iter < iterations; ++iter) {
        for (int32_t idx : dynOccupied_) dynGrid_[static_cast<std::size_t>(idx)].clear();
        dynOccupied_.clear();
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            int32_t cx = std::clamp(static_cast<int32_t>(bodies[i].pos.x / kCell), 0, cols - 1);
            int32_t cy = std::clamp(static_cast<int32_t>(bodies[i].pos.y / kCell), 0, rows - 1);
            int32_t idx = cy * cols + cx;
            auto& bucket = dynGrid_[static_cast<std::size_t>(idx)];
            if (bucket.empty()) dynOccupied_.push_back(idx);
            bucket.push_back(i);
        }

        // 1. Circle vs Circle (mass-weighted penetration separation)
        // Stamp array dedupes pairs when a large body spans multiple broadphase cells.
        std::fill(seenStamp.begin(), seenStamp.end(), -1);
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            auto& a = bodies[i];
            // Query every cell the body's circle actually overlaps (radius can exceed one cell).
            const float reach = a.radius + maxBodyRadius;
            int32_t minCx = std::clamp(static_cast<int32_t>((a.pos.x - reach) / kCell), 0, cols - 1);
            int32_t maxCx = std::clamp(static_cast<int32_t>((a.pos.x + reach) / kCell), 0, cols - 1);
            int32_t minCy = std::clamp(static_cast<int32_t>((a.pos.y - reach) / kCell), 0, rows - 1);
            int32_t maxCy = std::clamp(static_cast<int32_t>((a.pos.y + reach) / kCell), 0, rows - 1);

            for (int32_t ny = minCy; ny <= maxCy; ++ny) {
                for (int32_t nx = minCx; nx <= maxCx; ++nx) {
                    for (std::size_t j : dynGrid_[static_cast<std::size_t>(ny * cols + nx)]) {
                        if (j <= i) continue; // Only check each pair (i < j) once deterministically
                        if (seenStamp[j] == static_cast<int32_t>(i)) continue;
                        seenStamp[j] = static_cast<int32_t>(i);
                        auto& b = bodies[j];
                        if ((a.mask & b.layer) == 0 || (b.mask & a.layer) == 0) continue;
                        float totalInvMass = a.invMass + b.invMass;
                        if (totalInvMass <= 0.0f) continue; // Both immovable structures

                        Vec2 delta = a.pos - b.pos;
                        float minDist = a.radius + b.radius;
                        float distSq = delta.lengthSq();
                        if (distSq >= minDist * minDist) continue;

                        Vec2 normal;
                        float pen = 0.0f;
                        if (distSq > 1e-8f) {
                            float dist = std::sqrt(distSq);
                            normal = delta / dist;
                            pen = minDist - dist;
                        } else {
                            // Deterministic fallback axis when centers coincide exactly
                            normal = {1.0f, 0.0f};
                            pen = minDist;
                        }

                        float ratioA = a.invMass / totalInvMass;
                        float ratioB = b.invMass / totalInvMass;
                        a.pos += normal * (pen * ratioA);
                        b.pos -= normal * (pen * ratioB);

                        if (iter == 0) {
                            contacts.push_back({a.handle, b.handle, normal, pen});
                        }
                    }
                }
            }
        }

        // 2. Circle vs Static AABBs via staticGrid_ (Cliffs, Blocked Tiles, Trees, Rocks) & Map Bounds
        for (auto& body : bodies) {
            if (body.invMass <= 0.0f) continue; // Static buildings don't slide
            if (!staticGrid_.empty()) {
                if (++staticStampGen_ <= 0) {
                    std::fill(staticSeenStamp_.begin(), staticSeenStamp_.end(), 0);
                    staticStampGen_ = 1;
                }
                const int32_t gen = staticStampGen_;
                staticCandidates.clear();
                int32_t minSx = std::clamp(static_cast<int32_t>(std::floor((body.pos.x - body.radius) / staticCellSize_)), 0, staticCols_ - 1);
                int32_t maxSx = std::clamp(static_cast<int32_t>(std::floor((body.pos.x + body.radius) / staticCellSize_)), 0, staticCols_ - 1);
                int32_t minSy = std::clamp(static_cast<int32_t>(std::floor((body.pos.y - body.radius) / staticCellSize_)), 0, staticRows_ - 1);
                int32_t maxSy = std::clamp(static_cast<int32_t>(std::floor((body.pos.y + body.radius) / staticCellSize_)), 0, staticRows_ - 1);
                for (int32_t sy = minSy; sy <= maxSy; ++sy) {
                    for (int32_t sx = minSx; sx <= maxSx; ++sx) {
                        for (uint32_t bi : staticGrid_[static_cast<std::size_t>(sy * staticCols_ + sx)]) {
                            if (staticSeenStamp_[bi] != gen) {
                                staticSeenStamp_[bi] = gen;
                                staticCandidates.push_back(bi);
                            }
                        }
                    }
                }
                std::sort(staticCandidates.begin(), staticCandidates.end());
                for (uint32_t bi : staticCandidates) {
                    const auto& sb = staticBoxes_[bi];
                    if ((body.mask & sb.layer) == 0) continue;
                    if (body.pos.x + body.radius < sb.box.minX || body.pos.x - body.radius > sb.box.maxX ||
                        body.pos.y + body.radius < sb.box.minY || body.pos.y - body.radius > sb.box.maxY) {
                        continue;
                    }
                    Vec2 norm;
                    float depth = 0.0f;
                    if (ResolveCircleAabb(body.pos, body.radius, sb.box, norm, depth)) {
                        if (iter == 0) {
                            contacts.push_back({body.handle, kInvalidEntity, norm, depth});
                        }
                    }
                }
            }
            body.pos.x = std::clamp(body.pos.x, 0.5f, maxW);
            body.pos.y = std::clamp(body.pos.y, 0.5f, maxH);
        }
    }

    return contacts;
}

} // namespace wce
