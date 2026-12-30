"""Bespoke high-detail dungeon monster GLB builders (15 monsters across 5 dungeon themes).

All models share the proven 22-bone humanoid skeleton (plus optional wing/cape bones, <= 32 joints),
PBR baseColor + metallicRoughness atlases, and Idle/Move/Attack/Cast/Dead animation clips.
Deterministic: fixed per-model seeds, no hash().
"""
from __future__ import annotations

import math
import numpy as np

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate
from materials import (
    Atlas,
    fill_patches,
    make_bone,
    make_cloth,
    make_fur,
    make_gold,
    make_leather,
    make_steel,
    make_skin,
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
)
from hd_models import _attack_pose, _cast_pose, _dead_pose, _idle_pose, _move_pose, add_skull_head


# ---------------------------------------------------------------------------
# Shared custom parts
# ---------------------------------------------------------------------------

def add_horn(g, base, mid, tip, r0, wt, reg, segs=14):
    g.add_tube([base, mid, tip], [r0, r0 * 0.62, r0 * 0.06], segs, W, wt, region=reg)


def add_orb_eyes(g, hy, z_front, spread, r, wt, reg):
    for sx in (-1, 1):
        g.add_sphere((sx * spread, hy, z_front), r, W, wt, rings=8, segs=12, region=reg)


def add_robe_skirt(g, rm, spec, reg_cloth, reg_trim, length=0.72, r_top=0.20, r_bot=0.34):
    b_hips, b_l, b_r = rm.j("Hips"), rm.j("Thigh_L"), rm.j("Thigh_R")
    n_rings = 16
    secs = []
    for i in range(n_rings + 1):
        t = i / n_rings
        yy = spec.hip_y - 0.02 - t * length
        rad = r_top + (r_bot - r_top) * (t ** 0.85)
        ring = []
        for k in range(40):
            a = 2 * math.pi * k / 40
            pleat = 1.0 + 0.06 * math.sin(a * 10) * t
            ring.append((math.sin(a) * rad * pleat, yy, math.cos(a) * rad * 0.82 * pleat))
        secs.append(ring)

    def wt(t, p):
        x = p[0]
        tt = max(0.0, min(1.0, (spec.hip_y - p[1]) / max(length, 0.01)))
        f_side = 0.5 + 0.5 * max(-1.0, min(1.0, x / 0.35))
        wl_r = (1.0 - tt * 0.5) * (1.0 - f_side)
        wl_l = (1.0 - tt * 0.5) * f_side
        wl_h = tt * 0.5
        return [(b_hips, wl_h), (b_r, wl_r), (b_l, wl_l)]

    g.add_loft(secs, W, wt, region=reg_cloth)
    g.add_torus((0, spec.hip_y - length + 0.025, 0), r_bot * 0.93, 0.016, (0, 1, 0), W, b_hips,
                segs_R=36, segs_r=8, region=reg_trim)


def add_wings(g, rm, spec, reg_membrane, reg_bone, span=0.95, height=0.75, bone_name="Chest", n_feathers=0, reg_feather=None):
    """Bat-like demon wings (membrane + finger bones) or feathered wings on the back (-Z)."""
    bx = rm.j(bone_name)
    for sx in (-1, 1):
        shoulder = np.array([sx * 0.14, spec.shoulder_y + 0.02, -0.14])
        elbow = np.array([sx * (0.14 + span * 0.38), spec.shoulder_y + height * 0.36, -0.24])
        tip = np.array([sx * (0.14 + span), spec.shoulder_y + height * 0.28, -0.30])
        g.add_tube([shoulder, elbow, tip], [0.04, 0.028, 0.01], 12, W, bx, region=reg_bone)
        # Fingers from elbow down/out
        finger_ends = []
        for fi in range(4):
            f = fi / 3.0
            fx = sx * (0.14 + span * (0.42 + 0.56 * f))
            fy = spec.shoulder_y + height * (0.26 - 0.55 * f)
            fz = -0.25 - 0.05 * f
            fe = np.array([fx, fy, fz])
            finger_ends.append(fe)
            g.add_tube([elbow, (elbow + fe) * 0.5 + np.array([0, 0.04, 0]), fe],
                       [0.018, 0.012, 0.004], 8, W, bx, region=reg_bone)
        # Scalloped membrane between fingers
        for fi in range(3):
            a0, a1 = finger_ends[fi], finger_ends[fi + 1]

            def wp(u, v, a0=a0, a1=a1, shoulder=shoulder):
                top = shoulder + (elbow - shoulder) * min(1.0, v * 2)
                p = a0 * (1 - u) + a1 * u
                # scallop sag in bottom edge
                sag = math.sin(u * math.pi) * 0.07
                base = top * (1 - v) + (p - np.array([0, sag, 0])) * v
                return (base[0], base[1], base[2])

            g.add_surface(wp, None, 10, 12, W, bx, region=reg_membrane)
        # Upper arm-to-wing membrane
        def uw(u, v, shoulder=shoulder, elbow=elbow):
            p = shoulder * (1 - u) + elbow * u
            drop = v * 0.35 * (0.5 + 0.5 * u)
            return (p[0], p[1] - drop, p[2] - 0.01)

        g.add_surface(uw, None, 10, 8, W, bx, region=reg_membrane)
        if n_feathers > 0 and reg_feather is not None:
            for k in range(n_feathers):
                t = k / max(1, n_feathers - 1)
                fx = sx * (0.2 + span * 0.72 * t)
                fy = spec.shoulder_y + height * (0.3 - 0.32 * t)
                g.add_cyl_rel((fx, fy, -0.26), (fx + sx * 0.08, fy - 0.34, -0.31), 0.032, 0.008, 8, W, bx, reg_feather)


def add_helmet_crown(rm, spec, R, reg_main, reg_trim, horned=False, visor=False, plume_reg=None, crest=False):
    g = rm.geo
    hy = spec.head_y
    bh = rm.j("Head")
    # Open-faced helm dome
    g.add_revolve([(0.105, -0.06), (0.138, -0.02), (0.145, 0.06), (0.12, 0.13), (0.03, 0.165), (0, 0.17)],
                  26, W, bh, region=reg_main, center=(0, hy, -0.008), scale_xz=(1.0, 1.08))
    g.add_torus((0, hy + 0.015, -0.005), 0.138, 0.013, (0, 1, 0), W, bh, segs_R=30, region=reg_trim)
    # Nose guard
    g.add_rounded_box((0, hy + 0.01, 0.128), (0.026, 0.11, 0.025), 0.006, W, bh, region=reg_trim)
    # Cheek guards
    for sx in (-1, 1):
        g.add_rounded_box((sx * 0.116, hy - 0.045, 0.045), (0.025, 0.11, 0.095), 0.01, W, bh, region=reg_main)
    if visor:
        g.add_rounded_box((0, hy + 0.02, 0.12), (0.21, 0.024, 0.03), 0.004, W, bh, region=R["dark_iron"])
    if horned:
        for sx in (-1, 1):
            add_horn(g, (sx * 0.125, hy + 0.05, 0.0), (sx * 0.24, hy + 0.14, 0.02), (sx * 0.21, hy + 0.3, 0.06),
                     0.042, bh, reg_trim)
    if plume_reg is not None:
        add_plume_tube(g, hy, bh, reg_trim, plume_reg)
    elif crest:
        g.add_rounded_box((0, hy + 0.17, -0.01), (0.03, 0.08, 0.22), 0.008, W, bh, region=reg_trim)


def add_plume_tube(g, hy, bh, reg_trim, plume_reg):
    pts = [(0, hy + 0.15, 0.06), (0, hy + 0.25, -0.02), (0, hy + 0.22, -0.16), (0, hy + 0.1, -0.26)]
    g.add_tube(pts, [0.03, 0.065, 0.06, 0.025], 14, W, bh, region=plume_reg)


def add_staff(g, rm, R, reg_wood, reg_gold, reg_gem, head_style="orb"):
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.55), (0, 0, 1.38)], [0.032, 0.028], 16, W, b, region=reg_wood)
        g.add_torus((0, 0, -0.54), 0.036, 0.01, (0, 0, 1), W, b, segs_R=18, region=reg_gold)
        for zw in np.linspace(-0.1, 0.1, 5):
            g.add_torus((0, 0, zw), 0.036, 0.008, (0, 0, 1), W, b, segs_R=16, region=reg_gold)
        if head_style == "orb":
            # Golden claw ring + floating arcane orb
            with g.push(mat_translate(0, 0, 1.46) @ mat_rot_x(math.pi / 2)):
                g.add_torus((0, 0, 0), 0.15, 0.022, (0, 1, 0), W, b, segs_R=36, region=reg_gold)
            for a in (0, 2.09, 4.18):
                p0 = (math.cos(a) * 0.13, 0, 1.46 + math.sin(a) * 0.13)
                p1 = (math.cos(a) * 0.18, 0, 1.62 + math.sin(a) * 0.18)
                g.add_tube([p0, p1], [0.02, 0.008], 10, W, b, region=reg_gold)
            g.add_sphere((0, 0, 1.47), 0.095, W, b, rings=14, segs=20, region=reg_gem)
        elif head_style == "skull":
            g.add_sphere((0, 0, 1.45), 0.095, W, b, rings=14, segs=20, scale=(0.95, 1.1, 1.05), region=R["bone"])
            for sx in (-1, 1):
                g.add_sphere((sx * 0.04, 0.03, 1.53), 0.022, W, b, region=reg_gem)
            # Crooked crescent prongs
            for sx in (-1, 1):
                g.add_tube([(sx * 0.06, 0, 1.36), (sx * 0.18, 0, 1.48), (sx * 0.15, 0, 1.64)], [0.025, 0.018, 0.004], 10, W, b, region=reg_gold)
        elif head_style == "crystal":
            # Large faceted crystal + prongs
            secs = []
            for t, r in ((0, 0.02), (0.25, 0.1), (0.75, 0.085), (1.0, 0.0)):
                zz = 1.32 + t * 0.42
                secs.append([(math.cos(a) * r, math.sin(a) * r, zz) for a in np.linspace(0, 2 * math.pi, 7)[:-1]])
            g.add_loft(secs, W, b, region=reg_gem)
            for sx in (-1, 1):
                g.add_tube([(sx * 0.04, 0, 1.32), (sx * 0.17, 0, 1.42), (sx * 0.19, 0, 1.6)], [0.022, 0.016, 0.004], 10, W, b, region=reg_gold)


def add_maul(g, rm, R, reg_handle, reg_head, reg_trim, reg_gem=None, size=1.0):
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm @ mat_scale_fn(size)):
        g.add_tube([(0, 0, -0.35), (0, 0, 1.25)], [0.04, 0.046], 16, W, b, region=reg_handle)
        for zw in np.linspace(-0.2, 0.2, 7):
            g.add_torus((0, 0, zw), 0.048, 0.01, (0, 0, 1), W, b, segs_R=16, region=R["leather"])
        g.add_rounded_box((0, 0, 1.18), (0.5, 0.32, 0.3), 0.05, W, b, region=reg_head)
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.26, 0, 1.18), (0.06, 0.36, 0.34), 0.02, W, b, region=reg_trim)
        g.add_sphere((0, 0, 1.18), 0.075, W, b, region=reg_gem or reg_trim)


def add_cleaver(g, rm, R, reg_handle, reg_blade, reg_glow=None):
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.18), (0, 0, 0.16)], [0.032, 0.032], 12, W, b, region=reg_handle)
        # Broad butcher cleaver blade in YZ plane
        pts = [(0.0, 0.14), (0.0, 0.95), (0.24, 1.02), (0.28, 0.45), (0.18, 0.14)]
        # Build via loft along Z with wide X-Y cross section
        secs = []
        for t, w in ((0, 0.09), (0.5, 0.14), (1.0, 0.12)):
            z = 0.14 + t * 0.82
            y_off = 0.11 + 0.03 * t
            secs.append([(-0.012, -y_off, z), (0.012, -y_off, z), (0.012, y_off, z), (-0.012, y_off, z)])
        # Use extruded in XY then rotate so blade lies flat along Z
        with g.push(mat_rot_y(math.pi / 2) @ mat_rot_x(math.pi / 2)):
            pass
        # Simpler: extrude outline in XY (x=width, y=length along Z via rot_x) -> use add_loft along Z with 6-point cross-section
        secs6 = []
        for t, hw, th in ((0.0, 0.11, 0.02), (0.5, 0.14, 0.018), (0.9, 0.15, 0.014), (1.0, 0.11, 0.008)):
            z = 0.14 + t * 0.86
            cy = 0.1 + 0.02 * math.sin(t * 3)
            secs6.append([(hw, cy - 0.06, z), (hw * 0.4, cy + 0.05, z), (-hw, cy + 0.05, z), (-hw, cy, z + th), (-hw, cy, z - th), (0, cy + 0.05, z + th)])
        # Clean diamond cross-section extruded along Z (flat wide blade in XY):
        secs = []
        for t, hw, ht in ((0.0, 0.1, 0.018), (0.4, 0.14, 0.018), (0.85, 0.15, 0.014), (1.0, 0.12, 0.006)):
            z = 0.14 + t * 0.86
            secs.append([(hw, 0, z), (0, ht, z), (-hw, 0, z), (0, -ht, z)])
        # Rotate local cross-section: make blade wide in Y and thin in X by swapping coords below
        g.add_loft(secs, W, b, region=reg_blade)


def add_butchers_blade(g, rm, R, reg_handle, reg_blade, reg_edge):
    """Heavy cleaver with flat broad face in Z (forward) and Y (width), thin in X."""
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.2), (0, 0, 0.2)], [0.034, 0.034], 12, W, b, region=reg_handle)
        with g.push(mat_rot_y(math.pi / 2)):
            # In this frame local Z -> world X (thin), local X -> -Z (blade forward), local Y -> Y (blade length)
            outline = [(-0.02, -0.14), (0.08, -0.14), (0.11, 0.2), (0.09, 0.78), (-0.04, 0.86), (-0.06, 0.4)]
            g.add_extruded(outline, 0.014, 0.006, W, b, region=reg_blade,
                           transform=mat_translate(-0.02, 0.35, 0.0) @ mat_rot_z(math.pi / 2))
        # Rivets & bone handle guard
        g.add_sphere((0, 0, 0.2), 0.042, W, b, region=reg_edge)


def mat_scale_fn(s):
    return np.diag([s, s, s, 1.0])


def add_pauldron_spikes(g, rm, spec, R, reg_armor, reg_trim, spike_reg, size=1.0, count=4):
    for sx, st in ((-1, "L"), (1, "R")):
        ba = rm.j(f"Arm_{st}")
        cx = sx * (spec.arm_x + 0.02)
        cy = spec.shoulder_y + 0.05
        # Multi-lame pauldron dome
        g.add_sphere((cx, cy, 0.01), 0.155 * size, W, ba, rings=12, segs=20, scale=(1.05, 0.78, 1.05), region=reg_armor)
        g.add_torus((cx, cy - 0.055 * size, 0.01), 0.148 * size, 0.016, (0, 1, 0), W, ba, segs_R=26, region=reg_trim)
        for k in range(count):
            t = k / max(1, count - 1) - 0.5
            bx = cx + sx * (0.1 + 0.03 * k)
            by = cy + 0.06 - abs(t) * 0.05
            bz = t * 0.24
            tip = (bx + sx * 0.16 * size, by + 0.15 * size, bz * 1.35)
            add_horn(g, (bx, by, bz), (bx + sx * 0.09 * size, by + 0.08 * size, bz * 1.2), tip,
                     0.032 * size, ba, spike_reg, segs=10)


def add_hood_head(g, rm, spec, R, reg_cloth, reg_trim, eye_reg, beak=False):
    hy = spec.head_y
    bh = rm.j("Head")
    b_neck = rm.j("Neck")
    # Solid dark cowl neck column bridging torso collar into hood cleanly (no floating-head gap)
    g.add_revolve([(0.095, -0.065), (0.082, 0.015), (0.086, 0.095), (0.102, 0.135)],
                  20, W, lambda u, v, p: [(b_neck, 1.0 - v), (bh, v)], region=reg_cloth,
                  center=(0, spec.neck_y - 0.015, 0.0), scale_xz=(1.02, 1.02))
    # Hood shell wrapping cranium
    g.add_sphere((0, hy + 0.035, -0.03), 0.155, W, bh, rings=18, segs=26, scale=(1.02, 1.1, 1.12), region=reg_cloth)
    # Dark face cavity
    g.add_sphere((0, hy - 0.005, 0.088), 0.095, W, bh, rings=12, segs=18, scale=(0.92, 1.05, 0.6), region=R["dark_iron"])
    # Pointed hood peak
    add_horn(g, (0, hy + 0.13, -0.04), (0, hy + 0.24, -0.1), (0, hy + 0.27, -0.21), 0.08, bh, reg_cloth)
    # Cowl trim rim (V shape framing face)
    pts = [(-0.11, hy + 0.08, 0.09), (-0.115, hy - 0.04, 0.1), (-0.04, hy - 0.13, 0.1),
           (0.04, hy - 0.13, 0.1), (0.115, hy - 0.04, 0.1), (0.11, hy + 0.08, 0.09)]
    g.add_tube(pts, [0.016] * 6, 10, W, bh, region=reg_trim)
    add_orb_eyes(g, hy + 0.012, 0.13, 0.036, 0.017, bh, eye_reg)
    if beak:
        g.add_tube([(0, hy - 0.015, 0.12), (0, hy - 0.04, 0.22), (0, hy - 0.075, 0.28)], [0.048, 0.028, 0.004], 12, W, bh, region=reg_trim)


def finalize_clips(rm, style, durs=(2.2, 0.8, 0.95, 1.25, 1.05)):
    d_id, d_mv, d_at, d_ca, d_de = durs
    rm.add_clip("Idle", d_id, 20, lambda t: _idle_pose(t, d_id, style))
    rm.add_clip("Move", d_mv, 30, lambda t: _move_pose(t, d_mv, style))
    rm.add_clip("Attack", d_at, 30, lambda t: _attack_pose(t, d_at, style))
    rm.add_clip("Cast", d_ca, 30, lambda t: _cast_pose(t, d_ca, style))
    rm.add_clip("Dead", d_de, 30, lambda t: _dead_pose(t, d_de, style))
    ground_clamp_clip(rm, "Idle", 0.008)
    ground_clamp_clip(rm, "Move", 0.006)
    ground_clamp_clip(rm, "Attack", 0.012)
    ground_clamp_clip(rm, "Dead", 0.02)


def base_atlas(seed, palette, extra_regions):
    atlas = Atlas(seed=seed)
    fill_patches(atlas, {
        "steel": palette.get("steel", (170, 178, 192)),
        "gold": palette.get("gold", (228, 188, 80)),
        "cloth_base": palette.get("cloth", (140, 32, 36)),
        "cloth_emblem": None,
        "cape_base": palette.get("cape", (110, 22, 28)),
        "skin_base": palette.get("skin", (214, 174, 142)),
        "leather_base": palette.get("leather", (82, 52, 32)),
        "dark_leather": (28, 24, 26),
        "hair_base": palette.get("hair", (40, 32, 28)),
        "bone_base": (226, 218, 192),
        "chainmail_col": (96, 104, 114),
        "wood_base": (108, 68, 36),
    })
    atlas.add("dark_iron", make_steel(256, tint=palette.get("dark_iron", (52, 56, 66)), grime=0.2), metallic=0.86, roughness=0.38)
    for name, (fn, kwargs, metallic, rough) in extra_regions.items():
        atlas.add(name, fn(256, **kwargs), metallic=metallic, roughness=rough)
    atlas.regions["steel"] = atlas.regions["plate"]
    atlas.regions["dark_metal"] = atlas.regions["dark_iron"]
    return atlas


# ---------------------------------------------------------------------------
# Monster archetype builders (15 unique models)
# ---------------------------------------------------------------------------

def build_scarlet_zealot():
    rm = RiggedModel("scarlet_zealot")
    at = base_atlas(6101, {"steel": (196, 198, 210), "cloth": (178, 28, 34), "cape": (160, 22, 28), "gold": (238, 198, 88)},
                    {"eye_glow": (make_gold, {"tint": (255, 90, 40), "pattern": False}, 0.1, 0.2),
                     "shield_red": (make_cloth, {"base": (170, 24, 30)}, 0.2, 0.55)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.0, shoulder_y=1.6, leg_x=0.15, arm_x=0.35)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["steel"], R["cloth"], R["gold"], R["cloth"], R["chainmail"], R["leather"], waist_r=(0.22, 0.155), chest_r=(0.27, 0.18))
    add_tabard(g, rm, spec, R["cloth"], length=0.78, width=0.26)
    add_cape(g, rm, spec, R["cape"], length=1.38)
    # Crusader cross emblem on chest & back of tabard
    b_c = rm.j("Chest")
    g.add_rounded_box((0, spec.hip_y + 0.38, 0.19), (0.05, 0.26, 0.02), 0.005, W, b_c, region=R["gold"])
    g.add_rounded_box((0, spec.hip_y + 0.41, 0.195), (0.16, 0.05, 0.02), 0.005, W, b_c, region=R["gold"])
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["steel"], R["cloth"], R["leather"], R["gold"], style="plate")
        add_armored_arm(g, rm, st, spec, R["steel"], R["chainmail"], R["gold"], R["cloth"], style="plate")
        sx = -1 if st == "L" else 1
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["steel"], rm.j(f"Hand_{st}"), sx, gauntlet=True, reg_metal=R["steel"])
    add_pauldron_spikes(g, rm, spec, R, R["cloth"], R["gold"], R["gold"], size=1.05, count=2)
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["steel"], R["gold"], visor=True, plume_reg=R["cloth"])
    jm_r = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    with g.push(jm_r @ mat_rot_x(-math.pi / 2)):
        add_sword(g, np.eye(4), R["steel"], R["gold"], R["leather"], rm.j("Hand_R"), length=1.05, half_w=0.052)
    add_shield(g, rm, "Hand_L", R["shield_red"], R["gold"], R["gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.08)
    finalize_clips(rm, "plate")
    return rm


def build_scarlet_arcanist():
    rm = RiggedModel("scarlet_arcanist")
    at = base_atlas(6102, {"steel": (210, 198, 170), "gold": (246, 204, 100), "cloth": (152, 34, 44), "cape": (186, 44, 48), "skin": (226, 198, 176)},
                    {"eye_glow": (make_gold, {"tint": (255, 160, 60), "pattern": False}, 0.1, 0.2),
                     "arcane_gem": (make_gold, {"tint": (255, 92, 120), "pattern": False}, 0.2, 0.14)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.96, shoulder_y=1.5, leg_x=0.14, arm_x=0.32)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], R["cloth"], R["leather"], waist_r=(0.2, 0.14), chest_r=(0.25, 0.16))
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.88, r_top=0.21, r_bot=0.38)
    add_cape(g, rm, spec, R["cape"], length=1.3)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_leather"], R["dark_leather"], R["leather"], R["gold"], style="leather")
        add_armored_arm(g, rm, st, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], style="cloth")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["cloth"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1)
    # Golden shoulder stoles / halo collar
    for sx in (-1, 1):
        g.add_torus((sx * 0.25, spec.shoulder_y - 0.04, 0), 0.12, 0.025, (0, 1, 0), W, rm.j(f"Arm_{'L' if sx<0 else 'R'}"), segs_R=24, region=R["gold"])
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["gold"], R["gold"])
    # Priest circlet halo ring behind head
    with g.push(mat_translate(0, spec.head_y + 0.12, -0.14)):
        g.add_torus((0, 0, 0), 0.19, 0.012, (0, 0, 1), W, rm.j("Head"), segs_R=36, region=R["gold"])
    add_staff(g, rm, R, R["wood"], R["gold"], R["arcane_gem"], "orb")
    finalize_clips(rm, "plate", (2.4, 0.95, 1.0, 1.35, 1.1))
    return rm


def build_scarlet_paladin():
    rm = RiggedModel("scarlet_paladin")
    at = base_atlas(6103, {"steel": (214, 184, 112), "gold": (250, 210, 96), "cloth": (166, 24, 32), "cape": (142, 20, 26), "skin": (220, 188, 156)},
                    {"eye_glow": (make_gold, {"tint": (255, 200, 80), "pattern": False}, 0.1, 0.2),
                     "shield_red": (make_cloth, {"base": (152, 20, 28)}, 0.2, 0.5)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.04, shoulder_y=1.66, leg_x=0.17, arm_x=0.39, scale_muscle=1.12)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["gold"], R["steel"], R["gold"], R["cloth"], R["chainmail"], R["leather"], waist_r=(0.24, 0.17), chest_r=(0.31, 0.2), pecs=0.03)
    add_tabard(g, rm, spec, R["cloth"], length=0.82, width=0.28)
    add_cape(g, rm, spec, R["cape"], length=1.46)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["gold"], R["cloth"], R["leather"], R["steel"], style="plate", s=1.08)
        add_armored_arm(g, rm, st, spec, R["gold"], R["chainmail"], R["steel"], R["cloth"], style="plate", s=1.12)
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["gold"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, gauntlet=True, reg_metal=R["gold"])
    add_pauldron_spikes(g, rm, spec, R, R["steel"], R["gold"], R["gold"], size=1.35, count=3)
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["gold"], R["gold"], horned=True, visor=True, plume_reg=R["cloth"])
    # Heavy warhammer
    add_maul(g, rm, R, R["wood"], R["steel"], R["gold"], R["cloth"], size=1.15)
    add_shield(g, rm, "Hand_L", R["shield_red"], R["gold"], R["gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.2)
    finalize_clips(rm, "ogre", (2.5, 0.95, 1.15, 1.35, 1.2))
    return rm


def build_molten_firelord():
    rm = RiggedModel("molten_firelord")
    at = base_atlas(6104, {"steel": (70, 66, 72), "gold": (236, 134, 42), "cloth": (120, 30, 18), "cape": (96, 22, 14), "skin": (62, 52, 54)},
                    {"lava": (make_gold, {"tint": (255, 120, 28), "pattern": False}, 0.15, 0.18),
                     "lava_core": (make_gold, {"tint": (255, 200, 72), "pattern": False}, 0.1, 0.12)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.05, shoulder_y=1.68, leg_x=0.17, arm_x=0.39)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["dark_iron"], R["steel"], R["gold"], R["cloth"], R["dark_iron"], R["leather"], waist_r=(0.25, 0.17), chest_r=(0.31, 0.2), pecs=0.04)
    # Molten chest core & lava cracks
    b_c = rm.j("Chest")
    g.add_sphere((0, spec.hip_y + 0.4, 0.19), 0.085, W, b_c, scale=(1, 1.15, 0.45), region=R["lava_core"])
    for a in (-0.7, -0.3, 0.3, 0.7):
        g.add_tube([(0, spec.hip_y + 0.4, 0.19), (math.sin(a) * 0.2, spec.hip_y + 0.36 + 0.08 * math.cos(a), 0.19)],
                   [0.018, 0.006], 8, W, b_c, region=R["lava"])
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_iron"], R["steel"], R["leather"], R["gold"], style="plate", s=1.05)
        add_armored_arm(g, rm, st, spec, R["dark_iron"], R["dark_iron"], R["lava"], R["cloth"], style="plate", s=1.1)
        sx = -1 if st == "L" else 1
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["dark_iron"], rm.j(f"Hand_{st}"), sx, gauntlet=True, reg_metal=R["dark_iron"], claws=True, claw_reg=R["lava"])
    add_pauldron_spikes(g, rm, spec, R, R["dark_iron"], R["lava"], R["lava"], size=1.35, count=5)
    # Flame cloak (jagged fire strips instead of cloth cape)
    for k in range(9):
        a = math.pi * (0.62 + 0.76 * k / 8)
        x0, z0 = math.cos(a) * 0.24, math.sin(a) * 0.16
        g.add_cyl_rel((x0, spec.shoulder_y - 0.02, z0), (x0 * 1.25, spec.hip_y - 0.45 - 0.12 * (k % 3), z0 * 1.2 - 0.08),
                      0.07, 0.004, 10, W, rm.j("Chest"), R["lava"])
    # Demon skull helm with great flame horns
    hy = spec.head_y
    bh = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["dark_iron"], R["lava"], horned=False, visor=True)
    for sx in (-1, 1):
        add_horn(g, (sx * 0.13, hy + 0.04, -0.02), (sx * 0.32, hy + 0.18, -0.05), (sx * 0.36, hy + 0.42, 0.02), 0.055, bh, R["lava"])
        g.add_sphere((sx * 0.052, hy + 0.02, 0.112), 0.022, W, bh, region=R["lava_core"])
    # Flaming greatsword
    jm_r = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    with g.push(jm_r):
        g.add_tube([(0, 0, -0.22), (0, 0, 0.14)], [0.032, 0.032], 12, W, rm.j("Hand_R"), region=R["leather"])
        g.add_rounded_box((0, 0, 0.15), (0.36, 0.06, 0.06), 0.015, W, rm.j("Hand_R"), region=R["gold"])
        g.add_sword_blade((0, 0, 0), 1, 0.1, 0.02, W, rm.j("Hand_R")) if False else None
        secs = []
        for i in range(24):
            t = i / 23
            z = 0.18 + t * 1.25
            w = 0.11 * (1 - t ** 3) * (1 + 0.18 * math.sin(t * 32))
            secs.append([(w, 0, z), (0, 0.024, z), (-w, 0, z), (0, -0.024, z)])
        g.add_loft(secs, W, rm.j("Hand_R"), region=R["lava"])
    finalize_clips(rm, "plate", (2.2, 0.85, 1.05, 1.3, 1.15))
    return rm


def build_molten_magma_hound():
    # Hulking magma whelp brute (feral stance, hound skull, obsidian spikes, magma claws)
    rm = RiggedModel("molten_magma_hound")
    at = base_atlas(6105, {"steel": (80, 74, 78), "gold": (214, 120, 42), "cloth": (90, 30, 20), "skin": (72, 56, 54), "leather": (56, 38, 28)},
                    {"lava": (make_gold, {"tint": (255, 110, 24), "pattern": False}, 0.1, 0.18),
                     "ember": (make_gold, {"tint": (255, 214, 96), "pattern": False}, 0.05, 0.15),
                     "fur_dark": (make_fur, {"base": (48, 32, 26)}, 0.0, 0.85)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.86, shoulder_y=1.32, leg_x=0.17, arm_x=0.38)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["skin"], R["fur_dark"], R["lava"], R["cloth"], R["skin"], R["leather"],
              waist_r=(0.22, 0.16), chest_r=(0.32, 0.22), belly_drop=0.04)
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["skin"], R["skin"], R["leather"], R["bone"], style="ghoul", s=1.2)
        # Muscular bare arms
        b_arm, b_fore, b_hand, b_chest = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}"), rm.j("Chest")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * (spec.arm_x + 0.02), spec.wrist_y - 0.05, 0.04])
        add_muscle_limb(g, [sh + (el - sh) * (i / 24) for i in range(25)], [0.12 - 0.035 * (i / 24) for i in range(25)],
                        [0.13 - 0.035 * (i / 24) for i in range(25)], 32, W, b_arm, R["skin"])
        add_muscle_limb(g, [el + (wr - el) * (i / 24) for i in range(25)], [0.1 - 0.025 * (i / 24) for i in range(25)],
                        [0.11 - 0.025 * (i / 24) for i in range(25)], 32, W, b_fore, R["skin"])
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], b_hand, sx, claws=True, claw_reg=R["lava"], s=1.35)
        # Obsidian shoulder boulders with lava seams
        g.add_sphere((sx * (spec.arm_x + 0.02), spec.shoulder_y + 0.06, 0), 0.19, W, b_arm, rings=22, segs=32, region=R["dark_iron"])
        add_horn(g, (sx * (spec.arm_x + 0.02), spec.shoulder_y + 0.18, 0), (sx * (spec.arm_x + 0.06), spec.shoulder_y + 0.3, -0.04),
                 (sx * (spec.arm_x + 0.08), spec.shoulder_y + 0.42, -0.06), 0.06, b_arm, R["lava"])
    # Spine dorsal magma fins
    for vi in range(8):
        yy = spec.hip_y + 0.05 + vi * 0.065
        b = blend2(rm.j("Spine"), rm.j("Chest"), vi / 7)
        add_horn(g, (0, yy, -0.18), (0, yy + 0.04, -0.28), (0, yy + 0.08, -0.36), 0.04, b, R["lava"])
    # Hound skull head with long snout & big fangs
    hy = spec.head_y
    bh = rm.j("Head")
    g.add_sphere((0, hy + 0.02, -0.02), 0.16, W, bh, rings=16, segs=24, scale=(1.05, 1.0, 1.1), region=R["skin"])
    g.add_rounded_box((0, hy - 0.04, 0.16), (0.18, 0.13, 0.24), 0.04, W, bh, region=R["skin"])
    g.add_rounded_box((0, hy - 0.095, 0.16), (0.16, 0.045, 0.22), 0.015, W, bh, region=R["dark_iron"])
    g.add_sphere((0, hy - 0.015, 0.285), 0.042, W, bh, region=R["dark_iron"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.075, hy + 0.045, 0.115), 0.03, W, bh, region=R["ember"])
        add_horn(g, (sx * 0.07, hy - 0.06, 0.25), (sx * 0.075, hy - 0.02, 0.27), (sx * 0.08, hy + 0.03, 0.28), 0.022, bh, R["bone"])
        add_horn(g, (sx * 0.12, hy + 0.12, -0.02), (sx * 0.2, hy + 0.26, -0.08), (sx * 0.16, hy + 0.34, -0.14), 0.05, bh, R["dark_iron"])
    finalize_clips(rm, "ghoul", (1.9, 0.62, 0.8, 1.05, 0.95))
    return rm


def build_molten_core_brute():
    rm = RiggedModel("molten_core_brute")
    at = base_atlas(6106, {"steel": (98, 88, 86), "gold": (230, 136, 48), "cloth": (96, 34, 22), "skin": (74, 64, 62), "leather": (62, 42, 30)},
                    {"lava": (make_gold, {"tint": (255, 124, 28), "pattern": False}, 0.1, 0.18),
                     "lava_bright": (make_gold, {"tint": (255, 220, 110), "pattern": False}, 0.05, 0.12),
                     "rock": (make_stone, {"base": (92, 82, 80)}, 0.1, 0.8)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.12, shoulder_y=1.82, leg_x=0.24, arm_x=0.5, scale_muscle=1.3)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["rock"], R["dark_iron"], R["gold"], R["cloth"], R["dark_iron"], R["leather"],
              waist_r=(0.34, 0.24), chest_r=(0.44, 0.3), belly_drop=0.08, pecs=0.06)
    # Glowing magma heart + lava channels over torso
    b_c = rm.j("Chest")
    g.add_sphere((0, spec.hip_y + 0.46, 0.29), 0.16, W, b_c, scale=(1, 1.15, 0.5), region=R["lava_bright"])
    g.add_torus((0, spec.hip_y + 0.46, 0.29), 0.17, 0.03, (0, 0, 1), W, b_c, segs_R=32, region=R["dark_iron"])
    for a in np.linspace(0, 2 * math.pi, 7)[:-1]:
        pts = [(math.sin(a) * 0.15, spec.hip_y + 0.46 + math.cos(a) * 0.17, 0.3),
               (math.sin(a) * 0.3, spec.hip_y + 0.42 + math.cos(a) * 0.28, 0.24)]
        g.add_tube(pts, [0.025, 0.012], 8, W, b_c, region=R["lava"])
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["rock"], R["skin"], R["dark_iron"], R["gold"], style="ogre", s=1.35)
        # Massive rock arms ending in huge stone gauntlet fists
        b_arm, b_fore, b_hand, b_chest = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}"), rm.j("Chest")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * (spec.arm_x + 0.02), spec.wrist_y - 0.08, 0.02])
        add_muscle_limb(g, [sh + (el - sh) * (i / 24) for i in range(25)], [0.2 - 0.03 * (i / 24) for i in range(25)],
                        [0.21 - 0.03 * (i / 24) for i in range(25)], 32, W, b_arm, R["rock"])
        add_muscle_limb(g, [el + (wr - el) * (i / 24) for i in range(25)], [0.22 - 0.02 * (i / 24) for i in range(25)],
                        [0.23 - 0.02 * (i / 24) for i in range(25)], 32, W, b_fore, R["dark_iron"])
        g.add_rounded_box((wr[0], wr[1] - 0.12, wr[2] + 0.02), (0.42, 0.34, 0.4), 0.09, W, b_hand, region=R["rock"])
        for k in range(4):
            g.add_sphere((wr[0] + (k - 1.5) * 0.09, wr[1] - 0.16, wr[2] + 0.2), 0.055, W, b_hand, region=R["lava"])
        # Lava veins on forearms
        g.add_tube([el, wr], [0.035, 0.03], 8, W, b_fore, region=R["lava"])
        # Shoulder magma boulders
        g.add_sphere((sh[0], sh[1] + 0.14, -0.04), 0.3, W, b_arm, rings=24, segs=36, scale=(1.1, 0.85, 1.05), region=R["rock"])
        for h in range(3):
            add_horn(g, (sh[0] + (h - 1) * 0.1, sh[1] + 0.32, -0.05), (sh[0] + (h - 1) * 0.13, sh[1] + 0.46, -0.08),
                     (sh[0] + (h - 1) * 0.14, sh[1] + 0.58, -0.1), 0.06, b_arm, R["lava"])
    # Golem head embedded in shoulders
    hy = spec.head_y
    bh = rm.j("Head")
    g.add_rounded_box((0, hy + 0.01, 0.03), (0.36, 0.32, 0.34), 0.08, W, bh, region=R["rock"])
    add_orb_eyes(g, hy + 0.04, 0.2, 0.09, 0.045, bh, R["lava_bright"])
    g.add_rounded_box((0, hy - 0.08, 0.2), (0.22, 0.04, 0.03), 0.01, W, bh, region=R["lava"])
    finalize_clips(rm, "ogre", (2.8, 1.1, 1.35, 1.5, 1.35))
    return rm


def build_ice_frost_reaver():
    rm = RiggedModel("ice_frost_reaver")
    at = base_atlas(6107, {"steel": (132, 172, 212), "gold": (216, 192, 128), "cloth": (32, 74, 128), "cape": (26, 56, 104), "skin": (178, 196, 216)},
                    {"frost": (make_gold, {"tint": (120, 226, 255), "pattern": False}, 0.2, 0.15),
                     "fur_cold": (make_fur, {"base": (182, 204, 228)}, 0.0, 0.85)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.02, shoulder_y=1.62, leg_x=0.16, arm_x=0.37)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["steel"], R["cloth"], R["gold"], R["cloth"], R["chainmail"], R["leather"], waist_r=(0.23, 0.16), chest_r=(0.28, 0.19), pecs=0.03)
    add_tabard(g, rm, spec, R["cloth"], length=0.76, width=0.25)
    add_cape(g, rm, spec, R["fur_cold"], length=1.32)
    # Fur mantle collar
    g.add_torus((0, spec.neck_y - 0.04, -0.02), 0.24, 0.075, (0, 1, 0), W, rm.j("Chest"), segs_R=32, region=R["fur_cold"])
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["steel"], R["cloth"], R["leather"], R["frost"], style="plate")
        add_armored_arm(g, rm, st, spec, R["steel"], R["chainmail"], R["frost"], R["cloth"], style="plate")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["steel"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, gauntlet=True, reg_metal=R["steel"])
    add_pauldron_spikes(g, rm, spec, R, R["steel"], R["frost"], R["bone"], size=1.2, count=3)
    # Skull helm with great curved frost horns
    hy = spec.head_y
    bh = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["steel"], R["frost"], horned=False, visor=True)
    for sx in (-1, 1):
        g.add_tube([(sx * 0.13, hy + 0.06, 0), (sx * 0.3, hy + 0.14, 0.02), (sx * 0.38, hy + 0.3, 0.06), (sx * 0.32, hy + 0.44, 0.1)],
                   [0.052, 0.042, 0.026, 0.004], 14, W, bh, region=R["bone"])
        g.add_sphere((sx * 0.05, hy + 0.02, 0.11), 0.02, W, bh, region=R["frost"])
    # Frost rune blade
    jm_r = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    with g.push(jm_r @ mat_rot_x(-math.pi / 2)):
        add_sword(g, np.eye(4), R["frost"], R["steel"], R["dark_leather"], rm.j("Hand_R"), length=1.15, half_w=0.062)
    add_shield(g, rm, "Hand_L", R["cloth"], R["steel"], R["frost"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.1)
    finalize_clips(rm, "plate")
    return rm


def build_ice_cult_necro():
    rm = RiggedModel("ice_cult_necro")
    at = base_atlas(6108, {"steel": (120, 146, 178), "gold": (152, 196, 226), "cloth": (26, 38, 72), "cape": (18, 26, 52), "skin": (172, 190, 208)},
                    {"soul": (make_gold, {"tint": (92, 224, 255), "pattern": False}, 0.1, 0.14),
                     "bone_ice": (make_bone, {"base": (216, 236, 248)}, 0.1, 0.45)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.98, shoulder_y=1.52, leg_x=0.14, arm_x=0.33)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], R["cloth"], R["dark_leather"], waist_r=(0.2, 0.14), chest_r=(0.25, 0.16))
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.9, r_top=0.2, r_bot=0.37)
    add_cape(g, rm, spec, R["cape"], length=1.32)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_leather"], R["dark_leather"], R["leather"], R["gold"], style="leather")
        add_armored_arm(g, rm, st, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], style="cloth")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["bone_ice"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, claws=True, claw_reg=R["bone_ice"], s=1.08)
    # Skull pauldrons
    for sx, st in ((-1, "L"), (1, "R")):
        ba = rm.j(f"Arm_{st}")
        g.add_sphere((sx * (spec.arm_x + 0.02), spec.shoulder_y + 0.06, 0.04), 0.13, W, ba, region=R["bone_ice"])
        add_orb_eyes(g, spec.shoulder_y + 0.07, 0.155, 0.045, 0.022, ba, R["soul"]) if False else None
        for ox in (-0.045, 0.045):
            g.add_sphere((sx * (spec.arm_x + 0.02) + ox, spec.shoulder_y + 0.07, 0.155), 0.022, W, ba, region=R["soul"])
    add_hood_head(g, rm, spec, R, R["cloth"], R["bone_ice"], R["soul"])
    add_staff(g, rm, R, R["dark_leather"], R["bone_ice"], R["soul"], "skull")
    # Orbiting soul crystals
    for i in range(3):
        a = i * 2 * math.pi / 3
        g.add_sphere((math.cos(a) * 0.42, spec.shoulder_y + 0.35, math.sin(a) * 0.42), 0.045, W, rm.j("Chest"), region=R["soul"])
    finalize_clips(rm, "plate", (2.4, 0.95, 1.05, 1.4, 1.15))
    return rm


def build_ice_sindragosa_guard():
    rm = RiggedModel("ice_sindragosa_guard")
    at = base_atlas(6109, {"steel": (154, 198, 234), "gold": (228, 238, 250), "cloth": (30, 92, 150), "cape": (24, 70, 122), "skin": (138, 178, 212)},
                    {"ice_glow": (make_gold, {"tint": (120, 236, 255), "pattern": False}, 0.15, 0.14),
                     "dragon_scale": (make_steel, {"tint": (92, 148, 192), "rivets": True}, 0.75, 0.3)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.04, shoulder_y=1.66, leg_x=0.17, arm_x=0.38)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["dragon_scale"], R["steel"], R["ice_glow"], R["cloth"], R["chainmail"], R["dark_leather"], waist_r=(0.23, 0.16), chest_r=(0.29, 0.19), pecs=0.04)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dragon_scale"], R["cloth"], R["leather"], R["steel"], style="plate")
        add_armored_arm(g, rm, st, spec, R["dragon_scale"], R["chainmail"], R["ice_glow"], R["cloth"], style="plate")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["steel"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, gauntlet=True, reg_metal=R["steel"], claws=True, claw_reg=R["ice_glow"])
    add_pauldron_spikes(g, rm, spec, R, R["dragon_scale"], R["steel"], R["bone"], size=1.3, count=4)
    add_wings(g, rm, spec, R["cloth"], R["bone"], span=1.15, height=0.95)
    # Dragon skull helm (elongated snout + horns + glowing eyes)
    hy = spec.head_y
    bh = rm.j("Head")
    add_skull_head(rm, spec, R["bone"], R["bone"])
    g.add_rounded_box((0, hy - 0.02, 0.15), (0.14, 0.09, 0.16), 0.025, W, bh, region=R["bone"])
    add_helmet_crown(rm, spec, R, R["steel"], R["ice_glow"])
    for sx in (-1, 1):
        g.add_tube([(sx * 0.12, hy + 0.1, -0.02), (sx * 0.24, hy + 0.24, -0.1), (sx * 0.28, hy + 0.38, -0.2)], [0.045, 0.028, 0.004], 12, W, bh, region=R["bone"])
        g.add_sphere((sx * 0.048, hy + 0.025, 0.115), 0.022, W, bh, region=R["ice_glow"])
    # Frost lance polearm
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.7), (0, 0, 1.7)], [0.032, 0.026], 14, W, b, region=R["steel"])
        g.add_sword_blade((0, 0, 0), 1, 0.08, 0.02, W, b, region=R["ice_glow"]) if False else None
        secs = []
        for t, w in ((0, 0.02), (0.2, 0.095), (0.85, 0.06), (1.0, 0.0)):
            z = 1.65 + t * 0.5
            secs.append([(w, 0, z), (0, w * 0.5, z), (-w, 0, z), (0, -w * 0.5, z)])
        g.add_loft(secs, W, b, region=R["ice_glow"])
        for sx in (-1, 1):
            add_horn(g, (0, sx * 0.05, 1.62), (sx * 0.12, 0, 1.72), (sx * 0.16, 0, 1.84), 0.025, b, R["gold"])
    finalize_clips(rm, "plate", (2.3, 0.85, 1.05, 1.3, 1.15))
    return rm


def build_strath_crypt_ghoul():
    rm = RiggedModel("strath_crypt_ghoul")
    at = base_atlas(6110, {"steel": (98, 106, 112), "gold": (128, 120, 86), "cloth": (58, 66, 48), "skin": (122, 148, 112), "leather": (62, 48, 34)},
                    {"plague_glow": (make_gold, {"tint": (130, 255, 62), "pattern": False}, 0.1, 0.2)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.88, shoulder_y=1.36, leg_x=0.17, arm_x=0.39)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["skin"], R["skin"], R["steel"], R["cloth"], R["skin"], R["leather"], waist_r=(0.22, 0.16), chest_r=(0.3, 0.2), pecs=0.03)
    # Ribs & ragged loincloth
    for ri in range(5):
        yy = spec.hip_y + 0.2 + ri * 0.06
        for sx in (-1, 1):
            g.add_torus((sx * 0.08, yy, 0.05), 0.1, 0.012, (0, 0, 1), W, rm.j("Spine"), segs_R=18, arc=math.pi * 0.8, region=R["bone"])
    add_tabard(g, rm, spec, R["cloth"], length=0.52, width=0.3)
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["skin"], R["skin"], R["leather"], R["bone"], style="ghoul", s=1.12)
        add_armored_arm(g, rm, st, spec, R["dark_iron"], R["skin"], R["steel"], R["skin"], style="ghoul" if False else "leather", s=1.05)
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], rm.j(f"Hand_{st}"), sx, claws=True, claw_reg=R["bone"], s=1.3)
    add_pauldron_spikes(g, rm, spec, R, R["dark_iron"], R["steel"], R["bone"], size=1.05, count=3)
    hy = spec.head_y
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["dark_iron"], R["steel"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.05, hy + 0.022, 0.116), 0.024, W, rm.j("Head"), region=R["plague_glow"])
    # Jagged meat hook / cleaver on right hand
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.25), (0, 0, 0.3)], [0.032, 0.034], 12, W, b, region=R["wood"])
        secs = []
        for t, hw, ht in ((0, 0.08, 0.02), (0.4, 0.15, 0.02), (0.85, 0.16, 0.014), (1, 0.09, 0.006)):
            z = 0.28 + t * 0.72
            secs.append([(0, hw + 0.06, z), (ht, 0, z), (0, -hw * 0.6, z), (-ht, 0, z)])
        g.add_loft(secs, W, b, region=R["steel"])
    finalize_clips(rm, "ghoul", (1.8, 0.56, 0.75, 1.0, 0.9))
    return rm


def build_strath_plague_alchemist():
    rm = RiggedModel("strath_plague_alchemist")
    at = base_atlas(6111, {"steel": (140, 132, 110), "gold": (190, 162, 84), "cloth": (52, 68, 40), "cape": (40, 52, 32), "skin": (156, 168, 132), "leather": (72, 52, 34)},
                    {"venom": (make_gold, {"tint": (164, 255, 48), "pattern": False}, 0.1, 0.16),
                     "apron_leather": (make_leather, {"base": (94, 72, 40)}, 0.0, 0.7)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.94, shoulder_y=1.46, leg_x=0.15, arm_x=0.34)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["leather"], R["cloth"], R["gold"], R["cloth"], R["cloth"], R["apron_leather"], waist_r=(0.22, 0.15), chest_r=(0.26, 0.17))
    add_robe_skirt(g, rm, spec, R["apron_leather"], R["gold"], length=0.84, r_top=0.22, r_bot=0.33)
    add_cape(g, rm, spec, R["cape"], length=1.24)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_leather"], R["dark_leather"], R["leather"], R["gold"], style="leather")
        add_armored_arm(g, rm, st, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], style="cloth")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["leather"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1)
    # Belt vials of glowing plague venom
    b_h = rm.j("Hips")
    for k in range(5):
        a = -1.1 + k * 0.55
        vx, vz = math.sin(a) * 0.24, math.cos(a) * 0.18
        g.add_sphere((vx, spec.hip_y - 0.1, vz), 0.04, W, b_h, region=R["venom"])
        g.add_cyl_rel((vx, spec.hip_y - 0.06, vz), (vx, spec.hip_y - 0.01, vz), 0.016, 0.016, 8, W, b_h, R["gold"])
    # Beaked plague doctor mask + wide-brimmed hat
    hy = spec.head_y
    add_hood_head(g, rm, spec, R, R["cloth"], R["leather"], R["venom"], beak=True)
    with g.push(mat_translate(0, hy + 0.13, -0.01) @ mat_rot_x(0.12)):
        g.add_revolve([(0.29, -0.01), (0.28, 0.02), (0.14, 0.02), (0.13, 0.14), (0, 0.16)], 30, W, rm.j("Head"), region=R["dark_leather"])
        g.add_torus((0, 0.03, 0), 0.14, 0.015, (0, 1, 0), W, rm.j("Head"), segs_R=28, region=R["gold"])
    # Plague staff topped with bubbling venom flask orb
    add_staff(g, rm, R, R["wood"], R["gold"], R["venom"], "orb")
    finalize_clips(rm, "plate", (2.4, 0.95, 1.05, 1.35, 1.1))
    return rm


def build_strath_abomination():
    rm = RiggedModel("strath_abomination")
    at = base_atlas(6112, {"steel": (110, 118, 122), "gold": (148, 132, 92), "cloth": (88, 104, 64), "skin": (142, 162, 108), "leather": (68, 52, 36)},
                    {"pus": (make_gold, {"tint": (190, 245, 72), "pattern": False}, 0.0, 0.25),
                     "stitch_dark": (make_leather, {"base": (46, 38, 32)}, 0.0, 0.85)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.05, shoulder_y=1.72, leg_x=0.22, arm_x=0.48)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["skin"], R["skin"], R["steel"], R["cloth"], R["skin"], R["leather"],
              waist_r=(0.34, 0.25), chest_r=(0.4, 0.29), belly_drop=0.14, pecs=0.04)
    # Stitch lines & belly stitches
    b_s, b_c = rm.j("Spine"), rm.j("Chest")
    for k in range(9):
        yy = spec.hip_y - 0.05 + k * 0.065
        g.add_rounded_box((0.02 * math.sin(k), yy, 0.25 + 0.02 * math.sin(k / 8 * math.pi)), (0.12, 0.018, 0.02), 0.004, W, b_s, region=R["stitch_dark"])
    # Pus boils
    for bx, by, bz, r in ((0.24, 0.3, 0.18, 0.06), (-0.2, 0.42, 0.2, 0.05), (0.3, 0.05, 0.2, 0.07)):
        g.add_sphere((bx, spec.hip_y + by, bz), r, W, b_s, region=R["pus"])
    # Metal belly chain hooks
    for k in range(7):
        a = -0.9 + k * 0.3
        g.add_torus((math.sin(a) * 0.36, spec.hip_y + 0.06, math.cos(a) * 0.26), 0.028, 0.008, (0, 1, 0), W, rm.j("Hips"), segs_R=14, region=R["steel"])
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["skin"], R["skin"], R["dark_leather"], R["steel"], style="ogre", s=1.32)
        # Huge asymmetric flesh arms with stitched bracers
        b_arm, b_fore, b_hand, b_chest = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}"), rm.j("Chest")
        scale_a = 1.25 if st == "L" else 1.0
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * (spec.arm_x + 0.03), spec.wrist_y - 0.06, 0.03])
        add_muscle_limb(g, [sh + (el - sh) * (i / 14) for i in range(15)], [(0.17 - 0.03 * (i / 14)) * scale_a for i in range(15)],
                        [(0.18 - 0.03 * (i / 14)) * scale_a for i in range(15)], 22, W, b_arm, R["skin"])
        add_muscle_limb(g, [el + (wr - el) * (i / 14) for i in range(15)], [0.14 - 0.03 * (i / 14) for i in range(15)],
                        [0.15 - 0.03 * (i / 14) for i in range(15)], 22, W, b_fore, R["skin"])
        for bz in (0.2, 0.5, 0.8):
            p = el + (wr - el) * bz
            g.add_torus((p[0], p[1], p[2]), 0.14, 0.02, (0, 1, 0), W, b_fore, segs_R=22, region=R["stitch_dark"])
        if st == "L":
            # Left hand replaced by giant meat hook
            g.add_sphere((wr[0], wr[1] - 0.04, wr[2]), 0.11, W, b_hand, region=R["skin"])
            g.add_tube([wr, (wr[0], wr[1] - 0.25, wr[2] + 0.05), (wr[0], wr[1] - 0.52, wr[2] + 0.06),
                        (wr[0], wr[1] - 0.62, wr[2] + 0.22), (wr[0], wr[1] - 0.46, wr[2] + 0.3)],
                       [0.035, 0.032, 0.028, 0.02, 0.004], 12, W, b_hand, region=R["steel"])
        else:
            add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], b_hand, sx, claws=True, claw_reg=R["bone"], s=1.3)
    # Spiked iron shoulder plates & small hunched head
    add_pauldron_spikes(g, rm, spec, R, R["dark_iron"], R["steel"], R["steel"], size=1.4, count=4)
    hy = spec.head_y - 0.04
    g.add_sphere((0, hy, 0.06), 0.15, W, rm.j("Head"), rings=16, segs=22, scale=(1.05, 1.0, 1.05), region=R["skin"])
    add_orb_eyes(g, hy + 0.03, 0.19, 0.055, 0.028, rm.j("Head"), R["pus"])
    # Stapled mouth
    g.add_rounded_box((0, hy - 0.06, 0.195), (0.14, 0.03, 0.02), 0.005, W, rm.j("Head"), region=R["stitch_dark"])
    finalize_clips(rm, "ogre", (2.6, 1.05, 1.2, 1.4, 1.25))
    return rm


def build_bt_fel_guard():
    rm = RiggedModel("bt_fel_guard")
    at = base_atlas(6113, {"steel": (64, 68, 82), "gold": (168, 134, 58), "cloth": (36, 78, 42), "cape": (28, 40, 34), "skin": (92, 104, 78)},
                    {"fel": (make_gold, {"tint": (96, 255, 72), "pattern": False}, 0.15, 0.16)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.08, shoulder_y=1.72, leg_x=0.18, arm_x=0.42)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["dark_iron"], R["steel"], R["fel"], R["cloth"], R["dark_iron"], R["leather"], waist_r=(0.25, 0.17), chest_r=(0.32, 0.21), pecs=0.04)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_iron"], R["cloth"], R["leather"], R["fel"], style="plate", s=1.1)
        add_armored_arm(g, rm, st, spec, R["dark_iron"], R["dark_iron"], R["fel"], R["cloth"], style="plate", s=1.15)
        sx = -1 if st == "L" else 1
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["dark_iron"], rm.j(f"Hand_{st}"), sx, claws=True, claw_reg=R["fel"], s=1.2)
    add_pauldron_spikes(g, rm, spec, R, R["dark_iron"], R["fel"], R["fel"], size=1.45, count=5)
    # Demon head with curved horns & fel eyes
    hy = spec.head_y
    bh = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=1.08)
    add_helmet_crown(rm, spec, R, R["dark_iron"], R["fel"])
    for sx in (-1, 1):
        g.add_tube([(sx * 0.14, hy + 0.06, -0.02), (sx * 0.32, hy + 0.16, -0.06), (sx * 0.38, hy + 0.36, -0.02), (sx * 0.3, hy + 0.48, 0.06)],
                   [0.06, 0.048, 0.03, 0.004], 14, W, bh, region=R["fel"])
        g.add_sphere((sx * 0.055, hy + 0.025, 0.122), 0.026, W, bh, region=R["fel"])
    # Huge fel blade
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.16, 0)
    b = rm.j("Hand_R")
    with g.push(jm):
        g.add_tube([(0, 0, -0.24), (0, 0, 0.14)], [0.036, 0.036], 12, W, b, region=R["dark_leather"])
        g.add_rounded_box((0, 0, 0.15), (0.44, 0.08, 0.07), 0.02, W, b, region=R["fel"])
        secs = []
        for i in range(26):
            t = i / 25
            z = 0.18 + t * 1.32
            w = 0.15 * (1 - t ** 2.5)
            secs.append([(w, 0, z), (0, 0.03, z), (-w * 0.7, 0, z + 0.04 * math.sin(t * 18)), (0, -0.03, z)])
        g.add_loft(secs, W, b, region=R["fel"])
    finalize_clips(rm, "plate", (2.2, 0.85, 1.0, 1.3, 1.15))
    return rm


def build_bt_shadow_acolyte():
    rm = RiggedModel("bt_shadow_acolyte")
    at = base_atlas(6114, {"steel": (88, 76, 118), "gold": (148, 112, 204), "cloth": (38, 22, 64), "cape": (28, 16, 50), "skin": (128, 114, 152)},
                    {"shadow_glow": (make_gold, {"tint": (188, 96, 255), "pattern": False}, 0.1, 0.16)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=0.98, shoulder_y=1.54, leg_x=0.14, arm_x=0.33)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo
    add_torso(g, rm, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], R["cloth"], R["dark_leather"], waist_r=(0.2, 0.14), chest_r=(0.25, 0.16))
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.92, r_top=0.2, r_bot=0.4)
    add_cape(g, rm, spec, R["cape"], length=1.36)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_leather"], R["dark_leather"], R["leather"], R["gold"], style="leather")
        add_armored_arm(g, rm, st, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"], style="cloth")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["dark_leather"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, claws=True, claw_reg=R["shadow_glow"])
    # Shadow crystal collar shards
    for k in range(5):
        a = math.pi * (0.7 + 0.4 * k / 4)
        sx, sz = math.cos(a) * 0.2, math.sin(a) * 0.18
        g.add_cyl_rel((sx, spec.neck_y - 0.06, sz), (sx * 1.3, spec.neck_y + 0.14, sz * 1.4), 0.03, 0.002, 8, W, rm.j("Chest"), R["shadow_glow"])
    add_hood_head(g, rm, spec, R, R["cloth"], R["gold"], R["shadow_glow"])
    add_staff(g, rm, R, R["dark_leather"], R["gold"], R["shadow_glow"], "orb")
    finalize_clips(rm, "plate", (2.5, 0.95, 1.05, 1.4, 1.15))
    return rm


def build_bt_demon_hunter():
    rm = RiggedModel("bt_demon_hunter")
    at = base_atlas(6115, {"steel": (64, 60, 78), "gold": (192, 154, 72), "cloth": (44, 32, 58), "skin": (166, 128, 112), "leather": (52, 38, 48)},
                    {"fel": (make_gold, {"tint": (104, 255, 76), "pattern": False}, 0.15, 0.15),
                     "skin_tattoo": (make_skin, {"base": (150, 118, 108)}, 0.0, 0.65)})
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R
    spec = RigSpec(hip_y=1.02, shoulder_y=1.62, leg_x=0.16, arm_x=0.37)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    add_torso(g, rm, spec, R["skin"], R["skin_tattoo"], R["fel"], R["cloth"], R["skin"], R["leather"], waist_r=(0.21, 0.15), chest_r=(0.27, 0.18), pecs=0.02)
    # Leather harness straps across bare chest + fel tattoo stripes
    for sx in (-1, 1):
        g.add_tube([(sx * 0.14, spec.neck_y - 0.05, 0.16), (sx * 0.04, spec.hip_y + 0.18, 0.2), (sx * 0.16, spec.hip_y, 0.16)],
                   [0.025, 0.025, 0.025], 10, W, rm.j("Chest"), region=R["leather"])
    # Loincloth & leg armor
    add_tabard(g, rm, spec, R["cloth"], length=0.6, width=0.24)
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["dark_leather"], R["cloth"], R["leather"], R["gold"], style="leather")
        add_armored_arm(g, rm, st, spec, R["dark_leather"], R["skin"], R["fel"], R["cloth"], style="leather")
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["dark_leather"], rm.j(f"Hand_{st}"), sx, glove=False)
        # Twin warglaives: crescent blade head on handle
        jm = rm.joint_frame(f"Hand_{st}") @ mat_translate(0, -0.16, 0)
        bh = rm.j(f"Hand_{st}")
        with g.push(jm):
            g.add_tube([(0, 0, -0.32), (0, 0, 0.32)], [0.026, 0.026], 12, W, bh, region=R["dark_iron"])
            for sz in (-1, 1):
                z0 = 0.28 * sz
                pts = [(sx * 0.02, 0, z0), (sx * 0.2, 0, z0 + 0.18 * sz), (sx * 0.24, 0, z0 + 0.5 * sz),
                       (sx * 0.12, 0, z0 + 0.36 * sz), (sx * 0.01, 0, z0 + 0.2 * sz)]
                with g.push(mat_rot_y(math.pi / 2)):
                    pass
                # Flat crescent in ZY plane extruded along X (thin)
                secs = []
                for t, w in ((0, 0.03), (0.3, 0.09), (0.7, 0.08), (1.0, 0.005)):
                    zz = z0 + (0.2 + 0.48 * t) * sz
                    xx = sx * (0.04 + 0.2 * math.sin(t * math.pi))
                    secs.append([(xx + 0.012, 0, zz + w), (xx, 0.012, zz), (xx - 0.012, 0, zz - w), (xx, -0.012, zz)])
                g.add_loft(secs, W, bh, region=R["fel"])
    # Large fel wings + curved demon horns + blindfold
    add_wings(g, rm, spec, R["skin_tattoo"], R["dark_iron"], span=1.25, height=1.05)
    hy = spec.head_y
    bh = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"])
    # Blindfold band
    g.add_rounded_box((0, hy + 0.025, 0.02), (0.25, 0.045, 0.24), 0.018, W, bh, region=R["dark_leather"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.052, hy + 0.025, 0.136), 0.016, W, bh, region=R["fel"])
        g.add_tube([(sx * 0.12, hy + 0.06, 0), (sx * 0.28, hy + 0.18, -0.04), (sx * 0.32, hy + 0.38, -0.02), (sx * 0.24, hy + 0.5, 0.06)],
                   [0.045, 0.036, 0.022, 0.004], 12, W, bh, region=R["dark_iron"])
    # Spiky hair mane
    for k in range(8):
        ox = (k - 3.5) * 0.026
        g.add_tube([(ox, hy + 0.14, -0.06), (ox * 1.2, hy + 0.08, -0.18), (ox * 1.3, hy - 0.06, -0.24)], [0.024, 0.02, 0.004], 8, W, bh, region=R["hair"])
    finalize_clips(rm, "ghoul", (2.0, 0.62, 0.78, 1.1, 0.95))
    return rm


MONSTER_BUILDERS = {
    "scarlet_zealot": build_scarlet_zealot,
    "scarlet_arcanist": build_scarlet_arcanist,
    "scarlet_paladin": build_scarlet_paladin,
    "molten_firelord": build_molten_firelord,
    "molten_magma_hound": build_molten_magma_hound,
    "molten_core_brute": build_molten_core_brute,
    "ice_frost_reaver": build_ice_frost_reaver,
    "ice_cult_necro": build_ice_cult_necro,
    "ice_sindragosa_guard": build_ice_sindragosa_guard,
    "strath_crypt_ghoul": build_strath_crypt_ghoul,
    "strath_plague_alchemist": build_strath_plague_alchemist,
    "strath_abomination": build_strath_abomination,
    "bt_fel_guard": build_bt_fel_guard,
    "bt_shadow_acolyte": build_bt_shadow_acolyte,
    "bt_demon_hunter": build_bt_demon_hunter,
}
