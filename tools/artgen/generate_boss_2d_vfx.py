"""Generate Warcraft Boss 2D assets (skill icons, legendary weapon/armor icons, boss emblems) and
boss/wow spell flipbook VFX (11 missing WoW vfx sheets + 10 boss signature vfx sheets).
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from PIL import ImageFont
from generate_class_2d import (
    S as ICON_SIZE,
    radial_bg,
    glow_circle,
    rgba_layer,
    draw_bevel_frame,
    make_128,
)
import class_icon_motifs as M
from vfx_library import _fbm, _warp_noise, _seg_dist, _star_flare

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"


# ===========================================================================
# New VFX Flipbooks (21 sheets: 11 missing WoW vfx_kind + 10 signature Boss VFX)
# ===========================================================================

WOW_MISSING_VFX = {
    "blizzard": ("暴风雪", "frost"),
    "bladestorm": ("剑刃风暴", "physical"),
    "ice_block": ("寒冰屏障", "frost"),
    "avenging_wings": ("复仇之怒圣翼", "holy"),
    "divine_storm": ("神圣风暴", "holy"),
    "healing_rain": ("治疗之雨", "nature"),
    "hurricane": ("飓风", "nature"),
    "infernal": ("地狱火降临", "fire/fel"),
    "psychic_scream": ("心灵尖啸", "shadow"),
    "tranquility": ("宁静", "nature"),
    "vanish": ("消失潜行", "shadow"),
}

BOSS_SIGNATURE_VFX = {
    "sulfuras_slam": ("萨弗拉斯重击", "fire"),
    "frostmourne_reap": ("霜之哀伤收割", "frost/shadow"),
    "defile_ground": ("死亡凋零", "shadow/frost"),
    "fel_flame_nova": ("邪能烈焰新星", "fel"),
    "doom_bolt": ("末日毁灭箭", "shadow"),
    "infernal_crash": ("地狱火陨石", "fel/fire"),
    "shadow_fury": ("暗影之怒", "shadow"),
    "draconic_breath": ("暗影烈焰龙息", "fire/shadow"),
    "soul_rend": ("灵魂撕裂", "shadow/fel"),
    "carrion_swarm": ("腐臭蜂群", "shadow/fel"),
}


def generate_one_flipbook(name: str, fx_dir: Path):
    N = 16
    seed = 5200 + sum((i + 1) * ord(c) for i, c in enumerate(name))
    sheet = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
    frames = []
    for f in range(N):
        u = f / (N - 1)
        arr = _render_vfx_frame_clean(name, u, seed)
        im = Image.fromarray(arr, mode="RGBA")
        sheet.paste(im, ((f % 4) * 256, (f // 4) * 256))
        frames.append(im)
    sheet.save(fx_dir / f"{name}_sheet.png")
    meta = {
        "sheet": f"textures/fx/{name}_sheet.png",
        "frame_width": 256, "frame_height": 256, "cols": 4, "rows": 4, "frame_count": 16,
        "fps": 30, "blend": "additive",
    }
    return meta, frames


# Clean closure-based implementation to avoid global `emit` references in branches
def _render_vfx_frame_clean(name: str, u: float, seed: int):
    S = 256
    fbm1 = _fbm(seed, S, S)
    fbm2 = _fbm(seed + 313, S, S)
    lin = np.linspace(-1.0, 1.0, S, dtype=np.float32)
    dx, dy = np.meshgrid(lin, lin)
    rr = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)

    out_rgba = None

    def compose(r, g, b, a):
        nonlocal out_rgba
        a2 = np.clip(a, 0, 1)
        sh = a2.shape
        r2 = np.broadcast_to(np.clip(r, 0, 255), sh)
        g2 = np.broadcast_to(np.clip(g, 0, 255), sh)
        b2 = np.broadcast_to(np.clip(b, 0, 255), sh)
        out_rgba = np.stack([r2, g2, b2, a2 * 255], axis=-1)

    if name == "blizzard":
        shards = np.zeros_like(rr)
        for k in range(14):
            bx = -0.85 + (k % 7) * 0.28 + 0.06 * math.sin(k * 3.1)
            phase = (u * 1.7 + (k // 7) * 0.5 + (k % 7) * 0.07) % 1.0
            hy_s = -1.1 + phase * 1.85
            ty_s = hy_s - 0.22
            d = _seg_dist(dx, dy, bx + 0.08, ty_s, bx, hy_s)
            shards += np.exp(-d / 0.018) * 1.2 + np.exp(-((dx - bx) ** 2 + (dy - hy_s) ** 2) / 0.0018) * 1.6
        R_ring = 0.25 + 0.65 * u ** 0.5
        ring = np.exp(-((rr - R_ring) ** 2) / 0.005) * (1 - u)
        mist = _warp_noise(fbm2, dx, dy - u * 0.5, u * 1.4) * np.exp(-(rr ** 2) / 0.55) * (1 - u * 0.6)
        v = shards + ring + mist * 0.9
        compose(155, 225, 255, np.clip(v, 0, 1))
    elif name == "ice_block":
        env = math.sin(math.pi * min(1.0, u * 1.05)) ** 0.25
        hx, hy_abs = np.abs(dx), np.abs(dy)
        hex_r = np.maximum(np.maximum(hx * 0.866 + hy_abs * 0.5, hy_abs), hx * 0.866 - hy_abs * 0.5)
        R_hex = 0.72
        edge = np.exp(-((hex_r - R_hex) ** 2) / 0.0012) * 1.8
        fill = (hex_r < R_hex) * (0.22 + 0.14 * np.sin(dx * 24) * np.cos(dy * 24))
        cracks = (np.abs(np.sin(dx * 17 + dy * 9)) < 0.06) * (hex_r < R_hex) * 0.6
        frost = _warp_noise(fbm1, dx, dy, u * 0.8) * np.exp(-(rr ** 2) / 0.7) * 0.5
        v = (edge + fill + cracks + frost * 0.5) * env
        compose(110 * (fill + frost) + 200 * edge + 160 * cracks, 210 * v, 255 * np.clip(v * 1.2, 0, 1.3), np.clip(v, 0, 1))
    elif name == "bladestorm":
        a_rot = ang - u * math.pi * 9
        blades = np.zeros_like(rr)
        for b in range(4):
            a_b = (a_rot + b * math.pi / 2) % (2 * math.pi)
            u_a = np.clip(a_b / 4.4, 0, 1)
            R_c = 0.2 + 0.6 * u_a
            valid = (a_b < 4.4) & (rr < 0.95)
            d = np.abs(rr - R_c)
            blades += np.clip(1 - d / 0.028, 0, 1) * valid * (1 - u_a * 0.5)
        sparks = np.power(np.maximum(0, np.cos(ang * 14 + u * 36)), 24) * np.exp(-((rr - 0.7) ** 2) / 0.02) * (1 - u)
        v = blades * 1.2 + sparks * 1.5
        compose(230, 235, 250, np.clip(v, 0, 1) * (1 - u ** 1.5))
    elif name == "avenging_wings":
        env = math.sin(math.pi * min(1.0, 0.1 + u * 0.95)) ** 0.5
        wings = np.zeros_like(rr)
        for sx in (-1, 1):
            for f in range(7):
                tf = f / 6.0
                root_x, root_y = sx * (0.08 + tf * 0.06), -0.32 + tf * 0.2
                tip_x = sx * (0.35 + tf * 0.5)
                tip_y = -0.5 + tf * 1.0 - 0.1 * math.sin(tf * math.pi)
                d_f = _seg_dist(dx, dy, root_x, root_y, tip_x, tip_y)
                taper = 1 - np.clip(np.hypot(dx - root_x, dy - root_y) / 1.3, 0, 1)
                wings += np.exp(-d_f / (0.03 + 0.015 * taper)) * (0.6 + 0.5 * taper)
        halo = np.exp(-((rr - (0.4 + 0.2 * u)) ** 2) / 0.01) * (1 - u) * 0.7
        v = (wings + halo) * env * 1.3
        compose(255, 225, 130, np.clip(v, 0, 1))
    elif name == "divine_storm":
        a_rot = ang - u * math.pi * 4
        cross = np.power(np.maximum(0, np.abs(np.cos(a_rot * 4))), 14) * np.exp(-rr * 1.6) * 1.4
        ring1 = np.exp(-((rr - (0.3 + 0.55 * u)) ** 2) / 0.005) * (1 - u) * 1.2
        cross_arm = (np.exp(-(dx ** 2) / 0.0025) * (np.abs(dy) < 0.7) + np.exp(-(dy ** 2) / 0.0025) * (np.abs(dx) < 0.7)) * np.exp(-rr * 2) * (1 - u * 0.7)
        v = cross + ring1 + cross_arm
        compose(255, 232, 140, np.clip(v, 0, 1))
    elif name in ("healing_rain", "tranquility"):
        rain = np.zeros_like(rr)
        for k in range(28):
            bx = -0.88 + ((k * 37) % 90) / 100.0 * 1.76
            ph = (u * 2.2 + (k * 13) % 19 / 19.0) % 1.0
            by = -0.95 + ph * 1.75
            d = _seg_dist(dx, dy, bx, by - 0.16, bx, by)
            rain += np.exp(-d / 0.01) * 0.9
        ripples = np.zeros_like(rr)
        for j in range(3):
            uj = u * 1.8 - j * 0.28
            if 0 < uj < 1:
                er = np.sqrt(dx * dx + (dy * 2.8) ** 2)
                ripples += np.exp(-((er - 0.85 * uj) ** 2) / 0.003) * (1 - uj)
        n_glow = fbm1 * np.exp(-(rr ** 2) / 0.5) * (0.5 + 0.5 * math.sin(u * 10)) * 0.5
        v = rain + ripples * 1.1 + n_glow
        compose(110 if name == "healing_rain" else 150, 255, 165 if name == "healing_rain" else 120, np.clip(v, 0, 1))
    elif name == "hurricane":
        n_v = _warp_noise(fbm1, dx, dy, u * 4.0)
        spiral = np.power(np.maximum(0, np.sin(ang * 5 - u * 28 + rr * 12 + n_v * 3)), 3) * np.exp(-((rr - 0.55) ** 2) / 0.16)
        ring = np.exp(-((rr - (0.2 + 0.72 * u ** 0.6)) ** 2) / 0.004) * (1 - u)
        v = spiral * 1.2 + ring
        compose(140, 235, 190, np.clip(v, 0, 1))
    elif name in ("infernal", "infernal_crash", "sulfuras_slam"):
        impact_t = 0.3
        if u < impact_t:
            p = u / impact_t
            hx, hy = -0.55 + 0.55 * p, -1.25 + 1.25 * p
            d = _seg_dist(dx, dy, hx - 0.38, hy - 0.85, hx, hy)
            v = np.exp(-d / 0.055) * 1.2 + np.exp(-((dx - hx) ** 2 + (dy - hy) ** 2) / 0.008) * 2.4
        else:
            tu = (u - impact_t) / (1 - impact_t)
            R_cr = 0.15 + 0.8 * tu ** 0.42
            ring = np.exp(-((rr - R_cr) ** 2) / (0.003 + 0.008 * tu)) * (1 - tu) * 1.8
            n_m = _warp_noise(fbm1, dx, dy, tu * 2.4)
            pool = np.clip((R_cr * (0.75 + 0.4 * n_m) - rr) * 8, 0, 1) * (1 - tu ** 1.3)
            cracks = np.exp(-np.abs(n_m - 0.52) / 0.025) * pool
            bomb = np.zeros_like(rr)
            for k in range(18):
                ak = k * 2.399
                dk = tu ** 0.65 * (0.55 + 0.02 * k)
                bx, by = math.cos(ak) * dk, math.sin(ak) * dk + tu * tu * 0.22
                bomb += np.exp(-((dx - bx) ** 2 + (dy - by) ** 2) / 0.0012) * (1 - tu) * 1.8
            v = ring + cracks * 1.5 + pool * 0.55 + bomb
        if name == "infernal":
            compose(150, 255, 110, np.clip(v, 0, 1))
        else:
            compose(255, 170, 50, np.clip(v, 0, 1))
    elif name == "psychic_scream":
        waves = np.zeros_like(rr)
        for k in range(4):
            uk = u * 1.5 - k * 0.18
            if 0 < uk < 1:
                Rk = 0.18 + 0.82 * uk
                waves += np.exp(-((rr - Rk) ** 2) / 0.0035) * (1 - uk)
        spikes = np.power(np.maximum(0, np.sin(ang * 18 + u * 6)), 8) * np.exp(-((rr - 0.5) ** 2) / 0.14) * (1 - u) * 0.6
        eye1 = np.exp(-((dx + 0.16) ** 2 + (dy + 0.12) ** 2) / 0.006)
        eye2 = np.exp(-((dx - 0.16) ** 2 + (dy + 0.12) ** 2) / 0.006)
        eye_glow = np.maximum(eye1, eye2) * max(0.0, 1 - u * 1.8) * 2.2
        v = waves + spikes + eye_glow
        compose(220 * waves + 190 * spikes + 240 * eye_glow, 55 * waves + 30 * spikes, 255, np.clip(v, 0, 1))
    elif name == "vanish":
        n_s = _warp_noise(fbm1, dx, dy, u * 3.0)
        R_s = 0.55 * (0.5 + 0.6 * math.sin(math.pi * min(1.0, u * 1.1))) * (1 - u * 0.5)
        puff = np.clip((R_s * (0.7 + 0.6 * n_s) - rr) * 6, 0, 1) * (1 - u)
        wisps = np.power(np.maximum(0, np.sin(ang * 6 + rr * 12 - u * 14)), 4) * np.exp(-(rr ** 2) / 0.3) * (1 - u)
        v = puff * 0.75 + wisps
        compose(135, 85, 185, np.clip(v, 0, 1))
    elif name == "frostmourne_reap":
        a_arc = -0.9 + u * 1.8
        d_ang = (ang - a_arc + math.pi) % (2 * math.pi) - math.pi
        in_arc = np.abs(d_ang) < 0.95
        blade_d = np.abs(rr - 0.68 * (0.85 + 0.25 * np.cos(d_ang * 1.5)))
        slash = np.exp(-blade_d / (0.022 + 0.04 * u)) * in_arc * (1 - u * 0.8) * 1.6
        trail = np.exp(-blade_d / 0.09) * (d_ang < 0) * in_arc * (1 - u) * 0.9
        frost = _warp_noise(fbm2, dx, dy, u * 3.0) * np.exp(-(rr ** 2) / 0.35) * (1 - u) * 0.6
        v = slash + trail + frost
        compose(130, 215, 255, np.clip(v, 0, 1))
    elif name == "defile_ground":
        n_v = _warp_noise(fbm1, dx, dy, u * 0.7) * 0.6 + _warp_noise(fbm2, dx, dy, -u * 1.1) * 0.4
        R_pool = 0.2 + 0.72 * u ** 0.5
        pool = np.clip((R_pool * (0.7 + 0.55 * n_v) - rr) * 7, 0, 1) * math.sin(math.pi * min(1.0, 0.12 + u * 0.88)) ** 0.4
        veins = np.exp(-np.abs(n_v - 0.5) / 0.022) * pool
        rings = np.exp(-((rr - (0.2 + 0.75 * u)) ** 2) / 0.004) * (1 - u)
        compose(60 * veins + 20 * rings, 220 * pool + 140 * veins + 150 * rings, 65 * pool + 120 * rings, np.clip(pool * 0.95 + rings, 0, 1))
    elif name in ("fel_flame_nova", "doom_bolt", "soul_rend"):
        n_v = _warp_noise(fbm1, dx, dy, u * 3.4) * 0.6 + _warp_noise(fbm2, dx, dy, -u * 4.0) * 0.4
        R_ring = 0.15 + 0.8 * u ** 0.5
        ring = np.exp(-((rr - R_ring) ** 2) / 0.004) * (1 - u) * 1.3
        tongues = np.power(np.maximum(0, np.sin(ang * 8 - u * 10 + n_v * 6)), 3) * np.exp(-((rr - 0.4 - 0.3 * u) ** 2) / 0.05) * (1 - u)
        core = np.exp(-(rr ** 2) / 0.05) * max(0.0, 1 - u * 2.5) * 1.6
        if name == "fel_flame_nova":
            compose(70 * tongues + 120 * ring, 255, 55 * tongues, np.clip(ring + tongues + core, 0, 1))
        elif name == "doom_bolt":
            spikes = np.power(np.maximum(0, np.cos(ang * 10 + u * 6)), 16) * np.exp(-((rr - R_ring * 0.9) ** 2) / 0.018) * (1 - u) * 1.4
            t2 = np.exp(-(rr ** 2) / 0.09) * (1 - u) * 0.9
            compose(110 * (ring + spikes) + 160 * t2, 255 * (ring + spikes + t2), 65 * (ring + spikes), np.clip(ring + spikes + t2, 0, 1))
        else:
            chains = np.power(np.maximum(0, np.cos(ang * 10 + rr * 16 - u * 20)), 10) * np.exp(-(rr ** 2) / 0.5) * (1 - u)
            compose(185 * (ring + chains + core), 75 * (ring + core), 255 * (ring + chains + core), np.clip(ring + chains + core, 0, 1))
    else:
        # draconic_breath, shadow_fury, carrion_swarm
        if name == "carrion_swarm":
            swarm = np.zeros_like(rr)
            for k in range(34):
                ak = -math.pi / 2 + (k - 16.5) * 0.056 + math.sin(k * 7.3 + u * 12) * 0.06
                prog = u ** 0.55
                dk = 0.06 + prog * 0.95 * (0.55 + 0.45 * ((k * 13) % 9) / 9.0)
                bx, by = math.cos(ak) * dk, math.sin(ak) * dk
                flap = math.sin(u * 48 + k * 2.1) * 0.04
                lx = (dx - bx) * (-math.sin(ak)) + (dy - by) * math.cos(ak)
                ly = (dx - bx) * math.cos(ak) + (dy - by) * math.sin(ak)
                body = np.exp(-(lx * lx / 0.00045 + ly * ly / 0.0008))
                wing_l = np.exp(-((lx + 0.09) ** 2) / 0.0028 - ((ly - 0.02 + flap) ** 2) / 0.0018)
                wing_r = np.exp(-((lx - 0.09) ** 2) / 0.0028 - ((ly - 0.02 + flap) ** 2) / 0.0018)
                swarm += (body + (wing_l + wing_r) * 1.1) * (1 - u ** 1.6)
            # Violet fel aura cloud behind the bat swarm
            n_cl = _warp_noise(fbm1, dx, dy + u * 0.4, u * 1.8)
            cloud = np.exp(-((rr - 0.45) ** 2) / 0.22) * n_cl * (1 - u) * 0.55
            compose(115 * cloud + 165 * swarm, 45 * cloud + 70 * swarm, 185 * cloud + 195 * swarm, np.clip(cloud + swarm * 1.4, 0, 1))
        else:
            # Directional cone breath / dark eruption originating from bottom-center (0, +0.85) shooting upward (-Y)
            ox0, oy0 = 0.0, 0.82
            vx, vy = dx - ox0, dy - oy0  # vy negative points upward
            cone_half = 0.48
            ang_off = np.arctan2(vx, -vy)  # 0 straight upward
            in_cone = np.clip((cone_half - np.abs(ang_off)) * 8, 0, 1)
            reach = 0.35 + 1.35 * min(1.0, u * 2.2)  # jet reaches full length early and sustains
            n_f = _warp_noise(fbm1, dx, dy + u * 1.2, u * 5.0) * 0.6 + _warp_noise(fbm2, dx, dy + u * 1.5, -u * 6) * 0.4
            dist = np.hypot(vx, vy)
            flame = np.clip((reach * (0.65 + 0.55 * n_f) - dist) * 5, 0, 1) * in_cone * (0.55 + 0.6 * n_f) * (1 - u ** 1.8)
            inner_core = np.clip((reach * 0.62 - dist) * 5, 0, 1) * np.clip((0.2 - np.abs(ang_off)) * 10, 0, 1) * (1 - u ** 1.5)
            if name == "draconic_breath":
                compose(255 * (flame + inner_core * 0.4), 120 * inner_core + 35 * flame, 30 * flame + 120 * inner_core, np.clip(flame * 1.4 + inner_core * 0.5, 0, 1))
            else:
                compose(150 * flame + 180 * inner_core, 45 * flame, 255 * (flame + inner_core), np.clip(flame * 1.4 + inner_core * 0.5, 0, 1))
    return np.clip(out_rgba, 0, 255).astype(np.uint8)


# ===========================================================================
# Icon Motifs for WoW skills & Boss skills (drawn in 1024x1024 icon space)
# ===========================================================================

def _hammer_icon(d, S, head_col=(80, 66, 62), trim_col=(250, 168, 50), glow_col=(255, 130, 24)):
    d.line([(S * 0.2, S * 0.88), (S * 0.64, S * 0.36)], fill=(90, 52, 26), width=int(S * 0.055))
    for i in range(5):
        t = 0.25 + i * 0.09
        x, y = S * (0.2 + 0.44 * t), S * (0.88 - 0.52 * t)
        d.line([(x - 16, y - 16), (x + 16, y + 16)], fill=(45, 25, 15), width=8)
    head = [(S * 0.34, S * 0.16), (S * 0.74, S * 0.2), (S * 0.82, S * 0.44), (S * 0.42, S * 0.4)]
    d.polygon(head, fill=head_col, outline=trim_col, width=14)
    d.polygon([(S * 0.4, S * 0.21), (S * 0.69, S * 0.25), (S * 0.73, S * 0.38), (S * 0.44, S * 0.35)], fill=glow_col)
    for k in range(4):
        a = k * math.pi / 2
        d.ellipse([S * 0.57 + math.cos(a) * 90 - 14, S * 0.3 + math.sin(a) * 60 - 14,
                   S * 0.57 + math.cos(a) * 90 + 14, S * 0.3 + math.sin(a) * 60 + 14], fill=trim_col)


def _rune_sword_icon(d, S, blade_col=(170, 230, 255), rune_col=(90, 215, 255), hilt_col=(52, 62, 82), gem_col=(90, 220, 255), skull=False):
    # Blade diagonal from bottom-left grip to top-right tip
    d.polygon([(S * 0.32, S * 0.66), (S * 0.72, S * 0.12), (S * 0.88, S * 0.08), (S * 0.84, S * 0.26), (S * 0.44, S * 0.78)],
              fill=blade_col, outline=(25, 34, 50), width=10)
    d.line([(S * 0.4, S * 0.7), (S * 0.82, S * 0.14)], fill=rune_col, width=12)
    # Skull crossguard
    d.line([(S * 0.2, S * 0.56), (S * 0.56, S * 0.88)], fill=hilt_col, width=int(S * 0.06))
    for sx in (-1, 1):
        px, py = S * (0.36 + sx * 0.12), S * (0.72 - sx * 0.12)
        d.polygon([(px, py), (px + sx * 60, py - 30), (px + sx * 90, py + 10)], fill=hilt_col)
    if skull:
        d.ellipse([S * 0.29, S * 0.63, S * 0.45, S * 0.79], fill=(220, 232, 236), outline=(20, 30, 44), width=5)
        for ox in (-22, 22):
            d.ellipse([S * 0.37 + ox - 12, S * 0.69 - 10, S * 0.37 + ox + 12, S * 0.69 + 12], fill=rune_col)
    d.line([(S * 0.31, S * 0.74), (S * 0.15, S * 0.9)], fill=(90, 48, 26), width=int(S * 0.05))
    d.ellipse([S * 0.1, S * 0.85, S * 0.2, S * 0.95], fill=gem_col, outline=(255, 255, 255), width=4)


def _motif_blizzard(d, S):
    cx, cy = S * 0.5, S * 0.5
    for k in range(6):
        a = k * math.pi / 3 - math.pi / 2
        x0, y0 = cx + math.cos(a) * 50, cy + math.sin(a) * 50
        x1, y1 = cx + math.cos(a) * 300, cy + math.sin(a) * 300
        d.line([(x0, y0), (x1, y1)], fill=(175, 236, 255), width=18)
        # Side branches of snowflake
        for r_b in (160, 230):
            bx, by = cx + math.cos(a) * r_b, cy + math.sin(a) * r_b
            for da in (-0.65, 0.65):
                d.line([(bx, by), (bx + math.cos(a + da) * 75, by + math.sin(a + da) * 75)], fill=(230, 250, 255), width=12)
    d.polygon([(cx, cy - 90), (cx + 75, cy), (cx, cy + 90), (cx - 75, cy)], fill=(240, 252, 255))


def _motif_fireball(d, S, col=(255, 110, 24)):
    d.polygon([(S * 0.2, S * 0.84), (S * 0.36, S * 0.46), (S * 0.62, S * 0.2), (S * 0.8, S * 0.22), (S * 0.62, S * 0.56), (S * 0.42, S * 0.84)], fill=(220, 50, 14))
    d.ellipse([S * 0.38, S * 0.14, S * 0.84, S * 0.62], fill=col, outline=(255, 210, 110), width=10)
    d.ellipse([S * 0.5, S * 0.22, S * 0.76, S * 0.48], fill=(255, 235, 150))


def _motif_skull(d, S, skull_col=(232, 226, 206), eye_col=(110, 240, 255), aura_col=None):
    if aura_col:
        d.ellipse([S * 0.12, S * 0.12, S * 0.88, S * 0.88], fill=aura_col)
    d.ellipse([S * 0.2, S * 0.14, S * 0.8, S * 0.74], fill=skull_col, outline=(38, 30, 28), width=12)
    d.rounded_rectangle([S * 0.32, S * 0.62, S * 0.68, S * 0.86], radius=26, fill=skull_col, outline=(38, 30, 28), width=10)
    for sx in (-1, 1):
        ex = S * 0.5 + sx * S * 0.13
        d.ellipse([ex - S * 0.095, S * 0.38, ex + S * 0.095, S * 0.56], fill=(24, 18, 22))
        d.ellipse([ex - S * 0.05, S * 0.43, ex + S * 0.05, S * 0.53], fill=eye_col)
    d.polygon([(S * 0.5, S * 0.56), (S * 0.45, S * 0.65), (S * 0.55, S * 0.65)], fill=(38, 30, 28))
    for k in range(4):
        x = S * (0.38 + k * 0.08)
        d.line([(x, S * 0.7), (x, S * 0.85)], fill=(60, 48, 40), width=8)


def _motif_frostmourne(d, S):
    _rune_sword_icon(d, S, blade_col=(150, 210, 246), rune_col=(80, 230, 255), hilt_col=(44, 56, 80), gem_col=(90, 226, 255), skull=True)


def _motif_sulfuras(d, S):
    _hammer_icon(d, S, head_col=(54, 44, 48), trim_col=(248, 174, 60), glow_col=(255, 114, 20))


def _motif_wings(d, S):
    for sx in (-1, 1):
        for k in range(6):
            t = k / 5.0
            pts = [
                (S * (0.5 + sx * (0.06 + t * 0.05)), S * (0.36 + t * 0.12)),
                (S * (0.5 + sx * (0.32 + t * 0.12)), S * (0.1 + t * 0.06)),
                (S * (0.5 + sx * (0.46 + t * 0.02)), S * (0.42 + t * 0.09)),
            ]
            d.line(pts, fill=(255, 222, 110), width=28)
            d.line(pts, fill=(255, 252, 210), width=12)
    d.ellipse([S * 0.4, S * 0.36, S * 0.6, S * 0.56], fill=(255, 245, 185), outline=(255, 215, 90), width=8)


def _motif_ice_cube(d, S):
    pts = [(S * 0.5, S * 0.12), (S * 0.85, S * 0.32), (S * 0.85, S * 0.7), (S * 0.5, S * 0.9), (S * 0.15, S * 0.7), (S * 0.15, S * 0.32)]
    d.polygon(pts, fill=(86, 190, 250), outline=(225, 248, 255), width=16)
    d.polygon([(S * 0.5, S * 0.12), (S * 0.85, S * 0.32), (S * 0.5, S * 0.52), (S * 0.15, S * 0.32)], fill=(170, 232, 255))
    d.line([(S * 0.5, S * 0.52), (S * 0.5, S * 0.9)], fill=(215, 245, 255), width=12)
    d.line([(S * 0.28, S * 0.4), (S * 0.42, S * 0.62)], fill=(235, 252, 255), width=10)


def _motif_storm_bolt(d, S, bolt_col=(130, 220, 255)):
    d.polygon([(S * 0.56, S * 0.06), (S * 0.24, S * 0.54), (S * 0.48, S * 0.54), (S * 0.34, S * 0.94), (S * 0.8, S * 0.4), (S * 0.55, S * 0.4)], fill=bolt_col, outline=(255, 255, 255), width=10)
    for sx in (-1, 1):
        for k in range(3):
            ox = S * 0.5 + sx * (170 + k * 60)
            oy = S * (0.28 + k * 0.18)
            d.line([(ox, oy - 60), (ox + sx * 30, oy), (ox - sx * 20, oy + 50)], fill=(190, 242, 255), width=12)


def _motif_bloodlust(d, S):
    d.polygon([(S * 0.5, S * 0.12), (S * 0.78, S * 0.3), (S * 0.7, S * 0.68), (S * 0.5, S * 0.88), (S * 0.3, S * 0.68), (S * 0.22, S * 0.3)], fill=(225, 34, 26), outline=(255, 160, 80), width=14)
    # Horns
    for sx in (-1, 1):
        d.polygon([(S * (0.5 + sx * 0.2), S * 0.28), (S * (0.5 + sx * 0.4), S * 0.08), (S * (0.5 + sx * 0.26), S * 0.36)], fill=(255, 224, 180))
    for sx in (-1, 1):
        d.polygon([(S * (0.5 + sx * 0.07), S * 0.44), (S * (0.5 + sx * 0.22), S * 0.4), (S * (0.5 + sx * 0.18), S * 0.5)], fill=(255, 230, 90))


def _motif_rain(d, S, drop_col=(120, 240, 150)):
    for k in range(9):
        col = k % 3
        row = k // 3
        x = S * (0.24 + col * 0.26 + (row % 2) * 0.04)
        y = S * (0.2 + row * 0.24)
        d.line([(x + 16, y - 50), (x, y)], fill=drop_col, width=14)
        d.ellipse([x - 28, y - 20, x + 28, y + 34], fill=drop_col, outline=(240, 255, 240), width=5)
    d.ellipse([S * 0.18, S * 0.8, S * 0.82, S * 0.93], outline=drop_col, width=16)


def _motif_scythe(d, S, blade_col=(120, 255, 140), shaft_col=(70, 46, 34)):
    d.line([(S * 0.24, S * 0.92), (S * 0.62, S * 0.16)], fill=shaft_col, width=int(S * 0.05))
    pts = [(S * 0.56, S * 0.14), (S * 0.86, S * 0.14), (S * 0.94, S * 0.34), (S * 0.86, S * 0.62), (S * 0.76, S * 0.36), (S * 0.56, S * 0.26)]
    d.polygon(pts, fill=blade_col, outline=(235, 255, 240), width=8)


def _motif_meteor(d, S, fire_col=(255, 96, 24)):
    d.polygon([(S * 0.12, S * 0.9), (S * 0.28, S * 0.44), (S * 0.62, S * 0.1), (S * 0.78, S * 0.14), (S * 0.54, S * 0.52)], fill=fire_col)
    d.ellipse([S * 0.44, S * 0.12, S * 0.88, S * 0.56], fill=(42, 34, 36), outline=fire_col, width=18)
    d.ellipse([S * 0.56, S * 0.24, S * 0.78, S * 0.46], fill=(255, 205, 100))


def _motif_taunt_roar(d, S):
    M.m_war_roar(d, S)


def _make_skill_icon(key, motif_fn, inner, outer, gem=False):
    canvas = radial_bg(inner, outer).convert("RGBA")
    glow_c = tuple(min(255, int(c * 1.3)) for c in inner)
    canvas = glow_circle(canvas, (ICON_SIZE * 0.5, ICON_SIZE * 0.5), ICON_SIZE * 0.3, glow_c, blur=70, strength=0.7)
    layer = rgba_layer()
    motif_fn(ImageDraw.Draw(layer), ICON_SIZE)
    canvas = Image.alpha_composite(canvas, layer)
    border = tuple(min(255, int(c * 1.15)) for c in inner)
    return draw_bevel_frame(canvas, border, gem=(border if gem else None))


# Map for all 34 existing wow ability skills: id -> (file_stem, motif, inner_col, outer_col, gem)

def _motif_spirit_wolf(d, S):
    c = (130, 225, 255)
    outline = (235, 252, 255)
    # Pointed wolf head silhouette facing forward
    pts = [(S * 0.24, S * 0.12), (S * 0.4, S * 0.28), (S * 0.6, S * 0.28), (S * 0.76, S * 0.12),
           (S * 0.78, S * 0.5), (S * 0.66, S * 0.72), (S * 0.5, S * 0.88), (S * 0.34, S * 0.72), (S * 0.22, S * 0.5)]
    d.polygon(pts, fill=(46, 118, 176), outline=outline, width=14)
    for sx in (-1, 1):
        ex = S * (0.5 + sx * 0.12)
        d.polygon([(ex - sx * 32, S * 0.46), (ex + sx * 28, S * 0.42), (ex + sx * 12, S * 0.52)], fill=(220, 250, 255))
        # Cheek fur strokes
        d.line([(S * (0.5 + sx * 0.22), S * 0.56), (S * (0.5 + sx * 0.32), S * 0.62)], fill=c, width=10)
    d.polygon([(S * 0.5, S * 0.66), (S * 0.44, S * 0.74), (S * 0.56, S * 0.74)], fill=(20, 44, 74))

WOW_ABILITY_ICONS = {
    "ability.wow.blizzard": ("blizzard", _motif_blizzard, (60, 150, 240), (8, 24, 52), True),
    "ability.wow.pyroblast": ("pyroblast", lambda d, S: _motif_fireball(d, S, (255, 112, 20)), (220, 84, 24), (54, 14, 8), False),
    "ability.wow.arcane_explosion": ("arcane_explosion", M.m_polymorph, (145, 88, 255), (32, 14, 68), True),
    "ability.wow.ice_block": ("ice_block", _motif_ice_cube, (64, 178, 248), (10, 36, 70), True),
    "ability.wow.frostbolt": ("frostbolt", M.m_frost_shock, (64, 168, 245), (10, 30, 66), True),
    "ability.wow.mortal_strike": ("mortal_strike", M.m_eviscerate, (210, 48, 48), (48, 10, 14), False),
    "ability.wow.bladestorm": ("bladestorm", M.m_whirlwind, (220, 150, 70), (42, 28, 14), False),
    "ability.wow.execute": ("execute", M.m_eviscerate, (225, 36, 36), (54, 8, 12), False),
    "ability.wow.thunder_clap": ("wow_thunder_clap", M.m_thunder_clap, (225, 178, 48), (52, 34, 8), True),
    "ability.wow.shield_wall": ("wow_shield_wall", M.t_shield_wall, (100, 165, 235), (16, 32, 64), True),
    "ability.wow.penance": ("penance", M.m_holy_light, (240, 208, 96), (58, 42, 10), True),
    "ability.wow.psychic_scream": ("psychic_scream", M.t_shadow_form, (150, 62, 225), (28, 10, 48), True),
    "ability.wow.shadow_word_pain": ("shadow_word_pain", lambda d, S: _motif_skull(d, S, eye_col=(210, 90, 255), aura_col=(70, 24, 100, 110)), (122, 46, 200), (22, 8, 40), False),
    "ability.wow.guardian_spirit": ("guardian_spirit", _motif_wings, (235, 206, 96), (50, 38, 10), True),
    "ability.wow.vanish": ("vanish", M.m_shadowstep, (95, 72, 140), (18, 12, 30), False),
    "ability.wow.kidney_shot": ("kidney_shot", M.t_poison_master, (215, 72, 88), (42, 12, 22), False),
    "ability.wow.killing_spree": ("killing_spree", M.m_eviscerate, (190, 50, 110), (38, 8, 24), False),
    "ability.wow.cloak_of_shadows": ("cloak_of_shadows", M.m_shadowstep, (112, 58, 165), (22, 10, 36), True),
    "ability.wow.chaos_bolt": ("wow_chaos_bolt", M.m_lava_burst, (85, 225, 72), (12, 48, 14), False),
    "ability.wow.infernal_summon": ("infernal_summon", lambda d, S: _motif_meteor(d, S, (95, 255, 90)), (68, 220, 66), (12, 44, 14), True),
    "ability.wow.death_coil": ("death_coil", M.m_shadow_bolt_leech, (110, 225, 85), (16, 40, 20), True),
    "ability.wow.hellfire": ("hellfire", M.m_rain_of_fire, (240, 68, 20), (52, 12, 6), False),
    "ability.wow.avenging_wings": ("avenging_wings", _motif_wings, (245, 200, 76), (58, 38, 8), True),
    "ability.wow.hammer_of_justice": ("hammer_of_justice", lambda d, S: _hammer_icon(d, S, (210, 216, 232), (250, 210, 90), (255, 232, 130)), (230, 190, 72), (52, 36, 10), True),
    "ability.wow.lay_on_hands": ("lay_on_hands", M.m_holy_light, (250, 222, 105), (62, 46, 12), True),
    "ability.wow.divine_storm": ("divine_storm", M.m_holy_nova, (250, 214, 90), (58, 40, 10), True),
    "ability.wow.tranquility": ("tranquility", M.t_nature_blessing, (68, 215, 108), (12, 48, 24), True),
    "ability.wow.hurricane": ("hurricane", M.m_whirlwind, (68, 205, 175), (12, 46, 42), True),
    "ability.wow.typhoon": ("typhoon", M.m_thunder_clap, (68, 210, 150), (12, 48, 30), False),
    "ability.wow.summon_treants": ("summon_treants", M.m_entangling_roots, (88, 200, 70), (20, 44, 12), True),
    "ability.wow.bloodlust": ("wow_bloodlust", _motif_bloodlust, (235, 42, 32), (56, 8, 8), True),
    "ability.wow.earthquake": ("earthquake", M.m_thunder_clap, (190, 128, 64), (42, 24, 12), False),
    "ability.wow.healing_rain": ("healing_rain", lambda d, S: _motif_rain(d, S, (110, 245, 160)), (64, 205, 132), (12, 46, 28), True),
    "ability.wow.summon_wolves": ("summon_wolves", _motif_spirit_wolf, (88, 195, 245), (12, 38, 66), True),
}

# 8 bosses x 4 (Q/W/E/R) signature skills = 32 new skill icons + 32 new ability prototypes
# Each tuple: (boss_id, key_suffix, hotkey, name_zh, name_en, target_type, spell_effect, school, vfx_kind,
#              icon_motif, inner_col, outer_col, dmg_list, mana_list, cd_list, aoe_r, cast_range, extra_fields_dict)
NEW_BOSS_SKILLS = [
    # Ragnaros
    ("ragnaros", "sulfuras_slam", "Q", "萨弗拉斯重击", "Sulfuras Slam", "point_aoe", "dash_knockback", "fire", "sulfuras_slam",
     _motif_sulfuras, (255, 126, 34), (62, 16, 6), [140, 200, 270, 350], [40] * 4, [9, 8, 7, 6], 5.2, 8.0, {"knockback_dist": 3.5}),
    ("ragnaros", "living_bomb", "W", "活体炸弹", "Living Bomb", "point_aoe", "aoe_damage", "fire", "pyroblast",
     M.m_fire_storm, (255, 92, 22), (60, 14, 4), [150, 230, 320, 420], [50] * 4, [10, 9, 8, 7], 4.2, 11.0, {"apply_buff": "buff.base.fiery_burn", "buff_duration": 5.0}),
    ("ragnaros", "lava_surge", "E", "熔岩喷涌", "Lava Surge", "point_aoe", "aoe_damage", "fire", "lava_burst",
     M.m_lava_burst, (255, 138, 40), (58, 20, 6), [130, 200, 280, 370], [45] * 4, [8, 7, 6, 5], 4.5, 12.0, {}),
    ("ragnaros", "molten_cataclysm", "R", "熔火灭世", "Molten Cataclysm", "self_aoe", "aoe_damage", "fire", "meteor_shower",
     _motif_meteor, (255, 96, 20), (66, 12, 4), [320, 480, 660, 860], [110] * 4, [22, 19, 16, 14], 8.5, 0.0, {}),
    # Lich King
    ("lich_king", "frostmourne_reap", "Q", "霜之哀伤收割", "Frostmourne Reaping", "point_aoe", "aoe_damage", "frost", "frostmourne_reap",
     _motif_frostmourne, (110, 210, 255), (14, 34, 68), [160, 250, 350, 460], [40] * 4, [8, 7, 6, 5], 4.6, 9.0, {}),
    ("lich_king", "death_and_decay", "W", "死亡凋零", "Death and Decay", "point_aoe", "aoe_damage", "shadow", "defile_ground",
     _motif_skull, (120, 225, 140), (16, 40, 24), [120, 190, 270, 360], [50] * 4, [11, 10, 9, 8], 5.5, 11.0, {"apply_buff": "buff.wow.sw_pain", "buff_duration": 6.0}),
    ("lich_king", "chains_of_ice", "E", "寒冰锁链", "Chains of Ice", "point_aoe", "aoe_damage", "frost", "ice_block",
     _motif_ice_cube, (95, 198, 255), (12, 32, 64), [130, 200, 280, 360], [45] * 4, [9, 8, 7, 6], 4.0, 11.0, {"apply_buff": "buff.base.entangled", "buff_duration": 4.0}),
    ("lich_king", "remorseless_winter", "R", "无情严冬", "Remorseless Winter", "self_aoe", "aoe_damage", "frost", "blizzard",
     _motif_blizzard, (140, 228, 255), (12, 38, 72), [300, 460, 640, 840], [110] * 4, [22, 19, 16, 14], 8.0, 0.0, {"apply_buff": "buff.base.frost_slow", "buff_duration": 5.0}),
    # Illidan
    ("illidan", "shear_strike", "Q", "恶魔切斩", "Demon Shear", "point_aoe", "aoe_damage", "physical", "bladestorm",
     M.m_whirlwind, (150, 255, 110), (18, 46, 16), [165, 255, 355, 465], [35] * 4, [7, 6, 5, 4], 4.0, 6.0, {}),
    ("illidan", "flame_crash", "W", "烈焰冲撞", "Flame Crash", "point_aoe", "blink", "fire", "infernal",
     _motif_meteor, (110, 240, 80), (16, 46, 14), [150, 240, 340, 450], [45] * 4, [10, 9, 8, 7], 4.5, 11.0, {}),
    ("illidan", "eye_beam", "E", "邪能眼棱", "Eye Beam", "point_aoe", "aoe_damage", "fire", "fel_flame_nova",
     M.m_lava_burst, (95, 255, 90), (14, 48, 16), [140, 220, 310, 410], [40] * 4, [8, 7, 6, 5], 4.2, 12.0, {"apply_buff": "buff.base.fiery_burn", "buff_duration": 4.0}),
    ("illidan", "metamorphosis", "R", "恶魔变形", "Metamorphosis", "self_buff", "aoe_damage", "shadow", "chaos_bolt",
     M.m_holy_nova, (110, 255, 96), (18, 50, 18), [220, 330, 450, 580], [100] * 4, [24, 21, 18, 15], 6.5, 0.0, {"apply_buff": "buff.wow.avenging", "buff_duration": 10.0}),
    # Kel'Thuzad
    ("kelthuzad", "frost_bolt_volley", "Q", "寒冰箭雨", "Frostbolt Volley", "point_aoe", "aoe_damage", "frost", "blizzard",
     _motif_ice_cube, (115, 205, 255), (16, 34, 66), [145, 225, 315, 415], [40] * 4, [8, 7, 6, 5], 4.5, 12.0, {"apply_buff": "buff.base.frost_slow", "buff_duration": 4.0}),
    ("kelthuzad", "shadow_fissure", "W", "暗影裂隙", "Shadow Fissure", "point_aoe", "aoe_damage", "shadow", "shadow_fury",
     M.m_mind_blast, (180, 80, 255), (34, 10, 60), [180, 275, 380, 500], [50] * 4, [10, 9, 8, 7], 4.5, 12.0, {}),
    ("kelthuzad", "frost_armor_nova", "E", "冰霜护体新星", "Frost Nova Guard", "self_aoe", "aoe_damage", "frost", "frost_shock",
     M.m_frost_shock, (125, 222, 255), (14, 36, 68), [135, 210, 290, 380], [45] * 4, [10, 9, 8, 7], 5.0, 0.0, {"apply_buff": "buff.base.entangled", "buff_duration": 3.0}),
    ("kelthuzad", "lich_king_wrath", "R", "巫妖末日暴雪", "Lich Cataclysm", "point_aoe", "aoe_damage", "frost", "frost_shock",
     _motif_blizzard, (150, 235, 255), (12, 34, 68), [310, 470, 650, 840], [110] * 4, [23, 20, 17, 14], 7.5, 12.0, {}),
    # Kil'jaeden
    ("kiljaeden", "fel_fireball", "Q", "邪能火球", "Fel Fireball", "point_aoe", "aoe_damage", "fire", "chaos_bolt",
     _motif_fireball, (110, 255, 90), (18, 48, 14), [155, 240, 335, 440], [35] * 4, [6, 5.5, 5, 4.5], 4.2, 13.0, {}),
    ("kiljaeden", "flame_hand", "W", "焚天之焰", "Hand of Flame", "self_aoe", "aoe_damage", "fire", "hellfire",
     M.m_fire_storm, (255, 80, 24), (60, 12, 6), [170, 265, 370, 485], [45] * 4, [9, 8, 7, 6], 6.0, 0.0, {}),
    ("kiljaeden", "deceivers_ruse", "E", "欺诈者镜像", "Deceiver's Mirage", "self_buff", "blink", "arcane", "blink",
     M.m_blink, (170, 95, 255), (34, 12, 64), [110, 180, 250, 330], [45] * 4, [12, 10, 8.5, 7], 3.5, 9.0, {}),
    ("kiljaeden", "armageddon", "R", "末日降临", "Armageddon", "point_aoe", "aoe_damage", "fire", "meteor_shower",
     _motif_meteor, (255, 76, 24), (60, 10, 6), [330, 500, 680, 880], [115] * 4, [24, 21, 18, 15], 9.0, 12.0, {}),
    # Archimonde
    ("archimonde", "shadow_charge_bolt", "Q", "暗影冲击", "Shadow Charge", "point_aoe", "dash_knockback", "shadow", "shadow_fury",
     M.m_shadow_bolt, (185, 80, 255), (36, 10, 60), [150, 235, 325, 430], [40] * 4, [8, 7, 6, 5], 4.2, 10.0, {"knockback_dist": 3.0}),
    ("archimonde", "unholy_frenzy", "W", "恶魔狂怒", "Legion Frenzy", "self_buff", "self_buff", "shadow", "bloodlust",
     _motif_bloodlust, (220, 55, 45), (52, 10, 12), [0, 0, 0, 0], [45] * 4, [14, 12, 10, 8], 4.0, 0.0, {"apply_buff": "buff.wow.bloodlust", "buff_duration": 8.0}),
    ("archimonde", "doom_guard_rain", "E", "毁灭守卫天降", "Doom Guard Rain", "point_aoe", "aoe_damage", "fire", "infernal_crash",
     _motif_meteor, (110, 255, 95), (16, 48, 14), [190, 295, 405, 530], [65] * 4, [13, 11, 9.5, 8], 5.5, 12.0, {}),
    ("archimonde", "sargeras_wrath", "R", "萨格拉斯之怒", "Wrath of the Legion", "self_aoe", "aoe_damage", "fire", "fel_flame_nova",
     M.m_rain_of_fire, (110, 255, 90), (16, 48, 14), [330, 500, 690, 890], [115] * 4, [25, 22, 19, 16], 8.5, 0.0, {}),
    # Nefarian
    ("nefarian", "shadow_flame_breath", "Q", "暗影烈焰吐息", "Shadow Flame Breath", "point_aoe", "aoe_damage", "fire", "draconic_breath",
     _motif_fireball, (255, 120, 30), (56, 18, 8), [170, 265, 370, 485], [40] * 4, [8, 7, 6, 5], 5.2, 10.0, {}),
    ("nefarian", "class_call", "W", "龙语惩戒", "Shadow Bolt Volley", "point_aoe", "aoe_damage", "shadow", "shadow_bolt",
     M.m_shadow_bolt, (160, 72, 235), (30, 10, 54), [150, 235, 325, 425], [45] * 4, [9, 8, 7, 6], 4.8, 12.0, {}),
    ("nefarian", "black_dragon_tail", "E", "黑龙之尾扫击", "Tail Sweep", "self_aoe", "dash_knockback", "physical", "war_stomp",
     M.m_war_roar, (240, 120, 40), (54, 22, 8), [140, 220, 305, 400], [45] * 4, [10, 9, 8, 7], 5.2, 0.0, {"knockback_dist": 3.8}),
    ("nefarian", "corrupted_inferno", "R", "黑翼炼狱", "Blackwing Inferno", "self_aoe", "aoe_damage", "fire", "meteor_shower",
     M.m_fire_storm, (255, 108, 26), (58, 16, 6), [310, 480, 660, 850], [110] * 4, [22, 19, 16, 14], 8.2, 0.0, {}),
    # Tichondrius
    ("tichondrius", "carrion_swarm_skill", "Q", "腐臭蜂群", "Carrion Swarm", "point_aoe", "aoe_damage", "shadow", "carrion_swarm",
     _motif_skull, (160, 90, 230), (30, 12, 50), [145, 225, 315, 415], [40] * 4, [8, 7, 6, 5], 5.0, 11.0, {}),
    ("tichondrius", "vampiric_touch_boss", "W", "吸血之触", "Vampiric Touch", "point_aoe", "aoe_damage", "shadow", "shadow_bolt",
     M.m_shadow_bolt_leech, (200, 52, 92), (46, 10, 26), [135, 210, 290, 380], [35] * 4, [7, 6, 5, 4], 4.0, 11.0, {}),
    ("tichondrius", "dark_slumber", "E", "黑暗沉睡", "Crypt Slumber", "point_aoe", "polymorph", "shadow", "polymorph",
     M.m_polymorph, (145, 82, 235), (30, 10, 52), [0, 0, 0, 0], [50] * 4, [12, 10.5, 9, 7.5], 4.0, 10.0, {}),
    ("tichondrius", "nathrezim_apocalypse", "R", "恐惧魔王灭世", "Dreadlord Apocalypse", "self_aoe", "aoe_damage", "shadow", "shadow_fury",
     M.m_war_roar, (165, 68, 235), (32, 10, 56), [300, 460, 640, 830], [110] * 4, [22, 19, 16, 14], 8.0, 0.0, {}),
]

BOSS_SKILL_LABELS = {
    "ability.boss.sulfuras_slam": "萨弗拉斯重击",
    "ability.boss.living_bomb": "活体炸弹",
    "ability.boss.lava_surge": "熔岩喷涌",
    "ability.boss.molten_cataclysm": "熔火灭世",
}


# ===========================================================================
# Legendary Weapons & WoW Item Icons (all 26 wow items)
# ===========================================================================

def _item_frame(inner, border):
    canvas = radial_bg(inner, (14, 12, 20)).convert("RGBA")
    canvas = glow_circle(canvas, (ICON_SIZE * 0.5, ICON_SIZE * 0.5), ICON_SIZE * 0.28, inner, blur=60, strength=0.55)
    layer = rgba_layer()
    return canvas, layer, draw_bevel_frame


def draw_thunderfury(d, S):
    # Windseeker blade: twisting lightning-etched silver blade with lightning glow
    d.polygon([(S * 0.3, S * 0.68), (S * 0.56, S * 0.12), (S * 0.7, S * 0.08), (S * 0.88, S * 0.26), (S * 0.48, S * 0.74)], fill=(205, 235, 255), outline=(45, 78, 115), width=10)
    d.line([(S * 0.38, S * 0.64), (S * 0.8, S * 0.2)], fill=(120, 220, 255), width=16)
    for k in range(5):
        t = k / 4.0
        x, y = S * (0.42 + 0.3 * t), S * (0.6 - 0.36 * t)
        d.line([(x - 30, y + 30), (x + 20, y - 10), (x - 10, y - 40)], fill=(130, 230, 255), width=10)
    d.line([(S * 0.2, S * 0.6), (S * 0.56, S * 0.9)], fill=(235, 195, 95), width=32)
    d.line([(S * 0.34, S * 0.76), (S * 0.14, S * 0.92)], fill=(55, 80, 110), width=30)


def draw_sulfuras_item(d, S):
    _hammer_icon(d, S, head_col=(52, 40, 44), trim_col=(255, 168, 52), glow_col=(255, 96, 20))


def draw_shadowmourne(d, S):
    # Dark purple-black rune axe
    d.line([(S * 0.2, S * 0.88), (S * 0.74, S * 0.16)], fill=(45, 32, 56), width=34)
    pts = [(S * 0.52, S * 0.2), (S * 0.78, S * 0.08), (S * 0.92, S * 0.3), (S * 0.86, S * 0.58), (S * 0.62, S * 0.46), (S * 0.48, S * 0.36)]
    d.polygon(pts, fill=(56, 44, 78), outline=(190, 110, 255), width=12)
    d.line([(S * 0.6, S * 0.28), (S * 0.84, S * 0.34)], fill=(205, 120, 255), width=14)
    _motif_skull_small(d, S, 0.62, 0.34, 90, (255, 120, 230))


def _motif_skull_small(d, S, nx, ny, r, eye_col):
    cx, cy = S * nx, S * ny
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(225, 222, 208), outline=(30, 24, 30), width=6)
    for sx in (-1, 1):
        d.ellipse([cx + sx * r * 0.42 - r * 0.24, cy - r * 0.25, cx + sx * r * 0.42 + r * 0.24, cy + r * 0.25], fill=eye_col)


def draw_crown_item(d, S, col_main, col_trim, gem_col, shape="crown"):
    if shape == "crown":
        pts = [(S * 0.16, S * 0.72), (S * 0.12, S * 0.3), (S * 0.32, S * 0.52), (S * 0.5, S * 0.2),
               (S * 0.68, S * 0.52), (S * 0.88, S * 0.3), (S * 0.84, S * 0.72)]
        d.polygon(pts, fill=col_main, outline=col_trim, width=14)
        d.rectangle([S * 0.16, S * 0.68, S * 0.84, S * 0.8], fill=col_trim)
        d.polygon([(S * 0.5, S * 0.42), (S * 0.6, S * 0.58), (S * 0.5, S * 0.72), (S * 0.4, S * 0.58)], fill=gem_col, outline=(255, 255, 255))
    elif shape == "chest":
        pts = [(S * 0.24, S * 0.16), (S * 0.4, S * 0.1), (S * 0.6, S * 0.1), (S * 0.76, S * 0.16),
               (S * 0.88, S * 0.38), (S * 0.72, S * 0.46), (S * 0.7, S * 0.86), (S * 0.3, S * 0.86), (S * 0.28, S * 0.46), (S * 0.12, S * 0.38)]
        d.polygon(pts, fill=col_main, outline=col_trim, width=14)
        d.rectangle([S * 0.47, S * 0.18, S * 0.53, S * 0.8], fill=col_trim)
        d.rectangle([S * 0.32, S * 0.38, S * 0.68, S * 0.44], fill=col_trim)
    elif shape == "legs":
        pts = [(S * 0.26, S * 0.14), (S * 0.74, S * 0.14), (S * 0.76, S * 0.44), (S * 0.7, S * 0.88),
               (S * 0.54, S * 0.88), (S * 0.5, S * 0.46), (S * 0.46, S * 0.88), (S * 0.3, S * 0.88), (S * 0.24, S * 0.44)]
        d.polygon(pts, fill=col_main, outline=col_trim, width=14)
        d.rectangle([S * 0.26, S * 0.18, S * 0.74, S * 0.26], fill=col_trim)
    elif shape == "boots":
        for ox in (-0.16, 0.14):
            x0 = S * (0.5 + ox)
            pts = [(x0 - 55, S * 0.2), (x0 + 55, S * 0.2), (x0 + 62, S * 0.68), (x0 + 95, S * 0.82), (x0 - 65, S * 0.84)]
            d.polygon(pts, fill=col_main, outline=col_trim, width=10)
    elif shape == "helm_skull":
        _motif_skull(d, S, skull_col=col_main, eye_col=gem_col)
        # Gold horns on skull helm
        for sx in (-1, 1):
            d.polygon([(S * (0.5 + sx * 0.24), S * 0.32), (S * (0.5 + sx * 0.4), S * 0.1), (S * (0.5 + sx * 0.3), S * 0.4)], fill=col_trim)
    elif shape == "shield":
        pts = [(S * 0.2, S * 0.14), (S * 0.8, S * 0.14), (S * 0.78, S * 0.58), (S * 0.5, S * 0.88), (S * 0.22, S * 0.58)]
        d.polygon(pts, fill=col_main, outline=col_trim, width=18)
        _motif_skull_small(d, S, 0.5, 0.44, 95, gem_col)


def draw_potion(d, S, liquid_col, glass_tint=(220, 240, 255)):
    d.rectangle([S * 0.4, S * 0.16, S * 0.6, S * 0.3], fill=glass_tint, outline=(60, 70, 90), width=6)
    d.rectangle([S * 0.36, S * 0.1, S * 0.64, S * 0.18], fill=(176, 112, 52))
    d.ellipse([S * 0.2, S * 0.26, S * 0.8, S * 0.88], fill=(liquid_col[0], liquid_col[1], liquid_col[2], 225), outline=glass_tint, width=14)
    d.arc([S * 0.27, S * 0.33, S * 0.48, S * 0.6], start=130, end=250, fill=(255, 255, 255), width=14)


WOW_ITEM_ICONS = {
    "item.wow.thunderfury": ("thunderfury", draw_thunderfury, "legendary"),
    "item.wow.sulfuras": ("sulfuras", draw_sulfuras_item, "legendary"),
    "item.wow.shadowmourne": ("shadowmourne", draw_shadowmourne, "legendary"),
    "item.wow.frostmourne_mythic": ("frostmourne", _motif_frostmourne, "mythic"),
    "item.wow.corrupted_ashbringer": ("corrupted_ashbringer", lambda d, S: _rune_sword_icon(d, S, (185, 170, 168), (255, 92, 44), (58, 42, 42), (235, 60, 40), skull=True), "legendary"),
    "item.wow.dragonwrath": ("dragonwrath", lambda d, S: draw_weapon_staff_blue(d, S), "legendary"),
    "item.wow.valanyr": ("valanyr", lambda d, S: _hammer_icon(d, S, (235, 198, 96), (255, 232, 140), (120, 210, 255)), "legendary"),
    "item.wow.thoridal": ("thoridal", lambda d, S: draw_bow_icon(d, S), "legendary"),
    "item.wow.judge_helm": ("judge_helm", lambda d, S: draw_crown_item(d, S, (232, 176, 66), (255, 224, 130), (225, 45, 48), "crown"), "epic"),
    "item.wow.judge_chest": ("judge_chest", lambda d, S: draw_crown_item(d, S, (232, 176, 66), (255, 224, 130), (225, 45, 48), "chest"), "epic"),
    "item.wow.judge_legs": ("judge_legs", lambda d, S: draw_crown_item(d, S, (232, 176, 66), (255, 224, 130), (225, 45, 48), "legs"), "epic"),
    "item.wow.judge_boots": ("judge_boots", lambda d, S: draw_crown_item(d, S, (232, 176, 66), (255, 224, 130), (225, 45, 48), "boots"), "epic"),
    "item.wow.nw_crown": ("nw_crown", lambda d, S: draw_crown_item(d, S, (72, 96, 205), (200, 170, 255), (120, 225, 255), "crown"), "epic"),
    "item.wow.nw_robes": ("nw_robes", lambda d, S: draw_crown_item(d, S, (66, 86, 196), (192, 162, 255), (120, 225, 255), "chest"), "epic"),
    "item.wow.dn_helm": ("dn_helm", lambda d, S: draw_crown_item(d, S, (178, 190, 212), (255, 255, 255), (150, 235, 255), "helm_skull"), "epic"),
    "item.wow.dn_chest": ("dn_chest", lambda d, S: draw_crown_item(d, S, (165, 178, 202), (245, 248, 255), (150, 235, 255), "chest"), "epic"),
    "item.wow.dn_shield": ("dn_shield", lambda d, S: draw_crown_item(d, S, (158, 172, 196), (245, 248, 255), (130, 225, 255), "shield"), "epic"),
    "item.wow.trinket_skull_guldan": ("trinket_skull_guldan", lambda d, S: _motif_skull(d, S, (186, 172, 152), (90, 255, 100), aura_col=(35, 115, 42, 120)), "legendary"),
    "item.wow.trinket_dragonspine": ("trinket_dragonspine", lambda d, S: draw_dragon_trinket(d, S), "epic"),
    "item.wow.trinket_deathbringer": ("trinket_deathbringer", lambda d, S: _motif_skull(d, S, (98, 108, 128), (255, 72, 62), aura_col=(50, 20, 28, 150)), "legendary"),
    "item.wow.hearthstone": ("hearthstone", lambda d, S: draw_hearthstone(d, S), "epic"),
    "item.wow.elixir_titans": ("elixir_titans", lambda d, S: draw_potion(d, S, (238, 112, 42)), "epic"),
    "item.wow.potion_invis": ("potion_invis", lambda d, S: draw_potion(d, S, (190, 225, 255), (240, 250, 255)), "epic"),
    "item.wow.potion_invuln": ("potion_invuln", lambda d, S: draw_potion(d, S, (255, 215, 72)), "epic"),
    "item.wow.scroll_bloodlust": ("scroll_bloodlust", lambda d, S: draw_scroll(d, S), "epic"),
    "item.wow.flask_supreme": ("flask_supreme", lambda d, S: draw_potion(d, S, (138, 88, 245)), "epic"),
}

RARITY_BORDER = {
    "legendary": (242, 152, 46),
    "mythic": (220, 92, 255),
    "epic": (182, 92, 248),
    "rare": (64, 148, 255),
}


def draw_weapon_staff_blue(d, S):
    d.line([(S * 0.22, S * 0.92), (S * 0.66, S * 0.22)], fill=(120, 82, 48), width=32)
    cx, cy = S * 0.66, S * 0.22
    d.ellipse([cx - 120, cy - 120, cx + 120, cy + 120], fill=(50, 80, 140), outline=(248, 208, 92), width=24)
    d.ellipse([cx - 62, cy - 62, cx + 62, cy + 62], fill=(120, 225, 255), outline=(255, 255, 255), width=8)
    for a in range(4):
        ang = a * math.pi / 2 + math.pi / 4
        px, py = cx + math.cos(ang) * 130, cy + math.sin(ang) * 130
        d.polygon([(px, py - 34), (px + 34, py), (px, py + 34), (px - 34, py)], fill=(250, 212, 100))


def draw_bow_icon(d, S):
    d.arc([S * 0.18, S * 0.08, S * 0.82, S * 0.92], start=-68, end=68, fill=(255, 208, 92), width=34)
    d.line([(S * 0.45, S * 0.14), (S * 0.45, S * 0.86)], fill=(200, 235, 255), width=8)
    d.line([(S * 0.2, S * 0.52), (S * 0.86, S * 0.52)], fill=(150, 240, 255), width=14)
    d.polygon([(S * 0.9, S * 0.52), (S * 0.76, S * 0.43), (S * 0.76, S * 0.61)], fill=(255, 215, 95))
    for k in range(6):
        a = k * math.pi / 3
        x, y = S * 0.72 + math.cos(a) * 180, S * 0.5 + math.sin(a) * 180
        d.ellipse([x - 10, y - 10, x + 10, y + 10], fill=(220, 245, 255))


def draw_dragon_trinket(d, S):
    # Golden medallion with dragon head silhouette
    d.ellipse([S * 0.14, S * 0.14, S * 0.86, S * 0.86], fill=(70, 44, 24), outline=(248, 204, 84), width=32)
    pts = [(S * 0.34, S * 0.66), (S * 0.3, S * 0.38), (S * 0.46, S * 0.24), (S * 0.72, S * 0.3),
           (S * 0.76, S * 0.42), (S * 0.62, S * 0.48), (S * 0.66, S * 0.66)]
    d.polygon(pts, fill=(248, 196, 78))
    d.polygon([(S * 0.44, S * 0.26), (S * 0.32, S * 0.14), (S * 0.52, S * 0.24)], fill=(255, 232, 130))
    d.ellipse([S * 0.56, S * 0.32, S * 0.64, S * 0.4], fill=(255, 72, 32))


def draw_hearthstone(d, S):
    pts = [(S * 0.5, S * 0.12), (S * 0.8, S * 0.32), (S * 0.76, S * 0.74), (S * 0.5, S * 0.88), (S * 0.24, S * 0.74), (S * 0.2, S * 0.32)]
    d.polygon(pts, fill=(72, 168, 255), outline=(220, 242, 255), width=16)
    d.polygon([(S * 0.5, S * 0.3), (S * 0.64, S * 0.44), (S * 0.54, S * 0.44), (S * 0.62, S * 0.68), (S * 0.36, S * 0.48), (S * 0.47, S * 0.48)], fill=(235, 250, 255))


def draw_scroll(d, S):
    d.rounded_rectangle([S * 0.24, S * 0.18, S * 0.76, S * 0.84], radius=24, fill=(232, 212, 168), outline=(128, 82, 38), width=12)
    d.rectangle([S * 0.18, S * 0.14, S * 0.82, S * 0.24], fill=(158, 102, 48), outline=(80, 48, 20), width=5)
    d.rectangle([S * 0.18, S * 0.78, S * 0.82, S * 0.88], fill=(158, 102, 48), outline=(80, 48, 20), width=5)
    d.ellipse([S * 0.36, S * 0.34, S * 0.64, S * 0.66], fill=(220, 40, 32), outline=(255, 190, 80), width=10)


def make_item_icon(item_id, fn, rarity):
    border = RARITY_BORDER.get(rarity, (220, 160, 60))
    inner = tuple(min(255, int(c * 0.55 + 36)) for c in border)
    canvas = radial_bg(inner, (16, 12, 24)).convert("RGBA")
    canvas = glow_circle(canvas, (ICON_SIZE * 0.5, ICON_SIZE * 0.5), ICON_SIZE * 0.28, inner, blur=60, strength=0.55)
    layer = rgba_layer()
    fn(ImageDraw.Draw(layer), ICON_SIZE)
    canvas = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(canvas, border, gem=border)


def make_boss_emblem(bid, portrait_path):
    """Stylized boss icon using the Boss portrait medallion with unique accent frame (matches unit icon convention)."""
    im = Image.open(portrait_path).convert("RGBA").resize((ICON_SIZE, ICON_SIZE), Image.Resampling.LANCZOS)
    return im


def main():
    from generate_bosses import BOSS_INFO

    icon_dir = ASSETS / "ui/icons"
    fx_dir = ASSETS / "textures/fx"
    fx_dir.mkdir(parents=True, exist_ok=True)

    # 1. Generate 21 new FX flipbooks
    fx_meta = {}
    all_new = {**WOW_MISSING_VFX, **BOSS_SIGNATURE_VFX}
    frames_for_preview = {}
    for name, (label, school) in sorted(all_new.items()):
        meta, frames = generate_one_flipbook(name, fx_dir)
        meta["name_zh"] = label
        meta["school_hint"] = school
        fx_meta[name] = meta
        frames_for_preview[name] = frames
        print(f"[FX] {name} ({label}) generated", flush=True)

    # 2. Generate 34 existing WoW ability skill icons + 32 new Boss skill icons
    skill_icons = {}
    skill_dir = icon_dir / "wow_skills"
    skill_dir.mkdir(parents=True, exist_ok=True)
    for ab_id, (stem, motif, inner, outer, gem) in WOW_ABILITY_ICONS.items():
        im = _make_skill_icon(stem, motif, inner, outer, gem)
        rel = f"ui/icons/wow_skills/{stem}.png"
        im.resize((128, 128), Image.Resampling.LANCZOS).save(ASSETS / rel)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(icon_dir / "wow_skills" / f"{stem}_256.png")
        skill_icons[ab_id] = rel

    boss_skill_icons = {}
    for s in NEW_BOSS_SKILLS:
        bid, suffix, hotkey, name_zh, name_en = s[0], s[1], s[2], s[3], s[4]
        motif, inner, outer = s[9], s[10], s[11]
        ab_id = f"ability.boss.{suffix}"
        im = _make_skill_icon(suffix, motif, inner, outer, gem=False)
        rel = f"ui/icons/wow_skills/{suffix}.png"
        im.resize((128, 128), Image.Resampling.LANCZOS).save(ASSETS / rel)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(ASSETS / f"ui/icons/wow_skills/{suffix}_256.png")
        boss_skill_icons[ab_id] = rel

    # 3. Generate 26 WoW legendary weapon / set / trinket / consumable icons
    item_icons = {}
    item_dir = icon_dir / "wow_items"
    item_dir.mkdir(parents=True, exist_ok=True)
    for item_id, (stem, fn, rarity) in WOW_ITEM_ICONS.items():
        im = make_item_icon(item_id, fn, rarity)
        im.resize((128, 128), Image.Resampling.LANCZOS).save(item_dir / f"{stem}.png")
        im.resize((256, 256), Image.Resampling.LANCZOS).save(item_dir / f"{stem}_256.png")
        item_icons[item_id] = f"ui/icons/wow_items/{stem}.png"

    # 4. Boss unit icons (copy portrait into ui/icons/bosses for standard unit icon lookup)
    boss_icons = {}
    boss_icon_dir = icon_dir / "bosses"
    boss_icon_dir.mkdir(parents=True, exist_ok=True)
    for bid, info in BOSS_INFO.items():
        src = Image.open(ASSETS / f"ui/portraits/{bid}.png").convert("RGBA")
        src.resize((128, 128), Image.Resampling.LANCZOS).save(boss_icon_dir / f"{bid}.png")
        boss_icons[bid] = f"ui/icons/bosses/{bid}.png"

    # 5. Boss Skills & Items overview image (inspect all 66 skill icons + 26 items)
    font_t = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 30)
    font_s = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 19)
    W = 1700
    H = 110 + 8 * 210 + 60 + 4 * 208 + 70 + 2 * 165 + 40
    canvas = Image.new("RGB", (W, H), (20, 24, 34))
    d = ImageDraw.Draw(canvas)
    d.text((28, 20), "魔兽团队副本 Boss 专属资源：8 Boss Q/W/E/R 技能图标 + 橙武套装图标 + 新技能特效", font=font_t, fill=(248, 222, 140))
    # Group 32 boss skills by boss
    by_boss = {}
    for s in NEW_BOSS_SKILLS:
        by_boss.setdefault(s[0], []).append(s)
    y = 86
    for bid, s_list in by_boss.items():
        binfo = BOSS_INFO[bid]
        port = Image.open(ASSETS / f"ui/portraits/{bid}.png").convert("RGBA").resize((112, 112), Image.Resampling.LANCZOS)
        canvas.paste(port, (28, y + 18), port)
        d.text((150, y + 6), f"{binfo['name_zh']}   ({binfo['weapon']})", font=font_s, fill=binfo["accent"])
        for j, s in enumerate(s_list):
            hk, name_zh = s[2], s[3]
            im = Image.open(ASSETS / boss_skill_icons[f"ability.boss.{s[1]}"]).convert("RGBA").resize((136, 136), Image.Resampling.LANCZOS)
            x = 150 + j * 215
            canvas.paste(im, (x, y + 34), im)
            d.rectangle([x + 2, y + 36, x + 34, y + 68], fill=(18, 22, 30))
            d.text((x + 7, y + 38), hk, font=font_s, fill=(255, 220, 100))
            d.text((x, y + 176), name_zh, font=font_s, fill=(238, 242, 248))
        # Also show WoW shared skills panel icons on the right
        y += 210

    d.text((28, y + 4), "经典 WoW 技能图标（34 款，补齐副本与技能书图标）", font=font_t, fill=(248, 222, 140))
    y += 60
    for i, (ab_id, (stem, *_)) in enumerate(WOW_ABILITY_ICONS.items()):
        r, c = divmod(i, 10)
        x = 28 + c * 165
        yy = y + r * 208
        im = Image.open(ASSETS / skill_icons[ab_id]).convert("RGBA").resize((120, 120), Image.Resampling.LANCZOS)
        canvas.paste(im, (x, yy), im)
        d.text((x, yy + 126), stem[:10], font=font_s, fill=(210, 220, 235))
    y += 4 * 208 + 10

    d.text((28, y), "经典橙武 / T2·T3 套装 / 饰品合剂图标（26 件）", font=font_t, fill=(248, 222, 140))
    y += 54
    for i, (iid, (stem, _, rarity)) in enumerate(WOW_ITEM_ICONS.items()):
        r, c = divmod(i, 13)
        x = 28 + c * 127
        yy = y + r * 165
        im = Image.open(ASSETS / item_icons[iid]).convert("RGBA").resize((116, 116), Image.Resampling.LANCZOS)
        canvas.paste(im, (x, yy), im)
        d.text((x, yy + 120), stem[:7], font=font_s, fill=RARITY_BORDER.get(rarity, (230, 210, 160)))
    canvas.save(ASSETS / "previews/boss_2d_overview.png")

    # VFX sheet preview (early/mid/late frames for the 21 new flipbooks)
    V_W, V_H = 4 * 430, 6 * 190
    v_canvas = Image.new("RGB", (V_W, V_H), (22, 28, 40))
    vd = ImageDraw.Draw(v_canvas)
    vf = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 20)
    for i, (name, (label, _)) in enumerate(sorted(all_new.items())):
        r, c = divmod(i, 4)
        x0, y0 = c * 430 + 12, r * 190 + 8
        vd.text((x0, y0), f"{label} ({name})", font=vf, fill=(248, 222, 140))
        for j, fi in enumerate((2, 6, 10)):
            fr = frames_for_preview[name][fi].resize((130, 130), Image.Resampling.LANCZOS)
            tile = Image.new("RGBA", fr.size, (18, 22, 32, 255))
            tile = Image.alpha_composite(tile, fr)
            v_canvas.paste(tile, (x0 + j * 136, y0 + 38))
    v_canvas.save(ASSETS / "previews/boss_vfx_overview.png")

    out_manifest = {
        "fx": fx_meta,
        "skill_icons": skill_icons,
        "boss_skill_icons": boss_skill_icons,
        "item_icons": item_icons,
        "boss_icons": boss_icons,
    }
    (icon_dir / "boss_2d_manifest.json").write_text(json.dumps(out_manifest, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[OK] Wrote {len(fx_meta)} FX sheets, {len(skill_icons)+len(boss_skill_icons)} skill icons, {len(item_icons)} item icons and {len(boss_icons)} boss icons")


if __name__ == "__main__":
    main()
