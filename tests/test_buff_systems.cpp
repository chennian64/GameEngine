#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1) CancelBuff precision & permission rules (own cancelable buff only, never debuffs/stances/others)
    {
        TerrainMap ter;
        ter.resize(64, 64);
        ter.rebuildWalkabilityFromCliffs();
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(baked, ter, 20261228));
        sim.startGame();
        const EntityHandle hero = sim.createUnit(1, "unit.base.hero", 12.0f, 12.0f);
        WCE_EXPECT_TRUE(hero.valid());
        if (!hero.valid()) return 1;

        sim.addBuff(hero, "buff.base.power_shield", 30.0f);
        sim.addBuff(hero, "buff.base.poison", 30.0f);
        sim.addBuff(hero, "buff.class.defensive_stance", 60.0f);

        auto findInst = [&](const char* id) -> uint64_t {
            auto iv = sim.inspectUnit(hero);
            if (!iv) return 0;
            for (const auto& bv : iv->buffViews) if (bv.buffId == id) return bv.instanceId;
            return 0;
        };
        const uint64_t shieldInst = findInst("buff.base.power_shield");
        const uint64_t poisonInst = findInst("buff.base.poison");
        const uint64_t stanceInst = findInst("buff.class.defensive_stance");
        WCE_EXPECT_TRUE(shieldInst != 0 && poisonInst != 0 && stanceInst != 0);

        auto iv = sim.inspectUnit(hero);
        WCE_EXPECT_TRUE(iv.has_value());
        if (iv) {
            for (const auto& bv : iv->buffViews) {
                if (bv.instanceId == shieldInst) WCE_EXPECT_TRUE(bv.canCancel);
                if (bv.instanceId == poisonInst) WCE_EXPECT_TRUE(!bv.canCancel);
                if (bv.instanceId == stanceInst) WCE_EXPECT_TRUE(!bv.canCancel);
            }
        }

        WCE_EXPECT_TRUE(!sim.cancelBuffInstance(hero, poisonInst, 1));
        WCE_EXPECT_TRUE(!sim.cancelBuffInstance(hero, stanceInst, 1));
        WCE_EXPECT_TRUE(!sim.cancelBuffInstance(hero, shieldInst, 2));
        WCE_EXPECT_TRUE(sim.cancelBuffInstance(hero, shieldInst, 1));
        WCE_EXPECT_EQ(findInst("buff.base.power_shield"), uint64_t{0});

        sim.addBuff(hero, "buff.base.power_shield", 30.0f);
        const uint64_t shieldInst2 = findInst("buff.base.power_shield");
        WCE_EXPECT_TRUE(shieldInst2 != 0);
        SimCommand cmd;
        cmd.tick = sim.currentTick();
        cmd.player = 1;
        cmd.kind = SimCommandKind::CancelBuff;
        cmd.units = {hero};
        cmd.slotIndex = static_cast<int32_t>(static_cast<uint32_t>(shieldInst2));
        cmd.level = static_cast<int32_t>(static_cast<uint32_t>(shieldInst2 >> 32));
        sim.enqueueCommand(cmd);
        sim.stepTick();
        WCE_EXPECT_EQ(findInst("buff.base.power_shield"), uint64_t{0});
        WCE_EXPECT_TRUE(findInst("buff.base.poison") == poisonInst);
        WCE_EXPECT_TRUE(findInst("buff.class.defensive_stance") == stanceInst);
    }

    // 2) Slot/instance stability on refresh, permanent buffs (duration=0), and nameplate aura snapshot
    {
        ObjectDatabase db = demo.objectDb;
        WCE_EXPECT_TRUE(db.createDerived("buff.test.perm_icon", "buff.base.power_shield") != nullptr);
        WCE_EXPECT_TRUE(db.setField("buff.test.perm_icon", "duration", 0.0));
        BakedObjectDB bakedPerm = db.bake();
        TerrainMap ter;
        ter.resize(64, 64);
        ter.rebuildWalkabilityFromCliffs();
        SimWorld sim;
        WCE_EXPECT_TRUE(sim.initialize(bakedPerm, ter, 20261229));
        sim.startGame();
        const EntityHandle hero = sim.createUnit(1, "unit.base.hero", 12.0f, 12.0f);
        const EntityHandle foe = sim.createUnit(2, "unit.base.melee", 20.0f, 20.0f);
        WCE_EXPECT_TRUE(hero.valid() && foe.valid());
        if (!hero.valid() || !foe.valid()) return 1;

        auto orderIds = [&](EntityHandle h) {
            std::vector<std::string> ids;
            auto iv = sim.inspectUnit(h);
            if (iv) for (const auto& bv : iv->buffViews) ids.push_back(bv.buffId);
            return ids;
        };
        auto findBv = [&](EntityHandle h, const char* id) -> std::optional<ActiveBuffView> {
            auto iv = sim.inspectUnit(h);
            if (iv) for (const auto& bv : iv->buffViews) if (bv.buffId == id) return bv;
            return std::nullopt;
        };

        sim.addBuffFromSource(hero, hero, "buff.base.power_shield", 20.0f);
        sim.addBuffFromSource(hero, hero, "buff.wow.bloodlust", 20.0f);
        const auto beforeA = findBv(hero, "buff.base.power_shield");
        const auto orderBefore = orderIds(hero);
        WCE_EXPECT_TRUE(beforeA.has_value() && orderBefore.size() >= 2);

        sim.addBuffFromSource(hero, hero, "buff.base.power_shield", 10.0f);
        const auto afterA = findBv(hero, "buff.base.power_shield");
        const auto orderAfter = orderIds(hero);
        WCE_EXPECT_TRUE(afterA.has_value() && afterA->stacks >= 1);
        if (beforeA && afterA) WCE_EXPECT_EQ(afterA->instanceId, beforeA->instanceId);
        WCE_EXPECT_TRUE(orderBefore == orderAfter);

        // Permanent prototype buff: duration=0 -> remainingTicks=-1, never auto-expires
        sim.addBuffFromSource(hero, hero, "buff.test.perm_icon", -1.0f);
        const auto permBv = findBv(hero, "buff.test.perm_icon");
        WCE_EXPECT_TRUE(permBv.has_value() && permBv->permanent);
        for (int i = 0; i < 150; ++i) sim.stepTick();
        const auto permAfter = findBv(hero, "buff.test.perm_icon");
        WCE_EXPECT_TRUE(permAfter.has_value() && permAfter->permanent);
        if (permBv && permAfter) WCE_EXPECT_EQ(permAfter->instanceId, permBv->instanceId);

        // Nameplate snapshot summary on foe: poison debuff + dispellable power_shield + non-dispellable stance
        sim.addBuffFromSource(hero, foe, "buff.base.poison", 15.0f);
        sim.addBuffFromSource(foe, foe, "buff.base.power_shield", 15.0f);
        sim.addBuffFromSource(foe, foe, "buff.class.defensive_stance", 15.0f);
        sim.stepTick(); // publish fresh render snapshot after applying buffs
        RenderSnapshot prevSnap, snap;
        sim.snapshotBuffer().readLatest(prevSnap, snap);
        bool foundFoe = false;
        for (const auto& u : snap.units) {
            if (u.handle != foe) continue;
            foundFoe = true;
            WCE_EXPECT_TRUE(!u.nameplateBuffs.empty());
            if (!u.nameplateBuffs.empty()) {
                // First icon must be a harmful debuff (poison)
                WCE_EXPECT_TRUE(u.nameplateBuffs.front().isHarmful);
            }
            // Non-dispellable defensive stance (dispelType=0, not invuln/stealth) is excluded from nameplate row
            bool hasStanceBorderless = false;
            for (const auto& ic : u.nameplateBuffs) {
                if (!ic.isHarmful && ic.dispelType == 0) hasStanceBorderless = true;
            }
            WCE_EXPECT_TRUE(!hasStanceBorderless);
        }
        WCE_EXPECT_TRUE(foundFoe);
    }

    if (wce::test::gFailures != 0) {
        std::cerr << "test_buff_systems FAILED with " << wce::test::gFailures << " failures\n";
        return 1;
    }
    std::cout << "test_buff_systems PASSED\n";
    return 0;
}
