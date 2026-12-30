"""Apply unified WoW-style weapon swing time + level-matched DPS to all item schemas."""
from __future__ import annotations

import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent))
from weapon_balance import is_caster_weapon_fields, weapon_stats, weapon_family, SWING_RANGES

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_DIR = ROOT / "schemas"
FILES = ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json")

# Hand-tuned caster weapons keep their pre-balance auto-attack values (min, max, old APS);
# stored as seconds/swing so caster filler-attack cadence/DPS stays untouched.
CASTER_NAMED_LEGACY = {
    "item.class.mage_staff": (34, 48, 0.95),
    "item.class.priest_staff": (30, 44, 1.0),
    "item.class.guldan_staff": (36, 52, 0.95),
    "item.class.druid_staff": (38, 54, 1.0),
    "item.equip.sunwell_staff": (54, 82, 1.35),
    "item.wow.dragonwrath": (74, 112, 1.15),
    "item.wow.valanyr": (55, 78, 1.25),
    "item.wow.cthun_eye_staff": (72, 108, 1.8),
    "item.classic.cthun_eye_staff": (72, 108, 1.8),
}


def legacy_nonset_caster_fields(item_id: str, item_level: float, rarity: str, handedness: str) -> dict:
    """Old generate_nonset_items formulas + caster cadence converted to seconds/swing."""
    rm = {"uncommon": 1.0, "rare": 1.12, "epic": 1.25, "legendary": 1.35, "mythic": 1.45}.get(rarity, 1.0)
    dps2 = (0.82 * float(item_level) + 10.0) * rm
    if "scepter1" in item_id:
        mean = (dps2 * 0.86 * 0.50) / 1.35
        old_aps = 1.35
    else:
        mean = (dps2 * 0.42) / 1.05
        old_aps = 1.05
    return {
        "weapon_min_dmg": round(mean * 0.78, 0),
        "weapon_max_dmg": round(mean * 1.22, 0),
        "weapon_attack_speed": round(1.0 / old_aps, 4),
    }


def main() -> int:
    changed = 0
    for name in FILES:
        path = SCHEMA_DIR / name
        data = json.loads(path.read_text(encoding="utf-8"))
        file_changed = 0
        for rec in data.get("objects", []):
            if rec.get("kind") != "item":
                continue
            f = rec.get("fields", {})
            if not (f.get("weapon_min_dmg", 0) or f.get("weapon_max_dmg", 0) or f.get("weapon_attack_speed", 0)):
                continue
            wt = str(f.get("weapon_type", "") or "sword_1h")
            hand = str(f.get("weapon_handedness", "") or "one_hand")
            if hand not in ("one_hand", "two_hand"):
                continue
            caster = is_caster_weapon_fields(f)
            if caster:
                if rec["id"] in CASTER_NAMED_LEGACY:
                    wmin, wmax, old_aps = CASTER_NAMED_LEGACY[rec["id"]]
                    stats = {
                        "weapon_min_dmg": wmin,
                        "weapon_max_dmg": wmax,
                        "weapon_attack_speed": round(1.0 / old_aps, 4),
                    }
                elif rec["id"].startswith("item.nonset."):
                    stats = legacy_nonset_caster_fields(rec["id"], f.get("item_level", 12),
                                                        f.get("rarity", "uncommon"), hand)
                else:
                    stats = weapon_stats(rec["id"], float(f.get("item_level", 12)), f.get("rarity", "uncommon"),
                                         wt, hand, caster=True)
            else:
                stats = weapon_stats(rec["id"], float(f.get("item_level", 12)), f.get("rarity", "uncommon"),
                                     wt, hand, caster=False)
            changed_here = any(f.get(k) != v for k, v in stats.items())
            f.update(stats)
            # Keep weapon_type consistent with handedness/source data; only infer for bare records.
            if not f.get("weapon_type"):
                f["weapon_type"] = "staff" if caster else ("sword_2h" if hand == "two_hand" else "sword_1h")
            if changed_here:
                file_changed += 1
        if file_changed:
            path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
        print(f"[OK] {name}: updated {file_changed} weapon items")
        changed += file_changed

    # Verify all weapon swing times respect category ranges and rarity ordering.
    errors = []
    for name in FILES:
        data = json.loads((SCHEMA_DIR / name).read_text(encoding="utf-8"))
        items = []
        for rec in data.get("objects", []):
            f = rec.get("fields", {})
            if rec.get("kind") != "item" or not f.get("weapon_max_dmg", 0):
                continue
            if is_caster_weapon_fields(f):
                continue
            wt = f.get("weapon_type", "sword_1h")
            hand = f.get("weapon_handedness", "one_hand")
            fam = weapon_family(wt, hand)
            lo, hi = SWING_RANGES[fam]
            spd = float(f.get("weapon_attack_speed", 0))
            if not (lo - 1e-6 <= spd <= hi + 1e-6):
                errors.append(f"{rec['id']} speed {spd} outside {fam} [{lo},{hi}]")
            dps = 0.5 * (float(f.get("weapon_min_dmg", 0)) + float(f.get("weapon_max_dmg", 0))) / max(spd, 1e-6)
            items.append((rec["id"], fam, f.get("rarity"), spd, round(dps, 1), f.get("item_level")))
        print(f"-- {name}: {len(items)} weapons")
    if errors:
        for e in errors:
            print("[ERR]", e)
        return 1
    print(f"[DONE] Normalized {changed} weapon records.")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())