"""Stock every set piece on the Black Market Quartermaster so no set is left incomplete.

Set members live in three schema files; the quartermaster lives in wow_content_pack.json.
Pieces carrying passive move/attack speed stay off shop shelves (test 27b reserves those for
boss chase drops), so they are skipped and reported. Idempotent.
"""
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"
FILES = ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json")
QUARTERMASTER = "unit.npc.wow_quartermaster"
SHOP_EXCLUDED_STATS = ("bonus_speed_pct", "bonus_aspd_pct")


def main():
    docs = {name: json.loads((SCHEMAS / name).read_text(encoding="utf-8")) for name in FILES}

    items = {}
    for doc in docs.values():
        for obj in doc["objects"]:
            if obj["kind"] == "item":
                items[obj["id"]] = obj["fields"]

    pack = docs["wow_content_pack.json"]
    shop_obj = next(o for o in pack["objects"] if o["id"] == QUARTERMASTER)
    stock = [s for s in shop_obj["fields"]["shop_items"].split(",") if s]
    stocked = set(stock)

    added = 0
    kept_off_shelves = []
    for item_id, fields in items.items():
        if not fields.get("set_id") or item_id in stocked:
            continue
        if any(fields.get(key, 0.0) > 1e-4 for key in SHOP_EXCLUDED_STATS):
            kept_off_shelves.append(item_id)
            continue
        stock.append(item_id)
        added += 1

    if added:
        shop_obj["fields"]["shop_items"] = ",".join(stock)
        (SCHEMAS / "wow_content_pack.json").write_text(
            json.dumps(pack, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(f"quartermaster stock: +{added} set pieces (total {len(stock)}); "
          f"speed gear kept off shelves: {kept_off_shelves}")


if __name__ == "__main__":
    main()
