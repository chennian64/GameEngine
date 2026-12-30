"""New classic Warcraft Boss models: Onyxia, C'Thun, Kael'thas, Lady Vashj
plus two Boss skill summon models (C'Thun tentacle, Kael'thas phoenix).

All models follow the engine's HD contract:
  - single skinned mesh (LBS, <=4 weights per vertex), <=32 joints
  - embedded baseColor + metallicRoughness PNG textures
  - Idle / Move / Attack / Cast / Dead clips
"""
from __future__ import annotations

import math
import numpy as np

from gltf_kit import RiggedModel, mat_translate, mat_rot_x, mat_rot_z, mat_rot_y
from materials import make_bone, make_gold, make_skin, make_steel, make_stone, make_wood
from hd_common import (
    WHITE as W,
    RigSpec, create_biped_rig, add_torso, add_leg, add_armored_arm, add_cape,
    ground_clamp_clip,
)
from boss_models import (
    _record_weapon, _build_atlas, add_wing_rig, add_membrane_wings, add_spiked_pauldrons,
    add_glowing_eye_pair, _finalize_boss_clips, make_magma_rock, make_scale_skin,
)
from hd_models import add_skull_head
from class_models import add_robe_skirt, add_hood_shell


def _add_c_thun_tentacle(g, rm, R, bx, bz, h, r0, yaw_deg, lean=0.32, bone_override=None):
    """Segmented Old God tentacle rising from the ground with sucker rings and a pointed tip."""
    seg = bone_override if bone_override is not None else rm.j("Chest")
    pts, radii = [], []
    for i in range(10):
        t = i / 9.0
        bend = lean * (t ** 1.7)
        pts.append((bx + math.sin(yaw_deg + t * 1.4) * bend * h,
                    0.02 + t * h,
                    bz + math.cos(yaw_deg + t * 1.4) * bend * h * 0.7))
        radii.append(r0 * (1.0 - 0.88 * t) + 0.006)
    g.add_tube(pts, radii, 22, W, seg, region=R["tentacle_flesh"])
    for i in range(2, 8):
        p = pts[i]
        g.add_sphere((p[0], p[1], p[2] + radii[i] * 0.85), radii[i] * 0.28, W, seg,
                     rings=6, segs=8, region=R["gem_void"])


# ===========================================================================
# 1. Onyxia (Brood Mother of the Black Dragonflight) - scaled dragon warrior-queen with wings
# ===========================================================================

def build_onyxia():
    rm = RiggedModel("boss_onyxia")
    atlas = _build_atlas(3201, {
        "steel": (58, 54, 64), "gold": (224, 158, 58), "cloth_base": (108, 26, 24),
        "cape_base": (96, 20, 20), "cape_border": (232, 138, 48),
        "skin_base": (78, 74, 86), "leather_base": (44, 32, 30), "hair_base": (30, 24, 28),
        "dark_metal": (42, 40, 50), "bone_base": (232, 222, 198),
    }, [
        ("onyx_scale", make_scale_skin(256, (82, 76, 92), (34, 28, 40)), 0.42, 0.42),
        ("magma_vein", make_magma_rock(256, 3201, base=(40, 32, 36), glow=(255, 118, 28)), 0.35, 0.58),
        ("gem_fire", make_gold(256, (255, 132, 28), pattern=False), 0.15, 0.15),
        ("wing_mem", make_skin(256, (92, 46, 44)), 0.05, 0.6),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.06, shoulder_y=1.7, leg_x=0.17, arm_x=0.4)
    create_biped_rig(rm, spec, cape=False)
    add_wing_rig(rm, spec, span=1.5, spread_z=-0.18)
    # Articulated tail joints (3 extra, total 32 joints incl. wings)
    tail_l = rm.j("Hips")
    t1 = rm.add_joint("Tail_1", (0.0, spec.hip_y - 0.08, -0.24), tail_l)
    t2 = rm.add_joint("Tail_2", (0.0, spec.hip_y - 0.2, -0.72), t1)
    rm.add_joint("Tail_3", (0.0, spec.hip_y - 0.28, -1.2), t2)
    g = rm.geo

    add_torso(g, rm, spec, R["onyx_scale"], R["magma_vein"], R["gold"], R["cloth"],
              R["onyx_scale"], R["leather"], waist_r=(0.25, 0.17), chest_r=(0.32, 0.21), pecs=0.03)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["onyx_scale"], R["magma_vein"], R["dark_leather"], R["gold"], style="hero", s=1.06)
        add_armored_arm(g, rm, st, spec, R["onyx_scale"], R["magma_vein"], R["gold"], R["skin"], style="hero", s=1.04)

    add_spiked_pauldrons(g, rm, spec, R, R["magma_vein"], R["gold"], R["dark_metal"], size=0.21, n_spikes=4)
    add_membrane_wings(g, rm, R, span=1.52, wing_reg=R["wing_mem"], bone_reg=R["dark_metal"], rib_reg=R["onyx_scale"])

    # Segmented dragon tail with dorsal spikes
    for seg_i, (jn, r_seg) in enumerate((("Tail_1", 0.16), ("Tail_2", 0.11), ("Tail_3", 0.065))):
        b_t = rm.j(jn)
        p0 = np.array(rm.rest_t[b_t])
        nxt = {"Tail_1": "Tail_2", "Tail_2": "Tail_3", "Tail_3": None}[jn]
        p1 = np.array(rm.rest_t[rm.j(nxt)]) if nxt else (p0 + np.array([0.0, -0.08, -0.55]))
        g.add_tube([tuple(p0), tuple((p0 + p1) * 0.5), tuple(p1)], [r_seg, r_seg * 0.8, r_seg * 0.45], 12, W, b_t, region=R["onyx_scale"])
        for k in range(4):
            sp = p0 + (p1 - p0) * (k / 4.0)
            g.add_cyl_rel(tuple(sp + np.array([0, r_seg * 0.7, 0])), tuple(sp + np.array([0, r_seg * 1.9, -0.12])),
                          0.022, 0.003, 6, W, b_t, R["bone"])

    # Dragon head: elongated obsidian snout, molten eyes, swept horns & dorsal crest
    hy, b_hd = spec.head_y, rm.j("Head")
    add_skull_head(rm, spec, R["onyx_scale"], R["onyx_scale"], head_s=1.18, jaw_w=0.11)
    g.add_rounded_box((0, hy - 0.01, 0.19), (0.17, 0.09, 0.17), 0.025, W, b_hd, region=R["onyx_scale"])
    g.add_rounded_box((0, hy - 0.075, 0.18), (0.155, 0.035, 0.16), 0.012, W, b_hd, region=R["magma_vein"])
    for k in range(6):
        tx = (k - 2.5) * 0.026
        g.add_cyl_rel((tx, hy - 0.04, 0.25), (tx, hy - 0.068, 0.25), 0.009, 0.002, 5, W, b_hd, R["bone"])
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fire"], dx=0.06, y_off=0.03, z_front=0.145, size=0.017)
    for sx in (-1, 1):
        hp = [(sx * 0.12, hy + 0.11, 0.0), (sx * 0.24, hy + 0.22, -0.16), (sx * 0.3, hy + 0.32, -0.36), (sx * 0.28, hy + 0.38, -0.52)]
        g.add_tube(hp, [0.044, 0.032, 0.018, 0.004], 10, W, b_hd, region=R["dark_metal"])
        g.add_tube([(sx * 0.13, hy - 0.04, 0.08), (sx * 0.23, hy + 0.02, -0.04)], [0.022, 0.003], 8, W, b_hd, region=R["dark_metal"])
    for k in range(5):
        y_s = hy + 0.2 - k * 0.05
        g.add_cyl_rel((0, y_s, -0.08), (0, y_s + 0.05, -0.22), 0.022, 0.003, 6, W, b_hd, R["bone"])

    # Molten dragonbreath trident/spear in right hand
    rm.weapon_ranges = []
    def _onyx_spear():
        b_r = rm.j("Hand_R")
        with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.04, 0)):
            g.add_tube([(0, 0, -0.62), (0, 0, 1.15)], [0.026, 0.032], 14, W, b_r, region=R["dark_metal"])
            for sz in (-1, 1):
                g.add_tube([(0, 0, 0.92), (sz * 0.14, 0, 1.08), (sz * 0.11, 0, 1.34)], [0.022, 0.018, 0.004], 8, W, b_r, region=R["dark_metal"])
            g.add_tube([(0, 0, 1.02), (0, 0, 1.44)], [0.036, 0.004], 10, W, b_r, region=R["gem_fire"])
            g.add_sphere((0, 0, 0.98), 0.055, W, b_r, rings=8, segs=12, region=R["magma_vein"])
    _record_weapon(rm, _onyx_spear)
    _finalize_boss_clips(rm, "sword", has_wings=True)
    return rm


# ===========================================================================
# 2. C'Thun (The Old God of Madness) - giant central eye + eye-stalks + tentacle ring
# ===========================================================================

def build_cthun():
    rm = RiggedModel("boss_cthun")
    atlas = _build_atlas(3202, {
        "steel": (72, 52, 58), "gold": (176, 62, 74), "cloth_base": (64, 34, 48),
        "cape_base": (40, 22, 34), "cape_border": (168, 48, 92),
        "skin_base": (136, 66, 74), "leather_base": (48, 26, 34), "hair_base": (120, 46, 66),
        "dark_metal": (56, 34, 46), "bone_base": (214, 192, 178),
    }, [
        ("tentacle_flesh", make_skin(256, (150, 72, 82), mottle=0.22), 0.05, 0.46),
        ("eye_globe", make_skin(256, (236, 226, 210), mottle=0.08), 0.0, 0.22),
        ("gem_void", make_gold(256, (186, 52, 255), pattern=False), 0.1, 0.12),
        ("c_thun_carapace", make_stone(256, (98, 62, 78)), 0.18, 0.62),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.92, shoulder_y=1.56, leg_x=0.22, arm_x=0.46)
    create_biped_rig(rm, spec, cape=False)
    # 8 tentacle joints on Chest, total 25 + 8 = 33 -> drop 2 clavicles by parenting arms to chest? Instead add 6 (total 31).
    tent_joints = []
    for k in range(6):
        a = k * math.tau / 6.0
        bx, bz = math.cos(a) * 0.72, math.sin(a) * 0.72
        tj = rm.add_joint(f"Tentacle_{k}", (bx, 0.18, bz), rm.j("Chest"))
        tent_joints.append((tj, bx, bz, a))
    g = rm.geo

    # Root base mound (anchored to Root) with fleshy folds & Old God carapace
    b_root = rm.j("Root")
    g.add_revolve([(1.32, 0.0), (1.2, 0.12), (0.98, 0.28), (0.78, 0.52), (0.62, 0.72), (0.0, 0.78)],
                  48, W, b_root, region=R["tentacle_flesh"], cap_bottom=True)
    for k in range(24):
        a = k * math.tau / 24.0
        pts = [(math.cos(a) * 1.24, 0.04, math.sin(a) * 1.24),
               (math.cos(a) * 0.96, 0.24, math.sin(a) * 0.96),
               (math.cos(a) * 0.72, 0.5, math.sin(a) * 0.72)]
        g.add_tube(pts, [0.11, 0.095, 0.06], 12, W, b_root, region=R["c_thun_carapace"])

    # Massive torso mass of chitin and writhing flesh
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    g.add_sphere((0, spec.hip_y + 0.24, 0), 0.72, W, b_h, rings=28, segs=44, scale=(1.06, 0.95, 0.96), region=R["tentacle_flesh"])
    g.add_sphere((0, spec.shoulder_y - 0.14, 0), 0.66, W, b_ch, rings=28, segs=44, scale=(1.08, 0.86, 0.96), region=R["tentacle_flesh"])
    # Chitinous dorsal plates around the back
    for k in range(12):
        a = math.pi * 0.5 + (k - 5.5) * 0.23
        px, pz = math.cos(a) * 0.64, math.sin(a) * 0.64
        g.add_sphere((px, spec.shoulder_y - 0.08 + (k % 2) * 0.12, pz), 0.22, W, b_ch,
                     rings=12, segs=16, scale=(0.7, 1.3, 0.45), region=R["c_thun_carapace"])

    # THE great central eye of C'Thun facing +Z with bloodshot veins and dark slit pupil
    eye_c = (0.0, spec.shoulder_y + 0.04, 0.56)
    g.add_sphere(eye_c, 0.42, W, b_ch, rings=32, segs=48, scale=(1.1, 1.05, 0.85), region=R["eye_globe"])
    g.add_sphere((eye_c[0], eye_c[1], eye_c[2] + 0.32), 0.2, W, b_ch,
                 rings=14, segs=24, scale=(0.58, 1.25, 0.28), region=R["dark_metal"])
    g.add_sphere((eye_c[0], eye_c[1], eye_c[2] + 0.35), 0.085, W, b_ch,
                 rings=10, segs=16, scale=(0.5, 1.4, 0.3), region=R["gem_void"])
    # Eyelid ridges framing the great eye
    for sy in (-1, 1):
        lid = [(math.cos(a) * 0.46, eye_c[1] + math.sin(a) * 0.44 * sy, eye_c[2] + 0.12)
               for a in np.linspace(0.0, math.pi, 12)]
        if sy < 0:
            lid = [(x, 2 * eye_c[1] - y, z) for (x, y, z) in lid]
        g.add_tube(lid, [0.045 + 0.01 * math.sin(i) for i in range(len(lid))], 8, W, b_ch, region=R["c_thun_carapace"])

    # Smaller eye stalks around the crown (mouth-like maws with glowing eyes)
    for k in range(6):
        a = k * math.tau / 6.0 + 0.52
        sx, sz = math.cos(a), math.sin(a)
        p0 = (sx * 0.46, spec.shoulder_y + 0.32, sz * 0.46)
        p1 = (sx * 0.62, spec.shoulder_y + 0.68 + (k % 2) * 0.12, sz * 0.62)
        g.add_tube([p0, ((p0[0] + p1[0]) * 0.5, p1[1] - 0.12, (p0[2] + p1[2]) * 0.5), p1],
                   [0.085, 0.065, 0.07], 10, W, b_ch, region=R["tentacle_flesh"])
        g.add_sphere((p1[0], p1[1] + 0.04, p1[2]), 0.095, W, b_ch, rings=10, segs=14, region=R["eye_globe"])
        g.add_sphere((p1[0] * 1.12, p1[1] + 0.04, p1[2] * 1.12), 0.048, W, b_ch, rings=8, segs=12, region=R["gem_void"])

    # Ring of 6 articulated Old God tentacles (Tentacle_k joints)
    for k, (tj, bx, bz, a) in enumerate(tent_joints):
        g_tent = g
        v0 = len(g_tent.pos)
        _add_c_thun_tentacle(g_tent, rm, R, bx, bz, 1.95 + (k % 3) * 0.28, 0.16, a, lean=0.3)
        # Weight the tentacle geometry to its own Tentacle_k bone by remapping weights in that vertex range
        for vi in range(v0, len(g_tent.pos)):
            g_tent.weights[vi] = [1.0, 0.0, 0.0, 0.0]
            g_tent.joints[vi] = [tj, 0, 0, 0]

    # Two heavy front arms with clawed grasper tips (bound to Arm_L / Arm_R)
    for st in ("L", "R"):
        b_arm = rm.j(f"Forearm_{st}")
        sx = -1.0 if st == "L" else 1.0
        p0 = (sx * 0.66, spec.shoulder_y - 0.06, 0.12)
        p1 = (sx * 1.12, spec.shoulder_y - 0.38, 0.46)
        p2 = (sx * 1.18, spec.shoulder_y - 0.66, 0.82)
        g.add_tube([p0, p1, p2], [0.2, 0.16, 0.11], 12, W, b_arm, region=R["tentacle_flesh"])
        for c in range(3):
            off = (c - 1) * 0.1
            g.add_tube([(p2[0] + off, p2[1], p2[2]), (p2[0] + off * 1.3, p2[1] - 0.12, p2[2] + 0.26)],
                       [0.035, 0.005], 8, W, b_arm, region=R["c_thun_carapace"])

    # C'Thun uses a unique non-biped horror clip set (all 5 required clips, gentle sway & tentacle writhe)
    def horror_pose(t, dur, intensity, dead=False):
        w = math.tau * t / dur
        rot = {
            "Chest": (0.04 * math.sin(w * 2), 0.06 * math.sin(w), 0.05 * math.cos(w)),
            "Hips": (0.02 * math.sin(w), 0, 0),
            "Arm_L": (-0.22 + math.sin(w) * 0.3 * intensity, 0, -0.18),
            "Arm_R": (-0.22 - math.sin(w) * 0.3 * intensity, 0, 0.18),
            "Forearm_L": (-0.5 - math.cos(w) * 0.25 * intensity, 0, 0),
            "Forearm_R": (-0.5 - math.cos(w + 1.0) * 0.25 * intensity, 0, 0),
        }
        for k in range(6):
            tk = f"Tentacle_{k}"
            ph = w + k * 1.05
            rot[tk] = (math.sin(ph) * 0.16 * intensity, 0.0, math.cos(ph) * 0.16 * intensity)
        off = (0.0, 0.0, 0.0)
        if dead:
            f = min(1.0, t / dur)
            rot["Chest"] = (0.9 * f, 0.0, 0.2 * f)
            rot["Hips"] = (0.35 * f, 0.0, 0.0)
            for k in range(6):
                rot[f"Tentacle_{k}"] = (1.25 * f, 0.0, 0.0)
            off = (0.0, -0.45 * f, 0.0)
        return rot, off

    rm.add_clip("Idle", 3.0, 20, lambda t: horror_pose(t, 3.0, 1.0))
    rm.add_clip("Move", 1.2, 30, lambda t: horror_pose(t, 1.2, 1.5))
    rm.add_clip("Attack", 1.0, 30, lambda t: horror_pose(t, 1.0, 2.4))
    rm.add_clip("Cast", 1.3, 30, lambda t: horror_pose(t, 1.3, 2.8))
    rm.add_clip("Dead", 1.2, 30, lambda t: horror_pose(t, 1.2, 1.0, dead=True))
    for cn, my in (("Idle", 0.01), ("Move", 0.005), ("Attack", 0.012), ("Dead", 0.02)):
        ground_clamp_clip(rm, cn, my)
    rm.weapon_ranges = []
    return rm


# ===========================================================================
# 3. Kael'thas Sunstrider (Lord of the Blood Elves) - fel crystal staff, phoenix wings of flame
# ===========================================================================

def build_kaelthas():
    rm = RiggedModel("boss_kaelthas")
    atlas = _build_atlas(3203, {
        "steel": (212, 168, 78), "gold": (248, 198, 72), "cloth_base": (176, 32, 34),
        "cloth_emblem": "sun", "cape_base": (148, 24, 30), "cape_border": (252, 204, 84),
        "skin_base": (236, 204, 168), "hair_base": (238, 198, 96), "leather_base": (74, 28, 34),
        "dark_metal": (96, 38, 44), "dark_leather": (44, 20, 28),
    }, [
        ("phoenix_plate", make_gold(256, (232, 176, 62)), 0.85, 0.26),
        ("gem_fel", make_gold(256, (130, 255, 90), pattern=False), 0.12, 0.12),
        ("gem_flame", make_gold(256, (255, 128, 24), pattern=False), 0.15, 0.14),
        ("phoenix_wing", make_skin(256, (232, 96, 34)), 0.15, 0.5),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.04, shoulder_y=1.64, leg_x=0.15, arm_x=0.38)
    create_biped_rig(rm, spec, cape=True)
    add_wing_rig(rm, spec, span=1.18, spread_z=-0.14)
    g = rm.geo

    add_torso(g, rm, spec, R["phoenix_plate"], R["gold"], R["gold"], R["cloth"],
              R["cloth"], R["leather"], waist_r=(0.22, 0.15), chest_r=(0.29, 0.185), pecs=0.02)
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.92, hem_r=0.46, waist_r=0.23, pleats=14, jagged=0.05)
    add_cape(g, rm, spec, R["cape"], length=1.36, top_w=0.46, bot_w=0.92)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["phoenix_plate"], R["dark_metal"], R["leather"], R["gold"], style="hero")
        add_armored_arm(g, rm, st, spec, R["phoenix_plate"], R["dark_metal"], R["gold"], R["cloth"], style="hero")
    # Signature Kael'thas large winged phoenix pauldrons
    add_spiked_pauldrons(g, rm, spec, R, R["phoenix_plate"], R["gold"], R["gem_flame"], size=0.23, n_spikes=3)
    b_ch = rm.j("Chest")
    for sx in (-1, 1):
        for f in range(5):
            a = 0.3 + f * 0.24
            base = (sx * 0.34, spec.shoulder_y + 0.06, -0.05)
            tip = (sx * (0.48 + math.cos(a) * 0.22), spec.shoulder_y + 0.12 + math.sin(a) * 0.42, -0.16 - f * 0.03)
            g.add_cyl_rel(base, tip, 0.042, 0.004, 6, W, rm.j(f"Clavicle_{'L' if sx < 0 else 'R'}"), R["gold"])

    # Flame-feather phoenix wings (golden-orange layered feather blades on Wing joints)
    add_membrane_wings(g, rm, R, span=1.2, wing_reg=R["phoenix_wing"], bone_reg=R["gold"], rib_reg=R["phoenix_plate"], feathered=True)

    # Blood elf head: sculpted noble face, golden swept hair, emerald fel eyes, iconic 3-gem golden circlet
    hy, b_hd = spec.head_y, rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=1.0, jaw_w=0.088)
    g.add_sphere((0, hy + 0.08, -0.02), 0.145, W, b_hd, rings=12, segs=20, scale=(1.04, 0.85, 1.08), region=R["hair"])
    g.add_tube([(0, hy + 0.16, -0.05), (0, hy + 0.18, -0.2), (0, hy + 0.06, -0.34)], [0.07, 0.06, 0.02], 10, W, b_hd, region=R["hair"])
    for sx in (-1, 1):
        # Long blood-elf ears pointing outward-back
        g.add_tube([(sx * 0.11, hy - 0.01, 0.0), (sx * 0.24, hy + 0.08, -0.06)], [0.03, 0.003], 8, W, b_hd, region=R["skin"])
        # Beard / goatee accents
        g.add_tube([(sx * 0.035, hy - 0.085, 0.11), (sx * 0.01, hy - 0.16, 0.13)], [0.022, 0.006], 8, W, b_hd, region=R["hair"])
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fel"], dx=0.046, y_off=0.018, z_front=0.122, size=0.015)
    # Golden circlet + 3 floating green Verdant Spheres orbiting cleanly above shoulders/wings
    g.add_revolve([(0.145, 0.07), (0.15, 0.11), (0.142, 0.12)], 28, W, b_hd, region=R["gold"], center=(0, hy, -0.01), scale_xz=(1.0, 1.08))
    for k, (gx, gy, gz) in enumerate(((-0.48, 0.44, 0.20), (0.0, 0.56, 0.16), (0.48, 0.44, 0.20))):
        g.add_sphere((gx, spec.shoulder_y + gy, gz), 0.066, W, b_ch, rings=12, segs=16, region=R["gem_fel"])
        g.add_torus((gx, spec.shoulder_y + gy, gz), 0.088, 0.008, (0, 1, 0), W, b_ch, segs_R=20, region=R["gold"])

    # Felo'melorn / Kael'thas flame staff
    rm.weapon_ranges = []
    def _kael_staff():
        b_r = rm.j("Hand_R")
        with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.05, 0)):
            g.add_tube([(0, 0, -0.56), (0, 0, 1.1)], [0.026, 0.03], 14, W, b_r, region=R["phoenix_plate"])
            for sx in (-1, 1):
                pts = [(0, 0, 1.02), (sx * 0.14, 0, 1.18), (sx * 0.17, 0, 1.4), (sx * 0.07, 0, 1.5)]
                g.add_tube(pts, [0.028, 0.024, 0.016, 0.004], 10, W, b_r, region=R["gold"])
            g.add_sphere((0, 0, 1.28), 0.08, W, b_r, rings=12, segs=16, region=R["gem_flame"])
            g.add_torus((0, 0, 1.28), 0.13, 0.01, (0, 0, 1), W, b_r, segs_R=24, region=R["gem_fel"])
    _record_weapon(rm, _kael_staff)
    _finalize_boss_clips(rm, "staff", has_wings=True)
    return rm


# ===========================================================================
# 4. Lady Vashj (Naga Sea Witch of Coilfang) - coiled serpent tail, six arms, crown
# ===========================================================================

def build_vashj():
    rm = RiggedModel("boss_vashj")
    atlas = _build_atlas(3204, {
        "steel": (92, 132, 132), "gold": (210, 178, 84), "cloth_base": (28, 96, 92),
        "cape_base": (22, 76, 74), "cape_border": (116, 228, 200),
        "skin_base": (128, 198, 186), "hair_base": (24, 62, 74), "leather_base": (32, 68, 66),
        "dark_metal": (44, 86, 92), "dark_leather": (20, 46, 52),
    }, [
        ("naga_scale", make_scale_skin(256, (64, 146, 134), (24, 72, 68)), 0.38, 0.38),
        ("gem_tide", make_gold(256, (72, 244, 226), pattern=False), 0.12, 0.1),
        ("coral_bow", make_steel(256, (156, 120, 196), grime=0.06), 0.45, 0.34),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.12, shoulder_y=1.72, leg_x=0.15, arm_x=0.38)
    create_biped_rig(rm, spec, cape=False)
    # Serpent tail bones replacing legs visually (3 segments coiling along ground)
    t1 = rm.add_joint("Tail_1", (0.0, spec.hip_y - 0.06, -0.05), rm.j("Hips"))
    t2 = rm.add_joint("Tail_2", (0.0, 0.55, -0.38), t1)
    rm.add_joint("Tail_3", (0.0, 0.16, -0.82), t2)
    g = rm.geo

    # Coiled naga lower body on Hips/Tail bones (no biped legs visible)
    b_h, b_ch = rm.j("Hips"), rm.j("Chest")
    # Smooth sculpted serpentine tail coils + ornate gold-coral scale rings & dorsal crest fins
    coil_prof = [(0.84, 0.02), (0.80, 0.12), (0.66, 0.26), (0.50, 0.44), (0.35, 0.62), (0.28, spec.hip_y), (0.0, spec.hip_y + 0.04)]
    g.add_revolve(coil_prof, 44, W, b_h, region=R["naga_scale"], scale_xz=(1.0, 0.92))
    # Sculpted coral-gold scale rings hugging upper tail coil
    for r_ring, y_ring in ((0.31, spec.hip_y - 0.08), (0.39, 0.60), (0.53, 0.42), (0.68, 0.25)):
        with g.push(mat_translate(0, y_ring, 0) @ np.diag([1.0, 1.0, 0.92, 1.0])):
            g.add_torus((0, 0, 0), r_ring, 0.011, (0, 1, 0), W, b_h, segs_R=36, segs_r=8, region=R["gold"])
    for seg_j, a_p, b_p, r_a, r_b in (
        ("Tail_1", (0.0, spec.hip_y - 0.05, -0.05), (0.0, 0.56, -0.36), 0.27, 0.21),
        ("Tail_2", (0.0, 0.56, -0.36), (0.04, 0.16, -0.8), 0.21, 0.14),
        ("Tail_3", (0.04, 0.16, -0.8), (0.36, 0.08, -1.2), 0.14, 0.025),
    ):
        b_t = rm.j(seg_j)
        g.add_tube([a_p, tuple((np.array(a_p) + np.array(b_p)) * 0.5), b_p], [r_a, (r_a + r_b) * 0.5, r_b], 18, W, b_t, region=R["naga_scale"])
    # Sculpted dorsal fins + glowing tide pearls along serpent tail
    for k in range(10):
        t = k / 10.0
        p = np.array([0.0, spec.hip_y - 0.1, -0.05]) * (1 - t) + np.array([0.24, 0.14, -1.05]) * t
        g.add_cyl_rel(tuple(p), tuple(p + np.array([0.0, 0.18, -0.09])), 0.020, 0.002, 8, W, b_h, R["gold"])
        g.add_sphere(tuple(p + np.array([0.0, 0.06, -0.03])), 0.022, W, b_h, rings=8, segs=10, region=R["gem_tide"])

    # Naga armored torso & chestplate
    add_torso(g, rm, spec, R["naga_scale"], R["dark_metal"], R["gold"], R["cloth"],
              R["naga_scale"], R["leather"], waist_r=(0.25, 0.17), chest_r=(0.31, 0.2), pecs=0.03)
    for sx in (-1, 1):
        g.add_sphere((sx * 0.13, spec.shoulder_y - 0.07, 0.17), 0.12, W, b_ch, rings=10, segs=14, scale=(1.1, 0.9, 0.8), region=R["naga_scale"])
        g.add_sphere((sx * 0.13, spec.shoulder_y - 0.07, 0.24), 0.032, W, b_ch, rings=8, segs=10, region=R["gem_tide"])

    # Primary pair of arms (biped arm bones)
    for st in ("L", "R"):
        add_armored_arm(g, rm, st, spec, R["naga_scale"], R["dark_metal"], R["gold"], R["skin"], style="mail", pauldron_s=0.90)

    # Graceful secondary Naga lower-rib arm pair (classic 4-armed Sea Witch proportions, naturally bent elbows!)
    for st, sx in (("L", -1.0), ("R", 1.0)):
        b_cl = rm.j(f"Clavicle_{st}")
        p0 = (sx * 0.25, spec.shoulder_y - 0.18, -0.02)
        p1 = (sx * 0.47, spec.shoulder_y - 0.34, 0.04)
        p2 = (sx * 0.44, spec.shoulder_y - 0.24, 0.26)
        g.add_tube([p0, p1, p2], [0.058, 0.046, 0.032], 12, W, b_cl, region=R["skin"])
        g.add_sphere(p0, 0.068, W, b_cl, rings=8, segs=12, region=R["gold"])
        g.add_torus(p2, 0.038, 0.009, (0, 0, 1), W, b_cl, segs_R=16, region=R["gold"])
        # Curved coral-tide ceremonial daggers in secondary lower hands
        g.add_tube([p2, (p2[0] + sx * 0.03, p2[1] + 0.14, p2[2] + 0.22), (p2[0] + sx * 0.04, p2[1] + 0.26, p2[2] + 0.32)],
                   [0.020, 0.014, 0.003], 8, W, b_cl, region=R["gem_tide"])

    # Naga sea-witch head: sculpted face, glowing turquoise eyes, serpentine gold headdress & crown
    hy, b_hd = spec.head_y, rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=1.04, jaw_w=0.088)
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_tide"], dx=0.046, y_off=0.018, z_front=0.122, size=0.016)
    # Fan of snake-like crest spines sweeping back from crown
    for k in range(7):
        a = (k - 3) * 0.26
        base = (math.sin(a) * 0.12, hy + 0.14, -0.02)
        tip = (math.sin(a) * 0.34, hy + 0.30 + math.cos(a) * 0.10, -0.26)
        g.add_tube([base, ((base[0] + tip[0]) * 0.5, tip[1] - 0.02, (base[2] + tip[2]) * 0.5), tip],
                   [0.028, 0.020, 0.003], 8, W, b_hd, region=R["gold"])
    # Flowing dark-teal hair tresses down back
    for sx in (-1, -0.5, 0, 0.5, 1):
        g.add_tube([(sx * 0.1, hy + 0.1, -0.1), (sx * 0.15, hy - 0.12, -0.16), (sx * 0.18, hy - 0.36, -0.18)],
                   [0.036, 0.030, 0.010], 8, W, b_hd, region=R["hair"])
    g.add_revolve([(0.148, 0.07), (0.154, 0.12), (0.146, 0.13)], 28, W, b_hd, region=R["gold"], center=(0, hy, -0.01))

    # Primary weapons: single ornate Coral-Frost Sea Witch Bow in Hand_L + Serpent Glaive in Hand_R
    rm.weapon_ranges = []
    def _naga_bow_main():
        b_l = rm.j("Hand_L")
        with g.push(rm.joint_frame("Hand_L") @ mat_translate(0, -0.05, 0)):
            bow = [(0, -0.56, 0.08), (0, -0.28, 0.20), (0, 0, 0.24), (0, 0.28, 0.20), (0, 0.56, 0.08)]
            g.add_tube(bow, [0.020, 0.032, 0.038, 0.032, 0.020], 10, W, b_l, region=R["coral_bow"])
            g.add_tube([bow[0], bow[-1]], 0.0045, 4, W, b_l, region=R["gem_tide"])
            g.add_sphere((0, 0, 0.24), 0.046, W, b_l, rings=10, segs=14, region=R["gem_tide"])
        b_r = rm.j("Hand_R")
        with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.05, 0)):
            g.add_tube([(0, 0, -0.42), (0, 0, 0.78)], [0.020, 0.022], 10, W, b_r, region=R["gold"])
            g.add_tube([(0, 0, 0.74), (0, 0, 1.08)], [0.042, 0.003], 10, W, b_r, region=R["gem_tide"])
    _record_weapon(rm, _naga_bow_main)
    _finalize_boss_clips(rm, "dual_wield", has_wings=False)
    return rm


# ===========================================================================
# Summon models for Boss skills
# ===========================================================================

def build_cthun_tentacle():
    """Summonable C'Thun tentacle (uses skeleton so engine animates it)."""
    rm = RiggedModel("summon_cthun_tentacle")
    atlas = _build_atlas(3301, {
        "steel": (72, 52, 58), "gold": (176, 62, 74), "cloth_base": (64, 34, 48),
        "cape_base": (40, 22, 34), "cape_border": (168, 48, 92),
        "skin_base": (136, 66, 74), "leather_base": (48, 26, 34), "hair_base": (120, 46, 66),
        "dark_metal": (56, 34, 46),
    }, [
        ("tentacle_flesh", make_skin(256, (154, 72, 86), mottle=0.2), 0.05, 0.46),
        ("gem_void", make_gold(256, (186, 52, 255), pattern=False), 0.1, 0.12),
        ("c_thun_carapace", make_steel(256, (86, 54, 72), grime=0.2), 0.18, 0.62),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.1, shoulder_y=1.6, leg_x=0.14, arm_x=0.35)
    create_biped_rig(rm, spec, cape=False)
    # Bind tentacle body to Spine/Chest chain so biped poses whip it around
    b_root, b_sp, b_ch = rm.j("Root"), rm.j("Spine"), rm.j("Chest")
    g = rm.geo
    g.add_revolve([(0.62, 0.0), (0.56, 0.14), (0.44, 0.35), (0.0, 0.42)], 24, W, b_root, region=R["c_thun_carapace"])
    pts = [(0.0, 0.2, 0.0), (0.04, 0.9, 0.0), (0.1, 1.7, 0.06), (0.18, 2.5, 0.16), (0.3, 3.2, 0.34)]
    radii = [0.4, 0.33, 0.24, 0.15, 0.03]
    # Smooth 24-point curve for smooth skinning along Spine/Chest
    dense_p, dense_r = [], []
    for i in range(64):
        t = i / 63.0
        bend = 0.3 * (t ** 1.8)
        dense_p.append((math.sin(t * 1.2) * bend, 0.15 + t * 3.1, bend * 0.6))
        dense_r.append(0.4 * (1.0 - 0.92 * t) + 0.02)
    b_body = rm.j("Spine")
    g.add_tube(dense_p, dense_r, 36, W, b_body, region=R["tentacle_flesh"])
    # Re-weight upper half of tube to Chest so it bends nicely
    b_ch_idx = rm.j("Chest")
    for vi, p in enumerate(g.pos):
        if p[1] > 1.5 and abs(p[0]) < 1.0:
            w = min(0.65, max(0.0, (p[1] - 1.5) / 2.0))
            g.joints[vi] = [b_sp, b_ch_idx, 0, 0]
            g.weights[vi] = [1.0 - w, w, 0.0, 0.0]
    for i in range(2, 62, 1):
        p = dense_p[i]
        g.add_torus((p[0], p[1], p[2] + dense_r[i] * 0.85), dense_r[i] * 0.26, dense_r[i] * 0.09, (0, 1, 0),
                    W, b_sp, segs_R=18, segs_r=10, region=R["gem_void"])
        g.add_sphere((p[0], p[1], p[2] + dense_r[i] * 0.88), dense_r[i] * 0.24, W, b_sp, rings=8, segs=12, region=R["c_thun_carapace"])
    _finalize_boss_clips(rm, "sword", has_wings=False)
    rm.weapon_ranges = []
    return rm


def build_phoenix():
    """Summonable Kael'thas phoenix: flame-winged bird with long tail plumes."""
    rm = RiggedModel("summon_phoenix")
    atlas = _build_atlas(3302, {
        "steel": (232, 152, 44), "gold": (252, 204, 84), "cloth_base": (200, 48, 26),
        "cape_base": (180, 36, 22), "cape_border": (255, 190, 60),
        "skin_base": (228, 110, 42), "leather_base": (86, 36, 24), "hair_base": (255, 168, 40),
        "dark_metal": (90, 40, 32),
    }, [
        ("phoenix_feather", make_skin(256, (238, 108, 36), mottle=0.12), 0.18, 0.42),
        ("gem_flame", make_gold(256, (255, 196, 64), pattern=False), 0.15, 0.12),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.85, shoulder_y=1.28, leg_x=0.12, arm_x=0.28)
    create_biped_rig(rm, spec, cape=False)
    add_wing_rig(rm, spec, span=1.35, spread_z=-0.12)
    # 2 tail plume bones -> 25 + 4 + 2 = 31 joints
    t1 = rm.add_joint("Plume_1", (0, spec.hip_y - 0.05, -0.2), rm.j("Hips"))
    rm.add_joint("Plume_2", (0, spec.hip_y - 0.16, -0.85), t1)
    g = rm.geo

    b_ch, b_h, b_hd = rm.j("Chest"), rm.j("Hips"), rm.j("Head")
    # Bird body & breast
    g.add_sphere((0, spec.hip_y + 0.12, 0.05), 0.3, W, b_h, rings=14, segs=20, scale=(0.85, 0.85, 1.45), region=R["phoenix_feather"])
    # Neck & raptor head with hooked golden beak and crest plumes
    g.add_tube([(0, spec.hip_y + 0.24, 0.22), (0, spec.shoulder_y, 0.36), (0, spec.head_y - 0.02, 0.42)],
               [0.14, 0.1, 0.09], 12, W, b_ch, region=R["phoenix_feather"])
    g.add_sphere((0, spec.head_y, 0.44), 0.12, W, b_hd, rings=10, segs=16, scale=(0.85, 0.95, 1.15), region=R["phoenix_feather"])
    g.add_tube([(0, spec.head_y - 0.01, 0.54), (0, spec.head_y - 0.06, 0.68)], [0.045, 0.005], 8, W, b_hd, region=R["gold"])
    add_glowing_eye_pair(g, b_hd, R, spec.head_y, R["gem_flame"], dx=0.078, y_off=0.028, z_front=0.5, size=0.016)
    for k in range(5):
        off = (k - 2) * 0.05
        g.add_tube([(off * 0.4, spec.head_y + 0.1, 0.4), (off * 2.0, spec.head_y + 0.3, 0.1), (off * 2.6, spec.head_y + 0.26, -0.14)],
                   [0.025, 0.018, 0.004], 6, W, b_hd, region=R["gem_flame"])

    # Wide layered fire-feather wings on Wing joints
    for side, sx in (("L", -1.0), ("R", 1.0)):
        b1 = rm.j(f"Wing_{side}_1")
        b2 = rm.j(f"Wing_{side}_2")
        root = np.array(rm.rest_t[b1])
        mid = np.array(rm.rest_t[b2])
        tip = mid + np.array([sx * 0.85, 0.18, -0.15])
        g.add_tube([tuple(root), tuple(mid), tuple(tip)], [0.09, 0.065, 0.012], 10, W, b1, region=R["gold"])
        for f in range(48):
            ft = f / 47.0
            base = root * (1 - ft) + tip * ft
            blen = 0.58 - 0.22 * ft
            end = base + np.array([sx * 0.08, -0.12, -blen])
            b_f = b2 if ft > 0.45 else b1
            g.add_tube([tuple(base), tuple((base + end) * 0.5 + np.array([0, 0.03, 0])), tuple(end)],
                       [0.05, 0.046, 0.008], 18, W, b_f, region=R["phoenix_feather"])
        # Arm claw/talon legs folded under body
        b_leg = rm.j(f"Thigh_{side}")
        g.add_tube([(sx * 0.13, spec.hip_y - 0.12, 0.05), (sx * 0.15, 0.32, 0.14), (sx * 0.16, 0.18, 0.24)],
                   [0.045, 0.032, 0.02], 12, W, b_leg, region=R["gold"])

    # Long flowing phoenix tail ribbons on Plume joints
    for pi, jn in enumerate(("Plume_1", "Plume_2")):
        b_p = rm.j(jn)
        p0 = np.array(rm.rest_t[b_p])
        nxt = (p0 + np.array([0, -0.1, -0.75]))
        for r_i in range(5):
            ox = (r_i - 2) * 0.08
            pts = [tuple(p0 + np.array([ox, 0, 0]))] + [
                tuple(p0 * (1 - u) + nxt * u + np.array([ox * (1.0 + u), 0.06 * math.sin(u * 3.14), 0]))
                for u in (0.25, 0.5, 0.75, 1.0)
            ]
            g.add_tube(pts, [0.05, 0.048, 0.042, 0.032, 0.008], 18, W, b_p, region=R["phoenix_feather"] if r_i != 2 else R["gem_flame"])

    # Custom bird clips (flap wings, fly bob, dive attack, cast flare, fall)
    def bird_pose(t, dur, flap_speed, flap_amp, lunge=0.0, dead=False):
        w = math.tau * t / dur
        flap = math.sin(w * flap_speed) * flap_amp
        fold = 0.18 + math.cos(w * flap_speed) * 0.12
        rot = {
            "Chest": (-0.1 + lunge * 0.4, 0, math.sin(w) * 0.04),
            "Head": (0.12 - lunge * 0.2, 0, 0),
            "Wing_L_1": (0.0, -fold * 0.4, -flap),
            "Wing_L_2": (0.0, -fold * 0.5, -flap * 0.6),
            "Wing_R_1": (0.0, fold * 0.4, flap),
            "Wing_R_2": (0.0, fold * 0.5, flap * 0.6),
            "Plume_1": (0.18 + math.sin(w * flap_speed - 0.8) * 0.12, 0, 0),
            "Plume_2": (0.15 + math.sin(w * flap_speed - 1.5) * 0.18, 0, 0),
            "Thigh_L": (0.5, 0, 0), "Thigh_R": (0.5, 0, 0),
            "Shin_L": (-0.8, 0, 0), "Shin_R": (-0.8, 0, 0),
        }
        off = (0.0, math.sin(w * flap_speed) * 0.04, lunge * math.sin(w))
        if dead:
            f = min(1.0, t / dur)
            rot["Chest"] = (-1.3 * f, 0, 0.6 * f)
            rot["Wing_L_1"] = (0.0, -0.6 * f, 1.1 * f)
            rot["Wing_R_1"] = (0.0, 0.6 * f, -1.1 * f)
            off = (0.0, -0.5 * f, 0.0)
        return rot, off

    rm.add_clip("Idle", 2.0, 20, lambda t: bird_pose(t, 2.0, 2, 0.28))
    rm.add_clip("Move", 0.8, 30, lambda t: bird_pose(t, 0.8, 2, 0.55))
    rm.add_clip("Attack", 0.9, 30, lambda t: bird_pose(t, 0.9, 3, 0.6, lunge=0.9))
    rm.add_clip("Cast", 1.2, 30, lambda t: bird_pose(t, 1.2, 4, 0.75, lunge=0.3))
    rm.add_clip("Dead", 1.1, 30, lambda t: bird_pose(t, 1.1, 1, 0.2, dead=True))
    for cn, my in (("Idle", 0.02), ("Move", 0.05), ("Attack", 0.02), ("Dead", 0.03)):
        ground_clamp_clip(rm, cn, my)
    rm.weapon_ranges = []
    return rm


NEW_BOSS_MODEL_BUILDERS = {
    "onyxia": build_onyxia,
    "cthun": build_cthun,
    "kaelthas": build_kaelthas,
    "vashj": build_vashj,
}

SUMMON_MODEL_BUILDERS = {
    "cthun_tentacle": build_cthun_tentacle,
    "phoenix": build_phoenix,
}
