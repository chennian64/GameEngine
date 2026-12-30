#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""Refactor all 30 WoW talent trees to 7 tiers x 3 columns (19 nodes/tree, 570 total)
with strictly single-stat attribute nodes and zero duplicate attributes across T1+T2.

Structure per tree (30 trees = 9 classes x 3 specs + 3 universal branches):
  T1 (0 pts, Lv.1) : [Col0: T1a single-stat]  [Col1: T1b skill-enh]   [Col2: T1c single-stat]
  T2 (5 pts, Lv.4) : [Col0: T2a single-stat]  [Col1: T2b single-stat] [Col2: T2c single-stat]
  T3 (10 pts, Lv.9): [Col0: T3a skill-enh]    [Col1: T3b skill-enh]   [Col2: T3c single-stat]
  T4 (15 pts, Lv.14):[Col0: T4a skill-enh]    [Col1: T4b skill-enh]   [Col2: T4c single-stat]
  T5 (20 pts, Lv.19):[Col0: T5a skill-enh]    [Col1: T5b single-stat] [Col2: T5c single-stat]
  T6 (25 pts, Lv.24):[Col0: T6a skill-enh]    [Col1: T6b single-stat] [Col2: T6c single-stat]
  T7 (30 pts, Lv.29):[Center: T7 keystone pure ability unlock]

Idempotent: safe to re-run at any time.
"""
from __future__ import annotations

import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"
HDART_CPP = ROOT / "src" / "RenderCore" / "src" / "HdArtPack.cpp"

TIER_GATE = {1: 0, 2: 5, 3: 10, 4: 15, 5: 20, 6: 25, 7: 30}
TIER_LEVEL = {1: 1, 2: 4, 3: 9, 4: 14, 5: 19, 6: 24, 7: 29}

STAT_KEYS = (
    "str_per_rank", "agi_per_rank", "int_per_rank", "sta_per_rank", "spi_per_rank",
    "hp_per_rank", "armor_per_rank", "dmg_pct_per_rank", "crit_per_rank",
    "dodge_per_rank", "spell_pwr_per_rank", "attack_power_per_rank",
    "spell_damage_per_rank", "hit_per_rank", "spell_hit_per_rank",
    "spell_haste_per_rank", "melee_haste_per_rank", "ranged_haste_per_rank",
    "haste_per_rank", "weapon_skill_per_rank", "parry_per_rank",
    "block_chance_per_rank", "block_value_per_rank", "heal_pct_per_rank",
    "spell_duration_pct_per_rank", "mp5_per_rank",
)

BRANCH_EN = {
    "冰霜": "Frost", "火焰": "Fire", "神圣": "Holy", "暗影": "Shadow", "武器": "Arms",
    "防护": "Protection", "刺杀": "Assassination", "敏锐": "Subtlety", "痛苦": "Affliction",
    "毁灭": "Destruction", "惩戒": "Retribution", "平衡": "Balance", "恢复": "Restoration",
    "元素": "Elemental", "增强": "Enhancement", "射击": "Marksmanship", "野兽控制": "Beast Mastery",
    "生存": "Survival", "战斗": "Combat", "奥术": "Arcane", "戒律": "Discipline", "狂怒": "Fury",
    "恶魔学识": "Demonology", "野性": "Feral", "坚韧": "Fortitude", "战技": "Prowess", "秘法": "Arcana",
}

CLASS_ORDER = ["mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman", "hunter"]

# 5 role archetypes covering all 30 trees
def resolve_archetype(cls: str, branch: str) -> str:
    if branch in ("坚韧", "防护"):
        return "tank"
    if (cls, branch) in {
        ("priest", "神圣"), ("priest", "戒律"),
        ("paladin", "神圣"), ("druid", "恢复"), ("shaman", "恢复"),
    }:
        return "healer"
    if branch in ("武器", "狂怒", "惩戒", "增强", "战技"):
        return "str_melee"
    if branch in ("刺杀", "敏锐", "战斗", "野性", "射击", "野兽控制", "生存"):
        return "agi_phys"
    return "caster"


# Single-stat allocation per archetype:
# Keys: T1a, T1c, T2a, T2b, T2c, T3c, T4c, T5b, T5c, T6b, T6c
# Invariant: T1a, T1c, T2a, T2b, T2c are 5 PAIRWISE DISTINCT stat fields!
ARCHETYPE_STATS = {
    "caster": {
        "T1a": ("spell_damage_per_rank", 36.0),
        "T1c": ("spell_hit_per_rank",    0.025),
        "T2a": ("int_per_rank",          5.0),
        "T2b": ("crit_per_rank",         0.015),
        "T2c": ("sta_per_rank",          5.0),
        "T3c": ("spell_haste_per_rank",  0.02),
        "T4c": ("spell_pwr_per_rank",    0.04),
        "T5b": ("spell_damage_per_rank", 85.0),
        "T5c": ("spell_duration_pct_per_rank", 0.05),
        "T6b": ("int_per_rank",          9.0),
        "T6c": ("mp5_per_rank",          8.0),
    },
    "healer": {
        "T1a": ("spell_damage_per_rank", 36.0),
        "T1c": ("spi_per_rank",          5.5),
        "T2a": ("int_per_rank",          5.0),
        "T2b": ("sta_per_rank",          5.5),
        "T2c": ("spell_haste_per_rank",  0.02),
        "T3c": ("heal_pct_per_rank",     0.04),
        "T4c": ("spell_duration_pct_per_rank", 0.05),
        "T5b": ("spell_damage_per_rank", 85.0),
        "T5c": ("mp5_per_rank",          8.0),
        "T6b": ("spell_pwr_per_rank",    0.05),
        "T6c": ("hp_per_rank",           120.0),
    },
    "str_melee": {
        "T1a": ("attack_power_per_rank", 32.0),
        "T1c": ("hit_per_rank",          0.025),
        "T2a": ("crit_per_rank",         0.015),
        "T2b": ("str_per_rank",          5.0),
        "T2c": ("sta_per_rank",          5.5),
        "T3c": ("agi_per_rank",          5.0),
        "T4c": ("dmg_pct_per_rank",      0.03),
        "T5b": ("attack_power_per_rank", 78.0),
        "T5c": ("melee_haste_per_rank",  0.02),
        "T6b": ("str_per_rank",          9.0),
        "T6c": ("weapon_skill_per_rank", 3),
    },
    "agi_phys": {
        "T1a": ("attack_power_per_rank", 32.0),
        "T1c": ("hit_per_rank",          0.025),
        "T2a": ("crit_per_rank",         0.015),
        "T2b": ("agi_per_rank",          5.0),
        "T2c": ("sta_per_rank",          5.0),
        "T3c": ("dodge_per_rank",        0.02),
        "T4c": ("dmg_pct_per_rank",      0.03),
        "T5b": ("attack_power_per_rank", 78.0),
        "T5c": ("haste_per_rank",        0.02),
        "T6b": ("agi_per_rank",          9.0),
        "T6c": ("weapon_skill_per_rank", 3),
    },
    "tank": {
        "T1a": ("sta_per_rank",          8.0),
        "T1c": ("hit_per_rank",          0.025),
        "T2a": ("armor_per_rank",        3.0),
        "T2b": ("dodge_per_rank",        0.018),
        "T2c": ("hp_per_rank",           90.0),
        "T3c": ("block_value_per_rank",  20.0),
        "T4c": ("attack_power_per_rank", 55.0),
        "T5b": ("sta_per_rank",          10.0),
        "T5c": ("block_chance_per_rank", 0.02),
        "T6b": ("hp_per_rank",           150.0),
        "T6c": ("parry_per_rank",        0.015),
    },
}

# Crisp Chinese & English titles + verified HD icons (all verified in wce_hd_art.wmap) for new Col2 nodes
COL2_META = {
    ("spell_hit_per_rank", 1):    ("精准施法", "Spell Precision",     "ui/icons/class_skills/mind_blast.png"),
    ("spell_hit_per_rank", 3):    ("法术专注", "Arcane Accuracy",     "ui/icons/class_skills/mind_blast.png"),
    ("spell_hit_per_rank", 6):    ("绝对法命", "True Casting",        "ui/icons/class_skills/dispel_magic.png"),
    ("hit_per_rank", 1):          ("精准打击", "Precision",           "ui/icons/hunter_skills/aimed_shot.png"),
    ("hit_per_rank", 6):          ("百发百中", "Deadeye",             "ui/icons/hunter_skills/multi_shot.png"),
    ("sta_per_rank", 2):          ("坚韧耐力", "Endurance",           "ui/icons/class_skills/battle_roar.png"),
    ("spi_per_rank", 1):          ("冥想回蓝", "Meditation",          "ui/icons/class_skills/evocation.png"),
    ("spi_per_rank", 3):          ("澄澈精神", "Clarity of Spirit",   "ui/icons/class_skills/holy_heal_leaf.png"),
    ("spi_per_rank", 5):          ("丰沛精神", "Overflowing Spirit",  "ui/icons/class_skills/evocation.png"),
    ("crit_per_rank", 2):         ("致命直觉", "Lethality",           "ui/icons/wow_skills/execute.png"),
    ("crit_per_rank", 5):         ("致命专精", "Deadly Precision",    "ui/icons/wow_skills/execute.png"),
    ("crit_per_rank", 6):         ("会心一击", "Cruelty",             "ui/icons/wow_skills/execute.png"),
    ("hp_per_rank", 2):           ("生命涌动", "Vital Surge",         "ui/icons/wow_skills/lay_on_hands.png"),
    ("hp_per_rank", 6):           ("泰坦血脉", "Titan Blood",         "ui/icons/wow_skills/lay_on_hands.png"),
    ("agi_per_rank", 3):          ("灵巧身法", "Nimble Reflex",       "ui/icons/class_skills/shadowstep.png"),
    ("str_per_rank", 3):          ("蛮力压制", "Brute Force",         "ui/icons/wow_skills/wow_bloodlust.png"),
    ("dodge_per_rank", 3):        ("灵动闪避", "Evasion",             "ui/icons/wow_skills/vanish.png"),
    ("armor_per_rank", 4):        ("坚固护甲", "Reinforced Armor",    "ui/icons/wow_skills/wow_shield_wall.png"),
    ("armor_per_rank", 5):        ("铁壁护甲", "Bastion Armor",       "ui/icons/wow_skills/wow_shield_wall.png"),
    ("spell_pwr_per_rank", 4):    ("法能增幅", "Spell Amplification", "ui/icons/class_skills/starfall.png"),
    ("dmg_pct_per_rank", 4):      ("锋芒毕露", "Weapon Mastery",      "ui/icons/wow_skills/mortal_strike.png"),
    ("attack_power_per_rank", 4): ("狂暴攻强", "Battle Might",        "ui/icons/wow_skills/avenging_wings.png"),
    ("spell_haste_per_rank", 2):  ("施法迅捷", "Casting Swiftness",  "ui/icons/class_skills/evocation.png"),
    ("spell_haste_per_rank", 3):  ("奥术急速", "Arcane Haste",       "ui/icons/class_skills/mind_blast.png"),
    ("spell_duration_pct_per_rank", 4): ("延展法术", "Lingering Magic",  "ui/icons/class_skills/dispel_magic.png"),
    ("spell_duration_pct_per_rank", 5): ("持久咒法", "Enduring Spells", "ui/icons/class_skills/starfall.png"),
    ("mp5_per_rank", 5):          ("法力涓流", "Mana Trickle",       "ui/icons/class_skills/evocation.png"),
    ("mp5_per_rank", 6):          ("法力涌流", "Mana Surge",         "ui/icons/class_skills/evocation.png"),
    ("heal_pct_per_rank", 3):     ("治愈之恩", "Healing Grace",      "ui/icons/class_skills/holy_heal_leaf.png"),
    ("melee_haste_per_rank", 5):  ("战斗狂热", "Battle Fervor",      "ui/icons/wow_skills/wow_bloodlust.png"),
    ("haste_per_rank", 5):        ("迅捷身法", "Swift Reflexes",     "ui/icons/class_skills/shadowstep.png"),
    ("weapon_skill_per_rank", 6): ("武器宗师", "Weapon Grandmaster", "ui/icons/wow_skills/mortal_strike.png"),
    ("block_value_per_rank", 3):  ("盾牌专精", "Shield Specialization", "ui/icons/wow_skills/wow_shield_wall.png"),
    ("block_chance_per_rank", 5): ("盾牌壁垒", "Shield Bulwark",     "ui/icons/wow_skills/wow_shield_wall.png"),
    ("parry_per_rank", 6):        ("招架大师", "Parry Mastery",      "ui/icons/wow_skills/avenging_wings.png"),
}


def slugify(text: str) -> str:
    return re.sub(r"[^a-z0-9_]", "", text.lower().replace(" ", "_").replace("-", "_").replace("'", ""))


def compact_dump(data) -> str:
    # Pretty-print with the same layout the schema files are stored in, so re-running
    # the refactor only touches the talent nodes it actually changes.
    return json.dumps(data, ensure_ascii=False, indent=2) + "\n"


def strip_all_stats(fields: dict) -> None:
    for k in STAT_KEYS:
        fields.pop(k, None)


def set_single_stat(fields: dict, stat_key: str, val: float) -> None:
    # Replace the existing stat slot in place so the key order (and therefore the
    # textual schema diff) stays stable when only the stat value/kind changes.
    value = int(val) if stat_key == "weapon_skill_per_rank" else round(float(val), 4)
    out: dict = {}
    placed = False
    for k, v in fields.items():
        if k in STAT_KEYS:
            if not placed:
                out[stat_key] = value
                placed = True
            continue
        out[k] = v
    if not placed:
        out[stat_key] = value
    fields.clear()
    fields.update(out)


def parse_existing_talent_icons() -> dict[str, str]:
    src = HDART_CPP.read_text(encoding="utf-8")
    start = src.index("kTalentIcons = {")
    end = src.index("    };", start)
    return dict(re.findall(r'\{"([^"]+)",\s*"([^"]+)"\}', src[start:end]))


def fmt_block(entries, indent="        ") -> str:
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


def patch_talent_icons(talent_icons: dict[str, str], branch_of: dict[str, str], class_trees_order: list[tuple[str, str]]) -> None:
    src = HDART_CPP.read_text(encoding="utf-8")
    start = src.index("static const std::unordered_map<std::string_view, std::string_view> kTalentIcons = {")
    end = src.index("    };", start) + len("    };")
    groups = []
    for cls, branch in class_trees_order:
        pairs = [(t, p) for t, p in talent_icons.items()
                 if t.startswith(f"talent.{cls}.") and branch_of.get(t) == branch]
        if pairs:
            groups.append((f"{cls} · {branch}", pairs))
    univ = [(t, p) for t, p in talent_icons.items() if t.startswith("talent.base.")]
    if univ:
        groups.append(("Universal Talents", univ))
    body = fmt_block(groups)
    new_src = src[:start] + (
        "static const std::unordered_map<std::string_view, std::string_view> kTalentIcons = {\n"
        + body + "\n    };"
    ) + src[end:]
    HDART_CPP.write_text(new_src, encoding="utf-8")


def process_schema_file(path: Path, is_universal: bool, existing_icons: dict[str, str],
                        new_icons: dict[str, str], branch_of: dict[str, str],
                        trees_order: list[tuple[str, str]]) -> list[dict]:
    data = json.loads(path.read_text(encoding="utf-8"))
    non_talents = [o for o in data["objects"] if o.get("kind") != "talent"]
    raw_talents = [o for o in data["objects"] if o.get("kind") == "talent"]

    # Group base (non-_c3_) talents by (cls, branch) preserving file order
    grouped: dict[tuple[str, str], list[dict]] = {}
    order_keys: list[tuple[str, str]] = []
    for t in raw_talents:
        if "_c3_t" in t["id"]:
            continue
        f = t["fields"]
        key = (f.get("class_restriction", ""), f.get("branch", ""))
        if key not in grouped:
            grouped[key] = []
            order_keys.append(key)
        grouped[key].append(t)

    rebuilt_talents: list[dict] = []
    rebuilt_by_key: dict[tuple[str, str], list[dict]] = {}
    for key in order_keys:
        cls, branch = key
        if not is_universal:
            trees_order.append((cls, branch))
        items = grouped[key]
        by_tier: dict[int, list[dict]] = {}
        for o in items:
            by_tier.setdefault(int(o["fields"]["tier"]), []).append(o)

        for t in range(1, 7):
            assert len(by_tier.get(t, [])) == 2, f"Expected 2 base nodes in {key} T{t}, got {len(by_tier.get(t, []))}"
        assert len(by_tier.get(7, [])) == 1, f"Expected 1 T7 node in {key}"

        t1a, t1b = by_tier[1][0], by_tier[1][1]
        t2a, t2b = by_tier[2][0], by_tier[2][1]
        t3a, t3b = by_tier[3][0], by_tier[3][1]
        t4a, t4b = by_tier[4][0], by_tier[4][1]
        t5a, t5b = by_tier[5][0], by_tier[5][1]
        t6a, t6b = by_tier[6][0], by_tier[6][1]
        t7 = by_tier[7][0]

        arch = resolve_archetype(cls, branch)
        spec = ARCHETYPE_STATS[arch]

        # Enforce clean vertical prereqs on Col0 and Col1
        t1a["fields"].pop("prereq_talent", None)
        t1b["fields"].pop("prereq_talent", None)
        t2a["fields"]["prereq_talent"] = t1a["id"]
        t2b["fields"]["prereq_talent"] = t1b["id"]
        t3a["fields"]["prereq_talent"] = t2a["id"]
        t3b["fields"]["prereq_talent"] = t2b["id"]
        t4a["fields"]["prereq_talent"] = t3a["id"]
        t4b["fields"]["prereq_talent"] = t3b["id"]
        t5a["fields"]["prereq_talent"] = t4a["id"]
        t5b["fields"]["prereq_talent"] = t4b["id"]
        t6a["fields"]["prereq_talent"] = t5a["id"]
        t6b["fields"]["prereq_talent"] = t5b["id"]
        t7["fields"]["prereq_talent"] = t6a["id"]

        # Assign strictly single stat to Col0/Col1 stat nodes; strip all stats from pure skill-enh & T7 nodes
        set_single_stat(t1a["fields"], *spec["T1a"])
        strip_all_stats(t1b["fields"])
        set_single_stat(t2a["fields"], *spec["T2a"])
        set_single_stat(t2b["fields"], *spec["T2b"])
        strip_all_stats(t3a["fields"])
        strip_all_stats(t3b["fields"])
        strip_all_stats(t4a["fields"])
        strip_all_stats(t4b["fields"])
        strip_all_stats(t5a["fields"])
        set_single_stat(t5b["fields"], *spec["T5b"])
        strip_all_stats(t6a["fields"])
        set_single_stat(t6b["fields"], *spec["T6b"])
        strip_all_stats(t7["fields"])

        # Create 6 new Col2 single-stat nodes (T1c..T6c)
        br_slug = slugify(BRANCH_EN[branch])
        id_base = f"talent.{cls}." if cls else "talent.base."
        str_prefix = f"str.tal.{cls}_" if cls else "str.talent."

        col2_nodes: dict[int, dict] = {}
        prev_c2_id = ""
        for tier in range(1, 7):
            slot_key = f"T{tier}c"
            stat_key, stat_val = spec[slot_key]
            zh_name, en_name, icon_path = COL2_META[(stat_key, tier)]
            tid = f"{id_base}{br_slug}_c3_t{tier}"
            nkey = f"{str_prefix}{br_slug}_c3_t{tier}"
            data["strings"]["zh-CN"][nkey] = zh_name
            data["strings"]["en-US"][nkey] = en_name
            fields = {
                "name_key": nkey,
                "branch": branch,
                "tier": tier,
                "max_rank": 3,
                "req_hero_level": TIER_LEVEL[tier],
                "req_branch_points": TIER_GATE[tier],
            }
            if cls:
                fields["class_restriction"] = cls
            if prev_c2_id:
                fields["prereq_talent"] = prev_c2_id
            fields[stat_key] = round(float(stat_val), 4)
            node = {"id": tid, "kind": "talent", "base_id": "", "readonly": True, "fields": fields}
            col2_nodes[tier] = node
            new_icons[tid] = icon_path
            branch_of[tid] = branch
            prev_c2_id = tid

        # Preserve icons for existing 13 nodes
        for old_node in (t1a, t1b, t2a, t2b, t3a, t3b, t4a, t4b, t5a, t5b, t6a, t6b, t7):
            oid = old_node["id"]
            branch_of[oid] = branch
            assert oid in existing_icons, f"Missing existing icon for {oid}"
            new_icons[oid] = existing_icons[oid]

        # Emit strictly ordered [T1a, T1b, T1c, T2a, T2b, T2c, ..., T6a, T6b, T6c, T7]
        tree_ordered = [
            t1a, t1b, col2_nodes[1],
            t2a, t2b, col2_nodes[2],
            t3a, t3b, col2_nodes[3],
            t4a, t4b, col2_nodes[4],
            t5a, t5b, col2_nodes[5],
            t6a, t6b, col2_nodes[6],
            t7,
        ]
        rebuilt_talents.extend(tree_ordered)
        rebuilt_by_key[key] = tree_ordered

    # Emit each rebuilt tree at the original slot of its first node so non-talent
    # objects keep their exact positions in the schema file.
    emitted: set[tuple[str, str]] = set()
    objects_out: list[dict] = []
    for o in data["objects"]:
        if o.get("kind") != "talent":
            objects_out.append(o)
            continue
        f = o["fields"]
        key = (f.get("class_restriction", ""), f.get("branch", ""))
        if key in emitted:
            continue
        emitted.add(key)
        objects_out.extend(rebuilt_by_key[key])
    data["objects"] = objects_out
    path.write_text(compact_dump(data), encoding="utf-8")
    return rebuilt_talents


def audit_talents(all_talents: list[dict], new_icons: dict[str, str]) -> None:
    by_tree: dict[tuple[str, str], list[dict]] = {}
    for t in all_talents:
        f = t["fields"]
        stat_fields = [k for k in STAT_KEYS if float(f.get(k, 0.0)) > 0.0]
        has_enh = bool(f.get("enhance_ability_id"))
        has_unlock = bool(f.get("unlock_ability_id"))
        assert len(stat_fields) <= 1, f"{t['id']} has multiple stats: {stat_fields}"
        if has_enh or has_unlock:
            assert len(stat_fields) == 0, f"{t['id']} mixes skill enh/unlock with stats: {stat_fields}"
        else:
            assert len(stat_fields) == 1, f"{t['id']} has no stat field!"
        assert float(f.get("crit_per_rank", 0.0)) <= 0.025, f"{t['id']} crit_per_rank > 0.025"
        assert t["id"] in new_icons and new_icons[t["id"]], f"{t['id']} missing icon!"
        by_tree.setdefault((f.get("class_restriction", ""), f.get("branch", "")), []).append(t)

    assert len(by_tree) == 30, f"Expected 30 trees, got {len(by_tree)}"
    for key, nodes in by_tree.items():
        assert len(nodes) == 19, f"Tree {key} expected 19 nodes, got {len(nodes)}"
        for tier in range(1, 7):
            cnt = sum(1 for n in nodes if int(n["fields"]["tier"]) == tier)
            assert cnt == 3, f"Tree {key} T{tier} expected 3 nodes, got {cnt}"
        assert sum(1 for n in nodes if int(n["fields"]["tier"]) == 7) == 1
        t12_stats = []
        for n in nodes:
            if int(n["fields"]["tier"]) in (1, 2):
                sfs = [k for k in STAT_KEYS if float(n["fields"].get(k, 0.0)) > 0.0]
                if sfs:
                    t12_stats.append(sfs[0])
        assert len(t12_stats) == 5, f"Tree {key} expected 5 T1+T2 stat nodes, got {len(t12_stats)}"
        assert len(set(t12_stats)) == 5, f"Tree {key} has duplicate T1+T2 stats: {t12_stats}"


def main() -> None:
    existing_icons = parse_existing_talent_icons()
    new_icons: dict[str, str] = {}
    branch_of: dict[str, str] = {}
    class_trees_order: list[tuple[str, str]] = []

    cls_talents = process_schema_file(SCHEMAS / "class_prototypes.json", False,
                                      existing_icons, new_icons, branch_of, class_trees_order)
    uni_talents = process_schema_file(SCHEMAS / "builtin_prototypes.json", True,
                                      existing_icons, new_icons, branch_of, class_trees_order)

    all_talents = cls_talents + uni_talents
    audit_talents(all_talents, new_icons)

    class_trees_order.sort(key=lambda cb: CLASS_ORDER.index(cb[0]))
    patch_talent_icons(new_icons, branch_of, class_trees_order)

    print(f"[OK] Refactored {len(cls_talents)} class talents + {len(uni_talents)} universal talents = {len(all_talents)} total")
    print(f"[OK] Audited all 30 trees: 7 tiers x 3 cols (19 nodes/tree), strictly 1 stat/node, 0 duplicates in T1+T2")
    print(f"[OK] Synced {len(new_icons)} talent icon mappings in HdArtPack.cpp")


if __name__ == "__main__":
    main()
