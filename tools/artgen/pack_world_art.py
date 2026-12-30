"""Incrementally pack the world-decoration props + refreshed terrain textures into the HD art pack.

Mirrors `pack_equipment_art.py`: reads the existing `assets/wce_hd_art.wmap`, adds/updates only the
entries this pipeline owns, merges the doodad palette + terrain layer metadata into the art catalog,
recomputes the SHA-256 table and rewrites both the archive and the loose `asset_manifest.json`.
The full-from-scratch pipeline (`generate_hd.py`) knows about the same builders, so both stay in sync.
"""
from __future__ import annotations

import json
import sys
import time
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from gltf_kit import LoadedGLB, render_loaded  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402
from generate_hd import verify_hd  # noqa: E402
from textures import save_terrain_set  # noqa: E402
from world_props import EXTRA_WORLD_PROPS, PROP_CATEGORIES  # noqa: E402

PROP_LABELS = {
    "bush": "bush - shrub cluster",
    "dead_tree": "dead_tree - blighted tree",
    "crystal": "crystal - arcane shards",
    "mushroom": "mushroom - fungus cluster",
    "ruins_wall": "ruins_wall - broken wall",
    "wood_fence": "wood_fence - farm fence",
}


def prefix_assets(obj):
    if isinstance(obj, dict):
        return {k: prefix_assets(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [prefix_assets(v) for v in obj]
    if isinstance(obj, str):
        if obj.split("/", 1)[0] in ("models", "textures", "ui", "previews"):
            return "assets/" + obj
    return obj


def build_prop_sheet(loaded):
    """Contact sheet: every prop rendered from two angles with its kind label."""
    cell = 300
    cols = 2
    rows = (len(loaded) + 1) // 2
    sheet = Image.new("RGBA", (cols * cell * 2, rows * (cell + 26)), (20, 24, 32, 255))
    d = ImageDraw.Draw(sheet)
    for i, (kind, lm) in enumerate(loaded.items()):
        im1 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=0.62, pitch=0.28, zoom=0.95)
        im2 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=-0.85, pitch=0.18, zoom=0.95)
        r, c = divmod(i, cols)
        x0, y0 = c * cell * 2, r * (cell + 26)
        sheet.paste(Image.fromarray(im1), (x0, y0))
        sheet.paste(Image.fromarray(im2), (x0 + cell, y0))
        d.text((x0 + 8, y0 + cell + 6), PROP_LABELS.get(kind, kind), fill=(232, 238, 246))
    return sheet.convert("RGB")


def main():
    t0 = time.time()
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    doodads = cat.setdefault("doodads", {})
    kinds = doodads.setdefault("kinds", {})

    loaded = {}
    for kind, build in EXTRA_WORLD_PROPS.items():
        rm = build()
        rel = f"models/doodads/{kind}.glb"
        out_path = ASSETS / rel
        out_path.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out_path)
        builder.add_file(rel, out_path.read_bytes())
        lm = LoadedGLB(out_path)
        loaded[kind] = lm

        thumb_rel = f"previews/thumbs/{kind}.png"
        (ASSETS / thumb_rel).parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.3, zoom=0.94,
                                      bg=(22, 28, 38, 255))).save(ASSETS / thumb_rel)
        builder.add_file(thumb_rel, (ASSETS / thumb_rel).read_bytes())

        kinds[kind] = {
            "path": rel,
            "category": PROP_CATEGORIES.get(kind, "prop"),
            "thumbnail": thumb_rel,
            "vertices": int(len(rm.geo.pos)),
            "triangles": int(len(rm.geo.indices) // 3),
            "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
        }
        print(f"[PROP] {kind:12s} {len(rm.geo.pos):6d} verts {len(rm.geo.indices)//3:6d} tris "
              f"{out_path.stat().st_size/1024:.0f} KiB", flush=True)

    # Palette grouping: legacy aggregate kinds + one entry per placeable decoration kind
    by_kind = {kind: [meta["path"]] for kind, meta in kinds.items()}
    by_kind["tree"] = [kinds[k]["path"] for k in ("pine_tree", "oak_tree", "dead_tree") if k in kinds]
    doodads["by_placement_kind"] = by_kind

    # Refreshed terrain texture set (512px albedo + normal, tileable)
    tmeta = save_terrain_set(ASSETS / "textures" / "terrain")
    for key, m in tmeta.items():
        for rel in (m["albedo"], m["normal"]):
            builder.add_file(rel, (ASSETS / rel).read_bytes())
    terrain = cat.setdefault("terrain", {})
    terrain["layers"] = {**terrain.get("layers", {}), **tmeta}
    terrain["splat_channels"] = ["grass", "dirt", "stone", "snow"]
    terrain["resolution_px"] = 512
    terrain["extra_layers"] = ["cliff", "water"]

    # Preview sheets: decoration props, refreshed terrain layers and the demo battlefield layout
    sheet = build_prop_sheet(loaded)
    previews = [(sheet, "world_props_overview.png")]
    try:
        import preview_world

        preview_world.render_terrain_layers()
        preview_world.render_map_layout()
        for name in ("terrain_layers_overview.png", "demo_map_layout.png"):
            previews.append((None, name))
    except Exception as exc:  # map project may not have been regenerated yet
        print(f"[WARN] map/terrain previews skipped: {exc}")
    for img_obj, name in previews:
        rel = f"previews/{name}"
        if img_obj is not None:
            (ASSETS / rel).parent.mkdir(parents=True, exist_ok=True)
            img_obj.save(ASSETS / rel)
        if (ASSETS / rel).exists():
            builder.add_file(rel, (ASSETS / rel).read_bytes())

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[WMAP] {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[MANIFEST] asset_manifest.json sha256 entries: {len(disk_manifest['sha256'])}")

    verify_hd(wmap_path)
    print(f"[DONE] world props + terrain textures packed in {time.time()-t0:.1f}s")


if __name__ == "__main__":
    main()