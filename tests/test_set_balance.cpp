#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "ObjectDB/ObjectDatabase.hpp"
#include "SimCore/SimWorld.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <memory>
#include <numeric>
#include <set>
#include <string>
#include <vector>

using namespace wce;

namespace {

struct TierExpect {
    const char* name;
    int32_t ilvl;
    ItemRarity rarity;
};

constexpr TierExpect kTiers[5] = {
    {"T1", 64, ItemRarity::Epic},
    {"T2", 76, ItemRarity::Epic},
    {"T3", 86, ItemRarity::Epic},
    {"T4", 94, ItemRarity::Legendary},
    {"T5", 99, ItemRarity::Mythic},
};

struct ClassSetChain {
    const char* cls;
    ArmorClass armorClass;
    bool isPurePhys;
    bool isPureCaster;
    bool isHybrid;
    bool isHealer;
    const char* sets[5];
    const char* dpsBranchZh;
    bool dpsMelee;
    const char* weaponMain;
    const char* weaponOff;
};

constexpr ClassSetChain kChains[9] = {
    {"warrior", ArmorClass::Plate,   true,  false, false, false,
     {"set.class.might", "set.wow.wrath", "set.wow.dreadnaught", "set.wow.warbringer", "set.wow.destroyer"},
     "狂怒", true, "item.wow.thunderfury", nullptr},
    {"paladin", ArmorClass::Plate,   false, false, true,  false,
     {"set.base.crusader", "set.wow.judgement", "set.wow.redemption", "set.wow.justicar", "set.wow.crystalforge"},
     "惩戒", true, "item.class.gorehowl", nullptr},
    {"rogue",   ArmorClass::Leather, true,  false, false, false,
     {"set.class.bloodfang", "set.wow.bloodfang", "set.wow.bonescythe", "set.wow.netherblade", "set.wow.deathmantle"},
     "刺杀", true, "item.weapon.warglaive_mh", "item.weapon.warglaive_oh"},
    {"hunter",  ArmorClass::Mail,    true,  false, false, false,
     {"set.class.dragonstalker", "set.wow.dragonstalker", "set.wow.cryptstalker", "set.wow.beastlord", "set.wow.riftstalker"},
     "射击", false, "item.class.rhokdelar", nullptr},
    {"mage",    ArmorClass::Cloth,   false, true,  false, false,
     {"set.class.archmage", "set.wow.netherwind", "set.wow.frostfire", "set.wow.aldor", "set.wow.tirisfal"},
     "火焰", false, "item.class.mage_staff", nullptr},
    {"warlock", ArmorClass::Cloth,   false, true,  false, false,
     {"set.class.nemesis", "set.wow.nemesis", "set.wow.plagueheart", "set.wow.voidheart", "set.wow.corruptor"},
     "毁灭", false, "item.class.guldan_staff", nullptr},
    {"priest",  ArmorClass::Cloth,   false, false, false, true,
     {"set.class.oracle", "set.wow.transcendence", "set.wow.faith", "set.wow.avatar", "set.wow.incarnate"},
     "暗影", false, "item.class.priest_staff", nullptr},
    {"druid",   ArmorClass::Leather, false, false, true,  false,
     {"set.class.cenarion", "set.wow.stormrage", "set.wow.dreamwalker", "set.wow.malorne", "set.wow.nordrassil"},
     "野性", true, "item.class.druid_staff", nullptr},
    {"shaman",  ArmorClass::Mail,    false, false, true,  false,
     {"set.class.earthfury", "set.wow.ten_storms", "set.wow.earthshatterer", "set.wow.cyclone", "set.wow.cataclysm"},
     "增强", true, "item.weapon.doomhammer", "item.weapon.totem_shield"},
};

struct SetTotals {
    double armor = 0.0;
    double effHp = 0.0;
    double effAp = 0.0;
    double effSp = 0.0;
    double crit = 0.0;
    double critDmg = 0.0;
    double hit = 0.0;
    double spellHit = 0.0;
    double haste = 0.0;
    double dmgPct = 0.0;
    double magicRes = 0.0;
};

SetTotals ComputeSetTotals(const BakedObjectDB& baked, const ClassSetChain& ch, const char* setId) {
    SetTotals t;
    double hp = 0, sta = 0, str = 0, agi = 0, intel = 0, spi = 0, ap = 0, sp = 0;

    for (const auto& it : baked.items()) {
        if (it.setIdStr != setId) continue;
        t.armor += it.bonusArmor;
        hp += it.bonusHp;
        sta += it.bonusSta;
        str += it.bonusStr;
        agi += it.bonusAgi;
        intel += it.bonusInt;
        spi += it.bonusSpi;
        ap += it.bonusAttackPower;
        sp += it.bonusSpellDamage;
        t.crit += it.bonusCrit;
        t.critDmg += it.bonusCritDamage;
        t.hit += it.bonusHit;
        t.spellHit += it.bonusSpellHit;
        t.haste += it.bonusHaste + it.bonusSpellHaste + it.bonusMeleeHaste + it.bonusRangedHaste;
        t.magicRes += it.bonusMagicResist;
    }

    if (const auto* setP = baked.getSetById(ProtoId(setId))) {
        hp += setP->pieces2Hp + setP->pieces6Hp;
        t.armor += setP->pieces2Armor + setP->pieces6Armor;
        str += setP->pieces6Str;
        agi += setP->pieces6Agi;
        intel += setP->pieces6Int;
        sta += setP->pieces6Sta;
        spi += setP->pieces6Spi;
        ap += setP->pieces2AttackPower + setP->pieces4AttackPower + setP->pieces6AttackPower;
        sp += setP->pieces2SpellDamage + setP->pieces4SpellDamage + setP->pieces6SpellDamage;
        t.crit += setP->pieces2Crit + setP->pieces6Crit;
        t.critDmg += setP->pieces4CritDamage + setP->pieces6CritDamage;
        t.hit += setP->pieces2Hit + setP->pieces4Hit + setP->pieces6Hit;
        t.spellHit += setP->pieces2SpellHit + setP->pieces4SpellHit + setP->pieces6SpellHit;
        t.haste += setP->pieces2Haste + setP->pieces4Haste + setP->pieces6Haste
                 + setP->pieces2SpellHaste + setP->pieces4SpellHaste + setP->pieces6SpellHaste;
        t.dmgPct += setP->pieces4DmgPct + setP->pieces6DmgPct;
        t.magicRes += setP->pieces4MagicRes + setP->pieces6MagicRes;
    }

    t.effHp = hp + sta * 15.0 + str * 5.0;
    const std::string c(ch.cls);
    if (c == "warrior" || c == "paladin") {
        t.effAp = ap + str * 2.0 + agi * 1.0;
        t.effSp = sp + intel * 1.0 + spi * 0.4;
    } else if (c == "rogue" || c == "hunter" || c == "druid") {
        t.effAp = ap + agi * 2.0 + str * 1.0;
        t.effSp = sp + intel * 1.5 + spi * 0.6;
    } else {
        t.effAp = ap + str * 1.0 + agi * 0.5;
        t.effSp = sp + intel * 1.5 + spi * 0.6;
    }
    return t;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    ObjectDatabase db;
    std::string err;
    WCE_EXPECT_TRUE(db.loadSchemaFile(schemaDir / "object_schema.json", &err));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "builtin_prototypes.json", true, &err));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "class_prototypes.json", true, &err));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "wow_content_pack.json", true, &err));
    // High-HP stationary Lv.60 training dummy so Lv.60 hits never suffer overkill truncation or melee crowding.
    WCE_EXPECT_TRUE(db.createDerived("unit.test.balance_dummy", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "max_hp", 500000.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "unit_level", int64_t{60}));
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "move_speed", 0.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "attack_damage", 0.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "armor", 60.0));
    WCE_EXPECT_TRUE(db.setField("unit.test.balance_dummy", "magic_resist", 0.10));
    const BakedObjectDB baked = db.bake();

    // =========================================================================
    // 1. Static budget & structural invariants across all 9 classes x T1..T5
    // =========================================================================
    std::array<std::array<SetTotals, 5>, 9> totals{};
    for (int ci = 0; ci < 9; ++ci) {
        const auto& ch = kChains[ci];
        for (int ti = 0; ti < 5; ++ti) {
            const char* sid = ch.sets[ti];
            const auto* sp = baked.getSetById(ProtoId(sid));
            WCE_EXPECT_TRUE(sp != nullptr);
            if (!sp) continue;

            // Prohibited speed/aspd fields must remain 0
            WCE_EXPECT_NEAR(sp->pieces2AspdPct, 0.0f, 1e-5f);
            WCE_EXPECT_NEAR(sp->pieces6AspdPct, 0.0f, 1e-5f);
            WCE_EXPECT_NEAR(sp->pieces4SpeedPct, 0.0f, 1e-5f);
            WCE_EXPECT_NEAR(sp->pieces6SpeedPct, 0.0f, 1e-5f);

            std::size_t pieceCount = 0;
            std::set<EquipSlot> slots;
            for (const auto& it : baked.items()) {
                if (it.setIdStr != sid) continue;
                ++pieceCount;
                slots.insert(it.equipSlot);
                WCE_EXPECT_EQ(it.itemLevel, kTiers[ti].ilvl);
                WCE_EXPECT_TRUE(it.rarity == kTiers[ti].rarity);
                WCE_EXPECT_TRUE(it.armorClass == ch.armorClass);
                if (it.idStr.rfind("item.base.crusader_", 0) != 0) {
                    WCE_EXPECT_EQ(it.classRestriction, std::string(ch.cls));
                }
                if (kTiers[ti].rarity >= ItemRarity::Legendary) {
                    WCE_EXPECT_TRUE(it.runeSockets >= 1 && it.runeSockets <= 3);
                }
            }
            WCE_EXPECT_EQ(pieceCount, std::size_t{6});
            WCE_EXPECT_EQ(slots.size(), std::size_t{6});

            const SetTotals t = ComputeSetTotals(baked, ch, sid);
            totals[ci][ti] = t;

            // Sanity caps (no runaway crit/hit/cdmg, non-zero cloth armor & haste)
            WCE_EXPECT_TRUE(t.armor >= 30.0);
            WCE_EXPECT_TRUE(t.crit >= 0.05 && t.crit <= 0.25);
            WCE_EXPECT_TRUE(t.critDmg >= 0.08 && t.critDmg <= 0.45);
            WCE_EXPECT_TRUE(t.haste >= 0.05 && t.haste <= 0.25);
            WCE_EXPECT_TRUE(t.dmgPct >= 0.12 && t.dmgPct <= 0.36);
            if (ch.isPurePhys || ch.isHybrid) {
                WCE_EXPECT_TRUE(t.hit >= 0.06 && t.hit <= 0.22);
            }
            if (ch.isPureCaster || ch.isHealer || ch.isHybrid) {
                WCE_EXPECT_TRUE(t.spellHit >= 0.06 && t.spellHit <= 0.22);
            }

            // Strict monotonic progression from previous tier
            if (ti > 0) {
                const SetTotals& prev = totals[ci][ti - 1];
                WCE_EXPECT_TRUE(t.armor > prev.armor);
                WCE_EXPECT_TRUE(t.effHp > prev.effHp * 1.15);
                WCE_EXPECT_TRUE(t.crit > prev.crit);
                WCE_EXPECT_TRUE(t.critDmg > prev.critDmg);
                WCE_EXPECT_TRUE(t.haste > prev.haste);
                WCE_EXPECT_TRUE(t.dmgPct > prev.dmgPct);
                if (ch.isPurePhys || ch.isHybrid) {
                    WCE_EXPECT_TRUE(t.effAp > prev.effAp * 1.15);
                    WCE_EXPECT_TRUE(t.hit > prev.hit);
                }
                if (ch.isPureCaster || ch.isHealer || ch.isHybrid) {
                    WCE_EXPECT_TRUE(t.effSp > prev.effSp * 1.15);
                    WCE_EXPECT_TRUE(t.spellHit > prev.spellHit);
                }
            }
        }
    }

    // Same-tier cross-class parity & armor hierarchy (Cloth < Leather < Mail < Plate)
    for (int ti = 0; ti < 5; ++ti) {
        double maxCloth = 0, minLeather = 1e9, maxLeather = 0, minMail = 1e9, maxMail = 0, minPlate = 1e9;
        double pureDpsSum = 0.0;
        int pureDpsCnt = 0;
        for (int ci = 0; ci < 9; ++ci) {
            const auto& ch = kChains[ci];
            const auto& t = totals[ci][ti];
            if (ch.armorClass == ArmorClass::Cloth)   maxCloth = std::max(maxCloth, t.armor);
            if (ch.armorClass == ArmorClass::Leather) { minLeather = std::min(minLeather, t.armor); maxLeather = std::max(maxLeather, t.armor); }
            if (ch.armorClass == ArmorClass::Mail)    { minMail = std::min(minMail, t.armor); maxMail = std::max(maxMail, t.armor); }
            if (ch.armorClass == ArmorClass::Plate)   minPlate = std::min(minPlate, t.armor);
            if (ch.isPurePhys) { pureDpsSum += t.effAp; ++pureDpsCnt; }
            if (ch.isPureCaster) { pureDpsSum += t.effSp; ++pureDpsCnt; }
        }
        WCE_EXPECT_TRUE(maxCloth > 0.0 && maxCloth < minLeather && maxLeather < minMail && maxMail < minPlate);
        const double pureDpsMean = pureDpsSum / std::max(1, pureDpsCnt);
        for (int ci = 0; ci < 9; ++ci) {
            const auto& ch = kChains[ci];
            const auto& t = totals[ci][ti];
            if (ch.isPurePhys) {
                WCE_EXPECT_TRUE(t.effAp > pureDpsMean * 0.90 && t.effAp < pureDpsMean * 1.10);
            } else if (ch.isPureCaster) {
                WCE_EXPECT_TRUE(t.effSp > pureDpsMean * 0.90 && t.effSp < pureDpsMean * 1.10);
            } else if (ch.isHybrid) {
                // Hybrids must carry BOTH meaningful physical AP and spell SP at every tier (T1..T5)
                WCE_EXPECT_TRUE(t.effAp > pureDpsMean * 0.60);
                WCE_EXPECT_TRUE(t.effSp > pureDpsMean * 0.60);
            }
        }
    }

    // =========================================================================
    // 2. Engine verification: pieces_4_dmg_pct / pieces_6_dmg_pct apply to
    //    both spellDamage (casters) and attackPower/attackDamage (physical)
    // =========================================================================
    {
        TerrainMap ter;
        ter.resize(32, 32);
        ter.rebuildWalkabilityFromCliffs();
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(baked, ter, 20261229ULL));
        sim->startGame();

        // Caster test: Mage equipping T5 Tirisfal 6pc
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(mage.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(mage, 60));
        for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s) sim->unequipSlot(mage, s);
        const float baseMageSp = sim->inspectUnit(mage)->spellDamage;

        std::vector<std::string> tirisfalIds;
        for (const auto& it : baked.items()) {
            if (it.setIdStr == "set.wow.tirisfal") tirisfalIds.push_back(it.idStr);
        }
        WCE_EXPECT_EQ(tirisfalIds.size(), std::size_t{6});
        for (int i = 0; i < 3; ++i) WCE_EXPECT_TRUE(sim->equipItemDirect(mage, tirisfalIds[i]));
        const float sp3 = sim->inspectUnit(mage)->spellDamage;
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, tirisfalIds[3]));
        const float sp4 = sim->inspectUnit(mage)->spellDamage;
        // 4pc adds +16% spellDamage on top of flat bonus (must jump substantially more than single piece)
        WCE_EXPECT_TRUE(sp4 > sp3 * 1.15f);
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, tirisfalIds[4]));
        WCE_EXPECT_TRUE(sim->equipItemDirect(mage, tirisfalIds[5]));
        const auto mv6 = sim->inspectUnit(mage);
        WCE_EXPECT_TRUE(mv6.has_value());
        WCE_EXPECT_TRUE(mv6->spellDamage > sp4 * 1.25f);
        WCE_EXPECT_TRUE(mv6->armor >= 86.0f);
        WCE_EXPECT_TRUE(mv6->critChance <= 0.65f);
        // Unequip all -> zero drift back to baseMageSp
        for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s) sim->unequipSlot(mage, s);
        WCE_EXPECT_NEAR(sim->inspectUnit(mage)->spellDamage, baseMageSp, 0.05);

        // Physical test: Warrior equipping T5 Destroyer 6pc
        EntityHandle war = sim->spawnHeroClass(1, "warrior", 14.0f, 10.0f);
        WCE_EXPECT_TRUE(war.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(war, 60));
        for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s) sim->unequipSlot(war, s);
        const float baseWarAp = sim->inspectUnit(war)->attackPower;
        for (const auto& it : baked.items()) {
            if (it.setIdStr == "set.wow.destroyer") WCE_EXPECT_TRUE(sim->equipItemDirect(war, it.idStr));
        }
        const auto wv6 = sim->inspectUnit(war);
        WCE_EXPECT_TRUE(wv6.has_value());
        WCE_EXPECT_TRUE(wv6->attackPower > baseWarAp + 1800.0f);
        WCE_EXPECT_TRUE(wv6->critChance >= 0.15f && wv6->critChance <= 0.65f);
        for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s) sim->unequipSlot(war, s);
        WCE_EXPECT_NEAR(sim->inspectUnit(war)->attackPower, baseWarAp, 0.05);
    }

    // =========================================================================
    // 3. SimWorld Live Combat DPS Regression: All 9 Classes x (T1, T3, T5)
    // =========================================================================
    {
        auto measureTierDps = [&](const ClassSetChain& ch, int tierIdx) -> double {
            TerrainMap ter;
            ter.resize(64, 64);
            ter.rebuildWalkabilityFromCliffs();
            auto sim = std::make_unique<SimWorld>();
            WCE_EXPECT_TRUE(sim->initialize(baked, ter, 13579ULL));
            MapRules rules;
            rules.allowCheats = true;
            sim->setMapRules(rules);
            sim->balanceConfig().heroAiAutoDungeon = false;
            sim->balanceConfig().heroAiAutoBuyUpgrades = false;
            sim->balanceConfig().heroAiAutoSellUnusable = false;
            sim->balanceConfig().heroAiAutoLoot = false;
            sim->balanceConfig().heroAiAutoEnchant = false;
            sim->balanceConfig().heroAiAutoGem = false;
            sim->startGame();

            EntityHandle leader = sim->spawnHeroClass(1, "priest", 32.0f, 32.0f);
            EntityHandle hero = sim->recruitCompanionHero(1, ch.cls, 33.0f, 32.0f, CompanionStance::Aggressive);
            WCE_EXPECT_TRUE(leader.valid() && hero.valid());
            WCE_EXPECT_TRUE(sim->setHeroLevel(hero, 60));

            for (int s = 0; s < static_cast<int>(EquipSlot::Count); ++s) sim->unequipSlot(hero, s);
            if (ch.weaponMain) WCE_EXPECT_TRUE(sim->equipItemDirect(hero, ch.weaponMain));
            if (ch.weaponOff)  WCE_EXPECT_TRUE(sim->equipItemDirect(hero, ch.weaponOff));

            const char* sid = ch.sets[tierIdx];
            int equippedCount = 0;
            for (const auto& it : baked.items()) {
                if (it.setIdStr != sid) continue;
                if (sim->equipItemDirect(hero, it.idStr)) ++equippedCount;
            }
            WCE_EXPECT_EQ(equippedCount, 6);
            WCE_EXPECT_EQ(sim->getActiveSetPieces(hero, sid), 6);

            // Max out weapon skills at Lv.60 (300/300) so weapon proficiency does not skew class comparisons.
            for (int wt = 1; wt < static_cast<int>(WeaponType::Count); ++wt) {
                sim->setWeaponSkill(hero, static_cast<WeaponType>(wt), 300);
            }

            // Invest talents into dominant DPS branch & upgrade abilities
            for (int iter = 0; iter < 120; ++iter) {
                auto iv = sim->inspectUnit(hero);
                if (!iv || iv->talentPoints <= 0) break;
                bool any = false;
                for (const auto& tp : baked.talents()) {
                    if (tp.classRestriction != ch.cls || tp.branch != ch.dpsBranchZh) continue;
                    if (sim->learnTalent(hero, tp.idStr)) { any = true; break; }
                }
                if (!any) break;
            }
            for (int iter = 0; iter < 60; ++iter) {
                auto iv = sim->inspectUnit(hero);
                if (!iv || iv->skillPoints <= 0) break;
                bool any = false;
                for (const auto& a : iv->abilities) {
                    if (sim->upgradeAbility(hero, a.abilityId)) { any = true; break; }
                }
                if (!any) break;
            }

            // Verify in-engine crit never overflows cap
            if (auto iv = sim->inspectUnit(hero)) {
                WCE_EXPECT_TRUE(iv->critChance <= 0.65f);
            }

            sim->setCompanionStance(hero, CompanionStance::Aggressive);
            sim->setUnitPosition(leader, {32.0f, 32.0f});
            sim->setUnitPosition(hero, {32.0f, 32.0f});
            for (int t = 0; t < 120; ++t) {
                sim->setUnitHP(leader, sim->getUnitMaxHP(leader));
                sim->setUnitHP(hero, sim->getUnitMaxHP(hero));
                sim->stepTick();
            }
            sim->resetCombatStatistics();

            const float prefR = ch.dpsMelee ? 2.2f : 6.5f;
            EntityHandle dummy = sim->createUnit(7, "unit.test.balance_dummy", 32.0f + prefR, 32.0f);
            WCE_EXPECT_TRUE(dummy.valid());
            constexpr int kSimSec = 30;
            for (int t = 0; t < kSimSec * 30; ++t) {
                sim->setUnitHP(leader, sim->getUnitMaxHP(leader));
                sim->setUnitHP(hero, sim->getUnitMaxHP(hero));
                if (!dummy.valid() || !sim->isUnitAlive(dummy)) {
                    dummy = sim->createUnit(7, "unit.test.balance_dummy", 32.0f + prefR, 32.0f);
                } else {
                    sim->setUnitHP(dummy, sim->getUnitMaxHP(dummy));
                }
                sim->stepTick();
            }

            double dmg = 0.0;
            for (const auto& r : sim->getCombatStatistics(1)) {
                if (r.handle == hero) dmg += r.damageDone;
            }
            return dmg / static_cast<double>(kSimSec);
        };

        std::array<double, 9> dpsT1{}, dpsT3{}, dpsT5{}, gainT5OverT1{};
        std::printf("\n=== Live SimWorld Set Balance DPS (Lv.60, 6pc Set, 30s 500k-HP Lv.60 Dummy) ===\n");
        std::printf("%-9s %-6s %10s %10s %10s %8s %8s %8s\n",
                    "Class", "Spec", "T1 DPS", "T3 DPS", "T5 DPS", "T3/T1", "T5/T3", "T5/T1");
        for (int ci = 0; ci < 9; ++ci) {
            const auto& ch = kChains[ci];
            dpsT1[ci] = measureTierDps(ch, 0);
            dpsT3[ci] = measureTierDps(ch, 2);
            dpsT5[ci] = measureTierDps(ch, 4);
            const double r31 = dpsT3[ci] / std::max(1.0, dpsT1[ci]);
            const double r53 = dpsT5[ci] / std::max(1.0, dpsT3[ci]);
            const double r51 = dpsT5[ci] / std::max(1.0, dpsT1[ci]);
            gainT5OverT1[ci] = r51;
            std::printf("%-9s %-6s %10.1f %10.1f %10.1f %7.2fx %7.2fx %7.2fx\n",
                        ch.cls, ch.dpsBranchZh, dpsT1[ci], dpsT3[ci], dpsT5[ci], r31, r53, r51);
            // Every class must deal healthy DPS and scale strictly upward T1 < T3 < T5 with the same weapon.
            WCE_EXPECT_TRUE(dpsT1[ci] > 800.0);
            WCE_EXPECT_TRUE(dpsT3[ci] > dpsT1[ci] * 1.05);
            WCE_EXPECT_TRUE(dpsT5[ci] > dpsT3[ci] * 1.10);
            WCE_EXPECT_TRUE(dpsT5[ci] > dpsT1[ci] * 1.35);
        }

        // Cross-class parity per tier: same-tier DPS must stay inside a tight band around the tier mean.
        // Regression guard for the former heroSpecDamageMult layer, which hid a 3.3x spread behind a
        // per-spec global multiplier; the differentiation now lives in each ability's damage / coeff_pct.
        {
            for (int ti = 0; ti < 3; ++ti) {
                const auto& arr = (ti == 0) ? dpsT1 : ((ti == 1) ? dpsT3 : dpsT5);
                double sum = 0.0, mn = 1e18, mx = 0.0;
                for (double v : arr) { sum += v; mn = std::min(mn, v); mx = std::max(mx, v); }
                const double mean = sum / 9.0;
                std::printf("CROSS-CLASS %s: mean=%.1f min=%.1f (%.2fx mean) max=%.1f (%.2fx mean) spread=%.2fx\n",
                            ti == 0 ? "T1" : ((ti == 1) ? "T3" : "T5"),
                            mean, mn, mn / mean, mx, mx / mean, mx / mn);
                WCE_EXPECT_TRUE(mn > mean * 0.80);
                WCE_EXPECT_TRUE(mx < mean * 1.25);
                WCE_EXPECT_TRUE(mx < mn * 1.60);
            }
        }

        // Cross-class progression parity: T5/T1 armor-set scaling multiplier stays tightly balanced across all 9 classes.
        {
            double sum = 0.0, mn = 1e18, mx = 0.0;
            for (double v : gainT5OverT1) { sum += v; mn = std::min(mn, v); mx = std::max(mx, v); }
            const double mean = sum / 9.0;
            std::printf("SET PROGRESSION T5/T1: mean=%.2fx min=%.2fx (%.2f of mean) max=%.2fx (%.2f of mean)\n",
                        mean, mn, mn / mean, mx, mx / mean);
            WCE_EXPECT_TRUE(mn > mean * 0.65);
            WCE_EXPECT_TRUE(mx < mean * 1.45);
        }
    }

    std::cout << "test_set_balance finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
