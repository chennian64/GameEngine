"""Merge all 8 hero class art assets (3D GLBs, portraits, skill/talent/item/set/mastery icons, FX flipbooks,
and class_art_registry.json) into assets/wce_hd_art.wmap and assets/asset_manifest.json.

Preserves WMAP v1 binary format and root-relative virtual paths inside the archive, while keeping
`assets/`-prefixed paths in the loose-file asset_manifest.json (matching the pre-existing convention).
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

CLASSES = ["mage", "priest", "warrior", "rogue", "warlock", "paladin", "druid", "shaman"]

# Skill-specific vfx mapping for abilities that use spell_effect/self_buff instead of vfx_kind
DEFAULT_ABILITY_FX = {
    "ability.base.holy_light": "holy_light",
    "ability.base.battle_roar": "war_drums",
    "ability.class.chain_lightning": "impact_spark",
    "ability.class.frost_shock": "frost_nova",
    "ability.class.lava_burst": "fire_storm",
}


def prefix_assets(obj):
    """Convert root-relative virtual paths inside art_catalog into loose-file paths prefixed with assets/."""
    if isinstance(obj, dict):
        return {k: prefix_assets(v) for k, v in obj.items()}
    if isinstance(obj, list):
        return [prefix_assets(v) for v in obj]
    if isinstance(obj, str):
        first = obj.split("/", 1)[0]
        if first in ("models", "textures", "ui", "previews"):
            return "assets/" + obj
    return obj


def read_json(rel):
    return json.loads((ASSETS / rel).read_text(encoding="utf-8"))


def load_all_prototype_fields():
    protos = {}
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json"):
        d = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        for o in d["objects"]:
            protos[o["id"]] = (o["kind"], o.get("fields", {}))
    return protos


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    new_files = {}  # virtual root-relative path -> bytes

    # 1. 3D models and portraits
    meta_models = json.loads((ASSETS / "models/classes/class_model_meta.json").read_text(encoding="utf-8"))
    for cid in CLASSES:
        rel = f"models/classes/{cid}.glb"
        new_files[rel] = (ASSETS / rel).read_bytes()
        for p_rel in (f"ui/portraits/{cid}.png", f"ui/portraits/{cid}_512.png"):
            new_files[p_rel] = (ASSETS / p_rel).read_bytes()

    # 2. Class 2D icons (recursive over dedicated folders)
    icon_dirs = ["ui/icons/class_skills", "ui/icons/class_items", "ui/icons/classes",
                 "ui/icons/armor_mastery", "ui/icons/sets", "ui/icons/talents"]
    for d in icon_dirs:
        base = ASSETS / d
        for p in sorted(base.rglob("*.png")):
            rel = p.relative_to(ASSETS).as_posix()
            new_files[rel] = p.read_bytes()

    # 3. Registry JSON and model meta JSON
    new_files["ui/class_art_registry.json"] = (ASSETS / "ui/class_art_registry.json").read_bytes()
    new_files["models/classes/class_model_meta.json"] = (ASSETS / "models/classes/class_model_meta.json").read_bytes()

    # 4. FX sheets referenced by class registry
    reg = read_json("ui/class_art_registry.json")
    for vfx_key, sheet_rel in reg["fx_vfx_map"].items():
        new_files[sheet_rel] = (ASSETS / sheet_rel).read_bytes()

    for rel, data in new_files.items():
        builder.add_file(rel, data)

    # Build manifest art_catalog update
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    cat["art_pack_version"] = 3

    for cid in CLASSES:
        glb_rel = f"models/classes/{cid}.glb"
        lm = LoadedGLB(ASSETS / glb_rel)
        anims = {}
        for a in lm.gltf.get("animations", []):
            dur = float(max(lm.gltf["accessors"][s["input"]]["max"][0] for s in a["samplers"]))
            anims[a["name"]] = round(dur, 4)
        prim = lm.gltf["meshes"][0]["primitives"][0]
        tri_count = int(lm.gltf["accessors"][prim["indices"]]["count"] // 3)
        bones = len(lm.gltf["skins"][0]["joints"])
        joint_names = [lm.gltf["nodes"][ni].get("name", "") for ni in lm.gltf["skins"][0]["joints"]]
        cat["models"][cid] = {
            "path": glb_rel,
            "animations": anims,
            "bones": bones,
            "joint_names": joint_names,
            "vertices": int(meta_models[cid]["vertices"]),
            "triangles": tri_count,
            "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"],
            "default_scale": 1.25,
            "collision_radius": 0.5,
            "is_hero_class": True,
            "class_id": cid,
            "portrait": f"ui/portraits/{cid}.png",
            "portrait_512": f"ui/portraits/{cid}_512.png",
            "equipment_desc": meta_models[cid]["weapon_desc"],
        }

    # FX catalog: register all 9 class-used FX flipbooks (1024x1024, 4x4 of 256x256, 30fps, additive)
    for vfx_key, sheet_rel in sorted(reg["fx_vfx_map"].items()):
        cat["fx"][vfx_key] = {
            "sheet": sheet_rel,
            "frame_width": 256,
            "frame_height": 256,
            "cols": 4,
            "rows": 4,
            "frame_count": 16,
            "fps": 30,
            "blend": "additive",
        }
        cat.setdefault("fx_aliases", {})[vfx_key] = vfx_key
    cat["fx_aliases"].update({
        "fire": "fire_storm", "shadow": "shadow_bolt", "holy": "holy_light",
        "blink": "blink", "polymorph": "polymorph", "entangling_roots": "entangling_roots", "death": "death",
    })

    # Class catalog: embed the full class registry directly so consumers of .wmap can read manifest -> art_catalog -> classes
    cat["classes"] = reg["classes"]
    cat["armor_masteries"] = reg["armor_masteries"]
    cat["talent_graph"] = reg["talents"]
    cat["class_sets"] = reg["sets"]
    cat["ui"]["class_art_registry"] = "ui/class_art_registry.json"
    cat["ui"]["icons_class_skills"] = {
        k: v["icon"] for k, v in reg["skills"].items() if "icon" in v
    }
    cat["ui"]["icons_talents"] = {k: v["icon"] for k, v in reg["talents"].items() if "icon" in v}
    merged_icons_items = {k: v for k, v in cat["ui"].get("icons_items", {}).items() if v in builder.entries}
    merged_icons_items.update({k: v["icon"] for k, v in reg["items"].items() if "icon" in v and v["icon"] in builder.entries})
    cat["ui"]["icons_items"] = dict(sorted(merged_icons_items.items()))
    merged_icons_sets = {k: v for k, v in cat["ui"].get("icons_sets", {}).items() if v in builder.entries}
    merged_icons_sets.update({k: v["icon"] for k, v in reg["sets"].items() if "icon" in v and v["icon"] in builder.entries})
    cat["ui"]["icons_sets"] = dict(sorted(merged_icons_sets.items()))
    cat["ui"]["icons_armor_mastery"] = {k: v["icon"] for k, v in reg["armor_masteries"].items() if "icon" in v}

    # Prototypes mappings for ObjectDB ids
    protos_fields = load_all_prototype_fields()
    for cid in CLASSES:
        c = reg["classes"][cid]
        unit_id = c["unit_id"]
        cat["prototypes"][unit_id] = {
            "model_kind": cid,
            "model": f"models/classes/{cid}.glb",
            "icon": c["icon"],
            "portrait": c["portrait"],
            "portrait_512": c["portrait_512"],
            "scale": 1.25,
            "tint_hex": c["accent_hex"],
        }

    # Ability icons & cast_fx in prototypes:
    # Only map per-ability icon for abilities exclusive to one class or ability.class.* to avoid clobbering
    # shared base abilities (their per-class Q/W/E/R icon is authoritative in art_catalog.classes).
    protos_fields_items = []
    for ability_id, sinfo in sorted(reg["skills"].items()):
        if not ability_id.startswith("ability.") or ability_id == "ability.class.shadow_bolt_leech":
            continue
        fields = protos_fields.get(ability_id, (None, {}))[1]
        vk = fields.get("vfx_kind") or fields.get("spell_effect") or DEFAULT_ABILITY_FX.get(ability_id, "")
        entry = cat["prototypes"].setdefault(ability_id, {})
        if "cast_fx" not in entry and vk in cat["fx"]:
            entry["cast_fx"] = vk
        # Use class_skills icon where no conflicting builtin icon exists
        if ability_id.startswith("ability.class.") or ability_id == "ability.base.entangling_roots":
            entry["icon"] = sinfo["icon"]
        elif "icon" not in entry:
            entry["icon"] = sinfo["icon"]

    # Talents & items & sets into prototypes art mapping as well (non-schema `icon` lives only here)
    for tid, tinfo in reg["talents"].items():
        cat["prototypes"].setdefault(tid, {})["icon"] = tinfo["icon"]
    for iid, iinfo in reg["items"].items():
        cat["prototypes"].setdefault(iid, {})["icon"] = iinfo["icon"]
    for sid, sinfo in reg["sets"].items():
        cat["prototypes"].setdefault(sid, {})["icon"] = sinfo["icon"]

    # Manifest sha256 table: exact mirror of archive non-manifest entries (root-relative paths)
    sha_table = {}
    for rel, data in builder.entries.items():
        sha_table[rel] = sha256_hex(data)
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']} with {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Update loose-file asset_manifest.json with `assets/`-prefixed paths to match its convention
    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = read_json("asset_manifest.json")
    disk_cat = prefix_assets(cat)
    disk_manifest["art_catalog"] = disk_cat
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    # Keep manifest-consistent sha table of loose files present under assets/ (excluding manifest itself)
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest["wmap_archive"] = "assets/wce_hd_art.wmap"
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] Updated {disk_manifest_path} (sha256 entries: {len(disk_manifest['sha256'])})")

    # Python structural verification (checks manifest sha, GLB skins, PBR textures, all class clips >=15k verts)
    verify_hd(wmap_path)

    # Extra verification: every path referenced in registry and classes exists inside the archive
    entries = read_wmap(wmap_path, verify=True)
    m2 = json.loads(entries["manifest.json"].decode("utf-8"))
    cat2 = m2["art_catalog"]
    checked = 0
    def check_path(p):
        nonlocal checked
        if isinstance(p, str) and p.split("/", 1)[0] in ("models", "textures", "ui"):
            assert p in entries, f"Archive missing referenced path: {p}"
            checked += 1

    for cid, cinfo in cat2["classes"].items():
        assert cid in cat2["models"] and cat2["models"][cid]["path"] == cinfo["model_path"], cid
        for key in ("model_path", "icon", "emblem", "portrait", "portrait_512", "armor_mastery_icon"):
            check_path(cinfo[key])
        for hk, sk in cinfo["skills_qwer"].items():
            check_path(sk["icon"])
        for nd in cinfo["talent_tree"]["nodes"]:
            check_path(nd["icon"])
        for p in cinfo["equipment_combo"]["armor_item_icons"] + cinfo["equipment_combo"]["weapon_item_icons"]:
            check_path(p)
    for meta in cat2["models"].values():
        check_path(meta["path"])
        check_path(meta["portrait"])
        check_path(meta["portrait_512"])
    for fk, fmeta in cat2["fx"].items():
        check_path(fmeta["sheet"])
    for group_key in ("icons_class_skills", "icons_talents", "icons_items", "icons_sets", "icons_armor_mastery"):
        for k, p in cat2["ui"][group_key].items():
            check_path(p)
    assert cat2["ui"]["class_art_registry"] in entries
    assert set(m2["sha256"].keys()) == set(entries.keys()) - {"manifest.json"}
    print(f"[VERIFY OK] {checked} catalog path references resolve inside .wmap; sha256 table exact match.")


if __name__ == "__main__":
    main()
