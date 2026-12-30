"""Generate 44 bespoke HD classic WoW ability icons + 13 buff icons and pack them into
`assets/wce_hd_art.wmap` (syncing `manifest.json` and `assets/asset_manifest.json`).

Deterministic (no hash()). Each icon is supersampled at 512x512 and downsampled to 128x128
with custom thematic silhouettes matching authentic World of Warcraft spell art.
"""
from __future__ import annotations

import io
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFilter

sys.path.insert(0, str(Path(__file__).resolve().parent))

from class_icon_motifs import (  # noqa: E402
    S,
    draw_bevel_frame,
    radial_bg,
    regular_poly,
)
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
WMAP_PATH = ASSETS / "wce_hd_art.wmap"


def make_icon(inner, outer, border, motif_fn) -> bytes:
    canvas = radial_bg(inner, outer).convert("RGBA")
    glow = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    gd = ImageDraw.Draw(glow)
    gd.ellipse([S * 0.18, S * 0.18, S * 0.82, S * 0.82], fill=(*inner, 130))
    glow = glow.filter(ImageFilter.GaussianBlur(54))
    canvas = Image.alpha_composite(canvas, glow)
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    motif_fn(d, S)
    im = Image.alpha_composite(canvas, layer)
    im = draw_bevel_frame(im, border, gem=border)
    im128 = im.resize((128, 128), Image.Resampling.LANCZOS)
    buf = io.BytesIO()
    im128.save(buf, format="PNG", optimize=True)
    return buf.getvalue()


# --- Motif Primitives ---
def _star(d, cx, cy, r_out, r_in, n, fill, outline=None, width=8, rot=0.0):
    pts = []
    for i in range(2 * n):
        a = rot + i * math.pi / n
        r = r_out if i % 2 == 0 else r_in
        pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
    d.polygon(pts, fill=fill, outline=outline, width=width)


def _orb(d, cx, cy, r, core, mid, rim):
    d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=rim)
    d.ellipse([cx - r * 0.78, cy - r * 0.78, cx + r * 0.78, cy + r * 0.78], fill=mid)
    d.ellipse([cx - r * 0.45, cy - r * 0.45, cx + r * 0.45, cy + r * 0.45], fill=core)


def _blade(d, x0, y0, x1, y1, w, col, edge):
    dx, dy = x1 - x0, y1 - y0
    L = max(1.0, math.hypot(dx, dy))
    nx, ny = -dy / L * w, dx / L * w
    mx, my = (x0 + x1) * 0.5, (y0 + y1) * 0.5
    pts = [(x0, y0), (mx + nx, my + ny), (x1, y1), (mx - nx, my - ny)]
    d.polygon(pts, fill=col, outline=edge, width=6)


# --- Individual Iconic Spell Motifs ---
def m_fireball(d, s):
    # Blazing meteor tail + incandescent core
    d.polygon([(s * 0.14, s * 0.84), (s * 0.42, s * 0.30), (s * 0.72, s * 0.58)], fill=(235, 80, 18, 220))
    d.polygon([(s * 0.22, s * 0.76), (s * 0.50, s * 0.34), (s * 0.68, s * 0.52)], fill=(255, 160, 42, 240))
    _orb(d, s * 0.60, s * 0.40, s * 0.23, (255, 250, 210), (255, 175, 50), (245, 75, 16))


def m_frost_nova(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.38, s * 0.15, 8, (150, 235, 255), (235, 252, 255), 8)
    d.ellipse([cx - s * 0.32, cy - s * 0.32, cx + s * 0.32, cy + s * 0.32], outline=(190, 245, 255), width=12)
    _orb(d, cx, cy, s * 0.12, (255, 255, 255), (170, 238, 255), (75, 195, 250))


def m_cone_of_cold(d, s):
    # Sweeping fan of glacial shards bursting diagonally from bottom-left to top-right
    ox, oy = s * 0.18, s * 0.80
    d.polygon([(ox, oy), (s * 0.46, s * 0.12), (s * 0.88, s * 0.54)], fill=(68, 186, 245, 190))
    d.polygon([(ox, oy), (s * 0.56, s * 0.20), (s * 0.80, s * 0.46)], fill=(175, 242, 255, 235))
    for ang, ln in [(-1.05, 0.62), (-0.78, 0.72), (-0.52, 0.60)]:
        x1 = ox + math.cos(ang) * s * ln
        y1 = oy + math.sin(ang) * s * ln
        _blade(d, ox + math.cos(ang) * s * 0.12, oy + math.sin(ang) * s * 0.12, x1, y1, s * 0.04, (230, 250, 255), (70, 190, 248))
    _orb(d, ox, oy, s * 0.10, (255, 255, 255), (140, 230, 255), (50, 165, 240))


def m_arcane_missiles(d, s):
    for (x0, y0, x1, y1) in [(0.16, 0.76, 0.76, 0.22), (0.20, 0.54, 0.84, 0.42), (0.30, 0.84, 0.82, 0.66)]:
        d.line([(s * x0, s * y0), (s * x1, s * y1)], fill=(175, 120, 255, 210), width=18)
        _orb(d, s * x1, s * y1, s * 0.085, (255, 245, 255), (210, 155, 255), (130, 75, 235))


def m_polymorph(d, s):
    # Cute arcane white sheep silhouette with swirling purple magic ring
    cx, cy = s * 0.5, s * 0.52
    d.arc([s * 0.14, s * 0.14, s * 0.86, s * 0.86], 20, 320, fill=(195, 130, 255), width=14)
    for dx, dy, r in [(-0.14, 0.04, 0.14), (0.0, -0.04, 0.16), (0.14, 0.04, 0.14), (-0.08, 0.12, 0.13), (0.08, 0.12, 0.13)]:
        d.ellipse([cx + (dx - r) * s, cy + (dy - r) * s, cx + (dx + r) * s, cy + (dy + r) * s], fill=(242, 238, 248))
    d.ellipse([cx + s * 0.10, cy - s * 0.14, cx + s * 0.30, cy + s * 0.06], fill=(54, 48, 62))
    d.ellipse([cx + s * 0.20, cy - s * 0.08, cx + s * 0.25, cy - s * 0.03], fill=(255, 230, 120))


def m_evocation(d, s):
    cx, cy = s * 0.5, s * 0.5
    for r, col in [(0.36, (70, 150, 255)), (0.26, (130, 215, 255)), (0.16, (235, 250, 255))]:
        d.ellipse([cx - s * r, cy - s * r, cx + s * r, cy + s * r], outline=col, width=14)
    _star(d, cx, cy, s * 0.26, s * 0.09, 4, (240, 252, 255), (100, 200, 255), 8)


def m_mind_blast(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.40, s * 0.14, 6, (185, 72, 255), (245, 195, 255), 8)
    _orb(d, cx, cy, s * 0.18, (255, 235, 255), (190, 80, 255), (95, 25, 165))


def m_mind_flay(d, s):
    # Twin violet psionic beams twisting toward a glowing mind core
    for off, col in [(-0.08, (150, 50, 235)), (0.0, (220, 140, 255)), (0.08, (130, 40, 215))]:
        pts = [(s * (0.15 + i * 0.09), s * (0.5 + off + 0.14 * math.sin(i * 1.1))) for i in range(9)]
        d.line(pts, fill=col, width=14)
    _orb(d, s * 0.78, s * 0.50, s * 0.14, (255, 235, 255), (200, 100, 255), (105, 30, 175))


def m_flash_heal(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.38, s * 0.14, 4, (255, 244, 170), (255, 208, 72), 10)
    d.rectangle([cx - s * 0.07, cy - s * 0.24, cx + s * 0.07, cy + s * 0.24], fill=(255, 255, 240))
    d.rectangle([cx - s * 0.24, cy - s * 0.07, cx + s * 0.24, cy + s * 0.07], fill=(255, 255, 240))


def m_holy_nova(d, s):
    cx, cy = s * 0.5, s * 0.5
    d.ellipse([cx - s * 0.36, cy - s * 0.36, cx + s * 0.36, cy + s * 0.36], outline=(255, 224, 110), width=18)
    _star(d, cx, cy, s * 0.34, s * 0.13, 8, (255, 246, 195), (255, 198, 66), 8)


def m_sw_death(d, s):
    cx, cy = s * 0.5, s * 0.46
    # Dark skull + crimson shadow rune
    d.ellipse([cx - s * 0.22, cy - s * 0.22, cx + s * 0.22, cy + s * 0.18], fill=(215, 198, 232), outline=(95, 32, 138), width=10)
    d.rectangle([cx - s * 0.12, cy + s * 0.10, cx + s * 0.12, cy + s * 0.26], fill=(215, 198, 232), outline=(95, 32, 138), width=8)
    d.ellipse([cx - s * 0.14, cy - s * 0.06, cx - s * 0.04, cy + s * 0.05], fill=(235, 36, 78))
    d.ellipse([cx + s * 0.04, cy - s * 0.06, cx + s * 0.14, cy + s * 0.05], fill=(235, 36, 78))


def m_whirlwind(d, s):
    cx, cy = s * 0.5, s * 0.5
    for ang0 in (0, 120, 240):
        d.arc([cx - s * 0.36, cy - s * 0.36, cx + s * 0.36, cy + s * 0.36], ang0, ang0 + 92, fill=(235, 240, 248), width=22)
        d.arc([cx - s * 0.24, cy - s * 0.24, cx + s * 0.24, cy + s * 0.24], ang0 + 25, ang0 + 105, fill=(255, 148, 62), width=14)


def m_bloodthirst(d, s):
    cx, cy = s * 0.5, s * 0.5
    # Crimson fang / blood droplet + jagged cleave
    d.polygon([(cx, s * 0.14), (cx + s * 0.24, s * 0.58), (cx, s * 0.84), (cx - s * 0.24, s * 0.58)], fill=(215, 22, 28), outline=(255, 130, 110), width=10)
    _blade(d, s * 0.18, s * 0.78, s * 0.82, s * 0.22, s * 0.06, (255, 232, 218), (185, 20, 24))


def m_shield_slam(d, s):
    cx, cy = s * 0.5, s * 0.5
    pts = [(cx - s * 0.26, s * 0.18), (cx + s * 0.26, s * 0.18), (cx + s * 0.28, s * 0.54), (cx, s * 0.84), (cx - s * 0.28, s * 0.54)]
    d.polygon(pts, fill=(138, 152, 174), outline=(245, 202, 92), width=14)
    d.line([(cx, s * 0.22), (cx, s * 0.78)], fill=(245, 202, 92), width=12)
    d.line([(cx - s * 0.22, s * 0.44), (cx + s * 0.22, s * 0.44)], fill=(245, 202, 92), width=12)


def m_battle_shout(d, s):
    # Warhorn + expanding golden shockwaves
    d.polygon([(s * 0.16, s * 0.64), (s * 0.54, s * 0.24), (s * 0.64, s * 0.70)], fill=(235, 176, 58), outline=(145, 76, 22), width=10)
    for r in (0.16, 0.26, 0.36):
        d.arc([s * 0.48 - s * r, s * 0.46 - s * r, s * 0.48 + s * r, s * 0.46 + s * r], -55, 55, fill=(255, 215, 92), width=14)


def m_backstab(d, s):
    # Wicked curved crimson-edged dagger thrusting downward-right
    _blade(d, s * 0.22, s * 0.20, s * 0.80, s * 0.78, s * 0.08, (226, 232, 242), (185, 26, 36))
    d.line([(s * 0.14, s * 0.42), (s * 0.42, s * 0.14)], fill=(232, 186, 72), width=18)
    _star(d, s * 0.76, s * 0.74, s * 0.14, s * 0.05, 5, (255, 62, 54), (255, 210, 120), 6)


def m_rupture(d, s):
    # Three diagonal crimson claw slashes dripping blood
    for dx in (-0.16, 0.0, 0.16):
        _blade(d, s * (0.28 + dx), s * 0.18, s * (0.72 + dx), s * 0.82, s * 0.045, (235, 32, 42), (255, 145, 120))


def m_slice_and_dice(d, s):
    # Twin crossed fast golden-yellow daggers with motion arcs
    _blade(d, s * 0.18, s * 0.78, s * 0.82, s * 0.18, s * 0.06, (255, 242, 165), (218, 152, 28))
    _blade(d, s * 0.18, s * 0.18, s * 0.82, s * 0.78, s * 0.06, (255, 242, 165), (218, 152, 28))
    d.arc([s * 0.14, s * 0.14, s * 0.86, s * 0.86], 200, 340, fill=(255, 224, 92), width=12)


def m_vanish(d, s):
    # Swirling smoke cloud + shadowy hood silhouette
    for x, y, r in [(0.34, 0.56, 0.18), (0.50, 0.44, 0.22), (0.66, 0.56, 0.18), (0.50, 0.64, 0.17)]:
        d.ellipse([s * (x - r), s * (y - r), s * (x + r), s * (y + r)], fill=(96, 84, 134, 215))
    d.ellipse([s * 0.38, s * 0.36, s * 0.46, s * 0.44], fill=(220, 175, 255))
    d.ellipse([s * 0.54, s * 0.36, s * 0.62, s * 0.44], fill=(220, 175, 255))


def m_killing_spree(d, s):
    # Zig-zag crimson-violet blitz slash trail
    pts = [(s * 0.16, s * 0.74), (s * 0.36, s * 0.22), (s * 0.58, s * 0.76), (s * 0.84, s * 0.22)]
    d.line(pts, fill=(220, 62, 255), width=20)
    d.line(pts, fill=(255, 220, 255), width=8)
    _star(d, s * 0.82, s * 0.24, s * 0.14, s * 0.05, 4, (255, 236, 130))


def m_shadow_bolt(d, s):
    d.polygon([(s * 0.14, s * 0.84), (s * 0.42, s * 0.32), (s * 0.68, s * 0.58)], fill=(95, 26, 168, 220))
    _orb(d, s * 0.58, s * 0.42, s * 0.24, (245, 200, 255), (165, 58, 245), (72, 18, 128))


def m_corruption(d, s):
    cx, cy = s * 0.5, s * 0.5
    _orb(d, cx, cy, s * 0.30, (195, 255, 115), (95, 195, 58), (68, 28, 112))
    for i in range(6):
        a = i * math.pi / 3
        d.line([(cx + math.cos(a) * s * 0.14, cy + math.sin(a) * s * 0.14),
                (cx + math.cos(a + 0.35) * s * 0.38, cy + math.sin(a + 0.35) * s * 0.38)],
               fill=(178, 86, 255), width=14)


def m_immolate(d, s):
    cx = s * 0.5
    d.polygon([(cx, s * 0.12), (cx + s * 0.26, s * 0.54), (cx + s * 0.16, s * 0.84),
               (cx - s * 0.16, s * 0.84), (cx - s * 0.26, s * 0.54)], fill=(255, 92, 22))
    d.polygon([(cx, s * 0.28), (cx + s * 0.16, s * 0.60), (cx, s * 0.82), (cx - s * 0.16, s * 0.60)], fill=(125, 255, 92))


def m_life_tap(d, s):
    # Crimson blood drop merging into electric blue mana diamond
    d.polygon([(s * 0.32, s * 0.20), (s * 0.48, s * 0.52), (s * 0.32, s * 0.76), (s * 0.16, s * 0.52)], fill=(225, 28, 46), outline=(255, 140, 140), width=8)
    d.polygon([(s * 0.68, s * 0.24), (s * 0.84, s * 0.52), (s * 0.68, s * 0.80), (s * 0.52, s * 0.52)], fill=(68, 165, 255), outline=(200, 240, 255), width=8)
    d.line([(s * 0.42, s * 0.52), (s * 0.58, s * 0.52)], fill=(255, 232, 130), width=14)


def m_fear(d, s):
    cx, cy = s * 0.5, s * 0.5
    d.ellipse([cx - s * 0.26, cy - s * 0.28, cx + s * 0.26, cy + s * 0.28], fill=(78, 32, 118), outline=(205, 125, 255), width=12)
    d.ellipse([cx - s * 0.14, cy - s * 0.10, cx - s * 0.04, cy + s * 0.02], fill=(255, 240, 120))
    d.ellipse([cx + s * 0.04, cy - s * 0.10, cx + s * 0.14, cy + s * 0.02], fill=(255, 240, 120))
    d.ellipse([cx - s * 0.09, cy + s * 0.06, cx + s * 0.09, cy + s * 0.20], fill=(24, 10, 38))


def m_crusader_strike(d, s):
    _blade(d, s * 0.20, s * 0.80, s * 0.80, s * 0.20, s * 0.09, (255, 236, 148), (235, 168, 34))
    _star(d, s * 0.66, s * 0.34, s * 0.24, s * 0.09, 4, (255, 252, 218), (255, 196, 52), 8)


def m_consecration(d, s):
    cx, cy = s * 0.5, s * 0.60
    d.ellipse([cx - s * 0.36, cy - s * 0.16, cx + s * 0.36, cy + s * 0.22], fill=(255, 190, 52, 190), outline=(255, 242, 150), width=12)
    for dx in (-0.18, 0.0, 0.18):
        d.polygon([(cx + s * dx, s * 0.16), (cx + s * (dx + 0.07), cy), (cx + s * (dx - 0.07), cy)], fill=(255, 234, 120, 220))


def m_divine_shield(d, s):
    cx, cy = s * 0.5, s * 0.5
    d.ellipse([cx - s * 0.36, cy - s * 0.36, cx + s * 0.36, cy + s * 0.36], fill=(255, 232, 118, 125), outline=(255, 248, 192), width=18)
    d.ellipse([cx - s * 0.24, cy - s * 0.24, cx + s * 0.24, cy + s * 0.24], outline=(255, 206, 66), width=10)
    _star(d, cx, cy, s * 0.18, s * 0.07, 4, (255, 255, 236))


def m_flash_of_light(d, s):
    cx, cy = s * 0.5, s * 0.5
    d.polygon([(cx, s * 0.10), (cx + s * 0.22, s * 0.86), (cx - s * 0.22, s * 0.86)], fill=(255, 236, 138, 180))
    _orb(d, cx, s * 0.42, s * 0.20, (255, 255, 245), (255, 232, 122), (242, 178, 42))


def m_exorcism(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.38, s * 0.12, 6, (255, 202, 72), (255, 248, 192), 10)
    d.line([(cx, s * 0.20), (cx, s * 0.80)], fill=(255, 255, 235), width=16)
    d.line([(s * 0.24, s * 0.42), (s * 0.76, s * 0.42)], fill=(255, 255, 235), width=16)


def m_wrath(d, s):
    _orb(d, s * 0.52, s * 0.48, s * 0.26, (240, 255, 190), (120, 242, 82), (38, 156, 48))
    _star(d, s * 0.52, s * 0.48, s * 0.38, s * 0.18, 6, (175, 255, 125, 190))


def m_shred(d, s):
    # Four savage feral claw marks in amber-orange
    for i, dx in enumerate((-0.20, -0.07, 0.07, 0.20)):
        _blade(d, s * (0.24 + dx), s * 0.22, s * (0.76 + dx), s * 0.78, s * 0.038, (255, 165, 58), (255, 238, 175))


def m_swipe(d, s):
    # Wide sweeping bear claw arc
    d.arc([s * 0.10, s * 0.16, s * 0.90, s * 0.88], 200, 345, fill=(255, 146, 46), width=26)
    d.arc([s * 0.18, s * 0.26, s * 0.82, s * 0.82], 205, 340, fill=(255, 224, 140), width=16)


def m_rejuvenation(d, s):
    cx, cy = s * 0.5, s * 0.5
    # Emerald glowing leaf + healing dewdrop
    d.polygon([(cx, s * 0.14), (cx + s * 0.26, cy), (cx, s * 0.86), (cx - s * 0.26, cy)], fill=(62, 226, 118), outline=(210, 255, 195), width=10)
    d.line([(cx, s * 0.22), (cx, s * 0.78)], fill=(230, 255, 215), width=10)


def m_barkskin(d, s):
    cx, cy = s * 0.5, s * 0.5
    pts = [(cx - s * 0.26, s * 0.20), (cx + s * 0.26, s * 0.20), (cx + s * 0.28, s * 0.56), (cx, s * 0.84), (cx - s * 0.28, s * 0.56)]
    d.polygon(pts, fill=(116, 78, 42), outline=(104, 216, 98), width=14)
    for x in (-0.12, 0.0, 0.12):
        d.line([(cx + s * x, s * 0.28), (cx + s * x, s * 0.72)], fill=(72, 46, 24), width=10)


def m_lightning_bolt(d, s):
    pts = [(s * 0.58, s * 0.12), (s * 0.28, s * 0.52), (s * 0.50, s * 0.52), (s * 0.36, s * 0.88), (s * 0.74, s * 0.44), (s * 0.52, s * 0.44)]
    d.polygon(pts, fill=(120, 218, 255), outline=(240, 252, 255), width=10)


def m_stormstrike(d, s):
    # Crossed elemental axes charged with blue lightning
    _blade(d, s * 0.20, s * 0.78, s * 0.78, s * 0.20, s * 0.075, (125, 210, 255), (240, 252, 255))
    _blade(d, s * 0.20, s * 0.20, s * 0.78, s * 0.78, s * 0.075, (125, 210, 255), (240, 252, 255))
    _star(d, s * 0.5, s * 0.5, s * 0.22, s * 0.08, 6, (255, 248, 165))


def m_flame_shock(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.38, s * 0.16, 7, (255, 96, 26), (255, 226, 98), 9)
    _orb(d, cx, cy, s * 0.16, (255, 252, 200), (255, 162, 42), (226, 54, 18))


def m_frost_shock(d, s):
    cx, cy = s * 0.5, s * 0.5
    _star(d, cx, cy, s * 0.38, s * 0.15, 6, (86, 208, 255), (236, 252, 255), 10)
    d.polygon(regular_poly(cx, cy, s * 0.16, 6), fill=(228, 250, 255))


def m_chain_heal(d, s):
    # Three golden-emerald healing orbs linked by bright water-light arcs
    pts = [(s * 0.24, s * 0.66), (s * 0.50, s * 0.30), (s * 0.78, s * 0.62)]
    d.line(pts, fill=(130, 248, 195), width=18)
    for x, y in pts:
        _orb(d, x, y, s * 0.12, (255, 255, 230), (112, 245, 175), (42, 186, 138))


def m_arcane_shot(d, s):
    # Glowing arcane arrow flying diagonally with star trail
    d.line([(s * 0.18, s * 0.82), (s * 0.78, s * 0.22)], fill=(175, 130, 255), width=22)
    d.polygon([(s * 0.86, s * 0.14), (s * 0.60, s * 0.22), (s * 0.78, s * 0.40)], fill=(235, 210, 255))
    _star(d, s * 0.52, s * 0.48, s * 0.15, s * 0.06, 4, (240, 225, 255))


def m_serpent_sting(d, s):
    # Sinuous venom-green serpent arrow + toxic droplets
    pts = [(s * 0.18, s * 0.78), (s * 0.36, s * 0.48), (s * 0.56, s * 0.60), (s * 0.80, s * 0.22)]
    d.line(pts, fill=(92, 236, 78), width=20)
    d.polygon([(s * 0.86, s * 0.16), (s * 0.66, s * 0.24), (s * 0.80, s * 0.36)], fill=(190, 255, 125))


def m_kill_shot(d, s):
    # Crimson sniper crosshair + piercing golden-red arrow
    cx, cy = s * 0.5, s * 0.5
    d.ellipse([cx - s * 0.32, cy - s * 0.32, cx + s * 0.32, cy + s * 0.32], outline=(245, 52, 48), width=14)
    d.line([(cx, s * 0.12), (cx, s * 0.88)], fill=(245, 52, 48), width=10)
    d.line([(s * 0.12, cy), (s * 0.88, cy)], fill=(245, 52, 48), width=10)
    _orb(d, cx, cy, s * 0.12, (255, 240, 170), (255, 92, 52), (195, 22, 26))


def m_steady_shot(d, s):
    # Drawn bow arc + steady amber arrow
    d.arc([s * 0.14, s * 0.14, s * 0.72, s * 0.86], -75, 75, fill=(212, 152, 72), width=18)
    d.line([(s * 0.24, s * 0.50), (s * 0.84, s * 0.50)], fill=(255, 222, 120), width=14)
    d.polygon([(s * 0.88, s * 0.50), (s * 0.70, s * 0.38), (s * 0.70, s * 0.62)], fill=(255, 240, 175))


def m_sunder(d, s):
    # Cracked steel armor plate split down the center
    d.polygon([(s * 0.20, s * 0.22), (s * 0.46, s * 0.22), (s * 0.42, s * 0.78), (s * 0.22, s * 0.66)], fill=(140, 148, 162), outline=(255, 118, 52), width=10)
    d.polygon([(s * 0.54, s * 0.22), (s * 0.80, s * 0.22), (s * 0.78, s * 0.66), (s * 0.58, s * 0.78)], fill=(140, 148, 162), outline=(255, 118, 52), width=10)


ABILITY_ICON_SPECS = [
    # (ability_id, filename, inner, outer, border, motif_fn)
    ("ability.mage.fireball", "mage_fireball.png", (255, 122, 32), (62, 18, 8), (255, 148, 56), m_fireball),
    ("ability.mage.frost_nova", "mage_frost_nova.png", (90, 212, 255), (14, 34, 66), (132, 228, 255), m_frost_nova),
    ("ability.mage.cone_of_cold", "mage_cone_of_cold.png", (112, 224, 255), (12, 40, 74), (168, 240, 255), m_cone_of_cold),
    ("ability.mage.arcane_missiles", "mage_arcane_missiles.png", (184, 120, 255), (36, 18, 72), (206, 152, 255), m_arcane_missiles),
    ("ability.base.polymorph", "mage_polymorph.png", (196, 134, 255), (44, 20, 74), (222, 166, 255), m_polymorph),
    ("ability.mage.evocation", "mage_evocation.png", (86, 178, 255), (16, 32, 76), (136, 212, 255), m_evocation),
    ("ability.class.mind_blast", "priest_mind_blast.png", (188, 74, 255), (40, 12, 64), (218, 126, 255), m_mind_blast),
    ("ability.priest.mind_flay", "priest_mind_flay.png", (156, 62, 236), (30, 10, 56), (192, 108, 255), m_mind_flay),
    ("ability.priest.flash_heal", "priest_flash_heal.png", (255, 228, 120), (64, 52, 18), (255, 236, 152), m_flash_heal),
    ("ability.class.holy_nova", "priest_holy_nova.png", (255, 216, 98), (68, 48, 16), (255, 232, 136), m_holy_nova),
    ("ability.priest.shadow_word_death", "priest_shadow_word_death.png", (172, 42, 128), (34, 10, 36), (235, 76, 132), m_sw_death),
    ("ability.class.whirlwind", "warrior_whirlwind.png", (236, 146, 72), (56, 24, 16), (245, 176, 92), m_whirlwind),
    ("ability.warrior.bloodthirst", "warrior_bloodthirst.png", (222, 36, 36), (56, 10, 12), (248, 86, 76), m_bloodthirst),
    ("ability.warrior.shield_slam", "warrior_shield_slam.png", (148, 184, 224), (28, 36, 52), (232, 192, 92), m_shield_slam),
    ("ability.warrior.battle_shout", "warrior_battle_shout.png", (242, 166, 52), (62, 32, 12), (255, 204, 88), m_battle_shout),
    ("ability.rogue.backstab", "rogue_backstab.png", (218, 46, 56), (48, 12, 18), (245, 92, 86), m_backstab),
    ("ability.rogue.rupture", "rogue_rupture.png", (196, 28, 42), (46, 10, 14), (236, 68, 76), m_rupture),
    ("ability.rogue.slice_and_dice", "rogue_slice_and_dice.png", (245, 202, 68), (58, 42, 12), (255, 224, 104), m_slice_and_dice),
    ("ability.wow.vanish", "rogue_vanish.png", (118, 96, 176), (22, 18, 38), (168, 142, 224), m_vanish),
    ("ability.wow.killing_spree", "rogue_killing_spree.png", (198, 66, 232), (42, 12, 54), (232, 114, 255), m_killing_spree),
    ("ability.warlock.shadow_bolt", "warlock_shadow_bolt.png", (148, 56, 236), (30, 10, 56), (192, 108, 255), m_shadow_bolt),
    ("ability.warlock.corruption", "warlock_corruption.png", (118, 212, 64), (32, 18, 54), (156, 236, 98), m_corruption),
    ("ability.warlock.immolate", "warlock_immolate.png", (255, 112, 34), (48, 16, 12), (146, 245, 96), m_immolate),
    ("ability.warlock.life_tap", "warlock_life_tap.png", (166, 56, 172), (34, 12, 46), (118, 196, 255), m_life_tap),
    ("ability.warlock.fear", "warlock_fear.png", (146, 52, 196), (28, 10, 44), (206, 124, 255), m_fear),
    ("ability.paladin.crusader_strike", "paladin_crusader_strike.png", (255, 198, 66), (62, 40, 12), (255, 228, 118), m_crusader_strike),
    ("ability.class.consecration", "paladin_consecration.png", (255, 186, 56), (64, 34, 10), (255, 224, 112), m_consecration),
    ("ability.paladin.divine_shield", "paladin_divine_shield.png", (255, 236, 126), (62, 48, 16), (255, 248, 184), m_divine_shield),
    ("ability.paladin.flash_of_light", "paladin_flash_of_light.png", (255, 224, 108), (58, 46, 18), (255, 240, 162), m_flash_of_light),
    ("ability.paladin.exorcism", "paladin_exorcism.png", (255, 174, 58), (58, 28, 12), (255, 222, 120), m_exorcism),
    ("ability.druid.wrath", "druid_wrath.png", (118, 236, 86), (18, 52, 22), (168, 255, 118), m_wrath),
    ("ability.druid.shred", "druid_shred.png", (245, 138, 44), (58, 24, 10), (255, 182, 86), m_shred),
    ("ability.druid.swipe", "druid_swipe.png", (232, 124, 42), (52, 22, 10), (255, 172, 78), m_swipe),
    ("ability.druid.rejuvenation", "druid_rejuvenation.png", (76, 228, 126), (14, 50, 26), (132, 250, 168), m_rejuvenation),
    ("ability.druid.barkskin", "druid_barkskin.png", (142, 102, 58), (32, 26, 16), (112, 218, 104), m_barkskin),
    ("ability.shaman.lightning_bolt", "shaman_lightning_bolt.png", (86, 198, 255), (14, 34, 68), (148, 228, 255), m_lightning_bolt),
    ("ability.shaman.stormstrike", "shaman_stormstrike.png", (76, 178, 255), (18, 30, 62), (156, 226, 255), m_stormstrike),
    ("ability.shaman.flame_shock", "shaman_flame_shock.png", (255, 104, 32), (58, 18, 10), (255, 162, 62), m_flame_shock),
    ("ability.class.frost_shock", "shaman_frost_shock.png", (84, 206, 255), (14, 38, 68), (152, 232, 255), m_frost_shock),
    ("ability.shaman.chain_heal", "shaman_chain_heal.png", (86, 236, 174), (14, 52, 42), (148, 252, 208), m_chain_heal),
    ("ability.hunter.arcane_shot", "hunter_arcane_shot.png", (168, 124, 255), (34, 20, 64), (206, 168, 255), m_arcane_shot),
    ("ability.hunter.serpent_sting", "hunter_serpent_sting.png", (98, 232, 82), (18, 52, 18), (154, 252, 118), m_serpent_sting),
    ("ability.hunter.kill_shot", "hunter_kill_shot.png", (236, 56, 52), (56, 12, 14), (255, 112, 92), m_kill_shot),
    ("ability.hunter.steady_shot", "hunter_steady_shot.png", (232, 172, 68), (52, 34, 14), (255, 212, 112), m_steady_shot),
]

BUFF_ICON_SPECS = [
    ("buff.mage.frost_nova", "mage_frost_nova.png", (90, 212, 255), (14, 34, 66), (132, 228, 255), m_frost_nova),
    ("buff.priest.mind_flay", "priest_mind_flay.png", (156, 62, 236), (30, 10, 56), (192, 108, 255), m_mind_flay),
    ("buff.warrior.sunder", "warrior_sunder.png", (222, 112, 52), (48, 22, 14), (255, 148, 72), m_sunder),
    ("buff.warrior.battle_shout", "warrior_battle_shout.png", (242, 166, 52), (62, 32, 12), (255, 204, 88), m_battle_shout),
    ("buff.rogue.rupture", "rogue_rupture.png", (196, 28, 42), (46, 10, 14), (236, 68, 76), m_rupture),
    ("buff.rogue.slice_and_dice", "rogue_slice_and_dice.png", (245, 202, 68), (58, 42, 12), (255, 224, 104), m_slice_and_dice),
    ("buff.warlock.corruption", "warlock_corruption.png", (118, 212, 64), (32, 18, 54), (156, 236, 98), m_corruption),
    ("buff.warlock.immolate", "warlock_immolate.png", (255, 112, 34), (48, 16, 12), (146, 245, 96), m_immolate),
    ("buff.warlock.fear", "warlock_fear.png", (146, 52, 196), (28, 10, 44), (206, 124, 255), m_fear),
    ("buff.druid.rip", "druid_rip.png", (245, 138, 44), (58, 24, 10), (255, 182, 86), m_shred),
    ("buff.druid.barkskin", "druid_barkskin.png", (142, 102, 58), (32, 26, 16), (112, 218, 104), m_barkskin),
    ("buff.shaman.flame_shock", "shaman_flame_shock.png", (255, 104, 32), (58, 18, 10), (255, 162, 62), m_flame_shock),
    ("buff.hunter.serpent_sting", "hunter_serpent_sting.png", (98, 232, 82), (18, 52, 18), (154, 252, 118), m_serpent_sting),
]


def main() -> int:
    existing = read_wmap(WMAP_PATH)
    out_ab_dir = ASSETS / "ui" / "icons" / "classic_skills"
    out_buf_dir = ASSETS / "ui" / "icons" / "buffs"
    out_ab_dir.mkdir(parents=True, exist_ok=True)
    out_buf_dir.mkdir(parents=True, exist_ok=True)

    new_files: dict[str, bytes] = {}
    ab_cat_up: dict[str, str] = {}
    buff_cat_up: dict[str, str] = {}

    for ab_id, fname, inner, outer, border, fn in ABILITY_ICON_SPECS:
        png = make_icon(inner, outer, border, fn)
        rel = f"ui/icons/classic_skills/{fname}"
        (out_ab_dir / fname).write_bytes(png)
        new_files[rel] = png
        ab_cat_up[ab_id] = rel

    for buf_id, fname, inner, outer, border, fn in BUFF_ICON_SPECS:
        png = make_icon(inner, outer, border, fn)
        rel = f"ui/icons/buffs/{fname}"
        (out_buf_dir / fname).write_bytes(png)
        new_files[rel] = png
        buff_cat_up[buf_id] = rel

    # [HQ master guard] Prefer pre-rendered AI masters in assets/art_hq_icons so re-running
    # this script never reverts HD hand-painted icons back to procedural placeholders.
    hq_root = ASSETS / "art_hq_icons"
    if hq_root.exists():
        for _rel in list(new_files.keys()):
            _hq_p = hq_root / _rel
            if _hq_p.exists():
                _hq_bytes = _hq_p.read_bytes()
                new_files[_rel] = _hq_bytes
                _disk_p = ASSETS / _rel
                _disk_p.parent.mkdir(parents=True, exist_ok=True)
                _disk_p.write_bytes(_hq_bytes)

    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)
    for rel, data in new_files.items():
        builder.add_file(rel, data)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    ui = cat.setdefault("ui", {})

    icons_skills = dict(ui.get("icons_class_skills", {}))
    icons_skills.update(ab_cat_up)
    ui["icons_class_skills"] = dict(sorted(icons_skills.items()))

    if "icons_wow_skills" in ui and isinstance(ui["icons_wow_skills"], dict):
        for aid, rel in ab_cat_up.items():
            if aid in ui["icons_wow_skills"]:
                ui["icons_wow_skills"][aid] = rel

    protos = cat.setdefault("prototypes", {})
    for aid, rel in ab_cat_up.items():
        protos[aid] = dict(protos.get(aid, {}), icon=rel)
    for bid, rel in buff_cat_up.items():
        protos[bid] = dict(protos.get(bid, {}), icon=rel)
    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    # Also update ui/class_art_registry.json (skills + per-class skills_qwer so there are zero icon collisions)
    if "ui/class_art_registry.json" in existing:
        creg = json.loads(existing["ui/class_art_registry.json"].decode("utf-8"))
        if "abilities" in creg and isinstance(creg["abilities"], dict):
            for aid, rel in ab_cat_up.items():
                creg["abilities"][aid] = rel
        if "skills" in creg and isinstance(creg["skills"], dict):
            for aid, rel in ab_cat_up.items():
                creg["skills"][aid] = rel
        for _cls, cd in creg.get("classes", {}).items():
            qwer = cd.get("skills_qwer")
            if isinstance(qwer, dict):
                for _k, entry in qwer.items():
                    if isinstance(entry, dict) and entry.get("ability_id") in ab_cat_up:
                        entry["icon"] = ab_cat_up[entry["ability_id"]]
        creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
        builder.add_file("ui/class_art_registry.json", creg_bytes)
        (ASSETS / "ui" / "class_art_registry.json").write_bytes(creg_bytes)

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(WMAP_PATH)
    print(f"[OK] Packed {len(ab_cat_up)} ability icons + {len(buff_cat_up)} buff icons into {info['path']} ({info['entries']} entries)")

    dm_path = ASSETS / "asset_manifest.json"
    if dm_path.exists():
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
        dm_path.write_text(json.dumps(dm, indent=2, ensure_ascii=False), encoding="utf-8")
        print(f"[OK] Synced asset_manifest.json ({len(dsha)} sha256 entries)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
