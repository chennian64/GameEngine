"""Render the world-preview images shipped with the art pack:

* `assets/previews/demo_map_layout.png`     - top-down design map of the default demo battlefield
* `assets/previews/terrain_layers_overview.png` - contact sheet of every terrain texture layer

Both are pure-Python (PIL/NumPy) and deterministic; run after the map project has been regenerated:
    AssetPackerCli --demo schemas assets/maps/azeroth_bastion_td.wmap --project-out assets/maps/azeroth_bastion_td
    python tools/artgen/preview_world.py
"""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"


def _font(size):
    for cand in ("C:/Windows/Fonts/msyh.ttc", "C:/Windows/Fonts/arial.ttf"):
        try:
            return ImageFont.truetype(cand, size)
        except Exception:
            continue
    return ImageFont.load_default()


def render_terrain_layers():
    keys = ["grass", "dirt", "stone", "snow", "water", "cliff"]
    labels = {
        "grass": "grass  (splat 0)",
        "dirt": "dirt  (splat 1)",
        "stone": "stone  (splat 2)",
        "snow": "snow  (splat 3)",
        "water": "water  (extra)",
        "cliff": "cliff  (extra)",
    }
    cell, pad = 256, 8
    sheet = Image.new("RGB", (cell * 3 + pad * 4, (cell + 26) * 2 + pad * 3), (20, 24, 32))
    f = _font(15)
    dr = ImageDraw.Draw(sheet)
    for i, k in enumerate(keys):
        src = ASSETS / "textures" / "terrain" / f"{k}.png"
        im = Image.open(src).convert("RGB").resize((cell, cell), Image.Resampling.LANCZOS)
        r, c = divmod(i, 3)
        x, y = pad + c * (cell + pad), pad + r * (cell + 26 + pad)
        sheet.paste(im, (x, y))
        dr.text((x + 4, y + cell + 4), labels[k], fill=(228, 234, 244), font=f)
    out = ASSETS / "previews" / "terrain_layers_overview.png"
    out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out)
    print("saved", out)


def render_map_layout():
    d = json.loads((ASSETS / "maps/azeroth_bastion_td/terrain.json").read_text(encoding="utf-8"))
    W, H = d["width"], d["height"]
    heights, cliffs, splats = d["heights"], d["cliffs"], d["splats"]
    wl = d["environment"]["water_level"]
    S = 10
    img = np.zeros((H * S, W * S, 3), np.float32)
    base_cols = np.array([[96, 138, 62], [124, 92, 60], [140, 136, 128], [232, 238, 246]], np.float32)
    h_world = np.array([heights[i] + cliffs[i] * 1.4 for i in range(W * H)], np.float32).reshape(H, W)
    for y in range(H):
        for x in range(W):
            i = y * W + x
            s = np.array(splats[i][:4], np.float32)
            s = s / max(1.0, s.sum())
            c = (base_cols * s[:, None]).sum(0)
            gx = h_world[y, min(x + 1, W - 1)] - h_world[y, max(x - 1, 0)]
            gy = h_world[min(y + 1, H - 1), x] - h_world[max(y - 1, 0), x]
            c = c * float(np.clip(0.94 - gx * 0.55 - gy * 0.35, 0.55, 1.35))
            if heights[i] < wl:
                depth = float(np.clip((wl - heights[i]) / 0.7, 0, 1))
                c = c * (1 - depth) + np.array([28, 96, 150], np.float32) * depth
            img[y * S:(y + 1) * S, x * S:(x + 1) * S] = c

    pil = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8))
    dr = ImageDraw.Draw(pil)
    f = _font(13)
    colors = {
        "pine_tree": (26, 84, 40), "oak_tree": (54, 112, 38), "dead_tree": (98, 82, 70),
        "bush": (86, 150, 66), "rock": (120, 118, 114), "crystal": (90, 210, 255),
        "mushroom": (206, 70, 60), "ruins_wall": (176, 170, 156), "wood_fence": (150, 110, 64),
    }
    for dd in d["doodads"]:
        x, y = dd["x"] * S, dd["y"] * S
        c = colors.get(dd["kind"], (255, 255, 255))
        r = 3 if dd["kind"] in ("pine_tree", "oak_tree", "dead_tree") else 2
        dr.ellipse([x - r, y - r, x + r, y + r], fill=c, outline=(20, 30, 20))
    for rg in d["regions"]:
        x0, y0 = rg["min_x"] * S, rg["min_y"] * S
        x1, y1 = rg["max_x"] * S, rg["max_y"] * S
        dr.rectangle([x0, y0, x1, y1], outline=(255, 240, 120), width=2)
        dr.text((x0 + 4, y0 + 2), rg["name"], fill=(255, 246, 170), font=f)
    for u in d["units"]:
        x, y = u["x"] * S, u["y"] * S
        c = {0: (240, 210, 80), 1: (80, 150, 255), 2: (230, 60, 60)}.get(u["owner"], (255, 255, 255))
        dr.ellipse([x - 5, y - 5, x + 5, y + 5], outline=c, width=2)
        dr.text((x + 6, y - 6), u["proto_id"].rsplit(".", 1)[-1], fill=c, font=f)
    for cam in d.get("cameras", []):
        x, y = cam["tx"] * S, cam["tz"] * S
        dr.line([x - 6, y, x + 6, y], fill=(255, 140, 240), width=2)
        dr.line([x, y - 6, x, y + 6], fill=(255, 140, 240), width=2)
        dr.text((x + 8, y + 4), cam["id"], fill=(255, 170, 240), font=f)
    dr.text((10, H * S - 22), f"Azeroth Bastion TD  {W}x{H} tiles (5x area of the original 32x32 demo)",
            fill=(240, 240, 240), font=f)
    out = ASSETS / "previews" / "demo_map_layout.png"
    pil.save(out)
    print("saved", out)


if __name__ == "__main__":
    render_terrain_layers()
    render_map_layout()