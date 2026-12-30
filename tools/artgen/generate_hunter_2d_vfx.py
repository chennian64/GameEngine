"""Generate Hunter 2D art (skill/talent/item/set/emblem icons) + 6 signature VFX flipbook sheets
and assets/ui/hunter_art_registry.json aligned with class_art_registry.json conventions.
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from class_icon_motifs import (
    S,
    draw_bevel_frame,
    radial_bg,
    rgba_layer,
    glow_circle,
    regular_poly,
)

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"


# ---------------------------------------------------------------------------
# Skill icon motifs (vector drawing on 512x512 layer)
# ---------------------------------------------------------------------------

def draw_arrow(d, x0, y0, x1, y1, col_shaft, col_head, w_shaft, head_l=0.11, head_w=0.055, fletch=True):
    dx, dy = x1 - x0, y1 - y0
    ln = math.hypot(dx, dy) or 1.0
    ux, uy = dx / ln, dy / ln
    px, py = -uy, ux
    bx, by = x1 - ux * head_l * S, y1 - uy * head_l * S
    d.line([(x0, y0), (bx, by)], fill=col_shaft, width=int(w_shaft * S))
    d.polygon([(x1, y1), (bx + px * head_w * S, by + py * head_w * S), (bx - px * head_w * S, by - py * head_w * S)],
              fill=col_head, outline=(255, 255, 255))
    if fletch:
        for t_f in (0.06, 0.13):
            fx, fy = x0 + ux * ln * t_f, y0 + uy * ln * t_f
            for sgn in (-1, 1):
                d.polygon([(fx, fy), (fx - ux * 0.05 * S + sgn * px * 0.05 * S, fy - uy * 0.05 * S + sgn * py * 0.05 * S),
                           (fx - ux * 0.06 * S, fy - uy * 0.06 * S)], fill=(236, 244, 230))


def m_aimed_shot(d, S):
    # Golden crosshair target + blazing emerald-tipped piercing arrow driving straight through center
    cx, cy = S * 0.5, S * 0.5
    for r, col, w in ((0.34, (245, 206, 86), 0.028), (0.23, (110, 235, 150), 0.018), (0.10, (245, 206, 86), 0.014)):
        d.ellipse([cx - S * r, cy - S * r, cx + S * r, cy + S * r], outline=col, width=int(S * w))
    for a in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
        d.line([(cx + math.cos(a) * S * 0.26, cy + math.sin(a) * S * 0.26),
                (cx + math.cos(a) * S * 0.42, cy + math.sin(a) * S * 0.42)], fill=(255, 226, 120), width=int(S * 0.026))
    # Speed trails
    for off in (-0.06, 0.0, 0.06):
        d.line([(S * 0.08, S * (0.86 + off)), (S * 0.46, S * (0.56 + off * 0.5))], fill=(110, 240, 165), width=int(S * 0.014))
    draw_arrow(d, S * 0.16, S * 0.84, S * 0.78, S * 0.2, (228, 184, 92), (110, 255, 165), 0.032, 0.14, 0.075)
    d.ellipse([cx - S * 0.045, cy - S * 0.045, cx + S * 0.045, cy + S * 0.045], fill=(255, 255, 230))


def m_multi_shot(d, S):
    # Five parallel fan of fletched arrows fanning out from bottom-left quiver arc
    for i, ang in enumerate((-0.95, -0.62, -0.30, 0.02)):
        pass
    base_x, base_y = S * 0.14, S * 0.86
    for ang, ln in ((-0.98, 0.82), (-0.70, 0.86), (-0.44, 0.84), (-0.18, 0.8)):
        ex = base_x + math.cos(ang) * ln * S
        ey = base_y + math.sin(ang) * ln * S
        draw_arrow(d, base_x, base_y, ex, ey, (220, 178, 92), (140, 245, 165), 0.022, 0.1, 0.05)
    # Bright arc of loosed volley
    d.arc([S * 0.22, S * 0.1, S * 0.96, S * 0.84], start=180, end=285, fill=(150, 255, 185), width=int(S * 0.018))


def m_freezing_trap(d, S):
    # Frost iron jaw-trap open beneath hexagonal ice rune crystal
    cx, cy = S * 0.5, S * 0.6
    for jx in (-0.22, 0.22):
        bx = cx + jx * S
        d.arc([bx - S * 0.16, cy - S * 0.22, bx + S * 0.16, cy + S * 0.16], start=0, end=360,
              fill=(148, 210, 238), width=int(S * 0.038))
        for k in range(5):
            a = math.pi * (0.12 + 0.19 * k) + (0 if jx < 0 else math.pi)
            tx = bx + math.cos(a + math.pi / 2) * S * 0.14
            ty = cy - S * 0.03 + math.sin(a + math.pi / 2) * S * 0.18
            d.polygon([(tx - 12, ty), (tx + 12, ty), (tx, ty - 34)], fill=(225, 248, 255))
    d.rounded_rectangle([cx - S * 0.16, cy + S * 0.04, cx + S * 0.16, cy + S * 0.13], radius=12,
                        fill=(72, 108, 132), outline=(210, 240, 255), width=5)
    # Ice crystal above trap
    pts = regular_poly(cx, S * 0.34, S * 0.2, 6, math.pi / 6)
    d.polygon(pts, fill=(96, 214, 255), outline=(240, 252, 255))
    d.polygon(regular_poly(cx, S * 0.34, S * 0.11, 6, math.pi / 6), fill=(225, 250, 255))
    for a in np.linspace(0, 2 * math.pi, 7)[:-1]:
        d.line([(cx + math.cos(a) * S * 0.22, S * 0.34 + math.sin(a) * S * 0.22),
                (cx + math.cos(a) * S * 0.33, S * 0.34 + math.sin(a) * S * 0.33)], fill=(180, 244, 255), width=int(S * 0.02))


def m_call_pet(d, S):
    # Howling frost saber wolf emblem inside nature-green summoning ring + paw print
    cx, cy = S * 0.5, S * 0.48
    d.ellipse([cx - S * 0.36, cy - S * 0.36, cx + S * 0.36, cy + S * 0.36], outline=(110, 238, 150), width=int(S * 0.028))
    d.ellipse([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], outline=(64, 164, 112), width=int(S * 0.012))
    # Wolf head silhouette facing 3/4 left
    wolf = [(0.28, 0.36), (0.36, 0.2), (0.43, 0.31), (0.55, 0.29), (0.66, 0.18), (0.72, 0.38),
            (0.76, 0.52), (0.66, 0.68), (0.48, 0.74), (0.32, 0.64), (0.25, 0.5)]
    d.polygon([(S * x, S * y) for x, y in wolf], fill=(178, 224, 248), outline=(42, 92, 126))
    d.polygon([(S * 0.62, S * 0.47), (S * 0.8, S * 0.53), (S * 0.66, S * 0.6)], fill=(216, 240, 252), outline=(42, 92, 126))
    d.polygon([(S * 0.79, S * 0.52), (S * 0.83, S * 0.54), (S * 0.79, S * 0.57)], fill=(24, 38, 52))
    d.polygon([(S * 0.55, S * 0.44), (S * 0.63, S * 0.43), (S * 0.6, S * 0.48)], fill=(70, 255, 255))
    # Paw print accent bottom-left
    px, py = S * 0.28, S * 0.79
    d.ellipse([px - S * 0.05, py - S * 0.04, px + S * 0.05, py + S * 0.045], fill=(130, 248, 170))
    for ox, oy in ((-0.065, -0.055), (-0.02, -0.075), (0.025, -0.075), (0.068, -0.055)):
        d.ellipse([px + ox * S - 9, py + oy * S - 9, px + ox * S + 9, py + oy * S + 9], fill=(130, 248, 170))


def m_bestial_wrath(d, S):
    # Savage crimson beast claw marks slashing over roaring golden-rune crest
    cx, cy = S * 0.5, S * 0.5
    d.polygon(regular_poly(cx, cy, S * 0.34, 7, -math.pi / 2), fill=(128, 26, 20), outline=(255, 176, 70))
    # Beast eye flare in center
    d.polygon([(S * 0.28, S * 0.5), (S * 0.5, S * 0.38), (S * 0.72, S * 0.5), (S * 0.5, S * 0.58)], fill=(255, 230, 120))
    d.ellipse([cx - S * 0.04, S * 0.42, cx + S * 0.04, S * 0.58], fill=(200, 20, 16))
    for i, off in enumerate((-0.18, 0.0, 0.18)):
        x0 = S * (0.24 + off)
        d.line([(x0 + S * 0.18, S * 0.1), (x0 - S * 0.1, S * 0.9)], fill=(255, 72, 40), width=int(S * 0.065))
        d.line([(x0 + S * 0.18, S * 0.1), (x0 - S * 0.1, S * 0.9)], fill=(255, 226, 160), width=int(S * 0.022))


def m_disengage(d, S):
    # Leaping ranger silhouette with swept wind ribbons & backward vault arc
    cx, cy = S * 0.55, S * 0.44
    for r, a0, a1 in ((0.38, 15, 210), (0.29, 30, 220)):
        d.arc([S * (0.5 - r), S * (0.56 - r), S * (0.5 + r), S * (0.56 + r)], start=a0, end=a1,
              fill=(132, 236, 186), width=int(S * 0.03))
    # Leaping archer figure with bow arc
    d.ellipse([cx - S * 0.05, cy - S * 0.2, cx + S * 0.05, cy - S * 0.1], fill=(242, 214, 132))
    d.line([(cx, cy - S * 0.1), (cx - S * 0.08, cy + S * 0.08)], fill=(212, 240, 196), width=int(S * 0.055))
    d.line([(cx - S * 0.06, cy - S * 0.06), (cx + S * 0.12, cy - S * 0.12)], fill=(212, 240, 196), width=int(S * 0.038))
    d.line([(cx - S * 0.08, cy + S * 0.08), (cx - S * 0.24, cy + S * 0.16), (cx - S * 0.32, cy + S * 0.08)], fill=(212, 240, 196), width=int(S * 0.04))
    d.line([(cx - S * 0.08, cy + S * 0.08), (cx + S * 0.02, cy + S * 0.22), (cx + S * 0.14, cy + S * 0.24)], fill=(212, 240, 196), width=int(S * 0.04))
    # Bow curve held in front
    d.arc([cx - S * 0.06, cy - S * 0.3, cx + S * 0.32, cy + S * 0.16], start=250, end=110, fill=(250, 196, 88), width=int(S * 0.026))
    # Backward motion arrow
    d.polygon([(S * 0.14, S * 0.74), (S * 0.28, S * 0.64), (S * 0.28, S * 0.84)], fill=(150, 255, 190))


def t_hunter_mm(d, S):
    # Golden hawk-eye reticle with arrow piercing bullseye
    cx, cy = S * 0.5, S * 0.5
    d.polygon(regular_poly(cx, cy, S * 0.37, 6, math.pi / 6), outline=(255, 214, 110), fill=(26, 74, 48))
    for r in (0.26, 0.16, 0.07):
        d.ellipse([cx - S * r, cy - S * r, cx + S * r, cy + S * r], outline=(255, 220, 120), width=int(S * 0.025))
    draw_arrow(d, S * 0.24, S * 0.78, S * 0.74, S * 0.24, (255, 210, 110), (255, 248, 210), 0.032, 0.13, 0.07)


def t_hunter_bm(d, S):
    # Beast paw crest crowned with fangs inside emerald-gold ring
    cx, cy = S * 0.5, S * 0.56
    d.polygon(regular_poly(cx, S * 0.5, S * 0.38, 8, math.pi / 8), fill=(32, 92, 48), outline=(255, 210, 100))
    d.ellipse([cx - S * 0.13, cy - S * 0.09, cx + S * 0.13, cy + S * 0.13], fill=(246, 204, 96))
    for ox, oy in ((-0.16, -0.11), (-0.055, -0.2), (0.055, -0.2), (0.16, -0.11)):
        d.ellipse([cx + ox * S - S * 0.05, cy + oy * S - S * 0.05, cx + ox * S + S * 0.05, cy + oy * S + S * 0.05],
                  fill=(255, 222, 122))
        d.polygon([(cx + ox * S - 10, cy + oy * S - 12), (cx + ox * S + 10, cy + oy * S - 12), (cx + ox * S, cy + oy * S - 34)],
                  fill=(255, 250, 220))


def draw_bow_icon(d, S, limb_col, trim_col, gem_col, dark_col=(70, 42, 22)):
    # Elegant recurve longbow curved across icon + string + nocked glowing arrow
    # Spine in (x,y): curve from bottom-left (0.22,0.9) sweeping to (0.62,0.5) to (0.78,0.1)
    curve = [(S * 0.20, S * 0.88), (S * 0.34, S * 0.72), (S * 0.44, S * 0.56), (S * 0.46, S * 0.50),
             (S * 0.50, S * 0.42), (S * 0.64, S * 0.26), (S * 0.80, S * 0.12)]
    d.line(curve, fill=dark_col, width=int(S * 0.075), joint="curve")
    d.line(curve, fill=limb_col, width=int(S * 0.05), joint="curve")
    # Gold bands & emerald gems
    for px, py in ((0.34, 0.72), (0.46, 0.5), (0.64, 0.26)):
        d.ellipse([S * px - S * 0.04, S * py - S * 0.04, S * px + S * 0.04, S * py + S * 0.04],
                  fill=gem_col if px != 0.46 else trim_col, outline=(255, 248, 220))
    # Taut string between tips
    d.line([(S * 0.2, S * 0.88), (S * 0.28, S * 0.5), (S * 0.8, S * 0.12)], fill=(240, 246, 232), width=int(S * 0.012))
    # Nocked arrow pointing upper-right
    draw_arrow(d, S * 0.28, S * 0.5, S * 0.88, S * 0.34, (214, 178, 102), gem_col, 0.022, 0.11, 0.05)


def draw_hunter_armor(d, S, slot, style):
    # Dragonstalker mail palette: deep emerald dragonscale, dark chainmail, burnished gold, crimson dragon gem
    c_main = (46, 118, 74)
    c_dark = (22, 64, 40)
    c_mail = (112, 144, 126)
    c_trim = (230, 184, 76)
    c_gem = (68, 236, 134)
    if slot == "head":
        # Curved dragon horns + dragonscale helm dome + emerald slit visor + cheek guards
        for sx in (-1, 1):
            pts = [(S * (0.5 + sx * 0.22), S * 0.34), (S * (0.5 + sx * 0.38), S * 0.2), (S * (0.5 + sx * 0.4), S * 0.06)]
            d.line(pts, fill=(238, 228, 200), width=int(S * 0.06), joint="curve")
            d.line(pts, fill=(200, 182, 140), width=int(S * 0.03), joint="curve")
        d.pieslice([S * 0.22, S * 0.18, S * 0.78, S * 0.86], start=180, end=360, fill=c_main, outline=c_trim, width=8)
        d.rectangle([S * 0.22, S * 0.5, S * 0.3, S * 0.82], fill=c_main, outline=c_trim, width=4)
        d.rectangle([S * 0.7, S * 0.5, S * 0.78, S * 0.82], fill=c_main, outline=c_trim, width=4)
        d.polygon([(S * 0.26, S * 0.45), (S * 0.74, S * 0.45), (S * 0.7, S * 0.53), (S * 0.3, S * 0.53)], fill=(36, 52, 44), outline=c_trim)
        d.ellipse([S * 0.34, S * 0.47, S * 0.41, S * 0.51], fill=c_gem)
        d.ellipse([S * 0.59, S * 0.47, S * 0.66, S * 0.51], fill=c_gem)
        d.polygon(regular_poly(S * 0.5, S * 0.34, S * 0.07, 4, 0), fill=(240, 72, 56), outline=c_trim)
        # Chainmail neck drape
        for r in range(3):
            for c in range(6):
                x = S * (0.3 + c * 0.08) + (S * 0.04 if r % 2 else 0)
                y = S * (0.68 + r * 0.055)
                d.arc([x - 13, y - 13, x + 13, y + 13], 0, 180, fill=c_mail, width=4)
    elif slot == "chest":
        # Pauldrons with white dragon spikes + scale cuirass + tabard
        for sx in (-1, 1):
            px = S * (0.5 + sx * 0.29)
            d.ellipse([px - S * 0.14, S * 0.14, px + S * 0.14, S * 0.38], fill=c_main, outline=c_trim, width=8)
            d.polygon([(px, S * 0.16), (px + sx * S * 0.08, S * 0.02), (px + sx * S * 0.07, S * 0.2)], fill=(240, 230, 204), outline=(130, 116, 90))
        d.polygon([(S * 0.31, S * 0.2), (S * 0.69, S * 0.2), (S * 0.78, S * 0.45), (S * 0.73, S * 0.84),
                   (S * 0.27, S * 0.84), (S * 0.22, S * 0.45)], fill=c_main, outline=c_dark, width=8)
        for r in range(6):
            for c in range(6):
                x = S * (0.31 + c * 0.075) + (S * 0.035 if r % 2 else 0)
                y = S * (0.28 + r * 0.06)
                d.arc([x - 14, y - 14, x + 14, y + 14], 0, 180, fill=c_mail, width=3)
        d.polygon([(S * 0.42, S * 0.2), (S * 0.58, S * 0.2), (S * 0.6, S * 0.84), (S * 0.4, S * 0.84)], fill=(26, 90, 52), outline=c_trim)
        d.rectangle([S * 0.27, S * 0.54, S * 0.73, S * 0.6], fill=(72, 44, 24), outline=c_trim)
        d.ellipse([S * 0.44, S * 0.34, S * 0.56, S * 0.46], fill=c_gem, outline=c_trim, width=6)
    elif slot == "legs":
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.09, S * 0.14), (lx + S * 0.09, S * 0.14), (lx + S * 0.08, S * 0.86), (lx - S * 0.08, S * 0.86)],
                      fill=c_mail, outline=c_dark, width=6)
            d.polygon([(lx - S * 0.095, S * 0.16), (lx + S * 0.095, S * 0.16), (lx + S * 0.07, S * 0.46), (lx, S * 0.54), (lx - S * 0.07, S * 0.46)],
                      fill=c_main, outline=c_trim, width=5)
            d.rectangle([lx - S * 0.085, S * 0.13, lx + S * 0.085, S * 0.2], fill=c_trim)
            for yy in (0.62, 0.72):
                d.rectangle([lx - S * 0.08, S * yy, lx + S * 0.08, S * (yy + 0.04)], fill=c_main, outline=c_trim)
    else:  # feet / boots
        for sx in (-1, 1):
            bx = S * (0.5 + sx * 0.14)
            d.rounded_rectangle([bx - S * 0.075, S * 0.16, bx + S * 0.075, S * 0.7], radius=20, fill=c_main, outline=c_dark, width=6)
            d.rectangle([bx - S * 0.08, S * 0.15, bx + S * 0.08, S * 0.23], fill=c_trim)
            d.polygon([(bx - S * 0.085, S * 0.4), (bx + S * 0.085, S * 0.4), (bx + S * 0.06, S * 0.56), (bx - S * 0.06, S * 0.56)],
                      fill=c_mail, outline=c_trim)
            toe_x = bx + sx * S * 0.07
            d.polygon([(bx - S * 0.075, S * 0.66), (bx + S * 0.075, S * 0.66), (toe_x + S * 0.065, S * 0.82), (toe_x - S * 0.065, S * 0.82)],
                      fill=c_main, outline=c_trim, width=5)


def draw_hunter_emblem(d, S):
    # Golden dragon horn ring + crossed hunter bow and arrow
    cx, cy = S * 0.5, S * 0.5
    for r, col, w in ((0.38, (232, 188, 80), 0.034), (0.32, (36, 112, 64), 0.024)):
        d.ellipse([cx - S * r, cy - S * r, cx + S * r, cy + S * r], outline=col, width=int(S * w))
    # Horns left/right
    for sx in (-1, 1):
        d.arc([cx + (sx * 0.12 - 0.24) * S, cy - S * 0.36, cx + (sx * 0.12 + 0.24) * S, cy + S * 0.28],
              start=200 if sx < 0 else -20, end=340 if sx < 0 else 120, fill=(238, 224, 186), width=int(S * 0.05))
    draw_bow_icon(d, S, (236, 190, 88), (248, 216, 110), (86, 245, 152), dark_col=(30, 74, 44))


# ---------------------------------------------------------------------------
# VFX flipbook frame synthesis (256x256 per frame, 4x4 sheet)
# ---------------------------------------------------------------------------

def _seg_dist(px, py, x0, y0, x1, y1):
    dx, dy = x1 - x0, y1 - y0
    l2 = dx * dx + dy * dy + 1e-9
    t = np.clip(((px - x0) * dx + (py - y0) * dy) / l2, 0.0, 1.0)
    return np.sqrt((px - (x0 + t * dx)) ** 2 + (py - (y0 + t * dy)) ** 2)


def hunter_vfx_frame(name: str, u: float, rng: np.random.Generator, spark_dirs):
    N = 256
    yy, xx = np.mgrid[0:N, 0:N].astype(np.float32) / (N - 1)
    dx, dy = xx - 0.5, yy - 0.5
    rr = np.sqrt(dx * dx + dy * dy) * 2.0
    ang = np.arctan2(dy, dx)
    R_c, G_c, B_c, A = np.zeros_like(rr), np.zeros_like(rr), np.zeros_like(rr), np.zeros_like(rr)

    def emit(r, g, b, a):
        nonlocal R_c, G_c, B_c, A
        w = np.clip(a, 0.0, 1.0)
        cur_a = np.clip(A, 0.0, 1.0)
        out_a = w + cur_a * (1.0 - w)
        R_c = (r * w + R_c * cur_a * (1.0 - w)) / np.maximum(out_a, 1e-4)
        G_c = (g * w + G_c * cur_a * (1.0 - w)) / np.maximum(out_a, 1e-4)
        B_c = (b * w + B_c * cur_a * (1.0 - w)) / np.maximum(out_a, 1e-4)
        A = out_a

    fade = max(0.0, 1.0 - u) ** 0.85
    if name == "hunter_aimed_shot":
        # Golden-emerald piercing power shot: reticle lock flash -> concentrated lance beam + shattering gold shards
        if u < 0.35:
            k = u / 0.35
            ring = np.exp(-((rr - (0.75 - 0.55 * k)) ** 2) / 0.004) * (1 - k)
            spokes = (np.exp(-(dx ** 2) / 0.0008) * (np.abs(dy) < 0.6) + np.exp(-(dy ** 2) / 0.0008) * (np.abs(dx) < 0.6)) * (1 - k) * 0.8
            v = ring * 1.4 + spokes
            emit(220 * np.clip(v, 0, 1), 255 * np.clip(v, 0, 1), 140 * np.clip(v, 0, 1), np.clip(v, 0, 1))
        beam_u = np.clip((u - 0.28) / 0.5, 0, 1)
        axis_d = _seg_dist(dx, dy, -0.95, 0.78, 0.95, -0.78)
        along = (dx * 0.707 + dy * (-0.707))
        lance = np.exp(-(axis_d ** 2) / (0.0006 + 0.006 * (1 - beam_u))) * (np.abs(along) < 1.3) * math.sin(math.pi * beam_u) * 1.8
        glow_l = np.exp(-(axis_d ** 2) / 0.03) * math.sin(math.pi * beam_u) * 0.55
        burst = np.exp(-(rr ** 2) / (0.02 + 0.18 * u)) * math.sin(math.pi * min(1.0, u * 2.5)) * 1.4
        emit(140 * lance + 230 * glow_l + 255 * burst, 250 * lance + 255 * glow_l + 210 * burst,
             110 * lance + 120 * glow_l + 120 * burst, np.clip(lance + glow_l + burst, 0, 1))
        # Flying razor splinters
        for i in range(14):
            a_k = spark_dirs[i % len(spark_dirs)] + i * 0.45
            r_k = 0.1 + 1.1 * beam_u * (0.6 + 0.4 * ((i * 37) % 11) / 11)
            xk, yk = math.cos(a_k) * r_k * 0.5, math.sin(a_k) * r_k * 0.5
            d_seg = _seg_dist(dx, dy, xk, yk, xk + math.cos(a_k) * 0.09, yk + math.sin(a_k) * 0.09)
            sp = np.exp(-(d_seg ** 2) / 0.00018) * fade * 1.5
            emit(255 * sp, 235 * sp, 130 * sp, np.clip(sp, 0, 1))

    elif name == "hunter_multi_shot":
        # Fan of 5 luminous arrows sweeping outward in a broad arc
        prog = min(1.0, u / 0.88)
        env = math.sin(math.pi * min(1.0, u * 1.08)) ** 0.45
        for i, a_k in enumerate((-2.05, -1.64, -1.23, -0.82, -0.41)):
            dist_k = 0.12 + 0.78 * prog * (0.94 + 0.04 * (i % 2))
            hx = math.cos(a_k) * dist_k * 0.5
            hy = math.sin(a_k) * dist_k * 0.5
            tx, ty = hx - math.cos(a_k) * 0.42, hy - math.sin(a_k) * 0.42
            trail = _seg_dist(dx, dy, tx, ty, hx, hy)
            tip = np.sqrt((dx - hx) ** 2 + (dy - hy) ** 2)
            t_glow = np.exp(-(trail ** 2) / 0.0016) * 0.95
            head = np.exp(-(tip ** 2) / 0.0018) * 1.8
            v = (t_glow * fade + head * fade)
            emit(170 * t_glow * env + 255 * head * env, 245 * (t_glow + head) * env,
                 130 * t_glow * env + 210 * head * env, np.clip((t_glow + head) * env * 1.3, 0, 1))
        # Initial bowstring release ring
        if u < 0.35:
            r_ring = 0.1 + u * 1.4
            ring = np.exp(-((rr - r_ring) ** 2) / 0.005) * (1 - u / 0.35)
            emit(255 * ring, 240 * ring, 160 * ring, np.clip(ring, 0, 1))

    elif name == "hunter_freezing_trap":
        # Arcane-frost hexagonal rune trap snapping shut in a shattering ice nova
        snap = min(1.0, u / 0.3)
        R0 = 0.25 + 0.55 * (1 - snap) ** 2 + 0.15 * max(0.0, u - 0.3)
        hex_d = np.abs(np.cos(ang)) * rr * np.sqrt(3) * 0.5 + np.abs(np.sin(ang) * rr) * 0.5
        hex_ring = np.exp(-((hex_d - R0) ** 2) / 0.002) * (0.6 + 0.4 * math.sin(u * 40)) * fade * 1.5
        inner_ring = np.exp(-((rr - R0 * 0.62) ** 2) / 0.002) * fade
        ice_crystals = np.power(np.maximum(0.0, np.cos(ang * 8 + u * 2.5)), 40) * np.exp(-((rr - 0.42) ** 2) / 0.025) * math.sin(math.pi * u) * 2.0
        snow = np.zeros_like(rr)
        for i in range(28):
            a_k = (i * 2.39996) + u * 0.8
            r_k = (0.15 + 0.85 * ((i * 53) % 17) / 17.0) * (0.4 + 0.6 * u)
            xk, yk = math.cos(a_k) * r_k * 0.5, math.sin(a_k) * r_k * 0.5
            snow += np.exp(-((dx - xk) ** 2 + (dy - yk) ** 2) / 0.00022) * fade * 1.2
        emit(110 * hex_ring + 190 * inner_ring + 170 * ice_crystals + 200 * snow,
             215 * hex_ring + 240 * inner_ring + 240 * ice_crystals + 245 * snow,
             255 * np.clip(hex_ring + inner_ring + ice_crystals + snow, 0, 1),
             np.clip(hex_ring + inner_ring + ice_crystals + snow, 0, 1))

    elif name == "hunter_call_pet":
        # Emerald-nature & frost summoning circle with twin spirals and rising spirit motes
        swirl = np.sin(ang * 3.0 - u * 14.0 + rr * 9.0) * 0.5 + 0.5
        portal = np.exp(-((rr - (0.72 - 0.25 * u)) ** 2) / 0.004) * 1.6
        vortex = swirl * np.exp(-(rr ** 2) / 0.28) * (1 - u * 0.7) * 0.9
        leaves = np.zeros_like(rr)
        for i in range(32):
            a_k = i * 2.399 + u * 5.0
            r_k = 0.1 + 0.65 * (1 - u * 0.7) * ((i * 31) % 13) / 13.0
            xk, yk = math.cos(a_k) * r_k, math.sin(a_k) * r_k - u * 0.55
            leaves += np.exp(-((dx - xk) ** 2 + (dy - yk) ** 2) / 0.0003) * fade * 1.4
        emit(90 * portal + 90 * vortex + 160 * leaves, 250 * portal + 210 * vortex + 255 * leaves,
             150 * portal + 190 * vortex + 240 * leaves, np.clip(portal + vortex + leaves, 0, 1))

    elif name == "hunter_bestial_wrath":
        # Crimson beast-fury eruption: jagged claw-rift shockwaves + ember spray + golden core flare
        jag = 1.0 + 0.16 * np.sin(ang * 9 + u * 6) + 0.1 * np.cos(ang * 15 - u * 8)
        for k in range(3):
            uk = u * 1.6 - k * 0.28
            if 0.0 < uk < 1.0:
                rk = (0.15 + 0.9 * uk) * jag
                w = np.exp(-((rr - rk) ** 2) / (0.003 + 0.006 * (1 - uk))) * (1 - uk) * 1.6
                emit(255 * w, (55 + 90 * k) * w, 30 * w, np.clip(w, 0, 1))
        # Three claw slash streaks
        claw_a = np.zeros_like(rr)
        for off in (-0.22, 0.0, 0.22):
            dd = _seg_dist(dx, dy, -0.35 + off, -0.85, 0.25 + off, 0.85)
            claw_a += np.exp(-(dd ** 2) / 0.0006) * math.sin(math.pi * min(1.0, u * 1.5)) * 1.5
        emit(255 * claw_a, 190 * claw_a, 90 * claw_a, np.clip(claw_a, 0, 1))
        # Outward spray of crimson-gold embers across mid-late frames
        embers = np.zeros_like(rr)
        for i in range(36):
            a_k = i * 2.39996 + u * 1.6
            r_k = 0.12 + 0.85 * (u ** 0.65) * (((i * 29) % 19) / 19.0)
            xk, yk = math.cos(a_k) * r_k, math.sin(a_k) * r_k
            embers += np.exp(-((dx - xk) ** 2 + (dy - yk) ** 2) / 0.00055) * max(0.0, 1 - u * 1.05) * 1.4
        emit(255 * embers, 115 * embers, 45 * embers, np.clip(embers, 0, 1))
        core = np.exp(-(rr ** 2) / 0.08) * max(0.0, 1 - u * 2.0)
        emit(255 * core, 120 * core, 40 * core, np.clip(core, 0, 1))

    elif name == "hunter_disengage":
        # Whirling wind cyclone ring + darting green-gold motion streaks & swirling leaves
        spiral = np.power(np.maximum(0.0, np.cos(ang * 4.0 - rr * 9.0 + u * 16.0)), 6) * np.exp(-((rr - 0.52) ** 2) / 0.06)
        ring = np.exp(-((rr - (0.25 + 0.6 * u)) ** 2) / 0.004) * fade * 0.9
        streaks = np.zeros_like(rr)
        for i in range(16):
            a_k = i * math.pi / 8 + u * 1.4
            r0 = 0.2 + 0.5 * u
            x0, y0 = math.cos(a_k) * r0 * 0.5, math.sin(a_k) * r0 * 0.5
            x1, y1 = math.cos(a_k) * (r0 + 0.4) * 0.5, math.sin(a_k) * (r0 + 0.4) * 0.5
            ds = _seg_dist(dx, dy, x0, y0, x1, y1)
            streaks += np.exp(-(ds ** 2) / 0.0002) * fade * 1.2
        emit(130 * spiral + 180 * ring + 200 * streaks, 245 * np.clip(spiral + ring + streaks, 0, 1),
             170 * spiral + 210 * ring + 170 * streaks, np.clip(spiral * 1.1 + ring + streaks, 0, 1))

    rgba = np.stack([np.clip(R_c, 0, 255), np.clip(G_c, 0, 255), np.clip(B_c, 0, 255), np.clip(A, 0, 1) * 255], axis=-1)
    return np.clip(rgba, 0, 255).astype(np.uint8)


def build_icon(motif, inner, outer, border=None):
    canvas = radial_bg(inner, outer).convert("RGBA")
    canvas = glow_circle(canvas, (S * 0.5, S * 0.5), S * 0.3, inner, blur=60, strength=0.6)
    layer = rgba_layer()
    motif(ImageDraw.Draw(layer), S)
    canvas = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(canvas, border or tuple(min(255, int(c * 1.2)) for c in inner))


def main():
    fx_dir = ASSETS / "textures" / "fx"
    fx_dir.mkdir(parents=True, exist_ok=True)
    sk_dir = ASSETS / "ui" / "icons" / "hunter_skills"
    it_dir = ASSETS / "ui" / "icons" / "hunter_items"
    tal_dir = ASSETS / "ui" / "icons" / "talents"
    set_dir = ASSETS / "ui" / "icons" / "sets"
    cls_dir = ASSETS / "ui" / "icons" / "classes"
    for d in (sk_dir, it_dir, tal_dir, set_dir, cls_dir):
        d.mkdir(parents=True, exist_ok=True)

    # --- 1. Six signature VFX sheets ---
    fx_keys = [
        "hunter_aimed_shot", "hunter_multi_shot", "hunter_freezing_trap",
        "hunter_call_pet", "hunter_bestial_wrath", "hunter_disengage",
    ]
    fx_manifest = {}
    N = 256
    spark_dirs = np.linspace(0, 2 * math.pi, 24, endpoint=False)
    for fk in fx_keys:
        rng = np.random.default_rng(7000 + sum(ord(c) for c in fk))
        sheet = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
        for f in range(16):
            arr = hunter_vfx_frame(fk, f / 15.0, rng, spark_dirs)
            sheet.paste(Image.fromarray(arr, mode="RGBA"), ((f % 4) * N, (f // 4) * N))
        rel = f"textures/fx/{fk}_sheet.png"
        sheet.save(ASSETS / rel)
        fx_manifest[fk] = {"sheet": rel, "frame_width": 256, "frame_height": 256, "cols": 4, "rows": 4, "fps": 30}
        print(f"[OK] FX sheet {rel}")

    # --- 2. Skill icons (all 6 hunter abilities) ---
    skill_defs = [
        ("Q", "瞄准射击", "ability.hunter.aimed_shot", "aimed_shot", m_aimed_shot, (96, 190, 96), (16, 48, 22)),
        ("W", "多重射击", "ability.hunter.multi_shot", "multi_shot", m_multi_shot, (64, 168, 110), (12, 44, 28)),
        ("E", "冰冻陷阱", "ability.hunter.freezing_trap", "freezing_trap", m_freezing_trap, (48, 156, 214), (10, 32, 68)),
        ("R", "召唤战宠", "ability.hunter.call_pet", "call_pet", m_call_pet, (56, 178, 116), (10, 48, 30)),
        ("F", "狂野怒火", "ability.hunter.bestial_wrath", "bestial_wrath", m_bestial_wrath, (208, 62, 40), (58, 10, 8)),
        ("G", "逃脱", "ability.hunter.disengage", "disengage", m_disengage, (58, 172, 142), (10, 44, 40)),
    ]
    icon_records = {}
    skills_reg = {}
    for slot, zh, ab_id, key, motif, inner, outer in skill_defs:
        im = build_icon(motif, inner, outer)
        rel = f"ui/icons/hunter_skills/{key}.png"
        im.save(ASSETS / rel)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(ASSETS / f"ui/icons/hunter_skills/{key}_256.png")
        icon_records[ab_id] = {"icon": rel, "vfx_kind": None}
        skills_reg[ab_id] = {"label_zh": zh, "icon": rel, "slot": slot}

    # --- 3. Talent icons (keep existing IDs & prereq chain) ---
    talent_defs = [
        ("talent.hunter.marksmanship", "t_hunter_mm", t_hunter_mm, (92, 168, 84), (18, 44, 22)),
        ("talent.hunter.beast_mastery", "t_hunter_bm", t_hunter_bm, (156, 108, 36), (52, 32, 8)),
    ]
    talents_reg = {}
    for t_id, key, motif, inner, outer in talent_defs:
        im = build_icon(motif, inner, outer, border=(238, 190, 82))
        rel = f"ui/icons/talents/{key}.png"
        im.save(ASSETS / rel)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(ASSETS / f"ui/icons/talents/{key}_256.png")
        talents_reg[t_id] = {"icon": rel, "name_zh": "精准射击专精" if "marksmanship" in t_id else "野兽控制狂怒"}

    # --- 4. Item icons (4 Dragonstalker pieces + Rhok'delar + Trollbane bow) ---
    item_defs = [
        ("item.class.dragonstalker_helm", "ds_helm", "head", "dragonstalker", "epic"),
        ("item.class.dragonstalker_chest", "ds_chest", "chest", "dragonstalker", "epic"),
        ("item.class.dragonstalker_legs", "ds_legs", "legs", "dragonstalker", "epic"),
        ("item.class.dragonstalker_boots", "ds_boots", "feet", "dragonstalker", "epic"),
    ]
    items_reg = {}
    rarity_border = {"epic": (184, 86, 236), "legendary": (246, 138, 36)}
    for item_id, key, slot, style, rarity in item_defs:
        layer = rgba_layer()
        draw_hunter_armor(ImageDraw.Draw(layer), S, slot, style)
        border = rarity_border[rarity]
        canvas = glow_circle(radial_bg((54, 88, 66), (16, 14, 24)).convert("RGBA"), (S * 0.5, S * 0.5), S * 0.3, border, blur=70, strength=0.45)
        im = draw_bevel_frame(Image.alpha_composite(canvas, layer), border)
        rel = f"ui/icons/hunter_items/{key}.png"
        im.save(ASSETS / rel)
        items_reg[item_id] = {"icon": rel, "rarity": rarity}

    for item_id, key, limb, trim, gem, rarity in (
        ("item.class.rhokdelar", "rhokdelar", (188, 124, 52), (250, 206, 92), (72, 244, 140), "legendary"),
        ("item.class.trollbane_bow", "trollbane_bow", (82, 68, 104), (186, 152, 224), (186, 110, 255), "epic"),
    ):
        layer = rgba_layer()
        draw_bow_icon(ImageDraw.Draw(layer), S, limb, trim, gem, dark_col=(42, 28, 20))
        border = rarity_border[rarity]
        canvas = glow_circle(radial_bg((74, 62, 96) if rarity == "epic" else (96, 70, 30), (16, 14, 24)).convert("RGBA"),
                             (S * 0.5, S * 0.5), S * 0.32, border, blur=70, strength=0.5)
        im = draw_bevel_frame(Image.alpha_composite(canvas, layer), border)
        rel = f"ui/icons/hunter_items/{key}.png"
        im.save(ASSETS / rel)
        items_reg[item_id] = {"icon": rel, "rarity": rarity}

    # --- 5. Set badge & Class emblem ---
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    draw_hunter_armor(d, S, "head", "dragonstalker")
    # Overlay small golden bow at corner? Keep crisp dragon helm badge
    im_set = draw_bevel_frame(Image.alpha_composite(radial_bg((48, 120, 70), (12, 34, 20)).convert("RGBA"), layer), (184, 86, 236))
    im_set.save(ASSETS / "ui/icons/sets/dragonstalker.png")
    # [HQ master guard] Preserve HD AI dragonstalker set emblem if a master is provided.
    _hq_ds = ASSETS / "art_hq_icons" / "ui/icons/sets/dragonstalker.png"
    if _hq_ds.exists():
        (ASSETS / "ui/icons/sets/dragonstalker.png").write_bytes(_hq_ds.read_bytes())

    em_layer = rgba_layer()
    draw_hunter_emblem(ImageDraw.Draw(em_layer), S)
    im_em = draw_bevel_frame(Image.alpha_composite(radial_bg((46, 142, 74), (10, 36, 20)).convert("RGBA"), em_layer), (234, 196, 92))
    em_rel = "ui/icons/classes/hunter_emblem.png"
    im_em.save(ASSETS / em_rel)

    # --- 6. Registry JSON ---
    fx_vfx_map = {fk: meta["sheet"] for fk, meta in fx_manifest.items()}
    registry = {
        "version": 1,
        "description": "WCE Hunter class art & progression registry (matches schemas/class_prototypes.json object IDs)",
        "path_convention": "Paths inside wce_hd_art.wmap are root-relative; when mounting directory assets/, prefix with 'assets/'.",
        "armor_masteries": {
            "mail": {"icon": "ui/icons/armor_mastery/mail.png", "text_zh": "锁甲（锁/皮/布甲）"}
        },
        "classes": {
            "hunter": {
                "name_zh": "猎人",
                "hero_name_zh": "荒野游侠（猎人）",
                "unit_id": "unit.hero.hunter",
                "model_kind": "hunter",
                "model_path": "models/classes/hunter.glb",
                "icon": em_rel,
                "emblem": em_rel,
                "portrait": "ui/portraits/hunter.png",
                "portrait_512": "ui/portraits/hunter_512.png",
                "accent_hex": "#84cc16",
                "resource_type": "focus",
                "primary_attr": "agi",
                "armor_mastery": "mail",
                "armor_mastery_text": "锁甲（锁/皮/布甲）",
                "armor_mastery_icon": "ui/icons/armor_mastery/mail.png",
                "allowed_armor_classes": ["mail", "leather", "cloth"],
                "damage_schools_text": "物理（穿透箭） / 自然剧毒 / 冰霜陷阱",
                "skills_qwer": {
                    slot: {"label_zh": zh, "ability_id": ab_id, "icon": skills_reg[ab_id]["icon"]}
                    for slot, zh, ab_id, *_ in skill_defs[:4]
                },
                "extra_skills": {
                    skills_reg[ab_id]["slot"]: {"label_zh": zh, "ability_id": ab_id, "icon": skills_reg[ab_id]["icon"]}
                    for slot, zh, ab_id, *_ in skill_defs[4:]
                },
                "armor_set_name": "《巨龙追猎者锁甲》4件套（2/4件激活）",
                "armor_set_ids": ["set.class.dragonstalker"],
                "armor_item_ids": [
                    "item.class.dragonstalker_helm", "item.class.dragonstalker_chest",
                    "item.class.dragonstalker_legs", "item.class.dragonstalker_boots",
                ],
                "weapon_set_name": "传奇《伦鲁迪洛尔·上古守护者的长弓》",
                "weapon_set_ids": [],
                "weapon_item_ids": ["item.class.rhokdelar"],
                "optional_weapon_item_ids": ["item.class.trollbane_bow"],
                "talents": ["talent.hunter.marksmanship", "talent.hunter.beast_mastery"],
                "talent_chain": [["talent.hunter.marksmanship", "talent.hunter.beast_mastery"]],
                "talent_links": [{"from": "talent.hunter.marksmanship", "to": "talent.hunter.beast_mastery", "type": "exclusive_prereq"}],
            }
        },
        "pets": {
            "unit.hunter.wolf_pet": {
                "name_zh": "霜刃战宠",
                "model_kind": "hunter_pet",
                "model_path": "models/classes/hunter_pet.glb",
                "portrait": "ui/portraits/hunter_pet.png",
                "portrait_512": "ui/portraits/hunter_pet_512.png",
                "summoned_by": "ability.hunter.call_pet",
            }
        },
        "skills": skills_reg,
        "talents": talents_reg,
        "items": items_reg,
        "sets": {
            "set.class.dragonstalker": {
                "icon": "ui/icons/sets/dragonstalker.png",
                "name_zh": "巨龙追猎者锁甲",
                "pieces_2": {"pieces_2_hp": 180.0, "pieces_2_crit": 0.12},
                "pieces_4": {"pieces_4_dmg_pct": 0.32, "pieces_4_magic_res": 0.18},
                "member_items": [
                    "item.class.dragonstalker_helm", "item.class.dragonstalker_chest",
                    "item.class.dragonstalker_legs", "item.class.dragonstalker_boots",
                ],
            }
        },
        "weapon_models": {
            "item.class.rhokdelar": {
                "path": "models/weapons/rhokdelar.glb",
                "preview": "previews/weapons/rhokdelar_512.png",
            }
        },
        "fx_vfx_map": fx_vfx_map,
        "ability_vfx_kind": {
            "ability.hunter.aimed_shot": "hunter_aimed_shot",
            "ability.hunter.multi_shot": "hunter_multi_shot",
            "ability.hunter.freezing_trap": "hunter_freezing_trap",
            "ability.hunter.call_pet": "hunter_call_pet",
            "ability.hunter.bestial_wrath": "hunter_bestial_wrath",
            "ability.hunter.disengage": "hunter_disengage",
        },
    }
    (ASSETS / "ui" / "hunter_art_registry.json").write_text(
        json.dumps(registry, indent=2, ensure_ascii=False), encoding="utf-8")
    (ASSETS / "textures" / "fx" / "hunter_vfx_manifest.json").write_text(
        json.dumps({"fx": fx_manifest}, indent=2, ensure_ascii=False), encoding="utf-8")

    # --- 7. Overview sheet: icons + FX frames ---
    ov = Image.new("RGB", (1500, 1280), (20, 26, 30))
    dr = ImageDraw.Draw(ov)
    try:
        f = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 22)
    except Exception:
        f = ImageFont.load_default()
    dr.text((24, 12), "猎人职业 2D 图标与专属技能特效预览（Q/W/E/R + F/G + 天赋 + 龙追装备 + 橙弓）", font=f, fill=(248, 224, 146))
    icon_paths = [skills_reg[s[2]]["icon"] for s in skill_defs]
    icon_paths += [talents_reg[t[0]]["icon"] for t in talent_defs]
    icon_paths += [items_reg[i[0]]["icon"] for i in item_defs] + ["ui/icons/hunter_items/rhokdelar.png", "ui/icons/hunter_items/trollbane_bow.png", "ui/icons/sets/dragonstalker.png", em_rel]
    for i, p_rel in enumerate(icon_paths):
        r_i, c_i = divmod(i, 8)
        im = Image.open(ASSETS / p_rel).convert("RGBA").resize((124, 124), Image.Resampling.LANCZOS)
        ov.paste(im, (24 + c_i * 134, 50 + r_i * 134), im)
    for row, fk in enumerate(fx_keys):
        sheet = Image.open(ASSETS / fx_manifest[fk]["sheet"]).convert("RGBA")
        dr.text((20, 336 + row * 152 + 54), fk, font=f, fill=(180, 232, 196))
        for fi, frame_idx in enumerate((2, 5, 8, 12)):
            tile = sheet.crop(((frame_idx % 4) * 256, (frame_idx // 4) * 256, (frame_idx % 4) * 256 + 256, (frame_idx // 4) * 256 + 256))
            bg_tile = Image.new("RGBA", (142, 142), (24, 30, 36, 255))
            bg_tile.alpha_composite(tile.resize((142, 142), Image.Resampling.LANCZOS))
            ov.paste(bg_tile, (280 + fi * 158, 336 + row * 152), bg_tile)
    pt = Image.open(ASSETS / "ui/portraits/hunter.png").convert("RGBA").resize((220, 220), Image.Resampling.LANCZOS)
    ov.paste(pt, (1000, 336), pt)
    pt2 = Image.open(ASSETS / "ui/portraits/hunter_pet.png").convert("RGBA").resize((220, 220), Image.Resampling.LANCZOS)
    ov.paste(pt2, (1000, 590), pt2)
    w_prev = Image.open(ASSETS / "previews/weapons/rhokdelar_512.png").convert("RGBA").resize((220, 220), Image.Resampling.LANCZOS)
    ov.paste(w_prev, (1250, 336), w_prev)
    ov.save(ASSETS / "previews" / "hunter_2d_vfx_overview.png")
    print(f"[OK] Wrote hunter 2D icons, 6 VFX sheets, hunter_art_registry.json and overview ({len(icon_paths)} icons)")


if __name__ == "__main__":
    main()
