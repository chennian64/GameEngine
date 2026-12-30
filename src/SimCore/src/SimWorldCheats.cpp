// Single-player debug cheat command system for WorldEditor PIE and GameClient.
// Strictly gated by SimWorld::canExecuteCheats(): disabled during multiplayer Lockstep sessions,
// replay playback, or when a published map sets MapRules::allowCheats = false (overridden in PIE).

#include "SimCore/SimWorld.hpp"
#include "CoreBase/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <format>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace wce {

namespace {

std::string TrimCopy(std::string_view sv) {
    std::size_t b = 0;
    while (b < sv.size() && std::isspace(static_cast<unsigned char>(sv[b]))) ++b;
    std::size_t e = sv.size();
    while (e > b && std::isspace(static_cast<unsigned char>(sv[e - 1]))) --e;
    return std::string(sv.substr(b, e - b));
}

std::string ToLowerAscii(std::string_view sv) {
    std::string out(sv);
    for (char& ch : out) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    return out;
}

std::vector<std::string> SplitArgs(std::string_view line) {
    std::vector<std::string> out;
    std::size_t i = 0;
    const std::size_t n = line.size();
    while (i < n) {
        while (i < n && std::isspace(static_cast<unsigned char>(line[i]))) ++i;
        if (i >= n) break;
        if (line[i] == '"' || line[i] == '\'') {
            const char quote = line[i++];
            std::string tok;
            while (i < n && line[i] != quote) tok.push_back(line[i++]);
            if (i < n && line[i] == quote) ++i;
            out.push_back(std::move(tok));
        } else {
            std::size_t start = i;
            while (i < n && !std::isspace(static_cast<unsigned char>(line[i]))) ++i;
            out.emplace_back(line.substr(start, i - start));
        }
    }
    return out;
}

bool TryParseInt(std::string_view s, int32_t& out) {
    if (s.empty()) return false;
    std::string tmp(s);
    char* end = nullptr;
    long v = std::strtol(tmp.c_str(), &end, 10);
    if (!end || *end != '\0') return false;
    out = static_cast<int32_t>(std::clamp<long>(v, -100000000L, 100000000L));
    return true;
}

bool TryParseFloat(std::string_view s, float& out) {
    if (s.empty()) return false;
    std::string tmp(s);
    char* end = nullptr;
    float v = std::strtof(tmp.c_str(), &end);
    if (!end || *end != '\0' || !std::isfinite(v)) return false;
    out = v;
    return true;
}

std::string LookupLocalized(const BakedObjectDB& db, const std::string& key, const std::string& fallback) {
    if (key.empty()) return fallback;
    std::string s = db.stringTable().lookup(key);
    if (s.empty() || s == key) return fallback;
    return s;
}

// Flexible prototype matcher: exact id > exact display name > dot-suffix match > substring match.
template <typename ProtoT>
const ProtoT* MatchProto(const std::vector<ProtoT>& list, const BakedObjectDB& db, std::string_view query) {
    if (query.empty()) return nullptr;
    const std::string qLow = ToLowerAscii(query);
    const ProtoT* suffixHit = nullptr;
    const ProtoT* subHit = nullptr;
    for (const auto& p : list) {
        const std::string idLow = ToLowerAscii(p.idStr);
        if (idLow == qLow) return &p;
        const std::string nm = LookupLocalized(db, p.nameKey, p.idStr);
        if (nm == query || ToLowerAscii(nm) == qLow) return &p;
        if (!suffixHit) {
            const auto dot = idLow.rfind('.');
            if (dot != std::string::npos && idLow.substr(dot + 1) == qLow) {
                suffixHit = &p;
            }
        }
        if (!subHit) {
            if (idLow.find(qLow) != std::string::npos || nm.find(query) != std::string::npos ||
                ToLowerAscii(nm).find(qLow) != std::string::npos) {
                subHit = &p;
            }
        }
    }
    return suffixHit ? suffixHit : subHit;
}

bool IsRecognizedCheatVerb(std::string_view verb, bool hasPrefix) {
    // Classic Warcraft III no-prefix cheats
    if (verb == "greedisgood" || verb == "whosyourdaddy" || verb == "iseedeadpeople" ||
        verb == "thereisnospoon" || verb == "keysersoze" || verb == "leafittome") {
        return true;
    }
    if (!hasPrefix) return false;
    return verb == "cheat" || verb == "cheats" || verb == "cheathelp" ||
           verb == "gold" || verb == "lumber" || verb == "wood" || verb == "res" || verb == "resource" ||
           verb == "rep" || verb == "reputation" || verb == "repmax" || verb == "repset" ||
           verb == "item" || verb == "giveitem" || verb == "equip" ||
           verb == "set" || verb == "giveset" || verb == "equipset" || verb == "sets" ||
           verb == "bagmax" || verb == "repair" ||
           verb == "mount" || verb == "glyph" || verb == "rune" ||
           verb == "exp" || verb == "xp" || verb == "lvl" || verb == "level" || verb == "points" ||
           verb == "heal" || verb == "full" || verb == "nocd" || verb == "god" ||
           verb == "reveal" || verb == "map" || verb == "spawn" || verb == "quest" || verb == "tp";
}

} // namespace

void SimWorld::setMultiplayerSession(bool active) noexcept {
    if (multiplayerSession_ == active) return;
    multiplayerSession_ = active;
    // Force overworld monster / boss scaling refresh on the next tick (keeps this method noexcept).
    lastPartyScaleHeroCount_ = -1;
    if (active) {
        // Clear active toggle cheats when transitioning into multiplayer so lockstep stays fair & deterministic.
        const bool wasReveal = cheatRevealMap_;
        cheatGodMode_.fill(false);
        cheatNoCooldown_.fill(false);
        cheatRevealMap_ = false;
        if (wasReveal && !fogOfWar_.empty()) {
            std::fill(fogOfWar_.begin(), fogOfWar_.end(), static_cast<uint8_t>(128));
            fogVisibleTiles_.clear();
            invalidateFogOfWarCache();
        }
    }
}

bool SimWorld::tryExecuteCheatCommand(int32_t player, std::string_view message, std::string* outFeedback) {
    const std::string trimmed = TrimCopy(message);
    if (trimmed.empty()) return false;

    auto tokens = SplitArgs(trimmed);
    if (tokens.empty()) return false;

    std::string rawCmd = tokens[0];
    bool hasPrefix = false;
    if (!rawCmd.empty() && (rawCmd[0] == '-' || rawCmd[0] == '/')) {
        hasPrefix = true;
        rawCmd.erase(rawCmd.begin());
    }
    const std::string verb = ToLowerAscii(rawCmd);
    if (!IsRecognizedCheatVerb(verb, hasPrefix)) return false;

    auto emit = [&](const std::string& msg, bool showHud = true) {
        lastCheatFeedback_ = msg;
        if (outFeedback) *outFeedback = msg;
        if (showHud) showHudMessage(msg, 4.0f);
        Logger::Instance().info("Cheat", "[P{}] {}", player, msg);
    };

    if (player < 0 || player >= 8) {
        emit("无效玩家编号，无法执行调试指令");
        return true;
    }

    if (!canExecuteCheats()) {
        std::string reason;
        if (multiplayerSession_) {
            reason = "联机模式下已禁用调试秘籍（断开联机恢复单人模式后可用）";
        } else if (playbackMode_) {
            reason = "录像回放模式下不可执行调试秘籍";
        } else {
            reason = "当前地图已关闭单人秘籍（可在地图属性中开启 allow_cheats）";
        }
        emit(reason);
        return true;
    }

    auto resolveHero = [&]() -> EntityHandle {
        if (EntityHandle mh = getMainHero(player); mh.valid() && isUnitAlive(mh)) return mh;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner == player) return h;
        }
        return kInvalidEntity;
    };

    auto heroPosOf = [&](EntityHandle h) -> Vec2 {
        if (entt::entity e = resolveEntity(h); e != entt::null) {
            return registry_.get<TransformComp>(e).pos;
        }
        return {terrain_.worldWidth() * 0.5f, terrain_.worldHeight() * 0.5f};
    };

    auto clearCooldownsForPlayer = [&]() {
        hearthstoneCooldownTicks_[static_cast<std::size_t>(player)] = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.owner != player) continue;
            auto& st = registry_.get<StatsComp>(e);
            st.gcdTicks = 0;
            st.schoolLockoutTicks.fill(0);
            if (auto* book = registry_.try_get<AbilityBookComp>(e)) {
                for (auto& sl : book->slots) sl.cooldownTicks = 0;
            }
        }
    };

    // ---- Help ----
    if (verb == "cheat" || verb == "cheats" || verb == "cheathelp") {
        emit("单人调试秘籍: -gold/-lumber/greedisgood | -rep/-repmax/-repset | -item/-equip/-set/-equipset/-sets | -bagmax/-repair | -mount/-glyph/-rune | -exp/-lvl/-points/-heal/-nocd/-god | -reveal/-spawn/-quest/-tp");
        return true;
    }

    // ---- Resources ----
    if (verb == "gold" || verb == "keysersoze") {
        int32_t amt = (verb == "keysersoze") ? 500 : 10000;
        if (tokens.size() >= 2) TryParseInt(tokens[1], amt);
        addGold(player, amt);
        emit(std::format("调试: 金币 {:+d} (当前 {})", amt, getGold(player)));
        return true;
    }
    if (verb == "lumber" || verb == "wood" || verb == "leafittome") {
        int32_t amt = (verb == "leafittome") ? 500 : 10000;
        if (tokens.size() >= 2) TryParseInt(tokens[1], amt);
        addLumber(player, amt);
        emit(std::format("调试: 木材 {:+d} (当前 {})", amt, getLumber(player)));
        return true;
    }
    if (verb == "greedisgood" || verb == "res" || verb == "resource") {
        int32_t amt = 10000;
        if (tokens.size() >= 2) TryParseInt(tokens[1], amt);
        addGold(player, amt);
        addLumber(player, amt);
        emit(std::format("调试: 金币/木材各 {:+d} (金 {} / 木 {})", amt, getGold(player), getLumber(player)));
        return true;
    }

    // ---- Reputation ----
    if (verb == "rep" || verb == "reputation" || verb == "repmax" || verb == "repset") {
        const auto& factions = bakedDb_.factions();
        if (factions.empty()) {
            emit("调试: 当前地图未配置声望阵营");
            return true;
        }
        if (verb == "repmax") {
            const std::string target = (tokens.size() >= 2) ? tokens[1] : "all";
            if (ToLowerAscii(target) == "all") {
                for (const auto& f : factions) setReputation(player, f.idStr, ob::kRepMax);
                emit(std::format("调试: 全部 {} 个阵营声望已设为崇拜 ({})", factions.size(), ob::kRepMax));
            } else if (const auto* fp = MatchProto(factions, bakedDb_, target)) {
                setReputation(player, fp->idStr, ob::kRepMax);
                emit(std::format("调试: {} 声望已设为崇拜 ({})",
                                 LookupLocalized(bakedDb_, fp->nameKey, fp->idStr), ob::kRepMax));
            } else {
                emit("调试: 未找到声望阵营 \"" + target + "\"");
            }
            return true;
        }

        // -rep [faction|all] [delta]  or  -rep [delta]  or  -repset [faction|all] [val]
        int32_t amount = (verb == "repset") ? ob::kRepExaltedThreshold : 5000;
        std::string target = "all";
        if (tokens.size() == 2) {
            int32_t parsed = 0;
            if (TryParseInt(tokens[1], parsed)) {
                amount = parsed;
            } else {
                target = tokens[1];
            }
        } else if (tokens.size() >= 3) {
            target = tokens[1];
            TryParseInt(tokens[2], amount);
        }

        const bool isSet = (verb == "repset");
        if (ToLowerAscii(target) == "all") {
            for (const auto& f : factions) {
                if (isSet) setReputation(player, f.idStr, amount);
                else addReputation(player, f.idStr, amount);
            }
            emit(isSet
                 ? std::format("调试: 全部 {} 个阵营声望设为 {}", factions.size(), ob::ClampReputation(amount))
                 : std::format("调试: 全部 {} 个阵营声望 {:+d}", factions.size(), amount));
        } else if (const auto* fp = MatchProto(factions, bakedDb_, target)) {
            if (isSet) setReputation(player, fp->idStr, amount);
            else addReputation(player, fp->idStr, amount);
            const int32_t nowVal = getReputation(player, fp->idStr);
            const auto st = reputationStandingOf(player, fp->idStr);
            emit(std::format("调试: {} 声望 -> {} ({})",
                             LookupLocalized(bakedDb_, fp->nameKey, fp->idStr), nowVal,
                             ob::ReputationStandingNameZh(st)));
        } else {
            emit("调试: 未找到声望阵营 \"" + target + "\"");
        }
        return true;
    }

    // ---- List available sets ----
    if (verb == "sets") {
        std::string summary;
        for (std::size_t i = 0; i < bakedDb_.sets().size(); ++i) {
            const auto& s = bakedDb_.sets()[i];
            if (!summary.empty()) summary += " | ";
            summary += s.idStr + "(" + LookupLocalized(bakedDb_, s.nameKey, s.idStr) + ")";
            if (i >= 11 && i + 1 < bakedDb_.sets().size()) {
                summary += std::format(" ...共{}套", bakedDb_.sets().size());
                break;
            }
        }
        emit(summary.empty() ? "调试: 当前无套装定义" : ("可用套装: " + summary));
        return true;
    }

    // ---- Items / Equipment / Sets ----
    if (verb == "item" || verb == "giveitem" || verb == "equip") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) {
            emit("调试: 未找到玩家主英雄");
            return true;
        }
        if (tokens.size() < 2) {
            emit(verb == "equip" ? "用法: -equip <物品ID或名称>" : "用法: -item <物品ID或名称> [数量]");
            return true;
        }
        const auto* ip = MatchProto(bakedDb_.items(), bakedDb_, tokens[1]);
        if (!ip) {
            emit("调试: 未找到物品 \"" + tokens[1] + "\"");
            return true;
        }
        const std::string itemName = LookupLocalized(bakedDb_, ip->nameKey, ip->idStr);
        if (verb == "equip") {
            if (ip->equipSlot == EquipSlot::None) {
                emit("调试: " + itemName + " 不是可穿戴装备");
                return true;
            }
            struct BypassGuard {
                bool& flag;
                bool prev;
                explicit BypassGuard(bool& f) : flag(f), prev(f) { flag = true; }
                ~BypassGuard() { flag = prev; }
            } bypassGuard(bypassEquipLevelCheck_);
            if (equipItemDirect(hero, ip->idStr)) {
                emit("调试: 已装备 " + itemName);
            } else {
                // Ensure bag has space or fall back to giveItem
                upgradeInventory(hero, false);
                if (equipItemDirect(hero, ip->idStr)) {
                    emit("调试: 已装备 " + itemName);
                } else {
                    emit("调试: 装备 " + itemName + " 失败（可能受职业/护甲类型/声望限制）");
                }
            }
            return true;
        }
        int32_t count = 1;
        if (tokens.size() >= 3) TryParseInt(tokens[2], count);
        count = std::clamp(count, 1, 20);
        int32_t granted = 0;
        for (int32_t i = 0; i < count; ++i) {
            if (giveItem(hero, ip->idStr)) ++granted;
            else {
                const Vec2 p = heroPosOf(hero);
                spawnGroundItem(ip->idStr, p.x + 1.0f, p.y);
                ++granted;
            }
        }
        emit(std::format("调试: 已获得 {} x{}", itemName, granted));
        return true;
    }

    if (verb == "set" || verb == "giveset" || verb == "equipset") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) {
            emit("调试: 未找到玩家主英雄");
            return true;
        }
        const bool autoEquip = (verb == "equipset");
        const auto& sets = bakedDb_.sets();
        if (sets.empty()) {
            emit("调试: 当前地图无套装原型");
            return true;
        }

        const BakedSetProto* sp = nullptr;
        if (tokens.size() >= 2) {
            sp = MatchProto(sets, bakedDb_, tokens[1]);
            // Fallback: allow passing a class key (e.g. "mage", "warrior") to match that class's set
            if (!sp) {
                const std::string qLow = ToLowerAscii(tokens[1]);
                for (const auto& cand : sets) {
                    int classPieces = 0;
                    for (const auto& it : bakedDb_.items()) {
                        if (it.setIdStr == cand.idStr && ToLowerAscii(it.classRestriction) == qLow) {
                            ++classPieces;
                        }
                    }
                    if (classPieces > 0) { sp = &cand; break; }
                }
            }
        } else {
            // No set argument: automatically pick a set compatible with the hero's class
            const entt::entity he = resolveEntity(hero);
            const HeroClass hc = (he != entt::null) ? registry_.get<UnitIdentityComp>(he).heroClass : HeroClass::None;
            const std::string classKey = HeroClassKey(hc);
            if (!classKey.empty()) {
                for (const auto& cand : sets) {
                    for (const auto& it : bakedDb_.items()) {
                        if (it.setIdStr == cand.idStr && it.classRestriction == classKey) {
                            sp = &cand;
                            break;
                        }
                    }
                    if (sp) break;
                }
            }
            if (!sp) sp = &sets.front();
        }

        if (!sp) {
            emit("调试: 未找到套装 \"" + tokens[1] + "\"（输入 -sets 查看可用套装）");
            return true;
        }

        std::vector<const BakedItemProto*> pieces;
        for (const auto& it : bakedDb_.items()) {
            if (it.setIdStr == sp->idStr) pieces.push_back(&it);
        }
        if (pieces.empty()) {
            emit("调试: 套装 " + sp->idStr + " 下未找到关联装备");
            return true;
        }

        // Ensure hero bag has enough space for the full set
        while (getInventoryBagLevel(hero) < InventoryComp::kMaxBagLevel &&
               getInventoryCapacity(hero) < static_cast<int32_t>(pieces.size()) + 4) {
            if (!upgradeInventory(hero, false)) break;
        }

        int32_t equippedCount = 0;
        int32_t baggedCount = 0;
        const Vec2 hpos = heroPosOf(hero);
        {
            struct BypassGuard {
                bool& flag;
                bool prev;
                explicit BypassGuard(bool& f) : flag(f), prev(f) { flag = true; }
                ~BypassGuard() { flag = prev; }
            } bypassGuard(bypassEquipLevelCheck_);
            for (const auto* piece : pieces) {
                if (autoEquip && piece->equipSlot != EquipSlot::None && equipItemDirect(hero, piece->idStr)) {
                    ++equippedCount;
                } else if (giveItem(hero, piece->idStr)) {
                    ++baggedCount;
                } else {
                    spawnGroundItem(piece->idStr, hpos.x + 1.2f, hpos.y);
                    ++baggedCount;
                }
            }
        }
        const std::string setName = LookupLocalized(bakedDb_, sp->nameKey, sp->idStr);
        if (autoEquip) {
            emit(std::format("调试: 套装 [{}] 已穿戴 {} 件，入包/掉落 {} 件 (当前激活 {} 件)",
                             setName, equippedCount, baggedCount, getActiveSetPieces(hero, sp->idStr)));
        } else {
            emit(std::format("调试: 已发放套装 [{}] 共 {} 件到背包", setName, baggedCount));
        }
        return true;
    }

    if (verb == "bagmax") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        int32_t ups = 0;
        while (upgradeInventory(hero, false)) ++ups;
        emit(std::format("调试: 背包已升至满级 Lv.{} ({}格)", getInventoryBagLevel(hero), getInventoryCapacity(hero)));
        return true;
    }

    if (verb == "repair") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        entt::entity e = resolveEntity(hero);
        if (e != entt::null && registry_.all_of<EquipmentComp>(e)) {
            auto& eq = registry_.get<EquipmentComp>(e);
            int32_t repaired = 0;
            for (auto& slot : eq.slots) {
                if (!slot.has_value()) continue;
                const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
                if (!ip || ip->maxDurability <= 0) continue;
                const int32_t prev = (slot->item.durability < 0) ? ip->maxDurability : slot->item.durability;
                if (prev < ip->maxDurability) {
                    slot->item.durability = ip->maxDurability;
                    if (prev <= 0) applyItemModifiers(e, slot->item, true);
                    ++repaired;
                }
            }
            recomputeWeaponAndSetBonuses(e);
            emit(std::format("调试: 已免费修复 {} 件装备至满耐久", repaired));
        }
        return true;
    }

    // ---- Mounts / Glyphs / Runes ----
    if (verb == "mount") {
        const auto& mounts = bakedDb_.mounts();
        if (mounts.empty()) { emit("调试: 当前地图无坐骑原型"); return true; }
        const std::string target = (tokens.size() >= 2) ? tokens[1] : "all";
        if (ToLowerAscii(target) == "all") {
            int32_t added = 0;
            for (const auto& m : mounts) {
                if (learnMount(player, m.idStr)) ++added;
            }
            emit(std::format("调试: 已解锁全部坐骑（本次新增 {}/{}）", added, mounts.size()));
        } else if (const auto* mp = MatchProto(mounts, bakedDb_, target)) {
            learnMount(player, mp->idStr);
            emit("调试: 已解锁坐骑 " + LookupLocalized(bakedDb_, mp->nameKey, mp->idStr));
        } else {
            emit("调试: 未找到坐骑 \"" + target + "\"");
        }
        return true;
    }

    if (verb == "glyph") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        const auto& glyphs = bakedDb_.glyphs();
        if (glyphs.empty()) { emit("调试: 当前地图无雕文原型"); return true; }
        const std::string target = (tokens.size() >= 2) ? tokens[1] : "all";
        if (ToLowerAscii(target) == "all") {
            int32_t added = 0;
            for (const auto& g : glyphs) {
                if (learnGlyph(hero, g.idStr)) ++added;
            }
            emit(std::format("调试: 已习得全部雕文（本次新增 {}/{}）", added, glyphs.size()));
        } else if (const auto* gp = MatchProto(glyphs, bakedDb_, target)) {
            learnGlyph(hero, gp->idStr);
            emit("调试: 已习得雕文 " + LookupLocalized(bakedDb_, gp->nameKey, gp->idStr));
        } else {
            emit("调试: 未找到雕文 \"" + target + "\"");
        }
        return true;
    }

    if (verb == "rune") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        if (tokens.size() < 2) { emit("用法: -rune <符文ID或名称> [装备槽位0~10]"); return true; }
        const auto* rp = MatchProto(bakedDb_.runes(), bakedDb_, tokens[1]);
        if (!rp) { emit("调试: 未找到符文 \"" + tokens[1] + "\""); return true; }

        int32_t slotIdx = -1;
        if (tokens.size() >= 3) TryParseInt(tokens[2], slotIdx);
        if (slotIdx < 0) {
            // Auto-pick first equipped slot that can accept a rune
            entt::entity e = resolveEntity(hero);
            if (e != entt::null && registry_.all_of<EquipmentComp>(e)) {
                const auto& eq = registry_.get<EquipmentComp>(e);
                for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
                    if (eq.slots[static_cast<std::size_t>(si)].has_value()) {
                        if (socketRune(hero, si, rp->idStr)) {
                            emit(std::format("调试: 已将符文 {} 镶嵌到槽位 {}",
                                             LookupLocalized(bakedDb_, rp->nameKey, rp->idStr), si));
                            return true;
                        }
                    }
                }
            }
            emit("调试: 没有可镶嵌该符文的已穿戴装备槽位");
            return true;
        }
        if (socketRune(hero, slotIdx, rp->idStr)) {
            emit(std::format("调试: 已将符文 {} 镶嵌到槽位 {}",
                             LookupLocalized(bakedDb_, rp->nameKey, rp->idStr), slotIdx));
        } else {
            emit("调试: 符文镶嵌失败（槽位无装备、无空孔或职业不符）");
        }
        return true;
    }

    // ---- Hero Progression & Combat ----
    if (verb == "exp" || verb == "xp") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        int32_t amt = 5000;
        if (tokens.size() >= 2) TryParseInt(tokens[1], amt);
        amt = std::max(1, amt);
        addHeroExpRaw(hero, amt, rules_.heroMaxLevel);
        emit(std::format("调试: 英雄经验 +{} (当前 Lv.{})", amt, getHeroLevel(hero)));
        return true;
    }

    if (verb == "lvl" || verb == "level") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        const int32_t curLv = getHeroLevel(hero);
        int32_t targetLv = curLv + 1;
        if (tokens.size() >= 2) TryParseInt(tokens[1], targetLv);
        targetLv = std::clamp(targetLv, 1, rules_.heroMaxLevel);
        if (targetLv <= curLv) {
            emit(std::format("调试: 英雄当前已为 Lv.{}（目标 {}）", curLv, targetLv));
            return true;
        }
        entt::entity e = resolveEntity(hero);
        int32_t guard = 0;
        while (e != entt::null && getHeroLevel(hero) < targetLv && guard++ < 250) {
            const auto& prog = registry_.get<HeroProgressComp>(e);
            const int32_t need = std::max(1, prog.expToNext - prog.exp);
            addHeroExpRaw(hero, need, targetLv);
        }
        emit(std::format("调试: 英雄已升至 Lv.{}", getHeroLevel(hero)));
        return true;
    }

    if (verb == "points") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        int32_t sp = 5;
        int32_t tp = 5;
        if (tokens.size() >= 2) { TryParseInt(tokens[1], sp); tp = sp; }
        if (tokens.size() >= 3) TryParseInt(tokens[2], tp);
        if (entt::entity e = resolveEntity(hero); e != entt::null && registry_.all_of<HeroProgressComp>(e)) {
            auto& prog = registry_.get<HeroProgressComp>(e);
            prog.skillPoints = std::max(0, prog.skillPoints + sp);
            prog.talentPoints = std::max(0, prog.talentPoints + tp);
            emit(std::format("调试: 技能点 {:+d} / 天赋点 {:+d} (当前 {}/{})", sp, tp, prog.skillPoints, prog.talentPoints));
        }
        return true;
    }

    if (verb == "heal" || verb == "full") {
        int32_t healed = 0;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || id.owner != player || !id.isHero) continue;
            auto& st = registry_.get<StatsComp>(e);
            st.hp = static_cast<float>(st.maxHp.value());
            if (st.maxMana.value() > 0.0) st.mana = static_cast<float>(st.maxMana.value());
            dispelBuffs(h, true);
            const Vec2 p = registry_.get<TransformComp>(e).pos;
            playEffect("level_up", p.x, p.y);
            ++healed;
        }
        emit(std::format("调试: 已为 {} 名友方英雄恢复满生命/法力并驱散减益", healed));
        return true;
    }

    if (verb == "nocd" || verb == "thereisnospoon") {
        bool& flag = cheatNoCooldown_[static_cast<std::size_t>(player)];
        flag = !flag;
        if (flag) clearCooldownsForPlayer();
        emit(flag ? "调试: 零冷却模式已开启（技能/炉石无冷却）" : "调试: 零冷却模式已关闭");
        return true;
    }

    if (verb == "god" || verb == "whosyourdaddy") {
        bool& flag = cheatGodMode_[static_cast<std::size_t>(player)];
        flag = !flag;
        emit(flag ? "调试: 无敌模式已开启（友方单位免疫伤害）" : "调试: 无敌模式已关闭");
        return true;
    }

    // ---- World / Fog / Spawn / Quest / Teleport ----
    if (verb == "reveal" || verb == "map" || verb == "iseedeadpeople") {
        cheatRevealMap_ = !cheatRevealMap_;
        if (!cheatRevealMap_ && !fogOfWar_.empty()) {
            std::fill(fogOfWar_.begin(), fogOfWar_.end(), static_cast<uint8_t>(128));
            fogVisibleTiles_.clear();
        }
        invalidateFogOfWarCache();
        updateFogOfWar();
        emit(cheatRevealMap_ ? "调试: 全图去迷雾已开启" : "调试: 全图去迷雾已关闭");
        return true;
    }

    if (verb == "spawn") {
        if (tokens.size() < 2) { emit("用法: -spawn <单位ID或名称> [数量] [阵营玩家0~7]"); return true; }
        const auto* up = MatchProto(bakedDb_.units(), bakedDb_, tokens[1]);
        if (!up) { emit("调试: 未找到单位原型 \"" + tokens[1] + "\""); return true; }
        int32_t count = 1;
        int32_t owner = 2;
        if (tokens.size() >= 3) TryParseInt(tokens[2], count);
        if (tokens.size() >= 4) TryParseInt(tokens[3], owner);
        count = std::clamp(count, 1, 10);
        owner = std::clamp(owner, 0, 7);
        const Vec2 base = heroPosOf(resolveHero());
        int32_t spawned = 0;
        for (int32_t i = 0; i < count; ++i) {
            const float ang = static_cast<float>(i) * 0.6283185f;
            const Vec2 sp = clampToPlayable({base.x + 3.5f * std::cos(ang), base.y + 3.5f * std::sin(ang)});
            if (createUnit(owner, up->idStr, sp.x, sp.y).valid()) ++spawned;
        }
        emit(std::format("调试: 已生成 {} x{} (玩家 {})", LookupLocalized(bakedDb_, up->nameKey, up->idStr), spawned, owner));
        return true;
    }

    if (verb == "quest") {
        if (quests_.empty()) { emit("调试: 当前地图无任务"); return true; }
        const std::string target = (tokens.size() >= 2) ? tokens[1] : "all";
        if (ToLowerAscii(target) == "all") {
            int32_t done = 0;
            for (const auto& q : quests_) {
                if (!q.completed && !q.failed) {
                    completeQuest(q.id);
                    ++done;
                }
            }
            emit(std::format("调试: 已直接完成 {} 个任务", done));
        } else {
            bool found = false;
            for (const auto& q : quests_) {
                if (q.id == target || ToLowerAscii(q.id) == ToLowerAscii(target) || q.title == target) {
                    completeQuest(q.id);
                    emit("调试: 已直接完成任务 " + q.title);
                    found = true;
                    break;
                }
            }
            if (!found) emit("调试: 未找到任务 \"" + target + "\"");
        }
        return true;
    }

    if (verb == "tp") {
        EntityHandle hero = resolveHero();
        if (!hero.valid()) { emit("调试: 未找到玩家主英雄"); return true; }
        float tx = 0.0f, ty = 0.0f;
        if (tokens.size() >= 3 && TryParseFloat(tokens[1], tx) && TryParseFloat(tokens[2], ty)) {
            const Vec2 dst = clampToPlayable({tx, ty});
            setUnitPosition(hero, dst);
            emit(std::format("调试: 英雄已传送至 ({:.1f}, {:.1f})", dst.x, dst.y));
        } else {
            emit("用法: -tp <x> <y>");
        }
        return true;
    }

    return false;
}

} // namespace wce
