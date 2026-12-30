#include "TestHarness.hpp"
#include "ObjectDB/ObjectDatabase.hpp"

#include <filesystem>

int main() {
    using namespace wce;

    std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    ObjectDatabase db;
    std::string err;
    WCE_EXPECT_TRUE(db.loadSchemaFile(schemaDir / "object_schema.json", &err));
    WCE_EXPECT_TRUE(db.loadObjectsFile(schemaDir / "builtin_prototypes.json", true, &err));

    // 1. Multi-level Base -> Delta inheritance & Override/Reset
    auto* customTower = db.createDerived("unit.test.ice_tower", "unit.base.tower", &err);
    WCE_EXPECT_TRUE(customTower != nullptr);
    WCE_EXPECT_TRUE(!db.isFieldOverridden("unit.test.ice_tower", "attack_damage"));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("unit.test.ice_tower", "attack_damage")), 28.0, 1e-4);

    WCE_EXPECT_TRUE(db.setField("unit.test.ice_tower", "voice_set", std::string("ice_tower"), &err));
    WCE_EXPECT_TRUE(db.setField("unit.test.ice_tower", "attack_damage", 45.0, &err));
    WCE_EXPECT_TRUE(db.isFieldOverridden("unit.test.ice_tower", "attack_damage"));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("unit.test.ice_tower", "attack_damage")), 45.0, 1e-4);

    // Schema bounds validation
    WCE_EXPECT_TRUE(!db.setField("unit.test.ice_tower", "max_hp", -50.0, &err));

    // Reset to inherited default
    WCE_EXPECT_TRUE(db.resetFieldToDefault("unit.test.ice_tower", "attack_damage"));
    WCE_EXPECT_TRUE(!db.isFieldOverridden("unit.test.ice_tower", "attack_damage"));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("unit.test.ice_tower", "attack_damage")), 28.0, 1e-4);

    // 1b. Exact copy: bakes resolved fields into an independent root (no base link)
    auto* exact = db.createCopy("unit.test.ice_tower_exact", "unit.test.ice_tower", &err);
    WCE_EXPECT_TRUE(exact != nullptr);
    WCE_EXPECT_TRUE(exact->baseId.empty());
    WCE_EXPECT_EQ(exact->kind, std::string("unit"));
    WCE_EXPECT_TRUE(db.isFieldOverridden("unit.test.ice_tower_exact", "attack_damage"));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("unit.test.ice_tower_exact", "attack_damage")), 28.0, 1e-4);
    // Mutating the source afterwards must not bleed into the baked copy.
    WCE_EXPECT_TRUE(db.setField("unit.test.ice_tower", "attack_damage", 77.0, &err));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("unit.test.ice_tower_exact", "attack_damage")), 28.0, 1e-4);
    WCE_EXPECT_TRUE(db.resetFieldToDefault("unit.test.ice_tower", "attack_damage"));
    WCE_EXPECT_TRUE(db.createCopy("unit.test.ice_tower_exact", "unit.test.ice_tower", &err) == nullptr);

    // 2. Multi-level formula batch fill
    auto arith = ObjectDatabase::FillArithmetic(50.0, 35.0, 4);
    WCE_EXPECT_EQ(arith.size(), std::size_t{4});
    WCE_EXPECT_NEAR(arith[3], 155.0, 1e-4);
    auto geom = ObjectDatabase::FillGeometric(100.0, 1.5, 3);
    WCE_EXPECT_NEAR(geom[2], 225.0, 1e-4);

    // 3. Cross-table reference checking (buff.base.frost_slow is referenced by ability.base.frost_nova)
    auto refs = db.findReferencesTo("buff.base.frost_slow");
    WCE_EXPECT_TRUE(!refs.empty());

    // Custom buff referenced by custom ability cannot be deleted without force=true
    auto* myBuff = db.createDerived("buff.test.burn", "buff.base.frost_slow");
    auto* myAb = db.createDerived("ability.test.fireball", "ability.base.frost_nova");
    WCE_EXPECT_TRUE(myBuff != nullptr && myAb != nullptr);
    WCE_EXPECT_TRUE(db.setField("ability.test.fireball", "apply_buff", std::string("buff.test.burn")));
    std::vector<ReferenceHit> blocking;
    WCE_EXPECT_TRUE(!db.deleteObject("buff.test.burn", false, &blocking));
    WCE_EXPECT_EQ(blocking.size(), std::size_t{1});
    WCE_EXPECT_EQ(blocking[0].sourceObjectId, std::string("ability.test.fireball"));

    // 4. StringTable localization isolation
    db.stringTable().setLocale("zh-CN");
    WCE_EXPECT_EQ(db.stringTable().lookup("str.unit.tower"), std::string("箭塔（原型）"));
    db.stringTable().setLocale("en-US");
    WCE_EXPECT_EQ(db.stringTable().lookup("str.unit.tower"), std::string("Guard Tower (Base)"));

    // 5. Runtime Flyweight Baking & Binary Round-trip
    auto* undispellable = db.createDerived("buff.test.undispellable", "buff.base.frost_slow");
    WCE_EXPECT_TRUE(undispellable != nullptr);
    WCE_EXPECT_TRUE(db.setField("buff.test.undispellable", "dispel_type", std::string("none"), &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.undispellable", "max_stacks", int64_t{3}, &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.undispellable", "stack_rule", std::string("independent"), &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.undispellable", "art_icon", std::string("ui/icons/wow_skills/ice_block.png"), &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.undispellable", "tip_key", std::string("str.buff.tip.test"), &err));
    WCE_EXPECT_TRUE(db.setField("ability.test.fireball", "zone_duration", 4.0, &err));
    WCE_EXPECT_TRUE(db.setField("ability.test.fireball", "zone_interval", 1.0, &err));
    BakedObjectDB baked = db.bake();
    auto bin = baked.serializeBinary();
    BakedObjectDB restored;
    WCE_EXPECT_TRUE(restored.deserializeBinary(bin));
    const auto* u = restored.getUnitById(ProtoId("unit.test.ice_tower"));
    WCE_EXPECT_TRUE(u != nullptr);
    WCE_EXPECT_NEAR(u->attackDamage, 28.0f, 1e-4);
    WCE_EXPECT_EQ(u->voiceSet, std::string("ice_tower"));
    const auto* undisp = restored.getBuffById(ProtoId("buff.test.undispellable"));
    WCE_EXPECT_TRUE(undisp != nullptr);
    if (undisp) WCE_EXPECT_EQ(undisp->dispelType, 0);
    if (undisp) WCE_EXPECT_EQ(undisp->stackRule, 2);
    if (undisp) WCE_EXPECT_EQ(undisp->maxStacks, 3);
    if (undisp) WCE_EXPECT_EQ(undisp->artIcon, std::string("ui/icons/wow_skills/ice_block.png"));
    if (undisp) WCE_EXPECT_EQ(undisp->tipKey, std::string("str.buff.tip.test"));
    const auto* normalBuff = restored.getBuffById(ProtoId("buff.base.frost_slow"));
    WCE_EXPECT_TRUE(normalBuff != nullptr);
    if (normalBuff) WCE_EXPECT_EQ(normalBuff->dispelType, 1);
    const auto* zoneAb = restored.getAbilityById(ProtoId("ability.test.fireball"));
    WCE_EXPECT_TRUE(zoneAb != nullptr);
    if (zoneAb) {
        WCE_EXPECT_NEAR(zoneAb->zoneDurationSec, 4.0f, 1e-4);
        WCE_EXPECT_NEAR(zoneAb->zoneIntervalSec, 1.0f, 1e-4);
    }

    // 5b. Inline Drops: unit & destructible independent-chance tables survive bake + binary round-trip
    WCE_EXPECT_TRUE(db.setField("unit.test.ice_tower", "art_icon", std::string("ui/icons/units/ice_cult_necro.png"), &err));
    WCE_EXPECT_TRUE(db.setField("unit.test.ice_tower", "inline_drops",
                                std::string("item.base.potion_hp:0.4,item.base.potion_mp:0.75"), &err));
    WCE_EXPECT_TRUE(db.createDerived("destructible.test.crate", "destructible.base.barrel") != nullptr);
    WCE_EXPECT_TRUE(db.setField("destructible.test.crate", "inline_drops",
                                std::string("item.base.potion_hp:1.0"), &err));
    BakedObjectDB dropBaked = db.bake();
    auto dropBin = dropBaked.serializeBinary();
    BakedObjectDB dropRestored;
    WCE_EXPECT_TRUE(dropRestored.deserializeBinary(dropBin));
    const auto* dropUnit = dropRestored.getUnitById(ProtoId("unit.test.ice_tower"));
    WCE_EXPECT_TRUE(dropUnit != nullptr);
    if (dropUnit) {
        WCE_EXPECT_EQ(dropUnit->artIcon, std::string("ui/icons/units/ice_cult_necro.png"));
        WCE_EXPECT_EQ(dropUnit->inlineDrops.size(), std::size_t{2});
        if (dropUnit->inlineDrops.size() == 2) {
            WCE_EXPECT_EQ(dropUnit->inlineDrops[0].itemId, std::string("item.base.potion_hp"));
            WCE_EXPECT_NEAR(dropUnit->inlineDrops[0].chance, 0.4f, 1e-4);
            WCE_EXPECT_NEAR(dropUnit->inlineDrops[1].chance, 0.75f, 1e-4);
        }
    }
    const auto* dropCrate = dropRestored.getDestructibleById(ProtoId("destructible.test.crate"));
    WCE_EXPECT_TRUE(dropCrate != nullptr);
    if (dropCrate) {
        WCE_EXPECT_EQ(dropCrate->inlineDrops.size(), std::size_t{1});
        if (!dropCrate->inlineDrops.empty()) {
            WCE_EXPECT_NEAR(dropCrate->inlineDrops[0].chance, 1.0f, 1e-4);
        }
    }

    // 5c. v36: ability.lifesteal_ratio and item.weapon_model survive bake + binary round-trip
    WCE_EXPECT_TRUE(db.setField("ability.test.fireball", "lifesteal_ratio", 0.35, &err));
    WCE_EXPECT_TRUE(db.createDerived("item.test.ash_blade", "item.base.potion_hp") != nullptr);
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "weapon_model", std::string("ashbringer"), &err));
    {
        BakedObjectDB v36Baked = db.bake();
        auto v36Bin = v36Baked.serializeBinary();
        BakedObjectDB v36Restored;
        WCE_EXPECT_TRUE(v36Restored.deserializeBinary(v36Bin));
        const auto* ab = v36Restored.getAbilityById(ProtoId("ability.test.fireball"));
        WCE_EXPECT_TRUE(ab != nullptr);
        if (ab) WCE_EXPECT_NEAR(ab->lifestealRatio, 0.35f, 1e-4);
        const auto* wp = v36Restored.getItemById(ProtoId("item.test.ash_blade"));
        WCE_EXPECT_TRUE(wp != nullptr);
        if (wp) WCE_EXPECT_EQ(wp->weaponModel, std::string("ashbringer"));
    }

    // 5d. v39: spell/melee/ranged/omni haste, weapon_type, bonus_weapon_skill, grant_ability_id round-trip
    WCE_EXPECT_TRUE(db.createDerived("buff.test.haste", "buff.base.frost_slow") != nullptr);
    WCE_EXPECT_TRUE(db.setField("buff.test.haste", "spell_haste_pct", 0.25, &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.haste", "melee_haste_pct", 0.15, &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.haste", "ranged_haste_pct", 0.20, &err));
    WCE_EXPECT_TRUE(db.setField("buff.test.haste", "haste_pct", 0.10, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "weapon_type", std::string("sword_2h"), &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_spell_haste", 0.12, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_melee_haste", 0.08, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_ranged_haste", 0.05, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_haste", 0.04, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_weapon_skill_type", std::string("sword_2h"), &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "bonus_weapon_skill", int64_t{7}, &err));
    WCE_EXPECT_TRUE(db.setField("item.test.ash_blade", "grant_ability_id", std::string("ability.test.fireball"), &err));
    {
        BakedObjectDB v39Baked = db.bake();
        auto v39Bin = v39Baked.serializeBinary();
        BakedObjectDB v39Restored;
        WCE_EXPECT_TRUE(v39Restored.deserializeBinary(v39Bin));
        const auto* hb = v39Restored.getBuffById(ProtoId("buff.test.haste"));
        WCE_EXPECT_TRUE(hb != nullptr);
        if (hb) {
            WCE_EXPECT_NEAR(hb->spellHastePct, 0.25f, 1e-4);
            WCE_EXPECT_NEAR(hb->meleeHastePct, 0.15f, 1e-4);
            WCE_EXPECT_NEAR(hb->rangedHastePct, 0.20f, 1e-4);
            WCE_EXPECT_NEAR(hb->hastePct, 0.10f, 1e-4);
        }
        const auto* wi = v39Restored.getItemById(ProtoId("item.test.ash_blade"));
        WCE_EXPECT_TRUE(wi != nullptr);
        if (wi) {
            WCE_EXPECT_TRUE(wi->weaponType == WeaponType::Sword2H);
            WCE_EXPECT_NEAR(wi->bonusSpellHaste, 0.12f, 1e-4);
            WCE_EXPECT_NEAR(wi->bonusMeleeHaste, 0.08f, 1e-4);
            WCE_EXPECT_NEAR(wi->bonusRangedHaste, 0.05f, 1e-4);
            WCE_EXPECT_NEAR(wi->bonusHaste, 0.04f, 1e-4);
            WCE_EXPECT_TRUE(wi->bonusWeaponSkillType == WeaponType::Sword2H);
            WCE_EXPECT_EQ(wi->bonusWeaponSkill, 7);
            WCE_EXPECT_EQ(wi->grantAbilityId, std::string("ability.test.fireball"));
        }
    }

    // 6. ModifierStack zero float drift across 100 add/remove cycles + Override priority
    ModifierStack stack(100.0);
    for (uint64_t i = 1; i <= 100; ++i) {
        stack.addModifier({i, ModifierOp::Flat, 13.7, 0});
        stack.addModifier({i, ModifierOp::Percent, 0.17, 0});
        stack.addModifier({i, ModifierOp::BonusFlat, 5.3, 0});
    }
    WCE_EXPECT_TRUE(stack.value() > 1000.0);
    for (uint64_t i = 1; i <= 100; ++i) {
        stack.removeBySource(i);
    }
    WCE_EXPECT_NEAR(stack.value(), 100.0, 1e-12); // EXACT 0 drift!

    stack.addModifier({999, ModifierOp::Override, 42.0, 10});
    WCE_EXPECT_NEAR(stack.value(), 42.0, 1e-12);

    // 7. CSV list field reference checking & rename (shop_items/ability_list/recipe_inputs/loot entries)
    WCE_EXPECT_TRUE(db.createDerived("item.test.mat_a", "item.base.potion_hp") != nullptr);
    WCE_EXPECT_TRUE(db.createDerived("item.test.mat_b", "item.base.potion_hp") != nullptr);
    WCE_EXPECT_TRUE(db.createDerived("unit.test.crafter", "unit.base.melee") != nullptr);
    WCE_EXPECT_TRUE(db.setField("unit.test.crafter", "shop_items",
                                std::string("item.base.sword_1h,item.test.mat_a")));
    WCE_EXPECT_TRUE(db.setField("unit.test.crafter", "ability_list",
                                std::string("ability.base.frost_nova")));
    WCE_EXPECT_TRUE(db.setField("unit.test.crafter", "train_units",
                                std::string("unit.base.melee,unit.base.peasant")));
    // Tech-tree prerequisites are also CSV id lists and must resolve as references.
    WCE_EXPECT_TRUE(db.loadObjectsFromJson(R"({"objects":[
        {"id":"upgrade.test.tech","kind":"upgrade","fields":{"name_key":"str.upg.test","max_level":2}}
    ]})") );
    WCE_EXPECT_TRUE(db.setField("unit.test.crafter", "requires_buildings", std::string("unit.base.tower")));
    WCE_EXPECT_TRUE(db.setField("unit.test.crafter", "requires_upgrades", std::string("upgrade.test.tech")));
    WCE_EXPECT_EQ(std::get<std::string>(db.resolveField("unit.test.crafter", "requires_upgrades")),
                  std::string("upgrade.test.tech"));
    bool techRef = false;
    for (const auto& r : db.findReferencesTo("upgrade.test.tech")) {
        if (r.sourceObjectId == "unit.test.crafter" && r.fieldKey == "requires_upgrades") techRef = true;
    }
    WCE_EXPECT_TRUE(techRef);
    auto bakedTech = db.bake();
    const auto* bakedCrafter = bakedTech.getUnitById(ProtoId("unit.test.crafter"));
    WCE_EXPECT_TRUE(bakedCrafter != nullptr);
    if (bakedCrafter) {
        WCE_EXPECT_EQ(bakedCrafter->requiresBuildings.size(), std::size_t{1});
        WCE_EXPECT_EQ(bakedCrafter->requiresUpgrades.size(), std::size_t{1});
    }
    WCE_EXPECT_TRUE(db.renameObject("upgrade.test.tech", "upgrade.test.tech2"));
    WCE_EXPECT_EQ(std::get<std::string>(db.resolveField("unit.test.crafter", "requires_upgrades")),
                  std::string("upgrade.test.tech2"));
    auto refsCsv = db.findReferencesTo("item.test.mat_a");
    WCE_EXPECT_EQ(refsCsv.size(), std::size_t{1});
    WCE_EXPECT_EQ(refsCsv[0].sourceObjectId, std::string("unit.test.crafter"));
    WCE_EXPECT_EQ(refsCsv[0].fieldKey, std::string("shop_items"));
    bool abilityListHit = false;
    for (const auto& r : db.findReferencesTo("ability.base.frost_nova")) {
        if (r.sourceObjectId == "unit.test.crafter" && r.fieldKey == "ability_list") abilityListHit = true;
    }
    WCE_EXPECT_TRUE(abilityListHit);
    // loot_table entries "itemId:chance,..." also count as references and preserve the chance on rename
    WCE_EXPECT_TRUE(db.loadObjectsFromJson(R"({"objects":[
        {"id":"loot_table.test.t","kind":"loot_table","fields":{"entries":"item.base.potion_hp:0.5,item.test.mat_b:0.25"}}
    ]})"));
    bool lootHit = false;
    for (const auto& r : db.findReferencesTo("item.test.mat_b")) {
        if (r.sourceObjectId == "loot_table.test.t" && r.fieldKey == "entries") lootHit = true;
    }
    WCE_EXPECT_TRUE(lootHit);
    WCE_EXPECT_TRUE(db.renameObject("item.test.mat_a", "item.test.mat_a2"));
    WCE_EXPECT_EQ(std::get<std::string>(db.resolveField("unit.test.crafter", "shop_items")),
                  std::string("item.base.sword_1h,item.test.mat_a2"));
    WCE_EXPECT_TRUE(db.findReferencesTo("item.test.mat_a").empty());
    WCE_EXPECT_TRUE(db.renameObject("item.test.mat_b", "item.test.mat_b2"));
    WCE_EXPECT_EQ(std::get<std::string>(db.resolveField("loot_table.test.t", "entries")),
                  std::string("item.base.potion_hp:0.5,item.test.mat_b2:0.25"));
    // Inline drops are reference-bearing CSV too: item rename preserves the :chance suffix.
    WCE_EXPECT_TRUE(db.createDerived("item.test.drop_src", "item.base.potion_hp") != nullptr);
    WCE_EXPECT_TRUE(db.setField("destructible.test.crate", "inline_drops",
                                std::string("item.test.drop_src:0.6"), &err));
    bool inlineRefHit = false;
    for (const auto& r : db.findReferencesTo("item.test.drop_src")) {
        if (r.sourceObjectId == "destructible.test.crate" && r.fieldKey == "inline_drops") inlineRefHit = true;
    }
    WCE_EXPECT_TRUE(inlineRefHit);
    WCE_EXPECT_TRUE(db.renameObject("item.test.drop_src", "item.test.drop_dst"));
    WCE_EXPECT_EQ(std::get<std::string>(db.resolveField("destructible.test.crate", "inline_drops")),
                  std::string("item.test.drop_dst:0.6"));

    // 8. region / camera authoring object kinds exist in schema
    const auto* regionSchema = db.schemaForKind("region");
    const auto* cameraSchema = db.schemaForKind("camera");
    WCE_EXPECT_TRUE(regionSchema != nullptr && !regionSchema->empty());
    WCE_EXPECT_TRUE(cameraSchema != nullptr && !cameraSchema->empty());
    WCE_EXPECT_TRUE(db.loadObjectsFromJson(R"({"objects":[
        {"id":"region.test.lobby","kind":"region","fields":{"x":12.0,"y":14.0,"width":6.0,"height":5.0}},
        {"id":"camera.test.intro","kind":"camera","fields":{"target_x":20.0,"distance":30.0}}
    ]})"));
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("region.test.lobby", "width")), 6.0, 1e-4);
    WCE_EXPECT_NEAR(std::get<double>(db.resolveField("camera.test.intro", "distance")), 30.0, 1e-4);
    WCE_EXPECT_EQ(db.listByKind("region").size(), std::size_t{1});
    WCE_EXPECT_EQ(db.listByKind("camera").size(), std::size_t{1});

    // 9. Item & Enchant bonus_attack_power / bonus_spell_damage bake & v15 binary roundtrip
    {
        WCE_EXPECT_TRUE(db.createDerived("item.test.ap_sp_blade", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(db.setField("item.test.ap_sp_blade", "bonus_attack_power", 42.0));
        WCE_EXPECT_TRUE(db.setField("item.test.ap_sp_blade", "bonus_spell_damage", 36.0));
        WCE_EXPECT_TRUE(db.createDerived("enchant.test.ap_sp", "enchant.base.fiery") != nullptr);
        WCE_EXPECT_TRUE(db.setField("enchant.test.ap_sp", "bonus_attack_power", 28.0));
        WCE_EXPECT_TRUE(db.setField("enchant.test.ap_sp", "bonus_spell_damage", 24.0));
        BakedObjectDB b2 = db.bake();
        auto bin2 = b2.serializeBinary();
        BakedObjectDB r2;
        WCE_EXPECT_TRUE(r2.deserializeBinary(bin2));
        const auto* bi = r2.getItemById(ProtoId("item.test.ap_sp_blade"));
        const auto* be = r2.getEnchantById(ProtoId("enchant.test.ap_sp"));
        WCE_EXPECT_TRUE(bi != nullptr && be != nullptr);
        WCE_EXPECT_NEAR(bi->bonusAttackPower, 42.0f, 1e-4);
        WCE_EXPECT_NEAR(bi->bonusSpellDamage, 36.0f, 1e-4);
        WCE_EXPECT_NEAR(be->bonusAttackPower, 28.0f, 1e-4);
        WCE_EXPECT_NEAR(be->bonusSpellDamage, 24.0f, 1e-4);
    }

    // 10. v17 Talent skill-enhancement / keystone ability unlock & Set AP/SP binary roundtrip
    {
        WCE_EXPECT_TRUE(db.createDerived("talent.test.v17_key", "talent.base.vitality") != nullptr);
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "tier", int64_t{5}));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "req_branch_points", int64_t{8}));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "enhance_ability_id", std::string("ability.base.frost_nova,ability.base.fire_storm")));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_dmg_pct_per_rank", 0.14));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_cd_pct_per_rank", 0.09));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_mana_pct_per_rank", 0.12));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_crit_per_rank", 0.04));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_radius_pct_per_rank", 0.05));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_range_pct_per_rank", 0.06));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "ability_cast_time_pct_per_rank", 0.07));
        WCE_EXPECT_TRUE(db.setField("talent.test.v17_key", "unlock_ability_id", std::string("ability.talent.titan_fortress")));

        WCE_EXPECT_TRUE(db.createDerived("set.test.v17_ap_sp", "set.base.crusader") != nullptr);
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_2_attack_power", 40.0));
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_4_attack_power", 75.0));
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_6_attack_power", 120.0));
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_2_spell_damage", 45.0));
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_4_spell_damage", 80.0));
        WCE_EXPECT_TRUE(db.setField("set.test.v17_ap_sp", "pieces_6_spell_damage", 130.0));

        BakedObjectDB b3 = db.bake();
        auto bin3 = b3.serializeBinary();
        BakedObjectDB r3;
        WCE_EXPECT_TRUE(r3.deserializeBinary(bin3));
        const auto* bt = r3.getTalentById(ProtoId("talent.test.v17_key"));
        const auto* bs = r3.getSetById(ProtoId("set.test.v17_ap_sp"));
        WCE_EXPECT_TRUE(bt != nullptr && bs != nullptr);
        WCE_EXPECT_EQ(bt->reqBranchPoints, 8);
        WCE_EXPECT_EQ(bt->enhanceAbilityStr, std::string("ability.base.frost_nova,ability.base.fire_storm"));
        WCE_EXPECT_NEAR(bt->abilityDmgPctPerRank, 0.14f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityCdPctPerRank, 0.09f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityManaPctPerRank, 0.12f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityCritPerRank, 0.04f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityRadiusPctPerRank, 0.05f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityRangePctPerRank, 0.06f, 1e-4);
        WCE_EXPECT_NEAR(bt->abilityCastTimePctPerRank, 0.07f, 1e-4);
        WCE_EXPECT_EQ(bt->unlockAbilityStr, std::string("ability.talent.titan_fortress"));
        WCE_EXPECT_NEAR(bs->pieces2AttackPower, 40.0f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces4AttackPower, 75.0f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces6AttackPower, 120.0f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces2SpellDamage, 45.0f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces4SpellDamage, 80.0f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces6SpellDamage, 130.0f, 1e-4);
    }

    // 11. v18 Unit Level/Rank & Crit Damage on Items / Enchants / Sets binary roundtrip
    {
        WCE_EXPECT_TRUE(db.createDerived("unit.test.v18_elite", "unit.base.melee") != nullptr);
        WCE_EXPECT_TRUE(db.setField("unit.test.v18_elite", "unit_level", int64_t{9}));
        WCE_EXPECT_TRUE(db.setField("unit.test.v18_elite", "unit_rank", std::string("rare_elite")));
        WCE_EXPECT_TRUE(db.createDerived("item.test.v18_cdmg", "item.base.sword_1h") != nullptr);
        WCE_EXPECT_TRUE(db.setField("item.test.v18_cdmg", "bonus_crit_damage", 0.35));
        WCE_EXPECT_TRUE(db.createDerived("enchant.test.v18_cdmg", "enchant.base.fiery") != nullptr);
        WCE_EXPECT_TRUE(db.setField("enchant.test.v18_cdmg", "bonus_crit_damage", 0.15));
        WCE_EXPECT_TRUE(db.createDerived("set.test.v18_cdmg", "set.base.crusader") != nullptr);
        WCE_EXPECT_TRUE(db.setField("set.test.v18_cdmg", "pieces_4_crit_damage", 0.12));
        WCE_EXPECT_TRUE(db.setField("set.test.v18_cdmg", "pieces_6_crit_damage", 0.20));

        BakedObjectDB b4 = db.bake();
        auto bin4 = b4.serializeBinary();
        BakedObjectDB r4;
        WCE_EXPECT_TRUE(r4.deserializeBinary(bin4));
        const auto* bu = r4.getUnitById(ProtoId("unit.test.v18_elite"));
        const auto* bi = r4.getItemById(ProtoId("item.test.v18_cdmg"));
        const auto* be = r4.getEnchantById(ProtoId("enchant.test.v18_cdmg"));
        const auto* bs = r4.getSetById(ProtoId("set.test.v18_cdmg"));
        WCE_EXPECT_TRUE(bu != nullptr && bi != nullptr && be != nullptr && bs != nullptr);
        WCE_EXPECT_EQ(bu->unitLevel, 9);
        WCE_EXPECT_TRUE(bu->unitRank == UnitRank::RareElite);
        WCE_EXPECT_NEAR(bi->bonusCritDamage, 0.35f, 1e-4);
        WCE_EXPECT_NEAR(be->bonusCritDamage, 0.15f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces4CritDamage, 0.12f, 1e-4);
        WCE_EXPECT_NEAR(bs->pieces6CritDamage, 0.20f, 1e-4);
    }

    // 12. v44 Enchanter NPC & Enchant/Rune material_cost + gold_cost binary roundtrip
    {
        WCE_EXPECT_TRUE(db.loadObjectsFromJson(R"({"objects":[
            {"id":"rune.test.v44_gem","kind":"rune","fields":{
                "name_key":"str.rune.default","rune_type":"offense","tier":2,
                "bonus_str":5.0,"material_cost":"item.mat.gem_shard:4,item.mat.arcane_dust:2","gold_cost":125
            }}
        ]})"));
        BakedObjectDB b44 = db.bake();
        auto bin44 = b44.serializeBinary();
        BakedObjectDB r44;
        WCE_EXPECT_TRUE(r44.deserializeBinary(bin44));

        const auto* enchNpc = r44.getUnitById(ProtoId("unit.npc.enchanter"));
        WCE_EXPECT_TRUE(enchNpc != nullptr);
        if (enchNpc) {
            WCE_EXPECT_TRUE(enchNpc->isEnchanter);
            WCE_EXPECT_TRUE(!enchNpc->isShop);
        }
        for (const char* matId : {"item.mat.arcane_dust", "item.mat.magic_essence", "item.mat.void_crystal",
                                  "item.mat.nexus_core", "item.mat.gem_shard", "item.mat.radiant_gem",
                                  "item.mat.prismatic_gem"}) {
            const auto* mp = r44.getItemById(ProtoId(matId));
            WCE_EXPECT_TRUE(mp != nullptr);
            if (mp) {
                WCE_EXPECT_EQ(mp->itemKind, std::string("material"));
                WCE_EXPECT_EQ(mp->maxStack, 99);
            }
        }
        const auto* fiery = r44.getEnchantById(ProtoId("enchant.base.fiery"));
        WCE_EXPECT_TRUE(fiery != nullptr);
        if (fiery) {
            WCE_EXPECT_EQ(fiery->goldCost, 120);
            WCE_EXPECT_EQ(fiery->materialCost.size(), std::size_t{2});
            if (fiery->materialCost.size() == 2) {
                WCE_EXPECT_EQ(fiery->materialCost[0].itemId, std::string("item.mat.arcane_dust"));
                WCE_EXPECT_EQ(fiery->materialCost[0].count, 3);
                WCE_EXPECT_EQ(fiery->materialCost[1].itemId, std::string("item.mat.magic_essence"));
                WCE_EXPECT_EQ(fiery->materialCost[1].count, 2);
            }
        }
        const auto* testGem = r44.getRuneById(ProtoId("rune.test.v44_gem"));
        WCE_EXPECT_TRUE(testGem != nullptr);
        if (testGem) {
            WCE_EXPECT_EQ(testGem->goldCost, 125);
            WCE_EXPECT_EQ(testGem->materialCost.size(), std::size_t{2});
            if (testGem->materialCost.size() == 2) {
                WCE_EXPECT_EQ(testGem->materialCost[0].itemId, std::string("item.mat.gem_shard"));
                WCE_EXPECT_EQ(testGem->materialCost[0].count, 4);
                WCE_EXPECT_EQ(testGem->materialCost[1].itemId, std::string("item.mat.arcane_dust"));
                WCE_EXPECT_EQ(testGem->materialCost[1].count, 2);
            }
        }
    }

    std::cout << "test_objectdb finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
