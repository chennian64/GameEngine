"""Generate the 12 remaining WoW vfx_kind flipbook sheets so every vfx_kind referenced by
wow_content_pack.json has a matching 1024x1024 4x4 additive sheet in art_catalog.fx.
"""
from __future__ import annotations

import math
from pathlib import Path

import numpy as np
from PIL import Image

from vfx_library import _fbm, _warp_noise, _seg_dist, _star_flare

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"

MISSING_12 = {
    "death_coil": ("死亡缠绕", "shadow"),
    "earthquake": ("地震术", "nature"),
    "execute": ("斩杀处决", "physical"),
    "frostbolt": ("寒冰箭", "frost"),
    "hammer_of_justice": ("制裁之锤", "holy"),
    "hellfire": ("地狱烈焰", "fire"),
    "kidney_shot": ("肾击眩晕", "physical"),
    "lay_on_hands": ("圣疗术", "holy"),
    "mortal_strike": ("致死打击", "physical"),
    "penance": ("圣光苦修", "holy"),
    "summon_wolves": ("召唤幽灵狼", "frost/nature"),
    "typhoon": ("台风击退", "nature"),
}


def render_12(name: str, u: float, seed: int):
    S = 256
    fbm1 = _fbm(seed, S, S)
    fbm2 = _fbm(seed + 211, S, S)
    lin = np.linspace(-1.0, 1.0, S, dtype=np.float32)
    dx, dy = np.meshgrid(lin, lin)
    rr = np.sqrt(dx * dx + dy * dy)
    ang = np.arctan2(dy, dx)

    if name == "frostbolt":
        # Thick icy shard lance shooting diagonally across center with mist trail
        p = u ** 0.75
        hx, hy = -0.85 + 1.7 * p, 0.65 - 1.3 * p
        tx, ty = hx - 0.55, hy + 0.42
        d = _seg_dist(dx, dy, tx, ty, hx, hy)
        lance = np.exp(-d / 0.035) * 1.4 + np.exp(-d / 0.012) * 1.8
        # Diamond crystal tip at head
        lx = (dx - hx) * 0.8 + (dy - hy) * 0.6
        ly = (dx - hx) * (-0.6) + (dy - hy) * 0.8
        head = np.clip(1 - (np.abs(lx) / 0.13 + np.abs(ly) / 0.22), 0, 1) * 2.0
        mist = _warp_noise(fbm2, dx, dy, u * 2.0) * np.exp(-(rr ** 2) / 0.4) * (1 - u) * 0.6
        v = lance * (1 - u * 0.35) + head + mist
        rgb = (140 * np.ones_like(rr), 225 * np.ones_like(rr), 255 * np.ones_like(rr))
        a = np.clip(v, 0, 1)
    elif name == "death_coil":
        # Dark green-violet lifesteal ring converging into a screaming skull ring
        R_ring = 0.25 + 0.62 * math.sin(math.pi * min(1.0, u * 0.85 + 0.1)) ** 0.6
        ring = np.exp(-((rr - R_ring) ** 2) / 0.006) * (1 - u * 0.7) * 1.4
        skull_e1 = np.exp(-((dx + 0.14) ** 2 + (dy + 0.1) ** 2) / 0.004)
        skull_e2 = np.exp(-((dx - 0.14) ** 2 + (dy + 0.1) ** 2) / 0.004)
        eyes = np.maximum(skull_e1, skull_e2) * max(0.0, 1 - u * 1.5) * 2.0
        spiral = np.power(np.maximum(0, np.sin(ang * 3 + rr * 14 + u * 18)), 4) * np.exp(-(rr ** 2) / 0.22) * (1 - u) * 0.8
        v = ring + eyes + spiral
        rgb = (90 * v, 245 * v, 95 * v)
        a = np.clip(v, 0, 1)
    elif name == "execute":
        # Heavy crimson double slash converging to decapitating X + blood droplets
        grow = u ** 0.3
        d1 = _seg_dist(dx, dy, -0.88 * grow, -0.5 * grow, 0.88 * grow, 0.5 * grow)
        d2 = _seg_dist(dx, dy, -0.5 * grow, -0.88 * grow, 0.5 * grow, 0.88 * grow)
        w_sl = 0.028 + 0.02 * u
        s1 = np.exp(-d1 / w_sl) * (1 - u * 0.75) * 2.0
        s2 = np.exp(-d2 / w_sl) * (1 - u * 0.75) * np.clip((u - 0.1) * 5, 0, 1) * 2.0
        shock = np.exp(-((rr - (0.15 + 0.75 * u)) ** 2) / 0.006) * (1 - u) * 0.7
        v = s1 + s2 + shock
        rgb = (255 * np.ones_like(rr), 55 * v, 40 * v)
        a = np.clip(v, 0, 1)
    elif name == "mortal_strike":
        # Sweeping crimson-orange arc slash with jagged sword wind
        a_c = -1.4 + u * 2.2
        d_ang = (ang - a_c + math.pi) % (2 * math.pi) - math.pi
        in_arc = (d_ang > -2.2) & (d_ang < 0.5)
        R_arc = 0.62
        d_r = np.abs(rr - R_arc * (0.9 + 0.15 * np.cos(d_ang)))
        slash = np.exp(-d_r / 0.035) * in_arc * (1 - u * 0.6) * 1.8
        v = slash
        rgb = (255 * np.ones_like(rr), 125 * v, 50 * v)
        a = np.clip(v, 0, 1)
    elif name == "kidney_shot":
        # Crimson-violet stun burst: 4 bright star-flare points + collapsing ring
        flash = _star_flare(ang, rr, rays=8, sharp=36) * max(0.0, 1 - u * 2.4) * 2.5
        ring = np.exp(-((rr - (0.85 - 0.5 * u)) ** 2) / 0.004) * (1 - u) * 1.4
        core = np.exp(-(rr ** 2) / 0.04) * max(0.0, 1 - u * 2.5) * 2.0
        v = flash + ring + core
        rgb = (255 * np.ones_like(rr), 140 * v, 95 * v)
        a = np.clip(v, 0, 1)
    elif name == "penance":
        # Rapid series of golden-white laser bolts shooting upward from center
        bolts = np.zeros_like(rr)
        for k in range(7):
            ph = (u * 3.5 - k * 0.11)
            if 0 < ph < 1:
                by = -0.95 + ph * 1.6
                ox = math.sin(k * 2.3 + u * 8) * 0.12
                d = _seg_dist(dx, dy, ox * 0.3, by + 0.28, ox, by)
                bolts += np.exp(-d / 0.014) * 1.6 + np.exp(-d / 0.004) * 2.2
        ring = np.exp(-((rr - (0.15 + 0.45 * u)) ** 2) / 0.004) * (1 - u) * 0.6
        v = bolts + ring
        rgb = (255 * np.ones_like(rr), 232 * v, 130 * v)
        a = np.clip(v, 0, 1)
    elif name == "hammer_of_justice":
        # Radiant golden hammer descending from above onto a ground stun seal
        p = min(1.0, u * 3.2)
        hy_h = -1.2 + p * 1.2
        # Hammer head rectangle at (0, hy_h)
        head = (np.abs(dx) < 0.32) & (np.abs(dy - hy_h) < 0.13)
        head_g = np.exp(-np.maximum(0, np.maximum(np.abs(dx) - 0.32, np.abs(dy - hy_h) - 0.13)) / 0.02) * max(0.0, 1 - u * 1.3) * 1.4
        R_st = 0.25 + 0.62 * u ** 0.45
        star_ring = np.exp(-((rr - R_st) ** 2) / 0.004) * (1 - u) * (0.6 + 0.4 * np.cos(ang * 8))
        v = head_g + star_ring + head * max(0.0, 1 - u * 2.5)
        rgb = (255 * np.ones_like(rr), 222 * v, 115 * v)
        a = np.clip(v, 0, 1)
    elif name == "lay_on_hands":
        # Brilliant golden descending light pillar + healing cross + rising sparkles
        beam = np.exp(-(dx ** 2) / 0.025) * (1 - np.clip(np.abs(dy) * 1.05, 0, 1)) * max(0.0, 1 - u * 1.2) * 1.6
        cross = (np.exp(-(dx ** 2) / 0.0018) * (np.abs(dy) < 0.45) + np.exp(-(dy ** 2) / 0.0018) * (np.abs(dx) < 0.45)) * math.sin(math.pi * min(1.0, u * 1.2)) * (1 - u * 0.7)
        halo = np.exp(-((rr - (0.2 + 0.65 * u)) ** 2) / 0.006) * (1 - u)
        v = beam + cross * 1.3 + halo
        rgb = (255 * np.ones_like(rr), 228 * v, 118 * v)
        a = np.clip(v, 0, 1)
    elif name == "hellfire":
        # Wide concentric fire blast waves with intense turbulent flame fill
        n_f = _warp_noise(fbm1, dx, dy, u * 3.0) * 0.65 + _warp_noise(fbm2, dx, dy, -u * 3.8) * 0.35
        waves = np.zeros_like(rr)
        for k in range(3):
            uk = u * 1.3 - k * 0.18
            if 0 < uk < 1:
                waves += np.exp(-((rr - (0.2 + 0.75 * uk)) ** 2) / 0.005) * (1 - uk) * 1.4
        pool = np.exp(-(rr ** 2) / (0.08 + 0.28 * u)) * (0.4 + 0.8 * n_f) * (1 - u)
        v = waves + pool
        rgb = (255 * np.ones_like(rr), 120 * v, 28 * v)
        a = np.clip(v, 0, 1)
    elif name == "earthquake":
        # Jagged brown-amber fault-line cracks radiating outward with dust shockwave
        cracks = np.zeros_like(rr)
        for b in range(8):
            a0 = b * math.pi / 4 + 0.2
            pts = []
            for s in range(5):
                rr_s = s / 4 * (0.5 + 0.45 * min(1.0, u * 3))
                a_s = a0 + (0 if s in (0, 4) else math.sin(b * 3.3 + s * 5.1) * 0.25)
                pts.append((math.cos(a_s) * rr_s, math.sin(a_s) * rr_s))
            dmin = np.full_like(rr, 10.0)
            for s in range(4):
                dmin = np.minimum(dmin, _seg_dist(dx, dy, *pts[s], *pts[s + 1]))
            cracks += np.exp(-dmin / 0.018) * (1 - u * 0.7) * 1.8
        ring = np.exp(-((rr - (0.2 + 0.78 * u ** 0.45)) ** 2) / 0.006) * (1 - u)
        v = cracks + ring
        rgb = (255 * np.ones_like(rr), 175 * v, 78 * v)
        a = np.clip(v, 0, 1)
    elif name == "summon_wolves":
        # Frost-nature summoning sigil: hex ring + two howling spirit wolf auras
        e_r = np.sqrt(dx * dx + dy * dy * 1.6)
        sigil = np.exp(-((e_r - 0.82) ** 2) / 0.003) + np.exp(-((e_r - 0.65) ** 2) / 0.002)
        # Two wolf-head triangular ears/head shapes side by side
        heads = np.zeros_like(rr)
        for ox in (-0.32, 0.32):
            lx, ly = dx - ox, dy - 0.05
            # diamond-ish head
            tri = np.clip(1 - (np.abs(lx) / (0.22 * (1 - np.clip(-ly, 0, 0.2) * 2)) + np.abs(ly + 0.04) / 0.28), 0, 1)
            heads += np.clip(tri, 0, 1) * (1 - u * 0.8) * 1.4
        fade_in = min(1.0, u * 5)
        v = (sigil * 1.3 + heads) * fade_in * (1 - u ** 1.5)
        rgb = (130 * v, 228 * v, 255 * np.ones_like(rr) * np.clip(v, 0, 1.2))
        a = np.clip(v, 0, 1)
    else:  # typhoon
        # Powerful nature wind blast: expanding spiral wind wall + rotating leaf particles
        n_w = _warp_noise(fbm1, dx, dy, u * 3.0)
        spiral = np.power(np.maximum(0, np.sin(ang * 4 - u * 22 + rr * 10 + n_w * 3)), 5) * np.exp(-(rr ** 2) / 0.35) * (1 - u) * 1.2
        R_ring = 0.18 + 0.8 * u ** 0.45
        ring = np.exp(-((rr - R_ring) ** 2) / 0.006) * (1 - u) * 1.3
        v = spiral + ring
        rgb = (135 * v, 245 * v, 180 * v)
        a = np.clip(v, 0, 1)

    out = np.stack([
        np.broadcast_to(np.clip(rgb[0], 0, 255), a.shape),
        np.broadcast_to(np.clip(rgb[1], 0, 255), a.shape),
        np.broadcast_to(np.clip(rgb[2], 0, 255), a.shape),
        a * 255.0,
    ], axis=-1)
    return np.clip(out, 0, 255).astype(np.uint8)


def main():
    fx_dir = ASSETS / "textures/fx"
    fx_meta = {}
    preview_frames = {}
    for name, (label, school) in MISSING_12.items():
        seed = 7300 + sum((i + 1) * ord(c) for i, c in enumerate(name))
        sheet = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
        frames = []
        for f in range(16):
            u = f / 15.0
            im = Image.fromarray(render_12(name, u, seed), mode="RGBA")
            sheet.paste(im, ((f % 4) * 256, (f // 4) * 256))
            frames.append(im)
        sheet.save(fx_dir / f"{name}_sheet.png")
        meta = {
            "sheet": f"textures/fx/{name}_sheet.png",
            "frame_width": 256, "frame_height": 256, "cols": 4, "rows": 4, "frame_count": 16,
            "fps": 30, "blend": "additive", "name_zh": label, "school_hint": school,
        }
        fx_meta[name] = meta
        preview_frames[name] = frames
        print(f"[FX-12] {name} ({label})", flush=True)

    # Update wow boss 2d manifest to merge these 12 into fx section so pack_boss_pack has all of them in one place
    import json
    mpath = ASSETS / "ui/icons/boss_2d_manifest.json"
    bm = json.loads(mpath.read_text(encoding="utf-8"))
    bm["fx"].update(fx_meta)
    mpath.write_text(json.dumps(bm, indent=2, ensure_ascii=False), encoding="utf-8")
    print(f"[OK] Total fx sheets in boss_2d_manifest.json: {len(bm['fx'])}")


if __name__ == "__main__":
    main()
