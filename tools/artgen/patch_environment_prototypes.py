"""Register the new environment models as placeable ObjectDB prototypes.

Writes into `schemas/builtin_prototypes.json` (which `MapProject::loadSchemas` always loads):
  - 8 unit prototypes (`unit.building.*`, `is_structure=True`) for the new buildings
  - 26 doodad prototypes: 8 new trees + 12 new terrain props + 6 previously unregistered legacy props
  - 14 destructible prototypes: 12 new models + 2 harvestable variants of the new trees
and their `zh-CN` / `en-US` strings. Idempotent; formatting matches the existing 2-space JSON dump.

Usage:
  python tools/artgen/patch_environment_prototypes.py
  python tools/artgen/patch_environment_prototypes.py --check
"""
from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMA = ROOT / "schemas" / "builtin_prototypes.json"
sys.path.insert(0, str(Path(__file__).resolve().parent))

import environment_assets as ea  # noqa: E402


def all_entries():
    return (
        [(e, "unit") for e in ea.building_prototype_entries()]
        + [(e, "doodad") for e in ea.doodad_prototype_entries()]
        + [(e, "destructible") for e in ea.destructible_prototype_entries()]
    )


def main():
    check = "--check" in sys.argv
    raw = SCHEMA.read_text(encoding="utf-8")
    data = json.loads(raw)
    objects = {o["id"]: o for o in data["objects"]}
    entries = all_entries()

    missing = [pid for (pid, _, _, _, _), _ in entries if pid not in objects]
    print(f"[INFO] total target prototypes: {len(entries)}, currently missing: {len(missing)}")
    if check:
        for pid in missing:
            print("  missing:", pid)
        return 0 if not missing else 1

    backup_dir = ROOT / "build" / "_patch"
    backup_dir.mkdir(parents=True, exist_ok=True)
    shutil.copy2(SCHEMA, backup_dir / "builtin_prototypes.before_environment.json")

    for loc, is_zh in (("en-US", False), ("zh-CN", True)):
        tbl = data["strings"].setdefault(loc, {})
        for (pid, _mk, fields, zh, en), _expected_kind in entries:
            tbl[fields["name_key"]] = zh if is_zh else en

    for (entry, expected_kind) in entries:
        pid, _mk, fields, _zh, _en = entry
        rec = objects.get(pid)
        if rec is None:
            data["objects"].append({
                "id": pid, "kind": expected_kind, "base_id": "", "readonly": True, "fields": dict(fields),
            })
        else:
            assert rec["kind"] == expected_kind, f"kind mismatch for {pid}: {rec['kind']} != {expected_kind}"
            rec["fields"] = dict(fields)

    SCHEMA.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] patched {SCHEMA}: unit.building={len(ea.BUILDING_SPECS)}, "
          f"doodad={len(ea.doodad_prototype_entries())}, destructible={len(ea.destructible_prototype_entries())}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
