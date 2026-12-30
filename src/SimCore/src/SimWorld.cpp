#include "SimCore/SimWorld.hpp"
#include "SimCore/ItemAffixes.hpp"
#include "CoreBase/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <format>

namespace wce {

namespace {
// Max body turn speed (rad/s). Movement/chase facing is rate-limited so units pivot instead of snapping.
constexpr float kTurnRateRadPerSec = 12.0f;
// P1-2: Boss enrage ("war drums") must not tick out mid-fight — it lasts until the encounter resets
// (leash return / dungeon wipe reset strips the buff explicitly via removeBuff).
constexpr float kBossEnrageDurationSec = 3600.0f;
} // namespace

SimWorld::SimWorld() = default;
SimWorld::~SimWorld() = default;

bool SimWorld::initialize(BakedObjectDB bakedDb, TerrainMap terrain, uint64_t rngSeed, const SandboxConfig& sandboxCfg) {
    bakedDb_ = std::move(bakedDb);
    bakedDb_.rebuildIndices();
    terrain_ = std::move(terrain);
    terrain_.rebuildWalkabilityFromCliffs();
    navBridgeLinks_.clear();
    navMeshDirty_ = true;
    collisionSystem_.rebuildStaticColliders(terrain_);
    playableRect_ = Rect{0.0f, 0.0f, terrain_.worldWidth(), terrain_.worldHeight()};

    rng_.reseed(rngSeed);
    procRng_.reseed(rngSeed ^ 0x9E3779B97F4A7C15ULL);
    lootAffixRng_.reseed(rngSeed ^ 0xD1B54A32D192ED03ULL);
    registry_.clear();
    slots_.clear();
    freeSlots_.clear();
    liveHandles_.clear();
    projectiles_.clear();
    groundZones_.clear();
    pendingGroundAoes_.clear();
    groundItems_.clear();
    deadHeroes_.clear();
    corpses_.clear();
    deferredEvents_.clear();
    pendingVisualEvents_.clear();
    pendingCommands_.clear();
    playerScores_.fill(0);
    playerGold_.fill(0);
    playerLumber_.fill(0);
    playerKeystoneLevel_.fill(kMinKeystoneLevel); // 初始钥石 +2
    keystoneOwner_ = 1;
    for (auto& m : playerUpgrades_) m.clear();
    playerGold_[1] = rules_.startingGold;
    playerLumber_[1] = rules_.startingLumber;
    playerStartPos_.fill({});
    hasPlayerStartPos_.fill(false);
    playerHandicapPct_.fill(100);
    playerRace_.fill("human");
    activeCinematic_ = ActiveCinematicState{};
    alliance_.resetDefault();
    clock_ = WorldClockState{};
    prevWasNight_ = clock_.isNight();
    activeDialogue_ = ActiveDialogueSession{};
    pendingUnitRespawns_.clear();
    dungeonState_ = DungeonRunState{};
    pvpDuel_ = PvpDuelRecord{};
    pvpMatch_ = PvpMatchState{};
    pvpProfiles_.fill(PvpPlayerProfile{});
    for (auto& v : pvpPendingRewardItems_) v.clear();
    pvpHeroBackups_.clear();
    pvpHasAllianceBackup_ = false;
    pvpBotThinkTimer_ = 0;
    overworld_ = OverworldBackup{};
    outcome_ = MapOutcome::Ongoing;
    outcomeReason_.clear();
    dungeonWipeResetPending_ = false;
    dungeonExitPending_ = false;
    coopPartySize_ = 1;            // P1: 5 人合作队伍默认关闭（联机大厅发 SetCoopParty 开启）
    lastPartyScaleHeroCount_ = -1; // P1: 首帧按实际英雄数重新平衡怪物
    creepUpgradeTier_ = 0;
    hearthstoneCooldownTicks_.fill(0);
    creepUpgradeTimerTicks_ = rules_.creepUpgradeIntervalSec * kFixedTickHz;
    heroAutoAI_.fill(false);
    lastAutoRepairTick_.fill(0);
    heroAutoAITimer_.fill(0);
    heroAutoAICalmTicks_.fill(0);
    companionAITimer_.fill(0);
    heroAutoAIDungeonCounter_ = 0;
    // Match-scoped systems from a previous run must not leak into the new world.
    interactables_.clear();
    creepCamps_.clear();
    waves_.clear();
    aiPlayers_.clear();
    quests_.clear();
    usedDialogueChoices_.clear();
    suppressQuestProgress_ = false;
    dialogues_.clear();
    cinematics_.clear();
    customUiWidgets_.clear();
    trackedQuestId_.clear();
    combatLog_.clear();
    activeCinematic_ = ActiveCinematicState{};
    flowFieldCache_.clear();
    dynamicObstacleMarkedTiles_.clear();
    ++terrainRevision_;
    ++terrainPathingRevision_;
    ++dynamicObstacleRevision_;

    recordedReplay_ = ReplayLog{};
    recordedReplay_.seed = rngSeed;
    playbackMode_ = false;
    playbackCursor_ = 0;

    tick_ = 0;
    started_ = false;
    multiplayerSession_ = false;
    cheatGodMode_.fill(false);
    cheatNoCooldown_.fill(false);
    cheatRevealMap_ = false;
    lastCheatFeedback_.clear();
    nextProjectileId_ = 1;
    nextGroundItemId_ = 1;
    nextItemInstId_ = 100000;
    nextTalentModId_ = 200000;
    nextSetModId_ = 300000;
    nextEnchantModId_ = 400000;
    procCooldowns_.clear();
    nextBuffInstanceId_ = 1;
    lastTickCollisionCount_ = 0;

    spatialGrid_.configure(terrain_.worldWidth(), terrain_.worldHeight(), 4.0f);
    fogOfWar_.assign(static_cast<std::size_t>(terrain_.width() * terrain_.height()), 64);
    fogVisibleTiles_.clear();
    invalidateFogOfWarCache();
    dynamicObstacleMarkedTiles_.clear();
    hasDynamicObstacleHash_ = false;
    lastDynamicObstacleHash_ = 0;

    if (!vm_.initialize(this, sandboxCfg)) {
        return false;
    }
    return true;
}

bool SimWorld::loadScriptSource(std::string_view luaSource, std::string_view chunkName, SourceMap sourceMap, std::string* outError) {
    if (!sourceMap.entries().empty()) {
        vm_.setSourceMap(std::move(sourceMap));
    }
    return vm_.executeScript(luaSource, chunkName, outError);
}

bool SimWorld::loadScriptBytecode(std::span<const uint8_t> bytecode, std::string_view chunkName, SourceMap sourceMap, std::string* outError) {
    vm_.setSourceMap(std::move(sourceMap));
    return vm_.executeBytecode(bytecode, chunkName, outError);
}

void SimWorld::applyUnitPlacementOverrides(EntityHandle h, const UnitPlacement& up) {
    if (up.scale <= 0.01f && up.skinModelKind.empty() && up.teamColorHex.empty() &&
        up.collisionRadius <= 0.01f && up.startLevel <= 1) return;
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
    if (up.scale > 0.01f) meta.visualScaleOverride = up.scale;
    if (!up.skinModelKind.empty()) meta.skinModelKind = up.skinModelKind;
    if (!up.teamColorHex.empty()) {
        meta.teamColorHex = up.teamColorHex;
        if (up.teamColorHex == "team") {
            // Warcraft-style team color palette keyed by owner slot
            static constexpr Color4 kTeamColors[8] = {
                {0.50f, 0.50f, 0.50f, 1.0f}, {0.20f, 0.45f, 0.95f, 1.0f}, {0.85f, 0.25f, 0.22f, 1.0f},
                {0.20f, 0.68f, 0.85f, 1.0f}, {0.42f, 0.20f, 0.78f, 1.0f}, {0.95f, 0.82f, 0.25f, 1.0f},
                {0.90f, 0.48f, 0.15f, 1.0f}, {0.25f, 0.72f, 0.32f, 1.0f},
            };
            meta.tintOverride = kTeamColors[std::clamp(registry_.get<UnitIdentityComp>(e).owner, 0, 7)];
            meta.hasTintOverride = true;
        } else if (up.teamColorHex[0] == '#' && up.teamColorHex.size() >= 7) {
            auto hexByte = [](std::string_view sv) -> float {
                int v = 0;
                for (char c : sv) {
                    v *= 16;
                    if (c >= '0' && c <= '9') v += c - '0';
                    else if (c >= 'a' && c <= 'f') v += c - 'a' + 10;
                    else if (c >= 'A' && c <= 'F') v += c - 'A' + 10;
                }
                return static_cast<float>(v) / 255.0f;
            };
            const std::string_view hex(up.teamColorHex);
            meta.tintOverride = {hexByte(hex.substr(1, 2)), hexByte(hex.substr(3, 2)), hexByte(hex.substr(5, 2)), 1.0f};
            meta.hasTintOverride = true;
        }
    }
    if (up.collisionRadius > 0.01f) {
        meta.collisionRadiusOverride = up.collisionRadius;
        registry_.get<TransformComp>(e).radius = up.collisionRadius;
    }
    if (up.startLevel > 1 && !registry_.get<UnitIdentityComp>(e).isHero) {
        auto& uid = registry_.get<UnitIdentityComp>(e);
        uid.unitLevel = std::min(up.startLevel, maxMonsterLevelForRank(uid.unitRank));
        applyCreepUpgradeToUnit(e);
    }
}

void SimWorld::spawnPlacedUnitsFromTerrain(bool skipPlayerHeroes) {
    for (const auto& up : terrain_.unitPlacements()) {
        // P1: 跳过任意玩家槽位（1..6）摆放的英雄占位，保留已上场的各玩家英雄。
        if (skipPlayerHeroes && up.owner >= 1 && up.owner <= 6) {
            const auto* placedProto = bakedDb_.getUnitById(ProtoId(up.protoId));
            if (placedProto && placedProto->isHero) continue;
        }
        // P1: 联机合作模式下，作者以玩家槽位 owner 2..N 投放的怪物改归 owner 7。
        EntityHandle h = createUnit(resolveMonsterSpawnOwner(up.owner), up.protoId, up.x, up.y);
        if (auto e = resolveEntity(h); e != entt::null) {
            registry_.get<TransformComp>(e).facing = up.facing;
            registry_.get<TransformComp>(e).visualPitch = up.pitch;
            registry_.get<TransformComp>(e).visualRoll = up.roll;
            applyUnitPlacementOverrides(h, up);
            if (!up.instanceTag.empty()) {
                registry_.get<UnitIdentityComp>(e).instanceTag = up.instanceTag;
            }
            // Apply per-instance RPG overrides (level, starter items, custom loot, respawn, dialogue/quest NPC, patrol)
            if (up.startLevel > 1 && registry_.all_of<HeroProgressComp>(e)) {
                int32_t lv = std::clamp(up.startLevel, 1, rules_.heroMaxLevel);
                while (getHeroLevel(h) < lv) {
                    const auto& hpComp = registry_.get<HeroProgressComp>(e);
                    addHeroExpRaw(h, std::max(1, hpComp.expToNext - hpComp.exp), rules_.heroMaxLevel);
                }
            }
            if (!up.startItemsCsv.empty()) {
                std::size_t p = 0;
                while (p < up.startItemsCsv.size()) {
                    auto c = up.startItemsCsv.find(',', p);
                    std::string tok = up.startItemsCsv.substr(p, c == std::string::npos ? std::string::npos : c - p);
                    if (!tok.empty()) giveItem(h, tok);
                    if (c == std::string::npos) break;
                    p = c + 1;
                }
            }
            if (!up.overrideLootTable.empty() || up.respawnSec > 0.0f || !up.dialogueId.empty() ||
                !up.questGiverId.empty() || !up.patrolWaypoints.empty() || up.lootChanceMult != 1.0f) {
                auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
                meta.overrideLootTable = up.overrideLootTable;
                meta.lootChanceMult = up.lootChanceMult;
                meta.respawnSec = up.respawnSec;
                meta.spawnPos = {up.x, up.y};
                meta.spawnFacing = up.facing;
                meta.spawnPitch = up.pitch;
                meta.spawnRoll = up.roll;
                meta.startLevel = up.startLevel;
                meta.patrolWaypoints = up.patrolWaypoints;
                meta.dialogueId = up.dialogueId;
                meta.questGiverId = up.questGiverId;
            }
            if (registry_.all_of<MonsterAIComp>(e)) {
                auto& ai = registry_.get<MonsterAIComp>(e);
                ai.homePos = {up.x, up.y};
                if (!up.aiScript.empty()) {
                    ai.aiScript = up.aiScript;
                }
                if (!up.patrolWaypoints.empty()) {
                    ai.profile = AIProfile::GuardLeash;
                    ai.patrolWaypoints = up.patrolWaypoints;
                } else if (up.respawnSec > 0.0f && (up.owner == 2 || up.owner == 7) &&
                           ai.profile == AIProfile::LaneAttacker) {
                    // Wild respawnable guards should leash back to camp instead of idling with LaneAttacker
                    ai.profile = AIProfile::GuardLeash;
                }
            }
        }
    }

}

void SimWorld::startGame() {
    campaignAdvanceRequested_ = false;
    if (started_) return;
    started_ = true;

    static constexpr const char* kFixedRaces[4] = {"human", "orc", "undead", "nightelf"};
    for (int32_t p = 1; p <= 8; ++p) {
        auto& r = playerRace_[static_cast<std::size_t>(p)];
        if (r == "random") {
            r = kFixedRaces[std::clamp(rng_.nextInt(0, 3), 0, 3)];
        }
    }

    spawnPlacedUnitsFromTerrain(false);
    for (const auto& ip : terrain_.items()) {
        if (!ip.protoId.empty()) {
            spawnGroundItem(ip.protoId, ip.x, ip.y);
        }
    }

    // Snapshot the victory-condition baselines: a map with no boss / enemy base must never auto-win.
    victoryBossTotal_ = 0;
    victoryEnemyBaseTotal_ = 0;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.isHero || isPvEPlayerSideOwner(id.owner)) continue;
        if (isBossImmuneToCc(e)) ++victoryBossTotal_;
        if (id.isStructure && id.owner != 7) ++victoryEnemyBaseTotal_;
    }

    EventContext initCtx;
    initCtx.eventName = "OnMapInit";
    // Queue OnMapInit ahead of pre-placed OnUnitSpawned/OnUnitEnterRegion events so it always fires on Tick 1.
    deferredEvents_.push_front({"OnMapInit", "", initCtx});

    rebuildSpatialGrid();
    updateFogOfWar();
    {
        auto slot = snapshotBuffer_.acquireWriteSlot();
        buildSnapshotInto(*slot);
        snapshotBuffer_.publish(std::move(slot));
    }
}

void SimWorld::enqueueCommand(SimCommand cmd) {
    if (cmd.tick < tick_) cmd.tick = tick_;
    // Enqueued mid-tick: live mode cannot run it until the next tick, so stamp it with tick_+1
    // to keep playback (which replays by recorded tick) aligned with live execution.
    if (inStepTick_ && cmd.tick <= tick_) cmd.tick = tick_ + 1;
    pendingCommands_.push_back(cmd);
    if (!playbackMode_) {
        // Playback consumes the log with one forward cursor, so keep it tick-sorted (stable: same-tick
        // commands keep enqueue order).
        auto pos = recordedReplay_.commands.end();
        while (pos != recordedReplay_.commands.begin() && std::prev(pos)->tick > cmd.tick) --pos;
        recordedReplay_.commands.insert(pos, std::move(cmd));
    }
}

void SimWorld::loadReplayForPlayback(const ReplayLog& replay) {
    recordedReplay_ = replay;
    playbackMode_ = true;
    playbackCursor_ = 0;
    pendingCommands_.clear();
}

entt::entity SimWorld::resolveEntity(EntityHandle h) const noexcept {
    if (!h.valid() || h.index >= slots_.size()) return entt::null;
    const auto& s = slots_[h.index];
    if (!s.alive || s.generation != h.generation) return entt::null;
    return s.entity;
}

EntityHandle SimWorld::allocateHandle(entt::entity e) {
    uint32_t idx = 0;
    if (!freeSlots_.empty()) {
        idx = freeSlots_.back();
        freeSlots_.pop_back();
        slots_[idx].entity = e;
        slots_[idx].alive = true;
    } else {
        idx = static_cast<uint32_t>(slots_.size());
        slots_.push_back({1, e, true});
    }
    EntityHandle h{idx, slots_[idx].generation};
    auto pos = std::lower_bound(liveHandles_.begin(), liveHandles_.end(), h,
                                [](EntityHandle a, EntityHandle b) { return a.index < b.index; });
    liveHandles_.insert(pos, h);
    return h;
}

void SimWorld::releaseHandle(EntityHandle h) {
    if (!h.valid() || h.index >= slots_.size()) return;
    auto& s = slots_[h.index];
    if (!s.alive || s.generation != h.generation) return;
    s.alive = false;
    s.entity = entt::null;
    s.generation = (s.generation == UINT32_MAX) ? 1 : (s.generation + 1);
    freeSlots_.push_back(h.index);
    liveHandles_.erase(std::remove(liveHandles_.begin(), liveHandles_.end(), h), liveHandles_.end());
}

void SimWorld::ensureTalentSpecCache(const TalentTreeComp& tree) const {
    if (!tree.specCacheDirty) return;
    tree.cachedDominantBranch.clear();
    tree.cachedDominantBranchAllPts = 0;
    if (!tree.ranks.empty()) {
        // Small fixed-count branch tally (at most ~3-4 branches per class -> flat vector avoids heap hash map).
        std::vector<std::pair<std::string_view, int32_t>> byBranch;
        byBranch.reserve(4);
        for (const auto& [tid, rk] : tree.ranks) {
            if (rk <= 0) continue;
            const auto* tp = bakedDb_.getTalentById(ProtoId(tid));
            if (!tp || tp->classRestriction.empty() || tp->branch.empty()) continue;
            bool found = false;
            for (auto& [b, pts] : byBranch) {
                if (b == tp->branch) { pts += rk; found = true; break; }
            }
            if (!found) byBranch.emplace_back(tp->branch, rk);
        }
        std::string_view best;
        int32_t bestPts = 0;
        for (const auto& [b, pts] : byBranch) {
            if (pts > bestPts || (pts == bestPts && pts > 0 && b < best)) {
                best = b;
                bestPts = pts;
            }
        }
        if (!best.empty()) {
            tree.cachedDominantBranch = std::string(best);
            int32_t allPts = 0;
            std::string_view heroClass;
            for (const auto& [tid, rk] : tree.ranks) {
                if (rk <= 0) continue;
                const auto* tp = bakedDb_.getTalentById(ProtoId(tid));
                if (!tp) continue;
                if (heroClass.empty() && !tp->classRestriction.empty()) heroClass = tp->classRestriction;
                if (tp->branch == tree.cachedDominantBranch) allPts += rk;
            }
            tree.cachedDominantBranchAllPts = allPts;
            // Spec heal multiplier is data, not code: the branch-root talent carries
            // spec_heal_mult (default 1.0).
            for (const auto& tp : bakedDb_.talents()) {
                if (tp.branch != tree.cachedDominantBranch) continue;
                if (!heroClass.empty() && tp.classRestriction != heroClass) continue;
                if (tp.specHealMult != 1.0f) tree.cachedSpecHealMult = tp.specHealMult;
            }
        }
    }
    tree.specCacheDirty = false;
}

std::string_view SimWorld::dominantTalentBranchView(entt::entity e) const {
    if (e == entt::null) return {};
    const auto* tree = registry_.try_get<TalentTreeComp>(e);
    if (!tree) return {};
    ensureTalentSpecCache(*tree);
    return tree->cachedDominantBranch;
}

std::string SimWorld::dominantTalentBranchFor(EntityHandle h) const {
    return std::string(dominantTalentBranchView(resolveEntity(h)));
}

std::string SimWorld::dominantTalentBranch(entt::entity e) const {
    return std::string(dominantTalentBranchView(e));
}

CompanionRole SimWorld::heroSpecRole(entt::entity e) const {
    if (e == entt::null || !registry_.all_of<UnitIdentityComp>(e)) return CompanionRole::MeleeDps;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    const std::string_view br = dominantTalentBranchView(e);
    if (br.empty()) return CompanionRoleForClass(id.heroClass);
    if (id.heroClass == HeroClass::Warrior || id.heroClass == HeroClass::Paladin) {
        if (br == "防护") return CompanionRole::Tank;
        if (br == "神圣") return CompanionRole::Healer;
        return CompanionRole::MeleeDps; // 武器 / 狂怒 / 惩戒
    }
    if (id.heroClass == HeroClass::Druid) {
        if (br == "恢复") return CompanionRole::Healer;
        if (br == "野性") return CompanionRole::MeleeDps;
        return CompanionRole::RangedDps; // 平衡
    }
    if (id.heroClass == HeroClass::Shaman) {
        if (br == "恢复") return CompanionRole::Healer;
        if (br == "增强") return CompanionRole::MeleeDps;
        return CompanionRole::RangedDps; // 元素
    }
    if (id.heroClass == HeroClass::Priest) {
        if (br == "神圣" || br == "戒律") return CompanionRole::Healer;
        return CompanionRole::RangedDps; // 暗影
    }
    return CompanionRoleForClass(id.heroClass);
}

float SimWorld::heroSpecHealMult(entt::entity e) const {
    if (e == entt::null) return 1.0f;
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    if (!id || !id->isHero) return 1.0f;
    const auto* tree = registry_.try_get<TalentTreeComp>(e);
    if (!tree) return 1.0f;
    ensureTalentSpecCache(*tree);
    // Per-spec values live on the branch-root talent (spec_heal_mult) in the schema.
    return tree->cachedSpecHealMult;
}

void SimWorld::recomputeDerivedAttributes(entt::entity e) {
    auto& id = registry_.get<UnitIdentityComp>(e);
    auto& st = registry_.get<StatsComp>(e);
    if (!id.isHero) return;
    const bool isPureCaster = (st.primaryAttr == "int") &&
                              (id.heroClass == HeroClass::Mage ||
                               id.heroClass == HeroClass::Warlock ||
                               id.heroClass == HeroClass::Priest);
    // Pure cloth casters (Mage/Warlock/Priest) use a WoW wand-compromise auto-attack model:
    // skip swing-speed DPS amplification and scale lightly off Intellect so auto-attacks stay
    // a modest filler rather than rivaling physical classes.
    st.normalizeAttackDamageDps = !isPureCaster;

    double sta = std::max(0.0, st.stamina.value());
    double str = std::max(0.0, st.strength.value());
    double agi = std::max(0.0, st.agility.value());
    double intel = std::max(0.0, st.intelligence.value());
    double spi = std::max(0.0, st.spirit.value());

    double primaryVal = str;
    if (st.primaryAttr == "agi") primaryVal = agi;
    else if (st.primaryAttr == "int") primaryVal = intel;

    double oldMaxHp = std::max(1.0, st.maxHp.value());
    double oldMaxMp = std::max(1.0, st.maxMana.value());

    // Classic WoW / WC3 5-Attribute Derived Formulas:
    // - Stamina (耐力): primary MaxHP (+15 HP/STA) + slight STR fortitude (+5 HP/STR)
    // - Strength (力量): melee Attack Power (+1.2 primary / +0.35 off) & Block Value
    // - Agility (敏捷): Armor (+0.25/AGI), Physical Crit (+0.12%/AGI), Dodge (+0.15%/AGI), Attack Speed
    // - Intellect (智力): MaxMana (+15/INT), Spell Damage (+1.5/INT primary), Spell Crit (+0.04%/INT)
    // - Spirit (精神): HP/Mana Regeneration (in updateRegenAndCooldowns) & minor Magic Resist (+0.04%/SPI)
    st.maxHp.setBase(st.baseHpProto + sta * 15.0 + str * 5.0);
    if (st.resourceType == ResourceType::Mana) {
        st.maxMana.setBase(st.baseManaProto + intel * 15.0);
    } else {
        // Rage (Warrior), Energy (Rogue), and Focus (Hunter) use a fixed 0..100 cap!
        st.maxMana.setBase(100.0);
    }
    st.armor.setBase(st.baseArmorProto + agi * 0.25);
    st.dodgeChance.setBase(std::clamp(st.baseDodgeProto + agi * 0.0012, 0.0, 0.55));
    // Balanced crit derivation: AGI +0.05%/pt, INT +0.04%/pt so end-game crit lands cleanly around 28%~45%
    st.critChance.setBase(std::clamp(st.baseCritProto + agi * 0.0005 + intel * 0.0004, 0.0, 0.45));
    // Keep base Spell Power multiplier at 1.0 (talents/buffs/upgrades add on top).
    // Intellect already scales flat Spell Damage below; multiplying by (1 + INT*0.005) caused
    // quadratic caster scaling at Lv.60 endgame gear.
    st.spellPower.setBase(1.0);
    const double baseAp = (st.primaryAttr == "str") ? (str * 2.0 + agi * 1.0)
                        : (st.primaryAttr == "agi") ? (agi * 2.0 + str * 1.0)
                                                    : (str * 1.0 + agi * 0.5);
    const double baseSpellDmg = (st.primaryAttr == "int") ? (intel * 1.5 + spi * 0.6)
                                                          : (intel * 1.0 + spi * 0.4);
    st.attackPower.setBase(baseAp);
    st.spellDamage.setBase(baseSpellDmg);
    if (isPureCaster) {
        st.attackDamage.setBase(st.baseDamageProto + intel * 0.20);
    } else {
        st.attackDamage.setBase(st.baseDamageProto + primaryVal * 1.2 + (st.primaryAttr != "str" ? str * 0.35 : 0.0));
    }
    // Calmed AGI haste scaling (+0.2%/AGI): major attack speed gains come from rare chase drop gear!
    st.attackCooldown.setBase(std::max(0.25, st.baseAttackCdProto / (1.0 + agi * 0.002)));

    double newMaxHp = std::max(1.0, st.maxHp.value());
    double newMaxMp = std::max(1.0, st.maxMana.value());
    if (newMaxHp > oldMaxHp) st.hp += static_cast<float>(newMaxHp - oldMaxHp);
    if (st.resourceType == ResourceType::Mana && newMaxMp > oldMaxMp) {
        st.mana += static_cast<float>(newMaxMp - oldMaxMp);
    }
    st.hp = std::clamp(st.hp, 0.0f, static_cast<float>(newMaxHp));
    st.mana = std::clamp(st.mana, 0.0f, static_cast<float>(newMaxMp));
}

EntityHandle SimWorld::createUnit(int32_t owner, std::string_view protoId, float x, float y) {
    uint32_t protoIdx = bakedDb_.findUnitIndex(protoId);
    if (protoIdx == UINT32_MAX) {
        Logger::Instance().error("SimWorld", "createUnit: unknown unit proto '{}'", protoId);
        return kInvalidEntity;
    }
    const auto* proto = bakedDb_.getUnit(protoIdx);
    if (!proto) return kInvalidEntity;

    x = std::clamp(x, 0.5f, terrain_.worldWidth() - 0.5f);
    y = std::clamp(y, 0.5f, terrain_.worldHeight() - 0.5f);

    entt::entity e = registry_.create();
    EntityHandle h = allocateHandle(e);

    registry_.emplace<HandleTag>(e, h);
    registry_.emplace<TransformComp>(e, Vec2{x, y}, 0.0f, proto->collisionRadius);
    registry_.emplace<UnitIdentityComp>(e, protoIdx, proto->id, owner, proto->isStructure, proto->isHero,
                                        proto->heroClass, proto->armorProficiency, proto->unitLevel, proto->unitRank,
                                        proto->movementType, false);

    StatsComp stats;
    stats.resourceType = proto->resourceType;
    stats.comboPoints = 0;
    stats.maxComboPoints = 5;
    stats.soulShards = 0;
    stats.maxSoulShards = 5;
    stats.lastCombatTick = 0;
    stats.lastManaSpendTick = 0;
    stats.wasInCombat = false;
    stats.baseHpProto = proto->maxHp;
    stats.baseManaProto = (proto->resourceType == ResourceType::Mana) ? proto->maxMana : 100.0f;
    stats.baseDamageProto = proto->attackDamage;
    stats.baseArmorProto = proto->armor;
    stats.baseCritProto = proto->critChance;
    stats.baseDodgeProto = proto->dodgeChance;
    stats.baseAttackCdProto = proto->attackCooldown;
    stats.hpRegenBase = proto->hpRegen;
    stats.manaRegenBase = proto->manaRegen;
    stats.primaryAttr = proto->primaryAttr;
    stats.stamina.setBase(proto->baseSta);
    stats.strength.setBase(proto->baseStr);
    stats.agility.setBase(proto->baseAgi);
    stats.intelligence.setBase(proto->baseInt);
    stats.spirit.setBase(proto->baseSpi);
    stats.maxHp.setBase(proto->maxHp);
    stats.maxMana.setBase(proto->maxMana);
    stats.moveSpeed.setBase(proto->moveSpeed);
    stats.armor.setBase(proto->armor);
    stats.dodgeChance.setBase(proto->dodgeChance);
    stats.parryChance.setBase((!proto->isStructure && proto->dodgeChance > 0.001f) ? 0.05 : 0.0);
    stats.gcdTotalTicks = stats.defaultGcdTicks();
    stats.baseArmorType = proto->armorType;
    stats.activeArmorType = proto->armorType;
    stats.magicResist.setBase(proto->magicResist);
    stats.resilience.setBase(std::clamp(proto->resilience, 0.0f, 0.80f));
    stats.damageType = proto->damageType;
    stats.attackDamage.setBase(proto->attackDamage);
    stats.attackCooldown.setBase(proto->attackCooldown);
    stats.baseAttackRange = proto->attackRange;
    stats.usesRangedWeapon = (proto->projectileSpeed > 0.1f);
    stats.critChance.setBase(proto->critChance);
    stats.critMult.setBase(std::max(1.5f, proto->critMult));
    stats.spellCritMult.setBase(1.5);
    stats.spellPower.setBase(1.0);
    stats.sightRange = proto->sightRange;
    stats.mass = proto->isStructure ? 0.0f : std::max(0.1f, proto->mass);
    stats.hp = proto->maxHp;
    stats.mana = proto->maxMana;
    registry_.emplace<StatsComp>(e, std::move(stats));

    if (proto->isHero) {
        HeroProgressComp prog;
        prog.statTrackId = nextStatTrackId_++;
        prog.skillPoints = rules_.startingSkillPoints;
        prog.talentPoints = rules_.startingTalentPoints;
        prog.strPerLevel = proto->strPerLevel;
        prog.agiPerLevel = proto->agiPerLevel;
        prog.intPerLevel = proto->intPerLevel;
        prog.staPerLevel = proto->staPerLevel;
        prog.spiPerLevel = proto->spiPerLevel;
        registry_.emplace<HeroProgressComp>(e, prog);
        registry_.emplace<InventoryComp>(e);
        registry_.emplace<EquipmentComp>(e);
        registry_.emplace<TalentTreeComp>(e);
        registry_.emplace<MountComp>(e);
        registry_.emplace<GlyphComp>(e);
        registry_.emplace<WeaponSkillComp>(e);
        initHeroWeaponSkills(e, proto->heroClass, 1);
        recomputeDerivedAttributes(e);
        auto& st = registry_.get<StatsComp>(e);
        st.hp = static_cast<float>(st.maxHp.value());
        st.mana = (st.resourceType == ResourceType::Rage) ? 25.0f : static_cast<float>(st.maxMana.value());
    }

    MonsterAIComp ai;
    ai.profile = proto->aiProfile;
    ai.aiScript = proto->aiScript;
    ai.homePos = {x, y};
    ai.leashRange = proto->leashRange;
    // World Bosses have a 2x wider leash territory (10.5m/14m -> 21m/28m); scripts can still override via setAILeashRange.
    if (ai.profile == AIProfile::BossCaster || proto->unitRank == UnitRank::Boss) {
        ai.leashRange *= 2.0f;
    }
    ai.fleeHpRatio = proto->fleeHpRatio;
    registry_.emplace<MonsterAIComp>(e, std::move(ai));

    if (proto->isShop) {
        ShopComp shop;
        for (const auto& iid : proto->shopItems) {
            if (const auto* ip = bakedDb_.getItemById(ProtoId(iid))) {
                int32_t maxSt = (ip->itemKind == "consumable") ? 5 : 2;
                shop.stock.push_back({ip->idStr, maxSt, maxSt, 0, 600});
            }
        }
        registry_.emplace<ShopComp>(e, std::move(shop));
    }
    if (proto->isEnchanter) {
        registry_.emplace<EnchanterComp>(e);
    }
    if (proto->isWorker) {
        registry_.emplace<WorkerComp>(e);
    }
    if (proto->isGoldMine) {
        registry_.emplace<GoldMineComp>(e);
    }
    if (!proto->trainUnits.empty()) {
        ProductionComp pc;
        pc.rallyPoint = {x - 2.0f, y};
        pc.hasRally = true;
        registry_.emplace<ProductionComp>(e, std::move(pc));
    }
    applyPlayerUpgradesToUnit(e, owner);
    applyPlayerHandicapToUnit(e, owner, false);

    AbilityBookComp book;
    for (const auto& abId : proto->abilityList) {
        if (bakedDb_.getAbilityById(ProtoId(abId))) {
            book.slots.push_back({abId, 1, 0});
        }
    }
    registry_.emplace<AbilityBookComp>(e, std::move(book));
    registry_.emplace<OrderComp>(e);
    CombatComp combatComp;
    combatComp.attackRange = proto->attackRange;
    combatComp.acquireRange = proto->acquireRange;
    combatComp.projectileSpeed = proto->projectileSpeed;
    combatComp.currentTarget = kInvalidEntity;
    registry_.emplace<CombatComp>(e, std::move(combatComp));
    registry_.emplace<BuffListComp>(e);
    auto& rt = registry_.emplace<RegionTrackerComp>(e);

    for (const auto& r : terrain_.regions()) {
        if (r.bounds.contains({x, y})) {
            rt.insideRegions.push_back(r.id);
            EventContext ctx;
            ctx.eventName = "OnUnitEnterRegion";
            ctx.triggeringUnit = h;
            ctx.regionId = r.id;
            deferredEvents_.push_back({"OnUnitEnterRegion", r.id, ctx});
            if (const auto* uid = registry_.try_get<UnitIdentityComp>(e);
                uid && uid->isHero && !uid->dead && uid->owner >= 1 && uid->owner <= 6) {
                advanceQuestObjectives(QuestObjectiveType::VisitRegion, r.id, 1, uid->owner, h);
            }
        }
    }

    // Creeps attacking the base level up with match time (applied on spawn and refreshed on each tier-up).
    if (!proto->isHero) {
        auto& uid = registry_.get<UnitIdentityComp>(e);
        uid.unitLevel = std::min(uid.unitLevel, maxMonsterLevelForRank(uid.unitRank));
    }
    if (isCreepUpgradeEligible(e)) {
        if (const auto* up = bakedDb_.getUnit(protoIdx)) {
            auto& uid = registry_.get<UnitIdentityComp>(e);
            uid.unitLevel = std::min(up->unitLevel + creepUpgradeTier_, maxMonsterLevelForRank(uid.unitRank));
        }
        applyCreepUpgradeToUnit(e);
    } else if (isTowerUpgradeEligible(e)) {
        applyTowerUpgradeToUnit(e);
    }

    // P1: 怪物按存活英雄数自动平衡：主世界出生即挂 kPartyScaleModId；
    // 副本内动态生成的怪物（Boss 召唤物等）直接走副本缩放（静态摆放的怪随后还会按 isBoss 再校准一次）。
    const int32_t effOwner = resolveMonsterSpawnOwner(owner);
    if (!proto->isHero && !proto->isStructure &&
        (effOwner == kNeutralHostileOwner || (!pvpMatch_.active && (effOwner == 2 || !isPvEPlayerSideOwner(effOwner))))) {
        if (dungeonState_.active) {
            applyDungeonBalanceScalingToUnit(e, false, false);
        } else if (owner == 7 || coopPartySize_ < 2) {
            const int32_t partyHeroes = std::max(1, livePartyHeroCount());
            applyPartyScaleToOverworldMonster(e, partyHeroes, false);
            lastPartyScaleHeroCount_ = partyHeroes;
        }
    }

    spatialGrid_.insert(h, {x, y}, owner);

    EventContext ctx;
    ctx.eventName = "OnUnitSpawned";
    ctx.triggeringUnit = h;
    deferredEvents_.push_back({"OnUnitSpawned", "", ctx});
    return h;
}

bool SimWorld::isUnitAlive(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    return !registry_.get<UnitIdentityComp>(e).dead;
}

void SimWorld::killUnit(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    if (registry_.get<UnitIdentityComp>(e).dead) return;
    // Scripted kill / summon expiry: same death finalization as a damage kill (no killer rewards).
    processUnitDeath(h, kInvalidEntity);
}

void SimWorld::removeUnit(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    if (auto* tracker = registry_.try_get<RegionTrackerComp>(e); tracker && !tracker->insideRegions.empty()) {
        for (const auto& rid : tracker->insideRegions) {
            EventContext rctx;
            rctx.eventName = "OnUnitLeaveRegion";
            rctx.triggeringUnit = h;
            rctx.regionId = rid;
            deferredEvents_.push_back({"OnUnitLeaveRegion", rid, rctx});
        }
        tracker->insideRegions.clear();
    }
    registry_.destroy(e);
    unitMarkers_.erase(h.pack());
    deathRecap_.erase(h.pack());
    releaseHandle(h);
}

void SimWorld::setUnitMarker(EntityHandle h, uint8_t marker) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    if (marker == 0) {
        unitMarkers_.erase(h.pack());
        return;
    }
    // One unit per marker symbol, WoW-style: assigning a symbol clears it from any previous holder.
    for (auto it = unitMarkers_.begin(); it != unitMarkers_.end();) {
        if (it->second == marker) it = unitMarkers_.erase(it);
        else ++it;
    }
    unitMarkers_[h.pack()] = marker;
}

uint8_t SimWorld::getUnitMarker(EntityHandle h) const {
    const auto it = unitMarkers_.find(h.pack());
    return it != unitMarkers_.end() ? it->second : 0;
}

const std::vector<DeathRecapHitView>& SimWorld::lastDeathRecap(int32_t owner) const {
    static const std::vector<DeathRecapHitView> kEmpty;
    if (owner < 0 || owner >= 8) return kEmpty;
    return lastDeathRecap_[static_cast<std::size_t>(owner)];
}

void SimWorld::setAutoPickup(int32_t player, bool on) {
    if (player < 0 || player >= 8) return;
    autoPickup_[static_cast<std::size_t>(player)] = on;
}

bool SimWorld::isAutoPickupEnabled(int32_t player) const {
    if (player < 0 || player >= 8) return true;
    return autoPickup_[static_cast<std::size_t>(player)];
}

std::string SimWorld::lootRoll(int32_t player, uint64_t groundItemId, int32_t rollKind) {
    auto it = std::find_if(groundItems_.begin(), groundItems_.end(),
                           [groundItemId](const GroundItemEntity& g) { return g.id == groundItemId; });
    if (it == groundItems_.end()) return {};
    std::vector<EntityHandle> rollers;
    for (EntityHandle h : getPartyHeroes(player)) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& hid = registry_.get<UnitIdentityComp>(e);
        if (hid.dead || !hid.isHero || hid.owner != player) continue;
        rollers.push_back(h);
    }
    if (rollers.empty()) return {};
    struct Roll {
        int32_t value;
        std::string name;
    };
    std::vector<Roll> rolls;
    int32_t bestValue = -1;
    EntityHandle winner = kInvalidEntity;
    std::string winnerName;
    for (EntityHandle h : rollers) {
        const auto& hid = registry_.get<UnitIdentityComp>(resolveEntity(h));
        const auto* up = bakedDb_.getUnit(hid.protoIndex);
        std::string nm = up ? bakedDb_.stringTable().lookup(up->nameKey) : std::string("英雄");
        const int32_t v = rng_.nextInt(1, 101);
        rolls.push_back({v, nm});
        if (v > bestValue) {
            bestValue = v;
            winner = h;
            winnerName = nm;
        }
    }
    std::string itemName = it->itemId;
    if (const auto* ip = bakedDb_.getItemById(ProtoId(it->itemId))) {
        itemName = bakedDb_.stringTable().lookup(ip->nameKey);
    }
    bool anyGiven = false;
    while (it->stackCount > 0 && giveGroundItemStack(winner, *it) > 0) {
        anyGiven = true;
    }
    std::string txt = std::string(rollKind == 1 ? "需求" : "贪婪") + "掷骰 · " + itemName + "：";
    for (std::size_t i = 0; i < rolls.size(); ++i) {
        if (i > 0) txt += " / ";
        txt += std::format("{} {}", rolls[i].name, rolls[i].value);
    }
    txt += anyGiven ? std::format(" → {} 获得", winnerName) : std::string(" → 背包已满");
    if (it->stackCount <= 0) groundItems_.erase(it);
    lastLootRollText_ = txt;
    lastLootRollTick_ = tick_;
    return txt;
}

bool SimWorld::getUnitPos(EntityHandle h, float& outX, float& outY) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& t = registry_.get<TransformComp>(e);
    outX = t.pos.x;
    outY = t.pos.y;
    return true;
}

float SimWorld::getUnitHP(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? registry_.get<StatsComp>(e).hp : 0.0f;
}

float SimWorld::getUnitMaxHP(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? static_cast<float>(registry_.get<StatsComp>(e).maxHp.value()) : 0.0f;
}

void SimWorld::setUnitMaxHP(EntityHandle h, float maxHp) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& st = registry_.get<StatsComp>(e);
    st.maxHp.setBase(std::max(1.0f, maxHp));
    const float newMax = static_cast<float>(st.maxHp.value());
    st.hp = std::min(st.hp <= 0.0f ? newMax : st.hp, newMax);
}

void SimWorld::setUnitHP(EntityHandle h, float hp) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& st = registry_.get<StatsComp>(e);
    st.hp = std::clamp(hp, 0.0f, static_cast<float>(st.maxHp.value()));
    if (st.hp <= 0.0f) killUnit(h);
}

float SimWorld::getUnitMana(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? registry_.get<StatsComp>(e).mana : 0.0f;
}

float SimWorld::getUnitMaxMana(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? static_cast<float>(registry_.get<StatsComp>(e).maxMana.value()) : 0.0f;
}

void SimWorld::setUnitMana(EntityHandle h, float mp) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& st = registry_.get<StatsComp>(e);
    st.mana = std::clamp(mp, 0.0f, static_cast<float>(st.maxMana.value()));
}

int32_t SimWorld::getUnitOwner(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? registry_.get<UnitIdentityComp>(e).owner : 0;
}

std::string SimWorld::getUnitProtoId(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return {};
    const auto* proto = bakedDb_.getUnit(registry_.get<UnitIdentityComp>(e).protoIndex);
    return proto ? proto->idStr : std::string{};
}

void SimWorld::setPlayableRect(Rect rect) {
    if (rect.maxX <= rect.minX || rect.maxY <= rect.minY) {
        playableRect_ = Rect{0.0f, 0.0f, 0.0f, 0.0f};
        return;
    }
    playableRect_ = rect;
}

void SimWorld::setMapRules(const MapRules& rules) {
    rules_ = rules;
    // Clamp authored values so a malformed map.json can never brick the simulation.
    rules_.heroMaxLevel = std::clamp(rules_.heroMaxLevel, 1, 200);
    rules_.openWorldHeroMaxLevel = std::clamp(rules_.openWorldHeroMaxLevel, 1, rules_.heroMaxLevel);
    rules_.maxPartyCompanions = std::clamp(rules_.maxPartyCompanions, 0, 8);
    rules_.creepUpgradeIntervalSec = std::clamp(rules_.creepUpgradeIntervalSec, 1, 3600);
    rules_.startingSkillPoints = std::clamp(rules_.startingSkillPoints, 0, 50);
    rules_.startingTalentPoints = std::clamp(rules_.startingTalentPoints, 0, 50);
    rules_.skillPointsPerLevel = std::clamp(rules_.skillPointsPerLevel, 0, 10);
    rules_.talentPointsPerLevel = std::clamp(rules_.talentPointsPerLevel, 0, 10);
    rules_.talentResetCostGold = std::clamp(rules_.talentResetCostGold, 0, 100000);
    rules_.startingGold = std::clamp(rules_.startingGold, 0, 1000000);
    rules_.startingLumber = std::clamp(rules_.startingLumber, 0, 1000000);
    rules_.maxPlayers = std::clamp(rules_.maxPlayers, 1, 8);
    rules_.teamCount = std::clamp(rules_.teamCount, 1, 8);
    rules_.cameraThirdPersonDistance = std::clamp(rules_.cameraThirdPersonDistance, 2.0f, 40.0f);
    rules_.cameraPanSpeed = std::clamp(rules_.cameraPanSpeed, 2.0f, 80.0f);
    // Called after initialize(): apply to the live match too.
    playerGold_[1] = rules_.startingGold;
    playerLumber_[1] = rules_.startingLumber;
    creepUpgradeTimerTicks_ = rules_.creepUpgradeIntervalSec * kFixedTickHz;
    // Team alliances authored per player slot (WE: Force Properties / Ally Priorities).
    for (int32_t a = 1; a < 8; ++a) {
        for (int32_t b = a + 1; b < 8; ++b) {
            const int8_t ta = rules_.playerTeam[static_cast<std::size_t>(a)];
            const int8_t tb = rules_.playerTeam[static_cast<std::size_t>(b)];
            if (ta == 0 || tb == 0) continue;
            alliance_.setRelation(a, b, (ta == tb) ? AllianceState::Ally : AllianceState::Enemy, true);
        }
    }
}

void SimWorld::applyPlayerHandicapToUnit(entt::entity e, int32_t owner, bool preserveHpRatio) {
    constexpr uint64_t kPlayerHandicapModId = 993000ULL;
    auto& st = registry_.get<StatsComp>(e);
    const double oldMaxHp = std::max(1.0, st.maxHp.value());
    const float hpRatio = preserveHpRatio ? std::clamp(st.hp / static_cast<float>(oldMaxHp), 0.0f, 1.0f) : 1.0f;
    st.maxHp.removeBySource(kPlayerHandicapModId);
    st.attackDamage.removeBySource(kPlayerHandicapModId);
    const int32_t pct = (owner >= 1 && owner <= 8)
        ? std::clamp(playerHandicapPct_[static_cast<std::size_t>(owner)], 50, 100)
        : 100;
    if (pct < 100) {
        const double delta = static_cast<double>(pct - 100) / 100.0;
        st.maxHp.addModifier({kPlayerHandicapModId, ModifierOp::Percent, delta, 0});
        st.attackDamage.addModifier({kPlayerHandicapModId, ModifierOp::Percent, delta, 0});
    }
    const float newMaxHp = static_cast<float>(std::max(1.0, st.maxHp.value()));
    if (!registry_.get<UnitIdentityComp>(e).dead) {
        st.hp = preserveHpRatio ? std::clamp(newMaxHp * hpRatio, 1.0f, newMaxHp) : newMaxHp;
    }
}

void SimWorld::setPlayerHandicap(int32_t player, int32_t pct) {
    if (player < 1 || player > 8) return;
    playerHandicapPct_[static_cast<std::size_t>(player)] = std::clamp(pct, 50, 100);
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.owner == player) {
            applyPlayerHandicapToUnit(e, player, true);
        }
    }
}

int32_t SimWorld::getPlayerHandicap(int32_t player) const noexcept {
    if (player < 1 || player > 8) return 100;
    return playerHandicapPct_[static_cast<std::size_t>(player)];
}

void SimWorld::setPlayerRace(int32_t player, std::string_view race) {
    if (player < 1 || player > 8) return;
    std::string norm(race);
    if (norm != "human" && norm != "orc" && norm != "undead" && norm != "nightelf" && norm != "random") {
        norm = "human";
    }
    playerRace_[static_cast<std::size_t>(player)] = std::move(norm);
}

std::string SimWorld::getPlayerRace(int32_t player) const {
    if (player < 1 || player > 8) return "human";
    return playerRace_[static_cast<std::size_t>(player)];
}

int32_t SimWorld::maxMonsterLevelForRank(UnitRank rank) const noexcept {
    switch (rank) {
        case UnitRank::Elite: return rules_.heroMaxLevel + 1;
        case UnitRank::RareElite: return rules_.heroMaxLevel + 2;
        case UnitRank::Boss: return rules_.heroMaxLevel + 3;
        default: return rules_.heroMaxLevel;
    }
}

void SimWorld::declareVictory(std::string_view reason) {
    if (outcome_ != MapOutcome::Ongoing) return;
    outcome_ = MapOutcome::Victory;
    outcomeReason_ = std::string(reason);
}

void SimWorld::declareDefeat(std::string_view reason) {
    if (outcome_ != MapOutcome::Ongoing) return;
    outcome_ = MapOutcome::Defeat;
    outcomeReason_ = std::string(reason);
}

void SimWorld::updateVictoryCondition() {
    if (outcome_ != MapOutcome::Ongoing || !started_) return;
    if (dungeonState_.active || pvpMatch_.active) return; // dungeon & PvP runs manage their own outcomes
    const std::string& cond = rules_.victoryCondition;
    if (cond == "custom") return;     // Lua Engine.DeclareVictory()/DeclareDefeat()

    auto aliveHostileBosses = [&]() {
        int32_t n = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.isHero || isPvEPlayerSideOwner(id.owner)) continue;
            if (isBossImmuneToCc(e)) ++n;
        }
        return n;
    };

    if (cond == "defeat_boss") {
        if (victoryBossTotal_ <= 0) return;
        if (aliveHostileBosses() == 0) declareVictory("击败最终 Boss");
        return;
    }
    if (cond == "survive_waves") {
        if (waves_.empty()) return;
        for (const auto& w : waves_) {
            if (w.maxWaves <= 0) return;          // endless waves never finish
            if (w.wavesSpawned < w.maxWaves) return;
        }
        // All waves spawned: victory once no hostile unit of any wave owner remains.
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.isHero || isPvEPlayerSideOwner(id.owner)) continue;
            return;
        }
        declareVictory("守住全部波次");
        return;
    }
    if (cond == "destroy_base") {
        if (victoryEnemyBaseTotal_ <= 0) return;
        int32_t alive = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.isHero || isPvEPlayerSideOwner(id.owner) || id.owner == kNeutralHostileOwner) continue;
            if (id.isStructure) ++alive;
        }
        if (alive == 0) declareVictory("摧毁敌方主城");
    }
}

Vec2 SimWorld::clampToPlayable(Vec2 p) const {
    if (playableRect_.maxX - playableRect_.minX < 1.0f || playableRect_.maxY - playableRect_.minY < 1.0f) return p;
    const float loX = playableRect_.minX + 0.5f;
    const float hiX = playableRect_.maxX - 0.5f;
    const float loY = playableRect_.minY + 0.5f;
    const float hiY = playableRect_.maxY - 0.5f;
    return {std::clamp(p.x, std::min(loX, hiX), std::max(loX, hiX)),
            std::clamp(p.y, std::min(loY, hiY), std::max(loY, hiY))};
}

void SimWorld::orderMoveTo(EntityHandle h, float x, float y) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || registry_.get<UnitIdentityComp>(e).isStructure) return;
    auto& ord = registry_.get<OrderComp>(e);
    ord.kind = OrderKind::Move;
    ord.holdPosition = false;
    ord.goal = clampToPlayable({std::clamp(x, 0.5f, terrain_.worldWidth() - 0.5f),
                                std::clamp(y, 0.5f, terrain_.worldHeight() - 0.5f)});
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId.clear();
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;
    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
    ord.path = findUnitPath(registry_.get<TransformComp>(e).pos, ord.goal, true, mv);
    ord.pathIndex = 0;
    ord.lastRepathTick = tick_;
    ord.lastRepathGoal = ord.goal;
    ord.stuckTicks = 0;
}

void SimWorld::orderAttackMoveTo(EntityHandle h, float x, float y) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || registry_.get<UnitIdentityComp>(e).isStructure) return;
    auto& ord = registry_.get<OrderComp>(e);
    ord.kind = OrderKind::AttackMove;
    ord.holdPosition = false;
    ord.goal = clampToPlayable({std::clamp(x, 0.5f, terrain_.worldWidth() - 0.5f),
                                std::clamp(y, 0.5f, terrain_.worldHeight() - 0.5f)});
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId.clear();
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;
    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
    ord.path = findUnitPath(registry_.get<TransformComp>(e).pos, ord.goal, true, mv);
    ord.pathIndex = 0;
    ord.lastRepathTick = tick_;
    ord.lastRepathGoal = ord.goal;
    ord.stuckTicks = 0;
}

void SimWorld::orderAttackUnit(EntityHandle h, EntityHandle target) {
    entt::entity e = resolveEntity(h);
    entt::entity te = resolveEntity(target);
    if (e == entt::null || te == entt::null) return;
    if (registry_.get<UnitIdentityComp>(te).dead) return;
    auto& combat = registry_.get<CombatComp>(e);
    combat.currentTarget = target;
    if (registry_.get<UnitIdentityComp>(e).isStructure) return;
    auto& ord = registry_.get<OrderComp>(e);
    Vec2 tPos = registry_.get<TransformComp>(te).pos;
    ord.kind = OrderKind::AttackUnit;
    ord.holdPosition = false;
    ord.targetUnit = target;
    ord.targetInteractableId.clear();
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;
    ord.goal = tPos;
    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
    ord.path = findUnitPath(registry_.get<TransformComp>(e).pos, tPos, true, mv);
    ord.pathIndex = 0;
    ord.lastRepathTick = tick_;
    ord.lastRepathGoal = tPos;
    ord.stuckTicks = 0;
}

void SimWorld::orderAttackInteractable(EntityHandle h, std::string_view interactableId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || registry_.get<UnitIdentityComp>(e).dead) return;
    const InteractableDef* inter = findInteractable(interactableId);
    if (!inter || inter->destroyed) return;
    bool isDest = (inter->kind == InteractableKind::DestructibleChest ||
                   inter->kind == InteractableKind::DestructibleGate ||
                   !inter->destructibleProtoId.empty());
    if (!isDest) return;

    auto& combat = registry_.get<CombatComp>(e);
    combat.currentTarget = kInvalidEntity;
    auto& ord = registry_.get<OrderComp>(e);
    ord.kind = OrderKind::AttackInteractable;
    ord.holdPosition = false;
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId = inter->id;
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;

    if (registry_.get<UnitIdentityComp>(e).isStructure) return;

    Vec2 selfPos = registry_.get<TransformComp>(e).pos;
    Vec2 away = (selfPos - inter->pos).normalized();
    if (away.lengthSq() < 0.01f) away = {-1.0f, 0.0f};
    Vec2 edgePt = inter->pos + away * std::max(0.75f, inter->radius + 0.65f);
    edgePt.x = std::clamp(edgePt.x, 0.5f, terrain_.worldWidth() - 0.5f);
    edgePt.y = std::clamp(edgePt.y, 0.5f, terrain_.worldHeight() - 0.5f);
    const std::vector<uint8_t>* dyn =
        dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
        ? &dynamicObstacleGrid_ : nullptr;
    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
    Vec2 goal = terrain_.findNearestWalkable(edgePt, 5, mv == MovementType::Air ? nullptr : dyn, mv);
    ord.goal = goal;
    ord.path = findUnitPath(selfPos, goal, true, mv);
    ord.pathIndex = 0;
    ord.lastRepathTick = tick_;
    ord.lastRepathGoal = goal;
    ord.stuckTicks = 0;
}

// ---- RTS unit order details: stop / facing / ownership / patrol ----
bool SimWorld::orderStop(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    auto& ord = registry_.get<OrderComp>(e);
    ord.kind = OrderKind::Idle;
    ord.path.clear();
    ord.pathIndex = 0;
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId.clear();
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;
    ord.goal = registry_.get<TransformComp>(e).pos;
    ord.stuckTicks = 0;
    ord.holdPosition = false;
    ord.directDir = {0.0f, 0.0f};
    ord.directSpeedMult = 1.0f;
    ord.hasDirectFacing = false;
    ord.directSteerTimeoutTicks = 0;
    auto& combat = registry_.get<CombatComp>(e);
    combat.currentTarget = kInvalidEntity;
    combat.windupTicks = 0;
    combat.windupTarget = kInvalidEntity;
    if (auto* ai = registry_.try_get<MonsterAIComp>(e)) {
        ai->state = AIState::Idle;
        ai->clearThreat();
    }
    return true;
}

bool SimWorld::jumpUnit(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isStructure) return false;
    const auto& bl = registry_.get<BuffListComp>(e);
    if (bl.isStunned() || bl.isRooted()) return false;
    auto& tf = registry_.get<TransformComp>(e);
    if (tf.jumpZ > 0.02f || tf.jumpVelZ > 0.02f) return false; // Already airborne

    // WoW-style crisp parabolic jump: v0 = 7.4 m/s, g = 22.0 m/s^2 -> apex ~1.24m, hang time ~0.67s
    tf.jumpVelZ = 7.4f;
    tf.jumpAirTime = 0.0f;
    tf.landStateTicks = 0;
    // Capture takeoff momentum so air control nudges an existing heading instead of reversing it.
    const auto& jumpOrd = registry_.get<OrderComp>(e);
    if (jumpOrd.kind == OrderKind::DirectSteer && jumpOrd.directDir.lengthSq() > 1e-4f) {
        tf.airDrift = jumpOrd.directDir.normalized();
    } else if (jumpOrd.kind != OrderKind::Idle) {
        tf.airDrift = Vec2{std::sin(tf.facing), std::cos(tf.facing)};
    } else {
        tf.airDrift = {0.0f, 0.0f};
    }
    // Jumping cancels active spell cast just like World of Warcraft!
    if (auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
        ch->active = false;
        showFloatingText("跳跃打断施法", tf.pos.x, tf.pos.y);
    }
    return true;
}

void SimWorld::orderDirectSteer(EntityHandle h, Vec2 moveDir, float speedMult, bool hasFacing, float facingRad) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isStructure) return;
    auto& ord = registry_.get<OrderComp>(e);
    if (moveDir.lengthSq() < 1e-4f) {
        if (ord.kind == OrderKind::DirectSteer) {
            ord.kind = OrderKind::Idle;
            ord.directDir = {0.0f, 0.0f};
            ord.directSteerTimeoutTicks = 0;
        }
        if (hasFacing) registry_.get<TransformComp>(e).facing = facingRad;
        return;
    }
    ord.kind = OrderKind::DirectSteer;
    ord.holdPosition = false;
    ord.path.clear();
    ord.pathIndex = 0;
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId.clear();
    ord.patrolPoints.clear();
    ord.patrolIndex = 0;
    ord.directDir = moveDir.normalized();
    ord.directSpeedMult = std::clamp(speedMult, 0.25f, 1.0f);
    ord.hasDirectFacing = hasFacing;
    ord.directFacing = facingRad;
    ord.directSteerTimeoutTicks = 6;
    // Moving cancels casted spells just like WoW!
    if (auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
        ch->active = false;
        auto p = registry_.get<TransformComp>(e).pos;
        showFloatingText("移动打断施法", p.x, p.y);
    }
}

float SimWorld::getUnitJumpZ(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return (e != entt::null) ? registry_.get<TransformComp>(e).jumpZ : 0.0f;
}

bool SimWorld::orderPatrol(EntityHandle h, float x1, float y1, float x2, float y2) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || registry_.get<UnitIdentityComp>(e).isStructure) return false;
    orderPatrol(h, Vec2{x1, y1}, Vec2{x2, y2});
    return true;
}

void SimWorld::orderPatrol(EntityHandle h, Vec2 a, Vec2 b) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || registry_.get<UnitIdentityComp>(e).isStructure) return;
    auto& ord = registry_.get<OrderComp>(e);
    ord.patrolPoints = {a, b};
    ord.patrolIndex = 0;
    ord.kind = OrderKind::Patrol;
    ord.holdPosition = false;
    ord.targetUnit = kInvalidEntity;
    ord.targetInteractableId.clear();
    ord.goal = a;
    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
    ord.path = findUnitPath(registry_.get<TransformComp>(e).pos, ord.goal, true, mv);
    ord.pathIndex = 0;
    ord.lastRepathTick = tick_;
    ord.lastRepathGoal = ord.goal;
    ord.stuckTicks = 0;
}

bool SimWorld::setUnitFacing(EntityHandle h, float radians) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    registry_.get<TransformComp>(e).facing = radians;
    return true;
}

bool SimWorld::setUnitOwner(EntityHandle h, int32_t owner) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    if (owner < 1) owner = 1;
    if (owner > 8) owner = 8;
    registry_.get<UnitIdentityComp>(e).owner = owner;
    applyPlayerHandicapToUnit(e, owner, true);
    return true;
}

bool SimWorld::setUnitHold(EntityHandle h, bool hold) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    orderStop(h);
    registry_.get<OrderComp>(e).holdPosition = hold;
    return true;
}

// ---- Scripted presentation directives ----
void SimWorld::cameraFocus(float x, float y, float distance, float yawDeg, float pitchDeg, float durationSec) {
    cameraDirective_.active = true;
    cameraDirective_.reset = false;
    cameraDirective_.target = {x, 0.0f, y};
    cameraDirective_.distance = std::clamp(distance, 3.0f, 90.0f);
    constexpr float kDeg2Rad = 3.14159265358979323846f / 180.0f;
    cameraDirective_.yawRad = yawDeg * kDeg2Rad;
    cameraDirective_.pitchRad = std::clamp(pitchDeg, 5.0f, 85.0f) * kDeg2Rad;
    cameraDirective_.durationSec = std::clamp(durationSec, 0.0f, 10.0f);
    cameraDirective_.fovDeg = 0.0f;
    cameraDirective_.rollRad = 0.0f;
    cameraDirective_.nearZ = 0.0f;
    cameraDirective_.farZ = 0.0f;
    ++cameraDirective_.version;
}

void SimWorld::cameraReset(float durationSec) {
    cameraDirective_.active = true;
    cameraDirective_.reset = true;
    cameraDirective_.durationSec = std::clamp(durationSec, 0.0f, 10.0f);
    cameraDirective_.fovDeg = 0.0f;
    cameraDirective_.rollRad = 0.0f;
    cameraDirective_.nearZ = 0.0f;
    cameraDirective_.farZ = 0.0f;
    ++cameraDirective_.version;
}

bool SimWorld::playCameraPreset(std::string_view presetId) {
    for (const auto& preset : terrain_.cameraPresets()) {
        if (preset.id != presetId) continue;
        cameraDirective_.active = true;
        cameraDirective_.reset = false;
        cameraDirective_.target = preset.target;
        cameraDirective_.distance = std::clamp(preset.distance, 3.0f, 90.0f);
        cameraDirective_.yawRad = preset.yaw;
        cameraDirective_.pitchRad = std::clamp(preset.pitch, 0.09f, 1.48f);
        cameraDirective_.durationSec = std::clamp(preset.transitionSec, 0.0f, 10.0f);
        cameraDirective_.fovDeg = std::clamp(preset.fovDeg, 20.0f, 100.0f);
        constexpr float kDegToRad = 3.14159265358979323846f / 180.0f;
        cameraDirective_.rollRad = std::clamp(preset.rollDeg, -45.0f, 45.0f) * kDegToRad;
        cameraDirective_.nearZ = std::clamp(preset.nearZ, 0.05f, 5.0f);
        cameraDirective_.farZ = std::clamp(preset.farZ, 50.0f, 2000.0f);
        ++cameraDirective_.version;
        return true;
    }
    return false;
}

void SimWorld::showHudMessage(std::string_view text, float durationSec) {
    hudMessage_.text.assign(text);
    hudMessage_.startTick = tick_;
    hudMessage_.durationSec = std::clamp(durationSec, 0.5f, 30.0f);
    hudMessage_.active = !hudMessage_.text.empty();
}

void SimWorld::setLeaderboard(std::string_view title, std::string_view rowsCsv) {
    leaderboard_.visible = true;
    leaderboard_.title = title.empty() ? std::string("排行榜") : std::string(title);
    leaderboard_.rows.clear();
    std::string token;
    auto flushToken = [&]() {
        while (!token.empty() && (token.front() == ' ' || token.front() == '\t')) token.erase(token.begin());
        while (!token.empty() && (token.back() == ' ' || token.back() == '\t')) token.pop_back();
        if (!token.empty()) {
            const std::size_t colon = token.rfind(':');
            if (colon != std::string::npos) {
                std::string name = token.substr(0, colon);
                int32_t score = 0;
                try { score = std::stoi(token.substr(colon + 1)); } catch (...) { score = 0; }
                if (!name.empty()) leaderboard_.rows.emplace_back(std::move(name), score);
            } else {
                leaderboard_.rows.emplace_back(token, 0);
            }
        }
        token.clear();
    };
    for (char c : rowsCsv) {
        if (c == ',' || c == ';' || c == '\n') flushToken();
        else token.push_back(c);
    }
    flushToken();
    std::stable_sort(leaderboard_.rows.begin(), leaderboard_.rows.end(),
                     [](const auto& a, const auto& b) { return a.second > b.second; });
    if (leaderboard_.rows.size() > 8) leaderboard_.rows.resize(8);
}

void SimWorld::hideLeaderboard() {
    leaderboard_.visible = false;
    leaderboard_.rows.clear();
}

bool SimWorld::addRegion(std::string_view id, std::string_view name, float minX, float minY, float maxX, float maxY) {
    if (id.empty()) return false;
    if (maxX < minX) std::swap(minX, maxX);
    if (maxY < minY) std::swap(minY, maxY);
    RegionDef region;
    region.id = std::string(id);
    region.name = name.empty() ? region.id : std::string(name);
    region.bounds = Rect{minX, minY, maxX, maxY};
    for (auto& existing : terrain_.regions()) {
        if (existing.id == region.id) {
            existing.bounds = region.bounds;
            if (!name.empty()) existing.name = region.name;
            return true;
        }
    }
    terrain_.regions().push_back(std::move(region));
    return true;
}

bool SimWorld::removeRegion(std::string_view id) {
    auto& regions = terrain_.regions();
    auto it = std::find_if(regions.begin(), regions.end(),
                           [&](const RegionDef& r) { return r.id == id; });
    if (it == regions.end()) return false;
    regions.erase(it);
    return true;
}

// ---- Hero Level / Exp ----
void SimWorld::addHeroExp(EntityHandle h, int32_t exp) {
    // Open world caps at Lv.40; 40~60 must be leveled inside a random dungeon.
    addHeroExpRaw(h, exp, dungeonState_.active ? rules_.heroMaxLevel : rules_.openWorldHeroMaxLevel);
}

bool SimWorld::setHeroLevel(EntityHandle h, int32_t targetLevel) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp>(e)) return false;
    const int32_t clamped = std::clamp(targetLevel, 1, rules_.heroMaxLevel);
    while (getHeroLevel(h) < clamped) {
        const auto& prog = registry_.get<HeroProgressComp>(e);
        addHeroExpRaw(h, std::max(1, prog.expToNext - prog.exp), rules_.heroMaxLevel);
    }
    return getHeroLevel(h) >= clamped;
}

void SimWorld::addHeroExpRaw(EntityHandle h, int32_t exp, int32_t levelCap) {
    if (exp <= 0) return;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp>(e)) return;
    auto& prog = registry_.get<HeroProgressComp>(e);
    if (prog.level >= levelCap) {
        prog.exp = 0;
        return;
    }
    auto& stats = registry_.get<StatsComp>(e);
    prog.exp += exp;
    bool leveledUp = false;
    while (prog.exp >= prog.expToNext && prog.level < levelCap) {
        prog.exp -= prog.expToNext;
        ++prog.level;
        prog.skillPoints += rules_.skillPointsPerLevel;
        prog.talentPoints += rules_.talentPointsPerLevel;
        const int32_t lvM1 = prog.level - 1;
        const int32_t endgameLv = std::max(0, prog.level - 40);
        prog.expToNext = 100 + lvM1 * 75 + endgameLv * endgameLv * 6;
        stats.strength.setBase(stats.strength.base() + prog.strPerLevel);
        stats.agility.setBase(stats.agility.base() + prog.agiPerLevel);
        stats.intelligence.setBase(stats.intelligence.base() + prog.intPerLevel);
        stats.stamina.setBase(stats.stamina.base() + prog.staPerLevel);
        stats.spirit.setBase(stats.spirit.base() + prog.spiPerLevel);
        leveledUp = true;
    }
    if (prog.level >= levelCap) prog.exp = 0;
    if (leveledUp && prog.level >= levelCap && levelCap < rules_.heroMaxLevel) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("已达开放世界等级上限 Lv.{}！野外不再获得经验与掉落，进入随机副本可升至 Lv.{}（动作条[副本] / Shift+D）",
                                     levelCap, rules_.heroMaxLevel), pos.x, pos.y);
    }
    if (leveledUp) {
        registry_.get<UnitIdentityComp>(e).unitLevel = prog.level;
        if (auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
            const int32_t targetFloor = std::max(1, WeaponSkillComp::MaxBaseForLevel(prog.level) - 5);
            const auto bumpEquipped = [&](WeaponType wt) {
                const std::size_t idx = static_cast<std::size_t>(wt);
                if (idx > 0 && idx < WeaponSkillComp::kTypeCount) {
                    ws->skill[idx] = std::max(ws->skill[idx], targetFloor);
                }
            };
            bumpEquipped(stats.mainHandWeaponType);
            if (stats.offHandWeaponType != WeaponType::None) bumpEquipped(stats.offHandWeaponType);
        }
        recomputeDerivedAttributes(e);
        stats.hp = static_cast<float>(stats.maxHp.value());
        if (stats.resourceType == ResourceType::Rage) {
            stats.mana = std::min(static_cast<float>(stats.maxMana.value()), stats.mana + 25.0f);
        } else {
            stats.mana = static_cast<float>(stats.maxMana.value());
        }
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("升级 Lv.{}!", prog.level), pos.x, pos.y);
        playEffect("level_up", pos.x, pos.y);
        EventContext lvlCtx;
        lvlCtx.eventName = "OnHeroLevelUp";
        lvlCtx.triggeringUnit = h;
        lvlCtx.triggeringPlayer = registry_.get<UnitIdentityComp>(e).owner;
        deferredEvents_.push_back({"OnHeroLevelUp", "", lvlCtx});
    }
}

int32_t SimWorld::getHeroLevel(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp>(e)) return 1;
    return registry_.get<HeroProgressComp>(e).level;
}

void SimWorld::resetHeroLevel(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp>(e)) return;
    auto& prog = registry_.get<HeroProgressComp>(e);
    const int32_t gained = std::max(0, prog.level - 1);
    if (gained > 0) {
        auto& stats = registry_.get<StatsComp>(e);
        stats.strength.setBase(stats.strength.base() - gained * prog.strPerLevel);
        stats.agility.setBase(stats.agility.base() - gained * prog.agiPerLevel);
        stats.intelligence.setBase(stats.intelligence.base() - gained * prog.intPerLevel);
        stats.stamina.setBase(stats.stamina.base() - gained * prog.staPerLevel);
        stats.spirit.setBase(stats.spirit.base() - gained * prog.spiPerLevel);
    }
    prog.level = 1;
    prog.exp = 0;
    prog.expToNext = 100;
    prog.skillPoints = rules_.startingSkillPoints;
    prog.talentPoints = rules_.startingTalentPoints;
    if (auto* id = registry_.try_get<UnitIdentityComp>(e)) id->unitLevel = 1;
    recomputeDerivedAttributes(e);
    auto& stats = registry_.get<StatsComp>(e);
    stats.hp = static_cast<float>(stats.maxHp.value());
    stats.mana = static_cast<float>(stats.maxMana.value());
}

// ---- Item & Inventory System (with Passive Modifiers + Active Consumables + Recipe Synthesis!) ----
namespace {
int32_t ItemDurabilityNow(const ItemInstance& inst, const BakedItemProto& ip) noexcept {
    if (ip.maxDurability <= 0) return 0;
    return inst.durability < 0 ? ip.maxDurability : std::clamp(inst.durability, 0, ip.maxDurability);
}
} // namespace

void SimWorld::applyItemModifiers(entt::entity e, const ItemInstance& inst, bool add) {
    const auto* ip = bakedDb_.getItemById(ProtoId(inst.itemId));
    if (!ip) return;
    // Broken equipment (0 durability) contributes no stats until repaired.
    if (add && ip->maxDurability > 0 && ItemDurabilityNow(inst, *ip) <= 0) return;
    auto& st = registry_.get<StatsComp>(e);
    if (!add) {
        st.maxHp.removeBySource(inst.instanceId);
        st.maxMana.removeBySource(inst.instanceId);
        st.strength.removeBySource(inst.instanceId);
        st.agility.removeBySource(inst.instanceId);
        st.intelligence.removeBySource(inst.instanceId);
        st.stamina.removeBySource(inst.instanceId);
        st.spirit.removeBySource(inst.instanceId);
        st.attackDamage.removeBySource(inst.instanceId);
        st.attackPower.removeBySource(inst.instanceId);
        st.spellDamage.removeBySource(inst.instanceId);
        st.armor.removeBySource(inst.instanceId);
        st.dodgeChance.removeBySource(inst.instanceId);
        st.magicResist.removeBySource(inst.instanceId);
        st.blockChance.removeBySource(inst.instanceId);
        st.blockValue.removeBySource(inst.instanceId);
        st.moveSpeed.removeBySource(inst.instanceId);
        st.attackSpeedPct.removeBySource(inst.instanceId);
        st.spellHastePct.removeBySource(inst.instanceId);
        st.meleeHastePct.removeBySource(inst.instanceId);
        st.rangedHastePct.removeBySource(inst.instanceId);
        st.hastePct.removeBySource(inst.instanceId);
        st.critChance.removeBySource(inst.instanceId);
        st.critMult.removeBySource(inst.instanceId);
        st.spellCritMult.removeBySource(inst.instanceId);
        st.hitChance.removeBySource(inst.instanceId);
        st.spellHitChance.removeBySource(inst.instanceId);
        st.resilience.removeBySource(inst.instanceId);
    } else {
        if (ip->bonusHp != 0.0f) st.maxHp.addModifier({inst.instanceId, ModifierOp::BonusFlat, ip->bonusHp, 0});
        if (ip->bonusMana != 0.0f) st.maxMana.addModifier({inst.instanceId, ModifierOp::BonusFlat, ip->bonusMana, 0});
        if (ip->bonusStr != 0.0f) st.strength.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusStr, 0});
        if (ip->bonusAgi != 0.0f) st.agility.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusAgi, 0});
        if (ip->bonusInt != 0.0f) st.intelligence.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusInt, 0});
        if (ip->bonusSta != 0.0f) st.stamina.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusSta, 0});
        if (ip->bonusSpi != 0.0f) st.spirit.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusSpi, 0});
        if (ip->bonusDamage != 0.0f) st.attackDamage.addModifier({inst.instanceId, ModifierOp::BonusFlat, ip->bonusDamage, 0});
        if (ip->bonusAttackPower != 0.0f) st.attackPower.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusAttackPower, 0});
        if (ip->bonusSpellDamage != 0.0f) st.spellDamage.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusSpellDamage, 0});
        if (ip->bonusArmor != 0.0f) st.armor.addModifier({inst.instanceId, ModifierOp::BonusFlat, ip->bonusArmor, 0});
        if (ip->bonusDodge != 0.0f) st.dodgeChance.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusDodge, 0});
        if (ip->bonusHit != 0.0f) st.hitChance.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusHit, 0});
        if (ip->bonusSpellHit != 0.0f) st.spellHitChance.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusSpellHit, 0});
        if (ip->bonusMagicResist != 0.0f) st.magicResist.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusMagicResist, 0});
        if (ip->bonusResilience != 0.0f) st.resilience.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusResilience, 0});
        if (ip->blockChance != 0.0f) st.blockChance.addModifier({inst.instanceId, ModifierOp::Flat, ip->blockChance, 0});
        if (ip->blockValue != 0.0f) st.blockValue.addModifier({inst.instanceId, ModifierOp::Flat, ip->blockValue, 0});
        if (ip->bonusSpeedPct != 0.0f) st.moveSpeed.addModifier({inst.instanceId, ModifierOp::Percent, ip->bonusSpeedPct, 0});
        if (ip->bonusAspdPct != 0.0f) st.attackSpeedPct.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusAspdPct, 0});
        if (ip->bonusSpellHaste != 0.0f) st.spellHastePct.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusSpellHaste, 0});
        if (ip->bonusMeleeHaste != 0.0f) st.meleeHastePct.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusMeleeHaste, 0});
        if (ip->bonusRangedHaste != 0.0f) st.rangedHastePct.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusRangedHaste, 0});
        if (ip->bonusHaste != 0.0f) st.hastePct.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusHaste, 0});
        if (ip->bonusCrit != 0.0f) st.critChance.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusCrit, 0});
        if (ip->bonusCritDamage != 0.0f) {
            st.critMult.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusCritDamage, 0});
            st.spellCritMult.addModifier({inst.instanceId, ModifierOp::Flat, ip->bonusCritDamage, 0});
        }
        // 暗黑式随机词缀：与模板属性共用 inst.instanceId 作为 sourceId，卸下时 removeBySource 自动全部移除。
        for (const auto& a : inst.affixes) {
            const float v = a.value;
            if (v == 0.0f) continue;
            if (a.stat == "str") st.strength.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "agi") st.agility.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "int") st.intelligence.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "sta") st.stamina.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "spi") st.spirit.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "hp") st.maxHp.addModifier({inst.instanceId, ModifierOp::BonusFlat, v, 0});
            else if (a.stat == "mana") st.maxMana.addModifier({inst.instanceId, ModifierOp::BonusFlat, v, 0});
            else if (a.stat == "damage") st.attackDamage.addModifier({inst.instanceId, ModifierOp::BonusFlat, v, 0});
            else if (a.stat == "ap") st.attackPower.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "sp") st.spellDamage.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "armor") st.armor.addModifier({inst.instanceId, ModifierOp::BonusFlat, v, 0});
            else if (a.stat == "crit") st.critChance.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "crit_dmg") {
                st.critMult.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
                st.spellCritMult.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            }
            else if (a.stat == "hit") st.hitChance.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "spell_hit") st.spellHitChance.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "dodge") st.dodgeChance.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "magic_resist") st.magicResist.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "resilience") st.resilience.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "block_chance") st.blockChance.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "block_value") st.blockValue.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "speed") st.moveSpeed.addModifier({inst.instanceId, ModifierOp::Percent, v, 0});
            else if (a.stat == "aspd") st.attackSpeedPct.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "spell_haste") st.spellHastePct.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "melee_haste") st.meleeHastePct.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "ranged_haste") st.rangedHastePct.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
            else if (a.stat == "haste") st.hastePct.addModifier({inst.instanceId, ModifierOp::Flat, v, 0});
        }
    }
    recomputeDerivedAttributes(e);
}

void SimWorld::applyEnchantModifiers(entt::entity e, uint64_t modSrc, std::string_view enchantId, bool add) {
    auto& st = registry_.get<StatsComp>(e);
    if (!add || enchantId.empty()) {
        st.attackDamage.removeBySource(modSrc);
        st.attackPower.removeBySource(modSrc);
        st.spellDamage.removeBySource(modSrc);
        st.attackSpeedPct.removeBySource(modSrc);
        st.spellHastePct.removeBySource(modSrc);
        st.meleeHastePct.removeBySource(modSrc);
        st.rangedHastePct.removeBySource(modSrc);
        st.hastePct.removeBySource(modSrc);
        st.armor.removeBySource(modSrc);
        st.maxHp.removeBySource(modSrc);
        st.magicResist.removeBySource(modSrc);
        st.strength.removeBySource(modSrc);
        st.agility.removeBySource(modSrc);
        st.stamina.removeBySource(modSrc);
        st.spirit.removeBySource(modSrc);
        st.moveSpeed.removeBySource(modSrc);
        st.critChance.removeBySource(modSrc);
        st.critMult.removeBySource(modSrc);
        st.spellCritMult.removeBySource(modSrc);
        st.dodgeChance.removeBySource(modSrc);
        st.hitChance.removeBySource(modSrc);
        st.spellHitChance.removeBySource(modSrc);
        recomputeWeaponSkillBonuses(e);
        recomputeDerivedAttributes(e);
        return;
    }
    const auto* en = bakedDb_.getEnchantById(ProtoId(enchantId));
    if (!en) return;
    if (en->bonusDamage != 0.0f) st.attackDamage.addModifier({modSrc, ModifierOp::BonusFlat, en->bonusDamage, 0});
    if (en->bonusAttackPower != 0.0f) st.attackPower.addModifier({modSrc, ModifierOp::Flat, en->bonusAttackPower, 0});
    if (en->bonusSpellDamage != 0.0f) st.spellDamage.addModifier({modSrc, ModifierOp::Flat, en->bonusSpellDamage, 0});
    if (en->bonusAspdPct != 0.0f) st.attackSpeedPct.addModifier({modSrc, ModifierOp::Flat, en->bonusAspdPct, 0});
    if (en->bonusSpellHaste != 0.0f) st.spellHastePct.addModifier({modSrc, ModifierOp::Flat, en->bonusSpellHaste, 0});
    if (en->bonusMeleeHaste != 0.0f) st.meleeHastePct.addModifier({modSrc, ModifierOp::Flat, en->bonusMeleeHaste, 0});
    if (en->bonusRangedHaste != 0.0f) st.rangedHastePct.addModifier({modSrc, ModifierOp::Flat, en->bonusRangedHaste, 0});
    if (en->bonusHaste != 0.0f) st.hastePct.addModifier({modSrc, ModifierOp::Flat, en->bonusHaste, 0});
    if (en->bonusArmor != 0.0f) st.armor.addModifier({modSrc, ModifierOp::BonusFlat, en->bonusArmor, 0});
    if (en->bonusHp != 0.0f) st.maxHp.addModifier({modSrc, ModifierOp::BonusFlat, en->bonusHp, 0});
    if (en->bonusMagicResist != 0.0f) st.magicResist.addModifier({modSrc, ModifierOp::Flat, en->bonusMagicResist, 0});
    if (en->bonusStr != 0.0f) st.strength.addModifier({modSrc, ModifierOp::Flat, en->bonusStr, 0});
    if (en->bonusAgi != 0.0f) st.agility.addModifier({modSrc, ModifierOp::Flat, en->bonusAgi, 0});
    if (en->bonusSta != 0.0f) st.stamina.addModifier({modSrc, ModifierOp::Flat, en->bonusSta, 0});
    if (en->bonusSpi != 0.0f) st.spirit.addModifier({modSrc, ModifierOp::Flat, en->bonusSpi, 0});
    if (en->bonusSpeedPct != 0.0f) st.moveSpeed.addModifier({modSrc, ModifierOp::Percent, en->bonusSpeedPct, 0});
    if (en->bonusCrit != 0.0f) st.critChance.addModifier({modSrc, ModifierOp::Flat, en->bonusCrit, 0});
    if (en->bonusCritDamage != 0.0f) {
        st.critMult.addModifier({modSrc, ModifierOp::Flat, en->bonusCritDamage, 0});
        st.spellCritMult.addModifier({modSrc, ModifierOp::Flat, en->bonusCritDamage, 0});
    }
    if (en->bonusDodge != 0.0f) st.dodgeChance.addModifier({modSrc, ModifierOp::Flat, en->bonusDodge, 0});
    if (en->bonusHit != 0.0f) st.hitChance.addModifier({modSrc, ModifierOp::Flat, en->bonusHit, 0});
    if (en->bonusSpellHit != 0.0f) st.spellHitChance.addModifier({modSrc, ModifierOp::Flat, en->bonusSpellHit, 0});
    recomputeWeaponSkillBonuses(e);
    recomputeDerivedAttributes(e);
}

void SimWorld::recomputeWeaponAndSetBonuses(entt::entity e) {
    if (!registry_.all_of<EquipmentComp, StatsComp, CombatComp>(e)) return;
    auto& eq = registry_.get<EquipmentComp>(e);
    auto& st = registry_.get<StatsComp>(e);
    auto& cm = registry_.get<CombatComp>(e);

    st.weaponMinDmg = 0.0f;
    st.weaponMaxDmg = 0.0f;
    st.weaponAttackSpeed = 0.0f;
    st.weaponRangeBonus = 0.0f;
    st.offHandWeaponMinDmg = 0.0f;
    st.offHandWeaponMaxDmg = 0.0f;
    st.offHandWeaponAttackSpeed = 0.0f;
    st.dualWielding = false;
    st.mainHandWeaponType = WeaponType::Unarmed;
    st.offHandWeaponType = WeaponType::None;
    st.usesRangedWeapon = (cm.projectileSpeed > 0.1f);
    st.activeArmorType = st.baseArmorType;
    eq.offHandLockedByTwoHand = false;

    const auto& mh = eq.slots[static_cast<std::size_t>(EquipSlot::MainHand)];
    const auto& oh = eq.slots[static_cast<std::size_t>(EquipSlot::OffHand)];
    if (mh.has_value()) {
        if (const auto* mp = bakedDb_.getItemById(ProtoId(mh->item.itemId))) {
            ScaledWeaponBaseDmg(mp->weaponMinDmg, mp->weaponMaxDmg, mh->item.weaponDmgScale,
                                st.weaponMinDmg, st.weaponMaxDmg);
            // Item prototypes store seconds-per-swing (WoW-style); StatsComp keeps attacks-per-second.
            st.weaponAttackSpeed = (mp->weaponAttackSpeed > 0.05f) ? (1.0f / mp->weaponAttackSpeed) : 0.0f;
            st.weaponRangeBonus = mp->weaponRangeBonus;
            if (mp->weaponType != WeaponType::None) {
                st.mainHandWeaponType = mp->weaponType;
                if (IsRangedWeaponType(mp->weaponType)) st.usesRangedWeapon = true;
            }
            if (mp->handedness == WeaponHandedness::TwoHand) {
                eq.offHandLockedByTwoHand = true;
            }
        }
    }
    if (oh.has_value() && !eq.offHandLockedByTwoHand) {
        if (const auto* op = bakedDb_.getItemById(ProtoId(oh->item.itemId))) {
            if (op->handedness == WeaponHandedness::OneHand) {
                // Off-hand swings independently with its own weapon damage (50% coefficient) and speed.
                ScaledWeaponBaseDmg(op->weaponMinDmg, op->weaponMaxDmg, oh->item.weaponDmgScale,
                                    st.offHandWeaponMinDmg, st.offHandWeaponMaxDmg);
                const float offHandAps = (op->weaponAttackSpeed > 0.05f) ? (1.0f / op->weaponAttackSpeed) : st.weaponAttackSpeed;
                st.offHandWeaponAttackSpeed = offHandAps;
                st.dualWielding = true;
                st.offHandWeaponType = (op->weaponType != WeaponType::None) ? op->weaponType : WeaponType::Sword1H;
            }
        }
    }
    if (auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
        const auto ensureLearned = [&](WeaponType wt) {
            const std::size_t idx = static_cast<std::size_t>(wt);
            if (idx > 0 && idx < WeaponSkillComp::kTypeCount && ws->skill[idx] <= 0) {
                ws->skill[idx] = 1;
            }
        };
        ensureLearned(st.mainHandWeaponType);
        if (st.offHandWeaponType != WeaponType::None) ensureLearned(st.offHandWeaponType);
    }
    cm.attackRange = st.baseAttackRange + st.weaponRangeBonus;
    // Feral (cat form) druid engages in melee range instead of swinging from caster range.
    if (const auto& uidRw = registry_.get<UnitIdentityComp>(e); uidRw.heroClass == HeroClass::Druid) {
        if (heroSpecRole(e) == CompanionRole::MeleeDps) {
            cm.attackRange = 2.1f;
            cm.projectileSpeed = 0.0f; // melee claw swings instead of caster bolts
        } else {
            cm.projectileSpeed = 19.0f;
        }
    }

    for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
        if (!eq.slots[i].has_value()) continue;
        if (const auto* ip = bakedDb_.getItemById(ProtoId(eq.slots[i]->item.itemId))) {
            if (ip->armorTypeGrant == "heavy") st.activeArmorType = ArmorType::Heavy;
        }
    }

    for (const auto& [sid, srcId] : eq.setModSources) {
        st.maxHp.removeBySource(srcId);
        st.armor.removeBySource(srcId);
        st.critChance.removeBySource(srcId);
        st.attackSpeedPct.removeBySource(srcId);
        st.spellHastePct.removeBySource(srcId);
        st.hastePct.removeBySource(srcId);
        st.attackDamage.removeBySource(srcId);
        st.moveSpeed.removeBySource(srcId);
        st.magicResist.removeBySource(srcId);
        st.hpRegenBonus.removeBySource(srcId);
        st.strength.removeBySource(srcId);
        st.agility.removeBySource(srcId);
        st.intelligence.removeBySource(srcId);
        st.stamina.removeBySource(srcId);
        st.spirit.removeBySource(srcId);
        st.hitChance.removeBySource(srcId);
        st.spellHitChance.removeBySource(srcId);
        st.attackPower.removeBySource(srcId);
        st.spellDamage.removeBySource(srcId);
        st.critMult.removeBySource(srcId);
        st.spellCritMult.removeBySource(srcId);
        st.resilience.removeBySource(srcId);
    }
    eq.activeSetCounts.clear();

    for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
        if (!eq.slots[i].has_value()) continue;
        if (const auto* ip = bakedDb_.getItemById(ProtoId(eq.slots[i]->item.itemId))) {
            if (!ip->setIdStr.empty()) eq.activeSetCounts[ip->setIdStr] += 1;
        }
    }

    // Iterate sorted: unordered_map order would make modifier insertion (and the world hash) non-deterministic.
    std::vector<std::string> setIds;
    setIds.reserve(eq.activeSetCounts.size());
    for (const auto& [sid, cnt] : eq.activeSetCounts) setIds.push_back(sid);
    std::sort(setIds.begin(), setIds.end());
    for (const auto& sid : setIds) {
        const int32_t count = eq.activeSetCounts[sid];
        const auto* sp = bakedDb_.getSetById(ProtoId(sid));
        if (!sp || count < 2) continue;
        uint64_t srcId = eq.setModSources.contains(sid) ? eq.setModSources[sid] : (nextSetModId_++);
        eq.setModSources[sid] = srcId;

        if (count >= 2) {
            if (sp->pieces2Hp != 0.0f) st.maxHp.addModifier({srcId, ModifierOp::BonusFlat, sp->pieces2Hp, 0});
            if (sp->pieces2Armor != 0.0f) st.armor.addModifier({srcId, ModifierOp::BonusFlat, sp->pieces2Armor, 0});
            if (sp->pieces2Crit != 0.0f) st.critChance.addModifier({srcId, ModifierOp::Flat, sp->pieces2Crit, 0});
            if (sp->pieces2AspdPct != 0.0f) st.attackSpeedPct.addModifier({srcId, ModifierOp::Flat, sp->pieces2AspdPct, 0});
        }
        if (count >= 4) {
            if (sp->pieces4DmgPct != 0.0f) {
                st.attackDamage.addModifier({srcId, ModifierOp::Percent, sp->pieces4DmgPct, 0});
                st.attackPower.addModifier({srcId, ModifierOp::Percent, sp->pieces4DmgPct, 0});
                st.spellDamage.addModifier({srcId, ModifierOp::Percent, sp->pieces4DmgPct, 0});
            }
            if (sp->pieces4SpeedPct != 0.0f) st.moveSpeed.addModifier({srcId, ModifierOp::Percent, sp->pieces4SpeedPct, 0});
            if (sp->pieces4MagicRes != 0.0f) st.magicResist.addModifier({srcId, ModifierOp::Flat, sp->pieces4MagicRes, 0});
            if (sp->pieces4HpRegen != 0.0f) st.hpRegenBonus.addModifier({srcId, ModifierOp::Flat, sp->pieces4HpRegen, 0});
        }
        if (count >= 6) {
            if (sp->pieces6Hp != 0.0f) st.maxHp.addModifier({srcId, ModifierOp::BonusFlat, sp->pieces6Hp, 0});
            if (sp->pieces6Armor != 0.0f) st.armor.addModifier({srcId, ModifierOp::BonusFlat, sp->pieces6Armor, 0});
            if (sp->pieces6Crit != 0.0f) st.critChance.addModifier({srcId, ModifierOp::Flat, sp->pieces6Crit, 0});
            if (sp->pieces6AspdPct != 0.0f) st.attackSpeedPct.addModifier({srcId, ModifierOp::Flat, sp->pieces6AspdPct, 0});
            if (sp->pieces6DmgPct != 0.0f) {
                st.attackDamage.addModifier({srcId, ModifierOp::Percent, sp->pieces6DmgPct, 0});
                st.attackPower.addModifier({srcId, ModifierOp::Percent, sp->pieces6DmgPct, 0});
                st.spellDamage.addModifier({srcId, ModifierOp::Percent, sp->pieces6DmgPct, 0});
            }
            if (sp->pieces6SpeedPct != 0.0f) st.moveSpeed.addModifier({srcId, ModifierOp::Percent, sp->pieces6SpeedPct, 0});
            if (sp->pieces6MagicRes != 0.0f) st.magicResist.addModifier({srcId, ModifierOp::Flat, sp->pieces6MagicRes, 0});
            if (sp->pieces6HpRegen != 0.0f) st.hpRegenBonus.addModifier({srcId, ModifierOp::Flat, sp->pieces6HpRegen, 0});
            if (sp->pieces6Str != 0.0f) st.strength.addModifier({srcId, ModifierOp::Flat, sp->pieces6Str, 0});
            if (sp->pieces6Agi != 0.0f) st.agility.addModifier({srcId, ModifierOp::Flat, sp->pieces6Agi, 0});
            if (sp->pieces6Int != 0.0f) st.intelligence.addModifier({srcId, ModifierOp::Flat, sp->pieces6Int, 0});
            if (sp->pieces6Sta != 0.0f) st.stamina.addModifier({srcId, ModifierOp::Flat, sp->pieces6Sta, 0});
            if (sp->pieces6Spi != 0.0f) st.spirit.addModifier({srcId, ModifierOp::Flat, sp->pieces6Spi, 0});
        }
        if (count >= 2) {
            if (sp->pieces2Hit != 0.0f) st.hitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces2Hit, 0});
            if (sp->pieces2SpellHit != 0.0f) st.spellHitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces2SpellHit, 0});
            if (sp->pieces2AttackPower != 0.0f) st.attackPower.addModifier({srcId, ModifierOp::Flat, sp->pieces2AttackPower, 0});
            if (sp->pieces2SpellDamage != 0.0f) st.spellDamage.addModifier({srcId, ModifierOp::Flat, sp->pieces2SpellDamage, 0});
            if (sp->pieces2Haste != 0.0f) st.hastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces2Haste, 0});
            if (sp->pieces2SpellHaste != 0.0f) st.spellHastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces2SpellHaste, 0});
            if (sp->pieces2Resilience != 0.0f) st.resilience.addModifier({srcId, ModifierOp::Flat, sp->pieces2Resilience, 0});
        }
        if (count >= 4) {
            if (sp->pieces4Hit != 0.0f) st.hitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces4Hit, 0});
            if (sp->pieces4SpellHit != 0.0f) st.spellHitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces4SpellHit, 0});
            if (sp->pieces4AttackPower != 0.0f) st.attackPower.addModifier({srcId, ModifierOp::Flat, sp->pieces4AttackPower, 0});
            if (sp->pieces4SpellDamage != 0.0f) st.spellDamage.addModifier({srcId, ModifierOp::Flat, sp->pieces4SpellDamage, 0});
            if (sp->pieces4Haste != 0.0f) st.hastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces4Haste, 0});
            if (sp->pieces4SpellHaste != 0.0f) st.spellHastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces4SpellHaste, 0});
            if (sp->pieces4Resilience != 0.0f) st.resilience.addModifier({srcId, ModifierOp::Flat, sp->pieces4Resilience, 0});
            if (sp->pieces4CritDamage != 0.0f) {
                st.critMult.addModifier({srcId, ModifierOp::Flat, sp->pieces4CritDamage, 0});
                st.spellCritMult.addModifier({srcId, ModifierOp::Flat, sp->pieces4CritDamage, 0});
            }
        }
        if (count >= 6) {
            if (sp->pieces6Hit != 0.0f) st.hitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces6Hit, 0});
            if (sp->pieces6SpellHit != 0.0f) st.spellHitChance.addModifier({srcId, ModifierOp::Flat, sp->pieces6SpellHit, 0});
            if (sp->pieces6AttackPower != 0.0f) st.attackPower.addModifier({srcId, ModifierOp::Flat, sp->pieces6AttackPower, 0});
            if (sp->pieces6SpellDamage != 0.0f) st.spellDamage.addModifier({srcId, ModifierOp::Flat, sp->pieces6SpellDamage, 0});
            if (sp->pieces6Haste != 0.0f) st.hastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces6Haste, 0});
            if (sp->pieces6SpellHaste != 0.0f) st.spellHastePct.addModifier({srcId, ModifierOp::Flat, sp->pieces6SpellHaste, 0});
            if (sp->pieces6Resilience != 0.0f) st.resilience.addModifier({srcId, ModifierOp::Flat, sp->pieces6Resilience, 0});
            if (sp->pieces6CritDamage != 0.0f) {
                st.critMult.addModifier({srcId, ModifierOp::Flat, sp->pieces6CritDamage, 0});
                st.spellCritMult.addModifier({srcId, ModifierOp::Flat, sp->pieces6CritDamage, 0});
            }
        }
    }
    // v39: Sync equipment-granted weapon abilities into AbilityBookComp
    {
        std::vector<std::string> desiredGranted;
        for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
            if (!eq.slots[i].has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(eq.slots[i]->item.itemId));
            if (!ip || ip->grantAbilityId.empty()) continue;
            if (!bakedDb_.getAbilityById(ProtoId(ip->grantAbilityId))) continue;
            if (std::find(desiredGranted.begin(), desiredGranted.end(), ip->grantAbilityId) == desiredGranted.end()) {
                desiredGranted.push_back(ip->grantAbilityId);
            }
        }
        if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
            const auto* ttree = registry_.try_get<TalentTreeComp>(e);
            const auto* gc = registry_.try_get<GlyphComp>(e);
            for (const auto& prevAb : eq.grantedAbilities) {
                if (std::find(desiredGranted.begin(), desiredGranted.end(), prevAb) != desiredGranted.end()) continue;
                bool keepFromTalent = ttree && std::find(ttree->unlockedAbilities.begin(), ttree->unlockedAbilities.end(), prevAb) != ttree->unlockedAbilities.end();
                bool keepFromGlyph = false;
                if (gc) {
                    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
                        if (!gc->slotGrantedAbility[static_cast<std::size_t>(s)]) continue;
                        const std::string& gid = (s < kGlyphMajorSlotCount) ? gc->majorSlots[static_cast<std::size_t>(s)]
                                                                             : gc->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
                        if (const auto* gp = bakedDb_.getGlyphById(ProtoId(gid)); gp && gp->unlockAbilityId == prevAb) {
                            keepFromGlyph = true;
                            break;
                        }
                    }
                }
                if (!keepFromTalent && !keepFromGlyph) {
                    book->slots.erase(std::remove_if(book->slots.begin(), book->slots.end(),
                                                     [&](const AbilitySlot& sl) { return sl.abilityId == prevAb; }),
                                      book->slots.end());
                }
            }
            std::vector<std::string> activeGranted;
            for (const auto& abId : desiredGranted) {
                bool wasGranted = std::find(eq.grantedAbilities.begin(), eq.grantedAbilities.end(), abId) != eq.grantedAbilities.end();
                bool inBook = std::any_of(book->slots.begin(), book->slots.end(),
                                          [&](const AbilitySlot& sl) { return sl.abilityId == abId; });
                if (!inBook) {
                    book->slots.push_back({abId, 1, 0});
                    activeGranted.push_back(abId);
                } else if (wasGranted) {
                    activeGranted.push_back(abId);
                }
            }
            eq.grantedAbilities = std::move(activeGranted);
        }
    }
    recomputeWeaponSkillBonuses(e);
    recomputeDerivedAttributes(e);
}

bool SimWorld::equipFromInventory(EntityHandle h, int32_t invSlot) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    if (invSlot < 0 || invSlot >= static_cast<int32_t>(inv.slots.size())) return false;

    auto& eq = registry_.get<EquipmentComp>(e);
    auto& srcSlot = inv.slots[static_cast<std::size_t>(invSlot)];
    if (!srcSlot.has_value()) return false;

    const auto* ip = bakedDb_.getItemById(ProtoId(srcSlot->itemId));
    if (!ip || ip->equipSlot == EquipSlot::None) return false;

    // Enforce Class Armor Proficiency (Cloth / Leather / Mail / Plate)!
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (ip->armorClass != ArmorClass::None && !CanClassWearArmor(uid.heroClass, ip->armorClass)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("{}无法穿戴{}!", HeroClassNameZh(uid.heroClass), ArmorClassNameZh(ip->armorClass)),
                         pos.x, pos.y);
        return false;
    }
    // Class-locked set pieces (职业套装) can only be worn by their own class.
    if (!ip->classRestriction.empty() && uid.heroClass != HeroClass::None &&
        ip->classRestriction != HeroClassKey(uid.heroClass)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("{}无法穿戴其他职业的套装装备!", HeroClassNameZh(uid.heroClass)), pos.x, pos.y);
        return false;
    }

    // Enforce hero level requirement by item tier:
    //   Lv.1-39 max T0 (req=1), Lv.40-59 max T1 (req=40), T2+ requires at least Lv.60.
    const int32_t reqHeroLv = ip->effectiveReqHeroLevel();
    if (!bypassEquipLevelCheck_ && reqHeroLv > 1 && uid.isHero) {
        const int32_t curHeroLv = std::max(1, getHeroLevel(h));
        if (curHeroLv < reqHeroLv) {
            auto pos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("需要等级 Lv.{} 才能穿戴 {} (当前 Lv.{})!",
                                         reqHeroLv,
                                         bakedDb_.stringTable().lookup(ip->nameKey),
                                         curHeroLv),
                             pos.x, pos.y);
            return false;
        }
    }

    // v37: Reputation-gated equipment (item.req_faction + item.req_standing_min).
    if (!bypassEquipLevelCheck_ && !meetsReputationRequirement(uid.owner, ip->reqFaction, ip->reqStandingMin)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        const auto* rf = bakedDb_.getFactionById(ProtoId(ip->reqFaction));
        const std::string rname = rf ? bakedDb_.stringTable().lookup(rf->nameKey) : ip->reqFaction;
        const auto rst = static_cast<ob::ReputationStanding>(
            std::clamp(ip->reqStandingMin, 0, ob::ReputationStandingCount - 1));
        showFloatingText("需要 " + rname + " " + ob::ReputationStandingNameZh(rst) + " 声望才能装备", pos.x, pos.y);
        return false;
    }

    EquipSlot targetSlot = ip->equipSlot;
    if (targetSlot == EquipSlot::Ring1) {
        // Ring pool ("ring"/"ring1"): fill Ring1 first, then Ring2 when Ring1 is occupied.
        const auto& r1 = eq.slots[static_cast<std::size_t>(EquipSlot::Ring1)];
        const auto& r2 = eq.slots[static_cast<std::size_t>(EquipSlot::Ring2)];
        if (r1.has_value() && !r2.has_value()) targetSlot = EquipSlot::Ring2;
    }
    if (targetSlot == EquipSlot::MainHand && ip->handedness == WeaponHandedness::OneHand) {
        const auto& mh = eq.slots[static_cast<std::size_t>(EquipSlot::MainHand)];
        const auto& oh = eq.slots[static_cast<std::size_t>(EquipSlot::OffHand)];
        if (mh.has_value() && !oh.has_value() && !eq.offHandLockedByTwoHand) {
            if (const auto* mp = bakedDb_.getItemById(ProtoId(mh->item.itemId));
                mp && mp->handedness == WeaponHandedness::OneHand) {
                targetSlot = EquipSlot::OffHand;
            }
        }
    }

    ItemInstance incoming = *srcSlot;
    if (ip->bindType == "boe") incoming.bound = true; // 装备绑定：首次穿戴即绑定
    applyItemModifiers(e, incoming, false);
    srcSlot.reset();

    auto putBackToInv = [&](EquippedSlotItem oldEq) {
        applyItemModifiers(e, oldEq.item, false);
        if (oldEq.enchantModSourceId != 0) applyEnchantModifiers(e, oldEq.enchantModSourceId, "", false);
        for (uint64_t rsrc : oldEq.runeModSources) {
            if (rsrc != 0) applyRuneModifiers(e, rsrc, "", false);
        }
        for (auto& s : inv.slots) {
            if (!s.has_value()) { s = oldEq.item; return; }
        }
        auto pos = registry_.get<TransformComp>(e).pos;
        pushGroundItemInstance(oldEq.item, pos.x + 1.4f, pos.y);
    };

    if (ip->handedness == WeaponHandedness::TwoHand) {
        auto& oh = eq.slots[static_cast<std::size_t>(EquipSlot::OffHand)];
        if (oh.has_value()) { putBackToInv(std::move(*oh)); oh.reset(); }
    } else if (targetSlot == EquipSlot::OffHand) {
        auto& mh = eq.slots[static_cast<std::size_t>(EquipSlot::MainHand)];
        if (mh.has_value()) {
            if (const auto* mp = bakedDb_.getItemById(ProtoId(mh->item.itemId));
                mp && mp->handedness == WeaponHandedness::TwoHand) {
                putBackToInv(std::move(*mh));
                mh.reset();
            }
        }
    }

    auto& dst = eq.slots[static_cast<std::size_t>(targetSlot)];
    if (dst.has_value()) { putBackToInv(std::move(*dst)); dst.reset(); }

    EquippedSlotItem eqItem;
    eqItem.item = incoming;
    dst = eqItem;
    applyItemModifiers(e, incoming, true);
    recomputeWeaponAndSetBonuses(e);
    applyRunesForEquippedSlot(e, static_cast<std::size_t>(targetSlot));
    EventContext eqCtx;
    eqCtx.eventName = "OnItemEquip";
    eqCtx.triggeringUnit = h;
    eqCtx.eventText = incoming.itemId;
    deferredEvents_.push_back({"OnItemEquip", "", eqCtx});
    return true;
}

bool SimWorld::equipItemDirect(EntityHandle h, std::string_view itemId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    int32_t freeIdx = -1;
    for (std::size_t i = 0; i < inv.slots.size(); ++i) {
        if (!inv.slots[i].has_value()) { freeIdx = static_cast<int32_t>(i); break; }
    }
    if (freeIdx < 0) return false;
    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    if (!ip || ip->equipSlot == EquipSlot::None) return false;
    inv.slots[static_cast<std::size_t>(freeIdx)] = ItemInstance{nextItemInstId_++, ip->idStr, ip->maxCharges};
    if (ip->bindType == "bop") inv.slots[static_cast<std::size_t>(freeIdx)]->bound = true;
    return equipFromInventory(h, freeIdx);
}

bool SimWorld::unequipSlot(EntityHandle h, int32_t equipSlotIdx) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;

    auto& eq = registry_.get<EquipmentComp>(e);
    auto& inv = registry_.get<InventoryComp>(e);
    auto& slot = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!slot.has_value()) return false;

    int32_t freeInv = -1;
    for (std::size_t i = 0; i < inv.slots.size(); ++i) {
        if (!inv.slots[i].has_value()) { freeInv = static_cast<int32_t>(i); break; }
    }
    if (freeInv < 0) return false;

    EquippedSlotItem removed = std::move(*slot);
    slot.reset();
    applyItemModifiers(e, removed.item, false);
    if (removed.enchantModSourceId != 0) applyEnchantModifiers(e, removed.enchantModSourceId, "", false);
    for (uint64_t rsrc : removed.runeModSources) {
        if (rsrc != 0) applyRuneModifiers(e, rsrc, "", false);
    }
    inv.slots[static_cast<std::size_t>(freeInv)] = removed.item;
    recomputeWeaponAndSetBonuses(e);
    return true;
}

int32_t SimWorld::applyGearSet(EntityHandle h, const std::vector<std::string>& itemsBySlot) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(e)) return 0;
    const std::size_t n = EquipmentComp::kSlotCount;
    auto desiredFor = [&](std::size_t i) -> const std::string& {
        static const std::string kEmpty;
        return i < itemsBySlot.size() ? itemsBySlot[i] : kEmpty;
    };

    // 1) 卸下与目标方案不一致的已穿装备（放回背包，腾出槽位与双手/戒指池约束）
    {
        auto& eq = registry_.get<EquipmentComp>(e);
        for (std::size_t i = 0; i < n; ++i) {
            if (!eq.slots[i].has_value()) continue;
            if (eq.slots[i]->item.itemId == desiredFor(i)) continue;
            unequipSlot(h, static_cast<int32_t>(i));
        }
    }

    // 2) 从背包穿上方案里的装备（等槽位就绪后再穿，避免先穿后卸的抖动）
    int32_t changed = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const std::string& want = desiredFor(i);
        if (want.empty()) continue;
        {
            auto& eq = registry_.get<EquipmentComp>(e);
            if (eq.slots[i].has_value() && eq.slots[i]->item.itemId == want) continue;
        }
        int32_t bagSlot = -1;
        {
            auto& inv = registry_.get<InventoryComp>(e);
            for (std::size_t s = 0; s < inv.slots.size(); ++s) {
                if (inv.slots[s].has_value() && inv.slots[s]->itemId == want) {
                    bagSlot = static_cast<int32_t>(s);
                    break;
                }
            }
        }
        if (bagSlot < 0) continue;
        if (equipFromInventory(h, bagSlot)) ++changed;
    }
    // 3) 方案里指定为空的槽位：确认已卸下（第一步已处理），只统计本次实际换装数量
    return changed;
}

bool SimWorld::enchantEquipSlot(EntityHandle h, int32_t equipSlotIdx, std::string_view enchantId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;

    const auto* en = bakedDb_.getEnchantById(ProtoId(enchantId));
    if (!en) return false;

    auto& eq = registry_.get<EquipmentComp>(e);
    auto& slot = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!slot.has_value()) return false;

    if (!en->allowsEquipSlot(equipSlotIdx)) return false;

    if (slot->enchantModSourceId != 0) applyEnchantModifiers(e, slot->enchantModSourceId, "", false);
    else slot->enchantModSourceId = nextEnchantModId_++;

    slot->enchantId = en->idStr;
    applyEnchantModifiers(e, slot->enchantModSourceId, en->idStr, true);

    auto pos = registry_.get<TransformComp>(e).pos;
    showFloatingText("附魔: " + bakedDb_.stringTable().lookup(en->nameKey), pos.x, pos.y);
    playEffect("enchant", pos.x, pos.y);
    return true;
}

bool SimWorld::tryTriggerProc(EntityHandle attacker, std::string_view procKey, float chance, float cooldownSec,
                              const std::string& selfBuffId, float glowSec, const Color4& glowColor, std::string_view label) {
    entt::entity ae = resolveEntity(attacker);
    if (ae == entt::null || procKey.empty()) return false;
    if (const auto* idc = registry_.try_get<UnitIdentityComp>(ae); !idc || idc->dead) return false;

    const uint64_t mapKey = (static_cast<uint64_t>(attacker.pack()) << 32) ^ Fnv1a64(procKey);
    if (const auto it = procCooldowns_.find(mapKey); it != procCooldowns_.end() && it->second > tick_) return false;

    // chance <= 0 means unconditional (100%); (0..1] is the probability roll.
    const float p = (chance <= 0.0f) ? 1.0f : std::clamp(chance, 0.0f, 1.0f);
    if (p < 1.0f && procRng_.nextFloat01() >= p) return false;

    if (cooldownSec > 0.0f) {
        const int32_t cdTicks = std::max(1, static_cast<int32_t>(std::lround(cooldownSec * kFixedTickHz)));
        procCooldowns_[mapKey] = tick_ + static_cast<uint64_t>(cdTicks);
    } else {
        procCooldowns_.erase(mapKey);
    }

    float durSec = glowSec;
    if (!selfBuffId.empty() && selfBuffId.starts_with("buff.")) {
        // 十字军圣印之力固定 6s，低于红宝石 8s 与十字军武器附魔 10s 的 ICD（兼容旧 wmap 烘焙时长）。
        const float buffDurOverride = (selfBuffId == "buff.proc.crusader_light") ? 6.0f : -1.0f;
        addBuffFromSource(attacker, attacker, selfBuffId, buffDurOverride);
        if (const auto* bp = bakedDb_.getBuffById(ProtoId(selfBuffId)); bp && durSec <= 0.0f) {
            durSec = bp->duration;
        }
    }
    durSec = std::max(durSec, 0.35f);

    auto& combat = registry_.get<CombatComp>(ae);
    combat.procGlowUntilTick = std::max(combat.procGlowUntilTick,
                                        tick_ + static_cast<uint64_t>(std::lround(durSec * kFixedTickHz)));
    combat.procGlowColor = glowColor;

    const Vec2 pos = registry_.get<TransformComp>(ae).pos;
    VisualEvent ev;
    ev.kind = VisualEventKind::EffectBurst;
    ev.pos = pos;
    ev.height = terrain_.sampleHeight(pos.x, pos.y) + 0.85f;
    ev.textOrFx = "proc_sheen";
    ev.color = glowColor;
    ev.school = DamageSchool::Physical;
    ev.radius = 2.1f;
    ev.sourceUnit = attacker;
    pendingVisualEvents_.push_back(std::move(ev));
    if (!label.empty()) showFloatingText(std::string(label), pos.x, pos.y);
    return true;
}

void SimWorld::triggerWeaponEnchantOnHit(EntityHandle attacker, EntityHandle victim) {
    entt::entity ae = resolveEntity(attacker);
    if (ae == entt::null || !registry_.all_of<EquipmentComp>(ae)) return;
    const auto& eq = registry_.get<EquipmentComp>(ae);
    const int32_t slots[2] = {static_cast<int32_t>(EquipSlot::MainHand), static_cast<int32_t>(EquipSlot::OffHand)};
    for (int32_t idx : slots) {
        const auto& sl = eq.slots[static_cast<std::size_t>(idx)];
        if (!sl.has_value() || sl->enchantId.empty()) continue;
        const auto* en = bakedDb_.getEnchantById(ProtoId(sl->enchantId));
        if (!en) continue;
        if (!en->onHitBuffStr.empty()) addBuff(victim, en->onHitBuffStr, -1.0f);
        if (en->onHitLifesteal > 0.0f) {
            auto& st = registry_.get<StatsComp>(ae);
            st.hp = std::min(static_cast<float>(st.maxHp.value()), st.hp + en->onHitLifesteal);
            auto pos = registry_.get<TransformComp>(ae).pos;
            showFloatingText(std::format("+{:.0f} 圣光吸血", en->onHitLifesteal), pos.x, pos.y);
            tryTriggerProc(attacker, en->idStr + ":lifesteal_sheen", 0.0f, 1.5f, "", 1.8f, en->glowColor, "");
        }
        const bool hasSelfBuff = !en->procSelfBuffStr.empty() && en->procSelfBuffStr.starts_with("buff.");
        const bool wantsGlow = en->procGlowSec > 0.0f && !hasSelfBuff;
        if (hasSelfBuff || wantsGlow) {
            tryTriggerProc(attacker, en->idStr, en->procChance, en->procCooldownSec,
                           en->procSelfBuffStr, en->procGlowSec > 0.0f ? en->procGlowSec : 4.0f, en->glowColor,
                           "附魔触发!");
        }
    }
}

float SimWorld::getUnitDps(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null ? registry_.get<StatsComp>(e).computeExpectedDps() : 0.0f;
}

int32_t SimWorld::getActiveSetPieces(EntityHandle h, std::string_view setId) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) return 0;
    const auto& eq = registry_.get<EquipmentComp>(e);
    auto it = eq.activeSetCounts.find(std::string(setId));
    return it != eq.activeSetCounts.end() ? it->second : 0;
}

std::string SimWorld::getUnitAIState(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<MonsterAIComp>(e)) return "Idle";
    switch (registry_.get<MonsterAIComp>(e).state) {
        case AIState::Idle: return "Idle";
        case AIState::Patrol: return "Patrol";
        case AIState::Chase: return "Chase";
        case AIState::Combat: return "Combat";
        case AIState::Flee: return "Flee";
        case AIState::ReturnLeash: return "ReturnLeash";
    }
    return "Idle";
}

void SimWorld::tryAutoSynthesizeRecipes(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return;
    auto& inv = registry_.get<InventoryComp>(e);

    for (const auto& recipeItem : bakedDb_.items()) {
        if (recipeItem.recipeInputs.empty()) continue;
        std::vector<std::size_t> matchedSlots;
        bool allFound = true;
        for (const auto& reqId : recipeItem.recipeInputs) {
            bool found = false;
            for (std::size_t s = 0; s < inv.slots.size(); ++s) {
                if (inv.slots[s].has_value() && inv.slots[s]->itemId == reqId &&
                    std::find(matchedSlots.begin(), matchedSlots.end(), s) == matchedSlots.end()) {
                    matchedSlots.push_back(s);
                    found = true;
                    break;
                }
            }
            if (!found) { allFound = false; break; }
        }
        if (allFound && !matchedSlots.empty()) {
            // Remove input items and their modifiers cleanly
            for (std::size_t s : matchedSlots) {
                applyItemModifiers(e, *inv.slots[s], false);
                inv.slots[s].reset();
            }
            // Place synthesized legendary item in the first freed slot!
            ItemInstance crafted{nextItemInstId_++, recipeItem.idStr, recipeItem.maxCharges};
            if (recipeItem.bindType == "bop") crafted.bound = true;
            inv.slots[matchedSlots.front()] = crafted;
            applyItemModifiers(e, crafted, true);

            auto pos = registry_.get<TransformComp>(e).pos;
            std::string disp = bakedDb_.stringTable().lookup(recipeItem.nameKey);
            showFloatingText("合成: " + disp, pos.x, pos.y);
            playEffect("craft", pos.x, pos.y);
            break;
        }
    }
}

bool SimWorld::giveItem(EntityHandle h, std::string_view itemId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    if (!ip) return false;

    auto& inv = registry_.get<InventoryComp>(e);
    const int32_t maxStack = std::max(1, ip->maxStack);
    // Items declaring max_stack > 1 merge into an existing stack before taking a new slot.
    if (maxStack > 1) {
        for (auto& slot : inv.slots) {
            if (slot.has_value() && slot->itemId == ip->idStr && slot->stackCount < maxStack) {
                ++slot->stackCount;
                notifyQuestItemCollected(h, ip->idStr);
                return true;
            }
        }
    } else if (ip->itemKind == "consumable") {
        // Legacy: consumables without max_stack merge their charges into the first matching slot
        for (auto& slot : inv.slots) {
            if (slot.has_value() && slot->itemId == ip->idStr) {
                slot->charges += std::max(1, ip->maxCharges);
                notifyQuestItemCollected(h, ip->idStr);
                return true;
            }
        }
    }
    for (auto& slot : inv.slots) {
        if (!slot.has_value()) {
            ItemInstance inst{nextItemInstId_++, ip->idStr, ip->maxCharges, 1};
            if (ip->bindType == "bop") inst.bound = true; // 拾取绑定：获得即绑定
            slot = inst;
            if (ip->equipSlot == EquipSlot::None) {
                applyItemModifiers(e, inst, true);
            }
            tryAutoSynthesizeRecipes(h);
            EventContext pickCtx;
            pickCtx.eventName = "OnItemPickup";
            pickCtx.triggeringUnit = h;
            pickCtx.eventText = ip->idStr;
            deferredEvents_.push_back({"OnItemPickup", "", pickCtx});
            notifyQuestItemCollected(h, ip->idStr);
            return true;
        }
    }
    return false;
}

void SimWorld::pushGroundItemInstance(const ItemInstance& inst, float x, float y) {
    x = std::clamp(x, 0.5f, terrain_.worldWidth() - 0.5f);
    y = std::clamp(y, 0.5f, terrain_.worldHeight() - 0.5f);
    GroundItemEntity g;
    g.id = nextGroundItemId_++;
    g.itemId = inst.itemId;
    g.pos = {x, y};
    g.charges = inst.charges;
    g.stackCount = inst.stackCount;
    g.pickupRadius = 1.15f;
    g.instance = inst;
    groundItems_.push_back(std::move(g));
}

int32_t SimWorld::giveGroundItemStack(EntityHandle h, GroundItemEntity& g) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return 0;
    const auto* ip = bakedDb_.getItemById(ProtoId(g.itemId));
    if (!ip || g.stackCount <= 0) return 0;

    int32_t given = 0;
    const bool preserveInstance = g.instance.has_value() &&
                                  (ip->itemKind == "equipment" || !g.instance->affixes.empty() ||
                                   !g.instance->runes[0].empty() || !g.instance->runes[1].empty() ||
                                   !g.instance->runes[2].empty());
    if (!preserveInstance) {
        while (g.stackCount - given > 0 && giveItem(h, g.itemId)) ++given;
        g.stackCount -= given;
        return given;
    }

    auto& inv = registry_.get<InventoryComp>(e);
    while (given < g.stackCount) {
        auto it = std::find_if(inv.slots.begin(), inv.slots.end(), [](const auto& s) { return !s.has_value(); });
        if (it == inv.slots.end()) break;
        ItemInstance inst = *g.instance;
        inst.instanceId = nextItemInstId_++;
        inst.stackCount = 1;
        if (ip->bindType == "bop") inst.bound = true; // 拾取绑定：获得即绑定
        *it = inst;
        if (ip->equipSlot == EquipSlot::None) applyItemModifiers(e, inst, true);
        EventContext pickCtx;
        pickCtx.eventName = "OnItemPickup";
        pickCtx.triggeringUnit = h;
        pickCtx.eventText = ip->idStr;
        deferredEvents_.push_back({"OnItemPickup", "", pickCtx});
        notifyQuestItemCollected(h, ip->idStr);
        ++given;
    }
    g.stackCount -= given;
    g.instance->stackCount = g.stackCount;
    return given;
}

bool SimWorld::useItemSlot(EntityHandle h, int32_t slotIndex) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    if (slotIndex < 0 || slotIndex >= static_cast<int32_t>(inv.slots.size())) return false;
    auto& slot = inv.slots[static_cast<std::size_t>(slotIndex)];
    if (!slot.has_value()) return false;

    const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
    if (!ip) return false;
    // Use effects are only valid for consumables; a non-consumable with a use effect would
    // otherwise be an infinite heal/buff button.
    if (ip->itemKind != "consumable") return false;
    const bool teachesMount = !ip->teachesMount.empty();
    const bool teachesGlyph = !ip->teachesGlyph.empty();
    const bool hasUseEffect = ip->healOnUse > 0.0f || ip->manaOnUse > 0.0f ||
                              ip->healPctOnUse > 0.0f || ip->manaPctOnUse > 0.0f || !ip->useBuffStr.empty() ||
                              teachesMount || teachesGlyph;
    if (!hasUseEffect) return false;
    // v48: 带使用冷却的道具（生命/魔法药水等）共享同一冷却，冷却期间不可再次饮用且不消耗次数。
    const bool usesItemCooldown = ip->useCooldownSec > 0.0f;
    if (usesItemCooldown) {
        if (const auto* cd = registry_.try_get<ItemUseCooldownComp>(e); cd && cd->remainingTicks > 0) {
            auto cdPos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("物品冷却中 {:.1f}s", cd->remainingTicks / static_cast<float>(kFixedTickHz)),
                             cdPos.x, cdPos.y);
            return false;
        }
    }
    auto& st = registry_.get<StatsComp>(e);
    auto pos = registry_.get<TransformComp>(e).pos;
    if (ip->addRuneSocket > 0) {
        showFloatingText("请在背包中左键点击该物品，选择要打孔的传奇装备", pos.x, pos.y);
        return false;
    }

    bool used = false;
    if (ip->healOnUse > 0.0f || ip->healPctOnUse > 0.0f) {
        const float maxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
        const float healAmt = ip->healOnUse + maxHp * ip->healPctOnUse;
        st.hp = std::min(maxHp, st.hp + healAmt);
        if (ip->healPctOnUse > 0.0f) {
            showFloatingText(std::format("+{:.0f} 生命 ({:.0f}%)", healAmt, ip->healPctOnUse * 100.0f), pos.x, pos.y);
        } else {
            showFloatingText(std::format("+{:.0f} 生命", healAmt), pos.x, pos.y);
        }
        used = true;
    }
    if (ip->manaOnUse > 0.0f || ip->manaPctOnUse > 0.0f) {
        const float maxMana = std::max(0.0f, static_cast<float>(st.maxMana.value()));
        const float manaAmt = ip->manaOnUse + maxMana * ip->manaPctOnUse;
        st.mana = std::min(maxMana, st.mana + manaAmt);
        if (ip->manaPctOnUse > 0.0f) {
            showFloatingText(std::format("+{:.0f} {} ({:.0f}%)", manaAmt, ResourceTypeNameZh(st.resourceType),
                                         ip->manaPctOnUse * 100.0f), pos.x, pos.y);
        } else {
            showFloatingText(std::format("+{:.0f} {}", manaAmt, ResourceTypeNameZh(st.resourceType)), pos.x, pos.y);
        }
        used = true;
    }
    if (!ip->useBuffStr.empty()) {
        addBuff(h, ip->useBuffStr, -1.0f);
        playEffect("buff", pos.x, pos.y);
        used = true;
    }
    // v37: 坐骑/雕文解锁消耗品(teaches_mount / teaches_glyph)。已拥有时不消耗道具。
    if (teachesMount) {
        const auto* mp = bakedDb_.getMountById(ProtoId(ip->teachesMount));
        if (mp) {
            const int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
            if (!learnMount(owner, mp->idStr)) {
                showFloatingText("已经拥有该坐骑", pos.x, pos.y);
                return false;
            }
            showFloatingText("解锁坐骑: " + bakedDb_.stringTable().lookup(mp->nameKey), pos.x, pos.y);
            playEffect("level_up", pos.x, pos.y);
            used = true;
        }
    }
    if (teachesGlyph) {
        const auto* gp = bakedDb_.getGlyphById(ProtoId(ip->teachesGlyph));
        if (gp) {
            if (!learnGlyph(h, gp->idStr)) {
                showFloatingText("无法学会该雕文(已学会或职业不符)", pos.x, pos.y);
                return false;
            }
            used = true;
        }
    }
    if (!used) return false;

    // v48: 成功饮用后开启共享冷却（生命药水/魔法药水共用同一冷却计时）。
    if (usesItemCooldown) {
        const int32_t cdTicks = std::max(1, static_cast<int32_t>(std::lround(
            ip->useCooldownSec * static_cast<float>(kFixedTickHz))));
        auto& cd = registry_.get_or_emplace<ItemUseCooldownComp>(e);
        cd.remainingTicks = std::max(cd.remainingTicks, cdTicks);
    }

    {
        --slot->charges;
        if (slot->charges <= 0) {
            if (slot->stackCount > 1) {
                --slot->stackCount;
                slot->charges = std::max(1, ip->maxCharges);
            } else {
                applyItemModifiers(e, *slot, false);
                slot.reset();
            }
        }
    }
    EventContext useCtx;
    useCtx.eventName = "OnItemUse";
    useCtx.triggeringUnit = h;
    useCtx.eventText = ip->idStr;
    deferredEvents_.push_back({"OnItemUse", "", useCtx});
    return true;
}

bool SimWorld::dropItemSlot(EntityHandle h, int32_t slotIndex) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    if (slotIndex < 0 || slotIndex >= static_cast<int32_t>(inv.slots.size())) return false;
    auto& slot = inv.slots[static_cast<std::size_t>(slotIndex)];
    if (!slot.has_value()) return false;
    if (slot->bound) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("已绑定物品无法丢弃", pos.x, pos.y);
        return false;
    }

    ItemInstance dropped = *slot;
    applyItemModifiers(e, dropped, false);
    slot.reset();

    auto pos = registry_.get<TransformComp>(e).pos;
    // Drop slightly offset so hero doesn't immediately re-pick on the exact same tick
    pushGroundItemInstance(dropped, pos.x + 1.6f, pos.y);
    EventContext dropCtx;
    dropCtx.eventName = "OnItemDrop";
    dropCtx.triggeringUnit = h;
    dropCtx.eventText = dropped.itemId;
    deferredEvents_.push_back({"OnItemDrop", "", dropCtx});
    return true;
}

bool SimWorld::hasItem(EntityHandle h, std::string_view itemId) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    const auto& inv = registry_.get<InventoryComp>(e);
    for (const auto& s : inv.slots) {
        if (s.has_value() && s->itemId == itemId) return true;
    }
    return false;
}

void SimWorld::spawnGroundItem(std::string_view itemId, float x, float y, bool rollLootAffixes) {
    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    if (!ip) return;
    ItemInstance inst{nextItemInstId_++, ip->idStr, ip->maxCharges, 1};
    if (rollLootAffixes) {
        inst.affixes = RollRandomItemAffixes(*ip, lootAffixRng_);
        inst.weaponDmgScale = RollWeaponDamageScale(*ip, lootAffixRng_);
    }
    pushGroundItemInstance(inst, x, y);
}

bool SimWorld::pickupGroundItem(EntityHandle h, uint64_t groundItemId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero) return false;
    auto it = std::find_if(groundItems_.begin(), groundItems_.end(),
                           [groundItemId](const GroundItemEntity& g) { return g.id == groundItemId; });
    if (it == groundItems_.end()) return false;
    const Vec2 heroPos = registry_.get<TransformComp>(e).pos;
    if (Vec2::distanceSq(heroPos, it->pos) > 6.0f * 6.0f) {
        showFloatingText("距离太远", it->pos.x, it->pos.y);
        return false;
    }
    bool anyGiven = false;
    while (it->stackCount > 0 && giveGroundItemStack(h, *it) > 0) {
        anyGiven = true;
    }
    if (!anyGiven) {
        showFloatingText("背包已满!", it->pos.x, it->pos.y);
        return false;
    }
    if (const auto* ip = bakedDb_.getItemById(ProtoId(it->itemId))) {
        showFloatingText("拾取: " + bakedDb_.stringTable().lookup(ip->nameKey), it->pos.x, it->pos.y);
    }
    if (it->stackCount <= 0) groundItems_.erase(it);
    return true;
}

// ---- Equipment Durability ----
void SimWorld::wearHeroEquipment(entt::entity e, float damageAmount) {
    auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!eq) return;
    auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
    meta.durabilityWearAccum += static_cast<int32_t>(std::min(damageAmount, 200.0f));
    const int32_t steps = meta.durabilityWearAccum / 40; // one durability point per 40 damage taken
    if (steps <= 0) return;
    meta.durabilityWearAccum -= steps * 40;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    for (int32_t s = 0; s < steps; ++s) {
        for (std::size_t tries = 0; tries < EquipmentComp::kSlotCount; ++tries) {
            const std::size_t idx = static_cast<std::size_t>(meta.durabilityWearStep++) % EquipmentComp::kSlotCount;
            auto& slot = eq->slots[idx];
            if (!slot.has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
            if (!ip || ip->maxDurability <= 0) continue;
            const int32_t cur = ItemDurabilityNow(slot->item, *ip);
            if (cur <= 0) continue;
            slot->item.durability = cur - 1;
            if (slot->item.durability <= 0) {
                applyItemModifiers(e, slot->item, false); // broken: strip stats until repaired
                recomputeWeaponAndSetBonuses(e);
                showFloatingText(std::format("装备损坏: {}", bakedDb_.stringTable().lookup(ip->nameKey)), pos.x, pos.y);
            }
            break;
        }
    }
}

void SimWorld::damageAllHeroEquipment(entt::entity e, int32_t percentLoss) {
    auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!eq) return;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    bool anyBroken = false;
    for (auto& slot : eq->slots) {
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
        if (!ip || ip->maxDurability <= 0) continue;
        const int32_t cur = ItemDurabilityNow(slot->item, *ip);
        if (cur <= 0) continue;
        const int32_t loss = std::max(1, ip->maxDurability * percentLoss / 100);
        slot->item.durability = std::max(0, cur - loss);
        if (slot->item.durability <= 0) {
            anyBroken = true;
            applyItemModifiers(e, slot->item, false);
            showFloatingText(std::format("装备损坏: {}", bakedDb_.stringTable().lookup(ip->nameKey)), pos.x, pos.y);
        }
    }
    if (anyBroken) recomputeWeaponAndSetBonuses(e);
}

int32_t SimWorld::repairEquipmentCost(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    const auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!eq) return 0;
    int32_t missing = 0;
    for (const auto& slot : eq->slots) {
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
        if (!ip || ip->maxDurability <= 0) continue;
        missing += std::max(0, ip->maxDurability - ItemDurabilityNow(slot->item, *ip));
    }
    return (missing + 3) / 4; // 0.25 gold per durability point, rounded up
}

bool SimWorld::repairEquipment(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const int32_t cost = repairEquipmentCost(h);
    if (cost <= 0) {
        showFloatingText("装备耐久完好", pos.x, pos.y);
        return false;
    }
    if (id.owner <= 0 || id.owner >= 8) return false;
    if (playerGold_[static_cast<std::size_t>(id.owner)] < cost) {
        showFloatingText(std::format("金币不足，修理需要 {} 金", cost), pos.x, pos.y);
        return false;
    }
    playerGold_[static_cast<std::size_t>(id.owner)] -= cost;
    auto& eq = registry_.get<EquipmentComp>(e);
    for (auto& slot : eq.slots) {
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
        if (!ip || ip->maxDurability <= 0) continue;
        const int32_t cur = ItemDurabilityNow(slot->item, *ip);
        if (cur >= ip->maxDurability) continue;
        slot->item.durability = ip->maxDurability;
        if (cur <= 0) applyItemModifiers(e, slot->item, true); // re-enable broken item stats
    }
    recomputeWeaponAndSetBonuses(e);
    showFloatingText(std::format("装备已修复 (-{} 金)", cost), pos.x, pos.y);
    return true;
}

// ---- Multi-Slot Ability Book System ----
bool SimWorld::upgradeAbility(EntityHandle h, std::string_view abilityId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp, AbilityBookComp>(e)) return false;
    auto& prog = registry_.get<HeroProgressComp>(e);
    if (prog.skillPoints <= 0) return false;
    auto& book = registry_.get<AbilityBookComp>(e);
    const auto* ab = bakedDb_.getAbilityById(ProtoId(abilityId));
    if (!ab) return false;

    for (auto& slot : book.slots) {
        if (slot.abilityId == ab->idStr) {
            if (slot.level >= ab->maxLevel) return false;
            ++slot.level;
            --prog.skillPoints;
            auto pos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("技能升级: {} Lv.{}", bakedDb_.stringTable().lookup(ab->nameKey), slot.level),
                             pos.x, pos.y);
            playEffect("level_up", pos.x, pos.y);
            return true;
        }
    }
    // Learn brand-new ability into book
    book.slots.push_back({ab->idStr, 1, 0});
    --prog.skillPoints;
    auto pos = registry_.get<TransformComp>(e).pos;
    showFloatingText("习得技能: " + bakedDb_.stringTable().lookup(ab->nameKey), pos.x, pos.y);
    playEffect("level_up", pos.x, pos.y);
    return true;
}

bool SimWorld::castAbilitySlot(EntityHandle h, int32_t slotIndex, float x, float y) {
    return castAbilitySlotOnTarget(h, slotIndex, kInvalidEntity, x, y);
}

bool SimWorld::castAbilitySlotOnTarget(EntityHandle h, int32_t slotIndex, EntityHandle explicitTarget, float x, float y) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<AbilityBookComp>(e)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const auto& bl = registry_.get<BuffListComp>(e);
    if (bl.isPolymorphed() || bl.isStunned() || bl.isSilenced()) return false;

    auto& book = registry_.get<AbilityBookComp>(e);
    if (slotIndex < 0 || slotIndex >= static_cast<int32_t>(book.slots.size())) return false;
    auto& slot = book.slots[static_cast<std::size_t>(slotIndex)];

    const auto* ab = bakedDb_.getAbilityById(ProtoId(slot.abilityId));
    if (!ab || ab->isPassive) return false;

    // WoW implicit-target resolution: validate the click / explicit target against target_type
    // before any resource (mana / cooldown / GCD / combo point) is spent.
    float tx = x, ty = y;
    EntityHandle targetUnit = kInvalidEntity;
    if (!resolveCastTarget(e, *ab, x, y, tx, ty, targetUnit, false, explicitTarget)) return false;
    // Support spells with target_type=self (e.g. Power Word: Shield) may explicitly shield a party ally.
    if (ab->hitsAllies && ab->spellEffect == "shield" && explicitTarget.valid() &&
        isPartySupportTarget(h, explicitTarget)) {
        targetUnit = explicitTarget;
    }

    // P0-5: 视线遮挡 —— 单体/地面目标技能必须能看到目标点（墙/悬崖/建筑阻挡）
    if (ab->targetType == "unit_enemy" || ab->targetType == "unit_ally" || ab->targetType == "point_ground") {
        const Vec2 cpos = registry_.get<TransformComp>(e).pos;
        if (!hasCombatLineOfSight(cpos, {tx, ty}, registry_.get<UnitIdentityComp>(e).movementType)) {
            showFloatingText("视线被阻挡", cpos.x, cpos.y);
            return false;
        }
    }

    auto& st = registry_.get<StatsComp>(e);
    const auto& uid = registry_.get<UnitIdentityComp>(e);

    // School Lockout gate (after being kicked/interrupted, all spells of that school are locked!)
    if (st.isSchoolLocked(ab->damageSchool)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        const float remSec = static_cast<float>(st.schoolLockoutTicks[static_cast<std::size_t>(ab->damageSchool)]) * kFixedDt;
        showFloatingText(std::format("{}系已锁定 ({:.1f}s)!", DamageSchoolNameZh(ab->damageSchool), remSec), pos.x, pos.y);
        return false;
    }

    // WoW Global Cooldown (GCD) + 300ms Spell Queue Buffer for Hero casts (preserves targetUnit handle!)
    if (uid.isHero && ab->triggersGcd) {
        int32_t blockTicks = st.gcdTicks;
        if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
            blockTicks = std::max(blockTicks, ch->remainingTicks);
        }
        if (blockTicks > 0) {
            if (blockTicks <= StatsComp::kSpellQueueWindowTicks &&
                slot.cooldownTicks <= StatsComp::kSpellQueueWindowTicks) {
                book.queuedSpell = {true, slotIndex, {tx, ty}, targetUnit, blockTicks + 3};
            }
            return false;
        }
    }

    if (slot.cooldownTicks > 0) {
        if (uid.isHero && slot.cooldownTicks <= StatsComp::kSpellQueueWindowTicks) {
            int32_t waitTicks = slot.cooldownTicks;
            if (ab->triggersGcd) waitTicks = std::max(waitTicks, st.gcdTicks);
            if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
                waitTicks = std::max(waitTicks, ch->remainingTicks);
            }
            if (waitTicks <= StatsComp::kSpellQueueWindowTicks) {
                book.queuedSpell = {true, slotIndex, {tx, ty}, targetUnit, waitTicks + 3};
            }
        }
        return false;
    }

    // Rogue Finishers (comboDelta < 0) strictly require at least 1 Combo Point (do not spend Energy or trigger CD at 0 CP!)
    if (st.resourceType == ResourceType::Energy && ab->comboDelta < 0 && st.comboPoints <= 0) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("需要连击点数!", pos.x, pos.y);
        return false;
    }

    // Warlock Soul Shards: Soul Fire requires at least 1 shard (deducted when the payload resolves).
    if (uid.isHero && ab->idStr == "ability.warlock.soul_fire" && st.soulShards <= 0) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("需要灵魂碎片!", pos.x, pos.y);
        return false;
    }

    TalentAbilityMods tmods = computeTalentAbilityMods(e, slot.abilityId);
    // Monsters are cooldown-driven casters: their abilities never require or consume mana.
    float mpCost = uid.isHero ? ab->manaCostAtLevel(slot.level) * tmods.manaMult : 0.0f;
    if (ab->spellEffect == "taunt") mpCost = 0.0f; // Taunt never costs Rage/Mana (engine-enforced across all map DBs)
    if (st.mana < mpCost) {
        auto pos = registry_.get<TransformComp>(e).pos;
        const char* lackMsg = (st.resourceType == ResourceType::Rage)   ? "怒气不足!"
                            : (st.resourceType == ResourceType::Energy) ? "能量不足!"
                            : (st.resourceType == ResourceType::Focus)  ? "集中值不足!"
                            : "法力不足!";
        showFloatingText(lackMsg, pos.x, pos.y);
        return false;
    }

    st.mana -= mpCost;
    if (st.resourceType == ResourceType::Mana && mpCost > 0.01f) {
        st.lastManaSpendTick = tick_ + 1;
    }
    // Only hostile targeted casts start combat immediately (so a cast bar targeting an enemy
    // enters combat at cast start). Self/ally buffs and taunt do NOT start combat here:
    // taunt starts combat inside its effect only when at least one enemy is actually taunted,
    // and damaging effects mark combat when they actually connect (applyDamage).
    const bool hostileTarget = targetUnit.valid() &&
                               getUnitOwner(targetUnit) != uid.owner &&
                               alliance_.isEnemy(uid.owner, getUnitOwner(targetUnit));
    if (ab->spellEffect != "taunt" && hostileTarget) {
        st.lastCombatTick = tick_ + 1;
        if (!st.wasInCombat) {
            st.wasInCombat = true;
            if (uid.isHero) {
                auto p = registry_.get<TransformComp>(e).pos;
                showFloatingText("⚔ 进入战斗", p.x, p.y);
            }
        }
    }
    if (st.resourceType == ResourceType::Energy && ab->comboDelta > 0) {
        int32_t prevCp = st.comboPoints;
        st.comboPoints = std::min(st.maxComboPoints, st.comboPoints + ab->comboDelta);
        if (st.comboPoints > prevCp) {
            auto cpPos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("+{}★ 连击({}/{})", st.comboPoints - prevCp, st.comboPoints, st.maxComboPoints),
                             cpPos.x, cpPos.y);
        }
    }
    slot.cooldownTicks = std::max(1, static_cast<int32_t>(std::lround(ab->cooldownAtLevel(slot.level) * tmods.cdMult * kFixedTickHz)));
    if (uid.isHero && ab->triggersGcd) {
        const bool isPhys = (ab->damageSchool == DamageSchool::Physical);
        const bool isRanged = isPhys && (st.usesRangedWeapon || ab->castRange > 5.0f);
        st.gcdTotalTicks = st.effectiveGcdTicks(isPhys, isRanged);
        st.gcdTicks = st.gcdTotalTicks;
    }
    book.queuedSpell.active = false;

    castAbilityAtPointInternal(h, slot.abilityId, tx, ty, slot.level, targetUnit);
    // WoW StartAttack: casting an offensive ability on a hostile target already inside melee reach
    // begins auto-attack so the hero keeps swinging between casts. Casters out of reach are left alone
    // (no surprise chase into melee) and an active cast/channel blocks the swing.
    if (uid.isHero && targetUnit.valid() && getUnitOwner(targetUnit) != 1) {
        const auto* castCh = registry_.try_get<ChannelingComp>(e);
        const auto& ordComp = registry_.get<OrderComp>(e);
        if ((!castCh || !castCh->active) && ordComp.kind == OrderKind::Idle) {
            entt::entity attackTe = resolveEntity(targetUnit);
            if (attackTe != entt::null) {
                const auto& combatComp = registry_.get<CombatComp>(e);
                const Vec2 d = registry_.get<TransformComp>(attackTe).pos - registry_.get<TransformComp>(e).pos;
                if (Vec2::distance({0.0f, 0.0f}, d) <= combatComp.attackRange + 0.6f) {
                    orderAttackUnit(h, targetUnit);
                }
            }
        }
    }
    return true;
}

// ---- Talent Tree System ----
SimWorld::TalentAbilityMods SimWorld::computeTalentAbilityMods(entt::entity e, std::string_view abilityId) const {
    TalentAbilityMods out;
    if (e == entt::null || abilityId.empty()) return out;
    const auto* tree = registry_.try_get<TalentTreeComp>(e);
    const auto* glyphs = registry_.try_get<GlyphComp>(e);
    const uint32_t curGlyphRev = glyphs ? glyphs->slotRevision : 0u;
    const uint64_t abKey = StringId(abilityId).value;
    if (tree) {
        if (tree->cachedGlyphRev != curGlyphRev) {
            tree->abilityModsCache.clear();
            tree->cachedGlyphRev = curGlyphRev;
        }
        if (auto it = tree->abilityModsCache.find(abKey); it != tree->abilityModsCache.end()) {
            return it->second;
        }
    }
    const bool hasTalentRanks = tree && !tree->ranks.empty();
    const bool hasGlyphs = glyphs && [&]() {
        for (const auto& g : glyphs->majorSlots) if (!g.empty()) return true;
        for (const auto& g : glyphs->minorSlots) if (!g.empty()) return true;
        return false;
    }();
    if (!hasTalentRanks && !hasGlyphs) {
        if (tree) tree->abilityModsCache.emplace(abKey, out);
        return out;
    }

    float dmgAdd = 0.0f;
    float cdRed = 0.0f;
    float manaRed = 0.0f;
    float critAdd = 0.0f;
    float radiusAdd = 0.0f;
    float rangeAdd = 0.0f;
    float castTimeRed = 0.0f;
    if (tree) for (const auto& [tid, rk] : tree->ranks) {
        if (rk <= 0) continue;
        const auto* tp = bakedDb_.getTalentById(ProtoId(tid));
        if (!tp || tp->enhanceAbilityStr.empty()) continue;
        bool matched = false;
        std::size_t pos = 0;
        while (pos < tp->enhanceAbilityStr.size()) {
            std::size_t comma = tp->enhanceAbilityStr.find(',', pos);
            std::string_view tok = (comma == std::string::npos)
                ? std::string_view(tp->enhanceAbilityStr).substr(pos)
                : std::string_view(tp->enhanceAbilityStr).substr(pos, comma - pos);
            while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
            while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
            if (tok == abilityId) { matched = true; break; }
            if (comma == std::string::npos) break;
            pos = comma + 1;
        }
        if (!matched) continue;
        dmgAdd  += tp->abilityDmgPctPerRank * static_cast<float>(rk);
        cdRed   += tp->abilityCdPctPerRank * static_cast<float>(rk);
        manaRed += tp->abilityManaPctPerRank * static_cast<float>(rk);
        critAdd += tp->abilityCritPerRank * static_cast<float>(rk);
        radiusAdd   += tp->abilityRadiusPctPerRank * static_cast<float>(rk);
        rangeAdd    += tp->abilityRangePctPerRank * static_cast<float>(rk);
        castTimeRed += tp->abilityCastTimePctPerRank * static_cast<float>(rk);
    }
    // v37: inscribed glyph per-ability modifiers (major 0..2, minor 3..5)
    if (glyphs) {
        for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
            const std::string& gid = s < kGlyphMajorSlotCount
                ? glyphs->majorSlots[static_cast<std::size_t>(s)]
                : glyphs->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
            if (gid.empty()) continue;
            const auto* gp = bakedDb_.getGlyphById(ProtoId(gid));
            if (!gp || gp->enhanceAbilityId != abilityId) continue;
            dmgAdd      += gp->abilityDmgPct;
            cdRed       += gp->abilityCdPct;
            manaRed     += gp->abilityManaPct;
            critAdd     += gp->abilityCrit;
            radiusAdd   += gp->abilityRadiusPct;
            rangeAdd    += gp->abilityRangePct;
            castTimeRed += gp->abilityCastTimePct;
        }
    }
    out.dmgMult   = std::clamp(1.0f + dmgAdd, 0.5f, 2.5f);
    out.cdMult    = std::clamp(1.0f - cdRed, 0.45f, 1.0f);
    out.manaMult  = std::clamp(1.0f - manaRed, 0.40f, 1.0f);
    out.critBonus = std::clamp(critAdd, 0.0f, 0.25f);
    out.radiusMult   = std::clamp(1.0f + radiusAdd, 0.5f, 2.5f);
    out.rangeMult    = std::clamp(1.0f + rangeAdd, 0.5f, 2.5f);
    out.castTimeMult = std::clamp(1.0f - castTimeRed, 0.35f, 1.0f);
    if (tree) tree->abilityModsCache.emplace(abKey, out);
    return out;
}

int32_t SimWorld::computeBranchPointsSpent(entt::entity e, std::string_view branch, bool classTalent) const {
    if (e == entt::null) return 0;
    const auto* tree = registry_.try_get<TalentTreeComp>(e);
    if (!tree) return 0;
    int32_t sum = 0;
    for (const auto& [tid, rk] : tree->ranks) {
        if (rk <= 0) continue;
        const auto* tp = bakedDb_.getTalentById(ProtoId(tid));
        if (!tp) continue;
        if (tp->branch == branch && (!tp->classRestriction.empty()) == classTalent) {
            sum += rk;
        }
    }
    return sum;
}

// P0-1: apply (or refresh) a talent's stat modifiers at `newRank` without touching points/UI.
// Shared by learnTalent() and restoreHeroBuild() so revived heroes get their full talent stats back.
void SimWorld::applyTalentRankStats(entt::entity e, const BakedTalentProto& tp, int32_t newRank) {
    auto& tree = registry_.get<TalentTreeComp>(e);
    auto& st = registry_.get<StatsComp>(e);
    // Replace previous talent modifier source cleanly -> ZERO floating point drift!
    uint64_t srcId = tree.modifierSources.contains(tp.idStr) ? tree.modifierSources[tp.idStr] : (nextTalentModId_++);
    tree.modifierSources[tp.idStr] = srcId;

    st.strength.removeBySource(srcId);
    st.agility.removeBySource(srcId);
    st.intelligence.removeBySource(srcId);
    st.stamina.removeBySource(srcId);
    st.spirit.removeBySource(srcId);
    st.maxHp.removeBySource(srcId);
    st.attackDamage.removeBySource(srcId);
    st.armor.removeBySource(srcId);
    st.critChance.removeBySource(srcId);
    st.dodgeChance.removeBySource(srcId);
    st.spellPower.removeBySource(srcId);
    st.spellDamage.removeBySource(srcId);
    st.attackPower.removeBySource(srcId);
    st.hitChance.removeBySource(srcId);
    st.spellHitChance.removeBySource(srcId);
    st.spellHastePct.removeBySource(srcId);
    st.meleeHastePct.removeBySource(srcId);
    st.rangedHastePct.removeBySource(srcId);
    st.hastePct.removeBySource(srcId);
    st.parryChance.removeBySource(srcId);
    st.blockChance.removeBySource(srcId);
    st.blockValue.removeBySource(srcId);
    st.healPct.removeBySource(srcId);
    st.spellDurationPct.removeBySource(srcId);
    st.mp5.removeBySource(srcId);
    st.threatPct.removeBySource(srcId);

    if (tp.strPerRank != 0.0f) st.strength.addModifier({srcId, ModifierOp::Flat, tp.strPerRank * newRank, 0});
    if (tp.agiPerRank != 0.0f) st.agility.addModifier({srcId, ModifierOp::Flat, tp.agiPerRank * newRank, 0});
    if (tp.intPerRank != 0.0f) st.intelligence.addModifier({srcId, ModifierOp::Flat, tp.intPerRank * newRank, 0});
    if (tp.staPerRank != 0.0f) st.stamina.addModifier({srcId, ModifierOp::Flat, tp.staPerRank * newRank, 0});
    if (tp.spiPerRank != 0.0f) st.spirit.addModifier({srcId, ModifierOp::Flat, tp.spiPerRank * newRank, 0});
    if (tp.hpPerRank != 0.0f) st.maxHp.addModifier({srcId, ModifierOp::BonusFlat, tp.hpPerRank * newRank, 0});
    if (tp.dmgPctPerRank != 0.0f) st.attackDamage.addModifier({srcId, ModifierOp::Percent, tp.dmgPctPerRank * newRank, 0});
    if (tp.armorPerRank != 0.0f) st.armor.addModifier({srcId, ModifierOp::BonusFlat, tp.armorPerRank * newRank, 0});
    if (tp.critPerRank != 0.0f) st.critChance.addModifier({srcId, ModifierOp::Flat, tp.critPerRank * newRank, 0});
    if (tp.dodgePerRank != 0.0f) st.dodgeChance.addModifier({srcId, ModifierOp::Flat, tp.dodgePerRank * newRank, 0});
    if (tp.spellPwrPerRank != 0.0f) st.spellPower.addModifier({srcId, ModifierOp::Flat, tp.spellPwrPerRank * newRank, 0});
    if (tp.attackPowerPerRank != 0.0f) st.attackPower.addModifier({srcId, ModifierOp::Flat, tp.attackPowerPerRank * newRank, 0});
    if (tp.spellDamagePerRank != 0.0f) st.spellDamage.addModifier({srcId, ModifierOp::Flat, tp.spellDamagePerRank * newRank, 0});
    if (tp.hitPerRank != 0.0f) st.hitChance.addModifier({srcId, ModifierOp::Flat, tp.hitPerRank * newRank, 0});
    if (tp.spellHitPerRank != 0.0f) st.spellHitChance.addModifier({srcId, ModifierOp::Flat, tp.spellHitPerRank * newRank, 0});
    if (tp.spellHastePerRank != 0.0f) st.spellHastePct.addModifier({srcId, ModifierOp::Flat, tp.spellHastePerRank * newRank, 0});
    if (tp.meleeHastePerRank != 0.0f) st.meleeHastePct.addModifier({srcId, ModifierOp::Flat, tp.meleeHastePerRank * newRank, 0});
    if (tp.rangedHastePerRank != 0.0f) st.rangedHastePct.addModifier({srcId, ModifierOp::Flat, tp.rangedHastePerRank * newRank, 0});
    if (tp.hastePerRank != 0.0f) st.hastePct.addModifier({srcId, ModifierOp::Flat, tp.hastePerRank * newRank, 0});
    if (tp.parryPerRank != 0.0f) st.parryChance.addModifier({srcId, ModifierOp::Flat, tp.parryPerRank * newRank, 0});
    if (tp.blockChancePerRank != 0.0f) st.blockChance.addModifier({srcId, ModifierOp::Flat, tp.blockChancePerRank * newRank, 0});
    if (tp.blockValuePerRank != 0.0f) st.blockValue.addModifier({srcId, ModifierOp::BonusFlat, tp.blockValuePerRank * newRank, 0});
    if (tp.healPctPerRank != 0.0f) st.healPct.addModifier({srcId, ModifierOp::Flat, tp.healPctPerRank * newRank, 0});
    if (tp.spellDurationPctPerRank != 0.0f) st.spellDurationPct.addModifier({srcId, ModifierOp::Flat, tp.spellDurationPctPerRank * newRank, 0});
    if (tp.mp5PerRank != 0.0f) st.mp5.addModifier({srcId, ModifierOp::BonusFlat, tp.mp5PerRank * newRank, 0});
    if (tp.threatPctPerRank != 0.0f) st.threatPct.addModifier({srcId, ModifierOp::Flat, tp.threatPctPerRank * newRank, 0});
    recomputeWeaponSkillBonuses(e);
}

bool SimWorld::learnTalent(EntityHandle h, std::string_view talentId) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp, TalentTreeComp>(e)) return false;
    const auto* tp = bakedDb_.getTalentById(ProtoId(talentId));
    if (!tp) return false;

    auto& prog = registry_.get<HeroProgressComp>(e);
    auto& tree = registry_.get<TalentTreeComp>(e);
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (prog.talentPoints <= 0) return false;
    if (prog.level < tp->reqHeroLevel) return false;

    // Enforce Class-Specific Talent Tree Restriction!
    if (!tp->classRestriction.empty() && tp->classRestriction != HeroClassKey(uid.heroClass)) {
        return false;
    }

    int32_t curRank = tree.ranks.contains(tp->idStr) ? tree.ranks[tp->idStr] : 0;
    if (curRank >= tp->maxRank) return false;

    if (!tp->prereqTalentStr.empty()) {
        int32_t prereqRank = tree.ranks.contains(tp->prereqTalentStr) ? tree.ranks[tp->prereqTalentStr] : 0;
        if (prereqRank <= 0) return false;
    }
    if (tp->reqBranchPoints > 0) {
        int32_t spent = computeBranchPointsSpent(e, tp->branch, !tp->classRestriction.empty());
        if (spent < tp->reqBranchPoints) return false;
    }

    --prog.talentPoints;
    int32_t newRank = curRank + 1;
    tree.ranks[tp->idStr] = newRank;
    tree.invalidateCache();

    // Replace previous talent modifier source cleanly -> ZERO floating point drift!
    applyTalentRankStats(e, *tp, newRank);

    // Keystone talent unlocks a brand-new signature ability directly into AbilityBookComp!
    std::string unlockedAbName;
    if (!tp->unlockAbilityStr.empty() && curRank == 0) {
        if (const auto* abp = bakedDb_.getAbilityById(ProtoId(tp->unlockAbilityStr))) {
            auto& book = registry_.get_or_emplace<AbilityBookComp>(e);
            bool alreadyHas = false;
            for (const auto& sl : book.slots) {
                if (sl.abilityId == abp->idStr) { alreadyHas = true; break; }
            }
            if (!alreadyHas) {
                book.slots.push_back({abp->idStr, 1, 0});
                tree.unlockedAbilities.push_back(abp->idStr);
                unlockedAbName = bakedDb_.stringTable().lookup(abp->nameKey);
            }
        }
    }

    recomputeDerivedAttributes(e);
    auto pos = registry_.get<TransformComp>(e).pos;
    if (!unlockedAbName.empty()) {
        showFloatingText("天赋解锁新技能: " + unlockedAbName + "!", pos.x, pos.y);
        playEffect("level_up", pos.x, pos.y);
    } else {
        showFloatingText("天赋: " + bakedDb_.stringTable().lookup(tp->nameKey), pos.x, pos.y);
    }
    return true;
}

bool SimWorld::resetTalents(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp, TalentTreeComp>(e)) return false;
    auto& prog = registry_.get<HeroProgressComp>(e);
    auto& tree = registry_.get<TalentTreeComp>(e);
    auto& st = registry_.get<StatsComp>(e);

    int32_t refunded = 0;
    for (const auto& [tid, rk] : tree.ranks) refunded += rk;
    if (refunded <= 0) return false;

    const auto& tpos = registry_.get<TransformComp>(e).pos;
    const int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
    if (rules_.talentResetCostGold > 0 && owner >= 0 && owner < 8) {
        if (playerGold_[static_cast<std::size_t>(owner)] < rules_.talentResetCostGold) {
            showFloatingText(std::format("金币不足 (洗点需要 {} 金币)", rules_.talentResetCostGold), tpos.x, tpos.y);
            return false;
        }
        playerGold_[static_cast<std::size_t>(owner)] -= rules_.talentResetCostGold;
    }

    for (const auto& [tid, srcId] : tree.modifierSources) {
        st.strength.removeBySource(srcId);
        st.agility.removeBySource(srcId);
        st.intelligence.removeBySource(srcId);
        st.stamina.removeBySource(srcId);
        st.spirit.removeBySource(srcId);
        st.maxHp.removeBySource(srcId);
        st.attackDamage.removeBySource(srcId);
        st.armor.removeBySource(srcId);
        st.critChance.removeBySource(srcId);
        st.dodgeChance.removeBySource(srcId);
        st.spellPower.removeBySource(srcId);
        st.spellDamage.removeBySource(srcId);
        st.attackPower.removeBySource(srcId);
        st.hitChance.removeBySource(srcId);
        st.spellHitChance.removeBySource(srcId);
        st.spellHastePct.removeBySource(srcId);
        st.meleeHastePct.removeBySource(srcId);
        st.rangedHastePct.removeBySource(srcId);
        st.hastePct.removeBySource(srcId);
        st.parryChance.removeBySource(srcId);
        st.blockChance.removeBySource(srcId);
        st.blockValue.removeBySource(srcId);
        st.healPct.removeBySource(srcId);
        st.spellDurationPct.removeBySource(srcId);
        st.mp5.removeBySource(srcId);
        st.threatPct.removeBySource(srcId);
    }
    if (!tree.unlockedAbilities.empty()) {
        if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
            for (const auto& abId : tree.unlockedAbilities) {
                for (auto it = book->slots.begin(); it != book->slots.end(); ) {
                    if (it->abilityId == abId) {
                        if (it->level > 1) prog.skillPoints += (it->level - 1);
                        it = book->slots.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }
        tree.unlockedAbilities.clear();
    }
    tree.ranks.clear();
    tree.modifierSources.clear();
    tree.invalidateCache();
    prog.talentPoints += refunded;
    recomputeWeaponSkillBonuses(e);
    recomputeDerivedAttributes(e);
    auto pos = registry_.get<TransformComp>(e).pos;
    showFloatingText(std::format("天赋已重置! 返还 {} 点", refunded), pos.x, pos.y);
    playEffect("level_up", pos.x, pos.y);
    return true;
}

bool SimWorld::upgradeInventory(EntityHandle h, bool payGold) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    if (inv.bagLevel >= InventoryComp::kMaxBagLevel) return false;

    int32_t cost = inv.bagLevel * 150;
    int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
    if (payGold) {
        if (owner < 0 || owner >= 8 || playerGold_[static_cast<std::size_t>(owner)] < cost) {
            auto pos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("背包扩容需要 {} 金币!", cost), pos.x, pos.y);
            return false;
        }
        playerGold_[static_cast<std::size_t>(owner)] -= cost;
    }

    ++inv.bagLevel;
    inv.slots.resize(static_cast<std::size_t>(inv.bagLevel) * InventoryComp::kSlotsPerBagLevel);
    auto pos = registry_.get<TransformComp>(e).pos;
    showFloatingText(std::format("背包升级 Lv.{} ({}格)!", inv.bagLevel, inv.slots.size()), pos.x, pos.y);
    playEffect("level_up", pos.x, pos.y);
    return true;
}

bool SimWorld::sortInventory(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return false;
    auto& inv = registry_.get<InventoryComp>(e);
    std::vector<ItemInstance> items;
    items.reserve(inv.slots.size());
    for (auto& sl : inv.slots) {
        if (sl.has_value()) {
            items.push_back(std::move(*sl));
            sl.reset();
        }
    }
    std::stable_sort(items.begin(), items.end(), [&](const ItemInstance& a, const ItemInstance& b) {
        const auto* pa = bakedDb_.getItemById(ProtoId(a.itemId));
        const auto* pb = bakedDb_.getItemById(ProtoId(b.itemId));
        int ra = pa ? static_cast<int>(pa->rarity) : 0;
        int rb = pb ? static_cast<int>(pb->rarity) : 0;
        if (ra != rb) return ra > rb;
        return a.itemId < b.itemId;
    });
    for (std::size_t i = 0; i < items.size() && i < inv.slots.size(); ++i) {
        inv.slots[i] = std::move(items[i]);
    }
    return true;
}

int32_t SimWorld::sellJunkItems(EntityHandle seller, int32_t maxRarity, bool skipUpgrades) {
    entt::entity be = resolveEntity(seller);
    if (be == entt::null || !registry_.all_of<InventoryComp>(be)) return 0;
    auto& inv = registry_.get<InventoryComp>(be);
    const auto* eq = registry_.try_get<EquipmentComp>(be);
    const auto& uid = registry_.get<UnitIdentityComp>(be);
    const int32_t clampedMaxRarity = std::clamp(maxRarity, 0, static_cast<int32_t>(ItemRarity::Mythic));

    int32_t soldCount = 0;
    int32_t totalGold = 0;
    for (auto& slot : inv.slots) {
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
        if (!ip) continue;
        // Protect consumables (HP/MP potions, flasks) from junk selling
        if (ip->equipSlot == EquipSlot::None) continue;
        if (static_cast<int32_t>(ip->rarity) > clampedMaxRarity) continue;

        if (skipUpgrades && eq && CanClassWearArmor(uid.heroClass, ip->armorClass)) {
            std::size_t eqIdx = static_cast<std::size_t>(ip->equipSlot);
            if (eqIdx < EquipmentComp::kSlotCount) {
                const auto& r1 = eq->slots[static_cast<std::size_t>(EquipSlot::Ring1)];
                const auto& r2 = eq->slots[static_cast<std::size_t>(EquipSlot::Ring2)];
                const std::optional<EquippedSlotItem>* curPtr = &eq->slots[eqIdx];
                if (ip->equipSlot == EquipSlot::Ring1 || ip->equipSlot == EquipSlot::Ring2) {
                    if (!r1.has_value() || !r2.has_value()) continue;
                    auto ilvlOf = [&](const EquippedSlotItem& s) {
                        const auto* sip = bakedDb_.getItemById(ProtoId(s.item.itemId));
                        return sip ? sip->itemLevel : 0;
                    };
                    curPtr = (ilvlOf(*r1) <= ilvlOf(*r2)) ? &r1 : &r2;
                }
                const auto& cur = *curPtr;
                bool slotLocked2H = (ip->equipSlot == EquipSlot::OffHand && eq->offHandLockedByTwoHand);
                if (!cur.has_value() && !slotLocked2H) {
                    continue; // fills an empty slot -> treat as upgrade, keep it
                }
                if (cur.has_value()) {
                    const auto* curIp = bakedDb_.getItemById(ProtoId(cur->item.itemId));
                    int32_t curIlvl = curIp ? curIp->itemLevel : 0;
                    if (ip->equipSlot == EquipSlot::MainHand && ip->handedness == WeaponHandedness::TwoHand) {
                        const auto& oh = eq->slots[static_cast<std::size_t>(EquipSlot::OffHand)];
                        if (oh.has_value()) {
                            if (const auto* ohIp = bakedDb_.getItemById(ProtoId(oh->item.itemId))) {
                                curIlvl = std::max(curIlvl, ohIp->itemLevel);
                            }
                        }
                    }
                    if (ip->itemLevel > curIlvl) {
                        continue; // higher item level wearable piece -> keep upgrade
                    }
                }
            }
        }

        int32_t refundGold = std::max(10, ip->goldCost / 2) * std::max(1, slot->stackCount);
        applyItemModifiers(be, *slot, false);
        slot.reset();
        totalGold += refundGold;
        ++soldCount;
    }

    if (soldCount > 0) {
        if (uid.owner >= 0 && uid.owner < 8) {
            playerGold_[static_cast<std::size_t>(uid.owner)] += totalGold;
        }
        Vec2 bPos = registry_.get<TransformComp>(be).pos;
        showFloatingText(std::format("出售 {} 件垃圾 +{} 金币", soldCount, totalGold), bPos.x, bPos.y);
        EventContext sellCtx;
        sellCtx.eventName = "OnItemSold";
        sellCtx.triggeringUnit = seller;
        sellCtx.eventText = std::format("junk:{}", soldCount);
        deferredEvents_.push_back({"OnItemSold", "", sellCtx});
    }
    return totalGold;
}

int32_t SimWorld::getInventoryCapacity(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return 0;
    return static_cast<int32_t>(registry_.get<InventoryComp>(e).capacity());
}

int32_t SimWorld::getInventoryBagLevel(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return 0;
    return registry_.get<InventoryComp>(e).bagLevel;
}

int32_t SimWorld::getTalentRank(EntityHandle h, std::string_view talentId) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<TalentTreeComp>(e)) return 0;
    const auto& tree = registry_.get<TalentTreeComp>(e);
    auto it = tree.ranks.find(std::string(talentId));
    return it != tree.ranks.end() ? it->second : 0;
}

void SimWorld::dealDamage(EntityHandle source, EntityHandle target, float amount) {
    DamageType dt = DamageType::Normal;
    if (auto se = resolveEntity(source); se != entt::null) {
        dt = registry_.get<StatsComp>(se).damageType;
    }
    dealDamageEx(source, target, amount, dt, true);
}

void SimWorld::dealDamageTyped(EntityHandle source, EntityHandle target, float amount, int32_t dmgType) {
    int clamped = std::clamp(dmgType, 0, 4);
    DamageType dt = static_cast<DamageType>(clamped);
    DamageSchool sc = (dt == DamageType::Magic) ? DamageSchool::Arcane : DamageSchool::Physical;
    dealDamageEx(source, target, amount, dt, dt != DamageType::Magic, sc);
}

void SimWorld::dealSchoolDamage(EntityHandle source, EntityHandle target, float amount, int32_t schoolIdx) {
    int clamped = std::clamp(schoolIdx, 0, 5);
    DamageSchool sc = static_cast<DamageSchool>(clamped);
    DamageType dt = (sc == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
    dealDamageEx(source, target, amount, dt, sc == DamageSchool::Physical, sc);
}

void SimWorld::setUnitSchoolResist(EntityHandle h, DamageSchool school, float resist) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    registry_.get<StatsComp>(e).schoolResist[static_cast<std::size_t>(school)].setBase(std::clamp(resist, -0.5f, 0.9f));
}

bool SimWorld::blinkUnit(EntityHandle h, float x, float y) {
    return blinkUnitEx(h, x, y, "闪烁!");
}

bool SimWorld::blinkUnitEx(EntityHandle h, float x, float y, std::string_view labelZh) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isStructure) return false;
    if (registry_.get<BuffListComp>(e).isPolymorphed()) return false;

    auto& tf = registry_.get<TransformComp>(e);
    const MovementType mv = id.movementType;
    const std::vector<uint8_t>* dyn =
        (mv != MovementType::Air &&
         dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height()))
        ? &dynamicObstacleGrid_ : nullptr;
    Vec2 startPos = tf.pos;
    Vec2 targetPos{std::clamp(x, 0.6f, terrain_.worldWidth() - 0.6f),
                   std::clamp(y, 0.6f, terrain_.worldHeight() - 0.6f)};

    Vec2 diff = targetPos - startPos;
    float dist = diff.length();
    if (dist > 11.0f) {
        targetPos = startPos + (diff / dist) * 11.0f;
        dist = 11.0f;
    }
    int32_t startTx = std::clamp(static_cast<int32_t>(std::floor(startPos.x / terrain_.tileSize())), 0, terrain_.width() - 1);
    int32_t startTy = std::clamp(static_cast<int32_t>(std::floor(startPos.y / terrain_.tileSize())), 0, terrain_.height() - 1);
    uint8_t startCliff = terrain_.cliffAt(startTx, startTy);
    if (mv != MovementType::Air && !terrain_.isTileWalkableEx(startTx, startTy, dyn, mv)) {
        Vec2 safeStart = terrain_.findNearestWalkable(startPos, 4, dyn, mv);
        int32_t stx = std::clamp(static_cast<int32_t>(std::floor(safeStart.x / terrain_.tileSize())), 0, terrain_.width() - 1);
        int32_t sty = std::clamp(static_cast<int32_t>(std::floor(safeStart.y / terrain_.tileSize())), 0, terrain_.height() - 1);
        if (terrain_.isTileWalkableEx(stx, sty, dyn, mv)) {
            startPos = safeStart;
            startCliff = terrain_.cliffAt(stx, sty);
        }
    }

    const float pad = std::clamp(tf.radius * 0.70f, 0.22f, 0.42f);
    auto isSafeBlinkPos = [&](Vec2 p, bool checkRadius) -> bool {
        if (p.x < 0.6f || p.y < 0.6f || p.x > terrain_.worldWidth() - 0.6f || p.y > terrain_.worldHeight() - 0.6f) return false;
        auto checkPt = [&](Vec2 q) -> bool {
            int32_t tx = static_cast<int32_t>(std::floor(q.x / terrain_.tileSize()));
            int32_t ty = static_cast<int32_t>(std::floor(q.y / terrain_.tileSize()));
            if (!terrain_.isTileWalkableEx(tx, ty, dyn, mv)) return false;
            if (mv != MovementType::Air && terrain_.cliffAt(tx, ty) != startCliff) return false;
            return true;
        };
        if (!checkPt(p)) return false;
        if (!checkRadius) return true;
        return checkPt({p.x + pad, p.y}) && checkPt({p.x - pad, p.y}) &&
               checkPt({p.x, p.y + pad}) && checkPt({p.x, p.y - pad});
    };

    // March forward from startPos so Blink NEVER jumps over cliffs, climbs dungeon walls, or clips into boulders!
    Vec2 finalPos = startPos;
    const int steps = std::max(1, static_cast<int>(std::ceil(dist * 4.0f)));
    for (int i = 1; i <= steps; ++i) {
        float t = static_cast<float>(i) / static_cast<float>(steps);
        Vec2 cand = startPos + (targetPos - startPos) * t;
        int32_t tx = static_cast<int32_t>(std::floor(cand.x / terrain_.tileSize()));
        int32_t ty = static_cast<int32_t>(std::floor(cand.y / terrain_.tileSize()));
        if (!terrain_.isTileWalkableEx(tx, ty, dyn, mv) ||
            (mv != MovementType::Air && terrain_.cliffAt(tx, ty) != startCliff)) {
            break;
        }
        if (isSafeBlinkPos(cand, true)) {
            finalPos = cand;
        }
    }
    if (!isSafeBlinkPos(finalPos, false)) {
        finalPos = tf.pos;
    }

    playSpellVfx("blink", tf.pos.x, tf.pos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.2f);
    tf.pos = finalPos;
    auto& ord = registry_.get<OrderComp>(e);
    ord.kind = OrderKind::Idle;
    ord.path.clear();
    ord.pathIndex = 0;
    ord.stuckTicks = 0;
    playSpellVfx("blink", finalPos.x, finalPos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.5f);
    if (!labelZh.empty()) {
        showFloatingText(labelZh, finalPos.x, finalPos.y);
    }
    return true;
}

bool SimWorld::polymorphUnit(EntityHandle target, float durationSec) {
    entt::entity e = resolveEntity(target);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isStructure) return false;
    if (isBossImmuneToCc(e)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("免疫控制", pos.x, pos.y);
        return false;
    }
    if (const auto* ai = registry_.try_get<MonsterAIComp>(e); ai && ai->state == AIState::ReturnLeash) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("脱战免疫!", pos.x, pos.y);
        return false;
    }
    if (registry_.get<BuffListComp>(e).isDrImmune(DrCategory::Incapacitate)) {
        auto pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("变形递减免疫!", pos.x, pos.y);
        return false;
    }
    addBuff(target, "buff.base.polymorph_sheep", durationSec > 0.0f ? durationSec : 5.0f);
    auto pos = registry_.get<TransformComp>(e).pos;
    playSpellVfx("polymorph", pos.x, pos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.2f);
    showFloatingText("咩~ (变形术)", pos.x, pos.y);
    return true;
}

bool SimWorld::isUnitPolymorphed(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null && registry_.get<BuffListComp>(e).isPolymorphed();
}

bool SimWorld::isUnitRooted(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return e != entt::null && registry_.get<BuffListComp>(e).isRooted();
}

int32_t SimWorld::getItemRarity(std::string_view itemId) const {
    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    return ip ? static_cast<int32_t>(ip->rarity) : 0;
}

int32_t SimWorld::getItemLevel(std::string_view itemId) const {
    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    return ip ? ip->itemLevel : 1;
}

void SimWorld::playSpellVfx(std::string_view vfxKind, float x, float y, int32_t schoolIdx, float radius) {
    DamageSchool sc = static_cast<DamageSchool>(std::clamp(schoolIdx, 0, 5));
    pendingVisualEvents_.push_back({
        VisualEventKind::EffectBurst,
        {x, y},
        terrain_.sampleHeight(x, y) + 0.35f,
        std::string(vfxKind),
        DamageSchoolColor(sc),
        sc,
        std::max(0.8f, radius)
    });
}

bool SimWorld::IsAttackFromBehind(Vec2 attackerPos, Vec2 targetPos, float targetFacing) noexcept {
    Vec2 toAtk = attackerPos - targetPos;
    const float lenSq = toAtk.lengthSq();
    if (lenSq < 1e-6f) return false;
    toAtk = toAtk / std::sqrt(lenSq);
    // Engine facing convention: atan2(dx, dy) -> forward = (sin(facing), cos(facing)).
    const Vec2 targetFwd{std::sin(targetFacing), std::cos(targetFacing)};
    // Dot < -0.5 corresponds to angle > 120 deg from front (120-degree rear cone behind target).
    return Vec2::dot(targetFwd, toAtk) < -0.5f;
}

MeleeOutcome SimWorld::RollMeleeAttackTable(float missP, float dodgeP, float parryP, float glancingP,
                                            float blockP, float critP, float crushingP,
                                            bool fromBehind, float roll01) noexcept {
    const float r = std::clamp(roll01, 0.0f, 0.999999f);
    float acc = 0.0f;

    acc += std::clamp(missP, 0.0f, 1.0f);
    if (r < acc) return MeleeOutcome::Miss;

    if (!fromBehind) {
        // Combined frontal avoidance (dodge + parry) hard-capped at 70% to prevent 100% melee immunity.
        constexpr float kMaxCombinedAvoidance = 0.70f;
        float effDodge = std::clamp(dodgeP, 0.0f, 0.70f);
        float effParry = std::clamp(parryP, 0.0f, 0.50f);
        if (effDodge + effParry > kMaxCombinedAvoidance) {
            const float scale = kMaxCombinedAvoidance / (effDodge + effParry);
            effDodge *= scale;
            effParry *= scale;
        }
        acc += effDodge;
        if (r < acc) return MeleeOutcome::Dodge;

        acc += effParry;
        if (r < acc) return MeleeOutcome::Parry;
    }

    acc += std::clamp(glancingP, 0.0f, 0.60f);
    if (r < acc) return MeleeOutcome::Glancing;

    if (!fromBehind) {
        acc += std::clamp(blockP, 0.0f, 0.85f);
        if (r < acc) return MeleeOutcome::Block;
    }

    acc += std::clamp(critP, 0.0f, 0.65f);
    if (r < acc) return MeleeOutcome::Crit;

    acc += std::clamp(crushingP, 0.0f, 0.50f);
    if (r < acc) return MeleeOutcome::Crushing;

    return MeleeOutcome::Hit;
}

MeleeOutcome SimWorld::RollSpecialAttackOutcome(EntityHandle attacker, EntityHandle target, bool rangedAttack) {
    entt::entity ae = resolveEntity(attacker);
    entt::entity te = resolveEntity(target);
    if (ae == entt::null || te == entt::null) return MeleeOutcome::Hit;
    const auto& aId = registry_.get<UnitIdentityComp>(ae);
    const auto& tId = registry_.get<UnitIdentityComp>(te);
    const auto& aStats = registry_.get<StatsComp>(ae);
    const auto& tStats = registry_.get<StatsComp>(te);
    int32_t atkLvl = aId.unitLevel;
    if (const auto* ap = registry_.try_get<HeroProgressComp>(ae)) atkLvl = ap->level;
    int32_t defLvl = tId.unitLevel;
    if (const auto* dp = registry_.try_get<HeroProgressComp>(te)) defLvl = dp->level;
    const int32_t lvlDiff = atkLvl - defLvl;

    // WoW 黄色命中基准：同等级 5% 未命中；武器技能差/等级差抬高（+3 级首领 = 8%，对齐经典 300 武器技能 vs 315 防御）。
    // （双持的 15%/30% 普攻未命中惩罚只作用于白字普攻，不影响技能。）
    float baseMissP = 0.05f;
    float dodgeP = static_cast<float>(std::clamp(tStats.dodgeChance.value(), 0.0, 0.75));
    float parryP = static_cast<float>(std::clamp(tStats.parryChance.value(), 0.0, 0.50));
    if (aId.isHero) {
        float wsMiss = 0.0f, wsDodge = 0.0f, wsParry = 0.0f, wsCrit = 0.0f;
        ComputeWeaponSkillTableAdjust(getWeaponSkill(attacker, aStats.mainHandWeaponType), defLvl * 5,
                                      wsMiss, wsDodge, wsParry, wsCrit);
        baseMissP += wsMiss;
        dodgeP = std::clamp(dodgeP + wsDodge, 0.0f, 0.75f);
        parryP = std::clamp(parryP + wsParry, 0.0f, 0.50f);
    } else if (-lvlDiff >= 3) {
        baseMissP += std::clamp(static_cast<float>(-lvlDiff - 2) * 0.04f, 0.0f, 0.25f);
    }
    baseMissP = std::clamp(baseMissP, 0.0f, 0.60f);
    // 命中属性可抵消技能未命中，但最多抵消一半基础未命中：避免本作装备命中数值偏高导致黄色命中恒定 100%。
    const float hitCut = std::min(std::max(0.0f, static_cast<float>(aStats.hitChance.value())), baseMissP * 0.5f);
    const float missP = std::max(0.0f, baseMissP - hitCut);

    bool fromBehind = false;
    float blockP = 0.0f;
    if (rangedAttack) {
        // 远程物理射击（猎人瞄准/多重/驱散射击、怪物穿刺射击）：只会未命中，不可躲闪/招架/格挡
        dodgeP = 0.0f;
        parryP = 0.0f;
    } else {
        const auto& aTf = registry_.get<TransformComp>(ae);
        const auto& tTf = registry_.get<TransformComp>(te);
        fromBehind = IsAttackFromBehind(aTf.pos, tTf.pos, tTf.facing);
        bool incap = false;
        if (const auto* tbl = registry_.try_get<BuffListComp>(te); tbl && (tbl->isStunned() || tbl->isPolymorphed())) {
            incap = true;
        }
        if (incap) {
            // 昏迷/变形中的目标不能躲闪、招架、格挡
            dodgeP = 0.0f;
            parryP = 0.0f;
        } else if (!fromBehind && tStats.blockValue.value() > 0.0) {
            blockP = static_cast<float>(std::clamp(tStats.blockChance.value(), 0.0, 0.85));
        }
    }
    return RollMeleeAttackTable(missP, dodgeP, parryP, 0.0f, blockP, 0.0f, 0.0f, fromBehind, rng_.nextFloat01());
}

void SimWorld::removeBuffModifiers(StatsComp& stats, uint64_t instId) {
    stats.moveSpeed.removeBySource(instId);
    stats.armor.removeBySource(instId);
    stats.attackDamage.removeBySource(instId);
    stats.attackCooldown.removeBySource(instId);
    stats.attackSpeedPct.removeBySource(instId); // attack_speed_pct buffs (Bloodlust / Windfury Totem / Bestial Wrath...)
    stats.threatPct.removeBySource(instId);
    stats.spellHastePct.removeBySource(instId);
    stats.meleeHastePct.removeBySource(instId);
    stats.rangedHastePct.removeBySource(instId);
    stats.hastePct.removeBySource(instId);
    stats.dodgeChance.removeBySource(instId); // Hunter Aspect of the Monkey dodge bonus
    stats.resilience.removeBySource(instId);
}

float SimWorld::getSpellHaste(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return (e != entt::null) ? registry_.get<StatsComp>(e).effectiveSpellHaste() : 0.0f;
}

float SimWorld::getMeleeHaste(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return (e != entt::null) ? registry_.get<StatsComp>(e).effectiveMeleeHaste() : 0.0f;
}

float SimWorld::getRangedHaste(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    return (e != entt::null) ? registry_.get<StatsComp>(e).effectiveRangedHaste() : 0.0f;
}

int32_t SimWorld::getWeaponSkill(EntityHandle h, WeaponType wt) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
        return ws->effectiveSkill(wt);
    }
    int32_t lvl = registry_.get<UnitIdentityComp>(e).unitLevel;
    return WeaponSkillComp::MaxBaseForLevel(lvl);
}

int32_t SimWorld::getWeaponSkillBase(EntityHandle h, WeaponType wt) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
        return ws->baseSkill(wt);
    }
    int32_t lvl = registry_.get<UnitIdentityComp>(e).unitLevel;
    return WeaponSkillComp::MaxBaseForLevel(lvl);
}

int32_t SimWorld::getWeaponSkillMax(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 5;
    int32_t lvl = registry_.get<UnitIdentityComp>(e).unitLevel;
    if (const auto* prog = registry_.try_get<HeroProgressComp>(e)) lvl = prog->level;
    return WeaponSkillComp::MaxBaseForLevel(lvl);
}

bool SimWorld::setWeaponSkill(EntityHandle h, WeaponType wt, int32_t value) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const std::size_t idx = static_cast<std::size_t>(wt);
    if (idx == 0 || idx >= WeaponSkillComp::kTypeCount) return false;
    auto* ws = registry_.try_get<WeaponSkillComp>(e);
    if (!ws) return false;
    const int32_t maxBase = getWeaponSkillMax(h);
    ws->skill[idx] = std::clamp(value, 1, maxBase);
    return true;
}

float SimWorld::ComputeGlancingDamageMult(int32_t attackerWeaponSkill, int32_t defenderDefense) noexcept {
    // Classic WoW Glancing Blow damage penalty vs higher-defense targets (e.g. Lv.63 Boss = 315 Def):
    //   skillDiff = defenderDefense - attackerWeaponSkill
    //   diff=15 (300 vs 315) -> 0.65x (-35% dmg)
    //   diff=10 (305 vs 315) -> 0.85x (-15% dmg)
    //   diff<=7 (308+ vs 315) -> 0.95x (-5% dmg)
    const int32_t diff = defenderDefense - attackerWeaponSkill;
    if (diff <= 0) return 0.95f;
    if (diff <= 7) return 0.95f;
    if (diff <= 10) {
        return 0.95f - static_cast<float>(diff - 7) * (0.10f / 3.0f);
    }
    return std::clamp(0.85f - static_cast<float>(diff - 10) * 0.04f, 0.50f, 0.95f);
}

void SimWorld::ComputeWeaponSkillTableAdjust(int32_t attackerWeaponSkill, int32_t defenderDefense,
                                             float& outMissDelta, float& outDodgeDelta,
                                             float& outParryDelta, float& outCritDelta) noexcept {
    const int32_t diff = defenderDefense - attackerWeaponSkill;
    if (diff > 10) {
        outMissDelta = 0.01f + static_cast<float>(diff - 10) * 0.004f;
    } else if (diff > 0) {
        outMissDelta = static_cast<float>(diff) * 0.001f;
    } else {
        outMissDelta = std::max(-0.02f, static_cast<float>(diff) * 0.0004f);
    }
    const float d = static_cast<float>(diff);
    outDodgeDelta = std::clamp(d * 0.0004f, -0.04f, 0.12f);
    outParryDelta = std::clamp(d * 0.0004f, -0.04f, 0.12f);
    outCritDelta  = std::clamp(-d * 0.0004f, -0.06f, 0.04f);
}

void SimWorld::initHeroWeaponSkills(entt::entity e, HeroClass hc, int32_t heroLevel) {
    auto* ws = registry_.try_get<WeaponSkillComp>(e);
    if (!ws) return;
    const int32_t maxBase = WeaponSkillComp::MaxBaseForLevel(heroLevel);
    const int32_t initialVal = std::max(1, maxBase);
    for (WeaponType wt : HeroClassDefaultWeaponTypes(hc)) {
        const std::size_t idx = static_cast<std::size_t>(wt);
        if (idx > 0 && idx < WeaponSkillComp::kTypeCount && ws->skill[idx] <= 0) {
            ws->skill[idx] = initialVal;
        }
    }
    ws->skill[static_cast<std::size_t>(WeaponType::Unarmed)] = std::max(1, ws->skill[static_cast<std::size_t>(WeaponType::Unarmed)]);
}

void SimWorld::recomputeWeaponSkillBonuses(entt::entity e) {
    auto* ws = registry_.try_get<WeaponSkillComp>(e);
    if (!ws) return;
    ws->bonusSkill.fill(0);
    ws->globalBonusSkill = 0;

    if (const auto* eq = registry_.try_get<EquipmentComp>(e)) {
        for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
            const auto& sl = eq->slots[i];
            if (!sl.has_value()) continue;
            if (const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId))) {
                if (ip->maxDurability <= 0 || ItemDurabilityNow(sl->item, *ip) > 0) {
                    if (ip->bonusWeaponSkill != 0) {
                        const std::size_t tidx = static_cast<std::size_t>(ip->bonusWeaponSkillType);
                        if (tidx > 0 && tidx < WeaponSkillComp::kTypeCount) {
                            ws->bonusSkill[tidx] += ip->bonusWeaponSkill;
                        } else {
                            ws->globalBonusSkill += ip->bonusWeaponSkill;
                        }
                    }
                }
            }
            if (!sl->enchantId.empty()) {
                if (const auto* en = bakedDb_.getEnchantById(ProtoId(sl->enchantId))) {
                    ws->globalBonusSkill += en->bonusWeaponSkill;
                }
            }
            for (const auto& rid : sl->item.runes) {
                if (rid.empty()) continue;
                if (const auto* rn = bakedDb_.getRuneById(ProtoId(rid))) {
                    ws->globalBonusSkill += rn->bonusWeaponSkill;
                }
            }
        }
    }
    if (const auto* tree = registry_.try_get<TalentTreeComp>(e)) {
        for (const auto& [tid, rk] : tree->ranks) {
            if (rk <= 0) continue;
            if (const auto* tp = bakedDb_.getTalentById(ProtoId(tid))) {
                ws->globalBonusSkill += tp->weaponSkillPerRank * rk;
            }
        }
    }
}

void SimWorld::tryGainWeaponSkillOnAttack(entt::entity attackerE, EntityHandle attackerH, WeaponType wt, int32_t targetLevel) {
    if (attackerE == entt::null || wt == WeaponType::None) return;
    const auto* id = registry_.try_get<UnitIdentityComp>(attackerE);
    if (!id || !id->isHero) return;
    auto* ws = registry_.try_get<WeaponSkillComp>(attackerE);
    if (!ws) return;
    const std::size_t idx = static_cast<std::size_t>(wt);
    if (idx == 0 || idx >= WeaponSkillComp::kTypeCount) return;

    int32_t heroLvl = id->unitLevel;
    if (const auto* prog = registry_.try_get<HeroProgressComp>(attackerE)) heroLvl = prog->level;
    const int32_t cap = WeaponSkillComp::MaxBaseForLevel(heroLvl);
    if (ws->skill[idx] <= 0) ws->skill[idx] = 1;
    if (ws->skill[idx] >= cap) return;

    const int32_t gap = cap - ws->skill[idx];
    const float lvlFactor = (targetLevel >= heroLvl - 3) ? 1.0f : 0.4f;
    const float chance = std::clamp((0.10f + 0.65f * (static_cast<float>(gap) / static_cast<float>(std::max(1, cap)))) * lvlFactor, 0.08f, 0.80f);
    if (rng_.nextFloat01() < chance) {
        ws->skill[idx] = std::min(cap, ws->skill[idx] + 1);
        const Vec2 pos = registry_.get<TransformComp>(attackerE).pos;
        showFloatingText(std::format("武器技能提升: {} ({}/{})", WeaponTypeNameZh(wt), ws->skill[idx], cap), pos.x, pos.y);
        logCombatEvent(2, attackerH, attackerH, static_cast<float>(ws->skill[idx]), false, false);
    }
}

bool SimWorld::interruptUnitCast(EntityHandle interrupter, EntityHandle target, float lockoutSec) {
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return false;
    if (registry_.get<UnitIdentityComp>(te).dead) return false;
    auto* ch = registry_.try_get<ChannelingComp>(te);
    if (!ch || !ch->active) return false;

    const Vec2 pos = registry_.get<TransformComp>(te).pos;
    if (!ch->interruptible) {
        showFloatingText("无法打断!", pos.x, pos.y);
        return false;
    }

    const DamageSchool lockedSchool = ch->school;
    ch->active = false;
    ch->remainingTicks = 0;
    ch->pushbackCount = 0;

    auto& st = registry_.get<StatsComp>(te);
    const int32_t lockTicks = std::max(0, static_cast<int32_t>(std::lround(std::max(0.0f, lockoutSec) * kFixedTickHz)));
    const std::size_t sIdx = static_cast<std::size_t>(lockedSchool);
    if (sIdx < st.schoolLockoutTicks.size() && lockTicks > 0) {
        st.schoolLockoutTicks[sIdx] = std::max(st.schoolLockoutTicks[sIdx], lockTicks);
    }

    if (interrupter.valid() && registry_.all_of<MonsterAIComp>(te)) {
        auto& ai = registry_.get<MonsterAIComp>(te);
        if (ai.state != AIState::ReturnLeash) ai.addThreat(interrupter, 120.0f);
    }

    playSpellVfx("counterspell", pos.x, pos.y, static_cast<int32_t>(lockedSchool), 1.8f);
    showFloatingText(std::format("打断! 锁定{}系 {:.1f}s", DamageSchoolNameZh(lockedSchool), std::max(0.0f, lockoutSec)),
                     pos.x, pos.y);
    return true;
}

float SimWorld::getGcdRemainSec(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    return static_cast<float>(std::max(0, registry_.get<StatsComp>(e).gcdTicks)) * kFixedDt;
}

float SimWorld::getSchoolLockoutSec(EntityHandle h, DamageSchool school) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const std::size_t idx = static_cast<std::size_t>(school);
    const auto& arr = registry_.get<StatsComp>(e).schoolLockoutTicks;
    return (idx < arr.size()) ? static_cast<float>(std::max(0, arr[idx])) * kFixedDt : 0.0f;
}

int32_t SimWorld::getDrStage(EntityHandle h, DrCategory cat) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    const std::size_t idx = static_cast<std::size_t>(cat);
    const auto& bl = registry_.get<BuffListComp>(e);
    return (idx > 0 && idx < bl.drTrackers.size()) ? bl.drTrackers[idx].stage : 0;
}

float SimWorld::getDrResetRemainSec(EntityHandle h, DrCategory cat) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const std::size_t idx = static_cast<std::size_t>(cat);
    const auto& bl = registry_.get<BuffListComp>(e);
    if (idx == 0 || idx >= bl.drTrackers.size() || bl.drTrackers[idx].stage <= 0) return 0.0f;
    return static_cast<float>(std::max(0, bl.drTrackers[idx].resetTicks)) * kFixedDt;
}

TargetThreatInfo SimWorld::getThreatInfoForTarget(EntityHandle target, EntityHandle viewer) const {
    TargetThreatInfo info;
    entt::entity te = resolveEntity(target);
    if (te == entt::null || registry_.get<UnitIdentityComp>(te).dead) return info;
    const auto* ai = registry_.try_get<MonsterAIComp>(te);
    if (!ai || ai->threatTable.empty()) return info;

    EntityHandle topH = kInvalidEntity;
    float highestThreat = -1.0f;
    float primaryThreat = -1.0f;
    float viewerThreat = 0.0f;
    bool viewerPresent = false;
    int32_t aliveEntries = 0;

    const bool primaryAlive = (ai->primaryThreatTarget.valid() && isUnitAlive(ai->primaryThreatTarget));
    for (const auto& entry : ai->threatTable) {
        if (!isUnitAlive(entry.source) || entry.threat <= 0.0f) continue;
        ++aliveEntries;
        if (entry.threat > highestThreat || (entry.threat == highestThreat && entry.source.index < topH.index)) {
            highestThreat = entry.threat;
            topH = entry.source;
        }
        if (primaryAlive && entry.source == ai->primaryThreatTarget) {
            primaryThreat = entry.threat;
        }
        if (viewer.valid() && entry.source == viewer) {
            viewerThreat = entry.threat;
            viewerPresent = true;
        }
    }
    if (aliveEntries == 0) return info;

    const EntityHandle aggroHolder = (primaryAlive && primaryThreat > 0.0f) ? ai->primaryThreatTarget : topH;
    const float baselineThreat = (primaryAlive && primaryThreat > 0.0f) ? primaryThreat : highestThreat;

    info.hasThreat = true;
    info.topTarget = aggroHolder;
    info.topThreat = std::max(0.0f, baselineThreat);
    info.viewerThreat = viewerThreat;
    info.viewerIsAggroTarget = (viewer.valid() && aggroHolder == viewer);

    if (entt::entity ae = resolveEntity(aggroHolder); ae != entt::null) {
        const auto& aid = registry_.get<UnitIdentityComp>(ae);
        const auto* proto = bakedDb_.getUnit(aid.protoIndex);
        info.topTargetName = proto ? bakedDb_.stringTable().lookup(proto->nameKey) : std::string("目标");
    }

    if (entt::entity ve = resolveEntity(viewer); ve != entt::null) {
        const float dist = Vec2::distance(registry_.get<TransformComp>(te).pos, registry_.get<TransformComp>(ve).pos);
        info.otThresholdPercent = (dist <= 3.5f) ? 110.0f : 130.0f;
    }

    if (baselineThreat > 0.01f) {
        info.threatPercent = (viewerThreat / baselineThreat) * 100.0f;
    }
    if (viewerPresent) {
        int32_t rank = 1;
        for (const auto& entry : ai->threatTable) {
            if (!isUnitAlive(entry.source) || entry.source == viewer) continue;
            if (entry.threat > viewerThreat + 1e-3f) ++rank;
        }
        info.threatRank = rank;
    }
    return info;
}

// P1-1: 仇恨倍率 —— 由 buff threat_pct 等修饰符叠出的仇恨倍率（保底 5%）
float SimWorld::threatMultFor(EntityHandle source) const {
    if (!source.valid()) return 1.0f;
    entt::entity se = resolveEntity(source);
    if (se == entt::null) return 1.0f;
    const auto* st = registry_.try_get<StatsComp>(se);
    return st ? st->threatMult() : 1.0f;
}

// P1-3: 战斗日志记录（仅保留与玩家势力 owner==1 相关的事件，环形上限 120 条）
void SimWorld::logCombatEvent(uint8_t kind, EntityHandle source, EntityHandle target, float amount, bool crit, bool isDot) {
    if (amount <= 0.5f) return;
    CombatLogEntry e;
    e.tick = tick_;
    e.amount = amount;
    e.kind = kind;
    e.crit = crit;
    e.isDot = isDot;
    e.ability = activeAbilityName_;
    if (entt::entity se = resolveEntity(source); se != entt::null) {
        const auto& sid = registry_.get<UnitIdentityComp>(se);
        e.sourceOwner = sid.owner;
        if (const auto* sp = bakedDb_.getUnit(sid.protoIndex)) {
            e.sourceName = bakedDb_.stringTable().lookup(sp->nameKey);
        }
    }
    if (entt::entity te = resolveEntity(target); te != entt::null) {
        const auto& tid = registry_.get<UnitIdentityComp>(te);
        e.targetOwner = tid.owner;
        if (const auto* tp = bakedDb_.getUnit(tid.protoIndex)) {
            e.targetName = bakedDb_.stringTable().lookup(tp->nameKey);
        }
    }
    if (e.sourceOwner != 1 && e.targetOwner != 1) return;
    combatLog_.push_back(std::move(e));
    if (combatLog_.size() > 120) combatLog_.pop_front();
}

void SimWorld::addHealingThreat(EntityHandle healer, float effectiveHeal) {
    if (!healer.valid() || effectiveHeal <= 0.5f) return;
    recordHealingStat(healer, effectiveHeal);
    logCombatEvent(1, healer, healer, effectiveHeal, false, false);
    addSpellThreat(healer, effectiveHeal * 0.50f);
}

void SimWorld::addSpellThreat(EntityHandle source, float threatAmount) {
    if (!source.valid() || threatAmount <= 0.01f) return;
    entt::entity he = resolveEntity(source);
    if (he == entt::null) return;
    const int32_t healerOwner = registry_.get<UnitIdentityComp>(he).owner;
    const Vec2 healerPos = registry_.get<TransformComp>(he).pos;

    std::vector<entt::entity> engagedMobs;
    // Query spatial grid with small movement pad (33.5m) then exact 32.0m check -> O(local) instead of O(N_all).
    spatialGrid_.queryRadiusInto(healerPos, 33.5f, -1, spatialQueryScratch_);
    constexpr float kSpellThreatRangeSq = 32.0f * 32.0f;
    for (EntityHandle mh : spatialQueryScratch_) {
        entt::entity me = resolveEntity(mh);
        if (me == entt::null) continue;
        const auto& mid = registry_.get<UnitIdentityComp>(me);
        if (mid.dead || mid.isStructure || !alliance_.isEnemy(healerOwner, mid.owner)) continue;
        auto* ai = registry_.try_get<MonsterAIComp>(me);
        if (!ai || ai->state == AIState::ReturnLeash) continue;
        if (Vec2::distanceSq(healerPos, registry_.get<TransformComp>(me).pos) > kSpellThreatRangeSq) continue;
        // Include proximity-engaged monsters whose threatTable is still empty (previously skipped,
        // which made healing/shielding near the pull generate zero threat).
        const auto& mcm = registry_.get<CombatComp>(me);
        const bool engaged = !ai->threatTable.empty() ||
                             ai->state == AIState::Chase || ai->state == AIState::Combat ||
                             (mcm.currentTarget.valid() && isUnitAlive(mcm.currentTarget));
        if (engaged) {
            engagedMobs.push_back(me);
        }
    }
    if (engagedMobs.empty()) return;
    const float splitThreat = (threatAmount * threatMultFor(source)) / static_cast<float>(engagedMobs.size());
    for (entt::entity me : engagedMobs) {
        registry_.get<MonsterAIComp>(me).addThreat(source, splitThreat);
    }
    recordThreatStat(source, splitThreat * static_cast<float>(engagedMobs.size()));
}

uint64_t SimWorld::statKeyForHandle(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e != entt::null) {
        if (const auto* hp = registry_.try_get<HeroProgressComp>(e)) {
            if (hp->statTrackId != 0) return hp->statTrackId;
        }
    }
    return h.pack() | (1ULL << 62);
}

SimWorld::CombatStatRecord& SimWorld::mutableStatFor(EntityHandle h) {
    const uint64_t key = statKeyForHandle(h);
    auto& rec = combatStats_[key];
    entt::entity e = resolveEntity(h);
    if (e != entt::null) {
        if (const auto* id = registry_.try_get<UnitIdentityComp>(e)) {
            rec.owner = id->owner;
            rec.isCompanion = id->isCompanion;
            rec.isHero = id->isHero;
            if (const auto* proto = bakedDb_.getUnit(id->protoIndex)) {
                rec.name = bakedDb_.stringTable().lookup(proto->nameKey);
            }
            if (const auto* hp = registry_.try_get<HeroProgressComp>(e)) rec.heroClass = registry_.get<UnitIdentityComp>(e).heroClass;
        }
    }
    rec.lastHandle = h;
    return rec;
}

void SimWorld::recordDamageStat(EntityHandle source, EntityHandle target, float amount) {
    if (amount <= 0.01f) return;
    if (target.valid()) mutableStatFor(target).damageTaken += amount;
    EntityHandle creditedSource = source;
    // Pet / summon damage is credited to the owning hero (panel only lists heroes, so summoner classes like
    // Hunter would otherwise lose all pet damage from their numbers).
    if (source.valid()) {
        entt::entity se = resolveEntity(source);
        if (se != entt::null) {
            const auto* sl = registry_.try_get<SummonLifetimeComp>(se);
            if (sl && sl->ownerHero.valid() && isUnitAlive(sl->ownerHero)) creditedSource = sl->ownerHero;
        }
    }
    if (creditedSource.valid() && creditedSource != target) {
        auto& sr = mutableStatFor(creditedSource);
        sr.damageDone += amount;
        ++sr.damageHits;
    }
}

void SimWorld::recordHealingStat(EntityHandle healer, float amount, bool isShield) {
    if (!healer.valid() || amount <= 0.01f) return;
    auto& r = mutableStatFor(healer);
    if (isShield) {
        r.shieldAbsorbed += amount;
    } else {
        r.healingDone += amount;
        ++r.healCount;
    }
}

void SimWorld::recordThreatStat(EntityHandle source, float amount) {
    if (!source.valid() || amount <= 0.01f) return;
    mutableStatFor(source).threatGenerated += amount;
}

void SimWorld::resetCombatStatistics() {
    combatStats_.clear();
}

std::vector<SimWorld::CombatStatView> SimWorld::getCombatStatistics(int32_t player) const {
    // Aggregate live threat currently held on all engaged monsters for each tracked source.
    std::unordered_map<uint64_t, double> liveThreatByKey;
    std::unordered_map<uint64_t, bool> keyIsHero;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto* ai = registry_.try_get<MonsterAIComp>(e);
        if (!ai || ai->threatTable.empty()) continue;
        for (const auto& te : ai->threatTable) {
            if (!isUnitAlive(te.source)) continue;
            const uint64_t k = statKeyForHandle(te.source);
            liveThreatByKey[k] += te.threat;
        }
    }

    std::vector<CombatStatView> out;
    for (const auto& [key, rec] : combatStats_) {
        CombatStatView v;
        v.trackKey = key;
        v.handle = rec.lastHandle;
        v.name = rec.name;
        v.heroClass = rec.heroClass;
        v.isCompanion = rec.isCompanion;
        v.isAlive = isUnitAlive(rec.lastHandle);
        v.damageDone = rec.damageDone;
        v.damageTaken = rec.damageTaken;
        v.healingDone = rec.healingDone;
        v.shieldAbsorbed = rec.shieldAbsorbed;
        v.threatGenerated = rec.threatGenerated;
        if (auto lt = liveThreatByKey.find(key); lt != liveThreatByKey.end()) v.currentThreat = lt->second;
        v.damageHits = rec.damageHits;
        v.healCount = rec.healCount;
        if (player > 0) {
            if (rec.isHero && rec.owner == player) {
                out.push_back(v);
            }
        } else if (rec.isHero) {
            out.push_back(v);
        }
    }
    std::sort(out.begin(), out.end(), [](const CombatStatView& a, const CombatStatView& b) {
        const double sa = a.damageDone + a.healingDone + a.shieldAbsorbed;
        const double sb = b.damageDone + b.healingDone + b.shieldAbsorbed;
        if (std::abs(sa - sb) > 1e-6) return sa > sb;
        return a.trackKey < b.trackKey;
    });
    return out;
}

void SimWorld::dealDamageEx(EntityHandle source, EntityHandle target, float amount, DamageType dmgType, bool canBlock,
                            DamageSchool school, bool isBasicAttack, bool isDot, bool preResolvedMelee, MeleeOutcome preOutcome,
                            bool skillCrit, bool suppressSwingArc, bool suppressSpark) {
    if (!std::isfinite(amount) || amount <= 0.0f) return;
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return;
    auto& id = registry_.get<UnitIdentityComp>(te);
    if (id.dead) return;
    if (pvpMatch_.active && pvpMatch_.phase != PvpMatchPhase::Active) return;
    if (isThirdPartyBlockedByDuel(source, target)) return;
    auto& bl = registry_.get<BuffListComp>(te);
    auto pos = registry_.get<TransformComp>(te).pos;
    if (bl.isInvulnerable()) {
        showFloatingText("无敌免疫!", pos.x, pos.y);
        return;
    }
    if (isCheatGodMode(id.owner)) {
        showFloatingText("无敌(调试)!", pos.x, pos.y);
        return;
    }
    if (const auto* ai = registry_.try_get<MonsterAIComp>(te); ai && ai->state == AIState::ReturnLeash) {
        showFloatingText("脱战免疫!", pos.x, pos.y);
        return;
    }

    auto& stats = registry_.get<StatsComp>(te);

    // Dodge roll on incoming physical attacks when NOT already pre-resolved by the single-roll melee table
    if (!preResolvedMelee && canBlock && school == DamageSchool::Physical && isBasicAttack) {
        float dodgeP = static_cast<float>(std::clamp(stats.dodgeChance.value(), 0.0, 0.75));
        if (dodgeP > 0.0f && rng_.nextFloat01() < dodgeP) {
            showFloatingText("闪避!", pos.x, pos.y);
            return;
        }
    }

    // WC3 armor-type matrix applies only between creeps/units; heroes always take neutral 1.0x
    // damage regardless of armor type, avoiding "plate fears magic / medium fears melee" outliers.
    const float rawTypeMult = (school == DamageSchool::Physical)
        ? ArmorDamageMultiplier(dmgType, stats.activeArmorType)
        : ArmorDamageMultiplier(DamageType::Magic, stats.activeArmorType);
    float typeMult = id.isHero ? 1.0f : rawTypeMult;
    float globalScale = 1.0f;
    float levelMult = 1.0f;
    bool crushingBlow = (preResolvedMelee && preOutcome == MeleeOutcome::Crushing);
    if (auto se = resolveEntity(source); se != entt::null) {
        const auto& sid = registry_.get<UnitIdentityComp>(se);
        if (sid.isHero || isPvEPlayerSideOwner(sid.owner)) {
            globalScale = balanceConfig_.globalPlayerDmgMult;
        } else if (sid.owner == 2 || sid.owner == kNeutralHostileOwner) {
            globalScale = balanceConfig_.globalMonsterDmgMult;
        }

        // WoW-style Level Difference Suppression & Crushing Blow (碾压打击)
        int32_t atkLvl = sid.unitLevel;
        if (const auto* sp = registry_.try_get<HeroProgressComp>(se)) atkLvl = sp->level;
        int32_t defLvl = id.unitLevel;
        if (const auto* dp = registry_.try_get<HeroProgressComp>(te)) defLvl = dp->level;
        int32_t lvlDiff = atkLvl - defLvl;
        if (lvlDiff >= 3) {
            levelMult = 1.0f + std::min(0.60f, static_cast<float>(lvlDiff - 2) * 0.06f);
            if (preResolvedMelee) {
                if (crushingBlow) levelMult *= 1.50f;
            } else if (school == DamageSchool::Physical && isBasicAttack) {
                float crushP = std::clamp(0.15f + static_cast<float>(lvlDiff - 3) * 0.05f, 0.15f, 0.50f);
                if (rng_.nextFloat01() < crushP) {
                    levelMult *= 1.50f;
                    crushingBlow = true;
                }
            }
        } else if (lvlDiff <= -3) {
            levelMult = std::max(0.30f, 1.0f - static_cast<float>(-lvlDiff - 2) * 0.08f);
        }
    }
    if (preResolvedMelee && preOutcome == MeleeOutcome::Glancing) {
        float glanceMult = 0.70f;
        if (auto se = resolveEntity(source); se != entt::null) {
            const auto& ast = registry_.get<StatsComp>(se);
            int32_t atkSkill = getWeaponSkill(source, ast.mainHandWeaponType);
            int32_t defLvl = id.unitLevel;
            if (const auto* dp = registry_.try_get<HeroProgressComp>(te)) defLvl = dp->level;
            glanceMult = ComputeGlancingDamageMult(atkSkill, defLvl * 5);
        }
        levelMult *= glanceMult;
        showFloatingText("偏斜!", pos.x, pos.y);
    }
    float scaled = amount * typeMult * globalScale * levelMult;
    if (crushingBlow) {
        showFloatingText("碾压!", pos.x, pos.y);
    }

    float finalDmg = scaled;
    if (school != DamageSchool::Physical) {
        float genMr = static_cast<float>(std::clamp(stats.magicResist.value(), 0.0, 0.80));
        if (school == DamageSchool::Arcane) genMr *= 0.70f;
        float elemRes = static_cast<float>(std::clamp(stats.schoolResist[static_cast<std::size_t>(school)].value(), -0.5, 0.85));
        float totalRes = std::clamp(genMr + elemRes, -0.5f, 0.90f);
        finalDmg = scaled * (1.0f - totalRes);
    } else if (dmgType != DamageType::Chaos) {
        float armor = static_cast<float>(stats.armor.value());
        finalDmg = scaled * ArmorPhysicalDamageMultiplier(armor);
    }

    if (canBlock && school == DamageSchool::Physical) {
        float bv = static_cast<float>(std::max(0.0, stats.blockValue.value()));
        if (preResolvedMelee) {
            if (preOutcome == MeleeOutcome::Block && bv > 0.0f) {
                finalDmg = std::max(1.0f, finalDmg - bv);
                showFloatingText(std::format("格挡 -{:.0f}", bv), pos.x, pos.y);
            }
        } else {
            float bc = static_cast<float>(std::clamp(stats.blockChance.value(), 0.0, 0.85));
            if (bc > 0.0f && bv > 0.0f && rng_.nextFloat01() < bc) {
                finalDmg = std::max(1.0f, finalDmg - bv);
                showFloatingText(std::format("格挡 -{:.0f}", bv), pos.x, pos.y);
            }
        }
    }

    finalDmg = std::max(1.0f, finalDmg);
    const bool isPvpHit = isPvpDamageContext(source, target);
    const bool isCritHitEarly = skillCrit || (preResolvedMelee && preOutcome == MeleeOutcome::Crit);
    if (isPvpHit) {
        finalDmg *= ComputePvpDamageMultiplier(pvpBalance_, static_cast<float>(stats.resilience.value()));
        if (isCritHitEarly) {
            finalDmg *= std::clamp(pvpBalance_.pvpCritDamageMult, 0.25f, 1.5f);
        }
        finalDmg = std::max(1.0f, finalDmg);
    }

    // Shield absorb buffs soak damage before HP!
    for (auto bit = bl.active.begin(); bit != bl.active.end() && finalDmg > 0.0f;) {
        if (bit->shieldRemaining > 0.0f) {
            float absorbed = std::min(bit->shieldRemaining, finalDmg);
            bit->shieldRemaining -= absorbed;
            finalDmg -= absorbed;
            showFloatingText(std::format("护盾吸收 -{:.0f}", absorbed), pos.x, pos.y);
            if (bit->shieldRemaining <= 0.01f) {
                removeBuffModifiers(stats, bit->instanceId);
                bit = bl.active.erase(bit);
                continue;
            }
        }
        ++bit;
    }

    const float hpBeforeHit = stats.hp;
    // v49: 1v1 duel non-lethal finish at 1 HP (before Aegis / lethal death).
    if (finalDmg >= stats.hp && tryInterceptDuelLethalDamage(source, target)) {
        return;
    }
    // Lethal-damage survival hook (Aegis / Revive Shield saves unit at 35% HP!)
    if (finalDmg >= stats.hp) {
        if (auto* meta = registry_.try_get<UnitInstanceMetaComp>(te); meta && meta->hasAegisRevive) {
            meta->hasAegisRevive = false;
            stats.hp = std::max(50.0f, static_cast<float>(stats.maxHp.value()) * 0.35f);
            playSpellVfx("holy_light", pos.x, pos.y, static_cast<int32_t>(DamageSchool::Arcane), 3.0f);
            showFloatingText("不朽盾触发! 免死回血!", pos.x, pos.y);
            return;
        }
    }

    stats.hp = std::max(0.0f, stats.hp - finalDmg);
    const float effectiveDmg = std::max(0.0f, std::min(finalDmg, hpBeforeHit));
    const bool isCritHit = skillCrit || (preResolvedMelee && preOutcome == MeleeOutcome::Crit);
    if (!isDot && finalDmg > 0.5f) {
        const float maxHpVal = std::max(1.0f, static_cast<float>(stats.maxHp.value()));
        const bool isHeavyHit = crushingBlow || (finalDmg >= maxHpVal * 0.14f);
        const float newStrength = (isCritHit || isHeavyHit) ? 1.0f : 0.38f;
        const int32_t newDuration = (isCritHit || isHeavyHit) ? 6 : 3;
        if (stats.lastHitFlashTick != tick_ + 1 || newStrength >= stats.lastHitFlashStrength) {
            stats.lastHitFlashTick = tick_ + 1;
            stats.lastHitFlashStrength = newStrength;
            stats.lastHitFlashDurationTicks = newDuration;
        }
        // Melee crit / heavy hit directional impact spark burst & weapon swing arc (zero world-hash impact)
        if (school == DamageSchool::Physical) {
            entt::entity se = resolveEntity(source);
            const bool hasSrc = (se != entt::null);
            const bool isMeleeStrike = preResolvedMelee || (hasSrc && registry_.get<CombatComp>(se).projectileSpeed <= 0.1f);

            if (!suppressSpark && (isCritHit || isHeavyHit)) {
                Vec2 sparkPos = pos;
                if (hasSrc) {
                    Vec2 toSrc = registry_.get<TransformComp>(se).pos - pos;
                    const float d = toSrc.length();
                    if (d > 1e-3f) sparkPos = pos + (toSrc / d) * std::min(0.32f, d * 0.4f);
                }
                const float sparkH = terrain_.sampleHeight(sparkPos.x, sparkPos.y) + 0.95f;
                VisualEvent sparkEv;
                sparkEv.kind = VisualEventKind::EffectBurst;
                sparkEv.pos = sparkPos;
                sparkEv.height = sparkH;
                sparkEv.textOrFx = isCritHit ? "melee_crit_spark" : "melee_heavy_spark";
                sparkEv.color = isCritHit ? Color4{1.0f, 0.90f, 0.42f, 1.0f} : Color4{1.0f, 0.68f, 0.28f, 1.0f};
                sparkEv.school = DamageSchool::Physical;
                sparkEv.radius = isCritHit ? 1.55f : 1.25f;
                sparkEv.sourceUnit = source;
                sparkEv.targetUnit = target;
                sparkEv.isCrit = isCritHit;
                sparkEv.isHeavy = isHeavyHit;
                pendingVisualEvents_.push_back(std::move(sparkEv));
            }

            if (!suppressSwingArc && hasSrc && isMeleeStrike) {
                const auto& sid = registry_.get<UnitIdentityComp>(se);
                const bool emitSwingArc = !sid.isStructure &&
                    (isCritHit || isHeavyHit || (isBasicAttack && (sid.isHero || sid.unitRank == UnitRank::Boss)));
                if (emitSwingArc) {
                    const auto& stf = registry_.get<TransformComp>(se);
                    const auto& scm = registry_.get<CombatComp>(se);
                    const Vec2 toVictim = pos - stf.pos;
                    const float swingYaw = (toVictim.lengthSq() > 1e-4f)
                        ? std::atan2(toVictim.x, toVictim.y)
                        : stf.facing;
                    const auto* sProto = bakedDb_.getUnit(sid.protoIndex);
                    const float sScale = sProto ? std::clamp(sProto->scale, 0.65f, 2.6f) : 1.0f;

                    Color4 arcCol = isCritHit ? Color4{1.0f, 0.90f, 0.42f, 1.0f}
                                  : (isHeavyHit ? Color4{1.0f, 0.68f, 0.28f, 0.96f}
                                                : Color4{0.88f, 0.94f, 1.0f, 0.78f});
                    if (const auto* eq = registry_.try_get<EquipmentComp>(se)) {
                        const auto& mh = eq->slots[static_cast<std::size_t>(EquipSlot::MainHand)];
                        if (mh.has_value() && !mh->enchantId.empty()) {
                            if (const auto* en = bakedDb_.getEnchantById(ProtoId(mh->enchantId))) {
                                if (isCritHit) {
                                    arcCol = {en->glowColor.r * 0.55f + 0.45f,
                                              en->glowColor.g * 0.55f + 0.42f,
                                              en->glowColor.b * 0.55f + 0.24f, 1.0f};
                                } else {
                                    arcCol = {en->glowColor.r, en->glowColor.g, en->glowColor.b, isHeavyHit ? 0.96f : 0.82f};
                                }
                            }
                        }
                    }

                    VisualEvent swingEv;
                    swingEv.kind = VisualEventKind::AttackSwing;
                    swingEv.pos = stf.pos;
                    swingEv.height = terrain_.sampleHeight(stf.pos.x, stf.pos.y) + 1.02f * sScale;
                    swingEv.textOrFx = isCritHit ? "slash_crit" : (isHeavyHit ? "slash_heavy" : "slash_normal");
                    swingEv.color = arcCol;
                    swingEv.school = DamageSchool::Physical;
                    swingEv.radius = std::clamp(scm.attackRange * 0.92f, 1.45f, 2.85f);
                    swingEv.yaw = swingYaw;
                    swingEv.sourceUnit = source;
                    swingEv.targetUnit = target;
                    swingEv.isCrit = isCritHit;
                    swingEv.isHeavy = isHeavyHit;
                    pendingVisualEvents_.push_back(std::move(swingEv));
                }
            }
        }
    }
    if (id.isHero && finalDmg > 0.0f && !pvpMatch_.active && !isDuelPair(source, target)) wearHeroEquipment(te, finalDmg);
    // v37: taking damage / entering combat dismounts (per-mount flags)
    if (finalDmg > 0.5f && !isDot) {
        if (auto* tmc = registry_.try_get<MountComp>(te); tmc && !tmc->mountId.empty()) {
            const auto* tmp = bakedDb_.getMountById(ProtoId(tmc->mountId));
            if (!tmp || tmp->dismountOnDamage) dismountHero(target, true);
        }
    }
    if (auto* tMeta = registry_.try_get<UnitInstanceMetaComp>(te);
        tMeta && (tMeta->foodRemainTicks > 0 || tMeta->drinkRemainTicks > 0)) {
        tMeta->foodRemainTicks = 0;
        tMeta->drinkRemainTicks = 0;
        showFloatingText("进食/饮水被打断!", pos.x, pos.y);
    }
    logCombatEvent(0, source, target, finalDmg, isCritHit, isDot);
    recordDamageStat(source, target, effectiveDmg);
    if (pvpMatch_.active && pvpMatch_.phase == PvpMatchPhase::Active && effectiveDmg > 0.0f) {
        const EntityHandle srcHero = resolveHeroOwnerEntity(source);
        if (srcHero.valid()) {
            for (auto& pr : pvpMatch_.players) {
                if (pr.heroHandle == srcHero) {
                    pr.damageDealt += static_cast<double>(effectiveDmg);
                    break;
                }
            }
        }
    }
    // Death recap: remember every incoming hit on a player-owned unit for the last 5 seconds.
    if (id.owner >= 1 && id.owner <= 6) {
        auto& recap = deathRecap_[target.pack()];
        DeathRecapEntry rc;
        rc.tick = tick_;
        rc.amount = finalDmg;
        rc.ability = activeAbilityName_;
        if (entt::entity se = resolveEntity(source); se != entt::null) {
            const auto* sp = bakedDb_.getUnit(registry_.get<UnitIdentityComp>(se).protoIndex);
            rc.sourceName = sp ? bakedDb_.stringTable().lookup(sp->nameKey) : std::string{};
        }
        recap.push_back(std::move(rc));
        while (!recap.empty() && recap.front().tick + 150 < tick_) recap.pop_front(); // 150 ticks = 5s
        if (recap.size() > 64) recap.pop_front();
    }
    stats.lastCombatTick = tick_ + 1;
    markPvpCombatIfNeeded(source, target);
    if (!stats.wasInCombat) {
        stats.wasInCombat = true;
        if (id.isHero) showFloatingText("⚔ 进入战斗", pos.x, pos.y);
    }

    // WoW Spell Pushback: direct hits delay interruptible spell casts by 0.5s (max 2 pushbacks per cast)
    if (!isDot && finalDmg > 0.5f && stats.hp > 0.0f && source.valid()) {
        if (auto* ch = registry_.try_get<ChannelingComp>(te);
            ch && ch->active && ch->interruptible && ch->pushbackCount < ChannelingComp::kMaxPushbacks) {
            ch->remainingTicks = std::min(ch->totalTicks, ch->remainingTicks + ChannelingComp::kPushbackTicks);
            ++ch->pushbackCount;
            showFloatingText("施法推迟!", pos.x, pos.y);
        }
    }

    // Class Combat Resource Mechanics:
    // - Warrior (Rage): gains +14 Rage on physical hit dealt, +8 Rage on damage taken!
    // - Rogue (Energy): gains +1 Combo Point on basic melee hit!
    // - Hunter (Focus): gains +6 Focus on ranged basic shot!
    if (stats.resourceType == ResourceType::Rage && finalDmg > 0.5f && stats.hp > 0.0f) {
        stats.mana = std::min(static_cast<float>(stats.maxMana.value()), stats.mana + 8.0f);
    }
    if (entt::entity se = resolveEntity(source); se != entt::null && !registry_.get<UnitIdentityComp>(se).dead) {
        auto& ast = registry_.get<StatsComp>(se);
        ast.lastCombatTick = tick_ + 1;
        // v37: dealing damage while mounted dismounts when the mount has dismount_in_combat
        if (auto* smc = registry_.try_get<MountComp>(se); smc && !smc->mountId.empty()) {
            const auto* smp = bakedDb_.getMountById(ProtoId(smc->mountId));
            if (!smp || smp->dismountInCombat) dismountHero(source, true);
        }
        if (!ast.wasInCombat) {
            ast.wasInCombat = true;
            if (registry_.get<UnitIdentityComp>(se).isHero) {
                auto sp = registry_.get<TransformComp>(se).pos;
                showFloatingText("⚔ 进入战斗", sp.x, sp.y);
            }
        }
        if (ast.resourceType == ResourceType::Rage && school == DamageSchool::Physical && isBasicAttack) {
            // WoW-style slow weapons hit harder & less often: scale per-swing Rage so slow 2H
            // warriors are not Rage-starved compared to fast 1H weapons.
            const float swingFactor = std::clamp(ast.mainHandSwingSec(), 0.5f, 5.0f);
            const float gain = 14.0f * swingFactor;
            float prevRage = ast.mana;
            ast.mana = std::min(static_cast<float>(ast.maxMana.value()), ast.mana + gain);
            if (ast.mana > prevRage + 0.5f && registry_.get<UnitIdentityComp>(se).isHero) {
                auto sp = registry_.get<TransformComp>(se).pos;
                showFloatingText(std::format("+{:.0f} 怒气", ast.mana - prevRage), sp.x, sp.y);
            }
        } else if (ast.resourceType == ResourceType::Energy && isBasicAttack) {
            // Slower 1H/daggers generate proportionally more Combo Points per hit to keep the
            // builder cadence close to the old fast-weapon pacing.
            const int32_t gain = std::clamp(
                static_cast<int32_t>(std::lround(1.55f * ast.mainHandSwingSec())), 1, 5);
            int32_t prevCp = ast.comboPoints;
            ast.comboPoints = std::min(ast.maxComboPoints, ast.comboPoints + gain);
            if (ast.comboPoints > prevCp && registry_.get<UnitIdentityComp>(se).isHero) {
                auto sp = registry_.get<TransformComp>(se).pos;
                showFloatingText(std::format("+{}★ ({}/{})", ast.comboPoints - prevCp, ast.comboPoints, ast.maxComboPoints), sp.x, sp.y);
            }
        } else if (ast.resourceType == ResourceType::Focus && isBasicAttack) {
            const float gain = 8.5f * std::clamp(ast.mainHandSwingSec(), 0.5f, 5.0f);
            float prevFocus = ast.mana;
            ast.mana = std::min(static_cast<float>(ast.maxMana.value()), ast.mana + gain);
            if (ast.mana > prevFocus + 0.5f && registry_.get<UnitIdentityComp>(se).isHero) {
                auto sp = registry_.get<TransformComp>(se).pos;
                showFloatingText(std::format("+{:.0f} 集中", ast.mana - prevFocus), sp.x, sp.y);
            }
        }
    }

    for (auto bit = bl.active.begin(); bit != bl.active.end();) {
        if (bit->breakOnDamage) {
            bool shouldBreak = true;
            if (!bit->isStealth && isPvpHit && pvpBalance_.breakOnDamageHpPct > 0.0f) {
                const float maxHpVal = std::max(1.0f, static_cast<float>(stats.maxHp.value()));
                bit->breakDamageAccum += finalDmg;
                shouldBreak = (bit->breakDamageAccum >= maxHpVal * pvpBalance_.breakOnDamageHpPct);
            }
            if (shouldBreak) {
                removeBuffModifiers(stats, bit->instanceId);
                showFloatingText(bit->isStealth ? "显形破隐!" : "解除变形!", pos.x, pos.y);
                bit = bl.active.erase(bit);
            } else {
                ++bit;
            }
        } else {
            ++bit;
        }
    }

    // Data-driven Boss Multi-Phase Timeline (BakedUnitProto::bossPhases; legacy 60/30 fallback).
    bool bossSummonPending = false;
    const int32_t bossOwner = id.owner;
    if (stats.hp > 0.0f && registry_.all_of<MonsterAIComp>(te) &&
        registry_.get<MonsterAIComp>(te).profile == AIProfile::BossCaster) {
        float ratio = stats.hp / std::max(1.0f, static_cast<float>(stats.maxHp.value()));
        auto& meta = registry_.get_or_emplace<UnitInstanceMetaComp>(te);
        const auto* bossProto = bakedDb_.getUnit(id.protoIndex);
        if (bossProto && !bossProto->bossPhases.empty()) {
            for (std::size_t pi = 0; pi < bossProto->bossPhases.size() && pi < 32; ++pi) {
                if (meta.bossPhaseMask & (1u << pi)) continue;
                const auto& ph = bossProto->bossPhases[pi];
                if (ratio > ph.hpThreshold) continue;
                const auto* ab = ph.abilityId.empty() ? nullptr : bakedDb_.getAbilityById(ProtoId(ph.abilityId));
                // Only consume the phase bit when the phase ability can actually be cast; otherwise
                // keep it so a later hit retries instead of losing the phase forever.
                const bool canCast = ph.abilityId.empty() ||
                    (ab && !ab->isPassive && !bl.isPolymorphed() && !bl.isStunned() && !bl.isSilenced() &&
                     !stats.isSchoolLocked(ab->damageSchool));
                if (!canCast) continue;
                meta.bossPhaseMask |= (1u << pi);
                if (!ph.banner.empty()) {
                    showHudMessage(ph.banner, 4.0f);
                    showFloatingText(ph.banner, pos.x, pos.y);
                }
                if (ab) castAbilityAtPoint(target, ph.abilityId, pos.x, pos.y, 2);
            }
        } else {
            // Legacy fallback for bosses authored without a boss_phases table.
            if (!(meta.bossPhaseMask & 1u) && ratio <= 0.60f) {
                const auto* stompAb = bakedDb_.getAbilityById(ProtoId("ability.base.war_stomp"));
                const bool canCast = stompAb && !stompAb->isPassive && !bl.isPolymorphed() && !bl.isStunned() &&
                                     !bl.isSilenced() && !stats.isSchoolLocked(stompAb->damageSchool);
                if (canCast) {
                    meta.bossPhaseMask |= 1u;
                    showFloatingText("Boss 二阶段：大地践踏!", pos.x, pos.y);
                    castAbilityAtPoint(target, "ability.base.war_stomp", pos.x, pos.y, 2);
                }
            }
            if (!(meta.bossPhaseMask & 2u) && ratio <= 0.30f) {
                meta.bossPhaseMask |= 2u;
                showFloatingText("Boss 终极狂暴：召唤护卫!", pos.x, pos.y);
                addBuffFromSource(target, target, "buff.base.war_drums", kBossEnrageDurationSec);
                bossSummonPending = true; // deferred: createUnit() mid-damage reallocates ECS pools
            }
        }
    }

    if (source.valid()) {
        if (registry_.all_of<MonsterAIComp>(te)) {
            auto& ai = registry_.get<MonsterAIComp>(te);
            if (ai.state != AIState::ReturnLeash) {
                const float dmgThreat = finalDmg * threatMultFor(source);
                ai.addThreat(source, dmgThreat);
                recordThreatStat(source, dmgThreat);
            }
        } else if (!id.isHero && !id.isStructure && isHostileMonsterUnit(te)) {
            auto& tCm = registry_.get<CombatComp>(te);
            if (!tCm.currentTarget.valid()) {
                tCm.currentTarget = source;
                orderAttackUnit(target, source);
            }
        }
        // Social Aggro / Camp Assist: alert nearby allied monsters (within 11.5 units) when one is attacked!
        if (!id.isHero && !id.isStructure && isHostileMonsterUnit(te)) {
            auto allies = spatialGrid_.queryRadius(pos, 11.5f, id.owner);
            for (EntityHandle ah : allies) {
                if (ah == target) continue;
                entt::entity ae = resolveEntity(ah);
                if (ae == entt::null) continue;
                const auto& aid = registry_.get<UnitIdentityComp>(ae);
                if (aid.dead || aid.isStructure || aid.owner != id.owner) continue;
                if (registry_.all_of<MonsterAIComp>(ae)) {
                    auto& aAi = registry_.get<MonsterAIComp>(ae);
                    if (aAi.state != AIState::ReturnLeash) {
                        aAi.addThreat(source, std::max(18.0f, finalDmg * 0.6f) * threatMultFor(source));
                    }
                } else {
                    auto& aCm = registry_.get<CombatComp>(ae);
                    auto& aOrd = registry_.get<OrderComp>(ae);
                    if (!aCm.currentTarget.valid() && aOrd.kind == OrderKind::Idle) {
                        aCm.currentTarget = source;
                        orderAttackUnit(ah, source);
                    }
                }
            }
        }
    }

    // WoW-style floating combat text: plain integer only; white = auto-attack, yellow = skill/spell, crit = 2x size
    VisualEvent dmgEv;
    dmgEv.kind = VisualEventKind::FloatingText;
    dmgEv.pos = pos;
    dmgEv.height = terrain_.sampleHeight(pos.x, pos.y) + 1.6f;
    dmgEv.textOrFx = std::format("{:.0f}", finalDmg);
    dmgEv.color = isBasicAttack ? Color4{1.0f, 1.0f, 1.0f, 1.0f} : Color4{1.0f, 0.90f, 0.14f, 1.0f};
    dmgEv.school = school;
    dmgEv.radius = 1.0f;
    dmgEv.isCrit = isCritHit;
    pendingVisualEvents_.push_back(std::move(dmgEv));

    EventContext dmgCtx;
    dmgCtx.eventName = "OnUnitDamaged";
    dmgCtx.triggeringUnit = target;
    dmgCtx.attackingUnit = source;
    dmgCtx.damageAmount = finalDmg;
    deferredEvents_.push_back({"OnUnitDamaged", "", dmgCtx});

    if (stats.hp <= 0.0f) {
        processUnitDeath(target, source);
    }

    // Deferred after every reference into the ECS pools is dead: createUnit() may reallocate them.
    if (bossSummonPending) {
        for (EntityHandle add : {
                 createUnit(bossOwner, "unit.base.melee", std::clamp(pos.x + 1.5f, 1.0f, terrain_.worldWidth() - 1.0f), pos.y),
                 createUnit(bossOwner, "unit.base.melee", std::clamp(pos.x - 1.5f, 1.0f, terrain_.worldWidth() - 1.0f), pos.y)}) {
            if (auto ae = resolveEntity(add); ae != entt::null) {
                registry_.get_or_emplace<UnitInstanceMetaComp>(ae).isBossSummon = true;
            }
        }
    }

    // On-hit class mechanics: Paladin seals / Judgement debuffs / Hunter Aspect of the Viper.
    if (isBasicAttack && school == DamageSchool::Physical && finalDmg > 0.5f && source.valid()) {
        entt::entity teNow = resolveEntity(target);
        if (teNow != entt::null && !registry_.get<UnitIdentityComp>(teNow).dead) {
            triggerOnHitClassMechanics(source, target, finalDmg);
        }
    }
}

void SimWorld::processUnitDeath(EntityHandle target, EntityHandle source) {
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return;
    auto& id = registry_.get<UnitIdentityComp>(te);
    if (id.dead) return;
    id.dead = true;
    registry_.get<StatsComp>(te).hp = 0.0f;
    // Death recap: keep the last 5 seconds of incoming damage for the death screen.
    if (id.isHero && id.owner >= 0 && id.owner < 8) {
        auto& out = lastDeathRecap_[static_cast<std::size_t>(id.owner)];
        out.clear();
        if (auto rcIt = deathRecap_.find(target.pack()); rcIt != deathRecap_.end()) {
            for (const auto& rc : rcIt->second) {
                if (rc.tick + 150 < tick_) continue; // 5s window
                DeathRecapHitView hv;
                hv.sourceName = rc.sourceName;
                hv.ability = rc.ability;
                hv.amount = rc.amount;
                hv.agoSec = static_cast<float>(tick_ - rc.tick) * kFixedDt;
                out.push_back(std::move(hv));
            }
        }
    }
    if (id.isHero) {
        dismountHero(target, false); // v37: death dismounts & strips mount speed modifier
        damageAllHeroEquipment(te, 10); // WoW-style 10% durability loss on death
    }

    const auto* deadProto = bakedDb_.getUnit(id.protoIndex);
    const Vec2 pos = registry_.get<TransformComp>(te).pos;
    int32_t killerOwner = -1;
    int32_t killerHeroLevel = 0;
    if (auto se = resolveEntity(source); se != entt::null) {
        killerOwner = registry_.get<UnitIdentityComp>(se).owner;
        if (const auto* sp = registry_.try_get<HeroProgressComp>(se)) {
            killerHeroLevel = sp->level;
        } else {
            for (EntityHandle hh : liveHandlesSnapshot()) {
                entt::entity he = resolveEntity(hh);
                if (he == entt::null) continue;
                const auto& hid = registry_.get<UnitIdentityComp>(he);
                if (!hid.isHero || hid.owner != killerOwner) continue;
                if (const auto* hp = registry_.try_get<HeroProgressComp>(he)) {
                    killerHeroLevel = std::max(killerHeroLevel, hp->level);
                }
            }
        }
    }
    if (killerOwner >= 0 && killerOwner != id.owner && killerOwner < 8 && deadProto) {
        float goldMul = 1.0f, expMul = 1.0f;
        if (dungeonState_.active && (id.owner == 7 || id.owner == 2) && !id.isHero) {
            bool isBoss = (deadProto->aiProfile == AIProfile::BossCaster);
            auto sc = DungeonGenerator::ComputeMonsterScaling(balanceConfig_, dungeonState_.level,
                                                              dungeonState_.difficulty, dungeonState_.affixes, isBoss, 1);
            goldMul = sc.goldMult;
            expMul = sc.expMult;
        }
        int32_t goldReward = std::max(1, static_cast<int32_t>(std::lround(deadProto->bountyGold * goldMul)));
        const int32_t baseExpReward = std::max(1, static_cast<int32_t>(std::lround(deadProto->bountyExp * expMul)));
        const bool openWorldCapReached = !dungeonState_.active && killerHeroLevel >= rules_.openWorldHeroMaxLevel;
        playerScores_[static_cast<std::size_t>(killerOwner)] += goldReward;
        playerGold_[static_cast<std::size_t>(killerOwner)] += goldReward;
        // Party / Allied Gold & EXP Sharing via AllianceMatrix!
        for (int32_t ap = 1; ap < 8; ++ap) {
            if (alliance_.sharesExpAndGold(killerOwner, ap)) {
                playerGold_[static_cast<std::size_t>(ap)] += std::max(1, goldReward / 2);
            }
        }
        for (EntityHandle hh : liveHandlesSnapshot()) {
            entt::entity he = resolveEntity(hh);
            if (he != entt::null && registry_.get<UnitIdentityComp>(he).isHero &&
                !registry_.get<UnitIdentityComp>(he).dead) {
                int32_t ho = registry_.get<UnitIdentityComp>(he).owner;
                if (ho == killerOwner || alliance_.sharesExpAndGold(killerOwner, ho)) {
                    const int32_t heroLv = getHeroLevel(hh);
                    // Level-difference exp falloff applies to open-world kills; dungeons use tier expMult.
                    const float expMulByLevel = dungeonState_.active ? 1.0f
                        : ComputeMonsterExpMultiplier(heroLv, id.unitLevel);
                    const int32_t expGain = static_cast<int32_t>(std::lround(static_cast<float>(baseExpReward) * expMulByLevel));
                    if (expGain > 0) {
                        addHeroExp(hh, expGain);
                    } else if (ho == killerOwner) {
                        const Vec2 heroPos = registry_.get<TransformComp>(he).pos;
                        const auto& hintIdx = static_cast<std::size_t>(std::clamp(killerOwner, 0, 7));
                        if (openWorldCapReached) {
                            // Repeat hint at most once every 20s while farming capped open-world mobs.
                            if (lastOpenWorldCapHintTick_[hintIdx] == 0 ||
                                tick_ - lastOpenWorldCapHintTick_[hintIdx] >= 20 * kFixedTickHz) {
                                lastOpenWorldCapHintTick_[hintIdx] = tick_;
                                showFloatingText(std::format("野外已达 Lv.{} 等级上限：击杀怪物无法获得经验，请进入随机副本升级（动作条[副本] / Shift+D）",
                                                             rules_.openWorldHeroMaxLevel), heroPos.x, heroPos.y);
                            }
                        } else if (expMulByLevel <= 0.0f) {
                            // Gray mob (>=5 levels below): repeat hint at most once every 15s.
                            if (lastGrayMobHintTick_[hintIdx] == 0 ||
                                tick_ - lastGrayMobHintTick_[hintIdx] >= 15 * kFixedTickHz) {
                                lastGrayMobHintTick_[hintIdx] = tick_;
                                showFloatingText(std::format("经验 +0：{} 是低于你 {} 级的灰名怪，不提供经验",
                                                             bakedDb_.stringTable().lookup(deadProto->nameKey),
                                                             std::max(5, heroLv - id.unitLevel)), heroPos.x, heroPos.y);
                            }
                        }
                    }
                }
            }
        }
        // v37: 击杀声望奖励(含队伍共享) — deadProto->faction_id + rep_kill_amount
        grantKillReputation(killerOwner, *deadProto);
        // 自动推进击杀类任务目标（由击杀者的玩家队伍计数）。
        if (killerOwner >= 1 && killerOwner <= 6) {
            EntityHandle questHero = getMainHero(killerOwner);
            if (!questHero.valid() && source.valid()) questHero = source;
            advanceQuestObjectives(QuestObjectiveType::Kill, deadProto->idStr, 1, killerOwner, questHero);
        }
    }
    // Warlock Drain Soul: killing a target afflicted by Drain Soul grants its caster 1 Soul Shard (cap 5).
    if (!id.isHero && registry_.all_of<BuffListComp>(te)) {
        const ProtoId drainSoulBuffId = ProtoId("buff.warlock.drain_soul");
        const auto& deadBuffs = registry_.get<BuffListComp>(te);
        for (const auto& b : deadBuffs.active) {
            if (b.buffId != drainSoulBuffId) continue;
            entt::entity se = resolveEntity(b.source);
            if (se != entt::null) {
                const auto& sid = registry_.get<UnitIdentityComp>(se);
                if (sid.isHero && !sid.dead) {
                    auto& sst = registry_.get<StatsComp>(se);
                    if (sst.soulShards < sst.maxSoulShards) {
                        ++sst.soulShards;
                        const Vec2 sp = registry_.get<TransformComp>(se).pos;
                        showFloatingText(std::format("+1 灵魂碎片 ({}/{})", sst.soulShards, sst.maxSoulShards), sp.x, sp.y);
                    }
                }
            }
            break;
        }
    }
    // Dungeon Progress, Mythic+ Bolstering Affix & Boss Clear Reward Chest!
    if (dungeonState_.active && (id.owner == 7 || id.owner == 2) && !id.isHero) {
        ++dungeonState_.killedMonsters;
        if (dungeonState_.affixes & Affix_Bolstering) {
            auto nearbyAllies = getUnitsInRange(pos.x, pos.y, 5.0f, id.owner);
            for (EntityHandle nah : nearbyAllies) {
                if (nah != target) addBuff(nah, "buff.base.war_drums", 10.0f);
            }
        }
        const bool isBossKill = (deadProto && deadProto->aiProfile == AIProfile::BossCaster);
        if (!isBossKill && (dungeonState_.affixes & Affix_Bursting)) {
            // 崩裂：非首领怪物死亡时，全体存活英雄受到其最大生命值 4% 的暗影伤害。
            for (EntityHandle hh : liveHandlesSnapshot()) {
                entt::entity he = resolveEntity(hh);
                if (he == entt::null) continue;
                const auto& hid = registry_.get<UnitIdentityComp>(he);
                if (hid.dead || !hid.isHero) continue;
                auto& hs = registry_.get<StatsComp>(he);
                const float burstDmg = std::max(1.0f, static_cast<float>(hs.maxHp.value()) * 0.04f);
                dealDamageEx(kInvalidEntity, hh, burstDmg, DamageType::Magic, false, DamageSchool::Shadow);
            }
        }
        if (!isBossKill && (dungeonState_.affixes & Affix_Sanguine)) {
            // 血池：非首领怪物死亡时在脚下留下 8 秒血池，站在其中的英雄受到持续暗影伤害。
            ActiveGroundZone pool;
            pool.caster = kInvalidEntity;
            pool.casterOwner = 7;
            pool.pos = pos;
            pool.radius = 3.2f;
            pool.damagePerPulse = 12.0f + dungeonState_.level * 4.0f;
            pool.targetMaxHpPct = 0.028f + static_cast<float>(std::clamp(dungeonState_.level - 1, 0, 20)) * 0.0012f;
            pool.school = DamageSchool::Shadow;
            pool.vfxKind = "blood_pool";
            pool.remainingPulses = 16;      // 16 * 0.5s = 8s
            pool.pulseIntervalTicks = 15;
            pool.ticksUntilNextPulse = 15;
            // Spawn the visible sanguine pool immediately (pure visual event; never affects sim hash/RNG).
            playSpellVfx(pool.vfxKind, pool.pos.x, pool.pos.y, static_cast<int32_t>(pool.school), pool.radius);
            groundZones_.push_back(std::move(pool));
        }
        if (deadProto && deadProto->aiProfile == AIProfile::BossCaster && !dungeonState_.bossDefeated) {
            dungeonState_.bossDefeated = true;
            if (dungeonState_.difficulty == DungeonDifficulty::MythicPlus && !dungeonState_.enemyForcesComplete()) {
                showFloatingText(std::format("还需清除敌方部队 {}/{} 才能通关大秘境!",
                                             dungeonState_.killedMonsters, dungeonState_.enemyForcesRequired),
                                 pos.x, pos.y);
            } else {
                completeDungeonRun();
            }
        }
        // Enemy forces reached 100% after the boss already fell -> complete now.
        if (dungeonState_.bossDefeated && !dungeonState_.completed && dungeonState_.enemyForcesComplete()) {
            completeDungeonRun();
        }
    }
    std::string lootId = deadProto ? deadProto->lootTableId : "";
    bool lootOverridden = false;
    float lootChanceMult = 1.0f;
    if (const auto* meta = registry_.try_get<UnitInstanceMetaComp>(te)) {
        lootChanceMult = meta->lootChanceMult;
        if (!meta->overrideLootTable.empty()) {
            lootId = meta->overrideLootTable;
            lootOverridden = true;
        }
        if (meta->respawnSec > 0.0f && deadProto) {
            UnitPlacement rp;
            rp.protoId = deadProto->idStr;
            rp.owner = id.owner;
            rp.x = meta->spawnPos.x;
            rp.y = meta->spawnPos.y;
            rp.facing = meta->spawnFacing;
            rp.pitch = meta->spawnPitch;
            rp.roll = meta->spawnRoll;
            rp.startLevel = meta->startLevel;
            rp.overrideLootTable = meta->overrideLootTable;
            rp.lootChanceMult = meta->lootChanceMult;
            rp.respawnSec = meta->respawnSec;
            rp.dialogueId = meta->dialogueId;
            rp.questGiverId = meta->questGiverId;
            rp.patrolWaypoints = meta->patrolWaypoints;
            rp.scale = meta->visualScaleOverride;
            rp.skinModelKind = meta->skinModelKind;
            rp.teamColorHex = meta->teamColorHex;
            rp.collisionRadius = meta->collisionRadiusOverride;
            rp.instanceTag = id.instanceTag;
            pendingUnitRespawns_.push_back({std::move(rp), std::max(30, static_cast<int32_t>(meta->respawnSec * kFixedTickHz))});
        }
    }
    // 副本分级 + 野外掉落规则：野外装备最高 T0 且掉率随英雄等级递减（不再于 Lv.40 直接停掉）；
    // 副本按英雄等级分档 T0 / T1 / T2+，超出当前阶位的装备条目会被过滤。
    const bool inDungeonCtx = dungeonState_.active;
    const bool isBossDeath = deadProto && deadProto->aiProfile == AIProfile::BossCaster;
    if (!lootOverridden && deadProto && !deadProto->inlineDrops.empty()) {
        rollInlineDropsForContext(deadProto->inlineDrops, pos.x, pos.y, killerHeroLevel, inDungeonCtx);
    } else if (!lootId.empty()) {
        std::string effectiveLootId = lootId;
        // 野外非首领怪不使用副本掉落表（避免营地 guard_leash 怪套用 normal/heroic 回落表造成 5 倍以上掉装）。
        if (!inDungeonCtx && !isBossDeath && effectiveLootId.rfind("loot.dungeon.", 0) == 0) {
            effectiveLootId = "loot.creep.common";
        }
        rollLootTableForContext(effectiveLootId, pos.x, pos.y, killerHeroLevel, inDungeonCtx, isBossDeath, lootChanceMult);
    }
    if (id.isHero && id.owner > 0) {
        if (pvpMatch_.active) {
            // Arena elimination: no altar revival, no durability loss; update scoreboard & check team wipe.
            onPvpArenaHeroKilled(target, source);
            showFloatingText("竞技场阵亡（淘汰）!", pos.x, pos.y);
        } else {
            DeadHeroRecord rec;
            rec.owner = id.owner;
            rec.protoId = deadProto ? deadProto->idStr : "unit.base.hero";
            rec.heroClass = id.heroClass;
            rec.level = getHeroLevel(target);
            rec.reviveRemainingTicks = 300;
            rec.buyoutGoldCost = 100 + rec.level * 50;
            rec.isCompanion = id.isCompanion;
            rec.companionStance = id.companionStance;
            if (const auto* ai = registry_.try_get<MonsterAIComp>(te)) {
                rec.spawnPos = ai->homePos;
                rec.hasSpawnPos = true;
            }
            // P0-1: snapshot the character build at the moment of death so revival can restore the
            // exact gear / bag / spellbook / talent tree / glyphs instead of a bare starter kit.
            if (const auto* hp = registry_.try_get<HeroProgressComp>(te)) rec.progress = *hp;
            if (const auto* ab = registry_.try_get<AbilityBookComp>(te)) rec.abilityBook = *ab;
            if (const auto* inv = registry_.try_get<InventoryComp>(te)) rec.inventory = *inv;
            if (const auto* eq = registry_.try_get<EquipmentComp>(te)) rec.equipment = *eq;
            if (const auto* tt = registry_.try_get<TalentTreeComp>(te)) rec.talents = *tt;
            if (const auto* gc = registry_.try_get<GlyphComp>(te)) rec.glyphs = *gc;
            if (const auto* ws = registry_.try_get<WeaponSkillComp>(te)) rec.weaponSkills = *ws;
            deadHeroes_.push_back(std::move(rec));
            showFloatingText(id.isCompanion ? "辅助英雄阵亡! 祭坛复活倒计时 10s" : "英雄阵亡! 祭坛复活倒计时 10s", pos.x, pos.y);
            // Keystone (Mythic+) death penalty: every hero death costs 5 seconds on the clock.
            if (dungeonState_.active && dungeonState_.timed && !dungeonState_.completed) {
                dungeonState_.deathPenaltySec += 5;
            }
            if (dungeonState_.active) {
                bool anyHeroAlive = false;
                for (EntityHandle hh : liveHandlesSnapshot()) {
                    entt::entity he = resolveEntity(hh);
                    if (he == entt::null) continue;
                    const auto& hid = registry_.get<UnitIdentityComp>(he);
                    if (hid.isHero && !hid.dead) { anyHeroAlive = true; break; }
                }
                if (!anyHeroAlive) dungeonWipeResetPending_ = true;
            }
        }
    }
    pendingVisualEvents_.push_back({VisualEventKind::UnitDied, pos, terrain_.sampleHeight(pos.x, pos.y) + 0.5f, "death", {0.95f, 0.2f, 0.2f, 1.0f}});
    const std::string deathSound = (deadProto && !deadProto->voiceSet.empty())
        ? ("voice." + deadProto->voiceSet + ".death")
        : ((deadProto && !deadProto->sfxDeath.empty()) ? deadProto->sfxDeath : "sound.base.death");
    playSoundProto(deathSound, pos.x, pos.y);
    EventContext deathCtx;
    deathCtx.eventName = "OnUnitDeath";
    deathCtx.triggeringUnit = target;
    deathCtx.attackingUnit = source;
    deferredEvents_.push_back({"OnUnitDeath", "", deathCtx});

    // Death means the unit is no longer inside its tracked regions.
    if (auto* tracker = registry_.try_get<RegionTrackerComp>(te); tracker && !tracker->insideRegions.empty()) {
        for (const auto& rid : tracker->insideRegions) {
            EventContext rctx;
            rctx.eventName = "OnUnitLeaveRegion";
            rctx.triggeringUnit = target;
            rctx.regionId = rid;
            deferredEvents_.push_back({"OnUnitLeaveRegion", rid, rctx});
        }
        tracker->insideRegions.clear();
    }
}

void SimWorld::addBuff(EntityHandle target, std::string_view buffId, float durationOverride) {
    addBuffFromSource(kInvalidEntity, target, buffId, durationOverride);
}

void SimWorld::removeBuff(EntityHandle target, std::string_view buffId) {
    entt::entity e = resolveEntity(target);
    if (e == entt::null) return;
    ProtoId bid(buffId);
    auto& bl = registry_.get<BuffListComp>(e);
    auto& stats = registry_.get<StatsComp>(e);
    for (auto it = bl.active.begin(); it != bl.active.end(); ++it) {
        if (it->buffId == bid) {
            removeBuffModifiers(stats, it->instanceId);
            bl.active.erase(it);
            return;
        }
    }
}

bool SimWorld::cancelBuffInstance(EntityHandle target, uint64_t instanceId, int32_t requestingPlayer) {
    entt::entity e = resolveEntity(target);
    if (e == entt::null || !isUnitAlive(target)) return false;
    if (getUnitOwner(target) != requestingPlayer) return false;
    const auto* bl = registry_.try_get<BuffListComp>(e);
    if (!bl) return false;
    bool found = false;
    for (const auto& b : bl->active) {
        if (b.instanceId != instanceId) continue;
        found = true;
        if (b.isHarmful) return false;
        const auto* bp = bakedDb_.getBuffById(b.buffId);
        // Stances / forms / seals / passive aura effects cannot be right-click canceled (WoW rule).
        if (bp && !bp->formGroup.empty()) return false;
        break;
    }
    if (!found) return false;
    removeBuffModifiers(registry_.get<StatsComp>(e), instanceId);
    auto& blm = registry_.get<BuffListComp>(e);
    for (auto it = blm.active.begin(); it != blm.active.end(); ++it) {
        if (it->instanceId == instanceId) {
            blm.active.erase(it);
            return true;
        }
    }
    return false;
}

// WoW implicit-target resolution. `lenient` is used by the point-based script/AI API, where the
// click point may be a unit position or the caster itself rather than a picked unit.
bool SimWorld::resolveCastTarget(entt::entity casterE, const BakedAbilityProto& ab, float clickX, float clickY,
                                 float& inOutX, float& inOutY, EntityHandle& outTargetUnit, bool lenient,
                                 EntityHandle explicitTarget) {
    outTargetUnit = kInvalidEntity;
    const auto& cid = registry_.get<UnitIdentityComp>(casterE);
    const Vec2 cpos = registry_.get<TransformComp>(casterE).pos;
    const std::string& tt = ab.targetType;
    // 天赋可放大施法距离（单体/点地判定统一使用缩放后的射程）
    const float effRange = ab.castRange * computeTalentAbilityMods(casterE, ab.idStr).rangeMult;

    if (tt == "unit_enemy" || tt == "unit_ally") {
        const bool wantAlly = (tt == "unit_ally");
        const EntityHandle casterHandle = registry_.get<HandleTag>(casterE).handle;
        EntityHandle best = kInvalidEntity;
        if (explicitTarget.valid()) {
            entt::entity te = resolveEntity(explicitTarget);
            if (te != entt::null) {
                const auto& tid = registry_.get<UnitIdentityComp>(te);
                const bool factionOk = wantAlly ? (tid.owner == cid.owner || alliance_.isAlly(cid.owner, tid.owner))
                                                : alliance_.isEnemy(cid.owner, tid.owner);
                const bool duelOk = !isThirdPartyBlockedByDuel(casterHandle, explicitTarget);
                const bool visOk = wantAlly || isUnitVisibleTo(explicitTarget, cid.owner);
                if (!tid.dead && factionOk && duelOk && visOk) {
                    best = explicitTarget;
                }
            }
        } else {
            const float pickR = lenient ? std::max(2.0f, effRange + 1.0f) : 2.0f;
            float bestD2 = 1e30f;
            for (EntityHandle cand : spatialGrid_.queryRadius({clickX, clickY}, pickR, -1)) {
                entt::entity te = resolveEntity(cand);
                if (te == entt::null) continue;
                const auto& tid = registry_.get<UnitIdentityComp>(te);
                if (tid.dead) continue;
                const bool factionOk = wantAlly ? (tid.owner == cid.owner || alliance_.isAlly(cid.owner, tid.owner))
                                                : alliance_.isEnemy(cid.owner, tid.owner);
                if (!factionOk) continue;
                if (isThirdPartyBlockedByDuel(casterHandle, cand)) continue;
                if (!wantAlly && !isUnitVisibleTo(cand, cid.owner)) continue;
                const Vec2 tp = registry_.get<TransformComp>(te).pos;
                const float d2 = Vec2::distanceSq(tp, {clickX, clickY});
                if (d2 < bestD2) { bestD2 = d2; best = cand; }
            }
        }
        if (!best.valid()) {
            showFloatingText(wantAlly ? "需要友方目标" : "需要敌方目标", cpos.x, cpos.y);
            return false;
        }
        float ux = 0.0f, uy = 0.0f;
        if (!getUnitPos(best, ux, uy)) return false;
        // Player casts (castAbilitySlot) enforce the WoW range window; the point-based script/AI API
        // keeps the historical permissive behaviour (the caller already positioned the caster).
        if (!lenient) {
            const float dist = Vec2::distance(cpos, {ux, uy});
            if (effRange > 0.1f && dist > effRange) {
                showFloatingText("距离太远", cpos.x, cpos.y);
                return false;
            }
            if (ab.minRange > 0.01f && dist < ab.minRange) {
                showFloatingText("距离太近", cpos.x, cpos.y);
                return false;
            }
        }
        outTargetUnit = best;
        inOutX = ux;
        inOutY = uy;
        return true;
    }

    if (tt == "point_ground") {
        const float dist = Vec2::distance(cpos, {clickX, clickY});
        if (!lenient && ab.minRange > 0.01f && dist < ab.minRange) {
            showFloatingText("距离太近", cpos.x, cpos.y);
            return false;
        }
        // WoW ground reticle: clamped to max range, never rejected.
        float px = clickX, py = clickY;
        if (!lenient && effRange > 0.1f && dist > effRange && dist > 1e-4f) {
            const Vec2 clamped = cpos + (Vec2{clickX - cpos.x, clickY - cpos.y} / dist) * effRange;
            px = clamped.x;
            py = clamped.y;
        }
        inOutX = std::clamp(px, 1.0f, terrain_.worldWidth() - 1.0f);
        inOutY = std::clamp(py, 1.0f, terrain_.worldHeight() - 1.0f);
        return true;
    }

    // cone: the click point only steers the facing, no range gate.
    if (tt == "cone") {
        inOutX = clickX;
        inOutY = clickY;
        return true;
    }

    // self
    inOutX = cpos.x;
    inOutY = cpos.y;
    return true;
}

bool SimWorld::isPartySupportTarget(EntityHandle caster, EntityHandle target) const {
    entt::entity ce = resolveEntity(caster);
    entt::entity te = resolveEntity(target);
    if (ce == entt::null || te == entt::null) return false;
    const auto& cid = registry_.get<UnitIdentityComp>(ce);
    const auto& tid = registry_.get<UnitIdentityComp>(te);
    if (tid.dead) return false;
    if (isThirdPartyBlockedByDuel(caster, target) || isDuelPair(caster, target)) return false;
    if (!alliance_.isAlly(cid.owner, tid.owner) && tid.owner != cid.owner) return false;
    if (!cid.isHero) return true;   // monsters / NPCs support their own faction
    if (tid.isHero) return true;
    const auto* sl = registry_.try_get<SummonLifetimeComp>(te);
    return sl && sl->ownerHero.valid();
}

void SimWorld::castAbilityAtPoint(EntityHandle caster, std::string_view abilityId, float x, float y, int32_t level) {
    entt::entity ce = resolveEntity(caster);
    if (ce == entt::null) return;
    const auto* ab = bakedDb_.getAbilityById(ProtoId(abilityId));
    if (!ab || ab->isPassive) return;
    float tx = x, ty = y;
    EntityHandle targetUnit = kInvalidEntity;
    if (!resolveCastTarget(ce, *ab, x, y, tx, ty, targetUnit, true)) return;
    castAbilityAtPointInternal(caster, abilityId, tx, ty, level, targetUnit);
}

void SimWorld::castAbilityAtPointInternal(EntityHandle caster, std::string_view abilityId, float x, float y,
                                          int32_t level, EntityHandle targetUnit) {
    entt::entity ce = resolveEntity(caster);
    if (ce == entt::null) return;
    const auto& bl = registry_.get<BuffListComp>(ce);
    if (bl.isPolymorphed() || bl.isStunned() || bl.isSilenced()) return;
    const auto* ab = bakedDb_.getAbilityById(ProtoId(abilityId));
    if (!ab || ab->isPassive) return;
    if (registry_.get<StatsComp>(ce).isSchoolLocked(ab->damageSchool)) return;

    // Face target immediately when beginning cast
    {
        auto& ctf = registry_.get<TransformComp>(ce);
        Vec2 toT{x - ctf.pos.x, y - ctf.pos.y};
        if (toT.lengthSq() > 1e-4f) {
            ctf.facing = TurnTowardAngle(ctf.facing, std::atan2(toT.x, toT.y), kTurnRateRadPerSec * kFixedDt);
        }
    }

    // Interruptible Cast Time / Channeling support (scaled by talent + spell/ranged haste)!
    const auto& cst = registry_.get<StatsComp>(ce);
    const bool isRangedPhysCast = (ab->damageSchool == DamageSchool::Physical) && (cst.usesRangedWeapon || ab->castRange > 5.0f);
    const float baseCastSec = ab->castTimeSec * computeTalentAbilityMods(ce, ab->idStr).castTimeMult;
    const float castSec = cst.effectiveCastTimeSec(baseCastSec, isRangedPhysCast);
    if (castSec > 0.01f) {
        auto& ch = registry_.get_or_emplace<ChannelingComp>(ce);
        int32_t ticks = std::max(1, static_cast<int32_t>(std::lround(castSec * kFixedTickHz)));
        ch.active = true;
        ch.abilityId = ab->idStr;
        ch.level = level;
        ch.targetPos = {x, y};
        ch.targetUnit = targetUnit;
        ch.remainingTicks = ticks;
        ch.totalTicks = ticks;
        ch.school = ab->damageSchool;
        ch.interruptible = ab->interruptible;
        ch.pushbackCount = 0;
        auto pos = registry_.get<TransformComp>(ce).pos;
        showFloatingText("咏唱 " + bakedDb_.stringTable().lookup(ab->nameKey) + "...", pos.x, pos.y);
        return;
    }

    executeAbilityPayload(caster, *ab, x, y, level, targetUnit);
}

std::vector<EntityHandle> SimWorld::getUnitsInRange(float x, float y, float radius, int32_t ownerFilter) const {
    return spatialGrid_.queryRadius({x, y}, radius, ownerFilter);
}

bool SimWorld::getRegionCenter(std::string_view regionId, float& outX, float& outY) const {
    if (const auto* r = terrain_.findRegion(regionId)) {
        auto c = r->bounds.center();
        outX = c.x;
        outY = c.y;
        return true;
    }
    return false;
}

void SimWorld::addScore(int32_t player, int32_t delta) {
    if (player >= 0 && player < 8) {
        playerScores_[static_cast<std::size_t>(player)] += delta;
    }
}

int32_t SimWorld::getScore(int32_t player) const {
    return (player >= 0 && player < 8) ? playerScores_[static_cast<std::size_t>(player)] : 0;
}

float SimWorld::randomFloat(float lo, float hi) {
    return rng_.nextRange(lo, hi);
}

void SimWorld::showFloatingText(std::string_view text, float x, float y) {
    pendingVisualEvents_.push_back({
        VisualEventKind::FloatingText,
        {x, y},
        terrain_.sampleHeight(x, y) + 1.8f,
        std::string(text),
        {1.0f, 0.92f, 0.35f, 1.0f}
    });
}

void SimWorld::playEffect(std::string_view fxKind, float x, float y) {
    pendingVisualEvents_.push_back({
        VisualEventKind::EffectBurst,
        {x, y},
        terrain_.sampleHeight(x, y) + 0.3f,
        std::string(fxKind),
        {0.35f, 0.85f, 1.0f, 1.0f}
    });
}

void SimWorld::playSoundProto(std::string_view soundIdOrClip, float x, float y, bool force2D) {
    if (soundIdOrClip.empty()) return;
    const BakedSoundProto* sp = bakedDb_.getSoundById(ProtoId(soundIdOrClip));
    if (!sp) {
        for (const auto& cand : bakedDb_.sounds()) {
            if (cand.clipId == soundIdOrClip) { sp = &cand; break; }
        }
    }
    VisualEvent ev;
    ev.kind = VisualEventKind::SoundCue;
    ev.pos = {x, y};
    ev.height = terrain_.sampleHeight(x, y) + 0.6f;
    if (sp) {
        ev.textOrFx = sp->clipId.empty() ? std::string(soundIdOrClip) : sp->clipId;
        ev.volume = std::clamp(sp->volume, 0.0f, 2.0f);
        // Deterministic subtle pitch jitter without disturbing gameplay rng_ stream
        float jitter = 0.0f;
        if (sp->pitchVariance > 0.001f) {
            uint64_t h = (tick_ * 1315423911ULL) ^ static_cast<uint64_t>(std::lround(x * 17.0f) * 2654435761LL) ^
                         static_cast<uint64_t>(std::lround(y * 31.0f) * 2246822519LL);
            float u = static_cast<float>(h & 0xFFFFu) / 32767.5f - 1.0f;
            jitter = u * sp->pitchVariance;
        }
        ev.pitch = std::clamp(sp->pitch + jitter, 0.25f, 4.0f);
        ev.maxDistance = std::max(5.0f, sp->maxDistance);
        ev.is3D = !force2D && sp->is3D;
    } else {
        ev.textOrFx = std::string(soundIdOrClip);
        ev.volume = 0.80f;
        ev.pitch = 1.0f;
        ev.maxDistance = 45.0f;
        ev.is3D = !force2D;
    }
    pendingVisualEvents_.push_back(std::move(ev));
}

uint64_t SimWorld::spawnProjectileFromProto(std::string_view projProtoId,
                                            EntityHandle source,
                                            EntityHandle target,
                                            Vec2 targetPos,
                                            float damage,
                                            DamageSchool school,
                                            bool isBasicAttack) {
    Vec2 startPos = targetPos;
    if (auto se = resolveEntity(source); se != entt::null) {
        startPos = registry_.get<TransformComp>(se).pos;
    }
    if (auto te = resolveEntity(target); te != entt::null && !registry_.get<UnitIdentityComp>(te).dead) {
        targetPos = registry_.get<TransformComp>(te).pos;
    }

    ProjectileEntity proj;
    proj.id = nextProjectileId_++;
    proj.protoId = std::string(projProtoId);
    proj.source = source;
    proj.target = target;
    proj.startPos = startPos;
    proj.pos = startPos;
    proj.lastTargetPos = targetPos;
    proj.totalDistance = std::max(0.5f, Vec2::distance(startPos, targetPos));
    proj.traveledDistance = 0.0f;
    proj.damage = std::max(0.0f, damage);
    proj.school = school;
    proj.isBasicAttack = isBasicAttack;

    if (const auto* pp = bakedDb_.getProjectileById(ProtoId(projProtoId))) {
        proj.speed = std::max(1.0f, pp->speed);
        proj.arcHeight = std::max(0.0f, pp->arcHeight);
        proj.homing = pp->homing;
        proj.collisionRadius = std::max(0.10f, pp->collisionRadius);
        proj.aoeRadius = std::max(0.0f, pp->splashRadius);
        proj.pierceRemaining = std::max(0, pp->pierceCount);
        proj.applyBuffId = pp->impactBuffStr;
        if (!proj.applyBuffId.empty()) {
            const auto* bp = bakedDb_.getBuffById(ProtoId(proj.applyBuffId));
            proj.buffDuration = bp ? bp->duration : 3.5f;
        }
        proj.impactVfx = pp->vfxKind;
        proj.sfxImpact = pp->sfxImpact;
        proj.color = pp->tint;
        if (!pp->sfxLaunch.empty()) {
            playSoundProto(pp->sfxLaunch, startPos.x, startPos.y);
        }
    } else {
        proj.speed = 20.0f;
        proj.arcHeight = 0.25f;
        proj.homing = true;
        proj.collisionRadius = 0.25f;
        proj.color = DamageSchoolColor(school);
        proj.sfxImpact = "sound.base.hit";
    }

    uint64_t pid = proj.id;
    projectiles_.push_back(std::move(proj));
    return pid;
}

uint64_t SimWorld::spawnProjectileFromProto(std::string_view projProtoId,
                                            EntityHandle source,
                                            EntityHandle target,
                                            float targetX,
                                            float targetY,
                                            float damage,
                                            int32_t schoolIdx) {
    DamageSchool sc = static_cast<DamageSchool>(std::clamp(schoolIdx, 0, 5));
    return spawnProjectileFromProto(projProtoId, source, target, Vec2{targetX, targetY}, damage, sc, false);
}

namespace {

DamageSchool ParseDamageSchoolKey(std::string_view s) noexcept {
    if (s == "frost") return DamageSchool::Frost;
    if (s == "fire") return DamageSchool::Fire;
    if (s == "nature") return DamageSchool::Nature;
    if (s == "shadow") return DamageSchool::Shadow;
    if (s == "arcane") return DamageSchool::Arcane;
    return DamageSchool::Physical;
}

int32_t ParseEquipSlotKey(std::string_view s) noexcept {
    if (s == "main_hand") return static_cast<int32_t>(EquipSlot::MainHand);
    if (s == "off_hand") return static_cast<int32_t>(EquipSlot::OffHand);
    if (s == "head") return static_cast<int32_t>(EquipSlot::Head);
    if (s == "chest") return static_cast<int32_t>(EquipSlot::Chest);
    if (s == "legs") return static_cast<int32_t>(EquipSlot::Legs);
    if (s == "feet") return static_cast<int32_t>(EquipSlot::Feet);
    if (s == "hands") return static_cast<int32_t>(EquipSlot::Hands);
    if (s == "accessory") return static_cast<int32_t>(EquipSlot::Accessory);
    if (s == "neck") return static_cast<int32_t>(EquipSlot::Neck);
    if (s == "ring1") return static_cast<int32_t>(EquipSlot::Ring1);
    if (s == "ring2") return static_cast<int32_t>(EquipSlot::Ring2);
    if (s == "shoulder") return static_cast<int32_t>(EquipSlot::Shoulder);
    return -1;
}

} // namespace

std::vector<HeroClassKitDef> DefaultHeroClassKits() {
    // 1 级初始出装统一使用 T0（ilvl < 26）装备，满足 40 级以下最多穿戴 T0 的等级限制。
    return {
        {"mage", {"ability.wow.frostbolt", "ability.wow.blizzard", "ability.base.blink",
                  "ability.wow.pyroblast", "ability.wow.ice_block", "ability.base.summon_elemental",
                  "ability.mage.fireball", "ability.mage.frost_nova", "ability.mage.cone_of_cold",
                  "ability.base.polymorph", "ability.mage.evocation", "ability.mage.arcane_missiles"},
         {"item.nonset.cloth_caster_head_t1", "item.nonset.cloth_caster_chest_t1", "item.nonset.staff2_t1"},
         {"main_hand:enchant.base.frostbrand"},
         {{"frost", 0.30f}, {"arcane", 0.30f}}},
        {"priest", {"ability.wow.penance", "ability.wow.shadow_word_pain", "ability.wow.psychic_scream",
                    "ability.wow.guardian_spirit", "ability.base.power_word_shield", "ability.base.dispel_magic",
                    "ability.class.mind_blast", "ability.priest.mind_flay", "ability.priest.flash_heal",
                    "ability.class.holy_nova", "ability.priest.shadow_word_death"},
         {"item.nonset.cloth_caster_head_t1", "item.nonset.cloth_caster_chest_t1", "item.nonset.staff2_t1"},
         {"main_hand:enchant.base.crusader"},
         {{"shadow", 0.35f}}},
        {"warrior", {"ability.class.charge", "ability.wow.mortal_strike", "ability.wow.thunder_clap",
                     "ability.wow.bladestorm", "ability.wow.execute", "ability.wow.shield_wall",
                     "ability.warrior.defensive_stance", "ability.warrior.berserker_stance",
                     "ability.base.taunt_roar",
                     "ability.class.whirlwind", "ability.warrior.bloodthirst",
                     "ability.warrior.shield_slam", "ability.warrior.battle_shout"},
         {"item.nonset.plate_str_head_t1", "item.nonset.plate_str_chest_t1", "item.nonset.greatsword_t1"},
         {"main_hand:enchant.base.fiery"},
         {}},
        {"rogue", {"ability.class.sinister_strike", "ability.class.fan_of_knives", "ability.class.eviscerate",
                   "ability.wow.kidney_shot", "ability.class.shadowstep", "ability.wow.cloak_of_shadows",
                   "ability.rogue.backstab", "ability.rogue.rupture", "ability.rogue.slice_and_dice",
                   "ability.wow.vanish", "ability.wow.killing_spree"},
         {"item.nonset.leather_agi_head_t1", "item.nonset.leather_agi_chest_t1",
          "item.nonset.sword1_t1", "item.base.sword_1h"},
         {"main_hand:enchant.base.frostbrand", "off_hand:enchant.base.fiery"},
         {{"nature", 0.25f}}},
        {"warlock", {"ability.wow.chaos_bolt", "ability.class.rain_of_fire", "ability.class.curse_agony",
                     "ability.wow.infernal_summon", "ability.wow.death_coil", "ability.wow.hellfire",
                     "ability.warlock.drain_soul", "ability.warlock.soul_fire",
                     "ability.warlock.shadow_bolt", "ability.warlock.corruption",
                     "ability.warlock.immolate", "ability.warlock.life_tap", "ability.warlock.fear"},
         {"item.nonset.cloth_caster_head_t1", "item.nonset.cloth_caster_chest_t1", "item.nonset.staff2_t1"},
         {"main_hand:enchant.base.fiery"},
         {{"shadow", 0.35f}, {"fire", 0.30f}}},
        {"paladin", {"ability.class.judgement", "ability.wow.divine_storm", "ability.wow.hammer_of_justice",
                     "ability.wow.avenging_wings", "ability.wow.lay_on_hands", "ability.base.devotion_aura",
                     "ability.paladin.seal_righteousness", "ability.paladin.seal_wisdom",
                     "ability.paladin.seal_light",
                     "ability.paladin.crusader_strike", "ability.class.consecration",
                     "ability.paladin.divine_shield", "ability.paladin.flash_of_light",
                     "ability.paladin.exorcism"},
         {"item.nonset.plate_holy_head_t1", "item.nonset.plate_holy_chest_t1", "item.nonset.plate_holy_legs_t1",
          "item.nonset.plate_holy_feet_t1", "item.base.sword_1h", "item.nonset.shield_t1"},
         {"main_hand:enchant.base.crusader"},
         {}},
        {"druid", {"ability.class.moonfire", "ability.base.entangling_roots", "ability.wow.typhoon",
                   "ability.class.starfall", "ability.wow.tranquility", "ability.wow.summon_treants",
                   "ability.druid.bear_form", "ability.druid.cat_form",
                   "ability.druid.wrath", "ability.druid.shred", "ability.druid.swipe",
                   "ability.druid.rejuvenation", "ability.druid.barkskin"},
         {"item.nonset.leather_int_head_t1", "item.nonset.leather_int_chest_t1", "item.nonset.staff2_t1"},
         {"main_hand:enchant.base.frostbrand"},
         {{"nature", 0.40f}}},
        {"shaman", {"ability.class.chain_lightning", "ability.class.lava_burst", "ability.wow.earthquake",
                    "ability.wow.bloodlust", "ability.wow.healing_rain", "ability.wow.summon_wolves",
                    "ability.shaman.totem_stoneskin", "ability.shaman.totem_windfury",
                    "ability.shaman.totem_searing", "ability.shaman.totem_healing_stream",
                    "ability.shaman.lightning_bolt", "ability.shaman.stormstrike",
                    "ability.shaman.flame_shock", "ability.class.frost_shock",
                    "ability.shaman.chain_heal"},
         {"item.nonset.mail_int_head_t1", "item.nonset.mail_int_chest_t1",
          "item.nonset.scepter1_t1", "item.nonset.shield_t1"},
         {"main_hand:enchant.base.fiery"},
         {{"frost", 0.22f}, {"fire", 0.22f}, {"nature", 0.25f}}},
        {"hunter", {"ability.hunter.aimed_shot", "ability.hunter.multi_shot", "ability.hunter.freezing_trap",
                    "ability.hunter.call_pet", "ability.hunter.bestial_wrath", "ability.hunter.disengage",
                    "ability.hunter.aspect_hawk", "ability.hunter.aspect_monkey",
                    "ability.hunter.aspect_cheetah", "ability.hunter.aspect_viper",
                    "ability.hunter.arcane_shot", "ability.hunter.serpent_sting",
                    "ability.hunter.kill_shot", "ability.hunter.steady_shot"},
         {"item.nonset.mail_agi_head_t1", "item.nonset.mail_agi_chest_t1", "item.nonset.bow_t1"},
         {"main_hand:enchant.base.frostbrand"},
         {{"nature", 0.28f}, {"frost", 0.20f}}}
    };
}

void SimWorld::setHeroClassKitDefs(std::vector<HeroClassKitDef> defs) {
    heroClassKitDefs_ = std::move(defs);
}

EntityHandle SimWorld::spawnHeroClass(int32_t owner, std::string_view classId, float x, float y) {
    std::string proto = "unit.hero." + std::string(classId);
    if (bakedDb_.findUnitIndex(proto) == UINT32_MAX) {
        proto = "unit.base.hero";
    }
    EntityHandle h = createUnit(owner, proto, x, y);
    if (!h.valid()) return kInvalidEntity;

    // Auto-equip the class starting kit (data-driven; DefaultHeroClassKits() when the map authors none).
    const HeroClassKitDef* kit = nullptr;
    for (const auto& d : heroClassKitDefs_) {
        if (d.classId == classId) { kit = &d; break; }
    }
    std::vector<HeroClassKitDef> defaultKits;
    if (!kit) {
        defaultKits = DefaultHeroClassKits();
        for (const auto& d : defaultKits) {
            if (d.classId == classId) { kit = &d; break; }
        }
    }
    if (kit) {
        if (!kit->abilities.empty()) {
            const entt::entity he = resolveEntity(h);
            if (auto* book = (he != entt::null) ? registry_.try_get<AbilityBookComp>(he) : nullptr) {
                book->slots.clear();
                for (const auto& abId : kit->abilities) {
                    if (bakedDb_.getAbilityById(ProtoId(abId))) book->slots.push_back({abId, 1, 0});
                }
            }
        }
        for (const auto& itemId : kit->items) equipItemDirect(h, itemId);
        for (const auto& ench : kit->enchants) {
            const std::size_t sep = ench.find(':');
            if (sep == std::string::npos) continue;
            const int32_t slot = ParseEquipSlotKey(std::string_view(ench).substr(0, sep));
            if (slot >= 0) enchantEquipSlot(h, slot, std::string_view(ench).substr(sep + 1));
        }
        for (const auto& [school, value] : kit->schoolResists) {
            const DamageSchool ds = ParseDamageSchoolKey(school);
            if (ds != DamageSchool::Physical) setUnitSchoolResist(h, ds, value);
        }
    }
    giveItem(h, "item.base.potion_hp");
    giveItem(h, "item.base.potion_mp");
    playSpellVfx("level_up", x, y, static_cast<int32_t>(DamageSchool::Arcane), 2.8f);
    return h;
}

std::string SimWorld::getHeroClass(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return {};
    return HeroClassKey(registry_.get<UnitIdentityComp>(e).heroClass);
}

std::string SimWorld::getUnitResourceType(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return "mana";
    return ResourceTypeKey(registry_.get<StatsComp>(e).resourceType);
}

int32_t SimWorld::getUnitComboPoints(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    return registry_.get<StatsComp>(e).comboPoints;
}

int32_t SimWorld::getUnitSoulShards(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0;
    return registry_.get<StatsComp>(e).soulShards;
}

void SimWorld::addUnitSoulShards(EntityHandle h, int32_t delta) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& st = registry_.get<StatsComp>(e);
    st.soulShards = std::clamp(st.soulShards + delta, 0, st.maxSoulShards);
}

void SimWorld::addUnitResource(EntityHandle h, float delta) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto& st = registry_.get<StatsComp>(e);
    st.mana = std::clamp(st.mana + delta, 0.0f, static_cast<float>(st.maxMana.value()));
}

int32_t SimWorld::getGold(int32_t player) const {
    return (player >= 0 && player < 8) ? playerGold_[static_cast<std::size_t>(player)] : 0;
}

void SimWorld::addGold(int32_t player, int32_t delta) {
    if (player >= 0 && player < 8) {
        auto& g = playerGold_[static_cast<std::size_t>(player)];
        g = std::max(0, g + delta);
    }
}

int32_t SimWorld::getLumber(int32_t player) const {
    return (player >= 0 && player < 8) ? playerLumber_[static_cast<std::size_t>(player)] : 0;
}

void SimWorld::addLumber(int32_t player, int32_t delta) {
    if (player >= 0 && player < 8) {
        auto& l = playerLumber_[static_cast<std::size_t>(player)];
        l = std::max(0, l + delta);
    }
}

int32_t SimWorld::getKeystoneLevel(int32_t player) const noexcept {
    if (player < 0 || player >= 8) return 0;
    return std::clamp(playerKeystoneLevel_[static_cast<std::size_t>(player)], 0, kMaxKeystoneLevel);
}

void SimWorld::setKeystoneLevel(int32_t player, int32_t level) noexcept {
    if (player < 0 || player >= 8) return;
    playerKeystoneLevel_[static_cast<std::size_t>(player)] =
        (level <= 0) ? 0 : std::clamp(level, kMinKeystoneLevel, kMaxKeystoneLevel);
}

bool SimWorld::buyFromShop(EntityHandle buyer, EntityHandle shopNpc, std::string_view itemId) {
    entt::entity be = resolveEntity(buyer);
    entt::entity se = resolveEntity(shopNpc);
    if (be == entt::null || se == entt::null || !registry_.all_of<ShopComp>(se)) return false;
    if (!registry_.all_of<InventoryComp>(be)) return false;

    const auto& shop = registry_.get<ShopComp>(se);
    Vec2 bPos = registry_.get<TransformComp>(be).pos;
    Vec2 sPos = registry_.get<TransformComp>(se).pos;
    if (Vec2::distance(bPos, sPos) > shop.interactRange) {
        showFloatingText("距离商店太远!", bPos.x, bPos.y);
        return false;
    }

    auto& mutShop = registry_.get<ShopComp>(se);
    ShopStockEntry* entry = nullptr;
    for (auto& st : mutShop.stock) {
        if (st.itemId == itemId) { entry = &st; break; }
    }
    if (!entry || entry->stock <= 0) {
        showFloatingText("商品已售罄，补货中!", sPos.x, sPos.y);
        return false;
    }

    const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
    if (!ip) return false;

    int32_t owner = registry_.get<UnitIdentityComp>(be).owner;
    if (owner < 0 || owner >= 8) return false;
    // v37: Reputation requirements & standing-based discount for shop purchases.
    if (!meetsReputationRequirement(owner, ip->reqFaction, ip->reqStandingMin)) {
        const auto* rf = bakedDb_.getFactionById(ProtoId(ip->reqFaction));
        const std::string rname = rf ? bakedDb_.stringTable().lookup(rf->nameKey) : ip->reqFaction;
        const auto rst = static_cast<ob::ReputationStanding>(
            std::clamp(ip->reqStandingMin, 0, ob::ReputationStandingCount - 1));
        showFloatingText("需要 " + rname + " " + ob::ReputationStandingNameZh(rst) + " 声望", bPos.x, bPos.y);
        return false;
    }
    // v38: 商店专属购买门槛（shop_req_*，不影响装备）。
    std::string shopReqFac;
    int32_t shopReqMin = 0;
    effectiveShopRequirement(shopNpc, *ip, shopReqFac, shopReqMin);
    if (!meetsReputationRequirement(owner, shopReqFac, shopReqMin)) {
        const auto* rf = bakedDb_.getFactionById(ProtoId(shopReqFac));
        const std::string rname = rf ? bakedDb_.stringTable().lookup(rf->nameKey) : shopReqFac;
        const auto rst = static_cast<ob::ReputationStanding>(
            std::clamp(shopReqMin, 0, ob::ReputationStandingCount - 1));
        showFloatingText("需要 " + rname + " " + ob::ReputationStandingNameZh(rst) + " 声望才能购买", bPos.x, bPos.y);
        return false;
    }
    const std::string discountFaction = !shopReqFac.empty() ? shopReqFac : (!ip->shopReqFaction.empty() ? ip->shopReqFaction : ip->reqFaction);
    int32_t priceGold = ip->goldCost;
    if (!discountFaction.empty() && priceGold > 0) {
        const float mul = ob::ReputationPriceMultiplier(ob::ReputationStandingFromValue(getReputation(owner, discountFaction)));
        priceGold = std::max(1, static_cast<int32_t>(std::ceil(static_cast<double>(priceGold) * static_cast<double>(mul))));
    }
    if (playerGold_[static_cast<std::size_t>(owner)] < priceGold ||
        playerLumber_[static_cast<std::size_t>(owner)] < ip->lumberCost) {
        showFloatingText("金币或木材不足!", bPos.x, bPos.y);
        return false;
    }

    playerGold_[static_cast<std::size_t>(owner)] -= priceGold;
    playerLumber_[static_cast<std::size_t>(owner)] -= ip->lumberCost;
    --entry->stock;
    if (entry->restockTimerTicks <= 0) entry->restockTimerTicks = entry->restockIntervalTicks;

    if (!giveItem(buyer, ip->idStr)) {
        spawnGroundItem(ip->idStr, bPos.x + 0.8f, bPos.y);
    }
    showFloatingText("购买: " + bakedDb_.stringTable().lookup(ip->nameKey), bPos.x, bPos.y);
    playSpellVfx("craft", bPos.x, bPos.y, static_cast<int32_t>(DamageSchool::Arcane), 1.8f);
    EventContext buyCtx;
    buyCtx.eventName = "OnItemBought";
    buyCtx.triggeringUnit = buyer;
    buyCtx.targetUnit = shopNpc;
    buyCtx.eventText = ip->idStr;
    deferredEvents_.push_back({"OnItemBought", "", buyCtx});
    return true;
}

bool SimWorld::sellToShop(EntityHandle seller, EntityHandle shopNpc, int32_t invSlot) {
    entt::entity be = resolveEntity(seller);
    entt::entity se = resolveEntity(shopNpc);
    if (be == entt::null || se == entt::null || !registry_.all_of<ShopComp>(se)) return false;
    if (!registry_.all_of<InventoryComp>(be)) return false;
    auto& inv = registry_.get<InventoryComp>(be);
    if (invSlot < 0 || invSlot >= static_cast<int32_t>(inv.slots.size())) return false;

    const auto& shop = registry_.get<ShopComp>(se);
    Vec2 bPos = registry_.get<TransformComp>(be).pos;
    Vec2 sPos = registry_.get<TransformComp>(se).pos;
    if (Vec2::distance(bPos, sPos) > shop.interactRange) {
        showFloatingText("请靠近商店出售!", bPos.x, bPos.y);
        return false;
    }

    auto& slot = inv.slots[static_cast<std::size_t>(invSlot)];
    if (!slot.has_value()) return false;

    const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
    const int32_t stackCnt = std::max(1, slot->stackCount);
    int32_t refundGold = (ip ? std::max(1, ip->goldCost / 2) : 25) * stackCnt;
    applyItemModifiers(be, *slot, false);
    slot.reset();

    int32_t owner = registry_.get<UnitIdentityComp>(be).owner;
    if (owner >= 0 && owner < 8) playerGold_[static_cast<std::size_t>(owner)] += refundGold;
    showFloatingText(std::format("出售 +{} 金币", refundGold), bPos.x, bPos.y);
    EventContext sellCtx;
    sellCtx.eventName = "OnItemSold";
    sellCtx.triggeringUnit = seller;
    sellCtx.targetUnit = shopNpc;
    sellCtx.eventText = ip ? ip->idStr : "";
    deferredEvents_.push_back({"OnItemSold", "", sellCtx});
    return true;
}

int32_t SimWorld::currentLootContextLevel() const {
    int32_t lv = 0;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.isHero || id.dead) continue;
        lv = std::max(lv, getHeroLevel(h));
    }
    for (const auto& dh : deadHeroes_) lv = std::max(lv, dh.level);
    return std::max(1, lv);
}

int32_t SimWorld::rollInlineDropsForContext(const std::vector<InlineDropEntry>& drops, float x, float y,
                                             int32_t heroLevel, bool inDungeon) {
    const int32_t lv = heroLevel > 0 ? heroLevel : currentLootContextLevel();
    const LootTierBand band = inDungeon ? DungeonLootTierBandForLevel(lv) : WildLootTierBand();
    int32_t dropped = 0;
    for (const auto& entry : drops) {
        if (entry.itemId.empty() || entry.chance <= 0.0f) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(entry.itemId));
        // 装备受阶位约束；消耗品/任务物品不受限。
        if (ip && ip->itemKind == "equipment") {
            const int32_t tier = ItemTierIndexFromItemLevel(ip->itemLevel);
            if (tier < band.minTier || tier > band.maxTier) continue;
        }
        const bool guaranteed = entry.chance >= 0.999f;
        if (!guaranteed) {
            const float effChance = std::clamp(entry.chance, 0.0f, 1.0f);
            if (rng_.nextFloat01() >= effChance) continue;
        }
        float ox = rng_.nextRange(-0.9f, 0.9f);
        float oy = rng_.nextRange(-0.9f, 0.9f);
        spawnGroundItem(entry.itemId, x + ox, y + oy, true);
        if (ip && static_cast<int>(ip->rarity) >= static_cast<int>(ItemRarity::Rare)) {
            showFloatingText(std::format("掉落 [{}] {}!",
                                         ItemRarityNameZh(ip->rarity),
                                         bakedDb_.stringTable().lookup(ip->nameKey)),
                             x + ox, y + oy);
        }
        ++dropped;
    }
    return dropped;
}

int32_t SimWorld::rollInlineDrops(const std::vector<InlineDropEntry>& drops, float x, float y) {
    return rollInlineDropsForContext(drops, x, y, 0, dungeonState_.active);
}

int32_t SimWorld::rollLootTable(std::string_view lootTableId, float x, float y) {
    return rollLootTableForContext(lootTableId, x, y, 0, dungeonState_.active);
}

int32_t SimWorld::rollLootTableForContext(std::string_view lootTableId, float x, float y,
                                          int32_t heroLevel, bool inDungeon, bool ensureOneDrop, float chanceMult) {
    const int32_t lv = heroLevel > 0 ? heroLevel : currentLootContextLevel();
    const bool isMythicPlusTable = inDungeon && dungeonState_.active
        && dungeonState_.difficulty == DungeonDifficulty::MythicPlus
        && lootTableId == "loot.dungeon.mythic";
    const int32_t ksLv = std::max(1, dungeonState_.level);
    const float ksBonusMult = isMythicPlusTable ? (1.0f + 0.06f * static_cast<float>(ksLv - 1)) : 1.0f;
    const float mult = std::max(0.0f, chanceMult) * ksBonusMult;
    const LootTierBand band = isMythicPlusTable
        ? MythicPlusLootTierBand(ksLv)
        : (inDungeon ? DungeonLootTierBandForLevel(lv) : WildLootTierBand());

    const auto* lt = bakedDb_.getLootTableById(ProtoId(lootTableId));
    if (!lt || lt->entries.empty()) return 0;

    struct RollEntry {
        std::string itemId;
        float chance = 0.0f;
        bool guaranteed = false;
    };
    const auto* usedTable = lt;
    std::vector<RollEntry> entries;
    auto collect = [&](const BakedLootTableProto* table, std::vector<RollEntry>& out,
                       int32_t& totalEquipment, int32_t& eligibleEquipment) {
        out.clear();
        totalEquipment = 0;
        eligibleEquipment = 0;
        if (!table) return;
        for (const auto& entry : table->entries) {
            if (entry.chance <= 0.0f) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(entry.itemId));
            if (ip && ip->itemKind == "equipment") {
                ++totalEquipment;
                const int32_t tier = ItemTierIndexFromItemLevel(ip->itemLevel);
                if (tier < band.minTier || tier > band.maxTier) continue;
                ++eligibleEquipment;
            }
            const bool guaranteed = entry.chance >= 0.999f;
            out.push_back({entry.itemId, guaranteed ? 1.0f : std::min(1.0f, entry.chance * mult), guaranteed});
        }
    };
    int32_t totalEq = 0, eligibleEq = 0;
    collect(lt, entries, totalEq, eligibleEq);
    if (totalEq > 0 && eligibleEq == 0) {
        // 表内装备全部超出当前等级档位（如野外/低阶副本误用高阶表）：回落到当前档位的标准掉落表。
        const char* fallbackId = (!inDungeon || lv < kDungeonHeroicUnlockLevel) ? "loot.dungeon.normal"
                                : (lv < kDungeonMythicUnlockLevel) ? "loot.dungeon.heroic"
                                                                   : "loot.dungeon.mythic";
        const auto* fb = bakedDb_.getLootTableById(ProtoId(fallbackId));
        if (fb && fb != lt) {
            usedTable = fb;
            collect(fb, entries, totalEq, eligibleEq);
        } else {
            entries.clear();
        }
    }
    if (entries.empty()) return 0;

    int32_t dropped = 0;
    auto spawnEntry = [&](const std::string& itemId) {
        float ox = rng_.nextRange(-0.9f, 0.9f);
        float oy = rng_.nextRange(-0.9f, 0.9f);
        spawnGroundItem(itemId, x + ox, y + oy, true);
        if (const auto* ip = bakedDb_.getItemById(ProtoId(itemId))) {
            if (static_cast<int>(ip->rarity) >= static_cast<int>(ItemRarity::Rare)) {
                showFloatingText(std::format("掉落 [{}] {}!",
                                             ItemRarityNameZh(ip->rarity),
                                             bakedDb_.stringTable().lookup(ip->nameKey)),
                                 x + ox, y + oy);
            }
        }
        ++dropped;
    };

    // Guaranteed entries (chance >= 0.999) always drop exactly once per table roll, no RNG consumed.
    std::vector<RollEntry> weighted;
    float totalWeight = 0.0f;
    for (const auto& entry : entries) {
        if (entry.guaranteed) spawnEntry(entry.itemId);
        else if (entry.chance > 0.0f) {
            weighted.push_back(entry);
            totalWeight += entry.chance;
        }
    }
    if (totalWeight <= 0.0f) return dropped;

    // Each roll drops at most one entry, chosen weighted by effective chance (declared chance x level decay).
    const float dropChance = totalWeight >= 0.999f ? 1.0f : totalWeight;
    for (int32_t roll = 0; roll < usedTable->dropRolls; ++roll) {
        if (rng_.nextFloat01() >= dropChance) continue;
        float pick = rng_.nextFloat01() * totalWeight;
        const RollEntry* picked = nullptr;
        for (const auto& entry : weighted) {
            picked = &entry;
            pick -= entry.chance;
            if (pick < 0.0f) break;
        }
        if (picked) spawnEntry(picked->itemId);
    }
    // 首领保底：至少产出一件当前阶位可掉落的条目（避免概率全空导致击杀首领毫无收获）。
    if (dropped == 0 && ensureOneDrop && !weighted.empty()) {
        float pick = rng_.nextFloat01() * totalWeight;
        const RollEntry* picked = nullptr;
        for (const auto& entry : weighted) {
            picked = &entry;
            pick -= entry.chance;
            if (pick < 0.0f) break;
        }
        if (picked) spawnEntry(picked->itemId);
    }
    return dropped;
}

// P0-1: re-apply a dead hero's captured character build onto the freshly spawned revive entity.
// Without this, every altar revival silently wiped gear / bag / talents / spellbook upgrades / glyphs.
void SimWorld::restoreHeroBuild(EntityHandle h, const DeadHeroRecord& rec) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<StatsComp, HeroProgressComp, EquipmentComp, InventoryComp,
                                             AbilityBookComp, TalentTreeComp, GlyphComp>(e)) return;
    if (rec.progress && rec.progress->statTrackId != 0) {
        registry_.get<HeroProgressComp>(e).statTrackId = rec.progress->statTrackId;
    }

    // Spellbook: exact slot order + ability levels (skill-point upgrades survive death).
    if (rec.abilityBook) {
        registry_.get<AbilityBookComp>(e) = *rec.abilityBook;
        auto& book = registry_.get<AbilityBookComp>(e);
        for (auto& sl : book.slots) sl.cooldownTicks = 0; // cooldowns were frozen while dead
        book.queuedSpell = SpellQueueEntry{};
    }

    // Talent tree: restore ranks + modifier source ids, then re-apply each rank's stat modifiers.
    if (rec.talents) {
        auto& tree = registry_.get<TalentTreeComp>(e);
        tree = *rec.talents;
        tree.invalidateCache();
        for (const auto& [tid, rank] : tree.ranks) {
            if (rank <= 0) continue;
            if (const auto* tp = bakedDb_.getTalentById(ProtoId(tid))) applyTalentRankStats(e, *tp, rank);
        }
    }

    // Equipment & bag: strip the starter kit (reverses its stat modifiers), install the saved build,
    // then re-apply item / enchant / set / rune modifiers onto the fresh entity.
    if (rec.equipment) {
        for (int32_t i = 0; i < static_cast<int32_t>(EquipmentComp::kSlotCount); ++i) unequipSlot(h, i);
        auto& eq = registry_.get<EquipmentComp>(e);
        eq = *rec.equipment;
        if (rec.inventory) registry_.get<InventoryComp>(e) = *rec.inventory;
        for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
            auto& sl = eq.slots[i];
            if (!sl.has_value()) continue;
            applyItemModifiers(e, sl->item, true);
            if (!sl->enchantId.empty() && sl->enchantModSourceId != 0) {
                applyEnchantModifiers(e, sl->enchantModSourceId, sl->enchantId, true);
            }
        }
        recomputeWeaponAndSetBonuses(e);
        for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
            if (eq.slots[i].has_value()) applyRunesForEquippedSlot(e, i);
        }
    } else if (rec.inventory) {
        registry_.get<InventoryComp>(e) = *rec.inventory;
    }

    // Glyphs: restore known list + inscribed slots; reapplyAllGlyphs rebuilds stat modifiers and
    // re-grants unlock abilities (already present in the restored spellbook -> no duplicates).
    if (rec.glyphs) {
        registry_.get<GlyphComp>(e) = *rec.glyphs;
        reapplyAllGlyphs(e);
    }

    // Weapon skill proficiency (v39): gear restored directly above does not run equipItemDirect(),
    // so restore the exact learned/bonus weapon skill snapshot.
    if (rec.weaponSkills) {
        if (auto* ws = registry_.try_get<WeaponSkillComp>(e)) *ws = *rec.weaponSkills;
        recomputeWeaponSkillBonuses(e);
    }

    // Progress: exact level / exp / unspent points after the level replay in reviveDeadHero().
    if (rec.progress) {
        registry_.get<HeroProgressComp>(e) = *rec.progress;
        registry_.get<UnitIdentityComp>(e).unitLevel = rec.progress->level;
    }

    recomputeDerivedAttributes(e);
    auto& st = registry_.get<StatsComp>(e);
    st.hp = static_cast<float>(st.maxHp.value());
    st.mana = (st.resourceType == ResourceType::Rage) ? 25.0f : static_cast<float>(st.maxMana.value());
}

EntityHandle SimWorld::reviveDeadHero(int32_t player, int32_t index, bool payBuyout) {
    int32_t seen = 0;
    for (auto it = deadHeroes_.begin(); it != deadHeroes_.end(); ++it) {
        if (it->owner != player) continue;
        if (seen++ != index) continue;
        if (payBuyout) {
            if (player < 0 || player >= 8 || playerGold_[static_cast<std::size_t>(player)] < it->buyoutGoldCost) {
                return kInvalidEntity;
            }
            playerGold_[static_cast<std::size_t>(player)] -= it->buyoutGoldCost;
        }
        DeadHeroRecord rec = *it;
        deadHeroes_.erase(it);
        Vec2 revivePos = dungeonState_.active
            ? dungeonState_.startSpawnPos
            : (rec.hasSpawnPos ? rec.spawnPos : Vec2{terrain_.worldWidth() * 0.5f, terrain_.worldHeight() * 0.5f});
        if (terrain_.worldWidth() > 0.0f) {
            revivePos = terrain_.findNearestWalkable(revivePos, 8, nullptr);
        }
        // Companion heroes revive beside their living main hero rather than far-away home spawn points.
        if (rec.isCompanion && !dungeonState_.active) {
            EntityHandle mainAlive = kInvalidEntity;
            for (EntityHandle hh : liveHandlesSnapshot()) {
                entt::entity he = resolveEntity(hh);
                if (he == entt::null) continue;
                const auto& hid = registry_.get<UnitIdentityComp>(he);
                if (!hid.dead && hid.isHero && hid.owner == rec.owner && !hid.isCompanion) {
                    mainAlive = hh;
                    break;
                }
            }
            if (mainAlive.valid()) {
                const Vec2 mainPos = registry_.get<TransformComp>(resolveEntity(mainAlive)).pos;
                revivePos = terrain_.findNearestWalkable(mainPos + Vec2{-2.2f, 1.6f}, 6, nullptr);
            }
        }
        EntityHandle revived = (rec.heroClass != HeroClass::None)
                               ? spawnHeroClass(rec.owner, HeroClassKey(rec.heroClass), revivePos.x, revivePos.y)
                               : createUnit(rec.owner, rec.protoId, revivePos.x, revivePos.y);
        if (revived.valid()) {
            // Restore the level & party role the hero had when it died; otherwise revival resets to Lv.1 main hero.
            if (auto re = resolveEntity(revived); re != entt::null) {
                auto& rid = registry_.get<UnitIdentityComp>(re);
                rid.isCompanion = rec.isCompanion;
                rid.companionStance = rec.companionStance;
                int32_t targetLv = std::clamp(rec.level, 1, rules_.heroMaxLevel);
                while (getHeroLevel(revived) < targetLv) {
                    const auto& hpComp = registry_.get<HeroProgressComp>(re);
                    addHeroExpRaw(revived, std::max(1, hpComp.expToNext - hpComp.exp), rules_.heroMaxLevel);
                }
            }
            // P0-1: restore the full character build captured at death (gear / bag / spellbook /
            // talents / glyphs / progress). No-op for legacy records without a snapshot.
            restoreHeroBuild(revived, rec);
            showFloatingText(rec.isCompanion ? "辅助英雄复活!" : "祭坛复活!", revivePos.x, revivePos.y);
            playSpellVfx("holy_light", revivePos.x, revivePos.y, static_cast<int32_t>(DamageSchool::Arcane), 3.0f);
            if (!rec.isCompanion) {
                // Main hero revived at base/altar: rally surviving companion heroes that were left behind
                // far away (> 22m or separated by terrain/river) back to formation beside the main hero.
                int32_t compSlot = 0;
                for (EntityHandle hh : liveHandlesSnapshot()) {
                    entt::entity he = resolveEntity(hh);
                    if (he == entt::null || hh == revived) continue;
                    const auto& hid = registry_.get<UnitIdentityComp>(he);
                    if (hid.dead || !hid.isHero || hid.owner != rec.owner || !hid.isCompanion) continue;
                    const Vec2 curPos = registry_.get<TransformComp>(he).pos;
                    const float dMain = Vec2::distance(curPos, revivePos);
                    if (dMain > 22.0f || !hasCombatLineOfSight(curPos, revivePos, hid.movementType)) {
                        const float angle = static_cast<float>(compSlot) * 1.57f + 0.78f;
                        const Vec2 targetPt = revivePos + Vec2{std::cos(angle), std::sin(angle)} * 3.2f;
                        const Vec2 dest = terrain_.findNearestWalkable(targetPt, 6, nullptr);
                        auto& rtf = registry_.get<TransformComp>(he);
                        playSpellVfx("blink", rtf.pos.x, rtf.pos.y, static_cast<int32_t>(DamageSchool::Arcane), 2.0f);
                        rtf.pos = dest;
                        auto& ord = registry_.get<OrderComp>(he);
                        ord.kind = OrderKind::Idle;
                        ord.path.clear();
                        ord.pathIndex = 0;
                        ord.targetUnit = kInvalidEntity;
                        registry_.get<CombatComp>(he).currentTarget = kInvalidEntity;
                        if (ord.holdPosition) ord.holdPosition = false;
                        playSpellVfx("blink", dest.x, dest.y, static_cast<int32_t>(DamageSchool::Arcane), 2.2f);
                        showFloatingText("归队至主英雄身边", dest.x, dest.y);
                    }
                    ++compSlot;
                }
            }
        }
        return revived;
    }
    return kInvalidEntity;
}

void SimWorld::updateShopsAndRevivals() {
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<ShopComp>(e)) continue;
        auto& shop = registry_.get<ShopComp>(e);
        for (auto& st : shop.stock) {
            if (st.stock < st.maxStock) {
                if (st.restockTimerTicks > 0) --st.restockTimerTicks;
                if (st.restockTimerTicks <= 0) {
                    ++st.stock;
                    st.restockTimerTicks = (st.stock < st.maxStock) ? st.restockIntervalTicks : 0;
                }
            }
        }
    }

    for (std::size_t i = 0; i < deadHeroes_.size();) {
        if (deadHeroes_[i].reviveRemainingTicks > 0) --deadHeroes_[i].reviveRemainingTicks;
        if (deadHeroes_[i].reviveRemainingTicks <= 0) {
            int32_t owner = deadHeroes_[i].owner;
            int32_t idxForOwner = 0;
            for (std::size_t j = 0; j < i; ++j) if (deadHeroes_[j].owner == owner) ++idxForOwner;
            reviveDeadHero(owner, idxForOwner, false);
        } else {
            ++i;
        }
    }
}

std::optional<ShopView> SimWorld::inspectShop(EntityHandle shopNpc, int32_t player) const {
    entt::entity e = resolveEntity(shopNpc);
    if (e == entt::null || !registry_.all_of<ShopComp>(e)) return std::nullopt;
    const auto& shop = registry_.get<ShopComp>(e);
    const auto& id = registry_.get<UnitIdentityComp>(e);
    const auto* proto = bakedDb_.getUnit(id.protoIndex);

    ShopView sv;
    sv.shopHandle = shopNpc;
    sv.displayName = proto ? bakedDb_.stringTable().lookup(proto->nameKey) : "商店";
    sv.pos = registry_.get<TransformComp>(e).pos;
    sv.interactRange = shop.interactRange;
    for (const auto& st : shop.stock) {
        if (const auto* ip = bakedDb_.getItemById(ProtoId(st.itemId))) {
            ShopItemView iv;
            iv.itemId = ip->idStr;
            iv.displayName = bakedDb_.stringTable().lookup(ip->nameKey);
            iv.rarity = ip->rarity;
            iv.itemLevel = ip->itemLevel;
            iv.reqHeroLevel = ip->effectiveReqHeroLevel();
            iv.goldCost = ip->goldCost;
            iv.lumberCost = ip->lumberCost;
            iv.stock = st.stock;
            iv.maxStock = st.maxStock;
            iv.restockSec = static_cast<float>(st.restockTimerTicks) * kFixedDt;
            // v38: 购买声望门槛（shop_req_* 优先，其次 req_*）与折后价。
            std::string reqFaction;
            int32_t reqStanding = 0;
            effectiveShopRequirement(shopNpc, *ip, reqFaction, reqStanding);
            iv.reqFaction = reqFaction;
            iv.reqStandingMin = reqStanding;
            if (!reqFaction.empty()) {
                const auto* fp = bakedDb_.getFactionById(ProtoId(reqFaction));
                iv.reqFactionName = fp ? bakedDb_.stringTable().lookup(fp->nameKey) : reqFaction;
            }
            iv.eligibleReputation = meetsReputationRequirement(player, reqFaction, reqStanding);
            iv.effectiveGoldCost = ip->goldCost;
            if (!reqFaction.empty() && ip->goldCost > 0) {
                const float mul = ob::ReputationPriceMultiplier(ob::ReputationStandingFromValue(getReputation(player, reqFaction)));
                iv.effectiveGoldCost = std::max(1, static_cast<int32_t>(std::ceil(static_cast<double>(ip->goldCost) * static_cast<double>(mul))));
            }
            sv.items.push_back(std::move(iv));
        }
    }
    return sv;
}

std::vector<EntityHandle> SimWorld::allShopNpcs() const {
    std::vector<EntityHandle> out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e != entt::null && registry_.all_of<ShopComp>(e)) out.push_back(h);
    }
    return out;
}

bool SimWorld::approachMerchant(EntityHandle hero, Vec2 merchantPos, float interactRange) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, TransformComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || id.isStructure) return false;
    const Vec2 cur = registry_.get<TransformComp>(e).pos;
    const float range = std::max(2.0f, interactRange);
    const float d = Vec2::distance(cur, merchantPos);
    if (d <= range * 0.9f) return true;
    Vec2 dir = (merchantPos - cur) / std::max(d, 1e-4f);
    const float stopDist = std::clamp(range * 0.65f, 1.5f, std::max(1.5f, range - 1.5f));
    Vec2 goal = merchantPos - dir * std::min(d * 0.75f, stopDist);
    goal = clampToPlayable(goal);
    goal = terrain_.findNearestWalkable(goal, 8, nullptr, id.movementType);
    orderMoveTo(hero, goal.x, goal.y);
    // 记住本次“前往商人”请求（约 90 秒）：到达后压制英雄 AutoAI 的自动狩猎/下本，避免刚走到商店就被拉走；
    // 定时器自然过期后 AI 恢复，不需要玩家手动离开商店范围。
    merchantVisitGuards_.erase(
        std::remove_if(merchantVisitGuards_.begin(), merchantVisitGuards_.end(),
                       [&](const MerchantVisitGuard& g) { return g.hero == hero; }),
        merchantVisitGuards_.end());
    merchantVisitGuards_.push_back({hero, merchantPos, range, tick_ + 2700});
    return true;
}

bool SimWorld::heroInMerchantGrace(EntityHandle h) {
    auto it = std::find_if(merchantVisitGuards_.begin(), merchantVisitGuards_.end(),
                           [&](const MerchantVisitGuard& g) { return g.hero == h; });
    if (it == merchantVisitGuards_.end()) return false;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, TransformComp>(e) ||
        registry_.get<UnitIdentityComp>(e).dead) {
        merchantVisitGuards_.erase(it);
        return false;
    }
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const float reach = it->range + 4.0f;
    if (Vec2::distanceSq(pos, it->merchantPos) <= reach * reach && tick_ <= it->expireTick) {
        return true; // 已到达并在商店停留窗口期内
    }
    if (tick_ <= it->expireTick) return true; // 还在路上
    merchantVisitGuards_.erase(it);
    return false;
}

void SimWorld::executeCommand(const SimCommand& cmd) {
    switch (cmd.kind) {
        case SimCommandKind::MoveUnits:
            for (EntityHandle h : cmd.units) orderMoveTo(h, cmd.targetPos.x, cmd.targetPos.y);
            break;
        case SimCommandKind::AttackMoveUnits:
            for (EntityHandle h : cmd.units) orderAttackMoveTo(h, cmd.targetPos.x, cmd.targetPos.y);
            break;
        case SimCommandKind::AttackTarget:
            if (cmd.units.size() >= 2) {
                EntityHandle tgt = cmd.units[0];
                for (std::size_t i = 1; i < cmd.units.size(); ++i) {
                    orderAttackUnit(cmd.units[i], tgt);
                }
            }
            break;
        case SimCommandKind::AttackInteractable:
            if (!cmd.protoOrAbilityId.empty()) {
                for (EntityHandle h : cmd.units) {
                    orderAttackInteractable(h, cmd.protoOrAbilityId);
                }
            }
            break;
        case SimCommandKind::CastAbilityPoint:
            if (!cmd.units.empty()) {
                // level defaults to the DirectSteer facing sentinel; treat it as ability rank 1.
                const int32_t abilityLevel = (cmd.level == INT32_MIN) ? 1 : std::max(1, cmd.level);
                castAbilityAtPoint(cmd.units.front(), cmd.protoOrAbilityId, cmd.targetPos.x, cmd.targetPos.y, abilityLevel);
            }
            break;
        case SimCommandKind::CastAbilitySlot:
            if (!cmd.units.empty()) {
                const EntityHandle explicitTgt = (cmd.units.size() >= 2) ? cmd.units[1] : kInvalidEntity;
                castAbilitySlotOnTarget(cmd.units[0], cmd.slotIndex, explicitTgt, cmd.targetPos.x, cmd.targetPos.y);
            }
            break;
        case SimCommandKind::UpgradeAbility:
            if (!cmd.units.empty()) upgradeAbility(cmd.units.front(), cmd.protoOrAbilityId);
            break;
        case SimCommandKind::UseItemSlot:
            if (!cmd.units.empty()) {
                if (cmd.level >= 0) punchEquipmentSocket(cmd.units.front(), cmd.slotIndex, cmd.level);
                else useItemSlot(cmd.units.front(), cmd.slotIndex);
            }
            break;
        case SimCommandKind::DropItemSlot:
            if (!cmd.units.empty()) dropItemSlot(cmd.units.front(), cmd.slotIndex);
            break;
        case SimCommandKind::EquipFromInv:
            if (!cmd.units.empty()) equipFromInventory(cmd.units.front(), cmd.slotIndex);
            break;
        case SimCommandKind::UnequipSlot:
            if (!cmd.units.empty()) unequipSlot(cmd.units.front(), cmd.slotIndex);
            break;
        case SimCommandKind::EnchantSlot:
            if (!cmd.units.empty()) {
                enchantViaNpc(cmd.units[0], cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity,
                              cmd.slotIndex, cmd.protoOrAbilityId);
            }
            break;
        case SimCommandKind::SalvageItem:
            if (!cmd.units.empty()) {
                const EntityHandle npcH = cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity;
                if (cmd.slotIndex >= 0) salvageInventoryItem(cmd.units[0], npcH, cmd.slotIndex);
                else salvageInventoryByRarity(cmd.units[0], npcH, cmd.level);
            }
            break;
        case SimCommandKind::SocketGemAtNpc:
            if (!cmd.units.empty()) {
                socketGemViaNpc(cmd.units[0], cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity,
                                cmd.slotIndex, cmd.protoOrAbilityId);
            }
            break;
        case SimCommandKind::ReforgeItemAffixes:
            if (!cmd.units.empty()) {
                reforgeItemAffixes(cmd.units[0], cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity,
                                   cmd.slotIndex);
            }
            break;
        case SimCommandKind::LearnTalent:
            if (!cmd.units.empty()) learnTalent(cmd.units.front(), cmd.protoOrAbilityId);
            break;
        case SimCommandKind::ResetTalents:
            if (!cmd.units.empty()) resetTalents(cmd.units.front());
            break;
        case SimCommandKind::UpgradeInventory:
            if (!cmd.units.empty()) upgradeInventory(cmd.units.front(), true);
            break;
        case SimCommandKind::SortInventory:
            if (!cmd.units.empty()) sortInventory(cmd.units.front());
            break;
        case SimCommandKind::SellJunk:
            if (!cmd.units.empty()) sellJunkItems(cmd.units.front(), cmd.slotIndex, cmd.level != 0);
            break;
        case SimCommandKind::StopUnits:
            for (EntityHandle h : cmd.units) orderStop(h);
            break;
        case SimCommandKind::DirectSteer: {
            float spdMult = (cmd.slotIndex > 0) ? (static_cast<float>(cmd.slotIndex) * 0.001f) : 1.0f;
            bool hasFace = (cmd.level != INT32_MIN);
            float faceRad = hasFace ? (static_cast<float>(cmd.level) * 0.0001f) : 0.0f;
            for (EntityHandle h : cmd.units) orderDirectSteer(h, cmd.targetPos, spdMult, hasFace, faceRad);
            break;
        }
        case SimCommandKind::JumpUnit:
            for (EntityHandle h : cmd.units) jumpUnit(h);
            break;
        case SimCommandKind::SetHeroAutoAI:
            setHeroAutoAI(cmd.player, cmd.slotIndex != 0);
            break;
        case SimCommandKind::SpawnHeroClass:
            spawnHeroClass(cmd.player, cmd.protoOrAbilityId, cmd.targetPos.x, cmd.targetPos.y);
            break;
        case SimCommandKind::BuyFromShop:
            if (cmd.units.size() >= 2) buyFromShop(cmd.units[0], cmd.units[1], cmd.protoOrAbilityId);
            break;
        case SimCommandKind::SellToShop:
            if (cmd.units.size() >= 2) sellToShop(cmd.units[0], cmd.units[1], cmd.slotIndex);
            break;
        case SimCommandKind::ReviveHero:
            reviveDeadHero(cmd.player, cmd.slotIndex, true);
            break;
        case SimCommandKind::OrderHarvest:
            if (!cmd.units.empty()) {
                EntityHandle mine = cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity;
                orderHarvest(cmd.units[0], mine, cmd.targetPos.x, cmd.targetPos.y);
            }
            break;
        case SimCommandKind::ConstructBuilding:
            if (!cmd.units.empty()) {
                constructBuilding(cmd.units[0], cmd.protoOrAbilityId, cmd.targetPos.x, cmd.targetPos.y);
            }
            break;
        case SimCommandKind::TrainUnit:
            if (!cmd.units.empty()) {
                trainUnit(cmd.units[0], cmd.protoOrAbilityId);
            }
            break;
        case SimCommandKind::ResearchUpgrade:
            researchUpgrade(cmd.player, cmd.protoOrAbilityId);
            break;
        case SimCommandKind::PlayerChat:
            submitPlayerChat(cmd.player, cmd.protoOrAbilityId);
            break;
        case SimCommandKind::ClickUiButton:
            triggerUiButton(cmd.player, cmd.protoOrAbilityId);
            break;
        case SimCommandKind::DialogueChoice:
            selectDialogueChoice(cmd.slotIndex);
            break;
        case SimCommandKind::DamageInteractable:
            damageInteractable(cmd.protoOrAbilityId, 120.0f, cmd.units.empty() ? kInvalidEntity : cmd.units.front());
            break;
        case SimCommandKind::EnterDungeon: {
            // 大秘境钥石闭环：发起者的大秘境钥石等级决定本次层数（不信任 UI 传来的层数）。
            keystoneOwner_ = (cmd.player >= 1 && cmd.player <= 5) ? cmd.player : 1;
            const int32_t diffIdx = static_cast<int32_t>(cmd.targetPos.x);
            int32_t enterLevel = cmd.level;
            if (diffIdx == static_cast<int32_t>(DungeonDifficulty::MythicPlus)) {
                enterLevel = std::clamp(playerKeystoneLevel_[static_cast<std::size_t>(keystoneOwner_)],
                                        kMinKeystoneLevel, kMaxKeystoneLevel);
            }
            enterRandomDungeon(cmd.slotIndex, enterLevel, diffIdx,
                               static_cast<uint32_t>(cmd.targetPos.y),
                               cmd.protoOrAbilityId.empty() ? 20261225ULL : std::strtoull(cmd.protoOrAbilityId.c_str(), nullptr, 10));
            break;
        }
        case SimCommandKind::LearnExtraAbility:
            if (!cmd.units.empty()) learnAdditionalAbility(cmd.units.front(), cmd.protoOrAbilityId);
            break;
        case SimCommandKind::SpawnUnit:
            createUnit(cmd.player, cmd.protoOrAbilityId, cmd.targetPos.x, cmd.targetPos.y);
            break;
        case SimCommandKind::ExitDungeon:
            exitDungeon();
            break;
        case SimCommandKind::ResetDungeon:
            resetCurrentDungeon();
            break;
        case SimCommandKind::PetCommand:
            petCommand(cmd);
            break;
        case SimCommandKind::UseHearthstone:
            useHearthstone(cmd.player);
            break;
        case SimCommandKind::UseFood:
            if (!cmd.units.empty()) useFood(cmd.units.front());
            break;
        case SimCommandKind::UseDrink:
            if (!cmd.units.empty()) useDrink(cmd.units.front());
            break;
        case SimCommandKind::PickupGroundItem: {
            // protoOrAbilityId carries the ground item id as decimal text.
            if (!cmd.units.empty()) {
                try {
                    pickupGroundItem(cmd.units.front(), std::stoull(cmd.protoOrAbilityId));
                } catch (...) {
                }
            }
            break;
        }
        case SimCommandKind::RepairEquipment:
            if (!cmd.units.empty()) repairEquipment(cmd.units.front());
            break;
        case SimCommandKind::RecruitCompanion: {
            CompanionStance st = static_cast<CompanionStance>(std::clamp(cmd.slotIndex, 0, 2));
            recruitCompanionHero(cmd.player, cmd.protoOrAbilityId, cmd.targetPos.x, cmd.targetPos.y, st);
            break;
        }
        case SimCommandKind::DismissCompanion:
            for (EntityHandle h : cmd.units) dismissCompanionHero(h);
            break;
        case SimCommandKind::SetCompanionStance: {
            CompanionStance st = static_cast<CompanionStance>(std::clamp(cmd.slotIndex, 0, 2));
            if (cmd.units.empty()) {
                for (EntityHandle h : getPartyHeroes(cmd.player)) {
                    if (isCompanionHero(h)) setCompanionStance(h, st);
                }
            } else {
                for (EntityHandle h : cmd.units) setCompanionStance(h, st);
            }
            break;
        }
        case SimCommandKind::SetMainHero:
            if (!cmd.units.empty()) setMainHero(cmd.player, cmd.units.front());
            break;
        case SimCommandKind::DistributeGearToCompanions: {
            EntityHandle src = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (src.valid()) {
                // slotIndex == 0 (default): protect main hero's own upgrades; slotIndex != 0: include all upgrades
                distributeUpgradesToCompanions(src, cmd.slotIndex == 0);
            }
            break;
        }
        case SimCommandKind::TransferItemToCompanion: {
            if (!cmd.units.empty()) {
                EntityHandle src = cmd.units[0];
                EntityHandle dst = cmd.units.size() >= 2 ? cmd.units[1] : kInvalidEntity;
                transferAndEquipToCompanion(src, cmd.slotIndex, dst, cmd.level == 1);
            }
            break;
        }
        // ---- v37: Mount / Glyph / Rune commands ----
        case SimCommandKind::ToggleMount: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) toggleMount(hero, cmd.protoOrAbilityId);
            break;
        }
        case SimCommandKind::InscribeGlyph: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) inscribeGlyph(hero, cmd.slotIndex, cmd.protoOrAbilityId);
            break;
        }
        case SimCommandKind::SocketRune: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) socketRune(hero, cmd.slotIndex, cmd.protoOrAbilityId);
            break;
        }
        case SimCommandKind::RemoveRune: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) removeRune(hero, cmd.slotIndex, cmd.level == INT32_MIN ? 0 : cmd.level);
            break;
        }
        case SimCommandKind::CancelBuff: {
            // Right-click own cancelable buff: cmd.units = exact unit, slotIndex = low 32 bits of instanceId.
            EntityHandle targetHero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (targetHero.valid()) {
                const uint64_t instId = static_cast<uint64_t>(static_cast<uint32_t>(cmd.slotIndex)) |
                                        (static_cast<uint64_t>(static_cast<uint32_t>(cmd.level == INT32_MIN ? 0 : cmd.level)) << 32);
                cancelBuffInstance(targetHero, instId, cmd.player);
            }
            break;
        }
        case SimCommandKind::StopCasting: {
            if (!cmd.units.empty()) {
                if (entt::entity se = resolveEntity(cmd.units.front()); se != entt::null) {
                    if (auto* ch = registry_.try_get<ChannelingComp>(se); ch && ch->active) {
                        ch->active = false;
                        const auto& stf = registry_.get<TransformComp>(se);
                        showFloatingText("已停止施法", stf.pos.x, stf.pos.y);
                    }
                }
            }
            break;
        }
        case SimCommandKind::ToggleAutoPickup: {
            setAutoPickup(cmd.player, cmd.slotIndex != 0);
            break;
        }
        case SimCommandKind::LootRoll: {
            if (!cmd.protoOrAbilityId.empty()) {
                try {
                    lootRoll(cmd.player, std::stoull(cmd.protoOrAbilityId), cmd.slotIndex);
                } catch (...) {
                }
            }
            break;
        }
        case SimCommandKind::SetCoopParty: {
            enableCoopParty(cmd.slotIndex);
            break;
        }
        case SimCommandKind::ApplyGearSet: {
            if (!cmd.units.empty()) {
                std::vector<std::string> itemsBySlot;
                const std::string& csv = cmd.protoOrAbilityId;
                std::size_t start = 0;
                while (start <= csv.size()) {
                    auto sep = csv.find(';', start);
                    if (sep == std::string::npos) {
                        itemsBySlot.push_back(csv.substr(start));
                        break;
                    }
                    itemsBySlot.push_back(csv.substr(start, sep - start));
                    start = sep + 1;
                }
                applyGearSet(cmd.units.front(), itemsBySlot);
            }
            break;
        }
        case SimCommandKind::ResetCombatStats: {
            resetCombatStatistics();
            break;
        }
        case SimCommandKind::LoadRpgHeroChunk: {
            // 分片在 stepTick 的固定 tick 内执行，所有帧同步端收到同一序列后在同一时刻重组并调用 loadRpgStateJson。
            const int32_t targetPlayer = cmd.slotIndex;
            const uint32_t packedLevel = static_cast<uint32_t>(cmd.level);
            const int32_t totalChunks = static_cast<int32_t>((packedLevel >> 16) & 0x7FFFu);
            const int32_t chunkIndex = static_cast<int32_t>(packedLevel & 0xFFFFu);
            if (targetPlayer < 1 || targetPlayer > 7 || totalChunks < 1 || totalChunks > 4096 ||
                chunkIndex < 0 || chunkIndex >= totalChunks || cmd.protoOrAbilityId.size() > 4096) {
                break;
            }
            auto& asm_ = rpgChunkAssemblies_[targetPlayer];
            if (asm_.totalChunks != totalChunks || asm_.sender != cmd.player ||
                (chunkIndex == 0 && asm_.received > 0) ||
                static_cast<int>(asm_.parts.size()) != totalChunks) {
                asm_ = RpgChunkAssembly{};
                asm_.sender = cmd.player;
                asm_.totalChunks = totalChunks;
                asm_.parts.resize(static_cast<std::size_t>(totalChunks));
                asm_.have.assign(static_cast<std::size_t>(totalChunks), false);
            }
            const auto idx = static_cast<std::size_t>(chunkIndex);
            if (!asm_.have[idx]) {
                asm_.have[idx] = true;
                asm_.parts[idx] = cmd.protoOrAbilityId;
                ++asm_.received;
            }
            if (asm_.received == totalChunks) {
                std::string full;
                std::size_t totalBytes = 0;
                for (const auto& part : asm_.parts) totalBytes += part.size();
                full.reserve(totalBytes);
                for (const auto& part : asm_.parts) full += part;
                rpgChunkAssemblies_.erase(targetPlayer);
                std::string loadErr;
                loadRpgStateJson(full, targetPlayer, &loadErr);
            }
            break;
        }
        case SimCommandKind::RequestDuel: {
            if (cmd.units.size() >= 2) {
                requestDuel(cmd.units[0], cmd.units[1]);
            }
            break;
        }
        case SimCommandKind::RespondDuel: {
            respondDuel(cmd.player, cmd.slotIndex != 0);
            break;
        }
        case SimCommandKind::ForfeitDuel: {
            forfeitDuel(cmd.player);
            break;
        }
        case SimCommandKind::SetPvpTeams: {
            setPvpTeamsFromSpec(cmd.protoOrAbilityId);
            break;
        }
        case SimCommandKind::CastPvpTrinket: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) castPvpTrinket(hero);
            break;
        }
        case SimCommandKind::StartPvpMatch: {
            const auto mode = static_cast<PvpMode>((cmd.slotIndex >> 8) & 0xFF);
            const auto map = static_cast<PvpArenaMap>(cmd.slotIndex & 0xFF);
            const bool norm = (cmd.level == INT32_MIN) ? pvpBalance_.normalizeGearInArena : (cmd.level != 0);
            const uint64_t seed = cmd.protoOrAbilityId.empty()
                                      ? 20261229ULL
                                      : std::strtoull(cmd.protoOrAbilityId.c_str(), nullptr, 10);
            enterPvpArena(mode, map, norm, seed);
            break;
        }
        case SimCommandKind::ReadyPvpMatch: {
            readyPvpMatch(cmd.player);
            break;
        }
        case SimCommandKind::LeavePvpMatch: {
            leavePvpMatch();
            break;
        }
        case SimCommandKind::InteractPvpObjective: {
            EntityHandle hero = !cmd.units.empty() ? cmd.units.front() : getMainHero(cmd.player);
            if (hero.valid()) interactPvpObjective(hero, cmd.protoOrAbilityId);
            break;
        }
        case SimCommandKind::ClaimPvpReward: {
            if (cmd.slotIndex == 1) {
                claimPvpMilestone(cmd.player, cmd.protoOrAbilityId, nullptr);
            } else {
                claimPvpReward(cmd.player, cmd.protoOrAbilityId, nullptr);
            }
            break;
        }
    }
}

void SimWorld::drainDeferredEvents() {
    int32_t safetyGuard = 0;
    while (!deferredEvents_.empty() && safetyGuard++ < 2048) {
        auto ev = std::move(deferredEvents_.front());
        deferredEvents_.pop_front();
        if (ev.eventName == "OnUnitEnterRegion" || ev.eventName == "OnUnitLeaveRegion") {
            vm_.dispatchRegionEvent(ev.eventName, ev.filterKey, ev.ctx);
        } else if (ev.eventName == "OnAbilityCast") {
            vm_.dispatchAbilityEvent(ev.filterKey, ev.ctx);
        } else {
            vm_.dispatchEvent(ev.eventName, ev.ctx);
        }
    }
}

void SimWorld::updateRegenAndCooldowns() {
    for (std::size_t pi = 0; pi < hearthstoneCooldownTicks_.size(); ++pi) {
        if (isCheatNoCooldown(static_cast<int32_t>(pi))) hearthstoneCooldownTicks_[pi] = 0;
        else if (hearthstoneCooldownTicks_[pi] > 0) --hearthstoneCooldownTicks_[pi];
    }
    // WoW-style instant combat exit: a unit is "in combat" only while some hostile monster still
    // holds it as current target or on its threat table; the 5s timeout is merely a fallback.
    std::vector<EntityHandle> aggroHeld;
    for (EntityHandle mh : liveHandlesSnapshot()) {
        entt::entity me = resolveEntity(mh);
        if (me == entt::null) continue;
        const auto* mai = registry_.try_get<MonsterAIComp>(me);
        if (!mai || mai->state == AIState::ReturnLeash) continue;
        const auto& mid = registry_.get<UnitIdentityComp>(me);
        if (mid.dead || mid.isStructure) continue;
        auto mark = [&](EntityHandle t) {
            if (!t.valid()) return;
            entt::entity te = resolveEntity(t);
            if (te == entt::null) return;
            const auto& tid = registry_.get<UnitIdentityComp>(te);
            if (tid.dead || tid.isStructure) return;
            if (!alliance_.isEnemy(tid.owner, mid.owner)) return;
            if (std::find(aggroHeld.begin(), aggroHeld.end(), t) == aggroHeld.end()) aggroHeld.push_back(t);
        };
        mark(registry_.get<CombatComp>(me).currentTarget);
        mark(mai->primaryThreatTarget);
        for (const auto& te : mai->threatTable) mark(te.source);
    }
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || registry_.get<UnitIdentityComp>(e).dead) continue;
        // v48: tick down the shared consumable-use cooldown (potion cooldown).
        if (auto* itemCd = registry_.try_get<ItemUseCooldownComp>(e); itemCd && itemCd->remainingTicks > 0) {
            --itemCd->remainingTicks;
        }

        auto& st = registry_.get<StatsComp>(e);
        const auto& uidSelf = registry_.get<UnitIdentityComp>(e);
        if (st.pvpTrinketCooldownTicks > 0) {
            if (isCheatNoCooldown(uidSelf.owner)) st.pvpTrinketCooldownTicks = 0;
            else --st.pvpTrinketCooldownTicks;
        }
        if (st.pvpCcImmuneTicks > 0) --st.pvpCcImmuneTicks;
        if (st.pvpShadowSightTicks > 0) --st.pvpShadowSightTicks;
        float sta = static_cast<float>(st.stamina.value());
        float agi = static_cast<float>(st.agility.value());
        float intel = static_cast<float>(st.intelligence.value());
        float spi = static_cast<float>(st.spirit.value());
        float maxHp = static_cast<float>(st.maxHp.value());
        float maxMp = static_cast<float>(st.maxMana.value());

        const bool pvpCombatLocked = st.isInPvpCombat(tick_, pvpBalance_.pvpCombatHoldTicks);
        bool inCombat = st.isInCombat(tick_) || pvpCombatLocked;
        // 英雄：只要没有任何怪物还把它当目标/挂在仇恨表上且未处于 PvP 5 秒强战斗计时内，立即脱战。
        if (inCombat && uidSelf.isHero && !pvpCombatLocked &&
            std::find(aggroHeld.begin(), aggroHeld.end(), h) == aggroHeld.end()) {
            st.lastCombatTick = 0;
            inCombat = false;
        }
        if (st.wasInCombat && !inCombat) {
            st.wasInCombat = false;
            if (registry_.get<UnitIdentityComp>(e).isHero) {
                auto pos = registry_.get<TransformComp>(e).pos;
                showFloatingText("脱离战斗", pos.x, pos.y);
            }
        }

        // 脱战进食/饮水：每秒回复 6% 上限，受击/移动/进入战斗打断
        if (auto* meta = registry_.try_get<UnitInstanceMetaComp>(e);
            meta && (meta->foodRemainTicks > 0 || meta->drinkRemainTicks > 0)) {
            const auto upos = registry_.get<TransformComp>(e).pos;
            const bool moved = Vec2::distance(upos, meta->restAnchorPos) > 0.25f;
            if (inCombat || moved) {
                meta->foodRemainTicks = 0;
                meta->drinkRemainTicks = 0;
                showFloatingText(moved ? "移动打断进食/饮水" : "进入战斗打断进食/饮水", upos.x, upos.y);
            } else {
                if (meta->foodRemainTicks > 0) {
                    st.hp = std::min(maxHp, st.hp + maxHp * 0.06f * kFixedDt);
                    if (--meta->foodRemainTicks == 0) showFloatingText("进食结束", upos.x, upos.y);
                }
                if (meta->drinkRemainTicks > 0) {
                    if (maxMp > 0.0f) st.mana = std::min(maxMp, st.mana + maxMp * 0.06f * kFixedDt);
                    if (--meta->drinkRemainTicks == 0) showFloatingText("饮水结束", upos.x, upos.y);
                }
            }
        }

        // 战斗状态（最近5秒内有战斗行为）完全停止自然回血；脱战满5秒后才开始恢复。
        if (!inCombat && st.hp < maxHp) {
            float regen = st.hpRegenBase + static_cast<float>(st.hpRegenBonus.value()) + sta * 0.06f + spi * 0.22f;
            regen *= 1.50f; // Out-of-combat rapid health recovery
            st.hp = std::min(maxHp, st.hp + regen * kFixedDt);
        }
        if (maxMp > 0.0f) {
            if (st.resourceType == ResourceType::Mana) {
                if (st.mana < maxMp) {
                    const float fullRegen = st.manaRegenBase + intel * 0.06f + spi * 0.40f;
                    // WoW Classic Five-Second Rule (FSR): spending mana pauses Spirit regen for 5s;
                    // outside FSR, Spirit regen runs at 30% in combat and 160% out of combat.
                    // mp5 ALWAYS ticks (unaffected by combat or FSR).
                    float activeMpRegen = 0.0f;
                    if (!st.isManaFsrLocked(tick_)) {
                        activeMpRegen = inCombat ? (fullRegen * 0.30f) : (fullRegen * 1.60f);
                    }
                    activeMpRegen += static_cast<float>(st.mp5.value()) * 0.2f;
                    st.mana = std::min(maxMp, st.mana + activeMpRegen * kFixedDt);
                }
            } else if (st.resourceType == ResourceType::Rage) {
                // Warrior Rage decays out of combat (after 5s = 150 ticks without dealing/taking damage)
                if (!inCombat && st.mana > 0.0f) {
                    st.mana = std::max(0.0f, st.mana - 3.0f * kFixedDt);
                }
            } else if (st.resourceType == ResourceType::Energy) {
                // Rogue Energy regenerates at a fixed base (+14/s) scaled by Melee/Omni Haste (decoupled from Agility).
                if (st.mana < maxMp) {
                    const float hasteMult = std::max(0.50f, 1.0f + st.effectiveMeleeHaste());
                    st.mana = std::min(maxMp, st.mana + 14.0f * hasteMult * kFixedDt);
                }
            } else if (st.resourceType == ResourceType::Focus) {
                // Hunter Focus regenerates steadily (+7.0/s + gentle Agility scaling) scaled by Ranged/Omni Haste
                if (st.mana < maxMp) {
                    const float hasteMult = std::max(0.50f, 1.0f + st.effectiveRangedHaste());
                    st.mana = std::min(maxMp, st.mana + (7.0f + agi * 0.01f) * hasteMult * kFixedDt);
                }
            }
        }

        const bool noCd = isCheatNoCooldown(registry_.get<UnitIdentityComp>(e).owner);
        if (noCd) {
            st.gcdTicks = 0;
            st.schoolLockoutTicks.fill(0);
        } else {
            if (st.gcdTicks > 0) --st.gcdTicks;
            for (int32_t& lk : st.schoolLockoutTicks) {
                if (lk > 0) --lk;
            }
        }

        // WoW Crowd-Control Diminishing Returns (DR) 18s reset timer (paused while CC of that category is active)
        if (auto* bl = registry_.try_get<BuffListComp>(e)) {
            for (std::size_t ci = 1; ci < bl->drTrackers.size(); ++ci) {
                auto& dr = bl->drTrackers[ci];
                if (dr.stage <= 0) continue;
                const DrCategory cat = static_cast<DrCategory>(ci);
                if (bl->hasActiveDrCategory(cat)) {
                    dr.resetTicks = BuffListComp::kDrResetTicks;
                } else if (--dr.resetTicks <= 0) {
                    dr.stage = 0;
                    dr.resetTicks = 0;
                }
            }
        }

        if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
            for (auto& slot : book->slots) {
                if (noCd) slot.cooldownTicks = 0;
                else if (slot.cooldownTicks > 0) --slot.cooldownTicks;
            }
        }

        auto& cm = registry_.get<CombatComp>(e);
        if (cm.attackAnimTicks > 0) {
            --cm.attackAnimTicks;
            cm.anim = cm.attackAnimCrit ? AnimState::AttackCrit : AnimState::Attack;
            const float total = static_cast<float>(std::max(1, cm.attackAnimTotalTicks));
            cm.animPhase = 1.0f - static_cast<float>(cm.attackAnimTicks) / total;
        } else if (cm.castAnimTicks > 0) {
            --cm.castAnimTicks;
            cm.anim = AnimState::Cast;
            cm.animPhase += kFixedDt * 3.5f;
        }
    }
}

void SimWorld::updateBuffs() {
    struct PendingDotDamage {
        EntityHandle source;
        EntityHandle target;
        float amount = 0.0f;
        DamageSchool school = DamageSchool::Fire;
    };
    std::vector<PendingDotDamage> pendingDots;

    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || registry_.get<UnitIdentityComp>(e).dead) continue;
        auto& bl = registry_.get<BuffListComp>(e);
        if (bl.active.empty()) continue;
        auto& stats = registry_.get<StatsComp>(e);

        for (auto it = bl.active.begin(); it != bl.active.end();) {
            const bool isPermanent = (it->remainingTicks < 0);
            if (it->dotPerSec > 0.0f) {
                const int32_t interval = std::max(1, it->dotTickInterval);
                const float fullTickDmg = (it->dotTickDamage > 0.0f)
                    ? it->dotTickDamage
                    : (it->dotPerSec * (static_cast<float>(interval) * kFixedDt));
                ++it->dotTickAccum;
                if (it->dotTickAccum >= interval) {
                    it->dotTickAccum -= interval;
                    pendingDots.push_back({it->source, h, fullTickDmg, it->dotSchool});
                } else if (!isPermanent && it->remainingTicks <= 1 && it->dotTickAccum > 0) {
                    const float remFrac = static_cast<float>(it->dotTickAccum) / static_cast<float>(interval);
                    it->dotTickAccum = 0;
                    pendingDots.push_back({it->source, h, fullTickDmg * remFrac, it->dotSchool});
                }
            }
            if (it->isPolymorph) {
                stats.hp = std::min(static_cast<float>(stats.maxHp.value()), stats.hp + 18.0f * kFixedDt);
            }
            if (isPermanent) {
                ++it;
                continue;
            }
            --it->remainingTicks;
            if (it->remainingTicks <= 0) {
                removeBuffModifiers(stats, it->instanceId);
                it = bl.active.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (const auto& pd : pendingDots) {
        if (pd.amount > 0.0f && isUnitAlive(pd.target)) {
            dealDamageEx(pd.source, pd.target, pd.amount, DamageType::Magic, false, pd.school, false, true);
        }
    }
}

void SimWorld::updateRegions(entt::entity e, EntityHandle h, Vec2 pos, RegionTrackerComp& tracker) {
    for (const auto& r : terrain_.regions()) {
        bool nowInside = r.bounds.contains(pos);
        auto it = std::find(tracker.insideRegions.begin(), tracker.insideRegions.end(), r.id);
        bool wasInside = (it != tracker.insideRegions.end());
        if (nowInside && !wasInside) {
            tracker.insideRegions.push_back(r.id);
            EventContext ctx;
            ctx.eventName = "OnUnitEnterRegion";
            ctx.triggeringUnit = h;
            ctx.regionId = r.id;
            deferredEvents_.push_back({"OnUnitEnterRegion", r.id, ctx});
            if (const auto* uid = registry_.try_get<UnitIdentityComp>(e);
                uid && uid->isHero && !uid->dead && uid->owner >= 1 && uid->owner <= 6) {
                advanceQuestObjectives(QuestObjectiveType::VisitRegion, r.id, 1, uid->owner, h);
            }
        } else if (!nowInside && wasInside) {
            tracker.insideRegions.erase(it);
            EventContext ctx;
            ctx.eventName = "OnUnitLeaveRegion";
            ctx.triggeringUnit = h;
            ctx.regionId = r.id;
            deferredEvents_.push_back({"OnUnitLeaveRegion", r.id, ctx});
        }
    }
}

void SimWorld::rebuildDynamicObstacles() {
    const int32_t w = terrain_.width();
    const int32_t h = terrain_.height();
    const std::size_t n = static_cast<std::size_t>(w * h);

    // Quick hash of active structures + intact gates: skip grid update on ticks where nothing changed
    uint64_t obsHash = 14695981039346656037ULL ^ (static_cast<uint64_t>(w) << 16) ^ static_cast<uint64_t>(h);
    auto mixHash = [&obsHash](uint64_t v) { obsHash ^= v; obsHash *= 1099511628211ULL; };
    for (EntityHandle uh : liveHandles_) {
        entt::entity e = resolveEntity(uh);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isStructure) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        mixHash(uh.pack());
        mixHash(static_cast<uint64_t>(std::llround(tf.pos.x * 100.0f)));
        mixHash(static_cast<uint64_t>(std::llround(tf.pos.y * 100.0f)));
        mixHash(static_cast<uint64_t>(std::llround(tf.radius * 100.0f)));
    }
    for (const auto& inter : interactables_) {
        if (inter.kind == InteractableKind::DestructibleGate && !inter.destroyed && inter.active) {
            mixHash(static_cast<uint64_t>(std::llround(inter.pos.x * 100.0f)));
            mixHash(static_cast<uint64_t>(std::llround(inter.pos.y * 100.0f)));
            mixHash(static_cast<uint64_t>(std::llround(inter.radius * 100.0f)));
        }
    }
    if (hasDynamicObstacleHash_ && obsHash == lastDynamicObstacleHash_ && dynamicObstacleGrid_.size() == n) {
        return;
    }
    lastDynamicObstacleHash_ = obsHash;
    hasDynamicObstacleHash_ = true;

    // Incremental clear of previously marked obstacle cells avoids 518KB full-grid zeroing on 720x720 maps.
    if (dynamicObstacleGrid_.size() != n) {
        dynamicObstacleGrid_.assign(n, 0);
        dynamicObstacleMarkedTiles_.clear();
    } else {
        for (int32_t idx : dynamicObstacleMarkedTiles_) {
            if (idx >= 0 && static_cast<std::size_t>(idx) < n) {
                dynamicObstacleGrid_[static_cast<std::size_t>(idx)] = 0;
            }
        }
        dynamicObstacleMarkedTiles_.clear();
    }
    const float ts = terrain_.tileSize();

    auto markCircle = [&](Vec2 center, float radius) {
        int32_t minX = std::max(0, static_cast<int32_t>(std::floor((center.x - radius) / ts)));
        int32_t maxX = std::min(w - 1, static_cast<int32_t>(std::floor((center.x + radius) / ts)));
        int32_t minY = std::max(0, static_cast<int32_t>(std::floor((center.y - radius) / ts)));
        int32_t maxY = std::min(h - 1, static_cast<int32_t>(std::floor((center.y + radius) / ts)));
        const float rLimSq = (radius + 0.25f) * (radius + 0.25f);
        for (int32_t ty = minY; ty <= maxY; ++ty) {
            for (int32_t tx = minX; tx <= maxX; ++tx) {
                Vec2 tc{(tx + 0.5f) * ts, (ty + 0.5f) * ts};
                if (Vec2::distanceSq(tc, center) <= rLimSq) {
                    const int32_t idx = ty * w + tx;
                    auto& cell = dynamicObstacleGrid_[static_cast<std::size_t>(idx)];
                    if (cell == 0) {
                        cell = 1;
                        dynamicObstacleMarkedTiles_.push_back(idx);
                    }
                }
            }
        }
    };

    for (EntityHandle uh : liveHandles_) {
        entt::entity e = resolveEntity(uh);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isStructure) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        markCircle(tf.pos, std::max(0.55f, tf.radius * 0.85f));
    }
    for (const auto& inter : interactables_) {
        if (inter.kind == InteractableKind::DestructibleGate && !inter.destroyed && inter.active) {
            markCircle(inter.pos, std::max(0.8f, inter.radius));
        }
    }

    ++dynamicObstacleRevision_;
}

// P0-5: WoW-style combat line of sight — walls/cliffs/structures block casts and melee swings.
// P2-1 follow-up: every structure (tower etc.) is painted into dynamicObstacleGrid_ *including its
// own footprint tiles*, so a naive dynamic-grid LoS check made a tower unable to shoot past its own
// base and made units unable to hit a structure target. Static terrain (walls/cliffs/blocked tiles)
// is always honored; if the dynamic grid alone blocks the ray, retry with the dynamic-only cells
// around the two endpoints cleared (mid-line structures & gates still block).
bool SimWorld::hasCombatLineOfSight(Vec2 from, Vec2 to, MovementType moveType) const {
    const std::size_t n = static_cast<std::size_t>(terrain_.width() * terrain_.height());
    const std::vector<uint8_t>* dyn =
        (moveType != MovementType::Air && dynamicObstacleGrid_.size() == n) ? &dynamicObstacleGrid_ : nullptr;
    constexpr float kEndpointClearRadius = 1.6f;
    if (!terrain_.hasLineOfSight(from, to, dyn, moveType, dyn ? kEndpointClearRadius : 0.0f)) {
        return false;
    }
    // v49: Sight-blocking arena pillars / walls (InteractableDef::blocksSight) also occlude 2D LoS.
    if (moveType != MovementType::Air) {
        for (const auto& inter : interactables_) {
            if (!inter.blocksSight || inter.destroyed || !inter.active) continue;
            const float r = std::max(0.45f, inter.radius);
            const float r2 = r * r;
            if (Vec2::distanceSq(from, inter.pos) <= r2 || Vec2::distanceSq(to, inter.pos) <= r2) continue;
            float hitT = 1.0f;
            if (CollisionSystem::SweepSegmentCircle(from, to, inter.pos, r, hitT)) {
                return false;
            }
        }
    }
    return true;
}

void SimWorld::ensureNavMeshUpToDate() const {
    if (navMeshDirty_) {
        navMesh_.buildFromTerrain(terrain_, navBridgeLinks_);
        navMeshDirty_ = false;
    }
}

std::vector<Vec2> SimWorld::findUnitPath(Vec2 start, Vec2 goal, bool smooth, MovementType moveType) const {
    const std::vector<uint8_t>* dyn =
        (moveType != MovementType::Air &&
         dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height()))
        ? &dynamicObstacleGrid_ : nullptr;
    auto path = terrain_.findPathEx(start, goal, dyn, smooth, moveType);
    if (path.empty() && moveType == MovementType::Ground) {
        ensureNavMeshUpToDate();
        path = navMesh_.findSmoothPath(start, goal);
    }
    return path;
}

const FlowField& SimWorld::cachedFlowField(Vec2 goal) const {
    if (flowFieldCacheTerrainRev_ != terrainPathingRevision_ || flowFieldCacheDynRev_ != dynamicObstacleRevision_) {
        flowFieldCache_.clear();
        flowFieldCacheTerrainRev_ = terrainPathingRevision_;
        flowFieldCacheDynRev_ = dynamicObstacleRevision_;
    }
    const float ts = std::max(0.01f, terrain_.tileSize());
    // Quantize goal tile by 2x2 on large maps (>= 256) to share cached fields across nearby clicks.
    const int32_t qStep = (terrain_.width() >= 256 || terrain_.height() >= 256) ? 2 : 1;
    const int32_t gx = std::clamp(static_cast<int32_t>(std::floor(goal.x / ts)), 0, terrain_.width() - 1) & ~(qStep - 1);
    const int32_t gy = std::clamp(static_cast<int32_t>(std::floor(goal.y / ts)), 0, terrain_.height() - 1) & ~(qStep - 1);
    const int64_t key = (static_cast<int64_t>(gy) << 32) | static_cast<uint32_t>(gx);
    auto it = flowFieldCache_.find(key);
    if (it == flowFieldCache_.end()) {
        // Cap total flow-field cache memory to ~32 MB with LRU single-entry eviction (avoids cache thrashing).
        const std::size_t bytesPerField = std::max<std::size_t>(1u, static_cast<std::size_t>(terrain_.width()) *
                                                                      static_cast<std::size_t>(terrain_.height()) * sizeof(Vec2));
        const std::size_t maxEntries = std::clamp<std::size_t>((32u * 1024u * 1024u) / bytesPerField, 2u, 64u);
        while (flowFieldCache_.size() >= maxEntries) {
            auto lruIt = flowFieldCache_.begin();
            for (auto cand = std::next(lruIt); cand != flowFieldCache_.end(); ++cand) {
                if (cand->second.lastUse < lruIt->second.lastUse) lruIt = cand;
            }
            flowFieldCache_.erase(lruIt);
        }
        const std::vector<uint8_t>* dyn =
            dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
            ? &dynamicObstacleGrid_ : nullptr;
        const Vec2 qGoal{(static_cast<float>(gx) + 0.5f) * ts, (static_cast<float>(gy) + 0.5f) * ts};
        CachedFlowField entry;
        entry.field = terrain_.buildFlowField(qGoal, dyn, MovementType::Ground);
        entry.lastUse = ++flowFieldUseCounter_;
        it = flowFieldCache_.emplace(key, std::move(entry)).first;
    } else {
        it->second.lastUse = ++flowFieldUseCounter_;
    }
    return it->second.field;
}

Vec2 SimWorld::flowFieldDirection(Vec2 goal, Vec2 worldPos) const {
    const float ts = std::max(0.01f, terrain_.tileSize());
    return cachedFlowField(goal).sample(worldPos.x / ts, worldPos.y / ts);
}

Vec2 SimWorld::findSafeFleePoint(Vec2 selfPos, Vec2 threatPos, float fleeDist) const {
    Vec2 away = (selfPos - threatPos).normalized();
    if (away.lengthSq() < 0.01f) away = {-1.0f, 0.0f};
    const std::vector<uint8_t>* dyn = dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
                                      ? &dynamicObstacleGrid_ : nullptr;
    const int32_t selfTx = std::clamp(static_cast<int32_t>(std::floor(selfPos.x / terrain_.tileSize())), 0, terrain_.width() - 1);
    const int32_t selfTy = std::clamp(static_cast<int32_t>(std::floor(selfPos.y / terrain_.tileSize())), 0, terrain_.height() - 1);
    const uint8_t selfCliff = terrain_.cliffAt(selfTx, selfTy);
    static constexpr float kAngles[7] = {0.0f, 0.52f, -0.52f, 1.05f, -1.05f, 1.57f, -1.57f};
    Vec2 bestGoal = selfPos;
    float bestScore = -1e9f;
    for (float a : kAngles) {
        float c = std::cos(a), s = std::sin(a);
        Vec2 dir{away.x * c - away.y * s, away.x * s + away.y * c};
        Vec2 cand{std::clamp(selfPos.x + dir.x * fleeDist, 1.0f, terrain_.worldWidth() - 1.0f),
                  std::clamp(selfPos.y + dir.y * fleeDist, 1.0f, terrain_.worldHeight() - 1.0f)};
        Vec2 snapped = terrain_.findNearestWalkable(cand, 4, dyn);
        const int32_t stx = std::clamp(static_cast<int32_t>(std::floor(snapped.x / terrain_.tileSize())), 0, terrain_.width() - 1);
        const int32_t sty = std::clamp(static_cast<int32_t>(std::floor(snapped.y / terrain_.tileSize())), 0, terrain_.height() - 1);
        if (!terrain_.isTileWalkableEx(stx, sty, dyn, MovementType::Ground) || terrain_.cliffAt(stx, sty) != selfCliff) {
            continue;
        }
        float dThreat = Vec2::distance(snapped, threatPos);
        float clearBonus = terrain_.hasLineOfSight(selfPos, snapped, dyn) ? 3.5f : 0.0f;
        float score = dThreat + clearBonus - std::abs(a) * 1.2f;
        if (score > bestScore) {
            bestScore = score;
            bestGoal = snapped;
        }
    }
    return bestGoal;
}

// Monsters pick the best situational ability from their book (heal when hurt, interrupt a
// hero's cast, execute a wounded target, ...) instead of blindly casting the first ready slot.
// The caller owns the AI think / GCD cadence.
bool SimWorld::tryCastMonsterAbility(EntityHandle h, entt::entity e, EntityHandle target, float dist, int32_t gcdTicks) {
    auto& ai = registry_.get<MonsterAIComp>(e);
    if (ai.spellCooldownTicks > 0) return false;
    const auto& bl = registry_.get<BuffListComp>(e);
    if (bl.isStunned() || bl.isSilenced() || bl.isPolymorphed()) return false;
    const auto* chComp = registry_.try_get<ChannelingComp>(e);
    if (chComp && chComp->active) return false;
    auto* book = registry_.try_get<AbilityBookComp>(e);
    if (!book) return false;
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return false;

    const auto& cm = registry_.get<CombatComp>(e);
    const auto& st = registry_.get<StatsComp>(e);
    const float selfHpRatio = st.hp / static_cast<float>(std::max(1.0, st.maxHp.value()));
    const Vec2 tPos = registry_.get<TransformComp>(te).pos;
    const auto& tSt = registry_.get<StatsComp>(te);
    const float tHpRatio = tSt.hp / static_cast<float>(std::max(1.0, tSt.maxHp.value()));
    const auto& tBl = registry_.get<BuffListComp>(te);
    const auto* tCh = registry_.try_get<ChannelingComp>(te);
    const bool targetCastInterruptible = (tCh && tCh->active && tCh->interruptible);
    const bool targetControlled = tBl.isStunned() || tBl.isPolymorphed() || tBl.isRooted() || tBl.isSilenced();

    // Deterministic scoring pass; ties resolve on slot order via stable_sort.
    std::vector<std::pair<float, int32_t>> candidates;
    candidates.reserve(book->slots.size());
    for (int32_t slotIdx = 0; slotIdx < static_cast<int32_t>(book->slots.size()); ++slotIdx) {
        const auto& slot = book->slots[static_cast<std::size_t>(slotIdx)];
        if (slot.cooldownTicks > 0) continue;
        const auto* ab = bakedDb_.getAbilityById(ProtoId(slot.abilityId));
        if (!ab || ab->isPassive || ab->isAura) continue;
        const std::string& fx = ab->spellEffect;
        // Self-cast heals/buffs do not care where the enemy stands; everything else must be in reach.
        const bool selfCastOnly = (ab->targetType == "self" || fx == "self_heal" || fx == "self_buff");
        if (!selfCastOnly) {
            // Targeted skills respect their own cast range; self-only skills use melee reach.
            const bool rangedCast = (ab->targetType == "point_ground" || ab->targetType == "unit_enemy" ||
                                     ab->targetType == "unit_ally");
            const float maxR = rangedCast ? std::max(4.2f, ab->castRange) : std::max(4.2f, cm.attackRange);
            if (dist > maxR) continue;
            if (ab->minRange > 0.01f && dist < ab->minRange) continue;
        }

        bool selfBuffActive = false;
        if (ab->applyBuffId) {
            for (const auto& b : bl.active) {
                if (b.buffId == ab->applyBuffId && b.remainingTicks > 15) { selfBuffActive = true; break; }
            }
        }

        // Book order stays the default priority; situational awareness only overrides it
        // when there is a concrete reason (interrupt, heal, execute, wasted-buff guard).
        float bonus = 0.0f;
        if (fx == "self_heal" || (ab->hitsAllies && ab->healAtLevel(slot.level) > 0.0f)) {
            if (selfHpRatio > 0.85f) continue;
            bonus = 200.0f + 300.0f * (1.0f - selfHpRatio);
        } else if (fx == "interrupt") {
            if (!targetCastInterruptible) continue;
            bonus = 1000.0f;
        } else if (fx == "polymorph" || fx == "entangle") {
            if (targetControlled) continue;
        } else if (fx == "self_buff" || fx == "shield" || fx == "taunt" || fx == "cloak_dispel" || fx == "dispel") {
            if (selfBuffActive) continue;
        } else if (selfBuffActive) {
            continue;
        }
        if ((fx == "execute" || fx == "execute_strike") && tHpRatio <= 0.35f) bonus += 120.0f;
        const float score = bonus - 0.001f * static_cast<float>(slotIdx);
        candidates.emplace_back(score, slotIdx);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& a, const auto& b) { return a.first > b.first; });
    for (const auto& cand : candidates) {
        if (castAbilitySlot(h, cand.second, tPos.x, tPos.y)) {
            ai.spellCooldownTicks = gcdTicks;
            return true;
        }
    }
    return false;
}


void SimWorld::updateHeroTeleportSync() {
    // A position jump > 12m in a single tick can only be a teleport (longest Blink is 11m; walking moves <0.5m/tick).
    constexpr float kTeleportJumpSq = 12.0f * 12.0f;
    struct HeroSnap {
        EntityHandle h;
        int32_t owner;
        bool isMain;
        Vec2 pos;
        bool jumped;
    };
    std::vector<HeroSnap> snaps;
    snaps.reserve(8);
    bool anyHeroJumped = false;

    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<TransformComp>(e) || !registry_.all_of<OrderComp>(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isHero) continue;
        const Vec2 pos = registry_.get<TransformComp>(e).pos;
        const uint64_t key = h.pack();
        auto it = lastHeroSyncPos_.find(key);
        bool jumped = false;
        if (it != lastHeroSyncPos_.end()) {
            const Vec2 prev = it->second;
            jumped = Vec2::distanceSq(prev, pos) > kTeleportJumpSq;
        }
        const bool isMain = !id.isCompanion;
        if (jumped) anyHeroJumped = true;
        snaps.push_back({h, id.owner, isMain, pos, jumped});
    }

    // Prune stale handles from lastHeroSyncPos_ (hero died or left).
    if (lastHeroSyncPos_.size() != snaps.size()) {
        for (auto it = lastHeroSyncPos_.begin(); it != lastHeroSyncPos_.end();) {
            bool stillHere = false;
            for (const auto& s : snaps) {
                if (s.h.pack() == it->first) { stillHere = true; break; }
            }
            if (!stillHere) it = lastHeroSyncPos_.erase(it);
            else ++it;
        }
    }

    auto placeBeside = [&](EntityHandle targetH, Vec2 anchor, int32_t slotIdx) {
        entt::entity te = resolveEntity(targetH);
        if (te == entt::null) return;
        Vec2 dest = anchor;
        if (slotIdx > 0) {
            const float ang = static_cast<float>((slotIdx - 1) % 8) * (2.0f * kPi / 8.0f) + static_cast<float>((slotIdx - 1) / 8) * 0.35f;
            const float ringR = 2.4f + static_cast<float>((slotIdx - 1) / 8) * 1.6f;
            dest = anchor + Vec2{std::cos(ang) * ringR, std::sin(ang) * ringR};
        }
        const auto& tid = registry_.get<UnitIdentityComp>(te);
        const std::vector<uint8_t>* dyn =
            dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
            ? &dynamicObstacleGrid_ : nullptr;
        const int32_t anchorTx = std::clamp(static_cast<int32_t>(std::floor(anchor.x / terrain_.tileSize())), 0, terrain_.width() - 1);
        const int32_t anchorTy = std::clamp(static_cast<int32_t>(std::floor(anchor.y / terrain_.tileSize())), 0, terrain_.height() - 1);
        const uint8_t anchorCliff = terrain_.cliffAt(anchorTx, anchorTy);
        dest = terrain_.findNearestWalkable(dest, 8, dyn, tid.movementType);
        if (tid.movementType != MovementType::Air) {
            const int32_t dtx = std::clamp(static_cast<int32_t>(std::floor(dest.x / terrain_.tileSize())), 0, terrain_.width() - 1);
            const int32_t dty = std::clamp(static_cast<int32_t>(std::floor(dest.y / terrain_.tileSize())), 0, terrain_.height() - 1);
            if (!terrain_.isTileWalkableEx(dtx, dty, dyn, tid.movementType) || terrain_.cliffAt(dtx, dty) != anchorCliff) {
                dest = terrain_.findNearestWalkable(anchor, 4, dyn, tid.movementType);
            }
        }
        registry_.get<TransformComp>(te).pos = dest;
        auto& ord = registry_.get<OrderComp>(te);
        ord.kind = OrderKind::Idle;
        ord.targetUnit = kInvalidEntity;
        ord.path.clear();
        ord.pathIndex = 0;
        ord.stuckTicks = 0;
        ord.directDir = {0.0f, 0.0f};
        if (auto* cm = registry_.try_get<CombatComp>(te)) cm->currentTarget = kInvalidEntity;
        playSpellVfx("blink", dest.x, dest.y, static_cast<int32_t>(DamageSchool::Arcane), 1.8f);
    };

    // 1. Main hero teleported -> bring every living sibling hero of that owner along to the new location.
    if (anyHeroJumped) {
        for (std::size_t mi = 0; mi < snaps.size(); ++mi) {
            const auto& ms = snaps[mi];
            if (!ms.isMain || !ms.jumped) continue;
            // Process each owner's jumped main hero only once (exact match with previous mainJumpedByOwner flag).
            bool earlierMainJumped = false;
            for (std::size_t pi = 0; pi < mi; ++pi) {
                if (snaps[pi].isMain && snaps[pi].jumped && snaps[pi].owner == ms.owner) {
                    earlierMainJumped = true;
                    break;
                }
            }
            if (earlierMainJumped) continue;
            float mx = 0.0f, my = 0.0f;
            if (!getUnitPos(ms.h, mx, my)) continue;
            const Vec2 mpos{mx, my};
            int32_t idx = 1;
            for (const auto& sib : snaps) {
                if (sib.isMain || sib.owner != ms.owner) continue;
                if (sib.h == ms.h || !isUnitAlive(sib.h)) continue;
                placeBeside(sib.h, mpos, idx++);
            }
            if (idx > 1) {
                showFloatingText("小队随主英雄一同传送!", mpos.x, mpos.y);
            }
        }
    }

    // 2. Sibling/companion teleported without main hero (or pulled by waygate/skill alone) -> snap back beside main hero.
    constexpr float kMaxCompanionSepSq = 14.0f * 14.0f;
    for (const auto& s : snaps) {
        if (s.isMain) continue;
        // Find last main hero for this owner (matches mainByOwner[id.owner] = h overwrite order).
        EntityHandle mh = kInvalidEntity;
        for (const auto& cand : snaps) {
            if (cand.isMain && cand.owner == s.owner) mh = cand.h;
        }
        if (!mh.valid()) continue;
        entt::entity te = resolveEntity(s.h);
        if (te == entt::null) continue;
        const Vec2 curPos = registry_.get<TransformComp>(te).pos;
        float mx = 0.0f, my = 0.0f;
        if (!getUnitPos(mh, mx, my)) continue;
        const Vec2 mpos{mx, my};
        if (Vec2::distanceSq(curPos, mpos) <= kMaxCompanionSepSq) continue;
        int32_t slot = 1;
        for (const auto& sib : snaps) {
            if (sib.isMain || sib.owner != s.owner) continue;
            if (sib.h == s.h) break;
            ++slot;
        }
        placeBeside(s.h, mpos, slot);
        showFloatingText("归队至主英雄身边", mpos.x, mpos.y);
    }

    // Refresh tracked positions after all adjustments so moves never double-trigger next tick.
    for (const auto& s : snaps) {
        entt::entity e = resolveEntity(s.h);
        if (e != entt::null && registry_.all_of<TransformComp>(e)) {
            lastHeroSyncPos_[s.h.pack()] = registry_.get<TransformComp>(e).pos;
        }
    }
}

void SimWorld::updateMonsterAI() {
    auto applyPackOpeningStagger = [&](EntityHandle selfH, MonsterAIComp& selfAi,
                                       const UnitIdentityComp& selfId, const Vec2& selfPos) {
        if (selfAi.openingCastStaggered || selfId.isHero || selfId.isStructure ||
            selfAi.profile == AIProfile::BossCaster) {
            return;
        }
        selfAi.openingCastStaggered = true;
        int32_t earlierPeers = 0;
        for (EntityHandle oh : spatialGrid_.queryRadius(selfPos, 12.0f, -1)) {
            if (oh == selfH || oh.index >= selfH.index) continue;
            entt::entity oe = resolveEntity(oh);
            if (oe == entt::null || !registry_.all_of<MonsterAIComp>(oe)) continue;
            const auto& oid = registry_.get<UnitIdentityComp>(oe);
            if (oid.dead || oid.isHero || oid.isStructure) continue;
            if (!alliance_.isAlly(selfId.owner, oid.owner)) continue;
            const auto& oai = registry_.get<MonsterAIComp>(oe);
            if (oai.profile == AIProfile::BossCaster) continue;
            const auto* obook = registry_.try_get<AbilityBookComp>(oe);
            if (!obook || obook->slots.empty()) continue;
            ++earlierPeers;
        }
        if (earlierPeers > 0) {
            // Stagger pack opening casts (0.6s..2.4s) so room packs do not volley on the same tick.
            selfAi.spellCooldownTicks = std::max(selfAi.spellCooldownTicks, std::min(72, earlierPeers * 18));
        }
    };

    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<MonsterAIComp>(e)) continue;

        // Cooldown bookkeeping + think gate. Scoped so no component reference outlives the
        // (possibly world-mutating) map-script AI handler call below.
        std::string_view scriptKind;
        bool scriptOnlyProfile = false;
        {
            const auto& id0 = registry_.get<UnitIdentityComp>(e);
            if (id0.dead || id0.isStructure) continue;
            // Heroes driven by HeroAutoAI or CompanionAI think in SimWorldAutoAI.cpp — never double-think them here.
            if (id0.isHero && (id0.isCompanion || isHeroAutoAIEnabled(id0.owner))) continue;
            auto& ai0 = registry_.get<MonsterAIComp>(e);
            scriptOnlyProfile = (ai0.profile == AIProfile::PlayerControlled || ai0.profile == AIProfile::StaticTurret);
            if (scriptOnlyProfile && (ai0.aiScript.empty() || !vm_.hasAIHandlers())) {
                continue;
            }

            if (ai0.spellCooldownTicks > 0) --ai0.spellCooldownTicks;
            if (ai0.kiteCooldownTicks > 0) --ai0.kiteCooldownTicks;
            if (ai0.dangerCooldownTicks > 0) --ai0.dangerCooldownTicks;
            if (ai0.thinkCooldownTicks > 0) {
                --ai0.thinkCooldownTicks;
                continue;
            }
            ai0.thinkCooldownTicks = 6;
            scriptKind = (ai0.profile == AIProfile::BossCaster) ? "boss" : (id0.isHero ? "hero" : "monster");
        }

        // Map-script AI takeover (Engine.RegisterAI): a handler returning true replaces this think.
        if (vm_.hasAIHandlers() && runScriptAI(h, {scriptKind})) continue;
        if (scriptOnlyProfile) continue;

        // The handler may have changed the unit (profile, removal, ...): re-resolve and re-validate.
        e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<MonsterAIComp>(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.isStructure) continue;
        auto& ai = registry_.get<MonsterAIComp>(e);
        if (ai.profile == AIProfile::PlayerControlled || ai.profile == AIProfile::StaticTurret) {
            continue;
        }

        const auto& tf = registry_.get<TransformComp>(e);
        auto& st = registry_.get<StatsComp>(e);
        auto& cm = registry_.get<CombatComp>(e);
        auto& ord = registry_.get<OrderComp>(e);
        float maxHp = static_cast<float>(std::max(1.0, st.maxHp.value()));
        float hpRatio = st.hp / maxHp;

        // LaneAttacker: maintains dynamic-obstacle pathfinding when ordered or patrolling,
        // without pulling stationary scripted/sandbox units out of position when Idle.
        if (ai.profile == AIProfile::LaneAttacker) {
            // Taunt overrides LaneAttacker target immediately (including bosses / boss minions with this profile).
            if (const auto* lbl = registry_.try_get<BuffListComp>(e); lbl) {
                if (EntityHandle tnt = lbl->tauntTarget(); tnt.valid() && isUnitAlive(tnt)) {
                    cm.currentTarget = tnt;
                    ai.primaryThreatTarget = tnt;
                    ord.targetUnit = tnt;
                    if (ord.kind != OrderKind::AttackUnit) orderAttackUnit(h, tnt);
                }
            }
            // Honor accumulated threat (damage / healing / shields / summons) with standard WoW OT thresholds,
            // otherwise LaneAttacker-derived creeps ignore all threatTable entries and never peel off tanks.
            if (!ai.threatTable.empty() && ai.state != AIState::ReturnLeash) {
                ai.threatTable.erase(std::remove_if(ai.threatTable.begin(), ai.threatTable.end(),
                                                    [&](const ThreatEntry& te) { return !isUnitAlive(te.source); }),
                                     ai.threatTable.end());
                EntityHandle topThreatH = kInvalidEntity;
                float topThreatVal = -1.0f;
                float curThreatVal = 0.0f;
                const bool curAlive = cm.currentTarget.valid() && isUnitAlive(cm.currentTarget);
                for (const auto& entry : ai.threatTable) {
                    if (entry.threat > topThreatVal) {
                        topThreatVal = entry.threat;
                        topThreatH = entry.source;
                    }
                    if (curAlive && entry.source == cm.currentTarget) curThreatVal = entry.threat;
                }
                if (topThreatH.valid() && (!curAlive || topThreatH == cm.currentTarget)) {
                    cm.currentTarget = topThreatH;
                    ai.primaryThreatTarget = topThreatH;
                    ord.kind = OrderKind::AttackUnit;
                    ord.targetUnit = topThreatH;
                } else if (topThreatH.valid() && curAlive) {
                    float d2Top = Vec2::distanceSq(tf.pos, registry_.get<TransformComp>(resolveEntity(topThreatH)).pos);
                    const float otMult = (d2Top <= 3.5f * 3.5f) ? 1.10f : 1.30f;
                    if (topThreatVal >= curThreatVal * otMult) {
                        orderAttackUnit(h, topThreatH);
                        ai.primaryThreatTarget = topThreatH;
                    }
                }
            }
            if (!ai.patrolWaypoints.empty() && ord.kind == OrderKind::Idle) {
                ai.state = AIState::Patrol;
                Vec2 wp = ai.patrolWaypoints[ai.patrolIdx % ai.patrolWaypoints.size()];
                if (Vec2::distance(tf.pos, wp) < 0.9f) {
                    ai.patrolIdx = (ai.patrolIdx + 1) % ai.patrolWaypoints.size();
                    wp = ai.patrolWaypoints[ai.patrolIdx];
                }
                orderAttackMoveTo(h, wp.x, wp.y);
            } else if (ord.kind == OrderKind::AttackMove || ord.kind == OrderKind::Move) {
                if (ord.path.empty() || ord.pathIndex >= ord.path.size()) {
                    ai.state = AIState::Idle;
                } else {
                    ai.state = (cm.currentTarget.valid() && isUnitAlive(cm.currentTarget)) ? AIState::Combat : AIState::Chase;
                    // Recompute smoothed path around newly built structures if blocked ahead
                    if (tick_ >= ord.lastRepathTick + 24 && ord.pathIndex < ord.path.size()) {
                        Vec2 nextWp = ord.path[ord.pathIndex];
                        const std::vector<uint8_t>* dyn =
                            dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
                            ? &dynamicObstacleGrid_ : nullptr;
                        if (!terrain_.hasLineOfSight(tf.pos, nextWp, id.movementType == MovementType::Air ? nullptr : dyn, id.movementType)) {
                            ord.path = findUnitPath(tf.pos, ord.goal, true, id.movementType);
                            ord.pathIndex = 0;
                            ord.lastRepathTick = tick_;
                            ord.lastRepathGoal = ord.goal;
                        }
                    }
                }
            } else {
                ai.state = (cm.currentTarget.valid() && isUnitAlive(cm.currentTarget)) ? AIState::Combat : AIState::Idle;
            }
            // Lane attackers (creeps) also use their abilities against their current target.
            if (cm.currentTarget.valid() && isUnitAlive(cm.currentTarget)) {
                if (auto te = resolveEntity(cm.currentTarget); te != entt::null) {
                    applyPackOpeningStagger(h, ai, id, tf.pos);
                    const Vec2 tPos = registry_.get<TransformComp>(te).pos;
                    tryCastMonsterAbility(h, e, cm.currentTarget, Vec2::distance(tf.pos, tPos), 75);
                }
            } else {
                ai.openingCastStaggered = false;
            }
            continue;
        }

        // Dungeon bosses NEVER leash/evade while inside a dungeon instance.
        const bool dungeonBossNoLeash = dungeonState_.active && isBossImmuneToCc(e);
        if (dungeonBossNoLeash && ai.state == AIState::ReturnLeash) {
            ai.state = AIState::Combat;
            ai.returnLeashTicks = 0;
            ai.returnLeashStuckCount = 0;
            ord.kind = OrderKind::Idle;
            ord.path.clear();
        }

        if (ai.state == AIState::ReturnLeash) {
            st.hp = std::min(maxHp, st.hp + maxHp * 0.08f);
            ai.returnLeashTicks += 7; // monster AI thinks every 7 ticks (1 + thinkCooldownTicks=6)
            if (ord.stuckTicks >= 12) {
                ++ai.returnLeashStuckCount;
            }
            const bool arrivedHome = Vec2::distance(tf.pos, ai.homePos) < 1.2f;
            const bool leashTimedOut = (ai.returnLeashTicks >= 150) || (ai.returnLeashStuckCount >= 2);
            if (arrivedHome || leashTimedOut) {
                if (!arrivedHome) {
                    const std::vector<uint8_t>* dyn =
                        dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
                        ? &dynamicObstacleGrid_ : nullptr;
                    registry_.get<TransformComp>(e).pos = terrain_.findNearestWalkable(ai.homePos, 4, dyn);
                }
                ai.state = AIState::Idle;
                ai.returnLeashTicks = 0;
                ai.returnLeashStuckCount = 0;
                ai.clearThreat();
                ai.enraged = false;
                removeBuff(h, "buff.base.war_drums"); // P1-2: leash reset strips persistent boss enrage
                ai.openingCastStaggered = false;
                cm.currentTarget = kInvalidEntity;
                ord.kind = OrderKind::Idle;
                ord.path.clear();
                ord.stuckTicks = 0;
            } else if (ord.kind != OrderKind::Move || ord.path.empty() || ord.pathIndex >= ord.path.size() ||
                       ord.stuckTicks >= 12 || Vec2::distanceSq(ord.goal, ai.homePos) > 1.5f) {
                ord.stuckTicks = 0;
                orderMoveTo(h, ai.homePos.x, ai.homePos.y);
            }
            continue;
        }

        if (!dungeonBossNoLeash &&
            (ai.profile == AIProfile::GuardLeash || ai.profile == AIProfile::BossCaster) &&
            Vec2::distance(tf.pos, ai.homePos) > ai.leashRange) {
            // World boss fix: don't evade/leash merely because the current target kited beyond leashRange
            // when OTHER enemies are still inside the boss territory. Transfer threat to them instead.
            if (isBossImmuneToCc(e)) {
                auto inTerritory = [&](EntityHandle cand) {
                    float cx = 0.0f, cy = 0.0f;
                    if (!isUnitAlive(cand) || !getUnitPos(cand, cx, cy)) return false;
                    return Vec2::distance({cx, cy}, ai.homePos) <= ai.leashRange;
                };
                // Drop threat of enemies outside territory so OT hysteresis can't pull the boss back out.
                ai.threatTable.erase(std::remove_if(ai.threatTable.begin(), ai.threatTable.end(),
                                                    [&](const ThreatEntry& te) { return !inTerritory(te.source); }),
                                     ai.threatTable.end());
                EntityHandle retarget = kInvalidEntity;
                float bestRetargetThreat = -1.0f;
                for (const auto& te : ai.threatTable) {
                    if (te.threat > bestRetargetThreat) {
                        bestRetargetThreat = te.threat;
                        retarget = te.source;
                    }
                }
                if (!retarget.valid()) {
                    float bestD2 = 1e18f;
                    for (EntityHandle ch : spatialGrid_.queryRadius(tf.pos, ai.leashRange, -1)) {
                        if (!inTerritory(ch)) continue;
                        entt::entity ce = resolveEntity(ch);
                        if (ce == entt::null) continue;
                        const auto& cid = registry_.get<UnitIdentityComp>(ce);
                        if (cid.dead || cid.isStructure || !alliance_.isEnemy(id.owner, cid.owner)) continue;
                        if (!isUnitVisibleTo(ch, id.owner)) continue;
                        const float d2 = Vec2::distanceSq(tf.pos, registry_.get<TransformComp>(ce).pos);
                        if (d2 < bestD2) { bestD2 = d2; retarget = ch; }
                    }
                }
                if (retarget.valid()) {
                    ai.primaryThreatTarget = retarget;
                    cm.currentTarget = retarget;
                    orderAttackUnit(h, retarget);
                    showFloatingText("目标超出领地，仇恨转移!", tf.pos.x, tf.pos.y);
                    continue;
                }
            }
            ai.state = AIState::ReturnLeash;
            ai.returnLeashTicks = 0;
            ai.returnLeashStuckCount = 0;
            ai.clearThreat();
            cm.currentTarget = kInvalidEntity;
            showFloatingText("脱战回巢!", tf.pos.x, tf.pos.y);
            orderMoveTo(h, ai.homePos.x, ai.homePos.y);
            // Release any attacker locked onto this evading monster so heroes don't swing endlessly at an immune target.
            for (EntityHandle ah : liveHandlesSnapshot()) {
                entt::entity ae = resolveEntity(ah);
                if (ae == entt::null) continue;
                auto& acm = registry_.get<CombatComp>(ae);
                if (acm.currentTarget == h) acm.currentTarget = kInvalidEntity;
                auto& aord = registry_.get<OrderComp>(ae);
                if (aord.kind == OrderKind::AttackUnit && aord.targetUnit == h) {
                    aord.kind = OrderKind::Idle;
                    aord.targetUnit = kInvalidEntity;
                    aord.path.clear();
                }
            }
            continue;
        }

        if (ai.profile == AIProfile::SkirmisherFlee && ai.fleeHpRatio <= 0.0f) ai.fleeHpRatio = 0.3f;
        if (ai.fleeHpRatio > 0.0f && hpRatio <= ai.fleeHpRatio) {
            ai.state = AIState::Flee;
            Vec2 threatPos = ai.homePos;
            if (auto te = resolveEntity(ai.primaryThreatTarget); te != entt::null) {
                threatPos = registry_.get<TransformComp>(te).pos;
            }
            if (ord.kind != OrderKind::Move || ord.path.empty() || ord.pathIndex >= ord.path.size() ||
                tick_ >= ord.lastRepathTick + 18) {
                Vec2 fleeGoal = findSafeFleePoint(tf.pos, threatPos, 6.5f);
                orderMoveTo(h, fleeGoal.x, fleeGoal.y);
            }
            continue;
        }

        // Ground-zone awareness: hostile AoE pools are stepped out of instead of stood in.
        // Bosses hold their ground (tanking bosses do not walk out of player AoE).
        if (ai.dangerCooldownTicks <= 0 && ai.profile != AIProfile::BossCaster) {
            const auto* dch = registry_.try_get<ChannelingComp>(e);
            if (!(dch && dch->active)) {
                for (const auto& gz : groundZones_) {
                    if (gz.isHealZone || gz.damagePerPulse <= 0.0f) continue;
                    if (!alliance_.isEnemy(id.owner, gz.casterOwner)) continue;
                    const Vec2 away = tf.pos - gz.pos;
                    const float d = away.length();
                    if (d > gz.radius - 0.3f) continue;
                    const Vec2 dir = (d > 0.05f) ? (away / d) : Vec2{1.0f, 0.0f};
                    Vec2 goal = gz.pos + dir * (gz.radius + 1.2f);
                    if (!terrain_.isWorldWalkable(goal.x, goal.y)) goal = gz.pos + dir * (gz.radius + 2.6f);
                    if (!terrain_.isWorldWalkable(goal.x, goal.y)) continue;
                    ai.dangerCooldownTicks = 18;
                    if (ord.kind != OrderKind::Move || ord.path.empty() || ord.pathIndex >= ord.path.size() ||
                        Vec2::distanceSq(ord.goal, goal) > 1.0f) {
                        orderMoveTo(h, goal.x, goal.y);
                    }
                    break;
                }
            }
            if (ai.dangerCooldownTicks > 0) continue;
        }

        EntityHandle bestTarget = kInvalidEntity;
        float bestThreat = -1.0f;
        ai.threatTable.erase(std::remove_if(ai.threatTable.begin(), ai.threatTable.end(),
                                            [&](const ThreatEntry& te) { return !isUnitAlive(te.source); }),
                             ai.threatTable.end());
        float curPrimaryThreat = -1.0f;
        bool curPrimaryAlive = (ai.primaryThreatTarget.valid() && isUnitAlive(ai.primaryThreatTarget));
        for (const auto& te : ai.threatTable) {
            if (curPrimaryAlive && te.source == ai.primaryThreatTarget) curPrimaryThreat = te.threat;
            if (te.threat > bestThreat || (te.threat == bestThreat && te.source.index < bestTarget.index)) {
                bestThreat = te.threat;
                bestTarget = te.source;
            }
        }
        // WoW Threat OT Hysteresis: challenger must exceed current target's threat by 110% (melee) or 130% (ranged)
        if (curPrimaryAlive && curPrimaryThreat > 0.0f && bestTarget.valid() && bestTarget != ai.primaryThreatTarget) {
            entt::entity bte = resolveEntity(bestTarget);
            float candDist = (bte != entt::null) ? Vec2::distance(tf.pos, registry_.get<TransformComp>(bte).pos) : 10.0f;
            const float otMult = (candDist <= 3.5f) ? 1.10f : 1.30f;
            if (bestThreat < curPrimaryThreat * otMult) {
                bestTarget = ai.primaryThreatTarget;
            }
        }
        if (!bestTarget.valid()) {
            auto near = spatialGrid_.queryRadius(tf.pos, cm.acquireRange, -1);
            float bestD2 = 1e18f;
            for (EntityHandle ch : near) {
                entt::entity ce = resolveEntity(ch);
                if (ce == entt::null) continue;
                const auto& cid = registry_.get<UnitIdentityComp>(ce);
                if (cid.dead || !alliance_.isEnemy(id.owner, cid.owner)) continue;
                if (!isUnitVisibleTo(ch, id.owner)) continue;
                float d2 = Vec2::distanceSq(tf.pos, registry_.get<TransformComp>(ce).pos);
                if (d2 < bestD2) { bestD2 = d2; bestTarget = ch; }
            }
        }

        if (!bestTarget.valid()) {
            ai.openingCastStaggered = false;
            if (!ai.patrolWaypoints.empty()) {
                // Never patrol beyond leash range on leash-bound monsters, otherwise non-combat patrol loops into evade.
                const bool leashBound = (ai.profile == AIProfile::GuardLeash || ai.profile == AIProfile::BossCaster);
                if (leashBound && ai.leashRange > 0.0f) {
                    const float maxPatrolD2 = (ai.leashRange * 0.9f) * (ai.leashRange * 0.9f);
                    ai.patrolWaypoints.erase(std::remove_if(ai.patrolWaypoints.begin(), ai.patrolWaypoints.end(),
                        [&](const Vec2& p) { return Vec2::distanceSq(p, ai.homePos) > maxPatrolD2; }), ai.patrolWaypoints.end());
                    if (ai.patrolIdx >= ai.patrolWaypoints.size()) ai.patrolIdx = 0;
                }
            }
            if (!ai.patrolWaypoints.empty()) {
                ai.state = AIState::Patrol;
                Vec2 wp = ai.patrolWaypoints[ai.patrolIdx % ai.patrolWaypoints.size()];
                if (Vec2::distance(tf.pos, wp) < 0.9f) {
                    ai.patrolIdx = (ai.patrolIdx + 1) % ai.patrolWaypoints.size();
                    wp = ai.patrolWaypoints[ai.patrolIdx];
                }
                if (ord.kind != OrderKind::AttackMove || ord.path.empty() || ord.pathIndex >= ord.path.size() ||
                    Vec2::distanceSq(ord.goal, wp) > 1.0f) {
                    orderAttackMoveTo(h, wp.x, wp.y);
                }
            } else {
                ai.state = AIState::Idle;
            }
            continue;
        }

        ai.primaryThreatTarget = bestTarget;
        cm.currentTarget = bestTarget;
        Vec2 tPos = registry_.get<TransformComp>(resolveEntity(bestTarget)).pos;
        float dist = Vec2::distance(tf.pos, tPos);

        if (ai.profile == AIProfile::BossCaster) {
            auto& bossMeta = registry_.get_or_emplace<UnitInstanceMetaComp>(e);
            ++bossMeta.bossFightTicks;
            const auto* bossProto = bakedDb_.getUnit(id.protoIndex);
            const float enrageSec = bossProto ? bossProto->bossEnrageSec : 0.0f;
            const bool enrageTimerDue = enrageSec > 0.01f && !bossMeta.bossEnrageTimerDone &&
                bossMeta.bossFightTicks >= static_cast<int32_t>(enrageSec * kFixedTickHz);
            if (enrageTimerDue) bossMeta.bossEnrageTimerDone = true;
            if (!ai.enraged && (hpRatio < 0.5f || enrageTimerDue)) {
                ai.enraged = true;
                addBuff(h, "buff.base.war_drums", kBossEnrageDurationSec); // P1-2: lasts until reset, not 12s
                if (enrageTimerDue) showHudMessage("Boss 狂暴倒计时结束：狂暴!", 3.5f);
                showFloatingText("Boss 狂暴!", tf.pos.x, tf.pos.y);
            }
            const bool castBossSkill = tryCastMonsterAbility(h, e, bestTarget, dist, ai.enraged ? 30 : 45); // 1.5s GCD, 1.0s enraged
            if (!castBossSkill && ai.spellCooldownTicks <= 0 && dist <= 4.2f) {
                const auto& bossBl = registry_.get<BuffListComp>(e);
                const auto* bossCh = registry_.try_get<ChannelingComp>(e);
                const bool ccLocked = bossBl.isStunned() || bossBl.isSilenced() || bossBl.isPolymorphed();
                if (!ccLocked && !(bossCh && bossCh->active)) {
                    castAbilityAtPoint(h, "ability.base.thunder_clap", tf.pos.x, tf.pos.y, 1);
                    ai.spellCooldownTicks = ai.enraged ? 120 : 180;
                }
            }
        } else if (!id.isHero) {
            // Every monster (world elites, dungeon trash, creeps) auto-casts from its ability book,
            // both in the open world and inside dungeons, with pack opening cast stagger.
            applyPackOpeningStagger(h, ai, id, tf.pos);
            tryCastMonsterAbility(h, e, bestTarget, dist, 60); // 2s global monster cast interval
        }

        // Ranged monsters keep firing but give ground when an enemy crowds them.
        const bool rangedAttacker = (cm.projectileSpeed > 0.1f || cm.attackRange >= 4.0f);
        if (rangedAttacker && ai.profile != AIProfile::BossCaster && ai.kiteCooldownTicks <= 0 &&
            dist > 0.01f && dist < cm.attackRange * 0.55f) {
            const auto* kch = registry_.try_get<ChannelingComp>(e);
            if (!(kch && kch->active)) {
                const Vec2 away = tf.pos - tPos;
                const Vec2 dir = (away.lengthSq() > 1e-4f) ? away.normalized() : Vec2{1.0f, 0.0f};
                Vec2 goal = tf.pos + dir * (cm.attackRange * 0.75f);
                const bool leashBound = (ai.profile == AIProfile::GuardLeash || ai.profile == AIProfile::BossCaster);
                if ((!leashBound || Vec2::distance(goal, ai.homePos) <= ai.leashRange * 0.95f) &&
                    terrain_.isWorldWalkable(goal.x, goal.y)) {
                    ai.kiteCooldownTicks = 24;
                    ai.state = AIState::Combat;
                    orderMoveTo(h, goal.x, goal.y);
                    continue;
                }
            }
        }

        if (dist <= cm.attackRange) {
            ai.state = AIState::Combat;
        } else {
            ai.state = AIState::Chase;
            auto& ord = registry_.get<OrderComp>(e);
            // An exhausted path is only re-planned after a short cooldown: now that A* searches the whole dungeon,
            // an unreachable target must not trigger a full-map search every AI think.
            const bool pathExhausted = ord.path.empty() || ord.pathIndex >= ord.path.size();
            bool needRepath = (ord.kind != OrderKind::AttackMove && ord.kind != OrderKind::AttackUnit) ||
                              (pathExhausted && tick_ >= ord.lastRepathTick + 20) ||
                              ord.stuckTicks >= 12 ||
                              (tick_ >= ord.lastRepathTick + 12 && Vec2::distanceSq(ord.lastRepathGoal, tPos) > 1.0f);
            if (needRepath) {
                orderAttackMoveTo(h, tPos.x, tPos.y);
            }
        }
    }
}

void SimWorld::updateMovement() {
    // 1. Vertical Jump Physics (parabolic arc with gravity = 22.0 m/s^2 for all alive units)
    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.isStructure) continue;
        auto& tf = registry_.get<TransformComp>(e);
        if (tf.landStateTicks > 0) --tf.landStateTicks;
        if (tf.jumpZ > 0.0f || tf.jumpVelZ != 0.0f) {
            tf.jumpAirTime += kFixedDt;
            tf.jumpZ += tf.jumpVelZ * kFixedDt;
            tf.jumpVelZ -= 22.0f * kFixedDt;
            if (tf.jumpZ <= 0.0f) {
                tf.jumpZ = 0.0f;
                tf.jumpVelZ = 0.0f;
                tf.jumpAirTime = 0.0f;
                tf.landStateTicks = 8; // ~0.27s landing recovery window
                tf.airDrift = {0.0f, 0.0f};
            }
        }
    }

    // Build deterministic RVO2 agent list for collision-free multi-unit formation avoidance
    auto& agents = rvoAgentsScratch_;
    agents.clear();
    agents.reserve(liveHandles_.size());
    if (rvoAgentIdxBySlot_.size() < slots_.size()) {
        rvoAgentIdxBySlot_.assign(slots_.size(), -1);
    } else {
        std::fill(rvoAgentIdxBySlot_.begin(), rvoAgentIdxBySlot_.end(), -1);
    }

    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.isStructure) continue;
        const auto& bl = registry_.get<BuffListComp>(e);
        if (bl.isRooted() || bl.isStunned()) continue;
        if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) continue;

        auto& tf = registry_.get<TransformComp>(e);
        auto& ord = registry_.get<OrderComp>(e);
        auto& combat = registry_.get<CombatComp>(e);
        const auto& stats = registry_.get<StatsComp>(e);

        float speed = std::clamp(static_cast<float>(stats.moveSpeed.value()), 0.0f, StatsComp::kMaxMoveSpeedCap);
        Vec2 desiredVel{0.0f, 0.0f};
        bool engaged = false;
        EntityHandle chaseTarget = kInvalidEntity;
        if (ord.kind == OrderKind::DirectSteer) {
            if (ord.directSteerTimeoutTicks <= 0 || ord.directDir.lengthSq() < 1e-4f) {
                ord.kind = OrderKind::Idle;
                ord.directDir = {0.0f, 0.0f};
            } else {
                --ord.directSteerTimeoutTicks;
                desiredVel = ord.directDir.normalized() * (speed * ord.directSpeedMult);
                if (tf.jumpZ > 0.02f && tf.airDrift.lengthSq() > 0.5f) {
                    // Air control: keep 70% of the takeoff heading, live input only steers the rest
                    // (WoW jump momentum: no instant 180-degree reversal mid-air).
                    const Vec2 airMixed = tf.airDrift * 0.7f + ord.directDir.normalized() * 0.3f;
                    if (airMixed.lengthSq() > 1e-4f) desiredVel = airMixed.normalized() * (speed * ord.directSpeedMult);
                }
                if (ord.hasDirectFacing) {
                    tf.facing = ord.directFacing;
                } else {
                    tf.facing = std::atan2(ord.directDir.x, ord.directDir.y);
                }
            }
            if (h.index < rvoAgentIdxBySlot_.size()) rvoAgentIdxBySlot_[h.index] = static_cast<int32_t>(agents.size());
            agents.push_back({h, tf.pos, desiredVel, desiredVel, tf.radius, std::max(0.1f, speed)});
            continue;
        }
        if (ord.kind == OrderKind::AttackUnit && ord.targetUnit.valid()) {
            chaseTarget = ord.targetUnit;
        } else if (combat.currentTarget.valid() && ord.kind != OrderKind::Move) {
            chaseTarget = combat.currentTarget;
        }

        if (ord.kind == OrderKind::AttackInteractable) {
            const InteractableDef* inter = findInteractable(ord.targetInteractableId);
            if (!inter || inter->destroyed) {
                ord.kind = OrderKind::Idle;
                ord.targetInteractableId.clear();
            } else {
                float d = Vec2::distance(tf.pos, inter->pos);
                float reach = combat.attackRange + inter->radius + 0.50f;
                if (d <= reach) {
                    engaged = true;
                } else if (speed > 0.01f && ord.pathIndex >= ord.path.size() && d > 0.1f) {
                    Vec2 diff = inter->pos - tf.pos;
                    desiredVel = (diff / d) * speed;
                    tf.facing = TurnTowardAngle(tf.facing, std::atan2(diff.x, diff.y), kTurnRateRadPerSec * kFixedDt);
                }
            }
        } else if (chaseTarget.valid()) {
            entt::entity te = resolveEntity(chaseTarget);
            if (te != entt::null && !registry_.get<UnitIdentityComp>(te).dead) {
                Vec2 tPos = registry_.get<TransformComp>(te).pos;
                float d = Vec2::distance(tf.pos, tPos);
                if (d <= combat.attackRange) {
                    engaged = true;
                } else if (speed > 0.01f && ord.kind == OrderKind::AttackUnit) {
                    // Chase locked target with throttled & per-tick-budgeted A* pathfinding.
                    // Never re-run full-map A* every tick when the target is unreachable (empty path).
                    const bool pathEmpty = ord.path.empty();
                    const bool pathDone = !pathEmpty && ord.pathIndex >= ord.path.size();
                    const bool canRetryEmpty = pathEmpty && (tick_ >= ord.lastRepathTick + 15);
                    const bool periodicChaseRepath = (tick_ >= ord.lastRepathTick + 12 && Vec2::distanceSq(ord.lastRepathGoal, tPos) > 1.0f);
                    if (pathDone || canRetryEmpty || (periodicChaseRepath && tickAutoRepathBudget_ > 0)) {
                        if (!pathDone && !canRetryEmpty) --tickAutoRepathBudget_;
                        ord.goal = tPos;
                        ord.path = findUnitPath(tf.pos, tPos, true, id.movementType);
                        ord.pathIndex = 0;
                        ord.lastRepathTick = tick_;
                        ord.lastRepathGoal = tPos;
                        if (ord.path.empty()) {
                            ord.stuckTicks = static_cast<uint16_t>(std::min<int>(200, ord.stuckTicks + 15));
                            if (ord.stuckTicks >= 45) {
                                ord.kind = OrderKind::Idle;
                                ord.targetUnit = kInvalidEntity;
                                ord.stuckTicks = 0;
                                combat.currentTarget = kInvalidEntity;
                            }
                        }
                    }
                }
            }
        }

        bool hasPathOrder = (ord.kind == OrderKind::Move || ord.kind == OrderKind::AttackMove ||
                             ord.kind == OrderKind::AttackUnit || ord.kind == OrderKind::AttackInteractable ||
                             ord.kind == OrderKind::Patrol);
        bool persistentAttackOrder = (ord.kind == OrderKind::AttackUnit || ord.kind == OrderKind::AttackInteractable);
        // Patrol: when one leg finishes, immediately head for the next waypoint (looping forever).
        auto advancePatrol = [&]() {
            if (ord.kind != OrderKind::Patrol || ord.patrolPoints.empty()) return false;
            ord.patrolIndex = (ord.patrolIndex + 1) % ord.patrolPoints.size();
            ord.goal = ord.patrolPoints[ord.patrolIndex];
            ord.path = findUnitPath(tf.pos, ord.goal, true, id.movementType);
            ord.pathIndex = 0;
            ord.lastRepathTick = tick_;
            ord.lastRepathGoal = ord.goal;
            ord.stuckTicks = 0;
            return true;
        };
        if (!engaged && speed > 0.01f && hasPathOrder) {
            if (ord.pathIndex < ord.path.size()) {
                Vec2 wp = ord.path[ord.pathIndex];
                Vec2 diff = wp - tf.pos;
                float dist = diff.length();
                bool isLast = (ord.pathIndex + 1 >= ord.path.size());
                float arriveTol = isLast ? 0.42f : 0.68f;
                if (dist < arriveTol) {
                    ++ord.pathIndex;
                    ord.stuckTicks = 0;
                    if (ord.pathIndex >= ord.path.size() && !persistentAttackOrder) {
                        if (!advancePatrol()) ord.kind = OrderKind::Idle;
                    }
                } else {
                    desiredVel = (diff / dist) * speed;
                    tf.facing = TurnTowardAngle(tf.facing, std::atan2(diff.x, diff.y), kTurnRateRadPerSec * kFixedDt);
                }
            } else if (!persistentAttackOrder) {
                // Waypoints exhausted or initially empty: avoid triggering a 518K-tile full-map FlowField BFS
                // per single unit. Steer straight when line of sight is clear; otherwise try throttled A* once
                // and settle to Idle if the destination is unreachable or blocked.
                const std::vector<uint8_t>* dynForGoal =
                    (id.movementType != MovementType::Air &&
                     dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height()))
                    ? &dynamicObstacleGrid_ : nullptr;
                const bool goalWalkable = terrain_.isWorldWalkableEx(ord.goal.x, ord.goal.y, dynForGoal, id.movementType);
                const float distGoalSq = Vec2::distanceSq(tf.pos, ord.goal);
                if (!goalWalkable || distGoalSq <= 0.09f) {
                    if (!advancePatrol()) ord.kind = OrderKind::Idle;
                } else if (id.movementType != MovementType::Ground ||
                           terrain_.hasLineOfSight(tf.pos, ord.goal, dynForGoal, id.movementType)) {
                    const Vec2 dir = (ord.goal - tf.pos) / std::sqrt(distGoalSq);
                    desiredVel = dir * speed;
                    tf.facing = TurnTowardAngle(tf.facing, std::atan2(dir.x, dir.y), kTurnRateRadPerSec * kFixedDt);
                } else if (tick_ >= ord.lastRepathTick + 15 && tickAutoRepathBudget_ > 0) {
                    --tickAutoRepathBudget_;
                    ord.path = findUnitPath(tf.pos, ord.goal, true, id.movementType);
                    ord.pathIndex = 0;
                    ord.lastRepathTick = tick_;
                    ord.lastRepathGoal = ord.goal;
                    if (!ord.path.empty()) {
                        const Vec2 diff = ord.path[0] - tf.pos;
                        const float d0 = diff.length();
                        if (d0 > 1e-4f) {
                            desiredVel = (diff / d0) * speed;
                            tf.facing = TurnTowardAngle(tf.facing, std::atan2(diff.x, diff.y), kTurnRateRadPerSec * kFixedDt);
                        }
                    } else {
                        if (!advancePatrol()) ord.kind = OrderKind::Idle;
                    }
                }
                // If repath is temporarily throttled by cooldown or per-tick budget, keep the order alive
                // instead of prematurely dropping to Idle!
            }
        }

        if (h.index < rvoAgentIdxBySlot_.size()) rvoAgentIdxBySlot_[h.index] = static_cast<int32_t>(agents.size());
        agents.push_back({h, tf.pos, desiredVel, desiredVel, tf.radius, std::max(0.1f, speed)});
    }

    // Apply deterministic RVO2 local velocity avoidance per moving agent + anti-stuck recovery
    auto& nearby = rvoNearbyScratch_;
    for (std::size_t i = 0; i < agents.size(); ++i) {
        const auto& ag = agents[i];
        entt::entity e = resolveEntity(ag.handle);
        if (e == entt::null) continue;
        auto& tf = registry_.get<TransformComp>(e);
        auto& combat = registry_.get<CombatComp>(e);
        auto& ord = registry_.get<OrderComp>(e);

        Vec2 finalVel = ag.prefVel;
        const bool isDirect = (ord.kind == OrderKind::DirectSteer);
        if (ag.prefVel.lengthSq() > 1e-4f) {
            if (!isDirect) {
                nearby.clear();
                spatialGrid_.queryRadiusInto(ag.pos, 3.2f, -1, spatialQueryScratch_);
                for (EntityHandle nh : spatialQueryScratch_) {
                    if (nh == ag.handle) continue;
                    if (nh.index < rvoAgentIdxBySlot_.size()) {
                        const int32_t aIdx = rvoAgentIdxBySlot_[nh.index];
                        if (aIdx >= 0 && agents[static_cast<std::size_t>(aIdx)].handle == nh) {
                            nearby.push_back(agents[static_cast<std::size_t>(aIdx)]);
                        }
                    }
                }
                if (!nearby.empty()) {
                    finalVel = RvoAvoidance::ComputeSafeVelocity(ag, nearby, 0.85f);
                }
                // Windowed anti-stuck check: only clear stuckTicks when the unit makes real net progress (>= 0.35m)
                // away from its anchor, preventing 1-tick micro-wiggles from masking corner deadlocks.
                if (ord.stuckTicks == 0) {
                    ord.lastMovePos = tf.pos;
                    ord.stuckTicks = 1;
                } else if (Vec2::distanceSq(tf.pos, ord.lastMovePos) >= 0.35f * 0.35f) {
                    ord.lastMovePos = tf.pos;
                    ord.stuckTicks = 1;
                } else if (++ord.stuckTicks >= 15) {
                    const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
                    const bool inBlockedTile = (mv != MovementType::Air) &&
                                               !terrain_.isWorldWalkableEx(tf.pos.x, tf.pos.y, nullptr, mv);
                    if (inBlockedTile) {
                        Vec2 escapePt = terrain_.findNearestWalkable(tf.pos, 5, nullptr, mv);
                        if (ord.stuckTicks >= 30 && terrain_.isWorldWalkableEx(escapePt.x, escapePt.y, nullptr, mv)) {
                            tf.pos = escapePt;
                            ord.lastMovePos = tf.pos;
                            ord.stuckTicks = 0;
                            finalVel = {0.0f, 0.0f};
                        } else {
                            Vec2 toEsc = escapePt - tf.pos;
                            float el = toEsc.length();
                            if (el > 1e-4f) finalVel = (toEsc / el) * ag.maxSpeed;
                        }
                    } else {
                        // Stage 1 (tick 15 / 30): replan with UNSMOOTHED tile-center A* so the path stays centered
                        // in corridors and stops grazing wall/doodad corners.
                        bool replanned = false;
                        if ((ord.stuckTicks == 15 || ord.stuckTicks == 30) && tickAutoRepathBudget_ > 0) {
                            --tickAutoRepathBudget_;
                            auto freshPath = findUnitPath(tf.pos, ord.goal, false, mv);
                            if (!freshPath.empty()) {
                                ord.path = std::move(freshPath);
                                ord.pathIndex = 0;
                                while (ord.pathIndex + 1 < ord.path.size() &&
                                       Vec2::distanceSq(tf.pos, ord.path[ord.pathIndex]) < 0.55f * 0.55f) {
                                    ++ord.pathIndex;
                                }
                                replanned = true;
                            } else if (ord.stuckTicks >= 30) {
                                // Proven unreachable goal: release the order so AI can pick a reachable target.
                                ord.kind = OrderKind::Idle;
                                ord.targetUnit = kInvalidEntity;
                                ord.path.clear();
                                ord.pathIndex = 0;
                                ord.stuckTicks = 0;
                                ord.lastMovePos = tf.pos;
                                finalVel = {0.0f, 0.0f};
                            }
                            ord.lastRepathTick = tick_;
                            ord.lastRepathGoal = ord.goal;
                        }

                        if (ord.kind != OrderKind::Idle) {
                            if (ord.stuckTicks >= 45 && mv != MovementType::Air) {
                                // Stage 3 (1.5s trapped within 0.35m): nudge cleanly onto the nearest open same-cliff
                                // tile center toward the active waypoint so corner pockets can never deadlock.
                                Vec2 targetHint = (ord.pathIndex < ord.path.size()) ? ord.path[ord.pathIndex] : ord.goal;
                                const float ts = std::max(0.01f, terrain_.tileSize());
                                const int32_t curTx = std::clamp(static_cast<int32_t>(std::floor(tf.pos.x / ts)), 0, terrain_.width() - 1);
                                const int32_t curTy = std::clamp(static_cast<int32_t>(std::floor(tf.pos.y / ts)), 0, terrain_.height() - 1);
                                const uint8_t curCliff = terrain_.cliffAt(curTx, curTy);
                                Vec2 bestTile = tf.pos;
                                float bestScore = -1e9f;
                                const Vec2 prefDir = (Vec2::distanceSq(targetHint, tf.pos) > 1e-4f)
                                    ? (targetHint - tf.pos).normalized() : Vec2{1.0f, 0.0f};
                                for (int32_t dy = -2; dy <= 2; ++dy) {
                                    for (int32_t dx = -2; dx <= 2; ++dx) {
                                        if (dx == 0 && dy == 0) continue;
                                        const int32_t nx = curTx + dx, ny = curTy + dy;
                                        if (!terrain_.inBounds(nx, ny) || terrain_.cliffAt(nx, ny) != curCliff) continue;
                                        if (!terrain_.isTileWalkableEx(nx, ny, nullptr, mv)) continue;
                                        const Vec2 c{(nx + 0.5f) * ts, (ny + 0.5f) * ts};
                                        const float dCur = Vec2::distance(c, tf.pos);
                                        if (dCur < 0.45f || dCur > 2.2f) continue;
                                        int openNb = 0;
                                        if (terrain_.inBounds(nx + 1, ny) && terrain_.isTileWalkableEx(nx + 1, ny, nullptr, mv)) ++openNb;
                                        if (terrain_.inBounds(nx - 1, ny) && terrain_.isTileWalkableEx(nx - 1, ny, nullptr, mv)) ++openNb;
                                        if (terrain_.inBounds(nx, ny + 1) && terrain_.isTileWalkableEx(nx, ny + 1, nullptr, mv)) ++openNb;
                                        if (terrain_.inBounds(nx, ny - 1) && terrain_.isTileWalkableEx(nx, ny - 1, nullptr, mv)) ++openNb;
                                        const float align = Vec2::dot((c - tf.pos) / dCur, prefDir);
                                        const float sc = static_cast<float>(openNb) * 1.5f + align * 2.0f - dCur * 0.4f;
                                        if (sc > bestScore) {
                                            bestScore = sc;
                                            bestTile = c;
                                        }
                                    }
                                }
                                if (bestScore > -1e8f) {
                                    tf.pos = bestTile;
                                    ord.lastMovePos = tf.pos;
                                    ord.stuckTicks = 0;
                                    auto freshPath = findUnitPath(tf.pos, ord.goal, false, mv);
                                    if (!freshPath.empty()) {
                                        ord.path = std::move(freshPath);
                                        ord.pathIndex = 0;
                                    }
                                    finalVel = {0.0f, 0.0f};
                                } else {
                                    ord.stuckTicks = 12;
                                }
                            } else if ((replanned || ord.stuckTicks < 24) && ord.pathIndex < ord.path.size()) {
                                // Follow the unsmoothed tile-center route cleanly around the corner.
                                const Vec2 toWp = ord.path[ord.pathIndex] - tf.pos;
                                const float wl = toWp.length();
                                if (wl > 1e-4f) finalVel = (toWp / wl) * ag.maxSpeed;
                            } else {
                                // Stage 2 (ticks 24..44): sustained walkable tangent escape (commits 16 ticks per side).
                                Vec2 perp{-ag.prefVel.y, ag.prefVel.x};
                                float pl = perp.length();
                                if (pl > 1e-4f) {
                                    Vec2 uPerp = perp / pl;
                                    const bool aOk = terrain_.isWorldWalkableEx(tf.pos.x + uPerp.x * 0.85f, tf.pos.y + uPerp.y * 0.85f, nullptr, mv) &&
                                                     terrain_.isWorldWalkableEx(tf.pos.x + uPerp.x * 1.40f, tf.pos.y + uPerp.y * 1.40f, nullptr, mv);
                                    const bool bOk = terrain_.isWorldWalkableEx(tf.pos.x - uPerp.x * 0.85f, tf.pos.y - uPerp.y * 0.85f, nullptr, mv) &&
                                                     terrain_.isWorldWalkableEx(tf.pos.x - uPerp.x * 1.40f, tf.pos.y - uPerp.y * 1.40f, nullptr, mv);
                                    if (!aOk && bOk) uPerp = -uPerp;
                                    else if (aOk && bOk && ((ord.stuckTicks / 16) & 1) != 0) uPerp = -uPerp;
                                    finalVel = uPerp * (ag.maxSpeed * 0.85f);
                                }
                            }
                        }
                    }
                }
            } else {
                ord.stuckTicks = 0;
                ord.lastMovePos = tf.pos;
            }
        } else {
            ord.stuckTicks = 0;
            ord.lastMovePos = tf.pos;
        }

        Vec2 totalMove = finalVel * kFixedDt;
        if (totalMove.lengthSq() > 1e-8f) {
            const MovementType mv = registry_.get<UnitIdentityComp>(e).movementType;
            if (isDirect) {
                // WoW-style responsive wall-sliding against unwalkable terrain/cliffs
                Vec2 nextP = clampToPlayable({std::clamp(tf.pos.x + totalMove.x, 0.5f, terrain_.worldWidth() - 0.5f),
                                              std::clamp(tf.pos.y + totalMove.y, 0.5f, terrain_.worldHeight() - 0.5f)});
                if (terrain_.isWorldWalkableEx(nextP.x, nextP.y, nullptr, mv)) {
                    tf.pos = nextP;
                } else {
                    Vec2 slideX = clampToPlayable({std::clamp(tf.pos.x + totalMove.x, 0.5f, terrain_.worldWidth() - 0.5f), tf.pos.y});
                    Vec2 slideY = clampToPlayable({tf.pos.x, std::clamp(tf.pos.y + totalMove.y, 0.5f, terrain_.worldHeight() - 0.5f)});
                    if (terrain_.isWorldWalkableEx(slideX.x, slideX.y, nullptr, mv)) tf.pos = slideX;
                    else if (terrain_.isWorldWalkableEx(slideY.x, slideY.y, nullptr, mv)) tf.pos = slideY;
                }
            } else if (mv != MovementType::Air) {
                // Prevent RVO / anti-stuck sidesteps from pushing ground units onto dungeon walls or cliff ledges.
                Vec2 nextP{std::clamp(tf.pos.x + totalMove.x, 0.5f, terrain_.worldWidth() - 0.5f),
                           std::clamp(tf.pos.y + totalMove.y, 0.5f, terrain_.worldHeight() - 0.5f)};
                const int32_t curTx = std::clamp(static_cast<int32_t>(std::floor(tf.pos.x / terrain_.tileSize())), 0, terrain_.width() - 1);
                const int32_t curTy = std::clamp(static_cast<int32_t>(std::floor(tf.pos.y / terrain_.tileSize())), 0, terrain_.height() - 1);
                const int32_t nxtTx = std::clamp(static_cast<int32_t>(std::floor(nextP.x / terrain_.tileSize())), 0, terrain_.width() - 1);
                const int32_t nxtTy = std::clamp(static_cast<int32_t>(std::floor(nextP.y / terrain_.tileSize())), 0, terrain_.height() - 1);
                const uint8_t curCliff = terrain_.cliffAt(curTx, curTy);
                const bool curWalk = terrain_.isTileWalkableEx(curTx, curTy, nullptr, mv);
                auto allowStep = [&](Vec2 p) -> bool {
                    const int32_t px = std::clamp(static_cast<int32_t>(std::floor(p.x / terrain_.tileSize())), 0, terrain_.width() - 1);
                    const int32_t py = std::clamp(static_cast<int32_t>(std::floor(p.y / terrain_.tileSize())), 0, terrain_.height() - 1);
                    if (terrain_.cliffAt(px, py) != curCliff) return false;
                    return !curWalk || terrain_.isTileWalkableEx(px, py, nullptr, mv);
                };
                if ((nxtTx == curTx && nxtTy == curTy) || allowStep(nextP)) {
                    tf.pos = nextP;
                } else {
                    Vec2 slideX{nextP.x, tf.pos.y};
                    Vec2 slideY{tf.pos.x, nextP.y};
                    if (allowStep(slideX)) tf.pos = slideX;
                    else if (allowStep(slideY)) tf.pos = slideY;
                }
            } else {
                tf.pos += totalMove;
            }
            if (combat.attackAnimTicks <= 0 && combat.castAnimTicks <= 0) {
                combat.anim = AnimState::Move;
                combat.animPhase += kFixedDt * (finalVel.length() * 2.15f);
            }
        } else if (combat.attackAnimTicks <= 0 && combat.castAnimTicks <= 0) {
            combat.anim = AnimState::Idle;
            combat.animPhase += kFixedDt * 2.2f;
        }

        // Independent locomotion state: lower body keeps moving even while `combat.anim` is Attack/Cast.
        AnimState prevLoco = combat.locomotion;
        AnimState nextLoco = AnimState::Idle;
        const bool airborne = (tf.jumpZ > 0.02f || tf.jumpVelZ > 0.05f);
        const bool landingWindow = (tf.landStateTicks > 0) && !airborne;
        if (airborne) {
            nextLoco = (tf.jumpAirTime < 0.18f || tf.jumpVelZ > 0.6f) ? AnimState::Jump : AnimState::Fall;
        } else if (landingWindow && totalMove.lengthSq() <= 1e-6f) {
            nextLoco = AnimState::Land;
        } else if (totalMove.lengthSq() > 1e-6f || (isDirect && ord.directDir.lengthSq() > 1e-6f)) {
            const Vec2 moveDir = (totalMove.lengthSq() > 1e-8f) ? totalMove.normalized() : ord.directDir.normalized();
            // rotateY(f) maps model local (x,z) to world (c*x + s*z, -s*x + c*z).
            // With camera behind hero facing (sin f, cos f), camera right (D key) is (-cos f, sin f)
            // and A key (strafe left) is (+cos f, -sin f), which corresponds to model local +X.
            const Vec2 fwd{std::sin(tf.facing), std::cos(tf.facing)};
            const float fwdDot = moveDir.x * fwd.x + moveDir.y * fwd.y;
            const float strafeLeftDot = moveDir.x * std::cos(tf.facing) - moveDir.y * std::sin(tf.facing);
            if (fwdDot < -0.45f) nextLoco = AnimState::Backpedal;
            else if (std::abs(strafeLeftDot) > 0.65f) {
                nextLoco = (strafeLeftDot > 0.0f) ? AnimState::Strafe_L : AnimState::Strafe_R;
            } else {
                nextLoco = AnimState::Move;
            }
        }
        if (nextLoco != prevLoco) {
            combat.locomotion = nextLoco;
            combat.landAgeSec = (nextLoco == AnimState::Land) ? std::max(0.0f, (8 - tf.landStateTicks) * kFixedDt) : 0.0f;
            combat.locomotionPhase = (nextLoco == AnimState::Land) ? combat.landAgeSec : 0.0f;
        } else {
            combat.locomotionPhase += kFixedDt;
            if (nextLoco == AnimState::Jump) {
                combat.locomotionPhase = std::min(0.22f, combat.locomotionPhase);
            } else if (nextLoco == AnimState::Land) {
                combat.landAgeSec += kFixedDt;
                combat.locomotionPhase = std::min(0.28f, combat.landAgeSec);
            }
        }
    }
}

void SimWorld::updateCollisionsAndPickups() {
    // Build dynamic rigid-body list for deterministic CollisionSystem solver (reusing scratch buffers)
    auto& bodies = collisionBodiesScratch_;
    bodies.clear();
    bodies.reserve(liveHandles_.size());
    auto& pickupHeroes = pickupHeroScratch_;
    pickupHeroes.clear();
    const bool hasGroundItems = !groundItems_.empty();

    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const auto& st = registry_.get<StatsComp>(e);

        if (hasGroundItems && id.isHero &&
            (!id.isCompanion || isHeroAutoAIEnabled(id.owner)) &&
            isAutoPickupEnabled(id.owner)) {
            pickupHeroes.push_back(h);
        }

        DynamicBody b;
        b.handle = h;
        b.pos = tf.pos;
        b.radius = tf.radius;
        b.invMass = id.isStructure ? 0.0f : (1.0f / std::max(0.1f, st.mass));
        if (id.isStructure) {
            b.layer = kLayerStructure;
            b.mask = kLayerAllSolid;
        } else if (id.movementType == MovementType::Air) {
            b.layer = kLayerAirUnit;
            b.mask = kLayerAirUnit;
        } else {
            b.layer = kLayerGroundUnit;
            b.mask = kLayerAllSolid;
        }
        bodies.push_back(b);
    }

    auto contacts = collisionSystem_.solveBodies(bodies, terrain_, 3);
    lastTickCollisionCount_ = static_cast<uint32_t>(contacts.size());

    // Write back resolved non-penetrating positions & check Region triggers
    for (const auto& b : bodies) {
        entt::entity e = resolveEntity(b.handle);
        if (e == entt::null) continue;
        auto& tf = registry_.get<TransformComp>(e);
        if (Vec2::distanceSq(tf.pos, b.pos) > 1e-10f) {
            tf.pos = b.pos;
        }
        updateRegions(e, b.handle, tf.pos, registry_.get<RegionTrackerComp>(e));
    }

    // Trigger collision: Heroes auto-pickup nearby Ground Items (O(G * H_heroes) instead of O(G * N_all))!
    if (!pickupHeroes.empty()) {
        for (auto it = groundItems_.begin(); it != groundItems_.end();) {
            bool picked = false;
            for (EntityHandle h : pickupHeroes) {
                entt::entity e = resolveEntity(h);
                if (e == entt::null) continue;
                const auto& uid = registry_.get<UnitIdentityComp>(e);
                if (uid.dead) continue;
                const auto& tf = registry_.get<TransformComp>(e);
                float pickR = tf.radius + it->pickupRadius;
                if (Vec2::distanceSq(tf.pos, it->pos) <= pickR * pickR) {
                    bool anyGiven = false;
                    while (it->stackCount > 0 && giveGroundItemStack(h, *it) > 0) {
                        anyGiven = true;
                    }
                    if (anyGiven) {
                        if (const auto* ip = bakedDb_.getItemById(ProtoId(it->itemId))) {
                            showFloatingText("拾取: " + bakedDb_.stringTable().lookup(ip->nameKey), it->pos.x, it->pos.y);
                        }
                        picked = (it->stackCount <= 0);
                        break;
                    } else if (tick_ % 60 == 0) {
                        showFloatingText("背包已满!", it->pos.x, it->pos.y);
                    }
                }
            }
            if (picked) it = groundItems_.erase(it);
            else ++it;
        }
    }
}

void SimWorld::rebuildSpatialGrid() {
    spatialGrid_.clear();
    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || registry_.get<UnitIdentityComp>(e).dead) continue;
        spatialGrid_.insert(h, registry_.get<TransformComp>(e).pos, registry_.get<UnitIdentityComp>(e).owner);
    }
}

void SimWorld::startAttackAnim(CombatComp& combat, float attackPointSec, float attackIntervalSec, bool crit) {
    // attack_point is the damage frame; author the swing so the strike lands at ~35% of its length.
    const float windupSec = std::max(attackPointSec, 0.08f);
    float totalSec = std::clamp(windupSec / 0.35f, 0.45f, 1.35f);
    if (crit) totalSec *= 1.12f; // crit swings read heavier
    totalSec = std::min(totalSec, std::max(windupSec + 0.10f, attackIntervalSec * 1.15f));
    combat.attackAnimTotalTicks = std::max(1, static_cast<int32_t>(std::lround(totalSec * kFixedTickHz)));
    combat.attackAnimTicks = combat.attackAnimTotalTicks;
    combat.attackAnimCrit = crit;
    combat.anim = crit ? AnimState::AttackCrit : AnimState::Attack;
    combat.animPhase = 0.0f;
}

void SimWorld::updateCombat() {
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        if (registry_.all_of<TotemComp>(e)) continue; // Shaman totems never auto-attack or move
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.owner == 0) continue;
        const auto& bl = registry_.get<BuffListComp>(e);
        auto& tf = registry_.get<TransformComp>(e);
        auto& combat = registry_.get<CombatComp>(e);
        auto& ord = registry_.get<OrderComp>(e);
        const auto& stats = registry_.get<StatsComp>(e);

        // Cooldowns keep ticking while stunned/disarmed; otherwise they freeze forever.
        if (combat.cooldownTicks > 0) --combat.cooldownTicks;
        if (combat.offHandCooldownTicks > 0) --combat.offHandCooldownTicks;

        if (bl.isPolymorphed() || bl.isStunned() || bl.isDisarmed()) {
            combat.windupTicks = 0;
            combat.windupTarget = kInvalidEntity;
            combat.windupInteractableId.clear();
            continue;
        }

        auto resolveBasicProjProto = [&](std::string& outProtoId, DamageSchool& outSchool) {
            const auto* uProto = bakedDb_.getUnit(id.protoIndex);
            outProtoId = "projectile.base.arrow";
            outSchool = DamageSchool::Physical;
            if (uProto) {
                if (uProto->idStr.find("frost") != std::string::npos || uProto->modelKind == "frost_tower") {
                    outProtoId = "projectile.base.frost_bolt";
                    outSchool = DamageSchool::Frost;
                } else if (uProto->modelKind == "mage") {
                    outProtoId = "projectile.base.fireball";
                    outSchool = DamageSchool::Fire;
                } else if (uProto->modelKind == "warlock") {
                    outProtoId = "projectile.base.shadow_orb";
                    outSchool = DamageSchool::Shadow;
                }
            }
        };

        // Resolves a landed basic attack: projectile launch for ranged units, instant hit for melee.
        auto applyBasicAttack = [&](EntityHandle target, float dmg, bool preResolved = false, MeleeOutcome outcome = MeleeOutcome::Hit, bool isCrit = false) {
            entt::entity te2 = resolveEntity(target);
            if (te2 == entt::null || registry_.get<UnitIdentityComp>(te2).dead) return;
            Vec2 targetPos = registry_.get<TransformComp>(te2).pos;
            const bool resolvedCrit = isCrit || (preResolved && outcome == MeleeOutcome::Crit);
            if (combat.projectileSpeed > 0.1f) {
                std::string projProtoId;
                DamageSchool projSchool = DamageSchool::Physical;
                resolveBasicProjProto(projProtoId, projSchool);
                spawnProjectileFromProto(projProtoId, h, target, targetPos, dmg, projSchool, true);
                if (!projectiles_.empty()) {
                    projectiles_.back().speed = combat.projectileSpeed;
                    projectiles_.back().isCrit = resolvedCrit;
                    if (id.isStructure && projProtoId == "projectile.base.arrow") {
                        projectiles_.back().color = Color4{0.4f, 0.85f, 1.0f, 1.0f};
                    }
                }
            } else {
                uint32_t attackerProtoIdx = id.protoIndex;
                dealDamageEx(h, target, dmg, stats.damageType, true, DamageSchool::Physical, true, false, preResolved, outcome, resolvedCrit);
                triggerWeaponEnchantOnHit(h, target);
                triggerWeaponRunesOnHit(h, target);
                if (const auto* uProto = bakedDb_.getUnit(attackerProtoIdx); uProto && !uProto->sfxAttack.empty()) {
                    const std::string atkSound = (!uProto->voiceSet.empty() && (tick_ & 3u) == 0)
                        ? ("voice." + uProto->voiceSet + ".attack") : uProto->sfxAttack;
                    playSoundProto(atkSound, targetPos.x, targetPos.y);
                }
            }
        };

        auto applyBasicAttackInteractable = [&](const std::string& interId, float dmg) {
            const InteractableDef* inter = findInteractable(interId);
            if (!inter || inter->destroyed) return;
            Vec2 targetPos = inter->pos;
            if (combat.projectileSpeed > 0.1f) {
                std::string projProtoId;
                DamageSchool projSchool = DamageSchool::Physical;
                resolveBasicProjProto(projProtoId, projSchool);
                spawnProjectileFromProto(projProtoId, h, kInvalidEntity, targetPos, dmg, projSchool, true);
                if (!projectiles_.empty()) {
                    projectiles_.back().targetInteractableId = interId;
                    projectiles_.back().speed = combat.projectileSpeed;
                    if (id.isStructure && projProtoId == "projectile.base.arrow") {
                        projectiles_.back().color = Color4{0.4f, 0.85f, 1.0f, 1.0f};
                    }
                }
            } else {
                uint32_t attackerProtoIdx = id.protoIndex;
                damageInteractable(interId, dmg, h);
                if (const auto* uProto = bakedDb_.getUnit(attackerProtoIdx); uProto && !uProto->sfxAttack.empty()) {
                    const std::string atkSound = (!uProto->voiceSet.empty() && (tick_ & 3u) == 0)
                        ? ("voice." + uProto->voiceSet + ".attack") : uProto->sfxAttack;
                    playSoundProto(atkSound, targetPos.x, targetPos.y);
                }
            }
        };

        if (ord.kind == OrderKind::Move && !bl.tauntTarget().valid()) {
            combat.currentTarget = kInvalidEntity;
            combat.windupTicks = 0;
            combat.windupTarget = kInvalidEntity;
            combat.windupInteractableId.clear();
            continue;
        }

        // Attack windup (前摇): damage point lands when windupTicks reaches 0.
        if (combat.windupTicks > 0) {
            --combat.windupTicks;
            if (combat.windupTicks == 0) {
                if (!combat.windupInteractableId.empty()) {
                    std::string wi = std::move(combat.windupInteractableId);
                    combat.windupInteractableId.clear();
                    const InteractableDef* inter = findInteractable(wi);
                    bool hitOk = inter && !inter->destroyed &&
                                 Vec2::distance(tf.pos, inter->pos) <= combat.attackRange + inter->radius + 1.1f;
                    if (hitOk) {
                        applyBasicAttackInteractable(wi, combat.windupDamage);
                    } else {
                        combat.cooldownTicks = 0;
                    }
                } else {
                    EntityHandle wh = combat.windupTarget;
                    combat.windupTarget = kInvalidEntity;
                    entt::entity we = resolveEntity(wh);
                    bool hitOk = we != entt::null && !registry_.get<UnitIdentityComp>(we).dead;
                    if (hitOk) {
                        // Small leeway keeps hits landing on targets nudged by collision.
                        hitOk = Vec2::distance(tf.pos, registry_.get<TransformComp>(we).pos) <= combat.attackRange + 0.75f;
                    }
                    if (hitOk) {
                        Vec2 tp = registry_.get<TransformComp>(we).pos;
                        if (combat.windupPreResolved) {
                            if (combat.windupOutcome == MeleeOutcome::Miss) {
                                showFloatingText("未命中!", tp.x, tp.y);
                            } else if (combat.windupOutcome == MeleeOutcome::Dodge) {
                                showFloatingText("闪避!", tp.x, tp.y);
                            } else if (combat.windupOutcome == MeleeOutcome::Parry) {
                                showFloatingText("招架!", tp.x, tp.y);
                            } else {
                                applyBasicAttack(wh, combat.windupDamage, true, combat.windupOutcome,
                                                 combat.windupOutcome == MeleeOutcome::Crit);
                            }
                        } else if (combat.windupMiss) {
                            showFloatingText("未命中!", tp.x, tp.y);
                        } else {
                            applyBasicAttack(wh, combat.windupDamage, false, MeleeOutcome::Hit, combat.windupCrit);
                        }
                    } else {
                        combat.cooldownTicks = 0; // target died or escaped before the damage point
                    }
                }
                combat.windupDamage = 0.0f;
                combat.windupCrit = false;
                combat.windupMiss = false;
                combat.windupPreResolved = false;
                combat.windupOutcome = MeleeOutcome::Hit;
            }
        }

        // (Cooldowns are decremented at the top of the loop, before the stun/disarm check.)

        // Taunt overrides target immediately!
        if (EntityHandle tnt = bl.tauntTarget(); tnt.valid() && isUnitAlive(tnt)) {
            combat.currentTarget = tnt;
        }

        // Locked attack-destructible order (right-click gate / chest / ancient tree / powder barrel)
        if (ord.kind == OrderKind::AttackInteractable && !bl.tauntTarget().valid()) {
            const InteractableDef* inter = findInteractable(ord.targetInteractableId);
            if (!inter || inter->destroyed) {
                ord.kind = OrderKind::Idle;
                ord.targetInteractableId.clear();
            } else {
                Vec2 targetPos = inter->pos;
                float dist = Vec2::distance(tf.pos, targetPos);
                Vec2 toTarget = targetPos - tf.pos;
                if (toTarget.lengthSq() > 1e-6f) {
                    tf.facing = TurnTowardAngle(tf.facing, std::atan2(toTarget.x, toTarget.y), kTurnRateRadPerSec * kFixedDt);
                }
                float reach = combat.attackRange + inter->radius + 0.55f;
                if (dist <= reach && combat.cooldownTicks <= 0 && combat.windupTicks == 0) {
                    float minD = stats.effectiveMinDamage();
                    float maxD = stats.effectiveMaxDamage();
                    float dmg = (maxD > minD + 0.01f) ? rng_.nextRange(minD, maxD) : minD;
                    bool crit = false;
                    float critP = static_cast<float>(std::clamp(stats.critChance.value(), 0.0, 0.65));
                    if (critP > 0.0f && rng_.nextFloat01() < critP) {
                        dmg *= static_cast<float>(std::clamp(stats.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult));
                        crit = true;
                    }
                    const auto* attackerProto = bakedDb_.getUnit(id.protoIndex);
                    const float attackPointSec = attackerProto ? std::max(0.0f, attackerProto->attackPoint) : 0.0f;
                    const int32_t windupTicks = std::max(0, static_cast<int32_t>(std::lround(attackPointSec * kFixedTickHz)));
                    float cdSec = stats.effectiveAttackInterval();
                    combat.cooldownTicks = std::max(1, static_cast<int32_t>(std::lround(cdSec * kFixedTickHz)));
                    if (windupTicks > 0) {
                        combat.cooldownTicks = std::max(combat.cooldownTicks, windupTicks);
                        combat.windupTicks = windupTicks;
                        combat.windupDamage = dmg;
                        combat.windupTarget = kInvalidEntity;
                        combat.windupInteractableId = ord.targetInteractableId;
                        combat.windupCrit = crit;
                    } else {
                        applyBasicAttackInteractable(ord.targetInteractableId, dmg);
                    }
                    startAttackAnim(combat, attackPointSec, cdSec, crit);
                }
                continue;
            }
        }

        // Locked single-target attack order: keep chasing/focusing target until it dies or evades!
        if (ord.kind == OrderKind::AttackUnit) {
            entt::entity oe = resolveEntity(ord.targetUnit);
            const auto* oai = (oe != entt::null) ? registry_.try_get<MonsterAIComp>(oe) : nullptr;
            if (oe != entt::null && !registry_.get<UnitIdentityComp>(oe).dead &&
                (!oai || oai->state != AIState::ReturnLeash) &&
                alliance_.isEnemy(id.owner, registry_.get<UnitIdentityComp>(oe).owner)) {
                combat.currentTarget = ord.targetUnit;
            } else {
                ord.kind = OrderKind::Idle;
                ord.targetUnit = kInvalidEntity;
            }
        }

        entt::entity te = resolveEntity(combat.currentTarget);
        bool lockedTarget = (ord.kind == OrderKind::AttackUnit && ord.targetUnit == combat.currentTarget);
        const auto* tai = (te != entt::null) ? registry_.try_get<MonsterAIComp>(te) : nullptr;
        if (te == entt::null || registry_.get<UnitIdentityComp>(te).dead ||
            (tai && tai->state == AIState::ReturnLeash) ||
            !isUnitVisibleTo(combat.currentTarget, id.owner) ||
            (!lockedTarget && Vec2::distance(tf.pos, registry_.get<TransformComp>(te).pos) > combat.acquireRange * 1.35f)) {
            combat.currentTarget = kInvalidEntity;
            te = entt::null;
        }

        if (te == entt::null && ord.holdPosition) continue;

        if (te == entt::null) {
            auto candidates = spatialGrid_.queryRadius(tf.pos, combat.acquireRange, -1);
            float bestDistSq = 1e18f;
            EntityHandle bestHandle = kInvalidEntity;
            for (EntityHandle ch : candidates) {
                if (ch == h) continue;
                entt::entity ce = resolveEntity(ch);
                if (ce == entt::null) continue;
                const auto& cid = registry_.get<UnitIdentityComp>(ce);
                if (cid.dead || !alliance_.isEnemy(id.owner, cid.owner)) continue;
                if (const auto* cai = registry_.try_get<MonsterAIComp>(ce); cai && cai->state == AIState::ReturnLeash) continue;
                if (!isUnitVisibleTo(ch, id.owner)) continue;
                float d2 = Vec2::distanceSq(tf.pos, registry_.get<TransformComp>(ce).pos);
                if (d2 < bestDistSq - 1e-5f) {
                    bestDistSq = d2;
                    bestHandle = ch;
                }
            }
            combat.currentTarget = bestHandle;
            te = resolveEntity(bestHandle);
        }

        if (te == entt::null) continue;

        Vec2 targetPos = registry_.get<TransformComp>(te).pos;
        float dist = Vec2::distance(tf.pos, targetPos);
        Vec2 toTarget = targetPos - tf.pos;
        if (toTarget.lengthSq() > 1e-6f) {
            tf.facing = TurnTowardAngle(tf.facing, std::atan2(toTarget.x, toTarget.y), kTurnRateRadPerSec * kFixedDt);
        }

        if (dist <= combat.attackRange) {
            const bool meleeOnly = (combat.projectileSpeed <= 0.1f);
            // P0-5 / P2-1: 隔墙/障碍既不能挥砍也不能远程普攻 —— 近战与远程弹道都需要视线（施法技能走同一 LoS 规则）
            if (!hasCombatLineOfSight(tf.pos, targetPos, id.movementType)) {
                const auto& ord = registry_.get<OrderComp>(e);
                if (tick_ >= ord.lastRepathTick + 24) orderAttackUnit(h, combat.currentTarget);
                continue;
            }
            const auto& defTf = registry_.get<TransformComp>(te);
            const auto& defStats = registry_.get<StatsComp>(te);
            const auto& defId = registry_.get<UnitIdentityComp>(te);
            int32_t atkLvl = id.unitLevel;
            if (const auto* ap = registry_.try_get<HeroProgressComp>(e)) atkLvl = ap->level;
            int32_t defLvl = defId.unitLevel;
            if (const auto* dp = registry_.try_get<HeroProgressComp>(te)) defLvl = dp->level;
            const int32_t lvlDiff = atkLvl - defLvl; // >0 attacker higher, <0 defender higher
            const bool fromBehind = meleeOnly && IsAttackFromBehind(tf.pos, defTf.pos, defTf.facing);
            const float defDodgeP = static_cast<float>(std::clamp(defStats.dodgeChance.value(), 0.0, 0.75));
            const float defParryP = static_cast<float>(std::clamp(defStats.parryChance.value(), 0.0, 0.50));
            const float defBlockP = (defStats.blockValue.value() > 0.0)
                ? static_cast<float>(std::clamp(defStats.blockChance.value(), 0.0, 0.85))
                : 0.0f;
            // WoW Glancing Blow: player melee hitting targets >= 3 levels higher (40% glancing chance)
            const float glancingP = (meleeOnly && id.isHero && lvlDiff <= -3) ? 0.40f : 0.0f;
            // WoW Crushing Blow: NPC/monster attackers >= 3 levels higher hitting targets in melee
            const float crushingP = (meleeOnly && !id.isHero && lvlDiff >= 3)
                ? std::clamp(0.15f + static_cast<float>(lvlDiff - 3) * 0.05f, 0.15f, 0.50f)
                : 0.0f;

            // Off-hand independent swing (dual wield): single-roll melee attack table!
            if (meleeOnly && stats.dualWielding && combat.offHandCooldownTicks <= 0 &&
                combat.windupTicks == 0 && combat.cooldownTicks <= std::max(0, static_cast<int32_t>(kFixedTickHz * 0.2f))) {
                float ohAps = stats.effectiveOffHandAttacksPerSecond();
                combat.offHandCooldownTicks = std::max(1, static_cast<int32_t>(std::lround((1.0f / ohAps) * kFixedTickHz)));
                float ohMissP = stats.offHandMissChance();
                float ohDodgeP = defDodgeP;
                float ohParryP = defParryP;
                float ohCritP = static_cast<float>(std::clamp(stats.critChance.value(), 0.0, 0.65));
                if (id.isHero) {
                    const WeaponType ohWt = (stats.offHandWeaponType != WeaponType::None) ? stats.offHandWeaponType : stats.mainHandWeaponType;
                    const int32_t ohSkill = getWeaponSkill(h, ohWt);
                    float wsMiss = 0.0f, wsDodge = 0.0f, wsParry = 0.0f, wsCrit = 0.0f;
                    ComputeWeaponSkillTableAdjust(ohSkill, defLvl * 5, wsMiss, wsDodge, wsParry, wsCrit);
                    ohMissP = std::clamp(ohMissP + std::max(0.0f, wsMiss - static_cast<float>(stats.hitChance.value()) * 0.5f), 0.0f, 0.55f);
                    ohDodgeP = std::clamp(ohDodgeP + wsDodge, 0.0f, 0.75f);
                    ohParryP = std::clamp(ohParryP + wsParry, 0.0f, 0.50f);
                    ohCritP = std::clamp(ohCritP + wsCrit, 0.0f, 0.65f);
                    tryGainWeaponSkillOnAttack(e, h, ohWt, defLvl);
                } else if (-lvlDiff >= 3) {
                    float lvlMiss = std::clamp(static_cast<float>(-lvlDiff - 2) * 0.04f, 0.0f, 0.25f);
                    ohMissP = std::clamp(ohMissP + std::max(0.0f, lvlMiss - static_cast<float>(stats.hitChance.value()) * 0.5f), 0.0f, 0.55f);
                }
                const MeleeOutcome ohOut = RollMeleeAttackTable(ohMissP, ohDodgeP, ohParryP, glancingP,
                                                                defBlockP, ohCritP, crushingP, fromBehind, rng_.nextFloat01());
                if (ohOut == MeleeOutcome::Miss) {
                    showFloatingText("副手未命中!", targetPos.x, targetPos.y);
                } else if (ohOut == MeleeOutcome::Dodge) {
                    showFloatingText("闪避!", targetPos.x, targetPos.y);
                } else if (ohOut == MeleeOutcome::Parry) {
                    showFloatingText("招架!", targetPos.x, targetPos.y);
                } else {
                    float ohMinD = stats.effectiveOffHandMinDamage();
                    float ohMaxD = stats.effectiveOffHandMaxDamage();
                    float ohDmg = (ohMaxD > ohMinD + 0.01f) ? rng_.nextRange(ohMinD, ohMaxD) : ohMinD;
                    if (ohOut == MeleeOutcome::Crit) {
                        ohDmg *= static_cast<float>(std::clamp(stats.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult));
                    }
                    dealDamageEx(h, combat.currentTarget, ohDmg, stats.damageType, true, DamageSchool::Physical, true, false, true, ohOut);
                    triggerWeaponEnchantOnHit(h, combat.currentTarget);
                    triggerWeaponRunesOnHit(h, combat.currentTarget);
                }
            }
            if (combat.cooldownTicks <= 0 && combat.windupTicks == 0) {
                float minD = stats.effectiveMinDamage();
                float maxD = stats.effectiveMaxDamage();
                float dmg = (maxD > minD + 0.01f) ? rng_.nextRange(minD, maxD) : minD;

                const auto* attackerProto = bakedDb_.getUnit(id.protoIndex);
                float mhMissP = meleeOnly ? stats.mainHandMissChance() : 0.0f;
                float mhDodgeP = defDodgeP;
                float mhParryP = defParryP;
                float critP = static_cast<float>(std::clamp(stats.critChance.value(), 0.0, 0.65));
                if (id.isHero) {
                    const int32_t mhSkill = getWeaponSkill(h, stats.mainHandWeaponType);
                    float wsMiss = 0.0f, wsDodge = 0.0f, wsParry = 0.0f, wsCrit = 0.0f;
                    ComputeWeaponSkillTableAdjust(mhSkill, defLvl * 5, wsMiss, wsDodge, wsParry, wsCrit);
                    mhMissP = std::clamp(mhMissP + std::max(0.0f, wsMiss - static_cast<float>(stats.hitChance.value()) * 0.5f), 0.0f, 0.45f);
                    mhDodgeP = std::clamp(mhDodgeP + wsDodge, 0.0f, 0.75f);
                    mhParryP = std::clamp(mhParryP + wsParry, 0.0f, 0.50f);
                    critP = std::clamp(critP + wsCrit, 0.0f, 0.65f);
                    tryGainWeaponSkillOnAttack(e, h, stats.mainHandWeaponType, defLvl);
                } else if (-lvlDiff >= 3) {
                    float lvlMiss = std::clamp(static_cast<float>(-lvlDiff - 2) * 0.04f, 0.0f, 0.25f);
                    mhMissP = std::clamp(mhMissP + std::max(0.0f, lvlMiss - static_cast<float>(stats.hitChance.value()) * 0.5f), 0.0f, 0.45f);
                }

                bool crit = false;
                bool mainMissed = false;
                bool preResolved = false;
                MeleeOutcome mhOutcome = MeleeOutcome::Hit;
                if (meleeOnly) {
                    preResolved = true;
                    mhOutcome = RollMeleeAttackTable(mhMissP, mhDodgeP, mhParryP, glancingP,
                                                     defBlockP, critP, crushingP, fromBehind, rng_.nextFloat01());
                    if (mhOutcome == MeleeOutcome::Crit) {
                        dmg *= static_cast<float>(std::clamp(stats.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult));
                        crit = true;
                    }
                    mainMissed = (mhOutcome == MeleeOutcome::Miss);
                } else {
                    if (critP > 0.0f && rng_.nextFloat01() < critP) {
                        dmg *= static_cast<float>(std::clamp(stats.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult));
                        crit = true;
                    }
                    mainMissed = (mhMissP > 0.0f) && (rng_.nextFloat01() < mhMissP);
                }

                const float attackPointSec = attackerProto ? std::max(0.0f, attackerProto->attackPoint) : 0.0f;
                const int32_t windupTicks = std::max(0, static_cast<int32_t>(std::lround(attackPointSec * kFixedTickHz)));

                float cdSec = stats.effectiveAttackInterval();
                combat.cooldownTicks = std::max(1, static_cast<int32_t>(std::lround(cdSec * kFixedTickHz)));
                if (windupTicks > 0) {
                    combat.cooldownTicks = std::max(combat.cooldownTicks, windupTicks);
                    combat.windupTicks = windupTicks;
                    combat.windupDamage = dmg;
                    combat.windupTarget = combat.currentTarget;
                    combat.windupCrit = crit;
                    combat.windupMiss = mainMissed;
                    combat.windupPreResolved = preResolved;
                    combat.windupOutcome = mhOutcome;
                } else {
                    if (preResolved) {
                        if (mhOutcome == MeleeOutcome::Miss) showFloatingText("未命中!", targetPos.x, targetPos.y);
                        else if (mhOutcome == MeleeOutcome::Dodge) showFloatingText("闪避!", targetPos.x, targetPos.y);
                        else if (mhOutcome == MeleeOutcome::Parry) showFloatingText("招架!", targetPos.x, targetPos.y);
                        else {
                            applyBasicAttack(combat.currentTarget, dmg, true, mhOutcome, mhOutcome == MeleeOutcome::Crit);
                        }
                    } else if (mainMissed) {
                        showFloatingText("未命中!", targetPos.x, targetPos.y);
                    } else {
                        applyBasicAttack(combat.currentTarget, dmg, false, MeleeOutcome::Hit, crit);
                    }
                }
                startAttackAnim(combat, attackPointSec, cdSec, crit);
            }
        }
    }
}

void SimWorld::updateProjectiles() {
    std::vector<ProjectileEntity> processing;
    processing.swap(projectiles_);
    std::vector<ProjectileEntity> survivors;
    survivors.reserve(processing.size());

    for (auto& proj : processing) {
        entt::entity te = resolveEntity(proj.target);
        float targetRadius = 0.45f;
        if (proj.homing && te != entt::null && !registry_.get<UnitIdentityComp>(te).dead) {
            const auto& ttf = registry_.get<TransformComp>(te);
            proj.lastTargetPos = ttf.pos;
            targetRadius = ttf.radius;
        } else if (!proj.targetInteractableId.empty()) {
            if (const InteractableDef* inter = findInteractable(proj.targetInteractableId); inter && !inter->destroyed) {
                proj.lastTargetPos = inter->pos;
                targetRadius = std::max(0.45f, inter->radius);
            }
        }
        Vec2 prevPos = proj.pos;
        Vec2 diff = proj.lastTargetPos - proj.pos;
        float dist = diff.length();
        float step = proj.speed * kFixedDt;
        Vec2 nextPos = (dist <= step || dist < 1e-4f) ? proj.lastTargetPos : (proj.pos + (diff / dist) * step);
        proj.traveledDistance += Vec2::distance(prevPos, nextPos);

        DamageType dt = (proj.school == DamageSchool::Physical) ? DamageType::Normal : DamageType::Magic;
        int32_t srcOwner = getUnitOwner(proj.source);
        auto alreadyPierced = [&](EntityHandle eh) {
            uint64_t pk = eh.pack();
            return std::find(proj.piercedHandles.begin(), proj.piercedHandles.end(), pk) != proj.piercedHandles.end();
        };
        // P1 物理技能弹道（瞄准射击、穿刺射击等）：命中时按远程物理黄色命中表判定（只可未命中，不可躲闪/招架/格挡）
        const bool physicalAbilityProj = (!proj.isBasicAttack && proj.school == DamageSchool::Physical);
        auto physicalAbilityProjLanded = [&](EntityHandle tgt, const Vec2& atPos) -> bool {
            if (!physicalAbilityProj) return true;
            const MeleeOutcome out = RollSpecialAttackOutcome(proj.source, tgt, true);
            if (out == MeleeOutcome::Miss) {
                showFloatingText("未命中!", atPos.x, atPos.y);
                return false;
            }
            return true;
        };
        // 物理技能弹道已自行结算命中表，不再让 dealDamageEx 重复掷格挡；普攻弹道保留原有 闪避/格挡 掷骰
        const bool projHitCanBlock = (proj.school == DamageSchool::Physical) && proj.isBasicAttack;

        // Piercing & non-homing skillshot intermediate collision sweep along [prevPos, nextPos]
        bool terminatedMidFlight = false;
        // v49: Sight-blocking pillars/walls intercept non-piercing projectiles mid-flight.
        if (proj.pierceRemaining <= 0 && proj.traveledDistance > 0.6f) {
            for (const auto& inter : interactables_) {
                if (!inter.blocksSight || inter.destroyed || !inter.active) continue;
                if (!proj.targetInteractableId.empty() && inter.id == proj.targetInteractableId) continue;
                const float r = std::max(0.45f, inter.radius);
                float hitT = 1.0f;
                if (CollisionSystem::SweepSegmentCircle(prevPos, nextPos, inter.pos, r + proj.collisionRadius * 0.5f, hitT)) {
                    const Vec2 hitPos = prevPos + (nextPos - prevPos) * hitT;
                    if (!proj.impactVfx.empty()) {
                        playSpellVfx(proj.impactVfx, hitPos.x, hitPos.y, static_cast<int32_t>(proj.school), 1.4f);
                    }
                    terminatedMidFlight = true;
                    break;
                }
            }
        }
        if (terminatedMidFlight) continue;
        if (proj.pierceRemaining > 0 || !proj.homing) {
            float segSearchR = Vec2::distance(prevPos, nextPos) + proj.collisionRadius + 1.5f;
            Vec2 segMid = (prevPos + nextPos) * 0.5f;
            auto candidates = getUnitsInRange(segMid.x, segMid.y, segSearchR, -1);
            for (EntityHandle ch : candidates) {
                if (ch == proj.source || alreadyPierced(ch)) continue;
                if (!alliance_.isEnemy(srcOwner, getUnitOwner(ch))) continue;
                if (proj.homing && ch == proj.target) continue; // Handled on primary arrival below
                entt::entity ce = resolveEntity(ch);
                if (ce == entt::null || registry_.get<UnitIdentityComp>(ce).dead) continue;
                const auto& ctf = registry_.get<TransformComp>(ce);
                float hitT = 1.0f;
                if (CollisionSystem::SweepSegmentCircle(prevPos, nextPos, ctf.pos, ctf.radius + proj.collisionRadius, hitT)) {
                    Vec2 hitPos = ctf.pos;
                    if (!physicalAbilityProjLanded(ch, hitPos)) {
                        proj.piercedHandles.push_back(ch.pack());
                        continue; // 未命中：弹道继续飞行
                    }
                    dealDamageEx(proj.source, ch, proj.damage, dt, projHitCanBlock, proj.school, proj.isBasicAttack, false, false, MeleeOutcome::Hit, proj.isCrit);
                    if (!proj.applyBuffId.empty()) {
                        addBuffFromSource(proj.source, ch, proj.applyBuffId, proj.buffDuration > 0.0f ? proj.buffDuration : 3.5f);
                    }
                    proj.piercedHandles.push_back(ch.pack());
                    if (!proj.sfxImpact.empty()) playSoundProto(proj.sfxImpact, hitPos.x, hitPos.y);
                    if (proj.pierceRemaining > 0) {
                        --proj.pierceRemaining;
                    } else if (!proj.homing) {
                        proj.lastTargetPos = hitPos;
                        if (proj.aoeRadius > 0.6f) {
                            auto splash = getUnitsInRange(hitPos.x, hitPos.y, proj.aoeRadius, -1);
                            for (EntityHandle sh : splash) {
                                if (sh == ch || !alliance_.isEnemy(srcOwner, getUnitOwner(sh))) continue;
                                if (entt::entity she = resolveEntity(sh); she != entt::null &&
                                    !physicalAbilityProjLanded(sh, registry_.get<TransformComp>(she).pos)) continue;
                                dealDamageEx(proj.source, sh, proj.damage * 0.75f, dt, projHitCanBlock, proj.school, false, false, false, MeleeOutcome::Hit, proj.isCrit);
                                if (!proj.applyBuffId.empty()) {
                                    addBuffFromSource(proj.source, sh, proj.applyBuffId, proj.buffDuration > 0.0f ? proj.buffDuration : 3.5f);
                                }
                            }
                            damageInteractablesInRange(hitPos, proj.aoeRadius, proj.damage * 0.75f, proj.source);
                        }
                        if (!proj.impactVfx.empty()) {
                            playSpellVfx(proj.impactVfx, hitPos.x, hitPos.y, static_cast<int32_t>(proj.school), std::max(2.5f, proj.aoeRadius));
                        }
                        terminatedMidFlight = true;
                        break;
                    }
                }
            }
        }
        if (terminatedMidFlight) continue;

        float hitT = 1.0f;
        bool hit = (dist <= step) ||
                   (proj.homing && CollisionSystem::SweepSegmentCircle(prevPos, nextPos, proj.lastTargetPos, targetRadius + proj.collisionRadius, hitT));
        if (hit) {
            bool primaryHit = false;
            entt::entity teNow = resolveEntity(proj.target);
            if (teNow != entt::null && !registry_.get<UnitIdentityComp>(teNow).dead && !alreadyPierced(proj.target)) {
                const bool primaryLanded = physicalAbilityProjLanded(proj.target, registry_.get<TransformComp>(teNow).pos);
                if (primaryLanded) {
                    dealDamageEx(proj.source, proj.target, proj.damage, dt, projHitCanBlock, proj.school, proj.isBasicAttack, false, false, MeleeOutcome::Hit, proj.isCrit);
                    if (proj.isBasicAttack) {
                        triggerWeaponEnchantOnHit(proj.source, proj.target);
                        triggerWeaponRunesOnHit(proj.source, proj.target);
                    }
                    if (!proj.applyBuffId.empty()) {
                        addBuffFromSource(proj.source, proj.target, proj.applyBuffId, proj.buffDuration > 0.0f ? proj.buffDuration : 3.5f);
                    }
                    primaryHit = true;
                }
            }
            if (!proj.targetInteractableId.empty()) {
                damageInteractable(proj.targetInteractableId, proj.damage, proj.source);
                primaryHit = true;
            }
            if (proj.aoeRadius > 0.6f) {
                auto splash = getUnitsInRange(proj.lastTargetPos.x, proj.lastTargetPos.y, proj.aoeRadius, -1);
                for (EntityHandle sh : splash) {
                    if (sh == proj.target) continue;
                    if (!alliance_.isEnemy(srcOwner, getUnitOwner(sh))) continue;
                    if (entt::entity she = resolveEntity(sh); she != entt::null &&
                        !physicalAbilityProjLanded(sh, registry_.get<TransformComp>(she).pos)) continue;
                    dealDamageEx(proj.source, sh, proj.damage * 0.75f, dt, projHitCanBlock, proj.school, false, false, false, MeleeOutcome::Hit, proj.isCrit);
                    if (!proj.applyBuffId.empty()) {
                        addBuffFromSource(proj.source, sh, proj.applyBuffId, proj.buffDuration > 0.0f ? proj.buffDuration : 3.5f);
                    }
                }
                damageInteractablesInRange(proj.lastTargetPos, proj.aoeRadius, proj.damage * 0.75f, proj.source, proj.targetInteractableId);
            }
            if (primaryHit && proj.lifestealRatio > 0.0f) {
                if (auto se = resolveEntity(proj.source); se != entt::null) {
                    auto& sst = registry_.get<StatsComp>(se);
                    float healAmt = proj.damage * proj.lifestealRatio;
                    sst.hp = std::min(static_cast<float>(sst.maxHp.value()), sst.hp + healAmt);
                    auto sp = registry_.get<TransformComp>(se).pos;
                    showFloatingText(std::format("+{:.0f} 暗影吸取", healAmt), sp.x, sp.y);
                }
            }
            if (!proj.impactVfx.empty()) {
                playSpellVfx(proj.impactVfx, proj.lastTargetPos.x, proj.lastTargetPos.y,
                             static_cast<int32_t>(proj.school), std::max(2.5f, proj.aoeRadius));
            }
            if (!proj.sfxImpact.empty()) {
                playSoundProto(proj.sfxImpact, proj.lastTargetPos.x, proj.lastTargetPos.y);
            }
        } else {
            proj.pos = nextPos;
            survivors.push_back(std::move(proj));
        }
    }

    // Preserve any newly spawned projectiles emitted during hit callbacks
    if (!projectiles_.empty()) {
        for (auto& newlySpawned : projectiles_) survivors.push_back(std::move(newlySpawned));
    }
    projectiles_.swap(survivors);
}

void SimWorld::finalizeDeadUnits() {
    // Age existing corpses first, dropping decayed ones.
    for (auto it = corpses_.begin(); it != corpses_.end();) {
        if (--it->decayTicks <= 0) it = corpses_.erase(it);
        else ++it;
    }

    std::vector<EntityHandle> toDestroy;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead) continue;
        // Leave a corpse that lingers for corpse_decay seconds before removal.
        const auto* proto = (id.protoIndex < bakedDb_.units().size()) ? &bakedDb_.units()[id.protoIndex] : nullptr;
        const float decaySec = proto ? std::max(0.0f, proto->corpseDecay) : 30.0f;
        const int32_t decayTicks = std::max(0, static_cast<int32_t>(std::lround(decaySec * kFixedTickHz)));
        if (decayTicks > 0) {
            const auto& tf = registry_.get<TransformComp>(e);
            CorpseRecord rec;
            rec.sourceHandle = h;
            rec.protoId = id.protoId;
            rec.owner = id.owner;
            rec.pos = tf.pos;
            rec.facing = tf.facing;
            rec.decayTicks = decayTicks;
            rec.maxDecayTicks = decayTicks;
            rec.isHero = id.isHero;
            corpses_.push_back(std::move(rec));
        }
        toDestroy.push_back(h);
    }
    for (EntityHandle h : toDestroy) {
        removeUnit(h);
    }
}

void SimWorld::updateFogOfWar() {
    const int32_t w = terrain_.width();
    const int32_t h = terrain_.height();
    const std::size_t total = static_cast<std::size_t>(w * h);
    const bool revealAll = isCheatRevealMap();
    const float nightMul = clock_.sightMultiplier();

    // Compute a deterministic hash of all active vision sources: when no vision provider moved or
    // changed sight range, the fog grid bytes are identical so we skip both decay/paint and 518KB copy.
    uint64_t visHash = 14695981039346656037ULL;
    auto mixVis = [&visHash](uint64_t v) { visHash ^= v; visHash *= 1099511628211ULL; };
    mixVis(static_cast<uint64_t>(w));
    mixVis(static_cast<uint64_t>(h));
    mixVis(static_cast<uint64_t>(fogViewerPlayer_));
    mixVis(revealAll ? 1ULL : 0ULL);
    mixVis(static_cast<uint64_t>(std::llround(nightMul * 100.0f)));
    if (!revealAll) {
        for (EntityHandle uh : liveHandles_) {
            entt::entity e = resolveEntity(uh);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !alliance_.sharesVision(fogViewerPlayer_, id.owner)) continue;
            const auto& tf = registry_.get<TransformComp>(e);
            mixVis(static_cast<uint64_t>(std::llround(tf.pos.x * 16.0f)));
            mixVis(static_cast<uint64_t>(std::llround(tf.pos.y * 16.0f)));
            mixVis(static_cast<uint64_t>(std::llround(registry_.get<StatsComp>(e).sightRange * 16.0f)));
        }
    }
    if (hasFogVisionHash_ && visHash == lastFogVisionHash_ && fogOfWar_.size() == total && publishedFogGrid_) {
        return;
    }
    lastFogVisionHash_ = visHash;
    hasFogVisionHash_ = true;

    if (fogOfWar_.size() != total) {
        fogOfWar_.assign(total, 64);
        fogVisibleTiles_.clear();
    }
    if (revealAll) {
        std::fill(fogOfWar_.begin(), fogOfWar_.end(), static_cast<uint8_t>(255));
        fogVisibleTiles_.clear();
        ++fogRevision_;
        publishedFogGrid_ = std::make_shared<std::vector<uint8_t>>(fogOfWar_);
        return;
    }
    // Only decay previously-visible tiles (O(visible) instead of O(W*H) on 720x720 maps!)
    for (int32_t idx : fogVisibleTiles_) {
        if (idx >= 0 && static_cast<std::size_t>(idx) < total && fogOfWar_[static_cast<std::size_t>(idx)] == 255) {
            fogOfWar_[static_cast<std::size_t>(idx)] = 128;
        }
    }
    fogVisibleTiles_.clear();
    for (EntityHandle uh : liveHandles_) {
        entt::entity e = resolveEntity(uh);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !alliance_.sharesVision(fogViewerPlayer_, id.owner)) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        float r = registry_.get<StatsComp>(e).sightRange * nightMul;
        float r2 = r * r;
        int32_t minX = std::max(0, static_cast<int32_t>(std::floor(tf.pos.x - r)));
        int32_t maxX = std::min(w - 1, static_cast<int32_t>(std::ceil(tf.pos.x + r)));
        int32_t minY = std::max(0, static_cast<int32_t>(std::floor(tf.pos.y - r)));
        int32_t maxY = std::min(h - 1, static_cast<int32_t>(std::ceil(tf.pos.y + r)));
        for (int32_t y = minY; y <= maxY; ++y) {
            for (int32_t x = minX; x <= maxX; ++x) {
                float dx = (x + 0.5f) - tf.pos.x;
                float dy = (y + 0.5f) - tf.pos.y;
                if (dx * dx + dy * dy <= r2) {
                    int32_t idx = y * w + x;
                    if (fogOfWar_[static_cast<std::size_t>(idx)] != 255) {
                        fogOfWar_[static_cast<std::size_t>(idx)] = 255;
                        fogVisibleTiles_.push_back(idx);
                    }
                }
            }
        }
    }
    ++fogRevision_;
    publishedFogGrid_ = std::make_shared<std::vector<uint8_t>>(fogOfWar_);
}

bool SimWorld::stepTick() {
    if (!started_) startGame();
    if (vm_.isPaused()) return false;

    struct InTickGuard {
        bool& flag;
        ~InTickGuard() { flag = false; }
    } tickGuard{inStepTick_};
    inStepTick_ = true;
    tickAutoRepathBudget_ = 16;

    if (playbackMode_) {
        while (playbackCursor_ < recordedReplay_.commands.size() &&
               recordedReplay_.commands[playbackCursor_].tick <= tick_) {
            executeCommand(recordedReplay_.commands[playbackCursor_++]);
        }
    } else if (!pendingCommands_.empty()) {
        std::vector<SimCommand> future;
        for (auto& cmd : pendingCommands_) {
            if (cmd.tick <= tick_) executeCommand(cmd);
            else future.push_back(std::move(cmd));
        }
        pendingCommands_ = std::move(future);
    }

    drainDeferredEvents();
    if (!vm_.tickScheduler(tick_)) {
        // Paused mid-tick (debugger): publish once and leave the tick incomplete.
        auto slot = snapshotBuffer_.acquireWriteSlot();
        buildSnapshotInto(*slot);
        snapshotBuffer_.publish(std::move(slot));
        return false;
    }

    rebuildSpatialGrid();
    rebuildDynamicObstacles();
    updateRegenAndCooldowns();
    updateShopsAndRevivals();
    updateWorkersAndProduction();
    updateChannelingAurasAndSummons();
    updateTotems();
    updateInteractablesAndCamps();
    updateCreepUpgrades();
    updateWavesAndAiPlayers();
    updateHeroAutoAI();
    updateCompanionHeroAI();
    updateDungeonAffixes();
    updatePartySizeScaling(); // P1: 怪物血量/伤害按存活英雄数自动平衡（英雄增减、死亡复活、进出副本即时重算）
    updateWorldClockAndBgm();
    updateCinematicState();
    updateBuffs();
    updateMountState(); // v37: mount summon cast progress (after buffs, before movement)
    updateMonsterAI();
    updateMovement();
    updateCollisionsAndPickups(); // Hard circle-circle & circle-AABB collision solver + item pickups!
    updateHeroTeleportSync();
    rebuildSpatialGrid();
    updateCombat();
    updateProjectiles();

    drainDeferredEvents();
    finalizeDeadUnits();
    updatePvpSystems();
    updateVictoryCondition();

    if (tick_ % 300 == 0 && !procCooldowns_.empty()) {
        for (auto it = procCooldowns_.begin(); it != procCooldowns_.end();) {
            if (it->second <= tick_) it = procCooldowns_.erase(it);
            else ++it;
        }
    }

    updateCustomUiBindings();
    updateFogOfWar();
    {
        auto slot = snapshotBuffer_.acquireWriteSlot();
        buildSnapshotInto(*slot);
        snapshotBuffer_.publish(std::move(slot));
    }
    pendingVisualEvents_.clear();

    ++tick_;
    return true;
}

uint64_t SimWorld::computeWorldHash() const noexcept {
    uint64_t h = 14695981039346656037ULL;
    auto mix = [&](uint64_t v) {
        h ^= v;
        h *= 1099511628211ULL;
    };

    mix(tick_);
    mix(rng_.stateHash());
    mix(procRng_.stateHash());
    mix(lootAffixRng_.stateHash());
    {
        std::vector<std::pair<uint64_t, uint64_t>> activeProcCds;
        for (const auto& kv : procCooldowns_) {
            if (kv.second > tick_) activeProcCds.push_back(kv);
        }
        std::sort(activeProcCds.begin(), activeProcCds.end());
        for (const auto& kv : activeProcCds) { mix(kv.first); mix(kv.second); }
    }
    for (int32_t sc : playerScores_) mix(static_cast<uint64_t>(sc));
    for (int32_t g : playerGold_) mix(static_cast<uint64_t>(g));
    for (int32_t l : playerLumber_) mix(static_cast<uint64_t>(l));
    for (int32_t k : playerKeystoneLevel_) mix(static_cast<uint64_t>(k));
    mix(static_cast<uint64_t>(keystoneOwner_));
    // v37: Reputation / Mount / Glyph state (ordered containers -> deterministic)
    auto mixString = [&](const std::string& s) {
        uint64_t sh = 14695981039346656037ULL;
        for (unsigned char ch : s) {
            sh ^= static_cast<uint64_t>(ch);
            sh *= 1099511628211ULL;
        }
        mix(sh);
    };
    for (int32_t p = 1; p <= 8; ++p) {
        mix(static_cast<uint64_t>(playerHandicapPct_[static_cast<std::size_t>(p)]));
        mixString(playerRace_[static_cast<std::size_t>(p)]);
    }
    for (int32_t pi = 0; pi < 8; ++pi) {
        const auto& rep = playerReputation_[static_cast<std::size_t>(pi)];
        mix(static_cast<uint64_t>(rep.size()));
        for (const auto& [fid, val] : rep) {
            mixString(fid);
            mix(static_cast<uint64_t>(static_cast<int64_t>(val)));
        }
        const auto& mounts = playerMounts_[static_cast<std::size_t>(pi)];
        mix(static_cast<uint64_t>(mounts.size()));
        for (const auto& mid : mounts) mixString(mid);
        mixString(selectedMountByPlayer_[static_cast<std::size_t>(pi)]);
    }

    mix(static_cast<uint64_t>(liveHandles_.size()));
    for (EntityHandle uh : liveHandles_) {
        entt::entity e = resolveEntity(uh);
        if (e == entt::null) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const auto& id = registry_.get<UnitIdentityComp>(e);
        const auto& st = registry_.get<StatsComp>(e);
        mix(uh.pack());
        mix(id.protoId.value);
        mix(static_cast<uint64_t>(id.owner));
        mix(static_cast<uint64_t>(std::llround(tf.pos.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(tf.pos.y * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(tf.jumpZ * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(st.hp * 100.0)));
        mix(static_cast<uint64_t>(std::llround(st.mana * 100.0)));
        mix(static_cast<uint64_t>(st.soulShards));
        mix(static_cast<uint64_t>(registry_.get<CombatComp>(e).windupTicks));
        // Cooldowns & orders: a desync here would otherwise go unnoticed until much later.
        const auto& combat = registry_.get<CombatComp>(e);
        mix(static_cast<uint64_t>(combat.cooldownTicks));
        mix(static_cast<uint64_t>(combat.offHandCooldownTicks));
        mix(static_cast<uint64_t>(st.gcdTicks));
        mix(st.lastPvpCombatTick);
        mix(static_cast<uint64_t>(st.pvpTrinketCooldownTicks));
        mix(static_cast<uint64_t>(st.pvpCcImmuneTicks));
        mix(static_cast<uint64_t>(st.pvpShadowSightTicks));
        mix(static_cast<uint64_t>(id.dead ? 1u : 0u));
        mix(static_cast<uint64_t>(id.isCompanion ? 1u : 0u));
        mix(static_cast<uint64_t>(id.companionStance));
        const auto& ord = registry_.get<OrderComp>(e);
        mix(static_cast<uint64_t>(ord.kind));
        mix(static_cast<uint64_t>(std::llround(ord.goal.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(ord.goal.y * 1000.0)));
        mix(ord.targetUnit.pack());
        const auto& bl = registry_.get<BuffListComp>(e);
        mix(static_cast<uint64_t>(bl.active.size()));
        for (const auto& b : bl.active) {
            mix(b.buffId.value);
            mix(static_cast<uint64_t>(b.remainingTicks));
            mix(static_cast<uint64_t>(b.stacks));
            mix(static_cast<uint64_t>(b.instanceId));
        }
        if (const auto* book = registry_.try_get<AbilityBookComp>(e)) {
            for (const auto& sl : book->slots) {
                mix(static_cast<uint64_t>(sl.cooldownTicks));
            }
        }
        if (const auto* tc = registry_.try_get<TotemComp>(e)) {
            mix(static_cast<uint64_t>(tc->remainingTicks));
            mix(static_cast<uint64_t>(tc->ticksUntilNextPulse));
            mixString(tc->element);
        }
        // v37: mounted / summoning state
        if (const auto* mc = registry_.try_get<MountComp>(e)) {
            mixString(mc->mountId);
            mixString(mc->pendingMountId);
            mix(static_cast<uint64_t>(mc->castRemainTicks));
        }
        // v37: inscribed glyphs
        if (const auto* gc = registry_.try_get<GlyphComp>(e)) {
            for (const auto& g : gc->majorSlots) mixString(g);
            for (const auto& g : gc->minorSlots) mixString(g);
        }
        // v39: weapon skills
        if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
            for (int32_t s : ws->skill) mix(static_cast<uint64_t>(s));
            mix(static_cast<uint64_t>(ws->globalBonusSkill));
        }
        // v48: shared consumable-use cooldown
        if (const auto* icd = registry_.try_get<ItemUseCooldownComp>(e)) {
            mix(static_cast<uint64_t>(icd->remainingTicks));
        }
    }
    mix(static_cast<uint64_t>(projectiles_.size()));
    for (const auto& p : projectiles_) {
        mix(p.id);
        mix(p.source.pack());
        mix(p.target.pack());
        mix(static_cast<uint64_t>(std::llround(p.pos.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(p.pos.y * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(p.damage * 100.0)));
    }
    mix(static_cast<uint64_t>(groundZones_.size()));
    for (const auto& g : groundZones_) {
        mix(static_cast<uint64_t>(g.remainingPulses));
        mix(static_cast<uint64_t>(std::llround(g.pos.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(g.pos.y * 1000.0)));
    }
    mix(static_cast<uint64_t>(pendingGroundAoes_.size()));
    for (const auto& a : pendingGroundAoes_) {
        mix(static_cast<uint64_t>(a.remainingTicks));
        mix(static_cast<uint64_t>(std::llround(a.pos.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(a.pos.y * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(a.damage * 100.0)));
        mix(static_cast<uint64_t>(std::llround(a.radius * 100.0)));
    }
    mix(static_cast<uint64_t>(interactables_.size()));
    for (const auto& inter : interactables_) {
        mix(static_cast<uint64_t>(inter.destroyed ? 1u : 0u));
        mix(static_cast<uint64_t>(inter.cooldownTicks));
    }
    mix(static_cast<uint64_t>(deadHeroes_.size()));
    for (const auto& d : deadHeroes_) {
        mix(static_cast<uint64_t>(d.owner));
        mix(static_cast<uint64_t>(d.reviveRemainingTicks));
        mix(static_cast<uint64_t>(d.level));
        mix(static_cast<uint64_t>(d.isCompanion ? 1u : 0u));
    }
    mix(static_cast<uint64_t>(dungeonState_.active ? 1u : 0u));
    mix(static_cast<uint64_t>(dungeonState_.killedMonsters));
    mix(static_cast<uint64_t>(dungeonState_.level));
    MixPvpStateHash(h, pvpDuel_, pvpMatch_);
    MixPvpRewardStateHash(h, pvpProfiles_, pvpPendingRewardItems_);
    mix(static_cast<uint64_t>(corpses_.size()));
    for (const auto& c : corpses_) {
        mix(c.protoId.value);
        mix(static_cast<uint64_t>(std::llround(c.pos.x * 1000.0)));
        mix(static_cast<uint64_t>(std::llround(c.pos.y * 1000.0)));
        mix(static_cast<uint64_t>(c.decayTicks));
    }
    return h;
}

RenderSnapshot SimWorld::buildSnapshotNow() const {
    RenderSnapshot snap;
    buildSnapshotInto(snap);
    return snap;
}

void SimWorld::buildSnapshotInto(RenderSnapshot& snap) const {
    snap.tick = tick_;
    snap.mapWidth = terrain_.width();
    snap.mapHeight = terrain_.height();
    snap.playerScores = playerScores_;
    if (publishedFogGrid_) {
        snap.fogOfWar = {publishedFogGrid_, fogRevision_};
    } else if (!fogOfWar_.empty()) {
        snap.fogOfWar = {std::make_shared<std::vector<uint8_t>>(fogOfWar_), fogRevision_};
    } else {
        snap.fogOfWar = {};
    }
    snap.events = pendingVisualEvents_;
    snap.lastTickCollisions = lastTickCollisionCount_;

    // P2-3: telegraphed affix eruptions (Volcanic) reuse the hostile ground-telegraph channel.
    snap.castTelegraphs.reserve(snap.castTelegraphs.size() + pendingGroundAoes_.size());
    for (const auto& aoe : pendingGroundAoes_) {
        CastTelegraphSnapshot tg;
        tg.caster = kInvalidEntity;
        tg.owner = aoe.casterOwner;
        tg.pos = aoe.pos;
        tg.height = terrain_.sampleHeight(aoe.pos.x, aoe.pos.y);
        tg.radius = aoe.radius;
        tg.progress = 1.0f - static_cast<float>(aoe.remainingTicks) / static_cast<float>(std::max(1, aoe.totalTicks));
        tg.school = aoe.school;
        tg.interruptible = false;
        tg.isBoss = false;
        tg.abilityName = aoe.label;
        snap.castTelegraphs.push_back(std::move(tg));
    }

    snap.units.reserve(liveHandles_.size());
    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const auto& st = registry_.get<StatsComp>(e);
        const auto& cm = registry_.get<CombatComp>(e);
        const auto* proto = bakedDb_.getUnit(id.protoIndex);

        UnitSnapshot us;
        us.handle = h;
        us.marker = getUnitMarker(h);
        us.protoIndex = id.protoIndex;
        us.protoId = proto ? proto->idStr : "";
        us.modelKind = proto ? proto->modelKind : "footman";
        us.owner = id.owner;
        us.pos = tf.pos;
        us.height = terrain_.sampleHeight(tf.pos.x, tf.pos.y);
        us.jumpZ = tf.jumpZ;
        us.facing = tf.facing;
        us.pitch = tf.visualPitch;
        us.roll = tf.visualRoll;
        us.hp = st.hp;
        us.maxHp = static_cast<float>(st.maxHp.value());
        us.mana = st.mana;
        us.maxMana = static_cast<float>(st.maxMana.value());
        us.resourceType = st.resourceType;
        us.comboPoints = st.comboPoints;
        us.maxComboPoints = st.maxComboPoints;
        us.soulShards = st.soulShards;
        us.maxSoulShards = st.maxSoulShards;
        if (const auto* prog = registry_.try_get<HeroProgressComp>(e)) us.heroLevel = prog->level;
        us.unitLevel = id.isHero ? us.heroLevel : id.unitLevel;
        // v37: mount visuals snapshot
        if (const auto* mc = registry_.try_get<MountComp>(e); mc && !mc->mountId.empty()) {
            if (const auto* mp = bakedDb_.getMountById(ProtoId(mc->mountId))) {
                us.isMounted = true;
                us.mountId = mp->idStr;
                us.mountModelKind = mp->modelKind;
                us.mountRiderHeight = mp->riderHeight;
                us.mountScale = mp->scale;
            }
        }
        us.unitRank = id.unitRank;
        us.inCombat = st.isInCombat(tick_);
        us.scale = proto ? proto->scale : 1.0f;
        us.radius = tf.radius;
        us.tint = proto ? proto->tint : Color4{0.3f, 0.6f, 1.0f, 1.0f};
        if (const auto* meta = registry_.try_get<UnitInstanceMetaComp>(e)) {
            if (meta->visualScaleOverride > 0.01f) us.scale = meta->visualScaleOverride;
            if (!meta->skinModelKind.empty()) us.modelKind = meta->skinModelKind;
            if (meta->hasTintOverride) us.tint = meta->tintOverride;
        }
        us.anim = cm.anim;
        us.animPhase = cm.animPhase;
        us.locomotion = cm.locomotion;
        us.locomotionPhase = (cm.locomotion == AnimState::Land) ? std::min(0.28f, cm.landAgeSec) : cm.locomotionPhase;
        us.jumpVelZ = tf.jumpVelZ;
        if (cm.procGlowUntilTick > tick_ && cm.procGlowColor.a > 0.01f) {
            const uint64_t rem = cm.procGlowUntilTick - tick_;
            us.procGlowStrength = std::clamp(static_cast<float>(rem) * kFixedDt * 0.85f, 0.15f, 1.0f);
            us.procGlowColor = cm.procGlowColor;
        }
        us.isStructure = id.isStructure;
        us.isHero = id.isHero;
        us.isCompanion = id.isCompanion;
        if (const auto* eq = registry_.try_get<EquipmentComp>(e)) {
            us.hasEquipmentSlots = true;
            const auto& mh = eq->slots[static_cast<std::size_t>(EquipSlot::MainHand)];
            const auto& oh = eq->slots[static_cast<std::size_t>(EquipSlot::OffHand)];
            if (mh.has_value()) {
                us.mainHandItemId = mh->item.itemId;
                if (const auto* mp = bakedDb_.getItemById(ProtoId(mh->item.itemId))) {
                    us.mainHandHandedness = mp->handedness;
                    us.mainHandWeaponType = (mp->weaponType != WeaponType::None)
                        ? mp->weaponType
                        : InferWeaponTypeFromItem(mp->idStr, mp->nameKey, mp->handedness, mp->weaponRangeBonus);
                    if (mp->handedness == WeaponHandedness::TwoHand) us.weaponVisualKind = 2;
                    else us.weaponVisualKind = 1;
                }
                if (!mh->enchantId.empty()) {
                    if (const auto* en = bakedDb_.getEnchantById(ProtoId(mh->enchantId))) {
                        us.hasWeaponEnchant = true;
                        us.weaponEnchantGlow = en->glowColor;
                    }
                }
            }
            if (oh.has_value() && !eq->offHandLockedByTwoHand) {
                us.offHandItemId = oh->item.itemId;
                if (const auto* op = bakedDb_.getItemById(ProtoId(oh->item.itemId))) {
                    us.offHandHandedness = op->handedness;
                    if (op->handedness == WeaponHandedness::OffHandShield) {
                        us.hasShield = true;
                    } else if (op->handedness == WeaponHandedness::OneHand) {
                        us.weaponVisualKind = 3;
                        us.offHandWeaponType = (op->weaponType != WeaponType::None)
                            ? op->weaponType
                            : InferWeaponTypeFromItem(op->idStr, op->nameKey, op->handedness, op->weaponRangeBonus);
                    }
                }
                if (!oh->enchantId.empty()) {
                    if (const auto* en = bakedDb_.getEnchantById(ProtoId(oh->enchantId))) {
                        us.hasOffHandEnchant = true;
                        us.offHandEnchantGlow = en->glowColor;
                    }
                }
            }
            auto fillArmor = [&](EquipSlot slot, ArmorSlotVisual& dst) {
                const auto& sl = eq->slots[static_cast<std::size_t>(slot)];
                if (!sl.has_value()) return;
                dst.equipped = true;
                dst.itemId = sl->item.itemId;
                if (const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId))) {
                    dst.setId = ip->setIdStr;
                    dst.armorClass = ip->armorClass;
                    dst.rarity = ip->rarity;
                    dst.itemLevel = ip->itemLevel;
                }
            };
            fillArmor(EquipSlot::Head, us.armorVisuals.head);
            fillArmor(EquipSlot::Shoulder, us.armorVisuals.shoulder);
            fillArmor(EquipSlot::Chest, us.armorVisuals.chest);
            fillArmor(EquipSlot::Legs, us.armorVisuals.legs);
            fillArmor(EquipSlot::Hands, us.armorVisuals.hands);
            fillArmor(EquipSlot::Feet, us.armorVisuals.feet);
        }
        {
            const auto* metaRest = registry_.try_get<UnitInstanceMetaComp>(e);
            const bool isResting = metaRest && (metaRest->foodRemainTicks > 0 || metaRest->drinkRemainTicks > 0);
            const bool activeAttackAnim = (cm.anim == AnimState::Attack || cm.anim == AnimState::AttackCrit ||
                                           cm.anim == AnimState::Cast || cm.attackAnimTicks > 0 ||
                                           cm.windupTicks > 0 || cm.castAnimTicks > 0);
            // Out of combat -> sheathed (2H on back, 1H on hips). Only unsheathe when actually in combat or
            // swinging/casting so AttackMove / long-range AI travel never keeps weapons permanently drawn in hand.
            us.weaponsUnsheathed = !us.isMounted && !isResting && (cm.anim != AnimState::Dead) &&
                                   (us.inCombat || activeAttackAnim);
        }
        const auto& bl = registry_.get<BuffListComp>(e);
        us.isPolymorphed = bl.isPolymorphed();
        us.isRooted = bl.isRooted();
        us.isStunned = bl.isStunned();
        us.isInvulnerable = bl.isInvulnerable();
        us.isStealth = bl.isStealthed();
        us.hiddenFromLocalViewer = us.isStealth && !canPlayerSeeUnit(fogViewerPlayer_, h);
        us.shieldAmount = bl.totalShield();
        // Nameplate aura icons: harmful debuffs first (shortest remaining first), then dispellable beneficial buffs.
        // Fast-path skip when no active buffs; stack arrays avoid 2 heap vectors per unit every tick.
        if (!bl.active.empty()) {
            std::array<const ActiveBuff*, 16> debuffs{};
            std::array<const ActiveBuff*, 16> buffs{};
            std::size_t nDebuffs = 0;
            std::size_t nBuffs = 0;
            for (const auto& b : bl.active) {
                if (b.isHarmful) {
                    if (nDebuffs < debuffs.size()) debuffs[nDebuffs++] = &b;
                } else if (b.dispelType != 0 || b.isInvulnerable || b.isStealth) {
                    if (nBuffs < buffs.size()) buffs[nBuffs++] = &b;
                }
            }
            auto cmpRem = [](const ActiveBuff* a, const ActiveBuff* b) {
                const bool ap = a->remainingTicks < 0, bp2 = b->remainingTicks < 0;
                if (ap != bp2) return !ap;
                return a->remainingTicks < b->remainingTicks;
            };
            if (nDebuffs > 1) std::stable_sort(debuffs.begin(), debuffs.begin() + static_cast<std::ptrdiff_t>(nDebuffs), cmpRem);
            if (nBuffs > 1) std::stable_sort(buffs.begin(), buffs.begin() + static_cast<std::ptrdiff_t>(nBuffs), cmpRem);
            auto pushIcon = [&](const ActiveBuff* b) {
                const auto* bp = bakedDb_.getBuffById(b->buffId);
                if (!bp || bp->artIcon.empty()) return;
                NameplateBuffIcon ic;
                ic.icon = bp->artIcon;
                ic.dispelType = b->dispelType;
                ic.stacks = std::max(1, b->stacks);
                ic.isHarmful = b->isHarmful;
                ic.permanent = (b->remainingTicks < 0);
                ic.remainingSec = ic.permanent ? 0.0f : static_cast<float>(b->remainingTicks) * kFixedDt;
                us.nameplateBuffs.push_back(std::move(ic));
            };
            for (std::size_t di = 0; di < nDebuffs && us.nameplateBuffs.size() < 6; ++di) {
                pushIcon(debuffs[di]);
            }
            for (std::size_t bi = 0; bi < nBuffs && us.nameplateBuffs.size() < 6; ++bi) {
                pushIcon(buffs[bi]);
            }
        }
        if (st.lastHitFlashTick > 0 && st.lastHitFlashStrength > 0.001f) {
            const uint64_t nowTick1 = tick_ + 1;
            if (nowTick1 >= st.lastHitFlashTick) {
                const uint64_t age = nowTick1 - st.lastHitFlashTick;
                const uint64_t dur = static_cast<uint64_t>(std::max(1, st.lastHitFlashDurationTicks));
                if (age < dur) {
                    const float rem = 1.0f - static_cast<float>(age) / static_cast<float>(dur);
                    us.hitFlash = std::clamp(st.lastHitFlashStrength * rem * rem, 0.0f, 1.0f);
                }
            }
        }
        if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
            us.castProgress = 1.0f - static_cast<float>(ch->remainingTicks) / static_cast<float>(std::max(1, ch->totalTicks));
            us.castInterruptible = ch->interruptible;
            const auto* cab = bakedDb_.getAbilityById(ProtoId(ch->abilityId));
            if (cab) {
                us.castAbilityName = bakedDb_.stringTable().lookup(cab->nameKey);
            } else {
                us.castAbilityName = ch->abilityId;
            }
            // Hostile / Boss AoE cast ground telegraph (evaluated from fogViewerPlayer_ perspective for PvP parity)
            const bool isHostileCaster = alliance_.isEnemy(fogViewerPlayer_, id.owner);
            if (isHostileCaster && cab && !cab->hitsAllies) {
                const bool isBossUnit = (id.unitRank == UnitRank::Boss) || isBossImmuneToCc(e);
                const bool isGroundOrAoe =
                    (cab->targetType == "point_ground") ||
                    (cab->targetType == "self" && cab->aoeRadius >= 1.2f) ||
                    (cab->spellEffect == "aoe_damage" || cab->spellEffect == "zone_dot" || cab->spellEffect == "infernal") ||
                    (isBossUnit && cab->aoeRadius >= 1.2f);
                if (isGroundOrAoe) {
                    CastTelegraphSnapshot tg;
                    tg.caster = h;
                    tg.owner = id.owner;
                    Vec2 center = (cab->targetType == "self") ? tf.pos : ch->targetPos;
                    if (cab->targetType != "self" && ch->targetUnit.valid()) {
                        float ux = center.x, uy = center.y;
                        if (getUnitPos(ch->targetUnit, ux, uy)) center = {ux, uy};
                    }
                    tg.pos = center;
                    tg.height = terrain_.sampleHeight(center.x, center.y);
                    tg.radius = std::max(1.5f, cab->aoeRadius * computeTalentAbilityMods(e, cab->idStr).radiusMult);
                    tg.progress = std::clamp(us.castProgress, 0.0f, 1.0f);
                    tg.school = ch->school;
                    tg.interruptible = ch->interruptible;
                    tg.isBoss = isBossUnit;
                    tg.abilityName = us.castAbilityName;
                    snap.castTelegraphs.push_back(std::move(tg));
                }
            }
        }
        if (const auto* meta = registry_.try_get<UnitInstanceMetaComp>(e); meta && !meta->questGiverId.empty()) {
            for (const auto& q : quests_) {
                if (q.id == meta->questGiverId) {
                    if (!q.completed && !q.failed) {
                        const bool readyTurnIn = !q.objectives.empty() && q.allObjectivesCompleted();
                        us.questMarker = readyTurnIn ? 2 : 1;
                    }
                    break;
                }
            }
        }
        snap.units.push_back(std::move(us));

        if (!id.isStructure) {
            if (const auto* ord = registry_.try_get<OrderComp>(e);
                ord && ord->kind != OrderKind::Idle && ord->pathIndex < ord->path.size()) {
                DebugPathSnapshot dps;
                dps.unit = h;
                dps.owner = id.owner;
                if (const auto* ai = registry_.try_get<MonsterAIComp>(e)) {
                    dps.aiState = static_cast<uint8_t>(ai->state);
                }
                dps.waypoints.reserve(1 + (ord->path.size() - ord->pathIndex));
                dps.waypoints.push_back(tf.pos);
                for (std::size_t pi = ord->pathIndex; pi < ord->path.size(); ++pi) {
                    dps.waypoints.push_back(ord->path[pi]);
                }
                snap.debugPaths.push_back(std::move(dps));
            }
        }
    }

    snap.interactables.reserve(interactables_.size());
    for (const auto& inter : interactables_) {
        InteractableSnapshot is;
        is.id = inter.id;
        is.name = inter.name;
        is.kind = static_cast<uint8_t>(inter.kind);
        is.pos = inter.pos;
        is.height = terrain_.sampleHeight(inter.pos.x, inter.pos.y);
        is.radius = inter.radius;
        is.hp = inter.hp;
        is.maxHp = inter.maxHp;
        is.destroyed = inter.destroyed;
        is.active = inter.active;
        is.destructibleProtoId = inter.destructibleProtoId;
        if (!inter.destructibleProtoId.empty()) {
            if (const auto* dp = bakedDb_.getDestructibleById(ProtoId(inter.destructibleProtoId))) {
                is.modelKind = dp->modelKind;
                is.tint = dp->tint;
                is.scale = dp->scale;
            }
        }
        if (is.modelKind.empty()) {
            if (inter.kind == InteractableKind::DestructibleChest) {
                is.modelKind = "chest";
                is.tint = {0.86f, 0.64f, 0.18f, 1.0f};
                is.scale = 1.15f;
            } else if (inter.kind == InteractableKind::DestructibleGate) {
                is.modelKind = "gate";
                is.tint = {0.56f, 0.50f, 0.44f, 1.0f};
                is.scale = 1.0f;
            }
        }
        is.yaw = inter.yaw;
        if (inter.scale > 0.01f) is.scale = inter.scale;
        snap.interactables.push_back(std::move(is));
    }
    snap.timeOfDay = clock_.timeOfDay;
    snap.isNight = clock_.isNight();
    snap.weather = static_cast<uint8_t>(regionWeatherOverride_ >= 0 ? regionWeatherOverride_
                                                                   : static_cast<int32_t>(clock_.weather));
    snap.activeBgmTrack = activeBgmTrack_;
    snap.activeAmbientTrack = activeAmbientTrack_;
    snap.activeRegionReverb = activeRegionReverb_;
    snap.activeRegionReverbWet = activeRegionReverbWet_;
    snap.activeRegionReverbDecay = activeRegionReverbDecay_;
    snap.campaignAdvanceRequested = campaignAdvanceRequested_;

    snap.groundItems.reserve(groundItems_.size());
    for (const auto& gi : groundItems_) {
        ItemRarity rar = ItemRarity::Common;
        if (const auto* ip = bakedDb_.getItemById(ProtoId(gi.itemId))) rar = ip->rarity;
        snap.groundItems.push_back({gi.id, gi.itemId, rar, gi.pos, terrain_.sampleHeight(gi.pos.x, gi.pos.y)});
    }

    snap.projectiles.reserve(projectiles_.size());
    for (const auto& p : projectiles_) {
        float t = std::clamp(p.traveledDistance / std::max(p.totalDistance, 0.5f), 0.0f, 1.0f);
        float arcOffset = 4.0f * t * (1.0f - t) * p.arcHeight;
        ProjectileSnapshot ps;
        ps.id = p.id;
        ps.pos = p.pos;
        ps.startPos = p.startPos;
        const float dx = p.lastTargetPos.x - p.startPos.x;
        const float dy = p.lastTargetPos.y - p.startPos.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        ps.dir = len > 1e-4f ? Vec2{dx / len, dy / len} : Vec2{1.0f, 0.0f};
        ps.height = terrain_.sampleHeight(p.pos.x, p.pos.y) + 1.05f + arcOffset;
        ps.color = p.color;
        ps.protoId = p.protoId;
        if (const auto* pp = bakedDb_.getProjectileById(ProtoId(p.protoId))) {
            ps.modelKind = pp->modelKind;
        } else {
            switch (p.school) {
                case DamageSchool::Frost:  ps.modelKind = "proj_frost_bolt"; break;
                case DamageSchool::Fire:   ps.modelKind = "proj_fireball"; break;
                case DamageSchool::Shadow: ps.modelKind = "proj_shadow_orb"; break;
                case DamageSchool::Physical: ps.modelKind = "proj_arrow"; break;
                default:                   ps.modelKind = "orb"; break;
            }
        }
        ps.radius = std::max(0.18f, p.collisionRadius);
        ps.school = p.school;
        snap.projectiles.push_back(std::move(ps));
    }
}

std::optional<UnitInspectorView> SimWorld::inspectUnit(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return std::nullopt;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    const auto& tf = registry_.get<TransformComp>(e);
    const auto& st = registry_.get<StatsComp>(e);
    const auto& bl = registry_.get<BuffListComp>(e);
    const auto* proto = bakedDb_.getUnit(id.protoIndex);

    UnitInspectorView v;
    v.handle = h;
    v.protoId = proto ? proto->idStr : "";
    v.modelKind = proto ? proto->modelKind : "";
    v.artIcon = proto ? proto->artIcon : "";
    v.tint = proto ? proto->tint : Color4{0.3f, 0.6f, 1.0f, 1.0f};
    if (const auto* meta = registry_.try_get<UnitInstanceMetaComp>(e)) {
        if (!meta->skinModelKind.empty()) v.modelKind = meta->skinModelKind;
        if (meta->hasTintOverride) v.tint = meta->tintOverride;
    }
    v.displayName = proto ? bakedDb_.stringTable().lookup(proto->nameKey) : v.protoId;
    v.owner = id.owner;
    v.isHero = id.isHero;
    v.isCompanion = id.isCompanion;
    v.companionStance = id.companionStance;
    v.unitLevel = id.unitLevel;
    v.unitRank = id.unitRank;
    v.inCombat = st.isInCombat(tick_);
    v.combatRemainSec = v.inCombat
        ? static_cast<float>((st.lastCombatTick + StatsComp::kCombatTimeoutTicks) - tick_) * kFixedDt
        : 0.0f;
    if (const auto* meta = registry_.try_get<UnitInstanceMetaComp>(e)) {
        v.foodRemainSec = static_cast<float>(std::max(0, meta->foodRemainTicks)) * kFixedDt;
        v.drinkRemainSec = static_cast<float>(std::max(0, meta->drinkRemainTicks)) * kFixedDt;
    }
    if (const auto* itemCd = registry_.try_get<ItemUseCooldownComp>(e)) {
        v.itemUseCooldownRemainSec = static_cast<float>(std::max(0, itemCd->remainingTicks)) * kFixedDt;
    }
    v.manaFsrLocked = st.isManaFsrLocked(tick_);
    v.manaFsrRemainSec = v.manaFsrLocked
        ? static_cast<float>((st.lastManaSpendTick + StatsComp::kFiveSecondRuleTicks) - tick_) * kFixedDt
        : 0.0f;
    v.heroClass = id.heroClass;
    v.resourceType = st.resourceType;
    v.comboPoints = st.comboPoints;
    v.maxComboPoints = st.maxComboPoints;
    v.soulShards = st.soulShards;
    v.maxSoulShards = st.maxSoulShards;
    v.armorProficiency = id.armorProficiency;
    v.pos = tf.pos;
    v.jumpZ = tf.jumpZ;
    v.hp = st.hp;
    v.maxHp = static_cast<float>(st.maxHp.value());
    v.mana = st.mana;
    v.maxMana = static_cast<float>(st.maxMana.value());
    v.stamina = static_cast<float>(st.stamina.value());
    v.strength = static_cast<float>(st.strength.value());
    v.agility = static_cast<float>(st.agility.value());
    v.intelligence = static_cast<float>(st.intelligence.value());
    v.spirit = static_cast<float>(st.spirit.value());
    v.primaryAttr = st.primaryAttr;
    v.moveSpeed = std::clamp(static_cast<float>(st.moveSpeed.value()), 0.0f, StatsComp::kMaxMoveSpeedCap);
    v.armor = static_cast<float>(st.armor.value());
    v.physicalReduction = ArmorPhysicalReduction(v.armor);
    v.dodgeChance = static_cast<float>(std::clamp(st.dodgeChance.value(), 0.0, 0.75));
    v.parryChance = static_cast<float>(std::clamp(st.parryChance.value(), 0.0, 0.50));
    v.gcdRemainSec = static_cast<float>(std::max(0, st.gcdTicks)) * kFixedDt;
    v.gcdTotalSec = static_cast<float>(std::max(1, st.gcdTotalTicks)) * kFixedDt;
    for (std::size_t s = 0; s < 6; ++s) {
        v.schoolLockoutSec[s] = static_cast<float>(std::max(0, st.schoolLockoutTicks[s])) * kFixedDt;
    }
    for (std::size_t ci = 0; ci < 6 && ci < bl.drTrackers.size(); ++ci) {
        v.drStages[ci] = bl.drTrackers[ci].stage;
        v.drResetRemainSec[ci] = (bl.drTrackers[ci].stage > 0)
            ? static_cast<float>(std::max(0, bl.drTrackers[ci].resetTicks)) * kFixedDt
            : 0.0f;
    }
    v.armorType = st.activeArmorType;
    v.damageType = st.damageType;
    v.magicResist = static_cast<float>(st.magicResist.value());
    v.resilience = static_cast<float>(std::max(0.0, st.resilience.value()));
    for (std::size_t s = 0; s < 6; ++s) {
        v.schoolResists[s] = static_cast<float>(st.schoolResist[s].value());
    }
    v.isPolymorphed = bl.isPolymorphed();
    v.isRooted = bl.isRooted();
    v.blockChance = static_cast<float>(st.blockChance.value());
    v.blockValue = static_cast<float>(st.blockValue.value());
    v.hpRegen = v.inCombat ? 0.0f
              : (st.hpRegenBase + static_cast<float>(st.hpRegenBonus.value()) + v.stamina * 0.06f + v.spirit * 0.22f) * 1.50f;
    if (st.resourceType == ResourceType::Mana) {
        const float fullMpRegen = st.manaRegenBase + v.intelligence * 0.06f + v.spirit * 0.40f;
        if (v.manaFsrLocked) {
            v.manaRegen = 0.0f;
        } else {
            v.manaRegen = v.inCombat ? (fullMpRegen * 0.30f) : (fullMpRegen * 1.60f);
        }
        v.manaRegen += static_cast<float>(st.mp5.value()) * 0.2f;
    } else {
        v.manaRegen = (st.resourceType == ResourceType::Energy) ? (14.0f * std::max(0.50f, 1.0f + st.effectiveMeleeHaste()))
                    : (st.resourceType == ResourceType::Focus) ? ((7.0f + v.agility * 0.01f) * std::max(0.50f, 1.0f + st.effectiveRangedHaste()))
                    : (st.resourceType == ResourceType::Rage && !v.inCombat && st.mana > 0.01f) ? -3.0f
                    : 0.0f;
    }
    v.attackDamage = static_cast<float>(st.attackDamage.value());
    v.attackPower = static_cast<float>(st.attackPower.value());
    v.minDamage = st.effectiveMinDamage();
    v.maxDamage = st.effectiveMaxDamage();
    v.attackCooldown = st.effectiveAttackInterval();
    v.attacksPerSec = st.effectiveAttacksPerSecond();
    v.expectedDps = st.computeExpectedDps();
    v.critChance = static_cast<float>(std::clamp(st.critChance.value(), 0.0, 0.65));
    v.critMult = static_cast<float>(std::clamp(st.critMult.value(), 1.25, StatsComp::kMaxPhysCritMult));
    v.spellCritMult = static_cast<float>(std::clamp(st.spellCritMult.value(), 1.25, StatsComp::kMaxSpellCritMult));
    v.bonusCritDamage = std::max(0.0f, v.spellCritMult - 1.5f);
    v.spellPower = static_cast<float>(st.spellPower.value());
    v.spellDamage = static_cast<float>(st.spellDamage.value());
    v.healingPower = st.healingPower();
    v.hitChance = static_cast<float>(st.hitChance.value());
    v.spellHitChance = static_cast<float>(st.spellHitChance.value());
    v.spellMissVsHero = st.spellMissAgainstTarget(true, false);
    v.spellMissVsBoss = st.spellMissAgainstTarget(false, true);
    v.dualWielding = st.dualWielding;
    v.mainHandMissChance = st.mainHandMissChance();
    v.offHandMissChance = st.offHandMissChance();
    // v39: Haste & Weapon Skill Inspector snapshot
    v.spellHastePct = st.effectiveSpellHaste();
    v.meleeHastePct = st.effectiveMeleeHaste();
    v.rangedHastePct = st.effectiveRangedHaste();
    v.omniHastePct = static_cast<float>(st.hastePct.value());
    v.effectiveSpellGcdSec = static_cast<float>(st.effectiveGcdTicks(false, false)) * kFixedDt;
    v.effectiveMeleeGcdSec = static_cast<float>(st.effectiveGcdTicks(true, st.usesRangedWeapon)) * kFixedDt;
    v.mainHandWeaponType = st.mainHandWeaponType;
    v.offHandWeaponType = st.offHandWeaponType;
    if (const auto* ws = registry_.try_get<WeaponSkillComp>(e)) {
        const int32_t maxBase = getWeaponSkillMax(h);
        v.mainHandWeaponSkill = ws->effectiveSkill(st.mainHandWeaponType);
        v.mainHandWeaponSkillMax = maxBase;
        v.mainHandWeaponSkillBonus = ws->extraBonus(st.mainHandWeaponType);
        for (std::size_t wi = 1; wi < WeaponSkillComp::kTypeCount; ++wi) {
            const WeaponType wt = static_cast<WeaponType>(wi);
            const int32_t cur = ws->skill[wi];
            const int32_t bonus = ws->extraBonus(wt);
            const bool eqMain = (st.mainHandWeaponType == wt);
            const bool eqOff = (st.offHandWeaponType == wt);
            if (cur <= 0 && !eqMain && !eqOff) continue;
            WeaponSkillEntryView wv;
            wv.weaponType = wt;
            wv.name = WeaponTypeNameZh(wt);
            wv.current = std::max(1, cur);
            wv.maxBase = maxBase;
            wv.bonus = bonus;
            wv.effective = std::max(1, wv.current + bonus);
            wv.equippedMain = eqMain;
            wv.equippedOff = eqOff;
            v.weaponSkills.push_back(std::move(wv));
        }
    }
    if (const auto* ai = registry_.try_get<MonsterAIComp>(e)) {
        v.aiProfile = ai->profile;
        v.aiState = ai->state;
        v.primaryThreatTarget = (ai->primaryThreatTarget.valid() && isUnitAlive(ai->primaryThreatTarget))
                                ? ai->primaryThreatTarget : kInvalidEntity;
        if (v.primaryThreatTarget.valid()) {
            for (const auto& te : ai->threatTable) {
                if (te.source == v.primaryThreatTarget) {
                    v.primaryThreatValue = te.threat;
                    break;
                }
            }
        }
    }

    if (const auto* prog = registry_.try_get<HeroProgressComp>(e)) {
        v.heroLevel = prog->level;
        v.unitLevel = prog->level;
        v.heroExp = prog->exp;
        v.expToNext = prog->expToNext;
        v.skillPoints = prog->skillPoints;
        v.talentPoints = prog->talentPoints;
    }

    if (const auto* cm = registry_.try_get<CombatComp>(e)) {
        v.currentTarget = (cm->currentTarget.valid() && isUnitAlive(cm->currentTarget))
                          ? cm->currentTarget : kInvalidEntity;
    }
    if (v.currentTarget.valid()) {
        if (entt::entity toe = resolveEntity(v.currentTarget); toe != entt::null) {
            if (const auto* tcm = registry_.try_get<CombatComp>(toe);
                tcm && tcm->currentTarget.valid() && isUnitAlive(tcm->currentTarget)) {
                v.targetOfTarget = tcm->currentTarget;
                if (entt::entity ttoe = resolveEntity(v.targetOfTarget); ttoe != entt::null) {
                    const auto& tid = registry_.get<UnitIdentityComp>(ttoe);
                    const auto& tst = registry_.get<StatsComp>(ttoe);
                    const auto* tproto = bakedDb_.getUnit(tid.protoIndex);
                    v.targetOfTargetName = tproto ? bakedDb_.stringTable().lookup(tproto->nameKey) : std::string{};
                    v.targetOfTargetHp = tst.hp;
                    v.targetOfTargetMaxHp = static_cast<float>(tst.maxHp.value());
                    v.targetOfTargetLevel = tid.unitLevel;
                    v.targetOfTargetOwner = tid.owner;
                }
            }
        }
    }

    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
        v.isCasting = true;
        v.castInterruptible = ch->interruptible;
        v.castSchool = ch->school;
        v.castAbilityId = ch->abilityId;
        if (const auto* cab = bakedDb_.getAbilityById(ProtoId(ch->abilityId))) {
            v.castAbilityName = bakedDb_.stringTable().lookup(cab->nameKey);
        } else {
            v.castAbilityName = ch->abilityId;
        }
        v.castTotalSec = static_cast<float>(std::max(1, ch->totalTicks)) * kFixedDt;
        v.castElapsedSec = static_cast<float>(std::max(0, ch->totalTicks - ch->remainingTicks)) * kFixedDt;
    }

    for (const auto& b : bl.active) {
        if (const auto* bp = bakedDb_.getBuffById(b.buffId)) {
            const std::string bname = bakedDb_.stringTable().lookup(bp->nameKey);
            const std::string btip = bp->tipKey.empty() ? std::string{} : bakedDb_.stringTable().lookup(bp->tipKey);
            v.activeBuffs.push_back(bname);
            v.activeBuffIcons.push_back(bp->artIcon);
            v.activeBuffTips.push_back(btip);
            ActiveBuffView bv;
            bv.buffId = bp->idStr;
            bv.name = bname;
            bv.icon = bp->artIcon;
            bv.tip = btip;
            bv.instanceId = b.instanceId;
            const bool isPerm = (b.remainingTicks < 0);
            bv.permanent = isPerm;
            bv.remainingSec = isPerm ? 0.0f : static_cast<float>(std::max(0, b.remainingTicks)) * kFixedDt;
            bv.totalSec = isPerm ? 0.0f : static_cast<float>(std::max(1, b.totalTicks)) * kFixedDt;
            bv.stacks = std::max(1, b.stacks);
            bv.maxStacks = std::max(bv.stacks, b.maxStacks);
            bv.isHarmful = b.isHarmful;
            bv.canCancel = !b.isHarmful && bp->formGroup.empty();
            bv.dispelType = b.dispelType;
            v.buffViews.push_back(std::move(bv));
        }
    }

    if (id.isHero) {
        const ProtoId bwBuffId("buff.hunter.bestial_wrath");
        for (EntityHandle ph : liveHandlesSnapshot()) {
            entt::entity pe = resolveEntity(ph);
            if (pe == entt::null) continue;
            const auto* sl = registry_.try_get<SummonLifetimeComp>(pe);
            if (!sl || sl->ownerHero != h) continue;
            const auto& pid = registry_.get<UnitIdentityComp>(pe);
            if (pid.dead) continue;
            const auto& pst = registry_.get<StatsComp>(pe);
            const auto* pProto = bakedDb_.getUnit(pid.protoIndex);
            ActivePetView pv;
            pv.handle = ph;
            pv.protoId = pProto ? pProto->idStr : "";
            pv.displayName = pProto ? bakedDb_.stringTable().lookup(pProto->nameKey) : pv.protoId;
            pv.hp = pst.hp;
            pv.maxHp = static_cast<float>(pst.maxHp.value());
            pv.attackDamage = static_cast<float>(pst.attackDamage.value());
            pv.permanent = (sl->remainingTicks < 0);
            pv.remainingSec = pv.permanent ? 0.0f : static_cast<float>(std::max(0, sl->remainingTicks)) * kFixedDt;
            if (const auto* pbl = registry_.try_get<BuffListComp>(pe)) {
                for (const auto& pb : pbl->active) {
                    if (pb.buffId == bwBuffId) { pv.hasBestialWrath = true; break; }
                }
            }
            v.activePets.push_back(std::move(pv));
        }
    }

    if (const auto* book = registry_.try_get<AbilityBookComp>(e)) {
        v.queuedSlotIndex = book->queuedSpell.active ? book->queuedSpell.slotIndex : -1;
        const auto* ttree = registry_.try_get<TalentTreeComp>(e);
        for (const auto& slot : book->slots) {
            if (const auto* ab = bakedDb_.getAbilityById(ProtoId(slot.abilityId))) {
                AbilityView av;
                av.abilityId = ab->idStr;
                av.displayName = bakedDb_.stringTable().lookup(ab->nameKey);
                av.hotkey = ab->hotkey;
                av.targetType = ab->targetType;
                av.spellEffect = ab->spellEffect;
                av.damageSchool = ab->damageSchool;
                av.triggersGcd = ab->triggersGcd;
                av.schoolLockoutSec = v.schoolLockoutSec[static_cast<std::size_t>(ab->damageSchool)];
                av.level = slot.level;
                av.maxLevel = ab->maxLevel;
                TalentAbilityMods tm = computeTalentAbilityMods(e, ab->idStr);
                int32_t nextLvl = std::min(ab->maxLevel, slot.level + 1);
                av.damage = ab->damageAtLevel(slot.level) * tm.dmgMult;
                av.nextDamage = ab->damageAtLevel(nextLvl) * tm.dmgMult;
                av.heal = ab->healAtLevel(slot.level) * tm.dmgMult;
                av.nextHeal = ab->healAtLevel(nextLvl) * tm.dmgMult;
                av.manaCost = ab->manaCostAtLevel(slot.level) * tm.manaMult;
                av.nextManaCost = ab->manaCostAtLevel(nextLvl) * tm.manaMult;
                av.cooldownSec = static_cast<float>(slot.cooldownTicks) * kFixedDt;
                av.maxCooldownSec = ab->cooldownAtLevel(slot.level) * tm.cdMult;
                av.nextCooldownSec = ab->cooldownAtLevel(nextLvl) * tm.cdMult;
                av.castRange = ab->castRange * tm.rangeMult;
                av.minRange = ab->minRange;
                av.aoeRadius = ab->aoeRadius * tm.radiusMult;
                av.isPassive = ab->isPassive;
                av.canUpgrade = (v.skillPoints > 0 && slot.level < ab->maxLevel);
                av.talentDmgMult = tm.dmgMult;
                av.talentCdMult = tm.cdMult;
                av.talentManaMult = tm.manaMult;
                av.talentCritBonus = tm.critBonus;
                av.talentRangeMult = tm.rangeMult;
                av.talentRadiusMult = tm.radiusMult;
                av.talentCastTimeMult = tm.castTimeMult;
                av.baseCastTimeSec = ab->castTimeSec * tm.castTimeMult;
                const bool isRangedPhysAb = (ab->damageSchool == DamageSchool::Physical) && (st.usesRangedWeapon || ab->castRange > 5.0f);
                av.effectiveCastTimeSec = st.effectiveCastTimeSec(av.baseCastTimeSec, isRangedPhysAb);
                av.comboDelta = ab->comboDelta;
                av.resourceGenerate = ab->resourceGenerate;
                av.weaponDmgPct = ab->weaponDmgPct;
                if (ttree) {
                    av.fromTalent = std::find(ttree->unlockedAbilities.begin(), ttree->unlockedAbilities.end(), ab->idStr)
                                    != ttree->unlockedAbilities.end();
                }
                if (const auto* eqBook = registry_.try_get<EquipmentComp>(e)) {
                    av.fromEquipment = std::find(eqBook->grantedAbilities.begin(), eqBook->grantedAbilities.end(), ab->idStr)
                                       != eqBook->grantedAbilities.end();
                }
                v.abilities.push_back(std::move(av));
            }
        }
    }

    if (const auto* inv = registry_.try_get<InventoryComp>(e)) {
        v.bagLevel = inv->bagLevel;
        v.maxBagLevel = InventoryComp::kMaxBagLevel;
        v.bagCapacity = static_cast<int32_t>(inv->slots.size());
        v.bagUsed = inv->usedCount();
        v.nextBagUpgradeCost = inv->bagLevel * 150;
        v.inventory.resize(inv->slots.size());
        for (std::size_t i = 0; i < inv->slots.size(); ++i) {
            v.inventory[i].slot = static_cast<int32_t>(i);
            if (inv->slots[i].has_value()) {
                v.inventory[i].occupied = true;
                v.inventory[i].itemId = inv->slots[i]->itemId;
                v.inventory[i].charges = inv->slots[i]->charges;
                v.inventory[i].stackCount = inv->slots[i]->stackCount;
                if (const auto* ip = bakedDb_.getItemById(ProtoId(inv->slots[i]->itemId))) {
                    v.inventory[i].displayName = bakedDb_.stringTable().lookup(ip->nameKey);
                    v.inventory[i].itemKind = ip->itemKind;
                    v.inventory[i].rarity = ip->rarity;
                    v.inventory[i].itemLevel = ip->itemLevel;
                    v.inventory[i].reqHeroLevel = ip->effectiveReqHeroLevel();
                    v.inventory[i].equipSlot = ip->equipSlot;
                    v.inventory[i].armorClass = ip->armorClass;
                    v.inventory[i].handedness = ip->handedness;
                    v.inventory[i].weaponType = ip->weaponType;
                    v.inventory[i].weaponMinDmg = ip->weaponMinDmg;
                    v.inventory[i].weaponMaxDmg = ip->weaponMaxDmg;
                    v.inventory[i].weaponAspd = ip->weaponAttackSpeed;
                    v.inventory[i].weaponRangeBonus = ip->weaponRangeBonus;
                    v.inventory[i].blockChance = ip->blockChance;
                    v.inventory[i].blockValue = ip->blockValue;
                    v.inventory[i].bonusHp = ip->bonusHp;
                    v.inventory[i].bonusMana = ip->bonusMana;
                    v.inventory[i].bonusStr = ip->bonusStr;
                    v.inventory[i].bonusAgi = ip->bonusAgi;
                    v.inventory[i].bonusInt = ip->bonusInt;
                    v.inventory[i].bonusSta = ip->bonusSta;
                    v.inventory[i].bonusSpi = ip->bonusSpi;
                    v.inventory[i].bonusDamage = ip->bonusDamage;
                    v.inventory[i].bonusAttackPower = ip->bonusAttackPower;
                    v.inventory[i].bonusSpellDamage = ip->bonusSpellDamage;
                    v.inventory[i].bonusArmor = ip->bonusArmor;
                    v.inventory[i].bonusSpeedPct = ip->bonusSpeedPct;
                    v.inventory[i].bonusAspdPct = ip->bonusAspdPct;
                    v.inventory[i].bonusSpellHaste = ip->bonusSpellHaste;
                    v.inventory[i].bonusMeleeHaste = ip->bonusMeleeHaste;
                    v.inventory[i].bonusRangedHaste = ip->bonusRangedHaste;
                    v.inventory[i].bonusHaste = ip->bonusHaste;
                    v.inventory[i].bonusWeaponSkillType = ip->bonusWeaponSkillType;
                    v.inventory[i].bonusWeaponSkill = ip->bonusWeaponSkill;
                    v.inventory[i].grantAbilityId = ip->grantAbilityId;
                    if (!ip->grantAbilityId.empty()) {
                        if (const auto* gab = bakedDb_.getAbilityById(ProtoId(ip->grantAbilityId))) {
                            v.inventory[i].grantAbilityName = bakedDb_.stringTable().lookup(gab->nameKey);
                        }
                    }
                    v.inventory[i].bonusCrit = ip->bonusCrit;
                    v.inventory[i].bonusCritDamage = ip->bonusCritDamage;
                    v.inventory[i].bonusDodge = ip->bonusDodge;
                    v.inventory[i].bonusHit = ip->bonusHit;
                    v.inventory[i].bonusSpellHit = ip->bonusSpellHit;
                    v.inventory[i].bonusMagicResist = ip->bonusMagicResist;
                    v.inventory[i].bonusResilience = ip->bonusResilience;
                    v.inventory[i].healOnUse = ip->healOnUse;
                    v.inventory[i].manaOnUse = ip->manaOnUse;
                    v.inventory[i].healPctOnUse = ip->healPctOnUse;
                    v.inventory[i].manaPctOnUse = ip->manaPctOnUse;
                    v.inventory[i].useCooldownSec = ip->useCooldownSec;
                    v.inventory[i].goldCost = ip->goldCost;
                    v.inventory[i].setId = ip->setIdStr;
                    v.inventory[i].classRestriction = ip->classRestriction;
                    v.inventory[i].bindType = ip->bindType;
                    v.inventory[i].bound = inv->slots[i]->bound;
                    v.inventory[i].addRuneSocket = ip->addRuneSocket;
                    v.inventory[i].runeSockets = EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, inv->slots[i]->extraRuneSockets);
                    v.inventory[i].runes = inv->slots[i]->runes;
                    v.inventory[i].affixes = inv->slots[i]->affixes;
                    ApplyItemAffixesToView(v.inventory[i], inv->slots[i]->affixes);
                    ApplyWeaponScaleToView(v.inventory[i], inv->slots[i]->weaponDmgScale);
                    if (!ip->setIdStr.empty()) {
                        if (const auto* sp = bakedDb_.getSetById(ProtoId(ip->setIdStr))) {
                            v.inventory[i].setName = bakedDb_.stringTable().lookup(sp->nameKey);
                        }
                    }
                }
            }
        }
    }

    if (const auto* eq = registry_.try_get<EquipmentComp>(e)) {
        int32_t ilvlSum = 0;
        int32_t ilvlCount = 0;
        for (std::size_t i = 0; i < EquipmentComp::kSlotCount; ++i) {
            auto& ev = v.equipment[i];
            ev.slot = static_cast<EquipSlot>(i);
            ev.lockedByTwoHand = (ev.slot == EquipSlot::OffHand && eq->offHandLockedByTwoHand);
            if (eq->slots[i].has_value()) {
                ev.occupied = true;
                ev.itemId = eq->slots[i]->item.itemId;
                ev.enchantId = eq->slots[i]->enchantId;
                if (!ev.enchantId.empty()) {
                    if (const auto* en = bakedDb_.getEnchantById(ProtoId(ev.enchantId))) {
                        ev.enchantName = bakedDb_.stringTable().lookup(en->nameKey);
                        ev.enchantGlow = en->glowColor;
                    }
                }
                if (const auto* ip = bakedDb_.getItemById(ProtoId(ev.itemId))) {
                    ev.displayName = bakedDb_.stringTable().lookup(ip->nameKey);
                    ev.rarity = ip->rarity;
                    ev.itemLevel = ip->itemLevel;
                    ev.reqHeroLevel = ip->effectiveReqHeroLevel();
                    ev.maxDurability = ip->maxDurability;
                    ev.durability = ip->maxDurability > 0 ? ItemDurabilityNow(eq->slots[i]->item, *ip) : 0;
                    ev.armorClass = ip->armorClass;
                    ev.handedness = ip->handedness;
                    ev.weaponType = ip->weaponType;
                    ev.weaponMinDmg = ip->weaponMinDmg;
                    ev.weaponMaxDmg = ip->weaponMaxDmg;
                    ev.weaponAspd = ip->weaponAttackSpeed;
                    ev.weaponRangeBonus = ip->weaponRangeBonus;
                    ev.blockChance = ip->blockChance;
                    ev.blockValue = ip->blockValue;
                    ev.bonusHp = ip->bonusHp;
                    ev.bonusMana = ip->bonusMana;
                    ev.bonusStr = ip->bonusStr;
                    ev.bonusAgi = ip->bonusAgi;
                    ev.bonusInt = ip->bonusInt;
                    ev.bonusSta = ip->bonusSta;
                    ev.bonusSpi = ip->bonusSpi;
                    ev.bonusDamage = ip->bonusDamage;
                    ev.bonusAttackPower = ip->bonusAttackPower;
                    ev.bonusSpellDamage = ip->bonusSpellDamage;
                    ev.bonusArmor = ip->bonusArmor;
                    ev.bonusSpeedPct = ip->bonusSpeedPct;
                    ev.bonusAspdPct = ip->bonusAspdPct;
                    ev.bonusSpellHaste = ip->bonusSpellHaste;
                    ev.bonusMeleeHaste = ip->bonusMeleeHaste;
                    ev.bonusRangedHaste = ip->bonusRangedHaste;
                    ev.bonusHaste = ip->bonusHaste;
                    ev.bonusWeaponSkillType = ip->bonusWeaponSkillType;
                    ev.bonusWeaponSkill = ip->bonusWeaponSkill;
                    ev.grantAbilityId = ip->grantAbilityId;
                    if (!ip->grantAbilityId.empty()) {
                        if (const auto* gab = bakedDb_.getAbilityById(ProtoId(ip->grantAbilityId))) {
                            ev.grantAbilityName = bakedDb_.stringTable().lookup(gab->nameKey);
                        }
                    }
                    ev.bonusCrit = ip->bonusCrit;
                    ev.bonusCritDamage = ip->bonusCritDamage;
                    ev.bonusDodge = ip->bonusDodge;
                    ev.bonusHit = ip->bonusHit;
                    ev.bonusSpellHit = ip->bonusSpellHit;
                    ev.bonusMagicResist = ip->bonusMagicResist;
                    ev.bonusResilience = ip->bonusResilience;
                    ev.goldCost = ip->goldCost;
                    ev.setId = ip->setIdStr;
                    ev.classRestriction = ip->classRestriction;
                    ev.bindType = ip->bindType;
                    ev.bound = eq->slots[i]->item.bound;
                    ev.runeSockets = EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, eq->slots[i]->item.extraRuneSockets);
                    ev.runes = eq->slots[i]->item.runes;
                    ev.affixes = eq->slots[i]->item.affixes;
                    ApplyItemAffixesToView(ev, eq->slots[i]->item.affixes);
                    ApplyWeaponScaleToView(ev, eq->slots[i]->item.weaponDmgScale);
                    if (!ip->setIdStr.empty()) {
                        if (const auto* sp = bakedDb_.getSetById(ProtoId(ip->setIdStr))) {
                            ev.setName = bakedDb_.stringTable().lookup(sp->nameKey);
                        }
                    }
                    ilvlSum += ip->itemLevel;
                    ilvlCount += 1;
                    if (ev.slot == EquipSlot::MainHand && ip->handedness == WeaponHandedness::TwoHand) {
                        // Two-hander counts for both weapon hands in average item level like WoW
                        ilvlSum += ip->itemLevel;
                        ilvlCount += 1;
                    }
                }
            }
        }
        v.averageItemLevel = (ilvlCount > 0) ? (static_cast<float>(ilvlSum) / static_cast<float>(ilvlCount)) : 0.0f;
        v.hasEquipmentSlots = true;
        const auto& mh = eq->slots[static_cast<std::size_t>(EquipSlot::MainHand)];
        const auto& oh = eq->slots[static_cast<std::size_t>(EquipSlot::OffHand)];
        if (mh.has_value()) {
            v.mainHandItemId = mh->item.itemId;
            if (const auto* mp = bakedDb_.getItemById(ProtoId(mh->item.itemId))) {
                v.mainHandHandedness = mp->handedness;
                v.mainHandWeaponType = (mp->weaponType != WeaponType::None)
                    ? mp->weaponType
                    : InferWeaponTypeFromItem(mp->idStr, mp->nameKey, mp->handedness, mp->weaponRangeBonus);
                v.weaponVisualKind = (mp->handedness == WeaponHandedness::TwoHand) ? 2 : 1;
            }
            if (!mh->enchantId.empty()) {
                if (const auto* en = bakedDb_.getEnchantById(ProtoId(mh->enchantId))) {
                    v.hasWeaponEnchant = true;
                    v.weaponEnchantGlow = en->glowColor;
                }
            }
        }
        if (oh.has_value() && !eq->offHandLockedByTwoHand) {
            v.offHandItemId = oh->item.itemId;
            if (const auto* op = bakedDb_.getItemById(ProtoId(oh->item.itemId))) {
                v.offHandHandedness = op->handedness;
                if (op->handedness == WeaponHandedness::OffHandShield) {
                    v.hasShield = true;
                } else if (op->handedness == WeaponHandedness::OneHand) {
                    v.weaponVisualKind = 3;
                    v.offHandWeaponType = (op->weaponType != WeaponType::None)
                        ? op->weaponType
                        : InferWeaponTypeFromItem(op->idStr, op->nameKey, op->handedness, op->weaponRangeBonus);
                }
            }
            if (!oh->enchantId.empty()) {
                if (const auto* en = bakedDb_.getEnchantById(ProtoId(oh->enchantId))) {
                    v.hasOffHandEnchant = true;
                    v.offHandEnchantGlow = en->glowColor;
                }
            }
        }
        {
            auto fillArmor = [&](EquipSlot slot, ArmorSlotVisual& dst) {
                const auto& sl = eq->slots[static_cast<std::size_t>(slot)];
                if (!sl.has_value()) return;
                dst.equipped = true;
                dst.itemId = sl->item.itemId;
                if (const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId))) {
                    dst.setId = ip->setIdStr;
                    dst.armorClass = ip->armorClass;
                    dst.rarity = ip->rarity;
                    dst.itemLevel = ip->itemLevel;
                }
            };
            fillArmor(EquipSlot::Head, v.armorVisuals.head);
            fillArmor(EquipSlot::Shoulder, v.armorVisuals.shoulder);
            fillArmor(EquipSlot::Chest, v.armorVisuals.chest);
            fillArmor(EquipSlot::Legs, v.armorVisuals.legs);
            fillArmor(EquipSlot::Hands, v.armorVisuals.hands);
            fillArmor(EquipSlot::Feet, v.armorVisuals.feet);
        }
        {
            const auto* metaRest = registry_.try_get<UnitInstanceMetaComp>(e);
            const bool isResting = metaRest && (metaRest->foodRemainTicks > 0 || metaRest->drinkRemainTicks > 0);
            const auto* cmp = registry_.try_get<CombatComp>(e);
            const bool activeAttackAnim = cmp && (cmp->anim == AnimState::Attack || cmp->anim == AnimState::AttackCrit ||
                                                  cmp->anim == AnimState::Cast || cmp->attackAnimTicks > 0 ||
                                                  cmp->windupTicks > 0 || cmp->castAnimTicks > 0);
            const auto* mc = registry_.try_get<MountComp>(e);
            const bool isMounted = (mc && !mc->mountId.empty());
            const bool isDead = (cmp && cmp->anim == AnimState::Dead);
            v.weaponsUnsheathed = !isMounted && !isResting && !isDead &&
                                  (v.inCombat || activeAttackAnim);
        }
        for (const auto& [sid, cnt] : eq->activeSetCounts) {
            if (const auto* sp = bakedDb_.getSetById(ProtoId(sid))) {
                ActiveSetView asv;
                asv.setId = sid;
                asv.displayName = bakedDb_.stringTable().lookup(sp->nameKey);
                asv.equippedCount = cnt;
                asv.tier2Active = (cnt >= 2);
                asv.tier4Active = (cnt >= 4);
                asv.tier6Active = (cnt >= 6);
                asv.pieces2Hp = sp->pieces2Hp;
                asv.pieces2Armor = sp->pieces2Armor;
                asv.pieces2Crit = sp->pieces2Crit;
                asv.pieces2AspdPct = sp->pieces2AspdPct;
                asv.pieces4DmgPct = sp->pieces4DmgPct;
                asv.pieces4SpeedPct = sp->pieces4SpeedPct;
                asv.pieces4MagicRes = sp->pieces4MagicRes;
                asv.pieces4HpRegen = sp->pieces4HpRegen;
                asv.pieces6Hp = sp->pieces6Hp;
                asv.pieces6Armor = sp->pieces6Armor;
                asv.pieces6Crit = sp->pieces6Crit;
                asv.pieces6AspdPct = sp->pieces6AspdPct;
                asv.pieces6DmgPct = sp->pieces6DmgPct;
                asv.pieces6SpeedPct = sp->pieces6SpeedPct;
                asv.pieces6MagicRes = sp->pieces6MagicRes;
                asv.pieces6HpRegen = sp->pieces6HpRegen;
                asv.pieces6Str = sp->pieces6Str;
                asv.pieces6Agi = sp->pieces6Agi;
                asv.pieces6Int = sp->pieces6Int;
                asv.pieces6Sta = sp->pieces6Sta;
                asv.pieces6Spi = sp->pieces6Spi;
                asv.pieces2Hit = sp->pieces2Hit;
                asv.pieces4Hit = sp->pieces4Hit;
                asv.pieces6Hit = sp->pieces6Hit;
                asv.pieces2SpellHit = sp->pieces2SpellHit;
                asv.pieces4SpellHit = sp->pieces4SpellHit;
                asv.pieces6SpellHit = sp->pieces6SpellHit;
                asv.pieces2AttackPower = sp->pieces2AttackPower;
                asv.pieces4AttackPower = sp->pieces4AttackPower;
                asv.pieces6AttackPower = sp->pieces6AttackPower;
                asv.pieces2SpellDamage = sp->pieces2SpellDamage;
                asv.pieces4SpellDamage = sp->pieces4SpellDamage;
                asv.pieces6SpellDamage = sp->pieces6SpellDamage;
                asv.pieces4CritDamage = sp->pieces4CritDamage;
                asv.pieces6CritDamage = sp->pieces6CritDamage;
                asv.pieces2Haste = sp->pieces2Haste;
                asv.pieces4Haste = sp->pieces4Haste;
                asv.pieces6Haste = sp->pieces6Haste;
                asv.pieces2SpellHaste = sp->pieces2SpellHaste;
                asv.pieces4SpellHaste = sp->pieces4SpellHaste;
                asv.pieces6SpellHaste = sp->pieces6SpellHaste;
                asv.pieces2Resilience = sp->pieces2Resilience;
                asv.pieces4Resilience = sp->pieces4Resilience;
                asv.pieces6Resilience = sp->pieces6Resilience;
                v.activeSets.push_back(std::move(asv));
            }
        }
    }

    if (const auto* tree = registry_.try_get<TalentTreeComp>(e)) {
        std::string myClassKey = HeroClassKey(id.heroClass);
        // Show Class-Specific Talents FIRST, followed by Universal Talents!
        auto appendTalent = [&](const BakedTalentProto& tp) {
            TalentNodeView tv;
            tv.talentId = tp.idStr;
            tv.displayName = bakedDb_.stringTable().lookup(tp.nameKey);
            tv.branch = tp.branch;
            tv.classRestriction = tp.classRestriction;
            tv.isClassTalent = !tp.classRestriction.empty();
            tv.tier = tp.tier;
            tv.maxRank = tp.maxRank;
            tv.reqHeroLevel = tp.reqHeroLevel;
            tv.prereqId = tp.prereqTalentStr;
            if (!tp.prereqTalentStr.empty()) {
                if (const auto* pre = bakedDb_.getTalentById(ProtoId(tp.prereqTalentStr))) {
                    tv.prereqName = bakedDb_.stringTable().lookup(pre->nameKey);
                }
            }
            tv.strPerRank = tp.strPerRank;
            tv.agiPerRank = tp.agiPerRank;
            tv.intPerRank = tp.intPerRank;
            tv.staPerRank = tp.staPerRank;
            tv.spiPerRank = tp.spiPerRank;
            tv.hpPerRank = tp.hpPerRank;
            tv.armorPerRank = tp.armorPerRank;
            tv.critPerRank = tp.critPerRank;
            tv.dodgePerRank = tp.dodgePerRank;
            tv.dmgPctPerRank = tp.dmgPctPerRank;
            tv.spellPwrPerRank = tp.spellPwrPerRank;
            tv.attackPowerPerRank = tp.attackPowerPerRank;
            tv.spellDamagePerRank = tp.spellDamagePerRank;
            tv.hitPerRank = tp.hitPerRank;
            tv.spellHitPerRank = tp.spellHitPerRank;
            tv.parryPerRank = tp.parryPerRank;
            tv.blockChancePerRank = tp.blockChancePerRank;
            tv.blockValuePerRank = tp.blockValuePerRank;
            tv.healPctPerRank = tp.healPctPerRank;
            tv.spellDurationPctPerRank = tp.spellDurationPctPerRank;
            tv.mp5PerRank = tp.mp5PerRank;
            tv.threatPctPerRank = tp.threatPctPerRank;
            tv.spellHastePerRank = tp.spellHastePerRank;
            tv.meleeHastePerRank = tp.meleeHastePerRank;
            tv.rangedHastePerRank = tp.rangedHastePerRank;
            tv.hastePerRank = tp.hastePerRank;
            tv.weaponSkillPerRank = tp.weaponSkillPerRank;
            tv.reqBranchPoints = tp.reqBranchPoints;
            tv.branchPointsSpent = computeBranchPointsSpent(e, tp.branch, !tp.classRestriction.empty());
            tv.enhanceAbilityIds = tp.enhanceAbilityStr;
            if (!tp.enhanceAbilityStr.empty()) {
                std::size_t p = 0;
                while (p < tp.enhanceAbilityStr.size()) {
                    std::size_t comma = tp.enhanceAbilityStr.find(',', p);
                    std::string_view tok = (comma == std::string::npos)
                        ? std::string_view(tp.enhanceAbilityStr).substr(p)
                        : std::string_view(tp.enhanceAbilityStr).substr(p, comma - p);
                    while (!tok.empty() && tok.front() == ' ') tok.remove_prefix(1);
                    while (!tok.empty() && tok.back() == ' ') tok.remove_suffix(1);
                    if (!tok.empty()) {
                        if (!tv.enhanceAbilityNames.empty()) tv.enhanceAbilityNames += "、";
                        if (const auto* abp = bakedDb_.getAbilityById(ProtoId(tok))) {
                            tv.enhanceAbilityNames += bakedDb_.stringTable().lookup(abp->nameKey);
                        } else {
                            tv.enhanceAbilityNames += std::string(tok);
                        }
                    }
                    if (comma == std::string::npos) break;
                    p = comma + 1;
                }
            }
            tv.abilityDmgPctPerRank = tp.abilityDmgPctPerRank;
            tv.abilityCdPctPerRank = tp.abilityCdPctPerRank;
            tv.abilityManaPctPerRank = tp.abilityManaPctPerRank;
            tv.abilityCritPerRank = tp.abilityCritPerRank;
            tv.abilityRadiusPctPerRank = tp.abilityRadiusPctPerRank;
            tv.abilityRangePctPerRank = tp.abilityRangePctPerRank;
            tv.abilityCastTimePctPerRank = tp.abilityCastTimePctPerRank;
            tv.unlockAbilityId = tp.unlockAbilityStr;
            if (!tp.unlockAbilityStr.empty()) {
                if (const auto* abp = bakedDb_.getAbilityById(ProtoId(tp.unlockAbilityStr))) {
                    tv.unlockAbilityName = bakedDb_.stringTable().lookup(abp->nameKey);
                } else {
                    tv.unlockAbilityName = tp.unlockAbilityStr;
                }
            }
            tv.currentRank = tree->ranks.contains(tp.idStr) ? tree->ranks.at(tp.idStr) : 0;
            bool prereqOk = tp.prereqTalentStr.empty() ||
                            (tree->ranks.contains(tp.prereqTalentStr) && tree->ranks.at(tp.prereqTalentStr) > 0);
            bool branchPtsOk = (tv.branchPointsSpent >= tp.reqBranchPoints);
            tv.canLearn = (v.talentPoints > 0 && v.heroLevel >= tp.reqHeroLevel && tv.currentRank < tp.maxRank && prereqOk && branchPtsOk);
            v.talents.push_back(std::move(tv));
        };
        for (const auto& tp : bakedDb_.talents()) {
            if (!tp.classRestriction.empty() && tp.classRestriction == myClassKey) appendTalent(tp);
        }
        for (const auto& tp : bakedDb_.talents()) {
            if (tp.classRestriction.empty()) appendTalent(tp);
        }
    }

    v.marker = getUnitMarker(h);
    if (auto rcIt = deathRecap_.find(h.pack()); rcIt != deathRecap_.end()) {
        for (const auto& rc : rcIt->second) {
            if (rc.tick + 150 < tick_) continue; // 5s death-recap window
            DeathRecapHitView hv;
            hv.sourceName = rc.sourceName;
            hv.ability = rc.ability;
            hv.amount = rc.amount;
            hv.agoSec = static_cast<float>(tick_ - rc.tick) * kFixedDt;
            v.deathRecap.push_back(std::move(hv));
        }
    }

    return v;
}

std::vector<EntityHandle> SimWorld::allAliveUnits() const {
    return liveHandles_;
}

std::size_t SimWorld::aliveUnitCount() const {
    return liveHandles_.size();
}

void SimWorld::collectAudioOccluders(std::vector<AudioOccluder>& out) const {
    out.clear();
    out.reserve(liveHandles_.size() + interactables_.size() + terrain_.doodads().size());

    // Living units: a single body is a mild muffle, structures are near-walls.
    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.valid(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const float radius = std::max(0.35f, tf.radius);
        out.push_back({{tf.pos.x, tf.pos.y}, radius, id.isStructure ? 1.25f : 0.55f});
    }

    // Gates/portals and destructible props.
    for (const auto& inter : interactables_) {
        if (inter.destroyed || !inter.active) continue;
        float strength = 0.75f;
        if (inter.kind == InteractableKind::DestructibleGate) strength = 1.35f; // closed gate = portal low-pass
        else if (inter.kind == InteractableKind::Waygate) strength = 0.35f;
        else if (inter.kind == InteractableKind::DestructibleChest) strength = 0.90f;
        out.push_back({{inter.pos.x, inter.pos.y}, std::max(0.35f, inter.radius), strength});
    }

    // Trees, rocks, walls and fences: solid props, but not bushes/mushrooms/flowers.
    for (const auto& d : terrain_.doodads()) {
        if (!d.blocksPath) continue;
        if (d.kind == "bush" || d.kind == "mushroom" || d.kind == "flowers") continue;
        const float radius = std::max(0.45f, d.collisionRadius * 1.6f);
        out.push_back({{d.x, d.y}, radius, 0.65f});
    }
}

void SimWorld::collectAudioOccludersNear(Vec2 center, float maxRadius, std::vector<AudioOccluder>& out) const {
    out.clear();
    if (maxRadius <= 0.0f) return;
    const float rPad = maxRadius + 3.0f;
    const float rPad2 = rPad * rPad;

    // Living units near listener via spatial grid (avoids full-map scan on 720x720).
    for (EntityHandle h : spatialGrid_.queryRadius(center, rPad, -1)) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.valid(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const float radius = std::max(0.35f, tf.radius);
        out.push_back({{tf.pos.x, tf.pos.y}, radius, id.isStructure ? 1.25f : 0.55f});
    }

    for (const auto& inter : interactables_) {
        if (inter.destroyed || !inter.active) continue;
        if (Vec2::distanceSq(inter.pos, center) > rPad2) continue;
        float strength = 0.75f;
        if (inter.kind == InteractableKind::DestructibleGate) strength = 1.35f;
        else if (inter.kind == InteractableKind::Waygate) strength = 0.35f;
        else if (inter.kind == InteractableKind::DestructibleChest) strength = 0.90f;
        out.push_back({{inter.pos.x, inter.pos.y}, std::max(0.35f, inter.radius), strength});
    }

    for (const auto& d : terrain_.doodads()) {
        if (!d.blocksPath) continue;
        const float dx = d.x - center.x;
        const float dy = d.y - center.y;
        if (dx * dx + dy * dy > rPad2) continue;
        if (d.kind == "bush" || d.kind == "mushroom" || d.kind == "flowers") continue;
        const float radius = std::max(0.45f, d.collisionRadius * 1.6f);
        out.push_back({{d.x, d.y}, radius, 0.65f});
    }
}

void SimWorld::rebuildNavMesh(const std::vector<NavBridgeLink>& bridges) {
    navBridgeLinks_ = bridges;
    navMesh_.buildFromTerrain(terrain_, navBridgeLinks_);
    navMeshDirty_ = false;
}

void SimWorld::setInitialQuestsAndUi(std::vector<QuestDef> quests,
                                     std::vector<CinematicTrackDef> cinematics,
                                     std::vector<CustomUiWidgetDef> widgets) {
    quests_ = std::move(quests);
    cinematics_ = std::move(cinematics);
    customUiWidgets_ = std::move(widgets);
    trackedQuestId_.clear();
    refreshTrackedQuest();
}

bool SimWorld::canPlaceBuildingAt(float x, float y, float radius) const {
    if (x < 1.5f || y < 1.5f || x > terrain_.worldWidth() - 1.5f || y > terrain_.worldHeight() - 1.5f) return false;
    if (!terrain_.isWorldWalkable(x, y)) return false;
    // WE-style unbuildable terrain: a pathing flag makes the tile walkable but not constructible.
    const float sample = std::max(0.5f, radius * 0.75f);
    const float offsets[5][2] = {{0.0f, 0.0f}, {-sample, -sample}, {sample, -sample}, {-sample, sample}, {sample, sample}};
    for (const auto& o : offsets) {
        if (terrain_.pathingAtWorld(x + o[0], y + o[1]) & PathingFlags::NoBuild) return false;
    }
    for (EntityHandle h : liveHandles_) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        const auto& tf = registry_.get<TransformComp>(e);
        const float minD = tf.radius + radius;
        if (Vec2::distanceSq(tf.pos, {x, y}) < minD * minD) return false;
    }
    return true;
}

std::vector<EntityHandle> SimWorld::allPlayerBuildings(int32_t owner) const {
    std::vector<EntityHandle> out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.owner == owner && id.isStructure) out.push_back(h);
    }
    return out;
}

std::vector<EntityHandle> SimWorld::allPlayerWorkers(int32_t owner) const {
    std::vector<EntityHandle> out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.owner == owner && registry_.all_of<WorkerComp>(e)) out.push_back(h);
    }
    return out;
}

std::vector<EntityHandle> SimWorld::allGoldMines() const {
    std::vector<EntityHandle> out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && registry_.all_of<GoldMineComp>(e)) out.push_back(h);
    }
    return out;
}

std::vector<TrainQueueEntry> SimWorld::inspectTrainQueue(EntityHandle building) const {
    entt::entity e = resolveEntity(building);
    if (e == entt::null || !registry_.all_of<ProductionComp>(e)) return {};
    return registry_.get<ProductionComp>(e).queue;
}

float SimWorld::buildingConstructionRatio(EntityHandle building) const {
    entt::entity e = resolveEntity(building);
    if (e == entt::null) return 0.0f;
    if (const auto* cc = registry_.try_get<ConstructionComp>(e)) {
        return cc->complete ? 1.0f : std::clamp(static_cast<float>(cc->progressTicks) / static_cast<float>(std::max(1, cc->totalTicks)), 0.0f, 1.0f);
    }
    return 1.0f;
}

int32_t SimWorld::getFoodUsed(int32_t player) const {
    int32_t used = 0;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.owner != player) continue;
        if (id.protoIndex < bakedDb_.units().size()) {
            used += bakedDb_.units()[id.protoIndex].foodCost;
        }
    }
    return used;
}

int32_t SimWorld::getFoodCap(int32_t player) const {
    int32_t cap = 6; // Base supply
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || id.owner != player) continue;
        if (const auto* cc = registry_.try_get<ConstructionComp>(e); cc && !cc->complete) continue;
        if (id.protoIndex < bakedDb_.units().size()) {
            cap += bakedDb_.units()[id.protoIndex].foodProvided;
        }
    }
    return std::min(cap, 100);
}

bool SimWorld::orderHarvest(EntityHandle worker, EntityHandle targetOrMine, float fallbackX, float fallbackY) {
    entt::entity we = resolveEntity(worker);
    if (we == entt::null || !registry_.all_of<WorkerComp>(we)) return false;
    auto& wc = registry_.get<WorkerComp>(we);
    wc.buildTarget = kInvalidEntity;

    entt::entity me = resolveEntity(targetOrMine);
    if (me != entt::null && registry_.all_of<GoldMineComp>(me)) {
        wc.harvestingGold = true;
        wc.resourceTarget = targetOrMine;
        wc.resourcePos = registry_.get<TransformComp>(me).pos;
    } else {
        wc.harvestingGold = false;
        wc.resourceTarget = kInvalidEntity;
        wc.resourcePos = {fallbackX, fallbackY};
    }
    wc.phase = WorkerPhase::MovingToResource;
    orderMoveTo(worker, wc.resourcePos.x, wc.resourcePos.y);
    return true;
}

EntityHandle SimWorld::constructBuilding(EntityHandle worker, std::string_view buildingProtoId, float x, float y) {
    entt::entity we = resolveEntity(worker);
    if (we == entt::null || !registry_.all_of<WorkerComp>(we)) return kInvalidEntity;
    const auto& wid = registry_.get<UnitIdentityComp>(we);
    if (wid.dead || wid.owner <= 0 || wid.owner >= 8) return kInvalidEntity;

    const auto* bp = bakedDb_.getUnitById(ProtoId(buildingProtoId));
    if (!bp || !bp->isStructure) return kInvalidEntity;
    if (!unitRequirementsMet(wid.owner, buildingProtoId)) return kInvalidEntity;
    if (!canPlaceBuildingAt(x, y, bp->collisionRadius)) return kInvalidEntity;

    auto pIdx = static_cast<std::size_t>(wid.owner);
    if (playerGold_[pIdx] < bp->goldCost || playerLumber_[pIdx] < bp->lumberCost) return kInvalidEntity;
    playerGold_[pIdx] -= bp->goldCost;
    playerLumber_[pIdx] -= bp->lumberCost;

    EntityHandle bh = createUnit(wid.owner, buildingProtoId, x, y);
    if (!bh.valid()) return kInvalidEntity;
    entt::entity be = resolveEntity(bh);
    if (be != entt::null) {
        int32_t totalTicks = std::max(30, static_cast<int32_t>(bp->buildTimeSec * 30.0f));
        registry_.emplace<ConstructionComp>(be, ConstructionComp{false, 1, totalTicks});
        auto& bst = registry_.get<StatsComp>(be);
        bst.hp = std::max(10.0f, static_cast<float>(bst.maxHp.value()) * 0.1f);
    }

    auto& wc = registry_.get<WorkerComp>(we);
    wc.buildTarget = bh;
    wc.phase = WorkerPhase::Building;
    orderMoveTo(worker, x, y);
    showFloatingText("开始建造 " + bakedDb_.stringTable().lookup(bp->nameKey), x, y);
    return bh;
}

namespace {
bool HasCompletedBuilding(const entt::registry& reg, int32_t owner, std::string_view protoId) {
    auto view = reg.view<UnitIdentityComp>();
    for (auto e : view) {
        const auto& id = view.get<UnitIdentityComp>(e);
        if (id.dead || id.owner != owner || !id.isStructure) continue;
        if (id.protoId != ProtoId(protoId)) continue;
        if (const auto* cc = reg.try_get<ConstructionComp>(e); cc && !cc->complete) continue;
        return true;
    }
    return false;
}

// Tech-tree upgrade requirements accept "id" (level >= 1) or "id:2" / "id@2" (level >= 2),
// matching the CSV field format authors can type in the object editor.
bool MeetsUpgradeRequirement(const std::map<std::string, int32_t>& known, std::string_view req) {
    std::string id(req);
    int32_t needLevel = 1;
    const auto split = id.find_last_of(":@");
    if (split != std::string::npos && split + 1 < id.size()) {
        int32_t parsed = 0;
        bool digits = true;
        for (std::size_t i = split + 1; i < id.size(); ++i) {
            if (id[i] < '0' || id[i] > '9') { digits = false; break; }
            parsed = parsed * 10 + (id[i] - '0');
        }
        if (digits && parsed > 0) {
            needLevel = parsed;
            id.resize(split);
        }
    }
    const auto it = known.find(id);
    return it != known.end() && it->second >= needLevel;
}
} // namespace

bool SimWorld::unitRequirementsMet(int32_t player, std::string_view unitProtoId) const {
    if (!isTechAvailable(player, unitProtoId)) return false;
    if (player <= 0 || player >= 8) return false;
    const auto* up = bakedDb_.getUnitById(ProtoId(unitProtoId));
    if (!up) return false;
    for (const auto& req : up->requiresBuildings) {
        if (!HasCompletedBuilding(registry_, player, req)) return false;
    }
    for (const auto& req : up->requiresUpgrades) {
        const auto& known = playerUpgrades_[static_cast<std::size_t>(player)];
        if (!MeetsUpgradeRequirement(known, req)) return false;
    }
    return true;
}

bool SimWorld::upgradeRequirementsMet(int32_t player, std::string_view upgradeId) const {
    if (!isTechAvailable(player, upgradeId)) return false;
    if (player <= 0 || player >= 8) return false;
    const auto* up = bakedDb_.getUpgradeById(ProtoId(upgradeId));
    if (!up) return false;
    for (const auto& req : up->requiresBuildings) {
        if (!HasCompletedBuilding(registry_, player, req)) return false;
    }
    for (const auto& req : up->requiresUpgrades) {
        const auto& known = playerUpgrades_[static_cast<std::size_t>(player)];
        if (!MeetsUpgradeRequirement(known, req)) return false;
    }
    return true;
}

bool SimWorld::trainUnit(EntityHandle building, std::string_view unitProtoId) {
    entt::entity be = resolveEntity(building);
    if (be == entt::null || !registry_.all_of<ProductionComp>(be)) return false;
    const auto& bid = registry_.get<UnitIdentityComp>(be);
    if (bid.dead || bid.owner <= 0 || bid.owner >= 8) return false;
    if (const auto* cc = registry_.try_get<ConstructionComp>(be); cc && !cc->complete) return false;

    const auto* up = bakedDb_.getUnitById(ProtoId(unitProtoId));
    if (!up) return false;
    if (!unitRequirementsMet(bid.owner, unitProtoId)) return false;
    auto& prod = registry_.get<ProductionComp>(be);
    if (prod.queue.size() >= 5) return false;

    int32_t queuedFood = 0;
    for (const auto& q : prod.queue) {
        if (const auto* qp = bakedDb_.getUnitById(ProtoId(q.unitProtoId))) queuedFood += qp->foodCost;
    }
    if (getFoodUsed(bid.owner) + queuedFood + up->foodCost > getFoodCap(bid.owner)) return false;

    auto pIdx = static_cast<std::size_t>(bid.owner);
    if (playerGold_[pIdx] < up->goldCost || playerLumber_[pIdx] < up->lumberCost) return false;
    playerGold_[pIdx] -= up->goldCost;
    playerLumber_[pIdx] -= up->lumberCost;

    int32_t ticks = std::max(30, static_cast<int32_t>(up->buildTimeSec * 30.0f));
    prod.queue.push_back({up->idStr, ticks, ticks});
    return true;
}

void SimWorld::applyPlayerUpgradesToUnit(entt::entity e, int32_t owner) {
    if (owner <= 0 || owner >= 8) return;
    auto& st = registry_.get<StatsComp>(e);
    constexpr uint64_t kUpgradeModBase = 900000ULL;
    uint64_t slot = 0;
    for (const auto& up : bakedDb_.upgrades()) {
        uint64_t srcId = kUpgradeModBase + (slot++);
        st.attackDamage.removeBySource(srcId);
        st.armor.removeBySource(srcId);
        st.spellPower.removeBySource(srcId);
        auto it = playerUpgrades_[static_cast<std::size_t>(owner)].find(up.idStr);
        int32_t lvl = (it != playerUpgrades_[static_cast<std::size_t>(owner)].end()) ? it->second : 0;
        if (lvl > 0) {
            if (up.damagePerLevel > 0.0f) st.attackDamage.addModifier({srcId, ModifierOp::Flat, up.damagePerLevel * lvl, 0});
            if (up.armorPerLevel > 0.0f) st.armor.addModifier({srcId, ModifierOp::Flat, up.armorPerLevel * lvl, 0});
            if (up.spellPwrPerLevel > 0.0f) st.spellPower.addModifier({srcId, ModifierOp::Flat, up.spellPwrPerLevel * lvl, 0});
        }
    }
}

bool SimWorld::researchUpgrade(int32_t player, std::string_view upgradeId) {
    if (player <= 0 || player >= 8) return false;
    const auto* up = bakedDb_.getUpgradeById(ProtoId(upgradeId));
    if (!up) return false;
    auto pIdx = static_cast<std::size_t>(player);
    if (!upgradeRequirementsMet(player, upgradeId)) return false;
    int32_t curLv = playerUpgrades_[pIdx][up->idStr];
    if (curLv >= up->maxLevel) return false;
    int32_t gCost = up->goldCost + curLv * 60;
    int32_t lCost = up->lumberCost + curLv * 30;
    if (playerGold_[pIdx] < gCost || playerLumber_[pIdx] < lCost) return false;
    playerGold_[pIdx] -= gCost;
    playerLumber_[pIdx] -= lCost;
    playerUpgrades_[pIdx][up->idStr] = curLv + 1;

    // Immediately upgrade all live units owned by this player via zero-drift ModifierStack!
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.owner == player) applyPlayerUpgradesToUnit(e, player);
    }
    showFloatingText("科技完成: " + bakedDb_.stringTable().lookup(up->nameKey) + " Lv." + std::to_string(curLv + 1), 24.0f, 16.0f);
    return true;
}

int32_t SimWorld::getUpgradeLevel(int32_t player, std::string_view upgradeId) const {
    if (player <= 0 || player >= 8) return 0;
    const auto& m = playerUpgrades_[static_cast<std::size_t>(player)];
    auto it = m.find(std::string(upgradeId));
    return it != m.end() ? it->second : 0;
}

void SimWorld::updateWorkersAndProduction() {
    // 1. Building Training Queues
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<ProductionComp>(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        if (const auto* cc = registry_.try_get<ConstructionComp>(e); cc && !cc->complete) continue;
        auto& prod = registry_.get<ProductionComp>(e);
        if (prod.queue.empty()) continue;

        auto& front = prod.queue.front();
        if (--front.remainingTicks <= 0) {
            std::string protoId = front.unitProtoId;
            prod.queue.erase(prod.queue.begin());
            const auto& tf = registry_.get<TransformComp>(e);
            Vec2 sp = prod.hasRally ? prod.rallyPoint : Vec2{tf.pos.x - 1.8f, tf.pos.y};
            EntityHandle nu = createUnit(id.owner, protoId, sp.x, sp.y);
            if (nu.valid()) {
                showFloatingText("训练完成!", sp.x, sp.y);
            }
        }
    }

    // 2. Worker Harvesting & Building Construction FSM
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null || !registry_.all_of<WorkerComp>(e)) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead) continue;
        auto& wc = registry_.get<WorkerComp>(e);
        const auto& tf = registry_.get<TransformComp>(e);

        if (wc.phase == WorkerPhase::Building) {
            entt::entity be = resolveEntity(wc.buildTarget);
            if (be == entt::null || !registry_.all_of<ConstructionComp>(be)) {
                wc.phase = WorkerPhase::Idle;
                wc.buildTarget = kInvalidEntity;
                continue;
            }
            const auto& btf = registry_.get<TransformComp>(be);
            if (Vec2::distance(tf.pos, btf.pos) <= btf.radius + 1.6f) {
                auto& cc = registry_.get<ConstructionComp>(be);
                auto& bst = registry_.get<StatsComp>(be);
                ++cc.progressTicks;
                float frac = static_cast<float>(cc.progressTicks) / static_cast<float>(std::max(1, cc.totalTicks));
                bst.hp = std::min(static_cast<float>(bst.maxHp.value()),
                                  static_cast<float>(bst.maxHp.value()) * (0.1f + 0.9f * frac));
                if (cc.progressTicks >= cc.totalTicks) {
                    cc.complete = true;
                    bst.hp = static_cast<float>(bst.maxHp.value());
                    wc.phase = WorkerPhase::Idle;
                    wc.buildTarget = kInvalidEntity;
                    showFloatingText("建筑完工!", btf.pos.x, btf.pos.y);
                }
            }
            continue;
        }

        if (wc.phase == WorkerPhase::MovingToResource) {
            if (Vec2::distance(tf.pos, wc.resourcePos) <= 2.4f) {
                wc.phase = WorkerPhase::Harvesting;
                wc.gatherTicksRemaining = 45; // 1.5s gather cycle
            }
        } else if (wc.phase == WorkerPhase::Harvesting) {
            if (--wc.gatherTicksRemaining <= 0) {
                if (wc.harvestingGold) {
                    entt::entity me = resolveEntity(wc.resourceTarget);
                    if (me != entt::null && registry_.all_of<GoldMineComp>(me)) {
                        auto& gm = registry_.get<GoldMineComp>(me);
                        int32_t take = std::min(10, gm.goldRemaining);
                        gm.goldRemaining -= take;
                        wc.carryAmount = take;
                        if (take <= 0) {
                            // Mine is empty: stop harvesting instead of conjuring gold.
                            wc.phase = WorkerPhase::Idle;
                            wc.resourceTarget = kInvalidEntity;
                            continue;
                        }
                    } else {
                        // Mine was destroyed/removed: cancel the harvest order.
                        wc.phase = WorkerPhase::Idle;
                        wc.resourceTarget = kInvalidEntity;
                        continue;
                    }
                } else {
                    wc.carryAmount = 10;
                }
                // Find nearest player Town Hall to return cargo
                Vec2 dropPos = {24.0f, 16.0f};
                float bestD = 1e9f;
                for (EntityHandle th : liveHandlesSnapshot()) {
                    entt::entity te = resolveEntity(th);
                    if (te == entt::null) continue;
                    const auto& tid = registry_.get<UnitIdentityComp>(te);
                    if (tid.dead || tid.owner != id.owner) continue;
                    if (tid.protoIndex < bakedDb_.units().size() && bakedDb_.units()[tid.protoIndex].isTownHall) {
                        float d = Vec2::distance(tf.pos, registry_.get<TransformComp>(te).pos);
                        if (d < bestD) { bestD = d; dropPos = registry_.get<TransformComp>(te).pos; }
                    }
                }
                wc.phase = WorkerPhase::ReturningCargo;
                orderMoveTo(h, dropPos.x, dropPos.y);
            }
        } else if (wc.phase == WorkerPhase::ReturningCargo) {
            // Deposit cargo as soon as worker reaches Town Hall proximity (accounts for solid building collider radius!)
            const auto& ord = registry_.get<OrderComp>(e);
            bool nearDropOff = (ord.kind == OrderKind::Idle);
            if (!nearDropOff) {
                for (EntityHandle th : liveHandlesSnapshot()) {
                    entt::entity te = resolveEntity(th);
                    if (te == entt::null) continue;
                    const auto& tid = registry_.get<UnitIdentityComp>(te);
                    if (tid.dead || tid.owner != id.owner) continue;
                    if (tid.protoIndex < bakedDb_.units().size() && bakedDb_.units()[tid.protoIndex].isTownHall) {
                        const auto& ttf = registry_.get<TransformComp>(te);
                        if (Vec2::distance(tf.pos, ttf.pos) <= ttf.radius + tf.radius + 1.35f) {
                            nearDropOff = true;
                            break;
                        }
                    }
                }
            }
            if (nearDropOff) {
                if (wc.carryAmount > 0 && id.owner > 0 && id.owner < 8) {
                    if (wc.harvestingGold) {
                        addGold(id.owner, wc.carryAmount);
                        showFloatingText("+" + std::to_string(wc.carryAmount) + " 金币", tf.pos.x, tf.pos.y);
                    } else {
                        addLumber(id.owner, wc.carryAmount);
                        showFloatingText("+" + std::to_string(wc.carryAmount) + " 木材", tf.pos.x, tf.pos.y);
                    }
                }
                wc.carryAmount = 0;
                wc.phase = WorkerPhase::MovingToResource;
                orderMoveTo(h, wc.resourcePos.x, wc.resourcePos.y);
            }
        }
    }
}

void SimWorld::createQuest(std::string_view questId, std::string_view title, std::string_view desc,
                           int32_t rewardGold, int32_t rewardExp) {
    for (auto& q : quests_) {
        if (q.id == questId) {
            q.title = std::string(title);
            q.description = std::string(desc);
            q.rewardGold = rewardGold;
            q.rewardExp = rewardExp;
            refreshTrackedQuest();
            return;
        }
    }
    QuestDef q;
    q.id = std::string(questId);
    q.title = std::string(title);
    q.description = std::string(desc);
    q.rewardGold = rewardGold;
    q.rewardExp = rewardExp;
    quests_.push_back(std::move(q));
    refreshTrackedQuest();
}

void SimWorld::updateQuestObjective(std::string_view questId, int32_t objIdx, int32_t delta) {
    for (auto& q : quests_) {
        if (q.id != questId || q.completed || q.failed) continue;
        if (objIdx >= 0 && objIdx < static_cast<int32_t>(q.objectives.size())) {
            auto& obj = q.objectives[static_cast<std::size_t>(objIdx)];
            obj.current = std::clamp(obj.current + delta, 0, std::max(1, obj.target));
            if (obj.current >= obj.target) obj.completed = true;
        }
        onQuestObjectivesChanged(q, 1, getMainHero(1));
        return;
    }
}

void SimWorld::onQuestObjectivesChanged(QuestDef& q, int32_t player, EntityHandle hero) {
    EventContext ctx;
    ctx.eventName = "OnQuestObjectiveUpdated";
    ctx.eventText = q.id;
    ctx.triggeringPlayer = player;
    ctx.triggeringUnit = hero;
    deferredEvents_.push_back({"OnQuestObjectiveUpdated", "", ctx});

    if (!q.objectives.empty() && q.allObjectivesCompleted()) {
        if (!q.requireTurnIn) {
            completeQuestInternal(q.id, player, hero);
            return;
        }
        if (hero.valid()) {
            if (auto he = resolveEntity(hero); he != entt::null) {
                auto pos = registry_.get<TransformComp>(he).pos;
                showFloatingText("任务目标完成，可交付: " + q.title, pos.x, pos.y);
            }
        }
    }
    refreshTrackedQuest();
}

void SimWorld::completeQuest(std::string_view questId) {
    completeQuestInternal(questId, 1, getMainHero(1));
}

void SimWorld::completeQuestInternal(std::string_view questId, int32_t player, EntityHandle hero) {
    for (auto& q : quests_) {
        if (q.id != questId || q.completed || q.failed) continue;
        q.completed = true;
        for (auto& obj : q.objectives) { obj.current = obj.target; obj.completed = true; }
        grantQuestRewards(q, player, hero);
        refreshTrackedQuest();
        return;
    }
}

void SimWorld::grantQuestRewards(const QuestDef& q, int32_t player, EntityHandle hero) {
    if (player < 0 || player >= 8) player = 1;
    if (!hero.valid() || getUnitOwner(hero) != player) hero = getMainHero(player);

    Vec2 pos{24.0f, 16.0f};
    if (auto he = resolveEntity(hero); he != entt::null) pos = registry_.get<TransformComp>(he).pos;

    if (q.rewardGold > 0) addGold(player, q.rewardGold);
    if (!q.rewardRepFaction.empty() && q.rewardRepAmount != 0) {
        addReputation(player, q.rewardRepFaction, q.rewardRepAmount);
    }
    const int32_t expGain = std::max(0, q.rewardExp);
    if (expGain > 0) {
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner == player) addHeroExp(h, expGain);
        }
    }
    if (q.rewardSkillPoints != 0 || q.rewardTalentPoints != 0) {
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !id.isHero || id.owner != player) continue;
            if (auto* prog = registry_.try_get<HeroProgressComp>(e)) {
                prog->skillPoints += q.rewardSkillPoints;
                prog->talentPoints += q.rewardTalentPoints;
            }
        }
    }

    std::string summary;
    if (q.rewardGold > 0) summary += "+" + std::to_string(q.rewardGold) + "金 ";
    if (expGain > 0) summary += "+" + std::to_string(expGain) + "经验 ";
    if (q.rewardSkillPoints > 0) summary += "+" + std::to_string(q.rewardSkillPoints) + "技能点 ";
    if (q.rewardTalentPoints > 0) summary += "+" + std::to_string(q.rewardTalentPoints) + "天赋点 ";
    if (!q.rewardRepFaction.empty() && q.rewardRepAmount != 0) {
        const auto* fp = bakedDb_.getFactionById(ProtoId(q.rewardRepFaction));
        const std::string fname = fp ? bakedDb_.stringTable().lookup(fp->nameKey) : q.rewardRepFaction;
        summary += (q.rewardRepAmount > 0 ? "+" : "") + std::to_string(q.rewardRepAmount) + "[" + fname + "]声望 ";
    }

    // 发放物品奖励：背包满时掉落在英雄脚下，避免奖励丢失；发放期间暂停收集目标推进。
    const bool prevSuppress = suppressQuestProgress_;
    suppressQuestProgress_ = true;
    for (const auto& ri : q.rewardItems) {
        if (ri.itemId.empty()) continue;
        const int32_t cnt = std::max(1, ri.count);
        for (int32_t i = 0; i < cnt; ++i) {
            if (!(hero.valid() && giveItem(hero, ri.itemId))) spawnGroundItem(ri.itemId, pos.x, pos.y);
        }
        const auto* ip = bakedDb_.getItemById(ProtoId(ri.itemId));
        std::string nm = ip ? bakedDb_.stringTable().lookup(ip->nameKey) : ri.itemId;
        summary += "[" + nm + "×" + std::to_string(cnt) + "] ";
    }
    suppressQuestProgress_ = prevSuppress;

    showFloatingText("任务完成: " + q.title + " (" + summary + ")", pos.x, pos.y);

    EventContext ctx;
    ctx.eventName = "OnQuestCompleted";
    ctx.eventText = q.id;
    ctx.triggeringPlayer = player;
    ctx.triggeringUnit = hero;
    ctx.targetX = pos.x;
    ctx.targetY = pos.y;
    deferredEvents_.push_back({"OnQuestCompleted", "", ctx});
}

bool SimWorld::acceptQuest(std::string_view questId, EntityHandle hero) {
    for (auto& q : quests_) {
        if (q.id != questId) continue;
        if (q.failed) return false;
        if (q.completed && !q.repeatable) return false;
        if (q.reqLevel > 0 && getHeroLevel(hero) < q.reqLevel) return false;
        if (!q.prereqQuestId.empty()) {
            bool prereqDone = false;
            for (const auto& pq : quests_) {
                if (pq.id == q.prereqQuestId && pq.completed) { prereqDone = true; break; }
            }
            if (!prereqDone) return false;
        }
        if (q.repeatable && (q.completed || q.failed)) {
            q.completed = false;
            q.failed = false;
            for (auto& obj : q.objectives) { obj.current = 0; obj.completed = false; }
        }
        q.discovered = true;
        refreshTrackedQuest();

        const int32_t owner = hero.valid() ? getUnitOwner(hero) : 1;
        Vec2 pos{24.0f, 16.0f};
        if (auto he = resolveEntity(hero); he != entt::null) pos = registry_.get<TransformComp>(he).pos;
        showFloatingText("接取任务: " + q.title, pos.x, pos.y);

        EventContext ctx;
        ctx.eventName = "OnQuestAccepted";
        ctx.eventText = q.id;
        ctx.triggeringPlayer = owner;
        ctx.triggeringUnit = hero;
        deferredEvents_.push_back({"OnQuestAccepted", "", ctx});
        return true;
    }
    return false;
}

void SimWorld::failQuest(std::string_view questId) {
    for (auto& q : quests_) {
        if (q.id != questId || q.completed || q.failed) continue;
        q.failed = true;
        refreshTrackedQuest();
        showFloatingText("任务失败: " + q.title, 24.0f, 16.0f);
        EventContext ctx;
        ctx.eventName = "OnQuestFailed";
        ctx.eventText = q.id;
        ctx.triggeringPlayer = 1;
        deferredEvents_.push_back({"OnQuestFailed", "", ctx});
        return;
    }
}

void SimWorld::addQuestObjective(std::string_view questId, std::string_view desc, int32_t target) {
    for (auto& q : quests_) {
        if (q.id != questId) continue;
        QuestObjective obj;
        obj.description = std::string(desc);
        obj.target = std::max(1, target);
        q.objectives.push_back(std::move(obj));
        return;
    }
}

void SimWorld::advanceQuestObjectives(QuestObjectiveType type, std::string_view targetId, int32_t delta,
                                      int32_t player, EntityHandle hero) {
    if (delta <= 0 || suppressQuestProgress_) return;
    for (std::size_t qi = 0; qi < quests_.size(); ++qi) {
        QuestDef& q = quests_[qi];
        if (!q.discovered || q.completed || q.failed) continue;
        bool changed = false;
        for (auto& obj : q.objectives) {
            if (obj.completed || obj.type != type) continue;
            if (!obj.targetId.empty() && obj.targetId != targetId) continue;
            const int32_t tgt = std::max(1, obj.target);
            obj.current = std::clamp(obj.current + delta, 0, tgt);
            if (obj.current >= tgt) obj.completed = true;
            changed = true;
        }
        if (!changed) continue;
        onQuestObjectivesChanged(q, player, hero);
    }
}

void SimWorld::notifyQuestItemCollected(EntityHandle h, std::string_view itemId) {
    if (suppressQuestProgress_ || itemId.empty()) return;
    const int32_t owner = getUnitOwner(h);
    if (owner < 1 || owner > 6) return;
    advanceQuestObjectives(QuestObjectiveType::Collect, itemId, 1, owner, h);
}

std::string SimWorld::dialogueChoiceKey(const DialogueChoiceDef& ch) const {
    const DialogueNodeDef* node = currentDialogueNode();
    if (!node) return {};
    for (std::size_t i = 0; i < node->choices.size(); ++i) {
        if (&node->choices[i] == &ch) {
            return activeDialogue_.dialogueId + "|" + activeDialogue_.currentNodeId + "|" + std::to_string(i);
        }
    }
    return {};
}

bool SimWorld::isDialogueChoiceClaimed(const DialogueChoiceDef& ch) const {
    if (!ch.once) return false;
    if (ch.rewardGold <= 0 && ch.giveItemId.empty()) return false;
    const std::string key = dialogueChoiceKey(ch);
    return !key.empty() && usedDialogueChoices_.contains(key);
}

void SimWorld::refreshTrackedQuest() {
    // Keep tracking the current quest while it is still active; otherwise track the first active
    // discovered primary quest, falling back to the first active discovered quest.
    for (const auto& q : quests_) {
        if (q.id == trackedQuestId_ && !q.completed && !q.failed) return;
    }
    trackedQuestId_.clear();
    const QuestDef* fallback = nullptr;
    for (const auto& q : quests_) {
        if (q.completed || q.failed || !q.discovered) continue;
        if (q.primary) { trackedQuestId_ = q.id; return; }
        if (!fallback) fallback = &q;
    }
    if (fallback) trackedQuestId_ = fallback->id;
}

bool SimWorld::setTrackedQuest(std::string_view questId) {
    if (questId.empty()) {
        trackedQuestId_.clear();
        return true;
    }
    for (const auto& q : quests_) {
        if (q.id == questId && !q.completed && !q.failed && q.discovered) {
            trackedQuestId_ = q.id;
            return true;
        }
    }
    return false;
}

bool SimWorld::playCinematic(std::string_view trackId) {
    for (const auto& tr : cinematics_) {
        if (tr.id == trackId && !tr.keyframes.empty()) {
            activeCinematic_.active = true;
            activeCinematic_.trackId = tr.id;
            activeCinematic_.elapsedSec = 0.0f;
            activeCinematic_.durationSec = std::max(1.0f, tr.keyframes.back().timeSec + 2.0f);
            activeCinematic_.currentTarget = tr.keyframes.front().cameraTarget;
            activeCinematic_.currentDistance = tr.keyframes.front().distance;
            activeCinematic_.currentYaw = tr.keyframes.front().yaw;
            activeCinematic_.currentPitch = tr.keyframes.front().pitch;
            activeCinematic_.speaker = tr.keyframes.front().speaker;
            activeCinematic_.subtitle = tr.keyframes.front().subtitle;
            activeCinematic_.currentFovDeg = tr.keyframes.front().fovDeg > 0.5f ? tr.keyframes.front().fovDeg : 0.0f;
            activeCinematic_.currentRollDeg = tr.keyframes.front().rollDeg;
            activeCinematic_.subtitleVisible = true;
            return true;
        }
    }
    return false;
}

void SimWorld::updateCinematicState() {
    if (!activeCinematic_.active) return;
    const CinematicTrackDef* track = nullptr;
    for (const auto& tr : cinematics_) {
        if (tr.id == activeCinematic_.trackId) { track = &tr; break; }
    }
    if (!track || track->keyframes.empty()) {
        activeCinematic_.active = false;
        return;
    }
    activeCinematic_.elapsedSec += kFixedDt;
    if (activeCinematic_.elapsedSec >= activeCinematic_.durationSec) {
        activeCinematic_.active = false;
        return;
    }

    const auto& kfs = track->keyframes;
    std::size_t idx = 0;
    while (idx + 1 < kfs.size() && kfs[idx + 1].timeSec <= activeCinematic_.elapsedSec) ++idx;
    const auto& a = kfs[idx];
    activeCinematic_.speaker = a.speaker;
    activeCinematic_.subtitle = a.subtitle;
    activeCinematic_.subtitleVisible = a.subtitleDuration <= 0.05f ||
        (activeCinematic_.elapsedSec - a.timeSec) <= a.subtitleDuration;
    if (idx + 1 < kfs.size()) {
        const auto& b = kfs[idx + 1];
        float span = std::max(0.01f, b.timeSec - a.timeSec);
        float t = std::clamp((activeCinematic_.elapsedSec - a.timeSec) / span, 0.0f, 1.0f);
        float eased = t;
        if (a.easeMode == 0.0f) eased = t;
        else if (a.easeMode == 2.0f) eased = t < 0.5f ? 4.0f * t * t * t : 1.0f - std::pow(-2.0f * t + 2.0f, 3.0f) * 0.5f;
        else eased = t * t * (3.0f - 2.0f * t); // smoothstep (default)
        activeCinematic_.currentTarget = a.cameraTarget * (1.0f - eased) + b.cameraTarget * eased;
        activeCinematic_.currentDistance = a.distance * (1.0f - eased) + b.distance * eased;
        activeCinematic_.currentYaw = a.yaw * (1.0f - eased) + b.yaw * eased;
        activeCinematic_.currentPitch = a.pitch * (1.0f - eased) + b.pitch * eased;
        const float fovA = a.fovDeg > 0.5f ? a.fovDeg : 0.0f;
        const float fovB = b.fovDeg > 0.5f ? b.fovDeg : fovA;
        activeCinematic_.currentFovDeg = fovA <= 0.0f ? 0.0f : fovA * (1.0f - eased) + fovB * eased;
        activeCinematic_.currentRollDeg = a.rollDeg * (1.0f - eased) + b.rollDeg * eased;
    } else {
        activeCinematic_.currentTarget = a.cameraTarget;
        activeCinematic_.currentDistance = a.distance;
        activeCinematic_.currentYaw = a.yaw;
        activeCinematic_.currentPitch = a.pitch;
        activeCinematic_.currentFovDeg = a.fovDeg > 0.5f ? a.fovDeg : 0.0f;
        activeCinematic_.currentRollDeg = a.rollDeg;
    }
}

void SimWorld::setUiWidgetText(std::string_view widgetId, std::string_view text) {
    for (auto& w : customUiWidgets_) if (w.id == widgetId) { w.text = std::string(text); return; }
}

void SimWorld::setUiWidgetVisible(std::string_view widgetId, bool visible) {
    for (auto& w : customUiWidgets_) if (w.id == widgetId) { w.visible = visible; return; }
}

EntityHandle SimWorld::getUnitByTag(std::string_view tag) const {
    if (tag.empty()) return kInvalidEntity;
    for (EntityHandle h : liveHandlesSnapshot()) {
        const entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto* id = registry_.try_get<UnitIdentityComp>(e);
        if (id && !id->dead && id->instanceTag == tag) return h;
    }
    return kInvalidEntity;
}

std::vector<EntityHandle> SimWorld::getUnitsByTag(std::string_view tag) const {
    std::vector<EntityHandle> out;
    if (tag.empty()) return out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        const entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto* id = registry_.try_get<UnitIdentityComp>(e);
        if (id && !id->dead && id->instanceTag == tag) out.push_back(h);
    }
    return out;
}

bool SimWorld::setUnitTag(EntityHandle h, std::string_view tag) {
    const entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp>(e)) return false;
    registry_.get<UnitIdentityComp>(e).instanceTag = std::string(tag);
    return true;
}

std::string SimWorld::getUnitTag(EntityHandle h) const {
    const entt::entity e = resolveEntity(h);
    if (e == entt::null) return {};
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    return id ? id->instanceTag : std::string{};
}

bool SimWorld::isTechAvailable(int32_t player, std::string_view protoId) const {
    const std::string key = std::to_string(player) + ":" + std::string(protoId);
    const auto it = rules_.techAvailability.find(key);
    return it == rules_.techAvailability.end() ? true : it->second;
}

void SimWorld::setTechAvailability(int32_t player, std::string_view protoId, bool available) {
    const std::string key = std::to_string(player) + ":" + std::string(protoId);
    rules_.techAvailability[key] = available;
}

void SimWorld::updateCustomUiBindings() {
    if (customUiWidgets_.empty()) return;
    bool anyBound = false;
    for (const auto& w : customUiWidgets_) {
        if (w.bindTarget != "none" && (w.bindTarget == "hero_hp" || w.bindTarget == "hero_mana" ||
                                       w.bindTarget == "boss_hp" || w.bindTarget == "wave_progress")) {
            anyBound = true;
            break;
        }
    }
    if (!anyBound) return;

    // Find player-1 living hero (or first living hero overall) once for hero bindings.
    entt::entity heroE = entt::null;
    entt::entity anyHeroE = entt::null;
    entt::entity bossE = entt::null;
    float bossHpRatio = 0.0f;
    int bestBossScore = -1;
    const auto units = liveHandlesSnapshot();
    for (EntityHandle h : units) {
        const entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto* id = registry_.try_get<UnitIdentityComp>(e);
        const auto* st = registry_.try_get<StatsComp>(e);
        if (!id || id->dead || !st) continue;
        if (id->isHero) {
            if (anyHeroE == entt::null) anyHeroE = e;
            if (id->owner == 1 && heroE == entt::null) heroE = e;
        }
        const bool isBoss = (id->unitRank == UnitRank::Boss) || isBossImmuneToCc(e);
        const bool isEnemy = alliance_.isEnemy(fogViewerPlayer_, id->owner);
        if (isBoss && isEnemy) {
            const float maxHp = static_cast<float>(std::max(1.0, st->maxHp.value()));
            const int score = static_cast<int>(id->unitRank) * 1000 + static_cast<int>(std::min(999.0, static_cast<double>(st->hp / maxHp * 100.0f)));
            if (score > bestBossScore) {
                bestBossScore = score;
                bossE = e;
                bossHpRatio = std::clamp(st->hp / maxHp, 0.0f, 1.0f);
            }
        }
    }
    if (heroE == entt::null) heroE = anyHeroE;

    float waveProgress = 0.0f;
    if (!waves_.empty()) {
        // Progress = fraction of authored waves already spawned (maxWaves<=0 counts as infinite -> 1 once started).
        float sum = 0.0f;
        for (const auto& w : waves_) {
            if (w.maxWaves > 0) {
                sum += std::clamp(static_cast<float>(w.wavesSpawned) / static_cast<float>(std::max(1, w.maxWaves)), 0.0f, 1.0f);
            } else if (w.wavesSpawned > 0) {
                sum += 1.0f;
            }
        }
        waveProgress = std::clamp(sum / static_cast<float>(waves_.size()), 0.0f, 1.0f);
    }

    for (auto& w : customUiWidgets_) {
        if (w.bindTarget == "none") continue;
        if (w.bindTarget == "hero_hp") {
            float v = 0.0f;
            if (heroE != entt::null) {
                const auto& st = registry_.get<StatsComp>(heroE);
                v = std::clamp(st.hp / static_cast<float>(std::max(1.0, st.maxHp.value())), 0.0f, 1.0f);
            }
            w.barValue = v;
        } else if (w.bindTarget == "hero_mana") {
            float v = 0.0f;
            if (heroE != entt::null) {
                const auto& st = registry_.get<StatsComp>(heroE);
                v = std::clamp(st.mana / static_cast<float>(std::max(1.0, st.maxMana.value())), 0.0f, 1.0f);
            }
            w.barValue = v;
        } else if (w.bindTarget == "boss_hp") {
            w.barValue = bossE != entt::null ? bossHpRatio : 0.0f;
        } else if (w.bindTarget == "wave_progress") {
            w.barValue = waveProgress;
        }
    }
}

void SimWorld::setUiWidgetValue(std::string_view widgetId, float value) {
    for (auto& w : customUiWidgets_) if (w.id == widgetId) { w.barValue = std::clamp(value, 0.0f, 1.0f); return; }
}

} // namespace wce
