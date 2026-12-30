"""Procedural environment art expansion: buildings, trees, terrain features and destructibles.

All models are deterministic skinned glTF 2.0 binaries (+Y up, +Z forward) with an embedded PBR
atlas and Idle / Move / Attack / Cast / Dead clips. Packed into `models/structures/`,
`models/doodads/` and `models/destructibles/` inside `assets/wce_hd_art.wmap`; `HdArtPack`
indexes every `models/**.glb` by filename stem so no C++ change is needed.
"""
from __future__ import annotations

import math
from functools import lru_cache

import numpy as np
from PIL import Image, ImageDraw

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate
from materials import (
    Atlas,
    make_cloth,
    make_fur,
    make_gold,
    make_granite,
    make_stone,
    make_wood,
    make_steel,
)
from hd_common import WHITE as W
from hd_models_extra import _foliage_blob
from world_props import _faceted_shard, make_crystal_tex
from buildings import (
    _banner,
    _barrel,
    _beam,
    _box,
    _crate,
    _gable_roof,
    _plank_wall,
    _sack,
    _slab,
    _torch,
    _window,
    tex_ember,
    tex_glass,
    tex_thatch,
    tex_slate,
    tex_plaster,
)
from textures import color_ramp, fbm, normal_from_height, tile_noise


# ---------------------------------------------------------------------------
# Shared procedural atlases and clip sets (24 slots per 6x4 atlas, exact fit)
# ---------------------------------------------------------------------------


def _birch_bark_tex(cs=256):
    tex = make_wood(cs, (222, 218, 206), planks=1)
    im = Image.fromarray(tex)
    d = ImageDraw.Draw(im)
    rng = np.random.default_rng(317)
    for _ in range(85):
        x = int(rng.integers(0, cs - 30))
        y = int(rng.integers(4, cs - 4))
        w = int(rng.integers(8, 34))
        d.rounded_rectangle((x, y, x + w, y + int(rng.integers(2, 6))), radius=2, fill=(58, 54, 50, 255))
    return np.asarray(im, np.uint8)


@lru_cache(maxsize=2)
def _atlas_bundle(kind="building", seed=1200):
    atlas = Atlas(size=1024, rows=6, seed=seed)
    if kind == "building":
        atlas.add("stone", make_stone(256, (150, 146, 138), rows=3, cols=2), roughness=0.84)
        atlas.add("stone_dark", make_stone(256, (96, 100, 110), rows=3, cols=2), roughness=0.88)
        atlas.add("granite", make_granite(256, (128, 126, 124)), roughness=0.9)
        atlas.add("plaster", tex_plaster(256), roughness=0.86)
        atlas.add("timber", make_wood(256, (92, 62, 38), planks=2), roughness=0.86)
        atlas.add("plank", make_wood(256, (146, 106, 64), planks=4), roughness=0.84)
        atlas.add("roof", tex_slate(256), metallic=0.05, roughness=0.66)
        atlas.add("roof_warm", tex_slate(256, base=(140, 84, 66)), roughness=0.72)
        atlas.add("thatch", tex_thatch(256), roughness=0.92)
        atlas.add("hay", tex_thatch(256, base=(196, 168, 96), seed=131), roughness=0.94)
        atlas.add("iron", make_steel(256, (138, 142, 150), grime=0.2, rivets=False), metallic=0.88, roughness=0.4)
        atlas.add("gold", make_gold(256, (246, 196, 82)), metallic=0.9, roughness=0.26)
        atlas.add("glass", tex_glass(256), roughness=0.2)
        atlas.add("ember", tex_ember(256), roughness=0.5)
        atlas.add("cloth_red", make_cloth(256, (156, 34, 38), emblem=None), roughness=0.86)
        atlas.add("cloth_blue", make_cloth(256, (42, 84, 168), emblem=None), roughness=0.86)
        atlas.add("cloth_green", make_cloth(256, (46, 126, 78), emblem=None), roughness=0.86)
        atlas.add("burlap", tex_thatch(256, base=(158, 128, 84), seed=132), roughness=0.95)
        atlas.add("copper", make_gold(256, (204, 118, 64)), metallic=0.82, roughness=0.38)
        atlas.add("crystal", make_crystal_tex(256, (44, 168, 236), (196, 248, 255), seed=73), metallic=0.18, roughness=0.22)
        atlas.add("ice", make_crystal_tex(256, (96, 180, 228), (224, 250, 255), seed=72), metallic=0.1, roughness=0.2)
        atlas.add("crystal_purple", make_crystal_tex(256, (116, 66, 218), (232, 198, 255), seed=74), metallic=0.2, roughness=0.22)
        atlas.add("bone", make_stone(256, (226, 218, 198), rows=1, cols=1), roughness=0.55)
        atlas.add("soil", make_granite(256, (94, 70, 48)), roughness=0.96)
    else:
        atlas.add("bark", make_wood(256, (96, 66, 40), planks=1), roughness=0.9)
        atlas.add("bark_dark", make_wood(256, (56, 38, 26), planks=1), roughness=0.92)
        atlas.add("birch_bark", _birch_bark_tex(), roughness=0.85)
        atlas.add("plank", make_wood(256, (138, 100, 60), planks=4), roughness=0.85)
        atlas.add("wood_cut", make_wood(256, (188, 152, 100), planks=1), roughness=0.8)
        atlas.add("leaves_green", make_fur(256, (52, 116, 48)), roughness=0.84)
        atlas.add("leaves_light", make_fur(256, (92, 152, 62)), roughness=0.82)
        atlas.add("leaves_red", make_fur(256, (182, 52, 38)), roughness=0.84)
        atlas.add("leaves_gold", make_fur(256, (218, 142, 36)), roughness=0.84)
        atlas.add("leaves_willow", make_fur(256, (104, 148, 68)), roughness=0.86)
        atlas.add("leaves_palm", make_fur(256, (46, 124, 62)), roughness=0.82)
        atlas.add("leaves_arcane", make_crystal_tex(256, (44, 166, 196), (176, 250, 255), seed=71), roughness=0.38)
        atlas.add("moss", make_fur(256, (64, 108, 44)), roughness=0.9)
        atlas.add("rock", make_granite(256, (134, 134, 138)), roughness=0.9)
        atlas.add("rock_dark", make_granite(256, (78, 80, 88)), roughness=0.92)
        atlas.add("stone", make_stone(256, (156, 152, 144), rows=2, cols=2), roughness=0.84)
        atlas.add("snow", make_stone(256, (232, 240, 248), rows=1, cols=1), roughness=0.68)
        atlas.add("ice", make_crystal_tex(256, (96, 180, 228), (224, 250, 255), seed=72), metallic=0.1, roughness=0.2)
        atlas.add("crystal", make_crystal_tex(256, (44, 168, 236), (196, 248, 255), seed=73), metallic=0.18, roughness=0.22)
        atlas.add("crystal_purple", make_crystal_tex(256, (116, 66, 218), (232, 198, 255), seed=74), metallic=0.2, roughness=0.22)
        atlas.add("sand", make_granite(256, (204, 174, 116)), roughness=0.94)
        atlas.add("soil", make_granite(256, (94, 70, 48)), roughness=0.96)
        atlas.add("ember", tex_ember(256), roughness=0.5)
        atlas.add("flower_red", make_fur(256, (214, 62, 78)), roughness=0.8)
    albedo, mr = atlas.build_images()
    return albedo, mr, atlas.regions


def _new_model(name, atlas_kind, seed):
    rm = RiggedModel(name)
    albedo, mr, regions = _atlas_bundle(atlas_kind, seed)
    rm.albedo_pil, rm.mr_pil = albedo, mr
    return rm, regions


def _env_clips(rm, joints, sway_amp=0.012, period=4.6, dead_tilt=-0.48, dead_sink=0.28):
    def pose(t, dur, mult=1.0):
        w = 2.0 * math.pi * t / dur
        return {jn: (sway_amp * mult * math.sin(w + i * 0.9), sway_amp * 0.5 * mult * math.cos(w + i),
                     sway_amp * 0.7 * mult * math.cos(w + i * 1.3)) for i, jn in enumerate(joints)}

    rm.add_clip("Idle", period, 12, lambda t: pose(t, period, 1.0))
    rm.add_clip("Move", period, 12, lambda t: pose(t, period, 1.0))
    rm.add_clip("Attack", 0.7, 20, lambda t: pose(t, 0.7, 6.0))

    def cast_pose(t):
        p = min(1.0, t / 0.9)
        pulse = math.sin(p * math.pi)
        return {jn: (-0.12 * pulse, 0.18 * pulse * (i + 1), 0.0) for i, jn in enumerate(joints)}

    rm.add_clip("Cast", 0.9, 18, cast_pose)

    def dead(t):
        p = min(1.0, t / 1.05)
        e = p * p
        return ({jn: (dead_tilt * e, 0.0, 0.22 * e * (1 if i % 2 == 0 else -1)) for i, jn in enumerate(joints)},
                (0.0, -dead_sink * e, 0.0))

    rm.add_clip("Dead", 1.25, 20, dead)
    return rm


# ---------------------------------------------------------------------------
# 8 new buildings (world scale, ~3.5-5.5 units wide)
# ---------------------------------------------------------------------------


def _merlons(g, cx, y, cz, w, d, wt, R, key="stone"):
    n_x = max(3, int(w / 0.48))
    for i in range(n_x):
        x = cx - w * 0.5 + 0.22 + i * (w - 0.44) / max(1, n_x - 1)
        for z in (cz - d * 0.5 + 0.14, cz + d * 0.5 - 0.14):
            _box(g, (x, y, z), (0.26, 0.34, 0.26), wt, R, key, r=0.02)
    n_z = max(3, int(d / 0.48))
    for i in range(1, n_z - 1):
        z = cz - d * 0.5 + 0.22 + i * (d - 0.44) / max(1, n_z - 1)
        for x in (cx - w * 0.5 + 0.14, cx + w * 0.5 - 0.14):
            _box(g, (x, y, z), (0.26, 0.34, 0.26), wt, R, key, r=0.02)


def _cone_roof(g, center, radius, height, wt, R, key="roof"):
    x, y, z = center
    g.add_revolve([(radius, 0.0), (radius * 0.55, height * 0.52), (0.015, height)], 12, W, wt,
                  region=R[key], center=(x, y, z))


def _stone_turret(g, cx, cz, r, h, wt, R, roof_key="roof"):
    g.add_revolve([(r * 1.08, 0.0), (r, h * 0.85), (r * 1.1, h)], 14, W, wt,
                  region=R["stone"], center=(cx, 0.0, cz), cap_top=True)
    _cone_roof(g, (cx, h, cz), r * 1.28, r * 2.1, wt, R, roof_key)
    _window(g, (cx, h * 0.58, cz + r * 0.96), (0.28, 0.52, 0.12), wt, R)


def build_castle_keep():
    rm, R = _new_model("castle_keep", "building", 1301)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.5, 0), root)
    g = rm.geo
    _box(g, (0, 0.2, 0), (4.6, 0.4, 3.8), root, R, "granite")
    _box(g, (0, 1.55, 0), (3.8, 2.5, 3.0), body, R, "stone")
    _box(g, (0, 2.95, 0), (4.0, 0.3, 3.2), body, R, "stone_dark")
    _merlons(g, 0, 3.25, 0, 3.9, 3.1, body, R)
    for sx in (-1, 1):
        for sz in (-1, 1):
            _stone_turret(g, sx * 1.95, sz * 1.5, 0.62, 3.5, body, R)
    _box(g, (0, 3.65, -0.2), (1.9, 1.4, 1.7), body, R, "plaster")
    _gable_roof(g, (0, 4.35, -0.2), 1.9, 1.7, 1.0, body, R, "roof_warm")
    _box(g, (0, 0.95, 1.53), (1.25, 1.5, 0.14), root, R, "timber")
    for i in range(6):
        _box(g, (-0.5 + i * 0.2, 0.98, 1.63), (0.04, 1.5, 0.04), root, R, "iron")
    for sx in (-1, 1):
        _window(g, (sx * 1.2, 1.8, 1.5), (0.36, 0.62, 0.12), body, R)
        _banner(g, (sx * 1.65, 1.0, 1.62), body, R, "cloth_blue", w=0.38, h=1.2)
    _env_clips(rm, ["Body"], sway_amp=0.004, dead_tilt=-0.16, dead_sink=0.18)
    return rm


def build_watchtower():
    rm, R = _new_model("watchtower", "building", 1302)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.5, 0), root)
    top = rm.add_joint("Top", (0, 3.3, 0), body)
    g = rm.geo
    g.add_revolve([(1.45, 0.0), (1.25, 0.5), (1.05, 2.3), (1.18, 2.5)], 14, W, root,
                  region=R["stone"], cap_top=True)
    for a in range(8):
        ang = a * math.pi / 4
        _box(g, (math.cos(ang) * 1.08, 2.6, math.sin(ang) * 1.08), (0.32, 0.28, 0.32), body, R, "stone_dark")
    _box(g, (0, 2.65, 0), (2.5, 0.22, 2.5), body, R, "timber")
    for sx in (-1, 1):
        for sz in (-1, 1):
            _beam(g, (sx * 0.92, 2.72, sz * 0.92), (sx * 0.92, 4.0, sz * 0.92), 0.075, top, R, "timber")
    for s in (-1, 1):
        _box(g, (0, 3.0, s * 1.12), (2.3, 0.08, 0.08), top, R, "plank")
        _box(g, (s * 1.12, 3.0, 0), (0.08, 0.08, 2.3), top, R, "plank")
    _cone_roof(g, (0, 3.95, 0), 1.75, 1.35, top, R, "thatch")
    g.add_revolve([(0.18, 0.0), (0.32, 0.22), (0.28, 0.34)], 10, W, top,
                  region=R["iron"], center=(0.0, 4.95, 0.0))
    g.add_sphere((0, 5.32, 0), 0.22, W, top, rings=8, segs=10, scale=(1, 1.4, 1), region=R["ember"])
    for a in (0.0, math.pi * 0.5):
        with g.push(mat_rot_y(a)):
            _box(g, (0, 1.55, 1.1), (0.16, 0.68, 0.08), root, R, "stone_dark")
    _banner(g, (1.12, 2.6, 1.12), top, R, "cloth_red", w=0.42, h=1.35)
    _env_clips(rm, ["Body", "Top"], sway_amp=0.008, dead_tilt=-0.3, dead_sink=0.3)
    return rm


def build_mage_tower():
    rm, R = _new_model("mage_tower", "building", 1303)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 2.0, 0), root)
    top = rm.add_joint("Top", (0, 4.9, 0), body)
    g = rm.geo
    g.add_revolve([(1.5, 0.0), (1.35, 0.35), (1.05, 3.8), (1.28, 4.05), (1.28, 4.25)], 18, W, body,
                  region=R["stone"], cap_top=True)
    for y in (1.1, 2.2, 3.2):
        g.add_torus((0, y, 0), 1.12 - y * 0.02, 0.055, (0, 1, 0), W, body, segs_R=24, segs_r=6, region=R["gold"])
    _cone_roof(g, (0, 4.22, 0), 1.62, 2.05, body, R, "roof")
    for a in (0.0, 2.1, -2.1):
        with g.push(mat_rot_y(a)):
            _window(g, (0, 2.35, 1.06), (0.34, 0.85, 0.12), body, R, frame="gold", glass="crystal")
    _faceted_shard(g, (0, 6.25, 0), 0.36, 1.25, 6, 0.0, 0.0, 0.0, top, R["crystal"])
    for i in range(4):
        ang = i * math.pi * 0.5 + 0.4
        _faceted_shard(g, (math.cos(ang) * 0.95, 5.95, math.sin(ang) * 0.95), 0.16, 0.58, 5,
                       0.1, -0.18, ang, top, R["crystal"])
    with g.push(mat_translate(0, 6.35, 0) @ mat_rot_x(0.45)):
        g.add_torus((0, 0, 0), 1.05, 0.035, (0, 1, 0), W, top, segs_R=32, segs_r=6, region=R["gold"])
    _env_clips(rm, ["Body", "Top"], sway_amp=0.009, dead_tilt=-0.24, dead_sink=0.22)
    return rm


def build_lumber_mill():
    rm, R = _new_model("lumber_mill", "building", 1304)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.8, 0), root)
    g = rm.geo
    _box(g, (0, 0.08, 0), (4.4, 0.16, 3.6), root, R, "soil")
    for sx in (-1, 1):
        for sz in (-1, 1):
            _beam(g, (sx * 1.55, 0.1, sz * 1.15), (sx * 1.55, 2.35, sz * 1.15), 0.11, body, R, "timber")
    _plank_wall(g, (0, 1.1, -1.15), (3.2, 1.9, 0.12), body, R, "plank", rows=9)
    _gable_roof(g, (0, 2.35, 0), 3.3, 2.5, 0.95, body, R, "plank", overhang=0.35)
    _box(g, (0.2, 0.55, 0.2), (2.3, 0.14, 0.9), body, R, "timber")
    for sx in (-0.7, 1.1):
        for sz in (-0.1, 0.5):
            _beam(g, (sx, 0.0, sz), (sx, 0.5, sz), 0.05, body, R, "timber")
    with g.push(mat_translate(0.3, 0.88, 0.2) @ mat_rot_x(math.pi * 0.5)):
        g.add_revolve([(0.42, -0.02), (0.42, 0.02)], 24, W, body, region=R["iron"])
        for i in range(16):
            a = i * math.pi / 8
            _box(g, (math.cos(a) * 0.43, 0, math.sin(a) * 0.43), (0.08, 0.05, 0.08), body, R, "iron", r=0.005)
    for row in range(3):
        for k in range(4 - row):
            z = -1.95 - row * 0.05 + k * 0.42 + row * 0.21
            y = 0.22 + row * 0.34
            g.add_tube([(-1.7, y, z), (0.8, y, z)], [0.2, 0.2], 10, W, root, region=R["timber"])
    for i in range(5):
        _box(g, (2.05, 0.08 + i * 0.11, 0.5), (0.85, 0.09, 2.1), root, R, "plank", r=0.01)
    _crate(g, (-1.3, 0, 1.45), body, R, s=0.55, yaw=0.2)
    _sack(g, (1.55, 0, 1.45), body, R, s=0.36)
    _env_clips(rm, ["Body"], sway_amp=0.006, dead_tilt=-0.2, dead_sink=0.2)
    return rm


def build_arcane_sanctum():
    rm, R = _new_model("arcane_sanctum", "building", 1305)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.4, 0), root)
    top = rm.add_joint("Top", (0, 3.2, 0), body)
    g = rm.geo
    for i, (r, h) in enumerate(((2.75, 0.18), (2.4, 0.22), (2.05, 0.24))):
        g.add_revolve([(r, 0.0), (r, h)], 24, W, root, region=R["stone" if i != 1 else "plaster"],
                      center=(0, i * 0.2, 0), cap_top=True)
    for i in range(8):
        a = i * math.pi / 4
        cx, cz = math.cos(a) * 1.72, math.sin(a) * 1.72
        g.add_revolve([(0.24, 0.0), (0.18, 2.0), (0.24, 2.12)], 12, W, body,
                      region=R["plaster"], center=(cx, 0.62, cz), cap_top=True, cap_bottom=True)
        _box(g, (cx, 2.78, cz), (0.56, 0.16, 0.56), body, R, "gold")
    g.add_revolve([(1.98, 0.0), (1.98, 0.28), (1.75, 0.32)], 24, W, body,
                  region=R["stone"], center=(0, 2.82, 0), cap_top=True)
    g.add_revolve([(1.68, 0.0), (1.42, 0.62), (0.82, 1.05), (0.02, 1.2)], 24, W, top,
                  region=R["gold"], center=(0, 3.12, 0))
    _faceted_shard(g, (0, 4.3, 0), 0.24, 0.95, 6, 0, 0, 0, top, R["crystal"])
    for j, rot in enumerate((mat_rot_x(0.5), mat_rot_z(0.7))):
        with g.push(mat_translate(0, 3.9, 0) @ rot):
            g.add_torus((0, 0, 0), 2.05 - j * 0.2, 0.04, (0, 1, 0), W, top, segs_R=36, segs_r=6, region=R["crystal"])
    for i in range(6):
        a = i * math.pi / 3 + 0.3
        _faceted_shard(g, (math.cos(a) * 2.15, 3.1, math.sin(a) * 2.15), 0.14, 0.5, 5, 0, 0, a, top, R["crystal"])
    _env_clips(rm, ["Body", "Top"], sway_amp=0.007, dead_tilt=-0.18, dead_sink=0.18)
    return rm


def build_frost_citadel():
    rm, R = _new_model("frost_citadel", "building", 1306)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.6, 0), root)
    top = rm.add_joint("Top", (0, 3.8, 0), body)
    g = rm.geo
    _box(g, (0, 0.2, 0), (4.8, 0.4, 4.0), root, R, "granite")
    _box(g, (0, 1.6, 0), (3.9, 2.5, 3.1), body, R, "stone_dark")
    _merlons(g, 0, 3.05, 0, 4.0, 3.2, body, R, key="stone_dark")
    _box(g, (0, 3.25, -0.2), (2.6, 1.2, 2.0), top, R, "stone_dark")
    _cone_roof(g, (0, 3.85, -0.2), 1.95, 2.1, top, R, "crystal")
    for sx in (-1, 1):
        for sz in (-1, 1):
            cx, cz = sx * 2.0, sz * 1.62
            g.add_revolve([(0.58, 0), (0.52, 2.9)], 10, W, body, region=R["stone_dark"], center=(cx, 0, cz), cap_top=True)
            _faceted_shard(g, (cx, 2.85, cz), 0.58, 2.0, 6, 0, 0, 0.2, top, R["ice"])
            _faceted_shard(g, (cx + sx * 0.45, 2.6, cz + sz * 0.3), 0.22, 1.1, 5, 0.1 * sz, -0.2 * sx, 0, top, R["ice"])
    _box(g, (0, 1.05, 1.58), (1.4, 1.8, 0.16), root, R, "iron")
    _box(g, (0, 1.85, 1.68), (1.0, 0.08, 0.06), root, R, "crystal")
    for i in range(9):
        x = -1.6 + i * 0.4
        g.add_tube([(x, 2.85, 1.62), (x, 2.35 - 0.2 * (i % 3), 1.62)], [0.06, 0.008], 6, W, body, region=R["ice"])
    _env_clips(rm, ["Body", "Top"], sway_amp=0.004, dead_tilt=-0.16, dead_sink=0.2)
    return rm


def build_dwarven_hall():
    rm, R = _new_model("dwarven_hall", "building", 1307)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.3, 0), root)
    g = rm.geo
    _box(g, (0, 0.22, 0), (4.6, 0.44, 3.8), root, R, "granite")
    _box(g, (0, 1.35, 0), (3.8, 1.95, 3.0), body, R, "stone_dark")
    _gable_roof(g, (0, 2.32, 0), 3.8, 3.0, 1.55, body, R, "copper", overhang=0.36, th=0.2)
    _box(g, (-1.15, 3.0, -0.75), (0.85, 2.2, 0.85), body, R, "granite")
    _box(g, (-1.15, 4.15, -0.75), (1.08, 0.22, 1.08), body, R, "iron")
    _box(g, (0, 1.0, 1.52), (1.45, 1.7, 0.16), root, R, "timber")
    for y in (0.45, 1.0, 1.55):
        _box(g, (0, y, 1.62), (1.48, 0.1, 0.06), root, R, "copper")
    for sx in (-1, 1):
        _box(g, (sx * 1.05, 1.15, 1.72), (0.5, 1.9, 0.5), body, R, "granite")
        _box(g, (sx * 1.05, 2.15, 1.72), (0.66, 0.2, 0.62), body, R, "stone")
        _torch(g, (sx * 1.42, 1.25, 1.65), body, R, s=1.2)
    for s in (-1, 1):
        with g.push(mat_translate(s * 0.35, 2.55, 1.6) @ mat_rot_z(s * 0.65)):
            _beam(g, (0, -0.4, 0), (0, 0.45, 0), 0.045, body, R, "timber")
            _box(g, (0, 0.45, 0), (0.45, 0.18, 0.2), body, R, "iron")
    _window(g, (0, 3.05, 1.25), (0.5, 0.5, 0.12), body, R, frame="copper", glass="ember")
    _env_clips(rm, ["Body"], sway_amp=0.004, dead_tilt=-0.15, dead_sink=0.2)
    return rm


def build_goblin_workshop():
    rm, R = _new_model("goblin_workshop", "building", 1308)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.1, 0), root)
    top = rm.add_joint("Top", (0.3, 2.5, 0), body)
    g = rm.geo
    _box(g, (0, 0.75, 0), (3.3, 1.5, 2.7), body, R, "plank")
    with g.push(mat_rot_z(-0.07)):
        _box(g, (0.35, 2.05, -0.15), (2.3, 1.1, 2.0), top, R, "timber")
        _gable_roof(g, (0.35, 2.62, -0.15), 2.3, 2.0, 0.85, top, R, "copper", overhang=0.35)
    _slab(g, (-1.25, 1.75, 0.2), (1.4, 0.12, 3.1), body, R, "iron", rot=mat_rot_z(0.22))
    for x, z, h in ((-1.1, -0.8, 3.4), (-0.55, -0.95, 3.85), (1.15, -0.7, 3.2)):
        g.add_tube([(x, 1.4, z), (x + 0.12, h, z)], [0.19, 0.17], 12, W, top, region=R["copper"])
        g.add_torus((x + 0.12, h, z), 0.2, 0.045, (0, 1, 0), W, top, segs_R=16, segs_r=6, region=R["iron"])
        g.add_sphere((x + 0.12, h + 0.12, z), 0.11, W, top, rings=6, segs=8, region=R["ember"])
    with g.push(mat_translate(-0.95, 1.85, 1.38) @ mat_rot_x(math.pi * 0.5)):
        g.add_torus((0, 0, 0), 0.45, 0.09, (0, 0, 1), W, body, segs_R=20, segs_r=8, region=R["gold"])
        for i in range(12):
            a = i * math.pi / 6
            _box(g, (math.cos(a) * 0.55, math.sin(a) * 0.55, 0), (0.14, 0.14, 0.12), body, R, "copper", r=0.01)
    g.add_revolve([(0.28, -0.05), (0.28, 0.05)], 18, W, body, region=R["gold"], center=(0.85, 2.05, 1.05))
    _box(g, (0.4, 0.85, 1.38), (0.95, 1.45, 0.12), root, R, "timber")
    _barrel(g, (1.95, 0, 0.95), root, R, r=0.3, h=0.78, key="plank")
    _crate(g, (-1.85, 0, 1.05), root, R, s=0.6, yaw=-0.25)
    _env_clips(rm, ["Body", "Top"], sway_amp=0.008, dead_tilt=-0.24, dead_sink=0.22)
    return rm


# ---------------------------------------------------------------------------
# 8 new trees
# ---------------------------------------------------------------------------

TREE_CONFIGS = {
    "birch_tree": {"zh": "白桦树", "en": "Birch Tree", "kind": "birch", "h": 4.2, "bark": "birch_bark", "seed": 21},
    "autumn_tree": {"zh": "秋日枫树", "en": "Autumn Maple", "kind": "autumn", "h": 3.6, "bark": "bark", "seed": 22},
    "willow_tree": {"zh": "垂柳树", "en": "Weeping Willow", "kind": "willow", "h": 3.4, "bark": "bark_dark", "seed": 23},
    "palm_tree": {"zh": "椰枣棕榈", "en": "Palm Tree", "kind": "palm", "h": 4.0, "bark": "bark", "seed": 24},
    "snowy_pine": {"zh": "雪松", "en": "Snowy Spruce", "kind": "snowy_pine", "h": 4.8, "bark": "bark_dark", "seed": 25},
    "giant_redwood": {"zh": "巨型红杉", "en": "Giant Redwood", "kind": "redwood", "h": 6.2, "bark": "bark_dark", "seed": 26},
    "arcane_tree": {"zh": "奥术灵树", "en": "Arcane Tree", "kind": "arcane", "h": 3.9, "bark": "bark_dark", "seed": 27},
    "charred_tree": {"zh": "焦黑古树", "en": "Charred Tree", "kind": "charred", "h": 3.6, "bark": "bark_dark", "seed": 28},
}


def build_tree_variant(cfg):
    name = cfg["key"]
    rm, R = _new_model(name, "nature", 1400 + cfg["seed"])
    root = rm.add_joint("Root", (0, 0, 0))
    trunk = rm.add_joint("Trunk", (0, cfg["h"] * 0.3, 0), root)
    crown = rm.add_joint("Crown", (0, cfg["h"] * 0.72, 0), trunk)
    g = rm.geo
    style = cfg["kind"]
    bark_key = cfg["bark"]

    if style == "palm":
        spine = [(0, 0, 0), (0.12, 1.0, 0.04), (0.32, 2.0, 0.08), (0.5, 3.0, 0.05), (0.58, 3.95, 0)]
        g.add_tube(spine, [0.28, 0.22, 0.18, 0.15, 0.13], 12, W, trunk, region=R["bark"])
        for ring in range(9):
            t = (ring + 1) / 10.0 * 3.6
            x = 0.58 * (t / 3.95) ** 1.3
            g.add_torus((x, t, 0.04 * math.sin(ring)), 0.21 - 0.015 * ring, 0.022, (0, 1, 0), W, trunk,
                        segs_R=12, segs_r=5, region=R["bark_dark"])
        tip = spine[-1]
        for i in range(12):
            ang = i * 2 * math.pi / 12 + (0.25 if i % 2 else 0.0)
            length = 2.05 + 0.3 * math.sin(i * 2.3)
            lift = 0.55 if i % 3 else 0.95

            def frond(u, v, ang=ang, length=length, lift=lift):
                w = 0.24 * math.sin(math.pi * min(0.985, max(0.015, v))) * (1.0 - 0.35 * v)
                r = 0.08 + u * length
                droop = lift * u - (lift + 0.85) * u * u
                cx = tip[0] + math.cos(ang) * r
                cz = tip[2] + math.sin(ang) * r
                off = (v - 0.5) * 2 * w
                return (cx - math.sin(ang) * off, tip[1] + droop - abs(off) * 0.22, cz + math.cos(ang) * off)

            g.add_surface(frond, None, 3, 14, W, crown, region=R["leaves_palm"])
        for i in range(5):
            a = i * 1.256
            g.add_sphere((tip[0] + math.cos(a) * 0.22, tip[1] - 0.2, tip[2] + math.sin(a) * 0.22),
                         0.16, W, crown, rings=8, segs=10, region=R["bark"])
        _env_clips(rm, ["Trunk", "Crown"], sway_amp=0.015, period=4.6, dead_tilt=-0.6, dead_sink=0.32)
        return rm
    elif style == "snowy_pine":
        g.add_tube([(0, 0, 0), (0, cfg["h"] * 0.85, 0)], [0.3, 0.06], 10, W, trunk, region=R["bark_dark"])
        for i in range(6):
            y0 = 0.85 + i * 0.62
            rad = 1.65 - i * 0.23
            g.add_revolve([(rad, 0.0), (rad * 0.62, 0.42), (0.02, 1.15)], 18, W, crown,
                          region=R["leaves_green"], center=(0, y0, 0))
            g.add_revolve([(rad * 0.88, 0.12), (rad * 0.55, 0.45), (0.02, 1.2)], 18, W, crown,
                          region=R["snow"], center=(0, y0, 0))
            # Drooping outer bough tips give the spruce a broken, natural silhouette
            for b in range(10):
                a = b * math.pi / 5 + i * 0.37
                r_tip = rad * 1.12
                p0 = (math.cos(a) * rad * 0.45, y0 + 0.42, math.sin(a) * rad * 0.45)
                p1 = (math.cos(a) * r_tip, y0 + 0.06, math.sin(a) * r_tip)
                g.add_tube([p0, p1], [0.14, 0.035], 6, W, crown, region=R["leaves_green"])
                g.add_sphere((p1[0], p1[1] + 0.04, p1[2]), 0.1, W, crown, rings=5, segs=7,
                             scale=(1.4, 0.5, 1.4), region=R["snow"])
        _env_clips(rm, ["Trunk", "Crown"], sway_amp=0.01, dead_tilt=-0.55, dead_sink=0.3)
        return rm

    r0 = 0.62 if style == "redwood" else (0.32 if style in ("willow", "autumn") else 0.23)
    h_split = cfg["h"] * 0.62
    bend = 0.12 if style != "arcane" else 0.22
    spine_low = [(0, 0, 0), (bend * 0.4, h_split * 0.5, 0.05), (bend, h_split, 0)]
    g.add_tube(spine_low, [r0 * 1.25, r0, r0 * 0.72], 11, W, trunk, region=R[bark_key])
    spine_up = [spine_low[-1], (bend * 0.5, cfg["h"] * 0.86, -0.05), (0.04, cfg["h"], 0.02)]
    g.add_tube(spine_up, [r0 * 0.72, r0 * 0.42, r0 * 0.16], 10, W, crown, region=R[bark_key])
    for k in range(6):
        a = k * math.pi / 3 + 0.2
        g.add_tube([(math.cos(a) * r0 * 2.4, 0.02, math.sin(a) * r0 * 2.4),
                    (math.cos(a) * r0 * 0.7, 0.4, math.sin(a) * r0 * 0.7)],
                   [0.07 if r0 < 0.5 else 0.12, r0 * 0.42], 7, W, root, region=R[bark_key])

    n_br = 9 if style == "charred" else 6
    branch_tips = []
    for k in range(n_br):
        a = k * 2.4 + cfg["seed"]
        yb = h_split * 0.55 + (k % 4) * (h_split * 0.16)
        spread = 1.15 if style in ("autumn", "willow", "charred") else 0.85
        tip = (math.cos(a) * spread, yb + 0.75 + 0.2 * (k % 3), math.sin(a) * spread)
        mid = (tip[0] * 0.5, yb + 0.32, tip[2] * 0.5)
        wt = trunk if yb < h_split else crown
        g.add_tube([(0, yb, 0), mid, tip], [r0 * 0.38, r0 * 0.22, 0.035], 7, W, wt, region=R[bark_key])
        branch_tips.append((tip, wt))

    if style == "charred":
        for p, wt in branch_tips:
            for s in (-1, 1):
                q = (p[0] + s * 0.28, p[1] + 0.3, p[2] - s * 0.2)
                g.add_tube([p, q], [0.04, 0.012], 5, W, wt, region=R["bark_dark"])
                if (s + 2) % 3 == 0:
                    g.add_sphere(q, 0.04, W, wt, rings=4, segs=6, region=R["ember"])
    elif style == "willow":
        for i in range(6):
            a = i * math.pi / 3
            _foliage_blob(g, (math.cos(a) * 0.85, 3.25, math.sin(a) * 0.85), (0.78, 0.36, 0.78),
                          W, crown, "leaves_willow", R, seed=cfg["seed"] + i)
        for i in range(24):
            a = i * 2 * math.pi / 24
            rr = 1.25 + 0.35 * (i % 3) / 3
            x, z = math.cos(a) * rr, math.sin(a) * rr
            y_top = 3.3 + 0.2 * math.sin(i)
            y_bot = 1.15 + 0.4 * ((i * 7) % 5) / 5
            g.add_tube([(x, y_top, z), (x * 1.04, (y_top + y_bot) * 0.5, z * 1.04), (x * 0.98, y_bot, z * 0.98)],
                       [0.07, 0.065, 0.02], 5, W, crown, region=R["leaves_willow"])
    elif style == "redwood":
        for i in range(10):
            a = i * 2.4
            yy = 4.1 + (i % 4) * 0.55
            rr = 0.75 + (i % 3) * 0.4
            _foliage_blob(g, (math.cos(a) * rr, yy, math.sin(a) * rr), (1.05, 0.62, 1.05),
                          W, crown, "leaves_green" if i % 2 else "leaves_light", R, seed=100 + i)
    elif style == "arcane":
        for i in range(9):
            a = i * 2.4
            rr = 0.35 + (i % 3) * 0.38
            yy = 2.65 + (i % 4) * 0.32
            _foliage_blob(g, (math.cos(a) * rr, yy, math.sin(a) * rr), (0.72, 0.46, 0.72),
                          W, crown, "leaves_arcane", R, seed=200 + i)
        for i in range(5):
            a = i * math.pi * 0.4
            _faceted_shard(g, (math.cos(a) * 1.35, 2.0 + 0.22 * (i % 2), math.sin(a) * 1.35),
                           0.1, 0.42, 5, 0.1, 0.2, a, crown, R["crystal"])
    elif style == "autumn":
        keys = ["leaves_red", "leaves_gold", "leaves_red", "leaves_gold", "leaves_red"]
        for i in range(10):
            a = i * 2.4
            rr = 0.35 + (i % 3) * 0.45
            yy = 2.55 + (i % 4) * 0.32
            _foliage_blob(g, (math.cos(a) * rr, yy, math.sin(a) * rr), (0.82, 0.5, 0.82),
                          W, crown, keys[i % len(keys)], R, seed=300 + i)
    else:
        for i in range(9):
            a = i * 2.4
            rr = 0.2 + (i % 3) * 0.32
            yy = 2.55 + (i % 4) * 0.38
            _foliage_blob(g, (math.cos(a) * rr, yy, math.sin(a) * rr), (0.58, 0.42, 0.58),
                          W, crown, "leaves_light" if i % 2 else "leaves_green", R, seed=400 + i)

    _env_clips(rm, ["Trunk", "Crown"], sway_amp=0.016, period=5.0, dead_tilt=-0.58, dead_sink=0.32)
    return rm


# ---------------------------------------------------------------------------
# 12 terrain features / placeable props
# ---------------------------------------------------------------------------


def build_cliff_wall():
    rm, R = _new_model("cliff_wall", "nature", 1501)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.8, 0), root)
    g = rm.geo
    rng = np.random.default_rng(510)
    for row in range(4):
        n = 5 - (row // 2)
        for i in range(n):
            x = (i - (n - 1) * 0.5) * 0.78 + rng.uniform(-0.08, 0.08)
            z = rng.uniform(-0.18, 0.18) - row * 0.06
            _slab(g, (x, 0.32 + row * 0.52, z), (0.95, 0.58, 1.35 - row * 0.12), body, R,
                  "rock" if (i + row) % 3 else "rock_dark", rot=mat_rot_y(rng.uniform(-0.14, 0.14)), r=0.1, bevel=2)
    for i in range(6):
        a = i * 1.05
        _foliage_blob(g, (math.cos(a) * 1.5, 0.18, math.sin(a) * 0.65), (0.38, 0.26, 0.34), W, root, "rock", R, seed=50 + i)
    _foliage_blob(g, (-0.8, 0.85, 0.62), (0.45, 0.14, 0.12), W, body, "moss", R, seed=53)
    _foliage_blob(g, (0.9, 1.38, 0.52), (0.38, 0.12, 0.1), W, body, "moss", R, seed=54)
    _env_clips(rm, [], sway_amp=0.0)
    return rm


def build_rock_spire():
    rm, R = _new_model("rock_spire", "nature", 1502)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.4, 0), root)
    g = rm.geo
    _foliage_blob(g, (0, 0.2, 0), (1.15, 0.35, 1.0), W, root, "rock_dark", R, seed=61)
    _faceted_shard(g, (-0.1, 0.05, 0), 0.85, 3.8, 6, -0.08, 0.06, 0.2, body, R["rock"])
    for i in range(5):
        a = i * 1.25 + 0.4
        _faceted_shard(g, (math.cos(a) * 0.75, 0.05, math.sin(a) * 0.75), 0.42, 1.7 + 0.45 * (i % 3),
                       5, 0.18 * math.sin(a), 0.22 * math.cos(a), a, body, R["rock_dark" if i % 2 else "rock"])
    _env_clips(rm, [], sway_amp=0.0)
    return rm


def build_boulder_cluster():
    rm, R = _new_model("boulder_cluster", "nature", 1503)
    root = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo
    blobs = [((0, 0.55, 0), (0.95, 0.68, 0.85)), ((-0.95, 0.38, 0.45), (0.62, 0.48, 0.58)),
             ((0.92, 0.34, 0.42), (0.56, 0.42, 0.52)), ((0.45, 0.3, -0.85), (0.52, 0.38, 0.48)),
             ((-0.45, 0.22, 0.95), (0.36, 0.26, 0.32))]
    for i, (c, s) in enumerate(blobs):
        _foliage_blob(g, c, s, W, root, "rock" if i % 2 else "rock_dark", R, seed=70 + i)
        if i < 3:
            _foliage_blob(g, (c[0], c[1] + s[1] * 0.85, c[2]), (s[0] * 0.5, 0.08, s[2] * 0.5), W, root, "moss", R, seed=80 + i)
    _env_clips(rm, [], sway_amp=0.0)
    return rm


def build_stone_arch():
    rm, R = _new_model("stone_arch", "nature", 1504)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.2, 0), root)
    g = rm.geo
    for sx in (-1, 1):
        for c in range(5):
            _box(g, (sx * 1.35, 0.26 + c * 0.48, 0), (0.72, 0.48, 0.85), body, R,
                 "stone" if c % 2 else "rock", r=0.04)
        _box(g, (sx * 1.35, 0.12, 0), (0.95, 0.24, 1.05), root, R, "stone")
    for i in range(9):
        a = math.pi * (i + 0.5) / 9
        cx, cy = math.cos(a) * 1.35, 2.42 + math.sin(a) * 1.25
        _slab(g, (cx, cy, 0), (0.48, 0.58, 0.88), body, R, "stone",
              rot=mat_rot_z(a - math.pi * 0.5), r=0.04)
    _box(g, (0, 3.75, 0), (0.42, 0.55, 0.96), body, R, "stone")
    for x in (-1.1, 1.2):
        _foliage_blob(g, (x, 1.2, 0.44), (0.28, 0.4, 0.08), W, body, "moss", R, seed=int(abs(x) * 100))
    _env_clips(rm, [], sway_amp=0.0)
    return rm


def build_ancient_obelisk():
    rm, R = _new_model("ancient_obelisk", "nature", 1505)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.5, 0), root)
    g = rm.geo
    for s, y, h in ((1.9, 0.12, 0.24), (1.45, 0.34, 0.2), (1.05, 0.52, 0.16)):
        _box(g, (0, y, 0), (s, h, s), root, R, "stone")
    g.add_revolve([(0.46, 0), (0.3, 3.4), (0.0, 4.1)], 4, W, body,
                  region=R["stone"], center=(0, 0.6, 0), start_angle=math.pi / 4, smooth=False)
    for y in (1.3, 2.1, 2.9):
        _box(g, (0, y, 0.37 - (y - 1.3) * 0.04), (0.12, 0.36, 0.05), body, R, "crystal", r=0.01)
    _env_clips(rm, ["Body"], sway_amp=0.004, dead_tilt=-0.5, dead_sink=0.2)
    return rm


def build_crystal_cluster_large():
    rm, R = _new_model("crystal_cluster_large", "nature", 1506)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.0, 0), root)
    g = rm.geo
    for i in range(6):
        a = i * 1.05
        _foliage_blob(g, (math.cos(a) * 0.6, 0.2, math.sin(a) * 0.6), (0.55, 0.32, 0.5), W, root, "rock_dark", R, seed=90 + i)
    specs = [(0, 0.2, 0, 0.48, 3.1, 0, 0), (-0.55, 0.15, 0.2, 0.34, 2.2, 0.05, 0.26),
             (0.58, 0.15, -0.1, 0.36, 2.35, -0.08, -0.25), (0.15, 0.1, 0.62, 0.28, 1.65, 0.28, 0),
             (-0.35, 0.1, -0.55, 0.26, 1.5, -0.26, 0.1), (0.85, 0.05, 0.45, 0.2, 1.05, 0.25, -0.3)]
    for i, (x, y, z, r, h, tx, tz) in enumerate(specs):
        _faceted_shard(g, (x, y, z), r, h, 6, tx, tz, i * 0.7, body,
                       R["crystal" if i % 3 else "crystal_purple"])
    _env_clips(rm, ["Body"], sway_amp=0.005, dead_tilt=-0.4, dead_sink=0.25)
    return rm


def build_ice_spire_cluster():
    rm, R = _new_model("ice_spire_cluster", "nature", 1507)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.9, 0), root)
    g = rm.geo
    g.add_sphere((0, 0.1, 0), 1.1, W, root, rings=8, segs=14, scale=(1.1, 0.25, 1.0), region=R["snow"])
    for i in range(9):
        a = i * 2.4
        rr = 0.0 if i == 0 else 0.42 + 0.18 * (i % 3)
        h = 3.2 if i == 0 else 1.2 + 0.35 * (i % 4)
        _faceted_shard(g, (math.cos(a) * rr, 0.15, math.sin(a) * rr), 0.28 if i == 0 else 0.2, h,
                       6, 0.16 * math.sin(a), -0.16 * math.cos(a), a, body, R["ice"])
    _env_clips(rm, ["Body"], sway_amp=0.003, dead_tilt=-0.35, dead_sink=0.2)
    return rm


def build_lava_vent():
    rm, R = _new_model("lava_vent", "nature", 1508)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.8, 0), root)
    g = rm.geo
    g.add_revolve([(1.55, 0.0), (1.15, 0.85), (0.78, 1.15), (0.62, 1.1), (0.5, 0.55)], 18, W, body,
                  region=R["rock_dark"])
    g.add_sphere((0, 0.72, 0), 0.72, W, body, rings=8, segs=16, scale=(1.0, 0.22, 1.0), region=R["ember"])
    for i in range(7):
        a = i * 0.9
        pts = [(math.cos(a) * 0.7, 1.1, math.sin(a) * 0.7),
               (math.cos(a) * 1.15, 0.55, math.sin(a) * 1.15),
               (math.cos(a + 0.08) * 1.65, 0.05, math.sin(a + 0.08) * 1.65)]
        g.add_tube(pts, [0.12, 0.1, 0.14], 7, W, body, region=R["ember"])
    for i in range(12):
        a = i * 0.55
        _faceted_shard(g, (math.cos(a) * 1.5, 0, math.sin(a) * 1.5), 0.18, 0.45 + 0.2 * (i % 3), 5, 0, 0.2, a, root, R["rock_dark"])
    _env_clips(rm, ["Body"], sway_amp=0.004, dead_tilt=-0.2, dead_sink=0.18)
    return rm


def build_stone_bridge_segment():
    rm, R = _new_model("stone_bridge_segment", "nature", 1509)
    root = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo
    for sx in (-1, 1):
        _box(g, (sx * 1.35, 0.45, 0), (0.65, 0.9, 1.9), root, R, "stone")
    for i in range(11):
        x = -1.5 + i * 0.3
        arch_y = 0.35 + 0.52 * (1.0 - (x / 1.5) ** 2)
        _box(g, (x, arch_y, 0), (0.32, 0.22, 1.85), root, R, "stone", r=0.03)
        _box(g, (x, 0.92, 0), (0.31, 0.12, 1.78), root, R, "stone", r=0.02)
    for sz in (-1, 1):
        for i in range(7):
            _box(g, (-1.35 + i * 0.45, 1.22, sz * 0.86), (0.4, 0.48, 0.18), root, R, "stone", r=0.03)
        for x in (-1.55, 0.0, 1.55):
            _box(g, (x, 1.28, sz * 0.86), (0.26, 0.62, 0.26), root, R, "rock_dark", r=0.03)
    _env_clips(rm, [], sway_amp=0.0)
    return rm


def build_fallen_log():
    rm, R = _new_model("fallen_log", "nature", 1510)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.25, 0), root)
    g = rm.geo
    with g.push(mat_translate(0, 0.32, 0) @ mat_rot_z(math.pi * 0.5) @ mat_rot_y(0.18)):
        g.add_revolve([(0.34, -1.45), (0.3, 0.0), (0.26, 1.45)], 14, W, body, region=R["bark"], cap_top=True, cap_bottom=True)
    for i in range(5):
        x = -0.95 + i * 0.48
        _foliage_blob(g, (x, 0.56, 0.05 * (i % 2)), (0.32, 0.09, 0.24), W, body, "moss", R, seed=120 + i)
    for i in range(7):
        x = -1.0 + i * 0.32
        g.add_tube([(x, 0.48, 0.24), (x, 0.66 + 0.04 * (i % 2), 0.26)], [0.025, 0.02], 6, W, body, region=R["wood_cut"])
        g.add_sphere((x, 0.68 + 0.04 * (i % 2), 0.26), 0.09, W, body, rings=6, segs=9, scale=(1, 0.45, 1), region=R["flower_red"])
    _env_clips(rm, ["Body"], sway_amp=0.0, dead_tilt=-0.2, dead_sink=0.1)
    return rm


def build_reed_cluster():
    rm, R = _new_model("reed_cluster", "nature", 1511)
    root = rm.add_joint("Root", (0, 0, 0))
    top = rm.add_joint("Top", (0, 0.7, 0), root)
    g = rm.geo
    rng = np.random.default_rng(151)
    for i in range(22):
        a = rng.uniform(0, math.pi * 2)
        r = rng.uniform(0.05, 0.68)
        x, z = math.cos(a) * r, math.sin(a) * r
        h = rng.uniform(0.9, 1.65)
        lean_x, lean_z = rng.uniform(-0.18, 0.18), rng.uniform(-0.18, 0.18)
        g.add_tube([(x, 0, z), (x + lean_x * 0.5, h * 0.5, z + lean_z * 0.5), (x + lean_x, h, z + lean_z)],
                   [0.018, 0.015, 0.01], 5, W, top, region=R["leaves_willow"])
        if i % 3 == 0:
            g.add_tube([(x + lean_x * 0.92, h - 0.26, z + lean_z * 0.92), (x + lean_x, h - 0.04, z + lean_z)],
                       [0.038, 0.034], 7, W, top, region=R["bark"])
        _slab(g, (x + lean_x * 0.5 + 0.05, h * 0.42, z), (0.04, h * 0.55, 0.015), top, R,
              "leaves_light", rot=mat_rot_z(0.35 if i % 2 else -0.35), r=0.004, bevel=1)
    _env_clips(rm, ["Top"], sway_amp=0.045, period=3.6, dead_tilt=-0.7, dead_sink=0.35)
    return rm


def build_flower_meadow():
    rm, R = _new_model("flower_meadow", "nature", 1512)
    root = rm.add_joint("Root", (0, 0, 0))
    top = rm.add_joint("Top", (0, 0.12, 0), root)
    g = rm.geo
    rng = np.random.default_rng(152)
    _foliage_blob(g, (0, 0.02, 0), (1.05, 0.07, 0.95), W, root, "moss", R, seed=155)
    cols = [R["flower_red"], R["leaves_gold"], R["leaves_light"], R["crystal_purple"]]
    for i in range(30):
        a = rng.uniform(0, math.pi * 2)
        r = math.sqrt(rng.uniform(0.0, 1.0)) * 0.95
        x, z = math.cos(a) * r, math.sin(a) * r
        h = rng.uniform(0.18, 0.42)
        g.add_tube([(x, 0.02, z), (x, h, z)], [0.01, 0.008], 4, W, top, region=R["leaves_green"])
        g.add_sphere((x, h + 0.02, z), 0.055, W, top, rings=5, segs=8, scale=(1.2, 0.6, 1.2), region=cols[i % 4])
        _foliage_blob(g, (x * 0.98, 0.06, z * 0.98), (0.1, 0.03, 0.09), W, top, "leaves_light", R, seed=170 + i)
    _env_clips(rm, ["Top"], sway_amp=0.03, period=3.8, dead_tilt=-0.5, dead_sink=0.12)
    return rm


TERRAIN_PROP_BUILDERS = {
    "cliff_wall": build_cliff_wall,
    "rock_spire": build_rock_spire,
    "boulder_cluster": build_boulder_cluster,
    "stone_arch": build_stone_arch,
    "ancient_obelisk": build_ancient_obelisk,
    "crystal_cluster_large": build_crystal_cluster_large,
    "ice_spire_cluster": build_ice_spire_cluster,
    "lava_vent": build_lava_vent,
    "stone_bridge_segment": build_stone_bridge_segment,
    "fallen_log": build_fallen_log,
    "reed_cluster": build_reed_cluster,
    "flower_meadow": build_flower_meadow,
}

# model_kind -> (zh, en, category_tag, blocks_path, collision_radius, default_scale, walkable_top)
TERRAIN_PROP_META = {
    "cliff_wall": ("岩壁断块", "Cliff Wall", "cliff_prop", True, 1.4, 1.0, False),
    "rock_spire": ("尖岩柱", "Rock Spire", "cliff_prop", True, 0.9, 1.0, False),
    "boulder_cluster": ("巨砾群", "Boulder Cluster", "cliff_prop", True, 1.15, 1.0, False),
    "stone_arch": ("巨石拱门", "Stone Arch", "terrain_feature", True, 1.5, 1.0, False),
    "ancient_obelisk": ("古代方尖碑", "Ancient Obelisk", "structure_prop", True, 0.6, 1.0, False),
    "crystal_cluster_large": ("巨型晶簇", "Large Crystal Cluster", "crystal", True, 0.85, 1.0, False),
    "ice_spire_cluster": ("冰锥簇", "Ice Spire Cluster", "ice_prop", True, 0.85, 1.0, False),
    "lava_vent": ("熔岩喷口", "Lava Vent", "lava_prop", True, 1.3, 1.0, False),
    "stone_bridge_segment": ("石拱桥", "Stone Bridge", "bridge", False, 0.5, 1.0, True),
    "fallen_log": ("倒木与菌群", "Fallen Log", "foliage", False, 0.3, 1.0, False),
    "reed_cluster": ("芦苇丛", "Reed Cluster", "foliage", False, 0.2, 1.0, False),
    "flower_meadow": ("野花地被", "Wildflower Patch", "foliage", False, 0.1, 1.0, False),
}


# ---------------------------------------------------------------------------
# 12 destructibles
# ---------------------------------------------------------------------------

DESTRUCTIBLE_SPECS = {
    "powder_keg": {"zh": "烈性火药桶", "en": "Volatile Powder Keg", "hp": 65, "armor": 0, "armor_type": "light",
                   "radius": 0.55, "scale": 1.0, "block": True, "sight": False, "expl_r": 4.8, "expl_d": 160,
                   "sfx_death": "sound.base.fire", "cat": "explosive"},
    "ironbound_chest": {"zh": "铁箍宝箱", "en": "Ironbound Chest", "hp": 220, "armor": 5, "armor_type": "heavy",
                        "radius": 0.85, "scale": 1.0, "block": True, "sight": False, "loot": "loot.creep.common",
                        "sfx_death": "sound.base.gold", "cat": "treasure"},
    "wooden_crate": {"zh": "木货箱堆", "en": "Cargo Crates", "hp": 110, "armor": 1, "armor_type": "medium",
                     "radius": 0.85, "scale": 1.0, "block": True, "sight": False, "lumber": 15,
                     "loot": "loot.creep.common", "cat": "supply"},
    "ceramic_urn": {"zh": "彩绘陶罐群", "en": "Ceramic Urns", "hp": 40, "armor": 0, "armor_type": "light",
                    "radius": 0.65, "scale": 1.0, "block": False, "sight": False, "loot": "loot.creep.common", "cat": "breakable"},
    "stone_sarcophagus": {"zh": "古代石棺", "en": "Stone Sarcophagus", "hp": 380, "armor": 8, "armor_type": "fortified",
                          "radius": 1.1, "scale": 1.0, "block": True, "sight": False, "loot": "loot.boss.warlord",
                          "cat": "treasure"},
    "siege_barricade": {"zh": "尖刺拒马", "en": "Spiked Barricade", "hp": 420, "armor": 6, "armor_type": "fortified",
                        "radius": 1.35, "scale": 1.0, "block": True, "sight": False, "lumber": 25, "cat": "defense"},
    "crystal_ore_node": {"zh": "富晶矿脉", "en": "Crystal Ore Vein", "hp": 360, "armor": 4, "armor_type": "heavy",
                         "radius": 0.95, "scale": 1.0, "block": True, "sight": False, "loot": "loot.dungeon.normal",
                         "cat": "resource"},
    "plague_cauldron": {"zh": "瘟疫坩埚", "en": "Plague Cauldron", "hp": 90, "armor": 1, "armor_type": "medium",
                        "radius": 0.7, "scale": 1.0, "block": True, "sight": False, "expl_r": 4.2, "expl_d": 95,
                        "sfx_death": "sound.base.spell", "cat": "explosive"},
    "ice_wall_segment": {"zh": "寒冰壁垒", "en": "Ice Barricade", "hp": 680, "armor": 12, "armor_type": "fortified",
                         "radius": 1.5, "scale": 1.0, "block": True, "sight": True, "cat": "defense"},
    "bone_totem": {"zh": "兽骨图腾", "en": "Bone Totem", "hp": 150, "armor": 2, "armor_type": "medium",
                   "radius": 0.55, "scale": 1.0, "block": True, "sight": False, "cat": "prop"},
    "haystack_bale": {"zh": "草垛捆堆", "en": "Haystack Bales", "hp": 85, "armor": 0, "armor_type": "light",
                      "radius": 0.95, "scale": 1.0, "block": True, "sight": False, "lumber": 20, "cat": "supply"},
    "ancient_relic_vault": {"zh": "古代秘宝库", "en": "Ancient Relic Vault", "hp": 950, "armor": 16, "armor_type": "fortified",
                            "radius": 1.35, "scale": 1.0, "block": True, "sight": True, "loot": "loot.dungeon.heroic",
                            "cat": "treasure"},
}


def _skull(g, center, s, wt, R):
    x, y, z = center
    g.add_sphere((x, y, z), s, W, wt, rings=8, segs=10, scale=(1.0, 0.88, 0.92), region=R["bone"])
    _box(g, (x, y - s * 0.62, z + s * 0.12), (s * 1.1, s * 0.55, s * 0.9), wt, R, "bone", r=s * 0.15)
    for sx in (-1, 1):
        g.add_sphere((x + sx * s * 0.36, y + s * 0.05, z + s * 0.78), s * 0.24, W, wt, rings=5, segs=7, region=R["stone_dark"])


def build_powder_keg():
    rm, R = _new_model("powder_keg", "building", 1601)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.4, 0), root)
    g = rm.geo
    _barrel(g, (0, 0.0, 0), body, R, r=0.52, h=1.15, key="plank")
    for y in (0.26, 0.88):
        g.add_torus((0, y, 0), 0.53, 0.032, (0, 1, 0), W, body, segs_R=20, segs_r=6, region=R["cloth_red"])
    g.add_tube([(0, 1.15, 0), (0.12, 1.32, 0.06), (0.24, 1.28, 0.12)], [0.025, 0.02, 0.015], 6, W, body, region=R["timber"])
    g.add_sphere((0.24, 1.3, 0.12), 0.055, W, body, rings=5, segs=7, region=R["ember"])
    _skull(g, (0, 0.64, 0.5), 0.14, body, R)
    _barrel(g, (0.72, 0.0, 0.32), root, R, r=0.28, h=0.62, key="timber")
    _sack(g, (-0.68, 0, 0.35), root, R, s=0.32)
    _env_clips(rm, ["Body"], sway_amp=0.012, dead_tilt=-0.75, dead_sink=0.25)
    return rm


def build_ironbound_chest():
    rm, R = _new_model("ironbound_chest", "building", 1602)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.4, 0), root)
    lid = rm.add_joint("Top", (0, 0.72, 0), body)
    g = rm.geo
    _box(g, (0, 0.34, 0), (1.45, 0.62, 0.95), body, R, "plank", r=0.04)

    def dome(u, v):
        a = v * math.pi
        return ((u - 0.5) * 1.5, 0.64 + math.sin(a) * 0.38, math.cos(a) * 0.49)

    g.add_surface(dome, None, 8, 14, W, lid, region=R["plank"])
    for x in (-0.52, 0.0, 0.52):
        for zz in (-0.49, 0.49):
            _box(g, (x, 0.34, zz), (0.1, 0.64, 0.05), body, R, "iron")
        for i in range(9):
            a = i * math.pi / 8
            _slab(g, (x, 0.66 + math.sin(a) * 0.4, math.cos(a) * 0.51), (0.1, 0.12, 0.06), lid, R,
                  "iron", rot=mat_rot_x(a - math.pi * 0.5), r=0.01)
    _box(g, (0, 0.62, 0.5), (0.24, 0.3, 0.08), body, R, "gold")
    g.add_sphere((0, 0.58, 0.56), 0.055, W, body, rings=5, segs=8, region=R["crystal"])
    for i in range(8):
        x = -0.5 + i * 0.14
        g.add_revolve([(0.07, -0.012), (0.07, 0.012)], 10, W, root, region=R["gold"],
                      center=(x, 0.03 + (i % 2) * 0.02, 0.62 + 0.08 * math.sin(i * 2)))
    _env_clips(rm, ["Body", "Top"], sway_amp=0.01, dead_tilt=-0.45, dead_sink=0.22)
    return rm


def build_wooden_crate():
    rm, R = _new_model("wooden_crate", "building", 1603)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.6, 0), root)
    g = rm.geo
    _crate(g, (-0.38, 0, -0.25), body, R, s=0.85, yaw=0.06)
    _crate(g, (0.48, 0, -0.18), body, R, s=0.78, yaw=-0.12)
    _crate(g, (0.05, 0.85, -0.2), body, R, s=0.7, yaw=0.28)
    _crate(g, (-0.15, 0, 0.68), body, R, s=0.62, yaw=-0.2)
    _barrel(g, (0.95, 0, 0.55), root, R, r=0.3, h=0.72, key="plank")
    _sack(g, (-0.88, 0, 0.55), root, R, s=0.34)
    _env_clips(rm, ["Body"], sway_amp=0.01, dead_tilt=-0.4, dead_sink=0.22)
    return rm


def build_ceramic_urn():
    rm, R = _new_model("ceramic_urn", "building", 1604)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.4, 0), root)
    g = rm.geo
    specs = [(0.0, -0.1, 0.42, 1.15), (-0.58, 0.3, 0.3, 0.82), (0.58, 0.28, 0.32, 0.92), (0.25, -0.58, 0.26, 0.7)]
    for i, (x, z, r, h) in enumerate(specs):
        prof = [(r * 0.55, 0), (r * 0.9, h * 0.22), (r, h * 0.5), (r * 0.72, h * 0.78), (r * 0.52, h * 0.88), (r * 0.66, h)]
        g.add_revolve(prof, 16, W, body, region=R["roof_warm" if i % 2 else "copper"], center=(x, 0, z))
        g.add_torus((x, h, z), r * 0.62, 0.03, (0, 1, 0), W, body, segs_R=16, segs_r=5, region=R["gold"])
        for sx in (-1, 1):
            with g.push(mat_translate(x + sx * r * 0.62, h * 0.78, z) @ mat_rot_y(math.pi * 0.5)):
                g.add_torus((0, 0, 0), r * 0.24, 0.028, (0, 0, 1), W, body, segs_R=12, segs_r=5, arc=math.pi * 1.3, region=R["gold"])
    for i in range(8):
        a = i * 0.8
        _slab(g, (math.cos(a) * 0.95, 0.03, math.sin(a) * 0.85), (0.2, 0.04, 0.14), root, R, "roof_warm", rot=mat_rot_y(a), r=0.01)
    _env_clips(rm, ["Body"], sway_amp=0.02, dead_tilt=-0.65, dead_sink=0.28)
    return rm


def build_stone_sarcophagus():
    rm, R = _new_model("stone_sarcophagus", "building", 1605)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.5, 0), root)
    lid = rm.add_joint("Top", (0, 0.9, 0), body)
    g = rm.geo
    _box(g, (0, 0.12, 0), (2.3, 0.24, 1.2), root, R, "stone")
    _box(g, (0, 0.5, 0), (2.0, 0.52, 0.95), body, R, "stone")
    _slab(g, (0, 0.86, 0), (2.14, 0.22, 1.08), lid, R, "stone_dark")
    g.add_sphere((-0.62, 1.04, 0), 0.18, W, lid, rings=8, segs=10, region=R["stone"])
    _slab(g, (0.12, 1.03, 0), (1.15, 0.14, 0.42), lid, R, "stone")
    for x in (-0.78, 0.78):
        _box(g, (x, 0.56, 0.49), (0.12, 0.5, 0.05), body, R, "gold")
        _box(g, (x, 0.56, -0.49), (0.12, 0.5, 0.05), body, R, "gold")
    _env_clips(rm, ["Body", "Top"], sway_amp=0.004, dead_tilt=-0.28, dead_sink=0.18)
    return rm


def build_siege_barricade():
    rm, R = _new_model("siege_barricade", "building", 1606)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.6, 0), root)
    g = rm.geo
    for x in (-1.25, 0.0, 1.25):
        for s in (-1, 1):
            p0 = (x, 0.0, s * 0.78)
            p1 = (x, 1.35, -s * 0.52)
            tip = (x, 1.58, -s * 0.68)
            g.add_tube([p0, p1], [0.095, 0.075], 8, W, body, region=R["timber"])
            g.add_tube([p1, tip], [0.075, 0.01], 8, W, body, region=R["plank"])
    for z, y in ((-0.25, 0.52), (0.25, 0.68)):
        g.add_tube([(-1.7, y, z), (1.7, y, z)], [0.11, 0.11], 10, W, body, region=R["timber"])
    for i in range(9):
        x = -1.4 + i * 0.35
        g.add_tube([(x, 0.55, 0.0), (x, 1.05, 0.48)], [0.035, 0.006], 6, W, body, region=R["iron"])
    for sx in (-1, 1):
        _sack(g, (sx * 1.35, 0, 0.15), root, R, s=0.4)
    _env_clips(rm, ["Body"], sway_amp=0.006, dead_tilt=-0.35, dead_sink=0.25)
    return rm


def build_crystal_ore_node():
    rm, R = _new_model("crystal_ore_node", "building", 1607)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.6, 0), root)
    g = rm.geo
    for i in range(5):
        a = i * 1.25
        _foliage_blob(g, (math.cos(a) * 0.45, 0.38, math.sin(a) * 0.45), (0.58, 0.48, 0.55), W, body,
                      "stone_dark", R, seed=190 + i)
    for i in range(11):
        a = i * 2.4
        rr = 0.25 + (i % 3) * 0.22
        _faceted_shard(g, (math.cos(a) * rr, 0.45, math.sin(a) * rr), 0.14 + 0.03 * (i % 2),
                       0.65 + 0.22 * (i % 4), 5, 0.35 * math.sin(a), -0.35 * math.cos(a), a,
                       body, R["gold" if i % 3 == 0 else "crystal"])
    _env_clips(rm, ["Body"], sway_amp=0.005, dead_tilt=-0.4, dead_sink=0.2)
    return rm


def build_plague_cauldron():
    rm, R = _new_model("plague_cauldron", "building", 1608)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.5, 0), root)
    g = rm.geo
    g.add_revolve([(0.34, 0.18), (0.68, 0.38), (0.74, 0.72), (0.62, 0.98), (0.7, 1.02)], 20, W, body, region=R["iron"])
    g.add_sphere((0, 0.92, 0), 0.62, W, body, rings=8, segs=18, scale=(1, 0.12, 1), region=R["cloth_green"])
    for i in range(3):
        a = i * 2.09
        _beam(g, (math.cos(a) * 0.62, 0.0, math.sin(a) * 0.62), (math.cos(a) * 0.42, 0.42, math.sin(a) * 0.42), 0.05, root, R, "iron")
    for i in range(6):
        a = i * 1.1
        g.add_sphere((math.cos(a) * 0.3, 1.02 + 0.05 * (i % 2), math.sin(a) * 0.3), 0.1, W, body,
                     rings=6, segs=8, region=R["cloth_green"])
    _skull(g, (0, 0.62, 0.7), 0.14, body, R)
    _beam(g, (0.35, 0.88, -0.2), (0.75, 1.65, -0.45), 0.03, body, R, "timber")
    _env_clips(rm, ["Body"], sway_amp=0.016, dead_tilt=-0.75, dead_sink=0.25)
    return rm


def build_ice_wall_segment():
    rm, R = _new_model("ice_wall_segment", "building", 1609)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.0, 0), root)
    g = rm.geo
    for row in range(4):
        for i in range(5):
            x = -1.6 + i * 0.8 + (0.38 if row % 2 else 0)
            if abs(x) > 1.85:
                continue
            _box(g, (x, 0.28 + row * 0.5, 0), (0.78, 0.5, 0.72), body, R, "ice", r=0.06)
    for i in range(7):
        x = -1.75 + i * 0.58
        _faceted_shard(g, (x, 2.2, 0), 0.24, 0.75 + 0.3 * (i % 3), 6, 0, 0, 0.4, body, R["ice"])
        g.add_tube([(x, 2.05, 0.38), (x, 1.58 - 0.12 * (i % 2), 0.38)], [0.07, 0.01], 6, W, body, region=R["ice"])
    _env_clips(rm, ["Body"], sway_amp=0.004, dead_tilt=-0.32, dead_sink=0.2)
    return rm


def build_bone_totem():
    rm, R = _new_model("bone_totem", "building", 1610)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.0, 0), root)
    g = rm.geo
    _beam(g, (0, 0, 0), (0, 2.8, 0), 0.11, body, R, "timber")
    for i, y in enumerate((0.65, 1.3, 1.95)):
        _skull(g, (0, y, 0.06), 0.26 - i * 0.02, body, R)
        for sx in (-1, 1):
            pts = [(sx * 0.2, y + 0.1, 0), (sx * 0.55, y + 0.32, 0.05), (sx * 0.62, y + 0.62, 0.02)]
            g.add_tube(pts, [0.06, 0.045, 0.01], 7, W, body, region=R["bone"])
    _skull(g, (0, 2.85, 0), 0.34, body, R)
    for sx in (-1, 1):
        g.add_tube([(sx * 0.24, 2.95, 0), (sx * 0.72, 3.22, -0.05), (sx * 0.9, 3.65, 0.05)],
                   [0.085, 0.06, 0.015], 8, W, body, region=R["bone"])
    _banner(g, (0.15, 1.4, -0.05), body, R, "cloth_red", w=0.4, h=1.0)
    for i in range(6):
        a = i * 1.05
        g.add_sphere((math.cos(a) * 0.45, 0.07, math.sin(a) * 0.45), 0.12, W, root, rings=5, segs=7, region=R["bone"])
    _env_clips(rm, ["Body"], sway_amp=0.018, dead_tilt=-0.85, dead_sink=0.28)
    return rm


def build_haystack_bale():
    rm, R = _new_model("haystack_bale", "building", 1611)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.5, 0), root)
    g = rm.geo
    g.add_revolve([(1.05, 0.0), (0.95, 0.65), (0.45, 1.45), (0.03, 1.95)], 16, W, body, region=R["hay"])
    for x, z in ((-1.05, 0.35), (1.0, 0.42)):
        with g.push(mat_translate(x, 0.42, z) @ mat_rot_z(math.pi * 0.5)):
            g.add_revolve([(0.42, -0.5), (0.42, 0.5)], 16, W, body, region=R["hay"])
        for dx in (-0.28, 0.28):
            g.add_torus((x + dx, 0.42, z), 0.43, 0.02, (1, 0, 0), W, body, segs_R=18, segs_r=5, region=R["timber"])
    _beam(g, (0.85, 0.05, 0.95), (0.45, 1.65, 0.55), 0.03, body, R, "timber")
    for i in range(3):
        _beam(g, (0.75 + i * 0.1, 1.58, 0.57), (0.68 + i * 0.1, 1.92, 0.5), 0.014, body, R, "iron")
    _env_clips(rm, ["Body"], sway_amp=0.012, dead_tilt=-0.45, dead_sink=0.25)
    return rm


def build_ancient_relic_vault():
    rm, R = _new_model("ancient_relic_vault", "building", 1612)
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 1.2, 0), root)
    top = rm.add_joint("Top", (0, 2.5, 0), body)
    g = rm.geo
    _box(g, (0, 0.16, 0), (2.7, 0.32, 2.1), root, R, "stone_dark")
    _box(g, (0, 1.35, 0), (2.1, 2.05, 1.5), body, R, "stone")
    _slab(g, (0, 2.5, 0), (2.45, 0.26, 1.85), top, R, "stone_dark")
    for sx in (-1, 1):
        for sz in (-1, 1):
            g.add_revolve([(0.2, 0), (0.18, 2.1)], 10, W, body, region=R["stone_dark"], center=(sx * 1.05, 0.3, sz * 0.78), cap_top=True)
            _faceted_shard(g, (sx * 1.05, 2.62, sz * 0.78), 0.18, 0.55, 5, 0, 0, 0, top, R["crystal"])
    for sx in (-1, 1):
        _box(g, (sx * 0.4, 1.22, 0.78), (0.78, 1.82, 0.1), body, R, "gold", r=0.02)
    g.add_sphere((0, 1.4, 0.92), 0.24, W, body, rings=10, segs=14, scale=(1, 1, 0.45), region=R["crystal_purple"])
    _cone_roof(g, (0, 2.64, 0), 1.35, 0.95, top, R, "gold")
    _faceted_shard(g, (0, 3.55, 0), 0.22, 0.7, 6, 0, 0, 0, top, R["crystal"])
    _env_clips(rm, ["Body", "Top"], sway_amp=0.005, dead_tilt=-0.2, dead_sink=0.2)
    return rm


DESTRUCTIBLE_BUILDERS = {
    "powder_keg": build_powder_keg,
    "ironbound_chest": build_ironbound_chest,
    "wooden_crate": build_wooden_crate,
    "ceramic_urn": build_ceramic_urn,
    "stone_sarcophagus": build_stone_sarcophagus,
    "siege_barricade": build_siege_barricade,
    "crystal_ore_node": build_crystal_ore_node,
    "plague_cauldron": build_plague_cauldron,
    "ice_wall_segment": build_ice_wall_segment,
    "bone_totem": build_bone_totem,
    "haystack_bale": build_haystack_bale,
    "ancient_relic_vault": build_ancient_relic_vault,
}


# ---------------------------------------------------------------------------
# Registries & prototype metadata (single source of truth for generator + patcher)
# ---------------------------------------------------------------------------

BUILDING_SPECS = {
    "castle_keep": {"zh": "皇家城堡", "en": "Royal Keep", "cat": "hall", "hp": 2600, "armor": 12, "gold": 380, "lumber": 260,
                    "food": 16, "build_time": 8.0, "radius": 1.85, "attack": 0, "range": 0.5},
    "watchtower": {"zh": "哨卫箭塔", "en": "Watchtower", "cat": "defense", "hp": 720, "armor": 6, "gold": 140, "lumber": 50,
                   "food": 0, "build_time": 4.5, "radius": 1.15, "attack": 22, "range": 10.0, "proj": 18.0, "cooldown": 1.25},
    "mage_tower": {"zh": "奥术法师塔", "en": "Mage Tower", "cat": "defense", "hp": 680, "armor": 5, "gold": 190, "lumber": 80,
                   "food": 0, "build_time": 5.5, "radius": 1.15, "attack": 34, "range": 11.0, "proj": 14.0, "cooldown": 1.5,
                   "damage_type": "magic"},
    "lumber_mill": {"zh": "伐木场", "en": "Lumber Mill", "cat": "economy", "hp": 850, "armor": 4, "gold": 120, "lumber": 45,
                    "food": 0, "build_time": 4.0, "radius": 1.65, "attack": 0, "range": 0.5},
    "arcane_sanctum": {"zh": "奥术圣殿", "en": "Arcane Sanctum", "cat": "arcane", "hp": 1150, "armor": 7, "gold": 240, "lumber": 140,
                       "food": 4, "build_time": 7.0, "radius": 1.95, "attack": 0, "range": 0.5},
    "frost_citadel": {"zh": "寒冰要塞", "en": "Frost Citadel", "cat": "hall", "hp": 2900, "armor": 14, "gold": 450, "lumber": 280,
                      "food": 18, "build_time": 9.0, "radius": 1.95, "attack": 28, "range": 9.5, "proj": 16.0, "cooldown": 1.6,
                      "damage_type": "magic"},
    "dwarven_hall": {"zh": "矮人炉堡", "en": "Dwarven Forge Hall", "cat": "craft", "hp": 1850, "armor": 11, "gold": 260, "lumber": 160,
                     "food": 4, "build_time": 6.5, "radius": 1.85, "attack": 0, "range": 0.5},
    "goblin_workshop": {"zh": "地精工坊", "en": "Goblin Workshop", "cat": "workshop", "hp": 950, "armor": 4, "gold": 210, "lumber": 95,
                        "food": 0, "build_time": 5.0, "radius": 1.65, "attack": 0, "range": 0.5},
}

BUILDING_BUILDERS = {
    "castle_keep": build_castle_keep,
    "watchtower": build_watchtower,
    "mage_tower": build_mage_tower,
    "lumber_mill": build_lumber_mill,
    "arcane_sanctum": build_arcane_sanctum,
    "frost_citadel": build_frost_citadel,
    "dwarven_hall": build_dwarven_hall,
    "goblin_workshop": build_goblin_workshop,
}

TREE_BUILDERS = {k: (lambda c=dict(v, key=k): build_tree_variant(c)) for k, v in TREE_CONFIGS.items()}

# Existing models that previously had no ObjectDB doodad prototype.
LEGACY_DOODAD_META = {
    "bush": ("灌木丛", "Shrub Cluster", "foliage", False, 0.25, 0.9, False),
    "dead_tree": ("枯死树", "Dead Tree", "foliage", True, 0.4, 0.95, False),
    "crystal": ("秘法水晶簇", "Arcane Crystal Cluster", "crystal", True, 0.55, 1.0, False),
    "mushroom": ("巨型蘑菇群", "Mushroom Cluster", "foliage", False, 0.3, 0.9, False),
    "ruins_wall": ("遗迹断墙", "Ruins Wall", "structure_prop", True, 1.1, 1.0, False),
    "wood_fence": ("木栅栏", "Wooden Fence", "structure_prop", True, 1.0, 1.0, False),
}


def doodad_prototype_entries():
    """Return list of (proto_id, model_kind, fields, zh, en) for all new + legacy doodads."""
    out = []
    for k, cfg in TREE_CONFIGS.items():
        out.append((f"doodad.base.{k}", k, {
            "name_key": f"str.doodad.{k}", "model_kind": k, "category_tag": "foliage",
            "color_hex": "#ffffff", "default_scale": 1.0, "min_scale": 0.8, "max_scale": 1.35,
            "random_yaw": True, "blocks_path": True, "collision_radius": 0.58 if k == "giant_redwood" else 0.46,
        }, cfg["zh"], cfg["en"]))
    for k, (zh, en, cat, block, rad, sc, walk_top) in TERRAIN_PROP_META.items():
        out.append((f"doodad.base.{k}", k, {
            "name_key": f"str.doodad.{k}", "model_kind": k, "category_tag": cat,
            "color_hex": "#ffffff", "default_scale": sc, "min_scale": 0.75, "max_scale": 1.4,
            "random_yaw": k != "stone_bridge_segment", "blocks_path": block, "collision_radius": rad,
            "walkable_top": walk_top,
        }, zh, en))
    for k, (zh, en, cat, block, rad, sc, walk_top) in LEGACY_DOODAD_META.items():
        out.append((f"doodad.base.{k}", k, {
            "name_key": f"str.doodad.{k}", "model_kind": k, "category_tag": cat,
            "color_hex": "#ffffff", "default_scale": sc, "min_scale": 0.75, "max_scale": 1.35,
            "random_yaw": k != "wood_fence", "blocks_path": block, "collision_radius": rad,
            "walkable_top": walk_top,
        }, zh, en))
    return out


def destructible_prototype_entries():
    """Return list of (proto_id, model_kind, fields, zh, en), including 2 harvestable new trees."""
    out = []
    for k, s in DESTRUCTIBLE_SPECS.items():
        fields = {
            "name_key": f"str.destructible.{k}", "model_kind": k, "color_hex": "#ffffff",
            "scale": float(s["scale"]), "max_hp": float(s["hp"]), "armor": float(s["armor"]),
            "armor_type": s["armor_type"], "collision_radius": s["radius"],
            "blocks_path": s["block"], "blocks_sight": s["sight"],
            "lumber_yield": int(s.get("lumber", 0)),
            "sfx_hit": "sound.base.hit", "sfx_death": s.get("sfx_death", "sound.base.death"),
        }
        if s.get("loot"):
            fields["loot_table"] = s["loot"]
        if s.get("expl_r"):
            fields["explosion_radius"] = float(s["expl_r"])
            fields["explosion_damage"] = float(s["expl_d"])
        out.append((f"destructible.base.{k}", k, fields, s["zh"], s["en"]))
    for k, hp, lumber, zh, en in (
        ("giant_redwood", 180, 120, "可采伐红杉", "Harvestable Redwood"),
        ("snowy_pine", 110, 80, "可采伐雪松", "Harvestable Spruce"),
    ):
        out.append((f"destructible.base.harvest_{k}", k, {
            "name_key": f"str.destructible.harvest_{k}", "model_kind": k, "color_hex": "#ffffff",
            "scale": 1.0, "max_hp": float(hp), "armor": 0.0, "armor_type": "light",
            "collision_radius": 0.6, "blocks_path": True, "blocks_sight": True, "lumber_yield": lumber,
            "sfx_hit": "sound.base.hit", "sfx_death": "sound.base.death",
        }, zh, en))
    return out


def building_prototype_entries():
    """Return list of (proto_id, model_kind, fields, zh, en) for placeable RTS buildings."""
    out = []
    for k, s in BUILDING_SPECS.items():
        fields = {
            "name_key": f"str.unit.{k}", "model_kind": k, "scale": 1.0, "color_hex": "#ffffff",
            "max_hp": float(s["hp"]), "armor": float(s["armor"]), "armor_type": "fortified",
            "move_speed": 0.0, "collision_radius": s["radius"],
            "attack_damage": float(s["attack"]), "attack_range": float(s["range"]),
            "attack_cooldown": float(s.get("cooldown", 1.2)), "acquire_range": max(0.5, float(s["range"]) + 1.0),
            "projectile_speed": float(s.get("proj", 0.0)), "damage_type": s.get("damage_type", "normal"),
            "gold_cost": s["gold"], "lumber_cost": s["lumber"], "food_provided": s["food"],
            "build_time": float(s["build_time"]), "is_structure": True, "sight_range": 12.0,
            "bounty_gold": 30, "sfx_attack": "sound.base.spell", "sfx_death": "sound.base.death",
        }
        out.append((f"unit.building.{k}", k, fields, s["zh"], s["en"]))
    return out
