"""Generate missing skill icons, base + new equipment icons, new equipment/set prototypes,
and standalone legendary 3D weapon GLB models. Deterministic (fixed seeds, no hash()).

Usage: python tools/artgen/generate_equipment_and_icons.py
Then:  python tools/artgen/pack_equipment_art.py
"""
from __future__ import annotations

import json
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from class_icon_motifs import (
    RARITY_COLORS,
    S,
    draw_armor_item,
    draw_bevel_frame,
    draw_weapon_item,
    glow_circle,
    m_blink,
    m_charge,
    m_consecration,
    m_frost_nova,
    m_holy_light,
    m_holy_nova,
    m_shadow_bolt,
    m_war_roar,
    m_whirlwind,
    radial_bg,
    regular_poly,
    rgba_layer,
    star_pts,
)
from generate_class_2d import draw_item_icon
from gltf_kit import Geometry, LoadedGLB, RiggedModel, mat_rot_x, mat_rot_y, mat_rot_z, render_mesh
from materials import Atlas, make_gold, make_leather, make_steel, make_wood

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
S_SRC = S


# ---------------------------------------------------------------------------
# Skill icon motifs for missing abilities
# ---------------------------------------------------------------------------

def m_devotion(d, S):
    # Golden holy dome + shield cross
    cx, cy = S * 0.5, S * 0.52
    for r, w in ((0.38, 10), (0.31, 6)):
        d.arc([cx - S * r, cy - S * r, cx + S * r, cy + S * r], 180, 360, fill=(255, 222, 110), width=w)
    d.polygon([(cx, cy - S * 0.22), (cx + S * 0.2, cy - S * 0.14), (cx + S * 0.18, cy + S * 0.1),
               (cx, cy + S * 0.24), (cx - S * 0.18, cy + S * 0.1), (cx - S * 0.2, cy - S * 0.14)],
              fill=(244, 198, 66), outline=(255, 246, 200), width=10)
    d.rectangle([cx - S * 0.035, cy - S * 0.15, cx + S * 0.035, cy + S * 0.15], fill=(255, 250, 225))
    d.rectangle([cx - S * 0.11, cy - S * 0.05, cx + S * 0.11, cy + S * 0.025], fill=(255, 250, 225))
    for i in range(12):
        a = math.pi + i * math.pi / 11
        x0, y0 = cx + math.cos(a) * S * 0.38, cy + math.sin(a) * S * 0.38
        x1, y1 = cx + math.cos(a) * S * 0.46, cy + math.sin(a) * S * 0.46
        d.line([(x0, y0), (x1, y1)], fill=(255, 232, 140), width=8)


def m_dispel(d, S):
    # Dissolving violet-blue magic seal with cleansing shards
    cx, cy = S * 0.5, S * 0.5
    d.arc([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], 20, 150, fill=(120, 220, 255), width=22)
    d.arc([cx - S * 0.3, cy - S * 0.3, cx + S * 0.3, cy + S * 0.3], 200, 330, fill=(210, 120, 255), width=22)
    for i in range(8):
        a = i * math.pi / 4 + 0.2
        px, py = cx + math.cos(a) * S * 0.24, cy + math.sin(a) * S * 0.24
        d.polygon(regular_poly(px, py, S * 0.045, 4, a), fill=(225, 245, 255), outline=(90, 170, 230))
    d.polygon([(cx - S * 0.14, cy + S * 0.14), (cx + S * 0.16, cy - S * 0.16)], fill=None)
    d.line([(cx - S * 0.18, cy + S * 0.18), (cx + S * 0.2, cy - S * 0.2)], fill=(255, 255, 255), width=28)
    d.line([(cx - S * 0.18, cy - S * 0.18), (cx + S * 0.18, cy + S * 0.18)], fill=(180, 235, 255), width=16)


def m_shield(d, S):
    # Runic arcane shield barrier
    cx, cy = S * 0.5, S * 0.46
    pts = [(cx, cy - S * 0.32), (cx + S * 0.26, cy - S * 0.22), (cx + S * 0.22, cy + S * 0.1),
           (cx, cy + S * 0.3), (cx - S * 0.22, cy + S * 0.1), (cx - S * 0.26, cy - S * 0.22)]
    d.polygon(pts, fill=(64, 156, 255), outline=(240, 228, 160), width=14)
    d.polygon(regular_poly(cx, cy - S * 0.02, S * 0.13, 6, math.pi / 6), fill=(170, 230, 255), outline=(255, 255, 255), width=8)
    for a in range(0, 360, 45):
        r = math.radians(a)
        x, y = cx + math.cos(r) * S * 0.36, cy + math.sin(r) * S * 0.36
        d.ellipse([x - 10, y - 10, x + 10, y + 10], fill=(255, 240, 170))


def m_summon(d, S):
    # Arcane summoning portal with water elemental silhouette
    cx, cy = S * 0.5, S * 0.52
    d.ellipse([cx - S * 0.34, cy - S * 0.34, cx + S * 0.34, cy + S * 0.34], fill=(18, 56, 120), outline=(90, 210, 255), width=18)
    d.ellipse([cx - S * 0.25, cy - S * 0.25, cx + S * 0.25, cy + S * 0.25], outline=(180, 245, 255), width=8)
    # Water elemental torso, head, shoulders, arms
    d.ellipse([cx - S * 0.08, cy - S * 0.21, cx + S * 0.08, cy - S * 0.05], fill=(150, 235, 255), outline=(255, 255, 255), width=5)
    d.polygon([(cx - S * 0.16, cy - S * 0.06), (cx + S * 0.16, cy - S * 0.06), (cx + S * 0.11, cy + S * 0.16),
               (cx, cy + S * 0.27), (cx - S * 0.11, cy + S * 0.16)], fill=(96, 198, 250), outline=(220, 250, 255), width=6)
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.13, cy - S * 0.08), (cx + sx * S * 0.26, cy + S * 0.06),
                   (cx + sx * S * 0.21, cy + S * 0.14), (cx + sx * S * 0.12, cy + S * 0.03)],
                  fill=(120, 220, 255), outline=(230, 252, 255), width=4)


def m_taunt(d, S):
    # Crimson rage roar with sound shockwaves & target chevron
    m_war_roar(d, S, accent=(255, 80, 48), rune="cross")
    for r in (0.28, 0.36):
        d.arc([S * 0.5 - S * r, S * 0.46 - S * r, S * 0.5 + S * r, S * 0.46 + S * r],
              -45, 45, fill=(255, 190, 120), width=12)
        d.arc([S * 0.5 - S * r, S * 0.46 - S * r, S * 0.5 + S * r, S * 0.46 + S * r],
              135, 225, fill=(255, 190, 120), width=12)


def m_stomp(d, S):
    # Ground-shattering seismic war stomp shockwave
    cx, cy = S * 0.5, S * 0.64
    for r, w, col in ((0.36, 18, (214, 142, 56)), (0.27, 12, (250, 196, 92)), (0.17, 10, (255, 232, 160))):
        d.ellipse([cx - S * r, cy - S * r * 0.48, cx + S * r, cy + S * r * 0.48], outline=col, width=w)
    # Heavy war boot stamping down
    d.polygon([(S * 0.36, S * 0.14), (S * 0.62, S * 0.14), (S * 0.64, S * 0.5), (S * 0.76, S * 0.62),
               (S * 0.72, S * 0.7), (S * 0.32, S * 0.7), (S * 0.32, S * 0.54)], fill=(112, 72, 42), outline=(236, 186, 86), width=10)
    # Rising rock shards
    for ox, oy in ((-0.28, -0.1), (0.28, -0.12), (-0.16, 0.08), (0.18, 0.1)):
        px, py = cx + S * ox, cy + S * oy
        d.polygon([(px, py - S * 0.13), (px + S * 0.05, py), (px - S * 0.05, py)], fill=(196, 154, 92), outline=(90, 60, 30))


def m_evocation(d, S):
    # Arcane meditation: concentric rune rings + levitating crystals + converging mana streams
    cx, cy = S * 0.5, S * 0.5
    for r, col, w in ((0.36, (110, 160, 255), 10), (0.27, (180, 140, 255), 8), (0.18, (120, 225, 255), 6)):
        d.ellipse([cx - S * r, cy - S * r, cx + S * r, cy + S * r], outline=col, width=w)
    for i in range(6):
        a = i * math.pi / 3
        px, py = cx + math.cos(a) * S * 0.3, cy + math.sin(a) * S * 0.3
        d.polygon([(px, py - S * 0.07), (px + S * 0.04, py), (px, py + S * 0.07), (px - S * 0.04, py)],
                  fill=(140, 230, 255), outline=(255, 255, 255), width=4)
        d.line([(px, py), (cx, cy)], fill=(140, 200, 255), width=5)
    d.polygon(star_pts(cx, cy, S * 0.14, S * 0.06, 4), fill=(230, 200, 255), outline=(255, 255, 255), width=6)


NEW_SKILL_ICONS = {
    # stem: (motif_fn, inner_rgb, outer_rgb)
    "devotion_aura": (m_devotion, (198, 152, 44), (48, 32, 8)),
    "dispel_magic": (m_dispel, (64, 136, 208), (16, 28, 68)),
    "power_word_shield": (m_shield, (56, 138, 220), (14, 36, 86)),
    "summon_elemental": (m_summon, (40, 158, 216), (8, 38, 84)),
    "taunt_roar": (m_taunt, (206, 62, 36), (58, 12, 10)),
    "war_stomp": (m_stomp, (184, 118, 42), (48, 28, 10)),
    "evocation": (m_evocation, (92, 96, 224), (22, 18, 74)),
}

NEW_SKILL_ABILITY_MAP = {
    "devotion_aura": "ability.base.devotion_aura",
    "dispel_magic": "ability.base.dispel_magic",
    "power_word_shield": "ability.base.power_word_shield",
    "summon_elemental": "ability.base.summon_elemental",
    "taunt_roar": "ability.base.taunt_roar",
    "war_stomp": "ability.base.war_stomp",
    "evocation": "ability.mage.evocation",
    # Map-derived custom ability (created in MapPacker via createDerived): clone frost nova visual
    "super_nova": "ability.custom.super_nova",
}


def render_skill_icon(motif_fn, inner, outer, stem):
    canvas = radial_bg(inner, outer).convert("RGBA")
    canvas = glow_circle(canvas, (S * 0.5, S * 0.5), S * 0.3,
                         tuple(min(255, int(c * 1.4)) for c in inner), blur=70, strength=0.7)
    layer = rgba_layer()
    motif_fn(ImageDraw.Draw(layer), S)
    canvas = Image.alpha_composite(canvas, layer)
    border = tuple(min(255, int(c * 1.15)) for c in inner)
    return draw_bevel_frame(canvas, border, gem=border)


# ---------------------------------------------------------------------------
# Equipment motifs (gloves, rings, potions, new weapons & armor)
# ---------------------------------------------------------------------------

def draw_gauntlets(d, S, c_main=(68, 118, 166), c_trim=(220, 180, 82), accent=(120, 220, 255)):
    dark = tuple(int(c * 0.55) for c in c_main)
    for sx in (-1, 1):
        gx = S * (0.5 + sx * 0.2)
        # Cuff
        d.polygon([(gx - S * 0.11, S * 0.62), (gx + S * 0.11, S * 0.62),
                   (gx + S * 0.13, S * 0.82), (gx - S * 0.13, S * 0.82)], fill=dark, outline=c_trim, width=8)
        # Palm & knuckle plate
        d.rounded_rectangle([gx - S * 0.1, S * 0.32, gx + S * 0.1, S * 0.64], radius=24, fill=c_main, outline=c_trim, width=9)
        # Finger plates fanned upward
        for f in range(4):
            fx = gx + (f - 1.5) * S * 0.048
            top = S * (0.16 + abs(f - 1.5) * 0.025)
            d.rounded_rectangle([fx - S * 0.021, top, fx + S * 0.021, S * 0.36], radius=10, fill=c_main, outline=c_trim, width=5)
        # Thumb
        d.polygon([(gx - sx * S * 0.1, S * 0.52), (gx - sx * S * 0.16, S * 0.42), (gx - sx * S * 0.13, S * 0.38), (gx - sx * S * 0.07, S * 0.46)],
                  fill=c_main, outline=c_trim, width=6)
        # Gem on back of hand
        d.polygon(regular_poly(gx, S * 0.48, S * 0.04, 4, math.pi / 4), fill=accent, outline=(255, 255, 255))


def draw_ring(d, S, band=(210, 180, 90), gem=(110, 210, 255), glow=(120, 210, 255)):
    cx, cy = S * 0.5, S * 0.56
    r = S * 0.25
    d.arc([cx - r, cy - r, cx + r, cy + r], 0, 360, fill=tuple(int(c * 0.55) for c in band), width=int(S * 0.1))
    d.arc([cx - r, cy - r, cx + r, cy + r], 140, 320, fill=band, width=int(S * 0.085))
    d.arc([cx - r * 0.82, cy - r * 0.82, cx + r * 0.82, cy + r * 0.82], 160, 300, fill=(255, 250, 210), width=int(S * 0.025))
    # Claws & big gem
    gy = cy - r
    for a in (-0.9, -0.3, 0.3, 0.9):
        d.polygon(regular_poly(cx + math.sin(a) * S * 0.1, gy - math.cos(a) * S * 0.02, S * 0.035, 3, a), fill=band)
    d.polygon([(cx, gy - S * 0.14), (cx + S * 0.11, gy - S * 0.04), (cx, gy + S * 0.07), (cx - S * 0.11, gy - S * 0.04)],
              fill=gem, outline=(255, 255, 255), width=10)
    d.polygon([(cx, gy - S * 0.14), (cx + S * 0.04, gy - S * 0.04), (cx, gy + S * 0.02), (cx - S * 0.04, gy - S * 0.04)],
              fill=(255, 255, 255))


def draw_potion(d, S, liquid=(224, 44, 52), glow_col=(255, 90, 90), cork=(146, 96, 48)):
    cx = S * 0.5
    # Flask glass body (round bottom + neck)
    d.rounded_rectangle([cx - S * 0.07, S * 0.18, cx + S * 0.07, S * 0.42], radius=12, fill=(196, 222, 240), outline=(230, 245, 255), width=8)
    d.ellipse([cx - S * 0.27, S * 0.32, cx + S * 0.27, S * 0.88], fill=(186, 214, 236), outline=(235, 248, 255), width=12)
    # Liquid fill (lower bulb)
    d.pieslice([cx - S * 0.23, S * 0.35, cx + S * 0.23, S * 0.85], 10, 170, fill=liquid)
    d.rectangle([cx - S * 0.215, S * 0.56, cx + S * 0.215, S * 0.6], fill=liquid)
    d.ellipse([cx - S * 0.21, S * 0.49, cx + S * 0.21, S * 0.68], fill=liquid)
    # Neck rim & cork
    d.rounded_rectangle([cx - S * 0.095, S * 0.16, cx + S * 0.095, S * 0.23], radius=10, fill=(226, 236, 248), outline=(255, 255, 255), width=5)
    d.rectangle([cx - S * 0.05, S * 0.09, cx + S * 0.05, S * 0.17], fill=cork)
    # Specular highlight & bubbles
    d.arc([cx - S * 0.21, S * 0.36, cx + S * 0.17, S * 0.8], 140, 215, fill=(255, 255, 255), width=14)
    for bx, by, br in ((0.42, 0.68, 0.025), (0.58, 0.62, 0.018), (0.47, 0.57, 0.014)):
        d.ellipse([S * (bx - br), S * (by - br), S * (bx + br), S * (by + br)], outline=(255, 220, 220), width=4)


def draw_great_axe(d, S, handle=(110, 64, 30), blade=(180, 192, 210), edge=(255, 120, 50), gem=(255, 160, 40)):
    # Handle diagonal
    d.line([(S * 0.18, S * 0.9), (S * 0.74, S * 0.14)], fill=handle, width=int(S * 0.055))
    d.line([(S * 0.18, S * 0.9), (S * 0.74, S * 0.14)], fill=(min(255, handle[0] + 35), min(255, handle[1] + 25), handle[2]), width=int(S * 0.02))
    # Double crescent axe head
    cx, cy = S * 0.66, S * 0.26
    for sx in (-1, 1):
        pts = [(cx + sx * S * 0.03, cy - S * 0.14), (cx + sx * S * 0.22, cy - S * 0.2), (cx + sx * S * 0.31, cy - S * 0.04),
               (cx + sx * S * 0.29, cy + S * 0.18), (cx + sx * S * 0.12, cy + S * 0.2), (cx + sx * S * 0.02, cy + S * 0.1)]
        d.polygon(pts, fill=blade, outline=edge, width=12)
    d.ellipse([cx - S * 0.075, cy - S * 0.075, cx + S * 0.075, cy + S * 0.075], fill=(60, 54, 62), outline=gem, width=8)
    d.ellipse([cx - S * 0.035, cy - S * 0.035, cx + S * 0.035, cy + S * 0.035], fill=gem)


def draw_bow(d, S, limb=(70, 168, 104), trim=(244, 208, 108), glow=(120, 255, 168)):
    # Curved bow limbs + bowstring + arrow
    pts = []
    for i in range(41):
        t = i / 40
        y = S * (0.1 + 0.8 * t)
        x = S * (0.34 + 0.24 * math.sin(math.pi * t) - 0.1 * (t - 0.5))
        pts.append((x, y))
    d.line(pts, fill=tuple(int(c * 0.5) for c in limb), width=int(S * 0.07), joint="curve")
    d.line(pts, fill=limb, width=int(S * 0.048), joint="curve")
    d.line(pts, fill=trim, width=int(S * 0.014), joint="curve")
    # String
    d.line([(pts[0][0], pts[0][1]), (S * 0.32, S * 0.5), (pts[-1][0], pts[-1][1])], fill=(240, 245, 230), width=6)
    # Arrow nocked
    d.line([(S * 0.2, S * 0.54), (S * 0.78, S * 0.44)], fill=trim, width=10)
    d.polygon([(S * 0.82, S * 0.43), (S * 0.72, S * 0.39), (S * 0.73, S * 0.49)], fill=(220, 240, 255), outline=glow)
    for tx, ty in ((0.48, 0.12), (0.48, 0.86)):
        d.polygon(star_pts(S * tx, S * ty, S * 0.05, S * 0.02, 4), fill=glow)


def draw_amulet(d, S, chain=(226, 192, 92), gem=(80, 220, 140)):
    cx = S * 0.5
    d.arc([cx - S * 0.28, S * 0.08, cx + S * 0.28, S * 0.68], 20, 160, fill=chain, width=22)
    # Pendant medallion
    cy = S * 0.58
    d.polygon(regular_poly(cx, cy, S * 0.2, 8, math.pi / 8), fill=(52, 42, 38), outline=chain, width=16)
    d.polygon(regular_poly(cx, cy, S * 0.13, 6, math.pi / 6), fill=gem, outline=(255, 255, 255), width=8)
    d.polygon(regular_poly(cx - S * 0.03, cy - S * 0.03, S * 0.05, 6, math.pi / 6), fill=(220, 255, 235))


def make_custom_item_image(slot, style, rarity, armor_kind="plate"):
    border = RARITY_COLORS.get(rarity, (210, 200, 160))
    inner = tuple(min(255, int(border[k] * 0.55 + 40)) for k in range(3))
    canvas = radial_bg(inner, (16, 14, 22)).convert("RGBA")
    canvas = glow_circle(canvas, (S * 0.5, S * 0.48), S * 0.24, border, blur=90, strength=0.5)
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    if style == "gauntlets_blue":
        draw_gauntlets(d, S, (64, 122, 190), (236, 198, 98), (120, 220, 255))
    elif style == "gauntlets_sunwell":
        draw_gauntlets(d, S, (98, 62, 168), (246, 206, 104), (210, 150, 255))
    elif style == "gauntlets_fel":
        draw_gauntlets(d, S, (74, 68, 78), (206, 68, 44), (110, 255, 110))
    elif style == "legs_wild":
        c_main, c_trim = (96, 68, 38), (166, 218, 108)
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.09, S * 0.14), (lx + S * 0.09, S * 0.14), (lx + S * 0.075, S * 0.84), (lx - S * 0.075, S * 0.84)], fill=c_main, outline=(42, 30, 16), width=6)
            d.rectangle([lx - S * 0.085, S * 0.14, lx + S * 0.085, S * 0.22], fill=c_trim)
            d.ellipse([lx - S * 0.075, S * 0.45, lx + S * 0.075, S * 0.6], fill=(122, 88, 48), outline=c_trim, width=5)
    elif style == "legs_fel":
        c_main, c_trim = (64, 60, 72), (232, 92, 48)
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.09, S * 0.14), (lx + S * 0.09, S * 0.14), (lx + S * 0.075, S * 0.84), (lx - S * 0.075, S * 0.84)], fill=c_main, outline=(24, 22, 28), width=6)
            d.rectangle([lx - S * 0.085, S * 0.14, lx + S * 0.085, S * 0.22], fill=c_trim)
            d.ellipse([lx - S * 0.075, S * 0.45, lx + S * 0.075, S * 0.6], fill=(96, 88, 104), outline=c_trim, width=5)
    elif style == "gauntlets_frost":
        draw_gauntlets(d, S, (92, 142, 178), (190, 236, 255), (96, 226, 255))
    elif style == "ring_frost":
        draw_ring(d, S, (196, 214, 236), (86, 210, 255), (86, 210, 255))
    elif style == "ring_arcane":
        draw_ring(d, S, (232, 192, 86), (186, 110, 255), (186, 110, 255))
    elif style == "amulet_nature":
        draw_amulet(d, S, (226, 192, 92), (86, 230, 128))
    elif style == "potion_hp":
        draw_potion(d, S, (222, 40, 52), (255, 90, 90))
    elif style == "potion_mp":
        draw_potion(d, S, (42, 96, 236), (90, 160, 255))
    elif style == "potion_sun":
        draw_potion(d, S, (242, 168, 34), (255, 214, 90))
    elif style == "bow_star":
        draw_bow(d, S)
    elif style == "axe_fel":
        draw_great_axe(d, S, (92, 56, 32), (116, 132, 120), (96, 240, 108), (110, 255, 120))
    elif style == "axe_war":
        draw_great_axe(d, S, (118, 68, 34), (192, 204, 220), (255, 140, 40), (255, 196, 60))
    elif style == "dagger":
        # Swap context to draw sword_1h then scale; draw dagger directly
        d.line([(S * 0.25, S * 0.86), (S * 0.36, S * 0.7)], fill=(82, 50, 30), width=36)
        d.line([(S * 0.22, S * 0.7), (S * 0.5, S * 0.58)], fill=(238, 196, 92), width=24)
        d.polygon([(S * 0.36, S * 0.68), (S * 0.54, S * 0.6), (S * 0.84, S * 0.16), (S * 0.56, S * 0.28)],
                  fill=(204, 218, 236), outline=(92, 110, 138), width=8)
        d.polygon([(S * 0.36, S * 0.68), (S * 0.45, S * 0.64), (S * 0.82, S * 0.18)], fill=(245, 250, 255))
    elif slot in ("head", "chest", "legs", "feet"):
        draw_armor_item(d, S, slot, style, armor_kind or "plate")
    elif slot == "weapon":
        draw_weapon_item(d, S, style)
    else:
        draw_gauntlets(d, S)
    canvas = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(canvas, border, gem=border)


# item_id -> (stem, zh, en, slot, style, armor_class, rarity, fields, custom_kind)
BASE_ITEM_ICON_SPECS = [
    ("item.base.potion_hp", "potion_hp", "治疗药水", "Healing Potion", "none", "potion_hp", "none", "common", {}, "potion_hp"),
    ("item.base.potion_mp", "potion_mp", "法力药水", "Mana Potion", "none", "potion_mp", "none", "common", {}, "potion_mp"),
    ("item.base.boots_speed", "boots_speed", "疾行之靴", "Boots of Speed", "feet", "crusader_boots", "leather", "uncommon", {}, "existing"),
    ("item.base.claws_attack", "claws_attack", "攻击之爪", "Claws of Attack", "hands", "gauntlets_frost", "leather", "rare", {}, "gauntlets_frost"),
    ("item.base.frost_blade", "frost_blade", "霜之刃", "Frost Blade", "main_hand", "sword_1h", "none", "legendary", {}, "weapon:frost_blade"),
    ("item.base.greatsword_2h", "greatsword_2h", "霜狼巨剑", "Greatsword of the Frostwolf", "main_hand", "gorehowl", "none", "legendary", {}, "weapon:greatsword_2h"),
    ("item.base.frostwolf_gloves", "frostwolf_gloves", "霜狼护手", "Frostwolf Gauntlets", "hands", "gauntlets_blue", "mail", "epic", {}, "gauntlets_blue"),
    ("item.base.frostwolf_ring", "frostwolf_ring", "霜狼指环", "Frostwolf Band", "ring1", "ring_frost", "none", "mythic", {}, "ring_frost"),
]


# New equipment batch (all fields validated against object_schema.json)
NEW_ITEMS = [
    # Arcane / Spellcaster set: Sunwell Regalia (3 pieces + weapon)
    ("item.equip.sunwell_crown", "sunwell_crown", "阳炎秘法头冠", "Sunwell Arcanist Crown", "head", "mage_hat", "cloth", "epic",
     {"set_id": "set.equip.sunwell", "bonus_hp": 170, "bonus_mana": 260, "bonus_int": 22, "bonus_crit": 0.08, "bonus_armor": 6, "gold_cost": 620}),
    ("item.equip.sunwell_robe", "sunwell_robe", "阳炎秘法长袍", "Sunwell Arcanist Robes", "chest", "mage_robe", "cloth", "epic",
     {"set_id": "set.equip.sunwell", "bonus_hp": 250, "bonus_mana": 320, "bonus_int": 28, "bonus_magic_resist": 0.15, "bonus_armor": 9, "gold_cost": 760}),
    ("item.equip.sunwell_gloves", "sunwell_gloves", "阳炎编织手套", "Sunwell Silk Gloves", "hands", "gauntlets_sunwell", "cloth", "rare",
     {"set_id": "set.equip.sunwell", "bonus_mana": 180, "bonus_int": 16, "bonus_aspd_pct": 0.14, "bonus_crit": 0.06, "gold_cost": 450}),
    ("item.equip.sunwell_staff", "sunwell_staff", "日蚀星火法杖", "Staff of the Eclipsed Star", "main_hand", "priest_staff", "none", "legendary",
     {"weapon_handedness": "one_hand", "weapon_min_dmg": 54, "weapon_max_dmg": 82, "weapon_attack_speed": 0.7407,
      "set_id": "set.equip.sunwell", "bonus_int": 32, "bonus_mana": 300, "bonus_crit": 0.14, "bonus_damage": 28, "gold_cost": 1350, "lumber_cost": 120}),

    # Nature / Ranger / Agility set: Wildheart Hunt
    ("item.equip.wildheart_helm", "wildheart_helm", "荒野之心兜帽", "Wildheart Stalker Hood", "head", "cenarion_helm", "leather", "epic",
     {"set_id": "set.equip.wildheart", "bonus_hp": 200, "bonus_agi": 22, "bonus_crit": 0.1, "bonus_armor": 8, "gold_cost": 580}),
    ("item.equip.wildheart_chest", "wildheart_chest", "荒野追猎胸甲", "Wildheart Leather Vest", "chest", "cenarion_chest", "leather", "epic",
     {"set_id": "set.equip.wildheart", "bonus_hp": 290, "bonus_agi": 26, "bonus_dodge": 0.1, "bonus_armor": 11, "gold_cost": 700}),
    ("item.equip.wildheart_legs", "wildheart_legs", "荒野追猎护腿", "Wildheart Legguards", "legs", "legs_wild", "leather", "rare",
     {"set_id": "set.equip.wildheart", "bonus_hp": 210, "bonus_agi": 18, "bonus_speed_pct": 0.12, "bonus_armor": 8, "gold_cost": 480}),
    ("item.equip.wildheart_bow", "starfall_bow", "群星坠落长弓", "Starfall Greatbow", "main_hand", "bow_star", "none", "mythic",
     {"weapon_handedness": "two_hand", "weapon_min_dmg": 392, "weapon_max_dmg": 588, "weapon_attack_speed": 4.0,
      "weapon_range_bonus": 7.5, "set_id": "set.equip.wildheart", "bonus_agi": 36, "bonus_crit": 0.2, "gold_cost": 1800, "lumber_cost": 220}),

    # Fel / Strength breaker set: Doomforge Legion
    ("item.equip.doomforge_helm", "doomforge_helm", "灭铸魔铁盔", "Doomforge Warhelm", "head", "might_helm", "plate", "epic",
     {"set_id": "set.equip.doomforge", "bonus_hp": 260, "bonus_str": 22, "bonus_armor": 12, "armor_type_grant": "heavy", "gold_cost": 660}),
    ("item.equip.doomforge_chest", "doomforge_chest", "灭铸魔铁板甲", "Doomforge Cuirass", "chest", "might_chest", "plate", "epic",
     {"set_id": "set.equip.doomforge", "bonus_hp": 390, "bonus_str": 28, "bonus_armor": 16, "armor_type_grant": "heavy", "bonus_magic_resist": 0.14, "gold_cost": 820}),
    ("item.equip.doomforge_legs", "doomforge_legs", "灭铸魔铁腿铠", "Doomforge Legplates", "legs", "legs_fel", "plate", "rare",
     {"set_id": "set.equip.doomforge", "bonus_hp": 280, "bonus_str": 18, "bonus_armor": 11, "armor_type_grant": "heavy", "gold_cost": 540}),
    ("item.equip.doomforge_gauntlets", "doomforge_gloves", "灭铸粉碎手甲", "Doomforge Crushers", "hands", "gauntlets_fel", "plate", "epic",
     {"set_id": "set.equip.doomforge", "bonus_str": 20, "bonus_aspd_pct": 0.2, "bonus_armor": 7, "bonus_crit": 0.08, "gold_cost": 560}),
    ("item.equip.fel_greataxe", "fel_greataxe", "邪能灭世巨斧", "Felbane Worldsplitter", "main_hand", "axe_fel", "none", "mythic",
     {"weapon_handedness": "two_hand", "weapon_min_dmg": 370, "weapon_max_dmg": 555, "weapon_attack_speed": 4.0,
      "set_id": "set.equip.doomforge", "bonus_str": 40, "bonus_hp": 320, "bonus_crit": 0.18, "gold_cost": 1950, "lumber_cost": 240}),

    # Standalone epic accessories & consumables
    ("item.equip.arcane_signet", "ring_arcane", "奥术君王玺戒", "Signet of the Arcane Lord", "ring1", "ring_arcane", "none", "mythic",
     {"bonus_int": 24, "bonus_mana": 320, "bonus_crit": 0.1, "gold_cost": 880}),
    ("item.equip.spirit_pendant", "spirit_amulet", "翡翠梦境坠饰", "Pendant of the Emerald Dream", "neck", "amulet_nature", "none", "epic",
     {"bonus_hp": 240, "bonus_spi": 20, "bonus_magic_resist": 0.12, "gold_cost": 640}),
    ("item.equip.shadow_dagger", "shadow_dagger", "影刃刺杀短匕", "Dagger of the Nightblade", "main_hand", "dagger", "none", "epic",
     {"weapon_handedness": "one_hand", "weapon_min_dmg": 107, "weapon_max_dmg": 160, "weapon_attack_speed": 1.8,
      "bonus_agi": 20, "bonus_crit": 0.16, "bonus_damage": 18, "gold_cost": 780}),
    ("item.equip.solar_flask", "solar_flask", "烈阳精粹合剂", "Flask of Solar Essence", "none", "potion_sun", "none", "epic",
     {"item_kind": "consumable", "max_charges": 2, "heal_on_use": 320, "mana_on_use": 240, "use_buff": "buff.wow.elixir_titan", "gold_cost": 300}),
]

NEW_SETS = [
    ("set.equip.sunwell", "str.set.sunwell", "阳炎秘法套装", "Sunwell Regalia",
     {"pieces_2_int": 0}, None),
]

# Valid set fields per object_schema: use pieces_2_hp/armor/crit/aspd_pct and pieces_4_*
SET_DEFS = {
    "set.equip.sunwell": ("阳炎秘法套装", "Sunwell Regalia",
                          {"pieces_2_hp": 180.0, "pieces_2_crit": 0.12, "pieces_4_dmg_pct": 0.28, "pieces_4_magic_res": 0.2}),
    "set.equip.wildheart": ("荒野追猎套装", "Wildheart Hunt",
                            {"pieces_2_hp": 160.0, "pieces_2_crit": 0.14, "pieces_4_dmg_pct": 0.3, "pieces_4_speed_pct": 0.18}),
    "set.equip.doomforge": ("灭铸军团套装", "Doomforge Legion",
                            {"pieces_2_hp": 320.0, "pieces_2_armor": 10.0, "pieces_4_dmg_pct": 0.34, "pieces_4_hp_regen": 12.0}),
}


def generate_icons():
    out_icons = {}
    # 1. Skill icons (class_skills/<stem>.png + _256.png) — stem heuristic in HdArtPack picks them up,
    # and MapPacker-derived abilities (ability.custom.super_nova) also work via stem.
    for stem, (fn, inner, outer) in NEW_SKILL_ICONS.items():
        im = render_skill_icon(fn, inner, outer, stem)
        p = ASSETS / f"ui/icons/class_skills/{stem}.png"
        p.parent.mkdir(parents=True, exist_ok=True)
        im.save(p)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(p.with_name(f"{stem}_256.png"))
        out_icons[f"ability.base.{stem}" if stem not in ("evocation",) else "ability.mage.evocation"] = f"ui/icons/class_skills/{stem}.png"

    ab_super = ASSETS / "ui/icons/class_skills/super_nova.png"
    im_fn = Image.open(ASSETS / "ui/icons/class_skills/frost_nova.png")
    im_fn.save(ab_super)
    im_fn.resize((256, 256), Image.Resampling.LANCZOS).save(ab_super.with_name("super_nova_256.png"))
    out_icons["ability.custom.super_nova"] = "ui/icons/class_skills/super_nova.png"

    # 2. Item icons into class_items/<stem>.png (runtime stem fallback) + art_catalog.ui.icons_items mapping
    for iid, stem, _zh, _en, slot, style, ac, rarity, _extra, kind in BASE_ITEM_ICON_SPECS:
        if kind == "existing":
            # Reuse proven armor motif with correct armor palette
            from PIL import Image as _Im
            pass
        if kind.startswith("weapon:"):
            # Draw specific named weapon for frost blade / greatsword to differentiate from generic sword
            border = RARITY_COLORS[rarity]
            inner = tuple(min(255, int(border[k] * 0.55 + 40)) for k in range(3))
            canvas = radial_bg(inner, (14, 18, 32)).convert("RGBA")
            canvas = glow_circle(canvas, (S * 0.5, S * 0.5), S * 0.26, border, blur=90, strength=0.6)
            layer = rgba_layer()
            d = ImageDraw.Draw(layer)
            if kind == "weapon:frost_blade":
                # Icy runeblade: cyan blade + ice-blue hilt gem + snow runes
                d.polygon([(S * 0.26, S * 0.82), (S * 0.66, S * 0.2), (S * 0.78, S * 0.12), (S * 0.76, S * 0.28), (S * 0.36, S * 0.88)],
                          fill=(168, 232, 255), outline=(240, 252, 255), width=10)
                d.line([(S * 0.34, S * 0.82), (S * 0.72, S * 0.22)], fill=(82, 176, 236), width=10)
                d.line([(S * 0.18, S * 0.64), (S * 0.48, S * 0.86)], fill=(196, 240, 255), width=24)
                d.ellipse([S * 0.3 - 16, S * 0.73 - 16, S * 0.3 + 16, S * 0.73 + 16], fill=(70, 210, 255), outline=(255, 255, 255), width=4)
                for rx, ry in ((0.54, 0.48), (0.62, 0.38), (0.46, 0.56)):
                    d.polygon(star_pts(S * rx, S * ry, S * 0.035, S * 0.014, 4), fill=(255, 255, 255))
            else:
                draw_great_axe(d, S, (86, 58, 40), (192, 214, 238), (110, 196, 255), (96, 210, 255))
            im = draw_bevel_frame(Image.alpha_composite(canvas, layer), border, gem=border)
        elif kind == "existing":
            im = make_custom_item_image(slot, style, rarity, ac)
        else:
            im = make_custom_item_image(slot, style, rarity, ac)
        p = ASSETS / f"ui/icons/class_items/{stem}.png"
        im.save(p)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(p.with_name(f"{stem}_256.png"))
        out_icons[iid] = f"ui/icons/class_items/{stem}.png"

    # New equipment icons (filename uses item ID stem so HdArtPack stem heuristic also matches)
    for iid, stem, _zh, _en, slot, style, ac, rarity, _extra in NEW_ITEMS:
        id_stem = iid.rsplit(".", 1)[-1]
        im = make_custom_item_image(slot, style, rarity, ac)
        p = ASSETS / f"ui/icons/class_items/{id_stem}.png"
        im.save(p)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(p.with_name(f"{id_stem}_256.png"))
        out_icons[iid] = f"ui/icons/class_items/{id_stem}.png"

    return out_icons


# ---------------------------------------------------------------------------
# 3D Legendary weapon models (single root bone, PBR atlas, 5 clips)
# ---------------------------------------------------------------------------

W, _unused_w = None, None


def make_weapon_atlas(seed):
    atlas = Atlas(size=1024, rows=5, seed=seed)
    atlas.add("steel", make_steel(256, tint=(210, 220, 234), grime=0.06, rivets=False), metallic=0.92, roughness=0.24)
    atlas.add("dark_steel", make_steel(256, tint=(92, 98, 116), grime=0.14, rivets=True), metallic=0.88, roughness=0.34)
    atlas.add("gold", make_gold(256, tint=(248, 204, 96), pattern=True), metallic=0.95, roughness=0.2)
    atlas.add("wood", make_wood(256, base=(124, 76, 38), planks=3), metallic=0.0, roughness=0.72)
    atlas.add("leather", make_leather(256, base=(72, 44, 28)), metallic=0.0, roughness=0.8)
    # Bright emissive-looking gems/runes baked into albedo
    from materials import make_gold as _mg
    atlas.add("gem_cyan", _mg(256, tint=(92, 226, 255), pattern=False), metallic=0.25, roughness=0.12)
    atlas.add("gem_fel", _mg(256, tint=(96, 255, 120), pattern=False), metallic=0.2, roughness=0.14)
    atlas.add("gem_arcane", _mg(256, tint=(186, 120, 255), pattern=False), metallic=0.25, roughness=0.14)
    atlas.add("gem_fire", _mg(256, tint=(255, 146, 48), pattern=False), metallic=0.2, roughness=0.15)
    atlas.add("gem_star", _mg(256, tint=(255, 238, 150), pattern=False), metallic=0.4, roughness=0.15)
    # Fill remaining rows with steel so UV sampling never hits empty black
    for i in range(10, 20):
        atlas.add(f"extra_{i}", make_steel(256, tint=(200, 208, 220), grime=0.08, rivets=False), metallic=0.9, roughness=0.28)
    rm_alb, rm_mr = atlas.build_images()
    return atlas, rm_alb, rm_mr


def make_standalone_weapon(key):
    rm = RiggedModel(key)
    seeds = {"thunderfury": 4101, "frostmourne_weapon": 4102, "ashbringer": 4103,
             "gorehowl_weapon": 4104, "doomhammer_weapon": 4105, "starfall_bow": 4106}
    seed = seeds[key]
    atlas, alb, mr = make_weapon_atlas(seed)
    rm.albedo_pil, rm.mr_pil = alb, mr
    R = atlas.regions
    rm._reg = R
    rm.add_joint("Root", (0, 0, 0))
    b = 0
    g = rm.geo

    def add_handle(y0, y1, r, reg_key="leather", col=(90, 56, 34)):
        g.add_revolve([(0, y0), (r, y0), (r, y1), (0, y1)], 20, col, b, region=R[reg_key])
        # Pommel
        g.add_sphere((0, y0 - 0.03, 0), r * 1.35, (236, 196, 92), b, region=R["gold"])

    if key == "thunderfury":
        # Blessed Blade of the Windseeker: curved lightning sword + ornate gold crossguard
        add_handle(-0.72, -0.18, 0.032)
        g.add_sphere((0, -0.72, 0), 0.07, (248, 214, 110), b, region=R["gem_cyan"])
        g.add_rounded_box((0, -0.14, 0), (0.5, 0.075, 0.1), 0.025, (246, 206, 96), b, region=R["gold"])
        # Curving jagged lightning blade built from lofted sections along +Y
        secs = []
        for i in range(30):
            t = i / 29
            y = -0.08 + t * 1.35
            x = 0.14 * math.sin(t * math.pi * 1.2) * (1.0 - t * 0.3)
            w = 0.095 * (1.0 - 0.75 * t ** 3) * (1.0 + 0.18 * math.sin(t * 28))
            th = 0.018 * (1.0 - 0.5 * t)
            secs.append([(x + w, y, 0), (x + w * 0.4, y, th), (x - w * 0.4, y, th),
                         (x - w, y, 0), (x - w * 0.4, y, -th), (x + w * 0.4, y, -th)])
        g.add_loft(secs, (222, 238, 252), b, region=R["steel"])
        # Floating lightning orbs around guard
        for a in (0, 2.1, 4.2):
            g.add_sphere((math.cos(a) * 0.26, -0.1 + 0.06 * math.sin(a * 2), math.sin(a) * 0.26),
                         0.028, (170, 240, 255), b, region=R["gem_cyan"])
    elif key == "frostmourne_weapon":
        # Frostmourne: wide runeblade with jagged ice runes & skull guard
        add_handle(-0.78, -0.24, 0.036)
        # Crossguard horns (curved tubes)
        for sx in (-1, 1):
            g.add_tube([(0, -0.2, 0), (sx * 0.2, -0.22, 0), (sx * 0.32, -0.12, 0), (sx * 0.3, 0.02, 0)],
                       [0.035, 0.04, 0.03, 0.012], 12, (220, 232, 248), b, region=R["steel"])
        g.add_sphere((0, -0.2, 0.045), 0.065, (100, 220, 255), b, region=R["gem_cyan"])
        # Wide blade with fuller
        secs = []
        for i in range(28):
            t = i / 27
            y = -0.12 + t * 1.48
            w = 0.14 * (1.0 - t ** 6)
            th = 0.026 * (1.0 - 0.5 * t)
            secs.append([(w, y, 0), (w * 0.55, y, th), (0, y, th * 1.3), (-w * 0.55, y, th),
                         (-w, y, 0), (-w * 0.55, y, -th), (0, y, -th * 1.3), (w * 0.55, y, -th)])
        g.add_loft(secs, (196, 224, 246), b, region=R["steel"])
        # Glowing runes down the fuller
        for k in range(6):
            yy = 0.06 + k * 0.19
            g.add_sphere((0, yy, 0.035), 0.018, (90, 220, 255), b, region=R["gem_cyan"])
    elif key == "ashbringer":
        # Ashbringer: broad golden-hilted greatsword with cross emblem
        add_handle(-0.72, -0.2, 0.034)
        g.add_rounded_box((0, -0.15, 0), (0.62, 0.07, 0.09), 0.025, (248, 208, 104), b, region=R["gold"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.31, -0.15, 0), 0.045, (255, 220, 120), b, region=R["gem_fire"])
        g.add_sphere((0, -0.15, 0.05), 0.045, (255, 130, 40), b, region=R["gem_fire"])
        secs = []
        for i in range(28):
            t = i / 27
            y = -0.1 + t * 1.4
            w = 0.11 * (1.0 - t ** 5)
            th = 0.022 * (1.0 - 0.45 * t)
            secs.append([(w, y, 0), (w * 0.5, y, th), (-w * 0.5, y, th), (-w, y, 0),
                         (-w * 0.5, y, -th), (w * 0.5, y, -th)])
        g.add_loft(secs, (242, 238, 218), b, region=R["steel"])
        # Holy cross core along blade
        g.add_rounded_box((0, 0.26, 0.026), (0.026, 0.52, 0.012), 0.004, (255, 214, 96), b, region=R["gold"])
        g.add_rounded_box((0, 0.38, 0.026), (0.14, 0.026, 0.012), 0.004, (255, 214, 96), b, region=R["gold"])
    elif key == "gorehowl_weapon":
        # Gorehowl: massive crescent battleaxe with skull & crimson edge
        add_handle(-0.88, 0.95, 0.035, "wood", (110, 62, 30))
        # Crescent blade outline in XY extruded along Z
        blade_pts = [(-0.06, 0.56), (0.28, 0.7), (0.62, 0.62), (0.46, 0.42), (0.66, 0.18),
                     (0.38, 0.06), (0.1, 0.18), (-0.06, 0.26)]
        g.add_extruded(blade_pts, 0.022, 0.01, (168, 178, 192), b, region=R["dark_steel"],
                       transform=mat_translate_fn(0.05, 0.0, 0.0))
        # Back spike
        g.add_extruded([(-0.05, 0.56), (-0.42, 0.5), (-0.36, 0.38), (-0.05, 0.3)], 0.02, 0.01,
                       (168, 178, 192), b, region=R["dark_steel"])
        # Skull riveted at neck
        g.add_sphere((0, 0.4, 0.045), 0.075, (232, 222, 194), b, region=R["steel"], scale=(1, 1.15, 0.8))
        for sx in (-1, 1):
            g.add_sphere((sx * 0.028, 0.41, 0.1), 0.018, (30, 18, 12), b, region=R["leather"])
    elif key == "doomhammer_weapon":
        # Doomhammer: giant blocky elemental warhammer with golden bands & lightning core
        add_handle(-0.85, 0.52, 0.038, "leather", (74, 46, 30))
        g.add_rounded_box((0, 0.72, 0), (0.64, 0.38, 0.36), 0.05, (128, 138, 154), b, region=R["dark_steel"])
        for sx in (-1, 1):
            g.add_rounded_box((sx * 0.33, 0.72, 0), (0.07, 0.42, 0.4), 0.02, (242, 198, 88), b, region=R["gold"])
        g.add_rounded_box((0, 0.72, 0.185), (0.18, 0.2, 0.03), 0.01, (110, 220, 255), b, region=R["gem_cyan"])
    elif key == "starfall_bow":
        # Celestial longbow: twin curved golden-emerald limbs + starlight string + arrow
        for sign in (-1, 1):
            pts, radii = [], []
            for i in range(24):
                t = i / 23
                yy = sign * (0.06 + t * 0.95)
                xx = -0.12 + 0.24 * math.sin(t * math.pi * 0.85)
                pts.append((xx, yy, 0))
                radii.append(0.028 * (1.0 - 0.65 * t) + 0.008)
            g.add_tube(pts, radii, 14, (110, 210, 130), b, region=R["gem_fel"])
        g.add_tube([(-0.05, -1.0, 0), (-0.12, 0, 0), (-0.05, 1.0, 0)], [0.004, 0.004, 0.004], 6, (255, 245, 180), b, region=R["gem_star"])
        # Grip
        g.add_revolve([(0, -0.12), (0.035, -0.12), (0.035, 0.12), (0, 0.12)], 16, (90, 54, 30), b, region=R["leather"])
        # Nocked starlight arrow along +X
        g.add_tube([(-0.45, 0, 0.04), (0.85, 0, 0.04)], [0.008, 0.008], 8, (255, 226, 120), b, region=R["gem_star"])
        g.add_extruded([(0.85, 0), (0.72, 0.06), (0.72, -0.06)], 0.008, 0.004, (190, 250, 255), b, region=R["gem_cyan"],
                       transform=mat_translate_fn(0, 0, 0.04))

    ident = {"Root": (0.0, 0.0, 0.0)}
    rm.add_clip("Idle", 2.0, 20, lambda t: {"Root": (0.03 * math.sin(math.pi * t), 0.06 * math.sin(math.pi * t), 0.02 * math.cos(math.pi * t))})
    rm.add_clip("Move", 1.0, 20, lambda t: ident.copy())
    rm.add_clip("Attack", 1.0, 20, lambda t: {"Root": (0.28 * math.sin(2 * math.pi * t), 0, 0.12 * math.sin(2 * math.pi * t))})
    rm.add_clip("Cast", 1.2, 20, lambda t: {"Root": (0, 0.45 * math.sin(2 * math.pi * t / 1.2), 0)})
    rm.add_clip("Dead", 1.0, 20, lambda t: ident.copy())
    return rm


def mat_translate_fn(x, y, z):
    from gltf_kit import mat_translate
    return mat_translate(x, y, z)


WEAPON_MODEL_DEFS = [
    # key, item_id, zh_name, seed_key
    ("thunderfury", "item.wow.thunderfury", "雷霆之怒·逐风者的祝福之剑", "thunderfury"),
    ("frostmourne_weapon", "item.wow.frostmourne_mythic", "霜之哀伤·统御之刃", "frostmourne_weapon"),
    ("ashbringer", "item.wow.corrupted_ashbringer", "堕落的灰烬使者", "ashbringer"),
    ("gorehowl_weapon", "item.class.gorehowl", "血吼战斧", "gorehowl_weapon"),
    ("doomhammer_weapon", "item.weapon.doomhammer", "毁灭之锤", "doomhammer_weapon"),
    ("starfall_bow", "item.equip.wildheart_bow", "群星坠落长弓", "starfall_bow"),
]


def generate_weapon_models():
    w_dir = ASSETS / "models" / "weapons"
    p_dir = ASSETS / "previews" / "weapons"
    w_dir.mkdir(parents=True, exist_ok=True)
    p_dir.mkdir(parents=True, exist_ok=True)
    meta = {}
    for key, item_id, name_zh, sk in WEAPON_MODEL_DEFS:
        rm = make_standalone_weapon(sk)
        glb_path = w_dir / f"{key}.glb"
        rm.save_glb(glb_path)
        mesh = LoadedGLB(glb_path)
        pos, nrm = mesh.pose("Idle", 0.0)
        arr = render_mesh(pos, mesh.col, mesh.idx.reshape(-1, 3), out_size=512, yaw=0.62, pitch=0.12,
                          bg=(18, 24, 38, 255), center_y=0.18, scale_px=512.0 / 2.95,
                          uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
        im = Image.fromarray(arr).convert("RGBA")
        im.save(p_dir / f"{key}_512.png")
        im.resize((256, 256), Image.Resampling.LANCZOS).save(p_dir / f"{key}.png")
        meta[key] = {
            "name_zh": name_zh,
            "model_kind": key,
            "glb": f"models/weapons/{key}.glb",
            "item_id": item_id,
            "vertices": len(rm.geo.pos),
            "triangles": len(rm.geo.indices) // 3,
            "animations": list(rm.clips.keys()),
            "preview": f"previews/weapons/{key}_512.png",
        }
        print(f"[OK] weapon {key}: {meta[key]['vertices']} verts, {meta[key]['triangles']} tris", flush=True)
    (w_dir / "equipment_weapon_meta.json").write_text(json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8")
    return meta


# ---------------------------------------------------------------------------
# Patch schemas (items, sets, strings, quartermaster shop) + missing item icon alias
# ---------------------------------------------------------------------------

def dump_compact_objects(data):
    lines = ["{", '  "strings": {']
    for locale in ("en-US", "zh-CN"):
        s_dict = data["strings"][locale]
        keys = list(s_dict.keys())
        lines.append(f'    "{locale}": {{')
        for i, k in enumerate(keys):
            comma = "," if i + 1 < len(keys) else ""
            lines.append(f'      {json.dumps(k, ensure_ascii=False)}: {json.dumps(s_dict[k], ensure_ascii=False)}{comma}')
        lines.append("    }" + ("," if locale != "zh-CN" else ""))
    lines.extend(["  },", '  "objects": ['])
    objs = data["objects"]
    for i, o in enumerate(objs):
        comma = "," if i + 1 < len(objs) else ""
        ro = "true" if o.get("readonly", True) else "false"
        lines.append("    {")
        lines.append(f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, "base_id": {json.dumps(o.get("base_id", ""))}, "readonly": {ro},')
        f_items = ", ".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in o["fields"].items())
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.extend(["  ]", "}"])
    return "\n".join(lines) + "\n"


def validate_schema(data, all_ids):
    schema = json.loads((ROOT / "schemas/object_schema.json").read_text(encoding="utf-8"))
    fields_by_kind = {k: {f["key"] for f in v} for k, v in schema["kinds"].items()}
    errs = []
    local_ids = {o["id"] for o in data["objects"]}
    for o in data["objects"]:
        kind = o["kind"]
        for k, v in o.get("fields", {}).items():
            if k not in fields_by_kind.get(kind, set()):
                errs.append(f"{o['id']}: unknown field {k} for kind {kind}")
            if k in ("apply_buff", "summon_proto", "prereq_talent", "use_buff", "set_id") and v:
                if v not in all_ids and v not in local_ids:
                    errs.append(f"{o['id']}: broken ref {k}={v}")
    return errs


def patch_schemas():
    cp_path = ROOT / "schemas" / "class_prototypes.json"
    cp = json.loads(cp_path.read_text(encoding="utf-8"))
    en, zh = cp["strings"]["en-US"], cp["strings"]["zh-CN"]

    all_ids = set()
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json", "schemas/wow_content_pack.json"):
        d = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        all_ids.update(o["id"] for o in d["objects"])
    for iid, *_ in NEW_ITEMS:
        all_ids.add(iid)
    for sid in SET_DEFS:
        all_ids.add(sid)

    objs = {o["id"]: o for o in cp["objects"]}

    # Sets
    for sid, (zh_name, en_name, bonus) in SET_DEFS.items():
        key = sid.split(".", 2)[2]
        nk = f"str.set.{key}"
        en[nk], zh[nk] = en_name, zh_name
        rec = {"id": sid, "kind": "set", "base_id": "", "readonly": True, "fields": {"name_key": nk, **bonus}}
        if sid in objs:
            objs[sid].update(rec)
        else:
            cp["objects"].append(rec)
            objs[sid] = rec

    # Items
    for iid, stem, zh_name, en_name, slot, style, ac, rarity, extra in NEW_ITEMS:
        key = iid.split(".", 2)[2]
        nk = f"str.item.{key}"
        en[nk], zh[nk] = en_name, zh_name
        fields = {
            "name_key": nk,
            "item_kind": "consumable" if slot == "none" else "equipment",
            "rarity": rarity,
            "item_level": 85 if rarity in ("legendary", "mythic") else (72 if rarity == "epic" else 60),
            "equip_slot": slot,
        }
        if slot not in ("none", "main_hand", "accessory", "neck", "ring1", "ring2", "shoulder"):
            fields["armor_class"] = ac
        if ac and ac != "none" and slot not in ("none", "accessory", "neck", "ring1", "ring2"):
            if slot not in ("main_hand", "off_hand"):
                fields["armor_type_grant"] = {"plate": "heavy", "mail": "medium", "leather": "light", "cloth": "light"}[ac]
        fields.update(extra)
        rec = {"id": iid, "kind": "item", "base_id": "", "readonly": True, "fields": fields}
        if iid in objs:
            objs[iid].update(rec)
        else:
            cp["objects"].append(rec)
            objs[iid] = rec

    # Add new equipment to the quartermaster's shop (defined in wow_content_pack.json)
    wc_path = ROOT / "schemas" / "wow_content_pack.json"
    wc = json.loads(wc_path.read_text(encoding="utf-8"))
    qm = next((o for o in wc["objects"] if o["id"] == "unit.npc.wow_quartermaster"), None)
    if qm is not None:
        cur = [s.strip() for s in qm["fields"].get("shop_items", "").split(",") if s.strip()]
        for iid, *_ in NEW_ITEMS:
            if iid not in cur:
                cur.append(iid)
        qm["fields"]["shop_items"] = ",".join(cur)
        wc_path.write_text(dump_compact_objects(wc), encoding="utf-8")

    errs = validate_schema(cp, all_ids)
    if errs:
        raise RuntimeError("Schema validation failed: " + "; ".join(errs))
    cp_path.write_text(json.dumps(cp, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Fix broken reward reference in MapPacker.cpp (item.wow.flask_titans -> item.wow.elixir_titans)
    mp = ROOT / "src" / "AssetPacker" / "src" / "MapPacker.cpp"
    txt = mp.read_text(encoding="utf-8")
    if "item.wow.flask_titans" in txt:
        mp.write_text(txt.replace("item.wow.flask_titans", "item.wow.elixir_titans"), encoding="utf-8")
        print("[OK] Fixed MapPacker.cpp reward item id item.wow.flask_titans -> item.wow.elixir_titans")

    print(f"[OK] class_prototypes.json patched ({len(cp['objects'])} objects, {len(NEW_ITEMS)} new items, {len(SET_DEFS)} new sets)")


if __name__ == "__main__":
    patch_schemas()
    ic = generate_icons()
    print(f"[OK] Generated {len(ic)} icon mappings (PNG files on disk)")
    generate_weapon_models()
