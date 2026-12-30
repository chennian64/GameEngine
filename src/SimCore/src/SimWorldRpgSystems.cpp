#include <cstdio>
#include "SimCore/SimWorld.hpp"
#include "CoreBase/Logger.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>
#include <unordered_set>

namespace wce {

using json = nlohmann::json;

namespace {

json ItemAffixesToJson(const std::vector<RolledAffix>& affixes) {
    json arr = json::array();
    for (const auto& a : affixes) {
        arr.push_back({{"stat", a.stat}, {"value", a.value}, {"min", a.minValue}, {"max", a.maxValue}});
    }
    return arr;
}

std::vector<RolledAffix> ItemAffixesFromJson(const json& j) {
    std::vector<RolledAffix> out;
    if (!j.is_array()) return out;
    for (const auto& e : j) {
        if (!e.is_object() || !e.contains("stat") || !e["stat"].is_string() || !e.contains("value") ||
            !e["value"].is_number() || out.size() >= 16) continue;
        RolledAffix a;
        a.stat = e["stat"].get<std::string>();
        if (a.stat.empty() || a.stat.size() > 32) continue;
        a.value = e["value"].get<float>();
        a.minValue = (e.contains("min") && e["min"].is_number()) ? e["min"].get<float>() : a.value;
        a.maxValue = (e.contains("max") && e["max"].is_number()) ? e["max"].get<float>() : a.value;
        out.push_back(std::move(a));
    }
    return out;
}

// WoW-style AoE scaling: area damage abilities receive 1/3 of the single-target AP/SP
// coefficient, while chain spells use 0.8x on the first jump (subsequent jumps decay by 0.7).
bool IsAoeDamageAbility(const BakedAbilityProto& ab) noexcept {
    const std::string& fx = ab.spellEffect;
    // Execute is a single-target finisher — must not receive the AoE 1/3 coefficient penalty.
    if (fx == "execute" || fx == "execute_strike") return false;
    // Only treat empty / aoe_damage as AoE when it actually has a real area radius (> 3.6m),
    // preventing single-target / small-cleave strikes (mind_blast, judgement, mortal_strike,
    // sinister_strike, frost_shock, etc.) from being penalized to 1/3 SP / 0.55 weapon scaling.
    if (fx.empty() || fx == "aoe_damage") return ab.aoeRadius > 3.6f;
    if (fx == "zone_dot" || fx == "dash_knockback" || fx == "entangle" ||
        fx == "blink" || fx == "meteor_summon" || fx == "holy_nova") return true;
    if (fx == "chain" || fx == "chain_bounce" || ab.chainBounces > 0) return true;
    if (std::abs(ab.knockbackDist) > 0.05f) return true;
    return false;
}

bool IsChainDamageAbility(const BakedAbilityProto& ab) noexcept {
    const std::string& fx = ab.spellEffect;
    return fx == "chain" || fx == "chain_bounce" || ab.chainBounces > 0;
}
// WoW WotLK AoE rule: an area effect hits at most 10 targets. Excess targets are dropped from the
// target list entirely, so damage, debuffs and CC are capped together (no damage dilution).
constexpr int32_t kAoeTargetCap = 10;

enum class MeleeSkillVisualTier : uint8_t {
    None = 0,
    QuickSlash,
    HeavyFinisher,
    SpinWhirl
};

MeleeSkillVisualTier ClassifyMeleeSkillVisual(const BakedAbilityProto& ab) noexcept {
    if (ab.isPassive || ab.isAura || ab.hitsAllies) return MeleeSkillVisualTier::None;
    const std::string_view id = ab.idStr;
    const std::string_view fx = ab.spellEffect;
    const std::string_view vfx = ab.vfxKind;

    if (id == "ability.wow.bladestorm" || id == "ability.class.whirlwind" ||
        id == "ability.wow.divine_storm" || id == "ability.class.fan_of_knives" ||
        id == "ability.wow.killing_spree" || id == "ability.talent.crash_lightning" ||
        id == "ability.talent.shadow_dance" || id == "ability.talent.blade_flurry" ||
        vfx == "bladestorm" || vfx == "divine_storm" || vfx == "whirlwind_blades" || vfx == "poison_fan") {
        return MeleeSkillVisualTier::SpinWhirl;
    }

    if (fx == "projectile" || fx == "shadow_bolt" || fx == "chain" || fx == "polymorph" ||
        fx == "summon" || fx == "meteor_summon" || fx == "shield" || fx == "dispel" ||
        fx == "cloak_dispel" || fx == "taunt" || fx == "hearthstone" || fx == "zone_hot" ||
        fx == "dash_knockback" || fx == "entangle") {
        return MeleeSkillVisualTier::None;
    }

    if (id == "ability.class.sinister_strike" || id == "ability.class.shadowstep" ||
        id == "ability.warrior.pummel" || id == "ability.rogue.kick" ||
        id == "ability.paladin.rebuke" || id == "ability.druid.skull_bash" ||
        id == "ability.warrior.shield_slam" || id == "ability.paladin.crusader_strike" ||
        id == "ability.druid.shred" || id == "ability.druid.swipe" ||
        id == "ability.rogue.rupture") {
        return MeleeSkillVisualTier::QuickSlash;
    }

    if (id == "ability.wow.mortal_strike" || id == "ability.wow.execute" ||
        id == "ability.class.eviscerate" || id == "ability.wow.kidney_shot" ||
        id == "ability.class.charge" || id == "ability.talent.feral_frenzy" ||
        id == "ability.talent.vendetta_strike" ||
        id == "ability.warrior.bloodthirst" || id == "ability.rogue.backstab" ||
        id == "ability.shaman.stormstrike" ||
        ((fx == "execute" || fx == "execute_strike") && ab.damageSchool == DamageSchool::Physical) ||
        vfx == "mortal_strike" || vfx == "execute" || vfx == "eviscerate" || vfx == "kidney_shot") {
        return MeleeSkillVisualTier::HeavyFinisher;
    }

    if ((ab.targetType == "cone" && ab.damageSchool == DamageSchool::Physical) ||
        (ab.damageSchool == DamageSchool::Physical && ab.weaponDmgPct > 0.0f && ab.castRange <= 6.5f)) {
        return MeleeSkillVisualTier::QuickSlash;
    }

    return MeleeSkillVisualTier::None;
}
} // namespace

void SimWorld::setInitialRpgWorldSystems(std::vector<DialogueTreeDef> dialogues,
                                         std::vector<InteractableDef> interactables,
                                         std::vector<CreepCampDef> creepCamps,
                                         std::vector<BgmZoneDef> bgmZones) {
    dialogues_ = std::move(dialogues);
    interactables_ = std::move(interactables);
    creepCamps_ = std::move(creepCamps);
    bgmZones_ = std::move(bgmZones);
    bgmPlaylistZoneId_.clear();
    bgmPlaylistIndex_ = 0;
    bgmPlaylistElapsedSec_ = 0.0f;
    regionWeatherOverride_ = -1;
    activeRegionId_.clear();
    activeAmbientTrack_.clear();
    activeRegionReverb_ = 0;
    activeRegionReverbWet_ = -1.0f;
    activeRegionReverbDecay_ = -1.0f;
    activeDialogue_ = ActiveDialogueSession{};

    // Hydrate prototype-bound destructibles & block terrain under impassable gates/destructibles!
    for (auto& inter : interactables_) {
        if (!inter.destructibleProtoId.empty()) {
            if (const auto* dp = bakedDb_.getDestructibleById(ProtoId(inter.destructibleProtoId))) {
                if (inter.name.empty()) inter.name = bakedDb_.stringTable().lookup(dp->nameKey);
                if (inter.maxHp <= 0.0f) { inter.maxHp = dp->maxHp; inter.hp = dp->maxHp; }
                if (inter.armor <= 0.0f) inter.armor = dp->armor;
                if (inter.lumberYield <= 0) inter.lumberYield = dp->lumberYield;
                if (inter.lootTableId.empty()) inter.lootTableId = dp->lootTableId;
                if (inter.inlineDrops.empty() && !dp->inlineDrops.empty()) {
                    inter.inlineDrops.reserve(dp->inlineDrops.size());
                    for (const auto& drop : dp->inlineDrops) inter.inlineDrops.emplace_back(drop.itemId, drop.chance);
                }
                if (inter.explosionRadius <= 0.0f) inter.explosionRadius = dp->explosionRadius;
                if (inter.explosionDamage <= 0.0f) inter.explosionDamage = dp->explosionDamage;
                if (inter.sfxHit.empty()) inter.sfxHit = dp->sfxHit;
                if (inter.sfxDeath.empty()) inter.sfxDeath = dp->sfxDeath;
                if (dp->blocksPath) inter.blocksPath = true;
                if (dp->blocksSight) inter.blocksSight = true;
            }
        }
        if ((inter.kind == InteractableKind::DestructibleGate || inter.blocksPath) && !inter.destroyed) {
            terrain_.applyBlockBrush(inter.pos.x, inter.pos.y, std::max(1.0f, inter.radius), true);
        }
    }
}

std::string SimWorld::spawnDestructibleFromProto(std::string_view destructibleProtoId, float x, float y, std::string_view customId) {
    const auto* dp = bakedDb_.getDestructibleById(ProtoId(destructibleProtoId));
    if (!dp) return {};

    InteractableDef inter;
    inter.id = customId.empty()
               ? ("dest." + std::to_string(interactables_.size() + 1) + "." + dp->idStr)
               : std::string(customId);
    inter.name = bakedDb_.stringTable().lookup(dp->nameKey);
    inter.kind = (!dp->lootTableId.empty() || dp->lumberYield > 0)
                 ? InteractableKind::DestructibleChest
                 : InteractableKind::DestructibleGate;
    inter.pos = {x, y};
    inter.radius = std::max(0.35f, dp->collisionRadius);
    inter.maxHp = std::max(1.0f, dp->maxHp);
    inter.hp = inter.maxHp;
    inter.destroyed = false;
    inter.active = true;
    inter.lootTableId = dp->lootTableId;
    for (const auto& drop : dp->inlineDrops) inter.inlineDrops.emplace_back(drop.itemId, drop.chance);
    inter.destructibleProtoId = dp->idStr;
    inter.armor = dp->armor;
    inter.lumberYield = dp->lumberYield;
    inter.blocksPath = dp->blocksPath;
    inter.blocksSight = dp->blocksSight;
    inter.explosionRadius = dp->explosionRadius;
    inter.explosionDamage = dp->explosionDamage;
    inter.sfxHit = dp->sfxHit;
    inter.sfxDeath = dp->sfxDeath;

    if (inter.blocksPath) {
        terrain_.applyBlockBrush(inter.pos.x, inter.pos.y, std::max(0.8f, inter.radius), true);
        navMeshDirty_ = true;
        ++terrainPathingRevision_;
    }
    std::string outId = inter.id;
    interactables_.push_back(std::move(inter));
    return outId;
}

void SimWorld::setAlliance(int32_t a, int32_t b, std::string_view rel) {
    if (rel == "ally") {
        alliance_.setRelation(a, b, AllianceState::Ally, true, true, true);
    } else if (rel == "neutral" || rel == "neutral_friendly") {
        alliance_.setRelation(a, b, AllianceState::NeutralFriendly, true, false, false);
    } else if (rel == "neutral_hostile") {
        alliance_.setRelation(a, b, AllianceState::NeutralHostile, true, false, false);
    } else {
        alliance_.setRelation(a, b, AllianceState::Enemy, true, false, false);
    }
}

bool SimWorld::areAllies(int32_t a, int32_t b) const {
    return alliance_.isAlly(a, b);
}

bool SimWorld::isUnitVisibleTo(EntityHandle target, int32_t viewerOwner) const {
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(te);
    if (id.dead) return false;
    if (alliance_.isAlly(viewerOwner, id.owner) || id.owner == 0) return true;
    const auto& bl = registry_.get<BuffListComp>(te);
    if (!bl.isStealthed()) return true;

    // Stealthed enemy is visible if an allied True Sight detector is in range,
    // OR (in PvP hero-vs-hero) if an allied unit stands within deterministic proximity detection radius with LoS.
    const auto& tPos = registry_.get<TransformComp>(te).pos;
    const bool pvpHeroStealth = id.isHero && isParticipantOwner(id.owner) && isParticipantOwner(viewerOwner);
    int32_t targetLv = id.unitLevel;
    if (const auto* tprog = registry_.try_get<HeroProgressComp>(te)) targetLv = tprog->level;

    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& did = registry_.get<UnitIdentityComp>(e);
        if (did.dead || !alliance_.sharesVision(viewerOwner, did.owner)) continue;
        const Vec2 dPos = registry_.get<TransformComp>(e).pos;
        const auto* dp = bakedDb_.getUnit(did.protoIndex);
        if (dp && dp->hasTrueSight) {
            const float r = dp->trueSightRange;
            if (Vec2::distanceSq(dPos, tPos) <= r * r) {
                return true;
            }
        }
        if (pvpHeroStealth) {
            int32_t viewerLv = did.unitLevel;
            if (const auto* dprog = registry_.try_get<HeroProgressComp>(e)) viewerLv = dprog->level;
            float detectR = ComputePvpStealthDetectRadius(pvpBalance_, viewerLv, targetLv);
            if (registry_.get<StatsComp>(e).pvpShadowSightTicks > 0) {
                detectR = std::max(detectR, pvpBalance_.shadowSightDetectRadius);
            }
            if (Vec2::distanceSq(dPos, tPos) <= detectR * detectR &&
                hasCombatLineOfSight(dPos, tPos, MovementType::Ground)) {
                return true;
            }
        }
    }
    return false;
}

void SimWorld::setUnitAegisRevive(EntityHandle h, bool enabled) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    if (!registry_.all_of<UnitInstanceMetaComp>(e)) registry_.emplace<UnitInstanceMetaComp>(e);
    registry_.get<UnitInstanceMetaComp>(e).hasAegisRevive = enabled;
}

bool SimWorld::isBossImmuneToCc(entt::entity e) const noexcept {
    if (e == entt::null) return false;
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    if (!id || id->isHero) return false;
    if (id->unitRank == UnitRank::Boss) return true;
    if (const auto* ai = registry_.try_get<MonsterAIComp>(e); ai && ai->profile == AIProfile::BossCaster) return true;
    if (const auto* proto = bakedDb_.getUnit(id->protoIndex)) {
        if (proto->aiProfile == AIProfile::BossCaster || proto->idStr.starts_with("unit.boss.")) return true;
    }
    return false;
}

void SimWorld::addBuffFromSource(EntityHandle source, EntityHandle target, std::string_view buffId, float durationOverride,
                                 bool periodicRefresh) {
    entt::entity e = resolveEntity(target);
    if (e == entt::null) return;
    // Dead units skip updateBuffs, so a buff applied to a corpse would never tick down or expire.
    const auto* idc = registry_.try_get<UnitIdentityComp>(e);
    if (idc && idc->dead) return;
    if (isThirdPartyBlockedByDuel(source, target)) return;
    const auto* bp = bakedDb_.getBuffById(ProtoId(buffId));
    if (!bp) return;

    // v49: PvP Taunt Immunity — taunt works on monsters, bosses, and player pets/summons,
    // but never forcibly overrides a live player hero's target in PvP.
    const bool pvpContext = isPvpDamageContext(source, target);
    if (bp->isTaunted && idc && idc->isHero && pvpContext) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("免疫嘲讽", pos.x, pos.y);
        return;
    }

    // Leash Evade Immunity: evading monsters returning home ignore all harmful debuffs/CC.
    if (bp->isHarmful) {
        if (const auto* ai = registry_.try_get<MonsterAIComp>(e); ai && ai->state == AIState::ReturnLeash) {
            auto pos = registry_.get<TransformComp>(e).pos;
            showFloatingText("脱战免疫!", pos.x, pos.y);
            return;
        }
    }

    auto& bl = registry_.get<BuffListComp>(e);
    auto& stats = registry_.get<StatsComp>(e);

    // Boss Hard-CC Immunity: bosses ignore hard CC (stun, sheep, root, silence, disarm, slow),
    // but Taunt (threat forcing) STILL WORKS on bosses (WoW behavior — tanks must be able to taunt bosses back off DPS).
    bool pureCcBlocked = false;
    if (bp->isHarmful && isBossImmuneToCc(e)) {
        pureCcBlocked = bp->isStunned || bp->isPolymorph || bp->isRooted || bp->isSilenced ||
                        bp->isDisarmed || bp->moveSpeedPct < 0.0f;
    }
    // v49: Brief CC immunity window right after casting Gladiator Medallion (pvpCcImmuneTicks).
    if (bp->isHarmful && stats.pvpCcImmuneTicks > 0 &&
        (bp->isStunned || bp->isPolymorph || bp->isRooted || bp->isSilenced || bp->isDisarmed)) {
        pureCcBlocked = true;
    }

    // P0-6: 形态/姿态/守护/圣印互斥 —— 施加同一 formGroup 的新形态时移除其它激活形态
    if (!bp->formGroup.empty()) {
        for (auto it = bl.active.begin(); it != bl.active.end();) {
            const auto* obp = bakedDb_.getBuffById(it->buffId);
            if (it->buffId == bp->id || !obp || obp->formGroup != bp->formGroup) {
                ++it;
                continue;
            }
            removeBuffModifiers(stats, it->instanceId);
            it = bl.active.erase(it);
        }
    }

    if (pureCcBlocked && bp->dotPerSec <= 0.0f) {
        // Pure CC with no damage component: reject completely (show a subtle immune float so the player gets feedback).
        if (!bp->isStealth) showFloatingText("免疫控制", registry_.get<TransformComp>(e).pos.x, registry_.get<TransformComp>(e).pos.y);
        return;
    }

    // Detect re-application of a buff the target already has.
    // P2-2: ONLY a periodic aura refresh (periodicRefresh == true, same source + same buff still
    // active, e.g. the 0.5s passive-aura pulse) skips DR progression. A genuine same-source re-cast
    // of a CC ability now advances the DR table like any other application, so a short-CD CC can
    // never chain-stun forever just because its source happens to be identical.
    bool refreshSameSourceBuff = false;
    int32_t prevSameBuffRemainTicks = 0;
    for (const auto& b : bl.active) {
        if (b.buffId != bp->id) continue;
        if (bp->stackRule == 2 && b.source != source) continue;
        prevSameBuffRemainTicks = std::max(prevSameBuffRemainTicks, b.remainingTicks < 0 ? 0x7FFFFFFF : b.remainingTicks);
        if (periodicRefresh && b.source == source) {
            refreshSameSourceBuff = true;
            break;
        }
    }

    // WoW Crowd-Control Diminishing Returns (DR: 100% -> 50% -> 25% -> Immune, 18s reset window)
    DrCategory drCat = DrCategory::None;
    float drMult = 1.0f;
    bool drImmuneBlocked = false;
    if (bp->isHarmful && !pureCcBlocked) {
        drCat = ClassifyBuffDrCategory(bp->isStunned, bp->isPolymorph, bp->isRooted, bp->isSilenced, bp->isDisarmed);
        if (drCat != DrCategory::None) {
            auto& dr = bl.drTrackers[static_cast<std::size_t>(drCat)];
            if (refreshSameSourceBuff) {
                // Periodic refresh of the exact same buff from the same caster keeps current DR tier.
                drMult = (dr.stage <= 1) ? 1.0f : (dr.stage == 2 ? 0.50f : 0.25f);
            } else if (dr.stage >= 3) {
                drImmuneBlocked = true;
                auto pos = registry_.get<TransformComp>(e).pos;
                showFloatingText(std::format("{}递减免疫!", DrCategoryNameZh(drCat)), pos.x, pos.y);
                if (bp->dotPerSec <= 0.0f) {
                    return; // Pure CC rejected on DR immunity (do not refresh reset timer or extend active CC)
                }
            } else {
                drMult = (dr.stage == 0) ? 1.0f : (dr.stage == 1 ? 0.50f : 0.25f);
                dr.stage = std::min(3, dr.stage + 1);
                dr.resetTicks = BuffListComp::kDrResetTicks;
                if (drMult < 0.99f) {
                    auto pos = registry_.get<TransformComp>(e).pos;
                    showFloatingText(std::format("{}递减 {:.0f}%", DrCategoryNameZh(drCat), drMult * 100.0f), pos.x, pos.y);
                }
            }
        }
    }

    float dur = durationOverride > 0.0f ? durationOverride : bp->duration;
    // v49: Cap single hard-CC base duration in PvP before DR multiplier is applied.
    if (!drImmuneBlocked && drCat != DrCategory::None && pvpContext) {
        dur = ClampPvpHardCcDurationSec(pvpBalance_, dur);
    }
    if (!drImmuneBlocked && drCat != DrCategory::None && drMult < 0.99f) {
        dur *= drMult;
    }
    // duration <= 0 in the prototype means a permanent aura/buff (remainingTicks = -1, never auto-expires).
    const bool permanent = (durationOverride <= 0.0f && bp->duration <= 0.0f);
    int32_t ticks = permanent ? -1 : std::max(1, static_cast<int32_t>(std::lround(dur * kFixedTickHz)));
    if (!permanent && prevSameBuffRemainTicks >= 0x7FFFFFFF) {
        // Active permanent buff is only converted to timed when an explicit durationOverride is supplied.
        if (durationOverride <= 0.0f) ticks = -1;
    } else if (!permanent && !drImmuneBlocked && drCat != DrCategory::None && bp->stackRule != 2 && prevSameBuffRemainTicks > ticks) {
        // Overlapping shorter DR-reduced CC must not prematurely clip an active longer CC.
        ticks = prevSameBuffRemainTicks;
    }

    int32_t newStacks = 1;
    int32_t prevDotAccum = 0;
    uint64_t reusedInstId = 0;
    auto updateIt = bl.active.end();
    const int32_t stackCap = std::max(1, bp->maxStacks);
    if (bp->stackRule == 2) {
        // Same source re-applying refreshes its own instance in place (preserving slot & instanceId).
        for (auto it = bl.active.begin(); it != bl.active.end(); ++it) {
            if (it->buffId == bp->id && it->source == source) {
                const int32_t newTicks = (permanent || it->remainingTicks < 0) ? -1 : std::max(it->remainingTicks, ticks);
                it->remainingTicks = newTicks;
                it->totalTicks = newTicks > 0 ? newTicks : 0;
                return;
            }
        }
        // Independent: never merge; keep at most maxStacks separate instances, evict the oldest.
        int32_t sameCount = 0;
        auto oldest = bl.active.end();
        for (auto it = bl.active.begin(); it != bl.active.end(); ++it) {
            if (it->buffId == bp->id) {
                ++sameCount;
                if (oldest == bl.active.end()) oldest = it;
            }
        }
        if (sameCount >= stackCap && oldest != bl.active.end()) {
            prevDotAccum = oldest->dotTickAccum;
            removeBuffModifiers(stats, oldest->instanceId);
            // Reuse the evicted oldest slot in place so other buff slots do not shift.
            updateIt = oldest;
            reusedInstId = oldest->instanceId;
        }
    } else {
        for (auto it = bl.active.begin(); it != bl.active.end(); ++it) {
            if (it->buffId == bp->id) {
                // Refresh keeps the current stack count; Stack adds one up to the cap.
                newStacks = (bp->stackRule == 0) ? std::max(1, it->stacks) : std::min(stackCap, it->stacks + 1);
                prevDotAccum = it->dotTickAccum;
                removeBuffModifiers(stats, it->instanceId);
                // Update in place below: keep original position and instanceId so slots never jump.
                updateIt = it;
                reusedInstId = it->instanceId;
                break;
            }
        }
    }

    uint64_t instId = reusedInstId != 0 ? reusedInstId : nextBuffInstanceId_++;

    // Strip CC flags & movement slow for CC-immune bosses or DR-immune targets; keep armor/DoT and positive/utility effects intact.
    const bool blockCc = pureCcBlocked || drImmuneBlocked;
    const float movePct = (pureCcBlocked && bp->moveSpeedPct < 0.0f) ? 0.0f : bp->moveSpeedPct;
    const bool ccFlags = !blockCc;

    if (movePct != 0.0f) stats.moveSpeed.addModifier({instId, ModifierOp::Percent, movePct * newStacks, 0});
    if (bp->armorFlat != 0.0f) stats.armor.addModifier({instId, ModifierOp::Flat, bp->armorFlat * newStacks, 0});
    // Hunter Aspect of the Monkey: +8% dodge (flat chance added to the dodgeChance ModifierStack).
    if (bp->id == ProtoId("buff.class.aspect_monkey")) {
        stats.dodgeChance.addModifier({instId, ModifierOp::Flat, 0.08f * newStacks, 0});
    }
    if (bp->damagePct != 0.0f) stats.attackDamage.addModifier({instId, ModifierOp::Percent, bp->damagePct * newStacks, 0});
    // Attack speed buffs must feed StatsComp::attackSpeedPct (consumed by effectiveAttacksPerSecond()).
    if (bp->attackSpeedPct != 0.0f) stats.attackSpeedPct.addModifier({instId, ModifierOp::Flat, bp->attackSpeedPct * newStacks, 0});
    if (bp->threatPct != 0.0f) stats.threatPct.addModifier({instId, ModifierOp::Flat, bp->threatPct * newStacks, 0});
    if (bp->spellHastePct != 0.0f) stats.spellHastePct.addModifier({instId, ModifierOp::Flat, bp->spellHastePct * newStacks, 0});
    if (bp->meleeHastePct != 0.0f) stats.meleeHastePct.addModifier({instId, ModifierOp::Flat, bp->meleeHastePct * newStacks, 0});
    if (bp->rangedHastePct != 0.0f) stats.rangedHastePct.addModifier({instId, ModifierOp::Flat, bp->rangedHastePct * newStacks, 0});
    if (bp->hastePct != 0.0f) stats.hastePct.addModifier({instId, ModifierOp::Flat, bp->hastePct * newStacks, 0});

    // v39: Snapshot caster spell haste for non-physical DoTs so haste accelerates tick frequency while preserving full per-tick damage
    int32_t dotIntervalTicks = static_cast<int32_t>(kFixedTickHz);
    if (bp->dotPerSec > 0.0f && bp->dotSchool != DamageSchool::Physical && source.valid()) {
        if (entt::entity se = resolveEntity(source); se != entt::null) {
            const float sh = registry_.get<StatsComp>(se).effectiveSpellHaste();
            const float rawTicks = static_cast<float>(kFixedTickHz) / std::max(0.50f, 1.0f + sh);
            dotIntervalTicks = std::clamp(static_cast<int32_t>(std::lround(rawTicks)), 10, static_cast<int32_t>(kFixedTickHz) * 2);
        }
    }

    // Snapshot caster AP/SP/Healing Power for DoTs and Shields so they scale into Lv.60 endgame.
    float scaledDotPerSec = bp->dotPerSec * static_cast<float>(newStacks);
    float scaledShield = bp->shieldAbsorb;
    if (source.valid()) {
        if (entt::entity se = resolveEntity(source); se != entt::null && registry_.get<UnitIdentityComp>(se).isHero) {
            const auto& srcSt = registry_.get<StatsComp>(se);
            if (bp->dotPerSec > 0.0f) {
                const float spMult = static_cast<float>(std::max(0.5, srcSt.spellPower.value()));
                // Scale DoTs proportionally to base dotPerSec so weak Lv.1/utility DoTs stay accurate
                // while Lv.60 AP/SP gear meaningfully scales DoT DPS (physical up to +150%, spell up to +450%).
                const float statScale = (bp->dotSchool == DamageSchool::Physical)
                    ? std::min(1.5f, static_cast<float>(std::max(0.0, srcSt.attackPower.value())) * 0.0005f)
                    : std::min(4.5f, static_cast<float>(std::max(0.0, srcSt.spellDamage.value())) * 0.0014f * spMult);
                scaledDotPerSec = bp->dotPerSec * (1.0f + statScale) * static_cast<float>(newStacks);
            }
            if (bp->shieldAbsorb > 0.0f) {
                const float spMult = static_cast<float>(std::max(0.5, srcSt.spellPower.value()));
                const float healBonus = srcSt.healingPower() * 0.65f;
                const float healMult = (1.0f + static_cast<float>(srcSt.healPct.value())) * heroSpecHealMult(se);
                scaledShield = (bp->shieldAbsorb + healBonus) * spMult * healMult;
            }
        }
    }
    if (scaledShield > 0.0f) {
        scaledShield = applyPvpHealingScale(source, target, scaledShield);
    }
    if (bp->isHarmful && pvpContext) {
        markPvpCombatIfNeeded(source, target);
    }

    ActiveBuff ab;
    ab.instanceId = instId;
    ab.buffId = bp->id;
    ab.source = source;
    ab.remainingTicks = ticks;
    ab.totalTicks = ticks > 0 ? ticks : 0;
    ab.dotPerSec = scaledDotPerSec;
    ab.dotTickDamage = ab.dotPerSec; // 1.0s base tick damage stays intact when haste speeds up ticks
    ab.dotSchool = bp->dotSchool;
    ab.dotTickInterval = dotIntervalTicks;
    ab.dotTickAccum = prevDotAccum;
    ab.isPolymorph = ccFlags && bp->isPolymorph;
    ab.isRooted = ccFlags && bp->isRooted;
    ab.breakOnDamage = bp->breakOnDamage;
    ab.isStunned = ccFlags && bp->isStunned;
    ab.isSilenced = ccFlags && bp->isSilenced;
    ab.isDisarmed = ccFlags && bp->isDisarmed;
    ab.isTaunted = ccFlags && bp->isTaunted;
    ab.tauntSource = ab.isTaunted ? source : kInvalidEntity;
    ab.isInvulnerable = bp->isInvulnerable;
    ab.isStealth = bp->isStealth;
    ab.isHarmful = bp->isHarmful;
    ab.dispelType = bp->dispelType;
    ab.stacks = newStacks;
    ab.maxStacks = (bp->stackRule == 2) ? 1 : stackCap;
    ab.shieldRemaining = scaledShield;
    ab.drCategory = ccFlags ? drCat : DrCategory::None;
    if (updateIt != bl.active.end()) *updateIt = ab;
    else bl.active.push_back(ab);

    // Interrupt channeling immediately on Stun / Silence / Polymorph!
    if ((ab.isStunned || ab.isSilenced || ab.isPolymorph) && registry_.all_of<ChannelingComp>(e)) {
        auto& ch = registry_.get<ChannelingComp>(e);
        if (ch.active) {
            ch.active = false;
            auto pos = registry_.get<TransformComp>(e).pos;
            showFloatingText("施法被打断!", pos.x, pos.y);
        }
    }

    // Taunt immediately forces target & copies top threat + bonus so OT thresholds never block Taunt!
    if (ab.isTaunted && source.valid()) {
        registry_.get<CombatComp>(e).currentTarget = source;
        if (registry_.all_of<MonsterAIComp>(e)) {
            auto& ai = registry_.get<MonsterAIComp>(e);
            float topThreat = 0.0f;
            float srcThreat = 0.0f;
            for (const auto& te : ai.threatTable) {
                topThreat = std::max(topThreat, te.threat);
                if (te.source == source) srcThreat = te.threat;
            }
            // Top the taunter up to just above the current leader instead of stacking a flat +5000 every time.
            const float needed = std::max(0.0f, topThreat * 1.25f + 50.0f - srcThreat);
            ai.addThreat(source, needed);
            ai.primaryThreatTarget = source;
        }
    }
}

int32_t SimWorld::dispelBuffs(EntityHandle target, bool harmfulOnly) {
    return dispelBuffsMasked(target, harmfulOnly, 0x1E);
}

// P1-2: 驱散权限掩码 —— mask 位 N 表示可驱散 dispelType N（1=魔法 2=诅咒 3=疾病 4=中毒）
int32_t SimWorld::dispelBuffsMasked(EntityHandle target, bool harmfulOnly, int32_t mask) {
    entt::entity e = resolveEntity(target);
    if (e == entt::null) return 0;
    auto& bl = registry_.get<BuffListComp>(e);
    auto& stats = registry_.get<StatsComp>(e);
    int32_t removed = 0;
    for (auto it = bl.active.begin(); it != bl.active.end();) {
        const bool dispellable = it->dispelType != 0 && (mask & (1 << it->dispelType)) != 0;
        if (dispellable && (!harmfulOnly || it->isHarmful)) {
            removeBuffModifiers(stats, it->instanceId);
            it = bl.active.erase(it);
            ++removed;
        } else {
            ++it;
        }
    }
    if (removed > 0) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("驱散 {} 个状态", removed), pos.x, pos.y);
    }
    return removed;
}

void SimWorld::executeAbilityPayload(EntityHandle caster, const BakedAbilityProto& abRaw, float x, float y, int32_t level,
                                     EntityHandle targetUnit) {
    entt::entity ce = resolveEntity(caster);
    if (ce == entt::null) return;
    // Attribute every damage/heal logged inside this payload to the ability being resolved.
    struct ActiveAbilityNameGuard {
        std::string& slot;
        std::string prev;
        ActiveAbilityNameGuard(std::string& s, const std::string& name) : slot(s), prev(std::move(s)) { slot = name; }
        ~ActiveAbilityNameGuard() { slot = std::move(prev); }
    } activeAbilityGuard(activeAbilityName_, bakedDb_.stringTable().lookup(abRaw.nameKey));
    int32_t casterOwner = registry_.get<UnitIdentityComp>(ce).owner;
    // 天赋可放大范围半径 / 施法距离：后续所有结算统一使用缩放后的副本
    const TalentAbilityMods tmods = computeTalentAbilityMods(ce, abRaw.idStr);
    BakedAbilityProto abTuned = abRaw;
    abTuned.aoeRadius = abRaw.aoeRadius * tmods.radiusMult;
    abTuned.castRange = abRaw.castRange * tmods.rangeMult;
    const BakedAbilityProto& ab = abTuned;
    // 炉石：读条完成后传送回出生点（副本内先出本并返回主世界出生点）
    if (ab.spellEffect == "hearthstone") {
        const Vec2 hpos = registry_.get<TransformComp>(ce).pos;
        playSpellVfx("blink", hpos.x, hpos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.8f);
        Vec2 destPos = hpos;
        if (dungeonState_.active) {
            exitDungeon();
            if (EntityHandle mh = getMainHero(casterOwner); mh.valid()) {
                getUnitPos(mh, destPos.x, destPos.y);
            } else {
                destPos = resolvePlayerHomePos(casterOwner);
            }
        } else {
            destPos = teleportPlayerHeroesHome(casterOwner);
        }
        if (casterOwner >= 0 && casterOwner < 8) {
            hearthstoneCooldownTicks_[static_cast<std::size_t>(casterOwner)] = 300 * kFixedTickHz;
        }
        showFloatingText("炉石传送!", destPos.x, destPos.y);
        return;
    }
    auto& casterStats = registry_.get<StatsComp>(ce);
    const MeleeSkillVisualTier meleeTier = ClassifyMeleeSkillVisual(ab);
    bool skillCrit = false;
    int32_t spentComboPoints = 0;
    bool executeEmpowered = false;
    struct MeleeVictimHit {
        EntityHandle handle;
        Vec2 pos;
    };
    std::vector<MeleeVictimHit> meleeVictims;
    auto spellOrHit = [&](EntityHandle tgt, float amount, DamageType dt2, bool canBlk, DamageSchool sch, bool allowAvoidance = true) -> bool {
        if (amount <= 0.0f) return true;
        entt::entity tE = resolveEntity(tgt);
        if (tE == entt::null) return false;
        const Vec2 tPos = registry_.get<TransformComp>(tE).pos;
        float missP = 0.0f;
        MeleeOutcome specialOutcome = MeleeOutcome::Hit;
        const bool isPhysicalHit = (sch == DamageSchool::Physical);
        if (!isPhysicalHit) {
            const auto& tId = registry_.get<UnitIdentityComp>(tE);
            const auto& cId = registry_.get<UnitIdentityComp>(ce);
            const auto* tProto = bakedDb_.getUnit(tId.protoIndex);
            bool isBoss = (tId.unitRank == UnitRank::Boss);
            if (!isBoss && tProto) {
                const std::string& pid = tProto->idStr;
                isBoss = pid.starts_with("unit.boss.") || pid == "unit.wow.ragnaros" ||
                         pid == "unit.wow.lich_king" || pid == "unit.wow.illidan";
            }
            missP = casterStats.spellMissAgainstTarget(tId.isHero, isBoss);
            int32_t atkLvl = cId.unitLevel;
            if (const auto* cp = registry_.try_get<HeroProgressComp>(ce)) atkLvl = cp->level;
            int32_t defLvl = tId.unitLevel;
            if (const auto* tp = registry_.try_get<HeroProgressComp>(tE)) defLvl = tp->level;
            int32_t deficit = defLvl - atkLvl;
            if (deficit >= 3) {
                float extra = std::clamp(static_cast<float>(deficit - 2) * 0.04f, 0.0f, 0.28f);
                missP = std::clamp(missP + std::max(0.0f, extra - static_cast<float>(casterStats.spellHitChance.value()) * 0.5f), 0.0f, 0.45f);
            }
            if (missP > 0.0f && rng_.nextFloat01() < missP) {
                showFloatingText("法术抵抗", tPos.x, tPos.y);
                return false;
            }
        } else {
            if (ab.weaponDmgPct > 0.0f) {
                const auto& tId = registry_.get<UnitIdentityComp>(tE);
                int32_t defLvl = tId.unitLevel;
                if (const auto* tp = registry_.try_get<HeroProgressComp>(tE)) defLvl = tp->level;
                tryGainWeaponSkillOnAttack(ce, caster, casterStats.mainHandWeaponType, defLvl);
            }
            if (allowAvoidance) {
                // WoW 黄色命中：物理技能逐目标掷 未命中 → 躲闪 → 招架 → 格挡 攻击表。
                // 未命中/躲闪/招架 = 整次规避（无伤害、不挂 debuff/控制）；格挡 = 减伤后照常生效。
                const bool rangedPhysSkill = (casterStats.usesRangedWeapon || ab.castRange > 5.0f);
                specialOutcome = RollSpecialAttackOutcome(caster, tgt, rangedPhysSkill);
                if (specialOutcome == MeleeOutcome::Miss) {
                    showFloatingText("未命中!", tPos.x, tPos.y);
                    return false;
                }
                if (specialOutcome == MeleeOutcome::Dodge) {
                    showFloatingText("闪避!", tPos.x, tPos.y);
                    return false;
                }
                if (specialOutcome == MeleeOutcome::Parry) {
                    showFloatingText("招架!", tPos.x, tPos.y);
                    return false;
                }
                if (specialOutcome == MeleeOutcome::Block && !canBlk) specialOutcome = MeleeOutcome::Hit;
            }
        }
        if (meleeTier != MeleeSkillVisualTier::None) {
            bool alreadySeen = false;
            for (const auto& mv : meleeVictims) {
                if (mv.handle == tgt) { alreadySeen = true; break; }
            }
            if (!alreadySeen) meleeVictims.push_back({tgt, tPos});
        }
        const bool suppressPerHitMeleeFx = (meleeTier != MeleeSkillVisualTier::None);
        const float hpBeforeHit = registry_.get<StatsComp>(tE).hp;
        if (isPhysicalHit && allowAvoidance) {
            // 攻击表已结算：preResolvedMelee=true 传入结果，由 dealDamageEx 只做格挡减伤（不再重复掷骰）
            dealDamageEx(caster, tgt, amount, dt2, canBlk, sch, false, false, true, specialOutcome,
                         skillCrit, suppressPerHitMeleeFx, suppressPerHitMeleeFx);
        } else {
            dealDamageEx(caster, tgt, amount, dt2, canBlk, sch, false, false, false, MeleeOutcome::Hit,
                         skillCrit, suppressPerHitMeleeFx, suppressPerHitMeleeFx);
        }
        if (ab.lifestealRatio > 0.001f) {
            const float dealt = std::max(0.0f, hpBeforeHit - registry_.get<StatsComp>(tE).hp);
            if (dealt > 0.5f) {
                const float lsHeal = applyPvpHealingScale(caster, caster, dealt * ab.lifestealRatio);
                if (lsHeal > 0.5f) {
                    const float beforeSelf = casterStats.hp;
                    casterStats.hp = std::min(static_cast<float>(casterStats.maxHp.value()), casterStats.hp + lsHeal);
                    const float effLs = std::max(0.0f, casterStats.hp - beforeSelf);
                    if (effLs > 0.5f) {
                        recordHealingStat(caster, effLs, false);
                        const Vec2 cPos = registry_.get<TransformComp>(ce).pos;
                        showFloatingText(std::format("+{:.0f}", effLs), cPos.x, cPos.y);
                    }
                }
            }
        }
        return true;
    };
    // WoW target-list truncation: filter to enemies, then drop everything past the cap
    // (ab.maxTargets overrides the global 10). Damage, debuffs and CC share the same list.
    auto collectEnemies = [&](const std::vector<EntityHandle>& victims, float cx, float cy) {
        std::vector<EntityHandle> out;
        out.reserve(victims.size());
        for (EntityHandle vh : victims) {
            if (alliance_.isEnemy(casterOwner, getUnitOwner(vh))) out.push_back(vh);
        }
        const int32_t cap = (ab.maxTargets > 0) ? ab.maxTargets : kAoeTargetCap;
        if (static_cast<int32_t>(out.size()) > cap) {
            std::sort(out.begin(), out.end(), [&](EntityHandle a, EntityHandle b) {
                float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
                getUnitPos(a, ax, ay);
                getUnitPos(b, bx, by);
                const float da = Vec2::distanceSq({ax, ay}, {cx, cy});
                const float db = Vec2::distanceSq({bx, by}, {cx, cy});
                if (da != db) return da < db;
                return a.index < b.index;
            });
            out.resize(static_cast<std::size_t>(cap));
        }
        return out;
    };
    // WoW party/raid support: hero group heals/buffs cover heroes plus their summons only
    // (soldiers and towers are no longer covered); monsters keep supporting their own faction.
    auto collectSupport = [&](const std::vector<EntityHandle>& victims) {
        std::vector<EntityHandle> out;
        out.reserve(victims.size());
        for (EntityHandle vh : victims) {
            if (isPartySupportTarget(caster, vh)) out.push_back(vh);
        }
        return out;
    };
    // WoW single-target resolution: the locked unit, else the unit closest to the click point.
    auto pickSingle = [&](float px, float py, bool wantAlly) -> EntityHandle {
        if (targetUnit.valid()) {
            entt::entity te = resolveEntity(targetUnit);
            if (te != entt::null && !registry_.get<UnitIdentityComp>(te).dead) return targetUnit;
        }
        EntityHandle best = kInvalidEntity;
        float bestD2 = 1e30f;
        for (EntityHandle cand : getUnitsInRange(px, py, std::max(2.0f, ab.aoeRadius), -1)) {
            entt::entity candE = resolveEntity(cand);
            if (candE == entt::null) continue;
            const auto& candId = registry_.get<UnitIdentityComp>(candE);
            if (candId.dead) continue;
            const bool factionOk = wantAlly ? (candId.owner == casterOwner || alliance_.isAlly(casterOwner, candId.owner))
                                            : alliance_.isEnemy(casterOwner, candId.owner);
            if (!factionOk) continue;
            float cx = 0.0f, cy = 0.0f;
            if (!getUnitPos(cand, cx, cy)) continue;
            const float d2 = Vec2::distanceSq({cx, cy}, {px, py});
            if (d2 < bestD2) { bestD2 = d2; best = cand; }
        }
        return best;
    };
    float spellPwr = static_cast<float>(casterStats.spellPower.value());
    // WoW-style AoE rule: area / multi-target damage gets 1/3 of the AP/SP coefficient
    // (single-target: 0.35 AP / 0.85 SP; AoE: ~0.117 AP / ~0.283 SP; chain first jump: 0.8x).
    float coeffMult = 1.0f;
    if (IsChainDamageAbility(ab)) coeffMult = 0.8f;
    else if (IsAoeDamageAbility(ab)) coeffMult = 1.0f / 3.0f;
    // Per-ability AP/SP coefficient scalar from the schema (default 1.0 = the baselines below).
    coeffMult *= std::max(0.05f, ab.coeffPct);
    const bool isPhysSkill = (ab.damageSchool == DamageSchool::Physical);
    // Physical abilities scale with Attack Power (AP), not the Intellect-derived spellPower multiplier.
    // Previously physical skills were multiplied by spellPower (~3-5x for high-INT mages/priests but ~1.1x
    // for low-INT warriors) and their AoE AP coefficient was cut to 1/3, starving warrior damage late-game.
    const float physCoeff = (IsAoeDamageAbility(ab) ? 0.30f : 0.45f) * std::max(0.05f, ab.coeffPct);
    float apBonus = std::max(0.0f, static_cast<float>(casterStats.attackPower.value())) *
                    (isPhysSkill ? physCoeff : 0.35f * coeffMult);
    float spDmgBonus = std::max(0.0f, static_cast<float>(casterStats.spellDamage.value())) * 0.85f * coeffMult;
    // 50 Spell Damage = 100 Healing Power (2.0x healing equivalence)
    float healPwrBonus = casterStats.healingPower() * 0.85f;
    float baseAbDmg = ab.damageAtLevel(level);
    float baseAbHeal = ab.healAtLevel(level);
    // WoW-style weapon damage: weapon strikes (Sinister Strike / Mortal Strike / Aimed Shot ...) add
    // `weapon_dmg_pct` x (main-hand base swing without swing-speed-diluted AP + standardized AP coefficient),
    // so Attack Power from gear & talents scales weapon strikes cleanly without counting AP twice.
    float weaponBonus = 0.0f;
    if (ab.weaponDmgPct > 0.0f) {
        const float rawSwingAvg = 0.5f * (casterStats.effectiveMinDamage() + casterStats.effectiveMaxDamage());
        const float normalizedFlat = (casterStats.weaponMaxDmg > 0.0f && casterStats.normalizeAttackDamageDps)
                                     ? casterStats.attackDamagePerSwing() : 0.0f;
        // WoW-style weapon-damage normalization: instant weapon strikes keep a standardized
        // contribution from the hero's base/attribute attack damage instead of multiplying the
        // full per-swing value of a slow 4.0s weapon (or losing it for fast 1.35s weapons).
        const float standardizedAtkDmg = (casterStats.weaponMaxDmg > 0.0f && casterStats.normalizeAttackDamageDps)
                                     ? static_cast<float>(casterStats.attackDamage.value()) *
                                       StatsComp::attackDamageReferenceAps(casterStats.mainHandWeaponType)
                                     : 0.0f;
        const float swingNoAp = std::max(0.0f, rawSwingAvg - casterStats.apDamagePerSwing() - normalizedFlat)
                                + standardizedAtkDmg;
        const float aoeWeaponScale = IsAoeDamageAbility(ab) ? 0.55f : 1.0f;
        weaponBonus = (swingNoAp * aoeWeaponScale + apBonus) * ab.weaponDmgPct;
    }
    const float schoolBonus = (weaponBonus > 0.0f) ? weaponBonus : (isPhysSkill ? apBonus : spDmgBonus);
    // Weapon-based abilities (e.g. Arcane Shot, Divine Storm, Fan of Knives) already scale via weapon + AP
    // and must not double-dip into caster spellPower multiplier.
    const float dmgScale = ((isPhysSkill || weaponBonus > 0.0f) ? 1.0f : spellPwr) * tmods.dmgMult;
    float dmg = (baseAbDmg > 0.0f || weaponBonus > 0.0f)
                ? (baseAbDmg + schoolBonus) * dmgScale
                : 0.0f;
    float heal = (baseAbHeal > 0.0f)
        ? (baseAbHeal + healPwrBonus) * spellPwr * tmods.dmgMult * (1.0f + static_cast<float>(casterStats.healPct.value())) * heroSpecHealMult(ce)
        : 0.0f;
    // Monster abilities scale with the same attack-damage multiplier used by creep tier-ups and dungeon scaling.
    // Non-boss monsters apply a 0.65x base coefficient so borrowed class spells do not burst-kill heroes in room packs.
    const auto& casterId = registry_.get<UnitIdentityComp>(ce);
    if (!casterId.isHero) {
        const auto* cProto = bakedDb_.getUnit(casterId.protoIndex);
        const float baseAtk = cProto ? std::max(1.0f, cProto->attackDamage) : 1.0f;
        const float scale = std::clamp(static_cast<float>(casterStats.attackDamage.value()) / baseAtk, 1.0f, 80.0f);
        const bool isBossCaster = (casterId.unitRank == UnitRank::Boss) ||
                                  (cProto && cProto->aiProfile == AIProfile::BossCaster);
        const float nonBossMult = isBossCaster ? 1.0f : 0.65f;
        dmg *= scale * nonBossMult;
        heal *= scale;
    }
    // 法术持续时间天赋倍率：同时作用于增益/减益与地面区域的存续时长
    const float talentDurMult = 1.0f + static_cast<float>(casterStats.spellDurationPct.value());
    float buffDur = ab.buffDuration * talentDurMult;
    auto casterPos = registry_.get<TransformComp>(ce).pos;

    // Trigger WoW 5-Second Rule (FSR) on mana-spending cast.
    // Combat state is NOT entered merely because an ability has base damage: it is marked by
    // castAbilitySlotOnTarget for hostile targeted casts, by applyDamage when damage actually
    // lands, and by taunt when at least one enemy is actually taunted. This prevents whiffed
    // AoE / self-only abilities (e.g. Bladestorm or Taunt with no enemies nearby) from starting combat.
    if (ab.manaCostAtLevel(level) > 0.01f && casterStats.resourceType == ResourceType::Mana) {
        casterStats.lastManaSpendTick = tick_ + 1;
    }

    // Critical Strike roll: Physical abilities use critMult (base 2.0x), Spell damage & heals use spellCritMult (base 1.5x)
    float critP = static_cast<float>(std::clamp(casterStats.critChance.value(), 0.0, 0.65));
    critP = std::clamp(critP + tmods.critBonus, 0.0f, 0.75f);
    if ((dmg > 0.0f || heal > 0.0f) && critP > 0.0f && rng_.nextFloat01() < critP) {
        const bool isPhysicalSkill = (ab.damageSchool == DamageSchool::Physical && baseAbHeal <= 0.0f);
        float cm = isPhysicalSkill
                   ? static_cast<float>(std::clamp(casterStats.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult))
                   : static_cast<float>(std::clamp(casterStats.spellCritMult.value(), 1.25, StatsComp::kMaxSpellCritMult));
        dmg *= cm;
        heal *= cm;
        skillCrit = (dmg > 0.0f);
    }

    // Resource Generator Abilities (e.g. Warrior Charge +25 Rage, Mage Evocation +150 Mana)
    if (ab.resourceGenerate > 0.0f) {
        float maxRes = static_cast<float>(casterStats.maxMana.value());
        casterStats.mana = std::min(maxRes, casterStats.mana + ab.resourceGenerate);
        showFloatingText(std::format("+{:.0f} {}", ab.resourceGenerate, ResourceTypeNameZh(casterStats.resourceType)),
                         casterPos.x, casterPos.y);
    }

    // Rogue Combo Point Finisher Scaling (consumes 1..5 CP for +25% DMG & +0.35s CC/buff duration per CP!)
    if (casterStats.resourceType == ResourceType::Energy && ab.comboDelta < 0 && casterStats.comboPoints > 0) {
        int32_t spentCp = casterStats.comboPoints;
        spentComboPoints = spentCp;
        casterStats.comboPoints = 0;
        const float cpMult = 1.0f + 0.25f * static_cast<float>(spentCp);
        dmg *= cpMult;
        buffDur += 0.35f * static_cast<float>(spentCp);
    }

    auto& combat = registry_.get<CombatComp>(ce);
    if (meleeTier != MeleeSkillVisualTier::None) {
        combat.attackAnimTicks = (meleeTier == MeleeSkillVisualTier::HeavyFinisher) ? 14 : 12;
        combat.anim = AnimState::Attack;
        combat.animPhase = 0.0f;
    } else {
        combat.castAnimTicks = 15;
        combat.anim = AnimState::Cast;
        combat.animPhase = 0.0f;
    }

    if (ab.spellEffect == "blink") {
        std::string blinkLabel = bakedDb_.stringTable().lookup(ab.nameKey);
        if (blinkLabel.empty()) blinkLabel = "闪烁";
        blinkUnitEx(caster, x, y, blinkLabel + "!");
        auto landPos = registry_.get<TransformComp>(ce).pos;
        if (!ab.vfxKind.empty() && ab.vfxKind != "blink") {
            playSpellVfx(ab.vfxKind, landPos.x, landPos.y, static_cast<int32_t>(ab.damageSchool), std::max(1.6f, ab.aoeRadius));
        }
        if (dmg > 0.0f || !ab.applyBuffStr.empty()) {
            DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
            auto victims = collectEnemies(getUnitsInRange(landPos.x, landPos.y, ab.aoeRadius, -1), landPos.x, landPos.y);
            for (EntityHandle vh : victims) {
                bool landed = true;
                if (dmg > 0.0f) landed = spellOrHit(vh, dmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool);
                if (landed && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
                if (landed && ab.threatBonus > 0.0f) {
                    if (auto* veAi = registry_.try_get<MonsterAIComp>(resolveEntity(vh));
                        veAi && veAi->state != AIState::ReturnLeash) {
                        veAi->addThreat(caster, ab.threatBonus * threatMultFor(caster));
                    }
                }
            }
            if (dmg > 0.0f) damageInteractablesInRange(landPos, ab.aoeRadius, dmg, caster);
        }
    } else if (ab.spellEffect == "polymorph") {
        // WoW single-target: polymorph the locked unit (else the unit nearest the click point).
        EntityHandle chosen = pickSingle(x, y, false);
        bool morphedAny = chosen.valid() && polymorphUnit(chosen, buffDur);
        if (!morphedAny) playSpellVfx("polymorph", x, y, static_cast<int32_t>(DamageSchool::Arcane), ab.aoeRadius);
    } else if ((ab.spellEffect == "meteor_summon" || ab.spellEffect == "summon") && !ab.summonProtoId.empty()) {
        const bool isMeteor = (ab.spellEffect == "meteor_summon");
        // Refresh existing summons from the same hero + ability cleanly (for both summon & meteor_summon)
        std::vector<EntityHandle> oldSummons;
        for (EntityHandle existingH : liveHandlesSnapshot()) {
            entt::entity ee = resolveEntity(existingH);
            if (ee == entt::null) continue;
            if (const auto* sl = registry_.try_get<SummonLifetimeComp>(ee);
                sl && sl->ownerHero == caster && sl->sourceAbilityId == ab.idStr) {
                oldSummons.push_back(existingH);
            }
        }
        for (EntityHandle oldH : oldSummons) {
            removeUnit(oldH);
        }
        if (isMeteor) {
            float impactR = std::max(3.2f, ab.aoeRadius);
            playSpellVfx(ab.vfxKind.empty() ? "infernal" : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), impactR);
            auto victims = collectEnemies(getUnitsInRange(x, y, impactR, -1), x, y);
            for (EntityHandle vh : victims) {
                bool landed = true;
                if (dmg > 0.0f) landed = spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
                if (landed && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            }
            if (dmg > 0.0f) damageInteractablesInRange({x, y}, impactR, dmg, caster);
        } else {
            playSpellVfx(ab.vfxKind, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), 2.5f);
        }
        const int32_t casterLv = casterId.isHero ? getHeroLevel(caster) : casterId.unitLevel;
        const float casterMaxHp = static_cast<float>(std::max(1.0, casterStats.maxHp.value()));
        const float casterArmor = static_cast<float>(std::max(0.0, casterStats.armor.value()));
        const float casterPower = std::max(static_cast<float>(std::max(0.0, casterStats.attackPower.value())) * 0.14f,
                                           static_cast<float>(std::max(0.0, casterStats.spellDamage.value())) * 0.35f);
        for (int32_t k = 0; k < std::max(1, ab.summonCount); ++k) {
            float ang = (2.0f * kPi * k) / std::max(1, ab.summonCount);
            float off = isMeteor ? ((ab.summonCount > 1) ? 1.2f : 0.0f) : 1.6f;
            float baseX = isMeteor ? x : casterPos.x;
            float baseY = isMeteor ? y : casterPos.y;
            float sx = std::clamp(baseX + std::cos(ang) * off, 1.0f, terrain_.worldWidth() - 1.0f);
            float sy = std::clamp(baseY + std::sin(ang) * off, 1.0f, terrain_.worldHeight() - 1.0f);
            EntityHandle sh = createUnit(casterOwner, ab.summonProtoId, sx, sy);
            if (auto se = resolveEntity(sh); se != entt::null) {
                // Scale pet/summon level, HP, armor, and attack damage with the owner hero's progression.
                if (casterId.isHero && casterLv > 1) {
                    auto& sid = registry_.get<UnitIdentityComp>(se);
                    auto& sst = registry_.get<StatsComp>(se);
                    sid.unitLevel = casterLv;
                    const float extraLv = static_cast<float>(casterLv - 1);
                    const float bonusHp = extraLv * 25.0f + casterMaxHp * 0.35f;
                    const float bonusDmg = extraLv * 1.6f + casterPower;
                    const float bonusArm = casterArmor * 0.40f;
                    constexpr uint64_t kSummonScaleModId = 985000ULL;
                    sst.maxHp.addModifier({kSummonScaleModId, ModifierOp::BonusFlat, bonusHp, 0});
                    sst.attackDamage.addModifier({kSummonScaleModId, ModifierOp::BonusFlat, bonusDmg, 0});
                    if (bonusArm > 0.5f) sst.armor.addModifier({kSummonScaleModId, ModifierOp::BonusFlat, bonusArm, 0});
                    sst.hp = static_cast<float>(sst.maxHp.value());
                }
                int32_t lifeTicks = (ab.summonDurationSec > 0.0f)
                                        ? std::max(30, static_cast<int32_t>(ab.summonDurationSec * kFixedTickHz))
                                        : -1;
                registry_.emplace<SummonLifetimeComp>(se, SummonLifetimeComp{lifeTicks, caster, ab.idStr});
            }
        }
        addSpellThreat(caster, ab.manaCostAtLevel(level) * 1.6f + 45.0f);
        if (isMeteor) {
            showFloatingText("天降" + bakedDb_.stringTable().lookup(ab.nameKey) + "!", x, y);
        } else {
            showFloatingText(oldSummons.empty()
                                 ? ("召唤 " + bakedDb_.stringTable().lookup(ab.nameKey) + "!")
                                 : ("刷新召唤 " + bakedDb_.stringTable().lookup(ab.nameKey) + "!"),
                             casterPos.x, casterPos.y);
        }
    } else if (ab.spellEffect == "cloak_dispel") {
        playSpellVfx(ab.vfxKind.empty() ? "vanish" : ab.vfxKind, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), 2.8f);
        dispelBuffs(caster, true);
        if (!ab.applyBuffStr.empty()) {
            addBuffFromSource(caster, caster, ab.applyBuffStr, buffDur);
        }
        showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", casterPos.x, casterPos.y);
    } else if (ab.spellEffect == "shield" || ab.shieldAmount > 0.0f) {
        const EntityHandle recipient = (targetUnit.valid() && isPartySupportTarget(caster, targetUnit)) ? targetUnit : caster;
        const Vec2 shieldPos = registry_.get<TransformComp>(resolveEntity(recipient)).pos;
        playSpellVfx(ab.vfxKind.empty() ? "holy_light" : ab.vfxKind, shieldPos.x, shieldPos.y, static_cast<int32_t>(ab.damageSchool), 2.6f);
        if (!ab.applyBuffStr.empty()) {
            addBuffFromSource(caster, recipient, ab.applyBuffStr, buffDur);
        }
        // Shielding an ally generates WoW-style absorption threat on nearby engaged mobs.
        float absorbVal = ab.shieldAmount;
        if (absorbVal <= 0.5f && !ab.applyBuffStr.empty()) {
            if (const auto* bp = bakedDb_.getBuffById(ProtoId(ab.applyBuffStr))) absorbVal = bp->shieldAbsorb;
        }
        if (absorbVal > 0.5f) addSpellThreat(caster, absorbVal * 0.25f);
        if (absorbVal > 0.5f) recordHealingStat(caster, absorbVal, true);
        if (ab.shieldAmount > 0.5f) {
            showFloatingText(std::format("护盾 +{:.0f}", ab.shieldAmount), casterPos.x, casterPos.y);
        } else {
            showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", casterPos.x, casterPos.y);
        }
    } else if (ab.spellEffect == "dispel") {
        playSpellVfx(ab.vfxKind.empty() ? "holy_light" : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto targets = getUnitsInRange(x, y, ab.aoeRadius, -1);
        for (EntityHandle th : targets) {
            bool isAlly = alliance_.isAlly(casterOwner, getUnitOwner(th));
            // 友方只驱散减益、敌方驱散增益，并按技能 dispel_mask 过滤可驱散类型
            dispelBuffsMasked(th, isAlly, ab.dispelMask);
        }
    } else if (ab.spellEffect == "taunt") {
        playSpellVfx(ab.vfxKind.empty() ? "battle_roar" : ab.vfxKind, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto victims = getUnitsInRange(casterPos.x, casterPos.y, ab.aoeRadius, -1);
        bool tauntedAny = false;
        for (EntityHandle vh : victims) {
            if (!alliance_.isEnemy(casterOwner, getUnitOwner(vh))) continue;
            entt::entity ve = resolveEntity(vh);
            if (ve == entt::null || registry_.get<UnitIdentityComp>(ve).dead) continue;
            addBuffFromSource(caster, vh, ab.applyBuffStr.empty() ? "buff.base.taunt" : ab.applyBuffStr, buffDur);
            if (registry_.get<BuffListComp>(ve).tauntTarget() == caster) {
                tauntedAny = true;
                if (auto* vst = registry_.try_get<StatsComp>(ve)) {
                    vst->lastCombatTick = tick_ + 1;
                    vst->wasInCombat = true;
                }
                if (auto* cm = registry_.try_get<CombatComp>(ve)) cm->currentTarget = caster;
                if (auto* ai = registry_.try_get<MonsterAIComp>(ve)) {
                    ai->primaryThreatTarget = caster;
                    if (ai->state != AIState::ReturnLeash) ai->state = AIState::Chase;
                }
                orderAttackUnit(vh, caster);
            }
        }
        // 只有真正嘲讽到至少一个敌人时才让战士进入战斗；周围无敌人时只是空吼，不进战斗。
        if (tauntedAny) {
            casterStats.lastCombatTick = tick_ + 1;
            if (!casterStats.wasInCombat) {
                casterStats.wasInCombat = true;
                if (registry_.get<UnitIdentityComp>(ce).isHero) {
                    showFloatingText("⚔ 进入战斗", casterPos.x, casterPos.y);
                }
            }
        }
        showFloatingText("嘲讽怒吼!", casterPos.x, casterPos.y);
    } else if (ab.spellEffect == "interrupt") {
        // Active Interrupt + School Lockout (works on interruptible Boss casts; bypasses regular Boss CC immunity!)
        const float searchR = std::max(2.5f, ab.aoeRadius);
        auto victims = getUnitsInRange(x, y, searchR, -1);
        EntityHandle chosen = kInvalidEntity;
        bool chosenCasting = false;
        float bestD2 = 1e18f;
        for (EntityHandle vh : victims) {
            if (!alliance_.isEnemy(casterOwner, getUnitOwner(vh))) continue;
            entt::entity ve = resolveEntity(vh);
            if (ve == entt::null) continue;
            const auto* ch = registry_.try_get<ChannelingComp>(ve);
            const bool isCast = (ch && ch->active);
            const Vec2 vp = registry_.get<TransformComp>(ve).pos;
            const float d2 = Vec2::distanceSq(vp, {x, y});
            if ((isCast && !chosenCasting) || (isCast == chosenCasting && d2 < bestD2)) {
                chosen = vh;
                chosenCasting = isCast;
                bestD2 = d2;
            }
        }
        if (chosen.valid()) {
            const float lockDur = (ab.lockoutSec > 0.01f) ? ab.lockoutSec : 4.0f;
            // 打断类技能（拳击/脚踢/责难/迎头痛击/反制射击等）作为功能性控制保持必中，与法术打断一致；
            // 其附带伤害/效果不掷物理命中表（否则关键时刻打断被 5% 闪避会破坏战斗节奏）。
            interruptUnitCast(caster, chosen, lockDur);
            if (dmg > 0.0f) {
                DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
                spellOrHit(chosen, dmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool, false);
            }
            if (!ab.applyBuffStr.empty()) addBuffFromSource(caster, chosen, ab.applyBuffStr, buffDur);
        } else {
            playSpellVfx(ab.vfxKind.empty() ? "counterspell" : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), 1.6f);
        }
    } else if (ab.chainBounces > 0 || ab.spellEffect == "chain") {
        int32_t maxHits = std::max(2, ab.chainBounces);
        float jumpRadius = std::max(4.5f, ab.aoeRadius);
        Vec2 curPos{x, y};
        // WoW chain spells open on the locked target (else the unit nearest the click point).
        if (EntityHandle prim = pickSingle(x, y, false); prim.valid()) {
            float px = 0.0f, py = 0.0f;
            if (getUnitPos(prim, px, py)) curPos = {px, py};
        }
        std::vector<EntityHandle> hitList;
        float curDmg = std::max(1.0f, dmg);
        for (int32_t bounce = 0; bounce < maxHits; ++bounce) {
            auto candidates = getUnitsInRange(curPos.x, curPos.y, jumpRadius, -1);
            EntityHandle best = kInvalidEntity;
            float bestD2 = 1e9f;
            Vec2 bestPos = curPos;
            for (EntityHandle vh : candidates) {
                if (!alliance_.isEnemy(casterOwner, getUnitOwner(vh))) continue;
                if (std::find(hitList.begin(), hitList.end(), vh) != hitList.end()) continue;
                float vx = 0.0f, vy = 0.0f;
                if (!getUnitPos(vh, vx, vy)) continue;
                // WoW: every jump needs line of sight from the caster.
                if (!hasCombatLineOfSight(casterPos, {vx, vy}, registry_.get<UnitIdentityComp>(ce).movementType)) continue;
                float d2 = (vx - curPos.x) * (vx - curPos.x) + (vy - curPos.y) * (vy - curPos.y);
                if (d2 < bestD2) { bestD2 = d2; best = vh; bestPos = {vx, vy}; }
            }
            if (!best.valid()) break;
            hitList.push_back(best);
            playSpellVfx(ab.vfxKind, bestPos.x, bestPos.y, static_cast<int32_t>(ab.damageSchool), 2.2f);
            const bool chainLanded = spellOrHit(best, curDmg, DamageType::Magic, false, ab.damageSchool);
            if (chainLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, best, ab.applyBuffStr, buffDur);
            curDmg *= 0.7f;
            curPos = bestPos;
        }
        if (hitList.empty()) {
            playSpellVfx(ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        }
    } else if (ab.spellEffect == "dash_knockback" || std::abs(ab.knockbackDist) > 0.05f) {
        playSpellVfx(ab.vfxKind, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto victims = collectEnemies(getUnitsInRange(casterPos.x, casterPos.y, ab.aoeRadius, -1), casterPos.x, casterPos.y);
        for (EntityHandle vh : victims) {
            bool knockLanded = true;
            if (dmg > 0.0f) knockLanded = spellOrHit(vh, dmg, DamageType::Normal, false, ab.damageSchool);
            // Warrior Thunder Clap in legacy map DBs may still have dash_knockback: keep slow + damage + threat, no push.
            const bool isWarriorClap = (ab.idStr == "ability.wow.thunder_clap");
            if (knockLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            if (knockLanded && !isWarriorClap) {
                if (auto ve = resolveEntity(vh); ve != entt::null && !registry_.get<UnitIdentityComp>(ve).isStructure && !isBossImmuneToCc(ve)) {
                    auto& vtf = registry_.get<TransformComp>(ve);
                    Vec2 dir = (vtf.pos - casterPos).normalized();
                    if (dir.lengthSq() < 0.01f) dir = {1.0f, 0.0f};
                    Vec2 pushed = vtf.pos + dir * ab.knockbackDist;
                    pushed.x = std::clamp(pushed.x, 1.0f, terrain_.worldWidth() - 1.0f);
                    pushed.y = std::clamp(pushed.y, 1.0f, terrain_.worldHeight() - 1.0f);
                    const auto& vid = registry_.get<UnitIdentityComp>(ve);
                    const std::vector<uint8_t>* dyn =
                        dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
                        ? &dynamicObstacleGrid_ : nullptr;
                    // Only push onto terrain the victim can actually stand on (cliffs, water, blocked tiles, buildings).
                    if (terrain_.isWorldWalkableEx(pushed.x, pushed.y, dyn, vid.movementType) &&
                        terrain_.hasLineOfSight(vtf.pos, pushed, dyn, vid.movementType)) {
                        vtf.pos = pushed;
                    }
                }
            }
        }
        if (dmg > 0.0f) damageInteractablesInRange(casterPos, ab.aoeRadius, dmg, caster);
        if (ab.threatBonus > 0.0f) {
            for (EntityHandle vh : victims) {
                if (auto* vai = registry_.try_get<MonsterAIComp>(resolveEntity(vh));
                    vai && vai->state != AIState::ReturnLeash) {
                    vai->addThreat(caster, ab.threatBonus * threatMultFor(caster));
                }
            }
        }
    } else if (ab.spellEffect == "execute" || ab.spellEffect == "execute_strike") {
        // WoW single-target execute: only the locked unit (else nearest to the click point) is hit.
        DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
        EntityHandle vh = pickSingle(x, y, false);
        if (vh.valid()) {
            playSpellVfx(ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
            float finalDmg = dmg;
            if (auto ve = resolveEntity(vh); ve != entt::null) {
                const auto& vst = registry_.get<StatsComp>(ve);
                float maxHp = static_cast<float>(std::max(1.0, vst.maxHp.value()));
                if (vst.hp / maxHp <= 0.35f) {
                    finalDmg *= 2.0f;
                    executeEmpowered = true;
                }
            }
            bool execLanded = true;
            if (finalDmg > 0.0f) execLanded = spellOrHit(vh, finalDmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool);
            if (execLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            if (execLanded && ab.threatBonus > 0.0f) {
                if (auto* vai = registry_.try_get<MonsterAIComp>(resolveEntity(vh));
                    vai && vai->state != AIState::ReturnLeash) {
                    vai->addThreat(caster, ab.threatBonus * threatMultFor(caster));
                }
            }
        }
        if (dmg > 0.0f) damageInteractablesInRange({x, y}, ab.aoeRadius, dmg, caster);
    } else if (ab.spellEffect == "shadow_bolt" || ab.spellEffect == "projectile") {
        EntityHandle target = pickSingle(x, y, false);
        std::string vfx = ab.vfxKind.empty() ? "shadow_bolt" : ab.vfxKind;
        if (!ab.sfxCast.empty()) playSoundProto(ab.sfxCast, casterPos.x, casterPos.y);
        std::string targetInterId;
        Vec2 targetInterPos{x, y};
        if (!target.valid()) {
            float searchR = std::max(3.5f, ab.aoeRadius);
            float bestInterD = searchR;
            for (const auto& in : interactables_) {
                if (in.destroyed) continue;
                bool isDest = (in.kind == InteractableKind::DestructibleChest ||
                               in.kind == InteractableKind::DestructibleGate ||
                               !in.destructibleProtoId.empty());
                if (!isDest) continue;
                float d = Vec2::distance(in.pos, {x, y});
                if (d <= bestInterD + in.radius) {
                    bestInterD = d;
                    targetInterId = in.id;
                    targetInterPos = in.pos;
                }
            }
        }
        std::string projProtoId = "projectile.base.arrow";
        if (ab.damageSchool == DamageSchool::Frost) projProtoId = "projectile.base.frost_bolt";
        else if (ab.damageSchool == DamageSchool::Fire) projProtoId = "projectile.base.fireball";
        else if (ab.damageSchool == DamageSchool::Shadow) projProtoId = "projectile.base.shadow_orb";
        else if (ab.damageSchool == DamageSchool::Arcane) projProtoId = "projectile.base.frost_bolt";
        else if (ab.damageSchool == DamageSchool::Nature) projProtoId = "projectile.base.shadow_orb";

        if (target.valid() || !targetInterId.empty()) {
            float tx = targetInterPos.x, ty = targetInterPos.y;
            if (target.valid()) getUnitPos(target, tx, ty);
            const std::size_t projCountBefore = projectiles_.size();
            spawnProjectileFromProto(projProtoId, caster, target, {tx, ty}, std::max(1.0f, dmg), ab.damageSchool, false);
            if (projectiles_.size() > projCountBefore) {
                auto& proj = projectiles_.back();
                proj.isCrit = skillCrit;
                if (!target.valid() && !targetInterId.empty()) proj.targetInteractableId = targetInterId;
                proj.lifestealRatio = (ab.lifestealRatio > 0.001f)
                                          ? ab.lifestealRatio
                                          : ((ab.spellEffect == "shadow_bolt") ? 0.35f : 0.0f);
                proj.impactVfx = vfx;
                proj.color = DamageSchoolColor(ab.damageSchool);
                proj.collisionRadius = std::max(0.36f, proj.collisionRadius);
                if (!ab.applyBuffStr.empty()) {
                    proj.applyBuffId = ab.applyBuffStr;
                    proj.buffDuration = buffDur;
                }
                if (ab.aoeRadius >= 2.8f) {
                    proj.aoeRadius = std::max(proj.aoeRadius, ab.aoeRadius);
                }
            }
            playSpellVfx(vfx, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), 1.5f);
        } else {
            // Free-aimed directional skillshot projectile: always launches a visible projectile toward cursor!
            Vec2 aimDelta{x - casterPos.x, y - casterPos.y};
            float aimLen = aimDelta.length();
            Vec2 aimDir = (aimLen > 0.05f) ? (aimDelta / aimLen)
                                           : Vec2{std::sin(registry_.get<TransformComp>(ce).facing),
                                                  std::cos(registry_.get<TransformComp>(ce).facing)};
            float travelDist = std::clamp(aimLen > 0.5f ? aimLen : ab.castRange, 3.5f, std::max(6.0f, ab.castRange));
            Vec2 dest{std::clamp(casterPos.x + aimDir.x * travelDist, 0.8f, terrain_.worldWidth() - 0.8f),
                      std::clamp(casterPos.y + aimDir.y * travelDist, 0.8f, terrain_.worldHeight() - 0.8f)};
            const std::size_t projCountBefore = projectiles_.size();
            spawnProjectileFromProto(projProtoId, caster, kInvalidEntity, dest, std::max(1.0f, dmg), ab.damageSchool, false);
            if (projectiles_.size() > projCountBefore) {
                auto& proj = projectiles_.back();
                proj.homing = false;
                proj.isCrit = skillCrit;
                proj.lifestealRatio = (ab.lifestealRatio > 0.001f)
                                          ? ab.lifestealRatio
                                          : ((ab.spellEffect == "shadow_bolt") ? 0.35f : 0.0f);
                proj.impactVfx = vfx;
                proj.color = DamageSchoolColor(ab.damageSchool);
                proj.collisionRadius = std::max(0.42f, proj.collisionRadius);
                proj.aoeRadius = std::max(proj.aoeRadius, std::max(1.8f, ab.aoeRadius));
                if (!ab.applyBuffStr.empty()) {
                    proj.applyBuffId = ab.applyBuffStr;
                    proj.buffDuration = buffDur;
                }
            }
            playSpellVfx(vfx, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), 1.5f);
        }
    } else if (ab.spellEffect == "zone_dot") {
        // Sustained multi-pulse AoE (Blizzard, Rain of Fire, Consecration, Starfall, Bladestorm, Earthquake, Hellfire, Hurricane)
        const int32_t zoneInterval = std::max(1, static_cast<int32_t>(std::lround(std::clamp(ab.zoneIntervalSec, 0.1f, 10.0f) * 30.0f)));
        const int32_t kTotalPulses = std::max(1, static_cast<int32_t>(std::lround(std::clamp(ab.zoneDurationSec * talentDurMult, 0.1f, 60.0f) * 30.0f / zoneInterval)));
        float pulseDmg = dmg / static_cast<float>(kTotalPulses);
        bool follow = (ab.targetType == "self");
        Vec2 center = follow ? casterPos : Vec2{x, y};
        playSpellVfx(ab.vfxKind, center.x, center.y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto victims = collectEnemies(getUnitsInRange(center.x, center.y, ab.aoeRadius, -1), center.x, center.y);
        DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
        for (EntityHandle vh : victims) {
            // 持续区域脉冲按 DoT 结算，不掷物理命中表（与其它地面区域一致）
            if (pulseDmg > 0.0f) spellOrHit(vh, pulseDmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool, false);
            if (!ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
        }
        if (pulseDmg > 0.0f) damageInteractablesInRange(center, ab.aoeRadius, pulseDmg, caster);
        ActiveGroundZone z;
        z.caster = caster;
        z.casterOwner = casterOwner;
        z.pos = center;
        z.radius = ab.aoeRadius;
        z.damagePerPulse = pulseDmg;
        z.school = ab.damageSchool;
        z.vfxKind = ab.vfxKind;
        z.applyBuffId = ab.applyBuffStr;
        z.buffDuration = buffDur;
        z.remainingPulses = kTotalPulses - 1;
        z.pulseIntervalTicks = zoneInterval;
        z.ticksUntilNextPulse = zoneInterval;
        z.followCaster = follow;
        z.isHealZone = false;
        groundZones_.push_back(std::move(z));
    } else if (ab.spellEffect == "zone_hot") {
        // Sustained multi-pulse party heal (Tranquility, Healing Rain)
        const int32_t zoneInterval = std::max(1, static_cast<int32_t>(std::lround(std::clamp(ab.zoneIntervalSec, 0.1f, 10.0f) * 30.0f)));
        const int32_t kTotalPulses = std::max(1, static_cast<int32_t>(std::lround(std::clamp(ab.zoneDurationSec * talentDurMult, 0.1f, 60.0f) * 30.0f / zoneInterval)));
        float pulseHeal = heal / static_cast<float>(kTotalPulses);
        bool follow = (ab.targetType == "self");
        Vec2 center = follow ? casterPos : Vec2{x, y};
        playSpellVfx(ab.vfxKind.empty() ? "tranquility" : ab.vfxKind, center.x, center.y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto nearby = collectSupport(getUnitsInRange(center.x, center.y, std::max(1.5f, ab.aoeRadius), -1));
        float totalEffectiveHeal = 0.0f;
        for (EntityHandle ah : nearby) {
            if (auto ae = resolveEntity(ah); ae != entt::null) {
                auto& ast = registry_.get<StatsComp>(ae);
                const float effPulse = applyPvpHealingScale(caster, ah, pulseHeal);
                if (effPulse <= 0.0f) continue;
                const float beforeHp = ast.hp;
                ast.hp = std::min(static_cast<float>(ast.maxHp.value()), ast.hp + effPulse);
                totalEffectiveHeal += std::max(0.0f, ast.hp - beforeHp);
                auto ap = registry_.get<TransformComp>(ae).pos;
                showFloatingText(std::format("+{:.0f}", effPulse), ap.x, ap.y);
            }
        }
        if (totalEffectiveHeal > 0.5f) addHealingThreat(caster, totalEffectiveHeal);
        ActiveGroundZone z;
        z.caster = caster;
        z.casterOwner = casterOwner;
        z.pos = center;
        z.radius = std::max(1.5f, ab.aoeRadius);
        z.healPerPulse = pulseHeal;
        z.school = ab.damageSchool;
        z.vfxKind = ab.vfxKind.empty() ? "tranquility" : ab.vfxKind;
        z.remainingPulses = kTotalPulses - 1;
        z.pulseIntervalTicks = zoneInterval;
        z.ticksUntilNextPulse = zoneInterval;
        z.followCaster = follow;
        z.isHealZone = true;
        groundZones_.push_back(std::move(z));
    } else if (ab.spellEffect == "entangle") {
        playSpellVfx(ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto victims = collectEnemies(getUnitsInRange(x, y, ab.aoeRadius, -1), x, y);
        for (EntityHandle vh : victims) {
            bool entLanded = true;
            if (dmg > 0.0f) entLanded = spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
            if (entLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
        }
    } else if (ab.spellEffect == "totem" && !ab.summonProtoId.empty()) {
        // WoW Shaman Totems: one totem per element per caster; stationary pulse unit bound to the caster.
        std::string element = "earth";
        if (ab.idStr.find("windfury") != std::string::npos) element = "air";
        else if (ab.idStr.find("searing") != std::string::npos) element = "fire";
        else if (ab.idStr.find("healing_stream") != std::string::npos) element = "water";
        // Replace any existing totem of the same element owned by this caster.
        std::vector<EntityHandle> oldTotems;
        for (EntityHandle th : liveHandlesSnapshot()) {
            entt::entity te2 = resolveEntity(th);
            if (te2 == entt::null) continue;
            const auto* tcOld = registry_.try_get<TotemComp>(te2);
            if (tcOld && tcOld->ownerHero == caster && tcOld->element == element) oldTotems.push_back(th);
        }
        for (EntityHandle oldH : oldTotems) removeUnit(oldH);
        // Drop the totem slightly in front of the caster, snapped back if blocked.
        const float facing = registry_.get<TransformComp>(ce).facing;
        float sx = std::clamp(casterPos.x + std::sin(facing) * 1.4f, 1.0f, terrain_.worldWidth() - 1.0f);
        float sy = std::clamp(casterPos.y + std::cos(facing) * 1.4f, 1.0f, terrain_.worldHeight() - 1.0f);
        if (!terrain_.isWorldWalkable(sx, sy)) { sx = casterPos.x; sy = casterPos.y; }
        EntityHandle totemH = createUnit(casterOwner, ab.summonProtoId, sx, sy);
        if (entt::entity te2 = resolveEntity(totemH); te2 != entt::null) {
            TotemComp tc;
            tc.ownerHero = caster;
            tc.ownerId = casterOwner;
            tc.element = element;
            tc.radius = std::max(2.0f, ab.aoeRadius);
            tc.auraBuffId = ab.applyBuffStr;
            tc.auraBuffDuration = std::max(0.5f, buffDur > 0.0f ? buffDur : 2.0f);
            tc.pulseDamage = (element == "fire") ? dmg : 0.0f;
            tc.pulseHeal = (element == "water") ? heal : 0.0f;
            tc.school = ab.damageSchool;
            tc.sourceAbilityId = ab.idStr;
            tc.remainingTicks = std::max(30, static_cast<int32_t>(std::lround(ab.summonDurationSec * kFixedTickHz)));
            tc.pulseIntervalTicks = 45; // 1.5s WoW totem pulse
            tc.ticksUntilNextPulse = 15; // first pulse 0.5s after drop
            registry_.emplace<TotemComp>(te2, std::move(tc));
        }
        playSpellVfx(ab.vfxKind.empty() ? "battle_roar" : ab.vfxKind, sx, sy, static_cast<int32_t>(ab.damageSchool), 2.0f);
        showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", sx, sy);
    } else if (ab.spellEffect == "drain_soul") {
        // Warlock Drain Soul: applies / refreshes Drain Soul debuff then deals shadow damage.
        // Killing a target carrying the debuff grants 1 Soul Shard (processUnitDeath); against
        // bosses or high-HP targets (>= 2000 max HP), draining also extracts 1 Soul Shard directly
        // so Soul Fire remains usable during prolonged boss fights.
        EntityHandle vh = pickSingle(x, y, false);
        playSpellVfx(ab.vfxKind.empty() ? "shadow_bolt" : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), std::max(1.6f, ab.aoeRadius));
        if (vh.valid()) {
            if (!ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            bool hitOk = true;
            if (dmg > 0.0f) hitOk = spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
            if (hitOk && registry_.get<UnitIdentityComp>(ce).isHero) {
                entt::entity ve = resolveEntity(vh);
                if (ve != entt::null) {
                    const auto& vid = registry_.get<UnitIdentityComp>(ve);
                    const auto& vst = registry_.get<StatsComp>(ve);
                    if (vid.unitRank == UnitRank::Boss || vst.maxHp.value() >= 2000.0) {
                        auto& cs = registry_.get<StatsComp>(ce);
                        if (cs.soulShards < cs.maxSoulShards) {
                            ++cs.soulShards;
                            showFloatingText(std::format("+1 灵魂碎片 ({}/{})", cs.soulShards, cs.maxSoulShards),
                                             casterPos.x, casterPos.y);
                        }
                    }
                }
            }
        }
    } else if (ab.spellEffect == "soul_fire") {
        // Warlock Soul Fire: heavy single-target fire nuke, costs 1 Soul Shard for heroes.
        EntityHandle vh = pickSingle(x, y, false);
        if (!vh.valid()) return;
        if (registry_.get<UnitIdentityComp>(ce).isHero) {
            auto& cs = registry_.get<StatsComp>(ce);
            if (cs.soulShards <= 0) {
                showFloatingText("需要灵魂碎片!", casterPos.x, casterPos.y);
                return;
            }
            --cs.soulShards;
            showFloatingText(std::format("-1 灵魂碎片 ({}/{})", cs.soulShards, cs.maxSoulShards), casterPos.x, casterPos.y);
        }
        playSpellVfx(ab.vfxKind.empty() ? "shadow_bolt" : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), std::max(1.6f, ab.aoeRadius));
        if (dmg > 0.0f) spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
    } else if (ab.idStr == "ability.class.judgement") {
        // WoW WotLK Paladin Judgement: triggers the active Seal's judgement effect WITHOUT
        // consuming the Seal buff, preventing GCD-starvation from constant re-sealing.
        auto hasSeal = [&](const char* sealBuffId) -> bool {
            const ProtoId sid = ProtoId(sealBuffId);
            const auto& cbl = registry_.get<BuffListComp>(ce);
            for (const auto& b : cbl.active) {
                if (b.buffId == sid) return true;
            }
            return false;
        };
        const bool sealRighteous = hasSeal("buff.class.seal_righteousness");
        const bool sealWisdom = hasSeal("buff.class.seal_wisdom");
        const bool sealLight = hasSeal("buff.class.seal_light");
        if (sealRighteous) {
            dmg *= 1.6f;
            showFloatingText("正义审判!", casterPos.x, casterPos.y);
        } else if (sealWisdom) {
            showFloatingText("智慧审判!", casterPos.x, casterPos.y);
        } else if (sealLight) {
            showFloatingText("光明审判!", casterPos.x, casterPos.y);
        }
        playSpellVfx(ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto victims = collectEnemies(getUnitsInRange(x, y, ab.aoeRadius, -1), x, y);
        for (EntityHandle vh : victims) {
            bool hitLanded = true;
            if (dmg > 0.0f) hitLanded = spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
            if (hitLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            if (hitLanded && sealWisdom) addBuffFromSource(caster, vh, "buff.class.judgement_wisdom", 12.0f);
            if (hitLanded && sealLight) addBuffFromSource(caster, vh, "buff.class.judgement_light", 12.0f);
        }
        if (dmg > 0.0f) damageInteractablesInRange({x, y}, ab.aoeRadius, dmg, caster);
    } else if (ab.spellEffect == "life_tap") {
        // Warlock Life Tap: sacrifice 10% max HP (leaving at least 20% HP) to surge mana (resource_generate already applied).
        const float maxHp = static_cast<float>(std::max(1.0, casterStats.maxHp.value()));
        const float minHp = maxHp * 0.20f;
        const float sac = std::min(maxHp * 0.10f, std::max(0.0f, casterStats.hp - minHp));
        if (sac > 0.5f) {
            casterStats.hp = std::max(minHp, casterStats.hp - sac);
            showFloatingText(std::format("生命分流 -{:.0f} HP", sac), casterPos.x, casterPos.y);
        }
        playSpellVfx(ab.vfxKind.empty() ? "soul_rend" : ab.vfxKind, casterPos.x, casterPos.y,
                     static_cast<int32_t>(ab.damageSchool), 2.4f);
    } else if (ab.spellEffect == "holy_nova") {
        // Priest Holy Nova: simultaneous radiant AoE damage to nearby enemies AND AoE heal to nearby allies!
        playSpellVfx(ab.vfxKind.empty() ? "holy_nova" : ab.vfxKind, casterPos.x, casterPos.y,
                     static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        auto allNearby = getUnitsInRange(casterPos.x, casterPos.y, std::max(1.5f, ab.aoeRadius), -1);
        auto victims = collectEnemies(allNearby, casterPos.x, casterPos.y);
        for (EntityHandle vh : victims) {
            if (dmg > 0.0f) spellOrHit(vh, dmg, DamageType::Magic, false, ab.damageSchool);
        }
        if (dmg > 0.0f) damageInteractablesInRange(casterPos, ab.aoeRadius, dmg, caster);
        if (heal > 0.0f) {
            float totalEffectiveHeal = 0.0f;
            for (EntityHandle ah : collectSupport(allNearby)) {
                if (auto ae = resolveEntity(ah); ae != entt::null) {
                    auto& ast = registry_.get<StatsComp>(ae);
                    const float effHeal = applyPvpHealingScale(caster, ah, heal);
                    if (effHeal > 0.0f) {
                        const float beforeHp = ast.hp;
                        ast.hp = std::min(static_cast<float>(ast.maxHp.value()), ast.hp + effHeal);
                        totalEffectiveHeal += std::max(0.0f, ast.hp - beforeHp);
                        auto ap = registry_.get<TransformComp>(ae).pos;
                        showFloatingText(std::format("+{:.0f}", effHeal), ap.x, ap.y);
                    }
                }
            }
            if (totalEffectiveHeal > 0.5f) addHealingThreat(caster, totalEffectiveHeal);
        }
    } else if (ab.spellEffect == "self_buff" || ab.idStr.starts_with("ability.paladin.seal_") || ab.idStr.starts_with("ability.hunter.aspect_")) {
        // Self-only stance/form/seal/aspect/buff (Slice and Dice, Bear/Cat Form, Seals, Aspects).
        playSpellVfx(ab.vfxKind.empty() ? "holy_light" : ab.vfxKind, casterPos.x, casterPos.y,
                     static_cast<int32_t>(ab.damageSchool), 2.0f);
        if (!ab.applyBuffStr.empty()) addBuffFromSource(caster, caster, ab.applyBuffStr, buffDur);
        showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", casterPos.x, casterPos.y);
    } else if (ab.hitsAllies) {
        // WoW party/raid support payload (v32: replaces the old self_heal / self_buff target types).
        const char* defaultVfx = (heal > 0.0f) ? "holy_light" : "battle_roar";
        playSpellVfx(ab.vfxKind.empty() ? defaultVfx : ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        if (ab.idStr == "ability.hunter.bestial_wrath") {
            // Precision WoW Bestial Wrath: buffs Hunter self AND all active summoned pets of this Hunter at any distance (never random footmen/towers!)
            if (!ab.applyBuffStr.empty()) {
                addBuffFromSource(caster, caster, ab.applyBuffStr, buffDur);
                int32_t petBuffed = 0;
                for (EntityHandle ph : liveHandlesSnapshot()) {
                    entt::entity pe = resolveEntity(ph);
                    if (pe == entt::null || registry_.get<UnitIdentityComp>(pe).dead) continue;
                    const auto* sl = registry_.try_get<SummonLifetimeComp>(pe);
                    if (!sl || sl->ownerHero != caster) continue;
                    addBuffFromSource(caster, ph, ab.applyBuffStr, buffDur);
                    auto pp = registry_.get<TransformComp>(pe).pos;
                    playSpellVfx("hunter_bestial_wrath", pp.x, pp.y, static_cast<int32_t>(ab.damageSchool), 2.2f);
                    showFloatingText("战宠狂野怒火!", pp.x, pp.y);
                    ++petBuffed;
                }
                if (petBuffed > 0) {
                    showFloatingText(std::format("狂野怒火! (+{}战宠)", petBuffed), x, y);
                } else {
                    showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", x, y);
                }
            }
        } else {
            auto nearby = collectSupport(getUnitsInRange(x, y, std::max(0.5f, ab.aoeRadius), -1));
            float totalEffectiveHeal = 0.0f;
            for (EntityHandle ah : nearby) {
                if (auto ae = resolveEntity(ah); ae != entt::null) {
                    auto& ast = registry_.get<StatsComp>(ae);
                    if (heal > 0.0f) {
                        const float effHeal = applyPvpHealingScale(caster, ah, heal);
                        if (effHeal > 0.0f) {
                            const float beforeHp = ast.hp;
                            ast.hp = std::min(static_cast<float>(ast.maxHp.value()), ast.hp + effHeal);
                            totalEffectiveHeal += std::max(0.0f, ast.hp - beforeHp);
                            auto ap = registry_.get<TransformComp>(ae).pos;
                            showFloatingText(std::format("+{:.0f}", effHeal), ap.x, ap.y);
                        }
                    }
                    if (!ab.applyBuffStr.empty()) addBuffFromSource(caster, ah, ab.applyBuffStr, buffDur);
                }
            }
            if (totalEffectiveHeal > 0.5f) addHealingThreat(caster, totalEffectiveHeal);
            if (heal <= 0.0f) showFloatingText(bakedDb_.stringTable().lookup(ab.nameKey) + "!", x, y);
        }
    } else if (ab.targetType == "cone") {
        // WoW Cleave / Swipe-style frontal cone: cone_angle_deg wide, aoe_radius long, from facing.
        const float facing = registry_.get<TransformComp>(ce).facing;
        const Vec2 fwd{std::sin(facing), std::cos(facing)};
        const float halfAngle = std::max(1.0f, ab.coneAngleDeg * 0.5f) * (kPi / 180.0f);
        const float coneLen = std::max(0.5f, ab.aoeRadius);
        std::vector<EntityHandle> inCone;
        for (EntityHandle vh : getUnitsInRange(casterPos.x, casterPos.y, coneLen, -1)) {
            if (!alliance_.isEnemy(casterOwner, getUnitOwner(vh))) continue;
            float vx = 0.0f, vy = 0.0f;
            if (!getUnitPos(vh, vx, vy)) continue;
            const Vec2 to{vx - casterPos.x, vy - casterPos.y};
            const float len = to.length();
            if (len > 0.05f && (to.x * fwd.x + to.y * fwd.y) / len < std::cos(halfAngle)) continue;
            inCone.push_back(vh);
        }
        auto victims = collectEnemies(inCone, casterPos.x, casterPos.y);
        playSpellVfx(ab.vfxKind, casterPos.x, casterPos.y, static_cast<int32_t>(ab.damageSchool), coneLen);
        DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
        for (EntityHandle vh : victims) {
            bool coneLanded = true;
            if (dmg > 0.0f) coneLanded = spellOrHit(vh, dmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool);
            if (coneLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            if (coneLanded && ab.threatBonus > 0.0f) {
                if (auto* vai = registry_.try_get<MonsterAIComp>(resolveEntity(vh));
                    vai && vai->state != AIState::ReturnLeash) {
                    vai->addThreat(caster, ab.threatBonus * threatMultFor(caster));
                }
            }
        }
        if (dmg > 0.0f) damageInteractablesInRange(casterPos, coneLen, dmg, caster);
    } else {
        playSpellVfx(ab.vfxKind, x, y, static_cast<int32_t>(ab.damageSchool), ab.aoeRadius);
        std::vector<EntityHandle> victims;
        if (ab.targetType == "unit_enemy") {
            if (EntityHandle single = pickSingle(x, y, false); single.valid()) victims.push_back(single);
        } else {
            victims = collectEnemies(getUnitsInRange(x, y, ab.aoeRadius, -1), x, y);
        }
        for (EntityHandle vh : victims) {
            bool hitLanded = true;
            if (dmg > 0.0f) {
                DamageType dt = (ab.damageSchool == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
                hitLanded = spellOrHit(vh, dmg, dt, ab.damageSchool == DamageSchool::Physical, ab.damageSchool);
            }
            if (hitLanded && !ab.applyBuffStr.empty()) addBuffFromSource(caster, vh, ab.applyBuffStr, buffDur);
            if (hitLanded && ab.threatBonus > 0.0f) {
                if (auto* vai = registry_.try_get<MonsterAIComp>(resolveEntity(vh));
                    vai && vai->state != AIState::ReturnLeash) {
                    vai->addThreat(caster, ab.threatBonus * threatMultFor(caster));
                }
            }
        }
        if (dmg > 0.0f) damageInteractablesInRange({x, y}, ab.aoeRadius, dmg, caster);
    }

    if (meleeTier != MeleeSkillVisualTier::None) {
        if (entt::entity ceNow = resolveEntity(caster); ceNow != entt::null) {
            const auto& cidNow = registry_.get<UnitIdentityComp>(ceNow);
            if (!cidNow.isStructure) {
                const auto& stf = registry_.get<TransformComp>(ceNow);
                const auto& scm = registry_.get<CombatComp>(ceNow);
                const auto* sProto = bakedDb_.getUnit(cidNow.protoIndex);
                const float sScale = sProto ? std::clamp(sProto->scale, 0.65f, 2.6f) : 1.0f;

                const EntityHandle primaryVictim = meleeVictims.empty() ? kInvalidEntity : meleeVictims.front().handle;
                Vec2 aimDelta = meleeVictims.empty() ? (Vec2{x, y} - stf.pos) : (meleeVictims.front().pos - stf.pos);
                const float swingYaw = (aimDelta.lengthSq() > 1e-4f) ? std::atan2(aimDelta.x, aimDelta.y) : stf.facing;

                const bool isEmpoweredCross = (meleeTier == MeleeSkillVisualTier::HeavyFinisher) &&
                                              (skillCrit || executeEmpowered || spentComboPoints >= 4);
                const bool isHeavyStyle = (meleeTier == MeleeSkillVisualTier::HeavyFinisher ||
                                           meleeTier == MeleeSkillVisualTier::SpinWhirl);

                Color4 arcCol = skillCrit ? Color4{1.0f, 0.90f, 0.42f, 1.0f}
                              : (isHeavyStyle ? Color4{1.0f, 0.68f, 0.28f, 0.96f}
                                              : Color4{0.88f, 0.94f, 1.0f, 0.80f});
                if (const auto* eq = registry_.try_get<EquipmentComp>(ceNow)) {
                    const auto& mh = eq->slots[static_cast<std::size_t>(EquipSlot::MainHand)];
                    if (mh.has_value() && !mh->enchantId.empty()) {
                        if (const auto* en = bakedDb_.getEnchantById(ProtoId(mh->enchantId))) {
                            arcCol = skillCrit
                                ? Color4{en->glowColor.r * 0.55f + 0.45f,
                                         en->glowColor.g * 0.55f + 0.42f,
                                         en->glowColor.b * 0.55f + 0.24f, 1.0f}
                                : Color4{en->glowColor.r, en->glowColor.g, en->glowColor.b, isHeavyStyle ? 0.96f : 0.84f};
                        }
                    }
                }
                // Signature class palette overrides for unmistakable skill silhouettes
                if (ab.idStr == "ability.wow.divine_storm" || ab.vfxKind == "divine_storm") {
                    arcCol = {1.0f, 0.88f, 0.34f, 0.98f};
                } else if (ab.idStr == "ability.talent.crash_lightning") {
                    arcCol = skillCrit ? Color4{0.62f, 0.94f, 1.0f, 1.0f} : Color4{0.35f, 0.85f, 1.0f, 0.98f};
                } else if (ab.idStr == "ability.talent.shadow_dance") {
                    arcCol = skillCrit ? Color4{0.88f, 0.56f, 1.0f, 1.0f} : Color4{0.74f, 0.34f, 1.0f, 0.98f};
                } else if (ab.idStr == "ability.class.fan_of_knives" || ab.vfxKind == "poison_fan" ||
                           ab.idStr == "ability.talent.vendetta_strike" || ab.idStr == "ability.talent.feral_frenzy") {
                    arcCol = skillCrit ? Color4{0.58f, 1.0f, 0.54f, 1.0f} : Color4{0.36f, 0.98f, 0.44f, 0.96f};
                } else if (ab.idStr == "ability.wow.kidney_shot" || ab.vfxKind == "kidney_shot") {
                    arcCol = {0.86f, 0.38f, 1.0f, 0.96f};
                } else if (isEmpoweredCross) {
                    arcCol = skillCrit ? Color4{1.0f, 0.44f, 0.24f, 1.0f} : Color4{0.98f, 0.22f, 0.20f, 1.0f};
                } else if (ab.idStr == "ability.wow.bladestorm" || ab.vfxKind == "bladestorm" ||
                           ab.idStr == "ability.talent.blade_flurry") {
                    arcCol = skillCrit ? Color4{1.0f, 0.92f, 0.52f, 0.98f} : Color4{0.92f, 0.96f, 1.0f, 0.96f};
                }

                VisualEvent swingEv;
                swingEv.kind = VisualEventKind::AttackSwing;
                swingEv.pos = stf.pos;
                swingEv.height = terrain_.sampleHeight(stf.pos.x, stf.pos.y) + 1.02f * sScale;
                swingEv.color = arcCol;
                swingEv.school = ab.damageSchool;
                swingEv.yaw = swingYaw;
                swingEv.sourceUnit = caster;
                swingEv.targetUnit = primaryVictim;
                if (meleeTier == MeleeSkillVisualTier::SpinWhirl) {
                    swingEv.textOrFx = "slash_spin";
                    swingEv.radius = std::clamp(ab.aoeRadius * 0.72f, 1.85f, 3.60f);
                    swingEv.isCrit = skillCrit;
                    swingEv.isHeavy = true;
                    if (ab.spellEffect == "zone_dot" && !groundZones_.empty() && groundZones_.back().caster == caster) {
                        auto& gz = groundZones_.back();
                        gz.emitSpinSwing = true;
                        gz.spinYaw = swingYaw;
                        gz.spinColor = arcCol;
                        gz.spinCrit = skillCrit;
                    }
                } else if (meleeTier == MeleeSkillVisualTier::HeavyFinisher) {
                    swingEv.textOrFx = isEmpoweredCross ? "slash_cross" : "slash_heavy";
                    swingEv.radius = std::clamp(std::max(scm.attackRange, ab.aoeRadius * 0.88f), 1.65f, 3.00f);
                    swingEv.isCrit = isEmpoweredCross;
                    swingEv.isHeavy = true;
                } else {
                    swingEv.textOrFx = skillCrit ? "slash_crit" : "slash_normal";
                    swingEv.radius = std::clamp(scm.attackRange * 0.95f, 1.50f, 2.75f);
                    swingEv.isCrit = skillCrit;
                    swingEv.isHeavy = false;
                }
                pendingVisualEvents_.push_back(std::move(swingEv));

                // Capped directional impact sparks (at most 2 victims per skill cast to keep AoE crisp & clean)
                const bool emitSkillSparks = (meleeTier == MeleeSkillVisualTier::HeavyFinisher) ||
                                             (meleeTier == MeleeSkillVisualTier::SpinWhirl) ||
                                             skillCrit;
                if (emitSkillSparks && !meleeVictims.empty()) {
                    const std::size_t maxSparkVictims = std::min<std::size_t>(meleeVictims.size(), 2u);
                    const bool critSpark = skillCrit || isEmpoweredCross;
                    for (std::size_t vi = 0; vi < maxSparkVictims; ++vi) {
                        const auto& mv = meleeVictims[vi];
                        Vec2 sparkPos = mv.pos;
                        Vec2 toSrc = stf.pos - mv.pos;
                        const float d = toSrc.length();
                        if (d > 1e-3f) sparkPos = mv.pos + (toSrc / d) * std::min(0.32f, d * 0.4f);
                        VisualEvent sparkEv;
                        sparkEv.kind = VisualEventKind::EffectBurst;
                        sparkEv.pos = sparkPos;
                        sparkEv.height = terrain_.sampleHeight(sparkPos.x, sparkPos.y) + 0.95f;
                        sparkEv.textOrFx = critSpark ? "melee_crit_spark" : "melee_heavy_spark";
                        sparkEv.color = critSpark ? Color4{1.0f, 0.90f, 0.42f, 1.0f} : arcCol;
                        sparkEv.school = DamageSchool::Physical;
                        sparkEv.radius = critSpark ? 1.55f : 1.25f;
                        // SpinWhirl sparks leave sourceUnit invalid so spinning caster is never frozen by Hit-stop
                        sparkEv.sourceUnit = (meleeTier == MeleeSkillVisualTier::SpinWhirl) ? kInvalidEntity : caster;
                        sparkEv.targetUnit = mv.handle;
                        sparkEv.isCrit = critSpark;
                        sparkEv.isHeavy = true;
                        pendingVisualEvents_.push_back(std::move(sparkEv));
                    }
                }
            }
        }
    }

    EventContext ctx;
    ctx.eventName = "OnAbilityCast";
    ctx.triggeringUnit = caster;
    ctx.abilityId = ab.idStr;
    ctx.targetX = x;
    ctx.targetY = y;
    deferredEvents_.push_back({"OnAbilityCast", ab.idStr, ctx});
}

// ---- 炉石 / 脱战进食饮水（P1）----
bool SimWorld::useHearthstone(int32_t player) {
    if (player < 0 || player >= 8) return false;
    EntityHandle hero = getMainHero(player);
    if (!hero.valid() || !isUnitAlive(hero)) {
        hero = kInvalidEntity;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner == player) { hero = h; break; }
        }
    }
    if (!hero.valid()) return false;
    entt::entity he = resolveEntity(hero);
    if (he == entt::null) return false;
    const Vec2 pos = registry_.get<TransformComp>(he).pos;
    if (hearthstoneCooldownTicks_[static_cast<std::size_t>(player)] > 0) {
        showFloatingText(std::format("炉石冷却中 ({:.0f}s)!",
                                     static_cast<float>(hearthstoneCooldownTicks_[static_cast<std::size_t>(player)]) * kFixedDt),
                         pos.x, pos.y);
        return false;
    }
    if (registry_.get<StatsComp>(he).isInCombat(tick_)) {
        showFloatingText("战斗中无法使用炉石!", pos.x, pos.y);
        return false;
    }
    if (const auto* ch = registry_.try_get<ChannelingComp>(he); ch && ch->active) {
        showFloatingText("正在施法!", pos.x, pos.y);
        return false;
    }
    castAbilityAtPoint(hero, "ability.wow.hearthstone", pos.x, pos.y, 1);
    return true;
}

float SimWorld::hearthstoneCooldownSec(int32_t player) const noexcept {
    if (player < 0 || player >= 8) return 0.0f;
    return static_cast<float>(hearthstoneCooldownTicks_[static_cast<std::size_t>(player)]) * kFixedDt;
}

bool SimWorld::useFood(EntityHandle hero) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const auto& st = registry_.get<StatsComp>(e);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (st.isInCombat(tick_)) {
        showFloatingText("战斗中无法进食!", pos.x, pos.y);
        return false;
    }
    auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
    meta.foodRemainTicks = 15 * kFixedTickHz;
    meta.restAnchorPos = pos;
    showFloatingText("进食中（每秒回复 6% 生命）", pos.x, pos.y);
    return true;
}

bool SimWorld::useDrink(EntityHandle hero) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const auto& st = registry_.get<StatsComp>(e);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (st.isInCombat(tick_)) {
        showFloatingText("战斗中无法饮水!", pos.x, pos.y);
        return false;
    }
    auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
    meta.drinkRemainTicks = 15 * kFixedTickHz;
    meta.restAnchorPos = pos;
    showFloatingText("饮水中（每秒回复 6% 法力）", pos.x, pos.y);
    return true;
}

Vec2 SimWorld::resolvePlayerHomePos(int32_t player) const {
    // Priority: map-authored player start slot (出生点) -> player's own town hall -> placed hero -> map center.
    // Never fall back to a hardcoded (24,16) corner on large open-world maps (e.g. 720x720).
    const float maxX = std::max(0.5f, terrain_.worldWidth() - 0.5f);
    const float maxY = std::max(0.5f, terrain_.worldHeight() - 0.5f);
    Vec2 homePos{terrain_.worldWidth() * 0.5f, terrain_.worldHeight() * 0.5f};
    bool foundHome = false;
    if (player >= 1 && player <= 8 &&
        hasPlayerStartPos_[static_cast<std::size_t>(player)]) {
        homePos = playerStartPos_[static_cast<std::size_t>(player)];
        foundHome = true;
    }
    if (!foundHome) {
        for (EntityHandle bh : allPlayerBuildings(player)) {
            if (auto be = resolveEntity(bh); be != entt::null) {
                const auto& bid = registry_.get<UnitIdentityComp>(be);
                if (const auto* bp = bakedDb_.getUnit(bid.protoIndex); bp && bp->isTownHall) {
                    const Vec2 thPos = registry_.get<TransformComp>(be).pos;
                    homePos = thPos + Vec2{0.0f, -5.5f}; // in front of the hall, outside its footprint
                    foundHome = true;
                    break;
                }
            }
        }
    }
    if (!foundHome) {
        for (const auto& up : terrain_.unitPlacements()) {
            if (up.owner != player) continue;
            if (const auto* upProto = bakedDb_.getUnitById(ProtoId(up.protoId)); upProto && upProto->isHero) {
                homePos = {up.x, up.y};
                foundHome = true;
                break;
            }
        }
    }
    homePos.x = std::clamp(homePos.x, 0.5f, maxX);
    homePos.y = std::clamp(homePos.y, 0.5f, maxY);
    return homePos;
}

Vec2 SimWorld::teleportPlayerHeroesHome(int32_t player) {
    const Vec2 homePos = resolvePlayerHomePos(player);
    const std::vector<uint8_t>* dyn =
        dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
        ? &dynamicObstacleGrid_ : nullptr;
    const float maxX = std::max(0.5f, terrain_.worldWidth() - 0.5f);
    const float maxY = std::max(0.5f, terrain_.worldHeight() - 0.5f);

    // Order the player's heroes so the main hero lands directly at the spawn point and companions fan out around it.
    std::vector<EntityHandle> heroes;
    const EntityHandle mainHero = getMainHero(player);
    if (mainHero.valid() && isUnitAlive(mainHero)) {
        heroes.push_back(mainHero);
    }
    for (EntityHandle h : liveHandlesSnapshot()) {
        if (h == mainHero) continue;
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.isHero && id.owner == player) {
            heroes.push_back(h);
        }
    }

    int32_t heroIdx = 0;
    Vec2 firstHeroPos = homePos;
    for (EntityHandle h : heroes) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        // Spread multiple heroes on a ring around the spawn anchor instead of stacking on one tile.
        Vec2 offset{0.0f, 0.0f};
        if (heroIdx > 0) {
            const float ang = static_cast<float>(heroIdx - 1) * (2.0f * kPi / 6.0f);
            offset = Vec2{std::cos(ang) * 2.4f, std::sin(ang) * 2.4f};
        }
        Vec2 dest = homePos + offset;
        dest.x = std::clamp(dest.x, 0.5f, maxX);
        dest.y = std::clamp(dest.y, 0.5f, maxY);
        dest = terrain_.findNearestWalkable(dest, 16, dyn, id.movementType);
        registry_.get<TransformComp>(e).pos = dest;
        auto& ord = registry_.get<OrderComp>(e);
        ord.kind = OrderKind::Idle;
        ord.targetUnit = kInvalidEntity;
        ord.path.clear();
        ord.pathIndex = 0;
        ord.stuckTicks = 0;
        registry_.get<CombatComp>(e).currentTarget = kInvalidEntity;
        if (auto* ch = registry_.try_get<ChannelingComp>(e)) ch->active = false;
        playSpellVfx("blink", dest.x, dest.y, static_cast<int32_t>(DamageSchool::Arcane), 2.5f);
        if (heroIdx == 0) firstHeroPos = dest;
        ++heroIdx;
    }
    if (heroIdx > 0) {
        rebuildSpatialGrid();
        updateFogOfWar();
    }
    return heroIdx > 0 ? firstHeroPos : terrain_.findNearestWalkable(homePos, 16, dyn);
}

// ---- Shaman Totems: stationary pulse units (one per element per caster) ----
void SimWorld::updateTotems() {
    for (EntityHandle th : liveHandlesSnapshot()) {
        entt::entity te = resolveEntity(th);
        if (te == entt::null) continue;
        auto* tcPtr = registry_.try_get<TotemComp>(te);
        if (!tcPtr) continue;
        if (registry_.get<UnitIdentityComp>(te).dead) continue;
        if (tcPtr->remainingTicks > 0 && --tcPtr->remainingTicks <= 0) {
            removeUnit(th);
            continue;
        }
        if (tcPtr->ticksUntilNextPulse > 0) --tcPtr->ticksUntilNextPulse;
        if (tcPtr->ticksUntilNextPulse > 0) continue;
        tcPtr->ticksUntilNextPulse = std::max(1, tcPtr->pulseIntervalTicks);
        // Copy all fields out before any world-mutating call below (references may be invalidated).
        const EntityHandle ownerHero = tcPtr->ownerHero;
        const int32_t ownerId = tcPtr->ownerId;
        const float radius = std::max(1.0f, tcPtr->radius);
        const std::string auraBuffId = tcPtr->auraBuffId;
        const float auraBuffDuration = std::max(0.5f, tcPtr->auraBuffDuration);
        const float pulseDamage = tcPtr->pulseDamage;
        const float pulseHeal = tcPtr->pulseHeal;
        const DamageSchool school = tcPtr->school;
        const Vec2 tp = registry_.get<TransformComp>(te).pos;

        auto isAllyOfTotem = [&](int32_t otherOwner) {
            return otherOwner == ownerId || alliance_.isAlly(ownerId, otherOwner);
        };

        // 1) Buff totem (Stoneskin / Windfury): refresh the aura on nearby living allies every pulse.
        if (!auraBuffId.empty()) {
            const auto* bp = bakedDb_.getBuffById(ProtoId(auraBuffId));
            const float dur = bp ? std::max(auraBuffDuration, bp->duration) : auraBuffDuration;
            for (EntityHandle ah : getUnitsInRange(tp.x, tp.y, radius, -1)) {
                entt::entity ae = resolveEntity(ah);
                if (ae == entt::null) continue;
                const auto& aid = registry_.get<UnitIdentityComp>(ae);
                if (aid.dead || aid.isStructure || registry_.all_of<TotemComp>(ae)) continue;
                if (!isAllyOfTotem(aid.owner)) continue;
                addBuffFromSource(ownerHero, ah, auraBuffId, dur);
            }
        }
        // 2) Searing Totem: shoot the nearest living enemy in radius.
        if (pulseDamage > 0.0f) {
            EntityHandle best = kInvalidEntity;
            float bestD2 = radius * radius;
            for (EntityHandle vh : getUnitsInRange(tp.x, tp.y, radius, -1)) {
                entt::entity ve = resolveEntity(vh);
                if (ve == entt::null) continue;
                const auto& vid = registry_.get<UnitIdentityComp>(ve);
                if (vid.dead || vid.isStructure || !alliance_.isEnemy(ownerId, vid.owner)) continue;
                const float d2 = Vec2::distanceSq(tp, registry_.get<TransformComp>(ve).pos);
                if (d2 < bestD2) { bestD2 = d2; best = vh; }
            }
            if (best.valid()) {
                dealDamageEx(ownerHero.valid() ? ownerHero : th, best, pulseDamage, DamageType::Magic, false, school, false, true);
                if (entt::entity be = resolveEntity(best); be != entt::null) {
                    const Vec2 bp = registry_.get<TransformComp>(be).pos;
                    playSpellVfx("flame_strike", bp.x, bp.y, static_cast<int32_t>(DamageSchool::Fire), 1.4f);
                }
            }
        }
        // 3) Healing Stream Totem: heal the lowest-health-ratio living ally in radius.
        if (pulseHeal > 0.0f) {
            EntityHandle best = kInvalidEntity;
            float bestRatio = 1.01f;
            for (EntityHandle ah : getUnitsInRange(tp.x, tp.y, radius, -1)) {
                entt::entity ae = resolveEntity(ah);
                if (ae == entt::null) continue;
                const auto& aid = registry_.get<UnitIdentityComp>(ae);
                if (aid.dead || aid.isStructure || registry_.all_of<TotemComp>(ae)) continue;
                if (!isAllyOfTotem(aid.owner)) continue;
                const auto& ast = registry_.get<StatsComp>(ae);
                if (ast.hp >= static_cast<float>(ast.maxHp.value()) - 1.0f) continue;
                const float ratio = ast.hp / std::max(1.0f, static_cast<float>(ast.maxHp.value()));
                if (ratio < bestRatio) { bestRatio = ratio; best = ah; }
            }
            if (best.valid()) {
                if (entt::entity be = resolveEntity(best); be != entt::null) {
                    auto& bst = registry_.get<StatsComp>(be);
                    const float effPulse = applyPvpHealingScale(ownerHero.valid() ? ownerHero : th, best, pulseHeal);
                    const float before = bst.hp;
                    bst.hp = std::min(static_cast<float>(bst.maxHp.value()), bst.hp + effPulse);
                    const float eff = std::max(0.0f, bst.hp - before);
                    const Vec2 bp = registry_.get<TransformComp>(be).pos;
                    showFloatingText(std::format("+{:.0f}", eff), bp.x, bp.y);
                    playSpellVfx("holy_light", bp.x, bp.y, static_cast<int32_t>(DamageSchool::Nature), 1.4f);
                    if (eff > 0.5f && ownerHero.valid()) addHealingThreat(ownerHero, eff);
                }
            }
        }
    }
}

// ---- On-hit class mechanics: Paladin seals / Judgement debuffs / Hunter Aspect of the Viper ----
void SimWorld::triggerOnHitClassMechanics(EntityHandle source, EntityHandle target, float swingDamage) {
    entt::entity se = resolveEntity(source);
    entt::entity te = resolveEntity(target);
    if (se == entt::null || te == entt::null) return;
    {
        const auto& sid = registry_.get<UnitIdentityComp>(se);
        const auto& tid = registry_.get<UnitIdentityComp>(te);
        if (sid.dead || tid.dead) return;
        // Only player-side units (heroes and their summons) trigger seal / judgement procs.
        if (!(sid.isHero || sid.owner >= 1) || sid.owner > 6) return;
    }
    bool hasSealRight = false, hasSealWis = false, hasSealLight = false, hasViper = false;
    {
        const auto& sbl = registry_.get<BuffListComp>(se);
        const ProtoId sealRightId = ProtoId("buff.class.seal_righteousness");
        const ProtoId sealWisId = ProtoId("buff.class.seal_wisdom");
        const ProtoId sealLightId = ProtoId("buff.class.seal_light");
        const ProtoId viperId = ProtoId("buff.class.aspect_viper");
        for (const auto& b : sbl.active) {
            if (b.buffId == sealRightId) hasSealRight = true;
            else if (b.buffId == sealWisId) hasSealWis = true;
            else if (b.buffId == sealLightId) hasSealLight = true;
            else if (b.buffId == viperId) hasViper = true;
        }
    }
    // Seal of Righteousness: extra holy damage on each landed basic attack (never recurses; isBasicAttack=false).
    if (hasSealRight) {
        const float extra = std::max(6.0f, swingDamage * 0.35f);
        dealDamageEx(source, target, extra, DamageType::Magic, false, DamageSchool::Arcane, false, true);
    }
    // Re-resolve after the nested damage call (it may have killed the target / emplaced components).
    se = resolveEntity(source);
    if (se == entt::null || registry_.get<UnitIdentityComp>(se).dead) return;
    auto& sst = registry_.get<StatsComp>(se);
    const Vec2 spos = registry_.get<TransformComp>(se).pos;
    const float maxMana = static_cast<float>(sst.maxMana.value());
    const float maxHp = static_cast<float>(sst.maxHp.value());
    if (hasSealWis && sst.mana < maxMana - 0.5f) {
        const float gain = std::min(maxMana - sst.mana, maxMana * 0.04f);
        sst.mana += gain;
        if (gain > 0.5f) showFloatingText(std::format("+{:.0f} 法力", gain), spos.x, spos.y);
    }
    if (hasSealLight && sst.hp < maxHp - 0.5f) {
        const float gain = std::min(maxHp - sst.hp, maxHp * 0.03f);
        sst.hp += gain;
        if (gain > 0.5f) showFloatingText(std::format("+{:.0f}", gain), spos.x, spos.y);
    }
    // Aspect of the Viper: basic attacks restore Focus (or 2% mana for non-Focus hunters).
    if (hasViper && sst.mana < maxMana - 0.5f) {
        const float gain = std::min(maxMana - sst.mana,
                                    (sst.resourceType == ResourceType::Focus) ? 6.0f : maxMana * 0.02f);
        sst.mana += gain;
        if (gain > 0.5f) showFloatingText(std::format("+{:.0f} {}", gain, ResourceTypeNameZh(sst.resourceType)), spos.x, spos.y);
    }
    // Judgement of Wisdom / Light debuffs on the victim: allied player-side basic attacks restore mana / health.
    te = resolveEntity(target);
    if (te == entt::null || registry_.get<UnitIdentityComp>(te).dead) return;
    bool hasJW = false, hasJL = false;
    {
        const auto& tbl = registry_.get<BuffListComp>(te);
        const ProtoId jWisId = ProtoId("buff.class.judgement_wisdom");
        const ProtoId jLightId = ProtoId("buff.class.judgement_light");
        for (const auto& b : tbl.active) {
            if (b.buffId == jWisId) hasJW = true;
            else if (b.buffId == jLightId) hasJL = true;
        }
    }
    sst = registry_.get<StatsComp>(se);
    if (hasJW && sst.mana < maxMana - 0.5f) {
        const float gain = std::min(maxMana - sst.mana, maxMana * 0.02f);
        sst.mana += gain;
        if (gain > 0.5f) showFloatingText(std::format("+{:.0f} 法力", gain), spos.x, spos.y);
    }
    if (hasJL && sst.hp < maxHp - 0.5f) {
        const float gain = std::min(maxHp - sst.hp, maxHp * 0.02f);
        sst.hp += gain;
        if (gain > 0.5f) showFloatingText(std::format("+{:.0f}", gain), spos.x, spos.y);
    }
}

// P0-6: 宠物控制条命令 —— slotIndex: 0=攻击(主人当前目标/最近敌人), 1=跟随, 2=停留
void SimWorld::petCommand(const SimCommand& cmd) {
    EntityHandle petH = cmd.units.empty() ? kInvalidEntity : cmd.units.front();
    entt::entity pe = resolveEntity(petH);
    if (pe == entt::null) return;
    if (registry_.get<UnitIdentityComp>(pe).dead) return;
    const auto* sl = registry_.try_get<SummonLifetimeComp>(pe);
    if (!sl || !sl->ownerHero.valid()) return;
    auto& pord = registry_.get<OrderComp>(pe);
    auto& pcm = registry_.get<CombatComp>(pe);
    if (cmd.slotIndex == 2) {
        pord.kind = OrderKind::Idle;
        pord.path.clear();
        pord.pathIndex = 0;
        pord.holdPosition = true;
        pcm.currentTarget = kInvalidEntity;
        return;
    }
    if (cmd.slotIndex == 1) {
        pord.holdPosition = false;
        pcm.currentTarget = kInvalidEntity;
        if (entt::entity oe = resolveEntity(sl->ownerHero); oe != entt::null) {
            const Vec2 op = registry_.get<TransformComp>(oe).pos;
            orderMoveTo(petH, op.x, op.y);
        }
        return;
    }
    pord.holdPosition = false;
    EntityHandle tgt = kInvalidEntity;
    if (entt::entity oe = resolveEntity(sl->ownerHero); oe != entt::null) {
        const auto& ocm = registry_.get<CombatComp>(oe);
        if (ocm.currentTarget.valid() && isUnitAlive(ocm.currentTarget)) tgt = ocm.currentTarget;
    }
    if (!tgt.valid()) {
        const Vec2 petPos = registry_.get<TransformComp>(pe).pos;
        const int32_t petOwner = getUnitOwner(petH);
        float bestD2 = 34.0f * 34.0f;
        for (EntityHandle ch : spatialGrid_.queryRadius(petPos, 34.0f, -1)) {
            if (ch == petH) continue;
            entt::entity ce = resolveEntity(ch);
            if (ce == entt::null) continue;
            const auto& cid = registry_.get<UnitIdentityComp>(ce);
            if (cid.dead || !alliance_.isEnemy(petOwner, cid.owner)) continue;
            const float d2 = Vec2::distanceSq(petPos, registry_.get<TransformComp>(ce).pos);
            if (d2 < bestD2) { bestD2 = d2; tgt = ch; }
        }
    }
    if (tgt.valid()) orderAttackUnit(petH, tgt);
}

void SimWorld::updateChannelingAurasAndSummons() {
    // 1. Timed Summon expiration
    // 1. Summon Lifetime Decay & Out-of-Combat Pet Auto-Follow Owner Hero
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<SummonLifetimeComp>(e)) continue;
        auto& sl = registry_.get<SummonLifetimeComp>(e);
        // remainingTicks < 0 => permanent summon (hunter pet): never decays; only the follow logic runs.
        if (sl.remainingTicks > 0 && --sl.remainingTicks <= 0) {
            killUnit(h);
            continue;
        }
        if ((tick_ % 10 == 0) && sl.ownerHero.valid() && isUnitAlive(sl.ownerHero)) {
            entt::entity oe = resolveEntity(sl.ownerHero);
            const auto& uid = registry_.get<UnitIdentityComp>(e);
            if (oe != entt::null && !uid.dead && !uid.isStructure) {
                const Vec2 petPos = registry_.get<TransformComp>(e).pos;
                const Vec2 ownerPos = registry_.get<TransformComp>(oe).pos;
                const float distOwner = Vec2::distance(petPos, ownerPos);
                const auto& cm = registry_.get<CombatComp>(e);
                const auto& ord = registry_.get<OrderComp>(e);
                const bool hasLiveTarget = cm.currentTarget.valid() && isUnitAlive(cm.currentTarget);
                if (distOwner > 14.0f) {
                    // Too far from master -> leash back to master's side
                    orderMoveTo(h, ownerPos.x, ownerPos.y);
                } else if (!hasLiveTarget && ord.kind == OrderKind::Idle && distOwner > 4.2f) {
                    // Out of combat & idle -> trot beside master
                    float angle = static_cast<float>((h.index * 137u) % 360u) * (kPi / 180.0f);
                    Vec2 followPt{
                        std::clamp(ownerPos.x + std::cos(angle) * 2.2f, 1.0f, terrain_.worldWidth() - 1.0f),
                        std::clamp(ownerPos.y + std::sin(angle) * 2.2f, 1.0f, terrain_.worldHeight() - 1.0f)
                    };
                    orderAttackMoveTo(h, followPt.x, followPt.y);
                }
            }
        }
        // 1b. Summon stat sync with master level (hunters pets stay relevant at high levels)
        constexpr uint64_t kSummonSyncModId = 994000ULL;
        if ((tick_ % 30 == 0) && sl.ownerHero.valid() && isUnitAlive(sl.ownerHero)) {
            entt::entity oe = resolveEntity(sl.ownerHero);
            if (oe != entt::null && registry_.all_of<HeroProgressComp, StatsComp>(oe) &&
                registry_.all_of<StatsComp>(e)) {
                const auto& ownerProg = registry_.get<HeroProgressComp>(oe);
                auto& stP = registry_.get<StatsComp>(e);
                auto& stO = registry_.get<StatsComp>(oe);
                stP.maxHp.removeBySource(kSummonSyncModId);
                stP.attackDamage.removeBySource(kSummonSyncModId);
                // Permanent hunter pets scale with owner level & attack power; temporary summons get a milder bump.
                const bool isPet = (sl.remainingTicks < 0 || sl.sourceAbilityId == "ability.hunter.call_pet");
                const float atkBonusPct = isPet
                    ? (0.55f * static_cast<float>(std::max(0, ownerProg.level - 1)))
                    : (0.15f * static_cast<float>(std::max(0, ownerProg.level - 1)));
                const float hpBonusPct = isPet
                    ? (0.45f * static_cast<float>(std::max(0, ownerProg.level - 1)))
                    : (0.10f * static_cast<float>(std::max(0, ownerProg.level - 1)));
                if (atkBonusPct > 0.0f) stP.attackDamage.addModifier({kSummonSyncModId, ModifierOp::Percent, atkBonusPct, 0});
                if (hpBonusPct > 0.0f) stP.maxHp.addModifier({kSummonSyncModId, ModifierOp::Percent, hpBonusPct, 0});
                registry_.get<UnitIdentityComp>(e).unitLevel = std::max(1, ownerProg.level);
            }
        }
    }

    // 2. Interruptible Channeling / Cast Time progression
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<ChannelingComp>(e)) continue;
        auto& ch = registry_.get<ChannelingComp>(e);
        if (!ch.active) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        const auto& bl = registry_.get<BuffListComp>(e);
        if (id.dead || bl.isStunned() || bl.isSilenced() || bl.isPolymorphed()) {
            ch.active = false;
            continue;
        }
        registry_.get<CombatComp>(e).anim = AnimState::Cast;
        // P0-5: 读条期间视线被遮挡（走位/绕柱）→ 施法失败
        if (const auto* cab = bakedDb_.getAbilityById(ProtoId(ch.abilityId));
            cab && (cab->targetType == "unit_enemy" || cab->targetType == "unit_ally" ||
                    cab->targetType == "point_ground")) {
            const Vec2 cpos = registry_.get<TransformComp>(e).pos;
            if (!hasCombatLineOfSight(cpos, ch.targetPos, id.movementType)) {
                ch.active = false;
                showFloatingText("视线被阻挡：施法失败", cpos.x, cpos.y);
                continue;
            }
        }
        // WoW: re-validate the locked unit right before the payload fires (dead / out of range / no LOS).
        if (const auto* cab = bakedDb_.getAbilityById(ProtoId(ch.abilityId));
            cab && ch.targetUnit.valid() && (cab->targetType == "unit_enemy" || cab->targetType == "unit_ally")) {
            const Vec2 cpos = registry_.get<TransformComp>(e).pos;
            entt::entity te = resolveEntity(ch.targetUnit);
            bool targetOk = false;
            if (te != entt::null && !registry_.get<UnitIdentityComp>(te).dead) {
                const Vec2 tpos = registry_.get<TransformComp>(te).pos;
                const float dist = Vec2::distance(cpos, tpos);
                const float effRange = cab->castRange * computeTalentAbilityMods(e, cab->idStr).rangeMult;
                targetOk = (effRange <= 0.1f || dist <= effRange) &&
                           (cab->minRange <= 0.01f || dist >= cab->minRange) &&
                           hasCombatLineOfSight(cpos, tpos, id.movementType);
                if (targetOk) ch.targetPos = tpos;
            }
            if (!targetOk) {
                ch.active = false;
                ch.targetUnit = kInvalidEntity;
                showFloatingText("目标失效：施法中断", cpos.x, cpos.y);
                continue;
            }
        }
        if (--ch.remainingTicks <= 0) {
            const EntityHandle chTarget = ch.targetUnit;
            ch.active = false;
            ch.targetUnit = kInvalidEntity;
            if (const auto* ab = bakedDb_.getAbilityById(ProtoId(ch.abilityId))) {
                executeAbilityPayload(h, *ab, ch.targetPos.x, ch.targetPos.y, ch.level, chTarget);
            }
        }
    }

    // 2.5. WoW Spell Queue Buffer Flush: fire queued ability on the exact tick GCD/cast becomes ready!
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<AbilityBookComp>(e)) continue;
        if (registry_.get<UnitIdentityComp>(e).dead) continue;
        auto& book = registry_.get<AbilityBookComp>(e);
        if (!book.queuedSpell.active) continue;
        const auto& st = registry_.get<StatsComp>(e);
        const auto* ch = registry_.try_get<ChannelingComp>(e);
        const bool castingNow = (ch && ch->active);
        const int32_t qSlot = book.queuedSpell.slotIndex;
        const bool slotValid = (qSlot >= 0 && qSlot < static_cast<int32_t>(book.slots.size()));
        if (!slotValid) {
            book.queuedSpell.active = false;
            continue;
        }
        const auto* ab = bakedDb_.getAbilityById(ProtoId(book.slots[static_cast<std::size_t>(qSlot)].abilityId));
        const bool gcdReady = (!ab || !ab->triggersGcd || st.gcdTicks <= 0);
        const bool cdReady = (book.slots[static_cast<std::size_t>(qSlot)].cooldownTicks <= 0);
        if (!castingNow && gcdReady && cdReady) {
            const Vec2 qPos = book.queuedSpell.targetPos;
            const EntityHandle qTarget = book.queuedSpell.targetUnit;
            book.queuedSpell.active = false;
            if (qTarget.valid()) {
                float ux = qPos.x, uy = qPos.y;
                if (isUnitAlive(qTarget) && getUnitPos(qTarget, ux, uy)) {
                    castAbilitySlotOnTarget(h, qSlot, qTarget, ux, uy);
                }
            } else {
                castAbilitySlot(h, qSlot, qPos.x, qPos.y);
            }
        } else if (--book.queuedSpell.expireTicks <= 0) {
            book.queuedSpell.active = false;
        }
    }

    // 3. Passive Auras (pulse every 15 ticks = 0.5s)
    if (tick_ % 15 == 0) {
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null || !registry_.all_of<AbilityBookComp>(e)) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead) continue;
            const auto& pos = registry_.get<TransformComp>(e).pos;
            for (const auto& sl : registry_.get<AbilityBookComp>(e).slots) {
                const auto* ab = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
                if (!ab || !ab->isPassive) continue;
                if (ab->isAura) {
                    if (ab->applyBuffStr.empty()) continue;
                    auto nearby = getUnitsInRange(pos.x, pos.y, std::max(2.0f, ab->aoeRadius), -1);
                    for (EntityHandle nh : nearby) {
                        int32_t no = getUnitOwner(nh);
                        bool match = ab->auraAffectsEnemies ? alliance_.isEnemy(id.owner, no) : alliance_.isAlly(id.owner, no);
                        if (match) addBuffFromSource(h, nh, ab->applyBuffStr, 1.2f, true);
                    }
                } else if (!ab->applyBuffStr.empty()) {
                    // Non-aura passives keep their effect buff applied (and refreshed) on the owner.
                    addBuffFromSource(h, h, ab->applyBuffStr, 1.2f, true);
                }
            }
        }
    }

    // 4. Persistent Ground AoE Zones (Blizzard, Rain of Fire, Bladestorm, Consecration, Tranquility, etc.)
    for (auto it = groundZones_.begin(); it != groundZones_.end();) {
        if (it->followCaster) {
            entt::entity ce = resolveEntity(it->caster);
            if (ce == entt::null || registry_.get<UnitIdentityComp>(ce).dead) {
                it = groundZones_.erase(it);
                continue;
            }
            it->pos = registry_.get<TransformComp>(ce).pos;
        }
        if (--it->ticksUntilNextPulse > 0) {
            ++it;
            continue;
        }
        it->ticksUntilNextPulse = it->pulseIntervalTicks;
        playSpellVfx(it->vfxKind, it->pos.x, it->pos.y, static_cast<int32_t>(it->school), it->radius);
        if (it->isHealZone) {
            auto nearby = getUnitsInRange(it->pos.x, it->pos.y, it->radius, -1);
            float totalEffectiveHeal = 0.0f;
            for (EntityHandle ah : nearby) {
                if (!isPartySupportTarget(it->caster, ah)) continue;
                if (auto ae = resolveEntity(ah); ae != entt::null) {
                    auto& ast = registry_.get<StatsComp>(ae);
                    const float effPulse = applyPvpHealingScale(it->caster, ah, it->healPerPulse);
                    if (effPulse <= 0.0f) continue;
                    const float beforeHp = ast.hp;
                    ast.hp = std::min(static_cast<float>(ast.maxHp.value()), ast.hp + effPulse);
                    totalEffectiveHeal += std::max(0.0f, ast.hp - beforeHp);
                    auto ap = registry_.get<TransformComp>(ae).pos;
                    showFloatingText(std::format("+{:.0f}", effPulse), ap.x, ap.y);
                }
            }
            if (totalEffectiveHeal > 0.5f) addHealingThreat(it->caster, totalEffectiveHeal);
        } else {
            // WoW target-list truncation: drop everything past the AoE cap, no damage dilution.
            std::vector<EntityHandle> victims;
            for (EntityHandle vh : getUnitsInRange(it->pos.x, it->pos.y, it->radius, -1)) {
                if (alliance_.isEnemy(it->casterOwner, getUnitOwner(vh))) victims.push_back(vh);
            }
            if (static_cast<int32_t>(victims.size()) > kAoeTargetCap) {
                std::sort(victims.begin(), victims.end(), [&](EntityHandle a, EntityHandle b) {
                    float ax = 0.0f, ay = 0.0f, bx = 0.0f, by = 0.0f;
                    getUnitPos(a, ax, ay);
                    getUnitPos(b, bx, by);
                    const float da = Vec2::distanceSq({ax, ay}, it->pos);
                    const float db = Vec2::distanceSq({bx, by}, it->pos);
                    if (da != db) return da < db;
                    return a.index < b.index;
                });
                victims.resize(static_cast<std::size_t>(kAoeTargetCap));
            }
            DamageType dt = (it->school == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
            for (EntityHandle vh : victims) {
                float pulseDmg = it->damagePerPulse;
                if (it->targetMaxHpPct > 0.0f) {
                    if (entt::entity ve = resolveEntity(vh); ve != entt::null) {
                        const float vMaxHp = static_cast<float>(std::max(1.0, registry_.get<StatsComp>(ve).maxHp.value()));
                        pulseDmg = std::max(pulseDmg, vMaxHp * it->targetMaxHpPct);
                    }
                }
                if (pulseDmg > 0.0f) {
                    dealDamageEx(it->caster, vh, pulseDmg, dt, it->school == DamageSchool::Physical, it->school,
                                 false, false, false, MeleeOutcome::Hit, it->spinCrit, it->emitSpinSwing, it->emitSpinSwing);
                }
                if (!it->applyBuffId.empty()) {
                    addBuffFromSource(it->caster, vh, it->applyBuffId, it->buffDuration);
                }
            }
            if (it->emitSpinSwing) {
                it->spinYaw += 1.35f;
                float sScale = 1.0f;
                if (entt::entity ceSpin = resolveEntity(it->caster); ceSpin != entt::null) {
                    const auto& cid = registry_.get<UnitIdentityComp>(ceSpin);
                    if (const auto* sp = bakedDb_.getUnit(cid.protoIndex)) sScale = std::clamp(sp->scale, 0.65f, 2.6f);
                    auto& scm = registry_.get<CombatComp>(ceSpin);
                    scm.attackAnimTicks = std::max(scm.attackAnimTicks, 10);
                    scm.anim = AnimState::Attack;
                }
                VisualEvent spinEv;
                spinEv.kind = VisualEventKind::AttackSwing;
                spinEv.pos = it->pos;
                spinEv.height = terrain_.sampleHeight(it->pos.x, it->pos.y) + 1.02f * sScale;
                spinEv.textOrFx = "slash_spin";
                spinEv.color = it->spinColor;
                spinEv.school = it->school;
                spinEv.radius = std::clamp(it->radius * 0.72f, 1.85f, 3.60f);
                spinEv.yaw = it->spinYaw;
                spinEv.sourceUnit = it->caster;
                spinEv.targetUnit = victims.empty() ? kInvalidEntity : victims.front();
                spinEv.isCrit = it->spinCrit;
                spinEv.isHeavy = true;
                pendingVisualEvents_.push_back(std::move(spinEv));

                if (!victims.empty()) {
                    float vx = it->pos.x, vy = it->pos.y;
                    if (getUnitPos(victims.front(), vx, vy)) {
                        Vec2 vpos{vx, vy};
                        Vec2 toSrc = it->pos - vpos;
                        const float d = toSrc.length();
                        Vec2 sparkPos = (d > 1e-3f) ? (vpos + (toSrc / d) * std::min(0.32f, d * 0.4f)) : vpos;
                        VisualEvent sparkEv;
                        sparkEv.kind = VisualEventKind::EffectBurst;
                        sparkEv.pos = sparkPos;
                        sparkEv.height = terrain_.sampleHeight(sparkPos.x, sparkPos.y) + 0.95f;
                        sparkEv.textOrFx = it->spinCrit ? "melee_crit_spark" : "melee_heavy_spark";
                        sparkEv.color = it->spinColor;
                        sparkEv.school = DamageSchool::Physical;
                        sparkEv.radius = it->spinCrit ? 1.45f : 1.15f;
                        sparkEv.sourceUnit = kInvalidEntity; // Victim-only stagger during whirlwind/bladestorm
                        sparkEv.targetUnit = victims.front();
                        sparkEv.isCrit = it->spinCrit;
                        sparkEv.isHeavy = true;
                        pendingVisualEvents_.push_back(std::move(sparkEv));
                    }
                }
            }
            if (it->damagePerPulse > 0.0f) {
                damageInteractablesInRange(it->pos, it->radius, it->damagePerPulse, it->caster);
            }
        }
        if (--it->remainingPulses <= 0) {
            it = groundZones_.erase(it);
        } else {
            ++it;
        }
    }
}

const InteractableDef* SimWorld::findInteractable(std::string_view interactableId) const noexcept {
    if (interactableId.empty()) return nullptr;
    for (const auto& inter : interactables_) {
        if (inter.id == interactableId) return &inter;
    }
    return nullptr;
}

int32_t SimWorld::damageInteractablesInRange(Vec2 center, float radius, float dmg, EntityHandle attacker,
                                             std::string_view excludeId) {
    if (dmg <= 0.0f || radius <= 0.05f) return 0;
    std::vector<std::string> hitIds;
    for (const auto& inter : interactables_) {
        if (inter.destroyed || (!excludeId.empty() && inter.id == excludeId)) continue;
        bool isDest = (inter.kind == InteractableKind::DestructibleChest ||
                       inter.kind == InteractableKind::DestructibleGate ||
                       !inter.destructibleProtoId.empty());
        if (!isDest) continue;
        if (Vec2::distance(inter.pos, center) <= radius + inter.radius) {
            hitIds.push_back(inter.id);
        }
    }
    int32_t count = 0;
    for (const auto& id : hitIds) {
        if (damageInteractable(id, dmg, attacker)) ++count;
    }
    return count;
}

bool SimWorld::damageInteractable(std::string_view interactableId, float dmg, EntityHandle attacker) {
    if (dmg <= 0.0f) return false;
    for (auto& inter : interactables_) {
        if (inter.id != interactableId || inter.destroyed) continue;
        bool isDestructible = (inter.kind == InteractableKind::DestructibleChest ||
                               inter.kind == InteractableKind::DestructibleGate ||
                               !inter.destructibleProtoId.empty());
        if (!isDestructible) return false;

        float effectiveDmg = dmg;
        if (inter.armor > 0.0f) {
            effectiveDmg = std::max(1.0f, dmg * ArmorPhysicalDamageMultiplier(inter.armor));
        }
        inter.hp = std::max(0.0f, inter.hp - effectiveDmg);
        {
            VisualEvent dmgEv;
            dmgEv.kind = VisualEventKind::FloatingText;
            dmgEv.pos = inter.pos;
            dmgEv.height = terrain_.sampleHeight(inter.pos.x, inter.pos.y) + 1.6f;
            dmgEv.textOrFx = std::format("{:.0f}", effectiveDmg);
            dmgEv.color = Color4{1.0f, 1.0f, 1.0f, 1.0f};
            dmgEv.radius = 1.0f;
            pendingVisualEvents_.push_back(std::move(dmgEv));
        }
        playSoundProto(inter.sfxHit.empty() ? "sound.base.hit" : inter.sfxHit, inter.pos.x, inter.pos.y);

        if (inter.hp <= 0.0f) {
            // Mark destroyed & copy fields BEFORE emitting explosion / chain-detonation (prevents infinite recursion or iterator invalidation)
            inter.destroyed = true;
            inter.active = false;
            const std::string destroyedId = inter.id;
            const InteractableKind destroyedKind = inter.kind;
            const Vec2 blastPos = inter.pos;
            const float blastRadSelf = inter.radius;
            const std::string lootId = inter.lootTableId;
            std::vector<InlineDropEntry> inlineDrops;
            inlineDrops.reserve(inter.inlineDrops.size());
            for (const auto& drop : inter.inlineDrops) inlineDrops.push_back({drop.first, drop.second});
            const int32_t lumYield = inter.lumberYield;
            const bool hadBlock = (destroyedKind == InteractableKind::DestructibleGate || inter.blocksPath);
            const std::string deathSfx = inter.sfxDeath.empty() ? "sound.base.death" : inter.sfxDeath;
            const float expRadius = inter.explosionRadius;
            const float expDamage = inter.explosionDamage;
            const bool hasExplosion = (expRadius > 0.1f && expDamage > 0.0f);

            playSpellVfx("fire_storm", blastPos.x, blastPos.y,
                         static_cast<int32_t>(hasExplosion ? DamageSchool::Fire : DamageSchool::Physical),
                         hasExplosion ? std::max(2.5f, expRadius) : 2.0f);
            playSoundProto(deathSfx, blastPos.x, blastPos.y);

            if (!inlineDrops.empty()) {
                rollInlineDrops(inlineDrops, blastPos.x, blastPos.y);
                showFloatingText("宝箱已开启!", blastPos.x, blastPos.y);
            } else if (!lootId.empty()) {
                rollLootTableForContext(lootId, blastPos.x, blastPos.y, 0, dungeonState_.active, false, inter.lootChanceMult);
                showFloatingText("宝箱已开启!", blastPos.x, blastPos.y);
            }
            if (lumYield > 0) {
                int32_t owner = attacker.valid() ? getUnitOwner(attacker) : 1;
                if (owner < 1 || owner > 6) owner = 1;
                addLumber(owner, lumYield);
                showFloatingText(std::format("+{} 木材", lumYield), blastPos.x, blastPos.y);
            }
            if (hadBlock) {
                terrain_.applyBlockBrush(blastPos.x, blastPos.y, std::max(1.2f, blastRadSelf), false);
                navMeshDirty_ = true;
                ++terrainPathingRevision_;
                if (destroyedKind == InteractableKind::DestructibleGate && !hasExplosion) {
                    showFloatingText("城门已被摧毁!", blastPos.x, blastPos.y);
                }
            }

            EventContext ctx;
            ctx.eventName = "OnDestructibleDestroyed";
            ctx.triggeringUnit = attacker;
            ctx.eventText = destroyedId;
            ctx.targetX = blastPos.x;
            ctx.targetY = blastPos.y;
            deferredEvents_.push_back({"OnDestructibleDestroyed", "", ctx});

            // Explosive Destructible (e.g. Powder Barrel): AoE Fire damage to units + chain detonation of nearby destructibles!
            if (hasExplosion) {
                showFloatingText(std::format("轰! 爆炸 -{:.0f}", expDamage), blastPos.x, blastPos.y);

                // Collect chain-detonation targets BEFORE damaging so interactables_ iteration is completely safe
                std::vector<std::string> chainTargets;
                for (const auto& other : interactables_) {
                    if (other.destroyed || other.id == destroyedId) continue;
                    bool otherDest = (other.kind == InteractableKind::DestructibleChest ||
                                      other.kind == InteractableKind::DestructibleGate ||
                                      !other.destructibleProtoId.empty());
                    if (!otherDest) continue;
                    if (Vec2::distance(other.pos, blastPos) <= expRadius + other.radius) {
                        chainTargets.push_back(other.id);
                    }
                }

                // AoE Fire damage to all units in blast radius
                auto victims = getUnitsInRange(blastPos.x, blastPos.y, expRadius, -1);
                for (EntityHandle vh : victims) {
                    dealDamageEx(attacker, vh, expDamage, DamageType::Magic, false, DamageSchool::Fire, false);
                }

                // Trigger chain detonation on nearby destructibles
                for (const auto& cid : chainTargets) {
                    damageInteractable(cid, expDamage, attacker);
                }
            }
        }
        return true;
    }
    return false;
}

void SimWorld::updateInteractablesAndCamps() {
    // 1. World Interactables (Waygate, Healing Fountain, SwitchTrap)
    for (auto& inter : interactables_) {
        if (inter.cooldownTicks > 0) --inter.cooldownTicks;
        if (!inter.active || inter.destroyed) continue;
        const int32_t authoredCd = inter.triggerCooldownTicks > 0 ? inter.triggerCooldownTicks : 0;

        if (inter.kind == InteractableKind::Waygate && inter.cooldownTicks <= 0) {
            auto units = getUnitsInRange(inter.pos.x, inter.pos.y, inter.radius, -1);
            for (EntityHandle uh : units) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null || registry_.get<UnitIdentityComp>(ue).isStructure) continue;
                // Dungeon exit portal ("返回艾泽拉斯"): only living player heroes trigger leaving the dungeon.
                if (inter.id == "dungeon.return_portal") {
                    const auto& uid = registry_.get<UnitIdentityComp>(ue);
                    if (uid.dead || !uid.isHero) continue;
                    inter.cooldownTicks = authoredCd > 0 ? authoredCd : 45;
                    dungeonExitPending_ = true;
                    break;
                }
                auto& tf = registry_.get<TransformComp>(ue);
                tf.pos = inter.targetPos;
                registry_.get<OrderComp>(ue).kind = OrderKind::Idle;
                inter.cooldownTicks = authoredCd > 0 ? authoredCd : 45;
                playSpellVfx("blink", inter.pos.x, inter.pos.y, static_cast<int32_t>(DamageSchool::Arcane), 1.8f);
                playSpellVfx("blink", inter.targetPos.x, inter.targetPos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.2f);
                showFloatingText("传送阵传送!", inter.targetPos.x, inter.targetPos.y);
                break;
            }
        } else if (inter.kind == InteractableKind::HealingFountain && tick_ % 15 == 0) {
            auto units = getUnitsInRange(inter.pos.x, inter.pos.y, inter.radius, -1);
            for (EntityHandle uh : units) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null || registry_.get<UnitIdentityComp>(ue).isStructure) continue;
                // Friendly fountains only heal units friendly to Player 1 (never heal enemy wave attackers standing in them).
                const int32_t uOwner = registry_.get<UnitIdentityComp>(ue).owner;
                if (uOwner != 0 && alliance_.isEnemy(1, uOwner)) continue;
                auto& st = registry_.get<StatsComp>(ue);
                st.hp = std::min(static_cast<float>(st.maxHp.value()), st.hp + inter.effectValue * 0.5f);
                st.mana = std::min(static_cast<float>(st.maxMana.value()), st.mana + inter.effectValue * 0.35f);
            }
        } else if (inter.kind == InteractableKind::ShadowSightCrystal && pvpMatch_.active &&
                   pvpMatch_.phase == PvpMatchPhase::Active) {
            auto units = getUnitsInRange(inter.pos.x, inter.pos.y, inter.radius + 0.8f, -1);
            for (EntityHandle uh : units) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null) continue;
                const auto& uid = registry_.get<UnitIdentityComp>(ue);
                if (uid.dead || !uid.isHero) continue;
                if (interactPvpObjective(uh, inter.id)) break;
            }
        } else if (inter.kind == InteractableKind::SwitchTrap && inter.cooldownTicks <= 0) {
            auto units = getUnitsInRange(inter.pos.x, inter.pos.y, inter.radius, -1);
            for (EntityHandle uh : units) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null || registry_.get<UnitIdentityComp>(ue).isStructure) continue;
                inter.cooldownTicks = authoredCd > 0 ? authoredCd : 90;
                if (!inter.linkedId.empty()) {
                    damageInteractable(inter.linkedId, 99999.0f, uh);
                    showFloatingText("机关已触发!", inter.pos.x, inter.pos.y);
                } else if (inter.effectValue > 0.0f) {
                    dealDamageEx(kInvalidEntity, uh, inter.effectValue, DamageType::Magic, false, DamageSchool::Fire);
                    playSpellVfx("fire_storm", inter.pos.x, inter.pos.y, static_cast<int32_t>(DamageSchool::Fire), 2.0f);
                    showFloatingText("踩中火焰陷阱!", inter.pos.x, inter.pos.y);
                }
                break;
            }
        }
    }

    // 2. Creep Camps (initial full-pack spawn + respawn intervals, maxAlive, proximity trigger, patrol waypoints)
    for (auto& camp : creepCamps_) {
        camp.liveHandles.erase(std::remove_if(camp.liveHandles.begin(), camp.liveHandles.end(),
            [&](EntityHandle ch) { return !isUnitAlive(ch); }), camp.liveHandles.end());

        if (camp.triggerProximity > 0.0f && !camp.triggered) {
            auto near = getUnitsInRange(camp.pos.x, camp.pos.y, camp.triggerProximity, 1);
            if (!near.empty()) camp.triggered = true;
            else continue;
        }
        if (static_cast<int32_t>(camp.liveHandles.size()) < camp.maxAlive) {
            if (camp.respawnTimerTicks > 0) {
                --camp.respawnTimerTicks;
            } else {
                // On initial activation, spawn the full camp pack so wild areas are populated immediately;
                // subsequent deaths replenish 1 unit per respawnSec.
                const int32_t toSpawn = camp.initialSpawnDone
                    ? 1
                    : std::max(1, camp.maxAlive - static_cast<int32_t>(camp.liveHandles.size()));
                for (int32_t si = 0; si < toSpawn; ++si) {
                    const float scatter = camp.patrolRadius > 0.0f ? camp.patrolRadius : 1.8f;
                    float ox = rng_.nextRange(-scatter, scatter);
                    float oy = rng_.nextRange(-scatter, scatter);
                    EntityHandle ch = createUnit(resolveMonsterSpawnOwner(camp.owner), camp.protoId,
                                                 std::clamp(camp.pos.x + ox, 1.0f, terrain_.worldWidth() - 1.0f),
                                                 std::clamp(camp.pos.y + oy, 1.0f, terrain_.worldHeight() - 1.0f));
                    if (auto ce = resolveEntity(ch); ce != entt::null) {
                        auto& ai = registry_.get<MonsterAIComp>(ce);
                        ai.profile = AIProfile::GuardLeash;
                        ai.homePos = camp.pos;
                        ai.patrolWaypoints = camp.patrolWaypoints;
                        if (camp.level > 0) {
                            auto& uid = registry_.get<UnitIdentityComp>(ce);
                            uid.unitLevel = std::min(camp.level, maxMonsterLevelForRank(uid.unitRank));
                            applyCreepUpgradeToUnit(ce);
                        }
                        camp.liveHandles.push_back(ch);
                    }
                }
                if (camp.initialSpawnDone) {
                    playSpellVfx("summon_portal", camp.pos.x, camp.pos.y, static_cast<int32_t>(DamageSchool::Shadow), 2.2f);
                }
                camp.initialSpawnDone = true;
                camp.respawnTimerTicks = std::max(30, static_cast<int32_t>(camp.respawnSec * kFixedTickHz));
            }
        }
    }

    // 3. Instance-level Unit Respawn Queue (preserves facing, overrides, patrol waypoints & GuardLeash homePos)
    for (auto it = pendingUnitRespawns_.begin(); it != pendingUnitRespawns_.end();) {
        if (--it->remainingTicks <= 0) {
            const auto& up = it->placement;
            EntityHandle rh = createUnit(resolveMonsterSpawnOwner(up.owner), up.protoId, up.x, up.y);
            if (auto re = resolveEntity(rh); re != entt::null) {
                registry_.get<TransformComp>(re).facing = up.facing;
                applyUnitPlacementOverrides(rh, up);
                if (!up.instanceTag.empty()) {
                    registry_.get<UnitIdentityComp>(re).instanceTag = up.instanceTag;
                }
                auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(re);
                meta.overrideLootTable = up.overrideLootTable;
                meta.lootChanceMult = up.lootChanceMult;
                meta.respawnSec = up.respawnSec;
                meta.spawnPos = {up.x, up.y};
                meta.spawnFacing = up.facing;
                meta.startLevel = up.startLevel;
                meta.patrolWaypoints = up.patrolWaypoints;
                meta.dialogueId = up.dialogueId;
                meta.questGiverId = up.questGiverId;
                if (registry_.all_of<MonsterAIComp>(re)) {
                    auto& ai = registry_.get<MonsterAIComp>(re);
                    ai.homePos = {up.x, up.y};
                    if (!up.patrolWaypoints.empty()) {
                        ai.profile = AIProfile::GuardLeash;
                        ai.patrolWaypoints = up.patrolWaypoints;
                    } else if ((up.owner == 2 || up.owner == 7) && ai.profile == AIProfile::LaneAttacker) {
                        ai.profile = AIProfile::GuardLeash;
                    }
                }
                playSpellVfx("summon_portal", up.x, up.y, static_cast<int32_t>(DamageSchool::Shadow), 2.0f);
            }
            it = pendingUnitRespawns_.erase(it);
        } else {
            ++it;
        }
    }
}

void SimWorld::setTimeOfDay(float hour) {
    clock_.timeOfDay = std::fmod(hour, 24.0f);
    if (clock_.timeOfDay < 0.0f) clock_.timeOfDay += 24.0f;
}

void SimWorld::setWeather(std::string_view weather) {
    if (weather == "rain") clock_.weather = WeatherType::Rain;
    else if (weather == "snow") clock_.weather = WeatherType::Snow;
    else if (weather == "fog") clock_.weather = WeatherType::Fog;
    else clock_.weather = WeatherType::Clear;
}

void SimWorld::updateWorldClockAndBgm() {
    if (!clock_.paused && clock_.dayLengthSec > 1.0f) {
        clock_.timeOfDay += (24.0f / clock_.dayLengthSec) * kFixedDt;
        if (clock_.timeOfDay >= 24.0f) clock_.timeOfDay -= 24.0f;
    }
    bool nowNight = clock_.isNight();
    if (nowNight != prevWasNight_) {
        prevWasNight_ = nowNight;
        EventContext ctx;
        ctx.eventName = "OnDayNightChanged";
        ctx.eventText = nowNight ? "night" : "day";
        deferredEvents_.push_back({"OnDayNightChanged", "", ctx});
        showFloatingText(nowNight ? "夜幕降临 (视野缩减)" : "黎明破晓 (视野恢复)", 24.0f, 16.0f);
    }

    // Update active region (weather/ambient) and BGM Zone from Player 1's primary hero.
    if ((!bgmZones_.empty() || !terrain_.regions().empty()) && tick_ % 30 == 0) {
        bool foundHero = false;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner >= 1 && id.owner <= 6) {
                foundHero = true;
                const auto& pos = registry_.get<TransformComp>(e).pos;
                const RegionDef* activeRegion = nullptr;
                for (const auto& r : terrain_.regions()) {
                    if (r.bounds.contains(pos)) { activeRegion = &r; break; }
                }
                if (activeRegion) {
                    if (activeRegionId_ != activeRegion->id) {
                        activeRegionId_ = activeRegion->id;
                    }
                    activeAmbientTrack_ = activeRegion->ambientSound;
                    activeRegionReverb_ = activeRegion->reverb;
                    // Volumetric reverb: derive a room-volume gain from the region bounds,
                    // then scale explicit wet/decay overrides. Small rooms are drier/snappier,
                    // large halls get a stronger and longer tail. -1 keeps the preset default.
                    const float volumeGain = ReverbVolumeGain(activeRegion->bounds);
                    const float volumeDecay = 0.70f + 0.30f * volumeGain;
                    activeRegionReverbWet_ = std::clamp(
                        activeRegion->reverbWet >= 0.0f ? activeRegion->reverbWet * volumeGain : volumeGain, 0.0f, 2.0f);
                    activeRegionReverbDecay_ = std::clamp(
                        activeRegion->reverbDecay >= 0.0f ? activeRegion->reverbDecay * volumeDecay : volumeDecay, 0.1f, 1.8f);
                    regionWeatherOverride_ = (activeRegion->weather >= 0) ? activeRegion->weather : -1;
                } else {
                    activeRegionId_.clear();
                    activeAmbientTrack_.clear();
                    activeRegionReverb_ = 0;
                    activeRegionReverbWet_ = -1.0f;
                    activeRegionReverbDecay_ = -1.0f;
                    regionWeatherOverride_ = -1;
                }

                const BgmZoneDef* best = nullptr;
                for (const auto& bz : bgmZones_) {
                    if (const auto* r = terrain_.findRegion(bz.regionId); r && r->bounds.contains(pos)) {
                        if (!best || bz.priority > best->priority) best = &bz;
                    }
                }
                if (best) {
                    if (best->playlist.empty()) {
                        bgmPlaylistZoneId_ = best->regionId;
                        bgmPlaylistIndex_ = 0;
                        bgmPlaylistElapsedSec_ = 0.0f;
                        activeBgmTrack_ = (clock_.isNight() && !best->nightTrack.empty())
                                              ? best->nightTrack
                                              : best->bgmTrack;
                    } else {
                        if (bgmPlaylistZoneId_ != best->regionId) {
                            bgmPlaylistZoneId_ = best->regionId;
                            bgmPlaylistIndex_ = 0;
                            bgmPlaylistElapsedSec_ = 0.0f;
                        }
                        // This block runs once per second (tick_ % 30), so elapsed is in seconds.
                        bgmPlaylistElapsedSec_ += 1.0f;
                        const float perTrack = std::max(15.0f, best->trackSeconds);
                        while (bgmPlaylistElapsedSec_ >= perTrack) {
                            bgmPlaylistElapsedSec_ -= perTrack;
                            bgmPlaylistIndex_ = (bgmPlaylistIndex_ + 1) % static_cast<int32_t>(best->playlist.size());
                        }
                        const int32_t idx = std::clamp(bgmPlaylistIndex_, 0, static_cast<int32_t>(best->playlist.size()) - 1);
                        activeBgmTrack_ = best->playlist[static_cast<std::size_t>(idx)];
                    }
                }
                break;
            }
        }
        if (!foundHero) {
            activeRegionId_.clear();
            activeAmbientTrack_.clear();
            activeRegionReverb_ = 0;
            activeRegionReverbWet_ = -1.0f;
            activeRegionReverbDecay_ = -1.0f;
            regionWeatherOverride_ = -1;
        }
    }
}

// ---- NPC Dialogue Tree & Quest Giver ----
bool SimWorld::openDialogue(EntityHandle hero, std::string_view dialogueId, EntityHandle npc) {
    for (const auto& d : dialogues_) {
        if (d.id == dialogueId) {
            activeDialogue_.open = true;
            activeDialogue_.hero = hero;
            activeDialogue_.npc = npc;
            activeDialogue_.dialogueId = d.id;
            activeDialogue_.currentNodeId = d.startNodeId;
            if (hero.valid()) {
                const int32_t owner = getUnitOwner(hero);
                if (owner >= 1 && owner <= 6) {
                    advanceQuestObjectives(QuestObjectiveType::TalkTo, d.id, 1, owner, hero);
                }
            }
            return true;
        }
    }
    return false;
}

const DialogueNodeDef* SimWorld::currentDialogueNode() const {
    if (!activeDialogue_.open) return nullptr;
    for (const auto& d : dialogues_) {
        if (d.id != activeDialogue_.dialogueId) continue;
        for (const auto& n : d.nodes) {
            if (n.id == activeDialogue_.currentNodeId) return &n;
        }
    }
    return nullptr;
}

bool SimWorld::isDialogueChoiceAvailable(const DialogueChoiceDef& ch, EntityHandle hero) const {
    if (ch.reqHeroLevel > 0 && getHeroLevel(hero) < ch.reqHeroLevel) return false;
    if (!ch.reqItemId.empty() && !hasItem(hero, ch.reqItemId)) return false;
    if (!ch.reqQuestId.empty()) {
        const QuestDef* found = nullptr;
        for (const auto& q : quests_) if (q.id == ch.reqQuestId) { found = &q; break; }
        if (!found) return false;
        if (ch.reqQuestCompleted && !found->completed) return false;
    }
    // 接取任务：已失败/已完成（非重复任务）/已接取/等级不足/前置未完成时不可接取。
    if (!ch.grantQuestId.empty()) {
        const QuestDef* gq = nullptr;
        for (const auto& q : quests_) if (q.id == ch.grantQuestId) { gq = &q; break; }
        if (!gq || gq->failed) return false;
        if (gq->completed && !gq->repeatable) return false;
        if (gq->discovered && !gq->completed && !gq->repeatable) return false;
        if (gq->reqLevel > 0 && getHeroLevel(hero) < gq->reqLevel) return false;
        if (!gq->prereqQuestId.empty()) {
            bool prereqDone = false;
            for (const auto& pq : quests_) if (pq.id == gq->prereqQuestId && pq.completed) { prereqDone = true; break; }
            if (!prereqDone) return false;
        }
    }
    // 交付任务：需已接取且未结束，目标全部完成才可交付。
    if (!ch.completeQuestId.empty()) {
        const QuestDef* cq = nullptr;
        for (const auto& q : quests_) if (q.id == ch.completeQuestId) { cq = &q; break; }
        if (!cq || !cq->discovered || cq->completed || cq->failed) return false;
        if (!cq->objectives.empty() && !cq->allObjectivesCompleted()) return false;
    }
    if (isDialogueChoiceClaimed(ch)) return false;
    return true;
}

bool SimWorld::selectDialogueChoice(int32_t choiceIdx) {
    const auto* node = currentDialogueNode();
    if (!node || choiceIdx < 0 || choiceIdx >= static_cast<int32_t>(node->choices.size())) return false;
    const auto& ch = node->choices[static_cast<std::size_t>(choiceIdx)];
    if (!isDialogueChoiceAvailable(ch, activeDialogue_.hero)) return false;

    const EntityHandle hero = activeDialogue_.hero;
    const int32_t goldOwner = hero.valid() ? getUnitOwner(hero) : 1;
    const std::string choiceKey = activeDialogue_.dialogueId + "|" + activeDialogue_.currentNodeId + "|" +
                                  std::to_string(choiceIdx);

    if (!ch.grantQuestId.empty()) acceptQuest(ch.grantQuestId, hero);
    if (!ch.completeQuestId.empty()) completeQuestInternal(ch.completeQuestId, goldOwner, hero);
    if (!ch.giveItemId.empty() && hero.valid()) {
        if (!giveItem(hero, ch.giveItemId)) {
            float hx = 24.0f, hy = 16.0f;
            if (auto he = resolveEntity(hero); he != entt::null) {
                const auto p = registry_.get<TransformComp>(he).pos;
                hx = p.x;
                hy = p.y;
            }
            spawnGroundItem(ch.giveItemId, hx, hy);
        }
    }
    if (ch.rewardGold > 0) addGold(goldOwner, ch.rewardGold);
    if (ch.once && (ch.rewardGold > 0 || !ch.giveItemId.empty())) usedDialogueChoices_.insert(choiceKey);

    EventContext ctx;
    ctx.eventName = "OnDialogueChoice";
    ctx.triggeringUnit = hero;
    ctx.targetUnit = activeDialogue_.npc;
    ctx.eventText = ch.luaEventTag.empty() ? ch.text : ch.luaEventTag;
    deferredEvents_.push_back({"OnDialogueChoice", "", ctx});

    if (ch.nextNodeId.empty()) {
        activeDialogue_.open = false;
    } else {
        activeDialogue_.currentNodeId = ch.nextNodeId;
    }
    return true;
}

// ---- Player Chat Commands (-hg, -day, -night + OnPlayerChat Lua event!) & Custom UI Button Callback ----
void SimWorld::submitPlayerChat(int32_t player, std::string_view message) {
    if (message.empty()) return;
    // Single-player debug cheat commands (hard-blocked in multiplayer / replay / when map disables cheats).
    if (tryExecuteCheatCommand(player, message)) {
        return;
    }
    // Built-in Warcraft RPG classic commands: -hg (Home/Recall), -day, -night
    if (message == "-hg") {
        const Vec2 homePos = teleportPlayerHeroesHome(player);
        showFloatingText("回城 (-hg)!", homePos.x, homePos.y);
    } else if (message == "-hs") {
        useHearthstone(player);
    } else if (message == "-eat" || message == "-drink") {
        const bool wantFood = (message == "-eat");
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner == player) {
                if (wantFood) useFood(h); else useDrink(h);
                break;
            }
        }
    } else if (message == "-day") {
        setTimeOfDay(10.0f);
    } else if (message == "-night") {
        setTimeOfDay(21.0f);
    } else if (message == "-duel" || message == "/duel" ||
               message.starts_with("-duel ") || message.starts_with("/duel ")) {
        auto findHeroForPlayer = [&](int32_t pid) -> EntityHandle {
            EntityHandle mh = getMainHero(pid);
            if (mh.valid() && isUnitAlive(mh)) return mh;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (!id.dead && id.isHero && id.owner == pid) return h;
            }
            return kInvalidEntity;
        };
        EntityHandle challenger = findHeroForPlayer(player);
        if (challenger.valid()) {
            EntityHandle target = kInvalidEntity;
            const std::size_t sp = message.find(' ');
            if (sp != std::string_view::npos) {
                std::string arg(message.substr(sp + 1));
                while (!arg.empty() && (arg.front() == ' ' || arg.front() == '\t')) arg.erase(arg.begin());
                if (!arg.empty()) {
                    try {
                        const int32_t targetPid = std::stoi(arg);
                        if (targetPid != player && isParticipantOwner(targetPid)) {
                            target = findHeroForPlayer(targetPid);
                        }
                    } catch (...) {
                    }
                }
            }
            if (!target.valid()) {
                // Auto-pick the nearest eligible other-player hero within duel request range.
                float cx = 0.0f, cy = 0.0f;
                if (getUnitPos(challenger, cx, cy)) {
                    float bestD2 = pvpBalance_.duelMaxRequestDist * pvpBalance_.duelMaxRequestDist;
                    for (EntityHandle h : liveHandlesSnapshot()) {
                        if (h == challenger) continue;
                        entt::entity e = resolveEntity(h);
                        if (e == entt::null) continue;
                        const auto& id = registry_.get<UnitIdentityComp>(e);
                        if (id.dead || !id.isHero || id.owner == player || !isParticipantOwner(id.owner)) continue;
                        const Vec2 tp = registry_.get<TransformComp>(e).pos;
                        const float d2 = Vec2::distanceSq({cx, cy}, tp);
                        if (d2 <= bestD2) {
                            bestD2 = d2;
                            target = h;
                        }
                    }
                }
            }
            if (target.valid()) {
                requestDuel(challenger, target);
            } else {
                float cx = 0.0f, cy = 0.0f;
                if (getUnitPos(challenger, cx, cy)) {
                    showFloatingText("附近没有可决斗的玩家英雄", cx, cy);
                }
            }
        }
    } else if (message == "-accept" || message == "/accept") {
        respondDuel(player, true);
    } else if (message == "-decline" || message == "/decline") {
        respondDuel(player, false);
    } else if (message == "-forfeit" || message == "/forfeit" || message == "-yield" || message == "/yield") {
        forfeitDuel(player);
    } else if (message == "-trinket" || message == "/trinket") {
        EntityHandle hero = getMainHero(player);
        if (!hero.valid() || !isUnitAlive(hero)) {
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (!id.dead && id.isHero && id.owner == player) { hero = h; break; }
            }
        }
        if (hero.valid()) castPvpTrinket(hero);
    } else if (message == "-arena" || message == "/arena" ||
               message.starts_with("-arena ") || message.starts_with("/arena ")) {
        PvpMode mode = PvpMode::Arena1v1;
        PvpArenaMap map = PvpArenaMap::FourPillars;
        bool norm = pvpBalance_.normalizeGearInArena;
        if (message.find("2") != std::string_view::npos) mode = PvpMode::Arena2v2;
        else if (message.find("3") != std::string_view::npos) mode = PvpMode::Arena3v3;
        if (message.find("bridge") != std::string_view::npos) map = PvpArenaMap::TwinBridges;
        else if (message.find("altar") != std::string_view::npos) map = PvpArenaMap::CentralAltar;
        if (message.find("free") != std::string_view::npos) norm = false;
        enterPvpArena(mode, map, norm, 20261229ULL + tick_);
    } else if (message == "-ready" || message == "/ready") {
        readyPvpMatch(player);
    } else if (message == "-leavearena" || message == "/leavearena") {
        leavePvpMatch();
    }

    EventContext ctx;
    ctx.eventName = "OnPlayerChat";
    ctx.triggeringPlayer = player;
    ctx.eventText = std::string(message);
    deferredEvents_.push_back({"OnPlayerChat", "", ctx});
}

bool SimWorld::triggerUiButton(int32_t player, std::string_view widgetId) {
    for (const auto& w : customUiWidgets_) {
        if (w.id != widgetId || !w.visible) continue;
        std::string tag = w.eventTag;
        if (!w.luaCallback.empty()) {
            const auto& cb = w.luaCallback;
            const bool isCode = cb.find_first_of("(=;\n ") != std::string::npos ||
                                cb.rfind("Engine.", 0) == 0;
            if (!isCode) {
                if (tag.empty()) tag = cb; // Pure label: treat as event tag, never execute as Lua.
            } else {
                std::string err;
                vm_.executeScript(cb, "ui_btn_" + w.id, &err);
                if (!err.empty()) {
                    Logger::Instance().error("UI", "按钮 {} 回调 Lua 执行失败: {}", w.id, err);
                }
            }
        }
        EventContext ctx;
        ctx.eventName = "OnUiButtonClick";
        ctx.triggeringPlayer = player;
        ctx.eventText = w.id;
        ctx.uiEventTag = tag;
        deferredEvents_.push_back({"OnUiButtonClick", "", ctx});
        return true;
    }
    return false;
}

// ---- RPG Character & World Progress Save / Load (.wsave JSON) ----
std::string SimWorld::saveRpgStateJson(int32_t player) const {
    json root;
    root["format"] = "wsave_v1";
    root["player"] = player;
    root["gold"] = getGold(player);
    root["lumber"] = getLumber(player);
    root["score"] = getScore(player);
    root["keystone_level"] = getKeystoneLevel(player); // 大秘境钥石闭环：随角色存档持久化
    root["time_of_day"] = clock_.timeOfDay;
    root["weather"] = static_cast<int>(clock_.weather);

    // Upgrades
    json upgs = json::object();
    if (player >= 0 && player < 8) {
        for (const auto& [uid, lv] : playerUpgrades_[static_cast<std::size_t>(player)]) upgs[uid] = lv;
    }
    root["upgrades"] = std::move(upgs);

    // Quests
    json qs = json::array();
    for (const auto& q : quests_) {
        json obs = json::array();
        for (const auto& o : q.objectives) obs.push_back({{"current", o.current}, {"completed", o.completed}});
        qs.push_back({{"id", q.id}, {"discovered", q.discovered}, {"completed", q.completed}, {"failed", q.failed}, {"objectives", std::move(obs)}});
    }
    root["quests"] = std::move(qs);
    root["tracked_quest"] = trackedQuestId_;
    json usedChoices = json::array();
    for (const auto& key : usedDialogueChoices_) usedChoices.push_back(key);
    root["used_dialogue_choices"] = std::move(usedChoices);

    auto serializeHero = [&](entt::entity e) -> json {
        const auto& id = registry_.get<UnitIdentityComp>(e);
        const auto& tf = registry_.get<TransformComp>(e);
        const auto& st = registry_.get<StatsComp>(e);
        const auto& prog = registry_.get<HeroProgressComp>(e);
        const auto* proto = bakedDb_.getUnit(id.protoIndex);

        json hero;
        hero["proto_id"] = proto ? proto->idStr : "unit.base.hero";
        hero["hero_class"] = HeroClassKey(id.heroClass);
        hero["is_companion"] = id.isCompanion;
        hero["companion_stance"] = static_cast<int>(id.companionStance);
        hero["x"] = tf.pos.x;
        hero["y"] = tf.pos.y;
        hero["hp"] = st.hp;
        hero["mana"] = st.mana;
        hero["soul_shards"] = st.soulShards;
        hero["level"] = prog.level;
        hero["exp"] = prog.exp;
        hero["skill_points"] = prog.skillPoints;
        hero["talent_points"] = prog.talentPoints;

        json invArr = json::array();
        json invRuneArr = json::array();
        json invBoundArr = json::array();
        if (const auto* inv = registry_.try_get<InventoryComp>(e)) {
            hero["bag_level"] = inv->bagLevel;
            for (std::size_t si = 0; si < inv->slots.size(); ++si) {
                const auto& sl = inv->slots[si];
                invArr.push_back(sl ? sl->itemId : "");
                if (!sl.has_value()) continue;
                if (sl->bound) invBoundArr.push_back(static_cast<int>(si));
                bool anyRune = false;
                for (const auto& r : sl->runes) { if (!r.empty()) { anyRune = true; break; } }
                if (anyRune) {
                    json runeArr = json::array();
                    for (std::size_t ri = 0; ri < kRuneSocketCap; ++ri) {
                        runeArr.push_back(ri < sl->runes.size() ? sl->runes[ri] : std::string());
                    }
                    invRuneArr.push_back({{"slot", static_cast<int>(si)}, {"runes", std::move(runeArr)}});
                }
            }
        }
        hero["inventory"] = std::move(invArr);
        if (!invRuneArr.empty()) hero["inventory_runes"] = std::move(invRuneArr);
        if (!invBoundArr.empty()) hero["inventory_bound"] = std::move(invBoundArr);
        if (const auto* inv = registry_.try_get<InventoryComp>(e)) {
            json metaArr = json::array();
            for (std::size_t si = 0; si < inv->slots.size(); ++si) {
                const auto& sl = inv->slots[si];
                if (!sl.has_value()) continue;
                metaArr.push_back({{"slot", static_cast<int>(si)}, {"stack", sl->stackCount}, {"charges", sl->charges},
                                   {"durability", sl->durability}, {"bound", sl->bound}});
                if (sl->extraRuneSockets > 0) metaArr.back()["extra_sockets"] = sl->extraRuneSockets;
                if (!sl->affixes.empty()) metaArr.back()["affixes"] = ItemAffixesToJson(sl->affixes);
                if (sl->weaponDmgScale != 1.0f) metaArr.back()["weapon_scale"] = sl->weaponDmgScale;
            }
            hero["inventory_meta"] = std::move(metaArr);
        }

        json abLvls = json::object();
        json abCd = json::object();
        if (const auto* book = registry_.try_get<AbilityBookComp>(e)) {
            for (const auto& sl : book->slots) {
                abLvls[sl.abilityId] = sl.level;
                if (sl.cooldownTicks > 0) abCd[sl.abilityId] = sl.cooldownTicks;
            }
        }
        hero["ability_levels"] = std::move(abLvls);
        hero["ability_cooldowns"] = std::move(abCd);

        json eqArr = json::array();
        if (const auto* eq = registry_.try_get<EquipmentComp>(e)) {
            for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
                const auto& es = eq->slots[static_cast<std::size_t>(i)];
                eqArr.push_back({{"slot", static_cast<int>(i)}, {"item_id", es ? es->item.itemId : ""}, {"enchant_id", es ? es->enchantId : ""}});
                eqArr.back()["durability"] = es ? es->item.durability : -1;
                eqArr.back()["bound"] = es ? es->item.bound : false;
                json runeArr = json::array();
                for (std::size_t ri = 0; ri < kRuneSocketCap; ++ri) {
                    runeArr.push_back((es && ri < es->item.runes.size()) ? es->item.runes[ri] : std::string());
                }
                eqArr.back()["runes"] = std::move(runeArr);
                if (es && es->item.extraRuneSockets > 0) eqArr.back()["extra_sockets"] = es->item.extraRuneSockets;
                if (es && !es->item.affixes.empty()) eqArr.back()["affixes"] = ItemAffixesToJson(es->item.affixes);
                if (es && es->item.weaponDmgScale != 1.0f) eqArr.back()["weapon_scale"] = es->item.weaponDmgScale;
            }
        }
        hero["equipment"] = std::move(eqArr);

        json tals = json::object();
        if (const auto* tree = registry_.try_get<TalentTreeComp>(e)) {
            for (const auto& [tid, rk] : tree->ranks) tals[tid] = rk;
        }
        hero["talents"] = std::move(tals);
        // v37: glyphs (known list + inscribed slots)
        if (const auto* gc = registry_.try_get<GlyphComp>(e)) {
            json gObj = json::object();
            json majorArr = json::array();
            json minorArr = json::array();
            for (const auto& g : gc->majorSlots) majorArr.push_back(g);
            for (const auto& g : gc->minorSlots) minorArr.push_back(g);
            gObj["major"] = std::move(majorArr);
            gObj["minor"] = std::move(minorArr);
            json knownArr = json::array();
            for (const auto& k : gc->knownGlyphs) knownArr.push_back(k);
            gObj["known"] = std::move(knownArr);
            hero["glyphs"] = std::move(gObj);
        }
        // v39: weapon skills
        if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
            json wsObj = json::object();
            for (std::size_t wi = 1; wi < WeaponSkillComp::kTypeCount; ++wi) {
                if (ws->skill[wi] > 0) {
                    wsObj[WeaponTypeKey(static_cast<WeaponType>(wi))] = ws->skill[wi];
                }
            }
            hero["weapon_skills"] = std::move(wsObj);
        }
        return hero;
    };

    // Primary Player Hero + Companion Party full state
    EntityHandle mainH = getMainHero(player);
    if (auto me = resolveEntity(mainH); me != entt::null) {
        root["hero"] = serializeHero(me);
    }
    json compArr = json::array();
    for (EntityHandle h : getPartyHeroes(player)) {
        if (h == mainH) continue;
        if (auto ce = resolveEntity(h); ce != entt::null) {
            compArr.push_back(serializeHero(ce));
        }
    }
    if (!compArr.empty()) {
        root["companions"] = std::move(compArr);
    }
    json cvars = json::object();
    for (const auto& [key, value] : campaignVariables_) cvars[key] = value;
    root["campaign_variables"] = std::move(cvars);
    // v37: reputation (per player), unlocked mounts + selected mount (per player)
    json rep = json::object();
    if (player >= 0 && player < 8) {
        for (const auto& [fid, val] : playerReputation_[static_cast<std::size_t>(player)]) rep[fid] = val;
    }
    root["reputation"] = std::move(rep);
    json mountObj = json::object();
    if (player >= 0 && player < 8) {
        mountObj["selected"] = selectedMountByPlayer_[static_cast<std::size_t>(player)];
        json unlockedArr = json::array();
        for (const auto& mid : playerMounts_[static_cast<std::size_t>(player)]) unlockedArr.push_back(mid);
        mountObj["unlocked"] = std::move(unlockedArr);
    }
    root["mounts"] = std::move(mountObj);
    // v50: persistent PvP honor, rating, wins & claimed T4/T5 milestones
    if (player >= 0 && player < 8) {
        const auto& pp = pvpProfiles_[static_cast<std::size_t>(player)];
        json pvpObj = json::object();
        pvpObj["honor_points"] = pp.honorPoints;
        pvpObj["arena_rating"] = pp.arenaRating;
        pvpObj["peak_arena_rating"] = pp.peakArenaRating;
        pvpObj["arena_wins"] = pp.arenaWins;
        pvpObj["arena_matches"] = pp.arenaMatches;
        pvpObj["duel_wins"] = pp.duelWins;
        pvpObj["claimed_milestones"] = pp.claimedMilestones;
        pvpObj["pending_reward_items"] = pvpPendingRewardItems_[static_cast<std::size_t>(player)];
        root["pvp_profile"] = std::move(pvpObj);
    }
    return root.dump(2);
}

bool SimWorld::loadRpgStateJson(std::string_view jsonText, int32_t player, std::string* outError, bool includeItems) {
    try {
        auto root = json::parse(jsonText);
        // Validate save structure BEFORE mutating any world state so corrupt saves fail cleanly.
        auto validateHeroJson = [](const json& hj, std::string* err) -> bool {
            if (!hj.is_object()) { if (err) *err = "英雄存档块格式错误"; return false; }
            for (const char* k : {"x", "y", "hp", "mana", "soul_shards", "level", "exp", "skill_points", "talent_points", "bag_level", "companion_stance"}) {
                if (hj.contains(k) && !hj[k].is_number()) { if (err) *err = std::string("英雄字段类型错误: ") + k; return false; }
            }
            for (const char* k : {"equipment", "inventory", "inventory_bound", "inventory_runes", "inventory_meta"}) {
                if (hj.contains(k) && !hj[k].is_array()) { if (err) *err = std::string("英雄数组字段格式错误: ") + k; return false; }
            }
            for (const char* k : {"ability_levels", "ability_cooldowns", "talents", "glyphs", "weapon_skills"}) {
                if (hj.contains(k) && !hj[k].is_object()) { if (err) *err = std::string("英雄对象字段格式错误: ") + k; return false; }
            }
            if (hj.contains("equipment")) {
                for (const auto& ej : hj["equipment"]) {
                    if (!ej.is_object()) { if (err) *err = "装备槽条目格式错误"; return false; }
                }
            }
            return true;
        };
        if (!root.is_object()) {
            if (outError) *outError = "存档根节点不是对象";
            return false;
        }
        if (root.contains("hero") && !root["hero"].is_null() && !validateHeroJson(root["hero"], outError)) return false;
        if (root.contains("companions") && !root["companions"].is_null()) {
            if (!root["companions"].is_array()) { if (outError) *outError = "随从存档列表格式错误"; return false; }
            for (const auto& cj : root["companions"]) {
                if (!validateHeroJson(cj, outError)) return false;
            }
        }
        struct QuestLoadGuard {
            bool& flag;
            bool prev;
            explicit QuestLoadGuard(bool& f) : flag(f), prev(f) { flag = true; }
            ~QuestLoadGuard() { flag = prev; }
        } questLoadGuard(suppressQuestProgress_);
        if (player >= 0 && player < 8) {
            playerGold_[static_cast<std::size_t>(player)] = root.value("gold", 1200);
            playerLumber_[static_cast<std::size_t>(player)] = root.value("lumber", 200);
            playerScores_[static_cast<std::size_t>(player)] = root.value("score", 0);
            setKeystoneLevel(player, root.value("keystone_level", kMinKeystoneLevel));
        }
        setTimeOfDay(root.value("time_of_day", 10.0f));
        clock_.weather = static_cast<WeatherType>(root.value("weather", 0));

        if (root.contains("upgrades") && root["upgrades"].is_object() && player >= 0 && player < 8) {
            playerUpgrades_[static_cast<std::size_t>(player)].clear();
            for (auto& [k, v] : root["upgrades"].items()) {
                playerUpgrades_[static_cast<std::size_t>(player)][k] = v.get<int32_t>();
            }
        }
        if (root.contains("quests") && root["quests"].is_array()) {
            for (const auto& qj : root["quests"]) {
                std::string qid = qj.value("id", "");
                for (auto& q : quests_) {
                    if (q.id != qid) continue;
                    q.discovered = qj.value("discovered", true);
                    q.completed = qj.value("completed", false);
                    q.failed = qj.value("failed", false);
                    if (qj.contains("objectives")) {
                        for (std::size_t i = 0; i < qj["objectives"].size() && i < q.objectives.size(); ++i) {
                            q.objectives[i].current = qj["objectives"][i].value("current", 0);
                            q.objectives[i].completed = qj["objectives"][i].value("completed", false);
                        }
                    }
                }
            }
        }
        usedDialogueChoices_.clear();
        if (root.contains("used_dialogue_choices") && root["used_dialogue_choices"].is_array()) {
            for (const auto& k : root["used_dialogue_choices"]) usedDialogueChoices_.insert(k.get<std::string>());
        }
        if (root.contains("tracked_quest")) trackedQuestId_ = root.value("tracked_quest", "");
        refreshTrackedQuest();
        if (root.contains("campaign_variables") && root["campaign_variables"].is_object()) {
            campaignVariables_.clear();
            for (const auto& [k, v] : root["campaign_variables"].items()) {
                if (v.is_string()) campaignVariables_[k] = v.get<std::string>();
            }
        }
        // v37: reputation & mount collection restore (optional keys -> old saves stay compatible)
        if (root.contains("reputation") && root["reputation"].is_object() && player >= 0 && player < 8) {
            auto& mp = playerReputation_[static_cast<std::size_t>(player)];
            mp.clear();
            for (auto& [k, v] : root["reputation"].items()) mp[k] = ob::ClampReputation(v.get<int32_t>());
        }
        if (root.contains("mounts") && root["mounts"].is_object() && player >= 0 && player < 8) {
            auto& uvec = playerMounts_[static_cast<std::size_t>(player)];
            uvec.clear();
            selectedMountByPlayer_[static_cast<std::size_t>(player)] = root["mounts"].value("selected", "");
            if (root["mounts"].contains("unlocked") && root["mounts"]["unlocked"].is_array()) {
                for (const auto& mj : root["mounts"]["unlocked"]) {
                    const std::string mid = mj.get<std::string>();
                    if (!mid.empty() && bakedDb_.getMountById(ProtoId(mid)) &&
                        std::find(uvec.begin(), uvec.end(), mid) == uvec.end()) {
                        uvec.push_back(mid);
                    }
                }
            }
        }
        // v50: PvP honor, rating & milestones restore (optional key -> old saves stay compatible)
        if (root.contains("pvp_profile") && root["pvp_profile"].is_object() && player >= 0 && player < 8) {
            const auto& pj = root["pvp_profile"];
            auto& pp = pvpProfiles_[static_cast<std::size_t>(player)];
            pp.honorPoints = std::max(0, pj.value("honor_points", 0));
            pp.arenaRating = std::max(0, pj.value("arena_rating", 1500));
            pp.peakArenaRating = std::max(pp.arenaRating, pj.value("peak_arena_rating", pp.arenaRating));
            pp.arenaWins = std::max(0, pj.value("arena_wins", 0));
            pp.arenaMatches = std::max(pp.arenaWins, pj.value("arena_matches", pp.arenaWins));
            pp.duelWins = std::max(0, pj.value("duel_wins", 0));
            pp.claimedMilestones.clear();
            if (pj.contains("claimed_milestones") && pj["claimed_milestones"].is_array()) {
                for (const auto& mj : pj["claimed_milestones"]) {
                    if (mj.is_string()) {
                        const std::string mid = mj.get<std::string>();
                        if (!mid.empty() && std::find(pp.claimedMilestones.begin(), pp.claimedMilestones.end(), mid) == pp.claimedMilestones.end()) {
                            pp.claimedMilestones.push_back(mid);
                        }
                    }
                }
                std::sort(pp.claimedMilestones.begin(), pp.claimedMilestones.end());
            }
            auto& pend = pvpPendingRewardItems_[static_cast<std::size_t>(player)];
            pend.clear();
            if (pj.contains("pending_reward_items") && pj["pending_reward_items"].is_array()) {
                for (const auto& rj : pj["pending_reward_items"]) {
                    if (rj.is_string() && !rj.get<std::string>().empty()) {
                        pend.push_back(rj.get<std::string>());
                    }
                }
            }
        }

        auto restoreHeroBlock = [&](const json& hj, bool asCompanion) -> EntityHandle {
            std::string hClass = hj.value("hero_class", "");
            std::string hProto = hj.value("proto_id", "unit.base.hero");
            float hx = hj.value("x", 24.0f), hy = hj.value("y", 16.0f);
            EntityHandle nh = !hClass.empty() ? spawnHeroClass(player, hClass, hx, hy) : createUnit(player, hProto, hx, hy);
            if (auto ne = resolveEntity(nh); ne != entt::null) {
                auto& nid = registry_.get<UnitIdentityComp>(ne);
                nid.isCompanion = asCompanion;
                nid.companionStance = static_cast<CompanionStance>(std::clamp(hj.value("companion_stance", 0), 0, 2));

                int32_t targetLv = std::clamp(hj.value("level", 1), 1, rules_.heroMaxLevel);
                while (getHeroLevel(nh) < targetLv) {
                    const auto& hpComp = registry_.get<HeroProgressComp>(ne);
                    addHeroExpRaw(nh, std::max(1, hpComp.expToNext - hpComp.exp), rules_.heroMaxLevel);
                }
                auto& prog = registry_.get<HeroProgressComp>(ne);
                prog.exp = hj.value("exp", 0);
                prog.skillPoints = hj.value("skill_points", 1);
                prog.talentPoints = hj.value("talent_points", prog.talentPoints);

                // Clear default starter gear & restore exact saved equipment + enchants. When the
                // campaign does not carry items, leave the fresh hero's starter loadout untouched.
                if (includeItems) {
                    if (auto* inv = registry_.try_get<InventoryComp>(ne)) {
                        int32_t savedBagLv = std::clamp(hj.value("bag_level", 1), 1, InventoryComp::kMaxBagLevel);
                        inv->bagLevel = savedBagLv;
                        // Empty bag first so unequipSlot can never fail on a full bag and leave starter gear behind.
                        inv->slots.assign(static_cast<std::size_t>(savedBagLv) * InventoryComp::kSlotsPerBagLevel, std::nullopt);
                    }
                    for (int i = 0; i < static_cast<int>(EquipmentComp::kSlotCount); ++i) unequipSlot(nh, i);
                    if (auto* inv = registry_.try_get<InventoryComp>(ne)) {
                        for (auto& s : inv->slots) s.reset();
                    }
                }
                if (includeItems && hj.contains("equipment")) {
                    struct BypassGuard {
                        bool& flag;
                        bool prev;
                        explicit BypassGuard(bool& f) : flag(f), prev(f) { flag = true; }
                        ~BypassGuard() { flag = prev; }
                    } bypassGuard(bypassEquipLevelCheck_);
                    for (const auto& ej : hj["equipment"]) {
                        std::string iid = ej.value("item_id", "");
                        std::string eid = ej.value("enchant_id", "");
                        int sIdx = ej.value("slot", 0);
                        if (!iid.empty()) {
                            equipItemDirect(nh, iid);
                            // Restore exact saved slot (e.g. Ring2 vs Ring1) so enchant lands on the right item.
                            if (auto* eq = registry_.try_get<EquipmentComp>(ne);
                                eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                                const std::size_t dstIdx = static_cast<std::size_t>(sIdx);
                                if (!eq->slots[dstIdx].has_value()) {
                                    for (std::size_t srcIdx = 0; srcIdx < EquipmentComp::kSlotCount; ++srcIdx) {
                                        if (srcIdx != dstIdx && eq->slots[srcIdx].has_value() &&
                                            eq->slots[srcIdx]->item.itemId == iid) {
                                            std::swap(eq->slots[dstIdx], eq->slots[srcIdx]);
                                            recomputeWeaponAndSetBonuses(ne);
                                            break;
                                        }
                                    }
                                }
                            }
                            if (auto* eqChk = registry_.try_get<EquipmentComp>(ne);
                                !eqChk || sIdx < 0 || sIdx >= static_cast<int>(EquipmentComp::kSlotCount) ||
                                !eqChk->slots[static_cast<std::size_t>(sIdx)].has_value() ||
                                eqChk->slots[static_cast<std::size_t>(sIdx)]->item.itemId != iid) {
                                continue;
                            }
                            if (!eid.empty()) enchantEquipSlot(nh, sIdx, eid);
                            if (ej.contains("runes") && ej["runes"].is_array() &&
                                sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                                if (auto* eqR = registry_.try_get<EquipmentComp>(ne)) {
                                    auto& rsl = eqR->slots[static_cast<std::size_t>(sIdx)];
                                    if (rsl.has_value()) {
                                        if (ej.contains("extra_sockets")) {
                                            rsl->item.extraRuneSockets = std::clamp(ej.value("extra_sockets", 0), 0, static_cast<int32_t>(kRuneSocketCap));
                                        }
                                        for (std::size_t ri = 0; ri < kRuneSocketCap && ri < ej["runes"].size(); ++ri) {
                                            const std::string rid = ej["runes"][ri].get<std::string>();
                                            if (!rid.empty() && bakedDb_.getRuneById(ProtoId(rid))) rsl->item.runes[ri] = rid;
                                        }
                                        applyRunesForEquippedSlot(ne, static_cast<std::size_t>(sIdx));
                                    }
                                }
                            }
                            if (ej.contains("affixes")) {
                                if (auto* eq = registry_.try_get<EquipmentComp>(ne);
                                    eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                                    auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                                    if (es.has_value()) {
                                        applyItemModifiers(ne, es->item, false);
                                        es->item.affixes = ItemAffixesFromJson(ej["affixes"]);
                                        applyItemModifiers(ne, es->item, true);
                                    }
                                }
                            }
                            if (ej.contains("weapon_scale")) {
                                if (auto* eq = registry_.try_get<EquipmentComp>(ne);
                                    eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount) &&
                                    eq->slots[static_cast<std::size_t>(sIdx)].has_value()) {
                                    auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                                    es->item.weaponDmgScale = std::clamp(ej.value("weapon_scale", 1.0f), 0.5f, 2.0f);
                                    recomputeWeaponAndSetBonuses(ne);
                                }
                            }
                            if (ej.contains("durability")) {
                                const int32_t savedDur = ej.value("durability", -1);
                                if (auto* eq = registry_.try_get<EquipmentComp>(ne);
                                    eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                                    auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                                    if (es.has_value()) {
                                        es->item.durability = savedDur;
                                        if (savedDur == 0) {
                                            applyItemModifiers(ne, es->item, false);
                                            recomputeWeaponAndSetBonuses(ne);
                                        }
                                    }
                                }
                            }
                            if (ej.contains("bound")) {
                                if (auto* eq = registry_.try_get<EquipmentComp>(ne);
                                    eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                                    auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                                    if (es.has_value()) es->item.bound = ej.value("bound", false);
                                }
                            }
                        }
                    }
                }
                if (includeItems && hj.contains("inventory")) {
                    if (auto* inv = registry_.try_get<InventoryComp>(ne)) {
                        // Clear any bag leftovers from failed equip attempts, then place items in exact saved slots
                        // (no giveItem stack merging, slot compaction, auto-synthesis or OnItemPickup side effects).
                        for (auto& s : inv->slots) s.reset();
                        std::map<int, json> metaBySlot;
                        if (hj.contains("inventory_meta") && hj["inventory_meta"].is_array()) {
                            for (const auto& mj : hj["inventory_meta"]) {
                                if (mj.is_object()) metaBySlot[mj.value("slot", -1)] = mj;
                            }
                        }
                        for (std::size_t idx = 0; idx < hj["inventory"].size(); ++idx) {
                            const auto& ij = hj["inventory"][idx];
                            if (!ij.is_string()) continue;
                            const std::string iid = ij.get<std::string>();
                            const int sidx = static_cast<int>(idx);
                            if (iid.empty() || sidx >= static_cast<int>(inv->slots.size())) continue;
                            const auto* ip = bakedDb_.getItemById(ProtoId(iid));
                            if (!ip) continue;
                            ItemInstance inst{nextItemInstId_++, ip->idStr, ip->maxCharges, 1};
                            if (ip->bindType == "bop") inst.bound = true;
                            auto mit = metaBySlot.find(sidx);
                            if (mit != metaBySlot.end()) {
                                inst.stackCount = std::max(1, mit->second.value("stack", 1));
                                inst.charges = std::max(0, mit->second.value("charges", inst.charges));
                                inst.durability = mit->second.value("durability", -1);
                                inst.bound = mit->second.value("bound", inst.bound);
                                inst.extraRuneSockets = std::clamp(mit->second.value("extra_sockets", 0), 0, static_cast<int32_t>(kRuneSocketCap));
                                if (mit->second.contains("affixes")) inst.affixes = ItemAffixesFromJson(mit->second["affixes"]);
                                if (mit->second.contains("weapon_scale")) inst.weaponDmgScale = std::clamp(mit->second.value("weapon_scale", 1.0f), 0.5f, 2.0f);
                            }
                            inv->slots[static_cast<std::size_t>(sidx)] = inst;
                            if (ip->equipSlot == EquipSlot::None) applyItemModifiers(ne, inst, true);
                        }
                    }
                }
                if (includeItems && hj.contains("inventory_bound") && hj["inventory_bound"].is_array()) {
                    if (auto* invR = registry_.try_get<InventoryComp>(ne)) {
                        for (const auto& bj : hj["inventory_bound"]) {
                            if (!bj.is_number_integer()) continue;
                            const int32_t sidx = bj.get<int32_t>();
                            if (sidx >= 0 && sidx < static_cast<int32_t>(invR->slots.size()) &&
                                invR->slots[static_cast<std::size_t>(sidx)].has_value()) {
                                invR->slots[static_cast<std::size_t>(sidx)]->bound = true;
                            }
                        }
                    }
                }
                if (includeItems && hj.contains("inventory_runes") && hj["inventory_runes"].is_array()) {
                    if (auto* invR = registry_.try_get<InventoryComp>(ne)) {
                        for (const auto& rj : hj["inventory_runes"]) {
                            const int32_t sidx = rj.value("slot", -1);
                            if (sidx < 0 || sidx >= static_cast<int32_t>(invR->slots.size())) continue;
                            auto& bslot = invR->slots[static_cast<std::size_t>(sidx)];
                            if (!bslot.has_value() || !rj.contains("runes") || !rj["runes"].is_array()) continue;
                            for (std::size_t ri = 0; ri < kRuneSocketCap && ri < rj["runes"].size(); ++ri) {
                                const std::string rid = rj["runes"][ri].get<std::string>();
                                if (!rid.empty() && bakedDb_.getRuneById(ProtoId(rid))) bslot->runes[ri] = rid;
                            }
                        }
                    }
                }
                if (hj.contains("talents") && hj["talents"].is_object()) {
                    std::vector<std::pair<std::string, int32_t>> pending;
                    int32_t savedRanksTotal = 0;
                    for (const auto& [tid, rkv] : hj["talents"].items()) {
                        int32_t rks = std::max(0, rkv.get<int32_t>());
                        if (rks > 0) { pending.emplace_back(tid, rks); savedRanksTotal += rks; }
                    }
                    // Replay in multi-pass dependency order (prereq / branch-point order independent of JSON key order).
                    // Any ranks that cannot be replayed leave their points in the pool so total points stay conserved.
                    prog.talentPoints = hj.value("talent_points", 0) + savedRanksTotal;
                    bool progress = true;
                    while (progress && !pending.empty()) {
                        progress = false;
                        for (std::size_t i = 0; i < pending.size();) {
                            while (pending[i].second > 0 && learnTalent(nh, pending[i].first)) {
                                --pending[i].second;
                                progress = true;
                            }
                            if (pending[i].second <= 0) pending.erase(pending.begin() + i);
                            else ++i;
                        }
                    }
                }
                // v37: glyph known list + inscribed slots (reapplied BEFORE ability_levels so glyph-unlocked abilities also keep saved ranks)
                if (hj.contains("glyphs") && hj["glyphs"].is_object()) {
                    auto& gc = registry_.get_or_emplace<GlyphComp>(ne);
                    const auto& gj = hj["glyphs"];
                    gc.knownGlyphs.clear();
                    if (gj.contains("known") && gj["known"].is_array()) {
                        for (const auto& kj : gj["known"]) {
                            const std::string gid = kj.get<std::string>();
                            if (bakedDb_.getGlyphById(ProtoId(gid)) &&
                                std::find(gc.knownGlyphs.begin(), gc.knownGlyphs.end(), gid) == gc.knownGlyphs.end()) {
                                gc.knownGlyphs.push_back(gid);
                            }
                        }
                    }
                    for (std::size_t si = 0; si < kGlyphMajorSlotCount; ++si) {
                        gc.majorSlots[si].clear();
                        if (gj.contains("major") && gj["major"].is_array() && si < gj["major"].size()) {
                            const std::string gid = gj["major"][si].get<std::string>();
                            if (bakedDb_.getGlyphById(ProtoId(gid))) gc.majorSlots[si] = gid;
                        }
                    }
                    for (std::size_t si = 0; si < kGlyphMinorSlotCount; ++si) {
                        gc.minorSlots[si].clear();
                        if (gj.contains("minor") && gj["minor"].is_array() && si < gj["minor"].size()) {
                            const std::string gid = gj["minor"][si].get<std::string>();
                            if (bakedDb_.getGlyphById(ProtoId(gid))) gc.minorSlots[si] = gid;
                        }
                    }
                    reapplyAllGlyphs(ne);
                }
                // Restore ability levels AFTER talents & glyphs so unlocked abilities exist and keep their saved ranks;
                // also restore extra learned abilities (e.g. via learnAdditionalAbility) that are present in ability_levels.
                if (hj.contains("ability_levels") && hj["ability_levels"].is_object()) {
                    if (auto* book = registry_.try_get<AbilityBookComp>(ne)) {
                        std::unordered_set<std::string> skippedEquipAbilities;
                        if (!includeItems && hj.contains("equipment") && hj["equipment"].is_array()) {
                            for (const auto& ej : hj["equipment"]) {
                                const std::string iid = ej.value("item_id", "");
                                if (const auto* ip = iid.empty() ? nullptr : bakedDb_.getItemById(ProtoId(iid));
                                    ip && !ip->grantAbilityId.empty()) {
                                    skippedEquipAbilities.insert(ip->grantAbilityId);
                                }
                            }
                        }
                        for (auto& sl : book->slots) {
                            if (hj["ability_levels"].contains(sl.abilityId) && hj["ability_levels"][sl.abilityId].is_number()) {
                                const auto* abp = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
                                const int32_t maxLv = abp ? std::max(1, abp->maxLevel) : 10;
                                sl.level = std::clamp(hj["ability_levels"][sl.abilityId].get<int32_t>(), 1, maxLv);
                            }
                        }
                        for (const auto& [abId, lvVal] : hj["ability_levels"].items()) {
                            if (!lvVal.is_number()) continue;
                            if (skippedEquipAbilities.count(abId) > 0) continue;
                            const bool exists = std::any_of(book->slots.begin(), book->slots.end(),
                                                            [&](const AbilitySlot& sl) { return sl.abilityId == abId; });
                            if (exists) continue;
                            if (const auto* abp = bakedDb_.getAbilityById(ProtoId(abId))) {
                                const int32_t maxLv = std::max(1, abp->maxLevel);
                                const int32_t clampedLv = std::clamp(lvVal.get<int32_t>(), 1, maxLv);
                                book->slots.push_back({abp->idStr, clampedLv, 0});
                            }
                        }
                    }
                }
                if (hj.contains("ability_cooldowns") && hj["ability_cooldowns"].is_object()) {
                    if (auto* book = registry_.try_get<AbilityBookComp>(ne)) {
                        for (auto& sl : book->slots) {
                            if (hj["ability_cooldowns"].contains(sl.abilityId) && hj["ability_cooldowns"][sl.abilityId].is_number()) {
                                sl.cooldownTicks = std::max(0, hj["ability_cooldowns"][sl.abilityId].get<int32_t>());
                            }
                        }
                    }
                }
                // v39: weapon skills
                if (hj.contains("weapon_skills") && hj["weapon_skills"].is_object()) {
                    auto& ws = registry_.get_or_emplace<WeaponSkillComp>(ne);
                    const int32_t maxBase = WeaponSkillComp::MaxBaseForLevel(prog.level);
                    for (auto& [wk, wv] : hj["weapon_skills"].items()) {
                        const WeaponType wt = ParseWeaponType(wk);
                        const std::size_t idx = static_cast<std::size_t>(wt);
                        if (idx > 0 && idx < WeaponSkillComp::kTypeCount) {
                            ws.skill[idx] = std::clamp(wv.get<int32_t>(), 1, maxBase);
                        }
                    }
                    recomputeWeaponSkillBonuses(ne);
                }
                applyPlayerUpgradesToUnit(ne, player);
                recomputeDerivedAttributes(ne);
                auto& st = registry_.get<StatsComp>(ne);
                st.hp = std::min(static_cast<float>(st.maxHp.value()), hj.value("hp", static_cast<float>(st.maxHp.value())));
                st.mana = std::min(static_cast<float>(st.maxMana.value()), hj.value("mana", static_cast<float>(st.maxMana.value())));
                st.soulShards = std::clamp(hj.value("soul_shards", 0), 0, st.maxSoulShards);
            }
            return nh;
        };

        if (root.contains("hero") && root["hero"].is_object()) {
            // Remove existing player hero(es) cleanly before restoring saved party
            std::vector<EntityHandle> oldHeroes;
            for (EntityHandle h : liveHandlesSnapshot()) {
                if (auto e = resolveEntity(h); e != entt::null &&
                    registry_.get<UnitIdentityComp>(e).isHero && registry_.get<UnitIdentityComp>(e).owner == player) {
                    oldHeroes.push_back(h);
                }
            }
            for (EntityHandle oh : oldHeroes) removeUnit(oh);
            deadHeroes_.erase(std::remove_if(deadHeroes_.begin(), deadHeroes_.end(),
                [&](const DeadHeroRecord& r) { return r.owner == player; }), deadHeroes_.end());
            // Remove orphaned summons / totems that belonged to the removed heroes.
            std::vector<EntityHandle> orphans;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity oe = resolveEntity(h);
                if (oe == entt::null) continue;
                auto isRemovedHero = [&](EntityHandle oh) { return std::find(oldHeroes.begin(), oldHeroes.end(), oh) != oldHeroes.end(); };
                const auto* slc = registry_.try_get<SummonLifetimeComp>(oe);
                const auto* tc = registry_.try_get<TotemComp>(oe);
                if ((slc && isRemovedHero(slc->ownerHero)) || (tc && isRemovedHero(tc->ownerHero))) orphans.push_back(h);
            }
            for (EntityHandle oh : orphans) removeUnit(oh);

            EntityHandle mainRestored = restoreHeroBlock(root["hero"], false);
            if (root.contains("companions") && root["companions"].is_array()) {
                int32_t restoredComp = 0;
                for (const auto& cj : root["companions"]) {
                    if (!cj.is_object() || restoredComp >= rules_.maxPartyCompanions) break;
                    restoreHeroBlock(cj, true);
                    ++restoredComp;
                }
            }
            if (auto me = resolveEntity(mainRestored); me != entt::null) {
                const Vec2 mp = registry_.get<TransformComp>(me).pos;
                showFloatingText("存档已读取!", mp.x, mp.y);
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool SimWorld::loadCarriedItemsJson(std::string_view jsonText, EntityHandle hero, std::string* outError) {
    try {
        const entt::entity e = resolveEntity(hero);
        if (e == entt::null) {
            if (outError) *outError = "carried-items target hero is invalid";
            return false;
        }
        auto root = json::parse(jsonText);
        if (!root.contains("hero") || !root["hero"].is_object()) return true;
        const auto& hj = root["hero"];
        if (auto* inv = registry_.try_get<InventoryComp>(e)) {
            const int32_t savedBagLv = std::clamp(hj.value("bag_level", 1), 1, InventoryComp::kMaxBagLevel);
            inv->bagLevel = savedBagLv;
            inv->slots.assign(static_cast<std::size_t>(savedBagLv) * InventoryComp::kSlotsPerBagLevel, std::nullopt);
        }
        for (int i = 0; i < static_cast<int>(EquipmentComp::kSlotCount); ++i) unequipSlot(hero, i);
        if (auto* inv = registry_.try_get<InventoryComp>(e)) {
            for (auto& s : inv->slots) s.reset();
        }
        if (hj.contains("equipment") && hj["equipment"].is_array()) {
            struct BypassGuard {
                bool& flag;
                bool prev;
                explicit BypassGuard(bool& f) : flag(f), prev(f) { flag = true; }
                ~BypassGuard() { flag = prev; }
            } bypassGuard(bypassEquipLevelCheck_);
            for (const auto& ej : hj["equipment"]) {
                const std::string iid = ej.value("item_id", "");
                const std::string eid = ej.value("enchant_id", "");
                const int sIdx = ej.value("slot", 0);
                if (iid.empty()) continue;
                equipItemDirect(hero, iid);
                if (auto* eq = registry_.try_get<EquipmentComp>(e);
                    eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                    const std::size_t dstIdx = static_cast<std::size_t>(sIdx);
                    if (!eq->slots[dstIdx].has_value()) {
                        for (std::size_t srcIdx = 0; srcIdx < EquipmentComp::kSlotCount; ++srcIdx) {
                            if (srcIdx != dstIdx && eq->slots[srcIdx].has_value() &&
                                eq->slots[srcIdx]->item.itemId == iid) {
                                std::swap(eq->slots[dstIdx], eq->slots[srcIdx]);
                                recomputeWeaponAndSetBonuses(e);
                                break;
                            }
                        }
                    }
                }
                if (auto* eqChk = registry_.try_get<EquipmentComp>(e);
                    !eqChk || sIdx < 0 || sIdx >= static_cast<int>(EquipmentComp::kSlotCount) ||
                    !eqChk->slots[static_cast<std::size_t>(sIdx)].has_value() ||
                    eqChk->slots[static_cast<std::size_t>(sIdx)]->item.itemId != iid) {
                    continue;
                }
                if (!eid.empty()) enchantEquipSlot(hero, sIdx, eid);
                if (ej.contains("runes") && ej["runes"].is_array() &&
                    sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                    if (auto* eqR = registry_.try_get<EquipmentComp>(e)) {
                        auto& rsl = eqR->slots[static_cast<std::size_t>(sIdx)];
                        if (rsl.has_value()) {
                            for (std::size_t ri = 0; ri < kRuneSocketCap && ri < ej["runes"].size(); ++ri) {
                                const std::string rid = ej["runes"][ri].get<std::string>();
                                if (!rid.empty() && bakedDb_.getRuneById(ProtoId(rid))) rsl->item.runes[ri] = rid;
                            }
                            applyRunesForEquippedSlot(e, static_cast<std::size_t>(sIdx));
                        }
                    }
                }
                if (ej.contains("affixes")) {
                    if (auto* eq = registry_.try_get<EquipmentComp>(e);
                        eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                        auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                        if (es.has_value()) {
                            applyItemModifiers(e, es->item, false);
                            es->item.affixes = ItemAffixesFromJson(ej["affixes"]);
                            applyItemModifiers(e, es->item, true);
                        }
                    }
                }
                if (ej.contains("weapon_scale")) {
                    if (auto* eq = registry_.try_get<EquipmentComp>(e);
                        eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount) &&
                        eq->slots[static_cast<std::size_t>(sIdx)].has_value()) {
                        auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                        es->item.weaponDmgScale = std::clamp(ej.value("weapon_scale", 1.0f), 0.5f, 2.0f);
                        recomputeWeaponAndSetBonuses(e);
                    }
                }
                if (ej.contains("durability")) {
                    const int32_t savedDur = ej.value("durability", -1);
                    if (auto* eq = registry_.try_get<EquipmentComp>(e);
                        eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                        auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                        if (es.has_value()) {
                            es->item.durability = savedDur;
                            if (savedDur == 0) {
                                applyItemModifiers(e, es->item, false);
                                recomputeWeaponAndSetBonuses(e);
                            }
                        }
                    }
                }
                if (ej.contains("bound")) {
                    if (auto* eq = registry_.try_get<EquipmentComp>(e);
                        eq && sIdx >= 0 && sIdx < static_cast<int>(EquipmentComp::kSlotCount)) {
                        auto& es = eq->slots[static_cast<std::size_t>(sIdx)];
                        if (es.has_value()) es->item.bound = ej.value("bound", false);
                    }
                }
            }
        }
        if (hj.contains("inventory") && hj["inventory"].is_array()) {
            if (auto* inv = registry_.try_get<InventoryComp>(e)) {
                for (auto& s : inv->slots) s.reset();
                std::map<int, json> metaBySlot;
                if (hj.contains("inventory_meta") && hj["inventory_meta"].is_array()) {
                    for (const auto& mj : hj["inventory_meta"]) {
                        if (mj.is_object()) metaBySlot[mj.value("slot", -1)] = mj;
                    }
                }
                for (std::size_t idx = 0; idx < hj["inventory"].size(); ++idx) {
                    const auto& ij = hj["inventory"][idx];
                    if (!ij.is_string()) continue;
                    const std::string iid = ij.get<std::string>();
                    const int sidx = static_cast<int>(idx);
                    if (iid.empty() || sidx >= static_cast<int>(inv->slots.size())) continue;
                    const auto* ip = bakedDb_.getItemById(ProtoId(iid));
                    if (!ip) continue;
                    ItemInstance inst{nextItemInstId_++, ip->idStr, ip->maxCharges, 1};
                    if (ip->bindType == "bop") inst.bound = true;
                    auto mit = metaBySlot.find(sidx);
                    if (mit != metaBySlot.end()) {
                        inst.stackCount = std::max(1, mit->second.value("stack", 1));
                        inst.charges = std::max(0, mit->second.value("charges", inst.charges));
                        inst.durability = mit->second.value("durability", -1);
                        inst.bound = mit->second.value("bound", inst.bound);
                        if (mit->second.contains("affixes")) inst.affixes = ItemAffixesFromJson(mit->second["affixes"]);
                        if (mit->second.contains("weapon_scale")) inst.weaponDmgScale = std::clamp(mit->second.value("weapon_scale", 1.0f), 0.5f, 2.0f);
                    }
                    inv->slots[static_cast<std::size_t>(sidx)] = inst;
                    if (ip->equipSlot == EquipSlot::None) applyItemModifiers(e, inst, true);
                }
            }
        }
        if (hj.contains("inventory_bound") && hj["inventory_bound"].is_array()) {
            if (auto* invR = registry_.try_get<InventoryComp>(e)) {
                for (const auto& bj : hj["inventory_bound"]) {
                    if (!bj.is_number_integer()) continue;
                    const int32_t sidx = bj.get<int32_t>();
                    if (sidx >= 0 && sidx < static_cast<int32_t>(invR->slots.size()) &&
                        invR->slots[static_cast<std::size_t>(sidx)].has_value()) {
                        invR->slots[static_cast<std::size_t>(sidx)]->bound = true;
                    }
                }
            }
        }
        if (hj.contains("inventory_runes") && hj["inventory_runes"].is_array()) {
            if (auto* invR = registry_.try_get<InventoryComp>(e)) {
                for (const auto& rj : hj["inventory_runes"]) {
                    const int32_t sidx = rj.value("slot", -1);
                    if (sidx < 0 || sidx >= static_cast<int32_t>(invR->slots.size())) continue;
                    auto& bslot = invR->slots[static_cast<std::size_t>(sidx)];
                    if (!bslot.has_value() || !rj.contains("runes") || !rj["runes"].is_array()) continue;
                    for (std::size_t ri = 0; ri < kRuneSocketCap && ri < rj["runes"].size(); ++ri) {
                        const std::string rid = rj["runes"][ri].get<std::string>();
                        if (!rid.empty() && bakedDb_.getRuneById(ProtoId(rid))) bslot->runes[ri] = rid;
                    }
                }
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool SimWorld::loadCampaignVariablesJson(std::string_view jsonText, std::string_view carryList, std::string* outError) {
    try {
        auto root = json::parse(jsonText);
        if (!root.contains("campaign_variables") || !root["campaign_variables"].is_object()) return true;
        std::vector<std::string> wanted;
        std::string current;
        for (char ch : carryList) {
            if (ch == ',' || ch == ';') {
                if (!current.empty()) { wanted.push_back(current); current.clear(); }
            } else if (ch != ' ' && ch != '\t') {
                current.push_back(ch);
            }
        }
        if (!current.empty()) wanted.push_back(current);
        if (wanted.empty()) return true;
        for (const auto& key : wanted) {
            if (root["campaign_variables"].contains(key)) {
                campaignVariables_[key] = root["campaign_variables"][key].get<std::string>();
            }
        }
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

void SimWorld::setCampaignVariable(std::string_view key, std::string_view value) {
    if (key.empty()) return;
    campaignVariables_[std::string(key)] = std::string(value);
}

std::string SimWorld::campaignVariable(std::string_view key) const {
    auto it = campaignVariables_.find(std::string(key));
    return it != campaignVariables_.end() ? it->second : std::string{};
}

bool SimWorld::setUnitPosition(EntityHandle h, Vec2 pos) {
    auto e = resolveEntity(h);
    if (e == entt::null) return false;
    auto& tf = registry_.get<TransformComp>(e);
    tf.pos.x = std::clamp(pos.x, 0.0f, std::max(0.0f, terrain_.worldWidth() - 0.1f));
    tf.pos.y = std::clamp(pos.y, 0.0f, std::max(0.0f, terrain_.worldHeight() - 0.1f));
    if (registry_.all_of<OrderComp>(e)) registry_.get<OrderComp>(e).kind = OrderKind::Idle;
    return true;
}

bool SimWorld::terrainBlightAt(float x, float y) const {
    const int32_t tx = static_cast<int32_t>(std::floor(x / terrain_.tileSize()));
    const int32_t ty = static_cast<int32_t>(std::floor(y / terrain_.tileSize()));
    return terrain_.blightAt(tx, ty);
}

bool SimWorld::saveRpgToFile(const std::filesystem::path& path, int32_t player, std::string* outError) const {
    try {
        if (path.has_parent_path()) std::filesystem::create_directories(path.parent_path());
        std::ofstream ofs(path, std::ios::binary);
        if (!ofs) { if (outError) *outError = "无法写入存档文件"; return false; }
        ofs << saveRpgStateJson(player);
        return ofs.good();
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool SimWorld::loadRpgFromFile(const std::filesystem::path& path, int32_t player, std::string* outError) {
    std::ifstream ifs(path, std::ios::binary);
    if (!ifs) { if (outError) *outError = "找不到存档文件"; return false; }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return loadRpgStateJson(oss.str(), player, outError);
}

std::string SimWorld::buildPartySaveJson(const std::vector<int32_t>& playerIds) const {
    json players = json::object();
    for (int32_t pid : playerIds) {
        if (pid < 1 || pid > 7) continue;
        players[std::to_string(pid)] = json::parse(saveRpgStateJson(pid));
    }
    json root;
    root["format"] = "wsave_party_v1";
    root["players"] = std::move(players);
    return root.dump();
}

std::vector<SimCommand> SimWorld::makeRpgRestoreCommands(int32_t targetPlayerId, std::string_view saveJson) {
    static constexpr std::size_t kChunkBytes = 3500;
    std::vector<SimCommand> out;
    if (targetPlayerId < 1 || targetPlayerId > 7) return out;
    const std::size_t count = std::max<std::size_t>(1, (saveJson.size() + kChunkBytes - 1) / kChunkBytes);
    if (count > 0x7FFFu) return out;
    out.reserve(count);
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t off = i * kChunkBytes;
        SimCommand c;
        c.kind = SimCommandKind::LoadRpgHeroChunk;
        c.slotIndex = targetPlayerId;
        c.level = static_cast<int32_t>((static_cast<uint32_t>(count) << 16) | static_cast<uint32_t>(i));
        c.protoOrAbilityId = std::string(saveJson.substr(off, std::min(kChunkBytes, saveJson.size() - off)));
        out.push_back(std::move(c));
    }
    return out;
}

std::vector<std::pair<int32_t, std::string>> SimWorld::parsePartySaveBlocks(std::string_view jsonText) {
    std::vector<std::pair<int32_t, std::string>> out;
    const json root = json::parse(jsonText, nullptr, false);
    if (!root.is_object()) return out;
    if (root.contains("players") && root["players"].is_object()) {
        for (auto it = root["players"].begin(); it != root["players"].end(); ++it) {
            if (!it.value().is_object()) continue;
            try {
                const int32_t pid = std::stoi(it.key());
                if (pid >= 1 && pid <= 7) out.emplace_back(pid, it.value().dump());
            } catch (...) {
            }
        }
        std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
        return out;
    }
    if (root.contains("hero") || root.value("format", std::string{}) == "wsave_v1") {
        out.emplace_back(0, std::string(jsonText));
    }
    return out;
}

// ---- Random Dungeon Entry, Dynamic Monster Scaling & Affixes, Extra WoW Spellbook ----
namespace {
constexpr float kCreepUpgradeHpPctPerTier = 0.18f;
constexpr float kCreepUpgradeDmgPctPerTier = 0.12f;
constexpr float kCreepUpgradeArmorFlatPerTier = 9.0f;
constexpr float kCreepBaseArmor = 18.0f; // unit.base.melee base armor; paces tower damage against creep effective HP
constexpr uint64_t kCreepUpgradeModId = 990000ULL;
constexpr uint64_t kTowerUpgradeModId = 991000ULL;
} // namespace

bool SimWorld::isCreepUpgradeEligible(entt::entity e) const {
    if (dungeonState_.active) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isHero || id.isStructure) return false;
    if (id.owner != 2 && id.owner != 7) return false;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    return ai && ai->profile == AIProfile::LaneAttacker;
}

bool SimWorld::isTowerUpgradeEligible(entt::entity e) const {
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isStructure) return false;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    if (!ai || ai->profile != AIProfile::StaticTurret) return false;
    return registry_.get<StatsComp>(e).attackDamage.base() > 0.0f;
}

void SimWorld::applyTowerUpgradeToUnit(entt::entity e) {
    auto& st = registry_.get<StatsComp>(e);
    st.attackDamage.removeBySource(kTowerUpgradeModId);
    if (creepUpgradeTier_ <= 0) return;
    // Towers keep the same time-to-kill: damage follows creep HP growth and the extra armor mitigation.
    const float tier = static_cast<float>(creepUpgradeTier_);
    const float hpMult = 1.0f + kCreepUpgradeHpPctPerTier * tier;
    const float armorBase = ArmorPhysicalDamageMultiplier(kCreepBaseArmor);
    const float armorNow = ArmorPhysicalDamageMultiplier(kCreepBaseArmor + kCreepUpgradeArmorFlatPerTier * tier);
    const float towerMult = hpMult * (armorBase / armorNow);
    if (towerMult > 1.0f) {
        st.attackDamage.addModifier({kTowerUpgradeModId, ModifierOp::Percent, towerMult - 1.0f, 0});
    }
}

void SimWorld::applyCreepUpgradeToUnit(entt::entity e) {
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    const auto* up = bakedDb_.getUnit(uid.protoIndex);
    if (!up) return;
    // Stat scaling follows actual level delta over prototype base level (time-based tiers or hero-level sync).
    const int32_t effTier = std::clamp(uid.unitLevel - up->unitLevel, 0, std::max(0, maxMonsterLevelForRank(uid.unitRank) - up->unitLevel));
    auto& st = registry_.get<StatsComp>(e);
    const float oldMaxHp = static_cast<float>(st.maxHp.value());
    st.maxHp.removeBySource(kCreepUpgradeModId);
    st.attackDamage.removeBySource(kCreepUpgradeModId);
    st.armor.removeBySource(kCreepUpgradeModId);
    if (effTier > 0) {
        const float tier = static_cast<float>(effTier);
        st.maxHp.addModifier({kCreepUpgradeModId, ModifierOp::Percent, kCreepUpgradeHpPctPerTier * tier, 0});
        st.attackDamage.addModifier({kCreepUpgradeModId, ModifierOp::Percent, kCreepUpgradeDmgPctPerTier * tier, 0});
        st.armor.addModifier({kCreepUpgradeModId, ModifierOp::Flat, kCreepUpgradeArmorFlatPerTier * tier, 0});
    }
    const float newMaxHp = static_cast<float>(st.maxHp.value());
    if (newMaxHp > oldMaxHp && !registry_.get<UnitIdentityComp>(e).dead) {
        st.hp = std::min(newMaxHp, st.hp + (newMaxHp - oldMaxHp));
    }
}

void SimWorld::updateCreepUpgrades() {
    // Open-world trash/packs grow with the global creep tier (LaneAttacker also tracks max hero level).
    // Wild camp monsters (GuardLeash) keep their authored/camp level so lower-level zones exist for WoW-style exp colors.
    if (!dungeonState_.active && (tick_ % 15 == 0)) {
        int32_t maxHeroLv = 1;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !id.isHero || id.owner < 1 || id.owner > 6) continue;
            if (const auto* prog = registry_.try_get<HeroProgressComp>(e)) {
                maxHeroLv = std::max(maxHeroLv, prog->level);
            }
        }
        maxHeroLv = std::clamp(maxHeroLv, 1, rules_.openWorldHeroMaxLevel);
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.isHero || id.isStructure || (id.owner != 2 && id.owner != 7)) continue;
            const auto* ai = registry_.try_get<MonsterAIComp>(e);
            if (!ai) continue;
            if (ai->profile != AIProfile::GuardLeash && ai->profile != AIProfile::LaneAttacker &&
                ai->profile != AIProfile::SkirmisherFlee) continue;
            const auto* up = bakedDb_.getUnit(id.protoIndex);
            if (!up) continue;
            const int32_t rankCap = maxMonsterLevelForRank(id.unitRank);
            const int32_t baseTarget = std::min(up->unitLevel + creepUpgradeTier_, rankCap);
            const int32_t targetLv = (ai->profile == AIProfile::LaneAttacker)
                ? std::max(baseTarget, std::min(maxHeroLv, rankCap))
                : std::max(id.unitLevel, baseTarget);
            if (targetLv != id.unitLevel) {
                registry_.get<UnitIdentityComp>(e).unitLevel = targetLv;
                applyCreepUpgradeToUnit(e);
            }
        }
    }
    if (creepUpgradeTier_ >= (rules_.openWorldHeroMaxLevel - 1)) return;
    if (--creepUpgradeTimerTicks_ > 0) return;
    creepUpgradeTimerTicks_ = rules_.creepUpgradeIntervalSec * kFixedTickHz;
    ++creepUpgradeTier_;

    Vec2 announcePos{terrain_.worldWidth() * 0.5f, terrain_.worldHeight() * 0.5f};
    bool any = false;
    int32_t shownLevel = 1 + creepUpgradeTier_;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        if (isTowerUpgradeEligible(e)) {
            applyTowerUpgradeToUnit(e);
            continue;
        }
        if (!isCreepUpgradeEligible(e)) continue;
        auto& uid = registry_.get<UnitIdentityComp>(e);
        if (const auto* up = bakedDb_.getUnit(uid.protoIndex)) {
            const int32_t newLevel = std::min(up->unitLevel + creepUpgradeTier_, maxMonsterLevelForRank(uid.unitRank));
            if (newLevel <= uid.unitLevel) continue;
            uid.unitLevel = newLevel;
        }
        applyCreepUpgradeToUnit(e);
        if (!any) {
            announcePos = registry_.get<TransformComp>(e).pos;
            shownLevel = uid.unitLevel;
            any = true;
        }
    }
    if (any) {
        showFloatingText(std::format("敌方小怪升级至 Lv.{}!", shownLevel), announcePos.x, announcePos.y);
    }
}

// ---- P1: 5-player co-op party & party-size monster auto-balance ----

int32_t SimWorld::livePartyHeroCount() const {
    int32_t n = 0;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.isHero && id.owner >= 1 && id.owner <= 6) ++n;
    }
    return n;
}

float SimWorld::partyScaleHpMult() const {
    const int32_t heroes = std::max(1, livePartyHeroCount());
    return 1.0f + std::max(0.0f, balanceConfig_.partySizeHpBonus) * static_cast<float>(heroes - 1);
}

float SimWorld::partyScaleDamageMult() const {
    const int32_t heroes = std::max(1, livePartyHeroCount());
    return 1.0f + std::max(0.0f, balanceConfig_.partySizeDmgBonus) * static_cast<float>(heroes - 1);
}

bool SimWorld::isHostileMonsterUnit(entt::entity e) const {
    if (e == entt::null || !registry_.all_of<UnitIdentityComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isHero || id.isStructure) return false;
    if (id.owner == 0) return false;
    if (pvpMatch_.active) return id.owner == kNeutralHostileOwner;
    // Any non-hero unit not allied to Player 1 in PvE is a hostile monster (covers owner 7, map-authored owner 2, and
    // co-op remapped owner 7 units — and never misclassifies co-op allied players as monsters).
    return !isPvEPlayerSideOwner(id.owner);
}

bool SimWorld::isPvEPlayerSideOwner(int32_t owner) const {
    if (owner == 0) return true;  // 中立友好 NPC / 场景对象不算敌人
    if (!isParticipantOwner(owner)) return false;
    if (owner == 1) return true;
    return alliance_.isAlly(1, owner);
}

int32_t SimWorld::resolveMonsterSpawnOwner(int32_t owner) const {
    // 联机合作：玩家槽位 1..coopPartySize_ 归玩家；地图/波次写死 owner 2..N 的怪物统一改归 owner 7（中立敌对）。
    if (coopPartySize_ >= 2 && owner >= 2 && owner <= coopPartySize_) return 7;
    return owner;
}

void SimWorld::enableCoopParty(int32_t playerCount) {
    const int32_t n = std::clamp(playerCount, 2, kMaxPvpParticipantOwner);
    for (int32_t a = 1; a <= n; ++a) {
        for (int32_t b = a + 1; b <= n; ++b) {
            alliance_.setRelation(a, b, AllianceState::Ally, true, true, true);
        }
    }
    coopPartySize_ = std::max(coopPartySize_, n);
    // 地图作者以 owner 2..N 摆放的怪物/建筑改归 owner 7，避免与玩家槽位共用 owner 后变成盟友。
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.isHero) continue;
        if (id.owner >= 2 && id.owner <= coopPartySize_) id.owner = 7;
    }
    // 队伍人数/敌对归属变化：立即按新的英雄数重算怪物血量。
    lastPartyScaleHeroCount_ = -1;
    updatePartySizeScaling(true);
    rebuildSpatialGrid();
}

void SimWorld::applyPartyScaleToOverworldMonster(entt::entity e, int32_t heroCount, bool preserveHpRatio) {
    if (e == entt::null || !registry_.all_of<StatsComp>(e)) return;
    constexpr uint64_t kPartyScaleModId = 992000ULL;
    auto& st = registry_.get<StatsComp>(e);
    const auto& id = registry_.get<UnitIdentityComp>(e);
    const float oldMaxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
    const float hpFrac = std::clamp(st.hp / oldMaxHp, 0.0f, 1.0f);
    st.maxHp.removeBySource(kPartyScaleModId);
    st.attackDamage.removeBySource(kPartyScaleModId);
    const int32_t extra = std::max(0, heroCount - 1);
    const float hpPct = std::max(0.0f, balanceConfig_.partySizeHpBonus) * static_cast<float>(extra);
    const float dmgPct = std::max(0.0f, balanceConfig_.partySizeDmgBonus) * static_cast<float>(extra);
    float finalHpPct = hpPct;
    float finalDmgPct = dmgPct;

    // Multiplayer / co-op world bosses: generic +30%/hero HP scaling is far too low for group DPS (and counts
    // AI companions as full heroes). Give world bosses a dedicated group-HP curve driven by real player count:
    // 2 players -> 4.0x HP, 3 players -> 5.5x HP, 4 players -> 7.0x HP, 5 players -> 8.5x HP (damage +20% per extra player).
    if (isBossImmuneToCc(e) && !id.isHero && !id.isStructure) {
        std::array<bool, 7> ownerSeen{};
        int32_t realPlayerCount = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity he = resolveEntity(h);
            if (he == entt::null) continue;
            const auto& hid = registry_.get<UnitIdentityComp>(he);
            if (hid.dead || !hid.isHero || hid.isCompanion) continue;
            if (hid.owner < 1 || hid.owner > 6 || ownerSeen[static_cast<std::size_t>(hid.owner)]) continue;
            ownerSeen[static_cast<std::size_t>(hid.owner)] = true;
            ++realPlayerCount;
        }
        if (realPlayerCount < 1) realPlayerCount = (heroCount >= 2 ? 2 : 1);
        if (coopPartySize_ >= 2 || multiplayerSession_) realPlayerCount = std::max(realPlayerCount, std::max(2, std::min(coopPartySize_, 5)));
        if (realPlayerCount >= 2 || coopPartySize_ >= 2 || multiplayerSession_) {
            const int32_t extraPlayers = std::max(1, realPlayerCount - 1);
            const float bossMult = 2.5f + 1.5f * static_cast<float>(extraPlayers);
            finalHpPct = bossMult - 1.0f; // Percent modifier: (bossMult - 1) -> total multiplier bossMult
            finalDmgPct = std::max(dmgPct, 0.20f * static_cast<float>(extraPlayers));
        }
    }

    if (finalHpPct > 0.0001f) st.maxHp.addModifier({kPartyScaleModId, ModifierOp::Percent, finalHpPct, 0});
    if (finalDmgPct > 0.0001f) st.attackDamage.addModifier({kPartyScaleModId, ModifierOp::Percent, finalDmgPct, 0});
    if (!id.dead) {
        const float newMaxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
        st.hp = preserveHpRatio ? std::clamp(newMaxHp * hpFrac, 1.0f, newMaxHp) : newMaxHp;
    }
}

void SimWorld::updatePartySizeScaling(bool force) {
    const int32_t heroes = std::max(1, livePartyHeroCount());
    if (!force && heroes == lastPartyScaleHeroCount_) return;
    lastPartyScaleHeroCount_ = heroes;
    constexpr uint64_t kPartyScaleModId = 992000ULL;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<StatsComp>(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        if (dungeonState_.active) {
            // 副本：统一由 kDungeonModId 承担 等级/难度/词缀/人数 缩放；人数变化时重算并保持血量百分比。
            if (!id.isHero && !id.isStructure && isHostileMonsterUnit(e)) {
                const auto* proto = bakedDb_.getUnit(id.protoIndex);
                const bool isBoss = proto && proto->aiProfile == AIProfile::BossCaster;
                applyDungeonBalanceScalingToUnit(e, isBoss, true);
            }
        } else if (isHostileMonsterUnit(e)) {
            applyPartyScaleToOverworldMonster(e, heroes, true);
        } else {
            // 非怪物（玩家英雄/宠物/建筑）清掉可能残留的人数缩放修正。
            auto& st = registry_.get<StatsComp>(e);
            st.maxHp.removeBySource(kPartyScaleModId);
            st.attackDamage.removeBySource(kPartyScaleModId);
        }
    }
}

void SimWorld::applyDungeonBalanceScalingToUnit(entt::entity e, bool isBoss, bool preserveHpFraction) {
    if (!dungeonState_.active) return;
    // P1: 按当前存活英雄数（5 人联机各玩家英雄 + AI 同伴）自动平衡副本怪物强度。
    const int32_t partyHeroes = std::max(1, livePartyHeroCount());
    auto sc = DungeonGenerator::ComputeMonsterScaling(balanceConfig_, dungeonState_.level,
                                                      dungeonState_.difficulty, dungeonState_.affixes,
                                                      isBoss, partyHeroes);
    auto& st = registry_.get<StatsComp>(e);
    auto& uid = registry_.get<UnitIdentityComp>(e);
    const float oldMaxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
    const float hpFrac = std::clamp(st.hp / oldMaxHp, 0.0f, 1.0f);
    const bool wasDead = uid.dead;
    if (isBoss) {
        uid.unitRank = UnitRank::Boss;
    } else if (uid.unitRank == UnitRank::Normal &&
               (dungeonState_.difficulty >= DungeonDifficulty::Heroic || st.maxHp.base() >= 220.0)) {
        uid.unitRank = UnitRank::Elite;
    }
    // 大秘境是满级内容：钥石层数只决定缩放倍率(1.12^n)与词缀，怪物等级下限为英雄满级(kDungeonMythicUnlockLevel)。
    int32_t baseLv = dungeonState_.level;
    if (dungeonState_.difficulty == DungeonDifficulty::MythicPlus) {
        baseLv = std::max(baseLv, kDungeonMythicUnlockLevel);
    }
    uid.unitLevel = std::clamp(baseLv + (isBoss ? 2 : 0), 1, maxMonsterLevelForRank(uid.unitRank));
    constexpr uint64_t kDungeonModId = 980000ULL;
    st.maxHp.removeBySource(kDungeonModId);
    st.attackDamage.removeBySource(kDungeonModId);
    st.armor.removeBySource(kDungeonModId);
    if (sc.hpMult != 1.0f) st.maxHp.addModifier({kDungeonModId, ModifierOp::Percent, sc.hpMult - 1.0f, 0});
    if (sc.dmgMult != 1.0f) st.attackDamage.addModifier({kDungeonModId, ModifierOp::Percent, sc.dmgMult - 1.0f, 0});
    if (sc.bonusArmor > 0.0f) st.armor.addModifier({kDungeonModId, ModifierOp::Flat, sc.bonusArmor, 0});
    if (preserveHpFraction && !wasDead && oldMaxHp > 1.0f) {
        const float newMaxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
        st.hp = std::clamp(newMaxHp * hpFrac, 1.0f, newMaxHp);
    } else {
        st.hp = static_cast<float>(st.maxHp.value());
    }
}

bool SimWorld::enterRandomDungeon(int32_t themeIdx, int32_t level, int32_t difficultyIdx, uint32_t affixes, uint64_t seed) {
    auto theme = static_cast<DungeonTheme>(std::clamp(themeIdx, 0, kDungeonThemeCount - 1));
    auto diff  = static_cast<DungeonDifficulty>(std::clamp(difficultyIdx, 0, 3));
    // 副本分级门槛：Lv.1-39 仅普通；Lv.40-59 解锁英雄；Lv.60 解锁史诗/大秘境（服务端兜底）。
    {
        const int32_t owner = std::clamp(keystoneOwner_, 0, 5);
        int32_t initiatorLevel = 0;
        int32_t anyLevel = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.isHero || id.dead) continue;
            const int32_t hl = std::max(1, getHeroLevel(h));
            anyLevel = std::max(anyLevel, hl);
            if (id.owner == owner) initiatorLevel = std::max(initiatorLevel, hl);
        }
        for (const auto& dh : deadHeroes_) {
            anyLevel = std::max(anyLevel, dh.level);
            if (dh.owner == owner) initiatorLevel = std::max(initiatorLevel, dh.level);
        }
        if (initiatorLevel <= 0) initiatorLevel = anyLevel;
        if (initiatorLevel <= 0) initiatorLevel = 1;
        if (!IsDungeonDifficultyUnlockedForHeroLevel(initiatorLevel, diff)) {
            const int32_t reqLevel = (diff == DungeonDifficulty::Heroic)
                                         ? kDungeonHeroicUnlockLevel
                                         : kDungeonMythicUnlockLevel;
            showHudMessage(std::format("等级不足：Lv.{} 解锁【{}】难度（Lv.1-39 仅可进入普通难度副本）",
                                       reqLevel, DungeonDifficultyNameZh(diff)),
                           3.5f);
            return false;
        }
    }
    const bool mythicPlus = (diff == DungeonDifficulty::MythicPlus);
    int32_t resolvedLevel = std::clamp(level, 1, kMaxDungeonLevel);
    uint32_t resolvedAffixes = affixes;
    const int32_t keyOwner = std::clamp(keystoneOwner_, 0, 5);
    if (mythicPlus) {
        // 大秘境闭环：层数 = 发起者钥石等级（2..20）；词缀按 钥石层数+种子 自动解锁/轮换，
        // 不再使用手选的固定 5 词缀。进入即视为携带该钥石。
        resolvedLevel = std::clamp(resolvedLevel, kMinKeystoneLevel, kMaxKeystoneLevel);
        resolvedAffixes = RollDungeonAffixesForLevel(resolvedLevel, seed);
        playerKeystoneLevel_[static_cast<std::size_t>(keyOwner)] = resolvedLevel;
    }
    const DungeonThemeDef* themeDef = nullptr;
    if (static_cast<std::size_t>(themeIdx) < dungeonThemeDefs_.size()) themeDef = &dungeonThemeDefs_[static_cast<std::size_t>(themeIdx)];
    auto layout = DungeonGenerator::Generate(theme, resolvedLevel, diff, resolvedAffixes, seed, themeDef);

    // 0. Snapshot the overworld (only while not already in a dungeon) so exitDungeon() restores it.
    if (!dungeonState_.active) {
        overworld_ = OverworldBackup{};
        overworld_.valid = true;
        overworld_.terrain = terrain_;
        overworld_.playableRect = playableRect_;
        overworld_.interactables = interactables_;
        overworld_.creepCamps = creepCamps_;
        overworld_.waves = waves_;
        overworld_.aiPlayers = aiPlayers_;
        overworld_.weather = clock_.weather;
        overworld_.timeOfDay = clock_.timeOfDay;
        overworld_.heroPositions.clear();
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& hid = registry_.get<UnitIdentityComp>(e);
            if (!hid.dead && hid.isHero) {
                overworld_.heroPositions.push_back({h, registry_.get<TransformComp>(e).pos});
            }
        }
    }

    // 1. Preserve every player's live heroes (co-op: owner 1 & 2) & move them into the dungeon start room!
    // P0-2: previously only owner==1 heroes were kept; player 2's heroes were removed and never restored.
    std::vector<EntityHandle> keptHeroes;
    std::vector<EntityHandle> toRemove;
    std::vector<int32_t> heroOwners;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.isHero && id.owner >= 1 &&
            std::find(heroOwners.begin(), heroOwners.end(), id.owner) == heroOwners.end()) {
            heroOwners.push_back(id.owner);
        }
        if (!id.dead && id.isHero) keptHeroes.push_back(h);
        else toRemove.push_back(h);
    }
    if (heroOwners.empty()) heroOwners.push_back(1); // fresh game without any hero yet -> classic fallback
    for (EntityHandle rh : toRemove) removeUnit(rh);
    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    groundItems_.clear();
    pendingUnitRespawns_.clear();
    // Overworld wave/AI systems and corpses reference the old map; they must not leak into the dungeon.
    waves_.clear();
    aiPlayers_.clear();
    deadHeroes_.clear();
    corpses_.clear();
    activeDialogue_ = ActiveDialogueSession{};
    activeCinematic_ = ActiveCinematicState{};
    pendingVisualEvents_.clear();
    flowFieldCache_.clear();
    dynamicObstacleMarkedTiles_.clear();
    ++dynamicObstacleRevision_;

    // 2. Swap terrain, NavMesh, CollisionSystem, SpatialGrid, FoW & Interactables!
    terrain_ = std::move(layout.terrain);
    playableRect_ = Rect{0.0f, 0.0f, terrain_.worldWidth(), terrain_.worldHeight()};
    ++terrainRevision_;
    ++terrainPathingRevision_;
    navBridgeLinks_.clear();
    navMeshDirty_ = true;
    collisionSystem_.rebuildStaticColliders(terrain_);
    spatialGrid_.configure(terrain_.worldWidth(), terrain_.worldHeight(), 4.0f);
    fogOfWar_.assign(static_cast<std::size_t>(terrain_.width() * terrain_.height()), 0);
    fogVisibleTiles_.clear();
    invalidateFogOfWarCache();
    dynamicObstacleMarkedTiles_.clear();
    hasDynamicObstacleHash_ = false;
    lastDynamicObstacleHash_ = 0;

    interactables_ = std::move(layout.interactables);
    creepCamps_ = std::move(layout.creepCamps);
    dungeonState_ = std::move(layout.runState);
    if (mythicPlus) {
        dungeonState_.keystoneLevelBefore = dungeonState_.level;
        dungeonState_.keystoneLevelAfter = dungeonState_.level;
        dungeonState_.keystoneDowngraded = false;
    }
    clock_.weather = layout.weather;
    setTimeOfDay(layout.startHour);

    // 3. Position each player's kept hero(es) in the Start Room; any player with none alive gets a stand-in.
    // P0-2: the stand-in pass now runs per player owner (previously only player 1 could be back-filled).
    if (!keptHeroes.empty()) {
        for (std::size_t i = 0; i < keptHeroes.size(); ++i) {
            if (auto he = resolveEntity(keptHeroes[i]); he != entt::null) {
                auto& tf = registry_.get<TransformComp>(he);
                tf.pos = dungeonState_.startSpawnPos + Vec2{static_cast<float>(i % 2) * 1.1f, static_cast<float>(i / 2) * 1.1f};
                registry_.get<OrderComp>(he).kind = OrderKind::Idle;
                auto& st = registry_.get<StatsComp>(he);
                st.hp = static_cast<float>(st.maxHp.value());
                st.mana = static_cast<float>(st.maxMana.value());
            }
        }
    }
    for (std::size_t oi = 0; oi < heroOwners.size(); ++oi) {
        const int32_t owner = heroOwners[oi];
        bool hasAlive = false;
        for (EntityHandle kh : keptHeroes) {
            if (auto he = resolveEntity(kh); he != entt::null &&
                registry_.get<UnitIdentityComp>(he).owner == owner) { hasAlive = true; break; }
        }
        if (hasAlive) continue;
        const std::string reviveClass = rules_.dungeonReviveClass.empty() ? std::string("paladin") : rules_.dungeonReviveClass;
        const Vec2 p = dungeonState_.startSpawnPos + Vec2{static_cast<float>(oi % 2) * 1.1f, static_cast<float>(oi / 2) * 1.1f};
        EntityHandle nh = spawnHeroClass(owner, reviveClass, p.x, p.y);
        if (nh.valid()) keptHeroes.push_back(nh);
    }

    // 4. Spawn all Dungeon NPCs, Scaled Monsters & Raid Boss via ModifierStack!
    spawnDungeonPlacedUnits();

    rebuildSpatialGrid();
    updateFogOfWar();
    playSpellVfx("blink", dungeonState_.startSpawnPos.x, dungeonState_.startSpawnPos.y, static_cast<int32_t>(DamageSchool::Arcane), 3.5f);
    showFloatingText("进入 " + dungeonState_.displayName, dungeonState_.startSpawnPos.x, dungeonState_.startSpawnPos.y);
    snapshotBuffer_.publish(buildSnapshotNow());
    return true;
}

// P1-3: spawns every static dungeon placement (NPCs, scaled monsters, raid boss) for the current
// terrain_. Shared by enterRandomDungeon() and resetDungeonAfterWipe() so a wipe rebuilds the exact
// same instance the party entered (same positions / prototypes / scaling) without touching the timer.
void SimWorld::spawnDungeonPlacedUnits() {
    for (const auto& up : terrain_.unitPlacements()) {
        EntityHandle uh = createUnit(resolveMonsterSpawnOwner(up.owner), up.protoId, up.x, up.y);
        if (auto ue = resolveEntity(uh); ue != entt::null) {
            registry_.get<TransformComp>(ue).facing = up.facing;
            applyUnitPlacementOverrides(uh, up);
            if (!up.overrideLootTable.empty()) {
                registry_.get_or_emplace<UnitInstanceMetaComp>(ue).overrideLootTable = up.overrideLootTable;
            }
            if (up.owner == 7 || up.owner == 2) {
                const auto* proto = bakedDb_.getUnit(registry_.get<UnitIdentityComp>(ue).protoIndex);
                bool isBoss = proto && proto->aiProfile == AIProfile::BossCaster;
                if (auto* ai = registry_.try_get<MonsterAIComp>(ue)) {
                    ai->homePos = {up.x, up.y};
                    if (!isBoss && ai->profile == AIProfile::LaneAttacker) {
                        // Ensure summon-derived dungeon mobs (e.g. treant, water elemental, infernal) guard rooms actively.
                        ai->profile = AIProfile::GuardLeash;
                    }
                }
                applyDungeonBalanceScalingToUnit(ue, isBoss);
            }
        }
    }
    // P1: 记录本次生成怪物时使用的队伍英雄数（同 tick 内无需重复重算）。
    lastPartyScaleHeroCount_ = std::max(1, livePartyHeroCount());
}

void SimWorld::updateDungeonAffixes() {
    if (dungeonWipeResetPending_) resetDungeonAfterWipe();
    if (dungeonExitPending_) {
        dungeonExitPending_ = false;
        exitDungeon();
        return;
    }
    if (!dungeonState_.active) return;

    // Keystone (MythicPlus) countdown: ticks only while the run is live.
    if (!dungeonState_.completed) {
        ++dungeonState_.elapsedTicks;
        if (dungeonState_.timed && !dungeonState_.timedOut && dungeonState_.remainingSec() <= 0.0f) {
            dungeonState_.timedOut = true;
            showHudMessage("钥石限时已耗尽！本次大秘境无法升级钥石。", 4.0f);
        }
    }

    // 1. Raging Affix: monsters below 30% HP gain +45% attack damage!
    if ((dungeonState_.affixes & Affix_Raging) && tick_ % 15 == 0) {
        constexpr uint64_t kRagingMod = 985000ULL;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || (id.owner != 7 && id.owner != 2)) continue;
            auto& st = registry_.get<StatsComp>(e);
            if (st.hp / std::max(1.0f, static_cast<float>(st.maxHp.value())) <= 0.30f) {
                st.attackDamage.removeBySource(kRagingMod);
                st.attackDamage.addModifier({kRagingMod, ModifierOp::Percent, 0.45, 0});
            } else {
                st.attackDamage.removeBySource(kRagingMod);
            }
        }
    }

    // 2. Volcanic Affix: marks a random player hero every 5 seconds. (P2-3)
    //    A 2s ground telegraph (CastTelegraphSnapshot) plays at that spot; leaving the ring
    //    avoids the eruption entirely, standing inside when it detonates takes fire damage.
    //    Now targets every player's heroes (co-op: owner 1 & 2), not just player 1.
    if ((dungeonState_.affixes & Affix_Volcanic) && tick_ > 0 && tick_ % 150 == 0) {
        std::vector<EntityHandle> victims;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero) victims.push_back(h);
        }
        if (!victims.empty()) {
            const EntityHandle picked = victims[static_cast<std::size_t>(
                rng_.nextInt(0, static_cast<int32_t>(victims.size()) - 1))];
            entt::entity pe = resolveEntity(picked);
            if (pe != entt::null) {
                const Vec2 pos = registry_.get<TransformComp>(pe).pos;
                PendingGroundAoe aoe;
                aoe.pos = pos;
                aoe.radius = 3.2f;
                aoe.damage = 35.0f + dungeonState_.level * 8.0f;
                aoe.targetMaxHpPct = 0.24f + static_cast<float>(std::clamp(dungeonState_.level - 1, 0, 20)) * 0.008f;
                aoe.school = DamageSchool::Fire;
                aoe.casterOwner = 7;
                aoe.totalTicks = 60; // 2.0s wind-up at 30Hz
                aoe.remainingTicks = aoe.totalTicks;
                aoe.vfxKind = "pyroblast";
                aoe.label = "火山喷发";
                pendingGroundAoes_.push_back(std::move(aoe));
                showFloatingText("火山即将喷发! 离开红圈!", pos.x, pos.y);
            }
        }
    }

    // 3. Grievous Affix (重伤): 英雄生命值低于 90% 时每秒流失 1.2% 最大生命值。
    if ((dungeonState_.affixes & Affix_Grievous) && tick_ % 30 == 0) {
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !id.isHero) continue;
            auto& st = registry_.get<StatsComp>(e);
            const float maxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
            if (st.hp < maxHp * 0.90f && st.hp > 1.0f) {
                dealDamageEx(kInvalidEntity, h, std::max(1.0f, maxHp * 0.012f),
                             DamageType::Magic, false, DamageSchool::Shadow);
            }
        }
    }

    // 4. Quaking Affix (震地): 每 20 秒在所有英雄脚下生成 2 秒预警地震，离开红圈可躲避。
    if ((dungeonState_.affixes & Affix_Quaking) && tick_ > 0 && tick_ % 600 == 0) {
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !id.isHero) continue;
            const Vec2 pos = registry_.get<TransformComp>(e).pos;
            PendingGroundAoe aoe;
            aoe.pos = pos;
            aoe.radius = 4.0f;
            aoe.damage = 40.0f + dungeonState_.level * 9.0f;
            aoe.targetMaxHpPct = 0.20f + static_cast<float>(std::clamp(dungeonState_.level - 1, 0, 20)) * 0.007f;
            aoe.school = DamageSchool::Nature;
            aoe.casterOwner = 7;
            aoe.totalTicks = 60; // 2.0s wind-up
            aoe.remainingTicks = aoe.totalTicks;
            aoe.vfxKind = "war_stomp";
            aoe.label = "震地";
            pendingGroundAoes_.push_back(std::move(aoe));
            showFloatingText("震地即将爆发! 离开红圈!", pos.x, pos.y);
        }
    }

    // 2b. Tick pending telegraphed eruptions; detonate once the wind-up reaches zero.
    for (auto it = pendingGroundAoes_.begin(); it != pendingGroundAoes_.end();) {
        if (--it->remainingTicks > 0) { ++it; continue; }
        playSpellVfx(it->vfxKind, it->pos.x, it->pos.y, static_cast<int32_t>(it->school), it->radius);
        showFloatingText(it->label + "!", it->pos.x, it->pos.y);
        std::vector<EntityHandle> hits;
        for (EntityHandle vh : getUnitsInRange(it->pos.x, it->pos.y, it->radius, -1)) {
            if (alliance_.isEnemy(it->casterOwner, getUnitOwner(vh))) hits.push_back(vh);
        }
        for (EntityHandle vh : hits) {
            float detDmg = it->damage;
            if (it->targetMaxHpPct > 0.0f) {
                if (entt::entity ve = resolveEntity(vh); ve != entt::null) {
                    const float vMaxHp = static_cast<float>(std::max(1.0, registry_.get<StatsComp>(ve).maxHp.value()));
                    detDmg = std::max(detDmg, vMaxHp * it->targetMaxHpPct);
                }
            }
            dealDamageEx(kInvalidEntity, vh, detDmg, DamageType::Magic, false, it->school);
        }
        it = pendingGroundAoes_.erase(it);
    }
}

// P1-3: full instance reset after a party wipe (was: boss-only reset, leaving dead trash dead and
// kill progress frozen). Every non-hero dungeon unit — trash, elites, boss, boss summons, NPCs —
// is despawned and re-created from the same static placements, kill progress rolls back to zero,
// and the Mythic+ clock / dead-hero altar timers are intentionally left untouched.
void SimWorld::resetDungeonAfterWipe() {
    dungeonWipeResetPending_ = false;
    if (!dungeonState_.active) return;
    // Cleared run: portal is already open, nothing to reset.
    if (dungeonState_.completed) return;

    std::vector<EntityHandle> toRemove;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.isHero) continue; // players' heroes (incl. companions) are kept; dead ones stay in deadHeroes_
        toRemove.push_back(h);
    }
    for (EntityHandle h : toRemove) removeUnit(h);

    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    pendingUnitRespawns_.clear();

    // Rebuild the whole instance's monsters/NPCs at their original spots, full HP, clean AI state.
    spawnDungeonPlacedUnits();

    // Roll back dungeon progress (enemy forces gate + boss flag) — the M+ timer is NOT reset.
    dungeonState_.killedMonsters = 0;
    dungeonState_.bossDefeated = false;

    rebuildSpatialGrid();
    updateFogOfWar();
    showHudMessage("团灭！副本已重置，重整旗鼓再战。", 3.0f);
}

void SimWorld::completeDungeonRun() {
    if (dungeonState_.completed) return;
    dungeonState_.completed = true;
    int32_t clearGold = 250 + dungeonState_.level * 120;
    addGold(1, clearGold);
    // Dungeon / Mythic+ completion awards Ironforge reputation to the player alliance.
    int32_t clearIronforgeRep = 0;
    if (bakedDb_.getFactionById(ProtoId("faction.wow.ironforge")) != nullptr) {
        switch (dungeonState_.difficulty) {
            case DungeonDifficulty::Normal:     clearIronforgeRep = 400; break;
            case DungeonDifficulty::Heroic:     clearIronforgeRep = 700; break;
            case DungeonDifficulty::Mythic:     clearIronforgeRep = 1000; break;
            case DungeonDifficulty::MythicPlus: clearIronforgeRep = 1000 + std::max(1, dungeonState_.level) * 100; break;
        }
        for (int32_t p = 1; p < 8; ++p) {
            if (p == 1 || alliance_.sharesExpAndGold(1, p)) {
                addReputation(p, "faction.wow.ironforge", clearIronforgeRep);
            }
        }
    }
    // Keystone upgrade: faster clears yield +2/+3, in-time = +1, overtime = 0.
    const int32_t keyOwner = std::clamp(keystoneOwner_, 0, 5);
    std::string keyResultMsg;
    if (dungeonState_.timed) {
        const float remain = dungeonState_.remainingSec();
        const float total = std::max(1.0f, dungeonState_.timeLimitSec);
        if (!dungeonState_.timedOut && remain > 0.0f) {
            const float ratio = remain / total;
            dungeonState_.keystoneUpgrade = ratio >= 0.40f ? 3 : (ratio >= 0.20f ? 2 : 1);
        } else {
            dungeonState_.keystoneUpgrade = 0;
        }
        // 钥石闭环：把本次升级/超时结果写回玩家钥石等级（不再只是给 UI 显示）。
        const int32_t before = std::clamp(dungeonState_.level, kMinKeystoneLevel, kMaxKeystoneLevel);
        const int32_t after = std::clamp(before + dungeonState_.keystoneUpgrade, kMinKeystoneLevel, kMaxKeystoneLevel);
        playerKeystoneLevel_[static_cast<std::size_t>(keyOwner)] = after;
        dungeonState_.keystoneLevelBefore = before;
        dungeonState_.keystoneLevelAfter = after;
        dungeonState_.keystoneDowngraded = false;
        if (dungeonState_.timedOut) {
            keyResultMsg = std::format("超时通关·钥石维持 +{}", after);
        } else if (after >= kMaxKeystoneLevel) {
            keyResultMsg = std::format("钥石 +{} → +{} (已达上限)", before, after);
        } else if (dungeonState_.keystoneUpgrade > 0) {
            keyResultMsg = std::format("钥石 +{} → +{} (+{})", before, after, dungeonState_.keystoneUpgrade);
        } else {
            keyResultMsg = std::format("超时通关·钥石维持 +{}", after);
        }
    } else if (dungeonState_.difficulty == DungeonDifficulty::Mythic) {
        // 史诗(非大秘境)难度通关：保底发放/刷新一把 +2 钥石，作为大秘境闭环的入口。
        if (getKeystoneLevel(keyOwner) < kMinKeystoneLevel) {
            playerKeystoneLevel_[static_cast<std::size_t>(keyOwner)] = kMinKeystoneLevel;
        }
        dungeonState_.keystoneLevelBefore = 0;
        dungeonState_.keystoneLevelAfter = getKeystoneLevel(keyOwner);
    }
    // Spawn the return portal in the boss room (walkable spot near bossRoomCenter) so players can exit immediately after clearing.
    const Vec2 rawPortalPos = (dungeonState_.bossRoomCenter.x > 0.5f || dungeonState_.bossRoomCenter.y > 0.5f)
        ? (dungeonState_.bossRoomCenter + Vec2{0.0f, -2.5f})
        : dungeonState_.startSpawnPos;
    const Vec2 portalPos = terrain_.findNearestWalkable(rawPortalPos, 10, nullptr);
    InteractableDef portal;
    portal.id = "dungeon.return_portal";
    portal.name = "返回出生点";
    portal.kind = InteractableKind::Waygate;
    portal.pos = portalPos;
    portal.targetPos = portalPos;
    portal.radius = 2.2f;
    interactables_.push_back(std::move(portal));
    dungeonState_.returnPortalSpawned = true;
    dungeonState_.returnPortalPos = portalPos;
    if (dungeonState_.timed) {
        if (clearIronforgeRep > 0) {
            showHudMessage(std::format("大秘境通关! {} · 赏金 +{}金 · 铁炉堡声望 +{} · 返回传送门已开启",
                                       keyResultMsg, clearGold, clearIronforgeRep), 4.0f);
        } else {
            showHudMessage(std::format("大秘境通关! {} · 赏金 +{}金 · 返回传送门已开启",
                                       keyResultMsg, clearGold), 4.0f);
        }
    } else {
        if (clearIronforgeRep > 0) {
            showFloatingText(std::format("副本通关! +{}金 +{}铁炉堡声望 +传说宝箱!", clearGold, clearIronforgeRep), portalPos.x, portalPos.y);
        } else {
            showFloatingText(std::format("副本通关! +{}金 +传说宝箱!", clearGold), portalPos.x, portalPos.y);
        }
    }
    playSpellVfx("avenging_wings", portalPos.x, portalPos.y,
                 static_cast<int32_t>(DamageSchool::Arcane), 4.5f);
}

bool SimWorld::exitDungeon() {
    if (!dungeonState_.active) return false;
    // 大秘境闭环：未通关（未完成/超时前放弃）就离场 -> 钥石降 1 级（最低 +2）。
    int32_t abandonDowngradedTo = 0;
    if (dungeonState_.timed && !dungeonState_.completed) {
        const int32_t keyOwner = std::clamp(keystoneOwner_, 0, 5);
        abandonDowngradedTo = std::max(kMinKeystoneLevel,
                                       std::clamp(dungeonState_.level, kMinKeystoneLevel, kMaxKeystoneLevel) - 1);
        playerKeystoneLevel_[static_cast<std::size_t>(keyOwner)] = abandonDowngradedTo;
    }
    if (!overworld_.valid) {
        // Entered a dungeon before any overworld backup existed: just drop dungeon state.
        dungeonState_ = DungeonRunState{};
        if (abandonDowngradedTo > 0) {
            showHudMessage(std::format("放弃大秘境：钥石降级为 +{}。", abandonDowngradedTo), 3.5f);
        }
        return false;
    }
    // 1. Keep every player's live heroes (co-op: owner 1 & 2), drop all remaining dungeon units.
    // P0-2: previously only owner==1 heroes survived exit; player 2's heroes were deleted for good.
    std::vector<EntityHandle> keptHeroes;
    std::vector<EntityHandle> toRemove;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.isHero) keptHeroes.push_back(h);
        else toRemove.push_back(h);
    }
    for (EntityHandle rh : toRemove) removeUnit(rh);
    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    groundItems_.clear();
    pendingUnitRespawns_.clear();
    deadHeroes_.clear();
    corpses_.clear();
    activeDialogue_ = ActiveDialogueSession{};
    activeCinematic_ = ActiveCinematicState{};
    pendingVisualEvents_.clear();
    flowFieldCache_.clear();
    dynamicObstacleMarkedTiles_.clear();
    ++dynamicObstacleRevision_;
    dungeonWipeResetPending_ = false;

    // 2. Restore the overworld terrain, navigation, collision, grid, fog & systems.
    terrain_ = overworld_.terrain;
    playableRect_ = (overworld_.playableRect.maxX > overworld_.playableRect.minX &&
                     overworld_.playableRect.maxY > overworld_.playableRect.minY)
                        ? overworld_.playableRect
                        : Rect{0.0f, 0.0f, terrain_.worldWidth(), terrain_.worldHeight()};
    ++terrainRevision_;
    ++terrainPathingRevision_;
    navBridgeLinks_.clear();
    navMeshDirty_ = true;
    collisionSystem_.rebuildStaticColliders(terrain_);
    spatialGrid_.configure(terrain_.worldWidth(), terrain_.worldHeight(), 4.0f);
    fogOfWar_.assign(static_cast<std::size_t>(terrain_.width() * terrain_.height()), 0);
    fogVisibleTiles_.clear();
    invalidateFogOfWarCache();
    dynamicObstacleMarkedTiles_.clear();
    hasDynamicObstacleHash_ = false;
    lastDynamicObstacleHash_ = 0;
    interactables_ = overworld_.interactables;
    creepCamps_ = overworld_.creepCamps;
    waves_ = overworld_.waves;
    aiPlayers_ = overworld_.aiPlayers;
    clock_.weather = overworld_.weather;
    setTimeOfDay(overworld_.timeOfDay);
    dungeonState_ = DungeonRunState{};

    // 3. Respawn overworld map units (skip Player 1 hero placements; heroes kept above).
    spawnPlacedUnitsFromTerrain(true);

    // 4. Teleport every surviving player's heroes directly to their map spawn point (出生点)
    //    and restore full HP/MP so exiting a completed/hearthstoned dungeon always returns cleanly to spawn.
    std::vector<int32_t> heroOwners;
    for (EntityHandle kh : keptHeroes) {
        if (auto he = resolveEntity(kh); he != entt::null) {
            const int32_t owner = registry_.get<UnitIdentityComp>(he).owner;
            if (std::find(heroOwners.begin(), heroOwners.end(), owner) == heroOwners.end()) {
                heroOwners.push_back(owner);
            }
            auto& st = registry_.get<StatsComp>(he);
            st.hp = static_cast<float>(st.maxHp.value());
            st.mana = static_cast<float>(st.maxMana.value());
            st.lastCombatTick = 0;
        }
    }
    std::sort(heroOwners.begin(), heroOwners.end());
    for (int32_t owner : heroOwners) {
        teleportPlayerHeroesHome(owner);
    }
    overworld_ = OverworldBackup{};
    rebuildSpatialGrid();
    updateFogOfWar();
    if (abandonDowngradedTo > 0) {
        showHudMessage(std::format("放弃大秘境：钥石降级为 +{}，已返回主世界出生点。", abandonDowngradedTo), 3.5f);
    } else {
        showHudMessage("已返回主世界出生点。", 2.5f);
    }
    snapshotBuffer_.publish(buildSnapshotNow());
    return true;
}

bool SimWorld::resetCurrentDungeon() {
    if (!dungeonState_.active) return false;
    const auto st = dungeonState_;
    // dungeonState_.active is still true here, so enterRandomDungeon() keeps the overworld
    // snapshot untouched and only replaces the dungeon run itself.
    return enterRandomDungeon(static_cast<int32_t>(st.theme), st.level,
                              static_cast<int32_t>(st.difficulty), st.affixes, st.seed);
}

void SimWorld::setDungeonThemeDefs(std::vector<DungeonThemeDef> defs) {
    dungeonThemeDefs_ = std::move(defs);
}

void SimWorld::setInitialWaveAndAiSystems(std::vector<WaveDef> waves, std::vector<AiPlayerDef> aiPlayers) {
    waves_ = std::move(waves);
    aiPlayers_ = std::move(aiPlayers);
    for (auto& w : waves_) {
        w.wavesSpawned = 0;
        w.timerTicks = std::max(1, static_cast<int32_t>(w.firstDelaySec * kFixedTickHz));
    }
    for (auto& ai : aiPlayers_) {
        const float diffTrain = ai.difficulty <= 0 ? 1.45f : (ai.difficulty >= 2 ? 0.70f : 1.0f);
        const float diffAttack = ai.difficulty <= 0 ? 1.35f : (ai.difficulty >= 2 ? 0.75f : 1.0f);
        ai.trainTimerTicks = std::max(1, static_cast<int32_t>(ai.trainIntervalSec * diffTrain * kFixedTickHz));
        ai.attackTimerTicks = std::max(1, static_cast<int32_t>(ai.attackIntervalSec * diffAttack * kFixedTickHz));
        ai.buildTimerTicks = std::max(1, static_cast<int32_t>(std::max(1.0f, ai.buildIntervalSec) * kFixedTickHz));
        ai.scoutTimerTicks = ai.scoutIntervalSec > 0.0f
            ? std::max(1, static_cast<int32_t>(ai.scoutIntervalSec * kFixedTickHz)) : 0;
        ai.expandTimerTicks = (!ai.expandBuilding.empty() && ai.expandIntervalSec > 0.0f)
            ? std::max(1, static_cast<int32_t>(ai.expandIntervalSec * kFixedTickHz)) : 0;
        ai.heroCastTimerTicks = ai.heroAutoCast
            ? std::max(1, static_cast<int32_t>(std::max(1.0f, ai.heroCastIntervalSec) * kFixedTickHz)) : 0;
        ai.trainIdx = 0;
        ai.buildIdx = 0;
        for (auto& r : ai.rules) r.cooldownTicks = std::max(0, static_cast<int32_t>(r.cooldownSec * kFixedTickHz));
    }
}

void SimWorld::updateWavesAndAiPlayers() {
    // 1. Scheduled Spawn Waves: spawn a group at spawnPos and attack-move to targetPos.
    for (auto& w : waves_) {
        if (w.maxWaves > 0 && w.wavesSpawned >= w.maxWaves) continue;
        if (w.timerTicks > 0) { --w.timerTicks; continue; }
        Vec2 target = w.targetPos;
        if (!w.targetRegionId.empty()) {
            for (const auto& r : terrain_.regions()) {
                if (r.id == w.targetRegionId) { target = r.bounds.center(); break; }
            }
        }
        std::vector<EntityHandle> spawned;
        for (int32_t i = 0; i < w.count; ++i) {
            float ox = rng_.nextRange(-1.4f, 1.4f);
            float oy = rng_.nextRange(-1.4f, 1.4f);
            EntityHandle h = createUnit(resolveMonsterSpawnOwner(w.owner), w.protoId,
                                        std::clamp(w.spawnPos.x + ox, 1.0f, terrain_.worldWidth() - 1.0f),
                                        std::clamp(w.spawnPos.y + oy, 1.0f, terrain_.worldHeight() - 1.0f));
            if (h.valid()) spawned.push_back(h);
        }
        for (EntityHandle h : spawned) orderAttackMoveTo(h, target.x, target.y);
        ++w.wavesSpawned;
        w.timerTicks = std::max(1, static_cast<int32_t>(w.intervalSec * kFixedTickHz));
        if (w.announce) {
            showFloatingText((w.name.empty() ? std::string("新一波敌人来袭") : w.name) + "!",
                             target.x, target.y);
        }
    }

    // 2. Computer Player Operations AI: auto-harvest, auto-train, periodic attack wave.
    for (auto& ai : aiPlayers_) {
        if (!ai.enabled || ai.player <= 0 || ai.player >= 8) continue;

        auto aiBaseCenter = [&]() {
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || !id.isStructure) continue;
                if (const auto* cc = registry_.try_get<ConstructionComp>(e); cc && !cc->complete) continue;
                return registry_.get<TransformComp>(e).pos;
            }
            return Vec2{-1.0f, -1.0f};
        };
        auto aiCompletedStructureCount = [&](std::string_view proto) {
            int32_t n = 0;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || !id.isStructure || id.protoId != ProtoId(proto)) continue;
                if (const auto* cc = registry_.try_get<ConstructionComp>(e); cc && !cc->complete) continue;
                ++n;
            }
            return n;
        };
        auto aiTryBuild = [&](const std::string& proto) {
            const auto* bp = bakedDb_.getUnitById(ProtoId(proto));
            if (!bp || !bp->isStructure) return false;
            const Vec2 center = aiBaseCenter();
            if (center.x < 0.0f) return false;
            constexpr float kRingRadii[] = {3.4f, 5.0f, 6.6f, 8.2f};
            std::vector<EntityHandle> workers;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || id.isStructure) continue;
                const auto* wc = registry_.try_get<WorkerComp>(e);
                if (wc && !wc->buildTarget.valid()) workers.push_back(h);
            }
            for (EntityHandle h : workers) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto* wc = registry_.try_get<WorkerComp>(e);
                if (!wc || wc->buildTarget.valid()) continue;
                for (float ring : kRingRadii) {
                    for (int k = 0; k < 8; ++k) {
                        const float ang = static_cast<float>(k) * 0.7853981634f;
                        if (constructBuilding(h, proto, center.x + std::cos(ang) * ring,
                                              center.y + std::sin(ang) * ring).valid()) {
                            return true;
                        }
                    }
                }
            }
            return false;
        };
        auto aiTryExpand = [&]() {
            if (ai.expandBuilding.empty()) return false;
            const auto* bp = bakedDb_.getUnitById(ProtoId(ai.expandBuilding));
            if (!bp || !bp->isStructure) return false;
            const Vec2 base = aiBaseCenter();
            if (base.x < 0.0f) return false;
            std::vector<EntityHandle> workers;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || id.isStructure) continue;
                const auto* wc = registry_.try_get<WorkerComp>(e);
                if (wc && !wc->buildTarget.valid()) workers.push_back(h);
            }
            bool built = false;
            for (EntityHandle mine : allGoldMines()) {
                entt::entity me = resolveEntity(mine);
                if (me == entt::null) continue;
                const Vec2 mp = registry_.get<TransformComp>(me).pos;
                if (Vec2::distance(mp, base) < 14.0f) continue;
                bool alreadyCovered = false;
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (id.dead || id.owner != ai.player || !id.isStructure) continue;
                    if (Vec2::distance(registry_.get<TransformComp>(e).pos, mp) < 9.0f) { alreadyCovered = true; break; }
                }
                if (alreadyCovered) continue;
                for (EntityHandle h : workers) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (id.dead || id.owner != ai.player || id.isStructure) continue;
                    const auto* wc = registry_.try_get<WorkerComp>(e);
                    if (!wc || wc->buildTarget.valid()) continue;
                    constexpr float kExpandRadii[] = {2.8f, 4.2f, 5.6f};
                    for (float ring : kExpandRadii) {
                        for (int k = 0; k < 8 && !built; ++k) {
                            const float ang = static_cast<float>(k) * 0.7853981634f;
                            if (constructBuilding(h, ai.expandBuilding, mp.x + std::cos(ang) * ring,
                                                  mp.y + std::sin(ang) * ring).valid()) {
                                built = true;
                            }
                        }
                        if (built) break;
                    }
                    if (built) break;
                }
                if (built) break;
            }
            return built;
        };

        // Build order: a real construction queue, advanced when the structure already exists.
        if (ai.buildIdx < ai.buildOrder.size() && --ai.buildTimerTicks <= 0) {
            ai.buildTimerTicks = std::max(1, static_cast<int32_t>(std::max(1.0f, ai.buildIntervalSec) * kFixedTickHz));
            const std::string& want = ai.buildOrder[ai.buildIdx];
            if (aiCompletedStructureCount(want) > 0) {
                ++ai.buildIdx;
            } else if (aiTryBuild(want)) {
                ++ai.buildIdx;
            }
        }

        // Expansion: claim a distant gold mine with a new production/eco structure.
        if (!ai.expandBuilding.empty() && ai.expandIntervalSec > 0.0f && --ai.expandTimerTicks <= 0) {
            ai.expandTimerTicks = std::max(1, static_cast<int32_t>(ai.expandIntervalSec * kFixedTickHz));
            aiTryExpand();
        }

        // Hero ability usage: cast the first ready slot at the nearest enemy in range.
        if (ai.heroAutoCast && ai.heroCastTimerTicks > 0 && --ai.heroCastTimerTicks <= 0) {
            ai.heroCastTimerTicks = std::max(1, static_cast<int32_t>(std::max(1.0f, ai.heroCastIntervalSec) * kFixedTickHz));
            std::vector<EntityHandle> heroes;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity he = resolveEntity(h);
                if (he == entt::null) continue;
                const auto& hid = registry_.get<UnitIdentityComp>(he);
                if (!hid.dead && hid.owner == ai.player && hid.isHero) heroes.push_back(h);
            }
            for (EntityHandle h : heroes) {
                entt::entity he = resolveEntity(h);
                if (he == entt::null) continue;
                const auto* book = registry_.try_get<AbilityBookComp>(he);
                if (!book || book->slots.empty()) continue;
                int32_t readySlot = -1;
                for (int32_t si = 0; si < static_cast<int32_t>(book->slots.size()); ++si) {
                    if (book->slots[static_cast<std::size_t>(si)].cooldownTicks <= 0 &&
                        !book->slots[static_cast<std::size_t>(si)].abilityId.empty()) {
                        readySlot = si;
                        break;
                    }
                }
                if (readySlot < 0) continue;
                const Vec2 hp = registry_.get<TransformComp>(he).pos;
                Vec2 bestPos{-1.0f, -1.0f};
                float bestD = 12.0f;
                for (EntityHandle eh : liveHandlesSnapshot()) {
                    entt::entity ee = resolveEntity(eh);
                    if (ee == entt::null) continue;
                    const auto& eid = registry_.get<UnitIdentityComp>(ee);
                    if (eid.dead || eid.owner == ai.player) continue;
                    const Vec2 ep = registry_.get<TransformComp>(ee).pos;
                    const float d = Vec2::distance(hp, ep);
                    if (d < bestD) { bestD = d; bestPos = ep; }
                }
                if (bestPos.x >= 0.0f) castAbilitySlot(h, readySlot, bestPos.x, bestPos.y);
            }
        }

        // Deterministic weighted composition schedule. Weights are expanded to a fixed
// repeating sequence (weight * 10, min 1 slot, max 12 slots per unit) so that
// replays and tests never depend on random rolls.
        auto nextTrainUnit = [](const AiPlayerDef& a) -> std::string {
            if (a.composition.empty()) {
                if (a.trainOrder.empty()) return {};
                return a.trainOrder[a.trainIdx % a.trainOrder.size()];
            }
            std::vector<std::string> schedule;
            schedule.reserve(32);
            for (const auto& cw : a.composition) {
                if (cw.unit.empty() || cw.weight <= 0.0f) continue;
                const int32_t slots = std::clamp(static_cast<int32_t>(std::lround(cw.weight * 10.0f)), 1, 12);
                for (int32_t i = 0; i < slots && schedule.size() < 96; ++i) schedule.push_back(cw.unit);
            }
            if (schedule.empty()) {
                if (a.trainOrder.empty()) return {};
                return a.trainOrder[a.trainIdx % a.trainOrder.size()];
            }
            return schedule[a.trainIdx % schedule.size()];
        };

        if (--ai.trainTimerTicks <= 0) {
            ai.trainTimerTicks = std::max(1, static_cast<int32_t>(ai.trainIntervalSec * kFixedTickHz));
            int32_t combatCount = 0;
            int32_t unitCap = ai.maxCombatUnits;
            if (ai.difficulty <= 0) unitCap = std::max(1, static_cast<int32_t>(unitCap * 0.75f));
            else if (ai.difficulty >= 2) unitCap = std::max(1, static_cast<int32_t>(unitCap * 1.25f));
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player) continue;
                if (!id.isStructure && !registry_.all_of<WorkerComp>(e)) ++combatCount;
            }
            if (combatCount < unitCap) {
                // Round-robin order, train from the first production building with queue space.
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null || !registry_.all_of<ProductionComp>(e)) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (id.dead || id.owner != ai.player) continue;
                    if (registry_.get<ProductionComp>(e).queue.size() >= 3) continue;
                    const std::string want = nextTrainUnit(ai);
                    if (!want.empty() && trainUnit(h, want)) {
                        ++ai.trainIdx;
                        break;
                    }
                }
            }
        }

        if (ai.retreatHpPct > 0.0f && tick_ % 30 == 0) {
            const Vec2 base = aiBaseCenter();
            if (base.x >= 0.0f) {
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (id.dead || id.owner != ai.player || id.isStructure || id.isHero) continue;
                    if (registry_.all_of<WorkerComp>(e)) continue;
                    const auto& st = registry_.get<StatsComp>(e);
                    const float maxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
                    if (st.hp / maxHp <= ai.retreatHpPct) orderMoveTo(h, base.x, base.y);
                }
            }
        }

        if (--ai.attackTimerTicks <= 0) {
            ai.attackTimerTicks = std::max(1, static_cast<int32_t>(ai.attackIntervalSec * kFixedTickHz));
            std::vector<EntityHandle> attackers;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || id.isStructure) continue;
                if (registry_.all_of<WorkerComp>(e)) continue;
                attackers.push_back(h);
            }
            for (EntityHandle h : attackers) orderAttackMoveTo(h, ai.attackTargetPos.x, ai.attackTargetPos.y);
            if (!attackers.empty()) showFloatingText("电脑玩家发起进攻!", ai.attackTargetPos.x, ai.attackTargetPos.y);
        }

        if (ai.scoutTimerTicks > 0 && --ai.scoutTimerTicks <= 0) {
            ai.scoutTimerTicks = std::max(1, static_cast<int32_t>(ai.scoutIntervalSec * kFixedTickHz));
            EntityHandle scout = kInvalidEntity;
            for (EntityHandle h : liveHandlesSnapshot()) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& id = registry_.get<UnitIdentityComp>(e);
                if (id.dead || id.owner != ai.player || id.isStructure || id.isHero) continue;
                if (registry_.all_of<WorkerComp>(e)) continue;
                if (const auto* ord = registry_.try_get<OrderComp>(e); ord && ord->kind != OrderKind::Idle) continue;
                scout = h;
                break;
            }
            if (scout.valid()) {
                orderAttackMoveTo(scout, ai.attackTargetPos.x, ai.attackTargetPos.y);
                showFloatingText("电脑玩家派出侦查单位", ai.attackTargetPos.x, ai.attackTargetPos.y);
            }
        }

        // 3. Visual AI rules: condition -> action, one rule may fire per cooldown expiry.
        if (!ai.rules.empty()) {
            auto countCombatUnits = [&]() {
                int32_t n = 0;
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (!id.dead && id.owner == ai.player && !id.isStructure && !registry_.all_of<WorkerComp>(e)) ++n;
                }
                return n;
            };
            auto playerHeroLevel = [&]() {
                int32_t lv = 0;
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (!id.dead && id.isHero && id.owner == ai.player) lv = std::max(lv, getHeroLevel(h));
                }
                return lv;
            };
            auto enemyNearBase = [&]() {
                std::vector<Vec2> bases;
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (!id.dead && id.owner == ai.player && id.isStructure) bases.push_back(registry_.get<TransformComp>(e).pos);
                }
                if (bases.empty()) return false;
                for (EntityHandle h : liveHandlesSnapshot()) {
                    entt::entity e = resolveEntity(h);
                    if (e == entt::null) continue;
                    const auto& id = registry_.get<UnitIdentityComp>(e);
                    if (id.dead || id.owner == ai.player) continue;
                    const Vec2 p = registry_.get<TransformComp>(e).pos;
                    for (const Vec2& b : bases) if (Vec2::distance(p, b) <= 14.0f) return true;
                }
                return false;
            };
            for (auto& rule : ai.rules) {
                if (!rule.enabled) continue;
                if (rule.cooldownTicks > 0) { --rule.cooldownTicks; continue; }
                bool pass = false;
                switch (rule.condition) {
                case AiConditionKind::Always: pass = true; break;
                case AiConditionKind::GoldAtLeast: pass = getGold(ai.player) >= static_cast<int32_t>(rule.threshold); break;
                case AiConditionKind::LumberAtLeast: pass = getLumber(ai.player) >= static_cast<int32_t>(rule.threshold); break;
                case AiConditionKind::CombatUnitsAtLeast: pass = countCombatUnits() >= static_cast<int32_t>(rule.threshold); break;
                case AiConditionKind::HeroLevelAtLeast: pass = playerHeroLevel() >= static_cast<int32_t>(rule.threshold); break;
                case AiConditionKind::EnemyNearBase: pass = enemyNearBase(); break;
                }
                if (!pass) continue;
                bool acted = false;
                switch (rule.action) {
                case AiActionKind::TrainUnit:
                    if (!rule.param.empty()) {
                        for (EntityHandle h : liveHandlesSnapshot()) {
                            entt::entity e = resolveEntity(h);
                            if (e == entt::null || !registry_.all_of<ProductionComp>(e)) continue;
                            const auto& id = registry_.get<UnitIdentityComp>(e);
                            if (id.dead || id.owner != ai.player) continue;
                            if (registry_.get<ProductionComp>(e).queue.size() >= 3) continue;
                            if (trainUnit(h, rule.param)) { acted = true; break; }
                        }
                    }
                    break;
                case AiActionKind::AttackMove: {
                    std::vector<EntityHandle> attackers;
                    for (EntityHandle h : liveHandlesSnapshot()) {
                        entt::entity e = resolveEntity(h);
                        if (e == entt::null) continue;
                        const auto& id = registry_.get<UnitIdentityComp>(e);
                        if (id.dead || id.owner != ai.player || id.isStructure || registry_.all_of<WorkerComp>(e)) continue;
                        attackers.push_back(h);
                    }
                    for (EntityHandle h : attackers) orderAttackMoveTo(h, rule.target.x, rule.target.y);
                    acted = !attackers.empty();
                    break;
                }
                case AiActionKind::ResearchUpgrade:
                    if (!rule.param.empty()) acted = researchUpgrade(ai.player, rule.param);
                    break;
                case AiActionKind::SetAttackTarget:
                    ai.attackTargetPos = rule.target;
                    acted = true;
                    break;
                case AiActionKind::BuildStructure: {
                    if (rule.param.empty()) break;
                    acted = aiTryBuild(rule.param);
                    break;
                }
                }
                if (acted) rule.cooldownTicks = std::max(1, static_cast<int32_t>(rule.cooldownSec * kFixedTickHz));
            }
        }
    }
}

bool SimWorld::learnAdditionalAbility(EntityHandle h, std::string_view abilityId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<AbilityBookComp>(e)) return false;
    const auto* ab = bakedDb_.getAbilityById(ProtoId(abilityId));
    if (!ab) return false;
    auto& book = registry_.get<AbilityBookComp>(e);
    for (const auto& s : book.slots) if (s.abilityId == ab->idStr) return false;
    book.slots.push_back({ab->idStr, 1, 0});
    return true;
}

} // namespace wce
