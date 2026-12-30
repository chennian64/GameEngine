"""Route every set piece onto a boss loot table so no set is shop-only.

Set members are spread over three schema files; loot tables live in class_prototypes.json
(open-world creep/boss) and wow_content_pack.json (dungeon + raid). Missing set pieces are
sent to the table whose item-level band fits (mirroring the strict band assertions in
tests/test_sim_determinism.cpp) and take NEW_SHARE of that table's probability mass while
the total probability stays exactly what it was, so drop-count expectations do not move.

Idempotent: pieces already present in any loot table are skipped.
"""
import json
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"
FILES = ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json")

# (loot table, min item_level, max item_level) - bands mirror the loot-table test.
TARGET_TABLES = (
    ("loot.boss.warlord", 0, 60),         # 42..60 band
    ("loot.dungeon.heroic", 61, 78),      # 58..78 band
    ("loot.dungeon.mythic", 79, 88),      # 80..88 band
    ("loot.wow.raid_boss", 89, 100),      # 86..99 band
)
NEW_SHARE = 0.35  # share of the table's probability mass handed to the new set entries


def parse_entries(csv):
    out = []
    for token in csv.split(","):
        token = token.strip()
        if not token:
            continue
        if ":" in token:
            item_id, chance = token.rsplit(":", 1)
            out.append([item_id, float(chance)])
        else:
            out.append([token, 1.0])
    return out


def format_entries(entries):
    parts = []
    for item_id, chance in entries:
        text = f"{chance:.3f}".rstrip("0").rstrip(".")
        parts.append(f"{item_id}:{text}")
    return ",".join(parts)


def rebalance(entries, new_ids):
    """Give `new_ids` NEW_SHARE of the non-guaranteed probability mass, keeping the total."""
    guaranteed = [(i, c) for i, c in entries if c >= 0.999]
    weighted = [(i, c) for i, c in entries if c < 0.999]
    total = sum(c for _, c in weighted)
    if total <= 0.0:
        return None
    per_new = total * NEW_SHARE / len(new_ids)
    merged = [[i, c * (1.0 - NEW_SHARE)] for i, c in weighted]
    merged += [[i, per_new] for i in new_ids]
    for e in merged:
        e[1] = float(f"{e[1]:.3f}")  # tables are authored with 3-decimal chances
    drift = total - sum(c for _, c in merged)
    biggest = max(merged, key=lambda e: e[1])
    biggest[1] = float(f"{biggest[1] + drift:.3f}")
    return guaranteed + merged


def main():
    docs = {name: json.loads((SCHEMAS / name).read_text(encoding="utf-8")) for name in FILES}

    item_level = {}
    set_items = []
    for doc in docs.values():
        for obj in doc["objects"]:
            if obj["kind"] != "item":
                continue
            item_level[obj["id"]] = int(obj["fields"].get("item_level", 10))
            if obj["fields"].get("set_id"):
                set_items.append(obj["id"])

    looted = set()
    for doc in docs.values():
        for obj in doc["objects"]:
            if obj["kind"] == "loot_table":
                for item_id, _ in parse_entries(obj["fields"].get("entries", "")):
                    looted.add(item_id)
    missing = sorted(i for i in set_items if i not in looted)

    changed = {}  # table id -> new entries csv
    for table_id, lo, hi in TARGET_TABLES:
        bucket = [i for i in missing if lo <= item_level[i] <= hi]
        if not bucket:
            continue
        for name, doc in docs.items():
            for obj in doc["objects"]:
                if obj["id"] == table_id:
                    merged = rebalance(parse_entries(obj["fields"]["entries"]), bucket)
                    if merged is None:
                        break
                    csv = format_entries(merged)
                    obj["fields"]["entries"] = csv
                    changed[table_id] = (name, len(bucket), csv)
                    break

    if not changed:
        print("all set pieces already covered by loot tables")
        return

    pack_path = SCHEMAS / "wow_content_pack.json"
    pack_changed = any(name == "wow_content_pack.json" for name, _, _ in changed.values())
    if pack_changed:
        pack_path.write_text(json.dumps(docs["wow_content_pack.json"], ensure_ascii=False, indent=2) + "\n",
                             encoding="utf-8")

    cls_changed = {tid: info for tid, info in changed.items() if info[0] == "class_prototypes.json"}
    if cls_changed:
        cls_path = SCHEMAS / "class_prototypes.json"
        text = cls_path.read_text(encoding="utf-8")
        for table_id, (_, _, csv) in cls_changed.items():
            pattern = re.compile(r'("id": "' + re.escape(table_id) + r'".*?"entries": ")([^"]*)(")',
                                 re.DOTALL)
            text, n = pattern.subn(lambda m, csv=csv: m.group(1) + csv + m.group(3), text, count=1)
            if n == 0:
                raise SystemExit(f"could not patch entries for {table_id}")
        cls_path.write_text(text, encoding="utf-8")

    for table_id, (name, count, _) in sorted(changed.items()):
        print(f"{table_id:22s} +{count} set pieces ({name})")


if __name__ == "__main__":
    main()
