"""Extra HD world decoration props (bush / dead tree / crystal / mushroom / ruins / fence).

Every prop is a skinned glTF 2.0 .glb with an embedded PBR atlas (baseColor + metallicRoughness)
and the standard clip set Idle / Move / Attack / Cast / Dead so it can be dropped straight into
`assets/wce_hd_art.wmap` and placed from the map editor / MapPacker doodad list.

All generators are deterministic (fixed seeds, no Python `hash()`), so re-running the pipeline
reproduces byte-identical archives.
"""
from __future__ import annotations

import math

import numpy as np
from PIL import Image

from gltf_kit import RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, mat_translate
from materials import Atlas, make_bone, make_fur, make_gold, make_granite, make_stone, make_wood
from hd_common import WHITE as W
from hd_models_extra import _foliage_blob

# ---------------------------------------------------------------------------
# Prop atlas (materials shared by all decoration props)
# ---------------------------------------------------------------------------


def make_crystal_tex(cs, deep, glow, seed=4242):
    """Faceted arcane crystal: vertical light gradient with a few bright cleavage seams."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    grad = np.clip(0.5 + 0.6 * (1.0 - yy), 0.0, 1.15)[..., None]
    base = np.array(deep, np.float32)[None, None, :] * grad
    # Broad internal shading bands (light refracting inside the shard)
    band = (0.9 + 0.1 * np.sin((xx * 1.6 + yy * 2.4) * math.pi * 2.0))[..., None]
    # Two straight cleavage seams
    seam1 = np.abs(((xx * 0.55 + yy * 1.05) % 1.0) - 0.5) < 0.012
    seam2 = np.abs(((xx * 0.9 - yy * 0.6) % 1.0) - 0.5) < 0.009
    glow_c = np.array(glow, np.float32)[None, None, :]
    rgb = base * band
    rgb = rgb + seam1[..., None] * glow_c * 0.55 + seam2[..., None] * glow_c * 0.35
    # Sparse sparkles
    spk = (rng.random((cs, cs)) > 0.995).astype(np.float32)[..., None]
    rgb = rgb + spk * glow_c * 0.8
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_cap_tex(cs, base, spots, seed=991):
    """Round mushroom cap: radial shading with pale warts."""
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    dx, dy = xx - 0.5, yy - 0.5
    r = np.sqrt(dx * dx + dy * dy) * 2.0
    shade = np.clip(1.05 - 0.45 * r, 0.35, 1.0)[..., None]
    rgb = np.array(base, np.float32)[None, None, :] * shade
    # Warts: clustered round spots
    for _ in range(26):
        cx, cy = rng.uniform(0.08, 0.92), rng.uniform(0.08, 0.92)
        rad = rng.uniform(0.018, 0.045)
        m = ((xx - cx) ** 2 + (yy - cy) ** 2) < rad * rad
        rgb[m] = np.array(spots, np.float32)
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_stem_tex(cs, base, seed=992):
    rng = np.random.default_rng(seed)
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / (cs - 1)
    fib = 0.9 + 0.1 * np.sin(xx * 46.0 + rng.uniform(0, 6.3)) + 0.06 * np.sin(xx * 113.0)
    shade = (0.86 + 0.14 * (1.0 - yy)) * fib
    rgb = np.array(base, np.float32)[None, None, :] * shade[..., None]
    out = np.zeros((cs, cs, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return out


def make_prop_atlas(seed):
    atlas = Atlas(size=1024, rows=4, seed=seed)
    atlas.add("bark", make_wood(256, (98, 68, 42), planks=1), metallic=0.0, roughness=0.88)
    atlas.add("bark_dark", make_wood(256, (64, 44, 30), planks=1), metallic=0.0, roughness=0.9)
    atlas.add("wood_plank", make_wood(256, (128, 92, 56), planks=3), metallic=0.0, roughness=0.86)
    atlas.add("leaves", make_fur(256, (44, 104, 46)), metallic=0.0, roughness=0.82)
    atlas.add("leaves_light", make_fur(256, (78, 144, 56)), metallic=0.0, roughness=0.82)
    atlas.add("moss", make_fur(256, (62, 106, 44)), metallic=0.0, roughness=0.9)
    atlas.add("rock", make_granite(256, (132, 134, 138)), metallic=0.0, roughness=0.88)
    atlas.add("stone", make_stone(256, (156, 152, 146), rows=2, cols=2), metallic=0.0, roughness=0.82)
    atlas.add("bone", make_bone(256, (212, 204, 184)), metallic=0.0, roughness=0.74)
    atlas.add("crystal", make_crystal_tex(256, (58, 168, 240), (196, 244, 255)), metallic=0.18, roughness=0.22)
    atlas.add("crystal_core", make_gold(256, (128, 226, 255), pattern=True), metallic=0.3, roughness=0.3)
    atlas.add("cap", make_cap_tex(256, (176, 52, 44), (240, 230, 208)), metallic=0.0, roughness=0.62)
    atlas.add("stem", make_stem_tex(256, (228, 218, 194)), metallic=0.0, roughness=0.72)
    return atlas


def _prop_clips(rm, sway_joints, sway_amp=0.012, period=4.0, fall_joints=None, sink=0.25):
    """Standard 5-clip set for static decoration props."""
    def sway(t, dur, mult=1.0):
        w = 2.0 * math.pi * t / dur
        out = {}
        for k, name in enumerate(sway_joints):
            ph = k * 0.7
            out[name] = (sway_amp * mult * math.sin(w + ph), 0.0, sway_amp * 0.8 * mult * math.cos(w + ph))
        return out

    rm.add_clip("Idle", period, 12, lambda t: sway(t, period, 1.0))
    rm.add_clip("Move", period, 12, lambda t: sway(t, period, 1.0))
    rm.add_clip("Attack", 0.6, 20, lambda t: sway(t, 0.6, 6.0))
    rm.add_clip("Cast", 0.9, 18, lambda t: sway(t, 0.9, 4.0))

    fall_j = list(fall_joints if fall_joints else sway_joints)

    def dead(t):
        p = min(1.0, t / 1.0)
        e = p * p
        rot = {name: (-0.55 * e, 0.0, 0.0) for name in fall_j}
        return rot, (0.0, -sink * e, -0.18 * e)

    rm.add_clip("Dead", 1.25, 20, dead)


# ---------------------------------------------------------------------------
# 1. Bush / shrub cluster
# ---------------------------------------------------------------------------


def build_bush_hd():
    rm = RiggedModel("bush")
    atlas = make_prop_atlas(821)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.36, 0), root)
    top = rm.add_joint("Top", (0, 0.62, 0), body)
    g = rm.geo

    # Low woody stems fanning out of the ground
    rng = np.random.default_rng(7)
    for k in range(5):
        a = k * 2.0 * math.pi / 5 + 0.4
        r0 = 0.1 + 0.05 * rng.random()
        p0 = (math.cos(a) * r0, 0.02, math.sin(a) * r0)
        p1 = (math.cos(a) * 0.26, 0.3, math.sin(a) * 0.26)
        p2 = (math.cos(a) * 0.42, 0.52, math.sin(a) * 0.42)
        g.add_tube([p0, p1, p2], [0.045, 0.032, 0.016], 6, W, body, region=R["bark_dark"])

    # Dense leaf mass: overlapping lumps forming a rounded, slightly irregular shrub
    lumps = [
        ((0.0, 0.44, 0.0), (0.46, 0.34, 0.44), 11, "leaves"),
        ((0.34, 0.38, 0.18), (0.32, 0.26, 0.3), 21, "leaves_light"),
        ((-0.32, 0.4, -0.12), (0.33, 0.27, 0.31), 31, "leaves"),
        ((0.06, 0.56, 0.3), (0.3, 0.24, 0.28), 41, "leaves_light"),
        ((-0.14, 0.58, -0.3), (0.29, 0.24, 0.27), 51, "leaves"),
        ((0.2, 0.62, -0.06), (0.26, 0.22, 0.24), 61, "leaves_light"),
        ((0.0, 0.72, 0.02), (0.22, 0.17, 0.21), 71, "leaves"),
    ]
    for cen, sc, seed, key in lumps:
        wt = top if cen[1] > 0.55 else body
        _foliage_blob(g, cen, sc, np.array([1.0, 1.0, 1.0, 1.0], np.float32), wt, key, R, seed=seed)

    # A couple of berries / bright leaf tips for silhouette interest
    for k in range(9):
        a = k * 0.7 + 0.2
        rr = 0.34 + 0.1 * ((k * 37) % 5) / 5.0
        y = 0.5 + 0.16 * ((k * 53) % 4) / 4.0
        g.add_sphere((math.cos(a) * rr, y, math.sin(a) * rr), 0.032, W, top, rings=5, segs=7, region=R["leaves_light"])

    _prop_clips(rm, ["Body", "Top"], sway_amp=0.02, period=3.6, fall_joints=["Body", "Top"], sink=0.2)
    return rm


# ---------------------------------------------------------------------------
# 2. Dead / blighted tree
# ---------------------------------------------------------------------------


def build_dead_tree_hd():
    rm = RiggedModel("dead_tree")
    atlas = make_prop_atlas(822)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    trunk = rm.add_joint("Trunk", (0, 1.2, 0), root)
    crown = rm.add_joint("Crown", (0, 2.6, 0), trunk)
    g = rm.geo

    # Gnarled tapering trunk with a twist: swept tube along a slightly bent spine.
    # Split into a lower (Trunk bone) and upper (Crown bone) sweep because add_tube caps
    # require a single weight spec instead of a per-vertex callable.
    spine_low = [(0.0, 0.0, 0.0), (0.06, 0.7, 0.04), (-0.04, 1.5, -0.05)]
    g.add_tube(spine_low, [0.34, 0.27, 0.2], 12, W, trunk, region=R["bark"])
    spine_up = [(-0.04, 1.48, -0.05), (0.03, 2.3, 0.06), (-0.02, 3.0, 0.0)]
    g.add_tube(spine_up, [0.2, 0.13, 0.07], 12, W, crown, region=R["bark"])
    # Root flares
    for k in range(6):
        a = k * 2.0 * math.pi / 6 + 0.25
        p0 = (math.cos(a) * 0.62, 0.02, math.sin(a) * 0.62)
        p1 = (math.cos(a) * 0.26, 0.34, math.sin(a) * 0.26)
        g.add_tube([p0, ((p0[0] + p1[0]) * 0.55, 0.12, (p0[2] + p1[2]) * 0.55), p1],
                   [0.055, 0.08, 0.1], 8, W, root, region=R["bark_dark"])

    # Bare angular branches, each with two forked twigs
    branches = [
        ((0.0, 1.5, 0.0), (0.85, 2.5, 0.35), 0.5),
        ((0.0, 1.8, 0.0), (-0.8, 2.75, 0.5), 0.55),
        ((0.0, 2.0, 0.0), (0.25, 3.1, 0.85), 0.5),
        ((0.0, 2.05, 0.0), (-0.3, 3.2, -0.8), 0.5),
        ((0.0, 2.3, 0.0), (0.1, 3.6, 0.05), 0.45),
        ((0.0, 1.65, 0.0), (-0.55, 2.35, -0.6), 0.5),
    ]
    for bi, (p0, p2, r0) in enumerate(branches):
        pm = ((p0[0] + p2[0]) * 0.55, (p0[1] + p2[1]) * 0.52, (p0[2] + p2[2]) * 0.55)
        wt = crown if p0[1] > 1.6 else trunk
        g.add_tube([p0, pm, p2], [r0 * 0.3, r0 * 0.2, 0.035], 7, W, wt, region=R["bark_dark"])
        for sgn in (-1, 1):
            q = (p2[0] + sgn * 0.3, p2[1] + 0.28, p2[2] + sgn * 0.18)
            g.add_tube([pm, q], [0.05, 0.014], 6, W, wt, region=R["bark"])
            # Withered twig claws
            g.add_sphere(q, 0.02, W, wt, rings=4, segs=6, region=R["bark_dark"])

    _prop_clips(rm, ["Trunk", "Crown"], sway_amp=0.014, period=5.2, fall_joints=["Trunk", "Crown"], sink=0.3)
    return rm


# ---------------------------------------------------------------------------
# 3. Arcane crystal cluster
# ---------------------------------------------------------------------------


def _faceted_shard(g, base, radius, height, sides, tilt_x, tilt_z, yaw, wt, region):
    """Crisp low-poly crystal shard: flat-shaded facets, tapered to a sharp point."""
    M = mat_translate(*base) @ mat_rot_y(yaw) @ mat_rot_z(tilt_z) @ mat_rot_x(tilt_x)

    def tf(p):
        v = M @ np.array([p[0], p[1], p[2], 1.0], float)
        return v[:3]

    rings = [(0.0, radius), (height * 0.56, radius * 0.88), (height * 0.84, radius * 0.5)]
    ring_pts = []
    for y, rad in rings:
        pts = []
        for k in range(sides):
            a = 2.0 * math.pi * k / sides + math.pi / sides
            pts.append(tf((math.cos(a) * rad, y, math.sin(a) * rad)))
        ring_pts.append(pts)
    tip = tf((0.0, height, 0.0))

    def emit_quad(quad, uvs):
        n = np.cross(quad[1] - quad[0], quad[3] - quad[0])
        ln = np.linalg.norm(n)
        n = n / ln if ln > 1e-9 else np.array([0.0, 1.0, 0.0])
        centre = np.mean(quad, axis=0)
        axis_pt = tf((0.0, float(np.mean([q[1] for q in quad])), 0.0))
        if float(np.dot(n, centre - axis_pt)) < 0:
            n = -n
        i0 = len(g.pos)
        for p, (u, v) in zip(quad, uvs):
            tu, tv = region.map(u, v)
            g.add_vertex(tuple(p), tuple(n), (tu, tv), W, wt)
        g.add_quad_idx(i0, i0 + 1, i0 + 2, i0 + 3)

    def emit_tri(tri, uvs):
        n = np.cross(tri[1] - tri[0], tri[2] - tri[0])
        ln = np.linalg.norm(n)
        n = n / ln if ln > 1e-9 else np.array([0.0, 1.0, 0.0])
        centre = np.mean(tri, axis=0)
        axis_pt = tf((0.0, rings[-1][0], 0.0))
        if float(np.dot(n, centre - axis_pt)) < 0:
            n = -n
        i0 = len(g.pos)
        for p, (u, v) in zip(tri, uvs):
            tu, tv = region.map(u, v)
            g.add_vertex(tuple(p), tuple(n), (tu, tv), W, wt)
        g.add_tri_idx(i0, i0 + 1, i0 + 2)

    for ri in range(len(rings) - 1):
        r0, r1 = ring_pts[ri], ring_pts[ri + 1]
        for k in range(sides):
            k2 = (k + 1) % sides
            emit_quad([r0[k], r0[k2], r1[k2], r1[k]],
                      [(k / sides, ri * 0.5), ((k + 1) / sides, ri * 0.5),
                       ((k + 1) / sides, (ri + 1) * 0.5), (k / sides, (ri + 1) * 0.5)])
    top_ring = ring_pts[-1]
    for k in range(sides):
        k2 = (k + 1) % sides
        emit_tri([top_ring[k], top_ring[k2], tip],
                 [(k / sides, 0.5), ((k + 1) / sides, 0.5), (0.5, 1.0)])


def build_crystal_hd():
    rm = RiggedModel("crystal")
    atlas = make_prop_atlas(823)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    core = rm.add_joint("Core", (0, 0.5, 0), root)
    g = rm.geo

    # Rocky base mound with moss
    g.add_sphere((0, 0.08, 0), 0.52, W, root, rings=10, segs=16, scale=(1.0, 0.4, 0.95), region=R["rock"])
    for k in range(5):
        a = k * 1.257 + 0.3
        g.add_sphere((math.cos(a) * 0.44, 0.06, math.sin(a) * 0.44), 0.16, W, root,
                     rings=7, segs=10, scale=(1.0, 0.55, 1.0), region=R["rock"])
    _foliage_blob(g, (0.3, 0.18, 0.22), (0.22, 0.07, 0.22), W, root, "moss", R, seed=313)
    _foliage_blob(g, (-0.26, 0.16, -0.3), (0.2, 0.06, 0.2), W, root, "moss", R, seed=317)

    # Crystal shards: one tall master shard + satellites of varying size and tilt
    _faceted_shard(g, (0.0, 0.14, 0.0), 0.27, 1.85, 6, 0.05, -0.03, 0.0, core, R["crystal"])
    shards = [
        ((0.34, 0.12, 0.16), 0.16, 1.05, 0.30, -0.24, 0.9),
        ((-0.3, 0.12, 0.24), 0.15, 0.9, -0.32, 0.2, 2.1),
        ((0.14, 0.1, -0.34), 0.13, 0.72, 0.24, 0.28, 3.6),
        ((-0.22, 0.1, -0.22), 0.11, 0.54, -0.36, -0.22, 5.0),
        ((0.4, 0.08, -0.12), 0.09, 0.4, 0.42, 0.12, 1.4),
    ]
    for base, rad, h, tx, tz, yaw in shards:
        _faceted_shard(g, base, rad, h, 6, tx, tz, yaw, core, R["crystal"])

    _prop_clips(rm, ["Core"], sway_amp=0.02, period=3.2, fall_joints=["Core"], sink=0.35)
    return rm


# ---------------------------------------------------------------------------
# 4. Mushroom cluster
# ---------------------------------------------------------------------------


def _mushroom(g, base, stem_h, cap_r, wt, R, yaw, lean_x=0.0, lean_z=0.0):
    with g.push(mat_translate(*base) @ mat_rot_y(yaw) @ mat_rot_z(lean_z) @ mat_rot_x(lean_x)):
        g.add_revolve([(cap_r * 0.42, 0.0), (cap_r * 0.3, stem_h * 0.55), (cap_r * 0.34, stem_h)],
                      10, W, wt, region=R["stem"])
        # Cap: squashed dome + thin gill ring underneath
        g.add_sphere((0, stem_h + cap_r * 0.18, 0), cap_r, W, wt, rings=9, segs=16,
                     scale=(1.0, 0.62, 1.0), region=R["cap"])
        g.add_revolve([(cap_r * 0.98, stem_h - cap_r * 0.03), (cap_r * 0.55, stem_h + 0.02)],
                      14, W, wt, region=R["cap"])


def build_mushroom_hd():
    rm = RiggedModel("mushroom")
    atlas = make_prop_atlas(824)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.18, 0), root)
    g = rm.geo

    # Mossy ground patch
    g.add_sphere((0, 0.02, 0), 0.42, W, root, rings=8, segs=14, scale=(1.0, 0.16, 1.0), region=R["moss"])
    _mushroom(g, (0.0, 0.02, 0.0), 0.46, 0.26, body, R, 0.0, 0.04, 0.03)
    _mushroom(g, (0.3, 0.02, 0.16), 0.3, 0.18, body, R, 1.1, -0.06, 0.05)
    _mushroom(g, (-0.26, 0.02, 0.2), 0.26, 0.15, body, R, 2.4, 0.07, -0.04)
    _mushroom(g, (0.12, 0.02, -0.3), 0.2, 0.12, body, R, 3.6, -0.05, -0.08)
    _mushroom(g, (-0.2, 0.02, -0.22), 0.16, 0.1, body, R, 4.8, 0.09, 0.02)

    _prop_clips(rm, ["Body"], sway_amp=0.03, period=2.8, fall_joints=["Body"], sink=0.15)
    return rm


# ---------------------------------------------------------------------------
# 5. Ruined stone wall segment
# ---------------------------------------------------------------------------


def build_ruins_hd():
    rm = RiggedModel("ruins_wall")
    atlas = make_prop_atlas(825)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo

    # Rubble field (partially sunken, darker than the wall so it reads as ground debris)
    rubble_tint = np.array([0.72, 0.70, 0.68, 1.0], np.float32)
    for k in range(7):
        a = k * 0.9 + 0.2
        rr = 0.78 + 0.38 * ((k * 29) % 7) / 7.0
        rad = 0.12 + 0.05 * (k % 3)
        g.add_sphere((math.cos(a) * rr, rad * 0.42, math.sin(a) * rr), rad, rubble_tint, root,
                     rings=6, segs=9, scale=(1.25, 0.72, 1.0), region=R["rock"])

    # Broken wall: four stepped courses with a jagged, collapsing top edge
    course_h = 0.42
    lengths = [(0.0, 2.6, 1.0), (0.06, 2.15, 0.94), (-0.05, 1.5, 0.9), (0.03, 0.85, 0.86)]
    for ci, (xoff, length, h) in enumerate(lengths):
        y = 0.16 + ci * course_h
        blocks = max(3, int(length / 0.55))
        for bi in range(blocks):
            bw = length / blocks
            bx = xoff - length * 0.5 + bw * (bi + 0.5)
            # Jagged collapse: outer blocks get shorter / tipsy
            fall = ci * 0.35 + abs(bi - blocks * 0.5) / max(1.0, blocks * 0.5)
            bh = course_h * (0.9 - 0.2 * min(1.0, fall))
            tilt = 0.012 * math.sin(bi * 2.1 + ci)
            with g.push(mat_translate(bx, y + bh * 0.5, 0.02 * ci) @ mat_rot_y(tilt) @ mat_rot_z(0.012 * math.sin(bi + ci))):
                g.add_rounded_box((0, 0, 0), (bw * 1.01, bh * 1.01, 0.48 - 0.04 * ci), 0.028, W, root,
                                  region=R["stone"] if (bi + ci) % 3 else R["rock"])
        # Moss creeping along the course seam
    _foliage_blob(g, (-0.6, 0.3, 0.26), (0.4, 0.1, 0.16), W, root, "moss", R, seed=401)
    _foliage_blob(g, (0.7, 0.72, -0.2), (0.34, 0.09, 0.14), W, root, "moss", R, seed=407)

    # Toppled column drum lying half-buried on the rubble
    with g.push(mat_translate(1.4, 0.24, 0.36) @ mat_rot_z(1.45) @ mat_rot_y(0.5)):
        g.add_revolve([(0.24, -0.44), (0.24, 0.44)], 14, W, root, region=R["stone"], cap_top=True, cap_bottom=True)

    _prop_clips(rm, [], sway_amp=0.0, period=6.0, fall_joints=[], sink=0.0)
    return rm


# ---------------------------------------------------------------------------
# 6. Wooden fence segment
# ---------------------------------------------------------------------------


def build_fence_hd():
    rm = RiggedModel("wood_fence")
    atlas = make_prop_atlas(826)
    rm.albedo_pil, rm.mr_pil = atlas.build_images()
    R = atlas.regions
    root = rm.add_joint("Root", (0, 0, 0))
    g = rm.geo

    posts = [(-1.15, 0.0), (-0.38, 0.03), (0.4, -0.02), (1.16, 0.02)]
    for px, tilt in posts:
        with g.push(mat_translate(px, 0.0, 0.0) @ mat_rot_z(tilt)):
            # Post with a pointed hand-cut top
            g.add_revolve([(0.085, 0.0), (0.078, 0.8), (0.072, 0.92), (0.02, 1.02)], 8, W, root,
                          region=R["wood_plank"], cap_bottom=True)
            # Small bark knot flush with the post surface
            g.add_sphere((0, 0.28, 0.075), 0.038, W, root, rings=5, segs=7, scale=(1.6, 1.3, 0.55), region=R["bark_dark"])
    # Two rails following a slight sag between posts
    for ry, sag in ((0.78, 0.05), (0.44, 0.035)):
        pts = []
        for i in range(9):
            t = i / 8.0
            x = -1.2 + 2.4 * t
            y = ry - sag * math.sin(math.pi * t) + 0.01 * math.sin(t * 9.0)
            pts.append((x, y, 0.02 * math.sin(t * 12.0)))
        g.add_tube(pts, [0.055] * 9, 7, W, root, region=R["wood_plank"])

    _prop_clips(rm, [], sway_amp=0.0, period=6.0, fall_joints=[], sink=0.0)
    return rm


EXTRA_WORLD_PROPS = {
    "bush": build_bush_hd,
    "dead_tree": build_dead_tree_hd,
    "crystal": build_crystal_hd,
    "mushroom": build_mushroom_hd,
    "ruins_wall": build_ruins_hd,
    "wood_fence": build_fence_hd,
}

# Mapping used for the art catalog: placement kind -> categories for the editor palette
PROP_CATEGORIES = {
    "bush": "foliage",
    "dead_tree": "tree",
    "crystal": "prop",
    "mushroom": "foliage",
    "ruins_wall": "ruin",
    "wood_fence": "structure",
}