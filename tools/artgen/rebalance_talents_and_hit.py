"""Rebalance all 81 talent prototypes (lower crit/percent stacking, generous AP & Spell Power,
physical hit and spell hit rewards) and add hit/spell-hit to selected weapons, jewelry and sets.

Idempotent: computes bonuses from tier/role archetypes rather than accumulating.
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROTO_DIR = ROOT / "schemas"

BONUSES = {
    "str_per_rank", "agi_per_rank", "int_per_rank", "sta_per_rank", "spi_per_rank",
    "hp_per_rank", "armor_per_rank", "dmg_pct_per_rank", "crit_per_rank",
    "dodge_per_rank", "spell_pwr_per_rank", "attack_power_per_rank",
    "spell_damage_per_rank", "hit_per_rank", "spell_hit_per_rank",
}

# Archetype per talent branch: determines which primary stats to keep and which AP/SP/hit to grant.
CASTER_BRANCHES = {"奥术", "冰霜", "火焰", "神圣", "暗影", "毁灭", "痛苦", "元素", "平衡",
                   "戒律", "恶魔学识", "野性", "秘法"}
HEALER_TANK_BRANCHES = {"坚韧", "恢复", "防护"}
PHYSICAL_BRANCHES = {"战技", "战斗", "武器", "刺杀", "敏锐", "射击", "野兽控制", "惩戒", "增强",
                     "狂怒", "生存"}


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


def rebalance_talent(fields):
    branch = fields.get("branch", "战斗")
    tier = int(fields.get("tier", 1))
    max_rank = int(fields.get("max_rank", 3))
    old = {k: fields.get(k, 0.0) for k in BONUSES}
    new = {}

    # Keep primary attributes, but cap them to modest per-rank values (scaled by tier).
    scale_by_tier = {1: 0.65, 2: 0.65, 3: 0.60, 4: 0.55, 5: 0.55, 6: 0.50, 7: 0.50}[tier]
    for k in ("str_per_rank", "agi_per_rank", "int_per_rank", "sta_per_rank", "spi_per_rank"):
        if old[k] > 0:
            val = round(old[k] * scale_by_tier * 2) / 2
            new[k] = max(1.5, val)

    # Survival hp/armor stay moderate.
    for k in ("hp_per_rank", "armor_per_rank"):
        if old[k] > 0:
            new[k] = round(old[k] * 0.6, 1)

    # Tame dodge to 2%~3% per rank.
    if old["dodge_per_rank"] > 0:
        new["dodge_per_rank"] = round(min(old["dodge_per_rank"] * 0.45, 0.035), 3)

    # Crit: cut from 8%~12% per rank down to 1.5%~2% per rank.
    if old["crit_per_rank"] > 0:
        new["crit_per_rank"] = 0.015 if tier < 3 else 0.02

    # Percent dmg / spell multiplier: cut to 2%~4% per rank.
    if old["dmg_pct_per_rank"] > 0:
        new["dmg_pct_per_rank"] = 0.03 if tier < 3 else 0.04
    if old["spell_pwr_per_rank"] > 0:
        new["spell_pwr_per_rank"] = 0.04 if tier < 3 else 0.05

    # Generous flat Attack Power and Spell Power (法伤) rewards by archetype and tier.
    ap_by_tier = {1: 24.0, 2: 32.0, 3: 48.0, 4: 56.0, 5: 70.0, 6: 84.0, 7: 98.0}
    sp_by_tier = {1: 28.0, 2: 40.0, 3: 60.0, 4: 70.0, 5: 90.0, 6: 110.0, 7: 130.0}

    if branch in CASTER_BRANCHES:
        new["spell_damage_per_rank"] = sp_by_tier[tier]
        # Caster branches also get a small AP secondary on hybrid nodes that had STR/AGI
        if old["str_per_rank"] > 0 or old["agi_per_rank"] > 0:
            new["attack_power_per_rank"] = ap_by_tier[tier] * 0.5
        new["spell_hit_per_rank"] = 0.02 if tier < 3 else 0.025
        # Ensure spell power multiplier isn't the dominant term; boost int slightly for casters
        new.setdefault("int_per_rank", 4.0 if tier < 3 else 6.0)
    elif branch in HEALER_TANK_BRANCHES:
        # Hybrid tanks/healers: moderate AP and SP + hit
        new["attack_power_per_rank"] = ap_by_tier[tier] * 0.75
        new["spell_damage_per_rank"] = sp_by_tier[tier] * 0.75
        new["hit_per_rank"] = 0.015 if tier < 3 else 0.02
        new["spell_hit_per_rank"] = 0.015
    else:
        # Physical DPS (combat/weapons/assassination/ranged)
        new["attack_power_per_rank"] = ap_by_tier[tier]
        # Paladin Ret & Shaman Enh are spell-hybrid melee: also grant SP
        if branch in ("惩戒", "增强"):
            new["spell_damage_per_rank"] = sp_by_tier[tier] * 0.6
        new["hit_per_rank"] = 0.025 if tier < 3 else 0.03

    # Apply cleanly: remove all known bonus keys then write new set
    for k in BONUSES:
        fields.pop(k, None)
    for k, v in new.items():
        fields[k] = round(float(v), 4)


def main():
    for name in ("builtin_prototypes.json", "class_prototypes.json"):
        p = PROTO_DIR / name
        data = json.loads(p.read_text(encoding="utf-8"))
        cnt = 0
        for o in data["objects"]:
            if o.get("kind") == "talent":
                rebalance_talent(o["fields"])
                cnt += 1
        p.write_text(compact_dump(data), encoding="utf-8")
        print(f"[OK] Rebalanced {cnt} talents in {name}")

    # Item physical hit (bonus_hit) and spell hit (bonus_spell_hit) grants
    item_hit = {
        "item.weapon.warglaive_oh": {"bonus_hit": 0.06},
        "item.weapon.warglaive_mh": {"bonus_hit": 0.05},
        "item.base.frost_blade": {"bonus_hit": 0.05, "bonus_spell_hit": 0.04},
        "item.base.greatsword_2h": {"bonus_hit": 0.06},
        "item.weapon.doomhammer": {"bonus_hit": 0.05},
        "item.jewel.ruby_ring": {"bonus_hit": 0.04},
        "item.jewel.topaz_band": {"bonus_hit": 0.04},
        "item.jewel.titan_pauldrons": {"bonus_hit": 0.03},
        "item.jewel.sapphire_amulet": {"bonus_spell_hit": 0.06},
        "item.jewel.mooncloth_mantle": {"bonus_spell_hit": 0.04},
        "item.equip.spirit_pendant": {"bonus_spell_hit": 0.06},
        "item.equip.arcane_signet": {"bonus_spell_hit": 0.04},
        "item.class.druid_staff": {"bonus_spell_hit": 0.05},
        "item.class.mage_staff": {"bonus_spell_hit": 0.05},
        "item.class.priest_staff": {"bonus_spell_hit": 0.05},
        "item.class.guldan_staff": {"bonus_spell_hit": 0.06},
    }
    # Set bonus hit / spell_hit by set identity
    phys_sets = {
        "set.base.crusader", "set.base.frostwolf", "set.class.might", "set.class.bloodfang",
        "set.class.dragonstalker", "set.class.cenarion", "set.class.earthfury", "set.class.druid",
        "set.weapon.warglaives", "set.weapon.doomhammer", "set.equip.wildheart", "set.equip.doomforge",
        "set.wow.dreadnaught", "set.wow.judgement",
    }
    caster_sets = {
        "set.class.archmage", "set.class.oracle", "set.class.nemesis", "set.equip.sunwell",
        "set.wow.netherwind", "set.class.earthfury", "set.class.cenarion",
    }

    for name in ("builtin_prototypes.json", "class_prototypes.json"):
        p = PROTO_DIR / name
        data = json.loads(p.read_text(encoding="utf-8"))
        for o in data["objects"]:
            if o.get("kind") == "item" and o["id"] in item_hit:
                for k, v in item_hit[o["id"]].items():
                    o["fields"][k] = v
            if o.get("kind") == "set":
                sid = o["id"]
                if sid in phys_sets:
                    o["fields"]["pieces_2_hit"] = 0.06
                if sid in caster_sets:
                    o["fields"]["pieces_2_spell_hit"] = 0.06
        p.write_text(compact_dump(data), encoding="utf-8")
    print("[OK] Item and set hit/spell-hit bonuses applied")


if __name__ == "__main__":
    main()
