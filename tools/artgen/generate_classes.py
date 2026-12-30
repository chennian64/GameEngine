"""Build and package-prep all 8 hero class 3D models, bust portraits and showcase previews.

Outputs (loose files, later folded into manifest + .wmap by build_class_art_pack):
  models/classes/<cid>.glb
  ui/portraits/<cid>.png, ui/portraits/<cid>_512.png
  previews/classes/<cid>_turnaround.png, previews/classes/<cid>_anims.png
  previews/class_models_overview.png
  models/classes/class_model_meta.json
"""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from gltf_kit import LoadedGLB, render_loaded, render_mesh
from class_models import CLASS_MODEL_BUILDERS
from generate_hd import make_hd_portrait

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"

CLASSES_ZH = {
    "mage": "法师", "priest": "牧师", "warrior": "战士", "rogue": "盗贼",
    "warlock": "术士", "paladin": "圣骑士", "druid": "德鲁伊", "shaman": "萨满",
}

CLASS_COLORS = {
    "mage": (62, 118, 255), "priest": (240, 232, 210), "warrior": (198, 62, 52), "rogue": (196, 52, 72),
    "warlock": (136, 72, 220), "paladin": (72, 152, 245), "druid": (68, 186, 92), "shaman": (58, 162, 232),
}

# Framing window for portrait relative to Head joint world Y: (top_offset_above_head_joint, window_height, yaw)
PORTRAIT_WINDOW = {
    "mage": (0.64, 0.80, 0.12),       # pointed wizard hat + face + shoulders
    "priest": (0.48, 0.66, 0.12),     # halo rings + face
    "warrior": (0.27, 0.54, 0.14),    # horned helm close-up bust
    "rogue": (0.34, 0.56, 0.14),      # hooded face close-up
    "warlock": (0.58, 0.74, 0.14),    # demon horns close-up
    "paladin": (0.30, 0.56, 0.14),    # helm plume close-up
    "druid": (0.70, 0.86, 0.12),      # branching antlers close-up
    "shaman": (0.28, 0.56, 0.14),     # helm tusks close-up
}

WEAPON_DESC = {
    "mage": "埃提耶什法杖 · 大法师奥秘布甲",
    "priest": "祈福权杖 · 神谕圣徒布甲",
    "warrior": "血吼双手战斧 · 力量战神板甲",
    "rogue": "埃辛诺斯双刃双持 · 血牙刺客皮甲",
    "warlock": "古尔丹之颅法杖 · 复仇恶魔布甲",
    "paladin": "骑士长剑 + 圣盾壁垒 · 圣光十字军板甲",
    "druid": "自然守护法杖 · 塞纳里奥丛林皮甲",
    "shaman": "毁灭之锤 + 风暴图腾盾 · 大地之怒锁甲",
}


def make_class_portrait(cid: str, mesh: LoadedGLB, meta_c: dict, out_path: Path, size=256):
    """Clean bust portrait excluding exact weapon vertex ranges (keeps pauldrons, halos, hats, antlers intact)."""
    ov = {
        "Hips": (0, 0, 0), "Spine": (0, 0, 0), "Chest": (0, 0, 0), "Neck": (0, 0, 0),
        "Head": (0.02, -0.06, 0),
        "Arm_L": (-0.18, 0.14, 0.24), "Forearm_L": (-0.36, 0, 0.08), "Hand_L": (0, 0, 0),
        "Arm_R": (-0.18, -0.14, -0.24), "Forearm_R": (-0.36, 0, -0.08), "Hand_R": (0, 0, 0),
        "Clavicle_L": (0, -0.04, 0.03), "Clavicle_R": (0, 0.04, -0.03),
        "Thigh_L": (0, 0, 0.03), "Thigh_R": (0, 0, -0.03), "Shin_L": (0, 0, 0), "Shin_R": (0, 0, 0),
    }
    pos, nrm = mesh.pose("Idle", 0.0, override_rot=ov)
    hy_j = float(mesh.joint_world_pos("Head", "Idle", 0.0, override_rot=ov)[1])

    drop_v = np.zeros(len(mesh.pos0), dtype=bool)
    for v0, v1 in meta_c["weapon_vertex_ranges"]:
        drop_v[v0:v1] = True
    tris = mesh.idx.reshape(-1, 3)
    keep_idx = tris[~(drop_v[tris[:, 0]] | drop_v[tris[:, 1]] | drop_v[tris[:, 2]])].ravel()

    top_off, win_h, yaw = PORTRAIT_WINDOW[cid]
    center_y = (hy_j + top_off) - win_h * 0.5
    im_arr = render_mesh(pos, mesh.col, keep_idx, out_size=512, yaw=yaw, pitch=0.04,
                         bg=(22, 28, 40, 255), center_y=center_y, scale_px=512.0 / win_h,
                         uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    im = Image.fromarray(im_arr).convert("RGBA")
    # Soft class-tinted radial glow behind/around edges for class identity (subtle, does not wash out geometry)
    arr = np.asarray(im).copy().astype(np.float32)
    yy, xx = np.mgrid[0:512, 0:512] / 511.0
    rr2 = (xx - 0.5) ** 2 + (yy - 0.48) ** 2
    glow = np.exp(-rr2 * 5.0)
    tint = np.array(CLASS_COLORS[cid], np.float32)
    # Blend subtle class hue only into darker background pixels (low luminance)
    lum = arr[..., :3].mean(axis=-1) / 255.0
    bg_mask = np.clip(1.0 - lum * 2.2, 0.0, 1.0)
    arr[..., :3] = arr[..., :3] * (1 - 0.35 * bg_mask[..., None]) + tint[None, None, :] * (0.22 * bg_mask * glow)[..., None]
    vig = 1.0 - 0.22 * np.clip(rr2 * 2.0, 0, 1)
    arr[..., :3] *= vig[..., None]
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8))
    draw = ImageDraw.Draw(im)
    draw.rounded_rectangle([4, 4, 507, 507], radius=48, outline=tuple(int(c) for c in (222, 194, 126)) + (255,), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def make_turnaround(mesh: LoadedGLB, out_path: Path):
    views = [("正面", 0.0, 0.12), ("3/4", 0.62, 0.18), ("背面", math_pi(), 0.16)]
    W = 320 * len(views)
    canvas = Image.new("RGB", (W, 430), (22, 27, 36))
    d = ImageDraw.Draw(canvas)
    font = _font(22)
    for i, (label, yaw, pitch) in enumerate(views):
        arr = render_loaded(mesh, "Idle", 0.25, out_size=340, yaw=yaw, pitch=pitch)
        im = Image.fromarray(arr).convert("RGB").resize((320, 390), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 320, 36))
        d.text((i * 320 + 12, 6), label, font=font, fill=(240, 222, 156))
    canvas.save(out_path)


def math_pi():
    import math
    return math.pi


def make_anims_sheet(mesh: LoadedGLB, out_path: Path):
    specs = [("Idle", 0.3), ("Move", 0.22), ("Attack", 0.5), ("Cast", 0.65), ("Dead", 0.95)]
    W = 300 * len(specs)
    canvas = Image.new("RGB", (W, 400), (22, 27, 36))
    d = ImageDraw.Draw(canvas)
    font = _font(21)
    for i, (clip, tt) in enumerate(specs):
        arr = render_loaded(mesh, clip, tt, out_size=320, yaw=0.5, pitch=0.28)
        im = Image.fromarray(arr).convert("RGB").resize((300, 360), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 300, 38))
        d.text((i * 300 + 10, 7), clip, font=font, fill=(240, 222, 156))
    canvas.save(out_path)


def _font(size):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", size)
    except Exception:
        return ImageFont.load_default()


def make_overview():
    """2 rows x 4 columns hero cards: portrait + full body + equipment caption."""
    W, H = 4 * 400, 2 * 600
    canvas = Image.new("RGB", (W, H), (18, 23, 32))
    d = ImageDraw.Draw(canvas)
    f_title = _font(28)
    f_sub = _font(19)
    for i, cid in enumerate(CLASS_MODEL_BUILDERS):
        r, c = divmod(i, 4)
        x0, y0 = c * 400, r * 600
        col = CLASS_COLORS[cid]
        d.rounded_rectangle([x0 + 10, y0 + 10, x0 + 390, y0 + 590], radius=20, fill=(28, 35, 48), outline=col, width=3)
        portrait = Image.open(ASSETS / "ui" / "portraits" / f"{cid}.png").convert("RGBA").resize((132, 132), Image.Resampling.LANCZOS)
        canvas.paste(portrait, (x0 + 24, y0 + 24), portrait)
        d.text((x0 + 170, y0 + 34), f"{CLASSES_ZH[cid]}", font=f_title, fill=(248, 224, 146))
        d.text((x0 + 170, y0 + 76), cid, font=f_sub, fill=(186, 200, 222))

        body = Image.open(ASSETS / "previews" / "classes" / f"{cid}_turnaround.png").convert("RGB")
        # Take middle (3/4) panel of turnaround for crisp hero showcase
        body_crop = body.crop((320, 36, 640, 426)).resize((304, 356), Image.Resampling.LANCZOS)
        canvas.paste(body_crop, (x0 + 48, y0 + 164))
        # Wrap equipment caption into 2 lines if long
        desc = WEAPON_DESC[cid]
        if " · " in desc:
            w_part, a_part = desc.split(" · ")
            d.text((x0 + 24, y0 + 528), f"武器: {w_part}", font=_font(17), fill=(232, 214, 170))
            d.text((x0 + 24, y0 + 556), f"护甲: {a_part}", font=_font(16), fill=(186, 210, 236))
        else:
            d.text((x0 + 24, y0 + 550), desc, font=_font(17), fill=(232, 214, 170))
    out = ASSETS / "previews" / "class_models_overview.png"
    canvas.save(out)
    print(f"[OK] Wrote {out}")


def build_all_models_and_previews(force=False):
    models_dir = ASSETS / "models" / "classes"
    prev_dir = ASSETS / "previews" / "classes"
    portraits_dir = ASSETS / "ui" / "portraits"
    for d in (models_dir, prev_dir, portraits_dir):
        d.mkdir(parents=True, exist_ok=True)

    meta = {}
    for cid, builder in CLASS_MODEL_BUILDERS.items():
        glb_path = models_dir / f"{cid}.glb"
        # Always rebuild to include latest geometry/animation refinements
        rm = builder()
        rm.save_glb(glb_path)
        weapon_ranges = rm.weapon_ranges
        n_verts = len(rm.geo.pos)

        mesh = LoadedGLB(glb_path)
        clips = [a["name"] for a in mesh.gltf.get("animations", [])]
        assert {"Idle", "Move", "Attack", "Cast", "Dead"} <= set(clips), f"{cid} unexpected clips: {clips}"
        # Verify embedded textures present
        assert "images" in mesh.gltf and len(mesh.gltf["images"]) >= 2, f"{cid} missing embedded PBR textures"

        meta[cid] = {
            "name_zh": CLASSES_ZH[cid],
            "glb": f"models/classes/{cid}.glb",
            "icon": f"ui/portraits/{cid}.png",
            "icon_512": f"ui/portraits/{cid}_512.png",
            "vertices": n_verts,
            "animations": clips,
            "weapon_vertex_ranges": weapon_ranges,
            "weapon_desc": WEAPON_DESC[cid],
        }

        make_class_portrait(cid, mesh, meta[cid], portraits_dir / f"{cid}_512.png", size=512)
        make_class_portrait(cid, mesh, meta[cid], portraits_dir / f"{cid}.png", size=256)
        make_turnaround(mesh, prev_dir / f"{cid}_turnaround.png")
        make_anims_sheet(mesh, prev_dir / f"{cid}_anims.png")
        print(f"[OK] {cid} ({CLASSES_ZH[cid]}): {n_verts} verts, {glb_path.stat().st_size/1048576:.2f} MB GLB, portraits+previews written", flush=True)

    (models_dir / "class_model_meta.json").write_text(json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8")
    make_overview()
    return meta


if __name__ == "__main__":
    build_all_models_and_previews()
