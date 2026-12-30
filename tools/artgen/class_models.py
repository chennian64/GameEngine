"""High-detail 3D character models for the 8 hero classes (mage, priest, warrior, rogue,
warlock, paladin, druid, shaman) wearing their signature armor sets and wielding their signature weapons.

Each model uses PBR embedded atlases, 4-bone smooth skinning and standard clips Idle, Move, Attack, Cast, Dead.
"""
from __future__ import annotations

import math
import numpy as np
from PIL import Image, ImageDraw

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate, smoothstep, trs_matrix, quat_from_euler, quat_to_mat
from materials import (
    Atlas,
    fill_patches,
    make_cloth,
    make_fur,
    make_gold,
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
    trs_scale,
    blend2,
    create_biped_rig,
    ground_clamp_clip,
    pose_lerp,
    sample_keys,
)
from hd_models import (
    _cast_pose,
    _dead_pose,
    _idle_pose,
    _move_pose,
    add_plume,
    add_skull_head,
)
from hd_models_extra import add_muscle_limb


# ---------------------------------------------------------------------------
# Specialized weapons (built in Hand-local space: origin = handle center, Z = grip axis)
# ---------------------------------------------------------------------------

def add_ornate_staff(g, rm: RiggedModel, hand_name: str, R, style: str):
    """Signature staff models extending along hand local +Z (upward when forearm horizontal forward).
    Hand sits around z = -0.05..0.05; butt extends to z = -0.65, head rises to z = +1.35."""
    b_h = rm.j(hand_name)
    jm = rm.joint_frame(hand_name) @ mat_translate(0, -0.06, 0)
    with g.push(jm):
        # Shaft length along Z: -0.62 to +1.05
        if style == "mage_staff":
            shaft_reg, metal_reg, gem_reg, trim_reg = R["wood"], R["gold"], R["gem_arcane"], R["gold"]
        elif style == "priest_staff":
            shaft_reg, metal_reg, gem_reg, trim_reg = R["plate_bright"], R["gold"], R["gem_holy"], R["gold"]
        elif style == "guldan_staff":
            shaft_reg, metal_reg, gem_reg, trim_reg = R["dark_metal"], R["dark_metal"], R["gem_fel"], R["bone"]
        elif style == "druid_staff":
            shaft_reg, metal_reg, gem_reg, trim_reg = R["bark"], R["gold"], R["gem_life"], R["gold"]
        else:
            shaft_reg, metal_reg, gem_reg, trim_reg = R["wood"], R["gold"], R["gem_arcane"], R["gold"]

        # Shaft with slight organic taper & segment collars
        shaft_pts = [(0, 0, -0.62), (0, 0, -0.2), (0, 0, 0.35), (0, 0, 0.85), (0, 0, 1.08)]
        g.add_tube(shaft_pts, [0.03, 0.026, 0.026, 0.03, 0.04], 16, W, b_h, region=shaft_reg)
        # Leather grip wrap near handle
        for z_w in np.linspace(-0.11, 0.06, 7):
            g.add_torus((0, 0, z_w), 0.027, 0.007, (0, 0, 1), W, b_h, segs_R=16, segs_r=6, region=R["leather"])
        # Butt cap
        g.add_sphere((0, 0, -0.63), 0.04, W, b_h, rings=8, segs=10, region=metal_reg)

        if style == "mage_staff":
            # Atiesh-inspired: golden twin winged crows flanking a large violet arcane crystal in an open crescent cradle
            g.add_torus((0, 0, 1.12), 0.12, 0.018, (0, 0, 1), W, b_h, segs_R=28, region=metal_reg)
            # Two symmetric winged prongs rising up along +-X to cradle crystal at (0,0,1.32)
            for sx in (-1, 1):
                prong = [
                    (0.0, 0.0, 1.08), (sx * 0.13, 0.0, 1.14), (sx * 0.21, 0.0, 1.26),
                    (sx * 0.17, 0.0, 1.38), (sx * 0.09, 0.0, 1.42),
                ]
                g.add_tube(prong, [0.028, 0.032, 0.026, 0.018, 0.008], 12, W, b_h, region=metal_reg)
                # Feather-like golden wing blades fanning out sideways
                for f_i in range(4):
                    fp = [(sx * 0.14, 0, 1.16 + f_i * 0.05),
                          (sx * (0.28 + f_i * 0.035), 0, 1.22 + f_i * 0.07),
                          (sx * (0.3 + f_i * 0.04), 0, 1.3 + f_i * 0.06)]
                    g.add_tube(fp, [0.022, 0.016, 0.004], 8, W, b_h, region=trim_reg)
            # Big faceted violet crystal core + inner glowing gem
            g.add_sphere((0, 0, 1.3), 0.1, W, b_h, rings=10, segs=12, scale=(1, 0.85, 1.5), region=gem_reg)
            # Orbiting rune band tilted around head
            with g.push(mat_translate(0, 0, 1.3) @ mat_rot_x(0.4)):
                g.add_torus((0, 0, 0), 0.23, 0.01, (0, 1, 0), W, b_h, segs_R=36, region=gem_reg)
            # Hanging blue ribbons from staff head
            for sx in (-1, 1):
                rib = [(sx * 0.17, 0, 1.14), (sx * 0.2, 0.03, 0.96), (sx * 0.17, -0.02, 0.78), (sx * 0.21, 0.01, 0.6)]
                g.add_tube(rib, [0.018, 0.02, 0.016, 0.01], 8, W, b_h, region=R["cloth"], oval=(0.35, 1.4))

        elif style == "priest_staff":
            # Benediction: white-gold staff topped by golden double halo ring & sapphire-white holy orb with 4 wings
            for rad, zc in ((0.2, 1.3), (0.27, 1.3)):
                g.add_torus((0, 0, zc), rad, 0.018 if rad < 0.22 else 0.012, (0, 1, 0), W, b_h, segs_R=36, region=metal_reg)
            g.add_sphere((0, 0, 1.3), 0.085, W, b_h, rings=12, segs=16, region=gem_reg)
            for k in range(4):
                a = k * math.pi / 2 + math.pi / 4
                dx, dy = math.cos(a), math.sin(a)
                p0 = (dx * 0.12, dy * 0.12, 1.3)
                p1 = (dx * 0.26, dy * 0.26, 1.38)
                p2 = (dx * 0.34, dy * 0.34, 1.48)
                g.add_tube([p0, p1, p2], [0.026, 0.02, 0.006], 10, W, b_h, region=trim_reg)
            # Golden cross finial at very top
            g.add_cyl_rel((0, 0, 1.55), (0, 0, 1.7), 0.014, 0.01, 8, W, b_h, trim_reg)
            g.add_cyl_rel((-0.055, 0, 1.64), (0.055, 0, 1.64), 0.012, 0.012, 8, W, b_h, trim_reg)

        elif style == "guldan_staff":
            # Gul'dan skull staff: twisted black-purple bone shaft + horned skull with glowing fel green eye sockets
            # Twisted bone ribs wrapping shaft top
            for k in range(3):
                ang0 = k * 2 * math.pi / 3
                rib = [(math.cos(ang0 + u * 2.5) * (0.05 + 0.06 * u), math.sin(ang0 + u * 2.5) * (0.05 + 0.06 * u), 0.85 + u * 0.42)
                       for u in np.linspace(0, 1, 12)]
                g.add_tube(rib, [0.018 * (1 - 0.5 * (i / 11)) for i in range(12)], 8, W, b_h, region=trim_reg)
            # Model skull directly in hand space: skull face toward -Y_hand (forward when arm raised forward!)
            sk = (0, -0.02, 1.32)
            g.add_sphere(sk, 0.13, W, b_h, rings=14, segs=20, scale=(1.05, 1.0, 1.12), region=R["bone"])
            # Jaw bone
            g.add_rounded_box((0, sk[1] - 0.09, sk[2] - 0.13), (0.16, 0.12, 0.08), 0.02, W, b_h, region=R["bone"])
            # Glowing fel-green eyes & nasal cavity
            for sx in (-1, 1):
                ex, ey, ez = sx * 0.052, sk[1] - 0.1, sk[2] + 0.01
                g.add_sphere((ex, ey, ez), 0.032, W, b_h, rings=8, segs=10, region=gem_reg)
            # Demon horns curving outward and up
            for sx in (-1, 1):
                h_pts = [(sx * 0.1, sk[1] + 0.02, sk[2] + 0.07), (sx * 0.22, sk[1] + 0.04, sk[2] + 0.16),
                         (sx * 0.3, sk[1] + 0.0, sk[2] + 0.3), (sx * 0.26, sk[1] - 0.04, sk[2] + 0.42)]
                g.add_tube(h_pts, [0.04, 0.032, 0.02, 0.004], 10, W, b_h, region=trim_reg)
            # Fel fire crown floating above skull
            g.add_torus((0, sk[1], sk[2] + 0.2), 0.16, 0.014, (0, 1, 0), W, b_h, segs_R=28, region=gem_reg)

        elif style == "druid_staff":
            # Living natural guardian staff: gnarled wooden branches cradling a glowing emerald life orb & golden leaves
            for k in range(3):
                a0 = k * 2 * math.pi / 3
                br = []
                for i in range(12):
                    u = i / 11
                    a = a0 + u * 1.2
                    r = 0.06 + 0.13 * math.sin(u * math.pi * 0.9)
                    br.append((math.cos(a) * r, math.sin(a) * r, 1.0 + u * 0.46))
                g.add_tube(br, [0.024 * (1 - 0.65 * (i / 11)) + 0.004 for i in range(12)], 10, W, b_h, region=shaft_reg)
            # Life orb in center of branch cradle
            g.add_sphere((0, 0, 1.32), 0.1, W, b_h, rings=14, segs=18, region=gem_reg)
            # Golden leaves around orb & along upper shaft
            for k in range(10):
                a = k * 2.4
                r = 0.16 if k < 6 else 0.06
                zl = 1.25 + (k % 6) * 0.05 if k < 6 else 0.7 + (k - 6) * 0.08
                x, y = math.cos(a) * r, math.sin(a) * r
                with g.push(mat_translate(x, y, zl) @ mat_rot_y(0.5) @ mat_rot_z(a)):
                    g.add_rounded_box((0.03, 0, 0), (0.09, 0.012, 0.04), 0.005, W, b_h, region=trim_reg)


def add_gorehowl_axe(g, rm: RiggedModel, R):
    """Gorehowl (Bloodhowl): massive two-handed orc battleaxe in right hand.
    Handle along hand local Z from -0.55 to +1.05; giant crescent axe blades in (X, Z) plane extending outward along +-X?"""
    b_r = rm.j("Hand_R")
    b_l = rm.j("Hand_L")
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)
    with g.push(jm):
        # Long hardwood haft along +Z
        g.add_tube([(0, 0, -0.58), (0, 0, 0.25), (0, 0, 1.12)], [0.038, 0.034, 0.04], 18, W, b_r, region=R["wood"])
        # Leather grip wrap & iron pommel spike
        for z_w in np.linspace(-0.2, 0.08, 8):
            g.add_torus((0, 0, z_w), 0.037, 0.008, (0, 0, 1), W, b_r, segs_R=14, segs_r=6, region=R["leather"])
        g.add_cyl_rel((0, 0, -0.72), (0, 0, -0.56), 0.005, 0.042, 8, W, b_r, R["dark_metal"])
        # Iron collar bands & bone skull ornament on neck of axe
        for z_c in (0.75, 1.02):
            g.add_torus((0, 0, z_c), 0.044, 0.012, (0, 0, 1), W, b_r, segs_R=20, region=R["dark_metal"])
        # Skull lashed onto haft at z=0.86 facing -Y_hand
        g.add_sphere((0, -0.055, 0.86), 0.068, W, b_r, rings=10, segs=14, scale=(0.9, 0.85, 1.1), region=R["bone"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.026, -0.108, 0.87), 0.015, W, b_r, rings=5, segs=8, region=R["dark_leather"])
            # Tusks flanking axe head
            t_pts = [(sx * 0.05, -0.02, 0.88), (sx * 0.09, -0.03, 1.0), (sx * 0.08, -0.02, 1.12)]
            g.add_tube(t_pts, [0.022, 0.014, 0.003], 8, W, b_r, region=R["bone"])

        # Iconic Gorehowl huge double-curved crescent blades (broad asymmetric cleavers) around z=1.08
        # Build in local (X, Z) plane extruded along Y thickness (rotate extruded plane by rot_x(pi/2))
        # In extrude, 2D outline (x, y2d) maps after rot_x(pi/2): local x->X, local y2d -> Z. Good!
        with g.push(mat_translate(0, 0, 0.78) @ mat_rot_x(math.pi / 2)):
            # One broad curved blade outline on +X side, mirrored on -X (Gorehowl signature jagged cleavers)
            blade2d = [
                (0.02, 0.02), (0.22, 0.05), (0.42, -0.02), (0.56, -0.1), (0.5, 0.06), (0.6, 0.1),
                (0.48, 0.22), (0.55, 0.3), (0.36, 0.38), (0.2, 0.42), (0.04, 0.4),
            ]
            for sgn in (1, -1):
                pts = [(x * sgn, y * 1.0) for x, y in blade2d]
                if sgn < 0:
                    pts = list(reversed(pts))  # keep CCW winding
                # Vertex color tinted crimson along edge via separate outer blood-red strip; base dark iron blade
                g.add_extruded(pts, 0.024, 0.01, W, b_r, region=R["axe_steel"])
                # Crimson-red sharpened edge accent along outer jagged points
                edge_pts = [(x * sgn * 1.01, (y + 0.005) * 1.01, 0.028) for x, y in [(0.56, -0.1), (0.5, 0.06), (0.6, 0.1), (0.48, 0.22), (0.55, 0.3), (0.36, 0.38)]]
                g.add_tube(edge_pts, [0.016, 0.015, 0.016, 0.015, 0.015, 0.012], 8, W, b_r, region=R["crimson_blade"])
        # Top spike crown
        g.add_cyl_rel((0, 0, 1.18), (0, 0, 1.42), 0.04, 0.004, 8, W, b_r, R["axe_steel"])


def add_warglaive(g, rm: RiggedModel, hand_name: str, R, mirror=1.0):
    """Azzinoth Warglaive: dark steel crescent warblade with glowing emerald rune channel and razor edge.
    Extends from z=-0.36 (rear fang) to z=+0.78 (main crescent tip), curving toward -Y_hand."""
    b_h = rm.j(hand_name)
    jm = rm.joint_frame(hand_name) @ mat_translate(0, -0.055, 0)
    with g.push(jm):
        # Grip along Z
        g.add_tube([(0, 0, -0.17), (0, 0, 0.17)], [0.024, 0.024], 14, W, b_h, region=R["dark_leather"])
        for zc in (-0.18, 0.18):
            g.add_torus((0, 0, zc), 0.052, 0.016, (0, 0, 1), W, b_h, segs_R=20, region=R["gold"])
        # Ornate knuckle-guard ring in YZ plane on outer side (-Y_hand)
        g.add_torus((0, -0.07, 0), 0.085, 0.016, (1, 0, 0), W, b_h, segs_R=24, region=R["gold"])
        g.add_sphere((0, -0.13, 0), 0.032, W, b_h, rings=8, segs=12, scale=(0.7, 1, 1), region=R["gem_crimson"])

        n_arc = 34
        secs_dark, secs_edge, secs_rune = [], [], []
        for i in range(n_arc + 1):
            u = i / n_arc
            # Crescent sweep from rear-bottom (a=-1.45) to high tip (a=+1.85)
            a = -1.45 + u * 3.3
            # Outer edge radius: generous belly in middle, sharp taper at tips
            belly = math.sin(math.pi * u) ** 0.72
            r_o = 0.27 + 0.19 * belly
            width = 0.025 + 0.145 * belly  # blade radial width
            # (Y, Z) polar with -Y outward bulge
            def yz(rad):
                return (-math.cos(a) * rad, math.sin(a) * rad * 1.12)
            y_in, z_in = yz(r_o - width)
            y_mid, z_mid = yz(r_o - width * 0.28)
            y_out, z_out = yz(r_o)
            t = 0.026 * belly + 0.004
            # Diamond cross-section for razor outer bevel
            secs_dark.append([(0, y_in, z_in), (t, y_mid, z_mid), (0, y_out, z_out), (-t, y_mid, z_mid)])
            # Bright sharpened outer bevel strip (last 30% of width)
            y_e, z_e = yz(r_o - width * 0.24)
            y_mo, z_mo = yz(r_o - width * 0.12)
            secs_edge.append([(0, y_e, z_e), (t * 0.72, y_mo, z_mo), (0, y_out, z_out), (-t * 0.72, y_mo, z_mo)])
            # Glowing emerald rune inlay along mid-rib (thin bright strip on outer faces)
            y_r0, z_r0 = yz(r_o - width * 0.5)
            y_r1, z_r1 = yz(r_o - width * 0.36)
            tr = t * 1.04 + 0.002
            secs_rune.append([(tr, y_r0, z_r0), (tr, y_r1, z_r1), (-tr, y_r1, z_r1), (-tr, y_r0, z_r0)])

        g.add_loft(secs_dark, W, b_h, region=R["warglaive_steel"], cap_start=True, cap_end=True)
        g.add_loft(secs_edge, W, b_h, region=R["plate_bright"], cap_start=False, cap_end=False)
        # Runes as discrete glowing segments along the blade so they read like inscriptions
        for k in range(2, n_arc - 2, 3):
            u0, u1 = k / n_arc, (k + 1.4) / n_arc
            a0 = -1.45 + u0 * 3.3
            a1 = -1.45 + u1 * 3.3
            for u_a in np.linspace(u0, u1, 3):
                a_a = -1.45 + u_a * 3.3
                belly = math.sin(math.pi * u_a) ** 0.72
                rr = 0.27 + 0.19 * belly - (0.025 + 0.145 * belly) * 0.43
                yy, zz = -math.cos(a_a) * rr, math.sin(a_a) * rr * 1.12
                t = (0.026 * belly + 0.004) * 1.12 + 0.002
                for sx in (-1, 1):
                    g.add_sphere((sx * t, yy, zz), 0.013, W, b_h, rings=5, segs=8, region=R["gem_arcane"])

        # Gold spine trim along inner concave arc + decorative spikes on spine
        sp_pts = []
        for i in range(n_arc + 1):
            u = i / n_arc
            a = -1.45 + u * 3.3
            belly = math.sin(math.pi * u) ** 0.72
            rr = 0.27 + 0.19 * belly - (0.025 + 0.145 * belly) + 0.006
            sp_pts.append((0, -math.cos(a) * rr, math.sin(a) * rr * 1.12))
        g.add_tube(sp_pts, 0.014, 10, W, b_h, region=R["gold"])
        for u_s in (0.24, 0.44, 0.64):
            a_s = -1.45 + u_s * 3.3
            belly = math.sin(math.pi * u_s) ** 0.72
            rr = 0.27 + 0.19 * belly - (0.025 + 0.145 * belly)
            y0, z0 = -math.cos(a_s) * rr, math.sin(a_s) * rr * 1.12
            y1, z1 = -math.cos(a_s) * (rr - 0.1), math.sin(a_s) * (rr - 0.1) * 1.12
            g.add_cyl_rel((0, y0, z0), (0, y1, z1), 0.022, 0.003, 8, W, b_h, R["dark_metal"])


def y_of(a, r):
    return -math.cos(a) * r


def add_doomhammer(g, rm: RiggedModel, R):
    """Doomhammer (毁灭之锤) in right hand: thick shaft along Z + iconic massive rectangular runed hammer head at z=+0.52."""
    b_r = rm.j("Hand_R")
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)
    with g.push(jm):
        # Haft from z=-0.42 to z=+0.55 (local Z)
        g.add_tube([(0, 0, -0.42), (0, 0, 0.5)], [0.03, 0.034], 16, W, b_r, region=R["wood"])
        for z_w in np.linspace(-0.16, 0.1, 8):
            g.add_torus((0, 0, z_w), 0.032, 0.008, (0, 0, 1), W, b_r, segs_R=16, segs_r=6, region=R["leather"])
        # Pommel spike & iron collar
        g.add_cyl_rel((0, 0, -0.5), (0, 0, -0.4), 0.004, 0.04, 8, W, b_r, R["plate"])
        g.add_torus((0, 0, 0.38), 0.04, 0.012, (0, 0, 1), W, b_r, segs_R=20, region=R["gold"])

        # Massive hammer head: width along X (across knuckles = +-0.22m), depth along Y (+-0.11m), height along Z (0.42..0.66)
        with g.push(mat_translate(0, 0, 0.54)):
            g.add_rounded_box((0, 0, 0), (0.44, 0.21, 0.24), 0.025, W, b_r, region=R["dark_metal"])
            # Ornate gold corner caps & end striking plates on +-X faces
            for sx in (-1, 1):
                g.add_rounded_box((sx * 0.225, 0, 0), (0.035, 0.23, 0.26), 0.012, W, b_r, region=R["gold"])
                g.add_rounded_box((sx * 0.242, 0, 0), (0.01, 0.19, 0.22), 0.004, W, b_r, region=R["plate"])
                # Square rune relief on side of hammer head (facing outer X for iconic silhouette)
                g.add_rounded_box((sx * 0.185, 0, 0), (0.02, 0.17, 0.2), 0.008, W, b_r, region=R["dark_metal"])
                # Glowing rune cross/bar pattern on metal face
                g.add_rounded_box((sx * 0.198, 0, 0), (0.008, 0.03, 0.14), 0.003, W, b_r, region=R["rune_blue"])
                g.add_rounded_box((sx * 0.198, 0, 0.02), (0.008, 0.11, 0.03), 0.003, W, b_r, region=R["rune_blue"])
            # Top and bottom gold reinforcement bands
            for zz in (-0.11, 0.11):
                g.add_rounded_box((0, 0, zz), (0.46, 0.23, 0.03), 0.008, W, b_r, region=R["gold"])


def add_totem_shield(g, rm: RiggedModel, R):
    """Storm Totem Shield (风暴图腾盾) on left forearm: broad wooden carved shield with lightning totem relief & iron rivets."""
    b_h = rm.j("Hand_L")
    b_f = rm.j("Forearm_L")
    jm = rm.joint_frame("Hand_L")
    wb = blend2(b_h, b_f, 0.45, 0.25)
    with g.push(jm):
        cx, cy = -0.125, 0.13
        # Kite/rounded hexagonal totem shield outline in (Z, Y)
        outline = [(0.0, 0.42), (0.2, 0.37), (0.28, 0.22), (0.28, -0.05), (0.18, -0.28), (0.0, -0.42),
                   (-0.18, -0.28), (-0.28, -0.05), (-0.28, 0.22), (-0.2, 0.37)]
        n_o = len(outline)
        def sx_at(z, y, d):
            return cx - d - 0.04 * max(0.0, 1.0 - ((y - cy) / 0.44) ** 2 * 0.5 - (z / 0.28) ** 2 * 0.5)
        # Outer UV mapped to storm shield face texture
        outer_c = g.add_vertex((sx_at(0, cy, 0.04), cy, 0), (-1, 0, 0), R["storm_shield"].map(0.5, 0.5), W, wb)
        inner_c = g.add_vertex((sx_at(0, cy, -0.005), cy, 0), (1, 0, 0), (0.5, 0.5), W, wb)
        oring, iring = [], []
        for z, y in outline:
            u = max(0.05, min(0.95, 0.5 + z / 0.56))
            v = max(0.05, min(0.95, 0.5 - (y - cy) / 0.88))
            tu, tv = R["storm_shield"].map(u, v)
            oring.append(g.add_vertex((sx_at(z, y, 0.035), y, z), (-1, 0, 0), (tu, tv), W, wb))
            iring.append(g.add_vertex((sx_at(z, y, 0.0), y, z), (1, 0, 0), (u, v), W, wb))
        for i in range(n_o):
            j = (i + 1) % n_o
            p_c = np.array((sx_at(0, cy, 0.04), cy, 0))
            pa = np.array((sx_at(outline[i][0], outline[i][1], 0.035), outline[i][1], outline[i][0]))
            pb = np.array((sx_at(outline[j][0], outline[j][1], 0.035), outline[j][1], outline[j][0]))
            if np.cross(pa - p_c, pb - p_c)[0] < 0:
                g.add_tri_idx(outer_c, oring[i], oring[j])
                g.add_tri_idx(inner_c, iring[j], iring[i])
            else:
                g.add_tri_idx(outer_c, oring[j], oring[i])
                g.add_tri_idx(inner_c, iring[i], iring[j])
        # Heavy bronze/iron rim & central totem face boss with lightning prongs
        rim_pts = [(sx_at(z, y, 0.016), y, z) for z, y in outline] + [(sx_at(outline[0][0], outline[0][1], 0.016), outline[0][1], outline[0][0])]
        g.add_tube(rim_pts, 0.024, 12, W, wb, region=R["plate"])
        for z, y in outline:
            g.add_sphere((sx_at(z * 0.85, y * 0.88 + cy * 0.12, 0.04), cy + (y - cy) * 0.86, z * 0.85), 0.016, W, wb,
                         rings=6, segs=8, region=R["gold"])
        # Central raised wooden/iron totem mask boss
        with g.push(mat_translate(sx_at(0, cy + 0.08, 0.035), cy + 0.08, 0) @ mat_rot_z(math.pi / 2)):
            g.add_revolve([(0.0, 0.06), (0.05, 0.05), (0.1, 0.02), (0.12, 0.0)], 8, W, wb, region=R["gold"])
        # 3 lightning bolts carved radiating from top totem crest (blue glowing crystal rods)
        for sx in (-0.12, 0.0, 0.12):
            p_a = (sx_at(sx, cy + 0.22, 0.04), cy + 0.2, sx)
            p_b = (sx_at(sx, cy + 0.36, 0.04) - 0.06, cy + 0.38, sx * 1.25)
            g.add_cyl_rel(p_a, p_b, 0.025, 0.006, 6, W, wb, R["crystal_blue"])


# ---------------------------------------------------------------------------
# Specialized armor helmets, pauldrons and cloth pieces per class
# ---------------------------------------------------------------------------

def add_robe_skirt(g, rm, spec: RigSpec, reg_main, reg_trim, length=0.85, hem_r=0.43, waist_r=0.235, pleats=12, jagged=0.0):
    """Tailored multi-layered caster robe with organic S-curve bell drape, deep folds, inner lining & front stole."""
    b_h = rm.j("Hips")
    b_tl, b_tr = rm.j("Thigh_L"), rm.j("Thigh_R")
    ty = spec.hip_y + 0.015
    nu, nv = 52, 22
    w_r = waist_r * 0.94

    def rp(u, v):
        a = u * 2 * math.pi
        # Graceful S-bell silhouette (hugs hips softly, flares fluidly toward ankle hem — never a stiff traffic cone!)
        flare_curve = smoothstep(0.0, 1.0, v) ** 0.85
        hip_hug = 0.018 * math.sin(v * math.pi)
        r = w_r + (hem_r - w_r) * flare_curve + hip_hug
        # Slight elliptical waist/hip cross-section transitioning into fuller circular skirt hem
        ell_z = 0.78 + 0.22 * v
        # Rich multi-harmonic natural drapery folds
        pl = (0.017 * math.sin(a * pleats) + 0.008 * math.cos(a * (pleats * 0.5) + 0.8)) * (0.12 + 0.88 * (v ** 1.1))
        # Subtle dynamic front pleat flare around +Z (a=pi/2)
        front_fold = 0.028 * (max(0.0, math.sin(a)) ** 4) * smoothstep(0.25, 1.0, v)
        rr = r + pl
        y = ty - v * length - jagged * (0.45 + 0.55 * math.sin(a * 7 + 1.0)) * (v ** 2.2)
        return (math.cos(a) * rr, y, math.sin(a) * (rr * ell_z + front_fold))

    def rw(u, v):
        a = u * 2 * math.pi
        x_lean = math.cos(a)
        wb = (b_tl, max(0.0, -x_lean)) if x_lean < 0 else (b_tr, max(0.0, x_lean))
        w_leg = v * 0.42 * abs(x_lean)
        return [(b_h, 1.0 - w_leg), (wb[0], w_leg)]

    g.add_surface(rp, None, nu, nv, W, lambda u, v, p: rw(u, v), region=reg_main)
    # Darkened inner robe lining so hem has real cloth thickness
    def rp_in(u, v):
        x, y, z = rp(u, v)
        return (x * 0.982, y + 0.003, z * 0.982)
    g.add_surface(rp_in, None, nu, nv // 2, np.array([0.78, 0.78, 0.82, 1.0], np.float32), lambda u, v, p: rw(u, v), region=reg_main)

    # Embroidered double-tiered border trim hugging bottom hem
    def hem_band(u, v):
        vv = 0.935 + v * 0.065
        x, y, z = rp(u, vv)
        return (x * 1.015, y + 0.002, z * 1.015)
    g.add_surface(hem_band, None, nu, 3, W, lambda u, v, p: rw(u, 0.96), region=reg_trim)

    # Layered front embroidered robe stole / apron sash hanging cleanly from waist
    def front_stole(u, v):
        uu = u * 2.0 - 1.0
        half_w = (0.095 + 0.055 * smoothstep(0.0, 1.0, v))
        x = uu * half_w
        y = ty - 0.02 - v * (length * 0.86)
        _, _, z_base = rp(0.25, min(0.95, v * 0.86))
        pleat = 0.006 * math.cos(uu * math.pi * 2.0) * v
        z = z_base + 0.018 + 0.012 * (1.0 - uu * uu) + pleat
        return (x, y, z)
    g.add_surface(front_stole, None, 12, 14, W, lambda u, v, p: b_h, region=reg_main)
    # Crisp gold stole side piping
    for sgn in (0.0, 1.0):
        s_pts = [front_stole(sgn, k / 12.0) for k in range(13)]
        g.add_tube(s_pts, [0.0065] * 13, 6, W, b_h, region=reg_trim)

    # Hanging braided waist sash cords with gold tassels at left/right hips
    for sx in (-1.0, 1.0):
        c_pts = [
            (sx * 0.085, ty - 0.02, w_r * 0.82),
            (sx * 0.115, ty - 0.16, w_r * 0.86 + 0.025),
            (sx * 0.132, ty - 0.34, w_r * 0.92 + 0.042),
        ]
        g.add_tube(c_pts, [0.010, 0.009, 0.007], 7, W, b_h, region=reg_trim)
        g.add_sphere(c_pts[-1], 0.015, W, b_h, rings=6, segs=8, scale=(0.85, 1.5, 0.85), region=reg_trim)


def add_simple_face_head(rm, spec, R, skin_reg, face_reg, eye_color=(255, 220, 120, 1), s=1.0, hair_reg=None, beard=False):
    """Refined stylized hero head relying on sculpted skull planes + hand-painted face texture + layered hair."""
    add_skull_head(rm, spec, skin_reg, face_reg, head_s=s, jaw_w=0.094 * s)
    g = rm.geo
    b = rm.j("Head")
    hy = spec.head_y
    brow_reg = hair_reg or R["dark_leather"]
    # Subtle sculpted 3D brow arch enhancing the painted eyebrows (no cartoon bug-eyed balls!)
    for sx in (-1, 1):
        brow = [
            (sx * 0.016 * s, hy + 0.041 * s, 0.113 * s),
            (sx * 0.045 * s, hy + 0.048 * s, 0.114 * s),
            (sx * 0.072 * s, hy + 0.039 * s, 0.097 * s),
        ]
        g.add_tube(brow, [0.0042 * s, 0.0046 * s, 0.0022 * s], 7, W, b, region=brow_reg)
    if hair_reg:
        # Smooth contoured crown hair volume sitting cleanly above hairline
        g.add_revolve([(0.120 * s, 0.0), (0.126 * s, 0.032 * s), (0.116 * s, 0.068 * s),
                       (0.088 * s, 0.098 * s), (0.044 * s, 0.114 * s), (0.0, 0.120 * s)],
                      28, W, b, region=hair_reg, center=(0, hy + 0.086 * s, -0.016 * s), scale_xz=(1.01, 1.08))
        # Flowing layered hair strands on back and behind ears (never cutting across face)
        for k in range(20):
            u = k / 19.0
            ang = math.pi * 0.94 + u * math.pi * 1.12
            rx = math.cos(ang) * 0.116 * s
            rz = math.sin(ang) * 0.120 * s
            wave_p = math.sin(k * 1.7) * 0.008 * s
            pts = [
                (rx * (1.0 + 0.24 * t) + wave_p * t,
                 hy + 0.102 * s - t * 0.31 * s,
                 min(0.022 * s, rz * (1.0 + 0.24 * t)) - 0.024 * t * s)
                for t in np.linspace(0, 1, 10)
            ]
            g.add_tube(pts, [0.021 * s * (1.0 - 0.58 * (i / 9.0)) for i in range(10)], 8, W, b, region=hair_reg)
        # Soft parted temple locks framing cheeks gracefully (sits beside eyes/cheekbones)
        for sx in (-1, 1):
            for k in range(3):
                off = k * 0.013 * s
                pts = [
                    (sx * (0.016 * s + off * 0.4), hy + 0.132 * s, 0.096 * s),
                    (sx * (0.068 * s + off), hy + 0.110 * s, 0.094 * s),
                    (sx * (0.104 * s + off * 0.5), hy + 0.055 * s, 0.062 * s),
                    (sx * (0.112 * s + off * 0.3), hy - 0.055 * s - k * 0.025 * s, 0.026 * s),
                ]
                g.add_tube(pts, [0.011 * s, 0.013 * s, 0.012 * s, 0.006 * s], 8, W, b, region=hair_reg)
    if beard:
        # Sculpted tapered noble wizard/druid beard hugging jawline seamlessly + integrated mustache
        b_reg = hair_reg or (R["white_hair"] if "white_hair" in R else R["hair"])
        for k in range(7):
            frac = (k - 3) / 3.0  # -1..1
            off = frac * 0.068 * s
            len_f = 1.0 - 0.32 * abs(frac)
            pts = [
                (off, hy - 0.072 * s, (0.096 - 0.028 * abs(frac)) * s),
                (off * 0.92, hy - (0.145 * len_f) * s, (0.112 - 0.020 * abs(frac)) * s),
                (off * 0.62, hy - (0.245 * len_f) * s, (0.104 - 0.015 * abs(frac)) * s),
                (off * 0.25, hy - (0.335 * len_f) * s, 0.086 * s),
            ]
            w_scale = 1.0 - 0.25 * abs(frac)
            g.add_tube(pts, [0.021 * s * w_scale, 0.022 * s * w_scale, 0.015 * s * w_scale, 0.0045 * s], 9, W, b, region=b_reg)
        # Sculpted swept mustache
        for sx in (-1, 1):
            mp = [
                (0, hy - 0.044 * s, 0.116 * s),
                (sx * 0.034 * s, hy - 0.050 * s, 0.112 * s),
                (sx * 0.066 * s, hy - 0.072 * s, 0.094 * s),
            ]
            g.add_tube(mp, [0.010 * s, 0.0105 * s, 0.0045 * s], 8, W, b, region=b_reg)


def add_hood_shell(g, rm, spec, reg_cloth, reg_trim, hood_h=0.2, open_half_angle=0.95, back_z=-0.025, point_back=0.0):
    b = rm.j("Head")
    hy = spec.head_y
    arc = 2 * math.pi - 2 * open_half_angle
    start_a = math.pi / 2 + open_half_angle
    prof = [
        (0.174, -0.185), (0.156, -0.125), (0.134, -0.055), (0.132, 0.035),
        (0.140, 0.105), (0.112, hood_h - 0.035), (0.052, hood_h - 0.010), (0.0, hood_h + 0.008),
    ]
    g.add_revolve(prof, 30, W, b, region=reg_cloth, center=(0, hy - 0.008, back_z),
                  scale_xz=(1.04, 1.14), start_angle=start_a, arc=arc)
    if point_back > 0:
        tail = [(0, hy + hood_h - 0.025, back_z), (0, hy + hood_h + 0.028, back_z - 0.075),
                (0, hy + hood_h - 0.035, back_z - point_back * 0.72), (0, hy + hood_h - 0.145, back_z - point_back)]
        g.add_tube(tail, [0.058, 0.048, 0.028, 0.006], 12, W, b, region=reg_cloth)
    for sgn in (-1, 1):
        ang = start_a if sgn > 0 else (start_a + arc)
        edge = [(math.cos(ang) * r * 1.04, hy - 0.008 + y, back_z + math.sin(ang) * r * 1.14) for r, y in prof]
        g.add_tube(edge, 0.0085, 8, W, b, region=reg_trim)


def add_wizard_hat(rm, spec, R, hat_reg, band_reg, gem_reg):
    """Refined sculpted archmage wizard hat with gracefully curved wide brim, gold piping & organic bent spire."""
    g = rm.geo
    b = rm.j("Head")
    hy = spec.head_y
    # Wide gracefully waved brim (slight droop in front/back, lift on sides)
    def brim_p(u, v):
        a = u * 2 * math.pi
        r = 0.148 + v * 0.215
        wave = 0.022 * math.cos(a * 2) * v - 0.014 * math.sin(a) * v
        y = hy + 0.088 + 0.024 * (v ** 1.8) + wave
        return (math.cos(a) * r * 1.04, y, math.sin(a) * r * 1.12)
    g.add_surface(brim_p, None, 44, 5, W, b, region=hat_reg)
    # Crisp gold embroidered piping along outer brim edge
    brim_rim = [brim_p(k / 40.0, 1.0) for k in range(41)]
    g.add_tube(brim_rim, [0.0075] * 41, 7, W, b, region=band_reg)

    # Organic gently creased conical bent wizard spire
    n_y, n_s = 20, 32
    secs = []
    for i in range(n_y + 1):
        t = i / n_y
        y = hy + 0.088 + t * 0.45
        crease = 1.0 - 0.06 * math.exp(-((t - 0.45) ** 2) / 0.015)
        r = (0.162 * ((1.0 - t) ** 1.12) + 0.005) * crease
        cx = 0.065 * math.sin(t * math.pi * 0.92)
        cz = -0.155 * (t ** 2.1)
        ring = [(cx + math.cos(2 * math.pi * k / n_s) * r, y, cz + math.sin(2 * math.pi * k / n_s) * r * 1.06) for k in range(n_s)]
        secs.append(ring)
    g.add_loft(secs, W, b, region=hat_reg)
    # Ornate gold hat band + faceted arcane brooch
    g.add_revolve([(0.164, -0.008), (0.166, 0.028), (0.160, 0.064)], 32, W, b, region=band_reg, center=(0, hy + 0.090, 0), scale_xz=(1.0, 1.06))
    g.add_torus((0, hy + 0.124, 0.168), 0.028, 0.006, (0, 0, 1), W, b, segs_R=20, region=band_reg)
    g.add_sphere((0, hy + 0.124, 0.172), 0.022, W, b, rings=8, segs=12, scale=(0.95, 1.25, 0.55), region=gem_reg)


# ---------------------------------------------------------------------------
# Class-specific Attack & Idle pose customization
# ---------------------------------------------------------------------------

def _staff_idle(t, dur, style="staff"):
    base = _idle_pose(t, dur, "sword")[0]
    s = math.sin(2 * math.pi * t / dur)
    # Noble, poised arcane caster stance: right hand holds staff upright forward-right;
    # left arm hangs gracefully relaxed forward-outward with poised channeling hand (no awkward belly fold!).
    base.update({
        "Hips": (0, -0.10 + s * 0.015, 0),
        "Spine": (0.015 + s * 0.015, 0.06, 0), "Chest": (0.015, 0.04 + s * 0.025, 0),
        "Head": (0.02, -0.04 + s * 0.04, 0),
        "Clavicle_L": (0, -0.06, 0.02), "Clavicle_R": (0, 0.06, -0.02),
        "Arm_R": (-0.42 + s * 0.025, -0.12, -0.14), "Forearm_R": (-0.64, 0, 0), "Hand_R": (0.06, 0, 0),
        "Arm_L": (-0.20 - s * 0.035, 0.08, 0.22), "Forearm_L": (-0.46 + s * 0.04, 0.12, 0.06), "Hand_L": (-0.12, 0.10, 0),
        "Thigh_L": (-0.12, 0.12, -0.075), "Thigh_R": (0.09, -0.12, 0.075),
        "Shin_L": (0.14, 0, 0), "Shin_R": (0.11, 0, 0),
        "Foot_L": (-0.04, 0.06, 0.065), "Foot_R": (-0.04, -0.06, -0.065),
        "Cape_1": (0.07 + s * 0.02, 0, 0),
    })
    return base, (0, -0.012 + s * 0.010, 0)


def _staff_attack(t, dur):
    """Mage/warlock/druid/priest spellcast attack: channel -> thrust staff forward & left palm strike -> recover."""
    keys = [
        (0.0, {
            "Hips": (0, -0.18, 0), "Spine": (0.04, -0.14, 0), "Chest": (0.04, -0.14, 0), "Head": (0, 0.28, 0),
            "Arm_R": (-0.55, -0.1, -0.15), "Forearm_R": (-0.7, 0, 0), "Hand_R": (0.0, 0, 0),
            "Arm_L": (-0.75, 0.3, 0.18), "Forearm_L": (-1.2, 0.2, 0),
            "Thigh_L": (-0.2, 0.12, 0.03), "Thigh_R": (0.12, -0.1, -0.03), "Shin_L": (0.25, 0, 0), "Shin_R": (0.14, 0, 0),
        }),
        (0.38, {  # draw back staff with right, raise left hand gathering power
            "Hips": (0, -0.4, 0), "Spine": (-0.1, -0.3, 0), "Chest": (-0.08, -0.3, 0), "Head": (-0.12, 0.45, 0),
            "Arm_R": (-0.9, -0.35, -0.2), "Forearm_R": (-1.5, 0, 0), "Hand_R": (-0.3, 0, 0),
            "Arm_L": (-2.0, 0.2, 0.3), "Forearm_L": (-1.2, 0, 0),
            "Thigh_L": (-0.32, 0.12, 0.04), "Thigh_R": (0.22, -0.12, -0.04), "Shin_L": (0.4, 0, 0), "Shin_R": (0.24, 0, 0),
            "Cape_1": (-0.08, 0, 0),
        }),
        (0.54, {  # release! Left palm shoots forward, right staff thrusts level
            "Hips": (0.08, 0.3, 0), "Spine": (0.14, 0.28, 0), "Chest": (0.1, 0.24, 0), "Head": (0.04, -0.35, 0),
            "Arm_R": (-1.38, 0.15, -0.05), "Forearm_R": (-0.12, 0, 0), "Hand_R": (0.05, 0, 0),
            "Arm_L": (-1.52, 0.05, -0.08), "Forearm_L": (-0.1, 0, 0), "Hand_L": (0.0, 0, 0),
            "Thigh_L": (-0.42, 0.12, 0.04), "Thigh_R": (0.26, -0.12, -0.04), "Shin_L": (0.48, 0, 0), "Shin_R": (0.28, 0, 0),
            "Cape_1": (0.28, 0, 0),
        }),
        (0.75, None),
        (1.0, None),
    ]
    keys[3] = (0.75, keys[2][1])
    keys[4] = (1.0, keys[0][1])
    return sample_keys(keys, t / dur)


def _two_handed_axe_idle(t, dur):
    # Warrior gripping heavy axe with both hands in a wide, grounded heroic battle stance
    s = math.sin(2 * math.pi * t / dur)
    rot = {
        "Hips": (0, -0.24 + s * 0.025, 0), "Spine": (0.10, -0.10, 0), "Chest": (0.05, -0.08, 0), "Head": (0.01, 0.20, 0),
        "Arm_R": (-0.75 + s * 0.04, -0.2, -0.25), "Forearm_R": (-1.05, 0.3, 0), "Hand_R": (0.0, 0, 0.35),
        "Arm_L": (-0.85 + s * 0.04, 0.35, 0.1), "Forearm_L": (-1.3, -0.4, 0), "Hand_L": (-0.2, 0, -0.3),
        "Clavicle_R": (0, 0.12, -0.04), "Clavicle_L": (0, -0.12, 0.04),
        "Thigh_L": (-0.24, 0.16, -0.115), "Thigh_R": (0.14, -0.16, 0.115),
        "Shin_L": (0.28, 0, 0), "Shin_R": (0.16, 0, 0),
        "Foot_L": (-0.06, 0.06, 0.105), "Foot_R": (-0.06, -0.06, -0.105),
        "Cape_1": (0.10, 0, 0), "Cape_2": (0.08, 0, 0), "Cape_3": (0.05, 0, 0),
    }
    return rot, (0, -0.032 + s * 0.012, 0)


def _two_handed_axe_attack(t, dur):
    """Heavy overhead cleave using both arms -> huge slam."""
    windup = {
        "Hips": (-0.08, -0.36, 0), "Spine": (-0.22, -0.32, 0), "Chest": (-0.16, -0.32, 0), "Head": (-0.15, 0.35, 0),
        "Arm_R": (-2.65, -0.15, -0.15), "Forearm_R": (-0.65, 0, 0), "Hand_R": (0.2, 0, 0.3),
        "Arm_L": (-2.45, 0.35, 0.15), "Forearm_L": (-0.85, 0, 0), "Hand_L": (0.2, 0, -0.3),
        "Thigh_L": (-0.22, 0, 0.06), "Thigh_R": (0.18, 0, -0.06), "Shin_L": (0.3, 0, 0), "Shin_R": (0.2, 0, 0),
        "Cape_1": (-0.15, 0, 0),
    }
    strike = {
        "Hips": (0.18, 0.3, 0), "Spine": (0.45, 0.26, 0), "Chest": (0.28, 0.24, 0), "Head": (0.18, -0.3, 0),
        "Arm_R": (-1.15, 0.25, -0.05), "Forearm_R": (-0.15, 0, 0), "Hand_R": (0.6, 0, 0),
        "Arm_L": (-1.05, -0.15, 0.05), "Forearm_L": (-0.25, 0, 0), "Hand_L": (0.5, 0, 0),
        "Thigh_L": (-0.58, 0.12, 0.06), "Thigh_R": (0.32, -0.12, -0.06),
        "Shin_L": (0.65, 0, 0), "Shin_R": (0.36, 0, 0),
        "Cape_1": (0.38, 0, 0), "Cape_2": (0.24, 0, 0), "Cape_3": (0.18, 0, 0),
    }
    idle = _two_handed_axe_idle(0, 1)[0]
    p = t / dur
    if p < 0.36:
        out = pose_lerp(idle, windup, p / 0.36)
    elif p < 0.5:
        out = pose_lerp(windup, strike, ((p - 0.36) / 0.14) ** 0.75)
    elif p < 0.68:
        out = strike
    else:
        out = pose_lerp(strike, idle, (p - 0.68) / 0.32)
    out["__root_offset__"] = (0, -0.06 if p >= 0.5 and p < 0.68 else 0, 0)
    return out


def _dual_wield_idle(t, dur):
    s = math.sin(2 * math.pi * t / dur)
    rot = {
        "Hips": (0, -0.22 + s * 0.025, 0), "Spine": (0.12, -0.06, 0), "Chest": (0.05, -0.06, 0),
        "Neck": (-0.04, 0, 0), "Head": (-0.06, 0.18, 0),
        "Arm_L": (-0.56 + s * 0.04, 0.12, -0.26), "Forearm_L": (-0.98, -0.20, 0), "Hand_L": (-0.18, 0, 0),
        "Arm_R": (-0.56 - s * 0.04, -0.12, 0.26), "Forearm_R": (-0.98, 0.20, 0), "Hand_R": (-0.18, 0, 0),
        "Thigh_L": (-0.24, 0.18, -0.105), "Thigh_R": (0.14, -0.18, 0.105),
        "Shin_L": (0.30, 0, 0), "Shin_R": (0.18, 0, 0),
        "Foot_L": (-0.06, -0.12, 0.095), "Foot_R": (-0.08, 0.12, -0.095),
    }
    return rot, (0, -0.045 + s * 0.012, 0)


def _dual_wield_attack(t, dur):
    """Alternating rapid X-cross slash with both warglaives."""
    l_slash = {
        "Hips": (0.05, 0.35, 0), "Spine": (0.2, 0.38, 0), "Chest": (0.12, 0.3, 0), "Head": (0, -0.35, 0),
        "Arm_L": (-1.25, -0.65, -0.35), "Forearm_L": (-0.35, 0, 0), "Hand_L": (0.3, 0.4, 0),
        "Arm_R": (-0.5, -0.2, -0.25), "Forearm_R": (-1.1, 0, 0), "Hand_R": (-0.2, 0, 0),
        "Thigh_L": (-0.4, 0.15, 0.04), "Thigh_R": (0.22, -0.15, -0.04), "Shin_L": (0.45, 0, 0), "Shin_R": (0.22, 0, 0),
    }
    r_slash = {
        "Hips": (0.05, -0.35, 0), "Spine": (0.2, -0.38, 0), "Chest": (0.12, -0.3, 0), "Head": (0, 0.35, 0),
        "Arm_L": (-0.5, 0.2, 0.25), "Forearm_L": (-1.1, 0, 0), "Hand_L": (-0.2, 0, 0),
        "Arm_R": (-1.25, 0.65, 0.35), "Forearm_R": (-0.35, 0, 0), "Hand_R": (0.3, -0.4, 0),
        "Thigh_L": (-0.22, 0.15, 0.04), "Thigh_R": (0.4, -0.15, -0.04), "Shin_L": (0.22, 0, 0), "Shin_R": (0.45, 0, 0),
    }
    cross_fin = {
        "Hips": (0.1, 0, 0), "Spine": (0.22, 0, 0), "Chest": (0.14, 0, 0), "Head": (0.05, 0, 0),
        "Arm_L": (-1.45, -0.75, -0.3), "Forearm_L": (-0.25, 0, 0), "Hand_L": (0.2, 0.5, 0),
        "Arm_R": (-1.45, 0.75, 0.3), "Forearm_R": (-0.25, 0, 0), "Hand_R": (0.2, -0.5, 0),
        "Thigh_L": (-0.35, 0.15, 0.05), "Thigh_R": (0.25, -0.15, -0.05), "Shin_L": (0.4, 0, 0), "Shin_R": (0.28, 0, 0),
    }
    idle = _dual_wield_idle(0, 1)[0]
    p = t / dur
    if p < 0.18:
        out = pose_lerp(idle, l_slash, p / 0.18)
    elif p < 0.36:
        out = pose_lerp(l_slash, r_slash, (p - 0.18) / 0.18)
    elif p < 0.54:
        out = pose_lerp(r_slash, cross_fin, (p - 0.36) / 0.18)
    elif p < 0.72:
        out = cross_fin
    else:
        out = pose_lerp(cross_fin, idle, (p - 0.72) / 0.28)
    return out


def _mat_to_euler(m):
    rx = math.asin(max(-1.0, min(1.0, -float(m[1, 2]))))
    ry = math.atan2(float(m[0, 2]), float(m[2, 2]))
    rz = math.atan2(float(m[1, 0]), float(m[1, 1]))
    return np.array([rx, ry, rz], dtype=np.float64)


def solve_two_hand_grip_ik(rm):
    """Two-handed battleaxe grip in Chest frame:
    Right palm holds lower haft near right hip, left palm holds upper haft in front of left chest.
    Both palms lie exactly on the haft axis and both wrists align local +Z with the haft direction.
    Blade broad face (normal = Hand_R local Y) faces forward (+Z world-ish)."""
    n_j = len(rm.joint_names)
    i_chest = rm.j("Chest")
    i_ar, i_fr, i_hr = rm.j("Arm_R"), rm.j("Forearm_R"), rm.j("Hand_R")
    i_al, i_fl, i_hl = rm.j("Arm_L"), rm.j("Forearm_L"), rm.j("Hand_L")
    p_palm_local = np.array([0.0, -0.055, 0.0])
    # Weapon frame offset inside add_gorehowl_axe was mat_translate(0, -0.06, 0), so haft axis is at Hand_R local (0, -0.06, z)
    # Desired grip positions relative to Chest rest frame (chest rest origin is at ~(0, 1.4, 0)):
    # Chest local axes: +X character right, +Y up, +Z forward. Right palm at lower-right-front, left palm up-left-front.
    p_r_chest = np.array([0.19, -0.13, 0.31])
    p_l_chest = np.array([-0.09, 0.21, 0.35])
    # World-ish blade face normal reference in chest local: +Z forward (slightly tilted)
    blade_normal_chest = np.array([0.25, 0.0, 1.0])
    blade_normal_chest /= np.linalg.norm(blade_normal_chest)

    def fk(clip, fi):
        loc = []
        for j in range(n_j):
            t = clip["trans"][rm.joint_names[j]][fi]
            q = clip["rot"][rm.joint_names[j]][fi]
            loc.append(trs_matrix(t, q))
        glob = [None] * n_j
        for j in range(n_j):
            par = rm.parents[j]
            glob[j] = loc[j] if par < 0 else glob[par] @ loc[j]
        return glob

    for cname, clip in rm.clips.items():
        if cname == "Dead":
            continue
        n_f = len(clip["times"])
        prev_er = prev_el = None
        for fi in range(n_f):
            glob = fk(clip, fi)
            M_chest = glob[i_chest]
            # Compute unconstrained right-hand palm position first so left hand grips relative to ACTUAL right hand position
            P_r_des = M_chest[:3, :3] @ p_r_chest + M_chest[:3, 3]
            # Clamp P_r_des to reachable sphere around right shoulder (arm length ~0.56m)
            sh_r_pos = glob[i_ar][:3, 3]
            v_r = P_r_des - sh_r_pos
            nr = float(np.linalg.norm(v_r))
            if nr > 0.52:
                P_r_des = sh_r_pos + v_r * (0.52 / nr)
            P_r = P_r_des
            shaft_dir = (M_chest[:3, :3] @ ((p_l_chest - p_r_chest) / np.linalg.norm(p_l_chest - p_r_chest)))
            shaft_dir /= max(1e-9, float(np.linalg.norm(shaft_dir)))
            P_l = P_r + shaft_dir * 0.40

            # Solve position IK for Arm_R + Forearm_R to put right palm at P_r
            for side_idx, (ia, ifo, ih, P_goal) in enumerate(((i_ar, i_fr, i_hr, P_r), (i_al, i_fl, i_hl, P_l))):
                an, fn = rm.joint_names[ia], rm.joint_names[ifo]
                e_a = _mat_to_euler(quat_to_mat(clip["rot"][an][fi]))
                e_f = _mat_to_euler(quat_to_mat(clip["rot"][fn][fi]))

                def apply_pos(ea, ef):
                    clip["rot"][an][fi] = quat_from_euler(float(ea[0]), float(ea[1]), float(ea[2])).astype(np.float32)
                    clip["rot"][fn][fi] = quat_from_euler(float(ef[0]), float(ef[1]), float(ef[2])).astype(np.float32)

                eps = 1e-4
                for _ in range(45):
                    apply_pos(e_a, e_f)
                    g0 = fk(clip, fi)
                    palm0 = g0[ih][:3, :3] @ p_palm_local + g0[ih][:3, 3]
                    # Constrain palm perpendicular to shaft line AND along shaft span toward goal
                    r_full = palm0 - P_goal
                    # For left hand (index 1), allow free sliding along haft: penalize only perpendicular offset from shaft line
                    if side_idx == 1:
                        r0 = r_full - np.dot(r_full, shaft_dir) * shaft_dir
                    else:
                        r0 = r_full
                    if float(np.linalg.norm(r0)) < 0.0012:
                        break
                    J = np.zeros((3, 6))
                    for k in range(6):
                        ea, ef = e_a.copy(), e_f.copy()
                        if k < 3:
                            ea[k] += eps
                        else:
                            ef[k - 3] += eps
                        apply_pos(ea, ef)
                        gk = fk(clip, fi)
                        pk = gk[ih][:3, :3] @ p_palm_local + gk[ih][:3, 3]
                        J[:, k] = (pk - palm0) / eps
                    JTJ = J.T @ J + np.eye(6) * 0.012
                    step = np.clip(-np.linalg.solve(JTJ, J.T @ r0), -0.22, 0.22)
                    e_a += step[:3]
                    e_f += step[3:]
                apply_pos(e_a, e_f)

            # Set wrist orientations so palm center lands on shaft line and Hand +Z aligns with shaft_dir
            for side_idx, (ifo, ih, P_goal) in enumerate(((i_fr, i_hr, P_r), (i_fl, i_hl, P_l))):
                if ih == i_hl:
                    # Refresh Hand_R orientation and shaft direction from actual Hand_R before solving left wrist
                    g_hr = fk(clip, fi)
                    Mhr_now = g_hr[i_hr]
                    pr_now = (Mhr_now @ np.array([0.0, -0.055, 0.0, 1.0]))[:3]
                    pl_now = (g_hr[i_hl] @ np.array([0.0, -0.055, 0.0, 1.0]))[:3]
                    shaft_dir_now = Mhr_now[:3, 2] / max(1e-9, float(np.linalg.norm(Mhr_now[:3, 2])))
                else:
                    shaft_dir_now = shaft_dir
                fn = rm.joint_names[ifo]
                glob = fk(clip, fi)
                M_f = glob[ifo]
                R_f = M_f[:3, :3]
                z_des = shaft_dir_now
                # Blade face normal in world (from chest frame) for right hand -> maps Hand_R local Y (normal of axe blade)
                # Hand_R local Y points out of palm/back-of-hand; map local Y along -blade_normal so broad face points forward (+Z):
                if ih == i_hr:
                    n_world = (M_chest[:3, :3] @ blade_normal_chest)
                    # In Hand_R space: +X is across fingers, +Y points along shaft? Check add_hand: fingers curl around Z, palm extends -Y.
                    # Local +Y points toward thumb/index top -> along haft direction toward axe head? Grip axis = Z (fingers spaced along Z!).
                    # Indeed in add_hand: finger k sits at z_k along Z, and palm curls around Z axis! So grip axis = local Z, thumb side = +Z or +Y.
                    # Use Y_axis = component of n_world perpendicular to shaft_dir to set blade broad face normal cleanly:
                    y_des = n_world - np.dot(n_world, z_des) * z_des
                else:
                    y_des = (-n_world) - np.dot((-n_world), z_des) * z_des
                y_des /= max(1e-9, float(np.linalg.norm(y_des)))
                # Make orthonormal basis (X, Y, Z): since palm center offset is -Y, local Y pointing along blade normal shifts palm by -0.055 along Y!
                # To keep palm center ON shaft line, account for local Y offset: actual joint origin = P_goal + 0.055 * y_axis_local_in_world.
                # But wrist rotation only affects orientation around wrist; our position IK put PALM center at P_goal, so keep R_f's palm-offset direction!
                # Therefore keep Hand orientation close to R_f (so palm offset vector direction stays consistent) and just align its +Z toward shaft_dir:
                cur_M_h = glob[ih]
                R_h_cur = cur_M_h[:3, :3]
                # Palm offset direction in world from current wrist orientation: w_off = R_h_cur @ (-Y) = -R_h_cur[:,1]
                w_off_dir = -R_h_cur[:, 1]
                # Desired basis: local Y = -w_off_dir_proj (keep palm facing same way as solved wrist), local Z = shaft_dir
                # Re-project: local Y must be perpendicular to local Z. Use current palm-facing direction (normal to palm = local X? check add_hand palm):
                # Simplest: build basis from z_des and a reference perpendicular vector r_ref from R_h_cur:
                y_ref = R_h_cur[:, 1]
                y_b = y_ref - np.dot(y_ref, z_des) * z_des
                if np.linalg.norm(y_b) < 1e-5:
                    y_b = np.array([0.0, 1.0, 0.0]) - shaft_dir[1] * z_des
                y_b /= np.linalg.norm(y_b)
                x_b = np.cross(y_b, z_des)
                R_des = np.column_stack([x_b, y_b, z_des])
                e_h = _mat_to_euler(R_f.T @ R_des)
                prev = prev_er if ih == i_hr else prev_el
                if prev is not None:
                    for d in range(3):
                        while e_h[d] - prev[d] > math.pi:
                            e_h[d] -= 2 * math.pi
                        while e_h[d] - prev[d] < -math.pi:
                            e_h[d] += 2 * math.pi
                e_h = np.clip(e_h, -1.45, 1.45)
                if ih == i_hr:
                    prev_er = e_h
                else:
                    prev_el = e_h
                clip["rot"][rm.joint_names[ih]][fi] = quat_from_euler(float(e_h[0]), float(e_h[1]), float(e_h[2])).astype(np.float32)
            # Refresh glob after Hand_R update before Hand_L
            glob = fk(clip, fi)

        for jn in ("Arm_R", "Forearm_R", "Hand_R", "Arm_L", "Forearm_L", "Hand_L"):
            clip["rot"][jn][-1] = clip["rot"][jn][0]


def _record_weapon(rm, build_fn):
    v0 = len(rm.geo.pos)
    build_fn()
    if not hasattr(rm, "weapon_ranges"):
        rm.weapon_ranges = []
    rm.weapon_ranges.append((v0, len(rm.geo.pos)))


def finalize_class_clips(rm, spec, anim_style):
    if anim_style == "staff":
        rm.add_clip("Idle", 2.5, 20, lambda t: _staff_idle(t, 2.5))
        rm.add_clip("Move", 0.85, 30, lambda t: _move_pose(t, 0.85, "sword"))
        rm.add_clip("Attack", 1.05, 30, lambda t: _staff_attack(t, 1.05))
        rm.add_clip("Cast", 1.35, 30, lambda t: _class_cast(t, 1.35))
    elif anim_style == "two_hand_axe":
        rm.add_clip("Idle", 2.6, 20, lambda t: _two_handed_axe_idle(t, 2.6))
        rm.add_clip("Move", 0.9, 30, lambda t: _move_pose(t, 0.9, "sword"))
        rm.add_clip("Attack", 1.15, 30, lambda t: _two_handed_axe_attack(t, 1.15))
        rm.add_clip("Cast", 1.3, 30, lambda t: _class_cast(t, 1.3))
    elif anim_style == "dual_wield":
        rm.add_clip("Idle", 2.0, 20, lambda t: _dual_wield_idle(t, 2.0))
        rm.add_clip("Move", 0.72, 30, lambda t: _move_pose(t, 0.72, "sword"))
        rm.add_clip("Attack", 0.85, 30, lambda t: _dual_wield_attack(t, 0.85))
        rm.add_clip("Cast", 1.2, 30, lambda t: _class_cast(t, 1.2))
    else:  # sword_shield / hammer_shield
        rm.add_clip("Idle", 2.4, 20, lambda t: _idle_pose(t, 2.4, "sword"))
        rm.add_clip("Move", 0.82, 30, lambda t: _move_pose(t, 0.82, "sword"))
        rm.add_clip("Attack", 0.95, 30, lambda t: _attack_pose_default(t, 0.95))
        rm.add_clip("Cast", 1.25, 30, lambda t: _class_cast(t, 1.25))

    rm.add_clip("Dead", 1.1, 30, lambda t: _dead_pose(t, 1.1, "sword"))
    if anim_style == "two_hand_axe":
        # Two-hand haft grip for Idle/Move; Attack/Cast keep powerful single-arm cleave choreography without arm-stretch IK artifacts
        saved = {k: rm.clips[k] for k in ("Attack", "Cast")}
        for k in ("Attack", "Cast"):
            del rm.clips[k]
        solve_two_hand_grip_ik(rm)
        rm.clips.update(saved)
    ground_clamp_clip(rm, "Idle", 0.01)
    ground_clamp_clip(rm, "Move", 0.005)
    ground_clamp_clip(rm, "Attack", 0.012)
    ground_clamp_clip(rm, "Dead", 0.018)
    from generate_locomotion_clips import add_locomotion_clips
    add_locomotion_clips(rm)


def _class_cast(t, dur):
    """Shared cast pose with arms opened outward so hands and weapons clear the head."""
    res = _cast_pose(t, dur, "sword")
    rot = dict(res[0] if isinstance(res, tuple) else res)
    w = math.sin(math.pi * max(0.0, min(1.0, t / dur)))
    for joint, side in (("Arm_L", -1.0), ("Arm_R", 1.0)):
        x, y, z = rot.get(joint, (0, 0, 0))
        rot[joint] = (x * (1 - 0.28 * w), y, z + side * 0.28 * w)
    return (rot, *res[1:]) if isinstance(res, tuple) else rot


def _attack_pose_default(t, dur):
    from hd_models import _attack_pose
    return _attack_pose(t, dur, "sword")


# ---------------------------------------------------------------------------
# 8 Class Character Builders
# ---------------------------------------------------------------------------

def build_mage():
    rm = RiggedModel("mage")
    atlas = Atlas(rows=6, seed=1101)
    fill_patches(atlas, {
        "steel": (196, 210, 232), "gold": (244, 200, 92), "cloth_base": (32, 96, 210),
        "cloth_emblem": "tabard", "cape_base": (24, 68, 178), "cape_border": (238, 196, 92),
        "skin_base": (232, 192, 164), "hair_base": (224, 226, 232), "white_hair_base": (230, 232, 238),
        "leather_base": (92, 62, 38), "wood_base": (118, 80, 46), "dark_wood_base": (52, 34, 40),
        "eye_col": (58, 160, 255),
    })
    atlas.add("gem_arcane", make_gold(256, (140, 110, 255), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("gem_holy", make_gold(256, (180, 235, 255), pattern=False), metallic=0.15, roughness=0.12)
    atlas.add("gem_fel", make_gold(256, (85, 255, 95), pattern=False), metallic=0.15, roughness=0.12)
    atlas.add("gem_life", make_gold(256, (60, 230, 120), pattern=False), metallic=0.2, roughness=0.16)
    atlas.add("gem_crimson", make_gold(256, (235, 45, 70), pattern=False), metallic=0.2, roughness=0.15)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.148, arm_x=0.345)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Cloth torso + layered arcane robe skirt + embroidered shoulder mantle
    add_torso(g, rm, spec, R["cloth"], R["plain_cloth"], R["gold"], R["cloth"],
              R["cloth"], R["leather"], waist_r=(0.188, 0.132), chest_r=(0.244, 0.158), pecs=0.0, collar_style="cloth")
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.92, hem_r=0.42, waist_r=0.205, pleats=14)
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.44, bot_w=0.88)

    # Robed legs underneath skirt + leather boots peeking below hem
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["leather"], R["plain_cloth"], R["dark_leather"], R["gold"], style="ranger", s=0.94)

    # Tailored cloth sleeves + gold-trimmed flared wizard bell cuffs (no plate bowls!)
    for st in ("R", "L"):
        add_armored_arm(g, rm, st, spec, R["cloth"], R["plain_cloth"], R["gold"], R["plain_cloth"], style="cloth", s=0.95, pauldron_s=0.85)
        sx = -1 if st == "L" else 1
        with g.push(mat_translate(sx * spec.arm_x, spec.wrist_y + 0.055, 0.01)):
            g.add_revolve([(0.084, -0.072), (0.068, -0.018), (0.056, 0.045)], 22, W, rm.j(f"Forearm_{st}"), region=R["plain_cloth"])
            g.add_torus((0, -0.072, 0), 0.085, 0.007, (0, 1, 0), W, rm.j(f"Forearm_{st}"), segs_R=24, region=R["gold"])

    # Grand archmage high standing filigree collar behind neck + faceted floating arcane shoulder crystals
    b_c = rm.j("Chest")
    with g.push(mat_translate(0, spec.shoulder_y + 0.005, -0.018)):
        def collar_p(u, v):
            ang = math.pi * 0.62 + u * math.pi * 0.76  # clean rear-side standing collar behind head
            r = 0.135 + 0.085 * (v ** 1.15)
            flare = 0.19 * v + 0.025 * math.sin(u * math.pi) * v
            return (math.cos(ang) * r * 1.28, -0.01 + flare, math.sin(ang) * r * 0.92)
        g.add_surface(collar_p, None, 22, 7, W, b_c, region=R["plain_cloth"])
        c_rim = [collar_p(k / 20.0, 1.0) for k in range(21)]
        g.add_tube(c_rim, [0.0075] * 21, 7, W, b_c, region=R["gold"])
    for sx in (-1, 1):
        b_a = rm.j(f"Arm_{'L' if sx < 0 else 'R'}")
        px = sx * (spec.arm_x + 0.025)
        with g.push(mat_translate(px, spec.shoulder_y + 0.115, 0.0) @ mat_rot_z(sx * -0.22)):
            # Sleek faceted arcane crystal spire framed by delicate gold ring
            g.add_revolve([(0.0, -0.055), (0.036, -0.010), (0.032, 0.045), (0.0, 0.105)], 6, W, b_a, region=R["gem_arcane"])
            g.add_torus((0, 0.015, 0), 0.052, 0.006, (0.3 * sx, 0.9, 0.2), W, b_a, segs_R=22, region=R["gold"])

    # Head (elder archmage with silver beard & flowing hair) + pointed wizard hat
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=1.0, hair_reg=R["hair"], beard=True)
    add_wizard_hat(rm, spec, R, R["plain_cloth"], R["gold"], R["gem_arcane"])

    # Atiesh Greatstaff in right hand
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_ornate_staff(g, rm, "Hand_R", R, "mage_staff"))
    finalize_class_clips(rm, spec, "staff")
    return rm


def build_priest():
    rm = RiggedModel("priest")
    atlas = Atlas(rows=6, seed=1102)
    fill_patches(atlas, {
        "steel": (228, 232, 242),
        "gold": (248, 204, 92), "cloth_base": (242, 238, 226), "cloth_emblem": "holy_cross",
        "cape_base": (236, 230, 214), "cape_border": (244, 198, 84),
        "skin_base": (236, 194, 164), "hair_base": (206, 170, 104),
        "leather_base": (148, 112, 62), "wood_base": (214, 222, 236),
    })
    # Override plate_bright patch to pearl-white steel for priest staff shaft
    atlas.add("gem_holy", make_gold(256, (170, 230, 255), pattern=False), metallic=0.15, roughness=0.12)
    atlas.add("gem_arcane", make_gold(256, (255, 224, 120), pattern=False), metallic=0.2, roughness=0.15)
    atlas.add("gem_fel", make_gold(256, (85, 255, 95), pattern=False), metallic=0.15, roughness=0.12)
    atlas.add("gem_life", make_gold(256, (60, 230, 120), pattern=False), metallic=0.2, roughness=0.16)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.98, shoulder_y=1.55, leg_x=0.145, arm_x=0.34)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["cloth"], R["cloth"], R["gold"], R["cloth"],
              R["cloth"], R["leather"], waist_r=(0.184, 0.130), chest_r=(0.238, 0.154), collar_style="cloth")
    # Refined sculpted golden holy cross stole emblem on chest
    b_ch = rm.j("Chest")
    with g.push(mat_translate(0, spec.shoulder_y - 0.20, 0.164)):
        g.add_rounded_box((0, 0, 0), (0.042, 0.24, 0.014), 0.005, W, b_ch, region=R["gold"])
        g.add_rounded_box((0, 0.032, 0), (0.155, 0.042, 0.014), 0.005, W, b_ch, region=R["gold"])
        g.add_sphere((0, 0.032, 0.008), 0.022, W, b_ch, rings=8, segs=10, scale=(1.0, 1.0, 0.5), region=R["gem_holy"])
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.92, hem_r=0.42, waist_r=0.202, pleats=12)
    add_cape(g, rm, spec, R["cape"], length=1.32, top_w=0.42, bot_w=0.84)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["plate_bright"], R["plain_cloth"], R["plate_bright"], R["gold"], style="ranger", s=0.93)
        add_armored_arm(g, rm, st, spec, R["cloth"], R["plain_cloth"], R["gold"], R["cloth"], style="cloth", s=0.94, pauldron_s=0.80)
        # Sculpted angelic feather-wing shoulder mantles fanning gracefully upward & back
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        for f_i in range(5):
            ang_f = -0.35 + f_i * 0.22
            p0 = (sx * (spec.arm_x - 0.01), spec.shoulder_y + 0.06 - f_i * 0.018, 0.02 - f_i * 0.024)
            p1 = (sx * (spec.arm_x + 0.10 + f_i * 0.015), spec.shoulder_y + 0.14 - f_i * 0.045, -0.05 - f_i * 0.032)
            p2 = (sx * (spec.arm_x + 0.16 + f_i * 0.02), spec.shoulder_y + 0.05 - f_i * 0.065, -0.14 - f_i * 0.038)
            g.add_tube([p0, p1, p2], [0.024, 0.028, 0.006], 9, W, b_a, region=R["cloth"], oval=(0.45, 1.35))
        # Subtle gold shoulder filigree crest
        g.add_sphere((sx * (spec.arm_x + 0.015), spec.shoulder_y + 0.072, 0.045), 0.022, W, b_a,
                     rings=8, segs=10, scale=(1.0, 1.2, 0.6), region=R["gold"])
        # Embroidered priest wrist cuff
        with g.push(mat_translate(sx * spec.arm_x, spec.wrist_y + 0.045, 0.01)):
            g.add_revolve([(0.074, -0.055), (0.060, 0.0), (0.054, 0.04)], 20, W, rm.j(f"Forearm_{st}"), region=R["cloth"])
            g.add_torus((0, -0.055, 0), 0.075, 0.006, (0, 1, 0), W, rm.j(f"Forearm_{st}"), segs_R=22, region=R["gold"])

    # Face + flowing golden-blonde hair + Oracle golden halo crown
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=1.03, hair_reg=R["hair"], beard=False)
    hy = spec.head_y
    b_h = rm.j("Head")
    # Delicate golden tiara band on forehead + radiant crystal centerpiece
    g.add_revolve([(0.122, 0.068), (0.126, 0.090), (0.120, 0.104)], 28, W, b_h, region=R["gold"], center=(0, hy, -0.006), scale_xz=(1.0, 1.08))
    g.add_sphere((0, hy + 0.088, 0.130), 0.018, W, b_h, rings=8, segs=10, scale=(0.9, 1.25, 0.5), region=R["gem_holy"])
    # Signature floating double golden halo rings above head (Oracle Crown)
    g.add_torus((0, hy + 0.275, -0.012), 0.185, 0.011, (0, 1, 0), W, b_h, segs_R=40, region=R["gem_holy"])
    g.add_torus((0, hy + 0.300, -0.012), 0.132, 0.0085, (0, 1, 0), W, b_h, segs_R=32, region=R["gold"])
    for k in range(4):
        a = k * math.pi / 2 + math.pi / 4
        g.add_cyl_rel((math.cos(a) * 0.115, hy + 0.102, math.sin(a) * 0.122), (math.cos(a) * 0.130, hy + 0.295, math.sin(a) * 0.132), 0.0025, 0.0025, 4, W, b_h, R["gold"])

    # Benediction staff
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_ornate_staff(g, rm, "Hand_R", R, "priest_staff"))
    finalize_class_clips(rm, spec, "staff")
    return rm


def build_warrior():
    rm = RiggedModel("warrior")
    atlas = Atlas(rows=6, seed=1103)
    fill_patches(atlas, {
        "steel": (138, 146, 160), "gold": (236, 180, 64), "cloth_base": (178, 34, 34),
        "cloth_emblem": None, "cape_base": (152, 26, 26), "cape_border": (236, 182, 72),
        "skin_base": (226, 178, 142), "hair_base": (62, 40, 26), "leather_base": (72, 44, 26),
        "dark_metal": (78, 82, 94), "dark_wood_base": (58, 36, 22),
    })
    atlas.add("axe_steel", make_steel(256, (118, 124, 138), grime=0.2), metallic=0.88, roughness=0.34)
    atlas.add("crimson_blade", make_steel(256, (210, 36, 36), grime=0.05), metallic=0.55, roughness=0.24)
    atlas.add("gem_arcane", make_gold(256, (235, 60, 40), pattern=False), metallic=0.2, roughness=0.18)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.0, shoulder_y=1.60, leg_x=0.165, arm_x=0.395)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Heavy Might plate cuirass (broad heroic V-taper) + layered armored hip tassets + crimson battle tabard
    add_torso(g, rm, spec, R["plate"], R["dark_metal"], R["gold"], R["plain_cloth"],
              R["chainmail"], R["leather"], waist_r=(0.214, 0.148), chest_r=(0.308, 0.196), pecs=0.032, collar_style="plate")
    # Sculpted crimson-gold pectoral armor crest ridge on breastplate
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    for sx in (-1, 1):
        g.add_tube([(0, spec.shoulder_y - 0.08, 0.205), (sx * 0.11, spec.shoulder_y - 0.14, 0.208),
                    (sx * 0.21, spec.shoulder_y - 0.22, 0.175)], [0.011, 0.012, 0.009], 9, W, b_ch, region=R["gold"])
    # Sculpted armored side hip tassets (angled flanking plates instead of raw barrel rings!)
    for sx in (-1, 1):
        b_th = rm.j(f"Thigh_{'L' if sx < 0 else 'R'}")
        for li in range(3):
            y_t = spec.hip_y - 0.065 - li * 0.068
            with g.push(mat_translate(sx * (0.215 + li * 0.014), y_t, 0.01) @ mat_rot_z(sx * 0.16)):
                g.add_rounded_box((0, 0, 0), (0.032, 0.072, 0.22 - li * 0.018), 0.009, W,
                                  [(b_h, 0.65), (b_th, 0.35)], region=R["plate"])
                g.add_rounded_box((sx * 0.012, -0.028, 0), (0.012, 0.014, 0.224 - li * 0.018), 0.004, W,
                                  [(b_h, 0.65), (b_th, 0.35)], region=R["gold"])
    add_tabard(g, rm, spec, R["plain_cloth"], top_y=spec.hip_y - 0.06, length=0.64, width=0.28, back=False)
    add_tabard(g, rm, spec, R["plain_cloth"], top_y=spec.hip_y - 0.06, length=0.60, width=0.26, back=True)
    add_cape(g, rm, spec, R["cape"], length=1.38, top_w=0.46, bot_w=0.92)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["plate"], R["chainmail"], R["leather"], R["gold"], style="plate")
        add_armored_arm(g, rm, st, spec, R["plate"], R["chainmail"], R["gold"], R["cloth"], style="plate", s=1.04, pauldron_s=0.94)

    # Might signature brutal iron spikes & crimson war-crest integrated directly onto the sculpted pauldrons
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        px, py = sx * (spec.arm_x + 0.03), spec.shoulder_y + 0.075
        with g.push(mat_translate(px, py, 0.01) @ mat_rot_z(sx * -0.28)):
            for sp_i in range(3):
                a = (sp_i - 1) * 0.68
                p0 = (sx * 0.075, 0.065, math.sin(a) * 0.105)
                p1 = (sx * 0.215, 0.175, math.sin(a) * 0.145)
                g.add_cyl_rel(p0, p1, 0.028, 0.004, 8, W, b_a, R["dark_metal"])
                g.add_torus(p0, 0.030, 0.007, (sx * 0.7, 0.7, 0), W, b_a, segs_R=14, region=R["gold"])

    # Sculpted Might Warlord Greathelm: chainmail/armored neck + keeled armored dome + brow visor + bull horns
    hy = spec.head_y
    b_h = rm.j("Head")
    b_n = rm.j("Neck")
    # Solid chainmail aventail neck column bridging gorget seamlessly into greathelm (zero floating-head gap!)
    g.add_revolve([(0.092, -0.065), (0.082, 0.015), (0.088, 0.095), (0.105, 0.135)],
                  24, W, lambda u, v, p: blend2(b_n, b_h, v, 0.4), region=R["chainmail"],
                  center=(0, spec.neck_y - 0.015, 0.0), scale_xz=(1.04, 1.02))
    helm_prof = [
        (0.118, -0.105), (0.136, -0.045), (0.142, 0.025), (0.140, 0.088),
        (0.122, 0.148), (0.078, 0.196), (0.028, 0.218), (0.0, 0.224),
    ]
    g.add_revolve(helm_prof, 32, W, b_h, region=R["plate"], center=(0, hy, -0.006), scale_xz=(0.98, 1.09))
    # Menacing angled brow visor plate & gold trim
    g.add_revolve([(0.148, 0.046), (0.156, 0.068), (0.146, 0.096)], 24, W, b_h, region=R["dark_metal"],
                  center=(0, hy, 0.004), scale_xz=(1.0, 1.12), start_angle=math.pi / 2 - 1.05, arc=2.10)
    # Recessed dark T-visor slit + glowing fierce crimson eyes inside slit
    g.add_rounded_box((0, hy + 0.026, 0.144), (0.185, 0.028, 0.034), 0.005, W, b_h, region=R["dark_leather"])
    g.add_rounded_box((0, hy - 0.026, 0.146), (0.028, 0.132, 0.034), 0.005, W, b_h, region=R["dark_leather"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.044, hy + 0.026, 0.154), 0.013, W, b_h, rings=6, segs=8, scale=(1.3, 0.55, 0.5), region=R["gem_arcane"])
    # Beveled gold visor crossbars & chin trim
    g.add_rounded_box((0, hy + 0.052, 0.152), (0.20, 0.014, 0.020), 0.004, W, b_h, region=R["gold"])
    g.add_rounded_box((0, hy - 0.018, 0.154), (0.015, 0.145, 0.020), 0.004, W, b_h, region=R["gold"])
    # Twin great curved bull horns with gold root collars
    for sx in (-1, 1):
        h_pts = [(sx * 0.128, hy + 0.052, -0.005), (sx * 0.245, hy + 0.095, -0.012),
                 (sx * 0.315, hy + 0.215, 0.022), (sx * 0.285, hy + 0.345, 0.072)]
        g.add_tube(h_pts, [0.046, 0.036, 0.022, 0.004], 14, W, b_h, region=R["bone"])
        g.add_torus((sx * 0.134, hy + 0.055, -0.005), 0.048, 0.010, (1, 0.25, 0), W, b_h, region=R["gold"])
    # Sculpted crimson crest fin along helm crown
    crest_pts = [(0, hy + 0.155, 0.095), (0, hy + 0.245, 0.035), (0, hy + 0.255, -0.095), (0, hy + 0.155, -0.155)]
    g.add_tube(crest_pts, [0.016, 0.026, 0.026, 0.014], 10, W, b_h, region=R["plain_cloth"], oval=(0.32, 1.55))

    # Gorehowl two-handed axe in right hand (left hand posed onto haft in animations)
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_gorehowl_axe(g, rm, R))
    finalize_class_clips(rm, spec, "two_hand_axe")
    return rm


def build_rogue():
    rm = RiggedModel("rogue")
    atlas = Atlas(rows=6, seed=1104)
    fill_patches(atlas, {
        "steel": (118, 124, 138), "gold": (214, 168, 70), "cloth_base": (48, 44, 58),
        "cloth_emblem": None, "cape_base": (42, 32, 48), "cape_border": (186, 40, 48),
        "skin_base": (228, 184, 150), "leather_base": (58, 50, 60), "dark_leather": (34, 30, 40),
        "hair_base": (38, 30, 34),
    })
    atlas.add("warglaive_steel", make_steel(256, (52, 62, 74), grime=0.18), metallic=0.9, roughness=0.3)
    atlas.add("gem_arcane", make_gold(256, (95, 255, 130), pattern=False), metallic=0.15, roughness=0.18)
    atlas.add("gem_crimson", make_gold(256, (235, 40, 60), pattern=False), metallic=0.2, roughness=0.15)
    atlas.add("eye_red", make_gold(256, (255, 45, 45), pattern=False), metallic=0.0, roughness=0.2)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.96, shoulder_y=1.52, leg_x=0.148, arm_x=0.335)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Bloodfang fitted leather armor (lithe athletic assassin V-taper + crimson straps)
    add_torso(g, rm, spec, R["leather"], R["dark_leather"], R["gold"], R["cloth"],
              R["dark_leather"], R["leather"], waist_r=(0.174, 0.124), chest_r=(0.240, 0.152), pecs=0.014, collar_style="leather")
    b_ch = rm.j("Chest")
    # Crimson chest belt straps with silver buckles
    for sx in (-1, 1):
        bp = [(sx * 0.12, spec.shoulder_y + 0.01, 0.05), (sx * 0.16, spec.shoulder_y - 0.16, 0.152),
              (sx * -0.06, spec.hip_y + 0.14, 0.15), (sx * -0.14, spec.hip_y + 0.02, 0.145)]
        g.add_tube(bp, 0.024, 10, W, b_ch, region=R["cloth"] if sx > 0 else R["dark_leather"], oval=(1.0, 0.36))

    # Leather hip tassets with crimson fang spikes (Bloodfang signature)
    for k in range(6):
        ang = -math.pi * 0.7 + k * (math.pi * 1.4 / 5)
        cx, cz = math.sin(ang) * 0.205, math.cos(ang) * 0.148
        with g.push(mat_translate(cx, spec.hip_y - 0.08, cz) @ mat_rot_y(ang) @ mat_rot_x(0.15)):
            secs = []
            for ri in range(5):
                v = ri / 4
                secs.append([(-0.052, 0.06 - v * 0.25, -0.012), (0.052, 0.06 - v * 0.25, -0.012),
                             (0.05, 0.06 - v * 0.25, 0.012), (-0.05, 0.06 - v * 0.25, 0.012)])
            g.add_loft(secs, W, rm.j("Hips"), region=R["leather"])
            # Red fang spike dangling from tasset corner
            g.add_cyl_rel((0.0, -0.17, 0.015), (0.0, -0.27, 0.03), 0.02, 0.002, 6, W, rm.j("Hips"), R["cloth"])

    # Short dark tattered capelet on shoulders (Bloodfang style short hood cape) - use full dark cape shortened
    add_cape(g, rm, spec, R["cape"], length=0.92, top_w=0.42, bot_w=0.62)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_leather"], R["leather"], R["dark_leather"], R["gold"], style="ranger")
        # Fitted sleek Bloodfang leather arms & contoured shoulder pads (no bowl stacking!)
        add_armored_arm(g, rm, st, spec, R["dark_leather"], R["leather"], R["gem_crimson"], R["leather"], style="leather", s=0.95, pauldron_s=0.92)
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        # Subtle Bloodfang crimson blade fin sweeping back from outer leather shoulder pad
        fin_pts = [
            (sx * (spec.arm_x + 0.045), spec.shoulder_y + 0.055, 0.04),
            (sx * (spec.arm_x + 0.095), spec.shoulder_y + 0.095, -0.02),
            (sx * (spec.arm_x + 0.125), spec.shoulder_y + 0.125, -0.11),
        ]
        g.add_tube(fin_pts, [0.014, 0.018, 0.004], 8, W, b_a, region=R["plate"], oval=(0.35, 1.4))
        b_f = rm.j(f"Forearm_{st}")
        for tc in (0.28, 0.62):
            yy = spec.elbow_y + (spec.wrist_y - spec.elbow_y) * tc
            g.add_torus((sx * spec.arm_x, yy, 0.01), 0.058, 0.0085, (0, 1, 0), W, b_f, segs_R=20, region=R["gem_crimson"])

    # Bloodfang hood + crimson mask + fang mask teeth
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=0.98, jaw_w=0.09)
    hy = spec.head_y
    b_h = rm.j("Head")
    # Dark face mask covering lower half of face (nose down)
    g.add_sphere((0, hy - 0.045, 0.045), 0.104, W, b_h, rings=10, segs=16, scale=(1.0, 0.78, 0.95), region=R["cloth"])
    # Crimson mask band
    g.add_revolve([(0.108, -0.06), (0.11, -0.02)], 20, W, b_h, region=R["cloth"], center=(0, hy - 0.02, 0.0), scale_xz=(1, 1.1))
    # Metallic silver fangs on mask mouth
    for fx in (-0.045, -0.016, 0.016, 0.045):
        g.add_cyl_rel((fx, hy - 0.055, 0.132), (fx, hy - 0.09, 0.128), 0.01, 0.002, 6, W, b_h, R["plate"])
    # Pointed Bloodfang hood with red inner lining edge
    add_hood_shell(g, rm, spec, R["leather"], R["cloth"], hood_h=0.22, open_half_angle=0.8, point_back=0.18)
    # Dark tousled hair fringe peeking beneath hood rim over forehead
    for k in range(9):
        fx = (k - 4) * 0.02
        y0_f = hy + 0.115 - abs(fx) * 0.12
        pts = [(fx * 1.2, y0_f + 0.03, 0.095), (fx, y0_f, 0.122), (fx * 0.9 + 0.006, y0_f - 0.045, 0.125)]
        g.add_tube(pts, [0.016, 0.014, 0.004], 8, W, b_h, region=R["hair"])
    # Glowing red eyes of the rogue inside hood shadow
    for sx in (-1, 1):
        g.add_sphere((sx * 0.048, hy + 0.022, 0.112), 0.018, W, b_h, rings=6, segs=10, scale=(1.2, 0.6, 0.6), region=R["eye_red"])

    # Dual-wield Warglaives in BOTH hands (main-hand right + off-hand left)
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_warglaive(g, rm, "Hand_R", R, mirror=1.0))
    _record_weapon(rm, lambda: add_warglaive(g, rm, "Hand_L", R, mirror=-1.0))
    finalize_class_clips(rm, spec, "dual_wield")
    return rm


def make_warglaive_blade_tex(cs=256):
    # Emerald fel steel with glowing vein pattern & dark bronze rim noise
    rng = np.random.default_rng(4242)
    yy, xx = np.mgrid[0:cs, 0:cs] / cs
    wave = np.sin((xx * 5 + yy * 3) * math.pi * 2)
    vein = np.exp(-(wave ** 2) / 0.015)
    base = np.array([54, 168, 78], np.float32)[None, None, :] * (0.85 + 0.3 * rng.random((cs, cs, 1)))
    glow = np.array([180, 255, 165], np.float32) * vein[..., None] * 0.6
    arr = base + glow
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(arr, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def build_warlock():
    rm = RiggedModel("warlock")
    atlas = Atlas(rows=6, seed=1105)
    fill_patches(atlas, {
        "steel": (96, 100, 114), "gold": (212, 172, 74), "cloth_base": (54, 28, 92),
        "cloth_emblem": None, "cape_base": (36, 20, 62), "cape_border": (112, 225, 90),
        "skin_base": (216, 172, 146), "hair_base": (32, 24, 40), "dark_metal": (62, 54, 76),
        "dark_wood_base": (54, 38, 52), "bone_base": (218, 206, 176), "dark_leather": (32, 22, 44),
        "eye_col": (90, 255, 90),
    })
    atlas.add("gem_fel", make_gold(256, (85, 255, 95), pattern=False), metallic=0.1, roughness=0.12)
    atlas.add("gem_arcane", make_gold(256, (85, 255, 95), pattern=False), metallic=0.1, roughness=0.12)
    atlas.add("fel_cloth", make_cloth(256, base=(56, 24, 92), emblem="holy_cross", border_gold=(110, 230, 95)), metallic=0.0, roughness=0.85)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.148, arm_x=0.35)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["cloth"], R["fel_cloth"], R["gold"], R["fel_cloth"],
              R["cloth"], R["dark_leather"], waist_r=(0.188, 0.132), chest_r=(0.248, 0.160), collar_style="cloth")
    # Jagged demonic layered robe skirt with torn pointed hem
    add_robe_skirt(g, rm, spec, R["cloth"], R["fel_cloth"], length=0.94, hem_r=0.44, waist_r=0.205, pleats=11, jagged=0.14)
    # Chest rune sigil (fel green glowing pentagon) on chest
    b_ch = rm.j("Chest")
    with g.push(mat_translate(0, spec.shoulder_y - 0.21, 0.168)):
        g.add_torus((0, 0, 0), 0.068, 0.0085, (0, 0, 1), W, b_ch, segs_R=24, region=R["gem_fel"])
        g.add_sphere((0, 0, 0.008), 0.028, W, b_ch, rings=8, segs=10, scale=(0.9, 1.2, 0.5), region=R["gem_fel"])
    add_cape(g, rm, spec, R["cape"], length=1.38, top_w=0.44, bot_w=0.90)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_metal"], R["cloth"], R["dark_leather"], R["gem_fel"], style="ranger", s=0.95)
        add_armored_arm(g, rm, st, spec, R["dark_metal"], R["cloth"], R["gem_fel"], R["cloth"], style="cloth", s=0.96, pauldron_s=0.90)
        # Sculpted demonic horn-spiked shoulder mantles emerging directly from the contoured cloth shoulder
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        with g.push(mat_translate(sx * (spec.arm_x + 0.01), spec.shoulder_y + 0.045, 0.0) @ mat_rot_z(sx * -0.22)):
            for hi in range(3):
                z_off = (hi - 1) * 0.062
                h_len = 0.23 if hi == 1 else 0.175
                hp = [(sx * 0.045, 0.025, z_off), (sx * 0.105, 0.11 + h_len * 0.4, z_off * 1.1),
                      (sx * 0.125, 0.06 + h_len, z_off * 1.05)]
                g.add_tube(hp, [0.024, 0.015, 0.003], 10, W, b_a, region=R["bone"])
                g.add_sphere(hp[-1], 0.009, W, b_a, rings=5, segs=8, region=R["gem_fel"])

    # Nemesis skull hood: solid dark cowl neck + dark purple hood + horned shadow face with glowing green eyes
    hy = spec.head_y
    b_h = rm.j("Head")
    b_n = rm.j("Neck")
    g.add_revolve([(0.086, -0.065), (0.076, 0.015), (0.080, 0.095), (0.095, 0.135)],
                  22, W, lambda u, v, p: blend2(b_n, b_h, v, 0.4), region=R["dark_leather"],
                  center=(0, spec.neck_y - 0.015, 0.0), scale_xz=(1.02, 1.02))
    add_hood_shell(g, rm, spec, R["cloth"], R["gem_fel"], hood_h=0.22, open_half_angle=0.95, point_back=0.2)
    # Skull mask face (dark bronze/violet metal mask with open eyes)
    g.add_sphere((0, hy - 0.015, 0.028), 0.112, W, b_h, rings=14, segs=22, scale=(0.96, 1.04, 0.94), region=R["dark_metal"])
    # Dark eye sockets + glowing fel green eye cores
    for sx in (-1, 1):
        ex = sx * 0.046
        g.add_sphere((ex, hy + 0.02, 0.118), 0.028, W, b_h, rings=8, segs=12, region=R["dark_leather"])
        g.add_sphere((ex, hy + 0.02, 0.128), 0.017, W, b_h, rings=8, segs=10, region=R["gem_fel"])
    # Two great curved demon horns on hood
    for sx in (-1, 1):
        hp = [(sx * 0.115, hy + 0.1, -0.01), (sx * 0.24, hy + 0.2, -0.02), (sx * 0.28, hy + 0.36, -0.04), (sx * 0.22, hy + 0.47, -0.02)]
        g.add_tube(hp, [0.045, 0.034, 0.02, 0.004], 12, W, b_h, region=R["dark_metal"])
        # Golden horn base collar
        g.add_torus((sx * 0.115, hy + 0.1, -0.01), 0.045, 0.01, (0, 1, 0), W, b_h, region=R["gold"])

    # Gul'dan skull staff in right hand
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_ornate_staff(g, rm, "Hand_R", R, "guldan_staff"))
    finalize_class_clips(rm, spec, "staff")
    return rm


def build_paladin_class():
    rm = RiggedModel("paladin")
    atlas = Atlas(rows=6, seed=1106)
    fill_patches(atlas, {
        "steel": (218, 226, 240), "gold": (248, 206, 86), "cloth_base": (38, 102, 198),
        "cloth_emblem": "holy_cross", "cape_base": (36, 96, 190), "cape_border": (248, 206, 86),
        "skin_base": (236, 190, 156), "hair_base": (120, 86, 48),
        "leather_base": (92, 60, 36), "dark_metal": (96, 106, 122),
    })
    atlas.add("shield_face", make_shield_face(256, (40, 102, 198), "sun_lion", trim=(250, 208, 90)), metallic=0.4, roughness=0.35)
    atlas.add("gem_arcane", make_gold(256, (90, 185, 255), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("plume", make_fur(256, (40, 112, 225)), metallic=0.0, roughness=0.8)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.02, shoulder_y=1.64, leg_x=0.165, arm_x=0.39)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["plate"], R["gold"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.218, 0.152), chest_r=(0.308, 0.198), pecs=0.032, collar_style="plate")
    # Crusader blue chest tabard with gold trim + sculpted armored hip tassets
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    def ctab(u, v):
        yy = spec.shoulder_y - 0.08 - v * (spec.shoulder_y - spec.hip_y - 0.02)
        return ((u * 2 - 1) * 0.115, yy, 0.204 - 0.016 * v)
    g.add_surface(ctab, None, 10, 14, W, lambda u, v, p: [(b_ch, 1 - v), (b_h, v)], region=R["cloth"])
    for sx in (-1, 1):
        b_th = rm.j(f"Thigh_{'L' if sx < 0 else 'R'}")
        for li in range(3):
            y_t = spec.hip_y - 0.070 - li * 0.066
            with g.push(mat_translate(sx * (0.218 + li * 0.014), y_t, 0.01) @ mat_rot_z(sx * 0.15)):
                g.add_rounded_box((0, 0, 0), (0.030, 0.070, 0.22 - li * 0.016), 0.009, W,
                                  [(b_h, 0.65), (b_th, 0.35)], region=R["plate"])
                g.add_rounded_box((sx * 0.011, -0.026, 0), (0.011, 0.013, 0.224 - li * 0.016), 0.004, W,
                                  [(b_h, 0.65), (b_th, 0.35)], region=R["gold"])
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.07, length=0.66, width=0.29, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.07, length=0.62, width=0.27, back=True)
    add_cape(g, rm, spec, R["cape"], length=1.38, top_w=0.46, bot_w=0.88)

    # Crusader plate legs & boots + sculpted beveled pauldrons with subtle golden wing crests
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["plate"], R["chainmail"], R["leather"], R["gold"], style="hero")
        add_armored_arm(g, rm, st, spec, R["plate"], R["chainmail"], R["gold"], R["cloth"], style="hero", pauldron_s=0.94)
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        for w_i in range(3):
            wp = [
                (sx * (spec.arm_x + 0.02), spec.shoulder_y + 0.115 - w_i * 0.022, 0.02 - w_i * 0.03),
                (sx * (spec.arm_x + 0.12 + w_i * 0.01), spec.shoulder_y + 0.175 - w_i * 0.035, -0.06 - w_i * 0.04),
                (sx * (spec.arm_x + 0.16 + w_i * 0.01), spec.shoulder_y + 0.115 - w_i * 0.045, -0.15 - w_i * 0.04),
            ]
            g.add_tube(wp, [0.016, 0.018, 0.005], 8, W, b_a, region=R["gold"], oval=(0.45, 1.4))

    # Sculpted Keeled Crusader Greathelm: solid chainmail aventail neck + tapered beveled crown + gold cross visor + plume
    hy = spec.head_y
    b_hd = rm.j("Head")
    b_nk = rm.j("Neck")
    g.add_revolve([(0.092, -0.065), (0.082, 0.015), (0.088, 0.095), (0.105, 0.135)],
                  24, W, lambda u, v, p: blend2(b_nk, b_hd, v, 0.4), region=R["chainmail"],
                  center=(0, spec.neck_y - 0.015, 0.0), scale_xz=(1.04, 1.02))
    p_helm = [
        (0.114, -0.112), (0.132, -0.055), (0.140, 0.015), (0.140, 0.080),
        (0.124, 0.142), (0.082, 0.192), (0.030, 0.218), (0.0, 0.226),
    ]
    g.add_revolve(p_helm, 32, W, b_hd, region=R["plate_bright"], center=(0, hy, -0.004), scale_xz=(0.98, 1.10))
    # Subtle golden crown-brow ridge + central keel bar
    g.add_torus((0, hy + 0.082, -0.002), 0.140, 0.008, (0, 1, 0), W, b_hd, segs_R=32, segs_r=8, region=R["gold"])
    # Recessed dark visor eye slit + golden cross faceplate
    g.add_rounded_box((0, hy + 0.025, 0.145), (0.185, 0.022, 0.030), 0.004, W, b_hd, region=R["dark_metal"])
    g.add_rounded_box((0, hy - 0.015, 0.153), (0.022, 0.185, 0.022), 0.005, W, b_hd, region=R["gold"])
    g.add_rounded_box((0, hy + 0.044, 0.152), (0.198, 0.015, 0.020), 0.004, W, b_hd, region=R["gold"])
    # Flowing cobalt plume cascading gracefully backward
    add_plume(rm, (0, hy + 0.215, -0.012), (0, 0.22, -1), 0.44, R["plume"], R["gold"], b_hd, spread=0.048)

    # Knight longsword in right hand (clean silver blade + gold guard + blue pommel)
    rm.weapon_ranges = []
    def _pala_sw():
        add_sword(g, rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0.0), R["plate_bright"], R["gold"], R["leather"],
                  rm.j("Hand_R"), length=1.08, half_w=0.046)
    _record_weapon(rm, _pala_sw)
    # Holy Shield Barrier (圣盾壁垒) on left arm - blue & gold shield
    _record_weapon(rm, lambda: add_shield(g, rm, "Hand_L", R["shield_face"], R["gold"], R["gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.15))
    finalize_class_clips(rm, spec, "sword_shield")
    return rm


def build_druid():
    rm = RiggedModel("druid")
    atlas = Atlas(rows=6, seed=1107)
    fill_patches(atlas, {
        "steel": (150, 162, 150), "gold": (222, 186, 96), "cloth_base": (48, 132, 66),
        "cloth_emblem": "sniper_trim", "cape_base": (38, 108, 52), "cape_border": (222, 188, 98),
        "skin_base": (224, 178, 138), "hair_base": (96, 64, 36), "leather_base": (114, 76, 40),
        "dark_leather": (66, 44, 24), "bark_base": (106, 70, 38), "wood_base": (106, 70, 38),
        "fur_base": (72, 92, 44),
    })
    atlas.add("bark", make_wood(256, (110, 74, 40), planks=1), metallic=0.0, roughness=0.86)
    atlas.add("gem_life", make_gold(256, (70, 240, 125), pattern=False), metallic=0.15, roughness=0.14)
    atlas.add("leaf_green", make_fur(256, (66, 156, 64)), metallic=0.0, roughness=0.78)
    atlas.add("antler", make_bone_or_antler(), metallic=0.0, roughness=0.62)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.98, shoulder_y=1.55, leg_x=0.150, arm_x=0.345)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Cenarion bark-leather chest with contoured living wood cuirass & emerald heart gem
    add_torso(g, rm, spec, R["bark"], R["leather"], R["gold"], R["cloth"],
              R["leather"], R["leather"], waist_r=(0.192, 0.136), chest_r=(0.256, 0.168), pecs=0.018, collar_style="leather")
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    # Sculpted curved vine harness framing emerald nature heartstone on chest
    for sx in (-1, 1):
        v_pts = [
            (sx * 0.15, spec.shoulder_y - 0.01, 0.08),
            (sx * 0.11, spec.shoulder_y - 0.13, 0.166),
            (sx * 0.03, spec.shoulder_y - 0.18, 0.182),
        ]
        g.add_tube(v_pts, [0.012, 0.013, 0.010], 8, W, b_ch, region=R["leaf_green"])
    g.add_torus((0, spec.shoulder_y - 0.16, 0.180), 0.044, 0.008, (0, 0, 1), W, b_ch, segs_R=22, region=R["gold"])
    g.add_sphere((0, spec.shoulder_y - 0.16, 0.184), 0.028, W, b_ch, rings=10, segs=14, scale=(0.95, 1.25, 0.5), region=R["gem_life"])

    # Layered organic leaf-petal kilt around hips
    for i in range(16):
        a = i * 2 * math.pi / 16
        length_l = 0.42 + 0.06 * ((i * 3) % 2)
        def leaf_p(u, v, a=a, length_l=length_l):
            w_leaf = math.sin(math.pi * (0.08 + 0.9 * v)) * 0.082
            x_off = (u - 0.5) * 2 * w_leaf
            rad_x, rad_z = math.sin(a), math.cos(a)
            tx, tz = math.cos(a), -math.sin(a)
            r = 0.198 + 0.055 * smoothstep(0.0, 1.0, v)
            wx = rad_x * r + tx * x_off
            wz = rad_z * r * 0.78 + tz * x_off
            y = spec.hip_y - 0.02 - v * length_l
            return (wx, y, wz)
        g.add_surface(leaf_p, None, 6, 10, W, lambda u, v, p: b_h, region=R["leaf_green"])

    # Agile leather legs & fitted druidic bark sleeves (no chunky bowls!)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["leather"], R["plain_cloth"], R["dark_leather"], R["gold"], style="ranger")
        add_armored_arm(g, rm, st, spec, R["bark"], R["leather"], R["gold"], R["leather"], style="leather", s=0.96, pauldron_s=0.72)

    # Sculpted living leaf-and-vine shoulder mantles with glowing emerald seed gems
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        px = sx * (spec.arm_x + 0.005)
        for l_i in range(5):
            ang = (l_i - 2) * 0.42
            base_l = (px + sx * math.cos(ang) * 0.05, spec.shoulder_y + 0.095, math.sin(ang) * 0.115)
            tip_l = (px + sx * math.cos(ang) * 0.19, spec.shoulder_y + 0.015, math.sin(ang) * 0.195)
            secs = []
            for u in np.linspace(0, 1, 10):
                bx = base_l[0] * (1 - u) + tip_l[0] * u
                by = base_l[1] * (1 - u) + tip_l[1] * u + 0.05 * math.sin(math.pi * u)
                bz = base_l[2] * (1 - u) + tip_l[2] * u
                ww = 0.048 * math.sin(math.pi * min(0.99, max(0.01, u)))
                secs.append([(bx, by, bz - ww), (bx, by + 0.012, bz), (bx, by, bz + ww), (bx, by - 0.008, bz)])
            g.add_loft(secs, W, b_a, region=R["leaf_green"])
        g.add_sphere((px + sx * 0.01, spec.shoulder_y + 0.115, 0.01), 0.032, W, b_a, rings=10, segs=12, scale=(0.9, 1.25, 0.9), region=R["gem_life"])

    # Green leafy mantle cape
    add_cape(g, rm, spec, R["cape"], length=1.3, top_w=0.44, bot_w=0.88)

    # Head: wise night-elf-like face with beard & leafy hair + large branching antler crown helm
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=1.02, hair_reg=R["hair"], beard=True)
    hy = spec.head_y
    b_h = rm.j("Head")
    # Bark circlet band around forehead
    g.add_revolve([(0.128, 0.06), (0.134, 0.1), (0.126, 0.115)], 28, W, b_h, region=R["bark"], center=(0, hy, -0.005), scale_xz=(1.0, 1.1))
    # Magnificent branching antlers (2 main beams each with 3 tines) + leaf clusters at base
    for sx in (-1, 1):
        # Main antler beam curves outward, backward then up & inward
        beam = [
            (sx * 0.12, hy + 0.1, -0.01), (sx * 0.22, hy + 0.18, -0.03), (sx * 0.33, hy + 0.31, -0.06),
            (sx * 0.38, hy + 0.46, -0.02), (sx * 0.34, hy + 0.6, 0.05),
        ]
        g.add_tube(beam, [0.042, 0.034, 0.026, 0.016, 0.003], 12, W, b_h, region=R["antler"])
        # Brow tine pointing forward-up
        t1 = [(sx * 0.18, hy + 0.14, 0.0), (sx * 0.22, hy + 0.24, 0.1), (sx * 0.23, hy + 0.31, 0.16)]
        g.add_tube(t1, [0.022, 0.014, 0.003], 10, W, b_h, region=R["antler"])
        # Second fork pointing out-up
        t2 = [(sx * 0.29, hy + 0.25, -0.05), (sx * 0.42, hy + 0.34, -0.08), (sx * 0.47, hy + 0.44, -0.06)]
        g.add_tube(t2, [0.022, 0.014, 0.003], 10, W, b_h, region=R["antler"])
        # Third tine high
        t3 = [(sx * 0.37, hy + 0.42, -0.02), (sx * 0.45, hy + 0.52, -0.01), (sx * 0.45, hy + 0.61, 0.01)]
        g.add_tube(t3, [0.016, 0.01, 0.002], 10, W, b_h, region=R["antler"])
        # Small glowing green druidic gem at antler root
        g.add_sphere((sx * 0.12, hy + 0.11, 0.03), 0.022, W, b_h, rings=8, segs=10, region=R["gem_life"])

    # Staff of Natural Guardian
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_ornate_staff(g, rm, "Hand_R", R, "druid_staff"))
    finalize_class_clips(rm, spec, "staff")
    return rm


def make_bone_or_antler(cs=256):
    from materials import make_bone
    return make_bone(cs, (206, 186, 146))


def build_shaman():
    rm = RiggedModel("shaman")
    atlas = Atlas(rows=6, seed=1108)
    fill_patches(atlas, {
        "steel": (136, 162, 186), "gold": (226, 176, 76), "cloth_base": (34, 108, 182),
        "cloth_emblem": "tabard", "cape_base": (28, 88, 152), "cape_border": (110, 210, 250),
        "skin_base": (122, 162, 86), "hair_base": (24, 22, 26),
        "leather_base": (96, 64, 36), "dark_leather": (52, 36, 24), "wood_base": (76, 48, 26),
        "dark_metal": (74, 90, 108), "bone_base": (232, 224, 198), "chainmail_col": (128, 152, 176),
        "fur_base": (74, 92, 110),
    })
    # Orc/Thrall-like skin tone (greenish tan for iconic shaman feel) - choose warm earth brown-tan (use Orc shaman green for hero appeal!)

    atlas.add("rune_blue", make_gold(256, (95, 215, 255), pattern=False), metallic=0.15, roughness=0.18)
    atlas.add("crystal_blue", make_gold(256, (95, 210, 255), pattern=False), metallic=0.2, roughness=0.14)
    def _storm_post(im, dr, cs):
        dr.ellipse([10, 10, cs - 10, cs - 10], outline=(226, 178, 78, 255), width=14)
        dr.ellipse([26, 26, cs - 26, cs - 26], outline=(100, 220, 255, 255), width=6)
        cx = cs // 2
        bolt = [(cx + 20, 38), (cx - 42, cs // 2 - 10), (cx - 6, cs // 2 - 10), (cx - 26, cs - 40), (cx + 48, cs // 2 + 10), (cx + 10, cs // 2 + 10)]
        dr.polygon(bolt, fill=(140, 232, 255, 255), outline=(255, 255, 255, 255))
        for rx, ry in ((cs * 0.24, cs * 0.24), (cs * 0.76, cs * 0.24), (cs * 0.24, cs * 0.76), (cs * 0.76, cs * 0.76)):
            dr.ellipse([rx - 8, ry - 8, rx + 8, ry + 8], fill=(236, 190, 84, 255))
    atlas.add("storm_shield", make_shield_face(256, (38, 96, 148), "tribal", trim=(110, 220, 255)), metallic=0.25, roughness=0.55, post=_storm_post)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.0, shoulder_y=1.59, leg_x=0.162, arm_x=0.38)
    spec.elbow_y = spec.shoulder_y - 0.32
    spec.wrist_y = spec.shoulder_y - 0.62
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Earthfury chainmail cuirass (broad Orc V-taper + storm totem pendant)
    add_torso(g, rm, spec, R["chainmail"], R["plate"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.208, 0.146), chest_r=(0.286, 0.184), pecs=0.024, collar_style="plate")
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    g.add_torus((0, spec.shoulder_y - 0.16, 0.186), 0.058, 0.011, (0, 0, 1), W, b_ch, segs_R=24, region=R["gold"])
    g.add_cyl_rel((0.014, spec.shoulder_y - 0.115, 0.192), (-0.014, spec.shoulder_y - 0.205, 0.192), 0.011, 0.007, 6, W, b_ch, R["crystal_blue"])

    # Contoured mail kilt + blue war tabards
    g.add_revolve([(0.232, -0.25), (0.218, -0.11), (0.212, -0.01)], 28, W, b_h,
                  region=R["chainmail"], center=(0, spec.hip_y - 0.02, 0), scale_xz=(1, 0.74))
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.06, length=0.62, width=0.27, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.06, length=0.58, width=0.25, back=True)
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.44, bot_w=0.86)

    # Mail legs & sculpted Earthfury mail pauldrons (no double-stacked sphere blobs!)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["chainmail"], R["leather"], R["dark_leather"], R["gold"], style="mail")
        add_armored_arm(g, rm, st, spec, R["plate"], R["chainmail"], R["gold"], R["plain_cloth"], style="mail", s=1.02, pauldron_s=0.96)

    # Earthfury signature ivory wolf-fang tusks & storm crystal mounted cleanly onto the sculpted pauldron
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        with g.push(mat_translate(sx * (spec.arm_x + 0.015), spec.shoulder_y + 0.065, 0.01) @ mat_rot_z(sx * -0.22)):
            for side_z in (-0.095, 0.095):
                tp = [(sx * 0.03, 0.04, side_z * 0.85), (sx * 0.11, 0.15, side_z * 1.15), (sx * 0.095, 0.26, side_z * 1.2)]
                g.add_tube(tp, [0.028, 0.018, 0.003], 10, W, b_a, region=R["bone"])
            with g.push(mat_translate(sx * 0.03, 0.125, 0)):
                g.add_revolve([(0.0, -0.045), (0.034, -0.01), (0.030, 0.065), (0.0, 0.145)], 6, W, b_a, region=R["crystal_blue"])

    # Earthfury mail helm: blue-steel wolf/demon helm with curved side tusks + glowing blue eye visor strip
    hy = spec.head_y
    b_hd = rm.j("Head")
    # Face inside helm (orc-green skin visible around jaw)
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=0.98, jaw_w=0.092)
    # Orc lower tusks on shaman!
    for sx in (-1, 1):
        g.add_cyl_rel((sx * 0.052, hy - 0.09, 0.105), (sx * 0.05, hy - 0.045, 0.122), 0.016, 0.003, 8, W, b_hd, R["bone"])
    # Helm dome (open front face below eyes)
    g.add_revolve([(0.142, 0.02), (0.148, 0.09), (0.132, 0.15), (0.08, 0.2), (0.0, 0.21)],
                  28, W, b_hd, region=R["plate"], center=(0, hy, -0.005), scale_xz=(1.0, 1.1))
    # Brow visor band with blue glowing eye slit
    g.add_revolve([(0.15, 0.03), (0.152, 0.085)], 24, W, b_hd, region=R["dark_metal"], center=(0, hy, 0.0), scale_xz=(1.0, 1.12), start_angle=math.pi / 2 - 0.95, arc=1.9)
    for sx in (-1, 1):
        g.add_rounded_box((sx * 0.048, hy + 0.06, 0.152), (0.055, 0.016, 0.02), 0.004, W, b_hd, region=R["crystal_blue"])
    # Gold center crest fin with blue crystal on forehead
    g.add_rounded_box((0, hy + 0.15, 0.14), (0.03, 0.12, 0.03), 0.008, W, b_hd, region=R["gold"])
    g.add_sphere((0, hy + 0.12, 0.155), 0.022, W, b_hd, rings=8, segs=10, region=R["crystal_blue"])
    # Curved side horns on helm
    for sx in (-1, 1):
        hp = [(sx * 0.14, hy + 0.07, -0.02), (sx * 0.25, hy + 0.13, -0.03), (sx * 0.3, hy + 0.27, 0.0)]
        g.add_tube(hp, [0.042, 0.028, 0.004], 12, W, b_hd, region=R["bone"])
        # Blue storm beard braid hanging from chin
    bp = [(0, hy - 0.12, 0.1), (0, hy - 0.2, 0.11), (0, hy - 0.28, 0.1)]
    g.add_tube(bp, [0.036, 0.03, 0.012], 10, W, b_hd, region=R["hair"])
    g.add_torus((0, hy - 0.2, 0.11), 0.03, 0.01, (0, 1, 0), W, b_hd, region=R["gold"])

    # Doomhammer in right hand + Storm Totem Shield on left arm
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_doomhammer(g, rm, R))
    _record_weapon(rm, lambda: add_totem_shield(g, rm, R))
    finalize_class_clips(rm, spec, "sword_shield")
    return rm


CLASS_MODEL_BUILDERS = {
    "mage": build_mage,
    "priest": build_priest,
    "warrior": build_warrior,
    "rogue": build_rogue,
    "warlock": build_warlock,
    "paladin": build_paladin_class,
    "druid": build_druid,
    "shaman": build_shaman,
}
