#include "AssetPacker/MapPacker.hpp"
#include "CoreBase/Logger.hpp"
#include "CoreBase/Sha256.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <set>
#include <sstream>

namespace wce {

using json = nlohmann::json;

// Defined in Campaign.cpp; shared so PackToWmap embeds the exact same JSON as SaveCampaignJson.
std::string BuildCampaignJsonText(const CampaignDef& campaign);

namespace {

bool WriteTextFile(const std::filesystem::path& p, std::string_view text) {
    if (p.has_parent_path()) {
        std::error_code ec;
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary);
    if (!ofs) return false;
    ofs.write(text.data(), static_cast<std::streamsize>(text.size()));
    return ofs.good();
}

std::string ReadTextFile(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return {};
    const auto sz = ifs.tellg();
    if (sz <= 0) return {};
    ifs.seekg(0, std::ios::beg);
    std::string out(static_cast<std::size_t>(sz), '\0');
    if (!ifs.read(out.data(), sz)) return {};
    return out;
}

bool ReadBinaryFile(const std::filesystem::path& p, std::vector<uint8_t>& out) {
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) return false;
    const auto sz = ifs.tellg();
    if (sz < 0) return false;
    ifs.seekg(0, std::ios::beg);
    out.resize(static_cast<std::size_t>(sz));
    return sz == 0 || static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
}

// Small offline minimap preview packed into the .wmap. The runtime still generates the
// interactive fog-of-war minimap; this image is for map lists / loading / external tools.
std::vector<uint8_t> BuildMinimapRgba(const TerrainMap& terrain, int32_t size) {
    if (size <= 0 || terrain.width() <= 0 || terrain.height() <= 0) return {};
    const auto& pathing = terrain.pathing();
    const auto& blight = terrain.blight();
    std::vector<uint8_t> out(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4u, 255u);
    const float grassR = 0.24f, grassG = 0.48f, grassB = 0.18f;
    const float dirtR = 0.46f, dirtG = 0.35f, dirtB = 0.22f;
    const float stoneR = 0.48f, stoneG = 0.48f, stoneB = 0.52f;
    const float snowR = 0.88f, snowG = 0.91f, snowB = 0.95f;
    const float autumnR = grassR * 1.28f, autumnG = grassG * 0.90f, autumnB = grassB * 0.52f;
    const float mossR = dirtR * 0.72f, mossG = dirtG * 1.02f, mossB = dirtB * 0.66f;
    const float scorchR = stoneR * 1.16f, scorchG = stoneG * 0.62f, scorchB = stoneB * 0.54f;
    const float iceR = snowR * 0.78f, iceG = snowG * 0.92f, iceB = snowB * 1.20f;
    auto writePixel = [&](int32_t x, int32_t y, float r, float g, float b) {
        const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) + static_cast<std::size_t>(x)) * 4u;
        out[i + 0] = static_cast<uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
        out[i + 1] = static_cast<uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
        out[i + 2] = static_cast<uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
    };
    for (int32_t y = 0; y < size; ++y) {
        const int32_t ty = std::clamp(y * terrain.height() / size, 0, terrain.height() - 1);
        for (int32_t x = 0; x < size; ++x) {
            const int32_t tx = std::clamp(x * terrain.width() / size, 0, terrain.width() - 1);
            const auto sp = terrain.splatAt(tx, ty);
            float sum = static_cast<float>(sp[0]) + sp[1] + sp[2] + sp[3] + sp[4] + sp[5] + sp[6] + sp[7];
            if (sum < 1.0f) sum = 1.0f;
            float r = (grassR * sp[0] + dirtR * sp[1] + stoneR * sp[2] + snowR * sp[3]
                     + autumnR * sp[4] + mossR * sp[5] + scorchR * sp[6] + iceR * sp[7]) / sum;
            float g = (grassG * sp[0] + dirtG * sp[1] + stoneG * sp[2] + snowG * sp[3]
                     + autumnG * sp[4] + mossG * sp[5] + scorchG * sp[6] + iceG * sp[7]) / sum;
            float b = (grassB * sp[0] + dirtB * sp[1] + stoneB * sp[2] + snowB * sp[3]
                     + autumnB * sp[4] + mossB * sp[5] + scorchB * sp[6] + iceB * sp[7]) / sum;
            const float wx = (static_cast<float>(tx) + 0.5f) * terrain.tileSize();
            const float wy = (static_cast<float>(ty) + 0.5f) * terrain.tileSize();
            const float h = terrain.sampleHeight(wx, wy);
            const float waterLevel = terrain.environment().waterLevel;
            if (h <= waterLevel) {
                const float deep = std::clamp((waterLevel - h) * 0.35f, 0.0f, 0.55f);
                r = 0.08f + 0.04f * (1.0f - deep);
                g = 0.24f + 0.10f * (1.0f - deep);
                b = 0.52f + 0.18f * (1.0f - deep);
            } else if (h <= waterLevel + 0.12f) {
                r = 0.18f; g = 0.48f; b = 0.62f;
            } else {
                const float shade = std::clamp(0.82f + h * 0.025f, 0.72f, 1.18f);
                r *= shade; g *= shade; b *= shade;
            }
            if (static_cast<std::size_t>(ty) * static_cast<std::size_t>(terrain.width()) + static_cast<std::size_t>(tx) < blight.size() &&
                blight[static_cast<std::size_t>(ty) * static_cast<std::size_t>(terrain.width()) + static_cast<std::size_t>(tx)] != 0) {
                r = r * 0.45f + 0.22f; g = g * 0.35f + 0.06f; b = b * 0.55f + 0.18f;
            }
            const std::size_t pi = static_cast<std::size_t>(ty) * static_cast<std::size_t>(terrain.width()) + static_cast<std::size_t>(tx);
            if (!pathing.empty() && pi < pathing.size() && (pathing[pi] & PathingFlags::Cliff) != 0) {
                r *= 0.72f; g *= 0.72f; b *= 0.78f;
            }
            writePixel(x, y, r, g, b);
        }
    }
    return out;
}

std::string SerializeExtrasJson(const MapProject& p) {
    json root;
    {
        json visRules = json::object();
        for (const auto& [tag, rows] : p.visualAiRules) {
            json arr = json::array();
            for (const auto& r : rows) {
                arr.push_back({
                    {"cond", r.condType}, {"val", r.condVal}, {"act", r.actionType},
                    {"ability", r.abilityId}, {"takeover", r.takeOver}
                });
            }
            visRules[tag] = std::move(arr);
        }
        root["visual_ai_rules"] = std::move(visRules);
        json techDis = json::array();
        for (const auto& [pid, protos] : p.techAvailabilityDisabled) {
            techDis.push_back({{"player", pid}, {"protos", protos}});
        }
        root["tech_availability_disabled"] = std::move(techDis);
    }
    json qs = json::array();
    for (const auto& q : p.quests) {
        json obs = json::array();
        for (const auto& o : q.objectives) {
            obs.push_back({{"desc", o.description}, {"current", o.current}, {"target", o.target}, {"completed", o.completed},
                           {"type", QuestObjectiveTypeKey(o.type)}, {"target_id", o.targetId}});
        }
        json ritems = json::array();
        for (const auto& ri : q.rewardItems) ritems.push_back({{"item", ri.itemId}, {"count", ri.count}});
        qs.push_back({
            {"id", q.id}, {"title", q.title}, {"desc", q.description},
            {"primary", q.primary}, {"discovered", q.discovered},
            {"reward_gold", q.rewardGold}, {"reward_exp", q.rewardExp},
            {"reward_items", std::move(ritems)},
            {"reward_skill_points", q.rewardSkillPoints}, {"reward_talent_points", q.rewardTalentPoints},
            {"reward_rep_faction", q.rewardRepFaction}, {"reward_rep_amount", q.rewardRepAmount},
            {"req_level", q.reqLevel}, {"prereq_quest", q.prereqQuestId},
            {"repeatable", q.repeatable}, {"require_turn_in", q.requireTurnIn},
            {"objectives", std::move(obs)}
        });
    }
    root["quests"] = std::move(qs);

    json cins = json::array();
    for (const auto& c : p.cinematics) {
        json kfs = json::array();
        for (const auto& k : c.keyframes) {
            kfs.push_back({
                {"t", k.timeSec}, {"tx", k.cameraTarget.x}, {"ty", k.cameraTarget.y}, {"tz", k.cameraTarget.z},
                {"dist", k.distance}, {"yaw", k.yaw}, {"pitch", k.pitch},
                {"speaker", k.speaker}, {"subtitle", k.subtitle},
                {"fov_deg", k.fovDeg}, {"roll_deg", k.rollDeg},
                {"subtitle_duration", k.subtitleDuration}, {"ease_mode", k.easeMode}
            });
        }
        cins.push_back({{"id", c.id}, {"name", c.name}, {"keyframes", std::move(kfs)}});
    }
    root["cinematics"] = std::move(cins);

    json uis = json::array();
    for (const auto& w : p.customUiWidgets) {
        uis.push_back({
            {"id", w.id}, {"kind", w.kind}, {"text", w.text},
            {"x", w.normX}, {"y", w.normY}, {"w", w.normW}, {"h", w.normH},
            {"r", w.color.r}, {"g", w.color.g}, {"b", w.color.b}, {"a", w.color.a},
            {"bar_value", w.barValue}, {"font_size", w.fontSize},
            {"visible", w.visible}, {"lua_callback", w.luaCallback},
            {"bar_r", w.barColor.r}, {"bar_g", w.barColor.g}, {"bar_b", w.barColor.b}, {"bar_a", w.barColor.a},
            {"icon_path", w.iconPath}, {"anchor", w.anchor}, {"event_tag", w.eventTag},
            {"bind_target", w.bindTarget}
        });
    }
    root["custom_ui"] = std::move(uis);

    json brs = json::array();
    for (const auto& b : p.navBridges) {
        brs.push_back({
            {"fx", b.fromPos.x}, {"fy", b.fromPos.y}, {"tx", b.toPos.x}, {"ty", b.toPos.y},
            {"fl", b.fromLayer}, {"tl", b.toLayer}, {"w", b.width}, {"bi", b.bidirectional}
        });
    }
    root["nav_bridges"] = std::move(brs);

    json dlgs = json::array();
    for (const auto& d : p.dialogues) {
        json nds = json::array();
        for (const auto& n : d.nodes) {
            json chs = json::array();
            for (const auto& c : n.choices) {
                chs.push_back({
                    {"text", c.text}, {"next", c.nextNodeId}, {"req_lv", c.reqHeroLevel},
                    {"req_item", c.reqItemId}, {"req_quest", c.reqQuestId}, {"req_qdone", c.reqQuestCompleted},
                    {"grant_quest", c.grantQuestId}, {"complete_quest", c.completeQuestId},
                    {"give_item", c.giveItemId}, {"reward_gold", c.rewardGold}, {"tag", c.luaEventTag},
                    {"once", c.once}
                });
            }
            nds.push_back({{"id", n.id}, {"speaker", n.speaker}, {"body", n.bodyText}, {"choices", std::move(chs)}});
        }
        dlgs.push_back({{"id", d.id}, {"npc_name", d.npcName}, {"start", d.startNodeId}, {"nodes", std::move(nds)}});
    }
    root["dialogues"] = std::move(dlgs);

    json inters = json::array();
    for (const auto& in : p.interactables) {
        json idrops = json::array();
        for (const auto& [itemId, chance] : in.inlineDrops) {
            idrops.push_back({{"item", itemId}, {"chance", chance}});
        }
        inters.push_back({
            {"id", in.id}, {"name", in.name}, {"kind", static_cast<int>(in.kind)},
            {"x", in.pos.x}, {"y", in.pos.y}, {"tx", in.targetPos.x}, {"ty", in.targetPos.y},
            {"radius", in.radius}, {"max_hp", in.maxHp}, {"hp", in.hp}, {"destroyed", in.destroyed}, {"active", in.active},
            {"loot", in.lootTableId}, {"linked", in.linkedId}, {"val", in.effectValue},
            {"destructible_proto", in.destructibleProtoId}, {"armor", in.armor},
            {"lumber_yield", in.lumberYield}, {"blocks_path", in.blocksPath},
            {"blocks_sight", in.blocksSight},
            {"explosion_radius", in.explosionRadius}, {"explosion_damage", in.explosionDamage},
            {"sfx_hit", in.sfxHit}, {"sfx_death", in.sfxDeath},
            {"inline_drops", std::move(idrops)},
            {"trigger_cooldown_ticks", in.triggerCooldownTicks},
            {"yaw", in.yaw}, {"scale", in.scale}
        });
    }
    root["interactables"] = std::move(inters);

    json camps = json::array();
    for (const auto& cc : p.creepCamps) {
        json wps = json::array();
        for (const auto& wp : cc.patrolWaypoints) wps.push_back({wp.x, wp.y});
        camps.push_back({
            {"id", cc.id}, {"name", cc.name}, {"proto", cc.protoId}, {"owner", cc.owner},
            {"x", cc.pos.x}, {"y", cc.pos.y}, {"max_alive", cc.maxAlive},
            {"respawn_sec", cc.respawnSec}, {"level", cc.level}, {"prox", cc.triggerProximity},
            {"patrol_radius", cc.patrolRadius}, {"wps", std::move(wps)}
        });
    }
    root["creep_camps"] = std::move(camps);

    json bgms = json::array();
    for (const auto& bz : p.bgmZones) {
        json pl = json::array();
        for (const auto& t : bz.playlist) pl.push_back(t);
        bgms.push_back({{"region", bz.regionId}, {"track", bz.bgmTrack},
                        {"night_track", bz.nightTrack}, {"priority", bz.priority},
                        {"playlist", std::move(pl)}, {"track_seconds", bz.trackSeconds}});
    }
    root["bgm_zones"] = std::move(bgms);

    json wvs = json::array();
    for (const auto& w : p.waves) {
        wvs.push_back({
            {"id", w.id}, {"name", w.name}, {"proto", w.protoId}, {"owner", w.owner},
            {"sx", w.spawnPos.x}, {"sy", w.spawnPos.y}, {"tx", w.targetPos.x}, {"ty", w.targetPos.y},
            {"count", w.count}, {"first_delay", w.firstDelaySec}, {"interval", w.intervalSec},
            {"max_waves", w.maxWaves}, {"target_region", w.targetRegionId}, {"announce", w.announce}
        });
    }
    root["waves"] = std::move(wvs);

    json ais = json::array();
    for (const auto& ai : p.aiPlayers) {
        json ord = json::array();
        for (const auto& u : ai.trainOrder) ord.push_back(u);
        json buildOrd = json::array();
        for (const auto& b : ai.buildOrder) buildOrd.push_back(b);
        json comp = json::array();
        for (const auto& cw : ai.composition) comp.push_back({{"unit", cw.unit}, {"weight", cw.weight}});
        json rules = json::array();
        for (const auto& r : ai.rules) {
            rules.push_back({
                {"enabled", r.enabled},
                {"condition", static_cast<int>(r.condition)},
                {"threshold", r.threshold},
                {"action", static_cast<int>(r.action)},
                {"param", r.param},
                {"tx", r.target.x}, {"ty", r.target.y},
                {"cooldown", r.cooldownSec}
            });
        }
        ais.push_back({
            {"player", ai.player}, {"enabled", ai.enabled}, {"train_order", std::move(ord)},
            {"train_interval", ai.trainIntervalSec}, {"attack_interval", ai.attackIntervalSec},
            {"tx", ai.attackTargetPos.x}, {"ty", ai.attackTargetPos.y}, {"max_units", ai.maxCombatUnits},
            {"difficulty", ai.difficulty}, {"build_order", std::move(buildOrd)},
            {"composition", std::move(comp)},
            {"build_interval", ai.buildIntervalSec}, {"scout_interval", ai.scoutIntervalSec},
            {"retreat_hp", ai.retreatHpPct},
            {"expand_building", ai.expandBuilding}, {"expand_interval", ai.expandIntervalSec},
            {"hero_auto_cast", ai.heroAutoCast}, {"hero_cast_interval", ai.heroCastIntervalSec},
            {"rules", std::move(rules)}
        });
    }
    root["ai_players"] = std::move(ais);

    json imps = json::array();
    for (const auto& ia : p.importedAssets) {
        imps.push_back({{"virtual", ia.virtualPath}, {"host", ia.hostPath}, {"kind", ia.kind}});
    }
    root["imported_assets"] = std::move(imps);

    json themes = json::array();
    for (std::size_t i = 0; i < p.dungeonThemes.size(); ++i) {
        const auto& d = p.dungeonThemes[i];
        auto splat = [](const std::array<uint8_t, 8>& a) {
            return json::array({a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]});
        };
        auto col = [](const Color4& c) { return json::array({c.r, c.g, c.b, c.a}); };
        auto strs = [](const std::vector<std::string>& v) {
            json a = json::array();
            for (const auto& x : v) a.push_back(x);
            return a;
        };
        themes.push_back({
            {"index", static_cast<int>(i)},
            {"name", d.nameZh},
            {"boss_proto", d.bossProto},
            {"doodad_kind", d.doodadKind},
            {"trash_pool", strs(d.trashPool)},
            {"elite_pool", strs(d.elitePool)},
            {"wall_kinds", strs(d.wallKinds)},
            {"interior_kinds", strs(d.interiorKinds)},
            {"building_kinds", strs(d.buildingKinds)},
            {"destructible_protos", strs(d.destructibleProtos)},
            {"room_count", d.roomCount},
            {"mobs_per_room", d.mobsPerCombatRoom},
            {"elite_rooms", d.eliteRooms},
            {"treasure_rooms", d.treasureRooms},
            {"traps_count", d.trapsCount},
            {"doodads_per_room", d.doodadsPerRoom},
            {"boss_guards", d.bossGuards},
            {"shallow_pools", d.shallowPools},
            {"use_signature_boss_loot", d.useSignatureBossLoot},
            {"wall_splat", splat(d.wallSplat)},
            {"floor_splat", splat(d.floorSplat)},
            {"alt_floor_splat", splat(d.altFloorSplat)},
            {"tileset", d.tileset},
            {"cliff_type", d.cliffType},
            {"enable_water", d.enableWater},
            {"water_level", d.waterLevel},
            {"water_color", col(d.waterColor)},
            {"sky_top_color", col(d.skyTopColor)},
            {"fog_color", col(d.fogColor)},
            {"weather", d.weather},
            {"start_hour", d.startHour}
        });
    }
    root["dungeon_themes"] = std::move(themes);

    const auto& bal = p.balance;
    root["game_balance"] = {
        {"hp_scale_per_level", bal.hpScalePerLevel},
        {"hp_scale_quadratic", bal.hpScaleQuadratic},
        {"dmg_scale_per_level", bal.dmgScalePerLevel},
        {"armor_scale_per_level", bal.armorScalePerLevel},
        {"exp_scale_per_level", bal.expScalePerLevel},
        {"gold_scale_per_level", bal.goldScalePerLevel},
        {"party_size_hp_bonus", bal.partySizeHpBonus},
        {"party_size_dmg_bonus", bal.partySizeDmgBonus},
        {"heroic_multiplier", bal.heroicMultiplier},
        {"mythic_multiplier", bal.mythicMultiplier},
        {"mythic_plus_exp_base", bal.mythicPlusExpBase},
        {"global_player_dmg_mult", bal.globalPlayerDmgMult},
        {"global_monster_dmg_mult", bal.globalMonsterDmgMult},
        {"hero_ai_default_enabled", bal.heroAiDefaultEnabled},
        {"hero_ai_auto_spend_points", bal.heroAiAutoSpendPoints},
        {"hero_ai_auto_equip", bal.heroAiAutoEquip},
        {"hero_ai_auto_use_potions", bal.heroAiAutoUsePotions},
        {"hero_ai_auto_loot", bal.heroAiAutoLoot},
        {"hero_ai_auto_dungeon", bal.heroAiAutoDungeon},
        {"hero_ai_auto_repair", bal.heroAiAutoRepair},
        {"hero_ai_auto_sell_unusable", bal.heroAiAutoSellUnusable},
        {"hero_ai_auto_buy_upgrades", bal.heroAiAutoBuyUpgrades},
        {"hero_ai_auto_enchant", bal.heroAiAutoEnchant},
        {"hero_ai_auto_gem", bal.heroAiAutoGem},
        {"hero_ai_auto_glyph", bal.heroAiAutoGlyph},
        {"hero_ai_auto_mount", bal.heroAiAutoMount},
        {"hero_ai_heal_potion_hp_ratio", bal.heroAiHealPotionHpRatio},
        {"hero_ai_mana_potion_ratio", bal.heroAiManaPotionRatio},
        {"hero_ai_loot_search_radius", bal.heroAiLootSearchRadius},
        {"hero_ai_dungeon_calm_sec", bal.heroAiDungeonCalmSec}
    };

    const auto& pb = p.pvpBalance;
    root["pvp_balance"] = {
        {"pvp_damage_mult", pb.pvpDamageMult},
        {"pvp_heal_mult", pb.pvpHealMult},
        {"pvp_crit_damage_mult", pb.pvpCritDamageMult},
        {"max_resilience_mitigation", pb.maxResilienceMitigation},
        {"max_hard_cc_sec", pb.maxHardCcSec},
        {"break_on_damage_hp_pct", pb.breakOnDamageHpPct},
        {"pvp_combat_hold_ticks", pb.pvpCombatHoldTicks},
        {"trinket_cooldown_ticks", pb.trinketCooldownTicks},
        {"trinket_cc_immunity_ticks", pb.trinketCcImmunityTicks},
        {"dampening_start_sec", pb.dampeningStartSec},
        {"dampening_step_sec", pb.dampeningStepSec},
        {"dampening_step_pct", pb.dampeningStepPct},
        {"shadow_sight_spawn_sec", pb.shadowSightSpawnSec},
        {"shadow_sight_interval_sec", pb.shadowSightIntervalSec},
        {"shadow_sight_duration_sec", pb.shadowSightDurationSec},
        {"shadow_sight_detect_radius", pb.shadowSightDetectRadius},
        {"stealth_base_detect_radius", pb.stealthBaseDetectRadius},
        {"arena_prep_ticks", pb.arenaPrepTicks},
        {"arena_ready_shorten_ticks", pb.arenaReadyShortenTicks},
        {"duel_max_request_dist", pb.duelMaxRequestDist},
        {"duel_radius", pb.duelRadius},
        {"duel_invite_timeout_ticks", pb.duelInviteTimeoutTicks},
        {"duel_countdown_ticks", pb.duelCountdownTicks},
        {"duel_out_of_bounds_ticks", pb.duelOutOfBoundsTicks},
        {"normalize_gear_in_arena", pb.normalizeGearInArena},
        {"normalized_arena_level", pb.normalizedArenaLevel},
        {"normalized_item_level", pb.normalizedItemLevel},
        {"normalized_arena_resilience", pb.normalizedArenaResilience}
    };

    const auto& pa = p.pvpCustomArena;
    json t1s = json::array();
    for (const auto& pt : pa.team1Spawns) t1s.push_back({pt.x, pt.y});
    json t2s = json::array();
    for (const auto& pt : pa.team2Spawns) t2s.push_back({pt.x, pt.y});
    json sss = json::array();
    for (const auto& pt : pa.shadowSightPositions) sss.push_back({pt.x, pt.y});
    json gids = json::array();
    for (const auto& gid : pa.gateIds) gids.push_back(gid);
    root["pvp_custom_arena"] = {
        {"enabled", pa.enabled},
        {"display_name", pa.displayName},
        {"default_mode", pa.defaultMode},
        {"max_match_sec", pa.maxMatchSec},
        {"team1_spawns", std::move(t1s)},
        {"team2_spawns", std::move(t2s)},
        {"shadow_sight_positions", std::move(sss)},
        {"gate_ids", std::move(gids)}
    };

    const auto& pr = p.pvpRewards;
    json catArr = json::array();
    if (pr.customizeCatalog) {
        for (const auto& e : pr.catalog) {
            catArr.push_back({
                {"item_id", e.itemId},
                {"set_id", e.setId},
                {"armor_class", static_cast<int32_t>(e.armorClass)},
                {"tier", e.tier},
                {"is_weapon", e.isWeapon},
                {"honor_cost", e.honorCost},
                {"min_rating", e.minRating},
                {"min_wins_unlock", e.minWinsUnlock}
            });
        }
    }
    json msArr = json::array();
    if (pr.customizeMilestones) {
        for (const auto& m : pr.milestones) {
            msArr.push_back({
                {"id", m.id},
                {"title_zh", m.titleZh},
                {"desc_zh", m.descZh},
                {"tier", m.tier},
                {"grants_weapon", m.grantsWeapon},
                {"req_wins", m.reqWins},
                {"req_rating", m.reqRating},
                {"custom_item_ids", m.customItemIds}
            });
        }
    }
    root["pvp_rewards"] = {
        {"arena_win_honor", pr.arenaWinHonor},
        {"arena_draw_honor", pr.arenaDrawHonor},
        {"arena_loss_honor", pr.arenaLossHonor},
        {"arena_win_rating", pr.arenaWinRating},
        {"arena_loss_rating", pr.arenaLossRating},
        {"duel_win_honor", pr.duelWinHonor},
        {"duel_loss_honor", pr.duelLossHonor},
        {"customize_catalog", pr.customizeCatalog},
        {"catalog", std::move(catArr)},
        {"customize_milestones", pr.customizeMilestones},
        {"milestones", std::move(msArr)}
    };

    json cards = json::array();
    for (const auto& c : p.heroClassCards) {
        cards.push_back({
            {"id", c.id},
            {"model_kind", c.modelKind},
            {"name", c.nameZh},
            {"role_tag", c.roleTag},
            {"resource_tag", c.resourceTag},
            {"armor_tag", c.armorTag},
            {"desc", c.desc},
            {"color", c.colorHex}
        });
    }
    root["hero_class_cards"] = std::move(cards);

    json kits = json::array();
    for (const auto& k : p.heroClassKits) {
        json abilities = json::array();
        for (const auto& a : k.abilities) abilities.push_back(a);
        json items = json::array();
        for (const auto& it : k.items) items.push_back(it);
        json enchants = json::array();
        for (const auto& e : k.enchants) enchants.push_back(e);
        json resists = json::array();
        for (const auto& [school, value] : k.schoolResists) resists.push_back({school, value});
        kits.push_back({
            {"class", k.classId},
            {"abilities", std::move(abilities)},
            {"items", std::move(items)},
            {"enchants", std::move(enchants)},
            {"school_resists", std::move(resists)}
        });
    }
    root["hero_class_kits"] = std::move(kits);
    return root.dump(2);
}

void DeserializeExtrasJson(std::string_view text,
                           std::vector<QuestDef>& outQuests,
                           std::vector<CinematicTrackDef>& outCins,
                           std::vector<CustomUiWidgetDef>& outUis,
                           std::vector<NavBridgeLink>& outBridges,
                           std::vector<DialogueTreeDef>* outDialogues = nullptr,
                           std::vector<InteractableDef>* outInters = nullptr,
                           std::vector<CreepCampDef>* outCamps = nullptr,
                           std::vector<BgmZoneDef>* outBgms = nullptr,
                           std::vector<WaveDef>* outWaves = nullptr,
                           std::vector<AiPlayerDef>* outAiPlayers = nullptr,
                           std::vector<ImportedAssetRef>* outImported = nullptr,
                           std::vector<DungeonThemeDef>* outDungeonThemes = nullptr,
                           GameBalanceConfig* outBalance = nullptr,
                           std::vector<HeroClassCardDef>* outHeroClassCards = nullptr,
                           std::vector<HeroClassKitDef>* outHeroClassKits = nullptr,
                           std::vector<std::pair<std::string, std::vector<MapProject::VisualAiRuleRowDef>>>* outVisualAiRules = nullptr,
                           std::map<int32_t, std::vector<std::string>>* outTechDisabled = nullptr,
                           PvpBalanceConfig* outPvpBalance = nullptr,
                           PvpCustomArenaConfig* outPvpCustomArena = nullptr,
                           PvpRewardConfig* outPvpRewards = nullptr) {
    // Always start from an empty set: a missing key must not keep the previous map's data.
    outQuests.clear();
    outCins.clear();
    outUis.clear();
    outBridges.clear();
    if (outDialogues) outDialogues->clear();
    if (outInters) outInters->clear();
    if (outCamps) outCamps->clear();
    if (outBgms) outBgms->clear();
    if (outWaves) outWaves->clear();
    if (outAiPlayers) outAiPlayers->clear();
    if (outImported) outImported->clear();
    if (outDungeonThemes) outDungeonThemes->clear();
    if (outHeroClassCards) outHeroClassCards->clear();
    if (outHeroClassKits) outHeroClassKits->clear();
    if (outVisualAiRules) outVisualAiRules->clear();
    if (outTechDisabled) outTechDisabled->clear();
    if (text.empty()) return;
    try {
        auto root = json::parse(text);
        auto readVisualAiRules = [](const json& v) -> std::vector<std::pair<std::string, std::vector<MapProject::VisualAiRuleRowDef>>> {
            std::vector<std::pair<std::string, std::vector<MapProject::VisualAiRuleRowDef>>> out;
            auto readRow = [](const json& rj) {
                MapProject::VisualAiRuleRowDef r;
                r.condType = rj.value("cond", 0);
                r.condVal = rj.value("val", 40.0f);
                r.actionType = rj.value("act", 0);
                r.abilityId = rj.value("ability", std::string{});
                r.takeOver = rj.value("takeover", false);
                return r;
            };
            if (v.is_object()) {
                for (const auto& [tag, arr] : v.items()) {
                    if (!arr.is_array()) continue;
                    std::vector<MapProject::VisualAiRuleRowDef> rows;
                    for (const auto& rj : arr) if (rj.is_object()) rows.push_back(readRow(rj));
                    out.emplace_back(tag, std::move(rows));
                }
            } else if (v.is_array()) {
                for (const auto& gj : v) {
                    if (!gj.is_object()) continue;
                    std::vector<MapProject::VisualAiRuleRowDef> rows;
                    if (gj.contains("rules") && gj["rules"].is_array()) {
                        for (const auto& rj : gj["rules"]) if (rj.is_object()) rows.push_back(readRow(rj));
                    }
                    out.emplace_back(gj.value("tag", std::string{}), std::move(rows));
                }
            }
            return out;
        };
        auto readTechDisabled = [](const json& tj) -> std::map<int32_t, std::vector<std::string>> {
            std::map<int32_t, std::vector<std::string>> out;
            auto readProtos = [](const json& arr) {
                std::vector<std::string> protos;
                if (arr.is_array()) for (const auto& pj : arr) if (pj.is_string()) protos.push_back(pj.get<std::string>());
                return protos;
            };
            if (tj.is_array()) {
                for (const auto& ej : tj) {
                    if (!ej.is_object() || !ej.contains("protos")) continue;
                    out[ej.value("player", 0)] = readProtos(ej["protos"]);
                }
            } else if (tj.is_object()) {
                for (const auto& [k, arr] : tj.items()) {
                    try { out[std::stoi(k)] = readProtos(arr); } catch (...) {}
                }
            }
            return out;
        };
        if (outVisualAiRules && root.contains("visual_ai_rules")) {
            *outVisualAiRules = readVisualAiRules(root["visual_ai_rules"]);
        }
        if (outTechDisabled && root.contains("tech_availability_disabled")) {
            *outTechDisabled = readTechDisabled(root["tech_availability_disabled"]);
        }
        if (root.contains("quests")) {
            for (const auto& qj : root["quests"]) {
                QuestDef q;
                q.id = qj.value("id", "quest_1");
                q.title = qj.value("title", "");
                q.description = qj.value("desc", "");
                q.primary = qj.value("primary", true);
                q.discovered = qj.value("discovered", true);
                q.rewardGold = qj.value("reward_gold", 200);
                q.rewardExp = qj.value("reward_exp", 150);
                q.rewardSkillPoints = qj.value("reward_skill_points", 0);
                q.rewardTalentPoints = qj.value("reward_talent_points", 0);
                q.rewardRepFaction = qj.value("reward_rep_faction", "");
                q.rewardRepAmount = qj.value("reward_rep_amount", 0);
                q.reqLevel = qj.value("req_level", 0);
                q.prereqQuestId = qj.value("prereq_quest", "");
                q.repeatable = qj.value("repeatable", false);
                q.requireTurnIn = qj.value("require_turn_in", false);
                if (qj.contains("reward_items") && qj["reward_items"].is_array()) {
                    for (const auto& rj : qj["reward_items"]) {
                        q.rewardItems.push_back({rj.value("item", ""), rj.value("count", 1)});
                    }
                }
                if (qj.contains("objectives")) {
                    for (const auto& oj : qj["objectives"]) {
                        QuestObjective o;
                        o.description = oj.value("desc", "");
                        o.current = oj.value("current", 0);
                        o.target = oj.value("target", 1);
                        o.completed = oj.value("completed", false);
                        o.type = QuestObjectiveTypeFromKey(oj.value("type", "manual"));
                        o.targetId = oj.value("target_id", "");
                        q.objectives.push_back(std::move(o));
                    }
                }
                outQuests.push_back(std::move(q));
            }
        }
        outCins.clear();
        if (root.contains("cinematics")) {
            for (const auto& cj : root["cinematics"]) {
                CinematicTrackDef c;
                c.id = cj.value("id", "cin_intro");
                c.name = cj.value("name", c.id);
                if (cj.contains("keyframes")) {
                    for (const auto& kj : cj["keyframes"]) {
                        CinematicKeyframe kf;
                        kf.timeSec = kj.value("t", 0.0f);
                        kf.cameraTarget = {kj.value("tx", 16.0f), kj.value("ty", 0.0f), kj.value("tz", 16.0f)};
                        kf.distance = kj.value("dist", 18.0f);
                        kf.yaw = kj.value("yaw", 0.0f);
                        kf.pitch = kj.value("pitch", 0.72f);
                        kf.speaker = kj.value("speaker", std::string{});
                        kf.subtitle = kj.value("subtitle", std::string{});
                        kf.fovDeg = kj.value("fov_deg", 45.0f);
                        kf.rollDeg = kj.value("roll_deg", 0.0f);
                        kf.subtitleDuration = kj.value("subtitle_duration", 0.0f);
                        kf.easeMode = kj.value("ease_mode", 1.0f);
                        c.keyframes.push_back(std::move(kf));
                    }
                }
                outCins.push_back(std::move(c));
            }
        }
        outUis.clear();
        if (root.contains("custom_ui")) {
            for (const auto& uj : root["custom_ui"]) {
                CustomUiWidgetDef w;
                w.id = uj.value("id", "ui_1");
                w.kind = uj.value("kind", "panel");
                w.text = uj.value("text", "");
                w.normX = uj.value("x", 0.02f); w.normY = uj.value("y", 0.14f);
                w.normW = uj.value("w", 0.22f); w.normH = uj.value("h", 0.06f);
                w.color = {uj.value("r", 0.12f), uj.value("g", 0.18f), uj.value("b", 0.28f), uj.value("a", 0.86f)};
                w.barValue = uj.value("bar_value", 1.0f);
                w.visible = uj.value("visible", true);
                w.luaCallback = uj.value("lua_callback", "");
                w.barColor = {uj.value("bar_r", 0.22f), uj.value("bar_g", 0.78f), uj.value("bar_b", 0.42f), uj.value("bar_a", 1.0f)};
                w.iconPath = uj.value("icon_path", "");
                w.anchor = uj.value("anchor", "top_left");
                w.eventTag = uj.value("event_tag", "");
                w.bindTarget = uj.value("bind_target", "none");
                outUis.push_back(std::move(w));
            }
        }
        outBridges.clear();
        if (root.contains("nav_bridges")) {
            for (const auto& bj : root["nav_bridges"]) {
                outBridges.push_back({
                    {bj.value("fx", 0.0f), bj.value("fy", 0.0f)},
                    {bj.value("tx", 0.0f), bj.value("ty", 0.0f)},
                    static_cast<uint8_t>(bj.value("fl", 0)),
                    static_cast<uint8_t>(bj.value("tl", 1)),
                    bj.value("w", 2.0f), bj.value("bi", true)
                });
            }
        }
        if (outDialogues && root.contains("dialogues")) {
            outDialogues->clear();
            for (const auto& dj : root["dialogues"]) {
                DialogueTreeDef d;
                d.id = dj.value("id", "dlg_1");
                d.npcName = dj.value("npc_name", "");
                d.startNodeId = dj.value("start", "start");
                if (dj.contains("nodes")) {
                    for (const auto& nj : dj["nodes"]) {
                        DialogueNodeDef n;
                        n.id = nj.value("id", "start");
                        n.speaker = nj.value("speaker", "");
                        n.bodyText = nj.value("body", "");
                        if (nj.contains("choices")) {
                            for (const auto& cj : nj["choices"]) {
                                n.choices.push_back({
                                    cj.value("text", ""), cj.value("next", ""), cj.value("req_lv", 0),
                                    cj.value("req_item", ""), cj.value("req_quest", ""), cj.value("req_qdone", false),
                                    cj.value("grant_quest", ""), cj.value("complete_quest", ""),
                                    cj.value("give_item", ""), cj.value("reward_gold", 0), cj.value("tag", ""),
                                    cj.value("once", true)
                                });
                            }
                        }
                        d.nodes.push_back(std::move(n));
                    }
                }
                outDialogues->push_back(std::move(d));
            }
        }
        if (outInters && root.contains("interactables")) {
            outInters->clear();
            for (const auto& ij : root["interactables"]) {
                InteractableDef in;
                in.id = ij.value("id", "inter_1");
                in.name = ij.value("name", in.id);
                in.kind = static_cast<InteractableKind>(ij.value("kind", 0));
                in.pos = {ij.value("x", 16.0f), ij.value("y", 16.0f)};
                in.targetPos = {ij.value("tx", 24.0f), ij.value("ty", 16.0f)};
                in.radius = ij.value("radius", 1.6f);
                in.maxHp = ij.value("max_hp", 250.0f);
                in.hp = ij.value("hp", in.maxHp);
                in.destroyed = ij.value("destroyed", false);
                in.active = ij.value("active", true);
                in.lootTableId = ij.value("loot", "");
                in.linkedId = ij.value("linked", "");
                in.effectValue = ij.value("val", 25.0f);
                in.destructibleProtoId = ij.value("destructible_proto", "");
                in.armor = ij.value("armor", 0.0f);
                in.lumberYield = ij.value("lumber_yield", 0);
                in.blocksPath = ij.value("blocks_path", false);
                in.blocksSight = ij.value("blocks_sight", false);
                in.explosionRadius = ij.value("explosion_radius", 0.0f);
                in.explosionDamage = ij.value("explosion_damage", 0.0f);
                in.sfxHit = ij.value("sfx_hit", "");
                in.sfxDeath = ij.value("sfx_death", "");
                if (ij.contains("inline_drops") && ij["inline_drops"].is_array()) {
                    for (const auto& dj : ij["inline_drops"]) {
                        std::string itemId = dj.value("item", "");
                        float chance = dj.value("chance", 1.0f);
                        if (!itemId.empty()) in.inlineDrops.emplace_back(std::move(itemId), chance);
                    }
                }
                in.yaw = ij.value("yaw", 0.0f);
                in.scale = std::max(0.0f, ij.value("scale", 0.0f));
                in.triggerCooldownTicks = std::max(0, ij.value("trigger_cooldown_ticks", 0));
                outInters->push_back(std::move(in));
            }
        }
        if (outCamps && root.contains("creep_camps")) {
            outCamps->clear();
            for (const auto& cj : root["creep_camps"]) {
                CreepCampDef cc;
                cc.id = cj.value("id", "camp_1");
                cc.name = cj.value("name", cc.id);
                cc.protoId = cj.value("proto", "unit.base.melee");
                cc.owner = cj.value("owner", 7);
                cc.pos = {cj.value("x", 12.0f), cj.value("y", 10.0f)};
                cc.maxAlive = cj.value("max_alive", 3);
                cc.respawnSec = cj.value("respawn_sec", 25.0f);
                cc.level = cj.value("level", 0);
                cc.triggerProximity = cj.value("prox", 0.0f);
                cc.patrolRadius = std::max(0.0f, cj.value("patrol_radius", 0.0f));
                if (cj.contains("wps")) {
                    for (const auto& wj : cj["wps"]) {
                        if (wj.is_array() && wj.size() >= 2) cc.patrolWaypoints.push_back({wj[0].get<float>(), wj[1].get<float>()});
                    }
                }
                outCamps->push_back(std::move(cc));
            }
        }
        if (outBgms && root.contains("bgm_zones")) {
            outBgms->clear();
            for (const auto& bj : root["bgm_zones"]) {
                BgmZoneDef bz;
                bz.regionId = bj.value("region", "");
                bz.bgmTrack = bj.value("track", "town_peace");
                bz.nightTrack = bj.value("night_track", "");
                bz.priority = bj.value("priority", 0);
                bz.trackSeconds = bj.value("track_seconds", 90.0f);
                if (bj.contains("playlist") && bj["playlist"].is_array()) {
                    for (const auto& tj : bj["playlist"]) {
                        if (tj.is_string()) bz.playlist.push_back(tj.get<std::string>());
                    }
                }
                outBgms->push_back(std::move(bz));
            }
        }
        if (outWaves && root.contains("waves")) {
            outWaves->clear();
            for (const auto& wj : root["waves"]) {
                WaveDef w;
                w.id = wj.value("id", "wave_1");
                w.name = wj.value("name", w.id);
                w.protoId = wj.value("proto", "unit.base.melee");
                w.owner = wj.value("owner", 7);
                w.spawnPos = {wj.value("sx", 8.0f), wj.value("sy", 16.0f)};
                w.targetPos = {wj.value("tx", 60.0f), wj.value("ty", 36.0f)};
                w.count = wj.value("count", 3);
                w.firstDelaySec = wj.value("first_delay", 8.0f);
                w.intervalSec = wj.value("interval", 25.0f);
                w.maxWaves = wj.value("max_waves", 0);
                w.targetRegionId = wj.value("target_region", "");
                w.announce = wj.value("announce", true);
                outWaves->push_back(std::move(w));
            }
        }
        if (outAiPlayers && root.contains("ai_players")) {
            outAiPlayers->clear();
            for (const auto& aj : root["ai_players"]) {
                AiPlayerDef ai;
                ai.player = aj.value("player", 2);
                ai.enabled = aj.value("enabled", true);
                if (aj.contains("train_order")) {
                    for (const auto& uj : aj["train_order"]) ai.trainOrder.push_back(uj.get<std::string>());
                }
                ai.trainIntervalSec = aj.value("train_interval", 6.0f);
                ai.attackIntervalSec = aj.value("attack_interval", 45.0f);
                ai.attackTargetPos = {aj.value("tx", 60.0f), aj.value("ty", 36.0f)};
                ai.maxCombatUnits = aj.value("max_units", 16);
                ai.difficulty = std::clamp(aj.value("difficulty", 1), 0, 2);
                if (aj.contains("build_order")) {
                    for (const auto& bj : aj["build_order"]) ai.buildOrder.push_back(bj.get<std::string>());
                }
                ai.buildIntervalSec = std::max(1.0f, aj.value("build_interval", 10.0f));
                ai.scoutIntervalSec = std::max(0.0f, aj.value("scout_interval", 90.0f));
                ai.retreatHpPct = std::clamp(aj.value("retreat_hp", 0.20f), 0.0f, 1.0f);
                ai.expandBuilding = aj.value("expand_building", "");
                ai.expandIntervalSec = std::max(0.0f, aj.value("expand_interval", 0.0f));
                ai.heroAutoCast = aj.value("hero_auto_cast", true);
                ai.heroCastIntervalSec = std::max(1.0f, aj.value("hero_cast_interval", 5.0f));
                if (aj.contains("composition")) {
                    for (const auto& cj : aj["composition"]) {
                        AiUnitWeight cw;
                        cw.unit = cj.value("unit", "");
                        cw.weight = std::max(0.0f, cj.value("weight", 1.0f));
                        if (!cw.unit.empty()) ai.composition.push_back(std::move(cw));
                    }
                }
                if (aj.contains("rules")) {
                    for (const auto& rj : aj["rules"]) {
                        AiRule r;
                        r.enabled = rj.value("enabled", true);
                        r.condition = static_cast<AiConditionKind>(std::clamp(rj.value("condition", 0), 0, 5));
                        r.threshold = rj.value("threshold", 0.0f);
                        r.action = static_cast<AiActionKind>(std::clamp(rj.value("action", 0), 0, 4));
                        r.param = rj.value("param", "");
                        r.target = {rj.value("tx", 60.0f), rj.value("ty", 36.0f)};
                        r.cooldownSec = std::max(0.5f, rj.value("cooldown", 10.0f));
                        ai.rules.push_back(std::move(r));
                    }
                }
                outAiPlayers->push_back(std::move(ai));
            }
        }
        if (outImported && root.contains("imported_assets")) {
            outImported->clear();
            for (const auto& ij : root["imported_assets"]) {
                ImportedAssetRef ia;
                ia.virtualPath = ij.value("virtual", "");
                ia.hostPath = ij.value("host", "");
                ia.kind = ij.value("kind", "texture");
                if (!ia.virtualPath.empty()) outImported->push_back(std::move(ia));
            }
        }
        if (outDungeonThemes && root.contains("dungeon_themes") && root["dungeon_themes"].is_array()) {
            outDungeonThemes->clear();
            for (const auto& dj : root["dungeon_themes"]) {
                DungeonThemeDef d = DefaultDungeonThemeDef(static_cast<DungeonTheme>(
                    std::clamp(dj.value("index", 0), 0, kDungeonThemeCount - 1)));
                d.nameZh = dj.value("name", d.nameZh);
                d.bossProto = dj.value("boss_proto", d.bossProto);
                d.doodadKind = dj.value("doodad_kind", d.doodadKind);
                auto readStrs = [&dj](const char* key, std::vector<std::string>& out) {
                    if (!dj.contains(key) || !dj[key].is_array()) return;
                    out.clear();
                    for (const auto& x : dj[key]) if (x.is_string()) out.push_back(x.get<std::string>());
                };
                readStrs("trash_pool", d.trashPool);
                readStrs("elite_pool", d.elitePool);
                readStrs("wall_kinds", d.wallKinds);
                readStrs("interior_kinds", d.interiorKinds);
                readStrs("building_kinds", d.buildingKinds);
                readStrs("destructible_protos", d.destructibleProtos);
                d.roomCount = std::clamp(dj.value("room_count", d.roomCount), 3, 14);
                d.mobsPerCombatRoom = std::clamp(dj.value("mobs_per_room", d.mobsPerCombatRoom), 1, 12);
                d.eliteRooms = std::clamp(dj.value("elite_rooms", d.eliteRooms), 0, 8);
                d.treasureRooms = std::clamp(dj.value("treasure_rooms", d.treasureRooms), 0, 8);
                d.trapsCount = std::clamp(dj.value("traps_count", d.trapsCount), 0, 12);
                d.doodadsPerRoom = std::clamp(dj.value("doodads_per_room", d.doodadsPerRoom), 0, 24);
                d.bossGuards = std::clamp(dj.value("boss_guards", d.bossGuards), 0, 8);
                d.shallowPools = dj.value("shallow_pools", d.shallowPools);
                d.useSignatureBossLoot = dj.value("use_signature_boss_loot", d.useSignatureBossLoot);
                auto readSplat = [&dj](const char* key, std::array<uint8_t, 8>& out) {
                    if (!dj.contains(key) || !dj[key].is_array()) return;
                    for (std::size_t i = 0; i < 8 && i < dj[key].size(); ++i) {
                        out[i] = static_cast<uint8_t>(std::clamp(dj[key][i].get<int>(), 0, 255));
                    }
                };
                readSplat("wall_splat", d.wallSplat);
                readSplat("floor_splat", d.floorSplat);
                readSplat("alt_floor_splat", d.altFloorSplat);
                d.tileset = std::clamp(dj.value("tileset", d.tileset), 0, 4);
                d.cliffType = std::clamp(dj.value("cliff_type", d.cliffType), 0, 3);
                d.enableWater = dj.value("enable_water", d.enableWater);
                d.waterLevel = dj.value("water_level", d.waterLevel);
                auto readCol = [&dj](const char* key, Color4& out) {
                    if (!dj.contains(key) || !dj[key].is_array() || dj[key].size() < 3) return;
                    out.r = dj[key][0].get<float>();
                    out.g = dj[key][1].get<float>();
                    out.b = dj[key][2].get<float>();
                    out.a = dj[key].size() >= 4 ? dj[key][3].get<float>() : 1.0f;
                };
                readCol("water_color", d.waterColor);
                readCol("sky_top_color", d.skyTopColor);
                readCol("fog_color", d.fogColor);
                d.weather = std::clamp(dj.value("weather", d.weather), 0, 3);
                d.startHour = std::clamp(dj.value("start_hour", d.startHour), 0.0f, 24.0f);
                outDungeonThemes->push_back(std::move(d));
            }
        }
        if (outBalance && root.contains("game_balance") && root["game_balance"].is_object()) {
            const auto& bj = root["game_balance"];
            outBalance->hpScalePerLevel = bj.value("hp_scale_per_level", outBalance->hpScalePerLevel);
            outBalance->hpScaleQuadratic = bj.value("hp_scale_quadratic", outBalance->hpScaleQuadratic);
            outBalance->dmgScalePerLevel = bj.value("dmg_scale_per_level", outBalance->dmgScalePerLevel);
            outBalance->armorScalePerLevel = bj.value("armor_scale_per_level", outBalance->armorScalePerLevel);
            outBalance->expScalePerLevel = bj.value("exp_scale_per_level", outBalance->expScalePerLevel);
            outBalance->goldScalePerLevel = bj.value("gold_scale_per_level", outBalance->goldScalePerLevel);
            outBalance->partySizeHpBonus = bj.value("party_size_hp_bonus", outBalance->partySizeHpBonus);
            outBalance->partySizeDmgBonus = bj.value("party_size_dmg_bonus", outBalance->partySizeDmgBonus);
            outBalance->heroicMultiplier = bj.value("heroic_multiplier", outBalance->heroicMultiplier);
            outBalance->mythicMultiplier = bj.value("mythic_multiplier", outBalance->mythicMultiplier);
            outBalance->mythicPlusExpBase = bj.value("mythic_plus_exp_base", outBalance->mythicPlusExpBase);
            outBalance->globalPlayerDmgMult = bj.value("global_player_dmg_mult", outBalance->globalPlayerDmgMult);
            outBalance->globalMonsterDmgMult = bj.value("global_monster_dmg_mult", outBalance->globalMonsterDmgMult);
            outBalance->heroAiDefaultEnabled = bj.value("hero_ai_default_enabled", outBalance->heroAiDefaultEnabled);
            outBalance->heroAiAutoSpendPoints = bj.value("hero_ai_auto_spend_points", outBalance->heroAiAutoSpendPoints);
            outBalance->heroAiAutoEquip = bj.value("hero_ai_auto_equip", outBalance->heroAiAutoEquip);
            outBalance->heroAiAutoUsePotions = bj.value("hero_ai_auto_use_potions", outBalance->heroAiAutoUsePotions);
            outBalance->heroAiAutoLoot = bj.value("hero_ai_auto_loot", outBalance->heroAiAutoLoot);
            outBalance->heroAiAutoDungeon = bj.value("hero_ai_auto_dungeon", outBalance->heroAiAutoDungeon);
            outBalance->heroAiAutoRepair = bj.value("hero_ai_auto_repair", outBalance->heroAiAutoRepair);
            outBalance->heroAiAutoSellUnusable = bj.value("hero_ai_auto_sell_unusable", outBalance->heroAiAutoSellUnusable);
            outBalance->heroAiAutoBuyUpgrades = bj.value("hero_ai_auto_buy_upgrades", outBalance->heroAiAutoBuyUpgrades);
            outBalance->heroAiAutoEnchant = bj.value("hero_ai_auto_enchant", outBalance->heroAiAutoEnchant);
            outBalance->heroAiAutoGem = bj.value("hero_ai_auto_gem", outBalance->heroAiAutoGem);
            outBalance->heroAiAutoGlyph = bj.value("hero_ai_auto_glyph", outBalance->heroAiAutoGlyph);
            outBalance->heroAiAutoMount = bj.value("hero_ai_auto_mount", outBalance->heroAiAutoMount);
            outBalance->heroAiHealPotionHpRatio = bj.value("hero_ai_heal_potion_hp_ratio", outBalance->heroAiHealPotionHpRatio);
            outBalance->heroAiManaPotionRatio = bj.value("hero_ai_mana_potion_ratio", outBalance->heroAiManaPotionRatio);
            outBalance->heroAiLootSearchRadius = bj.value("hero_ai_loot_search_radius", outBalance->heroAiLootSearchRadius);
            outBalance->heroAiDungeonCalmSec = bj.value("hero_ai_dungeon_calm_sec", outBalance->heroAiDungeonCalmSec);
        }
        if (outPvpBalance) {
            *outPvpBalance = PvpBalanceConfig{};
            if (root.contains("pvp_balance") && root["pvp_balance"].is_object()) {
                const auto& pj = root["pvp_balance"];
                outPvpBalance->pvpDamageMult = pj.value("pvp_damage_mult", outPvpBalance->pvpDamageMult);
                outPvpBalance->pvpHealMult = pj.value("pvp_heal_mult", outPvpBalance->pvpHealMult);
                outPvpBalance->pvpCritDamageMult = pj.value("pvp_crit_damage_mult", outPvpBalance->pvpCritDamageMult);
                outPvpBalance->maxResilienceMitigation = pj.value("max_resilience_mitigation", outPvpBalance->maxResilienceMitigation);
                outPvpBalance->maxHardCcSec = pj.value("max_hard_cc_sec", outPvpBalance->maxHardCcSec);
                outPvpBalance->breakOnDamageHpPct = pj.value("break_on_damage_hp_pct", outPvpBalance->breakOnDamageHpPct);
                outPvpBalance->pvpCombatHoldTicks = pj.value("pvp_combat_hold_ticks", outPvpBalance->pvpCombatHoldTicks);
                outPvpBalance->trinketCooldownTicks = pj.value("trinket_cooldown_ticks", outPvpBalance->trinketCooldownTicks);
                outPvpBalance->trinketCcImmunityTicks = pj.value("trinket_cc_immunity_ticks", outPvpBalance->trinketCcImmunityTicks);
                outPvpBalance->dampeningStartSec = pj.value("dampening_start_sec", outPvpBalance->dampeningStartSec);
                outPvpBalance->dampeningStepSec = pj.value("dampening_step_sec", outPvpBalance->dampeningStepSec);
                outPvpBalance->dampeningStepPct = pj.value("dampening_step_pct", outPvpBalance->dampeningStepPct);
                outPvpBalance->shadowSightSpawnSec = pj.value("shadow_sight_spawn_sec", outPvpBalance->shadowSightSpawnSec);
                outPvpBalance->shadowSightIntervalSec = pj.value("shadow_sight_interval_sec", outPvpBalance->shadowSightIntervalSec);
                outPvpBalance->shadowSightDurationSec = pj.value("shadow_sight_duration_sec", outPvpBalance->shadowSightDurationSec);
                outPvpBalance->shadowSightDetectRadius = pj.value("shadow_sight_detect_radius", outPvpBalance->shadowSightDetectRadius);
                outPvpBalance->stealthBaseDetectRadius = pj.value("stealth_base_detect_radius", outPvpBalance->stealthBaseDetectRadius);
                outPvpBalance->arenaPrepTicks = pj.value("arena_prep_ticks", outPvpBalance->arenaPrepTicks);
                outPvpBalance->arenaReadyShortenTicks = pj.value("arena_ready_shorten_ticks", outPvpBalance->arenaReadyShortenTicks);
                outPvpBalance->duelMaxRequestDist = pj.value("duel_max_request_dist", outPvpBalance->duelMaxRequestDist);
                outPvpBalance->duelRadius = pj.value("duel_radius", outPvpBalance->duelRadius);
                outPvpBalance->duelInviteTimeoutTicks = pj.value("duel_invite_timeout_ticks", outPvpBalance->duelInviteTimeoutTicks);
                outPvpBalance->duelCountdownTicks = pj.value("duel_countdown_ticks", outPvpBalance->duelCountdownTicks);
                outPvpBalance->duelOutOfBoundsTicks = pj.value("duel_out_of_bounds_ticks", outPvpBalance->duelOutOfBoundsTicks);
                outPvpBalance->normalizeGearInArena = pj.value("normalize_gear_in_arena", outPvpBalance->normalizeGearInArena);
                outPvpBalance->normalizedArenaLevel = pj.value("normalized_arena_level", outPvpBalance->normalizedArenaLevel);
                outPvpBalance->normalizedItemLevel = pj.value("normalized_item_level", outPvpBalance->normalizedItemLevel);
                outPvpBalance->normalizedArenaResilience = pj.value("normalized_arena_resilience", outPvpBalance->normalizedArenaResilience);
            }
        }
        if (outPvpCustomArena) {
            *outPvpCustomArena = PvpCustomArenaConfig{};
            if (root.contains("pvp_custom_arena") && root["pvp_custom_arena"].is_object()) {
                const auto& aj = root["pvp_custom_arena"];
                outPvpCustomArena->enabled = aj.value("enabled", false);
                outPvpCustomArena->displayName = aj.value("display_name", outPvpCustomArena->displayName);
                outPvpCustomArena->defaultMode = std::clamp(aj.value("default_mode", 0), 0, 2);
                outPvpCustomArena->maxMatchSec = std::clamp(aj.value("max_match_sec", 600), 60, 3600);
                auto readPts = [&aj](const char* key, auto& arr) {
                    if (!aj.contains(key) || !aj[key].is_array()) return;
                    const std::size_t n = std::min(arr.size(), aj[key].size());
                    for (std::size_t i = 0; i < n; ++i) {
                        const auto& pt = aj[key][i];
                        if (pt.is_array() && pt.size() >= 2) {
                            arr[i] = Vec2{pt[0].get<float>(), pt[1].get<float>()};
                        }
                    }
                };
                readPts("team1_spawns", outPvpCustomArena->team1Spawns);
                readPts("team2_spawns", outPvpCustomArena->team2Spawns);
                readPts("shadow_sight_positions", outPvpCustomArena->shadowSightPositions);
                outPvpCustomArena->gateIds.clear();
                if (aj.contains("gate_ids") && aj["gate_ids"].is_array()) {
                    for (const auto& g : aj["gate_ids"]) {
                        if (g.is_string() && !g.get<std::string>().empty()) {
                            outPvpCustomArena->gateIds.push_back(g.get<std::string>());
                        }
                    }
                }
            }
        }
        if (outPvpRewards) {
            *outPvpRewards = PvpRewardConfig{};
            if (root.contains("pvp_rewards") && root["pvp_rewards"].is_object()) {
                const auto& rj = root["pvp_rewards"];
                outPvpRewards->arenaWinHonor = std::max(0, rj.value("arena_win_honor", outPvpRewards->arenaWinHonor));
                outPvpRewards->arenaDrawHonor = std::max(0, rj.value("arena_draw_honor", outPvpRewards->arenaDrawHonor));
                outPvpRewards->arenaLossHonor = std::max(0, rj.value("arena_loss_honor", outPvpRewards->arenaLossHonor));
                outPvpRewards->arenaWinRating = std::clamp(rj.value("arena_win_rating", outPvpRewards->arenaWinRating), 0, 500);
                outPvpRewards->arenaLossRating = std::clamp(rj.value("arena_loss_rating", outPvpRewards->arenaLossRating), -500, 0);
                outPvpRewards->duelWinHonor = std::max(0, rj.value("duel_win_honor", outPvpRewards->duelWinHonor));
                outPvpRewards->duelLossHonor = std::max(0, rj.value("duel_loss_honor", outPvpRewards->duelLossHonor));
                outPvpRewards->customizeCatalog = rj.value("customize_catalog", false);
                outPvpRewards->catalog.clear();
                if (outPvpRewards->customizeCatalog && rj.contains("catalog") && rj["catalog"].is_array()) {
                    for (const auto& ej : rj["catalog"]) {
                        if (!ej.is_object()) continue;
                        PvpRewardEntry e;
                        e.itemId = ej.value("item_id", "");
                        e.setId = ej.value("set_id", "");
                        e.armorClass = static_cast<ArmorClass>(std::clamp(ej.value("armor_class", 4), 0, 4));
                        e.tier = std::clamp(ej.value("tier", 4), 1, 9);
                        e.isWeapon = ej.value("is_weapon", false);
                        e.honorCost = std::max(0, ej.value("honor_cost", 350));
                        e.minRating = std::max(0, ej.value("min_rating", 0));
                        e.minWinsUnlock = std::max(0, ej.value("min_wins_unlock", 0));
                        if (!e.itemId.empty()) outPvpRewards->catalog.push_back(std::move(e));
                    }
                }
                outPvpRewards->customizeMilestones = rj.value("customize_milestones", false);
                outPvpRewards->milestones.clear();
                if (outPvpRewards->customizeMilestones && rj.contains("milestones") && rj["milestones"].is_array()) {
                    for (const auto& mj : rj["milestones"]) {
                        if (!mj.is_object()) continue;
                        PvpMilestoneDef m;
                        m.id = mj.value("id", "");
                        m.titleZh = mj.value("title_zh", "");
                        m.descZh = mj.value("desc_zh", "");
                        m.tier = std::clamp(mj.value("tier", 4), 1, 9);
                        m.grantsWeapon = mj.value("grants_weapon", false);
                        m.reqWins = std::max(0, mj.value("req_wins", 1));
                        m.reqRating = std::max(0, mj.value("req_rating", 0));
                        if (mj.contains("custom_item_ids") && mj["custom_item_ids"].is_array()) {
                            for (const auto& ci : mj["custom_item_ids"]) {
                                if (ci.is_string() && !ci.get<std::string>().empty()) {
                                    m.customItemIds.push_back(ci.get<std::string>());
                                }
                            }
                        }
                        if (!m.id.empty()) outPvpRewards->milestones.push_back(std::move(m));
                    }
                }
            }
        }
        if (outHeroClassCards && root.contains("hero_class_cards") && root["hero_class_cards"].is_array()) {
            for (const auto& cj : root["hero_class_cards"]) {
                if (!cj.is_object()) continue;
                HeroClassCardDef c;
                c.id = cj.value("id", c.id);
                c.modelKind = cj.value("model_kind", c.id);
                c.nameZh = cj.value("name", c.nameZh);
                c.roleTag = cj.value("role_tag", c.roleTag);
                c.resourceTag = cj.value("resource_tag", c.resourceTag);
                c.armorTag = cj.value("armor_tag", c.armorTag);
                c.desc = cj.value("desc", c.desc);
                c.colorHex = cj.value("color", c.colorHex);
                outHeroClassCards->push_back(std::move(c));
            }
        }
        if (outHeroClassKits && root.contains("hero_class_kits") && root["hero_class_kits"].is_array()) {
            for (const auto& kj : root["hero_class_kits"]) {
                if (!kj.is_object()) continue;
                HeroClassKitDef k;
                k.classId = kj.value("class", "");
                if (k.classId.empty()) continue;
                auto readList = [&kj](const char* key, std::vector<std::string>& out) {
                    if (!kj.contains(key) || !kj[key].is_array()) return;
                    out.clear();
                    for (const auto& x : kj[key]) if (x.is_string()) out.push_back(x.get<std::string>());
                };
                readList("abilities", k.abilities);
                readList("items", k.items);
                readList("enchants", k.enchants);
                if (kj.contains("school_resists") && kj["school_resists"].is_array()) {
                    for (const auto& rj : kj["school_resists"]) {
                        if (!rj.is_array() || rj.size() < 2) continue;
                        k.schoolResists.emplace_back(rj[0].get<std::string>(), rj[1].get<float>());
                    }
                }
                outHeroClassKits->push_back(std::move(k));
            }
        }
    } catch (...) {}
}

} // namespace

std::vector<HeroClassCardDef> DefaultHeroClassCards() {
    return {
        {"mage",    "mage",    "法师",   "远程法系爆发",   "法力",        "布甲", "掌控冰霜与烈焰奥秘，擅长暴风雪清场、炎爆斩杀与寒冰屏障保命。", "40C7FF"},
        {"priest",  "priest",  "牧师",   "治疗与暗影控制", "法力",        "布甲", "圣光与暗影双修，兼具苦修弹射、群体驱散、真言术：盾与守护之魂。", "F0F5FF"},
        {"warrior", "warrior", "战士",   "近战冲锋重装",   "怒气",        "板甲", "英勇冲锋先手控场，剑刃风暴持续绞杀，低血量斩杀双倍处决与盾墙承伤。", "E65247"},
        {"rogue",   "rogue",   "盗贼",   "近战隐匿刺杀",   "能量/连击点", "皮甲", "暗影步瞬切后排，肾击控制、消失潜行与暗影斗篷驱散无敌。", "FFDB38"},
        {"warlock", "warlock", "术士",   "邪能召唤与诅咒", "法力",        "布甲", "混乱之箭高额邪能爆发，火焰之雨覆盖战场，天降地狱火砸晕并召唤魔像。", "B85CFF"},
        {"paladin", "paladin", "圣骑士", "圣光战坦与辅助", "法力",        "板甲", "兼具制裁之锤眩晕、复仇之怒爆发、圣疗满血与常驻虔诚护甲光环。", "FFA640"},
        {"druid",   "druid",   "德鲁伊", "自然群控与群疗", "法力",        "皮甲", "纠缠根须定身与台风击退，星辰坠落轰炸、宁静持续群疗并召唤树人。", "40E073"},
        {"shaman",  "shaman",  "萨满",   "元素弹射与团队嗜血", "法力",    "锁甲", "4跳闪电链与熔岩爆裂输出，地震术控场，全队嗜血极速与召唤幽灵狼。", "2EADFF"},
        {"hunter",  "hunter",  "猎人",   "远程游侠与战宠", "集中值",      "锁甲", "瞄准射击与多重箭雨远程压制，冰冻陷阱控场，召唤霜刃战宠与狂野怒火。", "9EE05C"}
    };
}

bool MapProject::loadSchemas(const std::filesystem::path& schemaDir, std::string* outError) {
    if (!objectDb.loadSchemaFile(schemaDir / "object_schema.json", outError)) return false;
    if (!objectDb.loadObjectsFile(schemaDir / "builtin_prototypes.json", true, outError)) return false;
    if (std::filesystem::exists(schemaDir / "class_prototypes.json")) {
        if (!objectDb.loadObjectsFile(schemaDir / "class_prototypes.json", true, outError)) return false;
    }
    if (std::filesystem::exists(schemaDir / "wow_content_pack.json")) {
        if (!objectDb.loadObjectsFile(schemaDir / "wow_content_pack.json", true, outError)) return false;
    }
    if (!apiRegistry.loadFromFile(schemaDir / "trigger_api.json", outError)) return false;
    return true;
}

namespace {
SandboxConfig ClampSandboxConfig(SandboxConfig cfg) {
    cfg.maxMemoryBytes = std::clamp<std::size_t>(cfg.maxMemoryBytes, 1u * 1024u * 1024u, 256u * 1024u * 1024u);
    cfg.maxInstructionsPerResume = std::clamp(cfg.maxInstructionsPerResume, 10000, 10000000);
    cfg.maxEventRecursionDepth = std::clamp(cfg.maxEventRecursionDepth, 4, 256);
    return cfg;
}

SandboxConfig ParseSandboxConfigJson(const json& obj) {
    SandboxConfig cfg;
    if (!obj.is_object()) return cfg;
    if (obj.contains("max_memory_bytes") && obj["max_memory_bytes"].is_number_unsigned()) {
        cfg.maxMemoryBytes = obj["max_memory_bytes"].get<std::size_t>();
    } else if (obj.contains("max_memory_mb") && obj["max_memory_mb"].is_number_integer()) {
        const int64_t mb = std::clamp<int64_t>(obj["max_memory_mb"].get<int64_t>(), 1, 256);
        cfg.maxMemoryBytes = static_cast<std::size_t>(mb) * 1024u * 1024u;
    }
    cfg.maxInstructionsPerResume = obj.value("max_instructions_per_resume", cfg.maxInstructionsPerResume);
    cfg.maxEventRecursionDepth = obj.value("max_event_recursion_depth", cfg.maxEventRecursionDepth);
    return ClampSandboxConfig(cfg);
}

json SerializeSandboxConfigJson(const SandboxConfig& raw) {
    const SandboxConfig cfg = ClampSandboxConfig(raw);
    return {
        {"max_memory_bytes", cfg.maxMemoryBytes},
        {"max_memory_mb", static_cast<int32_t>(cfg.maxMemoryBytes / (1024u * 1024u))},
        {"max_instructions_per_resume", cfg.maxInstructionsPerResume},
        {"max_event_recursion_depth", cfg.maxEventRecursionDepth}
    };
}

void ApplyPlayerSlotsToSim(SimWorld& outSim, const std::vector<PlayerSlotDef>& slots) {
    for (const auto& ps : slots) {
        if (ps.id < 1 || ps.id > 8) continue;
        outSim.setPlayerStartPos(ps.id, ps.startPos);
        outSim.setPlayerHandicap(ps.id, ps.handicapPct);
        outSim.setPlayerRace(ps.id, ps.race);
    }
}

json BuildProjectMetaJson(const MapProject& p) {
    json meta;
    meta["name"] = p.name;
    meta["author"] = p.author;
    meta["description"] = p.description;
    meta["rng_seed"] = p.rngSeed;
    meta["max_players"] = p.maxPlayers;
    meta["team_count"] = p.teamCount;
    meta["starting_gold"] = p.startingGold;
    meta["starting_lumber"] = p.startingLumber;
    meta["victory_condition"] = p.victoryCondition;
    meta["hero_max_level"] = p.heroMaxLevel;
    meta["open_world_hero_max_level"] = p.openWorldHeroMaxLevel;
    meta["max_party_companions"] = p.maxPartyCompanions;
    meta["creep_upgrade_interval_sec"] = p.creepUpgradeIntervalSec;
    meta["starting_skill_points"] = p.startingSkillPoints;
    meta["starting_talent_points"] = p.startingTalentPoints;
    meta["skill_points_per_level"] = p.skillPointsPerLevel;
    meta["talent_points_per_level"] = p.talentPointsPerLevel;
    meta["talent_reset_cost_gold"] = p.talentResetCostGold;
    meta["camera_third_person_distance"] = p.cameraThirdPersonDistance;
    meta["camera_pan_speed"] = p.cameraPanSpeed;
    meta["force_class_hall"] = p.forceClassHall;
    meta["allow_cheats"] = p.allowCheats;
    meta["enable_fog_of_war"] = p.enableFogOfWar;
    meta["show_minimap"] = p.showMinimap;
    meta["dungeon_revive_class"] = p.dungeonReviveClass;
    meta["hd_art_pack_path"] = p.hdArtPackPath;
    meta["sandbox_config"] = SerializeSandboxConfigJson(p.sandboxConfig);
    json slots = json::array();
    for (const auto& ps : p.playerSlots) {
        slots.push_back({
            {"id", ps.id}, {"name", ps.name}, {"color", ps.colorHex}, {"race", ps.race},
            {"team", ps.team}, {"computer", ps.computer}, {"active", ps.active},
            {"sx", ps.startPos.x}, {"sy", ps.startPos.y}, {"handicap", ps.handicapPct}
        });
    }
    meta["player_slots"] = std::move(slots);
    meta["loading_screen"] = p.loadingScreenText;
    meta["loading_image"] = p.loadingScreenImage;
    meta["minimap_image"] = p.minimapImage;
    {
        json visRules = json::object();
        for (const auto& [tag, rows] : p.visualAiRules) {
            json arr = json::array();
            for (const auto& r : rows) {
                arr.push_back({
                    {"cond", r.condType}, {"val", r.condVal}, {"act", r.actionType},
                    {"ability", r.abilityId}, {"takeover", r.takeOver}
                });
            }
            visRules[tag] = std::move(arr);
        }
        meta["visual_ai_rules"] = std::move(visRules);
        json techDis = json::array();
        for (const auto& [pid, protos] : p.techAvailabilityDisabled) {
            techDis.push_back({{"player", pid}, {"protos", protos}});
        }
        meta["tech_availability_disabled"] = std::move(techDis);
    }
    if (p.hasCampaign) {
        meta["campaign"] = json::parse(BuildCampaignJsonText(p.campaign));
    }
    meta["playable_rect"] = {p.playableRect.minX, p.playableRect.minY, p.playableRect.maxX, p.playableRect.maxY};
    meta["camera_bounds"] = {p.cameraBounds.minX, p.cameraBounds.minY, p.cameraBounds.maxX, p.cameraBounds.maxY};
    meta["initial_time"] = p.initialTimeOfDay;
    meta["initial_day_length_sec"] = p.initialDayLengthSec;
    meta["initial_time_paused"] = p.initialTimePaused;
    meta["initial_weather"] = p.initialWeather;
    if (p.hasCustomAlliances) {
        json al = json::array();
        for (int a = 0; a < AllianceMatrix::kMaxPlayers; ++a) {
            for (int b = 0; b < AllianceMatrix::kMaxPlayers; ++b) {
                if (a == b) continue;
                al.push_back({
                    {"a", a}, {"b", b},
                    {"state", static_cast<int>(p.alliances.rel[a][b])},
                    {"vision", p.alliances.sharedVision[a][b]},
                    {"exp_gold", p.alliances.sharedExpGold[a][b]}
                });
            }
        }
        meta["alliances"] = std::move(al);
    }
    return meta;
}
} // namespace

bool MapProject::saveToDirectory(const std::filesystem::path& dir, std::string* outError) const {
    json meta = BuildProjectMetaJson(*this);

    if (!WriteTextFile(dir / "map.json", meta.dump(2)) ||
        !WriteTextFile(dir / "objects.json", objectDb.exportCustomObjectsToJson()) ||
        !WriteTextFile(dir / "terrain.json", terrain.toJson()) ||
        !WriteTextFile(dir / "triggers.json", triggers.toJson()) ||
        !WriteTextFile(dir / "extras.json", SerializeExtrasJson(*this)) ||
        !WriteTextFile(dir / "custom.lua", customLua)) {
        if (outError) *outError = "Failed to write one or more project files to " + dir.string();
        return false;
    }
    if (hasCampaign && !SaveCampaignJson(campaign, dir / "campaign.json", outError)) {
        return false;
    }
    return true;
}

bool MapProject::loadFromDirectory(const std::filesystem::path& dir, const std::filesystem::path& schemaDir, std::string* outError) {
    if (!loadSchemas(schemaDir, outError)) return false;
    try {
        auto meta = json::parse(ReadTextFile(dir / "map.json"));
        name = meta.value("name", "Map");
        author = meta.value("author", "WorldEditor");
        description = meta.value("description", "");
        rngSeed = meta.value("rng_seed", uint64_t{0x57434532303236ULL});
        maxPlayers = meta.value("max_players", 4);
        teamCount = meta.value("team_count", 2);
        startingGold = meta.value("starting_gold", 500);
        startingLumber = meta.value("starting_lumber", 200);
        victoryCondition = meta.value("victory_condition", "defeat_boss");
        heroMaxLevel = meta.value("hero_max_level", 60);
        openWorldHeroMaxLevel = meta.value("open_world_hero_max_level", 40);
        maxPartyCompanions = meta.value("max_party_companions", 4);
        creepUpgradeIntervalSec = meta.value("creep_upgrade_interval_sec", 90);
        startingSkillPoints = meta.value("starting_skill_points", 1);
        startingTalentPoints = meta.value("starting_talent_points", 2);
        skillPointsPerLevel = meta.value("skill_points_per_level", 1);
        talentPointsPerLevel = meta.value("talent_points_per_level", 1);
        talentResetCostGold = meta.value("talent_reset_cost_gold", 0);
        cameraThirdPersonDistance = meta.value("camera_third_person_distance", 10.5f);
        cameraPanSpeed = meta.value("camera_pan_speed", 16.0f);
        forceClassHall = meta.value("force_class_hall", true);
        allowCheats = meta.value("allow_cheats", true);
        enableFogOfWar = meta.value("enable_fog_of_war", true);
        showMinimap = meta.value("show_minimap", true);
        dungeonReviveClass = meta.value("dungeon_revive_class", "paladin");
        hdArtPackPath = meta.value("hd_art_pack_path", "");
        sandboxConfig = meta.contains("sandbox_config")
            ? ParseSandboxConfigJson(meta["sandbox_config"])
            : SandboxConfig{};

        playerSlots.clear();
        if (meta.contains("player_slots")) {
            for (const auto& sj : meta["player_slots"]) {
                PlayerSlotDef ps;
                ps.id = sj.value("id", static_cast<int>(playerSlots.size()) + 1);
                ps.name = sj.value("name", "玩家 " + std::to_string(ps.id));
                ps.colorHex = sj.value("color", "FF3B30");
                ps.race = sj.value("race", "human");
                ps.team = sj.value("team", 1);
                ps.computer = sj.value("computer", false);
                ps.active = sj.value("active", true);
                ps.startPos = {sj.value("sx", 16.0f), sj.value("sy", 16.0f)};
                ps.handicapPct = sj.value("handicap", 100);
                playerSlots.push_back(std::move(ps));
            }
        }
        loadingScreenText = meta.value("loading_screen", "正在载入战场……");
        loadingScreenImage = meta.value("loading_image", "");
        minimapImage = meta.value("minimap_image", std::string{});
        techAvailabilityDisabled.clear();
        auto parseTechDisabled = [](const json& tj, std::map<int32_t, std::vector<std::string>>& out) {
            auto readProtos = [](const json& arr) {
                std::vector<std::string> protos;
                if (arr.is_array()) for (const auto& pj : arr) if (pj.is_string()) protos.push_back(pj.get<std::string>());
                return protos;
            };
            if (tj.is_array()) {
                for (const auto& ej : tj) {
                    if (!ej.is_object() || !ej.contains("protos")) continue;
                    out[ej.value("player", 0)] = readProtos(ej["protos"]);
                }
            } else if (tj.is_object()) {
                for (const auto& [k, arr] : tj.items()) {
                    try { out[std::stoi(k)] = readProtos(arr); } catch (...) {}
                }
            }
        };
        if (meta.contains("tech_availability_disabled")) {
            parseTechDisabled(meta["tech_availability_disabled"], techAvailabilityDisabled);
        }
        visualAiRules.clear();
        if (meta.contains("visual_ai_rules")) {
            const auto& v = meta["visual_ai_rules"];
            auto readRow = [](const json& rj) {
                MapProject::VisualAiRuleRowDef r;
                r.condType = rj.value("cond", 0);
                r.condVal = rj.value("val", 40.0f);
                r.actionType = rj.value("act", 0);
                r.abilityId = rj.value("ability", std::string{});
                r.takeOver = rj.value("takeover", false);
                return r;
            };
            if (v.is_object()) {
                for (const auto& [tag, arr] : v.items()) {
                    if (!arr.is_array()) continue;
                    std::vector<MapProject::VisualAiRuleRowDef> rows;
                    for (const auto& rj : arr) if (rj.is_object()) rows.push_back(readRow(rj));
                    visualAiRules.emplace_back(tag, std::move(rows));
                }
            } else if (v.is_array()) {
                for (const auto& gj : v) {
                    if (!gj.is_object()) continue;
                    std::vector<MapProject::VisualAiRuleRowDef> rows;
                    if (gj.contains("rules") && gj["rules"].is_array()) {
                        for (const auto& rj : gj["rules"]) if (rj.is_object()) rows.push_back(readRow(rj));
                    }
                    visualAiRules.emplace_back(gj.value("tag", std::string{}), std::move(rows));
                }
            }
        }
        hasCampaign = false;
        if (meta.contains("campaign") && meta["campaign"].is_object()) {
            const auto& cj = meta["campaign"];
            CampaignDef cdef;
            cdef.id = cj.value("id", cdef.id);
            cdef.name = cj.value("name", cdef.name);
            cdef.description = cj.value("description", std::string{});
            cdef.startMapIndex = cj.value("start_map_index", 0);
            cdef.allowMapJump = cj.value("allow_map_jump", false);
            cdef.carryHeroLevel = cj.value("carry_hero_level", true);
            cdef.loadingImage = cj.value("loading_image", std::string{});
            cdef.buttonLabel = cj.value("button_label", std::string("进入战役"));
            cdef.packIntoWmap = cj.value("pack_into_wmap", true);
            if (cj.contains("custom_object_data") && cj["custom_object_data"].is_array()) {
                for (const auto& sj : cj["custom_object_data"]) if (sj.is_string()) cdef.customObjectDataJson.push_back(sj.get<std::string>());
            }
            if (cj.contains("maps") && cj["maps"].is_array()) {
                for (const auto& mj2 : cj["maps"]) {
                    if (!mj2.is_object()) continue;
                    CampaignMapEntry m;
                    m.path = mj2.value("path", std::string{});
                    m.name = mj2.value("name", m.path);
                    m.carryHeroes = mj2.value("carry_heroes", true);
                    m.carryItems = mj2.value("carry_items", true);
                    m.carryVariables = mj2.value("carry_variables", std::string{});
                    if (!m.path.empty()) cdef.maps.push_back(std::move(m));
                }
            }
            campaign = std::move(cdef);
            hasCampaign = true;
        }
        auto readRect = [&meta](const char* key) {
            Rect r{0.0f, 0.0f, 0.0f, 0.0f};
            if (meta.contains(key) && meta[key].is_array() && meta[key].size() >= 4) {
                r.minX = meta[key][0].get<float>();
                r.minY = meta[key][1].get<float>();
                r.maxX = meta[key][2].get<float>();
                r.maxY = meta[key][3].get<float>();
            }
            return r;
        };
        playableRect = readRect("playable_rect");
        cameraBounds = readRect("camera_bounds");
        initialTimeOfDay = meta.value("initial_time", 10.0f);
        initialDayLengthSec = std::max(10.0f, meta.value("initial_day_length_sec", 120.0f));
        initialTimePaused = meta.value("initial_time_paused", false);
        initialWeather = meta.value("initial_weather", 0);
        hasCustomAlliances = false;
        alliances.resetDefault();
        if (meta.contains("alliances") && meta["alliances"].is_array()) {
            hasCustomAlliances = true;
            for (const auto& aj : meta["alliances"]) {
                int a = aj.value("a", -1);
                int b = aj.value("b", -1);
                if (a < 0 || a >= AllianceMatrix::kMaxPlayers || b < 0 || b >= AllianceMatrix::kMaxPlayers || a == b) continue;
                int stInt = std::clamp(aj.value("state", 1), 0, 3);
                alliances.rel[a][b] = static_cast<AllianceState>(stInt);
                alliances.sharedVision[a][b] = aj.value("vision", false);
                alliances.sharedExpGold[a][b] = aj.value("exp_gold", false);
            }
        }
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
    if (std::filesystem::exists(dir / "objects.json")) {
        if (!objectDb.loadObjectsFile(dir / "objects.json", false, outError)) return false;
    }
    if (std::filesystem::exists(dir / "terrain.json")) {
        if (!terrain.fromJson(ReadTextFile(dir / "terrain.json"), outError)) return false;
    }
    if (std::filesystem::exists(dir / "triggers.json")) {
        if (!triggers.fromJson(ReadTextFile(dir / "triggers.json"), outError)) return false;
    }
    if (std::filesystem::exists(dir / "custom.lua")) {
        customLua = ReadTextFile(dir / "custom.lua");
    }
    if (std::filesystem::exists(dir / "extras.json")) {
        DeserializeExtrasJson(ReadTextFile(dir / "extras.json"), quests, cinematics, customUiWidgets, navBridges,
                              &dialogues, &interactables, &creepCamps, &bgmZones, &waves, &aiPlayers, &importedAssets,
                              &dungeonThemes, &balance, &heroClassCards, &heroClassKits,
                              &visualAiRules, &techAvailabilityDisabled, &pvpBalance, &pvpCustomArena, &pvpRewards);
    }
    if (std::filesystem::exists(dir / "campaign.json")) {
        CampaignDef loadedCamp;
        if (LoadCampaignJson(loadedCamp, dir / "campaign.json", nullptr)) {
            campaign = std::move(loadedCamp);
            hasCampaign = true;
        }
    }
    return true;
}

MapRules MapProject::toMapRules() const {
    MapRules r;
    r.startingGold = startingGold;
    r.startingLumber = startingLumber;
    r.maxPlayers = maxPlayers;
    r.teamCount = teamCount;
    r.victoryCondition = victoryCondition;
    r.heroMaxLevel = heroMaxLevel;
    r.openWorldHeroMaxLevel = openWorldHeroMaxLevel;
    r.maxPartyCompanions = maxPartyCompanions;
    r.creepUpgradeIntervalSec = creepUpgradeIntervalSec;
    r.startingSkillPoints = startingSkillPoints;
    r.startingTalentPoints = startingTalentPoints;
    r.skillPointsPerLevel = skillPointsPerLevel;
    r.talentPointsPerLevel = talentPointsPerLevel;
    r.talentResetCostGold = talentResetCostGold;
    r.cameraThirdPersonDistance = cameraThirdPersonDistance;
    r.cameraPanSpeed = cameraPanSpeed;
    r.forceClassHall = forceClassHall;
    r.allowCheats = allowCheats;
    r.enableFogOfWar = enableFogOfWar;
    r.showMinimap = showMinimap;
    r.dungeonReviveClass = dungeonReviveClass;
    for (const auto& [pid, protos] : techAvailabilityDisabled) {
        for (const auto& proto : protos) {
            if (!proto.empty()) r.techAvailability[std::to_string(pid) + ":" + proto] = false;
        }
    }
    // Only authored slots define team alliances; auto-generated defaults keep the all-enemy matrix.
    for (const auto& ps : playerSlots) {
        if (ps.id >= 1 && ps.id < 8 && ps.active) r.playerTeam[static_cast<std::size_t>(ps.id)] = static_cast<int8_t>(ps.team);
    }
    return r;
}

std::vector<PlayerSlotDef> MapProject::effectivePlayerSlots() const {
    if (!playerSlots.empty()) return playerSlots;
    std::vector<PlayerSlotDef> out;
    const float w = terrain.worldWidth();
    const float h = terrain.worldHeight();
    const float inset = 6.0f;
    const Vec2 corners[4] = {
        {inset, h - inset},          // bottom-left
        {w - inset, inset},          // top-right
        {inset, inset},              // top-left
        {w - inset, h - inset},      // bottom-right
    };
    const char* colors[4] = {"FF3B30", "2F6BFF", "35C759", "FFCC00"};
    const char* races[4] = {"human", "orc", "undead", "nightelf"};
    for (int i = 0; i < 4; ++i) {
        PlayerSlotDef ps;
        ps.id = i + 1;
        ps.name = "玩家 " + std::to_string(i + 1);
        ps.colorHex = colors[i];
        ps.race = races[i];
        ps.team = 1 + (i % 2); // alternating teams, matching the editor's new-slot convention (P1 vs P2 stay enemies)
        ps.startPos = corners[i];
        out.push_back(std::move(ps));
    }
    return out;
}

void MapProject::ensureDefaultPlayerSlots() {
    if (playerSlots.empty()) playerSlots = effectivePlayerSlots();
}

Rect MapProject::effectivePlayableRect() const {
    if (playableRect.maxX > playableRect.minX + 0.5f && playableRect.maxY > playableRect.minY + 0.5f) return playableRect;
    return Rect{0.0f, 0.0f, terrain.worldWidth(), terrain.worldHeight()};
}

Rect MapProject::effectiveCameraBounds() const {
    if (cameraBounds.maxX > cameraBounds.minX + 0.5f && cameraBounds.maxY > cameraBounds.minY + 0.5f) return cameraBounds;
    return effectivePlayableRect();
}

std::vector<MapValidationIssue> MapProject::validate() const {
    std::vector<MapValidationIssue> issues;
    const float mw = terrain.worldWidth();
    const float mh = terrain.worldHeight();

    if (name.empty()) {
        issues.push_back({ValidationSeverity::Warning, "Map", "地图名称为空", "", -1, {-1, -1}});
    }
    if (maxPlayers < 1 || maxPlayers > 12) {
        issues.push_back({ValidationSeverity::Warning, "Map", "玩家数超出推荐范围 (1-12)", "", -1, {-1, -1}});
    }

    // 0. Player slots, start locations & map bounds
    {
        const auto slots = effectivePlayerSlots();
        std::set<int> usedIds;
        std::set<std::pair<int, int>> usedStartTiles;
        int activeCount = 0;
        for (const auto& ps : slots) {
            if (!usedIds.insert(ps.id).second) {
                issues.push_back({ValidationSeverity::Error, "Player",
                    "玩家槽位 ID 重复: " + std::to_string(ps.id), "", -1, ps.startPos});
            }
            if (!ps.active) continue;
            ++activeCount;
            if (ps.id < 1 || ps.id > 12) {
                issues.push_back({ValidationSeverity::Warning, "Player",
                    "玩家槽位 ID 超出 1-12: " + std::to_string(ps.id), "", -1, ps.startPos});
            }
            if (ps.team < 1 || ps.team > std::max(1, teamCount)) {
                issues.push_back({ValidationSeverity::Warning, "Player",
                    "玩家 " + std::to_string(ps.id) + " 的队伍 " + std::to_string(ps.team) +
                        " 超出队伍数 " + std::to_string(teamCount), "", -1, ps.startPos});
            }
            if (ps.handicapPct < 50 || ps.handicapPct > 100) {
                issues.push_back({ValidationSeverity::Warning, "Player",
                    "玩家 " + std::to_string(ps.id) + " 难度百分比应在 50-100", "", -1, ps.startPos});
            }
            if (ps.startPos.x < 0.0f || ps.startPos.y < 0.0f || ps.startPos.x > mw || ps.startPos.y > mh) {
                issues.push_back({ValidationSeverity::Error, "Player",
                    "玩家 " + std::to_string(ps.id) + " 出生点超出地图边界",
                    "", -1, {std::clamp(ps.startPos.x, 0.0f, mw), std::clamp(ps.startPos.y, 0.0f, mh)}});
            } else if (!terrain.isWorldWalkable(ps.startPos.x, ps.startPos.y)) {
                issues.push_back({ValidationSeverity::Error, "Player",
                    "玩家 " + std::to_string(ps.id) + " 出生点落在不可通行区域",
                    "", -1, ps.startPos});
            }
            const int tx = static_cast<int>(ps.startPos.x / terrain.tileSize());
            const int ty = static_cast<int>(ps.startPos.y / terrain.tileSize());
            if (!usedStartTiles.insert({tx, ty}).second) {
                issues.push_back({ValidationSeverity::Warning, "Player",
                    "多个玩家出生点重叠在同一格 (玩家 " + std::to_string(ps.id) + ")", "", -1, ps.startPos});
            }
        }
        if (activeCount == 0) {
            issues.push_back({ValidationSeverity::Error, "Player", "没有任何启用的玩家槽位", "", -1, {-1, -1}});
        }
        const Rect pr = effectivePlayableRect();
        if (!(pr.maxX > pr.minX + 0.5f && pr.maxY > pr.minY + 0.5f) ||
            pr.minX < 0.0f || pr.minY < 0.0f || pr.maxX > mw || pr.maxY > mh) {
            issues.push_back({ValidationSeverity::Error, "Map", "可玩区域无效或超出地图边界", "", -1, {-1, -1}});
        }
        const Rect cb = effectiveCameraBounds();
        if (!(cb.maxX > cb.minX + 0.5f && cb.maxY > cb.minY + 0.5f) ||
            cb.minX < 0.0f || cb.minY < 0.0f || cb.maxX > mw || cb.maxY > mh) {
            issues.push_back({ValidationSeverity::Error, "Map", "镜头边界无效或超出地图边界", "", -1, {-1, -1}});
        }
        if (initialTimeOfDay < 0.0f || initialTimeOfDay > 24.0f) {
            issues.push_back({ValidationSeverity::Warning, "Map", "初始时间应在 0-24 小时", "", -1, {-1, -1}});
        }
        if (initialWeather < 0 || initialWeather > 3) {
            issues.push_back({ValidationSeverity::Warning, "Map", "初始天气取值应为 0-3", "", -1, {-1, -1}});
        }
    }

    // 1. Validate placed units
    std::set<std::string> dialogueIds;
    for (const auto& d : dialogues) dialogueIds.insert(d.id);
    std::set<std::string> questIds;
    for (const auto& q : quests) questIds.insert(q.id);

    for (int i = 0; i < static_cast<int>(terrain.unitPlacements().size()); ++i) {
        const auto& u = terrain.unitPlacements()[static_cast<std::size_t>(i)];
        if (!objectDb.find(u.protoId)) {
            issues.push_back({ValidationSeverity::Error, "Unit",
                "摆放单位 #" + std::to_string(i + 1) + " 引用了不存在的原型: " + u.protoId,
                u.protoId, i, {u.x, u.y}});
        }
        if (u.x < 0.0f || u.y < 0.0f || u.x > mw || u.y > mh) {
            issues.push_back({ValidationSeverity::Error, "Unit",
                "摆放单位 #" + std::to_string(i + 1) + " (" + u.protoId + ") 超出地图边界",
                u.protoId, i, {std::clamp(u.x, 0.0f, mw), std::clamp(u.y, 0.0f, mh)}});
        }
        if (!u.overrideLootTable.empty() && !objectDb.find(u.overrideLootTable)) {
            issues.push_back({ValidationSeverity::Warning, "Unit",
                "单位 #" + std::to_string(i + 1) + " 的专属掉落表未定义: " + u.overrideLootTable,
                u.overrideLootTable, i, {u.x, u.y}});
        }
        if (!u.dialogueId.empty() && !dialogueIds.contains(u.dialogueId)) {
            issues.push_back({ValidationSeverity::Warning, "Unit",
                "单位 #" + std::to_string(i + 1) + " 绑定的对话树未定义: " + u.dialogueId,
                u.dialogueId, i, {u.x, u.y}});
        }
        if (!u.questGiverId.empty() && !questIds.contains(u.questGiverId)) {
            issues.push_back({ValidationSeverity::Warning, "Unit",
                "单位 #" + std::to_string(i + 1) + " 绑定的任务未定义: " + u.questGiverId,
                u.questGiverId, i, {u.x, u.y}});
        }
    }

    // 2. Validate doodads
    for (int i = 0; i < static_cast<int>(terrain.doodads().size()); ++i) {
        const auto& d = terrain.doodads()[static_cast<std::size_t>(i)];
        if (d.x < 0.0f || d.y < 0.0f || d.x > mw || d.y > mh) {
            issues.push_back({ValidationSeverity::Warning, "Doodad",
                "装饰物 #" + std::to_string(i + 1) + " (" + d.kind + ") 超出地图边界",
                d.kind, i, {std::clamp(d.x, 0.0f, mw), std::clamp(d.y, 0.0f, mh)}});
        }
    }

    // 3. Validate regions
    std::set<std::string> seenRegionIds;
    for (int i = 0; i < static_cast<int>(terrain.regions().size()); ++i) {
        const auto& r = terrain.regions()[static_cast<std::size_t>(i)];
        Vec2 c = r.bounds.center();
        if (r.id.empty()) {
            issues.push_back({ValidationSeverity::Error, "Region",
                "区域 #" + std::to_string(i + 1) + " ID 为空", r.id, i, c});
        } else if (!seenRegionIds.insert(r.id).second) {
            issues.push_back({ValidationSeverity::Error, "Region",
                "存在重复的区域 ID: " + r.id, r.id, i, c});
        }
        if (r.bounds.minX >= r.bounds.maxX || r.bounds.minY >= r.bounds.maxY) {
            issues.push_back({ValidationSeverity::Error, "Region",
                "区域 " + r.id + " 矩形范围无效 (min >= max)", r.id, i, c});
        }
        if (r.bounds.minX < 0.0f || r.bounds.minY < 0.0f || r.bounds.maxX > mw || r.bounds.maxY > mh) {
            issues.push_back({ValidationSeverity::Warning, "Region",
                "区域 " + r.id + " 部分或全部超出地图边界",
                r.id, i, {std::clamp(c.x, 0.0f, mw), std::clamp(c.y, 0.0f, mh)}});
        }
    }

    // 3b. Duplicate ids for ECA triggers / interactables / camera presets.
    // Older editors generated ids from size()+1, which collided after deletions; flag them as pack errors.
    {
        std::set<std::string> seenTriggerIds;
        for (int i = 0; i < static_cast<int>(triggers.triggers.size()); ++i) {
            const auto& td = triggers.triggers[static_cast<std::size_t>(i)];
            if (td.id.empty()) {
                issues.push_back({ValidationSeverity::Error, "Trigger",
                    "触发器 #" + std::to_string(i + 1) + " ID 为空", td.id, i, {-1, -1}});
            } else if (!seenTriggerIds.insert(td.id).second) {
                issues.push_back({ValidationSeverity::Error, "Trigger",
                    "存在重复的触发器 ID: " + td.id, td.id, i, {-1, -1}});
            }
        }
        std::set<std::string> seenInteractableIds;
        for (int i = 0; i < static_cast<int>(interactables.size()); ++i) {
            const auto& inter = interactables[static_cast<std::size_t>(i)];
            if (inter.id.empty()) {
                issues.push_back({ValidationSeverity::Error, "Interactable",
                    "交互物 #" + std::to_string(i + 1) + " ID 为空", inter.id, i, inter.pos});
            } else if (!seenInteractableIds.insert(inter.id).second) {
                issues.push_back({ValidationSeverity::Error, "Interactable",
                    "存在重复的交互物 ID: " + inter.id, inter.id, i, inter.pos});
            }
        }
        std::set<std::string> seenCameraPresetIds;
        const auto& cams = terrain.cameraPresets();
        std::set<std::string> seenUnitTags;
        for (int i = 0; i < static_cast<int>(terrain.unitPlacements().size()); ++i) {
            const auto& up = terrain.unitPlacements()[static_cast<std::size_t>(i)];
            if (!up.instanceTag.empty() && !seenUnitTags.insert(up.instanceTag).second) {
                issues.push_back({ValidationSeverity::Warning, "Unit",
                    "单位 instanceTag 重复（同 tag 多个单位仅首查返回首个）: " + up.instanceTag,
                    up.protoId, i, {up.x, up.y}});
            }
        }
        for (int i = 0; i < static_cast<int>(terrain.waterBodies().size()); ++i) {
            const auto& wb = terrain.waterBodies()[static_cast<std::size_t>(i)];
            if (wb.bounds.minX < 0.0f || wb.bounds.minY < 0.0f || wb.bounds.maxX > mw || wb.bounds.maxY > mh) {
                issues.push_back({ValidationSeverity::Warning, "Water",
                    "局部水体超出地图边界: " + wb.id, wb.id, i, wb.bounds.center()});
            }
        }
        for (int i = 0; i < static_cast<int>(terrain.pointLights().size()); ++i) {
            const auto& pl = terrain.pointLights()[static_cast<std::size_t>(i)];
            if (pl.pos.x < 0.0f || pl.pos.y < 0.0f || pl.pos.x > mw || pl.pos.y > mh) {
                issues.push_back({ValidationSeverity::Warning, "Light",
                    "点光源位置超出地图边界: " + pl.id, pl.id, i, pl.pos});
            }
        }
        for (int i = 0; i < static_cast<int>(cams.size()); ++i) {
            const auto& cp = cams[static_cast<std::size_t>(i)];
            if (cp.id.empty()) {
                issues.push_back({ValidationSeverity::Error, "CameraPreset",
                    "镜头预设 #" + std::to_string(i + 1) + " ID 为空", cp.id, i, {-1, -1}});
            } else if (!seenCameraPresetIds.insert(cp.id).second) {
                issues.push_back({ValidationSeverity::Error, "CameraPreset",
                    "存在重复的镜头预设 ID: " + cp.id, cp.id, i, {-1, -1}});
            }
        }
        auto checkUniqueIds = [&](const char* category, const char* label, const auto& collection, auto getId) {
            std::set<std::string> seen;
            for (int i = 0; i < static_cast<int>(collection.size()); ++i) {
                const auto& item = collection[static_cast<std::size_t>(i)];
                const std::string id = getId(item);
                if (id.empty()) {
                    issues.push_back({ValidationSeverity::Error, category,
                        std::string(label) + " #" + std::to_string(i + 1) + " ID 为空", id, i, {-1, -1}});
                } else if (!seen.insert(id).second) {
                    issues.push_back({ValidationSeverity::Error, category,
                        std::string("存在重复的") + label + " ID: " + id, id, i, {-1, -1}});
                }
            }
        };
        checkUniqueIds("Quest", "任务", quests, [](const QuestDef& q) { return q.id; });
        // 任务引用完整性：前置任务 / 奖励物品 / 目标引用目标
        {
            std::set<std::string> regionIds;
            for (const auto& r : terrain.regions()) regionIds.insert(r.id);
            for (int qi = 0; qi < static_cast<int>(quests.size()); ++qi) {
                const auto& q = quests[static_cast<std::size_t>(qi)];
                if (!q.prereqQuestId.empty() && !questIds.contains(q.prereqQuestId)) {
                    issues.push_back({ValidationSeverity::Warning, "Quest",
                        "任务 " + q.id + " 的前置任务未定义: " + q.prereqQuestId,
                        q.prereqQuestId, qi, {-1, -1}});
                }
                for (const auto& ri : q.rewardItems) {
                    if (!ri.itemId.empty() && !objectDb.find(ri.itemId)) {
                        issues.push_back({ValidationSeverity::Warning, "Quest",
                            "任务 " + q.id + " 的奖励物品未定义: " + ri.itemId,
                            ri.itemId, qi, {-1, -1}});
                    }
                }
                if (!q.rewardRepFaction.empty() && !objectDb.find(q.rewardRepFaction)) {
                    issues.push_back({ValidationSeverity::Warning, "Quest",
                        "任务 " + q.id + " 的奖励声望阵营未定义: " + q.rewardRepFaction,
                        q.rewardRepFaction, qi, {-1, -1}});
                }
                if (q.rewardRepFaction.empty() && q.rewardRepAmount != 0) {
                    issues.push_back({ValidationSeverity::Warning, "Quest",
                        "任务 " + q.id + " 设置了奖励声望数值但未指定声望阵营",
                        q.id, qi, {-1, -1}});
                }
                for (const auto& o : q.objectives) {
                    if (o.targetId.empty()) continue;
                    bool ok = true;
                    switch (o.type) {
                        case QuestObjectiveType::Kill:
                        case QuestObjectiveType::Collect: ok = objectDb.find(o.targetId) != nullptr; break;
                        case QuestObjectiveType::VisitRegion: ok = regionIds.contains(o.targetId); break;
                        case QuestObjectiveType::TalkTo: ok = dialogueIds.contains(o.targetId); break;
                        default: break;
                    }
                    if (!ok) {
                        issues.push_back({ValidationSeverity::Warning, "Quest",
                            "任务 " + q.id + " 的目标引用未定义: " + o.targetId,
                            o.targetId, qi, {-1, -1}});
                    }
                }
            }
        }
        checkUniqueIds("Dialogue", "对话树", dialogues, [](const DialogueTreeDef& d) { return d.id; });
        for (int di = 0; di < static_cast<int>(dialogues.size()); ++di) {
            const auto& d = dialogues[static_cast<std::size_t>(di)];
            std::set<std::string> seenNodeIds;
            for (int ni = 0; ni < static_cast<int>(d.nodes.size()); ++ni) {
                const auto& node = d.nodes[static_cast<std::size_t>(ni)];
                if (node.id.empty()) {
                    issues.push_back({ValidationSeverity::Error, "Dialogue",
                        "对话树 " + d.id + " 的节点 #" + std::to_string(ni + 1) + " ID 为空",
                        node.id, di, {-1, -1}});
                } else if (!seenNodeIds.insert(node.id).second) {
                    issues.push_back({ValidationSeverity::Error, "Dialogue",
                        "对话树 " + d.id + " 存在重复的节点 ID: " + node.id,
                        node.id, di, {-1, -1}});
                }
            }
        }
        checkUniqueIds("Cinematic", "剧情轨道", cinematics, [](const CinematicTrackDef& c) { return c.id; });
        checkUniqueIds("CreepCamp", "野怪营地", creepCamps, [](const CreepCampDef& c) { return c.id; });
        checkUniqueIds("Wave", "刷怪波次", waves, [](const WaveDef& w) { return w.id; });
        checkUniqueIds("UI", "自定义UI控件", customUiWidgets, [](const CustomUiWidgetDef& w) { return w.id; });
    }

    // 4. Validate Creep Camps
    for (int i = 0; i < static_cast<int>(creepCamps.size()); ++i) {
        const auto& cc = creepCamps[static_cast<std::size_t>(i)];
        if (!objectDb.find(cc.protoId)) {
            issues.push_back({ValidationSeverity::Error, "Unit",
                "野怪营地 " + cc.id + " 引用了不存在的单位原型: " + cc.protoId,
                cc.protoId, -1, cc.pos});
        }
    }

    // 4b. Validate Spawn Waves & AI Players
    for (int i = 0; i < static_cast<int>(waves.size()); ++i) {
        const auto& w = waves[static_cast<std::size_t>(i)];
        if (!objectDb.find(w.protoId)) {
            issues.push_back({ValidationSeverity::Error, "Trigger",
                "刷怪波次 " + w.id + " 引用了不存在的单位原型: " + w.protoId,
                w.protoId, -1, w.spawnPos});
        }
        if (w.count <= 0) {
            issues.push_back({ValidationSeverity::Warning, "Trigger",
                "刷怪波次 " + w.id + " 每波数量 <= 0，不会生成任何单位", w.id, -1, w.spawnPos});
        }
    }
    for (int i = 0; i < static_cast<int>(aiPlayers.size()); ++i) {
        const auto& ai = aiPlayers[static_cast<std::size_t>(i)];
        if (ai.player < 2 || ai.player > 7) {
            issues.push_back({ValidationSeverity::Warning, "Trigger",
                "电脑玩家 AI 玩家编号越界(应为 2-7): " + std::to_string(ai.player),
                "ai_player_" + std::to_string(ai.player), i, ai.attackTargetPos});
        }
        for (const auto& u : ai.trainOrder) {
            if (!objectDb.find(u)) {
                issues.push_back({ValidationSeverity::Warning, "Trigger",
                    "电脑玩家 AI 训练列表引用了不存在的单位原型: " + u,
                    u, i, ai.attackTargetPos});
            }
        }
    }

    // 4c. Validate Imported External Assets
    {
        std::set<std::string> seenVirtualPaths;
        for (int i = 0; i < static_cast<int>(importedAssets.size()); ++i) {
            const auto& ia = importedAssets[static_cast<std::size_t>(i)];
            if (!std::filesystem::exists(ia.hostPath)) {
                issues.push_back({ValidationSeverity::Warning, "ObjectDB",
                    "导入的外部资源在本机磁盘上不存在，打包时将被跳过: " + ia.virtualPath,
                    ia.virtualPath, i, {-1.0f, -1.0f}});
            }
            if (!ia.virtualPath.empty() && !seenVirtualPaths.insert(ia.virtualPath).second) {
                issues.push_back({ValidationSeverity::Error, "ObjectDB",
                    "导入资源打包路径重复: " + ia.virtualPath, ia.virtualPath, i, {-1.0f, -1.0f}});
            }
        }
    }

    // 4d. Validate BGM zones, nav bridges, dungeon themes, hero class cards/kits, AI build orders & rules
    {
        std::set<std::string> regionIds;
        for (const auto& r : terrain.regions()) regionIds.insert(r.id);
        for (int i = 0; i < static_cast<int>(bgmZones.size()); ++i) {
            const auto& bz = bgmZones[static_cast<std::size_t>(i)];
            if (!bz.regionId.empty() && !regionIds.contains(bz.regionId)) {
                issues.push_back({ValidationSeverity::Warning, "Map",
                    "BGM 区域引用了不存在的区域: " + bz.regionId, bz.regionId, i, {-1.0f, -1.0f}});
            }
            if (bz.bgmTrack.empty() && bz.playlist.empty()) {
                issues.push_back({ValidationSeverity::Info, "Map",
                    "BGM 区域 " + bz.regionId + " 未配置曲目", bz.regionId, i, {-1.0f, -1.0f}});
            }
        }
        for (int i = 0; i < static_cast<int>(navBridges.size()); ++i) {
            const auto& nb = navBridges[static_cast<std::size_t>(i)];
            const auto inside = [&](const Vec2& p) { return p.x >= 0.0f && p.y >= 0.0f && p.x <= mw && p.y <= mh; };
            if (!inside(nb.fromPos) || !inside(nb.toPos)) {
                issues.push_back({ValidationSeverity::Warning, "Map",
                    "导航桥接端点超出地图边界", "", i, nb.fromPos});
            }
            if (nb.width <= 0.0f) {
                issues.push_back({ValidationSeverity::Warning, "Map", "导航桥接宽度应大于 0", "", i, nb.fromPos});
            }
        }
        for (int i = 0; i < static_cast<int>(dungeonThemes.size()); ++i) {
            const auto& d = dungeonThemes[static_cast<std::size_t>(i)];
            if (d.nameZh.empty()) {
                issues.push_back({ValidationSeverity::Info, "Map",
                    "副本主题 #" + std::to_string(i + 1) + " 未设置名称", "", i, {-1.0f, -1.0f}});
            }
            if (!d.bossProto.empty() && !objectDb.find(d.bossProto)) {
                issues.push_back({ValidationSeverity::Warning, "Map",
                    "副本主题 " + d.nameZh + " 的 Boss 原型不存在: " + d.bossProto, d.bossProto, i, {-1.0f, -1.0f}});
            }
        }
        if (pvpCustomArena.enabled) {
            const auto inside = [&](const Vec2& p) { return p.x >= 0.0f && p.y >= 0.0f && p.x <= mw && p.y <= mh; };
            for (int i = 0; i < 3; ++i) {
                if (!inside(pvpCustomArena.team1Spawns[static_cast<std::size_t>(i)])) {
                    issues.push_back({ValidationSeverity::Warning, "PvP",
                        "自定义竞技场蓝队出生点 #" + std::to_string(i + 1) + " 超出地图边界", "", i, pvpCustomArena.team1Spawns[static_cast<std::size_t>(i)]});
                }
                if (!inside(pvpCustomArena.team2Spawns[static_cast<std::size_t>(i)])) {
                    issues.push_back({ValidationSeverity::Warning, "PvP",
                        "自定义竞技场红队出生点 #" + std::to_string(i + 1) + " 超出地图边界", "", i, pvpCustomArena.team2Spawns[static_cast<std::size_t>(i)]});
                }
            }
            for (int i = 0; i < 2; ++i) {
                if (!inside(pvpCustomArena.shadowSightPositions[static_cast<std::size_t>(i)])) {
                    issues.push_back({ValidationSeverity::Warning, "PvP",
                        "自定义竞技场暗影之眼点位 #" + std::to_string(i + 1) + " 超出地图边界", "", i, pvpCustomArena.shadowSightPositions[static_cast<std::size_t>(i)]});
                }
            }
            std::set<std::string> interIds;
            for (const auto& in : interactables) interIds.insert(in.id);
            for (const auto& gid : pvpCustomArena.gateIds) {
                if (!interIds.contains(gid)) {
                    issues.push_back({ValidationSeverity::Warning, "PvP",
                        "自定义竞技场引用的准备室大门交互物不存在: " + gid, gid, -1, {-1.0f, -1.0f}});
                }
            }
        }
        for (int i = 0; i < static_cast<int>(heroClassCards.size()); ++i) {
            const auto& c = heroClassCards[static_cast<std::size_t>(i)];
            if (c.id.empty()) {
                issues.push_back({ValidationSeverity::Error, "Player",
                    "英雄职业卡片 #" + std::to_string(i + 1) + " ID 为空", "", i, {-1.0f, -1.0f}});
            }
            if (c.modelKind.empty()) {
                issues.push_back({ValidationSeverity::Warning, "Player",
                    "英雄职业卡片 " + c.id + " 未设置模型", c.id, i, {-1.0f, -1.0f}});
            }
        }
        for (int i = 0; i < static_cast<int>(heroClassKits.size()); ++i) {
            const auto& k = heroClassKits[static_cast<std::size_t>(i)];
            if (k.classId.empty()) {
                issues.push_back({ValidationSeverity::Error, "Player",
                    "职业初始套件 #" + std::to_string(i + 1) + " classId 为空", "", i, {-1.0f, -1.0f}});
            }
            for (const auto& it : k.items) {
                if (!it.empty() && !objectDb.find(it)) {
                    issues.push_back({ValidationSeverity::Warning, "Player",
                        "职业 " + k.classId + " 初始装备未定义: " + it, it, i, {-1.0f, -1.0f}});
                }
            }
            for (const auto& ab : k.abilities) {
                if (!ab.empty() && !objectDb.find(ab)) {
                    issues.push_back({ValidationSeverity::Warning, "Player",
                        "职业 " + k.classId + " 初始技能未定义: " + ab, ab, i, {-1.0f, -1.0f}});
                }
            }
        }
        for (int i = 0; i < static_cast<int>(aiPlayers.size()); ++i) {
            const auto& ai = aiPlayers[static_cast<std::size_t>(i)];
            for (const auto& u : ai.buildOrder) {
                if (!u.empty() && !objectDb.find(u)) {
                    issues.push_back({ValidationSeverity::Warning, "Trigger",
                        "电脑玩家 AI 建造序列引用了不存在的建筑原型: " + u, u, i, ai.attackTargetPos});
                }
            }
            for (const auto& w : ai.composition) {
                if (!w.unit.empty() && !objectDb.find(w.unit)) {
                    issues.push_back({ValidationSeverity::Warning, "Trigger",
                        "电脑玩家 AI 配比引用了不存在的单位原型: " + w.unit, w.unit, i, ai.attackTargetPos});
                }
            }
            if (!ai.expandBuilding.empty() && !objectDb.find(ai.expandBuilding)) {
                issues.push_back({ValidationSeverity::Warning, "Trigger",
                    "电脑玩家 AI 扩张建筑未定义: " + ai.expandBuilding, ai.expandBuilding, i, ai.attackTargetPos});
            }
            for (int ri = 0; ri < static_cast<int>(ai.rules.size()); ++ri) {
                const auto& rule = ai.rules[static_cast<std::size_t>(ri)];
                if (!rule.param.empty() && !objectDb.find(rule.param)) {
                    issues.push_back({ValidationSeverity::Warning, "Trigger",
                        "电脑玩家 AI 规则 #" + std::to_string(ri + 1) + " 参数未定义: " + rule.param,
                        rule.param, i, rule.target});
                }
            }
        }
    }

    // 5. Validate ObjectDB ref_type cross-table integrity (custom objects)
    const char* kinds[] = {
        "unit", "ability", "buff", "item", "set", "enchant", "talent", "loot_table", "upgrade",
        "doodad", "destructible", "projectile", "sound", "region", "camera",
        "mount", "faction", "glyph", "rune"
    };
    for (const char* k : kinds) {
        const auto* schema = objectDb.schemaForKind(k);
        if (!schema) continue;
        for (const auto* rec : objectDb.listByKind(k)) {
            if (rec->readOnly) continue;
            if (!rec->baseId.empty() && !objectDb.find(rec->baseId)) {
                issues.push_back({ValidationSeverity::Error, "ObjectDB",
                    "物编对象 " + rec->id + " 的基类不存在: " + rec->baseId, rec->id, -1, {-1, -1}});
            }
            for (const auto& sf : *schema) {
                if (sf.refType == "unit" || sf.refType == "ability" || sf.refType == "buff" ||
                    sf.refType == "item" || sf.refType == "set" || sf.refType == "enchant" ||
                    sf.refType == "loot_table" || sf.refType == "talent" || sf.refType == "upgrade" ||
                    sf.refType == "doodad" || sf.refType == "destructible" || sf.refType == "projectile" ||
                    sf.refType == "sound" || sf.refType == "region" || sf.refType == "camera" ||
                    sf.refType == "mount" || sf.refType == "faction" || sf.refType == "glyph" ||
                    sf.refType == "rune") {
                    auto val = objectDb.resolveField(rec->id, sf.key);
                    if (auto* s = std::get_if<std::string>(&val); s && !s->empty() && !objectDb.find(*s)) {
                        issues.push_back({ValidationSeverity::Error, "ObjectDB",
                            "物编对象 " + rec->id + "." + sf.key + " 引用了不存在的目标: " + *s,
                            rec->id, -1, {-1, -1}});
                    }
                }
                // CSV list fields (no ref_type in the schema) also reference prototypes.
                const bool isCsvRefField =
                    (std::string_view(k) == "unit" && (sf.key == "ability_list" || sf.key == "shop_items" ||
                                                       sf.key == "train_units" || sf.key == "requires_buildings" ||
                                                       sf.key == "requires_upgrades")) ||
                    (std::string_view(k) == "upgrade" && (sf.key == "requires_buildings" || sf.key == "requires_upgrades")) ||
                    (std::string_view(k) == "item" && sf.key == "recipe_inputs") ||
                    (std::string_view(k) == "loot_table" && sf.key == "entries") ||
                    (std::string_view(k) == "talent" && sf.key == "enhance_ability_id");
                if (isCsvRefField) {
                    auto val = objectDb.resolveField(rec->id, sf.key);
                    if (auto* s = std::get_if<std::string>(&val); s && !s->empty()) {
                        std::size_t p = 0;
                        while (p <= s->size()) {
                            std::size_t comma = s->find(',', p);
                            std::string tok = (comma == std::string::npos) ? s->substr(p) : s->substr(p, comma - p);
                            while (!tok.empty() && (tok.front() == ' ' || tok.front() == '	')) tok.erase(tok.begin());
                            while (!tok.empty() && (tok.back() == ' ' || tok.back() == '	')) tok.pop_back();
                            if (!tok.empty() && !objectDb.find(tok)) {
                                issues.push_back({ValidationSeverity::Error, "ObjectDB",
                                    "物编对象 " + rec->id + "." + sf.key + " 引用了不存在的目标: " + tok,
                                    rec->id, -1, {-1, -1}});
                            }
                            if (comma == std::string::npos) break;
                            p = comma + 1;
                        }
                    }
                }
            }
        }
    }

    // 6. Validate ECA triggers & Custom Lua syntax
    auto tr = EcaTranspiler::Transpile(triggers, apiRegistry, "triggers_gen.lua");
    for (const auto& e : tr.errors) {
        issues.push_back({ValidationSeverity::Error, "Trigger", "ECA 转译错误: " + e, "", -1, {-1, -1}});
    }
    for (int i = 0; i < static_cast<int>(triggers.triggers.size()); ++i) {
        const auto& td = triggers.triggers[static_cast<std::size_t>(i)];
        const bool isFunctionTrigger = (td.category == "函数");
        if (td.enabled && td.events.empty() && !isFunctionTrigger) {
            issues.push_back({ValidationSeverity::Warning, "Trigger",
                "触发器 \"" + td.name + "\" 已启用但没有绑定任何事件", td.id, i, {-1, -1}});
        }
        if (td.enabled && td.actions.empty()) {
            issues.push_back({ValidationSeverity::Info, "Trigger",
                "触发器 \"" + td.name + "\" 没有任何动作", td.id, i, {-1, -1}});
        }
    }
    if (!customLua.empty()) {
        int32_t errLine = -1;
        std::string errMsg;
        if (!LuaSandboxVM::CheckSyntax(customLua, "custom.lua", &errLine, &errMsg)) {
            issues.push_back({ValidationSeverity::Error, "Lua",
                "custom.lua 第 " + std::to_string(errLine) + " 行语法错误: " + errMsg,
                "custom.lua", errLine, {-1, -1}});
        }
    }

    return issues;
}

MapProject MapProject::CreateBlankMap(const std::filesystem::path& schemaDir,
                                      const std::string& mapName,
                                      int32_t width,
                                      int32_t height,
                                      int terrainPreset,
                                      int envPreset,
                                      bool addBorderWall) {
    MapProject proj;
    proj.name = mapName.empty() ? "新建自定义地图" : mapName;
    proj.author = "WorldEditor";
    proj.description = "由新建地图向导创建的自定义地图";
    proj.rngSeed = 20261226ULL;
    proj.loadSchemas(schemaDir);
    proj.terrain.resize(width, height);
    if (terrainPreset > 0) {
        proj.terrain.applyTerrainPreset(terrainPreset - 1);
    }
    proj.terrain.applyEnvironmentPreset(envPreset);
    if (addBorderWall) {
        proj.terrain.applyBorderWall(2, 2, true);
    }
    float cx = proj.terrain.worldWidth() * 0.5f;
    float cy = proj.terrain.worldHeight() * 0.5f;
    proj.terrain.regions().push_back({"region.start_p1", "玩家1出生点", {cx - 3.0f, cy - 3.0f, cx + 3.0f, cy + 3.0f}, {0.25f, 0.78f, 1.0f, 0.35f}});
    proj.terrain.unitPlacements().push_back({"unit.base.hero", 1, cx, cy, 0.0f});
    proj.terrain.cameraPresets().push_back({"cam_center", "地图中心视角", {cx, 0.0f, cy}, 22.0f, 0.0f, 0.85f, 0.6f, 1});
    proj.ensureDefaultPlayerSlots();
    if (!proj.playerSlots.empty()) proj.playerSlots.front().startPos = {cx, cy};
    proj.playableRect = {0.0f, 0.0f, proj.terrain.worldWidth(), proj.terrain.worldHeight()};
    proj.cameraBounds = proj.playableRect;

    TriggerDef initT;
    initT.id = "trig_map_init";
    initT.name = "地图初始化";
    initT.category = "初始化";
    initT.events.push_back({"event.map_init", {}});
    StmtNode logAct;
    logAct.nodeId = proj.triggers.allocateNodeId();
    logAct.kind = StmtKind::ActionCall;
    logAct.apiOrVar = "action.log";
    logAct.args = {ExprNode::String("欢迎来到 " + proj.name)};
    initT.actions.push_back(std::move(logAct));
    proj.triggers.triggers.push_back(std::move(initT));
    return proj;
}

MapProject MapProject::CreateDemoTowerDefenseMap(const std::filesystem::path& schemaDir) {
    MapProject proj;
    proj.name = "Azeroth Bastion TD";
    proj.author = "CustomGameEngine";
    proj.rngSeed = 20261225ULL;
    proj.loadSchemas(schemaDir);

    // 1. Derive 3 custom units & 2 multi-level abilities via Prototype -> Delta inheritance
    if (auto* ghoul = proj.objectDb.createDerived("unit.custom.ghoul", "unit.base.melee")) {
        proj.objectDb.setField(ghoul->id, "name_key", std::string("str.unit.creep_ghoul"));
        proj.objectDb.setField(ghoul->id, "model_kind", std::string("ghoul"));
        proj.objectDb.setField(ghoul->id, "color_hex", std::string("#ef4444"));
        proj.objectDb.setField(ghoul->id, "max_hp", 95.0);
        proj.objectDb.setField(ghoul->id, "move_speed", 4.8);
        proj.objectDb.setField(ghoul->id, "bounty_gold", int64_t{15});
        proj.objectDb.setField(ghoul->id, "faction_id", std::string("faction.wow.argent_dawn"));
        proj.objectDb.setField(ghoul->id, "rep_kill_amount", int64_t{100});
    }
    if (auto* ogre = proj.objectDb.createDerived("unit.custom.ogre", "unit.base.melee")) {
        proj.objectDb.setField(ogre->id, "name_key", std::string("str.unit.creep_ogre"));
        proj.objectDb.setField(ogre->id, "model_kind", std::string("ogre"));
        proj.objectDb.setField(ogre->id, "color_hex", std::string("#a855f7"));
        proj.objectDb.setField(ogre->id, "scale", 1.35);
        proj.objectDb.setField(ogre->id, "max_hp", 260.0);
        proj.objectDb.setField(ogre->id, "move_speed", 3.1);
        proj.objectDb.setField(ogre->id, "armor", 6.0);
        proj.objectDb.setField(ogre->id, "bounty_gold", int64_t{35});
        proj.objectDb.setField(ogre->id, "faction_id", std::string("faction.wow.ironforge"));
        proj.objectDb.setField(ogre->id, "rep_kill_amount", int64_t{100});
    }
    if (auto* frostTower = proj.objectDb.createDerived("unit.custom.frost_tower", "unit.base.tower")) {
        proj.objectDb.setField(frostTower->id, "name_key", std::string("str.unit.frost_tower"));
        proj.objectDb.setField(frostTower->id, "model_kind", std::string("frost_tower"));
        proj.objectDb.setField(frostTower->id, "color_hex", std::string("#38bdf8"));
        proj.objectDb.setField(frostTower->id, "attack_damage", 36.0);
        proj.objectDb.setField(frostTower->id, "attack_range", 9.5);
        proj.objectDb.setField(frostTower->id, "attack_cooldown", 0.75);
    }
    if (auto* superNova = proj.objectDb.createDerived("ability.custom.super_nova", "ability.base.frost_nova")) {
        proj.objectDb.setField(superNova->id, "damage", ObjectDatabase::FillArithmetic(90.0, 55.0, 5));
        proj.objectDb.setField(superNova->id, "aoe_radius", 4.5);
    }

// 2. Sculpt a 72x72 Warcraft-style battlefield (~5x the area of the original 32x32 demo):
    //    West creep rift -> rocky mid pass -> east bastion citadel, flanked by a snowy northern
    //    ridge with a warlord canyon arena and a southern pine forest around a spring pond.
    constexpr int kMapW = 72;
    constexpr int kMapH = 72;
    constexpr int kLaneTop = 31;      // main west-east creep lane (dirt road band)
    constexpr int kLaneBottom = 40;
    proj.terrain.resize(kMapW, kMapH);
    proj.ensureDefaultPlayerSlots();
    if (!proj.playerSlots.empty()) {
        // Place Player 1 spawn on the bastion plaza right in front of the Town Hall (65, 36).
        proj.playerSlots[0].startPos = {59.0f, 36.0f};
    }
    proj.playableRect = {0.0f, 0.0f, proj.terrain.worldWidth(), proj.terrain.worldHeight()};
    proj.cameraBounds = proj.playableRect;
    {
        auto& env = proj.terrain.environment();
        env.enableWater = true;
        env.waterLevel = -0.30f;
        env.sunDirection = {0.42f, 0.86f, 0.32f};
        env.fogDensity = 0.0055f;
    }

    auto insideCircle = [](float x, float y, float cx, float cy, float r) {
        const float dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r * r;
    };

    for (int y = 0; y < kMapH; ++y) {
        for (int x = 0; x < kMapW; ++x) {
            const float fx = static_cast<float>(x);
            const float fy = static_cast<float>(y);
            // Default: rolling grass plains
            float h = 0.15f * std::sin(fx * 0.14f) * std::cos(fy * 0.17f)
                    + 0.08f * std::sin(fx * 0.31f + 1.3f) * std::sin(fy * 0.27f);
            std::array<uint8_t, 8> splat{225, 20, 10, 0}; // grass

            const float northEdge = 13.0f + 1.9f * std::sin(fx * 0.29f) + 0.9f * std::cos(fx * 0.13f);
            const float southEdge = 58.0f - 1.7f * std::sin(fx * 0.23f + 0.6f);
            const bool bossCanyon = (x >= 30 && x <= 44);

            if (x <= 1 || x >= kMapW - 2 || y <= 1 || y >= kMapH - 2) {
                // Impassable snowy mountain rim enclosing the whole battlefield
                proj.terrain.setCliffAt(x, y, 2);
                h = 1.55f + 0.18f * std::sin(fx * 0.4f + fy * 0.3f);
                splat = {0, 0, 70, 190};
            } else if (fy < northEdge && !bossCanyon) {
                // Northern snow ridge (raised, snow-capped rock)
                proj.terrain.setCliffAt(x, y, 1);
                h = 0.92f + 0.22f * std::sin(fx * 0.21f) * std::cos(fy * 0.33f);
                splat = {35, 10, 85, 135};
            } else if (fy < northEdge && bossCanyon) {
                // Walkable canyon corridor leading north to the warlord arena
                h = 0.2f + 0.05f * std::sin(fx * 0.42f);
                splat = {35, 120, 100, 5};
            } else if (fy > southEdge) {
                // Southern forested hills
                proj.terrain.setCliffAt(x, y, 1);
                h = 0.6f + 0.16f * std::sin(fx * 0.25f) * std::cos(fy * 0.31f);
                splat = {170, 45, 30, 5};
            }

            // Rocky outcrops framing the mid pass (two stone spurs pinch the lane)
            if (insideCircle(fx, fy, 34.0f, 24.5f, 5.2f) || insideCircle(fx, fy, 34.0f, 46.5f, 5.2f)) {
                proj.terrain.setCliffAt(x, y, 1);
                h = 0.78f + 0.12f * std::sin(fx * 0.6f + fy * 0.4f);
                splat = {10, 25, 200, 10};
            }

            // Main creep lane: trampled dirt road (grass shoulders stay walkable on both sides)
            if (y >= kLaneTop + 1 && y <= kLaneBottom - 1) {
                h = 0.06f + 0.02f * std::sin(fx * 0.5f);
                splat = {25, 215, 20, 0};
            }
            // Dirt trail climbing to the warlord canyon
            if (x >= 36 && x <= 39 && y >= 12 && y <= kLaneTop) {
                h = 0.1f + 0.03f * std::sin(fy * 0.6f);
                splat = {45, 175, 40, 0};
            }
            // Dirt trail into the southern forest camp
            if (x >= 21 && x <= 24 && y >= kLaneBottom && y <= 56) {
                h = 0.12f + 0.03f * std::sin(fy * 0.5f);
                splat = {55, 160, 35, 0};
            }

            // Warlord stone arena in the northern canyon
            if (insideCircle(fx, fy, 37.0f, 8.0f, 6.4f)) {
                h = 0.34f + 0.05f * std::cos(fx * 0.5f);
                splat = {15, 45, 175, 30};
            }
            // Eastern bastion citadel plaza (stone paving + blue-grey rune ring)
            if (insideCircle(fx, fy, 60.0f, 36.0f, 9.5f)) {
                h = 0.18f;
                splat = {20, 45, 195, 0};
            }
            if (insideCircle(fx, fy, 60.0f, 36.0f, 10.6f) && !insideCircle(fx, fy, 60.0f, 36.0f, 9.5f)) {
                h = 0.16f;
                splat = {70, 90, 100, 0};
            }
            // Western creep rift platform (rune circle)
            if (insideCircle(fx, fy, 6.5f, 36.0f, 5.2f)) {
                h = 0.08f;
                splat = {35, 150, 75, 0};
            }
            if (insideCircle(fx, fy, 6.5f, 36.0f, 5.9f) && !insideCircle(fx, fy, 6.5f, 36.0f, 5.2f)) {
                h = 0.1f;
                splat = {40, 60, 150, 0};
            }
            // Southern spring pond: a dell carved into the forest so the global water plane shows.
            // Deep water is impassable, so A* routes around it along the wading shore.
            const float pondD = std::sqrt((fx - 20.0f) * (fx - 20.0f) + (fy - 60.0f) * (fy - 60.0f));
            if (pondD < 8.6f) {
                proj.terrain.setCliffAt(x, y, 0);
                if (pondD < 5.6f) {
                    h = -0.9f + 0.05f * pondD;
                    splat = {30, 150, 40, 0};
                } else {
                    // Wading shore rising out of the water line up to the dell's grass shelf
                    const float t = std::clamp((pondD - 5.6f) / 3.0f, 0.0f, 1.0f);
                    h = -0.62f + 0.68f * t * t;
                    splat = {std::uint8_t(120 - 90 * t), std::uint8_t(140 - 120 * t), 20, 0};
                }
            }

            proj.terrain.setHeightAtTile(x, y, h);
            proj.terrain.setSplatAt(x, y, splat);
        }
    }

    // Regions (spawn rift / mid pass / bastion goal / warlord canyon / southern forest)
    proj.terrain.regions().push_back({"region.spawn", "Creep Spawn Portal", {3.5f, 30.5f, 13.5f, 41.5f}, {0.95f, 0.3f, 0.3f, 0.4f}});
    proj.terrain.regions().push_back({"region.mid", "Rocky Pass", {29.0f, 28.0f, 39.0f, 43.0f}, {0.95f, 0.85f, 0.25f, 0.35f}});
    proj.terrain.regions().push_back({"region.goal", "Bastion Citadel", {55.0f, 26.0f, 70.0f, 46.0f}, {0.25f, 0.75f, 1.0f, 0.4f}});
    proj.terrain.regions().push_back({"region.boss", "Warlord Canyon", {30.0f, 2.0f, 44.0f, 15.5f}, {0.85f, 0.35f, 0.95f, 0.35f}});
    proj.terrain.regions().push_back({"region.forest", "Southern Pine Forest", {10.0f, 47.0f, 40.0f, 57.0f}, {0.35f, 0.9f, 0.45f, 0.30f}});

    // Pre-placed Player 1 defenses & hero (lane chokepoint near the mid pass)
    proj.terrain.unitPlacements().push_back({"unit.custom.frost_tower", 1, 26.0f, 28.2f, 0.0f});
    proj.terrain.unitPlacements().push_back({"unit.custom.frost_tower", 1, 26.0f, 43.8f, 3.14f});
    proj.terrain.unitPlacements().push_back({"unit.base.tower",         1, 31.5f, 28.6f, 0.0f});
    proj.terrain.unitPlacements().push_back({"unit.base.tower",         1, 31.5f, 43.4f, 3.14f});
    proj.terrain.unitPlacements().push_back({"unit.base.hero",          1, 49.0f, 36.0f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.base.melee",         1, 46.0f, 32.6f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.base.ranged",        1, 46.0f, 39.4f, -1.57f});
    // Neutral friendly shops around the bastion plaza
    proj.terrain.unitPlacements().push_back({"unit.npc.goblin_shop",       0, 58.5f, 25.0f, 0.0f});
    proj.terrain.unitPlacements().push_back({"unit.npc.blacksmith",        0, 58.5f, 47.2f, 3.14f});
    proj.terrain.unitPlacements().push_back({"unit.npc.wow_quartermaster", 0, 52.0f, 25.4f, 0.0f});
    proj.terrain.unitPlacements().push_back({"unit.npc.enchanter",         0, 52.0f, 30.2f, 0.0f});
    // RTS base: Town Hall, Barracks, Peasant worker & neutral gold mine
    proj.terrain.unitPlacements().push_back({"unit.base.town_hall",    1, 65.0f, 36.0f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.base.barracks",     1, 55.5f, 52.0f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.base.peasant",      1, 61.5f, 40.2f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.neutral.gold_mine", 0, 67.0f, 48.5f, 0.0f});
    // Wild boss camp guarded by the Ogre Warlord (BossCaster + Leash + Enrage) - auto-respawning
    {
        auto addWild = [&](std::string proto, float x, float y, float facing, float respawnSec) {
            UnitPlacement up;
            up.protoId = std::move(proto);
            up.owner = 2;
            up.x = x;
            up.y = y;
            up.facing = facing;
            up.respawnSec = respawnSec;
            proj.terrain.unitPlacements().push_back(std::move(up));
        };
        addWild("unit.base.boss_warlord", 37.0f, 8.2f, 0.0f, 90.0f);
        addWild("unit.custom.ogre",       33.5f, 10.8f, 0.6f, 45.0f);
        addWild("unit.custom.ogre",       40.5f, 10.8f, -0.6f, 45.0f);
        // Southern forest creep camp
        addWild("unit.custom.ghoul", 27.0f, 53.0f, 1.57f, 25.0f);
        addWild("unit.custom.ghoul", 31.0f, 54.5f, 1.57f, 25.0f);
        addWild("unit.custom.ogre",  28.5f, 51.0f, 1.57f, 40.0f);
    }

    // Camera presets
    proj.terrain.cameraPresets().push_back({"cam_bastion", "要塞主城视角", {58.0f, 0.0f, 36.0f}, 26.0f, 0.0f, 0.82f});
    proj.terrain.cameraPresets().push_back({"cam_pass",    "中部岩石关隘", {34.0f, 0.0f, 36.0f}, 24.0f, 0.35f, 0.80f});
    proj.terrain.cameraPresets().push_back({"cam_boss",    "野区督军营地", {37.0f, 0.0f, 10.5f}, 20.0f, 0.25f, 0.76f});
    proj.terrain.cameraPresets().push_back({"cam_forest",  "南林水晶泉",   {22.0f, 0.0f, 56.0f}, 22.0f, -0.4f, 0.78f});

    // Doodads: dense pine/oak forests, shrubs, ruins, fences, blight & arcane crystals.
    // Layout keeps the lane, plaza and camps clear; every placement is deterministic (fixed LCG).
    {
        uint32_t rng = 0x9E3779B9u;
        auto nextRand = [&rng]() {
            rng = rng * 1664525u + 1013904223u;
            return rng >> 8;
        };
        auto randRange = [&nextRand](float lo, float hi) {
            return lo + (hi - lo) * (static_cast<float>(nextRand()) / 16777216.0f);
        };
        auto blockedSpot = [&](float px, float py) {
            if (py > kLaneTop - 1.6f && py < kLaneBottom + 1.6f) return true;      // road corridor
            if (insideCircle(px, py, 60.0f, 36.0f, 11.5f)) return true;            // citadel plaza
            if (insideCircle(px, py, 6.5f, 36.0f, 7.0f)) return true;              // spawn rift
            if (insideCircle(px, py, 37.0f, 8.0f, 7.6f)) return true;              // boss arena
            if (insideCircle(px, py, 20.0f, 60.0f, 8.2f)) return true;             // pond
            if (insideCircle(px, py, 34.0f, 24.5f, 5.6f)) return true;             // stone spurs
            if (insideCircle(px, py, 34.0f, 46.5f, 5.6f)) return true;
            if (px < 3.0f || px > kMapW - 3.0f || py < 3.0f || py > kMapH - 3.0f) return true;
            if (px >= 35.0f && px <= 40.0f && py >= 12.0f && py <= kLaneTop) return true; // canyon trail
            if (px >= 20.5f && px <= 24.5f && py >= kLaneBottom && py <= 56.5f) return true; // forest trail
            return false;
        };

        // Northern ridge flank + south pine forest belts (south belt is confined to the forest)
        for (int i = 0; i < 40; ++i) {
            const bool north = (i % 2) == 0;
            const float px = north ? randRange(4.0f, 68.0f) : randRange(9.0f, 43.0f);
            const float py = north ? randRange(15.0f, 28.5f) : randRange(46.5f, 57.0f);
            if (blockedSpot(px, py)) continue;
            if (proj.terrain.cliffAt(static_cast<int>(px), static_cast<int>(py)) != 0) continue;
            const float scale = 0.95f + randRange(0.0f, 0.35f);
            proj.terrain.doodads().push_back({"pine_tree", px, py, scale, randRange(0.0f, 6.28f)});
        }
        // Oaks closer to the settlement and inside the southern grove
        for (int i = 0; i < 30; ++i) {
            const float px = (i % 3 == 0) ? randRange(38.0f, 58.0f) : randRange(10.0f, 44.0f);
            const float py = (i % 3 == 0) ? randRange(41.5f, 47.0f) : randRange(47.0f, 56.5f);
            if (blockedSpot(px, py)) continue;
            if (proj.terrain.cliffAt(static_cast<int>(px), static_cast<int>(py)) != 0) continue;
            proj.terrain.doodads().push_back({"oak_tree", px, py, 1.0f + randRange(0.0f, 0.25f), randRange(0.0f, 6.28f)});
        }
        // Deepen the southern grove so the forest region reads as real woodland
        for (int i = 0; i < 22; ++i) {
            const float px = randRange(9.0f, 40.0f);
            const float py = randRange(46.5f, 56.5f);
            if (blockedSpot(px, py)) continue;
            if (proj.terrain.cliffAt(static_cast<int>(px), static_cast<int>(py)) != 0) continue;
            proj.terrain.doodads().push_back({"pine_tree", px, py, 0.95f + randRange(0.0f, 0.3f), randRange(0.0f, 6.28f)});
        }
        // Low shrubs scattered over the grass shoulders
        for (int i = 0; i < 70; ++i) {
            const float px = randRange(4.0f, 68.0f);
            const float py = randRange(15.0f, 57.0f);
            if (blockedSpot(px, py)) continue;
            if (proj.terrain.cliffAt(static_cast<int>(px), static_cast<int>(py)) != 0) continue;
            proj.terrain.doodads().push_back({"bush", px, py, 0.8f + randRange(0.0f, 0.5f), randRange(0.0f, 6.28f)});
        }
        // Blighted dead trees around the western creep rift
        for (int i = 0; i < 16; ++i) {
            const float px = randRange(4.0f, 26.0f);
            const float py = randRange(16.0f, 29.0f);
            if (blockedSpot(px, py)) continue;
            if (proj.terrain.cliffAt(static_cast<int>(px), static_cast<int>(py)) != 0) continue;
            proj.terrain.doodads().push_back({"dead_tree", px, py, 0.9f + randRange(0.0f, 0.3f), randRange(0.0f, 6.28f)});
        }
        // Boulders along the ridge bases and around the pass
        for (int i = 0; i < 34; ++i) {
            const float px = randRange(4.0f, 68.0f);
            const float py = (i % 2 == 0) ? randRange(14.5f, 18.5f) : randRange(56.0f, 58.5f);
            if (blockedSpot(px, py)) continue;
            proj.terrain.doodads().push_back({"rock", px, py, 0.85f + randRange(0.0f, 0.6f), randRange(0.0f, 6.28f)});
        }
        // Arcane crystals: warlord arena rim, waygate and plaza corners
        const float crystalSpots[][2] = {
            {28.5f, 11.0f}, {45.5f, 10.5f}, {37.5f, 2.9f}, {31.0f, 14.0f}, {43.0f, 14.5f},
            {55.0f, 29.6f}, {53.5f, 42.4f}, {66.0f, 30.5f}, {66.5f, 41.5f}, {24.0f, 57.5f},
        };
        int spotIndex = 0;
        for (const auto& spot : crystalSpots) {
            proj.terrain.doodads().push_back({"crystal", spot[0], spot[1],
                                              0.9f + 0.05f * static_cast<float>(spotIndex % 4),
                                              static_cast<float>(spotIndex) * 0.9f});
            ++spotIndex;
        }
        // Mushroom rings in the damp southern forest
        for (int i = 0; i < 26; ++i) {
            const float px = randRange(12.0f, 34.0f);
            const float py = randRange(46.5f, 57.0f);
            if (blockedSpot(px, py)) continue;
            proj.terrain.doodads().push_back({"mushroom", px, py, 0.75f + randRange(0.0f, 0.5f), randRange(0.0f, 6.28f)});
        }
        // Ruined walls lining the old road and the pass entrances
        const float ruinSpots[][2] = {
            {14.0f, 27.0f}, {20.5f, 45.0f}, {30.0f, 21.5f}, {30.5f, 50.0f}, {41.0f, 27.5f},
            {41.5f, 45.0f}, {47.0f, 28.5f}, {47.5f, 44.5f}, {17.0f, 44.0f}, {63.0f, 25.5f},
        };
        int ruinIndex = 0;
        for (const auto& spot : ruinSpots) {
            proj.terrain.doodads().push_back({"ruins_wall", spot[0], spot[1],
                                              0.95f + 0.05f * static_cast<float>(ruinIndex % 3),
                                              static_cast<float>(ruinIndex) * 1.7f});
            ++ruinIndex;
        }
        // Farm fences flanking the road near the bastion approach
        const float fenceSpots[][2] = {
            {44.0f, 29.6f}, {48.0f, 29.6f}, {52.0f, 29.6f}, {56.0f, 29.6f},
            {44.0f, 41.4f}, {48.0f, 41.4f}, {52.0f, 41.4f}, {56.0f, 41.4f},
            {40.0f, 30.4f}, {40.0f, 40.6f}, {60.0f, 27.6f}, {60.0f, 44.4f},
        };
        int fenceIndex = 0;
        for (const auto& spot : fenceSpots) {
            proj.terrain.doodads().push_back({"wood_fence", spot[0], spot[1], 1.0f,
                                              (fenceIndex % 2 == 0) ? 0.0f : 3.14159265f});
            ++fenceIndex;
        }
    }
    // Rebuild walkability once every cliff, pond and decoration center tile is final
    proj.terrain.rebuildWalkabilityFromCliffs();

    // 3. Quests, intro cinematic, FDF-style banner, quest-giver NPC, interactables & creep camps
    proj.quests.push_back({
        "quest.defend_bastion", "主线：守卫艾泽拉斯要塞",
        "指挥英雄、防御塔与兵营部队抵御食尸鬼军团，升级科技并购买神装。",
        true, true, false, false, 350, 200,
        {{"击退敌军并积累战功", 0, 5, false}, {"升级一次锻造科技", 0, 1, false}}
    });
    proj.quests.push_back({
        "quest.slay_warlord", "支线：讨伐食人魔督军",
        "沿中路土道北上，穿过北境峡谷抵达督军石环营地，击败食人魔督军并拾取必掉的传奇双手武器。",
        false, false, false, false, 500, 350,
        {{"击败北部食人魔督军", 0, 1, false, QuestObjectiveType::Kill, "unit.base.boss_warlord"}}
    });
    proj.quests.back().requireTurnIn = true;
    proj.quests.back().rewardItems.push_back({"item.wow.shadowmourne", 1});
    proj.quests.back().rewardRepFaction = "faction.wow.ironforge";
    proj.quests.back().rewardRepAmount = 800;
    proj.quests[0].rewardRepFaction = "faction.wow.ironforge";
    proj.quests[0].rewardRepAmount = 500;

    proj.cinematics.push_back({
        "cin.intro", "开场剧情：艾泽拉斯的警钟",
        {
            {0.0f, {58.0f, 0.0f, 36.0f}, 26.0f, -0.30f, 0.72f, "白银之手指挥官", "警钟敲响了！亡灵食尸鬼正从西部裂隙沿着土道逼近要塞！"},
            {3.5f, {34.0f, 0.0f, 36.0f}, 24.0f,  0.25f, 0.76f, "侦察兵", "中部岩隘已经失守，北境峡谷里还盘踞着食人魔督军！"},
            {7.0f, {52.0f, 0.0f, 36.0f}, 30.0f,  0.00f, 0.82f, "大法师", "英雄已集结，地精商店与兵营已就绪——为了艾泽拉斯！"}
        }
    });

    proj.customUiWidgets.push_back({
        "ui.wave_banner", "panel", "要塞战况：守卫艾泽拉斯防线", 0.74f, 0.14f, 0.24f, 0.055f,
        {0.10f, 0.16f, 0.26f, 0.82f}, 1.0f, true, ""
    });
    proj.customUiWidgets.push_back({
        "ui.btn_recall", "button", "一键回城 (-hg)", 0.74f, 0.205f, 0.12f, 0.042f,
        {0.18f, 0.38f, 0.62f, 0.90f}, 1.0f, true, "Engine.Log('点击自定义回城按钮!')"
    });

    // Quest giver village elder NPC (dialogueId + questGiverId instance overrides)
    {
        UnitPlacement elder;
        elder.protoId = "unit.npc.quest_elder";
        elder.owner = 0;
        elder.x = 54.5f;
        elder.y = 30.5f;
        elder.facing = -1.57f;
        elder.dialogueId = "dlg.elder_intro";
        elder.questGiverId = "quest.slay_warlord";
        proj.terrain.unitPlacements().push_back(std::move(elder));
    }

    // Multi-branch NPC dialogue tree
    {
        DialogueTreeDef dlg;
        dlg.id = "dlg.elder_intro";
        dlg.npcName = "艾泽拉斯长老";
        dlg.startNodeId = "start";
        dlg.nodes.push_back({
            "start", "艾泽拉斯长老",
            "年轻的英雄，北境峡谷的食人魔督军正威胁着要塞！你愿意接受讨伐任务，还是需要补给援助？",
            {
                {"[接取任务] 我愿讨伐北部食人魔督军！", "accepted", 0, "", "", false, "quest.slay_warlord", "", "", 0, "accept_warlord"},
                {"[领取补给] 给我一瓶生命药水 (+50金)", "", 0, "", "", false, "", "", "item.base.potion_hp", 50, "elder_gift"},
                {"[交付任务] 食人魔督军已伏诛！", "", 0, "", "quest.slay_warlord", false, "", "quest.slay_warlord", "", 200, "turnin_warlord"},
                {"稍后再来交谈", "", 0, "", "", false, "", "", "", 0, ""}
            }
        });
        dlg.nodes.push_back({
            "accepted", "艾泽拉斯长老",
            "愿圣光护佑你！要塞西北角有一座古老传送阵，可直抵中路前线，旁边的圣光泉水能随时恢复生命与魔法。",
            {{"出发！", "", 0, "", "", false, "", "", "", 0, ""}}
        });
        proj.dialogues.push_back(std::move(dlg));
    }

    // World interactables: arcane waygate, healing fountain, treasure chest, northern stone gate
    proj.interactables.push_back({"inter.waygate_front", "前线传送阵", InteractableKind::Waygate, {56.0f, 31.0f}, {30.0f, 36.0f}, 1.4f, 9999.0f, 9999.0f, false, true, "", "", 0.0f, 0});
    proj.interactables.push_back({"inter.fountain",      "圣光恢复泉水", InteractableKind::HealingFountain, {50.0f, 43.5f}, {0, 0}, 3.4f, 9999.0f, 9999.0f, false, true, "", "", 35.0f, 0});
    proj.interactables.push_back({"inter.chest_1",       "古老秘宝箱",   InteractableKind::DestructibleChest, {42.0f, 20.0f}, {0, 0}, 1.4f, 180.0f, 180.0f, false, true, "loot.boss.warlord", "", 0.0f, 0});
    proj.interactables.push_back({"inter.north_gate",    "北境石门",     InteractableKind::DestructibleGate, {37.5f, 25.0f}, {0, 0}, 1.5f, 300.0f, 300.0f, false, true, "", "", 0.0f, 0});

    // Neutral hostile creep camp patrolling the southern forest clearing
    proj.creepCamps.push_back({
        "camp.forest_patrol", "南林野怪巡逻营地", "unit.base.melee", 7, {26.0f, 52.0f}, 2, 30.0f, 0.0f,
        {{26.0f, 52.0f}, {33.0f, 52.0f}}, {}, 30, false, 0
    });

    // BGM zones by region
    proj.bgmZones.push_back({"region.goal", "town_peace"});
    proj.bgmZones.push_back({"region.spawn", "battle_epic"});
    proj.bgmZones.push_back({"region.boss", "battle_epic"});

    // 4. Author ECA Visual Triggers (with If / ForLoop / Wait / EventContext!)
    // Trigger 1: Map Initialization (give Hero starter items + drop ground recipe item!)
    {
        TriggerDef t;
        t.id = "trig_init";
        t.name = "地图初始化与英雄开局装备";
        t.category = "游戏流程";
        t.events.push_back({"event.map_init", {}});

        StmtNode s1;
        s1.nodeId = proj.triggers.allocateNodeId();
        s1.kind = StmtKind::ActionCall;
        s1.apiOrVar = "action.log";
        s1.args = {ExprNode::String("艾泽拉斯要塞塔防已启动！拾取地面攻击之爪可与速度之靴自动合成霜之哀伤！")};
        t.actions.push_back(std::move(s1));

        StmtNode s2;
        s2.nodeId = proj.triggers.allocateNodeId();
        s2.kind = StmtKind::ActionCall;
        s2.apiOrVar = "action.floating_text";
        s2.args = {ExprNode::String("守卫要塞！"), ExprNode::Number(58.0), ExprNode::Number(36.0)};
        t.actions.push_back(std::move(s2));

        StmtNode s3;
        s3.nodeId = proj.triggers.allocateNodeId();
        s3.kind = StmtKind::ActionCall;
        s3.apiOrVar = "action.spawn_item";
        s3.args = {ExprNode::String("item.base.claws_attack"), ExprNode::Number(44.0), ExprNode::Number(36.0)};
        t.actions.push_back(std::move(s3));

        StmtNode s4;
        s4.nodeId = proj.triggers.allocateNodeId();
        s4.kind = StmtKind::CustomLua;
        s4.apiOrVar = "local hs = Engine.GetUnitsInRange(49, 36, 8, 1)\nfor _, u in ipairs(hs) do\n  if Engine.GetUnitProtoId(u) == 'unit.base.hero' then\n    Engine.EquipItem(u, 'item.base.sword_1h')\n    Engine.EquipItem(u, 'item.base.shield_off')\n    Engine.EquipItem(u, 'item.base.crusader_helm')\n    Engine.EquipItem(u, 'item.base.crusader_chest')\n    Engine.EnchantSlot(u, 0, 'enchant.base.fiery')\n    Engine.GiveItem(u, 'item.base.potion_hp')\n    Engine.GiveItem(u, 'item.base.greatsword_2h')\n    Engine.GiveItem(u, 'item.base.crusader_legs')\n    Engine.GiveItem(u, 'item.base.crusader_boots')\n  end\nend";
        t.actions.push_back(std::move(s4));

        proj.triggers.triggers.push_back(std::move(t));
    }

    // Trigger 2: Periodic Creep Wave Spawner (ForLoop + CreateUnit + OrderAttackMoveTo + Wait)
    {
        TriggerDef t;
        t.id = "trig_wave_spawn";
        t.name = "定时刷怪波次 (Loop + Wait)";
        t.category = "Spawning";
        t.events.push_back({"event.periodic", {ExprNode::Number(4.5)}});

        StmtNode loop;
        loop.nodeId = proj.triggers.allocateNodeId();
        loop.kind = StmtKind::ForLoop;
        loop.apiOrVar = "i";
        loop.args = {ExprNode::Number(1), ExprNode::Number(3)};

        StmtNode spawn;
        spawn.nodeId = proj.triggers.allocateNodeId();
        spawn.kind = StmtKind::SetVar;
        spawn.apiOrVar = "creep";
        spawn.args = {ExprNode::Call("action.create_unit", {
            ExprNode::Number(2),
            ExprNode::String("unit.custom.ghoul"),
            ExprNode::Number(7.0),
            ExprNode::Binary("+", ExprNode::Number(33.0), ExprNode::Var("i"))
        })};
        loop.thenBody.push_back(std::move(spawn));

        StmtNode order;
        order.nodeId = proj.triggers.allocateNodeId();
        order.kind = StmtKind::ActionCall;
        order.apiOrVar = "action.order_attack_move";
        order.args = {ExprNode::Var("creep"), ExprNode::Number(60.0), ExprNode::Number(36.0)};
        loop.thenBody.push_back(std::move(order));

        StmtNode waitStep;
        waitStep.nodeId = proj.triggers.allocateNodeId();
        waitStep.kind = StmtKind::Wait;
        waitStep.args = {ExprNode::Number(0.35)};
        loop.thenBody.push_back(std::move(waitStep));

        t.actions.push_back(std::move(loop));
        proj.triggers.triggers.push_back(std::move(t));
    }

    // Trigger 3: Enemy Death Bounty & Visual Feedback (IfElse + AddScore + FloatingText)
    {
        TriggerDef t;
        t.id = "trig_death_score";
        t.name = "击杀怪物计分奖励";
        t.category = "Combat";
        t.events.push_back({"event.unit_death", {}});

        StmtNode checkOwner;
        checkOwner.nodeId = proj.triggers.allocateNodeId();
        checkOwner.kind = StmtKind::IfElse;
        checkOwner.condition = ExprNode::Binary("==",
            ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}),
            ExprNode::Number(2));

        StmtNode addSc;
        addSc.nodeId = proj.triggers.allocateNodeId();
        addSc.kind = StmtKind::ActionCall;
        addSc.apiOrVar = "action.add_score";
        addSc.args = {ExprNode::Number(1), ExprNode::Number(10)};
        checkOwner.thenBody.push_back(std::move(addSc));

        StmtNode fx;
        fx.nodeId = proj.triggers.allocateNodeId();
        fx.kind = StmtKind::ActionCall;
        fx.apiOrVar = "action.floating_text";
        fx.args = {
            ExprNode::String("+10 Score"),
            ExprNode::Call("expr.unit_x", {ExprNode::Call("expr.triggering_unit")}),
            ExprNode::Call("expr.unit_y", {ExprNode::Call("expr.triggering_unit")})
        };
        checkOwner.thenBody.push_back(std::move(fx));

        t.actions.push_back(std::move(checkOwner));
        proj.triggers.triggers.push_back(std::move(t));
    }

    // Trigger 4: Citadel Goal Region Breach (IfElse + KillUnit + Penalty)
    {
        TriggerDef t;
        t.id = "trig_goal_leak";
        t.name = "敌人闯入基地警报";
        t.category = "GameFlow";
        t.events.push_back({"event.unit_enter_region", {ExprNode::String("region.goal")}});

        StmtNode checkEnemy;
        checkEnemy.nodeId = proj.triggers.allocateNodeId();
        checkEnemy.kind = StmtKind::IfElse;
        checkEnemy.condition = ExprNode::Binary("==",
            ExprNode::Call("expr.unit_owner", {ExprNode::Call("expr.triggering_unit")}),
            ExprNode::Number(2));

        StmtNode warn;
        warn.nodeId = proj.triggers.allocateNodeId();
        warn.kind = StmtKind::ActionCall;
        warn.apiOrVar = "action.floating_text";
        warn.args = {ExprNode::String("LEAKED! -5"), ExprNode::Number(58.0), ExprNode::Number(36.0)};
        checkEnemy.thenBody.push_back(std::move(warn));

        StmtNode pen;
        pen.nodeId = proj.triggers.allocateNodeId();
        pen.kind = StmtKind::ActionCall;
        pen.apiOrVar = "action.add_score";
        pen.args = {ExprNode::Number(1), ExprNode::Number(-5)};
        checkEnemy.thenBody.push_back(std::move(pen));

        StmtNode kill;
        kill.nodeId = proj.triggers.allocateNodeId();
        kill.kind = StmtKind::ActionCall;
        kill.apiOrVar = "action.kill_unit";
        kill.args = {ExprNode::Call("expr.triggering_unit")};
        checkEnemy.thenBody.push_back(std::move(kill));

        t.actions.push_back(std::move(checkEnemy));
        proj.triggers.triggers.push_back(std::move(t));
    }

    return proj;
}

MapProject MapProject::CreateHdShowcaseDemoMap(const std::filesystem::path& schemaDir) {
    MapProject proj;
    proj.name = "艾泽拉斯高清开放世界 (720×720)";
    proj.author = "WCE HD Art Demo";
    proj.rngSeed = 20261225ULL;
    proj.loadSchemas(schemaDir);

    // 1. Derived HD enemy & tower units explicitly bound to HD GLB model_kinds
    if (auto* ghoul = proj.objectDb.createDerived("unit.custom.ghoul", "unit.base.melee")) {
        proj.objectDb.setField(ghoul->id, "name_key", std::string("str.unit.creep_ghoul"));
        proj.objectDb.setField(ghoul->id, "model_kind", std::string("ghoul"));
        proj.objectDb.setField(ghoul->id, "color_hex", std::string("#ef4444"));
        proj.objectDb.setField(ghoul->id, "max_hp", 130.0);
        proj.objectDb.setField(ghoul->id, "move_speed", 4.4);
        proj.objectDb.setField(ghoul->id, "bounty_gold", int64_t{20});
        proj.objectDb.setField(ghoul->id, "faction_id", std::string("faction.wow.argent_dawn"));
        proj.objectDb.setField(ghoul->id, "rep_kill_amount", int64_t{100});
    }
    if (auto* ogre = proj.objectDb.createDerived("unit.custom.ogre", "unit.base.melee")) {
        proj.objectDb.setField(ogre->id, "name_key", std::string("str.unit.creep_ogre"));
        proj.objectDb.setField(ogre->id, "model_kind", std::string("ogre"));
        proj.objectDb.setField(ogre->id, "color_hex", std::string("#a855f7"));
        proj.objectDb.setField(ogre->id, "scale", 1.38);
        proj.objectDb.setField(ogre->id, "max_hp", 340.0);
        proj.objectDb.setField(ogre->id, "attack_damage", 30.0);
        proj.objectDb.setField(ogre->id, "move_speed", 3.1);
        proj.objectDb.setField(ogre->id, "armor", 7.0);
        proj.objectDb.setField(ogre->id, "ability_list", std::string("ability.base.war_stomp"));
        proj.objectDb.setField(ogre->id, "bounty_gold", int64_t{45});
        proj.objectDb.setField(ogre->id, "faction_id", std::string("faction.wow.ironforge"));
        proj.objectDb.setField(ogre->id, "rep_kill_amount", int64_t{100});
    }
    if (auto* frostTower = proj.objectDb.createDerived("unit.custom.frost_tower", "unit.base.tower")) {
        proj.objectDb.setField(frostTower->id, "name_key", std::string("str.unit.frost_tower"));
        proj.objectDb.setField(frostTower->id, "model_kind", std::string("frost_tower"));
        proj.objectDb.setField(frostTower->id, "color_hex", std::string("#38bdf8"));
        proj.objectDb.setField(frostTower->id, "max_hp", 2400.0);
        proj.objectDb.setField(frostTower->id, "attack_damage", 130.0);
        proj.objectDb.setField(frostTower->id, "attack_range", 17.0);
        proj.objectDb.setField(frostTower->id, "acquire_range", 19.0);
        proj.objectDb.setField(frostTower->id, "sight_range", 22.0);
        proj.objectDb.setField(frostTower->id, "attack_cooldown", 0.65);
    }
    // Dedicated sanctuary guards (stronger than generic footmen, leash around the sanctuary, auto-respawn via placement).
    if (auto* gProto = proj.objectDb.createDerived("unit.custom.sanctuary_guard", "unit.base.melee")) {
        proj.objectDb.setField(gProto->id, "name_key", std::string("str.unit.sanctuary_guard"));
        proj.objectDb.setField(gProto->id, "max_hp", 1600.0);
        proj.objectDb.setField(gProto->id, "armor", 65.0);
        proj.objectDb.setField(gProto->id, "attack_damage", 78.0);
        proj.objectDb.setField(gProto->id, "attack_range", 2.2);
        proj.objectDb.setField(gProto->id, "attack_cooldown", 0.85);
        proj.objectDb.setField(gProto->id, "acquire_range", 13.0);
        proj.objectDb.setField(gProto->id, "sight_range", 16.0);
        proj.objectDb.setField(gProto->id, "move_speed", 3.4);
        proj.objectDb.setField(gProto->id, "unit_rank", std::string("elite"));
        proj.objectDb.setField(gProto->id, "unit_level", 14);
        proj.objectDb.setField(gProto->id, "ai_profile", std::string("guard_leash"));
        proj.objectDb.setField(gProto->id, "leash_range", 26.0);
    }
    if (auto* rProto = proj.objectDb.createDerived("unit.custom.sanctuary_ranger", "unit.base.ranged")) {
        proj.objectDb.setField(rProto->id, "name_key", std::string("str.unit.sanctuary_ranger"));
        proj.objectDb.setField(rProto->id, "max_hp", 1100.0);
        proj.objectDb.setField(rProto->id, "armor", 40.0);
        proj.objectDb.setField(rProto->id, "attack_damage", 88.0);
        proj.objectDb.setField(rProto->id, "attack_range", 13.0);
        proj.objectDb.setField(rProto->id, "attack_cooldown", 1.0);
        proj.objectDb.setField(rProto->id, "acquire_range", 15.0);
        proj.objectDb.setField(rProto->id, "sight_range", 18.0);
        proj.objectDb.setField(rProto->id, "unit_rank", std::string("elite"));
        proj.objectDb.setField(rProto->id, "unit_level", 14);
        proj.objectDb.setField(rProto->id, "ai_profile", std::string("guard_leash"));
        proj.objectDb.setField(rProto->id, "leash_range", 26.0);
    }

    // 2. Sculpt 720x720 (10x side length of legacy 72x72) Expansive 5-Biome Open World!
    constexpr int kMapW = 720;
    constexpr int kMapH = 720;
    constexpr float kCenterX = 360.0f;
    constexpr float kCenterY = 360.0f;
    proj.terrain.resize(kMapW, kMapH);
    proj.ensureDefaultPlayerSlots();
    // Place all 4 player slots on distinct walkable tiles around the Central Sanctuary Plaza (360, 360)
    // so both solo and co-op players hearthstone / exit dungeons back to the central sanctuary.
    static constexpr Vec2 kSanctuarySpawns[4] = {
        {kCenterX,        kCenterY},
        {kCenterX + 3.0f, kCenterY},
        {kCenterX,        kCenterY + 3.0f},
        {kCenterX - 3.0f, kCenterY},
    };
    for (std::size_t i = 0; i < proj.playerSlots.size() && i < 4; ++i) {
        proj.playerSlots[i].startPos = kSanctuarySpawns[i];
    }
    proj.playableRect = {0.0f, 0.0f, proj.terrain.worldWidth(), proj.terrain.worldHeight()};
    proj.cameraBounds = proj.playableRect;
    proj.terrain.environment().enableWater = true;
    proj.terrain.environment().waterLevel = -0.10f;
    proj.terrain.environment().sunDirection = {0.48f, 0.82f, 0.36f};
    proj.terrain.environment().fogDensity = 0.0038f;

    auto insideCircleSq = [](float x, float y, float cx, float cy, float r2) noexcept {
        const float dx = x - cx, dy = y - cy;
        return dx * dx + dy * dy <= r2;
    };
    auto distToSegmentSq = [](float px, float py, float ax, float ay, float bx, float by) noexcept {
        const float vx = bx - ax, vy = by - ay;
        const float wx = px - ax, wy = py - ay;
        const float len2 = vx * vx + vy * vy;
        float t = len2 > 1e-6f ? (wx * vx + wy * vy) / len2 : 0.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        const float dx = wx - t * vx, dy = wy - t * vy;
        return dx * dx + dy * dy;
    };

    // 7 open-world settlements (hub villages, faction outposts & hostile strongholds).
    struct SettlementDef {
        const char* name;
        float x, y, radius, groundH;
        std::array<uint8_t, 8> splat;
        float roadAx, roadAy, roadBx, roadBy; // dirt path from settlement edge to a main road
    };
    static constexpr std::array<SettlementDef, 7> kSettlements{{
        {"闪金镇",       304.0f, 406.0f, 17.0f, 0.20f, {30, 215, 20, 0},   304.0f, 406.0f, 318.0f, 366.0f},
        {"翠林庄园",     308.0f, 570.0f, 16.0f, 0.20f, {40, 200, 20, 0},   308.0f, 570.0f, 322.0f, 515.0f},
        {"北伐军哨站",   130.0f, 416.0f, 18.0f, 0.22f, {35, 185, 45, 0},   130.0f, 416.0f, 130.0f, 368.0f},
        {"血色要塞",     496.0f, 266.0f, 19.0f, 0.34f, {35, 80, 150, 0},   496.0f, 266.0f, 496.0f, 232.0f},
        {"地精贸易港",   582.0f, 462.0f, 17.0f, 0.24f, {40, 175, 40, 0},   582.0f, 462.0f, 562.0f, 366.0f},
        {"霜狼要塞",     432.0f, 152.0f, 18.0f, 0.42f, {20, 45, 80, 110},  432.0f, 152.0f, 372.0f, 229.0f},
        {"暮色遗迹",     648.0f, 278.0f, 15.0f, 0.32f, {25, 85, 170, 0},   648.0f, 278.0f, 572.0f, 366.0f},
    }};
    auto nearSettlement = [&](float fx, float fy, float pad) noexcept {
        for (const auto& s : kSettlements) {
            const float r = s.radius + pad;
            if (insideCircleSq(fx, fy, s.x, s.y, r * r)) return true;
        }
        return false;
    };

    for (int y = 0; y < kMapH; ++y) {
        const float fy = static_cast<float>(y);
        const float riverCenter = 248.0f + 16.0f * std::sin(fy * 0.022f);
        const bool inMainBridge  = (y >= 348 && y <= 372);
        const bool inSouthBridge = (y >= 505 && y <= 525);
        const bool inNorthBridge = (y >= 220 && y <= 238);
        const bool borderY = (y <= 3 || y >= kMapH - 4);
        for (int x = 0; x < kMapW; ++x) {
            if (borderY || x <= 3 || x >= kMapW - 4) {
                proj.terrain.setCliffAt(x, y, 2);
                proj.terrain.setSplatAt(x, y, {0, 0, 120, 135}); // Outer snowy mountain rim
                continue;
            }
            const float fx = static_cast<float>(x);
            float h = 0.0f;
            std::array<uint8_t, 8> sp{225, 20, 10, 0};

            // Biome 1: Northern Frostpeak & Molten Highlands (y < 235)
            if (y < 235) {
                h = 0.55f + 0.42f * std::sin(fx * 0.045f) * std::cos(fy * 0.048f) +
                    0.18f * std::sin(fx * 0.12f + fy * 0.09f);
                if (x < 430) {
                    sp = {10, 35, 90, 120};
                } else {
                    sp = {10, 5, 45, 195};
                }
            } else if (x > 455) {
                // Biome 2: Eastern Scarlet & Fel Highlands
                h = 0.34f + 0.30f * std::sin(fx * 0.05f) * std::cos(fy * 0.055f);
                sp = {85, 110, 40, 0, 20, 0, 0, 0};
            } else if (x < 220) {
                // Biome 3: Western Undead & Stratholme Valley
                h = 0.22f + 0.28f * std::sin(fx * 0.06f) * std::cos(fy * 0.05f);
                sp = {65, 145, 45, 0};
                if (x < 175 && y > 240 && y < 480) {
                    proj.terrain.setBlightAt(x, y, true);
                }
            } else {
                // Biome 4: Central & Southern Elwynn Lush Green Plains (kept above waterLevel=-0.10)
                h = 0.26f + 0.24f * std::sin(fx * 0.048f) * std::cos(fy * 0.048f) +
                    0.10f * std::cos(fx * 0.11f - fy * 0.09f);
                sp = {225, 20, 10, 0};
            }

            // Extra rolling foothills / gullies / micro-relief in open wilds (masked away from roads, water & arenas)
            {
                const float rc = 248.0f + 16.0f * std::sin(fy * 0.022f);
                float wildMask = 1.0f;
                const float roadDist = std::min({
                    std::abs(fy - 360.0f), std::abs(fx - 360.0f),
                    std::abs(fy - 515.0f), std::abs(fy - 229.0f),
                });
                wildMask = std::clamp((roadDist - 9.0f) / 18.0f, 0.0f, 1.0f);
                if (y >= 170 && y <= 685) {
                    wildMask = std::min(wildMask, std::clamp((std::abs(fx - rc) - 9.0f) / 14.0f, 0.0f, 1.0f));
                }
                const float dc = std::sqrt(static_cast<float>(insideCircleSq(fx, fy, kCenterX, kCenterY, 1.0f)));
                wildMask *= std::clamp((dc - 34.0f) / 14.0f, 0.0f, 1.0f);
                const float dl = std::sqrt(static_cast<float>(insideCircleSq(fx, fy, 190.0f, 600.0f, 1.0f)));
                wildMask *= std::clamp((dl - 24.0f) / 12.0f, 0.0f, 1.0f);
                if (nearSettlement(fx, fy, 6.0f)) wildMask = 0.0f;
                const float hill = 1.15f * std::sin(fx * 0.031f + 1.7f) * std::cos(fy * 0.027f - 0.6f) +
                                   0.70f * std::sin(fx * 0.067f + fy * 0.051f) +
                                   0.35f * std::cos(fx * 0.13f - fy * 0.11f);
                h += wildMask * (0.55f + hill);
                // Low-frequency splat mottling so meadows/highlands are not one flat color band
                const float mottle = std::sin(fx * 0.083f + 0.4f) * std::cos(fy * 0.071f - 1.2f) +
                                     0.5f * std::sin(fx * 0.17f - fy * 0.15f);
                if (mottle > 0.65f) {
                    sp[1] = static_cast<uint8_t>(std::min(255, static_cast<int>(sp[1]) + 45));
                    sp[2] = static_cast<uint8_t>(std::max(0, static_cast<int>(sp[2]) - 25));
                } else if (mottle < -0.75f && sp[0] > 30) {
                    sp[0] = static_cast<uint8_t>(sp[0] - 25);
                    sp[3] = static_cast<uint8_t>(std::min(255, static_cast<int>(sp[3]) + 25));
                }
            }

            // Winding Crystal River across west-central valley (3 walkable bridges)
            if (y >= 175 && y <= 680 && !inMainBridge && !inSouthBridge && !inNorthBridge &&
                std::abs(fx - riverCenter) <= 6.5f) {
                h = -0.68f;
                sp = {20, 185, 50, 0};
            }

            // Southern Emerald Forest Lake (center 190, 600, radius 20)
            if (insideCircleSq(fx, fy, 190.0f, 600.0f, 400.0f)) {
                h = -0.65f;
                sp = {20, 180, 55, 0};
            }

            // Main East-West Imperial Highway (y in [353..367], x in [70..625])
            if (y >= 353 && y <= 367 && x >= 70 && x <= 625) {
                h = 0.10f;
                sp = {20, 215, 20, 0};
            }
            // Main North-South Grand Avenue (x in [353..367], y in [95..640])
            if (x >= 353 && x <= 367 && y >= 95 && y <= 640) {
                h = 0.10f;
                sp = {25, 195, 35, 0};
            }
            // Southern Forest Flanking Road across South Bridge (y in [510..520], x in [120..560])
            if (y >= 510 && y <= 520 && x >= 120 && x <= 560) {
                h = 0.10f;
                sp = {30, 205, 20, 0};
            }
            // Northern Highlands Flanking Road across North Bridge (y in [224..234], x in [140..580])
            if (y >= 224 && y <= 234 && x >= 140 && x <= 580) {
                h = 0.25f;
                sp = {20, 140, 65, 30};
            }

            // Central Grand Stone Hero Sanctuary Plaza (center 360,360, radius 26)
            if (insideCircleSq(fx, fy, kCenterX, kCenterY, 676.0f)) {
                h = 0.14f;
                sp = {25, 20, 210, 0};
            }
            // Northern Molten Raid Boss Arena (Ragnaros, center 360,95, radius 22)
            if (insideCircleSq(fx, fy, 360.0f, 95.0f, 484.0f)) {
                h = 0.40f;
                sp = {5, 65, 155, 30};
            }
            // Northeast Icecrown Raid Boss Arena (Lich King, center 570,110, radius 22)
            if (insideCircleSq(fx, fy, 570.0f, 110.0f, 484.0f)) {
                h = 0.45f;
                sp = {0, 10, 115, 130};
            }
            // Eastern Black Temple Fel Arena (Illidan, center 620,360, radius 22)
            if (insideCircleSq(fx, fy, 620.0f, 360.0f, 484.0f)) {
                h = 0.35f;
                sp = {10, 50, 195, 0};
            }
            // Southeast Highland Sunfury Arena (Kael'thas, center 575,555, radius 18)
            if (insideCircleSq(fx, fy, 575.0f, 555.0f, 324.0f)) {
                h = 0.36f;
                sp = {15, 70, 170, 0};
            }
            // Emerald Lake North Shore Tidal Dais (Lady Vashj, center 190,562, radius 15)
            if (insideCircleSq(fx, fy, 190.0f, 562.0f, 225.0f)) {
                h = 0.12f;
                sp = {55, 85, 115, 0};
            }

            // Settlement ground platforms + packed-earth dirt roads linking settlements to highways
            for (const auto& s : kSettlements) {
                const float r2 = s.radius * s.radius;
                if (insideCircleSq(fx, fy, s.x, s.y, r2 * 1.44f)) {
                    const float d = std::sqrt(static_cast<float>(insideCircleSq(fx, fy, s.x, s.y, 1.0f)));
                    const float blend = std::clamp((d - s.radius * 0.85f) / (s.radius * 0.35f), 0.0f, 1.0f);
                    h = h * blend + s.groundH * (1.0f - blend);
                    if (d <= s.radius) {
                        sp = (insideCircleSq(fx, fy, s.x, s.y, 5.5f * 5.5f)) ? s.splat
                                                                              : std::array<uint8_t, 8>{50, 195, 20, 0};
                    }
                }
                if (y >= 175 && y <= 680 && std::abs(fx - riverCenter) < 7.5f && !inMainBridge && !inSouthBridge && !inNorthBridge) {
                    continue; // never bridge-fill riverbed with dirt roads
                }
                const float pr = 2.8f * 2.8f;
                if (distToSegmentSq(fx, fy, s.roadAx, s.roadAy, s.roadBx, s.roadBy) <= pr) {
                    h = s.groundH * 0.65f + 0.06f;
                    sp = {65, 205, 15, 0};
                }
            }

            proj.terrain.setHeightAtTile(x, y, h);
            proj.terrain.setSplatAt(x, y, sp);
        }
    }

    // 3. Scenic HD Doodads (pillars framing Sanctuary/Bridges/Arenas + ~1,100 deterministic forest & highland props)
    auto addPillar = [&](float x, float y, float sc = 1.25f) {
        proj.terrain.doodads().push_back({"pillar", x, y, sc, 0.0f});
    };
    addPillar(342.0f, 342.0f, 1.30f); addPillar(378.0f, 342.0f, 1.30f);
    addPillar(342.0f, 378.0f, 1.30f); addPillar(378.0f, 378.0f, 1.30f);
    addPillar(334.0f, 351.0f, 1.20f); addPillar(334.0f, 369.0f, 1.20f);
    addPillar(386.0f, 351.0f, 1.20f); addPillar(386.0f, 369.0f, 1.20f);
    addPillar(236.0f, 349.0f, 1.20f); addPillar(236.0f, 371.0f, 1.20f);
    addPillar(262.0f, 349.0f, 1.20f); addPillar(262.0f, 371.0f, 1.20f);
    addPillar(346.0f, 116.0f, 1.35f); addPillar(374.0f, 116.0f, 1.35f);
    addPillar(556.0f, 130.0f, 1.35f); addPillar(584.0f, 130.0f, 1.35f);
    addPillar(598.0f, 348.0f, 1.35f); addPillar(598.0f, 372.0f, 1.35f);
    // Settlement entrances: stone arches & pillars framing village gates
    for (const auto& s : kSettlements) {
        const float dx = s.roadBx - s.roadAx, dy = s.roadBy - s.roadAy;
        const float len = std::max(1.0f, std::sqrt(dx * dx + dy * dy));
        const float nx = -dy / len, ny = dx / len;
        const float gx = s.x + (dx / len) * (s.radius - 1.5f);
        const float gy = s.y + (dy / len) * (s.radius - 1.5f);
        proj.terrain.doodads().push_back({"stone_arch", gx, gy, 1.35f, std::atan2(dy, dx)});
        proj.terrain.doodads().push_back({"pillar", gx + nx * 3.2f, gy + ny * 3.2f, 1.1f, 0.0f});
        proj.terrain.doodads().push_back({"pillar", gx - nx * 3.2f, gy - ny * 3.2f, 1.1f, 0.0f});
    }

    {
        uint32_t rng = 0x57434537u;
        auto nextU = [&rng]() {
            rng = rng * 1664525u + 1013904223u;
            return rng >> 8;
        };
        auto randF = [&nextU](float lo, float hi) {
            return lo + (hi - lo) * (static_cast<float>(nextU()) / 16777216.0f);
        };
        auto isClearForDoodad = [&](float px, float py) {
            if (px < 12.0f || px > kMapW - 12.0f || py < 12.0f || py > kMapH - 12.0f) return false;
            if (py >= 344.0f && py <= 376.0f && px >= 60.0f && px <= 635.0f) return false; // E-W road
            if (px >= 344.0f && px <= 376.0f && py >= 85.0f && py <= 650.0f) return false; // N-S road
            if (py >= 502.0f && py <= 528.0f && px >= 110.0f && px <= 570.0f) return false; // South road
            if (py >= 216.0f && py <= 242.0f && px >= 130.0f && px <= 590.0f) return false; // North road
            if (insideCircleSq(px, py, kCenterX, kCenterY, 34.0f * 34.0f)) return false;     // Sanctuary
            if (insideCircleSq(px, py, 360.0f, 95.0f, 28.0f * 28.0f)) return false;        // Ragnaros arena
            if (insideCircleSq(px, py, 570.0f, 110.0f, 28.0f * 28.0f)) return false;       // Lich King arena
            if (insideCircleSq(px, py, 620.0f, 360.0f, 28.0f * 28.0f)) return false;       // Illidan arena
            if (insideCircleSq(px, py, 450.0f, 625.0f, 22.0f * 22.0f)) return false;       // Onyxia lair
            if (insideCircleSq(px, py, 82.0f,  360.0f, 22.0f * 22.0f)) return false;       // Kel'Thuzad altar
            if (insideCircleSq(px, py, 575.0f, 555.0f, 22.0f * 22.0f)) return false;       // Kael'thas arena
            if (insideCircleSq(px, py, 190.0f, 562.0f, 22.0f * 22.0f)) return false;       // Lady Vashj shore
            if (insideCircleSq(px, py, 190.0f, 600.0f, 25.0f * 25.0f)) return false;       // Forest lake
            if (nearSettlement(px, py, 7.5f)) return false;                                 // Town plots
            const float rc = 248.0f + 16.0f * std::sin(py * 0.022f);
            if (py >= 170.0f && py <= 685.0f && std::abs(px - rc) <= 10.5f) {
                return false;
            }
            return true;
        };

        proj.terrain.doodads().reserve(2800);
        for (int i = 0; i < 3800 && proj.terrain.doodads().size() < 2350; ++i) {
            float px = randF(14.0f, kMapW - 14.0f);
            float py = randF(14.0f, kMapH - 14.0f);
            if (!isClearForDoodad(px, py)) continue;
            std::string kind;
            float sc = randF(0.9f, 1.48f);
            const uint32_t r = nextU() % 100u;
            if (py < 235.0f) {
                kind = (r < 34) ? "snowy_pine" : (r < 52) ? "pine_tree" : (r < 64) ? "rock" :
                       (r < 74) ? "ice_spire_cluster" : (r < 83) ? "boulder_cluster" :
                       (r < 90) ? "crystal_cluster_large" : (px > 430 ? "lava_vent" : "charred_tree");
            } else if (px < 220.0f) {
                kind = (r < 30) ? "dead_tree" : (r < 42) ? "charred_tree" : (r < 56) ? "rock" :
                       (r < 70) ? "ruins_wall" : (r < 80) ? "ancient_obelisk" : (r < 90 ? "mushroom" : "bush");
            } else if (px > 455.0f) {
                kind = (r < 26) ? "oak_tree" : (r < 42) ? "autumn_tree" : (r < 56) ? "rock" :
                       (r < 68) ? "ruins_wall" : (r < 80) ? "boulder_cluster" : (r < 90 ? "crystal_cluster_large" : "stone_arch");
            } else {
                kind = (r < 24) ? "oak_tree" : (r < 40) ? "birch_tree" : (r < 50) ? "giant_redwood" :
                       (r < 58) ? "willow_tree" : (r < 68) ? "flower_meadow" : (r < 78) ? "bush" :
                       (r < 86) ? "fallen_log" : (r < 94 ? "rock" : "mushroom");
            }
            proj.terrain.doodads().push_back({std::move(kind), px, py, sc, randF(0.0f, 6.28f)});
        }
        // Reeds along the crystal river banks
        for (int ry = 176; ry <= 678; ry += 5) {
            const float rc = 248.0f + 16.0f * std::sin(static_cast<float>(ry) * 0.022f);
            if ((ry >= 346 && ry <= 374) || (ry >= 503 && ry <= 527) || (ry >= 218 && ry <= 240)) continue;
            proj.terrain.doodads().push_back({"reed_cluster", rc + ((ry % 2) ? 7.3f : -7.3f),
                                              static_cast<float>(ry), 1.1f, static_cast<float>(ry % 6)});
        }
        // Timber palisade fences around neutral settlement perimeters (leaving gate gaps)
        for (const auto& s : kSettlements) {
            const int posts = 28;
            for (int k = 0; k < posts; ++k) {
                if (k % 7 == 0) continue; // 4 gates
                const float ang = (static_cast<float>(k) / posts) * 6.2831853f;
                proj.terrain.doodads().push_back({"wood_fence", s.x + std::cos(ang) * (s.radius + 1.2f),
                                                  s.y + std::sin(ang) * (s.radius + 1.2f), 1.15f, ang});
            }
        }
    }
    proj.terrain.rebuildWalkabilityFromCliffs();

    // 4. Regions (5 Biomes + Outposts + Raid Arenas)
    proj.terrain.regions().push_back({"region.spawn",       "西境亡灵裂隙刷怪口", {282.0f, 348.0f, 312.0f, 372.0f}, {0.95f, 0.25f, 0.25f, 0.35f}});
    proj.terrain.regions().push_back({"region.plaza",       "中央九职业圣殿广场", {334.0f, 334.0f, 386.0f, 386.0f}, {0.25f, 0.78f, 1.0f, 0.28f}});
    proj.terrain.regions().push_back({"region.north_boss",  "北境熔火领主祭坛",   {332.0f, 68.0f,  388.0f, 122.0f}, {1.0f, 0.45f, 0.15f, 0.35f}});
    proj.terrain.regions().push_back({"region.lich_boss",   "冰冠堡垒巫妖王祭坛", {542.0f, 82.0f,  598.0f, 138.0f}, {0.40f, 0.78f, 1.0f, 0.35f}});
    proj.terrain.regions().push_back({"region.fel_boss",    "黑暗神殿伊利丹祭坛", {592.0f, 332.0f, 648.0f, 388.0f}, {0.35f, 0.95f, 0.45f, 0.35f}});
    proj.terrain.regions().push_back({"region.south_boss",  "南境黑龙奥妮克希亚巢穴",{422.0f, 597.0f, 478.0f, 653.0f}, {0.95f, 0.48f, 0.12f, 0.35f}});
    proj.terrain.regions().push_back({"region.west_boss",   "西境克尔苏加德巫妖祭坛",{56.0f,  332.0f, 108.0f, 388.0f}, {0.48f, 0.72f, 1.0f, 0.35f}});
    proj.terrain.regions().push_back({"region.kael_boss",   "东境逐日者凯尔萨斯祭坛",{547.0f, 527.0f, 603.0f, 583.0f}, {1.0f, 0.68f, 0.18f, 0.35f}});
    proj.terrain.regions().push_back({"region.vashj_boss",  "翡翠湖畔瓦斯琪潮汐祭坛",{162.0f, 536.0f, 218.0f, 586.0f}, {0.25f, 0.90f, 0.80f, 0.35f}});
    proj.terrain.regions().push_back({"region.south_camp",  "艾尔文南境森林原野", {240.0f, 405.0f, 480.0f, 670.0f}, {0.35f, 0.88f, 0.45f, 0.24f}});
    proj.terrain.regions().push_back({"region.west_undead", "西境斯坦索姆荒原",   {35.0f,  240.0f, 230.0f, 650.0f}, {0.65f, 0.35f, 0.85f, 0.24f}});
    proj.terrain.regions().push_back({"region.east_highland","东境血色与暮色高地",{440.0f, 240.0f, 680.0f, 650.0f}, {0.95f, 0.62f, 0.25f, 0.24f}});

    // 5. Sanctuary Defenses, Garrison, Neutral Shops & Quest Elder
    auto addDefense = [&](std::string proto, float x, float y, float facing, int32_t startLevel, float respawnSec) {
        UnitPlacement up;
        up.protoId = std::move(proto);
        up.owner = 1;
        up.x = x;
        up.y = y;
        up.facing = facing;
        up.startLevel = startLevel;
        up.respawnSec = respawnSec;
        proj.terrain.unitPlacements().push_back(std::move(up));
    };
    // 4 towers (count preserved for map tests) upgraded via instance level + strong frost tower stats + auto-respawn.
    addDefense("unit.custom.frost_tower", 332.0f, 351.0f, 0.0f, 14, 45.0f);
    addDefense("unit.custom.frost_tower", 332.0f, 369.0f, 3.14f, 14, 45.0f);
    addDefense("unit.base.tower",         320.0f, 350.0f, 0.0f, 22, 45.0f);
    addDefense("unit.base.tower",         320.0f, 370.0f, 3.14f, 22, 45.0f);
    // 8 elite sanctuary guards with auto-respawn instead of fragile basic footmen/archers.
    addDefense("unit.custom.sanctuary_guard",  337.0f, 356.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_guard",  337.0f, 364.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_guard",  344.0f, 353.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_guard",  344.0f, 367.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_ranger", 340.0f, 353.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_ranger", 340.0f, 367.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_ranger", 350.0f, 356.0f, -1.57f, 16, 30.0f);
    addDefense("unit.custom.sanctuary_ranger", 350.0f, 364.0f, -1.57f, 16, 30.0f);

    // Neutral Shops & Quest Elder along the eastern colonnade of the Grand Sanctuary
    proj.terrain.unitPlacements().push_back({"unit.npc.wow_quartermaster", 0, 376.0f, 353.0f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.npc.enchanter",         0, 376.0f, 356.5f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.npc.goblin_shop",       0, 376.0f, 367.0f, -1.57f});
    proj.terrain.unitPlacements().push_back({"unit.npc.quest_elder",       0, 374.0f, 360.0f, -1.57f});

    // 5a-2. Sanctuary outer-ring buildings (blacksmith shop, barracks, farms, arcane sanctum, lumber mill, mage tower)
    auto addBld = [&](std::string proto, int32_t owner, float x, float y, float facing = 0.0f) {
        proj.terrain.unitPlacements().push_back({std::move(proto), owner, x, y, facing});
    };
    addBld("unit.npc.blacksmith",             0, 342.0f, 386.0f, -1.57f);
    addBld("unit.base.barracks",              0, 322.0f, 334.0f, 0.78f);
    addBld("unit.building.arcane_sanctum",    0, 398.0f, 334.0f, -0.78f);
    addBld("unit.building.lumber_mill",       0, 324.0f, 386.0f, 0.78f);
    addBld("unit.base.farm",                  0, 388.0f, 388.0f, 3.14f);
    addBld("unit.base.farm",                  0, 398.0f, 388.0f, 3.14f);
    addBld("unit.building.mage_tower",        0, 386.0f, 316.0f, 3.14f);
    addBld("unit.building.dwarven_hall",      0, 334.0f, 316.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 314.0f, 345.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 314.0f, 375.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 406.0f, 345.0f, 3.14f);
    addBld("unit.building.watchtower",        0, 406.0f, 375.0f, 3.14f);

    // Settlement buildings: each village/outpost gets a keep/hall, barracks/mill, houses, shops & watchtowers.
    // 1) 闪金镇 (Elwynn village) — (304, 406)
    addBld("unit.base.town_hall",             0, 298.0f, 401.0f, 0.78f);
    addBld("unit.base.barracks",              0, 311.0f, 401.0f, -0.78f);
    addBld("unit.npc.blacksmith",             0, 296.0f, 412.0f, 0.0f);
    addBld("unit.base.farm",                  0, 304.0f, 418.0f, 3.14f);
    addBld("unit.base.farm",                  0, 312.0f, 414.0f, -2.35f);
    addBld("unit.base.farm",                  0, 294.0f, 394.0f, 0.78f);
    addBld("unit.building.lumber_mill",       0, 313.0f, 409.0f, -1.57f);
    addBld("unit.building.watchtower",        0, 289.0f, 405.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 305.0f, 390.0f, 1.57f);
    addBld("unit.npc.goblin_shop",            0, 306.0f, 396.0f, 1.57f);

    // 2) 翠林庄园 (Emerald forest estate) — (308, 570)
    addBld("unit.building.dwarven_hall",      0, 302.0f, 565.0f, 0.78f);
    addBld("unit.building.lumber_mill",       0, 315.0f, 565.0f, -0.78f);
    addBld("unit.base.farm",                  0, 298.0f, 577.0f, 0.0f);
    addBld("unit.base.farm",                  0, 307.0f, 581.0f, 3.14f);
    addBld("unit.base.barracks",              0, 316.0f, 576.0f, -1.57f);
    addBld("unit.npc.blacksmith",             0, 302.0f, 573.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 293.0f, 558.0f, 0.78f);
    addBld("unit.building.mage_tower",        0, 321.0f, 558.0f, -0.78f);

    // 3) 北伐军哨站 (Western crusader outpost) — (130, 416)
    addBld("unit.building.castle_keep",       0, 124.0f, 411.0f, 0.0f);
    addBld("unit.base.barracks",              0, 137.0f, 411.0f, 3.14f);
    addBld("unit.base.farm",                  0, 123.0f, 424.0f, -1.57f);
    addBld("unit.base.farm",                  0, 132.0f, 425.0f, -1.57f);
    addBld("unit.npc.blacksmith",             0, 131.0f, 403.0f, 1.57f);
    addBld("unit.npc.wow_quartermaster",      0, 136.0f, 421.0f, -1.57f);
    addBld("unit.npc.enchanter",              0, 136.0f, 415.0f, -1.57f);
    addBld("unit.building.watchtower",        0, 115.0f, 414.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 144.0f, 414.0f, 3.14f);
    addBld("unit.building.arcane_sanctum",    0, 118.0f, 401.0f, 0.78f);

    // 4) 血色要塞 (Scarlet stronghold — hostile walls & mage towers) — (496, 266)
    addBld("unit.building.castle_keep",       7, 491.0f, 261.0f, 0.78f);
    addBld("unit.base.barracks",              7, 504.0f, 261.0f, -0.78f);
    addBld("unit.building.arcane_sanctum",    7, 489.0f, 275.0f, 0.0f);
    addBld("unit.base.farm",                  7, 501.0f, 277.0f, 3.14f);
    addBld("unit.building.mage_tower",        7, 485.0f, 255.0f, 0.78f);
    addBld("unit.building.mage_tower",        7, 510.0f, 272.0f, -2.35f);
    addBld("unit.building.watchtower",        7, 505.0f, 252.0f, 1.57f);

    // 5) 地精贸易港 (Goblin trade hub) — (582, 462)
    addBld("unit.building.goblin_workshop",   0, 576.0f, 457.0f, 0.78f);
    addBld("unit.npc.goblin_shop",            0, 588.0f, 457.0f, -1.57f);
    addBld("unit.npc.blacksmith",             0, 576.0f, 469.0f, 0.0f);
    addBld("unit.base.town_hall",             0, 588.0f, 469.0f, -2.35f);
    addBld("unit.building.lumber_mill",       0, 569.0f, 464.0f, 0.0f);
    addBld("unit.base.farm",                  0, 583.0f, 474.0f, 3.14f);
    addBld("unit.building.watchtower",        0, 568.0f, 451.0f, 0.78f);
    addBld("unit.building.watchtower",        0, 596.0f, 451.0f, -0.78f);

    // 6) 霜狼要塞 (Frostwolf fortress in northern snowfield) — (432, 152)
    addBld("unit.building.frost_citadel",     0, 426.0f, 147.0f, 0.78f);
    addBld("unit.building.dwarven_hall",      0, 439.0f, 147.0f, -0.78f);
    addBld("unit.base.barracks",              0, 424.0f, 160.0f, 0.0f);
    addBld("unit.building.lumber_mill",       0, 440.0f, 160.0f, 3.14f);
    addBld("unit.npc.blacksmith",             0, 432.0f, 142.0f, 1.57f);
    addBld("unit.building.watchtower",        0, 416.0f, 152.0f, 0.0f);
    addBld("unit.building.watchtower",        0, 448.0f, 152.0f, 3.14f);

    // 7) 暮色遗迹 (Twilight ruins with arcane spires & ruined keep) — (648, 278)
    addBld("unit.building.arcane_sanctum",    7, 643.0f, 273.0f, 0.78f);
    addBld("unit.building.mage_tower",        7, 655.0f, 273.0f, -0.78f);
    addBld("unit.building.mage_tower",        7, 643.0f, 285.0f, 0.0f);
    addBld("unit.building.castle_keep",       7, 655.0f, 286.0f, -2.35f);
    addBld("unit.building.watchtower",        7, 636.0f, 278.0f, 0.0f);
    // 5b. Abundant Auto-Respawning Wild Monsters, Elites, World Bosses & 36 Creep Camps across 720x720!
    auto snapDryWalkable = [&](Vec2 p) -> Vec2 {
        const float waterLv = proj.terrain.environment().waterLevel;
        if (proj.terrain.isWorldWalkable(p.x, p.y) && proj.terrain.sampleHeight(p.x, p.y) >= waterLv) {
            return p;
        }
        const float ts = proj.terrain.tileSize();
        const int32_t cx = std::clamp(static_cast<int32_t>(std::floor(p.x / ts)), 0, proj.terrain.width() - 1);
        const int32_t cy = std::clamp(static_cast<int32_t>(std::floor(p.y / ts)), 0, proj.terrain.height() - 1);
        Vec2 best = proj.terrain.findNearestWalkable(p, 8, nullptr);
        float bestD2 = 1e30f;
        for (int32_t r = 1; r <= 8; ++r) {
            for (int32_t dy = -r; dy <= r; ++dy) {
                for (int32_t dx = -r; dx <= r; ++dx) {
                    if (std::abs(dx) != r && std::abs(dy) != r) continue;
                    const int32_t tx = cx + dx, ty = cy + dy;
                    if (!proj.terrain.inBounds(tx, ty)) continue;
                    const Vec2 cand{(tx + 0.5f) * ts, (ty + 0.5f) * ts};
                    if (!proj.terrain.isWorldWalkable(cand.x, cand.y)) continue;
                    if (proj.terrain.sampleHeight(cand.x, cand.y) < waterLv) continue;
                    const float d2 = Vec2::distanceSq(cand, p);
                    if (d2 < bestD2) { bestD2 = d2; best = cand; }
                }
            }
            if (bestD2 < 1e29f) break;
        }
        return best;
    };

    auto addWildUnit = [&](std::string proto, float x, float y, float facing, float respawnSec,
                           std::string lootOverride = "", std::vector<Vec2> patrol = {}) {
        const Vec2 sp = snapDryWalkable({x, y});
        UnitPlacement up;
        up.protoId = std::move(proto);
        up.owner = 2;
        up.x = sp.x;
        up.y = sp.y;
        up.facing = facing;
        up.respawnSec = respawnSec;
        up.overrideLootTable = std::move(lootOverride);
        for (auto& wp : patrol) wp = snapDryWalkable(wp);
        up.patrolWaypoints = std::move(patrol);
        proj.terrain.unitPlacements().push_back(std::move(up));
    };

    auto addCamp = [&](std::string id, std::string name, std::string proto,
                       float x, float y, int32_t maxAlive, float respawnSec,
                       float patrolDx = 0.0f, float patrolDy = 0.0f) {
        const Vec2 basePos = snapDryWalkable({x, y});
        CreepCampDef cc;
        cc.id = std::move(id);
        cc.name = std::move(name);
        cc.protoId = std::move(proto);
        cc.owner = 7; // Neutral Hostile wild monsters
        cc.pos = basePos;
        cc.maxAlive = maxAlive;
        cc.respawnSec = respawnSec;
        cc.triggerProximity = 0.0f;
        if (std::abs(patrolDx) > 0.1f || std::abs(patrolDy) > 0.1f) {
            const Vec2 endPos = snapDryWalkable({x + patrolDx, y + patrolDy});
            cc.patrolWaypoints = {basePos, endPos};
        }
        proj.creepCamps.push_back(std::move(cc));
    };

    // --- Ring 1: Immediate Starter Grinding Grounds right outside Central Sanctuary (Mixed Melee + Ranged + Caster Packs) ---
    // South Gate: Ghoul + Ogre bruiser + Scarlet Arcanist caster (preserves (354,404) ghoul anchor for tests)
    addWildUnit("unit.custom.ghoul",           354.0f, 404.0f, 0.0f, 20.0f);
    addWildUnit("unit.dgn.scarlet_zealot",     366.0f, 404.0f, 0.0f, 22.0f);
    addWildUnit("unit.dgn.scarlet_arcanist",   360.0f, 412.0f, 0.0f, 26.0f);
    addWildUnit("unit.custom.ogre",            360.0f, 420.0f, 0.0f, 30.0f);

    // East Gate: Scarlet Vanguard (Zealot + Arcanist + Paladin support)
    addWildUnit("unit.dgn.scarlet_zealot",     404.0f, 354.0f, -1.57f, 22.0f);
    addWildUnit("unit.dgn.scarlet_arcanist",   404.0f, 366.0f, -1.57f, 26.0f);
    addWildUnit("unit.dgn.scarlet_paladin",    414.0f, 360.0f, -1.57f, 38.0f);

    // North Gate: Frost & Flame Scouts (Magma Hound + Frost Reaver + Cult Necromancer)
    addWildUnit("unit.dgn.molten_magma_hound", 354.0f, 314.0f, 3.14f, 24.0f);
    addWildUnit("unit.dgn.ice_frost_reaver",   366.0f, 314.0f, 3.14f, 26.0f);
    addWildUnit("unit.dgn.ice_cult_necro",     360.0f, 304.0f, 3.14f, 28.0f);

    // West Gate: Scourge Skirmishers (Crypt Ghoul + Plague Alchemist + Ogre)
    addWildUnit("unit.dgn.strath_crypt_ghoul",      302.0f, 344.0f, 1.57f, 22.0f);
    addWildUnit("unit.dgn.strath_plague_alchemist", 302.0f, 376.0f, 1.57f, 28.0f);
    addWildUnit("unit.custom.ogre",                 292.0f, 360.0f, 1.57f, 30.0f);

    // --- Ring 2: Southern Elwynn Forest & Emerald Plains (Low-Mid Level Camps, y: 430..665) ---
    addCamp("camp.south_01", "南门林地食尸鬼群",     "unit.custom.ghoul",         320.0f, 445.0f, 4, 20.0f, 12.0f, 0.0f);
    addCamp("camp.south_02", "南境食人魔巡逻营",     "unit.custom.ogre",          405.0f, 455.0f, 3, 28.0f, 0.0f, 14.0f);
    addCamp("camp.south_03", "翡翠林间血色斥候",     "unit.dgn.scarlet_zealot",   360.0f, 485.0f, 4, 24.0f, 14.0f, 0.0f);
    addCamp("camp.south_04", "南桥河岸食尸鬼群",     "unit.custom.ghoul",         285.0f, 540.0f, 4, 22.0f, 10.0f, 8.0f);
    addCamp("camp.south_05", "艾尔文深林食人魔窝",   "unit.dgn.ogre_mauler",      360.0f, 565.0f, 3, 30.0f, -12.0f, 8.0f);
    addCamp("camp.south_06", "南林秘法巡逻队",       "unit.dgn.scarlet_arcanist", 440.0f, 555.0f, 3, 30.0f, 0.0f, 12.0f);
    addCamp("camp.south_07", "翡翠湖畔潜伏营地",     "unit.dgn.strath_crypt_ghoul",232.0f, 625.0f, 4, 24.0f, -12.0f, 0.0f);
    addCamp("camp.south_08", "南境边陲重锤食人魔营", "unit.dgn.ogre_mauler",      380.0f, 645.0f, 3, 34.0f, 16.0f, 0.0f);
    addWildUnit("unit.dgn.scarlet_paladin", 360.0f, 590.0f, 0.0f, 50.0f, "", {{352.0f, 590.0f}, {368.0f, 590.0f}});
    // Southern World Boss 1: Onyxia + Dragonkin / Ogre Mauler Escorts (center 450, 625)
    addWildUnit("unit.boss.onyxia",         450.0f, 625.0f, 0.0f, 180.0f, "loot.classic.onyxia");
    addWildUnit("unit.dgn.ogre_mauler",     442.0f, 628.0f, 0.0f, 45.0f);
    addWildUnit("unit.dgn.scarlet_arcanist",458.0f, 628.0f, 0.0f, 40.0f);
    addWildUnit("unit.dgn.molten_magma_hound", 450.0f, 616.0f, 0.0f, 38.0f);

    // Southern Emerald Lake Wild Camps & World Boss 2: Lady Vashj + Treant & Water Elemental Guards (north shore 190, 562)
    addCamp("camp.south_09", "翡翠湖西岸古树树人营",   "unit.wow.treant",             152.0f, 588.0f, 4, 24.0f, 0.0f, 14.0f);
    addCamp("camp.south_10", "翡翠湖南岸潮汐水元素营", "unit.summon.water_elemental", 190.0f, 636.0f, 3, 28.0f, 14.0f, 0.0f);
    addWildUnit("unit.boss.vashj",             190.0f, 562.0f, 0.0f, 180.0f, "loot.classic.vashj");
    addWildUnit("unit.summon.water_elemental", 181.0f, 568.0f, 0.0f, 34.0f,  "loot.dungeon.normal");
    addWildUnit("unit.summon.water_elemental", 199.0f, 568.0f, 0.0f, 34.0f,  "loot.dungeon.normal");
    addWildUnit("unit.wow.treant",             183.0f, 555.0f, 0.0f, 30.0f,  "loot.dungeon.normal");
    addWildUnit("unit.wow.treant",             197.0f, 555.0f, 0.0f, 30.0f,  "loot.dungeon.normal");

    // --- Ring 3: Western Undead & Stratholme Valley (Mid Level Camps, x: 55..235) ---
    addCamp("camp.west_01", "西桥亡灵先锋营",     "unit.dgn.strath_crypt_ghoul",      210.0f, 340.0f, 4, 22.0f, 0.0f, 16.0f);
    addCamp("camp.west_02", "西桥瘟疫炼金营",     "unit.dgn.strath_plague_alchemist", 205.0f, 385.0f, 3, 28.0f, -12.0f, 0.0f);
    addCamp("camp.west_03", "亡灵裂隙憎恶守卫",   "unit.dgn.strath_abomination",      160.0f, 360.0f, 3, 36.0f, 0.0f, 14.0f);
    addCamp("camp.west_04", "西北荒原食尸鬼群",   "unit.dgn.strath_crypt_ghoul",      140.0f, 280.0f, 4, 24.0f, 14.0f, 0.0f);
    addCamp("camp.west_05", "腐化林地瘟疫营",     "unit.dgn.strath_plague_alchemist",  95.0f, 330.0f, 4, 28.0f, 0.0f, 14.0f);
    addCamp("camp.west_06", "西南河谷食尸鬼营",   "unit.custom.ghoul",                175.0f, 460.0f, 4, 22.0f, 12.0f, 0.0f);
    addCamp("camp.west_07", "西南废墟憎恶营",     "unit.dgn.strath_abomination",      120.0f, 515.0f, 3, 36.0f, 14.0f, 0.0f);
    addCamp("camp.west_08", "西境尽头亡灵大营",   "unit.dgn.strath_crypt_ghoul",       75.0f, 425.0f, 5, 25.0f, 10.0f, 10.0f);
    addCamp("camp.west_09", "西南湖西食人魔营",   "unit.custom.ogre",                 105.0f, 605.0f, 4, 30.0f, 0.0f, -14.0f);
    addWildUnit("unit.wow.scourge_abom", 115.0f, 360.0f, 1.57f, 55.0f, "", {{115.0f, 345.0f}, {115.0f, 375.0f}});
    addWildUnit("unit.wow.scourge_abom", 155.0f, 515.0f, 1.57f, 55.0f);
    addWildUnit("unit.dgn.strath_plague_alchemist", 110.0f, 355.0f, 1.57f, 32.0f);
    addWildUnit("unit.dgn.strath_plague_alchemist", 110.0f, 365.0f, 1.57f, 32.0f);
    // Western World Boss: Kel'Thuzad + Scourge Escorts (center 82, 360)
    addWildUnit("unit.boss.kelthuzad",              82.0f,  360.0f, 1.57f, 180.0f, "loot.wow.raid_boss");
    addWildUnit("unit.dgn.ice_cult_necro",          78.0f,  353.0f, 1.57f, 40.0f);
    addWildUnit("unit.dgn.strath_abomination",      88.0f,  366.0f, 1.57f, 52.0f);

    // --- Ring 4: Eastern Scarlet & Black Temple Fel Highlands (Mid-High Level, x: 445..665) ---
    addCamp("camp.east_01", "东境血色前哨营",     "unit.dgn.scarlet_zealot",    465.0f, 330.0f, 4, 24.0f, 0.0f, 14.0f);
    addCamp("camp.east_02", "东境血色秘法营",     "unit.dgn.scarlet_arcanist",  470.0f, 395.0f, 3, 28.0f, 12.0f, 0.0f);
    addCamp("camp.east_03", "暮色高地圣骑士营",   "unit.dgn.scarlet_paladin",   525.0f, 310.0f, 3, 40.0f, 14.0f, 0.0f);
    addCamp("camp.east_04", "邪能谷口恶魔守卫",   "unit.dgn.bt_fel_guard",      540.0f, 360.0f, 4, 28.0f, 0.0f, 16.0f);
    addCamp("camp.east_05", "黑暗神殿暗影侍僧营", "unit.dgn.bt_shadow_acolyte", 545.0f, 430.0f, 4, 30.0f, 12.0f, 0.0f);
    addCamp("camp.east_06", "东南高地血色军营",   "unit.dgn.scarlet_zealot",    520.0f, 515.0f, 4, 26.0f, 14.0f, 0.0f);
    addCamp("camp.east_07", "东南秘法废墟营",     "unit.dgn.scarlet_arcanist",  615.0f, 505.0f, 4, 30.0f, 0.0f, 14.0f);
    addCamp("camp.east_08", "邪能深渊恶魔猎手营", "unit.dgn.bt_demon_hunter",   625.0f, 445.0f, 3, 42.0f, -14.0f, 0.0f);
    addCamp("camp.east_09", "东南边境恶魔前哨",   "unit.dgn.bt_fel_guard",      610.0f, 610.0f, 4, 30.0f, 0.0f, -14.0f);
    // Eastern World Boss: Illidan + Escorts (center 620, 360)
    addWildUnit("unit.wow.illidan",          620.0f, 360.0f, -1.57f, 180.0f, "loot.wow.raid_boss");
    addWildUnit("unit.dgn.bt_demon_hunter",  612.0f, 352.0f, -1.57f, 50.0f);
    addWildUnit("unit.dgn.bt_demon_hunter",  612.0f, 368.0f, -1.57f, 50.0f);
    addWildUnit("unit.dgn.bt_fel_guard",     626.0f, 352.0f, -1.57f, 40.0f);
    addWildUnit("unit.dgn.bt_shadow_acolyte",626.0f, 368.0f, -1.57f, 40.0f);
    addWildUnit("unit.wow.scarlet_crusader", 510.0f, 455.0f, -1.57f, 48.0f);
    addWildUnit("unit.wow.scarlet_crusader", 515.0f, 462.0f, -1.57f, 48.0f);
    // Eastern World Boss 2: Kael'thas Sunstrider + Sunfury Escorts (center 575, 555)
    addWildUnit("unit.boss.kaelthas",        575.0f, 555.0f, -1.57f, 180.0f, "loot.classic.kaelthas");
    addWildUnit("unit.dgn.scarlet_arcanist", 568.0f, 548.0f, -1.57f, 40.0f);
    addWildUnit("unit.dgn.molten_firelord",  582.0f, 548.0f, -1.57f, 45.0f);
    addWildUnit("unit.dgn.scarlet_paladin",  575.0f, 564.0f, -1.57f, 50.0f);

    // --- Ring 5: Northern Frostpeak & Molten Highlands (High Level, y: 55..265) ---
    addCamp("camp.north_01", "北境山口熔岩猎犬群", "unit.dgn.molten_magma_hound",  330.0f, 255.0f, 4, 26.0f, 14.0f, 0.0f);
    addCamp("camp.north_02", "熔火谷地火焰领主营", "unit.dgn.molten_firelord",     395.0f, 245.0f, 3, 34.0f, 0.0f, -14.0f);
    addCamp("camp.north_03", "熔火祭坛前哨巨人营", "unit.dgn.molten_core_brute",   310.0f, 165.0f, 3, 42.0f, 12.0f, 0.0f);
    addCamp("camp.north_04", "西北部霜火猎犬营",   "unit.dgn.molten_magma_hound",  205.0f, 175.0f, 4, 28.0f, 14.0f, 0.0f);
    addCamp("camp.north_05", "西北雪岭火焰营",     "unit.dgn.molten_firelord",     115.0f, 130.0f, 4, 34.0f, 14.0f, 10.0f);
    addCamp("camp.north_06", "北境冰霜掠夺者营",   "unit.dgn.ice_frost_reaver",    475.0f, 215.0f, 4, 28.0f, 12.0f, 0.0f);
    addCamp("camp.north_07", "冰冠死灵法师营",     "unit.dgn.ice_cult_necro",      515.0f, 170.0f, 4, 32.0f, 0.0f, 14.0f);
    addCamp("camp.north_08", "辛达苟萨龙卫营",     "unit.dgn.ice_sindragosa_guard",635.0f, 185.0f, 3, 42.0f, -14.0f, 0.0f);
    addCamp("camp.north_09", "极北冰原冰霜营",     "unit.dgn.ice_frost_reaver",    455.0f, 90.0f,  4, 30.0f, 16.0f, 0.0f);
    addCamp("camp.north_10", "西北极境熔核巨人营", "unit.dgn.molten_core_brute",   235.0f, 85.0f,  3, 42.0f, 12.0f, 0.0f);

    // Northern Raid Boss 1: Ragnaros + Molten Escorts (center 360, 95)
    addWildUnit("unit.wow.ragnaros",         360.0f, 95.0f,  0.0f, 150.0f, "loot.wow.raid_boss");
    addWildUnit("unit.dgn.molten_core_brute",351.0f, 102.0f, 0.0f, 45.0f);
    addWildUnit("unit.dgn.molten_core_brute",369.0f, 102.0f, 0.0f, 45.0f);
    addWildUnit("unit.dgn.molten_firelord",  354.0f, 88.0f,  0.0f, 40.0f);
    addWildUnit("unit.dgn.molten_firelord",  366.0f, 88.0f,  0.0f, 40.0f);
    addWildUnit("unit.wow.core_hound",       345.0f, 112.0f, 0.0f, 38.0f);
    addWildUnit("unit.wow.core_hound",       375.0f, 112.0f, 0.0f, 38.0f);

    // Northern Raid Boss 2: Lich King + Icecrown Escorts (center 570, 110)
    addWildUnit("unit.wow.lich_king",            570.0f, 110.0f, 0.0f, 180.0f, "loot.wow.raid_boss");
    addWildUnit("unit.dgn.ice_sindragosa_guard", 561.0f, 117.0f, 0.0f, 50.0f);
    addWildUnit("unit.dgn.ice_sindragosa_guard", 579.0f, 117.0f, 0.0f, 50.0f);
    addWildUnit("unit.dgn.ice_frost_reaver",     564.0f, 103.0f, 0.0f, 40.0f);
    addWildUnit("unit.dgn.ice_cult_necro",       576.0f, 103.0f, 0.0f, 40.0f);

    // Additional scattered open-world patrols along outer roads so exploration always has encounters
    const std::array<std::pair<float, float>, 16> roadPacks = {{
        {360.0f, 200.0f}, {360.0f, 150.0f}, {360.0f, 455.0f}, {360.0f, 535.0f},
        {445.0f, 360.0f}, {495.0f, 360.0f}, {225.0f, 360.0f}, {135.0f, 360.0f},
        {295.0f, 515.0f}, {430.0f, 515.0f}, {285.0f, 229.0f}, {440.0f, 229.0f},
        {290.0f, 295.0f}, {430.0f, 295.0f}, {290.0f, 434.0f}, {430.0f, 430.0f}
    }};
    for (std::size_t i = 0; i < roadPacks.size(); ++i) {
        const float px = roadPacks[i].first;
        const float py = roadPacks[i].second;
        const char* pA = (py < 240.0f) ? "unit.dgn.molten_magma_hound"
                       : (px > 425.0f) ? "unit.dgn.scarlet_zealot"
                       : (px < 235.0f) ? "unit.dgn.strath_crypt_ghoul"
                                       : "unit.custom.ghoul";
        const char* pB = (py < 240.0f) ? "unit.dgn.ice_frost_reaver"
                       : (px > 425.0f) ? "unit.dgn.bt_fel_guard"
                       : (px < 235.0f) ? "unit.dgn.strath_plague_alchemist"
                                       : "unit.custom.ogre";
        addWildUnit(pA, px - 2.5f, py - 1.5f, 0.0f, 24.0f);
        addWildUnit(pA, px + 2.5f, py - 1.5f, 0.0f, 24.0f);
        addWildUnit(pB, px,        py + 2.5f, 0.0f, 32.0f);
    }

    // Zone-based level curve for open-world camps & wild mobs so WoW exp falloff (gray/green/yellow) is meaningful.
    auto zoneMonsterLevel = [](float x, float y) -> int32_t {
        const float dCenter = std::sqrt((x - 360.0f) * (x - 360.0f) + (y - 360.0f) * (y - 360.0f));
        if (dCenter <= 62.0f) return 5;                 // starter ring outside sanctuary gates
        if (y < 235.0f) return x > 430.0f ? 38 : 34;    // northern frost / molten highlands
        if (x > 455.0f) return y > 500.0f ? 30 : 26;    // eastern scarlet / fel highlands
        if (x < 220.0f) return y > 480.0f ? 20 : 18;    // western undead valley
        return y > 500.0f ? 16 : 11;                    // southern emerald forest & plains
    };
    for (auto& cc : proj.creepCamps) {
        cc.level = zoneMonsterLevel(cc.pos.x, cc.pos.y);
    }
    for (auto& up : proj.terrain.unitPlacements()) {
        if (up.owner != 2 && up.owner != 7) continue;
        if (up.protoId.find("unit.boss.") != std::string::npos || up.protoId.find("unit.wow.") != std::string::npos) {
            // World bosses: tuned for Lv.35~45 group content (below open-world cap players still get full exp).
            const float dCenter = std::sqrt((up.x - 360.0f) * (up.x - 360.0f) + (up.y - 360.0f) * (up.y - 360.0f));
            up.startLevel = dCenter < 20.0f ? 32 : (up.y < 235.0f ? 43 : (up.x > 455.0f || up.x < 220.0f ? 38 : 34));
        } else {
            const int32_t zl = zoneMonsterLevel(up.x, up.y);
            up.startLevel = zl + ((static_cast<int32_t>(std::lround(up.x + up.y)) % 3) - 1); // +/-1 variance
        }
    }

    // 6. Camera Presets, Quests, Interactables (Healing Fountains, 4-Direction Bidirectional Waygates, Treasure Chests)
    proj.terrain.cameraPresets().push_back({"cam_plaza",  "中央九职业圣殿广场", {360.0f, 0.0f, 360.0f}, 24.0f, 0.0f, 0.78f});
    proj.terrain.cameraPresets().push_back({"cam_bridge", "西境跨河防御战线",   {255.0f, 0.0f, 360.0f}, 28.0f, 0.25f, 0.80f});
    proj.terrain.cameraPresets().push_back({"cam_boss",   "北境熔火首领祭坛",   {360.0f, 0.0f, 95.0f},  24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_lich",   "冰冠堡垒巫妖王祭坛", {570.0f, 0.0f, 110.0f}, 24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_fel",       "黑暗神殿伊利丹祭坛", {620.0f, 0.0f, 360.0f}, 24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_onyxia",    "南境奥妮克希亚巢穴", {450.0f, 0.0f, 625.0f}, 24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_kelthuzad", "西境克尔苏加德祭坛", {82.0f,  0.0f, 360.0f}, 24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_kaelthas",  "东境凯尔萨斯祭坛",   {575.0f, 0.0f, 555.0f}, 24.0f, 0.0f, 0.74f});
    proj.terrain.cameraPresets().push_back({"cam_vashj",     "翡翠湖瓦斯琪祭坛",   {190.0f, 0.0f, 562.0f}, 24.0f, 0.0f, 0.74f});

    proj.quests.push_back({
        "quest.hd_showcase", "主线：艾泽拉斯720×720开放世界试炼",
        "在 720×720 五大生态开放世界中操控高清职业英雄施放 1~8 技能：利用圣殿四向传送阵前往四大野区清剿自动刷新的野怪营地，并讨伐北境炎魔拉格纳罗斯！",
        true, true, false, false, 1200, 600,
        {{"击杀野外怪物与进攻波次", 0, 12, false}, {"击败北境熔火领主拉格纳罗斯", 0, 1, false}}
    });
    proj.quests.back().rewardItems.push_back({"item.wow.elixir_titans", 2});
    proj.quests.back().rewardSkillPoints = 1;
    proj.quests.back().rewardRepFaction = "faction.wow.ironforge";
    proj.quests.back().rewardRepAmount = 1200;

    // Sanctuary Healing Fountain + Outpost Fountains
    proj.interactables.push_back({"inter.hd_fountain",    "圣殿生命泉水", InteractableKind::HealingFountain, {360.0f, 360.0f}, {0, 0}, 3.6f, 9999, 9999, false, true, "", "", 55, 0});
    proj.interactables.push_back({"inter.north_fountain", "北境前哨泉水", InteractableKind::HealingFountain, {360.0f, 152.0f}, {0, 0}, 3.0f, 9999, 9999, false, true, "", "", 45, 0});
    proj.interactables.push_back({"inter.south_fountain", "南林前哨泉水", InteractableKind::HealingFountain, {360.0f, 552.0f}, {0, 0}, 3.0f, 9999, 9999, false, true, "", "", 45, 0});

    // 4 Bidirectional Arcane Waygates for fast travel across the 720x720 world!
    proj.interactables.push_back({"inter.wg_north_out", "北境霜火传送阵",     InteractableKind::Waygate, {360.0f, 338.0f}, {360.0f, 144.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_north_in",  "返回圣殿传送阵(北)", InteractableKind::Waygate, {352.0f, 146.0f}, {360.0f, 346.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_south_out", "南境森林传送阵",     InteractableKind::Waygate, {360.0f, 382.0f}, {360.0f, 545.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_south_in",  "返回圣殿传送阵(南)", InteractableKind::Waygate, {352.0f, 545.0f}, {360.0f, 374.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_east_out",  "东境高地传送阵",     InteractableKind::Waygate, {382.0f, 360.0f}, {568.0f, 360.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_east_in",   "返回圣殿传送阵(东)", InteractableKind::Waygate, {568.0f, 352.0f}, {374.0f, 360.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_west_out",  "西境亡灵传送阵",     InteractableKind::Waygate, {343.0f, 345.0f}, {182.0f, 360.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});
    proj.interactables.push_back({"inter.wg_west_in",   "返回圣殿传送阵(西)", InteractableKind::Waygate, {182.0f, 352.0f}, {350.0f, 348.0f}, 2.0f, 9999, 9999, false, true, "", "", 0, 0});

    // Open-World Treasure Chests
    proj.interactables.push_back({"inter.hd_chest",    "圣殿传奇秘宝箱", InteractableKind::DestructibleChest, {352.0f, 344.0f}, {0, 0}, 1.5f, 180, 180, false, true, "loot.wow.raid_boss", "", 0, 0});
    proj.interactables.push_back({"inter.chest_south", "艾尔文秘宝箱",   InteractableKind::DestructibleChest, {385.0f, 565.0f}, {0, 0}, 1.5f, 180, 180, false, true, "loot.dungeon.heroic", "", 0, 0});
    proj.interactables.push_back({"inter.chest_west",  "斯坦索姆秘宝箱", InteractableKind::DestructibleChest, {135.0f, 385.0f}, {0, 0}, 1.5f, 180, 180, false, true, "loot.dungeon.heroic", "", 0, 0});
    proj.interactables.push_back({"inter.chest_east",  "黑暗神殿秘宝箱", InteractableKind::DestructibleChest, {585.0f, 385.0f}, {0, 0}, 1.5f, 200, 200, false, true, "loot.wow.raid_boss", "", 0, 0});
    proj.interactables.push_back({"inter.chest_north", "冰冠霜火秘宝箱", InteractableKind::DestructibleChest, {465.0f, 125.0f}, {0, 0}, 1.5f, 200, 200, false, true, "loot.wow.raid_boss", "", 0, 0});

    {
        DialogueTreeDef dlg;
        dlg.id = "dlg.elder_intro";
        dlg.npcName = "大领主巡礼官";
        dlg.startNodeId = "start";
        dlg.nodes.push_back({
            "start", "大领主巡礼官",
            "欢迎来到《艾泽拉斯高清开放世界》720×720 超大地图！圣殿四周已布置 38 座自动刷新野怪营地、混编近战与远程施法小队，以及拉格纳罗斯/巫妖王/伊利丹/奥妮克希亚/克尔苏加德/凯尔萨斯/瓦斯琪七大高清世界首领。您可按 1~8 施放技能（普攻 [R]），踏入四向传送阵直抵各区前哨，或按 [Shift+D] 进入随机大秘境副本！",
            {
                {"领取巡礼军饷 (+1500 金币与泰坦合剂)", "", 0, "", "", false, "", "", "item.wow.elixir_titans", 1500, "hd_gift"},
                {"稍后再说", "", 0, "", "", false, "", "", "", 0, ""}
            }
        });
        proj.dialogues.push_back(std::move(dlg));
    }

    // 7. Map Lua Script: Spawn all 9 HD Class Heroes in Central Sanctuary + periodic western assault waves!
    proj.customLua = R"LUA(
local g_hdWave = 0
local g_waveUnits = {}
local function pruneWaveUnits()
    local alive = {}
    for _, u in ipairs(g_waveUnits) do
        if u and u ~= 0 and Engine.IsUnitAlive(u) then
            table.insert(alive, u)
        end
    end
    g_waveUnits = alive
end

local function launchWaveUnit(proto, x, y)
    local u = Engine.CreateUnit(2, proto, x, y)
    if u and u ~= 0 then
        -- Wave attackers must march all the way to the sanctuary without GuardLeash 13m leash-back (which made them invulnerable on return).
        Engine.SetAIProfile(u, "lane_attacker")
        Engine.SetAILeashRange(u, 120.0)
        Engine.OrderAttackMoveTo(u, 355.0, 360.0)
        table.insert(g_waveUnits, u)
    end
end
local g_classes = {
    { id = "paladin", x = 355.2, y = 357.0 },
    { id = "warrior", x = 355.2, y = 363.0 },
    { id = "mage",    x = 357.8, y = 354.2 },
    { id = "priest",  x = 357.8, y = 365.8 },
    { id = "rogue",   x = 361.2, y = 354.6 },
    { id = "warlock", x = 361.2, y = 365.4 },
    { id = "druid",   x = 364.0, y = 357.2 },
    { id = "shaman",  x = 364.0, y = 362.8 },
    { id = "hunter",  x = 365.4, y = 360.0 }
}

Engine.RegisterEvent("OnMapInit", function()
    Engine.SetAlliance(2, 7, "ally")
    Engine.AddGold(1, 2500)
    Engine.AddLumber(1, 500)
    for _, c in ipairs(g_classes) do
        local h = Engine.SpawnHeroClass(1, c.id, c.x, c.y)
        if h and h ~= 0 then
            Engine.PlaySpellVfx("level_up", c.x, c.y, 4, 2.2)
        end
    end
    Engine.PlaySpellVfx("holy_nova", 360.0, 360.0, 4, 4.5)
    Engine.Log("HD Open World (720x720): 9 大职业高清骨骼英雄已集结于中央圣殿广场!")
end)

Engine.RegisterPeriodic(12.0, function()
    if Engine.GetDungeonLevel() > 0 then return end
    pruneWaveUnits()
    -- Anti-stuck: re-issue attack-move if a wave unit went Idle away from the sanctuary (e.g. knocked back / interrupted order).
    for _, u in ipairs(g_waveUnits) do
        local ux, uy = Engine.GetUnitX(u), Engine.GetUnitY(u)
        if Engine.GetUnitAIState(u) == "Idle" and math.sqrt((ux - 355.0)^2 + (uy - 360.0)^2) > 12.0 then
            Engine.OrderAttackMoveTo(u, 355.0, 360.0)
        end
    end
    -- Cap simultaneous wave attackers so AFK heroes never accumulate an unstoppable horde.
    if #g_waveUnits >= 32 then return end
    g_hdWave = g_hdWave + 1
    local frontProto = (g_hdWave % 2 == 1) and "unit.custom.ghoul" or "unit.dgn.strath_crypt_ghoul"
    for i = 1, 2 do
        launchWaveUnit(frontProto, 294.0 + i * 1.2, 357.5 + i * 2.2)
    end
    local rangedPool = {
        "unit.dgn.strath_plague_alchemist",
        "unit.dgn.scarlet_arcanist",
        "unit.dgn.ice_cult_necro",
        "unit.dgn.bt_shadow_acolyte"
    }
    local casterProto = rangedPool[((g_hdWave - 1) % #rangedPool) + 1]
    launchWaveUnit(casterProto, 292.5, 360.0)
    if g_hdWave % 2 == 0 then
        local bruiserProto = (g_hdWave % 4 == 0) and "unit.dgn.bt_fel_guard" or "unit.custom.ogre"
        launchWaveUnit(bruiserProto, 295.5, 360.0)
    end
    if g_hdWave % 4 == 0 then
        local elitePool = {
            "unit.dgn.strath_abomination",
            "unit.dgn.scarlet_paladin",
            "unit.dgn.molten_firelord"
        }
        local eliteProto = elitePool[((math.floor(g_hdWave / 4) - 1) % #elitePool) + 1]
        launchWaveUnit(eliteProto, 293.5, 362.5)
    end
    Engine.PlaySpellVfx("summon_portal", 295.0, 360.0, 4, 3.6)
end)

Engine.RegisterEvent("OnUnitDeath", function()
    local u = Engine.GetTriggeringUnit()
    local pid = Engine.GetUnitProtoId(u)
    local owner = Engine.GetUnitOwner(u)
    if pid == "unit.wow.ragnaros" then
        Engine.AddScore(1, 500)
        Engine.UpdateQuestObjective("quest.hd_showcase", 1, 1)
        Engine.CompleteQuest("quest.hd_showcase")
    elseif owner == 2 or owner == 7 then
        Engine.AddScore(1, 35)
        Engine.UpdateQuestObjective("quest.hd_showcase", 0, 1)
    end
end)
)LUA";

    return proj;
}

// ---- MapPacker ----
PackReport MapPacker::PackToWmap(const MapProject& project, const std::filesystem::path& outWmapPath) {
    PackReport report;

    // Surface authoring problems in the pack report instead of silently baking a broken map.
    for (const auto& issue : project.validate()) {
        std::string msg = "[" + issue.category + "] " + issue.message;
        if (!issue.targetId.empty()) msg += " (" + issue.targetId + ")";
        if (issue.severity == ValidationSeverity::Error) {
            report.errors.push_back("校验错误: " + msg);
        } else if (issue.severity == ValidationSeverity::Warning) {
            report.warnings.push_back("校验警告: " + msg);
        }
    }
    if (!report.errors.empty()) return report;

    // 1. Transpile ECA Triggers -> Lua + SourceMap
    auto tr = EcaTranspiler::Transpile(project.triggers, project.apiRegistry, "triggers_gen.lua");
    if (!tr.ok) {
        report.errors = tr.errors;
        return report;
    }
    std::string fullLua = tr.luaSource;
    if (!project.customLua.empty()) {
        fullLua += "\n-- Custom Map Lua\n" + project.customLua + "\n";
    }
    report.compiledLua = fullLua;
    report.sourceMap = tr.sourceMap;

    // 2. Precompile Lua -> Bytecode (retaining line debug metadata for breakpoint support!)
    std::vector<uint8_t> bytecode;
    std::string compileErr;
    if (!LuaSandboxVM::CompileToBytecode(fullLua, "triggers_gen.lua", bytecode, &compileErr)) {
        report.errors.push_back("Lua compilation failed: " + compileErr);
        return report;
    }

    // 3. Bake Flyweight ObjectDB & Binary Terrain
    BakedObjectDB baked = project.objectDb.bake();
    std::vector<uint8_t> objBin = baked.serializeBinary();
    std::vector<uint8_t> terBin = project.terrain.serializeBinary();
    std::string smJson = tr.sourceMap.toJson();

    // 3b. Read externally imported assets from disk (packed into the archive below)
    std::vector<std::pair<std::string, std::vector<uint8_t>>> importedPacked;
    auto isReservedArchivePath = [](std::string_view vp) {
        static constexpr std::string_view kReserved[] = {
            "manifest.json", "objects.bin", "terrain.bin", "triggers.luac", "triggers_gen.lua",
            "sourcemap.json", "extras.json", "minimap.rgba"
        };
        if (vp.starts_with("source/")) return true;
        for (auto r : kReserved) if (vp == r) return true;
        return false;
    };
    for (const auto& ia : project.importedAssets) {
        if (ia.virtualPath.empty()) continue;
        std::string vp = ia.virtualPath;
        std::replace(vp.begin(), vp.end(), '\\', '/');
        // An imported asset must never overwrite a core archive member (manifest, baked DB, scripts).
        if (isReservedArchivePath(vp)) {
            report.warnings.push_back("导入资源使用了保留路径，已跳过: " + vp);
            continue;
        }
        std::vector<uint8_t> bytes;
        if (ReadBinaryFile(ia.hostPath, bytes) && !bytes.empty()) {
            importedPacked.emplace_back(std::move(vp), std::move(bytes));
        } else {
            report.warnings.push_back("导入资源缺失，已跳过: " + ia.virtualPath + " (" + ia.hostPath + ")");
        }
    }

    // 4. Build manifest.json
    constexpr int32_t kMinimapSize = 128;
    std::vector<uint8_t> minimapBytes = BuildMinimapRgba(project.terrain, kMinimapSize);
    json manifest;
    // v2 adds per-entry version metadata so a future reader can migrate individual
    // archive members without rejecting the whole .wmap.
    manifest["format_version"] = 2;
    manifest["entry_versions"] = {
        {"objects.bin", 1}, {"terrain.bin", 1}, {"triggers.luac", 1},
        {"extras.json", 1}, {"source/*", 1}, {"minimap.rgba", 1}
    };
    manifest["name"] = project.name;
    manifest["author"] = project.author;
    manifest["rng_seed"] = project.rngSeed;
    manifest["map_width"] = project.terrain.width();
    manifest["map_height"] = project.terrain.height();
    manifest["hd_world_rev"] = 7;
    manifest["units_baked"] = baked.units().size();
    manifest["abilities_baked"] = baked.abilities().size();
    manifest["buffs_baked"] = baked.buffs().size();
    json slotArr = json::array();
    for (const auto& ps : project.effectivePlayerSlots()) {
        slotArr.push_back({
            {"id", ps.id}, {"name", ps.name}, {"color", ps.colorHex}, {"race", ps.race},
            {"team", ps.team}, {"computer", ps.computer}, {"active", ps.active},
            {"sx", ps.startPos.x}, {"sy", ps.startPos.y}, {"handicap", ps.handicapPct}
        });
    }
    manifest["player_slots"] = std::move(slotArr);
    {
        const MapRules rules = project.toMapRules();
        json teams = json::array();
        for (int8_t t : rules.playerTeam) teams.push_back(static_cast<int>(t));
        manifest["player_teams"] = std::move(teams);
        json techDis = json::array();
        for (const auto& [pid, protos] : project.techAvailabilityDisabled) {
            techDis.push_back({{"player", pid}, {"protos", protos}});
        }
        manifest["tech_availability_disabled"] = std::move(techDis);
        json visRules = json::object();
        for (const auto& [tag, rows] : project.visualAiRules) {
            json arr = json::array();
            for (const auto& r : rows) {
                arr.push_back({
                    {"cond", r.condType}, {"val", r.condVal}, {"act", r.actionType},
                    {"ability", r.abilityId}, {"takeover", r.takeOver}
                });
            }
            visRules[tag] = std::move(arr);
        }
        manifest["visual_ai_rules"] = std::move(visRules);
    }
    manifest["max_players"] = project.maxPlayers;
    manifest["team_count"] = project.teamCount;
    manifest["starting_gold"] = project.startingGold;
    manifest["starting_lumber"] = project.startingLumber;
    manifest["victory_condition"] = project.victoryCondition;
    manifest["hero_max_level"] = project.heroMaxLevel;
    manifest["open_world_hero_max_level"] = project.openWorldHeroMaxLevel;
    manifest["max_party_companions"] = project.maxPartyCompanions;
    manifest["creep_upgrade_interval_sec"] = project.creepUpgradeIntervalSec;
    manifest["starting_skill_points"] = project.startingSkillPoints;
    manifest["starting_talent_points"] = project.startingTalentPoints;
    manifest["skill_points_per_level"] = project.skillPointsPerLevel;
    manifest["talent_points_per_level"] = project.talentPointsPerLevel;
    manifest["talent_reset_cost_gold"] = project.talentResetCostGold;
    manifest["camera_third_person_distance"] = project.cameraThirdPersonDistance;
    manifest["camera_pan_speed"] = project.cameraPanSpeed;
    manifest["force_class_hall"] = project.forceClassHall;
    manifest["allow_cheats"] = project.allowCheats;
    manifest["enable_fog_of_war"] = project.enableFogOfWar;
    manifest["show_minimap"] = project.showMinimap;
    manifest["dungeon_revive_class"] = project.dungeonReviveClass;
    manifest["hd_art_pack_path"] = project.hdArtPackPath;
    manifest["sandbox_config"] = SerializeSandboxConfigJson(project.sandboxConfig);
    manifest["loading_screen"] = project.loadingScreenText;
    manifest["loading_image"] = project.loadingScreenImage;
    manifest["minimap_image"] = project.minimapImage;
    const bool embedCampaign = (project.hasCampaign && project.campaign.packIntoWmap) ||
                               !project.campaign.maps.empty();
    if (embedCampaign) manifest["campaign"] = "campaign.json";
    manifest["minimap"] = minimapBytes.empty() ? "" : "minimap.rgba";
    manifest["minimap_size"] = minimapBytes.empty() ? 0 : kMinimapSize;
    manifest["initial_time"] = project.initialTimeOfDay;
    manifest["initial_day_length_sec"] = project.initialDayLengthSec;
    manifest["initial_time_paused"] = project.initialTimePaused;
    manifest["initial_weather"] = project.initialWeather;
    if (project.hasCustomAlliances) {
        json al = json::array();
        for (int a = 0; a < AllianceMatrix::kMaxPlayers; ++a) {
            for (int b = 0; b < AllianceMatrix::kMaxPlayers; ++b) {
                if (a == b) continue;
                al.push_back({
                    {"a", a}, {"b", b},
                    {"state", static_cast<int>(project.alliances.rel[a][b])},
                    {"vision", project.alliances.sharedVision[a][b]},
                    {"exp_gold", project.alliances.sharedExpGold[a][b]}
                });
            }
        }
        manifest["alliances"] = std::move(al);
    }
    const Rect pr = project.effectivePlayableRect();
    const Rect cbr = project.effectiveCameraBounds();
    manifest["playable_rect"] = {pr.minX, pr.minY, pr.maxX, pr.maxY};
    manifest["camera_bounds"] = {cbr.minX, cbr.minY, cbr.maxX, cbr.maxY};
    manifest["sha256"] = {
        {"objects.bin", Sha256::HexDigest(objBin)},
        {"terrain.bin", Sha256::HexDigest(terBin)},
        {"triggers.luac", Sha256::HexDigest(bytecode)}
    };
    for (const auto& [vp, bytes] : importedPacked) {
        manifest["sha256"][vp] = Sha256::HexDigest(bytes);
    }
    if (!minimapBytes.empty()) {
        manifest["sha256"]["minimap.rgba"] = Sha256::HexDigest(minimapBytes);
    }

    // 5. Package into single verified .wmap archive
    WmapArchive archive;
    archive.addTextFile("manifest.json", manifest.dump(2));
    archive.addFile("objects.bin", std::move(objBin));
    archive.addFile("terrain.bin", std::move(terBin));
    archive.addFile("triggers.luac", std::move(bytecode));
    archive.addTextFile("triggers_gen.lua", fullLua);
    archive.addTextFile("sourcemap.json", smJson);
    archive.addTextFile("extras.json", SerializeExtrasJson(project));
    if (!minimapBytes.empty()) archive.addFile("minimap.rgba", std::move(minimapBytes));
    // Authoring sources (optional, backwards-compatible): allow the editor to reopen this .wmap.
    archive.addTextFile("source/map.json", BuildProjectMetaJson(project).dump(2));
    archive.addTextFile("source/objects.json", project.objectDb.exportCustomObjectsToJson());
    archive.addTextFile("source/terrain.json", project.terrain.toJson());
    archive.addTextFile("source/triggers.json", project.triggers.toJson());
    archive.addTextFile("source/extras.json", SerializeExtrasJson(project));
    archive.addTextFile("source/custom.lua", project.customLua);
    if (embedCampaign) {
        archive.addTextFile("campaign.json", BuildCampaignJsonText(project.campaign));
        archive.addTextFile("source/campaign.json", BuildCampaignJsonText(project.campaign));
    }
    for (auto& [vp, bytes] : importedPacked) {
        archive.addFile(vp, std::move(bytes));
    }

    std::string saveErr;
    if (!archive.saveToFile(outWmapPath, &saveErr)) {
        report.errors.push_back(saveErr);
        return report;
    }

    report.ok = true;
    report.outputPath = outWmapPath.string();
    std::error_code ec;
    report.archiveBytes = static_cast<std::size_t>(std::filesystem::file_size(outWmapPath, ec));
    return report;
}

bool MapPacker::ExtractWmapSources(const std::filesystem::path& wmapPath,
                                   const std::filesystem::path& destDir,
                                   std::string* outError) {
    WmapArchive archive;
    if (!archive.loadFromFile(wmapPath, true, outError)) return false;
    struct SourceFile { const char* entry; const char* output; };
    static const SourceFile kSources[] = {
        {"source/map.json", "map.json"},
        {"source/objects.json", "objects.json"},
        {"source/terrain.json", "terrain.json"},
        {"source/triggers.json", "triggers.json"},
        {"source/extras.json", "extras.json"},
        {"source/custom.lua", "custom.lua"},
    };
    std::error_code ec;
    std::filesystem::create_directories(destDir, ec);
    if (ec) {
        if (outError) *outError = "无法创建解包目录: " + ec.message();
        return false;
    }
    for (const auto& src : kSources) {
        auto text = archive.getTextFile(src.entry);
        if (!text) {
            if (outError) *outError = "该 .wmap 未包含编辑器源文件（旧版打包，仅含烘焙数据），无法还原为可编辑工程";
            return false;
        }
        if (!WriteTextFile(destDir / src.output, *text)) {
            if (outError) *outError = std::string("写入解包文件失败: ") + src.output;
            return false;
        }
    }
    if (auto campSrc = archive.getTextFile("source/campaign.json")) {
        WriteTextFile(destDir / "campaign.json", *campSrc);
    } else if (auto campRoot = archive.getTextFile("campaign.json")) {
        WriteTextFile(destDir / "campaign.json", *campRoot);
    }
    return true;
}

bool MapPacker::LoadWmapIntoSim(const std::filesystem::path& wmapPath,
                                SimWorld& outSim,
                                LoadedWmapMetadata* outMeta,
                                std::string* outError,
                                const SandboxConfig& sandboxCfg) {
    WmapArchive archive;
    if (!archive.loadFromFile(wmapPath, true, outError)) {
        return false;
    }
    return LoadWmapIntoSim(archive, outSim, outMeta, outError, sandboxCfg);
}

bool MapPacker::LoadWmapIntoSim(const WmapArchive& archive,
                                SimWorld& outSim,
                                LoadedWmapMetadata* outMeta,
                                std::string* outError,
                                const SandboxConfig& sandboxCfg) {

    auto manifestStr = archive.getTextFile("manifest.json");
    auto objBin = archive.getFile("objects.bin");
    auto terBin = archive.getFile("terrain.bin");
    if (!manifestStr || !objBin || !terBin) {
        if (outError) *outError = "Missing core entries inside .wmap archive";
        return false;
    }

    LoadedWmapMetadata meta;
    std::map<int32_t, std::vector<std::string>> manifestTechDisabled;
    std::string manifestMinimapImage;
    std::string manifestVisualAiRulesJson;
    try {
        auto mj = json::parse(*manifestStr);
        meta.name = mj.value("name", "Map");
        meta.author = mj.value("author", "Unknown");
        meta.rngSeed = mj.value("rng_seed", uint64_t{0x57434532303236ULL});
        meta.loadingScreenText = mj.value("loading_screen", "");
        meta.loadingScreenImage = mj.value("loading_image", "");
        manifestMinimapImage = mj.value("minimap_image", std::string{});
        if (mj.contains("tech_availability_disabled") && mj["tech_availability_disabled"].is_array()) {
            for (const auto& ej : mj["tech_availability_disabled"]) {
                if (!ej.is_object() || !ej.contains("protos") || !ej["protos"].is_array()) continue;
                std::vector<std::string> protos;
                for (const auto& pj : ej["protos"]) if (pj.is_string()) protos.push_back(pj.get<std::string>());
                manifestTechDisabled[ej.value("player", 0)] = std::move(protos);
            }
            for (const auto& [pid, protos] : manifestTechDisabled) {
                for (const auto& proto : protos) meta.rules.techAvailability[std::to_string(pid) + ":" + proto] = false;
            }
        }
        if (mj.contains("visual_ai_rules")) manifestVisualAiRulesJson = mj["visual_ai_rules"].dump();
        if (!meta.loadingScreenImage.empty()) {
            if (auto imgBytes = archive.getFile(meta.loadingScreenImage)) {
                meta.loadingScreenImageBytes.assign(imgBytes->begin(), imgBytes->end());
            }
        }
        meta.initialTimeOfDay = mj.value("initial_time", 10.0f);
        meta.initialDayLengthSec = std::max(10.0f, mj.value("initial_day_length_sec", 120.0f));
        meta.initialTimePaused = mj.value("initial_time_paused", false);
        meta.hasCustomAlliances = false;
        meta.alliances.resetDefault();
        if (mj.contains("alliances") && mj["alliances"].is_array()) {
            meta.hasCustomAlliances = true;
            for (const auto& aj : mj["alliances"]) {
                int a = aj.value("a", -1);
                int b = aj.value("b", -1);
                if (a < 0 || a >= AllianceMatrix::kMaxPlayers || b < 0 || b >= AllianceMatrix::kMaxPlayers || a == b) continue;
                int stInt = std::clamp(aj.value("state", 1), 0, 3);
                meta.alliances.rel[a][b] = static_cast<AllianceState>(stInt);
                meta.alliances.sharedVision[a][b] = aj.value("vision", false);
                meta.alliances.sharedExpGold[a][b] = aj.value("exp_gold", false);
            }
        }
        meta.minimapSize = mj.value("minimap_size", 0);
        if (meta.minimapSize > 0) {
            if (auto mm = archive.getFile("minimap.rgba")) {
                const std::size_t expected = static_cast<std::size_t>(meta.minimapSize) *
                                             static_cast<std::size_t>(meta.minimapSize) * 4u;
                if (mm->size() == expected) {
                    meta.minimapBytes.assign(mm->begin(), mm->end());
                } else {
                    meta.minimapSize = 0;
                }
            } else {
                meta.minimapSize = 0;
            }
        }
        meta.initialWeather = mj.value("initial_weather", 0);
        meta.rules.startingGold = mj.value("starting_gold", meta.rules.startingGold);
        meta.rules.startingLumber = mj.value("starting_lumber", meta.rules.startingLumber);
        meta.rules.maxPlayers = mj.value("max_players", meta.rules.maxPlayers);
        meta.rules.teamCount = mj.value("team_count", meta.rules.teamCount);
        meta.rules.victoryCondition = mj.value("victory_condition", meta.rules.victoryCondition);
        meta.rules.heroMaxLevel = mj.value("hero_max_level", meta.rules.heroMaxLevel);
        meta.rules.openWorldHeroMaxLevel = mj.value("open_world_hero_max_level", meta.rules.openWorldHeroMaxLevel);
        meta.rules.maxPartyCompanions = mj.value("max_party_companions", meta.rules.maxPartyCompanions);
        meta.rules.creepUpgradeIntervalSec = mj.value("creep_upgrade_interval_sec", meta.rules.creepUpgradeIntervalSec);
        meta.rules.cameraThirdPersonDistance = mj.value("camera_third_person_distance", meta.rules.cameraThirdPersonDistance);
        meta.rules.cameraPanSpeed = mj.value("camera_pan_speed", meta.rules.cameraPanSpeed);
        meta.rules.forceClassHall = mj.value("force_class_hall", meta.rules.forceClassHall);
        meta.rules.allowCheats = mj.value("allow_cheats", meta.rules.allowCheats);
        meta.rules.enableFogOfWar = mj.value("enable_fog_of_war", meta.rules.enableFogOfWar);
        meta.rules.showMinimap = mj.value("show_minimap", meta.rules.showMinimap);
        meta.rules.dungeonReviveClass = mj.value("dungeon_revive_class", meta.rules.dungeonReviveClass);
        meta.hdArtPackPath = mj.value("hd_art_pack_path", "");
        if (mj.contains("sandbox_config")) {
            meta.sandboxConfig = ParseSandboxConfigJson(mj["sandbox_config"]);
        }
        meta.rules.startingSkillPoints = mj.value("starting_skill_points", meta.rules.startingSkillPoints);
        meta.rules.startingTalentPoints = mj.value("starting_talent_points", meta.rules.startingTalentPoints);
        meta.rules.skillPointsPerLevel = mj.value("skill_points_per_level", meta.rules.skillPointsPerLevel);
        meta.rules.talentPointsPerLevel = mj.value("talent_points_per_level", meta.rules.talentPointsPerLevel);
        meta.rules.talentResetCostGold = mj.value("talent_reset_cost_gold", meta.rules.talentResetCostGold);
        meta.formatVersion = mj.value("format_version", 1);
        constexpr int32_t kSupportedWmapFormat = 2;
        constexpr int32_t kSupportedEntryVersion = 1;
        if (meta.formatVersion > kSupportedWmapFormat) {
            if (outError) {
                *outError = "Unsupported .wmap format_version " + std::to_string(meta.formatVersion) +
                            " (this build supports <= " + std::to_string(kSupportedWmapFormat) + ")";
            }
            return false;
        }
        if (mj.contains("entry_versions") && mj["entry_versions"].is_object()) {
            for (const auto& [entry, value] : mj["entry_versions"].items()) {
                const int32_t ver = value.is_number_integer() ? value.get<int32_t>() : 1;
                meta.entryVersions[entry] = ver;
                const bool coreEntry = entry == "objects.bin" || entry == "terrain.bin" ||
                                       entry == "triggers.luac" || entry == "extras.json";
                if (coreEntry && ver > kSupportedEntryVersion) {
                    if (outError) {
                        *outError = "Unsupported entry version: " + entry + " v" + std::to_string(ver) +
                                    " (this build supports v" + std::to_string(kSupportedEntryVersion) + ")";
                    }
                    return false;
                }
            }
        }
        if (mj.contains("player_slots")) {
            for (const auto& sj : mj["player_slots"]) {
                PlayerSlotDef ps;
                ps.id = sj.value("id", static_cast<int>(meta.playerSlots.size()) + 1);
                ps.name = sj.value("name", "玩家 " + std::to_string(ps.id));
                ps.colorHex = sj.value("color", "FF3B30");
                ps.race = sj.value("race", "human");
                ps.team = sj.value("team", 1);
                ps.computer = sj.value("computer", false);
                ps.active = sj.value("active", true);
                ps.startPos = {sj.value("sx", 16.0f), sj.value("sy", 16.0f)};
                ps.handicapPct = sj.value("handicap", 100);
                meta.playerSlots.push_back(std::move(ps));
            }
        }
        auto readRect = [&mj](const char* key) {
            Rect r{0.0f, 0.0f, 0.0f, 0.0f};
            if (mj.contains(key) && mj[key].is_array() && mj[key].size() >= 4) {
                r.minX = mj[key][0].get<float>();
                r.minY = mj[key][1].get<float>();
                r.maxX = mj[key][2].get<float>();
                r.maxY = mj[key][3].get<float>();
            }
            return r;
        };
        if (mj.contains("player_teams") && mj["player_teams"].is_array()) {
            for (std::size_t i = 0; i < 8 && i < mj["player_teams"].size(); ++i) {
                meta.rules.playerTeam[i] = static_cast<int8_t>(mj["player_teams"][i].get<int>());
            }
        }
        meta.playableRect = readRect("playable_rect");
        meta.cameraBounds = readRect("camera_bounds");
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }

    BakedObjectDB baked;
    if (!baked.deserializeBinary(*objBin)) {
        if (outError) *outError = "Failed to deserialize objects.bin";
        return false;
    }
    TerrainMap terrain;
    if (!terrain.deserializeBinary(*terBin)) {
        if (outError) *outError = "Failed to deserialize terrain.bin";
        return false;
    }

    if (auto smStr = archive.getTextFile("sourcemap.json")) {
        if (!meta.sourceMap.fromJson(*smStr)) {
            Logger::Instance().warn("打包", "sourcemap.json 解析失败，断点/错误行映射将不可用");
        }
    }
    if (auto luaStr = archive.getTextFile("triggers_gen.lua")) {
        meta.generatedLua = *luaStr;
    }

    const SandboxConfig effectiveSandbox = (sandboxCfg == SandboxConfig{})
        ? ClampSandboxConfig(meta.sandboxConfig)
        : ClampSandboxConfig(sandboxCfg);
    if (!outSim.initialize(std::move(baked), std::move(terrain), meta.rngSeed, effectiveSandbox)) {
        if (outError) *outError = "Failed to initialize SimWorld";
        return false;
    }
    outSim.setMapRules(meta.rules);
    // Manifest / map rules already carry techAvailability; also apply explicit disable map defensively.
    for (const auto& [pid, protos] : manifestTechDisabled) {
        for (const auto& proto : protos) outSim.setTechAvailability(pid, proto, false);
    }
    if (auto sourceMapStr = archive.getTextFile("source/map.json")) {
        try {
            auto smj = json::parse(*sourceMapStr);
            if (smj.contains("tech_availability_disabled") && smj["tech_availability_disabled"].is_array()) {
                for (const auto& ej : smj["tech_availability_disabled"]) {
                    if (!ej.is_object() || !ej.contains("protos") || !ej["protos"].is_array()) continue;
                    for (const auto& pj : ej["protos"]) {
                        if (pj.is_string()) outSim.setTechAvailability(ej.value("player", 0), pj.get<std::string>(), false);
                    }
                }
            }
        } catch (...) {}
    }
    (void)manifestMinimapImage;
    (void)manifestVisualAiRulesJson;
    ApplyPlayerSlotsToSim(outSim, meta.playerSlots);
    if (meta.hasCustomAlliances) {
        outSim.alliance() = meta.alliances;
    }
    outSim.worldClock().timeOfDay = std::clamp(meta.initialTimeOfDay, 0.0f, 24.0f);
    outSim.worldClock().dayLengthSec = std::max(10.0f, meta.initialDayLengthSec);
    outSim.worldClock().paused = meta.initialTimePaused;
    outSim.worldClock().weather = static_cast<WeatherType>(std::clamp(meta.initialWeather, 0, 3));
    outSim.setPlayableRect(meta.playableRect);
    if (auto extStr = archive.getTextFile("extras.json")) {
        std::vector<QuestDef> qs; std::vector<CinematicTrackDef> cs;
        std::vector<CustomUiWidgetDef> uis; std::vector<NavBridgeLink> brs;
        std::vector<DialogueTreeDef> dlgs; std::vector<InteractableDef> ints;
        std::vector<CreepCampDef> camps; std::vector<BgmZoneDef> bgms;
        std::vector<WaveDef> waves; std::vector<AiPlayerDef> aiPlayers;
        std::vector<DungeonThemeDef> dThemes; GameBalanceConfig balance;
        PvpBalanceConfig pvpBalance; PvpCustomArenaConfig pvpCustomArena; PvpRewardConfig pvpRewards;
        std::vector<HeroClassKitDef> classKits;
        std::map<int32_t, std::vector<std::string>> techDisabled;
        DeserializeExtrasJson(*extStr, qs, cs, uis, brs, &dlgs, &ints, &camps, &bgms, &waves, &aiPlayers, nullptr,
                              &dThemes, &balance, &meta.heroClassCards, &classKits,
                              nullptr, &techDisabled, &pvpBalance, &pvpCustomArena, &pvpRewards);
        for (const auto& [pid, protos] : techDisabled) {
            for (const auto& proto : protos) outSim.setTechAvailability(pid, proto, false);
        }
        outSim.setInitialQuestsAndUi(std::move(qs), std::move(cs), std::move(uis));
        outSim.setInitialRpgWorldSystems(std::move(dlgs), std::move(ints), std::move(camps), std::move(bgms));
        outSim.setInitialWaveAndAiSystems(std::move(waves), std::move(aiPlayers));
        outSim.setDungeonThemeDefs(std::move(dThemes));
        outSim.setHeroClassKitDefs(std::move(classKits));
        outSim.balanceConfig() = balance;
        outSim.pvpBalanceConfig() = pvpBalance;
        outSim.setCustomPvpArenaConfig(std::move(pvpCustomArena));
        outSim.setPvpRewardConfig(std::move(pvpRewards));
        if (balance.heroAiDefaultEnabled) outSim.setHeroAutoAI(1, true);
        if (!brs.empty()) outSim.rebuildNavMesh(brs);
    }

    if (auto luac = archive.getFile("triggers.luac")) {
        if (!outSim.loadScriptBytecode(*luac, "triggers_gen.lua", meta.sourceMap, outError)) {
            // Bytecode is Lua-version/toolchain bound; fall back to the generated source shipped alongside it.
            if (meta.generatedLua.empty() ||
                !outSim.loadScriptSource(meta.generatedLua, "triggers_gen.lua", meta.sourceMap, outError)) {
                return false;
            }
        }
    } else if (!meta.generatedLua.empty()) {
        if (!outSim.loadScriptSource(meta.generatedLua, "triggers_gen.lua", meta.sourceMap, outError)) {
            return false;
        }
    }

    if (outMeta) *outMeta = std::move(meta);
    return true;
}

bool MapPacker::BootProjectInMemory(const MapProject& project,
                                    SimWorld& outSim,
                                    TranspileResult* outTranspile,
                                    std::string* outError,
                                    const SandboxConfig& sandboxCfg) {
    auto tr = EcaTranspiler::Transpile(project.triggers, project.apiRegistry, "triggers_gen.lua");
    if (!tr.ok) {
        if (outError && !tr.errors.empty()) *outError = tr.errors.front();
        return false;
    }
    BakedObjectDB baked = project.objectDb.bake();
    const SandboxConfig effectiveSandbox = (sandboxCfg == SandboxConfig{})
        ? ClampSandboxConfig(project.sandboxConfig)
        : ClampSandboxConfig(sandboxCfg);
    if (!outSim.initialize(std::move(baked), project.terrain, project.rngSeed, effectiveSandbox)) {
        if (outError) *outError = "Failed to initialize SimWorld";
        return false;
    }
    outSim.setMapRules(project.toMapRules());
    ApplyPlayerSlotsToSim(outSim, project.effectivePlayerSlots());
    if (project.hasCustomAlliances) {
        outSim.alliance() = project.alliances;
    }
    outSim.worldClock().timeOfDay = std::clamp(project.initialTimeOfDay, 0.0f, 24.0f);
    outSim.worldClock().dayLengthSec = std::max(10.0f, project.initialDayLengthSec);
    outSim.worldClock().paused = project.initialTimePaused;
    outSim.worldClock().weather = static_cast<WeatherType>(std::clamp(project.initialWeather, 0, 3));
    outSim.setPlayableRect(project.effectivePlayableRect());
    outSim.setInitialQuestsAndUi(project.quests, project.cinematics, project.customUiWidgets);
    outSim.setInitialRpgWorldSystems(project.dialogues, project.interactables, project.creepCamps, project.bgmZones);
    outSim.setInitialWaveAndAiSystems(project.waves, project.aiPlayers);
    outSim.setDungeonThemeDefs(project.dungeonThemes);
    outSim.setHeroClassKitDefs(project.heroClassKits);
    outSim.balanceConfig() = project.balance;
    outSim.pvpBalanceConfig() = project.pvpBalance;
    outSim.setCustomPvpArenaConfig(project.pvpCustomArena);
    outSim.setPvpRewardConfig(project.pvpRewards);
    if (project.balance.heroAiDefaultEnabled) outSim.setHeroAutoAI(1, true);
    if (!project.navBridges.empty()) outSim.rebuildNavMesh(project.navBridges);
    if (!outSim.loadScriptSource(tr.luaSource, "triggers_gen.lua", tr.sourceMap, outError)) {
        return false;
    }
    if (!project.customLua.empty()) {
        if (!outSim.loadScriptSource(project.customLua, "custom.lua", {}, outError)) {
            return false;
        }
    }
    if (outTranspile) *outTranspile = std::move(tr);
    return true;
}

} // namespace wce
