"""Audit the art pack against what the schemas and the demo maps actually reference.

Reports, per unit / doodad / ability prototype and per map:
  * which ``model_kind`` it resolves to (explicit field, else the catalog default)
  * whether that kind has a GLB inside ``assets/wce_hd_art.wmap``
  * whether it has a portrait (``ui/portraits/<kind>.png``) and unit icon (``ui/icons/units/<kind>.png``)
  * for maps: doodad kinds that have no model, BGM tracks that have no audio clip

Usage:
  python tools/artgen/audit_assets.py            # human readable report
  python tools/artgen/audit_assets.py --json     # machine readable, for CI / scripts
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import read_wmap  # noqa: E402


def load_schema_units():
    units = {}
    for fn in sorted((ROOT / "schemas").glob("*.json")):
        data = json.loads(fn.read_text(encoding="utf-8"))
        for obj in data.get("objects", []):
            if obj.get("kind") == "unit":
                units[obj["id"]] = obj.get("fields", {})
    return units


def archive_index():
    entries = read_wmap(ASSETS / "wce_hd_art.wmap", verify=False)
    manifest = json.loads(entries["manifest.json"].decode("utf-8"))
    catalog = manifest["art_catalog"]
    models = {Path(p).stem for p in entries if p.startswith("models/") and p.endswith(".glb")}
    portraits = {Path(p).stem for p in entries if p.startswith("ui/portraits/") and p.endswith(".png")}
    unit_icons = {Path(p).stem for p in entries if p.startswith("ui/icons/units/") and p.endswith(".png")}
    audio = {Path(p).stem for p in entries
             if p.endswith(".wav") and (p.startswith("imported/") or p.startswith("audio/"))}
    # Heroes / bosses / pets are drawn from their own registries (ui/icons/classes, ui/icons/bosses,
    # pet portraits), not from ui/icons/units/<kind>.png, so a missing unit icon there is not a real gap.
    registry_kinds = set()
    for p in entries:
        if p.startswith("ui/icons/classes/") and p.endswith(".png"):
            registry_kinds.add(Path(p).stem.replace("_emblem", ""))
        elif p.startswith("ui/icons/bosses/") and p.endswith(".png"):
            registry_kinds.add(Path(p).stem)
    # Pets reuse their portrait as the button icon.
    pet_kinds = {Path(p).stem for p in entries
                 if p.startswith("ui/portraits/") and p.endswith(".png") and "pet" in Path(p).stem}
    return entries, catalog, models, portraits, unit_icons, audio, registry_kinds, pet_kinds


def audit():
    entries, catalog, models, portraits, unit_icons, audio, registry_kinds, pet_kinds = archive_index()
    default_kind = catalog.get("default_model_kind", "footman")
    units = load_schema_units()

    rows = []
    for pid, fields in sorted(units.items()):
        kind = fields.get("model_kind") or default_kind
        # "unit.hero.mage" -> mage, "unit.boss.kelthuzad" -> kelthuzad
        registry_icon = pid.split(".")[-1] in registry_kinds or kind in registry_kinds
        pet_icon = kind in pet_kinds and kind in portraits
        rows.append({
            "proto": pid,
            "model_kind": kind,
            "explicit": bool(fields.get("model_kind")),
            "glb": kind in models,
            "portrait": kind in portraits,
            "icon": kind in unit_icons or registry_icon or pet_icon,
            "icon_source": ("unit" if kind in unit_icons else
                            "registry" if registry_icon else ("pet_portrait" if pet_icon else "missing")),
            "structure": bool(fields.get("is_structure")),
        })

    doodad_kinds = set(catalog.get("doodads", {}).get("kinds", {}))
    maps = {}
    for wmap in sorted((ASSETS / "maps").glob("*.wmap")):
        loose = wmap.with_suffix("")  # assets/maps/<name>/ loose project written by --project-out
        terrain_fn, extras_fn = loose / "terrain.json", loose / "extras.json"
        if not terrain_fn.exists():
            maps[wmap.stem] = {"skipped": "no loose project directory (regenerate with --project-out)"}
            continue
        try:
            terrain = json.loads(terrain_fn.read_text(encoding="utf-8"))
            extras = json.loads(extras_fn.read_text(encoding="utf-8")) if extras_fn.exists() else {}
        except Exception as exc:  # pragma: no cover - corrupt project
            maps[wmap.stem] = {"error": str(exc)}
            continue
        used = sorted({d["kind"] for d in terrain.get("doodads", [])})
        tracks = sorted({b["track"] for b in extras.get("bgm_zones", [])})
        maps[wmap.stem] = {
            "doodads_missing": [k for k in used if doodad_kinds and k not in doodad_kinds
                                and k not in {"tree", "rock", "pillar"}],
            "bgm_missing": [t for t in tracks if t not in audio],
            "units": len(terrain.get("units", [])),
            "doodads": len(terrain.get("doodads", [])),
        }

    return {
        "models_in_pack": sorted(models),
        "audio_clips": sorted(audio),
        "units": rows,
        "fallback_units": [r["proto"] for r in rows if not r["explicit"]],
        "placeholder_units": [r["proto"] for r in rows if r["model_kind"] in ("tower", "footman")],
        "missing_glb": [r["proto"] for r in rows if not r["glb"]],
        "missing_portrait": [r["proto"] for r in rows if not r["portrait"]],
        "missing_icon": [r["proto"] for r in rows if not r["icon"]],
        "maps": maps,
    }


def main():
    report = audit()
    if "--json" in sys.argv:
        print(json.dumps(report, indent=2, ensure_ascii=False))
        return 0
    print(f"models in pack : {len(report['models_in_pack'])}")
    print(f"audio clips    : {len(report['audio_clips'])}")
    print(f"unit protos    : {len(report['units'])}")
    print("\n-- units falling back to default model (no model_kind) --")
    for pid in report["fallback_units"]:
        print("  ", pid)
    print("\n-- units still on placeholder tower/footman art --")
    for pid in report["placeholder_units"]:
        print("  ", pid)
    for key in ("missing_glb", "missing_portrait", "missing_icon"):
        print(f"\n-- {key} ({len(report[key])}) --")
        for pid in report[key][:40]:
            print("  ", pid)
    print("\n-- maps --")
    for name, info in report["maps"].items():
        print(f"  {name}: {info}")
    return 0


if __name__ == "__main__":
    sys.exit(main())