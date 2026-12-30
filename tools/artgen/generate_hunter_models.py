"""Build Hunter (Dragonstalker + Rhok'delar), Frostsaber pet, and standalone Rhok'delar longbow GLBs + portraits + previews."""
from __future__ import annotations

import json
import math
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from gltf_kit import LoadedGLB, render_loaded, render_mesh
from hunter_models import build_hunter, build_hunter_pet, build_rhokdelar_standalone

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"


def font(size):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", size)
    except Exception:
        return ImageFont.load_default()


def hunter_portrait(mesh: LoadedGLB, meta: dict, out_path: Path, size=256):
    ov = {
        "Hips": (0, 0, 0), "Spine": (0, 0, 0), "Chest": (0, 0, 0), "Neck": (0, 0, 0),
        "Head": (0.03, -0.04, 0),
        "Arm_L": (-0.25, 0.1, 0.25), "Forearm_L": (-0.3, 0, 0.1), "Hand_L": (0, 0, 0),
        "Arm_R": (-0.25, -0.1, -0.25), "Forearm_R": (-0.3, 0, -0.1), "Hand_R": (0, 0, 0),
        "Clavicle_L": (0, -0.04, 0.03), "Clavicle_R": (0, 0.04, -0.03),
    }
    pos, nrm = mesh.pose("Idle", 0.0, override_rot=ov)
    hy_j = float(mesh.joint_world_pos("Head", "Idle", 0.0, override_rot=ov)[1])
    drop_v = np.zeros(len(mesh.pos0), dtype=bool)
    for v0, v1 in meta["weapon_vertex_ranges"]:
        drop_v[v0:v1] = True
    tris = mesh.idx.reshape(-1, 3)
    keep_idx = tris[~(drop_v[tris[:, 0]] | drop_v[tris[:, 1]] | drop_v[tris[:, 2]])].ravel()

    win_h = 0.78
    center_y = hy_j + 0.09
    arr = render_mesh(pos, mesh.col, keep_idx, out_size=512, yaw=0.12, pitch=0.05,
                      bg=(18, 32, 26, 255), center_y=center_y, scale_px=512.0 / win_h,
                      uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    im = Image.fromarray(arr).convert("RGBA")
    a = np.asarray(im).copy().astype(np.float32)
    yy, xx = np.mgrid[0:512, 0:512] / 511.0
    rr2 = (xx - 0.5) ** 2 + (yy - 0.48) ** 2
    lum = a[..., :3].mean(axis=-1) / 255.0
    bgm = np.clip(1.0 - lum * 2.2, 0.0, 1.0)
    tint = np.array((132, 204, 22), np.float32)
    a[..., :3] = a[..., :3] * (1 - 0.35 * bgm[..., None]) + tint[None, None, :] * (0.2 * bgm * np.exp(-rr2 * 5))[..., None]
    im = Image.fromarray(np.clip(a * (1.0 - 0.2 * np.clip(rr2 * 2, 0, 1))[..., None], 0, 255).astype(np.uint8))
    ImageDraw.Draw(im).rounded_rectangle([4, 4, 507, 507], radius=48, outline=(222, 194, 126, 255), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def simple_portrait(mesh: LoadedGLB, out_path: Path, clip="Idle", tt=0.2, yaw=0.55, pitch=0.12, win_h=1.6, center_y=None, size=512):
    arr = render_loaded(mesh, clip, tt, out_size=512, yaw=yaw, pitch=pitch)
    im = Image.fromarray(arr).convert("RGBA")
    # Re-render with explicit framing for tight bust
    cy = center_y if center_y is not None else (1.12 if mesh.name != "rhokdelar" else 0.0)
    _, nrm = mesh.pose(clip, tt)
    pos, nrm = mesh.pose(clip, tt)
    arr = render_mesh(pos, mesh.col, mesh.idx.reshape(-1, 3), out_size=512, yaw=yaw, pitch=pitch,
                      bg=(18, 28, 36, 255), center_y=cy, scale_px=512.0 / win_h,
                      uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    im = Image.fromarray(arr).convert("RGBA")
    ImageDraw.Draw(im).rounded_rectangle([4, 4, 507, 507], radius=48, outline=(222, 194, 126, 255), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def pet_portrait(mesh: LoadedGLB, out_path: Path, size=512):
    pos, nrm = mesh.pose("Idle", 0.2)
    # Shift head Z=0.80 to origin so rotation pivots around the wolf's skull, not world origin
    shifted = pos - np.array([0.0, 0.0, 0.80], dtype=pos.dtype)
    shifted_n = nrm
    tris = mesh.idx.reshape(-1, 3)
    zc = pos[tris, 2].mean(axis=1)
    yc = pos[tris, 1].mean(axis=1)
    keep = (zc > 0.55) & (yc > 0.88)
    keep_idx = tris[keep].ravel()
    arr = render_mesh(shifted, mesh.col, keep_idx, out_size=512, yaw=0.48, pitch=0.12,
                      bg=(18, 28, 36, 255), center_y=1.11, scale_px=512.0 / 0.62,
                      uvs=mesh.uv, tex=mesh.albedo_np, normals=shifted_n)
    im = Image.fromarray(arr).convert("RGBA")
    ImageDraw.Draw(im).rounded_rectangle([4, 4, 507, 507], radius=48, outline=(222, 194, 126, 255), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def turnaround(mesh: LoadedGLB, out_path: Path, cy_off=0.0):
    views = [("正面", 0.0, 0.12), ("3/4", 0.62, 0.18), ("背面", math.pi, 0.16)]
    canvas = Image.new("RGB", (960, 430), (22, 27, 36))
    d = ImageDraw.Draw(canvas)
    f = font(22)
    for i, (label, yaw, pitch) in enumerate(views):
        arr = render_loaded(mesh, "Idle", 0.25, out_size=340, yaw=yaw, pitch=pitch)
        im = Image.fromarray(arr).convert("RGB").resize((320, 390), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 320, 36))
        d.text((i * 320 + 12, 6), label, font=f, fill=(240, 222, 156))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path)


def anims_sheet(mesh: LoadedGLB, out_path: Path):
    specs = [("Idle", 0.3), ("Move", 0.22), ("Attack", 0.45), ("Cast", 0.65), ("Dead", 0.95)]
    canvas = Image.new("RGB", (1500, 400), (22, 27, 36))
    d = ImageDraw.Draw(canvas)
    f = font(21)
    for i, (clip, tt) in enumerate(specs):
        arr = render_loaded(mesh, clip, tt, out_size=320, yaw=0.5, pitch=0.24)
        im = Image.fromarray(arr).convert("RGB").resize((300, 360), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 300, 38))
        d.text((i * 300 + 10, 7), clip, font=f, fill=(240, 222, 156))
    out_path.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out_path)


def main():
    m_dir = ASSETS / "models" / "classes"
    w_dir = ASSETS / "models" / "weapons"
    p_dir = ASSETS / "previews" / "classes"
    w_prev = ASSETS / "previews" / "weapons"
    u_dir = ASSETS / "ui" / "portraits"
    for d in (m_dir, w_dir, p_dir, w_prev, u_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 1. Hunter hero
    rm_h = build_hunter()
    h_glb = m_dir / "hunter.glb"
    rm_h.save_glb(h_glb)
    meta = {
        "hunter": {
            "name_zh": "猎人",
            "model_kind": "hunter",
            "glb": "models/classes/hunter.glb",
            "icon": "ui/portraits/hunter.png",
            "icon_512": "ui/portraits/hunter_512.png",
            "unit_id": "unit.hero.hunter",
            "vertices": len(rm_h.geo.pos),
            "animations": list(rm_h.clips.keys()),
            "weapon_vertex_ranges": rm_h.weapon_ranges,
            "weapon_desc": "伦鲁迪洛尔·上古守护者的长弓 · 巨龙追猎者锁甲",
        }
    }
    h_mesh = LoadedGLB(h_glb)
    hunter_portrait(h_mesh, meta["hunter"], u_dir / "hunter_512.png", size=512)
    hunter_portrait(h_mesh, meta["hunter"], u_dir / "hunter.png", size=256)
    turnaround(h_mesh, p_dir / "hunter_turnaround.png")
    anims_sheet(h_mesh, p_dir / "hunter_anims.png")
    print(f"[OK] hunter: {meta['hunter']['vertices']} verts", flush=True)

    # 2. Frostsaber companion pet
    rm_p = build_hunter_pet()
    p_glb = m_dir / "hunter_pet.glb"
    rm_p.save_glb(p_glb)
    p_mesh = LoadedGLB(p_glb)
    meta["hunter_pet"] = {
        "name_zh": "霜刃战宠",
        "model_kind": "hunter_pet",
        "glb": "models/classes/hunter_pet.glb",
        "icon": "ui/portraits/hunter_pet.png",
        "icon_512": "ui/portraits/hunter_pet_512.png",
        "unit_id": "unit.hunter.wolf_pet",
        "vertices": len(rm_p.geo.pos),
        "animations": list(rm_p.clips.keys()),
    }
    pet_portrait(p_mesh, u_dir / "hunter_pet_512.png", size=512)
    pet_portrait(p_mesh, u_dir / "hunter_pet.png", size=256)
    turnaround(p_mesh, p_dir / "hunter_pet_turnaround.png")
    anims_sheet(p_mesh, p_dir / "hunter_pet_anims.png")
    print(f"[OK] hunter_pet: {meta['hunter_pet']['vertices']} verts", flush=True)

    # 3. Standalone Rhok'delar longbow weapon model
    rm_w = build_rhokdelar_standalone()
    w_glb = w_dir / "rhokdelar.glb"
    rm_w.save_glb(w_glb)
    w_mesh = LoadedGLB(w_glb)
    meta["rhokdelar"] = {
        "name_zh": "伦鲁迪洛尔·上古守护者的长弓",
        "glb": "models/weapons/rhokdelar.glb",
        "item_id": "item.class.rhokdelar",
        "vertices": len(rm_w.geo.pos),
        "animations": list(rm_w.clips.keys()),
    }
    for sz, out_p in ((512, w_prev / "rhokdelar_512.png"), (256, w_prev / "rhokdelar.png")):
        pos, nrm = w_mesh.pose("Idle", 0.0)
        arr = render_mesh(pos, w_mesh.col, w_mesh.idx.reshape(-1, 3), out_size=512, yaw=0.85, pitch=0.08,
                          bg=(16, 32, 26, 255), center_y=0.0, scale_px=512.0 / 3.15,
                          uvs=w_mesh.uv, tex=w_mesh.albedo_np, normals=nrm)
        im = Image.fromarray(arr).convert("RGBA").resize((sz, sz), Image.Resampling.LANCZOS)
        im.save(out_p)
    print(f"[OK] rhokdelar: {meta['rhokdelar']['vertices']} verts", flush=True)

    # Merge into class_model_meta.json (preserving existing 8 classes)
    cm_path = m_dir / "class_model_meta.json"
    all_meta = json.loads(cm_path.read_text(encoding="utf-8")) if cm_path.exists() else {}
    all_meta.update(meta)
    cm_path.write_text(json.dumps(all_meta, indent=2, ensure_ascii=False), encoding="utf-8")

    # Overview card sheet (hunter + pet + weapon)
    ov = Image.new("RGB", (1400, 640), (18, 26, 24))
    d = ImageDraw.Draw(ov)
    cards = [
        ("猎人 · 巨龙追猎者 + 伦鲁迪洛尔", u_dir / "hunter.png", p_dir / "hunter_turnaround.png"),
        ("霜刃战宠 · 猎人召唤伙伴", u_dir / "hunter_pet.png", p_dir / "hunter_pet_turnaround.png"),
    ]
    for i, (title, pp, tp) in enumerate(cards):
        x0 = i * 460 + 16
        d.rounded_rectangle([x0, 16, x0 + 440, 620], radius=18, fill=(26, 40, 34), outline=(132, 204, 22), width=3)
        pt = Image.open(pp).convert("RGBA").resize((132, 132), Image.Resampling.LANCZOS)
        ov.paste(pt, (x0 + 16, 30), pt)
        d.text((x0 + 160, 56), title.split(" · ")[0], font=font(28), fill=(248, 224, 146))
        d.text((x0 + 160, 98), title.split(" · ")[1], font=font(17), fill=(186, 220, 196))
        body = Image.open(tp).convert("RGB").crop((320, 36, 640, 426))
        ov.paste(body, (x0 + 68, 176))
        d.text((x0 + 24, 562), "锁甲精通 · 敏捷 · 集中值", font=font(18), fill=(196, 236, 168))
    x0 = 944
    d.rounded_rectangle([x0, 16, x0 + 440, 620], radius=18, fill=(26, 40, 34), outline=(234, 179, 8), width=3)
    wim = Image.open(w_prev / "rhokdelar_512.png").convert("RGBA").resize((360, 480), Image.Resampling.LANCZOS)
    ov.paste(wim, (x0 + 40, 90), wim)
    d.text((x0 + 28, 32), "伦鲁迪洛尔（橙弓）", font=font(26), fill=(248, 224, 146))
    d.text((x0 + 28, 580), "独立 GLB 武器模型 · 3D 预览", font=font(18), fill=(232, 214, 170))
    ov.save(ASSETS / "previews" / "hunter_overview.png")
    print("[OK] Wrote previews/hunter_overview.png", flush=True)


if __name__ == "__main__":
    main()
