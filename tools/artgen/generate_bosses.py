"""Build all 8 Warcraft raid Boss 3D models, bust portraits and preview sheets."""
from __future__ import annotations

import json
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFont

from gltf_kit import LoadedGLB, render_loaded, render_mesh
from boss_models import BOSS_BUILDERS

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"

BOSS_INFO = {
    "ragnaros": {
        "name_zh": "炎魔拉格纳罗斯", "short_zh": "拉格纳罗斯", "title_zh": "火焰领主 · 熔火之心主宰",
        "unit_id": "unit.wow.ragnaros", "accent": (255, 96, 24),
        "weapon": "萨弗拉斯·熔火之锤", "desc": "熔岩黑曜躯干、烈焰冠冕与熔火之锤",
        "window": (0.42, 0.84, 0.18),
    },
    "lich_king": {
        "name_zh": "巫妖王·阿尔萨斯", "short_zh": "巫妖王", "title_zh": "天灾军团之主 · 冰冠堡垒",
        "unit_id": "unit.wow.lich_king", "accent": (96, 206, 255),
        "weapon": "霜之哀伤", "desc": "统御头盔、冰蓝重甲与霜之哀伤符文剑",
        "window": (0.44, 0.86, 0.16),
    },
    "illidan": {
        "name_zh": "伊利丹·怒风", "short_zh": "伊利丹", "title_zh": "背叛者 · 黑暗神殿领主",
        "unit_id": "unit.wow.illidan", "accent": (96, 238, 96),
        "weapon": "埃辛诺斯战刃双持", "desc": "恶魔双翼、蒙眼绿焰与邪能双战刃",
        "window": (0.30, 0.68, 0.16),
    },
    "kelthuzad": {
        "name_zh": "大巫妖克尔苏加德", "short_zh": "克尔苏加德", "title_zh": "诅咒教派之主 · 纳克萨玛斯",
        "unit_id": "unit.boss.kelthuzad", "accent": (118, 214, 255),
        "weapon": "诅咒骨杖", "desc": "骨冠骷髅法袍、浮空骨珠与灵魂冰晶法杖",
        "window": (0.36, 0.74, 0.16),
    },
    "kiljaeden": {
        "name_zh": "欺诈者基尔加丹", "short_zh": "基尔加丹", "title_zh": "燃烧军团统帅 · 太阳之井",
        "unit_id": "unit.boss.kiljaeden", "accent": (224, 68, 52),
        "weapon": "萨格拉斯之眼权杖", "desc": "赤红魔躯、巨羊魔角、恶魔巨翼与邪眼权杖",
        "window": (0.40, 0.84, 0.18),
    },
    "archimonde": {
        "name_zh": "污染者阿克蒙德", "short_zh": "阿克蒙德", "title_zh": "军团毁灭者 · 海加尔山",
        "unit_id": "unit.boss.archimonde", "accent": (124, 255, 114),
        "weapon": "军团巨剑", "desc": "深渊重甲、骸骨肩甲、恶魔双翼与军团巨剑",
        "window": (0.38, 0.84, 0.18),
    },
    "nefarian": {
        "name_zh": "黑龙王子奈法利安", "short_zh": "奈法利安", "title_zh": "黑翼之巢主宰",
        "unit_id": "unit.boss.nefarian", "accent": (255, 136, 36),
        "weapon": "熔火黑龙巨剑", "desc": "黑龙鳞甲、熔火裂隙双翼与熔岩巨剑",
        "window": (0.32, 0.72, 0.16),
    },
    "tichondrius": {
        "name_zh": "恐惧魔王提克迪奥斯", "short_zh": "提克迪奥斯", "title_zh": "纳斯雷兹姆恐惧领主",
        "unit_id": "unit.boss.tichondrius", "accent": (168, 88, 224),
        "weapon": "收割灵魂战镰", "desc": "蝠翼魔躯、吸血鬼獠牙与收割灵魂战镰",
        "window": (0.38, 0.78, 0.16),
    },
}


def _font(size):
    try:
        return ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", size)
    except Exception:
        return ImageFont.load_default()


def make_boss_portrait(bid: str, mesh: LoadedGLB, meta_b: dict, out_path: Path, size=256):
    info = BOSS_INFO[bid]
    ov = {
        "Hips": (0, 0, 0), "Spine": (0, 0, 0), "Chest": (0, 0, 0), "Neck": (0, 0, 0),
        "Head": (0.03, -0.06, 0),
        "Arm_L": (-0.16, 0.12, 0.28), "Forearm_L": (-0.3, 0, 0.06), "Hand_L": (0, 0, 0),
        "Arm_R": (-0.16, -0.12, -0.28), "Forearm_R": (-0.3, 0, -0.06), "Hand_R": (0, 0, 0),
        "Clavicle_L": (0, -0.04, 0.03), "Clavicle_R": (0, 0.04, -0.03),
        "Wing_L_1": (-0.06, -0.08, 0.16), "Wing_L_2": (0, -0.06, 0.05),
        "Wing_R_1": (-0.06, 0.08, -0.16), "Wing_R_2": (0, 0.06, -0.05),
        "Thigh_L": (0, 0, 0.03), "Thigh_R": (0, 0, -0.03), "Shin_L": (0, 0, 0), "Shin_R": (0, 0, 0),
    }
    pos, nrm = mesh.pose("Idle", 0.0, override_rot=ov)
    hy_j = float(mesh.joint_world_pos("Head", "Idle", 0.0, override_rot=ov)[1])

    drop_v = np.zeros(len(mesh.pos0), dtype=bool)
    for v0, v1 in meta_b["weapon_vertex_ranges"]:
        drop_v[v0:v1] = True
    tris = mesh.idx.reshape(-1, 3)
    keep_idx = tris[~(drop_v[tris[:, 0]] | drop_v[tris[:, 1]] | drop_v[tris[:, 2]])].ravel()

    top_off, win_h, yaw = info["window"]
    center_y = (hy_j + top_off) - win_h * 0.5
    im_arr = render_mesh(pos, mesh.col, keep_idx, out_size=512, yaw=yaw, pitch=0.08,
                         bg=(24, 24, 34, 255), center_y=center_y, scale_px=512.0 / win_h,
                         uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    arr = np.asarray(im_arr).copy().astype(np.float32)
    yy, xx = np.mgrid[0:512, 0:512] / 511.0
    rr2 = (xx - 0.5) ** 2 + (yy - 0.48) ** 2
    glow = np.exp(-rr2 * 4.5)
    lum = arr[..., :3].mean(axis=-1) / 255.0
    bg_mask = np.clip(1.0 - lum * 2.4, 0.0, 1.0)
    tint = np.array(info["accent"], np.float32)
    arr[..., :3] = arr[..., :3] * (1 - 0.42 * bg_mask[..., None]) + tint[None, None, :] * (0.28 * bg_mask * glow)[..., None]
    vig = 1.0 - 0.24 * np.clip(rr2 * 2.0, 0, 1)
    arr[..., :3] *= vig[..., None]
    im = Image.fromarray(np.clip(arr, 0, 255).astype(np.uint8))
    draw = ImageDraw.Draw(im)
    draw.rounded_rectangle([4, 4, 507, 507], radius=48, outline=tuple(int(c) for c in (226, 182, 98)) + (255,), width=9)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path)


def make_turnaround(mesh: LoadedGLB, out_path: Path):
    views = [("正面", 0.0, 0.14), ("3/4", 0.62, 0.2), ("背面", 3.14159, 0.18)]
    canvas = Image.new("RGB", (320 * 3, 450), (22, 26, 36))
    d = ImageDraw.Draw(canvas)
    font = _font(22)
    for i, (label, yaw, pitch) in enumerate(views):
        arr = render_loaded(mesh, "Idle", 0.25, out_size=360, yaw=yaw, pitch=pitch)
        im = Image.fromarray(arr).convert("RGB").resize((320, 410), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 320, 36))
        d.text((i * 320 + 12, 6), label, font=font, fill=(244, 222, 150))
    canvas.save(out_path)


def make_anims_sheet(mesh: LoadedGLB, out_path: Path):
    specs = [("Idle", 0.3), ("Move", 0.22), ("Attack", 0.52), ("Cast", 0.65), ("Dead", 0.95)]
    canvas = Image.new("RGB", (300 * 5, 400), (22, 26, 36))
    d = ImageDraw.Draw(canvas)
    font = _font(21)
    for i, (clip, tt) in enumerate(specs):
        arr = render_loaded(mesh, clip, tt, out_size=320, yaw=0.52, pitch=0.3)
        im = Image.fromarray(arr).convert("RGB").resize((300, 360), Image.Resampling.LANCZOS)
        canvas.paste(im, (i * 300, 38))
        d.text((i * 300 + 10, 7), clip, font=font, fill=(244, 222, 150))
    canvas.save(out_path)


def make_overview():
    W, H = 4 * 410, 2 * 620
    canvas = Image.new("RGB", (W, H), (18, 22, 30))
    d = ImageDraw.Draw(canvas)
    f_t = _font(27)
    f_sub = _font(17)
    f_sm = _font(17)
    for i, bid in enumerate(BOSS_INFO):
        r, c = divmod(i, 4)
        x0, y0 = c * 410, r * 620
        info = BOSS_INFO[bid]
        col = info["accent"]
        d.rounded_rectangle([x0 + 10, y0 + 10, x0 + 400, y0 + 608], radius=20, fill=(30, 32, 44), outline=col, width=3)
        p_im = Image.open(ASSETS / "ui" / "portraits" / f"{bid}.png").convert("RGBA").resize((132, 132), Image.Resampling.LANCZOS)
        canvas.paste(p_im, (x0 + 24, y0 + 24), p_im)
        d.text((x0 + 168, y0 + 32), info["short_zh"], font=f_t, fill=(248, 226, 150))
        d.text((x0 + 168, y0 + 72), bid, font=f_sub, fill=(186, 198, 222))
        d.text((x0 + 168, y0 + 100), info["title_zh"][:10], font=_font(14), fill=col)

        body = Image.open(ASSETS / "previews" / "bosses" / f"{bid}_turnaround.png").convert("RGB")
        crop = body.crop((320, 36, 640, 446)).resize((316, 404), Image.Resampling.LANCZOS)
        canvas.paste(crop, (x0 + 47, y0 + 166))
        d.text((x0 + 24, y0 + 576), f"武器: {info['weapon']}", font=f_sm, fill=(238, 214, 166))
    out = ASSETS / "previews" / "boss_models_overview.png"
    canvas.save(out)
    print(f"[OK] Wrote {out}")


def build_all():
    models_dir = ASSETS / "models" / "bosses"
    prev_dir = ASSETS / "previews" / "bosses"
    portraits_dir = ASSETS / "ui" / "portraits"
    for d in (models_dir, prev_dir, portraits_dir):
        d.mkdir(parents=True, exist_ok=True)

    meta = {}
    for bid, builder in BOSS_BUILDERS.items():
        glb_path = models_dir / f"{bid}.glb"
        rm = builder()
        rm.save_glb(glb_path)
        weapon_ranges = rm.weapon_ranges
        n_verts = len(rm.geo.pos)

        mesh = LoadedGLB(glb_path)
        clips = {a["name"] for a in mesh.gltf.get("animations", [])}
        assert clips == {"Idle", "Move", "Attack", "Cast", "Dead"}, f"{bid} clips {clips}"
        assert "images" in mesh.gltf and len(mesh.gltf["images"]) >= 2

        meta[bid] = {
            "name_zh": BOSS_INFO[bid]["name_zh"],
            "unit_id": BOSS_INFO[bid]["unit_id"],
            "glb": f"models/bosses/{bid}.glb",
            "icon": f"ui/portraits/{bid}.png",
            "portrait": f"ui/portraits/{bid}.png",
            "portrait_512": f"ui/portraits/{bid}_512.png",
            "weapon": BOSS_INFO[bid]["weapon"],
            "vertices": n_verts,
            "weapon_vertex_ranges": weapon_ranges,
            "animations": sorted(clips),
        }
        make_boss_portrait(bid, mesh, meta[bid], portraits_dir / f"{bid}_512.png", size=512)
        make_boss_portrait(bid, mesh, meta[bid], portraits_dir / f"{bid}.png", size=256)
        make_turnaround(mesh, prev_dir / f"{bid}_turnaround.png")
        make_anims_sheet(mesh, prev_dir / f"{bid}_anims.png")
        print(f"[OK] {bid} ({BOSS_INFO[bid]['name_zh']}): {n_verts} verts, {glb_path.stat().st_size/1048576:.2f} MB", flush=True)

    (models_dir / "boss_model_meta.json").write_text(json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8")
    make_overview()


if __name__ == "__main__":
    build_all()
