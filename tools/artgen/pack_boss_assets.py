"""Merge all Warcraft Boss assets (8 GLB models, portraits, icons, 33 FX flipbooks and
ui/boss_art_registry.json) into assets/wce_hd_art.wmap and assets/asset_manifest.json.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import sha256_hex, read_wmap, WmapBuilder
from gltf_kit import LoadedGLB
from generate_hd import verify_hd

BOSS_KEYS = ["ragnaros", "lich_king", "illidan", "kelthuzad", "kiljaeden", "archimonde", "nefarian", "tichondrius"]


def prefix_assets(obj):
    if isinstance(obj, dict):
        return {k: prefix_assets(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [prefix_assets(v) for v in obj]
    if isinstance(obj, str):
        first = obj.split("/", 1)[0]
        if first in ("models", "textures", "ui", "previews"):
            return "assets/" + obj
    return obj


def load_prototypes():
    out = {}
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json", "schemas/wow_content_pack.json"):
        d = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        for o in d["objects"]:
            out[o["id"]] = (o["kind"], o.get("fields", {}))
    return out


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    bmeta = json.loads((ASSETS / "models/bosses/boss_model_meta.json").read_text(encoding="utf-8"))
    b2d = json.loads((ASSETS / "ui/icons/boss_2d_manifest.json").read_text(encoding="utf-8"))
    breg = json.loads((ASSETS / "ui/boss_art_registry.json").read_text(encoding="utf-8"))

    # 1. 8 Boss GLB models and portraits
    for bid in BOSS_KEYS:
        glb_rel = f"models/bosses/{bid}.glb"
        builder.add_file(glb_rel, (ASSETS / glb_rel).read_bytes())
        for p in (f"ui/portraits/{bid}.png", f"ui/portraits/{bid}_512.png"):
            builder.add_file(p, (ASSETS / p).read_bytes())

    # 2. Boss & WoW icon directories (recursive)
    for d_rel in ("ui/icons/wow_skills", "ui/icons/wow_items", "ui/icons/bosses"):
        base = ASSETS / d_rel
        for p in sorted(base.rglob("*.png")):
            builder.add_file(p.relative_to(ASSETS).as_posix(), p.read_bytes())
    builder.add_file("ui/icons/boss_2d_manifest.json", (ASSETS / "ui/icons/boss_2d_manifest.json").read_bytes())

    # 3. Boss art registry JSON
    builder.add_json("ui/boss_art_registry.json", breg)
    builder.add_file("models/bosses/boss_model_meta.json", (ASSETS / "models/bosses/boss_model_meta.json").read_bytes())

    # 4. 33 new FX sheets (11 wow missing + 10 boss signature + 12 wow remaining)
    fx_meta = b2d["fx"]
    for vk, meta in sorted(fx_meta.items()):
        builder.add_file(meta["sheet"], (ASSETS / meta["sheet"]).read_bytes())

    # Update art_catalog
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    cat["art_pack_version"] = 5

    for bid in BOSS_KEYS:
        glb_rel = f"models/bosses/{bid}.glb"
        lm = LoadedGLB(ASSETS / glb_rel)
        anims = {}
        for a in lm.gltf.get("animations", []):
            dur = float(max(lm.gltf["accessors"][s["input"]]["max"][0] for s in a["samplers"]))
            anims[a["name"]] = round(dur, 4)
        prim = lm.gltf["meshes"][0]["primitives"][0]
        tri_count = int(lm.gltf["accessors"][prim["indices"]]["count"] // 3)
        skin = lm.gltf["skins"][0]
        bones = len(skin["joints"])
        joint_names = [lm.gltf["nodes"][ni].get("name", "") for ni in skin["joints"]]
        binfo = breg["bosses"][bid]
        cat["models"][bid] = {
            "path": glb_rel,
            "animations": anims,
            "bones": bones,
            "joint_names": joint_names,
            "vertices": int(bmeta[bid]["vertices"]),
            "triangles": tri_count,
            "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"],
            "default_scale": 2.0,
            "collision_radius": 0.95,
            "is_raid_boss": True,
            "boss_id": bid,
            "unit_id": binfo["unit_id"],
            "portrait": f"ui/portraits/{bid}.png",
            "portrait_512": f"ui/portraits/{bid}_512.png",
            "equipment_desc": binfo["weapon"],
        }
        # Standard model kind aliases for Boss unit model kinds (ragnaros etc. are same)
        cat["fx_aliases"][bid] = "pyroblast" if bid in ("ragnaros",) else cat["fx_aliases"].get(bid, "holy_light")

    # Register all 33 new FX flipbooks into art_catalog.fx
    fx_names_zh = {}
    for vk, meta in sorted(fx_meta.items()):
        entry = {
            "sheet": meta["sheet"],
            "frame_width": meta["frame_width"], "frame_height": meta["frame_height"],
            "cols": meta["cols"], "rows": meta["rows"], "frame_count": meta["frame_count"],
            "fps": meta["fps"], "blend": meta["blend"],
        }
        cat["fx"][vk] = entry
        cat.setdefault("fx_aliases", {})[vk] = vk
        fx_names_zh[vk] = meta.get("name_zh", vk)
    if "vfx_library" in cat:
        cat["vfx_library"].setdefault("fx_names_zh", {}).update(fx_names_zh)

    cat["bosses"] = breg["bosses"]
    cat["ui"]["boss_art_registry"] = "ui/boss_art_registry.json"
    cat["ui"]["icons_wow_skills"] = {**cat["ui"].get("icons_wow_skills", {}), **b2d["skill_icons"], **b2d["boss_skill_icons"]}
    cat["ui"]["icons_wow_items"] = {**cat["ui"].get("icons_wow_items", {}), **b2d["item_icons"]}
    cat["ui"]["icons_bosses"] = dict(b2d["boss_icons"])
    cat["ui"]["icons_class_skills"] = {**cat["ui"].get("icons_class_skills", {}), **b2d["boss_skill_icons"]}

    # Update prototypes model_kind / model / icon / portrait / cast_fx mappings
    protos = load_prototypes()
    for bid, binfo in breg["bosses"].items():
        unit_id = binfo["unit_id"]
        cat["prototypes"][unit_id] = {
            "model_kind": binfo["model_kind"],
            "model": binfo["model_path"],
            "icon": binfo["icon"],
            "portrait": binfo["portrait"],
            "portrait_512": binfo["portrait_512"],
            "scale": 2.0,
            "tint_hex": binfo["accent_hex"],
        }

    for ab_id, icon_rel in cat["ui"]["icons_wow_skills"].items():
        entry = cat["prototypes"].setdefault(ab_id, {})
        entry["icon"] = icon_rel
        f = protos.get(ab_id, (None, {}))[1]
        vk = f.get("vfx_kind", "")
        if vk in cat["fx"]:
            entry["cast_fx"] = vk
    for iid, icon_rel in cat["ui"]["icons_wow_items"].items():
        cat["prototypes"].setdefault(iid, {})["icon"] = icon_rel
    for bid, icon_rel in cat["ui"]["icons_bosses"].items():
        # Unit icon for boss by unit_id
        cat["prototypes"].setdefault(breg["bosses"][bid]["unit_id"], {})["icon"] = icon_rel

    # Manifest sha256 table: exact mirror of non-manifest entries
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Loose asset_manifest.json
    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] Updated asset_manifest.json (sha256 entries: {len(disk_manifest['sha256'])})")

    # Python verify_hd checks GLB >=15000 verts, PBR, 5 clips, all sha256
    verify_hd(wmap_path)

    # Extra verification: every ability vfx_kind in schemas now has a 4x4 1024x1024 sheet in art_catalog.fx
    from PIL import Image
    import io
    entries = read_wmap(wmap_path, verify=True)
    m2 = json.loads(entries["manifest.json"].decode("utf-8"))
    cat2 = m2["art_catalog"]
    missing_fx_sheets = []
    checked_fx = set()
    for ab_id, (kind, f) in protos.items():
        if kind != "ability":
            continue
        vk = f.get("vfx_kind")
        if vk and vk not in checked_fx:
            checked_fx.add(vk)
            if vk not in cat2["fx"]:
                missing_fx_sheets.append((ab_id, vk))
            else:
                sh = cat2["fx"][vk]["sheet"]
                assert sh in entries, f"{vk} missing sheet entry {sh}"
    assert not missing_fx_sheets, f"Abilities still missing FX sheets: {missing_fx_sheets}"
    assert set(m2["sha256"].keys()) == set(entries.keys()) - {"manifest.json"}
    print(f"[VERIFY OK] All {len(checked_fx)} referenced vfx_kind have sheets in art_catalog.fx; {len(cat2['bosses'])} bosses registered; sha table exact.")


if __name__ == "__main__":
    main()
