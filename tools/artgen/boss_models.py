"""High-detail Warcraft-inspired Boss 3D models (8 raid bosses).

Boss roster:
  ragnaros    炎魔拉格纳罗斯 (Molten Core)      - Obsidian magma body, Sulfuras molten hammer
  lich_king   巫妖王·阿尔萨斯 (Icecrown)         - Helm of Domination, Frostmourne runeblade, frost plate
  illidan     伊利丹·怒风 (Black Temple)         - Demon horns & wings, twin fel warglaives
  kelthuzad   大巫妖克尔苏加德 (Naxxramas)       - Bone crown, frost-soul staff, necromantic robes
  kiljaeden   欺诈者基尔加丹 (Sunwell)          - Ram-horned Eredar lord, demon wings, Sargeras fel scepter
  archimonde  污染者阿克蒙德 (Mount Hyjal)       - Legion dreadplate, wings, massive fel greatsword
  nefarian    黑龙王子奈法利安 (Blackwing Lair)  - Obsidian magma-veined dragon scales, wings, dark greatsword
  tichondrius 恐惧魔王提克迪奥斯 (Legion)        - Nathrezim gargoyle horns & wings, soul-harvester scythe

All models: 4-bone LBS skinning, embedded baseColor + metallicRoughness atlases, Idle/Move/Attack/Cast/Dead clips.
"""
from __future__ import annotations

import math
import numpy as np

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate, trs_matrix
from materials import (
    Atlas,
    fill_patches,
    make_bone,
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
    add_cape as _cape,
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
from hd_models import (
    _attack_pose,
    _cast_pose,
    _dead_pose,
    _idle_pose,
    _move_pose,
    add_plume,
    add_skull_head,
)
from class_models import (
    _cast_pose as _cast_class,
    add_cape as _unused_cape,
    add_hood_shell,
    add_robe_skirt,
    add_warglaive,
)


# ---------------------------------------------------------------------------
# Special textures & helpers
# ---------------------------------------------------------------------------

def make_magma_rock(cs=256, seed=77, base=(34, 30, 32), glow=(255, 110, 18), vein_density=1.0):
    """Obsidian/basalt dark rock texture with glowing molten fissures."""
    rng = np.random.default_rng(seed)
    # Multi-scale smooth noise via bicubic upscaling
    acc = np.zeros((cs, cs), np.float32)
    for c, w in ((8, 0.5), (16, 0.3), (32, 0.2)):
        g = rng.random((c, c)).astype(np.float32)
        from PIL import Image
        arr = np.asarray(Image.fromarray((g * 255).astype(np.uint8)).resize((cs, cs), Image.Resampling.BICUBIC), np.float32) / 255.0
        acc += arr * w
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / cs
    # Ridged fissure network: abs(sin(noise + linear))
    rid = np.abs(np.sin((acc * 3.2 + xx * 1.4 + yy * 1.1) * math.pi * 2.0))
    crack = np.exp(-(rid ** 2) / (0.012 / vein_density))
    crack2 = np.exp(-((np.abs(np.sin((acc * 5.0 - xx * 2.0 + yy * 1.7) * math.pi * 2)) ** 2) / (0.008 / vein_density)))
    cr = np.clip(crack + crack2 * 0.7, 0, 1)
    grain = 0.75 + 0.5 * acc
    col = np.array(base, np.float32)[None, None, :] * grain[..., None] * (1 - cr[..., None] * 0.55)
    col += np.array(glow, np.float32)[None, None, :] * (cr ** 1.4)[..., None] * 1.15
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(col, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_scale_skin(cs=256, base=(42, 48, 60), spot=(24, 28, 36), glow_col=None):
    """Overlapping reptilian/draconic scale texture."""
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / cs
    row = np.floor(yy * 14)
    u = xx * 12 + (row % 2) * 0.5
    v = yy * 14
    fu = u - np.floor(u) - 0.5
    fv = v - np.floor(v)
    d = (fu * 1.1) ** 2 + ((fv - 0.4) * 1.6) ** 2
    edge = np.clip((d - 0.14) * 6.0, 0, 1)
    shade = 1.0 - 0.35 * edge + 0.18 * (1 - fv)
    rng = np.random.default_rng(int(base[0]) * 13 + int(base[1]))
    jit = 0.85 + 0.3 * rng.random((16, 14))
    r_idx = np.clip(np.floor(v).astype(int), 0, 15)
    c_idx = np.clip(np.floor(u).astype(int) % 14, 0, 13)
    jit_up = jit[r_idx, c_idx]
    col = np.array(base, np.float32)[None, None, :] * (shade * jit_up)[..., None]
    col = col * (1 - 0.25 * edge[..., None]) + np.array(spot, np.float32)[None, None, :] * (0.25 * edge[..., None])
    if glow_col is not None:
        col += np.array(glow_col, np.float32)[None, None, :] * np.exp(-(d / 0.05)) * 0.5
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(col, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_rune_blade_tex(cs=256, steel=(36, 48, 68), rune=(110, 220, 255)):
    """Dark metal with glowing vertical rune inscriptions along center fuller."""
    base = make_steel(cs, steel, grime=0.16, rivets=False)
    rng = np.random.default_rng(99)
    from PIL import Image, ImageDraw
    im = Image.fromarray(base)
    d = ImageDraw.Draw(im)
    # Glowing rune glyphs along central column (mapped onto blade loft UVs)
    for i in range(10):
        y0 = 16 + i * 22
        x0 = cs // 2
        pts = [(x0 - 7, y0), (x0 + 7, y0 + 6), (x0 - 5, y0 + 14), (x0 + 6, y0 + 10)]
        d.line(pts, fill=tuple(rune) + (255,), width=3)
        if i % 2 == 0:
            d.ellipse([x0 - 4, y0 + 3, x0 + 4, y0 + 11], outline=tuple(rune) + (255,), width=2)
    # Soft glow halo
    blur = im.filter(__import__("PIL.ImageFilter", fromlist=["ImageFilter"]).GaussianBlur(2.2))
    blended = np.maximum(np.asarray(im, np.float32) * 0.85, np.asarray(blur, np.float32) * 1.05).astype(np.uint8)
    blended[..., 3] = 255
    return blended


def _record_weapon(rm, build_fn):
    v0 = len(rm.geo.pos)
    build_fn()
    if not hasattr(rm, "weapon_ranges"):
        rm.weapon_ranges = []
    rm.weapon_ranges.append((v0, len(rm.geo.pos)))


def _build_atlas(seed, palette, extras):
    atlas = Atlas(rows=6, seed=seed)
    fill_patches(atlas, palette)
    for name, arr, met, rough in extras:
        atlas.add(name, arr, metallic=met, roughness=rough)
    assert atlas._next_cell <= atlas.cols * atlas.rows, f"Atlas overflow: {atlas._next_cell} cells"
    return atlas


# ---------------------------------------------------------------------------
# Wing construction on extra wing joints (Wing_L_1 -> Wing_L_2, Wing_R_1 -> Wing_R_2)
# ---------------------------------------------------------------------------

def add_wing_rig(rm: RiggedModel, spec: RigSpec, span=0.95, spread_z=-0.15):
    b_ch = rm.j("Chest")
    root_l = np.array([-0.16, spec.shoulder_y + 0.12, -0.15])
    root_r = np.array([0.16, spec.shoulder_y + 0.12, -0.15])
    mid_l = root_l + np.array([-span * 0.52, span * 0.28, -0.03])
    mid_r = root_r + np.array([span * 0.52, span * 0.28, -0.03])
    rm.add_joint("Wing_L_1", root_l, b_ch)
    rm.add_joint("Wing_L_2", mid_l, rm.j("Wing_L_1"))
    rm.add_joint("Wing_R_1", root_r, b_ch)
    rm.add_joint("Wing_R_2", mid_r, rm.j("Wing_R_1"))


def _build_one_wing(g, rm, R, sx, wing_reg, bone_reg, rib_reg, span_s, bone_col):
    b1 = rm.j("Wing_L_1" if sx < 0 else "Wing_R_1")
    b2 = rm.j("Wing_L_2" if sx < 0 else "Wing_R_2")
    wrist = np.array(rm.rest_t[b2]) - np.array(rm.rest_t[b1])
    root = np.zeros(3)

    def wt_for_local(p):
        t = float(np.clip((p[0] * sx) / max(0.2, span_s * 0.9), 0.0, 1.0))
        return blend2(b1, b2, t, 0.35)

    sp = span_s
    tips = [
        wrist + np.array([sx * sp * 0.12, sp * 0.34, 0.02]),
        np.array([sx * sp * 1.12, sp * 0.52, -0.14]),
        np.array([sx * sp * 1.22, sp * 0.14, -0.26]),
        np.array([sx * sp * 1.05, -sp * 0.24, -0.30]),
        np.array([sx * sp * 0.76, -sp * 0.50, -0.22]),
    ]
    anchor_body = np.array([sx * 0.03, -sp * 0.44, 0.03])

    g.add_tube([root.tolist(), wrist.tolist()], [0.05, 0.036], 10, W, b1, region=bone_col)
    for tip in tips:
        mid = wrist * 0.45 + tip * 0.55 + np.array([0, 0.04, 0])
        g.add_tube([wrist.tolist(), mid.tolist(), tip.tolist()], [0.023, 0.015, 0.004], 8, W, wt_for_local(tip * 0.6), region=rib_reg)
    g.add_cyl_rel(wrist.tolist(), tips[0].tolist(), 0.022, 0.003, 8, W, wt_for_local(tips[0] * 0.5), region=R["bone"])

    finger_lines = [(root, tips[k]) for k in range(len(tips))] + [(root, anchor_body)]
    for f in range(len(finger_lines) - 1):
        (a0, b0), (a1, b1p) = finger_lines[f], finger_lines[f + 1]

        def mem_p(u, v, a0=a0, b0=b0, a1=a1, b1p=b1p, wrist=wrist):
            edge0 = a0 * (1 - u) + b0 * u
            edge1 = a1 * (1 - u) + b1p * u
            p = edge0 * (1 - v) + edge1 * v
            scallop = math.sin(math.pi * v) * 0.13 * span_s * (u ** 2.2)
            inward = wrist - p
            n_in = np.linalg.norm(inward)
            if n_in > 1e-5:
                p = p + (inward / n_in) * scallop
            p[2] -= 0.055 * math.sin(math.pi * u) * math.sin(math.pi * v)
            return tuple(p.tolist())

        g.add_surface(mem_p, None, 12, 12, W, lambda u, v, p: wt_for_local(np.array(p)), region=wing_reg)


def add_membrane_wings(g, rm, R, span=1.0, wing_reg=None, bone_reg=None, rib_reg=None, feathered=False):
    wing_reg = wing_reg or R["cloth"]
    rib_reg = rib_reg or R["dark_metal"]
    bone_col = bone_reg or rib_reg
    for side, sx in (("L", -1.0), ("R", 1.0)):
        wname = f"Wing_{side}_1"
        with g.push(rm.joint_frame(wname)):
            _build_one_wing(g, rm, R, sx, wing_reg, bone_reg, rib_reg, span, bone_col)


# ---------------------------------------------------------------------------
# Iconic Boss weapons (Hand_R local space: shaft along +Z, grip at origin)
# ---------------------------------------------------------------------------

def add_sulfuras_hammer(g, rm, R):
    """Sulfuras, Hand of Ragnaros: massive obsidian & molten-core warhammer."""
    b_r = rm.j("Hand_R")
    with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)):
        # Thick stone/iron haft
        g.add_tube([(0, 0, -0.48), (0, 0, 0.62)], [0.04, 0.048], 18, W, b_r, region=R["dark_metal"])
        for z_w in np.linspace(-0.18, 0.1, 8):
            g.add_torus((0, 0, z_w), 0.044, 0.01, (0, 0, 1), W, b_r, segs_R=18, segs_r=6, region=R["leather"])
        # Lava-veined counterweight pommel
        g.add_cyl_rel((0, 0, -0.58), (0, 0, -0.45), 0.008, 0.055, 8, W, b_r, region=R["lava_rock"])

        # Huge hammer head along Z at z ~ 0.68: size (0.56 across X, 0.34 deep Y, 0.34 tall Z)
        with g.push(mat_translate(0, 0, 0.68)):
            # Core head: obsidian body with molten cracks
            g.add_rounded_box((0, 0, 0), (0.58, 0.34, 0.36), 0.045, W, b_r, region=R["lava_rock"])
            # Central molten core ring glowing on top & bottom
            for sgn_y in (-1, 1):
                with g.push(mat_translate(0, sgn_y * 0.17, 0)):
                    g.add_torus((0, 0, 0), 0.095, 0.02, (0, 1, 0), W, b_r, segs_R=24, region=R["gem_fire"])
            # Golden iron end plates on +-X faces + glowing magma face inlays
            for sx in (-1, 1):
                g.add_rounded_box((sx * 0.295, 0, 0), (0.035, 0.37, 0.39), 0.014, W, b_r, region=R["gold"])
                g.add_rounded_box((sx * 0.312, 0, 0), (0.01, 0.28, 0.29), 0.005, W, b_r, region=R["dark_metal"])
                # Glowing rune bars on face
                g.add_rounded_box((sx * 0.318, 0, 0), (0.006, 0.04, 0.22), 0.002, W, b_r, region=R["gem_fire"])
                g.add_rounded_box((sx * 0.318, 0, 0), (0.006, 0.2, 0.04), 0.002, W, b_r, region=R["gem_fire"])
            # 4 glowing magma rivets protruding on corners
            for sx in (-1, 1):
                for sy in (-1, 1):
                    g.add_sphere((sx * 0.27, sy * 0.16, 0.15), 0.028, W, b_r, rings=8, segs=10, region=R["gem_fire"])


def add_frostmourne(g, rm, R):
    """Frostmourne: dark sapphire runeblade with skull crossguard, crystal horn quillons and glowing blue runes."""
    b_r = rm.j("Hand_R")
    frame = rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)
    with g.push(frame):
        # Hilt handle
        g.add_tube([(0, 0, -0.12), (0, 0, 0.08)], [0.026, 0.028], 14, W, b_r, region=R["dark_leather"])
        # Icy pommel gem & spike
        g.add_sphere((0, 0, -0.16), 0.046, W, b_r, rings=10, segs=14, scale=(1, 0.8, 1.2), region=R["gem_frost"])
        g.add_cyl_rel((0, 0, -0.22), (0, 0, -0.14), 0.005, 0.03, 8, W, b_r, R["dark_metal"])
        # Crossguard quillons swept along X with jagged frost spikes
        for sx in (-1, 1):
            qp = [(0, 0, 0.10), (sx * 0.09, 0, 0.12), (sx * 0.18, 0.01, 0.16), (sx * 0.25, 0.0, 0.12)]
            g.add_tube(qp, [0.034, 0.028, 0.02, 0.006], 10, W, b_r, region=R["dark_metal"])
            # Secondary lower frost horn
            qp2 = [(sx * 0.05, 0, 0.10), (sx * 0.13, -0.01, 0.05), (sx * 0.18, -0.02, 0.03)]
            g.add_tube(qp2, [0.024, 0.016, 0.004], 8, W, b_r, region=R["plate_bright"])
        # Skull on guard center facing -Y (outward of fist)
        g.add_sphere((0, -0.03, 0.11), 0.058, W, b_r, rings=10, segs=14, scale=(0.95, 0.9, 1.05), region=R["bone"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.022, -0.075, 0.12), 0.013, W, b_r, rings=6, segs=8, region=R["gem_frost"])

        # Wide runeblade with jagged frost notches: loft 8-pt cross section along Z from 0.14 to 1.28
        n_b = 34
        secs = []
        for i in range(n_b + 1):
            t = i / n_b
            half_w = 0.068 * (1.0 - 0.22 * t)
            if t > 0.86:
                half_w = 0.068 * 0.78 * max(0.004, 1.0 - (t - 0.86) / 0.14) ** 0.9
            # Jagged side notches every 5th segment near tip
            notch = 0.82 if (0.35 < t < 0.9 and i % 5 == 0) else 1.0
            th = 0.018 * (1 - 0.45 * t)
            z = 0.14 + t * 1.12
            hw = half_w * notch
            secs.append([
                (0, -th, z), (hw * 0.45, -th * 0.7, z), (hw, 0, z), (hw * 0.45, th * 0.7, z),
                (0, th, z), (-hw * 0.45, th * 0.7, z), (-hw, 0, z), (-hw * 0.45, -th * 0.7, z),
            ])
        g.add_loft(secs, W, b_r, region=R["rune_blade"])


def add_fel_staff_sargeras(g, rm, R):
    """Scepter of Sargeras: dark titan steel staff with a giant green fel eye in a demonic horned cradle."""
    b_r = rm.j("Hand_R")
    with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)):
        g.add_tube([(0, 0, -0.58), (0, 0, 1.0)], [0.034, 0.04], 16, W, b_r, region=R["dark_metal"])
        for zc in (-0.45, 0.0, 0.35, 0.8):
            g.add_torus((0, 0, zc), 0.042, 0.012, (0, 0, 1), W, b_r, segs_R=20, region=R["gold"])
        g.add_cyl_rel((0, 0, -0.7), (0, 0, -0.56), 0.004, 0.048, 8, W, b_r, R["gold"])
        # Demonic winged cradle around floating fel eye
        z_eye = 1.16
        for sx in (-1, 1):
            prong = [(0, 0, 0.98), (sx * 0.16, 0, 1.08), (sx * 0.25, 0, 1.24), (sx * 0.19, 0, 1.42), (sx * 0.1, 0, 1.48)]
            g.add_tube(prong, [0.036, 0.042, 0.03, 0.018, 0.005], 10, W, b_r, region=R["dark_metal"])
            # Golden wing plates on prong
            for k in range(3):
                g.add_cyl_rel((sx * (0.15 + k * 0.03), 0, 1.1 + k * 0.06), (sx * (0.31 + k * 0.04), 0, 1.18 + k * 0.08),
                              0.018, 0.004, 6, W, b_r, R["gold"])
        # Giant fel eyeball: bright glowing core + gold slit pupil frame
        g.add_sphere((0, 0, z_eye), 0.11, W, b_r, rings=14, segs=20, scale=(1, 1, 1.1), region=R["gem_fel"])
        # Vertical dark iris slit bar on front (-Y_hand) and back (+Y_hand) so eye reads in 3D
        for sy in (-1, 1):
            g.add_rounded_box((0, sy * 0.105, z_eye), (0.022, 0.02, 0.13), 0.006, W, b_r, region=R["dark_metal"])
        # Orbiting fel halo
        with g.push(mat_translate(0, 0, z_eye) @ mat_rot_x(0.35)):
            g.add_torus((0, 0, 0), 0.25, 0.012, (0, 1, 0), W, b_r, segs_R=36, region=R["gem_fel"])


def add_kelthuzad_staff(g, rm, R):
    """Staff of the Lich: bone-white necromancer staff crowned by a skull with blue soul fire & ice prongs."""
    b_r = rm.j("Hand_R")
    with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)):
        g.add_tube([(0, 0, -0.58), (0, 0, 1.05)], [0.028, 0.034], 16, W, b_r, region=R["bone"])
        # Twisted dark gold filigree wraps
        for k in range(4):
            a0 = k * 1.57
            pts = [(math.cos(a0 + u * 5) * 0.034, math.sin(a0 + u * 5) * 0.034, 0.3 + u * 0.72) for u in np.linspace(0, 1, 14)]
            g.add_tube(pts, 0.009, 6, W, b_r, region=R["gold"])
        g.add_torus((0, 0, -0.6), 0.038, 0.012, (0, 0, 1), W, b_r, segs_R=18, region=R["gold"])
        # Skull crown centerpiece (face toward -Y_hand)
        sk_y = -0.015
        g.add_sphere((0, sk_y, 1.2), 0.105, W, b_r, rings=14, segs=20, scale=(1.0, 1.0, 1.1), region=R["bone"])
        g.add_rounded_box((0, sk_y - 0.07, 1.09), (0.13, 0.1, 0.07), 0.018, W, b_r, region=R["bone"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.042, sk_y - 0.088, 1.21), 0.026, W, b_r, rings=8, segs=10, region=R["gem_frost"])
            # Curved bone horns holding soul flame above skull
            hp = [(sx * 0.085, sk_y, 1.24), (sx * 0.2, sk_y, 1.36), (sx * 0.18, sk_y, 1.54), (sx * 0.07, sk_y, 1.6)]
            g.add_tube(hp, [0.028, 0.022, 0.014, 0.004], 10, W, b_r, region=R["bone"])
        # Suspended icy soul gem above skull in the prong ring
        g.add_sphere((0, sk_y, 1.49), 0.068, W, b_r, rings=10, segs=12, scale=(1, 1, 1.5), region=R["gem_frost"])
        g.add_torus((0, sk_y, 1.5), 0.15, 0.01, (0, 1, 0), W, b_r, segs_R=28, region=R["gem_frost"])


def add_soul_scythe(g, rm, R):
    """Nathrezim soul-harvester polearm: dark shaft + skull socket + huge curved crescent glaive blade with fel edge."""
    b_r = rm.j("Hand_R")
    with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)):
        g.add_tube([(0, 0, -0.55), (0, 0, 1.12)], [0.032, 0.038], 16, W, b_r, region=R["wood"])
        for zc in (-0.2, 0.15, 0.9, 1.06):
            g.add_torus((0, 0, zc), 0.04, 0.01, (0, 0, 1), W, b_r, segs_R=18, region=R["dark_metal"])
        # Demon skull at socket
        g.add_sphere((0, -0.025, 1.1), 0.075, W, b_r, rings=10, segs=14, region=R["bone"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.03, -0.088, 1.11), 0.016, W, b_r, rings=6, segs=8, region=R["gem_fel"])

        # Large curved scythe blade: sweep from collar (z=0.96) out along +X and curving to tip (x=0.78, z=0.45)
        # In extruded 2D local (x, y2d) with rot_x(pi/2) maps y2d -> Z, extruded along Y thickness
        with g.push(mat_translate(0, 0, 0) @ mat_rot_x(math.pi / 2)):
            outline = [
                (0.04, 1.16), (0.26, 1.20), (0.52, 1.12), (0.74, 0.94), (0.86, 0.62), (0.92, 0.32),
                (0.76, 0.56), (0.62, 0.82), (0.42, 0.96), (0.2, 1.0), (0.04, 0.98),
            ]
            g.add_extruded(outline, 0.022, 0.01, W, b_r, region=R["dark_metal"])
            # Glowing fel emerald sharpened edge strip along outer arc
            edge_arc = [(0.05, 1.17, 0), (0.26, 1.21, 0), (0.52, 1.13, 0), (0.74, 0.95, 0), (0.86, 0.63, 0), (0.92, 0.33, 0)]
            # Map (x, y2d, z_thick) inside rot_x(pi/2) -> local (x, -z_thick, y2d)
            g.add_tube(edge_arc, [0.018, 0.018, 0.02, 0.02, 0.018, 0.012], 8, W, b_r, region=R["gem_fel"])


# ---------------------------------------------------------------------------
# Armor & helm helpers
# ---------------------------------------------------------------------------

def add_spiked_pauldrons(g, rm, spec, R, reg_body, reg_trim, reg_spike, size=0.19, n_spikes=4, bone_skulls=False):
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_a = rm.j(f"Arm_{st}")
        px, py = sx * (spec.arm_x + 0.035), spec.shoulder_y + 0.075
        with g.push(mat_translate(px, py, 0) @ mat_rot_z(sx * -0.26)):
            # 3 overlapping curved lames for layered pauldron silhouette
            for li, (dy, sc) in enumerate(((0.02, 1.0), (-0.07, 1.12), (-0.15, 1.18))):
                g.add_sphere((0, dy, 0), size * sc, W, b_a, rings=10, segs=20, scale=(1.08, 0.58, 1.18), region=reg_body)
            g.add_torus((0, -0.09, 0), size * 1.15, 0.014, (0, 1, 0), W, b_a, segs_R=26, region=reg_trim)
            # Spikes jutting out & upward from rim
            for k in range(n_spikes):
                z_off = (k - (n_spikes - 1) / 2) * (size * 1.7 / max(1, n_spikes - 1))
                p0 = (sx * size * 0.72, -0.05, z_off)
                p1 = (sx * (size * 1.65), 0.16 + 0.04 * (1 - abs(k - 1.5)), z_off * 1.15)
                g.add_cyl_rel(p0, p1, 0.036, 0.004, 8, W, b_a, region=reg_spike)
            # Top crest spike
            g.add_cyl_rel((0, size * 0.45, 0), (0, size * 1.45, -0.04), 0.04, 0.004, 8, W, b_a, region=reg_spike)
            if bone_skulls:
                # Skull relief on front of shoulder
                g.add_sphere((sx * size * 0.72, 0.02, 0.0), size * 0.44, W, b_a, rings=8, segs=12, scale=(0.85, 1, 0.95), region=R["bone"])


def add_curved_horns(g, b_head, center, sx_list=(-1, 1), size=1.0, reg_horn=None, reg_collar=None, spread_x=0.14):
    """Swept-back curved demon/ram horns in model space around head joint."""
    for sx in sx_list:
        cx, cy, cz = center
        hp = [
            (cx + sx * spread_x, cy, cz),
            (cx + sx * (spread_x + 0.12 * size), cy + 0.06 * size, cz - 0.06 * size),
            (cx + sx * (spread_x + 0.22 * size), cy + 0.2 * size, cz - 0.09 * size),
            (cx + sx * (spread_x + 0.24 * size), cy + 0.36 * size, cz - 0.03 * size),
            (cx + sx * (spread_x + 0.19 * size), cy + 0.48 * size, cz + 0.05 * size),
        ]
        g.add_tube(hp, [0.048 * size, 0.04 * size, 0.03 * size, 0.018 * size, 0.003], 12, W, b_head, region=reg_horn or R["bone"])
        if reg_collar is not None:
            g.add_torus(hp[0], 0.048 * size, 0.012 * size, (sx * 0.6, 0.6, -0.4), W, b_head, segs_R=18, region=reg_collar)


def add_ram_horns(g, b_head, R, center, reg_horn, size=1.0, spread=0.13):
    """Classic Warcraft ram horns: loop out to the side, sweep back, and curl forward."""
    cx, cy, cz = center
    for sx in (-1, 1):
        hp = []
        for i in range(18):
            t = i / 17.0
            # Spiral-like curl: angle from -0.4 to 3.6 rad in (X, Y/Z) arc
            a = -0.6 + t * 3.5
            rx = (spread + math.sin(a) * 0.11 * size + t * 0.1 * size)
            yy = cy + 0.04 + math.cos(a) * 0.12 * size - t * 0.04
            zz = cz - 0.02 - t * 0.16 * size + math.sin(t * 2.2) * 0.08
            hp.append((cx + sx * rx, yy, zz))
        radii = [0.044 * size * (1 - 0.86 * (i / 17.0)) + 0.003 for i in range(18)]
        g.add_tube(hp, radii, 12, W, b_head, region=reg_horn)


def add_glowing_eye_pair(g, b_head, R, hy, reg_glow, dx=0.048, y_off=0.024, z_front=0.122, size=0.015):
    for sx in (-1, 1):
        # Slightly tilted almond glow sitting flush on face surface (thin Z so it never protrudes like a bulb)
        with g.push(mat_translate(sx * dx, hy + y_off, z_front) @ mat_rot_z(sx * -0.14)):
            g.add_sphere((0, 0, 0), size, W, b_head, rings=8, segs=12, scale=(1.35, 0.62, 0.42), region=reg_glow)


# ---------------------------------------------------------------------------
# Animation finalizer with optional wing flapping & staff/large-weapon styling
# ---------------------------------------------------------------------------

def _finalize_boss_clips(rm, style="sword", has_wings=False):
    def wrap_pose(fn, dur, wing_amp=0.26, wing_speed=1.0):
        def pf(t):
            res = fn(t)
            if isinstance(res, tuple) and isinstance(res[0], dict):
                rot, off = dict(res[0]), res[1]
            else:
                rot = dict(res)
                off = rot.pop("__root_offset__", (0.0, 0.0, 0.0))
            if has_wings:
                w = 2 * math.pi * t / dur * wing_speed
                flap = math.sin(w) * wing_amp
                fold = 0.14 + math.cos(w) * wing_amp * 0.45
                # Keep original Euler keys and add wing channels on top
                rot["Wing_L_1"] = (-0.08, -fold * 0.6, -flap)
                rot["Wing_L_2"] = (0.05, -fold * 0.5, -flap * 0.55)
                rot["Wing_R_1"] = (-0.08, fold * 0.6, flap)
                rot["Wing_R_2"] = (0.05, fold * 0.5, flap * 0.55)
            return rot, off
        return pf

    if style == "staff":
        from class_models import _staff_idle, _staff_attack
        rm.add_clip("Idle", 2.6, 20, wrap_pose(lambda t: _staff_idle(t, 2.6), 2.6, 0.22, 0.8))
        rm.add_clip("Move", 0.9, 30, wrap_pose(lambda t: _move_pose(t, 0.9, "sword"), 0.9, 0.32, 1.4))
        rm.add_clip("Attack", 1.05, 30, wrap_pose(lambda t: _staff_attack(t, 1.05), 1.05, 0.45, 1.8))
        rm.add_clip("Cast", 1.35, 30, wrap_pose(lambda t: _cast_pose(t, 1.35, "sword"), 1.35, 0.55, 2.0))
    elif style == "dual_wield":
        from class_models import _dual_wield_idle, _dual_wield_attack
        rm.add_clip("Idle", 2.2, 20, wrap_pose(lambda t: _dual_wield_idle(t, 2.2), 2.2, 0.24, 1.1))
        rm.add_clip("Move", 0.78, 30, wrap_pose(lambda t: _move_pose(t, 0.78, "sword"), 0.78, 0.36, 1.5))
        rm.add_clip("Attack", 0.88, 30, wrap_pose(lambda t: _dual_wield_attack(t, 0.88), 0.88, 0.5, 1.8))
        rm.add_clip("Cast", 1.2, 30, wrap_pose(lambda t: _cast_pose(t, 1.2, "sword"), 1.2, 0.6, 2.0))
    else:
        rm.add_clip("Idle", 2.5, 20, wrap_pose(lambda t: _idle_pose(t, 2.5, "sword"), 2.5, 0.24, 0.85))
        rm.add_clip("Move", 0.86, 30, wrap_pose(lambda t: _move_pose(t, 0.86, "sword"), 0.86, 0.34, 1.4))
        rm.add_clip("Attack", 1.05, 30, wrap_pose(lambda t: _attack_pose(t, 1.05, "sword"), 1.05, 0.5, 1.6))
        rm.add_clip("Cast", 1.3, 30, wrap_pose(lambda t: _cast_pose(t, 1.3, "sword"), 1.3, 0.55, 1.8))

    rm.add_clip("Dead", 1.1, 30, wrap_pose(lambda t: _dead_pose(t, 1.1, "sword"), 1.1, 0.1, 0.5))
    for cn, my in (("Idle", 0.01), ("Move", 0.005), ("Attack", 0.012), ("Dead", 0.018)):
        ground_clamp_clip(rm, cn, my)


# ---------------------------------------------------------------------------
# 1. Ragnaros (Firelord)
# ---------------------------------------------------------------------------

def build_ragnaros():
    rm = RiggedModel("boss_ragnaros")
    atlas = _build_atlas(2201, {
        "steel": (48, 44, 48), "gold": (232, 154, 44), "cloth_base": (168, 44, 16),
        "cape_base": (186, 42, 14), "cape_border": (255, 156, 40),
        "skin_base": (92, 78, 76), "leather_base": (68, 44, 26), "hair_base": (240, 96, 18),
        "dark_metal": (58, 52, 56), "dark_leather": (34, 28, 26), "wood_base": (46, 38, 36),
    }, [
        ("lava_rock", make_magma_rock(256, 2201, base=(66, 56, 58), glow=(255, 118, 20), vein_density=1.6), 0.12, 0.82),
        ("gem_fire", make_gold(256, (255, 146, 28), pattern=False), 0.15, 0.2),
        ("molten_gold", make_steel(256, (192, 112, 34), grime=0.2), 0.85, 0.34),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.06, shoulder_y=1.74, leg_x=0.17, arm_x=0.43)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    # Obsidian magma torso with molten core + bronze/saurian bracers
    add_torso(g, rm, spec, R["lava_rock"], R["lava_rock"], R["molten_gold"], R["cloth"],
              R["lava_rock"], R["dark_leather"], waist_r=(0.26, 0.18), chest_r=(0.34, 0.225), pecs=0.04)
    # Molten chest core furnace glow ring
    b_ch = rm.j("Chest")
    with g.push(mat_translate(0, spec.shoulder_y - 0.2, 0.225)):
        g.add_torus((0, 0, 0), 0.105, 0.02, (0, 0, 1), W, b_ch, segs_R=28, region=R["molten_gold"])
        g.add_sphere((0, 0, 0.01), 0.085, W, b_ch, rings=12, segs=16, scale=(1, 1, 0.45), region=R["gem_fire"])
    # Obsidian rocky waist faulds & magma greaves
    g.add_revolve([(0.28, -0.22), (0.27, -0.06), (0.255, 0.03)], 28, W, rm.j("Hips"),
                  region=R["lava_rock"], center=(0, spec.hip_y - 0.02, 0), scale_xz=(1, 0.78))
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["lava_rock"], R["lava_rock"], R["dark_leather"], R["molten_gold"], style="plate", s=1.12)
        add_armored_arm(g, rm, st, spec, R["lava_rock"], R["dark_metal"], R["molten_gold"], R["cloth"], style="plate", s=1.15)

    # Colossal obsidian lava-shoulder monoliths with upward fire-crystal spikes
    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        b_a = rm.j(f"Arm_{st}")
        px = sx * (spec.arm_x + 0.05)
        g.add_rounded_box((px, spec.shoulder_y + 0.12, 0), (0.32, 0.3, 0.42), 0.06, W, b_a, region=R["lava_rock"])
        # Glowing lava seams on shoulder front
        g.add_rounded_box((px, spec.shoulder_y + 0.1, 0.205), (0.05, 0.22, 0.02), 0.005, W, b_a, region=R["gem_fire"])
        # Crown of obsidian spikes + glowing magma tips on shoulders
        for k in range(5):
            a = (k - 2) * 0.42
            bx = px + sx * 0.08
            bz = math.sin(a) * 0.2
            tip = (bx + sx * (0.14 + 0.04 * abs(k - 2)), spec.shoulder_y + 0.48 - abs(k - 2) * 0.05, bz * 1.15)
            g.add_cyl_rel((bx, spec.shoulder_y + 0.22, bz), tip, 0.055, 0.005, 7, W, b_a, R["dark_metal"])
            g.add_sphere(tip, 0.02, W, b_a, rings=6, segs=8, region=R["gem_fire"])

    # Sulfuras-flame mantle (molten back plates + fiery cape)
    add_cape(g, rm, spec, R["cape"], length=1.35, top_w=0.5, bot_w=0.95)
    # Flame tongues rising behind shoulders
    for sx in (-1, 1):
        fp = [(sx * 0.2, spec.shoulder_y + 0.2, -0.18), (sx * 0.3, spec.shoulder_y + 0.42, -0.22), (sx * 0.24, spec.shoulder_y + 0.62, -0.2)]
        g.add_tube(fp, [0.055, 0.036, 0.005], 10, W, b_ch, region=R["gem_fire"])

    # Ragnaros head: rugged elemental face + crown of 7 upward molten horns
    hy = spec.head_y
    b_h = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["face"], head_s=1.28, jaw_w=0.115)
    add_glowing_eye_pair(g, b_h, R, hy, R["gem_fire"], dx=0.058, y_off=0.03, z_front=0.136, size=0.018)
    # Fiery mouth furnace glow
    g.add_rounded_box((0, hy - 0.075, 0.13), (0.07, 0.014, 0.016), 0.004, W, b_h, region=R["gem_fire"])
    # Jagged crown ring
    g.add_revolve([(0.175, 0.06), (0.19, 0.11), (0.172, 0.135)], 28, W, b_h, region=R["molten_gold"], center=(0, hy, -0.01), scale_xz=(1, 1.08))
    for k in range(7):
        a = math.pi * 0.52 + k * (math.pi * 0.96 / 6) if False else -math.pi * 0.1 + k * (math.pi * 1.2 / 6)
        # Arrange crown horns around full 360 (front ones shorter so face visible)
        ang = k * 2 * math.pi / 7 + 0.3
        r0 = 0.178
        bx, bz = math.cos(ang) * r0, math.sin(ang) * r0 * 1.06 - 0.01
        frontness = math.sin(ang)  # +1 = front
        hgt = 0.22 if frontness < 0.2 else 0.13
        tip = (bx * 1.35, hy + 0.14 + hgt, bz * 1.35 - 0.02)
        g.add_cyl_rel((bx, hy + 0.11, bz), tip, 0.034, 0.004, 8, W, b_h, R["dark_metal"])
        g.add_cyl_rel((bx * 1.12, hy + 0.11 + hgt * 0.45, bz * 1.12), tip, 0.018, 0.002, 6, W, b_h, R["gem_fire"])
    # Curved molten ram horns from temples
    add_ram_horns(g, b_h, R, (0, hy, 0.01), R["dark_metal"], size=1.35, spread=0.16)

    # Sulfuras hammer
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_sulfuras_hammer(g, rm, R))
    _finalize_boss_clips(rm, "sword", has_wings=False)
    return rm


# ---------------------------------------------------------------------------
# 2. Lich King (Arthas)
# ---------------------------------------------------------------------------

def build_lich_king():
    rm = RiggedModel("boss_lich_king")
    atlas = _build_atlas(2202, {
        "steel": (176, 206, 236), "gold": (130, 192, 242), "cloth_base": (24, 46, 88),
        "cloth_emblem": "holy_cross", "cape_base": (20, 42, 78), "cape_border": (126, 206, 255),
        "skin_base": (214, 222, 232), "hair_base": (206, 214, 224), "leather_base": (42, 52, 70),
        "dark_metal": (44, 58, 82), "fur_base": (88, 118, 152), "chainmail_col": (112, 138, 170),
    }, [
        ("frosty_plate", make_steel(256, (176, 208, 240), grime=0.08), 0.88, 0.24),
        ("gem_frost", make_gold(256, (90, 222, 255), pattern=False), 0.15, 0.12),
        ("rune_blade", make_rune_blade_tex(256, (36, 56, 86), (110, 228, 255)), 0.85, 0.25),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.05, shoulder_y=1.68, leg_x=0.16, arm_x=0.4)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["frosty_plate"], R["gold"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.25, 0.17), chest_r=(0.32, 0.205), pecs=0.03)
    # Dreadplate blue steel fauld plates + ice tabard
    b_h, b_ch = rm.j("Hips"), rm.j("Chest")
    for li in range(4):
        y_b = spec.hip_y - 0.07 - li * 0.066
        r_b = 0.26 + li * 0.014
        g.add_revolve([(r_b, -0.032), (r_b * 1.02, 0), (r_b * 0.98, 0.032)], 28, W, b_h,
                      region=R["frosty_plate"], center=(0, y_b, 0), scale_xz=(1, 0.76))
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.75, width=0.3, back=False)
    add_cape(g, rm, spec, R["cape"], length=1.42, top_w=0.5, bot_w=0.96)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["frosty_plate"], R["chainmail"], R["leather"], R["gold"], style="hero")
        add_armored_arm(g, rm, st, spec, R["frosty_plate"], R["chainmail"], R["gold"], R["cloth"], style="hero", s=1.06)

    # Skull-crested Lich King pauldrons
    add_spiked_pauldrons(g, rm, spec, R, R["frosty_plate"], R["gold"], R["plate_bright"], size=0.21, n_spikes=3, bone_skulls=True)

    # Helm of Domination: iconic dark steel + gold-trimmed helm with sweeping central crest and blue eye glow
    hy = spec.head_y
    b_h = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=1.02, jaw_w=0.095)
    # Dark beard of Arthas below helm
    bp = [(0, hy - 0.1, 0.1), (0, hy - 0.2, 0.108), (0, hy - 0.29, 0.095)]
    g.add_tube(bp, [0.042, 0.034, 0.012], 10, W, b_h, region=R["hair"])
    # Helm bowl covering cranium down to brow, with nasal guard & cheek plates
    g.add_revolve([(0.144, -0.05), (0.156, 0.05), (0.15, 0.12), (0.118, 0.19), (0.05, 0.23), (0.0, 0.24)],
                  32, W, b_h, region=R["dark_metal"], center=(0, hy, -0.008), scale_xz=(1.02, 1.08))
    # Brow band gold with central icy diamond gem
    g.add_revolve([(0.159, 0.04), (0.16, 0.088)], 32, W, b_h, region=R["gold"], center=(0, hy, -0.005), scale_xz=(1.02, 1.1))
    g.add_sphere((0, hy + 0.095, 0.165), 0.03, W, b_h, rings=8, segs=12, scale=(0.8, 1.3, 0.55), region=R["gem_frost"])
    # Glowing blue eye slits
    g.add_rounded_box((0, hy + 0.025, 0.154), (0.19, 0.018, 0.022), 0.004, W, b_h, region=R["dark_leather"])
    add_glowing_eye_pair(g, b_h, R, hy, R["gem_frost"], dx=0.046, y_off=0.025, z_front=0.16, size=0.018)
    # Nasal guard ridge
    g.add_rounded_box((0, hy - 0.03, 0.156), (0.016, 0.12, 0.018), 0.004, W, b_h, region=R["dark_metal"])
    # Helm of Domination signature upward swept crown horns (2 huge side prongs + center fin)
    for sx in (-1, 1):
        hp = [(sx * 0.12, hy + 0.1, 0.06), (sx * 0.22, hy + 0.26, 0.02), (sx * 0.27, hy + 0.46, -0.04), (sx * 0.24, hy + 0.62, -0.1)]
        g.add_tube(hp, [0.042, 0.034, 0.022, 0.004], 12, W, b_h, region=R["dark_metal"])
        g.add_tube([(sx * 0.14, hy + 0.11, 0.09), (sx * 0.19, hy + 0.23, 0.06)], [0.022, 0.014], 8, W, b_h, region=R["gold"])
    # Central tall sword-crest blade rising off forehead
    crest_pts = [(0, hy + 0.13, 0.11), (0, hy + 0.34, 0.12), (0, hy + 0.54, 0.05)]
    g.add_tube(crest_pts, [0.026, 0.022, 0.004], 10, W, b_h, region=R["dark_metal"], oval=(0.28, 1.4))
    # Fur collar mantle around neck
    g.add_torus((0, spec.shoulder_y + 0.03, -0.01), 0.21, 0.065, (0, 1, 0), W, b_ch, segs_R=26, segs_r=10, region=R["fur"])

    # Frostmourne in right hand
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_frostmourne(g, rm, R))
    _finalize_boss_clips(rm, "sword", has_wings=False)
    return rm


def add_fel_warglaive(g, rm, hand_name, R):
    """Illidan warglaive: grip along Z, wide curved crescent moon blade fanning outward in XY plane with emerald fel edge."""
    b_h = rm.j(hand_name)
    jm = rm.joint_frame(hand_name) @ mat_translate(0, -0.055, 0)
    with g.push(jm):
        g.add_tube([(0, 0, -0.2), (0, 0, 0.2)], [0.024, 0.024], 14, W, b_h, region=R["dark_leather"])
        for zc in (-0.2, 0.2):
            g.add_torus((0, 0, zc), 0.05, 0.015, (0, 0, 1), W, b_h, segs_R=20, region=R["gold"])
        n_arc = 36
        secs = []
        for i in range(n_arc + 1):
            u = i / n_arc
            a = -1.25 + u * 3.4
            belly = math.sin(math.pi * u) ** 0.7
            r_in = 0.30 - 0.04 * belly
            r_out = 0.30 + 0.19 * belly
            # Sweep crescent center along -X slightly so outer belly points to -X (outside of body)
            cx_off = -0.12
            x_in, y_in = cx_off + math.cos(a) * r_in, math.sin(a) * r_in * 1.2
            x_out, y_out = cx_off + math.cos(a) * r_out, math.sin(a) * r_out * 1.2
            xm, ym = x_in * 0.5 + x_out * 0.5, y_in * 0.5 + y_out * 0.5
            t = 0.02 * belly + 0.005
            secs.append([(xm, ym, -t), (x_out, y_out, -t * 0.35), (x_out, y_out, t * 0.35), (xm, ym, t)])
        # Build clean cross-section with 4 points diamond: inner-spine -> mid +Z -> outer -> mid -Z
        secs = []
        for i in range(n_arc + 1):
            u = i / n_arc
            a = -1.25 + u * 3.4
            belly = math.sin(math.pi * u) ** 0.7
            r_in = 0.28 - 0.03 * belly
            r_out = 0.28 + 0.24 * belly
            cx_off = -0.14
            x_in, y_in = cx_off + math.cos(a) * r_in, math.sin(a) * r_in * 1.18
            x_out, y_out = cx_off + math.cos(a) * r_out, math.sin(a) * r_out * 1.18
            xm, ym = (x_in + x_out) * 0.5, (y_in + y_out) * 0.5
            t = 0.022 * belly + 0.005
            secs.append([(x_in, y_in, 0), (xm, ym, t), (x_out, y_out, 0), (xm, ym, -t)])
        g.add_loft(secs, W, b_h, region=R["warglaive_steel"])

        # Emerald glowing edge strip along outer curve (using add_tube along outer points)
        outer_pts = []
        inner_pts = []
        for i in range(n_arc + 1):
            u = i / n_arc
            a = -1.25 + u * 3.4
            belly = math.sin(math.pi * u) ** 0.7
            r_out = 0.28 + 0.24 * belly
            r_in = 0.28 - 0.03 * belly
            outer_pts.append((-0.14 + math.cos(a) * (r_out * 0.97), math.sin(a) * (r_out * 0.97) * 1.18, 0))
            inner_pts.append((-0.14 + math.cos(a) * r_in, math.sin(a) * r_in * 1.18, 0))
        g.add_tube(outer_pts, 0.014, 8, W, b_h, region=R["gem_fel"])
        g.add_tube(inner_pts, 0.017, 10, W, b_h, region=R["gold"])
        # Fel rune beads along blade face
        for k in range(4, n_arc - 3, 5):
            p_in = inner_pts[k]
            p_out = outer_pts[k]
            px, py = (p_in[0] + p_out[0]) * 0.5, (p_in[1] + p_out[1]) * 0.5
            for sz in (-0.022, 0.022):
                g.add_sphere((px, py, sz), 0.018, W, b_h, rings=6, segs=8, region=R["gem_fel"])
        g.add_cyl_rel(inner_pts[0], (inner_pts[0][0] - 0.08, inner_pts[0][1] - 0.2, 0), 0.028, 0.004, 8, W, b_h, R["dark_metal"])



# ---------------------------------------------------------------------------
# 3. Illidan Stormrage (Demon Hunter with wings & twin warglaives)
# ---------------------------------------------------------------------------

def build_illidan():
    rm = RiggedModel("boss_illidan")
    atlas = _build_atlas(2203, {
        "steel": (74, 84, 98), "gold": (222, 176, 68), "cloth_base": (38, 28, 54),
        "cape_base": (30, 22, 44), "skin_base": (152, 116, 190), "leather_base": (48, 36, 38),
        "dark_leather": (24, 20, 30), "hair_base": (24, 22, 28), "dark_metal": (52, 58, 70),
        "fur_base": (92, 78, 104), "wood_base": (44, 34, 40),
    }, [
        ("wing_mem", make_skin(256, (84, 52, 110)), 0.05, 0.65),
        ("gem_fel", make_gold(256, (80, 255, 90), pattern=False), 0.1, 0.15),
        ("warglaive_steel", make_steel(256, (54, 62, 72), grime=0.16), 0.88, 0.28),
        ("fel_horn", make_bone(256, (48, 38, 58)), 0.1, 0.5),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.04, shoulder_y=1.66, leg_x=0.16, arm_x=0.38)
    create_biped_rig(rm, spec, cape=False)
    add_wing_rig(rm, spec, span=1.2, spread_z=-0.16)
    g = rm.geo

    # Bare muscular night-elf chest (skin) with glowing green fel tattoo bands & leather chest harness
    add_torso(g, rm, spec, R["skin"], R["skin"], R["gold"], R["dark_leather"],
              R["skin"], R["leather"], waist_r=(0.210, 0.146), chest_r=(0.295, 0.192), pecs=0.032, collar_style="none")
    b_ch = rm.j("Chest")
    # Glowing fel tattoos across torso
    for sx in (-1, 1):
        tp = [(sx * 0.05, spec.shoulder_y - 0.04, 0.16), (sx * 0.16, spec.shoulder_y - 0.13, 0.192),
              (sx * 0.06, spec.shoulder_y - 0.24, 0.178), (sx * 0.14, spec.shoulder_y - 0.32, 0.152)]
        g.add_tube(tp, 0.011, 8, W, b_ch, region=R["gem_fel"])
        # X-strap leather harness
        sp = [(sx * 0.14, spec.shoulder_y + 0.02, 0.1), (sx * 0.18, spec.shoulder_y - 0.2, 0.195), (sx * -0.1, spec.hip_y + 0.06, 0.16)]
        g.add_tube(sp, 0.022, 10, W, b_ch, region=R["dark_leather"], oval=(1, 0.4))

    # Leather waist belt with skull buckle, dark cloth leg wraps & hoof-like shin guards
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["skin"], R["dark_leather"], R["leather"], R["gold"], style="ranger")
        add_armored_arm(g, rm, st, spec, R["skin"], R["skin"], R["gold"], R["leather"], style="ranger", s=1.03, pauldron_s=0.0)
        # Spiked leather wrist bracers
        sx = -1 if st == "L" else 1
        b_f = rm.j(f"Forearm_{st}")
        g.add_revolve([(0.066, -0.05), (0.072, 0.0), (0.064, 0.06)], 18, W, b_f,
                      center=(sx * spec.arm_x, spec.wrist_y + 0.08, 0.005), region=R["dark_leather"])
    # Fur loincloth / kilt front & back with gold ornaments
    add_tabard(g, rm, spec, R["fur"], top_y=spec.hip_y - 0.04, length=0.52, width=0.3, back=False)
    add_tabard(g, rm, spec, R["fur"], top_y=spec.hip_y - 0.04, length=0.5, width=0.28, back=True)

    # Bone/steel spiked pauldrons on bare shoulders (one larger with skull)
    add_spiked_pauldrons(g, rm, spec, R, R["leather"], R["gold"], R["bone"], size=0.16, n_spikes=3)

    # Demon wings on Wing joints
    add_membrane_wings(g, rm, R, span=1.22, wing_reg=R["wing_mem"], bone_reg=R["fel_horn"], rib_reg=R["fel_horn"])

    # Illidan head: dark blindfold over eyes, burning green eyes above band, huge curved demon horns + dark mane
    hy = spec.head_y
    b_h = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=1.06, jaw_w=0.096)
    # Dark mane of hair cascading behind head (back half only so it never covers face)
    for k in range(16):
        ang = math.pi * 0.92 + (k / 15.0) * math.pi * 1.16
        bx, bz = math.cos(ang) * 0.13, math.sin(ang) * 0.125 - 0.01
        pts = [(bx, hy + 0.13, bz), (bx * 1.2, hy - 0.08, bz * 1.15 - 0.03), (bx * 1.3, hy - 0.32, bz * 1.2 - 0.05)]
        g.add_tube(pts, [0.03, 0.026, 0.008], 8, W, b_h, region=R["hair"])
    # Blindfold band wrapping front across eye level
    g.add_revolve([(0.134, -0.012), (0.136, 0.052)], 28, W, b_h, region=R["dark_leather"], center=(0, hy + 0.006, 0.0), scale_xz=(1, 1.12))
    # Dark cloth front strap relief on blindfold
    g.add_rounded_box((0, hy + 0.025, 0.135), (0.165, 0.05, 0.012), 0.004, W, b_h, region=R["dark_leather"])
    # Burning green fel eyes shining right through/above blindfold
    add_glowing_eye_pair(g, b_h, R, hy, R["gem_fel"], dx=0.048, y_off=0.025, z_front=0.142, size=0.016)
    # Great curved demon horns sweeping up from temples
    for sx in (-1, 1):
        hp = [(sx * 0.11, hy + 0.1, -0.01), (sx * 0.25, hy + 0.2, -0.02), (sx * 0.34, hy + 0.38, -0.03), (sx * 0.29, hy + 0.55, -0.01)]
        g.add_tube(hp, [0.05, 0.038, 0.024, 0.004], 12, W, b_h, region=R["fel_horn"])
        g.add_torus(hp[0], 0.048, 0.01, (0.6, 0.5, 0), W, b_h, segs_R=16, region=R["gold"])

    # Twin fel Azzinoth warglaives (larger crescent blades with glowing green rune accents)
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_fel_warglaive(g, rm, "Hand_R", R))
    _record_weapon(rm, lambda: add_fel_warglaive(g, rm, "Hand_L", R))
    _finalize_boss_clips(rm, "dual_wield", has_wings=True)
    return rm


# ---------------------------------------------------------------------------
# 4. Kel'Thuzad (Lich Arch-Lich of Naxxramas)
# ---------------------------------------------------------------------------

def build_kelthuzad():
    rm = RiggedModel("boss_kelthuzad")
    atlas = _build_atlas(2204, {
        "steel": (156, 176, 196), "gold": (198, 166, 96), "cloth_base": (38, 28, 72),
        "cloth_emblem": "holy_cross", "cape_base": (28, 20, 54), "cape_border": (100, 214, 236),
        "skin_base": (198, 208, 214), "hair_base": (220, 232, 240), "leather_base": (42, 32, 58),
        "dark_metal": (56, 48, 78), "dark_leather": (28, 22, 40),
    }, [
        ("gem_frost", make_gold(256, (90, 224, 255), pattern=False), 0.1, 0.15),
        ("bone_dark", make_bone(256, (168, 174, 182)), 0.05, 0.55),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.02, shoulder_y=1.58, leg_x=0.14, arm_x=0.35)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["cloth"], R["dark_metal"], R["gold"], R["cloth"],
              R["plain_cloth"], R["leather"], waist_r=(0.21, 0.15), chest_r=(0.27, 0.175), pecs=0.0)
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.98, hem_r=0.48, waist_r=0.225, pleats=14, jagged=0.04)
    add_cape(g, rm, spec, R["cape"], length=1.4, top_w=0.46, bot_w=0.94)

    # Skeletal sternum ribs overlay on purple robe + glowing frost heart orb
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    for r_i in range(4):
        yy = spec.shoulder_y - 0.08 - r_i * 0.072
        rib_w = 0.21 - r_i * 0.018
        for sx in (-1, 1):
            pts = [(0, yy + 0.02, 0.175), (sx * rib_w * 0.6, yy - 0.01, 0.178), (sx * rib_w, yy - 0.025, 0.12)]
            g.add_tube(pts, 0.014, 8, W, b_ch, region=R["bone"])
    # Spine column down back & front sternum
    g.add_cyl_rel((0, spec.shoulder_y - 0.02, 0.172), (0, spec.hip_y + 0.12, 0.162), 0.02, 0.018, 8, W, b_ch, R["bone"])
    # Floating frost crystals orbiting near chest
    for k in range(4):
        a = k * math.pi / 2 + 0.4
        g.add_sphere((math.cos(a) * 0.36, spec.shoulder_y + 0.06 + (k % 2) * 0.1, math.sin(a) * 0.25), 0.042, W, b_ch,
                     rings=8, segs=6, scale=(0.7, 1.6, 0.7), region=R["gem_frost"])

    # High necromantic shoulder armor with skulls and curved bone horns
    add_spiked_pauldrons(g, rm, spec, R, R["dark_metal"], R["gold"], R["bone"], size=0.19, n_spikes=3, bone_skulls=True)
    for st in ("L", "R"):
        add_armored_arm(g, rm, st, spec, R["cloth"], R["dark_metal"], R["gold"], R["cloth"], style="cloth", s=1.0, pauldron_s=0.75)

    # Lich head: skeletal bone face with deep eye sockets and cyan soul-fire eyes, multi-spiked bone crown, dark hair wisps
    hy = spec.head_y
    b_hd = rm.j("Head")
    add_skull_head(rm, spec, R["bone"], R["bone"], head_s=1.12, jaw_w=0.1)
    for sx in (-1, 1):
        g.add_sphere((sx * 0.05, hy + 0.024, 0.128), 0.03, W, b_hd, rings=8, segs=12, region=R["dark_leather"])
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_frost"], dx=0.05, y_off=0.024, z_front=0.129, size=0.016)
    # Lich Crown: golden circlet + 5 upward spikes with cyan gem tips
    g.add_revolve([(0.148, 0.08), (0.154, 0.13), (0.146, 0.145)], 28, W, b_hd, region=R["gold"], center=(0, hy, -0.01), scale_xz=(1.0, 1.1))
    for k in range(7):
        ang = k * 2 * math.pi / 7 + 0.45
        r0 = 0.148
        bx, bz = math.cos(ang) * r0, math.sin(ang) * r0 * 1.1 - 0.01
        hgt = 0.24 if math.sin(ang) < 0.3 else 0.13
        g.add_cyl_rel((bx, hy + 0.14, bz), (bx * 1.18, hy + 0.14 + hgt, bz * 1.15 - 0.03), 0.025, 0.003, 6, W, b_hd, R["bone"])

    # Rotating ring of floating bone talismans & skulls around waist (Lich King soul cages)
    for k in range(12):
        ang = k * 2 * math.pi / 12
        px_s, pz_s = math.cos(ang) * 0.32, math.sin(ang) * 0.24
        g.add_sphere((px_s, spec.hip_y - 0.02, pz_s), 0.048, W, b_h, rings=10, segs=14, scale=(1, 1.1, 0.9), region=R["bone"])
        g.add_cyl_rel((px_s, spec.hip_y + 0.04, pz_s), (px_s * 1.1, spec.hip_y + 0.1, pz_s * 1.1), 0.012, 0.004, 6, W, b_h, R["gold"])

    # Staff of the Arch-Lich
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_kelthuzad_staff(g, rm, R))
    _finalize_boss_clips(rm, "staff", has_wings=False)
    return rm


# ---------------------------------------------------------------------------
# 5. Kil'jaeden (Deceiver) & 6. Archimonde (Defiler) - Eredar Titan Lords
# ---------------------------------------------------------------------------

def _build_eredar_lord(name, seed, skin_base, eye_col, horn_reg_col, pauldron_style):
    rm = RiggedModel(name)
    atlas = _build_atlas(seed, {
        "steel": (64, 58, 72), "gold": (214, 168, 64), "cloth_base": (74, 18, 22) if seed % 2 else (34, 24, 52),
        "cape_base": (68, 16, 20) if seed % 2 else (28, 20, 46),
        "skin_base": skin_base, "leather_base": (58, 38, 32), "hair_base": (40, 30, 34),
        "dark_metal": (48, 42, 58), "bone_base": horn_reg_col, "dark_leather": (32, 24, 32),
    }, [
        ("wing_mem", make_skin(256, (58, 22, 30) if seed % 2 else (34, 30, 54)), 0.05, 0.62),
        ("gem_fel", make_gold(256, eye_col, pattern=False), 0.1, 0.14),
        ("eredar_plate", make_steel(256, (72, 56, 66) if seed % 2 else (52, 54, 78), grime=0.14), 0.86, 0.32),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.12, shoulder_y=1.8, leg_x=0.18, arm_x=0.44)
    create_biped_rig(rm, spec, cape=True)
    add_wing_rig(rm, spec, span=1.32, spread_z=-0.18)
    g = rm.geo

    # Heavy demonic cuirass with fel core sigil + tabard skirt
    add_torso(g, rm, spec, R["eredar_plate"], R["dark_metal"], R["dark_metal"], R["cloth"],
              R["dark_leather"], R["leather"], waist_r=(0.27, 0.19), chest_r=(0.35, 0.23), pecs=0.035)
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    with g.push(mat_translate(0, spec.shoulder_y - 0.22, 0.232)):
        g.add_sphere((0, 0, 0.01), 0.085, W, b_ch, rings=12, segs=18, scale=(1.1, 1.2, 0.45), region=R["gem_fel"])
        g.add_torus((0, 0, 0), 0.105, 0.016, (0, 0, 1), W, b_ch, segs_R=26, region=R["gold"])
    # Battle skirt lames + crimson loincloth tabard
    for li in range(3):
        r_b = 0.28 + li * 0.016
        g.add_revolve([(r_b, -0.04), (r_b * 1.02, 0), (r_b * 0.98, 0.04)], 28, W, b_h,
                      region=R["eredar_plate"], center=(0, spec.hip_y - 0.06 - li * 0.075, 0), scale_xz=(1, 0.76))
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.08, length=0.86, width=0.34, back=False)
    add_cape(g, rm, spec, R["cape"], length=1.45, top_w=0.52, bot_w=1.02)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["eredar_plate"], R["dark_metal"], R["dark_leather"], R["gold"], style="hero", s=1.12)
        add_armored_arm(g, rm, st, spec, R["eredar_plate"], R["dark_metal"], R["gold"], R["skin"], style="hero", s=1.12)

    # Massive horned Eredar shoulder pauldrons with spikes
    add_spiked_pauldrons(g, rm, spec, R, R["eredar_plate"], R["gold"], R["dark_metal"], size=0.24, n_spikes=4, bone_skulls=(pauldron_style == "skull"))

    # Great demon wings
    add_membrane_wings(g, rm, R, span=1.36, wing_reg=R["wing_mem"], bone_reg=R["dark_metal"], rib_reg=R["dark_metal"])

    # Eredar head: elongated face with brow ridge, glowing eyes, beard tendrils, colossal ram horns
    hy = spec.head_y
    b_hd = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=1.24, jaw_w=0.112)
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fel"], dx=0.058, y_off=0.03, z_front=0.134, size=0.016)
    # Eredar goatee tendrils
    for k in range(5):
        ox = (k - 2) * 0.028
        g.add_tube([(ox, hy - 0.11, 0.12), (ox * 1.1, hy - 0.22, 0.13), (ox * 0.8, hy - 0.32, 0.11)], [0.02, 0.015, 0.004], 8, W, b_hd, region=R["hair"])
    # Chin beard ring instead of neck bar removed; keep clean jawline
    # Crown diadem
    g.add_revolve([(0.162, 0.08), (0.168, 0.12), (0.16, 0.135)], 28, W, b_hd, region=R["gold"], center=(0, hy, -0.01), scale_xz=(1, 1.1))
    # Huge swept ram horns curling forward (Kil'jaeden / Archimonde iconic)
    add_ram_horns(g, b_hd, R, (0, hy, 0.01), R["dark_metal"], size=1.85, spread=0.19)
    # Central forehead horn spike pair
    for sx in (-1, 1):
        hp = [(sx * 0.07, hy + 0.13, 0.13), (sx * 0.11, hy + 0.3, 0.16), (sx * 0.1, hy + 0.42, 0.12)]
        g.add_tube(hp, [0.032, 0.022, 0.003], 10, W, b_hd, region=R["bone"])
    return rm, spec, R, b_hd


def build_kiljaeden():
    rm, spec, R, b_hd = _build_eredar_lord(
        "boss_kiljaeden", 2205, skin_base=(198, 64, 56), eye_col=(120, 255, 90),
        horn_reg_col=(228, 218, 198), pauldron_style="smooth"
    )
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_fel_staff_sargeras(g=rm.geo, rm=rm, R=R))
    _finalize_boss_clips(rm, "staff", has_wings=True)
    return rm


def build_archimonde():
    rm, spec, R, b_hd = _build_eredar_lord(
        "boss_archimonde", 2206, skin_base=(124, 136, 168), eye_col=(140, 255, 110),
        horn_reg_col=(210, 206, 196), pauldron_style="skull"
    )
    # Archimonde wields a colossal fel-infused Legion greatsword
    rm.weapon_ranges = []
    def _arch_sword():
        frame = rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0.0)
        add_sword(rm.geo, frame, R["eredar_plate"], R["gold"], R["dark_leather"], rm.j("Hand_R"), length=1.25, half_w=0.062)
        # Glowing fel rune strips down blade center
        with rm.geo.push(frame):
            for sx in (-0.022, 0.022):
                rm.geo.add_rounded_box((sx, 0.014, 0.72), (0.01, 0.006, 0.92), 0.002, W, rm.j("Hand_R"), region=R["gem_fel"])
    _record_weapon(rm, _arch_sword)
    _finalize_boss_clips(rm, "sword", has_wings=True)
    return rm


# ---------------------------------------------------------------------------
# 7. Nefarian (Black Dragon Prince, Humanoid Dragon Aspect)
# ---------------------------------------------------------------------------

def build_nefarian():
    rm = RiggedModel("boss_nefarian")
    atlas = _build_atlas(2207, {
        "steel": (68, 70, 78), "gold": (208, 136, 52), "cloth_base": (120, 26, 22),
        "cape_base": (98, 20, 18), "cape_border": (232, 132, 44),
        "skin_base": (88, 84, 98), "leather_base": (48, 34, 30), "hair_base": (28, 26, 30),
        "dark_metal": (42, 44, 52), "bone_base": (226, 214, 192),
    }, [
        ("dragon_scale", make_scale_skin(256, (86, 82, 100), (40, 36, 46)), 0.45, 0.45),
        ("magma_vein", make_magma_rock(256, 2207, base=(42, 40, 46), glow=(255, 126, 24)), 0.35, 0.62),
        ("gem_fire", make_gold(256, (255, 120, 24), pattern=False), 0.15, 0.18),
        ("wing_mem", make_skin(256, (64, 40, 46)), 0.05, 0.62),
        ("obsidian_edge", make_steel(256, (120, 70, 52), grime=0.14), 0.88, 0.26),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.08, shoulder_y=1.74, leg_x=0.17, arm_x=0.42)
    create_biped_rig(rm, spec, cape=True)
    add_wing_rig(rm, spec, span=1.3, spread_z=-0.16)
    g = rm.geo

    # Molten dragonscale armor chest with Deathwing-style riveted plates
    add_torso(g, rm, spec, R["dragon_scale"], R["magma_vein"], R["gold"], R["cloth"],
              R["dragon_scale"], R["leather"], waist_r=(0.26, 0.18), chest_r=(0.33, 0.215), pecs=0.035)
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    # Molten magma cracks across chest & shoulders
    for sx in (-1, 1):
        mp = [(sx * 0.04, spec.shoulder_y + 0.01, 0.2), (sx * 0.15, spec.shoulder_y - 0.14, 0.218), (sx * 0.05, spec.shoulder_y - 0.32, 0.19)]
        g.add_tube(mp, 0.014, 8, W, b_ch, region=R["gem_fire"])
    # Metal harness plates bolted onto chest (Deathwing signature metal bands)
    for y_b in (spec.shoulder_y - 0.12, spec.shoulder_y - 0.3):
        with g.push(mat_translate(0, y_b, 0)):
            g.add_revolve([(0.342, -0.02), (0.346, 0.02)], 28, W, b_ch, region=R["dark_metal"], center=(0, 0, 0.006), scale_xz=(0.98, 0.66))

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dragon_scale"], R["magma_vein"], R["dark_leather"], R["gold"], style="hero", s=1.08)
        add_armored_arm(g, rm, st, spec, R["dragon_scale"], R["dragon_scale"], R["gold"], R["skin"], style="hero", s=1.06)

    # Dragon-crest shoulder armor with obsidian spikes
    add_spiked_pauldrons(g, rm, spec, R, R["magma_vein"], R["gold"], R["dark_metal"], size=0.21, n_spikes=4)

    # Black dragon bat wings
    add_membrane_wings(g, rm, R, span=1.34, wing_reg=R["wing_mem"], bone_reg=R["dark_metal"], rib_reg=R["dark_metal"])
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.48, bot_w=0.9)

    # Dragon-aspect head: dark scaled helm/face, blazing molten eyes, swept-back dragon horns & brow spikes
    hy = spec.head_y
    b_hd = rm.j("Head")
    add_skull_head(rm, spec, R["dragon_scale"], R["dragon_scale"], head_s=1.14, jaw_w=0.106)
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fire"], dx=0.054, y_off=0.028, z_front=0.128, size=0.015)
    # Jawline obsidian teeth
    for k in range(6):
        tx = (k - 2.5) * 0.025
        g.add_cyl_rel((tx, hy - 0.075, 0.132), (tx, hy - 0.102, 0.128), 0.009, 0.002, 5, W, b_hd, R["bone"])
    # Sweeping dragon horns extending straight back along skull (characteristic of black dragons)
    for sx in (-1, 1):
        hp = [(sx * 0.12, hy + 0.12, -0.01), (sx * 0.22, hy + 0.24, -0.14), (sx * 0.3, hy + 0.38, -0.32), (sx * 0.33, hy + 0.48, -0.48)]
        g.add_tube(hp, [0.044, 0.034, 0.02, 0.004], 12, W, b_hd, region=R["dark_metal"])
        # Cheek frill spike
        hp2 = [(sx * 0.135, hy - 0.03, -0.01), (sx * 0.23, hy - 0.02, -0.14), (sx * 0.28, hy + 0.03, -0.24)]
        g.add_tube(hp2, [0.026, 0.016, 0.003], 10, W, b_hd, region=R["dark_metal"])

    # Black Dragon greatsword with molten edge veins
    rm.weapon_ranges = []
    def _nef_sword():
        frame = rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0.0)
        add_sword(rm.geo, frame, R["magma_vein"], R["gold"], R["dark_leather"], rm.j("Hand_R"), length=1.2, half_w=0.064)
        with rm.geo.push(frame):
            rm.geo.add_rounded_box((0, 0.015, 0.7), (0.012, 0.006, 0.92), 0.002, W, rm.j("Hand_R"), region=R["gem_fire"])
    _record_weapon(rm, _nef_sword)
    _finalize_boss_clips(rm, "sword", has_wings=True)
    return rm


# ---------------------------------------------------------------------------
# 8. Tichondrius (Nathrezim Dreadlord)
# ---------------------------------------------------------------------------

def build_tichondrius():
    rm = RiggedModel("boss_tichondrius")
    atlas = _build_atlas(2208, {
        "steel": (68, 78, 102), "gold": (196, 152, 74), "cloth_base": (46, 20, 58),
        "cape_base": (36, 14, 48), "cape_border": (120, 220, 128),
        "skin_base": (116, 128, 168), "leather_base": (46, 34, 56), "hair_base": (28, 24, 38),
        "dark_metal": (44, 46, 62), "bone_base": (224, 214, 192), "dark_leather": (28, 24, 38),
    }, [
        ("wing_mem", make_skin(256, (52, 26, 66)), 0.05, 0.58),
        ("gem_fel", make_gold(256, (90, 255, 110), pattern=False), 0.1, 0.14),
        ("dread_plate", make_steel(256, (92, 100, 134), grime=0.14), 0.86, 0.3),
        ("scythe_blade", make_steel(256, (64, 92, 76), grime=0.1), 0.82, 0.24),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.06, shoulder_y=1.7, leg_x=0.16, arm_x=0.4)
    create_biped_rig(rm, spec, cape=True)
    add_wing_rig(rm, spec, span=1.38, spread_z=-0.15)
    g = rm.geo

    # Dark blue dreadlord armor chest with claw-ribs & fel heart amulet
    add_torso(g, rm, spec, R["dread_plate"], R["dark_metal"], R["gold"], R["cloth"],
              R["dark_metal"], R["leather"], waist_r=(0.245, 0.165), chest_r=(0.31, 0.198), pecs=0.03)
    b_ch, b_h = rm.j("Chest"), rm.j("Hips")
    for sx in (-1, 1):
        for k in range(3):
            y0 = spec.shoulder_y - 0.1 - k * 0.075
            g.add_tube([(0, y0, 0.198), (sx * 0.18, y0 - 0.03, 0.18), (sx * 0.26, y0 - 0.05, 0.12)], 0.012, 8, W, b_ch, region=R["gold"])
    # Purple war skirt & cape
    add_robe_skirt(g, rm, spec, R["cloth"], R["gold"], length=0.74, hem_r=0.36, waist_r=0.235, pleats=10, jagged=0.07)
    add_cape(g, rm, spec, R["cape"], length=1.38, top_w=0.48, bot_w=0.92)

    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dread_plate"], R["dark_metal"], R["dark_leather"], R["gold"], style="ranger", s=1.05)
        add_armored_arm(g, rm, st, spec, R["dread_plate"], R["dark_metal"], R["gold"], R["skin"], style="ranger", s=1.04)

    # Claw-spiked shoulder plates with long back-swept bone hooks
    add_spiked_pauldrons(g, rm, spec, R, R["dread_plate"], R["gold"], R["bone"], size=0.2, n_spikes=3)

    # Vast vampire-gargoyle bat wings
    add_membrane_wings(g, rm, R, span=1.4, wing_reg=R["wing_mem"], bone_reg=R["dark_metal"], rib_reg=R["dark_metal"])

    # Dreadlord head: fanged vampire jaw, glowing green eyes, swept curved horns, long pointed ears
    hy = spec.head_y
    b_hd = rm.j("Head")
    add_skull_head(rm, spec, R["skin"], R["skin"], head_s=1.14, jaw_w=0.105)
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fel"], dx=0.054, y_off=0.026, z_front=0.128, size=0.015)
    # Vampire fangs & jaw tusks
    for sx in (-1, 1):
        g.add_cyl_rel((sx * 0.034, hy - 0.062, 0.135), (sx * 0.034, hy - 0.098, 0.134), 0.01, 0.002, 6, W, b_hd, R["bone"])
        # Long pointed gargoyle ears
        ep = [(sx * 0.13, hy + 0.01, -0.01), (sx * 0.23, hy + 0.07, -0.04), (sx * 0.29, hy + 0.13, -0.07)]
        g.add_tube(ep, [0.03, 0.018, 0.003], 8, W, b_hd, region=R["skin"])
    # Golden headband + swept curved nathrezim horns
    g.add_revolve([(0.144, 0.07), (0.15, 0.105), (0.142, 0.12)], 28, W, b_hd, region=R["gold"], center=(0, hy, -0.005), scale_xz=(1, 1.08))
    add_ram_horns(g, b_hd, R, (0, hy + 0.02, -0.01), R["bone"], size=1.25, spread=0.14)
    # Black mane of dreadlord hair down back
    for k in range(12):
        ang = math.pi * 0.95 + (k / 11.0) * math.pi * 1.1
        bx, bz = math.cos(ang) * 0.14, math.sin(ang) * 0.13 - 0.02
        g.add_tube([(bx, hy + 0.14, bz), (bx * 1.15, hy - 0.12, bz - 0.04), (bx * 1.1, hy - 0.32, bz - 0.06)],
                   [0.03, 0.024, 0.006], 8, W, b_hd, region=R["hair"])

    # Soul harvester scythe
    rm.weapon_ranges = []
    _record_weapon(rm, lambda: add_soul_scythe(g, rm, R))
    _finalize_boss_clips(rm, "sword", has_wings=True)
    return rm


BOSS_BUILDERS = {
    "ragnaros": build_ragnaros,
    "lich_king": build_lich_king,
    "illidan": build_illidan,
    "kelthuzad": build_kelthuzad,
    "kiljaeden": build_kiljaeden,
    "archimonde": build_archimonde,
    "nefarian": build_nefarian,
    "tichondrius": build_tichondrius,
}
