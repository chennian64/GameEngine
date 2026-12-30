#pragma once

#include "CoreBase/EntityHandle.hpp"
#include "CoreBase/Math.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace wce {

// Deterministic 2D Uniform Spatial Hash Grid (all queries sorted by EntityHandle::index!)
class UniformSpatialGrid {
public:
    struct Entry {
        EntityHandle handle;
        Vec2 pos;
        int32_t owner = 0;
    };

    void configure(float worldW, float worldH, float cellSize = 4.0f) {
        cellSize_ = std::max(cellSize, 1.0f);
        cols_ = std::max(1, static_cast<int32_t>(std::ceil(worldW / cellSize_)));
        rows_ = std::max(1, static_cast<int32_t>(std::ceil(worldH / cellSize_)));
        cells_.assign(static_cast<std::size_t>(cols_ * rows_), {});
        occupiedCells_.clear();
    }

    void clear() {
        for (int32_t idx : occupiedCells_) {
            cells_[static_cast<std::size_t>(idx)].clear();
        }
        occupiedCells_.clear();
    }

    void insert(EntityHandle handle, Vec2 pos, int32_t owner) {
        if (cells_.empty()) return;
        int32_t cx = std::clamp(static_cast<int32_t>(pos.x / cellSize_), 0, cols_ - 1);
        int32_t cy = std::clamp(static_cast<int32_t>(pos.y / cellSize_), 0, rows_ - 1);
        int32_t idx = cy * cols_ + cx;
        auto& bucket = cells_[static_cast<std::size_t>(idx)];
        if (bucket.empty()) occupiedCells_.push_back(idx);
        bucket.push_back({handle, pos, owner});
    }

    // Writes handles in [pos, radius] into caller-provided `out`, ALWAYS sorted by handle.index ascending.
    void queryRadiusInto(Vec2 center, float radius, int32_t ownerFilter, std::vector<EntityHandle>& out) const {
        out.clear();
        if (cells_.empty() || radius <= 0.0f) return;
        int32_t minX = std::clamp(static_cast<int32_t>((center.x - radius) / cellSize_), 0, cols_ - 1);
        int32_t maxX = std::clamp(static_cast<int32_t>((center.x + radius) / cellSize_), 0, cols_ - 1);
        int32_t minY = std::clamp(static_cast<int32_t>((center.y - radius) / cellSize_), 0, rows_ - 1);
        int32_t maxY = std::clamp(static_cast<int32_t>((center.y + radius) / cellSize_), 0, rows_ - 1);
        float r2 = radius * radius;

        for (int32_t cy = minY; cy <= maxY; ++cy) {
            for (int32_t cx = minX; cx <= maxX; ++cx) {
                for (const auto& e : cells_[static_cast<std::size_t>(cy * cols_ + cx)]) {
                    if (ownerFilter >= 0 && e.owner != ownerFilter) continue;
                    if (Vec2::distanceSq(center, e.pos) <= r2) {
                        out.push_back(e.handle);
                    }
                }
            }
        }
        std::sort(out.begin(), out.end(), [](EntityHandle a, EntityHandle b) {
            return a.index < b.index;
        });
    }

    // Returns handles in [pos, radius], ALWAYS sorted by handle.index ascending for determinism!
    std::vector<EntityHandle> queryRadius(Vec2 center, float radius, int32_t ownerFilter = -1) const {
        std::vector<EntityHandle> out;
        queryRadiusInto(center, radius, ownerFilter, out);
        return out;
    }

private:
    float cellSize_ = 4.0f;
    int32_t cols_ = 8;
    int32_t rows_ = 8;
    std::vector<std::vector<Entry>> cells_;
    std::vector<int32_t> occupiedCells_;
};

} // namespace wce
