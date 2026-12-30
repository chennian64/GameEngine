#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace wce {

constexpr uint64_t Fnv1a64(std::string_view sv) noexcept {
    uint64_t hash = 14695981039346656037ULL;
    for (unsigned char c : sv) {
        hash ^= static_cast<uint64_t>(c);
        hash *= 1099511628211ULL;
    }
    return hash;
}

struct StringId {
    uint64_t value = 0;

    constexpr StringId() noexcept = default;
    constexpr explicit StringId(uint64_t v) noexcept : value(v) {}
    constexpr explicit StringId(std::string_view sv) noexcept : value(sv.empty() ? 0 : Fnv1a64(sv)) {}

    constexpr bool empty() const noexcept { return value == 0; }
    constexpr explicit operator bool() const noexcept { return value != 0; }
    constexpr auto operator<=>(const StringId&) const noexcept = default;

    // Registers string into global debug reverse-lookup table and returns its StringId
    static StringId Intern(std::string_view sv);
    static std::string_view Resolve(StringId id);
};

consteval StringId operator""_id(const char* str, std::size_t len) noexcept {
    return StringId(std::string_view(str, len));
}

using ProtoId = StringId;
using FieldKey = StringId;
using RegionId = StringId;

} // namespace wce

template <>
struct std::hash<wce::StringId> {
    std::size_t operator()(const wce::StringId& id) const noexcept {
        return static_cast<std::size_t>(id.value);
    }
};
