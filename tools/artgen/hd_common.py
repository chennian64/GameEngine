"""Shared high-detail anatomical rig, body parts and weapon builders.

Coordinate conventions (bind pose, model space):
  +Y up, +Z forward, +X character's left? No: Right-hand rule with +Y up and +Z forward puts +X to character's LEFT!
  Let's check: in three.js/glTF standard character facing +Z: right side of character is at -X, left side is +X.
  However previous WCE models placed Arm_L at negative X and Arm_R at positive X.
  Keep Arm_L at -X, Arm_R at +X (character's left = -X, forward = +Z; consistent with camera looking from front-right).
  Rotation sign math (Rx(theta) on a downward limb (0,-L,0)):
    theta < 0 -> limb swings toward +Z (forward)   [arm raise, leg forward step, elbow flex]
    theta > 0 -> limb swings toward -Z (backward)  [knee flex, back kick]
  Rx(theta) on upward torso vector (0,+L,0):
    theta > 0 -> leans forward (+Z)                [torso lean forward = positive rx]
"""
from __future__ import annotations

import math
import numpy as np

from gltf_kit import (
    UVRegion,
    Geometry,
    RiggedModel,
    mat_rot_x,
    mat_rot_y,
    mat_rot_z,
    mat_translate,
    mix_col,
    quat_from_euler,
    quat_slerp,
    smoothstep,
    trs_matrix,
)

WHITE = np.array([1.0, 1.0, 1.0, 1.0], np.float32)


def scale_around(pivot, s):
    p = np.asarray(pivot, float)
    m = np.eye(4)
    m[:3, 3] = p * (1 - s)
    m[0, 0] = m[1, 1] = m[2, 2] = s
    return m


# ---------------------------------------------------------------------------
# Keyframe animation helpers
# ---------------------------------------------------------------------------

def sample_keys(keys, p):
    """Interpolate keyframe poses [(time_norm, pose_dict), ...] at normalized time p."""
    p = max(0.0, min(1.0, p))
    if p <= keys[0][0]:
        return keys[0][1]
    if p >= keys[-1][0]:
        return keys[-1][1]
    for i in range(len(keys) - 1):
        t0, k0 = keys[i]
        t1, k1 = keys[i + 1]
        if t0 <= p <= t1:
            u = (p - t0) / max(1e-8, t1 - t0)
            u = u * u * (3 - 2 * u)  # smoothstep ease
            out = {}
            all_j = set(k0.keys()) | set(k1.keys())
            for j in all_j:
                if j.startswith("__"):
                    v0 = np.asarray(k0.get(j, (0, 0, 0)), float)
                    v1 = np.asarray(k1.get(j, (0, 0, 0)), float)
                    out[j] = tuple((v0 * (1 - u) + v1 * u).tolist())
                else:
                    e0 = np.asarray(k0.get(j, (0, 0, 0)), float)
                    e1 = np.asarray(k1.get(j, (0, 0, 0)), float)
                    q = quat_slerp(quat_from_euler(*e0), quat_from_euler(*e1), u)
                    # convert quaternion back to Euler (Y*X*Z composition)
                    from gltf_kit import quat_to_mat
                    m = quat_to_mat(q)
                    # quat_from_euler does qy * qx * qz -> matrix M = Ry * Rx * Rz
                    # Rx*Rz has m[2][0] = -sin(rx), m[0][2], m[2][2] unaffected by ry? Standard extraction:
                    sy = m[0][2]
                    ry = math.asin(max(-1.0, min(1.0, sy)))
                    if abs(sy) < 0.99999:
                        rx = math.atan2(-m[1][2], m[2][2])
                        rz = math.atan2(-m[0][1], m[0][0])
                    else:
                        rx = math.atan2(m[2][1], m[1][1])
                        rz = 0.0
                    out[j] = (rx, ry, rz)
            return out
    return keys[-1][1]


def pose_lerp(a, b, t):
    t = max(0.0, min(1.0, t))
    out = {}
    for j in set(a) | set(b):
        out[j] = tuple(a.get(j, (0, 0, 0))[k] * (1 - t) + b.get(j, (0, 0, 0))[k] * t for k in range(3))
    return out


# ---------------------------------------------------------------------------
# Skeleton definition
# ---------------------------------------------------------------------------

class RigSpec:
    def __init__(self, hip_y=0.98, shoulder_y=1.56, leg_x=0.145, arm_x=0.34, scale_muscle=1.0):
        self.hip_y = hip_y
        self.shoulder_y = shoulder_y
        self.leg_x = leg_x
        self.arm_x = arm_x
        self.s = scale_muscle
        self.hip_z = 0.0
        self.knee_y = hip_y * 0.545
        self.shin_y = self.knee_y
        self.ankle_y = 0.115
        self.thigh_top_y = hip_y - 0.035
        self.foot_y = 0.10
        self.elbow_y = shoulder_y - 0.32
        self.wrist_y = shoulder_y - 0.62
        self.neck_y = shoulder_y + 0.065
        self.head_y = shoulder_y + 0.212


def create_biped_rig(rm: RiggedModel, spec: RigSpec, cape=True):
    rm.joint_names.clear()
    rm.parents.clear()
    rm.local_t.clear()
    rm.rest_t.clear()
    root = rm.add_joint("Root", (0, 0, 0))
    hips = rm.add_joint("Hips", (0, spec.hip_y, 0), root)
    spine = rm.add_joint("Spine", (0, spec.hip_y + (spec.shoulder_y - spec.hip_y) * 0.38, 0), hips)
    chest = rm.add_joint("Chest", (0, spec.hip_y + (spec.shoulder_y - spec.hip_y) * 0.68, 0), spine)
    neck = rm.add_joint("Neck", (0, spec.neck_y, 0.01), chest)
    head = rm.add_joint("Head", (0, spec.head_y - 0.07, 0.01), neck)

    # Character's left = negative X (Arm_L), right = positive X (Arm_R)
    for side_name, sx in (("L", -1.0), ("R", 1.0)):
        sh_x = sx * spec.arm_x
        clav = rm.add_joint(f"Clavicle_{side_name}", (sx * 0.09, spec.shoulder_y - 0.02, 0.01), chest)
        arm = rm.add_joint(f"Arm_{side_name}", (sh_x, spec.shoulder_y, 0.01), clav)
        fore = rm.add_joint(f"Forearm_{side_name}", (sh_x, spec.elbow_y, 0.01), arm)
        hand = rm.add_joint(f"Hand_{side_name}", (sh_x, spec.wrist_y, 0.01), fore)

        lx = sx * spec.leg_x
        thigh = rm.add_joint(f"Thigh_{side_name}", (lx, spec.thigh_top_y, 0.0), hips)
        shin = rm.add_joint(f"Shin_{side_name}", (lx, spec.knee_y, 0.0), thigh)
        foot = rm.add_joint(f"Foot_{side_name}", (lx, spec.ankle_y, 0.0), shin)
        rm.add_joint(f"Toe_{side_name}", (lx, 0.05, 0.17), foot)

    if cape:
        rm.add_joint("Cape_1", (0, spec.shoulder_y - 0.04, -0.17), chest)
        rm.add_joint("Cape_2", (0, spec.shoulder_y - 0.42, -0.20), rm.j("Cape_1"))
        rm.add_joint("Cape_3", (0, spec.shoulder_y - 0.82, -0.20), rm.j("Cape_2"))
    return spec


# ---------------------------------------------------------------------------
# Body part geometry (all use white vertex color so texture atlas shows true colors)
# ---------------------------------------------------------------------------

def add_muscle_limb(g: Geometry, pts, rx_radii, rz_radii, segs, color, weights, region, oval_scale=1.0):
    """Sweep elliptical cross-sections with anatomical radii along a path of points.
    `weights(t_along, p)` blends bones along length."""
    sections = []
    n = len(pts)
    up = np.array([0.0, 0.0, 1.0])
    for i, p in enumerate(pts):
        a = np.asarray(pts[max(0, i - 1)], float)
        b = np.asarray(pts[min(n - 1, i + 1)], float)
        t = b - a
        t /= max(1e-9, np.linalg.norm(t))
        u = np.cross(t, up)
        if np.linalg.norm(u) < 1e-4:
            u = np.cross(t, [1.0, 0, 0])
        u /= np.linalg.norm(u)
        v = np.cross(t, u)
        # Choose v to point roughly forward (+Z)
        if v[2] < 0:
            v = -v
        ring = []
        for k in range(segs):
            ang = 2 * math.pi * k / segs
            # slight muscle bulge profile around circumference
            r_x = rx_radii[i]
            r_z = rz_radii[i]
            off = math.cos(ang) * u * r_x + math.sin(ang) * v * r_z
            ring.append(np.asarray(p, float) + off)
        sections.append(ring)
    return g.add_loft(sections, color, weights, region=region, cap_start=True, cap_end=True)


def blend2(b0, b1, t, sharp=0.22):
    """Blend weights between bone b0 (t=0) and b1 (t=1) with transition width sharp."""
    w1 = float(smoothstep(0.5 - sharp, 0.5 + sharp, t))
    if w1 <= 0.001:
        return [(b0, 1.0)]
    if w1 >= 0.999:
        return [(b1, 1.0)]
    return [(b0, 1.0 - w1), (b1, w1)]


def add_hand(g: Geometry, rm: RiggedModel, hand_name, reg_skin, reg_glove, bone_hand,
             side, glove=False, claws=False, claw_reg=None, gauntlet=False, reg_metal=None, s=1.0):
    """Hand in Hand joint local frame: wrist at (0,0,0), fingers extend toward -Y, grip axis = Z."""
    jm = rm.joint_frame(hand_name)
    col = WHITE
    reg_palm = reg_glove if glove else reg_skin
    with g.push(jm):
        # Tapered anatomical palm (metacarpal pad)
        g.add_sphere((0, -0.044 * s, -0.004 * s), 1.0, col, bone_hand, rings=10, segs=14,
                     scale=(0.036 * s, 0.052 * s, 0.045 * s), region=reg_palm)
        # Sculpted gauntlet backplate + knuckle ridge for armored hands
        if gauntlet and reg_metal is not None:
            g.add_rounded_box((side * -0.027 * s, -0.042 * s, -0.004 * s), (0.022 * s, 0.080 * s, 0.084 * s),
                              0.009 * s, col, bone_hand, region=reg_metal)
            g.add_rounded_box((side * -0.032 * s, -0.074 * s, -0.002 * s), (0.018 * s, 0.020 * s, 0.086 * s),
                              0.007 * s, col, bone_hand, region=reg_metal)
        # Finger curl around grip axis Z centered at (0, -0.058*s, z_k)
        n_fingers = 4
        reg_f = reg_metal if (gauntlet and reg_metal is not None) else reg_palm
        for k in range(n_fingers):
            z_k = (0.030 - k * 0.0205) * s  # index to pinky along grip axis
            r_curl = (0.033 if not claws else 0.042) * s
            pts = []
            radii = []
            phis = np.linspace(-0.22, 3.25 if not claws else 2.65, 11)
            for ph in phis:
                rr = r_curl + (0.0 if not claws else 0.012 * (ph / 3.0))
                x = side * (-rr * math.cos(ph))
                y = -0.058 * s - rr * math.sin(ph) * 0.94
                y_off = -0.007 * (k / 3.0) * s
                pts.append((x, y + y_off, z_k))
                t_k = (ph - phis[0]) / (phis[-1] - phis[0])
                radii.append(((0.0125 if not claws else 0.012) - 0.0035 * t_k) * s)
            g.add_tube(pts, radii, 9, col, bone_hand, region=reg_f)
            if claws and claw_reg is not None:
                tip = np.array(pts[-1])
                prev = np.array(pts[-2])
                tang = tip - prev
                tang /= np.linalg.norm(tang)
                c_pts = [tip + tang * (0.055 * s * u) + np.array([side * -0.018 * u * u, -0.028 * u * u, 0.0]) * s
                         for u in np.linspace(0, 1, 8)]
                c_rad = [0.011 * s * (1 - u) ** 1.2 + 0.0008 for u in np.linspace(0, 1, 8)]
                g.add_tube(c_pts, c_rad, 8, col, bone_hand, region=claw_reg)

        # Thumb wrapping naturally across grip
        th_pts = [
            (side * -0.031 * s, -0.018 * s, 0.044 * s),
            (side * -0.020 * s, -0.045 * s, 0.062 * s),
            (side * 0.002 * s, -0.065 * s, 0.063 * s),
            (side * 0.022 * s, -0.072 * s, 0.052 * s),
        ]
        th_rad = [0.0165 * s, 0.0145 * s, 0.012 * s, 0.0095 * s]
        g.add_tube(th_pts, th_rad, 9, col, bone_hand, region=reg_f)


def _add_sculpted_pauldron(g: Geometry, center, sx, rad_scale, reg_plate, reg_trim, w_top, w_arm, style="plate"):
    """Solid closed thick beveled Warcraft-style pauldron via add_loft (100% outward normals on both L and R!)."""
    tilt = sx * -0.32  # slope gracefully outward over deltoid
    with g.push(mat_translate(center[0], center[1], center[2]) @ mat_rot_z(tilt)):
        # Build solid closed thick curved shoulder dome + flared rim using lofted rings from top apex -> flared lower lip
        # Using a full closed ring around the dome axis guarantees outward normals on BOTH sx=-1 and sx=+1!
        rx0 = 0.142 * rad_scale
        ry0 = 0.118 * rad_scale
        rz0 = 0.156 * rad_scale
        n_v = 11
        n_u = 28
        secs = []
        for iv in range(n_v):
            v = iv / (n_v - 1)
            th = 0.08 + v * 1.44  # apex -> lower outer rim
            flare = 1.0 + 0.14 * smoothstep(0.70, 1.0, v)
            ring = []
            for iu in range(n_u):
                ph = 2.0 * math.pi * iu / n_u
                ca, sa = math.cos(ph), math.sin(ph)
                # Taper inner torso-facing side slightly so it hugs the clavicle cleanly without clipping neck
                inward = 1.0 - 0.22 * max(0.0, -ca * sx)
                # Raised sculptural outer ridge running along the outer shoulder spine (ca*sx > 0)
                outer = max(0.0, ca * sx)
                ridge = 0.016 * rad_scale * (outer ** 3) * math.sin(v * math.pi)
                # Slight heroic downward point on the outer-side lower lip
                drop = -0.022 * rad_scale * (v ** 1.7) * outer
                x = ca * math.sin(th) * rx0 * flare * inward + sx * ridge
                y = math.cos(th) * ry0 + drop
                z = sa * math.sin(th) * rz0 * flare
                ring.append((x, y, z))
            secs.append(ring)

        g.add_loft(secs, WHITE, lambda t, p: w_top if t < 0.45 else w_arm, region=reg_plate, cap_start=True, cap_end=True)

        # Beveled gold trim rim hugging the exact lower lip of the solid pauldron
        rim_pts = secs[-1] + [secs[-1][0]]
        g.add_tube(rim_pts, [0.0105 * rad_scale] * len(rim_pts), 8, WHITE, w_arm, region=reg_trim)
        # Raised beveled gold crest bar sweeping over outer shoulder dome
        crest_pts = []
        for k in range(11):
            t_c = k / 10.0
            th_c = 0.10 + t_c * 1.40
            flare_c = 1.0 + 0.14 * smoothstep(0.70, 1.0, t_c)
            ridge_c = 0.018 * rad_scale * math.sin(t_c * math.pi)
            drop_c = -0.022 * rad_scale * (t_c ** 1.7)
            crest_pts.append((sx * (math.sin(th_c) * rx0 * flare_c + ridge_c + 0.005 * rad_scale),
                              math.cos(th_c) * ry0 + drop_c + 0.004 * rad_scale, 0.0))
        crest_r = [(0.0075 + 0.0045 * math.sin(math.pi * k / 10.0)) * rad_scale for k in range(11)]
        g.add_tube(crest_pts, crest_r, 8, WHITE, w_top, region=reg_trim)

        # 1 sleek solid overlapping lower shoulder lame hugging upper arm tightly (plate/hero only)
        if style in ("plate", "hero"):
            l_secs = []
            for lv in range(6):
                tv = lv / 5.0
                r_l = (0.118 + 0.010 * tv) * rad_scale
                y_l = -(0.048 + tv * 0.062) * rad_scale
                ring_l = []
                for iu in range(24):
                    ph = 2.0 * math.pi * iu / 24
                    ca, sa = math.cos(ph), math.sin(ph)
                    inw = 1.0 - 0.20 * max(0.0, -ca * sx)
                    ring_l.append((ca * r_l * inw, y_l - 0.012 * rad_scale * max(0.0, ca * sx) * tv, sa * r_l * 1.08))
                l_secs.append(ring_l)
            g.add_loft(l_secs, WHITE, w_arm, region=reg_plate, cap_start=True, cap_end=True)
            l_rim = l_secs[-1] + [l_secs[-1][0]]
            g.add_tube(l_rim, [0.007 * rad_scale] * len(l_rim), 7, WHITE, w_arm, region=reg_trim)


def add_armored_arm(g: Geometry, rm: RiggedModel, side_tag: str, spec: RigSpec,
                    reg_plate, reg_mail, reg_gold, reg_cloth, style="plate", s=1.0, pauldron_s=1.0):
    """Anatomical sculpted shoulder->hand arm with seamless deltoid bridge and style-specific armor."""
    b_arm = rm.j(f"Arm_{side_tag}")
    b_fore = rm.j(f"Forearm_{side_tag}")
    b_hand = rm.j(f"Hand_{side_tag}")
    b_chest = rm.j("Chest")
    sx = -1.0 if side_tag == "L" else 1.0

    sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
    el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
    wr = np.array([sx * spec.arm_x, spec.wrist_y, 0.01])
    n_up = 14
    # Subtle natural anatomical curve: shoulder slightly inset toward torso, elbow slightly back (-Z), wrist centered
    up_pts = []
    for i in range(n_up + 1):
        t = i / n_up
        p = sh + (el - sh) * t
        p[0] += sx * (-0.018 * (1.0 - t) ** 2)
        p[2] += -0.010 * math.sin(math.pi * t)
        up_pts.append(p)

    n_lo = 14
    lo_pts = []
    for i in range(n_lo + 1):
        t = i / n_lo
        p = el + (wr - el) * t
        p[2] += 0.008 * math.sin(math.pi * t)
        lo_pts.append(p)

    def up_w(t, p):
        if t < 0.24:
            return blend2(b_chest, b_arm, t / 0.24, 0.45)
        return blend2(b_arm, b_fore, smoothstep(0.74, 1.0, t) * 0.85, 0.35)

    def lo_w(t, p):
        if t < 0.22:
            return blend2(b_arm, b_fore, 0.65 + t / 0.22 * 0.35, 0.3)
        return blend2(b_fore, b_hand, smoothstep(0.80, 1.0, t) * 0.75, 0.25)

    # Seamless anatomical deltoid-to-torso shoulder joint bridge (prevents armpit gaps!)
    reg_up = reg_mail if style in ("plate", "hero", "mail") else reg_cloth
    g.add_sphere((sh[0] - sx * 0.032 * s, sh[1] - 0.008 * s, sh[2]), 0.095 * s, WHITE,
                 [(b_chest, 0.48), (b_arm, 0.52)], rings=10, segs=16, scale=(1.12, 0.96, 1.04), region=reg_up)

    # Anatomical upper arm (deltoid swell at top -> bicep/tricep fullness -> tapered elbow)
    rx_up = []
    rz_up = []
    for i in range(n_up + 1):
        t = i / n_up
        delt = 0.018 * math.exp(-((t - 0.14) ** 2) / 0.035)
        bicep = 0.014 * math.exp(-((t - 0.50) ** 2) / 0.065)
        base_r = 0.074 - 0.018 * t + delt + bicep
        rx_up.append(base_r * 0.96 * s)
        rz_up.append(base_r * 1.05 * s)
    add_muscle_limb(g, up_pts, rx_up, rz_up, 18, WHITE, up_w, reg_up)

    # Anatomical forearm (muscular upper brachioradialis -> slender tapered wrist)
    rx_lo = []
    rz_lo = []
    for i in range(n_lo + 1):
        t = i / n_lo
        swell = 0.013 * math.exp(-((t - 0.25) ** 2) / 0.06)
        base_r = 0.060 - 0.020 * t + swell
        rx_lo.append(base_r * 0.96 * s)
        rz_lo.append(base_r * 1.06 * s)
    reg_lo_base = reg_mail if style in ("plate", "hero", "mail") else reg_cloth
    add_muscle_limb(g, lo_pts, rx_lo, rz_lo, 18, WHITE, lo_w, reg_lo_base)

    # Forearm armor / bracers by style
    if style in ("plate", "hero"):
        # Sculpted elbow couter (pointed outer wing + rounded cap)
        ew = blend2(b_arm, b_fore, 0.5, 0.35)
        with g.push(mat_translate(el[0], el[1], el[2])):
            g.add_sphere((sx * 0.012 * s, 0.0, -0.022 * s), 0.066 * s, WHITE, ew, rings=10, segs=16,
                         scale=(1.02, 0.95, 1.16), region=reg_plate)
            with g.push(mat_translate(sx * 0.062 * s, 0.005 * s, -0.012 * s) @ mat_rot_z(sx * -0.25)):
                g.add_sphere((0, 0, 0), 0.044 * s, WHITE, ew, rings=8, segs=12, scale=(0.42, 1.35, 1.12), region=reg_gold)
        # Fluted tapered vambrace plate along forearm
        vb_pts = [el + (wr - el) * (0.14 + 0.72 * (i / 12)) for i in range(13)]
        vb_rx = [(0.070 - 0.019 * (i / 12) + 0.005 * math.sin(math.pi * i / 12)) * s for i in range(13)]
        add_muscle_limb(g, vb_pts, vb_rx, [r * 1.08 for r in vb_rx], 20, WHITE, lo_w, reg_plate)
        for t_c, rr in ((0.16, 0.071), (0.85, 0.054)):
            c = el + (wr - el) * t_c
            g.add_torus((c[0], c[1], c[2]), rr * s, 0.0065 * s, (0, 1, 0), WHITE, lo_w(t_c, c), segs_R=24, segs_r=8, region=reg_gold)
    elif style in ("mail", "ranger", "leather"):
        # Tapered leather/mail forearm bracer with trim straps
        vb_pts = [el + (wr - el) * (0.28 + 0.58 * (i / 10)) for i in range(11)]
        vb_rx = [(0.064 - 0.016 * (i / 10)) * s for i in range(11)]
        add_muscle_limb(g, vb_pts, vb_rx, [r * 1.06 for r in vb_rx], 18, WHITE, lo_w, reg_plate)
        for t_c, rr in ((0.30, 0.064), (0.84, 0.050)):
            c = el + (wr - el) * t_c
            g.add_torus((c[0], c[1], c[2]), rr * s, 0.0055 * s, (0, 1, 0), WHITE, lo_w(t_c, c), segs_R=22, segs_r=7, region=reg_gold)

    # Shoulder armor / mantle strictly tailored to armor class (eliminating universal bowl pauldrons!)
    if pauldron_s > 0.01:
        w_top = [(b_arm, 0.78), (b_chest, 0.22)]
        if style in ("plate", "hero"):
            p_c = np.array([sx * (spec.arm_x + 0.005), spec.shoulder_y + 0.032, 0.01])
            _add_sculpted_pauldron(g, p_c, sx, s * pauldron_s * (1.06 if style == "hero" else 0.98),
                                   reg_plate, reg_gold, w_top, b_arm, style=style)
        elif style == "mail":
            p_c = np.array([sx * (spec.arm_x + 0.002), spec.shoulder_y + 0.026, 0.01])
            _add_sculpted_pauldron(g, p_c, sx, s * pauldron_s * 0.88,
                                   reg_plate, reg_gold, w_top, b_arm, style="mail")
        elif style in ("ranger", "leather"):
            # Sleek solid contoured leather shoulder pad hugging outer deltoid via add_loft (100% outward normals!)
            p_c = np.array([sx * (spec.arm_x - 0.005), spec.shoulder_y + 0.018, 0.01])
            rad_s = s * pauldron_s * 0.84
            with g.push(mat_translate(p_c[0], p_c[1], p_c[2]) @ mat_rot_z(sx * -0.40)):
                secs = []
                for iv in range(8):
                    v = iv / 7.0
                    th = 0.10 + v * 1.25
                    ring = []
                    for iu in range(22):
                        ph = 2.0 * math.pi * iu / 22
                        ca, sa = math.cos(ph), math.sin(ph)
                        inw = 1.0 - 0.22 * max(0.0, -ca * sx)
                        ring.append((ca * math.sin(th) * 0.122 * rad_s * inw,
                                     math.cos(th) * 0.090 * rad_s,
                                     sa * math.sin(th) * 0.136 * rad_s))
                    secs.append(ring)
                g.add_loft(secs, WHITE, lambda t, p: w_top if t < 0.45 else b_arm, region=reg_plate, cap_start=True, cap_end=True)
                lrim = secs[-1] + [secs[-1][0]]
                g.add_tube(lrim, [0.006 * rad_s] * len(lrim), 7, WHITE, b_arm, region=reg_gold)
        elif style == "cloth":
            # Soft tailored cloth shoulder cap via solid add_loft with delicate gold trim
            p_c = np.array([sx * (spec.arm_x - 0.010), spec.shoulder_y + 0.014, 0.01])
            rad_s = s * pauldron_s * 0.82
            with g.push(mat_translate(p_c[0], p_c[1], p_c[2]) @ mat_rot_z(sx * -0.44)):
                secs = []
                for iv in range(8):
                    v = iv / 7.0
                    th = 0.10 + v * 1.15
                    ring = []
                    for iu in range(20):
                        ph = 2.0 * math.pi * iu / 20
                        ca, sa = math.cos(ph), math.sin(ph)
                        inw = 1.0 - 0.22 * max(0.0, -ca * sx)
                        ring.append((ca * math.sin(th) * 0.114 * rad_s * inw,
                                     math.cos(th) * 0.082 * rad_s,
                                     sa * math.sin(th) * 0.126 * rad_s))
                    secs.append(ring)
                g.add_loft(secs, WHITE, lambda t, p: w_top if t < 0.5 else b_arm, region=reg_plate, cap_start=True, cap_end=True)
                crim = secs[-1] + [secs[-1][0]]
                g.add_tube(crim, [0.005 * rad_s] * len(crim), 6, WHITE, b_arm, region=reg_gold)

    # Hand
    is_glove = style in ("ranger", "leather", "mail")
    add_hand(g, rm, f"Hand_{side_tag}", rm._reg["skin"], reg_plate if is_glove else rm._reg["skin"], b_hand,
             side=sx, glove=is_glove, gauntlet=style in ("plate", "hero"), reg_metal=reg_plate, s=s)


def trs_scale(sx, sy, sz):
    m = np.eye(4)
    m[0, 0], m[1, 1], m[2, 2] = sx, sy, sz
    return m


def add_leg(g: Geometry, rm: RiggedModel, side_tag: str, spec: RigSpec,
            reg_plate, reg_cloth, reg_leather, reg_gold, style="plate", s=1.0):
    b_thigh = rm.j(f"Thigh_{side_tag}")
    b_shin = rm.j(f"Shin_{side_tag}")
    b_foot = rm.j(f"Foot_{side_tag}")
    b_hips = rm.j("Hips")
    b_toe = rm.j(f"Toe_{side_tag}")
    sx = -1.0 if side_tag == "L" else 1.0
    lx = sx * spec.leg_x

    hip_p = np.array([lx, spec.thigh_top_y, 0.0])
    knee_p = np.array([lx, spec.knee_y, 0.012 * s])
    ankle_p = np.array([lx, spec.ankle_y, -0.006 * s])

    n_th = 14
    th_pts = []
    for i in range(n_th + 1):
        t = i / n_th
        p = hip_p + (knee_p - hip_p) * t
        # Subtle anatomical quadriceps front sweep
        p[2] += 0.010 * math.sin(math.pi * t) * s
        th_pts.append(p)

    def th_w(t, p):
        if t < 0.20:
            return blend2(b_hips, b_thigh, t / 0.20, 0.5)
        return blend2(b_thigh, b_shin, smoothstep(0.74, 1.0, t) * 0.8, 0.35)

    # Sculpted athletic thigh (tapers cleanly toward knee, never bloats into inner neighbor thigh)
    rx_t = []
    rz_t = []
    for i in range(n_th + 1):
        t = i / n_th
        quad = 0.012 * math.exp(-((t - 0.36) ** 2) / 0.08)
        base_r = (0.106 - 0.030 * t + quad) * s
        rx_t.append(base_r * 0.96)
        rz_t.append(base_r * 1.08)
    reg_th = reg_plate if style in ("plate", "hero", "mail") else reg_cloth
    add_muscle_limb(g, th_pts, rx_t, rz_t, 20, WHITE, th_w, reg_th)

    n_sh = 14
    sh_pts = []
    for i in range(n_sh + 1):
        t = i / n_sh
        p = knee_p + (ankle_p - knee_p) * t
        # Natural calf curve backward on upper shin
        p[2] -= 0.014 * math.exp(-((t - 0.32) ** 2) / 0.06) * s
        sh_pts.append(p)

    def sh_w(t, p):
        return blend2(b_thigh, b_shin, 0.78 + 0.22 * min(1, t / 0.2), 0.3) if t < 0.2 else blend2(b_shin, b_foot, smoothstep(0.82, 1.0, t) * 0.6, 0.25)

    # Sculpted shin / greave with gastrocnemius calf contour -> refined ankle
    rx_s = []
    rz_s = []
    for i in range(n_sh + 1):
        t = i / n_sh
        calf = 0.020 * math.exp(-((t - 0.30) ** 2) / 0.055)
        base_r = (0.078 - 0.024 * t + calf) * s
        rx_s.append(base_r * 0.96)
        rz_s.append(base_r * 1.08)
    boot_reg = reg_plate if style in ("plate", "hero", "mail") else reg_leather
    add_muscle_limb(g, sh_pts, rx_s, rz_s, 20, WHITE, sh_w, boot_reg)

    # Sculpted Poleyn (knee guard) with beveled crest & outer flange for armored legs
    if style in ("plate", "hero", "mail"):
        kw = blend2(b_thigh, b_shin, 0.5, 0.35)
        with g.push(mat_translate(knee_p[0], knee_p[1], knee_p[2] + 0.044 * s)):
            g.add_sphere((0, 0.008 * s, 0), 0.068 * s, WHITE, kw, rings=12, segs=18, scale=(1.02, 1.15, 0.85), region=reg_plate)
            # Pointed central ridge crest
            g.add_tube([(0, 0.068 * s, 0.015 * s), (0, 0.01 * s, 0.058 * s), (0, -0.056 * s, 0.024 * s)],
                       [0.006 * s, 0.010 * s, 0.006 * s], 8, WHITE, kw, region=reg_gold)
            # Sculpted outer fan-wing flange
            with g.push(mat_translate(sx * 0.068 * s, 0.008 * s, -0.015 * s) @ mat_rot_z(sx * -0.18)):
                g.add_sphere((0, 0, 0), 0.050 * s, WHITE, kw, rings=8, segs=12, scale=(0.35, 1.25, 0.95), region=reg_gold)
        # Fluted greave top cuff & ankle collar trim
        for t_g, rr in ((0.16, 0.086), (0.86, 0.060)):
            c = knee_p + (ankle_p - knee_p) * t_g
            g.add_torus((c[0], c[1], c[2]), rr * s, 0.0065 * s, (0, 1, 0), WHITE, sh_w(t_g, c), segs_R=24, segs_r=8, region=reg_gold)
    else:
        # Folded leather boot top cuff below knee
        c_top = sh_pts[3]
        g.add_revolve([(0.086 * s, -0.035 * s), (0.094 * s, 0.015 * s), (0.088 * s, 0.042 * s)], 20,
                      WHITE, sh_w(0.22, c_top), region=reg_leather, center=(c_top[0], c_top[1], c_top[2]), scale_xz=(0.98, 1.06))
        g.add_torus((c_top[0], c_top[1] + 0.036 * s, c_top[2]), 0.089 * s, 0.005 * s, (0, 1, 0),
                    WHITE, sh_w(0.22, c_top), segs_R=20, segs_r=7, region=reg_gold)

    # Sculpted continuous Boot / Sabaton loft (replaces 4 caterpillar spheres!)
    fw = [(b_shin, 0.14), (b_foot, 0.86)]
    with g.push(mat_translate(lx, spec.foot_y, 0.0)):
        # Continuous anatomical foot shell swept from heel (-Z) -> arch/instep -> tapered toe (+Z)
        # Cross sections along Z: (z, y_bot, y_top, half_w)
        boot_prof = [
            (-0.075, -0.034, 0.042, 0.056),
            (-0.040, -0.036, 0.068, 0.064),
            (0.010,  -0.036, 0.070, 0.066),
            (0.075,  -0.036, 0.044, 0.068),
            (0.145,  -0.035, 0.028, 0.062),
            (0.205,  -0.032, 0.016, 0.046),
            (0.242,  -0.024, 0.004, 0.020),
        ]
        secs = []
        for z_b, yb, yt, hw in boot_prof:
            yc = 0.5 * (yb + yt)
            hy = 0.5 * (yt - yb)
            ring = []
            for k in range(18):
                ang = 2 * math.pi * k / 18
                ca, sa = math.cos(ang), math.sin(ang)
                # Flatten sole bottom cleanly, arch top slightly peaked for armored sabaton feel
                y_v = yb if sa < -0.55 else (yc + sa * hy * (1.0 + 0.12 * max(0.0, sa)))
                ring.append((ca * hw * s, y_v * s, z_b * s))
            secs.append(ring)

        def boot_w(t, p):
            return fw if t < 0.55 else blend2(b_foot, b_toe, (t - 0.55) / 0.45 * 0.5, 0.35)

        g.add_loft(secs, WHITE, boot_w, region=boot_reg, cap_start=True, cap_end=True)

        # Articulated sabaton toe-cap trim bands for plate/hero/mail
        if style in ("plate", "hero", "mail"):
            for z_band, y_band, r_band in ((0.085, 0.012, 0.058), (0.145, 0.002, 0.050)):
                pts_b = []
                for k in range(11):
                    a = -0.55 * math.pi + k * (1.10 * math.pi / 10.0)
                    pts_b.append((math.sin(a) * r_band * 1.15 * s, (y_band + math.cos(a) * 0.032) * s, z_band * s))
                g.add_tube(pts_b, [0.0055 * s] * 11, 6, WHITE, [(b_foot, 0.8), (b_toe, 0.2)], region=reg_gold)

        # Beveled dark sole & heel tread
        g.add_rounded_box((0, -0.044 * s, 0.075 * s), (0.126 * s, 0.022 * s, 0.305 * s), 0.007 * s, WHITE,
                          [(b_foot, 0.88), (b_toe, 0.12)], region=reg_leather)
        g.add_rounded_box((0, -0.050 * s, -0.025 * s), (0.118 * s, 0.016 * s, 0.095 * s), 0.006 * s, WHITE,
                          [(b_foot, 1.0)], region=reg_leather)


def add_torso(g: Geometry, rm: RiggedModel, spec: RigSpec, reg_cuirass, reg_plackart, reg_gold,
              reg_tabard, reg_mail, reg_leather, bust=0.0, waist_r=(0.205, 0.145), chest_r=(0.255, 0.17),
              belly_drop=0.0, pecs=0.0, collar_style="auto"):
    """Heroic sculpted anatomical torso (V-taper, natural S-curve, shoulder slope, refined collar & belt)."""
    b_hips = rm.j("Hips")
    b_spine = rm.j("Spine")
    b_chest = rm.j("Chest")
    b_neck = rm.j("Neck")
    y0 = spec.hip_y - 0.105
    y1 = spec.shoulder_y + 0.045
    n_y = 30
    ys = np.linspace(y0, y1, n_y + 1)

    # Infer armor collar feel smoothly if caller uses legacy signature
    if collar_style == "auto":
        if pecs >= 0.018:
            collar_style = "plate"
        elif reg_cuirass == reg_plackart and reg_cuirass == reg_tabard:
            collar_style = "cloth"
        else:
            collar_style = "leather"

    def torso_w(u, v, p):
        yy = p[1]
        w_hips = 1.0 - smoothstep(spec.hip_y + 0.02, spec.hip_y + 0.18, yy)
        w_chest = smoothstep(spec.hip_y + 0.26, spec.chest_y_blend if hasattr(spec, "chest_y_blend") else spec.shoulder_y - 0.12, yy)
        w_neck = smoothstep(spec.neck_y - 0.04, spec.neck_y + 0.08, yy)
        w_mid = max(0.0, 1.0 - w_hips - w_chest)
        s = w_hips + w_mid + w_chest
        out = []
        if w_hips > 0.01:
            out.append((b_hips, w_hips / s))
        if w_mid > 0.01:
            out.append((b_spine, w_mid / s))
        if w_chest > 0.01:
            out.append((b_chest, w_chest / s))
        if w_neck > 0.01:
            out.append((b_neck, w_neck * 0.45))
        return out

    # Sculpted athletic V-taper profile with pelvis flare, defined waist pinch, broad ribcage, rounded shoulder slope
    def rx_at(yy):
        t = (yy - y0) / (y1 - y0)
        if t < 0.22:
            # Pelvis/hips slightly fuller than waist
            k = t / 0.22
            return waist_r[0] * (1.06 - 0.17 * smoothstep(0.0, 1.0, k))
        if t < 0.36:
            # Cinched athletic waist
            k = (t - 0.22) / 0.14
            return waist_r[0] * (0.89 - 0.02 * math.sin(math.pi * k))
        if t < 0.86:
            # Broad heroic ribcage / lat V-taper flare
            k = (t - 0.36) / 0.50
            return waist_r[0] * 0.89 + (chest_r[0] * 1.03 - waist_r[0] * 0.89) * (smoothstep(0.0, 1.0, k) ** 0.82)
        # Smooth anatomical trapezius shoulder slope rounding cleanly into neck base!
        k = (t - 0.86) / 0.14
        return chest_r[0] * 1.03 * (1.0 - 0.54 * (k ** 1.7))

    def rz_at(yy):
        t = (yy - y0) / (y1 - y0)
        if t < 0.24:
            k = t / 0.24
            return waist_r[1] * (1.04 - 0.12 * smoothstep(0.0, 1.0, k))
        if t < 0.38:
            return waist_r[1] * 0.92
        if t < 0.86:
            k = (t - 0.38) / 0.48
            return waist_r[1] * 0.92 + (chest_r[1] * 1.02 - waist_r[1] * 0.92) * (smoothstep(0.0, 1.0, k) ** 0.85)
        k = (t - 0.86) / 0.14
        return chest_r[1] * 1.02 * (1.0 - 0.44 * (k ** 1.6))

    sections = []
    for i, yy in enumerate(ys):
        t = (yy - y0) / (y1 - y0)
        rx = rx_at(yy)
        rz = rz_at(yy)
        # Subtle natural spinal S-curve along Z (proud chest, gentle lumbar hollow at lower back)
        z_curve = -0.012 * math.sin(math.pi * (t - 0.22) * 1.35)
        ring = []
        for k in range(36):
            ang = 2 * math.pi * k / 36
            ca, sa = math.cos(ang), math.sin(ang)  # ca -> X, sa -> Z (front at sa=+1)
            front = max(0.0, sa)
            back = max(0.0, -sa)
            # Sculpted pectoral plates / heroic breastplate keel + central sternum line
            pec_h = math.exp(-((yy - (spec.shoulder_y - 0.15)) ** 2) / 0.011)
            pec_lobe = (pecs + 0.008) * pec_h * (0.45 + 0.55 * (1.0 - math.exp(-(ca ** 2) / 0.06))) * (1.0 - 0.35 * ca ** 4)
            # Tapered breastplate central keel ridge (proud on armored chests)
            keel = (0.020 if pecs >= 0.015 else 0.008) * math.exp(-((yy - (spec.shoulder_y - 0.19)) ** 2) / 0.028) * math.exp(-(ca ** 2) / 0.03)
            # Subtle upper-back shoulder blade fullness & spinal groove
            scapula = 0.012 * math.exp(-((yy - (spec.shoulder_y - 0.14)) ** 2) / 0.014) * (1.0 - math.exp(-(ca ** 2) / 0.04)) * back
            lumbar = -0.014 * math.exp(-((yy - (spec.hip_y + 0.14)) ** 2) / 0.016) * back
            belly = belly_drop * math.exp(-((yy - (spec.hip_y + 0.14)) ** 2) / 0.02) * front
            x = ca * rx
            z = z_curve + sa * rz + (pec_lobe + keel + belly) * (front ** 1.8) - (scapula + lumbar) * (back ** 1.6)
            ring.append((x, yy, z))
        sections.append(ring)
    g.add_loft(sections, WHITE, lambda t, p: torso_w(0, t, p), region=reg_cuirass)

    # Low, contoured style-aware collar / gorget (leaves neck & jawline clean and heroic!)
    if collar_style == "plate":
        # Sleek contoured beveled armored gorget hugging the clavicles
        with g.push(mat_translate(0, spec.shoulder_y + 0.018, 0.006)):
            g.add_revolve([(0.155, -0.030), (0.142, 0.005), (0.105, 0.036), (0.092, 0.048)], 28, WHITE,
                          lambda u, v, p: [(b_chest, 0.78), (b_neck, 0.22)], region=reg_plackart, scale_xz=(1.14, 0.96))
            g.add_torus((0, 0.048, 0), 0.094, 0.0065, (0, 1, 0), WHITE, [(b_chest, 0.75), (b_neck, 0.25)], segs_R=28, segs_r=8, region=reg_gold)
        # Subtle curved gold collar trim tracing clavicle neckline
        neck_pts = []
        for k in range(19):
            a = -0.15 * math.pi + (k / 18.0) * 1.30 * math.pi
            dip = -0.026 * max(0.0, math.sin(a)) ** 2
            neck_pts.append((math.cos(a) * 0.142, spec.shoulder_y + 0.015 + dip, math.sin(a) * 0.125 + 0.006))
        g.add_tube(neck_pts, [0.0075] * 19, 8, WHITE, b_chest, region=reg_gold)
    elif collar_style in ("leather", "cloth"):
        # Tailored low V-trim neckline collar (no bulky metal tube!)
        neck_pts = []
        for k in range(21):
            a = -0.25 * math.pi + (k / 20.0) * 1.50 * math.pi
            dip = -0.036 * max(0.0, math.sin(a)) ** 1.8
            neck_pts.append((math.cos(a) * 0.118, spec.shoulder_y + 0.034 + dip, math.sin(a) * 0.105 + 0.006))
        g.add_tube(neck_pts, [0.0085] * 21, 8, WHITE, [(b_chest, 0.8), (b_neck, 0.2)], region=reg_gold)

    # Refined contoured layered waist belt + sculpted multi-piece ornate buckle
    belt_y = spec.hip_y - 0.01
    b_rx, b_rz = waist_r[0] * 0.96, waist_r[1] * 0.99
    bw_w = lambda u, v, p: [(b_hips, 0.82), (b_spine, 0.18)]
    g.add_revolve([(b_rx, -0.042), (b_rx * 1.05, -0.034), (b_rx * 1.05, 0.034), (b_rx, 0.042)], 32,
                  WHITE, bw_w, region=reg_leather, center=(0, belt_y, 0), scale_xz=(1.0, b_rz / b_rx))
    # Subtle gold top & bottom belt piping
    for dy_p in (-0.036, 0.036):
        with g.push(mat_translate(0, belt_y + dy_p, 0) @ trs_scale(1.0, 1.0, b_rz / b_rx)):
            g.add_torus((0, 0, 0), b_rx * 1.045, 0.005, (0, 1, 0), WHITE, [(b_hips, 0.82), (b_spine, 0.18)], segs_R=32, segs_r=6, region=reg_gold)
    # Sculpted ornate front buckle (beveled outer frame + recessed dark core + crest diamond)
    with g.push(mat_translate(0, belt_y, b_rz * 1.05 + 0.010)):
        g.add_rounded_box((0, 0, 0), (0.098, 0.082, 0.022), 0.008, WHITE, b_hips, region=reg_gold)
        g.add_rounded_box((0, 0, 0.009), (0.064, 0.048, 0.014), 0.005, WHITE, b_hips, region=reg_leather)
        g.add_sphere((0, 0, 0.017), 0.018, WHITE, b_hips, rings=8, segs=10, scale=(1.0, 1.2, 0.45), region=reg_gold)
    # Sleek hip clasp plates (4 sculpted rectangular studs at front-sides/back-sides)
    for ang_s in (-0.65, 0.65, 2.35, -2.35):
        sx_b = math.sin(ang_s) * (b_rx * 1.05 + 0.004)
        sz_b = math.cos(ang_s) * (b_rz * 1.05 + 0.004)
        with g.push(mat_translate(sx_b, belt_y, sz_b) @ mat_rot_y(ang_s)):
            g.add_rounded_box((0, 0, 0), (0.030, 0.056, 0.014), 0.004, WHITE, b_hips, region=reg_gold)


def add_tabard(g: Geometry, rm: RiggedModel, spec: RigSpec, reg_tabard, top_y=None, length=0.72, width=0.28, back=False):
    """Flowing double-sided pleated cloth tabard hanging gracefully from waist with crisp drape."""
    b_hips = rm.j("Hips")
    b_spine = rm.j("Spine")
    b_chest = rm.j("Chest")
    ty = top_y if top_y is not None else spec.hip_y + 0.01
    sign_z = -1.0 if back else 1.0
    nu, nv = 18, 20

    def wp(u, v):
        y = ty - v * length
        # Elegant slight flare toward beveled hem
        half_w = width * (0.48 + 0.16 * smoothstep(0.0, 1.0, v))
        x = (u * 2 - 1) * half_w
        pleat = 0.010 * math.sin((u * 2 - 1) * math.pi * 3.5) * (0.15 + 0.85 * v)
        curve = 0.022 * (1 - (u * 2 - 1) ** 2)
        z = sign_z * (0.164 + curve + 0.042 * v + pleat)
        return (x, y, z)

    def tab_w(u, v):
        wc = max(0.0, 1.0 - v * 4.0) * 0.45
        ws = max(0.0, 1.0 - v * 2.2) * (1.0 - wc)
        wh = 1.0 - wc - ws
        out = [(b_hips, wh)]
        if ws > 0.01:
            out.append((b_spine, ws))
        if wc > 0.01:
            out.append((b_chest, wc))
        return out

    g.add_surface(wp, None, nu, nv, WHITE, lambda u, v, p: tab_w(u, v), region=reg_tabard)
    # Inner lining slightly offset inward so side/back views show real cloth thickness
    def wp_in(u, v):
        x, y, z = wp(u, v)
        return (x, y, z - sign_z * 0.006)
    g.add_surface(wp_in, None, nu, nv, shade_cape(), lambda u, v, p: tab_w(u, v), region=reg_tabard)


def add_cape(g: Geometry, rm: RiggedModel, spec: RigSpec, reg_cape, length=1.35, top_w=0.46, bot_w=0.88):
    """Multi-jointed flowing cape with shoulder mantle clasps, deep natural drapery folds & inner lining."""
    b1, b2, b3 = rm.j("Cape_1"), rm.j("Cape_2"), rm.j("Cape_3")
    b_chest = rm.j("Chest")
    top_y = spec.shoulder_y - 0.015
    nu, nv = 32, 28

    def cape_p(u, v):
        uu = u * 2.0 - 1.0
        y = top_y - v * length
        # Graceful S-bell drape rather than stiff trapezoid
        w = top_w + (bot_w - top_w) * (smoothstep(0.0, 1.0, v) ** 0.85)
        x = uu * w * 0.5
        # Multi-harmonic natural fabric pleats deepening smoothly toward hem
        pleat = (0.024 * math.sin(uu * math.pi * 4.5) + 0.010 * math.cos(uu * math.pi * 7.5)) * (0.12 + 0.88 * v)
        billow = -(0.095 + 0.19 * v + 0.065 * math.sin(v * math.pi)) - 0.055 * (1.0 - uu * uu)
        # Hug shoulders smoothly near top edge so cape anchors naturally onto upper back
        shoulder_wrap = 0.085 * ((1.0 - v) ** 2.2) * (abs(uu) ** 2.4)
        return (x, y + shoulder_wrap * 0.35, billow + pleat + shoulder_wrap * 0.8)

    def cape_w(u, v):
        if v < 0.08:
            return [(b_chest, 0.55), (b1, 0.45)]
        t = (v - 0.08) / 0.92 * 2.2
        if t < 1:
            return blend2(b1, b2, t, 0.3)
        return blend2(b2, b3, min(1.0, t - 1.0), 0.3)

    g.add_surface(cape_p, None, nu, nv, WHITE, lambda u, v, p: cape_w(u, v), region=reg_cape)

    def cape_in(u, v):
        x, y, z = cape_p(u, v)
        return (x, y, z + 0.007)
    g.add_surface(cape_in, None, nu, nv, shade_cape(), lambda u, v, p: cape_w(u, v), region=reg_cape)

    # Sculpted shoulder clasp medallions anchoring cape front-straps if gold region exists
    if hasattr(rm, "_reg") and "gold" in rm._reg:
        reg_clasp = rm._reg["gold"]
        for sx in (-1.0, 1.0):
            g.add_sphere((sx * 0.165, spec.shoulder_y - 0.035, 0.125), 0.022, WHITE, b_chest,
                         rings=8, segs=12, scale=(1.0, 1.0, 0.45), region=reg_clasp)
            # Subtle clasp chain/strap sweeping over shoulder to cape top
            s_pts = [
                (sx * 0.165, spec.shoulder_y - 0.035, 0.120),
                (sx * 0.195, spec.shoulder_y + 0.035, 0.020),
                (sx * (top_w * 0.44), top_y - 0.01, -0.105),
            ]
            g.add_tube(s_pts, [0.007, 0.007, 0.007], 6, WHITE, b_chest, region=reg_clasp)


def shade_cape():
    return np.array([0.85, 0.85, 0.85, 1.0], np.float32)


def ground_clamp_clip(rm: RiggedModel, clip_name: str, min_y: float = 0.012):
    """Evaluate LBS-skinned vertices at every exported keyframe and lift Root so minY >= min_y exactly."""
    clip = rm.clips[clip_name]
    times = clip["times"]
    n_f = len(times)
    n_j = len(rm.joint_names)
    root_jn = rm.joint_names[0]
    root_trans = clip["trans"][root_jn].copy()

    pos = np.asarray(rm.geo.pos, dtype=np.float64)
    jts = np.asarray(rm.geo.joints, dtype=np.int32)
    wts = np.asarray(rm.geo.weights, dtype=np.float64)

    ibm_inv = []
    for i in range(n_j):
        m = rm.rest_world_matrix(i)
        inv = np.eye(4)
        inv[:3, 3] = -m[:3, 3]
        ibm_inv.append(inv)

    needs = np.zeros(n_f, dtype=np.float64)
    for fi in range(n_f):
        loc_mats = []
        for i in range(n_j):
            jn = rm.joint_names[i]
            tr = clip["trans"][jn][fi].copy()
            if jn == root_jn:
                tr = root_trans[fi]
            q = clip["rot"][jn][fi]
            loc_mats.append(trs_matrix(tr, q))
        glob = [None] * n_j
        for i in range(n_j):
            glob[i] = loc_mats[i] if rm.parents[i] < 0 else glob[rm.parents[i]] @ loc_mats[i]
        y_pose = np.zeros(len(pos), dtype=np.float64)
        for k in range(4):
            wk = wts[:, k]
            for b in np.unique(jts[:, k][wk > 1e-6]):
                sel = (jts[:, k] == b) & (wk > 1e-6)
                m3 = glob[int(b)] @ ibm_inv[int(b)]
                y_pose[sel] += (pos[sel, 0] * m3[1, 0] + pos[sel, 1] * m3[1, 1] + pos[sel, 2] * m3[1, 2] + m3[1, 3]) * wk[sel]
        mny = float(y_pose.min())
        needs[fi] = min_y - mny

    root_trans[:, 1] += needs
    clip["trans"][root_jn] = root_trans


# ---------------------------------------------------------------------------
# Weapons & Shields (built in grip-local frame: origin at handle center, shaft along Z, crossbar along X)
# ---------------------------------------------------------------------------

def add_sword(g: Geometry, frame, reg_blade, reg_gold, reg_grip, bone_hand, length=0.95, half_w=0.042, ornate=True):
    with g.push(frame):
        # Grip handle along Z with leather wrap rings
        g.add_tube([(0, 0, -0.11), (0, 0, 0.07)], [0.022, 0.024], 14, WHITE, bone_hand, region=reg_grip)
        # Pommel: faceted scent-stopper / wheel pommel with gold cap
        with g.push(mat_rot_x(math.pi / 2)):
            # rot_x(pi/2) maps local Y -> Z so revolve along Y becomes along Z
            g.add_revolve([(0.0, -0.15), (0.022, -0.145), (0.042, -0.125), (0.032, -0.105), (0.022, -0.10)],
                          16, WHITE, bone_hand, region=reg_gold)
        # Crossguard: curved quillons swept along X with flared tips
        for sx in (-1, 1):
            q_pts = [(0, 0, 0.095), (sx * 0.07, -0.005, 0.095), (sx * 0.13, 0.0, 0.088), (sx * 0.18, 0.0, 0.072)]
            q_r = [0.024, 0.02, 0.016, 0.024]
            g.add_tube(q_pts, q_r, 12, WHITE, bone_hand, region=reg_gold)
        g.add_sphere((0, 0, 0.098), 0.038, WHITE, bone_hand, rings=10, segs=14, scale=(1.3, 0.8, 1.0), region=reg_gold)
        # Diamond-cross-section blade extending along +Z via loft
        n_b = 26
        secs = []
        for i in range(n_b + 1):
            t = i / n_b
            if t < 0.84:
                w = half_w * (1.0 - 0.14 * (t / 0.84))
            else:
                w = half_w * max(0.006, 0.86 * max(0.0, 1.0 - (t - 0.84) / 0.16) ** 0.85)
            th = 0.014 * (1.0 - 0.42 * t)
            z = 0.105 + t * length
            # 8-pt cross-section with fuller bevel facets: right edge, upper-right, top-flat, upper-left, left edge...
            secs.append([
                (w, 0.0, z),
                (w * 0.45, th * 0.85, z),
                (0.0, th, z),  # mid ridge
                (-w * 0.45, th * 0.85, z),
                (-w, 0.0, z),
                (-w * 0.45, -th * 0.85, z),
                (0.0, -th, z),
                (w * 0.45, -th * 0.85, z),
            ])
        g.add_loft(secs, WHITE, bone_hand, region=reg_blade)
        # Ricasso collar & rune inlay
        with g.push(mat_translate(0, 0, 0.13) @ mat_rot_x(math.pi / 2)):
            g.add_revolve([(half_w * 1.05, -0.02), (half_w * 1.05, 0.02)], 8, WHITE, bone_hand, region=reg_gold)


def add_shield(g: Geometry, rm: RiggedModel, hand_name: str, reg_field, reg_rim, reg_boss, bone_hand, bone_fore,
               style="kite", size=1.0):
    """Curved kite/heater shield attached to left forearm & left hand."""
    jm = rm.joint_frame(hand_name)
    # Left hand is at -X; shield sits on outer side (-X) of forearm, face normal pointing -X (outward)
    with g.push(jm):
        # Shield local frame: X' = outward (-X), Y' = up (-Y of hand, along forearm toward elbow -> +Y), Z' = forward (+Z)
        # Place center ~0.26 above wrist (toward elbow) and 0.10 outward
        sh_local = mat_translate(-0.115 * size, 0.16 * size, 0.02) @ mat_rot_z(-math.pi / 2) @ mat_rot_y(math.pi / 2)
        # Verify mapping: after transforms, let's define shield directly in 3D world-like coords relative to hand:
        # Simpler direct builder in hand local coords: shield spans Y in [-0.42, 0.40]*size, Z in [-0.26, 0.26]*size, X outward (-X)
        pass

    # Build directly in hand-local space for full control:
    with g.push(jm):
        cx = -0.115 * size
        cy = 0.15 * size  # extends from elbow (y~0.35) down past hand to y~-0.42

        # Kite outline in (z, y) plane (width along Z, length along Y)
        outline = [
            (0.0, 0.40), (0.16, 0.37), (0.25, 0.28), (0.26, 0.10),
            (0.21, -0.10), (0.13, -0.28), (0.0, -0.44),
            (-0.13, -0.28), (-0.21, -0.10), (-0.26, 0.10),
            (-0.25, 0.28), (-0.16, 0.37),
        ]
        outline = [(z * size, y * size) for z, y in outline]
        # Curved shell: inner surface (facing arm +X) and outer surface (facing -X) with curvature bulge
        n_o = len(outline)
        # Center vertex (boss position) at cy+0.08
        boss_cy = cy + 0.08 * size

        def shield_x(z, y, depth):
            # Convex dish: further forward Z bulges outward slightly, center thicker
            rr = ((z / (0.26 * size)) ** 2 * 0.55 + ((y - cy) / (0.44 * size)) ** 2 * 0.45)
            return cx - depth * size - 0.045 * size * max(0.0, 1.0 - rr)

        # Outer face vertices & inner face vertices
        outer_c = g.add_vertex((shield_x(0, boss_cy, 0.035), boss_cy, 0), (-1, 0, 0),
                               reg_field.map(0.5, 0.5), WHITE, blend2(bone_hand, bone_fore, 0.45, 0.25))
        inner_c = g.add_vertex((shield_x(0, boss_cy, -0.005), boss_cy, 0), (1, 0, 0), (0.5, 0.42), WHITE, bone_fore)
        outer_ring, inner_ring = [], []
        wb = blend2(bone_hand, bone_fore, 0.45, 0.25)
        for z, y in outline:
            xo = shield_x(z, y, 0.03)
            xi = shield_x(z, y, -0.004)
            u = 0.5 + z / (0.54 * size)
            v = 0.5 - (y - cy) / (0.86 * size)
            u = max(0.05, min(0.95, u))
            v = max(0.05, min(0.95, v))
            tu, tv = reg_field.map(u, v)
            outer_ring.append(g.add_vertex((xo, y, z), (-1, 0, 0), (tu, tv), WHITE, wb))
            inner_ring.append(g.add_vertex((xi, y, z), (1, 0, 0), (u, v), WHITE, wb))

        for i in range(n_o):
            j = (i + 1) % n_o
            p_c = np.array((shield_x(0, boss_cy, 0.035), boss_cy, 0))
            pa = np.array([shield_x(outline[i][0], outline[i][1], 0.03), outline[i][1], outline[i][0]])
            pb = np.array([shield_x(outline[j][0], outline[j][1], 0.03), outline[j][1], outline[j][0]])
            cr = np.cross(pa - p_c, pb - p_c)
            if cr[0] < 0:
                g.add_tri_idx(outer_c, outer_ring[i], outer_ring[j])
                g.add_tri_idx(inner_c, inner_ring[j], inner_ring[i])
            else:
                g.add_tri_idx(outer_c, outer_ring[j], outer_ring[i])
                g.add_tri_idx(inner_c, inner_ring[i], inner_ring[j])
        # Clean bevelled rim ring via tube along outline
        rim_pts = [((shield_x(z, y, 0.015)), y, z) for z, y in outline] + [((shield_x(outline[0][0], outline[0][1], 0.015)), outline[0][1], outline[0][0])]
        g.add_tube(rim_pts, 0.018 * size, 10, WHITE, wb, region=reg_rim)
        # Inner back face darker leather tint
        for idx_v in inner_ring + [inner_c]:
            g.col[idx_v] = np.array([0.42, 0.38, 0.34, 1.0], np.float32)

        # Central umbo (metal boss dome) + radiating bosses on clean outer face
        wb = blend2(bone_hand, bone_fore, 0.45, 0.25)
        with g.push(mat_translate(shield_x(0, boss_cy, 0.03), boss_cy, 0) @ mat_rot_z(math.pi / 2)):
            # rot_z(pi/2): local +Y -> -X (outward!)
            g.add_revolve([(0.0, 0.055), (0.025, 0.05), (0.05, 0.032), (0.075, 0.0)], 24, WHITE, wb, region=reg_boss)
            g.add_torus((0, 0.0, 0), 0.076, 0.008, (0, 1, 0), WHITE, wb, segs_R=24, region=reg_rim)
        # 8 radial sun/lion rays embossed around boss on outer surface
        for k in range(8):
            a = k * math.pi / 4
            r0, r1 = 0.095 * size, 0.175 * size
            dz, dy = math.cos(a), math.sin(a)
            p_a = (shield_x(dz * r0, boss_cy + dy * r0, 0.03) - 0.006, boss_cy + dy * r0, dz * r0)
            p_b = (shield_x(dz * r1, boss_cy + dy * r1, 0.03) - 0.004, boss_cy + dy * r1, dz * r1)
            g.add_cyl_rel(p_a, p_b, 0.012 * size, 0.004 * size, 6, WHITE, wb, reg_boss)
        # Rivets along border
        for z, y in outline:
            g.add_sphere((shield_x(z * 0.85, (y + (cy - y) * 0.06) , 0.03) - 0.004, cy + (y - cy) * 0.86, z * 0.86),
                         0.011 * size, WHITE, wb, rings=6, segs=8, region=reg_boss)


def _cyl_rel(self, a, b, r_a, r_b, segs, color, weights, region=None):
    return self.add_tube([a, b], [r_a, r_b], segs, color, weights, region=region)


Geometry.add_cyl_rel = _cyl_rel
