"""Pack the 15 bespoke dungeon monster GLBs, portraits, icons and prototype bindings
into assets/wce_hd_art.wmap and assets/asset_manifest.json."""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, read_wmap, sha256_hex
from generate_hd import verify_hd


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


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    ui = cat.setdefault("ui", {})
    ui_icons = ui.setdefault("icons", {})
    protos_cat = cat.setdefault("prototypes", {})

    meta = json.loads((ASSETS / "models/units/dungeon_monster_meta.json").read_text(encoding="utf-8"))
    meta_rel = "models/units/dungeon_monster_meta.json"
    pools_rel = "models/units/dungeon_monster_pools.json"
    builder.add_file(meta_rel, (ASSETS / meta_rel).read_bytes())
    builder.add_file(pools_rel, (ASSETS / pools_rel).read_bytes())

    for kind, m in meta.items():
        glb_rel = m["path"]
        builder.add_file(glb_rel, (ASSETS / glb_rel).read_bytes())
        entry = dict(m)
        entry["path"] = glb_rel
        cat["models"][kind] = entry

        for sub in (f"ui/portraits/{kind}.png", f"ui/portraits/{kind}_512.png",
                    f"previews/thumbs/{kind}.png",
                    f"ui/icons/units/{kind}.png", f"ui/icons/units/{kind}_256.png"):
            fp = ASSETS / sub
            if fp.exists():
                builder.add_file(sub, fp.read_bytes())

        icon_rel = f"ui/icons/units/{kind}.png"
        ui_icons[f"units/{kind}"] = icon_rel
        for ov_rel in ("previews/dungeon_monsters_overview.png",
                       "previews/dungeon_monster_icons_overview.png",
                       "previews/dungeon_monster_portraits_overview.png",
                       f"previews/dungeon_monsters/{kind}.png"):
            fp = ASSETS / ov_rel
            if fp.exists():
                builder.add_file(ov_rel, fp.read_bytes())

    # Update art_catalog.prototypes for all 15 dungeon monsters (+ fallback creeps & fixed wow units)
    pools = json.loads((ASSETS / pools_rel).read_text(encoding="utf-8"))["monsters"]
    wc = json.loads((ROOT / "schemas/wow_content_pack.json").read_text(encoding="utf-8"))
    by_id = {o["id"]: o for o in wc["objects"]}

    def hex_to_rgb(h, alpha=1.0):
        h = h.lstrip("#")
        return [round(int(h[i:i + 2], 16) / 255.0, 4) for i in (0, 2, 4)] + [alpha]

    for o in wc["objects"]:
        uid = o["id"]
        f = o.get("fields", {})
        mk = f.get("model_kind", "")
        if not mk or mk not in cat["models"]:
            continue
        entry = protos_cat.setdefault(uid, {})
        entry["model_kind"] = mk
        entry["model"] = cat["models"][mk]["path"]
        entry["icon"] = f"ui/icons/units/{mk}.png" if f"ui/icons/units/{mk}.png" in builder.entries else entry.get("icon", "")
        entry["portrait"] = f"ui/portraits/{mk}.png"
        entry["portrait_512"] = f"ui/portraits/{mk}_512.png"
        entry["scale"] = f.get("scale", 1.0)
        entry["tint_hex"] = f.get("color_hex", "#ffffff")

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] Updated asset_manifest.json (sha256 entries: {len(disk_manifest['sha256'])})")

    verify_hd(wmap_path)
    print("[OK] All 15 dungeon monster GLBs passed verify_hd (PBR + 5 clips + >=15000 verts + SHA-256)")


if __name__ == "__main__":
    main()
