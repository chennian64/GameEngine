"""Generate the High-Definition WCE art pack and package it as a WMAP v1 archive.

Outputs:
  - Loose files under assets/ (for directory mount / editor inspection)
  - assets/wce_hd_art.wmap (WMAP v1 archive with manifest.json, models/, textures/, ui/ entries)

For a full rebuild that still keeps the incremental equipment/class/boss batches, this script knows
about every builder (units, doodads, structures, NPCs); routine art additions should instead go
through the incremental packers (pack_*_art.py) so parallel batches are never dropped.

Usage:
  python tools/artgen/generate_hd.py
"""
from __future__ import annotations

import json
import math
import sys
import time
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))

from gltf_kit import LoadedGLB, render_loaded, render_mesh  # noqa: E402
from hd_models import build_footman_hd  # noqa: E402
from hd_models_extra import EXTRA_BUILDERS, EXTRA_DOODAD_BUILDERS  # noqa: E402
from world_props import EXTRA_WORLD_PROPS, PROP_CATEGORIES  # noqa: E402
from buildings import CHARACTER_BUILDERS, STRUCTURE_BUILDERS, STRUCTURE_CATEGORIES, SUMMON_BUILDERS  # noqa: E402
from textures import (  # noqa: E402
    make_all_icons,
    make_cursors,
    make_flipbook,
    make_projectile_sprites,
    save_terrain_set,
)
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402

ASSETS = ROOT / "assets"

UNIT_BUILDERS = {"footman": build_footman_hd, **EXTRA_BUILDERS}
DOODAD_BUILDERS = {**EXTRA_DOODAD_BUILDERS, **EXTRA_WORLD_PROPS}

FX_SPECS = ["frost_nova", "thunder_clap", "war_drums", "heal_burst", "blood_hit", "impact_spark"]
ABILITY_ICON_MAP = {
    "ability.base.frost_nova": "abilities/frost_nova",
    "ability.base.thunder_clap": "abilities/thunder_clap",
}
BUFF_ICON_MAP = {
    "buff.base.frost_slow": "buffs/frost_slow",
    "buff.base.war_drums": "buffs/war_drums",
}


def make_hd_portrait(mesh: LoadedGLB, out_path: Path, size=256, is_structure=False, is_prop=False, kind=None):
    """Clean front-facing bust portrait: arms relaxed to sides, weapons/shields/visor excluded so face is clear."""
    if kind is None:
        kind = out_path.stem.replace("_512", "")
    if is_structure or is_prop or kind in ("tower", "frost_tower"):
        pos, _ = mesh.pose("Idle", 0.2)
        im_arr = render_mesh(pos, mesh.col, mesh.idx, out_size=512, yaw=0.48, pitch=0.34, zoom=0.88, bg=(20, 26, 38, 255))
    else:
        ov = {
            "Hips": (0, 0, 0), "Spine": (0, 0, 0), "Chest": (0, 0, 0), "Neck": (0, 0, 0),
            "Head": (0.02, -0.06, 0),
            "Arm_L": (-0.25, 0.2, 0.32), "Forearm_L": (-0.5, 0, 0.15), "Hand_L": (0, 0, 0),
            "Arm_R": (-0.25, -0.2, -0.32), "Forearm_R": (-0.5, 0, -0.15), "Hand_R": (0, 0, 0),
            "Clavicle_L": (0, -0.06, 0.04), "Clavicle_R": (0, 0.06, -0.04),
            "Thigh_L": (0, 0, 0.04), "Thigh_R": (0, 0, -0.04), "Shin_L": (0, 0, 0), "Shin_R": (0, 0, 0),
        }
        pos, nrm = mesh.pose("Idle", 0.0, override_rot=ov)
        hy_j = float(mesh.joint_world_pos("Head", "Idle", 0.0, override_rot=ov)[1])
        nodes = mesh.gltf["nodes"]
        name_to_node = {nd["name"]: ni for ni, nd in enumerate(nodes)}

        def rest_pos(ni):
            t = np.array(nodes[ni].get("translation", [0, 0, 0]), float)
            for p_idx, nd in enumerate(nodes):
                if ni in nd.get("children", []):
                    return rest_pos(p_idx) + t
            return t

        hl_rest = rest_pos(name_to_node["Hand_L"])
        hr_rest = rest_pos(name_to_node["Hand_R"])
        hd_rest_y = rest_pos(name_to_node["Head"])[1]
        x0 = mesh.pos0
        shield_bind = (x0[:, 0] < hl_rest[0] - 0.035) & (np.abs(x0[:, 1] - hl_rest[1]) < 0.48) & (np.abs(x0[:, 2]) < 0.34)
        sword_bind = (np.abs(x0[:, 0] - hr_rest[0]) < 0.22) & (x0[:, 2] > hr_rest[2] + 0.12) & (x0[:, 1] > hr_rest[1] - 0.15) & (x0[:, 1] < hr_rest[1] + 0.35)
        bow_bind = (np.abs(x0[:, 0] - hl_rest[0]) < 0.1) & (np.abs(x0[:, 1] - hl_rest[1]) < 0.85) & (np.abs(x0[:, 1] - hl_rest[1]) > 0.16) & (x0[:, 1] > hl_rest[1] - 0.25)
        if kind == "footman":
            visor_bind = (np.abs(x0[:, 0]) < 0.135) & (x0[:, 2] > 0.135) & (x0[:, 1] > hd_rest_y + 0.12) & (x0[:, 1] < hd_rest_y + 0.27)
        else:
            visor_bind = np.zeros(len(x0), bool)
        drop_v = shield_bind | sword_bind | bow_bind | visor_bind
        tris = mesh.idx.reshape(-1, 3)
        keep_idx = tris[~(drop_v[tris[:, 0]] | drop_v[tris[:, 1]] | drop_v[tris[:, 2]])].ravel()

        cfg = {
            "footman": (0.31, 0.80, 0.14),
            "archer": (0.26, 0.74, 0.14),
            "hero": (0.28, 0.80, 0.12),
            "ghoul": (0.24, 0.68, 0.18),
            "ogre": (0.34, 0.96, 0.14),
        }
        top_off, win_h, yaw = cfg.get(kind, (0.26, 0.75, 0.14))
        center_y = (hy_j + top_off) - win_h * 0.5
        im_arr = render_mesh(pos, mesh.col, keep_idx, out_size=512, yaw=yaw, pitch=0.05,
                             bg=(20, 26, 38, 255), center_y=center_y, scale_px=512.0 / win_h,
                             uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    im = Image.fromarray(im_arr)
    arr = np.asarray(im).copy().astype(np.float32)
    yy, xx = np.mgrid[0:512, 0:512] / 511.0
    vig = 1.0 - 0.28 * np.clip(((xx - 0.5) ** 2 + (yy - 0.5) ** 2) * 2.0, 0, 1)
    arr[..., :3] *= vig[..., None]
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8))
    draw = ImageDraw.Draw(im)
    draw.rounded_rectangle([4, 4, 507, 507], radius=48, outline=(214, 188, 120, 255), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def generate_hd():
    t_start = time.time()

    # Build models in memory + write loose files under assets/
    models_meta = {}
    thumb_sources = {}
    glb_bytes_for_pack = {}  # archive_entry_path -> bytes

    for kind, builder in UNIT_BUILDERS.items():
        t0 = time.time()
        rm = builder()
        rel = f"models/units/{kind}.glb"
        out_path = ASSETS / rel
        rm.save_glb(out_path)
        raw = out_path.read_bytes()
        glb_bytes_for_pack[rel] = raw

        lm = LoadedGLB(out_path)
        port_rel = f"ui/portraits/{kind}.png"
        is_struct = kind in ("tower", "frost_tower")
        make_hd_portrait(lm, ASSETS / port_rel, size=256, is_structure=is_struct, kind=kind)
        # High-res 512 portrait as bonus for hero selection screen
        make_hd_portrait(lm, ASSETS / f"ui/portraits/{kind}_512.png", size=512, is_structure=is_struct, kind=kind)

        thumb_rel = f"previews/thumbs/{kind}.png"
        tp = ASSETS / thumb_rel
        tp.parent.mkdir(parents=True, exist_ok=True)
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.16 if not is_struct else 0.3,
                                      zoom=0.94, bg=(22, 28, 38, 255))).save(tp)
        thumb_sources[kind] = lm

        anims = {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()}
        scale_hint, col_r = 1.0, 0.45
        if is_struct:
            scale_hint, col_r = 1.25, 0.85
        elif kind == "hero":
            scale_hint, col_r = 1.2, 0.48
        elif kind == "ogre":
            scale_hint, col_r = 1.1, 0.62

        models_meta[kind] = {
            "path": rel,
            "animations": anims,
            "bones": len(rm.joint_names),
            "joint_names": rm.joint_names,
            "vertices": int(len(rm.geo.pos)),
            "triangles": int(len(rm.geo.indices) // 3),
            "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"],
            "default_scale": scale_hint,
            "collision_radius": col_r,
            "thumbnail": thumb_rel,
            "portrait": port_rel,
            "portrait_512": f"ui/portraits/{kind}_512.png",
        }
        print(f"[HD] {kind:12s} {len(rm.geo.pos):6d} verts, {len(rm.geo.indices)//3:6d} tris, "
              f"{len(rm.joint_names)} bones, {time.time()-t0:.1f}s", flush=True)

    # Structures (buildings) and extra NPC characters
    structures_meta = {}
    characters_meta = {}
    for section_name, registry, subdir, target in (
        ("structures", STRUCTURE_BUILDERS, "models/structures", structures_meta),
        ("characters_extra", {**CHARACTER_BUILDERS, **SUMMON_BUILDERS}, "models/units", characters_meta),
    ):
        for kind, builder in registry.items():
            rm = builder()
            rel = f"{subdir}/{kind}.glb"
            out_path = ASSETS / rel
            out_path.parent.mkdir(parents=True, exist_ok=True)
            rm.save_glb(out_path)
            glb_bytes_for_pack[rel] = out_path.read_bytes()
            lm = LoadedGLB(out_path)
            is_struct = section_name == "structures"
            port_rel = f"ui/portraits/{kind}.png"
            make_hd_portrait(lm, ASSETS / port_rel, size=256, is_structure=is_struct, kind=kind)
            make_hd_portrait(lm, ASSETS / f"ui/portraits/{kind}_512.png", size=512, is_structure=is_struct, kind=kind)
            thumb_rel = f"previews/thumbs/{kind}.png"
            (ASSETS / thumb_rel).parent.mkdir(parents=True, exist_ok=True)
            Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65,
                                          pitch=0.3 if is_struct else 0.14, zoom=0.94,
                                          bg=(22, 28, 38, 255))).save(ASSETS / thumb_rel)
            target[kind] = {
                "path": rel,
                "category": STRUCTURE_CATEGORIES.get(kind, "npc"),
                "thumbnail": thumb_rel,
                "portrait": port_rel,
                "portrait_512": f"ui/portraits/{kind}_512.png",
                "icon": f"ui/icons/units/{kind}.png",
                "vertices": int(len(rm.geo.pos)),
                "triangles": int(len(rm.geo.indices) // 3),
                "bones": len(rm.joint_names),
                "joint_names": list(rm.joint_names),
                "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
                "default_scale": 1.0,
                "collision_radius": 1.2 if is_struct else 0.5,
            }
            print(f"[{'STRUCT' if is_struct else 'NPC'}] {kind:12s} {len(rm.geo.pos):6d} verts, "
                  f"{len(rm.geo.indices)//3:6d} tris", flush=True)

    # Doodads
    doodad_kinds = {}
    for kind, builder in DOODAD_BUILDERS.items():
        rm = builder()
        rel = f"models/doodads/{kind}.glb"
        out_path = ASSETS / rel
        rm.save_glb(out_path)
        glb_bytes_for_pack[rel] = out_path.read_bytes()
        lm = LoadedGLB(out_path)
        thumb_rel = f"previews/thumbs/{kind}.png"
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65, pitch=0.3, zoom=0.94,
                                      bg=(22, 28, 38, 255))).save(ASSETS / thumb_rel)
        doodad_kinds[kind] = {
            "path": rel,
            "category": PROP_CATEGORIES.get(kind, "tree" if "tree" in kind else kind),
            "thumbnail": thumb_rel,
            "vertices": int(len(rm.geo.pos)),
            "triangles": int(len(rm.geo.indices) // 3),
            "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
        }

    # Palette grouping: legacy aggregate kinds ("tree"/"rock"/"pillar") plus one entry per prop,
    # so tools can list every placeable decoration kind straight from the catalog.
    by_placement_kind = {kind: [meta["path"]] for kind, meta in doodad_kinds.items()}
    by_placement_kind["tree"] = [doodad_kinds[k]["path"] for k in ("pine_tree", "oak_tree", "dead_tree")
                                 if k in doodad_kinds]

    # Terrain textures & FX & Icons & Cursors (reuse tested generators)
    tmeta = save_terrain_set(ASSETS / "textures" / "terrain")
    fx_dir = ASSETS / "textures" / "fx"
    fx_dir.mkdir(parents=True, exist_ok=True)
    fx_meta = {}
    for name in FX_SPECS:
        info = make_flipbook(name, fx_dir, frame_size=256, cols=4, rows=4, fps=30)
        fx_meta[name] = info
    proj_meta = make_projectile_sprites(fx_dir)
    make_all_icons(ASSETS / "ui" / "icons")
    cursors_meta = make_cursors(ASSETS / "ui" / "cursors")

    # Collect archive entries for textures, ui & palette thumbnails (excluding large contact-sheet previews
    # and old top-level asset_manifest.json). Keep previews/thumbs included so doodad/model thumbnails
    # generated above are actually packed and not left as disk-only references.
    archive_entries = dict(glb_bytes_for_pack)
    for sub in ("textures", "ui", "previews/thumbs"):
        for p in sorted((ASSETS / sub).rglob("*")):
            if p.is_file():
                rel = p.relative_to(ASSETS).as_posix()
                archive_entries[rel] = p.read_bytes()

    # Build catalog (archive-relative paths; prefix with "assets/" when reading from loose directory)
    catalog = {
        "art_pack_version": 2,
        "style": "HD Stylized Fantasy RTS (PBR textured, 4-bone smooth skinned, embedded atlases)",
        "coordinate_convention": {
            "up_axis": "+Y",
            "forward_axis": "+Z",
            "sim_to_world_3d": "(sim_x, terrain_height + height_offset, sim_y)",
            "facing_yaw_note": "Use yaw = atan2(dir.x, dir.z) or align model +Z to facing direction.",
            "gltf_color_space": "baseColorTexture in sRGB; metallicRoughnessTexture G=roughness B=metallic; COLOR_0 multiplies baseColor.",
        },
        "default_model_kind": "footman",
        "models": models_meta,
        "structures": structures_meta,
        "characters_extra": characters_meta,
        "doodads": {
            "kinds": doodad_kinds,
            "by_placement_kind": by_placement_kind,
        },
        "terrain": {
            "splat_channels": ["grass", "dirt", "stone", "snow"],
            "layers": {
                k: {"albedo": v["albedo"], "normal": v["normal"], "tile_world_size": 4.0}
                for k, v in tmeta.items()
            },
            "noise": "textures/fx/noise.png",
        },
        "fx": fx_meta,
        "fx_aliases": {
            "EffectBurst": "impact_spark",
            "AttackSwing": "blood_hit",
            "UnitDied": "impact_spark",
            "frost_nova": "frost_nova",
            "frost": "frost_nova",
            "thunder_clap": "thunder_clap",
            "thunder": "thunder_clap",
            "war_drums": "war_drums",
            "heal": "heal_burst",
            "blood": "blood_hit",
        },
        "projectiles": proj_meta,
        "ui": {
            "icons": {},
            "cursors": cursors_meta,
        },
        "prototypes": {},
    }

    # Icon catalog (archive-relative paths)
    for sub in ("units", "abilities", "buffs", "commands"):
        for p in sorted((ASSETS / "ui" / "icons" / sub).glob("*.png")):
            key = f"{sub}/{p.stem}"
            catalog["ui"]["icons"][key] = p.relative_to(ASSETS).as_posix()

    # Bind builtin prototypes
    builtin_path = ROOT / "schemas" / "builtin_prototypes.json"
    if builtin_path.exists():
        bj = json.loads(builtin_path.read_text(encoding="utf-8"))
        for obj in bj.get("objects", []):
            f = obj.get("fields", {})
            pid = obj["id"]
            k = obj.get("kind")
            if k == "unit":
                mk = f.get("model_kind", "footman")
                if mk not in models_meta:
                    mk = "footman"
                catalog["prototypes"][pid] = {
                    "model_kind": mk,
                    "model": catalog["models"][mk]["path"],
                    "icon": f"ui/icons/units/{mk}.png" if f"units/{mk}" in catalog["ui"]["icons"] else "ui/icons/units/default.png",
                    "portrait": f"ui/portraits/{mk}.png",
                    "scale": f.get("scale", 1.0),
                    "tint_hex": f.get("color_hex", "#3b82f6"),
                }
            elif k == "ability":
                ic_key = ABILITY_ICON_MAP.get(pid, "abilities/frost_nova" if "frost" in pid else (
                    "abilities/thunder_clap" if "thunder" in pid else "abilities/war_drums"))
                fx_key = "frost_nova" if "frost" in pid else ("thunder_clap" if "thunder" in pid else "war_drums")
                catalog["prototypes"][pid] = {"icon": f"ui/icons/{ic_key}.png", "cast_fx": fx_key}
            elif k == "buff":
                ic_key = BUFF_ICON_MAP.get(pid, "buffs/war_drums" if "war" in pid else "buffs/frost_slow")
                catalog["prototypes"][pid] = {"icon": f"ui/icons/{ic_key}.png"}

    # Buildings / NPCs that own a dedicated model kind (schema also carries model_kind once patched)
    from buildings import PROTO_MODEL_KINDS
    for pid, kind in PROTO_MODEL_KINDS.items():
        if kind not in structures_meta and kind not in characters_meta:
            continue
        entry = catalog["prototypes"].setdefault(pid, {})
        sub = "models/structures" if kind in structures_meta else "models/units"
        entry.update({
            "model_kind": kind,
            "model": f"{sub}/{kind}.glb",
            "icon": f"ui/icons/units/{kind}.png",
            "portrait": f"ui/portraits/{kind}.png",
        })

    # Build WMAP archive identical in layout to azeroth_bastion_td.wmap:
    # root-relative entries + manifest.json containing format_version, name, author, sha256 map
    wmap = WmapBuilder()
    for rel, data in archive_entries.items():
        wmap.add_file(rel, data)

    sha_table = {rel: sha256_hex(data) for rel, data in sorted(archive_entries.items())}
    manifest = {
        # Reference-compatible fields (same keys as azeroth_bastion_td.wmap/manifest.json)
        "format_version": 1,
        "name": "WCE HD Art Pack",
        "author": "WCE Procedural ArtGen",
        "rng_seed": 20261225,
        "sha256": sha_table,
        # Art catalog fields consumed by renderer/editor art loader
        "package_type": "art_pack",
        "art_catalog": catalog,
    }
    wmap.add_json("manifest.json", manifest)

    wmap_out = ASSETS / "wce_hd_art.wmap"
    info = wmap.save(wmap_out)
    print(f"[WMAP] Wrote {wmap_out} ({info['size_bytes'] / 1024 / 1024:.2f} MiB, {info['entries'] + 1} entries)")

    # Also save loose catalog JSON with VFS directory paths ("assets/..." prefixed) for loose mounting convenience
    loose_catalog = json.loads(json.dumps(catalog))
    _prefix_strings(loose_catalog, "assets/")
    loose_manifest = {
        "format_version": 1,
        "name": "WCE HD Art Pack",
        "author": "WCE Procedural ArtGen",
        "package_type": "art_pack",
        "wmap_archive": "assets/wce_hd_art.wmap",
        "sha256": {f"assets/{k}": v for k, v in sha_table.items()},
        "art_catalog": loose_catalog,
    }
    (ASSETS / "asset_manifest.json").write_text(json.dumps(loose_manifest, indent=2, ensure_ascii=False), encoding="utf-8")

    # Render overview previews from final saved GLBs
    save_hd_previews(models_meta, doodad_kinds, catalog)
    print(f"[DONE] HD generation completed in {time.time() - t_start:.1f}s")
    return wmap_out


def _prefix_strings(obj, prefix):
    if isinstance(obj, dict):
        for k, v in list(obj.items()):
            if isinstance(v, str) and (v.startswith(("models/", "textures/", "ui/"))):
                obj[k] = prefix + v
            else:
                _prefix_strings(v, prefix)
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            if isinstance(v, str) and v.startswith(("models/", "textures/", "ui/")):
                obj[i] = prefix + v
            else:
                _prefix_strings(v, prefix)


def save_hd_previews(models_meta, doodad_kinds, catalog):
    prev = ASSETS / "previews"
    prev.mkdir(parents=True, exist_ok=True)

    # 1. HD model lineup (clean 3/4 + rear 3/4)
    kinds = list(models_meta.keys()) + list(doodad_kinds.keys())
    S = 420
    cols = 3
    rows = math.ceil(len(kinds) / cols)
    sheet = Image.new("RGBA", (cols * S * 2, rows * (S + 26)), (20, 24, 32, 255))
    d = ImageDraw.Draw(sheet)
    for i, kind in enumerate(kinds):
        rel = models_meta[kind]["path"] if kind in models_meta else doodad_kinds[kind]["path"]
        m = LoadedGLB(ASSETS / rel)
        is_b = "tower" in kind or kind in doodad_kinds
        im1 = Image.fromarray(render_loaded(m, "Idle", 0.2, out_size=S, yaw=0.72, pitch=0.3 if is_b else 0.13, zoom=0.94))
        im2 = Image.fromarray(render_loaded(m, "Idle", 0.2, out_size=S, yaw=-0.7 if "tower" not in kind else -2.2,
                                            pitch=0.3 if is_b else 0.1, zoom=0.94))
        r, c = divmod(i, cols)
        sheet.paste(im1, (c * S * 2, r * (S + 26)))
        sheet.paste(im2, (c * S * 2 + S, r * (S + 26)))
        d.text((c * S * 2 + 10, r * (S + 26) + S + 6), f"{kind}  ({models_meta.get(kind, doodad_kinds.get(kind))['triangles']} tris)",
               fill=(230, 235, 245))
    sheet.convert("RGB").save(prev / "models_overview.png")

    # 2. Animation overview strip
    samples = {
        "footman": [("Idle", 0.4), ("Move", 0.18), ("Attack", 0.3), ("Attack", 0.4), ("Cast", 0.45), ("Dead", 1.0)],
        "archer": [("Idle", 0.4), ("Move", 0.18), ("Attack", 0.4), ("Attack", 0.52), ("Cast", 0.45), ("Dead", 1.0)],
        "hero": [("Idle", 0.4), ("Move", 0.18), ("Attack", 0.3), ("Attack", 0.4), ("Cast", 0.45), ("Dead", 1.0)],
        "ghoul": [("Idle", 0.4), ("Move", 0.18), ("Attack", 0.23), ("Attack", 0.34), ("Cast", 0.45), ("Dead", 0.9)],
        "ogre": [("Idle", 0.4), ("Move", 0.22), ("Attack", 0.45), ("Attack", 0.62), ("Cast", 0.5), ("Dead", 1.1)],
        "tower": [("Idle", 0.5), ("Attack", 0.15), ("Attack", 0.3), ("Dead", 0.5), ("Dead", 1.2), ("Idle", 0.5)],
        "frost_tower": [("Idle", 0.5), ("Attack", 0.2), ("Cast", 0.6), ("Dead", 0.6), ("Dead", 1.15), ("Idle", 0.5)],
    }
    W = 360
    strip = Image.new("RGBA", (7 * W, len(samples) * (W + 24)), (20, 24, 32, 255))
    sd = ImageDraw.Draw(strip)
    for r, (kind, items) in enumerate(samples.items()):
        m = LoadedGLB(ASSETS / models_meta[kind]["path"])
        im0 = Image.fromarray(render_loaded(m, "Idle", 0.2, out_size=W, yaw=0.45, pitch=0.1, zoom=1.0))
        strip.paste(im0, (0, r * (W + 24)))
        sd.text((8, r * (W + 24) + W + 4), f"{kind}: Idle", fill=(230, 235, 245))
        for c, (cn, t) in enumerate(items):
            pos, _ = m.pose(cn, t)
            im = Image.fromarray(render_loaded(m, cn, t, out_size=W, yaw=0.75, pitch=0.18, zoom=0.95))
            strip.paste(im, ((c + 1) * W, r * (W + 24)))
            sd.text(((c + 1) * W + 8, r * (W + 24) + W + 4), f"{cn} {t:.2f}s", fill=(230, 235, 245))
    strip.convert("RGB").save(prev / "animation_poses.png")

    # 3. UI overview (portraits + icons)
    ui_img = Image.new("RGB", (1100, 700), (22, 27, 36))
    ud = ImageDraw.Draw(ui_img)
    pnames = list(models_meta.keys())
    for i, k in enumerate(pnames):
        im = Image.open(ASSETS / f"ui/portraits/{k}.png").convert("RGB").resize((140, 140), Image.Resampling.LANCZOS)
        ui_img.paste(im, (16 + i * 152, 16))
        ud.text((16 + i * 152 + 10, 162), k, fill=(230, 235, 245))
    icons = catalog["ui"]["icons"]
    for i, (key, rel) in enumerate(sorted(icons.items())):
        im = Image.open(ASSETS / rel).convert("RGBA").resize((80, 80), Image.Resampling.LANCZOS)
        x, y = 16 + (i % 11) * 96, 196 + (i // 11) * 104
        ui_img.paste(im, (x, y), im)
        ud.text((x, y + 84), key.split("/")[-1][:12], fill=(215, 222, 232))
    ui_img.save(prev / "ui_overview.png")


def verify_hd(wmap_path: Path):
    """Verify .wmap via Python parser + check every GLB inside the archive."""
    entries = read_wmap(wmap_path, verify=True)
    assert "manifest.json" in entries
    import tempfile
    m = json.loads(entries["manifest.json"].decode("utf-8"))
    assert m["format_version"] == 1
    assert m["package_type"] == "art_pack"
    cat = m["art_catalog"]

    # Verify manifest sha256 table covers every non-manifest entry and matches
    sha_table = m["sha256"]
    for k, data in entries.items():
        if k == "manifest.json":
            continue
        assert k in sha_table, f"{k} missing from manifest.sha256"
        assert sha_table[k] == sha256_hex(data), f"{k} sha mismatch"

    expected_clips = {"Idle", "Move", "Attack", "Cast", "Dead"}
    with tempfile.TemporaryDirectory() as td:
        for kind, meta in cat["models"].items():
            data = entries[meta["path"]]
            tmp = Path(td) / f"{kind}.glb"
            tmp.write_bytes(data)
            lm = LoadedGLB(tmp)
            gltf = lm.gltf
            anims = {a["name"] for a in gltf.get("animations", [])}
            assert expected_clips.issubset(anims), f"{kind} missing clips {expected_clips - anims}"
            assert "baseColorTexture" in gltf["materials"][0]["pbrMetallicRoughness"], f"{kind} lacks PBR baseColor"
            assert "metallicRoughnessTexture" in gltf["materials"][0]["pbrMetallicRoughness"], f"{kind} lacks MR texture"
            assert meta["vertices"] >= 15000, f"{kind} too low vertex count {meta['vertices']}"
            for cn in expected_clips:
                pos, _ = lm.pose(cn, 0.3)
                assert np.all(np.isfinite(pos)) and np.ptp(pos) > 0.3, f"{kind} degenerate {cn}"
        for dkind in cat["doodads"]["kinds"].values():
            tmp = Path(td) / "d.glb"
            tmp.write_bytes(entries[dkind["path"]])
            lm = LoadedGLB(tmp)
            anims = {a["name"] for a in lm.gltf.get("animations", [])}
            assert expected_clips.issubset(anims)

        # Buildings and extra NPCs: same clip/PBR contract, lower poly budget than hero units
        for section in ("structures", "characters_extra"):
            for kind, meta in cat.get(section, {}).items():
                assert meta["path"] in entries, f"{section}/{kind} missing from archive"
                tmp = Path(td) / f"{section}_{kind}.glb"
                tmp.write_bytes(entries[meta["path"]])
                lm = LoadedGLB(tmp)
                gltf = lm.gltf
                anims = {a["name"] for a in gltf.get("animations", [])}
                assert expected_clips.issubset(anims), f"{kind} missing clips {expected_clips - anims}"
                pbr = gltf["materials"][0]["pbrMetallicRoughness"]
                assert "baseColorTexture" in pbr, f"{kind} lacks PBR baseColor"
                assert "metallicRoughnessTexture" in pbr, f"{kind} lacks MR texture"
                assert meta["vertices"] >= 2000, f"{section}/{kind} too low vertex count {meta['vertices']}"
                for cn in ("Idle", "Attack", "Dead"):
                    pos, _ = lm.pose(cn, 0.3)
                    assert np.all(np.isfinite(pos)) and np.ptp(pos) > 0.05, f"{section}/{kind} degenerate {cn}"

    # BGM loops referenced by the demo map must be real RIFF/WAVE payloads
    for rel in [p for p in entries if p.startswith("audio/bgm/") and p.endswith(".wav")]:
        data = entries[rel]
        assert data[:4] == b"RIFF" and data[8:12] == b"WAVE", f"{rel} is not a WAV file"
        assert len(data) > 44100, f"{rel} is suspiciously short ({len(data)} bytes)"
    print(f"[VERIFY OK] wce_hd_art.wmap passed SHA-256, GLB skin, PBR texture and clip checks ({len(entries)} entries).")
    return True


if __name__ == "__main__":
    wp = generate_hd()
    ok = verify_hd(wp)
    sys.exit(0 if ok else 1)
