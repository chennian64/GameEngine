"""New batch of 32 high-detail spell VFX flipbooks (4x4 grid, 256x256 frames, 1024x1024 sheet, 30 fps)
plus projectile / ground magic-circle sprites.

Uses vectorized numpy fields, smooth value noise and scipy polar warping for swirling fire, shadow,
fel mist and psychic clouds, and analytic segment distances for razor lightning and slash arcs.
"""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw
from scipy.ndimage import map_coordinates

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"

# name -> (Chinese label, school_hint, blend_hint)
NEW_VFX = {
    "arcane_explosion": ("奥术爆破", "arcane", "additive"),
    "arcane_missiles": ("奥术弹幕", "arcane", "additive"),
    "pyroblast": ("炎爆术", "fire", "additive"),
    "meteor_shower": ("流星火雨", "fire", "additive"),
    "mind_blast": ("心灵震爆", "shadow", "additive"),
    "shadow_nova": ("暗影新星", "shadow", "additive"),
    "devouring_plague": ("噬灵疫病", "shadow", "additive"),
    "soul_siphon": ("灵魂虹吸", "shadow", "additive"),
    "chaos_bolt": ("混乱魔焰", "fel/fire", "additive"),
    "charge_rush": ("英勇冲锋", "physical", "additive"),
    "whirlwind_blades": ("旋风斩", "physical", "additive"),
    "poison_fan": ("剧毒刀扇", "nature/poison", "additive"),
    "shadow_step": ("暗影步", "shadow", "additive"),
    "eviscerate": ("剔骨终结", "physical/blood", "additive"),
    "holy_nova": ("神圣新星", "holy", "additive"),
    "judgement": ("圣光审判", "holy", "additive"),
    "consecration": ("圣光奉献", "holy", "additive"),
    "shield_barrier": ("真言术·盾", "holy/arcane", "additive"),
    "moonfire": ("月火术", "arcane/nature", "additive"),
    "starfall": ("星辰坠落", "arcane/nature", "additive"),
    "chain_lightning": ("闪电链", "nature/lightning", "additive"),
    "frost_shock": ("冰霜震击", "frost", "additive"),
    "lava_burst": ("熔岩爆裂", "fire/frost", "additive"),
    "bloodlust": ("嗜血战吼", "bloodlust/fire", "additive"),
    "battle_roar": ("战吼狂怒", "physical", "additive"),
    "shield_wall": ("盾墙精通", "physical/holy", "additive"),
    "dispel_magic": ("驱散魔法", "holy/arcane", "additive"),
    "summon_portal": ("召唤传送门", "arcane/fel", "additive"),
    "devotion_aura": ("虔诚光环", "holy", "additive"),
    "level_up": ("升级辉光", "holy/arcane", "additive"),
    "craft": ("锻造制造", "fire/physical", "additive"),
    "war_stomp": ("战争践踏", "physical", "additive"),
}

PROJECTILE_SPRITES = {
    "proj_arcane": ("奥术飞弹", (186, 112, 255)),
    "proj_fel": ("邪能火球", (96, 255, 96)),
    "proj_shadow": ("暗影箭", (178, 72, 255)),
    "proj_moon": ("月光宝珠", (140, 210, 255)),
    "proj_holy": ("圣光弹", (255, 226, 110)),
    "proj_lava": ("熔岩弹", (255, 120, 36)),
    "proj_frost_shard": ("冰棱镖", (140, 232, 255)),
    "proj_lightning_orb": ("闪电球", (110, 205, 255)),
    "proj_poison": ("剧毒镖", (116, 245, 70)),
    "magic_circle_arcane": ("奥术法阵", (130, 160, 255)),
    "magic_circle_fel": ("邪能召唤阵", (110, 255, 130)),
}


def _smooth_noise(seed, h, w, cells_y, cells_x):
    rng = np.random.default_rng(seed)
    g = rng.random((max(2, cells_y), max(2, cells_x))).astype(np.float32)
    im = Image.fromarray((g * 255).astype(np.uint8)).resize((w, h), Image.Resampling.BICUBIC)
    return np.asarray(im, dtype=np.float32) / 255.0


def _fbm(seed, h, w, octaves=(6, 12, 24, 48), weights=(0.45, 0.3, 0.17, 0.08)):
    out = np.zeros((h, w), np.float32)
    for i, c in enumerate(octaves):
        n = _smooth_noise(seed + i * 977, h, w, c, c)
        out += weights[i] * n
    return np.clip(out, 0.0, 1.0)


def _warp_noise(noise, dy, dx, angle_rad):
    """Rotate coordinates (dy, dx in [-1,1]) and sample noise."""
    cs, sn = math.cos(angle_rad), math.sin(angle_rad)
    ry = cs * dy - sn * dx
    rx = sn * dy + cs * dx
    h, w = noise.shape
    cy = (ry * 0.5 + 0.5) * (h - 1)
    cx = (rx * 0.5 + 0.5) * (w - 1)
    return map_coordinates(noise, [np.clip(cy, 0, h - 1), np.clip(cx, 0, w - 1)], order=1, mode="nearest")


def _seg_dist(px, py, x0, y0, x1, y1):
    vx, vy = x1 - x0, y1 - y0
    wx, wy = px - x0, py - y0
    denom = vx * vx + vy * vy + 1e-9
    t = np.clip((wx * vx + wy * vy) / denom, 0.0, 1.0)
    ddx = wx - t * vx
    ddy = wy - t * vy
    return np.sqrt(ddx * ddx + ddy * ddy)


def _lightning_field(rr, ang, u, n_bolts=7, seed=1, intensity=1.0):
    """Multi-layered branching plasma bolts (hot white core + electric cyan halo + crackling forks)."""
    out = np.zeros_like(rr)
    px = np.cos(ang) * rr
    py = np.sin(ang) * rr
    for b in range(n_bolts):
        base_a = b * (2 * math.pi / n_bolts) + math.sin(b * 3.1 + seed) * 0.32 + 0.22 * math.sin(u * 8 + b)
        pts = []
        for k in range(6):
            rad = 0.03 + (k / 5.0) * (0.72 + 0.14 * math.sin(u * 10 + b))
            jitter = (0.0 if k in (0, 5) else math.sin(u * 31 + b * 7.3 + k * 11.1) * 0.26)
            a = base_a + jitter
            pts.append((math.cos(a) * rad, math.sin(a) * rad))
        dmin = np.full_like(rr, 10.0)
        for k in range(5):
            d = _seg_dist(px, py, pts[k][0], pts[k][1], pts[k + 1][0], pts[k + 1][1])
            dmin = np.minimum(dmin, d)
        # Secondary fork branching from mid-vertex for rich organic lightning silhouette
        mid_x, mid_y = pts[2]
        fa = base_a + (0.48 if (b % 2 == 0) else -0.48) + 0.15 * math.sin(u * 19 + b)
        fx, fy = mid_x + math.cos(fa) * 0.28, mid_y + math.sin(fa) * 0.28
        dfork = _seg_dist(px, py, mid_x, mid_y, fx, fy)
        flick = 0.35 + 0.65 * (max(0.0, math.sin(u * math.pi * 2 + b * 1.7)) ** 0.35)
        glow = (np.exp(-dmin / 0.036) * 0.55 + np.exp(-dmin / 0.011) * 1.25 + np.exp(-dmin / 0.004) * 1.65 +
                np.exp(-dfork / 0.018) * 0.65 + np.exp(-dfork / 0.005) * 1.1)
        out += glow * flick * intensity
    return out


def _star_flare(ang, rr, rays=6, rot=0.0, sharp=26):
    spokes = np.power(np.maximum(0.0, np.abs(np.cos(ang * (rays * 0.5) + rot))), sharp)
    return spokes * np.exp(-rr * 3.2)


def render_vfx_frame(name, idx, N, rng_ctx):
    u = idx / (N - 1)
    S = 256
    fbm1 = rng_ctx["fbm1"]
    fbm2 = rng_ctx["fbm2"]
    # Grid in [-1, 1] (full radius = 1.0 at edge of cell center to border)
    lin = np.linspace(-1.0, 1.0, S, dtype=np.float32)
    gx, gy = np.meshgrid(lin, lin)  # gx -> x right, gy -> y down
    dx, dy = gx, gy
    rr = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)

    R_ch = np.zeros_like(rr)
    G_ch = np.zeros_like(rr)
    B_ch = np.zeros_like(rr)
    A = np.zeros_like(rr)

    def emit(r, g, b, alpha):
        nonlocal R_ch, G_ch, B_ch, A
        R_ch = np.maximum(R_ch, r)
        G_ch = np.maximum(G_ch, g)
        B_ch = np.maximum(B_ch, b)
        A = np.maximum(A, np.clip(alpha, 0.0, 1.0))

    if name == "arcane_explosion":
        fade = (1 - u) ** 1.3
        R_ring = 0.15 + 0.82 * u ** 0.55
        ring1 = np.exp(-((rr - R_ring) ** 2) / 0.0035) * fade * 1.4
        ring2 = np.exp(-((rr - (R_ring * 0.66)) ** 2) / 0.0025) * fade
        rune = np.power(np.maximum(0, np.cos(ang * 8 - u * 4)), 12) * np.exp(-((rr - R_ring * 0.83) ** 2) / 0.006) * fade
        core = np.exp(-(rr ** 2) / 0.05) * max(0.0, 1 - u * 3) * 1.6
        hexgrid = (np.abs(np.sin(ang * 3)) < 0.08) * np.exp(-((rr - 0.55) ** 2) / 0.05) * fade * 0.5
        emit(130 * ring1 + 180 * ring2 + 120 * rune + 210 * core + 140 * hexgrid,
             70 * ring1 + 90 * ring2 + 80 * rune + 170 * core + 80 * hexgrid,
             255 * (ring1 + ring2 + rune + core + hexgrid), ring1 + ring2 + rune + core + hexgrid)
    elif name == "arcane_missiles":
        acc = np.zeros_like(rr)
        heads = np.zeros_like(rr)
        for k in range(5):
            a0 = k * 2 * math.pi / 5 + u * 4.5
            for st in range(8):
                phase = (u * 2.2 - st * 0.09 - k * 0.04)
                if 0.0 < phase < 1.0:
                    rad = 0.06 + phase * 0.86
                    a = a0 + phase * 1.25
                    mx, my = math.cos(a) * rad, math.sin(a) * rad
                    px0, py0 = math.cos(a - 0.32) * max(0.04, rad - 0.24), math.sin(a - 0.32) * max(0.04, rad - 0.24)
                    d = _seg_dist(dx, dy, px0, py0, mx, my)
                    w_tail = 0.032 * (1 - st * 0.07)
                    acc += (np.exp(-d / (w_tail * 1.8)) * 0.8 + np.exp(-d / w_tail) * 1.6)
                    heads += np.exp(-((dx - mx) ** 2 + (dy - my) ** 2) / 0.0022) * 1.8
        star = _star_flare(ang - u * 5, rr, rays=10, sharp=18) * (1 - u) * 0.8
        R_ch = np.clip(140 * (acc + star) + 140 * heads, 0, 255)
        G_ch = np.clip(95 * acc + 140 * star + 120 * heads, 0, 255)
        B_ch = np.clip(255 * (acc + heads + star), 0, 255)
        A = np.clip(acc * 0.85 + heads + star, 0, 1) * min(1.0, (1 - u) * 3.5)

    elif name == "pyroblast":
        # High-contrast incandescent fireball burst: white-gold plasma core -> fiery orange turbulence -> ember sparks
        R_boom = 0.18 + 0.66 * (u ** 0.45)
        w1 = _warp_noise(fbm1, dy + 0.18 * (fbm2 - 0.5), dx + 0.18 * (fbm1 - 0.5), u * 2.4)
        w2 = _warp_noise(fbm2, dy, dx, -u * 3.6)
        turb = w1 * 0.62 + w2 * 0.38
        radial = np.exp(-(rr ** 2) / np.maximum(0.015, (R_boom * (0.68 + 0.52 * turb)) ** 2))
        heat = radial * (1.45 - 0.72 * u) * (0.45 + 0.95 * turb)
        shock = np.exp(-((rr - R_boom * 0.95) ** 2) / (0.003 + 0.005 * u)) * (1 - u) * 1.25
        flash = np.exp(-(rr ** 2) / (0.06 + 0.04 * u)) * max(0.0, 1 - u * 2.6) * 2.4
        sparks = np.zeros_like(rr)
        for k in range(24):
            a = k * 2.399 + 0.2 * math.sin(k * 3.1)
            d = (0.06 + u * 0.80) * (0.55 + 0.45 * ((k % 7) / 6.0))
            sx, sy = math.cos(a) * d, math.sin(a) * d
            tx, ty = math.cos(a) * max(0.0, d - 0.11), math.sin(a) * max(0.0, d - 0.11)
            ds = _seg_dist(dx, dy, tx, ty, sx, sy)
            sparks += np.exp(-ds / 0.014) * (1 - u) * 1.35
        total = heat + shock + flash + sparks
        r_c = 255 * np.clip(total * 1.25, 0, 1.0)
        g_c = 255 * np.clip(np.power(np.clip(total, 0, 2.0), 1.35) * 0.72 + flash * 0.55, 0, 1.0)
        b_c = 255 * np.clip(np.power(np.clip(total, 0, 2.0), 2.6) * 0.28 + flash * 0.48, 0, 1.0)
        emit(r_c, g_c, b_c, np.clip(total * 1.15, 0, 1) * min(1.0, (1 - u) * 3.2))
    elif name == "meteor_shower":
        streaks = np.zeros_like(rr)
        heads = np.zeros_like(rr)
        impacts = np.zeros_like(rr)
        targets = [(-0.42, 0.25), (0.38, 0.12), (-0.05, -0.18), (0.25, -0.38), (-0.38, -0.28)]
        for m, (tx, ty) in enumerate(targets):
            tm = u - m * 0.10
            if -0.02 < tm < 0.52:
                prog = min(1.0, max(0.0, tm) / 0.50)
                hx, hy = tx - 0.75 * (1 - prog), ty - 0.95 * (1 - prog)
                tx0, ty0 = hx - 0.62 * 0.5, hy - 0.78 * 0.5
                d = _seg_dist(dx, dy, tx0, ty0, hx, hy)
                n_tr = _warp_noise(fbm2, dx, dy, u * 3.0 + m)
                streaks += (np.exp(-d / 0.07) * 0.85 + np.exp(-d / 0.025) * 1.8) * (0.7 + 0.5 * n_tr)
                heads += np.exp(-((dx - hx) ** 2 + (dy - hy) ** 2) / 0.008) * 2.6 + np.exp(-((dx - hx) ** 2 + (dy - hy) ** 2) / 0.03) * 1.2
            elif tm >= 0.52:
                tu = (tm - 0.52) / 0.55
                if tu < 1.0:
                    d_ring = np.abs(np.hypot((dx - tx) * 1.1, (dy - ty) * 1.5) - (0.06 + 0.34 * tu ** 0.5))
                    impacts += np.exp(-d_ring / (0.035 + 0.04 * tu)) * (1 - tu) ** 1.2 * 1.5
                    impacts += np.exp(-((dx - tx) ** 2 + (dy - ty) ** 2) / (0.015 + 0.03 * tu)) * max(0.0, 1 - tu * 2.2) * 2.0
        v = streaks + heads + impacts
        R_ch = np.clip(255 * v, 0, 255)
        G_ch = np.clip(155 * (streaks * 0.7 + heads * 0.8 + impacts) + 80 * heads, 0, 255)
        B_ch = np.clip(50 * (heads + impacts * 0.6), 0, 255)
        A = np.clip(v * 0.9, 0, 1)

    elif name == "mind_blast":
        # Psychic violet-magenta shockwave with ghostly brainwave rings & dark void center
        fade = (1 - u) ** 1.2
        R1 = 0.12 + 0.86 * u ** 0.48
        R2 = 0.1 + 0.62 * max(0.0, u - 0.08) ** 0.55
        w1 = np.exp(-((rr - R1) ** 2) / 0.005) * fade * 1.5
        w2 = np.exp(-((rr - R2) ** 2) / 0.003) * fade
        ripples = (0.5 + 0.5 * np.sin(rr * 46 - u * 34)) * np.exp(-((rr - R1 * 0.55) ** 2) / 0.08) * fade * 0.7
        dark_void = np.exp(-(rr ** 2) / 0.03) * max(0.0, 1 - u * 3)
        emit(175 * (w1 + w2 + ripples) * (1 - dark_void * 0.5), 35 * (w1 + w2) + 60 * ripples, 255 * (w1 + w2 + ripples), np.clip(w1 + w2 + ripples, 0, 1))
    elif name == "shadow_nova":
        fade = (1 - u) ** 1.15
        R = 0.15 + 0.8 * u ** 0.5
        n_swirl = _warp_noise(fbm1, dy, dx, u * 2.8)
        ring = np.exp(-((rr - R * (0.85 + 0.3 * n_swirl)) ** 2) / (0.004 + 0.02 * n_swirl)) * fade
        wisps = np.power(np.maximum(0, np.sin(ang * 10 + u * 8 + n_swirl * 4)), 4) * np.exp(-((rr - R * 0.8) ** 2) / 0.05) * fade
        core = np.exp(-(rr ** 2) / 0.05) * max(0.0, 1 - u * 2.5)
        emit(110 * ring + 60 * wisps, 30 * ring + 15 * wisps, 210 * ring + 120 * wisps, np.clip(ring * 1.2 + wisps + core, 0, 1))
        # Keep inner core dark-violet rather than white
        R_ch *= (1 - core * 0.4)
    elif name == "devouring_plague":
        # Sickly green-purple miasma spreading with bubbling plague pools & skull wisps
        n1 = _warp_noise(fbm1, dy, dx, u * 1.4) * 0.65 + _warp_noise(fbm2, dy, dx, -u * 1.8) * 0.35
        R = 0.25 + 0.65 * u ** 0.5
        cloud = np.clip((R * (0.6 + 0.85 * n1) - rr) * 6.0, 0, 1) * (0.35 + 0.65 * n1) * math.sin(math.pi * min(1.0, 0.15 + u * 0.9)) ** 0.7
        rim = np.exp(-((rr - R) ** 2) / 0.006) * (0.5 + 0.5 * np.sin(ang * 14 + u * 12)) * (1 - u)
        emit(120 * cloud + 130 * rim, 255 * cloud * 1.2 + 180 * rim, 75 * cloud + 170 * rim, np.clip(cloud * 1.1 + rim, 0, 1) * 0.92)
    elif name == "soul_siphon":
        # Inward-spiraling green soul streams converging to center orb + expanding drain ring
        inward = 1.0 - u
        spiral = np.power(np.maximum(0.0, np.sin(ang * 4 + rr * 14 + u * 16)), 8) * np.exp(-((rr - 0.45 * (0.3 + inward)) ** 2) / 0.08) * (1 - u * 0.8)
        n_v = _warp_noise(fbm1, dy, dx, -u * 3.0) * np.exp(-(rr ** 2) / 0.25) * (1 - u)
        core = np.exp(-(rr ** 2) / (0.012 + 0.05 * u)) * (0.6 + 0.8 * u) * (1 - max(0.0, u - 0.82) * 5)
        emit(70 * (spiral + n_v) + 140 * core, 255 * (spiral + n_v + core), 110 * (spiral + n_v) + 160 * core, np.clip(spiral + n_v + core, 0, 1))
    elif name == "chaos_bolt":
        # Green fel fire vortex + molten orange core burst
        n_v = _warp_noise(fbm1, dy, dx, u * 4.5) * 0.6 + _warp_noise(fbm2, dy, dx, -u * 5.2) * 0.4
        R = 0.2 + 0.75 * u ** 0.45
        cloud = np.clip((R * (0.55 + 0.8 * n_v) - rr) * 7.0, 0, 1) * (0.4 + 0.8 * n_v) * (1 - u ** 1.5)
        ring = np.exp(-((rr - R) ** 2) / 0.004) * (1 - u) * 0.9
        emit(120 * cloud + 220 * ring * (1 - n_v), 255 * cloud + 120 * ring, 60 * cloud + 30 * ring, np.clip(cloud + ring, 0, 1))
    elif name == "charge_rush":
        # Dynamic fiery shock-cone + bold motion-blurred wind ribbons + trailing hot embers
        fx_d, fy_d = 0.7071, -0.7071
        prog = dx * fx_d + dy * fy_d
        perp = np.abs(-dx * fy_d + dy * fx_d)
        head_p = -0.58 + 1.25 * (u ** 0.68)
        cone_d = np.abs(prog - head_p + perp * perp * 1.45 + perp * 0.35)
        cone_core = np.exp(-cone_d / 0.024) * np.exp(-(perp ** 2) / 0.12) * (1 - u * 0.85) * 2.4
        cone_halo = np.exp(-cone_d / 0.075) * np.exp(-(perp ** 2) / 0.18) * (1 - u) * 1.15
        n_w = _warp_noise(fbm1, dx - u * 0.9, dy + u * 0.9, 0.78)
        wake = np.exp(-(perp ** 2) / (0.045 + 0.10 * np.clip(head_p - prog, 0, 1))) * np.clip((prog - (head_p - 0.85)) * 2.5, 0, 1) * np.clip((head_p - prog + 0.08) * 6.0, 0, 1) * (0.45 + 0.85 * n_w) * (1 - u)
        v = cone_core + cone_halo + wake * 1.1
        emit(255 * v, 175 * cone_core + 125 * (cone_halo + wake), 95 * cone_core + 35 * (cone_halo + wake), np.clip(v, 0, 1))

    elif name == "whirlwind_blades":
        # Silky tapered curved steel-and-wind crescent slash trails with motion-blur wake & flying sparks
        trail = np.zeros_like(rr)
        lead = np.zeros_like(rr)
        for b in range(3):
            a_b = (ang - u * math.pi * 4.5 - b * 2 * math.pi / 3) % (2 * math.pi)
            arc_len = 2.05
            u_a = a_b / arc_len
            in_arc = (u_a >= 0.0) & (u_a <= 1.0)
            u_c = np.clip(u_a, 0.0, 1.0)
            R_c = 0.28 + 0.44 * (u_c ** 0.72) + 0.04 * u
            # Leading tip at u_c~0.88 is sharpest & brightest; tail fades gracefully
            w_rad = 0.025 + 0.095 * np.sin(math.pi * u_c) * (0.35 + 0.65 * u_c)
            d_rad = np.abs(rr - R_c)
            fade_tail = np.power(u_c, 1.65) * np.clip((1.0 - u_c) * 6.0, 0, 1)
            band = np.exp(-((d_rad / np.maximum(0.012, w_rad)) ** 2)) * in_arc * fade_tail
            razor = np.exp(-((rr - (R_c + w_rad * 0.45)) / 0.016) ** 2) * in_arc * np.power(u_c, 2.4) * np.clip((1.0 - u_c) * 7.0, 0, 1)
            trail += band * 1.15
            lead += razor * 2.1
        n_s = _warp_noise(fbm1, dy, dx, -u * 5.0)
        wind = np.exp(-((rr - 0.50) ** 2) / 0.09) * n_s * 0.55 * (1 - u)
        sparks = np.zeros_like(rr)
        for k in range(16):
            ak = k * 2.399 + u * 5.5
            rk = 0.35 + 0.46 * ((k % 5) / 4.0) * (0.6 + 0.4 * u)
            sparks += np.exp(-((dx - math.cos(ak) * rk) ** 2 + (dy - math.sin(ak) * rk) ** 2) / 0.0005) * (1 - u) * 1.6
        fade_all = 1.0 - u ** 1.5
        emit((255 * lead + 210 * trail + 170 * wind + 255 * sparks) * fade_all,
             (245 * lead + 185 * trail + 195 * wind + 220 * sparks) * fade_all,
             (255 * lead + 220 * trail + 240 * wind + 150 * sparks) * fade_all,
             np.clip((lead + trail + wind + sparks) * fade_all, 0, 1))

    elif name == "poison_fan":
        # Swept curved emerald-venom blade crescents + motion-blur arcs + toxic luminous mist
        crescents = np.zeros_like(rr)
        cores = np.zeros_like(rr)
        for k in range(8):
            a_k = k * (2 * math.pi / 8) + u * 1.65 + 0.2
            dist_k = 0.14 + (u ** 0.58) * 0.64
            # Curved crescent blade oriented tangentially as knives fan outward
            a_rel = ((ang - a_k + math.pi) % (2 * math.pi)) - math.pi
            d_r = np.abs(rr - (dist_k - 0.16 * (a_rel ** 2)))
            in_blade = np.exp(-(a_rel ** 2) / 0.095)
            blade_glow = np.exp(-d_r / 0.036) * in_blade * (1 - u * 0.75)
            blade_core = np.exp(-d_r / 0.011) * in_blade * (1 - u * 0.65) * 1.8
            crescents += blade_glow * 1.15
            cores += blade_core
        n_m = _warp_noise(fbm1, dy, dx, u * 2.2) * 0.6 + _warp_noise(fbm2, dy, dx, -u * 1.8) * 0.4
        mist = np.exp(-(rr ** 2) / (0.14 + 0.26 * u)) * (0.35 + 0.85 * n_m) * (1 - u) * 0.95
        ring = np.exp(-((rr - (0.18 + 0.62 * u ** 0.55)) ** 2) / 0.004) * (1 - u) * 0.75
        emit(120 * cores + 65 * crescents + 45 * mist + 75 * ring,
             255 * (cores + crescents + mist * 0.85 + ring),
             110 * cores + 55 * crescents + 30 * mist + 40 * ring,
             np.clip(cores + crescents + mist + ring, 0, 1))

    elif name == "shadow_step":
        open_t = math.sin(math.pi * min(1.0, u)) ** 0.45
        # Smooth organic S-curved void rift + turbulent dark-violet shadow smoke
        y_clamped = np.clip(dy, -0.78 * open_t, 0.78 * open_t)
        x_curve = 0.22 * np.sin(y_clamped * 3.8 + u * 2.0) + 0.18 * y_clamped
        d_rift = np.hypot(dx - x_curve, dy - y_clamped)
        core = np.exp(-d_rift / 0.022) * 2.2 * open_t
        halo = np.exp(-d_rift / 0.085) * 1.25 * open_t
        smoke_n = _warp_noise(fbm1, dx, dy, -u * 2.8) * 0.65 + _warp_noise(fbm2, dx, dy, u * 2.0) * 0.35
        smoke = np.exp(-(rr ** 2) / 0.28) * smoke_n * open_t * 1.2
        sparks = np.power(np.maximum(0, np.cos(ang * 9 - u * 8)), 16) * np.exp(-((rr - (0.24 + 0.50 * u)) ** 2) / 0.015) * (1 - u)
        R_ch = np.clip(75 * smoke + 185 * halo + 170 * sparks + 215 * core, 0, 255)
        G_ch = np.clip(25 * smoke + 65 * halo + 110 * sparks + 150 * core, 0, 255)
        B_ch = np.clip(145 * smoke + 255 * halo + 255 * sparks + 255 * core, 0, 255)
        A = np.clip(halo + sparks + smoke + core, 0, 1) * (1 - u ** 1.8)

    elif name == "eviscerate":
        # Dramatic curved twin crimson-white crescent claw/blade tear arcs + hot impact flash + blood sparks
        fade = (1 - u) ** 0.85
        grow = min(1.0, (u * 2.6) ** 0.45)
        # Curved crescent 1 (sweeping diagonally with organic bow)
        u1 = (dx * 0.78 + dy * 0.62) / max(0.25, 0.76 * grow)
        v1 = (-dx * 0.62 + dy * 0.78) - 0.16 * (1.0 - u1 * u1)
        m1 = np.clip(1.0 - u1 * u1, 0, 1) ** 0.65
        s1_core = np.exp(-((v1 / (0.016 + 0.018 * m1)) ** 2)) * m1 * fade * 2.2
        s1_halo = np.exp(-((v1 / (0.055 + 0.035 * m1)) ** 2)) * m1 * fade * 1.15
        # Curved crescent 2 (counter-sweeping slightly delayed)
        g2 = min(1.0, max(0.0, (u - 0.10) * 3.0) ** 0.45)
        u2 = (dx * 0.64 - dy * 0.76) / max(0.25, 0.74 * max(0.1, g2))
        v2 = (dx * 0.76 + dy * 0.64) + 0.16 * (1.0 - u2 * u2)
        m2 = np.clip(1.0 - u2 * u2, 0, 1) ** 0.65 * (1.0 if u >= 0.08 else 0.0)
        s2_core = np.exp(-((v2 / (0.016 + 0.018 * m2)) ** 2)) * m2 * fade * 2.2
        s2_halo = np.exp(-((v2 / (0.055 + 0.035 * m2)) ** 2)) * m2 * fade * 1.15
        flash = np.exp(-(rr ** 2) / 0.04) * max(0.0, 1 - u * 3.0) * 1.9
        blood = np.zeros_like(rr)
        for k in range(22):
            a_k = k * 2.399 + 0.4
            dk = (0.08 + u * 0.72) * (0.45 + (k % 7) * 0.08)
            px_k, py_k = math.cos(a_k) * dk, math.sin(a_k) * dk
            tx_k, ty_k = math.cos(a_k) * max(0.0, dk - 0.08), math.sin(a_k) * max(0.0, dk - 0.08)
            blood += np.exp(-_seg_dist(dx, dy, tx_k, ty_k, px_k, py_k) / 0.013) * (1 - u) * 1.15
        cores = s1_core + s2_core + flash
        halos = s1_halo + s2_halo + blood
        emit(255 * (cores + halos), 195 * cores + 38 * halos, 165 * cores + 42 * halos, np.clip(cores + halos, 0, 1))
    elif name == "holy_nova":
        # Radiant golden-white sunburst with soft turbulent corona + shimmering light motes (no flat clipped disc!)
        fade = (1 - u) ** 1.15
        R = 0.14 + 0.68 * u ** 0.55
        n_h = _warp_noise(fbm1, dy, dx, u * 1.8)
        ring = np.exp(-((rr - R) ** 2) / (0.003 + 0.005 * u)) * fade * (0.8 + 0.45 * n_h) * 1.45
        inner = np.exp(-((rr - R * 0.58) ** 2) / 0.006) * fade * 0.85
        star = _star_flare(ang, rr, rays=12, rot=u * 0.45, sharp=18) * (0.45 + 0.55 * n_h) * fade * 1.45
        core = np.exp(-(rr ** 2) / (0.035 + 0.03 * u)) * max(0.0, 1 - u * 2.0) * 1.35
        emit(255 * (ring + inner + star + core), 225 * (ring + inner + star) + 245 * core, 105 * (ring + inner) + 95 * star + 205 * core,
             np.clip(ring + inner + star + core, 0, 1))
    elif name == "judgement":
        # Falling golden warhammer pillar -> massive retribution seal on ground (cross + halo + runes)
        hammer_h = 1.4 * max(0.0, 1 - u * 3.5)
        hammer = np.exp(-(dx ** 2) / (0.03 + 0.02 * (1 - u))) * np.exp(-((dy + hammer_h) ** 2) / 0.25) * max(0.0, 1 - u * 2.4)
        beam = np.exp(-(dx ** 2) / 0.025) * (1 - np.clip(np.abs(dy) * 1.05, 0, 1)) * max(0.0, 1 - u * 1.6) * 1.2
        R_seal = 0.58 * min(1.0, u * 4)
        seal_ring = np.exp(-((rr - R_seal) ** 2) / 0.0025) * (1 - u ** 1.3) * (0.5 + 0.5 * np.clip(u * 3, 0, 1))
        cross = (np.exp(-(dx ** 2) / 0.0012) * (np.abs(dy) < R_seal * 0.75) + np.exp(-((dy) ** 2) / 0.0012) * (np.abs(dx) < R_seal * 0.75)) * (1 - u) * 0.9
        rune_ring = np.exp(-((rr - R_seal * 0.84) ** 2) / 0.0018) * (np.abs(np.sin(ang * 12)) > 0.4) * (1 - u)
        emit(255 * (hammer + beam + seal_ring + cross + rune_ring), 215 * (hammer + beam + seal_ring + cross + rune_ring), 110 * (hammer + beam) + 60 * (seal_ring + cross + rune_ring),
             np.clip(hammer + beam + seal_ring + cross + rune_ring, 0, 1))
    elif name == "consecration":
        # Persistent holy ground: rotating golden geometric rune circles + rising sparks
        env = math.sin(math.pi * min(1.0, 0.1 + u * 0.95)) ** 0.5
        rot = u * 0.9
        a_r = ang + rot
        c1 = np.exp(-((rr - 0.86) ** 2) / 0.0016) * (0.6 + 0.4 * np.cos(ang * 16))
        c2 = np.exp(-((rr - 0.68) ** 2) / 0.0014)
        # 8-pointed holy star polygon (two overlapping squares rotated 45 deg)
        sq1 = np.exp(-((np.abs(np.sin(a_r * 2)) * rr - 0.42) ** 2) / 0.0008) * (np.abs(np.cos(a_r * 2)) * rr < 0.48)
        sq2 = np.exp(-((np.abs(np.cos(a_r * 2)) * rr - 0.42) ** 2) / 0.0008) * (np.abs(np.sin(a_r * 2)) * rr < 0.48)
        n_glow = _warp_noise(fbm1, dy, dx, -u * 0.8) * np.exp(-(rr ** 2) / 0.45)
        motes = np.zeros_like(rr)
        for k in range(22):
            a_m = k * 2.399 + u * 0.5
            r_m = (0.15 + ((k * 37) % 60) / 100.0)
            ph = (u * 2.0 + (k % 11) / 11.0) % 1.0
            yy_m = -0.5 + ph * 1.4
            xx_m = math.cos(a_m) * r_m * (1 - ph * 0.5)
            motes += np.exp(-((dx - xx_m) ** 2 + (dy - yy_m) ** 2) / 0.00035) * math.sin(math.pi * ph)
        pat = (c1 + c2 + (sq1 + sq2) * 0.6 + n_glow * 0.8) * env + motes * (1 - u)
        emit(255 * pat, 210 * pat, 95 * pat, np.clip(pat, 0, 1))
    elif name == "shield_barrier":
        # Luminous spherical Fresnel-rimmed arcane-gold barrier dome with soft energy ripple & hex shimmer
        env = math.sin(math.pi * min(1.0, u * 0.95)) ** 0.45
        R_dome = 0.78 * min(1.0, 0.55 + u * 2.2)
        rn = rr / max(0.05, R_dome)
        in_dome = np.clip((1.0 - rn) * 14.0, 0.0, 1.0)
        fresnel = np.power(np.clip(rn, 0.0, 1.0), 3.2) * in_dome
        rim = np.exp(-((rr - R_dome) ** 2) / 0.0014) * 1.75
        ripple = np.exp(-((rr - R_dome * (0.2 + 0.85 * ((u * 1.8) % 1.0))) ** 2) / 0.003) * in_dome * 0.95
        n_sh = _warp_noise(fbm1, dy, dx, u * 1.6)
        hex_soft = np.power(np.abs(np.cos(dx * 16)) * np.abs(np.cos((dx * 0.5 + dy * 0.866) * 16)), 0.35)
        shimmer = (1.0 - hex_soft) * fresnel * (0.45 + 0.75 * n_sh) * 0.85
        v = (rim + fresnel * 0.55 + ripple + shimmer) * env
        emit(135 * v + 115 * rim * env, 205 * v + 50 * rim * env, 255 * np.clip(v * 1.15, 0, 1.2), np.clip(v, 0, 1))
    elif name == "moonfire":
        # Silver-blue moonbeam from above + luminous crescent moon shape + silver motes
        beam = np.exp(-((dx - 0.06 * np.sin(dy * 3)) ** 2) / (0.015 + 0.025 * u)) * (1 - np.clip(np.abs(dy) * 1.05, 0, 1)) * max(0.0, 1 - u * 1.3) * 1.2
        # Crescent moon shape via two offset circles
        r_out = np.hypot(dx + 0.12 * u, dy + 0.08)
        r_cut = np.hypot(dx - 0.11 + 0.12 * u, dy - 0.02)
        crescent = np.clip((0.46 - r_out) * 26, 0, 1) * np.clip((r_cut - 0.4) * 26, 0, 1)
        cres_fade = np.clip((u - 0.18) * 5, 0, 1) * (1 - max(0.0, u - 0.6) / 0.4)
        halo = np.exp(-((rr - (0.45 + 0.3 * u)) ** 2) / 0.012) * (1 - u) * 0.8
        motes = np.zeros_like(rr)
        for k in range(18):
            a_m = k * 2.1
            rm = 0.12 + 0.6 * ((k % 5) / 5.0)
            ym = -0.8 + ((u * 1.6 + k * 0.13) % 1.0) * 1.5
            xm = math.cos(a_m) * rm * 0.5
            motes += np.exp(-((dx - xm) ** 2 + (dy - ym) ** 2) / 0.0003) * (1 - u * 0.6)
        v = beam + crescent * cres_fade * 1.4 + halo + motes
        emit(140 * v, 205 * v, 255 * np.clip(v * 1.15, 0, 1.2), np.clip(v, 0, 1))
    elif name == "starfall":
        # Bold luminous plunging star-comets with radiant flares & sapphire-silver impact rings
        stars = np.zeros_like(rr)
        flares = np.zeros_like(rr)
        rings = np.zeros_like(rr)
        for s in range(7):
            sx0 = -0.58 + (s % 4) * 0.38 + math.sin(s * 4.7) * 0.08
            sy0 = -0.82 + (s // 4) * 0.16
            ph = (u * 1.65 + s * 0.19) % 1.0
            hy_s = sy0 + ph * 1.25
            ty_s = sy0 + max(0.0, ph - 0.26) * 1.25
            d_st = _seg_dist(dx, dy, sx0, ty_s, sx0, hy_s)
            vis = 1.0 if hy_s < 0.55 else 0.0
            stars += (np.exp(-d_st / 0.032) * 0.95 + np.exp(-d_st / 0.011) * 1.65) * vis
            d_head = np.hypot(dx - sx0, dy - hy_s)
            flares += np.exp(-(d_head ** 2) / 0.0045) * 2.2 * vis
            ground_t = (0.35 - sy0) / 1.25
            if ph > ground_t:
                gt = (ph - ground_t) / max(0.05, 1.0 - ground_t)
                rg = np.hypot((dx - sx0) * 1.0, (dy - 0.35) * 2.0)
                rings += np.exp(-((rg - 0.24 * gt) ** 2) / 0.0028) * (1 - gt) * 1.35
        v = stars + flares + rings
        emit(155 * stars + 245 * flares + 150 * rings, 195 * stars + 250 * flares + 205 * rings, 255 * np.clip(v, 0, 1.3), np.clip(v, 0, 1))
    elif name == "chain_lightning":
        bolts = _lightning_field(rr, ang, u, n_bolts=6, seed=13, intensity=1.45)
        bolts += _lightning_field(rr * 1.35, ang + 0.4, (u * 1.7) % 1.0, n_bolts=5, seed=29, intensity=0.75) * (rr > 0.25)
        ring = np.exp(-((rr - (0.20 + 0.62 * u ** 0.5)) ** 2) / 0.005) * (1 - u) * 0.85
        core = np.exp(-(rr ** 2) / 0.055) * max(0.0, 1 - u * 2.5) * 1.85
        v = bolts + ring + core
        emit(145 * v + 110 * np.clip(v - 0.8, 0, 1), 225 * v + 30 * core, 255 * np.clip(v * 1.2, 0, 1.2), np.clip(v, 0, 1))
    elif name == "frost_shock":
        # Shattering faceted ice crystal shards + turbulent freezing frost burst
        n_crys = 8
        a_cell = (ang % (2 * math.pi / n_crys)) - math.pi / n_crys
        sector_i = np.floor((ang + math.pi) / (2 * math.pi / n_crys)).astype(np.int32)
        heights = 0.44 + 0.26 * np.abs(np.sin(sector_i * 12.9898))
        spike_h = heights * min(1.0, 0.25 + u * 2.8)
        spike_w = 0.105 * (1.0 - rr / np.maximum(0.15, spike_h)) * (rr < spike_h) * (rr > 0.04)
        spike_shape = np.clip(1.0 - np.abs(a_cell) / np.maximum(0.004, spike_w), 0, 1) * (rr < spike_h) * (rr > 0.04)
        grow_fade = 1.0 - np.clip((u - 0.48) / 0.52, 0, 1)
        spikes = spike_shape * grow_fade * 1.55
        n_f = _warp_noise(fbm1, dy, dx, u * 2.0) * 0.6 + _warp_noise(fbm2, dy, dx, -u * 2.5) * 0.4
        R_ring = 0.18 + 0.64 * u ** 0.55
        ring = np.exp(-((rr - R_ring) ** 2) / 0.0045) * (1 - u) * (0.7 + 0.6 * n_f) * 1.35
        mist = np.exp(-(rr ** 2) / (0.16 + 0.22 * u)) * n_f * (1 - u) * 1.15
        core = np.exp(-(rr ** 2) / 0.035) * max(0.0, 1 - u * 2.4) * 1.8
        v = spikes + ring + mist + core
        emit(140 * spikes + 235 * core + 130 * ring + 95 * mist, 230 * v, 255 * np.clip(v * 1.2, 0, 1.2), np.clip(v, 0, 1))
    elif name == "lava_burst":
        n_m = _warp_noise(fbm1, dy, dx, u * 1.8) * 0.6 + _warp_noise(fbm2, dy, dx, -u * 2.2) * 0.4
        R_pool = 0.14 + 0.72 * u ** 0.5
        in_pool = np.clip((R_pool * (0.75 + 0.5 * n_m) - rr) * 10.0, 0, 1) * (1 - u ** 1.5)
        crack_field = np.abs(n_m - 0.52)
        magma_veins = np.exp(-crack_field / 0.028) * in_pool
        glow_pool = in_pool * 0.42
        flash = np.exp(-(rr ** 2) / (0.04 + 0.1 * u)) * max(0.0, 1 - u * 2.8) * 2.2
        bombs = np.zeros_like(rr)
        for b in range(14):
            a_b = b * 2.399 + 0.3
            d_b = u ** 0.7 * (0.55 + 0.028 * b)
            bx, by = math.cos(a_b) * d_b, math.sin(a_b) * d_b - 0.2 * math.sin(math.pi * min(1.0, u * 1.3)) + u * u * 0.22
            bombs += np.exp(-((dx - bx) ** 2 + (dy - by) ** 2) / 0.0009) * 2.2 + np.exp(-((dx - bx) ** 2 + (dy - by) ** 2) / 0.004) * 0.7
        emit(255 * (magma_veins + glow_pool + flash + bombs), 255 * np.clip(magma_veins * 0.72 + glow_pool * 0.18 + flash * 0.65 + bombs * 0.45, 0, 1), 255 * np.clip(magma_veins * 0.15 + flash * 0.25 + bombs * 0.08, 0, 0.9),
             np.clip(in_pool * 1.2 + flash + bombs + magma_veins, 0, 1))

    elif name == "bloodlust":
        # Savage red-crimson bloodlust aura: upward rising flame tongues + jagged crimson roar rings
        flame_n = _warp_noise(fbm1, dx * 0.8 + 0.1, dy - u * 0.85, u * 1.5) * 0.6 + _warp_noise(fbm2, dx, dy - u * 1.2, -u * 2.2) * 0.4
        shape_y = (0.75 - np.abs(dx) * 1.4) * (0.5 + 0.7 * u)
        flames = np.clip((shape_y + (flame_n - 0.5) * 0.7 - (dy + 0.25) * -1.0 - 0.2) * 5.0, 0, 1)
        # Simpler radial-angular flame tongues around center
        a_f = ang + u * 1.2
        tongue = np.power(np.maximum(0, np.sin(a_f * 9 + flame_n * 5)), 3) * np.exp(-((rr - (0.35 + 0.35 * u)) ** 2) / 0.05)
        R_r = 0.2 + 0.78 * u ** 0.5
        roar = np.exp(-((rr - R_r) ** 2) / 0.004) * (1 - u) * (0.7 + 0.3 * np.cos(ang * 14 + u * 10))
        emit(255 * (tongue + roar) * 1.2, 45 * (tongue + roar) + 30 * tongue ** 2, 35 * (tongue + roar), np.clip(tongue * 1.2 + roar, 0, 1))
    elif name == "battle_roar":
        # Three concentric crimson-orange sonic roar shockwaves + angular shout glyph spikes
        wave = np.zeros_like(rr)
        for k in range(3):
            uk = u * 1.5 - k * 0.22
            if 0 < uk < 1:
                R_k = 0.2 + 0.8 * uk
                wave += np.exp(-((rr - R_k) ** 2) / (0.003 + 0.003 * (1 - uk))) * (1 - uk) * 1.3
        jagged = np.power(np.maximum(0, np.cos(ang * 12 - u * 3)), 6) * np.exp(-((rr - 0.5 - 0.3 * u) ** 2) / 0.03) * (1 - u) * 0.7
        core = np.exp(-(rr ** 2) / 0.08) * max(0.0, 1 - u * 2.5)
        emit(255 * (wave + jagged + core), 120 * wave + 60 * jagged + 160 * core, 45 * wave + 25 * jagged + 70 * core, np.clip(wave + jagged + core, 0, 1))
    elif name == "shield_wall":
        # Fortified golden-sapphire aegis dome with crisp Fresnel rim, radiant energy wave & central bastion crest
        env = math.sin(math.pi * min(1.0, u * 0.95)) ** 0.42
        R_d = 0.76
        rn = rr / R_d
        in_d = np.clip((1.0 - rn) * 14.0, 0.0, 1.0)
        fresnel = np.power(np.clip(rn, 0.0, 1.0), 2.8) * in_d
        outer_rim = np.exp(-((rr - R_d) ** 2) / 0.0018) * 1.85
        inner_ring = np.exp(-((rr - R_d * 0.76) ** 2) / 0.0014) * (0.65 + 0.35 * np.cos(ang * 12 + u * 4)) * 1.1
        pulse = np.exp(-((rr - R_d * ((u * 1.6) % 1.0)) ** 2) / 0.004) * in_d * 0.9
        flare = _star_flare(ang, rr, rays=6, rot=u * 0.5, sharp=20) * in_d * 0.95
        v = (outer_rim + inner_ring + fresnel * 0.55 + pulse + flare) * env
        emit(235 * outer_rim * env + 185 * (inner_ring + flare) * env + 100 * (fresnel + pulse) * env,
             210 * (outer_rim + inner_ring + flare) * env + 175 * (fresnel + pulse) * env,
             145 * outer_rim * env + 255 * (fresnel + pulse + flare) * env, np.clip(v, 0, 1))
    elif name == "dispel_magic":
        # Brilliant white-cyan magic cleansing wave sweeping outward with dissolving luminous shards
        R_w = 0.10 + 0.74 * u ** 0.6
        n_d = _warp_noise(fbm1, dy, dx, u * 2.2)
        sweep = np.exp(-((rr - R_w) ** 2) / 0.0055) * (1 - u) * (0.75 + 0.5 * n_d) * 1.55
        R_w2 = 0.05 + 0.56 * u ** 0.7
        sweep2 = np.exp(-((rr - R_w2) ** 2) / 0.003) * (1 - u) * 0.95
        sparks = np.zeros_like(rr)
        for k in range(18):
            a_k = k * 2.399 + u * 1.8
            rk = 0.18 + 0.58 * u * (0.65 + 0.35 * ((k % 5) / 4.0))
            rxk, ryk = math.cos(a_k) * rk, math.sin(a_k) * rk
            sparks += np.exp(-((dx - rxk) ** 2 + (dy - ryk) ** 2) / 0.0011) * (1 - u) * 1.45
        emit(185 * (sweep + sweep2 + sparks), 240 * (sweep + sweep2 + sparks), 255 * (sweep + sweep2 + sparks), np.clip(sweep + sweep2 + sparks, 0, 1))
    elif name == "summon_portal":
        # Swirling turbulent dimensional spiral vortex with emerald-violet rift plasma & blazing core
        env = math.sin(math.pi * min(1.0, 0.08 + u * 0.92)) ** 0.45
        swirl_n = _warp_noise(fbm1, dy, dx, u * 3.8) * 0.65 + _warp_noise(fbm2, dy, dx, -u * 2.6) * 0.35
        spiral = np.power(0.5 + 0.5 * np.sin(ang * 3.0 + rr * 11.0 - u * 14.0 + swirl_n * 3.2), 2.2)
        vortex = spiral * np.exp(-(rr ** 2) / 0.28) * (0.55 + 0.85 * swirl_n) * 1.55 * env
        ring_out = np.exp(-((rr - 0.74) ** 2) / 0.0028) * (0.7 + 0.4 * np.cos(ang * 8 - u * 6)) * env * 1.65
        core = np.exp(-(rr ** 2) / 0.032) * env * 1.85
        emit(125 * ring_out + 115 * vortex + 195 * core,
             255 * (ring_out + vortex * 0.85 + core),
             165 * ring_out + 235 * vortex * 0.75 + 215 * core,
             np.clip(vortex + ring_out + core, 0, 1))
    elif name == "devotion_aura":
        # Soft steady golden-devotion ground aura with pulsing filigree rings & shimmering light motes
        env = 0.55 + 0.45 * math.sin(math.pi * min(1.0, u)) ** 0.35
        n_a = _warp_noise(fbm1, dy, dx, u * 1.2)
        pulse = 0.55 + 0.45 * np.sin(u * 4 * math.pi - rr * 8)
        halo = np.exp(-(rr ** 2) / 0.26) * pulse * (0.45 + 0.55 * n_a) * 0.75
        ring1 = np.exp(-((rr - 0.74) ** 2) / 0.0024) * (0.75 + 0.30 * np.cos(ang * 20 - u * 4)) * 1.25
        ring2 = np.exp(-((rr - 0.52) ** 2) / 0.0018) * 0.85
        v = (halo + ring1 + ring2) * env
        emit(255 * v, 215 * v, 110 * v + 45 * ring1 * env, np.clip(v, 0, 1))
    elif name == "level_up":
        # Soaring golden light burst + silky curved glowing spiral ribbons + ascending sparkle constellation
        env = math.sin(math.pi * min(1.0, u)) ** 0.45
        beam = np.exp(-(dx ** 2) / 0.022) * np.exp(-(dy ** 2) / 0.36) * 1.55
        spiral = np.power(0.5 + 0.5 * np.sin(ang * 2.0 + rr * 8.0 - u * 12.0), 3.2) * np.exp(-(rr ** 2) / 0.24) * 1.25
        star = _star_flare(ang, rr, rays=8, rot=u * 1.6, sharp=20) * 1.45
        sparks = np.zeros_like(rr)
        for k in range(20):
            ak = k * 2.399 + u * 2.4
            rk = 0.14 + 0.58 * ((k % 6) / 5.0)
            ph = (u * 1.8 + k * 0.11) % 1.0
            sx_k = math.cos(ak) * rk * (1.0 - ph * 0.35)
            sy_k = 0.55 - ph * 1.15
            sparks += np.exp(-((dx - sx_k) ** 2 + (dy - sy_k) ** 2) / 0.00075) * math.sin(math.pi * ph) * 1.9
        v = (beam + spiral + star + sparks) * env
        emit(255 * v, 232 * v, 125 * v + 90 * (star + sparks) * env, np.clip(v, 0, 1))
    elif name == "craft":
        # Anvil strike spark burst: bright white-gold center flash + radial hot metal sparks + rising smoke puffs
        burst = np.exp(-(rr ** 2) / 0.04) * max(0.0, 1 - u * 3.5) * 2.5
        hammer_flash = _star_flare(ang, rr, rays=8, rot=u * 2, sharp=32) * max(0.0, 1 - u * 3) * 1.6
        sparks = np.zeros_like(rr)
        for k in range(32):
            a_s = k * 2.399 + math.sin(k) * 0.5
            # Parabolic ballistic arcs
            vx_s = math.cos(a_s) * (0.6 + (k % 9) * 0.08)
            vy_s = math.sin(a_s) * (0.5 + (k % 7) * 0.07) - 0.35
            px_s = vx_s * u
            py_s = vy_s * u + 0.65 * u * u
            sparks += np.exp(-((dx - px_s) ** 2 + (dy - py_s) ** 2) / 0.00025) * (1 - u)
        ring = np.exp(-((rr - (0.12 + 0.75 * u)) ** 2) / 0.003) * (1 - u) * 0.8
        v = burst + hammer_flash + sparks * 1.6 + ring
        emit(255 * np.clip(v, 0, 1.4), 225 * np.clip(v ** 1.3, 0, 1), 135 * np.clip(v ** 3.0, 0, 0.9), np.clip(v, 0, 1))
    elif name == "war_stomp":
        # Ground-shattering stomp: jagged rock-ring cracks, dust cloud shockwave & rising boulders
        n_rock = _warp_noise(fbm2, dx, dy, u * 1.6)
        R_wave = 0.15 + 0.85 * u ** 0.4
        shock = np.exp(-((rr - R_wave * (0.85 + 0.3 * n_rock)) ** 2) / (0.003 + 0.006 * u)) * (1 - u) * 1.4
        cracks = np.power(np.maximum(0, np.cos(ang * 11 + np.sin(rr * 12) * 0.8)), 24) * np.exp(-((rr - 0.5) ** 2) / 0.16) * (1 - u) * 1.5
        dust = np.exp(-((rr - R_wave * 0.7) ** 2) / (0.04 + 0.08 * u)) * (1 - u) * (0.5 + 0.7 * n_rock)
        emit(255 * shock + 235 * cracks + 165 * dust, 185 * shock + 160 * cracks + 125 * dust, 80 * shock + 50 * cracks + 80 * dust,
             np.clip(shock + cracks + dust, 0, 1))

    # Universal smooth circular anti-clipping margin + incandescent hot-core luminance lift
    edge_fade = np.clip((0.96 - rr) / 0.20, 0.0, 1.0) ** 1.65
    A = np.clip(A, 0.0, 1.0) * edge_fade
    hot = np.power(np.clip((A - 0.68) / 0.32, 0.0, 1.0), 1.8)
    R_ch = R_ch * edge_fade + 85.0 * hot
    G_ch = G_ch * edge_fade + 80.0 * hot
    B_ch = B_ch * edge_fade + 68.0 * hot

    rgba = np.stack([np.clip(R_ch, 0, 255), np.clip(G_ch, 0, 255), np.clip(B_ch, 0, 255), A * 255], axis=-1)
    return np.clip(rgba, 0, 255).astype(np.uint8)


def generate_flipbook(name, fx_dir: Path, cols=4, rows=4, frame_size=256, fps=30, seed_offset=9000):
    N = cols * rows
    seed = seed_offset + sum((i + 1) * ord(ch) for i, ch in enumerate(name))
    rng_ctx = {
        "fbm1": _fbm(seed, 256, 256),
        "fbm2": _fbm(seed + 500, 256, 256),
    }
    sheet = Image.new("RGBA", (frame_size * cols, frame_size * rows), (0, 0, 0, 0))
    frames = []
    for f in range(N):
        arr = render_vfx_frame(name, f, N, rng_ctx)
        im = Image.fromarray(arr, mode="RGBA")
        sheet.paste(im, ((f % cols) * frame_size, (f // cols) * frame_size))
        frames.append(im)
    fx_dir.mkdir(parents=True, exist_ok=True)
    out = fx_dir / f"{name}_sheet.png"
    sheet.save(out)
    meta = {
        "sheet": f"textures/fx/{name}_sheet.png",
        "frame_width": frame_size,
        "frame_height": frame_size,
        "cols": cols,
        "rows": rows,
        "frame_count": N,
        "fps": fps,
        "blend": "additive",
    }
    return meta, frames


def make_projectile_sprites(fx_dir: Path, size=256):
    """Create crisp glowing projectile orbs and ground magic-circle decals (RGBA)."""
    fx_dir.mkdir(parents=True, exist_ok=True)
    lin = np.linspace(-1.0, 1.0, size, dtype=np.float32)
    gx, gy = np.meshgrid(lin, lin)
    rr = np.sqrt(gx * gx + gy * gy)
    ang = np.arctan2(gy, gx)
    out_meta = {}

    for key, (label, col) in PROJECTILE_SPRITES.items():
        r, g, b = col
        alpha = np.zeros_like(rr)
        R = np.zeros_like(rr)
        G = np.zeros_like(rr)
        B = np.zeros_like(rr)

        if key.startswith("magic_circle"):
            # Intricate concentric rune circles with star polygons & glyph ticks
            c1 = np.exp(-((rr - 0.92) ** 2) / 0.0008)
            c2 = np.exp(-((rr - 0.80) ** 2) / 0.0006)
            c3 = np.exp(-((rr - 0.58) ** 2) / 0.0008)
            ticks = np.exp(-((rr - 0.86) ** 2) / 0.0018) * (np.abs(np.sin(ang * 36)) > 0.55)
            # Two overlapping hexagram triangles (6-point star)
            tri1 = np.exp(-((np.abs(np.sin(ang * 3)) * rr - 0.50) ** 2) / 0.00045) * (np.abs(np.cos(ang * 3)) * rr < 0.56)
            tri2 = np.exp(-((np.abs(np.cos(ang * 3)) * rr - 0.50) ** 2) / 0.00045) * (np.abs(np.sin(ang * 3)) * rr < 0.56)
            # Filter center limit for clean geometry
            star_mask = np.clip((rr - 0.18) * 30, 0, 1)
            v = (c1 + c2 + c3 + ticks + (tri1 + tri2) * star_mask * 0.8) * np.clip(1.0 - rr, 0, 1)
            alpha = np.clip(v * 1.5, 0, 1)
            R, G, B = r * alpha + 40 * alpha, g * alpha + 40 * alpha, b * alpha
        elif key in ("proj_frost_shard", "proj_poison"):
            # Diamond shard pointing +Y (down) / +X oriented for sprite use (tip up -Y)
            ly = gy
            lx = gx
            diamond = np.clip(1.0 - (np.abs(lx) / 0.34 + np.abs(ly + 0.05) / 0.78), 0, 1)
            glow = np.exp(-(lx * lx) / 0.08 - ((gy + 0.05) ** 2) / 0.22) * 0.45
            core = np.clip(1.0 - np.abs(lx) / 0.1 - np.abs(ly) / 0.5, 0, 1)
            alpha = np.clip(diamond + glow, 0, 1)
            R = r * diamond + 255 * core + r * glow * 0.4
            G = g * diamond + 255 * core + g * glow * 0.4
            B = b * diamond + 255 * core + b * glow * 0.4
        else:
            # High-craft directional comet-orb projectile with turbulent energy core + glowing wake tail
            n_p = _fbm(7100 + sum(ord(c) for c in key), size, size)
            # Head shifted slightly upward (-Y), directional energy wake trailing downward (+Y)
            hx, hy = gx, gy + 0.16
            rh = np.hypot(hx, hy)
            core = np.exp(-(rh ** 2) / 0.032) * 1.35
            halo = np.exp(-(rh ** 2) / 0.14) * (0.72 + 0.38 * n_p)
            # Tapered turbulent comet wake trailing downward along +Y
            in_tail = np.clip((gy + 0.18) * 3.5, 0.0, 1.0) * np.clip((0.92 - gy) * 2.2, 0.0, 1.0)
            w_tail = 0.08 + 0.24 * np.clip(1.0 - (gy + 0.16) * 0.85, 0.15, 1.0)
            tail = np.exp(-((gx / w_tail) ** 2)) * in_tail * (0.55 + 0.75 * n_p) * 0.85
            flare = np.power(np.maximum(0, np.cos(np.arctan2(hy, hx) * 2)), 20) * np.exp(-rh * 2.8) * 0.85
            edge_m = np.clip((0.96 - rr) / 0.16, 0.0, 1.0) ** 1.4
            alpha = np.clip((core + halo + tail + flare) * edge_m, 0, 1)
            R = np.clip((r * (halo + tail + flare) + 255 * core) * edge_m, 0, 255)
            G = np.clip((g * (halo + tail + flare) + 250 * core) * edge_m, 0, 255)
            B = np.clip((b * (halo + tail + flare) + 240 * core) * edge_m, 0, 255)

        arr = np.stack([np.clip(R, 0, 255), np.clip(G, 0, 255), np.clip(B, 0, 255), alpha * 255], axis=-1).astype(np.uint8)
        Image.fromarray(arr, mode="RGBA").save(fx_dir / f"{key}.png")
        out_meta[key] = f"textures/fx/{key}.png"
    return out_meta


def generate_overview(sheets_frames: dict, proj_meta: dict, out_path: Path):
    """Contact sheet showing early/mid/late frames of all 32 new VFX plus projectile sprites."""
    font_big = _load_font(28)
    font_sm = _load_font(18)
    cols_cell = 3  # 3 sample frames per VFX
    cell_w, cell_h = 128, 156
    per_row = 4
    n_vfx = len(sheets_frames)
    rows_vfx = math.ceil(n_vfx / per_row)
    W = per_row * (cell_w * cols_cell + 16)
    H = 70 + rows_vfx * (cell_h + 30) + 320
    canvas = Image.new("RGBA", (W, H), (18, 22, 32, 255))
    # Subtle checkerboard to make additive alpha / shape boundaries easy to inspect
    bg = Image.new("RGBA", (W, H), (24, 30, 42, 255))
    d_bg = ImageDraw.Draw(bg)
    for y in range(0, H, 32):
        for x in range(0, W, 32):
            if ((x // 32) + (y // 32)) % 2 == 0:
                d_bg.rectangle([x, y, x + 31, y + 31], fill=(30, 37, 52, 255))
    canvas = bg
    d = ImageDraw.Draw(canvas)
    d.text((24, 18), "WCE 新增 32 款技能特效序列帧（每款取第 3 / 7 / 11 帧预览）+ 投射物贴图", font=font_big, fill=(248, 222, 140))

    items = list(sheets_frames.items())
    for i, (name, frames) in enumerate(items):
        r, c = divmod(i, per_row)
        x0 = 16 + c * (cell_w * cols_cell + 16)
        y0 = 66 + r * (cell_h + 30)
        zh = NEW_VFX[name][0]
        d.text((x0 + 6, y0 + 2), f"{zh} ({name})", font=font_sm, fill=(224, 234, 248))
        for j, fi in enumerate((2, 6, 10)):
            fr = frames[fi].resize((cell_w - 4, cell_h - 24), Image.Resampling.LANCZOS)
            # Composite onto dark backdrop so alpha channel shapes read cleanly
            tile = Image.new("RGBA", fr.size, (22, 26, 36, 255))
            tile = Image.alpha_composite(tile, fr)
            canvas.paste(tile, (x0 + j * cell_w + 2, y0 + 26))

    # Projectiles strip at bottom
    y_p = 66 + rows_vfx * (cell_h + 30) + 18
    d.text((24, y_p - 8), "投射物光弹 / 冰棱 / 毒镖 / 奥术与邪能法阵贴图", font=font_big, fill=(248, 222, 140))
    for i, (key, rel) in enumerate(proj_meta.items()):
        im = Image.open(ASSETS / rel).convert("RGBA").resize((136, 136), Image.Resampling.LANCZOS)
        tile = Image.new("RGBA", im.size, (22, 26, 36, 255))
        tile = Image.alpha_composite(tile, im)
        x_p = 24 + i * 148
        canvas.paste(tile, (x_p, y_p + 30))
        d.text((x_p, y_p + 170), PROJECTILE_SPRITES[key][0][:8], font=_load_font(15), fill=(205, 216, 236))

    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.convert("RGB").save(out_path)


def _load_font(size):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", size)
    except Exception:
        return ImageFont.load_default()


from PIL import ImageFont

if __name__ == "__main__":
    fx_dir = ASSETS / "textures" / "fx"
    sheets_frames = {}
    catalog = {}
    for name in NEW_VFX:
        meta, frames = generate_flipbook(name, fx_dir)
        sheets_frames[name] = frames
        catalog[name] = {**meta, "blend": NEW_VFX[name][2]}
        print(f"[OK] {name} ({NEW_VFX[name][0]})", flush=True)
    proj = make_projectile_sprites(fx_dir)
    generate_overview(sheets_frames, proj, ASSETS / "previews" / "vfx_library_overview.png")
    (fx_dir / "vfx_library_manifest.json").write_text(
        __import__("json").dumps({"fx": catalog, "projectiles": proj}, indent=2, ensure_ascii=False),
        encoding="utf-8",
    )
    print(f"[OK] Generated {len(catalog)} flipbooks and {len(proj)} projectile/magic-circle sprites")
