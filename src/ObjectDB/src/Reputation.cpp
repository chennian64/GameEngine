#include "ObjectDB/Reputation.hpp"

#include <string>

namespace ob {

const char* ReputationStandingKey(ReputationStanding s) {
    switch (s) {
        case ReputationStanding::Hated: return "hated";
        case ReputationStanding::Hostile: return "hostile";
        case ReputationStanding::Unfriendly: return "unfriendly";
        case ReputationStanding::Neutral: return "neutral";
        case ReputationStanding::Friendly: return "friendly";
        case ReputationStanding::Honored: return "honored";
        case ReputationStanding::Revered: return "revered";
        case ReputationStanding::Exalted: return "exalted";
        default: return "neutral";
    }
}

const char* ReputationStandingNameZh(ReputationStanding s) {
    switch (s) {
        case ReputationStanding::Hated: return "仇恨";
        case ReputationStanding::Hostile: return "敌对";
        case ReputationStanding::Unfriendly: return "冷淡";
        case ReputationStanding::Neutral: return "中立";
        case ReputationStanding::Friendly: return "友善";
        case ReputationStanding::Honored: return "尊敬";
        case ReputationStanding::Revered: return "崇敬";
        case ReputationStanding::Exalted: return "崇拜";
        default: return "中立";
    }
}

bool ReputationStandingParseKey(std::string_view key, ReputationStanding* out) {
    for (int i = 0; i < ReputationStandingCount; ++i) {
        const auto s = static_cast<ReputationStanding>(i);
        if (key == ReputationStandingKey(s)) {
            if (out) *out = s;
            return true;
        }
    }
    return false;
}

ReputationStanding ReputationStandingFromKey(std::string_view key, bool* ok) {
    ReputationStanding s = ReputationStanding::Neutral;
    const bool found = ReputationStandingParseKey(key, &s);
    if (ok) *ok = found;
    return found ? s : ReputationStanding::Neutral;
}

// Shop price multiplier: friendly 5% / honored 10% / revered 15% / exalted 20% off.
float ReputationPriceMultiplier(ReputationStanding s) {
    switch (s) {
        case ReputationStanding::Friendly: return 0.95f;
        case ReputationStanding::Honored: return 0.90f;
        case ReputationStanding::Revered: return 0.85f;
        case ReputationStanding::Exalted: return 0.80f;
        default: return 1.0f;
    }
}

} // namespace ob