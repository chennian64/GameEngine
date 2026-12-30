"""Add the missing WoW T2/T3/T4/T5 class sets to schemas/wow_content_pack.json.

T2 = item_level 76 (mage Netherwind / paladin Judgement already exist; hunter uses the class set
Dragonstalker), T3 = item_level 86 (matches Dreadnaught),
T4 = item_level 98 (matches the t7 non-set band), T5 = item_level 99 (mythic rarity, 神话档;
99 is the top of the loot.wow.raid_boss band so mythic sets can drop from raid bosses).
Every set has 6 pieces (head/shoulder/chest/hands/legs/feet) plus 2/4/6-piece bonuses.
T2/T4/T5 stats are the T3 archetype scaled by TIER_SCALE. New pieces are appended to the
quartermaster shop stock so they are obtainable in game.

Idempotent: ids already present in the pack are skipped.
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACK = ROOT / "schemas" / "wow_content_pack.json"

TIER_ILVL = {"T2": 76, "T3": 86, "T4": 98, "T5": 99}
TIER_SCALE = {"T2": 0.8, "T3": 1.0, "T4": 1.35, "T5": 1.7}
TIER_RARITY = {"T2": "epic", "T3": "epic", "T4": "legendary", "T5": "mythic"}
# Move/attack speed bonuses stay reserved for the 10 chase-drop items (test 27b), so shop-stocked
# tier pieces carry crit on the feet slot instead.
FEET_BONUS = {"crit": 0.01}

SLOTS = (("head", "helm", 1.0), ("shoulder", "shoulder", 0.85), ("chest", "chest", 1.25),
         ("hands", "hands", 0.75), ("legs", "legs", 1.0), ("feet", "boots", 0.65))
SLOT_GOLD = {"head": 720, "shoulder": 650, "chest": 820, "hands": 600, "legs": 720, "feet": 560}

# class -> (中文名, English name, armor_class)
CLASSES = {
    "mage": ("法师", "Mage", "cloth"),
    "priest": ("牧师", "Priest", "cloth"),
    "warrior": ("战士", "Warrior", "plate"),
    "rogue": ("盗贼", "Rogue", "leather"),
    "warlock": ("术士", "Warlock", "cloth"),
    "paladin": ("圣骑士", "Paladin", "plate"),
    "druid": ("德鲁伊", "Druid", "leather"),
    "shaman": ("萨满", "Shaman", "mail"),
    "hunter": ("猎人", "Hunter", "mail"),
}

# (class, tier, set key, English set name, 中文套装名, English item prefix)
SET_DEFS = (
    ("priest", "T2", "transcendence", "Transcendence Vestments", "超越", "Transcendence"),
    ("warrior", "T2", "wrath", "Wrath Battlegear", "愤怒", "Wrath"),
    ("rogue", "T2", "bloodfang", "Bloodfang Armor", "血牙", "Bloodfang"),
    ("warlock", "T2", "nemesis", "Nemesis Raiment", "复仇", "Nemesis"),
    ("druid", "T2", "stormrage", "Stormrage Raiment", "暴风", "Stormrage"),
    ("shaman", "T2", "ten_storms", "The Ten Storms", "十雷", "Ten Storms"),
    ("mage", "T3", "frostfire", "Frostfire Regalia", "霜火", "Frostfire"),
    ("priest", "T3", "faith", "Vestments of Faith", "信仰", "Faith"),
    ("rogue", "T3", "bonescythe", "Bonescythe Armor", "骨镰", "Bonescythe"),
    ("warlock", "T3", "plagueheart", "Plagueheart Raiment", "瘟疫之心", "Plagueheart"),
    ("paladin", "T3", "redemption", "Redemption Armor", "救赎", "Redemption"),
    ("druid", "T3", "dreamwalker", "Dreamwalker Raiment", "梦境之行者", "Dreamwalker"),
    ("shaman", "T3", "earthshatterer", "Earthshatterer Regalia", "碎地者", "Earthshatterer"),
    ("hunter", "T3", "cryptstalker", "Cryptstalker Armor", "地穴追猎者", "Cryptstalker"),
    ("mage", "T4", "aldor", "Aldor Regalia", "奥尔多", "Aldor"),
    ("priest", "T4", "avatar", "Avatar Regalia", "神使", "Avatar"),
    ("warrior", "T4", "warbringer", "Warbringer Battlegear", "战神", "Warbringer"),
    ("rogue", "T4", "netherblade", "Netherblade Armor", "虚空之刃", "Netherblade"),
    ("warlock", "T4", "voidheart", "Voidheart Raiment", "虚空之心", "Voidheart"),
    ("paladin", "T4", "justicar", "Justicar Armor", "正义", "Justicar"),
    ("druid", "T4", "malorne", "Malorne Raiment", "玛洛恩", "Malorne"),
    ("shaman", "T4", "cyclone", "Cyclone Regalia", "飓风", "Cyclone"),
    ("hunter", "T4", "beastlord", "Beast Lord Armor", "兽王", "Beast Lord"),
    ("mage", "T5", "tirisfal", "Tirisfal Regalia", "提瑞斯法", "Tirisfal"),
    ("priest", "T5", "incarnate", "Incarnate Raiment", "化身", "Incarnate"),
    ("warrior", "T5", "destroyer", "Destroyer Battlegear", "毁灭者", "Destroyer"),
    ("rogue", "T5", "deathmantle", "Deathmantle", "死亡之拥", "Deathmantle"),
    ("warlock", "T5", "corruptor", "Corruptor Raiment", "腐蚀者", "Corruptor"),
    ("paladin", "T5", "crystalforge", "Crystalforge Armor", "水晶铸造", "Crystalforge"),
    ("druid", "T5", "nordrassil", "Nordrassil Raiment", "诺达希尔", "Nordrassil"),
    ("shaman", "T5", "cataclysm", "Cataclysm Raiment", "大灾变", "Cataclysm"),
    ("hunter", "T5", "riftstalker", "Rift Stalker Armor", "裂隙追猎者", "Rift Stalker"),
)

ARMOR_EN = {"cloth": "Cloth", "leather": "Leather", "mail": "Mail", "plate": "Plate"}
ARMOR_ZH = {"cloth": "布甲", "leather": "皮甲", "mail": "锁甲", "plate": "板甲"}

SLOT_EN = {"head": "Helmet", "shoulder": "Pauldrons", "chest": "Breastplate",
           "hands": "Gauntlets", "legs": "Legguards", "feet": "Boots"}
SLOT_ZH = {"head": "头盔", "shoulder": "肩铠", "chest": "胸甲",
           "hands": "护手", "legs": "护腿", "feet": "战靴"}
CLOTH_SLOT_EN = dict(SLOT_EN, head="Crown", chest="Robes")
CLOTH_SLOT_ZH = dict(SLOT_ZH, head="头冠", chest="长袍")

# head-slot item stats at T3; other slots scale by the SLOTS multiplier.
CLASS_ITEM_STATS = {
    "warrior": {"hp": 300, "armor": 14, "str": 22, "sta": 14, "ap": 58, "hit": 0.03, "crit_damage": 0.08},
    "paladin": {"hp": 280, "armor": 13, "str": 16, "int": 16, "ap": 40, "sd": 48, "hit": 0.02, "spell_hit": 0.03},
    "hunter": {"hp": 250, "armor": 11, "agi": 22, "ap": 56, "crit": 0.03, "hit": 0.02},
    "shaman": {"hp": 240, "armor": 11, "int": 24, "sd": 62, "crit": 0.025, "spell_hit": 0.035},
    "rogue": {"hp": 240, "armor": 10, "agi": 24, "ap": 56, "crit": 0.04, "hit": 0.02},
    "druid": {"hp": 240, "armor": 10, "int": 24, "spi": 14, "sd": 62, "spell_hit": 0.03},
    "mage": {"hp": 200, "int": 28, "sd": 74, "mana": 200, "crit": 0.03, "spell_hit": 0.035, "crit_damage": 0.07},
    "warlock": {"hp": 205, "int": 28, "sd": 74, "mana": 190, "crit": 0.025, "spell_hit": 0.035, "crit_damage": 0.08},
    "priest": {"hp": 220, "int": 26, "spi": 20, "sd": 68, "mana": 240, "spell_hit": 0.03, "crit_damage": 0.04},
}

ITEM_FIELD = {"hp": "bonus_hp", "mana": "bonus_mana", "armor": "bonus_armor", "str": "bonus_str",
              "agi": "bonus_agi", "int": "bonus_int", "sta": "bonus_sta", "spi": "bonus_spi",
              "ap": "bonus_attack_power", "sd": "bonus_spell_damage", "crit": "bonus_crit",
              "hit": "bonus_hit", "spell_hit": "bonus_spell_hit", "crit_damage": "bonus_crit_damage",
              "aspd_pct": "bonus_aspd_pct", "speed_pct": "bonus_speed_pct"}
ITEM_BONUS_ORDER = ("hp", "mana", "armor", "str", "agi", "int", "sta", "spi",
                    "ap", "sd", "crit", "hit", "spell_hit", "crit_damage", "aspd_pct", "speed_pct")

PCT_KEYS = {"hit", "spell_hit", "crit", "crit_damage", "dmg_pct", "magic_res", "aspd_pct", "speed_pct"}

# 2/4/6-piece bonus archetypes (T3 values; T4 scales them).
SET_TEMPLATES = {
    "caster": {
        2: {"hp": 280, "crit": 0.04, "spell_hit": 0.06, "spell_damage": 78},
        4: {"dmg_pct": 0.24, "magic_res": 0.24, "spell_damage": 126},
        6: {"int": 52, "dmg_pct": 0.20, "crit": 0.05, "spell_hit": 0.05,
            "spell_damage": 196, "crit_damage": 0.12},
    },
    "healer": {
        2: {"hp": 300, "crit": 0.03, "spell_hit": 0.06, "spell_damage": 74},
        4: {"dmg_pct": 0.24, "magic_res": 0.24, "hp_regen": 22, "spell_damage": 120},
        6: {"int": 52, "spi": 36, "dmg_pct": 0.20, "spell_damage": 188, "crit_damage": 0.12},
    },
    "phys": {
        2: {"hp": 420, "armor": 14, "hit": 0.05, "attack_power": 56},
        4: {"dmg_pct": 0.22, "hp_regen": 16, "attack_power": 92, "crit_damage": 0.08},
        6: {"hp": 900, "armor": 26, "str": 36, "hit": 0.04, "attack_power": 142, "crit_damage": 0.10},
    },
    "rogue": {
        2: {"hp": 380, "armor": 9, "crit": 0.04, "hit": 0.05, "attack_power": 56},
        4: {"dmg_pct": 0.22, "hp_regen": 14, "attack_power": 92, "crit_damage": 0.08},
        6: {"hp": 800, "agi": 36, "crit": 0.05, "attack_power": 142, "crit_damage": 0.12},
    },
    "hunter": {
        2: {"hp": 380, "armor": 10, "hit": 0.05, "attack_power": 56},
        4: {"dmg_pct": 0.22, "hp_regen": 14, "attack_power": 92, "crit_damage": 0.06},
        6: {"hp": 800, "agi": 36, "hit": 0.04, "attack_power": 142, "crit_damage": 0.10},
    },
    "hybrid": {
        2: {"hp": 380, "armor": 13, "hit": 0.04, "attack_power": 48, "spell_damage": 48},
        4: {"dmg_pct": 0.22, "magic_res": 0.22, "hp_regen": 16, "attack_power": 82, "spell_damage": 82},
        6: {"hp": 840, "armor": 22, "str": 30, "int": 30, "attack_power": 122,
            "spell_damage": 122, "crit_damage": 0.10},
    },
}
CLASS_SET_TEMPLATE = {
    "mage": "caster", "warlock": "caster", "shaman": "caster", "druid": "caster",
    "priest": "healer", "warrior": "phys", "rogue": "rogue", "hunter": "hunter",
    "paladin": "hybrid",
}


def tune(stat, value):
    if stat in PCT_KEYS:
        return round(round(value / 0.005) * 0.005, 3)
    if stat == "hp":
        return float(round(value / 10.0) * 10)
    return float(round(value))


def build_additions():
    objects = []
    en, zh = {}, {}
    item_ids = []
    for cls, tier, key, en_set, zh_set, en_prefix in SET_DEFS:
        cls_zh, cls_en, armor = CLASSES[cls]
        set_id = f"set.wow.{key}"
        en[f"str.set.{key}"] = f"{en_set} ({tier} {cls_en})"
        zh[f"str.set.{key}"] = f"{tier} {zh_set}套装（{cls_zh}{ARMOR_ZH[armor]}）"

        fields = {"name_key": f"str.set.{key}"}
        template = SET_TEMPLATES[CLASS_SET_TEMPLATE[cls]]
        for pieces in (2, 4, 6):
            for stat, value in template[pieces].items():
                fields[f"pieces_{pieces}_{stat}"] = tune(stat, value * TIER_SCALE[tier])
        objects.append({"id": set_id, "kind": "set", "base_id": "", "readonly": True, "fields": fields})

        slot_en = CLOTH_SLOT_EN if armor == "cloth" else SLOT_EN
        slot_zh = CLOTH_SLOT_ZH if armor == "cloth" else SLOT_ZH
        for slot_key, suffix, mult in SLOTS:
            item_id = f"item.wow.{key}_{suffix}"
            item_ids.append(item_id)
            scaled = {stat: tune(stat, value * mult * TIER_SCALE[tier])
                      for stat, value in CLASS_ITEM_STATS[cls].items()}
            if slot_key == "feet":
                for stat, value in FEET_BONUS.items():
                    scaled[stat] = tune(stat, scaled.get(stat, 0.0) + value * TIER_SCALE[tier])
            f = {
                "name_key": f"str.item.{key}_{suffix}",
                "rarity": TIER_RARITY[tier],
                "item_level": TIER_ILVL[tier],
                "equip_slot": slot_key,
                "armor_class": armor,
                "set_id": set_id,
                "class_restriction": cls,
            }
            for stat in ITEM_BONUS_ORDER:
                if stat in scaled:
                    f[ITEM_FIELD[stat]] = scaled[stat]
            f["gold_cost"] = int(round(SLOT_GOLD[slot_key] * TIER_SCALE[tier]))
            objects.append({"id": item_id, "kind": "item", "base_id": "", "readonly": True, "fields": f})

            en[f["name_key"]] = f"{en_prefix} {slot_en[slot_key]} ({ARMOR_EN[armor]})"
            zh[f["name_key"]] = f"{zh_set}{slot_zh[slot_key]}（{tier}{ARMOR_ZH[armor]}）"
    return objects, en, zh, item_ids


def main():
    data = json.loads(PACK.read_text(encoding="utf-8"))
    known = {o["id"] for o in data["objects"]}
    objects, en, zh, item_ids = build_additions()

    added_objects = 0
    for obj in objects:
        if obj["id"] in known:
            continue
        data["objects"].append(obj)
        added_objects += 1

    added_strings = 0
    for locale, pairs in (("en-US", en), ("zh-CN", zh)):
        table = data["strings"][locale]
        for k, v in pairs.items():
            if k in table:
                continue
            table[k] = v
            added_strings += 1

    missing = [i for i in item_ids if i not in known]
    if missing:
        for obj in data["objects"]:
            if obj["id"] != "unit.npc.wow_quartermaster":
                continue
            stock = [s for s in obj["fields"]["shop_items"].split(",") if s]
            stock.extend(i for i in missing if i not in stock)
            obj["fields"]["shop_items"] = ",".join(stock)
            print(f"quartermaster stock: +{len(missing)} items")
            break

    PACK.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"added {added_objects} objects, {added_strings} strings")


if __name__ == "__main__":
    main()
