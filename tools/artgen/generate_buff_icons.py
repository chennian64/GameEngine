"""Generate the 46 missing Buff icons and populate `art_icon` / `icon` prototype fields.

`SimWorld` fills `ActiveBuffView.icon` from `BakedBuffProto.artIcon` (`art_icon` schema field,
read from `wce_hd_art.wmap` via `SceneRenderer::getHdUiTexture`). All 46 buff prototypes had an
empty `art_icon`, leaving the player/target buff strip with bare colored squares.

Also populates:
  - `icon` on mount / glyph / rune / faction prototypes (currently empty)
  - `catalog.prototypes` buff icon entries + fixes dangling `unit.wow.spirit_wolf` icon/model paths
    (hunter_pet.glb lives under models/classes/, its portrait under ui/portraits/)

Writes schema `art_icon`/`icon` deltas into the owning schema JSON files (preserving 2-space
formatting). Run `tools/artgen/sync_map_baked_db` afterwards to refresh `objects.bin` in map .wmaps.
Deterministic; no hash().

Usage:
  python tools/artgen/generate_buff_icons.py
"""
from __future__ import annotations

import io
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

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


def make_buff_icon(inner, outer, motif_fn, border_col):
    canvas = radial_bg(inner, outer).convert("RGBA")
    # Soft radial glow of the accent color behind the motif
    overlay = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    od = ImageDraw.Draw(overlay)
    od.ellipse([S * 0.22, S * 0.22, S * 0.78, S * 0.78], fill=(*inner, 110))
    from PIL import ImageFilter
    overlay = overlay.filter(ImageFilter.GaussianBlur(60))
    canvas = Image.alpha_composite(canvas, overlay)
    layer = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(layer)
    motif_fn(d, S)
    im = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(im, border_col, gem=border_col)


# --- Custom buff motifs (d, S) ---

def m_snowflake(d, S):
    cx, cy = S * 0.5, S * 0.5
    for k in range(6):
        a = k * math.pi / 3
        x2, y2 = cx + math.cos(a) * S * 0.34, cy + math.sin(a) * S * 0.34
        d.line([(cx, cy), (x2, y2)], fill=(120, 220, 255), width=26)
        for t in (0.55, 0.78):
            bx, by = cx + math.cos(a) * S * 0.34 * t, cy + math.sin(a) * S * 0.34 * t
            for da in (-0.55, 0.55):
                d.line([(bx, by), (bx + math.cos(a + da) * S * 0.09, by + math.sin(a + da) * S * 0.09)],
                       fill=(210, 246, 255), width=18)
    d.polygon(regular_poly(cx, cy, S * 0.09, 6, math.pi / 6), fill=(240, 252, 255))


def m_ogre_bloodlust(d, S):
    cx = S * 0.5
    d.ellipse([cx - S * 0.28, S * 0.26, cx + S * 0.28, S * 0.80], fill=(210, 52, 38), outline=(90, 16, 12), width=14)
    # White bone brow ridges + downward tusks + fierce glowing eyes
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.05, S * 0.42), (cx + sx * S * 0.22, S * 0.35),
                   (cx + sx * S * 0.22, S * 0.44)], fill=(255, 236, 120))
        d.polygon([(cx + sx * S * 0.22, S * 0.66), (cx + sx * S * 0.31, S * 0.48),
                   (cx + sx * S * 0.17, S * 0.60)], fill=(245, 236, 210), outline=(80, 50, 30), width=6)
    d.polygon(regular_poly(cx, S * 0.30, S * 0.06, 4, math.pi / 4), fill=(255, 214, 90))


def m_sprint(d, S):
    # Wind streaks + winged boot silhouette
    for yy, ln in ((0.26, 0.55), (0.36, 0.42), (0.72, 0.52), (0.82, 0.38)):
        d.line([(S * (0.88 - ln), S * yy), (S * 0.88, S * yy)], fill=(150, 232, 255), width=20)
    d.polygon([(S * 0.26, S * 0.18), (S * 0.48, S * 0.18), (S * 0.50, S * 0.54), (S * 0.74, S * 0.66),
               (S * 0.72, S * 0.80), (S * 0.24, S * 0.80)], fill=(232, 198, 112), outline=(90, 62, 20), width=12)
    for k in range(3):
        y0 = S * (0.30 + k * 0.09)
        d.polygon([(S * 0.30, y0), (S * 0.10, y0 - S * 0.04), (S * 0.26, y0 + S * 0.06)], fill=(190, 244, 255))


def m_flame(d, S):
    cx = S * 0.5
    d.polygon([(cx, S * 0.08), (S * 0.70, S * 0.34), (S * 0.84, S * 0.62), (S * 0.72, S * 0.86),
               (cx, S * 0.92), (S * 0.28, S * 0.86), (S * 0.16, S * 0.62), (S * 0.34, S * 0.34)],
              fill=(236, 84, 24), outline=(120, 30, 10), width=10)
    d.polygon([(cx, S * 0.32), (S * 0.66, S * 0.56), (S * 0.62, S * 0.80), (cx, S * 0.86),
               (S * 0.38, S * 0.80), (S * 0.34, S * 0.56)], fill=(255, 214, 70))


def m_sheep(d, S):
    # Wool cloud puffs + dark sheep face + ears
    for px, py, r in ((0.36, 0.38, 0.13), (0.52, 0.33, 0.14), (0.66, 0.40, 0.12),
                      (0.40, 0.56, 0.14), (0.58, 0.56, 0.14)):
        d.ellipse([S * (px - r), S * (py - r), S * (px + r), S * (py + r)], fill=(246, 246, 240), outline=(170, 172, 168), width=5)
    d.ellipse([S * 0.42, S * 0.52, S * 0.60, S * 0.80], fill=(58, 52, 50))
    d.ellipse([S * 0.45, S * 0.58, S * 0.48, S * 0.62], fill=(255, 255, 255))
    d.ellipse([S * 0.54, S * 0.58, S * 0.57, S * 0.62], fill=(255, 255, 255))


def m_roots(d, S):
    cx = S * 0.5
    d.line([(cx, S * 0.86), (cx, S * 0.32)], fill=(84, 142, 46), width=36)
    for sx in (-1, 1):
        for yy in (0.44, 0.60, 0.74):
            d.line([(cx, S * yy), (cx + sx * S * 0.28, S * (yy - 0.16))], fill=(112, 188, 62), width=24)
        d.arc([cx - S * 0.34, S * 0.14, cx + S * 0.34, S * 0.56], 200 if sx > 0 else 160,
              340 if sx > 0 else 340, fill=(120, 210, 70), width=22)


def m_shield_crack(d, S):
    cx = S * 0.5
    pts = [(cx - S * 0.28, S * 0.16), (cx + S * 0.28, S * 0.16), (cx + S * 0.26, S * 0.56), (cx, S * 0.86), (cx - S * 0.26, S * 0.56)]
    d.polygon(pts, fill=(150, 54, 44), outline=(240, 186, 110), width=12)
    d.line([(cx + S * 0.08, S * 0.20), (cx - S * 0.06, S * 0.46), (cx + S * 0.10, S * 0.56), (cx - S * 0.04, S * 0.82)],
           fill=(30, 12, 12), width=20)


def m_iron_shield(d, S):
    cx = S * 0.5
    pts = [(cx - S * 0.30, S * 0.14), (cx + S * 0.30, S * 0.14), (cx + S * 0.28, S * 0.58), (cx, S * 0.88), (cx - S * 0.28, S * 0.58)]
    d.polygon(pts, fill=(118, 138, 162), outline=(248, 214, 110), width=16)
    d.rectangle([cx - S * 0.05, S * 0.26, cx + S * 0.05, S * 0.70], fill=(255, 244, 200))
    d.rectangle([cx - S * 0.18, S * 0.39, cx + S * 0.18, S * 0.49], fill=(255, 244, 200))


def m_venom_drop(d, S):
    cx = S * 0.5
    d.polygon([(cx, S * 0.10), (S * 0.76, S * 0.56), (S * 0.70, S * 0.82), (cx, S * 0.90),
               (S * 0.30, S * 0.82), (S * 0.24, S * 0.56)], fill=(112, 208, 44), outline=(34, 78, 14), width=12)
    d.ellipse([S * 0.36, S * 0.56, S * 0.46, S * 0.72], fill=(210, 255, 150))
    for sx in (-1, 1):
        d.ellipse([cx + sx * S * 0.11 - S * 0.04, S * 0.58, cx + sx * S * 0.11 + S * 0.04, S * 0.66], fill=(30, 50, 20))


def m_shadow_skull(d, S):
    cx = S * 0.5
    d.ellipse([cx - S * 0.26, S * 0.18, cx + S * 0.26, S * 0.70], fill=(66, 38, 98), outline=(196, 108, 255), width=12)
    for sx in (-1, 1):
        d.ellipse([cx + sx * S * 0.12 - S * 0.06, S * 0.38, cx + sx * S * 0.12 + S * 0.06, S * 0.52], fill=(224, 138, 255))
    d.rectangle([cx - S * 0.14, S * 0.64, cx + S * 0.14, S * 0.82], fill=(66, 38, 98), outline=(196, 108, 255), width=8)
    for k in (-1, 0, 1):
        d.line([(cx + k * S * 0.07, S * 0.66), (cx + k * S * 0.07, S * 0.80)], fill=(24, 12, 40), width=6)


def m_stun_star(d, S):
    cx, cy = S * 0.5, S * 0.5
    for i in range(5):
        a = -math.pi / 2 + i * 2 * math.pi / 5
        sx, sy = cx + math.cos(a) * S * 0.26, cy + math.sin(a) * S * 0.24
        d.polygon(regular_poly(sx, sy, S * 0.085, 5, a), fill=(255, 232, 96), outline=(150, 92, 16), width=6)
    d.polygon(regular_poly(cx, cy, S * 0.11, 5, -math.pi / 2), fill=(255, 248, 180))


def m_silence(d, S):
    cx = S * 0.5
    # Violet rune circle + crossed staff/quill glyph
    d.ellipse([S * 0.20, S * 0.20, S * 0.80, S * 0.80], outline=(196, 110, 248), width=28)
    d.line([(S * 0.34, S * 0.34), (S * 0.66, S * 0.66)], fill=(232, 196, 255), width=34)
    d.line([(S * 0.66, S * 0.34), (S * 0.34, S * 0.66)], fill=(232, 196, 255), width=34)
    d.line([(cx - S * 0.18, S * 0.56), (cx + S * 0.22, S * 0.16)], fill=(248, 236, 255), width=18)


def m_disarm(d, S):
    # Broken sword halves
    d.polygon([(S * 0.22, S * 0.82), (S * 0.46, S * 0.46), (S * 0.54, S * 0.52), (S * 0.32, S * 0.88)],
              fill=(200, 210, 224), outline=(70, 80, 96), width=8)
    d.polygon([(S * 0.54, S * 0.36), (S * 0.78, S * 0.10), (S * 0.88, S * 0.20), (S * 0.64, S * 0.46)],
              fill=(230, 236, 246), outline=(70, 80, 96), width=8)
    d.line([(S * 0.18, S * 0.64), (S * 0.38, S * 0.84)], fill=(232, 184, 82), width=24)
    d.ellipse([S * 0.44, S * 0.42, S * 0.56, S * 0.54], fill=(255, 196, 72))


def m_taunt(d, S):
    from class_icon_motifs import m_war_roar
    m_war_roar(d, S)


def m_divine_shield(d, S):
    cx = S * 0.5
    d.ellipse([S * 0.14, S * 0.14, S * 0.86, S * 0.86], fill=(255, 226, 118), outline=(255, 252, 226), width=20)
    d.ellipse([S * 0.26, S * 0.26, S * 0.74, S * 0.74], fill=(248, 194, 64))
    d.polygon(regular_poly(cx, cx, S * 0.18, 6, math.pi / 6), fill=(255, 252, 232))


def m_stealth(d, S):
    cx, cy = S * 0.5, S * 0.5
    d.polygon([(S * 0.12, cy), (S * 0.32, S * 0.32), (S * 0.68, S * 0.32), (S * 0.88, cy),
               (S * 0.68, S * 0.68), (S * 0.32, S * 0.68)], fill=(44, 62, 86), outline=(126, 178, 224), width=12)
    d.ellipse([cx - S * 0.10, cy - S * 0.10, cx + S * 0.10, cy + S * 0.10], fill=(156, 226, 255))
    d.line([(S * 0.20, S * 0.80), (S * 0.80, S * 0.20)], fill=(126, 178, 224), width=20)


def m_aura_halo(d, S):
    cx, cy = S * 0.5, S * 0.5
    for r, w in ((0.36, 18), (0.26, 12)):
        d.ellipse([cx - S * r, cy - S * r, cx + S * r, cy + S * r], outline=(255, 226, 132), width=w)
    d.polygon(regular_poly(cx, cy, S * 0.16, 6, math.pi / 6), fill=(255, 246, 204))


def m_stance(d, S, kind):
    cm = {"def": (196, 76, 54), "bers": (236, 72, 48), "bear": (166, 108, 54), "cat": (236, 168, 54)}[kind]
    inner = tuple(min(255, int(v * 0.5)) for v in cm)
    im = radial_bg(inner, (16, 12, 12)).convert("RGBA")
    d = ImageDraw.Draw(im)
    cx = S * 0.5
    if kind == "def":
        pts = [(cx - S * 0.28, S * 0.18), (cx + S * 0.28, S * 0.18), (cx + S * 0.26, S * 0.58), (cx, S * 0.86), (cx - S * 0.26, S * 0.58)]
        d.polygon(pts, fill=cm, outline=(244, 208, 128), width=16)
        d.line([(cx, S * 0.28), (cx, S * 0.72)], fill=(255, 236, 180), width=20)
    elif kind == "bers":
        # Crossed axes
        for sx in (-1, 1):
            d.line([(cx + sx * S * 0.22, S * 0.84), (cx - sx * S * 0.18, S * 0.20)], fill=(120, 72, 34), width=26)
            d.polygon([(cx - sx * S * 0.24, S * 0.14), (cx - sx * S * 0.04, S * 0.12),
                       (cx - sx * S * 0.02, S * 0.38), (cx - sx * S * 0.28, S * 0.36)], fill=(214, 220, 232), outline=cm, width=8)
    elif kind == "bear":
        d.ellipse([S * 0.26, S * 0.28, S * 0.74, S * 0.80], fill=cm, outline=(72, 42, 20), width=12)
        for sx in (-1, 1):
            d.ellipse([cx + sx * S * 0.21 - S * 0.09, S * 0.16, cx + sx * S * 0.21 + S * 0.09, S * 0.34], fill=cm, outline=(72, 42, 20), width=8)
            d.ellipse([cx + sx * S * 0.11 - S * 0.035, S * 0.44, cx + sx * S * 0.11 + S * 0.035, S * 0.51], fill=(255, 214, 96))
        d.ellipse([cx - S * 0.11, S * 0.56, cx + S * 0.11, S * 0.74], fill=(236, 206, 152))
    else:
        # Cat paw print
        d.ellipse([S * 0.32, S * 0.52, S * 0.68, S * 0.82], fill=cm)
        for px, py in ((0.26, 0.36), (0.43, 0.24), (0.60, 0.26), (0.75, 0.40)):
            d.ellipse([S * (px - 0.065), S * (py - 0.075), S * (px + 0.065), S * (py + 0.075)], fill=cm)
    return draw_bevel_frame(im, cm, gem=cm)


def m_seal(d, S, kind):
    cols = {"right": ((232, 152, 48), (255, 236, 160)), "wis": ((48, 126, 226), (168, 226, 255)),
            "light": ((236, 204, 84), (255, 250, 210))}[kind]
    c, hi = cols
    im = radial_bg(tuple(int(v * 0.4) for v in c), (14, 14, 24)).convert("RGBA")
    d = ImageDraw.Draw(im)
    cx = S * 0.5
    d.ellipse([S * 0.16, S * 0.16, S * 0.84, S * 0.84], outline=hi, width=24)
    d.polygon(regular_poly(cx, cx, S * 0.25, 6, math.pi / 6), fill=c, outline=hi, width=12)
    if kind == "right":
        d.line([(cx, S * 0.38), (cx, S * 0.62)], fill=(255, 255, 255), width=18)
        d.line([(cx - S * 0.10, S * 0.44), (cx + S * 0.10, S * 0.44)], fill=(255, 255, 255), width=14)
    elif kind == "wis":
        d.polygon([(cx, S * 0.32), (S * 0.62, S * 0.54), (cx, S * 0.68), (S * 0.38, S * 0.54)], fill=(240, 252, 255))
    else:
        d.ellipse([S * 0.40, S * 0.40, S * 0.60, S * 0.60], fill=(255, 255, 230))
    return draw_bevel_frame(im, hi, gem=c)


def m_aspect(d, S, kind):
    cm = {"hawk": (92, 168, 236), "monkey": (186, 132, 74), "cheetah": (238, 196, 62), "viper": (112, 210, 92)}[kind]
    im = radial_bg(tuple(int(v * 0.45) for v in cm), (12, 16, 18)).convert("RGBA")
    d = ImageDraw.Draw(im)
    cx = S * 0.5
    if kind == "hawk":
        for sx in (-1, 1):
            d.polygon([(cx, S * 0.46), (cx + sx * S * 0.38, S * 0.14), (cx + sx * S * 0.30, S * 0.38),
                       (cx + sx * S * 0.36, S * 0.50), (cx, S * 0.64)], fill=cm, outline=(226, 242, 255), width=8)
        d.polygon([(cx, S * 0.32), (cx + S * 0.08, S * 0.50), (cx, S * 0.72), (cx - S * 0.08, S * 0.50)], fill=(255, 232, 140))
    elif kind == "monkey":
        d.ellipse([S * 0.26, S * 0.24, S * 0.74, S * 0.78], fill=cm, outline=(72, 44, 20), width=12)
        d.ellipse([S * 0.32, S * 0.38, S * 0.68, S * 0.70], fill=(232, 206, 166))
        for sx in (-1, 1):
            d.ellipse([cx + sx * S * 0.10 - S * 0.035, S * 0.46, cx + sx * S * 0.10 + S * 0.035, S * 0.53], fill=(24, 18, 12))
    elif kind == "cheetah":
        d.polygon([(cx, S * 0.16), (S * 0.72, S * 0.34), (S * 0.64, S * 0.78), (cx, S * 0.86),
                   (S * 0.36, S * 0.78), (S * 0.28, S * 0.34)], fill=cm, outline=(80, 54, 18), width=10)
        for px, py in ((0.42, 0.34), (0.58, 0.34), (0.5, 0.48)):
            d.ellipse([S * (px - 0.03), S * (py - 0.03), S * (px + 0.03), S * (py + 0.03)], fill=(40, 28, 12))
        for sx in (-1, 1):
            d.line([(cx + sx * S * 0.10, S * 0.56), (cx + sx * S * 0.14, S * 0.76)], fill=(30, 20, 10), width=12)
    else:
        d.arc([S * 0.22, S * 0.22, S * 0.78, S * 0.76], 60, 330, fill=cm, width=44)
        d.ellipse([S * 0.60, S * 0.22, S * 0.78, S * 0.40], fill=cm)
        d.ellipse([S * 0.66, S * 0.26, S * 0.70, S * 0.30], fill=(255, 60, 60))
    return draw_bevel_frame(im, cm, gem=cm)


# Buff id -> (inner_rgb, outer_rgb, motif_fn, border_rgb)
BUFF_SPECS = {
    "buff.base.frost_slow": ((48, 110, 168), (12, 28, 48), m_snowflake, (140, 222, 255)),
    "buff.base.war_drums": ((168, 92, 32), (32, 18, 10), m_ogre_bloodlust, (242, 184, 84)),
    "buff.base.swift_step": ((36, 120, 136), (10, 32, 40), m_sprint, (150, 240, 255)),
    "buff.base.fiery_burn": ((196, 64, 20), (36, 12, 8), m_flame, (255, 166, 72)),
    "buff.base.polymorph_sheep": ((96, 88, 160), (22, 18, 40), m_sheep, (216, 204, 255)),
    "buff.base.entangled": ((64, 124, 42), (16, 32, 12), m_roots, (146, 232, 98)),
    "buff.base.sunder": ((146, 44, 36), (28, 10, 10), m_shield_crack, (242, 132, 92)),
    "buff.base.shield_wall": ((64, 92, 128), (18, 24, 36), m_iron_shield, (238, 208, 122)),
    "buff.base.poison": ((66, 128, 28), (18, 32, 10), m_venom_drop, (162, 244, 92)),
    "buff.proc.crusader_light": ((188, 128, 36), (38, 24, 8), m_aura_halo, (255, 222, 118)),
    "buff.proc.arcane_surge": ((78, 72, 196), (20, 16, 48), m_aura_halo, (168, 214, 255)),
    "buff.class.poison": ((56, 118, 26), (14, 30, 8), m_venom_drop, (152, 236, 88)),
    "buff.class.agony": ((104, 42, 146), (24, 10, 36), m_shadow_skull, (210, 128, 255)),
    "buff.hunter.frozen_trap": ((42, 116, 176), (12, 28, 48), m_snowflake, (164, 232, 255)),
    "buff.hunter.bestial_wrath": ((168, 44, 32), (34, 10, 8), m_ogre_bloodlust, (255, 152, 84)),
    "buff.base.stun": ((168, 128, 28), (36, 26, 8), m_stun_star, (255, 228, 112)),
    "buff.base.silence": ((104, 44, 152), (24, 10, 38), m_silence, (220, 158, 255)),
    "buff.base.disarm": ((128, 52, 36), (28, 12, 10), m_disarm, (248, 154, 98)),
    "buff.base.taunt": ((158, 44, 36), (34, 10, 10), m_taunt, (255, 134, 96)),
    "buff.base.divine_shield": ((196, 152, 40), (42, 30, 8), m_divine_shield, (255, 240, 168)),
    "buff.base.stealth": ((44, 66, 96), (10, 16, 26), m_stealth, (142, 194, 240)),
    "buff.base.devotion_aura": ((178, 136, 36), (38, 26, 8), m_aura_halo, (255, 228, 132)),
    "buff.base.power_shield": ((54, 92, 168), (14, 24, 48), m_iron_shield, (164, 210, 255)),
    "buff.base.poison_stack": ((74, 136, 32), (16, 34, 10), m_venom_drop, (176, 250, 104)),
    "buff.wow.bloodlust": ((182, 52, 28), (38, 12, 8), m_ogre_bloodlust, (255, 148, 76)),
    "buff.wow.avenging": ((196, 144, 36), (40, 28, 8), m_aura_halo, (255, 232, 138)),
    "buff.wow.shield_wall": ((58, 86, 122), (16, 24, 38), m_iron_shield, (238, 208, 122)),
    "buff.wow.mortal_wounds": ((136, 32, 34), (30, 8, 10), m_shield_crack, (245, 108, 108)),
    "buff.wow.sw_pain": ((92, 38, 134), (22, 8, 34), m_shadow_skull, (206, 118, 252)),
    "buff.wow.elixir_titan": ((164, 68, 112), (34, 14, 28), m_divine_shield, (255, 196, 214)),
}


def build_one(buff_id: str, fields: dict) -> Image.Image:
    bid = buff_id
    if bid in BUFF_SPECS:
        inn, out, fn, bc = BUFF_SPECS[bid]
        return make_buff_icon(inn, out, fn, bc)
    # Stances / forms / seals / aspects
    if bid == "buff.class.defensive_stance":
        return m_stance(None, S, "def")
    if bid == "buff.class.berserker_stance":
        return m_stance(None, S, "bers")
    if bid == "buff.class.bear_form":
        return m_stance(None, S, "bear")
    if bid == "buff.class.cat_form":
        return m_stance(None, S, "cat")
    if bid == "buff.class.seal_righteousness":
        return m_seal(None, S, "right")
    if bid == "buff.class.seal_wisdom":
        return m_seal(None, S, "wis")
    if bid == "buff.class.seal_light":
        return m_seal(None, S, "light")
    if bid == "buff.class.aspect_hawk":
        return m_aspect(None, S, "hawk")
    if bid == "buff.class.aspect_monkey":
        return m_aspect(None, S, "monkey")
    if bid == "buff.class.aspect_cheetah":
        return m_aspect(None, S, "cheetah")
    if bid == "buff.class.aspect_viper":
        return m_aspect(None, S, "viper")
    if bid == "buff.class.judgement_wisdom":
        return make_buff_icon((40, 110, 196), (12, 24, 46), lambda d, s: m_seal_glyph(d, s, (80, 180, 255)), (140, 214, 255))
    if bid == "buff.class.judgement_light":
        return make_buff_icon((186, 144, 40), (40, 28, 8), lambda d, s: m_seal_glyph(d, s, (255, 224, 110)), (255, 228, 132))
    if bid in ("buff.class.totem_stoneskin", "buff.class.totem_windfury"):
        fn = m_iron_shield if "stone" in bid else m_sprint
        bc = (206, 206, 196) if "stone" in bid else (142, 240, 255)
        inn = (76, 86, 102) if "stone" in bid else (40, 110, 124)
        return make_buff_icon(inn, (14, 20, 28), fn, bc)
    if bid == "buff.warlock.drain_soul":
        from class_icon_motifs import m_shadow_bolt_leech
        return make_buff_icon((96, 40, 138), (20, 8, 32), m_shadow_bolt_leech, (204, 126, 255))
    raise ValueError(f"no icon mapping for {bid}")


def m_seal_glyph(d, s, col):
    cx = s * 0.5
    d.polygon(regular_poly(cx, cx, s * 0.30, 6, math.pi / 6), fill=col, outline=(255, 248, 220), width=12)
    d.polygon(regular_poly(cx, cx, s * 0.16, 6, math.pi / 6), fill=(255, 248, 220))


def main():
    wmap_path = WMAP_PATH
    existing = read_wmap(wmap_path, verify=True)
    epaths = set(existing)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    buff_imgs = {}
    buff_rel_by_id = {}
    schema_files = [ROOT / "schemas" / fn for fn in
                    ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json")]

    mount_icons = {
        "mount.wow.steed": "ui/icons/wow_items/reins_steed.png",
        "mount.wow.armored_steed": "ui/icons/wow_items/reins_armored.png",
        "mount.wow.swift_wolf": "ui/icons/wow_items/reins_wolf.png",
    }
    rune_icons = {f"rune.wow.{k}": f"ui/icons/wow_items/rune_{k}.png"
                  for k in ("ruby", "sapphire", "emerald", "diamond", "topaz")}
    glyph_icons = {
        "glyph.wow.major_frostbolt": "ui/icons/wow_items/tome_frostbolt.png",
        "glyph.wow.major_execute": "ui/icons/wow_items/tome_execute.png",
        "glyph.wow.major_arcane_focus": "ui/icons/wow_items/tome_arcane.png",
        "glyph.wow.minor_vitality": "ui/icons/wow_items/tome_vitality.png",
    }
    faction_icons = {
        "faction.wow.ironforge": "ui/icons/sets/might.png",
        "faction.wow.argent_dawn": "ui/icons/sets/justicar.png",
        "faction.wow.scarlet": "ui/icons/sets/crusader.png",
    }
    field_updates = {**mount_icons, **rune_icons, **glyph_icons, **faction_icons}
    for rel in list(field_updates.values()):
        assert rel in epaths, f"missing referenced icon {rel}"

    # Verify wolf icon exists or use portrait path? `getHdUiTexture` reads any path in wmap; for faction/mount icon
    # fields consumers use getHdUiTexture so root-relative path is fine.
    for fn in schema_files:
        data = json.loads(fn.read_text(encoding="utf-8"))
        changed = False
        for o in data.get("objects", []):
            oid = o["id"]
            if o["kind"] == "buff":
                rel = buff_rel_by_id.get(oid)
                if rel is None:
                    stem = oid.split(".")[-1]
                    # Ensure unique stems across namespaces
                    rel = f"ui/icons/buffs/{oid.replace('.', '_').replace('buff_', '', 1)}.png"
                    rel = f"ui/icons/buffs/{oid[5:].replace('.', '_')}.png"
                    im = build_one(oid, o["fields"])
                    im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
                    out_path = ASSETS / rel
                    out_path.parent.mkdir(parents=True, exist_ok=True)
                    im.save(out_path)
                    buf = io.BytesIO()
                    im256.save(buf, format="PNG", optimize=True)
                    builder.add_file(rel, buf.getvalue())
                    buff_imgs[oid] = rel
                    buff_rel_by_id[oid] = rel
                o["fields"]["art_icon"] = rel
                changed = True
            elif oid in field_updates:
                rel = field_updates[oid]
                if oid in faction_icons:
                    # Faction crest icons: generate dedicated banner emblems so ironforge != might set
                    pass
                o["fields"]["icon"] = rel
                changed = True
        if changed:
            fn.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Update manifest.json art_catalog: prototypes icon/art_icon, models/destructibles/mounts refs, spirit_wolf fix
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    protos = cat.setdefault("prototypes", {})
    for bid, rel in buff_imgs.items():
        protos[bid] = dict(protos.get(bid, {}), icon=rel, art_icon=rel)
    for oid, rel in field_updates.items():
        protos[oid] = dict(protos.get(oid, {}), icon=rel)
    # Fix spirit_wolf dangling catalog refs (models live in models/classes, icon = portrait)
    sw = protos.get("unit.wow.spirit_wolf", {})
    protos["unit.wow.spirit_wolf"] = {
        **sw, "model_kind": "hunter_pet", "model": "models/classes/hunter_pet.glb",
        "portrait": "ui/portraits/hunter_pet.png", "icon": "ui/portraits/hunter_pet.png",
    }
    # Register buff icons under ui/icons_map for reference
    ui = cat.setdefault("ui", {})
    ui["icons_buffs"] = dict(sorted(buff_imgs.items()))
    # Add model_kind to mount prototypes catalog too
    for m_id, mk in (("mount.wow.steed", "mount_steed"),
                     ("mount.wow.armored_steed", "mount_armored_warhorse"),
                     ("mount.wow.swift_wolf", "mount_swift_wolf")):
        protos[m_id] = dict(protos.get(m_id, {}), model_kind=mk, model=f"models/mounts/{mk}.glb")
    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Sync on-disk asset_manifest.json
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
    dm_path.write_text(json.dumps(dm, indent=2, ensure_ascii=False), encoding="utf-8")

    # Preview contact sheet of all 46 buff icons
    all_b = sorted(buff_imgs.items())
    cols = 10
    rows = (len(all_b) + cols - 1) // cols
    sheet = Image.new("RGBA", (cols * 112, rows * 112), (26, 26, 32, 255))
    for i, (_, rel) in enumerate(all_b):
        im = Image.open(io.BytesIO((ASSETS / rel).read_bytes())).convert("RGBA").resize((104, 104))
        sheet.paste(im, ((i % cols) * 112 + 4, (i // cols) * 112 + 4), im)
    out_prev = ROOT / "build" / "audit" / "buff_icons_preview.png"
    out_prev.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_prev)
    print(f"[OK] {len(buff_imgs)} buff icons generated and packed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
