"""Merge the new VFX library (32 new spell flipbooks + 11 projectile/magic-circle sprites) into
assets/wce_hd_art.wmap and assets/asset_manifest.json, and sync ability cast_fx mappings to match
the updated `vfx_kind` fields in the schema prototypes.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, sha256_hex, read_wmap
from generate_hd import verify_hd
from vfx_library import NEW_VFX, PROJECTILE_SPRITES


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


def load_all_ability_vfx():
    out = {}
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json"):
        d = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        for o in d["objects"]:
            if o["kind"] == "ability":
                out[o["id"]] = o["fields"].get("vfx_kind") or "holy_light"
    return out


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    lib_manifest = json.loads((ASSETS / "textures/fx/vfx_library_manifest.json").read_text(encoding="utf-8"))
    new_fx = lib_manifest["fx"]
    new_proj = lib_manifest["projectiles"]

    # 1. Add all new flipbook sheets and projectile sprites to archive
    for vfx_key, meta in sorted(new_fx.items()):
        sheet_rel = meta["sheet"]
        builder.add_file(sheet_rel, (ASSETS / sheet_rel).read_bytes())
    for proj_key, rel in sorted(new_proj.items()):
        builder.add_file(rel, (ASSETS / rel).read_bytes())
    builder.add_file("textures/fx/vfx_library_manifest.json", (ASSETS / "textures/fx/vfx_library_manifest.json").read_bytes())

    # 2. Update art_catalog: fx, fx_aliases, projectiles, vfx_library info
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    cat["art_pack_version"] = 4

    for vfx_key, meta in sorted(new_fx.items()):
        cat["fx"][vfx_key] = meta
        cat.setdefault("fx_aliases", {})[vfx_key] = vfx_key

    # Extra friendly school aliases pointing to new thematic FX sheets
    cat["fx_aliases"].update({
        "arcane": "arcane_explosion",
        "fel": "chaos_bolt",
        "poison": "poison_fan",
        "blood": "eviscerate",
        "lightning": "chain_lightning",
        "lava": "lava_burst",
        "moon": "moonfire",
        "star": "starfall",
        "heal_nova": "holy_nova",
        "shield": "shield_barrier",
        "summon": "summon_portal",
        "dispel": "dispel_magic",
        "stomp": "war_stomp",
        "taunt": "battle_roar",
        "buff": "bloodlust",
    })

    cat.setdefault("projectiles", {}).update(new_proj)

    # Embedded library catalog (names + blend + sprite mapping) for direct consumption from .wmap
    cat["vfx_library"] = {
        "pack_version": 1,
        "spec": {
            "frame_width": 256, "frame_height": 256, "cols": 4, "rows": 4,
            "frame_count": 16, "grid": "4x4 row-major", "fps": 30, "blend": "additive",
        },
        "fx_names_zh": {k: NEW_VFX[k][0] for k in sorted(NEW_VFX)},
        "fx_school_hint": {k: NEW_VFX[k][1] for k in sorted(NEW_VFX)},
        "projectile_names_zh": {k: PROJECTILE_SPRITES[k][0] for k in sorted(PROJECTILE_SPRITES)},
        "projectile_sprites": new_proj,
    }

    # Sync ability cast_fx in prototypes with updated vfx_kind bindings from schemas
    ab_vfx = load_all_ability_vfx()
    for ab_id, vk in sorted(ab_vfx.items()):
        if vk in cat["fx"]:
            cat["prototypes"].setdefault(ab_id, {})["cast_fx"] = vk

    # Update loose registry's fx_vfx_map too so loose consumers see the full library
    reg_path = ASSETS / "ui/class_art_registry.json"
    reg = json.loads(reg_path.read_text(encoding="utf-8"))
    reg_fx_map = reg.setdefault("fx_vfx_map", {})
    for vfx_key, meta in new_fx.items():
        reg_fx_map[vfx_key] = meta["sheet"]
    reg_path.write_text(json.dumps(reg, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    # Re-add registry JSON into archive with expanded fx_vfx_map
    builder.add_json("ui/class_art_registry.json", reg)
    # Refresh art_catalog classes embedded reference (fx_vfx_map is in ui/class_art_registry.json; keep them aligned)
    cat["classes"] = reg["classes"]

    # Rebuild sha256 table (exact root-relative non-manifest keys)
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Update loose-file asset_manifest.json
    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] Updated asset_manifest.json (sha256 entries: {len(disk_manifest['sha256'])})")

    # Python integrity check: verify_hd checks manifest sha + GLB; also explicitly check every fx sheet exists & is 1024x1024
    verify_hd(wmap_path)
    from PIL import Image
    import io
    entries = read_wmap(wmap_path, verify=True)
    m2 = json.loads(entries["manifest.json"].decode("utf-8"))
    fx_count = 0
    for k, meta in m2["art_catalog"]["fx"].items():
        assert meta["sheet"] in entries, f"Missing fx sheet entry {meta['sheet']}"
        im = Image.open(io.BytesIO(entries[meta["sheet"]]))
        assert im.size == (1024, 1024), f"{k} size {im.size} != (1024, 1024)"
        fx_count += 1
    for k, rel in m2["art_catalog"]["vfx_library"]["projectile_sprites"].items():
        assert rel in entries, f"Missing projectile sprite {rel}"
        im = Image.open(io.BytesIO(entries[rel]))
        assert im.size == (256, 256), f"{k} sprite size {im.size} != (256, 256)"
    assert set(m2["sha256"].keys()) == set(entries.keys()) - {"manifest.json"}
    print(f"[VERIFY OK] {fx_count} FX flipbooks (1024x1024) and {len(m2['art_catalog']['vfx_library']['projectile_sprites'])} projectile sprites verified inside .wmap")


if __name__ == "__main__":
    main()
