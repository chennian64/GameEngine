"""Procedural terrain textures, normal maps, FX flipbooks, UI icons, portraits and cursors."""
from __future__ import annotations

import math
import struct
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

from gltf_kit import hex_rgba

rng = np.random.default_rng(20261225)


def tile_noise(size, cells, seed_rng=rng):
    """Seamless tileable value noise via periodic bilinear interpolation of random lattice."""
    grid = seed_rng.random((cells, cells)).astype(np.float32)
    coords = np.linspace(0, cells, size, endpoint=False, dtype=np.float32)
    x0 = np.floor(coords).astype(int) % cells
    y0 = np.floor(coords).astype(int) % cells
    x1 = (x0 + 1) % cells
    y1 = (y0 + 1) % cells
    f = (coords - np.floor(coords)).astype(np.float32)
    fx = (f * f * (3 - 2 * f))[None, :]
    fy = (f * f * (3 - 2 * f))[:, None]
    top = grid[y0[:, None], x0[None, :]] * (1 - fx) + grid[y0[:, None], x1[None, :]] * fx
    bot = grid[y1[:, None], x0[None, :]] * (1 - fx) + grid[y1[:, None], x1[None, :]] * fx
    return top * (1 - fy) + bot * fy


def fbm(size, base_cells=4, octaves=5, seed_rng=rng):
    acc = np.zeros((size, size), np.float32)
    amp = 1.0
    total = 0.0
    cells = base_cells
    for _ in range(octaves):
        acc += amp * tile_noise(size, cells, seed_rng)
        total += amp
        amp *= 0.5
        cells = min(size, cells * 2)
    return acc / total


def normal_from_height(h, strength=3.0):
    dx = (np.roll(h, -1, axis=1) - np.roll(h, 1, axis=1)) * strength
    dy = (np.roll(h, -1, axis=0) - np.roll(h, 1, axis=0)) * strength
    nx, ny, nz = -dx, -dy, np.ones_like(h)
    ln = np.sqrt(nx * nx + ny * ny + nz * nz)
    n = np.stack([nx / ln * 0.5 + 0.5, ny / ln * 0.5 + 0.5, nz / ln * 0.5 + 0.5], axis=-1)
    return (n * 255).astype(np.uint8)


def color_ramp(t, stops):
    """stops = [(pos, (r,g,b)), ...]"""
    t = np.clip(t, stops[0][0], stops[-1][0])
    out = np.zeros(t.shape + (3,), np.float32)
    out[:] = stops[0][1]
    for i in range(len(stops) - 1):
        p0, c0 = stops[i]
        p1, c1 = stops[i + 1]
        m = (t >= p0) & (t <= p1 + (1e-6 if i == len(stops) - 2 else 0))
        u = np.clip((t[m] - p0) / max(1e-6, p1 - p0), 0, 1)[:, None]
        out[m] = np.array(c0) * (1 - u) + np.array(c1) * u
    return np.clip(out, 0, 255).astype(np.uint8)


def _cobble_height(size, cells, seed_rng):
    """Tileable cobblestone height: jittered cells with domed tops and recessed mortar."""
    grid = seed_rng.random((cells, cells, 2)).astype(np.float32)
    coords = np.linspace(0.0, cells, size, endpoint=False, dtype=np.float32)
    yy, xx = np.meshgrid(coords, coords, indexing="ij")
    cell = np.floor(xx).astype(int) % cells
    celly = np.floor(yy).astype(int) % cells
    best = np.full((size, size), 1e9, np.float32)
    for oy in (-1, 0, 1):
        for ox in (-1, 0, 1):
            ci = (cell + ox) % cells
            cj = (celly + oy) % cells
            cx = cell + ox + grid[cj, ci, 0]
            cy = celly + oy + grid[cj, ci, 1]
            d = np.sqrt((xx - cx) ** 2 + (yy - cy) ** 2)
            best = np.minimum(best, d)
    dome = np.clip(1.0 - best * 2.15, 0.0, 1.0)
    return np.clip(0.2 + 0.8 * np.sqrt(dome), 0.0, 1.0)


def save_terrain_set(out_dir: Path):
    """Procedural, seamlessly tileable PBR terrain set (512px albedo + normal per layer).

    Layers: grass / dirt / stone / snow splat channels, plus cliff & water extra textures.
    Every texture is generated from periodic noise so the terrain material tiles without seams.
    """
    out_dir.mkdir(parents=True, exist_ok=True)
    size = 512
    meta = {}
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32) / size

    def emit(key, height, stops, normal_strength=2.4, tint=None):
        rgb = color_ramp(np.clip(height, 0, 1), stops)
        if tint is not None:
            rgb = np.clip(rgb.astype(np.float32) * np.asarray(tint, np.float32), 0, 255).astype(np.uint8)
        Image.fromarray(rgb).save(out_dir / f"{key}.png")
        Image.fromarray(normal_from_height(height, normal_strength)).save(out_dir / f"{key}_normal.png")
        meta[key] = {"albedo": f"textures/terrain/{key}.png", "normal": f"textures/terrain/{key}_normal.png"}

    # 1. Grass (splat channel 0): clumped sods, dry patches and blade speckle
    h = (0.46 * fbm(size, 4, 6) + 0.26 * tile_noise(size, 20) + 0.16 * fbm(size, 48, 3)
         + 0.12 * tile_noise(size, 96))
    dry = np.clip((tile_noise(size, 8) - 0.55) * 3.0, 0.0, 1.0)
    blades = rng.random((size, size))
    h = np.clip(h * (1.0 - 0.18 * dry) + 0.08 * (blades > 0.9) - 0.06 * (blades < 0.1), 0, 1)
    emit("grass", h,
         [(0.18, (40, 72, 30)), (0.42, (62, 104, 42)), (0.62, (86, 132, 52)),
          (0.82, (112, 150, 62)), (1.0, (146, 168, 84))],
         normal_strength=2.0,
         tint=np.stack([1.0 + 0.1 * dry, 1.0 + 0.05 * dry, 1.0 - 0.12 * dry], axis=-1))

    # 2. Dirt (splat channel 1): compacted track with pebbles and wheel ruts
    h = 0.58 * fbm(size, 4, 6) + 0.24 * tile_noise(size, 28) + 0.18 * fbm(size, 56, 3)
    ruts = 0.055 * np.sin(2 * math.pi * (xx * 3.0 + (fbm(size, 4, 3) - 0.5) * 0.25))
    pebbles = np.clip((tile_noise(size, 80) - 0.74) * 4.0, 0.0, 1.0)
    h = np.clip(h * 0.82 + pebbles * 0.22 - ruts, 0, 1)
    emit("dirt", h,
         [(0.15, (66, 46, 30)), (0.42, (96, 68, 45)), (0.66, (124, 92, 62)),
          (0.86, (146, 114, 80)), (1.0, (172, 142, 104))],
         normal_strength=2.6)

    # 3. Stone (splat channel 2): weathered cut-stone paving slabs with beveled joints
    warp_x = (fbm(size, 4, 3) - 0.5) * 0.05
    warp_y = (fbm(size, 4, 3) - 0.5) * 0.05
    brick_row = np.floor((yy + warp_y) * 5.0)
    gx = ((xx + warp_x + (brick_row % 2) * 0.1) * 5.0) % 1.0
    gy = ((yy + warp_y) * 5.0) % 1.0
    mortar = np.minimum(np.minimum(gx, 1 - gx), np.minimum(gy, 1 - gy))
    slab = np.clip((mortar - 0.02) * 14.0, 0.0, 1.0)
    grain = fbm(size, 22, 5)
    chip = np.clip((tile_noise(size, 40) - 0.72) * 4.0, 0.0, 1.0)
    h = np.clip(slab ** 0.6 * (0.62 + 0.38 * grain) - 0.18 * chip, 0, 1)
    moss = np.clip((tile_noise(size, 5) - 0.68) * 3.0, 0.0, 1.0) * np.clip(1.0 - slab * 1.15, 0.0, 1.0)
    rgb = color_ramp(h, [(0.1, (62, 62, 64)), (0.35, (92, 90, 88)), (0.62, (118, 114, 108)),
                         (0.84, (138, 134, 126)), (1.0, (152, 148, 140))]).astype(np.float32)
    rgb = rgb * (0.92 + 0.08 * grain[..., None])
    rgb = rgb * (1.0 - 0.85 * moss[..., None]) + np.array([68, 96, 48], np.float32)[None, None, :] * (0.85 * moss[..., None])
    Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).save(out_dir / "stone.png")
    Image.fromarray(normal_from_height(h, 2.2)).save(out_dir / "stone_normal.png")
    meta["stone"] = {"albedo": "textures/terrain/stone.png", "normal": "textures/terrain/stone_normal.png"}

    # 4. Snow (splat channel 3): wind-drifted powder with icy crust flecks
    h = 0.62 * fbm(size, 3, 6) + 0.24 * tile_noise(size, 18) + 0.14 * fbm(size, 40, 3)
    drift = np.clip(0.5 + 0.5 * np.sin(2 * math.pi * (yy * 5.0 + fbm(size, 3, 3) * 1.2)), 0.0, 1.0)
    h = np.clip(h * 0.85 + drift * 0.15, 0, 1)
    sparkle = (rng.random((size, size)) > 0.988).astype(np.float32)
    crust = np.clip((tile_noise(size, 34) - 0.68) * 3.0, 0.0, 1.0)
    rgb = color_ramp(h, [(0.15, (176, 200, 224)), (0.45, (208, 224, 240)), (0.75, (236, 244, 252)),
                         (1.0, (252, 254, 255))]).astype(np.float32)
    rgb += sparkle[..., None] * 30.0 + crust[..., None] * np.array([8, 14, 22], np.float32)
    Image.fromarray(np.clip(rgb, 0, 255).astype(np.uint8)).save(out_dir / "snow.png")
    Image.fromarray(normal_from_height(h, 1.8)).save(out_dir / "snow_normal.png")
    meta["snow"] = {"albedo": "textures/terrain/snow.png", "normal": "textures/terrain/snow_normal.png"}

    # 5. Water (extra channel/terrain type): soft layered swells + caustic drift
    swell = 0.5 + 0.5 * np.sin(2 * math.pi * (xx * 3.0 + yy * 1.5) + fbm(size, 4, 3) * 7.0)
    swell2 = 0.5 + 0.5 * np.sin(2 * math.pi * (xx * 5.0 - yy * 4.0) + fbm(size, 6, 3) * 5.0)
    caustic = np.clip(1.0 - np.abs(tile_noise(size, 11) - 0.42) * 9.0, 0.0, 1.0)
    h = np.clip(0.42 * fbm(size, 4, 5) + 0.3 * swell + 0.2 * swell2 + 0.08 * caustic, 0, 1)
    emit("water", h,
         [(0.0, (16, 52, 92)), (0.32, (26, 88, 136)), (0.58, (46, 128, 178)),
          (0.8, (88, 172, 208)), (1.0, (156, 218, 240))],
         normal_strength=2.4)

    # 6. Cliff rock (steep cliff sides): stratified rock bands with rubble grain
    grain = fbm(size, 12, 5)
    strata = np.abs(np.sin(np.linspace(0, 7 * math.pi, size, dtype=np.float32)[:, None]
                           * 1.0 + fbm(size, 3, 3) * 5.0))
    strata = strata ** 0.75
    h = np.clip(0.62 * grain + 0.28 * strata + 0.1 * tile_noise(size, 40), 0, 1)
    emit("cliff", h,
         [(0.1, (54, 50, 46)), (0.34, (84, 78, 70)), (0.58, (112, 104, 94)),
          (0.8, (138, 130, 118)), (1.0, (164, 156, 144))],
         normal_strength=2.8)

    # Fog noise for soft fog-of-war sampling
    fx_out = out_dir.parent / "fx"
    fx_out.mkdir(parents=True, exist_ok=True)
    Image.fromarray((fbm(128, 4, 4) * 255).astype(np.uint8)).convert("RGBA").save(fx_out / "noise.png")
    return meta


def write_cursor(path: Path, pil_rgba: Image.Image, hotspot=(1, 1)):
    """Write a standard Windows .cur file (32bpp RGBA + AND mask)."""
    w, h = pil_rgba.size
    arr = np.array(pil_rgba.convert("RGBA"))
    # BMP bottom-up BGRA
    bgra = arr[::-1, :, [2, 1, 0, 3]].tobytes()
    row_bytes = ((w + 31) // 32) * 4
    and_mask = bytearray(row_bytes * h)
    for y in range(h):
        for x in range(w):
            if arr[y, x, 3] < 128:
                byte_idx = y * row_bytes + (x // 8)
                and_mask[byte_idx] |= 0x80 >> (x % 8)
    # BITMAPINFOHEADER (biHeight = 2*h for cursor)
    hdr = struct.pack("<IiiHHIIiiII", 40, w, h * 2, 1, 32, 0, len(bgra) + len(and_mask), 0, 0, 0, 0)
    img_data = hdr + bgra + bytes(and_mask)
    with open(path, "wb") as f:
        f.write(struct.pack("<HHH", 0, 2, 1))
        f.write(struct.pack("<BBBBHHII", w if w < 256 else 0, h if h < 256 else 0, 0, 0, 1, 32, len(img_data), 22))
        f.write(img_data)
    pil_rgba.save(str(path.with_suffix(".png")))


# ---------------------------------------------------------------------------
# Icon vector drawing helpers (supersampled 4x)
# ---------------------------------------------------------------------------

def _hex_pts(cx, cy, r, n=6, rot=0.0):
    return [(cx + math.cos(rot + i * 2 * math.pi / n) * r, cy + math.sin(rot + i * 2 * math.pi / n) * r) for i in range(n)]


def radial_gradient(size, inner, outer):
    yy, xx = np.mgrid[0:size, 0:size].astype(np.float32)
    d = np.sqrt((xx - size * 0.45) ** 2 + (yy - size * 0.4) ** 2) / (size * 0.75)
    t = np.clip(d, 0, 1)[:, :, None]
    rgb = np.array(inner) * (1 - t) + np.array(outer) * t
    alpha = np.full((size, size, 1), 255, np.float32)
    return Image.fromarray(np.concatenate([rgb, alpha], axis=2).astype(np.uint8))


def draw_frost_nova(d, S):
    cx, cy = S * 0.5, S * 0.52
    for r, col, w in ((S * 0.38, (120, 225, 255), S * 0.035), (S * 0.27, (210, 248, 255), S * 0.025)):
        d.ellipse([cx - r, cy - r, cx + r, cy + r], outline=col, width=max(1, int(w)))
    for i in range(8):
        a = i * math.pi / 4
        r0, r1 = S * 0.09, S * 0.39
        x0, y0 = cx + math.cos(a) * r0, cy + math.sin(a) * r0
        x1, y1 = cx + math.cos(a) * r1, cy + math.sin(a) * r1
        d.line([(x0, y0), (x1, y1)], fill=(225, 250, 255), width=int(S * 0.032))
        for side in (-0.5, 0.5):
            bx = cx + math.cos(a) * S * 0.27
            by = cy + math.sin(a) * S * 0.27
            ex = bx + math.cos(a + math.pi + side) * S * 0.11
            ey = by + math.sin(a + math.pi + side) * S * 0.11
            d.line([(bx, by), (ex, ey)], fill=(170, 238, 255), width=int(S * 0.02))
    d.polygon(_hex_pts(cx, cy, S * 0.11), fill=(255, 255, 255))


def draw_thunder(d, S):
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


def draw_war_drums(d, S):
    cx, cy = S * 0.5, S * 0.55
    for i, r in enumerate((0.44, 0.38)):
        d.arc([cx - S * r, cy - S * r, cx + S * r, cy + S * r], start=200, end=340, fill=(255, 195, 95), width=int(S * 0.03))
    # Drum body
    d.polygon([(S * 0.24, S * 0.4), (S * 0.76, S * 0.4), (S * 0.72, S * 0.8), (S * 0.28, S * 0.8)], fill=(168, 62, 42), outline=(90, 28, 18))
    d.ellipse([S * 0.23, S * 0.32, S * 0.77, S * 0.5], fill=(238, 208, 156), outline=(120, 78, 36), width=int(S * 0.02))
    for x in (0.3, 0.42, 0.58, 0.7):
        d.line([(S * x, S * 0.47), (S * (x - 0.02), S * 0.79)], fill=(245, 210, 130), width=int(S * 0.016))
    # Drumsticks
    d.line([(S * 0.2, S * 0.18), (S * 0.42, S * 0.4)], fill=(232, 196, 132), width=int(S * 0.035))
    d.line([(S * 0.8, S * 0.16), (S * 0.58, S * 0.39)], fill=(232, 196, 132), width=int(S * 0.035))


def draw_frost_slow(d, S):
    draw_frost_nova(d, S)
    # Downward chevron for slow
    d.polygon([(S * 0.28, S * 0.68), (S * 0.5, S * 0.88), (S * 0.72, S * 0.68), (S * 0.66, S * 0.62), (S * 0.5, S * 0.77), (S * 0.34, S * 0.62)], fill=(110, 210, 255))


def draw_unit_icon(d, S, kind):
    cx = S * 0.5
    steel = (176, 188, 204)
    dark = (64, 72, 88)
    if kind in ("footman", "hero"):
        body = (58, 130, 235) if kind == "footman" else (235, 160, 28)
        helm = steel if kind == "footman" else (245, 195, 65)
        # Shield
        d.polygon([(S * 0.14, S * 0.34), (S * 0.44, S * 0.3), (S * 0.44, S * 0.78), (S * 0.29, S * 0.9), (S * 0.14, S * 0.78)],
                  fill=body, outline=dark, width=int(S * 0.02))
        d.line([(S * 0.29, S * 0.4), (S * 0.29, S * 0.8)], fill=(240, 210, 110), width=int(S * 0.025))
        # Helmet
        d.pieslice([S * 0.36, S * 0.14, S * 0.84, S * 0.62], 180, 360, fill=helm, outline=dark, width=int(S * 0.02))
        d.rectangle([S * 0.36, S * 0.36, S * 0.84, S * 0.42], fill=helm, outline=dark)
        d.rectangle([S * 0.56, S * 0.28, S * 0.64, S * 0.44], fill=dark)
        # Sword / hammer
        d.polygon([(S * 0.76, S * 0.86), (S * 0.86, S * 0.8), (S * 0.92, S * 0.18), (S * 0.86, S * 0.1), (S * 0.8, S * 0.2)],
                  fill=(228, 236, 248), outline=dark)
        d.line([(S * 0.7, S * 0.74), (S * 0.92, S * 0.8)], fill=(225, 180, 50), width=int(S * 0.035))
        if kind == "hero":
            d.polygon([(S * 0.4, S * 0.2), (S * 0.44, S * 0.08), (S * 0.52, S * 0.17), (S * 0.6, S * 0.05), (S * 0.68, S * 0.17), (S * 0.78, S * 0.08), (S * 0.8, S * 0.2)],
                      fill=(255, 220, 90), outline=(140, 90, 10))
    elif kind == "archer":
        green = (52, 176, 82)
        # Hood
        d.polygon([(cx, S * 0.1), (S * 0.8, S * 0.45), (S * 0.72, S * 0.82), (S * 0.28, S * 0.82), (S * 0.2, S * 0.45)],
                  fill=green, outline=(20, 70, 32), width=int(S * 0.02))
        d.pieslice([S * 0.34, S * 0.26, S * 0.66, S * 0.62], 0, 360, fill=(235, 196, 158))
        d.polygon([(S * 0.33, S * 0.24), (S * 0.67, S * 0.24), (cx, S * 0.42)], fill=green)
        # Bow & arrow
        bbox = [S * 0.48, S * 0.08, S * 1.08, S * 0.92]
        d.arc(bbox, start=-75, end=75, fill=(142, 92, 42), width=int(S * 0.045))
        d.line([(S * 0.68, S * 0.14), (S * 0.68, S * 0.86)], fill=(238, 232, 210), width=int(S * 0.012))
        d.line([(S * 0.3, S * 0.54), (S * 0.9, S * 0.4)], fill=(215, 180, 120), width=int(S * 0.024))
        d.polygon([(S * 0.94, S * 0.39), (S * 0.83, S * 0.35), (S * 0.85, S * 0.45)], fill=steel)
    elif kind in ("tower", "frost_tower"):
        st = (110, 165, 210) if kind == "frost_tower" else (178, 180, 186)
        dk = (48, 66, 84) if kind == "frost_tower" else dark
        d.polygon([(S * 0.28, S * 0.9), (S * 0.34, S * 0.34), (S * 0.66, S * 0.34), (S * 0.72, S * 0.9)], fill=st, outline=dk, width=int(S * 0.02))
        d.rectangle([S * 0.24, S * 0.26, S * 0.76, S * 0.4], fill=st, outline=dk, width=int(S * 0.02))
        for x in (0.24, 0.44, 0.64):
            d.rectangle([S * x, S * 0.18, S * (x + 0.12), S * 0.28], fill=st, outline=dk)
        if kind == "frost_tower":
            d.polygon([(cx, S * 0.02), (S * 0.62, S * 0.3), (cx, S * 0.42), (S * 0.38, S * 0.3)], fill=(190, 245, 255), outline=(70, 170, 230))
        else:
            d.polygon([(S * 0.46, S * 0.9), (S * 0.46, S * 0.7), (cx, S * 0.62), (S * 0.54, S * 0.7), (S * 0.54, S * 0.9)], fill=(70, 44, 24))
        d.rectangle([S * 0.47, S * 0.46, S * 0.53, S * 0.58], fill=dk)
    elif kind == "ghoul":
        skin = (152, 176, 166)
        d.ellipse([S * 0.22, S * 0.2, S * 0.78, S * 0.78], fill=skin, outline=(38, 44, 42), width=int(S * 0.025))
        d.ellipse([S * 0.3, S * 0.4, S * 0.44, S * 0.54], fill=(240, 60, 40))
        d.ellipse([S * 0.56, S * 0.4, S * 0.7, S * 0.54], fill=(240, 60, 40))
        d.polygon([(S * 0.3, S * 0.66), (S * 0.7, S * 0.66), (S * 0.62, S * 0.82), (S * 0.38, S * 0.82)], fill=(40, 22, 26))
        for x in (0.36, 0.46, 0.56):
            d.polygon([(S * x, S * 0.66), (S * (x + 0.05), S * 0.76), (S * (x + 0.09), S * 0.66)], fill=(242, 236, 214))
        for sx in (-1, 1):
            x0 = cx + sx * S * 0.32
            d.line([(x0, S * 0.6), (x0 + sx * S * 0.18, S * 0.34)], fill=skin, width=int(S * 0.06))
    elif kind == "ogre":
        skin = (124, 168, 88)
        d.ellipse([S * 0.16, S * 0.2, S * 0.84, S * 0.84], fill=skin, outline=(38, 56, 24), width=int(S * 0.025))
        d.rectangle([S * 0.3, S * 0.34, S * 0.7, S * 0.42], fill=(52, 72, 34))
        for x in (0.35, 0.58):
            d.ellipse([S * x, S * 0.42, S * (x + 0.08), S * 0.5], fill=(255, 90, 30))
        for x in (0.24, 0.66):
            d.polygon([(S * x, S * 0.78), (S * (x + 0.05), S * 0.56), (S * (x + 0.1), S * 0.78)], fill=(246, 238, 210), outline=(120, 105, 80))


def draw_command_icon(d, S, key):
    white = (242, 246, 252)
    gold = (250, 200, 80)
    red = (240, 80, 70)
    green = (90, 220, 120)
    cyan = (90, 215, 255)
    w = int(S * 0.07)
    cx, cy = S * 0.5, S * 0.5
    if key == "move":
        d.polygon([(cx, S * 0.12), (S * 0.72, S * 0.42), (S * 0.56, S * 0.42), (S * 0.56, S * 0.85), (S * 0.44, S * 0.85), (S * 0.44, S * 0.42), (S * 0.28, S * 0.42)], fill=gold)
    elif key == "stop":
        d.polygon(_hex_pts(cx, cy, S * 0.36, 8, math.pi / 8), fill=red, outline=white, width=int(S * 0.025))
        d.rectangle([S * 0.36, S * 0.36, S * 0.64, S * 0.64], fill=white)
    elif key == "hold":
        d.polygon(_hex_pts(cx, cy, S * 0.38, 6, math.pi / 6), fill=(70, 90, 120), outline=cyan, width=int(S * 0.03))
        d.ellipse([S * 0.35, S * 0.35, S * 0.65, S * 0.65], outline=white, width=int(S * 0.035))
    elif key in ("attack", "attack_move"):
        d.line([(S * 0.22, S * 0.82), (S * 0.74, S * 0.3)], fill=white, width=int(S * 0.06))
        d.polygon([(S * 0.88, S * 0.12), (S * 0.68, S * 0.22), (S * 0.78, S * 0.32)], fill=red)
        d.line([(S * 0.14, S * 0.68), (S * 0.34, S * 0.88)], fill=gold, width=int(S * 0.06))
        if key == "attack_move":
            d.line([(S * 0.18, S * 0.24), (S * 0.44, S * 0.18)], fill=red, width=int(S * 0.05))
    elif key == "patrol":
        for yy, dir_ in ((0.36, 1), (0.64, -1)):
            if dir_ == 1:
                pts = [(0.18, yy - 0.08), (0.68, yy - 0.08), (0.68, yy - 0.16), (0.88, yy), (0.68, yy + 0.16), (0.68, yy + 0.08), (0.18, yy + 0.08)]
            else:
                pts = [(1 - x, y) for x, y in [(0.18, yy - 0.08), (0.68, yy - 0.08), (0.68, yy - 0.16), (0.88, yy), (0.68, yy + 0.16), (0.68, yy + 0.08), (0.18, yy + 0.08)]]
            d.polygon([(x * S, y * S) for x, y in pts], fill=gold)
    elif key == "select":
        d.polygon([(S * 0.26, S * 0.14), (S * 0.26, S * 0.78), (S * 0.44, S * 0.62), (S * 0.58, S * 0.88), (S * 0.7, S * 0.82), (S * 0.56, S * 0.56), (S * 0.8, S * 0.56)],
                  fill=white, outline=(30, 40, 55), width=int(S * 0.018))
    elif key in ("build", "delete"):
        d.rectangle([S * 0.3, S * 0.42, S * 0.74, S * 0.62], fill=(150, 100, 52), outline=(60, 36, 18))
        d.rectangle([S * 0.58, S * 0.2, S * 0.9, S * 0.48], fill=(180, 190, 205), outline=(50, 60, 75))
        d.line([(S * 0.3, S * 0.52), (S * 0.2, S * 0.86)], fill=(120, 76, 36), width=int(S * 0.06))
        if key == "delete":
            d.line([(S * 0.2, S * 0.2), (S * 0.8, S * 0.8)], fill=red, width=int(S * 0.1))
    elif key.startswith("splat_"):
        cols = {"splat_grass": ((90, 160, 65), (130, 195, 90)), "splat_dirt": ((130, 92, 58), (168, 126, 84)),
                "splat_stone": ((130, 134, 140), (178, 182, 188)), "splat_snow": ((215, 232, 248), (255, 255, 255))}
        c0, c1 = cols.get(key, ((90, 160, 65), (130, 195, 90)))
        d.ellipse([S * 0.14, S * 0.14, S * 0.86, S * 0.86], fill=c0, outline=white, width=int(S * 0.02))
        d.ellipse([S * 0.3, S * 0.28, S * 0.62, S * 0.6], fill=c1)
        d.ellipse([S * 0.56, S * 0.54, S * 0.74, S * 0.72], fill=c1)
    elif key.startswith("terrain_"):
        up = key == "terrain_raise"
        col = green if up else (255, 160, 70)
        d.polygon([(S * 0.12, S * 0.78), (S * 0.38, S * 0.5), (S * 0.56, S * 0.62), (S * 0.88, S * 0.78)], outline=(170, 150, 120), width=int(S * 0.05))
        y_tip, y_tail = (0.16, 0.58) if up else (0.58, 0.16)
        d.line([(cx, S * y_tail), (cx, S * y_tip)], fill=col, width=w)
        d.polygon([(cx, S * (y_tip - 0.08 if up else y_tip + 0.08)), (S * 0.34, S * y_tip), (S * 0.66, S * y_tip)], fill=col)
    elif key == "region":
        d.rectangle([S * 0.18, S * 0.22, S * 0.82, S * 0.78], outline=cyan, width=int(S * 0.04))
        for x in range(3, 16, 2):
            d.point([(S * x / 20, S * 0.5)])
        d.ellipse([S * 0.38, S * 0.4, S * 0.62, S * 0.6], fill=(cyan[0], cyan[1], cyan[2]))
    elif key == "trigger":
        d.polygon([(S * 0.56, S * 0.1), (S * 0.28, S * 0.52), (S * 0.48, S * 0.52), (S * 0.4, S * 0.9), (S * 0.72, S * 0.42), (S * 0.52, S * 0.42)], fill=gold, outline=white)
    else:
        d.ellipse([S * 0.2, S * 0.2, S * 0.8, S * 0.8], fill=gold)


def make_icon(kind_key, draw_fn, bg_inner, bg_outer, out_path: Path, border=(210, 190, 130)):
    S = 512
    img = radial_gradient(S, bg_inner, bg_outer).convert("RGBA")
    mask = Image.new("L", (S, S), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle([8, 8, S - 8, S - 8], radius=int(S * 0.16), fill=255)
    # Inner art layer
    art = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ad = ImageDraw.Draw(art)
    draw_fn(ad, S)
    img = Image.alpha_composite(img, art)
    # Bevel border
    bd = ImageDraw.Draw(img)
    bd.rounded_rectangle([10, 10, S - 10, S - 10], radius=int(S * 0.155), outline=border, width=int(S * 0.036))
    bd.rounded_rectangle([26, 26, S - 26, S - 26], radius=int(S * 0.13), outline=(30, 26, 20, 180), width=int(S * 0.012))
    img.putalpha(mask)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    img.resize((128, 128), Image.Resampling.LANCZOS).save(out_path)


# ---------------------------------------------------------------------------
# Flipbook FX sheets (4x4 frames of 256px = 1024x1024 RGBA)
# ---------------------------------------------------------------------------

def make_flipbook(name: str, fx_dir: Path, frame_size=256, cols=4, rows=4, fps=30):
    N = cols * rows
    seed = sum((i + 1) * ord(ch) for i, ch in enumerate(name))
    rng_local = np.random.default_rng(seed)
    dirs = np.stack([math.cos(i * math.pi / 10) for i in range(20)], axis=0)
    spark_ang = rng_local.uniform(0, 2 * math.pi, 36)
    spark_spd = rng_local.uniform(0.4, 1.0, 36)
    yy, xx = np.mgrid[0:frame_size, 0:frame_size].astype(np.float32) / (frame_size - 1)
    dx, dy = xx - 0.5, yy - 0.5
    rr = np.sqrt(dx * dx + dy * dy) * 2.0
    ang = np.arctan2(dy, dx)
    edge_fade = np.clip((0.96 - rr) / 0.20, 0.0, 1.0) ** 1.65
    turb_base = fbm(frame_size, base_cells=8, octaves=4, seed_rng=rng_local)

    sheet = Image.new("RGBA", (frame_size * cols, frame_size * rows), (0, 0, 0, 0))
    for f in range(N):
        u = f / (N - 1)  # 0..1 lifetime
        rgba = np.zeros((frame_size, frame_size, 4), np.float32)
        # Animated turbulent swirl field
        sh_x = int(u * 48) % frame_size
        sh_y = int(u * 32) % frame_size
        turb = np.roll(np.roll(turb_base, sh_x, axis=1), sh_y, axis=0)

        if name == "frost_nova":
            # Razor crystalline ice spikes + turbulent frost mist + expanding icy shockwave
            R = 0.14 + 0.68 * (u ** 0.60)
            band = np.exp(-((rr - R) ** 2) / (0.003 + 0.006 * (1 - u))) * (0.75 + 0.5 * turb)
            n_sp = 8
            a_c = (ang % (2 * math.pi / n_sp)) - math.pi / n_sp
            sp_h = (0.35 + 0.42 * (u ** 0.5)) * (0.75 + 0.25 * np.cos(ang * 4))
            sp_w = 0.095 * np.clip(1.0 - rr / np.maximum(0.15, sp_h), 0, 1)
            spikes = np.clip(1.0 - np.abs(a_c) / np.maximum(0.004, sp_w), 0, 1) * (rr < sp_h) * (rr > 0.05) * (1 - u * 0.7)
            mist = np.exp(-(rr ** 2) / (0.12 + 0.24 * u)) * turb * (1 - u) * 0.95
            core = np.exp(-(rr ** 2) / 0.03) * max(0.0, 1 - u * 2.5) * 1.4
            a = np.clip((band * 1.25 + spikes * 1.15 + mist + core) * (1 - u ** 1.6), 0, 1)
            rgba[..., 0] = 145 + 110 * np.clip(band + core + spikes * 0.6, 0, 1)
            rgba[..., 1] = 220 + 35 * np.clip(band + core, 0, 1)
            rgba[..., 2] = 255
            rgba[..., 3] = a * 255
        elif name == "thunder_clap":
            # Branching glowing lightning arcs + electric plasma shockwave + flash core
            R = 0.14 + 0.68 * (u ** 0.48)
            band = np.exp(-((rr - R) ** 2) / (0.003 + 0.005 * u)) * (0.7 + 0.6 * turb)
            bolts = np.zeros_like(rr)
            px_g, py_g = dx * 2.0, dy * 2.0
            for b in range(7):
                ba = b * (2 * math.pi / 7) + 0.2 * math.sin(u * 9 + b)
                pts = [(math.cos(ba + (0 if k in (0, 4) else math.sin(u * 29 + b * 5 + k * 7) * 0.26)) * (0.04 + k * 0.19),
                        math.sin(ba + (0 if k in (0, 4) else math.sin(u * 29 + b * 5 + k * 7) * 0.26)) * (0.04 + k * 0.19))
                       for k in range(5)]
                dmin = np.full_like(rr, 10.0)
                for k in range(4):
                    vx, vy = pts[k + 1][0] - pts[k][0], pts[k + 1][1] - pts[k][1]
                    t_s = np.clip(((px_g - pts[k][0]) * vx + (py_g - pts[k][1]) * vy) / (vx * vx + vy * vy + 1e-8), 0, 1)
                    dmin = np.minimum(dmin, np.hypot(px_g - (pts[k][0] + t_s * vx), py_g - (pts[k][1] + t_s * vy)))
                bolts += (np.exp(-dmin / 0.032) * 0.65 + np.exp(-dmin / 0.009) * 1.45) * (0.4 + 0.6 * abs(math.sin(u * 12 + b * 2)))
            core = np.exp(-(rr ** 2) / 0.05) * max(0.0, 1 - u * 2.4) * 1.8
            a = np.clip((band * 0.9 + bolts + core) * (1 - u * 0.85), 0, 1)
            rgba[..., 0] = np.clip(185 + 70 * np.clip(bolts + core, 0, 1), 0, 255)
            rgba[..., 1] = np.clip(225 + 30 * np.clip(bolts + core, 0, 1), 0, 255)
            rgba[..., 2] = 255
            rgba[..., 3] = a * 255
        elif name in ("war_drums", "war_drums_aura"):
            # Fiery pulsing war-rune sonic shockwaves + hot embers (non-empty frame 0!)
            a = np.zeros_like(rr)
            for k in range(3):
                uk = (0.12 + u * 1.25 - k * 0.24)
                if 0 < uk < 1:
                    R = 0.16 + 0.64 * uk
                    a += np.exp(-((rr - R) ** 2) / 0.0032) * (0.75 + 0.4 * np.cos(ang * 12 + u * 6)) * (1 - uk) * 1.25
            core = np.exp(-(rr ** 2) / 0.08) * (1 - u) * (0.65 + 0.5 * turb)
            a = np.clip(a + core, 0, 1)
            rgba[..., 0] = 255
            rgba[..., 1] = np.clip(125 + 120 * np.clip(a, 0, 1), 0, 255)
            rgba[..., 2] = np.clip(35 + 125 * core, 0, 255)
            rgba[..., 3] = a * 250
        elif name == "heal_burst":
            # Radiant spiraling emerald-gold healing light + soft cross flare + rising motes
            R = 0.16 + 0.58 * (u ** 0.65)
            ring = np.exp(-((rr - R) ** 2) / 0.0045) * (1 - u) * (0.75 + 0.45 * turb) * 1.25
            spiral = np.power(0.5 + 0.5 * np.sin(ang * 3 + rr * 7 - u * 10), 2.5) * np.exp(-(rr ** 2) / 0.22) * (1 - u) * 0.85
            cross = (np.exp(-(dx * dx) / 0.0008) * np.exp(-(dy * dy) / 0.032) +
                     np.exp(-(dy * dy) / 0.0008) * np.exp(-(dx * dx) / 0.032)) * max(0.0, 1.0 - abs(u - 0.25) * 1.8) * 1.2
            motes = np.zeros_like(rr)
            for ang_s, spd in zip(spark_ang[:22], spark_spd[:22]):
                sx = math.cos(ang_s + u * 1.5) * spd * 0.34 * (0.4 + 0.6 * u)
                sy = math.sin(ang_s + u * 1.5) * spd * 0.34 * (0.4 + 0.6 * u)
                motes += np.exp(-((dx - sx) ** 2 + (dy - sy) ** 2) / 0.0006) * (1 - u) * 1.35
            a = np.clip(ring + spiral + cross + motes, 0, 1)
            rgba[..., 0] = np.clip(115 + 140 * np.clip(cross + motes * 0.6, 0, 1), 0, 255)
            rgba[..., 1] = 255
            rgba[..., 2] = np.clip(125 + 130 * np.clip(cross + motes * 0.5, 0, 1), 0, 255)
            rgba[..., 3] = a * 255
        elif name in ("blood_hit", "death"):
            # Red impact sparks (blood_hit) or dark violet soul burst (death / eviscerate)
            a = np.zeros_like(rr)
            for ang_s, spd in zip(spark_ang, spark_spd):
                dist = u * 0.85 * spd
                sx, sy = math.cos(ang_s) * dist * 0.5, math.sin(ang_s) * dist * 0.5
                d2 = (dx - sx) ** 2 + (dy - sy) ** 2
                a += np.exp(-d2 / 0.0006) * (1 - u) * 1.3
            if name == "death":
                ring = np.exp(-((rr - (0.2 + 0.7 * u)) ** 2) / 0.006) * (1 - u)
                a = np.clip(a + ring, 0, 1)
                rgba[..., 0] = 165 + 70 * u
                rgba[..., 1] = 45 + 20 * (1 - u)
                rgba[..., 2] = 245
                rgba[..., 3] = a * 250
            else:
                a = np.clip(a, 0, 1)
                rgba[..., 0] = 240
                rgba[..., 1] = 60 + 80 * (1 - u)
                rgba[..., 2] = 45
                rgba[..., 3] = a * 255
        elif name == "fire_storm":
            # Swirling fire vortex + expanding ember ring + rising flame specks
            swirl = np.cos(ang * 4 + rr * 14 - u * 10) * np.exp(-(rr ** 2) / (0.08 + 0.25 * u))
            R = 0.2 + 0.75 * u
            ring = np.exp(-((rr - R) ** 2) / (0.005 + 0.012 * u)) * (1 - u * 0.7)
            embers = np.zeros_like(rr)
            for ang_s, spd in zip(spark_ang[:20], spark_spd[:20]):
                sx, sy = math.cos(ang_s + u * 3) * spd * 0.34, math.sin(ang_s + u * 3) * spd * 0.34 - u * 0.12
                embers += np.exp(-((dx - sx) ** 2 + (dy - sy) ** 2) / 0.0009) * (1 - u)
            a = np.clip(np.maximum(0, swirl) * 0.6 * (1 - u) + ring * 1.1 + embers * 0.8, 0, 1)
            rgba[..., 0] = 255
            rgba[..., 1] = 110 + 135 * np.clip(a, 0, 1)
            rgba[..., 2] = 25 + 60 * (1 - u)
            rgba[..., 3] = a * 255
        elif name == "shadow_bolt":
            # Violet shadow impact implosion + skull-dark energy spikes
            R = 0.75 * (1 - u * 0.75)
            core = np.exp(-(rr ** 2) / (0.015 + 0.05 * (1 - u)))
            spikes = np.power(np.abs(np.cos(ang * 5 - u * 3)), 24) * np.exp(-((rr - 0.25) ** 2) / 0.01) * (1 - u)
            ring = np.exp(-((rr - R) ** 2) / 0.003) * (1 - u)
            a = np.clip(core * 1.2 + spikes + ring, 0, 1) * (1 - 0.3 * u)
            rgba[..., 0] = 120 + 110 * core
            rgba[..., 1] = 35 + 50 * core
            rgba[..., 2] = 220 + 35 * core
            rgba[..., 3] = a * 250
        elif name == "blink":
            # Arcane rune circle teleport flash (blue-cyan hexagonal lattice)
            hex_rings = np.exp(-((rr - 0.68) ** 2) / 0.0015) + np.exp(-((rr - 0.46) ** 2) / 0.0012)
            hex_lines = np.power(np.abs(np.cos(ang * 6)), 90) * (rr < 0.68).astype(np.float32)
            flash = np.exp(-(rr ** 2) / 0.09) * max(0.0, 1.0 - u * 2.6)
            a = np.clip((hex_rings + hex_lines * 0.8) * math.sin(math.pi * min(1.0, u * 1.15)) + flash, 0, 1)
            rgba[..., 0] = 110 + 145 * flash
            rgba[..., 1] = 195 + 60 * flash
            rgba[..., 2] = 255
            rgba[..., 3] = a * 255
        elif name == "polymorph":
            # Arcane pink/lavender star sparkles swirling into sheep transform puff
            swirl_ang = ang + u * 6.0
            star = np.power(np.maximum(0.0, np.cos(swirl_ang * 5)), 6) * np.exp(-((rr - (0.25 + 0.35 * u)) ** 2) / 0.012)
            puff = np.exp(-(rr ** 2) / (0.06 + 0.18 * u)) * (1 - u ** 1.5)
            a = np.clip(puff * 0.85 + star * 0.8 * (1 - u), 0, 1)
            rgba[..., 0] = 235
            rgba[..., 1] = 165 + 80 * u
            rgba[..., 2] = 255
            rgba[..., 3] = a * 245
        elif name == "entangling_roots":
            # Nature emerald root ring + green spore motes rising from soil
            R = 0.25 + 0.5 * math.sin(math.pi * min(1.0, u * 1.2))
            root_ring = np.exp(-((rr - R) ** 2) / 0.008) * (0.6 + 0.4 * np.cos(ang * 12))
            motes = np.zeros_like(rr)
            for ang_s, spd in zip(spark_ang[:24], spark_spd[:24]):
                rad = 0.12 + 0.42 * spd
                sx, sy = math.cos(ang_s + u) * rad, math.sin(ang_s + u) * rad * 0.85
                motes += np.exp(-((dx - sx) ** 2 + (dy - sy) ** 2) / 0.0008) * (1 - u)
            a = np.clip(root_ring * (1 - u * 0.8) + motes * 0.9, 0, 1)
            rgba[..., 0] = 75 + 90 * motes
            rgba[..., 1] = 230
            rgba[..., 2] = 95 + 60 * motes
            rgba[..., 3] = a * 250
        elif name == "holy_light":
            # Descending pillar of golden-white holy light + expanding ground halo
            beam = np.exp(-(dx ** 2) / 0.006) * (1.0 - np.clip(np.abs(dy) * 1.9, 0, 1)) * max(0.0, 1.0 - u * 1.3)
            halo_R = 0.2 + 0.65 * u
            halo = np.exp(-((rr - halo_R) ** 2) / 0.004) * (1 - u)
            core = np.exp(-(rr ** 2) / 0.06) * max(0.0, 1.0 - u * 1.4)
            a = np.clip(beam + halo + core, 0, 1)
            rgba[..., 0] = 255
            rgba[..., 1] = 225 + 30 * core
            rgba[..., 2] = 130 + 125 * core
            rgba[..., 3] = a * 255
        else:
            # Generic golden sparkle burst (fallback EffectBurst)
            a = np.zeros_like(rr)
            for ang_s, spd in zip(spark_ang, spark_spd):
                dist = u * 0.9 * spd
                sx, sy = math.cos(ang_s) * dist * 0.5, math.sin(ang_s) * dist * 0.5
                d2 = (dx - sx) ** 2 + (dy - sy) ** 2
                a += np.exp(-d2 / 0.0008) * (1 - u)
            ring = np.exp(-((rr - (0.15 + u * 0.7)) ** 2) / 0.004) * (1 - u) * 0.8
            a = np.clip(a + ring, 0, 1)
            rgba[..., 0] = 255
            rgba[..., 1] = 215
            rgba[..., 2] = 110
            rgba[..., 3] = a * 255

        rgba[..., 3] *= edge_fade
        hot = np.power(np.clip((rgba[..., 3] / 255.0 - 0.68) / 0.32, 0.0, 1.0), 1.8)
        rgba[..., 0] = rgba[..., 0] * edge_fade + 80.0 * hot
        rgba[..., 1] = rgba[..., 1] * edge_fade + 75.0 * hot
        rgba[..., 2] = rgba[..., 2] * edge_fade + 65.0 * hot
        fr = Image.fromarray(np.clip(rgba, 0, 255).astype(np.uint8))
        c, r = f % cols, f // cols
        sheet.paste(fr, (c * frame_size, r * frame_size))
    rel = f"textures/fx/{name}_sheet.png"
    out = fx_dir / f"{name}_sheet.png"
    out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out)
    return {
        "sheet": rel,
        "frame_width": frame_size,
        "frame_height": frame_size,
        "cols": cols,
        "rows": rows,
        "frame_count": N,
        "fps": fps,
        "blend": "additive",
    }


def make_projectile_sprites(fx_dir: Path):
    # Arrow sprite pointing UP (-Y in texture space, rotate by velocity at runtime)
    S = 256
    img = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(img)
    # shaft
    d.rectangle([S * 0.47, S * 0.25, S * 0.53, S * 0.82], fill=(150, 98, 50, 255))
    # head
    d.polygon([(S * 0.5, S * 0.06), (S * 0.64, S * 0.28), (S * 0.5, S * 0.24), (S * 0.36, S * 0.28)], fill=(225, 234, 246, 255), outline=(70, 80, 96, 255))
    # fletching
    d.polygon([(S * 0.47, S * 0.68), (S * 0.3, S * 0.9), (S * 0.47, S * 0.86)], fill=(245, 245, 250, 255))
    d.polygon([(S * 0.53, S * 0.68), (S * 0.7, S * 0.9), (S * 0.53, S * 0.86)], fill=(245, 245, 250, 255))
    arrow_rel = "textures/fx/proj_arrow.png"
    img.resize((64, 64), Image.Resampling.LANCZOS).save(fx_dir / "proj_arrow.png")

    # Soft radial glow / frost bolt / fireball particle sprites
    yy, xx = np.mgrid[0:128, 0:128].astype(np.float32) / 127.0
    r = np.sqrt((xx - 0.5) ** 2 + (yy - 0.5) ** 2) * 2
    for name, col in (("glow", (255, 230, 150)), ("frost_bolt", (130, 225, 255)), ("fire_bolt", (255, 130, 40))):
        core = np.exp(-(r ** 2) / 0.12)
        halo = np.exp(-(r ** 2) / 0.45) * 0.5
        a = np.clip(core + halo, 0, 1) * (r < 1.0)
        out = np.zeros((128, 128, 4), np.uint8)
        for ch in range(3):
            out[..., ch] = np.clip(col[ch] * (0.55 + 0.45 * core) + 255 * 0.45 * core * core, 0, 255).astype(np.uint8)
        out[..., 3] = (a * 255).astype(np.uint8)
        Image.fromarray(out).save(fx_dir / f"{name}.png")

    # Selection circle (512 -> 256)
    S2 = 512
    sel = Image.new("RGBA", (S2, S2), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sel)
    sd.ellipse([24, 24, S2 - 24, S2 - 24], outline=(110, 255, 120, 235), width=12)
    sd.ellipse([40, 40, S2 - 40, S2 - 40], outline=(110, 255, 120, 90), width=5)
    for i in range(4):
        a = i * math.pi / 2
        cx, cy = S2 / 2, S2 / 2
        x0, y0 = cx + math.cos(a) * (S2 * 0.44), cy + math.sin(a) * (S2 * 0.44)
        sd.polygon(_hex_pts(x0, y0, 18, 4, math.pi / 4), fill=(110, 255, 120, 255))
    sel.resize((256, 256), Image.Resampling.LANCZOS).save(fx_dir / "selection_ring.png")
    return {"arrow": arrow_rel, "glow": "textures/fx/glow.png", "frost": "textures/fx/frost_bolt.png",
            "fire": "textures/fx/fire_bolt.png", "selection_ring": "textures/fx/selection_ring.png"}


def make_cursors(cursors_dir: Path):
    cursors_dir.mkdir(parents=True, exist_ok=True)
    out = {}

    def arrow_cursor(name, fill, outline, hotspot=(3, 2)):
        S = 256
        im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        d = ImageDraw.Draw(im)
        pts = [(20, 16), (20, 204), (74, 156), (112, 234), (146, 218), (108, 142), (176, 142)]
        d.polygon(pts, fill=fill, outline=outline)
        # outline width via line
        d.line(pts + [pts[0]], fill=outline, width=8, joint="curve")
        p = cursors_dir / f"{name}.cur"
        write_cursor(p, im.resize((32, 32), Image.Resampling.LANCZOS), hotspot)
        write_cursor(cursors_dir / f"{name}_64.cur", im.resize((64, 64), Image.Resampling.LANCZOS), (hotspot[0] * 2, hotspot[1] * 2))
        out[name] = {"cur": f"ui/cursors/{name}.cur", "png": f"ui/cursors/{name}.png", "hotspot": list(hotspot)}

    arrow_cursor("pointer", (248, 248, 252, 255), (28, 32, 42, 255))

    # Attack cursor: crosshair + blade red
    S = 256
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse([36, 36, 220, 220], outline=(255, 80, 60, 255), width=18)
    d.ellipse([86, 86, 170, 170], outline=(255, 190, 120, 255), width=8)
    for a in (0, math.pi / 2, math.pi, 3 * math.pi / 2):
        x0, y0 = 128 + math.cos(a) * 70, 128 + math.sin(a) * 70
        x1, y1 = 128 + math.cos(a) * 122, 128 + math.sin(a) * 122
        d.line([(x0, y0), (x1, y1)], fill=(255, 80, 60, 255), width=16)
    p = cursors_dir / "attack.cur"
    write_cursor(p, im.resize((32, 32), Image.Resampling.LANCZOS), (16, 16))
    out["attack"] = {"cur": "ui/cursors/attack.cur", "png": "ui/cursors/attack.png", "hotspot": [16, 16]}

    # Target / move cursor (cyan)
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.polygon([(128, 24), (210, 128), (128, 232), (46, 128)], fill=(60, 200, 255, 220), outline=(255, 255, 255, 255))
    p = cursors_dir / "move.cur"
    write_cursor(p, im.resize((32, 32), Image.Resampling.LANCZOS), (16, 16))
    out["move"] = {"cur": "ui/cursors/move.cur", "png": "ui/cursors/move.png", "hotspot": [16, 16]}

    # Forbidden
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.ellipse([28, 28, 228, 228], outline=(240, 60, 60, 255), width=22)
    d.line([(66, 66), (190, 190)], fill=(240, 60, 60, 255), width=22)
    write_cursor(cursors_dir / "forbidden.cur", im.resize((32, 32), Image.Resampling.LANCZOS), (16, 16))
    out["forbidden"] = {"cur": "ui/cursors/forbidden.cur", "png": "ui/cursors/forbidden.png", "hotspot": [16, 16]}

    # Hand / pan
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    d.rounded_rectangle([72, 110, 190, 220], radius=30, fill=(250, 240, 220, 255), outline=(40, 32, 24, 255), width=8)
    for i in range(4):
        x = 76 + i * 28
        d.rounded_rectangle([x, 56 - (6 if i in (1, 2) else 0), x + 24, 130], radius=10, fill=(250, 240, 220, 255), outline=(40, 32, 24, 255), width=6)
    write_cursor(cursors_dir / "hand.cur", im.resize((32, 32), Image.Resampling.LANCZOS), (14, 8))
    out["hand"] = {"cur": "ui/cursors/hand.cur", "png": "ui/cursors/hand.png", "hotspot": [14, 8]}
    return out


def make_all_icons(icons_dir: Path):
    unit_cols = {
        "footman": ((56, 96, 170), (22, 38, 78)),
        "archer": ((52, 128, 68), (18, 48, 26)),
        "tower": ((120, 112, 92), (48, 44, 36)),
        "hero": ((180, 124, 36), (64, 38, 10)),
        "ghoul": ((88, 58, 112), (32, 18, 46)),
        "ogre": ((96, 112, 48), (34, 42, 16)),
        "frost_tower": ((52, 128, 176), (16, 48, 76)),
    }
    for k, (c0, c1) in unit_cols.items():
        make_icon(k, lambda d, S, k=k: draw_unit_icon(d, S, k), c0, c1, icons_dir / "units" / f"{k}.png",
                  border=(130, 210, 255) if k == "frost_tower" else (214, 190, 126))

    ab = {
        "frost_nova": (draw_frost_nova, (34, 98, 150), (12, 34, 66)),
        "thunder_clap": (draw_thunder, (138, 100, 26), (50, 32, 8)),
        "war_drums": (draw_war_drums, (150, 56, 28), (54, 16, 8)),
    }
    for k, (fn, c0, c1) in ab.items():
        make_icon(k, fn, c0, c1, icons_dir / "abilities" / f"{k}.png", border=(120, 170, 255) if k == "frost_nova" else (230, 180, 90))

    buffs = {
        "frost_slow": (draw_frost_slow, (36, 112, 176), (12, 42, 76)),
        "war_drums": (draw_war_drums, (160, 62, 32), (60, 20, 10)),
    }
    for k, (fn, c0, c1) in buffs.items():
        make_icon(k, fn, c0, c1, icons_dir / "buffs" / f"{k}.png", border=(150, 220, 255) if k == "frost_slow" else (255, 165, 90))

    cmds = ["move", "stop", "hold", "attack", "attack_move", "patrol", "select", "build", "delete",
            "splat_grass", "splat_dirt", "splat_stone", "splat_snow",
            "terrain_raise", "terrain_lower", "region", "trigger"]
    for k in cmds:
        make_icon(k, lambda d, S, k=k: draw_command_icon(d, S, k), (72, 84, 106), (26, 32, 44),
                  icons_dir / "commands" / f"{k}.png", border=(150, 168, 198))

    # Placeholder/default icon
    make_icon("default", lambda d, S: draw_command_icon(d, S, "trigger"), (90, 90, 100), (32, 32, 40),
              icons_dir / "units" / "default.png")
