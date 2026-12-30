#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <algorithm>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace wce;

namespace {

int CountRuneBonusStats(const BakedRuneProto& rn) {
    int n = 0;
    auto add = [&](float v) { if (std::abs(v) > 1e-4f) ++n; };
    add(rn.bonusDamage); add(rn.bonusAttackPower); add(rn.bonusSpellDamage);
    add(rn.bonusAspdPct); add(rn.bonusArmor); add(rn.bonusHp); add(rn.bonusMagicResist);
    add(rn.bonusStr); add(rn.bonusAgi); add(rn.bonusSta); add(rn.bonusSpi);
    add(rn.bonusInt); add(rn.bonusMp5); add(rn.bonusSpeedPct); add(rn.bonusCrit);
    add(rn.bonusDodge); add(rn.bonusHit); add(rn.bonusSpellHit); add(rn.bonusCritDamage);
    add(rn.bonusSpellHaste); add(rn.bonusMeleeHaste); add(rn.bonusRangedHaste); add(rn.bonusHaste);
    add(static_cast<float>(rn.bonusWeaponSkill)); add(rn.onHitLifesteal);
    return n;
}

const std::vector<std::string>& AllClassKeys() {
    static const std::vector<std::string> keys = {
        "mage", "warrior", "priest", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"
    };
    return keys;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // ------------------------------------------------------------------
    // 1. Roster integrity: 9 classes x 3 exclusive majors, 8 universal minors,
    //    18 universal runes across T1/T2/T3 with at most 2 stats per new rune.
    // ------------------------------------------------------------------
    WCE_EXPECT_EQ(baked.glyphs().size(), static_cast<std::size_t>(35));
    WCE_EXPECT_EQ(baked.runes().size(), static_cast<std::size_t>(18));

    std::map<std::string, std::vector<std::string>> majorsByClass;
    int majorCount = 0;
    int universalMinorCount = 0;
    for (const auto& g : baked.glyphs()) {
        WCE_EXPECT_TRUE(!g.icon.empty());
        if (g.glyphType == "major") {
            ++majorCount;
            WCE_EXPECT_TRUE(!g.classRestriction.empty());
            majorsByClass[g.classRestriction].push_back(g.idStr);
            // Major glyphs either enhance an ability or unlock a new one (Arcane Focus).
            WCE_EXPECT_TRUE(!g.enhanceAbilityId.empty() || !g.unlockAbilityId.empty());
            if (!g.enhanceAbilityId.empty()) {
                WCE_EXPECT_TRUE(baked.getAbilityById(ProtoId(g.enhanceAbilityId)) != nullptr);
            }
        } else {
            WCE_EXPECT_TRUE(g.glyphType == "minor");
            WCE_EXPECT_TRUE(g.classRestriction.empty());
            if (g.reqHeroLevel <= 35) ++universalMinorCount;
        }
        if (!g.unlockAbilityId.empty()) {
            WCE_EXPECT_TRUE(baked.getAbilityById(ProtoId(g.unlockAbilityId)) != nullptr);
        }
    }
    WCE_EXPECT_EQ(majorCount, 27);
    WCE_EXPECT_TRUE(universalMinorCount >= 3);
    for (const auto& cls : AllClassKeys()) {
        WCE_EXPECT_EQ(majorsByClass[cls].size(), static_cast<std::size_t>(3));
    }

    // Every glyph has a matching tome item and every rune a matching runestone item.
    std::map<std::string, std::string> tomeByGlyph;
    std::map<std::string, std::string> stoneByRune;
    for (const auto& it : baked.items()) {
        if (!it.teachesGlyph.empty()) {
            tomeByGlyph[it.teachesGlyph] = it.idStr;
            WCE_EXPECT_TRUE(baked.getGlyphById(ProtoId(it.teachesGlyph)) != nullptr);
        }
        if (!it.socketRune.empty()) {
            stoneByRune[it.socketRune] = it.idStr;
            WCE_EXPECT_TRUE(baked.getRuneById(ProtoId(it.socketRune)) != nullptr);
        }
    }
    for (const auto& g : baked.glyphs()) WCE_EXPECT_TRUE(tomeByGlyph.count(g.idStr) == 1);
    for (const auto& rn : baked.runes()) WCE_EXPECT_TRUE(stoneByRune.count(rn.idStr) == 1);

    // Quartermaster sells every glyph tome and every runestone.
    const auto* qm = baked.getUnitById(ProtoId("unit.npc.wow_quartermaster"));
    WCE_EXPECT_TRUE(qm != nullptr);
    std::set<std::string> qmStock;
    if (qm) {
        for (const auto& sid : qm->shopItems) qmStock.insert(sid);
    }
    for (const auto& g : baked.glyphs()) WCE_EXPECT_TRUE(qmStock.count(tomeByGlyph[g.idStr]) == 1);
    for (const auto& rn : baked.runes()) WCE_EXPECT_TRUE(qmStock.count(stoneByRune[rn.idStr]) == 1);
    // rune_socket_punch must survive the progression content rebuild.
    WCE_EXPECT_TRUE(baked.getItemById(ProtoId("item.prog.rune_socket_punch")) != nullptr);

    std::map<int, int> tierCounts;
    const std::set<std::string> legacyRunes = {
        "rune.wow.ruby", "rune.wow.sapphire", "rune.wow.emerald", "rune.wow.topaz", "rune.wow.diamond"
    };
    bool sawIntRune = false;
    bool sawMp5Rune = false;
    for (const auto& rn : baked.runes()) {
        WCE_EXPECT_TRUE(rn.classRestriction.empty());
        tierCounts[rn.tier] += 1;
        WCE_EXPECT_TRUE(!rn.icon.empty());
        if (legacyRunes.count(rn.idStr) == 0) {
            const int statCount = CountRuneBonusStats(rn);
            WCE_EXPECT_TRUE(statCount >= 1 && statCount <= 2);
        }
        if (rn.bonusInt > 0.01f) sawIntRune = true;
        if (rn.bonusMp5 > 0.01f) sawMp5Rune = true;
    }
    WCE_EXPECT_TRUE(tierCounts[1] >= 5);
    WCE_EXPECT_TRUE(tierCounts[2] >= 5);
    WCE_EXPECT_TRUE(tierCounts[3] >= 4);
    WCE_EXPECT_TRUE(sawIntRune && sawMp5Rune);

    // v47 fields parse from schema into baked protos.
    {
        const auto* am = baked.getRuneById(ProtoId("rune.wow.amethyst"));
        WCE_EXPECT_TRUE(am != nullptr);
        if (am) {
            WCE_EXPECT_NEAR(am->bonusSpellDamage, 12.0f, 1e-4f);
            WCE_EXPECT_NEAR(am->bonusInt, 3.0f, 1e-4f);
            WCE_EXPECT_NEAR(am->bonusMp5, 0.0f, 1e-4f);
            WCE_EXPECT_EQ(am->tier, 1);
        }
        const auto* dawn = baked.getRuneById(ProtoId("rune.wow.dawnstone"));
        WCE_EXPECT_TRUE(dawn != nullptr);
        if (dawn) {
            WCE_EXPECT_NEAR(dawn->bonusSpellDamage, 26.0f, 1e-4f);
            WCE_EXPECT_NEAR(dawn->bonusMp5, 8.0f, 1e-4f);
            WCE_EXPECT_EQ(dawn->tier, 3);
        }
        // v47 binary round-trip preserves the new fields.
        const std::vector<uint8_t> bytes = baked.serializeBinary();
        BakedObjectDB restored;
        WCE_EXPECT_TRUE(restored.deserializeBinary(bytes));
        const auto* am2 = restored.getRuneById(ProtoId("rune.wow.amethyst"));
        WCE_EXPECT_TRUE(am2 != nullptr);
        if (am2) {
            WCE_EXPECT_NEAR(am2->bonusInt, 3.0f, 1e-4f);
            WCE_EXPECT_NEAR(am2->bonusSpellDamage, 12.0f, 1e-4f);
        }
    }

    TerrainMap ter;
    ter.resize(24, 24);
    ter.rebuildWalkabilityFromCliffs();

    // ------------------------------------------------------------------
    // 2. Every class can learn + inscribe 3 majors & 3 universal minors at Lv35.
    // ------------------------------------------------------------------
    {
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(baked, ter, 20261231));
        sim->startGame();

        // Sorted universal minor ids with req <= 35.
        std::vector<std::string> minors;
        for (const auto& g : baked.glyphs()) {
            if (g.glyphType == "minor" && g.classRestriction.empty() && g.reqHeroLevel <= 35) minors.push_back(g.idStr);
        }
        std::sort(minors.begin(), minors.end());
        WCE_EXPECT_TRUE(minors.size() >= 3);

        float x = 4.0f;
        for (const auto& cls : AllClassKeys()) {
            EntityHandle h = sim->spawnHeroClass(1, cls, x, 10.0f);
            x += 1.5f;
            WCE_EXPECT_TRUE(h.valid());
            if (!h.valid()) continue;
            WCE_EXPECT_TRUE(sim->setHeroLevel(h, 35));

            auto majors = majorsByClass[cls];
            std::sort(majors.begin(), majors.end());
            for (int i = 0; i < 3; ++i) {
                WCE_EXPECT_TRUE(sim->learnGlyph(h, majors[static_cast<std::size_t>(i)]));
                WCE_EXPECT_TRUE(sim->inscribeGlyph(h, i, majors[static_cast<std::size_t>(i)]));
                WCE_EXPECT_TRUE(sim->hasGlyph(h, majors[static_cast<std::size_t>(i)]));
            }
            for (int i = 0; i < 3; ++i) {
                const std::string& mid = minors[static_cast<std::size_t>(i)];
                WCE_EXPECT_TRUE(sim->learnGlyph(h, mid));
                WCE_EXPECT_TRUE(sim->inscribeGlyph(h, 3 + i, mid));
                WCE_EXPECT_TRUE(sim->hasGlyph(h, mid));
            }
            auto gv = sim->inspectGlyphs(h);
            WCE_EXPECT_EQ(gv.slots.size(), static_cast<std::size_t>(6));
            int inscribed = 0;
            for (const auto& sl : gv.slots) if (!sl.glyphId.empty()) ++inscribed;
            WCE_EXPECT_EQ(inscribed, 6);

            // A different class's major glyph must be rejected even if known.
            const std::string& foreignMajor = (cls == "mage")
                ? std::string("glyph.wow.major_penance") : std::string("glyph.wow.major_frostbolt");
            sim->learnGlyph(h, foreignMajor);
            WCE_EXPECT_TRUE(!sim->inscribeGlyph(h, 0, foreignMajor));
        }
    }

    // ------------------------------------------------------------------
    // 3. New major glyph actually modifies the enhanced ability (Pyroblast cast time).
    // ------------------------------------------------------------------
    {
        auto measurePyroblastCast = [&](bool withGlyph) -> float {
            auto sim = std::make_unique<SimWorld>();
            if (!sim->initialize(baked, ter, withGlyph ? 20261232 : 20261231)) return -1.0f;
            sim->startGame();
            EntityHandle mage = sim->spawnHeroClass(1, "mage", 8.0f, 10.0f);
            if (!mage.valid() || !sim->setHeroLevel(mage, 35)) return -1.0f;
            // Remove starter weapon haste enchant so baseline has clean 0% haste.
            sim->unequipSlot(mage, static_cast<int32_t>(EquipSlot::MainHand));
            if (withGlyph) {
                if (!sim->learnGlyph(mage, "glyph.wow.major_pyroblast")) return -1.0f;
                if (!sim->inscribeGlyph(mage, 0, "glyph.wow.major_pyroblast")) return -1.0f;
            }
            EntityHandle dummy = sim->createUnit(2, "unit.base.melee", 13.0f, 10.0f);
            if (!dummy.valid()) return -1.0f;
            sim->setUnitHP(dummy, 50000.0f);
            if (!sim->castAbilitySlotOnTarget(mage, 3, dummy, 13.0f, 10.0f)) return -1.0f;
            auto mv = sim->inspectUnit(mage);
            if (!mv.has_value() || !mv->isCasting) return -1.0f;
            return mv->castTotalSec;
        };
        const float baseCast = measurePyroblastCast(false);
        const float glyphedCast = measurePyroblastCast(true);
        WCE_EXPECT_NEAR(baseCast, 1.2f, 0.05f);
        // Pyroblast: 1.2s cast reduced by 12% -> ~1.056s.
        WCE_EXPECT_TRUE(glyphedCast > 0.5f);
        WCE_EXPECT_TRUE(glyphedCast < baseCast - 0.08f);
        WCE_EXPECT_NEAR(glyphedCast, baseCast * 0.88f, 0.04f);
    }

    // ------------------------------------------------------------------
    // 4. New rune stats (bonus_int / bonus_mp5 / spell haste / armor) take effect & unwind.
    // ------------------------------------------------------------------
    {
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(baked, ter, 20261233));
        sim->startGame();
        EntityHandle mage = sim->spawnHeroClass(1, "mage", 8.0f, 10.0f);
        WCE_EXPECT_TRUE(mage.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(mage, 60));
        WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.ironforge", 3000));
        WCE_EXPECT_TRUE(sim->giveItem(mage, "item.prog.runesmith_blade"));
        bool equipped = false;
        for (int s = 0; s < 60 && !equipped; ++s) equipped = sim->equipFromInventory(mage, s);
        WCE_EXPECT_TRUE(equipped);

        const auto base = sim->inspectUnit(mage);
        WCE_EXPECT_TRUE(base.has_value());
        if (!base) return 1;
        const float baseInt = base->intelligence;
        const float baseSp = base->spellDamage;
        const float baseArmor = base->armor;
        const float baseMpRegen = base->manaRegen;
        const float baseHaste = sim->getSpellHaste(mage);

        // T1 amethyst: +12 spell damage, +3 int.
        WCE_EXPECT_TRUE(sim->giveItem(mage, "item.prog.rune_amethyst"));
        WCE_EXPECT_TRUE(sim->socketRune(mage, 0, "rune.wow.amethyst"));
        {
            auto st = sim->inspectUnit(mage);
            WCE_EXPECT_TRUE(st.has_value());
            if (st) {
                WCE_EXPECT_TRUE(st->intelligence >= baseInt + 2.9f);
                WCE_EXPECT_TRUE(st->spellDamage >= baseSp + 11.5f);
            }
        }
        WCE_EXPECT_TRUE(sim->removeRune(mage, 0, 0));
        {
            auto st = sim->inspectUnit(mage);
            WCE_EXPECT_TRUE(st.has_value());
            if (st) WCE_EXPECT_NEAR(st->intelligence, baseInt, 0.25f);
        }

        // T3 arcane crystal: +28 spell damage, +8 int.
        WCE_EXPECT_TRUE(sim->giveItem(mage, "item.prog.rune_arcane_crystal"));
        WCE_EXPECT_TRUE(sim->socketRune(mage, 0, "rune.wow.arcane_crystal"));
        {
            auto st = sim->inspectUnit(mage);
            WCE_EXPECT_TRUE(st.has_value());
            if (st) {
                WCE_EXPECT_TRUE(st->intelligence >= baseInt + 7.9f);
                WCE_EXPECT_TRUE(st->spellDamage >= baseSp + 27.5f);
            }
        }

        // T3 dawnstone (socket 1): +26 spell damage, +8 mp5 -> +1.6 manaRegen/s.
        WCE_EXPECT_TRUE(sim->giveItem(mage, "item.prog.rune_dawnstone"));
        WCE_EXPECT_TRUE(sim->socketRune(mage, 0, "rune.wow.dawnstone"));
        {
            auto st = sim->inspectUnit(mage);
            WCE_EXPECT_TRUE(st.has_value());
            if (st) {
                WCE_EXPECT_TRUE(st->spellDamage >= baseSp + 27.5f + 25.5f);
                WCE_EXPECT_TRUE(st->manaRegen >= baseMpRegen + 1.5f);
            }
        }

        // T3 starfire (socket 2): +2.5% omni haste, +1.5% move speed.
        const float hasteBeforeStarfire = sim->getSpellHaste(mage);
        const float speedBefore = sim->inspectUnit(mage)->moveSpeed;
        WCE_EXPECT_TRUE(sim->giveItem(mage, "item.prog.rune_starfire"));
        WCE_EXPECT_TRUE(sim->socketRune(mage, 0, "rune.wow.starfire"));
        WCE_EXPECT_TRUE(sim->getSpellHaste(mage) >= hasteBeforeStarfire + 0.024f);
        WCE_EXPECT_TRUE(sim->inspectUnit(mage)->moveSpeed >= speedBefore * 1.014f);
        WCE_EXPECT_TRUE(baseHaste >= 0.0f);

        // T3 titanite on its own hero: armor +25.
        EntityHandle war = sim->spawnHeroClass(1, "warrior", 12.0f, 10.0f);
        WCE_EXPECT_TRUE(war.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(war, 60));
        WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.ironforge", 3000));
        WCE_EXPECT_TRUE(sim->giveItem(war, "item.prog.runesmith_blade"));
        bool warEq = false;
        for (int s = 0; s < 60 && !warEq; ++s) warEq = sim->equipFromInventory(war, s);
        WCE_EXPECT_TRUE(warEq);
        const float warArmor = sim->inspectUnit(war)->armor;
        WCE_EXPECT_TRUE(sim->giveItem(war, "item.prog.rune_titanite"));
        WCE_EXPECT_TRUE(sim->socketRune(war, 0, "rune.wow.titanite"));
        WCE_EXPECT_TRUE(sim->inspectUnit(war)->armor >= warArmor + 24.0f);
    }

    return wce::test::gFailures == 0 ? 0 : 1;
}
