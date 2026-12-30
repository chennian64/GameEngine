"""Generate missing item icons, set emblems, ability icons and paperdoll slot watermarks.

Covers gaps found by auditing schemas against `assets/wce_hd_art.wmap`:
  - 191 WoW T2/T3/T4/T5 tier-set pieces + 14 `item.prog.*` progression items (205 item icons)
  - 36 missing `set.*` emblems drawn in the existing ui/icons/sets/<stem>.png style
  - 3 ability icons (creep.cleave, creep.piercing_shot, wow.hearthstone)
  - 1 UI ability icon hard-referenced by WowRtsCommandWindow.cpp (arcane_intellect.png)
  - 8 remaining paperdoll empty-socket watermarks (neck/ring/shoulder already exist)

Deterministic (fixed palettes, no hash()). Saves masters under assets/ and updates archive
registries (`art_catalog.ui`, `art_catalog.prototypes`, `ui/class_art_registry.json`).

Usage:
  python tools/artgen/generate_gap_icons.py          # generate + pack into wce_hd_art.wmap
  python tools/artgen/generate_gap_icons.py --preview # write preview contact sheets only
"""
from __future__ import annotations

import io
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

sys.path.insert(0, str(Path(__file__).resolve().parent))

from class_icon_motifs import (  # noqa: E402
    RARITY_COLORS,
    S,
    draw_bevel_frame,
    radial_bg,
    regular_poly,
    rgba_layer,
)
from generate_nonset_items import (  # noqa: E402
    draw_mace_or_wand,
    draw_pauldron_custom,
    draw_shield_icon,
    draw_staff_icon,
    draw_tome_icon,
    draw_trinket_icon,
    make_canvas,
)
from generate_equipment_and_icons import (  # noqa: E402
    draw_amulet,
    draw_gauntlets,
    draw_ring,
)
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
WMAP_PATH = ASSETS / "wce_hd_art.wmap"

# Set key -> (primary, trim, accent) distinct faction/tier palettes
SET_PALETTES = {
    # Classic T1/T2 archetypes still missing (judgement / netherwind / dreadnaught)
    "judgement": ((42, 68, 156), (238, 192, 72), (255, 236, 140)),
    "netherwind": ((66, 42, 128), (150, 210, 255), (200, 245, 255)),
    "dreadnaught": ((64, 72, 88), (218, 62, 58), (255, 150, 90)),
    # T3 Naxxramas sets
    "frostfire": ((36, 62, 108), (228, 186, 92), (96, 222, 255)),
    "faith": ((236, 228, 206), (232, 190, 78), (120, 210, 255)),
    "bonescythe": ((58, 50, 56), (204, 52, 54), (236, 224, 192)),
    "plagueheart": ((38, 46, 34), (136, 222, 76), (194, 255, 110)),
    "redemption": ((178, 52, 46), (248, 206, 92), (255, 242, 190)),
    "dreamwalker": ((44, 96, 66), (168, 232, 118), (116, 248, 210)),
    "earthshatterer": ((44, 78, 118), (104, 218, 248), (236, 178, 78)),
    "cryptstalker": ((56, 88, 96), (156, 236, 92), (230, 242, 220)),
    # T4 sets
    "aldor": ((44, 82, 174), (244, 206, 92), (126, 222, 255)),
    "avatar": ((232, 226, 212), (236, 194, 78), (170, 238, 255)),
    "warbringer": ((96, 104, 118), (236, 176, 68), (232, 68, 54)),
    "netherblade": ((34, 38, 56), (156, 84, 238), (96, 236, 190)),
    "voidheart": ((40, 24, 66), (132, 222, 88), (196, 120, 255)),
    "justicar": ((196, 164, 78), (248, 226, 138), (96, 184, 255)),
    "malorne": ((88, 62, 38), (128, 214, 92), (218, 244, 148)),
    "cyclone": ((52, 94, 132), (228, 206, 122), (128, 232, 255)),
    "beastlord": ((84, 58, 36), (206, 62, 48), (248, 206, 92)),
    # T2 sets
    "transcendence": ((218, 206, 232), (176, 108, 232), (255, 236, 168)),
    "wrath": ((52, 58, 72), (218, 58, 52), (255, 168, 86)),
    "stormrage": ((46, 86, 56), (228, 198, 96), (150, 248, 176)),
    "ten_storms": ((38, 68, 108), (96, 204, 248), (248, 228, 128)),
    # T5 / Sunwell & misc sets
    "tirisfal": ((88, 36, 38), (236, 192, 92), (168, 236, 255)),
    "incarnate": ((56, 32, 74), (212, 96, 236), (118, 236, 218)),
    "destroyer": ((118, 44, 34), (244, 184, 72), (255, 232, 168)),
    "deathmantle": ((38, 34, 44), (186, 64, 196), (236, 198, 92)),
    "corruptor": ((36, 52, 40), (126, 226, 92), (182, 108, 255)),
    "crystalforge": ((92, 128, 162), (176, 238, 255), (255, 226, 138)),
    "nordrassil": ((52, 96, 72), (196, 236, 136), (248, 214, 112)),
    "cataclysm": ((96, 48, 38), (238, 128, 52), (255, 216, 120)),
    "riftstalker": ((48, 36, 92), (108, 196, 248), (226, 152, 255)),
    "sunwell": ((188, 132, 32), (255, 226, 118), (255, 168, 52)),
    "wildheart": ((72, 112, 48), (176, 224, 96), (248, 222, 120)),
    "doomforge": ((52, 48, 54), (234, 92, 44), (255, 186, 78)),
}


def _load_font(size: int):
    for cand in ("C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/simhei.ttf"):
        if Path(cand).exists():
            return ImageFont.truetype(cand, size)
    return ImageFont.load_default()


def _draw_helm(d, armor_kind):
    cm, ct, ca = d._pal
    cd = tuple(int(v * 0.5) for v in cm)
    cx = S * 0.5
    if armor_kind == "cloth":
        # Pointed arcane hood + glowing rune gem + side drape
        d.polygon([(cx - S * 0.34, S * 0.88), (cx - S * 0.29, S * 0.34), (cx, S * 0.10),
                   (cx + S * 0.29, S * 0.34), (cx + S * 0.34, S * 0.88)], fill=cm, outline=cd, width=12)
        d.polygon([(cx - S * 0.20, S * 0.42), (cx + S * 0.20, S * 0.42), (cx + S * 0.16, S * 0.80),
                   (cx - S * 0.16, S * 0.80)], fill=(18, 20, 32))
        d.arc([cx - S * 0.28, S * 0.12, cx + S * 0.28, S * 0.56], 190, 350, fill=ct, width=14)
        d.polygon(regular_poly(cx, S * 0.28, S * 0.07, 6, math.pi / 6), fill=ca, outline=(255, 250, 230), width=4)
        # Side horns / crest wings for T-tier feel
        for sx in (-1, 1):
            d.polygon([(cx + sx * S * 0.28, S * 0.38), (cx + sx * S * 0.42, S * 0.16),
                       (cx + sx * S * 0.34, S * 0.48)], fill=ct, outline=cd, width=6)
    elif armor_kind == "leather":
        d.polygon([(cx - S * 0.31, S * 0.86), (cx - S * 0.29, S * 0.32), (cx, S * 0.15),
                   (cx + S * 0.29, S * 0.32), (cx + S * 0.31, S * 0.86)], fill=cm, outline=cd, width=12)
        d.polygon([(cx - S * 0.23, S * 0.44), (cx + S * 0.23, S * 0.44), (cx + S * 0.20, S * 0.74),
                   (cx - S * 0.20, S * 0.74)], fill=(24, 18, 20))
        d.line([(cx - S * 0.27, S * 0.39), (cx + S * 0.27, S * 0.39)], fill=ct, width=14)
        for sx in (-1, 1):
            d.ellipse([cx + sx * S * 0.13 - S * 0.045, S * 0.52 - S * 0.04,
                       cx + sx * S * 0.13 + S * 0.045, S * 0.52 + S * 0.04], fill=ca)
            # Fanged mask tusks
            d.polygon([(cx + sx * S * 0.18, S * 0.68), (cx + sx * S * 0.10, S * 0.86),
                       (cx + sx * S * 0.22, S * 0.74)], fill=(240, 234, 214), outline=cd, width=4)
    else:
        # Plate / Mail helm with horns, T-visor and crest
        d.rounded_rectangle([cx - S * 0.26, S * 0.20, cx + S * 0.26, S * 0.84], radius=48, fill=cm, outline=cd, width=12)
        d.polygon([(cx - S * 0.19, S * 0.40), (cx + S * 0.19, S * 0.40), (cx + S * 0.19, S * 0.48),
                   (cx + S * 0.04, S * 0.48), (cx + S * 0.04, S * 0.73), (cx - S * 0.04, S * 0.73),
                   (cx - S * 0.04, S * 0.48), (cx - S * 0.19, S * 0.48)], fill=(16, 18, 28))
        for sx in (-1, 1):
            d.polygon([(cx + sx * S * 0.24, S * 0.34), (cx + sx * S * 0.42, S * 0.10),
                       (cx + sx * S * 0.32, S * 0.40)], fill=ct, outline=cd, width=6)
        d.polygon([(cx - S * 0.05, S * 0.22), (cx, S * 0.08), (cx + S * 0.05, S * 0.22)],
                  fill=ca, outline=ct, width=4)


def _draw_hands(d):
    draw_gauntlets(d, S, d._pal[0], d._pal[1], d._pal[2])


def _draw_slot_item(d, slot, armor_kind, pal):
    d._pal = pal
    if slot == "head":
        _draw_helm(d, armor_kind)
    elif slot == "shoulder":
        draw_pauldron_custom(d, pal)
    elif slot == "chest":
        # More detailed breastplate / robe with layered shoulder trim & rune gem
        cm, ct, ca = pal
        cd = tuple(int(v * 0.5) for v in cm)
        cx = S * 0.5
        robe_long = (armor_kind == "cloth")
        yb = 0.92 if robe_long else 0.84
        for sx in (-1, 1):
            px = cx + sx * S * 0.28
            d.polygon([(px - S * 0.12, S * 0.28), (px + sx * S * 0.04, S * 0.12), (px + S * 0.13, S * 0.32)],
                      fill=ct, outline=cd, width=8)
        d.polygon([(cx - S * 0.24, S * 0.20), (cx + S * 0.24, S * 0.20), (cx + S * 0.31, S * 0.42),
                   (cx + (S * 0.28 if robe_long else S * 0.24), S * yb),
                   (cx - (S * 0.28 if robe_long else S * 0.24), S * yb), (cx - S * 0.31, S * 0.42)],
                  fill=cm, outline=cd, width=10)
        d.polygon([(cx - S * 0.10, S * 0.22), (cx + S * 0.10, S * 0.22), (cx + S * 0.06, S * yb),
                   (cx - S * 0.06, S * yb)], fill=ct)
        d.polygon(regular_poly(cx, S * 0.35, S * 0.075, 6, math.pi / 6), fill=ca, outline=(255, 250, 230), width=5)
        d.rectangle([cx - S * 0.24, S * 0.56, cx + S * 0.24, S * 0.63], fill=ct, outline=cd, width=4)
    elif slot == "hands":
        _draw_hands(d)
    elif slot == "legs":
        cm, ct, ca = pal
        cd = tuple(int(v * 0.5) for v in cm)
        for sx in (-1, 1):
            lx = S * 0.5 + sx * S * 0.135
            d.polygon([(lx - S * 0.12, S * 0.14), (lx + S * 0.12, S * 0.14),
                       (lx + S * 0.11, S * 0.86), (lx - S * 0.10, S * 0.86)], fill=cm, outline=cd, width=10)
            # Knee plate
            d.polygon(regular_poly(lx, S * 0.52, S * 0.11, 6, math.pi / 6), fill=ct, outline=cd, width=6)
            d.line([(lx - S * 0.08, S * 0.26), (lx + S * 0.08, S * 0.26)], fill=ct, width=10)
            d.line([(lx - S * 0.07, S * 0.80), (lx + S * 0.08, S * 0.80)], fill=ca, width=8)
        d.rectangle([S * 0.25, S * 0.11, S * 0.75, S * 0.18], fill=ct, outline=cd, width=6)
    elif slot == "feet":
        cm, ct, ca = pal
        cd = tuple(int(v * 0.5) for v in cm)
        for sx, ox in ((-1, 0.27), (1, 0.53)):
            d.polygon([(S * ox, S * 0.16), (S * (ox + 0.20), S * 0.16), (S * (ox + 0.22), S * 0.64),
                       (S * (ox + (0.28 if sx < 0 else 0.24)), S * 0.82),
                       (S * (ox - (0.04 if sx < 0 else -0.02)), S * 0.84)], fill=cm, outline=cd, width=10)
            d.line([(S * ox, S * 0.30), (S * (ox + 0.20), S * 0.30)], fill=ct, width=12)
            d.line([(S * ox, S * 0.68), (S * (ox + 0.21), S * 0.68)], fill=ct, width=10)
            d.polygon(regular_poly(S * (ox + 0.10), S * 0.48, S * 0.05, 6, math.pi / 6), fill=ca)
    elif slot == "ring":
        draw_ring(d, S, pal[0], pal[1], pal[2])
    elif slot == "neck":
        draw_amulet(d, S, pal[0], pal[1])
    elif slot == "sword":
        from generate_nonset_items import draw_sword
        draw_sword(d, pal, False, pal[2])
    else:
        draw_trinket_icon(d, pal)


# ---------------------------------------------------------------------------
# item.prog.* custom motifs
# ---------------------------------------------------------------------------

def draw_reins(d, pal):
    cm, ct, ca = pal
    cx = S * 0.5
    # Thick braided leather bridle + golden bit rings + hanging stirrups
    for off in (-14, 14):
        d.arc([S * 0.12 + off, S * 0.12 + off, S * 0.88 - off, S * 0.78 - off], 200, 340,
              fill=(64, 36, 20), width=44)
    d.arc([S * 0.13, S * 0.13, S * 0.87, S * 0.75], 200, 340, fill=cm, width=36)
    d.arc([S * 0.17, S * 0.17, S * 0.83, S * 0.71], 205, 335, fill=tuple(min(255, int(v * 1.3)) for v in cm), width=12)
    for sx in (-1, 1):
        bx = cx + sx * S * 0.31
        d.line([(bx, S * 0.60), (cx + sx * S * 0.24, S * 0.80)], fill=(64, 36, 20), width=40)
        d.line([(bx, S * 0.60), (cx + sx * S * 0.24, S * 0.80)], fill=cm, width=26)
        # Stirrup iron ring
        d.rounded_rectangle([cx + sx * S * 0.23 - S * 0.11, S * 0.66, cx + sx * S * 0.23 + S * 0.11, S * 0.90],
                            radius=28, outline=ct, width=20)
        # Bit boss gem
        d.ellipse([bx - S * 0.065, S * 0.50, bx + S * 0.065, S * 0.63], fill=ca, outline=ct, width=8)
    # Center medallion
    d.polygon(regular_poly(cx, S * 0.21, S * 0.10, 6, math.pi / 6), fill=ct, outline=(40, 26, 12), width=6)
    d.polygon(regular_poly(cx, S * 0.21, S * 0.055, 6, math.pi / 6), fill=ca)


def draw_rune_gem(d, pal):
    cm, ct, ca = pal
    cx, cy = S * 0.5, S * 0.52
    outer = regular_poly(cx, cy, S * 0.34, 6, math.pi / 6)
    inner = regular_poly(cx, cy, S * 0.27, 6, math.pi / 6)
    d.polygon(outer, fill=ct, outline=(20, 16, 28), width=10)
    d.polygon(inner, fill=cm, outline=(255, 250, 235), width=6)
    # Facet lines
    for i in range(6):
        a = math.pi / 6 + i * math.pi / 3
        d.line([(cx, cy), (cx + math.cos(a) * S * 0.26, cy + math.sin(a) * S * 0.26)], fill=ca, width=5)
    d.polygon(regular_poly(cx, cy, S * 0.13, 6, math.pi / 6), fill=ca)
    # Rune glyph etched in center
    d.line([(cx, cy - S * 0.08), (cx, cy + S * 0.08)], fill=(20, 12, 36), width=10)
    d.line([(cx - S * 0.06, cy - S * 0.03), (cx + S * 0.06, cy - S * 0.03)], fill=(20, 12, 36), width=8)


# ---------------------------------------------------------------------------
# Set emblems (matching existing ui/icons/sets/<stem>.png layout)
# ---------------------------------------------------------------------------

def draw_set_emblem(set_id: str, name_zh: str) -> Image.Image:
    stem = set_id.split(".")[-1]
    cm, ct, ca = SET_PALETTES.get(stem, ((74, 104, 158), (238, 194, 90), (130, 222, 255)))
    inner = tuple(min(255, int(v * 0.62 + 26)) for v in cm)
    canvas = radial_bg(inner, (14, 12, 18)).convert("RGBA")
    border = ct
    d = ImageDraw.Draw(canvas)
    cx, cy = S * 0.5, S * 0.45
    # Heraldic shield backdrop
    shield = [(cx - S * 0.25, S * 0.14), (cx + S * 0.25, S * 0.14), (cx + S * 0.24, S * 0.48),
              (cx, S * 0.68), (cx - S * 0.24, S * 0.48)]
    d.polygon(shield, fill=cm, outline=border, width=12)
    d.polygon(regular_poly(cx, S * 0.34, S * 0.09, 6, math.pi / 6), fill=ca, outline=(255, 248, 220), width=5)
    # Four crossed motifs per set (helmet / sword / axe / crest)
    motif = sum(ord(c) for c in stem) % 4
    if motif == 0:
        for sx in (-1, 1):
            d.line([(cx + sx * S * 0.20, S * 0.58), (cx - sx * S * 0.17, S * 0.16)],
                   fill=(228, 234, 244), width=18)
            d.line([(cx - sx * S * 0.11, S * 0.26), (cx - sx * S * 0.22, S * 0.20)], fill=border, width=12)
    elif motif == 1:
        for sx in (-1, 1):
            d.polygon([(cx + sx * S * 0.18, S * 0.12), (cx + sx * S * 0.26, S * 0.18),
                       (cx - sx * S * 0.14, S * 0.62), (cx - sx * S * 0.22, S * 0.56)],
                      fill=(218, 226, 238), outline=border, width=5)
    elif motif == 2:
        # Star / crest ring
        pts = []
        for i in range(10):
            r = S * (0.20 if i % 2 == 0 else 0.09)
            a = -math.pi / 2 + i * math.pi / 5
            pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
        d.polygon(pts, fill=ca, outline=border)
        d.ellipse([cx - S * 0.25, cy - S * 0.25, cx + S * 0.25, cy + S * 0.25], outline=border, width=10)
    else:
        for sx in (-1, 1):
            d.polygon([(cx, S * 0.18), (cx + sx * S * 0.24, S * 0.14), (cx + sx * S * 0.16, S * 0.36),
                       (cx + sx * S * 0.22, S * 0.46), (cx, S * 0.54)], fill=border)
        d.polygon(regular_poly(cx, S * 0.36, S * 0.07, 6, math.pi / 6), fill=ca)
    # Bottom label band like existing set emblems
    d.rounded_rectangle([S * 0.04, S * 0.79, S * 0.96, S * 0.95], radius=18,
                        fill=(22, 16, 14, 235), outline=border, width=5)
    label = "2件套 + 4件套"
    font = _load_font(int(S * 0.056))
    tb = d.textbbox((0, 0), label, font=font)
    tw, th = tb[2] - tb[0], tb[3] - tb[1]
    d.text(((S - tw) / 2 - tb[0], S * 0.87 - th / 2 - tb[1]), label, font=font, fill=(*border, 255))
    return draw_bevel_frame(canvas, border, gem=border)


# ---------------------------------------------------------------------------
# Ability & UI icons
# ---------------------------------------------------------------------------

def _skill_canvas(inner, outer):
    border = tuple(min(255, int(c * 1.25 + 20)) for c in inner)
    return radial_bg(inner, outer).convert("RGBA"), border


def icon_cleave() -> Image.Image:
    im, border = _skill_canvas((168, 58, 36), (22, 12, 10))
    d = ImageDraw.Draw(im)
    # Wide golden-red crescent slash arc
    d.arc([S * 0.08, S * 0.06, S * 0.92, S * 0.88], 195, 340, fill=(255, 218, 120), width=54)
    d.arc([S * 0.14, S * 0.12, S * 0.86, S * 0.82], 200, 335, fill=(255, 250, 220), width=18)
    # Heavy cleaver axe head
    d.line([(S * 0.24, S * 0.88), (S * 0.68, S * 0.22)], fill=(96, 58, 32), width=30)
    d.polygon([(S * 0.62, S * 0.14), (S * 0.90, S * 0.22), (S * 0.84, S * 0.48), (S * 0.54, S * 0.34)],
              fill=(222, 228, 240), outline=(248, 196, 96), width=8)
    return draw_bevel_frame(im, border, gem=border)


def icon_piercing_shot() -> Image.Image:
    im, border = _skill_canvas((38, 118, 108), (10, 24, 24))
    d = ImageDraw.Draw(im)
    # Target ring + armor-piercing bolt skewering through a cracked plate
    cx, cy = S * 0.5, S * 0.5
    d.ellipse([S * 0.20, S * 0.20, S * 0.80, S * 0.80], outline=(120, 240, 210), width=20)
    d.ellipse([S * 0.33, S * 0.33, S * 0.67, S * 0.67], outline=(248, 212, 96), width=12)
    d.polygon([(cx - S * 0.12, cy - S * 0.12), (cx + S * 0.12, cy - S * 0.12),
               (cx + S * 0.10, cy + S * 0.14), (cx, cy + S * 0.22), (cx - S * 0.10, cy + S * 0.14)],
              fill=(150, 160, 176), outline=(230, 240, 250), width=5)
    d.line([(S * 0.18, S * 0.84), (S * 0.82, S * 0.16)], fill=(248, 224, 132), width=24)
    d.polygon([(S * 0.84, S * 0.14), (S * 0.68, S * 0.22), (S * 0.78, S * 0.32)], fill=(255, 255, 235))
    return draw_bevel_frame(im, border, gem=border)


def icon_arcane_intellect() -> Image.Image:
    im, border = _skill_canvas((54, 108, 206), (14, 20, 48))
    d = ImageDraw.Draw(im)
    cx, cy = S * 0.5, S * 0.48
    # Open glowing tome + arcane halo + rune brain/star
    d.ellipse([cx - S * 0.34, cy - S * 0.34, cx + S * 0.34, cy + S * 0.34], outline=(140, 224, 255), width=14)
    d.polygon([(S * 0.16, S * 0.50), (cx, S * 0.42), (cx, S * 0.82), (S * 0.16, S * 0.88)],
              fill=(236, 232, 214), outline=(248, 204, 92), width=8)
    d.polygon([(S * 0.84, S * 0.50), (cx, S * 0.42), (cx, S * 0.82), (S * 0.84, S * 0.88)],
              fill=(236, 232, 214), outline=(248, 204, 92), width=8)
    for k in range(3):
        yy = S * (0.56 + k * 0.09)
        d.line([(S * 0.22, yy), (cx - S * 0.05, yy - S * 0.03)], fill=(80, 110, 170), width=6)
        d.line([(cx + S * 0.05, yy - S * 0.03), (S * 0.78, yy)], fill=(80, 110, 170), width=6)
    # Floating star above book
    pts = []
    for i in range(8):
        r = S * (0.15 if i % 2 == 0 else 0.06)
        a = -math.pi / 2 + i * math.pi / 4
        pts.append((cx + math.cos(a) * r, S * 0.25 + math.sin(a) * r))
    d.polygon(pts, fill=(196, 246, 255), outline=(255, 255, 255))
    return draw_bevel_frame(im, border, gem=border)


def make_skill_variant(src_entries, rel_candidates, out_rel):
    for rel in rel_candidates:
        if rel in src_entries:
            return Image.open(io.BytesIO(src_entries[rel])).convert("RGBA")
    return None


# ---------------------------------------------------------------------------
# Empty-socket paperdoll watermarks (muted bronze line-art on transparent bg)
# ---------------------------------------------------------------------------

def draw_slot_watermark(slot_key: str) -> Image.Image:
    # Match existing slot_neck/ring/shoulder: dark transparent base + muted bronze outlines
    im = Image.new("RGBA", (S, S), (26, 22, 19, 210))
    d = ImageDraw.Draw(im)
    bronze = (128, 106, 62, 235)
    hi = (178, 150, 88, 255)
    cx = S * 0.5
    if slot_key == "head":
        d.arc([S * 0.22, S * 0.16, S * 0.78, S * 0.78], 180, 360, fill=bronze, width=28)
        d.line([(S * 0.22, S * 0.47), (S * 0.26, S * 0.78)], fill=bronze, width=28)
        d.line([(S * 0.78, S * 0.47), (S * 0.74, S * 0.78)], fill=bronze, width=28)
        d.arc([S * 0.28, S * 0.42, S * 0.72, S * 0.80], 10, 170, fill=hi, width=20)
    elif slot_key == "chest":
        pts = [(S * 0.28, S * 0.18), (S * 0.40, S * 0.14), (cx, S * 0.28), (S * 0.60, S * 0.14),
               (S * 0.72, S * 0.18), (S * 0.84, S * 0.34), (S * 0.72, S * 0.42), (S * 0.74, S * 0.86),
               (S * 0.26, S * 0.86), (S * 0.28, S * 0.42), (S * 0.16, S * 0.34)]
        d.polygon(pts, outline=bronze, width=26)
    elif slot_key == "legs":
        d.polygon([(S * 0.24, S * 0.14), (S * 0.76, S * 0.14), (S * 0.78, S * 0.86), (S * 0.56, S * 0.86),
                   (cx, S * 0.42), (S * 0.44, S * 0.86), (S * 0.22, S * 0.86)], outline=bronze, width=26)
    elif slot_key == "feet":
        for ox in (0.20, 0.52):
            d.polygon([(S * ox, S * 0.22), (S * (ox + 0.18), S * 0.22), (S * (ox + 0.20), S * 0.60),
                       (S * (ox + 0.26), S * 0.80), (S * (ox - 0.04), S * 0.80)], outline=bronze, width=22)
    elif slot_key == "hands":
        d.rounded_rectangle([S * 0.30, S * 0.34, S * 0.70, S * 0.76], radius=40, outline=bronze, width=26)
        d.rectangle([S * 0.26, S * 0.72, S * 0.74, S * 0.88], outline=hi, width=22)
        for k in range(4):
            fx = S * (0.34 + k * 0.10)
            d.line([(fx, S * 0.34), (fx, S * 0.16 + (k % 2) * S * 0.04)], fill=bronze, width=18)
    elif slot_key == "accessory":
        # Trinket amulet star + chain
        d.arc([S * 0.22, S * 0.08, S * 0.78, S * 0.54], 200, 340, fill=bronze, width=22)
        d.polygon(regular_poly(cx, S * 0.56, S * 0.24, 6, math.pi / 6), outline=hi, width=22)
        d.polygon(regular_poly(cx, S * 0.56, S * 0.12, 6, math.pi / 6), outline=bronze, width=16)
    elif slot_key == "main_hand":
        d.line([(S * 0.26, S * 0.86), (S * 0.70, S * 0.20)], fill=bronze, width=30)
        d.polygon([(S * 0.80, S * 0.12), (S * 0.76, S * 0.30), (S * 0.66, S * 0.28)], fill=hi)
        d.line([(S * 0.20, S * 0.64), (S * 0.38, S * 0.80)], fill=hi, width=24)
    elif slot_key == "off_hand":
        pts = [(S * 0.24, S * 0.18), (S * 0.76, S * 0.18), (S * 0.74, S * 0.58), (cx, S * 0.86), (S * 0.26, S * 0.58)]
        d.polygon(pts, outline=bronze, width=26)
        d.line([(cx, S * 0.24), (cx, S * 0.76)], fill=hi, width=18)
    return im


# ---------------------------------------------------------------------------
# Discovery + packing
# ---------------------------------------------------------------------------

SLOT_TO_ICON_KIND = {
    "head": "head", "shoulder": "shoulder", "chest": "chest", "hands": "hands",
    "legs": "legs", "feet": "feet", "ring": "ring", "neck": "neck",
    "accessory": "trinket", "trinket": "trinket", "main_hand": "sword", "off_hand": "shield",
}

RARITY_HEX = {
    "common": "#d6c8a0", "uncommon": "#40dc60", "rare": "#3088ff",
    "epic": "#b252ff", "legendary": "#ff8c1a", "mythic": "#ff4050",
}


def resolve_item_existing(iid, item_icons, epaths):
    if iid in item_icons and item_icons[iid] in epaths:
        return True
    stem = iid.split(".")[-1]
    for c in (f"ui/icons/wow_items/{stem}.png", f"ui/icons/class_items/{stem}.png",
              f"ui/icons/items/{stem}.png", f"ui/icons/hunter_items/{stem}.png"):
        if c in epaths:
            # A stem-named icon explicitly claimed by another item prototype (e.g. item.class.*
            # claiming class_items/bloodfang_chest.png while checking item.wow.bloodfang_chest)
            # must not suppress generating this item's own icon.
            owners = {k for k, v in item_icons.items() if v == c}
            if owners and iid not in owners:
                continue
            return True
    return False


def build_missing_icons(existing):
    epaths = set(existing)
    cat = json.loads(existing["manifest.json"].decode("utf-8"))["art_catalog"]
    ui = cat.setdefault("ui", {})

    item_icons = {}
    for k in ("icons_items", "icons_wow_items", "icons_hunter_items"):
        item_icons.update(ui.get(k, {}))
    creg = json.loads(existing["ui/class_art_registry.json"].decode("utf-8"))
    for itId, ij in creg.get("items", {}).items():
        item_icons[itId] = ij.get("icon", "")

    # Load schemas
    objs = []
    strings_zh = {}
    for fn in sorted((ROOT / "schemas").glob("*.json")):
        data = json.loads(fn.read_text(encoding="utf-8"))
        objs.extend(data.get("objects", []))
        strings_zh.update(data.get("strings", {}).get("zh-CN", {}))
    glyph_by_id = {o["id"]: o for o in objs if o.get("kind") == "glyph"}

    # Class-flavoured tome covers for newly generated glyph tomes.
    tome_class_pal = {
        "mage": ((56, 104, 196), (240, 202, 96), (132, 226, 255)),
        "warrior": ((156, 48, 44), (248, 202, 88), (255, 240, 180)),
        "priest": ((216, 206, 182), (244, 206, 108), (255, 248, 222)),
        "rogue": ((128, 104, 32), (246, 212, 96), (255, 246, 180)),
        "warlock": ((104, 56, 168), (236, 194, 96), (214, 150, 255)),
        "paladin": ((190, 118, 44), (250, 214, 112), (255, 236, 180)),
        "druid": ((52, 138, 68), (244, 210, 108), (150, 255, 160)),
        "shaman": ((34, 112, 168), (240, 206, 100), (128, 226, 255)),
        "hunter": ((86, 128, 48), (236, 206, 100), (186, 255, 140)),
    }
    minor_tome_pal = ((88, 92, 112), (228, 212, 160), (196, 226, 255))

    item_files = {}   # rel -> bytes (256px)
    disk_files = {}   # disk path -> Image
    catalog_items_updates = {}
    creg_items_updates = {}

    for o in objs:
        if o.get("kind") != "item" or resolve_item_existing(o["id"], item_icons, epaths):
            continue
        f = o["fields"]
        stem = o["id"].split(".")[-1]
        rel = f"ui/icons/wow_items/{stem}.png"
        rarity = f.get("rarity", "epic")
        border = RARITY_COLORS.get(rarity, (210, 200, 160))
        canvas = make_canvas(rarity)
        layer = rgba_layer()
        d = ImageDraw.Draw(layer)

        # Pick palette deterministically from set palette or progression defaults
        set_id = f.get("set_id") or ""
        skey = set_id.split(".")[-1]
        if skey in SET_PALETTES:
            pal3 = SET_PALETTES[skey]
        elif o["id"].startswith("item.prog.rune_"):
            gem_cols = {
                "ruby": (218, 52, 64), "sapphire": (48, 122, 238), "emerald": (48, 196, 96),
                "diamond": (196, 236, 255), "topaz": (238, 192, 52),
                "amethyst": (158, 92, 240), "onyx": (96, 100, 118),
                "flame_stone": (242, 108, 44), "sunstone": (255, 204, 72),
                "granite": (152, 132, 110), "lightstone": (255, 232, 160),
                "zephyr": (96, 222, 204), "moonstone": (168, 186, 255),
                "bloodstone": (178, 28, 50), "arcane_crystal": (122, 112, 255),
                "titanite": (112, 150, 184), "dawnstone": (255, 194, 128),
                "starfire": (255, 160, 228),
            }
            rune_key = stem[len("rune_"):] if stem.startswith("rune_") else stem
            c = gem_cols.get(rune_key, gem_cols.get(stem.split("_")[-1], (200, 200, 220)))
            pal3 = (c, tuple(min(255, int(v * 1.25)) for v in c), (255, 250, 230))
        elif "reins" in stem:
            pal3 = ((168, 96, 44), (240, 198, 92), (120, 236, 255)) if "armored" not in stem else \
                   (((52, 66, 86), (244, 202, 88), (120, 220, 255)) if "armored" in stem and "wolf" not in stem
                    else ((84, 112, 146), (210, 232, 248), (140, 236, 255)))
        else:
            pal3 = ((150, 122, 76), (238, 198, 98), (132, 224, 255))

        if "teaches_mount" in f:
            draw_reins(d, pal3)
        elif "socket_rune" in f:
            draw_rune_gem(d, pal3)
        elif "teaches_glyph" in f:
            tpal = ((64, 88, 156), (240, 202, 96), (132, 226, 255))
            g = glyph_by_id.get(f.get("teaches_glyph", ""), {})
            gf = g.get("fields", {})
            if gf.get("glyph_type") == "minor":
                tpal = minor_tome_pal
            else:
                tpal = tome_class_pal.get(gf.get("class_restriction", ""), tpal)
            if "execute" in stem:
                tpal = ((156, 48, 44), (248, 202, 88), (255, 240, 180))
            elif "vitality" in stem:
                tpal = ((52, 138, 68), (244, 210, 108), (150, 255, 160))
            draw_tome_icon(d, tpal)
        else:
            slot = f.get("equip_slot") or "trinket"
            kind = SLOT_TO_ICON_KIND.get(slot, "trinket")
            armor_kind = f.get("armor_class") or "plate"
            if kind in ("trinket", "sword"):
                # For unknown/rune blade: runesmith blade gets a glowing rune-etched sword
                if "rune" in stem and kind == "sword":
                    draw_sword_rune(d, pal3)
                else:
                    _draw_slot_item(d, kind, armor_kind, pal3)
            else:
                _draw_slot_item(d, kind, armor_kind, pal3)

        im = draw_bevel_frame(Image.alpha_composite(canvas, layer), border, gem=border)
        im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
        buf = io.BytesIO()
        im256.save(buf, format="PNG", optimize=True)
        item_files[rel] = buf.getvalue()
        disk_files[ASSETS / rel] = im
        catalog_items_updates[o["id"]] = rel
        creg_items_updates[o["id"]] = {
            "icon": rel, "icon_full": rel, "rarity": rarity,
            "rarity_border_hex": RARITY_HEX.get(rarity, "#d6c8a0"),
            "equip_slot": f.get("equip_slot", "none") or "none",
            "armor_class": f.get("armor_class", "") or "",
            "set_id": set_id, "name_key": f.get("name_key", ""),
            "name_zh": strings_zh.get(f.get("name_key", ""), o["id"]),
            "item_level": f.get("item_level", 1),
        }

    # Set emblems (only missing ones, so existing 12 keep their current art)
    set_files, set_catalog_updates = {}, {}
    for o in objs:
        if o.get("kind") != "set":
            continue
        stem = o["id"].split(".")[-1]
        rel = f"ui/icons/sets/{stem}.png"
        if rel in epaths:
            continue
        zh = strings_zh.get(o["fields"].get("name_key", ""), stem)
        im = draw_set_emblem(o["id"], zh)
        im256 = im.resize((256, 256), Image.Resampling.LANCZOS)
        buf = io.BytesIO()
        im256.save(buf, format="PNG", optimize=True)
        set_files[rel] = buf.getvalue()
        disk_files[ASSETS / rel] = im
        set_catalog_updates[o["id"]] = rel

    # Ability icons
    ab_files, ab_catalog_updates = {}, {}
    ability_specs = [
        ("ability.creep.cleave", icon_cleave(), "ui/icons/wow_skills/cleave.png"),
        ("ability.creep.piercing_shot", icon_piercing_shot(), "ui/icons/wow_skills/piercing_shot.png"),
    ]
    for aid, im, rel in ability_specs:
        buf = io.BytesIO()
        im.resize((256, 256), Image.Resampling.LANCZOS).save(buf, format="PNG", optimize=True)
        ab_files[rel] = buf.getvalue()
        disk_files[ASSETS / rel] = im
        ab_catalog_updates[aid] = rel
        ab_catalog_updates[aid] = rel

    # Arcane intellect + hearthstone fallback: hearthstone icon already exists at ui/icons/wow_items/hearthstone.png
    arcane_im = icon_arcane_intellect()
    buf = io.BytesIO()
    arcane_im.resize((256, 256), Image.Resampling.LANCZOS).save(buf, format="PNG", optimize=True)
    ab_files["ui/icons/class_skills/arcane_intellect.png"] = buf.getvalue()
    disk_files[ASSETS / "ui/icons/class_skills/arcane_intellect.png"] = arcane_im

    hs_rel = "ui/icons/wow_items/hearthstone.png"
    if hs_rel in epaths:
        ab_files[hs_rel] = existing[hs_rel]  # ensure in builder if touched; kept as-is below
        del ab_files[hs_rel]
        ab_catalog_updates["ability.wow.hearthstone"] = hs_rel

    # Slot watermarks
    slot_files, slot_catalog_updates = {}, {}
    for skey in ("head", "chest", "legs", "feet", "hands", "accessory", "main_hand", "off_hand"):
        rel = f"ui/icons/slots/slot_{skey}.png"
        im = draw_slot_watermark(skey)
        buf = io.BytesIO()
        im.save(buf, format="PNG", optimize=True)
        slot_files[rel] = buf.getvalue()
        disk_files[ASSETS / rel] = im
        slot_catalog_updates[f"slots/{skey}"] = rel

    return (item_files, set_files, ab_files, slot_files, disk_files,
            catalog_items_updates, creg_items_updates, set_catalog_updates,
            ab_catalog_updates, slot_catalog_updates)


def draw_sword_rune(d, pal):
    cm, ct, ca = pal
    # Large vertical rune blade centered on icon
    blade = [(S * 0.44, S * 0.06), (S * 0.56, S * 0.06), (S * 0.60, S * 0.58), (S * 0.50, S * 0.68), (S * 0.40, S * 0.58)]
    d.polygon(blade, fill=cm, outline=(30, 26, 40), width=10)
    d.polygon([(S * 0.48, S * 0.09), (S * 0.53, S * 0.09), (S * 0.53, S * 0.56), (S * 0.48, S * 0.58)], fill=(220, 230, 246))
    # Crossguard wings + grip + pommel
    d.polygon([(S * 0.22, S * 0.60), (S * 0.50, S * 0.52), (S * 0.78, S * 0.60),
               (S * 0.70, S * 0.69), (S * 0.50, S * 0.63), (S * 0.30, S * 0.69)], fill=ct, outline=(70, 44, 16), width=6)
    d.rectangle([S * 0.45, S * 0.62, S * 0.55, S * 0.85], fill=(76, 44, 28), outline=ct, width=6)
    d.polygon(regular_poly(S * 0.5, S * 0.87, S * 0.07, 6, math.pi / 6), fill=ct, outline=(70, 44, 16), width=4)
    # Glowing runes etched down the blade + guard gem
    for yy in (0.20, 0.30, 0.40):
        d.polygon(regular_poly(S * 0.5, S * yy, S * 0.032, 4, math.pi / 4), fill=ca)
    d.polygon(regular_poly(S * 0.5, S * 0.59, S * 0.045, 6, math.pi / 6), fill=ca, outline=(255, 255, 255), width=4)


def main():
    preview_only = "--preview" in sys.argv
    existing = read_wmap(WMAP_PATH, verify=False)
    (item_files, set_files, ab_files, slot_files, disk_files,
     cat_item_up, creg_item_up, set_cat_up, ab_cat_up, slot_cat_up) = build_missing_icons(existing)

    print(f"Generated: {len(item_files)} item icons, {len(set_files)} set icons, "
          f"{len(ab_files)} skill/UI icons, {len(slot_files)} slot watermarks")
    for p, im in disk_files.items():
        p.parent.mkdir(parents=True, exist_ok=True)
        im.save(p)

    # Preview contact sheets
    prev_dir = ROOT / "build" / "audit"
    prev_dir.mkdir(parents=True, exist_ok=True)
    for title, files, cols in (
        ("gap_items_preview.png", item_files, 12),
        ("gap_sets_slots_preview.png", {**set_files, **slot_files}, 9),
        ("gap_skills_preview.png", ab_files, 4),
    ):
        items = list(files.items())
        rows = (len(items) + cols - 1) // cols
        sheet = Image.new("RGBA", (cols * 112, max(1, rows) * 112), (28, 28, 34, 255))
        for i, (_, b) in enumerate(items):
            im = Image.open(io.BytesIO(b)).convert("RGBA").resize((104, 104))
            sheet.paste(im, ((i % cols) * 112 + 4, (i // cols) * 112 + 4), im)
        sheet.save(prev_dir / title)

    if preview_only:
        return 0

    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)
    for group in (item_files, set_files, ab_files, slot_files):
        for rel, data in group.items():
            builder.add_file(rel, data)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    ui = cat.setdefault("ui", {})
    for rel in ab_files:
        if "class_skills" in rel or "abilities/" in rel:
            ui["icons_class_skills"] = {k: v for k, v in ui.get("icons_class_skills", {}).items() if v != rel}

    icons_items = dict(ui.get("icons_items", {}))
    icons_items.update(cat_item_up)
    ui["icons_items"] = dict(sorted(icons_items.items()))

    # Map skills in icons_class_skills so abilityIconById_ picks them up
    icons_skills = dict(ui.get("icons_class_skills", {}))
    icons_skills.update(ab_cat_up)
    ui["icons_class_skills"] = dict(sorted(icons_skills.items()))

    icons_sets = dict(ui.get("icons_sets", {}))
    icons_sets.update(set_cat_up)
    ui["icons_sets"] = dict(sorted(icons_sets.items()))

    icons_misc = dict(ui.get("icons_misc", {}))
    icons_misc.update(slot_cat_up)
    ui["icons_misc"] = dict(sorted(icons_misc.items()))

    protos = cat.setdefault("prototypes", {})
    for iid, rel in cat_item_up.items():
        protos[iid] = dict(protos.get(iid, {}), icon=rel)
    for aid, rel in ab_cat_up.items():
        protos[aid] = dict(protos.get(aid, {}), icon=rel)
    for sid, rel in set_cat_up.items():
        protos[sid] = dict(protos.get(sid, {}), icon=rel)
    for fn in sorted((ROOT / "schemas").glob("*.json")):
        sdata = json.loads(fn.read_text(encoding="utf-8"))
        for so in sdata.get("objects", []):
            if so.get("kind") in ("glyph", "rune"):
                sicon = so.get("fields", {}).get("icon", "")
                if sicon:
                    protos[so["id"]] = dict(protos.get(so["id"], {}), icon=sicon)
    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    # Update class_art_registry.json (loaded by HdArtPack::parseClassArtRegistry for items)
    creg_bytes = existing["ui/class_art_registry.json"]
    creg = json.loads(creg_bytes.decode("utf-8"))
    creg_items = creg.setdefault("items", {})
    creg_items.update(creg_item_up)
    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file("ui/class_art_registry.json", creg_bytes)
    (ASSETS / "ui/class_art_registry.json").write_bytes(creg_bytes)

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(WMAP_PATH)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Sync on-disk asset_manifest.json (catalog with assets/ prefix + sha256 table)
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
