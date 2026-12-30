"""Generate the missing 4x4 spell VFX sprite sheets into `assets/wce_hd_art.wmap`.

`SceneRenderer` spawns an additive horizontal ground quad keyed by `vfx_kind` (or "death" on
unit death) whenever an EffectBurst/UnitDied VisualEvent arrives, resolved via
`HdArtPack::resolveVfxSheetPath` -> `textures/fx/<kind>_sheet.png`. Any vfx_kind without that
file previously rendered only 3D rings/particles with no ground burst.

This batch adds the 9 vfx_kind values referenced by schema abilities that lacked a sheet:
  arrow_trail, bestial_wrath, counterspell (keeps engine dispel fallback too, explicit sheet is
  tighter), curse_agony, fan_of_knives, kael_arcane_barrage, killing_spree, metamorphosis, multi_shot
plus `slash_spin` (spin-attack VisualEvent key) for melee spin bursts.

Deterministic (seeded by character code sum, no hash()). 1024x1024 RGBA per sheet (256px/frame).
Usage:
  python tools/artgen/generate_gap_vfx.py
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402

FRAME = 256


def _base_grids():
    yy, xx = np.mgrid[0:FRAME, 0:FRAME].astype(np.float32) / (FRAME - 1)
    dx, dy = xx - 0.5, yy - 0.5
    rr = np.sqrt(dx * dx + dy * dy) * 2.0
    ang = np.arctan2(dy, dx)
    return dx, dy, rr, ang


def _sparks(dx, dy, u, spark_ang, spark_spd, count=18, radius=0.8, sigma=0.0012, swirl=2.5):
    acc = np.zeros_like(dx)
    for ang_s, spd in zip(spark_ang[:count], spark_spd[:count]):
        dist = u * radius * spd
        sx, sy = math.cos(ang_s + u * swirl) * dist * 0.5, math.sin(ang_s + u * swirl) * dist * 0.5
        acc += np.exp(-((dx - sx) ** 2 + (dy - sy) ** 2) / sigma) * (1.0 - u)
    return acc


def _compose_rgb(a, col_core, col_edge, edge_bias=0.0):
    a = np.clip(a, 0.0, 1.0)
    # Hot bright core blends toward saturated edge color where intensity tapers
    t = np.clip(a * (1.0 - edge_bias), 0.0, 1.0)[..., None]
    cc = np.asarray(col_core, np.float32)
    ce = np.asarray(col_edge, np.float32)
    rgb = ce + (cc - ce) * t
    return np.clip(rgb, 0, 255), (a * 255.0).astype(np.float32)


def make_sheet(name: str, fx_dir: Path):
    dx, dy, rr, ang = _base_grids()
    seed = sum((i + 1) * ord(c) for i, c in enumerate(name))
    rng = np.random.default_rng(seed)
    spark_ang = rng.uniform(0, 2 * math.pi, 40)
    spark_spd = rng.uniform(0.45, 1.0, 40)
    cols, rows = 4, 4
    sheet = Image.new("RGBA", (FRAME * cols, FRAME * rows), (0, 0, 0, 0))

    for f in range(16):
        u = f / 15.0
        rgba = np.zeros((FRAME, FRAME, 4), np.float32)

        if name == "arrow_trail":
            # Sharp linear air-shear streaks + golden impact line
            band = np.exp(-(dy ** 2) / (0.003 + 0.004 * (1 - u))) * np.exp(-(dx ** 2) / (0.18 + 0.2 * u))
            streaks = np.power(np.maximum(0.0, np.cos((dy + u * 0.15) * 70)), 12) * np.exp(-(dx ** 2) / 0.12) * 0.7
            a = np.clip((band * 1.3 + streaks) * (1.0 - u ** 1.3), 0, 1)
            rgb, alpha = _compose_rgb(a, (255, 246, 190), (232, 168, 48))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "bestial_wrath":
            # Primal crimson/amber beast rage: claw slashes + roaring shock ring
            claws = np.zeros_like(dx)
            for off in (-0.18, 0.0, 0.18):
                d2 = (dx * 0.7 + dy * 0.7 - off) ** 2
                claws += np.exp(-d2 / 0.0007) * np.exp(-((dx - dy + off) ** 2) / 0.08)
            R = 0.22 + 0.68 * (u ** 0.65)
            ring = np.exp(-((rr - R) ** 2) / (0.004 + 0.01 * u)) * (1 - u)
            claws *= np.sin(math.pi * min(1.0, u * 1.35)) * (1 - u * 0.5)
            sp = _sparks(dx, dy, u, spark_ang, spark_spd, 24, 0.9, 0.0012)
            a = np.clip(ring * 1.2 + claws * 1.4 + sp * 0.9, 0, 1)
            rgb, alpha = _compose_rgb(a, (255, 230, 150), (220, 48, 36))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "counterspell":
            # Azure anti-magic sigil shattering: hex-like spokes + contracting glyph ring
            R = 0.85 - 0.45 * (u ** 0.7)
            ring = np.exp(-((rr - R) ** 2) / (0.0025 + 0.002 * (1 - u)))
            hex_spokes = np.power(np.abs(np.cos(ang * 3)), 40) * np.exp(-((rr - R * 0.92) ** 2) / 0.03)
            shatter = np.power(np.maximum(0.0, np.cos(ang * 8 + u * 6)), 30) * np.exp(-((rr - (0.2 + u * 0.8)) ** 2) / 0.015) * (u > 0.25)
            core = np.exp(-(rr ** 2) / 0.03) * (1 - u) * 1.3
            a = np.clip((ring * 1.1 + hex_spokes * 0.8 + shatter * 0.9 + core) * (1 - u * 0.6), 0, 1)
            rgb, alpha = _compose_rgb(a, (220, 250, 255), (48, 158, 255))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "curse_agony":
            # Writhing fel-green / violet agony runes & rising skull-mist rings
            writhe = np.power(np.maximum(0.0, np.sin(ang * 5 + rr * 9 - u * 7)), 6) * np.exp(-(rr ** 2) / (0.12 + 0.15 * u))
            R = 0.82 - 0.35 * u
            ring = np.exp(-((rr - R) ** 2) / (0.004 + 0.008 * u)) * (0.6 + 0.4 * np.sin(ang * 7 + u * 14))
            sp = _sparks(dx, dy, u, spark_ang, spark_spd, 22, 0.7, 0.0015, swirl=-3.0)
            a = np.clip(writhe * 0.9 + np.maximum(0, ring) * 1.2 + sp * 0.7, 0, 1) * (1 - u ** 2)
            rgb, alpha = _compose_rgb(a, (210, 255, 150), (110, 34, 168))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "fan_of_knives":
            # Radial fan of 12 spinning steel knives expanding outward
            blades = np.zeros_like(dx)
            for k in range(12):
                a0 = k * (2 * math.pi / 12) + u * 0.55
                dist = 0.22 + 0.72 * (u ** 0.7)
                bx, by = math.cos(a0) * dist * 0.5, math.sin(a0) * dist * 0.5
                rx = (dx - bx) * math.cos(a0 + math.pi / 2) + (dy - by) * math.sin(a0 + math.pi / 2)
                ry = -(dx - bx) * math.sin(a0 + math.pi / 2) + (dy - by) * math.cos(a0 + math.pi / 2)
                blade = np.exp(-(ry ** 2) / 0.00028) * np.exp(-(rx ** 2) / 0.0016)
                blades += blade
            ring = np.exp(-((rr - (0.2 + 0.7 * u)) ** 2) / 0.004) * 0.55 * (1 - u)
            a = np.clip(blades * 1.5 + ring, 0, 1) * (1 - u ** 1.6)
            rgb, alpha = _compose_rgb(a, (255, 250, 230), (168, 210, 232))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "kael_arcane_barrage":
            # Phoenix-tinted arcane barrage: converging golden-violet missiles + starburst impact
            R_in = max(0.0, 0.9 * (1.0 - u * 2.0))
            inc = np.power(np.maximum(0.0, np.cos(ang * 7 - u * 4)), 36) * np.exp(-((rr - R_in) ** 2) / 0.025) * (u < 0.5)
            burst_t = max(0.0, (u - 0.35) / 0.65)
            R_out = 0.15 + 0.8 * (burst_t ** 0.6)
            burst = np.exp(-((rr - R_out) ** 2) / (0.004 + 0.012 * burst_t)) * (u >= 0.35) * (1 - burst_t * 0.7)
            star = np.power(np.abs(np.cos(ang * 4 + u * 3)), 22) * np.exp(-(rr ** 2) / (0.05 + 0.2 * burst_t)) * (u >= 0.3)
            core = np.exp(-(rr ** 2) / 0.02) * np.sin(math.pi * min(1.0, u * 1.5)) * 1.3
            a = np.clip(inc * 1.2 + burst * 1.1 + star * 0.9 + core, 0, 1)
            rgb, alpha = _compose_rgb(a, (255, 240, 190), (188, 92, 255))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "killing_spree":
            # Violet-shadow teleport slashes: cross-cutting crimson/violet streaks from 4 directions
            slashes = np.zeros_like(dx)
            for k, ang0 in enumerate((0.4, 2.1, 3.6, 5.2)):
                pk = np.clip((u - k * 0.12) * 5.0, 0.0, 1.0) * (1.0 - u ** 1.4)
                ca, sa = math.cos(ang0), math.sin(ang0)
                perp = dx * (-sa) + dy * ca
                along = dx * ca + dy * sa
                shift = (k % 2 * 2 - 1) * 0.08
                slashes += np.exp(-((perp - shift) ** 2) / 0.0008) * np.exp(-(along ** 2) / 0.12) * pk
            ring = np.exp(-((rr - (0.25 + u * 0.6)) ** 2) / 0.005) * (1 - u) * 0.9
            a = np.clip(slashes * 1.6 + ring, 0, 1)
            rgb, alpha = _compose_rgb(a, (255, 190, 230), (148, 44, 210))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "metamorphosis":
            # Fel-green demonic transformation pillar base + wing silhouettes & infernal ring
            R = 0.3 + 0.62 * (1.0 - (1.0 - u) ** 2)
            ring = np.exp(-((rr - R) ** 2) / (0.006 + 0.012 * u))
            inner_r = np.exp(-((rr - R * 0.72) ** 2) / 0.003) * (0.7 + 0.3 * np.sin(ang * 6 + u * 10))
            pillar = np.exp(-(rr ** 2) / (0.03 + 0.05 * u)) * (1 - u * 0.6)
            wings = np.power(np.maximum(0.0, np.cos(ang * 2 + math.pi * 0.5)), 10) * np.exp(-((rr - 0.55) ** 2) / 0.03)
            sp = _sparks(dx, dy, u, spark_ang, spark_spd, 26, 1.0, 0.0014, swirl=4.0)
            a = np.clip(ring + inner_r * 0.9 + pillar * 1.2 + wings * 0.55 + sp * 0.8, 0, 1)
            rgb, alpha = _compose_rgb(a, (220, 255, 180), (64, 214, 58))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "multi_shot":
            # Triple converging arrow volleys: 3 bright parallel strike lines + impact fan
            lines = np.zeros_like(dx)
            for off in (-0.16, 0.0, 0.16):
                d_perp = dy - off * math.cos(0.35) - dx * math.sin(0.35) * 0.6
                along = dx * math.cos(0.35) + dy * math.sin(0.35)
                head_pos = -0.6 + u * 1.6
                trail = np.exp(-(d_perp ** 2) / 0.0009) * ((along > head_pos - 0.55) & (along < head_pos)) * 1.2
                tip = np.exp(-((along - head_pos) ** 2 + d_perp ** 2) / 0.0006)
                lines += trail + tip
            ring = np.exp(-((rr - (0.3 + u * 0.6)) ** 2) / 0.004) * (1 - u) * 0.7
            a = np.clip(lines * (1 - u ** 2) + ring, 0, 1)
            rgb, alpha = _compose_rgb(a, (255, 250, 210), (236, 168, 58))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        elif name == "slash_spin":
            # Whirlwind slash arcs: crescent blades sweeping around a circular rim
            arcs = np.zeros_like(dx)
            for k in range(3):
                a0 = ang - (u * 9.0 + k * 2.1)
                arc = np.power(np.maximum(0.0, np.cos(a0)), 14) * np.exp(-((rr - (0.55 + 0.12 * k)) ** 2) / (0.0018 + 0.002 * u))
                arcs += arc
            ring = np.exp(-((rr - (0.65 + u * 0.22)) ** 2) / 0.003) * (1 - u) * 0.8
            sp = _sparks(dx, dy, u, spark_ang, spark_spd, 18, 0.85, 0.001, swirl=6.0)
            a = np.clip(arcs * 1.4 + ring + sp * 0.7, 0, 1) * (1 - u ** 1.2)
            rgb, alpha = _compose_rgb(a, (255, 244, 210), (238, 112, 48))
            rgba[..., :3], rgba[..., 3] = rgb, alpha

        else:
            raise ValueError(f"unhandled sheet {name}")

        fr = Image.fromarray(np.clip(rgba, 0, 255).astype(np.uint8))
        c, r = f % cols, f // cols
        sheet.paste(fr, (c * FRAME, r * FRAME))

    rel = f"textures/fx/{name}_sheet.png"
    out = fx_dir / f"{name}_sheet.png"
    out.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out, optimize=True)
    return rel, out.read_bytes()


def main():
    fx_dir = ASSETS / "textures" / "fx"
    names = [
        "arrow_trail", "bestial_wrath", "counterspell", "curse_agony", "fan_of_knives",
        "kael_arcane_barrage", "killing_spree", "metamorphosis", "multi_shot", "slash_spin",
    ]
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    fx_cat = cat.setdefault("fx", {})
    aliases = cat.setdefault("fx_aliases", {})

    for name in names:
        rel, data = make_sheet(name, fx_dir)
        builder.add_file(rel, data)
        fx_cat[name] = {
            "sheet": rel, "frame_width": FRAME, "frame_height": FRAME,
            "cols": 4, "rows": 4, "frame_count": 16, "fps": 30, "blend": "additive",
        }
        aliases[name] = name
        print(f"[VFX] {name:22s} -> {rel} ({len(data)//1024} KiB)")

    # Map projectile arrow vfx to dedicated arrow_trail sheet in aliases (resolveVfxSheetPath uses direct key)
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Sync on-disk asset_manifest.json catalog & sha256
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
    dm_path.write_text(json.dumps(dm, ensure_ascii=False, separators=(",", ":")), encoding="utf-8")

    # Preview contact sheet of frame 5 (peak frame) for all 10 sheets
    prev = Image.new("RGBA", (5 * 220, 2 * 220), (24, 24, 28, 255))
    for i, name in enumerate(names):
        im = Image.open(fx_dir / f"{name}_sheet.png")
        frame = im.crop((256, 256, 512, 512))  # row 1 col 1 -> frame 5
        prev.paste(frame.resize((210, 210)), ((i % 5) * 220 + 5, (i // 5) * 220 + 5), frame.resize((210, 210)))
    out_prev = ROOT / "build" / "audit" / "gap_vfx_preview.png"
    out_prev.parent.mkdir(parents=True, exist_ok=True)
    prev.save(out_prev)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
