"""Add T4 (Gladiator, ilvl 94, Legendary) & T5 (Merciless Gladiator, ilvl 99, Mythic)
PvP armor sets + PvP weapons as PvP Arena/Duel rewards to schemas/wow_content_pack.json,
and generate + pack all 72 item icons and 8 set emblems into assets/wce_hd_art.wmap.

Idempotent & deterministic (fixed palettes, no hash()).
Usage:
  python tools/artgen/add_pvp_t4_t5_sets.py
"""
from __future__ import annotations

import io
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
PACK = ROOT / "schemas" / "wow_content_pack.json"
WMAP_PATH = ASSETS / "wce_hd_art.wmap"

sys.path.insert(0, str(Path(__file__).resolve().parent))

from class_icon_motifs import (  # noqa: E402
    RARITY_COLORS,
    S,
    draw_bevel_frame,
    radial_bg,
    regular_poly,
    rgba_layer,
)
from generate_gap_icons import (  # noqa: E402
    SET_PALETTES,
    _draw_slot_item,
    draw_set_emblem,
    draw_sword_rune,
)
from generate_nonset_items import (  # noqa: E402
    draw_mace_or_wand,
    draw_shield_icon,
    draw_staff_icon,
    draw_sword,
    draw_tome_icon,
    make_canvas,
)
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402


# ---------------------------------------------------------------------------
# Tier & Armor Class PvP Configuration
# ---------------------------------------------------------------------------

PVP_TIERS = {
    "gladiator": {
        "tier_label": "T4",
        "ilvl": 94,
        "rarity": "legendary",
        "en_prefix": "Gladiator's",
        "zh_prefix": "角斗士",
        "en_tier": "T4 PvP",
        "zh_tier": "T4 PvP",
        "stat_scale": 1.0,
        "piece_res_scale": 1.0,
        "set_res": (0.04, 0.04, 0.04),
        "sockets": {"head": 3, "shoulder": 2, "chest": 3, "hands": 2, "legs": 2, "feet": 2},
        "weapon_sockets": 3,
        "gold_mult": 1.0,
        "wep_skill": 5,
    },
    "merciless": {
        "tier_label": "T5",
        "ilvl": 99,
        "rarity": "mythic",
        "en_prefix": "Merciless Gladiator's",
        "zh_prefix": "残酷角斗士",
        "en_tier": "T5 PvP",
        "zh_tier": "T5 PvP",
        "stat_scale": 1.21,
        "piece_res_scale": 1.25,
        "set_res": (0.05, 0.05, 0.05),
        "sockets": {"head": 3, "shoulder": 3, "chest": 3, "hands": 3, "legs": 3, "feet": 3},
        "weapon_sockets": 3,
        "gold_mult": 1.30,
        "wep_skill": 7,
    },
}

ARMOR_DEFS = {
    "plate": {
        "en_armor": "Plate",
        "zh_armor": "板甲",
        "en_set_noun": "Battlegear",
        "zh_set_noun": "板甲战装",
        "base_head": {
            "armor": 34.0, "hp": 310.0, "mana": 60.0, "sta": 22.0, "str": 28.0, "int": 10.0,
            "ap": 64.0, "sd": 26.0, "crit": 0.02, "crit_damage": 0.025, "hit": 0.015,
            "haste": 0.015, "magic_resist": 0.015,
        },
        "set_bonus_t4": {
            2: {"hp": 420.0, "armor": 14.0, "crit": 0.025, "hit": 0.03, "attack_power": 80.0, "haste": 0.025},
            4: {"dmg_pct": 0.12, "magic_res": 0.08, "hp_regen": 22.0, "attack_power": 135.0, "crit_damage": 0.08, "haste": 0.04},
            6: {"hp": 960.0, "armor": 24.0, "str": 44.0, "sta": 38.0, "crit": 0.03, "dmg_pct": 0.12, "hit": 0.03, "attack_power": 205.0, "crit_damage": 0.09},
        },
    },
    "mail": {
        "en_armor": "Mail",
        "zh_armor": "锁甲",
        "en_set_noun": "Warharness",
        "zh_set_noun": "锁甲战装",
        "base_head": {
            "armor": 24.0, "hp": 280.0, "mana": 110.0, "sta": 20.0, "agi": 24.0, "int": 20.0,
            "ap": 58.0, "sd": 62.0, "crit": 0.02, "crit_damage": 0.025, "hit": 0.015, "spell_hit": 0.015,
            "haste": 0.015, "magic_resist": 0.015,
        },
        "set_bonus_t4": {
            2: {"hp": 390.0, "armor": 12.0, "crit": 0.025, "hit": 0.03, "spell_hit": 0.03, "attack_power": 72.0, "spell_damage": 76.0, "haste": 0.025},
            4: {"dmg_pct": 0.12, "magic_res": 0.09, "hp_regen": 20.0, "attack_power": 122.0, "spell_damage": 128.0, "crit_damage": 0.08, "haste": 0.04},
            6: {"hp": 880.0, "armor": 20.0, "agi": 40.0, "int": 36.0, "sta": 34.0, "crit": 0.03, "dmg_pct": 0.12, "attack_power": 184.0, "spell_damage": 192.0, "crit_damage": 0.09},
        },
    },
    "leather": {
        "en_armor": "Leather",
        "zh_armor": "皮甲",
        "en_set_noun": "Vestments",
        "zh_set_noun": "皮甲战装",
        "base_head": {
            "armor": 18.0, "hp": 270.0, "mana": 100.0, "sta": 20.0, "agi": 26.0, "int": 18.0,
            "ap": 62.0, "sd": 58.0, "crit": 0.025, "crit_damage": 0.025, "hit": 0.015, "spell_hit": 0.015,
            "haste": 0.015, "magic_resist": 0.015,
        },
        "set_bonus_t4": {
            2: {"hp": 380.0, "armor": 10.0, "crit": 0.03, "hit": 0.03, "spell_hit": 0.03, "attack_power": 76.0, "spell_damage": 72.0, "haste": 0.03},
            4: {"dmg_pct": 0.12, "magic_res": 0.09, "hp_regen": 18.0, "attack_power": 126.0, "spell_damage": 122.0, "crit_damage": 0.08, "haste": 0.04},
            6: {"hp": 860.0, "armor": 16.0, "agi": 44.0, "int": 34.0, "sta": 34.0, "crit": 0.035, "dmg_pct": 0.12, "attack_power": 190.0, "spell_damage": 184.0, "crit_damage": 0.09},
        },
    },
    "cloth": {
        "en_armor": "Cloth",
        "zh_armor": "布甲",
        "en_set_noun": "Regalia",
        "zh_set_noun": "布甲法装",
        "base_head": {
            "armor": 13.0, "hp": 255.0, "mana": 145.0, "sta": 19.0, "int": 30.0, "spi": 16.0,
            "sd": 84.0, "crit": 0.02, "crit_damage": 0.025, "spell_hit": 0.015,
            "spell_haste": 0.015, "magic_resist": 0.02,
        },
        "set_bonus_t4": {
            2: {"hp": 350.0, "crit": 0.03, "spell_hit": 0.035, "spell_damage": 94.0, "spell_haste": 0.03},
            4: {"dmg_pct": 0.13, "magic_res": 0.11, "hp_regen": 20.0, "spell_damage": 156.0, "crit_damage": 0.085, "spell_haste": 0.05},
            6: {"hp": 790.0, "int": 52.0, "sta": 32.0, "spi": 28.0, "crit": 0.03, "dmg_pct": 0.13, "magic_res": 0.07, "spell_hit": 0.035, "spell_damage": 236.0, "crit_damage": 0.09},
        },
    },
}

# (equip_slot, suffix, stat_mult, base_t4_resilience, gold_cost)
ARMOR_SLOTS = (
    ("head",     "helm",     1.00, 0.035, 980),
    ("shoulder", "shoulder", 0.88, 0.030, 880),
    ("chest",    "chest",    1.22, 0.035, 1120),
    ("hands",    "hands",    0.78, 0.025, 820),
    ("legs",     "legs",     1.00, 0.030, 980),
    ("feet",     "boots",    0.68, 0.025, 760),
)

SLOT_EN = {"head": "Helm", "shoulder": "Pauldrons", "chest": "Chestpiece",
           "hands": "Gauntlets", "legs": "Legguards", "feet": "Greaves"}
SLOT_ZH = {"head": "战盔", "shoulder": "护肩", "chest": "胸甲",
           "hands": "护手", "legs": "护腿", "feet": "战靴"}
CLOTH_SLOT_EN = dict(SLOT_EN, head="Cowl", chest="Robe", hands="Gloves", legs="Leggings", feet="Treads")
CLOTH_SLOT_ZH = dict(SLOT_ZH, head="兜帽", chest="战袍", hands="手套", legs="护腿", feet="法靴")

FIELD_MAP = {
    "armor": "bonus_armor", "hp": "bonus_hp", "mana": "bonus_mana",
    "sta": "bonus_sta", "str": "bonus_str", "agi": "bonus_agi", "int": "bonus_int", "spi": "bonus_spi",
    "ap": "bonus_attack_power", "sd": "bonus_spell_damage",
    "crit": "bonus_crit", "crit_damage": "bonus_crit_damage",
    "hit": "bonus_hit", "spell_hit": "bonus_spell_hit",
    "haste": "bonus_haste", "melee_haste": "bonus_melee_haste",
    "ranged_haste": "bonus_ranged_haste", "spell_haste": "bonus_spell_haste",
    "magic_resist": "bonus_magic_resist",
}
PCT_KEYS = {
    "crit", "crit_damage", "hit", "spell_hit", "haste", "melee_haste",
    "ranged_haste", "spell_haste", "magic_resist", "magic_res", "dmg_pct", "resilience",
}


def tune(stat: str, val: float) -> float:
    if stat in PCT_KEYS:
        return round(round(val / 0.005) * 0.005, 3)
    if stat == "hp":
        return float(round(val / 5.0) * 5)
    return float(round(val))


# ---------------------------------------------------------------------------
# PvP Weapons (3 per armor class x 2 tiers = 24 PvP weapons/off-hands)
# Every weapon belongs to its armor-class PvP set so equipping PvP weapons
# also counts toward 2/4/6-piece PvP set bonuses!
# Zero bonus_speed_pct / bonus_aspd_pct (preserves test_sim_determinism 27b).
# ---------------------------------------------------------------------------

def build_weapons_for_tier(tier_key: str) -> list[dict]:
    tc = PVP_TIERS[tier_key]
    sc = tc["stat_scale"]
    rsc = tc["piece_res_scale"]
    ilvl = tc["ilvl"]
    rarity = tc["rarity"]
    ws = tc["wep_skill"]
    gm = tc["gold_mult"]

    # Base T4 specs; T5 scales damage/stats by sc (~1.21x) and resilience by rsc (~1.25x..1.35x)
    raw = [
        # ---- Plate PvP weapons ----
        {
            "armor": "plate", "key": "greatsword",
            "en": "Greatsword", "zh": "巨剑", "icon_kind": "sword_2h",
            "equip_slot": "main_hand", "handedness": "two_hand", "weapon_type": "sword_2h",
            "min_dmg": 385, "max_dmg": 578, "speed": 3.60, "range_bonus": 0.0,
            "res": 0.045, "gold": 1450,
            "stats": {"sta": 38, "str": 36, "hp": 360, "ap": 175, "crit": 0.05, "hit": 0.045,
                      "crit_damage": 0.24, "melee_haste": 0.10},
            "wep_skill_type": "sword_2h",
        },
        {
            "armor": "plate", "key": "slicer",
            "en": "Slicer", "zh": "利剑", "icon_kind": "sword_1h",
            "equip_slot": "main_hand", "handedness": "one_hand", "weapon_type": "sword_1h",
            "min_dmg": 226, "max_dmg": 339, "speed": 2.60, "range_bonus": 0.0,
            "res": 0.025, "gold": 1100,
            "stats": {"sta": 22, "str": 20, "int": 12, "hp": 210, "ap": 96, "sd": 48,
                      "crit": 0.03, "hit": 0.03, "crit_damage": 0.14, "melee_haste": 0.06},
            "wep_skill_type": "sword_1h",
        },
        {
            "armor": "plate", "key": "shield",
            "en": "Shield Wall", "zh": "壁垒战盾", "icon_kind": "shield",
            "equip_slot": "off_hand", "handedness": "off_hand_shield", "weapon_type": "none",
            "block_chance": 0.22, "block_value": 95.0,
            "res": 0.025, "gold": 960,
            "stats": {"armor": 68, "sta": 28, "str": 16, "hp": 340, "magic_resist": 0.04},
        },
        # ---- Mail PvP weapons ----
        {
            "armor": "mail", "key": "longbow",
            "en": "Heavy Longbow", "zh": "重型战弓", "icon_kind": "bow",
            "equip_slot": "main_hand", "handedness": "two_hand", "weapon_type": "bow",
            "min_dmg": 370, "max_dmg": 556, "speed": 3.55, "range_bonus": 6.0,
            "res": 0.045, "gold": 1450,
            "stats": {"sta": 34, "agi": 36, "hp": 320, "ap": 168, "crit": 0.05, "hit": 0.045,
                      "crit_damage": 0.24, "ranged_haste": 0.14},
            "wep_skill_type": "bow",
        },
        {
            "armor": "mail", "key": "cleaver",
            "en": "Gavel", "zh": "雷鸣战锤", "icon_kind": "mace_1h",
            "equip_slot": "main_hand", "handedness": "one_hand", "weapon_type": "mace_1h",
            "min_dmg": 212, "max_dmg": 318, "speed": 2.55, "range_bonus": 0.0,
            "res": 0.025, "gold": 1100,
            "stats": {"sta": 22, "agi": 14, "int": 24, "hp": 200, "mana": 180,
                      "ap": 86, "sd": 116, "crit": 0.03, "spell_hit": 0.03, "haste": 0.06},
            "wep_skill_type": "mace_1h",
        },
        {
            "armor": "mail", "key": "totem_shield",
            "en": "Barrier", "zh": "图腾战盾", "icon_kind": "shield",
            "equip_slot": "off_hand", "handedness": "off_hand_shield", "weapon_type": "none",
            "block_chance": 0.18, "block_value": 78.0,
            "res": 0.025, "gold": 960,
            "stats": {"armor": 52, "sta": 24, "int": 22, "hp": 280, "mana": 190,
                      "sd": 72, "crit": 0.02, "magic_resist": 0.04},
        },
        # ---- Leather PvP weapons ----
        {
            "armor": "leather", "key": "shanker",
            "en": "Shanker", "zh": "剔骨利刃", "icon_kind": "dagger",
            "equip_slot": "main_hand", "handedness": "one_hand", "weapon_type": "dagger",
            "min_dmg": 168, "max_dmg": 252, "speed": 1.85, "range_bonus": 0.0,
            "res": 0.025, "gold": 1100,
            "stats": {"sta": 20, "agi": 24, "hp": 190, "ap": 102, "crit": 0.035, "hit": 0.03,
                      "crit_damage": 0.15, "melee_haste": 0.07},
            "wep_skill_type": "dagger",
        },
        {
            "armor": "leather", "key": "shiv",
            "en": "Shiv", "zh": "暗影副刃", "icon_kind": "dagger",
            "equip_slot": "off_hand", "handedness": "one_hand", "weapon_type": "dagger",
            "min_dmg": 152, "max_dmg": 228, "speed": 1.75, "range_bonus": 0.0,
            "res": 0.025, "gold": 980,
            "stats": {"sta": 18, "agi": 22, "hp": 175, "ap": 92, "crit": 0.03, "hit": 0.025,
                      "crit_damage": 0.14, "melee_haste": 0.07},
            "wep_skill_type": "dagger",
        },
        {
            "armor": "leather", "key": "wildstaff",
            "en": "Maul Staff", "zh": "野性战杖", "icon_kind": "staff",
            "equip_slot": "main_hand", "handedness": "two_hand", "weapon_type": "staff",
            "min_dmg": 325, "max_dmg": 488, "speed": 3.30, "range_bonus": 0.0,
            "res": 0.045, "gold": 1450,
            "stats": {"sta": 36, "agi": 28, "int": 32, "spi": 18, "hp": 340, "mana": 280,
                      "ap": 150, "sd": 168, "crit": 0.045, "hit": 0.035, "spell_hit": 0.04,
                      "crit_damage": 0.22, "haste": 0.10},
            "wep_skill_type": "staff",
        },
        # ---- Cloth PvP weapons ----
        {
            "armor": "cloth", "key": "warstaff",
            "en": "War Staff", "zh": "战争法杖", "icon_kind": "staff",
            "equip_slot": "main_hand", "handedness": "two_hand", "weapon_type": "staff",
            "min_dmg": 78, "max_dmg": 118, "speed": 2.90, "range_bonus": 0.0,
            "res": 0.045, "gold": 1450,
            "stats": {"sta": 36, "int": 40, "spi": 24, "hp": 340, "mana": 340,
                      "sd": 198, "crit": 0.05, "spell_hit": 0.05, "crit_damage": 0.24, "spell_haste": 0.14},
            "wep_skill_type": "staff",
        },
        {
            "armor": "cloth", "key": "spellblade",
            "en": "Spellblade", "zh": "法术战刃", "icon_kind": "dagger",
            "equip_slot": "main_hand", "handedness": "one_hand", "weapon_type": "dagger",
            "min_dmg": 62, "max_dmg": 94, "speed": 2.00, "range_bonus": 0.0,
            "res": 0.025, "gold": 1100,
            "stats": {"sta": 22, "int": 24, "hp": 200, "mana": 190,
                      "sd": 124, "crit": 0.03, "spell_hit": 0.03, "crit_damage": 0.14, "spell_haste": 0.08},
            "wep_skill_type": "dagger",
        },
        {
            "armor": "cloth", "key": "grimoire",
            "en": "Endgame Grimoire", "zh": "角斗士战典", "icon_kind": "tome",
            "equip_slot": "off_hand", "handedness": "none", "weapon_type": "none",
            "res": 0.025, "gold": 960,
            "stats": {"sta": 20, "int": 22, "spi": 16, "hp": 180, "mana": 220,
                      "sd": 92, "crit": 0.025, "spell_hit": 0.025, "crit_damage": 0.10, "spell_haste": 0.07},
        },
    ]

    result = []
    for w in raw:
        item_id = f"item.pvp.{tier_key}_{w['key']}"
        set_id = f"set.pvp.{tier_key}_{w['armor']}"
        name_key = f"str.item.pvp.{tier_key}_{w['key']}"
        zh_name = f"{tc['zh_prefix']}{w['zh']}（{tc['zh_tier']}）"
        en_name = f"{tc['en_prefix']} {w['en']} ({tc['en_tier']})"

        fields = {
            "bind_type": "bop",
            "name_key": name_key,
            "rarity": rarity,
            "item_level": ilvl,
            "equip_slot": w["equip_slot"],
            "set_id": set_id,
            "gold_cost": int(round(w["gold"] * gm)),
            "rune_sockets": tc["weapon_sockets"],
        }
        if w["handedness"] != "none":
            fields["weapon_handedness"] = w["handedness"]
        if w["weapon_type"] != "none":
            fields["weapon_type"] = w["weapon_type"]
            fields["weapon_min_dmg"] = int(round(w["min_dmg"] * (1.0 + (sc - 1.0) * 0.88)))
            fields["weapon_max_dmg"] = int(round(w["max_dmg"] * (1.0 + (sc - 1.0) * 0.88)))
            fields["weapon_attack_speed"] = w["speed"]
            if w.get("range_bonus", 0.0) > 0.0:
                fields["weapon_range_bonus"] = w["range_bonus"]
        if w.get("block_chance", 0.0) > 0.0:
            fields["block_chance"] = round(w["block_chance"] + (0.03 if tier_key == "merciless" else 0.0), 3)
            fields["block_value"] = float(round(w["block_value"] * sc))
        if w.get("wep_skill_type"):
            fields["bonus_weapon_skill_type"] = w["wep_skill_type"]
            fields["bonus_weapon_skill"] = ws

        # Scale stats
        for sk, sv in w["stats"].items():
            mult = sc if sk not in PCT_KEYS else (1.0 + (sc - 1.0) * 0.72)
            fields[FIELD_MAP[sk]] = tune(sk, sv * mult)

        # Resilience (T4: 4.5% 2H / 2.5% 1H+OH; T5: 6.0% 2H / 3.5% 1H+OH)
        res_val = w["res"] * (1.3333 if (tier_key == "merciless" and w["res"] >= 0.04) else (1.40 if tier_key == "merciless" else 1.0))
        fields["bonus_resilience"] = tune("resilience", res_val)

        result.append({
            "id": item_id,
            "armor": w["armor"],
            "icon_kind": w["icon_kind"],
            "tier_key": tier_key,
            "en": en_name,
            "zh": zh_name,
            "obj": {"id": item_id, "kind": "item", "base_id": "", "readonly": True, "fields": fields},
        })
    return result


def build_pvp_pack_entries():
    objects = []
    en_strings = {}
    zh_strings = {}
    icon_specs = []  # (item_id, slot_or_icon_kind, armor, rarity, tier_key)
    set_specs = []   # (set_id, zh_name, tier_key, armor)

    for tier_key, tc in PVP_TIERS.items():
        sc = tc["stat_scale"]
        rsc = tc["piece_res_scale"]
        sres2, sres4, sres6 = tc["set_res"]

        for armor, ad in ARMOR_DEFS.items():
            set_id = f"set.pvp.{tier_key}_{armor}"
            set_name_key = f"str.set.pvp.{tier_key}_{armor}"
            en_set = f"{tc['en_prefix']} {ad['en_armor']} {ad['en_set_noun']} ({tc['en_tier']})"
            zh_set = f"{tc['zh_tier']} {tc['zh_prefix']}{ad['zh_set_noun']}"
            en_strings[set_name_key] = en_set
            zh_strings[set_name_key] = zh_set
            set_specs.append((set_id, zh_set, tier_key, armor))

            sfields = {"name_key": set_name_key}
            for pieces, bonus_map in ad["set_bonus_t4"].items():
                for sk, sv in bonus_map.items():
                    mult = sc if sk not in PCT_KEYS else (1.0 + (sc - 1.0) * 0.72)
                    sfields[f"pieces_{pieces}_{sk}"] = tune(sk, sv * mult)
            sfields["pieces_2_resilience"] = sres2
            sfields["pieces_4_resilience"] = sres4
            sfields["pieces_6_resilience"] = sres6
            objects.append({"id": set_id, "kind": "set", "base_id": "", "readonly": True, "fields": sfields})

            slot_en = CLOTH_SLOT_EN if armor == "cloth" else SLOT_EN
            slot_zh = CLOTH_SLOT_ZH if armor == "cloth" else SLOT_ZH
            for slot_key, suffix, slot_mult, base_res, base_gold in ARMOR_SLOTS:
                item_id = f"item.pvp.{tier_key}_{armor}_{suffix}"
                name_key = f"str.item.pvp.{tier_key}_{armor}_{suffix}"
                en_strings[name_key] = f"{tc['en_prefix']} {ad['en_armor']} {slot_en[slot_key]} ({tc['en_tier']})"
                zh_strings[name_key] = f"{tc['zh_prefix']}{ad['zh_armor']}{slot_zh[slot_key]}（{tc['zh_tier']}）"

                fields = {
                    "bind_type": "bop",
                    "name_key": name_key,
                    "rarity": tc["rarity"],
                    "item_level": tc["ilvl"],
                    "equip_slot": slot_key,
                    "armor_class": armor,
                    "set_id": set_id,
                    "gold_cost": int(round(base_gold * tc["gold_mult"])),
                    "rune_sockets": tc["sockets"][slot_key],
                }
                for sk, sv in ad["base_head"].items():
                    mult = (slot_mult * sc) if sk not in PCT_KEYS else (slot_mult * (1.0 + (sc - 1.0) * 0.75))
                    fields[FIELD_MAP[sk]] = tune(sk, sv * mult)
                fields["bonus_resilience"] = tune("resilience", base_res * rsc)

                objects.append({"id": item_id, "kind": "item", "base_id": "", "readonly": True, "fields": fields})
                icon_specs.append((item_id, slot_key, armor, tc["rarity"], tier_key))

        for w in build_weapons_for_tier(tier_key):
            objects.append(w["obj"])
            nk = w["obj"]["fields"]["name_key"]
            en_strings[nk] = w["en"]
            zh_strings[nk] = w["zh"]
            icon_specs.append((w["id"], w["icon_kind"], w["armor"], tc["rarity"], tier_key))

    return objects, en_strings, zh_strings, icon_specs, set_specs


# ---------------------------------------------------------------------------
# Icon Generation & WMAP Packing
# ---------------------------------------------------------------------------

PVP_PALETTES = {
    # T4 Gladiator: Crimson & Burnished Gold arena war-plate aesthetic
    ("gladiator", "plate"):   ((142, 34, 30),  (244, 194, 76),  (255, 138, 66)),
    ("gladiator", "mail"):    ((118, 42, 34),  (236, 178, 68),  (255, 210, 112)),
    ("gladiator", "leather"): ((74, 24, 28),   (222, 166, 64),  (248, 92, 68)),
    ("gladiator", "cloth"):   ((126, 28, 42),  (246, 202, 92),  (255, 162, 112)),
    # T5 Merciless Gladiator: Obsidian Violet & Astral Gold ruthless arena aesthetic
    ("merciless", "plate"):   ((68, 32, 116),  (242, 188, 72),  (196, 118, 255)),
    ("merciless", "mail"):    ((56, 36, 108),  (214, 168, 255), (255, 204, 96)),
    ("merciless", "leather"): ((46, 22, 74),   (226, 174, 72),  (216, 92, 255)),
    ("merciless", "cloth"):   ((78, 26, 128),  (246, 204, 98),  (164, 232, 255)),
}

RARITY_HEX = {
    "legendary": "#ff9e24",
    "mythic": "#e048ff",
}


def draw_dagger_icon(d, pal):
    cm, ct, ca = pal
    # Sleek curved assassin/gladiator PvP dagger diagonally placed
    d.polygon([
        (S * 0.78, S * 0.14), (S * 0.85, S * 0.18), (S * 0.56, S * 0.54),
        (S * 0.44, S * 0.46), (S * 0.70, S * 0.18)
    ], fill=(215, 224, 242), outline=(28, 20, 36), width=9)
    d.line([(S * 0.79, S * 0.18), (S * 0.50, S * 0.50)], fill=ca, width=10)
    # Curved guard
    d.polygon([
        (S * 0.34, S * 0.42), (S * 0.62, S * 0.64),
        (S * 0.56, S * 0.70), (S * 0.28, S * 0.48)
    ], fill=ct, outline=(42, 24, 16), width=7)
    # Grip + pommel gem
    d.line([(S * 0.44, S * 0.58), (S * 0.24, S * 0.78)], fill=(68, 36, 26), width=28)
    d.line([(S * 0.44, S * 0.58), (S * 0.24, S * 0.78)], fill=cm, width=14)
    d.polygon(regular_poly(S * 0.21, S * 0.81, S * 0.065, 6, math.pi / 6), fill=ct, outline=(40, 22, 16), width=5)
    d.polygon(regular_poly(S * 0.46, S * 0.55, S * 0.045, 4, math.pi / 4), fill=ca)


def draw_bow_icon(d, pal):
    cm, ct, ca = pal
    # Recurve war-bow arc + glowing taut bowstring + energy arrow
    d.arc([S * 0.14, S * 0.10, S * 0.78, S * 0.90], 290, 70, fill=cm, width=36)
    d.arc([S * 0.16, S * 0.12, S * 0.76, S * 0.88], 295, 65, fill=ct, width=14)
    # Bowstring
    d.line([(S * 0.56, S * 0.14), (S * 0.28, S * 0.50)], fill=(235, 240, 250), width=7)
    d.line([(S * 0.28, S * 0.50), (S * 0.56, S * 0.86)], fill=(235, 240, 250), width=7)
    # Arrow shaft + head + fletching
    d.line([(S * 0.24, S * 0.50), (S * 0.84, S * 0.50)], fill=ct, width=16)
    d.line([(S * 0.26, S * 0.50), (S * 0.80, S * 0.50)], fill=ca, width=7)
    d.polygon([(S * 0.90, S * 0.50), (S * 0.74, S * 0.41), (S * 0.78, S * 0.50), (S * 0.74, S * 0.59)],
              fill=ca, outline=(255, 250, 220), width=4)
    d.polygon([(S * 0.22, S * 0.50), (S * 0.34, S * 0.42), (S * 0.31, S * 0.50), (S * 0.34, S * 0.58)],
              fill=cm, outline=ct, width=4)


def render_pvp_item_icon(slot_or_kind: str, armor: str, rarity: str, tier_key: str) -> Image.Image:
    pal = PVP_PALETTES[(tier_key, armor)]
    c = make_canvas(rarity)
    lay = rgba_layer()
    d = ImageDraw.Draw(lay)
    if slot_or_kind in ("head", "shoulder", "chest", "hands", "legs", "feet"):
        _draw_slot_item(d, slot_or_kind, armor, pal)
    elif slot_or_kind == "sword_2h":
        draw_sword_rune(d, pal)
    elif slot_or_kind == "sword_1h":
        draw_sword(d, pal, False, pal[2])
    elif slot_or_kind == "shield":
        draw_shield_icon(d, pal)
    elif slot_or_kind == "bow":
        draw_bow_icon(d, pal)
    elif slot_or_kind == "mace_1h":
        draw_mace_or_wand(d, pal, False)
    elif slot_or_kind == "dagger":
        draw_dagger_icon(d, pal)
    elif slot_or_kind == "staff":
        draw_staff_icon(d, pal)
    elif slot_or_kind == "tome":
        draw_tome_icon(d, pal)
    else:
        _draw_slot_item(d, "trinket", armor, pal)

    # Small corner PvP crossed-swords crest badge for instant visual distinction
    cx, cy = S * 0.83, S * 0.17
    badge_bg = (156, 28, 28, 235) if tier_key == "gladiator" else (112, 34, 166, 235)
    d.ellipse([cx - S * 0.11, cy - S * 0.11, cx + S * 0.11, cy + S * 0.11],
              fill=badge_bg, outline=pal[1], width=7)
    d.line([(cx - S * 0.055, cy + S * 0.055), (cx + S * 0.055, cy - S * 0.055)], fill=(255, 246, 210), width=7)
    d.line([(cx - S * 0.055, cy - S * 0.055), (cx + S * 0.055, cy + S * 0.055)], fill=(255, 246, 210), width=7)

    c = Image.alpha_composite(c, lay)
    border = RARITY_COLORS.get(rarity, (255, 160, 40))
    return draw_bevel_frame(c, border, gem=pal[2])


def patch_schema_and_pack():
    objects, en_strings, zh_strings, icon_specs, set_specs = build_pvp_pack_entries()

    # 1. Patch schemas/wow_content_pack.json (idempotent update/append)
    data = json.loads(PACK.read_text(encoding="utf-8"))
    by_id = {o["id"]: idx for idx, o in enumerate(data["objects"])}
    added_obj = 0
    updated_obj = 0
    for obj in objects:
        oid = obj["id"]
        if oid in by_id:
            data["objects"][by_id[oid]] = obj
            updated_obj += 1
        else:
            by_id[oid] = len(data["objects"])
            data["objects"].append(obj)
            added_obj += 1

    for locale, mapping in (("en-US", en_strings), ("zh-CN", zh_strings)):
        table = data["strings"][locale]
        for k, v in mapping.items():
            table[k] = v

    PACK.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"[OK] schemas/wow_content_pack.json: +{added_obj} added, {updated_obj} updated ({len(en_strings)} strings)")

    # 2. Generate 72 item icons + 8 set emblems & pack into wce_hd_art.wmap
    for sid, _, tier_key, armor in set_specs:
        SET_PALETTES[sid.split(".")[-1]] = PVP_PALETTES[(tier_key, armor)]

    existing = read_wmap(WMAP_PATH, verify=False)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    ui = cat.setdefault("ui", {})
    icons_items = dict(ui.get("icons_items", {}))
    icons_sets = dict(ui.get("icons_sets", {}))
    protos = cat.setdefault("prototypes", {})

    creg = json.loads(existing["ui/class_art_registry.json"].decode("utf-8"))
    creg_items = creg.setdefault("items", {})
    obj_by_id = {o["id"]: o for o in objects}

    for iid, slot_or_kind, armor, rarity, tier_key in icon_specs:
        stem = iid.rsplit(".", 1)[-1]
        rel = f"ui/icons/wow_items/{stem}.png"
        im = render_pvp_item_icon(slot_or_kind, armor, rarity, tier_key)
        im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
        disk_path = ASSETS / rel
        disk_path.parent.mkdir(parents=True, exist_ok=True)
        im256.save(disk_path, format="PNG", optimize=True)
        buf = io.BytesIO()
        im256.save(buf, format="PNG", optimize=True)
        builder.add_file(rel, buf.getvalue())
        icons_items[iid] = rel
        protos[iid] = dict(protos.get(iid, {}), icon=rel)
        f = obj_by_id[iid]["fields"]
        creg_items[iid] = {
            "icon": rel,
            "icon_full": rel,
            "rarity": rarity,
            "rarity_border_hex": RARITY_HEX.get(rarity, "#ff9e24"),
            "equip_slot": f.get("equip_slot", "none"),
            "armor_class": f.get("armor_class", ""),
            "set_id": f.get("set_id", ""),
            "name_key": f.get("name_key", ""),
            "name_zh": zh_strings.get(f.get("name_key", ""), iid),
            "item_level": f.get("item_level", 94),
        }

    for sid, zh_name, tier_key, armor in set_specs:
        stem = sid.split(".")[-1]
        rel = f"ui/icons/sets/{stem}.png"
        im = draw_set_emblem(sid, zh_name)
        im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
        disk_path = ASSETS / rel
        disk_path.parent.mkdir(parents=True, exist_ok=True)
        im256.save(disk_path, format="PNG", optimize=True)
        buf = io.BytesIO()
        im256.save(buf, format="PNG", optimize=True)
        builder.add_file(rel, buf.getvalue())
        icons_sets[sid] = rel
        protos[sid] = dict(protos.get(sid, {}), icon=rel)

    ui["icons_items"] = dict(sorted(icons_items.items()))
    ui["icons_sets"] = dict(sorted(icons_sets.items()))
    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file("ui/class_art_registry.json", creg_bytes)
    (ASSETS / "ui/class_art_registry.json").write_bytes(creg_bytes)

    # [HQ master guard] Override procedural item/set placeholder bytes with HQ masters when present.
    hq_root = ASSETS / "art_hq_icons"
    if hq_root.exists():
        for _rel in list(builder.entries.keys()):
            if _rel.startswith("ui/icons/wow_items/") or _rel.startswith("ui/icons/sets/"):
                _hq_p = hq_root / _rel
                if _hq_p.exists():
                    _hq_bytes = _hq_p.read_bytes()
                    builder.add_file(_rel, _hq_bytes)
                    _disk_p = ASSETS / _rel
                    _disk_p.parent.mkdir(parents=True, exist_ok=True)
                    _disk_p.write_bytes(_hq_bytes)

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(WMAP_PATH)
    print(f"[OK] Packed {len(icon_specs)} PvP item icons + {len(set_specs)} PvP set emblems into {info['path']} "
          f"({info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB)")

    dm_path = ASSETS / "asset_manifest.json"
    if dm_path.exists():
        dm = json.loads(dm_path.read_text(encoding="utf-8"))

        def pref(o):
            if isinstance(o, dict):
                return {k: pref(v) for k, v in o.items()}
            if isinstance(o, list):
                return [pref(v) for v in o]
            if isinstance(o, str) and o.split("/", 1)[0] in ("models", "textures", "ui", "previews", "audio"):
                return "assets/" + o
            return o

        dm["art_catalog"] = pref(cat)
        dsha = dm.setdefault("sha256", {})
        for rel, h in sha_table.items():
            dsha[f"assets/{rel}"] = h
        dm_path.write_text(json.dumps(dm, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"[OK] Synced asset_manifest.json ({len(dsha)} sha256 entries)")


if __name__ == "__main__":
    patch_schema_and_pack()
