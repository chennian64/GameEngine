#include "SimCore/DungeonSystem.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace wce {

namespace {

struct ThemeDressingProfile {
    std::vector<std::string> wallKinds;
    std::vector<std::string> interiorKinds;
    std::vector<std::string> buildingKinds;
    std::vector<std::string> destructibleProtos;
};

ThemeDressingProfile MakeThemeDressing(DungeonTheme theme) {
    switch (theme) {
        case DungeonTheme::ScarletMonastery:
            return {
                {"bush", "birch_tree", "autumn_tree", "wood_fence", "ruins_wall", "flower_meadow"},
                {"wood_fence", "flower_meadow", "bush", "autumn_tree", "pillar", "ruins_wall", "stone_arch", "ancient_obelisk"},
                {"castle_keep", "watchtower", "lumber_mill", "dwarven_hall"},
                {"destructible.base.wooden_crate", "destructible.base.haystack_bale", "destructible.base.ironbound_chest",
                 "destructible.base.ceramic_urn", "destructible.base.siege_barricade"},
            };
        case DungeonTheme::MoltenCore:
            return {
                {"lava_vent", "rock_spire", "boulder_cluster", "charred_tree", "crystal", "rock"},
                {"lava_vent", "boulder_cluster", "charred_tree", "rock_spire", "ruins_wall", "crystal_cluster_large"},
                {"dwarven_hall", "goblin_workshop", "watchtower"},
                {"destructible.base.powder_keg", "destructible.base.crystal_ore_node", "destructible.base.ironbound_chest",
                 "destructible.base.wooden_crate"},
            };
        case DungeonTheme::IcecrownCitadel:
            return {
                {"snowy_pine", "ice_spire_cluster", "crystal", "rock", "ruins_wall", "pillar"},
                {"ice_spire_cluster", "snowy_pine", "crystal_cluster_large", "ruins_wall", "ancient_obelisk", "pillar"},
                {"frost_citadel", "watchtower", "castle_keep"},
                {"destructible.base.ice_wall_segment", "destructible.base.powder_keg", "destructible.base.ironbound_chest",
                 "destructible.base.crystal_ore_node", "destructible.base.wooden_crate"},
            };
        case DungeonTheme::Stratholme:
            return {
                {"dead_tree", "charred_tree", "ruins_wall", "wood_fence", "bush"},
                {"mushroom", "ruins_wall", "wood_fence", "charred_tree", "reed_cluster", "stone_arch", "pillar"},
                {"castle_keep", "lumber_mill", "dwarven_hall", "goblin_workshop"},
                {"destructible.base.plague_cauldron", "destructible.base.wooden_crate", "destructible.base.powder_keg",
                 "destructible.base.ceramic_urn", "destructible.base.siege_barricade", "destructible.base.haystack_bale"},
            };
        case DungeonTheme::BlackTemple:
            return {
                {"pillar", "ancient_obelisk", "crystal", "charred_tree", "ruins_wall"},
                {"ancient_obelisk", "crystal_cluster_large", "pillar", "stone_arch", "ruins_wall"},
                {"castle_keep", "mage_tower", "watchtower"},
                {"destructible.base.ancient_relic_vault", "destructible.base.ironbound_chest",
                 "destructible.base.siege_barricade", "destructible.base.powder_keg", "destructible.base.bone_totem"},
            };
        case DungeonTheme::Naxxramas:
            return {
                {"pillar", "crystal", "charred_tree", "dead_tree", "ruins_wall", "crystal_cluster_large"},
                {"pillar", "ruins_wall", "crystal_cluster_large", "ice_spire_cluster", "ancient_obelisk", "stone_arch"},
                {"frost_citadel", "mage_tower", "castle_keep"},
                {"destructible.base.plague_cauldron", "destructible.base.bone_totem", "destructible.base.stone_sarcophagus",
                 "destructible.base.powder_keg", "destructible.base.ironbound_chest", "destructible.base.ice_wall_segment"},
            };
        case DungeonTheme::SunwellPlateau:
            return {
                {"crystal", "crystal_cluster_large", "pillar", "bush", "birch_tree"},
                {"crystal_cluster_large", "ancient_obelisk", "stone_arch", "pillar", "flower_meadow", "bush"},
                {"arcane_sanctum", "mage_tower", "castle_keep"},
                {"destructible.base.crystal_ore_node", "destructible.base.ancient_relic_vault",
                 "destructible.base.ironbound_chest", "destructible.base.ceramic_urn"},
            };
        case DungeonTheme::MountHyjal:
            return {
                {"giant_redwood", "oak_tree", "birch_tree", "bush", "flower_meadow", "rock"},
                {"oak_tree", "birch_tree", "willow_tree", "flower_meadow", "fallen_log", "boulder_cluster", "mushroom", "bush"},
                {"lumber_mill", "castle_keep", "watchtower"},
                {"destructible.base.harvest_giant_redwood", "destructible.base.wooden_crate",
                 "destructible.base.haystack_bale", "destructible.base.powder_keg", "destructible.base.ironbound_chest"},
            };
        case DungeonTheme::BlackwingLair:
            return {
                {"rock", "boulder_cluster", "rock_spire", "charred_tree", "crystal"},
                {"boulder_cluster", "rock_spire", "pillar", "ruins_wall", "charred_tree", "lava_vent"},
                {"dwarven_hall", "castle_keep", "watchtower"},
                {"destructible.base.stone_sarcophagus", "destructible.base.ironbound_chest",
                 "destructible.base.powder_keg", "destructible.base.wooden_crate", "destructible.base.bone_totem"},
            };
        case DungeonTheme::OnyxiasLair:
            return {
                {"boulder_cluster", "rock", "charred_tree", "rock_spire"},
                {"rock_spire", "boulder_cluster", "charred_tree", "crystal_cluster_large", "lava_vent", "ancient_obelisk"},
                {"dwarven_hall", "castle_keep"},
                {"destructible.base.stone_sarcophagus", "destructible.base.ancient_relic_vault",
                 "destructible.base.powder_keg", "destructible.base.ironbound_chest", "destructible.base.haystack_bale"},
            };
        case DungeonTheme::TempleOfAhnQiraj:
            return {
                {"ancient_obelisk", "stone_arch", "pillar", "ruins_wall", "crystal"},
                {"ancient_obelisk", "stone_arch", "pillar", "ruins_wall", "crystal", "rock_spire"},
                {"arcane_sanctum", "castle_keep", "watchtower"},
                {"destructible.base.ceramic_urn", "destructible.base.stone_sarcophagus",
                 "destructible.base.ancient_relic_vault", "destructible.base.bone_totem", "destructible.base.powder_keg"},
            };
        case DungeonTheme::TempestKeep:
            return {
                {"crystal", "crystal_cluster_large", "pillar", "arcane_tree", "ancient_obelisk"},
                {"arcane_tree", "crystal_cluster_large", "pillar", "ancient_obelisk", "stone_arch", "flower_meadow"},
                {"arcane_sanctum", "mage_tower", "watchtower"},
                {"destructible.base.crystal_ore_node", "destructible.base.ironbound_chest",
                 "destructible.base.ancient_relic_vault", "destructible.base.ceramic_urn"},
            };
        case DungeonTheme::SerpentshrineCavern:
            return {
                {"mushroom", "reed_cluster", "willow_tree", "rock", "bush", "fallen_log"},
                {"mushroom", "reed_cluster", "willow_tree", "fallen_log", "flower_meadow", "boulder_cluster", "rock"},
                {"lumber_mill", "mage_tower", "arcane_sanctum"},
                {"destructible.base.wooden_crate", "destructible.base.powder_keg", "destructible.base.ceramic_urn",
                 "destructible.base.ironbound_chest", "destructible.base.crystal_ore_node"},
            };
    }
    return {{"rock", "bush"}, {"rock", "pillar", "bush"}, {"watchtower"}, {"destructible.base.powder_keg"}};
}

bool IsThemeBuildingKind(const std::string& kind) {
    return kind == "castle_keep" || kind == "watchtower" || kind == "mage_tower" || kind == "lumber_mill"
        || kind == "arcane_sanctum" || kind == "frost_citadel" || kind == "dwarven_hall" || kind == "goblin_workshop";
}

DoodadPlacement MakeStyledDoodad(const std::string& kind, float x, float y, float scale, float yaw) {
    DoodadPlacement d;
    d.kind = kind;
    d.x = x;
    d.y = y;
    d.scale = scale;
    d.yaw = yaw;
    d.blocksPath = true;
    d.walkableTop = false;
    d.castsShadow = true;
    d.collisionRadius = 0.45f;
    if (kind == "bush" || kind == "mushroom" || kind == "reed_cluster" || kind == "flower_meadow" ||
        kind == "fallen_log" || kind == "stone_arch") {
        d.blocksPath = false;
        d.collisionRadius = 0.2f;
    } else if (kind == "stone_bridge_segment") {
        d.blocksPath = false;
        d.walkableTop = true;
        d.collisionRadius = 0.2f;
    } else if (IsThemeBuildingKind(kind)) {
        d.collisionRadius = 1.45f;
    } else if (kind == "cliff_wall") {
        d.collisionRadius = 1.2f;
    } else if (kind == "boulder_cluster") {
        d.collisionRadius = 0.90f;
    } else if (kind == "rock_spire") {
        d.collisionRadius = 0.72f;
    } else if (kind == "lava_vent") {
        d.collisionRadius = 1.05f;
    } else if (kind == "crystal_cluster_large" || kind == "ice_spire_cluster") {
        d.collisionRadius = 0.75f;
    } else if (kind == "giant_redwood") {
        d.collisionRadius = 0.58f;
    } else if (kind == "ancient_obelisk" || kind == "pillar") {
        d.collisionRadius = 0.48f;
    }
    return d;
}

struct DressDestructibleSpec {
    float baseHp;
    float armor;
    float radius;
    bool blocksPath;
    bool giveLoot;
    int32_t lumber;
    float explR;
    float explD;
    const char* sfxDeath;
};

bool FindDressDestructibleSpec(const std::string& protoId, DressDestructibleSpec& out) {
    static const std::vector<std::pair<std::string, DressDestructibleSpec>> kSpecs = {
        {"destructible.base.powder_keg",           {65,  0, 0.55f, true,  false, 0,   4.8f, 150.0f, "sound.base.fire"}},
        {"destructible.base.ironbound_chest",      {220, 45, 0.85f, true,  true,  0,   0.0f, 0.0f,   "sound.base.gold"}},
        {"destructible.base.wooden_crate",         {110, 9, 0.8f,  true,  false, 15,  0.0f, 0.0f,   "sound.base.death"}},
        {"destructible.base.ceramic_urn",          {40,  0, 0.6f,  false, false, 0,   0.0f, 0.0f,   "sound.base.death"}},
        {"destructible.base.stone_sarcophagus",    {380, 72, 1.1f,  true,  true,  0,   0.0f, 0.0f,   "sound.base.death"}},
        {"destructible.base.siege_barricade",      {420, 54, 1.2f,  true,  false, 25,  0.0f, 0.0f,   "sound.base.death"}},
        {"destructible.base.crystal_ore_node",     {360, 36, 0.95f, true,  false, 0,   0.0f, 0.0f,   "sound.base.spell"}},
        {"destructible.base.plague_cauldron",      {90,  9, 0.7f,  true,  false, 0,   4.2f, 95.0f,  "sound.base.spell"}},
        {"destructible.base.ice_wall_segment",     {680, 108,1.4f,  true,  false, 0,   0.0f, 0.0f,   "sound.base.frost"}},
        {"destructible.base.bone_totem",           {150, 18, 0.55f, true,  false, 0,   0.0f, 0.0f,   "sound.base.spell"}},
        {"destructible.base.haystack_bale",        {85,  0, 0.9f,  true,  false, 20,  0.0f, 0.0f,   "sound.base.fire"}},
        {"destructible.base.ancient_relic_vault",  {950, 144,1.35f, true,  true,  0,   0.0f, 0.0f,   "sound.base.gold"}},
        {"destructible.base.harvest_giant_redwood",{180, 0, 0.6f,  true,  false, 120, 0.0f, 0.0f,   "sound.base.death"}},
        {"destructible.base.harvest_snowy_pine",   {110, 0, 0.55f, true,  false, 80,  0.0f, 0.0f,   "sound.base.death"}},
    };
    for (const auto& [id, spec] : kSpecs) {
        if (id == protoId) { out = spec; return true; }
    }
    return false;
}

float DistSqXZ(float ax, float ay, float bx, float by) {
    const float dx = ax - bx, dy = ay - by;
    return dx * dx + dy * dy;
}

} // namespace

DungeonThemeDef DefaultDungeonThemeDef(DungeonTheme theme) {
    DungeonThemeDef d;
    d.nameZh = DungeonThemeNameZh(theme);
    const ThemeDressingProfile dress = MakeThemeDressing(theme);
    d.wallKinds = dress.wallKinds;
    d.interiorKinds = dress.interiorKinds;
    d.buildingKinds = dress.buildingKinds;
    d.destructibleProtos = dress.destructibleProtos;

    auto setSplat = [&d](std::array<uint8_t, 8> wall, std::array<uint8_t, 8> floor, std::array<uint8_t, 8> alt) {
        d.wallSplat = wall; d.floorSplat = floor; d.altFloorSplat = alt;
    };

    switch (theme) {
        case DungeonTheme::ScarletMonastery:
            setSplat({30, 60, 165, 0}, {20, 200, 35, 0}, {30, 120, 105, 0});
            d.trashPool = {"unit.dgn.scarlet_zealot", "unit.dgn.scarlet_arcanist"};
            d.elitePool = {"unit.dgn.scarlet_paladin", "unit.dgn.scarlet_zealot"};
            d.bossProto = "unit.boss.scarlet_commander"; d.doodadKind = "tree";
            d.roomCount = 10; d.mobsPerCombatRoom = 4; d.eliteRooms = 2; d.treasureRooms = 2;
            d.trapsCount = 2; d.doodadsPerRoom = 7; d.bossGuards = 2;
            d.skyTopColor = {0.32f, 0.16f, 0.12f, 1.0f}; d.fogColor = {0.38f, 0.24f, 0.18f, 1.0f};
            d.weather = 0; d.startHour = 14.0f; d.tileset = 1; d.cliffType = 0;
            break;
        case DungeonTheme::MoltenCore:
            setSplat({0, 40, 215, 0}, {0, 225, 30, 0}, {0, 110, 145, 0});
            d.trashPool = {"unit.dgn.molten_firelord", "unit.dgn.molten_magma_hound"};
            d.elitePool = {"unit.dgn.molten_core_brute", "unit.dgn.molten_firelord"};
            d.bossProto = "unit.wow.ragnaros"; d.doodadKind = "rock";
            d.roomCount = 11; d.mobsPerCombatRoom = 5; d.eliteRooms = 3; d.treasureRooms = 2;
            d.trapsCount = 3; d.doodadsPerRoom = 7; d.bossGuards = 2;
            d.shallowPools = true;
            d.enableWater = true; d.waterLevel = -0.35f; d.waterColor = {0.95f, 0.30f, 0.06f, 0.85f};
            d.skyTopColor = {0.38f, 0.10f, 0.04f, 1.0f}; d.fogColor = {0.42f, 0.15f, 0.06f, 1.0f};
            d.weather = 3; d.startHour = 20.0f; d.tileset = 3; d.cliffType = 2;
            break;
        case DungeonTheme::IcecrownCitadel:
            setSplat({0, 0, 120, 135}, {0, 15, 50, 190}, {0, 0, 150, 105});
            d.trashPool = {"unit.dgn.ice_frost_reaver", "unit.dgn.ice_cult_necro"};
            d.elitePool = {"unit.dgn.ice_sindragosa_guard", "unit.dgn.ice_frost_reaver"};
            d.bossProto = "unit.wow.lich_king"; d.doodadKind = "rock";
            d.roomCount = 11; d.mobsPerCombatRoom = 5; d.eliteRooms = 2; d.treasureRooms = 3;
            d.trapsCount = 3; d.doodadsPerRoom = 8; d.bossGuards = 2;
            d.skyTopColor = {0.10f, 0.20f, 0.36f, 1.0f}; d.fogColor = {0.45f, 0.60f, 0.78f, 1.0f};
            d.weather = 2; d.startHour = 21.0f; d.tileset = 2; d.cliffType = 1;
            break;
        case DungeonTheme::Stratholme:
            setSplat({10, 45, 200, 0}, {15, 160, 80, 0}, {15, 90, 150, 0});
            d.trashPool = {"unit.dgn.strath_crypt_ghoul", "unit.dgn.strath_plague_alchemist"};
            d.elitePool = {"unit.dgn.strath_abomination", "unit.dgn.strath_crypt_ghoul"};
            d.bossProto = "unit.boss.tichondrius"; d.doodadKind = "tree";
            d.roomCount = 12; d.mobsPerCombatRoom = 5; d.eliteRooms = 2; d.treasureRooms = 3;
            d.trapsCount = 4; d.doodadsPerRoom = 8; d.bossGuards = 2;
            d.skyTopColor = {0.12f, 0.14f, 0.18f, 1.0f}; d.fogColor = {0.22f, 0.26f, 0.24f, 1.0f};
            d.weather = 1; d.startHour = 22.0f; d.tileset = 0; d.cliffType = 0;
            break;
        case DungeonTheme::BlackTemple:
            setSplat({10, 15, 210, 20}, {20, 90, 125, 20}, {20, 40, 150, 45});
            d.trashPool = {"unit.dgn.bt_fel_guard", "unit.dgn.bt_shadow_acolyte"};
            d.elitePool = {"unit.dgn.bt_demon_hunter", "unit.dgn.bt_fel_guard"};
            d.bossProto = "unit.wow.illidan"; d.doodadKind = "rock";
            d.roomCount = 12; d.mobsPerCombatRoom = 6; d.eliteRooms = 3; d.treasureRooms = 3;
            d.trapsCount = 4; d.doodadsPerRoom = 9; d.bossGuards = 3;
            d.skyTopColor = {0.10f, 0.08f, 0.20f, 1.0f}; d.fogColor = {0.18f, 0.24f, 0.18f, 1.0f};
            d.weather = 3; d.startHour = 23.0f; d.tileset = 3; d.cliffType = 2;
            break;
        case DungeonTheme::Naxxramas:
            setSplat({0, 120, 55, 0}, {0, 70, 170, 0}, {0, 150, 65, 0});
            d.trashPool = {"unit.dgn.ice_cult_necro", "unit.dgn.strath_crypt_ghoul"};
            d.elitePool = {"unit.dgn.ice_frost_reaver", "unit.dgn.strath_abomination"};
            d.bossProto = "unit.boss.kelthuzad"; d.doodadKind = "pillar";
            d.roomCount = 12; d.mobsPerCombatRoom = 5; d.eliteRooms = 3; d.treasureRooms = 3;
            d.trapsCount = 3; d.doodadsPerRoom = 8; d.bossGuards = 2;
            d.skyTopColor = {0.12f, 0.18f, 0.26f, 1.0f}; d.fogColor = {0.18f, 0.26f, 0.34f, 1.0f};
            d.weather = 3; d.startHour = 23.5f; d.tileset = 2; d.cliffType = 0;
            break;
        case DungeonTheme::SunwellPlateau:
            setSplat({25, 205, 140, 0}, {25, 95, 175, 0}, {25, 175, 60, 0});
            d.trashPool = {"unit.dgn.scarlet_arcanist", "unit.dgn.bt_fel_guard"};
            d.elitePool = {"unit.dgn.bt_demon_hunter", "unit.dgn.molten_firelord"};
            d.bossProto = "unit.boss.kiljaeden"; d.doodadKind = "crystal";
            d.roomCount = 13; d.mobsPerCombatRoom = 6; d.eliteRooms = 3; d.treasureRooms = 3;
            d.trapsCount = 4; d.doodadsPerRoom = 8; d.bossGuards = 3;
            d.skyTopColor = {0.22f, 0.24f, 0.42f, 1.0f}; d.fogColor = {0.32f, 0.3f, 0.52f, 1.0f};
            d.weather = 0; d.startHour = 12.0f; d.tileset = 0; d.cliffType = 3;
            break;
        case DungeonTheme::MountHyjal:
            setSplat({40, 110, 110, 0}, {35, 85, 65, 0}, {20, 145, 60, 0});
            d.trashPool = {"unit.dgn.ghoul_raider", "unit.dgn.bt_shadow_acolyte"};
            d.elitePool = {"unit.dgn.ogre_mauler", "unit.wow.infernal_golem"};
            d.bossProto = "unit.boss.archimonde"; d.doodadKind = "tree";
            d.roomCount = 12; d.mobsPerCombatRoom = 6; d.eliteRooms = 3; d.treasureRooms = 3;
            d.trapsCount = 4; d.doodadsPerRoom = 8; d.bossGuards = 3;
            d.skyTopColor = {0.14f, 0.22f, 0.18f, 1.0f}; d.fogColor = {0.2f, 0.32f, 0.24f, 1.0f};
            d.weather = 0; d.startHour = 15.0f; d.tileset = 1; d.cliffType = 0;
            break;
        case DungeonTheme::BlackwingLair:
            setSplat({5, 20, 200, 0}, {5, 45, 150, 0}, {15, 120, 110, 0});
            d.trashPool = {"unit.dgn.molten_magma_hound", "unit.dgn.scarlet_arcanist"};
            d.elitePool = {"unit.dgn.molten_core_brute", "unit.dgn.molten_firelord"};
            d.bossProto = "unit.boss.nefarian"; d.doodadKind = "rock";
            d.roomCount = 11; d.mobsPerCombatRoom = 5; d.eliteRooms = 3; d.treasureRooms = 2;
            d.trapsCount = 3; d.doodadsPerRoom = 8; d.bossGuards = 2;
            d.skyTopColor = {0.16f, 0.1f, 0.14f, 1.0f}; d.fogColor = {0.24f, 0.14f, 0.18f, 1.0f};
            d.weather = 3; d.startHour = 21.0f; d.tileset = 0; d.cliffType = 2;
            break;
        case DungeonTheme::OnyxiasLair:
            setSplat({0, 15, 225, 0}, {10, 60, 195, 0}, {0, 100, 150, 0});
            d.trashPool = {"unit.dgn.molten_magma_hound", "unit.dgn.molten_firelord"};
            d.elitePool = {"unit.dgn.molten_core_brute", "unit.wow.core_hound"};
            d.bossProto = "unit.boss.onyxia"; d.doodadKind = "rock";
            d.shallowPools = true; d.useSignatureBossLoot = true;
            d.roomCount = 10; d.mobsPerCombatRoom = 5; d.eliteRooms = 2; d.treasureRooms = 3;
            d.trapsCount = 3; d.doodadsPerRoom = 7; d.bossGuards = 2;
            d.enableWater = true; d.waterLevel = -0.35f; d.waterColor = {0.95f, 0.32f, 0.08f, 0.85f};
            d.skyTopColor = {0.26f, 0.12f, 0.08f, 1.0f}; d.fogColor = {0.34f, 0.18f, 0.1f, 1.0f};
            d.weather = 3; d.startHour = 19.0f; d.tileset = 0; d.cliffType = 2;
            break;
        case DungeonTheme::TempleOfAhnQiraj:
            setSplat({15, 150, 190, 0}, {20, 115, 200, 0}, {15, 80, 140, 0});
            d.trashPool = {"unit.dgn.strath_crypt_ghoul", "unit.dgn.bt_shadow_acolyte"};
            d.elitePool = {"unit.dgn.strath_abomination", "unit.dgn.molten_core_brute"};
            d.bossProto = "unit.boss.cthun"; d.doodadKind = "pillar";
            d.useSignatureBossLoot = true;
            d.roomCount = 11; d.mobsPerCombatRoom = 6; d.eliteRooms = 3; d.treasureRooms = 2;
            d.trapsCount = 4; d.doodadsPerRoom = 8; d.bossGuards = 3;
            d.skyTopColor = {0.26f, 0.14f, 0.32f, 1.0f}; d.fogColor = {0.3f, 0.18f, 0.38f, 1.0f};
            d.weather = 3; d.startHour = 20.0f; d.tileset = 0; d.cliffType = 3;
            break;
        case DungeonTheme::TempestKeep:
            setSplat({20, 120, 120, 10}, {20, 50, 200, 20}, {20, 130, 70, 0});
            d.trashPool = {"unit.dgn.scarlet_zealot", "unit.dgn.scarlet_arcanist"};
            d.elitePool = {"unit.dgn.bt_demon_hunter", "unit.dgn.bt_fel_guard"};
            d.bossProto = "unit.boss.kaelthas"; d.doodadKind = "crystal";
            d.useSignatureBossLoot = true;
            d.roomCount = 12; d.mobsPerCombatRoom = 5; d.eliteRooms = 3; d.treasureRooms = 3;
            d.trapsCount = 3; d.doodadsPerRoom = 8; d.bossGuards = 3;
            d.skyTopColor = {0.16f, 0.2f, 0.36f, 1.0f}; d.fogColor = {0.28f, 0.26f, 0.46f, 1.0f};
            d.weather = 0; d.startHour = 18.0f; d.tileset = 3; d.cliffType = 3;
            break;
        case DungeonTheme::SerpentshrineCavern:
            setSplat({0, 150, 145, 10}, {0, 90, 190, 0}, {0, 175, 80, 0});
            d.trashPool = {"unit.summon.water_elemental", "unit.wow.treant", "unit.dgn.strath_plague_alchemist"};
            d.elitePool = {"unit.wow.core_hound", "unit.dgn.ice_sindragosa_guard"};
            d.bossProto = "unit.boss.vashj"; d.doodadKind = "mushroom";
            d.shallowPools = true; d.useSignatureBossLoot = true;
            d.roomCount = 11; d.mobsPerCombatRoom = 5; d.eliteRooms = 2; d.treasureRooms = 3;
            d.trapsCount = 4; d.doodadsPerRoom = 8; d.bossGuards = 2;
            d.enableWater = true; d.waterLevel = -0.35f; d.waterColor = {0.12f, 0.52f, 0.62f, 0.85f};
            d.skyTopColor = {0.08f, 0.22f, 0.28f, 1.0f}; d.fogColor = {0.12f, 0.32f, 0.38f, 1.0f};
            d.weather = 1; d.startHour = 16.0f; d.tileset = 1; d.cliffType = 0;
            break;
    }
    return d;
}

uint32_t RollDungeonAffixesForLevel(int32_t keystoneLevel, uint64_t rotationSeed) noexcept {
    const int32_t total = DungeonAffixCountForLevel(keystoneLevel);
    if (total <= 0) return Affix_None;

    // 基础槽（第 1 个词缀）：强韧 / 残暴按轮换种子交替（Wow 式每周强韧-残暴轮换）。
    const bool tyrannicalWeek = ((rotationSeed ^ (rotationSeed >> 17)) & 1ULL) != 0ULL;
    uint32_t result = tyrannicalWeek ? Affix_Tyrannical : Affix_Fortified;

    const int32_t poolPicks = total - 1;
    if (poolPicks <= 0) return result;

    // 词缀池按 (种子, 钥石层数) 确定性洗牌，不同层数/种子得到不同组合。
    uint64_t s = rotationSeed ^ (0x9E3779B97F4A7C15ULL * static_cast<uint64_t>(keystoneLevel + 31));
    if (s == 0) s = 0xD1B54A32D192ED03ULL;
    auto next = [&s]() -> uint64_t {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return s;
    };
    std::array<uint32_t, 7> pool{
        Affix_Raging, Affix_Bolstering, Affix_Volcanic, Affix_Bursting,
        Affix_Sanguine, Affix_Quaking, Affix_Grievous
    };
    for (int i = static_cast<int>(pool.size()) - 1; i > 0; --i) {
        const int j = static_cast<int>(next() % static_cast<uint64_t>(i + 1));
        std::swap(pool[static_cast<std::size_t>(i)], pool[static_cast<std::size_t>(j)]);
    }
    const int32_t picks = std::min(poolPicks, static_cast<int32_t>(pool.size()));
    for (int32_t i = 0; i < picks; ++i) result |= pool[static_cast<std::size_t>(i)];
    return result;
}

const char* DungeonAffixNameZh(uint32_t singleFlag) noexcept {
    switch (singleFlag) {
        case Affix_Fortified:  return "强韧";
        case Affix_Tyrannical: return "残暴";
        case Affix_Raging:     return "暴怒";
        case Affix_Bolstering: return "激励";
        case Affix_Volcanic:   return "火山";
        case Affix_Bursting:   return "崩裂";
        case Affix_Sanguine:   return "血池";
        case Affix_Quaking:    return "震地";
        case Affix_Grievous:   return "重伤";
        default:               return "";
    }
}

std::string DungeonAffixNamesZh(uint32_t affixes) {
    std::string out;
    for (uint32_t bit = 1u; bit <= static_cast<uint32_t>(Affix_Grievous) && bit != 0; bit <<= 1) {
        if ((affixes & bit) == 0) continue;
        const char* nm = DungeonAffixNameZh(bit);
        if (!nm || nm[0] == '\0') continue;
        if (!out.empty()) out += " / ";
        out += nm;
    }
    return out.empty() ? std::string("无") : out;
}

ScaledMonsterStats DungeonGenerator::ComputeMonsterScaling(const GameBalanceConfig& cfg,
                                                           int32_t dungeonLevel,
                                                           DungeonDifficulty difficulty,
                                                           uint32_t affixes,
                                                           bool isBoss,
                                                           int32_t partyHeroCount) noexcept {
    const bool isMythicPlus = (difficulty == DungeonDifficulty::MythicPlus);
    const int32_t keystoneLv = isMythicPlus ? std::clamp(dungeonLevel, kMinKeystoneLevel, kMaxKeystoneLevel) : 1;
    const int32_t lv = isMythicPlus ? kDungeonMythicUnlockLevel : std::clamp(dungeonLevel, 1, kMaxDungeonLevel);
    const int32_t extraLv = lv - 1;
    const int32_t extraHeroes = std::max(0, partyHeroCount - 1);

    float diffMult = 1.0f;
    switch (difficulty) {
        case DungeonDifficulty::Normal:     diffMult = 1.0f; break;
        case DungeonDifficulty::Heroic:     diffMult = cfg.heroicMultiplier; break;
        case DungeonDifficulty::Mythic:     diffMult = cfg.mythicMultiplier; break;
        case DungeonDifficulty::MythicPlus:
            diffMult = cfg.mythicMultiplier * std::pow(cfg.mythicPlusExpBase, static_cast<float>(keystoneLv - 1));
            break;
    }

    ScaledMonsterStats s;
    const float lvF = static_cast<float>(extraLv);
    const float ksRewardMult = isMythicPlus ? (1.0f + 0.08f * static_cast<float>(keystoneLv - 1)) : 1.0f;
    s.hpMult  = (1.0f + cfg.hpScalePerLevel * lvF + cfg.hpScaleQuadratic * lvF * lvF) * diffMult * (1.0f + cfg.partySizeHpBonus * extraHeroes);
    s.dmgMult = (1.0f + cfg.dmgScalePerLevel * extraLv) * std::sqrt(diffMult) * (1.0f + cfg.partySizeDmgBonus * extraHeroes) * cfg.globalMonsterDmgMult;
    s.bonusArmor = cfg.armorScalePerLevel * extraLv + (difficulty >= DungeonDifficulty::Heroic ? 27.0f : 0.0f) + (difficulty >= DungeonDifficulty::Mythic ? 36.0f : 0.0f);
    s.expMult  = (1.0f + cfg.expScalePerLevel * extraLv) * (1.0f + 0.35f * static_cast<float>(difficulty)) * ksRewardMult;
    s.goldMult = (1.0f + cfg.goldScalePerLevel * extraLv) * (1.0f + 0.40f * static_cast<float>(difficulty)) * ksRewardMult;

    if (!isBoss && (affixes & Affix_Fortified)) {
        s.hpMult *= 1.25f;
        s.dmgMult *= 1.15f;
    }
    if (isBoss && (affixes & Affix_Tyrannical)) {
        s.hpMult *= 1.35f;
        s.dmgMult *= 1.25f;
    }
    return s;
}

GeneratedDungeonLayout DungeonGenerator::Generate(DungeonTheme theme,
                                                  int32_t level,
                                                  DungeonDifficulty difficulty,
                                                  uint32_t affixes,
                                                  uint64_t seed,
                                                  const DungeonThemeDef* defOverride) {
    GeneratedDungeonLayout out;
    DeterministicRng rng(seed ^ (static_cast<uint64_t>(level) * 0x9E3779B97F4A7C15ULL) ^ (static_cast<uint64_t>(theme) << 32));

    // 5x the legacy 36x36 footprint: 180x180 tiles (180x180 world units at tileSize 1.0)
    constexpr int32_t kW = 180;
    constexpr int32_t kH = 180;
    out.terrain.resize(kW, kH);

    // 1. Fill entire dungeon with elevated cliff walls initially, then carve rooms & corridors!
    const DungeonThemeDef def = defOverride ? *defOverride : DefaultDungeonThemeDef(theme);
    const std::array<uint8_t, 8>& wallSplat = def.wallSplat;
    const std::array<uint8_t, 8>& floorSplat = def.floorSplat;
    const std::array<uint8_t, 8>& altFloorSplat = def.altFloorSplat;
    const std::string& bossProto = def.bossProto;
    const std::string& doodadKind = def.doodadKind;
    const std::vector<std::string>& trashPool = def.trashPool;
    const std::vector<std::string>& elitePool = def.elitePool;
    const int32_t roomCount = def.roomCount;
    const int32_t mobsPerCombatRoom = def.mobsPerCombatRoom;
    const int32_t eliteRooms = def.eliteRooms;
    const int32_t treasureRooms = def.treasureRooms;
    const int32_t trapsCount = def.trapsCount;
    const int32_t doodadsPerRoom = def.doodadsPerRoom;
    const int32_t bossGuards = def.bossGuards;
    const bool shallowPools = def.shallowPools;
    const bool useSignatureBossLoot = def.useSignatureBossLoot;
    const std::vector<std::string>& roomDecorKinds = def.interiorKinds;
    const ThemeDressingProfile themeDress{def.wallKinds, def.interiorKinds, def.buildingKinds, def.destructibleProtos};

    auto& env = out.terrain.environment();
    env.enableWater = def.enableWater;
    env.waterLevel = def.waterLevel;
    env.waterColor = def.waterColor;
    env.skyTopColor = def.skyTopColor;
    env.fogColor = def.fogColor;
    env.tileset = def.tileset;
    env.cliffType = def.cliffType;
    out.weather = static_cast<WeatherType>(std::clamp(def.weather, 0, 3));
    out.startHour = def.startHour;

    // Tall city-wall style cliff (level 4 = 5.6 world units) so rooms read as walled chambers, not low ledges.
    // Explicitly mark all wall tiles as hard-blocked so wall tops never generate NavMesh polygons or valid
    // snap/blink destinations, and clear the block flag only on carved floors & corridors.
    constexpr uint8_t kWallCliff = 4;
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            out.terrain.setCliffAt(x, y, kWallCliff);
            out.terrain.setBlocked(x, y, true);
            out.terrain.setSplatAt(x, y, wallSplat);
        }
    }

    auto carveRect = [&](int x0, int y0, int x1, int y1) {
        x0 = std::clamp(x0, 2, kW - 3);
        y0 = std::clamp(y0, 2, kH - 3);
        x1 = std::clamp(x1, 2, kW - 3);
        y1 = std::clamp(y1, 2, kH - 3);
        for (int y = std::min(y0, y1); y <= std::max(y0, y1); ++y) {
            for (int x = std::min(x0, x1); x <= std::max(x0, x1); ++x) {
                out.terrain.setCliffAt(x, y, 0);
                out.terrain.setBlocked(x, y, false);
                out.terrain.setHeightAtTile(x, y, 0.0f);
                out.terrain.setSplatAt(x, y, floorSplat);
            }
        }
    };

    auto carveCorridor = [&](Vec2 a, Vec2 b) {
        int ax = static_cast<int>(a.x), ay = static_cast<int>(a.y);
        int bx = static_cast<int>(b.x), by = static_cast<int>(b.y);
        // L-shaped wide 5-tile corridor for smooth multi-unit formations; the elbow flips randomly per seed
        constexpr int kHalf = 2;
        if (rng.nextInt(0, 1) == 0) {
            carveRect(std::min(ax, bx) - kHalf, ay - kHalf, std::max(ax, bx) + kHalf, ay + kHalf);
            carveRect(bx - kHalf, std::min(ay, by) - kHalf, bx + kHalf, std::max(ay, by) + kHalf);
        } else {
            carveRect(ax - kHalf, std::min(ay, by) - kHalf, ax + kHalf, std::max(ay, by) + kHalf);
            carveRect(std::min(ax, bx) - kHalf, by - kHalf, std::max(ax, bx) + kHalf, by + kHalf);
        }
    };

    // 2. Random room layout on a 4x4 cell grid: rooms are ~5x the old floor area (half-extent 9..14)
    //    and each room sits in its own jittered grid cell, so large rooms can never overlap.
    struct RoomPlan { int cx = 0; int cy = 0; int hw = 0; int hh = 0; std::string kind; };
    std::vector<RoomPlan> plans;
    constexpr int kGridCols = 4;
    constexpr int kGridRows = 4;
    const int cellW = kW / kGridCols;
    const int cellH = kH / kGridRows;
    std::vector<int> cells;
    cells.reserve(static_cast<std::size_t>(kGridCols * kGridRows));
    for (int i = 0; i < kGridCols * kGridRows; ++i) cells.push_back(i);
    for (int i = static_cast<int>(cells.size()) - 1; i > 0; --i) {
        const int j = rng.nextInt(0, i);
        std::swap(cells[static_cast<std::size_t>(i)], cells[static_cast<std::size_t>(j)]);
    }
    auto placeInCell = [&](int cellIdx, int hw, int hh, const char* kind) {
        const int col = cellIdx % kGridCols;
        const int row = cellIdx / kGridCols;
        const int jx = std::max(0, cellW / 2 - hw - 2);
        const int jy = std::max(0, cellH / 2 - hh - 2);
        const int cx = col * cellW + cellW / 2 + rng.nextInt(-jx, jx);
        const int cy = row * cellH + cellH / 2 + rng.nextInt(-jy, jy);
        plans.push_back({cx, cy, hw, hh, kind});
    };
    {
        // Start room on the first shuffled cell; boss room on the cell farthest from it.
        const int startCell = cells[0];
        placeInCell(startCell, rng.nextInt(9, 11), rng.nextInt(9, 11), "start");
        int bossPos = 1;
        int bestDist = -1;
        for (int i = 1; i < static_cast<int>(cells.size()); ++i) {
            const int d = std::abs(cells[static_cast<std::size_t>(i)] % kGridCols - startCell % kGridCols)
                        + std::abs(cells[static_cast<std::size_t>(i)] / kGridCols - startCell / kGridCols);
            if (d > bestDist) { bestDist = d; bossPos = i; }
        }
        std::swap(cells[1], cells[static_cast<std::size_t>(bossPos)]);
        placeInCell(cells[1], rng.nextInt(13, 18), rng.nextInt(13, 18), "boss");
    }
    const int regularRooms = std::min(static_cast<int>(cells.size()) - 2, std::max(3, roomCount - 2));
    for (int i = 0; i < regularRooms; ++i) {
        placeInCell(cells[static_cast<std::size_t>(2 + i)], rng.nextInt(9, 14), rng.nextInt(9, 14), "combat");
    }
    // Shuffle elite / treasure kinds onto the regular rooms so every seed spreads them differently.
    {
        std::vector<int> regularIdx;
        for (int i = 2; i < static_cast<int>(plans.size()); ++i) regularIdx.push_back(i);
        for (int i = static_cast<int>(regularIdx.size()) - 1; i > 0; --i) {
            const int j = rng.nextInt(0, i);
            std::swap(regularIdx[static_cast<std::size_t>(i)], regularIdx[static_cast<std::size_t>(j)]);
        }
        int cursor = 0;
        for (int k = 0; k < eliteRooms && cursor < static_cast<int>(regularIdx.size()); ++k, ++cursor) {
            plans[static_cast<std::size_t>(regularIdx[static_cast<std::size_t>(cursor)])].kind = "elite";
        }
        for (int k = 0; k < treasureRooms && cursor < static_cast<int>(regularIdx.size()); ++k, ++cursor) {
            plans[static_cast<std::size_t>(regularIdx[static_cast<std::size_t>(cursor)])].kind = "treasure";
        }
    }

    std::vector<DungeonRoom> rooms;
    rooms.reserve(plans.size());
    for (const auto& p : plans) {
        carveRect(p.cx - p.hw, p.cy - p.hh, p.cx + p.hw, p.cy + p.hh);
        DungeonRoom r;
        r.id = static_cast<int>(rooms.size());
        r.kind = p.kind;
        r.bounds = {static_cast<float>(p.cx - p.hw), static_cast<float>(p.cy - p.hh),
                    static_cast<float>(p.cx + p.hw + 1), static_cast<float>(p.cy + p.hh + 1)};
        r.center = {static_cast<float>(p.cx) + 0.5f, static_cast<float>(p.cy) + 0.5f};
        rooms.push_back(std::move(r));
    }

    // Connect every room to its nearest already-connected neighbour (Prim-style), then add a few loops.
    {
        std::vector<bool> linked(rooms.size(), false);
        linked[0] = true;
        for (std::size_t step = 1; step < rooms.size(); ++step) {
            int bestFrom = -1, bestTo = -1;
            float bestDist = 1e9f;
            for (std::size_t a = 0; a < rooms.size(); ++a) {
                if (!linked[a]) continue;
                for (std::size_t b = 0; b < rooms.size(); ++b) {
                    if (linked[b]) continue;
                    const float d = Vec2::distance(rooms[a].center, rooms[b].center);
                    if (d < bestDist) { bestDist = d; bestFrom = static_cast<int>(a); bestTo = static_cast<int>(b); }
                }
            }
            if (bestTo < 0) break;
            carveCorridor(rooms[static_cast<std::size_t>(bestFrom)].center, rooms[static_cast<std::size_t>(bestTo)].center);
            linked[static_cast<std::size_t>(bestTo)] = true;
        }
        const int extraLinks = std::min(3, static_cast<int>(rooms.size()) / 4);
        for (int i = 0; i < extraLinks; ++i) {
            const int a = rng.nextInt(0, static_cast<int>(rooms.size()) - 1);
            const int b = rng.nextInt(0, static_cast<int>(rooms.size()) - 1);
            if (a != b) carveCorridor(rooms[static_cast<std::size_t>(a)].center, rooms[static_cast<std::size_t>(b)].center);
        }
    }

    // 2b. Random terrain dressing: rolling floor heights + patchy splat colours so no two seeds look identical.
    auto hash01 = [seed](int32_t x, int32_t y, uint32_t salt) -> float {
        uint32_t h = static_cast<uint32_t>(x) * 374761393u + static_cast<uint32_t>(y) * 668265263u
                   + salt * 1442695041u + static_cast<uint32_t>(seed) * 2654435761u;
        h = (h ^ (h >> 13u)) * 1274126177u;
        h ^= (h >> 16u);
        return static_cast<float>(h & 0xFFFFu) / 65535.0f;
    };
    for (int y = 2; y < kH - 2; ++y) {
        for (int x = 2; x < kW - 2; ++x) {
            if (out.terrain.cliffAt(x, y) != 0) continue; // only carved floors
            const float h = (hash01(x / 3, y / 3, 1u) - 0.5f) * 0.30f + (hash01(x, y, 2u) - 0.5f) * 0.08f;
            out.terrain.setHeightAtTile(x, y, h);
            const float t = hash01(x / 4, y / 4, 3u);
            if (t > 0.58f) {
                const float mix = std::clamp((t - 0.58f) / 0.30f, 0.0f, 1.0f);
                std::array<uint8_t, 8> sp{};
                for (std::size_t c = 0; c < 4; ++c) {
                    sp[c] = static_cast<uint8_t>(std::clamp(
                        static_cast<float>(floorSplat[c]) * (1.0f - mix) + static_cast<float>(altFloorSplat[c]) * mix,
                        0.0f, 255.0f));
                }
                out.terrain.setSplatAt(x, y, sp);
            }
        }
    }

    if (shallowPools) {
        // Random shallow lava pools inside rooms: below waterLevel (visible) yet above the deep-water block depth.
        const int poolCount = rng.nextInt(2, 4);
        for (int i = 0; i < poolCount; ++i) {
            const DungeonRoom& r = rooms[static_cast<std::size_t>(rng.nextInt(0, static_cast<int>(rooms.size()) - 1))];
            const float rx = (r.bounds.maxX - r.bounds.minX) * 0.5f - 2.2f;
            const float ry = (r.bounds.maxY - r.bounds.minY) * 0.5f - 2.2f;
            const Vec2 pc{r.center.x + rng.nextRange(-rx, rx), r.center.y + rng.nextRange(-ry, ry)};
            const float pr = rng.nextRange(1.6f, 3.0f);
            for (int y = static_cast<int>(pc.y - pr); y <= static_cast<int>(pc.y + pr); ++y) {
                for (int x = static_cast<int>(pc.x - pr); x <= static_cast<int>(pc.x + pr); ++x) {
                    if (!out.terrain.inBounds(x, y) || out.terrain.cliffAt(x, y) != 0) continue;
                    if (Vec2::distance({static_cast<float>(x) + 0.5f, static_cast<float>(y) + 0.5f}, pc) > pr) continue;
                    out.terrain.setHeightAtTile(x, y, env.waterLevel - 0.15f);
                }
            }
        }
    }

    // 2c. Buildings/decor: varied wall & corner clusters hugging every room's walls (doorways kept clear).
    //     Keep props flush against solid walls (never across corridor openings) with enough clearance so
    //     heroes/AI never wedge into dead-end pockets between a boulder and a wall corner.
    auto pickWallKind = [&]() -> std::string {
        if (themeDress.wallKinds.empty() || rng.nextInt(0, 99) < 40) return doodadKind;
        return themeDress.wallKinds[static_cast<std::size_t>(rng.nextInt(0, static_cast<int>(themeDress.wallKinds.size()) - 1))];
    };
    auto nearCorridorDoorway = [&](const DungeonRoom& r, float px, float py) -> bool {
        const int32_t tx = static_cast<int32_t>(std::floor(px));
        const int32_t ty = static_cast<int32_t>(std::floor(py));
        const int32_t rMinX = static_cast<int32_t>(r.bounds.minX);
        const int32_t rMaxX = static_cast<int32_t>(r.bounds.maxX) - 1;
        const int32_t rMinY = static_cast<int32_t>(r.bounds.minY);
        const int32_t rMaxY = static_cast<int32_t>(r.bounds.maxY) - 1;
        auto hasOpenBeyond = [&](int32_t ox, int32_t oy) {
            return out.terrain.inBounds(ox, oy) && out.terrain.cliffAt(ox, oy) == 0;
        };
        if (ty <= rMinY + 3) {
            for (int dx = -3; dx <= 3; ++dx) if (hasOpenBeyond(tx + dx, rMinY - 1)) return true;
        }
        if (ty >= rMaxY - 3) {
            for (int dx = -3; dx <= 3; ++dx) if (hasOpenBeyond(tx + dx, rMaxY + 1)) return true;
        }
        if (tx <= rMinX + 3) {
            for (int dy = -3; dy <= 3; ++dy) if (hasOpenBeyond(rMinX - 1, ty + dy)) return true;
        }
        if (tx >= rMaxX - 3) {
            for (int dy = -3; dy <= 3; ++dy) if (hasOpenBeyond(rMaxX + 1, ty + dy)) return true;
        }
        return false;
    };
    for (const auto& r : rooms) {
        const float minX = r.bounds.minX + 0.55f, maxX = r.bounds.maxX - 0.55f;
        const float minY = r.bounds.minY + 0.55f, maxY = r.bounds.maxY - 0.55f;
        for (int c = 0; c < 4; ++c) {
            const float px = (c == 0 || c == 2) ? minX + rng.nextRange(0.0f, 0.35f) : maxX - rng.nextRange(0.0f, 0.35f);
            const float py = (c < 2) ? minY + rng.nextRange(0.0f, 0.35f) : maxY - rng.nextRange(0.0f, 0.35f);
            if (nearCorridorDoorway(r, px, py)) continue;
            out.terrain.doodads().push_back(MakeStyledDoodad(pickWallKind(), px, py, rng.nextRange(0.82f, 1.15f), rng.nextRange(0.0f, 6.28f)));
        }
        const int wallCount = doodadsPerRoom + 3;
        for (int i = 4; i < wallCount; ++i) {
            const int side = rng.nextInt(0, 3);
            const bool horizontalWall = (side == 0 || side == 1);
            const float span = horizontalWall ? (maxX - minX) : (maxY - minY);
            const float alongMax = 0.5f - 3.6f / std::max(1.0f, span);
            if (alongMax < 0.04f) continue; // room too small: keep the doorway band clear
            const float along = (rng.nextInt(0, 1) == 0) ? rng.nextRange(0.04f, alongMax)
                                                        : rng.nextRange(1.0f - alongMax, 0.96f);
            float px = minX, py = minY;
            if (side == 0) { px = minX + (maxX - minX) * along; py = minY + rng.nextRange(0.0f, 0.45f); }
            else if (side == 1) { px = minX + (maxX - minX) * along; py = maxY - rng.nextRange(0.0f, 0.45f); }
            else if (side == 2) { px = minX + rng.nextRange(0.0f, 0.45f); py = minY + (maxY - minY) * along; }
            else { px = maxX - rng.nextRange(0.0f, 0.45f); py = minY + (maxY - minY) * along; }
            const int32_t tx = static_cast<int32_t>(px), ty = static_cast<int32_t>(py);
            if (!out.terrain.inBounds(tx, ty) || out.terrain.cliffAt(tx, ty) != 0) continue;
            if (out.terrain.heightAtTile(tx, ty) < -0.2f) continue;
            if (nearCorridorDoorway(r, px, py)) continue;
            bool crowded = false;
            for (const auto& od : out.terrain.doodads()) {
                if (DistSqXZ(od.x, od.y, px, py) < 2.2f * 2.2f) { crowded = true; break; }
            }
            if (crowded) continue;
            out.terrain.doodads().push_back(MakeStyledDoodad(pickWallKind(), px, py, rng.nextRange(0.80f, 1.12f), rng.nextRange(0.0f, 6.28f)));
        }
    }

    // 2c-2. Themed landmark buildings in room wall quadrants: placed before interior props & mob packs so
    //       cross lanes, doorways, the centre spawn and lava pools stay clear and NavMesh routes around them.
    auto placeLandmarks = [&](const DungeonRoom& r, int targetCount, bool guaranteed) {
        if (themeDress.buildingKinds.empty() || targetCount <= 0) return;
        const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
        const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
        const float dxBase = std::max(5.8f, hw - 3.4f);
        const float dyBase = std::max(5.8f, hh - 3.4f);
        int quadOrder[4] = {0, 1, 2, 3};
        for (int i = 3; i > 0; --i) std::swap(quadOrder[i], quadOrder[rng.nextInt(0, i)]);
        const float sxSign[4] = {-1.0f, 1.0f, -1.0f, 1.0f};
        const float sySign[4] = {-1.0f, -1.0f, 1.0f, 1.0f};
        int placed = 0;

        auto tryLandmark = [&](float px, float py, float minGap) -> bool {
            const int32_t tx = static_cast<int32_t>(std::floor(px)), ty = static_cast<int32_t>(std::floor(py));
            if (!out.terrain.inBounds(tx, ty) || out.terrain.cliffAt(tx, ty) != 0) return false;
            if (out.terrain.heightAtTile(tx, ty) < -0.2f || !out.terrain.isWorldWalkable(px, py)) return false;
            for (const auto& od : out.terrain.doodads()) {
                if (DistSqXZ(od.x, od.y, px, py) < minGap * minGap) return false;
            }
            const std::string& bkind = themeDress.buildingKinds[static_cast<std::size_t>(
                rng.nextInt(0, static_cast<int>(themeDress.buildingKinds.size()) - 1))];
            const float sc = rng.nextRange(0.92f, 1.04f);
            const float yaw = std::atan2(r.center.x - px, r.center.y - py);
            DoodadPlacement d = MakeStyledDoodad(bkind, px, py, sc, yaw);
            out.terrain.doodads().push_back(d);
            out.terrain.applyBlockBrush(px, py, 1.55f * sc, true);
            ++placed;
            return true;
        };

        for (int qi = 0; qi < 4 && placed < targetCount; ++qi) {
            const int q = quadOrder[qi];
            tryLandmark(r.center.x + sxSign[q] * dxBase, r.center.y + sySign[q] * dyBase, 2.8f);
        }
        if (guaranteed && placed == 0) {
            // Fallback: pull slightly inward (still outside the 4.8-unit cross lanes) to fit a landmark in.
            for (int qi = 0; qi < 4 && placed == 0; ++qi) {
                const int q = quadOrder[qi];
                tryLandmark(r.center.x + sxSign[q] * (dxBase * 0.86f), r.center.y + sySign[q] * (dyBase * 0.86f), 1.6f);
            }
        }
    };

    for (const auto& r : rooms) {
        if (r.kind == "boss") placeLandmarks(r, 2, true);
        else if (r.kind == "start") placeLandmarks(r, 1, true);
        else if (r.kind == "elite") placeLandmarks(r, 1 + rng.nextInt(0, 1), true);
        else if (r.kind == "treasure") placeLandmarks(r, 1, true);
        else if (rng.nextInt(0, 1) == 0) placeLandmarks(r, 1, false);
    }

    // 2d. Interior dressing: theme props scattered through the four quadrants of every room. The cross lanes
    //     through the room centre stay clear, and spacing avoids stacking props on landmarks or each other.
    for (const auto& r : rooms) {
        const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
        const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
        const int interiorCount = 9 + rng.nextInt(0, 4);
        for (int i = 0; i < interiorCount; ++i) {
            for (int attempt = 0; attempt < 7; ++attempt) {
                const float maxDx = std::max(5.0f, hw - 3.2f);
                const float maxDy = std::max(5.0f, hh - 3.2f);
                const float dx = rng.nextRange(4.8f, std::max(4.9f, maxDx));
                const float dy = rng.nextRange(4.8f, std::max(4.9f, maxDy));
                const float px = r.center.x + (rng.nextInt(0, 1) == 0 ? -dx : dx);
                const float py = r.center.y + (rng.nextInt(0, 1) == 0 ? -dy : dy);
                const int32_t tx = static_cast<int32_t>(px), ty = static_cast<int32_t>(py);
                if (!out.terrain.inBounds(tx, ty) || out.terrain.cliffAt(tx, ty) != 0) continue;
                if (out.terrain.heightAtTile(tx, ty) < -0.2f || !out.terrain.isWorldWalkable(px, py)) continue;
                if (nearCorridorDoorway(r, px, py)) continue;
                bool crowded = false;
                for (const auto& od : out.terrain.doodads()) {
                    if (DistSqXZ(od.x, od.y, px, py) < 2.8f * 2.8f) { crowded = true; break; }
                }
                if (crowded) continue;
                const std::string& kind = roomDecorKinds[static_cast<std::size_t>(
                    rng.nextInt(0, static_cast<int>(roomDecorKinds.size()) - 1))];
                const float sc = rng.nextRange(0.85f, 1.25f);
                out.terrain.doodads().push_back(MakeStyledDoodad(kind, px, py, sc, rng.nextRange(0.0f, 6.28f)));
                break;
            }
        }
    }

    out.terrain.rebuildWalkabilityFromCliffs();

    // Connectivity guard: ensure no placed blocking doodad accidentally choked any room-to-room corridor.
    if (rooms.size() >= 2) {
        bool anyDisconnected = false;
        for (std::size_t ri = 1; ri < rooms.size(); ++ri) {
            if (out.terrain.findPath(rooms[0].center, rooms[ri].center).empty()) {
                anyDisconnected = true;
                break;
            }
        }
        if (anyDisconnected) {
            for (auto& d : out.terrain.doodads()) {
                if (!d.blocksPath || IsThemeBuildingKind(d.kind)) continue;
                for (const auto& r : rooms) {
                    if (nearCorridorDoorway(r, d.x, d.y)) {
                        d.blocksPath = false;
                        break;
                    }
                }
            }
            out.terrain.rebuildWalkabilityFromCliffs();
        }
    }

    // Register room regions for triggers & minimap
    for (const auto& r : rooms) {
        out.terrain.regions().push_back({"dgn.room_" + std::to_string(r.id), "房间 " + r.kind, r.bounds, {0.3f, 0.7f, 1.0f, 0.25f}});
    }

    // 3. Populate Start Room (Healing Fountain + Return Waygate)
    const DungeonRoom& startRoom = rooms[0]; // start room is always planned first
    const DungeonRoom& bossRoom = rooms[1];  // boss room is always planned second
    out.interactables.push_back({
        "dgn.fountain_start", "副本入口恢复泉水", InteractableKind::HealingFountain,
        startRoom.center + Vec2{-1.8f, 1.5f}, {0, 0}, 2.8f, 9999.0f, 9999.0f, false, true, "", "", 45.0f, 0
    });

    // 4. Populate Combat, Elite, Treasure & Boss Rooms with deterministic enemies, traps & chests!
    // 副本掉落分档只由难度决定（不再因等级>=40/60自动跳到高阶表）：
    //   普通难度：loot.dungeon.normal；英雄难度：loot.dungeon.heroic；
    //   史诗/大秘境：小怪/精英/宝箱 loot.dungeon.mythic，首领追加 loot.wow.raid_boss。
    //   具体掉率再按 普通怪35% / 精英100% / 宝箱150% 缩放。
    int32_t lootBand = 0;
    if (difficulty >= DungeonDifficulty::Mythic) lootBand = 2;
    else if (difficulty >= DungeonDifficulty::Heroic) lootBand = 1;
    const std::string trashLoot = lootBand == 2 ? "loot.dungeon.mythic"
                                : lootBand == 1 ? "loot.dungeon.heroic"
                                                : "loot.dungeon.normal";
    const std::string eliteLoot = trashLoot;
    const std::string chestLoot = trashLoot;
    const std::string bossLoot = (lootBand == 2) ? "loot.wow.raid_boss" : trashLoot;

    int32_t totalMobs = 0;
    std::vector<int> trashBag, eliteBag;
    std::size_t trashBagPos = 0, eliteBagPos = 0;
    auto drawBag = [&](const std::vector<std::string>& pool, std::vector<int>& bag, std::size_t& pos) -> std::string {
        if (pool.empty()) return {};
        if (pos >= bag.size()) {
            bag.resize(pool.size());
            for (std::size_t i = 0; i < pool.size(); ++i) bag[i] = static_cast<int>(i);
            // Deterministic Fisher-Yates shuffle via seeded RNG
            for (int i = static_cast<int>(bag.size()) - 1; i > 0; --i) {
                int j = rng.nextInt(0, i);
                std::swap(bag[static_cast<std::size_t>(i)], bag[static_cast<std::size_t>(j)]);
            }
            pos = 0;
        }
        return pool[static_cast<std::size_t>(bag[pos++])];
    };
    auto spawnPack = [&](const DungeonRoom& r, int count, bool elitePreferred) {
        const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
        const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
        for (int i = 0; i < count; ++i) {
            UnitPlacement up;
            // Shuffle-bag draw: random order per seed, but guarantees species variety within a room pack
            const bool eliteSlot = elitePreferred && i < std::max(1, std::min(2, count));
            if (eliteSlot) {
                up.protoId = drawBag(elitePool, eliteBag, eliteBagPos);
            } else {
                up.protoId = drawBag(trashPool, trashBag, trashBagPos);
            }
            if (up.protoId.empty()) continue;
            up.owner = 7; // Neutral Hostile Dungeon Monsters
            up.overrideLootTable = eliteSlot ? eliteLoot : trashLoot;
            // 分层掉率：普通小怪掉率压到 35%，精英保持 100%，宝箱 150%。
            up.lootChanceMult = eliteSlot ? 1.0f : 0.35f;
            // Scatter near the room centre (capped so packs stay a fightable cluster in the bigger rooms)
            const float spreadX = std::min(hw - 1.8f, 6.5f);
            const float spreadY = std::min(hh - 1.8f, 6.5f);
            float px = r.center.x, py = r.center.y;
            for (int tries = 0; tries < 10; ++tries) {
                const float tx = r.center.x + rng.nextRange(-spreadX, spreadX);
                const float ty = r.center.y + rng.nextRange(-spreadY, spreadY);
                if (out.terrain.isWorldWalkable(tx, ty)) { px = tx; py = ty; break; }
            }
            up.x = px;
            up.y = py;
            up.facing = rng.nextRange(-3.14f, 3.14f);
            out.terrain.unitPlacements().push_back(std::move(up));
            ++totalMobs;
        }
    };

    // Every regular room spawns its own pack: combat rooms the largest, elite rooms carry lieutenants.
    for (std::size_t ri = 2; ri < rooms.size(); ++ri) {
        const DungeonRoom& r = rooms[ri];
        if (r.kind == "elite") {
            // Never BossCaster so killing lieutenants doesn't auto-complete the dungeon
            spawnPack(r, 3 + std::min(2, level / 6), true);
        } else if (r.kind == "treasure") {
            spawnPack(r, 2 + std::min(2, level / 4), false);
        } else {
            spawnPack(r, mobsPerCombatRoom + std::min(3, level / 3), false);
        }
    }

    // Treasure chests: one per treasure room, plus a few traps scattered through combat/elite rooms.
    {
        int chestOrdinal = 0;
        for (std::size_t ri = 2; ri < rooms.size(); ++ri) {
            if (rooms[ri].kind != "treasure") continue;
            ++chestOrdinal;
            InteractableDef chest{
                "dgn.chest_treasure_" + std::to_string(chestOrdinal), "秘境宝藏箱", InteractableKind::DestructibleChest,
                rooms[ri].center + Vec2{1.2f, 0.0f}, {0, 0}, 1.4f, 180.0f + level * 40.0f, 180.0f + level * 40.0f,
                false, true, chestLoot, "", 0.0f, 0
            };
            chest.lootChanceMult = 1.5f;
            out.interactables.push_back(std::move(chest));
        }
        std::vector<int> trapRooms;
        for (std::size_t ri = 2; ri < rooms.size(); ++ri) {
            if (rooms[ri].kind == "combat" || rooms[ri].kind == "elite") trapRooms.push_back(static_cast<int>(ri));
        }
        for (int i = 0; i < trapsCount && !trapRooms.empty(); ++i) {
            const DungeonRoom& r = rooms[static_cast<std::size_t>(
                trapRooms[static_cast<std::size_t>(rng.nextInt(0, static_cast<int>(trapRooms.size()) - 1))])];
            const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
            const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
            Vec2 tp = r.center;
            for (int attempt = 0; attempt < 8; ++attempt) {
                tp = r.center + Vec2{rng.nextRange(-(hw - 2.0f), hw - 2.0f), rng.nextRange(-(hh - 2.0f), hh - 2.0f)};
                if (out.terrain.isWorldWalkable(tp.x, tp.y)) break; // don't bury a trap inside a pillar/rock
            }
            out.interactables.push_back({
                "dgn.trap_" + std::to_string(i + 1), "秘境火焰陷阱", InteractableKind::SwitchTrap,
                tp,
                {0, 0}, 1.5f, 9999.0f, 9999.0f,
                false, true, "", "", 40.0f + level * 12.0f, 0
            });
        }
    }

    // 4b. Powder barrels: destructible props tucked into a room corner (chain-explode when attacked).
    {
        int barrelOrdinal = 0;
        for (std::size_t ri = 1; ri < rooms.size(); ++ri) {
            const DungeonRoom& r = rooms[ri];
            if (r.kind != "combat" && r.kind != "elite" && r.kind != "boss") continue;
            if (r.kind != "boss" && rng.nextInt(0, 2) == 0) continue;
            const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
            const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
            Vec2 cluster = r.center;
            bool placed = false;
            for (int attempt = 0; attempt < 8 && !placed; ++attempt) {
                cluster = {r.center.x + (rng.nextInt(0, 1) == 0 ? -1.0f : 1.0f) * (hw - 3.2f),
                           r.center.y + (rng.nextInt(0, 1) == 0 ? -1.0f : 1.0f) * (hh - 3.2f)};
                placed = out.terrain.isWorldWalkable(cluster.x, cluster.y);
            }
            if (!placed) continue;
            const int count = 2 + rng.nextInt(0, 1);
            for (int i = 0; i < count; ++i) {
                const Vec2 bp = cluster + Vec2{rng.nextRange(-0.8f, 0.8f), rng.nextRange(-0.8f, 0.8f)};
                if (!out.terrain.isWorldWalkable(bp.x, bp.y)) continue;
                ++barrelOrdinal;
                // enterRandomDungeon moves layout.interactables as-is (no prototype hydration), so fill every field here.
                InteractableDef barrel;
                barrel.id = "dgn.barrel_" + std::to_string(barrelOrdinal);
                barrel.name = "火药桶";
                barrel.kind = InteractableKind::DestructibleGate;
                barrel.pos = bp;
                barrel.radius = 0.55f;
                barrel.maxHp = 50.0f + level * 15.0f;
                barrel.hp = barrel.maxHp;
                barrel.destructibleProtoId = "destructible.base.barrel";
                barrel.explosionRadius = 4.2f;
                barrel.explosionDamage = 55.0f + level * 12.0f;
                barrel.sfxHit = "sound.base.hit";
                barrel.sfxDeath = "sound.base.fire";
                out.interactables.push_back(std::move(barrel));
            }
        }
    }

    // 4c. Themed destructible clusters: themed breakables, loot chests, explosive kegs & harvestable trees tucked
    //     into quadrant alcoves (never on cross lanes, never overlapping existing chests/traps/barrels).
    //     enterRandomDungeon moves layout.interactables as-is, so every prototype field is filled explicitly here.
    {
        int destOrdinal = 0;
        for (std::size_t ri = 0; ri < rooms.size(); ++ri) {
            const DungeonRoom& r = rooms[ri];
            if (r.kind == "start" || themeDress.destructibleProtos.empty()) continue;
            const float hw = (r.bounds.maxX - r.bounds.minX) * 0.5f;
            const float hh = (r.bounds.maxY - r.bounds.minY) * 0.5f;
            const int itemTarget = (r.kind == "treasure") ? 5 : (r.kind == "boss" ? 3 : 3 + rng.nextInt(0, 2));
            bool lootPlacedInRoom = false;

            for (int item = 0; item < itemTarget; ++item) {
                int poolIdx = rng.nextInt(0, static_cast<int>(themeDress.destructibleProtos.size()) - 1);
                const std::string& protoId = themeDress.destructibleProtos[static_cast<std::size_t>(poolIdx)];
                DressDestructibleSpec spec{};
                if (!FindDressDestructibleSpec(protoId, spec)) continue;
                if (spec.giveLoot && lootPlacedInRoom) continue; // max 1 bonus loot vessel per room

                bool placed = false;
                Vec2 pos = r.center;
                for (int attempt = 0; attempt < 14 && !placed; ++attempt) {
                    const float dx = rng.nextRange(4.6f, std::max(5.0f, hw - 3.4f));
                    const float dy = rng.nextRange(4.6f, std::max(5.0f, hh - 3.4f));
                    const Vec2 cand{r.center.x + (rng.nextInt(0, 1) == 0 ? -dx : dx),
                                    r.center.y + (rng.nextInt(0, 1) == 0 ? -dy : dy)};
                    if (!out.terrain.isWorldWalkable(cand.x, cand.y)) continue;
                    if (out.terrain.heightAtTile(static_cast<int32_t>(cand.x), static_cast<int32_t>(cand.y)) < -0.2f) continue;
                    bool clear = true;
                    for (const auto& od : out.terrain.doodads()) {
                        if (DistSqXZ(od.x, od.y, cand.x, cand.y) < 1.35f * 1.35f) { clear = false; break; }
                    }
                    if (!clear) continue;
                    for (const auto& inter : out.interactables) {
                        if (DistSqXZ(inter.pos.x, inter.pos.y, cand.x, cand.y) < 2.2f * 2.2f) { clear = false; break; }
                    }
                    if (!clear) continue;
                    pos = cand;
                    placed = true;
                }
                if (!placed) continue;

                const float lvScale = 1.0f + 0.08f * static_cast<float>(std::max(0, level - 1));
                InteractableDef d;
                d.id = "dgn.theme_dest_" + std::to_string(++destOrdinal);
                d.name = protoId.substr(protoId.find_last_of('.') + 1); // overwritten by localized display only if needed
                // Friendly localized names matching the ObjectDB prototypes
                if (protoId == "destructible.base.powder_keg") d.name = "烈性火药桶";
                else if (protoId == "destructible.base.ironbound_chest") d.name = "铁箍宝箱";
                else if (protoId == "destructible.base.wooden_crate") d.name = "木货箱堆";
                else if (protoId == "destructible.base.ceramic_urn") d.name = "彩绘陶罐群";
                else if (protoId == "destructible.base.stone_sarcophagus") d.name = "古代石棺";
                else if (protoId == "destructible.base.siege_barricade") d.name = "尖刺拒马";
                else if (protoId == "destructible.base.crystal_ore_node") d.name = "富晶矿脉";
                else if (protoId == "destructible.base.plague_cauldron") d.name = "瘟疫坩埚";
                else if (protoId == "destructible.base.ice_wall_segment") d.name = "寒冰壁垒";
                else if (protoId == "destructible.base.bone_totem") d.name = "兽骨图腾";
                else if (protoId == "destructible.base.haystack_bale") d.name = "草垛捆堆";
                else if (protoId == "destructible.base.ancient_relic_vault") d.name = "古代秘宝库";
                else if (protoId == "destructible.base.harvest_giant_redwood") d.name = "可采伐红杉";
                else if (protoId == "destructible.base.harvest_snowy_pine") d.name = "可采伐雪松";

                d.kind = (spec.giveLoot || spec.lumber > 0 || !spec.blocksPath)
                    ? InteractableKind::DestructibleChest : InteractableKind::DestructibleGate;
                d.pos = pos;
                d.radius = spec.radius;
                d.maxHp = spec.baseHp * lvScale;
                d.hp = d.maxHp;
                d.destroyed = false;
                d.active = true;
                d.lootTableId = spec.giveLoot ? chestLoot : "";
                if (spec.giveLoot) d.lootChanceMult = 1.5f;
                d.destructibleProtoId = protoId;
                d.armor = spec.armor;
                d.lumberYield = spec.lumber;
                d.blocksPath = spec.blocksPath;
                d.blocksSight = false;
                d.sfxHit = "sound.base.hit";
                d.sfxDeath = spec.sfxDeath;
                d.explosionRadius = spec.explR;
                d.explosionDamage = spec.explD * lvScale;
                if (spec.blocksPath) {
                    out.terrain.applyBlockBrush(pos.x, pos.y, std::max(0.9f, spec.radius), true);
                }
                if (spec.giveLoot) lootPlacedInRoom = true;
                out.interactables.push_back(std::move(d));
            }
        }
    }

    // Boss Room: Final Raid Boss + guard pack!
    {
        UnitPlacement boss;
        boss.protoId = bossProto;
        boss.owner = 7;
        boss.x = bossRoom.center.x;
        boss.y = bossRoom.center.y;
        boss.facing = -1.57f;
        // 签名首领专属表也只在史诗难度及以上启用；普通/英雄统一用当前难度掉落表。
        if (!useSignatureBossLoot || difficulty < DungeonDifficulty::Mythic) boss.overrideLootTable = bossLoot;
        out.terrain.unitPlacements().push_back(std::move(boss));
        ++totalMobs;
    }
    spawnPack(bossRoom, bossGuards, false);

    out.runState.active = true;
    out.runState.theme = theme;
    out.runState.difficulty = difficulty;
    out.runState.level = std::clamp(level, 1, kMaxDungeonLevel);
    out.runState.affixes = affixes;
    out.runState.seed = seed;
    out.runState.displayName = std::format("{} [{} Lv.{}]",
                                           def.nameZh.empty() ? std::string(DungeonThemeNameZh(theme)) : def.nameZh,
                                           DungeonDifficultyNameZh(difficulty),
                                           out.runState.level);
    out.runState.totalMonsters = totalMobs;
    out.runState.killedMonsters = 0;
    out.runState.bossDefeated = false;
    out.runState.completed = false;
    out.runState.enemyForcesRequired = totalMobs;
    out.runState.timed = (difficulty == DungeonDifficulty::MythicPlus);
    out.runState.timeLimitSec = out.runState.timed ? (1200.0f + static_cast<float>(out.runState.level) * 60.0f) : 0.0f;
    out.runState.elapsedTicks = 0;
    out.runState.deathPenaltySec = 0;
    out.runState.timedOut = false;
    out.runState.keystoneUpgrade = 0;
    out.runState.returnPortalSpawned = false;
    out.runState.returnPortalPos = {};
    out.runState.startSpawnPos = rooms[0].center;
    out.runState.bossRoomCenter = rooms[1].center;
    out.runState.rooms = std::move(rooms);
    return out;
}

} // namespace wce
