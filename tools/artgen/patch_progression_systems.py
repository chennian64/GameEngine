#!/usr/bin/env python3
"""Append v37 progression content (factions / mounts / glyphs / runes / related items)
to schemas/wow_content_pack.json and tag Scarlet units with reputation kill rewards.

Idempotent: removes any previous objects whose id starts with one of PREFIXES and
any strings whose key starts with "str.prog." before re-adding them.
"""
from pathlib import Path
import json

ROOT = Path(__file__).resolve().parents[2]
PACK = ROOT / "schemas" / "wow_content_pack.json"
BUILTIN = ROOT / "schemas" / "builtin_prototypes.json"

PREFIXES = ("faction.wow.", "mount.wow.", "glyph.wow.", "rune.wow.", "item.prog.")

STRINGS_ZH = {
    "str.faction.default": "新阵营",
    "str.mount.default": "新坐骑",
    "str.glyph.default": "新雕文",
    "str.rune.default": "新符文",
    "str.prog.faction.ironforge": "铁炉堡",
    "str.prog.faction.ironforge.desc": "联盟主城铁炉堡的声望。友善起可在军需官处购买坐骑与装备；击杀其敌人可提升声望。",
    "str.prog.faction.argent_dawn": "银色黎明",
    "str.prog.faction.argent_dawn.desc": "对抗天灾的中立组织。声望达到友善可购买徽戒，达到尊敬可购买装甲战马。",
    "str.prog.faction.scarlet": "血色十字军",
    "str.prog.faction.scarlet.desc": "敌对势力（初始敌对）。击杀血色十字军成员会继续降低声望，请谨慎清剿。",
    "str.prog.mount.steed": "栗色战马",
    "str.prog.mount.steed.desc": "一匹可靠的冒险起始坐骑，骑乘时移动速度 +60%。",
    "str.prog.mount.armored_steed": "装甲战马",
    "str.prog.mount.armored_steed.desc": "披挂重甲的军马，移动速度 +90%。需要角色等级 20 与银色黎明尊敬声望。",
    "str.prog.mount.swift_wolf": "迅捷霜狼",
    "str.prog.mount.swift_wolf.desc": "奔行如风的霜狼，移动速度 +100%。需要角色等级 30 与铁炉堡崇敬声望。",
    "str.prog.glyph.major_frostbolt": "雕文：冰霜箭",
    "str.prog.glyph.major_frostbolt.desc": "主雕文。使冰霜箭伤害提高 15%、法力消耗降低 10%。",
    "str.prog.glyph.major_execute": "雕文：斩杀",
    "str.prog.glyph.major_execute.desc": "主雕文。使斩杀伤害提高 20%、冷却缩短 10%。",
    "str.prog.glyph.major_arcane_focus": "雕文：奥术专注",
    "str.prog.glyph.major_arcane_focus.desc": "主雕文（法师）。铭刻后习得技能「魔爆术」，并提高 8 点智力。",
    "str.prog.glyph.minor_vitality": "雕文：坚韧",
    "str.prog.glyph.minor_vitality.desc": "次级雕文。力量 +4、耐力 +8、生命上限 +50。",
    "str.prog.rune.ruby": "红宝石符文",
    "str.prog.rune.ruby.desc": "进攻符文（1 阶）。镶嵌后力量 +3、攻击强度 +12。",
    "str.prog.rune.sapphire": "蓝宝石符文",
    "str.prog.rune.sapphire.desc": "防御符文（1 阶）。镶嵌后护甲 +30、耐力 +3。",
    "str.prog.rune.emerald": "翡翠符文",
    "str.prog.rune.emerald.desc": "通用符文（1 阶）。镶嵌后敏捷 +3、攻击速度 +5%。",
    "str.prog.rune.diamond": "钻石符文",
    "str.prog.rune.diamond.desc": "棱彩符文（2 阶）。镶嵌后武器伤害 +8、暴击 +2%，命中时吸取 15 点生命。",
    "str.prog.rune.topaz": "黄玉符文",
    "str.prog.rune.topaz.desc": "防御符文（1 阶）。镶嵌后生命上限 +80、精神 +2。",
    "str.prog.item.reins_steed": "战马缰绳",
    "str.prog.item.reins_armored": "装甲战马缰绳",
    "str.prog.item.reins_wolf": "迅捷霜狼缰绳",
    "str.prog.item.argent_signet": "银色黎明徽戒",
    "str.prog.item.runesmith_blade": "符文铸刃",
    "str.prog.item.tome_frostbolt": "雕文卷轴：冰霜箭",
    "str.prog.item.tome_execute": "雕文卷轴：斩杀",
    "str.prog.item.tome_arcane": "雕文卷轴：奥术专注",
    "str.prog.item.tome_vitality": "雕文卷轴：坚韧",
    "str.prog.item.rune_ruby": "红宝石符文石",
    "str.prog.item.rune_sapphire": "蓝宝石符文石",
    "str.prog.item.rune_emerald": "翡翠符文石",
    "str.prog.item.rune_diamond": "钻石符文石",
    "str.prog.item.rune_topaz": "黄玉符文石",
}

STRINGS_EN = {
    "str.faction.default": "New Faction",
    "str.mount.default": "New Mount",
    "str.glyph.default": "New Glyph",
    "str.rune.default": "New Rune",
    "str.prog.faction.ironforge": "Ironforge",
    "str.prog.faction.ironforge.desc": "Reputation with the Alliance capital of Ironforge. Unlocks mounts and gear from its quartermaster.",
    "str.prog.faction.argent_dawn": "Argent Dawn",
    "str.prog.faction.argent_dawn.desc": "A neutral order fighting the Scourge. Friendly unlocks the signet ring; Honored unlocks the Armored Warhorse.",
    "str.prog.faction.scarlet": "Scarlet Crusade",
    "str.prog.faction.scarlet.desc": "Hostile faction (starts Hostile). Killing Scarlet Crusaders lowers standing further.",
    "str.prog.mount.steed": "Chestnut Steed",
    "str.prog.mount.steed.desc": "A reliable starter mount. +60% movement speed while mounted.",
    "str.prog.mount.armored_steed": "Armored Warhorse",
    "str.prog.mount.armored_steed.desc": "A heavily armored warhorse, +90% movement speed. Requires level 20 and Argent Dawn Honored.",
    "str.prog.mount.swift_wolf": "Swift Frostwolf",
    "str.prog.mount.swift_wolf.desc": "A swift frostwolf, +100% movement speed. Requires level 30 and Ironforge Revered.",
    "str.prog.glyph.major_frostbolt": "Glyph of Frostbolt",
    "str.prog.glyph.major_frostbolt.desc": "Major glyph. Frostbolt damage +15%, mana cost -10%.",
    "str.prog.glyph.major_execute": "Glyph of Execute",
    "str.prog.glyph.major_execute.desc": "Major glyph. Execute damage +20%, cooldown -10%.",
    "str.prog.glyph.major_arcane_focus": "Glyph of Arcane Focus",
    "str.prog.glyph.major_arcane_focus.desc": "Major glyph (Mage). Grants Arcane Explosion while inscribed and +8 Intellect.",
    "str.prog.glyph.minor_vitality": "Glyph of Vitality",
    "str.prog.glyph.minor_vitality.desc": "Minor glyph. +4 Strength, +8 Stamina, +50 Max HP.",
    "str.prog.rune.ruby": "Ruby Rune",
    "str.prog.rune.ruby.desc": "Offense rune (Tier 1). +3 Strength, +12 Attack Power.",
    "str.prog.rune.sapphire": "Sapphire Rune",
    "str.prog.rune.sapphire.desc": "Defense rune (Tier 1). +30 Armor, +3 Stamina.",
    "str.prog.rune.emerald": "Emerald Rune",
    "str.prog.rune.emerald.desc": "Utility rune (Tier 1). +3 Agility, +5% Attack Speed.",
    "str.prog.rune.diamond": "Diamond Rune",
    "str.prog.rune.diamond.desc": "Prismatic rune (Tier 2). +8 Weapon Damage, +2% Crit, 15 Lifedrain on hit.",
    "str.prog.rune.topaz": "Topaz Rune",
    "str.prog.rune.topaz.desc": "Defense rune (Tier 1). +80 Max HP, +2 Spirit.",
    "str.prog.item.reins_steed": "Reins of the Chestnut Steed",
    "str.prog.item.reins_armored": "Reins of the Armored Warhorse",
    "str.prog.item.reins_wolf": "Reins of the Swift Frostwolf",
    "str.prog.item.argent_signet": "Argent Dawn Signet",
    "str.prog.item.runesmith_blade": "Runesmith Blade",
    "str.prog.item.tome_frostbolt": "Tome of the Frostbolt Glyph",
    "str.prog.item.tome_execute": "Tome of the Execute Glyph",
    "str.prog.item.tome_arcane": "Tome of the Arcane Focus Glyph",
    "str.prog.item.tome_vitality": "Tome of the Vitality Glyph",
    "str.prog.item.rune_ruby": "Ruby Runestone",
    "str.prog.item.rune_sapphire": "Sapphire Runestone",
    "str.prog.item.rune_emerald": "Emerald Runestone",
    "str.prog.item.rune_diamond": "Diamond Runestone",
    "str.prog.item.rune_topaz": "Topaz Runestone",
}


def obj(oid, kind, fields, base_id=""):
    return {"id": oid, "kind": kind, "base_id": base_id, "readonly": True, "fields": fields}


def build_objects():
    o = []
    # ---- Factions ----
    o.append(obj("faction.wow.ironforge", "faction", {
        "name_key": "str.prog.faction.ironforge", "desc_key": "str.prog.faction.ironforge.desc",
        "color_hex": "#3f7fd6", "group": "联盟阵营", "initial_rep": 0, "visible": True}))
    o.append(obj("faction.wow.argent_dawn", "faction", {
        "name_key": "str.prog.faction.argent_dawn", "desc_key": "str.prog.faction.argent_dawn.desc",
        "color_hex": "#e6d28a", "group": "中立阵营", "initial_rep": 0, "visible": True}))
    o.append(obj("faction.wow.scarlet", "faction", {
        "name_key": "str.prog.faction.scarlet", "desc_key": "str.prog.faction.scarlet.desc",
        "color_hex": "#c23b3b", "group": "敌对势力", "initial_rep": -6000, "visible": True}))

    # ---- Mounts ----
    o.append(obj("mount.wow.steed", "mount", {
        "name_key": "str.prog.mount.steed", "desc_key": "str.prog.mount.steed.desc",
        "model_kind": "", "rider_height": 0.62, "scale": 1.0, "speed_pct": 0.6, "can_fly": False,
        "cast_time_sec": 1.5, "dismount_on_damage": True, "dismount_in_combat": True, "level_required": 1}))
    o.append(obj("mount.wow.armored_steed", "mount", {
        "name_key": "str.prog.mount.armored_steed", "desc_key": "str.prog.mount.armored_steed.desc",
        "model_kind": "", "rider_height": 0.68, "scale": 1.12, "speed_pct": 0.9, "can_fly": False,
        "cast_time_sec": 2.0, "dismount_on_damage": True, "dismount_in_combat": True, "level_required": 20,
        "req_faction": "faction.wow.argent_dawn", "req_standing_min": "honored"}))
    o.append(obj("mount.wow.swift_wolf", "mount", {
        "name_key": "str.prog.mount.swift_wolf", "desc_key": "str.prog.mount.swift_wolf.desc",
        "model_kind": "", "rider_height": 0.6, "scale": 1.06, "speed_pct": 1.0, "can_fly": False,
        "cast_time_sec": 2.0, "dismount_on_damage": True, "dismount_in_combat": True, "level_required": 30,
        "req_faction": "faction.wow.ironforge", "req_standing_min": "revered"}))

    # ---- Glyphs ----
    o.append(obj("glyph.wow.major_frostbolt", "glyph", {
        "name_key": "str.prog.glyph.major_frostbolt", "desc_key": "str.prog.glyph.major_frostbolt.desc",
        "glyph_type": "major", "class_restriction": "mage", "req_hero_level": 10,
        "enhance_ability_id": "ability.wow.frostbolt", "ability_dmg_pct": 0.15, "ability_mana_pct": 0.10}))
    o.append(obj("glyph.wow.major_execute", "glyph", {
        "name_key": "str.prog.glyph.major_execute", "desc_key": "str.prog.glyph.major_execute.desc",
        "glyph_type": "major", "class_restriction": "warrior", "req_hero_level": 10,
        "enhance_ability_id": "ability.wow.execute", "ability_dmg_pct": 0.20, "ability_cd_pct": 0.10}))
    o.append(obj("glyph.wow.major_arcane_focus", "glyph", {
        "name_key": "str.prog.glyph.major_arcane_focus", "desc_key": "str.prog.glyph.major_arcane_focus.desc",
        "glyph_type": "major", "class_restriction": "mage", "req_hero_level": 10,
        "unlock_ability_id": "ability.wow.arcane_explosion", "bonus_int": 8.0}))
    o.append(obj("glyph.wow.minor_vitality", "glyph", {
        "name_key": "str.prog.glyph.minor_vitality", "desc_key": "str.prog.glyph.minor_vitality.desc",
        "glyph_type": "minor", "req_hero_level": 15, "bonus_str": 4.0, "bonus_sta": 8.0, "bonus_hp": 50.0}))

    # ---- Runes ----
    o.append(obj("rune.wow.ruby", "rune", {
        "name_key": "str.prog.rune.ruby", "desc_key": "str.prog.rune.ruby.desc",
        "rune_type": "offense", "tier": 1, "bonus_str": 3.0, "bonus_attack_power": 12.0}))
    o.append(obj("rune.wow.sapphire", "rune", {
        "name_key": "str.prog.rune.sapphire", "desc_key": "str.prog.rune.sapphire.desc",
        "rune_type": "defense", "tier": 1, "bonus_armor": 30.0, "bonus_sta": 3.0}))
    o.append(obj("rune.wow.emerald", "rune", {
        "name_key": "str.prog.rune.emerald", "desc_key": "str.prog.rune.emerald.desc",
        "rune_type": "utility", "tier": 1, "bonus_agi": 3.0, "bonus_aspd_pct": 0.05}))
    o.append(obj("rune.wow.diamond", "rune", {
        "name_key": "str.prog.rune.diamond", "desc_key": "str.prog.rune.diamond.desc",
        "rune_type": "prismatic", "tier": 2, "bonus_damage": 8.0, "bonus_crit": 0.02, "on_hit_lifesteal": 15.0}))
    o.append(obj("rune.wow.topaz", "rune", {
        "name_key": "str.prog.rune.topaz", "desc_key": "str.prog.rune.topaz.desc",
        "rune_type": "defense", "tier": 1, "bonus_hp": 80.0, "bonus_spi": 2.0}))

    # ---- Items: mount reins / glyph tomes / rune stones ----
    o.append(obj("item.prog.reins_steed", "item", {
        "name_key": "str.prog.item.reins_steed", "item_kind": "consumable", "rarity": "uncommon",
        "item_level": 10, "max_charges": 1, "teaches_mount": "mount.wow.steed", "gold_cost": 100}))
    o.append(obj("item.prog.reins_armored", "item", {
        "name_key": "str.prog.item.reins_armored", "item_kind": "consumable", "rarity": "epic",
        "item_level": 40, "max_charges": 1, "teaches_mount": "mount.wow.armored_steed", "gold_cost": 900,
        "req_faction": "faction.wow.argent_dawn", "req_standing_min": "honored"}))
    o.append(obj("item.prog.reins_wolf", "item", {
        "name_key": "str.prog.item.reins_wolf", "item_kind": "consumable", "rarity": "epic",
        "item_level": 55, "max_charges": 1, "teaches_mount": "mount.wow.swift_wolf", "gold_cost": 1200,
        "req_faction": "faction.wow.ironforge", "req_standing_min": "revered"}))

    o.append(obj("item.prog.tome_frostbolt", "item", {
        "name_key": "str.prog.item.tome_frostbolt", "item_kind": "consumable", "rarity": "rare",
        "item_level": 20, "max_charges": 1, "teaches_glyph": "glyph.wow.major_frostbolt", "gold_cost": 250}))
    o.append(obj("item.prog.tome_execute", "item", {
        "name_key": "str.prog.item.tome_execute", "item_kind": "consumable", "rarity": "rare",
        "item_level": 20, "max_charges": 1, "teaches_glyph": "glyph.wow.major_execute", "gold_cost": 250}))
    o.append(obj("item.prog.tome_arcane", "item", {
        "name_key": "str.prog.item.tome_arcane", "item_kind": "consumable", "rarity": "rare",
        "item_level": 20, "max_charges": 1, "teaches_glyph": "glyph.wow.major_arcane_focus", "gold_cost": 250}))
    o.append(obj("item.prog.tome_vitality", "item", {
        "name_key": "str.prog.item.tome_vitality", "item_kind": "consumable", "rarity": "rare",
        "item_level": 25, "max_charges": 1, "teaches_glyph": "glyph.wow.minor_vitality", "gold_cost": 300}))

    o.append(obj("item.prog.rune_ruby", "item", {
        "name_key": "str.prog.item.rune_ruby", "item_kind": "consumable", "rarity": "uncommon",
        "item_level": 15, "max_charges": 1, "socket_rune": "rune.wow.ruby", "gold_cost": 150}))
    o.append(obj("item.prog.rune_sapphire", "item", {
        "name_key": "str.prog.item.rune_sapphire", "item_kind": "consumable", "rarity": "uncommon",
        "item_level": 15, "max_charges": 1, "socket_rune": "rune.wow.sapphire", "gold_cost": 150}))
    o.append(obj("item.prog.rune_emerald", "item", {
        "name_key": "str.prog.item.rune_emerald", "item_kind": "consumable", "rarity": "uncommon",
        "item_level": 15, "max_charges": 1, "socket_rune": "rune.wow.emerald", "gold_cost": 150}))
    o.append(obj("item.prog.rune_diamond", "item", {
        "name_key": "str.prog.item.rune_diamond", "item_kind": "consumable", "rarity": "epic",
        "item_level": 45, "max_charges": 1, "socket_rune": "rune.wow.diamond", "gold_cost": 600}))
    o.append(obj("item.prog.rune_topaz", "item", {
        "name_key": "str.prog.item.rune_topaz", "item_kind": "consumable", "rarity": "uncommon",
        "item_level": 15, "max_charges": 1, "socket_rune": "rune.wow.topaz", "gold_cost": 150}))

    # ---- Reputation-gated / socketed equipment ----
    o.append(obj("item.prog.argent_signet", "item", {
        "name_key": "str.prog.item.argent_signet", "rarity": "rare", "item_level": 60,
        "equip_slot": "ring", "bonus_str": 5.0, "bonus_sta": 8.0, "bonus_crit": 0.01,
        "rune_sockets": 2, "gold_cost": 350,
        "req_faction": "faction.wow.argent_dawn", "req_standing_min": "friendly"}))
    o.append(obj("item.prog.runesmith_blade", "item", {
        "name_key": "str.prog.item.runesmith_blade", "rarity": "rare", "item_level": 30,
        "equip_slot": "main_hand", "weapon_handedness": "one_hand",
        "weapon_min_dmg": 61.0, "weapon_max_dmg": 90.0, "weapon_attack_speed": 2.27,
        "bonus_str": 6.0, "rune_sockets": 3, "gold_cost": 500,
        "req_faction": "faction.wow.ironforge", "req_standing_min": "friendly"}))
    return o


def patch_pack():
    data = json.loads(PACK.read_text(encoding="utf-8"))
    for loc, src in (("zh-CN", STRINGS_ZH), ("en-US", STRINGS_EN)):
        s = data["strings"].setdefault(loc, {})
        for k in list(s.keys()):
            if k.startswith("str.prog.") or k in ("str.faction.default", "str.mount.default", "str.glyph.default", "str.rune.default"):
                del s[k]
        for k, v in src.items():
            s[k] = v
    data["objects"] = [o for o in data["objects"] if not o["id"].startswith(PREFIXES)]
    data["objects"].extend(build_objects())
    # Tag Scarlet Crusader units with reputation kill rewards
    tagged = 0
    for o in data["objects"]:
        if o["id"] == "unit.wow.scarlet_crusader":
            o["fields"]["faction_id"] = "faction.wow.scarlet"
            o["fields"]["rep_kill_amount"] = 250
            tagged += 1
    PACK.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"patched {PACK} objects={len(data['objects'])} tagged={tagged}")


def compact_dump(data):
    """Same layout as tools/artgen/generate_nonset_items.py:compact_dump (builtin_prototypes.json style)."""
    lines = ["{", '  "strings": {']
    for locale in ("en-US", "zh-CN"):
        s_dict = data["strings"][locale]
        keys = list(s_dict.keys())
        lines.append(f'    "{locale}": {{')
        for i, k in enumerate(keys):
            comma = "," if i + 1 < len(keys) else ""
            lines.append(f'      {json.dumps(k, ensure_ascii=False)}: {json.dumps(s_dict[k], ensure_ascii=False)}{comma}')
        lines.append("    }" + ("," if locale != "zh-CN" else ""))
    lines.extend(["  },", '  "objects": ['])
    objs = data["objects"]
    for i, o in enumerate(objs):
        comma = "," if i + 1 < len(objs) else ""
        ro = "true" if o.get("readonly", True) else "false"
        lines.append("    {")
        lines.append(f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, "base_id": {json.dumps(o.get("base_id", ""))}, "readonly": {ro},')
        f_items = ", ".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in o["fields"].items())
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.extend(["  ]", "}"])
    return "\n".join(lines) + "\n"


def patch_builtin():
    raw = BUILTIN.read_text(encoding="utf-8")
    is_compact = '      "fields": { "' in raw
    data = json.loads(raw)
    # Default string keys for editor-created objects of the new kinds
    for loc, src in (("zh-CN", STRINGS_ZH), ("en-US", STRINGS_EN)):
        s = data["strings"].setdefault(loc, {})
        for k in ("str.faction.default", "str.mount.default", "str.glyph.default", "str.rune.default"):
            s[k] = src[k]
    tagged = 0
    for o in data["objects"]:
        if o["id"].startswith("unit.dgn.scarlet_") or o["id"].startswith("unit.boss.scarlet_"):
            f = o.setdefault("fields", {})
            if "faction_id" not in f:
                f["faction_id"] = "faction.wow.scarlet"
                f["rep_kill_amount"] = 150 if o["id"].startswith("unit.dgn.") else 500
                tagged += 1
    if is_compact:
        BUILTIN.write_text(compact_dump(data), encoding="utf-8")
    else:
        BUILTIN.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"patched {BUILTIN} compact={is_compact} objects={len(data['objects'])} tagged={tagged}")


if __name__ == "__main__":
    patch_pack()
    patch_builtin()