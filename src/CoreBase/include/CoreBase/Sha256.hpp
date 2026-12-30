#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>

namespace wce {

class Sha256 {
public:
    static std::array<uint8_t, 32> Digest(std::span<const uint8_t> data);
    static std::string HexDigest(std::span<const uint8_t> data);
};

} // namespace wce
