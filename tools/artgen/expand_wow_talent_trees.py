#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""把天赋树扩容成魔兽世界式的「3 专精树 × 7 层」结构。

改前：9 职业 × 2 专精 × 5 层(7 节点) = 126 职业天赋；3 通用分支 × 7 节点 = 21 通用天赋
改后：9 职业 × 3 专精 × 7 层(13 节点) = 351 职业天赋；3 通用分支 × 13 节点 = 39 通用天赋

每棵树的 7 层（13 节点 / 37 点上限），前置门槛照搬 WoW「每层需在该树先投 5 点」：
  T1   0 点  Lv.1   2 节点 × 3 级
  T2   5 点  Lv.4   2 节点 × 3 级
  T3  10 点  Lv.9   2 节点 × 3 级
  T4  15 点  Lv.14  2 节点 × 3 级
  T5  20 点  Lv.19  2 节点 × 3 级
  T6  25 点  Lv.24  2 节点 × 3 级
  T7  30 点  Lv.29  1 节点 × 1 级（终极天赋，解锁新技能）

T1~T6 共 36 点可投，T7 门槛 30 点，留 6 点余量（WoW 同样有 ~5 点余量）。

脚本幂等：重复运行会从下方声明式表重建天赋段、补全新终极技能与字符串，
并重写 HdArtPack.cpp 里的图标映射表。运行顺序：本脚本 → 构建。
"""
from __future__ import annotations

import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"
HDART_CPP = ROOT / "src" / "RenderCore" / "src" / "HdArtPack.cpp"

# 层级门槛：WoW 每层 5 点；等级门槛取「刚好能投够该层点数」的最低等级（Lv 时点数 = L+1）。
TIER_GATE = {1: 0, 2: 5, 3: 10, 4: 15, 5: 20, 6: 25, 7: 30}
TIER_LEVEL = {1: 1, 2: 4, 3: 9, 4: 14, 5: 19, 6: 24, 7: 29}

# 通用分支改名：把「生存/战斗/奥术」让给猎手/盗贼/法师的第三专精树，避免分支重名。
UNIV_RENAME = {"生存": "坚韧", "战斗": "战技", "奥术": "秘法"}

BRANCH_EN = {
    "冰霜": "Frost", "火焰": "Fire", "神圣": "Holy", "暗影": "Shadow", "武器": "Arms",
    "防护": "Protection", "刺杀": "Assassination", "敏锐": "Subtlety", "痛苦": "Affliction",
    "毁灭": "Destruction", "惩戒": "Retribution", "平衡": "Balance", "恢复": "Restoration",
    "元素": "Elemental", "增强": "Enhancement", "射击": "Marksmanship", "野兽控制": "Beast Mastery",
    "生存": "Survival", "战斗": "Combat", "奥术": "Arcane", "戒律": "Discipline", "狂怒": "Fury",
    "恶魔学识": "Demonology", "野性": "Feral", "坚韧": "Fortitude", "战技": "Prowess", "秘法": "Arcana",
}

# 现有 18 棵职业专精树： (职业, 分支, 三系主技能, 数值原型)
EXISTING_CLASS_TREES = [
    ("mage",    "冰霜",     ["ability.wow.blizzard", "ability.wow.frostbolt", "ability.wow.ice_block"], "caster"),
    ("mage",    "火焰",     ["ability.wow.pyroblast", "ability.base.blink", "ability.wow.blizzard"], "caster"),
    ("priest",  "神圣",     ["ability.wow.penance", "ability.wow.guardian_spirit", "ability.base.power_word_shield"], "caster"),
    ("priest",  "暗影",     ["ability.wow.shadow_word_pain", "ability.wow.psychic_scream", "ability.wow.penance"], "caster"),
    ("warrior", "武器",     ["ability.wow.bladestorm", "ability.wow.mortal_strike", "ability.wow.execute"], "physical"),
    ("warrior", "防护",     ["ability.wow.thunder_clap", "ability.wow.shield_wall", "ability.class.charge"], "tank"),
    ("rogue",   "刺杀",     ["ability.class.fan_of_knives", "ability.class.eviscerate", "ability.wow.kidney_shot"], "physical"),
    ("rogue",   "敏锐",     ["ability.class.sinister_strike", "ability.class.shadowstep", "ability.wow.cloak_of_shadows"], "physical"),
    ("warlock", "痛苦",     ["ability.class.curse_agony", "ability.wow.death_coil", "ability.wow.infernal_summon"], "caster"),
    ("warlock", "毁灭",     ["ability.wow.chaos_bolt", "ability.class.rain_of_fire", "ability.wow.hellfire"], "caster"),
    ("paladin", "惩戒",     ["ability.wow.divine_storm", "ability.class.judgement", "ability.wow.avenging_wings"], "physical"),
    ("paladin", "防护",     ["ability.wow.hammer_of_justice", "ability.wow.lay_on_hands", "ability.base.devotion_aura"], "tank"),
    ("druid",   "平衡",     ["ability.class.starfall", "ability.class.moonfire", "ability.wow.typhoon"], "caster"),
    ("druid",   "恢复",     ["ability.wow.tranquility", "ability.wow.summon_treants", "ability.base.entangling_roots"], "tank"),
    ("shaman",  "元素",     ["ability.wow.earthquake", "ability.class.chain_lightning", "ability.class.lava_burst"], "caster"),
    ("shaman",  "增强",     ["ability.wow.bloodlust", "ability.wow.summon_wolves", "ability.wow.healing_rain"], "physical"),
    ("hunter",  "射击",     ["ability.hunter.aimed_shot", "ability.hunter.multi_shot", "ability.hunter.disengage"], "physical"),
    ("hunter",  "野兽控制", ["ability.hunter.call_pet", "ability.hunter.bestial_wrath", "ability.hunter.freezing_trap"], "physical"),
]

# 新增 9 棵第三专精树（补齐每个职业的第三棵树 + 覆盖所有职业技能）
NEW_CLASS_TREES = [
    dict(cls="mage", branch="奥术", focus=["ability.base.summon_elemental", "ability.wow.frostbolt", "ability.base.blink"],
         arch="caster", capstone="ability.talent.arcane_blast"),
    dict(cls="priest", branch="戒律", focus=["ability.base.power_word_shield", "ability.base.dispel_magic", "ability.wow.guardian_spirit"],
         arch="tank", capstone="ability.talent.power_word_barrier"),
    dict(cls="warrior", branch="狂怒", focus=["ability.wow.mortal_strike", "ability.wow.execute", "ability.wow.bladestorm"],
         arch="physical", capstone="ability.talent.rampage"),
    dict(cls="rogue", branch="战斗", focus=["ability.class.sinister_strike", "ability.class.eviscerate", "ability.class.fan_of_knives"],
         arch="physical", capstone="ability.talent.blade_flurry"),
    dict(cls="warlock", branch="恶魔学识", focus=["ability.wow.infernal_summon", "ability.wow.hellfire", "ability.wow.death_coil"],
         arch="caster", capstone="ability.talent.metamorphosis"),
    dict(cls="paladin", branch="神圣", focus=["ability.wow.lay_on_hands", "ability.base.devotion_aura", "ability.class.judgement"],
         arch="tank", capstone="ability.talent.holy_shock"),
    dict(cls="druid", branch="野性", focus=["ability.base.entangling_roots", "ability.class.moonfire", "ability.wow.typhoon"],
         arch="caster", capstone="ability.talent.feral_frenzy"),
    dict(cls="shaman", branch="恢复", focus=["ability.wow.healing_rain", "ability.wow.bloodlust", "ability.class.chain_lightning"],
         arch="tank", capstone="ability.talent.riptide"),
    dict(cls="hunter", branch="生存", focus=["ability.hunter.freezing_trap", "ability.hunter.disengage", "ability.hunter.aimed_shot"],
         arch="physical", capstone="ability.talent.explosive_shot"),
]

# 3 棵通用树（沿用现有 21 个节点，改名 + 扩到 7 层）
UNIVERSAL_TREES = [
    ("坚韧", ["ability.wow.shield_wall", "ability.base.power_word_shield", "ability.base.devotion_aura"], "tank"),
    ("战技", ["ability.wow.mortal_strike", "ability.class.fan_of_knives", "ability.hunter.aimed_shot"], "physical"),
    ("秘法", ["ability.wow.frostbolt", "ability.wow.pyroblast", "ability.wow.chaos_bolt"], "caster"),
]

# 9 个新终极技能（各职业第三专精树 T7 解锁）
NEW_CAPSTONES = [
    dict(id="ability.talent.arcane_blast", zh="奥术冲击", en="Arcane Blast",
         target_type="point_aoe", spell_effect="projectile", damage_school="arcane",
         vfx_kind="kael_arcane_barrage", hotkey="C",
         damage=[200.0, 285.0, 380.0], mana_cost=[50.0, 60.0, 70.0], cooldown=[7.5, 6.8, 6.0],
         cast_range=12.0, aoe_radius=3.2),
    dict(id="ability.talent.power_word_barrier", zh="真言术：障", en="Power Word: Barrier",
         target_type="self_buff", spell_effect="shield", damage_school="arcane",
         vfx_kind="shield_barrier", hotkey="C",
         mana_cost=[55.0, 65.0, 75.0], cooldown=[12.0, 10.5, 9.0], aoe_radius=6.5,
         apply_buff="buff.base.power_shield", buff_duration=10.0, shield_amount=320.0),
    dict(id="ability.talent.rampage", zh="暴怒", en="Rampage",
         target_type="point_aoe", spell_effect="aoe_damage", damage_school="physical",
         vfx_kind="bladestorm", hotkey="C",
         damage=[215.0, 300.0, 400.0], mana_cost=[25.0, 25.0, 25.0], cooldown=[7.0, 6.2, 5.4],
         cast_range=4.0, aoe_radius=3.6),
    dict(id="ability.talent.blade_flurry", zh="剑刃乱舞", en="Blade Flurry",
         target_type="self_aoe", spell_effect="aoe_damage", damage_school="physical",
         vfx_kind="fan_of_knives", hotkey="C",
         damage=[180.0, 255.0, 340.0], mana_cost=[35.0, 35.0, 35.0], cooldown=[8.0, 7.2, 6.4],
         aoe_radius=4.0),
    dict(id="ability.talent.metamorphosis", zh="恶魔变形", en="Metamorphosis",
         target_type="self_aoe", spell_effect="aoe_damage", damage_school="shadow",
         vfx_kind="metamorphosis", hotkey="C",
         damage=[190.0, 270.0, 360.0], mana_cost=[60.0, 70.0, 80.0], cooldown=[12.0, 10.5, 9.0],
         aoe_radius=4.5),
    dict(id="ability.talent.holy_shock", zh="神圣震击", en="Holy Shock",
         target_type="point_aoe", spell_effect="projectile", damage_school="arcane",
         vfx_kind="holy_nova", hotkey="C",
         damage=[195.0, 275.0, 365.0], mana_cost=[45.0, 55.0, 65.0], cooldown=[7.5, 6.8, 6.0],
         cast_range=11.0, aoe_radius=3.0),
    dict(id="ability.talent.feral_frenzy", zh="野性狂怒", en="Feral Frenzy",
         target_type="point_aoe", spell_effect="aoe_damage", damage_school="nature",
         vfx_kind="typhoon", hotkey="C",
         damage=[200.0, 285.0, 375.0], mana_cost=[40.0, 50.0, 60.0], cooldown=[8.0, 7.2, 6.4],
         cast_range=6.5, aoe_radius=3.8),
    dict(id="ability.talent.riptide", zh="激流", en="Riptide",
         target_type="self_heal", spell_effect="zone_hot", damage_school="nature",
         vfx_kind="tranquility", hotkey="C",
         heal=[280.0, 395.0, 530.0], mana_cost=[55.0, 65.0, 75.0], cooldown=[9.0, 8.0, 7.0],
         aoe_radius=6.5),
    dict(id="ability.talent.explosive_shot", zh="爆炸射击", en="Explosive Shot",
         target_type="point_aoe", spell_effect="projectile", damage_school="fire",
         vfx_kind="fire_storm", hotkey="C",
         damage=[205.0, 290.0, 385.0], mana_cost=[35.0, 35.0, 35.0], cooldown=[8.5, 7.6, 6.8],
         cast_range=13.0, aoe_radius=3.6),
]

# 技能 -> 图标（全部取自现有 wce_hd_art.wmap 内已有文件）
ABILITY_ICON = {
    "ability.wow.blizzard": "ui/icons/wow_skills/blizzard.png",
    "ability.wow.frostbolt": "ui/icons/wow_skills/frostbolt.png",
    "ability.wow.ice_block": "ui/icons/wow_skills/ice_block.png",
    "ability.wow.pyroblast": "ui/icons/wow_skills/pyroblast.png",
    "ability.base.blink": "ui/icons/class_skills/blink.png",
    "ability.base.summon_elemental": "ui/icons/class_skills/summon_elemental.png",
    "ability.wow.penance": "ui/icons/wow_skills/penance.png",
    "ability.wow.guardian_spirit": "ui/icons/wow_skills/guardian_spirit.png",
    "ability.base.power_word_shield": "ui/icons/class_skills/power_word_shield.png",
    "ability.base.dispel_magic": "ui/icons/class_skills/dispel_magic.png",
    "ability.wow.shadow_word_pain": "ui/icons/wow_skills/shadow_word_pain.png",
    "ability.wow.psychic_scream": "ui/icons/wow_skills/psychic_scream.png",
    "ability.wow.bladestorm": "ui/icons/wow_skills/bladestorm.png",
    "ability.wow.mortal_strike": "ui/icons/wow_skills/mortal_strike.png",
    "ability.wow.execute": "ui/icons/wow_skills/execute.png",
    "ability.class.charge": "ui/icons/class_skills/charge.png",
    "ability.wow.thunder_clap": "ui/icons/wow_skills/wow_thunder_clap.png",
    "ability.wow.shield_wall": "ui/icons/wow_skills/wow_shield_wall.png",
    "ability.class.fan_of_knives": "ui/icons/class_skills/fan_of_knives.png",
    "ability.class.eviscerate": "ui/icons/class_skills/eviscerate.png",
    "ability.wow.kidney_shot": "ui/icons/wow_skills/kidney_shot.png",
    "ability.class.sinister_strike": "ui/icons/class_skills/eviscerate.png",
    "ability.class.shadowstep": "ui/icons/class_skills/shadowstep.png",
    "ability.wow.cloak_of_shadows": "ui/icons/wow_skills/cloak_of_shadows.png",
    "ability.class.curse_agony": "ui/icons/class_skills/curse_agony.png",
    "ability.wow.death_coil": "ui/icons/wow_skills/death_coil.png",
    "ability.wow.infernal_summon": "ui/icons/wow_skills/infernal_summon.png",
    "ability.wow.chaos_bolt": "ui/icons/wow_skills/wow_chaos_bolt.png",
    "ability.class.rain_of_fire": "ui/icons/class_skills/rain_of_fire.png",
    "ability.wow.hellfire": "ui/icons/wow_skills/hellfire.png",
    "ability.wow.divine_storm": "ui/icons/wow_skills/divine_storm.png",
    "ability.class.judgement": "ui/icons/class_skills/judgement.png",
    "ability.wow.avenging_wings": "ui/icons/wow_skills/avenging_wings.png",
    "ability.wow.hammer_of_justice": "ui/icons/wow_skills/hammer_of_justice.png",
    "ability.wow.lay_on_hands": "ui/icons/wow_skills/lay_on_hands.png",
    "ability.base.devotion_aura": "ui/icons/class_skills/devotion_aura.png",
    "ability.class.starfall": "ui/icons/class_skills/starfall.png",
    "ability.class.moonfire": "ui/icons/class_skills/moonfire.png",
    "ability.wow.typhoon": "ui/icons/wow_skills/typhoon.png",
    "ability.wow.tranquility": "ui/icons/wow_skills/tranquility.png",
    "ability.wow.summon_treants": "ui/icons/wow_skills/summon_treants.png",
    "ability.base.entangling_roots": "ui/icons/class_skills/entangling_roots.png",
    "ability.wow.earthquake": "ui/icons/wow_skills/earthquake.png",
    "ability.class.chain_lightning": "ui/icons/class_skills/chain_lightning.png",
    "ability.class.lava_burst": "ui/icons/class_skills/lava_burst.png",
    "ability.wow.bloodlust": "ui/icons/wow_skills/wow_bloodlust.png",
    "ability.wow.summon_wolves": "ui/icons/wow_skills/summon_wolves.png",
    "ability.wow.healing_rain": "ui/icons/wow_skills/healing_rain.png",
    "ability.hunter.aimed_shot": "ui/icons/hunter_skills/aimed_shot.png",
    "ability.hunter.multi_shot": "ui/icons/hunter_skills/multi_shot.png",
    "ability.hunter.disengage": "ui/icons/hunter_skills/disengage.png",
    "ability.hunter.call_pet": "ui/icons/hunter_skills/call_pet.png",
    "ability.hunter.bestial_wrath": "ui/icons/hunter_skills/bestial_wrath.png",
    "ability.hunter.freezing_trap": "ui/icons/hunter_skills/freezing_trap.png",
}

# 新终极技能 -> 图标
CAPSTONE_ICON = {
    "ability.talent.arcane_blast": "ui/icons/wow_skills/kael_arcane_barrage.png",
    "ability.talent.power_word_barrier": "ui/icons/class_skills/power_word_shield.png",
    "ability.talent.rampage": "ui/icons/wow_skills/bladestorm.png",
    "ability.talent.blade_flurry": "ui/icons/class_skills/fan_of_knives.png",
    "ability.talent.metamorphosis": "ui/icons/wow_skills/metamorphosis.png",
    "ability.talent.holy_shock": "ui/icons/class_skills/holy_nova.png",
    "ability.talent.feral_frenzy": "ui/icons/wow_skills/typhoon.png",
    "ability.talent.riptide": "ui/icons/wow_skills/tranquility.png",
    "ability.talent.explosive_shot": "ui/icons/class_skills/fire_storm.png",
}

# 现有 18 个分支根图标（新节点复用）
BRANCH_ROOT_ICON = {
    ("mage", "冰霜"): "ui/icons/talents/t_mage_frost.png",
    ("mage", "火焰"): "ui/icons/talents/t_mage_fire.png",
    ("priest", "神圣"): "ui/icons/talents/t_priest_holy.png",
    ("priest", "暗影"): "ui/icons/talents/t_priest_shadow.png",
    ("warrior", "武器"): "ui/icons/talents/t_warrior_arms.png",
    ("warrior", "防护"): "ui/icons/talents/t_warrior_prot.png",
    ("rogue", "刺杀"): "ui/icons/talents/t_rogue_poison.png",
    ("rogue", "敏锐"): "ui/icons/talents/t_rogue_shadow.png",
    ("warlock", "痛苦"): "ui/icons/talents/t_warlock_affl.png",
    ("warlock", "毁灭"): "ui/icons/talents/t_warlock_destro.png",
    ("paladin", "惩戒"): "ui/icons/talents/t_paladin_ret.png",
    ("paladin", "防护"): "ui/icons/talents/t_paladin_prot.png",
    ("druid", "平衡"): "ui/icons/talents/t_druid_bal.png",
    ("druid", "恢复"): "ui/icons/talents/t_druid_rest.png",
    ("shaman", "元素"): "ui/icons/talents/t_shaman_elem.png",
    ("shaman", "增强"): "ui/icons/talents/t_shaman_enh.png",
    ("hunter", "射击"): "ui/icons/talents/t_hunter_mm.png",
    ("hunter", "野兽控制"): "ui/icons/talents/t_hunter_bm.png",
}

# 属性节点数值（每级），按原型与层级给出，与现有 T1/T2 数值对齐
STAT_VALUES = {
    "caster": {
        1: {"int_per_rank": 2.5, "spell_damage_per_rank": 28.0, "spell_hit_per_rank": 0.02},
        2: {"int_per_rank": 4.0, "spell_damage_per_rank": 40.0, "spell_hit_per_rank": 0.02},
        5: {"int_per_rank": 5.0, "spell_damage_per_rank": 90.0, "spell_hit_per_rank": 0.025},
        6: {"int_per_rank": 5.5, "spell_damage_per_rank": 110.0, "spell_hit_per_rank": 0.03},
    },
    "physical": {
        1: {"str_per_rank": 2.5, "agi_per_rank": 1.5, "attack_power_per_rank": 24.0, "hit_per_rank": 0.025},
        2: {"str_per_rank": 3.0, "agi_per_rank": 2.0, "attack_power_per_rank": 32.0, "hit_per_rank": 0.025},
        5: {"str_per_rank": 4.0, "agi_per_rank": 3.0, "attack_power_per_rank": 70.0, "hit_per_rank": 0.03},
        6: {"str_per_rank": 4.5, "agi_per_rank": 3.5, "attack_power_per_rank": 84.0, "hit_per_rank": 0.03},
    },
    "tank": {
        1: {"sta_per_rank": 2.5, "hp_per_rank": 33.0, "attack_power_per_rank": 18.0,
            "spell_damage_per_rank": 21.0, "hit_per_rank": 0.015, "spell_hit_per_rank": 0.015},
        2: {"sta_per_rank": 3.0, "hp_per_rank": 24.0, "armor_per_rank": 1.5,
            "attack_power_per_rank": 24.0, "spell_damage_per_rank": 30.0,
            "hit_per_rank": 0.015, "spell_hit_per_rank": 0.015},
        5: {"sta_per_rank": 4.0, "hp_per_rank": 42.0, "armor_per_rank": 2.2,
            "attack_power_per_rank": 52.5, "spell_damage_per_rank": 67.5,
            "hit_per_rank": 0.02, "spell_hit_per_rank": 0.015},
        6: {"sta_per_rank": 4.5, "hp_per_rank": 48.0, "armor_per_rank": 2.4,
            "attack_power_per_rank": 63.0, "spell_damage_per_rank": 82.5,
            "hit_per_rank": 0.02, "spell_hit_per_rank": 0.015},
    },
}

# 技能强化节点数值（每级）
ENH_VALUES = {
    "t1b": {"ability_dmg_pct_per_rank": 0.06, "ability_mana_pct_per_rank": 0.05},
    "t3a": {"ability_dmg_pct_per_rank": 0.08, "ability_crit_per_rank": 0.02},
    "t3b": {"ability_dmg_pct_per_rank": 0.07, "ability_cd_pct_per_rank": 0.04},
    "t4a": {"ability_dmg_pct_per_rank": 0.09, "ability_mana_pct_per_rank": 0.05},
    "t4b": {"ability_dmg_pct_per_rank": 0.07, "ability_cd_pct_per_rank": 0.04},
    "t5a": {"ability_dmg_pct_per_rank": 0.06, "ability_mana_pct_per_rank": 0.05},
    "t6a": {"ability_dmg_pct_per_rank": 0.08, "ability_cd_pct_per_rank": 0.04, "ability_crit_per_rank": 0.02},
}


# --------------------------------------------------------------------------- #
# 工具函数
# --------------------------------------------------------------------------- #
def slugify(text: str) -> str:
    s = text.lower().replace(" ", "_").replace("-", "_").replace("'", "")
    return re.sub(r"[^a-z0-9_]", "", s)


def strip_paren(name: str) -> str:
    """去掉技能名里的括注与斜杠别名：'暴风雪（大范围冰风暴）' -> '暴风雪'。"""
    s = re.sub(r"[（(].*?[）)]", "", name).strip()
    if "/" in s:
        s = s.split("/")[0].strip()
    return s


def compact_dump(data) -> str:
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
        lines.append(f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, '
                     f'"base_id": {json.dumps(o.get("base_id", ""))}, "readonly": {ro},')
        f_items = ", ".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in o["fields"].items())
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.extend(["  ]", "}"])
    return "\n".join(lines) + "\n"


def load_ability_names():
    names = {}
    for fn in ("class_prototypes.json", "builtin_prototypes.json", "wow_content_pack.json"):
        d = json.loads((SCHEMAS / fn).read_text(encoding="utf-8"))
        st = d.get("strings", {})
        for o in d["objects"]:
            if o.get("kind") != "ability":
                continue
            nk = o["fields"].get("name_key", "")
            names[o["id"]] = {
                "zh": st.get("zh-CN", {}).get(nk, o["id"]),
                "en": st.get("en-US", {}).get(nk, o["id"]),
            }
    return names


def make_talent(tid, name_key, branch, cls, tier, max_rank, prereq="", extra=None):
    fields = {
        "name_key": name_key,
        "branch": branch,
        "tier": tier,
        "max_rank": max_rank,
        "req_hero_level": TIER_LEVEL[tier],
        "req_branch_points": TIER_GATE[tier],
    }
    if cls:
        fields["class_restriction"] = cls
    if prereq:
        fields["prereq_talent"] = prereq
    if extra:
        fields.update(extra)
    return {"id": tid, "kind": "talent", "base_id": "", "readonly": True, "fields": fields}


def set_gate(obj, tier, prereq=None):
    f = obj["fields"]
    f["tier"] = tier
    f["req_hero_level"] = TIER_LEVEL[tier]
    f["req_branch_points"] = TIER_GATE[tier]
    if prereq is not None:
        f["prereq_talent"] = prereq


# --------------------------------------------------------------------------- #
# 树扩容
# --------------------------------------------------------------------------- #
class Builder:
    def __init__(self, names, old_icons):
        self.names = names
        self.old_icons = old_icons
        self.talents = []          # 新的 talent 对象列表
        self.strings = {"zh-CN": {}, "en-US": {}}        # 新增字符串（class_prototypes）
        self.univ_strings = {"zh-CN": {}, "en-US": {}}   # 新增字符串（builtin_prototypes）
        self.universal_mode = False
        self.icon_of = {}          # talentId -> icon path

    def ab_zh(self, aid):
        return strip_paren(self.names[aid]["zh"])

    def ab_en(self, aid):
        return strip_paren(self.names[aid]["en"])

    def add(self, obj, icon):
        self.talents.append(obj)
        self.icon_of[obj["id"]] = icon
        return obj

    def reg_string(self, key, zh, en):
        target = self.univ_strings if self.universal_mode else self.strings
        target["zh-CN"][key] = zh
        target["en-US"][key] = en

    # --- 现有树：root -> t2a/t2b -> t3a/t3b -> t4 -> capstone ---
    def extend_tree(self, objs, cls, branch, focus, arch):
        by_tier = {}
        for o in objs:
            by_tier.setdefault(int(o["fields"]["tier"]), []).append(o)
        root = by_tier[1][0]
        t2 = sorted(by_tier[2], key=lambda o: o["id"])
        t3 = sorted(by_tier[3], key=lambda o: o["id"])
        t4 = by_tier[4][0]
        cap = by_tier[5][0]

        t3a = next(o for o in t3 if o["id"] == t4["fields"].get("prereq_talent", ""))
        t3b = next(o for o in t3 if o is not t3a)
        t2a = next(o for o in t2 if o["id"] == t3a["fields"].get("prereq_talent", ""))
        t2b = next(o for o in t2 if o is not t2a)

        set_gate(root, 1)
        set_gate(t2a, 2, root["id"])
        set_gate(t2b, 2, root["id"])
        set_gate(t3a, 3, t2a["id"])
        set_gate(t3b, 3, t2b["id"])
        set_gate(t4, 4, t3a["id"])
        set_gate(cap, 7, "")

        for o in (root, t2a, t2b, t3a, t3b, t4, cap):
            self.add(o, self.old_icons.get(o["id"], ""))

        base = f"talent.{cls}." if cls else "talent.base."
        prefix = "tal" if cls else "talent"
        br_en = BRANCH_EN[branch]
        br_slug = slugify(br_en)
        p1, p2, p3 = focus
        branch_icon = BRANCH_ROOT_ICON.get((cls, branch)) or self._ab_icon(p1)

        # T1b：强化 P1
        t1b = self._new_enh(base, branch, cls, 1, 3, "", [p1], "t1b",
                            f"强化{self.ab_zh(p1)}", f"Improved {self.ab_en(p1)}",
                            f"{br_slug}_improved_{slugify(self.ab_en(p1))}", prefix)
        # T4b：强化 P2
        t4b = self._new_enh(base, branch, cls, 4, 3, t3b["id"], [p2], "t4b",
                            f"强化{self.ab_zh(p2)}", f"Improved {self.ab_en(p2)}",
                            f"{br_slug}_improved_{slugify(self.ab_en(p2))}", prefix)
        # T5a：强化 P1+P2
        t5a = self._new_enh(base, branch, cls, 5, 3, t4["id"], [p1, p2], "t5a",
                            f"{branch}精通", f"{br_en} Expertise",
                            f"{br_slug}_expertise", prefix)
        # T5b：属性
        t5b = self._new_stat(base, branch, cls, 5, 3, t4b["id"], arch,
                             f"{branch}体魄", f"{br_en} Vigor",
                             f"{br_slug}_vigor", prefix, branch_icon)
        # T6a：强化 P1+P2+P3
        t6a = self._new_enh(base, branch, cls, 6, 3, t5a["id"], [p1, p2, p3], "t6a",
                            f"{branch}宗师", f"{br_en} Grand Master",
                            f"{br_slug}_grand_master", prefix)
        # T6b：属性
        t6b = self._new_stat(base, branch, cls, 6, 3, t5b["id"], arch,
                             f"{branch}意志", f"{br_en} Will",
                             f"{br_slug}_will", prefix, branch_icon)

        cap["fields"]["prereq_talent"] = t6a["id"]
        return [root, t1b, t2a, t2b, t3a, t3b, t4, t4b, t5a, t5b, t6a, t6b, cap]

    # --- 新树：13 个节点全新建 ---
    def build_new_tree(self, spec):
        cls = spec["cls"]
        branch = spec["branch"]
        focus = spec["focus"]
        arch = spec["arch"]
        br_en = BRANCH_EN[branch]
        br_slug = slugify(br_en)
        p1, p2, p3 = focus
        base = f"talent.{cls}."
        cap_ab = next(c for c in NEW_CAPSTONES if c["id"] == spec["capstone"])
        icon1, icon2 = self._ab_icon(p1), self._ab_icon(p2)

        root = self._new_stat(base, branch, cls, 1, 3, "", arch,
                              f"{branch}专精", f"{br_en} Specialization",
                              f"{br_slug}_spec", "tal", icon1)
        t1b = self._new_enh(base, branch, cls, 1, 3, "", [p1], "t1b",
                            f"强化{self.ab_zh(p1)}", f"Improved {self.ab_en(p1)}",
                            f"{br_slug}_improved_{slugify(self.ab_en(p1))}", "tal")
        t2a = self._new_stat(base, branch, cls, 2, 3, root["id"], arch,
                             f"{branch}专注", f"{br_en} Focus",
                             f"{br_slug}_focus", "tal", icon1)
        t2b = self._new_stat(base, branch, cls, 2, 3, t1b["id"], arch,
                             f"{branch}韧性", f"{br_en} Resolve",
                             f"{br_slug}_resolve", "tal", icon1)
        t3a = self._new_enh(base, branch, cls, 3, 3, t2a["id"], [p1], "t3a",
                            f"{self.ab_zh(p1)}专精", f"{self.ab_en(p1)} Mastery",
                            f"{slugify(self.ab_en(p1))}_mastery", "tal")
        t3b = self._new_enh(base, branch, cls, 3, 3, t2b["id"], [p2], "t3b",
                            f"强化{self.ab_zh(p2)}", f"Improved {self.ab_en(p2)}",
                            f"{br_slug}_improved_{slugify(self.ab_en(p2))}", "tal")
        t4a = self._new_enh(base, branch, cls, 4, 3, t3a["id"], [p1, p2], "t4a",
                            f"{self.ab_zh(p2)}大师", f"{self.ab_en(p2)} Adept",
                            f"{slugify(self.ab_en(p2))}_adept", "tal")
        t4b = self._new_enh(base, branch, cls, 4, 3, t3b["id"], [p2, p3], "t4b",
                            f"强化{self.ab_zh(p3)}", f"Improved {self.ab_en(p3)}",
                            f"{br_slug}_improved_{slugify(self.ab_en(p3))}", "tal")
        t5a = self._new_enh(base, branch, cls, 5, 3, t4a["id"], [p1, p2, p3], "t5a",
                            f"{branch}精通", f"{br_en} Expertise",
                            f"{br_slug}_expertise", "tal")
        t5b = self._new_stat(base, branch, cls, 5, 3, t4b["id"], arch,
                             f"{branch}体魄", f"{br_en} Vigor",
                             f"{br_slug}_vigor", "tal", icon2)
        t6a = self._new_enh(base, branch, cls, 6, 3, t5a["id"], [p1, p2, p3], "t6a",
                            f"{branch}宗师", f"{br_en} Grand Master",
                            f"{br_slug}_grand_master", "tal")
        t6b = self._new_stat(base, branch, cls, 6, 3, t5b["id"], arch,
                             f"{branch}意志", f"{br_en} Will",
                             f"{br_slug}_will", "tal", icon2)

        cap_id = f"talent.{cls}.{br_slug}_key"
        cap_key = f"str.tal.{cls}_{br_slug}_key"
        self.reg_string(cap_key, cap_ab["zh"], cap_ab["en"])
        cap = make_talent(cap_id, cap_key, branch, cls, 7, 1, t6a["id"],
                          {"unlock_ability_id": cap_ab["id"]})
        self.add(cap, icon1)
        return [root, t1b, t2a, t2b, t3a, t3b, t4a, t4b, t5a, t5b, t6a, t6b, cap]

    # --- 节点工厂 ---
    def _new_enh(self, base, branch, cls, tier, rank, prereq, abilities, slot, zh, en, id_slug, prefix):
        key = f"str.{prefix}.{cls + '_' if cls else ''}{id_slug}"
        self.reg_string(key, zh, en)
        extra = dict(ENH_VALUES[slot])
        extra["enhance_ability_id"] = ",".join(abilities)
        obj = make_talent(base + id_slug, key, branch, cls, tier, rank, prereq, extra)
        self.add(obj, self._ab_icon(abilities[0]))
        return obj

    def _new_stat(self, base, branch, cls, tier, rank, prereq, arch, zh, en, id_slug, prefix, icon):
        key = f"str.{prefix}.{cls + '_' if cls else ''}{id_slug}"
        self.reg_string(key, zh, en)
        obj = make_talent(base + id_slug, key, branch, cls, tier, rank, prereq, dict(STAT_VALUES[arch][tier]))
        self.add(obj, icon)
        return obj

    def _ab_icon(self, aid):
        return ABILITY_ICON[aid]


# --------------------------------------------------------------------------- #
# HdArtPack.cpp 图标表重写
# --------------------------------------------------------------------------- #
def parse_old_talent_icons():
    src = HDART_CPP.read_text(encoding="utf-8")
    start = src.index("kTalentIcons = {")
    end = src.index("    };", start)
    return dict(re.findall(r'\{"([^"]+)",\s*"([^"]+)"\}', src[start:end]))


def fmt_block(entries, indent="        "):
    """entries: list of (comment | None, [(id, path), ...])"""
    flat = [k for _, pairs in entries for k, _ in pairs]
    colw = max(len(f'{indent}{{"{k}",') for k in flat) + 2 if flat else 40
    out = []
    for comment, pairs in entries:
        if comment:
            out.append(f"{indent}// {comment}")
        for k, v in pairs:
            head = f'{indent}{{"{k}",'
            out.append(f'{head.ljust(colw)}"{v}"}},')
    return "\n".join(out)


def patch_icon_maps(talent_icons, capstone_icons):
    src = HDART_CPP.read_text(encoding="utf-8")

    # --- kTalentIcons ---
    start = src.index("static const std::unordered_map<std::string_view, std::string_view> kTalentIcons = {")
    end = src.index("    };", start) + len("    };")
    groups = []
    for cls, branch in ALL_CLASS_TREES:
        pairs = [(t, p) for t, p in talent_icons.items()
                 if t.startswith(f"talent.{cls}.") and talent_branch_of.get(t) == branch]
        if pairs:
            groups.append((f"{cls} · {branch}", pairs))
    univ = [(t, p) for t, p in talent_icons.items() if t.startswith("talent.base.")]
    if univ:
        groups.append(("Universal Talents", univ))
    body = fmt_block(groups)
    src = src[:start] + (
        "static const std::unordered_map<std::string_view, std::string_view> kTalentIcons = {\n"
        + body + "\n    };"
    ) + src[end:]

    # --- kTalentAbilityIcons ---
    start = src.index("static const std::unordered_map<std::string_view, std::string_view> kTalentAbilityIcons = {")
    end = src.index("    };", start) + len("    };")
    old = dict(re.findall(r'\{"([^"]+)",\s*"([^"]+)"\}', src[start:end]))
    old.update(capstone_icons)
    pairs = sorted(old.items())
    body = fmt_block([("Talent-Unlocked Signature Abilities", pairs)])
    src = src[:start] + (
        "static const std::unordered_map<std::string_view, std::string_view> kTalentAbilityIcons = {\n"
        + body + "\n    };"
    ) + src[end:]

    HDART_CPP.write_text(src, encoding="utf-8")


# 在 patch 阶段由 Builder 填充：talentId -> branch
talent_branch_of = {}

CLASS_ORDER = ["mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"]
ALL_CLASS_TREES = sorted(
    [(cls, branch) for cls, branch, _f, _a in EXISTING_CLASS_TREES]
    + [(spec["cls"], spec["branch"]) for spec in NEW_CLASS_TREES],
    key=lambda cb: CLASS_ORDER.index(cb[0]),
)


def sync_icon_map(class_data, builtin_data):
    """从当前天赋数据同步 HdArtPack.cpp 的图标映射（幂等）。

    已存在映射的天赋保持原样；新天赋按「首个强化技能图标 → 分支根图标」推导。
    """
    icons = parse_old_talent_icons()
    talents = [o for o in class_data["objects"] if o.get("kind") == "talent"] + \
              [o for o in builtin_data["objects"] if o.get("kind") == "talent"]
    tree_icon = {}
    for t in talents:
        f = t["fields"]
        key = (f.get("class_restriction", ""), f.get("branch", ""))
        enh = [a.strip() for a in (f.get("enhance_ability_id") or "").split(",") if a.strip()]
        if enh and enh[0] in ABILITY_ICON and key not in tree_icon:
            tree_icon[key] = ABILITY_ICON[enh[0]]
    for t in talents:
        f = t["fields"]
        talent_branch_of[t["id"]] = f.get("branch", "")
        if t["id"] in icons:
            continue
        key = (f.get("class_restriction", ""), f.get("branch", ""))
        enh = [a.strip() for a in (f.get("enhance_ability_id") or "").split(",") if a.strip()]
        if enh and enh[0] in ABILITY_ICON:
            icons[t["id"]] = ABILITY_ICON[enh[0]]
        else:
            icon = BRANCH_ROOT_ICON.get(key) or tree_icon.get(key, "")
            if icon:
                icons[t["id"]] = icon
    patch_icon_maps(icons, CAPSTONE_ICON)
    return icons


def expand_data(class_data, builtin_data):
    """把 5 层天赋数据扩容成 7 层，并写回 schema 文件。"""
    names = load_ability_names()
    b = Builder(names, parse_old_talent_icons())

    # 1) 现有职业天赋按 (职业, 分支) 分组
    existing = {}
    for o in class_data["objects"]:
        if o.get("kind") == "talent":
            f = o["fields"]
            existing.setdefault((f.get("class_restriction", ""), f.get("branch", "")), []).append(o)

    new_class_talents = []
    for cls, branch, focus, arch in EXISTING_CLASS_TREES:
        new_class_talents.extend(b.extend_tree(existing[(cls, branch)], cls, branch, focus, arch))
    for spec in NEW_CLASS_TREES:
        new_class_talents.extend(b.build_new_tree(spec))

    # 2) 通用天赋：改名 + 扩层
    univ_objs = {}
    for o in builtin_data["objects"]:
        if o.get("kind") == "talent":
            univ_objs.setdefault(o["fields"].get("branch", ""), []).append(o)
    new_univ_talents = []
    b.universal_mode = True
    for branch, focus, arch in UNIVERSAL_TREES:
        old_branch = next(k for k, v in UNIV_RENAME.items() if v == branch)
        objs = univ_objs[old_branch]
        for o in objs:
            o["fields"]["branch"] = branch
        new_univ_talents.extend(b.extend_tree(objs, "", branch, focus, arch))
    b.universal_mode = False

    # 3) 覆盖审计：每个职业 6 个技能都必须被至少一个天赋强化
    hero_protos = {o["id"]: o["fields"] for o in class_data["objects"] if o.get("kind") == "unit"}
    covered = {}
    for t in new_class_talents:
        f = t["fields"]
        cls = f.get("class_restriction", "")
        for aid in (f.get("enhance_ability_id") or "").split(","):
            aid = aid.strip()
            if aid:
                covered.setdefault(cls, set()).add(aid)
    missing = {}
    for uid, uf in hero_protos.items():
        if not uid.startswith("unit.hero."):
            continue
        cls = uf.get("hero_class", "") or uid.split(".")[-1]
        abil = [a.strip() for a in (uf.get("ability_list") or "").split(",") if a.strip()]
        gap = [a for a in abil if a not in covered.get(cls, set())]
        if gap:
            missing[cls] = gap
    if missing:
        raise SystemExit(f"[FAIL] 技能强化仍有缺口: {missing}")
    print("[OK] 技能强化覆盖审计通过（9 职业全部技能均可被天赋强化）")

    # 4) 写回 class_prototypes.json（天赋段替换 + 追加新天赋与新终极技能）
    objs = [o for o in class_data["objects"] if o.get("kind") != "talent"]
    objs.extend(new_class_talents)
    for cap in NEW_CAPSTONES:
        aid = cap["id"]
        key = f"str.ab.tal_{aid.split('.')[-1]}"
        fields = {"name_key": key, "target_type": cap["target_type"], "spell_effect": cap["spell_effect"],
                  "damage_school": cap["damage_school"], "vfx_kind": cap["vfx_kind"],
                  "hotkey": cap["hotkey"], "max_level": 3}
        for k in ("damage", "heal", "mana_cost", "cooldown", "cast_range", "aoe_radius",
                  "apply_buff", "buff_duration", "shield_amount"):
            if k in cap:
                fields[k] = cap[k]
        objs.append({"id": aid, "kind": "ability", "base_id": "", "readonly": True, "fields": fields})
        b.reg_string(key, cap["zh"], cap["en"])
    class_data["objects"] = objs
    for locale in ("zh-CN", "en-US"):
        class_data["strings"][locale].update(b.strings[locale])
    (SCHEMAS / "class_prototypes.json").write_text(compact_dump(class_data), encoding="utf-8")

    # 5) 写回 builtin_prototypes.json（通用天赋段）
    b_objs = [o for o in builtin_data["objects"] if o.get("kind") != "talent"]
    b_objs.extend(new_univ_talents)
    builtin_data["objects"] = b_objs
    for locale in ("zh-CN", "en-US"):
        builtin_data["strings"][locale].update(b.univ_strings[locale])
    (SCHEMAS / "builtin_prototypes.json").write_text(compact_dump(builtin_data), encoding="utf-8")

    print(f"[OK] 职业天赋 {len(new_class_talents)} 个（9 职业 × 3 专精 × 13 节点）")
    print(f"[OK] 通用天赋 {len(new_univ_talents)} 个（3 分支 × 13 节点）")
    print(f"[OK] 天赋技能 {18 + 3 + len(NEW_CAPSTONES)} 个（含 {len(NEW_CAPSTONES)} 个新终极技能）")


def main():
    class_data = json.loads((SCHEMAS / "class_prototypes.json").read_text(encoding="utf-8"))
    builtin_data = json.loads((SCHEMAS / "builtin_prototypes.json").read_text(encoding="utf-8"))

    expanded = any(o["fields"].get("tier", 1) > 5
                   for o in class_data["objects"] if o.get("kind") == "talent")
    if expanded:
        print("[SKIP] 天赋数据已是 7 层结构，跳过重建，仅同步图标映射")
    else:
        expand_data(class_data, builtin_data)
        class_data = json.loads((SCHEMAS / "class_prototypes.json").read_text(encoding="utf-8"))
        builtin_data = json.loads((SCHEMAS / "builtin_prototypes.json").read_text(encoding="utf-8"))

    icons = sync_icon_map(class_data, builtin_data)
    print(f"[OK] HdArtPack.cpp 图标映射已同步（{len(icons)} 条天赋 + {len(CAPSTONE_ICON)} 条新技能）")


if __name__ == "__main__":
    main()
