"""HD building & NPC models for the demo battlefield (town hall, barracks, farm, gold mine,
goblin shop, blacksmith, quartermaster depot, peasant, quest elder).

The demo map previously borrowed ``tower`` / ``footman`` art for every structure and NPC, so a
town hall rendered as a guard tower. These builders give each prototype its own silhouette:

  town_hall       stone plinth, timber-framed two-storey hall, gable roof, bell tower, banner
  barracks        long drill hall, thatch roof, shield row, weapon rack, training dummy
  farm            ploughed field, crop rows, scarecrow, hay bales, tool shed
  gold_mine       rock mound, timber adit portal, rails + ore cart, lanterns, gold veins
  goblin_shop     striped market stall, crates, barrels, hanging coin sign
  blacksmith      stone forge with chimney, anvil, quench barrel, grindstone, weapon rack
  quartermaster   canvas supply depot, stacked crates, barrels, ledger table
  peasant         cloth tunic worker with straw hat and pitchfork
  quest_elder     robed elder with hood, long beard and staff

All models are deterministic skinned GLBs with the standard Idle/Move/Attack/Cast/Dead clip set and
an embedded PBR atlas, so they drop straight into ``assets/wce_hd_art.wmap``.
"""
from __future__ import annotations

import math

import numpy as np
from PIL import Image

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate
from materials import (
    Atlas,
    make_bone,
    make_cloth,
    make_fur,
    make_gold,
    make_granite,
    make_leather,
    make_skin,
    make_steel,
    make_stone,
    make_wood,
)
from hd_common import (
    WHITE as W,
    RigSpec,
    add_armored_arm,
    add_hand,
    add_leg,
    add_muscle_limb,
    add_torso,
    blend2,
    create_biped_rig,
    ground_clamp_clip,
)
from hd_models import _apply_hd_clips, add_skull_head
from class_models import add_hood_shell, add_robe_skirt, add_simple_face_head
from world_props import _prop_clips

# ---------------------------------------------------------------------------
# Procedural material fills
# ---------------------------------------------------------------------------


def _fbm(rng, cs, cells, octaves=4):
    out = np.zeros((cs, cs), np.float32)
    amp = 1.0
    total = 0.0
    for o in range(octaves):
        n = max(2, int(cells * (2 ** o) / 2))
        g = rng.random((n + 1, n + 1)).astype(np.float32)
        im = Image.fromarray((g * 255).astype(np.uint8)).resize((cs, cs), Image.Resampling.BICUBIC)
        out += np.asarray(im, np.float32) / 255.0 * amp
        total += amp
        amp *= 0.5
    return out / total


def tex_water(cs=256, seed=31):
    """Translucent-looking water body: depth gradient + drifting highlight streaks."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / cs
    deep = np.array((24, 86, 168), np.float32)
    mid = np.array((58, 150, 214), np.float32)
    crest = np.array((186, 232, 252), np.float32)
    g = np.clip(1.0 - yy, 0, 1) ** 1.4
    rgb = deep[None, None, :] * (1 - g)[..., None] + mid[None, None, :] * g[..., None]
    # caustic streaks: two crossing sine families warped by fbm
    n = _fbm(rng, cs, 3.0, 3)
    caust = (np.sin((xx * 7.0 + yy * 3.0 + n * 0.9) * math.pi * 2) * 0.5 + 0.5) ** 3
    caust += (np.sin((xx * -4.0 + yy * 9.0 + n * 0.6) * math.pi * 2) * 0.5 + 0.5) ** 3
    rgb = rgb * (0.94 + 0.1 * n)[..., None] + crest[None, None, :] * np.clip(caust, 0, 1.2)[..., None] * 0.06
    # foam band near the top rim
    rim = np.clip((yy - 0.0) * 0.0 + (n > 0.62) * (yy < 0.25), 0, 1)
    rgb = rgb * (1 - rim)[..., None] + crest[None, None, :] * rim[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_foam(cs=256, seed=32):
    rng = np.random.default_rng(seed)
    n = _fbm(rng, cs, 4.0, 4)
    base = np.array((226, 242, 252), np.float32)
    rgb = base[None, None, :] * (0.82 + 0.24 * n)[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_bark(cs=256, seed=33, base=(104, 74, 46)):
    """Old-growth bark: vertical fibres, cracks and knots."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32)
    rgb = np.array(base, np.float32)[None, None, :] * np.ones((cs, cs, 1), np.float32)
    # fibre stripes: sinusoidal displacement per column
    warp = _fbm(rng, cs, 5.0, 3) * 9.0
    fib = np.sin((xx + warp) * 0.55) * 0.5 + 0.5
    fib = fib ** 2.2
    rgb *= (0.74 + 0.42 * fib)[..., None]
    # deep vertical cracks
    for _ in range(9):
        x0 = rng.uniform(0, cs)
        w = rng.uniform(1.2, 3.4)
        wobble = np.sin(yy / cs * math.pi * rng.uniform(1.0, 3.0) + rng.uniform(0, 6.28)) * 4.0
        d = np.abs(xx - (x0 + wobble))
        crack = np.clip((w - d) / w, 0, 1)
        rgb *= (1.0 - 0.5 * crack)[..., None]
    # knots
    for _ in range(3):
        cx, cy, r = rng.uniform(20, cs - 20), rng.uniform(20, cs - 20), rng.uniform(6, 13)
        d = np.hypot(xx - cx, yy - cy)
        ring = np.exp(-((d - r) ** 2) / 12.0) + 0.7 * np.exp(-((d - r * 0.55) ** 2) / 8.0)
        rgb *= (1.0 - 0.45 * np.clip(ring, 0, 1))[..., None]
    # moss speckle in the crevices
    n = _fbm(rng, cs, 6.0, 3)
    moss = (n > 0.66).astype(np.float32) * 0.55
    moss_col = np.array((72, 108, 52), np.float32)
    rgb = rgb * (1 - moss[..., None]) + moss_col[None, None, :] * moss[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_plaster(cs=256, base=(214, 202, 176), seed=11):
    rng = np.random.default_rng(seed)
    n = _fbm(rng, cs, 3.0, 4)
    rgb = np.array(base, np.float32)[None, None, :] * (0.88 + 0.22 * n)[..., None]
    # Hairline cracks
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32)
    for _ in range(5):
        x0, y0 = rng.uniform(0, cs), rng.uniform(0, cs)
        ang = rng.uniform(0, math.pi)
        ln = rng.uniform(0.25, 0.6) * cs
        dx, dy = math.cos(ang), math.sin(ang)
        d = np.abs((xx - x0) * dy - (yy - y0) * dx)
        t = (xx - x0) * dx + (yy - y0) * dy
        crack = (d < 0.8) & (t > 0) & (t < ln)
        rgb[crack] *= 0.72
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_slate(cs=256, base=(96, 104, 122), seed=12, rows=7):
    """Overlapping slate shingles, offset per row."""
    rng = np.random.default_rng(seed)
    n = _fbm(rng, cs, 4.0, 3)
    rgb = np.array(base, np.float32)[None, None, :] * (0.82 + 0.3 * n)[..., None]
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    rh = 1.0 / rows
    for r in range(rows + 1):
        y0 = r * rh
        edge = np.abs(yy - y0) < 0.004
        rgb[edge] *= 0.55
        # Vertical shingle gaps, staggered per row
        cols = 6
        off = 0.5 * (r % 2) / cols
        gx = ((xx + off) * cols) % 1.0
        gap = (gx < 0.04) & (yy > y0 - rh) & (yy < y0)
        rgb[gap] *= 0.7
        # Per-shingle tone variation
        cell = (np.floor((xx + off) * cols) + r * 7.3)
        tone = 0.9 + 0.18 * np.modf(cell * 0.618)[0]
        band = (yy > y0) & (yy < y0 + rh)
        rgb[band] *= tone[band][..., None] if tone.ndim == 2 else 1.0
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_thatch(cs=256, base=(168, 138, 78), seed=13):
    """Straw thatch: dense diagonal strands with darker packed shadow."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    strands = np.zeros((cs, cs), np.float32)
    for _ in range(260):
        x0, y0 = rng.uniform(0, 1), rng.uniform(0, 1)
        ang = rng.uniform(-0.5, 0.5) - 1.0
        ln = rng.uniform(0.08, 0.3)
        dx, dy = math.cos(ang), math.sin(ang)
        d = np.abs((xx - x0) * dy - (yy - y0) * dx)
        t = (xx - x0) * dx + (yy - y0) * dy
        strands = np.maximum(strands, ((d < 0.006) & (t > 0) & (t < ln)).astype(np.float32))
    shade = 0.78 + 0.34 * strands + 0.12 * (1.0 - yy)
    rgb = np.array(base, np.float32)[None, None, :] * shade[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_glass(cs=256, base=(248, 206, 118), seed=14):
    """Warm lit window: bright centre falloff with leaded mullions."""
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    r = np.sqrt((xx - 0.5) ** 2 + (yy - 0.5) ** 2) * 2.0
    glow = np.clip(1.15 - 0.55 * r, 0.35, 1.1)
    rgb = np.array(base, np.float32)[None, None, :] * glow[..., None]
    bars = (np.abs(xx - 0.5) < 0.025) | (np.abs(yy - 0.5) < 0.03) | (np.abs(xx - 0.5) > 0.46) | (np.abs(yy - 0.5) > 0.46)
    rgb[bars] = np.array([62, 46, 30], np.float32)
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_ember(cs=256, base=(255, 128, 44), seed=15):
    rng = np.random.default_rng(seed)
    n = _fbm(rng, cs, 5.0, 3)
    rgb = np.array(base, np.float32)[None, None, :] * (0.6 + 0.75 * n)[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_soil(cs=256, base=(104, 78, 52), seed=16, rows=5):
    """Ploughed soil with furrow ridges along +V."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    ridge = 0.72 + 0.4 * np.abs(np.sin(xx * math.pi * rows))
    n = _fbm(rng, cs, 6.0, 3)
    rgb = np.array(base, np.float32)[None, None, :] * (ridge * (0.85 + 0.3 * n))[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def tex_canvas(cs=256, base=(58, 96, 168), seed=17):
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    weave = 0.94 + 0.06 * np.sin(xx * cs * 0.7) * np.sin(yy * cs * 0.7)
    n = _fbm(rng, cs, 3.0, 3)
    rgb = np.array(base, np.float32)[None, None, :] * (weave * (0.88 + 0.24 * n))[..., None]
    rgb[yy > 0.86] *= 0.82  # hem
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_building_atlas(seed=900, pine=False):
    """20-slot building atlas: masonry, timber, roofing, metal, cloth, produce."""
    atlas = Atlas(size=1024, rows=6, seed=seed)
    atlas.add("stone", make_stone(256, (150, 146, 138), rows=3, cols=2), metallic=0.0, roughness=0.84)
    atlas.add("stone_dark", make_stone(256, (110, 108, 104), rows=3, cols=2), metallic=0.0, roughness=0.88)
    atlas.add("granite", make_granite(256, (128, 126, 124)), metallic=0.0, roughness=0.9)
    atlas.add("plaster", tex_plaster(256), metallic=0.0, roughness=0.86)
    atlas.add("timber", make_wood(256, (92, 62, 38), planks=2), metallic=0.0, roughness=0.86)
    atlas.add("plank", make_wood(256, (146, 106, 64), planks=4), metallic=0.0, roughness=0.84)
    atlas.add("roof", tex_slate(256), metallic=0.05, roughness=0.66)
    atlas.add("roof_warm", tex_slate(256, base=(140, 84, 66)), metallic=0.0, roughness=0.72)
    atlas.add("thatch", tex_thatch(256), metallic=0.0, roughness=0.92)
    atlas.add("hay", tex_thatch(256, base=(196, 168, 96), seed=131), metallic=0.0, roughness=0.94)
    atlas.add("iron", make_steel(256, (138, 142, 150), grime=0.2, rivets=False), metallic=0.88, roughness=0.4)
    atlas.add("gold", make_gold(256, (246, 196, 82)), metallic=0.9, roughness=0.26)
    atlas.add("glass", tex_glass(256), metallic=0.0, roughness=0.2)
    atlas.add("ember", tex_ember(256), metallic=0.0, roughness=0.5)
    atlas.add("cloth_red", make_cloth(256, (156, 34, 38), emblem=None), metallic=0.0, roughness=0.86)
    atlas.add("cloth_blue", make_cloth(256, (42, 84, 168), emblem=None), metallic=0.0, roughness=0.86)
    atlas.add("cloth_green", make_cloth(256, (46, 126, 78), emblem=None), metallic=0.0, roughness=0.86)
    atlas.add("canvas", tex_canvas(256), metallic=0.0, roughness=0.9)
    atlas.add("soil", tex_soil(256), metallic=0.0, roughness=0.95)
    atlas.add("leaf", make_fur(256, (58, 122, 52)), metallic=0.0, roughness=0.84)
    atlas.add("bone", make_bone(256, (228, 220, 198)), metallic=0.0, roughness=0.5)
    atlas.add("burlap", tex_thatch(256, base=(158, 128, 84), seed=132), metallic=0.0, roughness=0.95)
    return atlas


# ---------------------------------------------------------------------------
# Geometry helpers
# ---------------------------------------------------------------------------


def _box(g, cen, size, wt, R, key, r=0.02, top=None, bevel=2):
    g.add_rounded_box(cen, size, r, W, wt, region=R[key], bevel_segs=bevel, top_color=top)


def _slab(g, cen, size, wt, R, key, rot=None, r=0.01, bevel=2):
    M = mat_translate(*cen)
    if rot is not None:
        M = M @ rot
    with g.push(M):
        g.add_rounded_box((0, 0, 0), size, r, W, wt, region=R[key], bevel_segs=bevel)


def _beam(g, p0, p1, radius, wt, R, key, segs=8):
    g.add_tube([p0, p1], [radius, radius], segs, W, wt, region=R[key])


def _plank_wall(g, cen, size, wt, R, key="plank", rows=6, gap=0.012):
    """Vertical plank facing on a wall (thin boxes standing proud of the base box)."""
    cx, cy, cz = cen
    w, h, d = size
    bw = w / rows
    for i in range(rows):
        x = cx - w * 0.5 + bw * (i + 0.5)
        hh = h * (0.94 + 0.06 * math.sin(i * 2.3))
        _box(g, (x, cy + (h - hh) * 0.5, cz), (bw - gap, hh, d), wt, R, key, r=0.008)


def _window(g, cen, size, wt, R, frame="timber", glass="glass", axis="z"):
    x, y, z = cen
    w, h, d = size
    _box(g, (x, y, z), (w + 0.14, h + 0.14, d + 0.14), wt, R, frame, r=0.012)
    if axis == "z":
        _box(g, (x, y, z + d * 0.45), (w, h, d * 0.4), wt, R, glass, r=0.006)
    else:
        _box(g, (x + w * 0.45, y, z), (w * 0.4, h, d), wt, R, glass, r=0.006)


def _torch(g, base, wt, R, s=1.0):
    x, y, z = base
    _beam(g, (x, y, z), (x, y + 0.42 * s, z + 0.1 * s), 0.035 * s, wt, R, "timber")
    g.add_sphere((x, y + 0.5 * s, z + 0.12 * s), 0.1 * s, W, wt, rings=7, segs=10,
                 scale=(1.0, 1.35, 1.0), region=R["ember"])


def _barrel(g, base, wt, R, r=0.24, h=0.62, key="plank"):
    x, y, z = base
    g.add_revolve([(r * 0.82, 0.0), (r, h * 0.34), (r * 1.02, h * 0.5), (r, h * 0.7), (r * 0.84, h)],
                  14, W, wt, region=R[key], center=(x, y, z))
    for t in (0.18, 0.5, 0.82):
        g.add_torus((x, y + h * t, z), r * (0.9 + 0.12 * math.sin(t * math.pi)), 0.018, (0, 1, 0),
                    W, wt, segs_R=16, segs_r=5, region=R["iron"])


def _crate(g, base, wt, R, s=0.5, yaw=0.0, key="plank"):
    x, y, z = base
    with g.push(mat_translate(x, y + s * 0.5, z) @ mat_rot_y(yaw)):
        _box(g, (0, 0, 0), (s, s, s), wt, R, key, r=0.02)
        for sx in (-1, 1):
            _box(g, (sx * s * 0.42, 0, 0), (s * 0.1, s * 0.98, s * 1.02), wt, R, "timber", r=0.008)
        _box(g, (0, -s * 0.46, 0), (s * 1.02, s * 0.08, s * 1.02), wt, R, "timber", r=0.008)


def _sack(g, base, wt, R, s=0.34, key="burlap"):
    x, y, z = base
    g.add_sphere((x, y + s * 0.45, z), s, W, wt, rings=9, segs=12, scale=(1.0, 0.95, 1.0), region=R[key])
    g.add_revolve([(s * 0.22, 0.0), (s * 0.13, s * 0.22), (s * 0.2, s * 0.34)], 8, W, wt,
                  region=R["timber"], center=(x, y + s * 0.85, z))


def _banner(g, base, wt, R, key="cloth_blue", w=0.42, h=1.35, yaw=0.0):
    x, y, z = base
    _beam(g, (x, y, z), (x, y + h + 0.25, z), 0.032, wt, R, "timber")
    _beam(g, (x, y + h + 0.22, z), (x + w, y + h + 0.2, z), 0.026, wt, R, "timber")

    def panel(u, v):
        return (x + 0.04 + u * w * 0.96, y + h + 0.18 - v * h, z + 0.02 + 0.05 * math.sin(u * math.pi))

    g.add_surface(panel, None, 8, 12, W, wt, region=R[key])


def _gable_roof(g, cen, w, d, rise, wt, R, key="roof", overhang=0.24, th=0.14):
    """Two pitched slabs meeting at a ridge running along X."""
    cx, cy, cz = cen
    half = d * 0.5 + overhang
    slope = math.sqrt(half * half + rise * rise)
    ang = math.atan2(rise, half)
    for sgn in (1, -1):
        _slab(g, (cx, cy + rise * 0.5, cz + sgn * half * 0.5), (w + overhang * 2, th, slope),
              wt, R, key, rot=mat_rot_x(sgn * ang), r=0.02)
    # Ridge cap + gable end triangles
    g.add_tube([(cx - w * 0.5 - overhang, cy + rise, cz), (cx + w * 0.5 + overhang, cy + rise, cz)],
               [0.09, 0.09], 8, W, wt, region=R["timber"])
    for sx in (-1, 1):
        def tri(u, v, sx=sx):
            return (cx + sx * (w * 0.5 - 0.01), cy + v * rise * 0.98, cz + (u * 2 - 1) * d * 0.5 * (1 - v))

        g.add_surface(tri, None, 6, 6, W, wt, region=R["plaster"])


def _structure_clips(rm, sway_joints, amp=0.006):
    """Idle/Move/Attack/Cast/Dead for a static structure (subtle settle, no ragdoll)."""
    def sway(t, dur, mult=1.0):
        w = 2.0 * math.pi * t / dur
        return {n: (amp * mult * math.sin(w + i * 0.8), 0.0, amp * 0.6 * mult * math.cos(w + i * 0.8))
                for i, n in enumerate(sway_joints)}

    rm.add_clip("Idle", 5.0, 10, lambda t: sway(t, 5.0, 1.0))
    rm.add_clip("Move", 5.0, 10, lambda t: sway(t, 5.0, 1.0))
    rm.add_clip("Attack", 0.7, 18, lambda t: sway(t, 0.7, 5.0))
    rm.add_clip("Cast", 1.0, 16, lambda t: sway(t, 1.0, 3.0))
    rm.add_clip("Dead", 1.2, 20, lambda t: sway(t, 1.2, 0.5))
    return rm


# ---------------------------------------------------------------------------
# 1. Town hall
# ---------------------------------------------------------------------------


def build_town_hall():
    rm = RiggedModel("town_hall")
    atlas = make_building_atlas(901)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.6, 0), root)
    top = rm.add_joint("Top", (0, 3.4, 0), root)
    g = rm.geo

    # Stone plinth + steps
    _box(g, (0, 0.2, 0), (4.6, 0.4, 3.8), root, R, "stone_dark", r=0.04)
    for i in range(3):
        _box(g, (0, 0.05 + i * 0.1, 1.95 + i * 0.16), (1.5 - i * 0.1, 0.1, 0.34), root, R, "stone", r=0.02)

    # Ground floor: plaster infill inside a timber frame
    _box(g, (0, 1.25, 0), (4.0, 1.7, 3.2), body, R, "plaster", r=0.03)
    for sx in (-1, 1):
        for sz in (-1, 1):
            _box(g, (sx * 1.94, 1.25, sz * 1.55), (0.16, 1.74, 0.16), body, R, "timber", r=0.02)
    for y in (0.42, 2.06):
        _box(g, (0, y, 1.62), (4.05, 0.15, 0.1), body, R, "timber", r=0.015)
        _box(g, (0, y, -1.62), (4.05, 0.15, 0.1), body, R, "timber", r=0.015)
        _box(g, (1.62, y, 0), (0.1, 0.15, 3.24), body, R, "timber", r=0.015)
        _box(g, (-1.62, y, 0), (0.1, 0.15, 3.24), body, R, "timber", r=0.015)

    # Arched doorway with iron hinges
    _box(g, (0, 0.95, 1.62), (1.0, 1.5, 0.16), body, R, "timber", r=0.03)
    _box(g, (0, 1.78, 1.62), (1.1, 0.2, 0.18), body, R, "stone", r=0.03)
    for sx in (-1, 1):
        _box(g, (sx * 0.42, 0.95, 1.72), (0.07, 1.3, 0.05), body, R, "iron", r=0.01)

    # Windows (front pair + sides)
    for sx in (-1, 1):
        _window(g, (sx * 1.15, 1.35, 1.63), (0.46, 0.66, 0.1), body, R)
        _window(g, (sx * 1.63, 1.35, 0.0), (0.46, 0.66, 0.1), body, R, axis="x")
    for sz in (-1, 1):
        _window(g, (1.63, 1.35, sz * 0.95), (0.1, 0.66, 0.46), body, R, axis="x")

    # Upper storey slightly oversailing (jettied), pitched slate roof
    _box(g, (0, 2.72, 0), (4.2, 1.1, 3.4), body, R, "plaster", r=0.03)
    for i in range(5):
        _box(g, (-1.7 + i * 0.85, 2.72, 1.71), (0.12, 1.12, 0.1), body, R, "timber", r=0.012)
    _box(g, (0, 2.22, 0), (4.3, 0.14, 3.5), body, R, "timber", r=0.02)
    _gable_roof(g, (0, 3.27, 0), 4.3, 3.5, 1.55, top, R, "roof", overhang=0.3)

    # Bell tower with spire and bell
    _box(g, (0, 4.3, 0), (1.5, 1.6, 1.5), top, R, "stone", r=0.03)
    for sx in (-1, 1):
        for sz in (-1, 1):
            _box(g, (sx * 0.66, 4.3, sz * 0.66), (0.16, 1.6, 0.16), top, R, "stone_dark", r=0.02)
    _box(g, (0, 5.15, 0), (1.62, 0.14, 1.62), top, R, "stone_dark", r=0.02)
    g.add_revolve([(0.98, 0.0), (0.55, 0.55), (0.0, 1.5)], 4, W, top, region=R["roof"], center=(0, 5.2, 0))
    g.add_sphere((0, 5.9, 0), 0.16, W, top, rings=8, segs=10, region=R["gold"])
    g.add_revolve([(0.09, 0.0), (0.24, 0.3), (0.09, 0.62)], 12, W, top, region=R["gold"], center=(0, 4.55, 0))

    # Corner banners and door torches
    for sx in (-1, 1):
        _banner(g, (sx * 2.0, 2.2, 1.5), body, R, "cloth_blue", w=0.4, h=1.15)
        _torch(g, (sx * 0.85, 1.0, 1.68), body, R, s=1.1)
    _beam(g, (0, 5.95, 0), (0, 6.6, 0), 0.03, top, R, "timber")
    _banner(g, (-0.02, 5.9, 0.0), top, R, "cloth_red", w=0.5, h=0.6)

    _structure_clips(rm, ["Body", "Top"], 0.004)
    return rm


# ---------------------------------------------------------------------------
# 2. Barracks
# ---------------------------------------------------------------------------


def build_barracks():
    rm = RiggedModel("barracks")
    atlas = make_building_atlas(902)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.4, 0), root)
    g = rm.geo

    # Stone footing + timber long hall
    _box(g, (0, 0.16, 0), (3.9, 0.32, 2.9), root, R, "stone_dark", r=0.03)
    _box(g, (0, 1.15, 0), (3.7, 1.7, 2.6), body, R, "plank", r=0.02)
    for i in range(7):
        _box(g, (-1.7 + i * 0.57, 1.15, 1.31), (0.1, 1.74, 0.08), body, R, "timber", r=0.01)
    _box(g, (0, 2.04, 0), (3.78, 0.16, 2.68), body, R, "timber", r=0.02)

    # Thatch roof (thicker, rounder eave)
    _gable_roof(g, (0, 2.1, 0), 3.75, 2.62, 1.25, body, R, "thatch", overhang=0.34, th=0.22)

    # Door + flattened shield row on the front wall
    _box(g, (0, 0.8, 1.32), (0.85, 1.3, 0.12), body, R, "timber", r=0.02)
    for i in range(4):
        x = -1.35 + i * 0.9
        with g.push(mat_translate(x, 1.35, 1.33) @ mat_rot_x(-math.pi * 0.5)):
            g.add_revolve([(0.0, 0.0), (0.22, 0.008), (0.3, 0.026), (0.32, 0.05)], 16, W, body,
                          region=R["cloth_red"] if i % 2 == 0 else R["cloth_blue"])
        g.add_torus((x, 1.35, 1.36), 0.31, 0.018, (0, 0, 1), W, body, segs_R=16, segs_r=5, region=R["iron"])
        g.add_sphere((x, 1.35, 1.39), 0.06, W, body, rings=5, segs=8, scale=(1.0, 1.0, 0.5), region=R["gold"])

    # Weapon rack: three upright swords + rack frame
    rack_x = 1.45
    _beam(g, (rack_x - 0.4, 0.1, 1.15), (rack_x - 0.4, 1.1, 1.15), 0.05, body, R, "timber")
    _beam(g, (rack_x + 0.2, 0.1, 1.15), (rack_x + 0.2, 1.1, 1.15), 0.05, body, R, "timber")
    _beam(g, (rack_x - 0.42, 0.55, 1.15), (rack_x + 0.22, 0.55, 1.15), 0.04, body, R, "timber")
    for i in range(3):
        bx = rack_x - 0.3 + i * 0.16
        _box(g, (bx, 0.85, 1.15), (0.06, 0.9, 0.03), body, R, "iron", r=0.005)
        _box(g, (bx, 0.4, 1.15), (0.16, 0.05, 0.05), body, R, "gold", r=0.005)

    # Straw training dummy (post, crossbar, burlap body, straw head)
    _beam(g, (-1.62, 0.0, 2.25), (-1.62, 1.0, 2.25), 0.055, root, R, "timber")
    _beam(g, (-1.92, 0.86, 2.25), (-1.32, 0.86, 2.25), 0.045, root, R, "timber")
    _box(g, (-1.62, 0.68, 2.25), (0.32, 0.48, 0.24), root, R, "burlap", r=0.03)
    g.add_sphere((-1.62, 1.12, 2.25), 0.16, W, root, rings=7, segs=9, region=R["hay"])
    for sx in (-1, 1):
        g.add_sphere((-1.62 + sx * 0.42, 0.86, 2.25), 0.09, W, root, rings=5, segs=7, region=R["hay"])
    with g.push(mat_translate(1.5, 0.32, 2.1) @ mat_rot_y(0.4) @ mat_rot_z(math.pi * 0.5)):
        g.add_revolve([(0.0, -0.42), (0.3, -0.42), (0.32, 0.0), (0.3, 0.42), (0.0, 0.42)], 12, W, root,
                      region=R["hay"])

    # Banner poles flanking the door
    for sx in (-1, 1):
        _banner(g, (sx * 1.85, 0.9, 1.5), body, R, "cloth_red", w=0.36, h=1.0)

    _structure_clips(rm, ["Body"], 0.004)
    return rm


# ---------------------------------------------------------------------------
# 3. Farm
# ---------------------------------------------------------------------------


def build_farm():
    rm = RiggedModel("farm")
    atlas = make_building_atlas(903)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.3, 0), root)
    g = rm.geo

    # Ploughed plot with furrow ridges
    _box(g, (0, 0.06, 0), (3.8, 0.12, 3.6), root, R, "soil", r=0.02)
    for i in range(6):
        z = -1.45 + i * 0.58
        _box(g, (0, 0.16, z), (3.5, 0.1, 0.22), root, R, "soil", r=0.03)
        for k in range(9):
            x = -1.55 + k * 0.38
            g.add_sphere((x, 0.26, z), 0.13, W, root, rings=6, segs=8,
                         scale=(0.8, 1.25, 0.8), region=R["leaf"])

    # Fence ring
    for i in range(5):
        x = -1.9 + i * 0.95
        for sz in (-1, 1):
            _beam(g, (x, 0.0, sz * 1.86), (x, 0.7, sz * 1.86), 0.045, root, R, "timber")
    for sz in (-1, 1):
        _beam(g, (-1.9, 0.5, sz * 1.86), (1.9, 0.5, sz * 1.86), 0.035, root, R, "timber")
        _beam(g, (-1.9, 0.24, sz * 1.86), (1.9, 0.24, sz * 1.86), 0.03, root, R, "timber")

    # Scarecrow
    _beam(g, (1.1, 0.1, 1.0), (1.1, 1.55, 1.0), 0.05, body, R, "timber")
    _beam(g, (0.62, 1.2, 1.0), (1.58, 1.2, 1.0), 0.04, body, R, "timber")
    _box(g, (1.1, 1.02, 1.0), (0.42, 0.52, 0.2), body, R, "cloth_red", r=0.02)
    g.add_sphere((1.1, 1.62, 1.0), 0.17, W, body, rings=7, segs=9, region=R["hay"])
    with g.push(mat_translate(1.1, 1.74, 1.0)):
        g.add_revolve([(0.3, 0.0), (0.32, 0.03), (0.18, 0.18)], 12, W, body, region=R["hay"])

    # Hay bales + tool shed
    for i, (bx, bz, yaw) in enumerate(((-1.5, -1.1, 0.3), (-1.5, -1.1 + 0.6, 0.1))):
        with g.push(mat_translate(bx, 0.33 + i * 0.02, bz) @ mat_rot_y(yaw) @ mat_rot_x(math.pi * 0.5)):
            g.add_revolve([(0.0, -0.4), (0.3, -0.4), (0.33, 0.0), (0.3, 0.4), (0.0, 0.4)], 12, W, root,
                          region=R["hay"])
    _box(g, (1.25, 0.55, -1.25), (1.1, 1.1, 1.0), root, R, "plank", r=0.02)
    _gable_roof(g, (1.25, 1.1, -1.25), 1.2, 1.05, 0.55, root, R, "thatch", overhang=0.18, th=0.14)
    _box(g, (1.25, 0.42, -0.74), (0.4, 0.72, 0.1), root, R, "timber", r=0.02)

    _structure_clips(rm, ["Body"], 0.006)
    return rm


# ---------------------------------------------------------------------------
# 4. Gold mine
# ---------------------------------------------------------------------------


def build_gold_mine():
    rm = RiggedModel("gold_mine")
    atlas = make_building_atlas(904)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.3, 0), root)
    g = rm.geo

    # Rock outcrop: a low ridge of angular boulders with a flat working face in front
    boulders = [
        ((-1.5, 0.35, -0.55), (1.15, 0.95, 1.05), 12),
        ((-0.4, 0.55, -0.95), (1.2, 1.25, 1.0), 11),
        ((0.85, 0.45, -0.75), (1.1, 1.0, 1.05), 13),
        ((1.75, 0.3, -0.35), (0.85, 0.8, 0.9), 11),
        ((0.1, 0.9, -1.35), (1.05, 0.85, 0.85), 12),
        ((-1.9, 0.2, 0.25), (0.8, 0.6, 0.8), 10),
        ((1.95, 0.18, 0.3), (0.7, 0.55, 0.75), 10),
    ]
    for cen, sc, segs in boulders:
        g.add_sphere(cen, 1.0, W, root, rings=8, segs=segs, scale=sc, region=R["granite"])
    # Rubble skirt so the outcrop meets the ground instead of floating
    for i in range(9):
        a = i * 0.71
        g.add_sphere((math.cos(a) * 1.95, 0.1, -0.15 + math.sin(a) * 1.05), 0.26, W, root, rings=6, segs=8,
                     scale=(1.2, 0.55, 1.0), region=R["granite"])

    # Adit: thick timber portal with braces, sunk into the rock face
    _box(g, (0, 0.85, 0.15), (2.0, 1.7, 0.8), body, R, "stone_dark", r=0.03)
    _box(g, (0, 0.8, 0.5), (1.3, 1.55, 0.24), body, R, "granite", r=0.02)   # rock face mask
    for sx in (-1, 1):
        _beam(g, (sx * 0.62, 0.0, 0.62), (sx * 0.62, 1.62, 0.62), 0.13, body, R, "timber", segs=10)
        _beam(g, (sx * 0.62, 1.05, 0.62), (sx * 0.95, 1.55, 0.5), 0.055, body, R, "timber")
        _beam(g, (sx * 0.42, 0.0, 0.66), (sx * 0.42, 1.42, 0.66), 0.05, body, R, "plank")
    _beam(g, (-0.95, 1.68, 0.62), (0.95, 1.68, 0.62), 0.15, body, R, "timber", segs=10)
    _beam(g, (-1.0, 1.9, 0.5), (1.0, 1.9, 0.5), 0.06, body, R, "timber")
    # Dark shaft interior behind the portal
    _box(g, (0, 0.8, 0.5), (1.05, 1.5, 0.05), body, R, "stone_dark", r=0.01)

    # Rails, sleepers and a loaded ore cart outside the adit
    for sx in (-1, 1):
        _beam(g, (sx * 0.26, 0.09, 0.75), (sx * 0.26, 0.09, 2.85), 0.038, root, R, "iron")
    for i in range(8):
        z = 0.8 + i * 0.29
        _box(g, (0, 0.04, z), (0.8, 0.07, 0.12), root, R, "timber", r=0.01)
    cart_x, cart_z = 0.0, 2.2
    _box(g, (cart_x, 0.5, cart_z), (0.86, 0.44, 0.62), root, R, "plank", r=0.03)
    _box(g, (cart_x, 0.72, cart_z), (0.9, 0.06, 0.66), root, R, "timber", r=0.01)
    for sx in (-1, 1):
        for sz in (-1, 1):
            with g.push(mat_translate(cart_x + sx * 0.33, 0.28, cart_z + sz * 0.3) @ mat_rot_z(math.pi * 0.5)):
                g.add_revolve([(0.17, -0.05), (0.17, 0.05)], 14, W, root, region=R["iron"])
    g.add_sphere((cart_x, 0.62, cart_z), 0.3, W, root, rings=7, segs=11, scale=(1.15, 0.45, 0.85),
                 region=R["gold"])
    for i in range(7):
        a = i * 0.9
        g.add_sphere((cart_x + math.cos(a) * 0.16, 0.74 + 0.05 * math.sin(i * 1.3),
                      cart_z + math.sin(a) * 0.12), 0.075, W, root, rings=5, segs=7, region=R["gold"])

    # Hanging lanterns inside the portal braces + exposed gold veins
    for sx in (-1, 1):
        _beam(g, (sx * 0.62, 1.5, 0.66), (sx * 0.62, 1.28, 0.72), 0.012, body, R, "iron")
        g.add_sphere((sx * 0.62, 1.2, 0.74), 0.09, W, body, rings=6, segs=9, scale=(0.9, 1.2, 0.9),
                     region=R["ember"])
    for i in range(10):
        a = i * 0.63
        g.add_sphere((math.cos(a) * 1.55, 0.45 + 0.45 * math.sin(i * 1.9), -0.75 + math.sin(a) * 0.6),
                     0.1, W, root, rings=5, segs=7, scale=(1.3, 0.85, 1.0), region=R["gold"])

    _structure_clips(rm, ["Body"], 0.005)
    return rm


# ---------------------------------------------------------------------------
# 5. Goblin shop
# ---------------------------------------------------------------------------


def build_goblin_shop():
    rm = RiggedModel("goblin_shop")
    atlas = make_building_atlas(905)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.4, 0), root)
    g = rm.geo

    # Counter in front, stocked shelving behind
    _box(g, (0, 0.45, 0.55), (2.3, 0.16, 0.62), body, R, "plank", r=0.02)
    _box(g, (0, 0.22, 0.55), (2.2, 0.44, 0.55), body, R, "timber", r=0.02)
    # Back wall of shelving stocked with goods
    _box(g, (0, 1.0, -0.45), (2.2, 1.2, 0.25), body, R, "plank", r=0.02)
    for i in range(4):
        _box(g, (-0.78 + i * 0.52, 1.0, -0.31), (0.1, 1.2, 0.06), body, R, "timber", r=0.01)
    for y in (0.85, 1.35):
        _box(g, (0, y, -0.3), (2.1, 0.07, 0.16), body, R, "timber", r=0.01)
        for i in range(5):
            with g.push(mat_translate(-0.75 + i * 0.37, y + 0.16, -0.3)):
                g.add_revolve([(0.06, -0.06), (0.08, 0.0), (0.05, 0.14), (0.03, 0.2)], 8, W, body,
                              region=R["cloth_red"] if i % 2 == 0 else R["cloth_blue"])

    # Four posts + a two-pitch striped awning with scalloped hem
    for sx in (-1, 1):
        for sz in (-1, 1):
            _beam(g, (sx * 1.15, 0.0, 0.55 + sz * 0.75), (sx * 1.15, 2.25, 0.55 + sz * 0.75), 0.06, body, R, "timber")
    _beam(g, (-1.2, 2.3, 0.55), (1.2, 2.3, 0.55), 0.05, body, R, "timber")
    for i in range(6):
        x0 = -1.15 + i * 0.383
        key = "cloth_green" if i % 2 == 0 else "gold"
        for sgn in (-1, 1):
            _slab(g, (x0 + 0.19, 2.24, 0.55 + sgn * 0.4), (0.37, 0.06, 0.86), body, R, key,
                  rot=mat_rot_x(sgn * 0.3), r=0.008)
        g.add_sphere((x0 + 0.19, 2.1, 1.36), 0.07, W, body, rings=5, segs=7, scale=(1.0, 0.7, 0.5),
                     region=R[key])

    # Crates / barrels / sacks on and around the counter
    _crate(g, (-0.75, 0.53, 0.5), body, R, 0.34, 0.15)
    _crate(g, (0.78, 0.53, 0.42), body, R, 0.3, -0.3)
    _barrel(g, (-1.45, 0.0, 1.05), body, R, 0.24, 0.66)
    _barrel(g, (1.5, 0.0, 1.0), body, R, 0.22, 0.6)
    _sack(g, (1.25, 0.0, 0.1), body, R, 0.3)
    _sack(g, (-1.3, 0.0, 0.15), body, R, 0.26)
    # Coin pile + potion bottles on the counter
    g.add_sphere((0.15, 0.62, 0.55), 0.16, W, body, rings=6, segs=9, scale=(1.3, 0.35, 1.0), region=R["gold"])
    for i in range(3):
        g.add_revolve([(0.07, 0.0), (0.09, 0.1), (0.05, 0.24), (0.03, 0.3)], 8, W, body,
                      region=R["cloth_red"] if i % 2 == 0 else R["cloth_blue"],
                      center=(-0.45 + i * 0.2, 0.53, 0.62))

    # Hanging coin sign
    _beam(g, (1.15, 1.9, 0.9), (1.15, 1.9, 1.35), 0.03, body, R, "timber")
    _beam(g, (1.15, 1.9, 1.35), (1.15, 1.5, 1.35), 0.015, body, R, "iron")
    _box(g, (1.15, 1.28, 1.35), (0.42, 0.34, 0.05), body, R, "plank", r=0.015)
    g.add_sphere((1.15, 1.28, 1.4), 0.11, W, body, rings=6, segs=10, scale=(1.0, 1.0, 0.35), region=R["gold"])

    _structure_clips(rm, ["Body"], 0.008)
    return rm


# ---------------------------------------------------------------------------
# 6. Blacksmith
# ---------------------------------------------------------------------------


def build_blacksmith():
    rm = RiggedModel("blacksmith")
    atlas = make_building_atlas(906)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.3, 0), root)
    g = rm.geo

    # Open-sided forge shelter: stone back wall + posts + slate roof
    _box(g, (0, 0.9, -1.15), (2.8, 1.8, 0.3), body, R, "stone", r=0.03)
    for sx in (-1, 1):
        _beam(g, (sx * 1.25, 0.0, 1.05), (sx * 1.25, 1.85, 1.05), 0.07, body, R, "timber")
        _beam(g, (sx * 1.25, 0.0, -1.1), (sx * 1.25, 1.85, -1.1), 0.07, body, R, "timber")
    _box(g, (0, 1.92, -0.05), (2.75, 0.12, 2.5), body, R, "timber", r=0.02)
    _gable_roof(g, (0, 1.98, -0.05), 2.8, 2.5, 0.6, body, R, "roof", overhang=0.22, th=0.12)

    # Forge hearth with ember mouth + hood + chimney
    _box(g, (0, 0.45, -0.85), (1.5, 0.9, 0.85), body, R, "stone_dark", r=0.04)
    _box(g, (0, 0.62, -0.42), (0.95, 0.5, 0.12), body, R, "ember", r=0.02)
    for i in range(4):
        _box(g, (-0.36 + i * 0.24, 0.6, -0.36), (0.16, 0.42, 0.08), body, R, "granite", r=0.02)
    g.add_revolve([(0.85, 0.0), (0.5, 0.6), (0.32, 0.9)], 14, W, body, region=R["iron"], center=(0, 1.35, -0.8))
    _box(g, (0, 2.15, -0.85), (0.5, 1.5, 0.5), body, R, "stone", r=0.02)
    _box(g, (0, 2.95, -0.85), (0.62, 0.14, 0.62), body, R, "stone_dark", r=0.02)

    # Anvil on a stump
    _barrel(g, (0.75, 0.0, 0.45), body, R, 0.26, 0.42, key="timber")
    _box(g, (0.75, 0.56, 0.45), (0.5, 0.16, 0.24), body, R, "iron", r=0.02)
    _box(g, (0.75, 0.68, 0.45), (0.26, 0.12, 0.2), body, R, "iron", r=0.02)
    _box(g, (0.98, 0.66, 0.45), (0.24, 0.09, 0.14), body, R, "iron", r=0.02)

    # Quench barrel + grindstone + coal pile
    _barrel(g, (-1.05, 0.0, 0.75), body, R, 0.27, 0.6, key="plank")
    g.add_sphere((-1.05, 0.66, 0.75), 0.21, W, body, rings=6, segs=10, scale=(1.0, 0.3, 1.0),
                 region=R["cloth_blue"])
    with g.push(mat_translate(1.25, 0.62, -0.1) @ mat_rot_z(math.pi * 0.5) @ mat_rot_y(0.3)):
        g.add_revolve([(0.3, -0.07), (0.32, 0.0), (0.3, 0.07)], 18, W, body, region=R["granite"])
    _beam(g, (1.25, 0.0, -0.1), (1.25, 0.62, -0.1), 0.05, body, R, "timber")
    for i in range(7):
        a = i * 0.9
        g.add_sphere((-0.55 + math.cos(a) * 0.28, 0.12, -0.05 + math.sin(a) * 0.22), 0.11, W, root,
                     rings=5, segs=7, region=R["stone_dark"])

    # Weapon rack with three blades
    for sx in (-1, 1):
        _beam(g, (sx * 0.45 + 0.0, 0.0, 1.18), (sx * 0.45, 1.05, 1.18), 0.04, body, R, "timber")
    _beam(g, (-0.45, 0.95, 1.18), (0.45, 0.95, 1.18), 0.03, body, R, "timber")
    for i in range(3):
        bx = -0.28 + i * 0.28
        _box(g, (bx, 0.82, 1.2), (0.05, 0.75, 0.025), body, R, "iron", r=0.004)
        _box(g, (bx, 0.44, 1.2), (0.14, 0.04, 0.04), body, R, "gold", r=0.004)

    _structure_clips(rm, ["Body"], 0.005)
    return rm


# ---------------------------------------------------------------------------
# 7. Quartermaster depot
# ---------------------------------------------------------------------------


def build_quartermaster():
    rm = RiggedModel("quartermaster")
    atlas = make_building_atlas(907)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.3, 0), root)
    g = rm.geo

    # Four corner poles carrying a pitched canvas tent
    for sx in (-1, 1):
        for sz in (-1, 1):
            _beam(g, (sx * 1.28, 0.0, sz * 1.05), (sx * 1.28, 1.85, sz * 1.05), 0.055, body, R, "timber")
    _beam(g, (-1.3, 2.05, 0.0), (1.3, 2.05, 0.0), 0.06, body, R, "timber")

    # Two canvas panels meeting at the ridge, with sag and scalloped hem
    def panel(sgn):
        def surf(u, v):
            x = -1.42 + u * 2.84
            z = sgn * (v * 1.18)
            sag = 0.1 * math.sin(u * math.pi) * v
            return (x, 2.03 - abs(z) * 0.12 - sag, z)

        g.add_surface(surf, None, 12, 6, W, body, region=R["canvas"])

    for sgn in (-1, 1):
        panel(sgn)
    for i in range(7):
        x = -1.35 + i * 0.45
        g.add_sphere((x, 1.62, 1.2), 0.1, W, body, rings=5, segs=8, scale=(1.0, 1.4, 0.6),
                     region=R["canvas"])

    # Supply stacks: crates, barrels, burlap sacks
    for (cx, cy, cz, s, yaw) in ((-0.85, 0.0, -0.45, 0.52, 0.1), (-0.3, 0.0, -0.6, 0.44, -0.2),
                                 (-0.85, 0.52, -0.45, 0.42, 0.5), (0.85, 0.0, -0.6, 0.5, 0.3),
                                 (0.3, 0.0, -0.72, 0.38, 0.7)):
        _crate(g, (cx, cy, cz), body, R, s, yaw)
    _barrel(g, (1.02, 0.0, 0.3), body, R, 0.26, 0.68)
    _barrel(g, (0.6, 0.0, 0.78), body, R, 0.23, 0.6)
    _sack(g, (-1.1, 0.0, 0.55), body, R, 0.33)
    _sack(g, (-0.8, 0.0, 0.8), body, R, 0.27)
    _sack(g, (-1.22, 0.0, 0.2), body, R, 0.24)

    # Ledger table with scrolls and a candle
    _box(g, (0.35, 0.72, 0.15), (0.9, 0.08, 0.62), body, R, "plank", r=0.015)
    for sx in (-1, 1):
        for sz in (-1, 1):
            _beam(g, (0.35 + sx * 0.38, 0.0, 0.15 + sz * 0.25), (0.35 + sx * 0.38, 0.72, 0.15 + sz * 0.25),
                  0.035, body, R, "timber")
    _box(g, (0.25, 0.78, 0.12), (0.32, 0.03, 0.24), body, R, "bone", r=0.005)
    _box(g, (0.6, 0.79, 0.22), (0.16, 0.06, 0.16), body, R, "cloth_red", r=0.01)
    _beam(g, (0.48, 0.76, 0.02), (0.48, 0.92, 0.02), 0.016, body, R, "bone")
    g.add_sphere((0.48, 0.96, 0.02), 0.035, W, body, rings=5, segs=7, region=R["ember"])

    # Banner + hanging lantern on the poles
    _banner(g, (1.36, 0.5, -1.12), body, R, "cloth_blue", w=0.42, h=1.15)
    _torch(g, (-1.35, 1.05, -1.1), body, R, s=0.9)

    _structure_clips(rm, ["Body"], 0.006)
    return rm


# ---------------------------------------------------------------------------
# 8. Peasant (cloth worker with straw hat and pitchfork)
# ---------------------------------------------------------------------------


def build_peasant():
    rm = RiggedModel("peasant")
    atlas = Atlas(size=1024, rows=5, seed=908)
    atlas.add("tunic", make_cloth(256, (124, 96, 58), emblem=None), metallic=0.0, roughness=0.88)
    atlas.add("tunic_dark", make_cloth(256, (82, 62, 38), emblem=None), metallic=0.0, roughness=0.9)
    atlas.add("skin", make_skin(256, (228, 182, 144)), metallic=0.0, roughness=0.55)
    atlas.add("face", make_skin(256, (228, 182, 144), with_face=True, eye_col=(72, 108, 142)), metallic=0.0, roughness=0.52)
    atlas.add("boot", make_leather(256, (76, 50, 32)), metallic=0.0, roughness=0.7)
    atlas.add("belt", make_leather(256, (98, 66, 38)), metallic=0.0, roughness=0.66)
    atlas.add("dark_leather", make_leather(256, (56, 38, 26)), metallic=0.0, roughness=0.72)
    atlas.add("straw", make_fur(256, (206, 174, 96)), metallic=0.0, roughness=0.92)
    atlas.add("wood", make_wood(256, (120, 84, 48), planks=1), metallic=0.0, roughness=0.78)
    atlas.add("iron", make_steel(256, (152, 158, 168), grime=0.22, rivets=False), metallic=0.86, roughness=0.40)
    atlas.add("hair", make_fur(256, (108, 76, 42)), metallic=0.0, roughness=0.78)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.92, shoulder_y=1.46, leg_x=0.148, arm_x=0.335)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo

    add_torso(g, rm, spec, R["tunic"], R["tunic_dark"], R["belt"], R["tunic"],
              R["tunic_dark"], R["belt"], waist_r=(0.195, 0.138), chest_r=(0.248, 0.165), pecs=0.012, collar_style="cloth")

    # Rolled-sleeve worker arms + anatomical hands
    for st in ("L", "R"):
        add_armored_arm(g, rm, st, spec, R["tunic"], R["tunic"], R["belt"], R["tunic"], style="cloth", s=0.94, pauldron_s=0.0)
        add_leg(g, rm, st, spec, R["boot"], R["tunic_dark"], R["boot"], R["belt"], style="ranger", s=0.94)

    # Belt work pouch & neckerchief scarf
    g.add_sphere((0.185, spec.hip_y - 0.04, 0.095), 0.075, W, rm.j("Hips"), rings=8, segs=10,
                 scale=(0.8, 1.0, 0.65), region=R["belt"])
    g.add_torus((0, spec.neck_y - 0.035, 0.008), 0.105, 0.022, (0, 1, 0), W, rm.j("Neck"), segs_R=18, segs_r=7,
                region=R["tunic_dark"])

    # Sculpted head & face + hair + rustic wide-brimmed straw farmer hat
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=0.98, hair_reg=R["hair"], beard=False)
    hy = spec.head_y
    head = rm.j("Head")
    g.add_revolve([(0.285, 0.0), (0.295, 0.018), (0.168, 0.042), (0.155, 0.115), (0.125, 0.148), (0.0, 0.155)],
                  28, W, head, region=R["straw"], center=(0, hy + 0.085, -0.008), scale_xz=(1.02, 1.08))
    g.add_torus((0, hy + 0.118, -0.008), 0.164, 0.010, (0, 1, 0), W, head, segs_R=28, segs_r=7, region=R["tunic_dark"])

    # Pitchfork in the right hand (built along the hand's +Z grip axis)
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.055, 0)
    with g.push(jm):
        _beam(g, (0, 0, -0.62), (0, 0, 1.48), 0.024, rm.j("Hand_R"), R, "wood", segs=8)
        _beam(g, (0, 0, 1.42), (0, 0, 1.50), 0.044, rm.j("Hand_R"), R, "iron", segs=8)
        for i in range(3):
            _beam(g, ((i - 1) * 0.082, 0, 1.48), ((i - 1) * 0.072, 0, 1.84), 0.012, rm.j("Hand_R"), R, "iron",
                  segs=6)

    _apply_hd_clips(rm, spec, kind="sword")
    ground_clamp_clip(rm, "Attack", 0.01)
    return rm


# ---------------------------------------------------------------------------
# 9. Quest elder (robed, hooded, long beard, staff)
# ---------------------------------------------------------------------------


def build_quest_elder():
    rm = RiggedModel("quest_elder")
    atlas = Atlas(size=1024, rows=5, seed=909)
    atlas.add("robe", make_cloth(256, (78, 108, 168), emblem="tabard", border_gold=(232, 192, 92)), metallic=0.0, roughness=0.86)
    atlas.add("robe_dark", make_cloth(256, (48, 68, 114), emblem=None), metallic=0.0, roughness=0.88)
    atlas.add("trim", make_gold(256, (236, 196, 94), pattern=True), metallic=0.88, roughness=0.28)
    atlas.add("skin", make_skin(256, (230, 190, 158)), metallic=0.0, roughness=0.54)
    atlas.add("face", make_skin(256, (230, 190, 158), with_face=True, eye_col=(82, 148, 220)), metallic=0.0, roughness=0.50)
    atlas.add("beard", make_fur(256, (232, 228, 218)), metallic=0.0, roughness=0.82)
    atlas.add("wood", make_wood(256, (96, 66, 40), planks=1), metallic=0.0, roughness=0.76)
    atlas.add("gem", make_gold(256, (112, 216, 252), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("leather", make_leather(256, (78, 54, 34)), metallic=0.0, roughness=0.68)
    atlas.add("dark_leather", make_leather(256, (48, 34, 24)), metallic=0.0, roughness=0.72)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    rm._reg = R

    spec = RigSpec(hip_y=0.96, shoulder_y=1.53, leg_x=0.146, arm_x=0.34)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo

    add_torso(g, rm, spec, R["robe"], R["robe_dark"], R["trim"], R["robe"],
              R["robe_dark"], R["leather"], waist_r=(0.192, 0.136), chest_r=(0.246, 0.160), pecs=0.0, collar_style="cloth")

    # Multi-layered flowing elder robe with embroidered front stole & gold tassels
    add_robe_skirt(g, rm, spec, R["robe"], R["trim"], length=0.90, hem_r=0.41, waist_r=0.205, pleats=12)

    # Tailored cloth sleeves + flared embroidered cuffs + legs/boots under robe
    for st in ("L", "R"):
        add_leg(g, rm, st, spec, R["leather"], R["robe_dark"], R["dark_leather"], R["trim"], style="ranger", s=0.92)
        add_armored_arm(g, rm, st, spec, R["robe"], R["robe_dark"], R["trim"], R["robe"], style="cloth", s=0.94, pauldron_s=0.82)
        sx = -1 if st == "L" else 1
        with g.push(mat_translate(sx * spec.arm_x, spec.wrist_y + 0.05, 0.01)):
            g.add_revolve([(0.080, -0.068), (0.064, -0.016), (0.054, 0.042)], 20, W, rm.j(f"Forearm_{st}"), region=R["robe_dark"])
            g.add_torus((0, -0.068, 0), 0.081, 0.0065, (0, 1, 0), W, rm.j(f"Forearm_{st}"), segs_R=22, region=R["trim"])

    # Sculpted wise elder face + flowing silver beard + gold-trimmed hood cowl
    add_simple_face_head(rm, spec, R, R["skin"], R["face"], s=1.0, hair_reg=R["beard"], beard=True)
    add_hood_shell(g, rm, spec, R["robe_dark"], R["trim"], hood_h=0.21, open_half_angle=1.02, back_z=-0.024, point_back=0.14)

    # Elder's glowing azure crystal staff in right hand
    jm = rm.joint_frame("Hand_R") @ mat_translate(0, -0.055, 0)
    with g.push(jm):
        _beam(g, (0, 0, -0.68), (0, 0, 1.08), 0.026, rm.j("Hand_R"), R, "wood", segs=10)
        for i in range(4):
            g.add_torus((0, 0, -0.02 + i * 0.065), 0.032, 0.0065, (0, 0, 1), W, rm.j("Hand_R"),
                        segs_R=12, segs_r=5, region=R["leather"])
        g.add_torus((0, 0, 1.06), 0.095, 0.018, (0, 0, 1), W, rm.j("Hand_R"), segs_R=18, segs_r=7,
                    region=R["trim"])
        g.add_sphere((0, 0, 1.16), 0.068, W, rm.j("Hand_R"), rings=10, segs=14, region=R["gem"])
        g.add_sphere((0, 0, 0.94), 0.022, W, rm.j("Hand_R"), rings=6, segs=8, region=R["gem"])

    # Embroidered chest amulet clasp
    g.add_torus((0, spec.shoulder_y - 0.14, 0.172), 0.042, 0.008, (0, 0, 1), W, rm.j("Chest"), segs_R=20, region=R["trim"])
    g.add_sphere((0, spec.shoulder_y - 0.14, 0.178), 0.026, W, rm.j("Chest"), rings=8, segs=10,
                 scale=(0.95, 1.25, 0.5), region=R["gem"])

    _apply_hd_clips(rm, spec, kind="sword")
    return rm


# ---------------------------------------------------------------------------
# 10. Water elemental (mage summon)
# ---------------------------------------------------------------------------


def build_water_elemental():
    rm = RiggedModel("water_elemental")
    atlas = Atlas(size=1024, rows=4, seed=910)
    atlas.add("water", tex_water(256), metallic=0.05, roughness=0.18)
    atlas.add("foam", tex_foam(256), metallic=0.0, roughness=0.32)
    atlas.add("core", make_gold(256, (168, 240, 255), pattern=False), metallic=0.3, roughness=0.08)
    atlas.add("deep", tex_water(256, seed=35), metallic=0.05, roughness=0.22)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.5, 0), root)
    head = rm.add_joint("Head", (0, 1.24, 0), body)
    g = rm.geo

    # Splash pool + a low wave collar
    g.add_revolve([(0.66, 0.0), (0.68, 0.035), (0.52, 0.085), (0.3, 0.115), (0.0, 0.13)], 22, W, root,
                  region=R["water"], center=(0, 0.0, 0), cap_bottom=True)
    # Foam rim riding the outer edge of the pool
    g.add_revolve([(0.66, 0.03), (0.7, 0.05), (0.66, 0.075)], 22, W, root, region=R["foam"],
                  center=(0, 0.0, 0), cap_bottom=False)

    # Water column: single lathe so the silhouette reads as one mass of water
    prof = [(0.44, 0.1), (0.4, 0.2), (0.345, 0.34), (0.33, 0.48), (0.35, 0.62), (0.355, 0.76),
            (0.325, 0.9), (0.27, 1.04), (0.215, 1.16), (0.155, 1.28), (0.095, 1.4), (0.04, 1.5),
            (0.0, 1.56)]
    g.add_revolve(prof, 20, W, body, region=R["water"], center=(0, 0.0, 0), cap_bottom=True)
    # Shoulders swelling out of the column
    for sx in (-1, 1):
        g.add_sphere((sx * 0.26, 0.86, 0.01), 0.16, W, body, rings=8, segs=11, scale=(1.0, 0.9, 1.0),
                     region=R["water"])
    # Glowing core seen through the water
    g.add_sphere((0, 0.74, 0.04), 0.13, W, body, rings=9, segs=12, region=R["core"])
    # Inner bubbles (small, tucked inside the silhouette)
    for i in range(7):
        a = i * 0.9
        g.add_sphere((math.cos(a) * 0.13, 0.4 + 0.11 * i, math.sin(a) * 0.1), 0.032, W, body,
                     rings=5, segs=7, region=R["foam"])

    # Arms: tapering water whips, wrist splash fans instead of ball hands
    for sx in (-1, 1):
        pts = [(sx * 0.3, 0.92, 0.02), (sx * 0.5, 0.8, 0.12), (sx * 0.6, 0.6, 0.22), (sx * 0.62, 0.46, 0.26)]
        g.add_tube(pts, [0.14, 0.11, 0.075, 0.035], 10, W, body, region=R["water"])
        # droplets shed from the wrist
        for k in range(4):
            aa = (k - 1.5) * 0.5
            g.add_sphere((sx * (0.6 + 0.06 * math.cos(aa)), 0.39 - 0.03 * abs(k - 1.5),
                          0.27 + 0.06 * math.sin(aa)), 0.022, W, body, rings=5, segs=7,
                         scale=(0.8, 1.5, 0.8), region=R["foam"])

    # Head: crest plume rather than a ball, plus glowing eyes
    g.add_sphere((0, 1.42, 0.0), 0.14, W, head, rings=9, segs=12, scale=(0.95, 0.8, 0.9), region=R["water"])
    crest = [((0.0, 1.5, 0.0), (0.1, 0.14, 0.08)), ((-0.03, 1.62, -0.02), (0.07, 0.12, 0.06)),
             ((0.04, 1.72, -0.03), (0.045, 0.09, 0.04)), ((-0.01, 1.8, -0.05), (0.025, 0.06, 0.025))]
    for cen, sc in crest:
        g.add_sphere(cen, 1.0, W, head, rings=7, segs=10, scale=sc, region=R["water"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.055, 1.44, 0.105), 0.028, W, head, rings=6, segs=8,
                     scale=(1.3, 0.85, 0.5), region=R["core"])
    # Frosty rim along the crest
    g.add_sphere((0.02, 1.78, -0.04), 0.03, W, head, rings=5, segs=7, region=R["foam"])

    _prop_clips(rm, ["Body", "Head"], sway_amp=0.045, period=2.8, fall_joints=["Body", "Head"], sink=0.4)
    return rm


# ---------------------------------------------------------------------------
# 11. Treant (druid summon)
# ---------------------------------------------------------------------------


def build_treant():
    rm = RiggedModel("treant")
    atlas = Atlas(size=1024, rows=4, seed=911)
    atlas.add("bark", tex_bark(256, seed=41), metallic=0.0, roughness=0.92)
    atlas.add("bark_dark", tex_bark(256, seed=42, base=(66, 46, 30)), metallic=0.0, roughness=0.94)
    atlas.add("leaf", make_fur(256, (78, 148, 60)), metallic=0.0, roughness=0.82)
    atlas.add("leaf_dark", make_fur(256, (46, 100, 46)), metallic=0.0, roughness=0.86)
    atlas.add("moss", make_fur(256, (66, 116, 50)), metallic=0.0, roughness=0.9)
    atlas.add("glow", make_gold(256, (176, 250, 132), pattern=False), metallic=0.1, roughness=0.18)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions

    spec = RigSpec(hip_y=1.0, shoulder_y=1.76, leg_x=0.23, arm_x=0.56)
    create_biped_rig(rm, spec, cape=False)
    g = rm.geo
    chest = rm.j("Chest")

    add_torso(g, rm, spec, R["bark"], R["bark_dark"], R["moss"], R["bark"],
              R["bark_dark"], R["bark"], waist_r=(0.34, 0.25), chest_r=(0.46, 0.31), pecs=0.02)
    # Buttress roots flaring from the hips (treant silhouette cue)
    for i in range(6):
        a = i * 1.047
        _beam(g, (math.sin(a) * 0.2, spec.hip_y - 0.02, math.cos(a) * 0.18),
              (math.sin(a) * 0.52, 0.06, math.cos(a) * 0.46), 0.075, rm.j("Hips"), R, "bark_dark", segs=7)
    # Gnarled bark plates across the chest
    for i in range(5):
        a = -1.0 + i * 0.5
        r0 = 0.32
        _beam(g, (math.sin(a) * r0, spec.hip_y + 0.24, math.cos(a) * (r0 * 0.8)),
              (math.sin(a) * (r0 + 0.06), spec.shoulder_y, math.cos(a) * (r0 * 0.86)),
              0.042, chest, R, "bark_dark", segs=6)

    # Legs: thick root columns
    for st, sx in (("L", -1.0), ("R", 1.0)):
        th, sh, ft = rm.j(f"Thigh_{st}"), rm.j(f"Shin_{st}"), rm.j(f"Foot_{st}")
        add_muscle_limb(g, [(sx * spec.leg_x, spec.thigh_top_y, 0.0), (sx * spec.leg_x, spec.knee_y, 0.0)],
                        [0.2, 0.15], [0.2, 0.15], 9, W, lambda t, p, th=th: [(th, 1.0)], R["bark"])
        add_muscle_limb(g, [(sx * spec.leg_x, spec.knee_y, 0.0), (sx * spec.leg_x, spec.ankle_y, 0.0)],
                        [0.155, 0.13], [0.155, 0.13], 9, W, lambda t, p, sh=sh: [(sh, 1.0)],
                        R["bark_dark"])
        # Splayed root toes
        for k in range(3):
            a = (k - 1) * 0.62
            _beam(g, (sx * spec.leg_x, 0.16, 0.0),
                  (sx * spec.leg_x + math.sin(a) * 0.3, 0.03, math.cos(a) * 0.34), 0.075, ft, R, "bark")

    # Arms: heavy branch limbs
    for st, sx in (("L", -1.0), ("R", 1.0)):
        arm, fore, hand = rm.j(f"Arm_{st}"), rm.j(f"Forearm_{st}"), rm.j(f"Hand_{st}")
        add_muscle_limb(g, [(sx * spec.arm_x, spec.shoulder_y, 0.01),
                            (sx * (spec.arm_x + 0.07), spec.elbow_y + 0.04, 0.02)],
                        [0.2, 0.15], [0.2, 0.15], 9, W, lambda t, p, arm=arm: [(arm, 1.0)], R["bark"])
        add_muscle_limb(g, [(sx * (spec.arm_x + 0.07), spec.elbow_y, 0.02),
                            (sx * (spec.arm_x + 0.05), spec.wrist_y + 0.02, 0.02)],
                        [0.15, 0.12], [0.15, 0.12], 9, W, lambda t, p, fore=fore: [(fore, 1.0)],
                        R["bark_dark"])
        for k in range(3):
            _beam(g, (sx * (spec.arm_x + 0.05), spec.wrist_y - 0.02, 0.02),
                  (sx * (spec.arm_x + 0.05 + 0.075 * (k - 1)), spec.wrist_y - 0.26, 0.02 + 0.075 * (k - 1)),
                  0.042, hand, R, "bark")

    # Head: broad bark mask, deep brow, glowing eyes, antlers
    head = rm.j("Head")
    g.add_sphere((0, spec.head_y + 0.02, 0.01), 0.22, W, head, rings=10, segs=14, scale=(1.0, 1.05, 0.92),
                 region=R["bark"])
    # Brow ridge + cheek planes to break the sphere
    g.add_sphere((0, spec.head_y + 0.12, 0.1), 0.14, W, head, rings=7, segs=10, scale=(1.5, 0.42, 0.8),
                 region=R["bark_dark"])
    g.add_sphere((0, spec.head_y - 0.08, 0.12), 0.09, W, head, rings=7, segs=10, scale=(1.25, 0.55, 0.75),
                 region=R["bark_dark"])
    for sx in (-1, 1):
        g.add_sphere((sx * 0.085, spec.head_y + 0.01, 0.15), 0.042, W, head, rings=6, segs=9,
                     scale=(1.2, 0.8, 0.45), region=R["glow"])
    # Antlers
    for sx in (-1, 1):
        _beam(g, (sx * 0.12, spec.head_y + 0.2, 0.0), (sx * 0.34, spec.head_y + 0.52, -0.05), 0.045, head,
              R, "bark")
        _beam(g, (sx * 0.25, spec.head_y + 0.37, -0.03), (sx * 0.5, spec.head_y + 0.4, 0.07), 0.028, head,
              R, "bark")
        _beam(g, (sx * 0.3, spec.head_y + 0.46, -0.04), (sx * 0.44, spec.head_y + 0.62, -0.02), 0.022, head,
              R, "bark_dark")

    # Canopy: rounded crown mass sitting above and behind the head
    canopy = [((0.0, spec.head_y + 0.44, -0.18), (1.5, 0.85, 1.35)),
              ((-0.3, spec.head_y + 0.32, -0.1), (1.05, 0.7, 1.0)),
              ((0.3, spec.head_y + 0.32, -0.1), (1.05, 0.7, 1.0)),
              ((0.0, spec.head_y + 0.58, -0.32), (1.1, 0.7, 0.95)),
              ((-0.4, spec.shoulder_y + 0.14, -0.1), (0.85, 0.55, 0.8)),
              ((0.4, spec.shoulder_y + 0.14, -0.1), (0.85, 0.55, 0.8)),
              ((-0.2, spec.shoulder_y + 0.18, -0.34), (0.8, 0.5, 0.75)),
              ((0.22, spec.shoulder_y + 0.16, -0.34), (0.78, 0.48, 0.72)),
              ((-0.48, spec.head_y + 0.06, -0.24), (0.6, 0.42, 0.6)),
              ((0.48, spec.head_y + 0.06, -0.24), (0.6, 0.42, 0.6))]
    for i, (cen, sc) in enumerate(canopy):
        g.add_sphere(cen, 0.19, W, head, rings=8, segs=11, scale=sc,
                     region=R["leaf"] if i % 2 == 0 else R["leaf_dark"])
    # Moss over shoulders and chest
    for (mx, my, mz, sx) in ((0.28, 1.56, 0.16, 1.4), (-0.3, 1.4, 0.14, 1.3), (0.06, 1.62, -0.26, 1.2),
                             (-0.16, 1.18, 0.28, 1.1)):
        g.add_sphere((mx, my, mz), 0.12, W, chest, rings=6, segs=9, scale=(sx, 0.45, 1.1), region=R["moss"])

    _apply_hd_clips(rm, spec, kind="ogre")
    return rm


# ---------------------------------------------------------------------------
# Registry
# ---------------------------------------------------------------------------

STRUCTURE_BUILDERS = {
    "town_hall": build_town_hall,
    "barracks": build_barracks,
    "farm": build_farm,
    "gold_mine": build_gold_mine,
    "goblin_shop": build_goblin_shop,
    "blacksmith": build_blacksmith,
    "quartermaster": build_quartermaster,
}

CHARACTER_BUILDERS = {
    "peasant": build_peasant,
    "quest_elder": build_quest_elder,
}

SUMMON_BUILDERS = {
    "water_elemental": build_water_elemental,
    "treant": build_treant,
}

STRUCTURE_CATEGORIES = {
    "town_hall": "hall",
    "barracks": "military",
    "farm": "economy",
    "gold_mine": "resource",
    "goblin_shop": "shop",
    "blacksmith": "craft",
    "quartermaster": "shop",
}

STRUCTURE_LABELS = {
    "town_hall": "town_hall - bell tower hall",
    "barracks": "barracks - drill hall",
    "farm": "farm - ploughed field",
    "gold_mine": "gold_mine - adit + ore cart",
    "goblin_shop": "goblin_shop - market stall",
    "blacksmith": "blacksmith - open forge",
    "quartermaster": "quartermaster - supply depot",
    "peasant": "peasant - worker",
    "quest_elder": "quest_elder - robed elder",
    "water_elemental": "water_elemental - mage summon",
    "treant": "treant - druid summon",
}

# Schema prototypes that used to borrow tower/footman art and now own a dedicated model_kind.
PROTO_MODEL_KINDS = {
    "unit.base.town_hall": "town_hall",
    "unit.base.barracks": "barracks",
    "unit.base.farm": "farm",
    "unit.neutral.gold_mine": "gold_mine",
    "unit.npc.goblin_shop": "goblin_shop",
    "unit.npc.blacksmith": "blacksmith",
    "unit.npc.wow_quartermaster": "quartermaster",
    "unit.base.peasant": "peasant",
    "unit.npc.quest_elder": "quest_elder",
    "unit.summon.water_elemental": "water_elemental",
    "unit.wow.treant": "treant",
    "unit.wow.spirit_wolf": "hunter_pet",
}

# The new meshes are modelled at world scale (1 tile = 1 unit), so the old "tower-sized" scales
# (town_hall 1.65, barracks 1.35, gold_mine 1.4 ...) would blow them up past their footprint.
PROTO_SCALES = {
    "unit.base.town_hall": 1.0,
    "unit.base.barracks": 1.0,
    "unit.base.farm": 1.0,
    "unit.neutral.gold_mine": 1.0,
    "unit.npc.goblin_shop": 1.05,
    "unit.npc.blacksmith": 1.0,
    "unit.npc.wow_quartermaster": 1.0,
    "unit.base.peasant": 0.95,
    "unit.npc.quest_elder": 1.0,
    "unit.summon.water_elemental": 1.0,
    "unit.wow.treant": 1.1,
    "unit.wow.spirit_wolf": 1.0,
}