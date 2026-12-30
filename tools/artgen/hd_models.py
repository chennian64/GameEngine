"""HD character, tower and doodad builders (15k-40k vertices each, PBR textured, 4-bone LBS skins)."""
from __future__ import annotations

import math
import numpy as np

from gltf_kit import (
    RiggedModel,
    UVRegion,
    mat_rot_x,
    mat_rot_y,
    mat_rot_z,
    mat_translate,
    trs_matrix,
)
from materials import (
    make_bone,
    make_cloth,
    make_fur,
    make_gold,
    make_leather,
    make_steel,
    make_stone,
    make_wood,
    fill_patches,
)
from hd_common import (
    WHITE,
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
    pose_lerp,
    sample_keys,
)

# White multipliers
W = WHITE


# ---------------------------------------------------------------------------
# Head & helmet helpers
# ---------------------------------------------------------------------------

def add_skull_head(rm, spec: RigSpec, reg_skin, reg_face, neck_y=None, head_s=1.0, jaw_w=0.095):
    g = rm.geo
    b_neck = rm.j("Neck")
    b_head = rm.j("Head")
    ny = neck_y if neck_y is not None else spec.neck_y
    hy = spec.head_y
    # Anatomical sculpted neck (flares gently into trapezius base, tapers cleanly into jaw)
    nw = lambda u, v, p: blend2(b_neck, b_head, v, 0.42)
    g.add_revolve([(0.072 * head_s, -0.075), (0.056 * head_s, -0.015), (0.052 * head_s, 0.045), (0.056 * head_s, 0.10)],
                  22, W, nw, region=reg_skin, center=(0, ny - 0.015, 0.004), scale_xz=(1.04, 0.96))

    # Sculpted anatomical skull loft ordered CROWN (v=0) -> CHIN (v=1) so painted face texture aligns right-side-up!
    # UV alignment with make_skin(with_face=True):
    #   brow (y=+0.044 -> v=0.426), eye (y=+0.015 -> v=0.531), nose tip (y=-0.020 -> v=0.657), mouth (y=-0.056 -> v=0.787)
    prof = [
        (-0.115, 0.044, 0.054, 0.028),          # sculpted tapered chin
        (-0.092, 0.074, 0.084, 0.020),          # crisp jawline
        (-0.056, jaw_w * 0.98, 0.098, 0.012),   # mouth/lower cheek
        (-0.015, jaw_w * 1.14, 0.110, 0.004),   # sculpted cheekbone widest
        (0.022,  jaw_w * 1.14, 0.113, -0.003),  # eye/temple level
        (0.056,  jaw_w * 1.13, 0.114, -0.006),  # brow/lower forehead
        (0.092,  jaw_w * 1.07, 0.110, -0.010),  # upper forehead
        (0.130,  jaw_w * 0.80, 0.088, -0.013),  # upper cranium
        (0.153,  jaw_w * 0.40, 0.048, -0.015),  # crown curve
        (0.162,  0.005, 0.005, -0.015),         # crown pole
    ]
    # Descending from crown (+0.162, v=0) to chin (-0.115, v=1)
    rings_y = np.linspace(prof[-1][0], prof[0][0], 24)
    ys_p = [p[0] for p in prof]
    sec = []
    for yy in rings_y:
        rx = np.interp(yy, ys_p, [p[1] for p in prof]) * head_s
        rz = np.interp(yy, ys_p, [p[2] for p in prof]) * head_s
        zs = np.interp(yy, ys_p, [p[3] for p in prof]) * head_s
        ring = []
        for k in range(32):
            ang = 2 * math.pi * k / 32
            ca, sa = math.cos(ang), math.sin(ang)
            front = max(0.0, sa)
            # Orbital eye-socket hollows at ca ~ +/-0.35, yy ~ +0.015
            eye_l = math.exp(-(((ca - 0.35) / 0.17) ** 2 + ((yy - 0.015) / 0.022) ** 2))
            eye_r = math.exp(-(((ca + 0.35) / 0.17) ** 2 + ((yy - 0.015) / 0.022) ** 2))
            orbit = -0.010 * head_s * (eye_l + eye_r) * (front ** 2)
            # Supraorbital brow ridge above eyes
            brow = 0.009 * head_s * math.exp(-((yy - 0.044) ** 2) / 0.00028) * math.exp(-(ca ** 2) / 0.32) * (front ** 2)
            # Zygomatic cheekbones (adds heroic 3D structure to portraits!)
            cheek = 0.007 * head_s * math.exp(-((yy + 0.016) ** 2) / 0.00045) * (
                math.exp(-((ca - 0.54) ** 2) / 0.045) + math.exp(-((ca + 0.54) ** 2) / 0.045)) * front
            # Subtle cheek taper hollow below cheekbones
            hollow = -0.006 * head_s * math.exp(-((yy + 0.056) ** 2) / 0.0005) * (
                math.exp(-((ca - 0.58) ** 2) / 0.05) + math.exp(-((ca + 0.58) ** 2) / 0.05)) * front
            # Subtle sculpted lip cushion & chin bump
            lips = 0.0055 * head_s * math.exp(-((yy + 0.055) ** 2) / 0.00016) * math.exp(-(ca ** 2) / 0.08) * (front ** 3)
            chin_b = 0.006 * head_s * math.exp(-((yy + 0.098) ** 2) / 0.00022) * math.exp(-(ca ** 2) / 0.09) * (front ** 3)
            ring.append((ca * rx, hy + yy * head_s, zs + sa * rz + orbit + brow + cheek + hollow + lips + chin_b))
        sec.append(ring)
    g.add_loft(sec, W, lambda t, p: b_head, region=reg_face, cap_start=True, cap_end=True)

    # Refined sculpted ears tucked neatly behind cheekbones
    for sx in (-1, 1):
        with g.push(mat_translate(sx * jaw_w * 1.09 * head_s, hy + 0.002 * head_s, -0.014 * head_s) @ mat_rot_y(sx * -0.22)):
            g.add_sphere((0, 0, 0), 0.025 * head_s, W, b_head,
                         rings=8, segs=12, scale=(0.45, 1.18, 0.78), region=reg_skin)

    # Refined organic sculpted nose (slender nasal bridge + soft rounded tip + subtle nostril wings)
    n_pts = [
        (0, hy + 0.036 * head_s, 0.099 * head_s),
        (0, hy + 0.008 * head_s, 0.113 * head_s),
        (0, hy - 0.017 * head_s, 0.120 * head_s),
        (0, hy - 0.027 * head_s, 0.106 * head_s),
    ]
    n_rads = [0.0062 * head_s, 0.0080 * head_s, 0.0098 * head_s, 0.006 * head_s]
    g.add_tube(n_pts, n_rads, 10, W, b_head, region=reg_skin, oval=(0.86, 1.05))
    for sx in (-1, 1):
        g.add_sphere((sx * 0.0092 * head_s, hy - 0.021 * head_s, 0.110 * head_s), 0.0065 * head_s, W, b_head,
                     rings=6, segs=8, scale=(1.0, 0.76, 0.85), region=reg_skin)
    return (0, hy, 0)


def add_plume(rm, start, dir_vec, length, base_col_reg, reg_gold, bone_head, spread=0.06, s=1.0):
    g = rm.geo
    start = np.asarray(start, float)
    # Horsehair crest naturally arcs up then cascades down the back of the helm
    rng = np.random.default_rng(77)
    for k in range(11):
        off_x = (k - 5) * spread * 0.16
        phase = rng.uniform(0, 2 * math.pi)
        pts = []
        for i in range(16):
            t = i / 15.0
            # Parabolic cascade: rises slightly from crest, arcs backward and droops down toward nape
            arc_y = 0.22 * math.sin(t * math.pi * 0.85) - 0.30 * (t ** 1.8)
            arc_z = -0.34 * (t ** 1.1)
            wave = 0.008 * math.sin(t * 9 + phase) * t
            p = start + np.array([off_x * (0.8 + 0.9 * t) + wave, arc_y * s, arc_z * s])
            pts.append(p)
        rad = [0.024 * s * (1 - 0.72 * (i / 15.0)) ** 1.1 + 0.002 for i in range(16)]
        g.add_tube(pts, rad, 10, W, bone_head, region=base_col_reg)


def add_helmet_footman(rm, spec, R):
    g = rm.geo
    b = rm.j("Head")
    hy = spec.head_y
    reg = R["plate"]
    gold = R["gold"]
    dark = R["dark_metal"]

    # Chainmail coif covering back, sides, neck (open face window)
    # revolve from neck to crown with front cut out via arc? Use full skull-fitting shell but place over head + face cutout patch:
    # Better: back-and-sides wrap using angle range [-0.55*pi .. +0.55*pi]? In XZ: angle 0 = +X, pi/2 = +Z (front).
    # Front face is ang in [pi/2 - 0.75, pi/2 + 0.75]. Coif arc covers from pi/2+0.78 around back (3pi/2) to pi/2 - 0.78 + 2pi.
    arc = 2 * math.pi - 1.62
    start_a = math.pi / 2 + 0.81
    prof_coif = [
        (0.11, -0.20), (0.12, -0.13), (0.128, -0.05), (0.138, 0.03),
        (0.142, 0.09), (0.122, 0.145), (0.075, 0.18), (0.0, 0.19),
    ]
    # custom partial surface using add_revolve(start_angle, arc)
    g.add_revolve(prof_coif, 22, W, b, region=R["chainmail"], center=(0, hy - 0.01, -0.005),
                  scale_xz=(1.02, 1.06), start_angle=start_a, arc=arc)

    # Great helm skull dome (rounded steel helm sitting over head)
    prof_helm = [
        (0.152, 0.055), (0.158, 0.08), (0.156, 0.125), (0.14, 0.17),
        (0.105, 0.208), (0.05, 0.226), (0.0, 0.232),
    ]
    g.add_revolve(prof_helm, 32, W, b, region=reg, center=(0, hy, 0.0), scale_xz=(0.98, 1.08))

    # Broad kettle-helm brim: flared annulus with downturned wavy edge
    def brim_p(u, v):
        ang = u * 2 * math.pi
        frontness = max(0.0, math.sin(ang))
        r_in = 0.148
        r_out = 0.192 - 0.018 * frontness  # modest military brim, not a floppy hat
        r = r_in + (r_out - r_in) * v
        y = 0.085 - 0.018 * (v ** 1.4) + 0.005 * math.cos(ang * 4) * v
        return (math.cos(ang) * r * 0.98, hy + y, math.sin(ang) * r * 1.08)
    g.add_surface(brim_p, None, 40, 4, W, b, region=reg)

    # Visor faceplate: smooth curved face shield with eye slits (dark recessed bands) & breathing holes
    # Faceplate arc from ang = pi/2 - 0.85 to pi/2 + 0.85
    vp = [
        (0.128, -0.085), (0.146, -0.04), (0.154, 0.01), (0.154, 0.06), (0.152, 0.09)
    ]
    g.add_revolve(vp, 20, W, b, region=reg, center=(0, hy, 0.01), scale_xz=(0.96, 1.12),
                  start_angle=math.pi / 2 - 0.82, arc=1.64)
    # Recessed dark eye slit band + gold trim above slit
    slit_p = [(0.146, 0.015), (0.15, 0.03)]
    # Two dark ocularia rectangles on left/right of nasal bar
    for sx in (-1, 1):
        with g.push(mat_translate(sx * 0.052, hy + 0.022, 0.158) @ mat_rot_y(sx * 0.32)):
            g.add_rounded_box((0, 0, 0), (0.06, 0.018, 0.02), 0.004, W, b, region=dark)
            # Breathing holes on lower cheekplate
            for r_i in range(3):
                for c_i in range(3):
                    hx = (c_i - 1) * 0.018 + sx * 0.012
                    hy_h = -0.036 - r_i * 0.016
                    g.add_sphere((hx, hy_h, 0.004), 0.0045, W, b, rings=4, segs=6, region=dark)
    # Brass/gold nasal bar down front center + cross rivet
    with g.push(mat_translate(0, hy - 0.015, 0.168)):
        g.add_rounded_box((0, 0, 0), (0.022, 0.16, 0.018), 0.005, W, b, region=gold)
    # Rim torus along helm brow line
    g.add_torus((0, hy + 0.082, 0), 0.154, 0.008, (0, 1, 0), W, b, segs_R=32, segs_r=8, region=gold)
    # Top finial spike & red plume
    g.add_torus((0, hy + 0.228, -0.01), 0.026, 0.008, (0, 0, 1), W, b, segs_R=16, region=gold)
    add_plume(rm, (0, hy + 0.225, -0.02), (0, 0.25, -1.0), 0.42, R["plume"], gold, b, spread=0.05)


def add_head_hero(rm, spec, R):
    g = rm.geo
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=1.06, jaw_w=0.1)
    b = rm.j("Head")
    hy = spec.head_y
    gold = R["gold"]
    hair = R["hair"]
    # Circlet crown band around forehead
    g.add_revolve([(0.132, 0.06), (0.136, 0.075), (0.136, 0.105), (0.13, 0.112)], 32, W, b,
                  region=gold, center=(0, hy, -0.004), scale_xz=(0.98, 1.08))
    # Crown front heraldic fleur points + gems
    for i in range(5):
        ang = math.pi / 2 + (i - 2) * 0.42  # around front
        x, z = math.cos(ang) * 0.136 * 0.98, math.sin(ang) * 0.136 * 1.08
        # pointed gold spike leaning slightly outward
        h = 0.085 if i == 2 else (0.065 if i in (1, 3) else 0.05)
        with g.push(mat_translate(x, hy + 0.105, z - 0.004) @ mat_rot_y(-ang) @ mat_rot_z(0)):
            g.add_revolve([(0.022, 0.0), (0.016, h * 0.55), (0.0, h)], 8, W, b, region=gold, scale_xz=(1.0, 0.6))
        # Ruby/emerald gem on circlet face
        g.add_sphere((math.cos(ang) * 0.142, hy + 0.086, math.sin(ang) * 0.146 - 0.004), 0.013, W, b,
                     rings=6, segs=10, scale=(1, 1, 0.5), region=R["gem"])
    # Flowing noble shoulder-length hair strictly on back & sides behind ears (front +Z at ang=pi/2 stays 100% clear!)
    g.add_revolve([(0.124, 0.0), (0.128, 0.032), (0.118, 0.070), (0.090, 0.104), (0.046, 0.122), (0.0, 0.128)],
                  28, W, b, region=hair, center=(0, hy + 0.088, -0.016), scale_xz=(1.0, 1.08))
    for k in range(20):
        u = k / 19.0
        ang = math.pi * 0.92 + u * math.pi * 1.16  # 165 deg around back to 375 deg (never crosses face)
        rx0 = math.cos(ang) * 0.118
        rz0 = min(0.025, math.sin(ang) * 0.126 - 0.014)
        pts = []
        for j in range(11):
            t = j / 10.0
            flare = 1.0 + 0.22 * t
            wave = 0.008 * math.sin(t * 6.5 + k)
            pts.append((rx0 * flare + wave, hy + 0.095 - t * 0.29, rz0 * flare - 0.028 * t))
        rad = [0.022 * (1 - 0.58 * (j / 10.0)) for j in range(11)]
        g.add_tube(pts, rad, 9, W, b, region=hair)
    # Swept noble forehead framing bangs above eyebrows
    for sx in (-1, 1):
        for k in range(4):
            off = k * 0.015
            pts = [(sx * (0.014 + off * 0.35), hy + 0.142, 0.102),
                   (sx * (0.062 + off), hy + 0.126, 0.102),
                   (sx * (0.102 + off * 0.5), hy + 0.095, 0.082),
                   (sx * (0.118 + off * 0.4), hy + 0.035, 0.048)]
            g.add_tube(pts, [0.013, 0.015, 0.013, 0.007], 9, W, b, region=hair)
    # Sculpted trimmed noble beard & mustache hugging jawline
    beard_pts_l = [(-0.082, hy - 0.048, 0.056), (-0.070, hy - 0.092, 0.074), (-0.032, hy - 0.126, 0.092), (0, hy - 0.138, 0.098)]
    beard_pts_r = [(-x, y, z) for x, y, z in beard_pts_l]
    for bp in (beard_pts_l, beard_pts_r):
        g.add_tube(bp, [0.022, 0.026, 0.022, 0.011], 10, W, b, region=hair)
    for sx in (-1, 1):
        mp = [(0, hy - 0.046, 0.114), (sx * 0.028, hy - 0.052, 0.110), (sx * 0.054, hy - 0.066, 0.094)]
        g.add_tube(mp, [0.009, 0.010, 0.006], 8, W, b, region=hair)


def add_head_archer(rm, spec, R):
    g = rm.geo
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=0.95, jaw_w=0.09)
    b = rm.j("Head")
    hy = spec.head_y
    hood_reg = R["cloth"]
    # Pointed ranger hood: open front cowl shell around face, draping onto shoulders
    # Arc leaves opening centered at +Z front (ang pi/2 +/- 0.95)
    arc = 2 * math.pi - 1.95
    start_a = math.pi / 2 + 0.975
    prof = [
        (0.165, -0.20), (0.155, -0.14), (0.132, -0.06), (0.128, 0.03),
        (0.134, 0.10), (0.11, 0.155), (0.05, 0.19), (0.0, 0.205),
    ]
    # Shift hood slightly back (-Z) so face opening reveals face clearly
    g.add_revolve(prof, 24, W, b, region=hood_reg, center=(0, hy - 0.01, -0.022),
                  scale_xz=(1.02, 1.12), start_angle=start_a, arc=arc, cap_bottom=False)
    # Hood point peak sweeping backward (ranger silhouette)
    hood_tail = [(0, hy + 0.18, -0.02), (0, hy + 0.21, -0.08), (0, hy + 0.16, -0.17), (0, hy + 0.07, -0.23)]
    g.add_tube(hood_tail, [0.06, 0.055, 0.035, 0.008], 12, W, b, region=hood_reg)
    # Leather hood trim cord along opening edge
    for sgn in (-1, 1):
        edge_pts = []
        for j in range(12):
            v = j / 11.0
            # sample left/right front rim
            ang = (math.pi / 2 + sgn * 0.975) if sgn > 0 else (start_a + arc)
            idx_p = min(len(prof) - 1, max(0, int(v * (len(prof) - 1))))
            r, y = prof[idx_p]
            edge_pts.append((math.cos(ang) * r * 1.02, hy - 0.01 + y, -0.022 + math.sin(ang) * r * 1.12))
        g.add_tube(edge_pts, 0.009, 8, W, b, region=R["leather"])
    # Feather tucked into leather brow band at side
    with g.push(mat_translate(-0.105, hy + 0.09, 0.03) @ mat_rot_z(0.45) @ mat_rot_x(-0.3)):
        f_pts = [(0, 0, 0), (0.01, 0.07, 0.005), (0.015, 0.15, 0.01), (0.01, 0.21, 0.0)]
        g.add_tube(f_pts, [0.004, 0.014, 0.012, 0.002], 8, np.array([0.2, 0.75, 0.35, 1.0], np.float32), b, region=R["plain_cloth"])


# ---------------------------------------------------------------------------
# Footman (Elite Royal Guard)
# ---------------------------------------------------------------------------

def build_footman_hd():
    rm = RiggedModel("footman")
    atlas = fill_patches(None, {}) if False else None
    from materials import Atlas, make_shield_face
    atlas = Atlas(seed=101)
    fill_patches(atlas, {
        "steel": (156, 168, 188), "gold": (232, 178, 66), "cloth_base": (34, 90, 198),
        "cloth_emblem": "lion", "cape_base": (26, 70, 168), "skin_base": (230, 184, 148),
    })
    atlas.add("shield_face", make_shield_face(256, (30, 86, 192), "sun_lion"), metallic=0.25, roughness=0.45)
    atlas.regions["plume"] = atlas.add("plume", make_fur(256, (180, 28, 32)), metallic=0.0, roughness=0.8)
    atlas.regions["gem"] = atlas.add("gem", make_gold(256, (70, 140, 250), pattern=False), metallic=0.2, roughness=0.15)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    rm._reg = atlas.regions
    R = rm._reg

    spec = RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.155, arm_x=0.365)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["plate"], R["plate_bright"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.205, 0.145), chest_r=(0.278, 0.180), pecs=0.024, collar_style="plate")

    # Sculpted breastplate plackart overlay + gold central ridge + royal lion tabard on chest & skirt
    b_chest, b_hips = rm.j("Chest"), rm.j("Hips")
    # Raised gold-edged V ridge on breastplate
    for sx in (-1, 1):
        g.add_tube([(0, spec.shoulder_y - 0.07, 0.192), (sx * 0.1, spec.shoulder_y - 0.13, 0.196),
                    (sx * 0.19, spec.shoulder_y - 0.2, 0.172)], [0.012, 0.012, 0.01], 10, W, b_chest, region=R["gold"])
    # Tabard chest panel draped from collar to belt (fits over cuirass)
    def chest_tab(u, v):
        yy = spec.shoulder_y - 0.06 - v * (spec.shoulder_y - spec.hip_y - 0.01)
        w = 0.115 + 0.025 * v
        x = (u * 2 - 1) * w
        z = 0.196 + 0.006 * math.cos((u * 2 - 1) * math.pi) - 0.016 * v
        return (x, yy, z)
    g.add_surface(chest_tab, None, 12, 16, W, lambda u, v, p: [(b_chest, 1 - v), (b_hips, v)], region=R["cloth"])
    # Steel fauld only over hips sides (open front/back for tabard) + chainmail skirt slightly recessed
    for li in range(3):
        y_b = spec.hip_y - 0.075 - li * 0.062
        r_b = 0.222 + li * 0.014
        g.add_revolve([(r_b, -0.03), (r_b * 1.015, 0.0), (r_b * 0.98, 0.03)], 24, W, b_hips,
                      region=R["plate"], center=(0, y_b, 0), scale_xz=(1.0, 0.72))
    # Chainmail skirt ring slightly outside plate legs (0.245) and inside tabard (0.24)? Make chainmail inner (0.215) and tabard outer (0.255):
    g.add_revolve([(0.212, -0.22), (0.208, -0.13), (0.21, -0.02)], 28, W,
                  lambda u, v, p: blend2(rm.j("Thigh_L"), b_hips, v, 0.5) if p[0] < 0 else blend2(rm.j("Thigh_R"), b_hips, v, 0.5),
                  region=R["chainmail"], center=(0, spec.hip_y - 0.04, 0), scale_xz=(1.0, 0.74), cap_bottom=False)
    # Front & back heraldic tabard panels (clear outside chainmail & fauld)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.06, length=0.64, width=0.29, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.06, length=0.64, width=0.29, back=True)

    # Legs with cuisses, poleyns, greaves, articulated sabatons
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["plate"], R["chainmail"], R["leather"], R["gold"], style="hero")

    # Arms with pauldrons, vambraces, gauntlets
    for st in ("R", "L"):
        add_armored_arm(g, rm, st, spec, R["plate"], R["chainmail"], R["gold"], R["cloth"], style="plate")

    # Cape
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.44, bot_w=0.82)

    # Head & great helm
    add_helmet_footman(rm, spec, R)

    # Sword in right hand + kite shield on left forearm
    add_sword(g, rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0.0), R["plate_bright"], R["gold"], R["leather"], rm.j("Hand_R"), length=0.98)
    add_shield(g, rm, "Hand_L", R["shield_face"], R["gold"], R["gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.05)

    # Sword hilt orientation inside fist: rotate so blade is perpendicular to forearm in classic hammer grip
    # (blade along +Z of hand local frame is already the hammer-grip direction)
    _apply_hd_clips(rm, spec, kind="sword_shield")
    return rm


# ---------------------------------------------------------------------------
# Animation system (shared biomechanical curves parameterized by weapon style)
# ---------------------------------------------------------------------------

def _idle_pose(t, dur, style):
    w = 2 * math.pi * t / dur
    s, c = math.sin(w), math.cos(w)
    rot = {
        "Hips": (0, s * 0.025, s * 0.015),
        "Spine": (0.025 + s * 0.02, -s * 0.02, 0),
        "Chest": (0.02 + s * 0.018, s * 0.03, 0),
        "Neck": (0.03, -s * 0.02, 0),
        "Head": (0.02 + math.sin(w + 1) * 0.04, math.sin(w * 0.5) * 0.08, 0),
        "Cape_1": (0.08 + s * 0.04, 0, 0),
        "Cape_2": (0.05 + math.sin(w - 0.6) * 0.05, 0, 0),
        "Cape_3": (0.04 + math.sin(w - 1.2) * 0.06, 0, 0),
    }
    if style == "bow":
        rot.update({
            "Hips": (0, -0.22 + s * 0.02, 0),
            "Spine": (0.04 + s * 0.015, 0.10, 0), "Chest": (0.03, 0.12, 0),
            "Head": (0.02, -0.14 + s * 0.03, 0),
            "Arm_L": (-1.12, 0.20, -0.10), "Forearm_L": (-0.32, 0, 0), "Hand_L": (0.14, 0, 0),
            "Arm_R": (-0.52, -0.30, 0.14), "Forearm_R": (-1.22, 0, 0), "Hand_R": (0.18, 0, 0),
            "Clavicle_L": (0, -0.12, 0.04), "Clavicle_R": (0, 0.10, -0.04),
            "Thigh_L": (-0.16, 0.14, -0.085), "Thigh_R": (0.12, -0.16, 0.085),
            "Shin_L": (0.20, 0, 0), "Shin_R": (0.16, 0, 0),
            "Foot_L": (-0.06, 0.10, 0.075), "Foot_R": (-0.05, -0.12, -0.075),
        })
        return rot, (0.0, -0.015 + s * 0.010, 0.0)
    if style == "ghoul":
        # Hunched predatory breathing, long arms swaying claws low
        rot.update({
            "Spine": (0.38 + s * 0.045, s * 0.05, 0),
            "Chest": (0.22 + s * 0.03, s * 0.04, 0),
            "Neck": (-0.25, 0, 0), "Head": (-0.32 + c * 0.05, s * 0.12, 0),
            "Arm_L": (-0.75 + s * 0.08, 0.15, 0.25), "Forearm_L": (-0.9 + c * 0.1, 0, 0), "Hand_L": (-0.2, 0, 0),
            "Arm_R": (-0.75 - s * 0.08, -0.15, -0.25), "Forearm_R": (-0.9 - c * 0.1, 0, 0), "Hand_R": (-0.2, 0, 0),
            "Thigh_L": (-0.35, 0.06, 0.06), "Thigh_R": (-0.28, -0.06, -0.06),
            "Shin_L": (0.55, 0, 0), "Shin_R": (0.48, 0, 0),
            "Foot_L": (-0.22, 0, 0), "Foot_R": (-0.2, 0, 0),
            "Clavicle_L": (0, 0, 0.12), "Clavicle_R": (0, 0, -0.12),
        })
        return rot, (0, -0.11 + s * 0.018, 0)
    if style == "ogre":
        rot.update({
            "Spine": (0.12 + s * 0.03, s * 0.04, s * 0.02),
            "Chest": (0.06, -s * 0.04, -s * 0.02),
            "Head": (-0.06, s * 0.08, 0),
            "Arm_L": (-0.25 + s * 0.06, 0.05, 0.32), "Forearm_L": (-0.75 + c * 0.06, 0, 0),
            "Arm_R": (-0.45 - s * 0.06, -0.05, -0.3), "Forearm_R": (-0.55 + c * 0.06, 0, 0),
            "Hand_R": (0.15, 0, 0),
            "Thigh_L": (-0.12, 0.08, 0.1), "Thigh_R": (0.06, -0.08, -0.1),
            "Shin_L": (0.2, 0, 0), "Shin_R": (0.12, 0, 0),
            "Foot_L": (-0.08, 0.12, 0), "Foot_R": (-0.05, -0.12, 0),
        })
        return rot, (0, -0.03 + abs(s) * 0.02, 0)

    # Sword & shield idle: grounded wide heroic combat stance, proud chest, shield poised forward-left
    rot.update({
        "Arm_R": (-0.60 + s * 0.035, -0.14, -0.16), "Forearm_R": (-0.78 + s * 0.03, 0, 0), "Hand_R": (-0.15, 0, 0),
        "Arm_L": (-0.54 + s * 0.03, 0.30, 0.16), "Forearm_L": (-1.08, 0.24, 0), "Hand_L": (-0.15, 0.15, 0),
        "Clavicle_L": (0, -0.12, 0.04), "Clavicle_R": (0, 0.10, -0.04),
        "Thigh_L": (-0.20, 0.16, -0.105), "Thigh_R": (0.12, -0.16, 0.105),
        "Shin_L": (0.26, 0, 0), "Shin_R": (0.14, 0, 0),
        "Foot_L": (-0.06, -0.08, 0.095), "Foot_R": (-0.08, 0.10, -0.095),
        "Torso": (0, 0, 0), "Hips": (0, -0.18 + s * 0.02, 0),
        "Chest": (0.04, 0.16, 0),
    })
    return rot, (0, -0.028 + s * 0.012, 0)


def _move_pose(t, dur, style):
    w = 2 * math.pi * t / dur
    s = math.sin(w)
    c = math.cos(w)
    c2 = math.cos(w * 2)
    bounce = abs(math.sin(w)) * 0.055 - 0.03
    if style == "bow":
        stride = 0.72
        arm_l, arm_r = -1.35, -0.55  # bow held out front while jogging
    elif style == "ghoul":
        stride = 0.95
        arm_l, arm_r = -1.15 + s * 0.35, -1.15 - s * 0.35
    elif style == "ogre":
        stride = 0.55
        arm_l, arm_r = -0.35 + s * 0.32, -0.6 - s * 0.25
    else:
        stride = 0.78
        arm_l, arm_r = -0.75 + s * 0.18, -0.55 - s * 0.28

    rot = {
        "Hips": (0.04, -s * 0.11, s * 0.04),
        "Spine": (0.16 if style != "ghoul" else 0.5, s * 0.12, -s * 0.03),
        "Chest": (0.08, s * 0.14, 0),
        "Neck": (-0.06, 0, 0),
        "Head": (-0.1 if style != "ghoul" else -0.3, -s * 0.08, 0),
        "Thigh_L": (-s * stride - 0.08, 0.03, 0.02),
        "Thigh_R": (s * stride - 0.08, -0.03, -0.02),
        "Shin_L": (max(0.06, -c * 0.85 + 0.25), 0, 0),
        "Shin_R": (max(0.06, c * 0.85 + 0.25), 0, 0),
        "Foot_L": (-0.12 * math.sin(w + 0.8), 0.05, 0),
        "Foot_R": (-0.12 * math.sin(w + 0.8 + math.pi), -0.05, 0),
        "Toe_L": (max(0.0, -s) * 0.35, 0, 0),
        "Toe_R": (max(0.0, s) * 0.35, 0, 0),
        "Cape_1": (0.28 + c2 * 0.08, 0, 0),
        "Cape_2": (0.22 + math.sin(w * 2 - 0.7) * 0.1, 0, 0),
        "Cape_3": (0.16 + math.sin(w * 2 - 1.4) * 0.12, 0, 0),
    }
    if style == "bow":
        rot.update({
            "Arm_L": (arm_l, 0.18, -0.06), "Forearm_L": (-0.25, 0, 0),
            "Arm_R": (arm_r - s * 0.45, -0.35, 0.08), "Forearm_R": (-1.5, 0, 0),
            "Hand_L": (0.1, 0, 0), "Hand_R": (0.2, 0, 0),
            "Clavicle_L": (0, -0.18, 0), "Clavicle_R": (0, 0.12, 0),
        })
    elif style == "ghoul":
        rot.update({
            "Arm_L": (arm_l, 0.1, 0.28), "Forearm_L": (-0.95 - s * 0.2, 0, 0), "Hand_L": (-0.3, 0, 0),
            "Arm_R": (arm_r, -0.1, -0.28), "Forearm_R": (-0.95 + s * 0.2, 0, 0), "Hand_R": (-0.3, 0, 0),
        })
    elif style == "ogre":
        rot.update({
            "Arm_L": (arm_l, 0.05, 0.38), "Forearm_L": (-0.8, 0, 0),
            "Arm_R": (arm_r, -0.05, -0.32), "Forearm_R": (-0.65, 0, 0), "Hand_R": (0.1, 0, 0),
            "Hips": (0.06, -s * 0.16, s * 0.07),
        })
        bounce = abs(math.sin(w)) * 0.075 - 0.05
    else:
        rot.update({
            "Arm_L": (arm_l, 0.3, 0.1), "Forearm_L": (-1.25, 0.2, 0), "Hand_L": (-0.1, 0, 0),
            "Arm_R": (arm_r, -0.1, -0.12), "Forearm_R": (-0.95 - s * 0.15, 0, 0), "Hand_R": (-0.1, 0, 0),
            "Clavicle_L": (0, -0.12, 0), "Clavicle_R": (0, 0.1, 0),
        })
    rot["__root_offset__"] = (s * 0.012, bounce, 0)
    return rot


def _attack_pose(t, dur, style):
    """Four-phase attack: anticipation (windup), strike (fast release), follow-through (impact hold), recovery."""
    p = t / dur
    if style == "bow":
        keys = [
            (0.0, {
                "Torso": (0, 0, 0), "Hips": (0, -0.42, 0), "Spine": (0.04, -0.25, 0), "Chest": (0.03, -0.3, 0),
                "Head": (-0.02, 0.58, 0), "Neck": (0, 0.12, 0),
                "Arm_L": (-1.35, 0.22, 0), "Forearm_L": (-0.35, 0, 0), "Hand_L": (0, 0, 0),
                "Arm_R": (-0.85, -0.5, 0), "Forearm_R": (-1.4, 0, 0), "Hand_R": (0, 0, 0),
                "Thigh_L": (-0.3, 0.15, 0), "Thigh_R": (0.2, -0.15, 0), "Shin_L": (0.35, 0, 0), "Shin_R": (0.25, 0, 0),
                "Cape_1": (0.12, 0, 0),
            }),
            (0.36, {  # full draw: bow arm straight out, draw hand at cheek/chin
                "Hips": (0, -0.5, 0), "Spine": (0.03, -0.28, 0), "Chest": (0.02, -0.36, 0),
                "Head": (-0.02, 0.74, 0), "Neck": (0, 0.12, 0),
                "Arm_L": (-1.48, 0.12, 0), "Forearm_L": (-0.06, 0, 0), "Hand_L": (0.05, 0, 0),
                "Arm_R": (-1.42, -0.35, 0.15), "Forearm_R": (-1.75, 0.5, 0), "Hand_R": (0.15, 0, 0),
                "Clavicle_L": (0, -0.18, 0), "Clavicle_R": (0, 0.2, 0),
                "Thigh_L": (-0.34, 0.15, 0), "Thigh_R": (0.24, -0.15, 0), "Shin_L": (0.4, 0, 0), "Shin_R": (0.28, 0, 0),
            }),
            (0.46, {  # string release -> bow arm slight push, draw hand recoils back
                "Hips": (0, -0.5, 0), "Spine": (-0.02, -0.26, 0), "Chest": (-0.03, -0.32, 0),
                "Head": (-0.04, 0.72, 0),
                "Arm_L": (-1.56, 0.08, 0), "Forearm_L": (-0.12, 0, 0),
                "Arm_R": (-1.5, -0.2, 0.25), "Forearm_R": (-1.35, 0.4, 0),
                "Thigh_L": (-0.34, 0.15, 0), "Thigh_R": (0.24, -0.15, 0), "Shin_L": (0.4, 0, 0), "Shin_R": (0.28, 0, 0),
            }),
            (1.0, None),  # back to key 0
        ]
        keys[-1] = (1.0, keys[0][1])
        return sample_keys(keys, p)

    if style == "ghoul":
        # Two-handed savage double-claw rend from overhead down-forward
        windup = {
            "Hips": (-0.05, -0.2, 0), "Spine": (-0.28, 0.25, 0), "Chest": (-0.18, 0.2, 0),
            "Neck": (-0.2, 0, 0), "Head": (-0.4, -0.1, 0),
            "Arm_L": (-2.9, 0.2, 0.45), "Forearm_L": (-0.55, 0, 0), "Hand_L": (-0.5, 0, 0),
            "Arm_R": (-2.9, -0.2, -0.45), "Forearm_R": (-0.55, 0, 0), "Hand_R": (-0.5, 0, 0),
            "Thigh_L": (-0.35, 0, 0.1), "Thigh_R": (0.25, 0, -0.1), "Shin_L": (0.5, 0, 0), "Shin_R": (0.35, 0, 0),
        }
        strike = {
            "Hips": (0.12, 0.18, 0), "Spine": (0.72, -0.28, 0), "Chest": (0.38, -0.2, 0),
            "Neck": (0.2, 0, 0), "Head": (0.25, 0.1, 0),
            "Arm_L": (-1.25, -0.35, -0.15), "Forearm_L": (-0.25, 0, 0), "Hand_L": (0.2, 0, 0),
            "Arm_R": (-1.15, 0.35, 0.15), "Forearm_R": (-0.2, 0, 0), "Hand_R": (0.2, 0, 0),
            "Thigh_L": (-0.55, 0, 0.08), "Thigh_R": (0.35, 0, -0.08), "Shin_L": (0.65, 0, 0), "Shin_R": (0.45, 0, 0),
        }
        idle = _idle_pose(0, 1, "ghoul")[0]
        if p < 0.32:
            return pose_lerp(idle, windup, p / 0.32)
        if p < 0.5:
            return pose_lerp(windup, strike, (p - 0.32) / 0.18)
        if p < 0.68:
            return strike
        return pose_lerp(strike, idle, (p - 0.68) / 0.32)

    if style == "ogre":
        # Overhead club smash with torso twist & heavy stomp
        windup = {
            "Hips": (-0.08, -0.38, 0), "Spine": (-0.32, -0.35, 0), "Chest": (-0.25, -0.35, 0),
            "Head": (-0.15, 0.4, 0), "Neck": (0.15, 0.2, 0),
            "Arm_R": (-2.75, -0.35, -0.25), "Forearm_R": (-0.85, 0, 0), "Hand_R": (-0.35, 0, 0),
            "Arm_L": (-1.3, 0.4, 0.4), "Forearm_L": (-0.9, 0, 0),
            "Thigh_L": (-0.25, 0.1, 0.1), "Thigh_R": (0.2, -0.1, -0.1), "Shin_L": (0.35, 0, 0), "Shin_R": (0.25, 0, 0),
        }
        strike = {
            "Hips": (0.22, 0.32, 0), "Spine": (0.55, 0.4, 0), "Chest": (0.32, 0.32, 0),
            "Head": (0.15, -0.35, 0),
            "Arm_R": (-0.95, 0.2, -0.1), "Forearm_R": (-0.15, 0, 0), "Hand_R": (0.65, 0, 0),
            "Arm_L": (-0.35, 0.2, 0.45), "Forearm_L": (-0.8, 0, 0),
            "Thigh_L": (-0.55, 0.1, 0.12), "Thigh_R": (0.35, -0.1, -0.12),
            "Shin_L": (0.6, 0, 0), "Shin_R": (0.35, 0, 0),
        }
        idle = _idle_pose(0, 1, "ogre")[0]
        out = {}
        if p < 0.38:
            out = pose_lerp(idle, windup, p / 0.38)
        elif p < 0.54:
            out = pose_lerp(windup, strike, (p - 0.38) / 0.16)
        elif p < 0.7:
            out = strike
        else:
            out = pose_lerp(strike, idle, (p - 0.7) / 0.3)
        out["__root_offset__"] = (0, -0.08 if p < 0.5 else -0.04, 0)
        return out

    # Sword & shield: diagonal cleave from high right shoulder to low left
    windup = {
        "Hips": (-0.04, -0.34, 0), "Spine": (-0.1, -0.38, 0), "Chest": (-0.08, -0.42, 0),
        "Neck": (0.08, 0.25, 0), "Head": (0.1, 0.45, 0),
        # Arm raised overhead: forearm forward-up, wrist flexed so blade points up-back (-phi ~ -1.6)
        "Arm_R": (-2.45, -0.25, -0.32), "Forearm_R": (-0.95, 0.2, 0), "Hand_R": (0.35, 0, 0.15),
        "Arm_L": (-0.95, 0.45, 0.25), "Forearm_L": (-1.45, 0.2, 0), "Hand_L": (-0.1, 0, 0),
        "Clavicle_R": (0, 0.2, -0.1), "Clavicle_L": (0, -0.15, 0.05),
        "Thigh_L": (-0.35, 0.15, 0.04), "Thigh_R": (0.22, -0.15, -0.04),
        "Shin_L": (0.42, 0, 0), "Shin_R": (0.26, 0, 0),
        "Cape_1": (-0.12, 0, 0),
    }
    strike = {
        "Hips": (0.14, 0.38, 0), "Spine": (0.36, 0.38, 0), "Chest": (0.22, 0.42, 0),
        "Neck": (0.08, -0.2, 0), "Head": (0.12, -0.25, 0),
        # Follow-through: arm swung across body to left-front, blade angled forward-down
        "Arm_R": (-1.05, 0.68, -0.35), "Forearm_R": (-0.35, 0.2, 0), "Hand_R": (0.95, -0.2, 0),
        "Arm_L": (-0.45, -0.15, 0.3), "Forearm_L": (-0.95, 0, 0),
        "Clavicle_R": (0, -0.18, 0.08), "Clavicle_L": (0, 0.12, 0),
        "Thigh_L": (-0.5, 0.15, 0.04), "Thigh_R": (0.3, -0.15, -0.04),
        "Shin_L": (0.58, 0, 0), "Shin_R": (0.32, 0, 0),
        "Foot_L": (-0.08, 0, 0), "Foot_R": (0.12, 0, 0),
        "Cape_1": (0.32, 0, 0),
    }
    idle = _idle_pose(0, 1, "sword")[0]
    if p < 0.32:
        out = pose_lerp(idle, windup, p / 0.32)
    elif p < 0.46:
        # Fast strike phase (no smoothstep deceleration at impact: use quadratic acceleration)
        k = (p - 0.32) / 0.14
        k = k ** 0.7
        out = pose_lerp(windup, strike, min(1.0, k))
    elif p < 0.66:
        out = strike
    else:
        out = pose_lerp(strike, idle, (p - 0.66) / 0.34)
    out["__root_offset__"] = (0, -0.07 * math.sin(math.pi * min(1.0, p * 1.15)), 0)
    return out


def _cast_pose(t, dur, style):
    p = t / dur
    # Two-beat cast: channel (raise arms & bow head then look up to sky) -> release flare -> settle
    lift = math.sin(math.pi * min(1.0, p * 1.08)) ** 0.8
    base = _idle_pose(t, dur, style)[0]
    cast = {
        "Hips": (-0.06 * lift, 0, 0),
        "Spine": (-0.18 * lift, 0.12 * math.sin(p * 2 * math.pi), 0),
        "Chest": (-0.12 * lift, 0, 0),
        "Neck": (-0.2 * lift, 0, 0),
        "Head": (-0.32 * lift, 0.1 * math.sin(p * 4 * math.pi), 0),
        "Arm_L": (-2.35 * lift - 0.2, 0.15, 0.45 * lift),
        "Forearm_L": (-0.45 * (1 - lift), 0, 0), "Hand_L": (-0.25 * lift, 0, 0),
        "Arm_R": (-2.55 * lift - 0.2, -0.15, -0.45 * lift),
        "Forearm_R": (-0.35 * (1 - lift), 0, 0), "Hand_R": (-0.3 * lift, 0, 0),
        "Clavicle_L": (0, 0, 0.15 * lift), "Clavicle_R": (0, 0, -0.15 * lift),
        "Thigh_L": (-0.18, 0.1, 0.04), "Thigh_R": (0.12, -0.1, -0.04),
        "Shin_L": (0.24, 0, 0), "Shin_R": (0.14, 0, 0),
        "Cape_1": (-0.2 * lift, 0, 0), "Cape_2": (-0.1 * lift, 0, 0),
    }
    out = pose_lerp(base, cast, lift)
    out["__root_offset__"] = (0, 0.05 * lift, 0)
    return out


def _dead_pose(t, dur, style):
    """Ragdoll-like backward collapse onto back with arm fling & settle bounce, minY near 0."""
    p = min(1.0, t / (dur * 0.72))
    # ease with slight overshoot bounce at impact
    e = 1 - (1 - p) ** 3
    bounce = math.sin(p * math.pi * 2) * 0.06 * (1 - p) if p > 0.3 else 0.0
    ang = -1.42 * e + bounce
    rot = {
        # Rotate around hips; negative X pitch tilts upper body (-Z backward) onto ground
        "Hips": (ang, 0.15 * e, 0.08 * e),
        "Spine": (-0.12 * e, -0.08 * e, 0),
        "Chest": (-0.1 * e, -0.05 * e, 0),
        "Neck": (-0.12 * e, 0.1 * e, 0),
        "Head": (-0.25 * e, 0.2 * e, 0.1 * e),
        "Arm_L": (-0.7 * e, 0.2 * e, 0.95 * e), "Forearm_L": (-0.35 * e, 0, 0), "Hand_L": (0, 0, 0),
        "Arm_R": (-0.9 * e, -0.2 * e, -1.05 * e), "Forearm_R": (-0.4 * e, 0, 0), "Hand_R": (0.2 * e, 0, 0),
        "Thigh_L": (0.18 * e, 0.05 * e, 0.12 * e), "Shin_L": (0.35 * e, 0, 0), "Foot_L": (0.2 * e, 0, 0),
        "Thigh_R": (-0.1 * e, -0.05 * e, -0.15 * e), "Shin_R": (0.15 * e, 0, 0), "Foot_R": (0.15 * e, 0, 0),
        "Cape_1": (0.05 * e, 0, 0), "Cape_2": (0.05 * e, 0, 0), "Cape_3": (0.05 * e, 0, 0),
    }
    # Hips bone local_t starts at (0, hip_y, 0). When rotating hips by ang ~ -1.42 (lying on back),
    # feet extend along rotated -Y -> (+0.99z? Let's compute: Rx(-1.42)*(0,-1,0) = (0, -cos(-1.42)=-0.15, -sin(-1.42)=+0.99)).
    # So negative X pitch rotates legs FORWARD (+Z) and upper body BACKWARD (-Z)! Perfect.
    # Feet pivot at hip_y = 0.98 -> foot height after rotation = hip_y_new - 0.98*cos(1.42) = hip_y_new - 0.147.
    # Set hip_y_new = 0.16 -> feet at y ≈ 0.01, pelvis resting on ground, head resting at y ≈ 0.2!
    hip_rest_y = 0.16 * e
    dy = hip_rest_y - 0.98 * (1 - e) if False else -(0.98 - 0.16) * e
    rot["__root_offset__"] = (0, dy, -0.12 * e)
    return rot


def _apply_hd_clips(rm: RiggedModel, spec: RigSpec, kind="sword_shield"):
    style = kind  # sword_shield -> fallback in helpers
    s_key = "sword" if kind in ("sword_shield", "sword_cast") else kind
    rm.add_clip("Idle", 2.4, 20, lambda t: _idle_pose(t, 2.4, s_key))
    rm.add_clip("Move", 0.8, 30, lambda t: _move_pose(t, 0.8, s_key))
    rm.add_clip("Attack", 1.2 if s_key == "bow" else 0.95, 30, lambda t: _attack_pose(t, 1.2 if s_key == "bow" else 0.95, s_key))
    rm.add_clip("Cast", 1.25, 30, lambda t: _cast_pose(t, 1.25, s_key))
    rm.add_clip("Dead", 1.05, 30, lambda t: _dead_pose(t, 1.05, s_key))
    # Auto-clamp ground penetration on Attack & Dead so feet/body never dip below y=0.012
    ground_clamp_clip(rm, "Attack", min_y=0.012)
    ground_clamp_clip(rm, "Dead", min_y=0.018)
    ground_clamp_clip(rm, "Move", min_y=0.005)
