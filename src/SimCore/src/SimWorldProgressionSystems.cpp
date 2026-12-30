// v37: Reputation / Mount / Glyph / Rune runtime systems.
// Kept in a dedicated translation unit so the core SimWorld.cpp stays focused on combat/economy.

#include "SimCore/SimWorld.hpp"
#include "SimCore/ItemAffixes.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {

namespace {

std::string LookupName(const BakedObjectDB& db, const std::string& key, const std::string& fallback) {
    if (key.empty()) return fallback;
    std::string s = db.stringTable().lookup(key);
    if (s.empty() || s == key) return fallback;
    return s;
}

std::string RepRequirementText(const BakedObjectDB& db, const std::string& reqFaction, int32_t reqStandingMin) {
    const auto* fp = reqFaction.empty() ? nullptr : db.getFactionById(ProtoId(reqFaction));
    const std::string fname = fp ? LookupName(db, fp->nameKey, fp->idStr) : reqFaction;
    const auto st = static_cast<ob::ReputationStanding>(
        std::clamp(reqStandingMin, 0, ob::ReputationStandingCount - 1));
    return "需要声望: " + fname + " · " + ob::ReputationStandingNameZh(st);
}

std::string GlyphSlotName(int32_t slotIndex) {
    if (slotIndex >= 0 && slotIndex < kGlyphMajorSlotCount) return "主雕文";
    return "次级雕文";
}

bool IsMajorSlot(int32_t slotIndex) { return slotIndex >= 0 && slotIndex < kGlyphMajorSlotCount; }

int32_t ClassMatch(const BakedObjectDB& db, const UnitIdentityComp& id, const std::string& classRestriction) {
    (void)db;
    if (classRestriction.empty() || id.heroClass == HeroClass::None) return 1;
    return classRestriction == HeroClassKey(id.heroClass) ? 1 : 0;
}

} // namespace

// ============================================================================
// Reputation
// ============================================================================

int32_t SimWorld::getReputation(int32_t player, std::string_view factionId) const {
    if (player < 0 || player >= 8 || factionId.empty()) return 0;
    const auto& mp = playerReputation_[static_cast<std::size_t>(player)];
    const std::string key(factionId);
    if (auto it = mp.find(key); it != mp.end()) return it->second;
    if (const auto* fp = bakedDb_.getFactionById(ProtoId(factionId))) {
        return ob::ClampReputation(fp->initialRep);
    }
    return 0;
}

bool SimWorld::addReputation(int32_t player, std::string_view factionId, int32_t delta) {
    if (player < 0 || player >= 8 || factionId.empty() || delta == 0) return false;
    const std::string key(factionId);
    const auto* fp = bakedDb_.getFactionById(ProtoId(factionId));
    const int32_t before = getReputation(player, factionId);
    const int32_t after = ob::ClampReputation(before + delta);
    if (after == before) return true; // clamped at cap/floor; still a valid no-op
    playerReputation_[static_cast<std::size_t>(player)][key] = after;

    const auto sBefore = ob::ReputationStandingFromValue(before);
    const auto sAfter = ob::ReputationStandingFromValue(after);
    if (delta > 0 && static_cast<int32_t>(sAfter) > static_cast<int32_t>(sBefore)) {
        const std::string nm = fp ? LookupName(bakedDb_, fp->nameKey, fp->idStr) : key;
        float fx = 0.0f, fy = 0.0f;
        if (EntityHandle mh = getMainHero(player); mh.valid()) {
            if (auto me = resolveEntity(mh); me != entt::null) {
                const Vec2 p = registry_.get<TransformComp>(me).pos;
                fx = p.x; fy = p.y;
            }
        }
        showFloatingText("声望提升: " + nm + " - " + ob::ReputationStandingNameZh(sAfter), fx, fy);
        playEffect("level_up", fx, fy);
    }
    return true;
}

bool SimWorld::setReputation(int32_t player, std::string_view factionId, int32_t value) {
    if (player < 0 || player >= 8 || factionId.empty()) return false;
    playerReputation_[static_cast<std::size_t>(player)][std::string(factionId)] = ob::ClampReputation(value);
    return true;
}

int32_t SimWorld::getReputationStanding(int32_t player, std::string_view factionId) const {
    return static_cast<int32_t>(ob::ReputationStandingFromValue(getReputation(player, factionId)));
}

ob::ReputationStanding SimWorld::reputationStandingOf(int32_t player, std::string_view factionId) const {
    return ob::ReputationStandingFromValue(getReputation(player, factionId));
}

void SimWorld::effectiveShopRequirement(EntityHandle shopNpc, const BakedItemProto& ip,
                                        std::string& outFaction, int32_t& outStandingMin) const {
    outFaction = !ip.shopReqFaction.empty() ? ip.shopReqFaction : ip.reqFaction;
    outStandingMin = !ip.shopReqFaction.empty() ? ip.shopReqStandingMin : ip.reqStandingMin;
    // 仅对军需官收紧档位：普通非套装按物品等级抬高最低声望，套装按档位要求崇敬/崇拜；NPC 出售不收紧。
    if (getUnitProtoId(shopNpc) != "unit.npc.wow_quartermaster") return;
    int32_t floorStanding = 0;
    if (ip.idStr.starts_with("item.nonset.") && ip.equipSlot != EquipSlot::None) {
        if (ip.itemLevel < 26) floorStanding = static_cast<int32_t>(ob::ReputationStanding::Friendly);
        else if (ip.itemLevel < 42) floorStanding = static_cast<int32_t>(ob::ReputationStanding::Honored);
        else if (ip.itemLevel < 72) floorStanding = static_cast<int32_t>(ob::ReputationStanding::Revered);
        else floorStanding = static_cast<int32_t>(ob::ReputationStanding::Exalted);
    } else if (!ip.setIdStr.empty()) {
        floorStanding = static_cast<int32_t>(ip.itemLevel < 86 ? ob::ReputationStanding::Revered : ob::ReputationStanding::Exalted);
    }
    if (floorStanding > 0) {
        outFaction = "faction.wow.ironforge";
        outStandingMin = std::max(outStandingMin, floorStanding);
    }
}

bool SimWorld::meetsReputationRequirement(int32_t player, const std::string& reqFaction, int32_t reqStandingMin) const {
    if (reqFaction.empty() || reqStandingMin < 0) return true;
    const int32_t standing = static_cast<int32_t>(ob::ReputationStandingFromValue(getReputation(player, reqFaction)));
    return standing >= reqStandingMin;
}

void SimWorld::grantKillReputation(int32_t killerOwner, const BakedUnitProto& deadProto) {
    if (deadProto.repKillAmount <= 0 || deadProto.factionId.empty()) return;
    // 任意有效玩家槽位（1..6）击杀非英雄怪物均可获得声望，并按同盟共享配置分发给队友。
    if (!isParticipantOwner(killerOwner) || deadProto.isHero) return;
    addReputation(killerOwner, deadProto.factionId, deadProto.repKillAmount);
    for (int32_t ap = 1; ap < 8; ++ap) {
        if (ap == killerOwner) continue;
        if (alliance_.sharesExpAndGold(killerOwner, ap)) {
            addReputation(ap, deadProto.factionId, deadProto.repKillAmount);
        }
    }
}

ReputationView SimWorld::inspectReputation(int32_t player) const {
    ReputationView view;
    view.player = (player >= 0 && player < 8) ? player : 1;

    struct Row {
        std::string group;
        std::string idStr;
        const BakedFactionProto* proto;
    };
    std::vector<Row> rows;
    std::vector<std::string> seen;
    for (const auto& fp : bakedDb_.factions()) {
        if (!fp.visible) continue;
        rows.push_back({fp.group, fp.idStr, &fp});
        seen.push_back(fp.idStr);
    }
    // Factions referenced by saved reputation but missing from the content pack (still show them).
    if (view.player >= 0 && view.player < 8) {
        for (const auto& [fid, val] : playerReputation_[static_cast<std::size_t>(view.player)]) {
            (void)val;
            if (std::find(seen.begin(), seen.end(), fid) != seen.end()) continue;
            rows.push_back({"未归类", fid, nullptr});
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) {
        if (a.group != b.group) return a.group < b.group;
        return a.idStr < b.idStr;
    });

    for (const auto& row : rows) {
        ReputationFactionView fv;
        fv.factionId = row.idStr;
        fv.group = row.group;
        if (row.proto) {
            fv.displayName = LookupName(bakedDb_, row.proto->nameKey, row.proto->idStr);
            const std::string descStr = bakedDb_.stringTable().lookup(row.proto->descKey);
            fv.desc = (descStr == row.proto->descKey) ? std::string() : descStr;
            fv.icon = row.proto->icon;
            fv.color = row.proto->color;
        } else {
            fv.displayName = row.idStr;
        }
        fv.value = getReputation(view.player, row.idStr);
        const auto st = ob::ReputationStandingFromValue(fv.value);
        fv.standing = static_cast<int32_t>(st);
        fv.tierFloor = ob::ReputationStandingFloor(st);
        fv.isMaxTier = (st == ob::ReputationStanding::Exalted);
        if (fv.isMaxTier) {
            fv.tierCeil = ob::kRepMax + 1;
        } else {
            fv.tierCeil = ob::ReputationStandingFloor(static_cast<ob::ReputationStanding>(fv.standing + 1));
        }
        fv.priceMultiplier = ob::ReputationPriceMultiplier(st);
        fv.discountPct = (1.0f - fv.priceMultiplier) * 100.0f;
        view.factions.push_back(std::move(fv));
    }
    return view;
}

// ============================================================================
// Mounts
// ============================================================================

bool SimWorld::learnMount(int32_t player, std::string_view mountId) {
    if (player < 0 || player >= 8 || mountId.empty()) return false;
    const std::string mid(mountId);
    const auto* mp = bakedDb_.getMountById(ProtoId(mountId));
    if (!mp) return false;
    auto& vec = playerMounts_[static_cast<std::size_t>(player)];
    if (std::find(vec.begin(), vec.end(), mid) != vec.end()) return false;
    vec.push_back(mid);
    if (selectedMountByPlayer_[static_cast<std::size_t>(player)].empty()) {
        selectedMountByPlayer_[static_cast<std::size_t>(player)] = mid;
    }
    return true;
}

bool SimWorld::hasMount(int32_t player, std::string_view mountId) const {
    if (player < 0 || player >= 8 || mountId.empty()) return false;
    const auto& vec = playerMounts_[static_cast<std::size_t>(player)];
    return std::find(vec.begin(), vec.end(), mountId) != vec.end();
}

bool SimWorld::isMounted(EntityHandle hero) const {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    const auto* mc = registry_.try_get<MountComp>(e);
    return mc && !mc->mountId.empty();
}

bool SimWorld::dismountHero(EntityHandle hero, bool showMessage) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    auto* mc = registry_.try_get<MountComp>(e);
    if (!mc) return false;
    const bool had = !mc->mountId.empty() || !mc->pendingMountId.empty();
    if (mc->speedModSource != 0) {
        if (auto* st = registry_.try_get<StatsComp>(e)) {
            st->moveSpeed.removeBySource(mc->speedModSource);
            recomputeDerivedAttributes(e);
        }
    }
    mc->mountId.clear();
    mc->pendingMountId.clear();
    mc->castRemainTicks = 0;
    mc->castTotalTicks = 0;
    mc->speedModSource = 0;
    if (had && showMessage) {
        const Vec2 pos = registry_.get<TransformComp>(e).pos;
        showFloatingText("已下马", pos.x, pos.y);
    }
    return had;
}

bool SimWorld::toggleMount(EntityHandle hero, std::string_view mountId) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, StatsComp, MountComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    auto& mc = registry_.get<MountComp>(e);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const int32_t player = id.owner;
    if (player < 0 || player >= 8) return false;

    // Toggle off: mounted -> dismount; casting only -> cancel summon; casting after swap -> dismount.
    if (!mc.mountId.empty() || !mc.pendingMountId.empty()) {
        if (mc.mountId.empty()) {
            mc.pendingMountId.clear();
            mc.castRemainTicks = 0;
            mc.castTotalTicks = 0;
            showFloatingText("取消召唤坐骑", pos.x, pos.y);
            return true;
        }
        return dismountHero(hero, true);
    }
    if (id.dead) return false;

    std::string want = mountId.empty() ? selectedMountByPlayer_[static_cast<std::size_t>(player)] : std::string(mountId);
    if (want.empty() && !playerMounts_[static_cast<std::size_t>(player)].empty()) {
        want = playerMounts_[static_cast<std::size_t>(player)].front();
    }
    if (want.empty()) {
        showFloatingText("尚未解锁任何坐骑", pos.x, pos.y);
        return false;
    }
    const auto* mp = bakedDb_.getMountById(ProtoId(want));
    if (!mp) return false;
    if (!hasMount(player, want)) {
        showFloatingText("尚未解锁该坐骑", pos.x, pos.y);
        return false;
    }
    int32_t heroLevel = 1;
    if (const auto* prog = registry_.try_get<HeroProgressComp>(e)) heroLevel = prog->level;
    if (heroLevel < mp->levelRequired) {
        showFloatingText(std::format("需要角色等级 {} 才能骑乘坐骑", mp->levelRequired), pos.x, pos.y);
        return false;
    }
    if (!meetsReputationRequirement(player, mp->reqFaction, mp->reqStandingMin)) {
        showFloatingText(RepRequirementText(bakedDb_, mp->reqFaction, mp->reqStandingMin), pos.x, pos.y);
        return false;
    }
    if (mp->dismountInCombat && registry_.get<StatsComp>(e).isInCombat(tick_)) {
        showFloatingText("战斗中无法召唤坐骑", pos.x, pos.y);
        return false;
    }
    const auto& bl = registry_.get<BuffListComp>(e);
    if (bl.isStunned() || bl.isRooted() || bl.isPolymorphed()) {
        showFloatingText("当前状态无法召唤坐骑", pos.x, pos.y);
        return false;
    }
    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) {
        showFloatingText("正在引导技能，无法召唤坐骑", pos.x, pos.y);
        return false;
    }

    selectedMountByPlayer_[static_cast<std::size_t>(player)] = mp->idStr;
    const std::string mountName = LookupName(bakedDb_, mp->nameKey, mp->idStr);
    if (mp->castTimeSec <= 0.001f) {
        mc.mountId = mp->idStr;
        mc.pendingMountId.clear();
        mc.castRemainTicks = 0;
        mc.castTotalTicks = 0;
        mc.speedModSource = nextMountModId_++;
        if (mp->speedPct != 0.0f) {
            auto& st = registry_.get<StatsComp>(e);
            st.moveSpeed.addModifier({mc.speedModSource, ModifierOp::Percent, mp->speedPct, 0});
            recomputeDerivedAttributes(e);
        }
        showFloatingText("上马: " + mountName, pos.x, pos.y);
        playEffect("buff", pos.x, pos.y);
    } else {
        mc.pendingMountId = mp->idStr;
        mc.castTotalTicks = std::max(1, static_cast<int32_t>(std::lround(mp->castTimeSec * kFixedTickHz)));
        mc.castRemainTicks = mc.castTotalTicks;
        showFloatingText("召唤坐骑: " + mountName, pos.x, pos.y);
    }
    return true;
}

void SimWorld::updateMountState() {
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        auto* mc = registry_.try_get<MountComp>(e);
        if (!mc) continue;
        if (mc->castRemainTicks <= 0) {
            if (!mc->pendingMountId.empty()) {
                mc->pendingMountId.clear();
                mc->castTotalTicks = 0;
            }
            continue;
        }
        const auto& id = registry_.get<UnitIdentityComp>(e);
        const auto& st = registry_.get<StatsComp>(e);
        const auto& bl = registry_.get<BuffListComp>(e);
        const auto* mp = bakedDb_.getMountById(ProtoId(mc->pendingMountId));
        bool cancel = id.dead || id.isStructure || !mp;
        if (!cancel && mp->dismountInCombat && st.isInCombat(tick_)) cancel = true;
        if (!cancel && (bl.isStunned() || bl.isRooted() || bl.isPolymorphed())) cancel = true;
        if (!cancel) {
            if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) cancel = true;
        }
        const Vec2 pos = registry_.get<TransformComp>(e).pos;
        if (cancel) {
            mc->pendingMountId.clear();
            mc->castRemainTicks = 0;
            mc->castTotalTicks = 0;
            showFloatingText("坐骑召唤被打断", pos.x, pos.y);
            continue;
        }
        --mc->castRemainTicks;
        if (mc->castRemainTicks <= 0) {
            mc->castRemainTicks = 0;
            mc->castTotalTicks = 0;
            mc->mountId = mc->pendingMountId;
            mc->pendingMountId.clear();
            mc->speedModSource = nextMountModId_++;
            if (mp->speedPct != 0.0f) {
                auto& mst = registry_.get<StatsComp>(e);
                mst.moveSpeed.addModifier({mc->speedModSource, ModifierOp::Percent, mp->speedPct, 0});
                recomputeDerivedAttributes(e);
            }
            showFloatingText("上马: " + LookupName(bakedDb_, mp->nameKey, mp->idStr), pos.x, pos.y);
            playEffect("buff", pos.x, pos.y);
        }
    }
}

MountCollectionView SimWorld::inspectMountCollection(int32_t player) const {
    MountCollectionView view;
    view.player = (player >= 0 && player < 8) ? player : 1;

    int32_t heroLevel = 1;
    if (EntityHandle mh = getMainHero(view.player); mh.valid()) {
        if (auto me = resolveEntity(mh); me != entt::null) {
            if (const auto* prog = registry_.try_get<HeroProgressComp>(me)) heroLevel = prog->level;
            if (const auto* mc = registry_.try_get<MountComp>(me)) {
                view.isMounted = !mc->mountId.empty();
                view.pendingMountId = mc->pendingMountId;
                view.castRemainTicks = mc->castRemainTicks;
                view.castTotalTicks = mc->castTotalTicks;
            }
        }
    }
    if (view.player >= 0 && view.player < 8) {
        view.selectedMountId = selectedMountByPlayer_[static_cast<std::size_t>(view.player)];
    }
    view.castRemainSec = static_cast<float>(view.castRemainTicks) / static_cast<float>(kFixedTickHz);

    const auto& baked = bakedDb_.mounts();
    std::vector<const BakedMountProto*> ordered;
    ordered.reserve(baked.size());
    for (const auto& m : baked) ordered.push_back(&m);
    std::sort(ordered.begin(), ordered.end(), [](const BakedMountProto* a, const BakedMountProto* b) {
        if (a->levelRequired != b->levelRequired) return a->levelRequired < b->levelRequired;
        return a->idStr < b->idStr;
    });
    for (const auto* mp : ordered) {
        MountEntryView ev;
        ev.mountId = mp->idStr;
        ev.displayName = LookupName(bakedDb_, mp->nameKey, mp->idStr);
        const std::string descStr = bakedDb_.stringTable().lookup(mp->descKey);
        ev.desc = (descStr == mp->descKey) ? std::string() : descStr;
        ev.icon = mp->icon;
        ev.modelKind = mp->modelKind;
        ev.speedPct = mp->speedPct;
        ev.riderHeight = mp->riderHeight;
        ev.scale = mp->scale;
        ev.castTimeSec = mp->castTimeSec;
        ev.canFly = mp->canFly;
        ev.unlocked = hasMount(view.player, mp->idStr);
        ev.levelRequired = mp->levelRequired;
        ev.reqFaction = mp->reqFaction;
        if (!mp->reqFaction.empty()) {
            const auto* fp = bakedDb_.getFactionById(ProtoId(mp->reqFaction));
            ev.reqFactionName = fp ? LookupName(bakedDb_, fp->nameKey, fp->idStr) : mp->reqFaction;
        }
        ev.reqStandingMin = mp->reqStandingMin;
        ev.eligibleLevel = heroLevel >= mp->levelRequired;
        ev.eligibleReputation = meetsReputationRequirement(view.player, mp->reqFaction, mp->reqStandingMin);
        ev.active = view.isMounted && view.selectedMountId == mp->idStr;
        view.mounts.push_back(std::move(ev));
    }
    return view;
}

// ============================================================================
// Glyphs
// ============================================================================

void SimWorld::applyGlyphModifiers(entt::entity e, uint64_t modSrc, std::string_view glyphId, bool add) {
    auto* st = registry_.try_get<StatsComp>(e);
    if (!st) return;
    auto& s = *st;
    if (!add || glyphId.empty()) {
        s.strength.removeBySource(modSrc);
        s.agility.removeBySource(modSrc);
        s.intelligence.removeBySource(modSrc);
        s.stamina.removeBySource(modSrc);
        s.spirit.removeBySource(modSrc);
        s.maxHp.removeBySource(modSrc);
        s.attackDamage.removeBySource(modSrc);
        s.spellDamage.removeBySource(modSrc);
        s.critChance.removeBySource(modSrc);
        recomputeDerivedAttributes(e);
        return;
    }
    const auto* g = bakedDb_.getGlyphById(ProtoId(glyphId));
    if (!g) return;
    if (g->bonusStr != 0.0f) s.strength.addModifier({modSrc, ModifierOp::Flat, g->bonusStr, 0});
    if (g->bonusAgi != 0.0f) s.agility.addModifier({modSrc, ModifierOp::Flat, g->bonusAgi, 0});
    if (g->bonusInt != 0.0f) s.intelligence.addModifier({modSrc, ModifierOp::Flat, g->bonusInt, 0});
    if (g->bonusSta != 0.0f) s.stamina.addModifier({modSrc, ModifierOp::Flat, g->bonusSta, 0});
    if (g->bonusSpi != 0.0f) s.spirit.addModifier({modSrc, ModifierOp::Flat, g->bonusSpi, 0});
    if (g->bonusHp != 0.0f) s.maxHp.addModifier({modSrc, ModifierOp::BonusFlat, g->bonusHp, 0});
    if (g->bonusDamagePct != 0.0f) {
        s.attackDamage.addModifier({modSrc, ModifierOp::Percent, g->bonusDamagePct, 0});
        s.spellDamage.addModifier({modSrc, ModifierOp::Percent, g->bonusDamagePct, 0});
    }
    if (g->bonusCrit != 0.0f) s.critChance.addModifier({modSrc, ModifierOp::Flat, g->bonusCrit, 0});
    recomputeDerivedAttributes(e);
}

bool SimWorld::revokeGlyphUnlockedAbility(entt::entity e, const std::string& abilityId) {
    if (abilityId.empty()) return false;
    auto* gc = registry_.try_get<GlyphComp>(e);
    if (!gc) return false;
    // Keep the ability if another inscribed glyph still grants it.
    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
        if (!gc->slotGrantedAbility[static_cast<std::size_t>(s)]) continue;
        const std::string& gid = IsMajorSlot(s) ? gc->majorSlots[static_cast<std::size_t>(s)]
                                                : gc->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
        if (gid.empty()) continue;
        const auto* og = bakedDb_.getGlyphById(ProtoId(gid));
        if (og && og->unlockAbilityId == abilityId) return false;
    }
    auto* book = registry_.try_get<AbilityBookComp>(e);
    if (!book) return false;
    const auto it = std::find_if(book->slots.begin(), book->slots.end(),
                                 [&](const AbilitySlot& sl) { return sl.abilityId == abilityId; });
    if (it == book->slots.end()) return false;
    book->slots.erase(it);
    return true;
}

bool SimWorld::learnGlyph(EntityHandle hero, std::string_view glyphId) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    if (!id || !id->isHero) return false;
    const auto* gp = bakedDb_.getGlyphById(ProtoId(glyphId));
    if (!gp) return false;
    if (!ClassMatch(bakedDb_, *id, gp->classRestriction)) return false;
    auto& gc = registry_.get_or_emplace<GlyphComp>(e);
    if (std::find(gc.knownGlyphs.begin(), gc.knownGlyphs.end(), gp->idStr) != gc.knownGlyphs.end()) {
        return false;
    }
    gc.knownGlyphs.push_back(gp->idStr);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    showFloatingText("学会雕文: " + LookupName(bakedDb_, gp->nameKey, gp->idStr), pos.x, pos.y);
    return true;
}

bool SimWorld::hasGlyph(EntityHandle hero, std::string_view glyphId) const {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || glyphId.empty()) return false;
    const auto* gc = registry_.try_get<GlyphComp>(e);
    if (!gc) return false;
    for (const auto& s : gc->majorSlots) {
        if (s == glyphId) return true;
    }
    for (const auto& s : gc->minorSlots) {
        if (s == glyphId) return true;
    }
    return false;
}

bool SimWorld::clearGlyph(EntityHandle hero, int32_t slotIndex) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || slotIndex < 0 || slotIndex >= kGlyphSlotCount) return false;
    auto* gc = registry_.try_get<GlyphComp>(e);
    if (!gc) return false;
    const std::size_t si = static_cast<std::size_t>(slotIndex);
    std::string& cur = IsMajorSlot(slotIndex) ? gc->majorSlots[si] : gc->minorSlots[si - kGlyphMajorSlotCount];
    if (cur.empty()) return false;
    const std::string oldGlyphId = cur;
    const auto* oldProto = bakedDb_.getGlyphById(ProtoId(oldGlyphId));

    const uint64_t src = gc->modifierSources[si];
    gc->modifierSources[si] = 0;
    gc->slotGrantedAbility[si] = false;
    cur.clear();
    ++gc->slotRevision;

    if (src != 0) applyGlyphModifiers(e, src, "", false);

    // Revoke the unlock ability only if this slot was the one that granted it and no sibling grants it.
    if (oldProto && !oldProto->unlockAbilityId.empty()) {
        bool sibling = false;
        for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
            if (s == slotIndex) continue;
            const std::string& gid = IsMajorSlot(s) ? gc->majorSlots[static_cast<std::size_t>(s)]
                                                    : gc->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
            if (gid.empty()) continue;
            const auto* og = bakedDb_.getGlyphById(ProtoId(gid));
            if (og && og->unlockAbilityId == oldProto->unlockAbilityId) { sibling = true; break; }
        }
        if (!sibling) revokeGlyphUnlockedAbility(e, oldProto->unlockAbilityId);
    }

    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    showFloatingText("取下雕文: " + LookupName(bakedDb_, oldProto ? oldProto->nameKey : oldGlyphId, oldGlyphId),
                     pos.x, pos.y);
    return true;
}

bool SimWorld::inscribeGlyph(EntityHandle hero, int32_t slotIndex, std::string_view glyphId) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return false;
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    const auto* prog = registry_.try_get<HeroProgressComp>(e);
    if (!id || !prog || !id->isHero || id->dead) return false;
    if (slotIndex < 0 || slotIndex >= kGlyphSlotCount) return false;
    if (glyphId.empty()) return clearGlyph(hero, slotIndex);

    auto& gc = registry_.get_or_emplace<GlyphComp>(e);
    const std::size_t si = static_cast<std::size_t>(slotIndex);
    const Vec2 pos = registry_.get<TransformComp>(e).pos;

    if (!GlyphSlotUnlocked(prog->level, slotIndex)) {
        showFloatingText(std::format("{}({})需要等级 {} 解锁", GlyphSlotName(slotIndex),
                                     slotIndex % kGlyphMajorSlotCount + 1, GlyphSlotUnlockLevel(slotIndex)),
                         pos.x, pos.y);
        return false;
    }
    const auto* gp = bakedDb_.getGlyphById(ProtoId(glyphId));
    if (!gp) return false;
    const std::string gType = gp->glyphType.empty() ? "major" : gp->glyphType;
    if (IsMajorSlot(slotIndex) != (gType == "major")) {
        showFloatingText(IsMajorSlot(slotIndex) ? "该槽位只能铭刻主雕文" : "该槽位只能铭刻次级雕文", pos.x, pos.y);
        return false;
    }
    if (!ClassMatch(bakedDb_, *id, gp->classRestriction)) {
        showFloatingText("职业不符，无法铭刻该雕文", pos.x, pos.y);
        return false;
    }
    if (prog->level < gp->reqHeroLevel) {
        showFloatingText(std::format("需要等级 {} 才能铭刻该雕文", gp->reqHeroLevel), pos.x, pos.y);
        return false;
    }
    if (std::find(gc.knownGlyphs.begin(), gc.knownGlyphs.end(), gp->idStr) == gc.knownGlyphs.end()) {
        showFloatingText("尚未学会该雕文", pos.x, pos.y);
        return false;
    }
    // A glyph may only be inscribed once (major + minor slots share the known list).
    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
        if (s == slotIndex) continue;
        const std::string& other = IsMajorSlot(s) ? gc.majorSlots[static_cast<std::size_t>(s)]
                                                  : gc.minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
        if (other == gp->idStr) {
            showFloatingText("该雕文已铭刻在其他槽位", pos.x, pos.y);
            return false;
        }
    }

    // Replace whatever is currently in the slot (clear old modifiers / granted ability).
    std::string& cur = IsMajorSlot(slotIndex) ? gc.majorSlots[si] : gc.minorSlots[si - kGlyphMajorSlotCount];
    if (!cur.empty()) {
        const std::string oldGlyphId = cur;
        const auto* oldProto = bakedDb_.getGlyphById(ProtoId(oldGlyphId));
        const bool grantedOld = gc.slotGrantedAbility[si];
        if (gc.modifierSources[si] != 0) applyGlyphModifiers(e, gc.modifierSources[si], "", false);
        gc.modifierSources[si] = 0;
        gc.slotGrantedAbility[si] = false;
        cur.clear();
        if (grantedOld && oldProto && !oldProto->unlockAbilityId.empty()) {
            bool sibling = false;
            for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
                if (s == slotIndex) continue;
                const std::string& gid = IsMajorSlot(s) ? gc.majorSlots[static_cast<std::size_t>(s)]
                                                        : gc.minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
                if (gid.empty()) continue;
                const auto* og = bakedDb_.getGlyphById(ProtoId(gid));
                if (og && og->unlockAbilityId == oldProto->unlockAbilityId) { sibling = true; break; }
            }
            if (!sibling) revokeGlyphUnlockedAbility(e, oldProto->unlockAbilityId);
        }
    }

    cur = gp->idStr;
    ++gc.slotRevision;
    const uint64_t src = nextGlyphModId_++;
    gc.modifierSources[si] = src;
    applyGlyphModifiers(e, src, gp->idStr, true);

    if (!gp->unlockAbilityId.empty() && bakedDb_.getAbilityById(ProtoId(gp->unlockAbilityId))) {
        if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
            const bool already = std::any_of(book->slots.begin(), book->slots.end(),
                                             [&](const AbilitySlot& sl) { return sl.abilityId == gp->unlockAbilityId; });
            if (!already) {
                book->slots.push_back({gp->unlockAbilityId, 1, 0});
                gc.slotGrantedAbility[si] = true;
            }
        }
    }

    showFloatingText("铭刻雕文: " + LookupName(bakedDb_, gp->nameKey, gp->idStr), pos.x, pos.y);
    playEffect("enchant", pos.x, pos.y);
    return true;
}

void SimWorld::reapplyAllGlyphs(entt::entity e) {
    auto* gc = registry_.try_get<GlyphComp>(e);
    if (!gc) return;
    ++gc->slotRevision;
    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
        const std::size_t si = static_cast<std::size_t>(s);
        if (gc->modifierSources[si] != 0) applyGlyphModifiers(e, gc->modifierSources[si], "", false);
        gc->modifierSources[si] = 0;
        const std::string& gid = IsMajorSlot(s) ? gc->majorSlots[si] : gc->minorSlots[si - kGlyphMajorSlotCount];
        if (gid.empty()) {
            gc->slotGrantedAbility[si] = false;
            continue;
        }
        const auto* gp = bakedDb_.getGlyphById(ProtoId(gid));
        if (!gp) continue;
        gc->modifierSources[si] = nextGlyphModId_++;
        applyGlyphModifiers(e, gc->modifierSources[si], gid, true);
        if (!gp->unlockAbilityId.empty() && bakedDb_.getAbilityById(ProtoId(gp->unlockAbilityId))) {
            if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
                const bool already = std::any_of(book->slots.begin(), book->slots.end(),
                                                 [&](const AbilitySlot& sl) { return sl.abilityId == gp->unlockAbilityId; });
                if (!already) {
                    book->slots.push_back({gp->unlockAbilityId, 1, 0});
                    gc->slotGrantedAbility[si] = true;
                } else {
                    gc->slotGrantedAbility[si] = true; // pre-existing from load; revoke on clear keeps parity with fresh inscribe
                }
            }
        }
    }
}

GlyphView SimWorld::inspectGlyphs(EntityHandle hero) const {
    GlyphView view;
    view.hero = hero;
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return view;
    const auto* id = registry_.try_get<UnitIdentityComp>(e);
    const auto* prog = registry_.try_get<HeroProgressComp>(e);
    if (!id) return view;
    view.heroLevel = prog ? prog->level : 1;
    const auto* gc = registry_.try_get<GlyphComp>(e);

    auto abilityName = [&](const std::string& abId) -> std::string {
        if (abId.empty()) return {};
        const auto* ab = bakedDb_.getAbilityById(ProtoId(abId));
        return ab ? LookupName(bakedDb_, ab->nameKey, ab->idStr) : abId;
    };

    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
        GlyphSlotView sv;
        sv.slotIndex = s;
        sv.major = IsMajorSlot(s);
        sv.unlockLevel = GlyphSlotUnlockLevel(s);
        sv.unlocked = view.heroLevel >= sv.unlockLevel;
        if (gc) {
            const std::size_t si = static_cast<std::size_t>(s);
            sv.glyphId = IsMajorSlot(s) ? gc->majorSlots[si] : gc->minorSlots[si - kGlyphMajorSlotCount];
        }
        if (!sv.glyphId.empty()) {
            if (const auto* gp = bakedDb_.getGlyphById(ProtoId(sv.glyphId))) {
                sv.displayName = LookupName(bakedDb_, gp->nameKey, gp->idStr);
                sv.glyphType = gp->glyphType;
                sv.enhanceAbilityId = gp->enhanceAbilityId;
                sv.unlockAbilityId = gp->unlockAbilityId;
            } else {
                sv.displayName = sv.glyphId;
            }
        }
        view.slots.push_back(std::move(sv));
    }

    if (gc) {
        for (const auto& gid : gc->knownGlyphs) {
            const auto* gp = bakedDb_.getGlyphById(ProtoId(gid));
            if (!gp) continue;
            GlyphLearnEntryView ev;
            ev.glyphId = gp->idStr;
            ev.displayName = LookupName(bakedDb_, gp->nameKey, gp->idStr);
            const std::string descStr = bakedDb_.stringTable().lookup(gp->descKey);
            ev.desc = (descStr == gp->descKey) ? std::string() : descStr;
            ev.icon = gp->icon;
            ev.glyphType = gp->glyphType;
            ev.classRestriction = gp->classRestriction;
            ev.reqHeroLevel = gp->reqHeroLevel;
            ev.enhanceAbilityId = gp->enhanceAbilityId;
            ev.enhanceAbilityName = abilityName(gp->enhanceAbilityId);
            ev.unlockAbilityId = gp->unlockAbilityId;
            ev.unlockAbilityName = abilityName(gp->unlockAbilityId);
            ev.inscribed = hasGlyph(hero, gp->idStr);
            ev.eligibleLevel = view.heroLevel >= gp->reqHeroLevel;
            ev.eligibleClass = ClassMatch(bakedDb_, *id, gp->classRestriction) != 0;
            view.knownGlyphs.push_back(std::move(ev));
        }
    }
    return view;
}

// ============================================================================
// Runes (socketed into equipment slots)
// ============================================================================

void SimWorld::applyRuneModifiers(entt::entity e, uint64_t modSrc, std::string_view runeId, bool add) {
    auto* st = registry_.try_get<StatsComp>(e);
    if (!st) return;
    auto& s = *st;
    if (!add || runeId.empty()) {
        s.attackDamage.removeBySource(modSrc);
        s.attackPower.removeBySource(modSrc);
        s.spellDamage.removeBySource(modSrc);
        s.attackSpeedPct.removeBySource(modSrc);
        s.spellHastePct.removeBySource(modSrc);
        s.meleeHastePct.removeBySource(modSrc);
        s.rangedHastePct.removeBySource(modSrc);
        s.hastePct.removeBySource(modSrc);
        s.armor.removeBySource(modSrc);
        s.maxHp.removeBySource(modSrc);
        s.magicResist.removeBySource(modSrc);
        s.strength.removeBySource(modSrc);
        s.agility.removeBySource(modSrc);
        s.stamina.removeBySource(modSrc);
        s.spirit.removeBySource(modSrc);
        s.intelligence.removeBySource(modSrc);
        s.mp5.removeBySource(modSrc);
        s.moveSpeed.removeBySource(modSrc);
        s.critChance.removeBySource(modSrc);
        s.critMult.removeBySource(modSrc);
        s.spellCritMult.removeBySource(modSrc);
        s.dodgeChance.removeBySource(modSrc);
        s.hitChance.removeBySource(modSrc);
        s.spellHitChance.removeBySource(modSrc);
        recomputeWeaponSkillBonuses(e);
        recomputeDerivedAttributes(e);
        return;
    }
    const auto* rn = bakedDb_.getRuneById(ProtoId(runeId));
    if (!rn) return;
    if (rn->bonusDamage != 0.0f) s.attackDamage.addModifier({modSrc, ModifierOp::BonusFlat, rn->bonusDamage, 0});
    if (rn->bonusAttackPower != 0.0f) s.attackPower.addModifier({modSrc, ModifierOp::Flat, rn->bonusAttackPower, 0});
    if (rn->bonusSpellDamage != 0.0f) s.spellDamage.addModifier({modSrc, ModifierOp::Flat, rn->bonusSpellDamage, 0});
    if (rn->bonusAspdPct != 0.0f) s.attackSpeedPct.addModifier({modSrc, ModifierOp::Flat, rn->bonusAspdPct, 0});
    if (rn->bonusSpellHaste != 0.0f) s.spellHastePct.addModifier({modSrc, ModifierOp::Flat, rn->bonusSpellHaste, 0});
    if (rn->bonusMeleeHaste != 0.0f) s.meleeHastePct.addModifier({modSrc, ModifierOp::Flat, rn->bonusMeleeHaste, 0});
    if (rn->bonusRangedHaste != 0.0f) s.rangedHastePct.addModifier({modSrc, ModifierOp::Flat, rn->bonusRangedHaste, 0});
    if (rn->bonusHaste != 0.0f) s.hastePct.addModifier({modSrc, ModifierOp::Flat, rn->bonusHaste, 0});
    if (rn->bonusArmor != 0.0f) s.armor.addModifier({modSrc, ModifierOp::BonusFlat, rn->bonusArmor, 0});
    if (rn->bonusHp != 0.0f) s.maxHp.addModifier({modSrc, ModifierOp::BonusFlat, rn->bonusHp, 0});
    if (rn->bonusMagicResist != 0.0f) s.magicResist.addModifier({modSrc, ModifierOp::Flat, rn->bonusMagicResist, 0});
    if (rn->bonusStr != 0.0f) s.strength.addModifier({modSrc, ModifierOp::Flat, rn->bonusStr, 0});
    if (rn->bonusAgi != 0.0f) s.agility.addModifier({modSrc, ModifierOp::Flat, rn->bonusAgi, 0});
    if (rn->bonusSta != 0.0f) s.stamina.addModifier({modSrc, ModifierOp::Flat, rn->bonusSta, 0});
    if (rn->bonusSpi != 0.0f) s.spirit.addModifier({modSrc, ModifierOp::Flat, rn->bonusSpi, 0});
    if (rn->bonusInt != 0.0f) s.intelligence.addModifier({modSrc, ModifierOp::Flat, rn->bonusInt, 0});
    if (rn->bonusMp5 != 0.0f) s.mp5.addModifier({modSrc, ModifierOp::BonusFlat, rn->bonusMp5, 0});
    if (rn->bonusSpeedPct != 0.0f) s.moveSpeed.addModifier({modSrc, ModifierOp::Percent, rn->bonusSpeedPct, 0});
    if (rn->bonusCrit != 0.0f) s.critChance.addModifier({modSrc, ModifierOp::Flat, rn->bonusCrit, 0});
    if (rn->bonusCritDamage != 0.0f) {
        s.critMult.addModifier({modSrc, ModifierOp::Flat, rn->bonusCritDamage, 0});
        s.spellCritMult.addModifier({modSrc, ModifierOp::Flat, rn->bonusCritDamage, 0});
    }
    if (rn->bonusDodge != 0.0f) s.dodgeChance.addModifier({modSrc, ModifierOp::Flat, rn->bonusDodge, 0});
    if (rn->bonusHit != 0.0f) s.hitChance.addModifier({modSrc, ModifierOp::Flat, rn->bonusHit, 0});
    if (rn->bonusSpellHit != 0.0f) s.spellHitChance.addModifier({modSrc, ModifierOp::Flat, rn->bonusSpellHit, 0});
    recomputeWeaponSkillBonuses(e);
    recomputeDerivedAttributes(e);
}

void SimWorld::applyRunesForEquippedSlot(entt::entity e, std::size_t slotIdx) {
    auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!eq || slotIdx >= EquipmentComp::kSlotCount) return;
    auto& sl = eq->slots[slotIdx];
    if (!sl.has_value()) return;
    const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
    if (!ip) return;
    const int32_t socketCap = EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets);
    if (ip->itemLevel < kMinRuneSocketItemLevel) sl->item.extraRuneSockets = 0;
    for (int32_t i = 0; i < static_cast<int32_t>(kRuneSocketCap); ++i) {
        const std::size_t si = static_cast<std::size_t>(i);
        if (sl->runeModSources[si] != 0) {
            applyRuneModifiers(e, sl->runeModSources[si], "", false);
            sl->runeModSources[si] = 0;
        }
        if (i >= socketCap) {
            sl->item.runes[si].clear();
            continue;
        }
        const std::string& rid = sl->item.runes[si];
        if (rid.empty() || !bakedDb_.getRuneById(ProtoId(rid))) continue;
        sl->runeModSources[si] = nextRuneModId_++;
        applyRuneModifiers(e, sl->runeModSources[si], rid, true);
    }
}

void SimWorld::clearRuneModifiersForEquippedSlot(entt::entity e, std::size_t slotIdx) {
    auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!eq || slotIdx >= EquipmentComp::kSlotCount) return;
    auto& sl = eq->slots[slotIdx];
    if (!sl.has_value()) return;
    bool any = false;
    for (auto& src : sl->runeModSources) {
        if (src != 0) {
            applyRuneModifiers(e, src, "", false);
            src = 0;
            any = true;
        }
    }
    (void)any;
}

void SimWorld::triggerWeaponRunesOnHit(EntityHandle attacker, EntityHandle victim) {
    entt::entity ae = resolveEntity(attacker);
    if (ae == entt::null || !registry_.all_of<EquipmentComp>(ae)) return;
    const auto& eq = registry_.get<EquipmentComp>(ae);
    const int32_t slots[2] = {static_cast<int32_t>(EquipSlot::MainHand), static_cast<int32_t>(EquipSlot::OffHand)};
    bool lifestealHealed = false;
    float healSum = 0.0f;
    std::vector<std::string_view> rolledProcRunes;
    for (int32_t idx : slots) {
        const auto& sl = eq.slots[static_cast<std::size_t>(idx)];
        if (!sl.has_value()) continue;
        for (const auto& rid : sl->item.runes) {
            if (rid.empty()) continue;
            const auto* rn = bakedDb_.getRuneById(ProtoId(rid));
            if (!rn) continue;
            if (!rn->onHitBuffStr.empty()) addBuff(victim, rn->onHitBuffStr, -1.0f);
            if (rn->onHitLifesteal > 0.0f) {
                auto& st = registry_.get<StatsComp>(ae);
                st.hp = std::min(static_cast<float>(st.maxHp.value()), st.hp + rn->onHitLifesteal);
                lifestealHealed = true;
                healSum += rn->onHitLifesteal;
                tryTriggerProc(attacker, rn->idStr + ":lifesteal_sheen", 0.0f, 1.5f, "", 1.8f,
                               Color4{0.35f, 1.0f, 0.72f, 1.0f}, "");
            }
            const bool hasSelfBuff = !rn->procSelfBuffStr.empty() && rn->procSelfBuffStr.starts_with("buff.");
            const bool wantsGlow = rn->procGlowSec > 0.0f && !hasSelfBuff;
            if (hasSelfBuff || wantsGlow) {
                // 同名符文在一次挥击判定中只 roll 一次触发，避免多颗红宝石叠加独立概率。
                if (std::find(rolledProcRunes.begin(), rolledProcRunes.end(), rn->idStr) != rolledProcRunes.end()) continue;
                rolledProcRunes.push_back(rn->idStr);
                tryTriggerProc(attacker, rn->idStr, rn->procChance, rn->procCooldownSec,
                               rn->procSelfBuffStr, rn->procGlowSec > 0.0f ? rn->procGlowSec : 4.0f,
                               Color4{1.0f, 0.52f, 0.24f, 1.0f}, "符文触发!");
            }
        }
    }
    if (lifestealHealed) {
        const Vec2 pos = registry_.get<TransformComp>(ae).pos;
        showFloatingText(std::format("+{:.0f} 符文吸血", healSum), pos.x, pos.y);
    }
}

namespace {
// Returns a deterministic consumable item id that carries this rune (lexicographically smallest).
std::string FindRuneItemId(const BakedObjectDB& db, const std::string& runeId) {
    std::string best;
    for (const auto& it : db.items()) {
        if (it.socketRune == runeId && (best.empty() || it.idStr < best)) best = it.idStr;
    }
    return best;
}
} // namespace

bool SimWorld::socketRune(EntityHandle hero, int32_t equipSlotIdx, std::string_view runeId) {
    return socketRuneImpl(hero, equipSlotIdx, runeId, true);
}

bool SimWorld::socketRuneImpl(EntityHandle hero, int32_t equipSlotIdx, std::string_view runeId, bool consumeBagItem) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp, InventoryComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    const auto* rn = bakedDb_.getRuneById(ProtoId(runeId));
    if (!rn) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!ClassMatch(bakedDb_, id, rn->classRestriction)) {
        showFloatingText("职业不符，无法镶嵌该符文", pos.x, pos.y);
        return false;
    }
    auto& eq = registry_.get<EquipmentComp>(e);
    auto& sl = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!sl.has_value()) {
        showFloatingText("该装备槽位为空", pos.x, pos.y);
        return false;
    }
    const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
    if (!ip) return false;
    const int32_t socketCap = EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets);
    if (socketCap <= 0) {
        showFloatingText(ip->itemLevel < kMinRuneSocketItemLevel ? "物品等级低于30的装备没有符文孔" : "该装备没有符文孔", pos.x, pos.y);
        return false;
    }
    int32_t freeSocket = -1;
    for (int32_t i = 0; i < socketCap; ++i) {
        if (sl->item.runes[static_cast<std::size_t>(i)].empty()) { freeSocket = i; break; }
    }
    if (freeSocket < 0) {
        showFloatingText("符文孔已满，请先取下已有符文", pos.x, pos.y);
        return false;
    }
    // Consume one rune item from the bag (item with item.socket_rune == runeId).
    auto& inv = registry_.get<InventoryComp>(e);
    int32_t bagSlot = -1;
    const BakedItemProto* runeItemProto = nullptr;
    for (std::size_t i = 0; i < inv.slots.size(); ++i) {
        const auto& islot = inv.slots[i];
        if (!islot.has_value()) continue;
        const auto* p = bakedDb_.getItemById(ProtoId(islot->itemId));
        if (p && p->socketRune == rn->idStr) {
            bagSlot = static_cast<int32_t>(i);
            runeItemProto = p;
            break;
        }
    }
    if (consumeBagItem && (bagSlot < 0 || !runeItemProto)) {
        showFloatingText("背包中没有该符文", pos.x, pos.y);
        return false;
    }
    if (consumeBagItem) {
        auto& bslot = inv.slots[static_cast<std::size_t>(bagSlot)];
        --bslot->charges;
        if (bslot->charges <= 0) {
            if (bslot->stackCount > 1) {
                --bslot->stackCount;
                bslot->charges = std::max(1, runeItemProto->maxCharges);
            } else {
                applyItemModifiers(e, *bslot, false);
                bslot.reset();
            }
        }
    }
    const std::size_t fs = static_cast<std::size_t>(freeSocket);
    sl->item.runes[fs] = rn->idStr;
    sl->runeModSources[fs] = nextRuneModId_++;
    applyRuneModifiers(e, sl->runeModSources[fs], rn->idStr, true);
    showFloatingText("镶嵌符文: " + LookupName(bakedDb_, rn->nameKey, rn->idStr), pos.x, pos.y);
    playEffect("enchant", pos.x, pos.y);
    return true;
}

bool SimWorld::removeRune(EntityHandle hero, int32_t equipSlotIdx, int32_t socketIdx) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    if (socketIdx < 0 || socketIdx >= static_cast<int32_t>(kRuneSocketCap)) return false;
    auto& eq = registry_.get<EquipmentComp>(e);
    auto& sl = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!sl.has_value()) return false;
    const std::size_t si = static_cast<std::size_t>(socketIdx);
    const std::string runeId = sl->item.runes[si];
    if (runeId.empty()) return false;

    if (sl->runeModSources[si] != 0) {
        applyRuneModifiers(e, sl->runeModSources[si], "", false);
        sl->runeModSources[si] = 0;
    }
    sl->item.runes[si].clear();

    const auto* rn = bakedDb_.getRuneById(ProtoId(runeId));
    const std::string runeName = rn ? LookupName(bakedDb_, rn->nameKey, rn->idStr) : runeId;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const std::string returnItemId = FindRuneItemId(bakedDb_, runeId);
    if (!returnItemId.empty()) {
        if (!giveItem(hero, returnItemId)) spawnGroundItem(returnItemId, pos.x + 0.8f, pos.y);
    }
    showFloatingText("取下符文: " + runeName, pos.x, pos.y);
    return true;
}

bool SimWorld::hasRune(EntityHandle hero, int32_t equipSlotIdx) const {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    const auto& eq = registry_.get<EquipmentComp>(e);
    const auto& sl = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!sl.has_value()) return false;
    for (const auto& r : sl->item.runes) {
        if (!r.empty()) return true;
    }
    return false;
}

RuneView SimWorld::inspectRunes(EntityHandle hero) const {
    RuneView view;
    view.hero = hero;
    entt::entity e = resolveEntity(hero);
    if (e == entt::null) return view;
    if (const auto* eq = registry_.try_get<EquipmentComp>(e)) {
        for (int32_t idx = 0; idx < static_cast<int32_t>(EquipmentComp::kSlotCount); ++idx) {
            const auto& sl = eq->slots[static_cast<std::size_t>(idx)];
            if (!sl.has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
            RuneEquipSlotView sv;
            sv.equipSlotIdx = idx;
            sv.occupied = true;
            sv.itemId = sl->item.itemId;
            sv.itemName = ip ? LookupName(bakedDb_, ip->nameKey, ip->idStr) : sl->item.itemId;
            sv.slotLabel = EquipSlotNameZh(static_cast<EquipSlot>(idx));
            sv.socketCount = ip ? EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets) : 0;
            for (int32_t i = 0; i < static_cast<int32_t>(kRuneSocketCap); ++i) {
                const std::size_t si = static_cast<std::size_t>(i);
                RuneSocketView& rv = sv.sockets[si];
                rv.runeId = (i < sv.socketCount) ? sl->item.runes[si] : std::string();
                if (!rv.runeId.empty()) {
                    if (const auto* rn = bakedDb_.getRuneById(ProtoId(rv.runeId))) {
                        rv.displayName = LookupName(bakedDb_, rn->nameKey, rn->idStr);
                        rv.runeType = rn->runeType;
                        rv.tier = rn->tier;
                    } else {
                        rv.displayName = rv.runeId;
                    }
                }
            }
            view.equipSlots.push_back(std::move(sv));
        }
    }
    if (const auto* inv = registry_.try_get<InventoryComp>(e)) {
        for (std::size_t i = 0; i < inv->slots.size(); ++i) {
            const auto& sl = inv->slots[i];
            if (!sl.has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(sl->itemId));
            if (!ip || ip->socketRune.empty()) continue;
            const auto* rn = bakedDb_.getRuneById(ProtoId(ip->socketRune));
            RuneBagEntryView bv;
            bv.invSlot = static_cast<int32_t>(i);
            bv.itemId = ip->idStr;
            bv.itemName = LookupName(bakedDb_, ip->nameKey, ip->idStr);
            bv.runeId = ip->socketRune;
            bv.runeName = rn ? LookupName(bakedDb_, rn->nameKey, rn->idStr) : ip->socketRune;
            bv.runeType = rn ? rn->runeType : std::string();
            bv.tier = rn ? rn->tier : 0;
            bv.count = std::max(1, sl->stackCount);
            view.bagRunes.push_back(std::move(bv));
        }
    }
    return view;
}

// ============================================================================
// v44: Enchanter NPC — salvage gear into materials; spend materials + gold to enchant / socket gems
// ============================================================================

namespace {

constexpr const char* kMatArcaneDust = "item.mat.arcane_dust";
constexpr const char* kMatMagicEssence = "item.mat.magic_essence";
constexpr const char* kMatVoidCrystal = "item.mat.void_crystal";
constexpr const char* kMatNexusCore = "item.mat.nexus_core";
constexpr const char* kGemShard = "item.mat.gem_shard";
constexpr const char* kGemRadiant = "item.mat.radiant_gem";
constexpr const char* kGemPrismatic = "item.mat.prismatic_gem";

void AddYield(std::vector<MaterialCostEntry>& out, const char* id, int32_t n) {
    if (n <= 0) return;
    for (auto& m : out) {
        if (m.itemId == id) { m.count += n; return; }
    }
    out.push_back({id, n});
}

bool IsJewelrySlot(EquipSlot s) noexcept {
    return s == EquipSlot::Neck || s == EquipSlot::Ring1 || s == EquipSlot::Ring2 || s == EquipSlot::Accessory;
}

// Deterministic salvage table: enchant materials scale with rarity, gem materials from rarity + jewelry bonus.
std::vector<MaterialCostEntry> ComputeSalvageYield(const BakedItemProto& ip, uint64_t instanceId) {
    std::vector<MaterialCostEntry> out;
    const int32_t q = 1 + std::max(0, ip.itemLevel) / 30;
    const uint64_t h = (Fnv1a64(ip.idStr) ^ (instanceId * 0x9E3779B97F4A7C15ULL)) >> 11;
    const int32_t hm2 = static_cast<int32_t>(h % 2);
    const int32_t hm3 = static_cast<int32_t>(h % 3);
    const int32_t gm = IsJewelrySlot(ip.equipSlot) ? 2 : 1;
    switch (std::clamp(static_cast<int32_t>(ip.rarity), 0, 5)) {
        case 0:
            AddYield(out, kMatArcaneDust, 2 * q);
            AddYield(out, kGemShard, hm2 * gm);
            break;
        case 1:
            AddYield(out, kMatArcaneDust, 2 * q);
            AddYield(out, kMatMagicEssence, q);
            AddYield(out, kGemShard, (1 + hm2) * gm);
            break;
        case 2:
            AddYield(out, kMatArcaneDust, 2 * q);
            AddYield(out, kMatMagicEssence, q);
            AddYield(out, kMatVoidCrystal, q);
            AddYield(out, kGemShard, q * gm);
            AddYield(out, kGemRadiant, (hm3 == 0 ? 1 : 0) * gm);
            break;
        case 3:
            AddYield(out, kMatVoidCrystal, q + 1);
            AddYield(out, kMatNexusCore, 1);
            AddYield(out, kGemRadiant, (1 + hm2) * gm);
            break;
        case 4:
            AddYield(out, kMatNexusCore, q + 1);
            AddYield(out, kMatVoidCrystal, q);
            AddYield(out, kGemRadiant, q * gm);
            AddYield(out, kGemPrismatic, gm);
            break;
        default:
            AddYield(out, kMatNexusCore, 2 * q + 1);
            AddYield(out, kGemPrismatic, (2 + hm2) * gm);
            AddYield(out, kGemRadiant, q * gm);
            break;
    }
    return out;
}

std::string FormatYieldText(const BakedObjectDB& db, const std::vector<MaterialCostEntry>& mats) {
    std::string s;
    for (const auto& m : mats) {
        const auto* ip = db.getItemById(ProtoId(m.itemId));
        if (!s.empty()) s += "、";
        s += (ip ? LookupName(db, ip->nameKey, ip->idStr) : m.itemId) + "×" + std::to_string(m.count);
    }
    return s;
}

} // namespace

std::vector<EntityHandle> SimWorld::allEnchanterNpcs() const {
    std::vector<EntityHandle> out;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e != entt::null && registry_.all_of<EnchanterComp>(e)) out.push_back(h);
    }
    return out;
}

EntityHandle SimWorld::nearestEnchanterInRange(EntityHandle hero) const {
    entt::entity he = resolveEntity(hero);
    if (he == entt::null || !registry_.all_of<TransformComp>(he)) return kInvalidEntity;
    const Vec2 hp = registry_.get<TransformComp>(he).pos;
    EntityHandle best = kInvalidEntity;
    float bestD = 1e30f;
    for (EntityHandle h : allEnchanterNpcs()) {
        entt::entity ne = resolveEntity(h);
        if (ne == entt::null || !registry_.all_of<TransformComp>(ne)) continue;
        const float d = Vec2::distance(hp, registry_.get<TransformComp>(ne).pos);
        if (d <= registry_.get<EnchanterComp>(ne).interactRange && d < bestD) {
            bestD = d;
            best = h;
        }
    }
    return best;
}

EntityHandle SimWorld::resolveEnchanter(EntityHandle hero, EntityHandle npc, bool announce) {
    entt::entity he = resolveEntity(hero);
    if (he == entt::null || !registry_.all_of<TransformComp>(he)) return kInvalidEntity;
    const Vec2 hp = registry_.get<TransformComp>(he).pos;
    if (npc.valid()) {
        entt::entity ne = resolveEntity(npc);
        if (ne != entt::null && registry_.all_of<EnchanterComp, TransformComp>(ne) &&
            Vec2::distance(hp, registry_.get<TransformComp>(ne).pos) <= registry_.get<EnchanterComp>(ne).interactRange) {
            return npc;
        }
    }
    const EntityHandle nearest = nearestEnchanterInRange(hero);
    if (!nearest.valid() && announce) showFloatingText("请靠近附魔商人!", hp.x, hp.y);
    return nearest;
}

int32_t SimWorld::countItem(EntityHandle h, std::string_view itemId) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return 0;
    int32_t n = 0;
    for (const auto& s : registry_.get<InventoryComp>(e).slots) {
        if (s.has_value() && s->itemId == itemId) n += std::max(1, s->stackCount);
    }
    return n;
}

bool SimWorld::canAffordCost(EntityHandle hero, const std::vector<MaterialCostEntry>& mats, int32_t gold) const {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp>(e)) return false;
    const int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
    if (owner < 0 || owner >= 8) return false;
    if (playerGold_[static_cast<std::size_t>(owner)] < gold) return false;
    for (const auto& m : mats) {
        if (countItem(hero, m.itemId) < m.count) return false;
    }
    return true;
}

bool SimWorld::consumeCost(entt::entity e, const std::vector<MaterialCostEntry>& mats, int32_t gold) {
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, InventoryComp>(e)) return false;
    const int32_t owner = registry_.get<UnitIdentityComp>(e).owner;
    if (owner < 0 || owner >= 8) return false;
    playerGold_[static_cast<std::size_t>(owner)] -= gold;
    auto& inv = registry_.get<InventoryComp>(e);
    for (const auto& m : mats) {
        int32_t remaining = m.count;
        for (auto& slot : inv.slots) {
            if (remaining <= 0) break;
            if (!slot.has_value() || slot->itemId != m.itemId) continue;
            const int32_t take = std::min(remaining, std::max(1, slot->stackCount));
            slot->stackCount = std::max(1, slot->stackCount) - take;
            remaining -= take;
            if (slot->stackCount <= 0) {
                applyItemModifiers(e, *slot, false);
                slot.reset();
            }
        }
    }
    return true;
}

SalvagePreview SimWorld::previewSalvage(EntityHandle hero, int32_t invSlot) const {
    SalvagePreview pv;
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) { pv.reason = "无效的英雄"; return pv; }
    const auto& inv = registry_.get<InventoryComp>(e);
    if (invSlot < 0 || invSlot >= static_cast<int32_t>(inv.slots.size()) ||
        !inv.slots[static_cast<std::size_t>(invSlot)].has_value()) {
        pv.reason = "该背包格为空";
        return pv;
    }
    const auto& slot = *inv.slots[static_cast<std::size_t>(invSlot)];
    const auto* ip = bakedDb_.getItemById(ProtoId(slot.itemId));
    if (!ip || ip->itemKind != "equipment" || ip->equipSlot == EquipSlot::None) {
        pv.reason = "只有装备可以分解";
        return pv;
    }
    for (const auto& r : slot.runes) {
        if (!r.empty()) { pv.reason = "请先取下装备上镶嵌的宝石"; return pv; }
    }
    for (auto& m : ComputeSalvageYield(*ip, slot.instanceId)) {
        if (bakedDb_.getItemById(ProtoId(m.itemId))) pv.yield.push_back(std::move(m));
    }
    if (pv.yield.empty()) { pv.reason = "该物品无法分解"; return pv; }
    pv.ok = true;
    return pv;
}

bool SimWorld::salvageCore(EntityHandle hero, int32_t invSlot, std::vector<MaterialCostEntry>& totals,
                           std::string* nameOut) {
    const SalvagePreview pv = previewSalvage(hero, invSlot);
    if (!pv.ok) return false;
    entt::entity e = resolveEntity(hero);
    auto& inv = registry_.get<InventoryComp>(e);
    auto& slot = inv.slots[static_cast<std::size_t>(invSlot)];
    if (nameOut) {
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
        *nameOut = ip ? LookupName(bakedDb_, ip->nameKey, ip->idStr) : slot->itemId;
    }
    applyItemModifiers(e, *slot, false);
    slot.reset();
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    for (const auto& m : pv.yield) {
        for (int32_t i = 0; i < m.count; ++i) {
            if (!giveItem(hero, m.itemId)) spawnGroundItem(m.itemId, pos.x + 0.8f, pos.y);
        }
        bool merged = false;
        for (auto& t : totals) {
            if (t.itemId == m.itemId) { t.count += m.count; merged = true; break; }
        }
        if (!merged) totals.push_back(m);
    }
    return true;
}

bool SimWorld::salvageInventoryItem(EntityHandle hero, EntityHandle npc, int32_t invSlot) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<InventoryComp, TransformComp, UnitIdentityComp>(e)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!resolveEnchanter(hero, npc, true).valid()) return false;
    const SalvagePreview pv = previewSalvage(hero, invSlot);
    if (!pv.ok) {
        showFloatingText(pv.reason, pos.x, pos.y);
        return false;
    }
    std::vector<MaterialCostEntry> totals;
    std::string name;
    if (!salvageCore(hero, invSlot, totals, &name)) return false;
    showFloatingText("分解 " + name + " → " + FormatYieldText(bakedDb_, totals), pos.x, pos.y);
    playEffect("enchant", pos.x, pos.y);
    return true;
}

int32_t SimWorld::salvageInventoryByRarity(EntityHandle hero, EntityHandle npc, int32_t maxRarity) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<InventoryComp, TransformComp, UnitIdentityComp>(e)) return 0;
    if (registry_.get<UnitIdentityComp>(e).dead) return 0;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!resolveEnchanter(hero, npc, true).valid()) return 0;
    maxRarity = std::clamp(maxRarity, 0, 5);
    std::vector<MaterialCostEntry> totals;
    int32_t count = 0;
    const int32_t slotCount = static_cast<int32_t>(registry_.get<InventoryComp>(e).slots.size());
    for (int32_t i = 0; i < slotCount; ++i) {
        const auto& s = registry_.get<InventoryComp>(e).slots[static_cast<std::size_t>(i)];
        if (!s.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(s->itemId));
        if (!ip || static_cast<int32_t>(ip->rarity) > maxRarity) continue;
        if (salvageCore(hero, i, totals, nullptr)) ++count;
    }
    if (count > 0) {
        showFloatingText(std::format("批量分解 {} 件 → {}", count, FormatYieldText(bakedDb_, totals)), pos.x, pos.y);
        playEffect("enchant", pos.x, pos.y);
    } else {
        showFloatingText("没有可分解的装备", pos.x, pos.y);
    }
    return count;
}

bool SimWorld::enchantViaNpc(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx, std::string_view enchantId) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp, InventoryComp, TransformComp, UnitIdentityComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const auto* en = bakedDb_.getEnchantById(ProtoId(enchantId));
    if (!en) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!resolveEnchanter(hero, npc, true).valid()) return false;
    const auto& slot = registry_.get<EquipmentComp>(e).slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!slot.has_value()) {
        showFloatingText("该装备槽位为空", pos.x, pos.y);
        return false;
    }
    if (!en->allowsEquipSlot(equipSlotIdx)) {
        showFloatingText("该附魔不适用于此部位", pos.x, pos.y);
        return false;
    }
    if (slot->enchantId == en->idStr) {
        showFloatingText("该装备已附有此附魔", pos.x, pos.y);
        return false;
    }
    if (en->materialCost.empty() && en->goldCost <= 0) {
        showFloatingText("附魔商人不提供该附魔", pos.x, pos.y);
        return false;
    }
    if (!canAffordCost(hero, en->materialCost, en->goldCost)) {
        showFloatingText("附魔材料或金币不足!", pos.x, pos.y);
        return false;
    }
    if (!enchantEquipSlot(hero, equipSlotIdx, enchantId)) return false;
    consumeCost(e, en->materialCost, en->goldCost);
    return true;
}

namespace {

void ComputeReforgeCost(const BakedItemProto& ip, std::vector<MaterialCostEntry>& mats, int32_t& gold) {
    mats.clear();
    const int32_t ilvl = std::max(1, ip.itemLevel);
    const int32_t r = std::clamp(static_cast<int32_t>(ip.rarity), 0, 5);
    gold = 40 + ilvl * 3 + r * 30;
    if (r <= 2) {
        mats.push_back({kMatArcaneDust, 3 + ilvl / 30});
        mats.push_back({kMatMagicEssence, 1 + r / 2});
    } else {
        mats.push_back({kMatArcaneDust, 2 + ilvl / 40});
        mats.push_back({kMatMagicEssence, 3 + (r - 3)});
        mats.push_back({kMatVoidCrystal, (r >= 4) ? 2 : 1});
    }
}

} // namespace

ReforgePreview SimWorld::previewReforgeAffixes(EntityHandle hero, int32_t equipSlotIdx) const {
    ReforgePreview pv;
    const entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp>(e)) { pv.reason = "无效的英雄"; return pv; }
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) {
        pv.reason = "无效的装备槽位"; return pv;
    }
    const auto& slot = registry_.get<EquipmentComp>(e).slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!slot.has_value()) { pv.reason = "该装备槽位为空"; return pv; }
    const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
    if (!ip || !ItemEligibleForRandomAffixes(*ip)) {
        pv.reason = "该装备不参与随机词缀洗练";
        return pv;
    }
    ComputeReforgeCost(*ip, pv.cost, pv.gold);
    pv.affixCount = static_cast<int32_t>(slot->item.affixes.size());
    pv.quality = ItemAffixesQuality(slot->item.affixes);
    pv.ok = true;
    return pv;
}

bool SimWorld::reforgeItemAffixes(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx) {
    const entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp, InventoryComp, TransformComp, UnitIdentityComp>(e)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!resolveEnchanter(hero, npc, true).valid()) return false;

    const ReforgePreview pv = previewReforgeAffixes(hero, equipSlotIdx);
    if (!pv.ok) {
        showFloatingText(pv.reason, pos.x, pos.y);
        return false;
    }
    if (!canAffordCost(hero, pv.cost, pv.gold)) {
        showFloatingText("洗练材料或金币不足!", pos.x, pos.y);
        return false;
    }
    auto& slot = registry_.get<EquipmentComp>(e).slots[static_cast<std::size_t>(equipSlotIdx)];
    const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
    if (!ip) return false;

    auto rolled = RollRandomItemAffixes(*ip, lootAffixRng_);
    const float newWeaponScale = RollWeaponDamageScale(*ip, lootAffixRng_);
    // 用同一个 instanceId 先卸旧再加新，模板属性保持不动，仅替换随机词缀与武器白字浮动倍率。
    applyItemModifiers(e, slot->item, false);
    slot->item.affixes = std::move(rolled);
    slot->item.weaponDmgScale = newWeaponScale;
    applyItemModifiers(e, slot->item, true);
    recomputeWeaponAndSetBonuses(e);
    consumeCost(e, pv.cost, pv.gold);

    if (WeaponEligibleForDamageRoll(*ip)) {
        showFloatingText(std::format("洗练完成！词缀完美度 {:.0f}% · 武器伤害 {:.0f}%",
                                     ItemAffixesQuality(slot->item.affixes) * 100.0f, newWeaponScale * 100.0f),
                         pos.x, pos.y);
    } else {
        showFloatingText(std::format("词缀洗练完成！完美度 {:.0f}%", ItemAffixesQuality(slot->item.affixes) * 100.0f),
                         pos.x, pos.y);
    }
    playEffect("enchant", pos.x, pos.y);
    return true;
}

bool SimWorld::punchEquipmentSocket(EntityHandle hero, int32_t bagSlotIndex, int32_t equipSlotIdx) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<InventoryComp, EquipmentComp, UnitIdentityComp, TransformComp>(e)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;

    auto& inv = registry_.get<InventoryComp>(e);
    if (bagSlotIndex < 0 || bagSlotIndex >= static_cast<int32_t>(inv.slots.size())) return false;
    auto& slot = inv.slots[static_cast<std::size_t>(bagSlotIndex)];
    if (!slot.has_value()) return false;
    const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
    if (!ip || ip->itemKind != "consumable" || ip->addRuneSocket <= 0) return false;

    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) {
        showFloatingText("请选择要开孔的装备部位", pos.x, pos.y);
        return false;
    }
    auto& eq = registry_.get<EquipmentComp>(e);
    auto& es = eq.slots[static_cast<std::size_t>(equipSlotIdx)];
    if (!es.has_value()) {
        showFloatingText("目标部位没有穿戴装备", pos.x, pos.y);
        return false;
    }
    const auto* targetIp = bakedDb_.getItemById(ProtoId(es->item.itemId));
    if (!targetIp) return false;
    if (targetIp->itemLevel < kMinRuneSocketItemLevel) {
        showFloatingText("物品等级低于30的装备无法打孔", pos.x, pos.y);
        return false;
    }
    if (targetIp->rarity < ItemRarity::Legendary) {
        showFloatingText("只能给传奇及以上品质的装备打孔", pos.x, pos.y);
        return false;
    }
    const int32_t curCap = EffectiveRuneSocketCap(targetIp->itemLevel, targetIp->runeSockets, es->item.extraRuneSockets);
    if (curCap >= static_cast<int32_t>(kRuneSocketCap)) {
        showFloatingText("该装备宝石孔已达上限（3 孔）", pos.x, pos.y);
        return false;
    }
    const int32_t add = std::min(ip->addRuneSocket, static_cast<int32_t>(kRuneSocketCap) - curCap);
    es->item.extraRuneSockets += add;
    applyRunesForEquippedSlot(e, static_cast<std::size_t>(equipSlotIdx));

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
    showFloatingText(std::format("打孔成功：{} 宝石孔 +{}（共 {} 孔）", targetIp->idStr, add, curCap + add), pos.x, pos.y);
    playEffect("enchant", pos.x, pos.y);
    EventContext useCtx;
    useCtx.eventName = "OnItemUse";
    useCtx.triggeringUnit = hero;
    useCtx.eventText = ip->idStr;
    deferredEvents_.push_back({"OnItemUse", "", useCtx});
    return true;
}

bool SimWorld::socketGemViaNpc(EntityHandle hero, EntityHandle npc, int32_t equipSlotIdx, std::string_view runeId) {
    entt::entity e = resolveEntity(hero);
    if (e == entt::null || !registry_.all_of<EquipmentComp, InventoryComp, TransformComp, UnitIdentityComp>(e)) return false;
    if (equipSlotIdx < 0 || equipSlotIdx >= static_cast<int32_t>(EquipmentComp::kSlotCount)) return false;
    if (registry_.get<UnitIdentityComp>(e).dead) return false;
    const auto* rn = bakedDb_.getRuneById(ProtoId(runeId));
    if (!rn) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (!resolveEnchanter(hero, npc, true).valid()) return false;
    // A gem item already in the bag is used first (no materials / gold needed).
    for (const auto& s : registry_.get<InventoryComp>(e).slots) {
        if (!s.has_value()) continue;
        const auto* p = bakedDb_.getItemById(ProtoId(s->itemId));
        if (p && p->socketRune == rn->idStr) return socketRuneImpl(hero, equipSlotIdx, runeId, true);
    }
    if (rn->materialCost.empty() && rn->goldCost <= 0) {
        showFloatingText("附魔商人无法制作该宝石，需自备", pos.x, pos.y);
        return false;
    }
    if (!canAffordCost(hero, rn->materialCost, rn->goldCost)) {
        showFloatingText("镶嵌材料或金币不足!", pos.x, pos.y);
        return false;
    }
    if (!socketRuneImpl(hero, equipSlotIdx, runeId, false)) return false;
    consumeCost(e, rn->materialCost, rn->goldCost);
    return true;
}

} // namespace wce
