#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "ObjectDB/Reputation.hpp"
#include "ScriptRuntime/TriggerApiRegistry.hpp"
#include "SimCore/SimWorld.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <memory>
#include <string>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";

    // ------------------------------------------------------------------
    // 1. Trigger API registry exposes the new progression actions/exprs
    // ------------------------------------------------------------------
    {
        TriggerApiRegistry reg;
        WCE_EXPECT_TRUE(reg.loadFromFile(schemaDir / "trigger_api.json"));
        const char* ids[] = {
            "action.add_reputation", "action.set_reputation", "action.learn_mount", "action.toggle_mount",
            "action.dismount", "action.learn_glyph", "action.inscribe_glyph", "action.socket_rune", "action.remove_rune",
            "expr.reputation_value", "expr.reputation_standing", "expr.has_mount", "expr.is_mounted",
            "expr.has_glyph", "expr.has_rune"};
        for (const char* id : ids) {
            const auto* spec = reg.findById(id);
            WCE_EXPECT_TRUE(spec != nullptr);
            if (spec) WCE_EXPECT_TRUE(!spec->luaSymbol.empty());
        }
    }

    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // ------------------------------------------------------------------
    // 2. ObjectDB v37: content pack protos + binary round-trip
    // ------------------------------------------------------------------
    {
        const auto* fm = baked.getFactionById(ProtoId("faction.wow.argent_dawn"));
        WCE_EXPECT_TRUE(fm != nullptr);
        const auto* fSc = baked.getFactionById(ProtoId("faction.wow.scarlet"));
        WCE_EXPECT_TRUE(fSc != nullptr);
        if (fSc) WCE_EXPECT_EQ(fSc->initialRep, -6000);

        const auto* mp = baked.getMountById(ProtoId("mount.wow.steed"));
        WCE_EXPECT_TRUE(mp != nullptr);
        if (mp) { WCE_EXPECT_TRUE(mp->speedPct > 0.5f); WCE_EXPECT_EQ(mp->levelRequired, 1); }
        const auto* mp2 = baked.getMountById(ProtoId("mount.wow.armored_steed"));
        WCE_EXPECT_TRUE(mp2 != nullptr);
        if (mp2) {
            WCE_EXPECT_EQ(mp2->levelRequired, 20);
            WCE_EXPECT_TRUE(mp2->reqFaction == "faction.wow.argent_dawn");
            WCE_EXPECT_EQ(mp2->reqStandingMin, 5);
        }
        const auto* gp = baked.getGlyphById(ProtoId("glyph.wow.major_execute"));
        WCE_EXPECT_TRUE(gp != nullptr);
        if (gp) { WCE_EXPECT_TRUE(gp->glyphType == "major"); WCE_EXPECT_TRUE(gp->classRestriction == "warrior"); }
        const auto* rp = baked.getRuneById(ProtoId("rune.wow.ruby"));
        WCE_EXPECT_TRUE(rp != nullptr);
        if (rp) WCE_EXPECT_TRUE(rp->bonusStr > 0.5f || rp->bonusAttackPower > 0.5f);

        const auto* up = baked.getUnitById(ProtoId("unit.wow.scarlet_crusader"));
        WCE_EXPECT_TRUE(up != nullptr);
        if (up) { WCE_EXPECT_TRUE(up->factionId == "faction.wow.scarlet"); WCE_EXPECT_EQ(up->repKillAmount, 250); }
        const auto* it = baked.getItemById(ProtoId("item.prog.runesmith_blade"));
        WCE_EXPECT_TRUE(it != nullptr);
        if (it) {
            WCE_EXPECT_EQ(it->runeSockets, 3);
            WCE_EXPECT_TRUE(it->reqFaction == "faction.wow.ironforge");
            WCE_EXPECT_EQ(it->reqStandingMin, 4);
            WCE_EXPECT_TRUE(it->teachesMount.empty());
        }
        const auto* rein = baked.getItemById(ProtoId("item.prog.reins_steed"));
        WCE_EXPECT_TRUE(rein != nullptr);
        if (rein) WCE_EXPECT_TRUE(rein->teachesMount == "mount.wow.steed");

        // Editor path: the 4 new kinds support createDerived + bake like any other object kind.
        WCE_EXPECT_TRUE(demo.objectDb.createDerived("mount.test.copy", "mount.wow.steed") != nullptr);
        WCE_EXPECT_TRUE(demo.objectDb.createDerived("faction.test.copy", "faction.wow.argent_dawn") != nullptr);
        WCE_EXPECT_TRUE(demo.objectDb.createDerived("glyph.test.copy", "glyph.wow.minor_vitality") != nullptr);
        WCE_EXPECT_TRUE(demo.objectDb.createDerived("rune.test.copy", "rune.wow.ruby") != nullptr);
        baked = demo.objectDb.bake();
        WCE_EXPECT_TRUE(baked.getMountById(ProtoId("mount.test.copy")) != nullptr);
        WCE_EXPECT_TRUE(baked.getFactionById(ProtoId("faction.test.copy")) != nullptr);
        WCE_EXPECT_TRUE(baked.getGlyphById(ProtoId("glyph.test.copy")) != nullptr);
        WCE_EXPECT_TRUE(baked.getRuneById(ProtoId("rune.test.copy")) != nullptr);

        auto bin = baked.serializeBinary();
        BakedObjectDB restored;
        WCE_EXPECT_TRUE(restored.deserializeBinary(bin));
        WCE_EXPECT_TRUE(restored.getMountById(ProtoId("mount.wow.steed")) != nullptr);
        WCE_EXPECT_TRUE(restored.getFactionById(ProtoId("faction.wow.scarlet")) != nullptr);
        WCE_EXPECT_TRUE(restored.getGlyphById(ProtoId("glyph.wow.major_frostbolt")) != nullptr);
        WCE_EXPECT_TRUE(restored.getRuneById(ProtoId("rune.wow.diamond")) != nullptr);
        const auto* rup = restored.getUnitById(ProtoId("unit.wow.scarlet_crusader"));
        WCE_EXPECT_TRUE(rup != nullptr && rup->factionId == "faction.wow.scarlet" && rup->repKillAmount == 250);
        const auto* rit = restored.getItemById(ProtoId("item.prog.runesmith_blade"));
        WCE_EXPECT_TRUE(rit != nullptr && rit->runeSockets == 3 && rit->reqStandingMin == 4);

        // Proc fields round-trip through ObjectDB binary serialization (v40).
        const auto* enCrus = restored.getEnchantById(ProtoId("enchant.base.crusader"));
        WCE_EXPECT_TRUE(enCrus != nullptr);
        if (enCrus) {
            WCE_EXPECT_NEAR(enCrus->procChance, 0.25f, 1e-4f);
            WCE_EXPECT_NEAR(enCrus->procCooldownSec, 10.0f, 1e-4f);
            WCE_EXPECT_EQ(enCrus->procSelfBuffStr, std::string("buff.proc.crusader_light"));
            WCE_EXPECT_NEAR(enCrus->procGlowSec, 10.0f, 1e-4f);
        }
        const auto* bProc = restored.getBuffById(ProtoId("buff.proc.crusader_light"));
        WCE_EXPECT_TRUE(bProc != nullptr && !bProc->isHarmful);
        const auto* rnRuby = restored.getRuneById(ProtoId("rune.wow.ruby"));
        WCE_EXPECT_TRUE(rnRuby != nullptr && rnRuby->procSelfBuffStr == "buff.proc.crusader_light");
    }

    TerrainMap ter;
    ter.resize(24, 24);
    ter.rebuildWalkabilityFromCliffs();

    auto sim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(sim->initialize(baked, ter, 20261228));
    sim->startGame();
    EntityHandle hero = sim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
    WCE_EXPECT_TRUE(hero.valid());

    // ------------------------------------------------------------------
    // 3. Reputation: values, 8-tier standing, clamping, kill rewards
    // ------------------------------------------------------------------
    WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.argent_dawn"), 0);
    WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.scarlet"), -6000);
    WCE_EXPECT_EQ(sim->getReputationStanding(1, "faction.wow.scarlet"), 1); // Hostile
    WCE_EXPECT_TRUE(sim->addReputation(1, "faction.wow.argent_dawn", 3000));
    WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.argent_dawn"), 3000);
    WCE_EXPECT_EQ(sim->getReputationStanding(1, "faction.wow.argent_dawn"), 4); // Friendly
    WCE_EXPECT_TRUE(sim->addReputation(1, "faction.wow.argent_dawn", 6000));
    WCE_EXPECT_EQ(sim->getReputationStanding(1, "faction.wow.argent_dawn"), 5); // Honored
    WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.argent_dawn", 999999));
    WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.argent_dawn"), 42000);
    WCE_EXPECT_EQ(sim->getReputationStanding(1, "faction.wow.argent_dawn"), 7); // Exalted
    WCE_EXPECT_TRUE(ob::ReputationPriceMultiplier(ob::ReputationStanding::Exalted) < 0.85f);
    WCE_EXPECT_TRUE(ob::ReputationStandingNameZh(ob::ReputationStanding::Revered) != nullptr);
    WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.argent_dawn", 9000));

    {
        auto repView = sim->inspectReputation(1);
        WCE_EXPECT_TRUE(repView.factions.size() >= 3u);
        bool sawArgent = false;
        for (const auto& f : repView.factions) {
            if (f.factionId == "faction.wow.argent_dawn") {
                sawArgent = true;
                WCE_EXPECT_EQ(f.standing, 5);
                WCE_EXPECT_EQ(f.tierFloor, 9000);
                WCE_EXPECT_EQ(f.tierCeil, 21000);
                WCE_EXPECT_TRUE(f.discountPct > 0.5f);
            }
        }
        WCE_EXPECT_TRUE(sawArgent);
    }

    // Kill reward: killing a Scarlet Crusade unit grants +250 reputation to the killer's owner.
    {
        EntityHandle scarlet = sim->createUnit(2, "unit.wow.scarlet_crusader", 14.0f, 12.0f);
        WCE_EXPECT_TRUE(scarlet.valid());
        if (scarlet.valid()) {
            const int32_t before = sim->getReputation(1, "faction.wow.scarlet");
            sim->dealDamage(hero, scarlet, 1.0e7f);
            WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.scarlet"), before + 250);
        }
    }

    // Kill reward gating: monster / creep / neutral kills must not credit any player slot's reputation.
    {
        EntityHandle creepKiller = sim->createUnit(7, "unit.wow.scarlet_crusader", 18.0f, 18.0f);
        EntityHandle neutralKiller = sim->createUnit(0, "unit.wow.scarlet_crusader", 20.0f, 18.0f);
        EntityHandle victimA = sim->createUnit(2, "unit.wow.scarlet_crusader", 16.0f, 18.0f);
        EntityHandle victimB = sim->createUnit(2, "unit.wow.scarlet_crusader", 21.0f, 20.0f);
        const int32_t rep1Before = sim->getReputation(1, "faction.wow.scarlet");
        const int32_t rep2Before = sim->getReputation(2, "faction.wow.scarlet");
        const int32_t rep7Before = sim->getReputation(7, "faction.wow.scarlet");
        const int32_t rep0Before = sim->getReputation(0, "faction.wow.scarlet");
        if (creepKiller.valid() && victimA.valid()) sim->dealDamage(creepKiller, victimA, 1.0e7f);
        if (neutralKiller.valid() && victimB.valid()) sim->dealDamage(neutralKiller, victimB, 1.0e7f);
        WCE_EXPECT_EQ(sim->getReputation(1, "faction.wow.scarlet"), rep1Before);
        WCE_EXPECT_EQ(sim->getReputation(2, "faction.wow.scarlet"), rep2Before);
        WCE_EXPECT_EQ(sim->getReputation(7, "faction.wow.scarlet"), rep7Before);
        WCE_EXPECT_EQ(sim->getReputation(0, "faction.wow.scarlet"), rep0Before);
    }

    // Wait for combat to drop before summoning a mount (dismountInCombat = true).
    for (int i = 0; i < 300; ++i) sim->stepTick();

    // ------------------------------------------------------------------
    // 4. Mount: learn, cast-time summon, speed buff, damage dismount
    // ------------------------------------------------------------------
    WCE_EXPECT_TRUE(sim->learnMount(1, "mount.wow.steed"));
    WCE_EXPECT_TRUE(sim->hasMount(1, "mount.wow.steed"));
    WCE_EXPECT_TRUE(!sim->hasMount(1, "mount.wow.armored_steed"));
    WCE_EXPECT_TRUE(!sim->isMounted(hero));

    float baseSpeed = 0.0f;
    if (auto hv = sim->inspectUnit(hero)) baseSpeed = hv->moveSpeed;

    // Without learned mount, toggle fails.
    {
        EntityHandle otherHero = sim->createUnit(1, "unit.base.hero", 7.0f, 12.0f);
        WCE_EXPECT_TRUE(otherHero.valid());
        if (otherHero.valid()) WCE_EXPECT_TRUE(!sim->toggleMount(otherHero, "mount.wow.armored_steed"));
    }

    WCE_EXPECT_TRUE(sim->toggleMount(hero)); // starts 1.5s = 45-tick summon cast
    WCE_EXPECT_TRUE(!sim->isMounted(hero));
    for (int i = 0; i < 60; ++i) sim->stepTick();
    WCE_EXPECT_TRUE(sim->isMounted(hero));
    if (auto hv = sim->inspectUnit(hero)) WCE_EXPECT_TRUE(hv->moveSpeed > baseSpeed + 0.5f);

    {
        auto mc = sim->inspectMountCollection(1);
        WCE_EXPECT_TRUE(mc.isMounted);
        WCE_EXPECT_TRUE(mc.selectedMountId == "mount.wow.steed");
        bool sawSteed = false;
        for (const auto& m : mc.mounts) {
            if (m.mountId == "mount.wow.steed") {
                sawSteed = true;
                WCE_EXPECT_TRUE(m.unlocked);
                WCE_EXPECT_TRUE(m.active);
            }
            if (m.mountId == "mount.wow.armored_steed") WCE_EXPECT_TRUE(!m.unlocked);
        }
        WCE_EXPECT_TRUE(sawSteed);
    }

    // Taking damage dismounts (dismountOnDamage = true).
    {
        EntityHandle attacker = sim->createUnit(2, "unit.base.melee", 9.0f, 12.0f);
        if (attacker.valid()) sim->dealDamage(attacker, hero, 2.0f);
        WCE_EXPECT_TRUE(!sim->isMounted(hero));
        if (auto hv = sim->inspectUnit(hero)) WCE_EXPECT_TRUE(hv->moveSpeed <= baseSpeed + 0.05f);
    }

    // ------------------------------------------------------------------
    // 5. Glyph: learn, level-slot gating, type gating, stat modifiers, clear
    // ------------------------------------------------------------------
    WCE_EXPECT_TRUE(sim->learnGlyph(hero, "glyph.wow.major_execute"));
    {
        // Fresh level-1 hero cannot inscribe into a slot unlocked at level 10.
        EntityHandle lowHero = sim->createUnit(1, "unit.base.hero", 6.0f, 12.0f);
        WCE_EXPECT_TRUE(lowHero.valid());
        if (lowHero.valid()) {
            WCE_EXPECT_TRUE(sim->learnGlyph(lowHero, "glyph.wow.major_execute"));
            WCE_EXPECT_TRUE(!sim->inscribeGlyph(lowHero, 0, "glyph.wow.major_execute"));
            WCE_EXPECT_TRUE(!sim->hasGlyph(lowHero, "glyph.wow.major_execute"));
        }
    }

    // Level the main hero to 35+ so all 6 glyph slots are unlocked.
    sim->addHeroExp(hero, 20000000);
    WCE_EXPECT_TRUE(sim->getHeroLevel(hero) >= 35);
    {
        auto gv = sim->inspectGlyphs(hero);
        WCE_EXPECT_EQ(gv.slots.size(), static_cast<std::size_t>(6));
        int unlockedCount = 0;
        for (const auto& s : gv.slots) if (s.unlocked) ++unlockedCount;
        WCE_EXPECT_EQ(unlockedCount, 6);
    }
    WCE_EXPECT_TRUE(sim->inscribeGlyph(hero, 0, "glyph.wow.major_execute"));
    WCE_EXPECT_TRUE(sim->hasGlyph(hero, "glyph.wow.major_execute"));
    // Major glyph cannot occupy a minor slot (index 3).
    WCE_EXPECT_TRUE(!sim->inscribeGlyph(hero, 3, "glyph.wow.major_execute"));

    // Minor glyph stat bonuses (+4 Str / +8 Sta / +50 MaxHP)
    WCE_EXPECT_TRUE(sim->learnGlyph(hero, "glyph.wow.minor_vitality"));
    auto statsBefore = sim->inspectUnit(hero);
    const float strBefore = statsBefore ? statsBefore->strength : 0.0f;
    const float staBefore = statsBefore ? statsBefore->stamina : 0.0f;
    WCE_EXPECT_TRUE(sim->inscribeGlyph(hero, 3, "glyph.wow.minor_vitality"));
    auto statsAfter = sim->inspectUnit(hero);
    if (statsBefore && statsAfter) {
        WCE_EXPECT_TRUE(statsAfter->strength >= strBefore + 3.9f);
        WCE_EXPECT_TRUE(statsAfter->stamina >= staBefore + 7.9f);
    }

    // Inscribing a class-restricted glyph on the wrong class fails.
    {
        // A real Mage cannot inscribe the warrior-only Execute glyph.
        EntityHandle mageHero = sim->spawnHeroClass(1, "mage", 5.0f, 12.0f);
        WCE_EXPECT_TRUE(mageHero.valid());
        if (mageHero.valid()) {
            sim->addHeroExp(mageHero, 20000000);
            sim->learnGlyph(mageHero, "glyph.wow.major_execute");
            const auto idComp = sim->inspectUnit(mageHero);
            WCE_EXPECT_TRUE(idComp.has_value());
            if (idComp) WCE_EXPECT_TRUE(idComp->heroClass == HeroClass::Mage);
            WCE_EXPECT_TRUE(!sim->inscribeGlyph(mageHero, 0, "glyph.wow.major_execute"));
        }
    }

    WCE_EXPECT_TRUE(sim->clearGlyph(hero, 3));
    WCE_EXPECT_TRUE(!sim->hasGlyph(hero, "glyph.wow.minor_vitality"));

    // ------------------------------------------------------------------
    // 6. Rune: reputation-gated equip, socket/remove, stat modifiers
    // ------------------------------------------------------------------
    WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.ironforge", 0));
    WCE_EXPECT_TRUE(sim->giveItem(hero, "item.prog.runesmith_blade"));
    bool equipped = false;
    for (int s = 0; s < 60 && !equipped; ++s) equipped = sim->equipFromInventory(hero, s);
    WCE_EXPECT_TRUE(!equipped); // requires Ironforge Friendly

    WCE_EXPECT_TRUE(sim->setReputation(1, "faction.wow.ironforge", 3000));
    equipped = false;
    for (int s = 0; s < 60 && !equipped; ++s) equipped = sim->equipFromInventory(hero, s);
    WCE_EXPECT_TRUE(equipped);

    WCE_EXPECT_TRUE(!sim->hasRune(hero, 0));
    WCE_EXPECT_TRUE(sim->giveItem(hero, "item.prog.rune_ruby"));
    auto preRuneStats = sim->inspectUnit(hero);
    const float strPreRune = preRuneStats ? preRuneStats->strength : 0.0f;
    WCE_EXPECT_TRUE(sim->socketRune(hero, 0, "rune.wow.ruby"));
    WCE_EXPECT_TRUE(sim->hasRune(hero, 0));
    auto postRuneStats = sim->inspectUnit(hero);
    if (preRuneStats && postRuneStats) WCE_EXPECT_TRUE(postRuneStats->strength >= strPreRune + 2.9f);

    {
        auto rv = sim->inspectRunes(hero);
        bool sawBlade = false;
        for (const auto& es : rv.equipSlots) {
            if (es.equipSlotIdx == 0 && es.occupied) {
                sawBlade = true;
                WCE_EXPECT_EQ(es.socketCount, 3);
                WCE_EXPECT_TRUE(es.sockets[0].runeId == "rune.wow.ruby");
                WCE_EXPECT_TRUE(es.sockets[1].runeId.empty());
            }
        }
        WCE_EXPECT_TRUE(sawBlade);
    }

    WCE_EXPECT_TRUE(sim->removeRune(hero, 0, 0));
    WCE_EXPECT_TRUE(!sim->hasRune(hero, 0));
    // Removed rune is returned to the bag, so it can be socketed again.
    WCE_EXPECT_TRUE(sim->socketRune(hero, 0, "rune.wow.ruby"));
    WCE_EXPECT_TRUE(sim->hasRune(hero, 0));

    // ------------------------------------------------------------------
    // 6b. Multi gear sets: applyGearSet switches slots in one call / command
    // ------------------------------------------------------------------
    {
        auto gsim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(gsim->initialize(baked, ter, 20261229));
        gsim->startGame();
        EntityHandle gh = gsim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        WCE_EXPECT_TRUE(gh.valid());
        WCE_EXPECT_TRUE(gsim->setHeroLevel(gh, 60));
        WCE_EXPECT_TRUE(gsim->giveItem(gh, "item.base.sword_1h"));
        WCE_EXPECT_TRUE(gsim->giveItem(gh, "item.base.shield_off"));
        WCE_EXPECT_TRUE(gsim->giveItem(gh, "item.base.greatsword_2h"));

        const auto slotOf = [](EquipSlot s) { return static_cast<std::size_t>(s); };
        auto equipmentIdAt = [&](EntityHandle h, EquipSlot s) -> std::string {
            auto iv = gsim->inspectUnit(h);
            if (!iv) return {};
            const auto& ev = iv->equipment[slotOf(s)];
            return ev.occupied ? ev.itemId : std::string{};
        };

        // Set A: sword + shield
        std::vector<std::string> setA(static_cast<std::size_t>(EquipSlot::Count));
        setA[slotOf(EquipSlot::MainHand)] = "item.base.sword_1h";
        setA[slotOf(EquipSlot::OffHand)] = "item.base.shield_off";
        const int32_t changedA = gsim->applyGearSet(gh, setA);
        WCE_EXPECT_TRUE(changedA >= 2);
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::MainHand), std::string("item.base.sword_1h"));
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::OffHand), std::string("item.base.shield_off"));
        // Idempotent when the hero already wears the set.
        WCE_EXPECT_EQ(gsim->applyGearSet(gh, setA), 0);

        // Set B: two-hander only (offhand must end up empty)
        std::vector<std::string> setB(static_cast<std::size_t>(EquipSlot::Count));
        setB[slotOf(EquipSlot::MainHand)] = "item.base.greatsword_2h";
        WCE_EXPECT_TRUE(gsim->applyGearSet(gh, setB) >= 1);
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::MainHand), std::string("item.base.greatsword_2h"));
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::OffHand), std::string{});

        // Command path: switch back to set A through the deterministic command queue.
        std::string csv;
        for (std::size_t i = 0; i < setA.size(); ++i) {
            if (i > 0) csv.push_back(';');
            csv += setA[i];
        }
        SimCommand cmd;
        cmd.tick = gsim->currentTick();
        cmd.player = 1;
        cmd.kind = SimCommandKind::ApplyGearSet;
        cmd.units = {gh};
        cmd.protoOrAbilityId = csv;
        gsim->enqueueCommand(std::move(cmd));
        WCE_EXPECT_TRUE(gsim->stepTick());
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::MainHand), std::string("item.base.sword_1h"));
        WCE_EXPECT_EQ(equipmentIdAt(gh, EquipSlot::OffHand), std::string("item.base.shield_off"));
    }

    // ------------------------------------------------------------------
    // 7. Single-player save/load round-trip (wsave JSON) + world hash
    // ------------------------------------------------------------------
    const std::string saveJson = sim->saveRpgStateJson(1);
    WCE_EXPECT_TRUE(saveJson.find("\"reputation\"") != std::string::npos);
    WCE_EXPECT_TRUE(saveJson.find("\"mounts\"") != std::string::npos);
    WCE_EXPECT_TRUE(saveJson.find("\"glyphs\"") != std::string::npos);
    WCE_EXPECT_TRUE(saveJson.find("runes") != std::string::npos);

    auto simReload = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(simReload->initialize(baked, ter, 777));
    simReload->startGame();
    WCE_EXPECT_TRUE(simReload->loadRpgStateJson(saveJson, 1));
    WCE_EXPECT_EQ(simReload->getReputation(1, "faction.wow.argent_dawn"), 9000);
    WCE_EXPECT_EQ(simReload->getReputation(1, "faction.wow.ironforge"), 3000);
    WCE_EXPECT_TRUE(simReload->hasMount(1, "mount.wow.steed"));
    {
        EntityHandle hero2 = simReload->getMainHero(1);
        WCE_EXPECT_TRUE(hero2.valid());
        if (hero2.valid()) {
            WCE_EXPECT_TRUE(simReload->hasGlyph(hero2, "glyph.wow.major_execute"));
            WCE_EXPECT_TRUE(simReload->hasRune(hero2, 0));
        }
    }

    const uint64_t h1 = sim->computeWorldHash();
    WCE_EXPECT_TRUE(sim->addReputation(1, "faction.wow.argent_dawn", 150));
    const uint64_t h2 = sim->computeWorldHash();
    WCE_EXPECT_TRUE(h1 != h2);

    // ------------------------------------------------------------------
    // 8. v39: Full Haste System (Spell / Melee / Ranged / Omni Haste)
    // ------------------------------------------------------------------
    {
        auto hasteSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(hasteSim->initialize(baked, ter, 20261230));
        hasteSim->startGame();

        EntityHandle mage = hasteSim->spawnHeroClass(1, "mage", 8.0f, 10.0f);
        EntityHandle dummy = hasteSim->createUnit(2, "unit.base.melee", 13.0f, 10.0f);
        WCE_EXPECT_TRUE(mage.valid() && dummy.valid());
        WCE_EXPECT_TRUE(hasteSim->setHeroLevel(mage, 60));
        hasteSim->setUnitHP(dummy, 5000.0f);

        // Verify starter T0 staff + Frostbrand enchant grant spell haste before unequipping to 0% baseline
        WCE_EXPECT_TRUE(hasteSim->getSpellHaste(mage) >= 0.04f);
        // Unequip starter weapon to establish clean 0% haste baseline
        WCE_EXPECT_TRUE(hasteSim->unequipSlot(mage, static_cast<int32_t>(EquipSlot::MainHand)));

        // Baseline: cast Pyroblast (slot 3, cast_time 1.2s, GCD 1.5s) without haste
        WCE_EXPECT_NEAR(hasteSim->getSpellHaste(mage), 0.0f, 1e-4);
        WCE_EXPECT_TRUE(hasteSim->castAbilitySlotOnTarget(mage, 3, dummy, 13.0f, 10.0f));
        auto mv0 = hasteSim->inspectUnit(mage);
        WCE_EXPECT_TRUE(mv0.has_value() && mv0->isCasting);
        const float baseCastSec = mv0 ? mv0->castTotalSec : 0.0f;
        const float baseGcdSec = mv0 ? mv0->gcdTotalSec : 0.0f;
        WCE_EXPECT_NEAR(baseCastSec, 1.2f, 0.05f);
        WCE_EXPECT_NEAR(baseGcdSec, 1.5f, 0.05f);

        // Wait for cast & CD to finish, then equip Dragonwrath (+20% spell haste) + Bloodlust (+30% omni haste = +50% spell haste)
        for (int t = 0; t < 300; ++t) hasteSim->stepTick();
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(mage, "item.wow.dragonwrath"));
        WCE_EXPECT_NEAR(hasteSim->getSpellHaste(mage), 0.20f, 1e-3);
        hasteSim->addBuff(mage, "buff.wow.bloodlust", 10.0f);
        WCE_EXPECT_NEAR(hasteSim->getSpellHaste(mage), 0.50f, 1e-3);
        WCE_EXPECT_NEAR(hasteSim->getMeleeHaste(mage), 0.30f, 1e-3);
        WCE_EXPECT_NEAR(hasteSim->getRangedHaste(mage), 0.30f, 1e-3);

        if (!hasteSim->isUnitAlive(dummy)) {
            dummy = hasteSim->createUnit(2, "unit.base.melee", 13.0f, 10.0f);
            WCE_EXPECT_TRUE(dummy.valid());
        }
        hasteSim->setUnitMana(mage, hasteSim->getUnitMaxMana(mage));
        WCE_EXPECT_TRUE(hasteSim->castAbilitySlotOnTarget(mage, 3, dummy, 13.0f, 10.0f));
        auto mv1 = hasteSim->inspectUnit(mage);
        WCE_EXPECT_TRUE(mv1.has_value() && mv1->isCasting);
        if (mv1) {
            // 1.2s / 1.5 = 0.8s cast time; 1.5s / 1.5 = 1.0s GCD (exact floor)
            WCE_EXPECT_TRUE(mv1->castTotalSec < baseCastSec - 0.30f);
            WCE_EXPECT_NEAR(mv1->castTotalSec, 0.80f, 0.06f);
            WCE_EXPECT_NEAR(mv1->gcdTotalSec, 1.00f, 0.05f);
        }

        // DoT haste: hasted caster applies faster DoT ticks with full tick damage (more total ticks in same duration)
        EntityHandle dotTargetSlow = hasteSim->createUnit(2, "unit.base.tower", 20.0f, 4.0f);
        EntityHandle dotTargetFast = hasteSim->createUnit(2, "unit.base.tower", 20.0f, 18.0f);
        EntityHandle slowCaster = hasteSim->spawnHeroClass(1, "priest", 4.0f, 4.0f);
        WCE_EXPECT_TRUE(hasteSim->setHeroLevel(slowCaster, 60));
        WCE_EXPECT_TRUE(hasteSim->unequipSlot(slowCaster, static_cast<int32_t>(EquipSlot::MainHand)));
        hasteSim->setUnitHP(dotTargetSlow, hasteSim->getUnitMaxHP(dotTargetSlow));
        hasteSim->setUnitHP(dotTargetFast, hasteSim->getUnitMaxHP(dotTargetFast));
        hasteSim->addBuffFromSource(slowCaster, dotTargetSlow, "buff.wow.sw_pain", 4.0f);
        hasteSim->addBuffFromSource(mage, dotTargetFast, "buff.wow.sw_pain", 4.0f);
        const float slowStartHp = hasteSim->getUnitHP(dotTargetSlow);
        const float fastStartHp = hasteSim->getUnitHP(dotTargetFast);
        for (int t = 0; t < 130; ++t) hasteSim->stepTick();
        const float slowDotDmg = slowStartHp - hasteSim->getUnitHP(dotTargetSlow);
        const float fastDotDmg = fastStartHp - hasteSim->getUnitHP(dotTargetFast);
        WCE_EXPECT_TRUE(fastDotDmg > slowDotDmg * 1.25f);

        // Rogue Energy regen accelerates with melee haste; Hunter Focus regen accelerates with ranged haste
        EntityHandle rogue = hasteSim->spawnHeroClass(1, "rogue", 4.0f, 14.0f);
        EntityHandle hunter = hasteSim->spawnHeroClass(1, "hunter", 4.0f, 18.0f);
        WCE_EXPECT_TRUE(hasteSim->setHeroLevel(rogue, 60));
        WCE_EXPECT_TRUE(hasteSim->setHeroLevel(hunter, 60));
        // Equip Warglaives (+8% MH + +8% OH = +16% melee haste) & Rhok'delar (+12% ranged haste) on Lv.60 heroes
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(rogue, "item.weapon.warglaive_mh"));
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(rogue, "item.weapon.warglaive_oh"));
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(hunter, "item.class.rhokdelar"));
        WCE_EXPECT_TRUE(hasteSim->getMeleeHaste(rogue) >= 0.159f);
        WCE_EXPECT_TRUE(hasteSim->getRangedHaste(hunter) >= 0.119f);
        WCE_EXPECT_TRUE(hasteSim->unequipSlot(rogue, static_cast<int32_t>(EquipSlot::MainHand)));
        WCE_EXPECT_TRUE(hasteSim->unequipSlot(rogue, static_cast<int32_t>(EquipSlot::OffHand)));
        WCE_EXPECT_TRUE(hasteSim->unequipSlot(hunter, static_cast<int32_t>(EquipSlot::MainHand)));
        auto rv0 = hasteSim->inspectUnit(rogue);
        auto hv0 = hasteSim->inspectUnit(hunter);
        WCE_EXPECT_TRUE(rv0.has_value() && hv0.has_value());
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(rogue, "item.wow.thunderfury")); // +12% melee haste
        WCE_EXPECT_TRUE(hasteSim->equipItemDirect(hunter, "item.wow.thoridal"));   // +18% ranged haste
        auto rv1 = hasteSim->inspectUnit(rogue);
        auto hv1 = hasteSim->inspectUnit(hunter);
        if (rv0 && rv1) {
            WCE_EXPECT_TRUE(rv1->meleeHastePct >= 0.119f);
            WCE_EXPECT_TRUE(rv1->manaRegen > rv0->manaRegen * 1.08f);
        }
        if (hv0 && hv1) {
            WCE_EXPECT_TRUE(hv1->rangedHastePct >= 0.179f);
            WCE_EXPECT_TRUE(hv1->manaRegen > hv0->manaRegen * 1.12f);
            // Thoridal is a slow 2H bow (seconds/swing); validate the +18% ranged haste actually
            // raises its attack frequency above the weapon's un-hasted cadence.
            const auto* thor = baked.getItemById(ProtoId("item.wow.thoridal"));
            WCE_EXPECT_TRUE(thor != nullptr && thor->weaponAttackSpeed > 0.05f);
            if (thor && thor->weaponAttackSpeed > 0.05f) {
                const float baseBowAps = 1.0f / thor->weaponAttackSpeed;
                WCE_EXPECT_TRUE(hv1->attacksPerSec > baseBowAps * 1.10f);
                WCE_EXPECT_TRUE(hv1->attacksPerSec < baseBowAps * 1.35f);
            }
        }
    }

    // ------------------------------------------------------------------
    // 9. v39: Weapon Skills (Proficiency, Skill-Up, Glancing, Bonus, Granted Ability, Save/Load)
    // ------------------------------------------------------------------
    {
        // Classic WoW glancing damage curve: 300 vs 315 (~65%), 305 vs 315 (~85%), 308 vs 315 (~95%)
        const float g300 = SimWorld::ComputeGlancingDamageMult(300, 315);
        const float g305 = SimWorld::ComputeGlancingDamageMult(305, 315);
        const float g308 = SimWorld::ComputeGlancingDamageMult(308, 315);
        WCE_EXPECT_NEAR(g300, 0.65f, 0.02f);
        WCE_EXPECT_NEAR(g305, 0.85f, 0.02f);
        WCE_EXPECT_NEAR(g308, 0.95f, 0.02f);

        float miss300 = 0.0f, dodge300 = 0.0f, parry300 = 0.0f, crit300 = 0.0f;
        float miss305 = 0.0f, dodge305 = 0.0f, parry305 = 0.0f, crit305 = 0.0f;
        SimWorld::ComputeWeaponSkillTableAdjust(300, 315, miss300, dodge300, parry300, crit300);
        SimWorld::ComputeWeaponSkillTableAdjust(305, 315, miss305, dodge305, parry305, crit305);
        WCE_EXPECT_TRUE(miss305 < miss300);
        WCE_EXPECT_TRUE(dodge305 < dodge300);
        WCE_EXPECT_TRUE(parry305 < parry300);
        WCE_EXPECT_TRUE(crit305 > crit300);

        auto wsSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(wsSim->initialize(baked, ter, 20261231));
        wsSim->startGame();

        EntityHandle war = wsSim->spawnHeroClass(1, "warrior", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(war.valid());
        WCE_EXPECT_TRUE(wsSim->setHeroLevel(war, 60)); // Lv.60 required for Mythic Frostmourne
        const int32_t cap = wsSim->getWeaponSkillMax(war);
        WCE_EXPECT_TRUE(cap >= 50);

        // Equip Frostmourne (Sword2H, +8 sword_2h weapon skill, grants ability.base.frost_nova)
        WCE_EXPECT_TRUE(wsSim->equipItemDirect(war, "item.wow.frostmourne_mythic"));
        WCE_EXPECT_TRUE(wsSim->setWeaponSkill(war, WeaponType::Sword2H, 10));
        WCE_EXPECT_EQ(wsSim->getWeaponSkillBase(war, WeaponType::Sword2H), 10);
        WCE_EXPECT_EQ(wsSim->getWeaponSkill(war, WeaponType::Sword2H), 18); // 10 base + 8 item bonus

        // Verify equipment-granted weapon ability is present in spellbook and marked fromEquipment
        auto hasGrantedFrostNova = [&](EntityHandle h) -> bool {
            auto v = wsSim->inspectUnit(h);
            if (!v) return false;
            for (const auto& ab : v->abilities) {
                if (ab.abilityId == "ability.base.frost_nova" && ab.fromEquipment) return true;
            }
            return false;
        };
        WCE_EXPECT_TRUE(hasGrantedFrostNova(war));

        // Combat attacks raise Sword2H weapon skill above 10 deterministically
        EntityHandle target = wsSim->createUnit(2, "unit.base.tower", 12.5f, 10.0f);
        WCE_EXPECT_TRUE(target.valid());
        wsSim->setUnitHP(target, wsSim->getUnitMaxHP(target));
        wsSim->orderAttackUnit(war, target);
        for (int t = 0; t < 1500; ++t) {
            wsSim->setUnitHP(target, wsSim->getUnitMaxHP(target));
            wsSim->stepTick();
        }
        const int32_t trainedBase = wsSim->getWeaponSkillBase(war, WeaponType::Sword2H);
        WCE_EXPECT_TRUE(trainedBase > 10);

        // Save/load preserves trained weapon skills
        const std::string wsSave = wsSim->saveRpgStateJson(1);
        WCE_EXPECT_TRUE(wsSave.find("\"weapon_skills\"") != std::string::npos);
        auto wsReload = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(wsReload->initialize(baked, ter, 888));
        wsReload->startGame();
        WCE_EXPECT_TRUE(wsReload->loadRpgStateJson(wsSave, 1));
        EntityHandle war2 = wsReload->getMainHero(1);
        WCE_EXPECT_TRUE(war2.valid());
        WCE_EXPECT_EQ(wsReload->getWeaponSkillBase(war2, WeaponType::Sword2H), trainedBase);
        WCE_EXPECT_EQ(wsReload->getWeaponSkill(war2, WeaponType::Sword2H), trainedBase + 8);

        // Unequipping Frostmourne revokes its granted ability and +8 weapon skill bonus
        WCE_EXPECT_TRUE(wsSim->unequipSlot(war, static_cast<int32_t>(EquipSlot::MainHand)));
        WCE_EXPECT_TRUE(!hasGrantedFrostNova(war));
        WCE_EXPECT_EQ(wsSim->getWeaponSkill(war, WeaponType::Sword2H), trainedBase);
    }

    // ------------------------------------------------------------------
    // N. Independent Jump / Fall / Land / Backpedal / Strafe locomotion & Proc trigger ICD
    // ------------------------------------------------------------------
    {
        auto locSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(locSim->initialize(baked, ter, 20261229));
        locSim->startGame();
        TerrainMap openTer;
        openTer.resize(40, 40);
        openTer.rebuildWalkabilityFromCliffs();
        // Hero at center facing +Y (facing = 0 -> fwd = (0, 1)).
        EntityHandle heroLoc = locSim->createUnit(1, "unit.base.hero", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(heroLoc.valid());
        locSim->setUnitFacing(heroLoc, 0.0f);

        auto findUnitSnap = [&](EntityHandle h) -> const UnitSnapshot* {
            auto snap = locSim->buildSnapshotNow();
            // Return static copy via static optional so pointer survives local snap lifetime.
            static thread_local std::optional<UnitSnapshot> cached;
            for (const auto& u : snap.units) {
                if (u.handle == h) { cached = u; return &*cached; }
            }
            return nullptr;
        };
        auto hasBuffId = [](const std::optional<UnitInspectorView>& v, const char* id) {
            if (!v) return false;
            for (const auto& bv : v->buffViews) if (bv.buffId == id) return true;
            for (const auto& b : v->activeBuffs) if (b == id) return true;
            return false;
        };

        // 1) Backpedal: move along -fwd = (0, -1) while facing 0 (0, +1).
        locSim->orderDirectSteer(heroLoc, {0.0f, -1.0f}, 0.6f, true, 0.0f);
        for (int i = 0; i < 3; ++i) locSim->stepTick();
        {
            const auto* us = findUnitSnap(heroLoc);
            WCE_EXPECT_TRUE(us != nullptr && us->locomotion == AnimState::Backpedal);
        }
        // 2) Strafe left (A key relative to camera facing 0): direction (+cos0, -sin0)? We defined left strafe dot
        //    with (cos f, -sin f) so for f=0 left strafe dir is (+1, 0). Verify locomotion reports Strafe_L.
        locSim->orderDirectSteer(heroLoc, {1.0f, 0.0f}, 0.95f, true, 0.0f);
        for (int i = 0; i < 3; ++i) locSim->stepTick();
        {
            const auto* us = findUnitSnap(heroLoc);
            WCE_EXPECT_TRUE(us != nullptr && us->locomotion == AnimState::Strafe_L);
        }
        // 3) Strafe right (opposite direction (-1, 0)).
        locSim->orderDirectSteer(heroLoc, {-1.0f, 0.0f}, 0.95f, true, 0.0f);
        for (int i = 0; i < 3; ++i) locSim->stepTick();
        {
            const auto* us = findUnitSnap(heroLoc);
            WCE_EXPECT_TRUE(us != nullptr && us->locomotion == AnimState::Strafe_R);
        }

        // 4) Jump -> Jump/Fall airborne -> Land after touching ground, independent of Idle anim.
        WCE_EXPECT_TRUE(locSim->jumpUnit(heroLoc));
        locSim->stepTick();
        {
            const auto* us = findUnitSnap(heroLoc);
            WCE_EXPECT_TRUE(us != nullptr && (us->locomotion == AnimState::Jump || us->locomotion == AnimState::Fall));
        }
        bool sawAirborneFall = false;
        bool sawLand = false;
        for (int i = 0; i < 60; ++i) {
            locSim->stepTick();
            const auto* us = findUnitSnap(heroLoc);
            if (!us) break;
            if (us->locomotion == AnimState::Fall) sawAirborneFall = true;
            if (us->locomotion == AnimState::Land) { sawLand = true; break; }
        }
        WCE_EXPECT_TRUE(sawAirborneFall);
        WCE_EXPECT_TRUE(sawLand);

        // 5) Proc trigger + internal cooldown: Crusader enchant self-buff & body flowing glow.
        // Create a controlled enchant derived from crusader with 100% proc chance and 5s ICD.
        ObjectDatabase procDb = demo.objectDb;
        WCE_EXPECT_TRUE(procDb.createDerived("enchant.test.crusader_100", "enchant.base.crusader") != nullptr);
        WCE_EXPECT_TRUE(procDb.setField("enchant.test.crusader_100", "proc_chance", 1.0));
        WCE_EXPECT_TRUE(procDb.setField("enchant.test.crusader_100", "proc_cooldown_sec", 5.0));
        WCE_EXPECT_TRUE(procDb.setField("enchant.test.crusader_100", "proc_self_buff", std::string("buff.proc.crusader_light")));
        WCE_EXPECT_TRUE(procDb.setField("enchant.test.crusader_100", "proc_glow_sec", 3.0));
        BakedObjectDB procBaked = procDb.bake();
        TerrainMap procTer;
        procTer.resize(32, 32);
        procTer.rebuildWalkabilityFromCliffs();
        auto procSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(procSim->initialize(procBaked, procTer, 777));
        procSim->startGame();
        EntityHandle heroP = procSim->createUnit(1, "unit.base.hero", 15.0f, 15.0f);
        EntityHandle mobP = procSim->createUnit(2, "unit.base.melee", 16.0f, 15.0f);
        WCE_EXPECT_TRUE(heroP.valid() && mobP.valid());
        procSim->setUnitHP(mobP, 500000.0f);
        WCE_EXPECT_TRUE(procSim->equipItemDirect(heroP, "item.base.sword_1h"));
        WCE_EXPECT_TRUE(procSim->enchantEquipSlot(heroP, static_cast<int32_t>(EquipSlot::MainHand), "enchant.test.crusader_100"));
        procSim->orderAttackUnit(heroP, mobP);
        bool procTriggered = false;
        bool glowObserved = false;
        for (int i = 0; i < 150 && !procTriggered; ++i) {
            procSim->stepTick();
            const auto v = procSim->inspectUnit(heroP);
            if (hasBuffId(v, "buff.proc.crusader_light")) {
                procTriggered = true;
                for (const auto& u : procSim->buildSnapshotNow().units) {
                    if (u.handle == heroP && u.procGlowStrength > 0.0f) glowObserved = true;
                }
            }
        }
        WCE_EXPECT_TRUE(procTriggered);
        WCE_EXPECT_TRUE(glowObserved);
        // Remove buff manually via expose? Simulate expiry or use removeBuff through host? Use buff duration override=0
        // Verify ICD prevents immediate re-trigger even after clearing active buff instances via removeBuff.
        procSim->removeBuff(heroP, "buff.proc.crusader_light");
        for (int i = 0; i < 40; ++i) procSim->stepTick();
        WCE_EXPECT_TRUE(!hasBuffId(procSim->inspectUnit(heroP), "buff.proc.crusader_light"));
    }

    // ------------------------------------------------------------------
    // 11. BoP/BoE item binding: bind on pickup / on equip, drop blocked, save round-trip
    // ------------------------------------------------------------------
    {
        auto bsim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(bsim->initialize(baked, ter, 20261230));
        bsim->startGame();
        EntityHandle bh = bsim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        WCE_EXPECT_TRUE(bh.valid());
        auto bagSlotOf = [&](EntityHandle h, const std::string& itemId) -> int32_t {
            auto iv = bsim->inspectUnit(h);
            if (!iv) return -1;
            for (const auto& s : iv->inventory) {
                if (s.occupied && s.itemId == itemId) return s.slot;
            }
            return -1;
        };
        auto bagBoundAt = [&](EntityHandle h, int32_t slot) -> bool {
            auto iv = bsim->inspectUnit(h);
            if (!iv || slot < 0 || slot >= static_cast<int32_t>(iv->inventory.size())) return false;
            return iv->inventory[static_cast<std::size_t>(slot)].bound;
        };

        // BoP (loot-table drop): bound as soon as it enters the bag, cannot be dropped
        WCE_EXPECT_TRUE(bsim->setHeroLevel(bh, 60));
        WCE_EXPECT_TRUE(bsim->giveItem(bh, "item.base.frostwolf_ring"));
        const int32_t bopSlot = bagSlotOf(bh, "item.base.frostwolf_ring");
        WCE_EXPECT_TRUE(bopSlot >= 0);
        WCE_EXPECT_TRUE(bagBoundAt(bh, bopSlot));
        WCE_EXPECT_TRUE(!bsim->dropItemSlot(bh, bopSlot));

        // BoE (crafted): tradeable until equipped, then bound
        WCE_EXPECT_TRUE(bsim->giveItem(bh, "item.base.frost_blade"));
        const int32_t boeSlot = bagSlotOf(bh, "item.base.frost_blade");
        WCE_EXPECT_TRUE(boeSlot >= 0);
        WCE_EXPECT_TRUE(!bagBoundAt(bh, boeSlot));
        WCE_EXPECT_TRUE(bsim->dropItemSlot(bh, boeSlot)); // unbound item may be dropped
        WCE_EXPECT_TRUE(bsim->giveItem(bh, "item.base.frost_blade"));
        const int32_t boeSlot2 = bagSlotOf(bh, "item.base.frost_blade");
        WCE_EXPECT_TRUE(boeSlot2 >= 0 && !bagBoundAt(bh, boeSlot2));
        WCE_EXPECT_TRUE(bsim->equipFromInventory(bh, boeSlot2));
        {
            auto iv = bsim->inspectUnit(bh);
            WCE_EXPECT_TRUE(iv.has_value());
            if (iv) {
                const auto& ev = iv->equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
                WCE_EXPECT_EQ(ev.itemId, std::string("item.base.frost_blade"));
                WCE_EXPECT_TRUE(ev.bound);
            }
        }

        // Bound flags survive save/load (equipment + bag)
        const std::string bindingSave = bsim->saveRpgStateJson(1);
        auto rsim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(rsim->initialize(baked, ter, 20261231));
        rsim->startGame();
        WCE_EXPECT_TRUE(rsim->loadRpgStateJson(bindingSave, 1));
        EntityHandle rh = rsim->getMainHero(1);
        WCE_EXPECT_TRUE(rh.valid());
        auto rv = rsim->inspectUnit(rh);
        WCE_EXPECT_TRUE(rv.has_value());
        if (rv) {
            const auto& ev = rv->equipment[static_cast<std::size_t>(EquipSlot::MainHand)];
            WCE_EXPECT_EQ(ev.itemId, std::string("item.base.frost_blade"));
            WCE_EXPECT_TRUE(ev.bound);
            bool ringBound = false;
            for (const auto& s : rv->inventory) {
                if (s.occupied && s.itemId == "item.base.frostwolf_ring") ringBound = s.bound;
            }
            WCE_EXPECT_TRUE(ringBound);
        }
    }


    // ------------------------------------------------------------------
    // 12. High-tier jewelry / off-hand focus haste & buff.proc.arcane_surge spell haste
    // ------------------------------------------------------------------
    {
        // A) Baked data verification: all 20 T4-T7 nonset focus/neck/ring items follow expected haste ladder,
        //    pure defense shields remain 0% haste, and buff.proc.arcane_surge carries +15% spell haste.
        constexpr float kFocusLadder[4] = {0.03f, 0.04f, 0.05f, 0.06f};
        constexpr float kNeckLadder[4]  = {0.04f, 0.05f, 0.07f, 0.08f};
        constexpr float kRingLadder[4]  = {0.03f, 0.04f, 0.06f, 0.07f};
        for (int t = 4; t <= 7; ++t) {
            const std::size_t idx = static_cast<std::size_t>(t - 4);
            const auto* foc = baked.getItemById(ProtoId("item.nonset.focus_t" + std::to_string(t)));
            const auto* np  = baked.getItemById(ProtoId("item.nonset.neck_phys_t" + std::to_string(t)));
            const auto* nm  = baked.getItemById(ProtoId("item.nonset.neck_mag_t" + std::to_string(t)));
            const auto* rp  = baked.getItemById(ProtoId("item.nonset.ring_phys_t" + std::to_string(t)));
            const auto* rm  = baked.getItemById(ProtoId("item.nonset.ring_mag_t" + std::to_string(t)));
            const auto* sh  = baked.getItemById(ProtoId("item.nonset.shield_t" + std::to_string(t)));
            WCE_EXPECT_TRUE(foc && np && nm && rp && rm && sh);
            if (foc) WCE_EXPECT_NEAR(foc->bonusSpellHaste, kFocusLadder[idx], 1e-4f);
            if (np) {
                WCE_EXPECT_NEAR(np->bonusMeleeHaste, kNeckLadder[idx], 1e-4f);
                WCE_EXPECT_NEAR(np->bonusRangedHaste, kNeckLadder[idx], 1e-4f);
            }
            if (nm) WCE_EXPECT_NEAR(nm->bonusSpellHaste, kNeckLadder[idx], 1e-4f);
            if (rp) {
                WCE_EXPECT_NEAR(rp->bonusMeleeHaste, kRingLadder[idx], 1e-4f);
                WCE_EXPECT_NEAR(rp->bonusRangedHaste, kRingLadder[idx], 1e-4f);
            }
            if (rm) WCE_EXPECT_NEAR(rm->bonusSpellHaste, kRingLadder[idx], 1e-4f);
            if (sh) {
                WCE_EXPECT_NEAR(sh->bonusHaste, 0.0f, 1e-5f);
                WCE_EXPECT_NEAR(sh->bonusSpellHaste, 0.0f, 1e-5f);
                WCE_EXPECT_NEAR(sh->bonusMeleeHaste, 0.0f, 1e-5f);
                WCE_EXPECT_NEAR(sh->bonusRangedHaste, 0.0f, 1e-5f);
            }
        }
        const auto* dnShield = baked.getItemById(ProtoId("item.wow.dn_shield"));
        WCE_EXPECT_TRUE(dnShield != nullptr);
        if (dnShield) {
            WCE_EXPECT_NEAR(dnShield->bonusHaste + dnShield->bonusSpellHaste +
                            dnShield->bonusMeleeHaste + dnShield->bonusRangedHaste, 0.0f, 1e-5f);
        }
        const auto* surgeBuff = baked.getBuffById(ProtoId("buff.proc.arcane_surge"));
        WCE_EXPECT_TRUE(surgeBuff != nullptr);
        if (surgeBuff) {
            WCE_EXPECT_NEAR(surgeBuff->spellHastePct, 0.15f, 1e-4f);
        }

        // B) Runtime SimWorld verification: caster jewelry/focus, shaman totem shield, physical/omni rings,
        //    and buff.proc.arcane_surge cast-time & GCD reduction + stacking.
        auto jSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(jSim->initialize(baked, ter, 20261232));
        jSim->startGame();

        auto stripAllEquipment = [&](EntityHandle h) {
            auto iv = jSim->inspectUnit(h);
            if (!iv) return;
            for (std::size_t s = 0; s < iv->equipment.size(); ++s) {
                if (iv->equipment[s].occupied) {
                    jSim->unequipSlot(h, static_cast<int32_t>(s));
                }
            }
        };

        // 1) Caster high-tier jewelry + T7 off-hand focus + buff.proc.arcane_surge
        EntityHandle mage = jSim->spawnHeroClass(1, "mage", 8.0f, 10.0f);
        EntityHandle dummy = jSim->createUnit(2, "unit.base.melee", 13.0f, 10.0f);
        WCE_EXPECT_TRUE(mage.valid() && dummy.valid());
        WCE_EXPECT_TRUE(jSim->setHeroLevel(mage, 60));
        jSim->setUnitHP(dummy, 50000.0f);
        stripAllEquipment(mage);
        WCE_EXPECT_NEAR(jSim->getSpellHaste(mage), 0.0f, 1e-4f);

        // Baseline Pyroblast (slot 3: 1.2s cast, 1.5s GCD) under 0% haste
        WCE_EXPECT_TRUE(jSim->castAbilitySlotOnTarget(mage, 3, dummy, 13.0f, 10.0f));
        auto mBase = jSim->inspectUnit(mage);
        WCE_EXPECT_TRUE(mBase.has_value() && mBase->isCasting);
        const float baseCast = mBase ? mBase->castTotalSec : 0.0f;
        const float baseGcd  = mBase ? mBase->gcdTotalSec : 0.0f;
        WCE_EXPECT_NEAR(baseCast, 1.20f, 0.05f);
        WCE_EXPECT_NEAR(baseGcd,  1.50f, 0.05f);
        for (int t = 0; t < 300; ++t) jSim->stepTick();

        // Apply buff.proc.arcane_surge alone (+15% spell haste, 0% melee/ranged haste)
        jSim->addBuff(mage, "buff.proc.arcane_surge", 8.0f);
        WCE_EXPECT_NEAR(jSim->getSpellHaste(mage),  0.15f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(mage),  0.00f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getRangedHaste(mage), 0.00f, 1e-3f);

        if (!jSim->isUnitAlive(dummy)) {
            dummy = jSim->createUnit(2, "unit.base.melee", 13.0f, 10.0f);
            WCE_EXPECT_TRUE(dummy.valid());
        }
        jSim->setUnitMana(mage, jSim->getUnitMaxMana(mage));
        WCE_EXPECT_TRUE(jSim->castAbilitySlotOnTarget(mage, 3, dummy, 13.0f, 10.0f));
        auto mSurge = jSim->inspectUnit(mage);
        WCE_EXPECT_TRUE(mSurge.has_value() && mSurge->isCasting);
        if (mSurge) {
            // 1.2s / 1.15 = 1.043s cast; 1.5s / 1.15 = 1.304s GCD
            WCE_EXPECT_TRUE(mSurge->castTotalSec < baseCast - 0.12f);
            WCE_EXPECT_NEAR(mSurge->castTotalSec, 1.20f / 1.15f, 0.05f);
            WCE_EXPECT_NEAR(mSurge->gcdTotalSec,  1.50f / 1.15f, 0.05f);
        }

        // Stack high-tier caster jewelry & off-hand focus on top of buff.proc.arcane_surge:
        // arcane_signet (+10%) + spirit_pendant (+7%) + focus_t7 (+6%) + ring_mag_t7 (+7%) = +30% gear -> +45% total
        WCE_EXPECT_TRUE(jSim->equipItemDirect(mage, "item.equip.arcane_signet"));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(mage, "item.equip.spirit_pendant"));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(mage, "item.nonset.focus_t7"));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(mage, "item.nonset.ring_mag_t7"));
        WCE_EXPECT_NEAR(jSim->getSpellHaste(mage), 0.45f, 1e-3f);

        // Removing buff.proc.arcane_surge restores exact gear spell haste (+30%)
        jSim->removeBuff(mage, "buff.proc.arcane_surge");
        WCE_EXPECT_NEAR(jSim->getSpellHaste(mage), 0.30f, 1e-3f);

        // Swapping neck to sapphire_amulet (+6% instead of +7%) updates spell haste cleanly to +29%
        WCE_EXPECT_TRUE(jSim->equipItemDirect(mage, "item.jewel.sapphire_amulet"));
        WCE_EXPECT_NEAR(jSim->getSpellHaste(mage), 0.29f, 1e-3f);

        // 2) Shaman spell off-hand shield (item.weapon.totem_shield: +6% spell haste)
        EntityHandle shaman = jSim->spawnHeroClass(1, "shaman", 8.0f, 14.0f);
        WCE_EXPECT_TRUE(shaman.valid());
        WCE_EXPECT_TRUE(jSim->setHeroLevel(shaman, 60));
        stripAllEquipment(shaman);
        WCE_EXPECT_NEAR(jSim->getSpellHaste(shaman), 0.0f, 1e-4f);
        WCE_EXPECT_TRUE(jSim->equipItemDirect(shaman, "item.weapon.totem_shield"));
        WCE_EXPECT_NEAR(jSim->getSpellHaste(shaman), 0.06f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(shaman), 0.00f, 1e-3f);

        // 3) Physical & omni-haste high-tier jewelry (frostwolf_ring, topaz_band, ruby_ring, neck_phys_t7, argent_signet)
        EntityHandle hunter = jSim->spawnHeroClass(1, "hunter", 8.0f, 18.0f);
        WCE_EXPECT_TRUE(hunter.valid());
        WCE_EXPECT_TRUE(jSim->setHeroLevel(hunter, 60));
        stripAllEquipment(hunter);
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(hunter),  0.0f, 1e-4f);
        WCE_EXPECT_NEAR(jSim->getRangedHaste(hunter), 0.0f, 1e-4f);

        // frostwolf_ring (+8% melee/ranged) + topaz_band (+6% melee/ranged) + neck_phys_t7 (+8% melee/ranged) = +22%
        WCE_EXPECT_TRUE(jSim->equipItemDirect(hunter, "item.base.frostwolf_ring"));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(hunter, "item.jewel.topaz_band"));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(hunter, "item.nonset.neck_phys_t7"));
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(hunter),  0.22f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getRangedHaste(hunter), 0.22f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getSpellHaste(hunter),  0.00f, 1e-3f);

        // Replace Ring1 with ruby_ring (+6% melee only) -> melee +20%, ranged +14%
        WCE_EXPECT_TRUE(jSim->unequipSlot(hunter, static_cast<int32_t>(EquipSlot::Ring1)));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(hunter, "item.jewel.ruby_ring"));
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(hunter),  0.20f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getRangedHaste(hunter), 0.14f, 1e-3f);

        // Replace Ring2 with argent_signet (+4% omni haste, requires Argent Dawn Friendly)
        WCE_EXPECT_TRUE(jSim->setReputation(1, "faction.wow.argent_dawn", 3000));
        WCE_EXPECT_TRUE(jSim->unequipSlot(hunter, static_cast<int32_t>(EquipSlot::Ring2)));
        WCE_EXPECT_TRUE(jSim->equipItemDirect(hunter, "item.prog.argent_signet"));
        WCE_EXPECT_NEAR(jSim->getSpellHaste(hunter),  0.04f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getMeleeHaste(hunter),  0.18f, 1e-3f);
        WCE_EXPECT_NEAR(jSim->getRangedHaste(hunter), 0.12f, 1e-3f);
    }

    // ------------------------------------------------------------------
    // 13. Hero 3D weapon snapshot propagation & WoW combat unsheath/sheath state
    // ------------------------------------------------------------------
    {
        auto wSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(wSim->initialize(baked, ter, 20261233));
        wSim->startGame();

        EntityHandle war = wSim->spawnHeroClass(1, "warrior", 12.0f, 12.0f);
        WCE_EXPECT_TRUE(war.valid());

        auto findSnap = [&](EntityHandle h) -> std::optional<UnitSnapshot> {
            RenderSnapshot rs = wSim->buildSnapshotNow();
            for (const auto& u : rs.units) {
                if (u.handle == h) return u;
            }
            return std::nullopt;
        };

        // 1) Fresh out-of-combat warrior starts with T0 Greatsword (2H Sword) sheathed
        auto s0 = findSnap(war);
        WCE_EXPECT_TRUE(s0.has_value());
        if (s0) {
            WCE_EXPECT_TRUE(s0->hasEquipmentSlots);
            WCE_EXPECT_EQ(s0->mainHandItemId, std::string("item.nonset.greatsword_t1"));
            WCE_EXPECT_TRUE(s0->mainHandWeaponType == WeaponType::Sword2H);
            WCE_EXPECT_TRUE(s0->mainHandHandedness == WeaponHandedness::TwoHand);
            WCE_EXPECT_TRUE(!s0->weaponsUnsheathed);
        }

        // Level up to 60 for high-tier weapon/armor visual swap tests
        WCE_EXPECT_TRUE(wSim->setHeroLevel(war, 60));

        // 2) Swapping 2H Axe -> 2H Sword immediately updates snapshot weaponType & itemId
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.class.gorehowl"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.wow.frostmourne_mythic"));
        auto s1 = findSnap(war);
        WCE_EXPECT_TRUE(s1.has_value());
        if (s1) {
            WCE_EXPECT_EQ(s1->mainHandItemId, std::string("item.wow.frostmourne_mythic"));
            WCE_EXPECT_TRUE(s1->mainHandWeaponType == WeaponType::Sword2H);
            WCE_EXPECT_TRUE(s1->mainHandHandedness == WeaponHandedness::TwoHand);
        }

        // 3) Swapping to Dual-Wield (1H Axe + 1H Sword) populates both MainHand & OffHand
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.nonset.axe1_t2"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.base.sword_1h"));
        auto s2 = findSnap(war);
        WCE_EXPECT_TRUE(s2.has_value());
        if (s2) {
            WCE_EXPECT_TRUE(s2->mainHandWeaponType == WeaponType::Axe1H);
            WCE_EXPECT_TRUE(s2->mainHandHandedness == WeaponHandedness::OneHand);
            WCE_EXPECT_TRUE(s2->offHandWeaponType == WeaponType::Sword1H);
            WCE_EXPECT_TRUE(s2->offHandHandedness == WeaponHandedness::OneHand);
            WCE_EXPECT_EQ(static_cast<int>(s2->weaponVisualKind), 3);
            WCE_EXPECT_TRUE(!s2->weaponsUnsheathed);
        }

        // 4) Ordering an attack (AttackUnit) and fighting immediately unsheaths weapons into hands!
        EntityHandle foe = wSim->createUnit(2, "unit.base.melee", 14.0f, 12.0f);
        WCE_EXPECT_TRUE(foe.valid());
        wSim->orderAttackUnit(war, foe);
        wSim->stepTick();
        auto s3 = findSnap(war);
        WCE_EXPECT_TRUE(s3.has_value());
        if (s3) {
            WCE_EXPECT_TRUE(s3->weaponsUnsheathed);
        }

        // 5) Stopping combat (StopUnits) and letting combat timeout elapse sheaths weapons back to hips/back!
        wSim->removeUnit(foe);
        SimCommand stopCmd;
        stopCmd.kind = SimCommandKind::StopUnits;
        stopCmd.player = 1;
        stopCmd.units = {war};
        wSim->enqueueCommand(std::move(stopCmd));
        for (int t = 0; t < 180; ++t) wSim->stepTick();
        auto s4 = findSnap(war);
        WCE_EXPECT_TRUE(s4.has_value());
        if (s4) {
            WCE_EXPECT_TRUE(!s4->inCombat);
            WCE_EXPECT_TRUE(!s4->weaponsUnsheathed);
        }

        // 6) Modular 3D armor visual propagation: equipping/swapping/unequipping Head/Shoulder/Chest/Legs/Hands/Feet
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.base.crusader_helm"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.nonset.plate_str_shoulder_t3"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.base.crusader_chest"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.base.crusader_legs"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.nonset.plate_str_hands_t3"));
        WCE_EXPECT_TRUE(wSim->equipItemDirect(war, "item.base.crusader_boots"));
        auto s5 = findSnap(war);
        WCE_EXPECT_TRUE(s5.has_value());
        if (s5) {
            WCE_EXPECT_TRUE(s5->armorVisuals.head.equipped && s5->armorVisuals.head.itemId == "item.base.crusader_helm");
            WCE_EXPECT_TRUE(s5->armorVisuals.shoulder.equipped && s5->armorVisuals.shoulder.itemId == "item.nonset.plate_str_shoulder_t3");
            WCE_EXPECT_TRUE(s5->armorVisuals.chest.equipped && s5->armorVisuals.chest.setId == "set.base.crusader");
            WCE_EXPECT_TRUE(s5->armorVisuals.legs.equipped && s5->armorVisuals.hands.equipped && s5->armorVisuals.feet.equipped);
        }
        WCE_EXPECT_TRUE(wSim->unequipSlot(war, static_cast<int32_t>(EquipSlot::Head)));
        auto s6 = findSnap(war);
        WCE_EXPECT_TRUE(s6.has_value() && !s6->armorVisuals.head.equipped);
    }

    // ------------------------------------------------------------------
    // 13. v44 Enchanter NPC: salvage gear -> materials, material-gated enchant & gem socketing
    // ------------------------------------------------------------------
    {
        auto esim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(esim->initialize(baked, ter, 20261229));
        esim->startGame();

        EntityHandle heroE = esim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        WCE_EXPECT_TRUE(esim->setHeroLevel(heroE, 60));
        // Place enchanter far away first (>12m) to verify range gating
        EntityHandle farEnch = esim->createUnit(0, "unit.npc.enchanter", 30.0f, 12.0f);
        WCE_EXPECT_TRUE(heroE.valid() && farEnch.valid());
        WCE_EXPECT_EQ(esim->allEnchanterNpcs().size(), std::size_t{1});
        WCE_EXPECT_TRUE(!esim->nearestEnchanterInRange(heroE).valid());

        WCE_EXPECT_TRUE(esim->equipItemDirect(heroE, "item.nonset.sword1_t4"));
        WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.base.crusader_chest"));
        WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.base.potion_hp"));
        auto findBagSlot = [&](const std::string& id) -> int32_t {
            auto iv = esim->inspectUnit(heroE);
            if (!iv) return -1;
            for (const auto& s : iv->inventory) {
                if (s.occupied && s.itemId == id) return s.slot;
            }
            return -1;
        };

        const int32_t chestSlot = findBagSlot("item.base.crusader_chest");
        const int32_t potionSlot = findBagSlot("item.base.potion_hp");
        WCE_EXPECT_TRUE(chestSlot >= 0 && potionSlot >= 0);

        // Preview rejects non-equipment and accepts equipment
        WCE_EXPECT_TRUE(!esim->previewSalvage(heroE, potionSlot).ok);
        auto chestPrev = esim->previewSalvage(heroE, chestSlot);
        WCE_EXPECT_TRUE(chestPrev.ok && !chestPrev.yield.empty());

        // Out of range: salvage / enchant / gem socket must fail
        WCE_EXPECT_TRUE(!esim->salvageInventoryItem(heroE, farEnch, chestSlot));
        WCE_EXPECT_TRUE(!esim->enchantViaNpc(heroE, farEnch, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.fiery"));
        WCE_EXPECT_TRUE(!esim->socketGemViaNpc(heroE, farEnch, static_cast<int32_t>(EquipSlot::MainHand), "rune.wow.ruby"));

        // Spawn an Enchanter NPC right next to the hero
        EntityHandle nearEnch = esim->createUnit(0, "unit.npc.enchanter", 10.5f, 12.0f);
        WCE_EXPECT_TRUE(nearEnch.valid());
        WCE_EXPECT_TRUE(esim->nearestEnchanterInRange(heroE) == nearEnch);

        // Salvage equipment at Enchanter NPC -> grants materials and consumes the gear
        WCE_EXPECT_TRUE(esim->salvageInventoryItem(heroE, nearEnch, chestSlot));
        WCE_EXPECT_TRUE(findBagSlot("item.base.crusader_chest") < 0);
        int32_t totalMats = esim->countItem(heroE, "item.mat.arcane_dust")
                          + esim->countItem(heroE, "item.mat.magic_essence")
                          + esim->countItem(heroE, "item.mat.void_crystal")
                          + esim->countItem(heroE, "item.mat.nexus_core")
                          + esim->countItem(heroE, "item.mat.gem_shard")
                          + esim->countItem(heroE, "item.mat.radiant_gem")
                          + esim->countItem(heroE, "item.mat.prismatic_gem");
        WCE_EXPECT_TRUE(totalMats > 0);

        // Batch salvage via SimCommandKind::SalvageItem (slotIndex = -1, level = maxRarity 2)
        WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.base.sword_1h"));
        WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.base.boots_speed"));
        {
            SimCommand bcmd;
            bcmd.tick = esim->currentTick();
            bcmd.player = 1;
            bcmd.kind = SimCommandKind::SalvageItem;
            bcmd.units = {heroE, nearEnch};
            bcmd.slotIndex = -1;
            bcmd.level = 2;
            esim->submitCommand(std::move(bcmd));
            esim->stepTick();
        }
        WCE_EXPECT_TRUE(findBagSlot("item.base.sword_1h") < 0);
        WCE_EXPECT_TRUE(findBagSlot("item.base.boots_speed") < 0);
        // Consumable potion must remain untouched by batch salvage
        WCE_EXPECT_TRUE(findBagSlot("item.base.potion_hp") >= 0);

        auto setPlayerGold = [&](int32_t target) {
            esim->addGold(1, target - esim->getGold(1));
        };

        // Enchant via NPC fails when gold is 0 or materials are missing
        setPlayerGold(0);
        WCE_EXPECT_TRUE(!esim->enchantViaNpc(heroE, nearEnch, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.fiery"));

        // Grant exact materials + gold for enchant.base.fiery (arcane_dust:3, magic_essence:2, 120 gold)
        setPlayerGold(500);
        for (int i = 0; i < 3; ++i) WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.mat.arcane_dust"));
        for (int i = 0; i < 2; ++i) WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.mat.magic_essence"));
        const int32_t dustBeforeEnch = esim->countItem(heroE, "item.mat.arcane_dust");
        const int32_t essBeforeEnch = esim->countItem(heroE, "item.mat.magic_essence");
        const int32_t goldBeforeEnch = esim->getGold(1);
        {
            SimCommand ecmd;
            ecmd.tick = esim->currentTick();
            ecmd.player = 1;
            ecmd.kind = SimCommandKind::EnchantSlot;
            ecmd.units = {heroE, nearEnch};
            ecmd.slotIndex = static_cast<int32_t>(EquipSlot::MainHand);
            ecmd.protoOrAbilityId = "enchant.base.fiery";
            esim->submitCommand(std::move(ecmd));
            esim->stepTick();
        }
        WCE_EXPECT_EQ(esim->countItem(heroE, "item.mat.arcane_dust"), dustBeforeEnch - 3);
        WCE_EXPECT_EQ(esim->countItem(heroE, "item.mat.magic_essence"), essBeforeEnch - 2);
        WCE_EXPECT_EQ(esim->getGold(1), goldBeforeEnch - 120);
        {
            auto iv = esim->inspectUnit(heroE);
            WCE_EXPECT_TRUE(iv.has_value());
            if (iv) {
                WCE_EXPECT_EQ(iv->equipment[static_cast<std::size_t>(EquipSlot::MainHand)].enchantId,
                              std::string("enchant.base.fiery"));
            }
        }
        // Re-applying the same enchant must fail without charging again
        WCE_EXPECT_TRUE(!esim->enchantViaNpc(heroE, nearEnch, static_cast<int32_t>(EquipSlot::MainHand), "enchant.base.fiery"));
        WCE_EXPECT_EQ(esim->getGold(1), goldBeforeEnch - 120);

        // Gem socketing via NPC with materials (rune.wow.ruby: gem_shard:3, arcane_dust:2, 80 gold)
        // First verify fails when gold is 0
        setPlayerGold(0);
        WCE_EXPECT_TRUE(!esim->socketGemViaNpc(heroE, nearEnch, static_cast<int32_t>(EquipSlot::MainHand), "rune.wow.ruby"));

        setPlayerGold(300);
        for (int i = 0; i < 3; ++i) WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.mat.gem_shard"));
        for (int i = 0; i < 2; ++i) WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.mat.arcane_dust"));
        const int32_t shardBefore = esim->countItem(heroE, "item.mat.gem_shard");
        const int32_t dustBeforeGem = esim->countItem(heroE, "item.mat.arcane_dust");
        const float strBeforeGem = esim->inspectUnit(heroE)->strength;
        {
            SimCommand gcmd;
            gcmd.tick = esim->currentTick();
            gcmd.player = 1;
            gcmd.kind = SimCommandKind::SocketGemAtNpc;
            gcmd.units = {heroE, nearEnch};
            gcmd.slotIndex = static_cast<int32_t>(EquipSlot::MainHand);
            gcmd.protoOrAbilityId = "rune.wow.ruby";
            esim->submitCommand(std::move(gcmd));
            esim->stepTick();
        }
        WCE_EXPECT_TRUE(esim->hasRune(heroE, static_cast<int32_t>(EquipSlot::MainHand)));
        WCE_EXPECT_EQ(esim->countItem(heroE, "item.mat.gem_shard"), shardBefore - 3);
        WCE_EXPECT_EQ(esim->countItem(heroE, "item.mat.arcane_dust"), dustBeforeGem - 2);
        WCE_EXPECT_EQ(esim->getGold(1), 220);
        WCE_EXPECT_TRUE(esim->inspectUnit(heroE)->strength >= strBeforeGem + 2.5f);

        // Verify a ready-made gem in bag is consumed directly without deducting materials/gold
        WCE_EXPECT_TRUE(esim->equipItemDirect(heroE, "item.nonset.leather_agi_feet_t3"));
        WCE_EXPECT_TRUE(esim->giveItem(heroE, "item.prog.rune_sapphire"));
        const int32_t goldBeforeBagGem = esim->getGold(1);
        const int32_t shardBeforeBagGem = esim->countItem(heroE, "item.mat.gem_shard");
        WCE_EXPECT_TRUE(esim->socketGemViaNpc(heroE, nearEnch, static_cast<int32_t>(EquipSlot::Feet), "rune.wow.sapphire"));
        WCE_EXPECT_TRUE(esim->hasRune(heroE, static_cast<int32_t>(EquipSlot::Feet)));
        WCE_EXPECT_EQ(esim->getGold(1), goldBeforeBagGem);
        WCE_EXPECT_EQ(esim->countItem(heroE, "item.mat.gem_shard"), shardBeforeBagGem);
    }

    // ------------------------------------------------------------------
    // 14. Ironforge kill reputation (ogre/molten/fel/scarlet/boss) & Dungeon Clear Ironforge reputation
    // ------------------------------------------------------------------
    {
        auto irSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(irSim->initialize(baked, ter, 20261235));
        irSim->startGame();
        EntityHandle heroIr = irSim->spawnHeroClass(1, "warrior", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(heroIr.valid());
        WCE_EXPECT_TRUE(irSim->setHeroLevel(heroIr, 60));

        const int32_t if0 = irSim->getReputation(1, "faction.wow.ironforge");
        const int32_t ad0 = irSim->getReputation(1, "faction.wow.argent_dawn");

        auto killAndCheck = [&](const char* protoId, const char* expectedFaction, int32_t expectedDelta) {
            const int32_t before = irSim->getReputation(1, expectedFaction);
            EntityHandle mob = irSim->createUnit(2, protoId, 13.0f, 10.0f);
            WCE_EXPECT_TRUE(mob.valid());
            if (mob.valid()) {
                irSim->dealDamage(heroIr, mob, 1.0e7f);
                WCE_EXPECT_EQ(irSim->getReputation(1, expectedFaction), before + expectedDelta);
            }
        };

        killAndCheck("unit.dgn.ogre_mauler",      "faction.wow.ironforge",   150);
        killAndCheck("unit.dgn.molten_firelord",  "faction.wow.ironforge",   250);
        killAndCheck("unit.dgn.bt_fel_guard",     "faction.wow.ironforge",   150);
        killAndCheck("unit.dgn.scarlet_zealot",   "faction.wow.ironforge",   100);
        killAndCheck("unit.wow.ragnaros",         "faction.wow.ironforge",   800);
        killAndCheck("unit.boss.onyxia",          "faction.wow.ironforge",   600);
        killAndCheck("unit.wow.lich_king",        "faction.wow.argent_dawn", 800);
        killAndCheck("unit.boss.kelthuzad",       "faction.wow.argent_dawn", 600);

        WCE_EXPECT_EQ(irSim->getReputation(1, "faction.wow.ironforge"), if0 + 2050);
        WCE_EXPECT_EQ(irSim->getReputation(1, "faction.wow.argent_dawn"), ad0 + 1400);

        // Entering & clearing a Heroic dungeon awards +700 Ironforge reputation on top of boss kill rep.
        const int32_t ifPreDgn = irSim->getReputation(1, "faction.wow.ironforge");
        WCE_EXPECT_TRUE(irSim->enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 40,
                                                  static_cast<int32_t>(DungeonDifficulty::Heroic), 0, 7777ULL));
        EntityHandle dgnBoss = kInvalidEntity;
        for (EntityHandle uh : irSim->allAliveUnits()) {
            if (auto iv = irSim->inspectUnit(uh); iv && !iv->isHero && iv->unitRank == UnitRank::Boss) {
                dgnBoss = uh;
                break;
            }
        }
        WCE_EXPECT_TRUE(dgnBoss.valid());
        if (dgnBoss.valid()) {
            const auto* bp = baked.getUnitById(ProtoId(irSim->getUnitProtoId(dgnBoss)));
            const int32_t bossIfRep = (bp && bp->factionId == "faction.wow.ironforge") ? bp->repKillAmount : 0;
            irSim->dealDamage(heroIr, dgnBoss, 1.0e8f);
            WCE_EXPECT_TRUE(irSim->dungeonState().completed);
            WCE_EXPECT_EQ(irSim->getReputation(1, "faction.wow.ironforge"), ifPreDgn + bossIfRep + 700);
        }
    }

    // ------------------------------------------------------------------
    // 风行迅捷仅限脚部：直接附魔、NPC 附魔与旧存档读档恢复统一拦截
    // ------------------------------------------------------------------
    {
        auto slotSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(slotSim->initialize(baked, ter, 99123));
        slotSim->startGame();
        EntityHandle heroS = slotSim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        EntityHandle enchNpc = slotSim->createUnit(0, "unit.npc.enchanter", 10.0f, 12.0f);
        WCE_EXPECT_TRUE(heroS.valid() && enchNpc.valid());

        const int32_t chestIdx = static_cast<int32_t>(EquipSlot::Chest);
        const int32_t feetIdx = static_cast<int32_t>(EquipSlot::Feet);
        WCE_EXPECT_TRUE(slotSim->setHeroLevel(heroS, 60));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.base.crusader_chest"));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.base.crusader_helm"));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.base.frostwolf_gloves"));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.base.boots_speed"));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.nonset.ring_phys_t1"));
        WCE_EXPECT_TRUE(slotSim->equipItemDirect(heroS, "item.nonset.neck_phys_t1"));

        const int32_t nonFeetSlots[] = {
            chestIdx, static_cast<int32_t>(EquipSlot::Head), static_cast<int32_t>(EquipSlot::Hands),
            static_cast<int32_t>(EquipSlot::Ring1), static_cast<int32_t>(EquipSlot::Neck)};
        auto ivS = slotSim->inspectUnit(heroS);
        for (int32_t si : nonFeetSlots) {
            WCE_EXPECT_TRUE(ivS && ivS->equipment[static_cast<std::size_t>(si)].occupied);
            WCE_EXPECT_TRUE(!slotSim->enchantEquipSlot(heroS, si, "enchant.base.swiftness"));
        }
        ivS = slotSim->inspectUnit(heroS);
        WCE_EXPECT_TRUE(ivS.has_value());
        for (int32_t si : nonFeetSlots) {
            if (ivS) WCE_EXPECT_TRUE(ivS->equipment[static_cast<std::size_t>(si)].enchantId.empty());
        }

        // 普通护甲附魔不受脚部限制
        WCE_EXPECT_TRUE(slotSim->enchantEquipSlot(heroS, chestIdx, "enchant.base.titanium"));
        WCE_EXPECT_TRUE(slotSim->enchantEquipSlot(heroS, feetIdx, "enchant.base.titanium"));

        for (int i = 0; i < 10; ++i) {
            WCE_EXPECT_TRUE(slotSim->giveItem(heroS, "item.mat.arcane_dust"));
            WCE_EXPECT_TRUE(slotSim->giveItem(heroS, "item.mat.magic_essence"));
        }
        slotSim->addGold(1, 1000);
        const int32_t goldBeforeNpc = slotSim->getGold(1);
        const int32_t dustBeforeNpc = slotSim->countItem(heroS, "item.mat.arcane_dust");
        // 胸部已有钛金附魔，换成风行迅捷仍应因部位不符拒绝且不扣材料金币
        WCE_EXPECT_TRUE(!slotSim->enchantViaNpc(heroS, enchNpc, chestIdx, "enchant.base.swiftness"));
        WCE_EXPECT_EQ(slotSim->getGold(1), goldBeforeNpc);
        WCE_EXPECT_EQ(slotSim->countItem(heroS, "item.mat.arcane_dust"), dustBeforeNpc);
        WCE_EXPECT_TRUE(slotSim->enchantViaNpc(heroS, enchNpc, feetIdx, "enchant.base.swiftness"));
        WCE_EXPECT_EQ(slotSim->getGold(1), goldBeforeNpc - 140);
        ivS = slotSim->inspectUnit(heroS);
        if (ivS) WCE_EXPECT_EQ(ivS->equipment[static_cast<std::size_t>(feetIdx)].enchantId, std::string("enchant.base.swiftness"));

        // 模拟旧存档里胸部已存 swiftness：读档重挂时会被 enchantEquipSlot 拦截并丢弃
        nlohmann::json savedJ = nlohmann::json::parse(slotSim->saveRpgStateJson(1));
        bool patchedChest = false;
        for (auto& entry : savedJ["hero"]["equipment"]) {
            if (entry.value("slot", -1) == chestIdx) {
                entry["enchant_id"] = "enchant.base.swiftness";
                patchedChest = true;
            }
        }
        WCE_EXPECT_TRUE(patchedChest);
        if (patchedChest) {
            WCE_EXPECT_TRUE(slotSim->loadRpgStateJson(savedJ.dump(2), 1));
            EntityHandle loadedHero = kInvalidEntity;
            for (EntityHandle uh : slotSim->allAliveUnits()) {
                auto iv = slotSim->inspectUnit(uh);
                if (iv && iv->isHero && iv->owner == 1) { loadedHero = uh; break; }
            }
            WCE_EXPECT_TRUE(loadedHero.valid());
            auto lv = slotSim->inspectUnit(loadedHero);
            if (lv) WCE_EXPECT_EQ(lv->equipment[static_cast<std::size_t>(chestIdx)].enchantId, std::string(""));
        }
    }

    // ------------------------------------------------------------------
    // 同名符文单次挥击只 roll 一次触发；十字军圣印之力持续 6s < 8s 冷却
    // ------------------------------------------------------------------
    {
        ObjectDatabase runeDb = demo.objectDb;
        WCE_EXPECT_TRUE(runeDb.createDerived("buff.test.pulse_buff", "buff.proc.crusader_light") != nullptr);
        WCE_EXPECT_TRUE(runeDb.setField("buff.test.pulse_buff", "duration", 0.2));
        WCE_EXPECT_TRUE(runeDb.setField("buff.test.pulse_buff", "damage_pct", 0.0));
        WCE_EXPECT_TRUE(runeDb.setField("buff.test.pulse_buff", "attack_speed_pct", 0.0));
        WCE_EXPECT_TRUE(runeDb.createDerived("rune.test.pulse_rune", "rune.wow.ruby") != nullptr);
        WCE_EXPECT_TRUE(runeDb.setField("rune.test.pulse_rune", "proc_chance", 0.25));
        WCE_EXPECT_TRUE(runeDb.setField("rune.test.pulse_rune", "proc_cooldown_sec", 0.2));
        WCE_EXPECT_TRUE(runeDb.setField("rune.test.pulse_rune", "proc_self_buff", std::string("buff.test.pulse_buff")));
        WCE_EXPECT_TRUE(runeDb.setField("rune.test.pulse_rune", "bonus_attack_power", 0.0));
        WCE_EXPECT_TRUE(runeDb.setField("rune.test.pulse_rune", "bonus_str", 0.0));
        WCE_EXPECT_TRUE(runeDb.createDerived("item.test.pulse_rune_item", "item.prog.rune_ruby") != nullptr);
        WCE_EXPECT_TRUE(runeDb.setField("item.test.pulse_rune_item", "socket_rune", std::string("rune.test.pulse_rune")));
        WCE_EXPECT_TRUE(runeDb.createDerived("item.test.pulse_blade", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(runeDb.setField("item.test.pulse_blade", "item_level", static_cast<int64_t>(40)));
        WCE_EXPECT_TRUE(runeDb.setField("item.test.pulse_blade", "rune_sockets", static_cast<int64_t>(3)));
        WCE_EXPECT_TRUE(runeDb.setField("item.test.pulse_blade", "weapon_attack_speed", 1.0));
        BakedObjectDB runeBaked = runeDb.bake();
        const auto* crusaderBuffProto = runeBaked.getBuffById(ProtoId("buff.proc.crusader_light"));
        WCE_EXPECT_TRUE(crusaderBuffProto != nullptr);
        if (crusaderBuffProto) WCE_EXPECT_NEAR(crusaderBuffProto->duration, 6.0f, 1e-4f);

        TerrainMap runeTer;
        runeTer.resize(32, 32);
        runeTer.rebuildWalkabilityFromCliffs();
        // 锁步对照：1 颗 vs 3 颗同 ID 符文，去重后每次挥击只消耗一次 procRng roll，触发次数应完全一致。
        // 若退回“每颗独立 roll”，3 颗版本单次挥击概率为 1-(1-0.25)^3≈57.8%（远高于 1 颗的 25%），次数会明显偏多。
        auto countBuffProcs = [&](int runeCount, uint64_t seed) -> int {
            auto rs = std::make_unique<SimWorld>();
            WCE_EXPECT_TRUE(rs->initialize(runeBaked, runeTer, seed));
            rs->startGame();
            EntityHandle h = rs->createUnit(1, "unit.base.hero", 10.0f, 10.0f);
            EntityHandle m = rs->createUnit(2, "unit.wow.scarlet_zealot", 28.0f, 28.0f); // 远处木桩，防止空闲期自动反击干扰
            WCE_EXPECT_TRUE(rs->setHeroLevel(h, 60));
            rs->setUnitMaxHP(m, 1.0e7f);
            rs->setUnitHP(m, 1.0e7f);
            WCE_EXPECT_TRUE(rs->equipItemDirect(h, "item.test.pulse_blade"));
            for (int k = 0; k < runeCount; ++k) {
                WCE_EXPECT_TRUE(rs->giveItem(h, "item.test.pulse_rune_item"));
                WCE_EXPECT_TRUE(rs->socketRune(h, static_cast<int32_t>(EquipSlot::MainHand), "rune.test.pulse_rune"));
            }
            // 直接调用单挥击符文触发（不进入战斗追击/普攻循环，木桩与英雄保持空闲不消耗额外随机流）。
            int procs = 0;
            for (int swing = 0; swing < 40; ++swing) {
                rs->triggerWeaponRunesOnHit(h, m);
                bool sawBuff = false;
                for (int t = 0; t < 20; ++t) { // 20 ticks≈0.67s > ICD 0.2s 与 Buff 0.2s，下一次调用前完全过期
                rs->stepTick();
                if (auto hv = rs->inspectUnit(h)) {
                    for (const auto& bv : hv->buffViews) {
                            if (bv.buffId == "buff.test.pulse_buff") { sawBuff = true; break; }
                        }
                    }
                }
                if (sawBuff) ++procs;
            }
            return procs;
        };

        for (uint64_t seed : {101ULL, 202ULL, 303ULL}) {
            const int oneRune = countBuffProcs(1, seed);
            const int threeRunes = countBuffProcs(3, seed);
            WCE_EXPECT_TRUE(oneRune >= 3); // 确保窗口内确实发生了多次有效触发而非 0 假相等
            WCE_EXPECT_EQ(oneRune, threeRunes);
        }
    }

    // ------------------------------------------------------------------
    // 低等级装备（物品等级 < 30）无符文孔：镶嵌/打孔/NPC拦截与旧实例清理
    // ------------------------------------------------------------------
    {
        WCE_EXPECT_TRUE(EffectiveRuneSocketCap(12, 1, 0) == 0);
        WCE_EXPECT_TRUE(EffectiveRuneSocketCap(29, 3, 0) == 0);
        WCE_EXPECT_TRUE(EffectiveRuneSocketCap(30, 1, 2) == 3);
        WCE_EXPECT_TRUE(EffectiveRuneSocketCap(86, 2, 1) == 3);
        const auto* t1HandsProto = baked.getItemById(ProtoId("item.nonset.leather_agi_hands_t1"));
        WCE_EXPECT_TRUE(t1HandsProto != nullptr && t1HandsProto->runeSockets == 0);
        const auto* runeBladeProto = baked.getItemById(ProtoId("item.prog.runesmith_blade"));
        WCE_EXPECT_TRUE(runeBladeProto != nullptr && runeBladeProto->runeSockets == 3);

        auto sockSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sockSim->initialize(baked, ter, 77123));
        sockSim->startGame();
        EntityHandle h = sockSim->createUnit(1, "unit.base.hero", 8.0f, 12.0f);
        EntityHandle npc = sockSim->createUnit(0, "unit.npc.enchanter", 10.0f, 12.0f);
        WCE_EXPECT_TRUE(sockSim->setHeroLevel(h, 60));
        const int handsIdx = static_cast<int32_t>(EquipSlot::Hands);
        const int feetIdx = static_cast<int32_t>(EquipSlot::Feet);
        WCE_EXPECT_TRUE(sockSim->equipItemDirect(h, "item.nonset.leather_agi_hands_t1")); // ilvl 12
        WCE_EXPECT_TRUE(sockSim->equipItemDirect(h, "item.nonset.leather_agi_feet_t3"));  // ilvl 42

        auto iv0 = sockSim->inspectUnit(h);
        WCE_EXPECT_TRUE(iv0 && iv0->equipment[static_cast<std::size_t>(handsIdx)].occupied);
        WCE_EXPECT_TRUE(iv0 && iv0->equipment[static_cast<std::size_t>(handsIdx)].runeSockets == 0);
        WCE_EXPECT_TRUE(iv0 && iv0->equipment[static_cast<std::size_t>(feetIdx)].runeSockets > 0);

        WCE_EXPECT_TRUE(sockSim->giveItem(h, "item.prog.rune_ruby"));
        const int bagRubyBefore = sockSim->countItem(h, "item.prog.rune_ruby");
        WCE_EXPECT_TRUE(!sockSim->socketRune(h, handsIdx, "rune.wow.ruby"));
        WCE_EXPECT_EQ(sockSim->countItem(h, "item.prog.rune_ruby"), bagRubyBefore);
        WCE_EXPECT_TRUE(!sockSim->hasRune(h, handsIdx));

        // NPC 给低等级装备镶嵌失败且不扣材料金币
        sockSim->addGold(1, 500);
        for (int i = 0; i < 3; ++i) sockSim->giveItem(h, "item.mat.gem_shard");
        for (int i = 0; i < 2; ++i) sockSim->giveItem(h, "item.mat.arcane_dust");
        const int gold0 = sockSim->getGold(1);
        const int shard0 = sockSim->countItem(h, "item.mat.gem_shard");
        WCE_EXPECT_TRUE(!sockSim->socketGemViaNpc(h, npc, handsIdx, "rune.wow.ruby"));
        WCE_EXPECT_EQ(sockSim->getGold(1), gold0);
        WCE_EXPECT_EQ(sockSim->countItem(h, "item.mat.gem_shard"), shard0);

        // >=30 级装备仍可正常镶嵌
        WCE_EXPECT_TRUE(sockSim->giveItem(h, "item.prog.rune_sapphire"));
        WCE_EXPECT_TRUE(sockSim->socketRune(h, feetIdx, "rune.wow.sapphire"));
        WCE_EXPECT_TRUE(sockSim->hasRune(h, feetIdx));

        // 旧存档里低等级装备已镶红宝石且带额外孔：读档后清理孔位与镶嵌物，不留隐藏属性
        nlohmann::json sj = nlohmann::json::parse(sockSim->saveRpgStateJson(1));
        bool patchedGloves = false;
        for (auto& entry : sj["hero"]["equipment"]) {
            if (entry.value("slot", -1) == handsIdx) {
                entry["runes"][0] = "rune.wow.ruby";
                entry["extra_sockets"] = 1;
                patchedGloves = true;
            }
        }
        WCE_EXPECT_TRUE(patchedGloves);
        if (patchedGloves) {
            WCE_EXPECT_TRUE(sockSim->loadRpgStateJson(sj.dump(2), 1));
            EntityHandle loadedH = kInvalidEntity;
            for (EntityHandle uh : sockSim->allAliveUnits()) {
                auto iv = sockSim->inspectUnit(uh);
                if (iv && iv->isHero && iv->owner == 1) { loadedH = uh; break; }
            }
            WCE_EXPECT_TRUE(loadedH.valid());
            auto lv = sockSim->inspectUnit(loadedH);
            if (lv) {
                const auto& gloveEq = lv->equipment[static_cast<std::size_t>(handsIdx)];
                WCE_EXPECT_EQ(gloveEq.runeSockets, 0);
                for (const auto& rid : gloveEq.runes) WCE_EXPECT_TRUE(rid.empty());
            }
            WCE_EXPECT_TRUE(!sockSim->hasRune(loadedH, handsIdx));
            WCE_EXPECT_TRUE(sockSim->hasRune(loadedH, feetIdx));
        }
    }

    // ------------------------------------------------------------------
    // 14. 掉率三旋钮：野外非首领不套副本表、副本难度/分层掉率、军需官档位声望门槛
    // ------------------------------------------------------------------
    {
        // (1) 野外非首领 guard_leash 怪默认挂 loot.dungeon.normal，击杀后应改走 loot.creep.common。
        TerrainMap wTer;
        wTer.resize(32, 32);
        auto wSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(wSim->initialize(baked, wTer, 20261229));
        wSim->startGame();
        EntityHandle wHero = wSim->createUnit(1, "unit.base.hero", 10.0f, 10.0f);
        WCE_EXPECT_TRUE(wHero.valid());

        int32_t wildNonsetDrops = 0;
        for (int i = 0; i < 400; ++i) {
            EntityHandle mob = wSim->createUnit(7, "unit.wow.scarlet_crusader", 10.5f, 10.5f);
            const std::size_t before = wSim->buildSnapshotNow().groundItems.size();
            wSim->dealDamage(wHero, mob, 9999999.0f);
            const auto snap = wSim->buildSnapshotNow();
            for (std::size_t gi = before; gi < snap.groundItems.size(); ++gi) {
                if (snap.groundItems[gi].itemId.starts_with("item.nonset.")) ++wildNonsetDrops;
            }
        }
        // creep.common 非套装合计权重约 0.06/杀 -> 400 杀期望 ~24 件（旧 normal 表约 100+ 件）。
        WCE_EXPECT_TRUE(wildNonsetDrops >= 8 && wildNonsetDrops <= 55);

        // chanceMult 缩放非保底条目，但不影响保底条目（chance >= 0.999）。
        int32_t scaled35 = 0, scaled100 = 0;
        for (int i = 0; i < 1000; ++i) {
            scaled35 += wSim->rollLootTableForContext("loot.dungeon.normal", 12.0f, 12.0f, 1, true, false, 0.35f);
            scaled100 += wSim->rollLootTableForContext("loot.dungeon.normal", 12.0f, 12.0f, 1, true, false, 1.0f);
        }
        WCE_EXPECT_TRUE(scaled35 > 40 && scaled35 * 2 < scaled100);
        int32_t guaranteedWithZeroMult = 0;
        for (int i = 0; i < 20; ++i) {
            guaranteedWithZeroMult += wSim->rollLootTableForContext("loot.boss.warlord", 12.0f, 12.0f, 1, false, false, 0.0f);
        }
        WCE_EXPECT_TRUE(guaranteedWithZeroMult >= 20);

        // (2) 副本掉表由难度决定（不再按 Lv.60 自动升神话表），普通/精英/宝箱分层掉率生效。
        for (int diff = 0; diff < 3; ++diff) {
            TerrainMap dTer;
            dTer.resize(32, 32);
            auto dSim = std::make_unique<SimWorld>();
            WCE_EXPECT_TRUE(dSim->initialize(baked, dTer, 777 + diff));
            dSim->startGame();
            EntityHandle dHero = dSim->createUnit(1, "unit.base.hero", 8.0f, 8.0f);
            dSim->setHeroLevel(dHero, 60);
            const std::string expectedTable = (diff == 2) ? "loot.dungeon.mythic"
                                              : (diff == 1) ? "loot.dungeon.heroic"
                                                            : "loot.dungeon.normal";
            WCE_EXPECT_TRUE(dSim->enterRandomDungeon(static_cast<int32_t>(DungeonTheme::MoltenCore), 60,
                                                     diff, 0, 111ULL + diff));
            const std::string bossProto = "unit.wow.ragnaros";
            int32_t trash35Count = 0, elite100Count = 0, bossCount = 0;
            for (const auto& up : dSim->terrain().unitPlacements()) {
                if (up.protoId == bossProto) {
                    ++bossCount;
                    if (diff < 2) WCE_EXPECT_EQ(up.overrideLootTable, expectedTable);
                    else WCE_EXPECT_TRUE(up.overrideLootTable.empty() || up.overrideLootTable == "loot.wow.raid_boss");
                } else if (!up.overrideLootTable.empty()) {
                    WCE_EXPECT_EQ(up.overrideLootTable, std::string(expectedTable));
                    if (up.lootChanceMult < 0.36f && up.lootChanceMult > 0.34f) ++trash35Count;
                    else if (up.lootChanceMult > 0.99f && up.lootChanceMult < 1.01f) ++elite100Count;
                }
            }
            WCE_EXPECT_TRUE(bossCount == 1);
            WCE_EXPECT_TRUE(trash35Count > 0);
            WCE_EXPECT_TRUE(elite100Count > 0);
            int32_t chest150Count = 0;
            for (const auto& in : dSim->interactables()) {
                if (!in.lootTableId.empty() && !in.destroyed) {
                    WCE_EXPECT_TRUE(in.lootChanceMult > 1.49f && in.lootChanceMult < 1.51f);
                    ++chest150Count;
                }
            }
            WCE_EXPECT_TRUE(chest150Count > 0);
        }

        // (3) 军需官出售档位：T1 非套装需友善，T3( ilvl 42 )非套装需崇敬，T5( ilvl 72 )与 ilvl86 套装需崇拜。
        TerrainMap qTer;
        qTer.resize(32, 32);
        auto qSim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(qSim->initialize(baked, qTer, 555));
        qSim->startGame();
        EntityHandle qHero = qSim->createUnit(1, "unit.base.hero", 8.0f, 8.0f);
        EntityHandle qm = qSim->createUnit(7, "unit.npc.wow_quartermaster", 8.3f, 8.0f);
        WCE_EXPECT_TRUE(qHero.valid() && qm.valid());
        qSim->addGold(1, 20000000);

        auto findShopItem = [&](const char* id) -> std::optional<ShopItemView> {
            auto sv = qSim->inspectShop(qm, 1);
            if (!sv) return std::nullopt;
            for (const auto& iv : sv->items) {
                if (iv.itemId == id) return iv;
            }
            return std::nullopt;
        };

        auto t1 = findShopItem("item.nonset.plate_str_chest_t1");
        auto t3 = findShopItem("item.nonset.plate_str_chest_t3");
        auto t5 = findShopItem("item.nonset.plate_str_chest_t5");
        auto set86 = findShopItem("item.wow.frostfire_helm");
        WCE_EXPECT_TRUE(t1.has_value() && t3.has_value() && t5.has_value() && set86.has_value());
        if (t1 && t3 && t5 && set86) {
            WCE_EXPECT_EQ(t1->reqStandingMin, 4);  // Friendly
            WCE_EXPECT_EQ(t3->reqStandingMin, 6);  // Revered
            WCE_EXPECT_EQ(t5->reqStandingMin, 7);  // Exalted
            WCE_EXPECT_EQ(set86->reqStandingMin, 7); // ilvl86 套装崇敬不够，需崇拜

            WCE_EXPECT_TRUE(qSim->setReputation(1, "faction.wow.ironforge", 0)); // Neutral
            WCE_EXPECT_TRUE(!qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t1"));

            WCE_EXPECT_TRUE(qSim->setReputation(1, "faction.wow.ironforge", 3000)); // Friendly
            auto t1AtFriendly = findShopItem("item.nonset.plate_str_chest_t1");
            auto t3AtFriendly = findShopItem("item.nonset.plate_str_chest_t3");
            WCE_EXPECT_TRUE(t1AtFriendly && t1AtFriendly->eligibleReputation);
            WCE_EXPECT_TRUE(t3AtFriendly && !t3AtFriendly->eligibleReputation);
            WCE_EXPECT_TRUE(qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t1"));
            const int32_t goldBeforeT3Fail = qSim->getGold(1);
            WCE_EXPECT_TRUE(!qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t3"));
            WCE_EXPECT_EQ(qSim->getGold(1), goldBeforeT3Fail);

            WCE_EXPECT_TRUE(qSim->setReputation(1, "faction.wow.ironforge", 9000)); // Honored 仍不够 T3
            WCE_EXPECT_TRUE(!qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t3"));

            WCE_EXPECT_TRUE(qSim->setReputation(1, "faction.wow.ironforge", 21000)); // Revered
            WCE_EXPECT_TRUE(qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t3"));
            WCE_EXPECT_TRUE(!qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t5"));
            WCE_EXPECT_TRUE(!qSim->buyFromShop(qHero, qm, "item.wow.frostfire_helm"));

            WCE_EXPECT_TRUE(qSim->setReputation(1, "faction.wow.ironforge", 42000)); // Exalted
            auto t5AtExalted = findShopItem("item.nonset.plate_str_chest_t5");
            WCE_EXPECT_TRUE(t5AtExalted && t5AtExalted->eligibleReputation);
            WCE_EXPECT_TRUE(qSim->buyFromShop(qHero, qm, "item.nonset.plate_str_chest_t5"));
        }
    }

    return wce::test::gFailures == 0 ? 0 : 1;
}
