#pragma once

// Small helpers shared by the D3D11 / D3D12 / Vulkan device implementations.

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace wce::rhi::util {

struct MipLevel {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;
};

// CPU box-filtered mip chain (level 0 = source pixels). Used by backends that do not rely on
// driver-side mip generation so all non-GL backends sample identical data.
inline std::vector<MipLevel> BuildMipChain(const uint8_t* rgba, int width, int height, bool withMips) {
    std::vector<MipLevel> levels;
    MipLevel base;
    base.width = width;
    base.height = height;
    base.rgba.assign(rgba, rgba + static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    levels.push_back(std::move(base));
    if (!withMips) return levels;

    while (levels.back().width > 1 || levels.back().height > 1) {
        const MipLevel& src = levels.back();
        MipLevel dst;
        dst.width = std::max(1, src.width / 2);
        dst.height = std::max(1, src.height / 2);
        dst.rgba.resize(static_cast<size_t>(dst.width) * static_cast<size_t>(dst.height) * 4u);
        for (int y = 0; y < dst.height; ++y) {
            const int sy0 = y * 2;
            const int sy1 = std::min(sy0 + 1, src.height - 1);
            for (int x = 0; x < dst.width; ++x) {
                const int sx0 = x * 2;
                const int sx1 = std::min(sx0 + 1, src.width - 1);
                const uint8_t* p00 = &src.rgba[(static_cast<size_t>(sy0) * src.width + sx0) * 4u];
                const uint8_t* p10 = &src.rgba[(static_cast<size_t>(sy0) * src.width + sx1) * 4u];
                const uint8_t* p01 = &src.rgba[(static_cast<size_t>(sy1) * src.width + sx0) * 4u];
                const uint8_t* p11 = &src.rgba[(static_cast<size_t>(sy1) * src.width + sx1) * 4u];
                uint8_t* d = &dst.rgba[(static_cast<size_t>(y) * dst.width + x) * 4u];
                for (int c = 0; c < 4; ++c) {
                    d[c] = static_cast<uint8_t>((p00[c] + p10[c] + p01[c] + p11[c] + 2) / 4);
                }
            }
        }
        levels.push_back(std::move(dst));
    }
    return levels;
}

} // namespace wce::rhi::util