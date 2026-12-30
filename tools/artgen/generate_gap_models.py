"""Generate missing base destructible HD GLBs and dedicated mount HD GLBs.

Adds to `assets/wce_hd_art.wmap` (and disk `assets/models/...`):
  - models/destructibles/{gate,chest,barrel}.glb
      SceneRenderer::resolveInteractableHdModel already prefers a packed GLB with the exact
      model_kind over the procedural fallback box meshes. Dimensions match the procedural
      silhouettes (gate ~2.4w x 2.3h at scale 1, chest ~1.0w, barrel ~1.1h) so prototype
      `scale` values (gate 1.35, chest 1.15, barrel 0.95) keep their intended footprint.
  - models/mounts/{mount_steed,mount_armored_warhorse,mount_swift_wolf}.glb
      Quadruped rigs with Idle / Move / Attack / Cast / Dead clips. Saddle-top height in local
      space equals mount `rider_height` so the rider root (lifted by rider_height * mount_scale
      * unit_scale) sits directly on the saddle. Keys contain "armored"/"wolf" so the distant
      fallback tint (isWolf / isArmored in SceneRenderer) also matches.

Deterministic (fixed seeds, no hash()).
Usage:
  python tools/artgen/generate_gap_models.py
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from environment_assets import _atlas_bundle, _env_clips, _new_model, _merlons  # noqa: E402
from buildings import _barrel, _beam, _box, _slab, tex_water  # noqa: E402
from materials import Atlas, make_cloth, make_fur, make_gold, make_leather, make_steel  # noqa: E402
from gltf_kit import LoadedGLB, RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate, render_mesh  # noqa: E402
from hd_common import WHITE as W  # noqa: E402
from generate_hd import verify_hd  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402


# ---------------------------------------------------------------------------
# 3 base destructibles
# ---------------------------------------------------------------------------

def build_gate():
    rm, R = _new_model("gate", "building", 3101)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.6, 0), root)
    door_l = rm.add_joint("Door_L", (-0.72, 0.9, 0.0), body)
    door_r = rm.add_joint("Door_R", (0.72, 0.9, 0.0), body)
    g = rm.geo
    # Twin stone bastion pillars with bevelled plinths & capitals (matches fallback footprint ±1.38)
    for sx in (-1, 1):
        px = sx * 1.08
        _box(g, (px, 1.15, 0), (0.60, 2.30, 0.84), body, R, "stone", r=0.035)
        _box(g, (px, 0.14, 0), (0.74, 0.28, 0.96), body, R, "stone_dark", r=0.03)
        _box(g, (px, 2.26, 0), (0.72, 0.16, 0.94), body, R, "stone_dark", r=0.02)
        # Pillar iron bands
        for yy in (0.65, 1.65):
            _box(g, (px, yy, 0.43), (0.62, 0.08, 0.04), body, R, "iron", r=0.01)
            _box(g, (px, yy, -0.43), (0.62, 0.08, 0.04), body, R, "iron", r=0.01)
        # Torch sconce on front face
        _box(g, (px, 1.42, 0.50), (0.14, 0.22, 0.12), body, R, "iron", r=0.02)
        g.add_sphere((px, 1.62, 0.52), 0.11, W, body, rings=6, segs=8, region=R["ember"])
    # Heavy lintel + crenellated battlements (total height ~2.55)
    _box(g, (0, 2.06, 0), (2.76, 0.48, 0.88), body, R, "stone_dark", r=0.03)
    _box(g, (0, 2.28, 0), (2.86, 0.10, 0.98), body, R, "stone", r=0.02)
    _merlons(g, 0.0, 2.33, 0.0, 2.7, 0.8, body, R, "stone")
    # Portcullis iron grate behind the wooden leaves
    for i in range(-5, 6):
        g.add_tube([(i * 0.14, 0.05, -0.14), (i * 0.14, 1.84, -0.14)], [0.016, 0.016], 6, W, body, region=R["iron"])
    for yy in (0.4, 0.9, 1.4):
        _box(g, (0, yy, -0.14), (1.56, 0.04, 0.04), body, R, "iron", r=0.005)
    # Two reinforced door leaves hinged on Door_L / Door_R joints (bind-space world coords)
    for jt, sx in ((door_l, -1), (door_r, 1)):
        cx = sx * 0.36  # world center: hinge at sx*0.72, leaf extends toward x=0
        _box(g, (cx, 0.90, 0.04), (0.70, 1.76, 0.18), jt, R, "plank", r=0.02)
        for yy in (0.28, 0.90, 1.52):
            _box(g, (cx, yy, 0.14), (0.68, 0.10, 0.05), jt, R, "iron", r=0.01)
        for vx in (-0.23, 0.23):
            _box(g, (cx + vx, 0.90, 0.13), (0.07, 1.70, 0.04), jt, R, "timber", r=0.01)
        # Vertical iron studs
        for yy in (0.55, 1.25):
            g.add_sphere((cx, yy, 0.145), 0.024, W, jt, rings=4, segs=6, region=R["iron"])
    # Central lock plate + gold emblem
    _box(g, (0, 0.92, 0.17), (0.26, 0.32, 0.08), body, R, "gold", r=0.015)
    g.add_sphere((0, 0.92, 0.22), 0.06, W, body, rings=6, segs=8, region=R["crystal"])
    rm.add_clip("Idle", 4.6, 12, lambda t: {"Body": (0, 0, 0)})
    rm.add_clip("Move", 4.6, 12, lambda t: {"Body": (0, 0, 0)})

    def attack(t):
        p = t / 0.7
        a = math.sin(math.pi * min(1.0, p)) * 0.45
        return {"Door_L": (0, -a, 0), "Door_R": (0, a, 0), "Body": (0.015 * math.sin(p * math.pi * 6), 0, 0)}

    rm.add_clip("Attack", 0.7, 20, attack)
    rm.add_clip("Cast", 1.2, 16, lambda t: {"Door_L": (0, -0.9 * (t / 1.2), 0), "Door_R": (0, 0.9 * (t / 1.2), 0)})

    def dead(t):
        p = min(1.0, t / 1.25)
        e = p * p
        return {"Body": (0.22 * e, 0, 0), "Door_L": (0, -1.25 * e, 0), "Door_R": (0, 1.25 * e, 0),
                "__root_offset__": (0, -0.45 * e, 0)}

    rm.add_clip("Dead", 1.25, 20, dead)
    return rm


def build_chest():
    rm, R = _new_model("chest", "building", 3102)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.3, 0), root)
    lid = rm.add_joint("Top", (0, 0.56, -0.40), body)
    g = rm.geo
    # Local dims: width 1.05, depth 0.74, height ~0.86 (sc * 1.15 => ~1.2w x 1.0h in world)
    _box(g, (0, 0.28, 0), (1.04, 0.56, 0.72), body, R, "plank", r=0.03)
    _box(g, (0, 0.04, 0), (1.10, 0.08, 0.78), body, R, "timber", r=0.015)
    # Arched lid dome hinged at back-top
    def dome(u, v):
        a = v * math.pi
        return ((u - 0.5) * 1.08, 0.56 + math.sin(a) * 0.30, math.cos(a) * 0.38)

    g.add_surface(dome, None, 8, 18, W, lid, region=R["plank"])
    # Flat lid bottom board + gold rim trim
    _box(g, (0, 0.55, 0.0), (1.06, 0.05, 0.76), lid, R, "timber", r=0.01)
    for x in (-0.36, 0.0, 0.36):
        for z in (-0.37, 0.37):
            _box(g, (x, 0.28, z), (0.09, 0.54, 0.04), body, R, "gold", r=0.01)
        for i in range(10):
            a = i * math.pi / 9
            _slab(g, (x, 0.57 + math.sin(a) * 0.31, math.cos(a) * 0.39), (0.09, 0.10, 0.05), lid, R,
                  "gold", rot=mat_rot_x(a - math.pi * 0.5), r=0.01)
    # Front lock clasp + glowing keyhole gem + corner studs
    _box(g, (0, 0.50, 0.385), (0.22, 0.26, 0.06), body, R, "gold", r=0.012)
    g.add_sphere((0, 0.50, 0.42), 0.05, W, body, rings=6, segs=8, region=R["crystal"])
    for sx in (-1, 1):
        for yy in (0.12, 0.44):
            g.add_sphere((sx * 0.48, yy, 0.375), 0.028, W, body, rings=5, segs=7, region=R["gold"])
    # Scattered gold coins on floor in front
    for i in range(7):
        gx = -0.3 + i * 0.1
        g.add_revolve([(0.055, -0.01), (0.055, 0.01)], 10, W, body, region=R["gold"],
                      center=(gx, 0.015 + (i % 3) * 0.018, 0.52 + 0.06 * math.sin(i * 1.7)))

    rm.add_clip("Idle", 4.6, 12, lambda t: {"Body": (0, 0, 0), "Top": (0, 0, 0)})
    rm.add_clip("Move", 4.6, 12, lambda t: {"Body": (0, 0, 0), "Top": (0, 0, 0)})
    rm.add_clip("Attack", 0.7, 20, lambda t: {"Top": (-0.45 * math.sin(math.pi * t / 0.7), 0, 0),
                                             "Body": (0.04 * math.sin(t * 40), 0, 0)})
    rm.add_clip("Cast", 1.4, 16, lambda t: {"Top": (-1.05 * math.sin(math.pi * min(1.0, t / 0.6)), 0, 0)})

    def dead(t):
        p = min(1.0, t / 1.0)
        e = p * p
        return {"Body": (0.18 * e, 0, 0.12 * e), "Top": (-1.8 * e, 0, 0.2 * e), "__root_offset__": (0, -0.16 * e, 0)}

    rm.add_clip("Dead", 1.25, 20, dead)
    return rm


def build_barrel():
    rm, R = _new_model("barrel", "building", 3103)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.5, 0), root)
    g = rm.geo
    # Main powder barrel (~1.05 diameter, 1.05 high; matches fallback barrel radius 0.52, height 1.12)
    _barrel(g, (0, 0.0, 0), body, R, r=0.50, h=1.06, key="plank")
    # Bulging belly + wooden lid lid planks + extra iron hoops
    for yy in (0.14, 0.52, 0.92):
        r = 0.505 if yy != 0.52 else 0.515
        g.add_torus((0, yy, 0), r, 0.028, (0, 1, 0), W, body, segs_R=24, segs_r=7, region=R["iron"])
    # Top bung plug, fuse cord and sparking ember + skull hazard emblem
    g.add_revolve([(0.09, 0.0), (0.09, 0.05)], 10, W, body, region=R["timber"], center=(0, 1.05, 0))
    g.add_tube([(0, 1.08, 0), (0.10, 1.20, 0.04), (0.22, 1.18, 0.10)], [0.022, 0.018, 0.014], 6, W, body, region=R["timber"])
    g.add_sphere((0.22, 1.20, 0.10), 0.055, W, body, rings=6, segs=8, region=R["ember"])
    # Red hazard band with painted diamond marks
    g.add_torus((0, 0.70, 0), 0.49, 0.022, (0, 1, 0), W, body, segs_R=24, segs_r=5, region=R["cloth_red"])
    for k in range(4):
        a = k * math.pi * 0.5 + math.pi * 0.25
        px, pz = math.cos(a) * 0.50, math.sin(a) * 0.50
        _box(g, (px, 0.70, pz), (0.14, 0.14, 0.02), body, R, "cloth_red", r=0.01)
    # Side small keg & powder sack at base (adds silhouette richness)
    _barrel(g, (0.62, 0.0, -0.12), root, R, r=0.20, h=0.44, key="timber")
    _env_clips(rm, ["Body"], sway_amp=0.008, dead_tilt=-0.85, dead_sink=0.18)
    return rm


# ---------------------------------------------------------------------------
# Quadruped mounts (horse / armored warhorse / dire wolf)
# ---------------------------------------------------------------------------

def _quadruped_clips(rm, is_wolf=False):
    def idle(t, dur=2.6):
        w = 2 * math.pi * t / dur
        s = math.sin(w)
        return {
            "Pelvis": (s * 0.015, 0, 0), "Spine": (s * 0.02, 0, 0), "Chest": (s * 0.015, 0, 0),
            "Neck": (-0.03 + s * 0.04, math.sin(w * 0.5) * 0.05, 0),
            "Head": (0.03 + s * 0.03, math.sin(w * 0.5) * 0.08, 0),
            "Tail_1": (0.08, math.sin(w * 1.3) * 0.18, 0),
            "Tail_2": (0.06, math.sin(w * 1.3 - 0.6) * 0.2, 0),
            "Jaw": (0.0, 0, 0),
        }

    def move(t, dur=0.58 if not is_wolf else 0.52):
        w = 2 * math.pi * t / dur
        st = 0.62 if not is_wolf else 0.72
        return {
            "Pelvis": (math.sin(w * 2) * 0.05, 0, 0),
            "Spine": (math.cos(w) * 0.10, 0, 0), "Chest": (-math.cos(w) * 0.08, 0, 0),
            "Neck": (-0.05 + math.cos(w) * 0.08, 0, 0), "Head": (0.05 - math.cos(w) * 0.06, 0, 0),
            "Up_FL": (-math.sin(w) * st, 0, 0), "Lo_FL": (max(0.0, math.cos(w)) * 0.95, 0, 0), "Hoof_FL": (-0.1, 0, 0),
            "Up_FR": (-math.sin(w + 0.45) * st, 0, 0), "Lo_FR": (max(0.0, math.cos(w + 0.45)) * 0.95, 0, 0), "Hoof_FR": (-0.1, 0, 0),
            "Up_BL": (math.sin(w + 0.5) * st * 0.88, 0, 0), "Lo_BL": (-max(0.0, -math.cos(w + 0.5)) * 0.85, 0, 0), "Hoof_BL": (0.1, 0, 0),
            "Up_BR": (math.sin(w + 3.14) * st * 0.88, 0, 0), "Lo_BR": (-max(0.0, -math.cos(w + 3.14)) * 0.85, 0, 0), "Hoof_BR": (0.1, 0, 0),
            "Tail_1": (-0.15, math.sin(w) * 0.2, 0), "Tail_2": (-0.08, math.sin(w - 0.5) * 0.2, 0),
            "__root_offset__": (0, abs(math.sin(w)) * 0.055, 0),
        }

    def attack(t, dur=0.9):
        from hd_common import sample_keys
        p = t / dur
        return sample_keys([
            (0.0, idle(0.0)),
            (0.3, {"Spine": (-0.28, 0, 0), "Chest": (-0.35, 0, 0), "Neck": (-0.4, 0, 0), "Head": (-0.2, 0, 0),
                   "Up_FL": (-1.1, 0, 0), "Lo_FL": (1.1, 0, 0), "Up_FR": (-0.8, 0, 0), "Lo_FR": (0.9, 0, 0),
                   "__root_offset__": (0, 0.10, 0)}),
            (0.48, {"Spine": (0.18, 0, 0), "Chest": (0.22, 0, 0), "Neck": (0.32, 0, 0), "Head": (0.22, 0, 0),
                    "Jaw": (0.4 if is_wolf else 0.2, 0, 0), "Up_FL": (0.3, 0, 0), "Lo_FL": (0.0, 0, 0),
                    "Up_FR": (0.2, 0, 0), "Lo_FR": (0.0, 0, 0), "__root_offset__": (0, 0.02, 0)}),
            (1.0, idle(0.0)),
        ], p)

    def cast(t, dur=1.5):
        p = min(1.0, t / dur)
        lift = math.sin(math.pi * min(1.0, p * 1.15)) ** 0.8
        return {
            "Pelvis": (-0.32 * lift, 0, 0), "Spine": (-0.22 * lift, 0, 0), "Chest": (-0.2 * lift, 0, 0),
            "Neck": (-0.35 * lift, 0, 0), "Head": (-0.2 * lift, math.sin(t * 5) * 0.12 * lift, 0),
            "Jaw": (0.35 * lift, 0, 0),
            "Up_FL": (-0.8 * lift, 0, 0), "Lo_FL": (1.0 * lift, 0, 0),
            "Up_FR": (-0.65 * lift, 0, 0), "Lo_FR": (0.9 * lift, 0, 0),
            "__root_offset__": (0, 0.08 * lift, -0.05 * lift),
        }

    def dead(t, dur=1.1):
        p = min(1.0, t / (dur * 0.72))
        e = 1 - (1 - p) ** 3
        return {
            "Pelvis": (0, 0, 1.28 * e), "Spine": (0, 0, 0.14 * e), "Chest": (0, 0, 0.1 * e),
            "Neck": (0.28 * e, 0.22 * e, 0.15 * e), "Head": (0.35 * e, 0.3 * e, 0.2 * e),
            "Up_FL": (0.3 * e, 0, 0), "Up_FR": (0.2 * e, 0, 0), "Up_BL": (-0.25 * e, 0, 0), "Up_BR": (-0.2 * e, 0, 0),
            "__root_offset__": (0.12 * e, -0.16 * e, 0),
        }

    rm.add_clip("Idle", 2.6, 20, idle)
    rm.add_clip("Move", 0.58 if not is_wolf else 0.52, 30, move)
    rm.add_clip("Attack", 0.9, 24, attack)
    rm.add_clip("Cast", 1.5, 24, cast)
    rm.add_clip("Dead", 1.1, 24, dead)


def build_mount(kind: str):
    is_wolf = kind == "mount_swift_wolf"
    is_armored = kind == "mount_armored_warhorse"
    rm = RiggedModel(kind)
    atlas = Atlas(size=1024, rows=5, seed=4103 if is_wolf else (4102 if is_armored else 4101))
    if is_wolf:
        coat, mane_c, hoof_c, armor_c, trim_c, saddle_c = (96, 112, 132), (62, 74, 92), (38, 40, 48), (96, 118, 148), (210, 228, 248), (58, 44, 38)
    elif is_armored:
        coat, mane_c, hoof_c, armor_c, trim_c, saddle_c = (78, 70, 66), (38, 34, 32), (34, 32, 30), (142, 152, 168), (236, 192, 80), (128, 32, 32)
    else:
        coat, mane_c, hoof_c, armor_c, trim_c, saddle_c = (168, 112, 62), (92, 58, 30), (48, 38, 30), (186, 146, 78), (236, 194, 96), (46, 92, 168)

    atlas.add("coat", make_fur(256, coat), metallic=0.0, roughness=0.78)
    atlas.add("mane", make_fur(256, mane_c), metallic=0.0, roughness=0.85)
    atlas.add("hoof", make_steel(256, hoof_c, grime=0.3, rivets=False), metallic=0.3, roughness=0.6)
    atlas.add("armor", make_steel(256, armor_c, grime=0.15, rivets=True), metallic=0.78, roughness=0.34)
    atlas.add("trim", make_gold(256, trim_c), metallic=0.85, roughness=0.28)
    atlas.add("leather", make_leather(256, saddle_c), metallic=0.05, roughness=0.72)
    atlas.add("cloth", make_cloth(256, (168, 34, 36) if is_armored else ((36, 68, 138) if not is_wolf else (74, 88, 112)), emblem=None), roughness=0.85)
    atlas.add("horn", make_steel(256, (236, 228, 204), grime=0.05, rivets=False), metallic=0.05, roughness=0.45)
    atlas.add("eye", make_gold(256, (120, 232, 255) if is_wolf else (255, 210, 96), pattern=False), metallic=0.1, roughness=0.12)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    g = rm.geo

    # Saddle-top height (local) = rider_height from schema so rider pelvis sits flush on saddle
    # with legs straddling cleanly on both sides and boots well above ground.
    seat_y = 0.88 if is_wolf else (1.12 if is_armored else 1.06)
    body_y = seat_y - (0.20 if is_wolf else 0.22)
    rump_z, shoulder_z = -0.62, 0.56
    up_leg_y = body_y - 0.08
    lo_leg_y = up_leg_y * 0.52
    hoof_y = 0.07

    root = rm.add_joint("Root", (0, 0, 0))
    pelvis = rm.add_joint("Pelvis", (0, body_y, rump_z), root)
    spine = rm.add_joint("Spine", (0, body_y + 0.01, -0.04), pelvis)
    chest = rm.add_joint("Chest", (0, body_y + 0.03, shoulder_z * 0.72), spine)
    neck = rm.add_joint("Neck", (0, body_y + 0.14, shoulder_z + 0.08), chest)
    head_y_off = 0.28 if is_wolf else 0.48
    head_z_off = 0.36 if is_wolf else 0.38
    head = rm.add_joint("Head", (0, body_y + head_y_off, shoulder_z + head_z_off), neck)
    rm.add_joint("Jaw", (0, body_y + head_y_off - (0.09 if is_wolf else 0.11), shoulder_z + head_z_off + 0.08), head)
    ear_y_off = head_y_off + (0.16 if is_wolf else 0.17)
    rm.add_joint("Ear_L", (-0.09, body_y + ear_y_off, shoulder_z + head_z_off - 0.04), head)
    rm.add_joint("Ear_R", (0.09, body_y + ear_y_off, shoulder_z + head_z_off - 0.04), head)
    t1 = rm.add_joint("Tail_1", (0, body_y + 0.05, rump_z - 0.20), pelvis)
    t2 = rm.add_joint("Tail_2", (0, body_y - 0.22, rump_z - 0.38), t1)
    legs = {}
    leg_half_x = 0.19 if not is_armored else 0.20
    for tag, lx, lz, parent in (
        ("FL", -leg_half_x, shoulder_z, chest), ("FR", leg_half_x, shoulder_z, chest),
        ("BL", -leg_half_x, rump_z, pelvis), ("BR", leg_half_x, rump_z, pelvis),
    ):
        up = rm.add_joint(f"Up_{tag}", (lx, up_leg_y, lz), parent)
        lo = rm.add_joint(f"Lo_{tag}", (lx, lo_leg_y, lz + (0.0 if tag[0] == "F" else -0.05)), up)
        pa = rm.add_joint(f"Hoof_{tag}", (lx, hoof_y, lz + 0.01), lo)
        legs[tag] = (up, lo, pa, lx, lz)

    def body_w(p):
        z = p[2]
        if z < -0.26:
            return [(pelvis, 0.85), (spine, 0.15)]
        if z > 0.24:
            return [(chest, 0.85), (spine, 0.15)]
        return [(spine, 0.88), (chest if z > 0 else pelvis, 0.12)]

    # Torso loft (athletic riding horse / dire wolf barrel; top meets seat_y cleanly)
    zs = [rump_z - 0.22, rump_z - 0.10, -0.36, -0.12, 0.14, 0.34, shoulder_z, shoulder_z + 0.14]
    ry = [0.14, 0.22, 0.24, 0.22, 0.23, 0.27, 0.27, 0.19]
    rx_scale = 1.06 if is_armored else (0.95 if is_wolf else 1.0)
    rx = [v * rx_scale for v in (0.13, 0.19, 0.22, 0.21, 0.22, 0.25, 0.24, 0.16)]
    secs = []
    for i, z in enumerate(zs):
        cy = body_y + (0.02 * i / (len(zs) - 1))
        secs.append([(math.cos(2 * math.pi * k / 20) * rx[i], cy + math.sin(2 * math.pi * k / 20) * ry[i], z) for k in range(20)])
    g.add_loft(secs, W, lambda t, p: body_w(p), region=R["coat"])

    # Neck loft along its axis (tall arched horse neck vs lower wolf neck)
    neck_pitch = -0.48 if is_wolf else -0.78
    neck_len_s = 1.05 if is_wolf else 1.38
    with g.push(mat_translate(0, body_y + 0.12, shoulder_z + 0.06) @ mat_rot_x(neck_pitch)):
        g.add_loft([[(math.cos(2 * math.pi * k / 16) * r_x, math.sin(2 * math.pi * k / 16) * r_y, z * neck_len_s) for k in range(16)]
                    for z, r_x, r_y in ((0.0, 0.17, 0.19), (0.16, 0.145, 0.165), (0.32, 0.115, 0.135), (0.42, 0.095, 0.115))],
                   W, lambda t, p: [(neck, 0.7), (chest, 0.3)] if p[2] < 0.20 else [(neck, 0.85), (head, 0.15)], region=R["coat"])
        # Mane crest along back of neck
        for k in range(8):
            zz = 0.02 + k * 0.065 * (neck_len_s / 1.2)
            g.add_sphere((0, 0.14 - k * 0.008, zz), 0.062, W, neck, rings=5, segs=7, scale=(0.55, 1.15, 1.15), region=R["mane"])

    # Head skull, muzzle, jaw, ears, eyes
    hx, hy, hz = 0.0, body_y + head_y_off, shoulder_z + head_z_off
    g.add_sphere((0, hy, hz), 0.135, W, head, rings=8, segs=10, scale=(0.86, 1.0, 1.25), region=R["coat"])
    g.add_tube([(0, hy - 0.01, hz + 0.07), (0, hy - 0.06, hz + 0.26), (0, hy - 0.09, hz + 0.36)],
               [0.105, 0.082, 0.066], 10, W, head, region=R["coat"])
    # Jaw joint chin
    g.add_tube([(0, hy - 0.085, hz + 0.09), (0, hy - 0.125, hz + 0.28)], [0.055, 0.038], 8, W, rm.j("Jaw"), region=R["mane"])
    for sx in (-1, 1):
        # Pointed ears on ear joints
        ej = rm.j("Ear_L" if sx < 0 else "Ear_R")
        ex = sx * 0.09
        ey = body_y + ear_y_off
        ez = shoulder_z + head_z_off - 0.04
        g.add_tube([(ex, ey - 0.06, ez), (ex + sx * 0.028, ey + 0.08, ez - 0.02)], [0.044, 0.009], 6, W, ej, region=R["coat"])
        # Eyes
        g.add_sphere((sx * 0.092, hy + 0.022, hz + 0.09), 0.028, W, head, rings=5, segs=7, region=R["eye"])
    if is_wolf:
        # Fangs + shaggy neck ruff for dire wolf
        for sx in (-1, 1):
            g.add_tube([(sx * 0.048, hy - 0.095, hz + 0.29), (sx * 0.042, hy - 0.15, hz + 0.30)], [0.015, 0.003], 5, W, rm.j("Jaw"), region=R["horn"])
        for i in range(18):
            a = 2 * math.pi * i / 18
            px, py, pz = math.cos(a) * 0.23, body_y + 0.14 + math.sin(a) * 0.23, shoulder_z + 0.02
            g.add_sphere((px, py, pz), 0.08, W, neck, rings=5, segs=7, scale=(0.9, 1.0, 1.3), region=R["mane"])

    # Legs (tall athletic horse/wolf upper leg, knee/hock, cannon bone, hoof/paw)
    for tag, (up, lo, pa, lx, lz) in legs.items():
        r_upper = 0.105 if tag[0] == "F" else 0.122
        knee_z = lz + (0.0 if tag[0] == "F" else -0.05)
        g.add_tube([(lx, up_leg_y + 0.03, lz), (lx, lo_leg_y, knee_z)],
                   [r_upper, 0.062], 10, W, up, region=R["coat"])
        g.add_sphere((lx, lo_leg_y, knee_z), 0.064, W, lo, rings=5, segs=8, region=R["coat"])
        g.add_tube([(lx, lo_leg_y, knee_z), (lx, hoof_y, lz + 0.01)],
                   [0.056, 0.046], 10, W, lo, region=R["coat"])
        # Hoof / paw block (bottom touches Y = 0.00)
        g.add_sphere((lx, 0.05, lz + 0.02), 0.068, W, pa, rings=5, segs=8, scale=(1.0, 0.72, 1.25), region=R["hoof"])
        if is_armored:
            # Greave plate on shins
            g.add_sphere((lx, lo_leg_y * 0.62, lz + 0.038), 0.056, W, lo, rings=5, segs=8, scale=(1.05, 2.2, 0.65), region=R["armor"])

    # Tail
    g.add_tube([(0, body_y + 0.05, rump_z - 0.20), (0, body_y - 0.20, rump_z - 0.38)],
               [0.062 if not is_wolf else 0.085, 0.050], 8, W, t1, region=R["mane"])
    g.add_tube([(0, body_y - 0.20, rump_z - 0.38), (0, max(0.14, body_y - 0.54), rump_z - 0.46)],
               [0.050, 0.018], 8, W, t2, region=R["mane"])

    # Saddle + saddlecloth + stirrups (saddle seat top flush at seat_y)
    g.add_sphere((0, seat_y - 0.065, -0.04), 0.24, W, spine, rings=8, segs=12, scale=(0.98, 0.34, 1.42), region=R["leather"])
    g.add_sphere((0, seat_y - 0.015, 0.14), 0.075, W, spine, rings=5, segs=8, scale=(2.3, 0.9, 0.8), region=R["leather"])
    g.add_sphere((0, seat_y - 0.010, -0.22), 0.078, W, spine, rings=5, segs=8, scale=(2.3, 1.0, 0.85), region=R["leather"])
    for sx in (-1, 1):
        # Hanging stirrup straps + iron rings aligned with straddling rider boots
        g.add_tube([(sx * 0.22, seat_y - 0.05, 0.00), (sx * 0.29, seat_y - 0.50, 0.10)], [0.018, 0.018], 5, W, spine, region=R["leather"])
        g.add_torus((sx * 0.295, seat_y - 0.54, 0.11), 0.052, 0.013, (1, 0, 0), W, spine, segs_R=10, segs_r=5, region=R["trim"])
        # Caparison cloth drape on flanks
        g.add_sphere((sx * 0.225, body_y - 0.04, -0.02), 0.19, W, spine, rings=5, segs=9, scale=(0.24, 0.95, 2.2), region=R["cloth"])

    # Bridle + reins along neck + head armor / barding for armored warhorse
    with g.push(mat_translate(0, body_y + 0.12, shoulder_z + 0.06) @ mat_rot_x(neck_pitch)):
        g.add_torus((0, 0.0, 0.36 * neck_len_s), 0.115, 0.015, (0, 0, 1), W, neck, segs_R=14, segs_r=5, region=R["leather"])
        g.add_torus((0, 0.0, 0.21 * neck_len_s), 0.145, 0.014, (0, 0, 1), W, neck, segs_R=14, segs_r=5, region=R["leather"])
        if is_armored:
            # Steel neck crinet plates
            for k in range(5):
                g.add_sphere((0, 0.115, (0.04 + k * 0.085) * neck_len_s), 0.135, W, neck, rings=5, segs=10, scale=(1.05 - k * 0.05, 0.55, 0.85), region=R["armor"])
    if is_armored:
        # Chamfron faceplate + golden horn/crest + chest peytral + flank barding
        g.add_sphere((0, hy + 0.045, hz + 0.16), 0.125, W, head, rings=6, segs=10, scale=(0.78, 0.55, 1.7), region=R["armor"])
        g.add_tube([(0, hy + 0.10, hz + 0.05), (0, hy + 0.34, hz + 0.16)], [0.038, 0.006], 8, W, head, region=R["trim"])
        g.add_sphere((0, body_y + 0.04, shoulder_z + 0.25), 0.23, W, chest, rings=6, segs=10, scale=(1.05, 1.1, 0.36), region=R["armor"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.24, body_y - 0.02, 0.0), 0.25, W, spine, rings=6, segs=10, scale=(0.24, 1.0, 2.25), region=R["armor"])
            # Shoulder peytral trim studs
            g.add_sphere((sx * 0.24, body_y + 0.09, shoulder_z + 0.08), 0.038, W, chest, rings=4, segs=6, region=R["trim"])
    elif not is_wolf:
        # Simple leather chamfron strap + brass browband for standard steed
        g.add_sphere((0, hy + 0.04, hz + 0.12), 0.11, W, head, rings=5, segs=9, scale=(0.72, 0.28, 1.45), region=R["leather"])
        g.add_torus((0, hy + 0.035, hz + 0.09), 0.105, 0.011, (0, 0, 1), W, head, segs_R=12, segs_r=5, region=R["trim"])
    else:
        # Light wolf-leather saddle bags / totem trinkets on flanks
        for sx in (-1, 1):
            g.add_sphere((sx * 0.24, seat_y - 0.12, -0.20), 0.085, W, spine, rings=5, segs=8, scale=(0.7, 1.1, 0.9), region=R["leather"])

    _quadruped_clips(rm, is_wolf=is_wolf)
    return rm


# ---------------------------------------------------------------------------
# Pack into wmap + disk manifests + schema mount model_kind binding
# ---------------------------------------------------------------------------

def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    protos = cat.setdefault("prototypes", {})

    builders = [
        ("models/destructibles/gate.glb", "destructibles", "gate", "defense", build_gate()),
        ("models/destructibles/chest.glb", "destructibles", "chest", "treasure", build_chest()),
        ("models/destructibles/barrel.glb", "destructibles", "barrel", "explosive", build_barrel()),
        ("models/mounts/mount_steed.glb", "mounts", "mount_steed", "mount", build_mount("mount_steed")),
        ("models/mounts/mount_armored_warhorse.glb", "mounts", "mount_armored_warhorse", "mount", build_mount("mount_armored_warhorse")),
        ("models/mounts/mount_swift_wolf.glb", "mounts", "mount_swift_wolf", "mount", build_mount("mount_swift_wolf")),
    ]

    # Preview contact sheet
    prev = Image.new("RGB", (12 * 220, 256), (20, 24, 32))
    from PIL import ImageDraw
    pd = ImageDraw.Draw(prev)

    dest_cat = cat.setdefault("destructibles", {})
    mount_cat = cat.setdefault("mount_models", {})
    overrides = {
        "gate": {"scale": 1.0},  # prototype scale 1.35 already matches gate 2.4w base -> keep, scale recorded below
    }
    for i, (rel, section, kind, subcat, rm) in enumerate(builders):
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())
        lm = LoadedGLB(out)
        vcount = int(len(rm.geo.pos))
        tcount = int(len(rm.geo.indices) // 3)
        clips = {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()}
        if section == "destructibles":
            thumb_rel = f"previews/thumbs/{kind}.png"
            thumb_path = ASSETS / thumb_rel
            thumb_path.parent.mkdir(parents=True, exist_ok=True)
            from gltf_kit import render_loaded
            im = Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.62, pitch=0.28, zoom=0.88, bg=(22, 28, 38, 255)))
            im.save(thumb_path)
            builder.add_file(thumb_rel, thumb_path.read_bytes())
            dest_cat[kind] = {
                "path": rel, "category": subcat, "thumbnail": thumb_rel,
                "vertices": vcount, "triangles": tcount, "animations": clips,
            }
            for pid in (f"destructible.base.{ {'gate': 'wooden_gate', 'chest': 'treasure_chest', 'barrel': 'barrel'}[kind] }",):
                protos[pid] = dict(protos.get(pid, {}), model_kind=kind, model=rel)
        else:
            mount_cat[kind] = {
                "path": rel, "category": subcat, "vertices": vcount, "triangles": tcount,
                "animations": clips, "rider_height_hint": round(float(max(p[1] for p in rm.geo.pos)), 3),
            }
        # render overview pair into preview strip
        for j, yaw in enumerate((0.62, -0.85)):
            from gltf_kit import render_loaded
            cell = render_loaded(lm, "Idle", 0.2, out_size=220, yaw=yaw, pitch=0.22, zoom=0.9, bg=(22, 28, 38, 255))
            prev.paste(Image.fromarray(cell), ((i * 2 + j) * 220, 0))
        pd.text((i * 440 + 8, 230), f"{kind} ({vcount}v)", fill=(230, 236, 244))
        print(f"[MODEL] {kind:26s} verts={vcount} tris={tcount}", flush=True)

    prev.save(ASSETS / "previews" / "gap_models_overview.png")
    builder.add_file("previews/gap_models_overview.png", (ASSETS / "previews" / "gap_models_overview.png").read_bytes())

    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    # Mount model_kind schema binding happens in wow_content_pack.json (mount.wow.*)
    schema_path = ROOT / "schemas" / "wow_content_pack.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    mount_map = {
        "mount.wow.steed": ("mount_steed", 1.06),
        "mount.wow.armored_steed": ("mount_armored_warhorse", 1.12),
        "mount.wow.swift_wolf": ("mount_swift_wolf", 0.88),
    }
    for o in schema.get("objects", []):
        if o.get("id") in mount_map:
            mk, rh = mount_map[o["id"]]
            o["fields"]["model_kind"] = mk
            o["fields"]["rider_height"] = rh
    schema_path.write_text(json.dumps(schema, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Sync on-disk asset_manifest.json catalog + sha256 table
    dm_path = ASSETS / "asset_manifest.json"
    dm = json.loads(dm_path.read_text(encoding="utf-8"))
    def pref(o):
        if isinstance(o, dict):
            return {k: pref(v) for k, v in o.items()}
        if isinstance(o, list):
            return [pref(v) for v in o]
        if isinstance(o, str) and o.split("/", 1)[0] in ("models", "textures", "ui", "previews", "audio"):
            return "assets/" + o
        return o
    dm["art_catalog"] = pref(cat)
    dsha = dm.setdefault("sha256", {})
    for rel, h in sha_table.items():
        dsha[f"assets/{rel}"] = h
    dm_path.write_text(json.dumps(dm, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
