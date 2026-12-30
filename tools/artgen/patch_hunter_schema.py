"""Bind Hunter class models, pet, item set fields, new equipment and dedicated vfx_kind into schemas/class_prototypes.json.

Preserves test-critical invariants (unit.hero.hunter keeps 6 ability slots, Focus costs 25/30/20 on Q/W/E,
Dragonstalker 2pc active, talent IDs talent.hunter.marksmanship / beast_mastery and prereq chain).
"""
from __future__ import annotations

import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = ROOT / "schemas" / "class_prototypes.json"


def validate_against_schema(data):
    schema = json.loads((ROOT / "schemas/object_schema.json").read_text(encoding="utf-8"))
    allowed_kinds = set(schema["kinds"].keys())
    fields_by_kind = {k: {f["key"] for f in v} for k, v in schema["kinds"].items()}
    ids = {o["id"] for o in data["objects"]}
    for rel in ("schemas/builtin_prototypes.json", "schemas/wow_content_pack.json"):
        ext = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        ids.update(o["id"] for o in ext["objects"])
    errors = []
    for o in data["objects"]:
        kind = o["kind"]
        if kind not in allowed_kinds:
            errors.append(f"{o['id']}: invalid kind {kind}")
            continue
        for k, v in o.get("fields", {}).items():
            if k not in fields_by_kind[kind]:
                errors.append(f"{o['id']}: field {k} not in schema for {kind}")
            if k in ("apply_buff", "summon_proto", "prereq_talent") and v and v not in ids:
                errors.append(f"{o['id']}: broken reference {k}={v}")
    return errors


def main():
    raw = json.loads(SCHEMA.read_text(encoding="utf-8"))
    objs = {o["id"]: o for o in raw["objects"]}

    # 1. Localized strings for new items
    en = raw["strings"]["en-US"]
    zh = raw["strings"]["zh-CN"]
    en.update({
        "str.item.ds_legs": "Dragonstalker's Legguards (Mail)",
        "str.item.ds_boots": "Dragonstalker's Greaves (Mail)",
        "str.item.trollbane_bow": "Trollbane's Nightfall Longbow (2H)",
    })
    zh.update({
        "str.item.ds_legs": "巨龙追猎者腿甲（锁甲）",
        "str.item.ds_boots": "巨龙追猎者战靴（锁甲）",
        "str.item.trollbane_bow": "特洛巴尼夜幕长弓（双手弓）",
    })

    # 2. Model bindings
    objs["unit.hero.hunter"]["fields"]["model_kind"] = "hunter"
    objs["unit.hunter.wolf_pet"]["fields"]["model_kind"] = "hunter_pet"
    objs["unit.hunter.wolf_pet"]["fields"]["scale"] = 0.92

    # 3. Dedicated vfx_kind per hunter ability (keep test-critical costs/cooldowns/slots)
    vfx_updates = {
        "ability.hunter.aimed_shot": "hunter_aimed_shot",
        "ability.hunter.multi_shot": "hunter_multi_shot",
        "ability.hunter.freezing_trap": "hunter_freezing_trap",
        "ability.hunter.call_pet": "hunter_call_pet",
        "ability.hunter.bestial_wrath": "hunter_bestial_wrath",
        "ability.hunter.disengage": "hunter_disengage",
    }
    for ab_id, vk in vfx_updates.items():
        objs[ab_id]["fields"]["vfx_kind"] = vk

    # 4. Fix Dragonstalker set fields to engine-consumed pieces_2_* / pieces_4_* names
    set_fields = objs["set.class.dragonstalker"]["fields"]
    for stale in list(set_fields.keys()):
        if stale.startswith("bonus"):
            del set_fields[stale]
    set_fields.update({
        "pieces_2_hp": 180.0,
        "pieces_2_crit": 0.12,
        "pieces_4_dmg_pct": 0.32,
        "pieces_4_magic_res": 0.18,
    })

    # 5. Complete Dragonstalker 4-piece mail set + optional epic bow
    new_items = [
        {
            "id": "item.class.dragonstalker_legs", "kind": "item", "base_id": "", "readonly": True,
            "fields": {
                "name_key": "str.item.ds_legs", "item_kind": "equipment", "rarity": "epic", "item_level": 68,
                "equip_slot": "legs", "armor_class": "mail", "set_id": "set.class.dragonstalker",
                "bonus_agi": 14.0, "bonus_hp": 145.0, "bonus_armor": 8.0, "bonus_crit": 0.06, "gold_cost": 460,
            },
        },
        {
            "id": "item.class.dragonstalker_boots", "kind": "item", "base_id": "", "readonly": True,
            "fields": {
                "name_key": "str.item.ds_boots", "item_kind": "equipment", "rarity": "epic", "item_level": 68,
                "equip_slot": "feet", "armor_class": "mail", "set_id": "set.class.dragonstalker",
                "bonus_agi": 10.0, "bonus_hp": 110.0, "bonus_armor": 6.0, "bonus_speed_pct": 0.12, "gold_cost": 420,
            },
        },
        {
            "id": "item.class.trollbane_bow", "kind": "item", "base_id": "", "readonly": True,
            "fields": {
                "name_key": "str.item.trollbane_bow", "item_kind": "equipment", "rarity": "epic", "item_level": 72,
                "equip_slot": "main_hand", "weapon_handedness": "two_hand",
                "weapon_min_dmg": 262.0, "weapon_max_dmg": 393.0, "weapon_attack_speed": 3.58,
                "weapon_range_bonus": 3.5, "bonus_agi": 16.0, "bonus_crit": 0.1, "gold_cost": 680, "lumber_cost": 60,
            },
        },
    ]
    for item in new_items:
        if item["id"] in objs:
            objs[item["id"]].update(item)
        else:
            raw["objects"].append(item)

    errs = validate_against_schema(raw)
    assert not errs, f"Schema validation errors: {errs}"
    SCHEMA.write_text(json.dumps(raw, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] class_prototypes.json patched ({len(raw['objects'])} objects, 0 schema errors)")


if __name__ == "__main__":
    main()
