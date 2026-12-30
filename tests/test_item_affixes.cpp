#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/ItemAffixes.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <memory>
#include <set>

using namespace wce;

namespace {

bool SameAffixes(const std::vector<RolledAffix>& a, const std::vector<RolledAffix>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].stat != b[i].stat || std::abs(a[i].value - b[i].value) > 1e-5f) return false;
    }
    return true;
}

int FindBagSlot(SimWorld& sim, EntityHandle hero, std::string_view itemId) {
    auto iv = sim.inspectUnit(hero);
    if (!iv) return -1;
    for (const auto& s : iv->inventory) {
        if (s.occupied && s.itemId == itemId) return s.slot;
    }
    return -1;
}

} // namespace

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1. 词缀池与武器白字 roll 纯函数规则。
    {
        const auto* nonSet = baked.getItemById(ProtoId("item.nonset.sword1_t1"));
        const auto* setItem = baked.getItemById(ProtoId("item.base.crusader_chest"));
        const auto* potion = baked.getItemById(ProtoId("item.base.potion_hp"));
        WCE_EXPECT_TRUE(nonSet != nullptr && setItem != nullptr && potion != nullptr);
        if (!nonSet || !setItem || !potion) return 1;

        WCE_EXPECT_TRUE(ItemEligibleForRandomAffixes(*nonSet));
        WCE_EXPECT_TRUE(ItemEligibleForRandomAffixes(*setItem)); // 套装保留固定底子，额外叠少量随机词缀
        WCE_EXPECT_TRUE(!ItemEligibleForRandomAffixes(*potion));
        WCE_EXPECT_TRUE(WeaponEligibleForDamageRoll(*nonSet));
        WCE_EXPECT_TRUE(!WeaponEligibleForDamageRoll(*setItem));

        DeterministicRng rng(12345ULL);
        bool sawRangeSpread = false;
        for (int i = 0; i < 128; ++i) {
            auto a = RollRandomItemAffixes(*nonSet, rng);
            WCE_EXPECT_TRUE(!a.empty());
            std::set<std::string> keys;
            for (const auto& r : a) {
                WCE_EXPECT_TRUE(keys.insert(r.stat).second);
                WCE_EXPECT_TRUE(r.value >= r.minValue - 1e-6f && r.value <= r.maxValue + 1e-6f);
                WCE_EXPECT_TRUE(RolledAffixQuality(r) >= 0.0f && RolledAffixQuality(r) <= 1.0f);
            }
            if (i > 0 && a[0].value != a[0].minValue) sawRangeSpread = true;
        }
        WCE_EXPECT_TRUE(sawRangeSpread);

        // 武器白字倍率范围 0.85~1.15 且多次 roll 有浮动；非武器恒为 1.0。
        bool sawScaleSpread = false;
        float firstScale = 0.0f;
        for (int i = 0; i < 100; ++i) {
            const float s = RollWeaponDamageScale(*nonSet, rng);
            WCE_EXPECT_TRUE(s >= 0.85f - 1e-5f && s <= 1.15f + 1e-5f);
            if (i == 0) firstScale = s;
            else if (s != firstScale) sawScaleSpread = true;
        }
        WCE_EXPECT_TRUE(sawScaleSpread);
        WCE_EXPECT_TRUE(RollWeaponDamageScale(*setItem, rng) == 1.0f);

        // 套装随机词缀条数符合套装专属区间（比散件克制）。
        int setMinC = 0, setMaxC = 0;
        AffixCountRangeForItem(*setItem, setMinC, setMaxC);
        for (int i = 0; i < 64; ++i) {
            auto a = RollRandomItemAffixes(*setItem, rng);
            WCE_EXPECT_TRUE(static_cast<int32_t>(a.size()) >= setMinC && static_cast<int32_t>(a.size()) <= setMaxC);
        }
    }

    TerrainMap ter;
    ter.resize(32, 32);
    ter.rebuildWalkabilityFromCliffs();

    // 2. 掉落 roll -> 地面实例 -> 拾取保留词缀与武器白字倍率；穿脱属性正确加减。
    {
        auto sim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(sim->initialize(baked, ter, 777ULL));
        sim->startGame();
        EntityHandle hero = sim->spawnHeroClass(1, "warrior", 8.0f, 8.0f);
        WCE_EXPECT_TRUE(hero.valid());
        WCE_EXPECT_TRUE(sim->setHeroLevel(hero, 60));
        auto iv0 = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(iv0.has_value());
        if (!iv0) return 1;

        const int mainIdx = static_cast<int>(EquipSlot::MainHand);
        const std::size_t eqSlot = static_cast<std::size_t>(EquipSlot::MainHand);
        if (iv0->equipment[eqSlot].occupied) sim->unequipSlot(hero, mainIdx);
        const float strBefore = sim->inspectUnit(hero)->strength;
        const Vec2 heroPos = sim->inspectUnit(hero)->pos;

        sim->spawnGroundItem("item.nonset.scepter1_t4", heroPos.x + 0.5f, heroPos.y, true);
        uint64_t lootGroundId = 0;
        for (const auto& g : sim->buildSnapshotNow().groundItems) {
            if (g.itemId == "item.nonset.scepter1_t4") lootGroundId = g.id;
        }
        WCE_EXPECT_TRUE(lootGroundId != 0 && sim->pickupGroundItem(hero, lootGroundId));

        const int bagIdx = FindBagSlot(*sim, hero, "item.nonset.scepter1_t4");
        WCE_EXPECT_TRUE(bagIdx >= 0);
        auto iv = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(iv.has_value());
        std::vector<RolledAffix> rolled;
        float droppedScale = 1.0f;
        if (bagIdx >= 0 && iv) {
            rolled = iv->inventory[static_cast<std::size_t>(bagIdx)].affixes;
            droppedScale = iv->inventory[static_cast<std::size_t>(bagIdx)].weaponDmgScale;
            WCE_EXPECT_TRUE(!rolled.empty());
            WCE_EXPECT_TRUE(droppedScale >= 0.85f - 1e-5f && droppedScale <= 1.15f + 1e-5f);
        }

        WCE_EXPECT_TRUE(sim->equipFromInventory(hero, bagIdx));
        auto eqIv = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(eqIv.has_value());
        if (!eqIv) return 1;
        const auto& eqView = eqIv->equipment[eqSlot];
        WCE_EXPECT_TRUE(SameAffixes(eqView.affixes, rolled));
        WCE_EXPECT_NEAR(eqView.weaponDmgScale, droppedScale, 1e-5);
        const auto* ipSword = sim->objectDB().getItemById(ProtoId("item.nonset.scepter1_t4"));
        WCE_EXPECT_TRUE(ipSword != nullptr);
        if (ipSword) {
            float expMin = 0.0f, expMax = 0.0f;
            ScaledWeaponBaseDmg(ipSword->weaponMinDmg, ipSword->weaponMaxDmg, droppedScale, expMin, expMax);
            WCE_EXPECT_NEAR(eqView.weaponMinDmg, expMin, 0.01);
            WCE_EXPECT_NEAR(eqView.weaponMaxDmg, expMax, 0.01);
        }

        WCE_EXPECT_TRUE(sim->unequipSlot(hero, mainIdx));
        WCE_EXPECT_NEAR(sim->inspectUnit(hero)->strength, strBefore, 0.01);

        // 镶嵌宝石后丢弃到地面再捡起，验证完整实例保留（词缀 + 宝石 + 武器倍率都不丢）
        int curBag = FindBagSlot(*sim, hero, "item.nonset.scepter1_t4");
        WCE_EXPECT_TRUE(curBag >= 0 && sim->equipFromInventory(hero, curBag));
        sim->giveItem(hero, "item.prog.rune_ruby");
        WCE_EXPECT_TRUE(sim->socketRune(hero, mainIdx, "rune.wow.ruby"));

        WCE_EXPECT_TRUE(sim->unequipSlot(hero, mainIdx));
        curBag = FindBagSlot(*sim, hero, "item.nonset.scepter1_t4");
        WCE_EXPECT_TRUE(curBag >= 0 && sim->dropItemSlot(hero, curBag));

        uint64_t groundDropId = 0;
        for (const auto& g : sim->buildSnapshotNow().groundItems) {
            if (g.itemId == "item.nonset.scepter1_t4") groundDropId = g.id;
        }
        WCE_EXPECT_TRUE(groundDropId != 0 && sim->pickupGroundItem(hero, groundDropId));
        const int bagAgain = FindBagSlot(*sim, hero, "item.nonset.scepter1_t4");
        WCE_EXPECT_TRUE(bagAgain >= 0);
        auto ivAgain = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(ivAgain.has_value());
        if (bagAgain >= 0 && ivAgain) {
            const auto& slotView = ivAgain->inventory[static_cast<std::size_t>(bagAgain)];
            WCE_EXPECT_TRUE(SameAffixes(slotView.affixes, rolled));
            WCE_EXPECT_NEAR(slotView.weaponDmgScale, droppedScale, 1e-5);
            WCE_EXPECT_EQ(slotView.runes[0], std::string("rune.wow.ruby"));
        }

        // 3. 存档 / 读档恢复随机词缀与武器白字倍率，且数值一致。
        WCE_EXPECT_TRUE(bagAgain >= 0 && sim->equipFromInventory(hero, bagAgain));
        auto eqNowIv = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(eqNowIv.has_value());
        if (!eqNowIv) return 1;
        const auto eqNow = eqNowIv->equipment[eqSlot];
        WCE_EXPECT_TRUE(eqNow.occupied && SameAffixes(eqNow.affixes, rolled));
        const float strWithAffix = sim->inspectUnit(hero)->strength;
        const std::string saveJson = sim->saveRpgStateJson(1);
        WCE_EXPECT_TRUE(saveJson.find("\"affixes\"") != std::string::npos);
        WCE_EXPECT_TRUE(saveJson.find("\"weapon_scale\"") != std::string::npos);
        WCE_EXPECT_TRUE(sim->loadRpgStateJson(saveJson, 1));
        hero = sim->getMainHero(1);
        WCE_EXPECT_TRUE(hero.valid());
        auto ivLoaded = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(ivLoaded.has_value());
        if (!ivLoaded) return 1;
        const auto eqLoaded = ivLoaded->equipment[eqSlot];
        WCE_EXPECT_TRUE(eqLoaded.occupied && SameAffixes(eqLoaded.affixes, eqNow.affixes));
        WCE_EXPECT_NEAR(eqLoaded.weaponDmgScale, eqNow.weaponDmgScale, 1e-5);
        WCE_EXPECT_NEAR(eqLoaded.weaponMinDmg, eqNow.weaponMinDmg, 0.01);
        WCE_EXPECT_NEAR(eqLoaded.weaponMaxDmg, eqNow.weaponMaxDmg, 0.01);
        WCE_EXPECT_NEAR(sim->inspectUnit(hero)->strength, strWithAffix, 0.05);

        // 卸下进背包再读档，背包里的随机词缀和武器倍率也从 inventory_meta 恢复
        WCE_EXPECT_TRUE(sim->unequipSlot(hero, mainIdx));
        const std::string bagSaveJson = sim->saveRpgStateJson(1);
        WCE_EXPECT_TRUE(sim->loadRpgStateJson(bagSaveJson, 1));
        hero = sim->getMainHero(1);
        WCE_EXPECT_TRUE(hero.valid());
        const int bagAfterLoad = FindBagSlot(*sim, hero, "item.nonset.scepter1_t4");
        WCE_EXPECT_TRUE(bagAfterLoad >= 0);
        auto ivB = sim->inspectUnit(hero);
        if (bagAfterLoad >= 0 && ivB) {
            WCE_EXPECT_TRUE(SameAffixes(ivB->inventory[static_cast<std::size_t>(bagAfterLoad)].affixes, rolled));
            WCE_EXPECT_NEAR(ivB->inventory[static_cast<std::size_t>(bagAfterLoad)].weaponDmgScale, droppedScale, 1e-5);
        }

        // 4. 附魔商人洗练：武器同时重 roll 随机词缀和白字倍率；项链与套装也都能洗。
        const int mainSlot = static_cast<int>(EquipSlot::MainHand);
        const Vec2 posAfterLoad = sim->inspectUnit(hero)->pos;
        EntityHandle farEnch = sim->createUnit(0, "unit.npc.enchanter", posAfterLoad.x + 25.0f, posAfterLoad.y + 25.0f);
        WCE_EXPECT_TRUE(bagAfterLoad >= 0 && sim->equipFromInventory(hero, bagAfterLoad));
        WCE_EXPECT_TRUE(!sim->reforgeItemAffixes(hero, farEnch, mainSlot));

        sim->addGold(1, -sim->getGold(1)); // 清空金币
        const Vec2 hpNow = sim->inspectUnit(hero)->pos;
        EntityHandle closeEnch = sim->createUnit(0, "unit.npc.enchanter", hpNow.x + 1.0f, hpNow.y);
        WCE_EXPECT_TRUE(closeEnch.valid());
        WCE_EXPECT_TRUE(!sim->reforgeItemAffixes(hero, closeEnch, mainSlot)); // 金币不足失败

        sim->addGold(1, 20000);
        for (int i = 0; i < 80; ++i) {
            sim->giveItem(hero, "item.mat.arcane_dust");
            sim->giveItem(hero, "item.mat.magic_essence");
            sim->giveItem(hero, "item.mat.void_crystal");
        }
        const ReforgePreview pvNow = sim->previewReforgeAffixes(hero, mainSlot);
        WCE_EXPECT_TRUE(pvNow.ok && !pvNow.cost.empty());
        WCE_EXPECT_TRUE(sim->reforgeItemAffixes(hero, closeEnch, mainSlot));
        auto eqReforged = sim->inspectUnit(hero)->equipment[eqSlot];
        WCE_EXPECT_TRUE(!eqReforged.affixes.empty());
        WCE_EXPECT_TRUE(eqReforged.weaponDmgScale >= 0.85f - 1e-5f && eqReforged.weaponDmgScale <= 1.15f + 1e-5f);
        // 多次洗练应能 roll 出不同的武器白字倍率
        std::set<int> distinctScales{static_cast<int>(std::lround(eqReforged.weaponDmgScale * 100.0f))};
        for (int r = 0; r < 4; ++r) {
            sim->addGold(1, 1000);
            WCE_EXPECT_TRUE(sim->reforgeItemAffixes(hero, closeEnch, mainSlot));
            const float sc = sim->inspectUnit(hero)->equipment[eqSlot].weaponDmgScale;
            WCE_EXPECT_TRUE(sc >= 0.85f - 1e-5f && sc <= 1.15f + 1e-5f);
            distinctScales.insert(static_cast<int>(std::lround(sc * 100.0f)));
        }
        WCE_EXPECT_TRUE(distinctScales.size() > 1);

        sim->equipItemDirect(hero, "item.nonset.neck_phys_t1");
        const int neckSlot = static_cast<int>(EquipSlot::Neck);
        WCE_EXPECT_TRUE(sim->inspectUnit(hero)->equipment[static_cast<std::size_t>(neckSlot)].affixes.empty());
        WCE_EXPECT_TRUE(sim->reforgeItemAffixes(hero, closeEnch, neckSlot));
        WCE_EXPECT_TRUE(!sim->inspectUnit(hero)->equipment[static_cast<std::size_t>(neckSlot)].affixes.empty());

        // 套装装备：掉落时额外 roll 少量随机词缀，固定模板属性与 setId 不变；洗练只换随机部分。
        const Vec2 posChest = sim->inspectUnit(hero)->pos;
        sim->spawnGroundItem("item.base.crusader_chest", posChest.x + 0.5f, posChest.y, true);
        uint64_t setGroundId = 0;
        for (const auto& g : sim->buildSnapshotNow().groundItems) {
            if (g.itemId == "item.base.crusader_chest") setGroundId = g.id;
        }
        WCE_EXPECT_TRUE(setGroundId != 0 && sim->pickupGroundItem(hero, setGroundId));
        int setBagSlot = -1;
        if (auto ivBag = sim->inspectUnit(hero)) {
            for (const auto& s : ivBag->inventory) {
                // 初始背包可能已有同名套装胸甲（无随机词缀），这里必须找刚掉落 roll 出的那件
                if (s.occupied && s.itemId == "item.base.crusader_chest" && !s.affixes.empty()) {
                    setBagSlot = s.slot;
                    break;
                }
            }
        }
        WCE_EXPECT_TRUE(setBagSlot >= 0);
        if (setBagSlot >= 0) {
            auto ivSetBag = sim->inspectUnit(hero); // 局部持有，避免临时 optional 析构后悬垂引用
            WCE_EXPECT_TRUE(ivSetBag.has_value());
            if (!ivSetBag) return 1;
            const auto sv = ivSetBag->inventory[static_cast<std::size_t>(setBagSlot)];
            const auto* ipChest = sim->objectDB().getItemById(ProtoId("item.base.crusader_chest"));
            int sMinC = 0, sMaxC = 0;
            AffixCountRangeForItem(*ipChest, sMinC, sMaxC);
            WCE_EXPECT_TRUE(!sv.affixes.empty() && static_cast<int>(sv.affixes.size()) >= sMinC &&
                            static_cast<int>(sv.affixes.size()) <= sMaxC);
            WCE_EXPECT_TRUE(sv.bonusHp >= ipChest->bonusHp - 0.01f); // 模板固定生命底子没被覆盖或扣减
        }
        WCE_EXPECT_TRUE(setBagSlot >= 0 && sim->equipFromInventory(hero, setBagSlot));
        const int chestSlot = static_cast<int>(EquipSlot::Chest);
        WCE_EXPECT_TRUE(sim->previewReforgeAffixes(hero, chestSlot).ok);
        auto ivSetBefore = sim->inspectUnit(hero);
        const std::string setIdBefore = ivSetBefore ? ivSetBefore->equipment[static_cast<std::size_t>(chestSlot)].setId : "";
        WCE_EXPECT_TRUE(!setIdBefore.empty());
        WCE_EXPECT_TRUE(sim->reforgeItemAffixes(hero, closeEnch, chestSlot));
        auto ivSetAfter = sim->inspectUnit(hero);
        WCE_EXPECT_TRUE(ivSetAfter.has_value());
        if (ivSetAfter) {
            const auto& eqChestAfter = ivSetAfter->equipment[static_cast<std::size_t>(chestSlot)];
            const auto* ipChestAfter = sim->objectDB().getItemById(ProtoId("item.base.crusader_chest"));
            WCE_EXPECT_TRUE(eqChestAfter.setId == setIdBefore);
            WCE_EXPECT_TRUE(!eqChestAfter.affixes.empty());
            WCE_EXPECT_TRUE(ipChestAfter && eqChestAfter.bonusHp >= ipChestAfter->bonusHp - 0.01f);
        }
    }

    // 5. 确定性：相同种子 roll 掉落表两次，世界哈希（含词缀随机流）一致。
    {
        auto s1 = std::make_unique<SimWorld>();
        auto s2 = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(s1->initialize(baked, ter, 424242ULL));
        WCE_EXPECT_TRUE(s2->initialize(baked, ter, 424242ULL));
        s1->startGame();
        s2->startGame();
        s1->rollLootTable("loot.boss.warlord", 12.0f, 12.0f);
        s2->rollLootTable("loot.boss.warlord", 12.0f, 12.0f);
        WCE_EXPECT_EQ(s1->buildSnapshotNow().groundItems.size(), s2->buildSnapshotNow().groundItems.size());
        WCE_EXPECT_EQ(s1->computeWorldHash(), s2->computeWorldHash());
    }

    return wce::test::gFailures == 0 ? 0 : 1;
}
