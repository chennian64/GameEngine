#include "SimCore/PvpSystem.hpp"
#include "SimCore/SimWorld.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace wce {

namespace {

struct ArenaNormKit {
    const char* cls;
    const char* setId;
    const char* mainWeapon;
    const char* offWeapon;
};

constexpr ArenaNormKit kArenaNormKits[9] = {
    {"warrior", "set.wow.dreadnaught",   "item.wow.thunderfury",     nullptr},
    {"paladin", "set.wow.redemption",    "item.class.gorehowl",      nullptr},
    {"rogue",   "set.wow.bonescythe",    "item.weapon.warglaive_mh", "item.weapon.warglaive_oh"},
    {"hunter",  "set.wow.cryptstalker",  "item.class.rhokdelar",     nullptr},
    {"mage",    "set.wow.frostfire",     "item.class.mage_staff",    nullptr},
    {"warlock", "set.wow.plagueheart",   "item.class.guldan_staff",  nullptr},
    {"priest",  "set.wow.faith",         "item.class.priest_staff",  nullptr},
    {"druid",   "set.wow.dreamwalker",   "item.class.druid_staff",   nullptr},
    {"shaman",  "set.wow.earthshatterer","item.weapon.doomhammer",   "item.weapon.totem_shield"},
};

constexpr const char* kArenaBotClasses[6] = {
    "warrior", "mage", "priest", "rogue", "paladin", "hunter"
};

} // namespace

// ============================================================================
// PvpArenaGenerator — 3 Symmetric PvP Arena Layouts (56 x 44)
// ============================================================================

const char* PvpArenaGenerator::ArenaMapNameZh(PvpArenaMap map) noexcept {
    switch (map) {
        case PvpArenaMap::FourPillars:  return "试炼竞技场·四柱对称";
        case PvpArenaMap::TwinBridges:  return "双桥高台竞技场";
        case PvpArenaMap::CentralAltar: return "裂隙祭坛遗迹";
        case PvpArenaMap::Custom:       return "自定义竞技场";
    }
    return "竞技场";
}

int32_t PvpArenaGenerator::TeamSizeForMode(PvpMode mode) noexcept {
    switch (mode) {
        case PvpMode::Arena1v1: return 1;
        case PvpMode::Arena2v2: return 2;
        case PvpMode::Arena3v3: return 3;
        default: return 1;
    }
}

GeneratedArenaLayout PvpArenaGenerator::Generate(PvpArenaMap map, uint64_t /*seed*/) {
    GeneratedArenaLayout out;
    constexpr int32_t kW = 56;
    constexpr int32_t kH = 44;
    out.terrain.resize(kW, kH);
    out.displayName = ArenaMapNameZh(map);
    out.weather = (map == PvpArenaMap::TwinBridges) ? WeatherType::Fog : WeatherType::Clear;
    out.startHour = (map == PvpArenaMap::CentralAltar) ? 18.5f : 14.0f;

    std::array<uint8_t, 8> floorSplat{0, 80, 175, 0, 0, 0, 0, 0};
    std::array<uint8_t, 8> wallSplat{0, 20, 235, 0, 0, 0, 0, 0};
    std::array<uint8_t, 8> accentSplat{45, 45, 165, 0, 0, 0, 0, 0};
    if (map == PvpArenaMap::TwinBridges) {
        floorSplat = {40, 110, 105, 0, 0, 0, 0, 0};
        accentSplat = {0, 40, 215, 0, 0, 0, 0, 0};
    } else if (map == PvpArenaMap::CentralAltar) {
        floorSplat = {0, 60, 145, 50, 0, 0, 0, 0};
        accentSplat = {0, 20, 120, 115, 0, 0, 0, 0};
    }

    // 1. Fill entire map with perimeter wall cliff=4 + blocked=true.
    for (int32_t y = 0; y < kH; ++y) {
        for (int32_t x = 0; x < kW; ++x) {
            out.terrain.setCliffAt(x, y, 4);
            out.terrain.setBlocked(x, y, true);
            out.terrain.setHeightAtTile(x, y, 2.5f);
            out.terrain.setSplatAt(x, y, wallSplat);
        }
    }

    auto carveRect = [&](int32_t x0, int32_t y0, int32_t x1, int32_t y1, float height, std::array<uint8_t, 8> splat) {
        x0 = std::clamp(x0, 2, kW - 3);
        y0 = std::clamp(y0, 2, kH - 3);
        x1 = std::clamp(x1, 2, kW - 3);
        y1 = std::clamp(y1, 2, kH - 3);
        for (int32_t y = std::min(y0, y1); y <= std::max(y0, y1); ++y) {
            for (int32_t x = std::min(x0, x1); x <= std::max(x0, x1); ++x) {
                out.terrain.setCliffAt(x, y, 0);
                out.terrain.setBlocked(x, y, false);
                out.terrain.setHeightAtTile(x, y, height);
                out.terrain.setSplatAt(x, y, splat);
            }
        }
    };

    // 2. Carve symmetric prep rooms (Team 1 West, Team 2 East), doorways, and main arena chamber.
    carveRect(4, 17, 10, 27, 0.0f, accentSplat);   // Blue prep room
    carveRect(45, 17, 51, 27, 0.0f, accentSplat);  // Red prep room
    carveRect(13, 6, 43, 38, 0.0f, floorSplat);    // Main arena floor
    carveRect(10, 20, 13, 24, 0.0f, accentSplat);  // West gate doorway
    carveRect(43, 20, 46, 24, 0.0f, accentSplat);  // East gate doorway

    // Seal gate doorway tiles while Preparing (cleared cleanly by openArenaGates()).
    for (int32_t y = 20; y <= 24; ++y) {
        out.terrain.setBlocked(11, y, true);
        out.terrain.setBlocked(12, y, true);
        out.terrain.setBlocked(43, y, true);
        out.terrain.setBlocked(44, y, true);
    }

    auto addArenaGate = [&](const std::string& id, const std::string& name, Vec2 pos) {
        InteractableDef gate;
        gate.id = id;
        gate.name = name;
        gate.kind = InteractableKind::DestructibleGate;
        gate.pos = pos;
        gate.radius = 2.2f;
        gate.maxHp = 999999.0f;
        gate.hp = 999999.0f;
        gate.blocksPath = true;
        gate.blocksSight = true;
        gate.active = true;
        gate.destroyed = false;
        out.interactables.push_back(std::move(gate));
        out.gateIds.push_back(id);
    };
    addArenaGate("pvp.arena_gate_1", "蓝队准备室大门", {11.8f, 22.0f});
    addArenaGate("pvp.arena_gate_2", "红队准备室大门", {44.2f, 22.0f});

    auto addSightPillar = [&](const std::string& id, const std::string& name, Vec2 pos, float radius) {
        InteractableDef p;
        p.id = id;
        p.name = name;
        p.kind = InteractableKind::DestructibleGate;
        p.pos = pos;
        p.radius = radius;
        p.maxHp = 999999.0f;
        p.hp = 999999.0f;
        p.blocksPath = true;
        p.blocksSight = true;
        p.active = true;
        p.destroyed = false;
        out.interactables.push_back(std::move(p));

        const int32_t cx = static_cast<int32_t>(std::floor(pos.x));
        const int32_t cy = static_cast<int32_t>(std::floor(pos.y));
        const int32_t ir = std::max(1, static_cast<int32_t>(std::floor(radius)));
        for (int32_t dy = -ir; dy <= ir; ++dy) {
            for (int32_t dx = -ir; dx <= ir; ++dx) {
                const int32_t tx = cx + dx;
                const int32_t ty = cy + dy;
                if (!out.terrain.inBounds(tx, ty)) continue;
                const Vec2 tc{static_cast<float>(tx) + 0.5f, static_cast<float>(ty) + 0.5f};
                if (Vec2::distance(tc, pos) <= radius * 0.92f) {
                    out.terrain.setBlocked(tx, ty, true);
                    out.terrain.setSplatAt(tx, ty, wallSplat);
                }
            }
        }
    };

    // 3. Map-specific symmetric obstacles & height relief.
    if (map == PvpArenaMap::FourPillars) {
        addSightPillar("pvp.pillar_nw", "试炼石柱·西北", {21.0f, 15.0f}, 1.55f);
        addSightPillar("pvp.pillar_sw", "试炼石柱·西南", {21.0f, 29.0f}, 1.55f);
        addSightPillar("pvp.pillar_ne", "试炼石柱·东北", {35.0f, 15.0f}, 1.55f);
        addSightPillar("pvp.pillar_se", "试炼石柱·东南", {35.0f, 29.0f}, 1.55f);
        out.shadowSightPositions = {Vec2{28.0f, 12.0f}, Vec2{28.0f, 32.0f}};
    } else if (map == PvpArenaMap::TwinBridges) {
        // Elevated central bridge platform (cliff stays 0 so ramps connect seamlessly without cliff-edge block)
        constexpr float kBridgeH = 1.6f;
        carveRect(23, 16, 33, 28, kBridgeH, accentSplat);
        // Smooth West & East ramps (x in [18..22] and [34..38], y in [19..25])
        for (int32_t y = 19; y <= 25; ++y) {
            for (int32_t x = 18; x <= 22; ++x) {
                const float t = static_cast<float>(x - 17) / 6.0f;
                out.terrain.setHeightAtTile(x, y, kBridgeH * t);
                out.terrain.setSplatAt(x, y, accentSplat);
            }
            for (int32_t x = 34; x <= 38; ++x) {
                const float t = static_cast<float>(39 - x) / 6.0f;
                out.terrain.setHeightAtTile(x, y, kBridgeH * t);
                out.terrain.setSplatAt(x, y, accentSplat);
            }
        }
        // Parapet side walls along North/South edges of the bridge (forces use of ramps or lower flank alleys)
        for (int32_t x = 23; x <= 33; ++x) {
            out.terrain.setBlocked(x, 15, true);
            out.terrain.setBlocked(x, 29, true);
            out.terrain.setSplatAt(x, 15, wallSplat);
            out.terrain.setSplatAt(x, 29, wallSplat);
        }
        addSightPillar("pvp.bridge_pillar_n", "北桥柱", {28.0f, 10.5f}, 1.45f);
        addSightPillar("pvp.bridge_pillar_s", "南桥柱", {28.0f, 33.5f}, 1.45f);
        out.shadowSightPositions = {Vec2{28.0f, 18.0f}, Vec2{28.0f, 26.0f}};
    } else { // CentralAltar
        addSightPillar("pvp.central_altar", "裂隙祭坛", {28.0f, 22.0f}, 2.25f);
        addSightPillar("pvp.altar_flank_nw", "遗迹断壁·西北", {19.5f, 13.5f}, 1.25f);
        addSightPillar("pvp.altar_flank_sw", "遗迹断壁·西南", {19.5f, 30.5f}, 1.25f);
        addSightPillar("pvp.altar_flank_ne", "遗迹断壁·东北", {36.5f, 13.5f}, 1.25f);
        addSightPillar("pvp.altar_flank_se", "遗迹断壁·东南", {36.5f, 30.5f}, 1.25f);
        out.shadowSightPositions = {Vec2{28.0f, 13.0f}, Vec2{28.0f, 31.0f}};
    }

    out.team1Spawns = {Vec2{7.5f, 22.0f}, Vec2{6.5f, 19.5f}, Vec2{6.5f, 24.5f}};
    out.team2Spawns = {Vec2{48.5f, 22.0f}, Vec2{49.5f, 19.5f}, Vec2{49.5f, 24.5f}};

    out.terrain.rebuildWalkabilityFromCliffs();
    return out;
}

// ============================================================================
// PvP T4 (Gladiator) & T5 (Merciless Gladiator) Reward Catalog & Milestones
// ============================================================================

const std::vector<PvpRewardEntry>& GetPvpRewardCatalog() noexcept {
    static const std::vector<PvpRewardEntry> kCatalog = []() {
        std::vector<PvpRewardEntry> out;
        out.reserve(72);

        struct ArmorMeta { const char* key; ArmorClass ac; };
        constexpr ArmorMeta kArmors[4] = {
            {"plate",   ArmorClass::Plate},
            {"mail",    ArmorClass::Mail},
            {"leather", ArmorClass::Leather},
            {"cloth",   ArmorClass::Cloth},
        };
        struct SlotCost { const char* suffix; int32_t t4Cost; int32_t t5Cost; };
        constexpr SlotCost kSlots[6] = {
            {"helm",     400, 620},
            {"shoulder", 350, 560},
            {"chest",    450, 700},
            {"hands",    320, 500},
            {"legs",     400, 620},
            {"boots",    300, 480},
        };
        struct WeaponSpec { const char* armorKey; ArmorClass ac; const char* key; bool twoHand; };
        constexpr WeaponSpec kWeapons[12] = {
            {"plate",   ArmorClass::Plate,   "greatsword",   true},
            {"plate",   ArmorClass::Plate,   "slicer",       false},
            {"plate",   ArmorClass::Plate,   "shield",       false},
            {"mail",    ArmorClass::Mail,    "longbow",      true},
            {"mail",    ArmorClass::Mail,    "cleaver",      false},
            {"mail",    ArmorClass::Mail,    "totem_shield", false},
            {"leather", ArmorClass::Leather, "shanker",      false},
            {"leather", ArmorClass::Leather, "shiv",         false},
            {"leather", ArmorClass::Leather, "wildstaff",    true},
            {"cloth",   ArmorClass::Cloth,   "warstaff",     true},
            {"cloth",   ArmorClass::Cloth,   "spellblade",   false},
            {"cloth",   ArmorClass::Cloth,   "grimoire",     false},
        };

        for (int32_t tier : {4, 5}) {
            const char* prefix = (tier == 4) ? "gladiator" : "merciless";
            const int32_t armorMinRating = (tier == 5) ? 1600 : 0;
            const int32_t armorMinWins   = (tier == 5) ? 5    : 0;
            const int32_t wepMinRating   = (tier == 5) ? 1700 : 0;
            const int32_t wepMinWins     = (tier == 5) ? 8    : 0;

            for (const auto& am : kArmors) {
                const std::string setId = std::format("set.pvp.{}_{}", prefix, am.key);
                for (const auto& sc : kSlots) {
                    PvpRewardEntry e;
                    e.itemId = std::format("item.pvp.{}_{}_{}", prefix, am.key, sc.suffix);
                    e.setId = setId;
                    e.armorClass = am.ac;
                    e.tier = tier;
                    e.isWeapon = false;
                    e.honorCost = (tier == 4) ? sc.t4Cost : sc.t5Cost;
                    e.minRating = armorMinRating;
                    e.minWinsUnlock = armorMinWins;
                    out.push_back(std::move(e));
                }
            }
            for (const auto& ws : kWeapons) {
                PvpRewardEntry e;
                e.itemId = std::format("item.pvp.{}_{}", prefix, ws.key);
                e.setId = std::format("set.pvp.{}_{}", prefix, ws.armorKey);
                e.armorClass = ws.ac;
                e.tier = tier;
                e.isWeapon = true;
                e.honorCost = (tier == 4) ? (ws.twoHand ? 600 : 450) : (ws.twoHand ? 900 : 700);
                e.minRating = wepMinRating;
                e.minWinsUnlock = wepMinWins;
                out.push_back(std::move(e));
            }
        }
        return out;
    }();
    return kCatalog;
}

const PvpRewardEntry* FindPvpRewardEntry(std::string_view itemId) noexcept {
    for (const auto& e : GetPvpRewardCatalog()) {
        if (e.itemId == itemId) return &e;
    }
    return nullptr;
}

const std::vector<PvpMilestoneDef>& GetPvpMilestoneDefs() noexcept {
    static const std::vector<PvpMilestoneDef> kMilestones = {
        {
            "pvp.milestone.t4_weapon",
            "竞技场首胜 · T4 角斗士 PvP 武器",
            "累计赢得 1 场竞技场胜利，免费领取本职业专属 T4 角斗士传奇 PvP 武器！",
            4, true, 1, 0
        },
        {
            "pvp.milestone.t4_armor",
            "角斗士新锐 · T4 套装 2 件核心防具",
            "累计赢得 3 场竞技场胜利（或最高评分 ≥ 1550），免费领取本职业 T4 头盔+胸甲（立即激活 2 件套韧性加成）！",
            4, false, 3, 1550
        },
        {
            "pvp.milestone.t5_weapon",
            "残酷决斗者 · T5 残酷角斗士 PvP 武器",
            "累计赢得 6 场竞技场胜利（或最高评分 ≥ 1650），免费领取本职业专属 T5 残酷角斗士神话 PvP 武器！",
            5, true, 6, 1650
        },
        {
            "pvp.milestone.t5_armor",
            "赛季角斗士 · T5 套装 2 件核心防具",
            "累计赢得 10 场竞技场胜利（或最高评分 ≥ 1750），免费领取本职业 T5 头盔+胸甲（立即激活神话 2 件套）！",
            5, false, 10, 1750
        },
    };
    return kMilestones;
}

std::vector<std::string> ResolveMilestoneRewardItems(std::string_view milestoneId, HeroClass heroClass) {
    const PvpMilestoneDef* def = nullptr;
    for (const auto& m : GetPvpMilestoneDefs()) {
        if (m.id == milestoneId) { def = &m; break; }
    }
    if (!def) return {};
    const char* prefix = (def->tier == 5) ? "merciless" : "gladiator";

    if (def->grantsWeapon) {
        switch (heroClass) {
            case HeroClass::Warrior:
            case HeroClass::Paladin:
                return {std::format("item.pvp.{}_greatsword", prefix)};
            case HeroClass::Hunter:
                return {std::format("item.pvp.{}_longbow", prefix)};
            case HeroClass::Shaman:
                return {std::format("item.pvp.{}_cleaver", prefix),
                        std::format("item.pvp.{}_totem_shield", prefix)};
            case HeroClass::Rogue:
                return {std::format("item.pvp.{}_shanker", prefix),
                        std::format("item.pvp.{}_shiv", prefix)};
            case HeroClass::Druid:
                return {std::format("item.pvp.{}_wildstaff", prefix)};
            case HeroClass::Mage:
            case HeroClass::Warlock:
            case HeroClass::Priest:
                return {std::format("item.pvp.{}_warstaff", prefix)};
            default:
                return {std::format("item.pvp.{}_greatsword", prefix)};
        }
    }

    const ArmorClass ac = HeroClassMaxArmor(heroClass);
    const char* armorKey = "plate";
    switch (ac) {
        case ArmorClass::Cloth:   armorKey = "cloth"; break;
        case ArmorClass::Leather: armorKey = "leather"; break;
        case ArmorClass::Mail:    armorKey = "mail"; break;
        case ArmorClass::Plate:
        default:                  armorKey = "plate"; break;
    }
    return {
        std::format("item.pvp.{}_{}_helm", prefix, armorKey),
        std::format("item.pvp.{}_{}_chest", prefix, armorKey),
    };
}

// ============================================================================
// Deterministic State Hashing
// ============================================================================

void MixPvpStateHash(uint64_t& h, const PvpDuelRecord& duel, const PvpMatchState& match) noexcept {
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    mix(static_cast<uint64_t>(duel.active ? 1u : 0u));
    mix(static_cast<uint64_t>(duel.phase));
    mix(duel.challenger.pack());
    mix(duel.target.pack());
    mix(static_cast<uint64_t>(duel.phaseRemainTicks));
    mix(static_cast<uint64_t>(duel.outOfBoundsTicks[0]));
    mix(static_cast<uint64_t>(duel.outOfBoundsTicks[1]));
    mix(static_cast<uint64_t>(duel.completedDuels));
    mix(static_cast<uint64_t>(duel.lastEndReason));

    mix(static_cast<uint64_t>(match.active ? 1u : 0u));
    mix(static_cast<uint64_t>(match.mode));
    mix(static_cast<uint64_t>(match.phase));
    mix(static_cast<uint64_t>(match.arenaMap));
    mix(static_cast<uint64_t>(match.gearNormalized ? 1u : 0u));
    mix(static_cast<uint64_t>(match.gatesOpen ? 1u : 0u));
    mix(static_cast<uint64_t>(match.phaseRemainTicks));
    mix(static_cast<uint64_t>(match.matchElapsedTicks));
    mix(static_cast<uint64_t>(match.shadowSightSpawnsCount));
    mix(static_cast<uint64_t>(match.nextShadowSightTick));
    mix(static_cast<uint64_t>(std::llround(match.dampeningRatio * 10000.0f)));
    for (int32_t sc : match.teamScore) mix(static_cast<uint64_t>(sc));
    mix(static_cast<uint64_t>(match.winnerTeam));
    mix(static_cast<uint64_t>(match.players.size()));
    for (const auto& p : match.players) {
        mix(static_cast<uint64_t>(p.playerId));
        mix(static_cast<uint64_t>(p.teamId));
        mix(p.heroHandle.pack());
        mix(static_cast<uint64_t>(p.isBot ? 1u : 0u));
        mix(static_cast<uint64_t>(p.ready ? 1u : 0u));
        mix(static_cast<uint64_t>(p.alive ? 1u : 0u));
        mix(static_cast<uint64_t>(p.kills));
        mix(static_cast<uint64_t>(p.deaths));
        mix(static_cast<uint64_t>(p.objectiveScore));
    }
}

void MixPvpRewardStateHash(uint64_t& h,
                           const std::array<PvpPlayerProfile, 8>& profiles,
                           const std::array<std::vector<std::string>, 8>& pendingRewards) noexcept {
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };
    auto mixStr = [&](std::string_view s) {
        mix(static_cast<uint64_t>(s.size()));
        for (unsigned char ch : s) mix(static_cast<uint64_t>(ch));
    };
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const auto& p = profiles[i];
        mix(static_cast<uint64_t>(p.honorPoints));
        mix(static_cast<uint64_t>(p.arenaRating));
        mix(static_cast<uint64_t>(p.peakArenaRating));
        mix(static_cast<uint64_t>(p.arenaWins));
        mix(static_cast<uint64_t>(p.arenaMatches));
        mix(static_cast<uint64_t>(p.duelWins));
        mix(static_cast<uint64_t>(p.claimedMilestones.size()));
        for (const auto& m : p.claimedMilestones) mixStr(m);
        mix(static_cast<uint64_t>(pendingRewards[i].size()));
        for (const auto& itemId : pendingRewards[i]) mixStr(itemId);
    }
}

// ============================================================================
// Entity Faction & PvP Context Queries
// ============================================================================

EntityHandle SimWorld::resolveHeroOwnerEntity(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return kInvalidEntity;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.isHero) return h;
    if (const auto* sl = registry_.try_get<SummonLifetimeComp>(e); sl && sl->ownerHero.valid()) {
        return sl->ownerHero;
    }
    if (const auto* tc = registry_.try_get<TotemComp>(e); tc && tc->ownerHero.valid()) {
        return tc->ownerHero;
    }
    return kInvalidEntity;
}

bool SimWorld::areEntitiesHostile(EntityHandle a, EntityHandle b) const {
    if (!a.valid() || !b.valid() || a == b) return false;
    entt::entity ea = resolveEntity(a);
    entt::entity eb = resolveEntity(b);
    if (ea == entt::null || eb == entt::null) return false;
    const auto& ida = registry_.get<UnitIdentityComp>(ea);
    const auto& idb = registry_.get<UnitIdentityComp>(eb);
    if (ida.dead || idb.dead) return false;
    if (isThirdPartyBlockedByDuel(a, b)) return false;
    if (isDuelPair(a, b)) return true;
    return alliance_.isEnemy(ida.owner, idb.owner);
}

bool SimWorld::areEntitiesAllied(EntityHandle a, EntityHandle b) const {
    if (!a.valid() || !b.valid()) return false;
    if (a == b) return true;
    entt::entity ea = resolveEntity(a);
    entt::entity eb = resolveEntity(b);
    if (ea == entt::null || eb == entt::null) return false;
    const auto& ida = registry_.get<UnitIdentityComp>(ea);
    const auto& idb = registry_.get<UnitIdentityComp>(eb);
    if (ida.dead || idb.dead) return false;
    if (isThirdPartyBlockedByDuel(a, b)) return false;
    if (isDuelPair(a, b)) return false;
    return ida.owner == idb.owner || alliance_.isAlly(ida.owner, idb.owner);
}

bool SimWorld::isDuelPair(EntityHandle a, EntityHandle b) const noexcept {
    if (!pvpDuel_.active || pvpDuel_.phase != PvpMatchPhase::Active) return false;
    if (!a.valid() || !b.valid() || a == b) return false;
    const EntityHandle ha = resolveHeroOwnerEntity(a);
    const EntityHandle hb = resolveHeroOwnerEntity(b);
    if (!ha.valid() || !hb.valid() || ha == hb) return false;
    return (ha == pvpDuel_.challenger && hb == pvpDuel_.target) ||
           (ha == pvpDuel_.target && hb == pvpDuel_.challenger);
}

bool SimWorld::isThirdPartyBlockedByDuel(EntityHandle actor, EntityHandle target) const {
    if (!pvpDuel_.active || pvpDuel_.phase != PvpMatchPhase::Active) return false;
    if (!actor.valid() || !target.valid() || actor == target) return false;
    const EntityHandle ha = resolveHeroOwnerEntity(actor);
    const EntityHandle hb = resolveHeroOwnerEntity(target);
    const bool actorInDuel = ha.valid() && (ha == pvpDuel_.challenger || ha == pvpDuel_.target);
    const bool targetInDuel = hb.valid() && (hb == pvpDuel_.challenger || hb == pvpDuel_.target);
    if (actorInDuel == targetInDuel) return false;
    if (targetInDuel && !actorInDuel) return true;
    const int32_t targetOwner = getUnitOwner(target);
    return isParticipantOwner(targetOwner);
}

bool SimWorld::isPvpDamageContext(EntityHandle source, EntityHandle target) const {
    if (!source.valid() || !target.valid() || source == target) return false;
    const EntityHandle srcHero = resolveHeroOwnerEntity(source);
    const EntityHandle tgtHero = resolveHeroOwnerEntity(target);
    if (!srcHero.valid() || !tgtHero.valid() || srcHero == tgtHero) return false;
    const int32_t srcOwner = getUnitOwner(srcHero);
    const int32_t tgtOwner = getUnitOwner(tgtHero);
    if (!isParticipantOwner(srcOwner) || !isParticipantOwner(tgtOwner)) return false;
    if (srcOwner == tgtOwner) return false;
    return isDuelPair(srcHero, tgtHero) || alliance_.isEnemy(srcOwner, tgtOwner);
}

bool SimWorld::isUnitInPvpCombat(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    if (pvpMatch_.active && pvpMatch_.phase == PvpMatchPhase::Active) return true;
    const EntityHandle hero = resolveHeroOwnerEntity(h);
    if (pvpDuel_.active && pvpDuel_.phase == PvpMatchPhase::Active &&
        hero.valid() && (hero == pvpDuel_.challenger || hero == pvpDuel_.target)) {
        return true;
    }
    const auto* st = registry_.try_get<StatsComp>(e);
    return st && st->isInPvpCombat(tick_, pvpBalance_.pvpCombatHoldTicks);
}

void SimWorld::markPvpCombatIfNeeded(EntityHandle source, EntityHandle target) {
    if (!isPvpDamageContext(source, target)) return;
    if (entt::entity te = resolveEntity(target); te != entt::null) {
        auto& tst = registry_.get<StatsComp>(te);
        tst.lastPvpCombatTick = tick_ + 1;
        tst.lastCombatTick = tick_ + 1;
    }
    if (entt::entity se = resolveEntity(source); se != entt::null) {
        auto& sst = registry_.get<StatsComp>(se);
        sst.lastPvpCombatTick = tick_ + 1;
        sst.lastCombatTick = tick_ + 1;
    }
    const EntityHandle srcHero = resolveHeroOwnerEntity(source);
    if (srcHero.valid() && srcHero != source) {
        if (entt::entity he = resolveEntity(srcHero); he != entt::null) {
            auto& hst = registry_.get<StatsComp>(he);
            hst.lastPvpCombatTick = tick_ + 1;
            hst.lastCombatTick = tick_ + 1;
        }
    }
    const EntityHandle tgtHero = resolveHeroOwnerEntity(target);
    if (tgtHero.valid() && tgtHero != target) {
        if (entt::entity he = resolveEntity(tgtHero); he != entt::null) {
            auto& hst = registry_.get<StatsComp>(he);
            hst.lastPvpCombatTick = tick_ + 1;
            hst.lastCombatTick = tick_ + 1;
        }
    }
}

float SimWorld::applyPvpHealingScale(EntityHandle healer, EntityHandle target, float rawHeal) const {
    if (rawHeal <= 0.0f) return 0.0f;
    if (isThirdPartyBlockedByDuel(healer, target)) return 0.0f;
    if (!isUnitInPvpCombat(target) && !isUnitInPvpCombat(healer)) return rawHeal;
    return rawHeal * ComputePvpHealMultiplier(pvpBalance_, pvpMatch_.dampeningRatio);
}

void SimWorld::setUnitResilience(EntityHandle h, float resilienceFraction) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    registry_.get<StatsComp>(e).resilience.setBase(std::clamp(resilienceFraction, 0.0f, 0.80f));
}

float SimWorld::getUnitResilience(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    return static_cast<float>(std::max(0.0, registry_.get<StatsComp>(e).resilience.value()));
}

float SimWorld::getPvpTrinketCooldownSec(EntityHandle hero) const {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return 0.0f;
    return static_cast<float>(std::max(0, registry_.get<StatsComp>(e).pvpTrinketCooldownTicks)) * kFixedDt;
}

bool SimWorld::hasShadowSight(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null && registry_.get<StatsComp>(e).pvpShadowSightTicks > 0;
}

float SimWorld::getShadowSightRemainSec(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    return static_cast<float>(std::max(0, registry_.get<StatsComp>(e).pvpShadowSightTicks)) * kFixedDt;
}

bool SimWorld::castPvpTrinket(EntityHandle hero) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero) return false;
    auto& st = registry_.get<StatsComp>(e);
    if (st.pvpTrinketCooldownTicks > 0 && !isCheatNoCooldown(id.owner)) {
        const Vec2 pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("徽章冷却中 ({:.0f}s)", static_cast<float>(st.pvpTrinketCooldownTicks) * kFixedDt),
                         pos.x, pos.y);
        return false;
    }

    auto& bl = registry_.get<BuffListComp>(e);
    int32_t removed = 0;
    for (auto it = bl.active.begin(); it != bl.active.end();) {
        const bool isCc = it->isStunned || it->isPolymorph || it->isRooted ||
                          it->isSilenced || it->isDisarmed || it->drCategory != DrCategory::None;
        if (isCc && it->isHarmful) {
            removeBuffModifiers(st, it->instanceId);
            it = bl.active.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    st.pvpTrinketCooldownTicks = isCheatNoCooldown(id.owner) ? 0 : std::max(30, pvpBalance_.trinketCooldownTicks);
    st.pvpCcImmuneTicks = std::max(st.pvpCcImmuneTicks, std::max(1, pvpBalance_.trinketCcImmunityTicks));
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    playSpellVfx("holy_light", pos.x, pos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.4f);
    showFloatingText(removed > 0 ? "角斗士徽章：解除控制!" : "角斗士徽章!", pos.x, pos.y);
    return true;
}

bool SimWorld::setPvpTeams(const std::vector<std::pair<int32_t, int32_t>>& playerTeams) {
    if (playerTeams.empty()) return false;
    std::vector<std::pair<int32_t, int32_t>> valid;
    valid.reserve(playerTeams.size());
    for (const auto& [pid, tid] : playerTeams) {
        if (!isParticipantOwner(pid)) continue;
        valid.emplace_back(pid, tid);
    }
    if (valid.empty()) return false;
    for (std::size_t i = 0; i < valid.size(); ++i) {
        for (std::size_t j = i + 1; j < valid.size(); ++j) {
            const int32_t pa = valid[i].first;
            const int32_t pb = valid[j].first;
            if (pa == pb) continue;
            const bool sameTeam = (valid[i].second > 0 && valid[i].second == valid[j].second);
            alliance_.setRelation(pa, pb,
                                  sameTeam ? AllianceState::Ally : AllianceState::Enemy,
                                  true, sameTeam, sameTeam);
        }
    }
    // Reassign map-placed neutral/hostile monsters authored under player slots 2..6 to owner 7
    // so multiplayer PvP participants never share ownership with overworld creeps.
    if (!pvpMatch_.active) {
        int32_t maxParticipant = 1;
        for (const auto& [pid, tid] : valid) maxParticipant = std::max(maxParticipant, pid);
        bool movedAny = false;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.isHero || !registry_.all_of<MonsterAIComp>(e)) continue;
            if (id.owner >= 2 && id.owner <= maxParticipant) {
                id.owner = 7;
                movedAny = true;
            }
        }
        if (movedAny) rebuildSpatialGrid();
    }
    invalidateFogOfWarCache();
    return true;
}

bool SimWorld::setPvpTeamsFromSpec(std::string_view spec) {
    std::vector<std::pair<int32_t, int32_t>> parsed;
    std::size_t pos = 0;
    while (pos < spec.size()) {
        std::size_t sep = spec.find(';', pos);
        std::string_view token = (sep == std::string_view::npos) ? spec.substr(pos) : spec.substr(pos, sep - pos);
        std::size_t colon = token.find(':');
        if (colon != std::string_view::npos) {
            try {
                const int32_t pid = std::stoi(std::string(token.substr(0, colon)));
                const int32_t tid = std::stoi(std::string(token.substr(colon + 1)));
                parsed.emplace_back(pid, tid);
            } catch (...) {
            }
        }
        if (sep == std::string_view::npos) break;
        pos = sep + 1;
    }
    return setPvpTeams(parsed);
}

// ============================================================================
// 1v1 Open-World Duel System
// ============================================================================

bool SimWorld::requestDuel(EntityHandle challenger, EntityHandle target) {
    if (pvpDuel_.active || pvpMatch_.active || dungeonState_.active) return false;
    if (!challenger.valid() || !target.valid() || challenger == target) return false;
    entt::entity ce = resolveEntity(challenger);
    entt::entity te = resolveEntity(target);
    if (ce == entt::null || te == entt::null) return false;
    const auto& cid = registry_.get<UnitIdentityComp>(ce);
    const auto& tid = registry_.get<UnitIdentityComp>(te);
    if (cid.dead || tid.dead || !cid.isHero || !tid.isHero) return false;
    if (!isParticipantOwner(cid.owner) || !isParticipantOwner(tid.owner)) return false;
    if (cid.owner == tid.owner) return false;
    if (registry_.get<StatsComp>(ce).isInCombat(tick_) || registry_.get<StatsComp>(te).isInCombat(tick_)) return false;

    const Vec2 pA = registry_.get<TransformComp>(ce).pos;
    const Vec2 pB = registry_.get<TransformComp>(te).pos;
    if (Vec2::distance(pA, pB) > pvpBalance_.duelMaxRequestDist) {
        showFloatingText("距离太远，无法发起决斗", pA.x, pA.y);
        return false;
    }

    pvpDuel_.active = true;
    pvpDuel_.phase = PvpMatchPhase::DuelPending;
    pvpDuel_.challenger = challenger;
    pvpDuel_.target = target;
    pvpDuel_.challengerOwner = cid.owner;
    pvpDuel_.targetOwner = tid.owner;
    pvpDuel_.allianceOverridden = false;
    pvpDuel_.flagPos = (pA + pB) * 0.5f;
    pvpDuel_.radius = pvpBalance_.duelRadius;
    pvpDuel_.flagInteractableId.clear();
    pvpDuel_.phaseRemainTicks = std::max(30, pvpBalance_.duelInviteTimeoutTicks);
    pvpDuel_.outOfBoundsTicks = {0, 0};

    showFloatingText("发起决斗邀请!", pA.x, pA.y);
    showFloatingText("收到决斗邀请!", pB.x, pB.y);
    return true;
}

bool SimWorld::respondDuel(int32_t responderPlayer, bool accept) {
    if (!pvpDuel_.active || pvpDuel_.phase != PvpMatchPhase::DuelPending) return false;
    if (responderPlayer != pvpDuel_.targetOwner) return false;

    if (!accept) {
        finishDuel(kInvalidEntity, pvpDuel_.target, DuelEndReason::Declined);
        return true;
    }

    entt::entity ce = resolveEntity(pvpDuel_.challenger);
    entt::entity te = resolveEntity(pvpDuel_.target);
    if (ce == entt::null || te == entt::null ||
        registry_.get<UnitIdentityComp>(ce).dead || registry_.get<UnitIdentityComp>(te).dead) {
        finishDuel(kInvalidEntity, kInvalidEntity, DuelEndReason::Invalidated);
        return false;
    }

    const Vec2 pA = registry_.get<TransformComp>(ce).pos;
    const Vec2 pB = registry_.get<TransformComp>(te).pos;
    pvpDuel_.flagPos = (pA + pB) * 0.5f;
    pvpDuel_.radius = pvpBalance_.duelRadius;
    pvpDuel_.phase = PvpMatchPhase::DuelCountdown;
    pvpDuel_.phaseRemainTicks = std::max(1, pvpBalance_.duelCountdownTicks);
    pvpDuel_.outOfBoundsTicks = {0, 0};

    pvpDuel_.flagInteractableId = std::format("pvp.duel_flag_{}", pvpDuel_.completedDuels + 1);
    InteractableDef flag;
    flag.id = pvpDuel_.flagInteractableId;
    flag.name = "决斗旗帜";
    flag.kind = InteractableKind::DuelFlag;
    flag.pos = pvpDuel_.flagPos;
    flag.radius = pvpDuel_.radius;
    flag.maxHp = 999999.0f;
    flag.hp = 999999.0f;
    flag.destroyed = false;
    flag.active = true;
    interactables_.push_back(std::move(flag));

    showFloatingText("决斗倒计时 3 秒!", pvpDuel_.flagPos.x, pvpDuel_.flagPos.y);
    return true;
}

bool SimWorld::forfeitDuel(int32_t player) {
    if (!pvpDuel_.active) return false;
    if (player != pvpDuel_.challengerOwner && player != pvpDuel_.targetOwner) return false;
    const bool challengerQuit = (player == pvpDuel_.challengerOwner);
    EntityHandle loser = challengerQuit ? pvpDuel_.challenger : pvpDuel_.target;
    EntityHandle winner = challengerQuit ? pvpDuel_.target : pvpDuel_.challenger;
    if (pvpDuel_.phase == PvpMatchPhase::DuelPending) {
        finishDuel(kInvalidEntity, loser, DuelEndReason::Declined);
    } else {
        finishDuel(winner, loser, DuelEndReason::Forfeit);
    }
    return true;
}

bool SimWorld::tryInterceptDuelLethalDamage(EntityHandle source, EntityHandle target) {
    if (!pvpDuel_.active || pvpDuel_.phase != PvpMatchPhase::Active) return false;
    if (!isDuelPair(source, target)) return false;
    if (target != pvpDuel_.challenger && target != pvpDuel_.target) return false;
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return false;
    registry_.get<StatsComp>(te).hp = 1.0f;
    const EntityHandle winner = (target == pvpDuel_.challenger) ? pvpDuel_.target : pvpDuel_.challenger;
    finishDuel(winner, target, DuelEndReason::Defeat);
    return true;
}

void SimWorld::finishDuel(EntityHandle winner, EntityHandle loser, DuelEndReason reason) {
    if (!pvpDuel_.active) return;

    const EntityHandle cH = pvpDuel_.challenger;
    const EntityHandle tH = pvpDuel_.target;
    const int32_t a = pvpDuel_.challengerOwner;
    const int32_t b = pvpDuel_.targetOwner;

    if (pvpDuel_.allianceOverridden &&
        a >= 0 && a < AllianceMatrix::kMaxPlayers &&
        b >= 0 && b < AllianceMatrix::kMaxPlayers && a != b) {
        alliance_.rel[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = pvpDuel_.prevRelAB;
        alliance_.rel[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)] = pvpDuel_.prevRelBA;
        alliance_.sharedVision[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = pvpDuel_.prevVisAB;
        alliance_.sharedVision[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)] = pvpDuel_.prevVisBA;
        alliance_.sharedExpGold[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)] = pvpDuel_.prevLootAB;
        alliance_.sharedExpGold[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)] = pvpDuel_.prevLootBA;
        invalidateFogOfWarCache();
    }

    if (!pvpDuel_.flagInteractableId.empty()) {
        interactables_.erase(
            std::remove_if(interactables_.begin(), interactables_.end(),
                           [&](const InteractableDef& inter) { return inter.id == pvpDuel_.flagInteractableId; }),
            interactables_.end());
    }

    auto cleanDuelist = [&](EntityHandle selfH, EntityHandle oppH) {
        entt::entity e = resolveEntity(selfH);
        if (e == entt::null) return;
        auto& st = registry_.get<StatsComp>(e);
        auto& bl = registry_.get<BuffListComp>(e);
        for (auto it = bl.active.begin(); it != bl.active.end();) {
            const EntityHandle srcHero = resolveHeroOwnerEntity(it->source);
            if (it->isHarmful && (it->source == oppH || srcHero == oppH)) {
                removeBuffModifiers(st, it->instanceId);
                it = bl.active.erase(it);
            } else {
                ++it;
            }
        }
        auto& cm = registry_.get<CombatComp>(e);
        if (cm.currentTarget == oppH || resolveHeroOwnerEntity(cm.currentTarget) == oppH) {
            cm.currentTarget = kInvalidEntity;
            cm.windupTicks = 0;
            cm.windupTarget = kInvalidEntity;
        }
        auto& ord = registry_.get<OrderComp>(e);
        if (ord.kind == OrderKind::AttackUnit &&
            (ord.targetUnit == oppH || resolveHeroOwnerEntity(ord.targetUnit) == oppH)) {
            ord.kind = OrderKind::Idle;
            ord.targetUnit = kInvalidEntity;
        }
        if (auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
            if (ch->targetUnit == oppH || resolveHeroOwnerEntity(ch->targetUnit) == oppH) {
                ch->active = false;
            }
        }
        st.lastPvpCombatTick = 0;
    };
    cleanDuelist(cH, tH);
    cleanDuelist(tH, cH);

    projectiles_.erase(
        std::remove_if(projectiles_.begin(), projectiles_.end(),
                       [&](const ProjectileEntity& p) {
                           const EntityHandle sh = resolveHeroOwnerEntity(p.source);
                           const EntityHandle th = resolveHeroOwnerEntity(p.target);
                           return (sh == cH && th == tH) || (sh == tH && th == cH);
                       }),
        projectiles_.end());

    groundZones_.erase(
        std::remove_if(groundZones_.begin(), groundZones_.end(),
                       [&](const ActiveGroundZone& z) {
                           if (z.isHealZone) return false;
                           const EntityHandle sh = resolveHeroOwnerEntity(z.caster);
                           return sh == cH || sh == tH;
                       }),
        groundZones_.end());

    const Vec2 announcePos = pvpDuel_.flagPos;
    pvpDuel_.active = false;
    pvpDuel_.phase = PvpMatchPhase::Idle;
    pvpDuel_.allianceOverridden = false;
    pvpDuel_.flagInteractableId.clear();
    pvpDuel_.phaseRemainTicks = 0;
    pvpDuel_.outOfBoundsTicks = {0, 0};
    pvpDuel_.lastWinner = winner;
    pvpDuel_.lastLoser = loser;
    pvpDuel_.lastEndReason = reason;
    ++pvpDuel_.completedDuels;

    if (reason == DuelEndReason::Defeat || reason == DuelEndReason::Forfeit || reason == DuelEndReason::OutOfBounds) {
        const char* reasonText = (reason == DuelEndReason::Defeat) ? "胜负已分!"
                               : (reason == DuelEndReason::Forfeit) ? "对手认输!"
                                                                    : "离开决斗圈判负!";
        // v50: Award PvP Honor for completed open-world duels (configurable in PvpRewardConfig)
        const int32_t winOwner = winner.valid() ? getUnitOwner(winner) : 0;
        const int32_t loseOwner = loser.valid() ? getUnitOwner(loser) : 0;
        const int32_t winH = std::max(0, pvpRewardConfig_.duelWinHonor);
        const int32_t loseH = std::max(0, pvpRewardConfig_.duelLossHonor);
        if (isParticipantOwner(winOwner)) {
            auto& wp = pvpProfiles_[static_cast<std::size_t>(winOwner)];
            wp.honorPoints += winH;
            ++wp.duelWins;
        }
        if (isParticipantOwner(loseOwner) && loseOwner != winOwner) {
            pvpProfiles_[static_cast<std::size_t>(loseOwner)].honorPoints += loseH;
        }
        showFloatingText(std::format("决斗结束：{} (+{} 荣誉)", reasonText, winH), announcePos.x, announcePos.y);
    } else if (reason == DuelEndReason::Declined) {
        showFloatingText("决斗邀请已取消", announcePos.x, announcePos.y);
    } else if (reason == DuelEndReason::Expired) {
        showFloatingText("决斗邀请已超时", announcePos.x, announcePos.y);
    }
}

// ============================================================================
// Phase 2: Arena Instance, Gear Normalization, Shadow Sight, Dampening & Bot AI
// ============================================================================

void SimWorld::applyArenaGearNormalization(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, StatsComp, EquipmentComp, InventoryComp>(e)) return;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (!id.isHero || id.dead) return;

    // 1. Normalize hero level to standard arena cap (default Lv.60).
    const int32_t targetLv = std::clamp(pvpBalance_.normalizedArenaLevel, 1, rules_.heroMaxLevel);
    if (getHeroLevel(h) > targetLv) {
        resetHeroLevel(h);
    }
    setHeroLevel(h, targetLv);

    // 2. Strip existing equipment & inventory so all combatants start from an identical gear template.
    for (int32_t i = 0; i < static_cast<int32_t>(EquipmentComp::kSlotCount); ++i) {
        unequipSlot(h, i);
    }
    if (auto* inv = registry_.try_get<InventoryComp>(e)) {
        for (auto& sl : inv->slots) {
            if (sl.has_value()) {
                applyItemModifiers(e, *sl, false);
                sl.reset();
            }
        }
    }

    // 3. Equip standardized ilvl-86 class 6pc set + iconic weapon(s) bypassing level/reputation gates.
    const std::string clsKey = HeroClassKey(id.heroClass);
    const ArenaNormKit* kit = &kArenaNormKits[0];
    for (const auto& cand : kArenaNormKits) {
        if (clsKey == cand.cls) {
            kit = &cand;
            break;
        }
    }
    {
        struct BypassGuard {
            bool& flag;
            bool prev;
            explicit BypassGuard(bool& f) : flag(f), prev(f) { flag = true; }
            ~BypassGuard() { flag = prev; }
        } guard(bypassEquipLevelCheck_);

        // Bypass reputation checks temporarily by ensuring standardized set pieces equip directly.
        if (kit->setId) {
            for (const auto& itemProto : bakedDb_.items()) {
                if (itemProto.setIdStr == kit->setId && itemProto.equipSlot != EquipSlot::None) {
                    equipItemDirect(h, itemProto.idStr);
                }
            }
        }
        if (kit->mainWeapon) equipItemDirect(h, kit->mainWeapon);
        if (kit->offWeapon) equipItemDirect(h, kit->offWeapon);
    }

    // Standard arena consumables & baseline resilience.
    giveItem(h, "item.base.potion_hp");
    giveItem(h, "item.base.potion_mp");
    setUnitResilience(h, pvpBalance_.normalizedArenaResilience);
    recomputeWeaponAndSetBonuses(e);
    recomputeDerivedAttributes(e);
    auto& st = registry_.get<StatsComp>(e);
    st.hp = static_cast<float>(st.maxHp.value());
    st.mana = (st.resourceType == ResourceType::Rage) ? 25.0f : static_cast<float>(st.maxMana.value());
    st.lastCombatTick = 0;
    st.lastPvpCombatTick = 0;
    st.pvpTrinketCooldownTicks = 0;
    st.pvpCcImmuneTicks = 0;
    st.pvpShadowSightTicks = 0;
}

bool SimWorld::enterPvpArena(PvpMode mode, PvpArenaMap arenaMap, bool normalizeGear, uint64_t seed) {
    if (pvpMatch_.active || pvpDuel_.active || dungeonState_.active) return false;
    if (mode != PvpMode::Arena1v1 && mode != PvpMode::Arena2v2 && mode != PvpMode::Arena3v3) return false;

    const int32_t teamSize = PvpArenaGenerator::TeamSizeForMode(mode);
    const bool useCustomArena = (arenaMap == PvpArenaMap::Custom && customPvpArena_.enabled &&
                                 terrain_.width() > 0 && terrain_.height() > 0);
    if (arenaMap == PvpArenaMap::Custom && !useCustomArena) {
        arenaMap = PvpArenaMap::FourPillars;
    }

    pvpSealedGateTiles_.clear();
    GeneratedArenaLayout layout;
    if (useCustomArena) {
        layout.terrain = terrain_;
        layout.interactables = interactables_;
        layout.weather = clock_.weather;
        layout.startHour = clock_.timeOfDay;
        layout.displayName = customPvpArena_.displayName.empty() ? "自定义竞技场" : customPvpArena_.displayName;
        layout.gateIds = customPvpArena_.gateIds;

        // Ensure configured prep-room gates are closed and seal tiles under them until openArenaGates().
        for (const auto& gid : layout.gateIds) {
            for (auto& inter : layout.interactables) {
                if (inter.id != gid) continue;
                inter.destroyed = false;
                inter.active = true;
                inter.hp = std::max(1.0f, inter.maxHp);
                inter.blocksPath = true;
                inter.blocksSight = true;
                const float r = std::max(0.8f, inter.radius);
                const int32_t cx = static_cast<int32_t>(std::floor(inter.pos.x));
                const int32_t cy = static_cast<int32_t>(std::floor(inter.pos.y));
                const int32_t ir = std::max(1, static_cast<int32_t>(std::ceil(r)));
                for (int32_t dy = -ir; dy <= ir; ++dy) {
                    for (int32_t dx = -ir; dx <= ir; ++dx) {
                        const int32_t tx = cx + dx;
                        const int32_t ty = cy + dy;
                        if (!layout.terrain.inBounds(tx, ty)) continue;
                        if (layout.terrain.cliffAt(tx, ty) > 0) continue;
                        const Vec2 tc{static_cast<float>(tx) + 0.5f, static_cast<float>(ty) + 0.5f};
                        if (Vec2::distance(tc, inter.pos) <= r + 0.35f) {
                            layout.terrain.setBlocked(tx, ty, true);
                            pvpSealedGateTiles_.emplace_back(tx, ty);
                        }
                    }
                }
            }
        }
        layout.terrain.rebuildWalkabilityFromCliffs();

        const float maxX = std::max(1.0f, layout.terrain.worldWidth() - 1.0f);
        const float maxY = std::max(1.0f, layout.terrain.worldHeight() - 1.0f);
        auto sanitizeSpawn = [&](Vec2 p) -> Vec2 {
            Vec2 c{std::clamp(p.x, 1.0f, maxX), std::clamp(p.y, 1.0f, maxY)};
            return layout.terrain.findNearestWalkable(c, 8, nullptr);
        };
        for (std::size_t i = 0; i < 3; ++i) {
            layout.team1Spawns[i] = sanitizeSpawn(customPvpArena_.team1Spawns[i]);
            layout.team2Spawns[i] = sanitizeSpawn(customPvpArena_.team2Spawns[i]);
        }
        for (std::size_t i = 0; i < 2; ++i) {
            layout.shadowSightPositions[i] = Vec2{
                std::clamp(customPvpArena_.shadowSightPositions[i].x, 1.0f, maxX),
                std::clamp(customPvpArena_.shadowSightPositions[i].y, 1.0f, maxY)
            };
        }
    } else {
        layout = PvpArenaGenerator::Generate(arenaMap, seed);
    }

    // 1. Snapshot entire overworld state (terrain, interactables, camps, waves, AI, alliance, AutoAI, heroes).
    overworld_ = OverworldBackup{};
    overworld_.valid = true;
    overworld_.terrain = terrain_;
    overworld_.playableRect = playableRect_;
    overworld_.interactables = interactables_;
    overworld_.creepCamps = creepCamps_;
    overworld_.waves = waves_;
    overworld_.aiPlayers = aiPlayers_;
    overworld_.weather = clock_.weather;
    overworld_.timeOfDay = clock_.timeOfDay;
    overworld_.heroPositions.clear();

    pvpPrevAlliance_ = alliance_;
    pvpHasAllianceBackup_ = true;
    pvpPrevHeroAutoAI_ = heroAutoAI_;
    pvpHeroBackups_.clear();

    // Capture full build snapshots of every living participant hero (main + companions) for lossless restore.
    struct HumanRosterEntry {
        int32_t owner = 1;
        int32_t teamId = 1;
        std::size_t backupIdx = 0;
        std::string classKey;
    };
    std::vector<HumanRosterEntry> humanMains;
    std::array<bool, 8> ownerHasMain{};
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isHero || !isParticipantOwner(id.owner)) continue;

        PvpOverworldHeroBackup bk;
        const auto* proto = bakedDb_.getUnit(id.protoIndex);
        bk.buildRec.owner = id.owner;
        bk.buildRec.protoId = proto ? proto->idStr : "unit.base.hero";
        bk.buildRec.heroClass = id.heroClass;
        bk.buildRec.level = getHeroLevel(h);
        bk.buildRec.isCompanion = id.isCompanion;
        bk.buildRec.companionStance = id.companionStance;
        if (const auto* hp = registry_.try_get<HeroProgressComp>(e)) bk.buildRec.progress = *hp;
        if (const auto* ab = registry_.try_get<AbilityBookComp>(e)) bk.buildRec.abilityBook = *ab;
        if (const auto* inv = registry_.try_get<InventoryComp>(e)) bk.buildRec.inventory = *inv;
        if (const auto* eq = registry_.try_get<EquipmentComp>(e)) bk.buildRec.equipment = *eq;
        if (const auto* tt = registry_.try_get<TalentTreeComp>(e)) bk.buildRec.talents = *tt;
        if (const auto* gc = registry_.try_get<GlyphComp>(e)) bk.buildRec.glyphs = *gc;
        if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) bk.buildRec.weaponSkills = *ws;
        bk.pos = registry_.get<TransformComp>(e).pos;
        const auto& st = registry_.get<StatsComp>(e);
        bk.hp = st.hp;
        bk.mana = st.mana;
        bk.resilience = static_cast<float>(st.resilience.base());
        bk.wasMainHero = !id.isCompanion;

        const std::size_t idx = pvpHeroBackups_.size();
        pvpHeroBackups_.push_back(std::move(bk));
        overworld_.heroPositions.push_back({h, pvpHeroBackups_.back().pos});

        if (!id.isCompanion && !ownerHasMain[static_cast<std::size_t>(id.owner)]) {
            ownerHasMain[static_cast<std::size_t>(id.owner)] = true;
            const int32_t team = (id.owner == 1 || pvpPrevAlliance_.isAlly(1, id.owner)) ? 1 : 2;
            std::string cls = HeroClassKey(id.heroClass);
            if (cls.empty() || cls == "none") cls = "warrior";
            humanMains.push_back({id.owner, team, idx, cls});
        }
    }

    // Remove all overworld units & transient combat state cleanly.
    for (EntityHandle h : liveHandlesSnapshot()) removeUnit(h);
    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    groundItems_.clear();
    pendingUnitRespawns_.clear();
    waves_.clear();
    aiPlayers_.clear();
    deadHeroes_.clear();
    corpses_.clear();
    activeDialogue_ = ActiveDialogueSession{};
    activeCinematic_ = ActiveCinematicState{};
    pendingVisualEvents_.clear();
    flowFieldCache_.clear();
    dynamicObstacleMarkedTiles_.clear();
    ++dynamicObstacleRevision_;
    heroAutoAI_.fill(false);

    // 2. Swap to generated arena terrain & interactables.
    terrain_ = std::move(layout.terrain);
    playableRect_ = Rect{0.0f, 0.0f, terrain_.worldWidth(), terrain_.worldHeight()};
    ++terrainRevision_;
    ++terrainPathingRevision_;
    navBridgeLinks_.clear();
    navMeshDirty_ = true;
    collisionSystem_.rebuildStaticColliders(terrain_);
    spatialGrid_.configure(terrain_.worldWidth(), terrain_.worldHeight(), 4.0f);
    fogOfWar_.assign(static_cast<std::size_t>(terrain_.width() * terrain_.height()), 0);
    fogVisibleTiles_.clear();
    invalidateFogOfWarCache();
    hasDynamicObstacleHash_ = false;
    lastDynamicObstacleHash_ = 0;

    interactables_ = std::move(layout.interactables);
    creepCamps_.clear();
    clock_.weather = layout.weather;
    setTimeOfDay(layout.startHour);

    // 3. Build balanced Team 1 & Team 2 rosters (fill missing slots with AI bots for single-player / partial lobbies).
    pvpMatch_ = PvpMatchState{};
    pvpMatch_.active = true;
    pvpMatch_.mode = mode;
    pvpMatch_.phase = PvpMatchPhase::Preparing;
    pvpMatch_.arenaMap = arenaMap;
    pvpMatch_.seed = seed;
    pvpMatch_.gearNormalized = normalizeGear;
    pvpMatch_.gatesOpen = false;
    pvpMatch_.displayName = layout.displayName;
    pvpMatch_.phaseRemainTicks = std::max(30, pvpBalance_.arenaPrepTicks);
    pvpMatch_.matchElapsedTicks = 0;
    pvpMatch_.maxMatchTicks = useCustomArena
                                  ? (30 * std::clamp(customPvpArena_.maxMatchSec, 60, 3600))
                                  : (30 * 600);
    pvpMatch_.dampeningRatio = 0.0f;
    pvpMatch_.shadowSightSpawnsCount = 0;
    pvpMatch_.nextShadowSightTick = std::max(30, static_cast<int32_t>(std::lround(pvpBalance_.shadowSightSpawnSec * kFixedTickHz)));
    pvpMatch_.shadowSightPositions = layout.shadowSightPositions;
    pvpMatch_.gateIds = std::move(layout.gateIds);
    pvpMatch_.team1Spawns = layout.team1Spawns;
    pvpMatch_.team2Spawns = layout.team2Spawns;

    std::array<bool, 7> usedOwner{};
    int32_t team1Count = 0;
    int32_t team2Count = 0;
    int32_t avgHumanLevel = 1;
    int32_t humanLvSum = 0;

    // Place human participants first.
    for (const auto& hm : humanMains) {
        int32_t assignedTeam = hm.teamId;
        if (assignedTeam == 1 && team1Count >= teamSize) assignedTeam = 2;
        if (assignedTeam == 2 && team2Count >= teamSize) assignedTeam = 1;
        if (assignedTeam == 1 && team1Count >= teamSize) continue;
        if (assignedTeam == 2 && team2Count >= teamSize) continue;

        usedOwner[static_cast<std::size_t>(hm.owner)] = true;
        const Vec2 sp = (assignedTeam == 1)
                            ? pvpMatch_.team1Spawns[static_cast<std::size_t>(team1Count++)]
                            : pvpMatch_.team2Spawns[static_cast<std::size_t>(team2Count++)];
        const auto& bk = pvpHeroBackups_[hm.backupIdx];
        EntityHandle heroH = (bk.buildRec.heroClass != HeroClass::None)
                                 ? spawnHeroClass(hm.owner, HeroClassKey(bk.buildRec.heroClass), sp.x, sp.y)
                                 : createUnit(hm.owner, bk.buildRec.protoId, sp.x, sp.y);
        if (heroH.valid()) {
            setHeroLevel(heroH, bk.buildRec.level);
            restoreHeroBuild(heroH, bk.buildRec);
            setUnitResilience(heroH, bk.resilience);
            if (normalizeGear) applyArenaGearNormalization(heroH);
            humanLvSum += getHeroLevel(heroH);
        }

        PvpPlayerRecord rec;
        rec.playerId = hm.owner;
        rec.teamId = assignedTeam;
        rec.heroHandle = heroH;
        rec.heroClass = hm.classKey;
        rec.isBot = false;
        rec.ready = false;
        rec.alive = heroH.valid();
        pvpMatch_.players.push_back(std::move(rec));
    }
    if (!pvpMatch_.players.empty()) {
        avgHumanLevel = std::max(1, humanLvSum / static_cast<int32_t>(pvpMatch_.players.size()));
    }

    // Backfill remaining slots on Team 1 and Team 2 with AI Bot heroes.
    auto allocBotOwner = [&]() -> int32_t {
        for (int32_t pid = 1; pid <= kMaxPvpParticipantOwner; ++pid) {
            if (!usedOwner[static_cast<std::size_t>(pid)]) {
                usedOwner[static_cast<std::size_t>(pid)] = true;
                return pid;
            }
        }
        return -1;
    };
    DeterministicRng botRng(seed ^ 0xA5A55A5A13572468ULL);
    int32_t botSeq = 0;
    auto spawnArenaBot = [&](int32_t teamId, Vec2 sp) {
        const int32_t pid = allocBotOwner();
        if (pid < 1) return;
        const std::size_t clsIdx = static_cast<std::size_t>((botSeq++ + botRng.nextInt(0, 5)) % 6);
        const char* clsKey = kArenaBotClasses[clsIdx];
        EntityHandle botH = spawnHeroClass(pid, clsKey, sp.x, sp.y);
        if (botH.valid()) {
            if (normalizeGear) {
                applyArenaGearNormalization(botH);
            } else {
                setHeroLevel(botH, avgHumanLevel);
            }
            autoSpendHeroPoints(botH);
        }
        PvpPlayerRecord rec;
        rec.playerId = pid;
        rec.teamId = teamId;
        rec.heroHandle = botH;
        rec.heroClass = clsKey;
        rec.isBot = true;
        rec.ready = true; // Bots are immediately ready
        rec.alive = botH.valid();
        pvpMatch_.players.push_back(std::move(rec));
    };

    while (team1Count < teamSize) {
        spawnArenaBot(1, pvpMatch_.team1Spawns[static_cast<std::size_t>(team1Count++)]);
    }
    while (team2Count < teamSize) {
        spawnArenaBot(2, pvpMatch_.team2Spawns[static_cast<std::size_t>(team2Count++)]);
    }

    // 4. Write exact Team 1 vs Team 2 alliance matrix.
    std::vector<std::pair<int32_t, int32_t>> teamPairs;
    teamPairs.reserve(pvpMatch_.players.size());
    for (const auto& p : pvpMatch_.players) {
        teamPairs.emplace_back(p.playerId, p.teamId);
    }
    setPvpTeams(teamPairs);

    // Face opposing spawn rooms.
    for (const auto& p : pvpMatch_.players) {
        if (!p.heroHandle.valid()) continue;
        setUnitFacing(p.heroHandle, (p.teamId == 1) ? (kPi * 0.5f) : (-kPi * 0.5f));
    }

    pvpBotThinkTimer_ = 0;
    rebuildSpatialGrid();
    rebuildDynamicObstacles();
    updateFogOfWar();
    showHudMessage(std::format("进入竞技场：{}（{}v{} · {}）准备倒计时 {:.0f} 秒",
                               pvpMatch_.displayName, teamSize, teamSize,
                               normalizeGear ? "公平属性模板" : "自由装备",
                               static_cast<float>(pvpMatch_.phaseRemainTicks) * kFixedDt),
                   4.0f);
    return true;
}

bool SimWorld::readyPvpMatch(int32_t player) {
    if (!pvpMatch_.active || pvpMatch_.phase != PvpMatchPhase::Preparing) return false;
    bool found = false;
    bool allReady = true;
    for (auto& p : pvpMatch_.players) {
        if (p.playerId == player) {
            p.ready = true;
            found = true;
        }
        if (!p.ready) allReady = false;
    }
    if (!found) return false;
    if (allReady && pvpMatch_.phaseRemainTicks > pvpBalance_.arenaReadyShortenTicks) {
        pvpMatch_.phaseRemainTicks = std::max(1, pvpBalance_.arenaReadyShortenTicks);
        showHudMessage("全员就绪！3 秒后开启竞技场大门！", 3.0f);
    }
    return true;
}

void SimWorld::openArenaGates() {
    if (pvpMatch_.gatesOpen) return;
    pvpMatch_.gatesOpen = true;
    for (auto& inter : interactables_) {
        if (std::find(pvpMatch_.gateIds.begin(), pvpMatch_.gateIds.end(), inter.id) != pvpMatch_.gateIds.end()) {
            inter.destroyed = true;
            inter.active = false;
            inter.hp = 0.0f;
        }
    }
    if (pvpMatch_.arenaMap == PvpArenaMap::Custom) {
        for (const auto& [tx, ty] : pvpSealedGateTiles_) {
            if (terrain_.inBounds(tx, ty)) terrain_.setBlocked(tx, ty, false);
        }
        pvpSealedGateTiles_.clear();
    } else {
        for (int32_t y = 20; y <= 24; ++y) {
            terrain_.setBlocked(11, y, false);
            terrain_.setBlocked(12, y, false);
            terrain_.setBlocked(43, y, false);
            terrain_.setBlocked(44, y, false);
        }
    }
    terrain_.rebuildWalkabilityFromCliffs();
    collisionSystem_.rebuildStaticColliders(terrain_);
    navMeshDirty_ = true;
    ++terrainPathingRevision_;
    hasDynamicObstacleHash_ = false;
    rebuildDynamicObstacles();
    showHudMessage("竞技场大门已开启！战斗开始！", 3.0f);
}

void SimWorld::spawnArenaShadowSightCrystals() {
    // Remove previous unpicked Shadow Sight crystals before spawning fresh pair.
    interactables_.erase(
        std::remove_if(interactables_.begin(), interactables_.end(),
                       [](const InteractableDef& inter) {
                           return inter.kind == InteractableKind::ShadowSightCrystal;
                       }),
        interactables_.end());

    for (std::size_t i = 0; i < 2; ++i) {
        InteractableDef cry;
        cry.id = std::format("pvp.shadow_sight_{}", i);
        cry.name = "暗影之眼水晶";
        cry.kind = InteractableKind::ShadowSightCrystal;
        cry.pos = pvpMatch_.shadowSightPositions[i];
        cry.radius = 1.6f;
        cry.maxHp = 999999.0f;
        cry.hp = 999999.0f;
        cry.destroyed = false;
        cry.active = true;
        interactables_.push_back(std::move(cry));
        playSpellVfx("arcane_explosion", pvpMatch_.shadowSightPositions[i].x, pvpMatch_.shadowSightPositions[i].y,
                     static_cast<int32_t>(DamageSchool::Shadow), 2.5f);
    }
    ++pvpMatch_.shadowSightSpawnsCount;
    const int32_t intervalTicks = std::max(30, static_cast<int32_t>(std::lround(pvpBalance_.shadowSightIntervalSec * kFixedTickHz)));
    pvpMatch_.nextShadowSightTick = pvpMatch_.matchElapsedTicks + intervalTicks;
    showHudMessage("暗影之眼水晶已在中场刷新！拾取可获得 15 秒反隐视野！", 3.5f);
}

bool SimWorld::interactPvpObjective(EntityHandle hero, std::string_view interactableId) {
    entt::entity he = resolveEntity(hero);
    if (he == entt::null) return false;
    const auto& hid = registry_.get<UnitIdentityComp>(he);
    if (hid.dead || !hid.isHero) return false;
    const Vec2 hpos = registry_.get<TransformComp>(he).pos;

    for (auto& inter : interactables_) {
        if (inter.destroyed || !inter.active) continue;
        if (!interactableId.empty() && inter.id != interactableId) continue;
        if (inter.kind == InteractableKind::ShadowSightCrystal) {
            const float reach = inter.radius + 1.5f;
            if (Vec2::distanceSq(hpos, inter.pos) > reach * reach) continue;
            inter.destroyed = true;
            inter.active = false;
            auto& st = registry_.get<StatsComp>(he);
            st.pvpShadowSightTicks = std::max(
                st.pvpShadowSightTicks,
                std::max(30, static_cast<int32_t>(std::lround(pvpBalance_.shadowSightDurationSec * kFixedTickHz))));
            for (auto& p : pvpMatch_.players) {
                if (p.heroHandle == hero) { ++p.objectiveScore; break; }
            }
            playSpellVfx("holy_light", hpos.x, hpos.y, static_cast<int32_t>(DamageSchool::Shadow), 2.8f);
            showFloatingText("暗影之眼! 反隐侦测 15s", hpos.x, hpos.y);
            return true;
        }
    }
    return false;
}

void SimWorld::onPvpArenaHeroKilled(EntityHandle victim, EntityHandle killer) {
    if (!pvpMatch_.active || pvpMatch_.phase != PvpMatchPhase::Active) return;

    const EntityHandle killerHero = resolveHeroOwnerEntity(killer);
    int32_t victimTeam = 0;
    for (auto& p : pvpMatch_.players) {
        if (p.heroHandle == victim) {
            p.alive = false;
            ++p.deaths;
            victimTeam = p.teamId;
        }
        if (killerHero.valid() && p.heroHandle == killerHero && p.heroHandle != victim) {
            ++p.kills;
            if (p.teamId >= 1 && p.teamId <= 2) {
                ++pvpMatch_.teamScore[static_cast<std::size_t>(p.teamId)];
            }
        }
    }
    if (victimTeam == 0) return;

    int32_t team1Alive = 0;
    int32_t team2Alive = 0;
    for (const auto& p : pvpMatch_.players) {
        if (!p.alive) continue;
        if (p.teamId == 1) ++team1Alive;
        else if (p.teamId == 2) ++team2Alive;
    }

    if (team1Alive == 0 && team2Alive == 0) {
        settlePvpArenaMatch(0, "双方同归于尽");
    } else if (team2Alive == 0) {
        settlePvpArenaMatch(1, "蓝队击溃红队全员");
    } else if (team1Alive == 0) {
        settlePvpArenaMatch(2, "红队击溃蓝队全员");
    }
}

void SimWorld::settlePvpArenaMatch(int32_t winnerTeam, std::string_view reason) {
    if (!pvpMatch_.active || pvpMatch_.phase == PvpMatchPhase::Settling) return;
    pvpMatch_.phase = PvpMatchPhase::Settling;
    pvpMatch_.winnerTeam = winnerTeam;
    pvpMatch_.endReason = std::string(reason);
    pvpMatch_.phaseRemainTicks = 30 * 15; // 15s scoreboard review window (player may call leavePvpMatch anytime)

    for (auto& p : pvpMatch_.players) {
        if (winnerTeam == 0) {
            p.honorGained = std::max(0, pvpRewardConfig_.arenaDrawHonor);
            p.ratingDelta = 0;
        } else if (p.teamId == winnerTeam) {
            p.honorGained = std::max(0, pvpRewardConfig_.arenaWinHonor);
            p.ratingDelta = pvpRewardConfig_.arenaWinRating;
        } else {
            p.honorGained = std::max(0, pvpRewardConfig_.arenaLossHonor);
            p.ratingDelta = pvpRewardConfig_.arenaLossRating;
        }
        // v50: Persist Honor, Arena Rating, Peak Rating & Win Count for human participants
        if (!p.isBot && isParticipantOwner(p.playerId)) {
            auto& prof = pvpProfiles_[static_cast<std::size_t>(p.playerId)];
            prof.honorPoints = std::max(0, prof.honorPoints + p.honorGained);
            prof.arenaRating = std::max(0, prof.arenaRating + p.ratingDelta);
            prof.peakArenaRating = std::max(prof.peakArenaRating, prof.arenaRating);
            ++prof.arenaMatches;
            if (winnerTeam != 0 && p.teamId == winnerTeam) {
                ++prof.arenaWins;
            }
        }
        // Halt active combat orders cleanly on settlement.
        if (p.heroHandle.valid() && isUnitAlive(p.heroHandle)) {
            orderStop(p.heroHandle);
            if (entt::entity e = resolveEntity(p.heroHandle); e != entt::null) {
                if (auto* ch = registry_.try_get<ChannelingComp>(e)) ch->active = false;
            }
        }
    }
    projectiles_.clear();
    groundZones_.clear();

    const char* winText = (winnerTeam == 1) ? "蓝队获胜" : (winnerTeam == 2 ? "红队获胜" : "平局");
    showHudMessage(std::format("竞技场结算：{}（{}）", winText, pvpMatch_.endReason), 5.0f);
}

bool SimWorld::leavePvpMatch() {
    if (!pvpMatch_.active) return false;

    // 1. Remove all arena units & transient effects.
    for (EntityHandle h : liveHandlesSnapshot()) removeUnit(h);
    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    groundItems_.clear();
    pendingUnitRespawns_.clear();
    deadHeroes_.clear();
    corpses_.clear();
    activeDialogue_ = ActiveDialogueSession{};
    activeCinematic_ = ActiveCinematicState{};
    pendingVisualEvents_.clear();
    flowFieldCache_.clear();
    dynamicObstacleMarkedTiles_.clear();
    ++dynamicObstacleRevision_;

    // 2. Restore overworld terrain, systems, alliance matrix & AutoAI flags.
    if (overworld_.valid) {
        terrain_ = overworld_.terrain;
        playableRect_ = (overworld_.playableRect.maxX > overworld_.playableRect.minX &&
                         overworld_.playableRect.maxY > overworld_.playableRect.minY)
                            ? overworld_.playableRect
                            : Rect{0.0f, 0.0f, terrain_.worldWidth(), terrain_.worldHeight()};
        ++terrainRevision_;
        ++terrainPathingRevision_;
        navBridgeLinks_.clear();
        navMeshDirty_ = true;
        collisionSystem_.rebuildStaticColliders(terrain_);
        spatialGrid_.configure(terrain_.worldWidth(), terrain_.worldHeight(), 4.0f);
        fogOfWar_.assign(static_cast<std::size_t>(terrain_.width() * terrain_.height()), 0);
        fogVisibleTiles_.clear();
        invalidateFogOfWarCache();
        hasDynamicObstacleHash_ = false;
        lastDynamicObstacleHash_ = 0;

        interactables_ = overworld_.interactables;
        creepCamps_ = overworld_.creepCamps;
        waves_ = overworld_.waves;
        aiPlayers_ = overworld_.aiPlayers;
        clock_.weather = overworld_.weather;
        setTimeOfDay(overworld_.timeOfDay);
    }

    if (pvpHasAllianceBackup_) {
        alliance_ = pvpPrevAlliance_;
        pvpHasAllianceBackup_ = false;
    }
    heroAutoAI_ = pvpPrevHeroAutoAI_;
    pvpMatch_ = PvpMatchState{};

    // 3. Respawn overworld map units (skipping player hero placements, which we restore atomically below).
    if (overworld_.valid) {
        spawnPlacedUnitsFromTerrain(true);
    }

    // 4. Atomically restore every backed-up player hero to exact pre-arena level, gear, bag, talents, glyphs, resilience & position.
    for (const auto& bk : pvpHeroBackups_) {
        Vec2 restorePos = bk.pos;
        if (terrain_.worldWidth() > 0.0f) {
            restorePos = terrain_.findNearestWalkable(restorePos, 6, nullptr);
        }
        EntityHandle restored = (bk.buildRec.heroClass != HeroClass::None)
                                    ? spawnHeroClass(bk.buildRec.owner, HeroClassKey(bk.buildRec.heroClass), restorePos.x, restorePos.y)
                                    : createUnit(bk.buildRec.owner, bk.buildRec.protoId, restorePos.x, restorePos.y);
        if (!restored.valid()) continue;
        if (entt::entity re = resolveEntity(restored); re != entt::null) {
            auto& rid = registry_.get<UnitIdentityComp>(re);
            rid.isCompanion = bk.buildRec.isCompanion;
            rid.companionStance = bk.buildRec.companionStance;
            const int32_t targetLv = std::clamp(bk.buildRec.level, 1, rules_.heroMaxLevel);
            while (getHeroLevel(restored) < targetLv) {
                const auto& hpComp = registry_.get<HeroProgressComp>(re);
                addHeroExpRaw(restored, std::max(1, hpComp.expToNext - hpComp.exp), rules_.heroMaxLevel);
            }
            restoreHeroBuild(restored, bk.buildRec);
            // Re-apply passive modifiers for non-equipment bag items (restoreHeroBuild preserves slots).
            if (const auto* inv = registry_.try_get<InventoryComp>(re)) {
                for (const auto& sl : inv->slots) {
                    if (!sl.has_value()) continue;
                    const auto* ip = bakedDb_.getItemById(ProtoId(sl->itemId));
                    if (ip && ip->equipSlot == EquipSlot::None) {
                        applyItemModifiers(re, *sl, true);
                    }
                }
            }
            setUnitResilience(restored, bk.resilience);
            recomputeDerivedAttributes(re);
            auto& st = registry_.get<StatsComp>(re);
            st.hp = std::clamp(bk.hp, 1.0f, static_cast<float>(st.maxHp.value()));
            st.mana = std::clamp(bk.mana, 0.0f, static_cast<float>(st.maxMana.value()));
            st.lastCombatTick = 0;
            st.lastPvpCombatTick = 0;
            st.pvpTrinketCooldownTicks = 0;
            st.pvpCcImmuneTicks = 0;
            st.pvpShadowSightTicks = 0;
            registry_.get<TransformComp>(re).pos = bk.pos;
        }
    }

    pvpHeroBackups_.clear();
    pvpSealedGateTiles_.clear();
    overworld_ = OverworldBackup{};

    // v50: Deliver any PvP T4/T5 rewards claimed while inside the arena onto restored overworld heroes.
    for (int32_t pid = 1; pid <= kMaxPvpParticipantOwner; ++pid) {
        auto& pend = pvpPendingRewardItems_[static_cast<std::size_t>(pid)];
        if (pend.empty()) continue;
        EntityHandle hero = getMainHero(pid);
        if (!hero.valid()) continue;
        int32_t delivered = 0;
        Vec2 hpos{24.0f, 24.0f};
        if (entt::entity he = resolveEntity(hero); he != entt::null) {
            hpos = registry_.get<TransformComp>(he).pos;
        }
        for (const auto& itemId : pend) {
            if (!bakedDb_.getItemById(ProtoId(itemId))) continue;
            if (!giveItem(hero, itemId)) {
                spawnGroundItem(itemId, hpos.x, hpos.y, false);
            }
            ++delivered;
        }
        pend.clear();
        if (delivered > 0) {
            showHudMessage(std::format("已发放 {} 件 PvP 套装/武器奖励至背包！", delivered), 4.0f);
        }
    }

    rebuildSpatialGrid();
    rebuildDynamicObstacles();
    updateFogOfWar();
    showHudMessage("已离开竞技场，返回主世界并还原原始装备。", 3.0f);
    return true;
}

// ============================================================================
// v50: PvP T4/T5 Honor Exchange & Milestone Reward Delivery
// ============================================================================

const std::vector<PvpRewardEntry>& SimWorld::activePvpRewardCatalog() const noexcept {
    return pvpRewardConfig_.customizeCatalog ? pvpRewardConfig_.catalog : GetPvpRewardCatalog();
}

const std::vector<PvpMilestoneDef>& SimWorld::activePvpMilestones() const noexcept {
    return pvpRewardConfig_.customizeMilestones ? pvpRewardConfig_.milestones : GetPvpMilestoneDefs();
}

std::vector<std::string> SimWorld::resolveMilestoneItemsForHero(std::string_view milestoneId, HeroClass hc) const {
    const PvpMilestoneDef* def = nullptr;
    for (const auto& m : activePvpMilestones()) {
        if (m.id == milestoneId) { def = &m; break; }
    }
    if (!def) return {};
    if (!def->customItemIds.empty()) return def->customItemIds;
    const char* prefix = (def->tier == 5) ? "merciless" : "gladiator";
    if (def->grantsWeapon) {
        switch (hc) {
            case HeroClass::Warrior:
            case HeroClass::Paladin:
                return {std::format("item.pvp.{}_greatsword", prefix)};
            case HeroClass::Hunter:
                return {std::format("item.pvp.{}_longbow", prefix)};
            case HeroClass::Shaman:
                return {std::format("item.pvp.{}_cleaver", prefix),
                        std::format("item.pvp.{}_totem_shield", prefix)};
            case HeroClass::Rogue:
                return {std::format("item.pvp.{}_shanker", prefix),
                        std::format("item.pvp.{}_shiv", prefix)};
            case HeroClass::Druid:
                return {std::format("item.pvp.{}_wildstaff", prefix)};
            case HeroClass::Mage:
            case HeroClass::Warlock:
            case HeroClass::Priest:
                return {std::format("item.pvp.{}_warstaff", prefix)};
            default:
                return {std::format("item.pvp.{}_greatsword", prefix)};
        }
    }
    const ArmorClass ac = HeroClassMaxArmor(hc);
    const char* armorKey = "plate";
    switch (ac) {
        case ArmorClass::Cloth:   armorKey = "cloth"; break;
        case ArmorClass::Leather: armorKey = "leather"; break;
        case ArmorClass::Mail:    armorKey = "mail"; break;
        case ArmorClass::Plate:
        default:                  armorKey = "plate"; break;
    }
    return {
        std::format("item.pvp.{}_{}_helm", prefix, armorKey),
        std::format("item.pvp.{}_{}_chest", prefix, armorKey),
    };
}

const PvpPlayerProfile& SimWorld::pvpProfile(int32_t player) const noexcept {
    static const PvpPlayerProfile kEmpty{};
    if (player < 0 || player >= 8) return kEmpty;
    return pvpProfiles_[static_cast<std::size_t>(player)];
}

void SimWorld::addPvpHonor(int32_t player, int32_t delta) {
    if (player < 0 || player >= 8) return;
    auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    prof.honorPoints = std::max(0, prof.honorPoints + delta);
}

void SimWorld::setPvpRating(int32_t player, int32_t rating) {
    if (player < 0 || player >= 8) return;
    auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    prof.arenaRating = std::max(0, rating);
    prof.peakArenaRating = std::max(prof.peakArenaRating, prof.arenaRating);
}

void SimWorld::addPvpWins(int32_t player, int32_t delta) {
    if (player < 0 || player >= 8 || delta == 0) return;
    auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    prof.arenaWins = std::max(0, prof.arenaWins + delta);
    prof.arenaMatches = std::max(prof.arenaMatches, prof.arenaWins);
}

void SimWorld::resetPvpProfile(int32_t player) {
    if (player < 0 || player >= 8) return;
    pvpProfiles_[static_cast<std::size_t>(player)] = PvpPlayerProfile{};
    pvpPendingRewardItems_[static_cast<std::size_t>(player)].clear();
}

const std::vector<std::string>& SimWorld::pendingPvpRewardItems(int32_t player) const noexcept {
    static const std::vector<std::string> kEmpty;
    if (player < 0 || player >= 8) return kEmpty;
    return pvpPendingRewardItems_[static_cast<std::size_t>(player)];
}

bool SimWorld::canClaimPvpReward(int32_t player, std::string_view itemId, std::string* outReason) const {
    if (player < 1 || player >= 8) {
        if (outReason) *outReason = "无效玩家";
        return false;
    }
    const PvpRewardEntry* entry = nullptr;
    for (const auto& cand : activePvpRewardCatalog()) {
        if (cand.itemId == itemId) { entry = &cand; break; }
    }
    if (!entry) {
        if (outReason) *outReason = "该物品不在 PvP 奖励目录中";
        return false;
    }
    if (!bakedDb_.getItemById(ProtoId(entry->itemId))) {
        if (outReason) *outReason = "装备原型未加载";
        return false;
    }
    const auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    if (entry->minRating > 0 && prof.peakArenaRating < entry->minRating &&
        (entry->minWinsUnlock <= 0 || prof.arenaWins < entry->minWinsUnlock)) {
        if (outReason) {
            *outReason = std::format("需要竞技场历史最高评分 ≥ {}（或累计 {} 胜）",
                                     entry->minRating, entry->minWinsUnlock);
        }
        return false;
    }
    if (prof.honorPoints < entry->honorCost) {
        if (outReason) {
            *outReason = std::format("荣誉点数不足（需要 {}，当前 {}）", entry->honorCost, prof.honorPoints);
        }
        return false;
    }
    return true;
}

bool SimWorld::claimPvpReward(int32_t player, std::string_view itemId, std::string* outReason) {
    if (!canClaimPvpReward(player, itemId, outReason)) return false;
    const PvpRewardEntry* entry = nullptr;
    for (const auto& cand : activePvpRewardCatalog()) {
        if (cand.itemId == itemId) { entry = &cand; break; }
    }
    if (!entry) return false;
    auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    prof.honorPoints -= entry->honorCost;

    const auto* ip = bakedDb_.getItemById(ProtoId(entry->itemId));
    const std::string itemName = ip ? bakedDb_.stringTable().lookup(ip->nameKey) : entry->itemId;

    if (pvpMatch_.active) {
        pvpPendingRewardItems_[static_cast<std::size_t>(player)].push_back(entry->itemId);
        showHudMessage(std::format("已兑换 PvP 奖励「{}」（离开竞技场后自动发放到背包）", itemName), 4.0f);
        return true;
    }

    EntityHandle hero = getMainHero(player);
    if (!hero.valid()) {
        pvpPendingRewardItems_[static_cast<std::size_t>(player)].push_back(entry->itemId);
        showHudMessage(std::format("已兑换 PvP 奖励「{}」（已存入暂存箱）", itemName), 3.5f);
        return true;
    }
    Vec2 hpos{24.0f, 24.0f};
    if (entt::entity he = resolveEntity(hero); he != entt::null) {
        hpos = registry_.get<TransformComp>(he).pos;
    }
    if (!giveItem(hero, entry->itemId)) {
        spawnGroundItem(entry->itemId, hpos.x, hpos.y, false);
        showFloatingText(std::format("背包已满，{} 掉落于脚下", itemName), hpos.x, hpos.y);
    } else {
        showFloatingText(std::format("获得 PvP 奖励: {}!", itemName), hpos.x, hpos.y);
    }
    showHudMessage(std::format("荣誉兑换成功：{}（剩余 {} 荣誉）", itemName, prof.honorPoints), 3.5f);
    return true;
}

bool SimWorld::isPvpMilestoneUnlocked(int32_t player, std::string_view milestoneId) const {
    if (player < 1 || player >= 8) return false;
    const PvpMilestoneDef* def = nullptr;
    for (const auto& m : activePvpMilestones()) {
        if (m.id == milestoneId) { def = &m; break; }
    }
    if (!def) return false;
    const auto& prof = pvpProfiles_[static_cast<std::size_t>(player)];
    const bool byWins = (def->reqWins > 0 && prof.arenaWins >= def->reqWins);
    const bool byRating = (def->reqRating > 0 && prof.peakArenaRating >= def->reqRating);
    return byWins || byRating;
}

bool SimWorld::isPvpMilestoneClaimed(int32_t player, std::string_view milestoneId) const {
    if (player < 1 || player >= 8) return false;
    const auto& claimed = pvpProfiles_[static_cast<std::size_t>(player)].claimedMilestones;
    return std::find(claimed.begin(), claimed.end(), milestoneId) != claimed.end();
}

bool SimWorld::claimPvpMilestone(int32_t player, std::string_view milestoneId, std::string* outReason) {
    if (player < 1 || player >= 8) {
        if (outReason) *outReason = "无效玩家";
        return false;
    }
    const PvpMilestoneDef* def = nullptr;
    for (const auto& m : activePvpMilestones()) {
        if (m.id == milestoneId) { def = &m; break; }
    }
    if (!def) {
        if (outReason) *outReason = "未知里程碑奖励";
        return false;
    }
    if (isPvpMilestoneClaimed(player, milestoneId)) {
        if (outReason) *outReason = "该里程碑奖励已领取";
        return false;
    }
    if (!isPvpMilestoneUnlocked(player, milestoneId)) {
        if (outReason) {
            if (def->reqRating > 0) {
                *outReason = std::format("尚未达成：需累计 {} 胜或最高评分 ≥ {}", def->reqWins, def->reqRating);
            } else {
                *outReason = std::format("尚未达成：需累计赢得 {} 场竞技场胜利", def->reqWins);
            }
        }
        return false;
    }

    // Determine player hero class (prefer live main hero, fallback to backed-up overworld hero).
    HeroClass hc = HeroClass::Warrior;
    EntityHandle hero = getMainHero(player);
    if (hero.valid()) {
        if (entt::entity he = resolveEntity(hero); he != entt::null) {
            hc = registry_.get<UnitIdentityComp>(he).heroClass;
        }
    } else {
        for (const auto& bk : pvpHeroBackups_) {
            if (bk.buildRec.owner == player && bk.wasMainHero) {
                hc = bk.buildRec.heroClass;
                break;
            }
        }
    }

    const std::vector<std::string> items = resolveMilestoneItemsForHero(milestoneId, hc);
    if (items.empty()) {
        if (outReason) *outReason = "未解析到奖励装备";
        return false;
    }

    auto& claimed = pvpProfiles_[static_cast<std::size_t>(player)].claimedMilestones;
    claimed.push_back(def->id);
    std::sort(claimed.begin(), claimed.end());

    if (pvpMatch_.active || !hero.valid()) {
        auto& pend = pvpPendingRewardItems_[static_cast<std::size_t>(player)];
        for (const auto& iid : items) pend.push_back(iid);
        showHudMessage(std::format("已领取「{}」（离开竞技场后自动发放到背包）", def->titleZh), 4.0f);
        return true;
    }

    Vec2 hpos{24.0f, 24.0f};
    if (entt::entity he = resolveEntity(hero); he != entt::null) {
        hpos = registry_.get<TransformComp>(he).pos;
    }
    for (const auto& iid : items) {
        if (!bakedDb_.getItemById(ProtoId(iid))) continue;
        if (!giveItem(hero, iid)) {
            spawnGroundItem(iid, hpos.x, hpos.y, false);
        }
    }
    showFloatingText(std::format("领取赛季奖励: {}!", def->titleZh), hpos.x, hpos.y);
    showHudMessage(std::format("已领取赛季里程碑奖励：{}（共 {} 件）", def->titleZh, items.size()), 4.0f);
    return true;
}

void SimWorld::updatePvpBotAI() {
    if (!pvpMatch_.active || pvpMatch_.phase != PvpMatchPhase::Active) return;
    if (pvpBotThinkTimer_ > 0) {
        --pvpBotThinkTimer_;
        return;
    }
    pvpBotThinkTimer_ = 10; // Think at 3Hz (every 0.33s)

    for (const auto& p : pvpMatch_.players) {
        if (!p.isBot || !p.alive || !p.heroHandle.valid()) continue;
        entt::entity be = resolveEntity(p.heroHandle);
        if (be == entt::null) continue;
        const auto& bid = registry_.get<UnitIdentityComp>(be);
        if (bid.dead) continue;
        const auto& bst = registry_.get<StatsComp>(be);
        const auto& bbl = registry_.get<BuffListComp>(be);
        const Vec2 bpos = registry_.get<TransformComp>(be).pos;
        const float selfHpRatio = bst.hp / std::max(1.0f, static_cast<float>(bst.maxHp.value()));

        // 1. Defensive Gladiator Medallion usage when hard-CC'd under pressure.
        const bool hardCcd = bbl.isStunned() || bbl.isPolymorphed() || bbl.isSilenced() || bbl.isRooted();
        if (hardCcd && selfHpRatio < 0.65f && bst.pvpTrinketCooldownTicks <= 0) {
            castPvpTrinket(p.heroHandle);
        }
        if (bbl.isStunned() || bbl.isPolymorphed()) continue;

        // 2. Score visible hostile players (respecting stealth detection — no AI wallhack!).
        EntityHandle bestEnemy = kInvalidEntity;
        Vec2 bestPos{};
        float bestScore = -1e9f;
        float bestDist = 1e9f;

        for (const auto& opp : pvpMatch_.players) {
            if (!opp.alive || opp.teamId == p.teamId || !opp.heroHandle.valid()) continue;
            if (!canPlayerSeeUnit(p.playerId, opp.heroHandle)) continue;
            entt::entity oe = resolveEntity(opp.heroHandle);
            if (oe == entt::null || registry_.get<UnitIdentityComp>(oe).dead) continue;
            const Vec2 opos = registry_.get<TransformComp>(oe).pos;
            const auto& ost = registry_.get<StatsComp>(oe);
            const float ohpRatio = ost.hp / std::max(1.0f, static_cast<float>(ost.maxHp.value()));
            const float dist = Vec2::distance(bpos, opos);

            float score = 50.0f - dist * 1.2f;
            if (ohpRatio < 0.35f) score += 110.0f;
            else score += (1.0f - ohpRatio) * 45.0f;
            if (heroSpecRole(oe) == CompanionRole::Healer) score += 45.0f;
            if (const auto* och = registry_.try_get<ChannelingComp>(oe); och && och->active) score += 35.0f;
            if (hasCombatLineOfSight(bpos, opos, bid.movementType)) score += 18.0f;

            if (score > bestScore) {
                bestScore = score;
                bestEnemy = opp.heroHandle;
                bestPos = opos;
                bestDist = dist;
            }
        }

        if (!bestEnemy.valid()) {
            // No visible enemy (likely stealthed): seek active Shadow Sight crystal, else patrol center.
            Vec2 goal{28.0f, 22.0f};
            for (const auto& inter : interactables_) {
                if (inter.kind == InteractableKind::ShadowSightCrystal && !inter.destroyed && inter.active) {
                    goal = inter.pos;
                    break;
                }
            }
            if (Vec2::distance(bpos, goal) > 1.8f) {
                orderMoveTo(p.heroHandle, goal.x, goal.y);
            }
            continue;
        }

        // 3. Opportunistic ability cast + focus attack.
        autoCastHeroAbilities(p.heroHandle, be, bestEnemy, bestPos, bestDist);
        const auto* ch = registry_.try_get<ChannelingComp>(be);
        if (!ch || !ch->active) {
            const auto& ord = registry_.get<OrderComp>(be);
            if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != bestEnemy) {
                orderAttackUnit(p.heroHandle, bestEnemy);
            }
        }
    }
}

void SimWorld::updatePvpArenaMatch() {
    if (!pvpMatch_.active) return;

    if (pvpMatch_.phase == PvpMatchPhase::Preparing) {
        // Free full recovery inside preparation room.
        for (const auto& p : pvpMatch_.players) {
            if (!p.heroHandle.valid()) continue;
            if (entt::entity e = resolveEntity(p.heroHandle); e != entt::null) {
                auto& st = registry_.get<StatsComp>(e);
                st.hp = static_cast<float>(st.maxHp.value());
                if (st.resourceType == ResourceType::Mana) {
                    st.mana = static_cast<float>(st.maxMana.value());
                }
                st.lastCombatTick = 0;
                st.lastPvpCombatTick = 0;
            }
        }
        if (--pvpMatch_.phaseRemainTicks <= 0) {
            openArenaGates();
            pvpMatch_.phase = PvpMatchPhase::Active;
            pvpMatch_.phaseRemainTicks = 0;
            pvpMatch_.matchElapsedTicks = 0;
        }
        return;
    }

    if (pvpMatch_.phase == PvpMatchPhase::Active) {
        ++pvpMatch_.matchElapsedTicks;

        // 1. Dampening escalation after dampeningStartSec (e.g. 180s -> +2% every 10s, cap 80%).
        const float elapsedSec = static_cast<float>(pvpMatch_.matchElapsedTicks) * kFixedDt;
        if (elapsedSec >= pvpBalance_.dampeningStartSec && pvpBalance_.dampeningStepSec > 0.1f) {
            const int32_t steps = 1 + static_cast<int32_t>(
                std::floor((elapsedSec - pvpBalance_.dampeningStartSec) / pvpBalance_.dampeningStepSec));
            const float newDamp = std::clamp(static_cast<float>(steps) * pvpBalance_.dampeningStepPct, 0.0f, 0.80f);
            if (newDamp > pvpMatch_.dampeningRatio + 0.005f) {
                pvpMatch_.dampeningRatio = newDamp;
                showHudMessage(std::format("竞技场抑制增强：治疗与护盾效果 -{:.0f}%", newDamp * 100.0f), 2.5f);
            }
        }

        // 2. Shadow Sight anti-stealth crystal spawns.
        if (pvpMatch_.nextShadowSightTick > 0 && pvpMatch_.matchElapsedTicks >= pvpMatch_.nextShadowSightTick) {
            spawnArenaShadowSightCrystals();
        }

        // 3. Hard match timeout tiebreaker (remaining alive -> total damage dealt -> draw).
        if (pvpMatch_.maxMatchTicks > 0 && pvpMatch_.matchElapsedTicks >= pvpMatch_.maxMatchTicks) {
            int32_t alive1 = 0, alive2 = 0;
            double dmg1 = 0.0, dmg2 = 0.0;
            for (const auto& p : pvpMatch_.players) {
                if (p.teamId == 1) {
                    if (p.alive) ++alive1;
                    dmg1 += p.damageDealt;
                } else if (p.teamId == 2) {
                    if (p.alive) ++alive2;
                    dmg2 += p.damageDealt;
                }
            }
            int32_t winner = 0;
            if (alive1 != alive2) winner = (alive1 > alive2) ? 1 : 2;
            else if (std::abs(dmg1 - dmg2) > 1.0) winner = (dmg1 > dmg2) ? 1 : 2;
            settlePvpArenaMatch(winner, "时间耗尽判定");
            return;
        }

        // 4. Drive arena AI bot opponents/teammates.
        updatePvpBotAI();
        return;
    }

    if (pvpMatch_.phase == PvpMatchPhase::Settling) {
        if (pvpMatch_.phaseRemainTicks > 0) --pvpMatch_.phaseRemainTicks;
    }
}

void SimWorld::updatePvpSystems() {
    if (pvpMatch_.active) {
        updatePvpArenaMatch();
        return;
    }
    if (!pvpDuel_.active) return;

    entt::entity ce = resolveEntity(pvpDuel_.challenger);
    entt::entity te = resolveEntity(pvpDuel_.target);
    const bool cAlive = (ce != entt::null && !registry_.get<UnitIdentityComp>(ce).dead);
    const bool tAlive = (te != entt::null && !registry_.get<UnitIdentityComp>(te).dead);
    if (!cAlive || !tAlive) {
        EntityHandle winner = cAlive ? pvpDuel_.challenger : (tAlive ? pvpDuel_.target : kInvalidEntity);
        EntityHandle loser = cAlive ? pvpDuel_.target : pvpDuel_.challenger;
        finishDuel(winner, loser, DuelEndReason::Invalidated);
        return;
    }

    if (pvpDuel_.phase == PvpMatchPhase::DuelPending) {
        if (--pvpDuel_.phaseRemainTicks <= 0) {
            finishDuel(kInvalidEntity, kInvalidEntity, DuelEndReason::Expired);
        }
        return;
    }

    if (pvpDuel_.phase == PvpMatchPhase::DuelCountdown) {
        if (--pvpDuel_.phaseRemainTicks <= 0) {
            const int32_t a = pvpDuel_.challengerOwner;
            const int32_t b = pvpDuel_.targetOwner;
            if (a >= 0 && a < AllianceMatrix::kMaxPlayers &&
                b >= 0 && b < AllianceMatrix::kMaxPlayers && a != b) {
                pvpDuel_.prevRelAB = alliance_.rel[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)];
                pvpDuel_.prevRelBA = alliance_.rel[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)];
                pvpDuel_.prevVisAB = alliance_.sharedVision[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)];
                pvpDuel_.prevVisBA = alliance_.sharedVision[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)];
                pvpDuel_.prevLootAB = alliance_.sharedExpGold[static_cast<std::size_t>(a)][static_cast<std::size_t>(b)];
                pvpDuel_.prevLootBA = alliance_.sharedExpGold[static_cast<std::size_t>(b)][static_cast<std::size_t>(a)];
                alliance_.setRelation(a, b, AllianceState::Enemy, true, false, false);
                pvpDuel_.allianceOverridden = true;
                invalidateFogOfWarCache();
            }
            pvpDuel_.phase = PvpMatchPhase::Active;
            pvpDuel_.phaseRemainTicks = 0;
            showFloatingText("决斗开始!", pvpDuel_.flagPos.x, pvpDuel_.flagPos.y);
        }
        return;
    }

    if (pvpDuel_.phase == PvpMatchPhase::Active) {
        const float rSq = pvpDuel_.radius * pvpDuel_.radius;
        const std::array<EntityHandle, 2> fighters{pvpDuel_.challenger, pvpDuel_.target};
        const std::array<entt::entity, 2> ents{ce, te};
        const int32_t oobLimit = std::max(30, pvpBalance_.duelOutOfBoundsTicks);
        for (std::size_t i = 0; i < 2; ++i) {
            const Vec2 pos = registry_.get<TransformComp>(ents[i]).pos;
            if (Vec2::distanceSq(pos, pvpDuel_.flagPos) > rSq) {
                ++pvpDuel_.outOfBoundsTicks[i];
                if (pvpDuel_.outOfBoundsTicks[i] == 1 || pvpDuel_.outOfBoundsTicks[i] % 90 == 0) {
                    const float remSec = static_cast<float>(std::max(0, oobLimit - pvpDuel_.outOfBoundsTicks[i])) * kFixedDt;
                    showFloatingText(std::format("离开决斗圈 ({:.0f}s 后判负)!", remSec), pos.x, pos.y);
                }
                if (pvpDuel_.outOfBoundsTicks[i] >= oobLimit) {
                    finishDuel(fighters[1 - i], fighters[i], DuelEndReason::OutOfBounds);
                    return;
                }
            } else {
                pvpDuel_.outOfBoundsTicks[i] = 0;
            }
        }
    }
}

} // namespace wce
