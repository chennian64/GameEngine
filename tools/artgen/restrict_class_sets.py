"""Bind class-specific gear to its class via item field `class_restriction`.

Covers the 9 class sets (set.class.*), the paladin starter set (set.base.crusader), the existing
WoW T2/T3 sets (judgement/netherwind/dreadnaught) and every tier set added by add_wow_tier_sets.py.
wow_content_pack.json is rewritten as JSON; class_prototypes.json keeps its compact one-field-per
-line layout and is patched textually on the `set_id` token. Idempotent.
"""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"

LOCKED = {
    "set.class.archmage": "mage",
    "set.class.oracle": "priest",
    "set.class.might": "warrior",
    "set.class.bloodfang": "rogue",
    "set.class.nemesis": "warlock",
    "set.class.cenarion": "druid",
    "set.class.earthfury": "shaman",
    "set.class.dragonstalker": "hunter",
    "set.base.crusader": "paladin",
    "set.wow.judgement": "paladin",
    "set.wow.netherwind": "mage",
    "set.wow.dreadnaught": "warrior",
    "set.wow.transcendence": "priest",
    "set.wow.wrath": "warrior",
    "set.wow.bloodfang": "rogue",
    "set.wow.nemesis": "warlock",
    "set.wow.stormrage": "druid",
    "set.wow.ten_storms": "shaman",
    "set.wow.frostfire": "mage",
    "set.wow.faith": "priest",
    "set.wow.bonescythe": "rogue",
    "set.wow.plagueheart": "warlock",
    "set.wow.redemption": "paladin",
    "set.wow.dreamwalker": "druid",
    "set.wow.earthshatterer": "shaman",
    "set.wow.cryptstalker": "hunter",
    "set.wow.aldor": "mage",
    "set.wow.avatar": "priest",
    "set.wow.warbringer": "warrior",
    "set.wow.netherblade": "rogue",
    "set.wow.voidheart": "warlock",
    "set.wow.justicar": "paladin",
    "set.wow.malorne": "druid",
    "set.wow.cyclone": "shaman",
    "set.wow.beastlord": "hunter",
    "set.wow.tirisfal": "mage",
    "set.wow.incarnate": "priest",
    "set.wow.destroyer": "warrior",
    "set.wow.deathmantle": "rogue",
    "set.wow.corruptor": "warlock",
    "set.wow.crystalforge": "paladin",
    "set.wow.nordrassil": "druid",
    "set.wow.cataclysm": "shaman",
    "set.wow.riftstalker": "hunter",
}


def patch_pack(path: Path) -> int:
    data = json.loads(path.read_text(encoding="utf-8"))
    changed = 0
    for obj in data["objects"]:
        if obj["kind"] != "item":
            continue
        cls = LOCKED.get(obj["fields"].get("set_id", ""))
        if cls and obj["fields"].get("class_restriction") != cls:
            obj["fields"]["class_restriction"] = cls
            changed += 1
    if changed:
        path.write_text(json.dumps(data, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    return changed


def patch_class_prototypes(path: Path) -> int:
    text = path.read_text(encoding="utf-8")
    changed = 0
    for set_id, cls in LOCKED.items():
        if f'"set_id": "{set_id}"' not in text:
            continue
        # Skip items that already carry the lock so re-running stays idempotent.
        pattern = re.compile(r'("set_id": "' + re.escape(set_id) + r'", )(?!\s*"class_restriction")')

        def insert(match, cls=cls) -> str:
            nonlocal changed
            changed += 1
            return match.group(1) + f'"class_restriction": "{cls}", '

        text = pattern.sub(insert, text)
    if changed:
        path.write_text(text, encoding="utf-8")
    return changed


def main():
    pack = SCHEMAS / "wow_content_pack.json"
    cls_proto = SCHEMAS / "class_prototypes.json"
    n_pack = patch_pack(pack)
    n_cls = patch_class_prototypes(cls_proto)
    print(f"class_restriction written: wow_content_pack=+{n_pack}, class_prototypes=+{n_cls}")


if __name__ == "__main__":
    main()
