"""Generate all missing bespoke 3D PBR GLB models, portraits, unit icons, previews,
patch schema bindings, and pack them incrementally into assets/wce_hd_art.wmap
and assets/asset_manifest.json.

Models generated (26 total):
  A. 6 Creature / Summon / Boss GLBs (+ 256/512 portraits + 128/256 unit icons + 384 thumbs):
     - models/summons/onyx_whelp.glb        -> unit.summon.onyx_whelp
     - models/summons/infernal_golem.glb    -> unit.wow.infernal_golem
     - models/summons/spirit_wolf.glb       -> unit.wow.spirit_wolf
     - models/units/core_hound.glb          -> unit.wow.core_hound
     - models/bosses/boss_warlord.glb       -> unit.base.boss_warlord
     - models/bosses/scarlet_commander.glb  -> unit.boss.scarlet_commander
  B. 15 Bespoke Weapon, Shield & Off-Hand Focus GLBs (+ 256/512 previews):
     - models/weapons/sulfuras_weapon.glb       -> item.wow.sulfuras
     - models/weapons/shadowmourne_weapon.glb   -> item.wow.shadowmourne
     - models/weapons/fel_greataxe.glb          -> item.equip.fel_greataxe
     - models/weapons/dragonwrath_staff.glb     -> item.wow.dragonwrath
     - models/weapons/valanyr_mace.glb          -> item.wow.valanyr
     - models/weapons/cthun_eye_staff.glb       -> item.classic.cthun_eye_staff
     - models/weapons/flamestrike_blade.glb     -> item.classic.kt_flamestrike_blade
     - models/weapons/dreadnaught_shield.glb    -> item.wow.dn_shield
     - models/weapons/shadow_dagger.glb         -> item.equip.shadow_dagger / Dagger fallback
     - models/weapons/cobra_fang_dagger.glb     -> item.classic.vashj_cobra_fang
     - models/weapons/heavy_crossbow.glb        -> item.nonset.bow_t2/t4/t6 / Crossbow fallback
     - models/weapons/halberd_polearm.glb       -> Polearm fallback
     - models/weapons/arcane_wand.glb           -> Wand fallback
     - models/weapons/offhand_tome.glb          -> item.nonset.focus_t1/t3/t5/t7
     - models/weapons/offhand_orb.glb           -> item.nonset.focus_t2/t4/t6
  C. 5 Bespoke 3D Projectile GLBs (+Z forward):
     - models/projectiles/proj_arrow.glb        -> projectile.base.arrow
     - models/projectiles/proj_frost_bolt.glb   -> projectile.base.frost_bolt
     - models/projectiles/proj_fireball.glb     -> projectile.base.fireball
     - models/projectiles/proj_shadow_orb.glb   -> projectile.base.shadow_orb
     - models/projectiles/orb.glb               -> default fallback "orb"

Deterministic (fixed seeds, no hash()).
Usage:
  python tools/artgen/generate_missing_3d_assets.py
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(HERE))

from gltf_kit import (  # noqa: E402
    LoadedGLB,
    RiggedModel,
    mat_rot_x,
    mat_rot_y,
    mat_rot_z,
    mat_translate,
    render_loaded,
    render_mesh,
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
    make_stone,
    make_wood,
)
from hd_common import (  # noqa: E402
    WHITE as W,
    RigSpec,
    add_armored_arm,
    add_cape,
    add_hand,
    add_leg,
    add_muscle_limb,
    add_shield,
    add_sword,
    add_tabard,
    add_torso,
    blend2,
    create_biped_rig,
    ground_clamp_clip,
    sample_keys,
    trs_scale,
)
from hd_models import add_skull_head  # noqa: E402
from boss_models import (  # noqa: E402
    _build_atlas,
    _finalize_boss_clips,
    add_glowing_eye_pair,
    add_membrane_wings,
    add_spiked_pauldrons,
    add_wing_rig,
    make_magma_rock,
    make_scale_skin,
)
from dungeon_monster_models import (  # noqa: E402
    add_helmet_crown,
    add_horn,
    add_pauldron_spikes,
    base_atlas,
    finalize_clips,
)
from generate_gap_models import _quadruped_clips  # noqa: E402
from class_icon_motifs import S, draw_bevel_frame, glow_circle, radial_bg  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402


# ===========================================================================
# Helpers: Weapon / Projectile Atlas & Stand-in Clips
# ===========================================================================

def _weapon_atlas(seed: int, extras=None):
    atlas = Atlas(size=512, rows=4, seed=seed)
    atlas.add("steel", make_steel(128, (206, 214, 228), grime=0.06, rivets=False), 0.92, 0.22)
    atlas.add("dark_steel", make_steel(128, (64, 70, 84), grime=0.14, rivets=True), 0.88, 0.34)
    atlas.add("gold", make_gold(128, (244, 198, 78), pattern=True), 0.94, 0.20)
    atlas.add("leather", make_leather(128, (88, 52, 30)), 0.04, 0.72)
    atlas.add("wood", make_wood(128, (112, 68, 34), planks=2), 0.02, 0.68)
    atlas.add("bone", make_bone(128, (232, 222, 196)), 0.04, 0.52)
    atlas.add("gem_fire", make_gold(128, (255, 118, 28), pattern=False), 0.14, 0.14)
    atlas.add("gem_ember", make_gold(128, (255, 224, 96), pattern=False), 0.12, 0.10)
    atlas.add("gem_cyan", make_gold(128, (96, 226, 255), pattern=False), 0.18, 0.12)
    atlas.add("gem_fel", make_gold(128, (72, 252, 112), pattern=False), 0.14, 0.14)
    atlas.add("gem_void", make_gold(128, (186, 78, 255), pattern=False), 0.16, 0.14)
    atlas.add("cloth_red", make_cloth(128, (164, 28, 32), border_gold=(242, 198, 82), emblem=None), 0.04, 0.76)
    atlas.add("cloth_blue", make_cloth(128, (36, 76, 168), border_gold=(232, 206, 128), emblem=None), 0.04, 0.74)
    atlas.add("stone_dark", make_stone(128, (54, 48, 56)), 0.22, 0.78)
    atlas.add("chitin", make_scale_skin(128, (118, 62, 86), (52, 26, 44)), 0.35, 0.44)
    atlas.add("parchment", make_bone(128, (242, 232, 204)), 0.0, 0.82)
    if extras:
        for name, img, met, rou in extras:
            atlas.add(name, img, met, rou)
    return atlas


def _add_rigid_weapon_clips(rm: RiggedModel):
    ident = {"Root": (0.0, 0.0, 0.0)}
    rm.add_clip("Idle", 2.0, 16, lambda t: {"Root": (0.02 * math.sin(math.pi * t), 0.04 * math.sin(math.pi * t), 0.015 * math.cos(math.pi * t))})
    rm.add_clip("Move", 1.0, 12, lambda t: ident.copy())
    rm.add_clip("Attack", 1.0, 16, lambda t: {"Root": (0.26 * math.sin(2 * math.pi * t), 0.0, 0.10 * math.sin(2 * math.pi * t))})
    rm.add_clip("Cast", 1.2, 16, lambda t: {"Root": (0.0, 0.42 * math.sin(2 * math.pi * t / 1.2), 0.0)})
    rm.add_clip("Dead", 1.0, 12, lambda t: ident.copy())


def _add_handle(g, b, R, y0, y1, r=0.032, reg_key="leather", pommel_reg="gold"):
    g.add_revolve([(0.0, y0), (r, y0), (r * 0.96, (y0 + y1) * 0.5), (r * 1.04, y1), (0.0, y1)],
                  18, W, b, region=R[reg_key])
    # Grip wrap rings
    n_wraps = max(3, int((y1 - y0) / 0.09))
    for k in range(n_wraps):
        yy = y0 + (y1 - y0) * (k + 0.5) / n_wraps
        g.add_torus((0, yy, 0), r * 1.04, r * 0.18, (0, 1, 0), W, b, segs_R=14, segs_r=6, region=R[pommel_reg])
    g.add_sphere((0, y0 - r * 1.1, 0), r * 1.45, W, b, rings=8, segs=12, region=R[pommel_reg])


# ===========================================================================
# GROUP A: 6 Creature / Summon / Boss 3D Models
# ===========================================================================

def build_onyx_whelp():
    """Winged Black Dragonflight Whelpling (unit.summon.onyx_whelp)."""
    rm = RiggedModel("onyx_whelp")
    atlas = _build_atlas(7101, {
        "steel": (62, 56, 68), "gold": (228, 152, 52), "cloth_base": (118, 28, 24),
        "cape_base": (94, 22, 22), "cape_border": (236, 138, 44),
        "skin_base": (68, 60, 74), "leather_base": (44, 34, 38), "hair_base": (34, 28, 36),
        "dark_metal": (42, 38, 48), "bone_base": (232, 220, 194),
    }, [
        ("onyx_scale", make_scale_skin(256, (72, 64, 82), (28, 24, 36)), 0.42, 0.42),
        ("belly_scale", make_scale_skin(256, (124, 72, 54), (72, 38, 30)), 0.20, 0.54),
        ("magma_vein", make_magma_rock(256, 7101, base=(44, 32, 34), glow=(255, 118, 28)), 0.30, 0.55),
        ("gem_fire", make_gold(256, (255, 146, 32), pattern=False), 0.15, 0.14),
        ("wing_mem", make_skin(256, (112, 46, 42)), 0.05, 0.58),
    ])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.82, shoulder_y=1.18, leg_x=0.14, arm_x=0.28)
    create_biped_rig(rm, spec, cape=False)
    add_wing_rig(rm, spec, span=1.22, spread_z=-0.08)
    t1 = rm.add_joint("Tail_1", (0.0, spec.hip_y - 0.04, -0.24), rm.j("Hips"))
    t2 = rm.add_joint("Tail_2", (0.0, spec.hip_y - 0.12, -0.70), t1)
    g = rm.geo

    b_h, b_ch, b_hd = rm.j("Hips"), rm.j("Chest"), rm.j("Head")
    # Compact dragon torso & armoured belly plates
    g.add_sphere((0, spec.hip_y + 0.12, 0.02), 0.27, W, b_h, rings=18, segs=26, scale=(0.92, 0.85, 1.48), region=R["onyx_scale"])
    g.add_sphere((0, spec.hip_y + 0.02, 0.06), 0.21, W, b_h, rings=12, segs=18, scale=(0.82, 0.52, 1.42), region=R["belly_scale"])
    # S-curved dragon neck
    neck_pts = [(0, spec.hip_y + 0.22, 0.26), (0, spec.shoulder_y + 0.04, 0.36), (0, spec.head_y - 0.02, 0.44)]
    g.add_tube(neck_pts, [0.14, 0.105, 0.095], 16, W, b_ch, region=R["onyx_scale"])
    for k in range(5):
        f = k / 4.0
        ny = spec.hip_y + 0.22 + f * (spec.head_y - spec.hip_y - 0.22)
        nz = 0.20 + f * 0.16
        g.add_cyl_rel((0, ny, nz - 0.08), (0, ny + 0.07, nz - 0.20), 0.022, 0.004, 6, W, b_ch, R["bone"])

    # Elongated horned dragon whelp head with jaws, fangs & molten eyes
    hy, hz = spec.head_y, 0.46
    g.add_sphere((0, hy + 0.02, hz), 0.14, W, b_hd, rings=14, segs=20, scale=(0.98, 0.92, 1.18), region=R["onyx_scale"])
    g.add_rounded_box((0, hy - 0.02, hz + 0.18), (0.16, 0.09, 0.20), 0.026, W, b_hd, region=R["onyx_scale"])
    g.add_rounded_box((0, hy - 0.082, hz + 0.16), (0.14, 0.042, 0.18), 0.014, W, b_hd, region=R["magma_vein"])
    for k in range(6):
        tx = (k - 2.5) * 0.024
        g.add_cyl_rel((tx, hy - 0.055, hz + 0.25), (tx, hy - 0.085, hz + 0.25), 0.009, 0.002, 5, W, b_hd, R["bone"])
    add_glowing_eye_pair(g, b_hd, R, hy, R["gem_fire"], dx=0.078, y_off=0.036, z_front=hz + 0.12, size=0.024)
    for sx in (-1, 1):
        g.add_tube([(sx * 0.09, hy + 0.10, hz - 0.02), (sx * 0.18, hy + 0.20, hz - 0.16), (sx * 0.22, hy + 0.28, hz - 0.34)],
                   [0.038, 0.024, 0.004], 10, W, b_hd, region=R["dark_metal"])
        g.add_tube([(sx * 0.11, hy - 0.02, hz + 0.04), (sx * 0.19, hy + 0.04, hz - 0.08)],
                   [0.020, 0.003], 8, W, b_hd, region=R["bone"])

    # Large leathery dragon bat-wings on Wing joints
    add_membrane_wings(g, rm, R, span=1.24, wing_reg=R["wing_mem"], bone_reg=R["dark_metal"], rib_reg=R["onyx_scale"])

    # Clawed forelegs & hindlegs tucked beneath hovering body
    for side, sx in (("L", -1.0), ("R", 1.0)):
        b_arm = rm.j(f"Arm_{side}")
        g.add_tube([(sx * 0.22, spec.hip_y + 0.08, 0.22), (sx * 0.26, spec.hip_y - 0.18, 0.30), (sx * 0.24, spec.hip_y - 0.30, 0.38)],
                   [0.065, 0.048, 0.032], 12, W, b_arm, region=R["onyx_scale"])
        for c in (-1, 0, 1):
            g.add_cyl_rel((sx * 0.24 + c * 0.025, spec.hip_y - 0.30, 0.38),
                          (sx * 0.24 + c * 0.035, spec.hip_y - 0.35, 0.45), 0.011, 0.002, 5, W, b_arm, R["bone"])
        b_leg = rm.j(f"Thigh_{side}")
        g.add_tube([(sx * 0.16, spec.hip_y - 0.04, -0.14), (sx * 0.18, spec.hip_y - 0.32, -0.06), (sx * 0.18, spec.hip_y - 0.46, 0.04)],
                   [0.082, 0.056, 0.036], 12, W, b_leg, region=R["onyx_scale"])
        for c in (-1, 0, 1):
            g.add_cyl_rel((sx * 0.18 + c * 0.026, spec.hip_y - 0.46, 0.04),
                          (sx * 0.18 + c * 0.035, spec.hip_y - 0.50, 0.13), 0.012, 0.002, 5, W, b_leg, R["bone"])

    # Articulated spiky dragon tail
    for jn, nxt, r_seg in (("Tail_1", "Tail_2", 0.13), ("Tail_2", None, 0.08)):
        bt = rm.j(jn)
        p0 = np.array(rm.rest_t[bt])
        p1 = np.array(rm.rest_t[rm.j(nxt)]) if nxt else (p0 + np.array([0.0, -0.06, -0.58]))
        g.add_tube([tuple(p0), tuple((p0 + p1) * 0.5), tuple(p1)], [r_seg, r_seg * 0.72, r_seg * 0.25], 12, W, bt, region=R["onyx_scale"])
        for k in range(4):
            sp = p0 + (p1 - p0) * (k / 4.0)
            g.add_cyl_rel(tuple(sp + np.array([0, r_seg * 0.6, 0])), tuple(sp + np.array([0, r_seg * 1.8, -0.10])),
                          0.020, 0.003, 6, W, bt, R["bone"])
    # Spade tip at end of tail
    p_end = np.array(rm.rest_t[rm.j("Tail_2")]) + np.array([0.0, -0.06, -0.56])
    g.add_sphere(tuple(p_end), 0.075, W, rm.j("Tail_2"), rings=6, segs=8, scale=(1.2, 0.35, 1.8), region=R["magma_vein"])

    def whelp_pose(t, dur, flap_spd, flap_amp, lunge=0.0, dead=False):
        w = math.tau * t / dur
        flap = math.sin(w * flap_spd) * flap_amp
        fold = 0.16 + math.cos(w * flap_spd) * 0.12
        rot = {
            "Chest": (-0.08 + lunge * 0.38, 0, math.sin(w) * 0.04),
            "Head": (0.10 - lunge * 0.22, math.sin(w * 0.5) * 0.08, 0),
            "Wing_L_1": (0.0, -fold * 0.35, -flap),
            "Wing_L_2": (0.0, -fold * 0.45, -flap * 0.65),
            "Wing_R_1": (0.0, fold * 0.35, flap),
            "Wing_R_2": (0.0, fold * 0.45, flap * 0.65),
            "Tail_1": (0.10, math.sin(w * flap_spd) * 0.20, 0),
            "Tail_2": (0.08, math.sin(w * flap_spd - 0.8) * 0.28, 0),
        }
        off = (0.0, math.sin(w * flap_spd) * 0.06, lunge * math.sin(w) * 0.25)
        if dead:
            f = min(1.0, t / dur)
            rot["Chest"] = (-1.15 * f, 0, 0.65 * f)
            rot["Wing_L_1"] = (0, -0.5 * f, 1.05 * f)
            rot["Wing_R_1"] = (0, 0.5 * f, -1.05 * f)
            off = (0.0, -0.45 * f, 0.0)
        return rot, off

    rm.add_clip("Idle", 1.8, 20, lambda t: whelp_pose(t, 1.8, 2, 0.32))
    rm.add_clip("Move", 0.75, 24, lambda t: whelp_pose(t, 0.75, 2, 0.58))
    rm.add_clip("Attack", 0.85, 24, lambda t: whelp_pose(t, 0.85, 3, 0.62, lunge=0.85))
    rm.add_clip("Cast", 1.15, 24, lambda t: whelp_pose(t, 1.15, 4, 0.72, lunge=0.35))
    rm.add_clip("Dead", 1.0, 24, lambda t: whelp_pose(t, 1.0, 1, 0.15, dead=True))
    for cn, my in (("Idle", 0.05), ("Move", 0.08), ("Attack", 0.04), ("Dead", 0.03)):
        ground_clamp_clip(rm, cn, my)
    return rm


def build_infernal_golem():
    """Fel-Fire Infernal Golem (unit.wow.infernal_golem)."""
    rm = RiggedModel("infernal_golem")
    at = base_atlas(7102, {
        "steel": (68, 72, 68), "gold": (94, 212, 86), "cloth": (38, 62, 42),
        "skin": (52, 58, 52), "leather": (46, 48, 42), "dark_iron": (58, 64, 58),
    }, {
        "fel_fire": (make_gold, {"tint": (68, 255, 96), "pattern": False}, 0.10, 0.14),
        "fel_core": (make_gold, {"tint": (186, 255, 118), "pattern": False}, 0.06, 0.10),
        "fel_rock": (make_magma_rock, {"seed": 7102, "base": (44, 50, 44), "glow": (78, 255, 98)}, 0.22, 0.64),
    })
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    R["basalt"] = R["dark_iron"]
    rm._reg = R

    spec = RigSpec(hip_y=1.10, shoulder_y=1.80, leg_x=0.25, arm_x=0.52, scale_muscle=1.32)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    b_c = rm.j("Chest")

    # Craggy fractured basalt torso glowing with emerald fel fire inside
    add_torso(g, rm, spec, R["fel_rock"], R["basalt"], R["fel_fire"], R["basalt"], R["dark_iron"], R["basalt"],
              waist_r=(0.32, 0.22), chest_r=(0.46, 0.32), belly_drop=0.06, pecs=0.07)
    # Floating blazing fel core in chest cavity
    g.add_sphere((0, spec.hip_y + 0.44, 0.26), 0.18, W, b_c, rings=16, segs=24, scale=(1.05, 1.15, 0.55), region=R["fel_core"])
    g.add_torus((0, spec.hip_y + 0.44, 0.28), 0.19, 0.036, (0, 0, 1), W, b_c, segs_R=28, region=R["basalt"])
    for a in np.linspace(0, math.tau, 8)[:-1]:
        g.add_tube([(math.sin(a) * 0.16, spec.hip_y + 0.44 + math.cos(a) * 0.18, 0.28),
                    (math.sin(a) * 0.34, spec.hip_y + 0.40 + math.cos(a) * 0.30, 0.22)],
                   [0.026, 0.010], 8, W, b_c, region=R["fel_fire"])

    # Craggy back volcanic spires
    for k in range(5):
        ox = (k - 2) * 0.16
        oy = spec.shoulder_y + 0.06 - abs(k - 2) * 0.06
        add_horn(g, (ox, oy, -0.22), (ox * 1.18, oy + 0.26, -0.34), (ox * 1.28, oy + 0.52, -0.40), 0.075, b_c, R["basalt"])
        g.add_sphere((ox * 1.12, oy + 0.18, -0.30), 0.048, W, b_c, rings=6, segs=8, region=R["fel_fire"])

    for st in ("L", "R"):
        sx = -1 if st == "L" else 1
        add_leg(g, rm, st, spec, R["fel_rock"], R["basalt"], R["dark_iron"], R["fel_fire"], style="ogre", s=1.35)
        b_arm, b_fore, b_hand = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}")
        sh = np.array([sx * spec.arm_x, spec.shoulder_y, 0.02])
        el = np.array([sx * spec.arm_x, spec.elbow_y, 0.02])
        wr = np.array([sx * (spec.arm_x + 0.03), spec.wrist_y - 0.08, 0.04])
        add_muscle_limb(g, [sh + (el - sh) * (i / 18) for i in range(19)], [0.21 - 0.03 * (i / 18) for i in range(19)],
                        [0.22 - 0.03 * (i / 18) for i in range(19)], 24, W, b_arm, R["fel_rock"])
        add_muscle_limb(g, [el + (wr - el) * (i / 18) for i in range(19)], [0.23 - 0.02 * (i / 18) for i in range(19)],
                        [0.24 - 0.02 * (i / 18) for i in range(19)], 24, W, b_fore, R["basalt"])
        # Massive meteoric fists with blazing fel flame knuckles
        g.add_rounded_box((wr[0], wr[1] - 0.14, wr[2] + 0.03), (0.44, 0.36, 0.42), 0.085, W, b_hand, region=R["fel_rock"])
        for k in range(4):
            g.add_sphere((wr[0] + (k - 1.5) * 0.095, wr[1] - 0.18, wr[2] + 0.22), 0.058, W, b_hand, region=R["fel_fire"])
        # Jagged shoulder boulders + fel crystal spikes
        g.add_sphere((sh[0], sh[1] + 0.16, -0.02), 0.32, W, b_arm, rings=18, segs=26, scale=(1.15, 0.88, 1.06), region=R["basalt"])
        for h in range(3):
            add_horn(g, (sh[0] + (h - 1) * 0.11, sh[1] + 0.34, -0.03),
                     (sh[0] + (h - 1) * 0.15, sh[1] + 0.52, -0.06),
                     (sh[0] + (h - 1) * 0.17, sh[1] + 0.68, -0.09), 0.064, b_arm, R["fel_fire"])

    # Floating craggy horned infernal skull head glowing with fel flame
    hy = spec.head_y + 0.05
    bh = rm.j("Head")
    g.add_sphere((0, hy, 0.05), 0.22, W, bh, rings=14, segs=20, scale=(1.05, 1.12, 1.02), region=R["basalt"])
    g.add_rounded_box((0, hy - 0.10, 0.16), (0.24, 0.12, 0.18), 0.03, W, bh, region=R["fel_rock"])
    g.add_sphere((0, hy + 0.16, 0.02), 0.15, W, bh, rings=10, segs=14, scale=(1.1, 1.35, 0.9), region=R["fel_fire"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.088, hy + 0.03, 0.23), 0.044, W, bh, region=R["fel_core"])
        add_horn(g, (sx * 0.17, hy + 0.08, 0.02), (sx * 0.34, hy + 0.24, 0.04), (sx * 0.38, hy + 0.48, 0.10), 0.062, bh, R["basalt"])

    finalize_clips(rm, "ogre", (2.4, 0.95, 1.25, 1.4, 1.25))
    return rm


def build_spirit_wolf():
    """Shaman Spectral Feral Spirit Wolf (unit.wow.spirit_wolf)."""
    rm = RiggedModel("spirit_wolf")
    atlas = Atlas(size=1024, rows=4, seed=7103)
    atlas.add("coat", make_fur(256, (72, 168, 232)), metallic=0.08, roughness=0.52)
    atlas.add("mane", make_fur(256, (148, 224, 255)), metallic=0.14, roughness=0.38)
    atlas.add("spirit_glow", make_gold(256, (124, 236, 255), pattern=False), metallic=0.18, roughness=0.12)
    atlas.add("spirit_bright", make_gold(256, (218, 250, 255), pattern=False), metallic=0.10, roughness=0.08)
    atlas.add("rune_gold", make_gold(256, (236, 204, 108), pattern=True), metallic=0.90, roughness=0.22)
    atlas.add("claw", make_steel(256, (170, 222, 248), grime=0.04, rivets=False), metallic=0.72, roughness=0.25)
    atlas.add("leather", make_leather(256, (38, 66, 102)), metallic=0.08, roughness=0.62)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    g = rm.geo

    body_y = 0.56
    rump_z, shoulder_z = -0.44, 0.40
    root = rm.add_joint("Root", (0, 0, 0))
    pelvis = rm.add_joint("Pelvis", (0, body_y, rump_z), root)
    spine = rm.add_joint("Spine", (0, body_y + 0.02, -0.02), pelvis)
    chest = rm.add_joint("Chest", (0, body_y + 0.05, shoulder_z * 0.72), spine)
    neck = rm.add_joint("Neck", (0, body_y + 0.14, shoulder_z + 0.10), chest)
    head = rm.add_joint("Head", (0, body_y + 0.24, shoulder_z + 0.28), neck)
    jaw = rm.add_joint("Jaw", (0, body_y + 0.16, shoulder_z + 0.36), head)
    t1 = rm.add_joint("Tail_1", (0, body_y + 0.05, rump_z - 0.16), pelvis)
    t2 = rm.add_joint("Tail_2", (0, body_y - 0.06, rump_z - 0.46), t1)

    leg_defs = [
        ("FL", -0.17, shoulder_z + 0.04, chest),
        ("FR",  0.17, shoulder_z + 0.04, chest),
        ("BL", -0.17, rump_z + 0.06, pelvis),
        ("BR",  0.17, rump_z + 0.06, pelvis),
    ]
    leg_jts = {}
    for tag, lx, lz, par in leg_defs:
        up = rm.add_joint(f"Up_{tag}", (lx, body_y - 0.06, lz), par)
        lo = rm.add_joint(f"Lo_{tag}", (lx, 0.27, lz + (0.04 if "F" in tag else -0.05)), up)
        hf = rm.add_joint(f"Hoof_{tag}", (lx, 0.04, lz + 0.03), lo)
        leg_jts[tag] = (up, lo, hf, lx, lz)

    # Athletic wolf torso & spectral ribcage/mane
    g.add_tube([(0, body_y, rump_z - 0.12), (0, body_y + 0.01, -0.08), (0, body_y + 0.05, shoulder_z + 0.06)],
               [0.18, 0.19, 0.24], 20, W, spine, region=R["coat"])
    g.add_sphere((0, body_y + 0.04, shoulder_z + 0.02), 0.25, W, chest, rings=14, segs=20, scale=(0.95, 1.02, 1.15), region=R["mane"])
    g.add_sphere((0, body_y, rump_z - 0.02), 0.20, W, pelvis, rings=12, segs=18, scale=(0.92, 0.96, 1.18), region=R["coat"])
    # Flowing astral mane tufts along shoulders & neck
    for k in range(7):
        ang = (k - 3) * 0.24
        g.add_tube([(math.sin(ang) * 0.20, body_y + 0.16, shoulder_z + 0.06),
                    (math.sin(ang) * 0.28, body_y + 0.28, shoulder_z - 0.12),
                    (math.sin(ang) * 0.30, body_y + 0.24, shoulder_z - 0.32)],
                   [0.052, 0.036, 0.008], 8, W, chest, region=R["spirit_glow"])
    # Shaman totemic runic collar
    g.add_torus((0, body_y + 0.14, shoulder_z + 0.14), 0.175, 0.026, (0, 0.35, 0.94), W, neck, segs_R=22, segs_r=8, region=R["rune_gold"])
    g.add_sphere((0, body_y + 0.02, shoulder_z + 0.27), 0.052, W, neck, rings=8, segs=12, region=R["spirit_bright"])

    # Wolf head, pointed ears, glowing spirit eyes & fangs
    hy, hz = body_y + 0.24, shoulder_z + 0.28
    g.add_tube([(0, body_y + 0.10, shoulder_z + 0.08), (0, hy - 0.02, hz - 0.04)], [0.15, 0.12], 14, W, neck, region=R["mane"])
    g.add_sphere((0, hy, hz), 0.14, W, head, rings=12, segs=18, scale=(0.94, 0.90, 1.25), region=R["coat"])
    g.add_rounded_box((0, hy - 0.025, hz + 0.17), (0.12, 0.085, 0.19), 0.03, W, head, region=R["coat"])
    g.add_rounded_box((0, hy - 0.08, hz + 0.16), (0.105, 0.038, 0.17), 0.015, W, jaw, region=R["mane"])
    g.add_sphere((0, hy - 0.005, hz + 0.265), 0.026, W, head, rings=6, segs=8, region=R["spirit_bright"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.068, hy + 0.036, hz + 0.115), 0.024, W, head, rings=8, segs=10, region=R["spirit_bright"])
        g.add_tube([(sx * 0.08, hy + 0.09, hz - 0.02), (sx * 0.11, hy + 0.23, hz - 0.06)], [0.045, 0.006], 8, W, head, region=R["mane"])
        g.add_cyl_rel((sx * 0.045, hy - 0.055, hz + 0.23), (sx * 0.048, hy - 0.092, hz + 0.23), 0.012, 0.002, 5, W, head, R["claw"])

    # Four muscular wolf legs with glowing spirit paw claws
    for tag, (up, lo, hf, lx, lz) in leg_jts.items():
        knee_z = lz + (0.04 if "F" in tag else -0.05)
        g.add_tube([(lx, body_y - 0.04, lz), (lx, 0.27, knee_z)], [0.085, 0.058], 12, W, up, region=R["coat"])
        g.add_tube([(lx, 0.27, knee_z), (lx, 0.06, lz + 0.03)], [0.054, 0.040], 10, W, lo, region=R["mane"])
        g.add_sphere((lx, 0.042, lz + 0.06), 0.052, W, hf, rings=8, segs=12, scale=(0.95, 0.65, 1.35), region=R["spirit_glow"])

    # Bushy flowing spirit tail
    g.add_tube([(0, body_y + 0.05, rump_z - 0.16), (0, body_y + 0.02, rump_z - 0.44)], [0.085, 0.070], 10, W, t1, region=R["mane"])
    g.add_tube([(0, body_y + 0.02, rump_z - 0.44), (0, body_y - 0.08, rump_z - 0.78)], [0.072, 0.014], 10, W, t2, region=R["spirit_glow"])

    _quadruped_clips(rm, is_wolf=True)
    for cn in ("Idle", "Move", "Attack", "Cast", "Dead"):
        ground_clamp_clip(rm, cn, 0.015)
    return rm


def build_core_hound():
    """Two-Headed Molten Core Hound (unit.wow.core_hound)."""
    rm = RiggedModel("core_hound")
    atlas = Atlas(size=1024, rows=4, seed=7104)
    atlas.add("hide", make_scale_skin(256, (108, 42, 32), (46, 20, 18)), metallic=0.18, roughness=0.66)
    atlas.add("charred", make_magma_rock(256, 7104, base=(44, 30, 28), glow=(255, 108, 22)), metallic=0.25, roughness=0.58)
    atlas.add("lava", make_gold(256, (255, 122, 26), pattern=False), metallic=0.12, roughness=0.16)
    atlas.add("ember", make_gold(256, (255, 224, 92), pattern=False), metallic=0.08, roughness=0.10)
    atlas.add("obsidian", make_stone(256, (40, 36, 42)), metallic=0.35, roughness=0.52)
    atlas.add("bone", make_bone(256, (236, 222, 194)), metallic=0.05, roughness=0.45)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    g = rm.geo

    body_y = 0.68
    rump_z, shoulder_z = -0.52, 0.46
    root = rm.add_joint("Root", (0, 0, 0))
    pelvis = rm.add_joint("Pelvis", (0, body_y, rump_z), root)
    spine = rm.add_joint("Spine", (0, body_y + 0.04, -0.02), pelvis)
    chest = rm.add_joint("Chest", (0, body_y + 0.08, shoulder_z * 0.72), spine)
    # Twin articulated necks & snarling heads (classic two-headed Core Hound!)
    neck_l = rm.add_joint("Neck_L", (-0.19, body_y + 0.16, shoulder_z + 0.08), chest)
    head_l = rm.add_joint("Head_L", (-0.25, body_y + 0.28, shoulder_z + 0.34), neck_l)
    neck_r = rm.add_joint("Neck_R", ( 0.19, body_y + 0.16, shoulder_z + 0.08), chest)
    head_r = rm.add_joint("Head_R", ( 0.25, body_y + 0.28, shoulder_z + 0.34), neck_r)
    t1 = rm.add_joint("Tail_1", (0, body_y + 0.04, rump_z - 0.18), pelvis)
    t2 = rm.add_joint("Tail_2", (0, body_y - 0.10, rump_z - 0.52), t1)

    leg_defs = [
        ("FL", -0.24, shoulder_z + 0.04, chest),
        ("FR",  0.24, shoulder_z + 0.04, chest),
        ("BL", -0.24, rump_z + 0.08, pelvis),
        ("BR",  0.24, rump_z + 0.08, pelvis),
    ]
    leg_jts = {}
    for tag, lx, lz, par in leg_defs:
        up = rm.add_joint(f"Up_{tag}", (lx, body_y - 0.06, lz), par)
        lo = rm.add_joint(f"Lo_{tag}", (lx, 0.31, lz + (0.05 if "F" in tag else -0.06)), up)
        hf = rm.add_joint(f"Hoof_{tag}", (lx, 0.05, lz + 0.04), lo)
        leg_jts[tag] = (up, lo, hf, lx, lz)

    # Massive muscular hound torso + lava flank ribs + volcanic dorsal spine spikes
    g.add_tube([(0, body_y, rump_z - 0.14), (0, body_y + 0.04, -0.04), (0, body_y + 0.10, shoulder_z + 0.08)],
               [0.24, 0.28, 0.36], 22, W, spine, region=R["charred"])
    g.add_sphere((0, body_y + 0.10, shoulder_z + 0.02), 0.36, W, chest, rings=16, segs=24, scale=(1.15, 0.98, 1.05), region=R["hide"])
    g.add_sphere((0, body_y, rump_z), 0.26, W, pelvis, rings=14, segs=20, scale=(1.02, 0.95, 1.15), region=R["hide"])
    for k in range(6):
        zz = rump_z + 0.08 + k * 0.18
        add_horn(g, (0, body_y + 0.26 + (0.06 if k > 3 else 0.0), zz),
                 (0, body_y + 0.42 + (0.08 if k > 3 else 0.0), zz - 0.06),
                 (0, body_y + 0.56 + (0.10 if k > 3 else 0.0), zz - 0.14), 0.052, spine if k < 3 else chest, R["lava"])
        for sx in (-1, 1):
            g.add_tube([(sx * 0.22, body_y + 0.12, zz), (sx * 0.26, body_y - 0.06, zz + 0.03)],
                       [0.024, 0.012], 6, W, spine if k < 3 else chest, region=R["lava"])

    # Build BOTH snarling fanged dragon-hound heads!
    for sx, n_jt, h_jt in ((-1.0, neck_l, head_l), (1.0, neck_r, head_r)):
        nx, ny, nz = sx * 0.19, body_y + 0.16, shoulder_z + 0.08
        hx, hy, hz = sx * 0.25, body_y + 0.28, shoulder_z + 0.34
        g.add_tube([(nx, ny - 0.02, nz - 0.04), (hx, hy - 0.02, hz - 0.04)], [0.15, 0.125], 14, W, n_jt, region=R["hide"])
        g.add_sphere((hx, hy, hz), 0.15, W, h_jt, rings=12, segs=18, scale=(1.02, 0.94, 1.18), region=R["charred"])
        g.add_rounded_box((hx + sx * 0.02, hy - 0.03, hz + 0.18), (0.16, 0.10, 0.22), 0.032, W, h_jt, region=R["hide"])
        g.add_rounded_box((hx + sx * 0.02, hy - 0.095, hz + 0.17), (0.145, 0.045, 0.20), 0.015, W, h_jt, region=R["obsidian"])
        # Glowing molten eyes, horns & tusks
        for ex in (-1, 1):
            g.add_sphere((hx + ex * 0.072, hy + 0.045, hz + 0.12), 0.028, W, h_jt, rings=8, segs=10, region=R["ember"])
            add_horn(g, (hx + ex * 0.09, hy + 0.10, hz - 0.02),
                     (hx + ex * 0.16, hy + 0.22, hz - 0.10),
                     (hx + ex * 0.18, hy + 0.32, hz - 0.18), 0.040, h_jt, R["obsidian"])
            add_horn(g, (hx + ex * 0.06, hy - 0.07, hz + 0.24),
                     (hx + ex * 0.065, hy - 0.02, hz + 0.26),
                     (hx + ex * 0.07, hy + 0.04, hz + 0.27), 0.020, h_jt, R["bone"])

    # Four heavy clawed legs with magma knuckle claws
    for tag, (up, lo, hf, lx, lz) in leg_jts.items():
        knee_z = lz + (0.05 if "F" in tag else -0.06)
        g.add_tube([(lx, body_y - 0.04, lz), (lx, 0.31, knee_z)], [0.125, 0.088], 14, W, up, region=R["hide"])
        g.add_tube([(lx, 0.31, knee_z), (lx, 0.07, lz + 0.04)], [0.084, 0.065], 12, W, lo, region=R["charred"])
        g.add_sphere((lx, 0.055, lz + 0.08), 0.085, W, hf, rings=8, segs=12, scale=(1.05, 0.65, 1.35), region=R["obsidian"])
        for c in (-1, 0, 1):
            g.add_cyl_rel((lx + c * 0.035, 0.045, lz + 0.16), (lx + c * 0.042, 0.025, lz + 0.24), 0.015, 0.003, 5, W, hf, R["lava"])

    # Spiky volcanic tail
    g.add_tube([(0, body_y + 0.04, rump_z - 0.18), (0, body_y - 0.10, rump_z - 0.52)], [0.095, 0.062], 10, W, t1, region=R["hide"])
    g.add_tube([(0, body_y - 0.10, rump_z - 0.52), (0, body_y - 0.22, rump_z - 0.86)], [0.062, 0.016], 10, W, t2, region=R["lava"])

    def ch_idle(t, dur=2.2):
        w = math.tau * t / dur
        s = math.sin(w)
        return {
            "Spine": (s * 0.025, 0, 0), "Chest": (s * 0.02, 0, 0),
            "Neck_L": (-0.04 + s * 0.06, -0.10 + math.sin(w * 0.5) * 0.08, 0),
            "Head_L": (0.04 + s * 0.05, -0.10 + math.sin(w * 0.5) * 0.10, 0),
            "Neck_R": (-0.04 - s * 0.05,  0.10 - math.sin(w * 0.5) * 0.08, 0),
            "Head_R": (0.04 - s * 0.05,  0.10 - math.sin(w * 0.5) * 0.10, 0),
            "Tail_1": (0.08, math.sin(w * 1.4) * 0.22, 0), "Tail_2": (0.05, math.sin(w * 1.4 - 0.6) * 0.24, 0),
        }

    def ch_move(t, dur=0.56):
        w = math.tau * t / dur
        st = 0.68
        return {
            "Pelvis": (math.sin(w * 2) * 0.06, 0, 0), "Spine": (math.cos(w) * 0.11, 0, 0),
            "Neck_L": (math.cos(w) * 0.08, -0.06, 0), "Neck_R": (-math.cos(w) * 0.08, 0.06, 0),
            "Up_FL": (-math.sin(w) * st, 0, 0), "Lo_FL": (max(0.0, math.cos(w)) * 0.90, 0, 0),
            "Up_FR": (-math.sin(w + 0.5) * st, 0, 0), "Lo_FR": (max(0.0, math.cos(w + 0.5)) * 0.90, 0, 0),
            "Up_BL": (math.sin(w + 0.5) * st * 0.85, 0, 0), "Lo_BL": (-max(0.0, -math.cos(w + 0.5)) * 0.80, 0, 0),
            "Up_BR": (math.sin(w + 3.14) * st * 0.85, 0, 0), "Lo_BR": (-max(0.0, -math.cos(w + 3.14)) * 0.80, 0, 0),
            "Tail_1": (-0.12, math.sin(w) * 0.22, 0), "__root_offset__": (0, abs(math.sin(w)) * 0.04, 0),
        }

    def ch_attack(t, dur=0.85):
        p = t / dur
        return sample_keys([
            (0.0, ch_idle(0.0)),
            (0.32, {"Spine": (-0.24, 0, 0), "Neck_L": (-0.36, -0.18, 0), "Neck_R": (-0.30, 0.18, 0),
                    "Up_FL": (-0.95, 0, 0), "Up_FR": (-0.75, 0, 0), "__root_offset__": (0, 0.10, 0)}),
            (0.52, {"Spine": (0.20, 0, 0), "Neck_L": (0.34, 0.08, 0), "Neck_R": (0.30, -0.08, 0),
                    "Head_L": (0.22, 0, 0), "Head_R": (0.22, 0, 0), "Up_FL": (0.28, 0, 0), "Up_FR": (0.22, 0, 0)}),
            (1.0, ch_idle(0.0)),
        ], p)

    def ch_cast(t, dur=1.25):
        lift = math.sin(math.pi * min(1.0, t / dur)) ** 0.8
        return {
            "Spine": (-0.20 * lift, 0, 0), "Neck_L": (-0.42 * lift, -0.22 * lift, 0), "Neck_R": (-0.42 * lift, 0.22 * lift, 0),
            "Head_L": (-0.25 * lift, 0, 0), "Head_R": (-0.25 * lift, 0, 0),
            "__root_offset__": (0, 0.07 * lift, 0),
        }

    def ch_dead(t, dur=1.05):
        e = 1 - (1 - min(1.0, t / (dur * 0.72))) ** 3
        return {
            "Pelvis": (0, 0, 1.25 * e), "Spine": (0, 0, 0.14 * e),
            "Neck_L": (0.3 * e, 0.2 * e, 0.2 * e), "Neck_R": (0.25 * e, -0.15 * e, 0.2 * e),
            "__root_offset__": (0.14 * e, -0.22 * e, 0),
        }

    rm.add_clip("Idle", 2.2, 20, ch_idle)
    rm.add_clip("Move", 0.56, 24, ch_move)
    rm.add_clip("Attack", 0.85, 24, ch_attack)
    rm.add_clip("Cast", 1.25, 24, ch_cast)
    rm.add_clip("Dead", 1.05, 24, ch_dead)
    for cn in ("Idle", "Move", "Attack", "Cast", "Dead"):
        ground_clamp_clip(rm, cn, 0.015)
    return rm


def build_boss_warlord():
    """Crimson Iron Warlord Boss (unit.base.boss_warlord)."""
    rm = RiggedModel("boss_warlord")
    at = base_atlas(7105, {
        "steel": (86, 82, 92), "gold": (224, 152, 54), "cloth": (152, 24, 28), "cape": (124, 18, 22), "skin": (126, 94, 82)
    }, {
        "crimson_steel": (make_steel, {"tint": (136, 36, 38), "grime": 0.14, "rivets": True}, 0.86, 0.30),
        "eye_red": (make_gold, {"tint": (255, 68, 44), "pattern": False}, 0.10, 0.12),
    })
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.08, shoulder_y=1.74, leg_x=0.19, arm_x=0.44, scale_muscle=1.22)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["dark_iron"], R["crimson_steel"], R["gold"], R["cloth"], R["chainmail"], R["leather"],
              waist_r=(0.28, 0.20), chest_r=(0.36, 0.24), pecs=0.05)
    add_tabard(g, rm, spec, R["cloth"], length=0.88, width=0.32)
    add_cape(g, rm, spec, R["cape"], length=1.54)
    # Skull buckle belt
    g.add_sphere((0, spec.hip_y + 0.04, 0.22), 0.095, W, rm.j("Hips"), rings=10, segs=14, scale=(1.1, 1.0, 0.55), region=R["bone"])
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["dark_iron"], R["crimson_steel"], R["leather"], R["gold"], style="plate", s=1.18)
        add_armored_arm(g, rm, st, spec, R["dark_iron"], R["chainmail"], R["crimson_steel"], R["cloth"], style="plate", s=1.20)
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["dark_iron"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, gauntlet=True, reg_metal=R["dark_iron"])
    add_pauldron_spikes(g, rm, spec, R, R["crimson_steel"], R["gold"], R["bone"], size=1.55, count=5)

    # Horned Iron Dreadhelm with glowing crimson eyes
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["dark_iron"], R["gold"], horned=True, visor=True, plume_reg=R["cloth"])
    bh, hy = rm.j("Head"), spec.head_y
    for sx in (-1, 1):
        g.add_sphere((sx * 0.056, hy + 0.025, 0.132), 0.022, W, bh, rings=8, segs=10, region=R["eye_red"])
        add_horn(g, (sx * 0.14, hy + 0.07, 0.0), (sx * 0.30, hy + 0.20, 0.05), (sx * 0.34, hy + 0.40, 0.14), 0.052, bh, R["bone"])

    # Giant jagged crimson-iron warcleaver in Hand_R
    b_r = rm.j("Hand_R")
    with g.push(rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0)):
        g.add_tube([(0, 0, -0.45), (0, 0, 1.12)], [0.036, 0.038], 12, W, b_r, region=R["wood"])
        g.add_sphere((0, 0, -0.48), 0.062, W, b_r, rings=8, segs=10, region=R["gold"])
        blade = [(-0.04, 0.50), (0.34, 0.56), (0.56, 0.96), (0.28, 1.24), (-0.04, 1.08)]
        # Extrude blade in (X, Z) plane by rotating +X/-X around Y? Use mat_rot_x(pi/2): (x, y) -> (x, 0, y)
        g.add_extruded(blade, 0.026, 0.012, W, b_r, region=R["crimson_steel"], transform=mat_rot_x(math.pi * 0.5))
        g.add_extruded([(-0.04, 0.64), (-0.30, 0.80), (-0.22, 0.94), (-0.04, 0.90)], 0.020, 0.010, W, b_r,
                       region=R["dark_iron"], transform=mat_rot_x(math.pi * 0.5))

    # Spiked warshield on Hand_L
    add_shield(g, rm, "Hand_L", R["crimson_steel"], R["gold"], R["bone"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.28)
    finalize_clips(rm, "ogre", (2.4, 0.92, 1.10, 1.32, 1.20))
    return rm


def build_scarlet_commander():
    """Scarlet Crusade High Commander Boss (unit.boss.scarlet_commander)."""
    rm = RiggedModel("scarlet_commander")
    at = base_atlas(7106, {
        "steel": (236, 232, 224), "gold": (252, 208, 86), "cloth": (184, 24, 30), "cape": (164, 18, 24), "skin": (224, 186, 152)
    }, {
        "holy_gold": (make_gold, {"tint": (255, 228, 118), "pattern": False}, 0.20, 0.14),
        "scarlet_field": (make_cloth, {"base": (172, 18, 24), "border_gold": (250, 208, 86)}, 0.12, 0.56),
    })
    rm.albedo_pil, rm.mr_pil = at.build_images()
    R = at.regions
    rm._reg = R

    spec = RigSpec(hip_y=1.08, shoulder_y=1.74, leg_x=0.18, arm_x=0.42, scale_muscle=1.18)
    create_biped_rig(rm, spec, cape=True)
    g = rm.geo

    add_torso(g, rm, spec, R["steel"], R["gold"], R["gold"], R["scarlet_field"], R["chainmail"], R["leather"],
              waist_r=(0.25, 0.18), chest_r=(0.34, 0.22), pecs=0.04)
    add_tabard(g, rm, spec, R["scarlet_field"], length=0.90, width=0.30)
    add_cape(g, rm, spec, R["cape"], length=1.56)
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["steel"], R["scarlet_field"], R["leather"], R["gold"], style="hero", s=1.14)
        add_armored_arm(g, rm, st, spec, R["steel"], R["chainmail"], R["gold"], R["scarlet_field"], style="hero", s=1.16)
        add_hand(g, rm, f"Hand_{st}", R["skin"], R["gold"], rm.j(f"Hand_{st}"), -1 if st == "L" else 1, gauntlet=True, reg_metal=R["gold"])

    # Radiant winged crusade pauldrons
    add_pauldron_spikes(g, rm, spec, R, R["gold"], R["steel"], R["holy_gold"], size=1.48, count=4)
    for sx in (-1, 1):
        b_arm = rm.j("Arm_L" if sx < 0 else "Arm_R")
        for f in range(4):
            y0 = spec.shoulder_y + 0.16 + f * 0.055
            g.add_tube([(sx * (spec.arm_x + 0.04), y0, -0.04),
                        (sx * (spec.arm_x + 0.24 + f * 0.04), y0 + 0.14, -0.14)],
                       [0.032, 0.008], 8, W, b_arm, region=R["gold"])

    # High Winged Crusade Crown Helm + radiant halo behind helm
    add_skull_head(rm, spec, R["skin"], R["skin"])
    add_helmet_crown(rm, spec, R, R["gold"], R["steel"], horned=False, visor=True, plume_reg=R["cloth"])
    bh, hy = rm.j("Head"), spec.head_y
    for sx in (-1, 1):
        g.add_sphere((sx * 0.052, hy + 0.025, 0.128), 0.020, W, bh, rings=8, segs=10, region=R["holy_gold"])
        for k in range(3):
            g.add_tube([(sx * 0.13, hy + 0.08 + k * 0.04, 0.0), (sx * (0.28 + k * 0.04), hy + 0.24 + k * 0.06, -0.12)],
                       [0.024, 0.006], 8, W, bh, region=R["gold"])
    g.add_torus((0, hy + 0.10, -0.14), 0.26, 0.018, (0, 0, 1), W, bh, segs_R=28, segs_r=8, region=R["holy_gold"])

    # Radiant Scarlet Crusade Greatsword in Hand_R + Towering Scarlet Sunburst Kite Shield on Hand_L
    add_sword(g, rm.joint_frame("Hand_R") @ mat_translate(0, -0.06, 0), R["steel"], R["gold"], R["cloth"], rm.j("Hand_R"), length=1.36, half_w=0.068, ornate=True)
    add_shield(g, rm, "Hand_L", R["scarlet_field"], R["gold"], R["holy_gold"], rm.j("Hand_L"), rm.j("Forearm_L"), size=1.34)
    finalize_clips(rm, "hero", (2.4, 0.90, 1.05, 1.30, 1.18))
    return rm


# ===========================================================================
# GROUP B: 15 Bespoke Weapons, Shield & Off-Hand Focus Models
# ===========================================================================

def build_weapon_model(key: str) -> RiggedModel:
    seed_map = {
        "sulfuras_weapon": 7201, "shadowmourne_weapon": 7202, "fel_greataxe": 7203,
        "dragonwrath_staff": 7204, "valanyr_mace": 7205, "cthun_eye_staff": 7206,
        "flamestrike_blade": 7207, "dreadnaught_shield": 7208, "shadow_dagger": 7209,
        "cobra_fang_dagger": 7210, "heavy_crossbow": 7211, "halberd_polearm": 7212,
        "arcane_wand": 7213, "offhand_tome": 7214, "offhand_orb": 7215,
    }
    rm = RiggedModel(key)
    atlas = _weapon_atlas(seed_map[key])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    b = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo

    if key == "sulfuras_weapon":
        # Sulfuras, Hand of Ragnaros: massive fiery obsidian & molten gold spiked warhammer
        _add_handle(g, b, R, -0.88, 0.56, 0.038, "dark_steel", "gold")
        g.add_rounded_box((0, 0.78, 0), (0.72, 0.44, 0.44), 0.06, W, b, region=R["dark_steel"])
        # Ornate gold collar frames & blazing lava eye core on both faces
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.37, 0.78, 0), (0.075, 0.48, 0.48), 0.025, W, b, region=R["gold"])
            # Flaming perimeter spikes on hammer faces
            for a in np.linspace(0, math.tau, 8)[:-1]:
                sy, sz = math.cos(a) * 0.16, math.sin(a) * 0.16
                g.add_cyl_rel((sx * 0.40, 0.78 + sy, sz), (sx * 0.56, 0.78 + sy * 1.25, sz * 1.25),
                              0.038, 0.005, 8, W, b, R["gem_fire"])
        for sz in (-1, 1):
            g.add_sphere((0, 0.78, sz * 0.22), 0.15, W, b, rings=12, segs=16, scale=(1.1, 1.0, 0.42), region=R["gem_fire"])
            g.add_sphere((0, 0.78, sz * 0.25), 0.085, W, b, rings=10, segs=14, scale=(0.95, 0.95, 0.38), region=R["gem_ember"])
            g.add_torus((0, 0.78, sz * 0.23), 0.165, 0.026, (0, 0, 1), W, b, segs_R=20, segs_r=8, region=R["gold"])
        # Top crown spike
        g.add_cyl_rel((0, 1.00, 0), (0, 1.28, 0), 0.09, 0.008, 10, W, b, R["gold"])

    elif key == "shadowmourne_weapon":
        # Shadowmourne: massive double-bitted dark-steel runic greataxe with violet-frost soul core
        _add_handle(g, b, R, -0.90, 1.02, 0.036, "dark_steel", "steel")
        # Twin sweeping horned axe blades in XY plane
        for sx in (-1, 1):
            pts = [(sx * 0.05, 0.62), (sx * 0.34, 0.80), (sx * 0.58, 0.72), (sx * 0.46, 0.46),
                   (sx * 0.62, 0.18), (sx * 0.36, 0.08), (sx * 0.08, 0.24)]
            if sx < 0:
                pts = list(reversed(pts))
            g.add_extruded(pts, 0.024, 0.012, W, b, region=R["dark_steel"])
            # Glowing frost-violet edge trim accents
            g.add_tube([(sx * 0.44, 0.72, 0), (sx * 0.42, 0.46, 0), (sx * 0.48, 0.20, 0)],
                       [0.016, 0.022, 0.016], 8, W, b, region=R["gem_cyan"])
        # Central soul-shard cage & skull centerpiece
        g.add_sphere((0, 0.46, 0), 0.125, W, b, rings=12, segs=18, scale=(1.0, 1.25, 0.78), region=R["gem_void"])
        g.add_torus((0, 0.46, 0), 0.155, 0.024, (0, 0, 1), W, b, segs_R=20, segs_r=8, region=R["steel"])
        g.add_cyl_rel((0, 0.72, 0), (0, 1.26, 0), 0.068, 0.006, 10, W, b, R["steel"])

    elif key == "fel_greataxe":
        # Demonic Fel Greataxe: jagged emerald-fel obsidian war cleaver
        _add_handle(g, b, R, -0.88, 0.96, 0.036, "leather", "dark_steel")
        blade = [(0.05, 0.68), (0.38, 0.84), (0.64, 0.66), (0.50, 0.46), (0.68, 0.22), (0.40, 0.04), (0.05, 0.20)]
        g.add_extruded(blade, 0.026, 0.012, W, b, region=R["dark_steel"])
        back = [(-0.05, 0.62), (-0.42, 0.68), (-0.34, 0.48), (-0.46, 0.30), (-0.05, 0.26)]
        g.add_extruded(list(reversed(back)), 0.022, 0.010, W, b, region=R["dark_steel"])
        # Blazing fel-emerald shards embedded along axe spine
        for yy, rr in ((0.28, 0.055), (0.48, 0.075), (0.68, 0.050)):
            g.add_sphere((0.18, yy, 0), rr, W, b, rings=10, segs=12, scale=(1.3, 1.1, 0.65), region=R["gem_fel"])
        g.add_cyl_rel((0, 0.72, 0), (0.04, 1.22, 0), 0.065, 0.006, 8, W, b, R["gem_fel"])

    elif key == "dragonwrath_staff":
        # Dragonwrath, Tarecgosa's Rest: silver-blue dragonflight staff with winged sapphire orb
        _add_handle(g, b, R, -0.95, 0.88, 0.030, "dark_steel", "gold")
        # Spiraling silver-gold runes around upper shaft
        pts = [(math.cos(t * 9.0) * 0.048, 0.10 + t * 0.75, math.sin(t * 9.0) * 0.048) for t in np.linspace(0, 1, 24)]
        g.add_tube(pts, [0.010] * 24, 8, W, b, region=R["gold"])
        # Sculpted dragon wings cradling arcane sapphire orb at crown
        for sx in (-1, 1):
            g.add_tube([(sx * 0.04, 0.84, 0), (sx * 0.26, 1.00, 0.02), (sx * 0.34, 1.24, -0.02), (sx * 0.22, 1.40, 0)],
                       [0.032, 0.036, 0.024, 0.008], 10, W, b, region=R["steel"])
            for k in range(4):
                yy = 0.96 + k * 0.08
                g.add_tube([(sx * (0.16 + k * 0.04), yy, 0), (sx * (0.34 + k * 0.03), yy + 0.06, -0.05)],
                           [0.020, 0.005], 6, W, b, region=R["gem_cyan"])
        g.add_sphere((0, 1.14, 0), 0.135, W, b, rings=14, segs=20, region=R["gem_cyan"])
        g.add_torus((0, 1.14, 0), 0.19, 0.016, (0.35, 0.2, 0.9), W, b, segs_R=24, segs_r=6, region=R["gold"])

    elif key == "valanyr_mace":
        # Val'anyr, Hammer of Ancient Kings: titan-forged gilded crystal 1H hammer
        _add_handle(g, b, R, -0.58, 0.26, 0.032, "leather", "gold")
        g.add_rounded_box((0, 0.44, 0), (0.42, 0.30, 0.30), 0.05, W, b, region=R["gold"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.22, 0.44, 0), 0.11, W, b, rings=10, segs=14, scale=(0.45, 1.0, 1.0), region=R["gem_cyan"])
        # Floating titan rune rings orbiting hammer head
        g.add_torus((0, 0.44, 0), 0.29, 0.018, (0, 1, 0), W, b, segs_R=26, segs_r=8, region=R["gem_ember"])
        g.add_torus((0, 0.44, 0), 0.25, 0.014, (0.5, 0.3, 0.8), W, b, segs_R=24, segs_r=6, region=R["gem_cyan"])
        g.add_cyl_rel((0, 0.58, 0), (0, 0.82, 0), 0.055, 0.006, 8, W, b, R["gem_ember"])

    elif key == "cthun_eye_staff":
        # Eye of C'Thun Staff: Old God chitinous tentacle staff clutching pulsing golden-violet eye
        # Gnarled organic shaft
        shaft_pts = [(0.03 * math.sin(t * 4.5), -0.95 + t * 1.85, 0.025 * math.cos(t * 3.5)) for t in np.linspace(0, 1, 20)]
        shaft_r = [0.026 + 0.012 * t for t in np.linspace(0, 1, 20)]
        g.add_tube(shaft_pts, shaft_r, 12, W, b, region=R["chitin"])
        # Four curved Old God tentacles gripping the giant eyeball at top
        for k in range(4):
            a = k * math.pi * 0.5 + 0.35
            cx, cz = math.cos(a), math.sin(a)
            tpts = [(cx * 0.04, 0.84, cz * 0.04), (cx * 0.22, 1.04, cz * 0.22),
                    (cx * 0.20, 1.24, cz * 0.20), (cx * 0.09, 1.38, cz * 0.09)]
            g.add_tube(tpts, [0.036, 0.030, 0.022, 0.008], 10, W, b, region=R["chitin"])
        # Central eyeball + slit pupil
        g.add_sphere((0, 1.14, 0), 0.155, W, b, rings=16, segs=24, region=R["parchment"])
        for sz in (-1, 1):
            g.add_sphere((0, 1.14, sz * 0.13), 0.085, W, b, rings=10, segs=14, scale=(0.55, 1.15, 0.38), region=R["gem_void"])
            g.add_sphere((0, 1.14, sz * 0.148), 0.042, W, b, rings=8, segs=10, scale=(0.45, 1.30, 0.30), region=R["gem_ember"])

    elif key == "flamestrike_blade":
        # Kael'thas Flamestrike Greatsword: golden phoenix-winged solar greatsword
        _add_handle(g, b, R, -0.76, -0.20, 0.034, "cloth_red", "gold")
        # Sculpted swept phoenix-wing crossguard
        for sx in (-1, 1):
            g.add_tube([(0, -0.16, 0), (sx * 0.24, -0.10, 0), (sx * 0.42, 0.04, 0), (sx * 0.34, 0.16, 0)],
                       [0.042, 0.044, 0.032, 0.008], 10, W, b, region=R["gold"])
        g.add_sphere((0, -0.15, 0), 0.075, W, b, rings=10, segs=14, region=R["gem_fire"])
        # Blazing curved solar-flame greatsword blade
        secs = []
        for i in range(28):
            t = i / 27.0
            y = -0.08 + t * 1.50
            w = 0.13 * (1.0 - 0.85 * (t ** 4)) * (1.0 + 0.16 * math.sin(t * 22.0))
            th = 0.024 * (1.0 - 0.5 * t)
            secs.append([(w, y, 0), (w * 0.5, y, th), (-w * 0.5, y, th), (-w, y, 0),
                         (-w * 0.5, y, -th), (w * 0.5, y, -th)])
        g.add_loft(secs, W, b, region=R["gem_fire"])
        # Golden filigree spine along blade center
        g.add_rounded_box((0, 0.45, 0), (0.036, 0.96, 0.036), 0.010, W, b, region=R["gold"])

    elif key == "dreadnaught_shield":
        # Dreadnaught Tower Shield ("Face of Death") built directly in Hand_L local frame:
        #   center (-0.115, 0.15, 0), face normal pointing -X, height along Y, width along Z!
        cx, cy = -0.115, 0.16
        # Heavy bevelled hexagonal obsidian tower shield body
        outline_zy = [
            (0.0, 0.52), (0.24, 0.46), (0.32, 0.30), (0.31, -0.08),
            (0.22, -0.34), (0.0, -0.50),
            (-0.22, -0.34), (-0.31, -0.08), (-0.32, 0.30), (-0.24, 0.46),
        ]
        # Build slab in (Z, Y) extruded along X using mat_rot_y(pi/2): (x, y, z) -> (z, y, -x)
        # Wait: let's transform (z_2d, y_2d, depth_z) cleanly so it sits at x=cx facing -X:
        # mat_translate(cx, cy, 0) @ mat_rot_y(-pi/2): (u, v, w) -> (cx - w, cy + v, u)
        tf_shield = mat_translate(cx, cy, 0.0) @ mat_rot_y(-math.pi * 0.5)
        g.add_extruded(outline_zy, 0.036, 0.014, W, b, region=R["dark_steel"], transform=tf_shield)
        # Steel trim border frame + corner spikes
        for i in range(len(outline_zy)):
            z0, y0 = outline_zy[i]
            z1, y1 = outline_zy[(i + 1) % len(outline_zy)]
            g.add_tube([(cx - 0.042, cy + y0, z0), (cx - 0.042, cy + y1, z1)], [0.026, 0.026], 8, W, b, region=R["steel"])
        for sz in (-1, 1):
            g.add_cyl_rel((cx - 0.04, cy + 0.44, sz * 0.24), (cx - 0.14, cy + 0.56, sz * 0.34), 0.032, 0.005, 8, W, b, R["steel"])
            g.add_cyl_rel((cx - 0.04, cy - 0.32, sz * 0.22), (cx - 0.12, cy - 0.42, sz * 0.28), 0.026, 0.005, 8, W, b, R["steel"])
        # Embossed Dreadnaught skull visage on outer face (-X) with glowing frost-violet eyes!
        g.add_sphere((cx - 0.068, cy + 0.06, 0.0), 0.155, W, b, rings=12, segs=18, scale=(0.48, 1.15, 0.92), region=R["bone"])
        g.add_rounded_box((cx - 0.070, cy - 0.08, 0.0), (0.06, 0.11, 0.14), 0.018, W, b, region=R["bone"])
        for sz in (-1, 1):
            g.add_sphere((cx - 0.115, cy + 0.10, sz * 0.065), 0.032, W, b, rings=8, segs=10, region=R["gem_cyan"])
            g.add_tube([(cx - 0.06, cy + 0.16, sz * 0.10), (cx - 0.11, cy + 0.28, sz * 0.22), (cx - 0.14, cy + 0.38, sz * 0.24)],
                       [0.028, 0.020, 0.005], 8, W, b, region=R["gold"])
        # Inner arm strap handle (+X side)
        g.add_torus((cx + 0.035, cy, 0.0), 0.08, 0.015, (0, 1, 0), W, b, segs_R=12, segs_r=6, region=R["leather"])

    elif key == "shadow_dagger":
        # Curved Serrated Assassin Shadow Dagger (compact 1H dagger scale along +Y)
        _add_handle(g, b, R, -0.34, -0.05, 0.026, "leather", "dark_steel")
        g.add_rounded_box((0, -0.02, 0), (0.24, 0.045, 0.055), 0.015, W, b, region=R["dark_steel"])
        g.add_sphere((0, -0.02, 0.028), 0.028, W, b, rings=8, segs=10, region=R["gem_void"])
        secs = []
        for i in range(20):
            t = i / 19.0
            y = 0.0 + t * 0.72
            x = 0.065 * math.sin(t * math.pi * 0.95)
            w = 0.068 * (1.0 - 0.92 * (t ** 2.2)) * (1.0 + 0.14 * math.sin(t * 24.0))
            th = 0.014 * (1.0 - 0.6 * t)
            secs.append([(x + w, y, 0), (x + w * 0.35, y, th), (x - w * 0.35, y, th),
                         (x - w, y, 0), (x - w * 0.35, y, -th), (x + w * 0.35, y, -th)])
        g.add_loft(secs, W, b, region=R["dark_steel"])
        g.add_tube([(0.02, 0.06, 0.014), (0.05, 0.32, 0.012), (0.03, 0.56, 0.008)], [0.010, 0.009, 0.004], 6, W, b, region=R["gem_void"])

    elif key == "cobra_fang_dagger":
        # Lady Vashj's Cobra Fang: curved venomous sea-serpent dagger with emerald poison edge
        _add_handle(g, b, R, -0.34, -0.04, 0.026, "chitin", "gold")
        # Twin coiled serpent fangs as crossguard
        for sx in (-1, 1):
            g.add_tube([(0, -0.02, 0), (sx * 0.12, 0.02, 0), (sx * 0.18, 0.10, 0)], [0.022, 0.016, 0.004], 8, W, b, region=R["gold"])
        secs = []
        for i in range(22):
            t = i / 21.0
            y = 0.0 + t * 0.78
            x = 0.095 * math.sin(t * math.pi * 1.15)
            w = 0.062 * (1.0 - 0.94 * (t ** 2.0))
            th = 0.015 * (1.0 - 0.6 * t)
            secs.append([(x + w, y, 0), (x, y, th), (x - w, y, 0), (x, y, -th)])
        g.add_loft(secs, W, b, region=R["gem_fel"])
        g.add_sphere((0, -0.02, 0.025), 0.032, W, b, rings=8, segs=10, region=R["gem_fel"])

    elif key == "heavy_crossbow":
        # Heavy Steel-and-Oak Crossbow built along +Y (standaloneYToZ maps +Y -> +Z aim direction!)
        # Stock along Y from -0.42 (butt) to +0.62 (front stirrup)
        g.add_rounded_box((0, -0.22, -0.02), (0.085, 0.42, 0.11), 0.022, W, b, region=R["wood"])
        g.add_rounded_box((0, 0.24, 0.0), (0.095, 0.62, 0.085), 0.018, W, b, region=R["wood"])
        # Steel flight groove & trigger guard
        g.add_rounded_box((0, 0.26, 0.046), (0.042, 0.56, 0.018), 0.005, W, b, region=R["dark_steel"])
        g.add_torus((0, -0.08, -0.07), 0.048, 0.010, (1, 0, 0), W, b, segs_R=12, segs_r=5, region=R["gold"])
        # Horizontal sweeping twin steel prod bow arms along +-X at y=0.46
        for sx in (-1, 1):
            pts, rads = [], []
            for i in range(16):
                t = i / 15.0
                xx = sx * (0.05 + t * 0.62)
                yy = 0.48 - 0.24 * (t ** 1.6)
                pts.append((xx, yy, 0.03))
                rads.append(0.032 * (1.0 - 0.55 * t))
            g.add_tube(pts, rads, 10, W, b, region=R["steel"])
            g.add_sphere((sx * 0.67, 0.24, 0.03), 0.028, W, b, rings=6, segs=8, region=R["gold"])
        # Taut bowstring pulled back to nut
        g.add_tube([(-0.66, 0.24, 0.04), (0.0, 0.02, 0.05), (0.66, 0.24, 0.04)], [0.006, 0.006, 0.006], 6, W, b, region=R["parchment"])
        # Front iron foot stirrup
        g.add_torus((0, 0.60, 0.02), 0.085, 0.014, (0, 0, 1), W, b, segs_R=14, segs_r=6, region=R["dark_steel"])
        # Loaded steel crossbow bolt with glowing tip
        g.add_tube([(0, 0.04, 0.062), (0, 0.68, 0.062)], [0.010, 0.010], 8, W, b, region=R["wood"])
        g.add_cyl_rel((0, 0.66, 0.062), (0, 0.80, 0.062), 0.024, 0.003, 6, W, b, R["gem_cyan"])

    elif key == "halberd_polearm":
        # Gilded War Halberd (2H polearm along +Y)
        _add_handle(g, b, R, -1.05, 1.05, 0.028, "wood", "gold")
        # Long spear top pike
        g.add_cyl_rel((0, 1.02, 0), (0, 1.62, 0), 0.046, 0.004, 8, W, b, R["steel"])
        # Sweeping crescent axe blade on +X
        axe = [(0.03, 1.08), (0.34, 1.16), (0.44, 0.86), (0.32, 0.58), (0.03, 0.68)]
        g.add_extruded(axe, 0.018, 0.008, W, b, region=R["steel"])
        # Armor-piercing back beak on -X
        beak = [(-0.03, 0.96), (-0.34, 0.92), (-0.28, 0.82), (-0.03, 0.78)]
        g.add_extruded(list(reversed(beak)), 0.016, 0.007, W, b, region=R["dark_steel"])
        g.add_torus((0, 1.02, 0), 0.052, 0.018, (0, 1, 0), W, b, segs_R=14, segs_r=6, region=R["gold"])

    elif key == "arcane_wand":
        # Compact Runic Arcane Wand (along +Y, length ~0.68)
        _add_handle(g, b, R, -0.22, 0.02, 0.020, "leather", "gold")
        pts = [(math.cos(t * 8.0) * 0.014 * t, 0.02 + t * 0.46, math.sin(t * 8.0) * 0.014 * t) for t in np.linspace(0, 1, 18)]
        g.add_tube(pts, [0.018 * (1.0 - 0.5 * t) for t in np.linspace(0, 1, 18)], 10, W, b, region=R["gold"])
        g.add_sphere((0, 0.52, 0), 0.055, W, b, rings=10, segs=14, region=R["gem_cyan"])
        g.add_torus((0, 0.52, 0), 0.088, 0.010, (0.3, 0.4, 0.8), W, b, segs_R=18, segs_r=6, region=R["gem_void"])

    elif key == "offhand_tome":
        # Gilded Arcane Grimoire Spellbook (centered near origin, held in Hand_L)
        g.add_rounded_box((0, 0, 0), (0.10, 0.34, 0.26), 0.016, W, b, region=R["cloth_blue"])
        # Cream parchment page block inside cover
        g.add_rounded_box((0.005, 0, 0.012), (0.072, 0.30, 0.23), 0.006, W, b, region=R["parchment"])
        # Ornate gold spine ribs & corner clasps
        for yy in (-0.11, 0.0, 0.11):
            g.add_rounded_box((-0.052, yy, -0.12), (0.022, 0.028, 0.045), 0.005, W, b, region=R["gold"])
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.052, 0, 0), (0.012, 0.14, 0.11), 0.006, W, b, region=R["gold"])
            g.add_sphere((sx * 0.060, 0, 0), 0.040, W, b, rings=10, segs=12, scale=(0.4, 1.0, 1.0), region=R["gem_cyan"])
        # Floating golden rune halo above tome
        g.add_torus((0, 0.24, 0), 0.095, 0.010, (0, 1, 0), W, b, segs_R=20, segs_r=6, region=R["gem_ember"])

    elif key == "offhand_orb":
        # Brass-Caged Levitating Arcane Crystal Orb (held in Hand_L)
        g.add_sphere((0, 0.04, 0), 0.145, W, b, rings=16, segs=22, region=R["gem_void"])
        g.add_sphere((0, 0.04, 0), 0.088, W, b, rings=10, segs=14, region=R["gem_cyan"])
        # Three intersecting golden astrolabe rings
        g.add_torus((0, 0.04, 0), 0.195, 0.016, (0, 1, 0), W, b, segs_R=24, segs_r=6, region=R["gold"])
        g.add_torus((0, 0.04, 0), 0.185, 0.014, (1, 0.2, 0), W, b, segs_R=24, segs_r=6, region=R["gold"])
        g.add_torus((0, 0.04, 0), 0.178, 0.012, (0, 0.3, 1), W, b, segs_R=24, segs_r=6, region=R["steel"])
        # Handle cradle underneath
        g.add_revolve([(0, -0.22), (0.028, -0.22), (0.036, -0.14), (0.085, -0.10), (0, -0.10)], 14, W, b, region=R["gold"])

    _add_rigid_weapon_clips(rm)
    return rm


# ===========================================================================
# GROUP C: 5 Bespoke 3D Projectile GLBs (oriented along +Z forward)
# ===========================================================================

def build_projectile_model(key: str) -> RiggedModel:
    seed_map = {"proj_arrow": 7301, "proj_frost_bolt": 7302, "proj_fireball": 7303, "proj_shadow_orb": 7304, "orb": 7305}
    rm = RiggedModel(key)
    atlas = _weapon_atlas(seed_map[key])
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    b = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo

    if key == "proj_arrow":
        # Feathered steel-tipped war arrow along +Z (-0.55..+0.55)
        g.add_tube([(0, 0, -0.52), (0, 0, 0.34)], [0.018, 0.018], 10, W, b, region=R["wood"])
        # Broadhead arrowhead at +Z
        g.add_cyl_rel((0, 0, 0.32), (0, 0, 0.58), 0.058, 0.004, 6, W, b, R["steel"])
        g.add_torus((0, 0, 0.32), 0.024, 0.008, (0, 0, 1), W, b, segs_R=10, segs_r=5, region=R["gold"])
        # 3 crimson-gold fletching vanes at -Z tail
        for k in range(3):
            a = k * math.tau / 3.0
            with g.push(mat_rot_z(a)):
                vane = [(-0.52, 0.018), (-0.30, 0.018), (-0.36, 0.095), (-0.54, 0.085)]
                # Map 2D (z, y) -> 3D via mat_rot_y(-pi/2) -> (0, y, -z) Wait: rotate around Y by +pi/2 maps x->-z, z->x
                g.add_extruded([(-z, y) for z, y in vane], 0.008, 0.003, W, b, region=R["cloth_red"], transform=mat_rot_y(math.pi * 0.5))

    elif key == "proj_frost_bolt":
        # Jagged crystalline ice lance along +Z
        g.add_cyl_rel((0, 0, -0.18), (0, 0, 0.62), 0.14, 0.006, 6, W, b, R["gem_cyan"])
        g.add_cyl_rel((0, 0, -0.18), (0, 0, -0.58), 0.14, 0.012, 6, W, b, R["steel"])
        for k in range(4):
            a = k * math.pi * 0.5 + 0.4
            dx, dy = math.cos(a) * 0.14, math.sin(a) * 0.14
            g.add_cyl_rel((dx * 0.5, dy * 0.5, -0.05), (dx * 1.45, dy * 1.45, -0.45), 0.055, 0.005, 5, W, b, R["gem_cyan"])
        g.add_torus((0, 0, -0.08), 0.20, 0.018, (0, 0, 1), W, b, segs_R=18, segs_r=6, region=R["gem_cyan"])

    elif key == "proj_fireball":
        # Blazing meteoric fireball with trailing flame spikes along -Z
        g.add_sphere((0, 0, 0.08), 0.24, W, b, rings=14, segs=20, scale=(1.0, 1.0, 1.15), region=R["gem_ember"])
        g.add_sphere((0, 0, 0.06), 0.28, W, b, rings=12, segs=18, scale=(1.02, 1.02, 1.08), region=R["gem_fire"])
        for k in range(8):
            a = k * math.tau / 8.0
            r = 0.18 if k % 2 == 0 else 0.12
            g.add_cyl_rel((math.cos(a) * r, math.sin(a) * r, 0.02),
                          (math.cos(a) * r * 0.75, math.sin(a) * r * 0.75, -0.58 - (k % 2) * 0.18),
                          0.095, 0.008, 6, W, b, R["gem_fire"])

    elif key == "proj_shadow_orb":
        # Swirling dark-violet shadow orb with orbiting rune rings & shadow tendrils
        g.add_sphere((0, 0, 0.02), 0.22, W, b, rings=14, segs=20, region=R["gem_void"])
        g.add_torus((0, 0, 0.02), 0.30, 0.022, (0.2, 0.9, 0.3), W, b, segs_R=22, segs_r=6, region=R["dark_steel"])
        g.add_torus((0, 0, 0.02), 0.28, 0.018, (0.9, -0.2, 0.3), W, b, segs_R=22, segs_r=6, region=R["gem_void"])
        for k in range(6):
            a = k * math.tau / 6.0
            g.add_cyl_rel((math.cos(a) * 0.16, math.sin(a) * 0.16, -0.04),
                          (math.cos(a + 0.5) * 0.12, math.sin(a + 0.5) * 0.12, -0.56),
                          0.068, 0.006, 6, W, b, R["gem_void"])

    elif key == "orb":
        # Default radiant arcane orb fallback ("orb")
        g.add_sphere((0, 0, 0), 0.22, W, b, rings=14, segs=20, region=R["gem_cyan"])
        g.add_torus((0, 0, 0), 0.30, 0.020, (0, 1, 0), W, b, segs_R=22, segs_r=6, region=R["gold"])
        g.add_torus((0, 0, 0), 0.27, 0.016, (1, 0, 0), W, b, segs_R=22, segs_r=6, region=R["gem_ember"])

    rm.add_clip("Idle", 1.0, 12, lambda t: {"Root": (0.0, 0.0, math.tau * t)})
    rm.add_clip("Move", 1.0, 12, lambda t: {"Root": (0.0, 0.0, math.tau * t)})
    rm.add_clip("Attack", 0.5, 10, lambda t: {"Root": (0.0, 0.0, math.tau * t * 2.0)})
    rm.add_clip("Cast", 0.5, 10, lambda t: {"Root": (0.0, 0.0, math.tau * t * 2.0)})
    rm.add_clip("Dead", 0.5, 8, lambda t: {"Root": (0.0, 0.0, 0.0)})
    return rm


# ===========================================================================
# Portrait / Unit Icon rendering for new creatures
# ===========================================================================

def render_creature_portrait_and_icon(lm: LoadedGLB, kind: str, bg_inner, border_col):
    """Render crisp 512/256 HD portrait and 256/128 beveled unit icon directly from the GLB."""
    # Bust/full-head framed portrait
    pos, nrm = lm.pose("Idle", 0.15)
    y_min, y_max = float(pos[:, 1].min()), float(pos[:, 1].max())
    span = max(0.5, y_max - y_min)
    # Focus on upper chest + head (top 55% of height)
    center_y = y_min + span * 0.66
    scale_px = 512.0 / max(0.85, span * 0.82)
    arr = render_mesh(pos, lm.col, lm.idx.reshape(-1, 3), out_size=512, yaw=0.42, pitch=0.08,
                      bg=(bg_inner[0] // 3, bg_inner[1] // 3, bg_inner[2] // 3, 255),
                      center_y=center_y, scale_px=scale_px,
                      uvs=lm.uv, tex=lm.albedo_np, normals=nrm)
    p512 = Image.fromarray(arr).convert("RGBA")
    p256 = p512.resize((256, 256), Image.Resampling.LANCZOS)

    # Beveled unit icon (based on radial glow + rendered creature bust)
    ic_bg = radial_bg(bg_inner, (14, 14, 22)).convert("RGBA")
    ic_bg = glow_circle(ic_bg, (S * 0.5, S * 0.48), S * 0.32, bg_inner, blur=64, strength=0.65)
    bust = p512.resize((S, S), Image.Resampling.LANCZOS)
    # Soft circular alpha vignette so creature blends cleanly into icon frame
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    md.ellipse([S * 0.08, S * 0.08, S * 0.92, S * 0.92], fill=255)
    from PIL import ImageFilter
    mask = mask.filter(ImageFilter.GaussianBlur(radius=18))
    ic_bg.paste(bust, (0, 0), mask)
    ic_framed = draw_bevel_frame(ic_bg, border_col)
    ic256 = ic_framed.resize((256, 256), Image.Resampling.LANCZOS)
    ic128 = ic_framed.resize((128, 128), Image.Resampling.LANCZOS)
    return p512, p256, ic256, ic128


# ===========================================================================
# Schema patching + Incremental WMAP & asset_manifest.json packing
# ===========================================================================

def patch_schemas():
    # 1. schemas/wow_content_pack.json
    wc_path = ROOT / "schemas" / "wow_content_pack.json"
    wc = json.loads(wc_path.read_text(encoding="utf-8"))
    wc_updates = {
        "unit.summon.onyx_whelp": "onyx_whelp",
        "unit.wow.infernal_golem": "infernal_golem",
        "unit.wow.spirit_wolf": "spirit_wolf",
        "unit.wow.core_hound": "core_hound",
        "unit.boss.scarlet_commander": "scarlet_commander",
    }
    wc_hit = 0
    for o in wc.get("objects", []):
        if o.get("id") in wc_updates:
            o.setdefault("fields", {})["model_kind"] = wc_updates[o["id"]]
            wc_hit += 1
    wc_path.write_text(json.dumps(wc, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[SCHEMA] wow_content_pack.json updated {wc_hit}/{len(wc_updates)} units", flush=True)

    # 2. schemas/builtin_prototypes.json
    bp_path = ROOT / "schemas" / "builtin_prototypes.json"
    bp = json.loads(bp_path.read_text(encoding="utf-8"))
    bp_updates = {
        "unit.base.boss_warlord": "boss_warlord",
        "projectile.base.arrow": "proj_arrow",
        "projectile.base.frost_bolt": "proj_frost_bolt",
        "projectile.base.fireball": "proj_fireball",
        "projectile.base.shadow_orb": "proj_shadow_orb",
    }
    bp_hit = 0
    for o in bp.get("objects", []):
        if o.get("id") in bp_updates:
            o.setdefault("fields", {})["model_kind"] = bp_updates[o["id"]]
            bp_hit += 1
    bp_path.write_text(json.dumps(bp, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[SCHEMA] builtin_prototypes.json updated {bp_hit}/{len(bp_updates)} protos", flush=True)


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

    # ------------------------------------------------------------------
    # A. 6 Creature / Summon / Boss Models
    # ------------------------------------------------------------------
    creatures = [
        ("onyx_whelp", "models/summons/onyx_whelp.glb", "unit.summon.onyx_whelp", "summon",
         build_onyx_whelp, (220, 96, 36), (255, 138, 48)),
        ("infernal_golem", "models/summons/infernal_golem.glb", "unit.wow.infernal_golem", "summon",
         build_infernal_golem, (52, 204, 82), (82, 255, 112)),
        ("spirit_wolf", "models/summons/spirit_wolf.glb", "unit.wow.spirit_wolf", "summon",
         build_spirit_wolf, (64, 178, 242), (124, 224, 255)),
        ("core_hound", "models/units/core_hound.glb", "unit.wow.core_hound", "unit",
         build_core_hound, (230, 88, 32), (255, 146, 56)),
        ("boss_warlord", "models/bosses/boss_warlord.glb", "unit.base.boss_warlord", "boss",
         build_boss_warlord, (186, 36, 40), (242, 178, 72)),
        ("scarlet_commander", "models/bosses/scarlet_commander.glb", "unit.boss.scarlet_commander", "boss",
         build_scarlet_commander, (212, 42, 46), (255, 212, 92)),
    ]

    models_cat = cat.setdefault("models", {})
    for kind, rel, proto_id, cat_tag, fn, bg_col, border_col in creatures:
        rm = fn()
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())

        lm = LoadedGLB(out)
        vcount = int(len(rm.geo.pos))
        tcount = int(len(rm.geo.indices) // 3)
        clips = {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()}

        # Portraits (256/512) & Unit Icons (128/256) & Thumbnail (384)
        p512, p256, ic256, ic128 = render_creature_portrait_and_icon(lm, kind, bg_col, border_col)
        for sub_rel, img in (
            (f"ui/portraits/{kind}.png", p256),
            (f"ui/portraits/{kind}_512.png", p512),
            (f"ui/icons/units/{kind}.png", ic128),
            (f"ui/icons/units/{kind}_256.png", ic256),
        ):
            p_out = ASSETS / sub_rel
            p_out.parent.mkdir(parents=True, exist_ok=True)
            img.save(p_out)
            builder.add_file(sub_rel, p_out.read_bytes())

        thumb_rel = f"previews/thumbs/{kind}.png"
        thumb_out = ASSETS / thumb_rel
        thumb_out.parent.mkdir(parents=True, exist_ok=True)
        th_arr = render_loaded(lm, "Idle", 0.15, out_size=384, yaw=0.55, pitch=0.22, zoom=0.90, bg=(20, 24, 34, 255))
        Image.fromarray(th_arr).save(thumb_out)
        builder.add_file(thumb_rel, thumb_out.read_bytes())

        models_cat[kind] = {
            "path": rel,
            "category": cat_tag,
            "bones": len(rm.joint_names),
            "vertices": vcount,
            "triangles": tcount,
            "animations": clips,
            "portrait": f"ui/portraits/{kind}.png",
            "portrait_512": f"ui/portraits/{kind}_512.png",
            "icon": f"ui/icons/units/{kind}.png",
            "thumbnail": thumb_rel,
        }
        protos[proto_id] = dict(protos.get(proto_id, {}), model_kind=kind, model=rel)
        print(f"[CREATURE] {kind:22s} bones={len(rm.joint_names):2d} verts={vcount:6d} tris={tcount:6d}", flush=True)

    # ------------------------------------------------------------------
    # B. 15 Bespoke Weapons, Shield & Off-Hand Focus Models
    # ------------------------------------------------------------------
    weapons = [
        ("sulfuras_weapon",     "item.wow.sulfuras",               "萨弗拉斯·炎魔之手"),
        ("shadowmourne_weapon", "item.wow.shadowmourne",           "影之哀伤"),
        ("fel_greataxe",        "item.equip.fel_greataxe",         "邪能破灭巨斧"),
        ("dragonwrath_staff",   "item.wow.dragonwrath",            "巨龙之怒·泰蕾苟萨的寄魂杖"),
        ("valanyr_mace",        "item.wow.valanyr",                "瓦兰奈尔·远古王者之锤"),
        ("cthun_eye_staff",     "item.classic.cthun_eye_staff",    "克苏恩之眼法杖"),
        ("flamestrike_blade",   "item.classic.kt_flamestrike_blade","逐日者烈焰巨剑"),
        ("dreadnaught_shield",  "item.wow.dn_shield",              "无畏壁垒之盾"),
        ("shadow_dagger",       "item.equip.shadow_dagger",        "暗影刺客匕首"),
        ("cobra_fang_dagger",   "item.classic.vashj_cobra_fang",   "毒蛇神殿蛇牙匕首"),
        ("heavy_crossbow",      "item.nonset.bow_t4",              "精钢重弩"),
        ("halberd_polearm",     "",                                "鎏金战戟"),
        ("arcane_wand",         "",                                "奥术符文魔杖"),
        ("offhand_tome",        "item.nonset.focus_t5",            "奥术秘典副手"),
        ("offhand_orb",         "item.nonset.focus_t6",            "星界宝珠副手"),
    ]

    w_meta_path = ASSETS / "models" / "weapons" / "equipment_weapon_meta.json"
    w_meta = json.loads(w_meta_path.read_text(encoding="utf-8")) if w_meta_path.exists() else {}
    wep_cat = cat.setdefault("weapons", {})

    for key, item_id, name_zh in weapons:
        rm = build_weapon_model(key)
        rel = f"models/weapons/{key}.glb"
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())

        lm = LoadedGLB(out)
        pos, nrm = lm.pose("Idle", 0.0)
        y_mid = float(0.5 * (pos[:, 1].min() + pos[:, 1].max()))
        span = max(0.65, float(max(np.ptp(pos[:, 0]), np.ptp(pos[:, 1]), np.ptp(pos[:, 2]))))
        arr = render_mesh(pos, lm.col, lm.idx.reshape(-1, 3), out_size=512,
                          yaw=(-1.1 if key == "dreadnaught_shield" else 0.62), pitch=0.14,
                          bg=(18, 24, 38, 255), center_y=y_mid, scale_px=512.0 / (span * 1.45),
                          uvs=lm.uv, tex=lm.albedo_np, normals=nrm)
        p512 = Image.fromarray(arr).convert("RGBA")
        p256 = p512.resize((256, 256), Image.Resampling.LANCZOS)
        for prev_rel, img in ((f"previews/weapons/{key}_512.png", p512), (f"previews/weapons/{key}.png", p256)):
            p_out = ASSETS / prev_rel
            p_out.parent.mkdir(parents=True, exist_ok=True)
            img.save(p_out)
            builder.add_file(prev_rel, p_out.read_bytes())

        vcount = int(len(rm.geo.pos))
        tcount = int(len(rm.geo.indices) // 3)
        rec = {
            "name_zh": name_zh,
            "model_kind": key,
            "glb": rel,
            "item_id": item_id,
            "vertices": vcount,
            "triangles": tcount,
            "animations": list(rm.clips.keys()),
            "preview": f"previews/weapons/{key}_512.png",
        }
        w_meta[key] = rec
        wep_cat[key] = rec
        print(f"[WEAPON]   {key:22s} verts={vcount:6d} tris={tcount:6d}", flush=True)

    w_meta_bytes = json.dumps(w_meta, indent=2, ensure_ascii=False).encode("utf-8")
    w_meta_path.write_bytes(w_meta_bytes)
    builder.add_file("models/weapons/equipment_weapon_meta.json", w_meta_bytes)

    # ------------------------------------------------------------------
    # C. 5 Bespoke 3D Projectile Models
    # ------------------------------------------------------------------
    projectiles = [
        ("proj_arrow",      "projectile.base.arrow"),
        ("proj_frost_bolt", "projectile.base.frost_bolt"),
        ("proj_fireball",   "projectile.base.fireball"),
        ("proj_shadow_orb", "projectile.base.shadow_orb"),
        ("orb",             ""),
    ]
    proj_cat = cat.setdefault("projectiles", {})
    for key, proto_id in projectiles:
        rm = build_projectile_model(key)
        rel = f"models/projectiles/{key}.glb"
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())
        vcount = int(len(rm.geo.pos))
        tcount = int(len(rm.geo.indices) // 3)
        proj_cat[key] = {
            "path": rel,
            "vertices": vcount,
            "triangles": tcount,
            "animations": list(rm.clips.keys()),
        }
        if proto_id:
            protos[proto_id] = dict(protos.get(proto_id, {}), model_kind=key, model=rel)
        print(f"[PROJECTILE] {key:20s} verts={vcount:6d} tris={tcount:6d}", flush=True)

    # ------------------------------------------------------------------
    # Patch schemas + Save WMAP + Sync asset_manifest.json
    # ------------------------------------------------------------------
    patch_schemas()

    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB", flush=True)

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
    print("[OK] Synced assets/asset_manifest.json", flush=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
