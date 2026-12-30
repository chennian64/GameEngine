#include "SimCore/TerrainMap.hpp"
#include "CoreBase/BinaryStream.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace wce {

using json = nlohmann::json;

namespace {
// Shared metric for every terrain brush so the editor's shape selector applies uniformly.
float brushShapeDistance(BrushShape shape, float px, float py, float cx, float cy) noexcept {
    const float dx = std::fabs(px - cx);
    const float dy = std::fabs(py - cy);
    switch (shape) {
        case BrushShape::Square: return std::max(dx, dy);
        case BrushShape::Diamond: return dx + dy;
        case BrushShape::Circle:
        default: return std::sqrt(dx * dx + dy * dy);
    }
}

// Compact RLE + Base64 codec for large terrain JSON serialization (keeps 720x720 source/terrain.json tiny & fast)
std::vector<uint8_t> rleCompressBytes(std::span<const uint8_t> in) {
    std::vector<uint8_t> out;
    out.reserve(in.size() / 4 + 32);
    std::size_t i = 0;
    while (i < in.size()) {
        std::size_t run = 1;
        while (i + run < in.size() && run < 130 && in[i + run] == in[i]) ++run;
        if (run >= 3) {
            out.push_back(static_cast<uint8_t>(0x80u | (run - 3)));
            out.push_back(in[i]);
            i += run;
        } else {
            std::size_t litStart = i;
            std::size_t litLen = 0;
            while (i < in.size() && litLen < 128) {
                std::size_t ahead = 1;
                while (i + ahead < in.size() && ahead < 3 && in[i + ahead] == in[i]) ++ahead;
                if (ahead >= 3) break;
                ++i;
                ++litLen;
            }
            out.push_back(static_cast<uint8_t>(litLen - 1));
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(litStart),
                       in.begin() + static_cast<std::ptrdiff_t>(litStart + litLen));
        }
    }
    return out;
}

bool rleDecompressBytes(std::span<const uint8_t> in, std::size_t expectedSize, std::vector<uint8_t>& out) {
    out.clear();
    out.reserve(expectedSize);
    std::size_t i = 0;
    while (i < in.size()) {
        uint8_t hdr = in[i++];
        if (hdr & 0x80u) {
            if (i >= in.size()) return false;
            std::size_t count = static_cast<std::size_t>(hdr & 0x7Fu) + 3;
            uint8_t val = in[i++];
            if (out.size() + count > expectedSize) return false;
            out.insert(out.end(), count, val);
        } else {
            std::size_t count = static_cast<std::size_t>(hdr) + 1;
            if (i + count > in.size() || out.size() + count > expectedSize) return false;
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(i),
                       in.begin() + static_cast<std::ptrdiff_t>(i + count));
            i += count;
        }
    }
    return out.size() == expectedSize;
}

std::string base64Encode(std::span<const uint8_t> in) {
    static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((in.size() + 2) / 3) * 4);
    std::size_t i = 0;
    while (i + 3 <= in.size()) {
        uint32_t v = (static_cast<uint32_t>(in[i]) << 16) |
                     (static_cast<uint32_t>(in[i + 1]) << 8) |
                     static_cast<uint32_t>(in[i + 2]);
        out.push_back(kTab[(v >> 18) & 63]);
        out.push_back(kTab[(v >> 12) & 63]);
        out.push_back(kTab[(v >> 6) & 63]);
        out.push_back(kTab[v & 63]);
        i += 3;
    }
    if (i < in.size()) {
        uint32_t v = static_cast<uint32_t>(in[i]) << 16;
        if (i + 1 < in.size()) v |= static_cast<uint32_t>(in[i + 1]) << 8;
        out.push_back(kTab[(v >> 18) & 63]);
        out.push_back(kTab[(v >> 12) & 63]);
        out.push_back(i + 1 < in.size() ? kTab[(v >> 6) & 63] : '=');
        out.push_back('=');
    }
    return out;
}

bool base64Decode(std::string_view in, std::vector<uint8_t>& out) {
    auto dec = [](unsigned char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    out.clear();
    out.reserve((in.size() / 4) * 3);
    uint32_t buf = 0;
    int bits = 0;
    for (unsigned char c : in) {
        if (c == '=' || c == '\n' || c == '\r' || c == ' ') continue;
        int v = dec(c);
        if (v < 0) return false;
        buf = (buf << 6) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((buf >> bits) & 0xFFu));
        }
    }
    return true;
}
} // namespace

Vec2 FlowField::sample(float x, float y) const noexcept {
    if (width <= 0 || height <= 0 || dirs.empty()) return {0.0f, 0.0f};
    int32_t tx = std::clamp(static_cast<int32_t>(x), 0, width - 1);
    int32_t ty = std::clamp(static_cast<int32_t>(y), 0, height - 1);
    return dirs[static_cast<std::size_t>(ty * width + tx)];
}

void TerrainMap::resize(int32_t width, int32_t height) {
    width_ = std::clamp(width, kMinDimension, kMaxDimension);
    height_ = std::clamp(height, kMinDimension, kMaxDimension);
    const std::size_t n = static_cast<std::size_t>(width_ * height_);
    heights_.assign(n, 0.0f);
    cliffs_.assign(n, 0);
    blocked_.assign(n, 0);
    cliffBlocked_.assign(n, 0);
    pathing_.assign(n, PathingFlags::Ground);
    blight_.assign(n, 0);
    splats_.assign(n, {255, 0, 0, 0}); // 100% grass default
}

void TerrainMap::resizePreserve(int32_t newWidth, int32_t newHeight) {
    int32_t clampedW = std::clamp(newWidth, kMinDimension, kMaxDimension);
    int32_t clampedH = std::clamp(newHeight, kMinDimension, kMaxDimension);
    if (clampedW == width_ && clampedH == height_) return;
    const int32_t oldW = width_;
    const int32_t oldH = height_;
    auto oldHeights = std::move(heights_);
    auto oldCliffs = std::move(cliffs_);
    auto oldBlocked = std::move(blocked_);
    auto oldPathing = std::move(pathing_);
    auto oldBlight = std::move(blight_);
    auto oldSplats = std::move(splats_);

    resize(clampedW, clampedH);
    const int32_t copyW = std::min(oldW, width_);
    const int32_t copyH = std::min(oldH, height_);
    for (int32_t y = 0; y < copyH; ++y) {
        for (int32_t x = 0; x < copyW; ++x) {
            std::size_t oldIdx = static_cast<std::size_t>(y * oldW + x);
            std::size_t newIdx = static_cast<std::size_t>(y * width_ + x);
            if (oldIdx < oldHeights.size()) heights_[newIdx] = oldHeights[oldIdx];
            if (oldIdx < oldCliffs.size()) cliffs_[newIdx] = oldCliffs[oldIdx];
            if (oldIdx < oldBlocked.size()) blocked_[newIdx] = oldBlocked[oldIdx];
            if (oldIdx < oldPathing.size()) pathing_[newIdx] = oldPathing[oldIdx];
            if (oldIdx < oldBlight.size()) blight_[newIdx] = oldBlight[oldIdx];
            if (oldIdx < oldSplats.size()) splats_[newIdx] = oldSplats[oldIdx];
        }
    }
    rebuildWalkabilityFromCliffs();
}

float TerrainMap::heightAtTile(int32_t tx, int32_t ty) const noexcept {
    tx = std::clamp(tx, 0, width_ - 1);
    ty = std::clamp(ty, 0, height_ - 1);
    std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    return heights_[idx] + static_cast<float>(cliffs_[idx]) * 1.4f;
}

void TerrainMap::setHeightAtTile(int32_t tx, int32_t ty, float h) noexcept {
    if (!inBounds(tx, ty)) return;
    heights_[static_cast<std::size_t>(ty * width_ + tx)] = std::clamp(h, -10.0f, 20.0f);
}

float TerrainMap::sampleHeight(float wx, float wy) const noexcept {
    float fx = std::clamp(wx / tileSize_ - 0.5f, 0.0f, static_cast<float>(width_ - 1));
    float fy = std::clamp(wy / tileSize_ - 0.5f, 0.0f, static_cast<float>(height_ - 1));
    int32_t x0 = static_cast<int32_t>(fx);
    int32_t y0 = static_cast<int32_t>(fy);
    int32_t x1 = std::min(x0 + 1, width_ - 1);
    int32_t y1 = std::min(y0 + 1, height_ - 1);
    float tx = fx - static_cast<float>(x0);
    float ty = fy - static_cast<float>(y0);
    float h00 = heightAtTile(x0, y0);
    float h10 = heightAtTile(x1, y0);
    float h01 = heightAtTile(x0, y1);
    float h11 = heightAtTile(x1, y1);
    float hx0 = h00 + (h10 - h00) * tx;
    float hx1 = h01 + (h11 - h01) * tx;
    return hx0 + (hx1 - hx0) * ty;
}

uint8_t TerrainMap::cliffAt(int32_t tx, int32_t ty) const noexcept {
    if (!inBounds(tx, ty)) return 0;
    return cliffs_[static_cast<std::size_t>(ty * width_ + tx)];
}

void TerrainMap::setCliffAt(int32_t tx, int32_t ty, uint8_t level) noexcept {
    if (!inBounds(tx, ty)) return;
    cliffs_[static_cast<std::size_t>(ty * width_ + tx)] = std::min<uint8_t>(level, 4);
}

std::array<uint8_t, 8> TerrainMap::splatAt(int32_t tx, int32_t ty) const noexcept {
    if (!inBounds(tx, ty)) return {255, 0, 0, 0};
    return splats_[static_cast<std::size_t>(ty * width_ + tx)];
}

void TerrainMap::setSplatAt(int32_t tx, int32_t ty, std::array<uint8_t, 8> weights) noexcept {
    if (!inBounds(tx, ty)) return;
    splats_[static_cast<std::size_t>(ty * width_ + tx)] = weights;
}

bool TerrainMap::isWalkable(int32_t tx, int32_t ty) const noexcept {
    if (!inBounds(tx, ty)) return false;
    std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    return blocked_[idx] == 0 && cliffBlocked_[idx] == 0;
}

void TerrainMap::setBlocked(int32_t tx, int32_t ty, bool b) noexcept {
    if (!inBounds(tx, ty)) return;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    blocked_[idx] = b ? 1 : 0;
    uint8_t& p = pathing_[idx];
    if (b) {
        p |= PathingFlags::Blocked;
    } else {
        p &= static_cast<uint8_t>(~PathingFlags::Blocked);
        if ((p & (PathingFlags::Ground | PathingFlags::Water | PathingFlags::AirOnly)) == 0) p |= PathingFlags::Ground;
    }
}

bool TerrainMap::isWorldWalkable(float wx, float wy) const noexcept {
    int32_t tx = static_cast<int32_t>(std::floor(wx / tileSize_));
    int32_t ty = static_cast<int32_t>(std::floor(wy / tileSize_));
    return isWalkable(tx, ty);
}

uint8_t TerrainMap::pathingAt(int32_t tx, int32_t ty) const noexcept {
    if (!inBounds(tx, ty)) return PathingFlags::Blocked | PathingFlags::Cliff;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    uint8_t flags = idx < pathing_.size() ? pathing_[idx] : PathingFlags::Ground;
    if (idx < cliffBlocked_.size() && cliffBlocked_[idx] != 0) flags |= PathingFlags::Cliff;
    return flags;
}

uint8_t TerrainMap::pathingAtWorld(float wx, float wy) const noexcept {
    return pathingAt(static_cast<int32_t>(std::floor(wx / tileSize_)),
                     static_cast<int32_t>(std::floor(wy / tileSize_)));
}

void TerrainMap::setPathingAt(int32_t tx, int32_t ty, uint8_t flags) noexcept {
    if (!inBounds(tx, ty)) return;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    uint8_t base = flags & static_cast<uint8_t>(PathingFlags::Ground | PathingFlags::Water |
                                                PathingFlags::Blocked | PathingFlags::NoBuild |
                                                PathingFlags::AirOnly);
    // Air-only tiles intentionally carry no ground/water classification; everything else defaults to ground.
    if ((base & (PathingFlags::Ground | PathingFlags::Water | PathingFlags::AirOnly)) == 0) {
        base |= PathingFlags::Ground;
    }
    pathing_[idx] = base;
    blocked_[idx] = (base & PathingFlags::Blocked) ? 1 : 0;
}

bool TerrainMap::blightAt(int32_t tx, int32_t ty) const noexcept {
    if (!inBounds(tx, ty)) return false;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    return idx < blight_.size() && blight_[idx] != 0;
}

void TerrainMap::setBlightAt(int32_t tx, int32_t ty, bool blighted) noexcept {
    if (!inBounds(tx, ty)) return;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    if (idx < blight_.size()) blight_[idx] = blighted ? 1 : 0;
}

void TerrainMap::applyBlightBrush(float wx, float wy, float radius, bool blighted) {
    const int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    const int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    const int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    const int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            if (brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy) <= radius) {
                setBlightAt(x, y, blighted);
            }
        }
    }
}

void TerrainMap::applyPathingBrush(float wx, float wy, float radius, uint8_t flags, bool set) {
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            if (brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy) <= radius) {
                setPathingAt(x, y, set ? flags : static_cast<uint8_t>(PathingFlags::Ground));
            }
        }
    }
}

void TerrainMap::rebuildWalkabilityFromCliffs() {
    cliffBlocked_.assign(static_cast<std::size_t>(width_ * height_), 0);
    for (int32_t y = 0; y < height_; ++y) {
        for (int32_t x = 0; x < width_; ++x) {
            const std::size_t idx = static_cast<std::size_t>(y * width_ + x);
            // Deep water tiles are impassable so A* routes cleanly across bridges
            if (env_.enableWater && heights_[idx] < env_.waterLevel - 0.22f) {
                cliffBlocked_[idx] = 1;
                continue;
            }
            uint8_t c = cliffAt(x, y);
            // Any tile adjacent to a different cliff level forms a cliff edge barrier
            const int dx[4] = {1, -1, 0, 0};
            const int dy[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                int nx = x + dx[k], ny = y + dy[k];
                if (inBounds(nx, ny) && cliffAt(nx, ny) != c) {
                    if (c > cliffAt(nx, ny)) {
                        cliffBlocked_[idx] = 1;
                    }
                }
            }
        }
    }
    // Mark static doodad footprints using the same AABB half-extent as CollisionSystem plus agent margin,
    // so A* never routes units through AABB corners that CollisionSystem physically rejects.
    // blocks_path=false or walkable_top=true means the doodad is decorative / walk-over.
    for (const auto& d : doodads_) {
        if (!d.blocksPath || d.walkableTop) continue;
        const float base = d.collisionRadius > 0.0f
            ? d.collisionRadius
            : ((d.kind == "rock") ? 0.48f : 0.32f);
        const float half = std::max(0.05f, base * std::max(0.05f, d.scale));
        const float pad = half + tileSize_ * 0.45f;
        const int32_t minX = std::max(0, static_cast<int32_t>(std::floor((d.x - pad) / tileSize_)));
        const int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::floor((d.x + pad) / tileSize_)));
        const int32_t minY = std::max(0, static_cast<int32_t>(std::floor((d.y - pad) / tileSize_)));
        const int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::floor((d.y + pad) / tileSize_)));
        for (int32_t ty = minY; ty <= maxY; ++ty) {
            for (int32_t tx = minX; tx <= maxX; ++tx) {
                const float cx = (tx + 0.5f) * tileSize_;
                const float cy = (ty + 0.5f) * tileSize_;
                if (std::abs(cx - d.x) <= pad && std::abs(cy - d.y) <= pad) {
                    cliffBlocked_[static_cast<std::size_t>(ty * width_ + tx)] = 1;
                }
            }
        }
    }
}

void TerrainMap::applyHeightBrush(float wx, float wy, float radius, float delta) {
    applyHeightBrushEx(wx, wy, radius, delta, 0.0f);
}

void TerrainMap::applyHeightBrushEx(float wx, float wy, float radius, float delta, float hardness) {
    hardness = std::clamp(hardness, 0.0f, 0.99f);
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    const float invR = 1.0f / std::max(radius, 0.01f);
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            float dist = brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy);
            if (dist <= radius) {
                float norm = dist * invR;
                float falloff = 1.0f;
                if (norm > hardness) {
                    float t = (norm - hardness) / std::max(1.0f - hardness, 0.01f);
                    falloff = 1.0f - t;
                }
                setHeightAtTile(x, y, heights_[static_cast<std::size_t>(y * width_ + x)] + delta * falloff);
            }
        }
    }
}

void TerrainMap::applyRampBrush(Vec2 startWorld, Vec2 endWorld, float halfWidth) {
    Vec2 seg = endWorld - startWorld;
    float len = seg.length();
    if (len < 0.25f) return;
    halfWidth = std::clamp(halfWidth, 0.8f, 8.0f);
    Vec2 dir = seg * (1.0f / len);
    float hStart = sampleHeight(startWorld.x, startWorld.y);
    float hEnd = sampleHeight(endWorld.x, endWorld.y);

    float minXf = std::min(startWorld.x, endWorld.x) - halfWidth - 1.0f;
    float maxXf = std::max(startWorld.x, endWorld.x) + halfWidth + 1.0f;
    float minYf = std::min(startWorld.y, endWorld.y) - halfWidth - 1.0f;
    float maxYf = std::max(startWorld.y, endWorld.y) + halfWidth + 1.0f;
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(minXf)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(maxXf)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(minYf)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(maxYf)));

    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            Vec2 p{x + 0.5f, y + 0.5f};
            Vec2 rel = p - startWorld;
            float along = rel.x * dir.x + rel.y * dir.y;
            if (along < -0.5f || along > len + 0.5f) continue;
            float t = std::clamp(along / len, 0.0f, 1.0f);
            Vec2 proj = startWorld + dir * (t * len);
            float perp = Vec2::distance(p, proj);
            if (perp > halfWidth) continue;
            float blend = 1.0f - std::clamp((perp / halfWidth - 0.65f) / 0.35f, 0.0f, 1.0f);
            float targetH = hStart + (hEnd - hStart) * t;
            std::size_t idx = static_cast<std::size_t>(y * width_ + x);
            cliffs_[idx] = 0; // Flatten discrete cliff step into walkable ramp slope
            blocked_[idx] = 0;
            float curH = heights_[idx];
            setHeightAtTile(x, y, curH + (targetH - curH) * blend);
        }
    }
    rebuildWalkabilityFromCliffs();
}

void TerrainMap::applySmoothBrush(float wx, float wy, float radius, float strength) {
    strength = std::clamp(strength, 0.05f, 1.0f);
    int32_t minX = std::max(1, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 2, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(1, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 2, static_cast<int32_t>(std::ceil(wy + radius)));
    std::vector<float> copy = heights_;
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            float dist = brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy);
            if (dist > radius) continue;
            float falloff = (1.0f - dist / std::max(radius, 0.01f)) * strength;
            float avg = 0.0f;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    avg += copy[static_cast<std::size_t>((y + dy) * width_ + (x + dx))];
                }
            }
            avg /= 9.0f;
            float cur = copy[static_cast<std::size_t>(y * width_ + x)];
            setHeightAtTile(x, y, cur + (avg - cur) * falloff);
        }
    }
}

void TerrainMap::applyFlattenBrush(float wx, float wy, float radius, float targetHeight, float strength) {
    strength = std::clamp(strength, 0.05f, 1.0f);
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            float dist = brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy);
            if (dist > radius) continue;
            float falloff = (1.0f - dist / std::max(radius, 0.01f)) * strength;
            float cur = heights_[static_cast<std::size_t>(y * width_ + x)];
            setHeightAtTile(x, y, cur + (targetHeight - cur) * falloff);
        }
    }
}

void TerrainMap::applyNoiseBrush(float wx, float wy, float radius, float amplitude, uint32_t seed) {
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    auto hashNoise = [seed](int32_t x, int32_t y) -> float {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u + seed * 1442695041u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        h ^= (h >> 16u);
        return (static_cast<float>(h & 0xFFFFu) / 32767.5f) - 1.0f;
    };
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            float dist = brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy);
            if (dist > radius) continue;
            float falloff = 1.0f - dist / std::max(radius, 0.01f);
            float n = 0.6f * hashNoise(x, y) + 0.4f * std::sin(x * 0.45f + y * 0.35f);
            float cur = heights_[static_cast<std::size_t>(y * width_ + x)];
            setHeightAtTile(x, y, cur + n * amplitude * falloff);
        }
    }
}

void TerrainMap::autoSplatByHeightAndSlope() {
    for (int32_t y = 0; y < height_; ++y) {
        for (int32_t x = 0; x < width_; ++x) {
            float h = heightAtTile(x, y);
            float hx = std::abs(heightAtTile(std::min(x + 1, width_ - 1), y) - heightAtTile(std::max(x - 1, 0), y)) * 0.5f;
            float hy = std::abs(heightAtTile(x, std::min(y + 1, height_ - 1)) - heightAtTile(x, std::max(y - 1, 0))) * 0.5f;
            float slope = std::sqrt(hx * hx + hy * hy);
            float wGrass = 0.0f, wDirt = 0.0f, wStone = 0.0f, wSnow = 0.0f;
            if (h > 2.6f) {
                wSnow = 0.85f; wStone = 0.15f;
            } else if (slope > 0.45f) {
                wStone = 0.85f; wDirt = 0.15f;
            } else if (env_.enableWater && h < env_.waterLevel + 0.35f) {
                wDirt = 0.80f; wStone = 0.20f;
            } else {
                wGrass = 0.82f; wDirt = 0.18f;
            }
            float sum = std::max(0.001f, wGrass + wDirt + wStone + wSnow);
            splats_[static_cast<std::size_t>(y * width_ + x)] = {
                static_cast<uint8_t>(std::clamp(wGrass / sum * 255.0f, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(wDirt / sum * 255.0f, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(wStone / sum * 255.0f, 0.0f, 255.0f)),
                static_cast<uint8_t>(std::clamp(wSnow / sum * 255.0f, 0.0f, 255.0f))
            };
        }
    }
}

void TerrainMap::applyEnvironmentPreset(int presetId) {
    switch (presetId) {
        case 0: // 艾尔文晴昼
            env_.waterLevel = -0.25f; env_.enableWater = true;
            env_.sunDirection = {0.48f, 0.86f, 0.34f};
            env_.sunColor = {1.0f, 0.96f, 0.88f, 1.0f};
            env_.ambientColor = {0.38f, 0.46f, 0.58f, 1.0f};
            env_.skyTopColor = {0.14f, 0.30f, 0.58f, 1.0f};
            env_.skyHorizonColor = {0.52f, 0.68f, 0.86f, 1.0f};
            env_.fogColor = {0.38f, 0.52f, 0.66f, 1.0f};
            env_.waterColor = {0.14f, 0.52f, 0.76f, 0.72f};
            env_.fogDensity = 0.007f; env_.sunIntensity = 1.05f; env_.ambientIntensity = 0.44f;
            env_.previewTimeOfDay = 11.0f; env_.previewWeather = 0;
            env_.tileset = 0; env_.cliffType = 0;
            break;
        case 1: // 暮色黄昏
            env_.waterLevel = -0.20f; env_.enableWater = true;
            env_.sunDirection = {-0.75f, 0.32f, 0.55f};
            env_.sunColor = {1.0f, 0.58f, 0.28f, 1.0f};
            env_.ambientColor = {0.36f, 0.24f, 0.32f, 1.0f};
            env_.skyTopColor = {0.16f, 0.12f, 0.28f, 1.0f};
            env_.skyHorizonColor = {0.72f, 0.38f, 0.22f, 1.0f};
            env_.fogColor = {0.42f, 0.25f, 0.24f, 1.0f};
            env_.waterColor = {0.22f, 0.28f, 0.42f, 0.75f};
            env_.fogDensity = 0.012f; env_.sunIntensity = 0.95f; env_.ambientIntensity = 0.38f;
            env_.previewTimeOfDay = 17.5f; env_.previewWeather = 0;
            env_.tileset = 0; env_.cliffType = 3;
            break;
        case 2: // 冬泉雪夜
            env_.waterLevel = -0.35f; env_.enableWater = true;
            env_.sunDirection = {-0.30f, 0.62f, -0.45f};
            env_.sunColor = {0.68f, 0.82f, 1.0f, 1.0f};
            env_.ambientColor = {0.22f, 0.30f, 0.48f, 1.0f};
            env_.skyTopColor = {0.04f, 0.08f, 0.18f, 1.0f};
            env_.skyHorizonColor = {0.18f, 0.26f, 0.42f, 1.0f};
            env_.fogColor = {0.18f, 0.26f, 0.38f, 1.0f};
            env_.waterColor = {0.18f, 0.40f, 0.64f, 0.78f};
            env_.fogDensity = 0.014f; env_.sunIntensity = 0.75f; env_.ambientIntensity = 0.40f;
            env_.previewTimeOfDay = 22.0f; env_.previewWeather = 2;
            env_.tileset = 2; env_.cliffType = 1;
            break;
        case 3: // 熔火裂谷
            env_.waterLevel = -0.15f; env_.enableWater = true;
            env_.sunDirection = {0.25f, 0.72f, -0.50f};
            env_.sunColor = {1.0f, 0.45f, 0.16f, 1.0f};
            env_.ambientColor = {0.42f, 0.16f, 0.10f, 1.0f};
            env_.skyTopColor = {0.14f, 0.04f, 0.03f, 1.0f};
            env_.skyHorizonColor = {0.48f, 0.15f, 0.06f, 1.0f};
            env_.fogColor = {0.32f, 0.10f, 0.06f, 1.0f};
            env_.waterColor = {0.95f, 0.32f, 0.06f, 0.85f};
            env_.fogDensity = 0.015f; env_.sunIntensity = 1.10f; env_.ambientIntensity = 0.48f;
            env_.previewTimeOfDay = 14.0f; env_.previewWeather = 0;
            env_.tileset = 3; env_.cliffType = 2;
            break;
        default: // 迷雾雨林
            env_.waterLevel = -0.10f; env_.enableWater = true;
            env_.sunDirection = {0.35f, 0.68f, 0.40f};
            env_.sunColor = {0.76f, 0.86f, 0.82f, 1.0f};
            env_.ambientColor = {0.26f, 0.36f, 0.34f, 1.0f};
            env_.skyTopColor = {0.12f, 0.20f, 0.22f, 1.0f};
            env_.skyHorizonColor = {0.34f, 0.44f, 0.42f, 1.0f};
            env_.fogColor = {0.28f, 0.38f, 0.36f, 1.0f};
            env_.waterColor = {0.12f, 0.38f, 0.36f, 0.76f};
            env_.fogDensity = 0.022f; env_.sunIntensity = 0.80f; env_.ambientIntensity = 0.42f;
            env_.previewTimeOfDay = 8.0f; env_.previewWeather = 1;
            env_.tileset = 1; env_.cliffType = 3;
            break;
    }
}

void TerrainMap::applyTerrainPreset(int presetId) {
    std::fill(cliffs_.begin(), cliffs_.end(), 0);
    std::fill(blocked_.begin(), blocked_.end(), 0);
    float cx = width_ * 0.5f, cy = height_ * 0.5f;
    for (int32_t y = 0; y < height_; ++y) {
        for (int32_t x = 0; x < width_; ++x) {
            float nx = (x - cx) / std::max(1.0f, cx);
            float ny = (y - cy) / std::max(1.0f, cy);
            float r = std::sqrt(nx * nx + ny * ny);
            float h = 0.0f;
            if (presetId == 0) { // 平原缓坡
                h = 0.25f * std::sin(x * 0.18f) * std::cos(y * 0.16f) + std::max(0.0f, (r - 0.72f) * 2.8f);
            } else if (presetId == 1) { // 山地峡谷
                float valley = std::abs(ny);
                h = valley * 3.4f + 0.45f * std::sin(x * 0.32f + y * 0.22f) - 0.3f;
                if (valley > 0.65f) setCliffAt(x, y, 1);
            } else if (presetId == 2) { // 冰雪高原
                h = 2.4f + 1.1f * std::sin(x * 0.22f) * std::cos(y * 0.22f) + (1.0f - std::min(r, 1.0f)) * 0.8f;
            } else if (presetId == 3) { // 熔火裂谷
                float trench = std::abs(nx + ny * 0.35f);
                h = (trench < 0.16f) ? -0.65f : (0.5f + trench * 2.6f + 0.35f * std::cos(x * 0.4f));
            } else { // 湖心岛屿
                h = (r < 0.48f) ? (1.6f * (1.0f - r / 0.48f)) : ((r < 0.76f) ? -0.75f : 1.1f * (r - 0.76f) / 0.24f);
            }
            setHeightAtTile(x, y, h);
        }
    }
    applyEnvironmentPreset(presetId);
    autoSplatByHeightAndSlope();
    rebuildWalkabilityFromCliffs();
}

void TerrainMap::applyCliffBrush(float wx, float wy, float radius, uint8_t cliffLevel) {
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            if (brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy) <= radius) {
                setCliffAt(x, y, cliffLevel);
            }
        }
    }
    rebuildWalkabilityFromCliffs();
}

void TerrainMap::applyCliffDeltaBrush(float wx, float wy, float radius, int32_t delta) {
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            if (brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy) <= radius) {
                int32_t next = std::clamp(static_cast<int32_t>(cliffAt(x, y)) + delta, 0, 4);
                setCliffAt(x, y, static_cast<uint8_t>(next));
            }
        }
    }
    rebuildWalkabilityFromCliffs();
}

void TerrainMap::applyBorderWall(int32_t marginTiles, uint8_t cliffLevel, bool blockPath) {
    marginTiles = std::clamp(marginTiles, 1, std::max(1, std::min(width_, height_) / 4));
    for (int32_t y = 0; y < height_; ++y) {
        for (int32_t x = 0; x < width_; ++x) {
            if (x < marginTiles || y < marginTiles || x >= width_ - marginTiles || y >= height_ - marginTiles) {
                setCliffAt(x, y, cliffLevel);
                if (blockPath) setBlocked(x, y, true);
                setSplatAt(x, y, {25, 25, 205, 0});
            }
        }
    }
    rebuildWalkabilityFromCliffs();
}

void TerrainMap::applySplatBrush(float wx, float wy, float radius, int layerIndex, float strength) {
    layerIndex = std::clamp(layerIndex, 0, 7);
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            float dist = brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy);
            if (dist <= radius) {
                float w = std::clamp((1.0f - dist / std::max(radius, 0.01f)) * strength, 0.0f, 1.0f);
                auto& s = splats_[static_cast<std::size_t>(y * width_ + x)];
                std::array<float, 8> f{};
                float sum = 0.0f;
                for (int i = 0; i < 8; ++i) {
                    f[i] = static_cast<float>(s[i]) / 255.0f;
                    f[i] = (i == layerIndex) ? (f[i] + w * (1.0f - f[i])) : (f[i] * (1.0f - w));
                    sum += f[i];
                }
                if (sum > 1e-4f) {
                    for (int i = 0; i < 8; ++i) {
                        s[i] = static_cast<uint8_t>(std::clamp(f[i] / sum * 255.0f, 0.0f, 255.0f));
                    }
                }
            }
        }
    }
}

void TerrainMap::applyBlockBrush(float wx, float wy, float radius, bool blocked) {
    int32_t minX = std::max(0, static_cast<int32_t>(std::floor(wx - radius)));
    int32_t maxX = std::min(width_ - 1, static_cast<int32_t>(std::ceil(wx + radius)));
    int32_t minY = std::max(0, static_cast<int32_t>(std::floor(wy - radius)));
    int32_t maxY = std::min(height_ - 1, static_cast<int32_t>(std::ceil(wy + radius)));
    for (int32_t y = minY; y <= maxY; ++y) {
        for (int32_t x = minX; x <= maxX; ++x) {
            if (brushShapeDistance(brushShape_, x + 0.5f, y + 0.5f, wx, wy) <= radius) {
                setBlocked(x, y, blocked);
            }
        }
    }
}

const RegionDef* TerrainMap::findRegion(std::string_view id) const {
    for (const auto& r : regions_) {
        if (r.id == id) return &r;
    }
    return nullptr;
}

// Deterministic 8-directional A* Pathfinder with dynamic obstacles, slope cost & LOS smoothing
bool TerrainMap::isTileWalkableEx(int32_t tx, int32_t ty, const std::vector<uint8_t>* dynamicBlocked,
                                  MovementType moveType) const noexcept {
    if (!inBounds(tx, ty)) return false;
    const std::size_t idx = static_cast<std::size_t>(ty * width_ + tx);
    const uint8_t pathFlags = pathingAt(tx, ty);

    if (moveType == MovementType::Air) {
        // Flying units traverse AirOnly corridors, water, cliffs, doodads, and ground obstacles;
        // only explicit hard map-boundary Blocked tiles (without AirOnly) stop them.
        return blocked_[idx] == 0 || (pathFlags & PathingFlags::AirOnly) != 0;
    }

    if (moveType == MovementType::Amphibious) {
        if (blocked_[idx] != 0) return false;
        if (dynamicBlocked && idx < dynamicBlocked->size() && (*dynamicBlocked)[idx] != 0) return false;
        if (pathFlags & PathingFlags::AirOnly) return false;
        if (cliffBlocked_[idx] != 0) {
            const bool isDeepWater = env_.enableWater && heights_[idx] < env_.waterLevel - 0.22f;
            if (!isDeepWater) return false;
            const uint8_t c = cliffAt(tx, ty);
            const int dx[4] = {1, -1, 0, 0};
            const int dy[4] = {0, 0, 1, -1};
            for (int k = 0; k < 4; ++k) {
                if (inBounds(tx + dx[k], ty + dy[k]) && c > cliffAt(tx + dx[k], ty + dy[k])) return false;
            }
        }
        return true;
    }

    if (!isWalkable(tx, ty)) return false;
    if (dynamicBlocked && idx < dynamicBlocked->size() && (*dynamicBlocked)[idx] != 0) return false;
    if (env_.enableWater && heights_[idx] < env_.waterLevel - 0.35f) return false;
    // Air-only tiles are closed to every ground/amphibious mover.
    if (pathFlags & PathingFlags::AirOnly) return false;
    // Water-only pathing tiles are closed to ground movers
    if ((pathFlags & (PathingFlags::Ground | PathingFlags::Water)) == PathingFlags::Water) return false;
    // Local water bodies with deep-water ground blocking enabled also stop ground movers.
    const float cx = (static_cast<float>(tx) + 0.5f) * tileSize_;
    const float cy = (static_cast<float>(ty) + 0.5f) * tileSize_;
    for (const auto& wb : waterBodies_) {
        if (!wb.enabled || !wb.blocksGroundWhenDeep || !wb.bounds.contains({cx, cy})) continue;
        if (wb.surfaceLevel - sampleHeight(cx, cy) > 0.35f) return false;
    }
    return true;
}

bool TerrainMap::isWorldWalkableEx(float wx, float wy, const std::vector<uint8_t>* dynamicBlocked,
                                   MovementType moveType) const noexcept {
    const int32_t tx = static_cast<int32_t>(std::floor(wx / tileSize_));
    const int32_t ty = static_cast<int32_t>(std::floor(wy / tileSize_));
    return isTileWalkableEx(tx, ty, dynamicBlocked, moveType);
}

bool TerrainMap::hasLineOfSight(Vec2 a, Vec2 b, const std::vector<uint8_t>* dynamicBlocked,
                                MovementType moveType,
                                float endpointDynamicExemptRadius) const noexcept {
    Vec2 diff = b - a;
    float dist = diff.length();
    if (dist < 1e-4f) return true;
    const int steps = std::max(2, static_cast<int>(std::ceil(dist / (tileSize_ * 0.35f))));
    int32_t startTx = static_cast<int32_t>(std::floor(a.x / tileSize_));
    int32_t startTy = static_cast<int32_t>(std::floor(a.y / tileSize_));
    if (!inBounds(startTx, startTy)) return false;
    uint8_t prevCliff = cliffAt(startTx, startTy);
    const bool hasExempt = (dynamicBlocked != nullptr && endpointDynamicExemptRadius > 0.0f);
    const float exemptR2 = endpointDynamicExemptRadius * endpointDynamicExemptRadius;
    for (int i = 1; i <= steps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(steps);
        Vec2 p = a + diff * t;
        int32_t tx = static_cast<int32_t>(std::floor(p.x / tileSize_));
        int32_t ty = static_cast<int32_t>(std::floor(p.y / tileSize_));
        // A sample outside the map is not walkable: clamping would report a false clear line.
        if (!inBounds(tx, ty)) return false;
        const std::vector<uint8_t>* cellDyn = dynamicBlocked;
        if (hasExempt) {
            const Vec2 tc{(static_cast<float>(tx) + 0.5f) * tileSize_, (static_cast<float>(ty) + 0.5f) * tileSize_};
            if (Vec2::distanceSq(tc, a) <= exemptR2 || Vec2::distanceSq(tc, b) <= exemptR2) {
                cellDyn = nullptr;
            }
        }
        if (!isTileWalkableEx(tx, ty, cellDyn, moveType)) return false;
        if (moveType != MovementType::Air) {
            uint8_t c = cliffAt(tx, ty);
            if (std::abs(static_cast<int>(c) - static_cast<int>(prevCliff)) > 0) return false;
            prevCliff = c;
        }
    }
    return true;
}

Vec2 TerrainMap::findNearestWalkable(Vec2 worldPos, int32_t maxSearchRadius,
                                     const std::vector<uint8_t>* dynamicBlocked,
                                     MovementType moveType) const noexcept {
    int32_t cx = std::clamp(static_cast<int32_t>(std::floor(worldPos.x / tileSize_)), 0, width_ - 1);
    int32_t cy = std::clamp(static_cast<int32_t>(std::floor(worldPos.y / tileSize_)), 0, height_ - 1);
    if (isTileWalkableEx(cx, cy, dynamicBlocked, moveType)) return worldPos;

    float bestD2 = 1e18f;
    Vec2 best = worldPos;
    bool found = false;
    for (int32_t r = 1; r <= maxSearchRadius; ++r) {
        for (int32_t dy = -r; dy <= r; ++dy) {
            for (int32_t dx = -r; dx <= r; ++dx) {
                if (std::abs(dx) != r && std::abs(dy) != r) continue;
                int32_t nx = cx + dx, ny = cy + dy;
                if (!inBounds(nx, ny) || !isTileWalkableEx(nx, ny, dynamicBlocked, moveType)) continue;
                Vec2 cand{(nx + 0.5f) * tileSize_, (ny + 0.5f) * tileSize_};
                float d2 = Vec2::distanceSq(cand, worldPos);
                if (d2 < bestD2) {
                    bestD2 = d2;
                    best = cand;
                    found = true;
                }
            }
        }
        if (found) return best;
    }
    return worldPos;
}

std::vector<Vec2> TerrainMap::findPath(Vec2 startWorld, Vec2 goalWorld) const {
    return findPathEx(startWorld, goalWorld, nullptr, true, MovementType::Ground);
}

std::vector<Vec2> TerrainMap::findPathEx(Vec2 startWorld, Vec2 goalWorld,
                                         const std::vector<uint8_t>* dynamicBlocked,
                                         bool smooth,
                                         MovementType moveType) const {
    Vec2 snappedGoal = findNearestWalkable(goalWorld, 6, dynamicBlocked, moveType);
    // If no walkable tile was found nearby, do not path into an unwalkable destination:
    // returning empty lets the caller fall back to flow-field steering / idle instead of
    // pushing the unit into a wall forever.
    if (!isWorldWalkableEx(snappedGoal.x, snappedGoal.y, dynamicBlocked, moveType)) return {};
    Vec2 effectiveStart = startWorld;
    bool startWasEscaped = false;
    int32_t sx = std::clamp(static_cast<int32_t>(std::floor(effectiveStart.x / tileSize_)), 0, width_ - 1);
    int32_t sy = std::clamp(static_cast<int32_t>(std::floor(effectiveStart.y / tileSize_)), 0, height_ - 1);
    if (!isTileWalkableEx(sx, sy, dynamicBlocked, moveType)) {
        Vec2 escaped = findNearestWalkable(startWorld, 5, dynamicBlocked, moveType);
        if (!isWorldWalkableEx(escaped.x, escaped.y, dynamicBlocked, moveType)) {
            escaped = findNearestWalkable(startWorld, 5, nullptr, moveType);
        }
        if (isWorldWalkableEx(escaped.x, escaped.y, nullptr, moveType)) {
            effectiveStart = escaped;
            startWasEscaped = true;
            sx = std::clamp(static_cast<int32_t>(std::floor(effectiveStart.x / tileSize_)), 0, width_ - 1);
            sy = std::clamp(static_cast<int32_t>(std::floor(effectiveStart.y / tileSize_)), 0, height_ - 1);
        }
    }
    int32_t gx = std::clamp(static_cast<int32_t>(std::floor(snappedGoal.x / tileSize_)), 0, width_ - 1);
    int32_t gy = std::clamp(static_cast<int32_t>(std::floor(snappedGoal.y / tileSize_)), 0, height_ - 1);

    if (sx == gx && sy == gy) return {snappedGoal};

    // Agent-clearance line test: a unit is a disc (radius ~0.45-0.55), not a point. Keep smoothed rails
    // at least 0.55m clear of wall/doodad edges so CollisionSystem never wedges a hero on a corner.
    const float clearance = (moveType == MovementType::Air) ? 0.0f : std::min(0.55f, tileSize_ * 0.55f);
    auto clearLine = [&](Vec2 a, Vec2 b) -> bool {
        if (!hasLineOfSight(a, b, dynamicBlocked, moveType)) return false;
        if (clearance <= 0.0f) return true;
        const Vec2 d = b - a;
        const float len = d.length();
        if (len < 1e-4f) return true;
        const Vec2 n{-d.y / len * clearance, d.x / len * clearance};
        return hasLineOfSight(a + n, b + n, dynamicBlocked, moveType) &&
               hasLineOfSight(a - n, b - n, dynamicBlocked, moveType);
    };

    // Fast path: clear line of sight straight to goal!
    if (smooth && clearLine(effectiveStart, snappedGoal)) {
        if (startWasEscaped && Vec2::distanceSq(effectiveStart, snappedGoal) > 0.09f) {
            return {effectiveStart, snappedGoal};
        }
        return {snappedGoal};
    }

    const int32_t total = width_ * height_;
    auto idxOf = [&](int32_t x, int32_t y) { return y * width_ + x; };

    struct Node {
        int32_t f;
        int32_t idx;
        bool operator>(const Node& o) const noexcept {
            return f > o.f || (f == o.f && idx > o.idx);
        }
    };

    // Reusable stamp-indexed scratch avoids 4.7MB per-call heap churn on 720x720+ maps
    struct AStarScratch {
        std::vector<int32_t> gCost;
        std::vector<int32_t> parent;
        std::vector<uint32_t> gStamp;
        std::vector<uint32_t> closedStamp;
        std::vector<Node> openHeap;
        std::vector<Vec2> rawPath;
        uint32_t gen = 1;
    };
    thread_local AStarScratch scratch;
    if (scratch.gCost.size() < static_cast<std::size_t>(total)) {
        scratch.gCost.resize(static_cast<std::size_t>(total), 0);
        scratch.parent.resize(static_cast<std::size_t>(total), -1);
        scratch.gStamp.resize(static_cast<std::size_t>(total), 0);
        scratch.closedStamp.resize(static_cast<std::size_t>(total), 0);
    }
    ++scratch.gen;
    if (scratch.gen == 0) {
        std::fill(scratch.gStamp.begin(), scratch.gStamp.end(), 0);
        std::fill(scratch.closedStamp.begin(), scratch.closedStamp.end(), 0);
        scratch.gen = 1;
    }
    const uint32_t gen = scratch.gen;

    auto heuristic = [&](int32_t x, int32_t y) -> int32_t {
        int32_t dx = std::abs(x - gx);
        int32_t dy = std::abs(y - gy);
        int32_t mn = std::min(dx, dy);
        int32_t mx = std::max(dx, dy);
        return mn * 14 + (mx - mn) * 10;
    };

    auto& openHeap = scratch.openHeap;
    openHeap.clear();
    int32_t startIdx = idxOf(sx, sy);
    int32_t goalIdx = idxOf(gx, gy);
    scratch.gCost[static_cast<std::size_t>(startIdx)] = 0;
    scratch.parent[static_cast<std::size_t>(startIdx)] = -1;
    scratch.gStamp[static_cast<std::size_t>(startIdx)] = gen;
    openHeap.push_back({heuristic(sx, sy), startIdx});

    static constexpr int32_t kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
    static constexpr int32_t kDy[8] = {0, 0, 1, -1, 1, -1, 1, -1};
    static constexpr int32_t kStep[8] = {10, 10, 10, 10, 14, 14, 14, 14};
    // Dungeon-scale maps (<= 256x256) search the whole map: a capped search returns the tile "closest to the
    // goal" (a wall-hugging local minimum), which is exactly why units walked straight at walls instead of
    // routing around them through other rooms. Huge open worlds keep the bounded cap.
    const int32_t kMaxExpanded = (total <= 65536) ? total : 16384;

    int32_t bestIdx = startIdx;
    int32_t bestH = heuristic(sx, sy);
    int32_t expanded = 0;

    while (!openHeap.empty()) {
        std::pop_heap(openHeap.begin(), openHeap.end(), std::greater<Node>{});
        auto cur = openHeap.back();
        openHeap.pop_back();
        if (scratch.closedStamp[static_cast<std::size_t>(cur.idx)] == gen) continue;
        scratch.closedStamp[static_cast<std::size_t>(cur.idx)] = gen;

        if (cur.idx == goalIdx) {
            bestIdx = goalIdx;
            break;
        }
        if (++expanded >= kMaxExpanded) break;

        int32_t cx = cur.idx % width_;
        int32_t cy = cur.idx / width_;
        int32_t ch = heuristic(cx, cy);
        if (ch < bestH) {
            bestH = ch;
            bestIdx = cur.idx;
        }
        float curH = heights_[static_cast<std::size_t>(cur.idx)];
        int32_t curG = scratch.gCost[static_cast<std::size_t>(cur.idx)];

        const uint8_t curCliff = cliffAt(cx, cy);
        for (int d = 0; d < 8; ++d) {
            int32_t nx = cx + kDx[d];
            int32_t ny = cy + kDy[d];
            if (!inBounds(nx, ny)) continue;
            bool isGoalTile = (nx == gx && ny == gy);
            if (moveType != MovementType::Air && cliffAt(nx, ny) != curCliff) continue;
            if (!isTileWalkableEx(nx, ny, dynamicBlocked, moveType) && !isGoalTile) continue;
            // Prevent diagonal corner cutting (and never diagonally squeeze across cliff ledges)
            if (d >= 4) {
                if (!isTileWalkableEx(cx + kDx[d], cy, dynamicBlocked, moveType) ||
                    !isTileWalkableEx(cx, cy + kDy[d], dynamicBlocked, moveType)) continue;
                if (moveType != MovementType::Air &&
                    (cliffAt(cx + kDx[d], cy) != curCliff || cliffAt(cx, cy + kDy[d]) != curCliff)) continue;
            }

            int32_t nIdx = idxOf(nx, ny);
            const std::size_t uIdx = static_cast<std::size_t>(nIdx);
            if (scratch.closedStamp[uIdx] == gen) continue;
            // Deterministic slope penalty (gentle preference for flat roads/passes)
            int32_t slopePenalty = static_cast<int32_t>(std::abs(heights_[uIdx] - curH) * 6.0f);
            int32_t tentativeG = curG + kStep[d] + slopePenalty;
            if (scratch.gStamp[uIdx] != gen || tentativeG < scratch.gCost[uIdx]) {
                scratch.gStamp[uIdx] = gen;
                scratch.gCost[uIdx] = tentativeG;
                scratch.parent[uIdx] = cur.idx;
                openHeap.push_back({tentativeG + heuristic(nx, ny), nIdx});
                std::push_heap(openHeap.begin(), openHeap.end(), std::greater<Node>{});
            }
        }
    }

    // If A* completely exhausted the reachable connected component without reaching goalIdx,
    // the goal is strictly unreachable (walled off): return empty instead of walking face-first into a wall.
    if (bestIdx != goalIdx && openHeap.empty()) {
        return {};
    }

    auto& rawPath = scratch.rawPath;
    rawPath.clear();
    int32_t cur = bestIdx;
    while (cur != -1 && cur != startIdx) {
        int32_t cx = cur % width_;
        int32_t cy = cur / width_;
        rawPath.push_back({(cx + 0.5f) * tileSize_, (cy + 0.5f) * tileSize_});
        cur = scratch.parent[static_cast<std::size_t>(cur)];
    }
    std::reverse(rawPath.begin(), rawPath.end());
    if (bestIdx == goalIdx) {
        if (!rawPath.empty()) rawPath.back() = snappedGoal;
        else rawPath.push_back(snappedGoal);
    } else if (rawPath.empty()) {
        return {}; // Search failed (goal walled off / expansion cap): no path beats a straight line.
    }

    if (!smooth || rawPath.size() <= 2) {
        std::vector<Vec2> outPath;
        outPath.reserve(rawPath.size() + (startWasEscaped ? 1 : 0));
        if (startWasEscaped && (rawPath.empty() || Vec2::distanceSq(effectiveStart, rawPath.front()) > 0.09f)) {
            outPath.push_back(effectiveStart);
        }
        outPath.insert(outPath.end(), rawPath.begin(), rawPath.end());
        return outPath;
    }

    // Bounded-work Line-of-Sight string-pulling smoothing:
    // Forward exponential galloping + binary search achieves O(log L) on straight corridors and
    // O(1) LoS checks per waypoint in winding corridors, eliminating O(L^3) tail scans.
    std::vector<Vec2> smoothed;
    const std::size_t nPath = rawPath.size();
    smoothed.reserve(std::min<std::size_t>(nPath + 1, 32));
    if (startWasEscaped && Vec2::distanceSq(effectiveStart, rawPath.front()) > 0.09f) {
        smoothed.push_back(effectiveStart);
    }
    Vec2 anchor = effectiveStart;
    std::size_t i = 0;
    while (i < nPath) {
        std::size_t furthest = i;
        if (nPath - 1 > i && clearLine(anchor, rawPath[nPath - 1])) {
            furthest = nPath - 1;
        } else {
            std::size_t step = 1;
            std::size_t lastOk = i;
            std::size_t firstFail = nPath;
            while (i + step < nPath) {
                const std::size_t probe = i + step;
                if (clearLine(anchor, rawPath[probe])) {
                    lastOk = probe;
                    step <<= 1;
                } else {
                    firstFail = probe;
                    break;
                }
            }
            if (firstFail > lastOk + 1) {
                std::size_t lo = lastOk + 1;
                std::size_t hi = std::min(firstFail, nPath) - 1;
                while (lo <= hi) {
                    const std::size_t mid = lo + (hi - lo) / 2;
                    if (clearLine(anchor, rawPath[mid])) {
                        lastOk = mid;
                        lo = mid + 1;
                    } else {
                        if (mid == 0) break;
                        hi = mid - 1;
                    }
                }
            }
            furthest = lastOk;
        }
        smoothed.push_back(rawPath[furthest]);
        anchor = rawPath[furthest];
        i = furthest + 1;
    }
    return smoothed;
}

FlowField TerrainMap::buildFlowField(Vec2 goalWorld, const std::vector<uint8_t>* dynamicBlocked,
                                     MovementType moveType) const {
    FlowField ff;
    ff.width = width_;
    ff.height = height_;
    const std::size_t total = static_cast<std::size_t>(width_ * height_);
    ff.dirs.assign(total, {0.0f, 0.0f});
    if (total == 0) return ff;

    int32_t gx = std::clamp(static_cast<int32_t>(std::floor(goalWorld.x / tileSize_)), 0, width_ - 1);
    int32_t gy = std::clamp(static_cast<int32_t>(std::floor(goalWorld.y / tileSize_)), 0, height_ - 1);

    struct FlowScratch {
        std::vector<int32_t> dist;
        std::vector<uint32_t> stamp;
        std::vector<int32_t> queue;
        uint32_t gen = 1;
    };
    thread_local FlowScratch sc;
    if (sc.dist.size() < total) {
        sc.dist.resize(total, 0);
        sc.stamp.resize(total, 0);
    }
    if (++sc.gen == 0) {
        std::fill(sc.stamp.begin(), sc.stamp.end(), 0);
        sc.gen = 1;
    }
    const uint32_t gen = sc.gen;
    sc.queue.clear();

    const int32_t gIdx = gy * width_ + gx;
    sc.dist[static_cast<std::size_t>(gIdx)] = 0;
    sc.stamp[static_cast<std::size_t>(gIdx)] = gen;
    sc.queue.push_back(gIdx);

    static constexpr int32_t kDx[4] = {1, -1, 0, 0};
    static constexpr int32_t kDy[4] = {0, 0, 1, -1};

    int32_t minRx = gx, maxRx = gx, minRy = gy, maxRy = gy;
    std::size_t qHead = 0;
    while (qHead < sc.queue.size()) {
        const int32_t cur = sc.queue[qHead++];
        const int32_t cx = cur % width_, cy = cur / width_;
        const int32_t cd = sc.dist[static_cast<std::size_t>(cur)];
        for (int k = 0; k < 4; ++k) {
            const int32_t nx = cx + kDx[k], ny = cy + kDy[k];
            if (!inBounds(nx, ny) || !isTileWalkableEx(nx, ny, dynamicBlocked, moveType)) continue;
            const int32_t ni = ny * width_ + nx;
            const std::size_t uNi = static_cast<std::size_t>(ni);
            if (sc.stamp[uNi] != gen || sc.dist[uNi] > cd + 1) {
                sc.stamp[uNi] = gen;
                sc.dist[uNi] = cd + 1;
                sc.queue.push_back(ni);
                if (nx < minRx) minRx = nx;
                if (nx > maxRx) maxRx = nx;
                if (ny < minRy) minRy = ny;
                if (ny > maxRy) maxRy = ny;
            }
        }
    }

    static constexpr float kInvSqrt2 = 0.70710678f;
    const int32_t y0 = std::max(0, minRy - 1);
    const int32_t y1 = std::min(height_ - 1, maxRy + 1);
    const int32_t x0 = std::max(0, minRx - 1);
    const int32_t x1 = std::min(width_ - 1, maxRx + 1);
    for (int32_t y = y0; y <= y1; ++y) {
        const int32_t rowBase = y * width_;
        for (int32_t x = x0; x <= x1; ++x) {
            const std::size_t idx = static_cast<std::size_t>(rowBase + x);
            int32_t bestD = (sc.stamp[idx] == gen) ? sc.dist[idx] : std::numeric_limits<int32_t>::max();
            Vec2 dir{0.0f, 0.0f};
            for (int dy = -1; dy <= 1; ++dy) {
                const int32_t ny = y + dy;
                if (ny < 0 || ny >= height_) continue;
                const int32_t nRow = ny * width_;
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int32_t nx = x + dx;
                    if (nx < 0 || nx >= width_) continue;
                    // Prevent diagonal corner cutting through blocked tiles.
                    if (dx != 0 && dy != 0 &&
                        (!isTileWalkableEx(x + dx, y, dynamicBlocked, moveType) ||
                         !isTileWalkableEx(x, y + dy, dynamicBlocked, moveType))) continue;
                    const std::size_t nIdx = static_cast<std::size_t>(nRow + nx);
                    if (sc.stamp[nIdx] != gen) continue;
                    const int32_t nd = sc.dist[nIdx];
                    if (nd < bestD) {
                        bestD = nd;
                        const float inv = (dx != 0 && dy != 0) ? kInvSqrt2 : 1.0f;
                        dir = Vec2{static_cast<float>(dx) * inv, static_cast<float>(dy) * inv};
                    }
                }
            }
            ff.dirs[idx] = dir;
        }
    }
    return ff;
}

std::vector<uint8_t> TerrainMap::serializeBinary() const {
    BinaryWriter w;
    w.write<uint32_t>(kBinaryMagic);
    w.write<uint32_t>(kBinaryVersion);
    w.write<int32_t>(width_);
    w.write<int32_t>(height_);
    w.write<float>(tileSize_);
    if (!heights_.empty()) {
        w.writeBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(heights_.data()),
                                              heights_.size() * sizeof(float)));
    }
    w.writeBytes(cliffs_);
    w.writeBytes(blocked_);
    if (!splats_.empty()) {
        w.writeBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(splats_.data()),
                                              splats_.size() * sizeof(std::array<uint8_t, 8>)));
    }
    w.writeBytes(pathing_);
    w.writeBytes(blight_);

    w.write<uint32_t>(static_cast<uint32_t>(regions_.size()));
    for (const auto& r : regions_) {
        w.writeString(r.id);
        w.writeString(r.name);
        w.write(r.bounds);
        w.write(r.color);
        w.write(r.weather);
        w.writeString(r.ambientSound);
        w.write(r.reverb);
        w.write(r.reverbWet);
        w.write(r.reverbDecay);
    }
    w.write<uint32_t>(static_cast<uint32_t>(unitPlacements_.size()));
    for (const auto& u : unitPlacements_) {
        w.writeString(u.protoId);
        w.write(u.owner);
        w.write(u.x);
        w.write(u.y);
        w.write(u.facing);
        w.write(u.startLevel);
        w.writeString(u.startItemsCsv);
        w.writeString(u.overrideLootTable);
        w.write(u.respawnSec);
        w.writeString(u.dialogueId);
        w.writeString(u.questGiverId);
        w.write<uint32_t>(static_cast<uint32_t>(u.patrolWaypoints.size()));
        for (const auto& wp : u.patrolWaypoints) w.write(wp);
        w.write(u.scale);
        w.writeString(u.skinModelKind);
        w.writeString(u.teamColorHex);
        w.write(u.collisionRadius);
        w.write(u.pitch);
        w.write(u.roll);
        w.writeString(u.aiScript);
    }
    w.write<uint32_t>(static_cast<uint32_t>(doodads_.size()));
    for (const auto& d : doodads_) {
        w.writeString(d.kind);
        w.write(d.x);
        w.write(d.y);
        w.write(d.scale);
        w.write(d.yaw);
        uint8_t flags = static_cast<uint8_t>((d.blocksPath ? 1 : 0) | (d.walkableTop ? 2 : 0) | (d.castsShadow ? 4 : 0));
        w.write(flags);
        w.write(d.collisionRadius);
        w.write(d.pitch);
        w.write(d.roll);
    }
    w.write<uint32_t>(static_cast<uint32_t>(cameraPresets_.size()));
    for (const auto& c : cameraPresets_) {
        w.writeString(c.id);
        w.writeString(c.name);
        w.write(c.target);
        w.write(c.distance);
        w.write(c.yaw);
        w.write(c.pitch);
        w.write(c.fovDeg);
        // v11: transition/hotkey were JSON-only before; roll and clip planes are new.
        w.write(c.transitionSec);
        w.write(c.hotkeySlot);
        w.write(c.rollDeg);
        w.write(c.nearZ);
        w.write(c.farZ);
    }
    w.write(env_.waterLevel);
    w.write<uint8_t>(env_.enableWater ? 1u : 0u);
    w.write(env_.sunDirection);
    w.write(env_.skyTopColor);
    w.write(env_.skyHorizonColor);
    w.write(env_.fogColor);
    w.write(env_.fogDensity);
    w.write(env_.sunColor);
    w.write(env_.ambientColor);
    w.write(env_.waterColor);
    w.write(env_.sunIntensity);
    w.write(env_.ambientIntensity);
    w.write(env_.previewTimeOfDay);
    w.write(env_.previewWeather);
    w.write(env_.tileset);
    w.write(env_.cliffType);
    w.write(env_.terrainRoughness);
    w.write(env_.terrainNormalStrength);
    // v17: per-tileset custom terrain material pack names.
    for (const auto& set : env_.tilesetTextureSets) w.writeString(set);
    // v19: placed ground items.
    w.write<uint32_t>(static_cast<uint32_t>(items_.size()));
    for (const auto& it : items_) {
        w.writeString(it.protoId);
        w.write(it.x);
        w.write(it.y);
    }
    // v20: appended strictly at the end so older readers keep exact offsets for v19 fields.
    w.write<uint32_t>(static_cast<uint32_t>(unitPlacements_.size()));
    for (const auto& u : unitPlacements_) w.writeString(u.instanceTag);
    w.write<uint32_t>(static_cast<uint32_t>(items_.size()));
    for (const auto& it : items_) w.writeString(it.instanceTag);
    w.write<uint32_t>(static_cast<uint32_t>(doodads_.size()));
    for (const auto& d : doodads_) {
        w.writeString(d.colorHex);
        w.write(d.heightOffset);
        w.write<uint8_t>(d.alignToSlope ? 1u : 0u);
        w.writeString(d.protoId);
    }
    w.write<uint32_t>(static_cast<uint32_t>(waterBodies_.size()));
    for (const auto& wb : waterBodies_) {
        w.writeString(wb.id);
        w.write(wb.bounds);
        w.write(wb.surfaceLevel);
        w.write(wb.color);
        w.write<uint8_t>(wb.kind);
        w.write(wb.flowSpeed);
        w.write<uint8_t>(wb.enabled ? 1u : 0u);
        w.write<uint8_t>(wb.blocksGroundWhenDeep ? 1u : 0u);
    }
    w.write<uint32_t>(static_cast<uint32_t>(pointLights_.size()));
    for (const auto& pl : pointLights_) {
        w.writeString(pl.id);
        w.write(pl.pos);
        w.write(pl.heightOffset);
        w.write(pl.color);
        w.write(pl.radius);
        w.write(pl.intensity);
        w.write<uint8_t>(pl.enabled ? 1u : 0u);
        w.write<uint8_t>(pl.castsShadow ? 1u : 0u);
        w.write(pl.flicker);
    }
    w.write<uint32_t>(static_cast<uint32_t>(ambientEmitters_.size()));
    for (const auto& ae : ambientEmitters_) {
        w.writeString(ae.id);
        w.write(ae.pos);
        w.write(ae.heightOffset);
        w.writeString(ae.clipId);
        w.write(ae.radius);
        w.write(ae.volume);
        w.write(ae.pitch);
        w.write<uint8_t>(ae.loop ? 1u : 0u);
        w.write<uint8_t>(ae.enabled ? 1u : 0u);
    }
    return w.takeBuffer();
}

bool TerrainMap::deserializeBinary(std::span<const uint8_t> data) {
    BinaryReader r(data);
    uint32_t magic = 0, version = 0;
    int32_t w = 0, h = 0;
    float ts = 1.0f;
    if (!r.read(magic) || magic != kBinaryMagic || !r.read(version) || (version < 1 || version > kBinaryVersion)) return false;
    if (!r.read(w) || !r.read(h) || !r.read(ts)) return false;
    resize(w, h);
    tileSize_ = ts;
    if (!heights_.empty() &&
        !r.readBytes(reinterpret_cast<uint8_t*>(heights_.data()), heights_.size() * sizeof(float))) return false;
    if (!r.readBytes(cliffs_.data(), cliffs_.size())) return false;
    if (!r.readBytes(blocked_.data(), blocked_.size())) return false;
    if (version >= 12) {
        if (!splats_.empty() &&
            !r.readBytes(reinterpret_cast<uint8_t*>(splats_.data()), splats_.size() * sizeof(std::array<uint8_t, 8>))) return false;
    } else {
        for (auto& s : splats_) {
            std::array<uint8_t, 4> legacy{};
            if (!r.read(legacy)) return false;
            s = {legacy[0], legacy[1], legacy[2], legacy[3], 0, 0, 0, 0};
        }
    }
    if (version >= 6) {
        if (!r.readBytes(pathing_.data(), pathing_.size())) return false;
    } else {
        pathing_.assign(static_cast<std::size_t>(width_ * height_), PathingFlags::Ground);
        for (std::size_t i = 0; i < pathing_.size() && i < blocked_.size(); ++i) {
            if (blocked_[i] != 0) pathing_[i] = PathingFlags::Blocked;
        }
    }
    if (version >= 10) {
        if (!r.readBytes(blight_.data(), blight_.size())) return false;
    }
    rebuildWalkabilityFromCliffs();

    uint32_t regCount = 0;
    if (!r.read(regCount)) return false;
    regions_.clear();
    for (uint32_t i = 0; i < regCount; ++i) {
        RegionDef rd;
        if (!r.readString(rd.id) || !r.readString(rd.name) || !r.read(rd.bounds) || !r.read(rd.color)) return false;
        if (version >= 8) {
            if (!r.read(rd.weather) || !r.readString(rd.ambientSound)) return false;
        }
        if (version >= 13) {
            if (!r.read(rd.reverb)) return false;
        }
        if (version >= 14) {
            if (!r.read(rd.reverbWet) || !r.read(rd.reverbDecay)) return false;
        }
        regions_.push_back(std::move(rd));
    }

    uint32_t unitCount = 0;
    if (!r.read(unitCount)) return false;
    unitPlacements_.clear();
    for (uint32_t i = 0; i < unitCount; ++i) {
        UnitPlacement up;
        if (!r.readString(up.protoId) || !r.read(up.owner) || !r.read(up.x) || !r.read(up.y) || !r.read(up.facing)) return false;
        if (version >= 3) {
            uint32_t wpCount = 0;
            if (!r.read(up.startLevel) || !r.readString(up.startItemsCsv) || !r.readString(up.overrideLootTable) ||
                !r.read(up.respawnSec) || !r.readString(up.dialogueId) || !r.readString(up.questGiverId) ||
                !r.read(wpCount)) return false;
            // A corrupt count must not trigger a multi-GB allocation before the loop fails.
            if (wpCount > r.remaining() / sizeof(Vec2)) return false;
            up.patrolWaypoints.resize(wpCount);
            for (uint32_t w = 0; w < wpCount; ++w) if (!r.read(up.patrolWaypoints[w])) return false;
        }
        if (version >= 5) {
            if (!r.read(up.scale) || !r.readString(up.skinModelKind) || !r.readString(up.teamColorHex) ||
                !r.read(up.collisionRadius)) return false;
        }
        if (version >= 16) {
            if (!r.read(up.pitch) || !r.read(up.roll)) return false;
        }
        if (version >= 18) {
            if (!r.readString(up.aiScript)) return false;
        }
        unitPlacements_.push_back(std::move(up));
    }

    uint32_t doodCount = 0;
    if (!r.read(doodCount)) return false;
    doodads_.clear();
    for (uint32_t i = 0; i < doodCount; ++i) {
        DoodadPlacement dp;
        if (!r.readString(dp.kind) || !r.read(dp.x) || !r.read(dp.y) || !r.read(dp.scale) || !r.read(dp.yaw)) return false;
        if (version >= 9) {
            uint8_t flags = 7;
            if (!r.read(flags) || !r.read(dp.collisionRadius)) return false;
            dp.blocksPath = (flags & 1) != 0;
            dp.walkableTop = (flags & 2) != 0;
            dp.castsShadow = (flags & 4) != 0;
        }
        if (version >= 16) {
            if (!r.read(dp.pitch) || !r.read(dp.roll)) return false;
        }
        doodads_.push_back(std::move(dp));
    }

    cameraPresets_.clear();
    if (version >= 2) {
        uint32_t camCount = 0;
        if (!r.read(camCount)) return false;
        for (uint32_t i = 0; i < camCount; ++i) {
            CameraPreset cp;
            if (!r.readString(cp.id) || !r.readString(cp.name) || !r.read(cp.target) ||
                !r.read(cp.distance) || !r.read(cp.yaw) || !r.read(cp.pitch)) return false;
            if (version >= 7 && !r.read(cp.fovDeg)) return false;
            if (version >= 11) {
                if (!r.read(cp.transitionSec) || !r.read(cp.hotkeySlot) || !r.read(cp.rollDeg) ||
                    !r.read(cp.nearZ) || !r.read(cp.farZ)) return false;
            }
            cameraPresets_.push_back(std::move(cp));
        }
        uint8_t enW = 1;
        if (!r.read(env_.waterLevel) || !r.read(enW) || !r.read(env_.sunDirection) ||
            !r.read(env_.skyTopColor) || !r.read(env_.skyHorizonColor) ||
            !r.read(env_.fogColor) || !r.read(env_.fogDensity)) return false;
        env_.enableWater = (enW != 0);
        if (version >= 4) {
            if (!r.read(env_.sunColor) || !r.read(env_.ambientColor) || !r.read(env_.waterColor) ||
                !r.read(env_.sunIntensity) || !r.read(env_.ambientIntensity) ||
                !r.read(env_.previewTimeOfDay) || !r.read(env_.previewWeather)) return false;
        }
        if (version >= 11) {
            if (!r.read(env_.tileset) || !r.read(env_.cliffType)) return false;
        }
        if (version >= 15) {
            if (!r.read(env_.terrainRoughness) || !r.read(env_.terrainNormalStrength)) return false;
            env_.terrainRoughness = std::clamp(env_.terrainRoughness, 0.0f, 1.0f);
            env_.terrainNormalStrength = std::clamp(env_.terrainNormalStrength, 0.0f, 2.0f);
        }
        if (version >= 17) {
            for (auto& set : env_.tilesetTextureSets) {
                if (!r.readString(set)) return false;
            }
        }
        items_.clear();
        if (version >= 19) {
            uint32_t itemCount = 0;
            if (!r.read(itemCount)) return false;
            if (itemCount > 1000000u || itemCount > r.remaining() / 12u) return false;
            items_.reserve(itemCount);
            for (uint32_t i = 0; i < itemCount; ++i) {
                ItemPlacement ip;
                if (!r.readString(ip.protoId) || !r.read(ip.x) || !r.read(ip.y)) return false;
                items_.push_back(std::move(ip));
            }
        }
    }
    waterBodies_.clear();
    pointLights_.clear();
    ambientEmitters_.clear();
    if (version >= 20 && r.remaining() > 0) {
        constexpr uint32_t kMaxExtraCount = 1000000u;
        uint32_t tagCount = 0;
        if (!r.read(tagCount) || tagCount > kMaxExtraCount || tagCount > r.remaining() / 4u) return false;
        std::vector<std::string> unitTags(tagCount);
        for (uint32_t i = 0; i < tagCount; ++i) if (!r.readString(unitTags[i])) return false;
        for (std::size_t i = 0; i < unitPlacements_.size() && i < unitTags.size(); ++i) {
            unitPlacements_[i].instanceTag = std::move(unitTags[i]);
        }

        if (!r.read(tagCount) || tagCount > kMaxExtraCount || tagCount > r.remaining() / 4u) return false;
        std::vector<std::string> itemTags(tagCount);
        for (uint32_t i = 0; i < tagCount; ++i) if (!r.readString(itemTags[i])) return false;
        for (std::size_t i = 0; i < items_.size() && i < itemTags.size(); ++i) {
            items_[i].instanceTag = std::move(itemTags[i]);
        }

        uint32_t extraDoodCount = 0;
        if (!r.read(extraDoodCount) || extraDoodCount > kMaxExtraCount || extraDoodCount > r.remaining() / 13u) return false;
        std::vector<DoodadPlacement> extraDoods(extraDoodCount);
        for (uint32_t i = 0; i < extraDoodCount; ++i) {
            uint8_t align = 0;
            if (!r.readString(extraDoods[i].colorHex) || !r.read(extraDoods[i].heightOffset) ||
                !r.read(align) || !r.readString(extraDoods[i].protoId)) return false;
            extraDoods[i].alignToSlope = (align != 0);
        }
        for (std::size_t i = 0; i < doodads_.size() && i < extraDoods.size(); ++i) {
            doodads_[i].colorHex = std::move(extraDoods[i].colorHex);
            doodads_[i].heightOffset = extraDoods[i].heightOffset;
            doodads_[i].alignToSlope = extraDoods[i].alignToSlope;
            doodads_[i].protoId = std::move(extraDoods[i].protoId);
        }

        uint32_t wbCount = 0;
        if (!r.read(wbCount) || wbCount > kMaxExtraCount || wbCount > r.remaining() / 45u) return false;
        waterBodies_.reserve(wbCount);
        for (uint32_t i = 0; i < wbCount; ++i) {
            WaterBodyDef wb;
            uint8_t en = 1, blocks = 1;
            if (!r.readString(wb.id) || !r.read(wb.bounds) || !r.read(wb.surfaceLevel) ||
                !r.read(wb.color) || !r.read(wb.kind) || !r.read(wb.flowSpeed) ||
                !r.read(en) || !r.read(blocks)) return false;
            wb.enabled = (en != 0);
            wb.blocksGroundWhenDeep = (blocks != 0);
            waterBodies_.push_back(std::move(wb));
        }

        uint32_t plCount = 0;
        if (!r.read(plCount) || plCount > kMaxExtraCount || plCount > r.remaining() / 40u) return false;
        pointLights_.reserve(plCount);
        for (uint32_t i = 0; i < plCount; ++i) {
            PointLightDef pl;
            uint8_t en = 1, shadow = 0;
            if (!r.readString(pl.id) || !r.read(pl.pos) || !r.read(pl.heightOffset) ||
                !r.read(pl.color) || !r.read(pl.radius) || !r.read(pl.intensity) ||
                !r.read(en) || !r.read(shadow) || !r.read(pl.flicker)) return false;
            pl.enabled = (en != 0);
            pl.castsShadow = (shadow != 0);
            pointLights_.push_back(std::move(pl));
        }

        uint32_t aeCount = 0;
        if (!r.read(aeCount) || aeCount > kMaxExtraCount || aeCount > r.remaining() / 31u) return false;
        ambientEmitters_.reserve(aeCount);
        for (uint32_t i = 0; i < aeCount; ++i) {
            AmbientEmitterDef ae;
            uint8_t loop = 1, en = 1;
            if (!r.readString(ae.id) || !r.read(ae.pos) || !r.read(ae.heightOffset) ||
                !r.readString(ae.clipId) || !r.read(ae.radius) || !r.read(ae.volume) ||
                !r.read(ae.pitch) || !r.read(loop) || !r.read(en)) return false;
            ae.loop = (loop != 0);
            ae.enabled = (en != 0);
            ambientEmitters_.push_back(std::move(ae));
        }
        rebuildWalkabilityFromCliffs();
    }
    return true;
}

std::string TerrainMap::toJson() const {
    json j;
    j["width"] = width_;
    j["height"] = height_;
    j["tile_size"] = tileSize_;
    const std::size_t n = static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_);
    if (n > 16384) {
        // Large maps (e.g. 720x720): pack tile grids as RLE+Base64 to avoid multi-second 80MB JSON serialization
        BinaryWriter gw;
        if (!heights_.empty()) {
            gw.writeBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(heights_.data()),
                                                   heights_.size() * sizeof(float)));
        }
        gw.writeBytes(cliffs_);
        gw.writeBytes(blocked_);
        gw.writeBytes(pathing_);
        gw.writeBytes(blight_);
        if (!splats_.empty()) {
            gw.writeBytes(std::span<const uint8_t>(reinterpret_cast<const uint8_t*>(splats_.data()),
                                                   splats_.size() * sizeof(std::array<uint8_t, 8>)));
        }
        auto compressed = rleCompressBytes(gw.buffer());
        j["grid_rle_b64"] = base64Encode(compressed);
        j["grid_raw_bytes"] = gw.buffer().size();
    } else {
        j["heights"] = heights_;
        j["cliffs"] = cliffs_;
        j["blocked"] = blocked_;
        j["pathing"] = pathing_;
        j["blight"] = blight_;
        j["splats"] = splats_;
    }

    json regs = json::array();
    for (const auto& r : regions_) {
        regs.push_back({
            {"id", r.id}, {"name", r.name},
            {"min_x", r.bounds.minX}, {"min_y", r.bounds.minY},
            {"max_x", r.bounds.maxX}, {"max_y", r.bounds.maxY},
            {"color", {r.color.r, r.color.g, r.color.b, r.color.a}},
            {"weather", r.weather}, {"ambient_sound", r.ambientSound}, {"reverb", r.reverb},
            {"reverb_wet", r.reverbWet}, {"reverb_decay", r.reverbDecay}
        });
    }
    j["regions"] = std::move(regs);

    json units = json::array();
    for (const auto& u : unitPlacements_) {
        json wps = json::array();
        for (const auto& wp : u.patrolWaypoints) wps.push_back({wp.x, wp.y});
        units.push_back({
            {"proto_id", u.protoId}, {"owner", u.owner}, {"x", u.x}, {"y", u.y}, {"facing", u.facing},
            {"start_level", u.startLevel}, {"start_items", u.startItemsCsv},
            {"override_loot", u.overrideLootTable}, {"respawn_sec", u.respawnSec},
            {"dialogue_id", u.dialogueId}, {"quest_giver_id", u.questGiverId},
            {"scale", u.scale}, {"skin_model_kind", u.skinModelKind},
            {"team_color_hex", u.teamColorHex}, {"collision_radius", u.collisionRadius},
            {"pitch", u.pitch}, {"roll", u.roll},
            {"ai_script", u.aiScript},
            {"instance_tag", u.instanceTag},
            {"patrol_waypoints", std::move(wps)}
        });
    }
    j["units"] = std::move(units);

    json doods = json::array();
    for (const auto& d : doodads_) {
        doods.push_back({{"kind", d.kind}, {"x", d.x}, {"y", d.y}, {"scale", d.scale}, {"yaw", d.yaw},
                         {"blocks_path", d.blocksPath}, {"walkable_top", d.walkableTop},
                         {"collision_radius", d.collisionRadius}, {"casts_shadow", d.castsShadow},
                          {"pitch", d.pitch}, {"roll", d.roll},
                          {"color_hex", d.colorHex}, {"height_offset", d.heightOffset},
                          {"align_to_slope", d.alignToSlope}, {"proto_id", d.protoId}});
    }
    j["doodads"] = std::move(doods);

    json itemsJson = json::array();
    for (const auto& it : items_) {
        itemsJson.push_back({{"proto", it.protoId}, {"x", it.x}, {"y", it.y}, {"instance_tag", it.instanceTag}});
    }
    j["items"] = std::move(itemsJson);

    json cams = json::array();
    for (const auto& c : cameraPresets_) {
        cams.push_back({
            {"id", c.id}, {"name", c.name},
            {"tx", c.target.x}, {"ty", c.target.y}, {"tz", c.target.z},
            {"distance", c.distance}, {"yaw", c.yaw}, {"pitch", c.pitch},
            {"transition_sec", c.transitionSec}, {"hotkey_slot", c.hotkeySlot},
            {"fov_deg", c.fovDeg}, {"roll_deg", c.rollDeg},
            {"near_z", c.nearZ}, {"far_z", c.farZ}
        });
    }
    j["cameras"] = std::move(cams);
    j["environment"] = {
        {"water_level", env_.waterLevel},
        {"enable_water", env_.enableWater},
        {"sun_x", env_.sunDirection.x}, {"sun_y", env_.sunDirection.y}, {"sun_z", env_.sunDirection.z},
        {"sun_color", {env_.sunColor.r, env_.sunColor.g, env_.sunColor.b, env_.sunColor.a}},
        {"ambient_color", {env_.ambientColor.r, env_.ambientColor.g, env_.ambientColor.b, env_.ambientColor.a}},
        {"sky_top_color", {env_.skyTopColor.r, env_.skyTopColor.g, env_.skyTopColor.b, env_.skyTopColor.a}},
        {"sky_horizon_color", {env_.skyHorizonColor.r, env_.skyHorizonColor.g, env_.skyHorizonColor.b, env_.skyHorizonColor.a}},
        {"fog_color", {env_.fogColor.r, env_.fogColor.g, env_.fogColor.b, env_.fogColor.a}},
        {"water_color", {env_.waterColor.r, env_.waterColor.g, env_.waterColor.b, env_.waterColor.a}},
        {"fog_density", env_.fogDensity},
        {"sun_intensity", env_.sunIntensity},
        {"ambient_intensity", env_.ambientIntensity},
        {"preview_time_of_day", env_.previewTimeOfDay},
        {"preview_weather", env_.previewWeather},
        {"tileset", env_.tileset},
        {"cliff_type", env_.cliffType},
        {"terrain_roughness", env_.terrainRoughness},
        {"terrain_normal_strength", env_.terrainNormalStrength},
        {"tileset_texture_sets", env_.tilesetTextureSets}
    };

    json wbs = json::array();
    for (const auto& wb : waterBodies_) {
        wbs.push_back({
            {"id", wb.id}, {"min_x", wb.bounds.minX}, {"min_y", wb.bounds.minY},
            {"max_x", wb.bounds.maxX}, {"max_y", wb.bounds.maxY},
            {"surface_level", wb.surfaceLevel},
            {"color", {wb.color.r, wb.color.g, wb.color.b, wb.color.a}},
            {"kind", wb.kind}, {"flow_speed", wb.flowSpeed}, {"enabled", wb.enabled},
            {"blocks_ground_when_deep", wb.blocksGroundWhenDeep}
        });
    }
    j["water_bodies"] = std::move(wbs);

    json pls = json::array();
    for (const auto& pl : pointLights_) {
        pls.push_back({
            {"id", pl.id}, {"x", pl.pos.x}, {"y", pl.pos.y}, {"height_offset", pl.heightOffset},
            {"color", {pl.color.r, pl.color.g, pl.color.b, pl.color.a}},
            {"radius", pl.radius}, {"intensity", pl.intensity}, {"enabled", pl.enabled},
            {"casts_shadow", pl.castsShadow}, {"flicker", pl.flicker}
        });
    }
    j["point_lights"] = std::move(pls);

    json aes = json::array();
    for (const auto& ae : ambientEmitters_) {
        aes.push_back({
            {"id", ae.id}, {"x", ae.pos.x}, {"y", ae.pos.y}, {"height_offset", ae.heightOffset},
            {"clip_id", ae.clipId}, {"radius", ae.radius}, {"volume", ae.volume},
            {"pitch", ae.pitch}, {"loop", ae.loop}, {"enabled", ae.enabled}
        });
    }
    j["ambient_emitters"] = std::move(aes);
    return j.dump(2);
}

bool TerrainMap::fromJson(std::string_view jsonText, std::string* outError) {
    try {
        auto j = json::parse(jsonText);
        resize(j.value("width", 32), j.value("height", 32));
        tileSize_ = j.value("tile_size", 1.0f);
        const std::size_t n = static_cast<std::size_t>(width_ * height_);
        if (j.contains("grid_rle_b64") && j["grid_rle_b64"].is_string()) {
            const std::size_t expectedBytes = n * (sizeof(float) + 4u + sizeof(std::array<uint8_t, 8>));
            std::vector<uint8_t> compBytes;
            std::vector<uint8_t> rawBytes;
            if (!base64Decode(j["grid_rle_b64"].get<std::string>(), compBytes) ||
                !rleDecompressBytes(compBytes, expectedBytes, rawBytes)) {
                if (outError) *outError = "Failed to decode grid_rle_b64 terrain data";
                return false;
            }
            BinaryReader gr(rawBytes);
            if (!gr.readBytes(reinterpret_cast<uint8_t*>(heights_.data()), n * sizeof(float)) ||
                !gr.readBytes(cliffs_.data(), n) ||
                !gr.readBytes(blocked_.data(), n) ||
                !gr.readBytes(pathing_.data(), n) ||
                !gr.readBytes(blight_.data(), n) ||
                !gr.readBytes(reinterpret_cast<uint8_t*>(splats_.data()), n * sizeof(std::array<uint8_t, 8>))) {
                if (outError) *outError = "Truncated grid_rle_b64 terrain payload";
                return false;
            }
        } else {
            if (j.contains("heights") && j["heights"].size() == n) heights_ = j["heights"].get<std::vector<float>>();
            if (j.contains("cliffs") && j["cliffs"].size() == n) cliffs_ = j["cliffs"].get<std::vector<uint8_t>>();
            if (j.contains("blocked") && j["blocked"].size() == n) blocked_ = j["blocked"].get<std::vector<uint8_t>>();
            if (j.contains("splats") && j["splats"].size() == n) {
                splats_.assign(n, {});
                for (std::size_t i = 0; i < n; ++i) {
                    const auto& sj = j["splats"][i];
                    if (!sj.is_array()) continue;
                    for (std::size_t c = 0; c < sj.size() && c < 8; ++c) {
                        splats_[i][c] = static_cast<uint8_t>(std::clamp(sj[c].get<int>(), 0, 255));
                    }
                    bool allZero = true;
                    for (uint8_t v : splats_[i]) allZero = allZero && (v == 0);
                    if (allZero) splats_[i][0] = 255;
                }
            }
            if (j.contains("pathing") && j["pathing"].size() == n) pathing_ = j["pathing"].get<std::vector<uint8_t>>();
            blight_.assign(n, 0);
            if (j.contains("blight") && j["blight"].size() == n) blight_ = j["blight"].get<std::vector<uint8_t>>();
        }
        rebuildWalkabilityFromCliffs();

        regions_.clear();
        if (j.contains("regions")) {
            for (const auto& rj : j["regions"]) {
                RegionDef rd;
                rd.id = rj.at("id").get<std::string>();
                rd.name = rj.value("name", rd.id);
                rd.bounds = {rj.value("min_x", 0.0f), rj.value("min_y", 0.0f),
                             rj.value("max_x", 4.0f), rj.value("max_y", 4.0f)};
                if (rj.contains("color") && rj["color"].is_array() && rj["color"].size() >= 3) {
                    rd.color = {
                        rj["color"][0].get<float>(),
                        rj["color"][1].get<float>(),
                        rj["color"][2].get<float>(),
                        rj["color"].size() >= 4 ? rj["color"][3].get<float>() : 0.35f
                    };
                }
                rd.weather = rj.value("weather", -1);
                rd.ambientSound = rj.value("ambient_sound", "");
                rd.reverb = rj.value("reverb", 0);
                rd.reverbWet = rj.value("reverb_wet", -1.0f);
                rd.reverbDecay = rj.value("reverb_decay", -1.0f);
                regions_.push_back(std::move(rd));
            }
        }
        unitPlacements_.clear();
        if (j.contains("units")) {
            for (const auto& uj : j["units"]) {
                UnitPlacement up;
                up.protoId = uj.at("proto_id").get<std::string>();
                up.owner = uj.value("owner", 1);
                up.x = uj.value("x", 4.0f);
                up.y = uj.value("y", 4.0f);
                up.facing = uj.value("facing", 0.0f);
                up.startLevel = uj.value("start_level", 1);
                up.startItemsCsv = uj.value("start_items", "");
                up.overrideLootTable = uj.value("override_loot", "");
                up.respawnSec = uj.value("respawn_sec", 0.0f);
                up.dialogueId = uj.value("dialogue_id", "");
                up.questGiverId = uj.value("quest_giver_id", "");
                up.scale = uj.value("scale", 0.0f);
                up.skinModelKind = uj.value("skin_model_kind", "");
                up.teamColorHex = uj.value("team_color_hex", "");
                up.collisionRadius = uj.value("collision_radius", 0.0f);
                up.pitch = uj.value("pitch", 0.0f);
                up.roll = uj.value("roll", 0.0f);
                up.aiScript = uj.value("ai_script", "");
                up.instanceTag = uj.value("instance_tag", "");
                if (uj.contains("patrol_waypoints")) {
                    for (const auto& wpj : uj["patrol_waypoints"]) {
                        if (wpj.is_array() && wpj.size() >= 2) {
                            up.patrolWaypoints.push_back({wpj[0].get<float>(), wpj[1].get<float>()});
                        }
                    }
                }
                unitPlacements_.push_back(std::move(up));
            }
        }
        doodads_.clear();
        if (j.contains("doodads")) {
            for (const auto& dj : j["doodads"]) {
                DoodadPlacement dp;
                dp.kind = dj.value("kind", std::string("tree"));
                dp.x = dj.value("x", 4.0f);
                dp.y = dj.value("y", 4.0f);
                dp.scale = dj.value("scale", 1.0f);
                dp.yaw = dj.value("yaw", 0.0f);
                dp.blocksPath = dj.value("blocks_path", true);
                dp.walkableTop = dj.value("walkable_top", false);
                dp.collisionRadius = dj.value("collision_radius", 0.32f);
                dp.castsShadow = dj.value("casts_shadow", true);
                dp.pitch = dj.value("pitch", 0.0f);
                dp.roll = dj.value("roll", 0.0f);
                dp.colorHex = dj.value("color_hex", "");
                dp.heightOffset = dj.value("height_offset", 0.0f);
                dp.alignToSlope = dj.value("align_to_slope", false);
                dp.protoId = dj.value("proto_id", "");
                doodads_.push_back(std::move(dp));
            }
        }
        items_.clear();
        if (j.contains("items") && j["items"].is_array()) {
            for (const auto& ij : j["items"]) {
                ItemPlacement ip;
                ip.protoId = ij.value("proto", "");
                ip.x = ij.value("x", 4.0f);
                ip.y = ij.value("y", 4.0f);
                ip.instanceTag = ij.value("instance_tag", "");
                if (!ip.protoId.empty()) items_.push_back(std::move(ip));
            }
        }
        cameraPresets_.clear();
        if (j.contains("cameras")) {
            for (const auto& cj : j["cameras"]) {
                CameraPreset cp;
                cp.id = cj.value("id", "cam_1");
                cp.name = cj.value("name", cp.id);
                cp.target = {cj.value("tx", 16.0f), cj.value("ty", 0.0f), cj.value("tz", 16.0f)};
                cp.distance = cj.value("distance", 22.0f);
                cp.yaw = cj.value("yaw", 0.0f);
                cp.pitch = cj.value("pitch", 0.85f);
                cp.transitionSec = cj.value("transition_sec", 0.6f);
                cp.hotkeySlot = cj.value("hotkey_slot", 0);
                cp.fovDeg = cj.value("fov_deg", 45.0f);
                cp.rollDeg = cj.value("roll_deg", 0.0f);
                cp.nearZ = cj.value("near_z", 0.2f);
                cp.farZ = cj.value("far_z", 260.0f);
                cameraPresets_.push_back(std::move(cp));
            }
        }
        if (j.contains("environment")) {
            const auto& ej = j["environment"];
            auto readCol = [&](const char* k, Color4 def) -> Color4 {
                if (ej.contains(k) && ej[k].is_array() && ej[k].size() >= 3) {
                    return {ej[k][0].get<float>(), ej[k][1].get<float>(), ej[k][2].get<float>(),
                            ej[k].size() >= 4 ? ej[k][3].get<float>() : 1.0f};
                }
                return def;
            };
            env_.waterLevel = ej.value("water_level", -0.25f);
            env_.enableWater = ej.value("enable_water", true);
            env_.sunDirection = {ej.value("sun_x", 0.45f), ej.value("sun_y", 0.85f), ej.value("sun_z", 0.35f)};
            env_.sunColor = readCol("sun_color", env_.sunColor);
            env_.ambientColor = readCol("ambient_color", env_.ambientColor);
            env_.skyTopColor = readCol("sky_top_color", env_.skyTopColor);
            env_.skyHorizonColor = readCol("sky_horizon_color", env_.skyHorizonColor);
            env_.fogColor = readCol("fog_color", env_.fogColor);
            env_.waterColor = readCol("water_color", env_.waterColor);
            env_.fogDensity = ej.value("fog_density", 0.008f);
            env_.sunIntensity = ej.value("sun_intensity", 1.0f);
            env_.ambientIntensity = ej.value("ambient_intensity", 0.42f);
            env_.previewTimeOfDay = ej.value("preview_time_of_day", 10.0f);
            env_.previewWeather = static_cast<uint8_t>(ej.value("preview_weather", 0));
            env_.tileset = static_cast<uint8_t>(std::clamp(ej.value("tileset", 0), 0, 3));
            env_.cliffType = static_cast<uint8_t>(std::clamp(ej.value("cliff_type", 0), 0, 3));
            env_.terrainRoughness = std::clamp(ej.value("terrain_roughness", 0.72f), 0.0f, 1.0f);
            env_.terrainNormalStrength = std::clamp(ej.value("terrain_normal_strength", 1.0f), 0.0f, 2.0f);
            if (ej.contains("tileset_texture_sets") && ej["tileset_texture_sets"].is_array()) {
                const auto& arr = ej["tileset_texture_sets"];
                for (std::size_t i = 0; i < env_.tilesetTextureSets.size() && i < arr.size(); ++i) {
                    if (arr[i].is_string()) env_.tilesetTextureSets[i] = arr[i].get<std::string>();
                }
            }
        }
            auto readColArr = [](const json& obj, const char* k, Color4 def) -> Color4 {
                if (obj.contains(k) && obj[k].is_array() && obj[k].size() >= 3) {
                    return {obj[k][0].get<float>(), obj[k][1].get<float>(), obj[k][2].get<float>(),
                            obj[k].size() >= 4 ? obj[k][3].get<float>() : 1.0f};
                }
                return def;
            };
            waterBodies_.clear();
            if (j.contains("water_bodies") && j["water_bodies"].is_array()) {
                for (const auto& wj : j["water_bodies"]) {
                    if (!wj.is_object()) continue;
                    WaterBodyDef wb;
                    wb.id = wj.value("id", "");
                    wb.bounds = {wj.value("min_x", 0.0f), wj.value("min_y", 0.0f),
                                 wj.value("max_x", 4.0f), wj.value("max_y", 4.0f)};
                    wb.surfaceLevel = wj.value("surface_level", 0.5f);
                    wb.color = readColArr(wj, "color", wb.color);
                    wb.kind = static_cast<uint8_t>(std::clamp(wj.value("kind", 0), 0, 255));
                    wb.flowSpeed = wj.value("flow_speed", 1.0f);
                    wb.enabled = wj.value("enabled", true);
                    wb.blocksGroundWhenDeep = wj.value("blocks_ground_when_deep", true);
                    waterBodies_.push_back(std::move(wb));
                }
            }
            pointLights_.clear();
            if (j.contains("point_lights") && j["point_lights"].is_array()) {
                for (const auto& plj : j["point_lights"]) {
                    if (!plj.is_object()) continue;
                    PointLightDef pl;
                    pl.id = plj.value("id", "");
                    pl.pos = {plj.value("x", 16.0f), plj.value("y", 16.0f)};
                    pl.heightOffset = plj.value("height_offset", 2.5f);
                    pl.color = readColArr(plj, "color", pl.color);
                    pl.radius = plj.value("radius", 12.0f);
                    pl.intensity = plj.value("intensity", 2.5f);
                    pl.enabled = plj.value("enabled", true);
                    pl.castsShadow = plj.value("casts_shadow", false);
                    pl.flicker = plj.value("flicker", 0.0f);
                    pointLights_.push_back(std::move(pl));
                }
            }
            ambientEmitters_.clear();
            if (j.contains("ambient_emitters") && j["ambient_emitters"].is_array()) {
                for (const auto& aej : j["ambient_emitters"]) {
                    if (!aej.is_object()) continue;
                    AmbientEmitterDef ae;
                    ae.id = aej.value("id", "");
                    ae.pos = {aej.value("x", 16.0f), aej.value("y", 16.0f)};
                    ae.heightOffset = aej.value("height_offset", 1.2f);
                    ae.clipId = aej.value("clip_id", "amb.wind");
                    ae.radius = aej.value("radius", 18.0f);
                    ae.volume = aej.value("volume", 0.8f);
                    ae.pitch = aej.value("pitch", 1.0f);
                    ae.loop = aej.value("loop", true);
                    ae.enabled = aej.value("enabled", true);
                    ambientEmitters_.push_back(std::move(ae));
                }
            }
            rebuildWalkabilityFromCliffs();
            return true;
        } catch (const std::exception& ex) {
            if (outError) *outError = ex.what();
            return false;
        }
    }

bool TerrainMap::sampleLocalWaterSurface(float wx, float wy, float& outSurface, uint8_t& outKind) const noexcept {
    bool found = false;
    float bestLevel = 0.0f;
    uint8_t bestKind = 0;
    // Deterministic: among enabled bodies containing (wx, wy), pick the highest surfaceLevel
    // (ties resolved in favour of the earliest entry in the list).
    for (const auto& wb : waterBodies_) {
        if (!wb.enabled || !wb.bounds.contains({wx, wy})) continue;
        if (!found || wb.surfaceLevel > bestLevel) {
            found = true;
            bestLevel = wb.surfaceLevel;
            bestKind = wb.kind;
        }
    }
    if (found) {
        outSurface = bestLevel;
        outKind = bestKind;
    }
    return found;
}

bool TerrainMap::importHeightfield(const std::vector<float>& values, int32_t srcW, int32_t srcH,
                                   float minH, float maxH) {
    if (srcW < 1 || srcH < 1 || values.size() < static_cast<std::size_t>(srcW) * static_cast<std::size_t>(srcH)) {
        return false;
    }
    auto sampleSrc = [&](float u, float v) -> float {
        const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(srcW - 1);
        const float fy = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(srcH - 1);
        const int32_t x0 = std::min(static_cast<int32_t>(fx), srcW - 1);
        const int32_t y0 = std::min(static_cast<int32_t>(fy), srcH - 1);
        const int32_t x1 = std::min(x0 + 1, srcW - 1);
        const int32_t y1 = std::min(y0 + 1, srcH - 1);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const float v00 = values[static_cast<std::size_t>(y0) * srcW + x0];
        const float v10 = values[static_cast<std::size_t>(y0) * srcW + x1];
        const float v01 = values[static_cast<std::size_t>(y1) * srcW + x0];
        const float v11 = values[static_cast<std::size_t>(y1) * srcW + x1];
        return (v00 * (1.0f - tx) + v10 * tx) * (1.0f - ty) + (v01 * (1.0f - tx) + v11 * tx) * ty;
    };
    for (int32_t y = 0; y < height_; ++y) {
        for (int32_t x = 0; x < width_; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width_);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height_);
            const float h = minH + std::clamp(sampleSrc(u, v), 0.0f, 1.0f) * (maxH - minH);
            setHeightAtTile(x, y, h);
        }
    }
    rebuildWalkabilityFromCliffs();
    return true;
}

std::vector<float> TerrainMap::exportNormalizedHeightfield() const {
    std::vector<float> out(heights_.size(), 0.5f);
    if (heights_.empty()) return out;
    const auto mm = std::minmax_element(heights_.begin(), heights_.end());
    const float lo = *mm.first;
    const float hi = *mm.second;
    const float range = hi - lo;
    if (range < 1e-6f) return out;
    for (std::size_t i = 0; i < heights_.size(); ++i) {
        out[i] = std::clamp((heights_[i] - lo) / range, 0.0f, 1.0f);
    }
    return out;
}

void TerrainMap::applyHeightStamp(const std::vector<float>& values, int32_t srcW, int32_t srcH,
                                  float centerX, float centerY, float sizeWorld, float strength) {
    if (srcW < 1 || srcH < 1 || sizeWorld <= 0.01f ||
        values.size() < static_cast<std::size_t>(srcW) * static_cast<std::size_t>(srcH)) {
        return;
    }
    auto sampleSrc = [&](float u, float v) -> float {
        const float fx = std::clamp(u, 0.0f, 1.0f) * static_cast<float>(srcW - 1);
        const float fy = std::clamp(v, 0.0f, 1.0f) * static_cast<float>(srcH - 1);
        const int32_t x0 = std::min(static_cast<int32_t>(fx), srcW - 1);
        const int32_t y0 = std::min(static_cast<int32_t>(fy), srcH - 1);
        const int32_t x1 = std::min(x0 + 1, srcW - 1);
        const int32_t y1 = std::min(y0 + 1, srcH - 1);
        const float tx = fx - static_cast<float>(x0);
        const float ty = fy - static_cast<float>(y0);
        const float v00 = values[static_cast<std::size_t>(y0) * srcW + x0];
        const float v10 = values[static_cast<std::size_t>(y0) * srcW + x1];
        const float v01 = values[static_cast<std::size_t>(y1) * srcW + x0];
        const float v11 = values[static_cast<std::size_t>(y1) * srcW + x1];
        return (v00 * (1.0f - tx) + v10 * tx) * (1.0f - ty) + (v01 * (1.0f - tx) + v11 * tx) * ty;
    };
    const float half = sizeWorld * 0.5f;
    const float minXf = centerX - half, maxXf = centerX + half;
    const float minYf = centerY - half, maxYf = centerY + half;
    const int32_t minTx = std::max(0, static_cast<int32_t>(std::floor(minXf / tileSize_)));
    const int32_t maxTx = std::min(width_ - 1, static_cast<int32_t>(std::floor(maxXf / tileSize_)));
    const int32_t minTy = std::max(0, static_cast<int32_t>(std::floor(minYf / tileSize_)));
    const int32_t maxTy = std::min(height_ - 1, static_cast<int32_t>(std::floor(maxYf / tileSize_)));
    for (int32_t ty = minTy; ty <= maxTy; ++ty) {
        for (int32_t tx = minTx; tx <= maxTx; ++tx) {
            const float wx = (static_cast<float>(tx) + 0.5f) * tileSize_;
            const float wy = (static_cast<float>(ty) + 0.5f) * tileSize_;
            const float u = (wx - minXf) / sizeWorld;
            const float v = (wy - minYf) / sizeWorld;
            // Edge 20% feathering on all four sides.
            const float edge = std::min(std::min(u, 1.0f - u), std::min(v, 1.0f - v));
            const float falloff = std::clamp(edge / 0.2f, 0.0f, 1.0f);
            const float delta = (sampleSrc(u, v) - 0.5f) * 12.0f * strength * falloff;
            setHeightAtTile(tx, ty, heights_[static_cast<std::size_t>(ty * width_ + tx)] + delta);
        }
    }
    rebuildWalkabilityFromCliffs();
}

} // namespace wce
