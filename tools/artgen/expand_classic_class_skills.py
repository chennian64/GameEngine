"""Add 35 new classic World of Warcraft abilities + 13 buffs across all 9 hero classes,
activate 8 existing unused classic prototypes into hero kits (43 classic skills added total),
and optimize all 27 specialization talent trees to enhance the new skills.

Idempotent: safe to re-run without duplicating objects or strings.
"""
from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CLASS_PROTO = ROOT / "schemas" / "class_prototypes.json"
WOW_PACK = ROOT / "schemas" / "wow_content_pack.json"


def compact_dump(data: dict) -> str:
    lines = ["{", '  "strings": {']
    locales = list(data["strings"].keys())
    for li, locale in enumerate(locales):
        s_dict = data["strings"][locale]
        keys = list(s_dict.keys())
        lines.append(f'    "{locale}": {{')
        for i, k in enumerate(keys):
            comma = "," if i + 1 < len(keys) else ""
            lines.append(
                f"      {json.dumps(k, ensure_ascii=False)}: {json.dumps(s_dict[k], ensure_ascii=False)}{comma}"
            )
        lines.append("    }" + ("," if li + 1 < len(locales) else ""))
    lines.extend(["  },", '  "objects": ['])
    objs = data["objects"]
    for i, o in enumerate(objs):
        comma = "," if i + 1 < len(objs) else ""
        ro = "true" if o.get("readonly", True) else "false"
        lines.append("    {")
        lines.append(
            f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, '
            f'"base_id": {json.dumps(o.get("base_id", ""))}, "readonly": {ro},'
        )
        f_items = ", ".join(
            f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}"
            for k, v in o["fields"].items()
        )
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.extend(["  ]", "}"])
    return "\n".join(lines) + "\n"


NEW_STRINGS_EN = {
    # Mage
    "str.ab.fireball": "Fireball",
    "str.ab.mage_frost_nova": "Frost Nova",
    "str.ab.cone_of_cold": "Cone of Cold",
    "str.ab.arcane_missiles": "Arcane Missiles",
    "str.buff.mage_frost_nova": "Frost Nova (Frozen)",
    # Priest
    "str.ab.mind_flay": "Mind Flay",
    "str.ab.flash_heal": "Flash Heal",
    "str.ab.shadow_word_death": "Shadow Word: Death",
    "str.buff.mind_flay": "Mind Flay (Slow + Shadow DoT)",
    # Warrior
    "str.ab.bloodthirst": "Bloodthirst",
    "str.ab.shield_slam": "Shield Slam",
    "str.ab.battle_shout": "Battle Shout",
    "str.buff.sunder": "Sunder Armor (-30 Armor/Stack)",
    "str.buff.battle_shout": "Battle Shout (+12% Damage)",
    # Rogue
    "str.ab.backstab": "Backstab",
    "str.ab.rupture": "Rupture",
    "str.ab.slice_and_dice": "Slice and Dice",
    "str.buff.rupture": "Rupture (Bleed DoT)",
    "str.buff.slice_and_dice": "Slice and Dice (+12% AS, +5% Melee Haste)",
    # Warlock
    "str.ab.warlock_shadow_bolt": "Shadow Bolt",
    "str.ab.corruption": "Corruption",
    "str.ab.immolate": "Immolate",
    "str.ab.life_tap": "Life Tap",
    "str.ab.fear": "Fear",
    "str.buff.corruption": "Corruption (Shadow DoT)",
    "str.buff.immolate": "Immolate (Fire DoT)",
    "str.buff.fear": "Feared",
    # Paladin
    "str.ab.crusader_strike": "Crusader Strike",
    "str.ab.divine_shield": "Divine Shield",
    "str.ab.flash_of_light": "Flash of Light",
    "str.ab.exorcism": "Exorcism",
    # Druid
    "str.ab.wrath": "Wrath",
    "str.ab.shred": "Shred",
    "str.ab.swipe": "Swipe",
    "str.ab.rejuvenation": "Rejuvenation",
    "str.ab.barkskin": "Barkskin",
    "str.buff.druid_rip": "Rip (Bleed DoT)",
    "str.buff.barkskin": "Barkskin (+45 Armor, Shield)",
    # Shaman
    "str.ab.lightning_bolt": "Lightning Bolt",
    "str.ab.stormstrike": "Stormstrike",
    "str.ab.flame_shock": "Flame Shock",
    "str.ab.chain_heal": "Chain Heal",
    "str.buff.flame_shock": "Flame Shock (Fire DoT)",
    # Hunter
    "str.ab.arcane_shot": "Arcane Shot",
    "str.ab.serpent_sting": "Serpent Sting",
    "str.ab.kill_shot": "Kill Shot",
    "str.ab.steady_shot": "Steady Shot",
    "str.buff.serpent_sting": "Serpent Sting (Nature DoT)",
}

NEW_STRINGS_ZH = {
    # Mage
    "str.ab.fireball": "火球术",
    "str.ab.mage_frost_nova": "冰霜新星",
    "str.ab.cone_of_cold": "冰锥术",
    "str.ab.arcane_missiles": "奥术飞弹",
    "str.buff.mage_frost_nova": "冰霜新星（冻结定身）",
    # Priest
    "str.ab.mind_flay": "精神鞭笞",
    "str.ab.flash_heal": "快速治疗",
    "str.ab.shadow_word_death": "暗言术：灭",
    "str.buff.mind_flay": "精神鞭笞（减速暗痛）",
    # Warrior
    "str.ab.bloodthirst": "嗜血",
    "str.ab.shield_slam": "盾牌猛击",
    "str.ab.battle_shout": "战斗怒吼",
    "str.buff.sunder": "破甲（护甲降低）",
    "str.buff.battle_shout": "战斗怒吼（伤害+12%）",
    # Rogue
    "str.ab.backstab": "背刺",
    "str.ab.rupture": "割裂",
    "str.ab.slice_and_dice": "切割",
    "str.buff.rupture": "割裂（持续流血）",
    "str.buff.slice_and_dice": "切割（攻速+12%，急速+5%）",
    # Warlock
    "str.ab.warlock_shadow_bolt": "暗影箭",
    "str.ab.corruption": "腐蚀术",
    "str.ab.immolate": "献祭",
    "str.ab.life_tap": "生命分流",
    "str.ab.fear": "恐惧术",
    "str.buff.corruption": "腐蚀术（暗影持续伤害）",
    "str.buff.immolate": "献祭（烈焰灼烧）",
    "str.buff.fear": "恐惧（沉默缴械）",
    # Paladin
    "str.ab.crusader_strike": "十字军打击",
    "str.ab.divine_shield": "圣盾术",
    "str.ab.flash_of_light": "圣光闪现",
    "str.ab.exorcism": "驱邪术",
    # Druid
    "str.ab.wrath": "愤怒",
    "str.ab.shred": "撕碎",
    "str.ab.swipe": "横扫",
    "str.ab.rejuvenation": "回春术",
    "str.ab.barkskin": "树皮术",
    "str.buff.druid_rip": "割裂流血",
    "str.buff.barkskin": "树皮术（护甲+45，护盾）",
    # Shaman
    "str.ab.lightning_bolt": "闪电箭",
    "str.ab.stormstrike": "风暴打击",
    "str.ab.flame_shock": "烈焰震击",
    "str.ab.chain_heal": "治疗链",
    "str.buff.flame_shock": "烈焰震击（火焰持续伤害）",
    # Hunter
    "str.ab.arcane_shot": "奥术射击",
    "str.ab.serpent_sting": "毒蛇钉刺",
    "str.ab.kill_shot": "杀戮射击",
    "str.ab.steady_shot": "稳固射击",
    "str.buff.serpent_sting": "毒蛇钉刺（自然毒伤）",
}

NEW_BUFFS = [
    {
        "id": "buff.mage.frost_nova", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.mage_frost_nova", "duration": 4.0, "is_rooted": True,
            "move_speed_pct": -0.60, "break_on_damage": True, "is_harmful": True,
            "dispel_type": "magic", "art_icon": "ui/icons/buffs/mage_frost_nova.png",
        },
    },
    {
        "id": "buff.priest.mind_flay", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.mind_flay", "duration": 4.0, "dot_per_sec": 32.0,
            "dot_school": "shadow", "move_speed_pct": -0.35, "is_harmful": True,
            "dispel_type": "magic", "art_icon": "ui/icons/buffs/priest_mind_flay.png",
        },
    },
    {
        "id": "buff.warrior.sunder", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.sunder", "duration": 8.0, "armor_flat": -30.0,
            "max_stacks": 3, "stack_rule": "stack", "is_harmful": True,
            "dispel_type": "none", "art_icon": "ui/icons/buffs/warrior_sunder.png",
        },
    },
    {
        "id": "buff.warrior.battle_shout", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.battle_shout", "duration": 20.0, "damage_pct": 0.12,
            "is_harmful": False, "dispel_type": "none",
            "art_icon": "ui/icons/buffs/warrior_battle_shout.png",
        },
    },
    {
        "id": "buff.rogue.rupture", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.rupture", "duration": 8.0, "dot_per_sec": 52.0,
            "dot_school": "physical", "max_stacks": 1, "stack_rule": "refresh",
            "is_harmful": True, "dispel_type": "none",
            "art_icon": "ui/icons/buffs/rogue_rupture.png",
        },
    },
    {
        "id": "buff.rogue.slice_and_dice", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.slice_and_dice", "duration": 10.0, "attack_speed_pct": 0.12,
            "melee_haste_pct": 0.05, "is_harmful": False, "dispel_type": "none",
            "art_icon": "ui/icons/buffs/rogue_slice_and_dice.png",
        },
    },
    {
        "id": "buff.warlock.corruption", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.corruption", "duration": 10.0, "dot_per_sec": 38.0,
            "dot_school": "shadow", "max_stacks": 1, "stack_rule": "refresh",
            "is_harmful": True, "dispel_type": "magic",
            "art_icon": "ui/icons/buffs/warlock_corruption.png",
        },
    },
    {
        "id": "buff.warlock.immolate", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.immolate", "duration": 8.0, "dot_per_sec": 34.0,
            "dot_school": "fire", "max_stacks": 1, "stack_rule": "refresh",
            "is_harmful": True, "dispel_type": "magic",
            "art_icon": "ui/icons/buffs/warlock_immolate.png",
        },
    },
    {
        "id": "buff.warlock.fear", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.fear", "duration": 4.5, "is_silenced": True,
            "is_disarmed": True, "move_speed_pct": -0.50, "break_on_damage": True,
            "is_harmful": True, "dispel_type": "magic",
            "art_icon": "ui/icons/buffs/warlock_fear.png",
        },
    },
    {
        "id": "buff.druid.rip", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.druid_rip", "duration": 6.0, "dot_per_sec": 34.0,
            "dot_school": "physical", "max_stacks": 2, "stack_rule": "stack",
            "is_harmful": True, "dispel_type": "none",
            "art_icon": "ui/icons/buffs/druid_rip.png",
        },
    },
    {
        "id": "buff.druid.barkskin", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.barkskin", "duration": 8.0, "armor_flat": 45.0,
            "shield_absorb": 240.0, "is_harmful": False, "dispel_type": "none",
            "art_icon": "ui/icons/buffs/druid_barkskin.png",
        },
    },
    {
        "id": "buff.shaman.flame_shock", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.flame_shock", "duration": 9.0, "dot_per_sec": 34.0,
            "dot_school": "fire", "max_stacks": 1, "stack_rule": "refresh",
            "is_harmful": True, "dispel_type": "magic",
            "art_icon": "ui/icons/buffs/shaman_flame_shock.png",
        },
    },
    {
        "id": "buff.hunter.serpent_sting", "kind": "buff", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.buff.serpent_sting", "duration": 10.0, "dot_per_sec": 32.0,
            "dot_school": "nature", "max_stacks": 1, "stack_rule": "refresh",
            "is_harmful": True, "dispel_type": "poison",
            "art_icon": "ui/icons/buffs/hunter_serpent_sting.png",
        },
    },
]

NEW_ABILITIES = [
    # --- MAGE ---
    {
        "id": "ability.mage.fireball", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.fireball", "target_type": "unit_enemy", "spell_effect": "projectile",
            "damage_school": "fire", "vfx_kind": "pyroblast", "hotkey": "7", "max_level": 4,
            "damage": [25.0, 42.0, 64.0, 92.0], "mana_cost": [30.0, 36.0, 42.0, 48.0],
            "cooldown": [1.4, 1.25, 1.1, 1.0], "cast_time": 0.65, "cast_range": 11.5,
            "aoe_radius": 1.8, "apply_buff": "buff.base.fiery_burn", "buff_duration": 4.0,
            "sfx_cast": "sound.base.fire",
        },
    },
    {
        "id": "ability.mage.frost_nova", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.mage_frost_nova", "target_type": "self", "spell_effect": "aoe_damage",
            "damage_school": "frost", "vfx_kind": "frost_nova", "hotkey": "8", "max_level": 4,
            "damage": [70.0, 110.0, 160.0, 225.0], "mana_cost": [35.0, 42.0, 48.0, 56.0],
            "cooldown": [10.0, 9.0, 8.0, 7.0], "cast_range": 0.0, "aoe_radius": 4.8,
            "apply_buff": "buff.mage.frost_nova", "buff_duration": 4.0,
            "sfx_cast": "sound.base.frost",
        },
    },
    {
        "id": "ability.mage.cone_of_cold", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.cone_of_cold", "target_type": "cone", "cone_angle_deg": 95.0,
            "spell_effect": "aoe_damage", "damage_school": "frost", "vfx_kind": "cone_of_cold",
            "hotkey": "Z", "max_level": 4, "damage": [110.0, 175.0, 250.0, 345.0],
            "mana_cost": [36.0, 44.0, 52.0, 60.0], "cooldown": [6.0, 5.4, 4.8, 4.2],
            "cast_range": 6.5, "aoe_radius": 6.5, "apply_buff": "buff.base.frost_slow",
            "buff_duration": 5.0, "sfx_cast": "sound.base.frost",
        },
    },
    {
        "id": "ability.mage.arcane_missiles", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.arcane_missiles", "target_type": "unit_enemy", "spell_effect": "chain",
            "chain_bounces": 3, "damage_school": "arcane", "vfx_kind": "arcane_missiles",
            "hotkey": "9", "max_level": 4, "damage": [125.0, 195.0, 280.0, 385.0],
            "mana_cost": [38.0, 46.0, 54.0, 62.0], "cooldown": [3.0, 2.7, 2.4, 2.1],
            "cast_time": 0.60, "cast_range": 11.5, "aoe_radius": 4.5,
        },
    },
    # --- PRIEST ---
    {
        "id": "ability.priest.mind_flay", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.mind_flay", "target_type": "unit_enemy", "spell_effect": "projectile",
            "damage_school": "shadow", "vfx_kind": "shadow_bolt", "hotkey": "8", "max_level": 4,
            "damage": [65.0, 105.0, 155.0, 215.0], "mana_cost": [24.0, 30.0, 36.0, 42.0],
            "cooldown": [1.5, 1.35, 1.2, 1.05], "cast_time": 0.55, "cast_range": 11.0,
            "aoe_radius": 1.6, "apply_buff": "buff.priest.mind_flay", "buff_duration": 4.0,
        },
    },
    {
        "id": "ability.priest.flash_heal", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.flash_heal", "target_type": "unit_ally", "hits_allies": True,
            "spell_effect": "aoe_damage", "damage_school": "arcane", "vfx_kind": "holy_light",
            "hotkey": "9", "max_level": 4, "heal": [210.0, 325.0, 465.0, 640.0],
            "mana_cost": [34.0, 42.0, 50.0, 58.0], "cooldown": [2.8, 2.5, 2.2, 1.9],
            "cast_time": 0.55, "cast_range": 12.0, "aoe_radius": 1.5,
        },
    },
    {
        "id": "ability.priest.shadow_word_death", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.shadow_word_death", "target_type": "unit_enemy", "spell_effect": "execute",
            "damage_school": "shadow", "vfx_kind": "shadow_fury", "hotkey": "0", "max_level": 4,
            "damage": [155.0, 240.0, 345.0, 475.0], "mana_cost": [36.0, 44.0, 52.0, 60.0],
            "cooldown": [5.8, 5.2, 4.6, 4.0], "cast_range": 11.0, "aoe_radius": 1.8,
        },
    },
    # --- WARRIOR ---
    {
        "id": "ability.warrior.bloodthirst", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.bloodthirst", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "physical", "vfx_kind": "mortal_strike", "hotkey": "0", "max_level": 4,
            "damage": [28.0, 58.0, 96.0, 145.0], "weapon_dmg_pct": 1.05, "lifesteal_ratio": 0.30,
            "mana_cost": [20.0, 20.0, 20.0, 20.0], "cooldown": [3.8, 3.4, 3.0, 2.7],
            "cast_range": 3.5, "aoe_radius": 2.2, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.warrior.shield_slam", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.shield_slam", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "physical", "vfx_kind": "shield_wall", "hotkey": "-", "max_level": 4,
            "damage": [52.0, 92.0, 145.0, 215.0], "weapon_dmg_pct": 0.85,
            "mana_cost": [20.0, 20.0, 20.0, 20.0], "cooldown": [4.5, 4.0, 3.6, 3.2],
            "cast_range": 3.5, "aoe_radius": 2.2, "threat_bonus": 280.0,
            "apply_buff": "buff.warrior.sunder", "buff_duration": 8.0, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.warrior.battle_shout", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.battle_shout", "target_type": "self", "hits_allies": True,
            "spell_effect": "aoe_damage", "damage_school": "physical", "vfx_kind": "battle_roar",
            "hotkey": "=", "max_level": 4, "mana_cost": [0.0, 0.0, 0.0, 0.0],
            "resource_generate": 18.0, "cooldown": [16.0, 14.0, 12.0, 10.0],
            "cast_range": 0.0, "aoe_radius": 9.0, "apply_buff": "buff.warrior.battle_shout",
            "buff_duration": 20.0,
        },
    },
    # --- ROGUE ---
    {
        "id": "ability.rogue.backstab", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.backstab", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "physical", "vfx_kind": "eviscerate", "hotkey": "7", "max_level": 4,
            "damage": [38.0, 115.0, 245.0, 450.0], "weapon_dmg_pct": 0.32,
            "mana_cost": [35.0, 35.0, 35.0, 35.0], "combo_delta": 2,
            "cooldown": [3.4, 3.1, 2.8, 2.5], "cast_range": 3.4, "aoe_radius": 2.0,
            "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.rogue.rupture", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.rupture", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "physical", "vfx_kind": "mortal_strike", "hotkey": "8", "max_level": 4,
            "damage": [38.0, 66.0, 102.0, 148.0], "weapon_dmg_pct": 0.55,
            "mana_cost": [25.0, 25.0, 25.0, 25.0], "combo_delta": -1,
            "cooldown": [5.5, 5.0, 4.5, 4.0], "cast_range": 3.4, "aoe_radius": 2.0,
            "apply_buff": "buff.rogue.rupture", "buff_duration": 8.0, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.rogue.slice_and_dice", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.slice_and_dice", "target_type": "self", "hits_allies": True,
            "spell_effect": "self_buff", "damage_school": "physical", "vfx_kind": "whirlwind_blades",
            "hotkey": "9", "max_level": 4, "mana_cost": [25.0, 25.0, 25.0, 25.0],
            "cooldown": [20.0, 18.0, 16.5, 15.0], "cast_range": 0.0, "aoe_radius": 0.0,
            "apply_buff": "buff.rogue.slice_and_dice", "buff_duration": 10.0,
        },
    },
    # --- WARLOCK ---
    {
        "id": "ability.warlock.shadow_bolt", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.warlock_shadow_bolt", "target_type": "unit_enemy",
            "spell_effect": "projectile", "damage_school": "shadow", "vfx_kind": "shadow_bolt",
            "hotkey": "9", "max_level": 4, "damage": [20.0, 34.0, 52.0, 74.0],
            "mana_cost": [28.0, 34.0, 40.0, 46.0], "cooldown": [1.4, 1.25, 1.1, 1.0],
            "cast_time": 0.60, "cast_range": 11.5, "aoe_radius": 1.8,
        },
    },
    {
        "id": "ability.warlock.corruption", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.corruption", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "shadow", "vfx_kind": "soul_siphon", "hotkey": "0", "max_level": 4,
            "damage": [28.0, 46.0, 70.0, 100.0], "mana_cost": [26.0, 32.0, 38.0, 44.0],
            "cooldown": [3.8, 3.4, 3.0, 2.7], "cast_range": 11.5, "aoe_radius": 2.0,
            "apply_buff": "buff.warlock.corruption", "buff_duration": 10.0,
        },
    },
    {
        "id": "ability.warlock.immolate", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.immolate", "target_type": "unit_enemy", "spell_effect": "projectile",
            "damage_school": "fire", "vfx_kind": "fel_flame_nova", "hotkey": "-", "max_level": 4,
            "damage": [20.0, 34.0, 52.0, 74.0], "mana_cost": [32.0, 38.0, 45.0, 52.0],
            "cooldown": [4.0, 3.6, 3.2, 2.8], "cast_time": 0.55, "cast_range": 11.5,
            "aoe_radius": 2.0, "apply_buff": "buff.warlock.immolate", "buff_duration": 8.0,
            "sfx_cast": "sound.base.fire",
        },
    },
    {
        "id": "ability.warlock.life_tap", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.life_tap", "target_type": "self", "hits_allies": True,
            "spell_effect": "life_tap", "damage_school": "shadow", "vfx_kind": "soul_rend",
            "hotkey": "=", "max_level": 4, "mana_cost": [0.0, 0.0, 0.0, 0.0],
            "resource_generate": 260.0, "cooldown": [8.0, 7.0, 6.0, 5.0],
            "cast_range": 0.0, "aoe_radius": 0.0,
        },
    },
    {
        "id": "ability.warlock.fear", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.fear", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "shadow", "vfx_kind": "psychic_scream", "hotkey": "Z", "max_level": 4,
            "damage": [25.0, 40.0, 60.0, 85.0], "mana_cost": [34.0, 40.0, 46.0, 54.0],
            "cooldown": [10.0, 9.0, 8.0, 7.0], "cast_time": 0.50, "cast_range": 10.5,
            "aoe_radius": 1.8, "apply_buff": "buff.warlock.fear", "buff_duration": 4.5,
        },
    },
    # --- PALADIN ---
    {
        "id": "ability.paladin.crusader_strike", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.crusader_strike", "target_type": "unit_enemy",
            "spell_effect": "aoe_damage", "damage_school": "physical", "vfx_kind": "judgement",
            "hotkey": "0", "max_level": 4, "damage": [38.0, 70.0, 112.0, 165.0],
            "weapon_dmg_pct": 1.15, "mana_cost": [24.0, 28.0, 32.0, 36.0],
            "cooldown": [3.0, 2.7, 2.4, 2.1], "cast_range": 3.5, "aoe_radius": 2.2,
            "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.paladin.divine_shield", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.divine_shield", "target_type": "self", "hits_allies": True,
            "spell_effect": "cloak_dispel", "damage_school": "arcane", "vfx_kind": "shield_barrier",
            "hotkey": "-", "max_level": 4, "mana_cost": [40.0, 40.0, 40.0, 40.0],
            "cooldown": [22.0, 19.0, 16.5, 14.0], "cast_range": 0.0, "aoe_radius": 0.0,
            "triggers_gcd": False, "apply_buff": "buff.base.divine_shield", "buff_duration": 5.0,
        },
    },
    {
        "id": "ability.paladin.flash_of_light", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.flash_of_light", "target_type": "unit_ally", "hits_allies": True,
            "spell_effect": "aoe_damage", "damage_school": "arcane", "vfx_kind": "holy_light",
            "hotkey": "=", "max_level": 4, "heal": [200.0, 310.0, 445.0, 615.0],
            "mana_cost": [32.0, 38.0, 45.0, 52.0], "cooldown": [2.9, 2.6, 2.3, 2.0],
            "cast_time": 0.55, "cast_range": 11.5, "aoe_radius": 1.5,
        },
    },
    {
        "id": "ability.paladin.exorcism", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.exorcism", "target_type": "unit_enemy", "spell_effect": "projectile",
            "damage_school": "fire", "vfx_kind": "holy_nova", "hotkey": "Z", "max_level": 4,
            "damage": [125.0, 195.0, 280.0, 385.0], "mana_cost": [36.0, 42.0, 50.0, 58.0],
            "cooldown": [5.2, 4.7, 4.2, 3.8], "cast_range": 11.0, "aoe_radius": 2.0,
        },
    },
    # --- DRUID ---
    {
        "id": "ability.druid.wrath", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.wrath", "target_type": "unit_enemy", "spell_effect": "projectile",
            "damage_school": "nature", "vfx_kind": "moonfire", "hotkey": "9", "max_level": 4,
            "damage": [120.0, 188.0, 270.0, 370.0], "mana_cost": [26.0, 32.0, 38.0, 44.0],
            "cooldown": [2.2, 2.0, 1.8, 1.6], "cast_time": 0.55, "cast_range": 11.5,
            "aoe_radius": 1.8,
        },
    },
    {
        "id": "ability.druid.shred", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.shred", "target_type": "unit_enemy", "spell_effect": "aoe_damage",
            "damage_school": "physical", "vfx_kind": "eviscerate", "hotkey": "0", "max_level": 4,
            "damage": [45.0, 82.0, 130.0, 190.0], "weapon_dmg_pct": 1.30,
            "mana_cost": [22.0, 26.0, 30.0, 34.0], "cooldown": [2.4, 2.2, 2.0, 1.8],
            "cast_range": 3.5, "aoe_radius": 2.0, "apply_buff": "buff.druid.rip",
            "buff_duration": 6.0, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.druid.swipe", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.swipe", "target_type": "cone", "cone_angle_deg": 120.0,
            "spell_effect": "aoe_damage", "damage_school": "physical", "vfx_kind": "whirlwind_blades",
            "hotkey": "-", "max_level": 4, "damage": [48.0, 86.0, 135.0, 198.0],
            "weapon_dmg_pct": 0.95, "mana_cost": [28.0, 32.0, 38.0, 44.0],
            "cooldown": [4.0, 3.6, 3.2, 2.8], "cast_range": 4.0, "aoe_radius": 4.2,
            "threat_bonus": 180.0, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.druid.rejuvenation", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.rejuvenation", "target_type": "unit_ally", "hits_allies": True,
            "spell_effect": "zone_hot", "damage_school": "nature", "vfx_kind": "tranquility",
            "hotkey": "=", "max_level": 4, "heal": [220.0, 340.0, 485.0, 670.0],
            "mana_cost": [32.0, 38.0, 46.0, 54.0], "cooldown": [4.0, 3.6, 3.2, 2.8],
            "cast_range": 11.5, "aoe_radius": 2.4, "zone_duration": 4.0, "zone_interval": 0.8,
        },
    },
    {
        "id": "ability.druid.barkskin", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.barkskin", "target_type": "self", "hits_allies": True,
            "spell_effect": "shield", "damage_school": "nature", "vfx_kind": "entangling_roots",
            "hotkey": "Z", "max_level": 4, "mana_cost": [0.0, 0.0, 0.0, 0.0],
            "cooldown": [14.0, 12.5, 11.0, 9.5], "cast_range": 0.0, "aoe_radius": 0.0,
            "shield_amount": 240.0, "triggers_gcd": False,
            "apply_buff": "buff.druid.barkskin", "buff_duration": 8.0,
        },
    },
    # --- SHAMAN ---
    {
        "id": "ability.shaman.lightning_bolt", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.lightning_bolt", "target_type": "unit_enemy",
            "spell_effect": "projectile", "damage_school": "nature", "vfx_kind": "chain_lightning",
            "hotkey": "-", "max_level": 4, "damage": [118.0, 185.0, 265.0, 365.0],
            "mana_cost": [26.0, 32.0, 38.0, 44.0], "cooldown": [2.2, 2.0, 1.8, 1.6],
            "cast_time": 0.60, "cast_range": 11.5, "aoe_radius": 1.8,
        },
    },
    {
        "id": "ability.shaman.stormstrike", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.stormstrike", "target_type": "unit_enemy",
            "spell_effect": "aoe_damage", "damage_school": "physical", "vfx_kind": "thunder_clap",
            "hotkey": "=", "max_level": 4, "damage": [40.0, 74.0, 118.0, 175.0],
            "weapon_dmg_pct": 1.1, "mana_cost": [18.0, 20.0, 22.0, 24.0],
            "resource_generate": 55.0, "cooldown": [3.8, 3.4, 3.0, 2.7],
            "cast_range": 3.5, "aoe_radius": 2.4, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.shaman.flame_shock", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.flame_shock", "target_type": "unit_enemy",
            "spell_effect": "aoe_damage", "damage_school": "fire", "vfx_kind": "lava_burst",
            "hotkey": "Z", "max_level": 4, "damage": [82.0, 128.0, 185.0, 255.0],
            "mana_cost": [20.0, 24.0, 28.0, 32.0], "cooldown": [4.5, 4.0, 3.6, 3.2],
            "cast_range": 10.5, "aoe_radius": 2.0, "apply_buff": "buff.shaman.flame_shock",
            "buff_duration": 9.0, "sfx_cast": "sound.base.fire",
        },
    },
    {
        "id": "ability.shaman.chain_heal", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.chain_heal", "target_type": "unit_ally", "hits_allies": True,
            "spell_effect": "aoe_damage", "damage_school": "nature", "vfx_kind": "healing_rain",
            "hotkey": "X", "max_level": 4, "heal": [220.0, 340.0, 485.0, 670.0],
            "mana_cost": [44.0, 52.0, 62.0, 72.0], "cooldown": [4.6, 4.1, 3.6, 3.1],
            "cast_time": 0.65, "cast_range": 11.5, "aoe_radius": 5.5,
        },
    },
    # --- HUNTER ---
    {
        "id": "ability.hunter.arcane_shot", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.arcane_shot", "target_type": "unit_enemy", "min_range": 1.8,
            "spell_effect": "projectile", "damage_school": "arcane", "vfx_kind": "arcane_missiles",
            "hotkey": "-", "max_level": 4, "damage": [115.0, 182.0, 265.0, 370.0],
            "weapon_dmg_pct": 0.95, "mana_cost": [20.0, 20.0, 20.0, 20.0],
            "cooldown": [3.2, 2.9, 2.6, 2.3], "cast_range": 12.0, "aoe_radius": 1.8,
            "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.hunter.serpent_sting", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.serpent_sting", "target_type": "unit_enemy", "min_range": 1.8,
            "spell_effect": "projectile", "damage_school": "nature", "vfx_kind": "poison_fan",
            "hotkey": "=", "max_level": 4, "damage": [48.0, 76.0, 112.0, 158.0],
            "mana_cost": [15.0, 15.0, 15.0, 15.0], "cooldown": [4.5, 4.0, 3.6, 3.2],
            "cast_range": 12.0, "aoe_radius": 1.8, "apply_buff": "buff.hunter.serpent_sting",
            "buff_duration": 10.0, "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.hunter.kill_shot", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.kill_shot", "target_type": "unit_enemy", "min_range": 1.8,
            "spell_effect": "execute", "damage_school": "physical", "vfx_kind": "hunter_aimed_shot",
            "hotkey": "Z", "max_level": 4, "damage": [140.0, 215.0, 310.0, 425.0],
            "weapon_dmg_pct": 1.05, "mana_cost": [15.0, 15.0, 15.0, 15.0],
            "cooldown": [7.0, 6.2, 5.5, 4.8], "cast_range": 13.0, "aoe_radius": 1.8,
            "sfx_cast": "sound.base.hit",
        },
    },
    {
        "id": "ability.hunter.steady_shot", "kind": "ability", "base_id": "", "readonly": True,
        "fields": {
            "name_key": "str.ab.steady_shot", "target_type": "unit_enemy", "min_range": 1.8,
            "spell_effect": "projectile", "damage_school": "physical", "vfx_kind": "hunter_multi_shot",
            "hotkey": "X", "max_level": 4, "damage": [80.0, 128.0, 188.0, 265.0],
            "weapon_dmg_pct": 0.85, "mana_cost": [0.0, 0.0, 0.0, 0.0],
            "resource_generate": 24.0, "cooldown": [2.6, 2.4, 2.2, 2.0],
            "cast_time": 0.0, "cast_range": 12.0, "aoe_radius": 1.8,
            "sfx_cast": "sound.base.hit",
        },
    },
]

# Full hero ability lists (original slots 0..N-1 preserved verbatim, iconic classic skills appended)
HERO_ABILITY_LISTS = {
    "unit.hero.mage": [
        "ability.wow.frostbolt", "ability.wow.blizzard", "ability.base.blink",
        "ability.wow.pyroblast", "ability.wow.ice_block", "ability.base.summon_elemental",
        "ability.mage.fireball", "ability.mage.frost_nova", "ability.mage.cone_of_cold",
        "ability.base.polymorph", "ability.mage.evocation", "ability.mage.arcane_missiles",
    ],
    "unit.hero.priest": [
        "ability.wow.penance", "ability.wow.shadow_word_pain", "ability.wow.psychic_scream",
        "ability.wow.guardian_spirit", "ability.base.power_word_shield", "ability.base.dispel_magic",
        "ability.class.mind_blast", "ability.priest.mind_flay", "ability.priest.flash_heal",
        "ability.class.holy_nova", "ability.priest.shadow_word_death",
    ],
    "unit.hero.warrior": [
        "ability.class.charge", "ability.wow.mortal_strike", "ability.wow.thunder_clap",
        "ability.wow.bladestorm", "ability.wow.execute", "ability.wow.shield_wall",
        "ability.warrior.defensive_stance", "ability.warrior.berserker_stance",
        "ability.base.taunt_roar",
        "ability.class.whirlwind", "ability.warrior.bloodthirst",
        "ability.warrior.shield_slam", "ability.warrior.battle_shout",
    ],
    "unit.hero.rogue": [
        "ability.class.sinister_strike", "ability.class.fan_of_knives", "ability.class.eviscerate",
        "ability.wow.kidney_shot", "ability.class.shadowstep", "ability.wow.cloak_of_shadows",
        "ability.rogue.backstab", "ability.rogue.rupture", "ability.rogue.slice_and_dice",
        "ability.wow.vanish", "ability.wow.killing_spree",
    ],
    "unit.hero.warlock": [
        "ability.wow.chaos_bolt", "ability.class.rain_of_fire", "ability.class.curse_agony",
        "ability.wow.infernal_summon", "ability.wow.death_coil", "ability.wow.hellfire",
        "ability.warlock.drain_soul", "ability.warlock.soul_fire",
        "ability.warlock.shadow_bolt", "ability.warlock.corruption",
        "ability.warlock.immolate", "ability.warlock.life_tap", "ability.warlock.fear",
    ],
    "unit.hero.paladin": [
        "ability.class.judgement", "ability.wow.divine_storm", "ability.wow.hammer_of_justice",
        "ability.wow.avenging_wings", "ability.wow.lay_on_hands", "ability.base.devotion_aura",
        "ability.paladin.seal_righteousness", "ability.paladin.seal_wisdom",
        "ability.paladin.seal_light",
        "ability.paladin.crusader_strike", "ability.class.consecration",
        "ability.paladin.divine_shield", "ability.paladin.flash_of_light",
        "ability.paladin.exorcism",
    ],
    "unit.hero.druid": [
        "ability.class.moonfire", "ability.base.entangling_roots", "ability.wow.typhoon",
        "ability.class.starfall", "ability.wow.tranquility", "ability.wow.summon_treants",
        "ability.druid.bear_form", "ability.druid.cat_form",
        "ability.druid.wrath", "ability.druid.shred", "ability.druid.swipe",
        "ability.druid.rejuvenation", "ability.druid.barkskin",
    ],
    "unit.hero.shaman": [
        "ability.class.chain_lightning", "ability.class.lava_burst", "ability.wow.earthquake",
        "ability.wow.bloodlust", "ability.wow.healing_rain", "ability.wow.summon_wolves",
        "ability.shaman.totem_stoneskin", "ability.shaman.totem_windfury",
        "ability.shaman.totem_searing", "ability.shaman.totem_healing_stream",
        "ability.shaman.lightning_bolt", "ability.shaman.stormstrike",
        "ability.shaman.flame_shock", "ability.class.frost_shock",
        "ability.shaman.chain_heal",
    ],
    "unit.hero.hunter": [
        "ability.hunter.aimed_shot", "ability.hunter.multi_shot", "ability.hunter.freezing_trap",
        "ability.hunter.call_pet", "ability.hunter.bestial_wrath", "ability.hunter.disengage",
        "ability.hunter.aspect_hawk", "ability.hunter.aspect_monkey",
        "ability.hunter.aspect_cheetah", "ability.hunter.aspect_viper",
        "ability.hunter.arcane_shot", "ability.hunter.serpent_sting",
        "ability.hunter.kill_shot", "ability.hunter.steady_shot",
    ],
}

# Optimize talent enhance_ability_id mappings across all 27 specs so new classic skills
# and T7 keystones are seamlessly woven into every specialization tree.
# Note: Mage Frost preserves Blizzard & Frostbolt bonuses for test_sim_determinism.
TALENT_ENHANCE_UPDATES = {
    # --- MAGE ---
    # Frost (keep Blizzard/Frostbolt intact, add Frost Nova, Cone of Cold & Frozen Orb)
    "talent.mage.piercing_ice": "ability.wow.frostbolt,ability.mage.frost_nova,ability.mage.cone_of_cold",
    "talent.mage.cold_snap": "ability.wow.frostbolt,ability.wow.blizzard,ability.wow.ice_block,ability.mage.frost_nova,ability.mage.cone_of_cold",
    "talent.mage.frost_expertise": "ability.wow.blizzard,ability.wow.frostbolt,ability.mage.cone_of_cold",
    "talent.mage.frost_grand_master": "ability.wow.blizzard,ability.wow.frostbolt,ability.wow.ice_block,ability.mage.frost_nova,ability.mage.cone_of_cold,ability.talent.frozen_orb",
    # Fire
    "talent.mage.fire_improved_pyroblast": "ability.wow.pyroblast,ability.mage.fireball",
    "talent.mage.blazing_blink": "ability.mage.fireball,ability.base.blink",
    "talent.mage.pyroblast_mastery": "ability.wow.pyroblast,ability.mage.fireball",
    "talent.mage.fire_improved_arcane_blink": "ability.mage.fireball,ability.base.blink",
    "talent.mage.fire_power": "ability.mage.fireball,ability.wow.pyroblast,ability.talent.dragons_breath",
    "talent.mage.fire_expertise": "ability.mage.fireball,ability.wow.pyroblast",
    "talent.mage.fire_grand_master": "ability.mage.fireball,ability.wow.pyroblast,ability.talent.dragons_breath",
    # Arcane
    "talent.mage.arcane_improved_summon_water_elemental": "ability.mage.arcane_missiles",
    "talent.mage.summon_water_elemental_mastery": "ability.mage.arcane_missiles,ability.mage.evocation",
    "talent.mage.arcane_improved_frostbolt": "ability.mage.arcane_missiles,ability.base.polymorph",
    "talent.mage.frostbolt_adept": "ability.mage.arcane_missiles,ability.base.blink",
    "talent.mage.arcane_improved_arcane_blink": "ability.base.blink,ability.mage.evocation",
    "talent.mage.arcane_expertise": "ability.mage.arcane_missiles,ability.base.blink,ability.talent.arcane_blast",
    "talent.mage.arcane_grand_master": "ability.mage.arcane_missiles,ability.base.blink,ability.mage.evocation,ability.talent.arcane_blast",
    # --- PRIEST ---
    # Holy
    "talent.priest.holy_improved_penance": "ability.priest.flash_heal,ability.wow.penance",
    "talent.priest.penance_radiance": "ability.priest.flash_heal,ability.class.holy_nova",
    "talent.priest.guardian_angel": "ability.wow.guardian_spirit,ability.priest.flash_heal",
    "talent.priest.serendipity": "ability.priest.flash_heal,ability.class.holy_nova,ability.wow.guardian_spirit",
    "talent.priest.holy_expertise": "ability.priest.flash_heal,ability.class.holy_nova,ability.wow.guardian_spirit",
    "talent.priest.holy_grand_master": "ability.priest.flash_heal,ability.class.holy_nova,ability.wow.guardian_spirit,ability.talent.divine_hymn",
    # Shadow
    "talent.priest.shadow_improved_shadow_word_pain": "ability.wow.shadow_word_pain,ability.priest.mind_flay",
    "talent.priest.psychic_horror": "ability.class.mind_blast,ability.wow.psychic_scream",
    "talent.priest.shadow_improved_psychic_scream": "ability.priest.shadow_word_death,ability.class.mind_blast",
    "talent.priest.shadowform_mastery": "ability.class.mind_blast,ability.priest.mind_flay,ability.priest.shadow_word_death,ability.wow.shadow_word_pain",
    "talent.priest.shadow_expertise": "ability.class.mind_blast,ability.priest.mind_flay,ability.wow.shadow_word_pain",
    "talent.priest.shadow_grand_master": "ability.class.mind_blast,ability.priest.mind_flay,ability.priest.shadow_word_death,ability.talent.void_torrent",
    # Discipline
    "talent.priest.discipline_improved_mass_dispel": "ability.wow.penance,ability.priest.flash_heal",
    "talent.priest.mass_dispel_adept": "ability.base.power_word_shield,ability.wow.penance,ability.base.dispel_magic",
    "talent.priest.discipline_improved_guardian_spirit": "ability.priest.flash_heal,ability.wow.guardian_spirit",
    "talent.priest.discipline_expertise": "ability.base.power_word_shield,ability.wow.penance,ability.priest.flash_heal",
    "talent.priest.discipline_grand_master": "ability.base.power_word_shield,ability.wow.penance,ability.priest.flash_heal,ability.talent.power_word_barrier",
    # --- WARRIOR ---
    # Arms
    "talent.warrior.arms_improved_bladestorm": "ability.wow.bladestorm,ability.class.whirlwind",
    "talent.warrior.bladestorm_king": "ability.wow.bladestorm,ability.class.whirlwind",
    "talent.warrior.tactician": "ability.class.charge,ability.wow.mortal_strike,ability.wow.execute,ability.warrior.battle_shout",
    "talent.warrior.arms_grand_master": "ability.wow.bladestorm,ability.wow.mortal_strike,ability.wow.execute,ability.talent.colossus_smash",
    # Protection
    "talent.warrior.protection_improved_thunder_clap": "ability.wow.thunder_clap,ability.warrior.shield_slam",
    "talent.warrior.improved_clap": "ability.wow.thunder_clap,ability.warrior.shield_slam",
    "talent.warrior.bastion_of_defense": "ability.warrior.shield_slam,ability.wow.thunder_clap,ability.wow.shield_wall",
    "talent.warrior.protection_expertise": "ability.warrior.shield_slam,ability.wow.thunder_clap,ability.wow.shield_wall",
    "talent.warrior.protection_grand_master": "ability.warrior.shield_slam,ability.wow.thunder_clap,ability.wow.shield_wall,ability.talent.shockwave",
    # Fury
    "talent.warrior.fury_improved_mortal_strike": "ability.warrior.bloodthirst",
    "talent.warrior.mortal_strike_mastery": "ability.warrior.bloodthirst,ability.class.whirlwind",
    "talent.warrior.fury_improved_execute": "ability.class.whirlwind,ability.wow.execute",
    "talent.warrior.execute_adept": "ability.warrior.bloodthirst,ability.wow.execute",
    "talent.warrior.fury_improved_bladestorm": "ability.class.whirlwind,ability.warrior.battle_shout",
    "talent.warrior.fury_expertise": "ability.warrior.bloodthirst,ability.class.whirlwind,ability.wow.execute",
    "talent.warrior.fury_grand_master": "ability.warrior.bloodthirst,ability.class.whirlwind,ability.wow.execute,ability.talent.rampage",
    # --- ROGUE ---
    # Assassination
    "talent.rogue.assassination_improved_venom_fan_of_knives": "ability.class.fan_of_knives,ability.rogue.rupture",
    "talent.rogue.venom_eviscerate": "ability.rogue.rupture,ability.class.eviscerate,ability.class.fan_of_knives",
    "talent.rogue.assassination_improved_eviscerate": "ability.class.eviscerate,ability.rogue.rupture",
    "talent.rogue.venomous_wounds": "ability.rogue.backstab,ability.rogue.rupture,ability.class.eviscerate,ability.class.fan_of_knives",
    "talent.rogue.assassination_expertise": "ability.rogue.rupture,ability.class.eviscerate,ability.class.fan_of_knives",
    "talent.rogue.assassination_grand_master": "ability.rogue.rupture,ability.class.eviscerate,ability.rogue.backstab,ability.talent.vendetta_strike",
    # Subtlety
    "talent.rogue.subtlety_improved_sinister_strike": "ability.rogue.backstab,ability.class.sinister_strike",
    "talent.rogue.shadowstep_ambush": "ability.rogue.backstab,ability.class.shadowstep,ability.wow.vanish",
    "talent.rogue.killing_dance": "ability.rogue.backstab,ability.class.eviscerate,ability.wow.killing_spree",
    "talent.rogue.subtlety_improved_shadowstep_ambush": "ability.class.shadowstep,ability.rogue.backstab",
    "talent.rogue.master_of_subtlety": "ability.rogue.backstab,ability.wow.vanish,ability.class.shadowstep,ability.wow.cloak_of_shadows",
    "talent.rogue.subtlety_expertise": "ability.rogue.backstab,ability.class.shadowstep,ability.wow.vanish",
    "talent.rogue.subtlety_grand_master": "ability.rogue.backstab,ability.class.shadowstep,ability.wow.vanish,ability.talent.shadow_dance",
    # Combat
    "talent.rogue.combat_improved_sinister_strike": "ability.class.sinister_strike,ability.rogue.slice_and_dice",
    "talent.rogue.sinister_strike_mastery": "ability.class.sinister_strike,ability.wow.killing_spree",
    "talent.rogue.combat_improved_eviscerate": "ability.class.eviscerate,ability.wow.killing_spree",
    "talent.rogue.eviscerate_adept": "ability.class.sinister_strike,ability.class.eviscerate,ability.rogue.slice_and_dice",
    "talent.rogue.combat_improved_venom_fan_of_knives": "ability.wow.killing_spree,ability.class.fan_of_knives",
    "talent.rogue.combat_expertise": "ability.class.sinister_strike,ability.wow.killing_spree,ability.class.eviscerate",
    "talent.rogue.combat_grand_master": "ability.class.sinister_strike,ability.wow.killing_spree,ability.rogue.slice_and_dice,ability.talent.blade_flurry",
    # --- WARLOCK ---
    # Affliction
    "talent.warlock.affliction_improved_curse_of_agony": "ability.warlock.corruption,ability.class.curse_agony",
    "talent.warlock.dark_harvest": "ability.warlock.corruption,ability.class.curse_agony,ability.warlock.drain_soul",
    "talent.warlock.coil_siphon": "ability.warlock.shadow_bolt,ability.wow.death_coil",
    "talent.warlock.affliction_improved_death_coil": "ability.warlock.corruption,ability.warlock.shadow_bolt",
    "talent.warlock.haunt_mastery": "ability.warlock.corruption,ability.class.curse_agony,ability.warlock.shadow_bolt,ability.warlock.drain_soul",
    "talent.warlock.affliction_expertise": "ability.warlock.corruption,ability.class.curse_agony,ability.warlock.shadow_bolt",
    "talent.warlock.affliction_grand_master": "ability.warlock.corruption,ability.class.curse_agony,ability.warlock.shadow_bolt,ability.talent.soul_rot",
    # Destruction
    "talent.warlock.destruction_improved_chaos_bolt": "ability.wow.chaos_bolt,ability.warlock.immolate,ability.warlock.shadow_bolt",
    "talent.warlock.chaos_cataclysm": "ability.wow.chaos_bolt,ability.warlock.immolate,ability.warlock.shadow_bolt,ability.warlock.soul_fire",
    "talent.warlock.rain_inferno": "ability.warlock.immolate,ability.warlock.shadow_bolt,ability.class.rain_of_fire,ability.wow.hellfire",
    "talent.warlock.backdraft": "ability.wow.chaos_bolt,ability.warlock.immolate,ability.warlock.shadow_bolt",
    "talent.warlock.destruction_improved_rain_of_fire": "ability.warlock.immolate,ability.warlock.shadow_bolt,ability.warlock.soul_fire",
    "talent.warlock.destruction_expertise": "ability.wow.chaos_bolt,ability.warlock.immolate,ability.warlock.shadow_bolt,ability.warlock.soul_fire",
    "talent.warlock.destruction_grand_master": "ability.wow.chaos_bolt,ability.warlock.immolate,ability.warlock.shadow_bolt,ability.warlock.soul_fire,ability.talent.shadowburn",
    # Demonology
    "talent.warlock.demonology_improved_summon_infernal": "ability.warlock.shadow_bolt,ability.wow.infernal_summon",
    "talent.warlock.summon_infernal_mastery": "ability.wow.infernal_summon,ability.warlock.shadow_bolt",
    "talent.warlock.demonology_improved_hellfire": "ability.warlock.shadow_bolt,ability.wow.hellfire",
    "talent.warlock.hellfire_adept": "ability.warlock.shadow_bolt,ability.warlock.life_tap,ability.wow.infernal_summon",
    "talent.warlock.demonology_improved_death_coil": "ability.warlock.shadow_bolt,ability.warlock.fear",
    "talent.warlock.demonology_expertise": "ability.warlock.shadow_bolt,ability.wow.infernal_summon,ability.wow.hellfire",
    "talent.warlock.demonology_grand_master": "ability.warlock.shadow_bolt,ability.wow.infernal_summon,ability.warlock.soul_fire,ability.talent.metamorphosis",
    # --- PALADIN ---
    # Retribution
    "talent.paladin.retribution_improved_divine_storm": "ability.paladin.crusader_strike,ability.wow.divine_storm",
    "talent.paladin.crusade_wings": "ability.paladin.crusader_strike,ability.wow.divine_storm",
    "talent.paladin.judgement_wrath": "ability.class.judgement,ability.paladin.exorcism,ability.wow.avenging_wings",
    "talent.paladin.art_of_war": "ability.paladin.crusader_strike,ability.paladin.exorcism,ability.wow.divine_storm",
    "talent.paladin.retribution_improved_judgement": "ability.class.judgement,ability.paladin.crusader_strike",
    "talent.paladin.retribution_expertise": "ability.paladin.crusader_strike,ability.wow.divine_storm,ability.class.judgement",
    "talent.paladin.retribution_grand_master": "ability.paladin.crusader_strike,ability.wow.divine_storm,ability.paladin.exorcism,ability.talent.wake_of_ashes",
    # Protection
    "talent.paladin.protection_improved_hammer_of_justice": "ability.class.consecration,ability.wow.hammer_of_justice",
    "talent.paladin.hammer_justice_imp": "ability.class.consecration,ability.wow.hammer_of_justice",
    "talent.paladin.ardent_defender": "ability.paladin.divine_shield,ability.wow.lay_on_hands",
    "talent.paladin.grand_crusader": "ability.class.consecration,ability.class.judgement,ability.paladin.divine_shield",
    "talent.paladin.protection_expertise": "ability.class.consecration,ability.wow.hammer_of_justice,ability.paladin.divine_shield",
    "talent.paladin.protection_grand_master": "ability.class.consecration,ability.wow.hammer_of_justice,ability.paladin.divine_shield,ability.talent.avengers_shield",
    # Holy
    "talent.paladin.holy_improved_lay_on_hands": "ability.paladin.flash_of_light,ability.wow.lay_on_hands",
    "talent.paladin.lay_on_hands_mastery": "ability.paladin.flash_of_light,ability.wow.lay_on_hands",
    "talent.paladin.holy_improved_devotion_aura": "ability.paladin.flash_of_light,ability.paladin.divine_shield",
    "talent.paladin.devotion_aura_adept": "ability.paladin.flash_of_light,ability.paladin.exorcism",
    "talent.paladin.holy_improved_judgement": "ability.paladin.exorcism,ability.class.judgement",
    "talent.paladin.holy_expertise": "ability.paladin.flash_of_light,ability.wow.lay_on_hands,ability.paladin.exorcism",
    "talent.paladin.holy_grand_master": "ability.paladin.flash_of_light,ability.wow.lay_on_hands,ability.paladin.exorcism,ability.talent.holy_shock",
    # --- DRUID ---
    # Balance
    "talent.druid.balance_improved_starfall": "ability.druid.wrath,ability.class.starfall",
    "talent.druid.astral_starfall": "ability.class.starfall,ability.druid.wrath",
    "talent.druid.lunar_beam": "ability.druid.wrath,ability.class.moonfire,ability.wow.typhoon",
    "talent.druid.balance_improved_moonfire": "ability.druid.wrath,ability.class.moonfire",
    "talent.druid.eclipse_mastery": "ability.druid.wrath,ability.class.moonfire,ability.class.starfall",
    "talent.druid.balance_expertise": "ability.druid.wrath,ability.class.moonfire,ability.class.starfall",
    "talent.druid.balance_grand_master": "ability.druid.wrath,ability.class.moonfire,ability.class.starfall,ability.talent.starsurge",
    # Restoration
    "talent.druid.restoration_improved_tranquility": "ability.druid.rejuvenation,ability.wow.tranquility",
    "talent.druid.tranquil_spirit": "ability.druid.rejuvenation,ability.wow.tranquility",
    "talent.druid.grove_guardians": "ability.druid.rejuvenation,ability.druid.barkskin,ability.wow.summon_treants",
    "talent.druid.restoration_improved_force_of_nature": "ability.druid.rejuvenation,ability.wow.summon_treants",
    "talent.druid.tree_of_life": "ability.druid.rejuvenation,ability.wow.tranquility,ability.druid.barkskin",
    "talent.druid.restoration_expertise": "ability.druid.rejuvenation,ability.wow.tranquility,ability.druid.barkskin",
    "talent.druid.restoration_grand_master": "ability.druid.rejuvenation,ability.wow.tranquility,ability.druid.barkskin,ability.talent.wild_growth",
    # Feral (COMPLETELY REWORKED from Balance spells -> Feral physical kit!)
    "talent.druid.feral_improved_entangling_roots": "ability.druid.shred",
    "talent.druid.entangling_roots_mastery": "ability.druid.shred,ability.druid.swipe",
    "talent.druid.feral_improved_moonfire": "ability.druid.swipe",
    "talent.druid.moonfire_adept": "ability.druid.shred,ability.druid.swipe",
    "talent.druid.feral_improved_typhoon": "ability.druid.swipe,ability.druid.barkskin",
    "talent.druid.feral_expertise": "ability.druid.shred,ability.druid.swipe,ability.druid.barkskin",
    "talent.druid.feral_grand_master": "ability.druid.shred,ability.druid.swipe,ability.druid.barkskin,ability.talent.feral_frenzy",
    # --- SHAMAN ---
    # Elemental
    "talent.shaman.elemental_improved_earthquake": "ability.shaman.lightning_bolt,ability.wow.earthquake",
    "talent.shaman.earthshaker": "ability.shaman.lightning_bolt,ability.wow.earthquake",
    "talent.shaman.overload_bolt": "ability.shaman.lightning_bolt,ability.class.chain_lightning,ability.class.lava_burst",
    "talent.shaman.elemental_improved_chain_lightning": "ability.class.chain_lightning,ability.shaman.flame_shock",
    "talent.shaman.elemental_mastery": "ability.shaman.lightning_bolt,ability.class.lava_burst,ability.shaman.flame_shock",
    "talent.shaman.elemental_expertise": "ability.shaman.lightning_bolt,ability.class.chain_lightning,ability.shaman.flame_shock",
    "talent.shaman.elemental_grand_master": "ability.shaman.lightning_bolt,ability.class.lava_burst,ability.shaman.flame_shock,ability.talent.stormkeeper",
    # Enhancement
    "talent.shaman.enhancement_improved_bloodlust": "ability.shaman.stormstrike",
    "talent.shaman.ancestral_bloodlust": "ability.wow.bloodlust,ability.wow.summon_wolves",
    "talent.shaman.maelstrom_weapon": "ability.shaman.stormstrike,ability.shaman.flame_shock,ability.class.frost_shock",
    "talent.shaman.enhancement_improved_feral_spirit": "ability.wow.summon_wolves,ability.shaman.flame_shock",
    "talent.shaman.stormstrike_mastery": "ability.shaman.stormstrike,ability.shaman.flame_shock,ability.class.frost_shock",
    "talent.shaman.enhancement_expertise": "ability.shaman.stormstrike,ability.shaman.flame_shock,ability.wow.summon_wolves",
    "talent.shaman.enhancement_grand_master": "ability.shaman.stormstrike,ability.shaman.flame_shock,ability.class.frost_shock,ability.talent.crash_lightning",
    # Restoration
    "talent.shaman.restoration_improved_healing_rain": "ability.shaman.chain_heal,ability.wow.healing_rain",
    "talent.shaman.healing_rain_mastery": "ability.shaman.chain_heal,ability.wow.healing_rain",
    "talent.shaman.restoration_improved_bloodlust": "ability.shaman.chain_heal,ability.wow.bloodlust",
    "talent.shaman.bloodlust_adept": "ability.shaman.chain_heal,ability.wow.healing_rain,ability.wow.bloodlust",
    "talent.shaman.restoration_improved_chain_lightning": "ability.shaman.chain_heal,ability.shaman.lightning_bolt",
    "talent.shaman.restoration_expertise": "ability.shaman.chain_heal,ability.wow.healing_rain,ability.wow.bloodlust",
    "talent.shaman.restoration_grand_master": "ability.shaman.chain_heal,ability.wow.healing_rain,ability.talent.riptide",
    # --- HUNTER ---
    # Marksmanship
    "talent.hunter.marksmanship_improved_aimed_shot": "ability.hunter.aimed_shot,ability.hunter.steady_shot",
    "talent.hunter.trueshot_aura": "ability.hunter.aimed_shot,ability.hunter.kill_shot",
    "talent.hunter.trick_shots": "ability.hunter.multi_shot,ability.hunter.arcane_shot",
    "talent.hunter.lock_and_load": "ability.hunter.aimed_shot,ability.hunter.arcane_shot,ability.hunter.kill_shot",
    "talent.hunter.marksmanship_improved_multi_shot_volley": "ability.hunter.multi_shot,ability.hunter.steady_shot",
    "talent.hunter.marksmanship_expertise": "ability.hunter.aimed_shot,ability.hunter.arcane_shot,ability.hunter.steady_shot",
    "talent.hunter.marksmanship_grand_master": "ability.hunter.aimed_shot,ability.hunter.arcane_shot,ability.hunter.kill_shot,ability.talent.rapid_volley",
    # Beast Mastery
    "talent.hunter.beast_mastery_improved_call_beast_companion": "ability.hunter.call_pet,ability.hunter.steady_shot",
    "talent.hunter.primal_wrath": "ability.hunter.bestial_wrath,ability.hunter.arcane_shot",
    "talent.hunter.killer_instinct": "ability.hunter.kill_shot,ability.hunter.bestial_wrath,ability.hunter.arcane_shot",
    "talent.hunter.beast_mastery_expertise": "ability.hunter.arcane_shot,ability.hunter.steady_shot,ability.hunter.bestial_wrath",
    "talent.hunter.beast_mastery_grand_master": "ability.hunter.arcane_shot,ability.hunter.kill_shot,ability.hunter.bestial_wrath,ability.talent.stampede",
    # Survival
    "talent.hunter.survival_improved_freezing_trap": "ability.hunter.serpent_sting,ability.hunter.freezing_trap",
    "talent.hunter.freezing_trap_mastery": "ability.hunter.serpent_sting,ability.hunter.freezing_trap",
    "talent.hunter.survival_improved_disengage": "ability.hunter.serpent_sting,ability.hunter.arcane_shot",
    "talent.hunter.disengage_adept": "ability.hunter.serpent_sting,ability.hunter.arcane_shot,ability.hunter.disengage",
    "talent.hunter.survival_improved_aimed_shot": "ability.hunter.arcane_shot,ability.hunter.kill_shot",
    "talent.hunter.survival_expertise": "ability.hunter.serpent_sting,ability.hunter.arcane_shot,ability.hunter.freezing_trap",
    "talent.hunter.survival_grand_master": "ability.hunter.serpent_sting,ability.hunter.arcane_shot,ability.hunter.kill_shot,ability.talent.explosive_shot",
}

# Rename talent display strings where the old name pointed to an off-theme spell
TALENT_STRING_UPDATES_ZH = {
    "str.tal.mage_arcane_improved_summon_water_elemental": "强化奥术飞弹",
    "str.tal.mage_summon_water_elemental_mastery": "奥术飞弹专精",
    "str.tal.mage_arcane_improved_frostbolt": "奥术变形专精",
    "str.tal.mage_frostbolt_adept": "奥术弹幕大师",
    "str.tal.mage_fire_improved_arcane_blink": "强化火球术",
    "str.tal.warrior_fury_improved_mortal_strike": "强化嗜血",
    "str.tal.warrior_mortal_strike_mastery": "嗜血旋风专精",
    "str.tal.warrior_fury_improved_bladestorm": "狂怒战吼精通",
    "str.tal.druid_feral_improved_entangling_roots": "强化撕碎",
    "str.tal.druid_entangling_roots_mastery": "撕碎横扫专精",
    "str.tal.druid_feral_improved_moonfire": "强化横扫",
    "str.tal.druid_moonfire_adept": "利爪大师",
    "str.tal.druid_feral_improved_typhoon": "强化树皮横扫",
    "str.tal.shaman_enhancement_improved_bloodlust": "强化风暴打击",
    "str.tal.paladin_holy_improved_lay_on_hands": "强化圣光闪现",
    "str.tal.paladin_lay_on_hands_mastery": "圣光闪现专精",
    "str.tal.paladin_protection_improved_hammer_of_justice": "强化奉献",
    "str.tal.hunter_survival_improved_freezing_trap": "强化毒蛇钉刺",
    "str.tal.hunter_survival_improved_disengage": "奥术毒刺专精",
    "str.tal.warlock_demonology_improved_summon_infernal": "强化暗影箭",
    "str.tal.warlock_affliction_improved_curse_of_agony": "强化腐蚀诅咒",
    "str.tal.priest_holy_improved_penance": "强化快速治疗",
    "str.tal.priest_shadow_improved_psychic_scream": "暗言术：灭专精",
    "str.tal.rogue_subtlety_improved_sinister_strike": "强化背刺",
    "str.tal.rogue_combat_improved_venom_fan_of_knives": "杀戮乱舞专精",
}

TALENT_STRING_UPDATES_EN = {
    "str.tal.mage_arcane_improved_summon_water_elemental": "Improved Arcane Missiles",
    "str.tal.mage_summon_water_elemental_mastery": "Arcane Missiles Mastery",
    "str.tal.mage_arcane_improved_frostbolt": "Arcane Polymorph Mastery",
    "str.tal.mage_frostbolt_adept": "Arcane Barrage Adept",
    "str.tal.mage_fire_improved_arcane_blink": "Improved Fireball",
    "str.tal.warrior_fury_improved_mortal_strike": "Improved Bloodthirst",
    "str.tal.warrior_mortal_strike_mastery": "Bloodthirst & Whirlwind Mastery",
    "str.tal.warrior_fury_improved_bladestorm": "Furious Battle Shout",
    "str.tal.druid_feral_improved_entangling_roots": "Improved Shred",
    "str.tal.druid_entangling_roots_mastery": "Shred & Swipe Mastery",
    "str.tal.druid_feral_improved_moonfire": "Improved Swipe",
    "str.tal.druid_moonfire_adept": "Claw Adept",
    "str.tal.druid_feral_improved_typhoon": "Improved Barkskin & Swipe",
    "str.tal.shaman_enhancement_improved_bloodlust": "Improved Stormstrike",
    "str.tal.paladin_holy_improved_lay_on_hands": "Improved Flash of Light",
    "str.tal.paladin_lay_on_hands_mastery": "Flash of Light Mastery",
    "str.tal.paladin_protection_improved_hammer_of_justice": "Improved Consecration",
    "str.tal.hunter_survival_improved_freezing_trap": "Improved Serpent Sting",
    "str.tal.hunter_survival_improved_disengage": "Venomous Shots",
    "str.tal.warlock_demonology_improved_summon_infernal": "Improved Shadow Bolt",
    "str.tal.warlock_affliction_improved_curse_of_agony": "Improved Corruption & Agony",
    "str.tal.priest_holy_improved_penance": "Improved Flash Heal",
    "str.tal.priest_shadow_improved_psychic_scream": "Shadow Word: Death Mastery",
    "str.tal.rogue_subtlety_improved_sinister_strike": "Improved Backstab",
    "str.tal.rogue_combat_improved_venom_fan_of_knives": "Killing Spree Mastery",
}


def upsert_objects(objs: list[dict], new_items: list[dict]) -> tuple[int, int]:
    idx_by_id = {o["id"]: i for i, o in enumerate(objs)}
    added, updated = 0, 0
    for item in new_items:
        oid = item["id"]
        if oid in idx_by_id:
            objs[idx_by_id[oid]] = item
            updated += 1
        else:
            idx_by_id[oid] = len(objs)
            objs.append(item)
            added += 1
    return added, updated


def main() -> None:
    data = json.loads(CLASS_PROTO.read_text(encoding="utf-8"))
    data["strings"]["en-US"].update(NEW_STRINGS_EN)
    data["strings"]["zh-CN"].update(NEW_STRINGS_ZH)
    data["strings"]["en-US"].update(TALENT_STRING_UPDATES_EN)
    data["strings"]["zh-CN"].update(TALENT_STRING_UPDATES_ZH)

    objs = data["objects"]
    b_add, b_upd = upsert_objects(objs, NEW_BUFFS)
    a_add, a_upd = upsert_objects(objs, NEW_ABILITIES)

    # Refine existing classic prototypes now brought into active hero kits
    obj_by_id = {o["id"]: o for o in objs}
    if "ability.class.mind_blast" in obj_by_id:
        obj_by_id["ability.class.mind_blast"]["fields"].update({
            "target_type": "unit_enemy",
            "spell_effect": "projectile",
            "damage": [90.0, 145.0, 210.0, 295.0],
            "mana_cost": [42.0, 50.0, 58.0, 66.0],
            "cooldown": [4.2, 3.8, 3.4, 3.0],
            "cast_time": 0.65,
            "cast_range": 11.0,
            "aoe_radius": 2.0,
        })
    if "ability.class.sinister_strike" in obj_by_id:
        obj_by_id["ability.class.sinister_strike"]["fields"].update({
            "damage": [28.0, 86.0, 185.0, 355.0],
            "weapon_dmg_pct": 0.34,
        })
    if "ability.class.eviscerate" in obj_by_id:
        obj_by_id["ability.class.eviscerate"]["fields"].update({
            "damage": [180.0, 400.0, 720.0, 1160.0],
        })
    for totem_id in (
        "ability.shaman.totem_stoneskin",
        "ability.shaman.totem_windfury",
        "ability.shaman.totem_searing",
        "ability.shaman.totem_healing_stream",
    ):
        if totem_id in obj_by_id:
            obj_by_id[totem_id]["fields"]["mana_cost"] = [20.0, 24.0, 28.0, 32.0]
    if "ability.class.holy_nova" in obj_by_id:
        obj_by_id["ability.class.holy_nova"]["fields"].update({
            "spell_effect": "holy_nova",
            "damage": [95.0, 150.0, 215.0, 295.0],
            "heal": [125.0, 195.0, 275.0, 375.0],
            "mana_cost": [52.0, 62.0, 72.0, 82.0],
            "cooldown": [6.5, 5.8, 5.2, 4.5],
            "aoe_radius": 5.0,
        })
    if "ability.class.consecration" in obj_by_id:
        obj_by_id["ability.class.consecration"]["fields"].update({
            "threat_bonus": 180.0,
            "zone_duration": 4.0,
            "zone_interval": 0.5,
        })
    if "ability.class.frost_shock" in obj_by_id:
        obj_by_id["ability.class.frost_shock"]["fields"].update({
            "target_type": "unit_enemy",
            "cast_range": 10.5,
            "aoe_radius": 2.0,
        })

    # Update all 9 hero ability lists
    for hid, alist in HERO_ABILITY_LISTS.items():
        if hid in obj_by_id:
            obj_by_id[hid]["fields"]["ability_list"] = ",".join(alist)

    # Optimize all 27 talent branches
    tal_updated = 0
    # Ensure pure-stat node talent.priest.shadow_weaving has no enhance_ability_id
    if "talent.priest.shadow_weaving" in obj_by_id:
        obj_by_id["talent.priest.shadow_weaving"]["fields"].pop("enhance_ability_id", None)
    for tid, new_enh in TALENT_ENHANCE_UPDATES.items():
        if tid in obj_by_id:
            obj_by_id[tid]["fields"]["enhance_ability_id"] = new_enh
            tal_updated += 1

    CLASS_PROTO.write_text(compact_dump(data), encoding="utf-8")

    # Refine Vanish, Pyroblast & Chaos Bolt in wow_content_pack.json
    wdata = json.loads(WOW_PACK.read_text(encoding="utf-8"))
    for o in wdata["objects"]:
        if o["id"] == "ability.wow.vanish":
            o["fields"]["spell_effect"] = "cloak_dispel"
            o["fields"]["triggers_gcd"] = False
        elif o["id"] == "ability.wow.pyroblast":
            o["fields"]["damage"] = [100.0, 155.0, 225.0, 310.0]
        elif o["id"] == "ability.wow.chaos_bolt":
            o["fields"]["damage"] = [75.0, 118.0, 170.0, 230.0]
    WOW_PACK.write_text(compact_dump(wdata), encoding="utf-8")

    print(
        f"[OK] Buffs: +{b_add} / ~{b_upd}; Abilities: +{a_add} / ~{a_upd}; "
        f"Hero kits: {len(HERO_ABILITY_LISTS)}; Talents optimized: {tal_updated}"
    )


if __name__ == "__main__":
    main()
