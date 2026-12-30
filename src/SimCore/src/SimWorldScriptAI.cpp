// Map-script AI customisation: Engine.RegisterAI takeover hook + AI control API.
//
// The built-in AIs (monster/boss FSM in SimWorld::updateMonsterAI, hero auto-pilot and companion AI in
// SimWorldAutoAI.cpp) call SimWorld::runScriptAI() once per unit think. A Lua handler registered with
// Engine.RegisterAI(scope, fn) may return true to take over that think, or false/nil to fall through to
// the built-in behaviour. Everything below is the small host API those handlers use to steer units.
#include "SimCore/SimWorld.hpp"

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace wce {

namespace {

bool ParseAIProfile(std::string_view s, AIProfile& out) noexcept {
    if (s == "player_controlled") { out = AIProfile::PlayerControlled; return true; }
    if (s == "static_turret")     { out = AIProfile::StaticTurret;     return true; }
    if (s == "lane_attacker")     { out = AIProfile::LaneAttacker;     return true; }
    if (s == "guard_leash")       { out = AIProfile::GuardLeash;       return true; }
    if (s == "boss_caster")       { out = AIProfile::BossCaster;       return true; }
    if (s == "skirmisher_flee")   { out = AIProfile::SkirmisherFlee;   return true; }
    return false;
}

const char* AIProfileName(AIProfile p) noexcept {
    switch (p) {
        case AIProfile::PlayerControlled: return "player_controlled";
        case AIProfile::StaticTurret:     return "static_turret";
        case AIProfile::LaneAttacker:     return "lane_attacker";
        case AIProfile::GuardLeash:       return "guard_leash";
        case AIProfile::BossCaster:       return "boss_caster";
        case AIProfile::SkirmisherFlee:   return "skirmisher_flee";
    }
    return "lane_attacker";
}

bool ParseAIState(std::string_view s, AIState& out) noexcept {
    if (s == "Idle")        { out = AIState::Idle;        return true; }
    if (s == "Patrol")      { out = AIState::Patrol;      return true; }
    if (s == "Chase")       { out = AIState::Chase;       return true; }
    if (s == "Combat")      { out = AIState::Combat;      return true; }
    if (s == "Flee")        { out = AIState::Flee;        return true; }
    if (s == "ReturnLeash") { out = AIState::ReturnLeash; return true; }
    return false;
}

const char* OrderKindName(OrderKind k) noexcept {
    switch (k) {
        case OrderKind::Idle:               return "Idle";
        case OrderKind::Move:               return "Move";
        case OrderKind::AttackMove:         return "AttackMove";
        case OrderKind::AttackUnit:         return "AttackUnit";
        case OrderKind::AttackInteractable: return "AttackInteractable";
        case OrderKind::Patrol:             return "Patrol";
        case OrderKind::DirectSteer:        return "DirectSteer";
    }
    return "Idle";
}

// Returns the unit's AI component for mutation. Structures are never AI-steered.
// Non-structure units without one get a fresh component (home = current position).
MonsterAIComp* AiForWrite(entt::registry& reg, entt::entity e) {
    if (e == entt::null) return nullptr;
    const auto* id = reg.try_get<UnitIdentityComp>(e);
    if (!id || id->dead || id->isStructure) return nullptr;
    if (auto* ai = reg.try_get<MonsterAIComp>(e)) return ai;
    auto& ai = reg.emplace<MonsterAIComp>(e);
    if (const auto* tf = reg.try_get<TransformComp>(e)) ai.homePos = tf->pos;
    return &ai;
}

} // namespace

// ---- Takeover hook ----------------------------------------------------------------------------

bool SimWorld::runScriptAI(EntityHandle h, std::initializer_list<std::string_view> categories) {
    if (!vm_.hasAIHandlers()) return false;
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
    const std::string protoId = getUnitProtoId(h);
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    const std::string aiScript = ai ? ai->aiScript : std::string{};
    return vm_.invokeAIHandlers(aiScript, protoId,
                                std::span<const std::string_view>(categories.begin(), categories.size()),
                                h, owner);
}

// ---- AI state & parameters --------------------------------------------------------------------

std::string SimWorld::getUnitAIProfile(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return "player_controlled";
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    return ai ? AIProfileName(ai->profile) : "player_controlled";
}

bool SimWorld::setUnitAIProfile(EntityHandle h, std::string_view profile) {
    AIProfile p{};
    if (!ParseAIProfile(profile, p)) return false;
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->profile = p;
    if ((p == AIProfile::GuardLeash || p == AIProfile::BossCaster) && ai->leashRange <= 0.0f) ai->leashRange = 10.0f;
    return true;
}

std::string SimWorld::getUnitAIScript(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return {};
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    return ai ? ai->aiScript : std::string{};
}

bool SimWorld::setUnitAIScript(EntityHandle h, std::string_view scriptTag) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->aiScript = std::string(scriptTag);
    return true;
}

bool SimWorld::setUnitAIState(EntityHandle h, std::string_view state) {
    AIState s{};
    if (!ParseAIState(state, s)) return false;
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->state = s;
    return true;
}

bool SimWorld::getAIHome(EntityHandle h, float& x, float& y) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    if (!ai) return false;
    x = ai->homePos.x;
    y = ai->homePos.y;
    return true;
}

bool SimWorld::setAIHome(EntityHandle h, float x, float y) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->homePos = {x, y};
    return true;
}

float SimWorld::getAILeashRange(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    return ai ? ai->leashRange : 0.0f;
}

bool SimWorld::setAILeashRange(EntityHandle h, float range) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->leashRange = std::max(0.0f, range);
    return true;
}

bool SimWorld::setAIFleeHpRatio(EntityHandle h, float ratio) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->fleeHpRatio = std::clamp(ratio, 0.0f, 1.0f);
    return true;
}

void SimWorld::addAIThreat(EntityHandle h, EntityHandle attacker, float amount) {
    if (!isUnitAlive(attacker)) return;
    if (auto* ai = AiForWrite(registry_, resolveEntity(h))) ai->addThreat(attacker, amount);
    recordThreatStat(attacker, amount);
}

void SimWorld::clearAIThreat(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    if (auto* ai = registry_.try_get<MonsterAIComp>(e)) ai->clearThreat();
}

float SimWorld::getAIThreat(EntityHandle h, EntityHandle attacker) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    if (!ai) return 0.0f;
    for (const auto& t : ai->threatTable) {
        if (t.source == attacker) return t.threat;
    }
    return 0.0f;
}

EntityHandle SimWorld::getAIThreatTarget(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return kInvalidEntity;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    if (!ai || !ai->primaryThreatTarget.valid() || !isUnitAlive(ai->primaryThreatTarget)) return kInvalidEntity;
    return ai->primaryThreatTarget;
}

bool SimWorld::setAIPatrol(EntityHandle h, const std::vector<float>& xyPairs) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->patrolWaypoints.clear();
    for (std::size_t i = 0; i + 1 < xyPairs.size(); i += 2) {
        ai->patrolWaypoints.push_back({xyPairs[i], xyPairs[i + 1]});
    }
    ai->patrolIdx = 0;
    return true;
}

bool SimWorld::setAIEnraged(EntityHandle h, bool enraged) {
    auto* ai = AiForWrite(registry_, resolveEntity(h));
    if (!ai) return false;
    ai->enraged = enraged;
    // P1-2: boss enrage stats are carried by the persistent war_drums buff; keep it in sync so a
    // script cancelling enrage also strips the +dmg/+haste instead of leaving it for the full hour.
    if (!enraged) removeBuff(h, "buff.base.war_drums");
    return true;
}

bool SimWorld::isAIEnraged(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto* ai = registry_.try_get<MonsterAIComp>(e);
    return ai && ai->enraged;
}

// ---- Targeting & perception -------------------------------------------------------------------

EntityHandle SimWorld::getUnitTarget(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return kInvalidEntity;
    const auto* cm = registry_.try_get<CombatComp>(e);
    if (!cm || !cm->currentTarget.valid() || !isUnitAlive(cm->currentTarget)) return kInvalidEntity;
    return cm->currentTarget;
}

bool SimWorld::setUnitTarget(EntityHandle h, EntityHandle target) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    auto* cm = registry_.try_get<CombatComp>(e);
    if (!cm) return false;
    if (target.valid() && !isUnitAlive(target)) return false;
    cm->currentTarget = target;
    if (auto* ai = registry_.try_get<MonsterAIComp>(e)) ai->primaryThreatTarget = target;
    return true;
}

float SimWorld::getUnitAttackRange(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const auto* cm = registry_.try_get<CombatComp>(e);
    return cm ? cm->attackRange : 0.0f;
}

float SimWorld::getUnitAcquireRange(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return 0.0f;
    const auto* cm = registry_.try_get<CombatComp>(e);
    return cm ? cm->acquireRange : 0.0f;
}

std::vector<EntityHandle> SimWorld::getEnemiesInRange(EntityHandle h, float radius) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return {};
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead) return {};
    const Vec2 pos = registry_.get<TransformComp>(e).pos;

    std::vector<std::pair<float, EntityHandle>> found;
    for (EntityHandle ch : spatialGrid_.queryRadius(pos, std::max(0.0f, radius), -1)) {
        if (ch == h) continue;
        entt::entity ce = resolveEntity(ch);
        if (ce == entt::null) continue;
        const auto& cid = registry_.get<UnitIdentityComp>(ce);
        if (cid.dead || !alliance_.isEnemy(id.owner, cid.owner)) continue;
        if (!isUnitVisibleTo(ch, id.owner)) continue;
        found.emplace_back(Vec2::distanceSq(pos, registry_.get<TransformComp>(ce).pos), ch);
    }
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        return a.first < b.first || (a.first == b.first && a.second.index < b.second.index);
    });
    std::vector<EntityHandle> out;
    out.reserve(found.size());
    for (const auto& f : found) out.push_back(f.second);
    return out;
}

EntityHandle SimWorld::findNearestEnemy(EntityHandle h, float radius) const {
    const auto enemies = getEnemiesInRange(h, radius);
    return enemies.empty() ? kInvalidEntity : enemies.front();
}

bool SimWorld::isUnitStunned(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    const auto* bl = (e != entt::null) ? registry_.try_get<BuffListComp>(e) : nullptr;
    return bl && bl->isStunned();
}

bool SimWorld::isUnitSilenced(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    const auto* bl = (e != entt::null) ? registry_.try_get<BuffListComp>(e) : nullptr;
    return bl && bl->isSilenced();
}

bool SimWorld::isUnitCasting(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    const auto* ch = (e != entt::null) ? registry_.try_get<ChannelingComp>(e) : nullptr;
    return ch && ch->active;
}

// ---- Abilities & orders -----------------------------------------------------------------------

int32_t SimWorld::getUnitAbilityCount(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    const auto* book = (e != entt::null) ? registry_.try_get<AbilityBookComp>(e) : nullptr;
    return book ? static_cast<int32_t>(book->slots.size()) : 0;
}

std::string SimWorld::getUnitAbilityId(EntityHandle h, int32_t slot) const {
    entt::entity e = resolveEntity(h);
    const auto* book = (e != entt::null) ? registry_.try_get<AbilityBookComp>(e) : nullptr;
    if (!book || slot < 0 || slot >= static_cast<int32_t>(book->slots.size())) return {};
    return book->slots[static_cast<std::size_t>(slot)].abilityId;
}

float SimWorld::getUnitAbilityCooldown(EntityHandle h, int32_t slot) const {
    entt::entity e = resolveEntity(h);
    const auto* book = (e != entt::null) ? registry_.try_get<AbilityBookComp>(e) : nullptr;
    if (!book || slot < 0 || slot >= static_cast<int32_t>(book->slots.size())) return 0.0f;
    return static_cast<float>(std::max(0, book->slots[static_cast<std::size_t>(slot)].cooldownTicks)) * kFixedDt;
}

bool SimWorld::isAbilitySlotReady(EntityHandle h, int32_t slot) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto* book = registry_.try_get<AbilityBookComp>(e);
    if (!book || slot < 0 || slot >= static_cast<int32_t>(book->slots.size())) return false;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (uid.dead) return false;
    const auto& sl = book->slots[static_cast<std::size_t>(slot)];
    if (sl.cooldownTicks > 0) return false;
    const auto* ab = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
    if (!ab || ab->isPassive) return false;

    const auto& bl = registry_.get<BuffListComp>(e);
    if (bl.isStunned() || bl.isSilenced() || bl.isPolymorphed()) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) return false;
    const auto& st = registry_.get<StatsComp>(e);
    if (st.isSchoolLocked(ab->damageSchool)) return false;
    if (uid.isHero) {
        if (ab->triggersGcd && st.gcdTicks > 0) return false;
        if (st.mana < ab->manaCostAtLevel(sl.level)) return false; // monsters never spend resources
    }
    return true;
}

bool SimWorld::castAbilitySlotOnUnit(EntityHandle h, int32_t slot, EntityHandle target) {
    entt::entity te = resolveEntity(target);
    if (te == entt::null) return false;
    const Vec2 tPos = registry_.get<TransformComp>(te).pos;
    return castAbilitySlotOnTarget(h, slot, target, tPos.x, tPos.y);
}

std::string SimWorld::getUnitOrderKind(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    const auto* ord = (e != entt::null) ? registry_.try_get<OrderComp>(e) : nullptr;
    return ord ? OrderKindName(ord->kind) : "Idle";
}

// ---- Built-in behaviour exposed as building blocks --------------------------------------------

bool SimWorld::autoCastAbilities(EntityHandle h, EntityHandle target) {
    entt::entity e = resolveEntity(h);
    entt::entity te = resolveEntity(target);
    if (e == entt::null || te == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || registry_.get<UnitIdentityComp>(te).dead) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const Vec2 tPos = registry_.get<TransformComp>(te).pos;
    const float dist = Vec2::distance(pos, tPos);

    if (id.isHero) {
        autoCastHeroAbilities(h, e, target, tPos, dist);
        return true;
    }
    if (const auto* ai = registry_.try_get<MonsterAIComp>(e)) {
        const int32_t gcd = (ai->profile == AIProfile::BossCaster) ? (ai->enraged ? 30 : 45) : 60;
        return tryCastMonsterAbility(h, e, target, dist, gcd);
    }
    return false;
}

bool SimWorld::heroAutoManage(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero) return false;
    autoSpendHeroPoints(h);
    autoEquipHeroUpgrades(h);
    autoUseHeroItems(h);
    return true;
}

} // namespace wce
