"""Generate non-set ("standalone") equipment pieces across all item-level tiers and all classes.

Design:
  - 7 item-level bands: ilvl 12 / 26 / 42 / 58 / 72 / 86 / 98 (uncommon -> mythic).
  - 7 armor archetypes covering all 9 hero classes (armor proficiency rules apply in engine):
      cloth_caster (mage/priest/warlock), leather_agi (rogue, feral druid), leather_int (druid),
      mail_agi (hunter), mail_int (shaman), plate_str (warrior), plate_holy (paladin).
  - Armor slots (head/chest/shoulder/legs/hands/feet), weapons (1H melee, 2H melee, 1H caster,
    2H caster staff, bow/gun), off-hands (shield & spell focus), jewelry & trinkets (2 necklaces,
    2 rings, 2 trinkets per band).
  - Every item has empty set_id and attributes strictly scaled by ilvl, slot weight and band budget.
  - Generates dedicated procedural icons, packs them into wce_hd_art.wmap, updates icon registries,
    stocks shops and appends tier-matched items to loot tables.

Deterministic (no hash(), fixed palettes & seeds). Safe to re-run (idempotent).
Usage: python tools/artgen/generate_nonset_items.py [--skip-art]
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from class_icon_motifs import (
    RARITY_COLORS,
    S,
    draw_bevel_frame,
    glow_circle,
    radial_bg,
    regular_poly,
    rgba_layer,
)
from generate_equipment_and_icons import draw_amulet, draw_bow, draw_gauntlets, draw_great_axe, draw_ring
from weapon_balance import weapon_stats
from wmap_packer import WmapBuilder, read_wmap, sha256_hex

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
SCHEMA_DIR = ROOT / "schemas"

RARITY_HEX = {
    "common": "#d6c8a0", "uncommon": "#40dc60", "rare": "#3088ff",
    "epic": "#b252ff", "legendary": "#ff941c", "mythic": "#eb405c",
}

BANDS = [
    # key, ilvl, rarity, title_zh, title_en, rarity_mult
    {"key": "t1", "ilvl": 12, "rarity": "uncommon",  "zh": "新兵",   "en": "Recruit's",   "rm": 1.00},
    {"key": "t2", "ilvl": 26, "rarity": "rare",      "zh": "百夫长", "en": "Centurion's", "rm": 1.12},
    {"key": "t3", "ilvl": 42, "rarity": "rare",      "zh": "督军",   "en": "Warlord's",   "rm": 1.12},
    {"key": "t4", "ilvl": 58, "rarity": "epic",      "zh": "征服者", "en": "Conqueror's", "rm": 1.25},
    {"key": "t5", "ilvl": 72, "rarity": "epic",      "zh": "无畏",   "en": "Relentless",  "rm": 1.25},
    {"key": "t6", "ilvl": 86, "rarity": "legendary", "zh": "泰坦",   "en": "Titanforged", "rm": 1.35},
    {"key": "t7", "ilvl": 98, "rarity": "mythic",    "zh": "灭世",   "en": "Apocalyptic", "rm": 1.45},
]

# Palette: (primary, trim, accent, material_zh)
ARCHETYPES = {
    "cloth_caster": {
        "armor_class": "cloth", "prim": "int", "off_prim": "spi", "caster": True,
        "palette": ((58, 86, 176), (232, 198, 96), (120, 215, 255), "绸缎"),
        "names_zh": {"head": "秘纹法冠", "chest": "奥术长袍", "shoulder": "咒术肩垫", "legs": "织法长裤", "hands": "施法手套", "feet": "轻羽布靴"},
        "names_en": {"head": "Arcane Crown", "chest": "Spellweave Robe", "shoulder": "Runed Mantle", "legs": "Spellweave Leggings", "hands": "Spellweave Gloves", "feet": "Featherstep Boots"},
    },
    "leather_agi": {
        "armor_class": "leather", "prim": "agi", "off_prim": "str", "caster": False,
        "palette": ((108, 64, 38), (218, 176, 96), (255, 118, 86), "硬皮"),
        "names_zh": {"head": "影行者头巾", "chest": "猎豹皮甲", "shoulder": "锋刃护肩", "legs": "追猎皮裤", "hands": "剔骨拳套", "feet": "疾风皮靴"},
        "names_en": {"head": "Shadowstalker Cowl", "chest": "Pantherhide Jerkin", "shoulder": "Razor Pauldrons", "legs": "Stalker Leggings", "hands": "Rendclaw Gloves", "feet": "Galehide Boots"},
    },
    "leather_int": {
        "armor_class": "leather", "prim": "int", "off_prim": "agi", "caster": True, "hybrid": True,
        "palette": ((74, 114, 52), (218, 190, 112), (168, 246, 128), "古树皮"),
        "names_zh": {"head": "林地兜帽", "chest": "翡翠皮袍", "shoulder": "蔓生披肩", "legs": "月影皮裤", "hands": "灵木手套", "feet": "苔痕便鞋"},
        "names_en": {"head": "Wildwood Hood", "chest": "Jadewood Vestment", "shoulder": "Bramble Mantle", "legs": "Moonshade Leggings", "hands": "Sylvantouch Gloves", "feet": "Mosswalk Treads"},
    },
    "mail_agi": {
        "armor_class": "mail", "prim": "agi", "off_prim": "str", "caster": False,
        "palette": ((86, 112, 128), (226, 188, 92), (120, 224, 255), "链环"),
        "names_zh": {"head": "游侠链盔", "chest": "风行者锁甲", "shoulder": "鹰翼肩甲", "legs": "逐风腿甲", "hands": "神射护手", "feet": "追猎战靴"},
        "names_en": {"head": "Ranger Coif", "chest": "Windrunner Hauberk", "shoulder": "Falcon Spaulders", "legs": "Windrunner Greaves", "hands": "Deadeye Gloves", "feet": "Stalker Striders"},
    },
    "mail_int": {
        "armor_class": "mail", "prim": "int", "off_prim": "str", "caster": True,
        "palette": ((48, 96, 148), (236, 192, 84), (110, 236, 255), "元素锁片"),
        "names_zh": {"head": "风暴先知面盔", "chest": "雷霆胸铠", "shoulder": "唤雷肩铠", "legs": "潮汐腿铠", "hands": "震击护手", "feet": "涌浪战靴"},
        "names_en": {"head": "Stormseer Visor", "chest": "Thunderheart Cuirass", "shoulder": "Stormcaller Mantle", "legs": "Tidebinder Kilt", "hands": "Shockwave Grips", "feet": "Wavecrest Sabatons"},
    },
    "plate_str": {
        "armor_class": "plate", "prim": "str", "off_prim": "sta", "caster": False,
        "palette": ((152, 162, 178), (238, 198, 82), (220, 68, 52), "精钢"),
        "names_zh": {"head": "铁血重盔", "chest": "无畏胸甲", "shoulder": "巨兽肩铠", "legs": "碎甲腿铠", "hands": "重拳手甲", "feet": "磐石胫甲"},
        "names_en": {"head": "Ironblood Helm", "chest": "Dreadnaught Plate", "shoulder": "Behemoth Pauldrons", "legs": "Armorbreaker Greaves", "hands": "Titanfist Gauntlets", "feet": "Bastion Sabatons"},
    },
    "plate_holy": {
        "armor_class": "plate", "prim": "str", "off_prim": "int", "caster": False, "paladin": True,
        "palette": ((212, 198, 158), (250, 212, 96), (120, 206, 255), "圣光银"),
        "names_zh": {"head": "圣光冠冕", "chest": "白银圣契胸甲", "shoulder": "审判肩铠", "legs": "信仰腿铠", "hands": "祝福手甲", "feet": "圣辉战靴"},
        "names_en": {"head": "Halcyon Crown", "chest": "Silver Hand Chestguard", "shoulder": "Judicator Pauldrons", "legs": "Devotion Legplates", "hands": "Consecrated Gauntlets", "feet": "Radiant Warboots"},
    },
}

ARMOR_SLOTS = ["head", "chest", "shoulder", "legs", "hands", "feet"]
# Relative weight of primary/secondary stats & HP by armor slot (chest = 1.0)
SLOT_WEIGHT = {
    "head": 0.80, "chest": 1.00, "shoulder": 0.74, "legs": 0.88, "hands": 0.58, "feet": 0.52,
}
# Armor mitigation multiplier relative to chest base armor
SLOT_ARMOR_MULT = {
    "head": 0.85, "chest": 1.30, "shoulder": 0.80, "legs": 1.10, "hands": 0.62, "feet": 0.62,
}


def r1(v: float) -> float:
    return round(float(v), 1)


def r4(v: float) -> float:
    return round(float(v), 4)


def build_item_plan():
    """Build item list with smooth ilvl-driven budgets calibrated against existing set/epic/mythic items."""
    plan = []
    for bi, b in enumerate(BANDS):
        L = float(b["ilvl"])
        rm = b["rm"]
        rar = b["rarity"]
        crit_base = 0.010 + (L / 100.0) * 0.013  # 1.16% at L12 -> 2.37% at L98

        # 1. Armor slots: 7 archetypes x 6 slots = 42 pieces per band
        for akey, arch in ARCHETYPES.items():
            pal = arch["palette"]
            mat = pal[3]
            ac = arch["armor_class"]
            ac_arm_mult = {"cloth": 0.62, "leather": 0.82, "mail": 0.96, "plate": 1.12}[ac]
            for slot in ARMOR_SLOTS:
                sw = SLOT_WEIGHT[slot]
                prim_v = r1((0.20 * L + 1.5) * rm * sw)
                off_v = r1(prim_v * 0.38)
                sta_v = r1(max(1.0, (0.11 * L + 0.8) * rm * sw))
                hp_v = r1((2.1 * L + 10.0) * rm * sw)
                arm_v = r1(max(1.0, (0.10 * L + 0.8) * SLOT_ARMOR_MULT[slot] * ac_arm_mult))
                ap_phys = (0.42 * L + 4.0) * rm * sw
                sp_mag = (0.50 * L + 5.0) * rm * sw
                if arch["caster"] and not arch.get("hybrid"):
                    ap_v = r1(ap_phys * 0.20)
                    sp_v = r1(sp_mag)
                elif arch.get("hybrid"):
                    ap_v = r1(ap_phys * 0.65)
                    sp_v = r1(sp_mag * 0.85)
                elif arch.get("paladin"):
                    ap_v = r1(ap_phys)
                    sp_v = r1(sp_mag * 0.45)
                else:
                    ap_v = r1(ap_phys)
                    sp_v = 0.0

                crit_v = r4(crit_base * (1.05 if rar in ("epic", "legendary", "mythic") else 1.0))
                f = {
                    "name_key": f"str.item.nonset.{akey}_{slot}_{b['key']}",
                    "item_kind": "equipment", "rarity": rar, "item_level": int(L),
                    "equip_slot": slot, "armor_class": ac, "weapon_handedness": "none",
                    "gold_cost": int(round(L * (13.0 + 4.0 * rm) * (0.6 + 0.6 * sw), -1)),
                    "bonus_hp": hp_v, "bonus_sta": sta_v, "bonus_armor": arm_v,
                    "bonus_attack_power": ap_v, "bonus_crit": crit_v, "set_id": "",
                }
                if sp_v > 0.05:
                    f["bonus_spell_damage"] = sp_v
                f["bonus_" + arch["prim"]] = prim_v
                f["bonus_" + arch["off_prim"]] = off_v
                if arch["caster"] or sp_v > ap_v * 0.5:
                    f["bonus_spell_hit"] = r4(crit_v * 1.15)
                    f["bonus_mana"] = r1(hp_v * 0.55)
                else:
                    f["bonus_hit"] = r4(crit_v)
                if arch.get("paladin"):
                    f["bonus_mana"] = r1(hp_v * 0.35)
                    f["bonus_magic_resist"] = r4(0.03 + bi * 0.01)
                if slot == "feet":
                    f["bonus_speed_pct"] = r4(0.03 + bi * 0.004)
                if slot == "hands" and not arch["caster"]:
                    f["bonus_aspd_pct"] = r4(0.03 + bi * 0.006)

                plan.append({
                    "id": f"item.nonset.{akey}_{slot}_{b['key']}",
                    "stem": f"ns_{akey}_{slot}_{b['key']}",
                    "zh": f"{b['zh']}{arch['names_zh'][slot]}·{mat}",
                    "en": f"{b['en']} {arch['names_en'][slot]}",
                    "rarity": rar, "ilvl": int(L), "icon_kind": slot, "palette": pal, "fields": f,
                })

        # 2. Weapons (5 families per band)
        # Swing times are WoW-style seconds/swing (dagger 1.4~2.0, 1H 1.8~2.8, 2H 2.8~4.0);
        # higher rarity sits at the slow end. DPS scales with item level/rarity via weapon_balance.
        one1 = [
            ("sword1", "荣耀战剑", "Longsword", "sword_1h", "sword"),
            ("axe1", "断颅战斧", "Battleaxe", "axe_1h", "axe"),
            ("mace1", "碎星战锤", "War Mace", "mace_1h", "mace"),
        ][bi % 3]
        wid1 = f"item.nonset.{one1[0]}_{b['key']}"
        f1 = {
            "name_key": f"str.item.nonset.{one1[0]}_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "main_hand", "weapon_handedness": "one_hand", "weapon_type": one1[3],
            "gold_cost": int(round(L * 24.0, -1)),
            "bonus_str": r1((0.14 * L + 1.0) * rm), "bonus_agi": r1((0.10 * L + 0.8) * rm),
            "bonus_attack_power": r1((0.50 * L + 6.0) * rm),
            "bonus_crit": r4(crit_base), "bonus_hit": r4(crit_base), "set_id": "",
        }
        f1.update(weapon_stats(wid1, L, rar, one1[3], "one_hand", caster=False))
        plan.append({"id": wid1, "stem": f"ns_{one1[0]}_{b['key']}",
                     "zh": f"{b['zh']}{one1[1]}", "en": f"{b['en']} {one1[2]}",
                     "rarity": rar, "ilvl": int(L), "icon_kind": one1[4],
                     "palette": ((196, 206, 222), (240, 198, 92), (255, 140, 90), ""), "fields": f1})

        two2 = [("greatsword", "巨剑", "Greatsword", "sword_2h"), ("greataxe", "巨斧", "Greataxe", "axe_2h")][bi % 2]
        wid2 = f"item.nonset.{two2[0]}_{b['key']}"
        f2 = {
            "name_key": f"str.item.nonset.{two2[0]}_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "main_hand", "weapon_handedness": "two_hand", "weapon_type": two2[3],
            "weapon_range_bonus": 0.5,
            "gold_cost": int(round(L * 28.0, -1)),
            "bonus_str": r1((0.20 * L + 1.5) * rm), "bonus_sta": r1((0.10 * L + 1.0) * rm),
            "bonus_attack_power": r1((0.68 * L + 8.0) * rm),
            "bonus_crit": r4(crit_base), "bonus_hit": r4(crit_base), "set_id": "",
        }
        f2.update(weapon_stats(wid2, L, rar, two2[3], "two_hand", caster=False))
        plan.append({"id": wid2, "stem": f"ns_{two2[0]}_{b['key']}",
                     "zh": f"{b['zh']}重装{two2[1]}", "en": f"{b['en']} {two2[2]}",
                     "rarity": rar, "ilvl": int(L), "icon_kind": "axe" if two2[0] == "greataxe" else "sword2",
                     "palette": ((180, 194, 214), (246, 196, 84), (255, 110, 64), ""), "fields": f2})

        # 2c. 1H caster scepter: SP target L84 ~ 125 SP, L98 ~ 165 SP
        sp_1h = (1.10 * L + 14.0) * rm
        wid3 = f"item.nonset.scepter1_{b['key']}"
        f3 = {
            "name_key": f"str.item.nonset.scepter1_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "main_hand", "weapon_handedness": "one_hand", "weapon_type": "mace_1h",
            "gold_cost": int(round(L * 25.0, -1)),
            "bonus_int": r1((0.24 * L + 1.8) * rm), "bonus_spi": r1((0.06 * L + 1.0) * rm),
            "bonus_spell_damage": r1(sp_1h), "bonus_spell_hit": r4(crit_base * 1.3),
            "bonus_crit": r4(crit_base), "set_id": "",
        }
        f3.update(weapon_stats(wid3, L, rar, "mace_1h", "one_hand", caster=True))
        plan.append({"id": wid3, "stem": f"ns_scepter1_{b['key']}",
                     "zh": f"{b['zh']}魔晶权杖", "en": f"{b['en']} Crystal Scepter",
                     "rarity": rar, "ilvl": int(L), "icon_kind": "wand",
                     "palette": ((92, 74, 170), (244, 206, 108), (150, 228, 255), ""), "fields": f3})

        # 2d. 2H caster staff: SP target L84 ~ 145 SP (mage_staff=148), L96 ~ 200 SP (dragonwrath=210)
        sp_2h = (1.28 * L + 16.0) * rm
        wid4 = f"item.nonset.staff2_{b['key']}"
        f4 = {
            "name_key": f"str.item.nonset.staff2_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "main_hand", "weapon_handedness": "two_hand", "weapon_type": "staff",
            "weapon_range_bonus": 2.5,
            "gold_cost": int(round(L * 30.0, -1)),
            "bonus_int": r1((0.30 * L + 2.0) * rm), "bonus_spi": r1((0.09 * L + 1.2) * rm),
            "bonus_hp": r1((1.2 * L + 10.0) * rm), "bonus_mana": r1((2.0 * L + 20.0) * rm),
            "bonus_spell_damage": r1(sp_2h), "bonus_spell_hit": r4(crit_base * 1.35),
            "bonus_crit": r4(crit_base), "set_id": "",
        }
        f4.update(weapon_stats(wid4, L, rar, "staff", "two_hand", caster=True))
        plan.append({"id": wid4, "stem": f"ns_staff2_{b['key']}",
                     "zh": f"{b['zh']}秘能法杖", "en": f"{b['en']} Archon Staff",
                     "rarity": rar, "ilvl": int(L), "icon_kind": "staff",
                     "palette": ((118, 78, 40), (246, 208, 96), (170, 130, 255), ""), "fields": f4})

        # 2e. Hunter bow / crossbow (2H ranged, bonus range)
        wid5 = f"item.nonset.bow_{b['key']}"
        bow_type = "crossbow" if bi % 2 == 1 else "bow"
        f5 = {
            "name_key": f"str.item.nonset.bow_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "main_hand", "weapon_handedness": "two_hand", "weapon_type": bow_type,
            "weapon_range_bonus": round(4.0 + bi * 0.45, 1),
            "gold_cost": int(round(L * 28.0, -1)),
            "bonus_agi": r1((0.20 * L + 1.5) * rm), "bonus_sta": r1((0.08 * L + 1.0) * rm),
            "bonus_attack_power": r1((0.62 * L + 8.0) * rm),
            "bonus_crit": r4(crit_base), "bonus_hit": r4(crit_base), "set_id": "",
        }
        f5.update(weapon_stats(wid5, L, rar, bow_type, "two_hand", caster=False))
        plan.append({"id": wid5, "stem": f"ns_bow_{b['key']}",
                     "zh": f"{b['zh']}鹰角长弓" if bi % 2 == 0 else f"{b['zh']}强袭战弩",
                     "en": f"{b['en']} Warbow", "rarity": rar, "ilvl": int(L), "icon_kind": "bow",
                     "palette": ((112, 72, 36), (240, 198, 92), (120, 230, 168), ""), "fields": f5})

        # 3. Off-hands: shield & spell focus
        f_sh = {
            "name_key": f"str.item.nonset.shield_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "off_hand", "weapon_handedness": "off_hand_shield",
            "block_chance": r4(0.14 + bi * 0.022), "block_value": r1(20.0 + L * 1.4),
            "bonus_armor": r1((0.10 * L + 2.0)), "bonus_hp": r1((2.0 * L + 20.0) * rm),
            "bonus_sta": r1((0.12 * L + 2.0) * rm), "bonus_str": r1((0.10 * L + 1.0) * rm),
            "bonus_hit": r4(crit_base * 0.8), "gold_cost": int(round(L * 20.0, -1)), "set_id": "",
        }
        plan.append({"id": f"item.nonset.shield_{b['key']}", "stem": f"ns_shield_{b['key']}",
                     "zh": f"{b['zh']}壁垒重盾", "en": f"{b['en']} Bastion Shield",
                     "rarity": rar, "ilvl": int(L), "icon_kind": "shield",
                     "palette": ((130, 146, 172), (246, 204, 92), (96, 196, 255), ""), "fields": f_sh})

        f_fc = {
            "name_key": f"str.item.nonset.focus_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "off_hand", "weapon_handedness": "none",
            "bonus_int": r1((0.22 * L + 1.5) * rm), "bonus_spi": r1((0.07 * L + 1.2) * rm),
            "bonus_spell_damage": r1((0.78 * L + 10.0) * rm), "bonus_spell_hit": r4(crit_base * 1.35),
            "bonus_mana": r1((1.8 * L + 20.0) * rm), "bonus_hp": r1((0.9 * L + 8.0) * rm),
            "gold_cost": int(round(L * 20.0, -1)), "set_id": "",
        }
        plan.append({"id": f"item.nonset.focus_{b['key']}", "stem": f"ns_focus_{b['key']}",
                     "zh": f"{b['zh']}咒术魔典", "en": f"{b['en']} Grimoire",
                     "rarity": rar, "ilvl": int(L), "icon_kind": "tome",
                     "palette": ((88, 48, 122), (244, 208, 108), (186, 140, 255), ""), "fields": f_fc})

        # 4. Necklaces, Rings (ring1 pool auto-routes to Ring2), Trinkets
        # Reference: ilvl 78 ruby_ring AP 52, trinket dragonspine AP 74; ilvl 68 amulet SP 48
        neck_phys = {
            "name_key": f"str.item.nonset.neck_phys_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "neck", "weapon_handedness": "none",
            "bonus_str": r1((0.10 * L + 0.8) * rm), "bonus_agi": r1((0.10 * L + 0.8) * rm), "bonus_sta": r1((0.08 * L + 1.0) * rm),
            "bonus_attack_power": r1((0.40 * L + 5.0) * rm), "bonus_crit": r4(crit_base), "bonus_hit": r4(crit_base * 1.1),
            "gold_cost": int(round(L * 18.0, -1)), "set_id": "",
        }
        neck_mag = {
            "name_key": f"str.item.nonset.neck_mag_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "neck", "weapon_handedness": "none",
            "bonus_int": r1((0.20 * L + 1.5) * rm), "bonus_spi": r1((0.06 * L + 1.0) * rm), "bonus_sta": r1((0.07 * L + 0.8) * rm),
            "bonus_spell_damage": r1((0.52 * L + 6.0) * rm), "bonus_spell_hit": r4(crit_base * 1.3), "bonus_mana": r1((1.6 * L + 15.0) * rm),
            "gold_cost": int(round(L * 18.0, -1)), "set_id": "",
        }
        ring_phys = {
            "name_key": f"str.item.nonset.ring_phys_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "ring1", "weapon_handedness": "none",
            "bonus_agi": r1((0.10 * L + 0.8) * rm), "bonus_str": r1((0.08 * L + 0.6) * rm), "bonus_sta": r1((0.06 * L + 0.8) * rm),
            "bonus_attack_power": r1((0.34 * L + 4.0) * rm), "bonus_crit": r4(crit_base * 0.95), "bonus_hit": r4(crit_base),
            "gold_cost": int(round(L * 16.0, -1)), "set_id": "",
        }
        ring_mag = {
            "name_key": f"str.item.nonset.ring_mag_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "ring1", "weapon_handedness": "none",
            "bonus_int": r1((0.18 * L + 1.2) * rm), "bonus_sta": r1((0.06 * L + 0.8) * rm),
            "bonus_spell_damage": r1((0.45 * L + 5.0) * rm), "bonus_spell_hit": r4(crit_base * 1.2), "bonus_crit": r4(crit_base * 0.85),
            "gold_cost": int(round(L * 16.0, -1)), "set_id": "",
        }
        trk_phys = {
            "name_key": f"str.item.nonset.trk_phys_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "accessory", "weapon_handedness": "none",
            "bonus_agi": r1((0.16 * L + 1.2) * rm), "bonus_attack_power": r1((0.58 * L + 8.0) * rm),
            "bonus_crit": r4(crit_base * 1.1), "bonus_hit": r4(crit_base * 1.2), "bonus_aspd_pct": r4(0.05 + bi * 0.012),
            "gold_cost": int(round(L * 25.0, -1)), "set_id": "",
        }
        trk_mag = {
            "name_key": f"str.item.nonset.trk_mag_{b['key']}",
            "item_kind": "equipment", "rarity": rar, "item_level": int(L),
            "equip_slot": "accessory", "weapon_handedness": "none",
            "bonus_int": r1((0.22 * L + 1.5) * rm), "bonus_spell_damage": r1((0.65 * L + 8.0) * rm),
            "bonus_spell_hit": r4(crit_base * 1.4), "bonus_crit": r4(crit_base), "bonus_mana": r1((1.8 * L + 20.0) * rm),
            "gold_cost": int(round(L * 25.0, -1)), "set_id": "",
        }
        for key_s, zh, en, kind, pal, flds in [
            ("neck_phys", "勇武纹章", "Valor Medallion", "neck", ((226, 192, 92), (255, 116, 88)), neck_phys),
            ("neck_mag", "秘法星坠", "Astral Pendant", "neck", ((236, 206, 110), (120, 214, 255)), neck_mag),
            ("ring_phys", "破甲指环", "Band of Might", "ring", ((226, 190, 88), (232, 92, 72)), ring_phys),
            ("ring_mag", "灵能指环", "Band of Insight", "ring", ((236, 200, 98), (120, 190, 255)), ring_mag),
            ("trk_phys", "嗜战雕像", "Warlord Figurine", "trinket", ((190, 154, 82), (255, 130, 80)), trk_phys),
            ("trk_mag", "奥术棱镜", "Arcane Prism", "trinket", ((120, 90, 190), (150, 230, 255)), trk_mag),
        ]:
            plan.append({
                "id": f"item.nonset.{key_s}_{b['key']}", "stem": f"ns_{key_s}_{b['key']}",
                "zh": f"{b['zh']}{zh}", "en": f"{b['en']} {en}", "rarity": rar, "ilvl": int(L),
                "icon_kind": kind, "palette": pal, "fields": flds,
            })
    return plan


# ---------------------------------------------------------------------------
# Procedural icon drawing
# ---------------------------------------------------------------------------
_BG_CACHE = {}


def make_canvas(rarity):
    border = RARITY_COLORS.get(rarity, (200, 200, 200))
    inner = tuple(min(255, int(border[k] * 0.42 + 24)) for k in range(3))
    if rarity not in _BG_CACHE:
        base = radial_bg(inner, (12, 14, 24)).convert("RGBA")
        base = glow_circle(base, (S * 0.5, S * 0.48), S * 0.26, border, blur=95, strength=0.55)
        _BG_CACHE[rarity] = base
    return _BG_CACHE[rarity].copy()


def draw_sword(d, pal, two_handed=False, accent_gem=(255, 120, 70)):
    c_blade = pal[0]
    c_hilt = pal[1]
    c_dark = tuple(int(v * 0.55) for v in c_blade)
    w_top, w_bot = (S * 0.11, S * 0.075) if two_handed else (S * 0.075, S * 0.05)
    # Blade
    d.polygon([(S * 0.68, S * 0.10), (S * 0.78, S * 0.20), (S * 0.50 - w_bot, S * 0.66),
               (S * 0.50 - w_bot * 1.3, S * 0.62), (S * 0.64 - w_top, S * 0.16)],
              fill=c_blade, outline=c_dark, width=8)
    d.polygon([(S * 0.68, S * 0.10), (S * 0.74, S * 0.17), (S * 0.47, S * 0.64), (S * 0.43, S * 0.62)],
              fill=tuple(min(255, int(v * 1.18)) for v in c_blade))
    # Crossguard
    gx, gy = S * 0.43, S * 0.67
    gw = S * (0.24 if two_handed else 0.18)
    d.polygon([(gx - gw, gy - S * 0.06), (gx - gw * 0.8, gy + S * 0.04), (gx + gw * 0.85, gy - S * 0.08), (gx + gw, gy - S * 0.17)],
              fill=c_hilt, outline=(90, 62, 18), width=6)
    # Grip & pommel
    d.line([(gx - S * 0.02, gy - S * 0.01), (gx - S * 0.18, gy + S * 0.16)], fill=(82, 46, 28), width=int(S * (0.05 if two_handed else 0.04)))
    d.ellipse([gx - S * 0.23, gy + S * 0.12, gx - S * 0.13, gy + S * 0.22], fill=c_hilt, outline=(90, 62, 18), width=4)
    # Gem on guard
    d.polygon(regular_poly(gx - S * 0.01, gy - S * 0.04, S * 0.05, 6, math.pi / 6), fill=accent_gem, outline=(255, 240, 210), width=4)


def draw_mace_or_wand(d, pal, is_wand=False):
    c_main, c_trim, c_acc = pal[0], pal[1], pal[2]
    if is_wand:
        d.line([(S * 0.25, S * 0.85), (S * 0.66, S * 0.28)], fill=(96, 56, 130), width=int(S * 0.038))
        d.line([(S * 0.25, S * 0.85), (S * 0.66, S * 0.28)], fill=c_trim, width=int(S * 0.012))
        hx, hy = S * 0.68, S * 0.24
        for i, r in enumerate((0.14, 0.10)):
            d.polygon(regular_poly(hx, hy, S * r, 6, math.pi / 6), fill=c_trim if i == 0 else c_acc, outline=(40, 30, 70), width=6)
        return
    # Mace head + handle
    d.line([(S * 0.26, S * 0.86), (S * 0.68, S * 0.26)], fill=(98, 62, 34), width=int(S * 0.05))
    hx, hy = S * 0.69, S * 0.25
    for ang in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
        px, py = hx + math.cos(ang) * S * 0.15, hy + math.sin(ang) * S * 0.15
        d.polygon([(hx, hy), (px + math.cos(ang) * S * 0.08, py + math.sin(ang) * S * 0.08), (hx + math.cos(ang + 0.6) * S * 0.16, hy + math.sin(ang + 0.6) * S * 0.16)],
                  fill=c_trim, outline=(70, 50, 20))
    d.polygon(regular_poly(hx, hy, S * 0.13, 8, math.pi / 8), fill=c_main, outline=(40, 36, 50), width=8)
    d.ellipse([hx - S * 0.05, hy - S * 0.05, hx + S * 0.05, hy + S * 0.05], fill=c_acc)


def draw_staff_icon(d, pal):
    c_wood, c_trim, c_acc = pal[0], pal[1], pal[2]
    d.line([(S * 0.24, S * 0.92), (S * 0.68, S * 0.22)], fill=c_wood, width=int(S * 0.048))
    d.line([(S * 0.24, S * 0.92), (S * 0.68, S * 0.22)], fill=tuple(min(255, v + 30) for v in c_wood), width=int(S * 0.018))
    hx, hy = S * 0.69, S * 0.20
    d.ellipse([hx - S * 0.19, hy - S * 0.19, hx + S * 0.19, hy + S * 0.19], outline=c_trim, width=int(S * 0.038))
    d.polygon(regular_poly(hx, hy, S * 0.11, 4, math.pi / 4), fill=c_acc, outline=(255, 255, 255), width=6)
    d.polygon(regular_poly(hx, hy, S * 0.045, 4, math.pi / 4), fill=(255, 255, 255))


def draw_shield_icon(d, pal):
    c_main, c_trim, c_acc = pal[0], pal[1], pal[2]
    cx = S * 0.5
    pts = [(cx - S * 0.28, S * 0.18), (cx + S * 0.28, S * 0.18), (cx + S * 0.27, S * 0.56),
           (cx, S * 0.86), (cx - S * 0.27, S * 0.56)]
    d.polygon(pts, fill=c_main, outline=c_trim, width=int(S * 0.04))
    inner = [(cx - S * 0.19, S * 0.26), (cx + S * 0.19, S * 0.26), (cx + S * 0.18, S * 0.53),
             (cx, S * 0.75), (cx - S * 0.18, S * 0.53)]
    d.polygon(inner, fill=tuple(int(v * 0.78) for v in c_main), outline=c_acc, width=6)
    d.polygon([(cx, S * 0.34), (cx + S * 0.07, S * 0.46), (cx, S * 0.58), (cx - S * 0.07, S * 0.46)], fill=c_acc, outline=(255, 255, 255))


def draw_tome_icon(d, pal):
    c_cov, c_trim, c_acc = pal[0], pal[1], pal[2]
    d.rounded_rectangle([S * 0.24, S * 0.16, S * 0.76, S * 0.86], radius=30, fill=c_cov, outline=c_trim, width=14)
    d.rectangle([S * 0.20, S * 0.20, S * 0.27, S * 0.82], fill=tuple(int(v * 0.65) for v in c_cov))
    d.polygon(regular_poly(S * 0.5, S * 0.5, S * 0.15, 8, math.pi / 8), fill=c_trim, outline=(40, 24, 50), width=6)
    d.polygon(regular_poly(S * 0.5, S * 0.5, S * 0.085, 6, math.pi / 6), fill=c_acc)


def draw_trinket_icon(d, pal):
    c_main, c_acc = pal[0], pal[1]
    cx, cy = S * 0.5, S * 0.52
    # Ornate winged trinket medallion
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.16, cy - S * 0.06), (cx + sx * S * 0.34, cy - S * 0.18),
                   (cx + sx * S * 0.28, cy + S * 0.04), (cx + sx * S * 0.33, cy + S * 0.10), (cx + sx * S * 0.14, cy + S * 0.10)],
                  fill=c_main, outline=(60, 42, 18), width=6)
    d.polygon(regular_poly(cx, cy, S * 0.23, 6, math.pi / 6), fill=c_main, outline=(70, 50, 20), width=8)
    d.polygon(regular_poly(cx, cy, S * 0.14, 4, math.pi / 4), fill=c_acc, outline=(255, 255, 255), width=6)
    d.ellipse([cx - S * 0.04, cy - S * 0.06, cx + S * 0.01, cy - S * 0.01], fill=(255, 255, 255))


def draw_pauldron_custom(d, pal):
    c_main, c_trim, c_acc = pal[0], pal[1], pal[2]
    cx = S * 0.5
    c_dark = tuple(int(c * 0.5) for c in c_main)
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.26, S * 0.36), (cx + sx * S * 0.46, S * 0.12),
                   (cx + sx * S * 0.38, S * 0.44)], fill=c_trim, outline=c_dark, width=8)
    d.pieslice([cx - S * 0.36, S * 0.16, cx + S * 0.36, S * 0.84], 180, 360, fill=c_main, outline=c_dark, width=14)
    d.pieslice([cx - S * 0.38, S * 0.30, cx + S * 0.38, S * 0.88], 0, 180, fill=tuple(min(255, int(c * 1.2)) for c in c_main), outline=c_dark, width=12)
    d.arc([cx - S * 0.36, S * 0.16, cx + S * 0.36, S * 0.84], 180, 360, fill=c_trim, width=18)
    d.line([(cx - S * 0.35, S * 0.57), (cx + S * 0.35, S * 0.57)], fill=c_trim, width=14)
    d.polygon(regular_poly(cx, S * 0.41, S * 0.085, 6, math.pi / 6), fill=c_acc, outline=(255, 255, 255), width=5)


def draw_armor_generic(d, slot, pal, armor_kind):
    """Generic head/chest/legs/feet armor silhouette colored by archetype palette."""
    c_main, c_trim, c_acc = pal[0], pal[1], pal[2]
    c_dark = tuple(int(v * 0.52) for v in c_main)
    c_hi = tuple(min(255, int(v * 1.22)) for v in c_main)
    if slot == "head":
        if armor_kind == "cloth":
            d.polygon([(S * 0.18, S * 0.86), (S * 0.24, S * 0.36), (S * 0.5, S * 0.12), (S * 0.76, S * 0.36), (S * 0.82, S * 0.86)],
                      fill=c_main, outline=c_dark, width=12)
            d.polygon([(S * 0.33, S * 0.50), (S * 0.67, S * 0.50), (S * 0.64, S * 0.76), (S * 0.36, S * 0.76)], fill=(24, 24, 38))
            d.polygon(regular_poly(S * 0.5, S * 0.32, S * 0.065, 6, math.pi / 6), fill=c_acc, outline=c_trim, width=5)
            d.line([(S * 0.2, S * 0.84), (S * 0.8, S * 0.84)], fill=c_trim, width=14)
        elif armor_kind == "leather":
            d.polygon([(S * 0.22, S * 0.84), (S * 0.25, S * 0.32), (S * 0.5, S * 0.18), (S * 0.75, S * 0.32), (S * 0.78, S * 0.84)],
                      fill=c_main, outline=c_dark, width=12)
            d.polygon([(S * 0.28, S * 0.48), (S * 0.72, S * 0.48), (S * 0.68, S * 0.72), (S * 0.32, S * 0.72)], fill=(28, 22, 20))
            d.line([(S * 0.26, S * 0.44), (S * 0.74, S * 0.44)], fill=c_trim, width=12)
            d.ellipse([S * 0.34, S * 0.53, S * 0.42, S * 0.61], fill=c_acc)
            d.ellipse([S * 0.58, S * 0.53, S * 0.66, S * 0.61], fill=c_acc)
        else:
            # Mail / Plate helm with visor and crest
            d.rounded_rectangle([S * 0.25, S * 0.20, S * 0.75, S * 0.82], radius=55, fill=c_main if armor_kind == "plate" else c_hi, outline=c_dark, width=12)
            d.polygon([(S * 0.31, S * 0.40), (S * 0.69, S * 0.40), (S * 0.69, S * 0.48), (S * 0.54, S * 0.48), (S * 0.54, S * 0.72),
                       (S * 0.46, S * 0.72), (S * 0.46, S * 0.48), (S * 0.31, S * 0.48)], fill=(20, 24, 32))
            d.polygon([(S * 0.44, S * 0.20), (S * 0.5, S * 0.06), (S * 0.58, S * 0.14), (S * 0.56, S * 0.22)], fill=c_acc, outline=c_trim, width=4)
            d.arc([S * 0.26, S * 0.20, S * 0.74, S * 0.80], 200, 275, fill=c_trim, width=10)
    elif slot == "chest":
        robe_long = (armor_kind == "cloth")
        y_bot = 0.90 if robe_long else 0.82
        for sx in (-1, 1):
            px = S * (0.5 + sx * 0.28)
            d.ellipse([px - S * 0.13, S * 0.15, px + S * 0.13, S * 0.38], fill=c_main, outline=c_trim, width=8)
        d.polygon([(S * 0.32, S * 0.21), (S * 0.68, S * 0.21), (S * 0.78, S * 0.44),
                   (S * (0.78 if robe_long else 0.73), y_bot), (S * (0.22 if robe_long else 0.27), y_bot), (S * 0.22, S * 0.44)],
                  fill=c_main, outline=c_dark, width=10)
        d.polygon([(S * 0.43, S * 0.22), (S * 0.57, S * 0.22), (S * 0.59, y_bot), (S * 0.41, y_bot)], fill=c_trim)
        d.rectangle([S * 0.27, S * 0.53, S * 0.73, S * 0.59], fill=c_dark)
        d.polygon(regular_poly(S * 0.5, S * 0.38, S * 0.06, 6, math.pi / 6), fill=c_acc, outline=c_trim)
    elif slot == "legs":
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.115, S * 0.14), (lx + S * 0.115, S * 0.14), (lx + S * 0.095, S * 0.86), (lx - S * 0.095, S * 0.86)],
                      fill=c_main, outline=c_dark, width=10)
            d.rounded_rectangle([lx - S * 0.105, S * 0.43, lx + S * 0.105, S * 0.60], radius=16, fill=c_dark, outline=c_trim, width=7)
        d.rectangle([S * 0.33, S * 0.12, S * 0.67, S * 0.18], fill=c_trim, outline=c_dark, width=5)
    else:  # feet
        for sx, off in ((-1, 0.0), (1, 0.04)):
            bx = S * (0.5 + sx * 0.19)
            by = S * (0.16 + off)
            d.polygon([(bx - S * 0.11, by), (bx + S * 0.11, by), (bx + S * 0.12, by + S * 0.48),
                       (bx + S * 0.21, by + S * 0.58), (bx + S * 0.21, by + S * 0.66), (bx - S * 0.12, by + S * 0.66)],
                      fill=c_main, outline=c_dark, width=10)
            d.rectangle([bx - S * 0.12, by, bx + S * 0.12, by + S * 0.07], fill=c_trim)
            d.line([(bx - S * 0.1, by + S * 0.62), (bx + S * 0.19, by + S * 0.62)], fill=c_trim, width=10)


def draw_item_icon(item):
    border = RARITY_COLORS.get(item["rarity"], (210, 200, 160))
    canvas = make_canvas(item["rarity"])
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    k = item["icon_kind"]
    pal = item["palette"]
    if k in ("head", "chest", "legs", "feet"):
        draw_armor_generic(d, k, pal, pal[4] if len(pal) > 4 else "plate")
    elif k == "shoulder":
        draw_pauldron_custom(d, pal)
    elif k == "hands":
        draw_gauntlets(d, S, pal[0], pal[1], pal[2])
    elif k == "neck":
        draw_amulet(d, S, pal[0], pal[1])
    elif k == "ring":
        draw_ring(d, S, pal[0], pal[1], pal[1])
    elif k == "sword":
        draw_sword(d, pal, False, pal[2])
    elif k == "sword2":
        draw_sword(d, pal, True, pal[2])
    elif k == "axe":
        draw_great_axe(d, S, (110, 66, 32), pal[0], pal[2], pal[1])
    elif k == "mace":
        draw_mace_or_wand(d, pal, False)
    elif k == "wand":
        draw_mace_or_wand(d, pal, True)
    elif k == "staff":
        draw_staff_icon(d, pal)
    elif k == "bow":
        draw_bow(d, S, pal[0], pal[1], pal[2])
    elif k == "shield":
        draw_shield_icon(d, pal)
    elif k == "tome":
        draw_tome_icon(d, pal)
    else:
        draw_trinket_icon(d, pal)
    im = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(im, border, gem=border)


# ---------------------------------------------------------------------------
# Schema & manifest updates
# ---------------------------------------------------------------------------
def compact_dump(data):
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


def insert_into_proto_file(path: Path, items_by_prefix: dict, strings_add: dict, shop_patch, loot_patch):
    """Load JSON, remove prior generated item.nonset.* records, insert ours and update shop/loot fields, write in original style."""
    raw_text = path.read_text(encoding="utf-8")
    data = json.loads(raw_text)
    for loc in ("en-US", "zh-CN"):
        for k, v in strings_add.get(loc, {}).items():
            data["strings"][loc][k] = v

    # Remove existing nonset items
    data["objects"] = [o for o in data["objects"] if not o["id"].startswith("item.nonset.")]

    # Patch shop_items / loot_table on existing unit & loot_table objects
    for o in data["objects"]:
        if o["kind"] == "unit" and shop_patch.get(o["id"]):
            add_ids = shop_patch[o["id"]]
            cur = [s for s in o["fields"].get("shop_items", "").split(",") if s and not s.startswith("item.nonset.")]
            merged = cur + add_ids
            o["fields"]["shop_items"] = ",".join(merged)
        if o["kind"] == "loot_table" and loot_patch.get(o["id"]):
            cur = [s for s in o["fields"].get("entries", "").split(",") if s and not s.startswith("item.nonset.")]
            merged = cur + loot_patch[o["id"]]
            o["fields"]["entries"] = ",".join(merged)

    # Determine target insertion anchor: store items in builtin_prototypes.json (loaded by every path)
    # Place right after last existing item object for readability
    last_item_idx = max((i for i, o in enumerate(data["objects"]) if o["kind"] == "item"), default=len(data["objects"]) - 1)
    for prefix in items_by_prefix:
        pass

    # Detect whether this file uses compact_dump (one-line fields) or indent=2
    is_compact = '      "fields": { "' in raw_text
    new_objs = items_by_prefix
    data["objects"] = data["objects"][:last_item_idx + 1] + new_objs + data["objects"][last_item_idx + 1:]

    if is_compact:
        path.write_text(compact_dump(data), encoding="utf-8")
    else:
        path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def patch_shops_and_loot(plan):
    by_id = {p["id"]: p for p in plan}

    # Quartermaster stocks the complete non-set catalog (filtered/sortable in shop UI).
    all_ids = [p["id"] for p in plan]

    # Early tiers (t1-t4) split into blacksmith (physical armor/weapons) and goblin shop (jewelry/trinkets/caster).
    smith_ids, goblin_ids = [], []
    early_keys = {"t1", "t2", "t3", "t4"}
    for p in plan:
        if not p["id"].rsplit("_", 1)[-1] in early_keys:
            continue
        f = p["fields"]
        slot = f.get("equip_slot")
        ac = f.get("armor_class", "none")
        is_phys_weapon = slot == "main_hand" and f.get("weapon_handedness") in ("one_hand", "two_hand") and not f.get("bonus_spell_damage", 0)
        if is_phys_weapon or (slot == "off_hand" and f.get("weapon_handedness") == "off_hand_shield") or ac in ("plate", "mail"):
            smith_ids.append(p["id"])
        elif slot in ("neck", "ring1", "accessory"):
            goblin_ids.append(p["id"])
        elif f.get("weapon_handedness") == "none" and slot == "off_hand":
            goblin_ids.append(p["id"])

    # Deduplicate while preserving order
    smith_ids = list(dict.fromkeys(smith_ids))
    goblin_ids = list(dict.fromkeys(goblin_ids))
    all_ids = list(dict.fromkeys(all_ids))

    shop_patch = {
        "unit.npc.wow_quartermaster": all_ids,
        "unit.npc.blacksmith": smith_ids,
        "unit.npc.goblin_shop": goblin_ids,
    }

    # builtin_prototypes.json: goblin shop lives in class_prototypes.json
    for name in ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json"):
        data = json.loads((SCHEMA_DIR / name).read_text(encoding="utf-8"))
        existing_ids = {o["id"] for o in data["objects"]}
        sp = {k: v for k, v in shop_patch.items() if k in existing_ids}
        if sp:
            compact_style = name != "wow_content_pack.json"
            path = SCHEMA_DIR / name
            for o in data["objects"]:
                if o["id"] in sp:
                    cur = [s for s in o["fields"].get("shop_items", "").split(",") if s and not s.startswith("item.nonset.")]
                    o["fields"]["shop_items"] = ",".join(cur + sp[o["id"]])
            if compact_style:
                path.write_text(compact_dump(data), encoding="utf-8")
            else:
                path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
            print(f"[OK] Patched shops in {name}: {list(sp.keys())}")
    apply_loot_patch(plan)


LOOT_ARCHETYPES = ["cloth_caster", "leather_agi", "leather_int", "mail_agi", "mail_int", "plate_str", "plate_holy"]
LOOT_TIER_ARMOR_SLOTS = ["chest", "head", "shoulder", "legs", "hands", "feet", "chest"]
LOOT_TIER_WEAPONS = {
    "t1": ["sword1", "greatsword", "staff2", "bow"],
    "t2": ["axe1", "greataxe", "staff2", "bow"],
    "t3": ["mace1", "greatsword", "scepter1", "bow"],
    "t4": ["sword1", "greataxe", "staff2", "bow"],
    "t5": ["axe1", "greatsword", "scepter1", "bow"],
    "t6": ["mace1", "greataxe", "staff2", "bow"],
    "t7": ["sword1", "greatsword", "staff2", "bow"],
}
LOOT_TIER_JEWELRY = {
    "t1": ["neck_phys", "neck_mag"],
    "t2": ["ring_phys", "ring_mag"],
    "t3": ["trk_phys", "trk_mag"],
    "t4": ["neck_phys", "neck_mag"],
    "t5": ["ring_phys", "ring_mag"],
    "t6": ["trk_phys", "trk_mag"],
    "t7": ["ring_phys", "ring_mag"],
}


def loot_tier_sample(tier, tier_idx):
    """15 deterministic stand-ins per ilvl band: 7 archetype armor + 4 weapons + 2 offhands + 2 jewelry."""
    slot = LOOT_TIER_ARMOR_SLOTS[tier_idx]
    ids = [f"item.nonset.{arch}_{slot}_{tier}" for arch in LOOT_ARCHETYPES]
    ids += [f"item.nonset.{w}_{tier}" for w in LOOT_TIER_WEAPONS[tier]]
    ids += [f"item.nonset.shield_{tier}", f"item.nonset.focus_{tier}"]
    ids += [f"item.nonset.{j}_{tier}" for j in LOOT_TIER_JEWELRY[tier]]
    return ids


def build_loot_patch(plan):
    """Tier-banded loot tables (T0..T6 by item_level; probabilistic total <= 1.0 per roll).

    Progression bands (mirrors DungeonSystem.hpp / SimWorld loot context):
      creep.common      wild creeps, all levels, capped T0          1 roll,  ~0.37 items/kill
      dungeon.normal    Lv.1-39 dungeon, Normal only                1 roll,  ~0.65 items/kill (T0)
      boss.warlord      wild boss / map chest, capped T0            2 rolls, ~2.22 items/kill (T0 + guaranteed T0 sword)
      dungeon.heroic    Lv.40-59 dungeon (Normal / Heroic)          2 rolls, ~1.46 items/kill (T1)
      dungeon.mythic    Lv.60+ dungeon, T2..T6 (higher tier = lower chance) 2 rolls, ~1.51 items/kill
      wow.raid_boss     Lv.60+ Mythic / Mythic+ boss, T5/T6         2 rolls, always 2 items before level decay
    Drop chance also decays by hero level in SimWorld (1%/level, floor 50%).
    """
    nonset_ids = {p["id"] for p in plan}

    def entries(spec):
        out = []
        for item_id, chance in spec:
            if item_id.startswith("item.nonset."):
                assert item_id in nonset_ids, item_id
            out.append(f"{item_id}:{chance:g}")
        return out

    all_weapons = ("sword1", "greatsword", "staff2", "bow", "axe1", "greataxe", "mace1", "scepter1")

    def sample_b(tier, tier_idx):
        """15-item sample disjoint from loot_tier_sample(): two armor slots (7+7) + 1 extra weapon."""
        slot_a = LOOT_TIER_ARMOR_SLOTS[(tier_idx + 1) % 6]
        slot_b = LOOT_TIER_ARMOR_SLOTS[(tier_idx + 2) % 6]
        ids = [f"item.nonset.{arch}_{slot_a}_{tier}" for arch in LOOT_ARCHETYPES]
        ids += [f"item.nonset.{arch}_{slot_b}_{tier}" for arch in LOOT_ARCHETYPES]
        primary = set(LOOT_TIER_WEAPONS[tier])
        extra = [w for w in all_weapons if f"item.nonset.{w}_{tier}" in nonset_ids and w not in primary]
        assert extra, (tier, tier_idx)
        ids.append(f"item.nonset.{extra[0]}_{tier}")
        return ids

    t1 = loot_tier_sample("t1", 0); t1b = sample_b("t1", 0)
    t2 = loot_tier_sample("t2", 1); t2b = sample_b("t2", 1)
    t3 = loot_tier_sample("t3", 2)
    t4 = loot_tier_sample("t4", 3)
    t5 = loot_tier_sample("t5", 4)
    t6 = loot_tier_sample("t6", 5)
    t7 = loot_tier_sample("t7", 6)

    tables = {
        # 野外普通怪：最高 T0
        "loot.creep.common": (1, [
            ("item.base.potion_hp", 0.16), ("item.base.potion_mp", 0.12),
            ("item.base.boots_speed", 0.015), ("item.base.sword_1h", 0.010),
            *[(i, 0.004) for i in t1],
        ]),
        # Lv.1-39 普通副本：T0
        "loot.dungeon.normal": (1, [
            ("item.base.potion_hp", 0.14), ("item.base.potion_mp", 0.06),
            *[(i, 0.018) for i in t1],
            *[(i, 0.012) for i in t1b],
        ]),
        # 野外 Boss / 宝箱：T0 + 保底 T0 武器
        "loot.boss.warlord": (2, [
            ("item.base.sword_1h", 1.0),
            ("item.base.potion_hp", 0.14), ("item.base.potion_mp", 0.08),
            ("item.wow.hearthstone", 0.05), ("item.wow.potion_invis", 0.04),
            *[(i, 0.012) for i in t1],
            *[(i, 0.008) for i in t1b],
        ]),
        # Lv.40-59 副本：T1
        "loot.dungeon.heroic": (2, [
            ("item.base.potion_hp", 0.12), ("item.base.potion_mp", 0.06),
            ("item.wow.elixir_titans", 0.05), ("item.wow.potion_invuln", 0.05),
            *[(i, 0.020) for i in t2],
            *[(i, 0.010) for i in t2b],
        ]),
        # Lv.60+ 副本：T2 起步，阶位越高单件概率越低（T2 > T3 > T4 > T5 > T6）
        "loot.dungeon.mythic": (2, [
            ("item.wow.elixir_titans", 0.025), ("item.wow.potion_invuln", 0.02), ("item.wow.flask_supreme", 0.02),
            *[(i, 0.0135) for i in t3],
            *[(i, 0.0095) for i in sample_b("t3", 2)],
            *[(i, 0.009) for i in t4],
            *[(i, 0.006) for i in t5],
            *[(i, 0.004) for i in t6],
            *[(i, 0.002) for i in t7],
            ("item.wow.thunderfury", 0.004), ("item.wow.sulfuras", 0.004),
            ("item.wow.dn_chest", 0.008), ("item.wow.corrupted_ashbringer", 0.005),
            ("item.weapon.doomhammer", 0.004), ("item.wow.trinket_skull_guldan", 0.005),
        ]),
        # Lv.60+ 史诗/大秘境 Boss 高阶表：T5/T6
        "loot.wow.raid_boss": (2, [
            ("item.wow.shadowmourne", 0.08), ("item.wow.dragonwrath", 0.10),
            ("item.wow.trinket_deathbringer", 0.09), ("item.wow.frostmourne_mythic", 0.07),
            ("item.base.frostwolf_ring", 0.09),
            *[(i, 0.019) for i in t6],
            *[(i, 0.019) for i in t7],
        ]),
    }
    return {tid: {"drop_rolls": rolls, "entries": entries(spec)} for tid, (rolls, spec) in tables.items()}


def apply_loot_patch(plan):
    loot_patch = build_loot_patch(plan)
    for name in ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json"):
        path = SCHEMA_DIR / name
        data = json.loads(path.read_text(encoding="utf-8"))
        existing_ids = {o["id"] for o in data["objects"]}
        lp = {k: v for k, v in loot_patch.items() if k in existing_ids}
        if not lp:
            continue
        for o in data["objects"]:
            if o["id"] in lp:
                o["fields"]["drop_rolls"] = lp[o["id"]]["drop_rolls"]
                o["fields"]["entries"] = ",".join(lp[o["id"]]["entries"])
        if name == "wow_content_pack.json":
            path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        else:
            path.write_text(compact_dump(data), encoding="utf-8")
        print(f"[OK] Patched loot tables in {name}: {list(lp.keys())}")


def pack_icons_into_art_pack(plan):
    # Render icons (256px into archive to keep HD art pack compact; 1024px master + 256px saved on disk)
    for item in plan:
        # Supply armor kind hint in palette tuple
        pal = list(item["palette"])
        ac_hint = item["fields"].get("armor_class", "plate")
        item_render = dict(item)
        c0 = pal[0] if len(pal) > 0 else (180, 180, 190)
        c1 = pal[1] if len(pal) > 1 else (240, 200, 100)
        c2 = pal[2] if len(pal) > 2 else c1
        item_render["palette"] = (c0, c1, c2, pal[3] if len(pal) > 3 else "", ac_hint)
        im = draw_item_icon(item_render)
        out_dir = ASSETS / "ui/icons/nonset"
        out_dir.mkdir(parents=True, exist_ok=True)
        im.save(out_dir / f"{item['stem']}.png")
        im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
        im256.save(out_dir / f"{item['stem']}_256.png")

    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    # Keep all non-generated entries; drop previously generated nonset icons so stale files are pruned cleanly
    for k, v in existing.items():
        if k == "manifest.json":
            continue
        if k.startswith("ui/icons/nonset/ns_"):
            continue
        builder.add_file(k, v)

    for item in plan:
        rel = f"ui/icons/nonset/{item['stem']}.png"
        png_bytes = (ASSETS / rel).read_bytes()
        im256 = Image.open(ASSETS / rel).resize((256, 256), Image.Resampling.LANCZOS)
        import io as _io
        buf = _io.BytesIO()
        im256.save(buf, format="PNG", optimize=True)
        builder.add_file(rel, buf.getvalue())

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest.get("art_catalog", {})
    ui = cat.setdefault("ui", {})
    items_cat = {k: v for k, v in ui.get("icons_items", {}).items() if not k.startswith("item.nonset.")}
    for item in plan:
        items_cat[item["id"]] = f"ui/icons/nonset/{item['stem']}.png"
    ui["icons_items"] = dict(sorted(items_cat.items()))
    protos_cat = cat.setdefault("prototypes", {})
    for item in plan:
        icon_rel = items_cat[item["id"]]
        protos_cat[item["id"]] = dict(protos_cat.get(item["id"], {}), icon=icon_rel)
    cat["prototypes"] = protos_cat
    pkg_manifest["art_catalog"] = cat

    creg_rel = "ui/class_art_registry.json"
    creg = json.loads((builder.entries[creg_rel]).decode("utf-8"))
    creg_items = creg.setdefault("items", {})
    for item in plan:
        icon_rel = items_cat[item["id"]]
        f = item["fields"]
        creg_items[item["id"]] = {
            "icon": icon_rel,
            "icon_full": icon_rel,
            "rarity": item["rarity"],
            "rarity_border_hex": RARITY_HEX.get(item["rarity"], "#d6c8a0"),
            "equip_slot": f.get("equip_slot", "none"),
            "armor_class": f.get("armor_class", "") or "",
            "set_id": "",
            "name_key": f["name_key"],
            "name_zh": item["zh"],
            "item_level": item["ilvl"],
        }
    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file(creg_rel, creg_bytes)
    (ASSETS / "ui/class_art_registry.json").write_bytes(creg_bytes)

    # Sync on-disk class_art_registry and asset_manifest
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))

    def prefix_assets(obj):
        if isinstance(obj, dict):
            return {k: prefix_assets(v) for k, v in obj.items()}
        if isinstance(obj, list):
            return [prefix_assets(v) for v in obj]
        if isinstance(obj, str) and obj.split("/", 1)[0] in ("models", "textures", "ui", "previews"):
            return "assets/" + obj
        return obj

    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = {k: v for k, v in disk_manifest.get("sha256", {}).items() if "/ui/icons/nonset/" not in k}
    for rel, h in sha_table.items():
        if not rel.startswith("ui/icons/nonset/") or True:
            disk_sha[f"assets/{rel}"] = h
    # Also record loose 1024 master hashes
    for item in plan:
        rel1024 = f"ui/icons/nonset/{item['stem']}.png"
        disk_sha[f"assets/{rel1024}"] = sha256_hex((ASSETS / rel1024).read_bytes())
        rel256 = f"ui/icons/nonset/{item['stem']}_256.png"
        disk_sha[f"assets/{rel256}"] = sha256_hex((ASSETS / rel256).read_bytes())
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Verify every generated icon is present and checksum-valid in archive
    after = read_wmap(wmap_path, verify=True)
    for item in plan:
        assert f"ui/icons/nonset/{item['stem']}.png" in after
    print(f"[OK] Verified {len(plan)} non-set icons in archive and registries")


def main():
    plan = build_item_plan()
    print(f"[PLAN] Generated {len(plan)} non-set equipment items")

    # 1. Insert all items into builtin_prototypes.json (loaded by all maps & tests)
    strings_add = {"en-US": {}, "zh-CN": {}}
    objs = []
    for p in plan:
        strings_add["en-US"][p["fields"]["name_key"]] = p["en"]
        strings_add["zh-CN"][p["fields"]["name_key"]] = p["zh"]
        objs.append({
            "id": p["id"], "kind": "item", "base_id": "", "readonly": True, "fields": p["fields"],
        })
    insert_into_proto_file(SCHEMA_DIR / "builtin_prototypes.json", objs, strings_add, {}, {})
    print(f"[OK] Wrote {len(objs)} items into builtin_prototypes.json")

    # 2. Patch shops & loot tables
    patch_shops_and_loot(plan)

    # 3. Art icons & archive
    if "--skip-art" not in sys.argv:
        pack_icons_into_art_pack(plan)


if __name__ == "__main__":
    main()
