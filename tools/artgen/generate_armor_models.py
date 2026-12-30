"""Generate 45 modular 24-bone skinned PBR 3D armor GLB models (Plan A + B full system)
and pack them incrementally into assets/wce_hd_art.wmap.

All models share the exact canonical 24-bone biped skeleton (`create_biped_rig` with
RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.145, arm_x=0.36), cape=True) so SceneRenderer
can retarget any hero class's live animated pose onto any armor piece via:
    skinMat[j] = heroNodeWorld[matchedBone] * armor.inverseBindMatrices[j]

Generated catalog (`models/armor/*.glb`):
  - 1 base humanoid body: base_humanoid
  - 12 Head helms/hats/hoods/crowns
  - 10 Shoulder pauldron pairs
  - 8 Chest cuirasses/robes (with matching multi-bone capes)
  - 6 Legs greaves/kilts/trousers/robe skirts
  - 4 Hands gauntlets/bracers/gloves/cuffs
  - 4 Feet sabatons/boots/slippers
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(HERE))

from gltf_kit import (  # noqa: E402
    RiggedModel,
    mat_rot_x,
    mat_rot_y,
    mat_rot_z,
    mat_translate,
    smoothstep,
)
from hd_common import (  # noqa: E402
    WHITE as W,
    RigSpec,
    add_cape,
    add_hand,
    add_muscle_limb,
    add_tabard,
    add_torso,
    blend2,
    create_biped_rig,
    trs_scale,
)
from class_models import (  # noqa: E402
    add_hood_shell,
    add_robe_skirt,
    add_simple_face_head,
    add_wizard_hat,
)
from materials import (  # noqa: E402
    Atlas,
    make_bone,
    make_cape,
    make_chainmail,
    make_cloth,
    make_fur,
    make_gold,
    make_leather,
    make_skin,
    make_steel,
    make_wood,
)
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402


REF_SPEC = RigSpec(hip_y=0.98, shoulder_y=1.56, leg_x=0.145, arm_x=0.36)


def make_armor_atlas(seed: int, palette: dict):
    """Build a compact 512x512 (4x4 grid of 128px cells) PBR material atlas for a modular armor piece."""
    cs = 128
    atlas = Atlas(size=512, rows=4, seed=seed)
    p = palette
    atlas.add("plate", make_steel(cs, tint=p.get("plate", (162, 170, 184)), grime=0.08, rivets=True),
              metallic=0.90, roughness=0.28)
    atlas.add("plate_bright", make_steel(cs, tint=p.get("plate_bright", (218, 224, 236)), grime=0.04, rivets=False),
              metallic=0.94, roughness=0.22)
    atlas.add("dark_metal", make_steel(cs, tint=p.get("dark_metal", (68, 72, 84)), grime=0.14, rivets=True),
              metallic=0.86, roughness=0.36)
    atlas.add("gold", make_gold(cs, tint=p.get("gold", (236, 192, 84)), pattern=True),
              metallic=0.94, roughness=0.22)
    atlas.add("cloth", make_cloth(cs, base=p.get("cloth", (48, 72, 148)),
                                  border_gold=p.get("gold", (236, 192, 84)),
                                  emblem=p.get("emblem", None)),
              metallic=0.02, roughness=0.78)
    atlas.add("plain_cloth", make_cloth(cs, base=p.get("plain_cloth", p.get("cloth", (48, 72, 148))),
                                        border_gold=p.get("gold", (236, 192, 84)), emblem=None),
              metallic=0.02, roughness=0.80)
    atlas.add("cape", make_cape(cs, base=p.get("cape", p.get("cloth", (130, 32, 32))),
                                border=p.get("cape_border", p.get("gold", (236, 192, 84)))),
              metallic=0.03, roughness=0.76)
    atlas.add("leather", make_leather(cs, base=p.get("leather", (96, 60, 34))),
              metallic=0.04, roughness=0.72)
    atlas.add("dark_leather", make_leather(cs, base=p.get("dark_leather", (46, 30, 22))),
              metallic=0.05, roughness=0.76)
    atlas.add("chainmail", make_chainmail(cs, base_col=p.get("mail", (118, 128, 140))),
              metallic=0.76, roughness=0.44)
    atlas.add("fur", make_fur(cs, base=p.get("fur", (112, 92, 72))),
              metallic=0.0, roughness=0.88)
    atlas.add("bone", make_bone(cs, base=p.get("bone", (228, 218, 194))),
              metallic=0.02, roughness=0.58)
    atlas.add("wood", make_wood(cs, base=p.get("wood", (104, 68, 36)), planks=2),
              metallic=0.0, roughness=0.74)
    atlas.add("gem", make_gold(cs, tint=p.get("gem", (92, 218, 255)), pattern=False),
              metallic=0.22, roughness=0.14)
    atlas.add("skin", make_skin(cs, base=p.get("skin", (226, 180, 144)), with_face=False),
              metallic=0.0, roughness=0.62)
    atlas.add("face", make_skin(cs, base=p.get("skin", (226, 180, 144)), with_face=True,
                                eye_col=p.get("eye", (76, 146, 232))),
              metallic=0.0, roughness=0.56)
    alb, mr = atlas.build_images()
    return atlas, alb, mr


def new_armor_model(key: str, seed: int, palette: dict):
    rm = RiggedModel(key)
    atlas, alb, mr = make_armor_atlas(seed, palette)
    rm.albedo_pil, rm.mr_pil = alb, mr
    rm._reg = atlas.regions
    create_biped_rig(rm, REF_SPEC, cape=True)
    return rm, rm.geo, atlas.regions


# ===========================================================================
# 0. BASE HUMANOID BODY (underclothes, bare arms/hands, compact head/face, simple feet)
# ===========================================================================

def build_base_humanoid():
    rm, g, R = new_armor_model("base_humanoid", 7001, {
        "cloth": (52, 56, 68), "plain_cloth": (44, 48, 58), "leather": (66, 46, 34),
        "dark_leather": (42, 32, 26), "gold": (132, 114, 74), "skin": (226, 180, 144),
        "bone": (76, 52, 34),  # hair color stored in bone slot
    })
    spec = REF_SPEC

    # Slim inner torso tunic (stays cleanly inside every chest armor shell)
    add_torso(g, rm, spec, R["plain_cloth"], R["plain_cloth"], R["leather"], R["plain_cloth"],
              R["plain_cloth"], R["dark_leather"], waist_r=(0.174, 0.122), chest_r=(0.222, 0.146), pecs=0.01, collar_style="none")

    # Slim inner arms + bare hands
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_arm, b_fore, b_hand, b_chest = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}"), rm.j("Chest")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.01])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * spec.arm_x, spec.wrist_y, 0.01])
        up_pts = [sh + (el - sh) * (i / 10) for i in range(11)]
        lo_pts = [el + (wr - el) * (i / 10) for i in range(11)]
        up_w = lambda t, p, bc=b_chest, ba=b_arm, bf=b_fore: (
            blend2(bc, ba, t / 0.2, 0.45) if t < 0.2 else blend2(ba, bf, smoothstep(0.75, 1.0, t) * 0.85, 0.35))
        lo_w = lambda t, p, ba=b_arm, bf=b_fore, bh=b_hand: (
            blend2(ba, bf, 0.65 + t / 0.22 * 0.35, 0.3) if t < 0.22 else blend2(bf, bh, smoothstep(0.8, 1.0, t) * 0.75, 0.25))
        rx_up = [0.062 - 0.013 * (i / 10) for i in range(11)]
        rx_lo = [0.050 - 0.012 * (i / 10) for i in range(11)]
        add_muscle_limb(g, up_pts, rx_up, rx_up, 14, W, up_w, R["plain_cloth"])
        add_muscle_limb(g, lo_pts, rx_lo, rx_lo, 14, W, lo_w, R["skin"])
        # Smooth shoulder cap
        g.add_sphere((sh[0], sh[1], sh[2]), 0.072, W, [(b_arm, 0.8), (b_chest, 0.2)], rings=8, segs=12, region=R["plain_cloth"])
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["skin"], b_hand, side=sx, glove=False, gauntlet=False, s=0.94)

    # Slim inner legs & simple boots/wraps
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        lx = sx * spec.leg_x
        b_hips, b_th, b_sh, b_ft, b_to = rm.j("Hips"), rm.j(f"Thigh_{st}"), rm.j(f"Shin_{st}"), rm.j(f"Foot_{st}"), rm.j(f"Toe_{st}")
        hp = np.array([lx, spec.thigh_top_y, 0.0])
        kp = np.array([lx, spec.knee_y, 0.0])
        ap = np.array([lx, spec.ankle_y, 0.0])
        th_pts = [hp + (kp - hp) * (i / 10) for i in range(11)]
        sh_pts = [kp + (ap - kp) * (i / 10) for i in range(11)]
        th_w = lambda t, p, bh=b_hips, bt=b_th, bs=b_sh: (
            blend2(bh, bt, t / 0.18, 0.5) if t < 0.18 else blend2(bt, bs, smoothstep(0.74, 1.0, t) * 0.8, 0.35))
        sh_w = lambda t, p, bt=b_th, bs=b_sh, bf=b_ft: (
            blend2(bt, bs, 0.78 + 0.22 * min(1, t / 0.2), 0.3) if t < 0.2 else blend2(bs, bf, smoothstep(0.82, 1.0, t) * 0.6, 0.25))
        add_muscle_limb(g, th_pts, [0.104 - 0.030 * (i / 10) for i in range(11)],
                        [0.108 - 0.030 * (i / 10) for i in range(11)], 14, W, th_w, R["dark_leather"])
        add_muscle_limb(g, sh_pts, [0.074 - 0.020 * (i / 10) for i in range(11)],
                        [0.076 - 0.020 * (i / 10) for i in range(11)], 14, W, sh_w, R["dark_leather"])
        with g.push(mat_translate(lx, spec.foot_y, 0.02)):
            g.add_sphere((0, 0.01, 0.04), 0.068, W, [(b_ft, 0.85), (b_to, 0.15)], rings=8, segs=12,
                         scale=(0.86, 0.56, 1.65), region=R["leather"])

    # Compact realistic head with face + short hair cap (fits cleanly inside all helms, looks great bare!)
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=0.92, hair_reg=R["bone"], beard=False)
    return rm


# ===========================================================================
# 1. HEAD MODELS (12 distinct 3D silhouettes on Head joint)
# ===========================================================================

def build_head_plate_horned():
    rm, g, R = new_armor_model("armor_head_plate_horned", 7101, {
        "plate": (136, 142, 156), "gold": (236, 182, 66), "cloth": (176, 34, 34),
        "plain_cloth": (176, 34, 34), "dark_leather": (36, 26, 22), "bone": (232, 220, 194),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    g.add_sphere((0, hy + 0.04, -0.008), 0.142, W, b, rings=14, segs=24, scale=(0.98, 1.08, 1.08), region=R["plate"])
    g.add_rounded_box((0, hy + 0.04, 0.142), (0.19, 0.032, 0.04), 0.006, W, b, region=R["dark_leather"])
    g.add_rounded_box((0, hy - 0.02, 0.146), (0.032, 0.15, 0.04), 0.006, W, b, region=R["dark_leather"])
    g.add_rounded_box((0, hy + 0.068, 0.15), (0.21, 0.014, 0.02), 0.004, W, b, region=R["gold"])
    g.add_rounded_box((0, hy - 0.01, 0.152), (0.014, 0.15, 0.02), 0.004, W, b, region=R["gold"])
    for sx in (-1, 1):
        pts = [(sx * 0.13, hy + 0.04, 0.0), (sx * 0.27, hy + 0.08, -0.01),
               (sx * 0.35, hy + 0.22, 0.02), (sx * 0.31, hy + 0.37, 0.07)]
        g.add_tube(pts, [0.052, 0.042, 0.026, 0.005], 12, W, b, region=R["bone"])
        g.add_torus((sx * 0.14, hy + 0.04, 0.0), 0.055, 0.012, (1, 0.2, 0), W, b, region=R["gold"])
    g.add_tube([(0, hy + 0.15, 0.10), (0, hy + 0.26, 0.04), (0, hy + 0.27, -0.10), (0, hy + 0.16, -0.16)],
               [0.02, 0.032, 0.032, 0.02], 10, W, b, region=R["plain_cloth"], oval=(0.3, 1.6))
    return rm


def build_head_plate_crusader():
    rm, g, R = new_armor_model("armor_head_plate_crusader", 7102, {
        "plate": (214, 222, 236), "plate_bright": (236, 240, 248), "gold": (246, 204, 88),
        "cloth": (188, 38, 38), "plain_cloth": (188, 38, 38), "dark_leather": (34, 28, 32), "gem": (255, 232, 130),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    g.add_sphere((0, hy + 0.035, -0.006), 0.142, W, b, rings=14, segs=24, scale=(0.98, 1.08, 1.10), region=R["plate_bright"])
    # Golden crown brow & cross visor
    g.add_torus((0, hy + 0.085, 0.0), 0.140, 0.014, (0, 1, 0), W, b, segs_R=28, region=R["gold"])
    g.add_rounded_box((0, hy + 0.035, 0.144), (0.18, 0.028, 0.035), 0.005, W, b, region=R["dark_leather"])
    g.add_rounded_box((0, hy + 0.035, 0.156), (0.022, 0.16, 0.018), 0.004, W, b, region=R["gold"])
    g.add_rounded_box((0, hy + 0.068, 0.156), (0.12, 0.020, 0.018), 0.004, W, b, region=R["gold"])
    # Sweeping angelic golden side wings
    for sx in (-1, 1):
        for k in range(3):
            pts = [(sx * 0.135, hy + 0.06 + k * 0.025, 0.02 - k * 0.02),
                   (sx * (0.24 + k * 0.03), hy + 0.14 + k * 0.04, -0.05 - k * 0.03),
                   (sx * (0.31 + k * 0.03), hy + 0.25 + k * 0.04, -0.14 - k * 0.03)]
            g.add_tube(pts, [0.024, 0.018, 0.005], 8, W, b, region=R["gold"])
    # Flowing crimson knight plume
    pl = [(0, hy + 0.16, 0.04), (0, hy + 0.28, -0.05), (0, hy + 0.25, -0.20), (0, hy + 0.10, -0.28)]
    g.add_tube(pl, [0.024, 0.042, 0.038, 0.014], 10, W, b, region=R["plain_cloth"], oval=(0.45, 1.4))
    return rm


def build_head_plate_crown():
    rm, g, R = new_armor_model("armor_head_plate_crown", 7103, {
        "plate": (74, 86, 108), "dark_metal": (46, 54, 70), "gold": (162, 188, 224),
        "dark_leather": (22, 24, 34), "gem": (82, 224, 255),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    g.add_sphere((0, hy + 0.03, -0.006), 0.142, W, b, rings=14, segs=24, scale=(0.98, 1.07, 1.08), region=R["dark_metal"])
    g.add_rounded_box((0, hy + 0.035, 0.140), (0.17, 0.036, 0.03), 0.005, W, b, region=R["dark_leather"])
    # Glowing runic eyes
    for sx in (-1, 1):
        g.add_sphere((sx * 0.045, hy + 0.035, 0.152), 0.016, W, b, rings=6, segs=10, region=R["gem"])
    # Jagged Lich/Dreadnaught crown spires rising around rim
    for k in range(7):
        a = -math.pi * 0.65 + k * (math.pi * 1.30 / 6.0)
        h_sp = 0.24 if k == 3 else (0.19 if k in (2, 4) else 0.15)
        x0, z0 = math.sin(a) * 0.135, math.cos(a) * 0.135
        g.add_cyl_rel((x0, hy + 0.09, z0), (x0 * 1.28, hy + 0.09 + h_sp, z0 * 1.18), 0.026, 0.004, 6, W, b, R["gold"])
    g.add_sphere((0, hy + 0.12, 0.148), 0.026, W, b, rings=8, segs=10, region=R["gem"])
    return rm


def build_head_mail_wolf():
    rm, g, R = new_armor_model("armor_head_mail_wolf", 7104, {
        "plate": (94, 108, 124), "fur": (118, 104, 88), "gold": (214, 168, 72),
        "bone": (236, 226, 198), "gem": (88, 206, 255), "leather": (86, 56, 36),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    # Wolf pelt cowl & sculpted wolf muzzle crest above brow
    g.add_sphere((0, hy + 0.06, -0.02), 0.148, W, b, rings=12, segs=20, scale=(1.04, 1.0, 1.12), region=R["fur"])
    g.add_sphere((0, hy + 0.13, 0.09), 0.088, W, b, rings=10, segs=16, scale=(1.05, 0.72, 1.55), region=R["fur"])
    for sx in (-1, 1):
        # Wolf ears + glowing eyes on wolf head
        g.add_cyl_rel((sx * 0.08, hy + 0.17, 0.0), (sx * 0.12, hy + 0.30, -0.04), 0.036, 0.006, 8, W, b, R["fur"])
        g.add_sphere((sx * 0.048, hy + 0.15, 0.16), 0.016, W, b, rings=6, segs=8, region=R["gem"])
        # Twin ivory shaman tusks curving forward-up from cheeks
        t_pts = [(sx * 0.12, hy - 0.03, 0.06), (sx * 0.18, hy - 0.01, 0.16), (sx * 0.15, hy + 0.09, 0.21)]
        g.add_tube(t_pts, [0.026, 0.018, 0.004], 10, W, b, region=R["bone"])
    return rm


def build_head_mail_dragon():
    rm, g, R = new_armor_model("armor_head_mail_dragon", 7105, {
        "plate": (48, 128, 82), "gold": (232, 184, 72), "dark_metal": (34, 72, 52),
        "bone": (232, 224, 198), "gem": (82, 245, 138), "dark_leather": (30, 36, 32),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    g.add_sphere((0, hy + 0.04, -0.008), 0.142, W, b, rings=14, segs=22, scale=(1.0, 1.05, 1.12), region=R["plate"])
    # Dragon snout brow visor + swept-back twin dragon horns
    g.add_rounded_box((0, hy + 0.08, 0.12), (0.16, 0.055, 0.11), 0.016, W, b, region=R["gold"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.048, hy + 0.055, 0.155), 0.015, W, b, rings=6, segs=8, region=R["gem"])
        h_pts = [(sx * 0.10, hy + 0.11, 0.02), (sx * 0.18, hy + 0.21, -0.08), (sx * 0.22, hy + 0.30, -0.20)]
        g.add_tube(h_pts, [0.036, 0.024, 0.005], 10, W, b, region=R["bone"])
    # Dorsal scale fin ridge
    for i in range(4):
        z = 0.06 - i * 0.075
        g.add_cyl_rel((0, hy + 0.15, z), (0, hy + 0.24 - i * 0.01, z - 0.04), 0.022, 0.004, 6, W, b, R["gold"])
    return rm


def build_head_mail_viking():
    rm, g, R = new_armor_model("armor_head_mail_viking", 7106, {
        "plate": (146, 154, 166), "dark_metal": (76, 82, 92), "gold": (208, 166, 74),
        "bone": (228, 218, 194), "leather": (88, 56, 34),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    # Open-face iron spectacle helm dome + nasal bar + stout side horns
    g.add_sphere((0, hy + 0.075, -0.005), 0.140, W, b, rings=12, segs=22, scale=(1.02, 0.85, 1.06), region=R["plate"])
    g.add_torus((0, hy + 0.055, 0.0), 0.140, 0.016, (0, 1, 0), W, b, segs_R=28, region=R["gold"])
    g.add_rounded_box((0, hy + 0.005, 0.138), (0.026, 0.10, 0.018), 0.004, W, b, region=R["gold"])
    for sx in (-1, 1):
        pts = [(sx * 0.13, hy + 0.08, 0.0), (sx * 0.24, hy + 0.12, 0.02), (sx * 0.27, hy + 0.22, 0.05)]
        g.add_tube(pts, [0.032, 0.022, 0.004], 10, W, b, region=R["bone"])
    return rm


def build_head_leather_hood():
    rm, g, R = new_armor_model("armor_head_leather_hood", 7107, {
        "leather": (124, 28, 34), "dark_leather": (46, 20, 24), "cloth": (182, 36, 44),
        "gold": (212, 168, 72), "gem": (255, 68, 68),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    add_hood_shell(g, rm, REF_SPEC, R["leather"], R["cloth"], hood_h=0.22, open_half_angle=0.82, point_back=0.20)
    # Assassin lower face mask across nose/mouth
    g.add_sphere((0, hy - 0.035, 0.082), 0.088, W, b, rings=10, segs=16, scale=(1.12, 0.72, 0.75), region=R["dark_leather"])
    g.add_torus((0, hy - 0.02, 0.068), 0.082, 0.007, (0, 1, 0), W, b, segs_R=22, region=R["gold"])
    return rm


def build_head_leather_antler():
    rm, g, R = new_armor_model("armor_head_leather_antler", 7108, {
        "wood": (96, 66, 36), "leather": (64, 96, 52), "gold": (228, 192, 82),
        "gem": (78, 246, 132), "cloth": (44, 132, 68),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    # Carved wooden/emerald circlet + tall branching stag antlers
    g.add_torus((0, hy + 0.08, 0.0), 0.136, 0.018, (0, 1, 0), W, b, segs_R=28, region=R["wood"])
    g.add_sphere((0, hy + 0.085, 0.142), 0.026, W, b, rings=8, segs=10, region=R["gem"])
    for sx in (-1, 1):
        main_a = [(sx * 0.11, hy + 0.09, 0.0), (sx * 0.22, hy + 0.22, -0.02),
                  (sx * 0.30, hy + 0.38, -0.04), (sx * 0.26, hy + 0.54, 0.02)]
        g.add_tube(main_a, [0.026, 0.022, 0.015, 0.004], 10, W, b, region=R["wood"])
        tine1 = [(sx * 0.21, hy + 0.22, -0.02), (sx * 0.16, hy + 0.34, 0.10)]
        tine2 = [(sx * 0.29, hy + 0.35, -0.03), (sx * 0.39, hy + 0.45, 0.05)]
        g.add_tube(tine1, [0.016, 0.004], 8, W, b, region=R["gold"])
        g.add_tube(tine2, [0.014, 0.004], 8, W, b, region=R["gold"])
        g.add_sphere((sx * 0.26, hy + 0.46, 0.0), 0.022, W, b, rings=6, segs=8, region=R["gem"])
    return rm


def build_head_leather_bandana():
    rm, g, R = new_armor_model("armor_head_leather_bandana", 7109, {
        "leather": (106, 68, 38), "dark_leather": (58, 36, 22), "cloth": (152, 54, 38),
        "gold": (222, 178, 76),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    # Ranger studded leather cap + crimson headband + trailing scarf tails
    g.add_sphere((0, hy + 0.075, -0.008), 0.136, W, b, rings=10, segs=20, scale=(1.02, 0.72, 1.06), region=R["leather"])
    g.add_torus((0, hy + 0.06, 0.0), 0.136, 0.020, (0, 1, 0), W, b, segs_R=28, region=R["cloth"])
    g.add_rounded_box((0, hy + 0.062, 0.142), (0.052, 0.036, 0.014), 0.004, W, b, region=R["gold"])
    for sx in (-1, 1):
        tail = [(sx * 0.03, hy + 0.05, -0.14), (sx * 0.09, hy - 0.04, -0.22), (sx * 0.13, hy - 0.16, -0.25)]
        g.add_tube(tail, [0.018, 0.020, 0.008], 8, W, b, region=R["cloth"], oval=(0.4, 1.4))
    return rm


def build_head_cloth_wizard():
    rm, g, R = new_armor_model("armor_head_cloth_wizard", 7110, {
        "cloth": (38, 76, 192), "plain_cloth": (34, 68, 178), "gold": (244, 198, 78),
        "gem": (168, 118, 255),
    })
    add_wizard_hat(rm, REF_SPEC, R, R["plain_cloth"], R["gold"], R["gem"])
    return rm


def build_head_cloth_halo():
    rm, g, R = new_armor_model("armor_head_cloth_halo", 7111, {
        "cloth": (236, 230, 212), "gold": (248, 208, 86), "gem": (255, 244, 168),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    # Gilded tiara circlet + radiant twin angel halos behind head
    g.add_torus((0, hy + 0.08, 0.0), 0.134, 0.014, (0, 1, 0), W, b, segs_R=28, region=R["gold"])
    g.add_sphere((0, hy + 0.105, 0.138), 0.024, W, b, rings=8, segs=10, region=R["gem"])
    with g.push(mat_translate(0, hy + 0.16, -0.09) @ mat_rot_x(0.28)):
        g.add_torus((0, 0, 0), 0.23, 0.014, (0, 0, 1), W, b, segs_R=36, region=R["gold"])
        g.add_torus((0, 0, 0), 0.30, 0.009, (0, 0, 1), W, b, segs_R=36, region=R["gem"])
        for k in range(8):
            a = k * math.pi / 4
            g.add_cyl_rel((math.cos(a) * 0.23, math.sin(a) * 0.23, 0),
                          (math.cos(a) * 0.35, math.sin(a) * 0.35, 0), 0.012, 0.003, 6, W, b, R["gold"])
    return rm


def build_head_cloth_demon():
    rm, g, R = new_armor_model("armor_head_cloth_demon", 7112, {
        "cloth": (72, 34, 112), "plain_cloth": (52, 24, 82), "gold": (182, 146, 224),
        "bone": (46, 34, 58), "gem": (92, 255, 118),
    })
    hy, b = REF_SPEC.head_y, rm.j("Head")
    add_hood_shell(g, rm, REF_SPEC, R["cloth"], R["gold"], hood_h=0.22, open_half_angle=0.88, point_back=0.14)
    # Huge curved demon horns + floating fel orb between horns
    for sx in (-1, 1):
        h_pts = [(sx * 0.10, hy + 0.12, 0.02), (sx * 0.24, hy + 0.22, 0.05),
                 (sx * 0.30, hy + 0.38, 0.02), (sx * 0.20, hy + 0.50, 0.08)]
        g.add_tube(h_pts, [0.044, 0.034, 0.022, 0.004], 12, W, b, region=R["bone"])
        g.add_torus((sx * 0.17, hy + 0.18, 0.04), 0.038, 0.008, (1, 0.6, 0), W, b, region=R["gold"])
    g.add_sphere((0, hy + 0.34, 0.06), 0.044, W, b, rings=10, segs=12, region=R["gem"])
    return rm


# ===========================================================================
# 2. SHOULDER MODELS (10 distinct 3D pauldron pairs on Arm_L / Arm_R)
# ===========================================================================

def _add_pauldron_base(g, rm, side_tag, reg_main, reg_trim, scale_xyz=(1.05, 0.78, 1.15), n_lames=3):
    sx = -1.0 if side_tag == "L" else 1.0
    b_arm, b_chest = rm.j(f"Arm_{side_tag}"), rm.j("Chest")
    p_c = np.array([sx * (REF_SPEC.arm_x - 0.01), REF_SPEC.shoulder_y + 0.065, 0.01])
    w_top = [(b_arm, 0.88), (b_chest, 0.12)]
    for li in range(n_lames):
        y_drop = li * 0.064
        rad = 0.148 + li * 0.022
        ang_top = 0.06 + li * 0.42
        ang_bot = 0.96 + li * 0.36
        wt = w_top if li == 0 else b_arm
        with g.push(mat_translate(p_c[0], p_c[1] - y_drop, p_c[2])):
            def sp(u, v, at=ang_top, ab=ang_bot, r=rad, sc=scale_xyz):
                th = at + (ab - at) * v
                ph = u * math.pi * 2
                return (math.sin(th) * math.cos(ph) * r * sc[0],
                        math.cos(th) * r * sc[1],
                        math.sin(th) * math.sin(ph) * r * sc[2])
            g.add_surface(sp, None, 22, 6, W, wt, region=reg_main)
            r_rim = math.sin(ang_bot) * rad
            y_rim = math.cos(ang_bot) * rad * scale_xyz[1]
            with g.push(mat_translate(0, y_rim, 0) @ trs_scale(scale_xyz[0], 1.0, scale_xyz[2])):
                g.add_torus((0, 0, 0), r_rim, 0.008, (0, 1, 0), W, wt, segs_R=24, segs_r=6, region=reg_trim)
    return sx, b_arm, p_c


def build_shoulder_plate_spiked():
    rm, g, R = new_armor_model("armor_shoulder_plate_spiked", 7201, {
        "plate": (146, 152, 166), "dark_metal": (64, 68, 80), "gold": (236, 182, 66), "cloth": (176, 34, 34),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["plate"], R["gold"], (1.12, 0.84, 1.22), 3)
        with g.push(mat_translate(pc[0] + sx * 0.04, pc[1] + 0.05, pc[2]) @ mat_rot_z(sx * -0.28)):
            g.add_sphere((0, 0, 0), 0.17, W, b_a, rings=10, segs=16, scale=(1.06, 0.72, 1.15), region=R["cloth"])
            for sp_i in range(3):
                a = (sp_i - 1) * 0.72
                g.add_cyl_rel((sx * 0.10, 0.06, math.sin(a) * 0.13),
                              (sx * 0.34, 0.22, math.sin(a) * 0.21), 0.042, 0.004, 8, W, b_a, R["dark_metal"])
    return rm


def build_shoulder_plate_winged():
    rm, g, R = new_armor_model("armor_shoulder_plate_winged", 7202, {
        "plate": (220, 228, 240), "gold": (248, 206, 86), "gem": (255, 236, 140),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["plate"], R["gold"], (1.14, 0.86, 1.22), 3)
        for fi in range(4):
            pts = [(pc[0] + sx * 0.08, pc[1] + 0.08 + fi * 0.02, pc[2] + 0.04 - fi * 0.05),
                   (pc[0] + sx * (0.26 + fi * 0.025), pc[1] + 0.20 + fi * 0.03, pc[2] - 0.05 - fi * 0.05),
                   (pc[0] + sx * (0.34 + fi * 0.03), pc[1] + 0.33 + fi * 0.02, pc[2] - 0.16 - fi * 0.04)]
            g.add_tube(pts, [0.028, 0.022, 0.005], 8, W, b_a, region=R["gold"])
        g.add_sphere((pc[0] + sx * 0.14, pc[1] + 0.04, pc[2] + 0.11), 0.032, W, b_a, rings=8, segs=10, region=R["gem"])
    return rm


def build_shoulder_plate_skull():
    rm, g, R = new_armor_model("armor_shoulder_plate_skull", 7203, {
        "plate": (76, 82, 96), "dark_metal": (46, 50, 62), "gold": (218, 142, 54),
        "bone": (228, 218, 194), "gem": (255, 118, 36),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["dark_metal"], R["gold"], (1.18, 0.90, 1.26), 3)
        # Massive fortress brow + skull medallion + fiery core
        g.add_rounded_box((pc[0] + sx * 0.06, pc[1] + 0.10, pc[2]), (0.28, 0.14, 0.30), 0.03, W, b_a, region=R["plate"])
        g.add_sphere((pc[0] + sx * 0.20, pc[1] + 0.06, pc[2]), 0.082, W, b_a, rings=10, segs=14, region=R["bone"])
        g.add_sphere((pc[0] + sx * 0.18, pc[1] + 0.18, pc[2]), 0.042, W, b_a, rings=8, segs=10, region=R["gem"])
    return rm


def build_shoulder_mail_totem():
    rm, g, R = new_armor_model("armor_shoulder_mail_totem", 7204, {
        "plate": (96, 114, 132), "fur": (128, 112, 92), "wood": (118, 76, 40),
        "gold": (224, 178, 74), "gem": (92, 214, 255),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["plate"], R["gold"], (1.06, 0.80, 1.16), 2)
        # Thick wolf-fur mantle + carved vertical storm totem crest
        g.add_sphere((pc[0] + sx * 0.02, pc[1] + 0.06, pc[2]), 0.165, W, b_a, rings=10, segs=16,
                     scale=(1.12, 0.65, 1.22), region=R["fur"])
        g.add_rounded_box((pc[0] + sx * 0.11, pc[1] + 0.16, pc[2]), (0.09, 0.24, 0.12), 0.02, W, b_a, region=R["wood"])
        g.add_sphere((pc[0] + sx * 0.15, pc[1] + 0.22, pc[2]), 0.032, W, b_a, rings=8, segs=10, region=R["gem"])
    return rm


def build_shoulder_mail_dragon():
    rm, g, R = new_armor_model("armor_shoulder_mail_dragon", 7205, {
        "plate": (46, 126, 78), "gold": (232, 184, 72), "bone": (232, 222, 198), "gem": (82, 242, 138),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["plate"], R["gold"], (1.10, 0.82, 1.20), 3)
        for k in range(3):
            pts = [(pc[0] + sx * 0.08, pc[1] + 0.06, pc[2] + 0.08 - k * 0.08),
                   (pc[0] + sx * 0.28, pc[1] + 0.18 + k * 0.02, pc[2] + 0.02 - k * 0.09)]
            g.add_tube(pts, [0.036, 0.005], 8, W, b_a, region=R["bone"])
        g.add_sphere((pc[0] + sx * 0.14, pc[1] + 0.07, pc[2] + 0.06), 0.028, W, b_a, rings=6, segs=8, region=R["gem"])
    return rm


def build_shoulder_leather_blades():
    rm, g, R = new_armor_model("armor_shoulder_leather_blades", 7206, {
        "leather": (66, 30, 36), "dark_leather": (38, 22, 26), "cloth": (184, 38, 44),
        "plate": (162, 170, 182), "gold": (218, 174, 76),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["dark_leather"], R["cloth"], (0.98, 0.72, 1.12), 2)
        # Twin razor-curved assassin fin blades sweeping up-outward
        for k in range(2):
            pts = [(pc[0] + sx * 0.06, pc[1] + 0.06, pc[2] + 0.05 - k * 0.10),
                   (pc[0] + sx * 0.24, pc[1] + 0.18, pc[2] - 0.02 - k * 0.09),
                   (pc[0] + sx * 0.30, pc[1] + 0.30, pc[2] - 0.10 - k * 0.08)]
            g.add_tube(pts, [0.030, 0.022, 0.004], 8, W, b_a, region=R["plate"], oval=(0.35, 1.5))
    return rm


def build_shoulder_leather_nature():
    rm, g, R = new_armor_model("armor_shoulder_leather_nature", 7207, {
        "wood": (96, 68, 38), "leather": (54, 118, 62), "gold": (228, 192, 82), "gem": (84, 246, 134),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["leather"], R["gold"], (1.02, 0.76, 1.14), 2)
        # Living twisted branch + glowing emerald bloom
        br = [(pc[0] + sx * 0.05, pc[1] + 0.04, pc[2]),
              (pc[0] + sx * 0.22, pc[1] + 0.16, pc[2] - 0.02),
              (pc[0] + sx * 0.18, pc[1] + 0.30, pc[2] + 0.04)]
        g.add_tube(br, [0.032, 0.022, 0.006], 10, W, b_a, region=R["wood"])
        g.add_sphere((pc[0] + sx * 0.18, pc[1] + 0.24, pc[2] + 0.02), 0.042, W, b_a, rings=8, segs=10, region=R["gem"])
    return rm


def build_shoulder_cloth_arcane():
    rm, g, R = new_armor_model("armor_shoulder_cloth_arcane", 7208, {
        "cloth": (40, 82, 198), "gold": (244, 198, 78), "gem": (166, 118, 255),
    })
    b_ch = rm.j("Chest")
    # High arcane golden-filigree collar behind neck
    with g.push(mat_translate(0, REF_SPEC.shoulder_y + 0.08, -0.10) @ mat_rot_x(-0.22)):
        g.add_rounded_box((0, 0.06, 0), (0.36, 0.22, 0.032), 0.012, W, b_ch, region=R["cloth"])
        g.add_rounded_box((0, 0.16, 0), (0.38, 0.026, 0.038), 0.008, W, b_ch, region=R["gold"])
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["cloth"], R["gold"], (1.00, 0.72, 1.10), 2)
        # Floating faceted arcane crystal + orbit ring above each shoulder
        g.add_sphere((pc[0] + sx * 0.08, pc[1] + 0.18, pc[2]), 0.056, W, b_a,
                     rings=8, segs=10, scale=(0.85, 1.45, 0.85), region=R["gem"])
        g.add_torus((pc[0] + sx * 0.08, pc[1] + 0.18, pc[2]), 0.095, 0.008, (0.3, 1, 0), W, b_a, segs_R=24, region=R["gold"])
    return rm


def build_shoulder_cloth_angel():
    rm, g, R = new_armor_model("armor_shoulder_cloth_angel", 7209, {
        "cloth": (236, 230, 212), "gold": (248, 206, 84), "gem": (255, 244, 172),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["cloth"], R["gold"], (0.98, 0.72, 1.12), 2)
        for fi in range(5):
            pts = [(pc[0] + sx * 0.04, pc[1] + 0.10 - fi * 0.025, pc[2] + 0.04 - fi * 0.04),
                   (pc[0] + sx * (0.24 + fi * 0.02), pc[1] + 0.22 - fi * 0.02, pc[2] - 0.06 - fi * 0.04),
                   (pc[0] + sx * (0.30 + fi * 0.02), pc[1] + 0.04 - fi * 0.04, pc[2] - 0.14 - fi * 0.03)]
            g.add_tube(pts, [0.026, 0.022, 0.006], 8, W, b_a, region=R["cloth"])
    return rm


def build_shoulder_cloth_demon():
    rm, g, R = new_armor_model("armor_shoulder_cloth_demon", 7210, {
        "cloth": (72, 32, 114), "dark_metal": (46, 34, 62), "gold": (184, 142, 224), "gem": (92, 255, 118),
    })
    for st in ("L", "R"):
        sx, b_a, pc = _add_pauldron_base(g, rm, st, R["cloth"], R["gold"], (1.04, 0.76, 1.14), 2)
        # Jagged bat-wing horn crests + hovering fel fire gem
        for k in range(2):
            pts = [(pc[0] + sx * 0.06, pc[1] + 0.06, pc[2] + 0.04 - k * 0.08),
                   (pc[0] + sx * 0.26, pc[1] + 0.22, pc[2] - 0.04 - k * 0.06),
                   (pc[0] + sx * 0.34, pc[1] + 0.36 - k * 0.06, pc[2] - 0.14 - k * 0.04)]
            g.add_tube(pts, [0.036, 0.024, 0.004], 8, W, b_a, region=R["dark_metal"])
        g.add_sphere((pc[0] + sx * 0.14, pc[1] + 0.16, pc[2] + 0.02), 0.048, W, b_a, rings=8, segs=10, region=R["gem"])
    return rm


# ===========================================================================
# 3. CHEST MODELS (8 distinct 3D cuirasses/robes + matching multi-bone capes!)
# ===========================================================================

def build_chest_plate_might():
    rm, g, R = new_armor_model("armor_chest_plate_might", 7301, {
        "plate": (140, 148, 162), "gold": (236, 182, 66), "cloth": (176, 34, 34),
        "plain_cloth": (176, 34, 34), "cape": (156, 28, 28), "leather": (74, 46, 28),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["plate"], R["gold"], R["gold"], R["plain_cloth"],
              R["chainmail"], R["leather"], waist_r=(0.222, 0.156), chest_r=(0.292, 0.188), pecs=0.026)
    for li in range(3):
        yb = spec.hip_y - 0.075 - li * 0.062
        rb = 0.232 + li * 0.014
        g.add_revolve([(rb, -0.030), (rb * 1.02, 0), (rb * 0.98, 0.030)], 22, W, rm.j("Hips"),
                      region=R["plate"], center=(0, yb, 0), scale_xz=(1.0, 0.74))
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.46, bot_w=0.92)
    return rm


def build_chest_plate_crusader():
    rm, g, R = new_armor_model("armor_chest_plate_crusader", 7302, {
        "plate": (218, 226, 240), "gold": (248, 206, 86), "cloth": (44, 108, 214),
        "plain_cloth": (44, 108, 214), "cape": (182, 34, 38), "leather": (86, 56, 34), "emblem": "tabard",
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["plate"], R["plate"], R["gold"], R["cloth"],
              R["chainmail"], R["leather"], waist_r=(0.218, 0.154), chest_r=(0.286, 0.184), pecs=0.022)
    # Raised golden cross emblem on breastplate
    b_ch = rm.j("Chest")
    g.add_rounded_box((0, spec.shoulder_y - 0.18, 0.194), (0.034, 0.22, 0.020), 0.006, W, b_ch, region=R["gold"])
    g.add_rounded_box((0, spec.shoulder_y - 0.14, 0.194), (0.14, 0.032, 0.020), 0.006, W, b_ch, region=R["gold"])
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.04, length=0.66, width=0.30, back=False)
    add_tabard(g, rm, spec, R["cloth"], top_y=spec.hip_y - 0.04, length=0.62, width=0.28, back=True)
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.45, bot_w=0.90)
    return rm


def build_chest_mail_shaman():
    rm, g, R = new_armor_model("armor_chest_mail_shaman", 7303, {
        "plate": (92, 118, 146), "mail": (106, 128, 152), "fur": (122, 104, 82),
        "gold": (224, 178, 74), "cape": (48, 86, 148), "leather": (88, 56, 34), "gem": (88, 212, 255),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["chainmail"], R["plate"], R["gold"], R["plain_cloth"],
              R["chainmail"], R["leather"], waist_r=(0.216, 0.152), chest_r=(0.280, 0.180), pecs=0.018)
    # Thick wolf-fur collar around neck/shoulders + storm gem medallion
    g.add_torus((0, spec.shoulder_y - 0.02, 0.0), 0.22, 0.052, (0, 1, 0), W, rm.j("Chest"), segs_R=24, segs_r=8, region=R["fur"])
    g.add_sphere((0, spec.shoulder_y - 0.17, 0.186), 0.044, W, rm.j("Chest"), rings=8, segs=10, region=R["gem"])
    add_cape(g, rm, spec, R["cape"], length=1.24, top_w=0.45, bot_w=0.84)
    return rm


def build_chest_mail_hunter():
    rm, g, R = new_armor_model("armor_chest_mail_hunter", 7304, {
        "plate": (46, 124, 78), "mail": (62, 116, 86), "gold": (228, 182, 74),
        "leather": (96, 62, 36), "dark_leather": (52, 34, 24), "cape": (34, 96, 56),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["plate"], R["chainmail"], R["gold"], R["plain_cloth"],
              R["chainmail"], R["leather"], waist_r=(0.212, 0.150), chest_r=(0.274, 0.176), pecs=0.016)
    # Diagonal leather ranger bandolier strap + back quiver cylinder
    b_ch = rm.j("Chest")
    with g.push(mat_translate(0, spec.shoulder_y - 0.24, 0.174) @ mat_rot_z(0.68)):
        g.add_rounded_box((0, 0, 0), (0.48, 0.048, 0.022), 0.008, W, b_ch, region=R["leather"])
    with g.push(mat_translate(-0.12, spec.shoulder_y - 0.16, -0.20) @ mat_rot_z(-0.32)):
        g.add_cyl_rel((0, -0.22, 0), (0, 0.22, 0), 0.052, 0.064, 12, W, b_ch, R["dark_leather"])
    add_cape(g, rm, spec, R["cape"], length=1.18, top_w=0.42, bot_w=0.76)
    return rm


def build_chest_leather_rogue():
    rm, g, R = new_armor_model("armor_chest_leather_rogue", 7305, {
        "leather": (64, 34, 38), "dark_leather": (38, 22, 26), "cloth": (184, 36, 44),
        "gold": (212, 168, 72), "cape": (92, 22, 28),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["dark_leather"], R["leather"], R["cloth"], R["cloth"],
              R["dark_leather"], R["leather"], waist_r=(0.206, 0.146), chest_r=(0.264, 0.170), pecs=0.014)
    # Crossed assassin chest harness straps + crimson scarf collar
    b_ch = rm.j("Chest")
    for sgn in (-1, 1):
        with g.push(mat_translate(0, spec.shoulder_y - 0.22, 0.170) @ mat_rot_z(sgn * 0.62)):
            g.add_rounded_box((0, 0, 0), (0.44, 0.036, 0.018), 0.006, W, b_ch, region=R["cloth"])
    g.add_torus((0, spec.neck_y - 0.02, 0.01), 0.165, 0.032, (0, 1, 0), W, b_ch, segs_R=24, segs_r=8, region=R["cloth"])
    add_cape(g, rm, spec, R["cape"], length=0.92, top_w=0.42, bot_w=0.62)
    return rm


def build_chest_leather_druid():
    rm, g, R = new_armor_model("armor_chest_leather_druid", 7306, {
        "leather": (54, 118, 62), "dark_leather": (48, 72, 42), "wood": (96, 68, 38),
        "gold": (228, 192, 82), "cape": (38, 108, 56), "gem": (84, 246, 134),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["leather"], R["wood"], R["gold"], R["plain_cloth"],
              R["dark_leather"], R["wood"], waist_r=(0.210, 0.148), chest_r=(0.268, 0.174), pecs=0.014)
    g.add_sphere((0, spec.shoulder_y - 0.16, 0.180), 0.042, W, rm.j("Chest"), rings=8, segs=10, region=R["gem"])
    add_cape(g, rm, spec, R["cape"], length=1.24, top_w=0.44, bot_w=0.84)
    return rm


def build_chest_cloth_mage():
    rm, g, R = new_armor_model("armor_chest_cloth_mage", 7307, {
        "cloth": (38, 78, 194), "plain_cloth": (32, 66, 174), "gold": (244, 198, 78),
        "cape": (28, 64, 176), "leather": (64, 46, 92), "gem": (168, 122, 255), "emblem": "tabard",
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["cloth"], R["plain_cloth"], R["gold"], R["cloth"],
              R["plain_cloth"], R["leather"], waist_r=(0.212, 0.150), chest_r=(0.268, 0.174), pecs=0.010)
    g.add_sphere((0, spec.shoulder_y - 0.15, 0.180), 0.038, W, rm.j("Chest"), rings=8, segs=10, region=R["gem"])
    add_cape(g, rm, spec, R["cape"], length=1.36, top_w=0.44, bot_w=0.90)
    return rm


def build_chest_cloth_warlock():
    rm, g, R = new_armor_model("armor_chest_cloth_warlock", 7308, {
        "cloth": (68, 32, 108), "plain_cloth": (48, 22, 78), "gold": (184, 146, 226),
        "cape": (52, 20, 82), "leather": (42, 26, 48), "bone": (222, 212, 188), "gem": (92, 255, 118),
    })
    spec = REF_SPEC
    add_torso(g, rm, spec, R["cloth"], R["plain_cloth"], R["gold"], R["plain_cloth"],
              R["plain_cloth"], R["leather"], waist_r=(0.212, 0.150), chest_r=(0.270, 0.175), pecs=0.012)
    # Bone rib collar + glowing fel heart crystal
    b_ch = rm.j("Chest")
    for sx in (-1, 1):
        g.add_cyl_rel((sx * 0.12, spec.shoulder_y - 0.04, 0.08),
                      (sx * 0.22, spec.shoulder_y + 0.16, -0.06), 0.022, 0.004, 8, W, b_ch, R["bone"])
    g.add_sphere((0, spec.shoulder_y - 0.16, 0.184), 0.042, W, b_ch, rings=8, segs=10, region=R["gem"])
    add_cape(g, rm, spec, R["cape"], length=1.34, top_w=0.44, bot_w=0.88)
    return rm


# ===========================================================================
# 4. LEGS MODELS (6 distinct 3D leg armor / kilt / robe skirts!)
# ===========================================================================

def _add_leg_tubes(g, rm, reg_thigh, reg_shin, reg_trim, plate_knees=False):
    spec = REF_SPEC
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        lx = sx * spec.leg_x
        b_hips, b_th, b_sh, b_ft = rm.j("Hips"), rm.j(f"Thigh_{st}"), rm.j(f"Shin_{st}"), rm.j(f"Foot_{st}")
        hp = np.array([lx, spec.thigh_top_y, 0.0])
        kp = np.array([lx, spec.knee_y, 0.0])
        ap = np.array([lx, spec.ankle_y + 0.06, 0.0])
        th_pts = [hp + (kp - hp) * (i / 12) for i in range(13)]
        sh_pts = [kp + (ap - kp) * (i / 10) for i in range(11)]
        th_w = lambda t, p, bh=b_hips, bt=b_th, bs=b_sh: (
            blend2(bh, bt, t / 0.18, 0.5) if t < 0.18 else blend2(bt, bs, smoothstep(0.74, 1.0, t) * 0.8, 0.35))
        sh_w = lambda t, p, bt=b_th, bs=b_sh, bf=b_ft: (
            blend2(bt, bs, 0.78 + 0.22 * min(1, t / 0.2), 0.3) if t < 0.2 else blend2(bs, bf, smoothstep(0.82, 1.0, t) * 0.6, 0.25))
        rx_t = [0.130 - 0.036 * (i / 12) for i in range(13)]
        rx_s = [0.095 - 0.024 * (i / 10) + 0.012 * math.sin(math.pi * i / 10) for i in range(11)]
        add_muscle_limb(g, th_pts, rx_t, [r * 1.08 for r in rx_t], 18, W, th_w, reg_thigh)
        add_muscle_limb(g, sh_pts, rx_s, [r * 1.06 for r in rx_s], 18, W, sh_w, reg_shin)
        if plate_knees:
            kw = blend2(b_th, b_sh, 0.5, 0.35)
            with g.push(mat_translate(kp[0], kp[1], kp[2] + 0.036)):
                g.add_sphere((0, 0.01, 0), 0.086, W, kw, rings=10, segs=16, scale=(1.05, 1.0, 1.05), region=reg_thigh)
                with g.push(mat_translate(sx * 0.088, 0.02, -0.01) @ mat_rot_z(sx * -0.25)):
                    g.add_rounded_box((0, 0, 0), (0.026, 0.12, 0.10), 0.01, W, kw, region=reg_trim)


def build_legs_plate_heavy():
    rm, g, R = new_armor_model("armor_legs_plate_heavy", 7401, {
        "plate": (146, 154, 168), "gold": (236, 184, 68), "cloth": (176, 34, 34),
    })
    _add_leg_tubes(g, rm, R["plate"], R["plate"], R["gold"], plate_knees=True)
    # Armored hip fauld plates
    for sx in (-1, 1):
        with g.push(mat_translate(sx * 0.21, REF_SPEC.hip_y - 0.16, 0.0) @ mat_rot_z(sx * 0.16)):
            g.add_rounded_box((0, 0, 0), (0.042, 0.24, 0.22), 0.012, W, rm.j(f"Thigh_{'L' if sx < 0 else 'R'}"), region=R["plate"])
    return rm


def build_legs_plate_crusader():
    rm, g, R = new_armor_model("armor_legs_plate_crusader", 7402, {
        "plate": (218, 226, 240), "gold": (248, 206, 86), "cloth": (44, 108, 214), "emblem": "tabard",
    })
    _add_leg_tubes(g, rm, R["plate"], R["plate"], R["gold"], plate_knees=True)
    add_tabard(g, rm, REF_SPEC, R["cloth"], top_y=REF_SPEC.hip_y - 0.06, length=0.68, width=0.30, back=False)
    add_tabard(g, rm, REF_SPEC, R["cloth"], top_y=REF_SPEC.hip_y - 0.06, length=0.64, width=0.28, back=True)
    return rm


def build_legs_mail_kilt():
    rm, g, R = new_armor_model("armor_legs_mail_kilt", 7403, {
        "mail": (98, 122, 146), "plate": (118, 134, 152), "fur": (122, 104, 84),
        "gold": (224, 178, 74), "cloth": (52, 86, 142),
    })
    _add_leg_tubes(g, rm, R["chainmail"], R["plate"], R["gold"], plate_knees=False)
    add_robe_skirt(g, rm, REF_SPEC, R["cloth"], R["gold"], length=0.52, hem_r=0.34, waist_r=0.23, pleats=10)
    return rm


def build_legs_leather_agile():
    rm, g, R = new_armor_model("armor_legs_leather_agile", 7404, {
        "leather": (86, 52, 34), "dark_leather": (46, 28, 24), "cloth": (176, 38, 44), "gold": (214, 172, 74),
    })
    _add_leg_tubes(g, rm, R["dark_leather"], R["leather"], R["gold"], plate_knees=False)
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_th = rm.j(f"Thigh_{st}")
        g.add_torus((sx * REF_SPEC.leg_x, REF_SPEC.hip_y - 0.22, 0.0), 0.122, 0.014, (0, 1, 0), W, b_th, segs_R=22, region=R["cloth"])
        g.add_rounded_box((sx * (REF_SPEC.leg_x + 0.115), REF_SPEC.hip_y - 0.22, 0.02),
                          (0.044, 0.095, 0.075), 0.01, W, b_th, region=R["leather"])
    return rm


def build_legs_cloth_robe():
    rm, g, R = new_armor_model("armor_legs_cloth_robe", 7405, {
        "cloth": (40, 82, 196), "gold": (244, 198, 78),
    })
    add_robe_skirt(g, rm, REF_SPEC, R["cloth"], R["gold"], length=0.90, hem_r=0.43, waist_r=0.228, pleats=14)
    return rm


def build_legs_cloth_warlock():
    rm, g, R = new_armor_model("armor_legs_cloth_warlock", 7406, {
        "cloth": (68, 32, 110), "gold": (92, 255, 118),
    })
    add_robe_skirt(g, rm, REF_SPEC, R["cloth"], R["gold"], length=0.92, hem_r=0.45, waist_r=0.228, pleats=11, jagged=0.14)
    return rm


# ===========================================================================
# 5. HANDS MODELS (4 distinct 3D gauntlets / bracers / cloth cuffs)
# ===========================================================================

def _build_hands_style(key: str, seed: int, palette: dict, style: str):
    rm, g, R = new_armor_model(key, seed, palette)
    spec = REF_SPEC
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        b_arm, b_fore, b_hand = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}")
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.01])
        wr = np.array([sx * spec.arm_x, spec.wrist_y, 0.01])
        lo_w = lambda t, p, ba=b_arm, bf=b_fore, bh=b_hand: (
            blend2(ba, bf, 0.65 + t / 0.22 * 0.35, 0.3) if t < 0.22 else blend2(bf, bh, smoothstep(0.8, 1.0, t) * 0.75, 0.25))
        vb_pts = [el + (wr - el) * (0.10 + 0.80 * (i / 10)) for i in range(11)]
        if style == "plate":
            vb_r = [0.076 - 0.015 * (i / 10) for i in range(11)]
            add_muscle_limb(g, vb_pts, vb_r, [r * 1.06 for r in vb_r], 18, W, lo_w, R["plate"])
            g.add_sphere((el[0], el[1], el[2] - 0.025), 0.078, W, blend2(b_arm, b_fore, 0.5),
                         rings=8, segs=14, scale=(1.08, 0.96, 1.16), region=R["plate"])
            for tc, rr in ((0.14, 0.078), (0.86, 0.064)):
                c = el + (wr - el) * tc
                g.add_torus((c[0], c[1], c[2]), rr, 0.009, (0, 1, 0), W, lo_w(tc, c), segs_R=22, segs_r=6, region=R["gold"])
            with g.push(rm.joint_frame(f"Hand_{st}")):
                g.add_rounded_box((sx * -0.028, -0.048, -0.005), (0.046, 0.095, 0.098), 0.014, W, b_hand, region=R["plate"])
        elif style == "mail":
            vb_r = [0.072 - 0.014 * (i / 10) for i in range(11)]
            add_muscle_limb(g, vb_pts, vb_r, [r * 1.05 for r in vb_r], 16, W, lo_w, R["chainmail"])
            c_el = el + (wr - el) * 0.16
            g.add_torus((c_el[0], c_el[1], c_el[2]), 0.078, 0.018, (0, 1, 0), W, lo_w(0.16, c_el), segs_R=20, segs_r=8, region=R["fur"])
            with g.push(rm.joint_frame(f"Hand_{st}")):
                g.add_sphere((0, -0.045, -0.006), 0.058, W, b_hand, rings=8, segs=12, scale=(0.95, 1.08, 1.05), region=R["leather"])
        elif style == "leather":
            vb_r = [0.068 - 0.013 * (i / 10) for i in range(11)]
            add_muscle_limb(g, vb_pts, vb_r, [r * 1.04 for r in vb_r], 16, W, lo_w, R["dark_leather"])
            for tc in (0.25, 0.55, 0.82):
                c = el + (wr - el) * tc
                g.add_torus((c[0], c[1], c[2]), 0.066 - 0.008 * tc, 0.008, (0, 1, 0), W, lo_w(tc, c), segs_R=20, segs_r=6, region=R["cloth"])
            with g.push(rm.joint_frame(f"Hand_{st}")):
                g.add_sphere((0, -0.045, -0.006), 0.056, W, b_hand, rings=8, segs=12, scale=(0.92, 1.05, 1.02), region=R["leather"])
        else:  # cloth flared robe sleeves + embroidered cuffs
            vb_r = [0.068 + 0.026 * (i / 10) for i in range(11)]
            add_muscle_limb(g, vb_pts, vb_r, [r * 1.04 for r in vb_r], 18, W, lo_w, R["cloth"])
            c_wr = el + (wr - el) * 0.88
            g.add_torus((c_wr[0], c_wr[1], c_wr[2]), 0.094, 0.010, (0, 1, 0), W, lo_w(0.88, c_wr), segs_R=24, segs_r=6, region=R["gold"])
    return rm


# ===========================================================================
# 6. FEET MODELS (4 distinct 3D sabatons / boots / cloth slippers)
# ===========================================================================

def _build_feet_style(key: str, seed: int, palette: dict, style: str):
    rm, g, R = new_armor_model(key, seed, palette)
    spec = REF_SPEC
    for st in ("L", "R"):
        sx = -1.0 if st == "L" else 1.0
        lx = sx * spec.leg_x
        b_sh, b_ft, b_to = rm.j(f"Shin_{st}"), rm.j(f"Foot_{st}"), rm.j(f"Toe_{st}")
        fw = [(b_sh, 0.18), (b_ft, 0.82)]
        reg_main = R["plate"] if style == "plate" else (R["chainmail"] if style == "mail" else (R["leather"] if style == "leather" else R["cloth"]))
        s = 1.06 if style == "plate" else (1.02 if style == "mail" else 0.98)
        # Shin boot cuff rising above ankle
        ap = np.array([lx, spec.ankle_y, 0.0])
        cp = np.array([lx, spec.ankle_y + (0.24 if style in ("plate", "mail") else 0.18), 0.0])
        pts = [cp + (ap - cp) * (i / 8) for i in range(9)]
        r_cuff = [0.092 * s - 0.012 * (i / 8) for i in range(9)]
        add_muscle_limb(g, pts, r_cuff, [r * 1.06 for r in r_cuff], 16, W,
                        lambda t, p, bs=b_sh, bf=b_ft: blend2(bs, bf, t, 0.35), reg_main)
        if style == "mail":
            g.add_torus((cp[0], cp[1], cp[2]), 0.098, 0.022, (0, 1, 0), W, b_sh, segs_R=20, segs_r=8, region=R["fur"])
        else:
            g.add_torus((cp[0], cp[1], cp[2]), 0.094 * s, 0.010, (0, 1, 0), W, b_sh, segs_R=22, segs_r=6, region=R["gold"])
        with g.push(mat_translate(lx, spec.foot_y, 0.02)):
            g.add_sphere((0, 0.02 * s, -0.015 * s), 0.086 * s, W, fw, rings=8, segs=14, scale=(0.96, 1.05, 1.12), region=reg_main)
            for k in range(3):
                tk = k / 2.0
                zc = (-0.01 + 0.165 * tk) * s
                yc = (0.024 - 0.028 * tk) * s
                wf = [(b_ft, 1.0)] if k < 2 else blend2(b_ft, b_to, 0.35, 0.3)
                g.add_sphere((0, yc, zc), 0.082 * s, W, wf, rings=8, segs=14,
                             scale=(0.94 - 0.14 * tk, 0.62 - 0.10 * tk, 1.12), region=reg_main)
            g.add_rounded_box((0, -0.042 * s, 0.06 * s), (0.148 * s, 0.026 * s, 0.32 * s), 0.008, W,
                              [(b_ft, 0.9), (b_to, 0.1)], region=R["dark_leather"])
    return rm


ARMOR_BUILDERS = [
    ("base_humanoid", "base", "基础人形素体", build_base_humanoid),
    # 12 Heads
    ("armor_head_plate_horned", "head", "力量战神牛角重盔", build_head_plate_horned),
    ("armor_head_plate_crusader", "head", "圣光十字军羽翼战盔", build_head_plate_crusader),
    ("armor_head_plate_crown", "head", "冰冠/无畏王者战冠", build_head_plate_crown),
    ("armor_head_mail_wolf", "head", "大地之怒狼首锁甲盔", build_head_mail_wolf),
    ("armor_head_mail_dragon", "head", "巨龙追猎者龙鳞战盔", build_head_mail_dragon),
    ("armor_head_mail_viking", "head", "维京符文锁甲头盔", build_head_mail_viking),
    ("armor_head_leather_hood", "head", "血牙刺客兜帽", build_head_leather_hood),
    ("armor_head_leather_antler", "head", "塞纳里奥鹿角自然冠", build_head_leather_antler),
    ("armor_head_leather_bandana", "head", "游侠皮甲护额", build_head_leather_bandana),
    ("armor_head_cloth_wizard", "head", "大法师奥秘尖顶帽", build_head_cloth_wizard),
    ("armor_head_cloth_halo", "head", "神谕圣徒光环冠", build_head_cloth_halo),
    ("armor_head_cloth_demon", "head", "复仇恶魔角兜帽", build_head_cloth_demon),
    # 10 Shoulders
    ("armor_shoulder_plate_spiked", "shoulder", "力量尖刺巨肩", build_shoulder_plate_spiked),
    ("armor_shoulder_plate_winged", "shoulder", "圣光羽翼金肩", build_shoulder_plate_winged),
    ("armor_shoulder_plate_skull", "shoulder", "末日熔炉颅骨巨肩", build_shoulder_plate_skull),
    ("armor_shoulder_mail_totem", "shoulder", "风暴图腾狼皮肩", build_shoulder_mail_totem),
    ("armor_shoulder_mail_dragon", "shoulder", "巨龙鳞翼锁甲肩", build_shoulder_mail_dragon),
    ("armor_shoulder_leather_blades", "shoulder", "血牙刃翼皮肩", build_shoulder_leather_blades),
    ("armor_shoulder_leather_nature", "shoulder", "丛林藤蔓鹿角肩", build_shoulder_leather_nature),
    ("armor_shoulder_cloth_arcane", "shoulder", "大法师水晶浮空肩", build_shoulder_cloth_arcane),
    ("armor_shoulder_cloth_angel", "shoulder", "神谕天使羽披肩", build_shoulder_cloth_angel),
    ("armor_shoulder_cloth_demon", "shoulder", "恶魔蝠翼布甲肩", build_shoulder_cloth_demon),
    # 8 Chests (with matching multi-bone capes)
    ("armor_chest_plate_might", "chest", "力量战神板甲胸", build_chest_plate_might),
    ("armor_chest_plate_crusader", "chest", "圣光十字军板甲胸", build_chest_plate_crusader),
    ("armor_chest_mail_shaman", "chest", "大地之怒锁甲胸", build_chest_mail_shaman),
    ("armor_chest_mail_hunter", "chest", "巨龙追猎者锁甲胸", build_chest_mail_hunter),
    ("armor_chest_leather_rogue", "chest", "血牙刺客皮甲胸", build_chest_leather_rogue),
    ("armor_chest_leather_druid", "chest", "塞纳里奥德鲁伊皮胸", build_chest_leather_druid),
    ("armor_chest_cloth_mage", "chest", "大法师奥秘法袍胸", build_chest_cloth_mage),
    ("armor_chest_cloth_warlock", "chest", "复仇恶魔法袍胸", build_chest_cloth_warlock),
    # 6 Legs
    ("armor_legs_plate_heavy", "legs", "重型板甲护腿", build_legs_plate_heavy),
    ("armor_legs_plate_crusader", "legs", "十字军板甲战裙腿", build_legs_plate_crusader),
    ("armor_legs_mail_kilt", "legs", "锁甲战裙护腿", build_legs_mail_kilt),
    ("armor_legs_leather_agile", "legs", "刺客游侠皮护腿", build_legs_leather_agile),
    ("armor_legs_cloth_robe", "legs", "大法师华丽长袍下摆", build_legs_cloth_robe),
    ("armor_legs_cloth_warlock", "legs", "恶魔锯齿法袍下摆", build_legs_cloth_warlock),
    # 4 Hands
    ("armor_hands_plate", "hands", "板甲重护手", lambda: _build_hands_style("armor_hands_plate", 7501, {"plate": (162, 170, 184), "gold": (236, 188, 72)}, "plate")),
    ("armor_hands_mail", "hands", "锁甲毛皮护腕", lambda: _build_hands_style("armor_hands_mail", 7502, {"mail": (106, 128, 152), "fur": (124, 108, 86), "leather": (88, 58, 36)}, "mail")),
    ("armor_hands_leather", "hands", "刺客皮甲护手", lambda: _build_hands_style("armor_hands_leather", 7503, {"dark_leather": (46, 26, 28), "leather": (88, 54, 36), "cloth": (182, 36, 44)}, "leather")),
    ("armor_hands_cloth", "hands", "法系宽袖金边护手", lambda: _build_hands_style("armor_hands_cloth", 7504, {"cloth": (48, 82, 192), "gold": (244, 198, 78)}, "cloth")),
    # 4 Feet
    ("armor_feet_plate", "feet", "板甲重战靴", lambda: _build_feet_style("armor_feet_plate", 7601, {"plate": (158, 166, 180), "gold": (236, 188, 72), "dark_leather": (38, 28, 22)}, "plate")),
    ("armor_feet_mail", "feet", "锁甲毛皮战靴", lambda: _build_feet_style("armor_feet_mail", 7602, {"mail": (106, 126, 148), "fur": (124, 108, 86), "dark_leather": (42, 30, 24)}, "mail")),
    ("armor_feet_leather", "feet", "刺客轻便皮靴", lambda: _build_feet_style("armor_feet_leather", 7603, {"leather": (86, 52, 34), "gold": (212, 168, 72), "dark_leather": (38, 24, 20)}, "leather")),
    ("armor_feet_cloth", "feet", "法系金边法靴", lambda: _build_feet_style("armor_feet_cloth", 7604, {"cloth": (46, 78, 186), "gold": (244, 198, 78), "dark_leather": (38, 30, 48)}, "cloth")),
]


def main():
    out_dir = ASSETS / "models" / "armor"
    out_dir.mkdir(parents=True, exist_ok=True)
    meta = {}
    generated_files: dict[str, bytes] = {}
    total_bytes = 0

    for key, slot, name_zh, builder_fn in ARMOR_BUILDERS:
        rm = builder_fn()
        glb_path = out_dir / f"{key}.glb"
        rm.save_glb(glb_path, include_anims=False)
        raw = glb_path.read_bytes()
        total_bytes += len(raw)
        rel = f"models/armor/{key}.glb"
        generated_files[rel] = raw
        meta[key] = {
            "slot": slot,
            "name_zh": name_zh,
            "glb": rel,
            "vertices": len(rm.geo.pos),
            "triangles": len(rm.geo.indices) // 3,
            "bones": len(rm.joint_names),
        }
        print(f"  [OK] {key:32s} slot={slot:8s} verts={len(rm.geo.pos):5d} tris={len(rm.geo.indices)//3:5d} size={len(raw)//1024:3d} KB")

    meta_bytes = json.dumps(meta, indent=2, ensure_ascii=False).encode("utf-8")
    (out_dir / "armor_model_meta.json").write_bytes(meta_bytes)
    generated_files["models/armor/armor_model_meta.json"] = meta_bytes
    print(f"Generated {len(ARMOR_BUILDERS)} modular armor GLBs ({total_bytes / (1024*1024):.2f} MB total).")

    # Incrementally pack into assets/wce_hd_art.wmap (preserving all existing files & SHA-256)
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=False)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json" and k not in generated_files:
            builder.add_file(k, v)
    for k, v in generated_files.items():
        builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    pkg_manifest.setdefault("art_catalog", {})["armor_models"] = meta
    builder.add_file("manifest.json", json.dumps(pkg_manifest, indent=2, ensure_ascii=False).encode("utf-8"))
    builder.save(wmap_path)

    # Verify round-trip checksum integrity
    verified = read_wmap(wmap_path, verify=True)
    armor_entries = [k for k in verified if k.startswith("models/armor/")]
    print(f"[PACK OK] wce_hd_art.wmap updated & SHA-256 verified ({len(verified)} total entries, {len(armor_entries)} armor entries).")


if __name__ == "__main__":
    main()
