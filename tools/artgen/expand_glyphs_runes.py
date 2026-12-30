#!/usr/bin/env python3
"""Expand WoW glyphs & runes in schemas/wow_content_pack.json.

- 9 classes x 3 class-exclusive major glyphs (27 total, incl. 3 legacy)
- 8 universal minor glyphs (incl. legacy minor_vitality) so every class can fill 3 major + 3 minor slots
- 18 universal runes across T1/T2/T3 (5 legacy + 13 new, each new rune adds at most 2 stats)
- Matching tome / runestone items, icon paths, zh-CN + en-US strings and quartermaster stock.

Idempotent: re-running rebuilds the same managed objects (glyph.wow.* / rune.wow.* /
item.prog.tome_* / rune-stone items with socket_rune) while keeping all other objects
(e.g. item.prog.rune_socket_punch, runesmith_blade, argent_signet) untouched.
"""
from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PACK = ROOT / "schemas" / "wow_content_pack.json"

CLASS_ZH = {
    "mage": "法师", "warrior": "战士", "priest": "牧师", "rogue": "盗贼",
    "warlock": "术士", "paladin": "圣骑士", "druid": "德鲁伊", "shaman": "萨满", "hunter": "猎人",
}
CLASS_EN = {
    "mage": "Mage", "warrior": "Warrior", "priest": "Priest", "rogue": "Rogue",
    "warlock": "Warlock", "paladin": "Paladin", "druid": "Druid", "shaman": "Shaman", "hunter": "Hunter",
}
# (suffix, class, req level, ability id, zh skill, en skill, modifiers, zh effect note, en effect note)
MAJOR_GLYPHS = [
    ("major_pyroblast", "mage", 20, "ability.wow.pyroblast", "炎爆术", "Pyroblast",
     {"ability_dmg_pct": 0.18, "ability_cast_time_pct": 0.12}, "伤害提高 18%、施法时间缩短 12%", "damage +18%, cast time -12%"),
    ("major_bladestorm", "warrior", 20, "ability.wow.bladestorm", "剑刃风暴", "Bladestorm",
     {"ability_dmg_pct": 0.12, "ability_radius_pct": 0.10}, "伤害提高 12%、作用半径扩大 10%", "damage +12%, radius +10%"),
    ("major_thunder_clap", "warrior", 30, "ability.wow.thunder_clap", "雷霆一击", "Thunder Clap",
     {"ability_dmg_pct": 0.12, "ability_cd_pct": 0.10}, "伤害提高 12%、冷却缩短 10%", "damage +12%, cooldown -10%"),
    ("major_penance", "priest", 10, "ability.wow.penance", "苦修", "Penance",
     {"ability_dmg_pct": 0.18, "ability_cd_pct": 0.10}, "伤害提高 18%、冷却缩短 10%", "damage +18%, cooldown -10%"),
    ("major_shadow_word_pain", "priest", 20, "ability.wow.shadow_word_pain", "暗言术：痛", "Shadow Word: Pain",
     {"ability_dmg_pct": 0.20, "ability_crit": 0.05}, "伤害提高 20%、暴击率提高 5%", "damage +20%, crit chance +5%"),
    ("major_guardian_spirit", "priest", 30, "ability.wow.guardian_spirit", "守护之魂", "Guardian Spirit",
     {"ability_cd_pct": 0.15, "ability_mana_pct": 0.12}, "冷却缩短 15%、法力消耗降低 12%", "cooldown -15%, mana cost -12%"),
    ("major_sinister_strike", "rogue", 10, "ability.class.sinister_strike", "邪恶攻击", "Sinister Strike",
     {"ability_dmg_pct": 0.05, "ability_crit": 0.01}, "伤害提高 5%、暴击率提高 1%", "damage +5%, crit chance +1%"),
    ("major_eviscerate", "rogue", 20, "ability.class.eviscerate", "剔骨终结", "Eviscerate",
     {"ability_dmg_pct": 0.05, "ability_cd_pct": 0.03}, "伤害提高 5%、冷却缩短 3%", "damage +5%, cooldown -3%"),
    ("major_fan_of_knives", "rogue", 30, "ability.class.fan_of_knives", "剧毒刀扇", "Fan of Knives",
     {"ability_dmg_pct": 0.10, "ability_radius_pct": 0.10}, "伤害提高 10%、作用半径扩大 10%", "damage +10%, radius +10%"),
    ("major_chaos_bolt", "warlock", 10, "ability.wow.chaos_bolt", "混乱之箭", "Chaos Bolt",
     {"ability_dmg_pct": 0.18, "ability_cast_time_pct": 0.10}, "伤害提高 18%、施法时间缩短 10%", "damage +18%, cast time -10%"),
    ("major_rain_of_fire", "warlock", 20, "ability.class.rain_of_fire", "火焰之雨", "Rain of Fire",
     {"ability_dmg_pct": 0.15, "ability_radius_pct": 0.12}, "伤害提高 15%、作用半径扩大 12%", "damage +15%, radius +12%"),
    ("major_death_coil", "warlock", 30, "ability.wow.death_coil", "死亡缠绕", "Death Coil",
     {"ability_dmg_pct": 0.20, "ability_cd_pct": 0.12}, "伤害提高 20%、冷却缩短 12%", "damage +20%, cooldown -12%"),
    ("major_judgement", "paladin", 10, "ability.class.judgement", "圣光审判", "Judgement",
     {"ability_dmg_pct": 0.18, "ability_cd_pct": 0.12}, "伤害提高 18%、冷却缩短 12%", "damage +18%, cooldown -12%"),
    ("major_divine_storm", "paladin", 20, "ability.wow.divine_storm", "神圣风暴", "Divine Storm",
     {"ability_dmg_pct": 0.16, "ability_radius_pct": 0.10}, "伤害提高 16%、作用半径扩大 10%", "damage +16%, radius +10%"),
    ("major_hammer_of_justice", "paladin", 30, "ability.wow.hammer_of_justice", "制裁之锤", "Hammer of Justice",
     {"ability_dmg_pct": 0.18, "ability_cd_pct": 0.15}, "伤害提高 18%、冷却缩短 15%", "damage +18%, cooldown -15%"),
    ("major_moonfire", "druid", 10, "ability.class.moonfire", "月火术", "Moonfire",
     {"ability_dmg_pct": 0.20, "ability_crit": 0.06}, "伤害提高 20%、暴击率提高 6%", "damage +20%, crit chance +6%"),
    ("major_starfall", "druid", 20, "ability.class.starfall", "星辰坠落", "Starfall",
     {"ability_dmg_pct": 0.15, "ability_radius_pct": 0.12}, "伤害提高 15%、作用半径扩大 12%", "damage +15%, radius +12%"),
    ("major_typhoon", "druid", 30, "ability.wow.typhoon", "台风", "Typhoon",
     {"ability_dmg_pct": 0.18, "ability_cd_pct": 0.12}, "伤害提高 18%、冷却缩短 12%", "damage +18%, cooldown -12%"),
    ("major_chain_lightning", "shaman", 10, "ability.class.chain_lightning", "闪电链", "Chain Lightning",
     {"ability_dmg_pct": 0.18, "ability_crit": 0.06}, "伤害提高 18%、暴击率提高 6%", "damage +18%, crit chance +6%"),
    ("major_lava_burst", "shaman", 20, "ability.class.lava_burst", "熔岩爆裂", "Lava Burst",
     {"ability_dmg_pct": 0.18, "ability_cast_time_pct": 0.10}, "伤害提高 18%、施法时间缩短 10%", "damage +18%, cast time -10%"),
    ("major_earthquake", "shaman", 30, "ability.wow.earthquake", "地震术", "Earthquake",
     {"ability_dmg_pct": 0.15, "ability_radius_pct": 0.12}, "伤害提高 15%、作用半径扩大 12%", "damage +15%, radius +12%"),
    ("major_aimed_shot", "hunter", 10, "ability.hunter.aimed_shot", "瞄准射击", "Aimed Shot",
     {"ability_dmg_pct": 0.18, "ability_cast_time_pct": 0.10}, "伤害提高 18%、施法时间缩短 10%", "damage +18%, cast time -10%"),
    ("major_multi_shot", "hunter", 20, "ability.hunter.multi_shot", "多重射击", "Multi-Shot",
     {"ability_dmg_pct": 0.18, "ability_radius_pct": 0.10}, "伤害提高 18%、作用半径扩大 10%", "damage +18%, radius +10%"),
    ("major_bestial_wrath", "hunter", 30, "ability.hunter.bestial_wrath", "狂野怒火", "Bestial Wrath",
     {"ability_cd_pct": 0.18, "bonus_agi": 6.0}, "冷却缩短 18%、敏捷 +6", "cooldown -18%, +6 Agility"),
]

# (suffix, req level, stats, zh name, en name, zh desc, en desc)
# Kept modest (1-2 small stats) so universal minor glyphs fill the 3 slots without inflating class balance.
MINOR_GLYPHS = [
    ("minor_might", 15, {"bonus_str": 4.0, "bonus_crit": 0.005},
     "雕文：力量", "Glyph of Might", "次级雕文。力量 +4、暴击率 +0.5%。", "Minor glyph. +4 Strength, +0.5% Crit."),
    ("minor_agility", 15, {"bonus_agi": 4.0, "bonus_crit": 0.005},
     "雕文：敏捷", "Glyph of Agility", "次级雕文。敏捷 +4、暴击率 +0.5%。", "Minor glyph. +4 Agility, +0.5% Crit."),
    ("minor_wisdom", 15, {"bonus_int": 4.0, "bonus_spi": 3.0},
     "雕文：智慧", "Glyph of Wisdom", "次级雕文。智力 +4、精神 +3。", "Minor glyph. +4 Intellect, +3 Spirit."),
    ("minor_fortitude", 20, {"bonus_sta": 6.0, "bonus_hp": 40.0},
     "雕文：强健", "Glyph of Fortitude", "次级雕文。耐力 +6、生命上限 +40。", "Minor glyph. +6 Stamina, +40 Max HP."),
    ("minor_ferocity", 25, {"bonus_damage_pct": 0.01, "bonus_crit": 0.005},
     "雕文：凶猛", "Glyph of Ferocity", "次级雕文。造成的伤害提高 1%、暴击率 +0.5%。", "Minor glyph. +1% Damage, +0.5% Crit."),
    ("minor_spirit", 25, {"bonus_spi": 5.0, "bonus_hp": 30.0},
     "雕文：灵魂", "Glyph of Spirit", "次级雕文。精神 +5、生命上限 +30。", "Minor glyph. +5 Spirit, +30 Max HP."),
    ("minor_guardian", 30, {"bonus_sta": 4.0, "bonus_hp": 40.0},
     "雕文：守护", "Glyph of the Guardian", "次级雕文。耐力 +4、生命上限 +40。", "Minor glyph. +4 Stamina, +40 Max HP."),
]

TIER_COST = {
    1: {"rune_mat": "item.mat.gem_shard:3,item.mat.arcane_dust:2", "rune_gold": 80,
        "item_rarity": "uncommon", "item_ilvl": 15, "item_gold": 150},
    2: {"rune_mat": "item.mat.magic_essence:2,item.mat.radiant_gem:1,item.mat.void_crystal:1", "rune_gold": 220,
        "item_rarity": "rare", "item_ilvl": 40, "item_gold": 450},
    3: {"rune_mat": "item.mat.radiant_gem:2,item.mat.prismatic_gem:1,item.mat.nexus_core:1", "rune_gold": 450,
        "item_rarity": "epic", "item_ilvl": 60, "item_gold": 900},
}

# suffix, type, tier, stats (<=2), zh rune name, en rune name, zh item name, en item name, zh desc, en desc
NEW_RUNES = [
    ("amethyst", "offense", 1, {"bonus_spell_damage": 12.0, "bonus_int": 3.0},
     "紫水晶符文", "Amethyst Rune", "紫水晶符文石", "Amethyst Runestone",
     "进攻符文（1 阶）。镶嵌后法术伤害 +12、智力 +3。", "Offense rune (Tier 1). +12 Spell Damage, +3 Intellect."),
    ("onyx", "defense", 1, {"bonus_sta": 5.0, "bonus_dodge": 0.01},
     "玛瑙符文", "Onyx Rune", "玛瑙符文石", "Onyx Runestone",
     "防御符文（1 阶）。镶嵌后耐力 +5、闪避率 +1%。", "Defense rune (Tier 1). +5 Stamina, +1% Dodge."),
    ("flame_stone", "offense", 2, {"bonus_crit": 0.03, "bonus_crit_damage": 0.10},
     "烈焰符文", "Flame Rune", "烈焰符文石", "Flame Runestone",
     "进攻符文（2 阶）。镶嵌后暴击率 +3%、暴击伤害 +10%。", "Offense rune (Tier 2). +3% Crit, +10% Crit Damage."),
    ("sunstone", "offense", 2, {"bonus_hit": 0.02, "bonus_spell_hit": 0.02},
     "日曜符文", "Sunstone Rune", "日曜符文石", "Sunstone Runestone",
     "进攻符文（2 阶）。镶嵌后物理命中 +2%、法术命中 +2%。", "Offense rune (Tier 2). +2% Hit, +2% Spell Hit."),
    ("granite", "defense", 2, {"bonus_armor": 90.0, "bonus_sta": 8.0},
     "坚毅符文", "Granite Rune", "坚毅符文石", "Granite Runestone",
     "防御符文（2 阶）。镶嵌后护甲 +90、耐力 +8。", "Defense rune (Tier 2). +90 Armor, +8 Stamina."),
    ("lightstone", "utility", 2, {"bonus_spell_damage": 16.0, "bonus_mp5": 4.0},
     "圣光符文", "Lightstone Rune", "圣光符文石", "Lightstone Runestone",
     "功能符文（2 阶）。镶嵌后法术伤害 +16、每 5 秒回复法力 +4。", "Utility rune (Tier 2). +16 Spell Damage, +4 Mana per 5 sec."),
    ("zephyr", "utility", 2, {"bonus_haste": 0.05, "bonus_speed_pct": 0.03},
     "风行符文", "Zephyr Rune", "风行符文石", "Zephyr Runestone",
     "功能符文（2 阶）。镶嵌后全能急速 +5%、移动速度 +3%。", "Utility rune (Tier 2). +5% Haste, +3% Move Speed."),
    ("moonstone", "offense", 2, {"bonus_spell_damage": 16.0, "bonus_spell_haste": 0.04},
     "月光符文", "Moonstone Rune", "月光符文石", "Moonstone Runestone",
     "进攻符文（2 阶）。镶嵌后法术伤害 +16、法术急速 +4%。", "Offense rune (Tier 2). +16 Spell Damage, +4% Spell Haste."),
    ("bloodstone", "offense", 3, {"bonus_attack_power": 48.0, "bonus_crit_damage": 0.15},
     "血玉符文", "Bloodstone Rune", "血玉符文石", "Bloodstone Runestone",
     "进攻符文（3 阶）。镶嵌后攻击强度 +48、暴击伤害 +15%。", "Offense rune (Tier 3). +48 Attack Power, +15% Crit Damage."),
    ("arcane_crystal", "offense", 3, {"bonus_spell_damage": 28.0, "bonus_int": 8.0},
     "奥术水晶符文", "Arcane Crystal Rune", "奥术水晶符文石", "Arcane Crystal Runestone",
     "进攻符文（3 阶）。镶嵌后法术伤害 +28、智力 +8。", "Offense rune (Tier 3). +28 Spell Damage, +8 Intellect."),
    ("titanite", "defense", 3, {"bonus_armor": 180.0, "bonus_sta": 15.0},
     "泰坦符文", "Titanite Rune", "泰坦符文石", "Titanite Runestone",
     "防御符文（3 阶）。镶嵌后护甲 +180、耐力 +15。", "Defense rune (Tier 3). +180 Armor, +15 Stamina."),
    ("dawnstone", "utility", 3, {"bonus_spell_damage": 26.0, "bonus_mp5": 8.0},
     "曙光符文", "Dawnstone Rune", "曙光符文石", "Dawnstone Runestone",
     "功能符文（3 阶）。镶嵌后法术伤害 +26、每 5 秒回复法力 +8。", "Utility rune (Tier 3). +26 Spell Damage, +8 Mana per 5 sec."),
    ("starfire", "utility", 3, {"bonus_haste": 0.08, "bonus_speed_pct": 0.04},
     "星辰符文", "Starfire Rune", "星辰符文石", "Starfire Runestone",
     "功能符文（3 阶）。镶嵌后全能急速 +8%、移动速度 +4%。", "Utility rune (Tier 3). +8% Haste, +4% Move Speed."),
]

MANAGED_ITEM_PREFIX = "item.prog."
MANAGED_STRING_PREFIXES = ("str.prog.glyph.", "str.prog.rune.", "str.prog.item.tome_")
KEEP_RUNE_STRING_KEYS = {"str.prog.item.rune_socket_punch"}
LEGACY_IDS = {
    "glyph.wow.major_frostbolt", "glyph.wow.major_execute", "glyph.wow.major_arcane_focus",
    "glyph.wow.minor_vitality",
    "rune.wow.ruby", "rune.wow.sapphire", "rune.wow.emerald", "rune.wow.diamond", "rune.wow.topaz",
    "item.prog.tome_frostbolt", "item.prog.tome_execute", "item.prog.tome_arcane", "item.prog.tome_vitality",
    "item.prog.rune_ruby", "item.prog.rune_sapphire", "item.prog.rune_emerald",
    "item.prog.rune_diamond", "item.prog.rune_topaz",
}


def obj(oid, kind, fields):
    return {"id": oid, "kind": kind, "base_id": "", "readonly": True, "fields": fields}


def is_managed(o):
    oid = o["id"]
    if oid.startswith("glyph.wow.") or oid.startswith("rune.wow."):
        return True
    if oid.startswith(MANAGED_ITEM_PREFIX):
        f = o["fields"]
        return "teaches_glyph" in f or "socket_rune" in f
    return False


def is_managed_string(k):
    if k in KEEP_RUNE_STRING_KEYS:
        return False
    if k.startswith(MANAGED_STRING_PREFIXES):
        return True
    return k.startswith("str.prog.item.rune_")


def main():
    data = json.loads(PACK.read_text(encoding="utf-8"))
    objects = data["objects"]
    zh = data["strings"]["zh-CN"]
    en = data["strings"]["en-US"]

    all_ability_ids = set()
    all_schema_ids = set()
    for fn in ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json"):
        p = ROOT / "schemas" / fn
        if p.exists():
            d = json.loads(p.read_text(encoding="utf-8"))
            all_ability_ids.update(o["id"] for o in d["objects"] if o["kind"] == "ability")
            all_schema_ids.update(o["id"] for o in d["objects"])

    # Preserve legacy managed objects & strings verbatim (rebuilt new specs are appended around them).
    legacy_objs = {}
    legacy_zh = {}
    legacy_en = {}
    for o in objects:
        if is_managed(o) and o["id"] in LEGACY_IDS:
            legacy_objs[o["id"]] = o
            f = o["fields"]
            for k in ("name_key", "desc_key"):
                key = f.get(k)
                if key:
                    if key in zh:
                        legacy_zh[key] = zh[key]
                    if key in en:
                        legacy_en[key] = en[key]

    # Drop old managed strings first; legacy values are restored verbatim after the new ones are added.
    for loc in (zh, en):
        for k in list(loc):
            if is_managed_string(k):
                del loc[k]

    existing_by_id = {o["id"]: o for o in objects}
    rebuilt = []
    for o in objects:
        if o["id"] in LEGACY_IDS:
            rebuilt.append(existing_by_id[o["id"]])  # legacy first, verbatim

    # ---- new major glyphs + tomes ----
    new_glyph_ids = []
    new_tome_ids = []
    for suffix, cls, req, ability, zh_skill, en_skill, mods, zh_note, en_note in MAJOR_GLYPHS:
        assert ability in all_ability_ids, f"missing ability {ability}"
        assert 1 <= len(mods) <= 3, f"glyph {suffix} modifier count"
        gid = f"glyph.wow.{suffix}"
        icon = f"ui/icons/wow_items/tome_{suffix}.png"
        fields = {
            "name_key": f"str.prog.glyph.{suffix}",
            "desc_key": f"str.prog.glyph.{suffix}.desc",
            "glyph_type": "major",
            "class_restriction": cls,
            "req_hero_level": req,
            "enhance_ability_id": ability,
            **mods,
            "icon": icon,
        }
        rebuilt.append(obj(gid, "glyph", fields))
        new_glyph_ids.append(gid)
        zh[f"str.prog.glyph.{suffix}"] = f"雕文：{zh_skill}"
        en[f"str.prog.glyph.{suffix}"] = f"Glyph of {en_skill}"
        zh[f"str.prog.glyph.{suffix}.desc"] = f"主雕文（{CLASS_ZH[cls]}）。使{zh_skill}{zh_note}。"
        en[f"str.prog.glyph.{suffix}.desc"] = f"Major glyph ({CLASS_EN[cls]}). {en_skill} {en_note}."

        tome_id = f"item.prog.tome_{suffix}"
        rarity = "rare" if req <= 20 else "epic"
        gold = 250 if req <= 10 else (350 if req == 20 else 450)
        ilvl = 20 if req <= 10 else (30 if req == 20 else 40)
        rebuilt.append(obj(tome_id, "item", {
            "name_key": f"str.prog.item.tome_{suffix}",
            "item_kind": "consumable", "rarity": rarity, "item_level": ilvl, "max_charges": 1,
            "teaches_glyph": gid, "gold_cost": gold,
        }))
        new_tome_ids.append(tome_id)
        zh[f"str.prog.item.tome_{suffix}"] = f"雕文卷轴：{zh_skill}"
        en[f"str.prog.item.tome_{suffix}"] = f"Tome of the {en_skill} Glyph"

    # ---- new minor glyphs + tomes ----
    for suffix, req, stats, zh_name, en_name, zh_desc, en_desc in MINOR_GLYPHS:
        assert 1 <= len(stats) <= 2, f"minor glyph {suffix} stat count"
        gid = f"glyph.wow.{suffix}"
        icon = f"ui/icons/wow_items/tome_{suffix}.png"
        rebuilt.append(obj(gid, "glyph", {
            "name_key": f"str.prog.glyph.{suffix}",
            "desc_key": f"str.prog.glyph.{suffix}.desc",
            "glyph_type": "minor",
            "req_hero_level": req,
            **stats,
            "icon": icon,
        }))
        new_glyph_ids.append(gid)
        zh[f"str.prog.glyph.{suffix}"] = zh_name
        en[f"str.prog.glyph.{suffix}"] = en_name
        zh[f"str.prog.glyph.{suffix}.desc"] = zh_desc
        en[f"str.prog.glyph.{suffix}.desc"] = en_desc

        tome_id = f"item.prog.tome_{suffix}"
        gold = 300 if req <= 15 else (350 if req <= 20 else (400 if req <= 25 else 450))
        short_zh = zh_name.replace("雕文：", "")
        short_en = en_name.replace("Glyph of the ", "").replace("Glyph of ", "")
        rebuilt.append(obj(tome_id, "item", {
            "name_key": f"str.prog.item.tome_{suffix}",
            "item_kind": "consumable", "rarity": "rare", "item_level": 25, "max_charges": 1,
            "teaches_glyph": gid, "gold_cost": gold,
        }))
        new_tome_ids.append(tome_id)
        zh[f"str.prog.item.tome_{suffix}"] = f"雕文卷轴：{short_zh}"
        en[f"str.prog.item.tome_{suffix}"] = f"Tome of the {short_en} Glyph"

    # ---- new runes + runestone items ----
    new_rune_ids = []
    new_rune_item_ids = []
    for suffix, rtype, tier, stats, zh_name, en_name, zh_item, en_item, zh_desc, en_desc in NEW_RUNES:
        assert 1 <= len(stats) <= 2, f"rune {suffix} must add 1-2 stats"
        rid = f"rune.wow.{suffix}"
        cost = TIER_COST[tier]
        rebuilt.append(obj(rid, "rune", {
            "name_key": f"str.prog.rune.{suffix}",
            "desc_key": f"str.prog.rune.{suffix}.desc",
            "rune_type": rtype,
            "tier": tier,
            **stats,
            "icon": f"ui/icons/wow_items/rune_{suffix}.png",
            "material_cost": cost["rune_mat"],
            "gold_cost": cost["rune_gold"],
        }))
        new_rune_ids.append(rid)
        zh[f"str.prog.rune.{suffix}"] = zh_name
        en[f"str.prog.rune.{suffix}"] = en_name
        zh[f"str.prog.rune.{suffix}.desc"] = zh_desc
        en[f"str.prog.rune.{suffix}.desc"] = en_desc

        item_id = f"item.prog.rune_{suffix}"
        rebuilt.append(obj(item_id, "item", {
            "name_key": f"str.prog.item.rune_{suffix}",
            "item_kind": "consumable", "rarity": cost["item_rarity"], "item_level": cost["item_ilvl"],
            "max_charges": 1, "socket_rune": rid, "gold_cost": cost["item_gold"],
        }))
        new_rune_item_ids.append(item_id)
        zh[f"str.prog.item.rune_{suffix}"] = zh_item
        en[f"str.prog.item.rune_{suffix}"] = en_item

    # Restore legacy strings verbatim (new keys are distinct and already in zh/en).
    for k, v in legacy_zh.items():
        zh[k] = v
    for k, v in legacy_en.items():
        en[k] = v

    kept = [o for o in objects if not is_managed(o)]
    all_objs = kept + rebuilt
    by_id = {o["id"]: o for o in all_objs}
    assert len(by_id) == len(all_objs), "duplicate object ids"

    # ---- quartermaster sells every glyph tome and rune stone ----
    qm = by_id["unit.npc.wow_quartermaster"]
    shop = [x for x in qm["fields"].get("shop_items", "").split(",") if x]
    shop_set = set(shop)
    all_glyph_ids = [o["id"] for o in rebuilt if o["kind"] == "glyph"]
    all_rune_ids = [o["id"] for o in rebuilt if o["kind"] == "rune"]
    tome_by_glyph = {o["fields"]["teaches_glyph"]: o["id"] for o in rebuilt
                     if o["kind"] == "item" and "teaches_glyph" in o["fields"]}
    stone_by_rune = {o["fields"]["socket_rune"]: o["id"] for o in rebuilt
                     if o["kind"] == "item" and "socket_rune" in o["fields"]}
    for gid in all_glyph_ids:
        assert gid in tome_by_glyph, f"glyph without tome: {gid}"
        tid = tome_by_glyph[gid]
        if tid not in shop_set:
            shop.append(tid)
            shop_set.add(tid)
    for rid in all_rune_ids:
        assert rid in stone_by_rune, f"rune without stone item: {rid}"
        iid = stone_by_rune[rid]
        if iid not in shop_set:
            shop.append(iid)
            shop_set.add(iid)
    qm["fields"]["shop_items"] = ",".join(shop)

    # ---- integrity summary / assertions ----
    major_by_class = {c: 0 for c in CLASS_ZH}
    minor_universal = 0
    for o in rebuilt:
        if o["kind"] != "glyph":
            continue
        f = o["fields"]
        if f.get("glyph_type") == "major":
            major_by_class[f["class_restriction"]] += 1
        else:
            assert not f.get("class_restriction"), f"minor glyph must be universal: {o['id']}"
            minor_universal += 1
        if f.get("enhance_ability_id"):
            assert f["enhance_ability_id"] in all_ability_ids, o["id"]
    assert all(v == 3 for v in major_by_class.values()), major_by_class
    assert minor_universal >= 6, minor_universal

    tier_counts = {}
    for o in rebuilt:
        if o["kind"] != "rune":
            continue
        f = o["fields"]
        assert not f.get("class_restriction", ""), f"rune must be universal: {o['id']}"
        tier_counts[f["tier"]] = tier_counts.get(f["tier"], 0) + 1
        for mat_entry in [x for x in f.get("material_cost", "").split(",") if x]:
            mid = mat_entry.split(":")[0]
            assert mid in all_schema_ids, f"missing material {mid}"
    assert set(tier_counts) == {1, 2, 3}, tier_counts

    # Ensure every managed object string key exists in both locales.
    for o in rebuilt:
        f = o["fields"]
        for k in ("name_key", "desc_key"):
            key = f.get(k)
            if key:
                assert key in zh and key in en, (o["id"], key)
                assert zh[key].strip() and en[key].strip()

    data["objects"] = all_objs
    PACK.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    print(f"glyphs: {len(all_glyph_ids)} (major {sum(major_by_class.values())} / minor {minor_universal}), "
          f"per-class majors: {major_by_class}")
    print(f"runes: {len(all_rune_ids)}, tiers: {dict(sorted(tier_counts.items()))}")
    print(f"tomes: {sum(1 for o in rebuilt if o['kind'] == 'item' and 'teaches_glyph' in o['fields'])}, "
          f"runestones: {len(stone_by_rune)}, quartermaster shop items: {len(shop)}")
    print(f"new objects: {len(new_glyph_ids)} glyphs, {len(new_tome_ids)} tomes, "
          f"{len(new_rune_ids)} runes, {len(new_rune_item_ids)} runestones")


if __name__ == "__main__":
    main()