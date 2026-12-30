"""Incrementally pack the environment expansion into `assets/wce_hd_art.wmap`.

Adds/updates only the entries owned by this batch (40 GLBs, thumbnails, building portraits/icons,
8 optional terrain texture sets, preview overview sheets, art_catalog sections), preserves all
existing archive entries, recomputes SHA-256 tables and runs `verify_hd` plus destructible checks.

Usage:
  python tools/artgen/pack_environment_assets.py
"""
from __future__ import annotations

import json
import math
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from gltf_kit import LoadedGLB, render_loaded  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402
from generate_hd import make_hd_portrait, verify_hd  # noqa: E402
from textures import color_ramp, fbm, normal_from_height, tile_noise  # noqa: E402
import environment_assets as ea  # noqa: E402

CLIPS = {"Idle", "Move", "Attack", "Cast", "Dead"}


def prefix_assets(obj):
    if isinstance(obj, dict):
        return {k: prefix_assets(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [prefix_assets(v) for v in obj]
    if isinstance(obj, str) and obj.split("/", 1)[0] in ("models", "textures", "ui", "previews"):
        return "assets/" + obj
    return obj


def save_model_icon(lm, out_path: Path, accent=(214, 190, 126)):
    im = Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=256, yaw=0.62, pitch=0.28, zoom=0.88,
                                       bg=(26, 32, 46, 255))).convert("RGBA")
    mask = Image.new("L", (256, 256), 0)
    ImageDraw.Draw(mask).rounded_rectangle((4, 4, 251, 251), radius=38, fill=255)
    im.putalpha(mask)
    frame = Image.new("RGBA", (256, 256), (18, 22, 32, 255))
    frame.paste(im, (0, 0), im)
    d = ImageDraw.Draw(frame)
    d.rounded_rectangle((6, 6, 249, 249), radius=38, outline=(*accent, 255), width=10)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    frame.resize((128, 128), Image.Resampling.LANCZOS).save(out_path)


def build_sheet(loaded, labels, out_path: Path, cols=3, cell=280):
    items = list(loaded.items())
    rows = (len(items) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell * 2, rows * (cell + 28)), (20, 24, 32))
    d = ImageDraw.Draw(sheet)
    for i, (kind, lm) in enumerate(items):
        im1 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=0.62, pitch=0.28, zoom=0.95)
        im2 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=-0.85, pitch=0.2, zoom=0.95)
        r, c = divmod(i, cols)
        x0, y0 = c * cell * 2, r * (cell + 28)
        sheet.paste(Image.fromarray(im1), (x0, y0))
        sheet.paste(Image.fromarray(im2), (x0 + cell, y0))
        d.text((x0 + 8, y0 + cell + 8), labels.get(kind, kind), fill=(232, 238, 246))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path)
    return out_path


def make_extra_terrain_set(out_dir: Path):
    """8 extra seamless 512px albedo + normal sets. Optional layers; 4 splat channels unchanged."""
    out_dir.mkdir(parents=True, exist_ok=True)
    size = 512
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size
    meta = {}

    def emit(key, height, rgb):
        Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).save(out_dir / f"{key}.png")
        Image.fromarray(normal_from_height(height, 2.4)).save(out_dir / f"{key}_normal.png")
        meta[key] = {"albedo": f"textures/terrain/{key}.png", "normal": f"textures/terrain/{key}_normal.png"}

    # 1. Desert sand with periodic wind ripples
    rng = np.random.default_rng(7001)
    ripple = 0.5 + 0.5 * np.sin(2 * math.pi * (xx * 16 + yy * 3) + fbm(size, 4, 3, rng) * 5.0)
    h = np.clip(0.42 * fbm(size, 5, 5, rng) + 0.38 * ripple + 0.2 * tile_noise(size, 48, rng), 0, 1)
    emit("sand", h, color_ramp(h, [(0.1, (148, 116, 70)), (0.5, (198, 164, 108)), (0.9, (230, 200, 142))]))

    # 2. Cobble road: rounded stones on dark mortar
    rng = np.random.default_rng(7002)
    coords_x = np.linspace(0, 10, size, endpoint=False)[None, :] * np.ones((size, 1))
    coords_y = np.linspace(0, 10, size, endpoint=False)[:, None] * np.ones((1, size))
    best = np.full((size, size), 1e9, np.float32)
    jx = rng.random((10, 10)).astype(np.float32) * 0.55
    jy = rng.random((10, 10)).astype(np.float32) * 0.55
    tone = rng.random((10, 10)).astype(np.float32)
    cell_tone = np.zeros((size, size), np.float32)
    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            ci = (np.floor(coords_x) + ox).astype(int)
            cj = (np.floor(coords_y) + oy).astype(int)
            px = np.floor(coords_x) + ox + jx[cj % 10, ci % 10]
            py = np.floor(coords_y) + oy + jy[cj % 10, ci % 10]
            d2 = (coords_x - px) ** 2 + (coords_y - py) ** 2
            m = d2 < best
            best = np.where(m, d2, best)
            cell_tone = np.where(m, tone[cj % 10, ci % 10], cell_tone)
    stone = np.clip((0.36 - np.sqrt(best)) * 7.0, 0, 1)
    h = np.clip(stone * (0.7 + 0.3 * tile_noise(size, 40, rng)) + 0.1 * (1 - stone), 0, 1)
    base = color_ramp(cell_tone, [(0, (86, 84, 84)), (0.5, (124, 120, 114)), (1, (164, 158, 146))]).astype(np.float32)
    rgb = base * (0.35 + 0.65 * stone[..., None])
    emit("cobble_road", h, rgb)

    # 3. Lava rock with bright molten fissures
    rng = np.random.default_rng(7003)
    n = fbm(size, 4, 5, rng)
    crack = np.clip(1.0 - np.abs(tile_noise(size, 9, rng) - 0.5) * 16.0, 0, 1) ** 1.5
    rock = np.array([42, 36, 38], np.float32)[None, None, :] * (0.65 + 0.9 * n[..., None])
    glow = np.array([255, 118, 28], np.float32)[None, None, :]
    rgb = rock * (1 - crack[..., None]) + glow * crack[..., None]
    emit("lava_rock", np.clip(n * 0.7 + crack * 0.3, 0, 1), rgb)

    # 4. Glacial blue ice
    rng = np.random.default_rng(7004)
    n = fbm(size, 4, 5, rng)
    crack = np.clip(1.0 - np.abs(tile_noise(size, 14, rng) - 0.52) * 24.0, 0, 1)
    rgb = color_ramp(n, [(0, (62, 122, 176)), (0.5, (112, 182, 226)), (1, (186, 232, 250))]).astype(np.float32)
    rgb += crack[..., None] * np.array([42, 55, 62], np.float32)
    emit("glacial_ice", n, rgb)

    # 5. Mossy forest floor
    rng = np.random.default_rng(7005)
    n = 0.6 * fbm(size, 6, 5, rng) + 0.4 * tile_noise(size, 32, rng)
    emit("mossy_forest", n, color_ramp(n, [(0.1, (38, 58, 30)), (0.45, (58, 92, 40)), (0.8, (88, 122, 52)), (1, (116, 142, 66))]))

    # 6. Dark basalt volcanic ground
    rng = np.random.default_rng(7006)
    n = fbm(size, 8, 5, rng)
    emit("dark_basalt", n, color_ramp(n, [(0.1, (30, 30, 34)), (0.5, (56, 56, 62)), (0.9, (88, 86, 92))]))

    # 7. Autumn meadow grass
    rng = np.random.default_rng(7007)
    n = 0.7 * fbm(size, 5, 5, rng) + 0.3 * tile_noise(size, 40, rng)
    emit("autumn_grass", n, color_ramp(n, [(0.1, (76, 78, 34)), (0.45, (116, 112, 46)), (0.8, (154, 124, 50)), (1, (182, 142, 68))]))

    # 8. Ruined temple paving with moss joints
    rng = np.random.default_rng(7008)
    gx = ((xx * 4 + (np.floor(yy * 4) % 2) * 0.5) % 1.0)
    gy = (yy * 4) % 1.0
    joint = np.minimum(np.minimum(gx, 1 - gx), np.minimum(gy, 1 - gy)) < 0.035
    n = fbm(size, 10, 4, rng)
    slab_rgb = color_ramp(n, [(0, (102, 104, 100)), (0.5, (136, 136, 130)), (1, (164, 162, 152))]).astype(np.float32)
    moss_rgb = np.array([64, 96, 46], np.float32)[None, None, :]
    rgb = np.where(joint[..., None], moss_rgb, slab_rgb)
    emit("ruined_paving", np.where(joint, n * 0.3, 0.55 + 0.4 * n), rgb)
    return meta


def build_terrain_sheet(tmeta):
    cell = 256
    cols = 4
    rows = (len(tmeta) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * cell, rows * (cell + 28)), (20, 24, 32))
    d = ImageDraw.Draw(sheet)
    for i, (key, m) in enumerate(tmeta.items()):
        im = Image.open(ASSETS / m["albedo"]).convert("RGB").resize((cell, cell))
        r, c = divmod(i, cols)
        x0, y0 = c * cell, r * (cell + 28)
        sheet.paste(im, (x0, y0))
        d.text((x0 + 8, y0 + cell + 8), key, fill=(232, 238, 246))
    out = ASSETS / "previews" / "terrain_extra_layers_overview.png"
    sheet.save(out)
    return out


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
    prototypes = cat.setdefault("prototypes", {})

    # Existing model stems in pack (prevent cross-directory stem collisions)
    new_stems = list(ea.BUILDING_BUILDERS) + list(ea.TREE_BUILDERS) + list(ea.TERRAIN_PROP_BUILDERS) + list(ea.DESTRUCTIBLE_BUILDERS)
    assert len(new_stems) == len(set(new_stems)), "duplicate model keys inside new batch"
    for stem in new_stems:
        old_owner = None
        for sub, prefix in (("models/structures/", "models/structures/"), ("models/doodads/", "models/doodads/"),
                            ("models/units/", "models/units/"), ("models/destructibles/", "models/destructibles/")):
            p = f"{prefix}{stem}.glb"
            if p in existing and not p.startswith(("models/structures/", "models/doodads/", "models/destructibles/")):
                old_owner = p
        assert old_owner is None, f"model key {stem} collides with {old_owner}"

    # 1. Buildings -> models/structures + portraits/icons/thumbs + structures catalog
    structures_cat = cat.setdefault("structures", {})
    b_loaded, b_labels = {}, {}
    for kind, fn in ea.BUILDING_BUILDERS.items():
        rm = fn()
        rel = f"models/structures/{kind}.glb"
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())
        lm = LoadedGLB(out)
        b_loaded[kind], b_labels[kind] = lm, f"{kind} - {ea.BUILDING_SPECS[kind]['en']}"

        port = f"ui/portraits/{kind}.png"
        make_hd_portrait(lm, ASSETS / port, size=256, is_structure=True, kind=kind)
        make_hd_portrait(lm, ASSETS / f"ui/portraits/{kind}_512.png", size=512, is_structure=True, kind=kind)
        thumb = f"previews/thumbs/{kind}.png"
        (ASSETS / thumb).parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.3, zoom=0.92,
                                      bg=(22, 28, 38, 255))).save(ASSETS / thumb)
        icon = f"ui/icons/units/{kind}.png"
        save_model_icon(lm, ASSETS / icon)
        for r2 in (port, f"ui/portraits/{kind}_512.png", thumb, icon):
            builder.add_file(r2, (ASSETS / r2).read_bytes())

        spec = ea.BUILDING_SPECS[kind]
        structures_cat[kind] = {
            "path": rel, "category": spec["cat"], "thumbnail": thumb, "portrait": port,
            "portrait_512": f"ui/portraits/{kind}_512.png", "icon": icon,
            "vertices": int(len(rm.geo.pos)), "triangles": int(len(rm.geo.indices) // 3),
            "bones": len(rm.joint_names), "joint_names": list(rm.joint_names),
            "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
            "default_scale": 1.0, "collision_radius": spec["radius"],
        }
        print(f"[BLD] {kind:20s} {len(rm.geo.pos):6d} verts", flush=True)

    for pid, kind, *_ in ea.building_prototype_entries():
        prototypes[pid] = {
            "model_kind": kind, "model": f"models/structures/{kind}.glb",
            "portrait": f"ui/portraits/{kind}.png", "icon": f"ui/icons/units/{kind}.png",
        }

    # 2. Trees + terrain props -> models/doodads + doodads catalog
    doodads_cat = cat.setdefault("doodads", {})
    kinds = doodads_cat.setdefault("kinds", {})
    doodad_loaded, doodad_labels = {}, {}
    tree_loaded, tree_labels = {}, {}
    for group_name, builders_map, target in (("tree", ea.TREE_BUILDERS, tree_loaded),
                                              ("prop", ea.TERRAIN_PROP_BUILDERS, doodad_loaded)):
        for kind, fn in builders_map.items():
            rm = fn()
            rel = f"models/doodads/{kind}.glb"
            out = ASSETS / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            rm.save_glb(out)
            builder.add_file(rel, out.read_bytes())
            lm = LoadedGLB(out)
            thumb = f"previews/thumbs/{kind}.png"
            Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.26, zoom=0.94,
                                          bg=(22, 28, 38, 255))).save(ASSETS / thumb)
            builder.add_file(thumb, (ASSETS / thumb).read_bytes())
            cat_tag = "foliage" if group_name == "tree" else ea.TERRAIN_PROP_META[kind][2]
            kinds[kind] = {
                "path": rel, "category": cat_tag, "thumbnail": thumb,
                "vertices": int(len(rm.geo.pos)), "triangles": int(len(rm.geo.indices) // 3),
                "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
            }
            label = ea.TREE_CONFIGS[kind]["en"] if group_name == "tree" else ea.TERRAIN_PROP_META[kind][1]
            target[kind] = lm
            (tree_labels if group_name == "tree" else doodad_labels)[kind] = f"{kind} - {label}"
            print(f"[{group_name.upper():4s}] {kind:22s} {len(rm.geo.pos):6d} verts", flush=True)

    by_kind = {k: [m["path"]] for k, m in kinds.items()}
    by_kind["tree"] = [kinds[k]["path"] for k in ("pine_tree", "oak_tree", "dead_tree", *ea.TREE_CONFIGS.keys()) if k in kinds]
    doodads_cat["by_placement_kind"] = by_kind

    for pid, kind, *_ in ea.doodad_prototype_entries():
        prototypes[pid] = {"model_kind": kind, "thumbnail": f"previews/thumbs/{kind}.png"}

    # 3. Destructibles -> models/destructibles + destructibles catalog
    dest_cat = cat.setdefault("destructibles", {})
    d_loaded, d_labels = {}, {}
    for kind, fn in ea.DESTRUCTIBLE_BUILDERS.items():
        rm = fn()
        rel = f"models/destructibles/{kind}.glb"
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())
        lm = LoadedGLB(out)
        thumb = f"previews/thumbs/{kind}.png"
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.28, zoom=0.95,
                                      bg=(22, 28, 38, 255))).save(ASSETS / thumb)
        builder.add_file(thumb, (ASSETS / thumb).read_bytes())
        dest_cat[kind] = {
            "path": rel, "category": ea.DESTRUCTIBLE_SPECS[kind]["cat"], "thumbnail": thumb,
            "vertices": int(len(rm.geo.pos)), "triangles": int(len(rm.geo.indices) // 3),
            "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
        }
        d_loaded[kind], d_labels[kind] = lm, f"{kind} - {ea.DESTRUCTIBLE_SPECS[kind]['en']}"
        print(f"[DEST] {kind:22s} {len(rm.geo.pos):6d} verts", flush=True)

    for pid, kind, *_ in ea.destructible_prototype_entries():
        prototypes[pid] = {"model_kind": kind, "thumbnail": f"previews/thumbs/{kind}.png"}

    # 4. Optional extra terrain texture layers (4 splat channels left untouched)
    tmeta = make_extra_terrain_set(ASSETS / "textures" / "terrain")
    for m in tmeta.values():
        for rel in (m["albedo"], m["normal"]):
            builder.add_file(rel, (ASSETS / rel).read_bytes())
    terrain = cat.setdefault("terrain", {})
    terrain["layers"] = {**terrain.get("layers", {}), **tmeta}
    terrain["optional_layers"] = list(tmeta.keys())

    # 5. Overview sheets
    sheet_paths = [
        build_sheet(b_loaded, b_labels, ASSETS / "previews" / "environment_buildings_overview.png"),
        build_sheet(tree_loaded, tree_labels, ASSETS / "previews" / "environment_trees_overview.png"),
        build_sheet(doodad_loaded, doodad_labels, ASSETS / "previews" / "environment_terrain_props_overview.png"),
        build_sheet(d_loaded, d_labels, ASSETS / "previews" / "environment_destructibles_overview.png"),
        build_terrain_sheet(tmeta),
    ]
    for p in sheet_paths:
        builder.add_file(f"previews/{p.name}", p.read_bytes())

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

    verify_hd(wmap_path)
    # Destructible GLB checks (verify_hd covers structures/doodads/models)
    packed = read_wmap(wmap_path, verify=True)
    import tempfile
    with tempfile.TemporaryDirectory() as td:
        for kind, meta in dest_cat.items():
            tmp = Path(td) / f"{kind}.glb"
            tmp.write_bytes(packed[meta["path"]])
            lm = LoadedGLB(tmp)
            gltf = lm.gltf
            anims = {a["name"] for a in gltf.get("animations", [])}
            assert CLIPS.issubset(anims), f"{kind} missing clips"
            pbr = gltf["materials"][0]["pbrMetallicRoughness"]
            assert "baseColorTexture" in pbr and "metallicRoughnessTexture" in pbr
            pos, _ = lm.pose("Idle", 0.2)
            assert np.all(np.isfinite(pos)) and np.ptp(pos) > 0.2
    # All prototype model_kinds must exist inside the archive as models/**.glb stems
    stems = {Path(k).stem for k in packed if k.startswith("models/") and k.endswith(".glb")}
    for pid, kind, *_ in (ea.building_prototype_entries() + ea.doodad_prototype_entries() + ea.destructible_prototype_entries()):
        assert kind in stems, f"{pid} model_kind {kind} not in archive GLBs"
    print(f"[DONE] environment pack verified in {time.time()-t0:.1f}s; archive GLB stems = {len(stems)}")


if __name__ == "__main__":
    raise SystemExit(main())
