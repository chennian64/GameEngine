"""Merge Hunter class art assets into assets/wce_hd_art.wmap, assets/asset_manifest.json and art_catalog.

Preserves existing entries and WMAP v1 format; updates art_catalog.models.hunter, pet/weapon model tables,
classes.hunter, sets, talent_graph, prototypes and fx tables. Keeps class_art_registry.json (8 classes)
untouched so native checks on it continue to pass; hunter registry is a separate ui/hunter_art_registry.json.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, sha256_hex, read_wmap
from gltf_kit import LoadedGLB
from generate_hd import verify_hd

FX_NAMES_ZH = {
    "hunter_aimed_shot": "瞄准射击",
    "hunter_multi_shot": "多重射击",
    "hunter_freezing_trap": "冰冻陷阱",
    "hunter_call_pet": "召唤战宠",
    "hunter_bestial_wrath": "狂野怒火",
    "hunter_disengage": "逃脱风旋",
}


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


def model_info(glb_rel, vertices, extra=None):
    lm = LoadedGLB(ASSETS / glb_rel)
    anims = {}
    for a in lm.gltf.get("animations", []):
        dur = float(max(lm.gltf["accessors"][s["input"]]["max"][0] for s in a["samplers"]))
        anims[a["name"]] = round(dur, 4)
    prim = lm.gltf["meshes"][0]["primitives"][0]
    tri_count = int(lm.gltf["accessors"][prim["indices"]]["count"] // 3)
    skin = lm.gltf["skins"][0]
    joint_names = [lm.gltf["nodes"][ni].get("name", "") for ni in skin["joints"]]
    info = {
        "path": glb_rel,
        "animations": anims,
        "bones": len(skin["joints"]),
        "joint_names": joint_names,
        "vertices": int(vertices),
        "triangles": tri_count,
        "has_pbr_textures": True,
        "embedded_textures": ["baseColor", "metallicRoughness"],
    }
    if extra:
        info.update(extra)
    return info


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    hreg = json.loads((ASSETS / "ui/hunter_art_registry.json").read_text(encoding="utf-8"))
    fx_manifest = json.loads((ASSETS / "textures/fx/hunter_vfx_manifest.json").read_text(encoding="utf-8"))["fx"]
    cm_meta = json.loads((ASSETS / "models/classes/class_model_meta.json").read_text(encoding="utf-8"))

    # 1. Models & portraits
    for rel in (
        "models/classes/hunter.glb",
        "models/classes/hunter_pet.glb",
        "models/weapons/rhokdelar.glb",
        "models/classes/class_model_meta.json",
        "ui/portraits/hunter.png", "ui/portraits/hunter_512.png",
        "ui/portraits/hunter_pet.png", "ui/portraits/hunter_pet_512.png",
    ):
        builder.add_file(rel, (ASSETS / rel).read_bytes())

    # 2. Icons: hunter skill/item dirs + specific talent/set/emblem files
    for d_rel in ("ui/icons/hunter_skills", "ui/icons/hunter_items"):
        for p in sorted((ASSETS / d_rel).rglob("*.png")):
            builder.add_file(p.relative_to(ASSETS).as_posix(), p.read_bytes())
    for p_rel in (
        "ui/icons/talents/t_hunter_mm.png", "ui/icons/talents/t_hunter_mm_256.png",
        "ui/icons/talents/t_hunter_bm.png", "ui/icons/talents/t_hunter_bm_256.png",
        "ui/icons/sets/dragonstalker.png", "ui/icons/classes/hunter_emblem.png",
    ):
        builder.add_file(p_rel, (ASSETS / p_rel).read_bytes())

    # 3. FX sheets and manifests
    for vk, meta in sorted(fx_manifest.items()):
        builder.add_file(meta["sheet"], (ASSETS / meta["sheet"]).read_bytes())
    builder.add_file("textures/fx/hunter_vfx_manifest.json",
                     (ASSETS / "textures/fx/hunter_vfx_manifest.json").read_bytes())
    builder.add_json("ui/hunter_art_registry.json", hreg)

    # 4. Update art_catalog inside package manifest
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    cat["art_pack_version"] = 6

    # Main hunter model in models (passes verify_hd >=15000 verts + 5 clips + PBR)
    cat["models"]["hunter"] = model_info("models/classes/hunter.glb", cm_meta["hunter"]["vertices"], {
        "default_scale": 1.0,
        "collision_radius": 0.45,
        "hero_class": "hunter",
        "unit_id": "unit.hero.hunter",
        "portrait": "ui/portraits/hunter.png",
        "portrait_512": "ui/portraits/hunter_512.png",
        "equipment_desc": "伦鲁迪洛尔长弓 · 巨龙追猎者锁甲",
    })
    # Pet and standalone weapon live in dedicated tables (smaller vertex budget, still 5 clips + PBR)
    cat.setdefault("pets", {})["hunter_pet"] = model_info("models/classes/hunter_pet.glb", cm_meta["hunter_pet"]["vertices"], {
        "default_scale": 0.92,
        "unit_id": "unit.hunter.wolf_pet",
        "model_kind": "hunter_pet",
        "portrait": "ui/portraits/hunter_pet.png",
        "portrait_512": "ui/portraits/hunter_pet_512.png",
        "summoned_by": "ability.hunter.call_pet",
    })
    cat.setdefault("weapon_models", {})["rhokdelar"] = model_info("models/weapons/rhokdelar.glb", cm_meta["rhokdelar"]["vertices"], {
        "item_id": "item.class.rhokdelar",
        "preview": "previews/weapons/rhokdelar_512.png",
    })

    # art_catalog.fx for the 6 hunter flipbooks
    for vk, meta in sorted(fx_manifest.items()):
        cat["fx"][vk] = {
            "sheet": meta["sheet"],
            "frame_width": meta["frame_width"],
            "frame_height": meta["frame_height"],
            "cols": meta["cols"],
            "rows": meta["rows"],
            "frame_count": meta["cols"] * meta["rows"],
            "fps": meta["fps"],
            "blend": "additive",
        }
        cat.setdefault("fx_aliases", {})[vk] = vk
    cat.setdefault("vfx_library", {}).setdefault("fx_names_zh", {}).update(FX_NAMES_ZH)

    # classes.hunter (structured identically to mage entry so generic class UI code can consume it)
    hc = hreg["classes"]["hunter"]
    tal_nodes = [
        {
            "id": "talent.hunter.marksmanship", "name_zh": "精准射击专精（猎人专属）", "branch": "射击",
            "tier": 1, "max_rank": 3, "icon": hreg["talents"]["talent.hunter.marksmanship"]["icon"],
            "prereq": None, "pos": {"x": 0.5, "y": 0.22},
        },
        {
            "id": "talent.hunter.beast_mastery", "name_zh": "野兽控制狂怒（猎人专属）", "branch": "野兽控制",
            "tier": 2, "max_rank": 3, "icon": hreg["talents"]["talent.hunter.beast_mastery"]["icon"],
            "prereq": "talent.hunter.marksmanship", "pos": {"x": 0.5, "y": 0.72},
        },
    ]
    cat["classes"]["hunter"] = {
        "name_zh": hc["name_zh"],
        "hero_name_zh": hc["hero_name_zh"],
        "unit_id": hc["unit_id"],
        "model_kind": hc["model_kind"],
        "model_path": hc["model_path"],
        "icon": hc["icon"],
        "emblem": hc["emblem"],
        "portrait": hc["portrait"],
        "portrait_512": hc["portrait_512"],
        "accent_hex": hc["accent_hex"],
        "resource_type": hc["resource_type"],
        "armor_mastery": hc["armor_mastery"],
        "armor_mastery_text": hc["armor_mastery_text"],
        "armor_mastery_icon": hc["armor_mastery_icon"],
        "allowed_armor_classes": hc["allowed_armor_classes"],
        "damage_schools_text": hc["damage_schools_text"],
        "skills_qwer": hc["skills_qwer"],
        "equipment_combo": {
            "armor_set_name": hc["armor_set_name"],
            "armor_set_ids": hc["armor_set_ids"],
            "armor_item_ids": hc["armor_item_ids"],
            "armor_item_icons": [hreg["items"][i]["icon"] for i in hc["armor_item_ids"]],
            "weapon_set_name": hc["weapon_set_name"],
            "weapon_set_ids": hc["weapon_set_ids"],
            "weapon_item_ids": hc["weapon_item_ids"],
            "weapon_item_icons": [hreg["items"][i]["icon"] for i in hc["weapon_item_ids"]],
            "active_sets_together": hc["armor_set_ids"],
            "special_note": "",
        },
        "talent_tree": {
            "class_restriction": "hunter",
            "nodes": tal_nodes,
            "edges": [{"from": "talent.hunter.marksmanship", "to": "talent.hunter.beast_mastery",
                       "prereq_rule": "learn talent.hunter.marksmanship before talent.hunter.beast_mastery"}],
            "chain_text_zh": "精准射击专精 → 野兽控制狂怒",
        },
    }

    # Sets & talent graph entries
    cat["class_sets"]["set.class.dragonstalker"] = hreg["sets"]["set.class.dragonstalker"]
    for t_id, t_info in hreg["talents"].items():
        cat["talent_graph"][t_id] = {
            "icon": t_info["icon"],
            "icon_256": t_info["icon"].replace(".png", "_256.png"),
            "name_key": "str.tal.hun_mm" if "marksmanship" in t_id else "str.tal.hun_bm",
            "name_zh": t_info["name_zh"],
            "branch": "射击" if "marksmanship" in t_id else "野兽控制",
            "tier": 1 if "marksmanship" in t_id else 2,
            "max_rank": 3,
            "prereq_talent": "" if "marksmanship" in t_id else "talent.hunter.marksmanship",
            "class_restriction": "hunter",
        }

    # UI icon lookup maps (merge hunter abilities/items/talents/sets into shared maps)
    ui = cat["ui"]
    ui["hunter_art_registry"] = "ui/hunter_art_registry.json"
    ui.setdefault("icons_hunter_skills", {})
    for ab_id, s_info in hreg["skills"].items():
        ui["icons_class_skills"][ab_id] = s_info["icon"]
        ui["icons_hunter_skills"][ab_id] = s_info["icon"]
    for iid, i_info in hreg["items"].items():
        ui.setdefault("icons_items", {})[iid] = i_info["icon"]
    for t_id, t_info in hreg["talents"].items():
        ui.setdefault("icons_talents", {})[t_id] = t_info["icon"]
    ui.setdefault("icons_sets", {})["set.class.dragonstalker"] = "ui/icons/sets/dragonstalker.png"

    # Prototype metadata mapping
    protos_cat = cat["prototypes"]
    protos_cat["unit.hero.hunter"] = {
        "model_kind": "hunter", "model": "models/classes/hunter.glb", "icon": hc["icon"],
        "portrait": "ui/portraits/hunter.png", "portrait_512": "ui/portraits/hunter_512.png",
        "scale": 1.0, "tint_hex": "#84cc16",
    }
    protos_cat["unit.hunter.wolf_pet"] = {
        "model_kind": "hunter_pet", "model": "models/classes/hunter_pet.glb",
        "icon": "ui/portraits/hunter_pet.png", "portrait": "ui/portraits/hunter_pet.png",
        "portrait_512": "ui/portraits/hunter_pet_512.png",
    }
    for ab_id, vk in hreg["ability_vfx_kind"].items():
        protos_cat.setdefault(ab_id, {})["icon"] = hreg["skills"][ab_id]["icon"]
        protos_cat[ab_id]["cast_fx"] = vk
    for iid, i_info in hreg["items"].items():
        protos_cat.setdefault(iid, {})["icon"] = i_info["icon"]
    cat["pets"]["hunter_pet"]["model_kind"] = "hunter_pet"

    # Manifest sha256 table + save archive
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

    # Full verify_hd (SHA256, all GLBs in art_catalog.models have 5 clips, PBR, >=15k verts)
    verify_hd(wmap_path)

    # Check all ability vfx_kinds still have sheets
    entries = read_wmap(wmap_path, verify=True)
    m2 = json.loads(entries["manifest.json"].decode("utf-8"))
    cat2 = m2["art_catalog"]
    for vk in FX_NAMES_ZH:
        assert cat2["fx"][vk]["sheet"] in entries
    print(f"[VERIFY OK] Hunter models, pet, weapon, 6 FX sheets and {len(cat2['classes'])} classes registered.")


if __name__ == "__main__":
    main()
