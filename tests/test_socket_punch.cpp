#include "TestHarness.hpp"

#include "AssetPacker/MapPacker.hpp"
#include "SimCore/SimWorld.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>

using namespace wce;

int main() {
    const std::filesystem::path schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
    MapProject demo = MapProject::CreateDemoTowerDefenseMap(schemaDir);
    BakedObjectDB baked = demo.objectDb.bake();

    // 1. Punch item proto + shop shelves data
    {
        const auto* punchProto = baked.getItemById(ProtoId("item.prog.rune_socket_punch"));
        WCE_EXPECT_TRUE(punchProto != nullptr);
        if (punchProto) {
            WCE_EXPECT_TRUE(punchProto->rarity == ItemRarity::Legendary);
            WCE_EXPECT_EQ(punchProto->addRuneSocket, 1);
        }
        if (const auto* qm = baked.getUnitById(ProtoId("unit.npc.wow_quartermaster"))) {
            auto hasShopItem = [&](const char* id) {
                return std::find(qm->shopItems.begin(), qm->shopItems.end(), id) != qm->shopItems.end();
            };
            WCE_EXPECT_TRUE(hasShopItem("item.prog.argent_signet"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_ruby"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_sapphire"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_emerald"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_diamond"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_topaz"));
            WCE_EXPECT_TRUE(hasShopItem("item.prog.rune_socket_punch"));
        }
        if (const auto* bs = baked.getUnitById(ProtoId("unit.npc.blacksmith"))) {
            WCE_EXPECT_TRUE(std::find(bs->shopItems.begin(), bs->shopItems.end(), "item.prog.runesmith_blade") != bs->shopItems.end());
            WCE_EXPECT_TRUE(std::find(bs->shopItems.begin(), bs->shopItems.end(), "item.prog.rune_socket_punch") != bs->shopItems.end());
        }
        // All legendary & mythic equipment carry 1..3 sockets now.
        int legMythWithSockets = 0;
        for (const auto& it : baked.items()) {
            if (it.rarity >= ItemRarity::Legendary && it.equipSlot != EquipSlot::None) {
                WCE_EXPECT_TRUE(it.runeSockets >= 1 && it.runeSockets <= 3);
                if (it.runeSockets >= 1 && it.runeSockets <= 3) ++legMythWithSockets;
            }
        }
        WCE_EXPECT_TRUE(legMythWithSockets > 200);
    }

    // 2. Punch behavior: Legendary+ only, instance-only, cap 3, save/load persists extra sockets.
    std::string legOneSocketId, rareFeetId;
    for (const auto& it : baked.items()) {
        if (it.rarity == ItemRarity::Legendary && it.equipSlot == EquipSlot::MainHand && it.runeSockets == 1 &&
            it.classRestriction.empty() && it.reqFaction.empty() && legOneSocketId.empty()) {
            legOneSocketId = it.idStr;
        }
        if (it.rarity == ItemRarity::Rare && it.equipSlot == EquipSlot::Feet &&
            (it.armorClass == ArmorClass::None || it.armorClass == ArmorClass::Plate) &&
            it.classRestriction.empty() && it.reqFaction.empty() && rareFeetId.empty()) {
            rareFeetId = it.idStr;
        }
    }
    WCE_EXPECT_TRUE(!legOneSocketId.empty() && !rareFeetId.empty());

    TerrainMap pter;
    pter.resize(24, 24);
    pter.rebuildWalkabilityFromCliffs();
    auto psim = std::make_unique<SimWorld>();
    WCE_EXPECT_TRUE(psim->initialize(baked, pter, 20261229));
    psim->startGame();
    EntityHandle ph = psim->spawnHeroClass(1, "warrior", 8.0f, 8.0f);
    WCE_EXPECT_TRUE(ph.valid());
    psim->setHeroLevel(ph, 80);
    const int32_t legSlot = static_cast<int32_t>(EquipSlot::MainHand);
    const int32_t feetSlot = static_cast<int32_t>(EquipSlot::Feet);

    auto inspectSocketsOn = [&](EntityHandle h, int32_t slotIdx) -> int32_t {
        for (const auto& es : psim->inspectRunes(h).equipSlots) {
            if (es.equipSlotIdx == slotIdx) return es.socketCount;
        }
        return -1;
    };
    auto inspectSockets = [&](int32_t slotIdx) -> int32_t {
        return inspectSocketsOn(ph, slotIdx);
    };
    auto findPunchBagSlot = [&]() -> int32_t {
        if (auto v = psim->inspectUnit(ph)) {
            for (const auto& it : v->inventory) {
                if (it.occupied && it.itemId == "item.prog.rune_socket_punch") return it.slot;
            }
        }
        return -1;
    };

    if (!legOneSocketId.empty() && !rareFeetId.empty()) {
        WCE_EXPECT_TRUE(psim->equipItemDirect(ph, legOneSocketId));
        WCE_EXPECT_EQ(inspectSockets(legSlot), 1);

        WCE_EXPECT_TRUE(psim->equipItemDirect(ph, rareFeetId));
        WCE_EXPECT_TRUE(psim->giveItem(ph, "item.prog.rune_socket_punch"));
        WCE_EXPECT_TRUE(!psim->punchEquipmentSocket(ph, findPunchBagSlot(), feetSlot));
        WCE_EXPECT_EQ(psim->countItem(ph, "item.prog.rune_socket_punch"), 1);

        WCE_EXPECT_TRUE(psim->punchEquipmentSocket(ph, findPunchBagSlot(), legSlot));
        WCE_EXPECT_EQ(inspectSockets(legSlot), 2);
        WCE_EXPECT_EQ(psim->countItem(ph, "item.prog.rune_socket_punch"), 0);
        WCE_EXPECT_TRUE(psim->giveItem(ph, "item.prog.rune_socket_punch"));
        WCE_EXPECT_TRUE(psim->punchEquipmentSocket(ph, findPunchBagSlot(), legSlot));
        WCE_EXPECT_EQ(inspectSockets(legSlot), 3);
        WCE_EXPECT_TRUE(psim->giveItem(ph, "item.prog.rune_socket_punch"));
        WCE_EXPECT_TRUE(!psim->punchEquipmentSocket(ph, findPunchBagSlot(), legSlot));
        WCE_EXPECT_EQ(psim->countItem(ph, "item.prog.rune_socket_punch"), 1);

        // Socket a rune into an added socket; extra sockets travel with the instance & persist in saves.
        WCE_EXPECT_TRUE(psim->giveItem(ph, "item.prog.rune_ruby"));
        WCE_EXPECT_TRUE(psim->socketRune(ph, legSlot, "rune.wow.ruby"));
        const std::string saved = psim->saveRpgStateJson(1);
        std::string loadErr;
        WCE_EXPECT_TRUE(psim->loadRpgStateJson(saved, 1, &loadErr, true));
        EntityHandle restoredH = psim->getMainHero(1);
        WCE_EXPECT_TRUE(restoredH.valid());
        WCE_EXPECT_EQ(inspectSocketsOn(restoredH, legSlot), 3);
        bool foundRuby = false;
        for (const auto& es : psim->inspectRunes(restoredH).equipSlots) {
            if (es.equipSlotIdx == legSlot) {
                for (const auto& s : es.sockets) if (s.runeId == "rune.wow.ruby") foundRuby = true;
            }
        }
        WCE_EXPECT_TRUE(foundRuby);
    }

    // 3. Packed .wmap end-to-end check + kill reputation alliance gate.
    {
        SimWorld wsim;
        std::string err;
        WCE_EXPECT_TRUE(MapPacker::LoadWmapIntoSim(
            std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "maps" / "azeroth_hd_showcase.wmap", wsim, nullptr, &err));
        const auto* pPunch = wsim.objectDB().getItemById(ProtoId("item.prog.rune_socket_punch"));
        WCE_EXPECT_TRUE(pPunch != nullptr && pPunch->addRuneSocket == 1 && pPunch->rarity == ItemRarity::Legendary);
        if (const auto* qm = wsim.objectDB().getUnitById(ProtoId("unit.npc.wow_quartermaster"))) {
            WCE_EXPECT_TRUE(std::find(qm->shopItems.begin(), qm->shopItems.end(), "item.prog.rune_ruby") != qm->shopItems.end());
        }

        TerrainMap ter;
        ter.resize(24, 24);
        ter.rebuildWalkabilityFromCliffs();
        auto rsim = std::make_unique<SimWorld>();
        WCE_EXPECT_TRUE(rsim->initialize(wsim.objectDB(), ter, 424242));
        rsim->startGame();
        EntityHandle heroR = rsim->spawnHeroClass(1, "warrior", 8.0f, 8.0f);
        WCE_EXPECT_TRUE(heroR.valid());
        // Player-allied kill grants reputation; monster-killing-monster and owner-0 kills do not.
        EntityHandle mob = rsim->createUnit(7, "unit.wow.scarlet_crusader", 10.0f, 8.0f);
        int repBefore = rsim->getReputation(1, "faction.wow.scarlet");
        rsim->dealDamage(heroR, mob, 1.0e7f);
        WCE_EXPECT_EQ(rsim->getReputation(1, "faction.wow.scarlet"), repBefore + 250);

        repBefore = rsim->getReputation(1, "faction.wow.scarlet");
        const int rep7Before = rsim->getReputation(7, "faction.wow.scarlet");
        EntityHandle mobKiller = rsim->createUnit(7, "unit.wow.scarlet_crusader", 16.0f, 16.0f);
        EntityHandle victimA = rsim->createUnit(2, "unit.wow.scarlet_crusader", 18.0f, 16.0f);
        rsim->dealDamage(mobKiller, victimA, 1.0e7f);
        WCE_EXPECT_EQ(rsim->getReputation(1, "faction.wow.scarlet"), repBefore);
        WCE_EXPECT_EQ(rsim->getReputation(7, "faction.wow.scarlet"), rep7Before);
    }

    return wce::test::gFailures == 0 ? 0 : 1;
}
