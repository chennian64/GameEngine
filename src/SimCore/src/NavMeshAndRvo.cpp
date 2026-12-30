#include "SimCore/NavMeshAndRvo.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace wce {

void NavMesh::buildFromTerrain(const TerrainMap& terrain, const std::vector<NavBridgeLink>& links) {
    polys_.clear();
    links_ = links;
    gridW_ = terrain.width();
    gridH_ = terrain.height();
    tileSize_ = terrain.tileSize();
    tileToPoly_.assign(static_cast<std::size_t>(gridW_ * gridH_), -1);

    // Greedy maximal convex rectangle decomposition per cliff elevation layer
    const int32_t maxSpan = (static_cast<int64_t>(gridW_) * gridH_ > 65536) ? 11 : 4;
    for (int32_t y = 0; y < gridH_; ++y) {
        for (int32_t x = 0; x < gridW_; ++x) {
            int32_t idx = y * gridW_ + x;
            if (tileToPoly_[static_cast<std::size_t>(idx)] != -1) continue;
            if (!terrain.isWalkable(x, y)) continue;

            uint8_t layer = terrain.cliffAt(x, y);
            int32_t maxX = x;
            while (maxX + 1 < gridW_ && (maxX - x) < maxSpan) {
                int32_t ni = y * gridW_ + (maxX + 1);
                if (tileToPoly_[static_cast<std::size_t>(ni)] != -1) break;
                if (!terrain.isWalkable(maxX + 1, y) || terrain.cliffAt(maxX + 1, y) != layer) break;
                ++maxX;
            }
            int32_t maxY = y;
            while (maxY + 1 < gridH_ && (maxY - y) < maxSpan) {
                bool rowOk = true;
                for (int32_t cx = x; cx <= maxX; ++cx) {
                    int32_t ni = (maxY + 1) * gridW_ + cx;
                    if (tileToPoly_[static_cast<std::size_t>(ni)] != -1 ||
                        !terrain.isWalkable(cx, maxY + 1) ||
                        terrain.cliffAt(cx, maxY + 1) != layer) {
                        rowOk = false;
                        break;
                    }
                }
                if (!rowOk) break;
                ++maxY;
            }

            NavPolyCell poly;
            poly.id = static_cast<int32_t>(polys_.size());
            poly.minX = x; poly.minY = y; poly.maxX = maxX; poly.maxY = maxY;
            poly.layer = layer;
            poly.center = {
                (static_cast<float>(x + maxX + 1) * 0.5f) * tileSize_,
                (static_cast<float>(y + maxY + 1) * 0.5f) * tileSize_
            };
            for (int32_t cy = y; cy <= maxY; ++cy) {
                for (int32_t cx = x; cx <= maxX; ++cx) {
                    tileToPoly_[static_cast<std::size_t>(cy * gridW_ + cx)] = poly.id;
                }
            }
            polys_.push_back(std::move(poly));
        }
    }

    auto addEdge = [&](int32_t a, int32_t b) {
        if (a < 0 || b < 0 || a == b) return;
        auto& nb = polys_[static_cast<std::size_t>(a)].neighbors;
        if (std::find(nb.begin(), nb.end(), b) == nb.end()) nb.push_back(b);
    };

    // Connect adjacent same-layer polygons across shared edges
    for (int32_t y = 0; y < gridH_; ++y) {
        for (int32_t x = 0; x < gridW_; ++x) {
            int32_t a = tileToPoly_[static_cast<std::size_t>(y * gridW_ + x)];
            if (a < 0) continue;
            if (x + 1 < gridW_) {
                int32_t b = tileToPoly_[static_cast<std::size_t>(y * gridW_ + (x + 1))];
                if (b >= 0 && b != a && polys_[static_cast<std::size_t>(a)].layer == polys_[static_cast<std::size_t>(b)].layer) {
                    addEdge(a, b);
                    addEdge(b, a);
                }
            }
            if (y + 1 < gridH_) {
                int32_t b = tileToPoly_[static_cast<std::size_t>((y + 1) * gridW_ + x)];
                if (b >= 0 && b != a && polys_[static_cast<std::size_t>(a)].layer == polys_[static_cast<std::size_t>(b)].layer) {
                    addEdge(a, b);
                    addEdge(b, a);
                }
            }
        }
    }

    // Connect multi-elevation Ramp / Bridge portals!
    for (const auto& link : links_) {
        int32_t pa = findPolyAt(link.fromPos);
        int32_t pb = findPolyAt(link.toPos);
        if (pa >= 0 && pb >= 0 && pa != pb) {
            addEdge(pa, pb);
            if (link.bidirectional) addEdge(pb, pa);
        }
    }

    // Deterministic neighbor order
    for (auto& p : polys_) std::sort(p.neighbors.begin(), p.neighbors.end());
}

int32_t NavMesh::findPolyAt(Vec2 worldPos) const noexcept {
    if (gridW_ <= 0 || gridH_ <= 0) return -1;
    int32_t tx = std::clamp(static_cast<int32_t>(std::floor(worldPos.x / tileSize_)), 0, gridW_ - 1);
    int32_t ty = std::clamp(static_cast<int32_t>(std::floor(worldPos.y / tileSize_)), 0, gridH_ - 1);
    int32_t direct = tileToPoly_[static_cast<std::size_t>(ty * gridW_ + tx)];
    if (direct >= 0) return direct;
    // Bounded local ring search only: never snap across walls to distant polygons.
    for (int32_t r = 1; r <= 4; ++r) {
        int32_t bestRing = -1;
        float bestD = 1e18f;
        for (int32_t dy = -r; dy <= r; ++dy) {
            for (int32_t dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                int32_t nx = tx + dx, ny = ty + dy;
                if (nx < 0 || ny < 0 || nx >= gridW_ || ny >= gridH_) continue;
                int32_t pid = tileToPoly_[static_cast<std::size_t>(ny * gridW_ + nx)];
                if (pid < 0) continue;
                float d = Vec2::distanceSq(polys_[static_cast<std::size_t>(pid)].center, worldPos);
                if (d < bestD) { bestD = d; bestRing = pid; }
            }
        }
        if (bestRing >= 0) return bestRing;
    }
    return -1;
}

std::vector<Vec2> NavMesh::findSmoothPath(Vec2 startWorld, Vec2 goalWorld) const {
    int32_t startP = findPolyAt(startWorld);
    int32_t goalP = findPolyAt(goalWorld);
    // Off-mesh endpoints or an unreachable goal: return no path instead of a straight line
    // that would drag the unit through cliffs and walls.
    if (startP < 0 || goalP < 0) return {};
    const auto& gp = polys_[static_cast<std::size_t>(goalP)];
    const float minWx = (static_cast<float>(gp.minX) + 0.25f) * tileSize_;
    const float maxWx = (static_cast<float>(gp.maxX) + 0.75f) * tileSize_;
    const float minWy = (static_cast<float>(gp.minY) + 0.25f) * tileSize_;
    const float maxWy = (static_cast<float>(gp.maxY) + 0.75f) * tileSize_;
    const Vec2 clampedGoal{
        std::clamp(goalWorld.x, minWx, std::max(minWx, maxWx)),
        std::clamp(goalWorld.y, minWy, std::max(minWy, maxWy))
    };
    if (startP == goalP) return {clampedGoal};

    const std::size_t n = polys_.size();
    struct Node {
        float f;
        int32_t id;
        bool operator>(const Node& o) const noexcept {
            return f > o.f || (f == o.f && id > o.id);
        }
    };
    struct NavScratch {
        std::vector<float> gCost;
        std::vector<int32_t> parent;
        std::vector<uint32_t> gStamp;
        std::vector<uint32_t> closedStamp;
        std::vector<Node> openHeap;
        uint32_t gen = 1;
    };
    thread_local NavScratch sc;
    if (sc.gCost.size() < n) {
        sc.gCost.resize(n, 0.0f);
        sc.parent.resize(n, -1);
        sc.gStamp.resize(n, 0);
        sc.closedStamp.resize(n, 0);
    }
    if (++sc.gen == 0) {
        std::fill(sc.gStamp.begin(), sc.gStamp.end(), 0);
        std::fill(sc.closedStamp.begin(), sc.closedStamp.end(), 0);
        sc.gen = 1;
    }
    const uint32_t gen = sc.gen;
    sc.openHeap.clear();

    sc.gCost[static_cast<std::size_t>(startP)] = 0.0f;
    sc.parent[static_cast<std::size_t>(startP)] = -1;
    sc.gStamp[static_cast<std::size_t>(startP)] = gen;
    sc.openHeap.push_back({Vec2::distance(polys_[static_cast<std::size_t>(startP)].center, goalWorld), startP});
    std::push_heap(sc.openHeap.begin(), sc.openHeap.end(), std::greater<Node>{});

    bool reached = false;
    while (!sc.openHeap.empty()) {
        std::pop_heap(sc.openHeap.begin(), sc.openHeap.end(), std::greater<Node>{});
        Node cur = sc.openHeap.back();
        sc.openHeap.pop_back();
        if (sc.closedStamp[static_cast<std::size_t>(cur.id)] == gen) continue;
        sc.closedStamp[static_cast<std::size_t>(cur.id)] = gen;
        if (cur.id == goalP) { reached = true; break; }

        const auto& pc = polys_[static_cast<std::size_t>(cur.id)];
        const float curG = sc.gCost[static_cast<std::size_t>(cur.id)];
        for (int32_t nb : pc.neighbors) {
            const std::size_t uNb = static_cast<std::size_t>(nb);
            if (sc.closedStamp[uNb] == gen) continue;
            float step = Vec2::distance(pc.center, polys_[uNb].center);
            float ng = curG + step;
            if (sc.gStamp[uNb] != gen || ng < sc.gCost[uNb]) {
                sc.gStamp[uNb] = gen;
                sc.gCost[uNb] = ng;
                sc.parent[uNb] = cur.id;
                float h = Vec2::distance(polys_[uNb].center, goalWorld);
                sc.openHeap.push_back({ng + h, nb});
                std::push_heap(sc.openHeap.begin(), sc.openHeap.end(), std::greater<Node>{});
            }
        }
    }

    if (!reached) return {};

    std::vector<int32_t> chain;
    for (int32_t c = goalP; c != -1 && c != startP; c = sc.parent[static_cast<std::size_t>(c)]) {
        chain.push_back(c);
    }
    std::reverse(chain.begin(), chain.end());

    std::vector<Vec2> waypoints;
    waypoints.reserve(chain.size() + 1);
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (i + 1 < chain.size()) {
            waypoints.push_back(polys_[static_cast<std::size_t>(chain[i])].center);
        }
    }
    waypoints.push_back(clampedGoal);
    return waypoints;
}

Vec2 RvoAvoidance::ComputeSafeVelocity(const RvoAgent& self,
                                       const std::vector<RvoAgent>& neighbors,
                                       float timeHorizonSec) {
    Vec2 result = self.prefVel;
    const float invTau = 1.0f / std::max(timeHorizonSec, 0.1f);

    for (const auto& nb : neighbors) {
        if (nb.handle == self.handle) continue;
        Vec2 relPos = nb.pos - self.pos;
        Vec2 relVel = result - nb.vel;
        float distSq = relPos.lengthSq();
        float combRad = self.radius + nb.radius + 0.08f;
        float combRadSq = combRad * combRad;

        // Ignore distant agents
        const float reach = combRad + (self.maxSpeed + nb.maxSpeed) * timeHorizonSec;
        if (distSq > reach * reach) continue;

        Vec2 u{0.0f, 0.0f};
        Vec2 normal{0.0f, 0.0f};
        if (distSq > combRadSq) {
            // Check whether relative velocity enters the Velocity Obstacle cone within timeHorizonSec
            Vec2 w = relVel - relPos * invTau;
            float wLenSq = w.lengthSq();
            float dotProd = Vec2::dot(w, relPos);
            float dist = std::sqrt(std::max(distSq, 1e-6f));
            float combRadTau = combRad * invTau;

            if (dotProd < 0.0f && (dotProd * dotProd) > combRadSq * wLenSq) {
                // Cutoff circle region: inside VO iff |w| < combRad / tau
                float wLen = std::sqrt(std::max(wLenSq, 1e-6f));
                if (wLen < combRadTau) {
                    Vec2 unitW = (wLen > 1e-5f) ? (w * (1.0f / wLen)) : Vec2{-relPos.y / dist, relPos.x / dist};
                    Vec2 u = unitW * (combRadTau - wLen);
                    result = result + u * 0.5f;
                }
            } else {
                // Cone leg region: inside VO iff relVel projects toward relPos AND perpendicular distance to relPos < sin(alpha)*|relVel|
                float relVelLenSq = relVel.lengthSq();
                float rvDotP = Vec2::dot(relVel, relPos);
                if (rvDotP > 0.0f && relVelLenSq > 1e-6f) {
                    float leg = std::sqrt(std::max(distSq - combRadSq, 1e-6f));
                    float cross = relPos.x * w.y - relPos.y * w.x;
                    // Test whether relVel lies inside the cone angle: (relPos x relVel)^2 < combRad^2 * |relVel|^2 (approx for cone)
                    float perp = std::abs(relPos.x * relVel.y - relPos.y * relVel.x) / dist;
                    float along = rvDotP / dist;
                    if (perp * leg < combRad * along) {
                        Vec2 dir;
                        if (cross >= 0.0f) {
                            // Left leg
                            dir = {(relPos.x * leg - relPos.y * combRad) / distSq,
                                   (relPos.x * combRad + relPos.y * leg) / distSq};
                        } else {
                            // Right leg
                            dir = {(relPos.x * leg + relPos.y * combRad) / distSq,
                                   (-relPos.x * combRad + relPos.y * leg) / distSq};
                        }
                        float proj = Vec2::dot(relVel, dir);
                        Vec2 u = dir * proj - relVel;
                        result = result + u * 0.5f; // Reciprocal 50% responsibility
                    }
                }
            }
        } else {
            // Immediate collision penetration resolution
            float dist = std::sqrt(std::max(distSq, 1e-6f));
            Vec2 pushDir = (dist > 1e-4f) ? (relPos * (-1.0f / dist)) : Vec2{1.0f, 0.0f};
            float pen = combRad - dist;
            result = result + pushDir * (pen * 4.5f);
        }
    }

    float speed = result.length();
    if (speed > self.maxSpeed && speed > 1e-5f) {
        result = result * (self.maxSpeed / speed);
    }
    return result;
}

} // namespace wce
