#include "ObjectDB/ObjectDatabase.hpp"
#include "RenderCore/AssetLibrary.hpp"
#include "RenderCore/AudioEngine.hpp"
#include "RenderCore/HdArtPack.hpp"
#include "RenderCore/SceneRenderer.hpp"
#include "RenderCore/SkeletonAnim.hpp"
#include "SimCore/AudioOcclusion.hpp"
#include "TestHarness.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <set>
#include <vector>

int main() {
    using namespace wce;

    // 1. AudioEngine offline synthesis & 3D spatial attenuation/panning verification
    {
        AudioEngine audio;
        WCE_EXPECT_TRUE(audio.initialize(false)); // Headless offline mode for CI
        WCE_EXPECT_TRUE(audio.hasClip("sfx.hit"));
        WCE_EXPECT_TRUE(audio.hasClip("sfx.spell"));
        WCE_EXPECT_TRUE(audio.hasClip("sfx.gold"));
        WCE_EXPECT_TRUE(audio.hasClip("sfx.levelup"));

        // Play 3D sound to the right of listener -> Right channel energy must exceed Left channel!
        audio.playSfx3D("sfx.gold", {10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 30.0f, 1.0f);
        std::vector<float> buf(512 * 2, 0.0f);
        audio.mixFrames(buf.data(), 512);
        double energyL = 0.0, energyR = 0.0;
        for (std::size_t i = 0; i < 512; ++i) {
            energyL += std::abs(buf[i * 2]);
            energyR += std::abs(buf[i * 2 + 1]);
        }
        WCE_EXPECT_TRUE(energyR > 0.5);
        WCE_EXPECT_TRUE(energyR > energyL * 3.0); // Strong stereo right pan!

        // Region reverb preset is clamped and can be applied to the live mix without corrupting output.
        audio.setReverbPreset(99);
        WCE_EXPECT_EQ(audio.reverbPreset(), 3);
        audio.setReverbPreset(-4);
        WCE_EXPECT_EQ(audio.reverbPreset(), 0);
        audio.setReverbPreset(2);
        audio.setReverbTuning(0.5f, 0.6f);
        WCE_EXPECT_NEAR(audio.reverbWetScale(), 0.5f, 1e-4);
        WCE_EXPECT_NEAR(audio.reverbDecayScale(), 0.6f, 1e-4);
        audio.setReverbTuning(-1.0f, 99.0f);
        WCE_EXPECT_NEAR(audio.reverbWetScale(), 1.0f, 1e-4);
        WCE_EXPECT_NEAR(audio.reverbDecayScale(), 1.8f, 1e-4);
        audio.setReverbTuning(3.0f, 2.0f);
        WCE_EXPECT_NEAR(audio.reverbWetScale(), 2.0f, 1e-4);
        WCE_EXPECT_NEAR(audio.reverbDecayScale(), 1.8f, 1e-4);
        audio.playSfx("sfx.hit", 0.8f);
        std::vector<float> revBuf(2048 * 2, 0.0f);
        audio.mixFrames(revBuf.data(), 2048);
        bool finite = true;
        for (float s : revBuf) finite = finite && std::isfinite(s);
        WCE_EXPECT_TRUE(finite);
        audio.shutdown();
    }

    // 1b. Acoustic occlusion: blocked path => non-zero estimate; clear path => 0.
    //     The same clip played through occlusion must be quieter than a clear-line playback.
    {
        TerrainMap tm;
        tm.resize(16, 16);
        tm.setPathingAt(8, 8, PathingFlags::Blocked);
        const float blockedOcclusion = AudioOcclusionBetween(tm, {1.0f, 0.0f, 8.0f}, {15.0f, 0.0f, 8.0f});
        const float clearOcclusion = AudioOcclusionBetween(tm, {1.0f, 0.0f, 1.0f}, {15.0f, 0.0f, 1.0f});
        WCE_EXPECT_TRUE(blockedOcclusion > 0.4f);
        WCE_EXPECT_NEAR(clearOcclusion, 0.0f, 1e-4f);

        // Dynamic occluders (unit/gate/tree circles) muffle a clear terrain path; an empty
        // set preserves the old terrain-only result.
        std::vector<AudioOccluder> dynamicOccluders{{Vec2{8.0f, 8.0f}, 2.0f, 1.0f}};
        const float dynamicOcclusion = AudioOcclusionBetween(tm, {1.0f, 0.0f, 8.0f}, {15.0f, 0.0f, 8.0f}, &dynamicOccluders);
        WCE_EXPECT_TRUE(dynamicOcclusion > 0.3f);
        std::vector<AudioOccluder> noOccluders;
        WCE_EXPECT_NEAR(AudioOcclusionBetween(tm, {1.0f, 0.0f, 1.0f}, {15.0f, 0.0f, 1.0f}, &noOccluders), 0.0f, 1e-4f);

        // Volumetric reverb: a small room produces more early-reflection gain than a large hall.
        const float smallRoomGain = ReverbVolumeGain(Rect{0.0f, 0.0f, 4.0f, 4.0f});
        const float largeHallGain = ReverbVolumeGain(Rect{0.0f, 0.0f, 32.0f, 32.0f});
        WCE_EXPECT_TRUE(smallRoomGain > 1.2f);
        WCE_EXPECT_TRUE(largeHallGain < 0.6f);

        AudioEngine clearAudio;
        AudioEngine blockedAudio;
        WCE_EXPECT_TRUE(clearAudio.initialize(false));
        WCE_EXPECT_TRUE(blockedAudio.initialize(false));
        const Vec3 listener{0.0f, 0.0f, 0.0f};
        const Vec3 right{1.0f, 0.0f, 0.0f};
        const Vec3 source{10.0f, 0.0f, 0.0f};
        clearAudio.playSfx3D("sfx.gold", source, listener, right, 30.0f, 1.0f, 1.0f, 0.0f);
        blockedAudio.playSfx3D("sfx.gold", source, listener, right, 30.0f, 1.0f, 1.0f, 0.95f);
        std::vector<float> clearBuf(1024 * 2, 0.0f);
        std::vector<float> blockedBuf(1024 * 2, 0.0f);
        clearAudio.mixFrames(clearBuf.data(), 1024);
        blockedAudio.mixFrames(blockedBuf.data(), 1024);
        double clearEnergy = 0.0, blockedEnergy = 0.0;
        for (std::size_t i = 0; i < clearBuf.size(); ++i) {
            clearEnergy += std::abs(clearBuf[i]);
            blockedEnergy += std::abs(blockedBuf[i]);
        }
        WCE_EXPECT_TRUE(clearEnergy > 0.0);
        WCE_EXPECT_TRUE(blockedEnergy < clearEnergy * 0.8);
        clearAudio.shutdown();
        blockedAudio.shutdown();
    }

    // 2. AssetLibrary glTF 2.0 export + import roundtrip (vertices, normals, indices, skinning bone)
    {
        auto tmpGltf = std::filesystem::temp_directory_path() / "wce_test_obelisk.gltf";
        std::string err;
        WCE_EXPECT_TRUE(AssetLibrary::ExportSampleGltfAsset(tmpGltf, &err));

        AssetLibrary lib;
        ImportedMesh mesh;
        WCE_EXPECT_TRUE(lib.importGltfMesh(tmpGltf, mesh, &err));
        WCE_EXPECT_EQ(mesh.vertices.size(), std::size_t{5});
        WCE_EXPECT_EQ(mesh.indices.size(), std::size_t{18});
        WCE_EXPECT_TRUE(mesh.hasSkinning);
        WCE_EXPECT_EQ(mesh.boneNames.size(), std::size_t{1});
        WCE_EXPECT_EQ(mesh.boneNames[0], std::string("ObeliskRoot"));
        WCE_EXPECT_TRUE(lib.getMesh(mesh.id) != nullptr);
        std::filesystem::remove(tmpGltf);
    }

    // 3. WCE HD Art Pack (assets/wce_hd_art.wmap): SHA-256 verification, 19 skeletal GLBs, animations, PBR PNGs & 6 terrain textures!
    {
        auto hdWmap = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "wce_hd_art.wmap";
        if (std::filesystem::exists(hdWmap)) {
            HdArtPack pack;
            std::string err;
            WCE_EXPECT_TRUE(pack.loadFromWmap(hdWmap, true, &err));
            WCE_EXPECT_TRUE(pack.models().size() >= 19);
            WCE_EXPECT_EQ(pack.classArt().size(), std::size_t{8});

            static constexpr const char* kExpectedModels[] = {
                "mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman",
                "footman", "archer", "hero", "ghoul", "ogre", "tower", "frost_tower",
                "pine_tree", "oak_tree", "rock", "pillar"
            };
            for (const char* mk : kExpectedModels) {
                const auto* mdl = pack.findModel(mk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->vertices.size() >= 1000);
                    WCE_EXPECT_TRUE(mdl->indices.size() >= 3000);
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid());
                    WCE_EXPECT_TRUE(mdl->metalRoughImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Idle"));
                    WCE_EXPECT_TRUE(mdl->clips.contains("Attack"));
                    Mat4 mats[SkinnedGlbData::kMaxJoints];
                    mdl->evaluateSkinMatrices(AnimState::Attack, 0.35f, mats);
                    WCE_EXPECT_TRUE(std::isfinite(mats[0].m[0]));
                }
            }

            // Classic raid bosses & skill summons (new GLB models + portraits + skill/item icons + VFX sheets)
            const char* newBossModels[] = {"onyxia", "cthun", "kaelthas", "vashj", "cthun_tentacle", "phoenix"};
            for (const char* mk : newBossModels) {
                const auto* mdl = pack.findModel(mk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid() && mdl->metalRoughImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Idle") && mdl->clips.contains("Cast") && mdl->clips.contains("Dead"));
                }
                WCE_EXPECT_TRUE(pack.getRawFile(pack.resolvePortraitPath(mk)).has_value());
            }
            const char* newBossAbilities[] = {
                "ability.boss.onyxia_breath", "ability.boss.onyxia_wing_blast", "ability.boss.onyxia_lair_swarm", "ability.boss.onyxia_magma_nova",
                "ability.boss.cthun_eye_beam", "ability.boss.cthun_dark_gaze", "ability.boss.cthun_summon_tentacles", "ability.boss.cthun_madness",
                "ability.boss.kael_pyroblast", "ability.boss.kael_phoenix_summon", "ability.boss.kael_flame_strike", "ability.boss.kael_arcane_barrage",
                "ability.boss.vashj_multishot", "ability.boss.vashj_lightning_chain", "ability.boss.vashj_poison_nova", "ability.boss.vashj_tidal_wave",
                "ability.boss.scarlet_divine_storm", "ability.boss.scarlet_consecration", "ability.boss.scarlet_holy_mend", "ability.boss.scarlet_crusade_wrath",
            };
            for (const char* abId : newBossAbilities) {
                std::string iconPath = pack.resolveAbilityIconPath(abId, "");
                WCE_EXPECT_TRUE(!iconPath.empty() && pack.getRawFile(iconPath).has_value());
            }
            for (const char* pk : {"scarlet_paladin", "tichondrius"}) {
                WCE_EXPECT_TRUE(pack.getRawFile(pack.resolvePortraitPath(pk)).has_value());
            }
            const char* newItemIds[] = {
                "item.classic.dragon_tooth_pendant", "item.classic.onyxia_scale_cloak", "item.classic.cthun_eye_staff",
                "item.classic.mishundare_crown", "item.classic.kt_flamestrike_blade", "item.classic.vashj_cobra_fang",
            };
            for (const char* iid : newItemIds) {
                std::string ip = pack.resolveItemIconPath(iid);
                WCE_EXPECT_TRUE(!ip.empty() && pack.getRawFile(ip).has_value());
            }
            const char* newVfx[] = {"onyxia_breath", "cthun_eye_beam", "cthun_gaze", "kael_phoenix", "vashj_nova"};
            for (const char* vk : newVfx) {
                std::string vp = pack.resolveVfxSheetPath(vk);
                WCE_EXPECT_TRUE(!vp.empty() && pack.getRawFile(vp).has_value());
            }

            static constexpr const char* kExpectedTer[] = {"grass", "dirt", "stone", "snow", "cliff", "water"};
            for (const char* tn : kExpectedTer) {
                const auto* img = pack.findTerrainTexture(tn);
                WCE_EXPECT_TRUE(img != nullptr && img->valid());
            }
            // Map-local material packs keep their sub-directory in the lookup key.
            if (auto grassPng = pack.getRawFile("textures/terrain/grass.png"); grassPng.has_value()) {
                WCE_EXPECT_TRUE(pack.addTerrainTextureBytes("tests/grass", *grassPng, false));
                const auto* custom = pack.findTerrainTexture("tests/grass");
                WCE_EXPECT_TRUE(custom != nullptr && custom->valid());
            }

            WCE_EXPECT_TRUE(!pack.resolvePortraitPath("paladin").empty());
            WCE_EXPECT_TRUE(!pack.resolveAbilityIconPath("ability.base.frost_nova", "mage").empty());
            WCE_EXPECT_TRUE(!pack.resolveVfxSheetPath("holy_nova").empty());

            // Every ability & item prototype icon resolves to an actual PNG inside the HD art pack
            for (const char* abId : {
                     "ability.base.devotion_aura", "ability.base.dispel_magic", "ability.base.power_word_shield",
                     "ability.base.summon_elemental", "ability.base.taunt_roar", "ability.base.war_stomp",
                     "ability.mage.evocation", "ability.custom.super_nova", "ability.wow.bloodlust",
                     "ability.wow.pyroblast", "ability.boss.armageddon",
                     "ability.warrior.pummel", "ability.rogue.kick",
                     "ability.mage.counterspell", "ability.shaman.wind_shear",
                     "ability.paladin.rebuke", "ability.hunter.counter_shot",
                     "ability.druid.skull_bash", "ability.warlock.spell_lock",
                     "ability.priest.silence",
                     "ability.warrior.defensive_stance", "ability.warrior.berserker_stance",
                     "ability.druid.bear_form", "ability.druid.cat_form",
                     "ability.hunter.aspect_hawk"}) {
                std::string p = pack.resolveAbilityIconPath(abId, "");
                WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
            }
            // Verify all 9 class active interrupts map to pairwise-distinct, valid HD icons & counterspell VFX resolves
            {
                const std::pair<const char*, const char*> kInterrupts[9] = {
                    {"ability.warrior.pummel",      "warrior"},
                    {"ability.rogue.kick",          "rogue"},
                    {"ability.mage.counterspell",   "mage"},
                    {"ability.shaman.wind_shear",   "shaman"},
                    {"ability.paladin.rebuke",      "paladin"},
                    {"ability.hunter.counter_shot", "hunter"},
                    {"ability.druid.skull_bash",    "druid"},
                    {"ability.warlock.spell_lock",  "warlock"},
                    {"ability.priest.silence",      "priest"},
                };
                std::vector<std::string> resolvedIcons;
                for (const auto& [abId, cls] : kInterrupts) {
                    std::string p = pack.resolveAbilityIconPath(abId, cls);
                    WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
                    for (const auto& prev : resolvedIcons) {
                        WCE_EXPECT_TRUE(p != prev);
                    }
                    resolvedIcons.push_back(std::move(p));
                }
                std::string csVfx = pack.resolveVfxSheetPath("counterspell");
                WCE_EXPECT_TRUE(!csVfx.empty() && pack.getRawFile(csVfx).has_value());
            }
            for (const char* itId : {
                     "item.base.potion_hp", "item.base.potion_mp", "item.base.boots_speed", "item.base.claws_attack",
                     "item.base.frost_blade", "item.base.greatsword_2h", "item.base.frostwolf_gloves", "item.base.frostwolf_ring",
                     "item.wow.frostmourne_mythic", "item.wow.thunderfury",
                     "item.equip.sunwell_crown", "item.equip.wildheart_bow", "item.equip.fel_greataxe",
                     "item.equip.arcane_signet", "item.equip.solar_flask"}) {
                std::string p = pack.resolveItemIconPath(itId);
                WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
            }

            // Paperdoll & Talent Tree UI icon path resolution (9 class emblems, 4 armor masteries, sets & all 81 talents)
            for (const char* cls : {"mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"}) {
                std::string p = pack.resolveClassEmblemPath(cls);
                WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
            }
            for (ArmorClass ac : {ArmorClass::Cloth, ArmorClass::Leather, ArmorClass::Mail, ArmorClass::Plate}) {
                std::string p = pack.resolveArmorMasteryPath(ac);
                WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
            }
            for (const char* sid : {"set.base.crusader", "set.base.frostwolf", "set.class.dragonstalker",
                                    "set.class.archmage", "set.class.might", "set.class.bloodfang",
                                    "set.class.oracle", "set.class.nemesis", "set.class.cenarion", "set.class.earthfury"}) {
                std::string p = pack.resolveSetIconPath(sid);
                WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
            }
            {
                auto schemaDir = std::filesystem::path(WCE_SOURCE_DIR) / "schemas";
                ObjectDatabase odb;
                std::string dbErr;
                WCE_EXPECT_TRUE(odb.loadSchemaFile(schemaDir / "object_schema.json", &dbErr));
                WCE_EXPECT_TRUE(odb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true, &dbErr));
                WCE_EXPECT_TRUE(odb.loadObjectsFile(schemaDir / "class_prototypes.json", true, &dbErr));
                WCE_EXPECT_TRUE(odb.loadObjectsFile(schemaDir / "wow_content_pack.json", true, &dbErr));
                BakedObjectDB baked = odb.bake();
                int classTalents = 0;
                int universalTalents = 0;
                int talentAbilities = 0;
                int unlockKeystonesChecked = 0;
                for (const auto& tp : baked.talents()) {
                    if (tp.classRestriction.empty()) ++universalTalents;
                    else ++classTalents;
                    std::string p = pack.resolveTalentIconPath(tp.idStr);
                    WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
                    if (!tp.unlockAbilityStr.empty()) {
                        ++unlockKeystonesChecked;
                        WCE_EXPECT_EQ(p, pack.resolveAbilityIconPath(tp.unlockAbilityStr, tp.classRestriction));
                    }
                }
                for (const auto& ab : baked.abilities()) {
                    if (ab.idStr.starts_with("ability.talent.")) {
                        ++talentAbilities;
                        std::string p = pack.resolveAbilityIconPath(ab.idStr);
                        WCE_EXPECT_TRUE(!p.empty() && pack.getRawFile(p).has_value());
                    }
                }
                WCE_EXPECT_EQ(classTalents, 513);
                WCE_EXPECT_EQ(universalTalents, 57);
                WCE_EXPECT_EQ(talentAbilities, 30);
                WCE_EXPECT_EQ(unlockKeystonesChecked, 30);

                // Every one of the 9 hero classes must have pairwise-distinct, valid HD icons across
                // all base/stance abilities + active class interrupt + class talent unlock abilities.
                const std::pair<const char*, const char*> kClassInterrupts[9] = {
                    {"warrior", "ability.warrior.pummel"},
                    {"paladin", "ability.paladin.rebuke"},
                    {"mage",    "ability.mage.counterspell"},
                    {"priest",  "ability.priest.silence"},
                    {"rogue",   "ability.rogue.kick"},
                    {"warlock", "ability.warlock.spell_lock"},
                    {"druid",   "ability.druid.skull_bash"},
                    {"shaman",  "ability.shaman.wind_shear"},
                    {"hunter",  "ability.hunter.counter_shot"},
                };
                for (const auto& [cls, intAb] : kClassInterrupts) {
                    const auto* heroProto = baked.getUnitById(ProtoId(std::string("unit.hero.") + cls));
                    WCE_EXPECT_TRUE(heroProto != nullptr);
                    if (!heroProto) continue;
                    std::vector<std::string> kitAbilities = heroProto->abilityList;
                    if (std::find(kitAbilities.begin(), kitAbilities.end(), intAb) == kitAbilities.end()) {
                        kitAbilities.push_back(intAb);
                    }
                    for (const auto& tp : baked.talents()) {
                        if ((tp.classRestriction == cls || tp.classRestriction.empty()) && !tp.unlockAbilityStr.empty()) {
                            if (std::find(kitAbilities.begin(), kitAbilities.end(), tp.unlockAbilityStr) == kitAbilities.end()) {
                                kitAbilities.push_back(tp.unlockAbilityStr);
                            }
                        }
                    }
                    WCE_EXPECT_TRUE(kitAbilities.size() >= 13u);
                    std::set<std::string> usedIcons;
                    for (const auto& abId : kitAbilities) {
                        std::string iconPath = pack.resolveAbilityIconPath(abId, cls);
                        WCE_EXPECT_TRUE(!iconPath.empty() && pack.getRawFile(iconPath).has_value());
                        WCE_EXPECT_TRUE(usedIcons.insert(iconPath).second);
                    }
                }
                // Universal keystone talent nodes match their unlocked ability icons.
                WCE_EXPECT_EQ(pack.resolveTalentIconPath("talent.base.titan_fortress_key"),
                              pack.resolveAbilityIconPath("ability.talent.titan_fortress", "warrior"));
                WCE_EXPECT_EQ(pack.resolveTalentIconPath("talent.base.warlord_cleave_key"),
                              pack.resolveAbilityIconPath("ability.talent.warlord_cleave", "warrior"));
                WCE_EXPECT_EQ(pack.resolveTalentIconPath("talent.base.arcane_singularity_key"),
                              pack.resolveAbilityIconPath("ability.talent.arcane_singularity", "mage"));

                // All 13 M+ dungeon bosses: exact HD portrait (no silent hero.png fallback), 3D GLB model,
                // localized name, and all 4 signature abilities (52 total) resolve to valid, distinct-per-boss HD icons.
                const std::pair<const char*, const char*> kDungeonBosses[13] = {
                    {"unit.boss.scarlet_commander", "scarlet_commander"},
                    {"unit.wow.ragnaros",           "ragnaros"},
                    {"unit.wow.lich_king",          "lich_king"},
                    {"unit.boss.tichondrius",       "tichondrius"},
                    {"unit.wow.illidan",            "illidan"},
                    {"unit.boss.kelthuzad",         "kelthuzad"},
                    {"unit.boss.kiljaeden",         "kiljaeden"},
                    {"unit.boss.archimonde",        "archimonde"},
                    {"unit.boss.nefarian",          "nefarian"},
                    {"unit.boss.onyxia",            "onyxia"},
                    {"unit.boss.cthun",             "cthun"},
                    {"unit.boss.kaelthas",          "kaelthas"},
                    {"unit.boss.vashj",             "vashj"},
                };
                int totalBossAbilitiesChecked = 0;
                for (const auto& [bossId, portraitKey] : kDungeonBosses) {
                    const auto* bossProto = baked.getUnitById(ProtoId(bossId));
                    WCE_EXPECT_TRUE(bossProto != nullptr);
                    if (!bossProto) continue;
                    WCE_EXPECT_EQ(bossProto->modelKind, std::string(portraitKey));
                    WCE_EXPECT_TRUE(pack.findModel(portraitKey) != nullptr);
                    const std::string expectedPortrait = std::string("ui/portraits/") + portraitKey + ".png";
                    const std::string resolvedPortrait = pack.resolvePortraitPath(portraitKey);
                    WCE_EXPECT_EQ(resolvedPortrait, expectedPortrait);
                    WCE_EXPECT_TRUE(pack.getRawFile(resolvedPortrait).has_value());
                    WCE_EXPECT_TRUE(!baked.stringTable().lookup(bossProto->nameKey).empty());

                    WCE_EXPECT_EQ(bossProto->abilityList.size(), std::size_t{4});
                    std::set<std::string> bossIcons;
                    for (const auto& abId : bossProto->abilityList) {
                        ++totalBossAbilitiesChecked;
                        const auto* ab = baked.getAbilityById(ProtoId(abId));
                        WCE_EXPECT_TRUE(ab != nullptr);
                        if (ab) WCE_EXPECT_TRUE(!baked.stringTable().lookup(ab->nameKey).empty());
                        std::string iconPath = pack.resolveAbilityIconPath(abId, "");
                        WCE_EXPECT_TRUE(!iconPath.empty() && pack.getRawFile(iconPath).has_value());
                        WCE_EXPECT_TRUE(bossIcons.insert(iconPath).second);
                    }
                }
                WCE_EXPECT_EQ(totalBossAbilitiesChecked, 52);

                // All 5 Mythic+ dungeon affix icons (matching WowDungeonFinder kAffixMetas) exist and are pairwise distinct.
                std::set<std::string> affixIcons;
                for (const char* afIcon : {
                         "ui/icons/wow_skills/wow_shield_wall.png",
                         "ui/icons/wow_skills/mortal_strike.png",
                         "ui/icons/wow_skills/wow_bloodlust.png",
                         "ui/icons/class_skills/devotion_aura.png",
                         "ui/icons/wow_skills/molten_cataclysm.png"}) {
                    auto raw = pack.getRawFile(afIcon);
                    WCE_EXPECT_TRUE(raw.has_value() && !raw->empty());
                    WCE_EXPECT_TRUE(affixIcons.insert(afIcon).second);
                }
                WCE_EXPECT_EQ(affixIcons.size(), std::size_t{5});
            }
            // Standalone 3D weapon, shield & caster off-hand models are packed and loadable
            for (const char* wk : {
                     "thunderfury", "frostmourne_weapon", "ashbringer", "gorehowl_weapon",
                     "doomhammer_weapon", "starfall_bow",
                     "sulfuras_weapon", "shadowmourne_weapon", "fel_greataxe", "dragonwrath_staff",
                     "valanyr_mace", "cthun_eye_staff", "flamestrike_blade", "dreadnaught_shield",
                     "shadow_dagger", "cobra_fang_dagger", "heavy_crossbow", "halberd_polearm",
                     "arcane_wand", "offhand_tome", "offhand_orb"}) {
                const auto* mdl = pack.findModel(wk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->vertices.size() >= 500);
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Attack"));
                }
            }
            // Bespoke summon / boss / creature models + exact HD portraits & unit icons
            for (const char* mk : {"onyx_whelp", "infernal_golem", "spirit_wolf", "core_hound",
                                   "boss_warlord", "scarlet_commander"}) {
                const auto* mdl = pack.findModel(mk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->vertices.size() >= 3000);
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Idle") && mdl->clips.contains("Attack") && mdl->clips.contains("Dead"));
                }
                const std::string expectedPortrait = std::string("ui/portraits/") + mk + ".png";
                WCE_EXPECT_EQ(pack.resolvePortraitPath(mk), expectedPortrait);
                auto portraitBytes = pack.getRawFile(expectedPortrait);
                WCE_EXPECT_TRUE(portraitBytes.has_value() && !portraitBytes->empty());
                auto unitIconBytes = pack.getRawFile(std::string("ui/icons/units/") + mk + ".png");
                WCE_EXPECT_TRUE(unitIconBytes.has_value() && !unitIconBytes->empty());
            }
            // Bespoke 3D projectile models are packed and loadable
            for (const char* pk : {"proj_arrow", "proj_frost_bolt", "proj_fireball", "proj_shadow_orb", "orb"}) {
                const auto* mdl = pack.findModel(pk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->vertices.size() >= 150);
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Move"));
                }
            }
            // Bespoke dungeon monsters: 15 skinned GLBs + exact HD portraits (no silent hero.png fallback) present in pack
            for (const char* mk : {
                     "scarlet_zealot", "scarlet_arcanist", "scarlet_paladin",
                     "molten_firelord", "molten_magma_hound", "molten_core_brute",
                     "ice_frost_reaver", "ice_cult_necro", "ice_sindragosa_guard",
                     "strath_crypt_ghoul", "strath_plague_alchemist", "strath_abomination",
                     "bt_fel_guard", "bt_shadow_acolyte", "bt_demon_hunter"}) {
                const auto* mdl = pack.findModel(mk);
                WCE_EXPECT_TRUE(mdl != nullptr);
                if (mdl) {
                    WCE_EXPECT_TRUE(mdl->vertices.size() >= 15000);
                    WCE_EXPECT_TRUE(mdl->baseColorImage.valid());
                    WCE_EXPECT_TRUE(mdl->clips.contains("Idle") && mdl->clips.contains("Attack") && mdl->clips.contains("Dead"));
                }
                const std::string expectedPortrait = std::string("ui/portraits/") + mk + ".png";
                const std::string resolvedPortrait = pack.resolvePortraitPath(mk);
                WCE_EXPECT_EQ(resolvedPortrait, expectedPortrait);
                auto portraitBytes = pack.getRawFile(resolvedPortrait);
                WCE_EXPECT_TRUE(portraitBytes.has_value() && !portraitBytes->empty());
            }

            // 4b. SkinnedGlbData Skeletal Animation Cross-fade Blending Verification
            if (const auto* warrior = pack.findModel("warrior")) {
                Mat4 mIdle[SkinnedGlbData::kMaxJoints];
                Mat4 mMove[SkinnedGlbData::kMaxJoints];
                Mat4 mBlend0[SkinnedGlbData::kMaxJoints];
                Mat4 mBlend1[SkinnedGlbData::kMaxJoints];
                Mat4 mBlendHalf[SkinnedGlbData::kMaxJoints];
                warrior->evaluateSkinMatrices(AnimState::Idle, 0.25f, mIdle);
                warrior->evaluateSkinMatrices(AnimState::Move, 0.40f, mMove);
                warrior->evaluateSkinMatricesBlended(AnimState::Idle, 0.25f, AnimState::Move, 0.40f, 0.0f, mBlend0);
                warrior->evaluateSkinMatricesBlended(AnimState::Idle, 0.25f, AnimState::Move, 0.40f, 1.0f, mBlend1);
                warrior->evaluateSkinMatricesBlended(AnimState::Idle, 0.25f, AnimState::Move, 0.40f, 0.5f, mBlendHalf);

                bool anyFiniteDiff = false;
                const std::size_t jc = std::min<std::size_t>(warrior->jointNodes.size(), SkinnedGlbData::kMaxJoints);
                for (std::size_t j = 0; j < jc; ++j) {
                    for (int k = 0; k < 16; ++k) {
                        WCE_EXPECT_TRUE(std::isfinite(mBlendHalf[j].m[k]));
                        WCE_EXPECT_NEAR(mBlend0[j].m[k], mIdle[j].m[k], 1e-4f);
                        WCE_EXPECT_NEAR(mBlend1[j].m[k], mMove[j].m[k], 1e-4f);
                        if (std::fabs(mIdle[j].m[k] - mMove[j].m[k]) > 1e-2f &&
                            std::fabs(mBlendHalf[j].m[k] - mIdle[j].m[k]) > 1e-4f &&
                            std::fabs(mBlendHalf[j].m[k] - mMove[j].m[k]) > 1e-4f) {
                            anyFiniteDiff = true;
                        }
                    }
                }
                WCE_EXPECT_TRUE(anyFiniteDiff);
            }
        if (const auto* warrior = pack.findModel("warrior")) {
            Mat4 mMove[SkinnedGlbData::kMaxJoints];
            warrior->evaluateSkinMatrices(AnimState::Move, 0.40f, mMove);

            // 4c. Dedicated locomotion clips exist with expected durations & one-shot end-pose hold.
            for (const char* name : {"Jump", "Fall", "Land", "Strafe_L", "Strafe_R", "Backpedal"}) {
                WCE_EXPECT_TRUE(warrior->clips.count(name) == 1);
            }
            if (const auto land = warrior->clips.find("Land"); land != warrior->clips.end()) {
                WCE_EXPECT_TRUE(land->second.duration > 0.1f && land->second.duration < 0.5f);
            }
            WCE_EXPECT_NEAR(warrior->clipDurationFor(AnimState::Jump), 0.22f, 1e-3f);
            WCE_EXPECT_NEAR(warrior->clipDurationFor(AnimState::Backpedal), 0.92f, 1e-3f);
            WCE_EXPECT_NEAR(warrior->clipDurationFor(AnimState::Strafe_L), 0.72f, 1e-3f);

            // 4d. Split upper/lower-body evaluation:
            // - Legs (Thigh_L / Thigh_R / Shin_L / Shin_R) follow `Move` exactly, independent of upper overlay.
            // - Switching upper overlay from Attack -> Cast changes upper arm matrices while legs stay put.
            auto jointMatOf = [&](const std::string& jointName, const Mat4* mats) -> Mat4 {
                for (std::size_t j = 0; j < warrior->jointNodes.size(); ++j) {
                    const int32_t ni = warrior->jointNodes[j];
                    if (ni >= 0 && static_cast<std::size_t>(ni) < warrior->nodes.size() &&
                        warrior->nodes[static_cast<std::size_t>(ni)].name == jointName) {
                        return mats[j];
                    }
                }
                return Mat4::identity();
            };
            Mat4 mCast[SkinnedGlbData::kMaxJoints];
            warrior->evaluateSkinMatrices(AnimState::Cast, 0.35f, mCast);
            UpperLayerParams upper;
            upper.enabled = true;
            upper.anim = AnimState::Attack;
            upper.phaseSec = 0.30f;
            upper.fromAnim = AnimState::Attack;
            upper.fromPhaseSec = 0.30f;
            upper.blendAlpha = 1.0f;
            upper.weight = 1.0f;
            Mat4 mSplitAtk[SkinnedGlbData::kMaxJoints];
            warrior->evaluateSkinMatricesSplit(AnimState::Move, 0.40f, AnimState::Move, 0.40f, 1.0f,
                                               upper, mSplitAtk);
            upper.anim = AnimState::Cast;
            upper.fromAnim = AnimState::Cast;
            upper.phaseSec = 0.35f;
            upper.fromPhaseSec = 0.35f;
            Mat4 mSplitCast[SkinnedGlbData::kMaxJoints];
            warrior->evaluateSkinMatricesSplit(AnimState::Move, 0.40f, AnimState::Move, 0.40f, 1.0f,
                                               upper, mSplitCast);

            bool legsFollowMove = true;
            for (const char* legJn : {"Thigh_L", "Thigh_R", "Shin_L", "Shin_R"}) {
                Mat4 sAtkLeg = jointMatOf(legJn, mSplitAtk);
                Mat4 sCastLeg = jointMatOf(legJn, mSplitCast);
                Mat4 mvLeg = jointMatOf(legJn, mMove);
                for (int k = 0; k < 16; ++k) {
                    WCE_EXPECT_TRUE(std::isfinite(sAtkLeg.m[k]));
                    if (std::fabs(sAtkLeg.m[k] - mvLeg.m[k]) > 1e-4f) legsFollowMove = false;
                    if (std::fabs(sAtkLeg.m[k] - sCastLeg.m[k]) > 1e-4f) legsFollowMove = false;
                }
            }
            WCE_EXPECT_TRUE(legsFollowMove);

            bool armsFollowUpper = false;
            for (const char* armJn : {"Arm_L", "Arm_R", "Forearm_R"}) {
                Mat4 sArm = jointMatOf(armJn, mSplitAtk);
                Mat4 cArm = jointMatOf(armJn, mSplitCast);
                Mat4 mvArm = jointMatOf(armJn, mMove);
                float dCast = 0.0f, dMove = 0.0f;
                for (int k = 0; k < 16; ++k) {
                    dCast += std::fabs(sArm.m[k] - cArm.m[k]);
                    dMove += std::fabs(sArm.m[k] - mvArm.m[k]);
                }
                if (dCast > 0.05f && dMove > 0.05f) armsFollowUpper = true;
            }
            WCE_EXPECT_TRUE(armsFollowUpper);
        }
        }
    }

    // 5. First-Person & Third-Person Camera Switching Math Verification
    {
        RtsCamera cam;
        cam.target = {12.0f, 1.0f, 15.0f};
        cam.setMode(CameraFollowMode::ThirdPersonFollow);
        WCE_EXPECT_TRUE(cam.followMode == CameraFollowMode::ThirdPersonFollow);
        Vec3 tpEye = cam.eyePosition();
        WCE_EXPECT_TRUE((tpEye - cam.target).length() > 3.0f);

        // Toggle directly to First-Person -> eye sits at hero eye height, wide WoW FOV (~70 deg), forward vector normalized!
        cam.toggleFirstThirdPerson();
        WCE_EXPECT_TRUE(cam.followMode == CameraFollowMode::FirstPerson);
        WCE_EXPECT_TRUE(cam.fovRad >= 1.15f && cam.fovRad <= 1.30f);
        Vec3 fpEye = cam.eyePosition();
        WCE_EXPECT_NEAR(fpEye.x, 12.0f, 1e-4f);
        WCE_EXPECT_NEAR(fpEye.z, 15.0f, 1e-4f);
        WCE_EXPECT_NEAR(fpEye.y, 1.0f + cam.firstPersonEyeHeight, 1e-4f);
        WCE_EXPECT_NEAR(cam.forwardVector().length(), 1.0f, 1e-4f);

        // Scroll out in First-Person smoothly transitions back to Third-Person (~55 deg FOV)!
        cam.zoom(-1.0f);
        WCE_EXPECT_TRUE(cam.followMode == CameraFollowMode::ThirdPersonFollow);
        WCE_EXPECT_TRUE(cam.fovRad >= 0.90f && cam.fovRad <= 1.05f);
        // Scroll all the way in smoothly enters First-Person (~70 deg FOV)!
        for (int i = 0; i < 6; ++i) cam.zoom(1.0f);
        WCE_EXPECT_TRUE(cam.followMode == CameraFollowMode::FirstPerson);
        WCE_EXPECT_TRUE(cam.fovRad >= 1.15f);
        WCE_EXPECT_TRUE(cam.isDirectControlMode());

        // Camera-relative WASD basis (flatForwardXZ / flatRightXZ) must be orthonormal & match look yaw
        cam.yawRad = 0.0f;
        WCE_EXPECT_NEAR(cam.flatForwardXZ().x, 0.0f, 1e-4f);
        WCE_EXPECT_NEAR(cam.flatForwardXZ().y, -1.0f, 1e-4f);
        WCE_EXPECT_NEAR(cam.flatRightXZ().x, 1.0f, 1e-4f);
        WCE_EXPECT_NEAR(cam.flatRightXZ().y, 0.0f, 1e-4f);
        cam.orbit(1.5707963f, 0.0f);
        WCE_EXPECT_NEAR(cam.flatForwardXZ().x, -1.0f, 1e-3f);
        WCE_EXPECT_NEAR(cam.flatForwardXZ().y, 0.0f, 1e-3f);
        WCE_EXPECT_NEAR(cam.flatRightXZ().x, 0.0f, 1e-3f);
        WCE_EXPECT_NEAR(cam.flatRightXZ().y, -1.0f, 1e-3f);

        // HeroLock mode tracks moving hero smoothly; FreeRts stays stationary
        cam.setMode(CameraFollowMode::HeroLock);
        WCE_EXPECT_TRUE(!cam.isDirectControlMode());
        cam.target = {10.0f, 0.0f, 10.0f};
        for (int i = 0; i < 30; ++i) cam.updateFollowHero({20.0f, 0.0f, 25.0f}, 0.0f, 1.0f / 30.0f);
        WCE_EXPECT_TRUE(cam.target.x > 19.0f && cam.target.z > 24.0f);

        cam.setMode(CameraFollowMode::FreeRts);
        Vec3 frozen = cam.target;
        cam.updateFollowHero({35.0f, 0.0f, 35.0f}, 0.0f, 1.0f / 30.0f);
        WCE_EXPECT_NEAR(cam.target.x, frozen.x, 1e-4f);
        WCE_EXPECT_NEAR(cam.target.z, frozen.z, 1e-4f);

        // 6. Third-Person Spring-Arm Collision (terrain cliff + wall doodad + structure) & Smooth Recovery
        {
            TerrainMap ter;
            ter.resize(32, 32);
            // Raise a tall cliff wall behind z = 20 (camera looks toward -Z when yawRad == 0 -> arm extends +Z)
            for (int y = 20; y < 32; ++y) {
                for (int x = 0; x < 32; ++x) {
                    ter.setCliffAt(x, y, 4); // +5.6m cliff wall
                }
            }

            RtsCamera armCam;
            armCam.thirdPersonDistance = 10.0f;
            armCam.setMode(CameraFollowMode::ThirdPersonFollow);
            armCam.target = {16.0f, 0.0f, 16.0f};
            armCam.yawRad = 0.0f;   // arm extends toward +Z (into the cliff at z=20)
            armCam.pitchRad = 0.25f;

            // Immediate pull-in on cliff contact (zero frames of clipping!)
            armCam.resolveSpringArmCollision(ter, nullptr, 1.0f / 60.0f);
            WCE_EXPECT_TRUE(armCam.distance < 4.5f);
            WCE_EXPECT_TRUE(armCam.distance >= armCam.springArmMinDistance - 1e-3f);
            const Vec3 clippedEye = armCam.eyePosition();
            WCE_EXPECT_TRUE(clippedEye.y >= ter.sampleHeight(clippedEye.x, clippedEye.z) + armCam.springArmPadding * 0.5f);

            // Turn camera around to face open space (-Z arm) -> smoothly recovers back toward thirdPersonDistance
            armCam.yawRad = 3.14159265f;
            const float distRightAfterTurn = armCam.distance;
            armCam.resolveSpringArmCollision(ter, nullptr, 1.0f / 60.0f);
            WCE_EXPECT_TRUE(armCam.distance > distRightAfterTurn && armCam.distance < armCam.thirdPersonDistance);
            for (int i = 0; i < 60; ++i) armCam.resolveSpringArmCollision(ter, nullptr, 1.0f / 60.0f);
            WCE_EXPECT_NEAR(armCam.distance, armCam.thirdPersonDistance, 0.15f);

            // Solid wall doodad & structure cylinder occlusion along the spring arm
            DoodadPlacement wall;
            wall.kind = "ruins_wall";
            wall.x = 16.0f;
            wall.y = 12.0f; // 4m behind hero when yawRad = pi (arm extends toward -Z)
            wall.scale = 1.2f;
            wall.blocksPath = true;
            wall.collisionRadius = 0.9f;
            ter.doodads().push_back(wall);
            armCam.resolveSpringArmCollision(ter, nullptr, 1.0f / 60.0f);
            WCE_EXPECT_TRUE(armCam.distance < 3.6f);

            // Live structure in RenderSnapshot closer than the wall pulls arm in further
            RenderSnapshot snap;
            UnitSnapshot tower;
            tower.isStructure = true;
            tower.pos = {16.0f, 13.5f}; // 2.5m behind hero
            tower.height = 0.0f;
            tower.radius = 0.9f;
            tower.scale = 1.0f;
            snap.units.push_back(tower);
            armCam.resolveSpringArmCollision(ter, &snap, 1.0f / 60.0f);
            WCE_EXPECT_TRUE(armCam.distance < 2.2f);
        }

        // 7. Third-Person Smart-Pivot Auto-Recenter While Moving (and Respects Active User Orbit)
        {
            RtsCamera pivotCam;
            pivotCam.setMode(CameraFollowMode::ThirdPersonFollow);
            pivotCam.target = {16.0f, 0.0f, 16.0f};
            // Hero faces +Z (heroFacing = 0 -> desired camera yaw behind hero is +pi / -pi)
            pivotCam.yawRad = 0.0f; // camera currently in front of hero (180 deg off)
            pivotCam.freeOrbitActive = true;

            // Standing still: camera stays where player orbited it
            for (int i = 0; i < 20; ++i) {
                pivotCam.updateFollowHero({16.0f, 0.0f, 16.0f}, 0.0f, 1.0f / 60.0f, false, false);
            }
            WCE_EXPECT_NEAR(pivotCam.yawRad, 0.0f, 1e-3f);
            WCE_EXPECT_TRUE(pivotCam.freeOrbitActive);

            // Moving while user is actively holding LMB orbit: must NOT fight the user
            for (int i = 0; i < 20; ++i) {
                pivotCam.updateFollowHero({16.0f, 0.0f, 16.0f + i * 0.08f}, 0.0f, 1.0f / 60.0f, true, true);
            }
            WCE_EXPECT_NEAR(pivotCam.yawRad, 0.0f, 1e-3f);

            // Moving after releasing LMB: smoothly swings behind hero's back and clears freeOrbitActive
            for (int i = 0; i < 90; ++i) {
                pivotCam.updateFollowHero({16.0f, 0.0f, 18.0f + i * 0.08f}, 0.0f, 1.0f / 60.0f, true, false);
            }
            const float alignedFwdZ = pivotCam.flatForwardXZ().y; // hero faces +Z -> flatForwardXZ = (0, +1)
            WCE_EXPECT_NEAR(alignedFwdZ, 1.0f, 0.03f);
            WCE_EXPECT_TRUE(!pivotCam.freeOrbitActive);
        }

        // 8. Lightweight Combat Camera Shake: non-zero offset, target invariance, smooth decay & toggle
        {
            RtsCamera shakeCam;
            shakeCam.setMode(CameraFollowMode::ThirdPersonFollow);
            shakeCam.target = {10.0f, 1.0f, 12.0f};
            shakeCam.yawRad = 0.5f;
            WCE_EXPECT_NEAR(shakeCam.currentShakeOffset().length(), 0.0f, 1e-5f);

            shakeCam.addShake(0.6f);
            shakeCam.updateShake(0.03f);
            const Vec3 off = shakeCam.currentShakeOffset();
            WCE_EXPECT_TRUE(off.length() > 1e-4f && off.length() <= shakeCam.shakeAmplitude * 2.0f);
            // Shake must never drift logical target or yaw
            WCE_EXPECT_NEAR(shakeCam.target.x, 10.0f, 1e-5f);
            WCE_EXPECT_NEAR(shakeCam.yawRad, 0.5f, 1e-5f);

            // Decays cleanly to exact zero after ~0.6s
            for (int i = 0; i < 40; ++i) shakeCam.updateShake(1.0f / 60.0f);
            WCE_EXPECT_NEAR(shakeCam.shakeTrauma, 0.0f, 1e-5f);
            WCE_EXPECT_NEAR(shakeCam.currentShakeOffset().length(), 0.0f, 1e-5f);

            // Respects enableCameraShake = false
            shakeCam.enableCameraShake = false;
            shakeCam.addShake(0.8f);
            shakeCam.updateShake(0.02f);
            WCE_EXPECT_NEAR(shakeCam.currentShakeOffset().length(), 0.0f, 1e-5f);

            // FirstPerson shake adds subtle angular recoil in viewMatrix without mutating yaw/pitch
            RtsCamera fpCam;
            fpCam.setMode(CameraFollowMode::FirstPerson);
            fpCam.target = {10.0f, 1.0f, 12.0f};
            fpCam.yawRad = 0.4f;
            fpCam.pitchRad = 0.05f;
            const Mat4 baseFpView = fpCam.viewMatrix();
            fpCam.addShake(0.75f);
            fpCam.updateShake(0.03f);
            const Mat4 shakenFpView = fpCam.viewMatrix();
            float rotDiff = 0.0f;
            for (int r = 0; r < 3; ++r) {
                for (int c = 0; c < 3; ++c) {
                    rotDiff += std::fabs(shakenFpView.m[c * 4 + r] - baseFpView.m[c * 4 + r]);
                }
            }
            WCE_EXPECT_TRUE(rotDiff > 1e-4f);
            WCE_EXPECT_NEAR(fpCam.yawRad, 0.4f, 1e-5f);
            WCE_EXPECT_NEAR(fpCam.pitchRad, 0.05f, 1e-5f);
        }

        // 9. Melee Crit / Heavy Impact Spark VFX Lifecycle & isMeleeSpark Tag Verification
        {
            SpellVfxSystem vfx;
            vfx.spawn("melee_crit_spark", {8.0f, 1.0f, 8.0f}, DamageSchool::Physical, 1.55f);
            WCE_EXPECT_EQ(vfx.rings().size(), static_cast<std::size_t>(1));
            WCE_EXPECT_EQ(vfx.particles().size(), static_cast<std::size_t>(18));
            vfx.spawn("melee_heavy_spark", {9.0f, 1.0f, 8.0f}, DamageSchool::Physical, 1.25f);
            WCE_EXPECT_EQ(vfx.rings().size(), static_cast<std::size_t>(2));
            WCE_EXPECT_EQ(vfx.particles().size(), static_cast<std::size_t>(30));
            for (const auto& p : vfx.particles()) {
                WCE_EXPECT_TRUE(p.isMeleeSpark);
            }
            vfx.spawn("fire_storm", {12.0f, 1.0f, 8.0f}, DamageSchool::Fire, 3.0f);
            WCE_EXPECT_TRUE(vfx.particles().size() > 30u);
            WCE_EXPECT_TRUE(!vfx.particles().back().isMeleeSpark);
            for (int i = 0; i < 60; ++i) vfx.update(0.02f); // 1.2s > max particle lifetime
            WCE_EXPECT_TRUE(vfx.rings().empty());
            WCE_EXPECT_TRUE(vfx.particles().empty());
        }

        // 10. Weapon Swing Arc (Slash Trail) & Visual-Only Per-Unit Hit-Stop Verification
        {
            SpellVfxSystem vfx;
            vfx.spawnSlashArc({4.0f, 1.0f, 5.0f}, 0.5f, 2.0f, {1.0f, 0.90f, 0.42f, 1.0f}, true, false);
            WCE_EXPECT_EQ(vfx.slashArcs().size(), static_cast<std::size_t>(2)); // outer + hot-white inner core
            const float firstDir = vfx.slashArcs()[0].sweepDir;
            vfx.spawnSlashArc({4.0f, 1.0f, 5.0f}, 0.5f, 2.0f, {0.88f, 0.94f, 1.0f, 0.78f}, false, false);
            WCE_EXPECT_EQ(vfx.slashArcs().size(), static_cast<std::size_t>(3));
            WCE_EXPECT_TRUE(vfx.slashArcs()[2].sweepDir == -firstDir); // alternates left/right diagonal slash
            for (int i = 0; i < 20; ++i) vfx.update(0.02f); // 0.40s > 0.24s max arc lifetime
            WCE_EXPECT_TRUE(vfx.slashArcs().empty());

            // SceneRenderer visual-only Hit-Stop triggers on crit/heavy AttackSwing and decays cleanly to 0
            SceneRenderer sr;
            const EntityHandle attacker{101u, 1u};
            const EntityHandle victim{202u, 1u};
            VisualEvent normalSwing;
            normalSwing.kind = VisualEventKind::AttackSwing;
            normalSwing.pos = {4.0f, 5.0f};
            normalSwing.height = 1.0f;
            normalSwing.radius = 1.8f;
            normalSwing.sourceUnit = attacker;
            normalSwing.targetUnit = victim;
            sr.consumeVisualEvents({normalSwing}, 0.016f);
            WCE_EXPECT_TRUE(!sr.isUnitInHitStop(attacker));
            WCE_EXPECT_TRUE(!sr.isUnitInHitStop(victim));
            WCE_EXPECT_EQ(sr.spellVfx().slashArcs().size(), static_cast<std::size_t>(1));

            VisualEvent critSwing = normalSwing;
            critSwing.isCrit = true;
            sr.consumeVisualEvents({critSwing}, 0.016f);
            WCE_EXPECT_TRUE(sr.isUnitInHitStop(attacker));
            WCE_EXPECT_TRUE(sr.isUnitInHitStop(victim));
            WCE_EXPECT_TRUE(sr.unitHitStopRemainSec(attacker) >= 0.045f);
            WCE_EXPECT_TRUE(sr.unitHitStopRemainSec(victim) >= 0.050f);
            WCE_EXPECT_EQ(sr.spellVfx().slashArcs().size(), static_cast<std::size_t>(3)); // 1 normal + 2 crit layers

            for (int i = 0; i < 6; ++i) sr.consumeVisualEvents({}, 0.016f); // 96ms > 85ms max hit-stop
            WCE_EXPECT_TRUE(!sr.isUnitInHitStop(attacker));
            WCE_EXPECT_TRUE(!sr.isUnitInHitStop(victim));
            WCE_EXPECT_NEAR(sr.unitHitStopRemainSec(victim), 0.0f, 1e-5f);

            // 10b. Melee Skill Styles: slash_cross (X-slash + heavy dual Hit-stop), slash_spin (360 twin + victim-only Hit-stop), whiff (no Hit-stop)
            SpellVfxSystem skillVfx;
            skillVfx.spawnSlashArc({4.0f, 1.0f, 5.0f}, 0.4f, 2.2f, {1.0f, 0.30f, 0.22f, 1.0f}, true, true, "slash_cross");
            WCE_EXPECT_EQ(skillVfx.slashArcs().size(), static_cast<std::size_t>(3)); // 2 crossed + 1 crit core
            WCE_EXPECT_TRUE(skillVfx.slashArcs()[0].tiltZ * skillVfx.slashArcs()[1].tiltZ < 0.0f);
            skillVfx.clear();
            skillVfx.spawnSlashArc({4.0f, 1.0f, 5.0f}, 0.2f, 3.0f, {1.0f, 0.88f, 0.34f, 0.98f}, false, true, "slash_spin");
            WCE_EXPECT_EQ(skillVfx.slashArcs().size(), static_cast<std::size_t>(2)); // 180-deg opposing twin crescents
            WCE_EXPECT_NEAR(std::fabs(skillVfx.slashArcs()[1].yaw - skillVfx.slashArcs()[0].yaw), kPi, 1e-4f);
            for (int i = 0; i < 20; ++i) skillVfx.update(0.02f);
            WCE_EXPECT_TRUE(skillVfx.slashArcs().empty());

            // Differentiated Hit-Stop: slash_spin never freezes caster; slash_cross freezes both; whiff freezes neither
            SceneRenderer srSkill;
            const EntityHandle spinner{301u, 1u};
            const EntityHandle spinTarget{302u, 1u};
            VisualEvent spinEv;
            spinEv.kind = VisualEventKind::AttackSwing;
            spinEv.pos = {5.0f, 5.0f};
            spinEv.height = 1.0f;
            spinEv.textOrFx = "slash_spin";
            spinEv.radius = 2.6f;
            spinEv.sourceUnit = spinner;
            spinEv.targetUnit = spinTarget;
            spinEv.isHeavy = true;
            srSkill.consumeVisualEvents({spinEv}, 0.016f);
            WCE_EXPECT_TRUE(!srSkill.isUnitInHitStop(spinner));
            WCE_EXPECT_TRUE(srSkill.isUnitInHitStop(spinTarget));
            WCE_EXPECT_EQ(srSkill.spellVfx().slashArcs().size(), static_cast<std::size_t>(2));

            // Whiffing a heavy strike in thin air spawns arc with zero Hit-stop
            const EntityHandle whiffer{303u, 1u};
            VisualEvent whiffEv = spinEv;
            whiffEv.textOrFx = "slash_cross";
            whiffEv.sourceUnit = whiffer;
            whiffEv.targetUnit = kInvalidEntity;
            whiffEv.isCrit = true;
            srSkill.consumeVisualEvents({whiffEv}, 0.016f);
            WCE_EXPECT_TRUE(!srSkill.isUnitInHitStop(whiffer));

            // Connected slash_cross freezes both attacker & victim strongly
            const EntityHandle execHero{304u, 1u};
            const EntityHandle execVictim{305u, 1u};
            VisualEvent crossEv = whiffEv;
            crossEv.sourceUnit = execHero;
            crossEv.targetUnit = execVictim;
            srSkill.consumeVisualEvents({crossEv}, 0.016f);
            WCE_EXPECT_TRUE(srSkill.unitHitStopRemainSec(execHero) >= 0.078f);
            WCE_EXPECT_TRUE(srSkill.unitHitStopRemainSec(execVictim) >= 0.088f);
        }

        // 5. Dynamic 3D weapon extraction, body stripping, weapon-type model mapping & WoW sheathing sockets
        {
            const auto hdWmap = std::filesystem::path(WCE_SOURCE_DIR) / "assets" / "wce_hd_art.wmap";
            if (std::filesystem::exists(hdWmap)) {
                HdArtPack pack;
                WCE_EXPECT_TRUE(pack.loadFromWmap(hdWmap, false));

                // All 9 hero class GLBs + hero.glb must have weapon-stripped bodyIndices and valid socket joints
                for (const char* cls : {"warrior", "paladin", "rogue", "mage", "priest", "warlock", "druid", "shaman", "hunter", "hero"}) {
                    const auto* mdl = pack.findModel(cls);
                    WCE_EXPECT_TRUE(mdl != nullptr);
                    if (!mdl) continue;
                    WCE_EXPECT_TRUE(!mdl->bodyIndices.empty());
                    WCE_EXPECT_TRUE(mdl->bodyIndices.size() < mdl->indices.size());
                    WCE_EXPECT_TRUE(mdl->nodeHips >= 0 && mdl->nodeChest >= 0 && mdl->nodeHandR >= 0 && mdl->nodeHandL >= 0);

                    Mat4 mats[SkinnedGlbData::kMaxJoints];
                    SkeletonSocketCache socks;
                    mdl->evaluateSkinMatrices(AnimState::Idle, 0.25f, mats, &socks);
                    WCE_EXPECT_TRUE(socks.valid);
                    WCE_EXPECT_TRUE(socks.chest.m[13] > socks.hips.m[13]); // Chest sits above Hips (+Y up)
                }

                // All 12 extracted PBR class weapons/shields must be available with valid geometry & shared texture source
                for (const char* wk : {"wep_warrior_axe", "wep_paladin_sword", "wep_paladin_shield",
                                       "wep_rogue_glaive_r", "wep_rogue_glaive_l", "wep_mage_staff",
                                       "wep_priest_staff", "wep_warlock_staff", "wep_druid_staff",
                                       "wep_shaman_mace", "wep_shaman_shield", "wep_hunter_bow"}) {
                    const auto* wm = pack.findExtractedWeapon(wk);
                    WCE_EXPECT_TRUE(wm != nullptr);
                    if (wm) {
                        WCE_EXPECT_TRUE(!wm->vertices.empty() && !wm->indices.empty());
                        WCE_EXPECT_TRUE(!wm->sharedTextureModelId.empty());
                    }
                }

                // Weapon type switching resolves distinct 3D models & WoW sheath slots
                WeaponAttachmentDescriptor axe2h, sword2h, axe1h, sword1h, off1h, shield, staff, bow;
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.class.gorehowl", WeaponType::Axe2H, WeaponHandedness::TwoHand, false, axe2h));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.frostmourne_mythic", WeaponType::Sword2H, WeaponHandedness::TwoHand, false, sword2h));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.nonset.axe1_t2", WeaponType::Axe1H, WeaponHandedness::OneHand, false, axe1h));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.base.sword_1h", WeaponType::Sword1H, WeaponHandedness::OneHand, false, sword1h));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.base.sword_1h", WeaponType::Sword1H, WeaponHandedness::OneHand, true, off1h));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.base.shield_off", WeaponType::None, WeaponHandedness::OffHandShield, true, shield));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.class.mage_staff", WeaponType::Staff, WeaponHandedness::TwoHand, false, staff));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.class.rhokdelar", WeaponType::Bow, WeaponHandedness::TwoHand, false, bow));

                // Distinct bespoke models for newly added legendary weapons, daggers, crossbows, polearms, wands, shield & off-hand focus
                WeaponAttachmentDescriptor sulfuras, shadowmourne, dragonwrath, valanyr, dnShield, dagger, crossbow, polearm, wand, tome, orb;
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.sulfuras", WeaponType::Mace2H, WeaponHandedness::TwoHand, false, sulfuras));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.shadowmourne", WeaponType::Axe2H, WeaponHandedness::TwoHand, false, shadowmourne));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.dragonwrath", WeaponType::Staff, WeaponHandedness::TwoHand, false, dragonwrath));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.valanyr", WeaponType::Mace1H, WeaponHandedness::OneHand, false, valanyr));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.wow.dn_shield", WeaponType::None, WeaponHandedness::OffHandShield, true, dnShield));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.equip.shadow_dagger", WeaponType::Dagger, WeaponHandedness::OneHand, false, dagger));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.nonset.bow_t4", WeaponType::Crossbow, WeaponHandedness::TwoHand, false, crossbow));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.custom.halberd", WeaponType::Polearm, WeaponHandedness::TwoHand, false, polearm));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.custom.wand", WeaponType::Wand, WeaponHandedness::OneHand, false, wand));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.nonset.focus_t5", WeaponType::None, WeaponHandedness::None, true, tome));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveWeaponAttachment("item.nonset.focus_t6", WeaponType::None, WeaponHandedness::None, true, orb));
                WCE_EXPECT_EQ(sulfuras.modelKey, std::string("sulfuras_weapon"));
                WCE_EXPECT_EQ(shadowmourne.modelKey, std::string("shadowmourne_weapon"));
                WCE_EXPECT_EQ(dragonwrath.modelKey, std::string("dragonwrath_staff"));
                WCE_EXPECT_EQ(valanyr.modelKey, std::string("valanyr_mace"));
                WCE_EXPECT_EQ(dnShield.modelKey, std::string("dreadnaught_shield"));
                WCE_EXPECT_EQ(dagger.modelKey, std::string("shadow_dagger"));
                WCE_EXPECT_EQ(crossbow.modelKey, std::string("heavy_crossbow"));
                WCE_EXPECT_EQ(polearm.modelKey, std::string("halberd_polearm"));
                WCE_EXPECT_EQ(wand.modelKey, std::string("arcane_wand"));
                WCE_EXPECT_EQ(tome.modelKey, std::string("offhand_tome"));
                WCE_EXPECT_EQ(orb.modelKey, std::string("offhand_orb"));
                WCE_EXPECT_TRUE(tome.heldInLeftHand && orb.heldInLeftHand);

                // Distinct 3D meshes for axe vs sword vs staff vs bow vs shield
                WCE_EXPECT_TRUE(axe2h.modelKey != sword2h.modelKey);
                WCE_EXPECT_TRUE(axe1h.modelKey != sword1h.modelKey);
                WCE_EXPECT_TRUE(staff.modelKey != sword2h.modelKey);
                WCE_EXPECT_TRUE(bow.modelKey != staff.modelKey);
                WCE_EXPECT_TRUE(shield.isShield);

                // WoW sheath slot verification: 2H/staff/bow/shield on back, 1H main/off on left/right hips
                WCE_EXPECT_TRUE(axe2h.sheathSlot == WeaponSheathSlot::BackDiagonalHeadUp);
                WCE_EXPECT_TRUE(sword2h.sheathSlot == WeaponSheathSlot::BackDiagonalBladeDown);
                WCE_EXPECT_TRUE(staff.sheathSlot == WeaponSheathSlot::BackDiagonalHeadUp);
                WCE_EXPECT_TRUE(bow.sheathSlot == WeaponSheathSlot::BackBow);
                WCE_EXPECT_TRUE(shield.sheathSlot == WeaponSheathSlot::BackShield);
                WCE_EXPECT_TRUE(axe1h.sheathSlot == WeaponSheathSlot::HipLeft);
                WCE_EXPECT_TRUE(sword1h.sheathSlot == WeaponSheathSlot::HipLeft);
                WCE_EXPECT_TRUE(off1h.sheathSlot == WeaponSheathSlot::HipRight);

                // Socket transform verification (in-hand vs back vs left/right hip)
                SkeletonSocketCache socks;
                socks.valid = true;
                socks.hips  = Mat4::translate({0.0f, 1.00f, 0.0f});
                socks.chest = Mat4::translate({0.0f, 1.41f, 0.0f});
                socks.handR = Mat4::translate({+0.39f, 0.98f, 0.25f});
                socks.handL = Mat4::translate({-0.39f, 0.98f, 0.25f});
                const Mat4 root = Mat4::identity();

                // Combat/unsheathed: main-hand sits at Hand_R (+X), off-hand sits at Hand_L (-X)
                const Mat4 mhHandM = SceneRenderer::ComputeWeaponWorldMatrix(root, socks, sword1h, true);
                const Mat4 ohHandM = SceneRenderer::ComputeWeaponWorldMatrix(root, socks, off1h, true);
                WCE_EXPECT_NEAR(mhHandM.m[12], +0.39f, 1e-3f);
                WCE_EXPECT_NEAR(ohHandM.m[12], -0.39f, 1e-3f);

                // Sheathed: 2H weapon sits behind Chest (-Z); 1H main/off sit symmetrically on Left (-X) & Right (+X) hips
                const Mat4 twoHBackM = SceneRenderer::ComputeWeaponWorldMatrix(root, socks, axe2h, false);
                const Mat4 hipLeftM  = SceneRenderer::ComputeWeaponWorldMatrix(root, socks, sword1h, false);
                const Mat4 hipRightM = SceneRenderer::ComputeWeaponWorldMatrix(root, socks, off1h, false);
                WCE_EXPECT_TRUE(twoHBackM.m[14] < -0.15f); // behind torso (-Z)
                WCE_EXPECT_TRUE(hipLeftM.m[12] < -0.20f);  // left hip (-X)
                WCE_EXPECT_TRUE(hipRightM.m[12] > +0.20f); // right hip (+X)
                WCE_EXPECT_NEAR(hipLeftM.m[12], -hipRightM.m[12], 1e-3f);

                // Ground-contact foot clamping: crouching / landing poses (Jump t=0, Land t=0..0.15) must never
                // sink Foot_L/Foot_R/Toe_L/Toe_R below their bind-pose ground plane on HD bipeds or fallback rigs.
                if (const auto* wmdl = pack.findModel("warrior")) {
                    WCE_EXPECT_TRUE(wmdl->nodeFootL >= 0 && wmdl->nodeFootR >= 0);
                    auto checkNoSink = [&](AnimState st, float sec) {
                        Mat4 m[SkinnedGlbData::kMaxJoints];
                        SkeletonSocketCache sc;
                        wmdl->evaluateSkinMatrices(st, sec, m, &sc);
                        WCE_EXPECT_TRUE(sc.valid);
                        for (const char* jn : {"Foot_L", "Foot_R", "Toe_L", "Toe_R"}) {
                            auto jit = wmdl->jointIndexByName.find(jn);
                            if (jit == wmdl->jointIndexByName.end()) continue;
                            const float y = sc.jointWorld[static_cast<std::size_t>(jit->second)].m[13];
                            const float restY = (std::string_view(jn) == "Foot_L") ? wmdl->restFootLY
                                              : (std::string_view(jn) == "Foot_R") ? wmdl->restFootRY
                                              : (std::string_view(jn) == "Toe_L")  ? wmdl->restToeLY
                                                                                   : wmdl->restToeRY;
                            WCE_EXPECT_TRUE(y >= restY - 1e-3f);
                        }
                    };
                    checkNoSink(AnimState::Land, 0.0f);
                    checkNoSink(AnimState::Land, 0.08f);
                    checkNoSink(AnimState::Jump, 0.0f);
                }
                {
                    const auto& rig = SkeletonSystem::HumanoidRig(true);
                    for (AnimState st : {AnimState::Land, AnimState::Jump}) {
                        const auto sk = SkeletonSystem::EvaluateHumanoid(Mat4::identity(), st, st == AnimState::Land ? 0.35f : 0.0f, true);
                        for (int shinIdx : {kBoneShinL, kBoneShinR}) {
                            const auto& sb = rig[shinIdx];
                            const Mat4& jm = sk.jointWorld[shinIdx];
                            const float footY = jm.m[5] * (sb.meshOffset.y - sb.meshHalfExt.y) + jm.m[9] * sb.meshOffset.z + jm.m[13];
                            WCE_EXPECT_TRUE(footY >= -1e-3f);
                        }
                    }
                }

                // 6. Full Plan A+B Modular 3D Armor (45 GLBs: base + Head/Shoulder/Chest/Legs/Hands/Feet)
                WCE_EXPECT_TRUE(pack.armorModels().size() >= 45);
                const auto* baseBody = pack.findArmorModel("base_humanoid");
                WCE_EXPECT_TRUE(baseBody != nullptr && baseBody->vertices.size() > 1000 && baseBody->baseColorImage.valid());
                for (const char* ak : {
                         "armor_head_plate_horned", "armor_head_plate_crusader", "armor_head_plate_crown",
                         "armor_head_mail_wolf", "armor_head_mail_dragon", "armor_head_mail_viking",
                         "armor_head_leather_hood", "armor_head_leather_antler", "armor_head_leather_bandana",
                         "armor_head_cloth_wizard", "armor_head_cloth_halo", "armor_head_cloth_demon",
                         "armor_shoulder_plate_spiked", "armor_shoulder_plate_winged", "armor_shoulder_plate_skull",
                         "armor_shoulder_mail_totem", "armor_shoulder_mail_dragon",
                         "armor_shoulder_leather_blades", "armor_shoulder_leather_nature",
                         "armor_shoulder_cloth_arcane", "armor_shoulder_cloth_angel", "armor_shoulder_cloth_demon",
                         "armor_chest_plate_might", "armor_chest_plate_crusader",
                         "armor_chest_mail_shaman", "armor_chest_mail_hunter",
                         "armor_chest_leather_rogue", "armor_chest_leather_druid",
                         "armor_chest_cloth_mage", "armor_chest_cloth_warlock",
                         "armor_legs_plate_heavy", "armor_legs_plate_crusader", "armor_legs_mail_kilt",
                         "armor_legs_leather_agile", "armor_legs_cloth_robe", "armor_legs_cloth_warlock",
                         "armor_hands_plate", "armor_hands_mail", "armor_hands_leather", "armor_hands_cloth",
                         "armor_feet_plate", "armor_feet_mail", "armor_feet_leather", "armor_feet_cloth"}) {
                    const auto* am = pack.findArmorModel(ak);
                    WCE_EXPECT_TRUE(am != nullptr);
                    if (am) {
                        WCE_EXPECT_TRUE(!am->vertices.empty() && !am->indices.empty() && am->baseColorImage.valid());
                        WCE_EXPECT_TRUE(am->jointNodes.size() >= 20);
                    }
                }

                // Retargeting check: warrior live pose drives modular chest/head/shoulder skin matrices cleanly
                if (const auto* warMdl = pack.findModel("warrior"); warMdl && baseBody) {
                    Mat4 warMats[SkinnedGlbData::kMaxJoints];
                    SkeletonSocketCache warPose;
                    warMdl->evaluateSkinMatrices(AnimState::Attack, 0.30f, warMats, &warPose);
                    WCE_EXPECT_TRUE(warPose.valid && warPose.jointCount >= 20 && warPose.sourceModel == warMdl);
                    Mat4 armorMats[SkinnedGlbData::kMaxJoints];
                    baseBody->computeRetargetedSkinMatrices(warPose, armorMats);
                    WCE_EXPECT_TRUE(std::isfinite(armorMats[0].m[0]) && std::isfinite(armorMats[5].m[13]));
                }

                // Armor resolution check across sets & slots
                ArmorSlotVisual vMight{true, "item.class.might_helm", "set.class.might", ArmorClass::Plate, ItemRarity::Epic, 60};
                ArmorSlotVisual vJudge{true, "item.wow.judgement_helm", "set.wow.judgement", ArmorClass::Plate, ItemRarity::Legendary, 70};
                ArmorSlotVisual vDread{true, "item.wow.dreadnaught_helm", "set.wow.dreadnaught", ArmorClass::Plate, ItemRarity::Mythic, 80};
                ArmorSlotVisual vMage{true, "item.class.mage_hat", "set.class.archmage", ArmorClass::Cloth, ItemRarity::Epic, 60};
                ArmorSlotVisual vEmpty{};
                ArmorAttachmentDescriptor dMight, dJudge, dDread, dMage, dEmpty;
                WCE_EXPECT_TRUE(SceneRenderer::ResolveArmorAttachment(EquipSlot::Head, vMight, dMight));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveArmorAttachment(EquipSlot::Head, vJudge, dJudge));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveArmorAttachment(EquipSlot::Head, vDread, dDread));
                WCE_EXPECT_TRUE(SceneRenderer::ResolveArmorAttachment(EquipSlot::Head, vMage, dMage));
                WCE_EXPECT_TRUE(!SceneRenderer::ResolveArmorAttachment(EquipSlot::Head, vEmpty, dEmpty));
                WCE_EXPECT_TRUE(dMight.modelKey != dJudge.modelKey);
                WCE_EXPECT_TRUE(dJudge.modelKey != dDread.modelKey);
                WCE_EXPECT_TRUE(dMage.modelKey == "armor_head_cloth_wizard");
            }
        }
    }

    // 1c. ComputeSpatialGains pure spatial panning / attenuation helper & looping emitters.
    {
        float nearL = 0.0f, nearR = 0.0f, farL = 0.0f, farR = 0.0f;
        AudioEngine::ComputeSpatialGains({0.0f, 0.0f, 4.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, nearL, nearR);
        AudioEngine::ComputeSpatialGains({0.0f, 0.0f, 15.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, farL, farR);
        WCE_EXPECT_TRUE(nearL > 0.0f && nearR > 0.0f);
        WCE_EXPECT_NEAR(nearL, nearR, 1e-4f);
        WCE_EXPECT_TRUE(nearL > farL && nearR > farR);

        float leftL = 0.0f, leftR = 0.0f, rightL = 0.0f, rightR = 0.0f;
        AudioEngine::ComputeSpatialGains({-6.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, leftL, leftR);
        AudioEngine::ComputeSpatialGains({6.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, rightL, rightR);
        WCE_EXPECT_TRUE(leftL > leftR);
        WCE_EXPECT_TRUE(rightR > rightL);

        float outL = -1.0f, outR = -1.0f;
        AudioEngine::ComputeSpatialGains({0.0f, 0.0f, 25.0f}, {0.0f, 0.0f, 0.0f}, {1.0f, 0.0f, 0.0f}, 20.0f, 1.0f, outL, outR);
        WCE_EXPECT_NEAR(outL, 0.0f, 1e-6f);
        WCE_EXPECT_NEAR(outR, 0.0f, 1e-6f);

        AudioEngine audio;
        WCE_EXPECT_TRUE(audio.initialize(false));
        audio.setLoopingEmitter("test1", "sfx.spell", 0.8f, 0.2f, 1.0f);
        std::vector<float> loopBuf(2048 * 2, 0.0f);
        audio.mixFrames(loopBuf.data(), 2048);
        double loopEnergyL = 0.0, loopEnergyR = 0.0;
        for (std::size_t i = 0; i < 2048; ++i) {
            loopEnergyL += std::abs(loopBuf[i * 2]);
            loopEnergyR += std::abs(loopBuf[i * 2 + 1]);
        }
        WCE_EXPECT_TRUE(loopEnergyL > 0.5);
        WCE_EXPECT_TRUE(loopEnergyL > loopEnergyR);

        // Upsert with a missing clip must not crash or produce samples until the clip becomes available.
        audio.setLoopingEmitter("test_missing", "clip.not_loaded", 0.5f, 0.5f, 1.0f);
        audio.mixFrames(loopBuf.data(), 2048);
        audio.removeLoopingEmitter("test1");
        audio.removeLoopingEmitter("test_missing");
        std::vector<float> silentBuf(1024 * 2, 1.0f);
        audio.mixFrames(silentBuf.data(), 1024);
        double silentEnergy = 0.0;
        for (float s : silentBuf) silentEnergy += std::abs(s);
        WCE_EXPECT_NEAR(static_cast<float>(silentEnergy), 0.0f, 1e-5f);

        audio.setLoopingEmitter("test_clear", "sfx.spell", 0.7f, 0.7f, 1.0f);
        audio.clearLoopingEmitters();
        audio.mixFrames(silentBuf.data(), 1024);
        silentEnergy = 0.0;
        for (float s : silentBuf) silentEnergy += std::abs(s);
        WCE_EXPECT_NEAR(static_cast<float>(silentEnergy), 0.0f, 1e-5f);
        audio.shutdown();
    }

    std::cout << "test_audio_and_assets finished with " << wce::test::gFailures << " failures.\n";
    return wce::test::gFailures == 0 ? 0 : 1;
}
