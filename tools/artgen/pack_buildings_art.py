"""Incrementally pack the new building & NPC art into the HD art pack.

Mirrors `pack_world_art.py`: reads the existing `assets/wce_hd_art.wmap`, adds only the entries this
batch owns (structure/NPC GLBs, portraits, unit icons, thumbnails, preview sheets), merges the new
catalog sections, rewrites the SHA-256 table and both the archive and the loose manifest, then runs
`verify_hd`.

Usage:
  python tools/artgen/pack_buildings_art.py
"""
from __future__ import annotations

import json
import sys
import time
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from gltf_kit import LoadedGLB, render_loaded  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402
from generate_hd import make_hd_portrait, verify_hd  # noqa: E402
from textures import make_icon  # noqa: E402
import buildings  # noqa: E402

# prototype id -> model kind (also written back into the schema by patch_proto_models.py)
PROTO_MODEL_KINDS = buildings.PROTO_MODEL_KINDS

ICON_BG = {
    "town_hall": ((78, 96, 150), (24, 30, 56)),
    "barracks": ((140, 60, 54), (44, 18, 16)),
    "farm": ((104, 126, 52), (32, 42, 16)),
    "gold_mine": ((148, 118, 40), (48, 36, 10)),
    "goblin_shop": ((52, 128, 96), (16, 44, 32)),
    "blacksmith": ((132, 92, 52), (44, 26, 12)),
    "quartermaster": ((66, 96, 148), (20, 30, 52)),
    "peasant": ((128, 106, 62), (42, 32, 16)),
    "quest_elder": ((86, 104, 160), (26, 30, 54)),
}


def draw_structure_icon(d, S, kind):
    white = (240, 244, 252, 255)
    gold = (238, 198, 96, 255)
    dark = (28, 30, 38, 255)
    steel = (206, 214, 228, 255)

    def rbox(box, fill, r=14, outline=None, w=6):
        d.rounded_rectangle([v * S for v in box], radius=r, fill=fill, outline=outline, width=w)

    if kind == "town_hall":
        d.rectangle([S * 0.22, S * 0.46, S * 0.78, S * 0.84], fill=white, outline=dark, width=6)
        d.polygon([(S * 0.16, S * 0.47), (S * 0.5, S * 0.26), (S * 0.84, S * 0.47)], fill=gold, outline=dark)
        d.rectangle([S * 0.45, S * 0.58, S * 0.55, S * 0.84], fill=dark)
        d.rectangle([S * 0.62, S * 0.12, S * 0.66, S * 0.3], fill=gold)
        d.polygon([(S * 0.66, S * 0.12), (S * 0.82, S * 0.18), (S * 0.66, S * 0.24)], fill=(206, 72, 64, 255))
    elif kind == "barracks":
        for sx in (-1, 1):
            d.line([(S * (0.5 - sx * 0.22), S * 0.78), (S * (0.5 + sx * 0.18), S * 0.24)], fill=steel, width=22)
            d.line([(S * (0.5 - sx * 0.12), S * 0.5), (S * (0.5 + sx * 0.04), S * 0.5)], fill=gold, width=12)
        d.arc([S * 0.24, S * 0.42, S * 0.76, S * 0.94], 180, 360, fill=gold, width=14)
    elif kind == "farm":
        for i in range(3):
            x = S * (0.32 + i * 0.18)
            d.line([(x, S * 0.82), (x, S * 0.42)], fill=(198, 166, 88, 255), width=14)
            for k in range(3):
                y = S * (0.42 + k * 0.1)
                d.line([(x, y), (x - S * 0.07, y - S * 0.08)], fill=(232, 204, 120, 255), width=9)
                d.line([(x, y), (x + S * 0.07, y - S * 0.08)], fill=(232, 204, 120, 255), width=9)
        d.line([(S * 0.18, S * 0.84), (S * 0.82, S * 0.84)], fill=(104, 76, 44, 255), width=12)
    elif kind == "gold_mine":
        d.line([(S * 0.24, S * 0.74), (S * 0.66, S * 0.32)], fill=(150, 108, 62, 255), width=18)
        d.line([(S * 0.46, S * 0.52), (S * 0.78, S * 0.46)], fill=white, width=20)
        d.line([(S * 0.46, S * 0.52), (S * 0.34, S * 0.26)], fill=white, width=14)
        for (cx, cy, r) in ((0.66, 0.7, 0.08), (0.78, 0.62, 0.05), (0.58, 0.78, 0.04)):
            d.ellipse([S * (cx - r), S * (cy - r), S * (cx + r), S * (cy + r)], fill=gold, outline=dark)
    elif kind == "goblin_shop":
        for i in range(4):
            x0 = S * (0.2 + i * 0.15)
            d.rectangle([x0, S * 0.3, x0 + S * 0.15, S * 0.42],
                        fill=(64, 154, 104, 255) if i % 2 == 0 else (232, 198, 96, 255))
        d.rectangle([S * 0.24, S * 0.46, S * 0.76, S * 0.6], fill=(126, 92, 56, 255))
        d.ellipse([S * 0.36, S * 0.62, S * 0.64, S * 0.9], fill=gold, outline=dark, width=6)
        d.ellipse([S * 0.46, S * 0.72, S * 0.54, S * 0.8], fill=dark)
    elif kind == "blacksmith":
        d.polygon([(S * 0.2, S * 0.5), (S * 0.4, S * 0.44), (S * 0.4, S * 0.62), (S * 0.2, S * 0.6)], fill=steel, outline=dark)
        d.rectangle([S * 0.38, S * 0.46, S * 0.62, S * 0.56], fill=steel, outline=dark)
        d.polygon([(S * 0.56, S * 0.6), (S * 0.78, S * 0.54), (S * 0.78, S * 0.66), (S * 0.56, S * 0.7)], fill=steel, outline=dark)
        d.rectangle([S * 0.44, S * 0.7, S * 0.56, S * 0.84], fill=(110, 78, 46, 255))
        d.line([(S * 0.66, S * 0.62), (S * 0.86, S * 0.26)], fill=(150, 108, 62, 255), width=14)
        d.rectangle([S * 0.8, S * 0.2, S * 0.92, S * 0.3], fill=steel, outline=dark)
    elif kind == "quartermaster":
        d.rectangle([S * 0.22, S * 0.52, S * 0.5, S * 0.8], fill=(150, 112, 66, 255), outline=dark, width=6)
        d.rectangle([S * 0.5, S * 0.6, S * 0.78, S * 0.8], fill=(166, 126, 74, 255), outline=dark, width=6)
        d.rectangle([S * 0.36, S * 0.28, S * 0.64, S * 0.5], fill=(150, 112, 66, 255), outline=dark, width=6)
        for yy in (0.36, 0.6):
            d.line([(S * 0.22, S * yy), (S * 0.78, S * yy)], fill=gold, width=6)
    elif kind == "water_elemental":
        d.ellipse([S * 0.14, S * 0.7, S * 0.86, S * 0.94], fill=(44, 108, 178, 255), outline=(150, 214, 250, 255), width=5)
        for i, yy in enumerate((0.78, 0.85)):
            d.arc([S * (0.2 + i * 0.06), S * yy, S * (0.8 - i * 0.06), S * (yy + 0.1)], 200, 340,
                  fill=(206, 238, 252, 255), width=7)
        d.polygon([(S * 0.5, S * 0.12), (S * 0.72, S * 0.46), (S * 0.62, S * 0.66), (S * 0.38, S * 0.66),
                   (S * 0.28, S * 0.46)], fill=(72, 168, 232, 255), outline=(206, 238, 252, 255))
        d.ellipse([S * 0.44, S * 0.42, S * 0.56, S * 0.54], fill=(196, 246, 255, 255))
    elif kind == "treant":
        d.rectangle([S * 0.44, S * 0.42, S * 0.56, S * 0.9], fill=(96, 68, 42, 255), outline=dark, width=5)
        d.line([(S * 0.2, S * 0.34), (S * 0.44, S * 0.52)], fill=(96, 68, 42, 255), width=14)
        d.line([(S * 0.8, S * 0.34), (S * 0.56, S * 0.52)], fill=(96, 68, 42, 255), width=14)
        for (cx, cy, r) in ((0.5, 0.24, 0.2), (0.3, 0.32, 0.13), (0.7, 0.32, 0.13)):
            d.ellipse([S * (cx - r), S * (cy - r), S * (cx + r), S * (cy + r)], fill=(70, 138, 58, 255),
                      outline=(44, 96, 44, 255), width=4)
        for sx in (-1, 1):
            d.ellipse([S * (0.46 + sx * 0.05), S * 0.44, S * (0.5 + sx * 0.05), S * 0.5], fill=(176, 246, 130, 255))
    elif kind == "peasant":
        d.line([(S * 0.34, S * 0.86), (S * 0.5, S * 0.2)], fill=(150, 108, 62, 255), width=14)
        for i in range(3):
            d.line([(S * (0.42 + i * 0.08), S * 0.26), (S * (0.38 + i * 0.08), S * 0.14)], fill=steel, width=8)
        d.arc([S * 0.36, S * 0.32, S * 0.92, S * 0.7], 200, 340, fill=(214, 186, 108, 255), width=16)
    else:  # quest_elder
        d.line([(S * 0.5, S * 0.86), (S * 0.5, S * 0.24)], fill=(150, 108, 62, 255), width=14)
        d.ellipse([S * 0.4, S * 0.12, S * 0.6, S * 0.32], fill=(126, 210, 244, 255), outline=white, width=6)
        d.polygon([(S * 0.42, S * 0.44), (S * 0.58, S * 0.44), (S * 0.5, S * 0.72)], fill=(240, 240, 232, 255))
        d.arc([S * 0.34, S * 0.3, S * 0.66, S * 0.62], 200, 340, fill=gold, width=10)


def build_sheet(loaded, labels, out_path, cell=300):
    cols = 2
    rows = (len(loaded) + 1) // 2
    sheet = Image.new("RGB", (cols * cell * 2, rows * (cell + 26)), (20, 24, 32))
    d = ImageDraw.Draw(sheet)
    for i, (kind, lm) in enumerate(loaded.items()):
        is_char = kind in buildings.CHARACTER_BUILDERS or kind in buildings.SUMMON_BUILDERS
        im1 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=0.66, pitch=0.14 if is_char else 0.3, zoom=0.95)
        im2 = render_loaded(lm, "Idle", 0.2, out_size=cell, yaw=-0.8, pitch=0.1 if is_char else 0.22, zoom=0.95)
        r, c = divmod(i, cols)
        x0, y0 = c * cell * 2, r * (cell + 26)
        sheet.paste(Image.fromarray(im1), (x0, y0))
        sheet.paste(Image.fromarray(im2), (x0 + cell, y0))
        d.text((x0 + 8, y0 + cell + 6), labels.get(kind, kind), fill=(232, 238, 246))
    sheet.save(out_path)


def main():
    t0 = time.time()
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)
    pkg = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg["art_catalog"]
    structures = cat.setdefault("structures", {})
    characters = cat.setdefault("characters_extra", {})
    prototypes = cat.setdefault("prototypes", {})

    loaded = {}
    for group, registry, subdir, section in (
        ("structure", buildings.STRUCTURE_BUILDERS, "models/structures", structures),
        ("character", {**buildings.CHARACTER_BUILDERS, **buildings.SUMMON_BUILDERS}, "models/units",
         characters),
    ):
        for kind, build in registry.items():
            t1 = time.time()
            rm = build()
            rel = f"{subdir}/{kind}.glb"
            out = ASSETS / rel
            out.parent.mkdir(parents=True, exist_ok=True)
            rm.save_glb(out)
            builder.add_file(rel, out.read_bytes())
            lm = LoadedGLB(out)
            loaded[kind] = lm
            is_struct = group == "structure"
            # Elemental summons are non-biped (no Hand/Head rig) -> use the framed prop portrait.
            is_biped = not is_struct and kind not in ("water_elemental",)

            port = f"ui/portraits/{kind}.png"
            make_hd_portrait(lm, ASSETS / port, size=256, is_structure=is_struct or not is_biped, kind=kind)
            make_hd_portrait(lm, ASSETS / f"ui/portraits/{kind}_512.png", size=512,
                             is_structure=is_struct or not is_biped, kind=kind)
            for rel2 in (port, f"ui/portraits/{kind}_512.png"):
                builder.add_file(rel2, (ASSETS / rel2).read_bytes())

            thumb = f"previews/thumbs/{kind}.png"
            (ASSETS / thumb).parent.mkdir(parents=True, exist_ok=True)
            Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.65,
                                          pitch=0.3 if not is_biped else 0.14, zoom=0.94,
                                          bg=(22, 28, 38, 255))).save(ASSETS / thumb)
            builder.add_file(thumb, (ASSETS / thumb).read_bytes())

            icon = f"ui/icons/units/{kind}.png"
            bg = ICON_BG.get(kind, ((90, 96, 120), (28, 32, 44)))
            border = (214, 190, 126) if group == "structure" else (150, 200, 240)
            make_icon(kind, lambda d, S, kind=kind: draw_structure_icon(d, S, kind), bg[0], bg[1],
                      ASSETS / icon, border=border)
            builder.add_file(icon, (ASSETS / icon).read_bytes())

            section[kind] = {
                "path": rel,
                "category": buildings.STRUCTURE_CATEGORIES.get(kind, "npc"),
                "thumbnail": thumb,
                "portrait": port,
                "portrait_512": f"ui/portraits/{kind}_512.png",
                "icon": icon,
                "vertices": int(len(rm.geo.pos)),
                "triangles": int(len(rm.geo.indices) // 3),
                "bones": len(rm.joint_names),
                "joint_names": list(rm.joint_names),
                "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
                "default_scale": 1.0 if not is_struct else 1.0,
                "collision_radius": 0.5 if not is_struct else 1.2,
            }
            print(f"[{'STRUCT' if is_struct else 'CHAR'}] {kind:14s} {len(rm.geo.pos):6d} v "
                  f"{len(rm.geo.indices)//3:6d} t {out.stat().st_size/1024:6.0f} KiB {time.time()-t1:4.1f}s",
                  flush=True)

    # Point the prototypes at the new art
    for pid, kind in PROTO_MODEL_KINDS.items():
        entry = prototypes.setdefault(pid, {})
        entry["model_kind"] = kind
        entry["model"] = f"models/{'structures' if kind in buildings.STRUCTURE_BUILDERS else 'units'}/{kind}.glb"
        entry["portrait"] = f"ui/portraits/{kind}.png"
        entry["icon"] = f"ui/icons/units/{kind}.png"

    # Preview sheets
    struct_loaded = {k: v for k, v in loaded.items() if k in buildings.STRUCTURE_BUILDERS}
    char_loaded = {k: v for k, v in loaded.items() if k in buildings.CHARACTER_BUILDERS or k in buildings.SUMMON_BUILDERS}
    sheets = []
    p1 = ASSETS / "previews" / "buildings_overview.png"
    build_sheet(struct_loaded, buildings.STRUCTURE_LABELS, p1)
    sheets.append(p1)
    p2 = ASSETS / "previews" / "npcs_overview.png"
    build_sheet(char_loaded, buildings.STRUCTURE_LABELS, p2)
    sheets.append(p2)
    for p in sheets:
        builder.add_file(f"previews/{p.name}", p.read_bytes())

    # BGM loops referenced by the demo map's bgm_zones (town_peace / battle_epic)
    import audio_bgm
    bgm_dir = ASSETS / "audio" / "bgm"
    if not all((bgm_dir / f"{n}.wav").exists() for n in ("town_peace", "battle_epic")):
        audio_bgm.main()
    audio_meta = cat.setdefault("audio", {})
    for wav in sorted(bgm_dir.glob("*.wav")):
        rel = f"audio/bgm/{wav.name}"
        builder.add_file(rel, wav.read_bytes())
        audio_meta[wav.stem] = {"path": rel, "bytes": wav.stat().st_size, "loop": True}
        print(f"[BGM] packed {rel} ({wav.stat().st_size/1024:.0f} KiB)")

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg["sha256"] = dict(sorted(sha_table.items()))
    pkg["art_catalog"] = cat
    builder.add_json("manifest.json", pkg)
    info = builder.save(wmap_path)
    print(f"[WMAP] {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    disk_path = ASSETS / "asset_manifest.json"
    disk = json.loads(disk_path.read_text(encoding="utf-8"))

    def prefix(obj):
        if isinstance(obj, dict):
            return {k: prefix(v) for k, v in obj.items()}
        if isinstance(obj, list):
            return [prefix(v) for v in obj]
        if isinstance(obj, str) and obj.split("/", 1)[0] in ("models", "textures", "ui", "previews", "audio"):
            return "assets/" + obj
        return obj

    disk["art_catalog"] = prefix(cat)
    disk_sha = disk.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk["sha256"] = dict(sorted(disk_sha.items()))
    disk_path.write_text(json.dumps(disk, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[MANIFEST] {disk_path.name} sha256 entries: {len(disk['sha256'])}")

    verify_hd(wmap_path)
    print(f"[DONE] buildings + NPCs packed in {time.time()-t0:.1f}s")


if __name__ == "__main__":
    main()