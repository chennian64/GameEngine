"""Per-character PBR material atlas generator (BaseColor + MetallicRoughness, 1024x1024, 4x4 grid of 256px patches).

glTF metallicRoughnessTexture convention: G = roughness, B = metallic (R unused = 255).
Since COLOR_0 multiplies baseColorFactor/Texture, callers using textured regions should pass white COLOR_0.
"""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from gltf_kit import UVRegion


def _noise(rng, h, w, cells_y, cells_x):
    grid = rng.random((cells_y, cells_x)).astype(np.float32)
    ys = np.linspace(0, cells_y, h, endpoint=False)
    xs = np.linspace(0, cells_x, w, endpoint=False)
    yi = np.floor(ys).astype(int)
    xi = np.floor(xs).astype(int)
    yf = (ys - yi)[:, None]
    xf = (xs - xi)[None, :]
    yf = yf * yf * (3 - 2 * yf)
    xf = xf * xf * (3 - 2 * xf)
    y1 = (yi + 1) % cells_y
    x1 = (xi + 1) % cells_x
    a = grid[yi[:, None], xi[None, :]] * (1 - xf) + grid[yi[:, None], x1[None, :]] * xf
    b = grid[y1[:, None], xi[None, :]] * (1 - xf) + grid[y1[:, None], x1[None, :]] * xf
    return a * (1 - yf) + b * yf


def _to_rgba(rgb_float, alpha=255):
    out = np.zeros(rgb_float.shape[:2] + (4,), np.uint8)
    out[..., :3] = np.clip(rgb_float, 0, 255).astype(np.uint8)
    out[..., 3] = alpha
    return out


class Atlas:
    """4x5 grid of 256x256 cells (1024x1280 atlas)."""

    def __init__(self, size=1024, rows=5, seed=1337):
        self.cell = size // 4
        self.cols = 4
        self.rows = rows
        self.w = size
        self.h = self.cell * rows
        self.albedo = np.zeros((self.h, self.w, 4), np.uint8)
        self.albedo[..., :3] = 180
        self.albedo[..., 3] = 255
        self.mr = np.zeros((self.h, self.w, 3), np.uint8)
        self.mr[..., 0] = 255
        self.mr[..., 1] = 200
        self.mr[..., 2] = 0
        self.rng = np.random.default_rng(seed)
        self.regions = {}
        self._next_cell = 0

    def add(self, name, fill_albedo, metallic=0.0, roughness=0.7, post=None):
        idx = self._next_cell
        self._next_cell += 1
        gx, gy = idx % self.cols, idx // self.cols
        cs = self.cell
        if isinstance(fill_albedo, np.ndarray) and fill_albedo.shape[:2] == (cs, cs):
            arr = fill_albedo.copy()
        else:
            arr = np.zeros((cs, cs, 4), np.uint8)
            arr[:] = np.asarray(fill_albedo, np.uint8)
            arr[..., 3] = 255
        if post is not None:
            im = Image.fromarray(arr)
            d = ImageDraw.Draw(im)
            post(im, d, cs)
            arr = np.asarray(im).copy()

        self.albedo[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs] = arr
        rough_arr = np.zeros((cs, cs), np.float32) + roughness
        metal_arr = np.zeros((cs, cs), np.float32) + metallic
        mr_block = np.zeros((cs, cs, 3), np.uint8)
        mr_block[..., 0] = 255
        mr_block[..., 1] = np.clip(rough_arr * 255, 0, 255).astype(np.uint8)
        mr_block[..., 2] = np.clip(metal_arr * 255, 0, 255).astype(np.uint8)
        self.mr[gy * cs:(gy + 1) * cs, gx * cs:(gx + 1) * cs] = mr_block

        pad_u = 2.0 / self.w
        pad_v = 2.0 / self.h
        u0 = gx / self.cols + pad_u
        v0 = gy / self.rows + pad_v
        u1 = (gx + 1) / self.cols - pad_u
        v1 = (gy + 1) / self.rows - pad_v
        self.regions[name] = UVRegion(u0, v0, u1, v1)
        return self.regions[name]

    def add_mr_grad(self, name, metallic, roughness, metallic_fn=None, rough_fn=None):
        # Replace MR cell after add if needed (utility not required by default)
        pass

    def build_images(self):
        return Image.fromarray(self.albedo), Image.fromarray(self.mr)


# ---------------------------------------------------------------------------
# Material pattern synthesizers (256x256)
# ---------------------------------------------------------------------------

def make_steel(cs=256, tint=(196, 204, 216), grime=0.12, rivets=True, brush_axis="x"):
    rng = np.random.default_rng(42)
    if brush_axis == "x":
        t = _noise(rng, cs, cs, 6, 160)
    else:
        t = _noise(rng, cs, cs, 160, 6)
    fine = rng.normal(0, 0.025, (cs, cs))
    yy, xx = np.mgrid[0:cs, 0:cs] / float(cs)
    edge_y, edge_x = np.mgrid[0:cs, 0:cs]
    ex = np.minimum(edge_x, cs - 1 - edge_x) / cs
    ey = np.minimum(edge_y, cs - 1 - edge_y) / cs
    ed = np.minimum(ex, ey)
    bevel = np.clip(ed / 0.085, 0, 1)
    # Subtle stylized Warcraft-like top-to-bottom vertical specular gradient + directional sheen
    v_grad = 1.07 - 0.14 * yy + 0.05 * np.sin((xx * 1.4 + yy * 0.7) * math.pi)
    base = np.array(tint, np.float32)[None, None, :] * (0.88 + 0.22 * t[..., None] + fine[..., None]) * v_grad[..., None]
    # Crisp recessed border seam + polished bright inner bevel highlight
    seam_dark = np.exp(-((ed - 0.032) ** 2) / 0.00008)
    seam_hi = np.exp(-((ed - 0.058) ** 2) / 0.00004)
    base *= (0.74 + 0.26 * bevel)[..., None]
    base *= (1.0 - 0.24 * seam_dark)[..., None]
    base += seam_hi[..., None] * 30.0
    mottle = _noise(rng, cs, cs, 5, 5)
    base *= (1.0 - grime * mottle)[..., None]
    arr = _to_rgba(base)

    im = Image.fromarray(arr)
    d = ImageDraw.Draw(im)
    if rivets:
        for cx in (int(cs * 0.065), int(cs * 0.935)):
            for cy in (int(cs * 0.065), int(cs * 0.935)):
                r = max(2, int(cs * 0.017))
                d.ellipse([cx - r, cy - r, cx + r, cy + r], fill=(142, 150, 164), outline=(58, 64, 76))
                d.ellipse([cx - r // 2, cy - r // 2, cx + r // 4, cy + r // 4], fill=(238, 242, 250))
    return np.asarray(im).copy()


def make_chainmail(cs=256, base_col=(128, 136, 148)):
    arr = np.zeros((cs, cs, 3), np.float32) + np.array(base_col, np.float32) * 0.58
    im = Image.fromarray(_to_rgba(arr))
    d = ImageDraw.Draw(im)
    step = cs // 16
    r = int(step * 0.62)
    bc = tuple(int(c * 0.82) for c in base_col)
    hi = tuple(min(255, int(c * 1.12)) for c in base_col)
    dk = tuple(int(c * 0.48) for c in base_col)
    for row in range(-1, 20):
        for col in range(-1, 18):
            cx = col * step + (step // 2 if row % 2 else 0)
            cy = row * int(step * 0.8)
            d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=dk, width=3)
            d.ellipse([cx - r + 2, cy - r + 2, cx + r - 2, cy + r - 2], outline=bc, width=3)
            d.arc([cx - r, cy - r, cx + r, cy + r], start=210, end=300, fill=hi, width=2)
    a = np.asarray(im).astype(np.float32)
    n = _noise(np.random.default_rng(7), cs, cs, 48, 48)
    a[..., :3] *= (0.92 + 0.16 * n[..., None])
    return np.clip(a, 0, 255).astype(np.uint8)


def make_gold(cs=256, tint=(242, 192, 78), pattern=True):
    rng = np.random.default_rng(11)
    t = _noise(rng, cs, cs, 8, 8)
    yy, xx = np.mgrid[0:cs, 0:cs] / cs
    sheen = (0.90 + 0.16 * np.sin((xx * 1.2 + yy * 0.9) * 6.28) + 0.10 * (t - 0.5)) * (1.05 - 0.10 * yy)
    col = np.array(tint, np.float32)[None, None, :] * sheen[..., None]
    arr = _to_rgba(col)
    if pattern:
        im = Image.fromarray(arr)
        d = ImageDraw.Draw(im)
        dark_gold = (int(tint[0] * 0.56), int(tint[1] * 0.50), int(tint[2] * 0.42))
        light_gold = (min(255, int(tint[0] * 1.12 + 24)), min(255, int(tint[1] * 1.12 + 22)), min(255, int(tint[2] * 1.15 + 32)))
        for k in range(4):
            cx = cs * (0.125 + 0.25 * k)
            cy = cs * 0.5
            r = cs * 0.08
            pts = [(cx, cy - r), (cx + r, cy), (cx, cy + r), (cx - r, cy), (cx, cy - r)]
            d.line(pts, fill=dark_gold, width=max(2, cs // 80))
            d.line([(x + 1.5, y + 1.5) for x, y in pts], fill=light_gold, width=1)
        d.line([(0, cs * 0.11), (cs, cs * 0.11)], fill=dark_gold, width=max(2, cs // 80))
        d.line([(0, cs * 0.14), (cs, cs * 0.14)], fill=light_gold, width=1)
        d.line([(0, cs * 0.89), (cs, cs * 0.89)], fill=dark_gold, width=max(2, cs // 80))
        d.line([(0, cs * 0.86), (cs, cs * 0.86)], fill=light_gold, width=1)
        arr = np.asarray(im).copy()
    return arr


def make_cloth(cs=256, base=(46, 104, 210), emblem=None, border_gold=(222, 182, 86)):
    rng = np.random.default_rng(23)
    weave = (_noise(rng, cs, cs, 96, 96) * 0.55 + rng.random((cs, cs)) * 0.45)
    yy, xx = np.mgrid[0:cs, 0:cs]
    u = xx / float(cs)
    v = yy / float(cs)
    twill = 0.94 + 0.06 * np.sin((xx + yy) * 1.15)
    # Richer stylized vertical drapery fold shading + gentle top-to-bottom depth
    folds = 0.88 + 0.12 * np.sin(u * math.pi * 8 + 0.4 * np.sin(v * math.pi * 2))
    v_depth = 1.05 - 0.14 * v
    shade = (0.88 + 0.22 * weave) * twill * folds * v_depth
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    arr = _to_rgba(col)
    im = Image.fromarray(arr)
    d = ImageDraw.Draw(im)
    bg = border_gold
    dk_bg = tuple(max(0, int(c * 0.55)) for c in bg)
    if emblem == "tabard" or emblem == "lion":
        d.rectangle([int(cs * 0.035), 0, int(cs * 0.085), cs], fill=bg, outline=dk_bg)
        d.rectangle([int(cs * 0.915), 0, int(cs * 0.965), cs], fill=bg, outline=dk_bg)
        d.rectangle([int(cs * 0.035), int(cs * 0.915), int(cs * 0.965), int(cs * 0.965)], fill=bg, outline=dk_bg)
        cx, cy = cs * 0.5, cs * 0.42
        if emblem == "lion":
            for i in range(8):
                a = i * math.pi / 4
                p0 = (cx + math.cos(a - 0.14) * cs * 0.08, cy + math.sin(a - 0.14) * cs * 0.08)
                p1 = (cx + math.cos(a) * cs * 0.21, cy + math.sin(a) * cs * 0.21)
                p2 = (cx + math.cos(a + 0.14) * cs * 0.08, cy + math.sin(a + 0.14) * cs * 0.08)
                d.polygon([p0, p1, p2], fill=bg)
            d.polygon([(cx, cy - cs * 0.115), (cx + cs * 0.115, cy), (cx, cy + cs * 0.115), (cx - cs * 0.115, cy)],
                      fill=bg, outline=(120, 80, 20))
            d.ellipse([cx - cs * 0.042, cy - cs * 0.042, cx + cs * 0.042, cy + cs * 0.042], fill=tuple(min(255, c + 24) for c in bg))
    elif emblem == "holy_cross":
        cx, cy = cs * 0.5, cs * 0.44
        w = cs * 0.046
        d.rectangle([cx - w, cy - cs * 0.21, cx + w, cy + cs * 0.21], fill=bg, outline=(255, 238, 178))
        d.rectangle([cx - cs * 0.145, cy - w, cx + cs * 0.145, cy + w], fill=bg, outline=(255, 238, 178))
        d.ellipse([cx - cs * 0.175, cy - cs * 0.175, cx + cs * 0.175, cy + cs * 0.175], outline=bg, width=max(2, cs // 72))
    elif emblem == "sniper_trim":
        d.rectangle([int(cs * 0.465), 0, int(cs * 0.535), cs], fill=(86, 56, 30), outline=(44, 28, 16))
    return np.asarray(im).copy()


def make_leather(cs=256, base=(96, 64, 38)):
    rng = np.random.default_rng(31)
    pebble = _noise(rng, cs, cs, 42, 42)
    pores = _noise(rng, cs, cs, 120, 120)
    yy, xx = np.mgrid[0:cs, 0:cs] / float(cs)
    edge = np.minimum(np.minimum(xx, 1.0 - xx), np.minimum(yy, 1.0 - yy))
    burnish = 0.80 + 0.20 * np.clip(edge / 0.10, 0.0, 1.0)
    shade = (0.78 + 0.30 * pebble + 0.12 * (pores - 0.5)) * burnish
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    im = Image.fromarray(_to_rgba(col))
    d = ImageDraw.Draw(im)
    step = max(8, cs // 18)
    for y in range(step // 2, cs, step):
        d.line([(int(cs * 0.048), y), (int(cs * 0.070), y + step // 2)], fill=(196, 160, 108), width=max(1, cs // 128))
        d.line([(int(cs * 0.930), y), (int(cs * 0.952), y + step // 2)], fill=(196, 160, 108), width=max(1, cs // 128))
    return np.asarray(im).copy()


def make_skin(cs=256, base=(232, 186, 150), with_face=False, eye_col=(58, 96, 160), scar=False, mottle=0.055):
    rng = np.random.default_rng(53)
    t = _noise(rng, cs, cs, 10, 10)
    t2 = _noise(rng, cs, cs, 54, 54)
    col = np.array(base, np.float32)[None, None, :] * (1.0 - mottle + mottle * t[..., None] + 0.025 * (t2[..., None] - 0.5))
    if with_face:
        # Exact UV alignment with sculpted add_skull_head (crown at v=0, chin at v=1; front +Z at u=0.25):
        #   brow_v = 0.425, eye_v = 0.530, nose_tip_v = 0.655, mouth_v = 0.785
        yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / float(cs)
        u0 = 0.25
        # Soft painterly anatomical facial shading (warm blush + orbital/nose/lip/jaw AO)
        def gauss(u, v, su, sv):
            return np.exp(-(((xx - u) / su) ** 2 + ((yy - v) / sv) ** 2))

        # Forehead soft top light & temple shadow
        fore_hi = gauss(u0, 0.34, 0.085, 0.075)
        col += fore_hi[..., None] * np.array([14.0, 11.0, 9.0], np.float32)
        # Warm healthy cheek blush + cheekbone highlight (works for human & orc skin naturally)
        blush_tint = np.array([18.0, -4.0, -2.0], np.float32) if base[0] >= base[1] else np.array([6.0, 12.0, -4.0], np.float32)
        for sx in (-1.0, 1.0):
            cheek_blush = gauss(u0 + sx * 0.078, 0.625, 0.042, 0.052)
            col += cheek_blush[..., None] * blush_tint
            cheek_hi = gauss(u0 + sx * 0.068, 0.595, 0.028, 0.026)
            col += cheek_hi[..., None] * np.array([10.0, 8.0, 6.0], np.float32)
            # Soft orbital eye socket shadow & lower-lid crease
            orbit_ao = gauss(u0 + sx * 0.055, 0.515, 0.036, 0.038)
            col *= (1.0 - 0.16 * orbit_ao[..., None])
            # Temple & side-jaw contour shadow for 3D facial depth
            jaw_ao = gauss(u0 + sx * 0.125, 0.72, 0.045, 0.14)
            col *= (1.0 - 0.14 * jaw_ao[..., None])
        # Nose bridge highlight + sides-of-nose & under-nose AO
        nose_hi = gauss(u0, 0.585, 0.011, 0.062)
        col += nose_hi[..., None] * np.array([16.0, 13.0, 10.0], np.float32)
        nose_tip_hi = gauss(u0, 0.648, 0.014, 0.016)
        col += nose_tip_hi[..., None] * np.array([14.0, 10.0, 8.0], np.float32)
        under_nose = gauss(u0, 0.688, 0.024, 0.018)
        col *= (1.0 - 0.18 * under_nose[..., None])
        # Under-lower-lip mentolabial crease shadow & chin highlight
        under_lip = gauss(u0, 0.835, 0.030, 0.018)
        col *= (1.0 - 0.16 * under_lip[..., None])
        chin_hi = gauss(u0, 0.895, 0.032, 0.026)
        col += chin_hi[..., None] * np.array([10.0, 8.0, 6.0], np.float32)
        # Subtle lower-jaw underside neck AO
        neck_ao = np.clip((yy - 0.90) / 0.10, 0.0, 1.0)
        col *= (1.0 - 0.22 * neck_ao[..., None])

        arr = _to_rgba(col)
        im = Image.fromarray(arr)
        d = ImageDraw.Draw(im)
        cx = cs * u0
        ey = cs * 0.530
        brow_col = (
            max(22, int(base[0] * 0.34)),
            max(18, int(base[1] * 0.30)),
            max(14, int(base[2] * 0.26)),
        )
        lash_col = (
            max(16, int(base[0] * 0.18)),
            max(14, int(base[1] * 0.15)),
            max(12, int(base[2] * 0.14)),
        )
        iris_outer = tuple(max(0, int(c * 0.45)) for c in eye_col)
        iris_hi = tuple(min(255, int(c * 1.35 + 30)) for c in eye_col)

        for sx in (-1, 1):
            ex = cx + sx * cs * 0.052
            ew = cs * 0.0275
            eh = cs * 0.0155
            # Soft crease above upper eyelid
            d.arc([ex - ew * 1.15, ey - eh * 2.10, ex + ew * 1.15, ey + eh * 0.45],
                  start=200, end=340, fill=tuple(max(0, int(c * 0.72)) for c in base), width=max(1, cs // 140))
            # Almond sclera (warm off-white)
            sclera_pts = [
                (ex - ew, ey + eh * 0.08),
                (ex - ew * 0.45, ey - eh * 0.94),
                (ex + ew * 0.45, ey - eh * 0.90),
                (ex + ew, ey + eh * 0.06),
                (ex + ew * 0.42, ey + eh * 0.88),
                (ex - ew * 0.42, ey + eh * 0.88),
            ]
            d.polygon(sclera_pts, fill=(244, 240, 234))
            # Rich radial iris: dark limbal ring -> base iris -> luminous crescent -> pupil -> bright catchlight
            ir = cs * 0.0132
            d.ellipse([ex - ir, ey - ir, ex + ir, ey + ir], fill=iris_outer)
            ir2 = ir * 0.82
            d.ellipse([ex - ir2, ey - ir2, ex + ir2, ey + ir2], fill=eye_col)
            d.arc([ex - ir2 * 0.78, ey - ir2 * 0.78, ex + ir2 * 0.78, ey + ir2 * 0.78],
                  start=25, end=155, fill=iris_hi, width=max(1, cs // 120))
            pr = ir * 0.44
            d.ellipse([ex - pr, ey - pr, ex + pr, ey + pr], fill=(16, 18, 24))
            cr = max(1.2, cs * 0.0042)
            d.ellipse([ex - ir * 0.44 - cr, ey - ir * 0.38 - cr, ex - ir * 0.44 + cr, ey - ir * 0.38 + cr], fill=(255, 255, 255))
            # Upper lash line & subtle lower lid
            lash_pts = [
                (ex - ew * 1.06, ey + eh * 0.12),
                (ex - ew * 0.45, ey - eh * 0.98),
                (ex + ew * 0.45, ey - eh * 0.94),
                (ex + ew * 1.06, ey + eh * 0.08),
            ]
            d.line(lash_pts, fill=lash_col, width=max(2, int(cs * 0.0105)))
            d.line([(ex - ew * 0.78, ey + eh * 0.80), (ex, ey + eh * 0.94), (ex + ew * 0.78, ey + eh * 0.78)],
                   fill=tuple(max(0, int(c * 0.66)) for c in base), width=max(1, cs // 160))

            # Natural arched tapered eyebrow
            by = cs * 0.422
            b_in = (cx + sx * cs * 0.022, by + cs * 0.010)
            b_mid = (cx + sx * cs * 0.056, by - cs * 0.008)
            b_out = (cx + sx * cs * 0.086, by + cs * 0.008)
            bw = max(2, int(cs * 0.010))
            d.line([b_in, b_mid], fill=brow_col, width=bw)
            d.line([b_mid, b_out], fill=brow_col, width=max(1, int(bw * 0.65)))

        # Subtle nostril shadows at nose base
        ny = cs * 0.662
        nostril_col = tuple(max(0, int(c * 0.66)) for c in base)
        for sx in (-1, 1):
            nx = cx + sx * cs * 0.013
            d.ellipse([nx - cs * 0.0055, ny - cs * 0.0032, nx + cs * 0.0055, ny + cs * 0.0032], fill=nostril_col)

        # Natural shaded lips (cupid's bow upper lip + fuller warmer lower lip + corner shading)
        my = cs * 0.782
        mw = cs * 0.036
        if base[0] >= base[1]:
            lip_up = (int(base[0] * 0.68), int(base[1] * 0.46), int(base[2] * 0.44))
            lip_lo = (int(base[0] * 0.78), int(base[1] * 0.56), int(base[2] * 0.54))
            lip_mid = (int(base[0] * 0.44), int(base[1] * 0.27), int(base[2] * 0.26))
        else:
            lip_up = (int(base[0] * 0.62), int(base[1] * 0.58), int(base[2] * 0.50))
            lip_lo = (int(base[0] * 0.74), int(base[1] * 0.70), int(base[2] * 0.60))
            lip_mid = (int(base[0] * 0.36), int(base[1] * 0.34), int(base[2] * 0.28))
        # Upper lip bow
        d.polygon([
            (cx - mw, my + cs * 0.002),
            (cx - mw * 0.35, my - cs * 0.013),
            (cx, my - cs * 0.007),
            (cx + mw * 0.35, my - cs * 0.013),
            (cx + mw, my + cs * 0.002),
            (cx, my + cs * 0.004),
        ], fill=lip_up)
        # Lower lip cushion + soft highlight
        d.polygon([
            (cx - mw * 0.88, my + cs * 0.003),
            (cx + mw * 0.88, my + cs * 0.003),
            (cx + mw * 0.42, my + cs * 0.020),
            (cx - mw * 0.42, my + cs * 0.020),
        ], fill=lip_lo)
        d.line([(cx - mw * 0.32, my + cs * 0.011), (cx + mw * 0.32, my + cs * 0.011)],
               fill=tuple(min(255, int(c * 1.16)) for c in lip_lo), width=max(1, cs // 128))
        # Lip parting line
        d.line([(cx - mw, my + cs * 0.002), (cx - mw * 0.3, my + cs * 0.004), (cx, my + cs * 0.005),
                (cx + mw * 0.3, my + cs * 0.004), (cx + mw, my + cs * 0.002)],
               fill=lip_mid, width=max(1, int(cs * 0.006)))

        if scar:
            d.line([(cx - cs * 0.072, cs * 0.42), (cx - cs * 0.044, cs * 0.62)], fill=(176, 92, 82), width=max(2, cs // 90))
        return np.asarray(im).copy()
    return _to_rgba(col)


def make_wood(cs=256, base=(118, 76, 40), planks=4):
    rng = np.random.default_rng(67)
    yy, xx = np.mgrid[0:cs, 0:cs] / cs
    warp = _noise(rng, cs, cs, 6, 3) * 0.08
    grain = 0.5 + 0.5 * np.sin((xx + warp) * math.pi * 2 * 26)
    plank_id = np.floor(yy * planks)
    plank_tone = 0.86 + 0.28 * ((plank_id * 0.37) % 1.0)
    py = (yy * planks) % 1.0
    seam = (py < 0.04).astype(np.float32)
    shade = (0.80 + 0.28 * grain) * plank_tone * (1.0 - 0.55 * seam)
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    return _to_rgba(col)


def make_stone(cs=256, base=(150, 152, 158), rows=4, cols=2, mortar=0.035):
    rng = np.random.default_rng(79)
    yy, xx = np.mgrid[0:cs, 0:cs] / cs
    noise = _noise(rng, cs, cs, 24, 24) * 0.5 + _noise(rng, cs, cs, 8, 8) * 0.5
    row_f = yy * rows
    r_idx = np.floor(row_f)
    py = row_f - r_idx
    x_shift = (r_idx % 2) * 0.5 / cols
    col_f = (xx + x_shift) * cols
    px = col_f - np.floor(col_f)
    block_hash = np.mod(np.floor(col_f) * 7.13 + r_idx * 3.71, 1.0)
    dist_edge = np.minimum(np.minimum(px, 1 - px) * (1.0 / cols), np.minimum(py, 1 - py) * (1.0 / rows))
    m = np.clip(dist_edge / mortar, 0, 1)
    bevel = np.clip((dist_edge - mortar) / 0.035, 0, 1)
    # Edge highlight where bevel just starts (light catches upper-left bevel)
    hi = np.exp(-((py - 0.06) ** 2) / 0.0008) * 0.12 + np.exp(-((px - 0.03) ** 2) / 0.0004) * 0.08
    shade = (0.55 + 0.45 * m) * (0.86 + 0.26 * noise) * (0.86 + 0.26 * block_hash) + bevel * hi
    shade = np.where(m < 0.99, shade * 0.62, shade)
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    return _to_rgba(col)


def make_fur(cs=256, base=(72, 50, 32)):
    rng = np.random.default_rng(91)
    t1 = _noise(rng, cs, cs, 80, 18)
    t2 = _noise(rng, cs, cs, 140, 40)
    shade = 0.68 + 0.42 * t1 + 0.18 * t2
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    return _to_rgba(col)


def make_bone(cs=256, base=(228, 220, 198)):
    rng = np.random.default_rng(101)
    t = _noise(rng, cs, cs, 30, 6)
    col = np.array(base, np.float32)[None, None, :] * (0.86 + 0.2 * t[..., None])
    return _to_rgba(col)


def make_cape(cs=256, base=(150, 28, 28), border=(226, 186, 86)):
    rng = np.random.default_rng(117)
    yy, xx = np.mgrid[0:cs, 0:cs] / cs
    folds = 0.78 + 0.26 * (0.5 + 0.5 * np.sin(xx * math.pi * 12 + np.sin(yy * 3) * 0.5))
    weave = _noise(rng, cs, cs, 90, 90)
    col = np.array(base, np.float32)[None, None, :] * (folds * (0.94 + 0.12 * weave))[..., None]
    im = Image.fromarray(_to_rgba(col))
    d = ImageDraw.Draw(im)
    d.rectangle([int(cs * 0.04), 0, int(cs * 0.075), cs], fill=border)
    d.rectangle([int(cs * 0.925), 0, int(cs * 0.96), cs], fill=border)
    d.rectangle([0, int(cs * 0.92), cs, int(cs * 0.95)], fill=border)
    # Heraldic chevron at bottom hem
    d.polygon([(cs * 0.25, cs * 0.85), (cs * 0.5, cs * 0.73), (cs * 0.75, cs * 0.85), (cs * 0.5, cs * 0.79)], fill=border)
    return np.asarray(im).copy()


def fill_patches(atlas: Atlas, palette: dict):
    """Populate a standard named-region atlas for humanoid/knight characters.
    palette keys:
      steel, steel_dark, gold, cloth_base, cloth_emblem, leather_base, skin_base,
      cape_base, wood_base, eye_col, face, scar, chainmail_col
    """
    steel = palette.get("steel", (198, 206, 218))
    atlas.add("plate", make_steel(256, tint=steel, grime=0.1, rivets=True), metallic=0.86, roughness=0.32)
    atlas.add("plate_bright", make_steel(256, tint=tuple(min(255, int(c * 1.12)) for c in steel), grime=0.06), metallic=0.92, roughness=0.24)
    atlas.add("dark_metal", make_steel(256, tint=palette.get("dark_metal", (92, 98, 110)), grime=0.16), metallic=0.85, roughness=0.38)
    atlas.add("chainmail", make_chainmail(256, base_col=palette.get("chainmail_col", (128, 136, 148))), metallic=0.85, roughness=0.36)
    atlas.add("gold", make_gold(256, tint=palette.get("gold", (242, 192, 78))), metallic=0.95, roughness=0.24)
    atlas.add("cloth", make_cloth(256, base=palette.get("cloth_base", (46, 104, 210)), emblem=palette.get("cloth_emblem", "tabard")), metallic=0.0, roughness=0.84)
    atlas.add("plain_cloth", make_cloth(256, base=palette.get("cloth_base", (46, 104, 210)), emblem=None), metallic=0.0, roughness=0.85)
    atlas.add("leather", make_leather(256, base=palette.get("leather_base", (96, 64, 38))), metallic=0.0, roughness=0.62)
    atlas.add("dark_leather", make_leather(256, base=palette.get("dark_leather", (54, 38, 26))), metallic=0.0, roughness=0.66)
    atlas.add("skin", make_skin(256, base=palette.get("skin_base", (232, 186, 150))), metallic=0.0, roughness=0.52)
    atlas.add("face", make_skin(256, base=palette.get("skin_base", (232, 186, 150)), with_face=True,
                               eye_col=palette.get("eye_col", (58, 96, 160)), scar=palette.get("scar", False)),
              metallic=0.0, roughness=0.5)
    atlas.add("hair", make_fur(256, base=palette.get("hair_base", (110, 78, 44))), metallic=0.0, roughness=0.72)
    atlas.add("wood", make_wood(256, base=palette.get("wood_base", (118, 76, 40))), metallic=0.0, roughness=0.7)
    atlas.add("bone", make_bone(256, base=palette.get("bone_base", (228, 220, 198))), metallic=0.0, roughness=0.46)
    atlas.add("cape", make_cape(256, base=palette.get("cape_base", (150, 28, 28)), border=palette.get("cape_border", (226, 186, 86))),
              metallic=0.0, roughness=0.82)
    atlas.add("fur", make_fur(256, base=palette.get("fur_base", (64, 46, 32))), metallic=0.0, roughness=0.88)
    return atlas


def _star_pts(cx, cy, r_out, r_in, n):
    pts = []
    for i in range(n * 2):
        a = -math.pi / 2 + i * math.pi / n
        r = r_out if i % 2 == 0 else r_in
        pts.append((cx + math.cos(a) * r, cy + math.sin(a) * r))
    return pts


def make_shield_face(cs=256, base=(38, 98, 208), emblem="sun_lion", trim=(236, 192, 86)):
    """Dedicated heraldic shield face texture mapped 1:1 onto the convex shield outer shell."""
    yy, xx = np.mgrid[0:cs, 0:cs].astype(np.float32) / cs
    cx, cy = xx - 0.5, yy - 0.5
    rr = np.sqrt(cx * cx + cy * cy) * 2.0
    grain = 0.95 + 0.05 * np.cos(np.arctan2(cy, cx) * 2)
    col = np.array(base, np.float32)[None, None, :] * grain[..., None]
    im = Image.fromarray(_to_rgba(col))
    d = ImageDraw.Draw(im)
    tr = tuple(int(c) for c in trim)
    dk = tuple(int(c * 0.55) for c in tr)
    if emblem == "sun_lion":
        c = (cs * 0.5, cs * 0.46)
        for i in range(12):
            a = i * math.pi / 6
            r0, r1 = cs * 0.12, cs * 0.27
            w = 0.085
            pts = [(c[0] + math.cos(a - w) * r0, c[1] + math.sin(a - w) * r0),
                   (c[0] + math.cos(a) * r1, c[1] + math.sin(a) * r1),
                   (c[0] + math.cos(a + w) * r0, c[1] + math.sin(a + w) * r0)]
            d.polygon(pts, fill=tr)
        d.ellipse([c[0] - cs * 0.11, c[1] - cs * 0.11, c[0] + cs * 0.11, c[1] + cs * 0.11], fill=tr, outline=dk, width=3)
        d.polygon(_star_pts(c[0], c[1], cs * 0.088, cs * 0.038, 5), fill=base)
        # Lower chevron heraldic band
        d.polygon([(cs * 0.2, cs * 0.8), (cs * 0.5, cs * 0.69), (cs * 0.8, cs * 0.8),
                   (cs * 0.8, cs * 0.84), (cs * 0.5, cs * 0.73), (cs * 0.2, cs * 0.84)], fill=tr)
    elif emblem == "raven":
        wc = (228, 234, 242)
        c = (cs * 0.5, cs * 0.46)
        d.polygon([(c[0], c[1] - cs * 0.22), (c[0] - cs * 0.05, c[1] - cs * 0.1), (c[0] - cs * 0.3, c[1] - cs * 0.16),
                   (c[0] - cs * 0.22, c[1] + cs * 0.06), (c[0] - cs * 0.07, c[1] + cs * 0.04),
                   (c[0] - cs * 0.09, c[1] + cs * 0.2), (c[0], c[1] + cs * 0.14), (c[0] + cs * 0.09, c[1] + cs * 0.2),
                   (c[0] + cs * 0.07, c[1] + cs * 0.04), (c[0] + cs * 0.22, c[1] + cs * 0.06),
                   (c[0] + cs * 0.3, c[1] - cs * 0.16), (c[0] + cs * 0.05, c[1] - cs * 0.1)], fill=wc)
    elif emblem == "tribal":
        # Crude orc/ogre jagged painted ring + slash mark in ochre/bone
        paint = (214, 186, 120)
        d.polygon(_star_pts(cs * 0.5, cs * 0.46, cs * 0.24, cs * 0.12, 7), fill=paint)
        d.ellipse([cs * 0.42, cs * 0.38, cs * 0.58, cs * 0.54], fill=base)
    return np.asarray(im).copy()


def make_granite(cs=256, base=(136, 138, 142)):
    """Natural rough granite boulder texture without brick seams."""
    rng = np.random.default_rng(909)
    f1 = _noise(rng, cs, cs, 6, 6)
    f2 = _noise(rng, cs, cs, 22, 22)
    f3 = _noise(rng, cs, cs, 90, 90)
    speck = rng.random((cs, cs))
    # Dark/light mineral speckles
    mineral = np.where(speck > 0.92, 0.24, np.where(speck < 0.08, -0.2, 0.0))
    shade = 0.72 + 0.26 * f1 + 0.2 * f2 + 0.16 * (f3 - 0.5) + mineral
    col = np.array(base, np.float32)[None, None, :] * shade[..., None]
    # Subtle warm/cool mineral variation
    col[..., 0] *= 1.0 + 0.06 * (f1 - 0.5)
    col[..., 2] *= 1.0 + 0.08 * (f2 - 0.5)
    return _to_rgba(col)
