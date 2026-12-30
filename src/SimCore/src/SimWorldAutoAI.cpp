#include "SimCore/SimWorld.hpp"
#include "SimCore/ItemAffixes.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <string>
#include <vector>

namespace wce {

namespace {

constexpr int32_t kAutoAiThinkIntervalTicks = 15;      // 0.5s at 30Hz
constexpr int32_t kAutoAiCalmTicksToDungeon = 150;     // 5s without hostile targets -> next dungeon run
constexpr int32_t kAutoAiLootChaseMaxCalmTicks = 900;  // 30s cap on chasing distant ground loot
constexpr float kAutoAiLootSearchRadius = 40.0f;

// Class-aware deterministic power heuristic used to evaluate wearable equipment upgrades
// across both single-hero auto-equip and multi-hero party gear distribution.
float AutoItemScoreForClass(const BakedItemProto& p, HeroClass hc) noexcept {
    float s = static_cast<float>(p.itemLevel) * 1.15f + static_cast<float>(static_cast<int>(p.rarity)) * 12.0f;
    const float wDps = p.weaponBaseDps();
    switch (hc) {
        case HeroClass::Warrior:
            s += wDps * 1.10f;
            s += p.bonusStr * 2.2f + p.bonusSta * 1.6f + p.bonusAgi * 0.7f + (p.bonusInt + p.bonusSpi) * 0.05f;
            s += p.bonusHp * 0.06f;
            s += (p.bonusDamage + p.bonusAttackPower) * 0.55f + p.bonusSpellDamage * 0.05f;
            s += p.bonusArmor * 0.9f + p.blockChance * 140.0f + p.blockValue * 0.6f;
            s += (p.bonusCrit + p.bonusDodge + p.bonusHit) * 140.0f + p.bonusAspdPct * 90.0f;
            break;
        case HeroClass::Paladin:
            s += wDps * 0.95f;
            s += p.bonusStr * 1.9f + p.bonusSta * 1.6f + p.bonusInt * 0.9f + p.bonusSpi * 0.7f + p.bonusAgi * 0.5f;
            s += p.bonusHp * 0.06f + p.bonusMana * 0.03f;
            s += (p.bonusDamage + p.bonusAttackPower) * 0.45f + p.bonusSpellDamage * 0.45f;
            s += p.bonusArmor * 0.9f + p.blockChance * 140.0f + p.blockValue * 0.6f;
            s += (p.bonusCrit + p.bonusDodge + p.bonusHit + p.bonusSpellHit) * 120.0f + p.bonusAspdPct * 80.0f;
            break;
        case HeroClass::Rogue:
            s += wDps * 1.15f;
            s += p.bonusAgi * 2.3f + p.bonusStr * 0.8f + p.bonusSta * 1.1f + (p.bonusInt + p.bonusSpi) * 0.05f;
            s += p.bonusHp * 0.05f;
            s += (p.bonusDamage + p.bonusAttackPower) * 0.60f + p.bonusSpellDamage * 0.05f;
            s += p.bonusArmor * 0.3f;
            s += (p.bonusCrit + p.bonusDodge + p.bonusHit) * 150.0f + p.bonusAspdPct * 120.0f;
            break;
        case HeroClass::Hunter:
            s += wDps * 1.15f + (p.weaponRangeBonus >= 4.0f ? 35.0f : 0.0f);
            s += p.bonusAgi * 2.3f + p.bonusSta * 1.1f + p.bonusStr * 0.4f + (p.bonusInt + p.bonusSpi) * 0.05f;
            s += p.bonusHp * 0.05f;
            s += (p.bonusDamage + p.bonusAttackPower) * 0.60f + p.bonusSpellDamage * 0.05f;
            s += p.bonusArmor * 0.35f;
            s += (p.bonusCrit + p.bonusHit) * 150.0f + p.bonusAspdPct * 110.0f;
            break;
        case HeroClass::Mage:
        case HeroClass::Warlock:
            s += wDps * 0.08f;
            s += p.bonusInt * 2.3f + p.bonusSpi * 1.0f + p.bonusSta * 1.0f + (p.bonusStr + p.bonusAgi) * 0.05f;
            s += p.bonusHp * 0.05f + p.bonusMana * 0.06f;
            s += p.bonusSpellDamage * 0.90f + (p.bonusDamage + p.bonusAttackPower) * 0.05f;
            s += p.bonusArmor * 0.25f;
            s += (p.bonusCrit + p.bonusSpellHit) * 150.0f;
            break;
        case HeroClass::Priest:
        case HeroClass::Druid:
            s += wDps * 0.10f;
            s += p.bonusInt * 2.0f + p.bonusSpi * 1.9f + p.bonusSta * 1.1f + (p.bonusStr + p.bonusAgi) * 0.05f;
            s += p.bonusHp * 0.05f + p.bonusMana * 0.06f;
            s += p.bonusSpellDamage * 0.90f + (p.bonusDamage + p.bonusAttackPower) * 0.05f;
            s += p.bonusArmor * 0.30f;
            s += (p.bonusCrit + p.bonusSpellHit) * 135.0f;
            break;
        case HeroClass::Shaman:
            s += wDps * 0.35f;
            s += p.bonusInt * 1.9f + p.bonusSpi * 1.6f + p.bonusSta * 1.1f + p.bonusStr * 0.4f + p.bonusAgi * 0.3f;
            s += p.bonusHp * 0.05f + p.bonusMana * 0.06f;
            s += p.bonusSpellDamage * 0.85f + (p.bonusDamage + p.bonusAttackPower) * 0.25f;
            s += p.bonusArmor * 0.50f + p.blockChance * 100.0f + p.blockValue * 0.5f;
            s += (p.bonusCrit + p.bonusSpellHit) * 130.0f;
            break;
        default:
            s += wDps * 0.6f;
            s += p.bonusStr + p.bonusAgi + p.bonusInt + p.bonusSta + p.bonusSpi;
            s += (p.bonusHp + p.bonusMana) * 0.05f;
            s += (p.bonusDamage + p.bonusAttackPower + p.bonusSpellDamage) * 0.3f;
            s += p.bonusArmor * 0.3f;
            s += (p.bonusCrit + p.bonusDodge + p.bonusHit + p.bonusSpellHit) * 100.0f;
            break;
    }
    return s;
}

// Class-aware deterministic heuristic for choosing the best Enchant for a hero.
float AutoEnchantScoreForClass(const BakedEnchantProto& en, HeroClass hc, bool isTank) noexcept {
    float s = 0.0f;
    const bool hasArcaneProc = !en.procSelfBuffStr.empty() &&
                               en.procSelfBuffStr.find("arcane") != std::string::npos;
    switch (hc) {
        case HeroClass::Warrior:
            s += en.bonusStr * 2.2f + en.bonusSta * 1.6f + en.bonusAgi * 0.7f;
            s += (en.bonusDamage + en.bonusAttackPower) * 0.65f;
            s += en.bonusArmor * (isTank ? 2.4f : 0.9f) + en.bonusHp * (isTank ? 0.14f : 0.06f);
            s += en.bonusMagicResist * (isTank ? 180.0f : 70.0f);
            s += (en.bonusCrit + en.bonusHit + en.bonusDodge) * 140.0f + en.bonusCritDamage * 120.0f;
            s += (en.bonusAspdPct + en.bonusMeleeHaste + en.bonusHaste) * 120.0f;
            s += static_cast<float>(en.bonusWeaponSkill) * 6.0f + en.onHitLifesteal * 1.8f;
            if (!en.onHitBuffStr.empty()) s += 14.0f;
            if (!en.procSelfBuffStr.empty() && !hasArcaneProc) s += 30.0f;
            break;
        case HeroClass::Paladin:
            s += en.bonusStr * 1.9f + en.bonusSta * 1.6f + en.bonusSpi * 0.7f + en.bonusAgi * 0.5f;
            s += (en.bonusDamage + en.bonusAttackPower) * 0.50f + en.bonusSpellDamage * 0.45f;
            s += en.bonusArmor * (isTank ? 2.4f : 0.95f) + en.bonusHp * (isTank ? 0.14f : 0.06f);
            s += en.bonusMagicResist * (isTank ? 180.0f : 80.0f);
            s += (en.bonusCrit + en.bonusHit + en.bonusSpellHit + en.bonusDodge) * 120.0f + en.bonusCritDamage * 100.0f;
            s += (en.bonusAspdPct + en.bonusMeleeHaste + en.bonusSpellHaste + en.bonusHaste) * 105.0f;
            s += static_cast<float>(en.bonusWeaponSkill) * 5.0f + en.onHitLifesteal * 1.6f;
            if (!en.onHitBuffStr.empty()) s += 12.0f;
            if (!en.procSelfBuffStr.empty()) s += 28.0f;
            break;
        case HeroClass::Rogue:
            s += en.bonusAgi * 2.4f + en.bonusStr * 0.8f + en.bonusSta * 0.9f;
            s += (en.bonusDamage + en.bonusAttackPower) * 0.70f;
            s += (en.bonusCrit + en.bonusDodge + en.bonusHit) * 155.0f + en.bonusCritDamage * 140.0f;
            s += (en.bonusAspdPct + en.bonusMeleeHaste + en.bonusHaste) * 135.0f;
            s += static_cast<float>(en.bonusWeaponSkill) * 6.0f + en.onHitLifesteal * 1.4f;
            s += en.bonusArmor * 0.3f + en.bonusHp * 0.04f;
            if (!en.onHitBuffStr.empty()) s += 16.0f;
            if (!en.procSelfBuffStr.empty() && !hasArcaneProc) s += 30.0f;
            break;
        case HeroClass::Hunter:
            s += en.bonusAgi * 2.4f + en.bonusSta * 0.9f + en.bonusStr * 0.4f;
            s += (en.bonusDamage + en.bonusAttackPower) * 0.70f;
            s += (en.bonusCrit + en.bonusHit) * 155.0f + en.bonusCritDamage * 140.0f;
            s += (en.bonusAspdPct + en.bonusRangedHaste + en.bonusHaste) * 135.0f;
            s += static_cast<float>(en.bonusWeaponSkill) * 6.0f + en.onHitLifesteal * 1.0f;
            s += en.bonusArmor * 0.3f + en.bonusHp * 0.04f;
            if (!en.onHitBuffStr.empty()) s += 14.0f;
            if (!en.procSelfBuffStr.empty() && !hasArcaneProc) s += 26.0f;
            break;
        case HeroClass::Mage:
        case HeroClass::Warlock:
            s += en.bonusSpellDamage * 1.15f + en.bonusSpi * 0.9f + en.bonusSta * 0.9f;
            s += (en.bonusCrit + en.bonusSpellHit) * 155.0f + en.bonusCritDamage * 140.0f;
            s += (en.bonusSpellHaste + en.bonusHaste) * 170.0f;
            s += en.bonusArmor * 0.45f + en.bonusHp * 0.06f + en.bonusMagicResist * 110.0f;
            if (hasArcaneProc) s += 36.0f;
            else if (!en.procSelfBuffStr.empty()) s += 8.0f;
            if (!en.onHitBuffStr.empty()) s += 4.0f;
            break;
        case HeroClass::Priest:
        case HeroClass::Druid:
        case HeroClass::Shaman:
            s += en.bonusSpellDamage * 1.05f + en.bonusSpi * 1.5f + en.bonusSta * 1.0f;
            s += (en.bonusCrit + en.bonusSpellHit) * 140.0f + en.bonusCritDamage * 115.0f;
            s += (en.bonusSpellHaste + en.bonusHaste) * 160.0f;
            s += en.bonusArmor * 0.55f + en.bonusHp * 0.07f + en.bonusMagicResist * 115.0f;
            if (hasArcaneProc) s += 32.0f;
            else if (!en.procSelfBuffStr.empty()) s += 10.0f;
            break;
        default:
            s += en.bonusStr + en.bonusAgi + en.bonusSta + en.bonusSpi;
            s += (en.bonusDamage + en.bonusAttackPower + en.bonusSpellDamage) * 0.5f;
            s += en.bonusArmor * 0.6f + en.bonusHp * 0.06f + en.bonusMagicResist * 80.0f;
            s += (en.bonusCrit + en.bonusHit + en.bonusSpellHit + en.bonusDodge) * 100.0f;
            s += (en.bonusAspdPct + en.bonusHaste + en.bonusMeleeHaste + en.bonusRangedHaste + en.bonusSpellHaste) * 90.0f;
            s += en.onHitLifesteal * 1.2f;
            break;
    }
    return s;
}

// Class-aware deterministic heuristic for choosing the best Gem/Rune for a hero.
float AutoRuneScoreForClass(const BakedRuneProto& rn, HeroClass hc, bool isTank) noexcept {
    if (!rn.classRestriction.empty() && hc != HeroClass::None && rn.classRestriction != HeroClassKey(hc)) {
        return -1e9f;
    }
    float s = static_cast<float>(std::max(0, rn.tier)) * 6.0f;
    switch (hc) {
        case HeroClass::Warrior:
            s += rn.bonusStr * 2.4f + rn.bonusSta * (isTank ? 3.0f : 1.6f) + rn.bonusAgi * 0.8f;
            s += rn.bonusInt * 0.08f + rn.bonusMp5 * 0.08f;
            s += (rn.bonusDamage + rn.bonusAttackPower) * 0.85f;
            s += rn.bonusArmor * (isTank ? 1.4f : 0.45f) + rn.bonusHp * (isTank ? 0.25f : 0.08f);
            s += rn.bonusMagicResist * (isTank ? 160.0f : 60.0f);
            s += (rn.bonusCrit + rn.bonusHit + rn.bonusDodge) * 160.0f + rn.bonusCritDamage * 130.0f;
            s += (rn.bonusAspdPct + rn.bonusMeleeHaste + rn.bonusHaste) * 130.0f;
            s += static_cast<float>(rn.bonusWeaponSkill) * 6.0f + rn.onHitLifesteal * 1.4f;
            if (!rn.procSelfBuffStr.empty()) s += 16.0f;
            break;
        case HeroClass::Paladin:
            s += rn.bonusStr * 2.0f + rn.bonusSta * (isTank ? 3.0f : 1.7f) + rn.bonusSpi * 0.8f + rn.bonusAgi * 0.5f;
            s += rn.bonusInt * 0.9f + rn.bonusMp5 * 0.5f;
            s += (rn.bonusDamage + rn.bonusAttackPower) * 0.65f + rn.bonusSpellDamage * 0.55f;
            s += rn.bonusArmor * (isTank ? 1.4f : 0.50f) + rn.bonusHp * (isTank ? 0.25f : 0.09f);
            s += (rn.bonusCrit + rn.bonusHit + rn.bonusSpellHit + rn.bonusDodge) * 135.0f;
            s += (rn.bonusAspdPct + rn.bonusMeleeHaste + rn.bonusSpellHaste + rn.bonusHaste) * 120.0f;
            s += static_cast<float>(rn.bonusWeaponSkill) * 5.0f + rn.onHitLifesteal * 1.3f;
            if (!rn.procSelfBuffStr.empty()) s += 14.0f;
            break;
        case HeroClass::Rogue:
            s += rn.bonusAgi * 2.6f + rn.bonusStr * 0.9f + rn.bonusSta * 1.0f + (rn.bonusInt + rn.bonusMp5) * 0.05f;
            s += (rn.bonusDamage + rn.bonusAttackPower) * 0.85f;
            s += (rn.bonusCrit + rn.bonusDodge + rn.bonusHit) * 170.0f + rn.bonusCritDamage * 140.0f;
            s += (rn.bonusAspdPct + rn.bonusMeleeHaste + rn.bonusHaste) * 155.0f;
            s += static_cast<float>(rn.bonusWeaponSkill) * 6.0f + rn.onHitLifesteal * 1.2f;
            s += rn.bonusArmor * 0.2f + rn.bonusHp * 0.05f;
            if (!rn.procSelfBuffStr.empty()) s += 15.0f;
            break;
        case HeroClass::Hunter:
            s += rn.bonusAgi * 2.6f + rn.bonusSta * 1.0f + rn.bonusStr * 0.4f + (rn.bonusInt + rn.bonusMp5) * 0.05f;
            s += (rn.bonusDamage + rn.bonusAttackPower) * 0.85f;
            s += (rn.bonusCrit + rn.bonusHit) * 170.0f + rn.bonusCritDamage * 140.0f;
            s += (rn.bonusAspdPct + rn.bonusRangedHaste + rn.bonusHaste) * 155.0f;
            s += static_cast<float>(rn.bonusWeaponSkill) * 6.0f + rn.onHitLifesteal * 1.0f;
            s += rn.bonusArmor * 0.2f + rn.bonusHp * 0.05f;
            if (!rn.procSelfBuffStr.empty()) s += 12.0f;
            break;
        case HeroClass::Mage:
        case HeroClass::Warlock:
            s += rn.bonusSpellDamage * 1.2f + rn.bonusSpi * 1.4f + rn.bonusSta * 1.0f;
            s += rn.bonusInt * 1.5f + rn.bonusMp5 * 0.8f;
            s += (rn.bonusSpellHaste + rn.bonusHaste) * 240.0f;
            s += (rn.bonusCrit + rn.bonusSpellHit) * 170.0f + rn.bonusCritDamage * 140.0f;
            s += rn.bonusHp * 0.12f + rn.bonusArmor * 0.25f + rn.bonusMagicResist * 100.0f + rn.onHitLifesteal * 0.6f;
            break;
        case HeroClass::Priest:
        case HeroClass::Druid:
        case HeroClass::Shaman:
            s += rn.bonusSpellDamage * 1.1f + rn.bonusSpi * 2.2f + rn.bonusSta * 1.2f;
            s += rn.bonusInt * 1.2f + rn.bonusMp5 * 2.0f;
            s += (rn.bonusSpellHaste + rn.bonusHaste) * 230.0f;
            s += (rn.bonusCrit + rn.bonusSpellHit) * 150.0f + rn.bonusCritDamage * 120.0f;
            s += rn.bonusHp * 0.14f + rn.bonusArmor * 0.30f + rn.bonusMagicResist * 105.0f + rn.onHitLifesteal * 0.6f;
            break;
        default:
            s += rn.bonusStr + rn.bonusAgi + rn.bonusSta + rn.bonusSpi + rn.bonusInt + rn.bonusMp5;
            s += (rn.bonusDamage + rn.bonusAttackPower + rn.bonusSpellDamage) * 0.7f;
            s += rn.bonusArmor * 0.4f + rn.bonusHp * 0.10f;
            s += (rn.bonusCrit + rn.bonusHit + rn.bonusSpellHit + rn.bonusDodge) * 130.0f;
            s += (rn.bonusAspdPct + rn.bonusHaste + rn.bonusMeleeHaste + rn.bonusRangedHaste + rn.bonusSpellHaste) * 140.0f;
            s += rn.onHitLifesteal * 1.1f;
            break;
    }
    return s;
}

// Class-aware deterministic heuristic for choosing the best glyph for a hero.
float AutoGlyphScoreForClass(const BakedGlyphProto& g, HeroClass hc) noexcept {
    float s = 0.0f;
    s += g.abilityDmgPct * 600.0f + g.abilityCrit * 450.0f;
    s += g.abilityRadiusPct * 260.0f + g.abilityRangePct * 150.0f;
    // Positive values mean cooldown/mana/cast-time reduction (cdMult = 1 - pct), so reward them.
    s += g.abilityCdPct * 360.0f;
    s += g.abilityManaPct * 240.0f;
    s += g.abilityCastTimePct * 300.0f;
    s += g.bonusHp * 0.06f + g.bonusDamagePct * 520.0f + g.bonusCrit * 420.0f;
    if (!g.unlockAbilityId.empty()) s += 45.0f;
    switch (hc) {
        case HeroClass::Warrior:
            s += g.bonusStr * 2.2f + g.bonusSta * 1.6f + g.bonusAgi * 0.7f + (g.bonusInt + g.bonusSpi) * 0.05f;
            break;
        case HeroClass::Paladin:
            s += g.bonusStr * 1.9f + g.bonusSta * 1.6f + g.bonusInt * 0.9f + g.bonusSpi * 0.7f + g.bonusAgi * 0.5f;
            break;
        case HeroClass::Rogue:
        case HeroClass::Hunter:
            s += g.bonusAgi * 2.3f + g.bonusStr * 0.8f + g.bonusSta * 1.1f + (g.bonusInt + g.bonusSpi) * 0.05f;
            break;
        case HeroClass::Mage:
        case HeroClass::Warlock:
            s += g.bonusInt * 2.3f + g.bonusSpi * 1.2f + g.bonusSta * 1.0f + (g.bonusStr + g.bonusAgi) * 0.05f;
            break;
        case HeroClass::Priest:
        case HeroClass::Druid:
            s += g.bonusInt * 2.0f + g.bonusSpi * 2.0f + g.bonusSta * 1.1f + (g.bonusStr + g.bonusAgi) * 0.05f;
            break;
        case HeroClass::Shaman:
            s += g.bonusInt * 1.8f + g.bonusSpi * 1.5f + g.bonusSta * 1.1f + g.bonusStr * 0.5f + g.bonusAgi * 0.4f;
            break;
        default:
            s += g.bonusStr + g.bonusAgi + g.bonusInt + g.bonusSta + g.bonusSpi;
            break;
    }
    return s;
}

// Strict class & role suitability filter so party gear distribution never hands bows to warriors,
// staves to rogues, shields to mages, or caster rings to physical DPS.
bool MeetsItemHeroLevel(const BakedItemProto& ip, int32_t heroLevel) noexcept {
    const int32_t req = ip.effectiveReqHeroLevel();
    return req <= 1 || heroLevel >= req;
}

bool IsItemSuitableForClass(const BakedItemProto& p, HeroClass hc) noexcept {
    if (p.equipSlot == EquipSlot::None) return false;
    if (p.armorClass != ArmorClass::None && !CanClassWearArmor(hc, p.armorClass)) return false;
    if (p.weaponType != WeaponType::None && !CanClassUseWeaponType(hc, p.weaponType)) return false;
    if (!p.classRestriction.empty() && hc != HeroClass::None &&
        p.classRestriction != HeroClassKey(hc)) return false;
    if (hc == HeroClass::None) return true;

    const bool isPureCaster = (hc == HeroClass::Mage || hc == HeroClass::Warlock ||
                               hc == HeroClass::Priest || hc == HeroClass::Druid);
    const bool isPurePhysical = (hc == HeroClass::Warrior || hc == HeroClass::Rogue || hc == HeroClass::Hunter);

    // Bows / long-range weapons belong to Hunters.
    if (p.weaponRangeBonus >= 4.0f && hc != HeroClass::Hunter) return false;
    // Shields belong to shield-bearing classes (Warrior, Paladin, Shaman).
    if (p.handedness == WeaponHandedness::OffHandShield &&
        hc != HeroClass::Warrior && hc != HeroClass::Paladin && hc != HeroClass::Shaman) {
        return false;
    }
    // Two-handed caster staves belong to pure spellcasters/healers (not melee/plate/physical classes).
    if (p.handedness == WeaponHandedness::TwoHand && p.bonusSpellDamage > 0.5f &&
        p.bonusAttackPower <= 0.01f && p.bonusStr <= 0.01f && !isPureCaster) {
        return false;
    }
    // Two-handed melee weapons are not for Rogues, Hunters, or pure casters.
    if (p.handedness == WeaponHandedness::TwoHand && p.weaponRangeBonus < 4.0f &&
        p.bonusSpellDamage <= 0.01f && p.bonusInt <= 0.01f &&
        (isPureCaster || hc == HeroClass::Rogue || hc == HeroClass::Hunter)) {
        return false;
    }
    // Unarmored jewelry / weapons / off-hands: match physical vs caster stat profile.
    if (p.armorClass == ArmorClass::None) {
        const bool casterProfile = (p.bonusSpellDamage > 0.5f || p.bonusInt > 1.0f || p.bonusSpi > 1.0f);
        const bool physProfile = (p.bonusAttackPower > 0.5f || p.bonusStr > 1.0f || p.bonusAgi > 1.0f ||
                                  p.blockChance > 0.01f || p.weaponBaseDps() > 5.0f);
        if (casterProfile && !physProfile && isPurePhysical) return false;
        if (physProfile && !casterProfile && isPureCaster) return false;
    }
    return true;
}

float EvaluateEquipUpgradeGain(const BakedObjectDB& db,
                               const EquipmentComp& eq,
                               HeroClass hc,
                               const BakedItemProto& ip,
                               bool& outReplaceSecondRing,
                               const std::vector<RolledAffix>* candAffixes = nullptr) noexcept {
    outReplaceSecondRing = false;
    auto slotHas = [&](EquipSlot slot) -> bool {
        const std::size_t idx = static_cast<std::size_t>(slot);
        return idx < EquipmentComp::kSlotCount && eq.slots[idx].has_value();
    };
    auto slotScore = [&](EquipSlot slot) -> float {
        const std::size_t idx = static_cast<std::size_t>(slot);
        if (idx >= EquipmentComp::kSlotCount || !eq.slots[idx].has_value()) return 0.0f;
        const auto* p = db.getItemById(ProtoId(eq.slots[idx]->item.itemId));
        return p ? AutoItemScoreForClass(*p, hc) + ScoreItemAffixesForAi(eq.slots[idx]->item.affixes) : 0.0f;
    };

    const float score = AutoItemScoreForClass(ip, hc) + (candAffixes ? ScoreItemAffixesForAi(*candAffixes) : 0.0f);
    float current = 0.0f;
    bool fillsEmptySlot = false;
    if (ip.equipSlot == EquipSlot::Ring1 || ip.equipSlot == EquipSlot::Ring2) {
        if (!slotHas(EquipSlot::Ring1) || !slotHas(EquipSlot::Ring2)) {
            current = 0.0f; // a free ring slot is always worth filling
            fillsEmptySlot = true;
        } else {
            const float r1 = slotScore(EquipSlot::Ring1);
            const float r2 = slotScore(EquipSlot::Ring2);
            current = std::min(r1, r2);
            outReplaceSecondRing = (r2 < r1);
        }
    } else if (ip.handedness == WeaponHandedness::TwoHand) {
        current = slotScore(EquipSlot::MainHand) + slotScore(EquipSlot::OffHand);
        fillsEmptySlot = (!slotHas(EquipSlot::MainHand) && !slotHas(EquipSlot::OffHand));
    } else if (ip.equipSlot == EquipSlot::MainHand && ip.handedness == WeaponHandedness::OneHand) {
        if (!slotHas(EquipSlot::MainHand)) {
            current = 0.0f;
            fillsEmptySlot = true;
        } else if (!slotHas(EquipSlot::OffHand) && !eq.offHandLockedByTwoHand &&
                   (hc == HeroClass::Rogue || hc == HeroClass::Warrior || hc == HeroClass::Hunter || hc == HeroClass::Shaman)) {
            current = 0.0f;
            fillsEmptySlot = true;
        } else {
            current = slotScore(EquipSlot::MainHand);
        }
    } else if (ip.equipSlot == EquipSlot::OffHand) {
        current = eq.offHandLockedByTwoHand ? slotScore(EquipSlot::MainHand) : slotScore(EquipSlot::OffHand);
        fillsEmptySlot = (!slotHas(EquipSlot::OffHand) && !eq.offHandLockedByTwoHand);
    } else {
        current = slotScore(ip.equipSlot);
        fillsEmptySlot = !slotHas(ip.equipSlot);
    }
    const float delta = score - current;
    if (fillsEmptySlot) {
        return 1000.0f + std::max(score, 1.0f);
    }
    return delta;
}

std::string_view PreferredPrimaryTalentBranch(HeroClass hc, bool preferTank = false) noexcept {
    if (preferTank && hc == HeroClass::Warrior) return "防护";
    switch (hc) {
        case HeroClass::Warrior: return "武器";
        case HeroClass::Paladin: return "惩戒";
        case HeroClass::Hunter:  return "射击";
        case HeroClass::Rogue:   return "刺杀";
        case HeroClass::Priest:  return "神圣";
        case HeroClass::Shaman:  return "元素";
        case HeroClass::Mage:    return "冰霜";
        case HeroClass::Warlock: return "毁灭";
        case HeroClass::Druid:   return "平衡";
        default:                 return "";
    }
}

float ScoreTalentForHero(const BakedTalentProto& tp, HeroClass hc, bool preferTank = false) noexcept {
    if (!tp.classRestriction.empty() && hc != HeroClass::None &&
        tp.classRestriction != HeroClassKey(hc)) {
        return -1e9f;
    }

    const bool isPureCaster = (hc == HeroClass::Mage || hc == HeroClass::Warlock ||
                               hc == HeroClass::Priest || hc == HeroClass::Druid);
    const bool isPurePhysical = (hc == HeroClass::Warrior || hc == HeroClass::Rogue || hc == HeroClass::Hunter);

    // Filter out mismatched generic talents (e.g., Warriors never pick Arcana/Spell/Mana talents).
    if (tp.classRestriction.empty() && hc != HeroClass::None) {
        const bool hasSpellStat = (tp.spellPwrPerRank > 0.01f || tp.spellDamagePerRank > 0.01f ||
                                   tp.intPerRank > 0.01f || tp.spellHitPerRank > 0.001f ||
                                   tp.spellHastePerRank > 0.001f || tp.mp5PerRank > 0.01f ||
                                   tp.healPctPerRank > 0.001f);
        const bool hasPhysStat = (tp.strPerRank > 0.01f || tp.agiPerRank > 0.01f ||
                                  tp.attackPowerPerRank > 0.01f || tp.meleeHastePerRank > 0.001f ||
                                  tp.rangedHastePerRank > 0.001f || tp.parryPerRank > 0.001f ||
                                  tp.blockChancePerRank > 0.001f || tp.blockValuePerRank > 0.01f ||
                                  tp.weaponSkillPerRank > 0);
        if (isPurePhysical) {
            if ((hasSpellStat && !hasPhysStat) ||
                tp.branch == "奥术" ||
                tp.idStr.find("arcana") != std::string::npos ||
                tp.idStr.find("arcane") != std::string::npos ||
                tp.idStr.find("frost") != std::string::npos ||
                tp.idStr.find("pyroblast") != std::string::npos ||
                tp.idStr.find("mana") != std::string::npos) {
                return -1e9f;
            }
        } else if (isPureCaster) {
            if ((hasPhysStat && !hasSpellStat) ||
                tp.idStr.find("blade") != std::string::npos ||
                tp.idStr.find("warlord") != std::string::npos ||
                tp.idStr.find("mortal_strike") != std::string::npos ||
                tp.idStr.find("fan_of_knives") != std::string::npos) {
                return -1e9f;
            }
        }
    }

    // Strongly prefer class-specific specialization trees over generic talents.
    float score = !tp.classRestriction.empty() ? 500.0f : 0.0f;
    if (!tp.classRestriction.empty() && tp.branch == PreferredPrimaryTalentBranch(hc, preferTank)) {
        score += 120.0f;
    }
    score += static_cast<float>(tp.tier) * 14.0f;
    if (!tp.unlockAbilityStr.empty()) score += 85.0f;
    if (!tp.enhanceAbilityStr.empty()) score += 22.0f;
    score += tp.dmgPctPerRank * 200.0f + tp.hastePerRank * 180.0f + tp.critPerRank * 160.0f;

    switch (hc) {
        case HeroClass::Warrior:
            score += tp.strPerRank * 3.0f + tp.staPerRank * 2.2f + tp.armorPerRank * 1.2f +
                     tp.attackPowerPerRank * 0.9f + tp.hitPerRank * 180.0f + tp.meleeHastePerRank * 180.0f +
                     (tp.parryPerRank + tp.blockChancePerRank) * 150.0f + tp.hpPerRank * 0.08f;
            if (preferTank) {
                score += tp.threatPctPerRank * 900.0f + tp.armorPerRank * 6.0f + tp.staPerRank * 3.0f +
                         (tp.parryPerRank + tp.blockChancePerRank) * 220.0f + tp.hpPerRank * 0.25f -
                         (tp.branch == "武器" || tp.branch == "狂怒" ? 35.0f : 0.0f);
            }
            break;
        case HeroClass::Paladin:
            score += tp.strPerRank * 2.4f + tp.staPerRank * 2.0f + tp.intPerRank * 1.4f +
                     tp.attackPowerPerRank * 0.7f + tp.spellDamagePerRank * 0.7f + tp.healPctPerRank * 140.0f;
            break;
        case HeroClass::Rogue:
            score += tp.agiPerRank * 3.2f + tp.strPerRank * 1.0f + tp.attackPowerPerRank * 0.9f +
                     tp.hitPerRank * 190.0f + tp.meleeHastePerRank * 190.0f + tp.dodgePerRank * 120.0f;
            break;
        case HeroClass::Hunter:
            score += tp.agiPerRank * 3.2f + tp.attackPowerPerRank * 0.9f +
                     tp.hitPerRank * 190.0f + tp.rangedHastePerRank * 200.0f;
            break;
        case HeroClass::Mage:
        case HeroClass::Warlock:
            score += tp.intPerRank * 3.0f + tp.spiPerRank * 1.2f +
                     (tp.spellPwrPerRank + tp.spellDamagePerRank) * 1.2f +
                     tp.spellHitPerRank * 190.0f + tp.spellHastePerRank * 200.0f;
            break;
        case HeroClass::Priest:
        case HeroClass::Druid:
            score += tp.intPerRank * 2.6f + tp.spiPerRank * 2.4f +
                     (tp.spellPwrPerRank + tp.spellDamagePerRank) * 1.1f +
                     tp.healPctPerRank * 200.0f + tp.mp5PerRank * 2.0f + tp.spellHastePerRank * 180.0f;
            break;
        case HeroClass::Shaman:
            score += tp.intPerRank * 2.4f + tp.spiPerRank * 1.8f +
                     (tp.spellPwrPerRank + tp.spellDamagePerRank) * 1.1f +
                     tp.spellHitPerRank * 170.0f + tp.spellHastePerRank * 180.0f + tp.healPctPerRank * 140.0f;
            break;
        default:
            score += tp.strPerRank + tp.agiPerRank + tp.intPerRank + tp.staPerRank + tp.spiPerRank;
            break;
    }
    return score;
}

bool IsStanceOrFormToggle(const BakedAbilityProto& ab) noexcept {
    return ab.spellEffect == "self_buff" &&
           (ab.idStr == "ability.warrior.defensive_stance" ||
            ab.idStr == "ability.warrior.berserker_stance" ||
            ab.idStr == "ability.druid.bear_form" ||
            ab.idStr == "ability.druid.cat_form" ||
            ab.idStr.starts_with("ability.hunter.aspect_") ||
            ab.idStr.starts_with("ability.paladin.seal_"));
}

bool HasActiveBuffId(const BuffListComp& bl, ProtoId buffId) noexcept {
    if (!buffId) return false;
    for (const auto& b : bl.active) {
        if (b.buffId == buffId && b.remainingTicks > 15) return true;
    }
    return false;
}

bool HasHarmfulDispellableBuff(const BuffListComp& bl, int32_t dispelMask) noexcept {
    for (const auto& b : bl.active) {
        if (!b.isHarmful) continue;
        if (dispelMask == 0 || b.dispelType == 0) return true;
        if (b.dispelType > 0 && ((dispelMask & (1 << (b.dispelType - 1))) != 0)) return true;
    }
    return false;
}

} // namespace

// ---- Multi-Hero Party Management ----

EntityHandle SimWorld::getMainHero(int32_t player) const {
    EntityHandle fallback = kInvalidEntity;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isHero || id.owner != player) continue;
        if (!id.isCompanion) return h;
        if (!fallback.valid()) fallback = h;
    }
    return fallback;
}

std::vector<EntityHandle> SimWorld::getPartyHeroes(int32_t player) const {
    std::vector<EntityHandle> mainList;
    std::vector<EntityHandle> companions;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (id.dead || !id.isHero || id.owner != player) continue;
        if (!id.isCompanion) mainList.push_back(h);
        else companions.push_back(h);
    }
    mainList.insert(mainList.end(), companions.begin(), companions.end());
    return mainList;
}

int32_t SimWorld::countCompanionHeroes(int32_t player) const {
    int32_t count = 0;
    for (EntityHandle h : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(h);
        if (e == entt::null) continue;
        const auto& id = registry_.get<UnitIdentityComp>(e);
        if (!id.dead && id.isHero && id.owner == player && id.isCompanion) ++count;
    }
    for (const auto& d : deadHeroes_) {
        if (d.owner == player && d.isCompanion) ++count;
    }
    return count;
}

bool SimWorld::isCompanionHero(EntityHandle h) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    return !id.dead && id.isHero && id.isCompanion;
}

EntityHandle SimWorld::recruitCompanionHero(int32_t owner, std::string_view classId, float x, float y,
                                            CompanionStance stance) {
    if (owner < 1 || owner >= 8) return kInvalidEntity;
    const int32_t existingCompanions = countCompanionHeroes(owner);
    if (existingCompanions >= rules_.maxPartyCompanions) {
        if (EntityHandle mainH = getMainHero(owner); mainH.valid()) {
            float mx = 0.0f, my = 0.0f;
            if (getUnitPos(mainH, mx, my)) {
                showFloatingText(std::format("小队辅助已满 (上限 {} 名)!", rules_.maxPartyCompanions), mx, my);
            }
        }
        return kInvalidEntity;
    }

    EntityHandle mainH = getMainHero(owner);
    Vec2 spawnPos{x, y};
    if (spawnPos.x <= 0.01f && spawnPos.y <= 0.01f) {
        if (auto me = resolveEntity(mainH); me != entt::null) {
            const auto& mtf = registry_.get<TransformComp>(me);
            const float angle = mtf.facing + kPi + (static_cast<float>(existingCompanions) - 1.5f) * 0.72f;
            spawnPos = mtf.pos + Vec2{std::sin(angle) * 2.4f, std::cos(angle) * 2.4f};
        } else {
            spawnPos = {terrain_.worldWidth() * 0.5f, terrain_.worldHeight() * 0.5f};
        }
    }
    spawnPos.x = std::clamp(spawnPos.x, 1.0f, terrain_.worldWidth() - 1.0f);
    spawnPos.y = std::clamp(spawnPos.y, 1.0f, terrain_.worldHeight() - 1.0f);
    spawnPos = terrain_.findNearestWalkable(spawnPos, 4, nullptr);

    EntityHandle ch = spawnHeroClass(owner, classId, spawnPos.x, spawnPos.y);
    if (!ch.valid()) return kInvalidEntity;

    if (auto ce = resolveEntity(ch); ce != entt::null) {
        auto& cid = registry_.get<UnitIdentityComp>(ce);
        cid.isCompanion = true;
        cid.companionStance = stance;

        // Match the main hero's current level so mid-run recruits can contribute immediately.
        const int32_t leaderLv = mainH.valid() ? std::clamp(getHeroLevel(mainH), 1, rules_.heroMaxLevel) : 1;
        while (getHeroLevel(ch) < leaderLv) {
            const auto& hpComp = registry_.get<HeroProgressComp>(ce);
            addHeroExpRaw(ch, std::max(1, hpComp.expToNext - hpComp.exp), rules_.heroMaxLevel);
        }
        auto& cst = registry_.get<StatsComp>(ce);
        cst.hp = static_cast<float>(cst.maxHp.value());
        if (cst.resourceType == ResourceType::Mana) {
            cst.mana = static_cast<float>(cst.maxMana.value());
        }
        if (stance == CompanionStance::Hold) {
            registry_.get<OrderComp>(ce).holdPosition = true;
        }
        showFloatingText(std::format("辅助入队: {}", HeroClassNameZh(cid.heroClass)), spawnPos.x, spawnPos.y);
    }
    return ch;
}

bool SimWorld::dismissCompanionHero(EntityHandle h) {
    if (!isCompanionHero(h)) return false;
    float x = 0.0f, y = 0.0f;
    if (getUnitPos(h, x, y)) {
        showFloatingText("辅助离队", x, y);
    }
    removeUnit(h);
    return true;
}

bool SimWorld::setCompanionStance(EntityHandle h, CompanionStance stance) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero || !id.isCompanion) return false;
    id.companionStance = stance;
    if (stance == CompanionStance::Hold) {
        orderStop(h);
        registry_.get<OrderComp>(e).holdPosition = true;
    } else {
        registry_.get<OrderComp>(e).holdPosition = false;
    }
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    const char* label = (stance == CompanionStance::Aggressive) ? "辅助姿态: 主动出击"
                      : (stance == CompanionStance::Hold)       ? "辅助姿态: 原地待命"
                                                                : "辅助姿态: 跟随协助";
    showFloatingText(label, pos.x, pos.y);
    return true;
}

bool SimWorld::setMainHero(int32_t player, EntityHandle h) {
    entt::entity targetE = resolveEntity(h);
    if (targetE == entt::null) return false;
    const auto& tid = registry_.get<UnitIdentityComp>(targetE);
    if (tid.dead || !tid.isHero || tid.owner != player) return false;

    for (EntityHandle uh : liveHandlesSnapshot()) {
        entt::entity e = resolveEntity(uh);
        if (e == entt::null) continue;
        auto& uid = registry_.get<UnitIdentityComp>(e);
        if (uid.dead || !uid.isHero || uid.owner != player) continue;
        const bool becomeMain = (uh == h);
        uid.isCompanion = !becomeMain;
        if (becomeMain) {
            registry_.get<OrderComp>(e).holdPosition = false;
        }
    }
    for (auto& dh : deadHeroes_) {
        if (dh.owner == player) dh.isCompanion = true;
    }
    const Vec2 pos = registry_.get<TransformComp>(targetE).pos;
    showFloatingText(std::format("切换主英雄: {}", HeroClassNameZh(tid.heroClass)), pos.x, pos.y);
    return true;
}

// ---- Global Hero Auto-Pilot AI ----

void SimWorld::setHeroAutoAI(int32_t player, bool enabled) {
    if (player < 0 || player >= 8) return;
    const std::size_t pi = static_cast<std::size_t>(player);
    heroAutoAI_[pi] = enabled;
    heroAutoAITimer_[pi] = 0;
    heroAutoAICalmTicks_[pi] = 0;
}

bool SimWorld::isHeroAutoAIEnabled(int32_t player) const noexcept {
    return player >= 0 && player < 8 && heroAutoAI_[static_cast<std::size_t>(player)];
}

void SimWorld::updateHeroAutoAI() {
    if (pvpMatch_.active) return; // PvP arena uses dedicated tactical PvP bot AI (never PvE hunt/sell/dungeon)
    for (int32_t player = 1; player < 8; ++player) {
        const std::size_t pi = static_cast<std::size_t>(player);
        if (!heroAutoAI_[pi]) continue;
        if (heroAutoAITimer_[pi] > 0) {
            --heroAutoAITimer_[pi];
            continue;
        }
        heroAutoAITimer_[pi] = kAutoAiThinkIntervalTicks;

        std::vector<EntityHandle> mainHeroes;
        bool anyHeroAlive = false;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (!id.dead && id.isHero && id.owner == player) {
                anyHeroAlive = true;
                if (!id.isCompanion) mainHeroes.push_back(h);
            }
        }
        if (!anyHeroAlive) {
            // 阵亡后不再用金币立即买活：等待祭坛复活倒计时（10s）结束后由 updateShopsAndRevivals 自动复活，
            // 保证野外/副本阵亡都能看到完整倒计时（v48 修复"野外英雄死亡无倒计时直接复活"）。
            continue;
        }
        for (EntityHandle h : mainHeroes) {
            // Map-script takeover (Engine.RegisterAI("hero", ...)): skips the built-in auto-pilot for this hero.
            if (runScriptAI(h, {"hero"})) continue;
            if (balanceConfig().heroAiAutoSpendPoints) autoSpendHeroPoints(h);
            if (balanceConfig().heroAiAutoEquip) {
                autoEquipHeroUpgrades(h);
                autoShareEquipmentWithCompanions(h);
            }
            if (balanceConfig().heroAiAutoGlyph) autoGlyphsForHero(h);
            if (balanceConfig().heroAiAutoGlyph || balanceConfig().heroAiAutoMount) autoConsumeUnlockItemsForHero(h);
            if (balanceConfig().heroAiAutoGem) autoSocketBagGemsForHero(h);
            if (balanceConfig().heroAiAutoUsePotions) autoUseHeroItems(h);
            autoRepairHeroEquipment(h);
            if (autoHuntForHero(h, player)) return; // dungeon entry queued for next tick
            if (balanceConfig().heroAiAutoMount) autoTryUseMountForHero(h);
            // Sell remaining unusable gear only AFTER enchanting/gemming has had priority.
            if (balanceConfig().heroAiAutoSellUnusable) {
                autoSellUnusablePartyEquipment(h);
                for (EntityHandle ph : getPartyHeroes(player)) {
                    if (ph != h && isCompanionHero(ph)) autoSellUnusablePartyEquipment(ph);
                }
            }
        }
    }
}

// ---- Permanent Companion Hero AI (active even while main hero is manually controlled) ----

void SimWorld::updateCompanionHeroAI() {
    if (pvpMatch_.active) return;
    for (int32_t player = 1; player < 8; ++player) {
        const std::size_t pi = static_cast<std::size_t>(player);
        if (companionAITimer_[pi] > 0) {
            --companionAITimer_[pi];
            continue;
        }

        std::vector<EntityHandle> companions;
        EntityHandle leader = kInvalidEntity;
        for (EntityHandle h : liveHandlesSnapshot()) {
            entt::entity e = resolveEntity(h);
            if (e == entt::null) continue;
            const auto& id = registry_.get<UnitIdentityComp>(e);
            if (id.dead || !id.isHero || id.owner != player) continue;
            if (id.isCompanion) companions.push_back(h);
            else if (!leader.valid()) leader = h;
        }
        if (companions.empty()) continue;

        companionAITimer_[pi] = kAutoAiThinkIntervalTicks;
        // Run main<->companion equipment sharing BEFORE companion auto-equip so items picked up
        // by companions that are upgrades for the main hero are handed to the main hero first.
        if (leader.valid() && balanceConfig().heroAiAutoEquip) {
            autoShareEquipmentWithCompanions(leader);
        }
        const int32_t totalComp = static_cast<int32_t>(companions.size());
        for (int32_t ci = 0; ci < totalComp; ++ci) {
            EntityHandle ch = companions[static_cast<std::size_t>(ci)];
            // Map-script takeover (Engine.RegisterAI("companion" | "hero", ...)).
            if (runScriptAI(ch, {"companion", "hero"})) continue;
            if (balanceConfig().heroAiAutoSpendPoints) autoSpendHeroPoints(ch);
            if (balanceConfig().heroAiAutoEquip) {
                autoEquipHeroUpgrades(ch);
            }
            if (balanceConfig().heroAiAutoGlyph) autoGlyphsForHero(ch);
            if (balanceConfig().heroAiAutoGlyph || balanceConfig().heroAiAutoMount) autoConsumeUnlockItemsForHero(ch);
            if (balanceConfig().heroAiAutoUsePotions) autoUseHeroItems(ch);
            if (balanceConfig().heroAiAutoGem) autoSocketBagGemsForHero(ch);
            autoRepairHeroEquipment(ch);
            if (heroInMerchantGrace(ch) || orderHeadingToFriendlyMerchant(ch, player)) continue; // 玩家发起的商店/附魔商人寻路与停留期间不被同伴AI编队覆盖
            autoStepCompanionHero(ch, player, leader, ci, totalComp);
            if (balanceConfig().heroAiAutoMount) autoTryUseMountForHero(ch);
        }
    }
}

// Spend unspent skill points on ability ranks and talent points on any learnable talent.
void SimWorld::autoSpendHeroPoints(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<HeroProgressComp>(e)) return;
    auto& prog = registry_.get<HeroProgressComp>(e);

    int32_t guard = 0;
    while (prog.skillPoints > 0 && guard++ < 64) {
        auto* book = registry_.try_get<AbilityBookComp>(e);
        if (!book) break;
        bool upgraded = false;
        for (const auto& sl : book->slots) {
            const auto* ab = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
            if (!ab || sl.level >= ab->maxLevel) continue;
            if (upgradeAbility(h, sl.abilityId)) {
                upgraded = true;
                break;
            }
        }
        if (!upgraded) break;
    }

    const auto& uid = registry_.get<UnitIdentityComp>(e);
    const bool preferTankTalents = uid.isCompanion && heroSpecRole(e) == CompanionRole::Tank;
    guard = 0;
    while (prog.talentPoints > 0 && guard++ < 64) {
        std::vector<std::pair<float, std::string>> rankedTalents;
        rankedTalents.reserve(bakedDb_.talents().size());
        for (const auto& tp : bakedDb_.talents()) {
            const float sc = ScoreTalentForHero(tp, uid.heroClass, preferTankTalents);
            if (sc > -1e8f) {
                rankedTalents.emplace_back(sc, tp.idStr);
            }
        }
        std::stable_sort(rankedTalents.begin(), rankedTalents.end(),
                         [](const auto& a, const auto& b) { return a.first > b.first; });
        bool learned = false;
        for (const auto& [sc, tid] : rankedTalents) {
            (void)sc;
            if (learnTalent(h, tid)) {
                learned = true;
                break;
            }
        }
        if (!learned) break;
    }
}

// Equip strictly better wearable items from the inventory (respects class armor / weapon / reputation restrictions,
// prioritizing filling empty slots first with the best class-matched gear).
void SimWorld::autoEquipHeroUpgrades(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto* inv = registry_.try_get<InventoryComp>(e);
    auto* eq = registry_.try_get<EquipmentComp>(e);
    if (!inv || !eq) return;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    const int32_t heroLv = std::max(1, getHeroLevel(h));

    for (int32_t pass = 0; pass < 16; ++pass) {
        int32_t bestSlot = -1;
        float bestGain = 1e-4f;
        bool bestReplacesSecondRing = false;
        for (std::size_t i = 0; i < inv->slots.size(); ++i) {
            if (!inv->slots[i].has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(inv->slots[i]->itemId));
            if (!ip || !IsItemSuitableForClass(*ip, uid.heroClass)) continue;
            if (!MeetsItemHeroLevel(*ip, heroLv)) continue;
            if (!meetsReputationRequirement(uid.owner, ip->reqFaction, ip->reqStandingMin)) continue;

            bool replaceSecondRing = false;
            const float gain = EvaluateEquipUpgradeGain(bakedDb_, *eq, uid.heroClass, *ip, replaceSecondRing, &inv->slots[i]->affixes);
            if (gain > bestGain) {
                bestGain = gain;
                bestSlot = static_cast<int32_t>(i);
                bestReplacesSecondRing = replaceSecondRing;
            }
        }
        if (bestSlot < 0) break;
        if (bestReplacesSecondRing && !unequipSlot(h, static_cast<int32_t>(EquipSlot::Ring2))) break;
        if (!equipFromInventory(h, bestSlot)) break;
    }

    // Bag housekeeping: sell junk when nearly full, then expand the bag if global auto-pilot is active.
    const int32_t used = inv->usedCount();
    const int32_t capacity = static_cast<int32_t>(inv->capacity());
    if (capacity <= 0) return;
    if (used * 10 >= capacity * 8) {
        sellJunkItems(h, static_cast<int32_t>(ItemRarity::Uncommon), true);
        sortInventory(h);
    }
    if (!uid.isCompanion && inv->bagLevel < InventoryComp::kMaxBagLevel && used * 10 >= capacity * 6) {
        const int32_t cost = inv->bagLevel * 150;
        if (uid.owner >= 0 && uid.owner < 8 && playerGold_[static_cast<std::size_t>(uid.owner)] >= cost) {
            upgradeInventory(h, true);
        }
    }
}

int32_t SimWorld::autoShareEquipmentWithCompanions(EntityHandle mainHero) {
    entt::entity me = resolveEntity(mainHero);
    if (me == entt::null || !registry_.all_of<InventoryComp>(me)) return 0;
    const auto& mid = registry_.get<UnitIdentityComp>(me);
    if (mid.dead || mid.isCompanion) return 0;

    int32_t moved = 0;
    // Pass 1: transfer bag upgrades for companions (skips items that are also upgrades for the main hero).
    for (int32_t pass = 0; pass < 32; ++pass) {
        int32_t bestSlot = -1;
        EntityHandle bestComp = kInvalidEntity;
        float bestGain = 1e-4f;
        for (int32_t i = 0; i < static_cast<int32_t>(registry_.get<InventoryComp>(me).slots.size()); ++i) {
            const auto prev = previewCompanionUpgradeForSlot(mainHero, i);
            if (!prev.companion.valid() || prev.isSourceHeroUpgrade) continue;
            if (prev.gain > bestGain) {
                bestGain = prev.gain;
                bestSlot = i;
                bestComp = prev.companion;
            }
        }
        if (bestSlot < 0 || !bestComp.valid()) break;
        if (!transferAndEquipToCompanion(mainHero, bestSlot, bestComp, false)) break;
        ++moved;
    }
    // Pass 1b: hand back upgrades for the main hero that were picked up / sitting in a companion's bag.
    // Runs BEFORE companions auto-equip their own bags, so a main-hero upgrade gets main-hero priority.
    if (auto* mainEq = registry_.try_get<EquipmentComp>(me)) {
        auto& mainInv = registry_.get<InventoryComp>(me);
        const int32_t mainLv = std::max(1, getHeroLevel(mainHero));
        for (EntityHandle ch : getPartyHeroes(mid.owner)) {
            if (ch == mainHero || !isCompanionHero(ch)) continue;
            entt::entity ce = resolveEntity(ch);
            if (ce == entt::null) continue;
            const auto& cid = registry_.get<UnitIdentityComp>(ce);
            if (cid.dead) continue;
            auto* compInv = registry_.try_get<InventoryComp>(ce);
            if (!compInv) continue;
            for (int32_t pass = 0; pass < 32; ++pass) {
                int32_t bestSlot = -1;
                float bestGain = 1e-4f;
                bool replaceSecondRing = false;
                const InventoryComp& cInvRead = *compInv;
                for (int32_t i = 0; i < static_cast<int32_t>(cInvRead.slots.size()); ++i) {
                    const auto& cs = cInvRead.slots[static_cast<std::size_t>(i)];
                    if (!cs.has_value()) continue;
                    const auto* ip = bakedDb_.getItemById(ProtoId(cs->itemId));
                    if (!ip || ip->equipSlot == EquipSlot::None) continue;
                    if (!IsItemSuitableForClass(*ip, mid.heroClass)) continue;
                    if (!MeetsItemHeroLevel(*ip, mainLv)) continue;
                    if (!meetsReputationRequirement(mid.owner, ip->reqFaction, ip->reqStandingMin)) continue;
                    bool repR2 = false;
                    const float gain = EvaluateEquipUpgradeGain(bakedDb_, *mainEq, mid.heroClass, *ip, repR2, &cs->affixes);
                    if (gain > bestGain) {
                        bestGain = gain;
                        bestSlot = i;
                        replaceSecondRing = repR2;
                    }
                }
                if (bestSlot < 0) break;
                int32_t dstSlot = -1;
                for (std::size_t s = 0; s < mainInv.slots.size(); ++s) {
                    if (!mainInv.slots[s].has_value()) { dstSlot = static_cast<int32_t>(s); break; }
                }
                if (dstSlot < 0) {
                    sellJunkItems(mainHero, static_cast<int32_t>(ItemRarity::Uncommon), true);
                    for (std::size_t s = 0; s < mainInv.slots.size(); ++s) {
                        if (!mainInv.slots[s].has_value()) { dstSlot = static_cast<int32_t>(s); break; }
                    }
                }
                if (dstSlot < 0) break; // 主英雄背包已满，装备保留在辅助背包里下次再交
                if (replaceSecondRing && !unequipSlot(mainHero, static_cast<int32_t>(EquipSlot::Ring2))) break;
                ItemInstance movedItem = *compInv->slots[static_cast<std::size_t>(bestSlot)];
                compInv->slots[static_cast<std::size_t>(bestSlot)].reset();
                mainInv.slots[static_cast<std::size_t>(dstSlot)] = movedItem;
                if (!equipFromInventory(mainHero, dstSlot)) {
                    mainInv.slots[static_cast<std::size_t>(dstSlot)].reset();
                    compInv->slots[static_cast<std::size_t>(bestSlot)] = movedItem;
                    break;
                }
                ++moved;
                if (const auto* ip = bakedDb_.getItemById(ProtoId(movedItem.itemId))) {
                    const Vec2 mpos = registry_.get<TransformComp>(me).pos;
                    showFloatingText("辅助上交: " + bakedDb_.stringTable().lookup(ip->nameKey), mpos.x, mpos.y);
                }
            }
        }
    }
    // Pass 2: auto-equip anything already sitting in each companion's own bag (e.g. looted directly into their bag).
    for (EntityHandle ch : getPartyHeroes(mid.owner)) {
        if (ch == mainHero || !isCompanionHero(ch)) continue;
        autoEquipHeroUpgrades(ch);
    }
    return moved;
}

SimWorld::CompanionUpgradePreview SimWorld::previewCompanionUpgradeForSlot(EntityHandle sourceHero, int32_t invSlot) const {
    CompanionUpgradePreview out;
    entt::entity se = resolveEntity(sourceHero);
    if (se == entt::null) return out;
    const auto* srcInv = registry_.try_get<InventoryComp>(se);
    if (!srcInv || invSlot < 0 || invSlot >= static_cast<int32_t>(srcInv->slots.size())) return out;
    const auto& srcSlot = srcInv->slots[static_cast<std::size_t>(invSlot)];
    if (!srcSlot.has_value()) return out;

    const auto* ip = bakedDb_.getItemById(ProtoId(srcSlot->itemId));
    if (!ip || ip->equipSlot == EquipSlot::None) return out;

    const auto& srcId = registry_.get<UnitIdentityComp>(se);
    if (srcId.dead || !srcId.isHero) return out;

    const int32_t srcHeroLv = std::max(1, getHeroLevel(sourceHero));
    if (const auto* srcEq = registry_.try_get<EquipmentComp>(se);
        srcEq && IsItemSuitableForClass(*ip, srcId.heroClass) && MeetsItemHeroLevel(*ip, srcHeroLv)) {
        bool dummyRing = false;
        out.isSourceHeroUpgrade = (EvaluateEquipUpgradeGain(bakedDb_, *srcEq, srcId.heroClass, *ip, dummyRing) > 1e-4f);
    }

    for (EntityHandle h : liveHandles_) {
        if (h == sourceHero) continue;
        entt::entity ce = resolveEntity(h);
        if (ce == entt::null) continue;
        const auto& cid = registry_.get<UnitIdentityComp>(ce);
        if (cid.dead || !cid.isHero || !cid.isCompanion || cid.owner != srcId.owner) continue;
        const auto* ceq = registry_.try_get<EquipmentComp>(ce);
        if (!ceq || !IsItemSuitableForClass(*ip, cid.heroClass)) continue;
        if (!MeetsItemHeroLevel(*ip, std::max(1, getHeroLevel(h)))) continue;

        bool dummyRing = false;
        const float gain = EvaluateEquipUpgradeGain(bakedDb_, *ceq, cid.heroClass, *ip, dummyRing);
        if (gain > out.gain + 1e-4f) {
            out.companion = h;
            out.companionClass = cid.heroClass;
            out.gain = gain;
        }
    }
    return out;
}

int32_t SimWorld::countDistributableCompanionUpgrades(EntityHandle sourceHero, bool skipSourceUpgrades) const {
    entt::entity se = resolveEntity(sourceHero);
    if (se == entt::null) return 0;
    const auto* srcInv = registry_.try_get<InventoryComp>(se);
    if (!srcInv) return 0;
    const auto& srcId = registry_.get<UnitIdentityComp>(se);
    if (srcId.dead || !srcId.isHero) return 0;
    const auto* srcEq = registry_.try_get<EquipmentComp>(se);

    // Collect eligible party companions once (typically 1..4) instead of scanning the entire world per bag slot.
    struct CompRef {
        HeroClass heroClass;
        int32_t level;
        const EquipmentComp* eq;
    };
    std::vector<CompRef> companions;
    companions.reserve(4);
    for (EntityHandle h : liveHandles_) {
        if (h == sourceHero) continue;
        entt::entity ce = resolveEntity(h);
        if (ce == entt::null) continue;
        const auto& cid = registry_.get<UnitIdentityComp>(ce);
        if (cid.dead || !cid.isHero || !cid.isCompanion || cid.owner != srcId.owner) continue;
        const auto* ceq = registry_.try_get<EquipmentComp>(ce);
        if (ceq) companions.push_back({cid.heroClass, std::max(1, getHeroLevel(h)), ceq});
    }
    if (companions.empty()) return 0;

    const int32_t srcHeroLv = std::max(1, getHeroLevel(sourceHero));
    int32_t count = 0;
    for (const auto& srcSlot : srcInv->slots) {
        if (!srcSlot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(srcSlot->itemId));
        if (!ip || ip->equipSlot == EquipSlot::None) continue;
        if (skipSourceUpgrades && srcEq && IsItemSuitableForClass(*ip, srcId.heroClass) &&
            MeetsItemHeroLevel(*ip, srcHeroLv)) {
            bool dummyRing = false;
            if (EvaluateEquipUpgradeGain(bakedDb_, *srcEq, srcId.heroClass, *ip, dummyRing) > 1e-4f) continue;
        }
        bool anyGain = false;
        for (const auto& c : companions) {
            if (!IsItemSuitableForClass(*ip, c.heroClass) || !MeetsItemHeroLevel(*ip, c.level)) continue;
            bool dummyRing = false;
            if (EvaluateEquipUpgradeGain(bakedDb_, *c.eq, c.heroClass, *ip, dummyRing) > 1e-4f) {
                anyGain = true;
                break;
            }
        }
        if (anyGain) ++count;
    }
    return count;
}

bool SimWorld::transferAndEquipToCompanion(EntityHandle sourceHero, int32_t invSlot,
                                           EntityHandle targetCompanion, bool allowNonUpgrade) {
    entt::entity se = resolveEntity(sourceHero);
    if (se == entt::null) return false;
    auto* srcInv = registry_.try_get<InventoryComp>(se);
    if (!srcInv || invSlot < 0 || invSlot >= static_cast<int32_t>(srcInv->slots.size())) return false;
    if (!srcInv->slots[static_cast<std::size_t>(invSlot)].has_value()) return false;

    const auto& srcId = registry_.get<UnitIdentityComp>(se);
    if (srcId.dead || !srcId.isHero) return false;

    const auto* ip = bakedDb_.getItemById(ProtoId(srcInv->slots[static_cast<std::size_t>(invSlot)]->itemId));
    if (!ip) return false;
    const bool isEquipment = (ip->equipSlot != EquipSlot::None);
    const bool isManualConsumable = (!isEquipment && ip->itemKind == "consumable" &&
                                     targetCompanion.valid() && allowNonUpgrade);
    if (!isEquipment && !isManualConsumable) return false;

    EntityHandle chosen = kInvalidEntity;
    bool replaceSecondRing = false;
    float bestGain = allowNonUpgrade ? -1e18f : 1e-4f;

    if (targetCompanion.valid()) {
        if (targetCompanion == sourceHero) return false;
        entt::entity ce = resolveEntity(targetCompanion);
        if (ce == entt::null) return false;
        const auto& cid = registry_.get<UnitIdentityComp>(ce);
        if (cid.dead || !cid.isHero || !cid.isCompanion || cid.owner != srcId.owner) return false;
        if (isEquipment) {
            if (ip->armorClass != ArmorClass::None && !CanClassWearArmor(cid.heroClass, ip->armorClass)) return false;
            if (!ip->classRestriction.empty() && cid.heroClass != HeroClass::None &&
                ip->classRestriction != HeroClassKey(cid.heroClass)) return false;
            if (!MeetsItemHeroLevel(*ip, std::max(1, getHeroLevel(targetCompanion)))) return false;
            const auto* ceq = registry_.try_get<EquipmentComp>(ce);
            if (!ceq) return false;
            const float gain = EvaluateEquipUpgradeGain(bakedDb_, *ceq, cid.heroClass, *ip, replaceSecondRing);
            if (!allowNonUpgrade && gain <= 1e-4f) return false;
            bestGain = gain;
        }
        chosen = targetCompanion;
    } else {
        for (EntityHandle h : liveHandlesSnapshot()) {
            if (h == sourceHero) continue;
            entt::entity ce = resolveEntity(h);
            if (ce == entt::null) continue;
            const auto& cid = registry_.get<UnitIdentityComp>(ce);
            if (cid.dead || !cid.isHero || !cid.isCompanion || cid.owner != srcId.owner) continue;
            const auto* ceq = registry_.try_get<EquipmentComp>(ce);
            if (!ceq || !IsItemSuitableForClass(*ip, cid.heroClass)) continue;
            if (!MeetsItemHeroLevel(*ip, std::max(1, getHeroLevel(h)))) continue;
            bool repR2 = false;
            const float gain = EvaluateEquipUpgradeGain(bakedDb_, *ceq, cid.heroClass, *ip, repR2);
            if (gain > bestGain) {
                bestGain = gain;
                chosen = h;
                replaceSecondRing = repR2;
            }
        }
    }

    if (!chosen.valid()) return false;
    entt::entity ce = resolveEntity(chosen);
    if (ce == entt::null) return false;
    auto* compInv = registry_.try_get<InventoryComp>(ce);
    if (!compInv) return false;

    auto findFreeSlot = [&](const InventoryComp& inv) -> int32_t {
        for (std::size_t i = 0; i < inv.slots.size(); ++i) {
            if (!inv.slots[i].has_value()) return static_cast<int32_t>(i);
        }
        return -1;
    };

    // Free space if companion bag is full before transferring.
    if (findFreeSlot(*compInv) < 0) {
        sellJunkItems(chosen, static_cast<int32_t>(ItemRarity::Uncommon), true);
    }
    if (isEquipment && replaceSecondRing) {
        if (!unequipSlot(chosen, static_cast<int32_t>(EquipSlot::Ring2))) return false;
    }
    int32_t dstSlot = findFreeSlot(*compInv);
    if (dstSlot < 0) {
        const Vec2 cpos = registry_.get<TransformComp>(ce).pos;
        showFloatingText("辅助背包已满!", cpos.x, cpos.y);
        return false;
    }

    // Move item instance atomically from source hero bag to companion bag, then auto-equip if equipment.
    ItemInstance moved = *srcInv->slots[static_cast<std::size_t>(invSlot)];
    if (!isEquipment) {
        applyItemModifiers(se, moved, false);
    }
    srcInv->slots[static_cast<std::size_t>(invSlot)].reset();
    compInv->slots[static_cast<std::size_t>(dstSlot)] = moved;

    if (isEquipment) {
        if (!equipFromInventory(chosen, dstSlot)) {
            // Roll back cleanly so no item is ever lost.
            compInv->slots[static_cast<std::size_t>(dstSlot)].reset();
            srcInv->slots[static_cast<std::size_t>(invSlot)] = moved;
            return false;
        }
    } else {
        applyItemModifiers(ce, moved, true);
    }

    const Vec2 cpos = registry_.get<TransformComp>(ce).pos;
    const auto& cid = registry_.get<UnitIdentityComp>(ce);
    showFloatingText(std::format("{} {}: {}", HeroClassNameZh(cid.heroClass),
                                 isEquipment ? "穿戴" : "获得",
                                 bakedDb_.stringTable().lookup(ip->nameKey)),
                     cpos.x, cpos.y);
    playSpellVfx("craft", cpos.x, cpos.y, static_cast<int32_t>(DamageSchool::Arcane), 1.8f);
    return true;
}

int32_t SimWorld::distributeUpgradesToCompanions(EntityHandle sourceHero, bool skipSourceUpgrades) {
    entt::entity se = resolveEntity(sourceHero);
    if (se == entt::null) return 0;
    const auto* srcInv = registry_.try_get<InventoryComp>(se);
    if (!srcInv) return 0;
    const auto& srcId = registry_.get<UnitIdentityComp>(se);
    if (srcId.dead || !srcId.isHero) return 0;

    int32_t transferred = 0;
    for (int32_t pass = 0; pass < 64; ++pass) {
        int32_t bestInvSlot = -1;
        EntityHandle bestComp = kInvalidEntity;
        float bestGain = 1e-4f;

        for (int32_t i = 0; i < static_cast<int32_t>(srcInv->slots.size()); ++i) {
            const auto prev = previewCompanionUpgradeForSlot(sourceHero, i);
            if (!prev.companion.valid()) continue;
            if (skipSourceUpgrades && prev.isSourceHeroUpgrade) continue;
            if (prev.gain > bestGain) {
                bestGain = prev.gain;
                bestInvSlot = i;
                bestComp = prev.companion;
            }
        }
        if (bestInvSlot < 0 || !bestComp.valid()) break;
        if (!transferAndEquipToCompanion(sourceHero, bestInvSlot, bestComp, false)) break;
        ++transferred;
    }

    const Vec2 spos = registry_.get<TransformComp>(se).pos;
    if (transferred > 0) {
        showFloatingText(std::format("已转交 {} 件装备给辅助并穿戴!", transferred), spos.x, spos.y);
        playEffect("level_up", spos.x, spos.y);
    } else {
        showFloatingText("背包暂无可转交的辅助升级装备", spos.x, spos.y);
    }
    return transferred;
}

// Auto-sell equipment in `h`'s bag that cannot be used by (or is obsolete for) both self and all living companions.
int32_t SimWorld::autoSellUnusablePartyEquipment(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp>(e)) return 0;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (uid.dead || !uid.isHero || uid.owner <= 0 || uid.owner >= 8) return 0;

    auto& inv = registry_.get<InventoryComp>(e);
    struct PartyMemberRef {
        HeroClass heroClass = HeroClass::None;
        const EquipmentComp* eq = nullptr;
    };
    std::vector<PartyMemberRef> party;
    party.reserve(5);
    for (EntityHandle ph : liveHandles_) {
        entt::entity pe = resolveEntity(ph);
        if (pe == entt::null) continue;
        const auto& pid = registry_.get<UnitIdentityComp>(pe);
        if (pid.dead || !pid.isHero || pid.owner != uid.owner) continue;
        if (const auto* peq = registry_.try_get<EquipmentComp>(pe)) {
            party.push_back({pid.heroClass, peq});
        }
    }
    if (party.empty()) return 0;

    const bool reserveForSalvage = partyNeedsEnchantOrGemWork(uid.owner);
    int32_t soldCount = 0;
    int32_t totalGold = 0;
    for (int32_t slotIdx = 0; slotIdx < static_cast<int32_t>(inv.slots.size()); ++slotIdx) {
        auto& slot = inv.slots[static_cast<std::size_t>(slotIdx)];
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->itemId));
        if (!ip || ip->equipSlot == EquipSlot::None) continue; // Keep consumables / materials / quest items

        // Keep only if at least one living party member (self or companion) is class-compatible
        // AND this item would strictly upgrade their current gear (either now or upon leveling up).
        bool usefulToAnyMember = false;
        for (const auto& pm : party) {
            if (!IsItemSuitableForClass(*ip, pm.heroClass)) continue;
            bool dummyRing = false;
            if (EvaluateEquipUpgradeGain(bakedDb_, *pm.eq, pm.heroClass, *ip, dummyRing, &slot->affixes) > 1e-4f) {
                usefulToAnyMember = true;
                break;
            }
        }
        if (usefulToAnyMember) continue;

        // Priority: reserve salvageable gear for enchanting/gemming first (sell only if bag is full).
        if (reserveForSalvage &&
            inv.usedCount() < static_cast<int32_t>(inv.capacity()) - 1 &&
            previewSalvage(h, slotIdx).ok) {
            continue;
        }

        const int32_t refundGold = std::max(10, ip->goldCost / 2) * std::max(1, slot->stackCount);
        applyItemModifiers(e, *slot, false);
        slot.reset();
        totalGold += refundGold;
        ++soldCount;
    }

    if (soldCount > 0) {
        playerGold_[static_cast<std::size_t>(uid.owner)] += totalGold;
        const Vec2 pos = registry_.get<TransformComp>(e).pos;
        showFloatingText(std::format("自动出售 {} 件不可用装备 +{} 金币", soldCount, totalGold), pos.x, pos.y);
        EventContext sellCtx;
        sellCtx.eventName = "OnItemSold";
        sellCtx.triggeringUnit = h;
        sellCtx.eventText = std::format("auto_unusable:{}", soldCount);
        deferredEvents_.push_back({"OnItemSold", "", sellCtx});
    }
    return totalGold;
}

// Out of combat: walk to a friendly shop NPC and purchase affordable, level-eligible upgrades for self & companions.
bool SimWorld::autoBuyPartyUpgrades(EntityHandle mainHero, int32_t player) {
    if (!balanceConfig().heroAiAutoBuyUpgrades) return false;
    if (player <= 0 || player >= 8) return false;
    entt::entity me = resolveEntity(mainHero);
    if (me == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(me)) return false;
    const auto& mid = registry_.get<UnitIdentityComp>(me);
    if (mid.dead || !mid.isHero || mid.isCompanion) return false;
    const auto& mst = registry_.get<StatsComp>(me);
    if (mst.isInCombat(tick_)) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(me); ch && ch->active) return false;

    const auto& mInv = registry_.get<InventoryComp>(me);
    if (mInv.usedCount() >= static_cast<int32_t>(mInv.capacity())) return false;

    const Vec2 mainPos = registry_.get<TransformComp>(me).pos;
    // Never walk off to shop while hostiles are nearby.
    for (EntityHandle uh : spatialGrid_.queryRadius(mainPos, 11.5f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(player, uid.owner)) continue;
        return false;
    }

    struct ShopRef {
        EntityHandle handle;
        Vec2 pos;
        float interactRange = 12.0f;
    };
    std::vector<ShopRef> shops;
    for (EntityHandle sh : liveHandles_) {
        entt::entity se = resolveEntity(sh);
        if (se == entt::null || !registry_.all_of<ShopComp>(se)) continue;
        const auto& sid = registry_.get<UnitIdentityComp>(se);
        if (sid.dead || alliance_.isEnemy(player, sid.owner)) continue;
        const auto& sc = registry_.get<ShopComp>(se);
        if (sc.stock.empty()) continue;
        shops.push_back({sh, registry_.get<TransformComp>(se).pos, sc.interactRange});
    }
    if (shops.empty()) return false;

    const std::size_t pi = static_cast<std::size_t>(player);
    auto findBestPurchase = [&](bool inRangeOnly, EntityHandle& outShop, Vec2& outShopPos,
                                float& outShopRange, std::string& outItemId, EntityHandle& outTarget) -> bool {
        const auto party = getPartyHeroes(player);
        if (party.empty()) return false;
        const int32_t availGold = playerGold_[pi];
        const int32_t availLumber = playerLumber_[pi];

        float bestPriority = 0.0f;
        bool found = false;

        for (const auto& sr : shops) {
            const float dist = Vec2::distance(mainPos, sr.pos);
            if (inRangeOnly && dist > sr.interactRange) continue;
            entt::entity se = resolveEntity(sr.handle);
            if (se == entt::null) continue;
            const auto& sc = registry_.get<ShopComp>(se);

            for (const auto& entry : sc.stock) {
                if (entry.stock <= 0) continue;
                const auto* ip = bakedDb_.getItemById(ProtoId(entry.itemId));
                if (!ip || ip->equipSlot == EquipSlot::None) continue;
                if (!meetsReputationRequirement(player, ip->reqFaction, ip->reqStandingMin)) continue;
                if (!meetsReputationRequirement(player, ip->shopReqFaction, ip->shopReqStandingMin)) continue;
                std::string effShopFac;
                int32_t effShopMin = 0;
                effectiveShopRequirement(sr.handle, *ip, effShopFac, effShopMin);
                if (!meetsReputationRequirement(player, effShopFac, effShopMin)) continue;

                const std::string& discountFaction = !ip->shopReqFaction.empty() ? ip->shopReqFaction : ip->reqFaction;
                int32_t priceGold = ip->goldCost;
                if (!discountFaction.empty() && priceGold > 0) {
                    const float mul = ob::ReputationPriceMultiplier(
                        ob::ReputationStandingFromValue(getReputation(player, discountFaction)));
                    priceGold = std::max(1, static_cast<int32_t>(std::ceil(static_cast<double>(priceGold) * static_cast<double>(mul))));
                }
                if (priceGold > availGold || ip->lumberCost > availLumber) continue;

                for (EntityHandle th : party) {
                    entt::entity te = resolveEntity(th);
                    if (te == entt::null) continue;
                    const auto& tid = registry_.get<UnitIdentityComp>(te);
                    if (tid.dead || !tid.isHero) continue;
                    const auto* teq = registry_.try_get<EquipmentComp>(te);
                    if (!teq) continue;
                    const int32_t targetLv = std::max(1, getHeroLevel(th));
                    if (!IsItemSuitableForClass(*ip, tid.heroClass)) continue;
                    if (!MeetsItemHeroLevel(*ip, targetLv)) continue;
                    if (hasItem(mainHero, ip->idStr) || (th != mainHero && hasItem(th, ip->idStr))) continue;

                    bool dummyRing = false;
                    const float gain = EvaluateEquipUpgradeGain(bakedDb_, *teq, tid.heroClass, *ip, dummyRing);
                    if (gain <= 1.0f) continue;

                    // Prioritize higher itemLevel upgrades & filling empty slots; slight preference for main hero & closer shop.
                    const float ilvlWeight = static_cast<float>(ip->itemLevel) * 6.0f;
                    const float roleMult = (th == mainHero) ? 1.08f : 1.0f;
                    const float distPenalty = dist * 0.25f;
                    const float prio = (gain + ilvlWeight) * roleMult - distPenalty;
                    if (!found || prio > bestPriority + 1e-4f) {
                        found = true;
                        bestPriority = prio;
                        outShop = sr.handle;
                        outShopPos = sr.pos;
                        outShopRange = sr.interactRange;
                        outItemId = ip->idStr;
                        outTarget = th;
                    }
                }
            }
        }
        return found;
    };

    // Fast path: buy & equip up to 6 affordable upgrades when already inside shop interact range.
    bool boughtAny = false;
    for (int32_t buyPass = 0; buyPass < 6; ++buyPass) {
        entt::entity meNow = resolveEntity(mainHero);
        if (meNow == entt::null) break;
        const auto* invNow = registry_.try_get<InventoryComp>(meNow);
        if (!invNow) break;
        if (invNow->usedCount() >= static_cast<int32_t>(invNow->capacity())) {
            if (balanceConfig().heroAiAutoSellUnusable) autoSellUnusablePartyEquipment(mainHero);
            if (invNow->usedCount() >= static_cast<int32_t>(invNow->capacity())) break;
        }

        EntityHandle shopH = kInvalidEntity;
        Vec2 shopPos{};
        float shopRange = 12.0f;
        std::string itemId;
        EntityHandle targetH = kInvalidEntity;
        if (!findBestPurchase(true, shopH, shopPos, shopRange, itemId, targetH)) break;
        if (!buyFromShop(mainHero, shopH, itemId)) break;

        boughtAny = true;
        if (targetH == mainHero) {
            autoEquipHeroUpgrades(mainHero);
        } else if (const auto* invAfter = registry_.try_get<InventoryComp>(meNow)) {
            int32_t boughtSlot = -1;
            for (int32_t s = static_cast<int32_t>(invAfter->slots.size()) - 1; s >= 0; --s) {
                if (invAfter->slots[static_cast<std::size_t>(s)].has_value() &&
                    invAfter->slots[static_cast<std::size_t>(s)]->itemId == itemId) {
                    boughtSlot = s;
                    break;
                }
            }
            if (boughtSlot >= 0) {
                transferAndEquipToCompanion(mainHero, boughtSlot, targetH, false);
            }
        }
        if (balanceConfig().heroAiAutoSellUnusable) {
            autoSellUnusablePartyEquipment(mainHero);
            if (targetH != mainHero) autoSellUnusablePartyEquipment(targetH);
        }
    }
    if (boughtAny) {
        heroAutoAICalmTicks_[pi] = 0;
        return true;
    }

    // Walk toward a friendly shop farther away when it stocks an affordable upgrade.
    EntityHandle farShop = kInvalidEntity;
    Vec2 farShopPos{};
    float farShopRange = 12.0f;
    std::string farItemId;
    EntityHandle farTarget = kInvalidEntity;
    if (!findBestPurchase(false, farShop, farShopPos, farShopRange, farItemId, farTarget)) {
        return false;
    }

    Vec2 toShop = farShopPos - mainPos;
    const float d = toShop.length();
    Vec2 goal = farShopPos;
    if (d > 1e-3f) {
        const float stopDist = std::clamp(farShopRange * 0.65f, 1.5f, std::max(1.5f, farShopRange - 1.5f));
        goal = farShopPos - (toShop / d) * std::min(d * 0.5f, stopDist);
    }
    goal.x = std::clamp(goal.x, 1.0f, terrain_.worldWidth() - 1.0f);
    goal.y = std::clamp(goal.y, 1.0f, terrain_.worldHeight() - 1.0f);
    goal = terrain_.findNearestWalkable(goal, 4, nullptr, mid.movementType);
    if (Vec2::distance(mainPos, goal) > 0.6f && findUnitPath(mainPos, goal, false, mid.movementType).empty()) {
        return false;
    }
    auto& ord = registry_.get<OrderComp>(me);
    const bool heading = (ord.kind == OrderKind::Move) && Vec2::distanceSq(ord.goal, goal) < 2.25f;
    if (!heading) orderMoveTo(mainHero, goal.x, goal.y);
    heroAutoAICalmTicks_[pi] = 0;
    return true;
}

bool SimWorld::partyNeedsEnchantOrGemWork(int32_t owner) const {
    const bool wantEnchant = balanceConfig().heroAiAutoEnchant;
    const bool wantGem = balanceConfig().heroAiAutoGem;
    if ((!wantEnchant && !wantGem) || owner <= 0 || owner >= 8) return false;

    bool hasFriendlyEnchanter = false;
    for (EntityHandle nh : liveHandles_) {
        entt::entity ne = resolveEntity(nh);
        if (ne == entt::null || !registry_.all_of<EnchanterComp>(ne)) continue;
        const auto& nid = registry_.get<UnitIdentityComp>(ne);
        if (!nid.dead && !alliance_.isEnemy(owner, nid.owner)) {
            hasFriendlyEnchanter = true;
            break;
        }
    }
    if (!hasFriendlyEnchanter) return false;

    bool hasEnchantRecipes = false;
    if (wantEnchant) {
        for (const auto& en : bakedDb_.enchants()) {
            if (!en.materialCost.empty() || en.goldCost > 0) { hasEnchantRecipes = true; break; }
        }
    }
    bool hasGemRecipes = false;
    if (wantGem) {
        for (const auto& rn : bakedDb_.runes()) {
            if (!rn.materialCost.empty() || rn.goldCost > 0) { hasGemRecipes = true; break; }
        }
    }
    if (!hasEnchantRecipes && !hasGemRecipes) return false;

    for (EntityHandle ph : liveHandles_) {
        entt::entity pe = resolveEntity(ph);
        if (pe == entt::null) continue;
        const auto& pid = registry_.get<UnitIdentityComp>(pe);
        if (pid.dead || !pid.isHero || pid.owner != owner) continue;
        const auto* peq = registry_.try_get<EquipmentComp>(pe);
        if (!peq) continue;
        for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
            const auto& sl = peq->slots[static_cast<std::size_t>(si)];
            if (!sl.has_value()) continue;
            if (hasEnchantRecipes && sl->enchantId.empty()) return true;
            if (hasGemRecipes) {
                const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
                const int32_t cap = ip ? EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets) : 0;
                for (int32_t k = 0; k < cap; ++k) {
                    if (sl->item.runes[static_cast<std::size_t>(k)].empty()) return true;
                }
            }
        }
    }
    return false;
}

void SimWorld::autoSocketBagGemsForHero(EntityHandle h) {
    if (!balanceConfig().heroAiAutoGem) return;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<EquipmentComp, InventoryComp, UnitIdentityComp>(e)) return;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (uid.dead || !uid.isHero) return;
    const bool isTank = (heroSpecRole(e) == CompanionRole::Tank);

    for (int32_t guard = 0; guard < 12; ++guard) {
        const auto& eq = registry_.get<EquipmentComp>(e);
        const auto& inv = registry_.get<InventoryComp>(e);

        // Find highest-priority equipment slot with an empty gem socket.
        int32_t bestSlot = -1;
        int32_t bestSlotPrio = -1;
        for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
            const auto& sl = eq.slots[static_cast<std::size_t>(si)];
            if (!sl.has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
            const int32_t cap = ip ? EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets) : 0;
            bool hasFree = false;
            for (int32_t k = 0; k < cap; ++k) {
                if (sl->item.runes[static_cast<std::size_t>(k)].empty()) { hasFree = true; break; }
            }
            if (!hasFree) continue;
            const bool isWeap = (si == static_cast<int32_t>(EquipSlot::MainHand) ||
                                 si == static_cast<int32_t>(EquipSlot::OffHand));
            const int32_t prio = (isWeap ? 1000 : 0) + (ip ? ip->itemLevel : 0);
            if (prio > bestSlotPrio) {
                bestSlotPrio = prio;
                bestSlot = si;
            }
        }
        if (bestSlot < 0) break;

        // Pick best ready-made gem item sitting in the hero's bag.
        std::string bestRuneId;
        float bestScore = -1e8f;
        for (const auto& bslot : inv.slots) {
            if (!bslot.has_value()) continue;
            const auto* bip = bakedDb_.getItemById(ProtoId(bslot->itemId));
            if (!bip || bip->socketRune.empty()) continue;
            const auto* rn = bakedDb_.getRuneById(ProtoId(bip->socketRune));
            if (!rn) continue;
            const float sc = AutoRuneScoreForClass(*rn, uid.heroClass, isTank);
            if (sc > bestScore + 1e-4f || (std::abs(sc - bestScore) <= 1e-4f && !bestRuneId.empty() && rn->idStr < bestRuneId)) {
                bestScore = sc;
                bestRuneId = rn->idStr;
            }
        }
        if (bestRuneId.empty() || bestScore <= -1e8f) break;
        if (!socketRune(h, bestSlot, bestRuneId)) break;
    }
}

// Auto learn every class-compatible glyph (same free "学习" semantics as the [O] glyph UI)
// and inscribe the highest-scoring eligible glyph in each unlocked major/minor slot.
void SimWorld::autoGlyphsForHero(EntityHandle h) {
    if (!balanceConfig().heroAiAutoGlyph) return;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, HeroProgressComp>(e)) return;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (uid.dead || !uid.isHero) return;
    const std::string heroClassKey = HeroClassKey(uid.heroClass);
    const auto& glyphs = bakedDb_.glyphs();
    if (glyphs.empty()) return;

    for (const auto& gp : glyphs) {
        if (!gp.classRestriction.empty() && gp.classRestriction != heroClassKey) continue;
        learnGlyph(h, gp.idStr);
    }

    auto* gc = registry_.try_get<GlyphComp>(e);
    if (!gc) return;
    const int32_t level = getHeroLevel(h);
    auto inscribedElsewhere = [&](const std::string& gid, int32_t selfSlot) {
        for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
            if (s == selfSlot) continue;
            const std::string& g = s < kGlyphMajorSlotCount
                ? gc->majorSlots[static_cast<std::size_t>(s)]
                : gc->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
            if (g == gid) return true;
        }
        return false;
    };

    for (int32_t s = 0; s < kGlyphSlotCount; ++s) {
        if (!GlyphSlotUnlocked(level, s)) continue;
        const bool major = s < kGlyphMajorSlotCount;
        const std::string cur = major ? gc->majorSlots[static_cast<std::size_t>(s)]
                                      : gc->minorSlots[static_cast<std::size_t>(s - kGlyphMajorSlotCount)];
        float bestScore = -1e9f;
        if (!cur.empty()) {
            if (const auto* cp = bakedDb_.getGlyphById(ProtoId(cur))) {
                bestScore = AutoGlyphScoreForClass(*cp, uid.heroClass);
            }
        }
        std::string bestId = cur;
        for (const auto& gp : glyphs) {
            const std::string type = gp.glyphType.empty() ? "major" : gp.glyphType;
            if ((type == "major") != major) continue;
            if (level < gp.reqHeroLevel) continue;
            if (!gp.classRestriction.empty() && gp.classRestriction != heroClassKey) continue;
            if (gp.idStr == cur || inscribedElsewhere(gp.idStr, s)) continue;
            const float sc = AutoGlyphScoreForClass(gp, uid.heroClass);
            if (sc > bestScore + 1e-4f) {
                bestScore = sc;
                bestId = gp.idStr;
            }
        }
        if (!bestId.empty() && bestId != cur) {
            inscribeGlyph(h, s, bestId);
            // inscribeGlyph keeps the component alive and updates slot fields through gc pointer.
        }
    }
}

// Consume mount reins / glyph tomes sitting in a hero's bag (shared mount unlock is per player).
void SimWorld::autoConsumeUnlockItemsForHero(EntityHandle h) {
    if (!balanceConfig().heroAiAutoGlyph && !balanceConfig().heroAiAutoMount) return;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<InventoryComp, UnitIdentityComp>(e)) return;
    const auto& uid = registry_.get<UnitIdentityComp>(e);
    if (uid.dead || !uid.isHero) return;
    for (int32_t pass = 0; pass < 12; ++pass) {
        auto& inv = registry_.get<InventoryComp>(e);
        bool acted = false;
        for (int32_t i = 0; i < static_cast<int32_t>(inv.slots.size()); ++i) {
            if (!inv.slots[static_cast<std::size_t>(i)].has_value()) continue;
            const std::string itemId = inv.slots[static_cast<std::size_t>(i)]->itemId;
            const auto* ip = bakedDb_.getItemById(ProtoId(itemId));
            if (!ip || ip->itemKind != "consumable") continue;
            if (!ip->teachesMount.empty()) {
                if (!balanceConfig().heroAiAutoMount) continue;
                if (uid.owner < 0 || uid.owner >= 8 || hasMount(uid.owner, ip->teachesMount)) continue;
                if (useItemSlot(h, i)) { acted = true; break; }
            } else if (!ip->teachesGlyph.empty()) {
                if (!balanceConfig().heroAiAutoGlyph) continue;
                if (useItemSlot(h, i)) { acted = true; break; }
            }
        }
        if (!acted) break;
    }
}

// Deployed out of combat on a long move order: summon the fastest unlocked & eligible mount.
bool SimWorld::autoTryUseMountForHero(EntityHandle h) {
    if (!balanceConfig().heroAiAutoMount) return false;
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, StatsComp, OrderComp, MountComp>(e)) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero || id.owner < 0 || id.owner >= 8) return false;
    if (dungeonState_.active) return false;
    auto& mc = registry_.get<MountComp>(e);
    if (!mc.mountId.empty() || !mc.pendingMountId.empty()) return false;
    const auto& st = registry_.get<StatsComp>(e);
    if (st.isInCombat(tick_)) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) return false;
    const auto& ord = registry_.get<OrderComp>(e);
    if (ord.kind != OrderKind::Move && ord.kind != OrderKind::AttackMove) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (Vec2::distanceSq(pos, ord.goal) < 12.0f * 12.0f) return false;

    // Don't summon while hostiles are close; entering combat would cancel it anyway.
    const int32_t player = id.owner;
    for (EntityHandle uh : spatialGrid_.queryRadius(pos, 13.0f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(player, uid.owner)) continue;
        return false;
    }

    const int32_t heroLevel = std::max(1, getHeroLevel(h));
    std::string bestId;
    float bestSpeed = -1.0f;
    for (const auto& mid : playerMounts_[static_cast<std::size_t>(player)]) {
        const auto* mp = bakedDb_.getMountById(ProtoId(mid));
        if (!mp) continue;
        if (heroLevel < mp->levelRequired) continue;
        if (!meetsReputationRequirement(player, mp->reqFaction, mp->reqStandingMin)) continue;
        if (mp->speedPct > bestSpeed + 1e-4f) {
            bestSpeed = mp->speedPct;
            bestId = mp->idStr;
        }
    }
    if (bestId.empty()) return false;
    return toggleMount(h, bestId);
}

// Out of combat: buy affordable mount reins (if the mount is not yet unlocked & the hero qualifies)
// and class-fitting rune stones when a party hero has an empty socket. Walks to the shop if far.
bool SimWorld::autoBuyMountAndRuneStones(EntityHandle mainHero, int32_t player, bool buyMounts, bool buyRunes) {
    const bool wantMount = buyMounts && balanceConfig().heroAiAutoMount;
    const bool wantRune = buyRunes && balanceConfig().heroAiAutoGem;
    if ((!wantMount && !wantRune) || player <= 0 || player >= 8) return false;
    entt::entity me = resolveEntity(mainHero);
    if (me == entt::null || !registry_.all_of<InventoryComp, UnitIdentityComp>(me)) return false;
    const auto& mid = registry_.get<UnitIdentityComp>(me);
    if (mid.dead || !mid.isHero || mid.isCompanion) return false;
    if (registry_.get<StatsComp>(me).isInCombat(tick_)) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(me); ch && ch->active) return false;
    const auto& mInvNow = registry_.get<InventoryComp>(me);
    if (mInvNow.usedCount() >= static_cast<int32_t>(mInvNow.capacity())) return false;

    const Vec2 mainPos = registry_.get<TransformComp>(me).pos;
    for (EntityHandle uh : spatialGrid_.queryRadius(mainPos, 11.5f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(player, uid.owner)) continue;
        return false;
    }

    struct ShopRef { EntityHandle handle; Vec2 pos; float interactRange = 12.0f; };
    std::vector<ShopRef> shops;
    for (EntityHandle sh : liveHandles_) {
        entt::entity se = resolveEntity(sh);
        if (se == entt::null || !registry_.all_of<ShopComp>(se)) continue;
        const auto& sid = registry_.get<UnitIdentityComp>(se);
        if (sid.dead || alliance_.isEnemy(player, sid.owner)) continue;
        const auto& sc = registry_.get<ShopComp>(se);
        if (sc.stock.empty()) continue;
        shops.push_back({sh, registry_.get<TransformComp>(se).pos, sc.interactRange});
    }
    if (shops.empty()) return false;

    const auto party = getPartyHeroes(player);
    if (party.empty()) return false;
    const std::size_t pi = static_cast<std::size_t>(player);
    const int32_t mainLevel = std::max(1, getHeroLevel(mainHero));

    auto heroFreeSockets = [&](EntityHandle ph) -> int32_t {
        entt::entity pe = resolveEntity(ph);
        if (pe == entt::null) return 0;
        const auto* eq = registry_.try_get<EquipmentComp>(pe);
        if (!eq) return 0;
        int32_t n = 0;
        for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
            const auto& sl = eq->slots[static_cast<std::size_t>(si)];
            if (!sl.has_value()) continue;
            const auto* eip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
            const int32_t cap = eip ? EffectiveRuneSocketCap(eip->itemLevel, eip->runeSockets, sl->item.extraRuneSockets) : 0;
            for (int32_t k = 0; k < cap; ++k) {
                if (sl->item.runes[static_cast<std::size_t>(k)].empty()) ++n;
            }
        }
        return n;
    };
    auto partyBagCount = [&](const std::string& itemId) -> int32_t {
        int32_t n = 0;
        for (EntityHandle ph : party) {
            entt::entity pe = resolveEntity(ph);
            if (pe == entt::null) continue;
            const auto* inv = registry_.try_get<InventoryComp>(pe);
            if (!inv) continue;
            for (const auto& sl : inv->slots) {
                if (!sl.has_value()) continue;
                if (sl->itemId == itemId) n += 1;
            }
        }
        return n;
    };

    struct Candidate {
        EntityHandle shop = kInvalidEntity;
        Vec2 shopPos{};
        float shopRange = 12.0f;
        std::string itemId;
        EntityHandle target = kInvalidEntity;
        bool isMount = false;
    };
    auto findCandidate = [&](bool inRangeOnly, Candidate& out) -> bool {
        const int32_t availGold = playerGold_[pi];
        const int32_t availLumber = playerLumber_[pi];
        float bestPrio = -1e30f;
        bool found = false;
        for (const auto& sr : shops) {
            const float dist = Vec2::distance(mainPos, sr.pos);
            if (inRangeOnly && dist > sr.interactRange) continue;
            entt::entity se = resolveEntity(sr.handle);
            if (se == entt::null) continue;
            const auto& sc = registry_.get<ShopComp>(se);
            for (const auto& entry : sc.stock) {
                if (entry.stock <= 0) continue;
                const auto* ip = bakedDb_.getItemById(ProtoId(entry.itemId));
                if (!ip) continue;
                const bool isMount = !ip->teachesMount.empty();
                const bool isRune = !ip->socketRune.empty();
                if ((!isMount && !isRune) || (isMount && !wantMount) || (isRune && !wantRune)) continue;
                if (!meetsReputationRequirement(player, ip->reqFaction, ip->reqStandingMin)) continue;
                if (!meetsReputationRequirement(player, ip->shopReqFaction, ip->shopReqStandingMin)) continue;
                std::string effShopFac;
                int32_t effShopMin = 0;
                effectiveShopRequirement(sr.handle, *ip, effShopFac, effShopMin);
                if (!meetsReputationRequirement(player, effShopFac, effShopMin)) continue;
                const std::string& discountFaction = !ip->shopReqFaction.empty() ? ip->shopReqFaction : ip->reqFaction;
                int32_t priceGold = ip->goldCost;
                if (!discountFaction.empty() && priceGold > 0) {
                    const float mul = ob::ReputationPriceMultiplier(
                        ob::ReputationStandingFromValue(getReputation(player, discountFaction)));
                    priceGold = std::max(1, static_cast<int32_t>(std::ceil(static_cast<double>(priceGold) * static_cast<double>(mul))));
                }
                if (priceGold > availGold || ip->lumberCost > availLumber) continue;

                float prio = 0.0f;
                EntityHandle target = mainHero;
                if (isMount) {
                    if (hasMount(player, ip->teachesMount)) continue;
                    const auto* mp = bakedDb_.getMountById(ProtoId(ip->teachesMount));
                    if (!mp) continue;
                    if (mainLevel < mp->levelRequired) continue;
                    if (!meetsReputationRequirement(player, mp->reqFaction, mp->reqStandingMin)) continue;
                    bool alreadyInBag = false;
                    for (EntityHandle ph : party) {
                        if (hasItem(ph, ip->idStr)) { alreadyInBag = true; break; }
                    }
                    if (alreadyInBag) continue;
                    prio = 1500.0f + mp->speedPct * 1000.0f - dist * 0.25f;
                } else {
                    const auto* rn = bakedDb_.getRuneById(ProtoId(ip->socketRune));
                    if (!rn) continue;
                    // Pick the party hero that benefits most from this rune and still has a free socket.
                    float bestSc = -1e8f;
                    int32_t totalEligibleFree = 0;
                    for (EntityHandle ph : party) {
                        entt::entity pe = resolveEntity(ph);
                        if (pe == entt::null) continue;
                        const auto& pid = registry_.get<UnitIdentityComp>(pe);
                        if (pid.dead || !pid.isHero) continue;
                        if (!rn->classRestriction.empty() && rn->classRestriction != HeroClassKey(pid.heroClass)) continue;
                        if (!rn->classRestriction.empty() && pid.heroClass == HeroClass::None) continue;
                        const int32_t freeS = heroFreeSockets(ph);
                        if (freeS <= 0) continue;
                        totalEligibleFree += freeS;
                        const bool isTank = (heroSpecRole(pe) == CompanionRole::Tank);
                        const float sc = AutoRuneScoreForClass(*rn, pid.heroClass, isTank);
                        if (sc > bestSc + 1e-4f) {
                            bestSc = sc;
                            target = ph;
                        }
                    }
                    if (bestSc <= -1e8f || totalEligibleFree <= 0) continue;
                    if (partyBagCount(ip->idStr) >= totalEligibleFree) continue;
                    prio = 350.0f + bestSc - dist * 0.25f;
                }
                if (!found || prio > bestPrio + 1e-4f) {
                    found = true;
                    bestPrio = prio;
                    out.shop = sr.handle;
                    out.shopPos = sr.pos;
                    out.shopRange = sr.interactRange;
                    out.itemId = ip->idStr;
                    out.target = target;
                    out.isMount = isMount;
                }
            }
        }
        return found;
    };

    // Fast path: buy one affordable mount/rune item while inside shop range.
    Candidate buyCand;
    if (findCandidate(true, buyCand)) {
        if (!buyFromShop(mainHero, buyCand.shop, buyCand.itemId)) return false;
        const auto* ip = bakedDb_.getItemById(ProtoId(buyCand.itemId));
        if (!ip) return true;
        if (buyCand.isMount) {
            entt::entity meNow = resolveEntity(mainHero);
            auto* invNow = meNow != entt::null ? registry_.try_get<InventoryComp>(meNow) : nullptr;
            if (invNow) {
                for (int32_t i = static_cast<int32_t>(invNow->slots.size()) - 1; i >= 0; --i) {
                    const auto& sl = invNow->slots[static_cast<std::size_t>(i)];
                    if (sl.has_value() && sl->itemId == buyCand.itemId) {
                        useItemSlot(mainHero, i);
                        break;
                    }
                }
            }
        } else if (!buyCand.itemId.empty() && buyCand.target.valid() && buyCand.target != mainHero) {
            // Move the bought rune stone from the main hero's bag into the target companion's bag.
            entt::entity meNow = resolveEntity(mainHero);
            entt::entity te = resolveEntity(buyCand.target);
            auto* fromInv = meNow != entt::null ? registry_.try_get<InventoryComp>(meNow) : nullptr;
            auto* toInv = te != entt::null ? registry_.try_get<InventoryComp>(te) : nullptr;
            if (fromInv && toInv) {
                int32_t src = -1, dst = -1;
                for (int32_t i = 0; i < static_cast<int32_t>(fromInv->slots.size()); ++i) {
                    if (fromInv->slots[static_cast<std::size_t>(i)].has_value() &&
                        fromInv->slots[static_cast<std::size_t>(i)]->itemId == buyCand.itemId) { src = i; break; }
                }
                for (int32_t i = 0; i < static_cast<int32_t>(toInv->slots.size()); ++i) {
                    if (!toInv->slots[static_cast<std::size_t>(i)].has_value()) { dst = i; break; }
                }
                if (src >= 0 && dst >= 0) {
                    ItemInstance moved = *fromInv->slots[static_cast<std::size_t>(src)];
                    fromInv->slots[static_cast<std::size_t>(src)].reset();
                    toInv->slots[static_cast<std::size_t>(dst)] = moved;
                }
            }
        }
        if (!buyCand.isMount) autoSocketBagGemsForHero(buyCand.target);
        heroAutoAICalmTicks_[pi] = 0;
        return true;
    }

    // Walk to a shop that sells an affordable desired mount/rune item.
    Candidate farCand;
    if (!findCandidate(false, farCand)) return false;
    Vec2 toShop = farCand.shopPos - mainPos;
    const float d = toShop.length();
    Vec2 goal = farCand.shopPos;
    if (d > 1e-3f) {
        const float stopDist = std::clamp(farCand.shopRange * 0.65f, 1.5f, std::max(1.5f, farCand.shopRange - 1.5f));
        goal = farCand.shopPos - (toShop / d) * std::min(d * 0.5f, stopDist);
    }
    goal.x = std::clamp(goal.x, 1.0f, terrain_.worldWidth() - 1.0f);
    goal.y = std::clamp(goal.y, 1.0f, terrain_.worldHeight() - 1.0f);
    goal = terrain_.findNearestWalkable(goal, 4, nullptr, mid.movementType);
    if (Vec2::distance(mainPos, goal) > 0.6f && findUnitPath(mainPos, goal, false, mid.movementType).empty()) {
        return false;
    }
    const auto& ord = registry_.get<OrderComp>(me);
    const bool heading = (ord.kind == OrderKind::Move) && Vec2::distanceSq(ord.goal, goal) < 2.25f;
    if (!heading) orderMoveTo(mainHero, goal.x, goal.y);
    heroAutoAICalmTicks_[pi] = 0;
    return true;
}

// Out of combat: salvage unneeded equipment at a friendly Enchanter NPC, then auto-enchant and auto-gem
// the main hero and all living companions using class-aware priorities.
bool SimWorld::autoEnchantAndGemParty(EntityHandle mainHero, int32_t player) {
    const bool wantEnchant = balanceConfig().heroAiAutoEnchant;
    const bool wantGem = balanceConfig().heroAiAutoGem;
    if ((!wantEnchant && !wantGem) || player <= 0 || player >= 8) return false;
    entt::entity me = resolveEntity(mainHero);
    if (me == entt::null || !registry_.all_of<InventoryComp, EquipmentComp>(me)) return false;
    const auto& mid = registry_.get<UnitIdentityComp>(me);
    if (mid.dead || !mid.isHero || mid.isCompanion) return false;
    const auto& mst = registry_.get<StatsComp>(me);
    if (mst.isInCombat(tick_)) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(me); ch && ch->active) return false;

    const Vec2 mainPos = registry_.get<TransformComp>(me).pos;
    // Never divert to the Enchanter while hostiles are nearby.
    for (EntityHandle uh : spatialGrid_.queryRadius(mainPos, 11.5f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(player, uid.owner)) continue;
        return false;
    }

    const auto party = getPartyHeroes(player);
    if (party.empty()) return false;

    // Step 0: Ready-made gem items already in any party hero's bag can be socketed immediately anywhere.
    if (wantGem) {
        for (EntityHandle ph : party) autoSocketBagGemsForHero(ph);
    }

    // Collect friendly Enchanter NPCs on the map.
    struct EnchNpcRef {
        EntityHandle handle;
        Vec2 pos;
        float interactRange = 12.0f;
    };
    std::vector<EnchNpcRef> enchanters;
    for (EntityHandle nh : liveHandles_) {
        entt::entity ne = resolveEntity(nh);
        if (ne == entt::null || !registry_.all_of<EnchanterComp>(ne)) continue;
        const auto& nid = registry_.get<UnitIdentityComp>(ne);
        if (nid.dead || alliance_.isEnemy(player, nid.owner)) continue;
        enchanters.push_back({nh, registry_.get<TransformComp>(ne).pos,
                              registry_.get<EnchanterComp>(ne).interactRange});
    }
    if (enchanters.empty()) return false;

    // Collect party class/equipment refs for evaluating whether a bag item is obsolete/unusable.
    struct PartyRef {
        HeroClass heroClass = HeroClass::None;
        const EquipmentComp* eq = nullptr;
    };
    auto buildPartyRefs = [&]() {
        std::vector<PartyRef> refs;
        refs.reserve(party.size());
        for (EntityHandle ph : party) {
            entt::entity pe = resolveEntity(ph);
            if (pe == entt::null) continue;
            const auto& pid = registry_.get<UnitIdentityComp>(pe);
            if (pid.dead || !pid.isHero) continue;
            if (const auto* peq = registry_.try_get<EquipmentComp>(pe)) refs.push_back({pid.heroClass, peq});
        }
        return refs;
    };
    auto findSalvageCandidates = [&](EntityHandle h, const std::vector<PartyRef>& refs) {
        std::vector<int32_t> slots;
        entt::entity he = resolveEntity(h);
        if (he == entt::null || !registry_.all_of<InventoryComp>(he)) return slots;
        const auto& inv = registry_.get<InventoryComp>(he);
        for (int32_t i = 0; i < static_cast<int32_t>(inv.slots.size()); ++i) {
            const auto& sl = inv.slots[static_cast<std::size_t>(i)];
            if (!sl.has_value()) continue;
            const auto* ip = bakedDb_.getItemById(ProtoId(sl->itemId));
            if (!ip || ip->equipSlot == EquipSlot::None) continue;
            bool useful = false;
            for (const auto& pm : refs) {
                if (!IsItemSuitableForClass(*ip, pm.heroClass)) continue;
                bool dummyRing = false;
                if (EvaluateEquipUpgradeGain(bakedDb_, *pm.eq, pm.heroClass, *ip, dummyRing, &sl->affixes) > 1e-4f) {
                    useful = true;
                    break;
                }
            }
            if (useful) continue;
            if (previewSalvage(h, i).ok) slots.push_back(i);
        }
        return slots;
    };

    // Helper: pick best affordable enchant for (targetHero, slotIdx) using targetHero's bag or mainHero's bag.
    auto findBestEnchantForSlot = [&](EntityHandle th, int32_t slotIdx,
                                      std::string& outEnchantId, EntityHandle& outPayer) -> bool {
        if (!wantEnchant) return false;
        entt::entity te = resolveEntity(th);
        if (te == entt::null || !registry_.all_of<EquipmentComp, UnitIdentityComp>(te)) return false;
        const auto& tid = registry_.get<UnitIdentityComp>(te);
        const auto& eq = registry_.get<EquipmentComp>(te);
        const auto& sl = eq.slots[static_cast<std::size_t>(slotIdx)];
        if (!sl.has_value()) return false;

        const bool isTank = (heroSpecRole(te) == CompanionRole::Tank);

        float curScore = -1e9f;
        if (!sl->enchantId.empty()) {
            if (const auto* curEn = bakedDb_.getEnchantById(ProtoId(sl->enchantId))) {
                curScore = AutoEnchantScoreForClass(*curEn, tid.heroClass, isTank);
            }
        }
        const float minScore = sl->enchantId.empty() ? 0.01f : (curScore + 15.0f);

        float bestScore = minScore;
        bool found = false;
        for (const auto& en : bakedDb_.enchants()) {
            if (!en.allowsEquipSlot(slotIdx)) continue;
            if (en.idStr == sl->enchantId) continue;
            if (en.materialCost.empty() && en.goldCost <= 0) continue;

            EntityHandle payer = kInvalidEntity;
            if (canAffordCost(th, en.materialCost, en.goldCost)) payer = th;
            else if (th != mainHero && canAffordCost(mainHero, en.materialCost, en.goldCost)) payer = mainHero;
            if (!payer.valid()) continue;

            const float sc = AutoEnchantScoreForClass(en, tid.heroClass, isTank);
            if (sc > bestScore + 1e-4f || (found && std::abs(sc - bestScore) <= 1e-4f && en.idStr < outEnchantId)) {
                bestScore = sc;
                outEnchantId = en.idStr;
                outPayer = payer;
                found = true;
            }
        }
        return found;
    };

    // Helper: pick best affordable gem/rune for (targetHero, slotIdx) using bag gem or materials.
    auto findBestGemForSlot = [&](EntityHandle th, int32_t slotIdx,
                                  std::string& outRuneId, EntityHandle& outPayer, bool& outUseBagGem) -> bool {
        if (!wantGem) return false;
        entt::entity te = resolveEntity(th);
        if (te == entt::null || !registry_.all_of<EquipmentComp, UnitIdentityComp>(te)) return false;
        const auto& tid = registry_.get<UnitIdentityComp>(te);
        const auto& eq = registry_.get<EquipmentComp>(te);
        const auto& sl = eq.slots[static_cast<std::size_t>(slotIdx)];
        if (!sl.has_value()) return false;
        const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
        const int32_t cap = ip ? EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets) : 0;
        bool hasFree = false;
        for (int32_t k = 0; k < cap; ++k) {
            if (sl->item.runes[static_cast<std::size_t>(k)].empty()) { hasFree = true; break; }
        }
        if (!hasFree) return false;

        const bool isTank = (heroSpecRole(te) == CompanionRole::Tank);
        float bestScore = 0.01f;
        bool found = false;
        for (const auto& rn : bakedDb_.runes()) {
            const float sc = AutoRuneScoreForClass(rn, tid.heroClass, isTank);
            if (sc <= -1e8f) continue;

            bool bagGem = false;
            EntityHandle payer = kInvalidEntity;
            if (const auto* tinv = registry_.try_get<InventoryComp>(te)) {
                for (const auto& bs : tinv->slots) {
                    if (!bs.has_value()) continue;
                    const auto* bp = bakedDb_.getItemById(ProtoId(bs->itemId));
                    if (bp && bp->socketRune == rn.idStr) { bagGem = true; payer = th; break; }
                }
            }
            if (!bagGem) {
                if (rn.materialCost.empty() && rn.goldCost <= 0) continue;
                if (canAffordCost(th, rn.materialCost, rn.goldCost)) payer = th;
                else if (th != mainHero && canAffordCost(mainHero, rn.materialCost, rn.goldCost)) payer = mainHero;
            }
            if (!payer.valid()) continue;

            if (sc > bestScore + 1e-4f || (found && std::abs(sc - bestScore) <= 1e-4f && rn.idStr < outRuneId)) {
                bestScore = sc;
                outRuneId = rn.idStr;
                outPayer = payer;
                outUseBagGem = bagGem;
                found = true;
            }
        }
        return found;
    };

    // Build ordered party list (main hero first, then companions).
    std::vector<EntityHandle> orderedParty;
    orderedParty.reserve(party.size());
    orderedParty.push_back(mainHero);
    for (EntityHandle ph : party) {
        if (ph != mainHero) orderedParty.push_back(ph);
    }

    // Check if an Enchanter NPC is currently within interact range of mainHero.
    EntityHandle nearEnch = kInvalidEntity;
    float nearDist = 1e30f;
    for (const auto& er : enchanters) {
        const float d = Vec2::distance(mainPos, er.pos);
        if (d <= er.interactRange && d < nearDist) {
            nearDist = d;
            nearEnch = er.handle;
        }
    }

    const std::size_t pi = static_cast<std::size_t>(player);
    if (nearEnch.valid()) {
        bool didAnyWork = false;

        auto runEnchantPass = [&]() -> bool {
            if (!wantEnchant) return false;
            bool any = false;
            int32_t enchCount = 0;
            for (EntityHandle th : orderedParty) {
                if (enchCount >= 8) break;
                entt::entity te = resolveEntity(th);
                if (te == entt::null || !registry_.all_of<EquipmentComp>(te)) continue;
                const auto& eq = registry_.get<EquipmentComp>(te);
                std::vector<std::pair<int32_t, int32_t>> slotOrder;
                for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
                    const auto& sl = eq.slots[static_cast<std::size_t>(si)];
                    if (!sl.has_value()) continue;
                    const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
                    const bool isWeap = (si == static_cast<int32_t>(EquipSlot::MainHand) ||
                                         si == static_cast<int32_t>(EquipSlot::OffHand));
                    const int32_t prio = (sl->enchantId.empty() ? 2000 : 0) + (isWeap ? 500 : 0) + (ip ? ip->itemLevel : 0);
                    slotOrder.push_back({prio, si});
                }
                std::stable_sort(slotOrder.begin(), slotOrder.end(),
                                 [](const auto& a, const auto& b) { return a.first > b.first; });
                for (const auto& [prio, si] : slotOrder) {
                    (void)prio;
                    if (enchCount >= 8) break;
                    std::string bestEnchId;
                    EntityHandle payer = kInvalidEntity;
                    if (!findBestEnchantForSlot(th, si, bestEnchId, payer)) continue;
                    bool applied = false;
                    if (payer == th) {
                        applied = enchantViaNpc(th, nearEnch, si, bestEnchId);
                    } else if (payer == mainHero) {
                        const auto* en = bakedDb_.getEnchantById(ProtoId(bestEnchId));
                        if (en && enchantEquipSlot(th, si, bestEnchId)) {
                            consumeCost(me, en->materialCost, en->goldCost);
                            applied = true;
                        }
                    }
                    if (applied) {
                        ++enchCount;
                        any = true;
                        didAnyWork = true;
                    }
                }
            }
            return any;
        };

        auto runGemPass = [&]() -> bool {
            if (!wantGem) return false;
            bool any = false;
            int32_t gemCount = 0;
            for (EntityHandle th : orderedParty) {
                if (gemCount >= 8) break;
                entt::entity te = resolveEntity(th);
                if (te == entt::null || !registry_.all_of<EquipmentComp>(te)) continue;
                const auto& eq = registry_.get<EquipmentComp>(te);
                std::vector<std::pair<int32_t, int32_t>> slotOrder;
                for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
                    const auto& sl = eq.slots[static_cast<std::size_t>(si)];
                    if (!sl.has_value()) continue;
                    const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
                    const bool isWeap = (si == static_cast<int32_t>(EquipSlot::MainHand) ||
                                         si == static_cast<int32_t>(EquipSlot::OffHand));
                    const int32_t prio = (isWeap ? 500 : 0) + (ip ? ip->itemLevel : 0);
                    slotOrder.push_back({prio, si});
                }
                std::stable_sort(slotOrder.begin(), slotOrder.end(),
                                 [](const auto& a, const auto& b) { return a.first > b.first; });
                for (const auto& [prio, si] : slotOrder) {
                    (void)prio;
                    for (int32_t sockPass = 0; sockPass < static_cast<int32_t>(kRuneSocketCap) && gemCount < 8; ++sockPass) {
                        std::string bestRuneId;
                        EntityHandle payer = kInvalidEntity;
                        bool useBagGem = false;
                        if (!findBestGemForSlot(th, si, bestRuneId, payer, useBagGem)) break;
                        bool applied = false;
                        if (useBagGem || payer == th) {
                            applied = socketGemViaNpc(th, nearEnch, si, bestRuneId);
                        } else if (payer == mainHero) {
                            const auto* rn = bakedDb_.getRuneById(ProtoId(bestRuneId));
                            if (rn && socketRuneImpl(th, si, bestRuneId, false)) {
                                consumeCost(me, rn->materialCost, rn->goldCost);
                                applied = true;
                            }
                        }
                        if (!applied) break;
                        ++gemCount;
                        any = true;
                        didAnyWork = true;
                    }
                }
            }
            return any;
        };

        // Check if party has materials ready for at least one unenchanted/ungemmed slot and only lacks gold.
        auto onlyShortOnGoldForEnchantOrGem = [&]() -> bool {
            for (EntityHandle th : orderedParty) {
                entt::entity te = resolveEntity(th);
                if (te == entt::null || !registry_.all_of<EquipmentComp, UnitIdentityComp>(te)) continue;
                const auto& eq = registry_.get<EquipmentComp>(te);
                const auto& tid = registry_.get<UnitIdentityComp>(te);
                for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
                    const auto& sl = eq.slots[static_cast<std::size_t>(si)];
                    if (!sl.has_value()) continue;
                    if (wantEnchant && sl->enchantId.empty()) {
                        for (const auto& en : bakedDb_.enchants()) {
                            if (!en.allowsEquipSlot(si) || en.goldCost <= 0) continue;
                            if ((canAffordCost(th, en.materialCost, 0) || canAffordCost(mainHero, en.materialCost, 0)) &&
                                playerGold_[pi] < en.goldCost) {
                                return true;
                            }
                        }
                    }
                    if (wantGem) {
                        const auto* ip = bakedDb_.getItemById(ProtoId(sl->item.itemId));
                        const int32_t cap = ip ? EffectiveRuneSocketCap(ip->itemLevel, ip->runeSockets, sl->item.extraRuneSockets) : 0;
                        bool hasFree = false;
                        for (int32_t k = 0; k < cap; ++k) {
                            if (sl->item.runes[static_cast<std::size_t>(k)].empty()) { hasFree = true; break; }
                        }
                        if (hasFree) {
                            for (const auto& rn : bakedDb_.runes()) {
                                if (rn.goldCost <= 0) continue;
                                if (!rn.classRestriction.empty() && tid.heroClass != HeroClass::None &&
                                    rn.classRestriction != HeroClassKey(tid.heroClass)) continue;
                                if ((canAffordCost(th, rn.materialCost, 0) || canAffordCost(mainHero, rn.materialCost, 0)) &&
                                    playerGold_[pi] < rn.goldCost) {
                                    return true;
                                }
                            }
                        }
                    }
                }
            }
            return false;
        };

        // 1) First apply any enchants already affordable, then gems.
        runEnchantPass();
        runGemPass();

        // 2) If party still needs enchants/gems, salvage excess gear into materials FIRST
        //    (or sell 1 item if materials are already ready and only gold is short),
        //    always giving ENCHANTS first priority on materials before socketing gems!
        if (partyNeedsEnchantOrGemWork(player)) {
            const auto refs = buildPartyRefs();
            int32_t processed = 0;
            for (EntityHandle ph : orderedParty) {
                if (processed >= 12 || !partyNeedsEnchantOrGemWork(player)) break;
                entt::entity pe = resolveEntity(ph);
                if (pe == entt::null) continue;
                const float d = Vec2::distance(registry_.get<TransformComp>(pe).pos,
                                               registry_.get<TransformComp>(resolveEntity(nearEnch)).pos);
                if (d > registry_.get<EnchanterComp>(resolveEntity(nearEnch)).interactRange) continue;
                for (int32_t sIdx : findSalvageCandidates(ph, refs)) {
                    if (processed >= 12 || !partyNeedsEnchantOrGemWork(player)) break;
                    if (balanceConfig().heroAiAutoSellUnusable && onlyShortOnGoldForEnchantOrGem()) {
                        auto& pinv = registry_.get<InventoryComp>(pe);
                        auto& bslot = pinv.slots[static_cast<std::size_t>(sIdx)];
                        if (bslot.has_value()) {
                            const auto* bip = bakedDb_.getItemById(ProtoId(bslot->itemId));
                            const int32_t refundGold = bip ? std::max(10, bip->goldCost / 2) * std::max(1, bslot->stackCount) : 25;
                            applyItemModifiers(pe, *bslot, false);
                            bslot.reset();
                            playerGold_[pi] += refundGold;
                            didAnyWork = true;
                            ++processed;
                            runEnchantPass();
                            continue;
                        }
                    }
                    if (salvageInventoryItem(ph, nearEnch, sIdx)) {
                        ++processed;
                        didAnyWork = true;
                        runEnchantPass();
                    }
                }
            }
            // After all affordable enchants are applied, spend remaining materials on gems!
            runGemPass();
        }

        if (didAnyWork) {
            heroAutoAICalmTicks_[pi] = 0;
            return true;
        }
        return false;
    }

    // Not currently within range of an Enchanter NPC: check if there is actionable work worth walking over for.
    bool hasActionableWork = false;
    for (EntityHandle th : orderedParty) {
        entt::entity te = resolveEntity(th);
        if (te == entt::null || !registry_.all_of<EquipmentComp>(te)) continue;
        for (int32_t si = 0; si < static_cast<int32_t>(EquipmentComp::kSlotCount); ++si) {
            std::string dummyId;
            EntityHandle dummyPayer = kInvalidEntity;
            bool dummyBag = false;
            if (findBestEnchantForSlot(th, si, dummyId, dummyPayer) ||
                findBestGemForSlot(th, si, dummyId, dummyPayer, dummyBag)) {
                hasActionableWork = true;
                break;
            }
        }
        if (hasActionableWork) break;
    }
    if (!hasActionableWork && partyNeedsEnchantOrGemWork(player)) {
        const auto refs = buildPartyRefs();
        if (!findSalvageCandidates(mainHero, refs).empty()) {
            hasActionableWork = true;
        }
    }
    if (!hasActionableWork) return false;

    // Walk toward the nearest reachable friendly Enchanter NPC.
    const EnchNpcRef* bestNpc = nullptr;
    float bestDist = 1e30f;
    Vec2 bestGoal{};
    for (const auto& er : enchanters) {
        const float d = Vec2::distance(mainPos, er.pos);
        if (d >= bestDist) continue;
        Vec2 toNpc = er.pos - mainPos;
        Vec2 goal = er.pos;
        if (d > 1e-3f) {
            const float stopDist = std::clamp(er.interactRange * 0.65f, 1.5f, std::max(1.5f, er.interactRange - 1.5f));
            goal = er.pos - (toNpc / d) * std::min(d * 0.5f, stopDist);
        }
        goal.x = std::clamp(goal.x, 1.0f, terrain_.worldWidth() - 1.0f);
        goal.y = std::clamp(goal.y, 1.0f, terrain_.worldHeight() - 1.0f);
        goal = terrain_.findNearestWalkable(goal, 4, nullptr, mid.movementType);
        if (Vec2::distance(mainPos, goal) > 0.6f && findUnitPath(mainPos, goal, false, mid.movementType).empty()) {
            continue;
        }
        bestDist = d;
        bestNpc = &er;
        bestGoal = goal;
    }
    if (!bestNpc) return false;

    auto& ord = registry_.get<OrderComp>(me);
    const bool heading = (ord.kind == OrderKind::Move) && Vec2::distanceSq(ord.goal, bestGoal) < 2.25f;
    if (!heading) orderMoveTo(mainHero, bestGoal.x, bestGoal.y);
    heroAutoAICalmTicks_[pi] = 0;
    return true;
}

// Auto-drink health / mana consumables when low.
void SimWorld::autoUseHeroItems(EntityHandle h) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    auto* inv = registry_.try_get<InventoryComp>(e);
    if (!inv) return;
    // v48: 共享喝药冷却期间直接跳过（避免每帧重试刷出"物品冷却中"飘字）。
    if (const auto* itemCd = registry_.try_get<ItemUseCooldownComp>(e); itemCd && itemCd->remainingTicks > 0) return;
    const auto& st = registry_.get<StatsComp>(e);
    const float maxHp = std::max(1.0f, static_cast<float>(st.maxHp.value()));
    const float maxMana = std::max(1.0f, static_cast<float>(st.maxMana.value()));
    const float hpThresh = std::clamp(balanceConfig().heroAiHealPotionHpRatio, 0.05f, 0.95f);
    const float manaThresh = std::clamp(balanceConfig().heroAiManaPotionRatio, 0.05f, 0.95f);
    const bool lowHp = st.hp / maxHp < hpThresh;
    // 药水恢复的是各职业的主资源（法力/怒气/能量/集中值）；非法力职业仅战斗中才补，避免脱战白喝。
    const bool lowMana = st.mana / maxMana < manaThresh &&
                         (st.resourceType == ResourceType::Mana || st.isInCombat(tick_));
    if (!lowHp && !lowMana) return;

    for (std::size_t i = 0; i < inv->slots.size(); ++i) {
        if (!inv->slots[i].has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(inv->slots[i]->itemId));
        if (!ip || ip->itemKind != "consumable") continue;
        if (lowHp && (ip->healOnUse > 0.0f || ip->healPctOnUse > 0.0f)) {
            useItemSlot(h, static_cast<int32_t>(i));
            return;
        }
        if (lowMana && (ip->manaOnUse > 0.0f || ip->manaPctOnUse > 0.0f)) {
            useItemSlot(h, static_cast<int32_t>(i));
            return;
        }
    }
}

// Smart party-aware ability casting: prioritizes interrupts, party heals, shields, dispels,
// taunts, party buffs, and offensive rotation within range and resource constraints.
// Auto repair equipped gear while out of combat (both global HeroAutoAI and party companion AI).
bool SimWorld::autoRepairHeroEquipment(EntityHandle h) {
    if (!balanceConfig().heroAiAutoRepair) return false;
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isHero || id.owner <= 0 || id.owner >= 8) return false;
    const auto* eq = registry_.try_get<EquipmentComp>(e);
    const auto* st = registry_.try_get<StatsComp>(e);
    if (!eq || !st || st->isInCombat(tick_)) return false;
    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) return false;
    // Skip if hostiles are still in close proximity even if out-of-combat timer just reset.
    const Vec2 selfPos = registry_.get<TransformComp>(e).pos;
    for (EntityHandle uh : spatialGrid_.queryRadius(selfPos, 10.0f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(id.owner, uid.owner)) continue;
        return false;
    }

    bool needsRepair = false;
    for (const auto& slot : eq->slots) {
        if (!slot.has_value()) continue;
        const auto* ip = bakedDb_.getItemById(ProtoId(slot->item.itemId));
        if (!ip || ip->maxDurability <= 0) continue;
        const int32_t cur = slot->item.durability < 0 ? ip->maxDurability
                                                      : std::clamp(slot->item.durability, 0, ip->maxDurability);
        if (cur <= 0 || cur * 100 <= ip->maxDurability * 80) {
            needsRepair = true;
            break;
        }
    }
    if (!needsRepair) return false;

    const int32_t cost = repairEquipmentCost(h);
    if (cost <= 0) return false;
    auto& lastRepair = lastAutoRepairTick_[static_cast<std::size_t>(id.owner)];
    if (playerGold_[static_cast<std::size_t>(id.owner)] < cost) {
        if (lastRepair == 0 || tick_ - lastRepair >= static_cast<uint64_t>(30 * kFixedTickHz)) {
            lastRepair = tick_;
            const Vec2 pos = registry_.get<TransformComp>(e).pos;
            showFloatingText(std::format("自动修理暂缓：金币不足（需要 {} 金，可击杀怪物或出售装备筹集）", cost), pos.x, pos.y);
        }
        return false;
    }
    if (repairEquipment(h)) {
        lastRepair = tick_;
        return true;
    }
    return false;
}

void SimWorld::autoCastHeroAbilities(EntityHandle h, entt::entity e, EntityHandle targetUnit, Vec2 targetPos, float dist) {
    auto* book = registry_.try_get<AbilityBookComp>(e);
    if (!book || book->slots.empty()) return;
    auto& st = registry_.get<StatsComp>(e);
    const auto& bl = registry_.get<BuffListComp>(e);
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (bl.isPolymorphed() || bl.isStunned() || bl.isSilenced()) return;
    if (const auto* ch = registry_.try_get<ChannelingComp>(e); ch && ch->active) return;

    const Vec2 selfPos = registry_.get<TransformComp>(e).pos;
    const float selfHpRatio = st.hp / std::max(1.0f, static_cast<float>(st.maxHp.value()));
    const float selfManaRatio = (st.resourceType == ResourceType::Mana)
        ? (st.mana / std::max(1.0f, static_cast<float>(st.maxMana.value())))
        : 1.0f;
    const CompanionRole role = heroSpecRole(e);
    const bool isTank = (role == CompanionRole::Tank);
    const bool isHealerRole = (role == CompanionRole::Healer);
    const bool isBackline = (role == CompanionRole::Healer || role == CompanionRole::RangedDps);

    // Inspect target state (if we have a live hostile target).
    const bool hasEnemyTarget = targetUnit.valid() && isUnitAlive(targetUnit);
    bool targetCastInterruptible = false;
    float targetHpRatio = 1.0f;
    if (hasEnemyTarget) {
        if (entt::entity te = resolveEntity(targetUnit); te != entt::null) {
            const auto& tst = registry_.get<StatsComp>(te);
            targetHpRatio = tst.hp / std::max(1.0f, static_cast<float>(tst.maxHp.value()));
            if (const auto* tch = registry_.try_get<ChannelingComp>(te); tch && tch->active && tch->interruptible) {
                targetCastInterruptible = true;
            }
        }
    }

    // Gather party heroes once for heals, dispels, and party support decisions.
    struct PartyMemberInfo {
        EntityHandle handle;
        Vec2 pos;
        float hpRatio = 1.0f;
        float distFromCaster = 0.0f;
        CompanionRole role = CompanionRole::MeleeDps;
        const BuffListComp* buffs = nullptr;
    };
    std::vector<PartyMemberInfo> party;
    for (EntityHandle ph : liveHandlesSnapshot()) {
        entt::entity pe = resolveEntity(ph);
        if (pe == entt::null) continue;
        const auto& pid = registry_.get<UnitIdentityComp>(pe);
        if (pid.dead || !pid.isHero) continue;
        if (pid.owner != id.owner && !alliance_.isAlly(id.owner, pid.owner)) continue;
        const auto& pst = registry_.get<StatsComp>(pe);
        const Vec2 ppos = registry_.get<TransformComp>(pe).pos;
        party.push_back({
            ph,
            ppos,
            pst.hp / std::max(1.0f, static_cast<float>(pst.maxHp.value())),
            Vec2::distance(selfPos, ppos),
            [&]() -> CompanionRole { entt::entity pse = resolveEntity(ph); return pse != entt::null ? heroSpecRole(pse) : CompanionRoleForClass(pid.heroClass); }(),
            &registry_.get<BuffListComp>(pe)
        });
    }
    // Healer awareness: lowest HP among nearby party heroes (within 20m), for heal-first behavior.
    float nearbyMinAllyHp = 1.0f;
    for (const auto& pm : party) {
        if (pm.distFromCaster <= 20.0f) nearbyMinAllyHp = std::min(nearbyMinAllyHp, pm.hpRatio);
    }
    const bool healerHasWork = isHealerRole && nearbyMinAllyHp < 0.86f;

    // Local enemy awareness for tank taunt/AoE and backline self-peel/escape.
    float closestEnemyDist = 1e9f;
    Vec2 closestEnemyPos = selfPos;
    int32_t enemiesInMelee = 0;
    int32_t looseEnemiesInTaunt = 0;
    int32_t untauntedInTaunt = 0;
    for (EntityHandle uh : spatialGrid_.queryRadius(selfPos, 10.5f, -1)) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure || !alliance_.isEnemy(id.owner, uid.owner)) continue;
        const Vec2 up = registry_.get<TransformComp>(ue).pos;
        const float d = Vec2::distance(selfPos, up);
        if (d < closestEnemyDist) {
            closestEnemyDist = d;
            closestEnemyPos = up;
        }
        if (d <= 5.5f) ++enemiesInMelee;
        if (d <= 6.2f) {
            const auto& ubl = registry_.get<BuffListComp>(ue);
            if (ubl.tauntTarget() != h) ++untauntedInTaunt;
            EntityHandle aggroTgt = registry_.get<CombatComp>(ue).currentTarget;
            if (!aggroTgt.valid()) {
                if (const auto* uai = registry_.try_get<MonsterAIComp>(ue)) aggroTgt = uai->primaryThreatTarget;
            }
            if (aggroTgt.valid() && aggroTgt != h) {
                if (entt::entity ae = resolveEntity(aggroTgt); ae != entt::null) {
                    const auto& aid = registry_.get<UnitIdentityComp>(ae);
                    if (aid.owner == id.owner && (!aid.isHero || [&]() { entt::entity ase = resolveEntity(aggroTgt); return ase != entt::null ? heroSpecRole(ase) : CompanionRole::Tank; }() != CompanionRole::Tank)) {
                        ++looseEnemiesInTaunt;
                    }
                }
            }
        }
    }

    struct CastCandidate {
        float priority = 0.0f;
        int32_t slotIdx = -1;
        Vec2 castPos{};
        EntityHandle castTarget = kInvalidEntity;
    };
    std::vector<CastCandidate> candidates;
    candidates.reserve(book->slots.size());

    for (int32_t si = 0; si < static_cast<int32_t>(book->slots.size()); ++si) {
        const auto& slot = book->slots[static_cast<std::size_t>(si)];
        if (slot.cooldownTicks > 0) continue;
        const auto* ab = bakedDb_.getAbilityById(ProtoId(slot.abilityId));
        if (!ab || ab->isPassive || ab->isAura) continue;
        if (ab->spellEffect == "hearthstone") continue;
        if (IsStanceOrFormToggle(*ab)) {
            // Tank AI maintains Defensive Stance; DPS warriors maintain Berserker Stance.
            // Hunters maintain Aspect of the Hawk, Feral Druids Cat Form, Paladins Seal of Righteousness.
            bool wantToggle = false;
            float prioT = 875.0f;
            if (ab->idStr == "ability.warrior.defensive_stance" && isTank) {
                wantToggle = true;
            } else if (ab->idStr == "ability.warrior.berserker_stance" && !isTank && id.heroClass == HeroClass::Warrior) {
                wantToggle = true;
            } else if (ab->idStr == "ability.hunter.aspect_hawk" && role == CompanionRole::RangedDps) {
                wantToggle = true;
            } else if (ab->idStr == "ability.druid.cat_form" && role == CompanionRole::MeleeDps) {
                wantToggle = true; prioT = 910.0f;
            } else if (ab->idStr == "ability.paladin.seal_righteousness" && role != CompanionRole::Healer) {
                wantToggle = true;
            }
            if (wantToggle && !HasActiveBuffId(bl, ab->applyBuffId)) {
                const float manaCost = ab->manaCostAtLevel(slot.level);
                if (st.mana >= manaCost) candidates.push_back({prioT, si, selfPos});
            }
            continue;
        }
        if (ab->triggersGcd && st.gcdTicks > 0) continue;
        if (st.isSchoolLocked(ab->damageSchool)) continue;
        if (st.resourceType == ResourceType::Energy && ab->comboDelta < 0) {
            // Require real combo-point investment: 4+ CP for standard finishers (3+ to execute low-HP targets)
            // instead of dumping 1-CP finishers off cooldown.
            const float tgtHpR = [&]() {
                entt::entity te = resolveEntity(targetUnit);
                if (te == entt::null) return 1.0f;
                const auto& ts = registry_.get<StatsComp>(te);
                return ts.hp / std::max(1.0f, static_cast<float>(ts.maxHp.value()));
            }();
            const int32_t minCp = (tgtHpR <= 0.35f) ? 3 : 4;
            if (st.comboPoints < minCp) continue;
        }
        if (ab->idStr == "ability.warlock.soul_fire" && st.soulShards <= 0) continue;

        const TalentAbilityMods tmods = computeTalentAbilityMods(e, slot.abilityId);
        const float manaCost = ab->manaCostAtLevel(slot.level) * tmods.manaMult;
        if (st.mana < manaCost) continue;
        const float effRange = ab->castRange * tmods.rangeMult;
        const float effRadius = ab->aoeRadius * tmods.radiusMult;

        const bool selfCast = (ab->targetType == "self");
        const float healAmt = ab->healAtLevel(slot.level);
        const float dmgAmt = ab->damageAtLevel(slot.level);
        const bool isHeal = (ab->hitsAllies && healAmt > 0.0f) ||
                            (healAmt > 0.0f && dmgAmt <= 0.0f) ||
                            ab->spellEffect == "zone_hot";

        // 1. Active interrupt against interruptible enemy cast (off-GCD interrupts fire immediately!)
        if (ab->spellEffect == "interrupt") {
            if (!hasEnemyTarget || !targetCastInterruptible) continue;
            if (ab->minRange > 0.01f && dist < ab->minRange) continue;
            if (dist > std::max(1.5f, effRange)) continue;
            candidates.push_back({950.0f, si, targetPos});
            continue;
        }

        // 2. Party / self heals (checked even out of combat so healers top off injured teammates)
        if (isHeal) {
            const float reach = selfCast ? std::max(1.5f, effRadius) : std::max(1.5f, effRange);
            const PartyMemberInfo* hurtAlly = nullptr;
            for (const auto& pm : party) {
                if (pm.distFromCaster > reach) continue;
                if (selfCast && effRadius <= 0.1f && pm.handle != h) continue;
                if (!hurtAlly || pm.hpRatio < hurtAlly->hpRatio) hurtAlly = &pm;
            }
            const float cdSec = ab->cooldownAtLevel(slot.level);
            const float threshold = isHealerRole ? (cdSec >= 14.0f ? 0.78f : 0.86f)
                                                 : (cdSec >= 14.0f ? 0.62f : 0.80f);
            if (!hurtAlly || hurtAlly->hpRatio > threshold) continue;
            const Vec2 posToUse = selfCast ? selfPos : hurtAlly->pos;
            const float urgency = (hurtAlly->hpRatio < 0.45f) ? 140.0f : (hurtAlly->hpRatio < 0.60f ? 60.0f : 0.0f);
            const float prio = (isHealerRole ? 860.0f : 720.0f) + urgency + 240.0f * (1.0f - hurtAlly->hpRatio);
            candidates.push_back({prio, si, posToUse, hurtAlly->handle});
            continue;
        }

        // 2b. Healer party shields (Power Word: Shield / Barrier): protect injured/unshielded allies first.
        if (isHealerRole && (ab->spellEffect == "shield" || ab->shieldAmount > 0.0f)) {
            const float reach = effRange > 1.5f ? effRange : 14.0f;
            const PartyMemberInfo* bestAlly = nullptr;
            for (const auto& pm : party) {
                if (pm.distFromCaster > reach) continue;
                if (pm.buffs && pm.buffs->totalShield() > 10.0f) continue;
                if (ab->applyBuffId && HasActiveBuffId(*pm.buffs, ab->applyBuffId)) continue;
                if (!bestAlly || pm.hpRatio < bestAlly->hpRatio) bestAlly = &pm;
            }
            if (bestAlly && bestAlly->hpRatio <= 0.92f) {
                const float prio = 900.0f + 260.0f * (1.0f - bestAlly->hpRatio);
                candidates.push_back({prio, si, bestAlly->pos, bestAlly->handle});
                continue;
            }
            // Self shield when personally threatened and not already shielded.
            if ((selfHpRatio < 0.80f || closestEnemyDist < 4.5f) && bl.totalShield() <= 10.0f) {
                candidates.push_back({820.0f, si, selfPos, h});
            }
            continue;
        }

        // 3. Dispel harmful debuffs from allies (e.g., Priest Dispel Magic / Rogue Cloak of Shadows)
        // Exclude Paladin Divine Shield so it falls through to the <=30% HP emergency invulnerability branch.
        if (ab->spellEffect == "cloak_dispel" && ab->idStr != "ability.paladin.divine_shield") {
            const bool needCloak = HasHarmfulDispellableBuff(bl, 0) || (hasEnemyTarget && selfHpRatio < 0.45f);
            if (!needCloak) continue;
            candidates.push_back({620.0f, si, selfPos});
            continue;
        }
        if (ab->spellEffect == "dispel") {
            const float reach = std::max(2.0f, effRange);
            const PartyMemberInfo* debuffed = nullptr;
            for (const auto& pm : party) {
                if (pm.distFromCaster > reach || !pm.buffs) continue;
                if (HasHarmfulDispellableBuff(*pm.buffs, ab->dispelMask)) {
                    debuffed = &pm;
                    break;
                }
            }
            if (!debuffed) continue;
            candidates.push_back({590.0f, si, debuffed->pos});
            continue;
        }

        // 4. Resource regeneration cooldowns (e.g. Mage Evocation, Warlock Life Tap)
        if (ab->spellEffect == "life_tap") {
            if (selfManaRatio > 0.45f || selfHpRatio < 0.45f) continue;
            candidates.push_back({545.0f, si, selfPos});
            continue;
        }
        if (ab->resourceGenerate > 1.0f && dmgAmt <= 0.0f && !ab->applyBuffId) {
            if (selfManaRatio > 0.45f) continue;
            candidates.push_back({540.0f, si, selfPos});
            continue;
        }

        // 4.7 Shaman totems: drop one totem per element once in combat, refreshing when it expires.
        if (ab->spellEffect == "totem") {
            if (!hasEnemyTarget || dist > 20.0f) continue;
            bool totemUp = false;
            for (EntityHandle th : liveHandlesSnapshot()) {
                entt::entity tte = resolveEntity(th);
                if (tte == entt::null) continue;
                const auto* tc = registry_.try_get<TotemComp>(tte);
                if (tc && tc->ownerHero == h && tc->sourceAbilityId == ab->idStr) { totemUp = true; break; }
            }
            if (totemUp) continue;
            candidates.push_back({330.0f, si, selfPos});
            continue;
        }

        // 4.5 Role-aware mobility & knockback skills (Charge/Shadowstep, Blink/Disengage, Thunder Clap/Psychic Scream/Typhoon)
        if (ab->spellEffect == "blink") {
            const bool isGapCloser = (ab->idStr == "ability.class.charge" || ab->idStr == "ability.class.shadowstep");
            if (isGapCloser) {
                if (!hasEnemyTarget || isBackline) continue;
                if (dist < 2.8f || dist > std::max(3.5f, effRange)) continue;
                if (!hasCombatLineOfSight(selfPos, targetPos, id.movementType)) continue;
                candidates.push_back({isTank ? 480.0f : 330.0f, si, targetPos});
            } else if (isBackline && id.isCompanion) {
                // Defensive escape blink/disengage ONLY when an enemy crowds into melee range!
                if (closestEnemyDist >= 3.6f) continue;
                const float fleeDist = std::clamp(effRange * 0.72f, 4.5f, 7.5f);
                const Vec2 safePt = findSafeFleePoint(selfPos, closestEnemyPos, fleeDist);
                if (Vec2::distance(safePt, closestEnemyPos) <= closestEnemyDist + 1.2f) continue;
                candidates.push_back({760.0f, si, safePt});
            }
            continue;
        }
        if (ab->spellEffect == "dash_knockback" || ab->idStr == "ability.wow.thunder_clap") {
            const float reach = std::max(2.0f, effRadius);
            if (closestEnemyDist > reach) continue;
            if (isBackline) {
                // Backline peel (Psychic Scream / Typhoon): push enemies off ranged/healer immediately!
                if (closestEnemyDist > std::min(4.6f, reach)) continue;
                candidates.push_back({840.0f, si, selfPos});
            } else if (isTank) {
                // Tank AoE slow & aggro gather (Thunder Clap / War Stomp)
                candidates.push_back({enemiesInMelee >= 2 ? 440.0f : 310.0f, si, selfPos});
            } else {
                candidates.push_back({260.0f, si, selfPos});
            }
            continue;
        }

        // Remaining abilities require an active hostile target.
        if (!hasEnemyTarget) continue;

        // 5. Defensive shields & survival cooldowns
        if (!isHealerRole && (ab->spellEffect == "shield" || ab->shieldAmount > 0.0f)) {
            const bool tankDanger = isTank && (selfHpRatio < 0.70f || enemiesInMelee >= 3);
            const bool backlineDanger = isBackline && (selfHpRatio < 0.80f || closestEnemyDist < 4.5f);
            if (!tankDanger && !backlineDanger && selfHpRatio > 0.72f) continue;
            if (bl.totalShield() > 10.0f) continue;
            candidates.push_back({560.0f + 120.0f * (1.0f - selfHpRatio), si, selfPos});
            continue;
        }
        if (ab->idStr == "ability.wow.ice_block" || ab->idStr == "ability.paladin.divine_shield") {
            if (selfHpRatio > 0.30f || bl.isInvulnerable()) continue;
            candidates.push_back({650.0f, si, selfPos});
            continue;
        }
        // Avoid wasting break-on-damage CC (Polymorph / Fear) during pure DPS rotations; save for emergency peel
        if (ab->spellEffect == "polymorph" || ab->idStr == "ability.warlock.fear") {
            if (!isBackline || closestEnemyDist > 3.6f || enemiesInMelee < 2) continue;
            candidates.push_back({600.0f, si, closestEnemyPos});
            continue;
        }
        // Holy Nova: acts as emergency party heal or melee AoE burst
        if (ab->spellEffect == "holy_nova") {
            if (isHealerRole && nearbyMinAllyHp < 0.80f) {
                candidates.push_back({835.0f, si, selfPos});
                continue;
            }
            if (closestEnemyDist > effRadius) continue;
            candidates.push_back({245.0f, si, selfPos});
            continue;
        }

        // 6. Taunt: pull nearby mobs off party members (both self AoE taunt and targeted Avenger's Shield taunt)
        if (ab->spellEffect == "taunt" || ab->applyBuffStr == "buff.base.taunt") {
            const float reach = selfCast ? std::max(2.0f, effRadius) : std::max(2.0f, effRange);
            if (isTank) {
                // Also count loose enemies (especially bosses attacking non-tanks) within the actual taunt skill radius,
                // not just a hardcoded 6.2m ring — previously taunt spells never fired on a boss standing 6.3~reach m away.
                int32_t tauntRangeLoose = 0;
                int32_t tauntRangeUntaunted = 0;
                int32_t bossLooseOnNonTank = 0;
                for (EntityHandle uh : spatialGrid_.queryRadius(selfPos, reach + 0.5f, -1)) {
                    entt::entity ue = resolveEntity(uh);
                    if (ue == entt::null) continue;
                    const auto& uid2 = registry_.get<UnitIdentityComp>(ue);
                    if (uid2.dead || uid2.isStructure || !alliance_.isEnemy(id.owner, uid2.owner)) continue;
                    if (registry_.get<BuffListComp>(ue).tauntTarget() == h) continue;
                    ++tauntRangeUntaunted;
                    if (Vec2::distance(selfPos, registry_.get<TransformComp>(ue).pos) > reach) continue;
                    EntityHandle aggroTgt = registry_.get<CombatComp>(ue).currentTarget;
                    if (!aggroTgt.valid()) {
                        if (const auto* uai = registry_.try_get<MonsterAIComp>(ue)) aggroTgt = uai->primaryThreatTarget;
                    }
                    if (aggroTgt.valid() && aggroTgt != h) {
                        if (entt::entity ae = resolveEntity(aggroTgt); ae != entt::null) {
                            const auto& aid = registry_.get<UnitIdentityComp>(ae);
                            if (aid.owner == id.owner && (!aid.isHero || [&]() { entt::entity ase = resolveEntity(aggroTgt); return ase != entt::null ? heroSpecRole(ase) : CompanionRole::Tank; }() != CompanionRole::Tank)) {
                                ++tauntRangeLoose;
                                if (isBossImmuneToCc(ue)) ++bossLooseOnNonTank;
                            }
                        }
                    }
                }
                if (tauntRangeLoose <= 0 && untauntedInTaunt <= 0 && tauntRangeUntaunted <= 0) continue;
                float prio = (tauntRangeLoose > 0) ? 905.0f : (enemiesInMelee >= 2 ? 620.0f : 430.0f);
                if (bossLooseOnNonTank > 0) prio = 980.0f; // Boss hitting a non-tank: taunt immediately above all DPS rotation
                candidates.push_back({prio, si, selfCast ? selfPos : targetPos});
            } else {
                if (HasActiveBuffId(bl, ab->applyBuffId)) continue;
                candidates.push_back({470.0f, si, selfCast ? selfPos : targetPos});
            }
            continue;
        }

        // 7. Party buffs & summons (Bloodlust, Avenging Wings, Bestial Wrath, Summon Elemental/Wolves/Treants)
        if (ab->spellEffect == "summon") {
            if (dist > 13.0f) continue;
            candidates.push_back({360.0f, si, selfPos});
            continue;
        }
        if (ab->hitsAllies && dmgAmt <= 0.0f) {
            if (dist > 13.0f) continue;
            if (HasActiveBuffId(bl, ab->applyBuffId)) continue;
            if (ab->applyBuffStr == "buff.base.stealth" && selfHpRatio > 0.35f) continue; // save Vanish for danger
            candidates.push_back({350.0f, si, selfPos});
            continue;
        }

        // 8. Offensive abilities: enforce range / dead-zone / AoE reach
        // Healers prioritize healing: do not cast pure damage spells while nearby allies need healing
        // or when mana should be conserved for incoming heals.
        if (isHealerRole && (healerHasWork || (nearbyMinAllyHp < 0.95f && selfManaRatio < 0.40f)) &&
            dmgAmt > 0.0f && ab->spellEffect != "interrupt" && ab->spellEffect != "dispel") {
            // Keep instant knockback/peel only when enemies crowd into melee range.
            const bool peelOnly = (ab->spellEffect == "dash_knockback") && closestEnemyDist < 3.8f;
            if (!peelOnly) continue;
        }
        // Backline companions avoid starting long cast-time offensive spells while a melee threat is crowding them
        // if an instant peel/escape is ready; classes without peel (e.g. Warlock) still fire short casts (< 1.1s).
        if (isBackline && id.isCompanion && ab->castTimeSec > 0.01f && closestEnemyDist < 4.2f) {
            bool hasPeelCandidate = false;
            for (const auto& c : candidates) {
                if (c.priority >= 600.0f) { hasPeelCandidate = true; break; }
            }
            if (hasPeelCandidate || ab->castTimeSec > 1.05f) continue;
        }
        if (selfCast && dist > effRadius + 1.5f) continue;
        if (ab->minRange > 0.01f && dist < ab->minRange) continue;
        if (ab->targetType == "cone" && dist > effRadius + 1.0f) continue;
        if (!selfCast && ab->targetType != "cone" && dist > std::max(0.5f, effRange)) continue;

        float prio = 220.0f - static_cast<float>(si) * 0.5f;
        const std::string_view specBranch = dominantTalentBranchView(e);
        // Warrior core melee strikes (Mortal Strike / Bloodthirst / Whirlwind / Shield Slam) take precedence over fillers.
        if (st.resourceType == ResourceType::Energy && ab->comboDelta < 0) {
            // Alternate Rupture bleed with Eviscerate finisher for Assassination/Combat
            if (ab->idStr == "ability.rogue.rupture") {
                entt::entity te = resolveEntity(targetUnit);
                const bool hasRupture = (te != entt::null && HasActiveBuffId(registry_.get<BuffListComp>(te), ab->applyBuffId));
                prio = hasRupture ? 160.0f : 490.0f;
            } else {
                prio = (targetHpRatio <= 0.35f) ? 505.0f : 470.0f; // spend banked 4-5 CP finisher promptly
            }
        } else if (ab->idStr == "ability.rogue.backstab") {
            prio = 340.0f; // high-value 2-CP generator
        } else if (ab->idStr == "ability.warlock.corruption" || ab->idStr == "ability.warlock.immolate" ||
                   ab->idStr == "ability.shaman.flame_shock" || ab->idStr == "ability.hunter.serpent_sting") {
            entt::entity te = resolveEntity(targetUnit);
            const bool hasDot = (te != entt::null && ab->applyBuffId && HasActiveBuffId(registry_.get<BuffListComp>(te), ab->applyBuffId));
            prio = hasDot ? 150.0f : 375.0f; // maintain core WoW DoTs cleanly without spamming refreshes
        } else if (ab->idStr == "ability.warlock.soul_fire" && st.soulShards > 0) {
            prio = 360.0f; // spend generated Soul Shard on Soul Fire nuke
        } else if (ab->idStr == "ability.wow.chaos_bolt") {
            prio = 355.0f; // Destruction Warlock signature single-target nuke
        } else if (ab->idStr == "ability.warlock.shadow_bolt") {
            prio = 305.0f; // Warlock core filler nuke
        } else if (ab->idStr == "ability.mage.fireball") {
            prio = (specBranch == "火焰") ? 355.0f : 275.0f;
        } else if (ab->idStr == "ability.mage.arcane_missiles") {
            prio = (specBranch == "奥术") ? 360.0f : 290.0f;
        } else if (ab->idStr == "ability.mage.cone_of_cold") {
            prio = (specBranch == "冰霜") ? 345.0f : 280.0f;
        } else if (ab->idStr == "ability.class.mind_blast") {
            prio = 360.0f; // Shadow Priest core nuke
        } else if (ab->idStr == "ability.priest.mind_flay") {
            prio = 310.0f; // Shadow Priest core filler
        } else if (ab->idStr == "ability.warrior.bloodthirst") {
            prio = (specBranch == "狂怒") ? 430.0f : 360.0f;
        } else if (ab->idStr == "ability.warrior.shield_slam") {
            prio = isTank ? 450.0f : 250.0f;
        } else if (ab->idStr == "ability.wow.mortal_strike" || ab->idStr == "ability.wow.whirlwind" ||
            (ab->idStr == "ability.class.whirlwind" && id.heroClass == HeroClass::Warrior)) {
            prio = (ab->idStr == "ability.wow.mortal_strike") ? 420.0f : 385.0f;
        } else if (ab->idStr == "ability.talent.wake_of_ashes") {
            prio = 365.0f; // Retribution Paladin signature burst nuke
        } else if (ab->idStr == "ability.paladin.crusader_strike") {
            prio = 355.0f; // Retribution Paladin core short-CD melee strike
        } else if (ab->idStr == "ability.wow.divine_storm") {
            prio = 345.0f; // Retribution Paladin core melee AoE strike
        } else if (ab->idStr == "ability.class.consecration") {
            prio = isTank ? 410.0f : 315.0f;
        } else if (ab->idStr == "ability.paladin.exorcism") {
            prio = 310.0f;
        } else if (ab->idStr == "ability.class.judgement") {
            prio = 330.0f; // Paladin Judgement (kept below Divine Storm / Crusader Strike so short CD doesn't starve them)
        } else if (ab->idStr == "ability.wow.hammer_of_justice") {
            prio = 290.0f;
        } else if (ab->idStr == "ability.druid.shred") {
            prio = (specBranch == "野性") ? 420.0f : 210.0f;
        } else if (ab->idStr == "ability.druid.swipe") {
            prio = (specBranch == "野性") ? 360.0f : 200.0f;
        } else if (ab->idStr == "ability.druid.wrath") {
            prio = (specBranch == "平衡") ? 350.0f : 240.0f;
        } else if (ab->idStr == "ability.shaman.stormstrike") {
            prio = (specBranch == "增强") ? 420.0f : 240.0f;
        } else if (ab->idStr == "ability.shaman.lightning_bolt") {
            prio = (specBranch == "元素") ? 350.0f : 265.0f;
        } else if (ab->idStr == "ability.hunter.aimed_shot") {
            prio = 365.0f; // Hunter core high-damage shot
        } else if (ab->idStr == "ability.hunter.arcane_shot") {
            prio = 330.0f;
        } else if (ab->idStr == "ability.hunter.steady_shot") {
            prio = (selfManaRatio < 0.45f) ? 355.0f : 235.0f; // prioritize Focus generation when below 45% Focus
        } else if (ab->idStr == "ability.hunter.multi_shot" || ab->idStr == "ability.talent.rapid_volley") {
            // Prioritize Multi-Shot / Rapid Volley over single-target Aimed Shot & Serpent Sting when 2+ enemies cluster.
            int32_t clusterCount = 0;
            for (EntityHandle uh : spatialGrid_.queryRadius(targetPos, std::max(4.5f, effRadius), -1)) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null) continue;
                const auto& uid2 = registry_.get<UnitIdentityComp>(ue);
                if (!uid2.dead && !uid2.isStructure && alliance_.isEnemy(id.owner, uid2.owner)) ++clusterCount;
            }
            if (clusterCount >= 2) {
                prio = (ab->idStr == "ability.hunter.multi_shot") ? 385.0f : 380.0f;
            }
        } else if ((ab->spellEffect == "execute" || ab->spellEffect == "execute_strike") && targetHpRatio <= 0.35f) {
            prio = 440.0f;
        } else if (ab->spellEffect == "meteor_summon") {
            prio = 310.0f;
        } else if (isBackline && (ab->spellEffect == "entangle" || ab->idStr == "ability.hunter.freezing_trap" ||
                                  ab->idStr == "ability.mage.frost_nova") &&
                   closestEnemyDist < 5.5f) {
            prio = 610.0f; // root/freeze approaching melee threats!
        }
        candidates.push_back({prio, si, selfCast ? selfPos : targetPos});
    }

    if (candidates.empty()) return;
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const CastCandidate& a, const CastCandidate& b) { return a.priority > b.priority; });
    for (const auto& c : candidates) {
        if (castAbilitySlotOnTarget(h, c.slotIdx, c.castTarget, c.castPos.x, c.castPos.y)) return;
    }
}

void SimWorld::autoStepCompanionHero(EntityHandle h, int32_t player, EntityHandle leader,
                                     int32_t slotIdx, int32_t totalCompanions) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead || !id.isCompanion) return;

    auto* prog = registry_.try_get<HeroProgressComp>(e);
    if (prog) {
        prog->companionTauntCooldownTicks = std::max(0, prog->companionTauntCooldownTicks - kAutoAiThinkIntervalTicks);
        prog->companionKiteCooldownTicks = std::max(0, prog->companionKiteCooldownTicks - kAutoAiThinkIntervalTicks);
    }

    const Vec2 selfPos = registry_.get<TransformComp>(e).pos;
    const auto& cm = registry_.get<CombatComp>(e);
    const auto& st = registry_.get<StatsComp>(e);
    auto& ord = registry_.get<OrderComp>(e);
    const CompanionStance stance = id.companionStance;
    const CompanionRole role = heroSpecRole(e);
    const bool isTank = (role == CompanionRole::Tank);
    const bool isHealer = (role == CompanionRole::Healer);
    const bool isBackline = (role == CompanionRole::Healer || role == CompanionRole::RangedDps);

    // 1. Compute role-based formation anchor around the main hero:
    //    Tank leads in front (+2.6m), Melee flanks (+2.1m), Ranged stays mid-back (3.5m), Healer rear (4.2m).
    bool hasLeader = false;
    Vec2 leaderPos = selfPos;
    Vec2 formPos = selfPos;
    EntityHandle leaderTarget = kInvalidEntity;
    Vec2 frontAnchorPos = selfPos; // Party frontline (living tank if present, else main hero)
    bool hasPartyTank = false;

    const auto partyHeroes = getPartyHeroes(player);
    int32_t roleIdx = 0;
    int32_t roleTotal = 0;
    for (EntityHandle ph : partyHeroes) {
        entt::entity pe = resolveEntity(ph);
        if (pe == entt::null) continue;
        const auto& pid = registry_.get<UnitIdentityComp>(pe);
        if (pid.dead || !pid.isHero) continue;
        entt::entity pse = resolveEntity(ph); const CompanionRole pr = (pse != entt::null) ? heroSpecRole(pse) : CompanionRoleForClass(pid.heroClass);
        if (pid.isCompanion && pr == role) {
            if (ph == h) roleIdx = roleTotal;
            ++roleTotal;
        }
        if (ph != h && pr == CompanionRole::Tank && !hasPartyTank) {
            frontAnchorPos = registry_.get<TransformComp>(pe).pos;
            hasPartyTank = true;
        }
    }
    if (roleTotal <= 0) { roleIdx = slotIdx; roleTotal = std::max(1, totalCompanions); }

    if (leader.valid() && leader != h) {
        if (entt::entity le = resolveEntity(leader); le != entt::null && !registry_.get<UnitIdentityComp>(le).dead) {
            hasLeader = true;
            const auto& ltf = registry_.get<TransformComp>(le);
            leaderPos = ltf.pos;
            if (!hasPartyTank) frontAnchorPos = leaderPos;

            const float spread = (roleTotal > 1)
                ? (static_cast<float>(roleIdx) - 0.5f * static_cast<float>(roleTotal - 1)) * 0.72f
                : 0.0f;
            float formAngle = ltf.facing + kPi + spread;
            float formDist = 3.2f;
            if (isTank) {
                formAngle = ltf.facing + spread * 0.8f; // Vanguard in front of the main hero!
                formDist = 2.6f;
            } else if (role == CompanionRole::MeleeDps) {
                formAngle = ltf.facing + ((roleIdx % 2 == 0) ? 1.15f : -1.15f) + spread * 0.35f;
                formDist = 2.1f;
            } else if (role == CompanionRole::RangedDps) {
                formAngle = ltf.facing + kPi + spread + 0.25f;
                formDist = 3.5f;
            } else { // Healer
                formAngle = ltf.facing + kPi + spread - 0.25f;
                formDist = 4.2f;
            }
            Vec2 rawForm = leaderPos + Vec2{std::sin(formAngle) * formDist, std::cos(formAngle) * formDist};
            rawForm.x = std::clamp(rawForm.x, 1.0f, terrain_.worldWidth() - 1.0f);
            rawForm.y = std::clamp(rawForm.y, 1.0f, terrain_.worldHeight() - 1.0f);
            formPos = terrain_.findNearestWalkable(rawForm, 3, nullptr);

            const auto& lcm = registry_.get<CombatComp>(le);
            const auto& lord = registry_.get<OrderComp>(le);
            if (lord.kind == OrderKind::AttackUnit && lord.targetUnit.valid() && isUnitAlive(lord.targetUnit)) {
                leaderTarget = lord.targetUnit;
            } else if (lcm.currentTarget.valid() && isUnitAlive(lcm.currentTarget)) {
                leaderTarget = lcm.currentTarget;
            }
        }
    }

    // 2. Leash catch-up: never drift too far away from the main hero (unless Hold stance).
    if (hasLeader && stance != CompanionStance::Hold) {
        const float distLeader = Vec2::distance(selfPos, leaderPos);
        const float hardLeash = (stance == CompanionStance::Aggressive) ? 20.0f : 15.0f;
        if (distLeader > hardLeash) {
            const bool heading = (ord.kind == OrderKind::Move) && Vec2::distanceSq(ord.goal, formPos) < 4.0f;
            if (!heading) orderMoveTo(h, formPos.x, formPos.y);
            autoCastHeroAbilities(h, e, kInvalidEntity, selfPos, 0.0f);
            return;
        }
    }

    // 3. Scan nearby hostile threats around both the party and self.
    auto isValidHostile = [&](EntityHandle uh, Vec2& outPos) -> bool {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) return false;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure) return false;
        if (!alliance_.isEnemy(player, uid.owner)) return false;
        if (!isUnitVisibleTo(uh, player)) return false;
        if (const auto* uai = registry_.try_get<MonsterAIComp>(ue); uai && uai->state == AIState::ReturnLeash) {
            return false;
        }
        outPos = registry_.get<TransformComp>(ue).pos;
        return true;
    };

    const Vec2 scanCenter = (hasLeader && stance != CompanionStance::Hold) ? leaderPos : selfPos;
    const float scanRadius = (stance == CompanionStance::Aggressive) ? 19.0f
                           : (stance == CompanionStance::Hold)       ? std::max(cm.attackRange + 2.0f, 9.0f)
                                                                     : (isTank ? 19.0f : 13.0f);
    std::vector<EntityHandle> scannedHostiles;
    auto collectScan = [&](Vec2 center, float radius) {
        for (EntityHandle uh : spatialGrid_.queryRadius(center, radius, -1)) {
            Vec2 up;
            if (!isValidHostile(uh, up)) continue;
            if (std::find(scannedHostiles.begin(), scannedHostiles.end(), uh) == scannedHostiles.end()) {
                scannedHostiles.push_back(uh);
            }
        }
    };
    collectScan(scanCenter, scanRadius);
    if (Vec2::distanceSq(scanCenter, selfPos) > 1.0f) {
        collectScan(selfPos, 10.5f);
    }
    if (leaderTarget.valid()) {
        Vec2 lp;
        if (isValidHostile(leaderTarget, lp) &&
            std::find(scannedHostiles.begin(), scannedHostiles.end(), leaderTarget) == scannedHostiles.end()) {
            const float assistMax = (stance == CompanionStance::Aggressive) ? 21.0f : 16.0f;
            if (Vec2::distance(selfPos, lp) <= assistMax) scannedHostiles.push_back(leaderTarget);
        }
    }

    struct HostileInfo {
        EntityHandle handle;
        Vec2 pos;
        float distSelf = 0.0f;
        bool targetingNonTankAlly = false;
        int32_t allyTargetUrgency = 0; // 3=Healer, 2=RangedDps, 1=Main/Other
        bool tauntedBySelf = false;
    };
    std::vector<HostileInfo> hostiles;
    hostiles.reserve(scannedHostiles.size());

    EntityHandle closestEnemy = kInvalidEntity;
    Vec2 closestEnemyPos = selfPos;
    float closestEnemyDist = 1e9f;

    const HostileInfo* bestLooseMob = nullptr;
    int32_t enemiesInTauntRange = 0;
    int32_t untauntedInTauntRange = 0;
    bool anyLooseInTauntRange = false;

    for (EntityHandle uh : scannedHostiles) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const Vec2 up = registry_.get<TransformComp>(ue).pos;
        const float dSelf = Vec2::distance(selfPos, up);
        if (stance == CompanionStance::Hold && dSelf > std::max(cm.attackRange + 2.0f, 9.5f)) continue;

        HostileInfo hi;
        hi.handle = uh;
        hi.pos = up;
        hi.distSelf = dSelf;
        hi.tauntedBySelf = (registry_.get<BuffListComp>(ue).tauntTarget() == h);

        EntityHandle aggroTgt = registry_.get<CombatComp>(ue).currentTarget;
        if (!aggroTgt.valid()) {
            if (const auto* uai = registry_.try_get<MonsterAIComp>(ue)) aggroTgt = uai->primaryThreatTarget;
        }
        if (aggroTgt.valid() && aggroTgt != h) {
            if (entt::entity ae = resolveEntity(aggroTgt); ae != entt::null) {
                const auto& aid = registry_.get<UnitIdentityComp>(ae);
                if (!aid.dead && aid.owner == player) {
                    entt::entity ase = resolveEntity(aggroTgt); const CompanionRole aRole = aid.isHero ? ((ase != entt::null) ? heroSpecRole(ase) : CompanionRoleForClass(aid.heroClass)) : CompanionRole::MeleeDps;
                    if (!aid.isHero || aRole != CompanionRole::Tank) {
                        hi.targetingNonTankAlly = true;
                        hi.allyTargetUrgency = (aRole == CompanionRole::Healer) ? 3
                                             : (aRole == CompanionRole::RangedDps ? 2 : 1);
                    }
                }
            }
        }
        // 灰名怪（低于英雄 5 级，野外无经验）：除正在攻击我方外不作为目标。
        if (!dungeonState_.active) {
            const auto& uid = registry_.get<UnitIdentityComp>(ue);
            if (ComputeMonsterExpMultiplier(getHeroLevel(h), uid.unitLevel) <= 0.0f) {
                bool attackingParty = false;
                if (aggroTgt.valid()) {
                    if (entt::entity ae = resolveEntity(aggroTgt); ae != entt::null) {
                        const auto& aid = registry_.get<UnitIdentityComp>(ae);
                        attackingParty = !aid.dead && aid.owner == player;
                    }
                }
                if (!attackingParty) continue;
            }
        }
        if (dSelf < closestEnemyDist) {
            closestEnemyDist = dSelf;
            closestEnemy = uh;
            closestEnemyPos = up;
        }
        if (dSelf <= 6.2f) {
            ++enemiesInTauntRange;
            if (!hi.tauntedBySelf) ++untauntedInTauntRange;
            if (hi.targetingNonTankAlly) anyLooseInTauntRange = true;
        }
        hostiles.push_back(hi);
    }

    for (const auto& hi : hostiles) {
        if (!hi.targetingNonTankAlly) continue;
        if (!bestLooseMob ||
            hi.allyTargetUrgency > bestLooseMob->allyTargetUrgency ||
            (hi.allyTargetUrgency == bestLooseMob->allyTargetUrgency && hi.distSelf < bestLooseMob->distSelf)) {
            bestLooseMob = &hi;
        }
    }

    // 4. Backline Hazard Evasion (Ranged / Healer step out of enemy ground DoT pools immediately)
    auto isPointInEnemyHazard = [&](Vec2 p) -> bool {
        for (const auto& gz : groundZones_) {
            if (gz.isHealZone || gz.damagePerPulse <= 0.0f) continue;
            if (!alliance_.isEnemy(player, gz.casterOwner)) continue;
            if (Vec2::distance(p, gz.pos) <= gz.radius + 0.35f) return true;
        }
        return false;
    };

    if (isBackline && stance != CompanionStance::Hold) {
        const auto* ch = registry_.try_get<ChannelingComp>(e);
        if (!(ch && ch->active)) {
            for (const auto& gz : groundZones_) {
                if (gz.isHealZone || gz.damagePerPulse <= 0.0f) continue;
                if (!alliance_.isEnemy(player, gz.casterOwner)) continue;
                const Vec2 away = selfPos - gz.pos;
                const float d = away.length();
                if (d > gz.radius - 0.1f) continue;
                const Vec2 dir = (d > 0.05f) ? (away / d) : Vec2{1.0f, 0.0f};
                Vec2 safeExit = gz.pos + dir * (gz.radius + 1.6f);
                safeExit.x = std::clamp(safeExit.x, 1.0f, terrain_.worldWidth() - 1.0f);
                safeExit.y = std::clamp(safeExit.y, 1.0f, terrain_.worldHeight() - 1.0f);
                safeExit = terrain_.findNearestWalkable(safeExit, 4, nullptr);
                if (ord.kind != OrderKind::Move || Vec2::distanceSq(ord.goal, safeExit) > 1.0f) {
                    orderMoveTo(h, safeExit.x, safeExit.y);
                }
                autoCastHeroAbilities(h, e, closestEnemy, closestEnemyPos, closestEnemyDist);
                return;
            }
        }
    }

    // Helper: pick the safest walkable standoff point for Ranged / Healer companions.
    auto findSafeBacklinePoint = [&](Vec2 threatPos, float desiredDist, Vec2 anchorPos, Vec2 losTargetPos, bool checkLos) -> Vec2 {
        Vec2 away = (selfPos - threatPos);
        if (away.lengthSq() < 0.01f) {
            away = (anchorPos - threatPos);
            if (away.lengthSq() < 0.01f) away = {-1.0f, 0.0f};
        }
        away = away.normalized();
        static constexpr float kAngles[9] = {0.0f, 0.44f, -0.44f, 0.88f, -0.88f, 1.32f, -1.32f, 1.75f, -1.75f};
        const std::vector<uint8_t>* dyn =
            dynamicObstacleGrid_.size() == static_cast<std::size_t>(terrain_.width() * terrain_.height())
            ? &dynamicObstacleGrid_ : nullptr;
        Vec2 bestPt = selfPos;
        float bestScore = -1e9f;
        for (float a : kAngles) {
            const float ca = std::cos(a), sa = std::sin(a);
            const Vec2 dir{away.x * ca - away.y * sa, away.x * sa + away.y * ca};
            Vec2 raw{
                std::clamp(threatPos.x + dir.x * desiredDist, 1.0f, terrain_.worldWidth() - 1.0f),
                std::clamp(threatPos.y + dir.y * desiredDist, 1.0f, terrain_.worldHeight() - 1.0f)
            };
            const Vec2 cand = terrain_.findNearestWalkable(raw, 4, dyn);
            float minHostileDist = Vec2::distance(cand, threatPos);
            for (const auto& hi : hostiles) {
                minHostileDist = std::min(minHostileDist, Vec2::distance(cand, hi.pos));
            }
            float score = std::min(minHostileDist, desiredDist + 2.0f) * 2.2f;
            if (checkLos && hasCombatLineOfSight(cand, losTargetPos, id.movementType)) score += 2.5f;
            if (isPointInEnemyHazard(cand)) score -= 14.0f;
            const float dAnchor = Vec2::distance(cand, anchorPos);
            if (dAnchor > 11.0f) score -= (dAnchor - 11.0f) * 1.1f;
            score -= std::abs(a) * 0.45f;
            if (score > bestScore) {
                bestScore = score;
                bestPt = cand;
            }
        }
        return bestPt;
    };

    // 5. Select primary combat target based on role.
    EntityHandle chosenTarget = kInvalidEntity;
    Vec2 chosenPos = selfPos;
    float chosenDist = 1e9f;

    if (isTank && bestLooseMob) {
        // Tanks always prioritize intercepting loose mobs attacking squishy allies!
        chosenTarget = bestLooseMob->handle;
        chosenPos = bestLooseMob->pos;
        chosenDist = bestLooseMob->distSelf;
    } else if (leaderTarget.valid()) {
        for (const auto& hi : hostiles) {
            if (hi.handle == leaderTarget) {
                chosenTarget = hi.handle;
                chosenPos = hi.pos;
                chosenDist = hi.distSelf;
                break;
            }
        }
    }
    if (!chosenTarget.valid() && !hostiles.empty()) {
        float bestScore = 1e18f;
        for (const auto& hi : hostiles) {
            float bias = hi.targetingNonTankAlly ? -6.0f : 0.0f;
            const float score = hi.distSelf + bias;
            if (score < bestScore) {
                bestScore = score;
                chosenTarget = hi.handle;
                chosenPos = hi.pos;
                chosenDist = hi.distSelf;
            }
        }
    }

    // 6. Role-Specific Combat Execution
    if (isTank) {
        if (chosenTarget.valid()) {
            // Cast tank abilities first (Charge, Taunt Roar, Avenger's Shield, Thunder Clap, Shield Wall, Divine Storm).
            autoCastHeroAbilities(h, e, chosenTarget, chosenPos, chosenDist);

            // Innate Guardian AoE Taunt: guarantees Warrior/Paladin tanks actively pull & gather mobs
            // off the main hero / backline even with starter Lv.1 abilities!
            // (Skill taunts above already handle this; this innate taunt acts as a fallback for tanks whose skill
            // slots have no taunt ability yet — range 6.2m, refreshed by companionTauntCooldownTicks.)
            bool hasTauntAbility = false;
            if (const auto* tb = registry_.try_get<AbilityBookComp>(e)) {
                for (const auto& sl : tb->slots) {
                    if (sl.cooldownTicks > 0) continue;
                    if (const auto* tab = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
                        tab && (tab->spellEffect == "taunt" || tab->applyBuffStr == "buff.base.taunt")) {
                        hasTauntAbility = true;
                        break;
                    }
                }
            }
            const bool needGuardianTaunt = prog && prog->companionTauntCooldownTicks <= 0 &&
                                           enemiesInTauntRange > 0 &&
                                           (anyLooseInTauntRange || (enemiesInTauntRange >= 2 && untauntedInTauntRange > 0)) &&
                                           !hasTauntAbility;
            if (needGuardianTaunt) {
                int32_t tauntedNow = 0;
                const Vec2 curSelfPos = registry_.get<TransformComp>(e).pos;
                for (const auto& hi : hostiles) {
                    if (!isUnitAlive(hi.handle)) continue;
                    entt::entity ue = resolveEntity(hi.handle);
                    if (ue == entt::null) continue;
                    const Vec2 up = registry_.get<TransformComp>(ue).pos;
                    if (Vec2::distance(curSelfPos, up) > 6.2f) continue;
                    if (registry_.get<BuffListComp>(ue).tauntTarget() == h) continue;
                    addBuffFromSource(h, hi.handle, "buff.base.taunt", 3.5f);
                    ++tauntedNow;
                }
                if (tauntedNow > 0) {
                    prog->companionTauntCooldownTicks = 210; // 7.0s cooldown
                    playSpellVfx("battle_roar", curSelfPos.x, curSelfPos.y, static_cast<int32_t>(DamageSchool::Physical), 6.2f);
                    showFloatingText(tauntedNow >= 2 ? "群体嘲讽聚怪!" : "嘲讽保护!", curSelfPos.x, curSelfPos.y);
                }
            }

            if (stance == CompanionStance::Hold) {
                if (chosenDist <= cm.attackRange) {
                    registry_.get<CombatComp>(e).currentTarget = chosenTarget;
                }
                return;
            }

            // Frontline mob-gathering positioning:
            // - If a loose mob is outside taunt radius, intercept it immediately.
            // - If 2+ mobs are active nearby, stand near their pack centroid (slightly toward party) so AoE & taunt hit all.
            if (bestLooseMob && bestLooseMob->distSelf > 5.5f) {
                if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != bestLooseMob->handle) {
                    orderAttackUnit(h, bestLooseMob->handle);
                }
                return;
            }

            Vec2 packSum{0.0f, 0.0f};
            int32_t packCount = 0;
            for (const auto& hi : hostiles) {
                if (Vec2::distance(hi.pos, chosenPos) <= 8.5f) {
                    packSum += hi.pos;
                    ++packCount;
                }
            }
            if (packCount >= 2) {
                Vec2 gatherPt = packSum / static_cast<float>(packCount);
                if (hasLeader) {
                    Vec2 toParty = leaderPos - gatherPt;
                    if (toParty.lengthSq() > 0.25f) {
                        // Stand slightly on the party-facing side of the pack to body-block enemies.
                        gatherPt += toParty.normalized() * 0.9f;
                    }
                }
                gatherPt.x = std::clamp(gatherPt.x, 1.0f, terrain_.worldWidth() - 1.0f);
                gatherPt.y = std::clamp(gatherPt.y, 1.0f, terrain_.worldHeight() - 1.0f);
                gatherPt = terrain_.findNearestWalkable(gatherPt, 3, nullptr);
                // Only step toward the pack centroid while OUT of melee reach of our target; once engaged in melee,
                // moving cancels the active swing windup (updateCombat clears windup on Move orders).
                const float meleeReach = cm.attackRange + 0.8f;
                if (chosenDist > meleeReach && Vec2::distance(selfPos, gatherPt) > 3.2f && chosenDist <= 6.5f) {
                    if (ord.kind != OrderKind::Move || Vec2::distanceSq(ord.goal, gatherPt) > 1.0f) {
                        orderMoveTo(h, gatherPt.x, gatherPt.y);
                        return;
                    }
                }
            }

            if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != chosenTarget) {
                orderAttackUnit(h, chosenTarget);
            }
            return;
        }
    } else if (isBackline) {
        // Healer: if an ally is hurt and out of heal reach, step into safe heal range (on the enemy-free side).
        if (isHealer && stance != CompanionStance::Hold) {
            if (const auto* book = registry_.try_get<AbilityBookComp>(e)) {
                float readyHealRange = -1.0f;
                for (const auto& sl : book->slots) {
                    if (sl.cooldownTicks > 0) continue;
                    const auto* ab = bakedDb_.getAbilityById(ProtoId(sl.abilityId));
                    if (!ab || ab->isPassive) continue;
                    const bool isHealAb = (ab->hitsAllies && ab->healAtLevel(sl.level) > 0.0f) ||
                                          ab->spellEffect == "zone_hot" || ab->spellEffect == "shield";
                    if (!isHealAb) continue;
                    if (st.mana < ab->manaCostAtLevel(sl.level)) continue;
                    const TalentAbilityMods htmods = computeTalentAbilityMods(e, sl.abilityId);
                    const float r = (ab->targetType == "self") ? std::max(1.5f, ab->aoeRadius * htmods.radiusMult)
                                                               : std::max(1.5f, ab->castRange * htmods.rangeMult);
                    if (r > 1.2f) readyHealRange = std::max(readyHealRange, r);
                }
                if (readyHealRange > 0.0f) {
                    EntityHandle hurtAlly = kInvalidEntity;
                    Vec2 hurtPos = selfPos;
                    float worstHp = 0.88f;
                    for (EntityHandle ph : partyHeroes) {
                        if (ph == h) continue;
                        entt::entity pe = resolveEntity(ph);
                        if (pe == entt::null) continue;
                        const auto& pst = registry_.get<StatsComp>(pe);
                        const float hr = pst.hp / std::max(1.0f, static_cast<float>(pst.maxHp.value()));
                        const Vec2 pp = registry_.get<TransformComp>(pe).pos;
                        const float d = Vec2::distance(selfPos, pp);
                        if (hr < worstHp && d > readyHealRange * 0.9f && d <= 16.0f) {
                            worstHp = hr;
                            hurtAlly = ph;
                            hurtPos = pp;
                        }
                    }
                    if (hurtAlly.valid()) {
                        // Stand at 72% of heal radius on the side away from enemies instead of walking into melee.
                        Vec2 safeSide = (closestEnemy.valid() && Vec2::distanceSq(hurtPos, closestEnemyPos) > 0.04f)
                            ? (hurtPos - closestEnemyPos).normalized()
                            : ((Vec2::distanceSq(selfPos, hurtPos) > 0.04f) ? (selfPos - hurtPos).normalized() : Vec2{-1.0f, 0.0f});
                        Vec2 healStand = hurtPos + safeSide * std::min(4.2f, readyHealRange * 0.72f);
                        healStand.x = std::clamp(healStand.x, 1.0f, terrain_.worldWidth() - 1.0f);
                        healStand.y = std::clamp(healStand.y, 1.0f, terrain_.worldHeight() - 1.0f);
                        healStand = terrain_.findNearestWalkable(healStand, 3, nullptr);
                        const bool heading = (ord.kind == OrderKind::Move) && Vec2::distanceSq(ord.goal, healStand) < 2.25f;
                        if (!heading) orderMoveTo(h, healStand.x, healStand.y);
                        return;
                    }
                }
            }
        }

        if (chosenTarget.valid() || closestEnemy.valid()) {
            const EntityHandle effTarget = chosenTarget.valid() ? chosenTarget : closestEnemy;
            const Vec2 effPos = chosenTarget.valid() ? chosenPos : closestEnemyPos;
            const float effDist = chosenTarget.valid() ? chosenDist : closestEnemyDist;

            // Cast high-priority skills first (Heals, Dispels, Interrupts, Psychic Scream/Typhoon peel, Blink/Disengage, DPS).
            autoCastHeroAbilities(h, e, effTarget, effPos, effDist);

            // Heal-first priority: when a party member needs healing, hold position / kite safely and
            // reserve GCD + mana for heals & shields instead of chasing or auto-attacking enemies.
            bool allyNeedsHealing = false;
            for (EntityHandle ph : partyHeroes) {
                if (auto pe = resolveEntity(ph); pe != entt::null) {
                    const auto& pst = registry_.get<StatsComp>(pe);
                    const float hr = pst.hp / std::max(1.0f, static_cast<float>(pst.maxHp.value()));
                    if (hr < 0.86f && Vec2::distance(selfPos, registry_.get<TransformComp>(pe).pos) <= 20.0f) {
                        allyNeedsHealing = true;
                        break;
                    }
                }
            }
            const float priestManaRatio = st.mana / std::max(1.0f, static_cast<float>(st.maxMana.value()));
            if (isHealer && allyNeedsHealing && priestManaRatio > 0.05f) {
                const Vec2 curPos = registry_.get<TransformComp>(e).pos;
                const float dNow = closestEnemy.valid() ? Vec2::distance(curPos, closestEnemyPos) : 1e9f;
                if (closestEnemy.valid() && dNow < 5.2f && stance != CompanionStance::Hold) {
                    const Vec2 safePt = findSafeBacklinePoint(closestEnemyPos, 7.0f, frontAnchorPos, effPos, true);
                    if (ord.kind != OrderKind::Move || Vec2::distanceSq(ord.goal, safePt) > 2.25f) {
                        orderMoveTo(h, safePt.x, safePt.y);
                    }
                } else if (ord.kind == OrderKind::AttackUnit || ord.kind == OrderKind::Move) {
                    orderStop(h);
                }
                if (closestEnemy.valid() && dNow <= cm.attackRange * 0.8f && allyNeedsHealing) {
                    // Do not start wand swings on enemies while healing is pending; clear auto-attack target.
                    if (registry_.get<CombatComp>(e).currentTarget.valid()) {
                        registry_.get<CombatComp>(e).currentTarget = kInvalidEntity;
                    }
                }
                return;
            }

            if (stance == CompanionStance::Hold) {
                if (effDist <= cm.attackRange) {
                    registry_.get<CombatComp>(e).currentTarget = effTarget;
                }
                return;
            }

            // Safe-distance kiting: keep Healers & Ranged DPS comfortably outside melee range and Hunter dead-zone.
            const float minSafeDist = isHealer ? 5.2f : ((id.heroClass == HeroClass::Hunter) ? 4.8f : 4.4f);
            const float idealSafeDist = isHealer
                ? 6.8f
                : std::clamp(cm.attackRange * 0.85f, 6.2f, 7.6f);

            const Vec2 posAfterCast = registry_.get<TransformComp>(e).pos;
            const float closestAfterCast = closestEnemy.valid() ? Vec2::distance(posAfterCast, closestEnemyPos) : 1e9f;
            const auto* ch = registry_.try_get<ChannelingComp>(e);
            const bool isChanneling = (ch && ch->active);

            if (closestEnemy.valid() && closestAfterCast < minSafeDist && !isChanneling) {
                if (!prog || prog->companionKiteCooldownTicks <= 0) {
                    const Vec2 safePt = findSafeBacklinePoint(closestEnemyPos, idealSafeDist, frontAnchorPos, effPos, true);
                    if (Vec2::distance(safePt, closestEnemyPos) > closestAfterCast + 0.6f) {
                        orderMoveTo(h, safePt.x, safePt.y);
                        if (prog) prog->companionKiteCooldownTicks = 30; // 1.0s smooth kite stride
                        return;
                    }
                }
            }

            // At safe distance: attack/cast without walking unnecessarily into melee!
            if (cm.attackRange < 4.5f) {
                // Support caster with short melee range (e.g., Shaman: 10m spells, 6.5m Healing Rain):
                // stay in safe mid-back spellcasting band instead of running into 2.2m melee!
                const float desiredCastDist = 6.2f;
                if (effDist > 8.8f) {
                    Vec2 toTarget = (effPos - posAfterCast).normalized();
                    Vec2 stepPt = effPos - toTarget * desiredCastDist;
                    stepPt.x = std::clamp(stepPt.x, 1.0f, terrain_.worldWidth() - 1.0f);
                    stepPt.y = std::clamp(stepPt.y, 1.0f, terrain_.worldHeight() - 1.0f);
                    stepPt = terrain_.findNearestWalkable(stepPt, 3, nullptr);
                    if (ord.kind != OrderKind::Move || Vec2::distanceSq(ord.goal, stepPt) > 2.25f) {
                        orderMoveTo(h, stepPt.x, stepPt.y);
                    }
                } else if (ord.kind == OrderKind::AttackUnit) {
                    orderStop(h);
                }
            } else {
                // True ranged hero (Mage / Warlock / Hunter / Priest / Druid)
                if (effDist > cm.attackRange * 0.92f) {
                    if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != effTarget) {
                        orderAttackUnit(h, effTarget);
                    }
                } else {
                    // Already in attack range & safe distance: stand ground and fire (don't keep moving if safe).
                    if (ord.kind == OrderKind::Move && closestAfterCast >= minSafeDist + 0.6f) {
                        ord.kind = OrderKind::Idle;
                        ord.path.clear();
                    }
                    registry_.get<CombatComp>(e).currentTarget = effTarget;
                }
            }
            return;
        }
    } else {
        // Melee DPS (Rogue): engage chosen target and auto-cast full burst/control rotation.
        if (chosenTarget.valid()) {
            autoCastHeroAbilities(h, e, chosenTarget, chosenPos, chosenDist);
            if (stance == CompanionStance::Hold) {
                if (chosenDist <= cm.attackRange) {
                    registry_.get<CombatComp>(e).currentTarget = chosenTarget;
                }
            } else {
                if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != chosenTarget) {
                    orderAttackUnit(h, chosenTarget);
                }
            }
            return;
        }
    }

    // 7. Out of combat: top off party heals / dispels, pick up nearby ground loot (when HeroAutoAI is active), then maintain formation around leader.
    autoCastHeroAbilities(h, e, kInvalidEntity, selfPos, 0.0f);
    if (balanceConfig().heroAiAutoLoot && isHeroAutoAIEnabled(player) && stance != CompanionStance::Hold) {
        const GroundItemEntity* compLoot = nullptr;
        float compLootD2 = 12.0f * 12.0f;
        for (const auto& gi : groundItems_) {
            if (gi.itemId.empty()) continue;
            if (hasLeader && Vec2::distanceSq(leaderPos, gi.pos) > 14.0f * 14.0f) continue;
            const float d2 = Vec2::distanceSq(selfPos, gi.pos);
            if (d2 < compLootD2) {
                compLootD2 = d2;
                compLoot = &gi;
            }
        }
        if (compLoot && compLootD2 > 0.8f) {
            const bool headingThere = (ord.kind == OrderKind::Move || ord.kind == OrderKind::AttackMove) &&
                                      Vec2::distanceSq(ord.goal, compLoot->pos) < 1.5f;
            if (!headingThere) orderMoveTo(h, compLoot->pos.x, compLoot->pos.y);
            return;
        }
    }
    if (hasLeader && stance != CompanionStance::Hold) {
        const float dForm = Vec2::distance(selfPos, formPos);
        if (dForm > 1.8f) {
            const bool heading = (ord.kind == OrderKind::Move || ord.kind == OrderKind::AttackMove) &&
                                 Vec2::distanceSq(ord.goal, formPos) < 2.25f;
            if (!heading) orderMoveTo(h, formPos.x, formPos.y);
        }
    }
}

bool SimWorld::orderHeadingToFriendlyMerchant(EntityHandle h, int32_t player) const {
    entt::entity e = resolveEntity(h);
    if (e == entt::null || !registry_.all_of<UnitIdentityComp, TransformComp, OrderComp>(e)) return false;
    const auto& ord = registry_.get<OrderComp>(e);
    if (ord.kind != OrderKind::Move) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    if (Vec2::distanceSq(pos, ord.goal) <= 1.0f) return false;
    for (EntityHandle uh : liveHandlesSnapshot()) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null || !registry_.all_of<UnitIdentityComp, TransformComp>(ue)) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || alliance_.isEnemy(player, uid.owner)) continue;
        float range = 0.0f;
        if (const auto* sc = registry_.try_get<ShopComp>(ue)) range = sc->interactRange;
        else if (const auto* ec = registry_.try_get<EnchanterComp>(ue)) range = ec->interactRange;
        else continue;
        const Vec2 merchantPos = registry_.get<TransformComp>(ue).pos;
        const float reach = range + 4.0f;
        if (Vec2::distanceSq(ord.goal, merchantPos) <= reach * reach) return true;
    }
    return false;
}

// Returns true when the world is about to be swapped into a random dungeon.
bool SimWorld::autoHuntForHero(EntityHandle h, int32_t player) {
    entt::entity e = resolveEntity(h);
    if (e == entt::null) return false;
    const auto& id = registry_.get<UnitIdentityComp>(e);
    if (id.dead) return false;
    const Vec2 pos = registry_.get<TransformComp>(e).pos;
    auto& ord = registry_.get<OrderComp>(e);
    const std::size_t pi = static_cast<std::size_t>(player);

    // Respect a player-issued move order heading toward a friendly merchant (shop / enchanter):
    // don't override it with auto-hunt / loot / dungeon logic before the hero actually arrives.
    if (heroInMerchantGrace(h) || orderHeadingToFriendlyMerchant(h, player)) {
        heroAutoAICalmTicks_[pi] = 0;
        return false;
    }

    // Healer AutoAI (e.g. a main hero Priest toggled on with [P]): prioritize keeping the party alive
    // instead of running off alone to farm distant creep camps.
    if (id.heroClass == HeroClass::Priest) {
        EntityHandle mostHurtAlly = kInvalidEntity;
        Vec2 mostHurtPos = pos;
        float lowestHpRatio = 1.0f;
        EntityHandle selfAnchor = kInvalidEntity;
        for (EntityHandle ph : getPartyHeroes(player)) {
            if (auto pe = resolveEntity(ph); pe != entt::null) {
                const auto& pst = registry_.get<StatsComp>(pe);
                const float hr = pst.hp / std::max(1.0f, static_cast<float>(pst.maxHp.value()));
                if (hr < lowestHpRatio) {
                    lowestHpRatio = hr;
                    mostHurtAlly = ph;
                    mostHurtPos = registry_.get<TransformComp>(pe).pos;
                }
                if (ph != h && selfAnchor != h) selfAnchor = ph;
            }
        }
        if (mostHurtAlly.valid() && lowestHpRatio < 0.88f) {
            heroAutoAICalmTicks_[pi] = 0;
            // Stand on the side of the injured ally away from nearby enemies, inside AoE heal reach.
            Vec2 standPt = mostHurtPos;
            Vec2 nearestEnemyPos = mostHurtPos;
            float nearestEnemyD2 = 1e30f;
            for (EntityHandle uh : liveHandlesSnapshot()) {
                entt::entity ue = resolveEntity(uh);
                if (ue == entt::null) continue;
                const auto& uid = registry_.get<UnitIdentityComp>(ue);
                if (uid.dead || uid.isStructure || !alliance_.isEnemy(player, uid.owner)) continue;
                const Vec2 up = registry_.get<TransformComp>(ue).pos;
                const float d2 = Vec2::distanceSq(mostHurtPos, up);
                if (d2 < nearestEnemyD2) { nearestEnemyD2 = d2; nearestEnemyPos = up; }
            }
            if (nearestEnemyD2 < 12.0f * 12.0f && Vec2::distanceSq(nearestEnemyPos, mostHurtPos) > 0.04f) {
                const Vec2 away = (mostHurtPos - nearestEnemyPos).normalized();
                standPt = mostHurtPos + away * 4.0f;
            }
            standPt = terrain_.findNearestWalkable(standPt, 4, nullptr);
            if (Vec2::distance(pos, standPt) > 2.5f &&
                (ord.kind != OrderKind::Move || Vec2::distanceSq(ord.goal, standPt) > 2.25f)) {
                orderMoveTo(h, standPt.x, standPt.y);
            } else if (Vec2::distance(pos, standPt) <= 2.5f && ord.kind == OrderKind::AttackUnit) {
                orderStop(h);
            }
            // Let the healer-aware rotation decide: heals/shields/dispels fire, pure damage suppressed while hurt.
            autoCastHeroAbilities(h, e, kInvalidEntity, pos, 0.0f);
            return false;
        }
    }

    // 1. Nearest REACHABLE living hostile unit (skipping evading ReturnLeash monsters and walled-off targets).
    //    In dungeons, prefer enemies in line-of-sight first, then shortest actual walkable path so the hero
    //    clears the current room/corridor instead of walking into walls toward an enemy in an adjacent chamber.
    struct HostileCand {
        EntityHandle handle;
        Vec2 pos;
        float distSq;
    };
    std::vector<HostileCand> hostiles;
    for (EntityHandle uh : liveHandlesSnapshot()) {
        entt::entity ue = resolveEntity(uh);
        if (ue == entt::null) continue;
        const auto& uid = registry_.get<UnitIdentityComp>(ue);
        if (uid.dead || uid.isStructure) continue;
        if (!alliance_.isEnemy(player, uid.owner)) continue;
        if (const auto* uai = registry_.try_get<MonsterAIComp>(ue); uai && uai->state == AIState::ReturnLeash) {
            continue;
        }
        // 灰名怪（低于英雄 5 级，野外无经验）：除正在攻击我方外不作为目标。
        if (!dungeonState_.active && ComputeMonsterExpMultiplier(getHeroLevel(h), uid.unitLevel) <= 0.0f) {
            EntityHandle aggroTgt = registry_.get<CombatComp>(ue).currentTarget;
            if (!aggroTgt.valid()) {
                if (const auto* uai = registry_.try_get<MonsterAIComp>(ue)) aggroTgt = uai->primaryThreatTarget;
            }
            bool attackingParty = false;
            if (aggroTgt.valid()) {
                if (entt::entity ae = resolveEntity(aggroTgt); ae != entt::null) {
                    const auto& aid = registry_.get<UnitIdentityComp>(ae);
                    attackingParty = !aid.dead && aid.owner == player;
                }
            }
            if (!attackingParty) continue;
        }
        const Vec2 up = registry_.get<TransformComp>(ue).pos;
        hostiles.push_back({uh, up, Vec2::distanceSq(pos, up)});
    }
    EntityHandle nearest = kInvalidEntity;
    Vec2 nearestPos{0.0f, 0.0f};
    float nearestD2 = 1e30f;
    if (!hostiles.empty()) {
        std::sort(hostiles.begin(), hostiles.end(), [](const HostileCand& a, const HostileCand& b) {
            return a.distSq < b.distSq || (a.distSq == b.distSq && a.handle.index < b.handle.index);
        });
        if (!dungeonState_.active) {
            // Open world: closest enemy with direct LOS or valid path (check top 6 candidates).
            const std::size_t kCheck = std::min<std::size_t>(hostiles.size(), 6u);
            for (std::size_t i = 0; i < kCheck; ++i) {
                const auto& c = hostiles[i];
                if (c.distSq <= 12.0f * 12.0f && hasCombatLineOfSight(pos, c.pos, id.movementType)) {
                    nearest = c.handle; nearestPos = c.pos; nearestD2 = c.distSq;
                    break;
                }
                if (!findUnitPath(pos, c.pos, false, id.movementType).empty()) {
                    nearest = c.handle; nearestPos = c.pos; nearestD2 = c.distSq;
                    break;
                }
            }
            if (!nearest.valid()) {
                nearest = hostiles[0].handle; nearestPos = hostiles[0].pos; nearestD2 = hostiles[0].distSq;
            }
        } else {
            // Dungeon: pick closest enemy with direct LOS first; otherwise shortest actual walkable path among top 8.
            for (const auto& c : hostiles) {
                if (c.distSq <= 26.0f * 26.0f && hasCombatLineOfSight(pos, c.pos, id.movementType)) {
                    nearest = c.handle; nearestPos = c.pos; nearestD2 = c.distSq;
                    break;
                }
            }
            if (!nearest.valid()) {
                const std::size_t kCheck = std::min<std::size_t>(hostiles.size(), 8u);
                float bestPathLen = 1e30f;
                for (std::size_t i = 0; i < kCheck; ++i) {
                    const auto& c = hostiles[i];
                    auto p = findUnitPath(pos, c.pos, false, id.movementType);
                    if (p.empty()) continue;
                    float plen = 0.0f;
                    Vec2 prev = pos;
                    for (const Vec2& wp : p) { plen += Vec2::distance(prev, wp); prev = wp; }
                    if (plen < bestPathLen) {
                        bestPathLen = plen;
                        nearest = c.handle;
                        nearestPos = c.pos;
                        nearestD2 = c.distSq;
                    }
                }
            }
        }
    }

    // 1.5 Collect nearby dropped loot before running across the map to distant camps!
    const bool immediateThreat = nearest.valid() && nearestD2 <= 10.5f * 10.5f &&
                                 (!dungeonState_.active || hasCombatLineOfSight(pos, nearestPos, id.movementType));
    if (!immediateThreat && balanceConfig().heroAiAutoLoot) {
        const float searchRad = std::clamp(balanceConfig().heroAiLootSearchRadius, 2.0f, 120.0f);
        const GroundItemEntity* loot = nullptr;
        float lootD2 = searchRad * searchRad;
        for (const auto& gi : groundItems_) {
            if (gi.itemId.empty()) continue;
            const float d2 = Vec2::distanceSq(pos, gi.pos);
            if (d2 >= lootD2) continue;
            if (!hasCombatLineOfSight(pos, gi.pos, id.movementType) &&
                findUnitPath(pos, gi.pos, false, id.movementType).empty()) {
                continue;
            }
            lootD2 = d2;
            loot = &gi;
        }
        if (loot && heroAutoAICalmTicks_[pi] < kAutoAiLootChaseMaxCalmTicks) {
            heroAutoAICalmTicks_[pi] += kAutoAiThinkIntervalTicks;
            const bool headingThere = (ord.kind == OrderKind::Move || ord.kind == OrderKind::AttackMove) &&
                                      Vec2::distanceSq(ord.goal, loot->pos) < 2.0f;
            if (!headingThere && lootD2 > 0.8f) orderMoveTo(h, loot->pos.x, loot->pos.y);
            return false;
        }
    }

    // 1.6 Out of combat with no immediate threat: prioritize Enchanter NPC (salvage -> enchant -> gem)
    //     BEFORE selling excess gear or buying upgrades!
    if (!immediateThreat && autoEnchantAndGemParty(h, player)) {
        return false;
    }

    // 1.65 Out of combat: buy mounts (reins) from friendly shops before gear (permanent speed boost).
    if (!immediateThreat && balanceConfig().heroAiAutoMount &&
        autoBuyMountAndRuneStones(h, player, true, false)) {
        return false;
    }

    // 1.7 Out of combat with no immediate threat: auto-buy higher-level gear upgrades for self & companions.
    if (!immediateThreat && autoBuyPartyUpgrades(h, player)) {
        return false;
    }

    // 1.75 After gear upgrades: buy class-fitting rune stones for empty sockets.
    if (!immediateThreat && balanceConfig().heroAiAutoGem &&
        autoBuyMountAndRuneStones(h, player, false, true)) {
        return false;
    }

    if (nearest.valid()) {
        heroAutoAICalmTicks_[pi] = 0;
        if (ord.kind != OrderKind::AttackUnit || ord.targetUnit != nearest) orderAttackUnit(h, nearest);
        autoCastHeroAbilities(h, e, nearest, nearestPos, std::sqrt(nearestD2));
        return false;
    }

    // 2. Nothing hostile left: walk toward creep camps while they respawn.
    heroAutoAICalmTicks_[pi] += kAutoAiThinkIntervalTicks;

    if (!dungeonState_.active && !creepCamps_.empty()) {
        Vec2 bestCamp{0.0f, 0.0f};
        float bestCampD2 = 1e30f;
        for (const auto& camp : creepCamps_) {
            const float d2 = Vec2::distanceSq(pos, camp.pos);
            if (d2 < bestCampD2) {
                bestCampD2 = d2;
                bestCamp = camp.pos;
            }
        }
        if (bestCampD2 > 6.0f) {
            const bool headingThere = (ord.kind == OrderKind::AttackMove || ord.kind == OrderKind::Move) &&
                                      Vec2::distanceSq(ord.goal, bestCamp) < 2.0f;
            if (!headingThere) orderAttackMoveTo(h, bestCamp.x, bestCamp.y);
        }
    }

    // 3. Auto dungeon farming (Lv.40+): after a short calm period queue a level-appropriate dungeon run.
    //    - Lv.1-39: stay in the open world to farm creeps, loot, sell unusable gear & buy upgrades
    //      (manual Normal dungeon entry is still allowed by the level-gate below 40).
    //    - Lv.40-59: auto-enter Heroic dungeons scaled to the hero's exact level (drops T1 gear).
    //    - Lv.60+: auto-enter Mythic endgame raid dungeons at Lv.60 (drops T2+ gear).
    if (!balanceConfig().heroAiAutoDungeon) return false;
    const int32_t heroLevel = std::max(1, getHeroLevel(h));
    if (heroLevel < kDungeonHeroicUnlockLevel) return false;
    const int32_t calmTicksReq = std::max(30, static_cast<int32_t>(std::round(balanceConfig().heroAiDungeonCalmSec * 30.0f)));
    if (heroAutoAICalmTicks_[pi] < calmTicksReq) return false;
    // P1: 联机合作（最多 5 名玩家）下任意玩家英雄都可发起自动进本；enterRandomDungeon() 会保留全部玩家英雄。

    const bool isEndgame = (heroLevel >= kDungeonMythicUnlockLevel);
    const int32_t diffIdx = isEndgame
        ? static_cast<int32_t>(DungeonDifficulty::Mythic)
        : static_cast<int32_t>(DungeonDifficulty::Heroic);
    const int32_t dungeonLevel = isEndgame
        ? std::clamp(heroLevel, kDungeonMythicUnlockLevel, kMaxDungeonLevel)
        : std::clamp(heroLevel, kDungeonHeroicUnlockLevel, kDungeonMythicUnlockLevel - 1);
    const uint32_t affixes = 0u;

    static constexpr DungeonTheme kHeroicThemes[] = {
        DungeonTheme::ScarletMonastery,
        DungeonTheme::Stratholme,
        DungeonTheme::OnyxiasLair,
        DungeonTheme::MoltenCore,
        DungeonTheme::BlackwingLair
    };
    static constexpr DungeonTheme kMythicThemes[] = {
        DungeonTheme::MoltenCore,
        DungeonTheme::BlackwingLair,
        DungeonTheme::TempleOfAhnQiraj,
        DungeonTheme::Naxxramas,
        DungeonTheme::SerpentshrineCavern,
        DungeonTheme::TempestKeep,
        DungeonTheme::BlackTemple,
        DungeonTheme::MountHyjal,
        DungeonTheme::SunwellPlateau,
        DungeonTheme::IcecrownCitadel
    };
    const int32_t themeIdx = isEndgame
        ? static_cast<int32_t>(kMythicThemes[(heroAutoAIDungeonCounter_ + static_cast<uint64_t>(heroLevel)) %
                                             (sizeof(kMythicThemes) / sizeof(kMythicThemes[0]))])
        : static_cast<int32_t>(kHeroicThemes[(heroAutoAIDungeonCounter_ + static_cast<uint64_t>(heroLevel)) %
                                             (sizeof(kHeroicThemes) / sizeof(kHeroicThemes[0]))]);
    const uint64_t seed = 0x5EED2026ULL + heroAutoAIDungeonCounter_ * 7919ULL;
    ++heroAutoAIDungeonCounter_;
    heroAutoAICalmTicks_[pi] = 0;

    SimCommand cmd;
    cmd.tick = tick_ + 1;
    cmd.player = player;
    cmd.kind = SimCommandKind::EnterDungeon;
    cmd.slotIndex = themeIdx;
    cmd.level = dungeonLevel;
    cmd.targetPos = {static_cast<float>(diffIdx), static_cast<float>(affixes)};
    cmd.protoOrAbilityId = std::to_string(seed);
    enqueueCommand(std::move(cmd));
    return true;
}

} // namespace wce
