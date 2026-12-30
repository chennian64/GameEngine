#pragma once

#include <cstdint>
#include <string_view>

namespace ob {

// WoW-style 8-tier reputation standing. Reputation value is a signed integer
// clamped into [kRepMin, kRepMax].
enum class ReputationStanding : int32_t {
    Hated = 0,
    Hostile,
    Unfriendly,
    Neutral,
    Friendly,
    Honored,
    Revered,
    Exalted,
    Count
};

constexpr int32_t kRepMin = -42000;
constexpr int32_t kRepMax = 42000;
constexpr int32_t kRepHostileThreshold = -6000;
constexpr int32_t kRepUnfriendlyThreshold = -3000;
constexpr int32_t kRepNeutralThreshold = 0;
constexpr int32_t kRepFriendlyThreshold = 3000;
constexpr int32_t kRepHonoredThreshold = 9000;
constexpr int32_t kRepReveredThreshold = 21000;
constexpr int32_t kRepExaltedThreshold = 42000;
constexpr int ReputationStandingCount = static_cast<int>(ReputationStanding::Count);

inline int32_t ClampReputation(int32_t rep) {
    if (rep < kRepMin) return kRepMin;
    if (rep > kRepMax) return kRepMax;
    return rep;
}

inline ReputationStanding ReputationStandingFromValue(int32_t rep) {
    if (rep >= kRepExaltedThreshold) return ReputationStanding::Exalted;
    if (rep >= kRepReveredThreshold) return ReputationStanding::Revered;
    if (rep >= kRepHonoredThreshold) return ReputationStanding::Honored;
    if (rep >= kRepFriendlyThreshold) return ReputationStanding::Friendly;
    if (rep >= kRepNeutralThreshold) return ReputationStanding::Neutral;
    if (rep >= kRepUnfriendlyThreshold) return ReputationStanding::Unfriendly;
    if (rep >= kRepHostileThreshold) return ReputationStanding::Hostile;
    return ReputationStanding::Hated;
}

// Lower bound (inclusive) of a standing tier's reputation range.
inline int32_t ReputationStandingFloor(ReputationStanding s) {
    switch (s) {
        case ReputationStanding::Hated: return kRepMin;
        case ReputationStanding::Hostile: return kRepHostileThreshold;
        case ReputationStanding::Unfriendly: return kRepUnfriendlyThreshold;
        case ReputationStanding::Neutral: return kRepNeutralThreshold;
        case ReputationStanding::Friendly: return kRepFriendlyThreshold;
        case ReputationStanding::Honored: return kRepHonoredThreshold;
        case ReputationStanding::Revered: return kRepReveredThreshold;
        case ReputationStanding::Exalted: return kRepExaltedThreshold;
        default: return kRepNeutralThreshold;
    }
}

// Implemented in Reputation.cpp.
const char* ReputationStandingKey(ReputationStanding s);
const char* ReputationStandingNameZh(ReputationStanding s);
bool ReputationStandingParseKey(std::string_view key, ReputationStanding* out);
ReputationStanding ReputationStandingFromKey(std::string_view key, bool* ok = nullptr);
float ReputationPriceMultiplier(ReputationStanding s);

} // namespace ob