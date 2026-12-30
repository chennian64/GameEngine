"""High-detail 3D models for the Hunter class: Dragonstalker mail hunter, Frostsaber pet and Rhok'delar bow."""
from __future__ import annotations

import math
import numpy as np
from PIL import Image, ImageDraw

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate
from materials import Atlas, fill_patches, make_fur, make_gold, make_leather, make_skin
from hd_common import (
    WHITE as W,
    RigSpec,
    add_armored_arm,
    add_cape,
    add_leg,
    add_tabard,
    add_torso,
    blend2,
    create_biped_rig,
    ground_clamp_clip,
    pose_lerp,
)
from hd_models import _attack_pose, _dead_pose, _idle_pose, _move_pose, add_skull_head
from hd_models_extra import add_arrow
from class_models import _record_weapon


def add_rhokdelar_bow(g, rm, hand_name, R, s=1.0, weights=None):
    """Rhok'delar, Longbow of the Ancient Keepers: ornate living-wood & gold longbow with emerald gems.
    In hand-local space grip axis is Z (limbs along +-Z, belly toward -Y, string plane at y=+0.05)."""
    b = weights if weights is not None else rm.j(hand_name)
    jm = rm.joint_frame(hand_name) if hand_name else np.eye(4)
    with g.push(jm @ mat_translate(0, -0.055 * s, 0.0)):
        # Smooth C-curve longbow limbs with recurve tips (sweep in Y-Z plane, thickness in X)
        base_pts = np.array([
            (0.0, 0.00, 0.00),
            (0.0, -0.16, 0.20),
            (0.0, -0.34, 0.40),
            (0.0, -0.36, 0.58),
            (0.0, -0.14, 0.76),
            (0.0, 0.06, 0.90),
        ])
        for sign in (1, -1):
            secs = []
            n_s = 36
            for i in range(n_s + 1):
                u = i / n_s
                fi = u * (len(base_pts) - 1)
                k0 = min(len(base_pts) - 2, int(fi))
                f = fi - k0
                p = base_pts[k0] * (1 - f) + base_pts[k0 + 1] * f
                # Leaf-flared limb profile widest at u~0.22 then tapering
                flare = 1.0 + 0.55 * math.exp(-((u - 0.22) / 0.14) ** 2)
                wx = 0.034 * (1 - 0.5 * u) * s
                wy = 0.042 * (1 - 0.5 * u) * flare * s
                ring = []
                for k in range(12):
                    a = 2 * math.pi * k / 12 + math.pi / 12
                    ring.append((p[0] + math.cos(a) * wx, p[1] + math.sin(a) * wy, sign * p[2] * s))
                secs.append(ring)
            g.add_loft(secs, W, b, region=R["wood"])

            # Gold leaf-scroll filigree along outer belly of limb + emerald cabochons
            filigree = []
            for i in range(22):
                u = 0.08 + 0.84 * (i / 21)
                fi = u * (len(base_pts) - 1)
                k0 = min(len(base_pts) - 2, int(fi))
                f = fi - k0
                p = base_pts[k0] * (1 - f) + base_pts[k0 + 1] * f
                filigree.append((p[0], (p[1] - 0.026) * s, sign * p[2] * s))
            g.add_tube(filigree, [0.007 * s] * len(filigree), 8, W, b, region=R["gold"])
            for u_g in (0.26, 0.52, 0.78):
                fi = u_g * (len(base_pts) - 1)
                k0 = min(len(base_pts) - 2, int(fi))
                f = fi - k0
                p = base_pts[k0] * (1 - f) + base_pts[k0 + 1] * f
                g.add_sphere((0.0, (p[1] - 0.03) * s, sign * p[2] * s), 0.018 * s, W, b,
                             rings=8, segs=12, scale=(0.7, 1.0, 1.4), region=R["gem_emerald"])

            # Gilded horn nock at tip
            tip = base_pts[-1]
            g.add_sphere((0.0, tip[1] * s, sign * tip[2] * s), 0.022 * s, W, b,
                         rings=8, segs=10, scale=(0.9, 1.2, 1.5), region=R["gold"])

        # Leather-wrapped riser handle with gold ferrules
        g.add_tube([(0, 0.01 * s, -0.11 * s), (0, 0.01 * s, 0.11 * s)],
                   [0.027 * s, 0.027 * s], 16, W, b, region=R["leather"])
        for zc in (-0.115, -0.055, 0.055, 0.115):
            g.add_torus((0, 0.01 * s, zc * s), 0.027 * s, 0.0055 * s, (0, 0, 1), W, b,
                        segs_R=20, segs_r=8, region=R["gold"])

        # Crescent golden riser crest (elven sun motif above grip)
        for sy in (1, -1):
            cres = []
            for i in range(13):
                a = -0.95 + 1.9 * (i / 12)
                cres.append((0.0, (-0.03 + math.cos(a) * 0.07) * s, sy * (0.15 + math.sin(a) * 0.07) * s))
            g.add_tube(cres, [0.006 * s, 0.011 * s] + [0.013 * s] * 9 + [0.011 * s, 0.005 * s], 8, W, b, region=R["gold"])

        # Taut bowstring between nocks
        tip_z = 0.90 * s
        tip_y = 0.06 * s
        g.add_tube([(0, tip_y, -tip_z), (0, tip_y, 0), (0, tip_y, tip_z)],
                   [0.0032 * s, 0.0038 * s, 0.0032 * s], 6, W, b, region=R["bone"])


def build_hunter():
    rm = RiggedModel("hunter")
    atlas = Atlas(rows=6, seed=2111)
    fill_patches(atlas, {
        "steel": (76, 128, 98), "gold": (226, 178, 74), "cloth_base": (26, 88, 52),
        "cloth_emblem": "tabard", "cape_base": (30, 96, 56), "cape_border": (222, 178, 82),
        "skin_base": (228, 182, 146), "hair_base": (138, 48, 34), "leather_base": (96, 62, 36),
        "dark_leather": (52, 34, 24), "wood_base": (112, 70, 36), "dark_metal": (54, 74, 62),
        "chainmail_col": (92, 126, 106), "fur_base": (74, 52, 34), "bone_base": (234, 226, 204),
        "eye_col": (86, 196, 120),
    })
    # Dragonstalker emerald dragonscale plates + mail sheen
    atlas.add("dragon_scale", make_leather(256, (42, 118, 74)), metallic=0.45, roughness=0.42,
              post=lambda im, d, cs: [
                  d.arc([x - 28, y - 22, x + 28, y + 26], 10, 170, fill=(18, 66, 40, 255), width=4)
                  for y in range(16, cs, 36) for x in range(18 + (18 if (y // 36) % 2 else 0), cs, 36)
              ])
    atlas.add("gem_emerald", make_gold(256, (52, 232, 132), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("gem_crimson", make_gold(256, (236, 62, 52), pattern=False), metallic=0.2, roughness=0.15)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.152, arm_x=0.355)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    b_c, b_h, b_sp = rm.j("Chest"), rm.j("Hips"), rm.j("Spine")

    # Dragonstalker T2 chainmail cuirass with athletic V-taper & gold trim
    add_torso(g, rm, spec, R["dragon_scale"], R["chainmail"], R["gold"], R["cloth"],
              R["chainmail"], R["dark_leather"], waist_r=(0.198, 0.140), chest_r=(0.272, 0.178), pecs=0.022, collar_style="leather")
    # Mail skirt + forest-green front/back war tabards
    g.add_revolve([(0.232, -0.25), (0.218, -0.11), (0.212, -0.01)], 28, W, b_h,
                  region=R["chainmail"], center=(0, spec.hip_y - 0.02, 0), scale_xz=(1, 0.74))
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.05, length=0.58, width=0.26, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.05, length=0.54, width=0.24, back=True)
    add_cape(g, rm, spec, R["cape"], length=1.28, top_w=0.44, bot_w=0.82)

    # Chest dragon-eye medallion
    g.add_torus((0, spec.shoulder_y - 0.17, 0.180), 0.052, 0.010, (0, 0, 1), W, b_c, segs_R=26, region=R["gold"])
    g.add_sphere((0, spec.shoulder_y - 0.17, 0.186), 0.028, W, b_c, rings=10, segs=12,
                 scale=(0.95, 1.35, 0.55), region=R["gem_emerald"])

    # Mail legs, sculpted greaves & Dragonstalker mail pauldrons (no duplicate sphere stacking!)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["chainmail"], R["dark_leather"], R["dark_leather"], R["gold"], style="mail")
        add_armored_arm(g, rm, st, spec, R["dragon_scale"], R["chainmail"], R["gold"], R["dark_leather"],
                       style="mail", s=0.98, pauldron_s=0.92)

    # Dragonstalker signature curved dorsal dragonspines & emerald gem mounted cleanly onto sculpted pauldrons
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        with g.push(mat_translate(sx * (spec.arm_x + 0.015), spec.shoulder_y + 0.055, 0.01) @ mat_rot_z(sx * -0.22)):
            for dz, hh in ((0.0, 0.21), (-0.075, 0.16), (0.075, 0.135)):
                hp = [(sx * 0.03, 0.055, dz), (sx * 0.11, 0.12 + hh * 0.4, dz - 0.045), (sx * 0.15, 0.06 + hh, dz - 0.105)]
                g.add_tube(hp, [0.028, 0.018, 0.003], 10, W, b_a, region=R["bone"])
            g.add_sphere((sx * 0.045, 0.075, 0.125), 0.024, W, b_a, rings=10, segs=12, scale=(0.9, 1.2, 0.7), region=R["gem_emerald"])

    # Dragonstalker T2 helm: crimson-haired hunter face under dragon-skull visage helm with green dragon-eye lenses & horns
    hy = spec.head_y
    b_hd = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=1.02, jaw_w=0.092)
    # Braided auburn side hair visible below helm
    for sx in (-1, 1):
        bp = [(sx * 0.105, hy + 0.03, -0.02), (sx * 0.118, hy - 0.07, -0.01), (sx * 0.112, hy - 0.16, 0.0)]
        g.add_tube(bp, [0.026, 0.024, 0.014], 10, W, b_hd, region=R["hair"])
        g.add_torus((sx * 0.114, hy - 0.12, -0.005), 0.022, 0.006, (0, 1, 0), W, b_hd, region=R["gold"])

    # Open-face dragonscale helm dome & neck guard
    open_arc = 2 * math.pi - 1.9
    open_start = math.pi / 2 + 0.95
    g.add_revolve([(0.148, -0.04), (0.152, 0.05), (0.138, 0.14), (0.082, 0.198), (0.0, 0.215)],
                  28, W, b_hd, region=R["dragon_scale"], center=(0, hy, -0.018), scale_xz=(1.02, 1.12),
                  start_angle=open_start, arc=open_arc)
    # Front crown plate bridging naturally over forehead right above eyebrows
    g.add_revolve([(0.144, 0.088), (0.138, 0.150), (0.074, 0.206), (0.0, 0.218)], 20, W, b_hd,
                  region=R["dragon_scale"], center=(0, hy, -0.010), scale_xz=(1.02, 1.12),
                  start_angle=math.pi / 2 - 0.95, arc=1.9)
    # Cheek guards framing jaw cleanly
    for sx in (-1, 1):
        g.add_rounded_box((sx * 0.128, hy - 0.055, 0.045), (0.028, 0.095, 0.075), 0.01,
                          W, b_hd, region=R["dragon_scale"])
        g.add_rounded_box((sx * 0.05, hy + 0.076, 0.142), (0.052, 0.015, 0.022), 0.004,
                          W, b_hd, region=R["gem_emerald"])
    # Dark steel brow visor band framing eyes cleanly + gold center dragon crest
    g.add_revolve([(0.146, 0.055), (0.150, 0.090)], 20, W, b_hd, region=R["dark_metal"],
                  center=(0, hy, -0.005), scale_xz=(1.02, 1.13), start_angle=math.pi / 2 - 0.95, arc=1.9)
    g.add_rounded_box((0, hy + 0.15, 0.14), (0.032, 0.11, 0.034), 0.008, W, b_hd, region=R["gold"])
    g.add_sphere((0, hy + 0.145, 0.16), 0.024, W, b_hd, rings=10, segs=12, region=R["gem_crimson"])
    # Sweeping dragon horns from temples
    for sx in (-1, 1):
        hp = [(sx * 0.135, hy + 0.11, -0.01), (sx * 0.25, hy + 0.19, -0.05),
              (sx * 0.30, hy + 0.33, -0.12), (sx * 0.24, hy + 0.43, -0.17)]
        g.add_tube(hp, [0.044, 0.032, 0.018, 0.003], 12, W, b_hd, region=R["bone"])
        # Gold horn base collar
        g.add_torus((sx * 0.142, hy + 0.115, -0.012), 0.042, 0.009, (sx * 0.9, 0.7, -0.3), W, b_hd, region=R["gold"])

    # Quiver with fletched arrows on back + Rhok'delar bow in left hand
    b_spine = rm.j("Spine")
    with g.push(mat_translate(0.18, spec.hip_y + 0.38, -0.2) @ mat_rot_z(0.3) @ mat_rot_x(0.1)):
        q_secs = []
        for i in range(12):
            v = i / 11
            y = -0.28 + v * 0.64
            r = 0.066 + 0.016 * v
            q_secs.append([(math.cos(2 * math.pi * k / 18) * r, y, math.sin(2 * math.pi * k / 18) * r) for k in range(18)])
        g.add_loft(q_secs, W, lambda t, p: b_spine, region=R["dark_leather"])
        for yb in (-0.24, -0.02, 0.32):
            rr = 0.071 if yb < 0 else 0.083
            g.add_torus((0, yb, 0), rr, 0.008, (0, 1, 0), W, b_spine, segs_R=22, region=R["gold"])
        rng_q = np.random.default_rng(77)
        for ai in range(14):
            ang_a = ai * 2 * math.pi / 14
            rr_a = 0.036 + (ai % 2) * 0.017
            ax, az = math.cos(ang_a) * rr_a, math.sin(ang_a) * rr_a
            h_a = 0.62 + rng_q.uniform(-0.04, 0.05)
            add_arrow(g, (ax, h_a, az), (0, 1, 0), 0.78, R, b_spine)

    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_rhokdelar_bow(g, rm, "Hand_L", R, s=1.02))

    rm.add_clip("Idle", 2.2, 20, lambda t: _idle_pose(t, 2.2, "bow"))
    rm.add_clip("Move", 0.8, 30, lambda t: _move_pose(t, 0.8, "bow"))
    rm.add_clip("Attack", 1.2, 30, lambda t: _attack_pose(t, 1.2, "bow"))
    # Cast: bow arm sweeps wide in a commanding beast-call gesture + whistle hand to lips
    def _hunter_cast(t):
        dur = 1.3
        base = _idle_pose(t, dur, "bow")[0]
        gesture = {
            "Hips": (0.0, 0.22, 0), "Spine": (-0.08, 0.18, 0), "Chest": (-0.06, 0.14, 0), "Head": (-0.12, -0.18, 0),
            "Arm_L": (-1.25, 0.35, -0.32), "Forearm_L": (-0.25, 0, 0), "Hand_L": (0.05, 0, 0),
            "Arm_R": (-1.55, -0.25, 0.2), "Forearm_R": (-2.05, 0.2, 0), "Hand_R": (-0.3, 0, 0),
            "Cape_1": (-0.15, 0, 0), "Cape_2": (-0.1, 0, 0),
        }
        p = t / dur
        w = math.sin(math.pi * min(1.0, p)) ** 0.7
        out = pose_lerp(base, gesture, w)
        out["__root_offset__"] = (0, 0.03 * w, 0)
        return out
    rm.add_clip("Cast", 1.3, 30, _hunter_cast)
    rm.add_clip("Dead", 1.05, 30, lambda t: _dead_pose(t, 1.05, "bow"))
    from generate_locomotion_clips import add_locomotion_clips
    add_locomotion_clips(rm)
    for c, m in (("Idle", 0.008), ("Move", 0.005), ("Attack", 0.01), ("Cast", 0.01), ("Dead", 0.018)):
        ground_clamp_clip(rm, c, m)
    return rm


def build_hunter_pet():
    """Frostsaber companion: sleek armored arcane-frost wolf with custom quadruped rig and 5 clips."""
    rm = RiggedModel("hunter_pet")
    atlas = Atlas(rows=5, seed=2112)
    fill_patches(atlas, {
        "steel": (120, 172, 206), "gold": (220, 184, 92), "cloth_base": (44, 118, 172),
        "leather_base": (86, 60, 40), "skin_base": (150, 196, 224), "hair_base": (170, 216, 244),
        "wood_base": (96, 66, 40), "fur_base": (196, 228, 248), "chainmail_col": (118, 158, 188),
        "dark_metal": (62, 92, 122), "bone_base": (240, 244, 250),
    })
    atlas.add("fur_light", make_fur(256, (212, 236, 252)), metallic=0.0, roughness=0.8)
    atlas.add("fur_shadow", make_fur(256, (122, 172, 214)), metallic=0.0, roughness=0.82)
    atlas.add("rune_frost", make_gold(256, (96, 224, 255), pattern=False), metallic=0.1, roughness=0.15)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    # Quadruped skeleton: Root -> Pelvis -> Spine -> Chest -> Neck -> Head (+Jaw, Ear_L/R), Tail_1/2/3, 4 legs
    root = rm.add_joint("Root", (0, 0, 0))
    pelvis = rm.add_joint("Pelvis", (0, 0.82, -0.42), root)
    spine = rm.add_joint("Spine", (0, 0.86, -0.05), pelvis)
    chest = rm.add_joint("Chest", (0, 0.90, 0.32), spine)
    neck = rm.add_joint("Neck", (0, 1.02, 0.56), chest)
    head = rm.add_joint("Head", (0, 1.12, 0.78), neck)
    rm.add_joint("Jaw", (0, 1.03, 0.86), head)
    rm.add_joint("Ear_L", (-0.11, 1.22, 0.74), head)
    rm.add_joint("Ear_R", (0.11, 1.22, 0.74), head)
    t1 = rm.add_joint("Tail_1", (0, 0.88, -0.66), pelvis)
    t2 = rm.add_joint("Tail_2", (0, 0.98, -0.96), t1)
    rm.add_joint("Tail_3", (0, 1.12, -1.22), t2)
    legs = {}
    for tag, lx, lz, parent in (
        ("FL", -0.2, 0.42, chest), ("FR", 0.2, 0.42, chest),
        ("BL", -0.2, -0.44, pelvis), ("BR", 0.2, -0.44, pelvis),
    ):
        up = rm.add_joint(f"Up_{tag}", (lx, 0.80, lz), parent)
        lo = rm.add_joint(f"Lo_{tag}", (lx, 0.42, lz + (0.02 if tag[0] == "F" else -0.06)), up)
        pa = rm.add_joint(f"Paw_{tag}", (lx, 0.08, lz + (0.04 if tag[0] == "F" else -0.02)), lo)
        legs[tag] = (up, lo, pa, lx, lz)

    g = rm.geo

    def body_w(t, p):
        z = p[2]
        if z < -0.25:
            return [(pelvis, 0.85), (spine, 0.15)]
        if z > 0.2:
            return [(chest, 0.85), (spine, 0.15)]
        return [(spine, 0.85), (chest if z > 0 else pelvis, 0.15)]

    # Torso loft along Z from rump (-0.66) to shoulders (+0.54)
    zs = [-0.68, -0.54, -0.36, -0.14, 0.10, 0.32, 0.50, 0.58]
    ry = [0.15, 0.22, 0.25, 0.24, 0.26, 0.30, 0.28, 0.20]
    rx = [0.13, 0.19, 0.22, 0.21, 0.24, 0.27, 0.24, 0.17]
    secs = []
    for i, z in enumerate(zs):
        cy = 0.86 + (0.04 * (i / (len(zs) - 1)))
        ring = []
        for k in range(20):
            a = 2 * math.pi * k / 20
            ring.append((math.cos(a) * rx[i], cy + math.sin(a) * ry[i], z))
        secs.append(ring)
    g.add_loft(secs, W, body_w, region=R["fur_light"])

    # Wolf neck mane: overlapping tufted fur clumps hugging neck & chest (no skirt cone)
    rng_m = np.random.default_rng(91)
    for mi in range(26):
        ang = 2 * math.pi * mi / 26
        for row, (mz, my, mr) in enumerate(((0.50, 0.98, 0.23), (0.60, 1.03, 0.20))):
            if math.sin(ang) < -0.75:
                continue
            px = math.cos(ang) * mr
            py = my + math.sin(ang) * mr * 0.85
            with g.push(mat_translate(px, py, mz) @ mat_rot_z(-ang + math.pi / 2) @ mat_rot_x(0.35)):
                g.add_sphere((0, -0.05, 0.02), 1.0, W, chest, rings=8, segs=10,
                             scale=(0.055, 0.11, 0.06), region=R["fur_shadow"] if (mi + row) % 3 == 0 else R["fur_light"])

    # Neck & head: wolf skull, muzzle, jaw with fangs, glowing cyan eyes, pointed ears
    g.add_tube([(0, 0.98, 0.54), (0, 1.08, 0.70), (0, 1.12, 0.78)], [0.17, 0.155, 0.14], 18, W, neck, region=R["fur_light"])
    with g.push(mat_translate(0, 1.13, 0.80)):
        b_h = head
        g.add_sphere((0, 0.02, 0.0), 0.155, W, b_h, rings=12, segs=18, scale=(0.95, 0.92, 1.12), region=R["fur_light"])
        # Tapered muzzle snout
        snout_secs = []
        for u, (zz, rr_y, rr_x, cy) in enumerate(((0.06, 0.09, 0.095, -0.01), (0.18, 0.075, 0.078, -0.025), (0.28, 0.055, 0.06, -0.03), (0.32, 0.04, 0.045, -0.028))):
            snout_secs.append([(math.cos(2 * math.pi * k / 14) * rr_x, cy + math.sin(2 * math.pi * k / 14) * rr_y, zz) for k in range(14)])
        g.add_loft(snout_secs, W, b_h, region=R["fur_light"])
        # Dark nose tip
        g.add_sphere((0, -0.022, 0.325), 0.036, W, b_h, rings=8, segs=10, scale=(1.1, 0.85, 0.8), region=R["dark_metal"])
        # Lower jaw + white fangs
        g.add_rounded_box((0, -0.088, 0.16), (0.11, 0.04, 0.26), 0.015, W, rm.j("Jaw"), region=R["fur_shadow"])
        for sx in (-1, 1):
            g.add_cyl_rel((sx * 0.048, -0.055, 0.25), (sx * 0.046, -0.105, 0.245), 0.012, 0.003, 8, W, rm.j("Jaw"), R["bone"])
            # Glowing cyan eyes + dark brow ridge
            g.add_sphere((sx * 0.092, 0.045, 0.115), 0.026, W, b_h, rings=8, segs=12, scale=(0.7, 0.9, 1.1), region=R["rune_frost"])
            g.add_rounded_box((sx * 0.094, 0.072, 0.11), (0.05, 0.022, 0.07), 0.006, W, b_h, region=R["fur_shadow"])
            # Frost-mark rune stripe on cheek
            g.add_tube([(sx * 0.12, 0.01, 0.08), (sx * 0.115, -0.01, 0.17)], [0.008, 0.004], 6, W, b_h, region=R["rune_frost"])
        # Pointed wolf ears on dedicated ear joints
        for sx, ename in ((-1, "Ear_L"), (1, "Ear_R")):
            eb = rm.j(ename)
            with g.push(mat_translate(sx * 0.095, 0.11, -0.04) @ mat_rot_z(sx * -0.25) @ mat_rot_x(-0.2)):
                ear_secs = []
                for v_i in range(8):
                    vv = v_i / 7
                    w_e = 0.052 * (1 - vv) ** 0.85 + 0.003
                    ear_secs.append([(math.cos(2 * math.pi * k / 10) * w_e, vv * 0.17,
                                      math.sin(2 * math.pi * k / 10) * w_e * 0.55) for k in range(10)])
                g.add_loft(ear_secs, W, eb, region=R["fur_shadow"])

    # Icy-blue mane crest down spine & neck
    for k in range(14):
        u = k / 13
        z_m = -0.35 + u * 1.05
        y_m = 1.09 + 0.06 * u
        b_m = spine if z_m < 0.2 else (chest if z_m < 0.45 else neck)
        with g.push(mat_translate(0, y_m, z_m) @ mat_rot_x(-0.45)):
            g.add_revolve([(0.05, -0.02), (0.045, 0.05), (0.01, 0.13), (0, 0.15)], 6, W, b_m,
                          region=R["rune_frost"], scale_xz=(0.35, 1.0))

    # Frost rune saddle & harness snug around torso (straps wrap around Z-axis cross-section)
    with g.push(mat_translate(0, 0.92, -0.06)):
        g.add_sphere((0, 0.135, 0), 0.24, W, spine, rings=12, segs=20, scale=(0.88, 0.32, 1.45), region=R["leather"])
        for z_b, reg_b, rad_b in ((0.14, R["gold"], 0.26), (-0.14, R["dark_leather"], 0.245)):
            g.add_torus((0, -0.03, z_b), rad_b, 0.013, (0, 0, 1), W, spine, segs_R=28, region=reg_b)
        g.add_sphere((0, 0.225, 0.14), 0.036, W, spine, rings=10, segs=12, region=R["rune_frost"])
    g.add_sphere((0, 0.94, 0.56), 0.2, W, chest, rings=10, segs=16, scale=(0.95, 0.95, 0.32), region=R["plate"])

    # Four muscular legs with paws & claws
    for tag, (up, lo, pa, lx, lz) in legs.items():
        is_f = tag[0] == "F"
        sx = -1 if lx < 0 else 1
        knee_y = 0.42
        pts_up = [(lx, 0.86, lz), (lx + sx * 0.01, 0.65, lz + (0.02 if is_f else 0.04)), (lx, knee_y, lz + (0.02 if is_f else -0.06))]
        g.add_tube(pts_up, [0.115, 0.095, 0.066], 14, W, up, region=R["fur_light"])
        # Frost-fur shoulder/hip tuft
        g.add_sphere((lx, 0.78, lz), 0.13, W, up, rings=10, segs=14, scale=(1.0, 1.15, 1.2), region=R["fur_shadow"])
        # Lower leg + blue-steel greave cuff
        pts_lo = [(lx, knee_y + 0.02, lz + (0.02 if is_f else -0.06)), (lx, 0.22, lz + (0.03 if is_f else -0.02)), (lx, 0.08, lz + (0.04 if is_f else -0.02))]
        g.add_tube(pts_lo, [0.068, 0.055, 0.05], 14, W, lo, region=R["fur_light"])
        g.add_revolve([(0.07, -0.03), (0.073, 0.03)], 16, W, lo, region=R["plate"],
                      center=(lx, 0.24, lz + (0.03 if is_f else -0.02)))
        # Broad paw + ivory claws
        px, pz = lx, lz + (0.06 if is_f else 0.0)
        g.add_sphere((px, 0.055, pz), 0.075, W, pa, rings=8, segs=12, scale=(1.05, 0.68, 1.3), region=R["fur_shadow"])
        for ci in (-1, 0, 1):
            cx = px + ci * 0.032
            g.add_cyl_rel((cx, 0.045, pz + 0.06), (cx, 0.022, pz + 0.115), 0.013, 0.002, 6, W, pa, R["bone"])

    # Sleek bushy wolf tail drooping naturally backward on 3 joints
    g.add_tube([(0, 0.88, -0.64), (0, 0.86, -0.8)], [0.048, 0.062], 12, W, t1, region=R["fur_light"])
    g.add_tube([(0, 0.86, -0.8), (0, 0.8, -1.02)], [0.062, 0.05], 12, W, t2, region=R["fur_light"])
    g.add_tube([(0, 0.8, -1.02), (0, 0.7, -1.2), (0, 0.62, -1.3)], [0.05, 0.032, 0.008], 10, W, rm.j("Tail_3"), region=R["fur_shadow"])

    # Animations: quadruped walk / bound / bite / howl / collapse
    def _pet_idle(t, dur=2.4):
        w = 2 * math.pi * t / dur
        s = math.sin(w)
        return {
            "Pelvis": (s * 0.02, 0, 0), "Spine": (s * 0.025, 0, 0), "Chest": (s * 0.02, 0, 0),
            "Neck": (-0.04 + s * 0.05, math.sin(w * 0.5) * 0.08, 0), "Head": (0.04 + s * 0.04, math.sin(w * 0.5) * 0.12, 0),
            "Tail_1": (0.12, math.sin(w * 1.5) * 0.22, 0), "Tail_2": (0.1, math.sin(w * 1.5 - 0.5) * 0.25, 0),
            "Tail_3": (0.05, math.sin(w * 1.5 - 1.0) * 0.2, 0),
            "Jaw": (max(0.0, math.sin(w * 2)) * 0.08, 0, 0),
        }

    def _pet_move(t, dur=0.62):
        w = 2 * math.pi * t / dur
        stride = 0.72
        return {
            "Pelvis": (math.sin(w * 2) * 0.06, 0, 0), "Spine": (math.cos(w) * 0.12, 0, 0),
            "Chest": (-math.cos(w) * 0.1, 0, 0), "Neck": (-0.06, 0, 0), "Head": (0.05, 0, 0),
            "Up_FL": (-math.sin(w) * stride, 0, 0), "Lo_FL": (max(0.0, math.cos(w)) * 0.85, 0, 0),
            "Paw_FL": (-0.1, 0, 0),
            "Up_FR": (-math.sin(w + 0.5) * stride, 0, 0), "Lo_FR": (max(0.0, math.cos(w + 0.5)) * 0.85, 0, 0),
            "Paw_FR": (-0.1, 0, 0),
            "Up_BL": (math.sin(w + 0.4) * stride * 0.9, 0, 0), "Lo_BL": (-max(0.0, -math.cos(w + 0.4)) * 0.9, 0, 0),
            "Paw_BL": (0.15, 0, 0),
            "Up_BR": (math.sin(w + 3.14) * stride * 0.9, 0, 0), "Lo_BR": (-max(0.0, -math.cos(w + 3.14)) * 0.9, 0, 0),
            "Paw_BR": (0.15, 0, 0),
            "Tail_1": (-0.25, math.sin(w) * 0.15, 0), "Tail_2": (-0.1, math.sin(w - 0.6) * 0.15, 0),
            "__root_offset__": (0, abs(math.sin(w)) * 0.06, 0),
        }

    def _pet_attack(t, dur=0.95):
        p = t / dur
        from hd_common import sample_keys
        return sample_keys([
            (0.0, _pet_idle(t, dur)),
            (0.3, {"Chest": (-0.22, 0, 0), "Neck": (-0.3, 0, 0), "Head": (-0.2, 0, 0), "Jaw": (0.55, 0, 0),
                   "Up_FL": (-0.85, 0, -0.1), "Lo_FL": (-0.4, 0, 0), "Up_FR": (-0.75, 0, 0.1), "Lo_FR": (-0.35, 0, 0),
                   "Tail_1": (0.35, 0, 0)}),
            (0.48, {"Pelvis": (-0.12, 0, 0), "Chest": (0.42, 0, 0), "Neck": (0.45, 0, 0), "Head": (0.35, 0, 0), "Jaw": (0.1, 0, 0),
                    "Up_FL": (0.25, 0, -0.05), "Lo_FL": (0.15, 0, 0), "Up_FR": (0.35, 0, 0.05), "Lo_FR": (0.1, 0, 0),
                    "Tail_1": (-0.25, 0, 0)}),
            (1.0, _pet_idle(t, dur)),
        ], p)

    def _pet_cast(t, dur=1.4):
        # Howl at the moon: rear head up, jaws wide open, front paws brace
        p = t / dur
        lift = math.sin(math.pi * min(1.0, p)) ** 0.8
        base = _pet_idle(t, dur)
        return pose_lerp(base, {
            "Spine": (-0.22 * lift, 0, 0), "Chest": (-0.32 * lift, 0, 0),
            "Neck": (-0.75 * lift, 0, 0), "Head": (-0.45 * lift, 0, 0), "Jaw": (0.65 * lift, 0, 0),
            "Tail_1": (-0.3 * lift, 0, 0), "Tail_2": (-0.2 * lift, 0, 0),
            "__root_offset__": (0, 0.04 * lift, 0),
        }, lift)

    def _pet_dead(t, dur=1.1):
        p = min(1.0, t / (dur * 0.7))
        e = 1 - (1 - p) ** 3
        return {
            "Pelvis": (0, 0, 1.32 * e), "Spine": (0, 0, 0.15 * e), "Chest": (0, 0, 0.12 * e),
            "Neck": (0.2 * e, 0.25 * e, 0.2 * e), "Head": (0.3 * e, 0.3 * e, 0.25 * e), "Jaw": (0.3 * e, 0, 0),
            "Tail_1": (0, 0.5 * e, 0), "Tail_2": (0, 0.4 * e, 0),
            "Up_FL": (-0.35 * e, 0, -0.2 * e), "Lo_FL": (0.9 * e, 0, 0),
            "Up_FR": (-0.5 * e, 0, -0.2 * e), "Lo_FR": (0.8 * e, 0, 0),
            "Up_BL": (0.4 * e, 0, -0.2 * e), "Lo_BL": (-0.9 * e, 0, 0),
            "Up_BR": (0.5 * e, 0, -0.2 * e), "Lo_BR": (-0.8 * e, 0, 0),
            "__root_offset__": (0.42 * e, -0.68 * e, 0),
        }

    rm.add_clip("Idle", 2.4, 20, _pet_idle)
    rm.add_clip("Move", 0.62, 30, _pet_move)
    rm.add_clip("Attack", 0.95, 30, _pet_attack)
    rm.add_clip("Cast", 1.4, 30, _pet_cast)
    rm.add_clip("Dead", 1.1, 30, _pet_dead)
    for c, m in (("Idle", 0.01), ("Move", 0.01), ("Attack", 0.01), ("Cast", 0.01), ("Dead", 0.015)):
        ground_clamp_clip(rm, c, m)
    return rm


def build_rhokdelar_standalone():
    """Standalone legendary longbow GLB (single root bone, vertical display pose in Y-Z plane)."""
    rm = RiggedModel("rhokdelar")
    atlas = Atlas(rows=5, seed=2113)
    fill_patches(atlas, {
        "steel": (230, 190, 96), "gold": (244, 202, 96), "cloth_base": (32, 128, 72),
        "leather_base": (110, 66, 32), "skin_base": (232, 188, 152), "hair_base": (140, 60, 34),
        "wood_base": (146, 94, 44), "fur_base": (80, 56, 36),
    })
    atlas.add("gem_emerald", make_gold(256, (52, 232, 132), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("rune_gold", make_gold(256, (255, 224, 120), pattern=False), metallic=0.95, roughness=0.18)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R
    rm.add_joint("Root", (0, 0, 0))
    b = 0
    g = rm.geo
    # Build in local frame with limbs along Y (vertical standing bow): reuse hand-frame builder via rot_x(pi/2)
    # hand frame Z -> +Y after Rx(pi/2): Rx(+90)*(0,0,1) = (0,-1,0), so use Rx(-90) -> (0, +1, 0).
    rm.add_clip  # keep API symmetry

    # Temporarily patch joint_frame-free custom transform by constructing fake matrix via push inside add helper:
    # add_rhokdelar_bow uses rm.joint_frame(hand_name); with identity matrix and hand_name="Root" it builds in X-Y? No: limbs along +-Z.
    # Build with identity then rotate all emitted vertices around X so Z -> Y.
    v0 = len(g.pos)
    # Monkey-free approach: pass identity via temporary single-joint frame using mat_rot_x baked below on raw pos
    fake_rm = rm
    # Override joint_frame temporarily via subclass-like lambda on instance
    orig_jf = fake_rm.joint_frame
    fake_rm.joint_frame = lambda name: mat_rot_x(math.pi / 2)  # local Z (bow axis) -> world -Y? Rx(pi/2)*(0,0,1) = (0,-1,0); symmetric so fine; local Y (belly) -> world +Z
    try:
        add_rhokdelar_bow(g, fake_rm, "Root", R, s=1.6, weights=b)
    finally:
        fake_rm.joint_frame = orig_jf

    # Extra floating rune ring around bow handle in vertical display pose
    g.add_torus((0, 0, 0.05), 0.24, 0.008, (0, 1, 0), W, b, segs_R=48, region=R["rune_gold"])

    ident_rot = (0.0, 0.0, 0.0)
    rm.add_clip("Idle", 2.0, 20, lambda t: ({"Root": (0, 0, math.sin(2 * math.pi * t / 2.0) * 0.03)}, (0, math.sin(2 * math.pi * t / 2.0) * 0.03, 0)))
    rm.add_clip("Move", 1.0, 20, lambda t: {"Root": ident_rot})
    rm.add_clip("Attack", 1.0, 20, lambda t: {"Root": (0.12 * math.sin(2 * math.pi * t), 0, 0)})
    rm.add_clip("Cast", 1.2, 20, lambda t: {"Root": (0, math.sin(2 * math.pi * t / 1.2) * 0.25, 0)})
    rm.add_clip("Dead", 1.0, 20, lambda t: {"Root": ident_rot})
    return rm
