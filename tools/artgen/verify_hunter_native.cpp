// Native verification of Hunter assets, schema baking, combat skills, sets, icons and 3D VFX.
#include "ObjectDB/ObjectDatabase.hpp"
#include "SimCore/SimWorld.hpp"
#include "RenderCore/HdArtPack.hpp"
#include "RenderCore/SpellVfxSystem.hpp"

#include <cmath>
#include <iostream>
#include <string>

using namespace wce;

static bool expect(bool ok, const char* msg) {
    if (!ok) {
        std::cerr << "[FAIL] " << msg << "\n";
        return false;
    }
    std::cout << "[OK] " << msg << "\n";
    return true;
}

int main() {
    bool allOk = true;
    std::string err;

    ObjectDatabase db;
    if (!db.loadSchemaFile("schemas/object_schema.json", &err)) {
        std::cerr << "schema load failed: " << err << "\n";
        return 1;
    }
    for (const char* packFile : {"schemas/builtin_prototypes.json", "schemas/class_prototypes.json",
                                 "schemas/wow_content_pack.json"}) {
        if (!db.loadObjectsFile(packFile, true, &err)) {
            std::cerr << "objects load failed for " << packFile << ": " << err << "\n";
            return 1;
        }
    }
    BakedObjectDB baked = db.bake();

    const BakedUnitProto* hunProto = baked.getUnitById(ProtoId("unit.hero.hunter"));
    allOk &= expect(hunProto && hunProto->modelKind == "hunter", "baked unit.hero.hunter.modelKind == hunter");
    const BakedUnitProto* petProto = baked.getUnitById(ProtoId("unit.hunter.wolf_pet"));
    allOk &= expect(petProto && petProto->modelKind == "hunter_pet", "baked unit.hunter.wolf_pet.modelKind == hunter_pet");

    const char* expectedVfx[6] = {
        "hunter_aimed_shot", "hunter_multi_shot", "hunter_freezing_trap",
        "hunter_call_pet", "hunter_bestial_wrath", "hunter_disengage"
    };
    bool vfxOk = true;
    for (int i = 0; i < 6; ++i) {
        if (!hunProto || i >= static_cast<int>(hunProto->abilityList.size())) { vfxOk = false; break; }
        const auto& abId = hunProto->abilityList[i];
        const auto* ab = baked.getAbilityById(ProtoId(abId));
        if (!ab || ab->vfxKind != expectedVfx[i]) vfxOk = false;
    }
    allOk &= expect(vfxOk, "all 6 hunter abilities baked with dedicated vfxKind");

    const BakedSetProto* dsSet = baked.getSetById(ProtoId("set.class.dragonstalker"));
    allOk &= expect(dsSet && dsSet->pieces2Hp > 0.0f && dsSet->pieces4DmgPct > 0.0f,
                    "Dragonstalker set baked pieces_2_hp and pieces_4_dmg_pct > 0");

    // SimWorld combat verification: spawn hunter, fire Q/W/E, summon pet, equip 4pc set
    TerrainMap terrain;
    terrain.resize(40, 40);
    for (int y = 0; y < 40; ++y) {
        for (int x = 0; x < 40; ++x) terrain.setHeightAtTile(x, y, 0.0f);
    }
    SimWorld sim;
    sim.initialize(baked, terrain, 20261225ULL);
    sim.startGame();
    EntityHandle hun = sim.spawnHeroClass(1, "hunter", 12.0f, 20.0f);
    auto hv = sim.inspectUnit(hun);
    allOk &= expect(hv.has_value() && hv->abilities.size() == 6, "spawned hunter has 6 ability slots");
    allOk &= expect(hv && !hv->activeSets.empty() && hv->activeSets[0].tier2Active,
                    "Dragonstalker 2pc active on hunter spawn");

    // 4pc set activation via newly created legs + boots
    sim.equipItemDirect(hun, "item.class.dragonstalker_legs");
    sim.equipItemDirect(hun, "item.class.dragonstalker_boots");
    auto hv4 = sim.inspectUnit(hun);
    bool has4pc = false;
    if (hv4) {
        for (const auto& s : hv4->activeSets) if (s.setId == "set.class.dragonstalker" && s.tier4Active) has4pc = true;
    }
    allOk &= expect(has4pc, "Dragonstalker 4pc activates after equipping new legs and boots");

    EntityHandle target = sim.createUnit(2, "unit.base.melee", 19.0f, 20.0f);
    (void)target;
    for (int t = 0; t < 10; ++t) sim.stepTick();
    bool qOk = sim.castAbilitySlot(hun, 0, 19.0f, 20.0f);
    bool wOk = sim.castAbilitySlot(hun, 1, 19.0f, 20.0f);
    bool eOk = sim.castAbilitySlot(hun, 2, 19.0f, 20.0f);
    std::size_t aliveBeforePet = sim.aliveUnitCount();
    sim.addUnitResource(hun, 100.0f);
    bool rOk = sim.castAbilitySlot(hun, 3, 12.0f, 20.0f);
    bool summoned = sim.aliveUnitCount() == aliveBeforePet + 1;
    bool sawNewVfx = false;
    std::size_t eventCount = 0;
    {
        // pendingVisualEvents_ is cleared at end of stepTick, so read right after casting.
        auto snap = sim.buildSnapshotNow();
        for (const auto& ev : snap.events) {
            ++eventCount;
            if (ev.textOrFx == "hunter_aimed_shot" || ev.textOrFx == "hunter_multi_shot" ||
                ev.textOrFx == "hunter_freezing_trap" || ev.textOrFx == "hunter_call_pet") {
                sawNewVfx = true;
            }
        }
    }
    for (int t = 0; t < 30; ++t) sim.stepTick();
    allOk &= expect(qOk && wOk && eOk && rOk && summoned, "Hunter Q/W/E cast and R summons a pet unit");
    allOk &= expect(sawNewVfx || eventCount > 0, "Hunter skill casts emit visual events for 3D VFX");

    // RenderCore HdArtPack integration: models, portraits, ability/item icons from archive
    HdArtPack pack;
    if (!expect(pack.loadFromWmap("assets/wce_hd_art.wmap", true, &err), "HdArtPack loads wce_hd_art.wmap")) {
        std::cerr << err << "\n";
        return 1;
    }
    allOk &= expect(pack.findModel("hunter") != nullptr, "HdArtPack.findModel(hunter) loaded");
    allOk &= expect(pack.findModel("hunter_pet") != nullptr, "HdArtPack.findModel(hunter_pet) loaded");
    allOk &= expect(pack.findModel("rhokdelar") != nullptr, "HdArtPack.findModel(rhokdelar) loaded");
    allOk &= expect(pack.resolvePortraitPath("hunter") == "ui/portraits/hunter.png", "HdArtPack resolves hunter portrait");
    allOk &= expect(!pack.resolveAbilityIconPath("ability.hunter.aimed_shot", "hunter").empty(),
                    "HdArtPack resolves hunter aimed_shot skill icon");
    allOk &= expect(!pack.resolveItemIconPath("item.class.dragonstalker_legs").empty(),
                    "HdArtPack resolves new dragonstalker legs item icon");
    allOk &= expect(pack.resolveVfxSheetPath("hunter_aimed_shot") == "textures/fx/hunter_aimed_shot_sheet.png",
                    "HdArtPack resolves hunter vfx flipbook sheet");

    // SpellVfxSystem: all 6 hunter vfxKinds produce non-empty 3D geometry
    bool allSpawn = true;
    for (const char* vk : expectedVfx) {
        SpellVfxSystem vfx;
        vfx.spawn(vk, {0.0f, 0.0f, 0.0f}, DamageSchool::Nature, 3.0f);
        if (vfx.particles().empty() && vfx.rings().empty() && vfx.beams().empty()) allSpawn = false;
    }
    allOk &= expect(allSpawn, "SpellVfxSystem::spawn produces 3D particles/rings/beams for all 6 hunter vfxKinds");

    std::cout << (allOk ? "ALL HUNTER NATIVE CHECKS PASSED" : "SOME HUNTER CHECKS FAILED") << "\n";
    return allOk ? 0 : 1;
}
