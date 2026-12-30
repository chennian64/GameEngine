"""Update schemas/wow_content_pack.json to bind signature Boss models and skills, and add 5 new raid bosses
with 32 boss-exclusive abilities. Also update SimWorld.cpp BossCaster AI to cast ability_list skills.
"""
from __future__ import annotations

import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from generate_boss_2d_vfx import NEW_BOSS_SKILLS
from generate_bosses import BOSS_INFO

BOSS_MODEL_KIND = {
    "unit.wow.ragnaros": "ragnaros",
    "unit.wow.lich_king": "lich_king",
    "unit.wow.illidan": "illidan",
    "unit.boss.kelthuzad": "kelthuzad",
    "unit.boss.kiljaeden": "kiljaeden",
    "unit.boss.archimonde": "archimonde",
    "unit.boss.nefarian": "nefarian",
    "unit.boss.tichondrius": "tichondrius",
}

EXISTING_BOSS_ABILITIES = {
    "unit.wow.ragnaros": [
        "ability.boss.sulfuras_slam", "ability.boss.living_bomb",
        "ability.boss.lava_surge", "ability.boss.molten_cataclysm",
    ],
    "unit.wow.lich_king": [
        "ability.boss.frostmourne_reap", "ability.boss.death_and_decay",
        "ability.boss.chains_of_ice", "ability.boss.remorseless_winter",
    ],
    "unit.wow.illidan": [
        "ability.boss.shear_strike", "ability.boss.flame_crash",
        "ability.boss.eye_beam", "ability.boss.metamorphosis",
    ],
}

NEW_BOSS_UNITS = [
    {
        "id": "unit.boss.kelthuzad", "key": "kelthuzad", "name_zh": "大巫妖克尔苏加德（纳克萨玛斯首领）",
        "name_en": "Kel'Thuzad (Naxxramas Raid Boss)", "color_hex": "#7dd3fc", "scale": 1.85,
        "max_hp": 3000.0, "armor": 15.0, "attack_damage": 90.0, "attack_range": 6.5, "move_speed": 3.5,
        "projectile_speed": 20.0, "ability_list": [
            "ability.boss.frost_bolt_volley", "ability.boss.shadow_fissure",
            "ability.boss.frost_armor_nova", "ability.boss.lich_king_wrath",
        ],
    },
    {
        "id": "unit.boss.kiljaeden", "key": "kiljaeden", "name_zh": "欺诈者基尔加丹（太阳之井首领）",
        "name_en": "Kil'jaeden the Deceiver (Sunwell Boss)", "color_hex": "#f87171", "scale": 2.05,
        "max_hp": 3400.0, "armor": 17.0, "attack_damage": 94.0, "attack_range": 6.5, "move_speed": 3.6,
        "projectile_speed": 21.0, "ability_list": [
            "ability.boss.fel_fireball", "ability.boss.flame_hand",
            "ability.boss.deceivers_ruse", "ability.boss.armageddon",
        ],
    },
    {
        "id": "unit.boss.archimonde", "key": "archimonde", "name_zh": "污染者阿克蒙德（海加尔山首领）",
        "name_en": "Archimonde the Defiler (Hyjal Boss)", "color_hex": "#86efac", "scale": 2.1,
        "max_hp": 3600.0, "armor": 19.0, "attack_damage": 102.0, "attack_range": 3.2, "move_speed": 3.7,
        "projectile_speed": 0.0, "ability_list": [
            "ability.boss.shadow_charge_bolt", "ability.boss.unholy_frenzy",
            "ability.boss.doom_guard_rain", "ability.boss.sargeras_wrath",
        ],
    },
    {
        "id": "unit.boss.nefarian", "key": "nefarian", "name_zh": "黑龙王子奈法利安（黑翼之巢首领）",
        "name_en": "Nefarian (Blackwing Lair Boss)", "color_hex": "#fb923c", "scale": 2.05,
        "max_hp": 3200.0, "armor": 18.0, "attack_damage": 96.0, "attack_range": 3.4, "move_speed": 3.8,
        "projectile_speed": 0.0, "ability_list": [
            "ability.boss.shadow_flame_breath", "ability.boss.class_call",
            "ability.boss.black_dragon_tail", "ability.boss.corrupted_inferno",
        ],
    },
    {
        "id": "unit.boss.tichondrius", "key": "tichondrius", "name_zh": "恐惧魔王提克迪奥斯（天灾首领）",
        "name_en": "Tichondrius the Dreadlord (Legion Boss)", "color_hex": "#c084fc", "scale": 1.95,
        "max_hp": 2900.0, "armor": 16.0, "attack_damage": 92.0, "attack_range": 3.2, "move_speed": 4.0,
        "projectile_speed": 0.0, "ability_list": [
            "ability.boss.carrion_swarm_skill", "ability.boss.vampiric_touch_boss",
            "ability.boss.dark_slumber", "ability.boss.nathrezim_apocalypse",
        ],
    },
]


def fmt_val(v):
    return json.dumps(v, ensure_ascii=False)


def main():
    p = ROOT / "schemas/wow_content_pack.json"
    raw = p.read_text(encoding="utf-8")
    data = json.loads(raw)

    existing_ids = {o["id"] for o in data["objects"]}
    existing_abilities = {o["id"]: o for o in data["objects"] if o["kind"] == "ability"}
    # Add frostbolt & death_coil vfx fallback check: they already point to frostbolt/death_coil which now have sheets.

    # Map boss id -> 4 skill ids for building ability_list
    skills_by_boss = {}
    for s in NEW_BOSS_SKILLS:
        skills_by_boss.setdefault(s[0], []).append(s)

    for boss_key, slist in skills_by_boss.items():
        for s in slist:
            (bid, suffix, hotkey, name_zh, name_en, target_type, spell_effect, school, vfx_kind,
             _motif, _inner, _outer, dmg, mana, cd, aoe_r, cast_range, extra) = s
            ab_id = f"ability.boss.{suffix}"
            str_key = f"str.ab.boss.{suffix}"
            # Ensure buff/spell branch semantics are correct in executeAbilityPayload:
            # - Pure ally/self buff skills must use target_type="self_buff" and spell_effect="self_buff" so buff lands on allies/self, not enemies.
            fields = {
                "name_key": str_key,
                "target_type": target_type,
                "spell_effect": spell_effect,
                "damage_school": school,
                "vfx_kind": vfx_kind,
                "hotkey": hotkey,
                "max_level": 4,
                "mana_cost": mana,
                "cooldown": cd,
                "cast_range": cast_range,
                "aoe_radius": aoe_r,
                "sfx_cast": "sfx.spell",
            }
            if any(v != 0 for v in dmg):
                fields["damage"] = dmg
            fields.update(extra)
            # Specific branch adjustments for our boss skills:
            if suffix in ("unholy_frenzy", "metamorphosis"):
                # Buff caster and nearby allies (self_buff branch)
                fields["target_type"] = "self_buff"
                fields["spell_effect"] = "self_buff"
                if not fields.get("apply_buff"):
                    fields["apply_buff"] = "buff.wow.avenging"
                    fields["buff_duration"] = 10.0
            elif suffix == "deceivers_ruse":
                # Blink toward target point (handled with target coordinates by Boss AI)
                fields["target_type"] = "point_aoe"
                fields["spell_effect"] = "blink"
            elif suffix == "dark_slumber":
                fields["buff_duration"] = 4.0

            if ab_id not in existing_ids:
                data["objects"].append({"id": ab_id, "kind": "ability", "base_id": "", "readonly": True, "fields": fields})
                existing_ids.add(ab_id)
            # Strings
            data["strings"]["zh-CN"][str_key] = name_zh
            data["strings"]["en-US"][str_key] = name_en

    # Update existing 3 raid bosses: bind model_kind, ability_list, default_ability (keep base stats untouched for scaling tests)
    for o in data["objects"]:
        if o["id"] in EXISTING_BOSS_ABILITIES:
            o["fields"]["model_kind"] = BOSS_MODEL_KIND[o["id"]]
            o["fields"]["ability_list"] = ", ".join(EXISTING_BOSS_ABILITIES[o["id"]])
            o["fields"]["default_ability"] = EXISTING_BOSS_ABILITIES[o["id"]][0]
            # Give bosses sufficient mana to cast signature skills repeatedly
            o["fields"]["max_mana"] = 900.0
            o["fields"]["mana_regen"] = 14.0

    # Add 5 new raid bosses
    for spec in NEW_BOSS_UNITS:
        unit_id = spec["id"]
        ab_list = spec["ability_list"]
        fields = {
            "name_key": f"str.unit.boss_{spec['key']}",
            "model_kind": BOSS_MODEL_KIND[unit_id],
            "scale": spec["scale"],
            "color_hex": spec["color_hex"],
            "max_hp": spec["max_hp"],
            "max_mana": 900.0,
            "mana_regen": 14.0,
            "move_speed": spec["move_speed"],
            "collision_radius": 0.95,
            "mass": 8.0,
            "armor": spec["armor"],
            "armor_type": "heavy",
            "magic_resist": 0.25,
            "damage_type": "chaos",
            "attack_damage": spec["attack_damage"],
            "attack_range": spec["attack_range"],
            "attack_cooldown": 1.05,
            "acquire_range": 11.0,
            "projectile_speed": spec["projectile_speed"],
            "ai_profile": "boss_caster",
            "leash_range": 14.0,
            "bounty_gold": 380,
            "bounty_exp": 500,
            "loot_table": "loot.wow.raid_boss",
            "default_ability": ab_list[0],
            "ability_list": ", ".join(ab_list),
        }
        if unit_id not in existing_ids:
            data["objects"].append({"id": unit_id, "kind": "unit", "base_id": "unit.base.boss_warlord", "readonly": True, "fields": fields})
            existing_ids.add(unit_id)
        data["strings"]["zh-CN"][fields["name_key"]] = spec["name_zh"]
        data["strings"]["en-US"][fields["name_key"]] = spec["name_en"]

    # Serialize preserving the exact house style of wow_content_pack.json
    # Keep strings dict in standard multi-line format, then objects in the 4-line compact style
    lines = []
    lines.append("{")
    lines.append('  "strings": {')
    for locale in ("en-US", "zh-CN"):
        s_dict = data["strings"][locale]
        keys = list(s_dict.keys())
        lines.append(f'    "{locale}": {{')
        for i, k in enumerate(keys):
            comma = "," if i + 1 < len(keys) else ""
            lines.append(f'      "{k}": {json.dumps(s_dict[k], ensure_ascii=False)}{comma}')
        lines.append("    }" + ("," if locale != "zh-CN" else ""))
    lines.append("  },")
    lines.append('  "objects": [')
    objs = data["objects"]
    for i, o in enumerate(objs):
        comma = "," if i + 1 < len(objs) else ""
        lines.append("    {")
        lines.append(f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, "base_id": {json.dumps(o.get("base_id", ""))}, "readonly": true,')
        f_items = ", ".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in o["fields"].items())
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.append("  ]")
    lines.append("}")
    text = "\n".join(lines) + "\n"
    p.write_text(text, encoding="utf-8")
    # Validate roundtrip
    d2 = json.loads(text)
    boss_cnt = sum(1 for o in d2["objects"] if o["id"] in BOSS_MODEL_KIND)
    print(f"[OK] wow_content_pack.json updated: {len(d2['objects'])} objects, {boss_cnt} bound Boss units")

    # Write standalone boss schema registration file summary for art pack manifest
    boss_reg = {}
    for boss_key, info in BOSS_INFO.items():
        unit_id = info["unit_id"]
        slist = skills_by_boss[boss_key]
        qwer = {}
        for s in slist:
            hotkey = s[2]
            ab_id = f"ability.boss.{s[1]}"
            qwer[hotkey] = {
                "ability_id": ab_id,
                "label_zh": s[3],
                "icon": f"ui/icons/wow_skills/{s[1]}.png",
                "vfx_kind": s[8],
            }
        boss_reg[boss_key] = {
            "name_zh": info["name_zh"],
            "title_zh": info["title_zh"],
            "unit_id": unit_id,
            "model_kind": boss_key,
            "model_path": f"models/bosses/{boss_key}.glb",
            "portrait": f"ui/portraits/{boss_key}.png",
            "portrait_512": f"ui/portraits/{boss_key}_512.png",
            "icon": f"ui/icons/bosses/{boss_key}.png",
            "accent_hex": "#{:02x}{:02x}{:02x}".format(*info["accent"]),
            "weapon": info["weapon"],
            "loot_table": "loot.wow.raid_boss",
            "skills_qwer": qwer,
        }
    (ROOT / "assets/ui/boss_art_registry.json").write_text(json.dumps({"version": 1, "bosses": boss_reg}, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print("[OK] Wrote assets/ui/boss_art_registry.json")


if __name__ == "__main__":
    main()
