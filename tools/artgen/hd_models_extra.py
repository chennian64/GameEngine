"""High-detail Archers, Hero, Ghoul, Ogre, Towers and Doodads.

All models embed PBR baseColor + metallicRoughness PNG atlases in their .glb and use
4-bone smooth skinning with standard clips Idle, Move, Attack, Cast, Dead.
"""
from __future__ import annotations

import math
import numpy as np
from PIL import Image

from gltf_kit import (
    RiggedModel,
    mat_rot_x,
    mat_rot_y,
    mat_rot_z,
    mat_translate,
    trs_matrix,
)
from materials import (
    Atlas,
    fill_patches,
    make_bone,
    make_cloth,
    make_fur,
    make_gold,
    make_granite,
    make_leather,
    make_shield_face,
    make_skin,
    make_steel,
    make_stone,
    make_wood,
)
from hd_common import (
    WHITE as W,
    RigSpec,
    add_armored_arm,
    add_cape,
    add_hand,
    add_leg,
    add_shield,
    add_sword,
    add_tabard,
    add_torso,
    blend2,
    create_biped_rig,
    ground_clamp_clip,
    add_muscle_limb,
    pose_lerp,
    sample_keys,
    smoothstep,
)
from hd_models import (
    _attack_pose,
    _cast_pose,
    _dead_pose,
    _idle_pose,
    _move_pose,
    add_head_hero,
    add_head_archer,
    add_plume,
)


# ---------------------------------------------------------------------------
# Archers: recurve bow & arrows
# ---------------------------------------------------------------------------

def add_recurve_bow(g, jm_hand, R, bone_hand, s=1.0):
    """Recurve bow in left fist. Handle axis = hand local Z (up when arm raised forward)."""
    with g.push(jm_hand @ mat_translate(0, -0.06 * s, 0.0)):
        limb_pts_up = np.array([
            (0, 0.0, 0.03),
            (0, -0.035, 0.18),
            (0, -0.075, 0.34),
            (0, -0.045, 0.50),
            (0, 0.055, 0.64),
        ])
        for sign in (1, -1):
            sections = []
            n_s = 24
            for i in range(n_s + 1):
                u = i / n_s
                idx_f = u * (len(limb_pts_up) - 1)
                k0 = min(len(limb_pts_up) - 2, int(idx_f))
                f = idx_f - k0
                p = limb_pts_up[k0] * (1 - f) + limb_pts_up[k0 + 1] * f
                w_half = 0.028 * (1 - 0.5 * u) * s
                d_half = 0.015 * (1 - 0.35 * u) * s
                # 8-pt rounded cross-section for smoother limb profile
                ring = []
                for k in range(8):
                    ang = 2 * math.pi * k / 8 + math.pi / 8
                    ring.append((p[0] + math.cos(ang) * w_half,
                                 p[1] + math.sin(ang) * d_half,
                                 sign * p[2]))
                sections.append(ring)
            g.add_loft(sections, W, bone_hand, region=R["wood"])
            tip = limb_pts_up[-1]
            # Horn siyah tip cap
            g.add_sphere((tip[0], tip[1], sign * tip[2]), 0.018 * s, W, bone_hand, rings=6, segs=8, region=R["bone"])
            # Decorative gold reinforcement bands along upper third of limb
            for u_b in (0.2, 0.65):
                idx_f = u_b * (len(limb_pts_up) - 1)
                k0 = min(len(limb_pts_up) - 2, int(idx_f))
                f = idx_f - k0
                p = limb_pts_up[k0] * (1 - f) + limb_pts_up[k0 + 1] * f
                with g.push(mat_translate(p[0], p[1], sign * p[2]) @ mat_rot_x(math.pi / 2)):
                    g.add_revolve([(0.022 * s, -0.014), (0.024 * s, 0.0), (0.022 * s, 0.014)], 12,
                                  W, bone_hand, region=R["gold"])

        # Leather wrapped grip + gold ferrules
        g.add_tube([(0, 0, -0.08), (0, 0, 0.08)], [0.025 * s, 0.025 * s], 16, W, bone_hand, region=R["leather"])
        for zc in (-0.088, 0.088):
            g.add_torus((0, 0, zc), 0.025 * s, 0.0045 * s, (0, 0, 1), W, bone_hand, segs_R=18, segs_r=8, region=R["gold"])
        # Bowstring between tips
        t_u = (0, 0.055 * s, 0.64 * s)
        t_d = (0, 0.055 * s, -0.64 * s)
        g.add_tube([t_d, (0, 0.05 * s, 0), t_u], [0.003, 0.0034, 0.003], 6, W, bone_hand, region=R["plain_cloth"])


def add_arrow(g, tip_pt, dir_vec, length, R, bone):
    d = np.asarray(dir_vec, float)
    d /= np.linalg.norm(d)
    tip = np.asarray(tip_pt, float)
    tail = tip - d * length
    g.add_tube([tail, tip], [0.0045, 0.0045], 6, W, bone, region=R["wood"])
    g.add_tube([tip, tip + d * 0.045], [0.012, 0.001], 4, W, bone, region=R["dark_metal"])
    u = np.cross(d, [0, 1, 0])
    if np.linalg.norm(u) < 1e-4:
        u = np.cross(d, [1, 0, 0])
    u /= np.linalg.norm(u)
    v = np.cross(d, u)
    for k in range(3):
        ang = k * 2 * math.pi / 3
        rdir = math.cos(ang) * u + math.sin(ang) * v
        p0 = tail + d * 0.02 + rdir * 0.004
        p1 = tail + d * 0.095 + rdir * 0.024
        p2 = tail + d * 0.11 + rdir * 0.004
        g.add_triangle(p0, p1, p2, W, bone, region=R["bone"])


def build_archer_hd():
    rm = RiggedModel("archer")
    atlas = Atlas(seed=202)
    fill_patches(atlas, {
        "steel": (140, 152, 164), "gold": (204, 166, 80), "cloth_base": (34, 122, 56),
        "cloth_emblem": "sniper_trim", "cape_base": (30, 102, 48), "skin_base": (228, 180, 142),
        "leather_base": (108, 70, 38), "dark_leather": (58, 40, 26), "hair_base": (112, 74, 38),
        "wood_base": (136, 88, 46), "chainmail_col": (108, 116, 124), "bone_base": (236, 230, 210),
    })
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    rm._reg = atlas.regions
    R = rm._reg

    spec = RigSpec(hip_y=0.95, shoulder_y=1.52, leg_x=0.145, arm_x=0.335)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo

    add_torso(g, rm, spec, R["plain_cloth"], R["plain_cloth"], R["gold"], R["cloth"],
              R["leather"], R["leather"], waist_r=(0.180, 0.130), chest_r=(0.240, 0.154), pecs=0.014, collar_style="leather")
    b_chest, b_spine, b_hips = rm.j("Chest"), rm.j("Spine"), rm.j("Hips")

    # Leather brigandine chest harness straps
    for sx in (-1, 1):
        strap_pts = [
            (sx * 0.07, spec.shoulder_y + 0.03, 0.03),
            (sx * 0.11, spec.shoulder_y - 0.12, 0.154),
            (sx * 0.06, spec.hip_y + 0.16, 0.148),
            (sx * 0.03, spec.hip_y + 0.04, 0.15),
        ]
        g.add_tube(strap_pts, 0.024, 8, W, b_chest, region=R["leather"], oval=(1.0, 0.4))
        bp = [(-sx * 0.14, spec.shoulder_y - 0.03, -0.14), (-sx * 0.0, spec.hip_y + 0.3, -0.17), (-sx * 0.15, spec.hip_y + 0.06, -0.15)]
        g.add_tube(bp, 0.024, 8, W, b_spine, region=R["leather"], oval=(1.0, 0.42))

    # Layered leather tassets around hips (8 curved plates)
    for k in range(8):
        ang = k * math.pi / 4 + math.pi / 8
        cx = math.sin(ang) * 0.21
        cz = math.cos(ang) * 0.148
        with g.push(mat_translate(cx, spec.hip_y - 0.09, cz) @ mat_rot_y(ang) @ mat_rot_x(0.12)):
            secs = []
            for r_i in range(6):
                v = r_i / 5
                y = 0.08 - v * 0.26
                w = 0.058 + v * 0.01
                z_b = 0.012 + v * 0.016
                secs.append([(-w, y, -z_b), (w, y, -z_b), (w, y, z_b + 0.012), (-w, y, z_b + 0.012)])
            g.add_loft(secs, W, blend2(b_hips, rm.j("Thigh_L") if cx < 0 else rm.j("Thigh_R"), 0.25, 0.3), region=R["leather"])
            for rx_off in (-0.04, 0.04):
                g.add_sphere((rx_off, 0.055, 0.028), 0.007, W, b_hips, rings=5, segs=8, region=R["gold"])

    # Fur mantle collar & asymmetric ranger shoulder capelet
    g.add_revolve([(0.24, -0.15), (0.245, -0.08), (0.205, 0.03), (0.13, 0.10)], 28, W,
                  lambda u, v, p: [(b_chest, 0.85), (b_spine, 0.15)], region=R["fur"],
                  center=(0, spec.shoulder_y - 0.04, -0.02), scale_xz=(1.05, 0.88))
    with g.push(mat_translate(-0.1, spec.shoulder_y + 0.02, -0.03)):
        def capelet(u, v):
            ang = math.pi * 0.55 + u * math.pi * 1.15
            r = 0.14 + 0.09 * v
            y = 0.03 - v * 0.34
            return (math.cos(ang) * r, y, math.sin(ang) * r)
        g.add_surface(capelet, None, 16, 10, W,
                      lambda u, v, p: [(b_chest, 1.0 - v * 0.5), (b_spine, v * 0.5)], region=R["cape"])

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["leather"], R["plain_cloth"], R["dark_leather"], R["gold"], style="ranger")
        add_armored_arm(g, rm, st, spec, R["leather"], R["plain_cloth"], R["gold"], R["plain_cloth"], style="ranger", s=0.95)

    # Forearm leather bracers with buckles
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_f = rm.j(f"Forearm_{st}")
        for tc in (0.2, 0.75):
            yy = spec.elbow_y + (spec.wrist_y - spec.elbow_y) * tc
            g.add_torus((sx * spec.arm_x, yy, 0.01), 0.061, 0.009, (0, 1, 0), W, b_f, segs_R=20, region=R["dark_leather"])

    # Quiver with 12 fletched arrows on back-right
    with g.push(mat_translate(0.17, spec.hip_y + 0.36, -0.19) @ mat_rot_z(0.28) @ mat_rot_x(0.12)):
        q_secs = []
        for i in range(12):
            v = i / 11
            y = -0.28 + v * 0.64
            r = 0.065 + 0.016 * v
            q_secs.append([(math.cos(2 * math.pi * k / 16) * r, y, math.sin(2 * math.pi * k / 16) * r) for k in range(16)])
        g.add_loft(q_secs, W, lambda t, p: b_spine, region=R["leather"])
        for yb in (-0.24, -0.04, 0.32):
            rr = 0.07 if yb < 0 else 0.082
            g.add_torus((0, yb, 0), rr, 0.008, (0, 1, 0), W, b_spine, segs_R=20, region=R["gold"])
        rng_q = np.random.default_rng(55)
        for ai in range(12):
            ang_a = ai * 2 * math.pi / 12
            rr_a = 0.038 + (ai % 2) * 0.016
            ax, az = math.cos(ang_a) * rr_a, math.sin(ang_a) * rr_a
            h_a = 0.62 + rng_q.uniform(-0.04, 0.05)
            add_arrow(g, (ax, h_a, az), (0, 1, 0), 0.78, R, b_spine)

    # Dagger in sheath on right hip
    with g.push(mat_translate(0.23, spec.hip_y - 0.05, 0.05) @ mat_rot_z(0.32)):
        g.add_rounded_box((0, -0.09, 0), (0.035, 0.2, 0.022), 0.008, W, b_hips, region=R["dark_leather"])
        g.add_rounded_box((0, 0.02, 0), (0.085, 0.018, 0.026), 0.005, W, b_hips, region=R["gold"])

    add_head_archer(rm, spec, R)
    add_recurve_bow(g, rm.joint_frame("Hand_L"), R, rm.j("Hand_L"), s=1.08)
    # (No static arrow in right hand; engine renders ProjectileSnapshot arrow in flight.)

    rm.add_clip("Idle", 2.2, 20, lambda t: _idle_pose(t, 2.2, "bow"))
    rm.add_clip("Move", 0.8, 30, lambda t: _move_pose(t, 0.8, "bow"))
    rm.add_clip("Attack", 1.2, 30, lambda t: _attack_pose(t, 1.2, "bow"))
    rm.add_clip("Cast", 1.25, 30, lambda t: _cast_pose(t, 1.25, "bow"))
    rm.add_clip("Dead", 1.05, 30, lambda t: _dead_pose(t, 1.05, "bow"))
    ground_clamp_clip(rm, "Attack", 0.01)
    ground_clamp_clip(rm, "Dead", 0.018)
    ground_clamp_clip(rm, "Move", 0.004)
    return rm


# ---------------------------------------------------------------------------
# Hero (Sunforged Paladin - radiant ivory steel, gold filigree, lion crown)
# ---------------------------------------------------------------------------

def build_hero_hd():
    rm = RiggedModel("hero")
    atlas = Atlas(seed=303)
    fill_patches(atlas, {
        "steel": (224, 212, 184), "gold": (248, 202, 82), "cloth_base": (176, 28, 34),
        "cloth_emblem": "holy_cross", "cape_base": (158, 22, 28), "skin_base": (236, 190, 154),
        "leather_base": (86, 52, 30), "dark_leather": (48, 32, 22), "hair_base": (228, 188, 94),
        "chainmail_col": (162, 154, 140), "bone_base": (242, 236, 214), "dark_metal": (104, 90, 72),
    })
    atlas.add("shield_face", make_shield_face(256, (176, 28, 34), "sun_lion"), metallic=0.35, roughness=0.4)
    atlas.add("gem", make_gold(256, (226, 36, 46), pattern=False), metallic=0.15, roughness=0.12)
    # Patch gem MR roughness to be gem-like glossy (row=4, col=1)
    atlas.mr[4 * 256:5 * 256, 1 * 256:2 * 256, 1] = 30
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    rm._reg = atlas.regions
    R = rm._reg

    spec = RigSpec(hip_y=1.02, shoulder_y=1.64, leg_x=0.165, arm_x=0.39)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["plate"], R["gold"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.222, 0.154), chest_r=(0.308, 0.198), pecs=0.032, collar_style="plate")
    b_chest, b_hips = rm.j("Chest"), rm.j("Hips")

    # Golden sun medallion above chest tabard
    with g.push(mat_translate(0, spec.shoulder_y - 0.11, 0.207) @ mat_rot_x(math.pi / 2)):
        g.add_revolve([(0.0, 0.02), (0.028, 0.018), (0.048, 0.006), (0.053, 0.0)], 24, W, b_chest, region=R["gold"])
    for k in range(12):
        a = k * math.pi / 6
        p0 = (math.cos(a) * 0.053, spec.shoulder_y - 0.11 + math.sin(a) * 0.053, 0.208)
        p1 = (math.cos(a) * 0.078, spec.shoulder_y - 0.11 + math.sin(a) * 0.078, 0.2)
        g.add_cyl_rel(p0, p1, 0.009, 0.004, 6, W, b_chest, R["gold"])

    def chest_tab(u, v):
        yy = spec.shoulder_y - 0.20 - v * (spec.shoulder_y - spec.hip_y - 0.12)
        w = 0.125 + 0.02 * v
        x = (u * 2 - 1) * w
        z = 0.208 - 0.012 * v
        return (x, yy, z)
    g.add_surface(chest_tab, None, 12, 14, W, lambda u, v, p: [(b_chest, 1 - v), (b_hips, v)], region=R["cloth"])

    for li in range(3):
        y_b = spec.hip_y - 0.08 - li * 0.068
        r_b = 0.242 + li * 0.015
        g.add_revolve([(r_b, -0.032), (r_b * 1.02, 0.0), (r_b * 0.98, 0.032)], 28, W, b_hips,
                      region=R["gold"], center=(0, y_b, 0), scale_xz=(1.0, 0.74))
    g.add_revolve([(0.22, -0.22), (0.215, -0.12), (0.218, -0.02)], 28, W, b_hips,
                  region=R["chainmail"], center=(0, spec.hip_y - 0.04, 0), scale_xz=(1.0, 0.74), cap_bottom=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.7, width=0.32, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.7, width=0.32, back=True)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["plate"], R["chainmail"], R["leather"], R["gold"], style="hero")
        add_armored_arm(g, rm, st, spec, R["plate"], R["chainmail"], R["gold"], R["cloth"], style="hero", s=1.06)

    # Golden winged-halo crest bands on pauldron rims (curved sculpted plates hugging the shoulder dome)
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_arm = rm.j(f"Arm_{st}")
        for rib_i in range(3):
            # Curved filigree arc across the outer dome of pauldron
            arc_pts = []
            for k in range(12):
                u = k / 11.0
                ang = u * math.pi * 0.95 - math.pi * 0.48  # sweep front to back over outer shoulder
                rad = 0.168 + rib_i * 0.018
                px = sx * (spec.arm_x - 0.01 + rad * math.cos(ang) * 0.9)
                py = spec.shoulder_y + 0.055 + rad * math.sin(ang) * 0.82 + 0.055 - rib_i * 0.028
                pz = 0.01 + math.sin(u * math.pi) * 0.02
                arc_pts.append((px, py, pz))
            rad_t = [0.011 - 0.004 * abs(k / 11.0 - 0.5) for k in range(12)]
            g.add_tube(arc_pts, rad_t, 10, W, b_arm, region=R["gold"])

    add_cape(g, rm, spec, R["cape"], length=1.42, top_w=0.48, bot_w=0.95)
    add_head_hero(rm, spec, R)

    add_sword(g, rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0.0), R["plate_bright"], R["gold"], R["dark_leather"],
              rm.j("Hand_R"), length=1.16, half_w=0.052)
    add_shield(g, rm, "Hand_L", R["shield_face"], R["gold"], R["gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.15)

    rm.add_clip("Idle", 2.6, 20, lambda t: _idle_pose(t, 2.6, "sword"))
    rm.add_clip("Move", 0.84, 30, lambda t: _move_pose(t, 0.84, "sword"))
    rm.add_clip("Attack", 1.0, 30, lambda t: _attack_pose(t, 1.0, "sword"))
    rm.add_clip("Cast", 1.35, 30, lambda t: _cast_pose(t, 1.35, "sword"))
    rm.add_clip("Dead", 1.1, 30, lambda t: _dead_pose(t, 1.1, "sword"))
    ground_clamp_clip(rm, "Attack", 0.01)
    ground_clamp_clip(rm, "Dead", 0.018)
    ground_clamp_clip(rm, "Move", 0.004)
    return rm


# ---------------------------------------------------------------------------
# Ghoul (Crypt Stalker - gaunt undead, exposed ribs, fanged jaw, razor claws)
# ---------------------------------------------------------------------------

def build_ghoul_hd():
    rm = RiggedModel("ghoul")
    atlas = Atlas(seed=404)
    fill_patches(atlas, {
        "steel": (110, 114, 120), "gold": (140, 122, 80),
        "cloth_base": (68, 40, 86), "cloth_emblem": None, "cape_base": (52, 34, 66),
        "skin_base": (132, 152, 138), "leather_base": (76, 54, 38), "dark_leather": (32, 28, 28),
        "hair_base": (46, 42, 38), "bone_base": (226, 218, 192), "chainmail_col": (96, 100, 104),
        "wood_base": (82, 62, 42),
    })
    atlas.add("eye_glow", make_gold(256, (255, 52, 30), pattern=False), metallic=0.0, roughness=0.2)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    rm._reg = atlas.regions
    R = rm._reg

    spec = RigSpec(hip_y=0.86, shoulder_y=1.34, leg_x=0.16, arm_x=0.36)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo

    add_torso(g, rm, spec, R["skin"], R["skin"], R["bone"], R["cloth"],
              R["skin"], R["leather"], waist_r=(0.17, 0.12), chest_r=(0.24, 0.15), pecs=0.0)
    b_spine, b_chest, b_hips = rm.j("Spine"), rm.j("Chest"), rm.j("Hips")

    # Ribcage bones + sternum + dorsal spine spikes
    for ri in range(6):
        yy = spec.hip_y + 0.2 + ri * 0.066
        span = 0.165 + 0.055 * math.sin(ri / 5 * math.pi)
        depth = 0.14 + 0.022 * math.sin(ri / 5 * math.pi)
        wt = blend2(b_spine, b_chest, ri / 5.0, 0.3)
        for sx in (-1, 1):
            pts = []
            for k in range(14):
                u = k / 13
                ang = u * math.pi * 0.78
                x = sx * math.sin(ang) * span
                z = math.cos(ang) * depth + 0.015
                y = yy - u * 0.032
                pts.append((x, y, z))
            rad = [0.012 * (1 - 0.3 * (k / 13)) for k in range(14)]
            g.add_tube(pts, rad, 8, W, wt, region=R["bone"])
    g.add_cyl_rel((0, spec.hip_y + 0.16, 0.135), (0, spec.shoulder_y - 0.06, 0.152), 0.018, 0.02, 8, W, b_chest, R["bone"])
    for vi in range(9):
        vy = spec.hip_y - 0.02 + vi * 0.06
        vz = -0.12 - 0.022 * math.sin(vi / 8 * math.pi)
        wt = blend2(b_spine, b_chest, vi / 8, 0.3)
        g.add_sphere((0, vy, vz), 0.025, W, wt, rings=6, segs=8, region=R["bone"])
        g.add_cyl_rel((0, vy, vz - 0.01), (0, vy + 0.035, vz - 0.08), 0.018, 0.003, 6, W, wt, R["bone"])

    # Ragged loincloth apron panels (thick curved quad-strips hanging from rope belt, 8 wide overlapping flaps)
    n_flaps = 8
    for i in range(n_flaps):
        ang_c = i * 2 * math.pi / n_flaps
        h_t = 0.25 + 0.09 * ((i * 5) % 3) / 2.0
        w_t = 0.088
        def flap_p(u, v, ang_c=ang_c, h_t=h_t, w_t=w_t):
            # u across width, v down length
            a = ang_c + (u - 0.5) * 2 * w_t * (1.0 - 0.35 * v)
            r_t = 0.215 + 0.03 * v + 0.008 * math.sin(u * 6.28 + i)
            yy = spec.hip_y - 0.02 - v * h_t
            # jagged hem point in middle
            if v > 0.92:
                yy -= 0.04 * (1.0 - abs(u - 0.5) * 2)
            return (math.sin(a) * r_t, yy, math.cos(a) * r_t * 0.76)
        wt = lambda u, v, p: blend2(b_hips, rm.j("Thigh_L") if math.sin(ang_c) < 0 else rm.j("Thigh_R"), min(0.4, v * 0.4), 0.3)
        g.add_surface(flap_p, None, 8, 10, W, wt, region=R["cloth"])
    g.add_torus((0, spec.hip_y - 0.03, 0), 0.205, 0.022, (0, 1, 0), W, b_hips, segs_R=26, region=R["bone"])

    # Legs (thin undead limbs + knee caps + foot talons)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["skin"], R["skin"], R["dark_leather"], R["bone"], style="ghoul", s=0.95)
        sx = -1.0 if st == "L" else 1.0
        b_sh = rm.j(f"Shin_{st}")
        b_foot = rm.j(f"Foot_{st}")
        g.add_sphere((sx * spec.leg_x, spec.knee_y + 0.01, 0.068), 0.05, W, b_sh, rings=8, segs=10,
                     scale=(1, 1, 0.7), region=R["bone"])
        lx = sx * spec.leg_x
        for ci in range(3):
            ox = (ci - 1) * 0.035
            c_pts = [(lx + ox, 0.065, 0.16), (lx + ox * 1.2, 0.035, 0.23), (lx + ox * 1.3, 0.005, 0.26)]
            g.add_tube(c_pts, [0.014, 0.01, 0.002], 8, W, b_foot, region=R["bone"])

    # Gaunt arms with tendon detail & long razor claws
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_arm, b_fore, b_hand, b_chest_b = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}"), rm.j("Chest")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * (spec.arm_x + 0.015), spec.wrist_y - 0.04, 0.02])
        up_pts = [sh + (el - sh) * (i / 14) for i in range(15)]
        up_w = lambda t, p: blend2(b_chest_b, b_arm, min(1.0, t / 0.18), 0.4) if t < 0.18 else blend2(b_arm, b_fore, smoothstep(0.78, 1.0, t) * 0.8, 0.3)
        add_muscle_limb(g, up_pts, [0.07 - 0.025 * (i / 14) for i in range(15)], [0.074 - 0.025 * (i / 14) for i in range(15)], 16, W, up_w, R["skin"])
        lo_pts = [el + (wr - el) * (i / 14) for i in range(15)]
        lo_w = lambda t, p: blend2(b_arm, b_fore, 0.5 + 0.5 * min(1, t / 0.2), 0.3) if t < 0.2 else blend2(b_fore, b_hand, smoothstep(0.85, 1.0, t) * 0.7, 0.25)
        add_muscle_limb(g, lo_pts, [0.054 - 0.02 * (i / 14) + 0.01 * math.sin(math.pi * i / 14) for i in range(15)],
                        [0.056 - 0.02 * (i / 14) for i in range(15)], 16, W, lo_w, R["skin"])
        g.add_sphere((el[0], el[1] - 0.01, el[2] - 0.055), 0.04, W, blend2(b_arm, b_fore, 0.5), rings=8, segs=10,
                     scale=(0.8, 1.1, 1.2), region=R["bone"])
        g.add_torus((sh[0], sh[1] - 0.1, sh[2]), 0.066, 0.015, (0, 1, 0), W, b_arm, segs_R=20, region=R["cloth"])
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], b_hand, sx, glove=False,
                 claws=True, claw_reg=R["bone"], s=1.12)

    # Ghoul head: elongated skull, brow overhang, glowing red eyes, fanged maw
    hy = spec.head_y
    b_head, b_neck = rm.j("Head"), rm.j("Neck")
    g.add_tube([(0, spec.neck_y - 0.05, -0.01), (0, hy - 0.09, 0.01)], [0.06, 0.052], 14, W,
               blend2(b_neck, b_head, 0.5), region=R["skin"])
    g.add_sphere((0, hy + 0.035, -0.01), 0.128, W, b_head, rings=18, segs=26, scale=(0.96, 1.08, 1.2), region=R["skin"])
    g.add_tube([(-0.1, hy + 0.045, 0.09), (-0.04, hy + 0.055, 0.13), (0, hy + 0.05, 0.136),
                (0.04, hy + 0.055, 0.13), (0.1, hy + 0.045, 0.09)], [0.026, 0.028, 0.026, 0.028, 0.026], 12, W, b_head, region=R["skin"])
    for sx in (-1, 1):
        ex, ey, ez = sx * 0.052, hy + 0.022, 0.122
        g.add_sphere((ex, ey, ez - 0.014), 0.034, W, b_head,
                     rings=10, segs=12, scale=(1.15, 0.9, 0.6), region=R["dark_leather"])
        g.add_sphere((ex, ey, ez + 0.002), 0.019, W, b_head, rings=8, segs=12, region=R["eye_glow"])
    g.add_rounded_box((0, hy - 0.018, 0.142), (0.024, 0.038, 0.03), 0.008, W, b_head, region=R["dark_leather"])
    jaw_pts = [(-0.085, hy - 0.06, 0.09), (-0.06, hy - 0.09, 0.13), (0, hy - 0.105, 0.15),
               (0.06, hy - 0.09, 0.13), (0.085, hy - 0.06, 0.09)]
    g.add_tube(jaw_pts, [0.028, 0.03, 0.032, 0.03, 0.028], 14, W, b_head, region=R["skin"])
    g.add_sphere((0, hy - 0.062, 0.118), 0.066, W, b_head, rings=8, segs=14, scale=(1.05, 0.62, 0.55), region=R["dark_leather"])
    for fi in range(8):
        u = (fi - 3.5) / 3.5
        fx = u * 0.072
        fz = 0.14 - 0.024 * (u * u)
        long_fang = 0.045 if abs(u) > 0.65 else 0.028
        g.add_cyl_rel((fx, hy - 0.035, fz), (fx * 1.05, hy - 0.035 - long_fang, fz + 0.004), 0.009, 0.001, 6, W, b_head, R["bone"])
        if fi % 2 == 0:
            g.add_cyl_rel((fx * 0.95, hy - 0.09, fz - 0.005), (fx * 1.0, hy - 0.09 + long_fang * 0.75, fz), 0.008, 0.001, 6, W, b_head, R["bone"])
    rng_h = np.random.default_rng(88)
    for k in range(10):
        ax = rng_h.uniform(-0.08, 0.08)
        g.add_tube([(ax, hy + 0.13, -0.05), (ax * 1.2, hy + 0.08, -0.14), (ax * 1.3, hy - 0.02, -0.17)],
                   [0.012, 0.01, 0.003], 6, W, b_head, region=R["hair"])

    rm.add_clip("Idle", 2.0, 20, lambda t: _idle_pose(t, 2.0, "ghoul"))
    rm.add_clip("Move", 0.55, 30, lambda t: _move_pose(t, 0.55, "ghoul"))
    rm.add_clip("Attack", 0.75, 30, lambda t: _attack_pose(t, 0.75, "ghoul"))
    rm.add_clip("Cast", 1.0, 30, lambda t: _cast_pose(t, 1.0, "ghoul"))
    rm.add_clip("Dead", 0.95, 30, lambda t: _dead_pose(t, 0.95, "ghoul"))
    ground_clamp_clip(rm, "Attack", 0.01)
    ground_clamp_clip(rm, "Dead", 0.02)
    ground_clamp_clip(rm, "Idle", 0.008)
    ground_clamp_clip(rm, "Move", 0.004)
    return rm


# ---------------------------------------------------------------------------
# Ogre (Ironhide Ogre - hulking green bruiser, fur mantle, horned helm, spiked club)
# ---------------------------------------------------------------------------

def build_ogre_hd():
    rm = RiggedModel("ogre")
    atlas = Atlas(seed=505)
    fill_patches(atlas, {
        "steel": (118, 112, 108), "gold": (204, 152, 64),
        "cloth_base": (168, 38, 32), "cloth_emblem": None, "cape_base": (96, 32, 26),
        "skin_base": (126, 164, 88), "leather_base": (92, 60, 34), "dark_leather": (48, 34, 22),
        "hair_base": (46, 36, 28), "bone_base": (236, 228, 200), "chainmail_col": (98, 94, 90),
        "wood_base": (104, 68, 36), "fur_base": (76, 52, 32),
        "dark_metal": (76, 70, 66), "eye_col": (210, 60, 20), "scar": True,
    })
    atlas.add("shield_face", make_shield_face(256, (110, 72, 40), "tribal"), metallic=0.05, roughness=0.7)
    atlas.mr[4 * 256:5 * 256, 0 * 256:1 * 256, 2] = 10
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    rm._reg = atlas.regions
    R = rm._reg

    spec = RigSpec(hip_y=1.06, shoulder_y=1.88, leg_x=0.29, arm_x=0.62)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo

    add_torso(g, rm, spec, R["skin"], R["skin"], R["gold"], R["cloth"],
              R["fur"], R["leather"], waist_r=(0.42, 0.32), chest_r=(0.58, 0.42), belly_drop=0.055)
    b_chest, b_hips, b_spine = rm.j("Chest"), rm.j("Hips"), rm.j("Spine")

    # Thick tribal leather cross-body strap with iron rings & skull trophy
    for sx in (-1, 1):
        pts_s = [(sx * 0.22, spec.shoulder_y + 0.02, 0.0),
                 (sx * 0.28, spec.shoulder_y - 0.2, 0.36),
                 (sx * -0.12, spec.hip_y + 0.28, 0.39),
                 (sx * -0.34, spec.hip_y + 0.04, 0.3)]
        g.add_tube(pts_s, 0.055, 10, W, b_chest, region=R["leather"], oval=(1.0, 0.35))
    g.add_torus((0.05, spec.hip_y + 0.48, 0.37), 0.085, 0.022, (0, 0, 1), W, b_chest, segs_R=24, region=R["dark_metal"])
    # Small skull trophy hanging from belt
    with g.push(mat_translate(-0.22, spec.hip_y - 0.16, 0.35)):
        g.add_sphere((0, 0.05, 0), 0.11, W, b_hips, rings=12, segs=16, scale=(1, 1.05, 1.1), region=R["bone"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.04, 0.06, 0.095), 0.026, W, b_hips, rings=6, segs=8, region=R["dark_leather"])
            g.add_cyl_rel((sx * 0.04, -0.03, 0.09), (sx * 0.04, -0.065, 0.095), 0.012, 0.004, 6, W, b_hips, R["bone"])

    # Heavy iron-studded war belt + red loincloth
    g.add_revolve([(0.44, -0.07), (0.46, -0.055), (0.46, 0.055), (0.44, 0.07)], 32, W, b_hips,
                  region=R["dark_leather"], center=(0, spec.hip_y - 0.02, 0), scale_xz=(1.0, 0.76))
    for i in range(16):
        a = i * 2 * math.pi / 16
        g.add_sphere((math.sin(a) * 0.465, spec.hip_y - 0.02, math.cos(a) * 0.355), 0.024, W, b_hips,
                     rings=6, segs=8, region=R["gold"])
    # Giant belt buckle with two bull horns
    with g.push(mat_translate(0, spec.hip_y - 0.02, 0.365)):
        g.add_rounded_box((0, 0, 0), (0.24, 0.19, 0.05), 0.015, W, b_hips, region=R["gold"])
        for sx in (-1, 1):
            h_pts = [(sx * 0.09, 0.03, 0.03), (sx * 0.14, 0.1, 0.05), (sx * 0.15, 0.18, 0.04)]
            g.add_tube(h_pts, [0.03, 0.02, 0.004], 10, W, b_hips, region=R["bone"])
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.58, width=0.48, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.52, width=0.44, back=True)

    # Shaggy fur shoulder mantle draped over back/shoulders
    g.add_revolve([(0.5, -0.24), (0.56, -0.12), (0.54, 0.02), (0.3, 0.14)], 28, W,
                  lambda u, v, p: b_chest, region=R["fur"], center=(0, spec.shoulder_y - 0.02, -0.08),
                  scale_xz=(1.05, 0.92), start_angle=math.pi * 0.55, arc=math.pi * 0.9)
    # (start_angle 0.55pi..1.45pi is back half? sin(0.55pi)=0.988 -> +Z is front! Back is sin<0 -> angle from pi*1.05 to pi*1.95)
    # Add back fur cape too so back is covered in fur:
    g.add_revolve([(0.5, -0.32), (0.58, -0.18), (0.56, -0.02), (0.34, 0.14)], 28, W,
                  lambda u, v, p: b_chest, region=R["fur"], center=(0, spec.shoulder_y - 0.04, -0.08),
                  scale_xz=(1.06, 0.95), start_angle=math.pi * 1.02, arc=math.pi * 0.96)

    # Thick legs with leather/iron greaves and fur loin wraps
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        add_leg(g, rm, st, spec, R["dark_leather"], R["skin"], R["dark_leather"], R["gold"], style="ogre", s=1.45)
        # Iron shin plates with spikes on outer shin
        b_sh = rm.j(f"Shin_{st}")
        for sp_i in range(3):
            yy = spec.knee_y - 0.1 - sp_i * 0.11
            g.add_cyl_rel((sx * spec.leg_x + sx * 0.14, yy, 0.04), (sx * spec.leg_x + sx * 0.25, yy + 0.03, 0.04),
                          0.028, 0.004, 6, W, b_sh, R["dark_metal"])

    # Massive arms (skin) + leather bracers with iron rivets + iron pauldron on left shoulder only
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_arm, b_fore, b_hand = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * (spec.arm_x + 0.06), spec.elbow_y - 0.04, 0.02])
        wr = np.array([sx * (spec.arm_x + 0.1), spec.wrist_y - 0.08, 0.05])
        up_pts = [sh + (el - sh) * (i / 16) for i in range(17)]
        up_w = lambda t, p: blend2(b_chest, b_arm, min(1, t / 0.2), 0.4) if t < 0.2 else b_arm
        add_muscle_limb(g, up_pts, [0.2 - 0.05 * (i / 16) + 0.025 * math.sin(math.pi * i / 16) for i in range(17)],
                        [0.21 - 0.05 * (i / 16) for i in range(17)], 22, W, up_w, R["skin"])
        lo_pts = [el + (wr - el) * (i / 16) for i in range(17)]
        lo_w = lambda t, p: blend2(b_arm, b_fore, 0.4 + 0.6 * min(1, t / 0.2), 0.3) if t < 0.2 else blend2(b_fore, b_hand, smoothstep(0.85, 1.0, t) * 0.6, 0.25)
        # Leather bracer along lower 65% of forearm, bare skin on upper
        for seg_part, t0, t1, reg_m in (("skin", 0.0, 0.35, R["skin"]), ("bracer", 0.32, 1.0, R["leather"])):
            sub_pts = [el + (wr - el) * (t0 + (t1 - t0) * (i / 10)) for i in range(11)]
            sub_r = [(0.165 - 0.045 * (t0 + (t1 - t0) * (i / 10))) * (1.06 if seg_part == "bracer" else 1.0) for i in range(11)]
            add_muscle_limb(g, sub_pts, sub_r, [r * 1.05 for r in sub_r], 20, W, lo_w, reg_m)
        # Iron rivets on bracer rings
        for t_r in (0.42, 0.88):
            c = el + (wr - el) * t_r
            rr = (0.165 - 0.045 * t_r) * 1.1
            for k in range(8):
                a = k * math.pi / 4
                g.add_sphere((c[0] + math.cos(a) * rr, c[1], c[2] + math.sin(a) * rr), 0.02, W, lo_w(t_r, c),
                             rings=5, segs=8, region=R["dark_metal"])
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], b_hand, sx, glove=False, s=2.5)
        if st == "L":
            # Iron pauldron with horns on left shoulder
            with g.push(mat_translate(sh[0] - 0.03, sh[1] + 0.08, sh[2])):
                g.add_sphere((0, 0.0, 0), 0.32, W, b_arm, rings=14, segs=22, scale=(1.05, 0.85, 1.1), region=R["dark_metal"])
                g.add_torus((0, -0.1, 0), 0.32, 0.022, (0, 1, 0), W, b_arm, segs_R=26, region=R["gold"])
                for hk in range(3):
                    ang = -0.5 + hk * 0.5
                    hp = [(math.cos(ang) * 0.24, 0.18, math.sin(ang) * 0.24),
                          (math.cos(ang) * 0.36, 0.32, math.sin(ang) * 0.36),
                          (math.cos(ang) * 0.42, 0.5, math.sin(ang) * 0.42)]
                    g.add_tube(hp, [0.055, 0.035, 0.006], 12, W, b_arm, region=R["bone"])

    # Ogre head (larger skull, heavy jaw, big tusks)
    hy = spec.head_y
    add_torso_head_ogre(g, rm, spec, hy, R)

    # Spiked war club / bone-crusher maul in right hand: long wooden handle + massive stone/iron head with spikes
    jm_r = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b_r = rm.j("Hand_R")
    with g.push(jm_r):
        # Handle along +Z (forward/up in swing), grip at z in [-0.25, 0.15], head at z ~ 1.1
        g.add_tube([(0, 0, -0.42), (0, 0, 1.15)], [0.065, 0.095], 16, W, b_r, region=R["wood"])
        # Leather grip wrap with cross lacing
        for z_w in np.linspace(-0.32, 0.12, 9):
            g.add_torus((0, 0, z_w), 0.068, 0.012, (0, 0, 1), W, b_r, segs_R=16, region=R["leather"])
        # Pommel ring & iron ferrule
        g.add_torus((0, 0, -0.42), 0.08, 0.022, (0, 0, 1), W, b_r, segs_R=16, region=R["dark_metal"])
        g.add_torus((0, 0, 0.95), 0.095, 0.02, (0, 0, 1), W, b_r, segs_R=16, region=R["dark_metal"])
        # Massive iron-bound stone club head from z=0.98 to z=1.55 (rotated profile along Z)
        with g.push(mat_rot_x(math.pi / 2)):
            # local +Y -> world -Z? Check: Rx(pi/2)*(0,1,0) = (0, cos(pi/2)=0, sin(pi/2)=1) -> +Z!
            prof_head = [(0.12, 0.96), (0.24, 1.02), (0.27, 1.22), (0.26, 1.46), (0.2, 1.56), (0.0, 1.6)]
            g.add_revolve(prof_head, 20, W, b_r, region=R["dark_metal"])
            # Iron bands around club head
            for yb in (1.06, 1.48):
                g.add_torus((0, yb, 0), 0.25 if yb < 1.3 else 0.24, 0.025, (0, 1, 0), W, b_r, segs_R=24, region=R["gold"])
            # Ring of wicked iron spikes around club head pointing outward radially
            for ring_i, (yy, rr) in enumerate(((1.2, 0.27), (1.34, 0.27))):
                for k in range(8):
                    a = (k + ring_i * 0.5) * 2 * math.pi / 8
                    sx0, sz0 = math.cos(a) * rr, math.sin(a) * rr
                    ex, ez = math.cos(a) * (rr + 0.24), math.sin(a) * (rr + 0.24)
                    # radial spike slightly tilted outward along +Y
                    p0 = (sx0, yy, sz0)
                    p1 = (sx0 + math.cos(a) * 0.12, yy + 0.04, sz0 + math.sin(a) * 0.12)
                    p2 = (ex, yy + 0.06, ez)
                    g.add_tube([p0, p1, p2], [0.05, 0.03, 0.005], 8, W, b_r, region=R["bone"])

    rm.add_clip("Idle", 2.8, 20, lambda t: _idle_pose(t, 2.8, "ogre"))
    rm.add_clip("Move", 1.0, 30, lambda t: _move_pose(t, 1.0, "ogre"))
    rm.add_clip("Attack", 1.25, 30, lambda t: _attack_pose(t, 1.25, "ogre"))
    rm.add_clip("Cast", 1.4, 30, lambda t: _cast_pose(t, 1.4, "ogre"))
    rm.add_clip("Dead", 1.2, 30, lambda t: _dead_pose(t, 1.2, "ogre"))
    ground_clamp_clip(rm, "Attack", 0.015)
    ground_clamp_clip(rm, "Dead", 0.025)
    ground_clamp_clip(rm, "Move", 0.008)
    return rm


def add_torso_head_ogre(g, rm, spec, hy, R):
    b_head, b_neck = rm.j("Head"), rm.j("Neck")
    # Thick muscular neck blending into trapezius
    g.add_tube([(0, spec.neck_y - 0.06, -0.02), (0, hy - 0.12, 0.03)], [0.17, 0.16], 18, W,
               blend2(b_neck, b_head, 0.5), region=R["skin"])
    # Broad ogre skull (flat top, wide cheekbones)
    g.add_sphere((0, hy + 0.04, 0.02), 0.26, W, b_head, rings=18, segs=28, scale=(1.05, 0.92, 1.05), region=R["face"])
    # Brow ridge shelf + deep scowl
    g.add_tube([(-0.2, hy + 0.08, 0.17), (-0.09, hy + 0.095, 0.255), (0, hy + 0.08, 0.265),
                (0.09, hy + 0.095, 0.255), (0.2, hy + 0.08, 0.17)],
               [0.048, 0.052, 0.045, 0.052, 0.048], 12, W, b_head, region=R["skin"])
    # Glowing/amber small deep-set eyes
    atlas_eye = R.get("gem")
    for sx in (-1, 1):
        g.add_sphere((sx * 0.095, hy + 0.042, 0.255), 0.032, np.array([1.0, 0.55, 0.15, 1.0], np.float32),
                     b_head, rings=8, segs=12, region=R["gold"])
        g.add_sphere((sx * 0.095, hy + 0.042, 0.28), 0.014, W, b_head, rings=6, segs=8, region=R["dark_leather"])
    # Broad flattened nose with nostrils
    g.add_sphere((0, hy + 0.0, 0.278), 0.075, W, b_head, rings=10, segs=14, scale=(1.15, 0.85, 0.9), region=R["skin"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.04, hy - 0.025, 0.305), 0.022, W, b_head, rings=6, segs=8, region=R["dark_leather"])
    # Massive underbite jaw with 2 huge upward tusks + 2 smaller tusks
    jaw = [(-0.18, hy - 0.08, 0.15), (-0.12, hy - 0.12, 0.26), (0, hy - 0.135, 0.3),
           (0.12, hy - 0.12, 0.26), (0.18, hy - 0.08, 0.15)]
    g.add_tube(jaw, [0.07, 0.08, 0.085, 0.08, 0.07], 16, W, b_head, region=R["skin"])
    for sx in (-1, 1):
        for off, scale_t in ((0.13, 1.0), (0.06, 0.6)):
            t_pts = [(sx * off, hy - 0.11, 0.3 - (1 - scale_t) * 0.04),
                     (sx * (off * 1.05), hy - 0.05, 0.34 - (1 - scale_t) * 0.04),
                     (sx * (off * 0.96), hy + 0.04 * scale_t + 0.02, 0.33 - (1 - scale_t) * 0.04),
                     (sx * (off * 0.85), hy + 0.09 * scale_t + 0.02, 0.30)]
            g.add_tube(t_pts, [0.038 * scale_t, 0.03 * scale_t, 0.02 * scale_t, 0.003], 12, W, b_head, region=R["bone"])
    # Dark topknot hair & beard braid
    g.add_sphere((0, hy + 0.21, -0.04), 0.15, W, b_head, rings=10, segs=14, scale=(1.2, 0.6, 1.2), region=R["hair"])
    knot_pts = [(0, hy + 0.25, -0.06), (0, hy + 0.32, -0.16), (0, hy + 0.24, -0.3), (0, hy + 0.12, -0.34)]
    g.add_tube(knot_pts, [0.06, 0.07, 0.05, 0.015], 12, W, b_head, region=R["hair"])
    g.add_torus((0, hy + 0.26, -0.07), 0.06, 0.015, (0, 0.6, 1), W, b_head, region=R["gold"])
    # Braided chin beard
    b_pts = [(0, hy - 0.17, 0.29), (0, hy - 0.24, 0.3), (0, hy - 0.31, 0.28)]
    g.add_tube(b_pts, [0.055, 0.045, 0.018], 12, W, b_head, region=R["hair"])
    g.add_torus((0, hy - 0.25, 0.3), 0.045, 0.012, (0, 1, 0), W, b_head, region=R["gold"])


# ---------------------------------------------------------------------------
# Towers (Architectural stone masonry, flying buttresses, ballista / frost crystal)
# ---------------------------------------------------------------------------

def build_tower_hd(frost=False):
    name = "frost_tower" if frost else "tower"
    rm = RiggedModel(name)
    atlas = Atlas(seed=606 if frost else 607)
    stone_tint = (132, 156, 178) if frost else (152, 148, 142)
    gold_tint = (90, 205, 245) if frost else (224, 176, 66)
    atlas.add("stone", make_stone(256, stone_tint, rows=5, cols=2), metallic=0.0, roughness=0.86)
    atlas.add("stone_dark", make_stone(256, tuple(int(c * 0.78) for c in stone_tint), rows=3, cols=2), metallic=0.0, roughness=0.88)
    atlas.add("wood", make_wood(256, (112, 74, 40), planks=4), metallic=0.0, roughness=0.72)
    atlas.add("wood_dark", make_wood(256, (68, 44, 26), planks=3), metallic=0.0, roughness=0.78)
    atlas.add("gold", make_gold(256, gold_tint), metallic=0.9 if not frost else 0.55, roughness=0.28)
    atlas.add("iron", make_steel(256, (108, 116, 126), grime=0.18), metallic=0.88, roughness=0.34)
    atlas.add("roof", make_steel(256, (28, 96, 172) if not frost else (34, 128, 176), grime=0.05, rivets=False), metallic=0.18, roughness=0.55)
    atlas.add("banner", make_cloth(256, base=(30, 94, 196) if not frost else (30, 142, 198), emblem="holy_cross" if not frost else "tabard"), metallic=0.0, roughness=0.84)
    atlas.add("crystal", make_gold(256, (165, 238, 255) if frost else (255, 232, 150), pattern=False), metallic=0.25, roughness=0.14)
    atlas.mr[2 * 256:3 * 256, 0 * 256:1 * 256, 1] = 28  # crystal glossy
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    root = rm.add_joint("Root", (0, 0, 0))
    turret = rm.add_joint("Turret", (0, 3.0, 0), root)
    g = rm.geo

    # Octagonal tiered stone foundation with steps & corner buttress pillars
    g.add_revolve([(1.72, 0.0), (1.72, 0.16), (1.58, 0.24), (1.58, 0.34), (1.42, 0.44)],
                  8, W, root, region=R["stone_dark"], rot_y=math.pi / 8) if False else None
    g.add_revolve([(1.72, 0.0), (1.72, 0.18), (1.56, 0.26), (1.56, 0.36), (1.4, 0.46)],
                  8, W, root, region=R["stone_dark"], center=(0, 0, 0))
    # Stone courses along tapered tower body (3m tall shaft from r=1.18 to r=0.96)
    y_base = 0.46
    n_courses = 12
    for ci in range(n_courses):
        y0 = y_base + ci * 0.21
        y1 = y0 + 0.198
        t0 = (y0 - y_base) / 2.52
        r0 = 1.19 - 0.2 * t0
        r1 = 1.19 - 0.2 * (t0 + 0.08)
        # Staggered octagonal stone ring
        g.add_revolve([(r0, y0), (r0 + 0.015, (y0 + y1) * 0.5), (r1, y1)], 8, W, root,
                      region=R["stone"] if ci % 3 else R["stone_dark"], center=(0, 0, 0))
    # 8 corner pilasters & arrow slits + iron window grates
    for k in range(8):
        ang = k * math.pi / 4 + math.pi / 8
        # Pilaster strip running up corners
        ca, sa = math.cos(ang), math.sin(ang)
        with g.push(mat_translate(ca * 1.08, y_base, sa * 1.08) @ mat_rot_y(-ang + math.pi / 2)):
            secs = []
            for i in range(9):
                v = i / 8
                y = v * 2.5
                ww = 0.085 * (1 - 0.12 * v)
                secs.append([(-ww, y, -0.09), (ww, y, -0.09), (ww, y, 0.09), (-ww, y, 0.09)])
            g.add_loft(secs, W, root, region=R["stone"])
        # Arrow slits on cardinal faces (0, pi/2, pi, 3pi/2) at 2 heights
        if k % 2 == 1:
            ang_c = k * math.pi / 4
            for sy_w in (1.15, 2.05):
                rr = 1.16 - 0.2 * ((sy_w - y_base) / 2.52)
                with g.push(mat_translate(math.cos(ang_c) * rr, sy_w, math.sin(ang_c) * rr) @ mat_rot_y(-ang_c + math.pi / 2)):
                    g.add_rounded_box((0, 0, 0.0), (0.13, 0.42, 0.08), 0.02, W, root, region=R["dark_metal"] if "dark_metal" in R else R["iron"])
                    # Stone hood lintel
                    g.add_rounded_box((0, 0.23, 0.02), (0.24, 0.06, 0.12), 0.015, W, root, region=R["stone_dark"])

    # Grand arched wooden gate with iron hinges, studs & stone archway on front (+Z)
    with g.push(mat_translate(0, y_base, 1.15)):
        # Stone arch frame
        arch_pts = [(-0.36, 0, 0.02), (-0.36, 0.72, 0.04)]
        for i in range(9):
            a = math.pi - i * math.pi / 8
            arch_pts.append((math.cos(a) * 0.36, 0.72 + math.sin(a) * 0.36, 0.04))
        arch_pts += [(0.36, 0, 0.02)]
        g.add_tube(arch_pts, [0.075] * len(arch_pts), 10, W, root, region=R["stone_dark"])
        # Recessed dark doorway + wooden double door
        g.add_rounded_box((0, 0.36, -0.02), (0.64, 0.76, 0.06), 0.015, W, root, region=R["wood_dark"])
        for k in range(5):
            px = (k - 2) * 0.125
            g.add_rounded_box((px, 0.35, 0.025), (0.115, 0.7, 0.03), 0.008, W, root, region=R["wood"])
        # Iron cross-bars & ring handle
        for yy in (0.14, 0.58):
            g.add_rounded_box((0, yy, 0.048), (0.62, 0.04, 0.02), 0.005, W, root, region=R["iron"])
        g.add_torus((0.12, 0.36, 0.06), 0.05, 0.012, (0, 0, 1), W, root, segs_R=18, region=R["iron"])
    # Heraldic banner hung above gate (hangs on Root, upper frame on Turret? hang on Turret front battlement)
    b_t = turret

    # Machicolation corbelled balcony & crenellated parapet (Turret rotates to aim)
    g.add_revolve([(0.98, 2.92), (1.22, 3.04), (1.38, 3.18), (1.42, 3.32), (1.4, 3.5)],
                  8, W, b_t, region=R["stone_dark"])
    # Corbel brackets under balcony (8 brackets)
    for k in range(8):
        ang = k * math.pi / 4
        with g.push(mat_translate(math.cos(ang) * 1.15, 3.0, math.sin(ang) * 1.15) @ mat_rot_y(-ang)):
            g.add_rounded_box((0, 0, 0), (0.24, 0.24, 0.22), 0.03, W, b_t, region=R["stone"])
    # Walkway floor & inner parapet wall ring
    g.add_revolve([(0.0, 3.48), (1.42, 3.48), (1.42, 3.72), (1.22, 3.72), (1.2, 3.5)], 16, W, b_t, region=R["stone"], cap_top=False)
    # Merlons (16 battlements around octagonal rim) with pointed caps
    for k in range(16):
        ang = k * math.pi / 8
        r_m = 1.3
        with g.push(mat_translate(math.cos(ang) * r_m, 3.72, math.sin(ang) * r_m) @ mat_rot_y(-ang + math.pi / 2)):
            # Rounded tapered merlon block + capstone
            g.add_rounded_box((0, 0.16, 0), (0.32, 0.32, 0.22), 0.025, W, b_t, region=R["stone"])
            g.add_rounded_box((0, 0.35, 0), (0.36, 0.06, 0.25), 0.02, W, b_t, region=R["stone_dark"])
            # Gold/iron finial rivet on cap
            g.add_sphere((0, 0.39, 0), 0.022, W, b_t, rings=6, segs=8, region=R["gold"])

    # Front banner hanging down from balcony over tower body (weighted Turret->Root so it sways subtly)
    def banner_p(u, v):
        y = 3.3 - v * 1.25
        w = 0.56 * (1.0 if v < 0.88 else 1.0 - (v - 0.88) / 0.14 * 0.9)
        x = (u * 2 - 1) * w * 0.5
        z = 1.42 + 0.02 * math.sin(u * math.pi * 3) - 0.04 * v
        return (x, y, z)
    b_root_front = root
    g.add_surface(banner_p, None, 12, 16, W,
                  lambda u, v, p: [(b_t, max(0.0, 1 - v * 2)), (b_root_front, min(1.0, v * 2))] if (b_t + b_root_front) > 0 else b_t,
                  region=R["banner"])
    # Banner crossbar in gold
    g.add_cyl_rel((-0.34, 3.32, 1.43), (0.34, 3.32, 1.43), 0.025, 0.025, 10, W, b_t, R["gold"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.36, 3.32, 1.43), 0.04, W, b_t, rings=8, segs=10, region=R["gold"])

    if frost:
        # Arcane frost crystal cluster rotating slowly on turret platform + gold/arcane ring pedestals
        g.add_revolve([(0.62, 3.5), (0.54, 3.68), (0.44, 3.84), (0.4, 4.0)], 12, W, b_t, region=R["stone_dark"])
        g.add_torus((0, 3.84, 0), 0.44, 0.035, (0, 1, 0), W, b_t, segs_R=32, region=R["gold"])
        # Central giant hexagonal prismatic ice spire (pointed top & bottom)
        def crystal_prism(center, r, h_total, axis_y=True, sides=6, wt=b_t):
            cx, cy, cz = center
            sec = []
            # bottom tip -> shoulder -> shoulder -> top tip along local Y
            prof = [(0.0, -h_total * 0.5), (r * 0.55, -h_total * 0.24), (r, h_total * 0.08),
                    (r * 0.92, h_total * 0.22), (0.0, h_total * 0.5)]
            return g.add_revolve(prof, sides, W, wt, region=R["crystal"], center=(cx, cy, cz), cap_bottom=False, cap_top=False)

        crystal_prism((0, 5.05, 0), 0.36, 2.3, sides=6)
        # 6 satellite crystals orbiting on the ring pedestal, tilted outward
        for k in range(6):
            ang = k * math.pi / 3
            cx, cz = math.cos(ang) * 0.62, math.sin(ang) * 0.62
            with g.push(mat_translate(cx, 4.32, cz) @ mat_rot_z(-math.cos(ang) * 0.28) @ mat_rot_x(math.sin(ang) * 0.28)):
                crystal_prism((0, 0, 0), 0.14, 0.95, sides=6)
        # Arcane energy ring halo tilted around main crystal
        with g.push(mat_translate(0, 5.1, 0) @ mat_rot_x(0.35) @ mat_rot_z(0.2)):
            g.add_torus((0, 0, 0), 0.92, 0.025, (0, 1, 0), W, b_t, segs_R=40, region=R["gold"])

        def f_pose(t, dur, mode):
            w = 2 * math.pi * t / dur
            if mode == "idle":
                return {"Turret": (0, t * 0.0 + math.sin(w) * 0.06, 0)}
            if mode == "attack":
                p = t / dur
                pulse = math.exp(-4 * p)
                return {"Turret": (-0.18 * pulse * math.sin(p * 20), math.sin(w) * 0.2, 0.08 * pulse * math.sin(p * 24))}
            if mode == "cast":
                return {"Turret": (0, t * 2.5 * math.sin(w * 0.5) ** 2, 0)}
            if mode == "dead":
                e = min(1.0, t / (dur * 0.75)) ** 2
                return {"Turret": (0.14 * e, 0.4 * e, 0.1 * e), "__root_offset__": (0, -2.2 * e, 0)}
            return {}

        rm.add_clip("Idle", 3.0, 15, lambda t: f_pose(t, 3.0, "idle"))
        rm.add_clip("Move", 1.0, 15, lambda t: {})
        rm.add_clip("Attack", 0.85, 30, lambda t: f_pose(t, 0.85, "attack"))
        rm.add_clip("Cast", 1.6, 24, lambda t: f_pose(t, 1.6, "cast"))
        rm.add_clip("Dead", 1.2, 20, lambda t: f_pose(t, 1.2, "dead"))
        return rm

    # Heavy steel ballista on turret platform (Turret rotates horizontally toward target, Root static)
    b_bow = b_t
    # Rotating octagonal carriage base
    g.add_revolve([(0.68, 3.5), (0.62, 3.68), (0.5, 3.78)], 8, W, b_bow, region=R["wood_dark"])
    # Wooden support trestle A-frames (left & right of stock along +-X)
    for sx in (-1, 1):
        for lean in (-1, 1):
            p0 = (sx * 0.42, 3.74, lean * 0.34)
            p1 = (sx * 0.22, 4.18, 0.0)
            g.add_cyl_rel(p0, p1, 0.055, 0.05, 8, W, b_bow, R["wood"])
    # Main stock beam along +Z (aim direction): length from z=-0.85 to z=1.1 at y=4.22
    with g.push(mat_translate(0, 4.22, 0)):
        # Chamfered stock loft
        secs = []
        for i in range(10):
            u = i / 9
            z = -0.85 + u * 1.95
            w = 0.11 * (1 - 0.35 * u)
            h = 0.08
            secs.append([(-w, -h, z), (w, -h, z), (w, h, z), (-w, h, z)])
        g.add_loft(secs, W, b_bow, region=R["wood"])
        # Metal runner rails & groove strip + bolt channel inlay
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.085, 0.085, 0.05), (0.024, 0.03, 1.8), 0.005, W, b_bow, region=R["iron"])
        # Powerful curved composite bow prod across front (+Z = 0.72) spanning X in [-1.45, 1.45]
        for sx in (-1, 1):
            limb = [(sx * 0.08, 0.0, 0.72), (sx * 0.45, 0.0, 0.76), (sx * 0.88, 0.0, 0.70),
                    (sx * 1.2, 0.0, 0.54), (sx * 1.38, 0.0, 0.36)]
            radii = [0.075, 0.068, 0.055, 0.042, 0.028]
            g.add_tube(limb, radii, 14, W, b_bow, region=R["wood_dark"], oval=(0.6, 1.5))
            # Gold limb bands & horn tip
            for bp_t in (0.45, 1.2):
                pass
        # Bowstring stretched to nut at z=0.1
        s_l = (-1.38, 0.0, 0.36)
        s_r = (1.38, 0.0, 0.36)
        s_mid = (0.0, 0.02, 0.08)
        g.add_tube([s_l, s_mid], [0.009, 0.012], 8, W, b_bow, region=R["iron"])
        g.add_tube([s_mid, s_r], [0.012, 0.009], 8, W, b_bow, region=R["iron"])
        # Loaded heavy crossbow bolt along Z in groove
        g.add_tube([(0, 0.12, -0.65), (0, 0.12, 0.95)], [0.028, 0.024], 10, W, b_bow, region=R["wood"])
        # Broadhead tip (4-sided diamond pyramid pointing along +Z at end of bolt z=0.95)
        with g.push(mat_translate(0, 0.12, 0.94) @ mat_rot_x(math.pi / 2)):
            g.add_revolve([(0.07, 0.0), (0.045, 0.09), (0.0, 0.24)], 4, W, b_bow, region=R["iron"])
        # Iron string-release trigger box & windlass crank at rear
        g.add_rounded_box((0, 0.04, -0.1), (0.2, 0.1, 0.12), 0.012, W, b_bow, region=R["iron"])
        g.add_cyl_rel((-0.32, 0.0, -0.72), (0.32, 0.0, -0.72), 0.026, 0.026, 10, W, b_bow, R["iron"])
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.34, 0.08, -0.72), (0.03, 0.18, 0.04), 0.008, W, b_bow, region=R["iron"])
            g.add_rounded_box((sx * 0.34, 0.17, -0.64), (0.03, 0.03, 0.16), 0.008, W, b_bow, region=R["wood"])

    def t_pose(t, dur, mode):
        w = 2 * math.pi * t / dur
        if mode == "idle":
            # Slight scanning of horizon
            return {"Turret": (0, math.sin(w) * 0.12, 0)}
        if mode == "attack":
            p = t / dur
            # Recoil backward along -Z on Turret local translation? Use Turret pitch kick + slide via __t__Turret
            kick = math.exp(-7 * max(0.0, p - 0.15)) if p >= 0.15 else 0.0
            aim = -0.06 * math.sin(math.pi * min(1.0, p * 3)) if p < 0.33 else 0.0
            trz = -0.22 * kick
            return {"Turret": (aim - 0.06 * kick, 0, 0), "__t__Turret": (0, 0, trz)}
        if mode == "cast":
            return {"Turret": (0, 0, 0)}
        if mode == "dead":
            # Collapse turret & sink base into ground
            e = min(1.0, t / (dur * 0.78)) ** 2
            return {"Turret": (0.25 * e, 0.35 * e, 0.2 * e), "__root_offset__": (0, -3.2 * e, 0)}
        return {}

    rm.add_clip("Idle", 3.0, 15, lambda t: t_pose(t, 3.0, "idle"))
    rm.add_clip("Move", 1.0, 15, lambda t: {})
    rm.add_clip("Attack", 0.9, 30, lambda t: t_pose(t, 0.9, "attack"))
    rm.add_clip("Cast", 1.2, 20, lambda t: t_pose(t, 1.2, "cast"))
    rm.add_clip("Dead", 1.25, 20, lambda t: t_pose(t, 1.25, "dead"))
    return rm


# ---------------------------------------------------------------------------
# Doodads (HD Pine Tree, Oak Tree, Rock, Pillar) - textured, PBR, animation clips
# ---------------------------------------------------------------------------

def make_doodad_atlas(seed):
    atlas = Atlas(size=1024, rows=2, seed=seed)
    atlas.add("bark", make_wood(256, (96, 64, 38), planks=1), metallic=0.0, roughness=0.88)
    atlas.add("bark_dark", make_wood(256, (68, 44, 28), planks=1), metallic=0.0, roughness=0.9)
    atlas.add("leaves", make_fur(256, (46, 108, 46)), metallic=0.0, roughness=0.82)
    atlas.add("leaves_light", make_fur(256, (72, 138, 52)), metallic=0.0, roughness=0.82)
    atlas.add("rock", make_granite(256, (136, 138, 142)), metallic=0.0, roughness=0.88)
    atlas.add("moss", make_fur(256, (68, 110, 46)), metallic=0.0, roughness=0.9)
    atlas.add("rune", make_gold(256, (92, 196, 240), pattern=True), metallic=0.35, roughness=0.35)
    atlas.add("stone_trim", make_stone(256, (162, 158, 150), rows=2, cols=1), metallic=0.0, roughness=0.8)
    return atlas


def _foliage_blob(g, center, scale, color_tint, wt, R_key, R, seed=1):
    """Organic leafy cluster using lumpy displaced sphere (not smooth geometric ball)."""
    rng = np.random.default_rng(abs(int(seed)))
    # Deterministic low-freq bumps via harmonic sum (no per-vertex RNG discontinuity)
    ph1, ph2, ph3 = rng.uniform(0, 6.28, 3)
    cx, cy, cz = center
    sx, sy, sz = scale

    def surf(u, v):
        th = math.pi * v
        ph = 2 * math.pi * u
        nx, ny, nz = math.sin(th) * math.cos(ph), math.cos(th), math.sin(th) * math.sin(ph)
        bump = (1.0 + 0.14 * math.sin(nx * 5 + ph1) * math.sin(ny * 5 + ph2)
                + 0.1 * math.cos(nz * 7 + ph3) + 0.07 * math.sin((nx + nz) * 11))
        return (cx + nx * sx * bump, cy + ny * sy * bump, cz + nz * sz * bump)

    g.add_surface(surf, None, 12, 8, color_tint, wt, region=R[R_key])


def build_pine_hd():
    rm = RiggedModel("pine_tree")
    atlas = make_doodad_atlas(711)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    trunk = rm.add_joint("Trunk", (0, 0.8, 0), root)
    c1 = rm.add_joint("Crown_1", (0, 1.8, 0), trunk)
    c2 = rm.add_joint("Crown_2", (0, 2.8, 0), c1)
    g = rm.geo

    # Tapered fluted bark trunk with root flares (6 buttress roots)
    prof_trunk = [(0.42, 0.0), (0.32, 0.22), (0.25, 0.8), (0.2, 1.8), (0.15, 2.8), (0.1, 3.8), (0.02, 4.6)]
    def tw(u, v, p):
        return blend2(root, trunk, min(1.0, v * 1.5), 0.35) if v < 0.33 else (
            blend2(trunk, c1, (v - 0.33) / 0.34, 0.35) if v < 0.67 else blend2(c1, c2, min(1, (v - 0.67) / 0.33), 0.35))
    g.add_revolve(prof_trunk, 16, W, tw, region=R["bark"])
    for k in range(6):
        a = k * math.pi / 3 + 0.2
        p0 = (math.cos(a) * 0.65, 0.02, math.sin(a) * 0.65)
        p1 = (math.cos(a) * 0.26, 0.5, math.sin(a) * 0.26)
        g.add_tube([p0, ((p0[0] + p1[0]) * 0.5, 0.12, (p0[2] + p1[2]) * 0.5), p1], [0.06, 0.09, 0.1], 8, W, root, region=R["bark_dark"])

    # Tiered pine boughs: 5 whorls of radial branches with drooping needle clusters + cones
    rng = np.random.default_rng(19)
    tiers = [
        (1.35, 1.55, 9, c1), (1.9, 1.3, 8, c1), (2.45, 1.05, 8, c1),
        (3.0, 0.8, 7, c2), (3.5, 0.56, 6, c2), (3.95, 0.34, 5, c2),
    ]
    for ti, (ty, span, nb, wt) in enumerate(tiers):
        for bi in range(nb):
            a = bi * 2 * math.pi / nb + ti * 0.47
            ca, sa = math.cos(a), math.sin(a)
            # Branch stick from trunk outward and slightly up
            b0 = (ca * 0.16, ty - 0.05, sa * 0.16)
            b1 = (ca * span * 0.6, ty - 0.12, sa * span * 0.6)
            b2 = (ca * span, ty + 0.06, sa * span)
            g.add_tube([b0, b1, b2], [0.045 * (span / 1.4), 0.03 * (span / 1.4), 0.008], 6, W, wt, region=R["bark_dark"])
            # Layered pine needle pads along branch (drooping umbrella-like clusters)
            for s_i, u_s in enumerate((0.42, 0.72, 0.96)):
                px, pz = ca * span * u_s, sa * span * u_s
                py = ty - 0.06 * u_s + 0.04 * (u_s == 0.96)
                sc = (0.46 - 0.08 * s_i) * (span / 1.4) * 1.15
                _foliage_blob(g, (px, py, pz), (sc, 0.16 * (span / 1.4) + 0.06, sc),
                              np.array([0.9 + 0.15 * ((bi + s_i) % 3) / 2, 1.0, 0.9, 1.0], np.float32),
                              wt, "leaves" if (bi + ti) % 2 == 0 else "leaves_light", R, seed=ti * 31 + bi * 7 + s_i)
            # Side sub-boughs
            for sgn in (-1, 1):
                aa = a + sgn * 0.38
                px, pz = ca * span * 0.68 + math.cos(aa) * span * 0.24, sa * span * 0.68 + math.sin(aa) * span * 0.24
                _foliage_blob(g, (px, ty - 0.02, pz), (0.32 * span / 1.4, 0.13, 0.32 * span / 1.4),
                              W, wt, "leaves", R, seed=ti * 53 + bi * 11 + sgn)
    # Crown spire tuft
    _foliage_blob(g, (0, 4.45, 0), (0.24, 0.42, 0.24), W, c2, "leaves_light", R, seed=999)

    def sway(t, dur, mult=1.0):
        w = 2 * math.pi * t / dur
        return {"Trunk": (0.01 * mult * math.sin(w), 0, 0.01 * mult * math.cos(w)),
                "Crown_1": (0.025 * mult * math.sin(w - 0.5), 0.03 * mult * math.sin(w * 2), 0.03 * mult * math.cos(w - 0.5)),
                "Crown_2": (0.04 * mult * math.sin(w - 1.1), 0, 0.04 * mult * math.cos(w - 1.1))}

    rm.add_clip("Idle", 4.5, 12, lambda t: sway(t, 4.5, 1.0))
    rm.add_clip("Move", 4.5, 12, lambda t: sway(t, 4.5, 1.0))
    rm.add_clip("Attack", 0.5, 24, lambda t: sway(t, 0.5, 6.0))
    rm.add_clip("Cast", 0.8, 20, lambda t: sway(t, 0.8, 5.0))
    def fall(t):
        p = min(1.0, t / 0.95)
        e = p * p
        return {"Trunk": (-0.5 * e, 0, 0), "Crown_1": (-0.6 * e, 0, 0), "Crown_2": (-0.4 * e, 0, 0),
                "__root_offset__": (0, -0.08 * e, -0.3 * e)}
    rm.add_clip("Dead", 1.3, 20, fall)
    return rm


def build_oak_hd():
    rm = RiggedModel("oak_tree")
    atlas = make_doodad_atlas(712)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    trunk = rm.add_joint("Trunk", (0, 0.9, 0), root)
    b_l = rm.add_joint("Branch_L", (-0.45, 2.1, 0.2), trunk)
    b_r = rm.add_joint("Branch_R", (0.48, 2.2, -0.15), trunk)
    c_top = rm.add_joint("Crown_2", (0, 3.0, 0), trunk)
    g = rm.geo

    # Gnarled twisted trunk with fluted bark + 5 big buttress roots
    prof_t = [(0.52, 0.0), (0.38, 0.25), (0.32, 0.8), (0.28, 1.5), (0.22, 2.2), (0.12, 2.8)]
    g.add_revolve(prof_t, 18, W, lambda u, v, p: blend2(root, trunk, v, 0.35), region=R["bark"])
    for k in range(5):
        a = k * 2 * math.pi / 5 + 0.35
        p0 = (math.cos(a) * 0.85, 0.02, math.sin(a) * 0.85)
        p1 = (math.cos(a) * 0.3, 0.65, math.sin(a) * 0.3)
        g.add_tube([p0, ((p0[0] + p1[0]) * 0.5, 0.16, (p0[2] + p1[2]) * 0.5), p1], [0.09, 0.13, 0.14], 10, W, root, region=R["bark_dark"])

    # Major limbs: trunk fork into 4 big branches supporting canopy blobs
    limbs = [
        ((-0.05, 1.7, 0), (-0.95, 2.75, 0.42), b_l),
        ((0.06, 1.85, 0), (1.05, 2.85, -0.35), b_r),
        ((0, 1.95, 0.1), (0.2, 3.2, 0.95), c_top),
        ((0, 1.9, -0.1), (-0.25, 3.35, -0.88), c_top),
        ((0, 2.1, 0), (0.0, 3.85, 0.05), c_top),
    ]
    for li, (p0, p2, wt) in enumerate(limbs):
        pm = ((p0[0] + p2[0]) * 0.55, (p0[1] + p2[1]) * 0.5 + 0.06, (p0[2] + p2[2]) * 0.55)
        g.add_tube([p0, pm, p2], [0.17 - li * 0.018, 0.13 - li * 0.014, 0.06], 12, W, wt, region=R["bark"])
        # Secondary twigs
        for sgn in (-1, 1):
            q = (p2[0] + sgn * 0.42, p2[1] + 0.32, p2[2] + sgn * 0.25)
            g.add_tube([pm, q], [0.065, 0.025], 8, W, wt, region=R["bark_dark"])
            _foliage_blob(g, q, (0.72, 0.52, 0.68), W, wt, "leaves_light" if sgn > 0 else "leaves", R, seed=li * 17 + sgn + 20)
        _foliage_blob(g, p2, (0.95, 0.68, 0.92), W, wt, "leaves", R, seed=li * 29 + 3)

    # Central crown dome of overlapping leaf clusters
    _foliage_blob(g, (0, 3.45, 0), (1.05, 0.75, 1.05), W, c_top, "leaves_light", R, seed=77)
    _foliage_blob(g, (-0.55, 3.0, 0.45), (0.85, 0.6, 0.85), W, b_l, "leaves", R, seed=78)
    _foliage_blob(g, (0.6, 3.1, -0.3), (0.88, 0.62, 0.85), W, b_r, "leaves", R, seed=79)

    def sway(t, dur, mult=1.0):
        w = 2 * math.pi * t / dur
        s = math.sin(w)
        return {
            "Trunk": (0.012 * mult * s, 0, 0.012 * mult * math.cos(w)),
            "Branch_L": (0.04 * mult * s, 0, 0.05 * mult * math.cos(w - 0.6)),
            "Branch_R": (-0.04 * mult * s, 0, 0.05 * mult * math.sin(w - 0.9)),
            "Crown_2": (0.045 * mult * math.sin(w - 0.5), 0.03 * mult * s, 0.04 * mult * math.cos(w - 0.3)),
        }

    rm.add_clip("Idle", 5.0, 12, lambda t: sway(t, 5.0, 1.0))
    rm.add_clip("Move", 5.0, 12, lambda t: sway(t, 5.0, 1.0))
    rm.add_clip("Attack", 0.5, 24, lambda t: sway(t, 0.5, 6.0))
    rm.add_clip("Cast", 0.8, 20, lambda t: sway(t, 0.8, 5.0))
    def fall(t):
        p = min(1.0, t / 0.95)
        e = p * p
        return {"Trunk": (-0.45 * e, 0, 0), "Branch_L": (-0.3 * e, 0, 0), "Crown_2": (-0.35 * e, 0, 0),
                "__root_offset__": (0, -0.05 * e, -0.25 * e)}
    rm.add_clip("Dead", 1.3, 20, fall)
    return rm


def build_rock_hd():
    rm = RiggedModel("rock")
    atlas = make_doodad_atlas(713)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo

    # Cluster of angular stratified boulders with bevelled irregular facets + moss caps
    boulders = [
        ((0, 0.48, 0), (0.95, 0.62, 0.82), 11),
        ((0.78, 0.3, 0.32), (0.55, 0.36, 0.5), 23),
        ((-0.68, 0.26, -0.28), (0.5, 0.34, 0.46), 37),
        ((0.35, 0.32, -0.62), (0.48, 0.36, 0.42), 41),
        ((-0.22, 0.2, 0.68), (0.42, 0.26, 0.38), 53),
    ]
    for bi, (cen, sc, seed) in enumerate(boulders):
        rng = np.random.default_rng(seed)
        # Displaced sphere with flat-ish planes (angular rock facets via spherical harmonics + sharp vertex normals)
        base = len(g.pos)
        rings, segs = 12, 18
        for ir in range(rings + 1):
            v = ir / rings
            th = math.pi * v
            for isg in range(segs + 1):
                u = isg / segs
                ph = 2 * math.pi * u
                nx, ny, nz = math.sin(th) * math.cos(ph), math.cos(th), math.sin(th) * math.sin(ph)
                # Angular rock: quantize normal to coarse Voronoi-like facets via max of plane projections
                # Stratification: step ledges in y
                strata = 0.045 * math.floor(ny * 6.0) / 6.0
                disp = 1.0 + 0.14 * math.sin(nx * 4.1 + seed) * math.cos(nz * 3.7 - seed * 0.3) + strata
                x = nx * sc[0] * disp
                y = ny * sc[1] * disp
                z = nz * sc[2] * disp
                p = (cen[0] + x, cen[1] + y, cen[2] + z)
                tu, tv = R["rock"].map(u * 2.0, v * 1.2)
                g.add_vertex(p, (nx, ny, nz), (tu, tv), W, root)
        cols = segs + 1
        for ir in range(rings):
            for isg in range(segs):
                i0 = base + ir * cols + isg
                # outward CCW for sphere param (u=phi, v=theta downward)
                g.add_quad_idx(i0, i0 + 1, i0 + cols + 1, i0 + cols)
        # Moss patch on top of main boulders (flattened blob)
        if bi < 3:
            _foliage_blob(g, (cen[0] - 0.05, cen[1] + sc[1] * 0.72, cen[2]),
                          (sc[0] * 0.55, 0.11, sc[2] * 0.55), W, root, "moss", R, seed=seed + 99)

    for name in ("Idle", "Move", "Attack", "Cast"):
        rm.add_clip(name, 1.0, 10, lambda t: {})
    rm.add_clip("Dead", 1.0, 20, lambda t: ({}, (0, -1.3 * min(1.0, t / 0.8) ** 2, 0)))
    return rm


def build_pillar_hd():
    rm = RiggedModel("pillar")
    atlas = make_doodad_atlas(714)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    top = rm.add_joint("Turret", (0, 2.5, 0), root)
    g = rm.geo

    # Square stepped plinth + octagonal moulded base torus + fluted classical column shaft
    with g.push(mat_translate(0, 0.16, 0)):
        g.add_rounded_box((0, 0, 0), (1.5, 0.32, 1.5), 0.04, W, root, region=R["stone_trim"])
    with g.push(mat_translate(0, 0.42, 0)):
        g.add_rounded_box((0, 0, 0), (1.24, 0.2, 1.24), 0.03, W, root, region=R["rock"])
    g.add_revolve([(0.58, 0.52), (0.6, 0.62), (0.54, 0.72), (0.46, 0.8)], 20, W, root, region=R["stone_trim"])
    # Fluted shaft (20 flutes via r(theta) modulation)
    nu, nv = 80, 24
    def flute_p(u, v):
        a = u * 2 * math.pi
        y = 0.8 + v * 2.45
        # Entasis (slight swell at 1/3 height, taper toward top)
        r_base = 0.45 - 0.055 * v + 0.02 * math.sin(v * math.pi)
        flute = -0.024 * abs(math.sin(a * 10))
        r = r_base + flute
        return (math.cos(a) * r, y, math.sin(a) * r)
    g.add_surface(flute_p, None, nu, nv, W, root, region=R["stone_trim"])
    # Runic glowing band rings near top & bottom of shaft
    for yb in (1.05, 2.95):
        g.add_torus((0, yb, 0), 0.435 - (yb - 1.0) * 0.02, 0.024, (0, 1, 0), W, root, segs_R=32, region=R["rune"])
    # Capital: flared echinus + square abacus + 4 corner volutes (scroll spirals) attached to Turret
    g.add_revolve([(0.4, 3.25), (0.54, 3.4), (0.64, 3.52)], 24, W, top, region=R["stone_trim"])
    with g.push(mat_translate(0, 3.64, 0)):
        g.add_rounded_box((0, 0, 0), (1.42, 0.24, 1.42), 0.04, W, top, region=R["stone_trim"])
    # Rune tablet on front face + 4 corner scrolls
    for k in range(4):
        ang = k * math.pi / 2 + math.pi / 4
        with g.push(mat_translate(math.cos(ang) * 0.56, 3.44, math.sin(ang) * 0.56) @ mat_rot_y(-ang)):
            g.add_torus((0, 0, 0), 0.12, 0.042, (0, 0, 1), W, top, segs_R=20, segs_r=10, region=R["gold"] if "gold" in R else R["rune"])
    # Glowing arcane crystal resting on capital
    g.add_sphere((0, 4.02, 0), 0.23, W, top, rings=14, segs=20, scale=(1, 1.3, 1), region=R["rune"])
    g.add_revolve([(0.34, 3.76), (0.26, 3.86)], 8, W, top, region=R["stone_trim"])

    rm.add_clip("Idle", 2.5, 12, lambda t: {"Turret": (0, 0, 0)})
    rm.add_clip("Move", 1.0, 12, lambda t: {})
    rm.add_clip("Attack", 0.5, 24, lambda t: {})
    rm.add_clip("Cast", 1.0, 20, lambda t: {"Turret": (0, t * 0.6, 0)})
    rm.add_clip("Dead", 1.2, 20, lambda t: ({"Turret": (0.1 * min(1, t / 1.0), 0, 0.08 * min(1, t / 1.0))},
                                            (0, -4.3 * min(1, t / 1.05) ** 2, 0)))
    return rm


EXTRA_BUILDERS = {
    "archer": build_archer_hd,
    "hero": build_hero_hd,
    "ghoul": build_ghoul_hd,
    "ogre": build_ogre_hd,
    "tower": lambda: build_tower_hd(False),
    "frost_tower": lambda: build_tower_hd(True),
}

EXTRA_DOODAD_BUILDERS = {
    "pine_tree": build_pine_hd,
    "oak_tree": build_oak_hd,
    "rock": build_rock_hd,
    "pillar": build_pillar_hd,
}
