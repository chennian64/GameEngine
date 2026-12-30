"""Class-specific 2D art generator: emblems, Q/W/E/R skill icons, talent icons, armor/weapon item icons, set badges, armor mastery badges.

All icons are drawn at 1024px supersampling and LANCZOS-downsampled to 128x128 (UI standard) / 256x256 (talent tree preview).
Borders follow item rarity colors (epic purple, legendary orange, rare blue, etc.).
"""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

S = 1024  # supersampled canvas

# WoW-style rarity frame colors
RARITY_COLORS = {
    "common": (196, 200, 208),
    "uncommon": (64, 220, 96),
    "rare": (48, 136, 255),
    "epic": (178, 82, 255),
    "mythic": (235, 64, 92),
    "legendary": (255, 148, 28),
}


def radial_bg(inner, outer, cx=0.45, cy=0.38):
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32) / S
    d = np.sqrt((xx - cx) ** 2 + (yy - cy) ** 2) / 0.78
    t = np.clip(d, 0, 1)[:, :, None]
    rgb = np.array(inner, np.float32)[None, None, :] * (1 - t) + np.array(outer, np.float32)[None, None, :] * t
    out = np.empty((S, S, 4), np.uint8)
    out[..., :3] = np.clip(rgb, 0, 255).astype(np.uint8)
    out[..., 3] = 255
    return Image.fromarray(out)


def rgba_layer():
    return Image.new("RGBA", (S, S), (0, 0, 0, 0))


def glow_circle(base: Image.Image, center, radius, color, blur=40, strength=1.0):
    gl = rgba_layer()
    gd = ImageDraw.Draw(gl)
    c = tuple(int(v) for v in color[:3]) + (int(190 * strength),)
    gd.ellipse([center[0] - radius, center[1] - radius, center[0] + radius, center[1] + radius], fill=c)
    gl = gl.filter(ImageFilter.GaussianBlur(blur))
    return Image.alpha_composite(base, gl)


def regular_poly(cx, cy, r, n, rot=0.0):
    return [(cx + math.cos(rot + i * 2 * math.pi / n) * r, cy + math.sin(rot + i * 2 * math.pi / n) * r) for i in range(n)]


def star_pts(cx, cy, r_out, r_in, n, rot=-math.pi / 2):
    pts = []
    for i in range(n * 2):
        a = rot + i * math.pi / n
        r = r_out if i % 2 == 0 else r_in
        pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
    return pts


def draw_bevel_frame(img: Image.Image, border_col, inner_line=(30, 26, 22), gem=None):
    d = ImageDraw.Draw(img)
    r = int(S * 0.14)
    # Outer metallic bevel ring: 3 layered rounded rects for metallic gradient feel
    for inset, col, w in (
        (6, tuple(int(c * 0.55) for c in border_col), 22),
        (18, border_col, 26),
        (44, tuple(min(255, int(c * 1.25)) for c in border_col), 10),
    ):
        d.rounded_rectangle([inset, inset, S - inset, S - inset], radius=r - inset // 2, outline=col, width=w)
    d.rounded_rectangle([64, 64, S - 64, S - 64], radius=int(S * 0.09), outline=inner_line + (220,), width=6)
    # Subtle top-left specular glint along border
    d.arc([22, 22, S - 22, S - 22], start=190, end=275, fill=(255, 255, 255, 150), width=8)
    if gem:
        for cx, cy in ((56, 56), (S - 56, 56), (56, S - 56), (S - 56, S - 56)):
            d.polygon(regular_poly(cx, cy, 22, 4, math.pi / 4), fill=gem, outline=(40, 30, 20))
    # Mask to rounded square
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([6, 6, S - 6, S - 6], radius=r, fill=255)
    out = img.copy()
    out.putalpha(mask)
    return out


def make_128(img: Image.Image, out_path: Path, size=128):
    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


# ---------------------------------------------------------------------------
# High-detail vector spell motifs (drawn on RGBA layer `d`, coordinates 0..S)
# ---------------------------------------------------------------------------

def m_frost_nova(d, S):
    cx, cy = S * 0.5, S * 0.5
    for r, col, w in ((S * 0.38, (110, 220, 255), S * 0.032), (S * 0.27, (210, 250, 255), S * 0.02)):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col, width=int(w))
    for i in range(8):
        a = i * math.pi / 4
        d.line([(cx + math.cos(a) * S * 0.08, cy + math.sin(a) * S * 0.08),
                (cx + math.cos(a) * S * 0.39, cy + math.sin(a) * S * 0.39)], fill=(230, 252, 255), width=int(S * 0.03))
        bx, by = cx + math.cos(a) * S * 0.27, cy + math.sin(a) * S * 0.27
        for side in (-0.55, 0.55):
            d.line([(bx, by), (bx + math.cos(a + math.pi + side) * S * 0.1, by + math.sin(a + math.pi + side) * S * 0.1)],
                   fill=(165, 235, 255), width=int(S * 0.018))
    d.polygon(regular_poly(cx, cy, S * 0.115, 6, math.pi / 6), fill=(255, 255, 255), outline=(90, 190, 250))
    # Shatter shards flying outward
    for i in range(8):
        a = i * math.pi / 4 + 0.22
        p1 = (cx + math.cos(a - 0.08) * S * 0.4, cy + math.sin(a - 0.08) * S * 0.4)
        p2 = (cx + math.cos(a) * S * 0.45, cy + math.sin(a) * S * 0.45)
        p3 = (cx + math.cos(a + 0.08) * S * 0.4, cy + math.sin(a + 0.08) * S * 0.4)
        d.polygon([p1, p2, p3], fill=(180, 240, 255))


def m_fire_storm(d, S):
    cx, cy = S * 0.5, S * 0.52
    # Swirling fire vortex + falling meteor flames
    for i in range(3):
        bbox = [cx - S * (0.18 + i * 0.11), cy - S * (0.18 + i * 0.11), cx + S * (0.18 + i * 0.11), cy + S * (0.18 + i * 0.11)]
        d.arc(bbox, start=20 + i * 40, end=300 + i * 40, fill=(255, 110 + i * 30, 25), width=int(S * 0.045))
    # Central blazing vortex funnel
    d.polygon([(cx - S * 0.24, S * 0.2), (cx + S * 0.26, S * 0.18), (cx + S * 0.09, S * 0.74), (cx - S * 0.08, S * 0.76)], fill=(255, 92, 20))
    d.polygon([(cx - S * 0.15, S * 0.2), (cx + S * 0.16, S * 0.19), (cx + S * 0.05, S * 0.7), (cx - S * 0.04, S * 0.71)], fill=(255, 200, 50))
    # Falling meteors
    for mx, my in ((0.24, 0.28), (0.76, 0.26), (0.78, 0.58)):
        x, y = mx * S, my * S
        d.polygon([(x + S * 0.05, y - S * 0.12), (x + S * 0.01, y), (x - S * 0.03, y)], fill=(255, 120, 30))
        d.ellipse([x - S * 0.05, y - S * 0.05, x + S * 0.05, y + S * 0.05], fill=(255, 225, 90), outline=(220, 60, 10))
    d.ellipse([S * 0.2, S * 0.74, S * 0.8, S * 0.88], fill=(255, 135, 30), outline=(255, 225, 110), width=6)


def m_polymorph(d, S):
    # Sparkling arcane rune circle + cute sheep silhouette formed of light
    cx, cy = S * 0.5, S * 0.52
    d.ellipse([S * 0.14, S * 0.14, S * 0.86, S * 0.86], outline=(220, 170, 255), width=int(S * 0.025))
    d.polygon(regular_poly(cx, cy, S * 0.33, 6, math.pi / 6), outline=(240, 205, 255), width=int(S * 0.016))
    for i in range(6):
        a = i * math.pi / 3
        sx, sy = cx + math.cos(a) * S * 0.33, cy + math.sin(a) * S * 0.33
        d.polygon(star_pts(sx, sy, S * 0.03, S * 0.012, 4), fill=(255, 245, 255))
    # Fluffy cloud-like sheep body (wool puffs)
    wool = [(0.38, 0.52, 0.11), (0.5, 0.48, 0.13), (0.62, 0.52, 0.11), (0.44, 0.58, 0.11), (0.57, 0.58, 0.11)]
    for wx, wy, wr in wool:
        d.ellipse([(wx - wr) * S, (wy - wr) * S, (wx + wr) * S, (wy + wr) * S], fill=(250, 244, 255), outline=(195, 160, 240), width=3)
    # Sheep head on left + ear + snout + legs
    d.ellipse([S * 0.24, S * 0.45, S * 0.39, S * 0.6], fill=(228, 214, 238), outline=(110, 80, 150), width=4)
    d.ellipse([S * 0.2, S * 0.47, S * 0.27, S * 0.53], fill=(210, 190, 228), outline=(110, 80, 150))
    d.ellipse([S * 0.275, S * 0.495, S * 0.3, S * 0.52], fill=(35, 25, 50))
    for lx in (0.41, 0.47, 0.55, 0.61):
        d.rounded_rectangle([S * lx, S * 0.63, S * (lx + 0.028), S * 0.72], radius=6, fill=(110, 88, 132))


def m_blink(d, S):
    # Arcane teleport rift: two vertical space portals with speed lines and diamond core
    cx, cy = S * 0.5, S * 0.5
    # Warp streaks horizontal
    for k in range(-3, 4):
        yy = cy + k * S * 0.085
        d.line([(S * 0.12, yy), (S * 0.88, yy)], fill=(70, 150, 255, 180), width=int(S * 0.014))
    # Two glowing arcane portals (left origin small, right destination bright)
    for px, col in ((0.26, (120, 210, 255)), (0.72, (230, 250, 255))):
        d.ellipse([(px - 0.09) * S, (cy / S - 0.3) * S, (px + 0.09) * S, (cy / S + 0.3) * S], outline=col, width=int(S * 0.03))
        d.ellipse([(px - 0.05) * S, (cy / S - 0.2) * S, (px + 0.05) * S, (cy / S + 0.2) * S], fill=(150, 225, 255))
    # Central diamond rune
    d.polygon([(S * 0.5, S * 0.24), (S * 0.62, S * 0.5), (S * 0.5, S * 0.76), (S * 0.38, S * 0.5)], fill=(210, 245, 255), outline=(80, 160, 255), width=6)
    d.polygon([(S * 0.5, S * 0.34), (S * 0.57, S * 0.5), (S * 0.5, S * 0.66), (S * 0.43, S * 0.5)], fill=(255, 255, 255))


def m_holy_light(d, S):
    # Descending beam from heaven into radiant healing cross & chalice glow
    cx, cy = S * 0.5, S * 0.52
    d.polygon([(S * 0.4, S * 0.06), (S * 0.6, S * 0.06), (S * 0.78, S * 0.88), (S * 0.22, S * 0.88)], fill=(255, 226, 120))
    d.polygon([(S * 0.45, S * 0.06), (S * 0.55, S * 0.06), (S * 0.64, S * 0.86), (S * 0.36, S * 0.86)], fill=(255, 252, 220))
    # Golden cross emblem in core
    d.rounded_rectangle([cx - S * 0.065, cy - S * 0.24, cx + S * 0.065, cy + S * 0.24], radius=10, fill=(255, 255, 245), outline=(225, 170, 40), width=6)
    d.rounded_rectangle([cx - S * 0.2, cy - S * 0.065, cx + S * 0.2, cy + S * 0.065], radius=10, fill=(255, 255, 245), outline=(225, 170, 40), width=6)
    # Ground healing circle
    d.ellipse([S * 0.18, S * 0.78, S * 0.82, S * 0.92], outline=(255, 240, 160), width=int(S * 0.028))


def m_holy_nova(d, S):
    # Expanding radiant burst of 12 golden light rays around a blazing star
    cx, cy = S * 0.5, S * 0.5
    d.polygon(star_pts(cx, cy, S * 0.43, S * 0.19, 12), fill=(255, 210, 70), outline=(255, 248, 200))
    d.polygon(star_pts(cx, cy, S * 0.28, S * 0.13, 12), fill=(255, 245, 175))
    d.ellipse([cx - S * 0.12, cy - S * 0.12, cx + S * 0.12, cy + S * 0.12], fill=(255, 255, 255))
    d.ellipse([S * 0.08, S * 0.08, S * 0.92, S * 0.92], outline=(255, 226, 120), width=int(S * 0.018))


def m_shadow_bolt(d, S):
    # Dark violet skull-orb trailing spiral shadow
    cx, cy = S * 0.54, S * 0.42
    for r, col in ((S * 0.34, (65, 20, 110)), (S * 0.26, (105, 36, 170)), (S * 0.19, (165, 72, 235))):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=col)
    # Jagged trailing dark-purple bolts from bottom-left
    for k in range(5):
        off = (k - 2) * S * 0.055
        pts = [(S * 0.12 + off * 0.4, S * 0.86 + off), (S * 0.3 + off, S * 0.66 + off * 0.5), (S * 0.4 + off * 0.6, S * 0.6), (cx - S * 0.08, cy + S * 0.1)]
        d.line(pts, fill=(125, 45, 200), width=int(S * 0.024))
    # Violet lightning sparks
    for i in range(6):
        a = i * math.pi / 3 + 0.3
        p0 = (cx + math.cos(a) * S * 0.26, cy + math.sin(a) * S * 0.26)
        pm = (cx + math.cos(a + 0.16) * S * 0.33, cy + math.sin(a + 0.16) * S * 0.33)
        p1 = (cx + math.cos(a) * S * 0.39, cy + math.sin(a) * S * 0.39)
        d.line([p0, pm, p1], fill=(215, 150, 255), width=int(S * 0.014))
    # Pale ghostly skull face inside orb
    d.ellipse([cx - S * 0.085, cy - S * 0.095, cx + S * 0.085, cy + S * 0.06], fill=(232, 214, 255))
    for sx in (-1, 1):
        d.ellipse([cx + sx * S * 0.04 - S * 0.025, cy - S * 0.03, cx + sx * S * 0.04 + S * 0.025, cy + S * 0.015], fill=(40, 12, 70))
    d.polygon([(cx, cy + S * 0.005), (cx - S * 0.015, cy + S * 0.03), (cx + S * 0.015, cy + S * 0.03)], fill=(40, 12, 70))
    d.rectangle([cx - S * 0.05, cy + S * 0.045, cx + S * 0.05, cy + S * 0.09], fill=(232, 214, 255))


def m_shadow_bolt_leech(d, S):
    m_shadow_bolt(d, S)
    # Crimson life-leech fangs & crimson droplets siphoning into orb
    d.arc([S * 0.12, S * 0.12, S * 0.88, S * 0.88], start=110, end=250, fill=(235, 35, 65), width=int(S * 0.035))
    for dx, dy in ((0.24, 0.7), (0.32, 0.8), (0.17, 0.55)):
        x, y = dx * S, dy * S
        d.polygon([(x, y - S * 0.04), (x + S * 0.025, y), (x, y + S * 0.03), (x - S * 0.025, y)], fill=(255, 60, 90))


def m_mind_blast(d, S):
    # Cracked psychic skull with purple shockwave rings
    cx, cy = S * 0.5, S * 0.52
    for i in range(5):
        a = i * 2 * math.pi / 5 - math.pi / 2
        d.polygon([(cx, cy), (cx + math.cos(a - 0.14) * S * 0.44, cy + math.sin(a - 0.14) * S * 0.44),
                   (cx + math.cos(a) * S * 0.38, cy + math.sin(a) * S * 0.38),
                   (cx + math.cos(a + 0.14) * S * 0.44, cy + math.sin(a + 0.14) * S * 0.44)], fill=(165, 55, 235))
    d.ellipse([cx - S * 0.25, cy - S * 0.25, cx + S * 0.25, cy + S * 0.25], outline=(235, 165, 255), width=int(S * 0.022))
    # Skull in center
    d.ellipse([cx - S * 0.16, cy - S * 0.2, cx + S * 0.16, cy + S * 0.12], fill=(226, 208, 246), outline=(80, 35, 120), width=6)
    d.rounded_rectangle([cx - S * 0.11, cy + S * 0.08, cx + S * 0.11, cy + S * 0.2], radius=12, fill=(226, 208, 246), outline=(80, 35, 120), width=5)
    for sx in (-1, 1):
        d.ellipse([cx + sx * S * 0.075 - S * 0.048, cy - S * 0.06, cx + sx * S * 0.075 + S * 0.048, cy + S * 0.04], fill=(45, 10, 75))
        d.ellipse([cx + sx * S * 0.075 - S * 0.02, cy - S * 0.03, cx + sx * S * 0.075 + S * 0.02, cy + S * 0.01], fill=(255, 80, 240))
    # Crack lines on skull
    d.line([(cx + S * 0.02, cy - S * 0.2), (cx - S * 0.02, cy - S * 0.12), (cx + S * 0.03, cy - S * 0.08)], fill=(65, 25, 95), width=6)


def m_entangling_roots(d, S):
    # Gnarled twisting roots bursting from ground with emerald leaves
    cx, cy = S * 0.5, S * 0.88
    for i, (x_end, y_end, w_root) in enumerate(((0.22, 0.24, 0.055), (0.38, 0.15, 0.06), (0.62, 0.18, 0.06), (0.8, 0.28, 0.055), (0.5, 0.1, 0.05))):
        mid_x = (cx / S + x_end) * 0.5 + (0.06 if i % 2 else -0.06)
        mid_y = (y_end + 0.88) * 0.52
        pts = [(cx, cy), (mid_x * S, mid_y * S), (x_end * S, y_end * S)]
        d.line(pts, fill=(96, 62, 30), width=int(S * w_root), joint="curve")
        d.line([(x - 4, y) for x, y in pts], fill=(148, 98, 48), width=int(S * w_root * 0.45), joint="curve")
        # Leaves on roots
        lx, ly = x_end * S, y_end * S
        d.polygon([(lx, ly), (lx - S * 0.07, ly - S * 0.04), (lx - S * 0.03, ly + S * 0.04)], fill=(70, 195, 70))
        d.polygon([(lx, ly), (lx + S * 0.07, ly - S * 0.06), (lx + S * 0.05, ly + S * 0.03)], fill=(110, 225, 85))
    # Emerald nature aura
    d.arc([S * 0.18, S * 0.68, S * 0.82, S * 0.96], start=180, end=360, fill=(120, 240, 100), width=int(S * 0.025))


def m_charge(d, S):
    # Charging knight silhouette with blazing red banner speed trail and spear-shield wedge
    for k in range(4):
        yy = (0.25 + k * 0.14) * S
        d.line([(S * 0.08, yy), (S * (0.46 - k * 0.04), yy)], fill=(255, 120, 40), width=int(S * 0.035))
    # Forward angled shield/wedge
    d.polygon([(S * 0.46, S * 0.16), (S * 0.84, S * 0.48), (S * 0.5, S * 0.88), (S * 0.32, S * 0.72), (S * 0.32, S * 0.28)],
              fill=(210, 52, 42), outline=(255, 220, 140), width=int(S * 0.025))
    d.polygon([(S * 0.5, S * 0.28), (S * 0.73, S * 0.48), (S * 0.5, S * 0.72)], fill=(255, 195, 75))
    # Steel lance thrusting forward-right
    d.line([(S * 0.2, S * 0.8), (S * 0.9, S * 0.14)], fill=(210, 222, 236), width=int(S * 0.04))
    d.polygon([(S * 0.94, S * 0.09), (S * 0.83, S * 0.14), (S * 0.88, S * 0.2)], fill=(255, 245, 210))


def m_thunder_clap(d, S):
    cx, cy = S * 0.5, S * 0.52
    d.ellipse([cx - S * 0.38, cy - S * 0.38, cx + S * 0.38, cy + S * 0.38], outline=(255, 205, 70), width=int(S * 0.035))
    d.ellipse([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], outline=(255, 240, 150), width=int(S * 0.018))
    bolt = [(0.56, 0.08), (0.28, 0.5), (0.47, 0.52), (0.36, 0.9), (0.74, 0.42), (0.53, 0.4)]
    d.polygon([(x * S, y * S) for x, y in bolt], fill=(255, 255, 225), outline=(255, 190, 40))
    for i in range(6):
        a = i * math.pi / 3 + 0.3
        x0, y0 = cx + math.cos(a) * S * 0.38, cy + math.sin(a) * S * 0.38
        x1, y1 = cx + math.cos(a + 0.18) * S * 0.45, cy + math.sin(a + 0.18) * S * 0.45
        x2, y2 = cx + math.cos(a) * S * 0.47, cy + math.sin(a) * S * 0.47
        d.line([(x0, y0), (x1, y1), (x2, y2)], fill=(255, 235, 120), width=int(S * 0.018))


def m_whirlwind(d, S):
    cx, cy = S * 0.5, S * 0.5
    # Cyclone steel blades swirl
    for k in range(3):
        ang = k * 2 * math.pi / 3
        pts = []
        for i in range(20):
            t = i / 19
            a = ang + t * 3.8
            r = S * (0.1 + 0.34 * t)
            pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
        d.line(pts, fill=(205, 220, 238), width=int(S * 0.065), joint="curve")
        d.line(pts, fill=(255, 255, 255), width=int(S * 0.022), joint="curve")
        # Blade tips
        ex, ey = pts[-1]
        d.polygon([(ex, ey), (ex - S * 0.05, ey - S * 0.05), (ex - S * 0.01, ey + S * 0.05)], fill=(255, 230, 170))
    # Crimson warrior sash core
    d.ellipse([cx - S * 0.1, cy - S * 0.1, cx + S * 0.1, cy + S * 0.1], fill=(220, 45, 35), outline=(255, 205, 120), width=5)


def m_war_roar(d, S, accent=(255, 110, 40), rune="cross"):
    # Roaring war horn / clenched gauntlet with shockwave sound rings
    cx, cy = S * 0.48, S * 0.52
    for i, r in enumerate((0.36, 0.44)):
        d.arc([cx - S * r, cy - S * r, cx + S * r, cy + S * r], start=285, end=415, fill=accent, width=int(S * 0.03))
    # War horn brass body
    d.polygon([(S * 0.2, S * 0.58), (S * 0.46, S * 0.4), (S * 0.58, S * 0.56), (S * 0.34, S * 0.7)], fill=(225, 175, 70), outline=(110, 70, 20))
    d.ellipse([S * 0.48, S * 0.38, S * 0.7, S * 0.6], fill=(250, 205, 95), outline=(120, 80, 20), width=5)
    d.ellipse([S * 0.53, S * 0.43, S * 0.65, S * 0.55], fill=(65, 35, 15))
    # Anger fang marks / rune sparkles above horn
    for k, a in enumerate((-1.1, -0.75, -0.4)):
        x0, y0 = cx + math.cos(a) * S * 0.2, cy + math.sin(a) * S * 0.2 - S * 0.08
        x1, y1 = cx + math.cos(a) * S * 0.32, cy + math.sin(a) * S * 0.32 - S * 0.06
        d.line([(x0, y0), (x1, y1)], fill=(255, 240, 180), width=int(S * 0.028))


def m_shadowstep(d, S):
    # Hooded assassin shadow fading into purple smoke, lunging daggers
    cx, cy = S * 0.52, S * 0.44
    # Dark smoke wisps trailing right
    for k in range(4):
        yy = S * (0.28 + k * 0.12)
        d.polygon([(S * 0.88, yy - S * 0.05), (S * 0.42, yy - S * 0.08), (S * 0.5, yy + S * 0.06)], fill=(95, 55, 145, 200))
    # Hooded cowl silhouette
    d.polygon([(cx, S * 0.12), (S * 0.74, S * 0.36), (S * 0.68, S * 0.64), (S * 0.32, S * 0.64), (S * 0.26, S * 0.36)],
              fill=(52, 38, 78), outline=(150, 95, 230), width=6)
    d.polygon([(S * 0.39, S * 0.34), (S * 0.63, S * 0.34), (S * 0.58, S * 0.54), (S * 0.44, S * 0.54)], fill=(18, 10, 30))
    for sx in (-1, 1):
        ex = cx + sx * S * 0.055
        d.polygon([(ex - S * 0.035, S * 0.42), (ex + S * 0.035, S * 0.41), (ex, S * 0.445)], fill=(230, 80, 255))
    # Lunging curved dagger blade across foreground
    d.polygon([(S * 0.16, S * 0.88), (S * 0.7, S * 0.58), (S * 0.86, S * 0.56), (S * 0.66, S * 0.7), (S * 0.24, S * 0.92)], fill=(218, 228, 244), outline=(80, 50, 120))
    d.line([(S * 0.3, S * 0.8), (S * 0.38, S * 0.68)], fill=(235, 195, 90), width=int(S * 0.03))


def m_fan_of_knives(d, S):
    # Fan of 7 poisoned throwing knives with emerald toxic aura
    cx, cy = S * 0.5, S * 0.86
    for i in range(7):
        a = -math.pi * 0.86 + i * (math.pi * 0.72 / 6)
        length = S * 0.66
        dx, dy = math.cos(a), math.sin(a)
        px, py = -dy, dx
        base = (cx + dx * S * 0.12, cy + dy * S * 0.12)
        tip = (cx + dx * length, cy + dy * length)
        mid = (cx + dx * length * 0.55, cy + dy * length * 0.55)
        w = S * 0.04
        blade = [base, (mid[0] + px * w, mid[1] + py * w), tip, (mid[0] - px * w * 0.4, mid[1] - py * w * 0.4)]
        d.polygon(blade, fill=(198, 232, 204), outline=(35, 95, 40))
        # Poison drip
        d.ellipse([tip[0] - 8, tip[1] - 8, tip[0] + 8, tip[1] + 8], fill=(110, 255, 80))
    # Poison splash droplets
    for dx, dy, rr in ((0.2, 0.22, 0.035), (0.8, 0.2, 0.04), (0.5, 0.12, 0.03)):
        d.ellipse([(dx - rr) * S, (dy - rr) * S, (dx + rr) * S, (dy + rr) * S], fill=(95, 235, 70))


def m_eviscerate(d, S):
    # Brutal crimson X-slash + bone-white dagger piercing through a skull outline
    cx, cy = S * 0.5, S * 0.52
    # Red savage cross slashes with bevel
    for ang in (0.75, -0.75):
        with_math = (math.cos(ang), math.sin(ang))
        dx, dy = with_math
        px, py = -dy, dx
        L, W0 = S * 0.42, S * 0.045
        p0 = (cx - dx * L, cy - dy * L)
        p1 = (cx - dx * L * 0.4 + px * W0, cy - dy * L * 0.4 + py * W0)
        p2 = (cx + dx * L, cy + dy * L)
        p3 = (cx + dx * L * 0.2 - px * W0 * 1.2, cy + dy * L * 0.2 - py * W0 * 1.2)
        d.polygon([p0, p1, p2, p3], fill=(220, 30, 40), outline=(120, 10, 15))
    # Central stiletto dagger vertical-diagonal
    d.polygon([(S * 0.62, S * 0.1), (S * 0.68, S * 0.2), (S * 0.44, S * 0.76), (S * 0.4, S * 0.72)], fill=(242, 246, 255), outline=(60, 30, 30))
    d.line([(S * 0.35, S * 0.74), (S * 0.51, S * 0.82)], fill=(245, 200, 70), width=int(S * 0.035))
    d.line([(S * 0.44, S * 0.76), (S * 0.37, S * 0.9)], fill=(90, 40, 20), width=int(S * 0.03))
    # Blood droplets
    for bx, by in ((0.2, 0.35), (0.78, 0.78), (0.8, 0.3), (0.24, 0.75)):
        d.ellipse([(bx - 0.022) * S, (by - 0.03) * S, (bx + 0.022) * S, (by + 0.03) * S], fill=(235, 25, 45))


def m_rain_of_fire(d, S):
    # Demonic meteor shower raining from burning crimson sky onto lava ground
    d.polygon([(0, S * 0.12), (S, S * 0.06), (S, S * 0.3), (0, S * 0.34)], fill=(125, 22, 28))
    for i, (mx, my) in enumerate(((0.22, 0.3), (0.5, 0.22), (0.78, 0.32), (0.36, 0.52), (0.68, 0.54), (0.5, 0.68))):
        x, y = mx * S, my * S
        # Flame tail going up-right
        d.polygon([(x + S * 0.06, y - S * 0.2), (x - S * 0.05, y - S * 0.02), (x + S * 0.06, y + S * 0.02)], fill=(255, 85, 25))
        d.ellipse([x - S * 0.07, y - S * 0.07, x + S * 0.07, y + S * 0.07], fill=(255, 135, 30), outline=(255, 220, 90), width=4)
        d.ellipse([x - S * 0.035, y - S * 0.035, x + S * 0.035, y + S * 0.035], fill=(255, 240, 160))
    # Lava fissure ground
    d.polygon([(0, S * 0.84), (S * 0.2, S * 0.8), (S * 0.4, S * 0.86), (S * 0.65, S * 0.79), (S, S * 0.85), (S, S), (0, S)], fill=(255, 70, 20))


def m_curse_agony(d, S):
    # Runes of agony: bleeding purple pentagram with claw scratches & dark skull
    cx, cy = S * 0.5, S * 0.5
    pent = regular_poly(cx, cy, S * 0.38, 5, -math.pi / 2)
    order = [0, 2, 4, 1, 3, 0]
    d.line([pent[i] for i in order], fill=(175, 60, 240), width=int(S * 0.028), joint="curve")
    d.ellipse([cx - S * 0.38, cy - S * 0.38, cx + S * 0.38, cy + S * 0.38], outline=(125, 35, 190), width=int(S * 0.02))
    # Three bloody claw gouges across center
    for off in (-0.08, 0.0, 0.08):
        d.line([(cx - S * 0.24 + off * S, cy - S * 0.24), (cx + S * 0.22 + off * S, cy + S * 0.22)], fill=(230, 40, 90), width=int(S * 0.035))
    # Dark eye at center
    d.ellipse([cx - S * 0.12, cy - S * 0.055, cx + S * 0.12, cy + S * 0.055], fill=(30, 5, 50))
    d.ellipse([cx - S * 0.04, cy - S * 0.04, cx + S * 0.04, cy + S * 0.04], fill=(240, 60, 255))


def m_judgement(d, S):
    # Golden warhammer descending with a blazing judgment seal on ground
    cx = S * 0.5
    # Seal circle on ground
    d.ellipse([S * 0.18, S * 0.7, S * 0.82, S * 0.92], fill=(190, 110, 20), outline=(255, 235, 140), width=int(S * 0.02))
    d.polygon(regular_poly(cx, S * 0.81, S * 0.2, 6), outline=(255, 240, 170), width=8)
    # Giant hammer angled top-left to bottom-right
    with_pts = [(0.24, 0.16), (0.36, 0.06), (0.52, 0.22), (0.42, 0.33)]
    d.polygon([(x * S, y * S) for x, y in with_pts], fill=(250, 212, 95), outline=(120, 80, 20))
    d.line([(S * 0.42, S * 0.28), (S * 0.68, S * 0.72)], fill=(150, 96, 42), width=int(S * 0.045))
    # Holy lightning around hammer head
    for k in range(6):
        a = k * math.pi / 3
        x0, y0 = S * 0.36 + math.cos(a) * S * 0.14, S * 0.17 + math.sin(a) * S * 0.12
        x1, y1 = S * 0.36 + math.cos(a + 0.2) * S * 0.24, S * 0.17 + math.sin(a + 0.2) * S * 0.2
        d.line([(x0, y0), (x1, y1)], fill=(255, 245, 170), width=int(S * 0.02))


def m_consecration(d, S):
    # Consecrated golden ground rune circle radiating holy flames & crosses
    cx, cy = S * 0.5, S * 0.56
    for r, w in ((0.4, 0.03), (0.3, 0.02), (0.18, 0.018)):
        d.ellipse([cx - S * r, cy - S * r * 0.85, cx + S * r, cy + S * r * 0.85], outline=(255, 220, 100), width=int(S * w))
    # Eight small cross sigils around perimeter
    for i in range(8):
        a = i * math.pi / 4
        x, y = cx + math.cos(a) * S * 0.35, cy + math.sin(a) * S * 0.29
        d.rectangle([x - S * 0.01, y - S * 0.035, x + S * 0.01, y + S * 0.035], fill=(255, 242, 175))
        d.rectangle([x - S * 0.026, y - S * 0.012, x + S * 0.026, y + S * 0.012], fill=(255, 242, 175))
    # Central blazing sun fire
    d.polygon(star_pts(cx, cy, S * 0.18, S * 0.08, 8), fill=(255, 170, 45), outline=(255, 245, 190))
    d.ellipse([cx - S * 0.07, cy - S * 0.07, cx + S * 0.07, cy + S * 0.07], fill=(255, 255, 230))


def m_moonfire(d, S):
    # Silver crescent moon over night sky with falling arcane moonbeam & purple motes
    cx, cy = S * 0.46, S * 0.46
    d.ellipse([cx - S * 0.32, cy - S * 0.32, cx + S * 0.32, cy + S * 0.32], fill=(232, 240, 255), outline=(160, 190, 255), width=8)
    # Bite out crescent using background-ish dark blue circle
    d.ellipse([cx - S * 0.15, cy - S * 0.34, cx + S * 0.42, cy + S * 0.2], fill=(28, 34, 88))
    # Moonbeam diagonal shaft
    d.polygon([(S * 0.62, S * 0.38), (S * 0.74, S * 0.42), (S * 0.5, S * 0.92), (S * 0.32, S * 0.88)], fill=(170, 200, 255, 190))
    for sx, sy in ((0.72, 0.2), (0.82, 0.36), (0.26, 0.72), (0.66, 0.74), (0.8, 0.64)):
        x, y = sx * S, sy * S
        d.polygon(star_pts(x, y, S * 0.04, S * 0.014, 4), fill=(235, 245, 255))


def m_starfall(d, S):
    # Stardust constellation circle with 5 large falling golden-blue stars & trails
    cx, cy = S * 0.5, S * 0.52
    d.ellipse([S * 0.12, S * 0.56, S * 0.88, S * 0.92], outline=(90, 210, 160), width=int(S * 0.022))
    d.ellipse([S * 0.22, S * 0.64, S * 0.78, S * 0.86], outline=(160, 240, 200), width=int(S * 0.014))
    for (sx, sy, r, rot) in ((0.32, 0.3, 0.11, -0.5), (0.68, 0.26, 0.12, -0.5), (0.52, 0.48, 0.13, -0.5), (0.24, 0.58, 0.085, -0.5), (0.78, 0.54, 0.09, -0.5)):
        x, y = sx * S, sy * S
        # Trail behind star up-right
        d.polygon([(x + r * S * 0.9, y - r * S * 2.2), (x - r * S * 0.5, y - r * S * 0.4), (x + r * S * 0.6, y - r * S * 0.1)], fill=(140, 190, 255))
        pts = star_pts(x, y, r * S, r * S * 0.42, 5, rot=rot)
        d.polygon(pts, fill=(255, 236, 135), outline=(255, 255, 230))


def m_chain_lightning(d, S):
    # Forked electric blue-white lightning arcing from orb to three nodes
    src = (S * 0.2, S * 0.3)
    targets = [(S * 0.8, S * 0.22), (S * 0.82, S * 0.54), (S * 0.68, S * 0.82)]
    for ti, tgt in enumerate(targets):
        pts = [src]
        segs = 6
        for s_i in range(1, segs):
            u = s_i / segs
            x = src[0] * (1 - u) + tgt[0] * u + (1 if (s_i + ti) % 2 else -1) * S * 0.06
            y = src[1] * (1 - u) + tgt[1] * u + (-1 if (s_i + ti) % 2 else 1) * S * 0.05
            pts.append((x, y))
        pts.append(tgt)
        d.line(pts, fill=(45, 150, 255), width=int(S * 0.055), joint="curve")
        d.line(pts, fill=(225, 250, 255), width=int(S * 0.022), joint="curve")
        # Target spark node
        d.ellipse([tgt[0] - S * 0.055, tgt[1] - S * 0.055, tgt[0] + S * 0.055, tgt[1] + S * 0.055], outline=(140, 230, 255), width=int(S * 0.018))
    # Shaman lightning totem orb on left
    d.ellipse([S * 0.08, S * 0.18, S * 0.32, S * 0.42], fill=(40, 140, 230), outline=(200, 245, 255), width=6)


def m_frost_shock(d, S):
    # Heavy ice mace impact wave with frozen ground spikes & snowflake shockwave
    cx, cy = S * 0.5, S * 0.62
    d.ellipse([S * 0.12, S * 0.52, S * 0.88, S * 0.86], outline=(120, 225, 255), width=int(S * 0.035))
    # 7 sharp upward ice spikes
    for i in range(7):
        u = (i - 3) / 3.0
        bx = cx + u * S * 0.3
        by = cy + abs(u) * S * 0.06
        h = (0.32 if abs(u) < 0.2 else (0.25 if abs(u) < 0.6 else 0.17)) * S
        w = S * 0.055
        d.polygon([(bx - w, by), (bx + w * 0.2, by - h), (bx + w, by)], fill=(165, 235, 255), outline=(255, 255, 255))
        d.polygon([(bx - w * 0.4, by), (bx + w * 0.2, by - h * 0.94), (bx + w * 0.2, by)], fill=(235, 252, 255))
    # Frost hammer swinging above
    d.line([(S * 0.24, S * 0.14), (S * 0.42, S * 0.34)], fill=(110, 72, 38), width=int(S * 0.038))
    d.polygon([(S * 0.14, S * 0.1), (S * 0.32, S * 0.03), (S * 0.42, S * 0.18), (S * 0.22, S * 0.25)], fill=(195, 245, 255), outline=(80, 170, 220))


def m_lava_burst(d, S):
    # Explosive molten lava boulder erupting with glowing cracks and magma splash
    cx, cy = S * 0.5, S * 0.5
    for r, col in ((S * 0.38, (255, 75, 15)), (S * 0.3, (255, 135, 25)), (S * 0.22, (255, 210, 70))):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=col)
    # Dark obsidian crust plates on fireball with glowing lava cracks between them
    for i in range(7):
        a = i * 2 * math.pi / 7
        r0, r1 = S * 0.14, S * 0.34
        x0, y0 = cx + math.cos(a) * r0, cy + math.sin(a) * r0
        x1, y1 = cx + math.cos(a) * r1, cy + math.sin(a) * r1
        d.line([(x0, y0), (x1, y1)], fill=(80, 25, 15), width=int(S * 0.035))
    # Erupting magma splash droplets
    for k in range(12):
        a = k * math.pi / 6 + 0.12
        r = S * (0.4 + (k % 3) * 0.02)
        x, y = cx + math.cos(a) * r, cy + math.sin(a) * r
        d.ellipse([x - S * 0.028, y - S * 0.028, x + S * 0.028, y + S * 0.028], fill=(255, 150, 30))


# ---------------------------------------------------------------------------
# Talent icon motifs (all distinct!)
# ---------------------------------------------------------------------------

def t_frost_shatter(d, S):
    # Massive jagged cracked ice crystal splitting into shards
    cx, cy = S * 0.5, S * 0.48
    pts = [(cx, S * 0.08), (S * 0.7, S * 0.32), (S * 0.62, S * 0.72), (cx, S * 0.9), (S * 0.38, S * 0.72), (S * 0.3, S * 0.32)]
    d.polygon(pts, fill=(120, 210, 255), outline=(235, 252, 255), width=8)
    d.polygon([(cx, S * 0.08), (S * 0.7, S * 0.32), (cx, S * 0.46)], fill=(200, 245, 255))
    d.polygon([(cx, S * 0.08), (cx, S * 0.46), (S * 0.3, S * 0.32)], fill=(225, 250, 255))
    # Dark crack zig-zag down center
    d.line([(cx, S * 0.14), (cx - S * 0.06, S * 0.36), (cx + S * 0.07, S * 0.5), (cx - S * 0.04, S * 0.74)], fill=(22, 65, 115), width=int(S * 0.03))
    # Flying shards around
    for sx, sy, sz in ((0.18, 0.26, 0.06), (0.82, 0.24, 0.065), (0.16, 0.68, 0.05), (0.84, 0.66, 0.055)):
        d.polygon([(sx * S, (sy - 0.5) * S), ((sx + sz) * S, sy * S), (sx * S, (sy + 0.5) * S), ((sx - sz) * S, sy * S)], fill=(175, 238, 255), outline=(255, 255, 255))


def t_fire_combust(d, S):
    # Blazing sun-fire combustion: phoenix-like twin flame wings + core fireball
    cx, cy = S * 0.5, S * 0.52
    for sx in (-1, 1):
        wing = [(cx + sx * S * 0.05, cy), (cx + sx * S * 0.38, S * 0.1), (cx + sx * S * 0.34, S * 0.34),
                (cx + sx * S * 0.44, S * 0.3), (cx + sx * S * 0.32, S * 0.62), (cx + sx * S * 0.14, S * 0.74)]
        d.polygon(wing, fill=(255, 90, 20), outline=(255, 200, 70))
        wing2 = [(cx + sx * S * 0.1, cy), (cx + sx * S * 0.3, S * 0.2), (cx + sx * S * 0.26, S * 0.55)]
        d.polygon(wing2, fill=(255, 195, 50))
    d.ellipse([cx - S * 0.18, cy - S * 0.2, cx + S * 0.18, cy + S * 0.22], fill=(255, 75, 15))
    d.ellipse([cx - S * 0.11, cy - S * 0.12, cx + S * 0.11, cy + S * 0.14], fill=(255, 230, 110))
    d.ellipse([cx - S * 0.05, cy - S * 0.05, cx + S * 0.05, cy + S * 0.06], fill=(255, 255, 235))


def t_holy_infuse(d, S):
    # Golden chalice overflowing with holy light & cross rays
    cx = S * 0.5
    d.polygon([(cx - S * 0.24, S * 0.24), (cx + S * 0.24, S * 0.24), (cx + S * 0.17, S * 0.48), (cx + S * 0.05, S * 0.56),
               (cx - S * 0.05, S * 0.56), (cx - S * 0.17, S * 0.48)], fill=(248, 208, 90), outline=(120, 78, 18))
    d.rectangle([cx - S * 0.035, S * 0.55, cx + S * 0.035, S * 0.74], fill=(240, 195, 75))
    d.polygon([(cx - S * 0.18, S * 0.84), (cx - S * 0.12, S * 0.72), (cx + S * 0.12, S * 0.72), (cx + S * 0.18, S * 0.84)], fill=(248, 208, 90), outline=(120, 78, 18))
    # Overflowing light column & cross above chalice
    d.polygon([(cx - S * 0.2, S * 0.24), (cx - S * 0.06, S * 0.04), (cx + S * 0.06, S * 0.04), (cx + S * 0.2, S * 0.24)], fill=(255, 244, 185))
    d.ellipse([cx - S * 0.21, S * 0.2, cx + S * 0.21, S * 0.29], fill=(255, 250, 220), outline=(210, 160, 50))


def t_shadow_form(d, S):
    # Shadow priest silhouette inside a violet-black eclipse halo with glowing eyes
    cx, cy = S * 0.5, S * 0.48
    d.ellipse([cx - S * 0.4, cy - S * 0.4, cx + S * 0.4, cy + S * 0.4], fill=(130, 50, 210))
    d.ellipse([cx - S * 0.32, cy - S * 0.32, cx + S * 0.32, cy + S * 0.32], fill=(24, 12, 42))
    # Cloaked shadow head & shoulders silhouette
    d.polygon([(cx, S * 0.2), (S * 0.65, S * 0.4), (S * 0.62, S * 0.6), (S * 0.76, S * 0.78),
               (S * 0.24, S * 0.78), (S * 0.38, S * 0.6), (S * 0.35, S * 0.4)], fill=(14, 8, 24))
    # Glowing violet eye slits & purple soul wisps
    for sx in (-1, 1):
        ex = cx + sx * S * 0.07
        d.polygon([(ex - S * 0.045, S * 0.43), (ex + S * 0.045, S * 0.42), (ex, S * 0.455)], fill=(225, 120, 255))
    for k in range(5):
        a = k * 2 * math.pi / 5 + 0.4
        x0, y0 = cx + math.cos(a) * S * 0.24, cy + math.sin(a) * S * 0.24
        x1, y1 = cx + math.cos(a + 0.2) * S * 0.39, cy + math.sin(a + 0.2) * S * 0.39
        d.line([(x0, y0), (x1, y1)], fill=(195, 105, 255), width=int(S * 0.016))


def t_titan_grip(d, S):
    # Colossal two-handed titan greatsword with runed crossguard
    # Blade diagonal from bottom-left hilt to top-right point
    d.polygon([(S * 0.3, S * 0.56), (S * 0.44, S * 0.42), (S * 0.9, S * 0.08), (S * 0.94, S * 0.12), (S * 0.62, S * 0.72)], fill=(215, 226, 240), outline=(55, 65, 85))
    d.line([(S * 0.38, S * 0.56), (S * 0.88, S * 0.14)], fill=(255, 255, 255), width=int(S * 0.016))
    # Broad gold crossguard
    d.polygon([(S * 0.18, S * 0.42), (S * 0.25, S * 0.35), (S * 0.66, S * 0.66), (S * 0.59, S * 0.73)], fill=(240, 186, 64), outline=(110, 70, 15))
    # Leather grip + pommel
    d.line([(S * 0.28, S * 0.66), (S * 0.14, S * 0.86)], fill=(95, 52, 26), width=int(S * 0.055))
    d.polygon(regular_poly(S * 0.14, S * 0.86, S * 0.065, 6), fill=(245, 195, 70), outline=(100, 65, 10))
    # Rune gem on crossguard center
    d.polygon(regular_poly(S * 0.42, S * 0.54, S * 0.045, 4), fill=(255, 90, 50), outline=(255, 235, 170))


def t_shield_wall(d, S):
    # Massive kite tower shield with wall battlement emblem and golden border
    pts = [(S * 0.22, S * 0.14), (S * 0.78, S * 0.14), (S * 0.8, S * 0.52), (S * 0.5, S * 0.9), (S * 0.2, S * 0.52)]
    d.polygon(pts, fill=(68, 88, 125), outline=(240, 195, 80), width=int(S * 0.04))
    inner = [(S * 0.28, S * 0.2), (S * 0.72, S * 0.2), (S * 0.73, S * 0.5), (S * 0.5, S * 0.82), (S * 0.27, S * 0.5)]
    d.polygon(inner, fill=(42, 58, 92))
    # Battlement castle emblem
    d.rectangle([S * 0.35, S * 0.36, S * 0.65, S * 0.62], fill=(232, 195, 95))
    for x in (0.35, 0.47, 0.59):
        d.rectangle([S * x, S * 0.29, S * (x + 0.06), S * 0.38], fill=(232, 195, 95))
    d.rectangle([S * 0.465, S * 0.48, S * 0.535, S * 0.62], fill=(42, 58, 92))


def t_poison_master(d, S):
    # Emerald poison vial spilling venom into a toxic skull puddle with bubbles
    # Vial tilted top-left
    d.polygon([(S * 0.26, S * 0.12), (S * 0.44, S * 0.22), (S * 0.28, S * 0.48), (S * 0.14, S * 0.32)], fill=(120, 245, 90), outline=(25, 95, 20))
    d.rectangle([S * 0.32, S * 0.1, S * 0.44, S * 0.16], fill=(110, 72, 38))  # cork
    # Toxic puddle at bottom
    d.ellipse([S * 0.18, S * 0.68, S * 0.84, S * 0.9], fill=(65, 185, 45), outline=(150, 255, 100), width=5)
    # Skull bubbling in poison
    d.ellipse([S * 0.44, S * 0.48, S * 0.72, S * 0.76], fill=(225, 242, 196), outline=(45, 100, 30), width=5)
    for sx in (-1, 1):
        ex = S * 0.58 + sx * S * 0.065
        d.ellipse([ex - S * 0.035, S * 0.59, ex + S * 0.035, S * 0.67], fill=(30, 70, 20))
    for bx, by, br in ((0.3, 0.6, 0.035), (0.76, 0.56, 0.03), (0.38, 0.78, 0.025)):
        d.ellipse([(bx - br) * S, (by - br) * S, (bx + br) * S, (by + br) * S], outline=(200, 255, 140), width=5)


def t_shadow_kill(d, S):
    # Violet-black masked face crossed by lethal crimson-purple twin daggers
    cx, cy = S * 0.5, S * 0.48
    d.polygon(regular_poly(cx, cy, S * 0.34, 8, math.pi / 8), fill=(38, 24, 64), outline=(145, 85, 230), width=6)
    for sx in (-1, 1):
        ex = cx + sx * S * 0.075
        d.polygon([(ex - S * 0.05, S * 0.44), (ex + S * 0.05, S * 0.43), (ex, S * 0.47)], fill=(255, 65, 120))
    # Twin crossed daggers forming X behind/above
    for sgn in (-1, 1):
        x_tip = cx - sgn * S * 0.36
        x_hilt = cx + sgn * S * 0.32
        d.line([(x_hilt, S * 0.88), (x_tip, S * 0.12)], fill=(225, 232, 248), width=int(S * 0.04))
        d.polygon([(x_tip, S * 0.06), (x_tip - S * 0.03, S * 0.16), (x_tip + S * 0.03, S * 0.16)], fill=(255, 90, 120))
        d.line([(x_hilt - S * 0.06, S * 0.82), (x_hilt + S * 0.06, S * 0.88)], fill=(245, 195, 70), width=int(S * 0.03))


def t_soul_siphon(d, S):
    # Demonic fel-green clawed hand siphoning spirit essence into a glowing soul gem
    cx, cy = S * 0.5, S * 0.5
    # Swirling green soul tendrils flowing right to left into gem
    for k in range(4):
        yy = S * (0.24 + k * 0.15)
        pts = [(S * 0.9, yy - S * 0.05), (S * 0.68, yy + S * 0.05), (S * 0.52, yy - S * 0.03), (S * 0.34, S * 0.5)]
        d.line(pts, fill=(70, 230, 90), width=int(S * 0.03), joint="curve")
    # Soul gem diamond on left-center
    gx, gy = S * 0.32, S * 0.5
    d.polygon([(gx, gy - S * 0.24), (gx + S * 0.15, gy), (gx, gy + S * 0.24), (gx - S * 0.15, gy)], fill=(60, 220, 95), outline=(205, 255, 180))
    d.polygon([(gx, gy - S * 0.15), (gx + S * 0.08, gy), (gx, gy + S * 0.15), (gx - S * 0.08, gy)], fill=(210, 255, 215))
    # Dark spectral soul face emerging from right
    d.ellipse([S * 0.62, S * 0.28, S * 0.9, S * 0.66], fill=(40, 130, 65, 210), outline=(120, 255, 130), width=4)
    for sx in (-1, 1):
        ex = S * 0.76 + sx * S * 0.055
        d.ellipse([ex - S * 0.025, S * 0.4, ex + S * 0.025, S * 0.45], fill=(12, 40, 20))


def t_chaos_flame(d, S):
    # Fel green chaotic inferno vortex with demonic horns
    cx, cy = S * 0.5, S * 0.54
    for r, col in ((S * 0.4, (25, 110, 35)), (S * 0.31, (55, 205, 60)), (S * 0.2, (165, 255, 110))):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=col)
    # Dark green flame tongues twisting upward
    for k in range(6):
        a = k * math.pi / 3
        p0 = (cx + math.cos(a) * S * 0.2, cy + math.sin(a) * S * 0.2)
        p1 = (cx + math.cos(a + 0.35) * S * 0.44, cy + math.sin(a + 0.35) * S * 0.44)
        p2 = (cx + math.cos(a + 0.2) * S * 0.28, cy + math.sin(a + 0.2) * S * 0.28)
        d.polygon([p0, p1, p2], fill=(110, 245, 85))
    # Dark demon skull silhouette in core
    d.ellipse([cx - S * 0.11, cy - S * 0.12, cx + S * 0.11, cy + S * 0.11], fill=(16, 48, 22))
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.04, cy - S * 0.02), (cx + sx * S * 0.085, cy - S * 0.035), (cx + sx * S * 0.06, cy + S * 0.015)], fill=(190, 255, 110))


def t_avenging_wrath(d, S):
    # Golden angel wings of light flanking a blazing warhammer of wrath
    cx, cy = S * 0.5, S * 0.44
    for sx in (-1, 1):
        for f_i in range(4):
            r_off = f_i * 0.055
            pts = [(cx + sx * S * 0.12, cy + S * (0.02 + r_off * 0.5)),
                   (cx + sx * S * (0.34 + r_off), S * (0.12 + r_off * 1.4)),
                   (cx + sx * S * (0.28 + r_off * 0.6), S * (0.32 + r_off))]
            d.line(pts, fill=(255, 222, 105), width=int(S * 0.04), joint="curve")
    # Vertical blazing hammer in center
    d.rectangle([cx - S * 0.11, S * 0.16, cx + S * 0.11, S * 0.34], fill=(255, 210, 85), outline=(140, 90, 15), width=5)
    d.rectangle([cx - S * 0.025, S * 0.34, cx + S * 0.025, S * 0.84], fill=(210, 150, 50))


def t_divine_shield(d, S):
    # Radiant translucent golden invulnerability bubble with runed cross and sparkles
    cx, cy = S * 0.5, S * 0.52
    for r, col, w in ((S * 0.42, (255, 215, 95), 0.025), (S * 0.36, (255, 245, 195), 0.015)):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col, width=int(S * w))
    d.ellipse([cx - S * 0.34, cy - S * 0.34, cx + S * 0.34, cy + S * 0.34], fill=(245, 195, 65))
    d.ellipse([cx - S * 0.26, cy - S * 0.26, cx + S * 0.26, cy + S * 0.26], fill=(255, 232, 145))
    # Cross + specular shine arc on bubble
    d.rounded_rectangle([cx - S * 0.05, cy - S * 0.2, cx + S * 0.05, cy + S * 0.2], radius=8, fill=(255, 255, 240))
    d.rounded_rectangle([cx - S * 0.2, cy - S * 0.05, cx + S * 0.2, cy + S * 0.05], radius=8, fill=(255, 255, 240))
    d.arc([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], start=200, end=255, fill=(255, 255, 255), width=int(S * 0.03))


def t_eclipse(d, S):
    # Celestial eclipse: golden corona ring with dark moon core & crescent overlap
    cx, cy = S * 0.5, S * 0.48
    d.polygon(star_pts(cx, cy, S * 0.43, S * 0.31, 16), fill=(255, 180, 45), outline=(255, 232, 130))
    d.ellipse([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], fill=(255, 215, 100))
    # Crescent moon overlapping left-lower
    mx, my = cx - S * 0.08, cy + S * 0.05
    d.ellipse([mx - S * 0.26, my - S * 0.26, mx + S * 0.26, my + S * 0.26], fill=(28, 40, 85), outline=(185, 230, 255), width=6)
    d.ellipse([mx - S * 0.16, my - S * 0.28, mx + S * 0.32, my + S * 0.18], fill=(255, 215, 100))
    for sx, sy in ((0.2, 0.2), (0.8, 0.22), (0.82, 0.76), (0.2, 0.8)):
        d.polygon(star_pts(sx * S, sy * S, S * 0.04, S * 0.015, 4), fill=(255, 250, 215))


def t_nature_blessing(d, S):
    # Living World Tree sapling in glowing emerald blessing circle with leaves & light motes
    cx, cy = S * 0.5, S * 0.56
    d.ellipse([S * 0.16, S * 0.14, S * 0.84, S * 0.86], fill=(32, 115, 52), outline=(150, 245, 120), width=8)
    # Trunk & branches
    d.polygon([(cx - S * 0.05, S * 0.78), (cx - S * 0.035, S * 0.48), (cx - S * 0.16, S * 0.36), (cx - S * 0.13, S * 0.34),
               (cx, S * 0.44), (cx + S * 0.13, S * 0.32), (cx + S * 0.16, S * 0.34), (cx + S * 0.035, S * 0.5),
               (cx + S * 0.05, S * 0.78)], fill=(130, 86, 44))
    # Leaf canopy puffs
    for lx, ly, lr in ((0.38, 0.38, 0.12), (0.5, 0.3, 0.14), (0.62, 0.38, 0.12), (0.45, 0.44, 0.11), (0.56, 0.44, 0.11)):
        d.ellipse([(lx - lr) * S, (ly - lr) * S, (lx + lr) * S, (ly + lr) * S], fill=(105, 225, 85), outline=(200, 255, 150))
    # Roots & blessing sparkles
    for sx in (-1, 1):
        d.line([(cx, S * 0.76), (cx + sx * S * 0.14, S * 0.8)], fill=(130, 86, 44), width=int(S * 0.03))


def t_elemental_overload(d, S):
    # Triple lightning storm: concentric storm runes with three intertwined bolts
    cx, cy = S * 0.5, S * 0.5
    d.ellipse([cx - S * 0.4, cy - S * 0.4, cx + S * 0.4, cy + S * 0.4], outline=(95, 205, 255), width=int(S * 0.03))
    d.ellipse([cx - S * 0.32, cy - S * 0.32, cx + S * 0.32, cy + S * 0.32], outline=(255, 200, 65), width=int(S * 0.018))
    for dx, col in ((-0.16, (255, 215, 80)), (0.0, (235, 250, 255)), (0.16, (95, 215, 255))):
        bx = cx + dx * S
        bolt = [(bx + S * 0.06, S * 0.12), (bx - S * 0.07, S * 0.5), (bx + S * 0.03, S * 0.5), (bx - S * 0.05, S * 0.88)]
        d.line(bolt, fill=col, width=int(S * 0.042), joint="curve")


def t_stormstrike(d, S):
    # Twin warglaive/hammer strike wreathed in golden-blue lightning
    cx = S * 0.5
    # Hammer head struck by lightning diagonal
    d.line([(S * 0.28, S * 0.78), (S * 0.64, S * 0.24)], fill=(125, 78, 38), width=int(S * 0.05))
    d.polygon([(S * 0.46, S * 0.12), (S * 0.72, S * 0.18), (S * 0.78, S * 0.36), (S * 0.52, S * 0.4)], fill=(175, 195, 215), outline=(245, 215, 90))
    # Jagged lightning bolt striking down the hammer
    d.line([(S * 0.85, S * 0.06), (S * 0.62, S * 0.32), (S * 0.74, S * 0.36), (S * 0.42, S * 0.72), (S * 0.5, S * 0.72), (S * 0.24, S * 0.94)],
           fill=(255, 225, 80), width=int(S * 0.042), joint="curve")
    d.line([(S * 0.85, S * 0.06), (S * 0.62, S * 0.32), (S * 0.74, S * 0.36), (S * 0.42, S * 0.72), (S * 0.5, S * 0.72), (S * 0.24, S * 0.94)],
           fill=(255, 255, 235), width=int(S * 0.018), joint="curve")


# ---------------------------------------------------------------------------
# Class emblems
# ---------------------------------------------------------------------------

def emblem_mage(d, S):
    cx, cy = S * 0.5, S * 0.5
    d.polygon(regular_poly(cx, cy, S * 0.39, 6, math.pi / 6), outline=(130, 220, 255), width=int(S * 0.028))
    # Arcane star + frost crystal center
    d.polygon(star_pts(cx, cy, S * 0.34, S * 0.13, 5), fill=(72, 165, 255), outline=(230, 248, 255))
    d.polygon(regular_poly(cx, cy, S * 0.14, 4, math.pi / 4), fill=(245, 252, 255))


def emblem_priest(d, S):
    cx = S * 0.5
    # Winged golden cross with halo ring
    d.ellipse([cx - S * 0.36, S * 0.12, cx + S * 0.36, S * 0.84], outline=(255, 220, 110), width=int(S * 0.035))
    for sx in (-1, 1):
        for k in range(3):
            y = S * (0.32 + k * 0.09)
            d.polygon([(cx + sx * S * 0.12, y + S * 0.05), (cx + sx * S * (0.36 - k * 0.02), y - S * 0.08),
                       (cx + sx * S * (0.32 - k * 0.02), y + S * 0.06)], fill=(255, 238, 170))
    d.rectangle([cx - S * 0.055, S * 0.2, cx + S * 0.055, S * 0.82], fill=(255, 236, 150), outline=(160, 110, 20))
    d.rectangle([cx - S * 0.22, S * 0.36, cx + S * 0.22, S * 0.47], fill=(255, 236, 150), outline=(160, 110, 20))


def emblem_warrior(d, S):
    # Crimson shield with twin crossed battleaxes
    for sx in (-1, 1):
        d.line([(cx_x := S * (0.5 - sx * 0.26), S * 0.84), (S * (0.5 + sx * 0.26), S * 0.16)], fill=(110, 72, 38), width=int(S * 0.04))
        hx, hy = S * (0.5 + sx * 0.24), S * 0.22
        d.polygon([(hx - S * 0.1, hy - S * 0.08), (hx + S * 0.1, hy - S * 0.1), (hx + sx * S * 0.06, hy + S * 0.1), (hx - sx * S * 0.05, hy + S * 0.06)], fill=(220, 230, 244), outline=(50, 55, 70))
    d.polygon([(S * 0.28, S * 0.24), (S * 0.72, S * 0.24), (S * 0.7, S * 0.62), (S * 0.5, S * 0.86), (S * 0.3, S * 0.62)], fill=(185, 38, 32), outline=(245, 200, 85), width=int(S * 0.025))
    d.polygon([(S * 0.5, S * 0.32), (S * 0.61, S * 0.5), (S * 0.5, S * 0.72), (S * 0.39, S * 0.5)], fill=(250, 205, 95))


def emblem_rogue(d, S):
    # Twin curved daggers in X with green poison gem between them
    for sx in (-1, 1):
        d.polygon([(S * (0.5 - sx * 0.34), S * 0.16), (S * (0.5 - sx * 0.22), S * 0.15), (S * (0.5 + sx * 0.28), S * 0.78), (S * (0.5 + sx * 0.2), S * 0.8)],
                  fill=(225, 235, 248), outline=(55, 70, 85))
        d.line([(S * (0.5 + sx * 0.19), S * 0.78), (S * (0.5 + sx * 0.28), S * 0.86)], fill=(110, 72, 38), width=int(S * 0.035))
    d.ellipse([S * 0.38, S * 0.4, S * 0.62, S * 0.64], fill=(70, 220, 80), outline=(210, 255, 170), width=5)


def emblem_warlock(d, S):
    # Horned demon skull in fel-green flames
    cx, cy = S * 0.5, S * 0.52
    for k in range(7):
        a = k * 2 * math.pi / 7 - math.pi / 2
        d.polygon([(cx + math.cos(a - 0.2) * S * 0.26, cy + math.sin(a - 0.2) * S * 0.26),
                   (cx + math.cos(a) * S * 0.44, cy + math.sin(a) * S * 0.44),
                   (cx + math.cos(a + 0.2) * S * 0.26, cy + math.sin(a + 0.2) * S * 0.26)], fill=(95, 230, 70))
    # Curved horns
    for sx in (-1, 1):
        d.line([(cx + sx * S * 0.18, S * 0.36), (cx + sx * S * 0.34, S * 0.2), (cx + sx * S * 0.4, S * 0.08)], fill=(235, 220, 175), width=int(S * 0.055), joint="curve")
    # Skull
    d.ellipse([cx - S * 0.22, S * 0.26, cx + S * 0.22, S * 0.72], fill=(88, 56, 125), outline=(200, 145, 255), width=5)
    d.rectangle([cx - S * 0.13, S * 0.66, cx + S * 0.13, S * 0.8], fill=(88, 56, 125), outline=(200, 145, 255))
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.05, S * 0.5), (cx + sx * S * 0.15, S * 0.47), (cx + sx * S * 0.12, S * 0.57)], fill=(140, 255, 90))


def emblem_paladin(d, S):
    # Silver-blue crusader heater shield with golden warhammer & cross
    d.polygon([(S * 0.22, S * 0.16), (S * 0.78, S * 0.16), (S * 0.76, S * 0.6), (S * 0.5, S * 0.88), (S * 0.24, S * 0.6)], fill=(48, 92, 168), outline=(248, 206, 88), width=int(S * 0.032))
    d.rectangle([S * 0.46, S * 0.22, S * 0.54, S * 0.8], fill=(255, 224, 115))
    d.rectangle([S * 0.28, S * 0.34, S * 0.72, S * 0.43], fill=(255, 224, 115))


def emblem_druid(d, S):
    # Golden crescent moon + emerald tree
    d.ellipse([S * 0.12, S * 0.14, S * 0.88, S * 0.88], outline=(245, 205, 90), width=int(S * 0.045))
    # Leaves & tree silhouette
    d.ellipse([S * 0.25, S * 0.2, S * 0.75, S * 0.62], fill=(70, 195, 80), outline=(195, 255, 140))
    d.polygon([(S * 0.45, S * 0.8), (S * 0.47, S * 0.52), (S * 0.32, S * 0.42), (S * 0.36, S * 0.39), (S * 0.5, S * 0.47),
               (S * 0.64, S * 0.39), (S * 0.68, S * 0.42), (S * 0.53, S * 0.52), (S * 0.55, S * 0.8)], fill=(115, 76, 38))


def emblem_shaman(d, S):
    # Stormhammer rune with lightning bolt & blue elemental aura ring
    cx, cy = S * 0.5, S * 0.5
    d.ellipse([cx - S * 0.37, cy - S * 0.37, cx + S * 0.37, cy + S * 0.37], outline=(65, 205, 255), width=int(S * 0.03))
    # Hammer crossed with lightning bolt
    d.line([(S * 0.32, S * 0.78), (S * 0.64, S * 0.28)], fill=(120, 74, 38), width=int(S * 0.055))
    d.polygon([(S * 0.44, S * 0.18), (S * 0.76, S * 0.24), (S * 0.8, S * 0.44), (S * 0.48, S * 0.38)], fill=(175, 195, 218), outline=(70, 85, 110))
    d.polygon([(S * 0.24, S * 0.14), (S * 0.4, S * 0.34), (S * 0.32, S * 0.38), (S * 0.42, S * 0.58), (S * 0.14, S * 0.3), (S * 0.22, S * 0.27)], fill=(255, 232, 85))


EMBLEM_MAP = {
    "mage": (emblem_mage, (26, 88, 168), (10, 28, 72), (110, 205, 255)),
    "priest": (emblem_priest, (168, 132, 50), (55, 40, 12), (255, 222, 115)),
    "warrior": (emblem_warrior, (152, 42, 36), (48, 12, 12), (245, 200, 90)),
    "rogue": (emblem_rogue, (78, 108, 48), (20, 32, 14), (210, 195, 85)),
    "warlock": (emblem_warlock, (92, 38, 138), (26, 10, 44), (150, 235, 90)),
    "paladin": (emblem_paladin, (176, 124, 28), (56, 36, 8), (255, 215, 95)),
    "druid": (emblem_druid, (38, 112, 54), (12, 38, 18), (130, 230, 105)),
    "shaman": (emblem_shaman, (24, 112, 168), (8, 34, 62), (85, 215, 255)),
}


# ---------------------------------------------------------------------------
# Item & Armor/Weapon drawing functions
# ---------------------------------------------------------------------------

def draw_armor_item(d, S, slot, style, armor_kind):
    """slot in ('head','chest','legs','feet'); style specific per item id; armor_kind in cloth/leather/mail/plate."""
    palettes = {
        # item short id -> (primary, secondary, accent metal)
        "mage_hat": ((44, 112, 210), (210, 178, 90), (120, 205, 255)),
        "mage_robe": ((40, 104, 202), (232, 194, 96), (120, 210, 255)),
        "priest_crown": ((242, 236, 220), (248, 200, 78), (255, 248, 210)),
        "priest_robe": ((240, 236, 226), (236, 190, 76), (255, 250, 225)),
        "might_helm": ((116, 42, 42), (236, 186, 72), (210, 60, 45)),
        "might_chest": ((168, 46, 38), (240, 192, 78), (130, 140, 160)),
        "bloodfang_hood": ((52, 48, 62), (185, 48, 52), (130, 50, 60)),
        "bloodfang_chest": ((58, 52, 64), (195, 44, 50), (230, 205, 120)),
        "nemesis_skull": ((44, 32, 62), (110, 215, 80), (235, 222, 195)),
        "nemesis_robe": ((40, 26, 58), (175, 52, 205), (110, 230, 90)),
        "cenarion_helm": ((108, 74, 40), (92, 188, 78), (220, 232, 170)),
        "cenarion_chest": ((98, 68, 38), (74, 168, 66), (165, 220, 110)),
        "earthfury_helm": ((62, 94, 118), (110, 210, 250), (196, 148, 70)),
        "earthfury_chest": ((56, 86, 110), (105, 205, 250), (205, 158, 78)),
        "crusader_helm": ((182, 196, 216), (245, 204, 88), (62, 118, 200)),
        "crusader_chest": ((188, 202, 222), (246, 206, 90), (58, 116, 205)),
        "crusader_legs": ((172, 188, 210), (240, 198, 86), (50, 60, 80)),
        "crusader_boots": ((166, 182, 204), (238, 196, 85), (50, 60, 80)),
    }
    c_main, c_trim, c_acc = palettes.get(style, ((140, 150, 165), (230, 190, 80), (90, 180, 255)))
    c_dark = tuple(int(c * 0.58) for c in c_main)
    c_hi = tuple(min(255, int(c * 1.22)) for c in c_main)

    if slot == "head":
        if style in ("mage_hat",):
            # Archmage pointed wizard hood with wide brim & arcane gem
            d.polygon([(S * 0.12, S * 0.52), (S * 0.88, S * 0.52), (S * 0.62, S * 0.44), (S * 0.72, S * 0.12), (S * 0.46, S * 0.26), (S * 0.3, S * 0.46)], fill=c_main, outline=c_trim)
            d.line([(S * 0.12, S * 0.52), (S * 0.88, S * 0.52)], fill=c_trim, width=int(S * 0.035))
            d.polygon([(S * 0.5, S * 0.28), (S * 0.56, S * 0.36), (S * 0.5, S * 0.43), (S * 0.44, S * 0.36)], fill=c_acc, outline=(255, 255, 255))
        elif style in ("priest_crown",):
            # Golden halo crown with jewels & flowing white veil
            d.polygon([(S * 0.24, S * 0.42), (S * 0.2, S * 0.88), (S * 0.8, S * 0.88), (S * 0.76, S * 0.42)], fill=c_main, outline=c_trim)
            d.polygon([(S * 0.2, S * 0.42), (S * 0.24, S * 0.2), (S * 0.38, S * 0.34), (S * 0.5, S * 0.1), (S * 0.62, S * 0.34), (S * 0.76, S * 0.2), (S * 0.8, S * 0.42)], fill=c_trim, outline=(140, 95, 20))
            d.ellipse([S * 0.44, S * 0.28, S * 0.56, S * 0.4], fill=(255, 250, 215))
            d.ellipse([S * 0.18, S * 0.12, S * 0.82, S * 0.44], outline=(255, 232, 130), width=10)
        elif style in ("might_helm", "crusader_helm"):
            # Plate helm with T-visor + horns/crest
            d.rounded_rectangle([S * 0.26, S * 0.22, S * 0.74, S * 0.8], radius=40, fill=c_main if style == "might_helm" else (184, 198, 218), outline=c_trim, width=12)
            d.polygon([(S * 0.3, S * 0.38), (S * 0.7, S * 0.38), (S * 0.7, S * 0.46), (S * 0.54, S * 0.46), (S * 0.54, S * 0.72), (S * 0.46, S * 0.72), (S * 0.46, S * 0.46), (S * 0.3, S * 0.46)], fill=(20, 22, 30))
            if style == "might_helm":
                # Twin great curved ram/bull horns
                for sx in (-1, 1):
                    pts = [(S * (0.5 + sx * 0.22), S * 0.34), (S * (0.5 + sx * 0.38), S * 0.2), (S * (0.5 + sx * 0.42), S * 0.06)]
                    d.line(pts, fill=(238, 226, 190), width=int(S * 0.065), joint="curve")
            else:
                # Blue plume crest on top
                d.polygon([(S * 0.44, S * 0.22), (S * 0.5, S * 0.06), (S * 0.6, S * 0.14), (S * 0.56, S * 0.23)], fill=c_acc, outline=(230, 240, 255))
                d.rectangle([S * 0.48, S * 0.46, S * 0.52, S * 0.76], fill=c_trim)
        elif style == "bloodfang_hood":
            # Dark rogue leather hood with crimson fangs & mask
            d.polygon([(S * 0.5, S * 0.1), (S * 0.8, S * 0.36), (S * 0.74, S * 0.86), (S * 0.26, S * 0.86), (S * 0.2, S * 0.36)], fill=c_main, outline=c_trim, width=10)
            d.ellipse([S * 0.32, S * 0.38, S * 0.68, S * 0.66], fill=(20, 18, 28))
            for sx in (-1, 1):
                ex = S * (0.5 + sx * 0.085)
                d.polygon([(ex - S * 0.04, S * 0.48), (ex + S * 0.04, S * 0.48), (ex, S * 0.52)], fill=(255, 60, 60))
            for fx in (0.42, 0.53):
                d.polygon([(S * fx, S * 0.62), (S * (fx + 0.05), S * 0.62), (S * (fx + 0.025), S * 0.74)], fill=(245, 235, 215))
        elif style == "nemesis_skull":
            # Demon skull hood with green fel horns
            for sx in (-1, 1):
                d.line([(S * (0.5 + sx * 0.24), S * 0.36), (S * (0.5 + sx * 0.38), S * 0.2), (S * (0.5 + sx * 0.44), S * 0.08)], fill=(110, 220, 80), width=int(S * 0.06), joint="curve")
            d.polygon([(S * 0.5, S * 0.12), (S * 0.8, S * 0.38), (S * 0.74, S * 0.86), (S * 0.26, S * 0.86), (S * 0.2, S * 0.38)], fill=c_main, outline=(150, 85, 210), width=10)
            d.ellipse([S * 0.32, S * 0.32, S * 0.68, S * 0.68], fill=(226, 214, 186))
            for sx in (-1, 1):
                ex = S * (0.5 + sx * 0.085)
                d.ellipse([ex - S * 0.045, S * 0.44, ex + S * 0.045, S * 0.54], fill=(60, 235, 80))
        elif style == "cenarion_helm":
            # Living bark hood with branching antlers & green leaves
            for sx in (-1, 1):
                ax = S * (0.5 + sx * 0.18)
                d.line([(ax, S * 0.36), (ax + sx * S * 0.12, S * 0.2), (ax + sx * S * 0.18, S * 0.06)], fill=(150, 110, 60), width=int(S * 0.045), joint="curve")
                d.line([(ax + sx * S * 0.1, S * 0.23), (ax + sx * S * 0.04, S * 0.12)], fill=(150, 110, 60), width=int(S * 0.035))
            d.polygon([(S * 0.5, S * 0.2), (S * 0.78, S * 0.42), (S * 0.72, S * 0.86), (S * 0.28, S * 0.86), (S * 0.22, S * 0.42)], fill=c_main, outline=(145, 105, 55), width=10)
            for lx, ly in ((0.3, 0.3), (0.7, 0.3), (0.36, 0.2), (0.64, 0.2)):
                d.ellipse([(lx - 0.05) * S, (ly - 0.03) * S, (lx + 0.05) * S, (ly + 0.03) * S], fill=c_acc)
        elif style == "earthfury_helm":
            # Mail helm with storm elemental crest & lightning runes
            d.polygon([(S * 0.5, S * 0.12), (S * 0.8, S * 0.34), (S * 0.76, S * 0.84), (S * 0.24, S * 0.84), (S * 0.2, S * 0.34)], fill=c_main, outline=c_trim, width=10)
            # Chainmail texture dots
            for r in range(6):
                for c in range(5):
                    x = S * (0.32 + c * 0.09) + (S * 0.04 if r % 2 else 0)
                    y = S * (0.46 + r * 0.06)
                    d.ellipse([x - 9, y - 9, x + 9, y + 9], outline=(160, 180, 200), width=3)
            # Blue storm rune visor slit
            d.rectangle([S * 0.32, S * 0.4, S * 0.68, S * 0.47], fill=(120, 225, 255))
            d.line([(S * 0.54, S * 0.1), (S * 0.46, S * 0.3), (S * 0.55, S * 0.3), (S * 0.48, S * 0.46)], fill=(230, 250, 255), width=8)
        else:
            # Generic mail/plate helm
            d.rounded_rectangle([S * 0.25, S * 0.2, S * 0.75, S * 0.82], radius=60, fill=c_main, outline=c_trim, width=10)
            d.rectangle([S * 0.31, S * 0.42, S * 0.69, S * 0.48], fill=(25, 28, 36))

    elif slot == "chest":
        # Armor tunic / robe body with pauldrons & trim
        robe_long = armor_kind == "cloth"
        y_bot = 0.92 if robe_long else 0.82
        # Shoulders / pauldrons
        for sx in (-1, 1):
            px = S * (0.5 + sx * 0.28)
            col_p = c_trim if style in ("might_chest", "crusader_chest", "earthfury_chest") else c_main
            d.ellipse([px - S * 0.13, S * 0.14, px + S * 0.13, S * 0.38], fill=col_p, outline=c_trim, width=8)
            if style in ("might_chest", "crusader_chest"):
                # Layered gold rim lame on pauldron
                d.arc([px - S * 0.14, S * 0.14, px + S * 0.14, S * 0.4], start=0, end=180, fill=c_trim, width=10)
        # Torso body polygon
        d.polygon([(S * 0.32, S * 0.2), (S * 0.68, S * 0.2), (S * 0.78, S * 0.44), (S * (0.74 if not robe_long else 0.78), y_bot),
                   (S * (0.26 if not robe_long else 0.22), y_bot), (S * 0.22, S * 0.44)], fill=c_main, outline=c_dark, width=8)
        # Center tabard stripe & belt
        d.polygon([(S * 0.42, S * 0.21), (S * 0.58, S * 0.21), (S * 0.6, y_bot), (S * 0.4, y_bot)], fill=c_trim)
        d.rectangle([S * 0.27, S * 0.54, S * 0.73, S * 0.6], fill=(72, 46, 26))
        d.rectangle([S * 0.46, S * 0.525, S * 0.54, S * 0.62], fill=c_trim)
        if armor_kind == "plate":
            # Metallic breastplate sheen V & central ridge
            d.polygon([(S * 0.3, S * 0.24), (S * 0.7, S * 0.24), (S * 0.62, S * 0.52), (S * 0.38, S * 0.52)], fill=c_hi)
            d.line([(S * 0.5, S * 0.24), (S * 0.5, S * 0.53)], fill=c_trim, width=6)
        elif armor_kind == "leather":
            # Crossed leather harness straps & studs
            for sx in (-1, 1):
                d.line([(S * (0.5 - sx * 0.2), S * 0.22), (S * (0.5 + sx * 0.16), S * 0.56)], fill=c_dark, width=14)
            for k in range(6):
                d.ellipse([S * (0.32 + k * 0.06) - 5, S * 0.38 - 5, S * (0.32 + k * 0.06) + 5, S * 0.38 + 5], fill=c_acc)
        elif armor_kind == "mail":
            # Scale/mail rows across torso
            for r in range(6):
                for c in range(7):
                    x = S * (0.32 + c * 0.06) + (S * 0.03 if r % 2 else 0)
                    y = S * (0.24 + r * 0.05)
                    d.arc([x - 12, y - 12, x + 12, y + 12], start=0, end=180, fill=(185, 205, 225), width=3)
        # Emblem in center for specific sets
        if style in ("mage_robe", "priest_robe", "crusader_chest"):
            d.polygon(regular_poly(S * 0.5, S * 0.35, S * 0.05, 4, math.pi / 4), fill=c_acc if style != "crusader_chest" else (210, 42, 38))
        elif style in ("nemesis_robe", "bloodfang_chest"):
            d.polygon([(S * 0.42, S * 0.3), (S * 0.58, S * 0.3), (S * 0.5, S * 0.44)], fill=c_acc)

    elif slot == "legs":
        # Leg greaves pair
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.09, S * 0.14), (lx + S * 0.09, S * 0.14), (lx + S * 0.075, S * 0.84), (lx - S * 0.075, S * 0.84)], fill=c_main, outline=c_dark, width=6)
            d.rectangle([lx - S * 0.085, S * 0.14, lx + S * 0.085, S * 0.22], fill=c_trim)
            d.ellipse([lx - S * 0.075, S * 0.45, lx + S * 0.075, S * 0.6], fill=c_hi, outline=c_trim, width=5)

    elif slot == "feet":
        # Armored boots pair
        for sx in (-1, 1):
            bx = S * (0.5 + sx * 0.14)
            d.rounded_rectangle([bx - S * 0.075, S * 0.16, bx + S * 0.075, S * 0.7], radius=20, fill=c_main, outline=c_dark, width=6)
            d.rectangle([bx - S * 0.08, S * 0.16, bx + S * 0.08, S * 0.24], fill=c_trim)
            toe_x = bx + sx * S * 0.06
            d.polygon([(bx - S * 0.075, S * 0.66), (bx + S * 0.075, S * 0.66), (toe_x + S * 0.06, S * 0.8), (toe_x - S * 0.06, S * 0.82)], fill=c_main, outline=c_trim)


def draw_weapon_item(d, S, style):
    if style == "mage_staff":
        # Atiesh, Greatstaff of the Guardian: ornate golden curved crow/mage head + glowing violet-blue crystal + 3 feathers
        d.line([(S * 0.24, S * 0.92), (S * 0.68, S * 0.22)], fill=(128, 84, 44), width=int(S * 0.048))
        d.line([(S * 0.24, S * 0.92), (S * 0.68, S * 0.22)], fill=(170, 115, 58), width=int(S * 0.02))
        # Golden winged headpiece
        hx, hy = S * 0.68, S * 0.22
        for sx in (-1, 1):
            d.polygon([(hx, hy + S * 0.04), (hx + sx * S * 0.2, hy - S * 0.12), (hx + sx * S * 0.16, hy + S * 0.08), (hx + sx * S * 0.06, hy + S * 0.1)], fill=(248, 206, 88), outline=(130, 86, 20))
        d.ellipse([hx - S * 0.12, hy - S * 0.12, hx + S * 0.12, hy + S * 0.12], fill=(248, 206, 88), outline=(120, 80, 15), width=8)
        # Central arcane crystal
        d.polygon([(hx, hy - S * 0.17), (hx + S * 0.08, hy), (hx, hy + S * 0.12), (hx - S * 0.08, hy)], fill=(150, 105, 255), outline=(235, 215, 255))
        # Carved runes along shaft
        for t in (0.4, 0.55, 0.7):
            x = S * (0.24 + 0.44 * (1 - t))
            y = S * (0.92 - 0.7 * (1 - t))
            d.ellipse([x - 10, y - 10, x + 10, y + 10], fill=(120, 220, 255))

    elif style == "priest_staff":
        # Benediction / Anathema holy staff: silver-white shaft + golden ring halo with 4 wings and blue-white gem
        d.line([(S * 0.22, S * 0.9), (S * 0.66, S * 0.24)], fill=(228, 234, 245), width=int(S * 0.045))
        hx, hy = S * 0.66, S * 0.24
        d.ellipse([hx - S * 0.2, hy - S * 0.2, hx + S * 0.2, hy + S * 0.2], outline=(252, 212, 95), width=int(S * 0.035))
        d.ellipse([hx - S * 0.1, hy - S * 0.1, hx + S * 0.1, hy + S * 0.1], fill=(160, 225, 255), outline=(255, 255, 255))
        for a in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
            px, py = hx + math.cos(a) * S * 0.22, hy + math.sin(a) * S * 0.22
            d.polygon([(hx + math.cos(a - 0.25) * S * 0.18, hy + math.sin(a - 0.25) * S * 0.18),
                       (hx + math.cos(a) * S * 0.32, hy + math.sin(a) * S * 0.32),
                       (hx + math.cos(a + 0.25) * S * 0.18, hy + math.sin(a + 0.25) * S * 0.18)], fill=(255, 226, 120))

    elif style == "gorehowl":
        # Gorehowl: massive jagged two-handed orc battleaxe with dark crimson blade edge & skull on shaft
        d.line([(S * 0.18, S * 0.88), (S * 0.76, S * 0.14)], fill=(105, 62, 30), width=int(S * 0.06))
        # Huge crescent jagged axe head at top-right
        pts = [(S * 0.46, S * 0.2), (S * 0.66, S * 0.06), (S * 0.94, S * 0.12), (S * 0.78, S * 0.24), (S * 0.94, S * 0.42),
               (S * 0.7, S * 0.52), (S * 0.56, S * 0.42), (S * 0.44, S * 0.34)]
        d.polygon(pts, fill=(82, 88, 102), outline=(230, 62, 48), width=12)
        # Steel inner bevel highlight
        d.polygon([(S * 0.62, S * 0.15), (S * 0.88, S * 0.15), (S * 0.76, S * 0.24)], fill=(170, 180, 198))
        # Skull riveted on axe neck
        d.ellipse([S * 0.54, S * 0.24, S * 0.72, S * 0.42], fill=(232, 222, 195), outline=(70, 55, 40), width=4)
        for sx in (-1, 1):
            ex = S * 0.63 + sx * S * 0.042
            d.ellipse([ex - 13, S * 0.3, ex + 13, S * 0.34], fill=(35, 20, 15))
        # Leather wrap on handle
        for k in range(6):
            t = 0.25 + k * 0.06
            x, y = S * (0.18 + 0.58 * t), S * (0.88 - 0.74 * t)
            d.line([(x - 14, y - 14), (x + 14, y + 14)], fill=(55, 35, 20), width=6)

    elif style in ("warglaive_mh", "warglaive_oh"):
        # Azzinoth Warglaive: curved handle with iconic massive crescent green-blade moon wing + fiery runes
        flip = -1 if style == "warglaive_oh" else 1
        # Crescent wing centered upper-right
        cx, cy = S * 0.5, S * 0.36
        d.ellipse([cx - S * 0.36, cy - S * 0.3, cx + S * 0.36, cy + S * 0.32], fill=(55, 235, 105), outline=(210, 255, 215), width=10)
        # Inner cutout to form sharp crescent moon blade
        d.polygon([(cx - S * 0.3, cy - S * 0.22), (cx + S * 0.12, cy - S * 0.05), (cx - S * 0.1, cy + S * 0.16), (cx - S * 0.28, cy + S * 0.26)], fill=(38, 32, 48))
        # Metal spine along crescent outer curve
        d.arc([cx - S * 0.36, cy - S * 0.3, cx + S * 0.36, cy + S * 0.32], start=-120, end=110, fill=(92, 104, 118), width=int(S * 0.06))
        # Handle with gold ring & red gem
        hx, hy = S * (0.46 if flip > 0 else 0.54), S * 0.54
        d.line([(hx, hy - S * 0.1), (hx, S * 0.92)], fill=(70, 52, 40), width=int(S * 0.045))
        d.ellipse([hx - S * 0.06, hy - S * 0.06, hx + S * 0.06, hy + S * 0.06], fill=(248, 200, 80), outline=(255, 240, 170))
        d.ellipse([hx - S * 0.03, hy - S * 0.03, hx + S * 0.03, hy + S * 0.03], fill=(230, 40, 60))
        # Warglaive rune spikes on crescent
        for a in (-0.9, -0.4, 0.1, 0.6):
            x0, y0 = cx + math.cos(a) * S * 0.34, cy + math.sin(a) * S * 0.3
            x1, y1 = cx + math.cos(a) * S * 0.44, cy + math.sin(a) * S * 0.38
            d.line([(x0, y0), (x1, y1)], fill=(80, 235, 120), width=int(S * 0.03))

    elif style == "guldan_staff":
        # Gul'dan skull staff: twisted bone-dark shaft topped with demon skull glowing fel green inside ribs
        d.line([(S * 0.24, S * 0.92), (S * 0.62, S * 0.28)], fill=(62, 44, 58), width=int(S * 0.052))
        for t in (0.2, 0.4, 0.6):
            x, y = S * (0.24 + 0.38 * t), S * (0.92 - 0.64 * t)
            d.ellipse([x - 13, y - 13, x + 13, y + 13], fill=(150, 255, 110))
        hx, hy = S * 0.64, S * 0.24
        # Green fel fire aura around skull
        d.ellipse([hx - S * 0.23, hy - S * 0.23, hx + S * 0.23, hy + S * 0.23], fill=(70, 235, 85, 180))
        # Demon skull
        d.ellipse([hx - S * 0.15, hy - S * 0.15, hx + S * 0.15, hy + S * 0.14], fill=(218, 206, 178), outline=(60, 45, 35), width=5)
        for sx in (-1, 1):
            ex = hx + sx * S * 0.062
            d.ellipse([ex - S * 0.04, hy - S * 0.05, ex + S * 0.04, hy + S * 0.025], fill=(50, 255, 80))
            d.line([(hx + sx * S * 0.12, hy - S * 0.1), (hx + sx * S * 0.25, hy - S * 0.26)], fill=(218, 206, 178), width=int(S * 0.045))

    elif style == "druid_staff":
        # Staff of the Natural Guardian: living wood branch staff with emerald heart & golden leaves
        pts = [(S * 0.24, S * 0.92), (S * 0.32, S * 0.68), (S * 0.28, S * 0.5), (S * 0.42, S * 0.34), (S * 0.48, S * 0.16)]
        d.line(pts, fill=(112, 72, 38), width=int(S * 0.06), joint="curve")
        d.line([(S * 0.38, S * 0.36), (S * 0.72, S * 0.24)], fill=(112, 72, 38), width=int(S * 0.045))
        d.line([(S * 0.64, S * 0.26), (S * 0.76, S * 0.1)], fill=(112, 72, 38), width=int(S * 0.035))
        # Emerald orb nestled in branch fork
        d.ellipse([S * 0.48, S * 0.2, S * 0.72, S * 0.44], fill=(60, 225, 95), outline=(220, 255, 185), width=6)
        # Glowing golden leaves
        for lx, ly in ((0.34, 0.52), (0.72, 0.2), (0.8, 0.1), (0.44, 0.22)):
            d.ellipse([(lx - 0.06) * S, (ly - 0.03) * S, (lx + 0.06) * S, (ly + 0.03) * S], fill=(168, 240, 95))

    elif style == "doomhammer":
        # Doomhammer: legendary rectangular runed iron warhammer head with golden runes & leather-bound grip
        # Handle diagonal
        d.line([(S * 0.22, S * 0.88), (S * 0.66, S * 0.34)], fill=(86, 50, 28), width=int(S * 0.06))
        # Hammer head (rectangular block rotated 45 deg via polygon)
        head = [(S * 0.38, S * 0.14), (S * 0.76, S * 0.2), (S * 0.84, S * 0.4), (S * 0.46, S * 0.46)]
        d.polygon(head, fill=(78, 88, 104), outline=(240, 194, 76), width=10)
        d.polygon([(S * 0.42, S * 0.18), (S * 0.72, S * 0.23), (S * 0.75, S * 0.35), (S * 0.46, S * 0.4)], fill=(112, 124, 142))
        # Golden elemental rune bars on head
        for k in range(3):
            x, y = S * (0.5 + k * 0.09), S * (0.25 + k * 0.02)
            d.line([(x, y - 16), (x + 8, y + 22)], fill=(255, 218, 90), width=7)
        # Pommel spike & wrist strap
        d.ellipse([S * 0.18, S * 0.84, S * 0.28, S * 0.94], fill=(225, 180, 75))
        # Lightning spark around hammer head
        d.line([(S * 0.88, S * 0.12), (S * 0.8, S * 0.25), (S * 0.88, S * 0.3), (S * 0.78, S * 0.46)], fill=(140, 225, 255), width=8)

    elif style in ("totem_shield", "shield_off"):
        is_totem = style == "totem_shield"
        main_c = (112, 74, 38) if is_totem else (56, 104, 188)
        trim_c = (110, 215, 255) if is_totem else (244, 200, 80)
        pts = [(S * 0.22, S * 0.14), (S * 0.78, S * 0.14), (S * 0.78, S * 0.58), (S * 0.5, S * 0.9), (S * 0.22, S * 0.58)]
        d.polygon(pts, fill=main_c, outline=(232, 196, 110) if is_totem else trim_c, width=int(S * 0.035))
        # Plank / totem wood vertical lines
        if is_totem:
            for px in (0.36, 0.5, 0.64):
                d.line([(S * px, S * 0.17), (S * px, S * 0.74)], fill=(78, 50, 24), width=6)
        # Lightning bolt totem emblem or holy cross
        if is_totem:
            d.polygon([(S * 0.56, S * 0.2), (S * 0.4, S * 0.5), (S * 0.53, S * 0.5), (S * 0.44, S * 0.8), (S * 0.66, S * 0.44), (S * 0.53, S * 0.44)], fill=trim_c, outline=(255, 255, 255))
        else:
            d.rectangle([S * 0.46, S * 0.22, S * 0.54, S * 0.8], fill=trim_c)
            d.rectangle([S * 0.3, S * 0.36, S * 0.7, S * 0.44], fill=trim_c)

    elif style == "sword_1h":
        # Knight's arming sword: broad steel blade + golden crossguard + blue pommel gem
        d.polygon([(S * 0.84, S * 0.1), (S * 0.9, S * 0.16), (S * 0.36, S * 0.74), (S * 0.28, S * 0.66)], fill=(225, 234, 248), outline=(60, 72, 96))
        d.line([(S * 0.33, S * 0.7), (S * 0.86, S * 0.14)], fill=(255, 255, 255), width=5)
        d.line([(S * 0.2, S * 0.6), (S * 0.44, S * 0.84)], fill=(242, 196, 78), width=int(S * 0.04))
        d.line([(S * 0.32, S * 0.75), (S * 0.16, S * 0.9)], fill=(110, 58, 32), width=int(S * 0.05))
        d.ellipse([S * 0.1, S * 0.86, S * 0.2, S * 0.96], fill=(248, 204, 88), outline=(255, 240, 170))
        d.ellipse([S * 0.13, S * 0.89, S * 0.17, S * 0.93], fill=(70, 160, 255))


ITEM_DRAW_STYLE = {
    "item.class.mage_hat": ("head", "mage_hat"),
    "item.class.mage_robe": ("chest", "mage_robe"),
    "item.class.mage_staff": ("weapon", "mage_staff"),
    "item.class.priest_crown": ("head", "priest_crown"),
    "item.class.priest_robe": ("chest", "priest_robe"),
    "item.class.priest_staff": ("weapon", "priest_staff"),
    "item.class.might_helm": ("head", "might_helm"),
    "item.class.might_chest": ("chest", "might_chest"),
    "item.class.gorehowl": ("weapon", "gorehowl"),
    "item.class.bloodfang_hood": ("head", "bloodfang_hood"),
    "item.class.bloodfang_chest": ("chest", "bloodfang_chest"),
    "item.weapon.warglaive_mh": ("weapon", "warglaive_mh"),
    "item.weapon.warglaive_oh": ("weapon", "warglaive_oh"),
    "item.class.nemesis_skull": ("head", "nemesis_skull"),
    "item.class.nemesis_robe": ("chest", "nemesis_robe"),
    "item.class.guldan_staff": ("weapon", "guldan_staff"),
    "item.class.cenarion_helm": ("head", "cenarion_helm"),
    "item.class.cenarion_chest": ("chest", "cenarion_chest"),
    "item.class.druid_staff": ("weapon", "druid_staff"),
    "item.class.earthfury_helm": ("head", "earthfury_helm"),
    "item.class.earthfury_chest": ("chest", "earthfury_chest"),
    "item.weapon.doomhammer": ("weapon", "doomhammer"),
    "item.weapon.totem_shield": ("weapon", "totem_shield"),
    # Paladin 4-piece crusader set + sword & board from builtin_prototypes.json
    "item.base.crusader_helm": ("head", "crusader_helm"),
    "item.base.crusader_chest": ("chest", "crusader_chest"),
    "item.base.crusader_legs": ("legs", "crusader_legs"),
    "item.base.crusader_boots": ("feet", "crusader_boots"),
    "item.base.sword_1h": ("weapon", "sword_1h"),
    "item.base.shield_off": ("weapon", "shield_off"),
}

ARMOR_MASTERIES = {
    "cloth": ("布甲", ((96, 156, 248), (36, 68, 140))),
    "leather": ("皮甲", ((176, 122, 62), (68, 42, 20))),
    "mail": ("锁甲", ((128, 172, 210), (44, 68, 92))),
    "plate": ("板甲", ((205, 212, 226), (76, 86, 104))),
}
