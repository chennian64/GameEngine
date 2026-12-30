#include "ObjectDB/ObjectDatabase.hpp"
#include "ObjectDB/Reputation.hpp"
#include "CoreBase/BinaryStream.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>

namespace wce {

using json = nlohmann::json;

namespace {

FieldType ParseFieldType(std::string_view s) {
    if (s == "int") return FieldType::Int;
    if (s == "bool") return FieldType::Bool;
    if (s == "string") return FieldType::String;
    return FieldType::Float;
}

FieldValue JsonToFieldValue(const json& j, FieldType type, bool isLeveled) {
    if (isLeveled) {
        std::vector<double> arr;
        if (j.is_array()) {
            for (const auto& elem : j) arr.push_back(elem.get<double>());
        } else if (j.is_number()) {
            arr.push_back(j.get<double>());
        }
        return arr;
    }
    switch (type) {
        case FieldType::Int: return j.is_number() ? j.get<int64_t>() : int64_t{0};
        case FieldType::Float: return j.is_number() ? j.get<double>() : 0.0;
        case FieldType::Bool: return j.is_boolean() ? j.get<bool>() : false;
        case FieldType::String: return j.is_string() ? j.get<std::string>() : std::string{};
    }
    return 0.0;
}

json FieldValueToJson(const FieldValue& v) {
    return std::visit([](const auto& x) -> json { return json(x); }, v);
}

double AsDouble(const FieldValue& v, double fallback = 0.0) {
    if (auto* d = std::get_if<double>(&v)) return *d;
    if (auto* i = std::get_if<int64_t>(&v)) return static_cast<double>(*i);
    return fallback;
}

int64_t AsInt(const FieldValue& v, int64_t fallback = 0) {
    if (auto* i = std::get_if<int64_t>(&v)) return *i;
    if (auto* d = std::get_if<double>(&v)) return static_cast<int64_t>(*d);
    return fallback;
}

bool AsBool(const FieldValue& v, bool fallback = false) {
    if (auto* b = std::get_if<bool>(&v)) return *b;
    return fallback;
}

std::string AsString(const FieldValue& v, const std::string& fallback = "") {
    if (auto* s = std::get_if<std::string>(&v)) return *s;
    return fallback;
}

std::vector<float> AsFloatVec(const FieldValue& v) {
    std::vector<float> out;
    if (auto* arr = std::get_if<std::vector<double>>(&v)) {
        out.reserve(arr->size());
        for (double d : *arr) out.push_back(static_cast<float>(d));
    } else if (auto* d = std::get_if<double>(&v)) {
        out.push_back(static_cast<float>(*d));
    }
    return out;
}

std::string ReadWholeFile(const std::filesystem::path& p) {
    std::ifstream ifs(p);
    if (!ifs) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

std::vector<std::string> SplitCsv(std::string_view sv) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start < sv.size()) {
        auto comma = sv.find(',', start);
        std::string_view part = (comma == std::string_view::npos) ? sv.substr(start) : sv.substr(start, comma - start);
        while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == ' ' || part.back() == '\t')) part.remove_suffix(1);
        if (!part.empty()) out.emplace_back(part);
        if (comma == std::string_view::npos) break;
        start = comma + 1;
    }
    return out;
}

std::string JoinCsv(const std::vector<std::string>& v) {
    std::string out;
    for (std::size_t i = 0; i < v.size(); ++i) {
        if (i > 0) out.push_back(',');
        out += v[i];
    }
    return out;
}

std::vector<InlineDropEntry> ParseInlineDrops(std::string_view csv) {
    std::vector<InlineDropEntry> out;
    for (const auto& token : SplitCsv(csv)) {
        const auto colon = token.find(':');
        if (colon == std::string::npos) {
            out.push_back({token, 1.0f});
        } else {
            InlineDropEntry entry;
            entry.itemId = token.substr(0, colon);
            try { entry.chance = std::stof(token.substr(colon + 1)); } catch (...) {}
            entry.chance = std::clamp(entry.chance, 0.0f, 1.0f);
            if (!entry.itemId.empty()) out.push_back(std::move(entry));
        }
    }
    return out;
}
// Boss phase timeline CSV: "hpThreshold|abilityId|banner;hpThreshold|abilityId|banner"
std::vector<BossPhaseDef> ParseBossPhases(std::string_view csv) {
    std::vector<BossPhaseDef> out;
    std::size_t start = 0;
    while (start < csv.size()) {
        auto semi = csv.find(';', start);
        std::string_view part = (semi == std::string_view::npos) ? csv.substr(start) : csv.substr(start, semi - start);
        while (!part.empty() && (part.front() == ' ' || part.front() == '	')) part.remove_prefix(1);
        while (!part.empty() && (part.back() == ' ' || part.back() == '	')) part.remove_suffix(1);
        if (!part.empty()) {
            std::vector<std::string> segs;
            std::size_t ss = 0;
            while (ss <= part.size()) {
                auto bar = part.find('|', ss);
                segs.emplace_back(part.substr(ss, bar == std::string_view::npos ? std::string_view::npos : bar - ss));
                if (bar == std::string_view::npos) break;
                ss = bar + 1;
            }
            if (segs.size() >= 2) {
                BossPhaseDef d;
                try { d.hpThreshold = std::stof(segs[0]); } catch (...) { d.hpThreshold = 0.0f; }
                d.hpThreshold = std::clamp(d.hpThreshold, 0.01f, 1.0f);
                d.abilityId = segs[1];
                if (segs.size() >= 3) d.banner = segs[2];
                if (!d.abilityId.empty() || !d.banner.empty()) out.push_back(std::move(d));
            }
        }
        if (semi == std::string_view::npos) break;
        start = semi + 1;
    }
    return out;
}


// CSV list fields whose tokens are object ids (the schema cannot express them as single ref_type fields).
struct CsvRefField {
    const char* kind;
    const char* field;
    const char* refType;
};
constexpr CsvRefField kCsvRefFields[] = {
    {"unit", "ability_list", "ability"},
    {"unit", "shop_items", "item"},
    {"unit", "train_units", "unit"},
    {"unit", "requires_buildings", "unit"},
    {"unit", "requires_upgrades", "upgrade"},
    {"upgrade", "requires_buildings", "unit"},
    {"upgrade", "requires_upgrades", "upgrade"},
    {"item", "recipe_inputs", "item"},
    {"unit", "inline_drops", "item"},
    {"destructible", "inline_drops", "item"},
    {"loot_table", "entries", "item"}, // "itemId:chance,..." entries
    {"talent", "enhance_ability_id", "ability"},
};

// Returns the object-id part of a CSV token ("item.base.foo:0.25" -> "item.base.foo").
std::string CsvRefTokenId(std::string_view token) {
    const std::size_t colon = token.find(':');
    return std::string(token.substr(0, colon == std::string_view::npos ? token.size() : colon));
}

EquipSlot ParseEquipSlot(std::string_view s) {
    if (s == "main_hand") return EquipSlot::MainHand;
    if (s == "off_hand") return EquipSlot::OffHand;
    if (s == "head") return EquipSlot::Head;
    if (s == "chest") return EquipSlot::Chest;
    if (s == "legs") return EquipSlot::Legs;
    if (s == "feet") return EquipSlot::Feet;
    if (s == "hands") return EquipSlot::Hands;
    if (s == "accessory") return EquipSlot::Accessory;
    if (s == "neck" || s == "amulet") return EquipSlot::Neck;
    if (s == "ring" || s == "ring1") return EquipSlot::Ring1;
    if (s == "ring2") return EquipSlot::Ring2;
    if (s == "shoulder" || s == "shoulders") return EquipSlot::Shoulder;
    return EquipSlot::None;
}

WeaponHandedness ParseHandedness(std::string_view s) {
    if (s == "one_hand") return WeaponHandedness::OneHand;
    if (s == "two_hand") return WeaponHandedness::TwoHand;
    if (s == "off_hand_shield") return WeaponHandedness::OffHandShield;
    return WeaponHandedness::None;
}

ArmorType ParseArmorType(std::string_view s) {
    if (s == "unarmored") return ArmorType::Unarmored;
    if (s == "light") return ArmorType::Light;
    if (s == "heavy") return ArmorType::Heavy;
    if (s == "fortified") return ArmorType::Fortified;
    return ArmorType::Medium;
}

DamageType ParseDamageType(std::string_view s) {
    if (s == "pierce") return DamageType::Pierce;
    if (s == "siege") return DamageType::Siege;
    if (s == "magic") return DamageType::Magic;
    if (s == "chaos") return DamageType::Chaos;
    return DamageType::Normal;
}

AIProfile ParseAIProfile(std::string_view s) {
    if (s == "player_controlled") return AIProfile::PlayerControlled;
    if (s == "static_turret") return AIProfile::StaticTurret;
    if (s == "guard_leash") return AIProfile::GuardLeash;
    if (s == "boss_caster") return AIProfile::BossCaster;
    if (s == "skirmisher_flee") return AIProfile::SkirmisherFlee;
    return AIProfile::LaneAttacker;
}

DamageSchool ParseDamageSchool(std::string_view s) {
    if (s == "frost") return DamageSchool::Frost;
    if (s == "fire") return DamageSchool::Fire;
    if (s == "nature") return DamageSchool::Nature;
    if (s == "shadow") return DamageSchool::Shadow;
    if (s == "arcane") return DamageSchool::Arcane;
    return DamageSchool::Physical;
}

ItemRarity ParseItemRarity(std::string_view s) {
    if (s == "uncommon") return ItemRarity::Uncommon;
    if (s == "rare") return ItemRarity::Rare;
    if (s == "epic") return ItemRarity::Epic;
    if (s == "legendary") return ItemRarity::Legendary;
    if (s == "mythic") return ItemRarity::Mythic;
    return ItemRarity::Common;
}

ArmorClass ParseArmorClass(std::string_view s) {
    if (s == "cloth") return ArmorClass::Cloth;
    if (s == "leather") return ArmorClass::Leather;
    if (s == "mail") return ArmorClass::Mail;
    if (s == "plate") return ArmorClass::Plate;
    return ArmorClass::None;
}

HeroClass ParseHeroClass(std::string_view s) {
    if (s == "mage") return HeroClass::Mage;
    if (s == "priest") return HeroClass::Priest;
    if (s == "warrior") return HeroClass::Warrior;
    if (s == "rogue") return HeroClass::Rogue;
    if (s == "warlock") return HeroClass::Warlock;
    if (s == "paladin") return HeroClass::Paladin;
    if (s == "druid") return HeroClass::Druid;
    if (s == "shaman") return HeroClass::Shaman;
    if (s == "hunter") return HeroClass::Hunter;
    return HeroClass::None;
}

ResourceType ParseResourceType(std::string_view s, HeroClass fallbackClass) {
    if (s == "mana") return ResourceType::Mana;
    if (s == "rage") return ResourceType::Rage;
    if (s == "energy") return ResourceType::Energy;
    if (s == "focus") return ResourceType::Focus;
    return HeroClassDefaultResource(fallbackClass);
}

// v32: WoW-style implicit-target enum. Legacy (<= v31) target_type strings are folded in:
//  point_aoe + 单体效果 -> unit_enemy；其余 point_aoe/point -> point_ground；
//  self_aoe -> self；self_heal / self_buff -> self + hitsAllies。
std::string NormalizeAbilityTargetType(std::string_view raw, std::string_view spellEffect, bool& outHitsAllies) {
    if (raw == "unit_enemy" || raw == "unit_ally" || raw == "point_ground" || raw == "self" || raw == "cone") {
        return std::string(raw);
    }
    outHitsAllies = (raw == "self_heal" || raw == "self_buff");
    if (raw == "unit") return "unit_enemy";
    if (raw == "point") return "point_ground";
    if (raw != "point_aoe") return "self"; // self_aoe / self_heal / self_buff
    const bool unitPayload =
        spellEffect == "polymorph" || spellEffect == "shadow_bolt" || spellEffect == "projectile" ||
        spellEffect == "execute" || spellEffect == "execute_strike" || spellEffect == "chain" ||
        spellEffect == "chain_bounce" || spellEffect == "interrupt";
    return unitPayload ? "unit_enemy" : "point_ground";
}

} // namespace

// ---- BakedObjectDB ----
void BakedObjectDB::rebuildIndices() {
    unitMap_.clear();
    for (uint32_t i = 0; i < units_.size(); ++i) {
        units_[i].id = StringId::Intern(units_[i].idStr);
        if (!units_[i].defaultAbilityStr.empty()) {
            units_[i].defaultAbilityId = StringId::Intern(units_[i].defaultAbilityStr);
        }
        unitMap_[units_[i].id] = i;
    }
    abilityMap_.clear();
    for (uint32_t i = 0; i < abilities_.size(); ++i) {
        abilities_[i].id = StringId::Intern(abilities_[i].idStr);
        if (!abilities_[i].applyBuffStr.empty()) {
            abilities_[i].applyBuffId = StringId::Intern(abilities_[i].applyBuffStr);
        }
        abilityMap_[abilities_[i].id] = i;
    }
    buffMap_.clear();
    for (uint32_t i = 0; i < buffs_.size(); ++i) {
        buffs_[i].id = StringId::Intern(buffs_[i].idStr);
        buffMap_[buffs_[i].id] = i;
    }
    itemMap_.clear();
    for (uint32_t i = 0; i < items_.size(); ++i) {
        items_[i].id = StringId::Intern(items_[i].idStr);
        itemMap_[items_[i].id] = i;
    }
    setMap_.clear();
    for (uint32_t i = 0; i < sets_.size(); ++i) {
        sets_[i].id = StringId::Intern(sets_[i].idStr);
        setMap_[sets_[i].id] = i;
    }
    enchantMap_.clear();
    for (uint32_t i = 0; i < enchants_.size(); ++i) {
        enchants_[i].id = StringId::Intern(enchants_[i].idStr);
        enchantMap_[enchants_[i].id] = i;
    }
    talentMap_.clear();
    for (uint32_t i = 0; i < talents_.size(); ++i) {
        talents_[i].id = StringId::Intern(talents_[i].idStr);
        if (!talents_[i].prereqTalentStr.empty()) {
            talents_[i].prereqTalentId = StringId::Intern(talents_[i].prereqTalentStr);
        }
        talentMap_[talents_[i].id] = i;
    }
    lootMap_.clear();
    for (uint32_t i = 0; i < lootTables_.size(); ++i) {
        lootTables_[i].id = StringId::Intern(lootTables_[i].idStr);
        lootMap_[lootTables_[i].id] = i;
    }
    upgradeMap_.clear();
    for (uint32_t i = 0; i < upgrades_.size(); ++i) {
        upgrades_[i].id = StringId::Intern(upgrades_[i].idStr);
        upgradeMap_[upgrades_[i].id] = i;
    }
    doodadMap_.clear();
    for (uint32_t i = 0; i < doodads_.size(); ++i) {
        doodads_[i].id = StringId::Intern(doodads_[i].idStr);
        doodadMap_[doodads_[i].id] = i;
    }
    destructibleMap_.clear();
    for (uint32_t i = 0; i < destructibles_.size(); ++i) {
        destructibles_[i].id = StringId::Intern(destructibles_[i].idStr);
        destructibleMap_[destructibles_[i].id] = i;
    }
    projectileMap_.clear();
    for (uint32_t i = 0; i < projectiles_.size(); ++i) {
        projectiles_[i].id = StringId::Intern(projectiles_[i].idStr);
        if (!projectiles_[i].impactBuffStr.empty()) {
            projectiles_[i].impactBuffId = StringId::Intern(projectiles_[i].impactBuffStr);
        }
        projectileMap_[projectiles_[i].id] = i;
    }
    soundMap_.clear();
    for (uint32_t i = 0; i < sounds_.size(); ++i) {
        sounds_[i].id = StringId::Intern(sounds_[i].idStr);
        soundMap_[sounds_[i].id] = i;
    }
    mountMap_.clear();
    for (uint32_t i = 0; i < mounts_.size(); ++i) {
        mounts_[i].id = StringId::Intern(mounts_[i].idStr);
        mountMap_[mounts_[i].id] = i;
    }
    factionMap_.clear();
    for (uint32_t i = 0; i < factions_.size(); ++i) {
        factions_[i].id = StringId::Intern(factions_[i].idStr);
        factionMap_[factions_[i].id] = i;
    }
    glyphMap_.clear();
    for (uint32_t i = 0; i < glyphs_.size(); ++i) {
        glyphs_[i].id = StringId::Intern(glyphs_[i].idStr);
        glyphMap_[glyphs_[i].id] = i;
    }
    runeMap_.clear();
    for (uint32_t i = 0; i < runes_.size(); ++i) {
        runes_[i].id = StringId::Intern(runes_[i].idStr);
        runeMap_[runes_[i].id] = i;
    }
}

uint32_t BakedObjectDB::findUnitIndex(ProtoId id) const noexcept {
    auto it = unitMap_.find(id);
    return it != unitMap_.end() ? it->second : UINT32_MAX;
}

const BakedUnitProto* BakedObjectDB::getUnit(uint32_t idx) const noexcept {
    return idx < units_.size() ? &units_[idx] : nullptr;
}

const BakedUnitProto* BakedObjectDB::getUnitById(ProtoId id) const noexcept {
    auto idx = findUnitIndex(id);
    return getUnit(idx);
}

const BakedAbilityProto* BakedObjectDB::getAbilityById(ProtoId id) const noexcept {
    auto it = abilityMap_.find(id);
    return it != abilityMap_.end() ? &abilities_[it->second] : nullptr;
}

const BakedBuffProto* BakedObjectDB::getBuffById(ProtoId id) const noexcept {
    auto it = buffMap_.find(id);
    return it != buffMap_.end() ? &buffs_[it->second] : nullptr;
}

const BakedItemProto* BakedObjectDB::getItemById(ProtoId id) const noexcept {
    auto it = itemMap_.find(id);
    return it != itemMap_.end() ? &items_[it->second] : nullptr;
}

const BakedSetProto* BakedObjectDB::getSetById(ProtoId id) const noexcept {
    auto it = setMap_.find(id);
    return it != setMap_.end() ? &sets_[it->second] : nullptr;
}

const BakedEnchantProto* BakedObjectDB::getEnchantById(ProtoId id) const noexcept {
    auto it = enchantMap_.find(id);
    return it != enchantMap_.end() ? &enchants_[it->second] : nullptr;
}

const BakedTalentProto* BakedObjectDB::getTalentById(ProtoId id) const noexcept {
    auto it = talentMap_.find(id);
    return it != talentMap_.end() ? &talents_[it->second] : nullptr;
}

const BakedLootTableProto* BakedObjectDB::getLootTableById(ProtoId id) const noexcept {
    auto it = lootMap_.find(id);
    return it != lootMap_.end() ? &lootTables_[it->second] : nullptr;
}

const BakedUpgradeProto* BakedObjectDB::getUpgradeById(ProtoId id) const noexcept {
    auto it = upgradeMap_.find(id);
    return it != upgradeMap_.end() ? &upgrades_[it->second] : nullptr;
}

const BakedDoodadProto* BakedObjectDB::getDoodadById(ProtoId id) const noexcept {
    auto it = doodadMap_.find(id);
    return it != doodadMap_.end() ? &doodads_[it->second] : nullptr;
}

const BakedDestructibleProto* BakedObjectDB::getDestructibleById(ProtoId id) const noexcept {
    auto it = destructibleMap_.find(id);
    return it != destructibleMap_.end() ? &destructibles_[it->second] : nullptr;
}

const BakedProjectileProto* BakedObjectDB::getProjectileById(ProtoId id) const noexcept {
    auto it = projectileMap_.find(id);
    return it != projectileMap_.end() ? &projectiles_[it->second] : nullptr;
}

const BakedSoundProto* BakedObjectDB::getSoundById(ProtoId id) const noexcept {
    auto it = soundMap_.find(id);
    return it != soundMap_.end() ? &sounds_[it->second] : nullptr;
}

const BakedMountProto* BakedObjectDB::getMountById(ProtoId id) const noexcept {
    auto it = mountMap_.find(id);
    return it != mountMap_.end() ? &mounts_[it->second] : nullptr;
}

const BakedFactionProto* BakedObjectDB::getFactionById(ProtoId id) const noexcept {
    auto it = factionMap_.find(id);
    return it != factionMap_.end() ? &factions_[it->second] : nullptr;
}

const BakedGlyphProto* BakedObjectDB::getGlyphById(ProtoId id) const noexcept {
    auto it = glyphMap_.find(id);
    return it != glyphMap_.end() ? &glyphs_[it->second] : nullptr;
}

const BakedRuneProto* BakedObjectDB::getRuneById(ProtoId id) const noexcept {
    auto it = runeMap_.find(id);
    return it != runeMap_.end() ? &runes_[it->second] : nullptr;
}

std::vector<uint8_t> BakedObjectDB::serializeBinary() const {
    BinaryWriter w;
    w.write<uint32_t>(kMagic);
    w.write<uint32_t>(kVersion);

    w.write<uint32_t>(static_cast<uint32_t>(units_.size()));
    for (const auto& u : units_) {
        w.writeString(u.idStr);
        w.writeString(u.nameKey);
        w.writeString(u.modelKind);
        w.write(u.tint);
        w.write(u.scale);
        w.write(u.maxHp);
        w.write(u.maxMana);
        w.write(u.hpRegen);
        w.write(u.manaRegen);
        w.writeString(u.primaryAttr);
        w.write(u.baseStr);
        w.write(u.baseAgi);
        w.write(u.baseInt);
        w.write(u.baseSta);
        w.write(u.baseSpi);
        w.write(u.strPerLevel);
        w.write(u.agiPerLevel);
        w.write(u.intPerLevel);
        w.write(u.staPerLevel);
        w.write(u.spiPerLevel);
        w.write(u.moveSpeed);
        w.write(u.collisionRadius);
        w.write(u.mass);
        w.write(u.armor);
        w.write(u.armorType);
        w.write(u.dodgeChance);
        w.write(u.magicResist);
        w.write(u.damageType);
        w.write(u.attackDamage);
        w.write(u.attackRange);
        w.write(u.attackCooldown);
        w.write(u.attackPoint);
        w.write(u.acquireRange);
        w.write(u.critChance);
        w.write(u.critMult);
        w.write(u.projectileSpeed);
        w.write(u.aiProfile);
        w.write(u.leashRange);
        w.write(u.fleeHpRatio);
        w.write(u.bountyGold);
        w.write(u.bountyExp);
        w.write(u.corpseDecay);
        w.writeString(u.lootTableId);
        w.write<uint8_t>(u.isShop ? 1 : 0);
        w.writeString(JoinCsv(u.shopItems));
        w.write(u.goldCost);
        w.write(u.lumberCost);
        w.write(u.foodCost);
        w.write(u.foodProvided);
        w.write(u.buildTimeSec);
        w.write<uint8_t>(u.isWorker ? 1 : 0);
        w.write<uint8_t>(u.isTownHall ? 1 : 0);
        w.write<uint8_t>(u.isGoldMine ? 1 : 0);
        w.writeString(JoinCsv(u.trainUnits));
        w.write<uint8_t>(u.isStructure ? 1 : 0);
        w.write<uint8_t>(u.isHero ? 1 : 0);
        w.write(u.heroClass);
        w.write(u.resourceType);
        w.write(u.armorProficiency);
        w.write(u.sightRange);
        w.write<uint8_t>(u.hasTrueSight ? 1 : 0);
        w.write(u.trueSightRange);
        w.writeString(u.sfxAttack);
        w.writeString(u.sfxDeath);
        w.writeString(u.defaultAbilityStr);
        w.writeString(JoinCsv(u.abilityList));
        w.write(u.unitLevel);
        w.write(u.unitRank);
        w.writeString(JoinCsv(u.requiresBuildings));
        w.writeString(JoinCsv(u.requiresUpgrades));
        w.writeString(u.voiceSet);
        w.write(u.movementType);
        w.writeString(u.artIcon);
        w.write<uint32_t>(static_cast<uint32_t>(u.inlineDrops.size()));
        for (const auto& drop : u.inlineDrops) {
            w.writeString(drop.itemId);
            w.write(drop.chance);
        }
        w.write(u.bossEnrageSec);
        w.write<uint32_t>(static_cast<uint32_t>(u.bossPhases.size()));
        for (const auto& ph : u.bossPhases) {
            w.write(ph.hpThreshold);
            w.writeString(ph.abilityId);
            w.writeString(ph.banner);
        }
        w.writeString(u.aiScript);
        w.writeString(u.factionId);
        w.write(u.repKillAmount);
        w.write<uint8_t>(u.isEnchanter ? 1 : 0);
        w.write(u.resilience);
    }

    w.write<uint32_t>(static_cast<uint32_t>(abilities_.size()));
    for (const auto& a : abilities_) {
        w.writeString(a.idStr);
        w.writeString(a.nameKey);
        w.writeString(a.targetType);
        w.writeString(a.spellEffect);
        w.write(a.damageSchool);
        w.writeString(a.vfxKind);
        w.writeString(a.hotkey);
        w.write(a.maxLevel);
        auto writeVec = [&](const std::vector<float>& v) {
            w.write<uint32_t>(static_cast<uint32_t>(v.size()));
            for (float f : v) w.write(f);
        };
        writeVec(a.damage);
        writeVec(a.heal);
        writeVec(a.manaCost);
        writeVec(a.cooldown);
        w.write(a.castRange);
        w.write(a.aoeRadius);
        w.writeString(a.applyBuffStr);
        w.write(a.buffDuration);
        w.write(a.castTimeSec);
        w.writeString(a.summonProtoId);
        w.write(a.summonCount);
        w.write(a.summonDurationSec);
        w.write(a.chainBounces);
        w.write(a.knockbackDist);
        w.write(a.shieldAmount);
        w.write<uint8_t>(a.isPassive ? 1 : 0);
        w.write<uint8_t>(a.isAura ? 1 : 0);
        w.write<uint8_t>(a.auraAffectsEnemies ? 1 : 0);
        w.write(a.resourceGenerate);
        w.write(a.comboDelta);
        w.writeString(a.sfxCast);
        w.write(a.zoneDurationSec);
        w.write(a.zoneIntervalSec);
        w.write<uint8_t>(a.triggersGcd ? 1 : 0);
        w.write<uint8_t>(a.interruptible ? 1 : 0);
        w.write(a.lockoutSec);
        w.write(a.weaponDmgPct);
        w.write(a.dispelMask);
        w.write(a.minRange);
        w.write(a.coneAngleDeg);
        w.write(a.maxTargets);
        w.write<uint8_t>(a.hitsAllies ? 1 : 0);
        w.write(a.lifestealRatio);
        w.write(a.threatBonus);
        w.write(a.coeffPct);
    }

    w.write<uint32_t>(static_cast<uint32_t>(buffs_.size()));
    for (const auto& b : buffs_) {
        w.writeString(b.idStr);
        w.writeString(b.nameKey);
        w.writeString(b.tipKey);
        w.writeString(b.artIcon);
        w.write(b.duration);
        w.write(b.moveSpeedPct);
        w.write(b.armorFlat);
        w.write(b.damagePct);
        w.write(b.attackSpeedPct);
        w.write(b.dotPerSec);
        w.write(b.dotSchool);
        w.write<uint8_t>(b.isPolymorph ? 1 : 0);
        w.write<uint8_t>(b.isRooted ? 1 : 0);
        w.write<uint8_t>(b.breakOnDamage ? 1 : 0);
        w.write<uint8_t>(b.isStunned ? 1 : 0);
        w.write<uint8_t>(b.isSilenced ? 1 : 0);
        w.write<uint8_t>(b.isDisarmed ? 1 : 0);
        w.write<uint8_t>(b.isTaunted ? 1 : 0);
        w.write<uint8_t>(b.isInvulnerable ? 1 : 0);
        w.write<uint8_t>(b.isStealth ? 1 : 0);
        w.write<uint8_t>(b.isHarmful ? 1 : 0);
        w.write(b.dispelType);
        w.write(b.maxStacks);
        w.write(b.stackRule);
        w.write(b.shieldAbsorb);
        w.writeString(b.formGroup);
        w.write(b.threatPct);
        w.write(b.spellHastePct);
        w.write(b.meleeHastePct);
        w.write(b.rangedHastePct);
        w.write(b.hastePct);
    }

    w.write<uint32_t>(static_cast<uint32_t>(items_.size()));
    for (const auto& it : items_) {
        w.writeString(it.idStr);
        w.writeString(it.nameKey);
        w.writeString(it.itemKind);
        w.write(it.rarity);
        w.write(it.itemLevel);
        w.write(it.equipSlot);
        w.write(it.armorClass);
        w.write(it.handedness);
        w.write(it.weaponMinDmg);
        w.write(it.weaponMaxDmg);
        w.write(it.weaponAttackSpeed);
        w.write(it.weaponRangeBonus);
        w.writeString(it.armorTypeGrant);
        w.write(it.blockChance);
        w.write(it.blockValue);
        w.write(it.bonusMagicResist);
        w.writeString(it.setIdStr);
        w.writeString(it.classRestriction);
        w.write(it.goldCost);
        w.write(it.lumberCost);
        w.write(it.maxCharges);
        w.write(it.maxStack);
        w.write(it.bonusHp);
        w.write(it.bonusMana);
        w.write(it.bonusStr);
        w.write(it.bonusAgi);
        w.write(it.bonusInt);
        w.write(it.bonusSta);
        w.write(it.bonusSpi);
        w.write(it.bonusDamage);
        w.write(it.bonusAttackPower);
        w.write(it.bonusSpellDamage);
        w.write(it.bonusArmor);
        w.write(it.bonusSpeedPct);
        w.write(it.bonusAspdPct);
        w.write(it.bonusCrit);
        w.write(it.bonusCritDamage);
        w.write(it.bonusDodge);
        w.write(it.bonusHit);
        w.write(it.bonusSpellHit);
        w.write(it.healOnUse);
        w.write(it.manaOnUse);
        w.writeString(it.useBuffStr);
        w.writeString(JoinCsv(it.recipeInputs));
        w.write(it.maxDurability);
        w.writeString(it.weaponModel);
        w.writeString(it.teachesMount);
        w.writeString(it.teachesGlyph);
        w.writeString(it.socketRune);
        w.write(it.runeSockets);
        w.writeString(it.reqFaction);
        w.write(it.reqStandingMin);
        w.writeString(it.shopReqFaction);
        w.write(it.shopReqStandingMin);
        w.write(it.weaponType);
        w.write(it.bonusSpellHaste);
        w.write(it.bonusMeleeHaste);
        w.write(it.bonusRangedHaste);
        w.write(it.bonusHaste);
        w.write(it.bonusWeaponSkillType);
        w.write(it.bonusWeaponSkill);
        w.writeString(it.grantAbilityId);
        w.writeString(it.bindType);
        w.write(it.reqHeroLevel);
        w.write(it.addRuneSocket);
        w.write(it.healPctOnUse);
        w.write(it.manaPctOnUse);
        w.write(it.useCooldownSec);
        w.write(it.bonusResilience);
    }

    w.write<uint32_t>(static_cast<uint32_t>(sets_.size()));
    for (const auto& s : sets_) {
        w.writeString(s.idStr);
        w.writeString(s.nameKey);
        w.write(s.pieces2Hp);
        w.write(s.pieces2Armor);
        w.write(s.pieces2Crit);
        w.write(s.pieces2AspdPct);
        w.write(s.pieces4DmgPct);
        w.write(s.pieces4SpeedPct);
        w.write(s.pieces4MagicRes);
        w.write(s.pieces4HpRegen);
        w.write(s.pieces6Hp);
        w.write(s.pieces6Armor);
        w.write(s.pieces6Crit);
        w.write(s.pieces6AspdPct);
        w.write(s.pieces6DmgPct);
        w.write(s.pieces6SpeedPct);
        w.write(s.pieces6MagicRes);
        w.write(s.pieces6HpRegen);
        w.write(s.pieces6Str);
        w.write(s.pieces6Agi);
        w.write(s.pieces6Int);
        w.write(s.pieces6Sta);
        w.write(s.pieces6Spi);
        w.write(s.pieces2Hit);
        w.write(s.pieces4Hit);
        w.write(s.pieces6Hit);
        w.write(s.pieces2SpellHit);
        w.write(s.pieces4SpellHit);
        w.write(s.pieces6SpellHit);
        w.write(s.pieces2AttackPower);
        w.write(s.pieces4AttackPower);
        w.write(s.pieces6AttackPower);
        w.write(s.pieces2SpellDamage);
        w.write(s.pieces4SpellDamage);
        w.write(s.pieces6SpellDamage);
        w.write(s.pieces4CritDamage);
        w.write(s.pieces6CritDamage);
        w.write(s.pieces2Haste);
        w.write(s.pieces4Haste);
        w.write(s.pieces6Haste);
        w.write(s.pieces2SpellHaste);
        w.write(s.pieces4SpellHaste);
        w.write(s.pieces6SpellHaste);
        w.write(s.pieces2Resilience);
        w.write(s.pieces4Resilience);
        w.write(s.pieces6Resilience);
    }

    w.write<uint32_t>(static_cast<uint32_t>(enchants_.size()));
    for (const auto& en : enchants_) {
        w.writeString(en.idStr);
        w.writeString(en.nameKey);
        w.writeString(en.targetCategory);
        w.write(en.glowColor);
        w.write(en.bonusDamage);
        w.write(en.bonusAttackPower);
        w.write(en.bonusSpellDamage);
        w.write(en.bonusAspdPct);
        w.write(en.bonusArmor);
        w.write(en.bonusHp);
        w.write(en.bonusMagicResist);
        w.write(en.bonusStr);
        w.write(en.bonusAgi);
        w.write(en.bonusSta);
        w.write(en.bonusSpi);
        w.write(en.bonusSpeedPct);
        w.write(en.bonusCrit);
        w.write(en.bonusCritDamage);
        w.write(en.bonusDodge);
        w.write(en.bonusHit);
        w.write(en.bonusSpellHit);
        w.writeString(en.onHitBuffStr);
        w.write(en.onHitLifesteal);
        w.write(en.bonusSpellHaste);
        w.write(en.bonusMeleeHaste);
        w.write(en.bonusRangedHaste);
        w.write(en.bonusHaste);
        w.write(en.bonusWeaponSkill);
        w.write(en.procChance);
        w.write(en.procCooldownSec);
        w.writeString(en.procSelfBuffStr);
        w.write(en.procGlowSec);
        w.writeString(FormatMaterialCost(en.materialCost));
        w.write(en.goldCost);
    }

    w.write<uint32_t>(static_cast<uint32_t>(talents_.size()));
    for (const auto& t : talents_) {
        w.writeString(t.idStr);
        w.writeString(t.nameKey);
        w.writeString(t.branch);
        w.writeString(t.classRestriction);
        w.write(t.tier);
        w.write(t.maxRank);
        w.write(t.reqHeroLevel);
        w.writeString(t.prereqTalentStr);
        w.write(t.strPerRank);
        w.write(t.agiPerRank);
        w.write(t.intPerRank);
        w.write(t.staPerRank);
        w.write(t.spiPerRank);
        w.write(t.hpPerRank);
        w.write(t.dmgPctPerRank);
        w.write(t.armorPerRank);
        w.write(t.critPerRank);
        w.write(t.dodgePerRank);
        w.write(t.spellPwrPerRank);
        w.write(t.attackPowerPerRank);
        w.write(t.spellDamagePerRank);
        w.write(t.hitPerRank);
        w.write(t.spellHitPerRank);
        w.write(t.reqBranchPoints);
        w.writeString(t.enhanceAbilityStr);
        w.write(t.abilityDmgPctPerRank);
        w.write(t.abilityCdPctPerRank);
        w.write(t.abilityManaPctPerRank);
        w.write(t.abilityCritPerRank);
        w.write(t.abilityRadiusPctPerRank);
        w.write(t.abilityRangePctPerRank);
        w.write(t.abilityCastTimePctPerRank);
        w.writeString(t.unlockAbilityStr);
        w.write(t.spellHastePerRank);
        w.write(t.meleeHastePerRank);
        w.write(t.rangedHastePerRank);
        w.write(t.hastePerRank);
        w.write(t.weaponSkillPerRank);
        w.write(t.parryPerRank);
        w.write(t.blockChancePerRank);
        w.write(t.blockValuePerRank);
        w.write(t.healPctPerRank);
        w.write(t.spellDurationPctPerRank);
        w.write(t.mp5PerRank);
        w.write(t.threatPctPerRank);
    }

    w.write<uint32_t>(static_cast<uint32_t>(lootTables_.size()));
    for (const auto& lt : lootTables_) {
        w.writeString(lt.idStr);
        w.writeString(lt.nameKey);
        w.write(lt.dropRolls);
        w.write<uint32_t>(static_cast<uint32_t>(lt.entries.size()));
        for (const auto& le : lt.entries) {
            w.writeString(le.itemId);
            w.write(le.chance);
        }
    }

    w.write<uint32_t>(static_cast<uint32_t>(upgrades_.size()));
    for (const auto& up : upgrades_) {
        w.writeString(up.idStr);
        w.writeString(up.nameKey);
        w.write(up.maxLevel);
        w.write(up.goldCost);
        w.write(up.lumberCost);
        w.write(up.damagePerLevel);
        w.write(up.armorPerLevel);
        w.write(up.spellPwrPerLevel);
        w.writeString(JoinCsv(up.requiresBuildings));
        w.writeString(JoinCsv(up.requiresUpgrades));
    }

    // v11: Doodads, Destructibles, Projectiles, Sounds
    w.write<uint32_t>(static_cast<uint32_t>(doodads_.size()));
    for (const auto& d : doodads_) {
        w.writeString(d.idStr);
        w.writeString(d.nameKey);
        w.writeString(d.modelKind);
        w.writeString(d.categoryTag);
        w.write(d.tint);
        w.write(d.defaultScale);
        w.write(d.minScale);
        w.write(d.maxScale);
        w.write<uint8_t>(d.randomYaw ? 1 : 0);
        w.write<uint8_t>(d.castsShadow ? 1 : 0);
        w.write<uint8_t>(d.blocksPath ? 1 : 0);
        w.write(d.collisionRadius);
        w.write<uint8_t>(d.walkableTop ? 1 : 0);
    }

    w.write<uint32_t>(static_cast<uint32_t>(destructibles_.size()));
    for (const auto& ds : destructibles_) {
        w.writeString(ds.idStr);
        w.writeString(ds.nameKey);
        w.writeString(ds.modelKind);
        w.write(ds.tint);
        w.write(ds.scale);
        w.write(ds.maxHp);
        w.write(ds.armor);
        w.write(ds.armorType);
        w.write(ds.collisionRadius);
        w.write<uint8_t>(ds.blocksPath ? 1 : 0);
        w.write<uint8_t>(ds.blocksSight ? 1 : 0);
        w.write(ds.lumberYield);
        w.writeString(ds.lootTableId);
        w.write(ds.explosionRadius);
        w.write(ds.explosionDamage);
        w.writeString(ds.sfxHit);
        w.writeString(ds.sfxDeath);
        w.write<uint32_t>(static_cast<uint32_t>(ds.inlineDrops.size()));
        for (const auto& drop : ds.inlineDrops) {
            w.writeString(drop.itemId);
            w.write(drop.chance);
        }
    }

    w.write<uint32_t>(static_cast<uint32_t>(projectiles_.size()));
    for (const auto& pr : projectiles_) {
        w.writeString(pr.idStr);
        w.writeString(pr.nameKey);
        w.writeString(pr.modelKind);
        w.writeString(pr.vfxKind);
        w.write(pr.tint);
        w.write(pr.speed);
        w.write(pr.arcHeight);
        w.write<uint8_t>(pr.homing ? 1 : 0);
        w.write(pr.collisionRadius);
        w.write(pr.splashRadius);
        w.write(pr.pierceCount);
        w.writeString(pr.impactBuffStr);
        w.writeString(pr.sfxLaunch);
        w.writeString(pr.sfxImpact);
    }

    w.write<uint32_t>(static_cast<uint32_t>(sounds_.size()));
    for (const auto& sn : sounds_) {
        w.writeString(sn.idStr);
        w.writeString(sn.nameKey);
        w.writeString(sn.clipId);
        w.writeString(sn.filePath);
        w.writeString(sn.channel);
        w.write(sn.volume);
        w.write(sn.pitch);
        w.write(sn.pitchVariance);
        w.write<uint8_t>(sn.is3D ? 1 : 0);
        w.write(sn.minDistance);
        w.write(sn.maxDistance);
        w.write<uint8_t>(sn.loop ? 1 : 0);
        w.write(sn.priority);
    }

    // v37: mounts / factions / glyphs / runes
    w.write<uint32_t>(static_cast<uint32_t>(mounts_.size()));
    for (const auto& m : mounts_) {
        w.writeString(m.idStr);
        w.writeString(m.nameKey);
        w.writeString(m.descKey);
        w.writeString(m.icon);
        w.writeString(m.modelKind);
        w.write(m.riderHeight);
        w.write(m.scale);
        w.write(m.speedPct);
        w.write<uint8_t>(m.canFly ? 1 : 0);
        w.write(m.castTimeSec);
        w.write<uint8_t>(m.dismountOnDamage ? 1 : 0);
        w.write<uint8_t>(m.dismountInCombat ? 1 : 0);
        w.write(m.levelRequired);
        w.writeString(m.reqFaction);
        w.write(m.reqStandingMin);
    }
    w.write<uint32_t>(static_cast<uint32_t>(factions_.size()));
    for (const auto& f : factions_) {
        w.writeString(f.idStr);
        w.writeString(f.nameKey);
        w.writeString(f.descKey);
        w.writeString(f.icon);
        w.write(f.color);
        w.writeString(f.group);
        w.write(f.initialRep);
        w.write<uint8_t>(f.visible ? 1 : 0);
    }
    w.write<uint32_t>(static_cast<uint32_t>(glyphs_.size()));
    for (const auto& g : glyphs_) {
        w.writeString(g.idStr);
        w.writeString(g.nameKey);
        w.writeString(g.descKey);
        w.writeString(g.icon);
        w.writeString(g.glyphType);
        w.writeString(g.classRestriction);
        w.write(g.reqHeroLevel);
        w.writeString(g.enhanceAbilityId);
        w.writeString(g.unlockAbilityId);
        w.write(g.abilityDmgPct);
        w.write(g.abilityCdPct);
        w.write(g.abilityManaPct);
        w.write(g.abilityCrit);
        w.write(g.abilityRadiusPct);
        w.write(g.abilityRangePct);
        w.write(g.abilityCastTimePct);
        w.write(g.bonusStr);
        w.write(g.bonusAgi);
        w.write(g.bonusInt);
        w.write(g.bonusSta);
        w.write(g.bonusSpi);
        w.write(g.bonusHp);
        w.write(g.bonusDamagePct);
        w.write(g.bonusCrit);
    }
    w.write<uint32_t>(static_cast<uint32_t>(runes_.size()));
    for (const auto& rn : runes_) {
        w.writeString(rn.idStr);
        w.writeString(rn.nameKey);
        w.writeString(rn.descKey);
        w.writeString(rn.icon);
        w.writeString(rn.runeType);
        w.write(rn.tier);
        w.writeString(rn.classRestriction);
        w.write(rn.bonusDamage);
        w.write(rn.bonusAttackPower);
        w.write(rn.bonusSpellDamage);
        w.write(rn.bonusAspdPct);
        w.write(rn.bonusArmor);
        w.write(rn.bonusHp);
        w.write(rn.bonusMagicResist);
        w.write(rn.bonusStr);
        w.write(rn.bonusAgi);
        w.write(rn.bonusSta);
        w.write(rn.bonusSpi);
        w.write(rn.bonusSpeedPct);
        w.write(rn.bonusCrit);
        w.write(rn.bonusDodge);
        w.write(rn.bonusHit);
        w.write(rn.bonusSpellHit);
        w.write(rn.bonusCritDamage);
        w.writeString(rn.onHitBuffStr);
        w.write(rn.onHitLifesteal);
        w.write(rn.bonusSpellHaste);
        w.write(rn.bonusMeleeHaste);
        w.write(rn.bonusRangedHaste);
        w.write(rn.bonusHaste);
        w.write(rn.bonusWeaponSkill);
        w.write(rn.procChance);
        w.write(rn.procCooldownSec);
        w.writeString(rn.procSelfBuffStr);
        w.write(rn.procGlowSec);
        w.writeString(FormatMaterialCost(rn.materialCost));
        w.write(rn.goldCost);
        w.write(rn.bonusInt);
        w.write(rn.bonusMp5);
    }

    // StringTable
    const auto& st = strings_.raw();
    w.write<uint32_t>(static_cast<uint32_t>(st.size()));
    for (const auto& [loc, map] : st) {
        w.writeString(loc);
        w.write<uint32_t>(static_cast<uint32_t>(map.size()));
        for (const auto& [k, v] : map) {
            w.writeString(k);
            w.writeString(v);
        }
    }

    return w.takeBuffer();
}

bool BakedObjectDB::deserializeBinary(std::span<const uint8_t> bytes) {
    if (deserializeBinaryImpl(bytes)) return true;
    // Corrupt payload: leave the object empty instead of half-populated.
    *this = BakedObjectDB{};
    return false;
}

bool BakedObjectDB::deserializeBinaryImpl(std::span<const uint8_t> bytes) {
    BinaryReader r(bytes);
    uint32_t magic = 0, version = 0;
    if (!r.read(magic) || magic != kMagic) return false;
    if (!r.read(version) || (version < 9 || version > kVersion)) return false;
    const bool hasV10 = (version >= 10);
    const bool hasV11 = (version >= 11);
    const bool hasV12 = (version >= 12);
    const bool hasV13 = (version >= 13);
    const bool hasV14 = (version >= 14);
    const bool hasV15 = (version >= 15);
    const bool hasV16 = (version >= 16);
    const bool hasV17 = (version >= 17);
    const bool hasV18 = (version >= 18);
    const bool hasV19 = (version >= 19);
    const bool hasV20 = (version >= 20);
    const bool hasV21 = (version >= 21);
    const bool hasV22 = (version >= 22);
    const bool hasV23 = (version >= 23);
    const bool hasV24 = (version >= 24);
    const bool hasV25 = (version >= 25);
    const bool hasV26 = (version >= 26);
    const bool hasV27 = (version >= 27);
    const bool hasV28 = (version >= 28);
    const bool hasV29 = (version >= 29);
    const bool hasV30 = (version >= 30);
    const bool hasV31 = (version >= 31);
    const bool hasV32 = (version >= 32);
    const bool hasV33 = (version >= 33);
    const bool hasV34 = (version >= 34);
    const bool hasV35 = (version >= 35);
    const bool hasV36 = (version >= 36);
    const bool hasV37 = (version >= 37);
    const bool hasV38 = (version >= 38);
    const bool hasV39 = (version >= 39);
    const bool hasV40 = (version >= 40);
    const bool hasV41 = (version >= 41);
    const bool hasV42 = (version >= 42);
    const bool hasV43 = (version >= 43);
    const bool hasV44 = (version >= 44);
    const bool hasV45 = (version >= 45);
    const bool hasV46 = (version >= 46);
    const bool hasV47 = (version >= 47);
    const bool hasV48 = (version >= 48);
    const bool hasV49 = (version >= 49);
    const bool hasV50 = (version >= 50);
    const bool hasV51 = (version >= 51);

    uint32_t unitCount = 0;
    if (!r.read(unitCount)) return false;
    units_.clear();
    units_.reserve(std::min<std::size_t>(unitCount, r.remaining()));
    for (uint32_t i = 0; i < unitCount; ++i) {
        BakedUnitProto u;
        uint8_t isStruct = 0, isHero = 0, isShop = 0, isWorker = 0, isTownHall = 0, isGoldMine = 0, hasTS = 0;
        std::string abCsv, shopCsv, trainCsv, reqBldCsv, reqUpgCsv;
        if (!r.readString(u.idStr) || !r.readString(u.nameKey) || !r.readString(u.modelKind) ||
            !r.read(u.tint) || !r.read(u.scale) || !r.read(u.maxHp) || !r.read(u.maxMana) ||
            !r.read(u.hpRegen) || !r.read(u.manaRegen) || !r.readString(u.primaryAttr) ||
            !r.read(u.baseStr) || !r.read(u.baseAgi) || !r.read(u.baseInt) ||
            (hasV10 && (!r.read(u.baseSta) || !r.read(u.baseSpi))) ||
            !r.read(u.strPerLevel) || !r.read(u.agiPerLevel) || !r.read(u.intPerLevel) ||
            (hasV10 && (!r.read(u.staPerLevel) || !r.read(u.spiPerLevel))) ||
            !r.read(u.moveSpeed) || !r.read(u.collisionRadius) || !r.read(u.mass) ||
            !r.read(u.armor) || !r.read(u.armorType) ||
            (hasV10 && !r.read(u.dodgeChance)) || !r.read(u.magicResist) || !r.read(u.damageType) ||
            !r.read(u.attackDamage) || !r.read(u.attackRange) ||
            !r.read(u.attackCooldown) || (hasV13 && !r.read(u.attackPoint)) ||
            !r.read(u.acquireRange) || !r.read(u.critChance) ||
            !r.read(u.critMult) || !r.read(u.projectileSpeed) ||
            !r.read(u.aiProfile) || !r.read(u.leashRange) || !r.read(u.fleeHpRatio) ||
            !r.read(u.bountyGold) ||
            !r.read(u.bountyExp) || (hasV13 && !r.read(u.corpseDecay)) ||
            !r.readString(u.lootTableId) || !r.read(isShop) || !r.readString(shopCsv) ||
            !r.read(u.goldCost) || !r.read(u.lumberCost) || !r.read(u.foodCost) || !r.read(u.foodProvided) ||
            !r.read(u.buildTimeSec) || !r.read(isWorker) || !r.read(isTownHall) || !r.read(isGoldMine) || !r.readString(trainCsv) ||
            !r.read(isStruct) || !r.read(isHero) ||
            !r.read(u.heroClass) || !r.read(u.resourceType) || !r.read(u.armorProficiency) || !r.read(u.sightRange) ||
            !r.read(hasTS) || !r.read(u.trueSightRange) || !r.readString(u.sfxAttack) || !r.readString(u.sfxDeath) ||
            !r.readString(u.defaultAbilityStr) || !r.readString(abCsv) ||
            (hasV18 && (!r.read(u.unitLevel) || !r.read(u.unitRank))) ||
            (hasV19 && (!r.readString(reqBldCsv) || !r.readString(reqUpgCsv))) ||
            (hasV20 && !r.readString(u.voiceSet)) ||
            (hasV23 && !r.read(u.movementType)) ||
            (hasV24 && !r.readString(u.artIcon))) {
            return false;
        }
        u.hasTrueSight = hasTS != 0;
        u.isShop = isShop != 0;
        u.shopItems = SplitCsv(shopCsv);
        u.isWorker = isWorker != 0;
        u.isTownHall = isTownHall != 0;
        u.isGoldMine = isGoldMine != 0;
        u.trainUnits = SplitCsv(trainCsv);
        u.requiresBuildings = SplitCsv(reqBldCsv);
        u.requiresUpgrades = SplitCsv(reqUpgCsv);
        u.isStructure = isStruct != 0;
        u.isHero = isHero != 0;
        u.abilityList = SplitCsv(abCsv);
        if (hasV24) {
            uint32_t dropCount = 0;
            if (!r.read(dropCount)) return false;
            u.inlineDrops.reserve(std::min<std::size_t>(dropCount, r.remaining()));
            for (uint32_t d = 0; d < dropCount; ++d) {
                InlineDropEntry drop;
                if (!r.readString(drop.itemId) || !r.read(drop.chance)) return false;
                u.inlineDrops.push_back(std::move(drop));
            }
        }
        if (hasV29) {
            if (!r.read(u.bossEnrageSec)) return false;
            uint32_t phCount = 0;
            if (!r.read(phCount)) return false;
            if (phCount > r.remaining() / 8u) return false;
            u.bossPhases.reserve(phCount);
            for (uint32_t k = 0; k < phCount; ++k) {
                BossPhaseDef ph;
                if (!r.read(ph.hpThreshold) || !r.readString(ph.abilityId) || !r.readString(ph.banner)) return false;
                u.bossPhases.push_back(std::move(ph));
            }
        }
        if (hasV35 && !r.readString(u.aiScript)) return false;
        if (hasV37 && (!r.readString(u.factionId) || !r.read(u.repKillAmount))) return false;
        if (hasV44) {
            uint8_t isEnch = 0;
            if (!r.read(isEnch)) return false;
            u.isEnchanter = isEnch != 0;
        }
        if (hasV49 && !r.read(u.resilience)) return false;
        units_.push_back(std::move(u));
    }

    uint32_t abCount = 0;
    if (!r.read(abCount)) return false;
    abilities_.clear();
    abilities_.reserve(std::min<std::size_t>(abCount, r.remaining()));
    for (uint32_t i = 0; i < abCount; ++i) {
        BakedAbilityProto a;
        if (!r.readString(a.idStr) || !r.readString(a.nameKey) || !r.readString(a.targetType) ||
            !r.readString(a.spellEffect) || !r.read(a.damageSchool) || !r.readString(a.vfxKind) ||
            !r.readString(a.hotkey) || !r.read(a.maxLevel)) return false;
        auto readVec = [&](std::vector<float>& dst) {
            uint32_t n = 0;
            if (!r.read(n)) return false;
            if (n > r.remaining() / sizeof(float)) return false;
            dst.resize(n);
            for (uint32_t k = 0; k < n; ++k) if (!r.read(dst[k])) return false;
            return true;
        };
        uint8_t isPas = 0, isAur = 0, aurEn = 0;
        if (!readVec(a.damage) || !readVec(a.heal) || !readVec(a.manaCost) || !readVec(a.cooldown) ||
            !r.read(a.castRange) || !r.read(a.aoeRadius) || !r.readString(a.applyBuffStr) ||
            !r.read(a.buffDuration) || !r.read(a.castTimeSec) || !r.readString(a.summonProtoId) ||
            !r.read(a.summonCount) || !r.read(a.summonDurationSec) || !r.read(a.chainBounces) ||
            !r.read(a.knockbackDist) || !r.read(a.shieldAmount) || !r.read(isPas) || !r.read(isAur) ||
            !r.read(aurEn) || !r.read(a.resourceGenerate) || !r.read(a.comboDelta) || !r.readString(a.sfxCast)) {
            return false;
        }
        if (hasV22 && (!r.read(a.zoneDurationSec) || !r.read(a.zoneIntervalSec))) return false;
        if (hasV25) {
            uint8_t trigGcd = 1, interr = 1;
            if (!r.read(trigGcd) || !r.read(interr) || !r.read(a.lockoutSec)) return false;
            a.triggersGcd = trigGcd != 0;
            a.interruptible = interr != 0;
        }
        if (hasV26 && !r.read(a.weaponDmgPct)) return false;
        if (hasV31 && !r.read(a.dispelMask)) return false;
        if (hasV32) {
            uint8_t hitsAllies = 0;
            if (!r.read(a.minRange) || !r.read(a.coneAngleDeg) || !r.read(a.maxTargets) || !r.read(hitsAllies)) {
                return false;
            }
            a.hitsAllies = hitsAllies != 0;
        } else {
            // Legacy strings fold into the v32 implicit-target enum.
            const std::string rawTarget = a.targetType;
            bool legacyHitsAllies = false;
            a.targetType = NormalizeAbilityTargetType(rawTarget, a.spellEffect, legacyHitsAllies);
            a.hitsAllies = legacyHitsAllies;
        }
        if (hasV36 && !r.read(a.lifestealRatio)) return false;
        if (hasV43 && !r.read(a.threatBonus)) return false;
        if (hasV51 && !r.read(a.coeffPct)) return false;
        a.isPassive = isPas != 0;
        a.isAura = isAur != 0;
        a.auraAffectsEnemies = aurEn != 0;
        abilities_.push_back(std::move(a));
    }

    uint32_t buffCount = 0;
    if (!r.read(buffCount)) return false;
    buffs_.clear();
    buffs_.reserve(std::min<std::size_t>(buffCount, r.remaining()));
    for (uint32_t i = 0; i < buffCount; ++i) {
        BakedBuffProto b;
        uint8_t poly = 0, rooted = 0, brk = 0, stun = 0, sil = 0, dis = 0, tnt = 0, inv = 0, stl = 0, harm = 1;
        if (!r.readString(b.idStr) || !r.readString(b.nameKey) ||
            (hasV24 && (!r.readString(b.tipKey) || !r.readString(b.artIcon))) ||
            !r.read(b.duration) ||
            !r.read(b.moveSpeedPct) || !r.read(b.armorFlat) || !r.read(b.damagePct) ||
            !r.read(b.attackSpeedPct) || !r.read(b.dotPerSec) || !r.read(b.dotSchool) ||
            !r.read(poly) || !r.read(rooted) || !r.read(brk) ||
            !r.read(stun) || !r.read(sil) || !r.read(dis) || !r.read(tnt) ||
            !r.read(inv) || !r.read(stl) || !r.read(harm)) {
            return false;
        }
        if (hasV21 && !r.read(b.dispelType)) return false;
        if (!r.read(b.maxStacks) || (hasV24 && !r.read(b.stackRule)) || !r.read(b.shieldAbsorb) ||
            (hasV30 && !r.readString(b.formGroup)) || (hasV31 && !r.read(b.threatPct)) ||
            (hasV39 && (!r.read(b.spellHastePct) || !r.read(b.meleeHastePct) ||
                        !r.read(b.rangedHastePct) || !r.read(b.hastePct)))) {
            return false;
        }
        b.isPolymorph = poly != 0;
        b.isRooted = rooted != 0;
        b.breakOnDamage = brk != 0;
        b.isStunned = stun != 0;
        b.isSilenced = sil != 0;
        b.isDisarmed = dis != 0;
        b.isTaunted = tnt != 0;
        b.isInvulnerable = inv != 0;
        b.isStealth = stl != 0;
        b.isHarmful = harm != 0;
        buffs_.push_back(std::move(b));
    }

    uint32_t itemCount = 0;
    if (!r.read(itemCount)) return false;
    items_.clear();
    items_.reserve(std::min<std::size_t>(itemCount, r.remaining()));
    for (uint32_t i = 0; i < itemCount; ++i) {
        BakedItemProto it;
        std::string recCsv;
        if (!r.readString(it.idStr) || !r.readString(it.nameKey) || !r.readString(it.itemKind) ||
            !r.read(it.rarity) || !r.read(it.itemLevel) ||
            !r.read(it.equipSlot) || !r.read(it.armorClass) || !r.read(it.handedness) || !r.read(it.weaponMinDmg) ||
            !r.read(it.weaponMaxDmg) || !r.read(it.weaponAttackSpeed) || !r.read(it.weaponRangeBonus) ||
            !r.readString(it.armorTypeGrant) || !r.read(it.blockChance) || !r.read(it.blockValue) ||
            !r.read(it.bonusMagicResist) || !r.readString(it.setIdStr) ||
            (hasV28 && !r.readString(it.classRestriction)) ||
            !r.read(it.goldCost) || !r.read(it.lumberCost) || !r.read(it.maxCharges) ||
            (hasV13 && !r.read(it.maxStack)) || !r.read(it.bonusHp) || !r.read(it.bonusMana) ||
            !r.read(it.bonusStr) || !r.read(it.bonusAgi) || !r.read(it.bonusInt) ||
            (hasV10 && (!r.read(it.bonusSta) || !r.read(it.bonusSpi))) ||
            !r.read(it.bonusDamage) ||
            (hasV15 && (!r.read(it.bonusAttackPower) || !r.read(it.bonusSpellDamage))) ||
            !r.read(it.bonusArmor) || !r.read(it.bonusSpeedPct) ||
            !r.read(it.bonusAspdPct) || !r.read(it.bonusCrit) ||
            (hasV18 && !r.read(it.bonusCritDamage)) ||
            (hasV10 && !r.read(it.bonusDodge)) ||
            (hasV16 && (!r.read(it.bonusHit) || !r.read(it.bonusSpellHit))) ||
            !r.read(it.healOnUse) || !r.read(it.manaOnUse) ||
            !r.readString(it.useBuffStr) || !r.readString(recCsv)) {
            return false;
        }
        it.recipeInputs = SplitCsv(recCsv);
        if (hasV33 && !r.read(it.maxDurability)) return false;
        if (hasV36 && !r.readString(it.weaponModel)) return false;
        if (hasV37 && (!r.readString(it.teachesMount) || !r.readString(it.teachesGlyph) ||
                       !r.readString(it.socketRune) || !r.read(it.runeSockets) ||
                       !r.readString(it.reqFaction) || !r.read(it.reqStandingMin))) {
            return false;
        }
        if (hasV38 && (!r.readString(it.shopReqFaction) || !r.read(it.shopReqStandingMin))) return false;
        if (hasV39) {
            if (!r.read(it.weaponType) || !r.read(it.bonusSpellHaste) || !r.read(it.bonusMeleeHaste) ||
                !r.read(it.bonusRangedHaste) || !r.read(it.bonusHaste) || !r.read(it.bonusWeaponSkillType) ||
                !r.read(it.bonusWeaponSkill) || !r.readString(it.grantAbilityId)) {
                return false;
            }
        }
        if (hasV41 && !r.readString(it.bindType)) return false;
        if (hasV45 && !r.read(it.reqHeroLevel)) return false;
        if (hasV46 && !r.read(it.addRuneSocket)) return false;
        if (hasV48 && (!r.read(it.healPctOnUse) || !r.read(it.manaPctOnUse) || !r.read(it.useCooldownSec))) {
            return false;
        }
        if (hasV49 && !r.read(it.bonusResilience)) return false;
        if (it.weaponType == WeaponType::None) {
            it.weaponType = InferWeaponTypeFromItem(it.idStr, it.nameKey, it.handedness, it.weaponRangeBonus);
        }
        items_.push_back(std::move(it));
    }

    uint32_t setCount = 0;
    if (!r.read(setCount)) return false;
    sets_.clear();
    sets_.reserve(std::min<std::size_t>(setCount, r.remaining()));
    for (uint32_t i = 0; i < setCount; ++i) {
        BakedSetProto s;
        if (!r.readString(s.idStr) || !r.readString(s.nameKey) || !r.read(s.pieces2Hp) ||
            !r.read(s.pieces2Armor) || !r.read(s.pieces2Crit) || !r.read(s.pieces2AspdPct) ||
            !r.read(s.pieces4DmgPct) || !r.read(s.pieces4SpeedPct) || !r.read(s.pieces4MagicRes) ||
            !r.read(s.pieces4HpRegen) ||
            (hasV14 && (!r.read(s.pieces6Hp) || !r.read(s.pieces6Armor) || !r.read(s.pieces6Crit) ||
                        !r.read(s.pieces6AspdPct) || !r.read(s.pieces6DmgPct) || !r.read(s.pieces6SpeedPct) ||
                        !r.read(s.pieces6MagicRes) || !r.read(s.pieces6HpRegen) || !r.read(s.pieces6Str) ||
                        !r.read(s.pieces6Agi) || !r.read(s.pieces6Int) || !r.read(s.pieces6Sta) || !r.read(s.pieces6Spi))) ||
            (hasV16 && (!r.read(s.pieces2Hit) || !r.read(s.pieces4Hit) || !r.read(s.pieces6Hit) ||
                        !r.read(s.pieces2SpellHit) || !r.read(s.pieces4SpellHit) || !r.read(s.pieces6SpellHit))) ||
            (hasV17 && (!r.read(s.pieces2AttackPower) || !r.read(s.pieces4AttackPower) || !r.read(s.pieces6AttackPower) ||
                        !r.read(s.pieces2SpellDamage) || !r.read(s.pieces4SpellDamage) || !r.read(s.pieces6SpellDamage))) ||
            (hasV18 && (!r.read(s.pieces4CritDamage) || !r.read(s.pieces6CritDamage))) ||
            (hasV39 && (!r.read(s.pieces2Haste) || !r.read(s.pieces4Haste) || !r.read(s.pieces6Haste) ||
                        !r.read(s.pieces2SpellHaste) || !r.read(s.pieces4SpellHaste) || !r.read(s.pieces6SpellHaste))) ||
            (hasV50 && (!r.read(s.pieces2Resilience) || !r.read(s.pieces4Resilience) || !r.read(s.pieces6Resilience)))) {
            return false;
        }
        sets_.push_back(std::move(s));
    }

    uint32_t enchCount = 0;
    if (!r.read(enchCount)) return false;
    enchants_.clear();
    enchants_.reserve(std::min<std::size_t>(enchCount, r.remaining()));
    for (uint32_t i = 0; i < enchCount; ++i) {
        BakedEnchantProto en;
        if (!r.readString(en.idStr) || !r.readString(en.nameKey) || !r.readString(en.targetCategory) ||
            !r.read(en.glowColor) || !r.read(en.bonusDamage) ||
            (hasV15 && (!r.read(en.bonusAttackPower) || !r.read(en.bonusSpellDamage))) ||
            !r.read(en.bonusAspdPct) ||
            !r.read(en.bonusArmor) || !r.read(en.bonusHp) || !r.read(en.bonusMagicResist) ||
            !r.read(en.bonusStr) || !r.read(en.bonusAgi) ||
            (hasV10 && (!r.read(en.bonusSta) || !r.read(en.bonusSpi))) ||
            !r.read(en.bonusSpeedPct) || !r.read(en.bonusCrit) ||
            (hasV18 && !r.read(en.bonusCritDamage)) ||
            (hasV10 && !r.read(en.bonusDodge)) ||
            (hasV27 && (!r.read(en.bonusHit) || !r.read(en.bonusSpellHit))) ||
            !r.readString(en.onHitBuffStr) || !r.read(en.onHitLifesteal) ||
            (hasV39 && (!r.read(en.bonusSpellHaste) || !r.read(en.bonusMeleeHaste) ||
                        !r.read(en.bonusRangedHaste) || !r.read(en.bonusHaste) || !r.read(en.bonusWeaponSkill))) ||
            (hasV40 && (!r.read(en.procChance) || !r.read(en.procCooldownSec) ||
                        !r.readString(en.procSelfBuffStr) || !r.read(en.procGlowSec)))) {
            return false;
        }
        if (hasV44) {
            std::string costCsv;
            if (!r.readString(costCsv) || !r.read(en.goldCost)) return false;
            en.materialCost = ParseMaterialCost(costCsv);
        }
        enchants_.push_back(std::move(en));
    }

    uint32_t talCount = 0;
    if (!r.read(talCount)) return false;
    talents_.clear();
    talents_.reserve(std::min<std::size_t>(talCount, r.remaining()));
    for (uint32_t i = 0; i < talCount; ++i) {
        BakedTalentProto t;
        if (!r.readString(t.idStr) || !r.readString(t.nameKey) || !r.readString(t.branch) ||
            !r.readString(t.classRestriction) || !r.read(t.tier) || !r.read(t.maxRank) || !r.read(t.reqHeroLevel) ||
            !r.readString(t.prereqTalentStr) || !r.read(t.strPerRank) || !r.read(t.agiPerRank) ||
            !r.read(t.intPerRank) || (hasV10 && (!r.read(t.staPerRank) || !r.read(t.spiPerRank))) ||
            !r.read(t.hpPerRank) || !r.read(t.dmgPctPerRank) ||
            !r.read(t.armorPerRank) || !r.read(t.critPerRank) ||
            (hasV10 && !r.read(t.dodgePerRank)) || !r.read(t.spellPwrPerRank) ||
            (hasV16 && (!r.read(t.attackPowerPerRank) || !r.read(t.spellDamagePerRank) ||
                        !r.read(t.hitPerRank) || !r.read(t.spellHitPerRank))) ||
            (hasV17 && (!r.read(t.reqBranchPoints) || !r.readString(t.enhanceAbilityStr) ||
                        !r.read(t.abilityDmgPctPerRank) || !r.read(t.abilityCdPctPerRank) ||
                        !r.read(t.abilityManaPctPerRank) || !r.read(t.abilityCritPerRank) ||
                        (hasV34 && (!r.read(t.abilityRadiusPctPerRank) || !r.read(t.abilityRangePctPerRank) ||
                                    !r.read(t.abilityCastTimePctPerRank))) ||
                        !r.readString(t.unlockAbilityStr))) ||
            (hasV39 && (!r.read(t.spellHastePerRank) || !r.read(t.meleeHastePerRank) ||
                        !r.read(t.rangedHastePerRank) || !r.read(t.hastePerRank) || !r.read(t.weaponSkillPerRank))) ||
            (hasV42 && (!r.read(t.parryPerRank) || !r.read(t.blockChancePerRank) ||
                        !r.read(t.blockValuePerRank) || !r.read(t.healPctPerRank) ||
                        !r.read(t.spellDurationPctPerRank) || !r.read(t.mp5PerRank))) ||
            (hasV43 && !r.read(t.threatPctPerRank))) {
            return false;
        }
        talents_.push_back(std::move(t));
    }

    uint32_t lootCount = 0;
    if (!r.read(lootCount)) return false;
    lootTables_.clear();
    lootTables_.reserve(std::min<std::size_t>(lootCount, r.remaining()));
    for (uint32_t i = 0; i < lootCount; ++i) {
        BakedLootTableProto lt;
        uint32_t entryN = 0;
        if (!r.readString(lt.idStr) || !r.readString(lt.nameKey) || !r.read(lt.dropRolls) || !r.read(entryN)) return false;
        for (uint32_t k = 0; k < entryN; ++k) {
            BakedLootEntry le;
            if (!r.readString(le.itemId) || !r.read(le.chance)) return false;
            lt.entries.push_back(std::move(le));
        }
        lootTables_.push_back(std::move(lt));
    }

    uint32_t upgCount = 0;
    if (!r.read(upgCount)) return false;
    upgrades_.clear();
    upgrades_.reserve(std::min<std::size_t>(upgCount, r.remaining()));
    for (uint32_t i = 0; i < upgCount; ++i) {
        BakedUpgradeProto up;
        std::string reqBldCsv, reqUpgCsv;
        if (!r.readString(up.idStr) || !r.readString(up.nameKey) || !r.read(up.maxLevel) ||
            !r.read(up.goldCost) || !r.read(up.lumberCost) ||
            !r.read(up.damagePerLevel) || !r.read(up.armorPerLevel) || !r.read(up.spellPwrPerLevel) ||
            (hasV19 && (!r.readString(reqBldCsv) || !r.readString(reqUpgCsv)))) {
            return false;
        }
        up.requiresBuildings = SplitCsv(reqBldCsv);
        up.requiresUpgrades = SplitCsv(reqUpgCsv);
        upgrades_.push_back(std::move(up));
    }

    doodads_.clear();
    destructibles_.clear();
    projectiles_.clear();
    sounds_.clear();
    if (hasV11) {
        uint32_t doodCount = 0;
        if (!r.read(doodCount)) return false;
        doodads_.reserve(std::min<std::size_t>(doodCount, r.remaining()));
        for (uint32_t i = 0; i < doodCount; ++i) {
            BakedDoodadProto d;
            uint8_t ry = 1, cs = 1, bp = 1, wt = 0;
            if (!r.readString(d.idStr) || !r.readString(d.nameKey) || !r.readString(d.modelKind) ||
                !r.readString(d.categoryTag) || !r.read(d.tint) || !r.read(d.defaultScale) ||
                !r.read(d.minScale) || !r.read(d.maxScale) || !r.read(ry) || !r.read(cs) ||
                !r.read(bp) || !r.read(d.collisionRadius) || !r.read(wt)) {
                return false;
            }
            d.randomYaw = (ry != 0); d.castsShadow = (cs != 0); d.blocksPath = (bp != 0); d.walkableTop = (wt != 0);
            doodads_.push_back(std::move(d));
        }

        uint32_t destCount = 0;
        if (!r.read(destCount)) return false;
        destructibles_.reserve(std::min<std::size_t>(destCount, r.remaining()));
        for (uint32_t i = 0; i < destCount; ++i) {
            BakedDestructibleProto ds;
            uint8_t bp = 1, bs = 0;
            if (!r.readString(ds.idStr) || !r.readString(ds.nameKey) || !r.readString(ds.modelKind) ||
                !r.read(ds.tint) || !r.read(ds.scale) || !r.read(ds.maxHp) || !r.read(ds.armor) ||
                !r.read(ds.armorType) || !r.read(ds.collisionRadius) || !r.read(bp) || !r.read(bs) ||
                !r.read(ds.lumberYield) || !r.readString(ds.lootTableId) ||
                (hasV12 && (!r.read(ds.explosionRadius) || !r.read(ds.explosionDamage))) ||
                !r.readString(ds.sfxHit) || !r.readString(ds.sfxDeath)) {
                return false;
            }
            ds.blocksPath = (bp != 0); ds.blocksSight = (bs != 0);
            if (hasV24) {
                uint32_t dropCount = 0;
                if (!r.read(dropCount)) return false;
                ds.inlineDrops.reserve(std::min<std::size_t>(dropCount, r.remaining()));
                for (uint32_t d = 0; d < dropCount; ++d) {
                    InlineDropEntry drop;
                    if (!r.readString(drop.itemId) || !r.read(drop.chance)) return false;
                    ds.inlineDrops.push_back(std::move(drop));
                }
            }
            destructibles_.push_back(std::move(ds));
        }

        uint32_t projCount = 0;
        if (!r.read(projCount)) return false;
        projectiles_.reserve(std::min<std::size_t>(projCount, r.remaining()));
        for (uint32_t i = 0; i < projCount; ++i) {
            BakedProjectileProto pr;
            uint8_t hm = 1;
            if (!r.readString(pr.idStr) || !r.readString(pr.nameKey) || !r.readString(pr.modelKind) ||
                !r.readString(pr.vfxKind) || !r.read(pr.tint) || !r.read(pr.speed) ||
                !r.read(pr.arcHeight) || !r.read(hm) || !r.read(pr.collisionRadius) ||
                !r.read(pr.splashRadius) || !r.read(pr.pierceCount) || !r.readString(pr.impactBuffStr) ||
                !r.readString(pr.sfxLaunch) || !r.readString(pr.sfxImpact)) {
                return false;
            }
            pr.homing = (hm != 0);
            projectiles_.push_back(std::move(pr));
        }

        uint32_t sndCount = 0;
        if (!r.read(sndCount)) return false;
        sounds_.reserve(std::min<std::size_t>(sndCount, r.remaining()));
        for (uint32_t i = 0; i < sndCount; ++i) {
            BakedSoundProto sn;
            uint8_t i3d = 1, lp = 0;
            if (!r.readString(sn.idStr) || !r.readString(sn.nameKey) || !r.readString(sn.clipId) ||
                !r.readString(sn.filePath) || !r.readString(sn.channel) || !r.read(sn.volume) ||
                !r.read(sn.pitch) || !r.read(sn.pitchVariance) || !r.read(i3d) ||
                !r.read(sn.minDistance) || !r.read(sn.maxDistance) || !r.read(lp) || !r.read(sn.priority)) {
                return false;
            }
            sn.is3D = (i3d != 0); sn.loop = (lp != 0);
            sounds_.push_back(std::move(sn));
        }
    }

    mounts_.clear();
    factions_.clear();
    glyphs_.clear();
    runes_.clear();
    if (hasV37) {
        uint32_t mountCount = 0;
        if (!r.read(mountCount)) return false;
        mounts_.reserve(std::min<std::size_t>(mountCount, r.remaining()));
        for (uint32_t i = 0; i < mountCount; ++i) {
            BakedMountProto m;
            uint8_t fly = 0, dod = 1, dic = 1;
            if (!r.readString(m.idStr) || !r.readString(m.nameKey) || !r.readString(m.descKey) ||
                !r.readString(m.icon) || !r.readString(m.modelKind) || !r.read(m.riderHeight) ||
                !r.read(m.scale) || !r.read(m.speedPct) || !r.read(fly) || !r.read(m.castTimeSec) ||
                !r.read(dod) || !r.read(dic) || !r.read(m.levelRequired) || !r.readString(m.reqFaction) ||
                !r.read(m.reqStandingMin)) {
                return false;
            }
            m.canFly = (fly != 0);
            m.dismountOnDamage = (dod != 0);
            m.dismountInCombat = (dic != 0);
            mounts_.push_back(std::move(m));
        }
        uint32_t factionCount = 0;
        if (!r.read(factionCount)) return false;
        factions_.reserve(std::min<std::size_t>(factionCount, r.remaining()));
        for (uint32_t i = 0; i < factionCount; ++i) {
            BakedFactionProto f;
            uint8_t vis = 1;
            if (!r.readString(f.idStr) || !r.readString(f.nameKey) || !r.readString(f.descKey) ||
                !r.readString(f.icon) || !r.read(f.color) || !r.readString(f.group) ||
                !r.read(f.initialRep) || !r.read(vis)) {
                return false;
            }
            f.visible = (vis != 0);
            factions_.push_back(std::move(f));
        }
        uint32_t glyphCount = 0;
        if (!r.read(glyphCount)) return false;
        glyphs_.reserve(std::min<std::size_t>(glyphCount, r.remaining()));
        for (uint32_t i = 0; i < glyphCount; ++i) {
            BakedGlyphProto g;
            if (!r.readString(g.idStr) || !r.readString(g.nameKey) || !r.readString(g.descKey) ||
                !r.readString(g.icon) || !r.readString(g.glyphType) || !r.readString(g.classRestriction) ||
                !r.read(g.reqHeroLevel) || !r.readString(g.enhanceAbilityId) || !r.readString(g.unlockAbilityId) ||
                !r.read(g.abilityDmgPct) || !r.read(g.abilityCdPct) || !r.read(g.abilityManaPct) ||
                !r.read(g.abilityCrit) || !r.read(g.abilityRadiusPct) || !r.read(g.abilityRangePct) ||
                !r.read(g.abilityCastTimePct) || !r.read(g.bonusStr) || !r.read(g.bonusAgi) ||
                !r.read(g.bonusInt) || !r.read(g.bonusSta) || !r.read(g.bonusSpi) || !r.read(g.bonusHp) ||
                !r.read(g.bonusDamagePct) || !r.read(g.bonusCrit)) {
                return false;
            }
            glyphs_.push_back(std::move(g));
        }
        uint32_t runeCount = 0;
        if (!r.read(runeCount)) return false;
        runes_.reserve(std::min<std::size_t>(runeCount, r.remaining()));
        for (uint32_t i = 0; i < runeCount; ++i) {
            BakedRuneProto rn;
            if (!r.readString(rn.idStr) || !r.readString(rn.nameKey) || !r.readString(rn.descKey) ||
                !r.readString(rn.icon) || !r.readString(rn.runeType) || !r.read(rn.tier) ||
                !r.readString(rn.classRestriction) || !r.read(rn.bonusDamage) || !r.read(rn.bonusAttackPower) ||
                !r.read(rn.bonusSpellDamage) || !r.read(rn.bonusAspdPct) || !r.read(rn.bonusArmor) ||
                !r.read(rn.bonusHp) || !r.read(rn.bonusMagicResist) || !r.read(rn.bonusStr) ||
                !r.read(rn.bonusAgi) || !r.read(rn.bonusSta) || !r.read(rn.bonusSpi) ||
                !r.read(rn.bonusSpeedPct) || !r.read(rn.bonusCrit) || !r.read(rn.bonusDodge) ||
                !r.read(rn.bonusHit) || !r.read(rn.bonusSpellHit) || !r.read(rn.bonusCritDamage) ||
                !r.readString(rn.onHitBuffStr) || !r.read(rn.onHitLifesteal) ||
                (hasV39 && (!r.read(rn.bonusSpellHaste) || !r.read(rn.bonusMeleeHaste) ||
                            !r.read(rn.bonusRangedHaste) || !r.read(rn.bonusHaste) || !r.read(rn.bonusWeaponSkill))) ||
                (hasV40 && (!r.read(rn.procChance) || !r.read(rn.procCooldownSec) ||
                            !r.readString(rn.procSelfBuffStr) || !r.read(rn.procGlowSec)))) {
                return false;
            }
            if (hasV44) {
                std::string costCsv;
                if (!r.readString(costCsv) || !r.read(rn.goldCost)) return false;
                rn.materialCost = ParseMaterialCost(costCsv);
            }
            if (hasV47 && (!r.read(rn.bonusInt) || !r.read(rn.bonusMp5))) return false;
            runes_.push_back(std::move(rn));
        }
    }

    strings_.clear();
    uint32_t locCount = 0;
    if (!r.read(locCount)) return false;
    for (uint32_t i = 0; i < locCount; ++i) {
        std::string loc;
        uint32_t entryCount = 0;
        if (!r.readString(loc) || !r.read(entryCount)) return false;
        for (uint32_t j = 0; j < entryCount; ++j) {
            std::string k, v;
            if (!r.readString(k) || !r.readString(v)) return false;
            strings_.set(loc, k, std::move(v));
        }
    }

    rebuildIndices();
    return true;
}

// ---- ObjectDatabase ----
bool ObjectDatabase::loadSchemaFromJson(std::string_view jsonText, std::string* outError) {
    try {
        auto root = json::parse(jsonText);
        // Parse into a staging map: a malformed schema must not leave the database half-loaded.
        std::unordered_map<std::string, std::vector<SchemaField>> parsedSchemas;
        for (auto& [kind, arr] : root.at("kinds").items()) {
            std::vector<SchemaField> fields;
            for (const auto& fj : arr) {
                SchemaField sf;
                sf.key = fj.at("key").get<std::string>();
                sf.type = ParseFieldType(fj.value("type", "float"));
                sf.category = fj.value("category", "General");
                sf.refType = fj.value("ref_type", "");
                sf.isLeveled = fj.value("is_leveled", false);
                if (fj.contains("min")) sf.minVal = fj["min"].get<double>();
                if (fj.contains("max")) sf.maxVal = fj["max"].get<double>();
                if (fj.contains("default")) {
                    sf.defaultValue = JsonToFieldValue(fj["default"], sf.type, sf.isLeveled);
                }
                fields.push_back(std::move(sf));
            }
            parsedSchemas[kind] = std::move(fields);
        }
        schemas_ = std::move(parsedSchemas);
        schemaFieldIdx_.clear();
        for (const auto& [kind, fields] : schemas_) {
            auto& idxMap = schemaFieldIdx_[kind];
            idxMap.reserve(fields.size());
            for (std::size_t i = 0; i < fields.size(); ++i) {
                idxMap[fields[i].key] = i;
            }
        }
        ++revision_;
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool ObjectDatabase::loadSchemaFile(const std::filesystem::path& path, std::string* outError) {
    std::string text = ReadWholeFile(path);
    if (text.empty()) {
        if (outError) *outError = "Cannot read schema file: " + path.string();
        return false;
    }
    return loadSchemaFromJson(text, outError);
}

bool ObjectDatabase::loadObjectsFromJson(std::string_view jsonText, bool markReadOnly, std::string* outError) {
    try {
        auto root = json::parse(jsonText);

        // Parse into a staging list first: a malformed entry must not leave the database half-updated.
        std::vector<ObjectRecord> parsed;
        std::unordered_map<std::string, std::size_t> batchIds;
        if (root.contains("objects") && root["objects"].is_array()) {
            parsed.reserve(root["objects"].size());
            for (const auto& oj : root["objects"]) {
                ObjectRecord rec;
                rec.id = oj.at("id").get<std::string>();
                rec.kind = oj.at("kind").get<std::string>();
                rec.baseId = oj.value("base_id", "");
                rec.readOnly = markReadOnly || oj.value("readonly", false);
                if (rec.id.empty() || rec.kind.empty()) {
                    if (outError) *outError = "Object entry with empty id/kind";
                    return false;
                }
                if (!batchIds.emplace(rec.id, parsed.size()).second) {
                    if (outError) *outError = "Duplicate object id: " + rec.id;
                    return false;
                }
                // A writable entry must not silently replace a read-only builtin prototype.
                if (!rec.readOnly) {
                    const ObjectRecord* existing = find(rec.id);
                    if (existing && existing->readOnly) {
                        if (outError) *outError = "Cannot override read-only builtin: " + rec.id;
                        return false;
                    }
                }
                if (oj.contains("fields") && oj["fields"].is_object()) {
                    for (auto& [fk, fv] : oj["fields"].items()) {
                        const auto* sf = findSchemaField(rec.kind, fk);
                        if (sf) {
                            rec.deltas[fk] = JsonToFieldValue(fv, sf->type, sf->isLeveled);
                        } else if (fv.is_string()) {
                            rec.deltas[fk] = fv.get<std::string>();
                        } else if (fv.is_boolean()) {
                            rec.deltas[fk] = fv.get<bool>();
                        } else if (fv.is_number_integer()) {
                            rec.deltas[fk] = fv.get<int64_t>();
                        } else if (fv.is_number()) {
                            rec.deltas[fk] = fv.get<double>();
                        }
                    }
                }
                parsed.push_back(std::move(rec));
            }
        }

        // base_id must exist (in this batch or already loaded) and must not form a cycle.
        auto lookupRecord = [&](const std::string& id) -> const ObjectRecord* {
            auto bit = batchIds.find(id);
            if (bit != batchIds.end()) return &parsed[bit->second];
            return find(id);
        };
        for (const auto& rec : parsed) {
            if (rec.baseId.empty()) continue;
            const ObjectRecord* cur = lookupRecord(rec.baseId);
            if (!cur) {
                if (outError) *outError = "Unknown base_id '" + rec.baseId + "' for " + rec.id;
                return false;
            }
            int guard = 0;
            while (cur && !cur->baseId.empty()) {
                if (++guard > 64 || cur->baseId == rec.id) {
                    if (outError) *outError = "Cyclic base_id chain at " + rec.id;
                    return false;
                }
                cur = lookupRecord(cur->baseId);
            }
        }

        if (root.contains("strings") && root["strings"].is_object()) {
            for (auto& [loc, tbl] : root["strings"].items()) {
                for (auto& [k, v] : tbl.items()) {
                    strings_.set(loc, k, v.get<std::string>());
                }
            }
        }
        for (auto& rec : parsed) {
            const std::string id = rec.id;
            objects_[id] = std::move(rec);
        }
        ++revision_;
        return true;
    } catch (const std::exception& ex) {
        if (outError) *outError = ex.what();
        return false;
    }
}

bool ObjectDatabase::loadObjectsFile(const std::filesystem::path& path, bool markReadOnly, std::string* outError) {
    std::string text = ReadWholeFile(path);
    if (text.empty()) {
        if (outError) *outError = "Cannot read object file: " + path.string();
        return false;
    }
    return loadObjectsFromJson(text, markReadOnly, outError);
}

std::string ObjectDatabase::exportCustomObjectsToJson() const {
    json root;
    root["strings"] = json::object();
    for (const auto& [loc, map] : strings_.raw()) {
        root["strings"][loc] = map;
    }
    json arr = json::array();
    std::vector<std::string> sortedIds;
    for (const auto& [id, rec] : objects_) {
        if (!rec.readOnly) sortedIds.push_back(id);
    }
    std::sort(sortedIds.begin(), sortedIds.end());
    for (const auto& id : sortedIds) {
        const auto& rec = objects_.at(id);
        json oj;
        oj["id"] = rec.id;
        oj["kind"] = rec.kind;
        oj["base_id"] = rec.baseId;
        json fj = json::object();
        for (const auto& [k, v] : rec.deltas) fj[k] = FieldValueToJson(v);
        oj["fields"] = std::move(fj);
        arr.push_back(std::move(oj));
    }
    root["objects"] = std::move(arr);
    return root.dump(2);
}

const std::vector<SchemaField>* ObjectDatabase::schemaForKind(const std::string& kind) const {
    auto it = schemas_.find(kind);
    return it != schemas_.end() ? &it->second : nullptr;
}

const SchemaField* ObjectDatabase::findSchemaField(const std::string& kind, const std::string& key) const {
    auto sit = schemas_.find(kind);
    if (sit == schemas_.end()) return nullptr;
    auto iit = schemaFieldIdx_.find(kind);
    if (iit != schemaFieldIdx_.end()) {
        auto kit = iit->second.find(key);
        if (kit != iit->second.end() && kit->second < sit->second.size()) {
            return &sit->second[kit->second];
        }
        return nullptr;
    }
    for (const auto& f : sit->second) {
        if (f.key == key) return &f;
    }
    return nullptr;
}

ObjectRecord* ObjectDatabase::createDerived(const std::string& newId, const std::string& baseId, std::string* outError) {
    if (newId.empty()) {
        if (outError) *outError = "Object ID cannot be empty";
        return nullptr;
    }
    if (objects_.contains(newId)) {
        if (outError) *outError = "Object ID already exists: " + newId;
        return nullptr;
    }
    const auto* base = find(baseId);
    if (!base) {
        if (outError) *outError = "Base prototype not found: " + baseId;
        return nullptr;
    }
    ObjectRecord rec;
    rec.id = newId;
    rec.kind = base->kind;
    rec.baseId = base->id;
    rec.readOnly = false;
    auto [it, _] = objects_.emplace(newId, std::move(rec));
    ++revision_;
    return &it->second;
}

ObjectRecord* ObjectDatabase::createCopy(const std::string& newId, const std::string& sourceId, std::string* outError) {
    if (newId.empty()) {
        if (outError) *outError = "Object ID cannot be empty";
        return nullptr;
    }
    if (objects_.contains(newId)) {
        if (outError) *outError = "Object ID already exists: " + newId;
        return nullptr;
    }
    const ObjectRecord* source = find(sourceId);
    if (!source) {
        if (outError) *outError = "Source object not found: " + sourceId;
        return nullptr;
    }
    ObjectRecord rec;
    rec.id = newId;
    rec.kind = source->kind;
    rec.baseId.clear(); // fully independent root: no inheritance from the source chain
    rec.readOnly = false;
    // Bake every schema field's resolved value so the copy is self-contained.
    if (const auto* fields = schemaForKind(source->kind)) {
        for (const auto& sf : *fields) {
            rec.deltas[sf.key] = resolveField(sourceId, sf.key);
        }
    }
    // Preserve any non-schema keys the source itself overrode.
    for (const auto& [key, value] : source->deltas) {
        if (!rec.deltas.contains(key)) rec.deltas[key] = value;
    }
    auto [it, _] = objects_.emplace(newId, std::move(rec));
    ++revision_;
    return &it->second;
}

bool ObjectDatabase::deleteObject(const std::string& id, bool force, std::vector<ReferenceHit>* outBlockingRefs) {
    auto it = objects_.find(id);
    if (it == objects_.end() || it->second.readOnly) return false;

    auto refs = findReferencesTo(id);
    if (!refs.empty() && !force) {
        if (outBlockingRefs) *outBlockingRefs = std::move(refs);
        return false;
    }
    if (outBlockingRefs) *outBlockingRefs = std::move(refs);
    if (force) {
        // Reparent children onto the deleted node's own base so their inheritance chain stays valid.
        const std::string parentOfDeleted = it->second.baseId;
        for (auto& [cid, crec] : objects_) {
            if (crec.baseId == id) crec.baseId = parentOfDeleted;
        }
    }
    objects_.erase(it);
    ++revision_;
    return true;
}

bool ObjectDatabase::restoreRecord(const ObjectRecord& rec, std::string* outError) {
    if (rec.id.empty()) {
        if (outError) *outError = "Object ID cannot be empty";
        return false;
    }
    if (objects_.contains(rec.id)) {
        if (outError) *outError = "Object ID already exists: " + rec.id;
        return false;
    }
    if (!rec.baseId.empty() && !find(rec.baseId)) {
        if (outError) *outError = "Base prototype not found: " + rec.baseId;
        return false;
    }
    objects_.emplace(rec.id, rec);
    ++revision_;
    return true;
}

bool ObjectDatabase::renameObject(const std::string& oldId, const std::string& newId, std::string* outError) {
    if (newId.empty()) {
        if (outError) *outError = "新 ID 不能为空";
        return false;
    }
    if (oldId == newId) return true;
    auto it = objects_.find(oldId);
    if (it == objects_.end()) {
        if (outError) *outError = "未找到对象: " + oldId;
        return false;
    }
    if (it->second.readOnly) {
        if (outError) *outError = "内置只读原型不可重命名";
        return false;
    }
    if (objects_.contains(newId)) {
        if (outError) *outError = "目标 ID 已存在: " + newId;
        return false;
    }
    ObjectRecord moved = std::move(it->second);
    moved.id = newId;
    objects_.erase(it);
    objects_.emplace(newId, std::move(moved));

    for (auto& [_, rec] : objects_) {
        if (rec.baseId == oldId) rec.baseId = newId;
        if (const auto* fields = schemaForKind(rec.kind)) {
            for (const auto& sf : *fields) {
                if (sf.refType == "unit" || sf.refType == "ability" || sf.refType == "buff" ||
                    sf.refType == "item" || sf.refType == "set" || sf.refType == "enchant" ||
                    sf.refType == "talent" || sf.refType == "loot_table" || sf.refType == "upgrade" ||
                    sf.refType == "doodad" || sf.refType == "destructible" || sf.refType == "projectile" ||
                    sf.refType == "sound" || sf.refType == "region" || sf.refType == "camera" ||
                    sf.refType == "mount" || sf.refType == "faction" || sf.refType == "glyph" ||
                    sf.refType == "rune") {
                    if (auto dit = rec.deltas.find(sf.key); dit != rec.deltas.end()) {
                        if (auto* s = std::get_if<std::string>(&dit->second); s && *s == oldId) {
                            *s = newId;
                        }
                    }
                }
            }
        }
        for (const auto& cf : kCsvRefFields) {
            if (rec.kind != cf.kind) continue;
            auto dit = rec.deltas.find(cf.field);
            if (dit == rec.deltas.end()) continue;
            auto* s = std::get_if<std::string>(&dit->second);
            if (!s || s->empty()) continue;
            std::string rebuilt;
            bool changed = false;
            for (const auto& tok : SplitCsv(*s)) {
                std::string idPart = CsvRefTokenId(tok);
                if (idPart == oldId) {
                    changed = true;
                    idPart = newId;
                    const std::size_t colon = tok.find(':');
                    if (colon != std::string::npos) idPart += tok.substr(colon);
                } else {
                    idPart = tok;
                }
                if (!rebuilt.empty()) rebuilt.push_back(',');
                rebuilt += idPart;
            }
            if (changed) *s = std::move(rebuilt);
        }
    }
    ++revision_;
    return true;
}

bool ObjectDatabase::resetAllFields(const std::string& objectId) {
    ObjectRecord* rec = find(objectId);
    if (!rec || rec->readOnly) return false;
    if (rec->deltas.empty()) return false;
    rec->deltas.clear();
    ++revision_;
    return true;
}

ObjectRecord* ObjectDatabase::find(const std::string& id) {
    auto it = objects_.find(id);
    return it != objects_.end() ? &it->second : nullptr;
}

const ObjectRecord* ObjectDatabase::find(const std::string& id) const {
    auto it = objects_.find(id);
    return it != objects_.end() ? &it->second : nullptr;
}

std::vector<const ObjectRecord*> ObjectDatabase::listByKind(const std::string& kind) const {
    if (listByKindCacheRev_ != revision_) {
        listByKindCache_.clear();
        for (const auto& [_, rec] : objects_) {
            listByKindCache_[rec.kind].push_back(&rec);
        }
        for (auto& [_, vec] : listByKindCache_) {
            std::sort(vec.begin(), vec.end(), [](const ObjectRecord* a, const ObjectRecord* b) {
                if (a->readOnly != b->readOnly) return a->readOnly > b->readOnly;
                return a->id < b->id;
            });
        }
        listByKindCacheRev_ = revision_;
    }
    auto it = listByKindCache_.find(kind);
    return it != listByKindCache_.end() ? it->second : std::vector<const ObjectRecord*>{};
}

std::vector<const ObjectRecord*> ObjectDatabase::childrenOf(const std::string& parentId) const {
    std::vector<const ObjectRecord*> out;
    for (const auto& [_, rec] : objects_) {
        if (rec.baseId == parentId) out.push_back(&rec);
    }
    std::sort(out.begin(), out.end(), [](const ObjectRecord* a, const ObjectRecord* b) {
        return a->id < b->id;
    });
    return out;
}

const FieldValue* ObjectDatabase::resolveFieldPtr(const ObjectRecord& rec, const std::string& fieldKey) const noexcept {
    const ObjectRecord* cur = &rec;
    int guard = 0;
    while (cur && guard++ < 32) {
        if (auto it = cur->deltas.find(fieldKey); it != cur->deltas.end()) {
            return &it->second;
        }
        cur = cur->baseId.empty() ? nullptr : find(cur->baseId);
    }
    if (const auto* sf = findSchemaField(rec.kind, fieldKey)) {
        return &sf->defaultValue;
    }
    return nullptr;
}

FieldValue ObjectDatabase::resolveField(const std::string& objectId, const std::string& fieldKey) const {
    const ObjectRecord* cur = find(objectId);
    if (!cur) return 0.0;
    if (const FieldValue* ptr = resolveFieldPtr(*cur, fieldKey)) return *ptr;
    return 0.0;
}

bool ObjectDatabase::isFieldOverridden(const std::string& objectId, const std::string& fieldKey) const {
    // Own-record only: the editor uses this to decide whether to show a "reset to inherited" action.
    const ObjectRecord* rec = find(objectId);
    if (!rec) return false;
    return rec->deltas.contains(fieldKey);
}

bool ObjectDatabase::isFieldOverriddenInChain(const std::string& objectId, const std::string& fieldKey) const {
    // Bake-time variant: a value inherited from a base prototype still counts as authored
    // (e.g. ability.base.* setting triggers_gcd once for all derived abilities).
    const ObjectRecord* rec = find(objectId);
    int guard = 0;
    while (rec && guard++ < 32) {
        if (rec->deltas.contains(fieldKey)) return true;
        if (rec->baseId.empty()) break;
        rec = find(rec->baseId);
    }
    return false;
}

bool ObjectDatabase::setField(const std::string& objectId, const std::string& fieldKey, const FieldValue& val, std::string* outError) {
    ObjectRecord* rec = find(objectId);
    if (!rec) {
        if (outError) *outError = "Object not found: " + objectId;
        return false;
    }
    if (rec->readOnly) {
        if (outError) *outError = "Cannot modify read-only builtin prototype: " + objectId;
        return false;
    }
    if (const auto* sf = findSchemaField(rec->kind, fieldKey)) {
        if (sf->minVal || sf->maxVal) {
            auto checkNum = [&](double v) {
                if (!std::isfinite(v)) return false; // NaN comparisons are always false, so min/max alone let it through
                if (sf->minVal && v < *sf->minVal) return false;
                if (sf->maxVal && v > *sf->maxVal) return false;
                return true;
            };
            if (auto* d = std::get_if<double>(&val); d && !checkNum(*d)) {
                if (outError) *outError = "Value out of schema range for " + fieldKey;
                return false;
            }
            if (auto* i = std::get_if<int64_t>(&val); i && !checkNum(static_cast<double>(*i))) {
                if (outError) *outError = "Integer out of schema range for " + fieldKey;
                return false;
            }
            if (auto* arr = std::get_if<std::vector<double>>(&val)) {
                for (double v : *arr) {
                    if (!checkNum(v)) {
                        if (outError) *outError = "Value out of schema range for leveled field " + fieldKey;
                        return false;
                    }
                }
            }
        }
    }
    rec->deltas[fieldKey] = val;
    ++revision_;
    return true;
}

bool ObjectDatabase::resetFieldToDefault(const std::string& objectId, const std::string& fieldKey) {
    ObjectRecord* rec = find(objectId);
    if (!rec || rec->readOnly) return false;
    if (rec->deltas.erase(fieldKey) > 0) {
        ++revision_;
        return true;
    }
    return false;
}

std::vector<double> ObjectDatabase::FillArithmetic(double startVal, double step, int levels) {
    std::vector<double> out;
    levels = std::clamp(levels, 1, 20);
    out.reserve(static_cast<std::size_t>(levels));
    for (int i = 0; i < levels; ++i) out.push_back(startVal + step * i);
    return out;
}

std::vector<double> ObjectDatabase::FillGeometric(double startVal, double factor, int levels) {
    std::vector<double> out;
    levels = std::clamp(levels, 1, 20);
    out.reserve(static_cast<std::size_t>(levels));
    double cur = startVal;
    for (int i = 0; i < levels; ++i) {
        out.push_back(std::round(cur * 100.0) / 100.0);
        cur *= factor;
    }
    return out;
}

std::vector<ReferenceHit> ObjectDatabase::findReferencesTo(const std::string& targetObjectId) const {
    std::vector<ReferenceHit> hits;
    for (const auto& [id, rec] : objects_) {
        if (id == targetObjectId) continue;
        if (rec.baseId == targetObjectId) {
            hits.push_back({id, "base_id"});
        }
        if (const auto* fields = schemaForKind(rec.kind)) {
            for (const auto& sf : *fields) {
                if (sf.refType == "unit" || sf.refType == "ability" || sf.refType == "buff" ||
                    sf.refType == "item" || sf.refType == "set" || sf.refType == "enchant" ||
                    sf.refType == "talent" || sf.refType == "loot_table" || sf.refType == "upgrade" ||
                    sf.refType == "doodad" || sf.refType == "destructible" || sf.refType == "projectile" ||
                    sf.refType == "sound" || sf.refType == "region" || sf.refType == "camera" ||
                    sf.refType == "mount" || sf.refType == "faction" || sf.refType == "glyph" ||
                    sf.refType == "rune") {
                    auto resolved = resolveField(id, sf.key);
                    if (auto* s = std::get_if<std::string>(&resolved); s && *s == targetObjectId) {
                        hits.push_back({id, sf.key});
                    }
                }
            }
        }
        for (const auto& cf : kCsvRefFields) {
            if (rec.kind != cf.kind) continue;
            auto resolved = resolveField(id, cf.field);
            auto* s = std::get_if<std::string>(&resolved);
            if (!s || s->empty()) continue;
            for (const auto& tok : SplitCsv(*s)) {
                if (CsvRefTokenId(tok) == targetObjectId) {
                    hits.push_back({id, cf.field});
                    break;
                }
            }
        }
    }
    std::sort(hits.begin(), hits.end(), [](const ReferenceHit& a, const ReferenceHit& b) {
        return a.sourceObjectId < b.sourceObjectId ||
               (a.sourceObjectId == b.sourceObjectId && a.fieldKey < b.fieldKey);
    });
    return hits;
}

Color4 ObjectDatabase::ParseHexColor(std::string_view hex) {
    if (!hex.empty() && hex.front() == '#') hex.remove_prefix(1);
    if (hex.size() != 6) return {0.4f, 0.7f, 1.0f, 1.0f};
    for (char c : hex) {
        const bool valid = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!valid) return {0.4f, 0.7f, 1.0f, 1.0f};
    }
    auto hexByte = [](std::string_view sv) -> float {
        int val = 0;
        for (char c : sv) {
            val *= 16;
            if (c >= '0' && c <= '9') val += c - '0';
            else if (c >= 'a' && c <= 'f') val += 10 + (c - 'a');
            else if (c >= 'A' && c <= 'F') val += 10 + (c - 'A');
        }
        return static_cast<float>(val) / 255.0f;
    };
    return {hexByte(hex.substr(0, 2)), hexByte(hex.substr(2, 2)), hexByte(hex.substr(4, 2)), 1.0f};
}

BakedObjectDB ObjectDatabase::bake() const {
    BakedObjectDB out;
    out.strings_ = strings_;

    for (const auto* rec : listByKind("unit")) {
        BakedUnitProto u;
        u.idStr = rec->id;
        u.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        u.modelKind = AsString(resolveField(rec->id, "model_kind"), "footman");
        u.artIcon = AsString(resolveField(rec->id, "art_icon"), "");
        u.tint = ParseHexColor(AsString(resolveField(rec->id, "color_hex"), "#4a90e2"));
        u.scale = static_cast<float>(AsDouble(resolveField(rec->id, "scale"), 1.0));
        u.maxHp = static_cast<float>(AsDouble(resolveField(rec->id, "max_hp"), 100.0));
        u.maxMana = static_cast<float>(AsDouble(resolveField(rec->id, "max_mana"), 100.0));
        u.hpRegen = static_cast<float>(AsDouble(resolveField(rec->id, "hp_regen"), 1.0));
        u.manaRegen = static_cast<float>(AsDouble(resolveField(rec->id, "mana_regen"), 1.5));
        u.primaryAttr = AsString(resolveField(rec->id, "primary_attr"), "str");
        u.baseStr = static_cast<float>(AsDouble(resolveField(rec->id, "base_str"), 10.0));
        u.baseAgi = static_cast<float>(AsDouble(resolveField(rec->id, "base_agi"), 10.0));
        u.baseInt = static_cast<float>(AsDouble(resolveField(rec->id, "base_int"), 10.0));
        u.baseSta = static_cast<float>(AsDouble(resolveField(rec->id, "base_sta"), 12.0));
        u.baseSpi = static_cast<float>(AsDouble(resolveField(rec->id, "base_spi"), 10.0));
        u.strPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "str_per_level"), 2.5));
        u.agiPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "agi_per_level"), 1.8));
        u.intPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "int_per_level"), 2.0));
        u.staPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "sta_per_level"), 2.6));
        u.spiPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "spi_per_level"), 2.0));
        u.moveSpeed = static_cast<float>(AsDouble(resolveField(rec->id, "move_speed"), 4.0));
        u.collisionRadius = static_cast<float>(AsDouble(resolveField(rec->id, "collision_radius"), 0.45));
        u.mass = static_cast<float>(AsDouble(resolveField(rec->id, "mass"), 1.0));
        u.armor = static_cast<float>(AsDouble(resolveField(rec->id, "armor"), 0.0));
        u.armorType = ParseArmorType(AsString(resolveField(rec->id, "armor_type"), "medium"));
        u.dodgeChance = static_cast<float>(AsDouble(resolveField(rec->id, "dodge_chance"), 0.05));
        u.magicResist = static_cast<float>(AsDouble(resolveField(rec->id, "magic_resist"), 0.05));
        u.resilience = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "resilience"), 0.0)), 0.0f, 0.80f);
        u.damageType = ParseDamageType(AsString(resolveField(rec->id, "damage_type"), "normal"));
        u.attackDamage = static_cast<float>(AsDouble(resolveField(rec->id, "attack_damage"), 12.0));
        u.attackRange = static_cast<float>(AsDouble(resolveField(rec->id, "attack_range"), 1.5));
        u.attackCooldown = static_cast<float>(AsDouble(resolveField(rec->id, "attack_cooldown"), 1.2));
        u.attackPoint = static_cast<float>(AsDouble(resolveField(rec->id, "attack_point"), 0.25));
        u.acquireRange = static_cast<float>(AsDouble(resolveField(rec->id, "acquire_range"), 7.0));
        u.critChance = static_cast<float>(AsDouble(resolveField(rec->id, "crit_chance"), 0.05));
        u.critMult = static_cast<float>(AsDouble(resolveField(rec->id, "crit_mult"), 1.75));
        u.projectileSpeed = static_cast<float>(AsDouble(resolveField(rec->id, "projectile_speed"), 0.0));
        u.aiProfile = ParseAIProfile(AsString(resolveField(rec->id, "ai_profile"), "lane_attacker"));
        u.leashRange = static_cast<float>(AsDouble(resolveField(rec->id, "leash_range"), 10.0));
        u.fleeHpRatio = static_cast<float>(AsDouble(resolveField(rec->id, "flee_hp_ratio"), 0.0));
        u.aiScript = AsString(resolveField(rec->id, "ai_script"), "");
        u.factionId = AsString(resolveField(rec->id, "faction_id"), "");
        u.repKillAmount = static_cast<int32_t>(AsInt(resolveField(rec->id, "rep_kill_amount"), 0));
        u.isEnchanter = AsBool(resolveField(rec->id, "is_enchanter"), false);
        u.bountyGold = static_cast<int32_t>(AsInt(resolveField(rec->id, "bounty_gold"), 10));
        u.bountyExp = static_cast<int32_t>(AsInt(resolveField(rec->id, "bounty_exp"), 25));
        u.corpseDecay = static_cast<float>(AsDouble(resolveField(rec->id, "corpse_decay"), 30.0));
        u.lootTableId = AsString(resolveField(rec->id, "loot_table"), "");
        u.inlineDrops = ParseInlineDrops(AsString(resolveField(rec->id, "inline_drops"), ""));
        u.isShop = AsBool(resolveField(rec->id, "is_shop"), false);
        u.shopItems = SplitCsv(AsString(resolveField(rec->id, "shop_items"), ""));
        u.goldCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "gold_cost"), 100));
        u.lumberCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "lumber_cost"), 0));
        u.foodCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "food_cost"), 0));
        u.foodProvided = static_cast<int32_t>(AsInt(resolveField(rec->id, "food_provided"), 0));
        u.buildTimeSec = static_cast<float>(AsDouble(resolveField(rec->id, "build_time"), 4.0));
        u.isWorker = AsBool(resolveField(rec->id, "is_worker"), false);
        u.isTownHall = AsBool(resolveField(rec->id, "is_town_hall"), false);
        u.isGoldMine = AsBool(resolveField(rec->id, "is_gold_mine"), false);
        u.trainUnits = SplitCsv(AsString(resolveField(rec->id, "train_units"), ""));
        u.requiresBuildings = SplitCsv(AsString(resolveField(rec->id, "requires_buildings"), ""));
        u.requiresUpgrades = SplitCsv(AsString(resolveField(rec->id, "requires_upgrades"), ""));
        u.isStructure = AsBool(resolveField(rec->id, "is_structure"), false);
        u.isHero = AsBool(resolveField(rec->id, "is_hero"), false);
        u.heroClass = ParseHeroClass(AsString(resolveField(rec->id, "hero_class"), ""));
        u.resourceType = ParseResourceType(AsString(resolveField(rec->id, "resource_type"), ""), u.heroClass);
        u.armorProficiency = ParseArmorClass(AsString(resolveField(rec->id, "armor_class"),
                                             u.heroClass != HeroClass::None ? "" : "plate"));
        if (u.armorProficiency == ArmorClass::None && u.heroClass != HeroClass::None) {
            u.armorProficiency = HeroClassMaxArmor(u.heroClass);
        }
        u.sightRange = static_cast<float>(AsDouble(resolveField(rec->id, "sight_range"), 10.0));
        u.hasTrueSight = AsBool(resolveField(rec->id, "has_true_sight"), false);
        u.trueSightRange = static_cast<float>(AsDouble(resolveField(rec->id, "true_sight_range"), 9.0));
        u.sfxAttack = AsString(resolveField(rec->id, "sfx_attack"), "sfx.hit");
        u.sfxDeath = AsString(resolveField(rec->id, "sfx_death"), "sfx.death");
        u.voiceSet = AsString(resolveField(rec->id, "voice_set"), "");
        u.movementType = ParseMovementType(AsString(resolveField(rec->id, "movement_type"), "ground"));
        u.defaultAbilityStr = AsString(resolveField(rec->id, "default_ability"), "");
        u.abilityList = SplitCsv(AsString(resolveField(rec->id, "ability_list"), ""));
        if (u.abilityList.empty() && !u.defaultAbilityStr.empty()) {
            u.abilityList.push_back(u.defaultAbilityStr);
        }
        u.bossPhases = ParseBossPhases(AsString(resolveField(rec->id, "boss_phases"), ""));
        u.bossEnrageSec = static_cast<float>(AsDouble(resolveField(rec->id, "boss_enrage_sec"), 0.0));
        u.unitLevel = std::max(1, static_cast<int32_t>(AsInt(resolveField(rec->id, "unit_level"), 1)));
        // unit_rank has a schema default ("normal"), so resolveField always returns a value and the
        // boss/elite derivation below would be dead code. Only honour an explicitly authored rank.
        std::string rankStr = isFieldOverriddenInChain(rec->id, "unit_rank")
                              ? AsString(resolveField(rec->id, "unit_rank"), "")
                              : std::string();
        if (!rankStr.empty()) {
            u.unitRank = ParseUnitRank(rankStr);
        } else if (u.aiProfile == AIProfile::BossCaster || u.idStr.starts_with("unit.boss.")) {
            u.unitRank = UnitRank::Boss;
        } else if (!u.isHero && !u.isStructure && u.maxHp >= 420.0f) {
            u.unitRank = UnitRank::Elite;
        } else {
            u.unitRank = UnitRank::Normal;
        }
        out.units_.push_back(std::move(u));
    }

    for (const auto* rec : listByKind("ability")) {
        BakedAbilityProto a;
        a.idStr = rec->id;
        a.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        a.spellEffect = AsString(resolveField(rec->id, "spell_effect"), "aoe_damage");
        a.damageSchool = ParseDamageSchool(AsString(resolveField(rec->id, "damage_school"), "frost"));
        a.vfxKind = AsString(resolveField(rec->id, "vfx_kind"), "frost_nova");
        a.hotkey = AsString(resolveField(rec->id, "hotkey"), "Q");
        a.maxLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_level"), 4));
        a.damage = AsFloatVec(resolveField(rec->id, "damage"));
        a.heal = AsFloatVec(resolveField(rec->id, "heal"));
        a.manaCost = AsFloatVec(resolveField(rec->id, "mana_cost"));
        a.cooldown = AsFloatVec(resolveField(rec->id, "cooldown"));
        a.castRange = static_cast<float>(AsDouble(resolveField(rec->id, "cast_range"), 8.0));
        a.aoeRadius = static_cast<float>(AsDouble(resolveField(rec->id, "aoe_radius"), 3.0));
        a.minRange = static_cast<float>(AsDouble(resolveField(rec->id, "min_range"), 0.0));
        a.coneAngleDeg = static_cast<float>(AsDouble(resolveField(rec->id, "cone_angle_deg"), 90.0));
        a.maxTargets = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_targets"), 0));
        bool legacyHitsAllies = false;
        a.targetType = NormalizeAbilityTargetType(
            AsString(resolveField(rec->id, "target_type"), "point_aoe"), a.spellEffect, legacyHitsAllies);
        // Legacy self_heal / self_buff always meant "affects allies", and the schema default of
        // hits_allies (false) must not erase that when the field was never authored.
        a.hitsAllies = AsBool(resolveField(rec->id, "hits_allies"), legacyHitsAllies) || legacyHitsAllies;
        // Unit-target spells must at least cover the target's own footprint even if the
        // author left aoe_radius at zero; otherwise the point-based payload would miss.
        if ((a.targetType == "unit_enemy" || a.targetType == "unit_ally") && a.aoeRadius < 0.9f) a.aoeRadius = 0.9f;
        a.applyBuffStr = AsString(resolveField(rec->id, "apply_buff"), "");
        a.buffDuration = static_cast<float>(AsDouble(resolveField(rec->id, "buff_duration"), 4.0));
        a.castTimeSec = static_cast<float>(AsDouble(resolveField(rec->id, "cast_time"), 0.0));
        a.zoneDurationSec = static_cast<float>(AsDouble(resolveField(rec->id, "zone_duration"), 2.5));
        a.zoneIntervalSec = static_cast<float>(AsDouble(resolveField(rec->id, "zone_interval"), 0.5));
        a.summonProtoId = AsString(resolveField(rec->id, "summon_proto"), "");
        a.summonCount = static_cast<int32_t>(AsInt(resolveField(rec->id, "summon_count"), 1));
        a.summonDurationSec = static_cast<float>(AsDouble(resolveField(rec->id, "summon_duration"), 20.0));
        a.chainBounces = static_cast<int32_t>(AsInt(resolveField(rec->id, "chain_bounces"), 0));
        a.knockbackDist = static_cast<float>(AsDouble(resolveField(rec->id, "knockback_dist"), 0.0));
        a.shieldAmount = static_cast<float>(AsDouble(resolveField(rec->id, "shield_amount"), 0.0));
        a.isPassive = AsBool(resolveField(rec->id, "is_passive"), false);
        a.isAura = AsBool(resolveField(rec->id, "is_aura"), false);
        a.auraAffectsEnemies = AsBool(resolveField(rec->id, "aura_enemies"), false);
        a.resourceGenerate = static_cast<float>(AsDouble(resolveField(rec->id, "resource_generate"), 0.0));
        a.comboDelta = static_cast<int32_t>(AsInt(resolveField(rec->id, "combo_delta"), 0));
        a.weaponDmgPct = static_cast<float>(AsDouble(resolveField(rec->id, "weapon_dmg_pct"), 0.0));
        a.coeffPct = static_cast<float>(AsDouble(resolveField(rec->id, "coeff_pct"), 1.0));
        a.sfxCast = AsString(resolveField(rec->id, "sfx_cast"), "sfx.spell");
        if (isFieldOverriddenInChain(rec->id, "triggers_gcd")) {
            a.triggersGcd = AsBool(resolveField(rec->id, "triggers_gcd"), true);
        } else {
            const bool defaultOffGcd =
                a.spellEffect == "interrupt" || a.spellEffect == "taunt" || a.spellEffect == "cloak_dispel" ||
                a.idStr == "ability.class.charge" || a.idStr == "ability.class.shadowstep" ||
                a.idStr == "ability.hunter.bestial_wrath" || a.idStr == "ability.wow.shield_wall" ||
                a.idStr == "ability.wow.ice_block";
            a.triggersGcd = !defaultOffGcd;
        }
        a.interruptible = AsBool(resolveField(rec->id, "interruptible"), true);
        a.lockoutSec = static_cast<float>(AsDouble(resolveField(rec->id, "lockout_sec"), 4.0));
        {
            const std::string dm = AsString(resolveField(rec->id, "dispel_mask"), "all");
            if (dm != "all" && !dm.empty()) {
                int32_t mask = 0;
                for (const auto& tok : SplitCsv(dm)) {
                    if (tok == "magic") mask |= 1 << 1;
                    else if (tok == "curse") mask |= 1 << 2;
                    else if (tok == "disease") mask |= 1 << 3;
                    else if (tok == "poison") mask |= 1 << 4;
                }
                a.dispelMask = mask;
            }
        }
        a.lifestealRatio = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "lifesteal_ratio"), 0.0)), 0.0f, 5.0f);
        a.threatBonus = std::max(0.0f, static_cast<float>(AsDouble(resolveField(rec->id, "threat_bonus"), 0.0)));
        out.abilities_.push_back(std::move(a));
    }

    for (const auto* rec : listByKind("buff")) {
        BakedBuffProto b;
        b.idStr = rec->id;
        b.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        b.tipKey = AsString(resolveField(rec->id, "tip_key"), "");
        b.artIcon = AsString(resolveField(rec->id, "art_icon"), "");
        b.duration = static_cast<float>(AsDouble(resolveField(rec->id, "duration"), 4.0));
        b.moveSpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "move_speed_pct"), 0.0));
        b.armorFlat = static_cast<float>(AsDouble(resolveField(rec->id, "armor_flat"), 0.0));
        b.damagePct = static_cast<float>(AsDouble(resolveField(rec->id, "damage_pct"), 0.0));
        b.attackSpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "attack_speed_pct"), 0.0));
        b.dotPerSec = static_cast<float>(AsDouble(resolveField(rec->id, "dot_per_sec"), 0.0));
        b.dotSchool = ParseDamageSchool(AsString(resolveField(rec->id, "dot_school"), "fire"));
        b.isPolymorph = AsBool(resolveField(rec->id, "is_polymorph"), false);
        b.isRooted = AsBool(resolveField(rec->id, "is_rooted"), false);
        b.breakOnDamage = AsBool(resolveField(rec->id, "break_on_damage"), false);
        b.isStunned = AsBool(resolveField(rec->id, "is_stunned"), false);
        b.isSilenced = AsBool(resolveField(rec->id, "is_silenced"), false);
        b.isDisarmed = AsBool(resolveField(rec->id, "is_disarmed"), false);
        b.isTaunted = AsBool(resolveField(rec->id, "is_taunted"), false);
        b.isInvulnerable = AsBool(resolveField(rec->id, "is_invulnerable"), false);
        b.isStealth = AsBool(resolveField(rec->id, "is_stealth"), false);
        b.isHarmful = AsBool(resolveField(rec->id, "is_harmful"), true);
        const std::string dispel = AsString(resolveField(rec->id, "dispel_type"), "magic");
        b.dispelType = dispel == "none" ? 0 : dispel == "curse" ? 2 : dispel == "disease" ? 3 : dispel == "poison" ? 4 : 1;
        b.maxStacks = std::max(1, static_cast<int32_t>(AsInt(resolveField(rec->id, "max_stacks"), 1)));
        const std::string stackRule = AsString(resolveField(rec->id, "stack_rule"), "stack");
        b.stackRule = stackRule == "refresh" ? 0 : stackRule == "independent" ? 2 : 1;
        b.shieldAbsorb = static_cast<float>(AsDouble(resolveField(rec->id, "shield_absorb"), 0.0));
        b.formGroup = AsString(resolveField(rec->id, "form_group"), "");
        b.threatPct = static_cast<float>(AsDouble(resolveField(rec->id, "threat_pct"), 0.0));
        b.spellHastePct = static_cast<float>(AsDouble(resolveField(rec->id, "spell_haste_pct"), 0.0));
        b.meleeHastePct = static_cast<float>(AsDouble(resolveField(rec->id, "melee_haste_pct"), 0.0));
        b.rangedHastePct = static_cast<float>(AsDouble(resolveField(rec->id, "ranged_haste_pct"), 0.0));
        b.hastePct = static_cast<float>(AsDouble(resolveField(rec->id, "haste_pct"), 0.0));
        out.buffs_.push_back(std::move(b));
    }

    for (const auto* rec : listByKind("item")) {
        BakedItemProto it;
        it.idStr = rec->id;
        it.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        it.itemKind = AsString(resolveField(rec->id, "item_kind"), "equipment");
        it.rarity = ParseItemRarity(AsString(resolveField(rec->id, "rarity"), "common"));
        it.itemLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "item_level"), 10));
        it.reqHeroLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "req_hero_level"), 0));
        it.equipSlot = ParseEquipSlot(AsString(resolveField(rec->id, "equip_slot"), "none"));
        it.armorClass = ParseArmorClass(AsString(resolveField(rec->id, "armor_class"), "none"));
        it.handedness = ParseHandedness(AsString(resolveField(rec->id, "weapon_handedness"), "none"));
        it.weaponMinDmg = static_cast<float>(AsDouble(resolveField(rec->id, "weapon_min_dmg"), 0.0));
        it.weaponMaxDmg = static_cast<float>(AsDouble(resolveField(rec->id, "weapon_max_dmg"), 0.0));
        it.weaponAttackSpeed = static_cast<float>(AsDouble(resolveField(rec->id, "weapon_attack_speed"), 0.0));
        it.weaponRangeBonus = static_cast<float>(AsDouble(resolveField(rec->id, "weapon_range_bonus"), 0.0));
        it.armorTypeGrant = AsString(resolveField(rec->id, "armor_type_grant"), "");
        it.blockChance = static_cast<float>(AsDouble(resolveField(rec->id, "block_chance"), 0.0));
        it.blockValue = static_cast<float>(AsDouble(resolveField(rec->id, "block_value"), 0.0));
        it.bonusMagicResist = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_magic_resist"), 0.0));
        it.setIdStr = AsString(resolveField(rec->id, "set_id"), "");
        it.classRestriction = AsString(resolveField(rec->id, "class_restriction"), "");
        it.bindType = AsString(resolveField(rec->id, "bind_type"), "");
        for (char& c : it.bindType) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        it.goldCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "gold_cost"), 100));
        it.lumberCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "lumber_cost"), 0));
        it.maxCharges = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_charges"), 0));
        it.maxStack = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_stack"), 1));
        it.bonusHp = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hp"), 0.0));
        it.bonusMana = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_mana"), 0.0));
        it.bonusStr = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_str"), 0.0));
        it.bonusAgi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_agi"), 0.0));
        it.bonusInt = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_int"), 0.0));
        it.bonusSta = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_sta"), 0.0));
        it.bonusSpi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spi"), 0.0));
        it.bonusDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_damage"), 0.0));
        it.bonusAttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_attack_power"), 0.0));
        it.bonusSpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_damage"), 0.0));
        it.bonusArmor = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_armor"), 0.0));
        it.bonusSpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_speed_pct"), 0.0));
        it.bonusAspdPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_aspd_pct"), 0.0));
        it.bonusCrit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit"), 0.0));
        it.bonusCritDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit_damage"), 0.0));
        it.bonusDodge = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_dodge"), 0.0));
        it.bonusResilience = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "bonus_resilience"), 0.0)), 0.0f, 0.80f);
        it.bonusHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hit"), 0.0));
        it.bonusSpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_hit"), 0.0));
        it.healOnUse = static_cast<float>(AsDouble(resolveField(rec->id, "heal_on_use"), 0.0));
        it.manaOnUse = static_cast<float>(AsDouble(resolveField(rec->id, "mana_on_use"), 0.0));
        it.healPctOnUse = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "heal_pct_on_use"), 0.0)), 0.0f, 1.0f);
        it.manaPctOnUse = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "mana_pct_on_use"), 0.0)), 0.0f, 1.0f);
        it.useCooldownSec = std::max(0.0f, static_cast<float>(AsDouble(resolveField(rec->id, "use_cooldown_sec"), 0.0)));
        it.useBuffStr = AsString(resolveField(rec->id, "use_buff"), "");
        it.recipeInputs = SplitCsv(AsString(resolveField(rec->id, "recipe_inputs"), ""));
        it.maxDurability = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_durability"), 0));
        if (it.maxDurability <= 0 && it.equipSlot != EquipSlot::None) it.maxDurability = 100;
        it.weaponModel = AsString(resolveField(rec->id, "weapon_model"), "");
        it.teachesMount = AsString(resolveField(rec->id, "teaches_mount"), "");
        it.teachesGlyph = AsString(resolveField(rec->id, "teaches_glyph"), "");
        it.socketRune = AsString(resolveField(rec->id, "socket_rune"), "");
        it.runeSockets = static_cast<int32_t>(AsInt(resolveField(rec->id, "rune_sockets"), 1));
        if (it.runeSockets < 0) it.runeSockets = 0;
        if (it.runeSockets > 3) it.runeSockets = 3;
        if (it.itemLevel < kMinRuneSocketItemLevel) it.runeSockets = 0;
        it.addRuneSocket = std::max(0, static_cast<int32_t>(AsInt(resolveField(rec->id, "add_rune_socket"), 0)));
        it.reqFaction = AsString(resolveField(rec->id, "req_faction"), "");
        {
            const std::string standingKey = AsString(resolveField(rec->id, "req_standing_min"), "");
            ob::ReputationStanding st{};
            it.reqStandingMin = ob::ReputationStandingParseKey(standingKey, &st) ? static_cast<int32_t>(st) : -1;
        }
        it.shopReqFaction = AsString(resolveField(rec->id, "shop_req_faction"), "");
        {
            const std::string standingKey = AsString(resolveField(rec->id, "shop_req_standing_min"), "");
            ob::ReputationStanding st{};
            it.shopReqStandingMin = ob::ReputationStandingParseKey(standingKey, &st) ? static_cast<int32_t>(st) : -1;
        }
        it.weaponType = ParseWeaponType(AsString(resolveField(rec->id, "weapon_type"), ""));
        if (it.weaponType == WeaponType::None) {
            it.weaponType = InferWeaponTypeFromItem(it.idStr, it.nameKey, it.handedness, it.weaponRangeBonus);
        }
        it.bonusSpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_haste"), 0.0));
        it.bonusMeleeHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_melee_haste"), 0.0));
        it.bonusRangedHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_ranged_haste"), 0.0));
        it.bonusHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_haste"), 0.0));
        it.bonusWeaponSkillType = ParseWeaponType(AsString(resolveField(rec->id, "bonus_weapon_skill_type"), ""));
        it.bonusWeaponSkill = static_cast<int32_t>(AsInt(resolveField(rec->id, "bonus_weapon_skill"), 0));
        it.grantAbilityId = AsString(resolveField(rec->id, "grant_ability_id"), "");
        out.items_.push_back(std::move(it));
    }

    for (const auto* rec : listByKind("set")) {
        BakedSetProto s;
        s.idStr = rec->id;
        s.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        s.pieces2Hp = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_hp"), 0.0));
        s.pieces2Armor = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_armor"), 0.0));
        s.pieces2Crit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_crit"), 0.0));
        s.pieces2AspdPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_aspd_pct"), 0.0));
        s.pieces4DmgPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_dmg_pct"), 0.0));
        s.pieces4SpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_speed_pct"), 0.0));
        s.pieces4MagicRes = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_magic_res"), 0.0));
        s.pieces4HpRegen = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_hp_regen"), 0.0));
        s.pieces6Hp = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_hp"), 0.0));
        s.pieces6Armor = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_armor"), 0.0));
        s.pieces6Crit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_crit"), 0.0));
        s.pieces6AspdPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_aspd_pct"), 0.0));
        s.pieces6DmgPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_dmg_pct"), 0.0));
        s.pieces6SpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_speed_pct"), 0.0));
        s.pieces6MagicRes = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_magic_res"), 0.0));
        s.pieces6HpRegen = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_hp_regen"), 0.0));
        s.pieces6Str = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_str"), 0.0));
        s.pieces6Agi = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_agi"), 0.0));
        s.pieces6Int = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_int"), 0.0));
        s.pieces6Sta = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_sta"), 0.0));
        s.pieces6Spi = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_spi"), 0.0));
        s.pieces2Hit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_hit"), 0.0));
        s.pieces4Hit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_hit"), 0.0));
        s.pieces6Hit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_hit"), 0.0));
        s.pieces2SpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_spell_hit"), 0.0));
        s.pieces4SpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_spell_hit"), 0.0));
        s.pieces6SpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_spell_hit"), 0.0));
        s.pieces2AttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_attack_power"), 0.0));
        s.pieces4AttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_attack_power"), 0.0));
        s.pieces6AttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_attack_power"), 0.0));
        s.pieces2SpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_spell_damage"), 0.0));
        s.pieces4SpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_spell_damage"), 0.0));
        s.pieces6SpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_spell_damage"), 0.0));
        s.pieces4CritDamage = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_crit_damage"), 0.0));
        s.pieces6CritDamage = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_crit_damage"), 0.0));
        s.pieces2Haste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_haste"), 0.0));
        s.pieces4Haste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_haste"), 0.0));
        s.pieces6Haste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_haste"), 0.0));
        s.pieces2SpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_spell_haste"), 0.0));
        s.pieces4SpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_spell_haste"), 0.0));
        s.pieces6SpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_spell_haste"), 0.0));
        s.pieces2Resilience = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "pieces_2_resilience"), 0.0)), 0.0f, 0.80f);
        s.pieces4Resilience = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "pieces_4_resilience"), 0.0)), 0.0f, 0.80f);
        s.pieces6Resilience = std::clamp(static_cast<float>(AsDouble(resolveField(rec->id, "pieces_6_resilience"), 0.0)), 0.0f, 0.80f);
        out.sets_.push_back(std::move(s));
    }

    for (const auto* rec : listByKind("enchant")) {
        BakedEnchantProto en;
        en.idStr = rec->id;
        en.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        en.targetCategory = AsString(resolveField(rec->id, "target_category"), "weapon");
        en.glowColor = ParseHexColor(AsString(resolveField(rec->id, "glow_hex"), "#ff6b2b"));
        en.bonusDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_damage"), 0.0));
        en.bonusAttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_attack_power"), 0.0));
        en.bonusSpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_damage"), 0.0));
        en.bonusAspdPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_aspd_pct"), 0.0));
        en.bonusArmor = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_armor"), 0.0));
        en.bonusHp = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hp"), 0.0));
        en.bonusMagicResist = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_magic_resist"), 0.0));
        en.bonusStr = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_str"), 0.0));
        en.bonusAgi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_agi"), 0.0));
        en.bonusSta = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_sta"), 0.0));
        en.bonusSpi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spi"), 0.0));
        en.bonusSpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_speed_pct"), 0.0));
        en.bonusCrit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit"), 0.0));
        en.bonusCritDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit_damage"), 0.0));
        en.bonusDodge = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_dodge"), 0.0));
        en.bonusHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hit"), 0.0));
        en.bonusSpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_hit"), 0.0));
        en.onHitBuffStr = AsString(resolveField(rec->id, "on_hit_buff"), "");
        en.onHitLifesteal = static_cast<float>(AsDouble(resolveField(rec->id, "on_hit_lifesteal"), 0.0));
        en.bonusSpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_haste"), 0.0));
        en.bonusMeleeHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_melee_haste"), 0.0));
        en.bonusRangedHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_ranged_haste"), 0.0));
        en.bonusHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_haste"), 0.0));
        en.bonusWeaponSkill = static_cast<int32_t>(AsInt(resolveField(rec->id, "bonus_weapon_skill"), 0));
        en.procChance = static_cast<float>(AsDouble(resolveField(rec->id, "proc_chance"), 0.0));
        en.procCooldownSec = static_cast<float>(AsDouble(resolveField(rec->id, "proc_cooldown_sec"), 0.0));
        en.procSelfBuffStr = AsString(resolveField(rec->id, "proc_self_buff"), "");
        en.procGlowSec = static_cast<float>(AsDouble(resolveField(rec->id, "proc_glow_sec"), 0.0));
        en.materialCost = ParseMaterialCost(AsString(resolveField(rec->id, "material_cost"), ""));
        en.goldCost = std::max<int32_t>(0, static_cast<int32_t>(AsInt(resolveField(rec->id, "gold_cost"), 0)));
        out.enchants_.push_back(std::move(en));
    }

    for (const auto* rec : listByKind("talent")) {
        BakedTalentProto t;
        t.idStr = rec->id;
        t.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        t.branch = AsString(resolveField(rec->id, "branch"), "战斗");
        t.classRestriction = AsString(resolveField(rec->id, "class_restriction"), "");
        t.tier = static_cast<int32_t>(AsInt(resolveField(rec->id, "tier"), 1));
        t.maxRank = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_rank"), 3));
        t.reqHeroLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "req_hero_level"), 1));
        t.prereqTalentStr = AsString(resolveField(rec->id, "prereq_talent"), "");
        t.strPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "str_per_rank"), 0.0));
        t.agiPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "agi_per_rank"), 0.0));
        t.intPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "int_per_rank"), 0.0));
        t.staPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "sta_per_rank"), 0.0));
        t.spiPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spi_per_rank"), 0.0));
        t.hpPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "hp_per_rank"), 0.0));
        t.dmgPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "dmg_pct_per_rank"), 0.0));
        t.armorPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "armor_per_rank"), 0.0));
        t.critPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "crit_per_rank"), 0.0));
        t.dodgePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "dodge_per_rank"), 0.0));
        t.spellPwrPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spell_pwr_per_rank"), 0.0));
        t.attackPowerPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "attack_power_per_rank"), 0.0));
        t.spellDamagePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spell_damage_per_rank"), 0.0));
        t.hitPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "hit_per_rank"), 0.0));
        t.spellHitPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spell_hit_per_rank"), 0.0));
        t.reqBranchPoints = static_cast<int32_t>(AsInt(resolveField(rec->id, "req_branch_points"), 0));
        t.enhanceAbilityStr = AsString(resolveField(rec->id, "enhance_ability_id"), "");
        t.abilityDmgPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_dmg_pct_per_rank"), 0.0));
        t.abilityCdPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_cd_pct_per_rank"), 0.0));
        t.abilityManaPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_mana_pct_per_rank"), 0.0));
        t.abilityCritPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_crit_per_rank"), 0.0));
        t.abilityRadiusPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_radius_pct_per_rank"), 0.0));
        t.abilityRangePctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_range_pct_per_rank"), 0.0));
        t.abilityCastTimePctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ability_cast_time_pct_per_rank"), 0.0));
        t.unlockAbilityStr = AsString(resolveField(rec->id, "unlock_ability_id"), "");
        t.spellHastePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spell_haste_per_rank"), 0.0));
        t.meleeHastePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "melee_haste_per_rank"), 0.0));
        t.rangedHastePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "ranged_haste_per_rank"), 0.0));
        t.hastePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "haste_per_rank"), 0.0));
        t.weaponSkillPerRank = static_cast<int32_t>(AsInt(resolveField(rec->id, "weapon_skill_per_rank"), 0));
        t.parryPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "parry_per_rank"), 0.0));
        t.blockChancePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "block_chance_per_rank"), 0.0));
        t.blockValuePerRank = static_cast<float>(AsDouble(resolveField(rec->id, "block_value_per_rank"), 0.0));
        t.healPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "heal_pct_per_rank"), 0.0));
        t.spellDurationPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "spell_duration_pct_per_rank"), 0.0));
        t.mp5PerRank = static_cast<float>(AsDouble(resolveField(rec->id, "mp5_per_rank"), 0.0));
        t.threatPctPerRank = static_cast<float>(AsDouble(resolveField(rec->id, "threat_pct_per_rank"), 0.0));
        t.specHealMult = static_cast<float>(AsDouble(resolveField(rec->id, "spec_heal_mult"), 1.0));
        out.talents_.push_back(std::move(t));
    }

    for (const auto* rec : listByKind("loot_table")) {
        BakedLootTableProto lt;
        lt.idStr = rec->id;
        lt.nameKey = AsString(resolveField(rec->id, "name_key"), rec->id);
        lt.dropRolls = static_cast<int32_t>(AsInt(resolveField(rec->id, "drop_rolls"), 1));
        for (const auto& tok : SplitCsv(AsString(resolveField(rec->id, "entries"), ""))) {
            auto colon = tok.find(':');
            if (colon != std::string::npos) {
                std::string iid = tok.substr(0, colon);
                float ch = 0.25f;
                try { ch = std::stof(tok.substr(colon + 1)); } catch (...) {}
                lt.entries.push_back({std::move(iid), std::clamp(ch, 0.0f, 1.0f)});
            } else {
                lt.entries.push_back({tok, 1.0f});
            }
        }
        out.lootTables_.push_back(std::move(lt));
    }

    for (const auto* rec : listByKind("upgrade")) {
        BakedUpgradeProto up;
        up.idStr = rec->id;
        up.nameKey = AsString(resolveField(rec->id, "name_key"), "str.upg.default");
        up.maxLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "max_level"), 3));
        up.goldCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "gold_cost"), 150));
        up.lumberCost = static_cast<int32_t>(AsInt(resolveField(rec->id, "lumber_cost"), 50));
        up.damagePerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "damage_per_level"), 0.0));
        up.armorPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "armor_per_level"), 0.0));
        up.spellPwrPerLevel = static_cast<float>(AsDouble(resolveField(rec->id, "spell_pwr_per_level"), 0.0));
        up.requiresBuildings = SplitCsv(AsString(resolveField(rec->id, "requires_buildings"), ""));
        up.requiresUpgrades = SplitCsv(AsString(resolveField(rec->id, "requires_upgrades"), ""));
        out.upgrades_.push_back(std::move(up));
    }

    for (const auto* rec : listByKind("doodad")) {
        BakedDoodadProto d;
        d.idStr = rec->id;
        d.nameKey = AsString(resolveField(rec->id, "name_key"), "str.doodad.default");
        d.modelKind = AsString(resolveField(rec->id, "model_kind"), "pine_tree");
        d.categoryTag = AsString(resolveField(rec->id, "category_tag"), "foliage");
        d.tint = ParseHexColor(AsString(resolveField(rec->id, "color_hex"), "#ffffff"));
        d.defaultScale = static_cast<float>(AsDouble(resolveField(rec->id, "default_scale"), 1.0));
        d.minScale = static_cast<float>(AsDouble(resolveField(rec->id, "min_scale"), 0.85));
        d.maxScale = static_cast<float>(AsDouble(resolveField(rec->id, "max_scale"), 1.25));
        d.randomYaw = AsBool(resolveField(rec->id, "random_yaw"), true);
        d.castsShadow = AsBool(resolveField(rec->id, "casts_shadow"), true);
        d.blocksPath = AsBool(resolveField(rec->id, "blocks_path"), true);
        d.collisionRadius = static_cast<float>(AsDouble(resolveField(rec->id, "collision_radius"), 0.45));
        d.walkableTop = AsBool(resolveField(rec->id, "walkable_top"), false);
        out.doodads_.push_back(std::move(d));
    }

    for (const auto* rec : listByKind("destructible")) {
        BakedDestructibleProto ds;
        ds.idStr = rec->id;
        ds.nameKey = AsString(resolveField(rec->id, "name_key"), "str.destructible.default");
        ds.modelKind = AsString(resolveField(rec->id, "model_kind"), "rock");
        ds.tint = ParseHexColor(AsString(resolveField(rec->id, "color_hex"), "#d4a359"));
        ds.scale = static_cast<float>(AsDouble(resolveField(rec->id, "scale"), 1.0));
        ds.maxHp = static_cast<float>(AsDouble(resolveField(rec->id, "max_hp"), 200.0));
        ds.armor = static_cast<float>(AsDouble(resolveField(rec->id, "armor"), 2.0));
        ds.armorType = ParseArmorType(AsString(resolveField(rec->id, "armor_type"), "fortified"));
        ds.collisionRadius = static_cast<float>(AsDouble(resolveField(rec->id, "collision_radius"), 1.2));
        ds.blocksPath = AsBool(resolveField(rec->id, "blocks_path"), true);
        ds.blocksSight = AsBool(resolveField(rec->id, "blocks_sight"), false);
        ds.lumberYield = static_cast<int32_t>(AsInt(resolveField(rec->id, "lumber_yield"), 0));
        ds.lootTableId = AsString(resolveField(rec->id, "loot_table"), "");
        ds.inlineDrops = ParseInlineDrops(AsString(resolveField(rec->id, "inline_drops"), ""));
        ds.explosionRadius = static_cast<float>(AsDouble(resolveField(rec->id, "explosion_radius"), 0.0));
        ds.explosionDamage = static_cast<float>(AsDouble(resolveField(rec->id, "explosion_damage"), 0.0));
        ds.sfxHit = AsString(resolveField(rec->id, "sfx_hit"), "sound.base.hit");
        ds.sfxDeath = AsString(resolveField(rec->id, "sfx_death"), "sound.base.death");
        out.destructibles_.push_back(std::move(ds));
    }

    for (const auto* rec : listByKind("projectile")) {
        BakedProjectileProto pr;
        pr.idStr = rec->id;
        pr.nameKey = AsString(resolveField(rec->id, "name_key"), "str.projectile.default");
        pr.modelKind = AsString(resolveField(rec->id, "model_kind"), "orb");
        pr.vfxKind = AsString(resolveField(rec->id, "vfx_kind"), "frost_nova");
        pr.tint = ParseHexColor(AsString(resolveField(rec->id, "color_hex"), "#38bdf8"));
        pr.speed = static_cast<float>(AsDouble(resolveField(rec->id, "speed"), 18.0));
        pr.arcHeight = static_cast<float>(AsDouble(resolveField(rec->id, "arc_height"), 0.35));
        pr.homing = AsBool(resolveField(rec->id, "homing"), true);
        pr.collisionRadius = static_cast<float>(AsDouble(resolveField(rec->id, "collision_radius"), 0.30));
        pr.splashRadius = static_cast<float>(AsDouble(resolveField(rec->id, "splash_radius"), 0.0));
        pr.pierceCount = static_cast<int32_t>(AsInt(resolveField(rec->id, "pierce_count"), 0));
        pr.impactBuffStr = AsString(resolveField(rec->id, "impact_buff"), "");
        pr.sfxLaunch = AsString(resolveField(rec->id, "sfx_launch"), "sound.base.spell");
        pr.sfxImpact = AsString(resolveField(rec->id, "sfx_impact"), "sound.base.hit");
        out.projectiles_.push_back(std::move(pr));
    }

    for (const auto* rec : listByKind("sound")) {
        BakedSoundProto sn;
        sn.idStr = rec->id;
        sn.nameKey = AsString(resolveField(rec->id, "name_key"), "str.sound.default");
        sn.clipId = AsString(resolveField(rec->id, "clip_id"), "sfx.click");
        sn.filePath = AsString(resolveField(rec->id, "file_path"), "");
        sn.channel = AsString(resolveField(rec->id, "channel"), "sfx");
        sn.volume = static_cast<float>(AsDouble(resolveField(rec->id, "volume"), 0.85));
        sn.pitch = static_cast<float>(AsDouble(resolveField(rec->id, "pitch"), 1.0));
        sn.pitchVariance = static_cast<float>(AsDouble(resolveField(rec->id, "pitch_variance"), 0.05));
        sn.is3D = AsBool(resolveField(rec->id, "is_3d"), true);
        sn.minDistance = static_cast<float>(AsDouble(resolveField(rec->id, "min_distance"), 4.0));
        sn.maxDistance = static_cast<float>(AsDouble(resolveField(rec->id, "max_distance"), 45.0));
        sn.loop = AsBool(resolveField(rec->id, "loop"), false);
        sn.priority = static_cast<int32_t>(AsInt(resolveField(rec->id, "priority"), 50));
        out.sounds_.push_back(std::move(sn));
    }

    // v37: mounts
    for (const auto* rec : listByKind("mount")) {
        BakedMountProto m;
        m.idStr = rec->id;
        m.nameKey = AsString(resolveField(rec->id, "name_key"), "str.mount.default");
        m.descKey = AsString(resolveField(rec->id, "desc_key"), "");
        m.icon = AsString(resolveField(rec->id, "icon"), "");
        m.modelKind = AsString(resolveField(rec->id, "model_kind"), "");
        m.riderHeight = static_cast<float>(AsDouble(resolveField(rec->id, "rider_height"), 0.55));
        m.scale = static_cast<float>(AsDouble(resolveField(rec->id, "scale"), 1.0));
        m.speedPct = static_cast<float>(AsDouble(resolveField(rec->id, "speed_pct"), 0.6));
        m.canFly = AsBool(resolveField(rec->id, "can_fly"), false);
        m.castTimeSec = static_cast<float>(AsDouble(resolveField(rec->id, "cast_time_sec"), 1.5));
        m.dismountOnDamage = AsBool(resolveField(rec->id, "dismount_on_damage"), true);
        m.dismountInCombat = AsBool(resolveField(rec->id, "dismount_in_combat"), true);
        m.levelRequired = static_cast<int32_t>(AsInt(resolveField(rec->id, "level_required"), 1));
        m.reqFaction = AsString(resolveField(rec->id, "req_faction"), "");
        {
            const std::string standingKey = AsString(resolveField(rec->id, "req_standing_min"), "");
            ob::ReputationStanding st{};
            m.reqStandingMin = ob::ReputationStandingParseKey(standingKey, &st) ? static_cast<int32_t>(st) : -1;
        }
        out.mounts_.push_back(std::move(m));
    }

    // v37: factions
    for (const auto* rec : listByKind("faction")) {
        BakedFactionProto f;
        f.idStr = rec->id;
        f.nameKey = AsString(resolveField(rec->id, "name_key"), "str.faction.default");
        f.descKey = AsString(resolveField(rec->id, "desc_key"), "");
        f.icon = AsString(resolveField(rec->id, "icon"), "");
        f.color = ParseHexColor(AsString(resolveField(rec->id, "color_hex"), "#d4af37"));
        f.group = AsString(resolveField(rec->id, "group"), "主要阵营");
        f.initialRep = static_cast<int32_t>(AsInt(resolveField(rec->id, "initial_rep"), 0));
        f.visible = AsBool(resolveField(rec->id, "visible"), true);
        out.factions_.push_back(std::move(f));
    }

    // v37: glyphs
    for (const auto* rec : listByKind("glyph")) {
        BakedGlyphProto g;
        g.idStr = rec->id;
        g.nameKey = AsString(resolveField(rec->id, "name_key"), "str.glyph.default");
        g.descKey = AsString(resolveField(rec->id, "desc_key"), "");
        g.icon = AsString(resolveField(rec->id, "icon"), "");
        g.glyphType = AsString(resolveField(rec->id, "glyph_type"), "major");
        g.classRestriction = AsString(resolveField(rec->id, "class_restriction"), "");
        g.reqHeroLevel = static_cast<int32_t>(AsInt(resolveField(rec->id, "req_hero_level"), 1));
        g.enhanceAbilityId = AsString(resolveField(rec->id, "enhance_ability_id"), "");
        g.unlockAbilityId = AsString(resolveField(rec->id, "unlock_ability_id"), "");
        g.abilityDmgPct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_dmg_pct"), 0.0));
        g.abilityCdPct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_cd_pct"), 0.0));
        g.abilityManaPct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_mana_pct"), 0.0));
        g.abilityCrit = static_cast<float>(AsDouble(resolveField(rec->id, "ability_crit"), 0.0));
        g.abilityRadiusPct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_radius_pct"), 0.0));
        g.abilityRangePct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_range_pct"), 0.0));
        g.abilityCastTimePct = static_cast<float>(AsDouble(resolveField(rec->id, "ability_cast_time_pct"), 0.0));
        g.bonusStr = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_str"), 0.0));
        g.bonusAgi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_agi"), 0.0));
        g.bonusInt = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_int"), 0.0));
        g.bonusSta = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_sta"), 0.0));
        g.bonusSpi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spi"), 0.0));
        g.bonusHp = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hp"), 0.0));
        g.bonusDamagePct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_damage_pct"), 0.0));
        g.bonusCrit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit"), 0.0));
        out.glyphs_.push_back(std::move(g));
    }

    // v37: runes
    for (const auto* rec : listByKind("rune")) {
        BakedRuneProto rn;
        rn.idStr = rec->id;
        rn.nameKey = AsString(resolveField(rec->id, "name_key"), "str.rune.default");
        rn.descKey = AsString(resolveField(rec->id, "desc_key"), "");
        rn.icon = AsString(resolveField(rec->id, "icon"), "");
        rn.runeType = AsString(resolveField(rec->id, "rune_type"), "offense");
        rn.tier = static_cast<int32_t>(AsInt(resolveField(rec->id, "tier"), 1));
        rn.classRestriction = AsString(resolveField(rec->id, "class_restriction"), "");
        rn.bonusDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_damage"), 0.0));
        rn.bonusAttackPower = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_attack_power"), 0.0));
        rn.bonusSpellDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_damage"), 0.0));
        rn.bonusAspdPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_aspd_pct"), 0.0));
        rn.bonusArmor = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_armor"), 0.0));
        rn.bonusHp = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hp"), 0.0));
        rn.bonusMagicResist = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_magic_resist"), 0.0));
        rn.bonusStr = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_str"), 0.0));
        rn.bonusAgi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_agi"), 0.0));
        rn.bonusSta = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_sta"), 0.0));
        rn.bonusSpi = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spi"), 0.0));
        rn.bonusInt = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_int"), 0.0));
        rn.bonusMp5 = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_mp5"), 0.0));
        rn.bonusSpeedPct = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_speed_pct"), 0.0));
        rn.bonusCrit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit"), 0.0));
        rn.bonusDodge = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_dodge"), 0.0));
        rn.bonusHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_hit"), 0.0));
        rn.bonusSpellHit = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_hit"), 0.0));
        rn.bonusCritDamage = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_crit_damage"), 0.0));
        rn.onHitBuffStr = AsString(resolveField(rec->id, "on_hit_buff"), "");
        rn.onHitLifesteal = static_cast<float>(AsDouble(resolveField(rec->id, "on_hit_lifesteal"), 0.0));
        rn.bonusSpellHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_spell_haste"), 0.0));
        rn.bonusMeleeHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_melee_haste"), 0.0));
        rn.bonusRangedHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_ranged_haste"), 0.0));
        rn.bonusHaste = static_cast<float>(AsDouble(resolveField(rec->id, "bonus_haste"), 0.0));
        rn.bonusWeaponSkill = static_cast<int32_t>(AsInt(resolveField(rec->id, "bonus_weapon_skill"), 0));
        rn.procChance = static_cast<float>(AsDouble(resolveField(rec->id, "proc_chance"), 0.0));
        rn.procCooldownSec = static_cast<float>(AsDouble(resolveField(rec->id, "proc_cooldown_sec"), 0.0));
        rn.procSelfBuffStr = AsString(resolveField(rec->id, "proc_self_buff"), "");
        rn.procGlowSec = static_cast<float>(AsDouble(resolveField(rec->id, "proc_glow_sec"), 0.0));
        rn.materialCost = ParseMaterialCost(AsString(resolveField(rec->id, "material_cost"), ""));
        rn.goldCost = std::max<int32_t>(0, static_cast<int32_t>(AsInt(resolveField(rec->id, "gold_cost"), 0)));
        out.runes_.push_back(std::move(rn));
    }

    out.rebuildIndices();
    return out;
}

} // namespace wce
