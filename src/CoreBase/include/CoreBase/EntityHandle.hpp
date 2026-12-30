#pragma once

#include <compare>
#include <cstdint>
#include <functional>

namespace wce {

struct EntityHandle {
    uint32_t index = 0;       // Slot index in generational pool
    uint32_t generation = 0;  // Incremented when slot is recycled; 0 means invalid/null

    constexpr uint64_t pack() const noexcept {
        return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index);
    }

    static constexpr EntityHandle unpack(uint64_t packed) noexcept {
        return EntityHandle{
            static_cast<uint32_t>(packed & 0xFFFFFFFFULL),
            static_cast<uint32_t>(packed >> 32)
        };
    }

    constexpr bool valid() const noexcept { return generation != 0; }
    constexpr explicit operator bool() const noexcept { return valid(); }
    constexpr auto operator<=>(const EntityHandle&) const noexcept = default;
};

constexpr EntityHandle kInvalidEntity{};

struct TimerHandle {
    uint32_t index = 0;
    uint32_t generation = 0;

    constexpr uint64_t pack() const noexcept {
        return (static_cast<uint64_t>(generation) << 32) | static_cast<uint64_t>(index);
    }
    static constexpr TimerHandle unpack(uint64_t packed) noexcept {
        return TimerHandle{
            static_cast<uint32_t>(packed & 0xFFFFFFFFULL),
            static_cast<uint32_t>(packed >> 32)
        };
    }
    constexpr bool valid() const noexcept { return generation != 0; }
    constexpr auto operator<=>(const TimerHandle&) const noexcept = default;
};

} // namespace wce

template <>
struct std::hash<wce::EntityHandle> {
    std::size_t operator()(const wce::EntityHandle& h) const noexcept {
        return static_cast<std::size_t>(h.pack());
    }
};
