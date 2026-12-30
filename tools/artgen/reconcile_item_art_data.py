"""Reconcile item/set icon registries and item 3D weapon metadata with schemas & runtime.

Fixes:
1. Item prototypes missing from ui.icons_items and class_art_registry.json `items` table,
   and `item.wow.bloodfang_chest` missing its own wow_items icon (collided with class_items stem).
2. Manifest item_weapon_models / prototypes[*].weapon_model disagreeing with
   SceneRenderer::ResolveWeaponAttachment (e.g. rhokdelar, gorehowl, doomhammer).
3. class_art_registry.json `sets` having stale member_items / bonus fields and only 14/50 sets,
   and manifest ui.icons_sets missing set.wow.bloodfang / set.wow.nemesis.

Idempotent. Backs up touched files under build/backup/ before writing.
"""
from __future__ import annotations

import json
import shutil
import subprocess
import sys
from datetime import datetime
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "artgen"))

from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402
from pack_equipment_art import resolve_runtime_weapon_model, prefix_assets  # noqa: E402
from generate_gap_icons import build_missing_icons, RARITY_HEX  # noqa: E402
from generate_hd import verify_hd  # noqa: E402

ASSETS = ROOT / "assets"
WMAP_PATH = ASSETS / "wce_hd_art.wmap"


def main() -> int:
    existing = read_wmap(WMAP_PATH, verify=True)
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    ui = cat.setdefault("ui", {})

    objs, zh = [], {}
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json",
                "schemas/wow_content_pack.json"):
        d = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        objs.extend(d.get("objects", []))
        zh.update(d.get("strings", {}).get("zh-CN", {}))

    items = [o for o in objs if o.get("kind") == "item"]
    sets = [o for o in objs if o.get("kind") == "set"]
    item_ids = {o["id"] for o in items}

    # 1. Generate icons only for item prototypes that genuinely lack an unclaimed icon.
    (item_files, _set_files, _ab_files, _slot_files, disk_imgs,
     cat_item_up, creg_item_up, _set_cat_up, _ab_cat_up, _slot_cat_up) = build_missing_icons(existing)
    print(f"[1] Newly generated item icons: {len(item_files)} -> {sorted(item_files.keys())}")

    # 2. Build complete, verified icons_items map.
    old_icons_items = ui.get("icons_items", {})
    old_wow_items = ui.get("icons_wow_items", {})
    old_hunter_items = ui.get("icons_hunter_items", {})
    old_icons_sets = ui.get("icons_sets", {})

    archive_paths = (set(existing.keys()) - {"manifest.json"}) | set(item_files.keys())
    icons_items = {}
    for o in items:
        iid = o["id"]
        stem = iid.rsplit(".", 1)[-1]
        candidates = []
        if iid in cat_item_up:
            candidates.append(cat_item_up[iid])
        if iid in old_icons_items:
            candidates.append(old_icons_items[iid])
        for mp in (old_wow_items, old_hunter_items):
            if iid in mp:
                candidates.append(mp[iid])
        # Non-colliding stem fallback last (wow_items first for item.wow.*)
        stems = (f"ui/icons/wow_items/{stem}.png", f"ui/icons/class_items/{stem}.png") if iid.startswith("item.wow.") else (
            f"ui/icons/class_items/{stem}.png", f"ui/icons/wow_items/{stem}.png")
        candidates.extend([stems[0], stems[1], f"ui/icons/hunter_items/{stem}.png"])
        chosen = ""
        for c in candidates:
            if c and c in archive_paths:
                chosen = c
                break
        if not chosen:
            raise RuntimeError(f"No valid icon PNG in archive for item {iid}")
        icons_items[iid] = chosen

    # Drop invalid (non-archive) paths from other icon groups for clean verification.
    for mp in (old_wow_items, old_hunter_items):
        bad = [k for k, v in mp.items() if v not in archive_paths]
        if bad:
            print(f"    WARN: dropping {len(bad)} icon mappings pointing outside archive: {bad[:5]}")
    ui["icons_wow_items"] = {k: v for k, v in old_wow_items.items() if v in archive_paths}
    ui["icons_hunter_items"] = {k: v for k, v in old_hunter_items.items() if v in archive_paths}
    ui["icons_items"] = dict(sorted(icons_items.items()))
    print(f"    icons_items: {len(old_icons_items)} -> {len(ui['icons_items'])} (schema items: {len(items)})")

    # 3. Complete icons_sets keyed by set id.
    icons_sets = {k: v for k, v in old_icons_sets.items() if v in archive_paths}
    for s in sets:
        stem = s["id"].rsplit(".", 1)[-1]
        rel = f"ui/icons/sets/{stem}.png"
        if rel not in archive_paths:
            raise RuntimeError(f"Missing set icon in archive for {s['id']}: {rel}")
        icons_sets[s["id"]] = rel
    ui["icons_sets"] = dict(sorted(icons_sets.items()))
    ui["class_art_registry"] = "ui/class_art_registry.json"
    print(f"    icons_sets: {len(old_icons_sets)} -> {len(ui['icons_sets'])} (schema sets: {len(sets)})")

    # 4. Sync class_art_registry.json items and sets tables.
    creg = json.loads(existing["ui/class_art_registry.json"].decode("utf-8"))
    creg_items = creg.setdefault("items", {})
    added_creg_items = 0
    for o in items:
        iid = o["id"]
        f = o.get("fields", {})
        icon = icons_items[iid]
        if iid not in creg_items:
            rarity = f.get("rarity", "epic") or "epic"
            creg_items[iid] = {
                "icon": icon, "icon_full": icon, "rarity": rarity,
                "rarity_border_hex": RARITY_HEX.get(rarity, "#d6c8a0"),
                "equip_slot": f.get("equip_slot", "none") or "none",
                "armor_class": f.get("armor_class", "") or "",
                "set_id": f.get("set_id", "") or "",
                "name_key": f.get("name_key", ""),
                "name_zh": zh.get(f.get("name_key", ""), iid),
                "item_level": f.get("item_level", 1),
            }
            added_creg_items += 1
        else:
            # Keep icon and rarity aligned with schema/explicit mapping (both consumers read icon).
            creg_items[iid]["icon"] = icon
    extra_creg_items = [k for k in creg_items if k not in item_ids]
    print(f"    creg.items: +{added_creg_items} entries (total {len(creg_items)}, non-schema keys kept: {len(extra_creg_items)})")

    members_by_set = {}
    for o in items:
        sid = (o.get("fields", {}).get("set_id") or "")
        if sid:
            members_by_set.setdefault(sid, []).append(o["id"])

    creg_sets = creg.setdefault("sets", {})
    stale_members_before = 0
    for s in sets:
        sid = s["id"]
        f = s.get("fields", {})
        old_m = list(creg_sets.get(sid, {}).get("member_items", []))
        new_m = members_by_set.get(sid, [])
        if old_m != new_m:
            stale_members_before += 1
        entry = dict(creg_sets.get(sid, {}))
        entry["icon"] = icons_sets[sid]
        entry.setdefault("icon_full", entry["icon"])
        entry["name_key"] = f.get("name_key", "")
        entry["name_zh"] = zh.get(f.get("name_key", ""), sid)
        for p in (2, 4, 6):
            bonus = {k: v for k, v in f.items() if k.startswith(f"pieces_{p}_") and v}
            if bonus:
                entry[f"pieces_{p}"] = bonus
            else:
                entry.pop(f"pieces_{p}", None)
        entry["member_items"] = new_m
        creg_sets[sid] = entry
    extra_creg_sets = [k for k in creg_sets if k not in {s["id"] for s in sets}]
    print(f"    creg.sets: total {len(creg_sets)}, updated member_items on {stale_members_before} sets (non-schema keys kept: {len(extra_creg_sets)})")

    cat["class_sets"] = creg_sets

    # 5. Weapon 3D model metadata aligned with runtime ResolveWeaponAttachment.
    item_weapon_models = {}
    weapon_model_glb_path = {}
    for o in items:
        iid = o["id"]
        f = o.get("fields", {})
        if (f.get("equip_slot") or "") not in ("main_hand", "off_hand"):
            continue
        info = resolve_runtime_weapon_model(iid, f)
        if not info:
            continue
        wk, src_glb, extracted = info
        if src_glb not in archive_paths:
            raise RuntimeError(f"Runtime weapon model source GLB missing in archive for {iid}: {src_glb}")
        item_weapon_models[iid] = wk
        weapon_model_glb_path[iid] = (src_glb, extracted)
    old_iwm = cat.get("item_weapon_models", {})
    changed_iwm = {k: (old_iwm.get(k), v) for k, v in item_weapon_models.items() if old_iwm.get(k) != v}
    dropped_iwm = [k for k in old_iwm if k not in item_weapon_models]
    cat["item_weapon_models"] = dict(sorted(item_weapon_models.items()))
    print(f"    item_weapon_models: {len(old_iwm)} -> {len(item_weapon_models)} entries; changed/added: {len(changed_iwm)}, dropped: {len(dropped_iwm)}")
    for k, (a, b) in sorted(changed_iwm.items()):
        if old_iwm.get(k) is not None and a != b:
            print(f"      fixed mismatch: {k}: {a} -> {b}")

    protos = cat.setdefault("prototypes", {})
    for iid in item_ids:
        pr = protos.setdefault(iid, {})
        pr["icon"] = icons_items[iid]
        if iid in item_weapon_models:
            src_glb, extracted = weapon_model_glb_path[iid]
            pr["weapon_model"] = item_weapon_models[iid]
            pr["weapon_model_path"] = src_glb
            pr["weapon_model_extracted"] = extracted
        else:
            for k in ("weapon_model", "weapon_model_path", "weapon_model_extracted"):
                pr.pop(k, None)
    for s in sets:
        protos.setdefault(s["id"], {})["icon"] = icons_sets[s["id"]]
    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat

    # 6. Assemble new archive in memory, then back up & write.
    builder = WmapBuilder()
    for k, v in existing.items():
        if k in ("manifest.json", "ui/class_art_registry.json") or k in item_files:
            continue
        builder.add_file(k, v)
    for rel, data in item_files.items():
        builder.add_file(rel, data)
    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file("ui/class_art_registry.json", creg_bytes)

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)

    ts = datetime.now().strftime("%Y%m%d_%H%M%S")
    bkp = ROOT / "build" / "backup" / f"item_data_fix_{ts}"
    bkp.mkdir(parents=True, exist_ok=True)
    shutil.copy2(WMAP_PATH, bkp / "wce_hd_art.wmap")
    shutil.copy2(ASSETS / "asset_manifest.json", bkp / "asset_manifest.json")
    shutil.copy2(ASSETS / "ui" / "class_art_registry.json", bkp / "class_art_registry.json")

    info = builder.save(WMAP_PATH)
    (ASSETS / "ui" / "class_art_registry.json").write_bytes(creg_bytes)
    for p, im in disk_imgs.items():
        rel = p.relative_to(ASSETS).as_posix()
        if rel in item_files:
            p.parent.mkdir(parents=True, exist_ok=True)
            im.save(p)
            print(f"    wrote disk icon: {rel}")

    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    # Add sha of the new loose icon explicitly (already in sha_table as ui/... above).
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest["wmap_archive"] = "assets/wce_hd_art.wmap"
    disk_manifest_path.write_text(json.dumps(disk_manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    print(f"[OK] Saved {info['path']}: {info['entries']} entries; backup at {bkp}")

    # 7. Structural & native verification.
    verify_hd(WMAP_PATH)
    exe = ROOT / "build" / "verify_wmap_native.exe"
    if exe.exists():
        # Pass the art pack itself as the smoke-check reference so verification never loads map files.
        proc = subprocess.run([str(exe), str(WMAP_PATH), str(WMAP_PATH)], cwd=str(ROOT), capture_output=True, text=True)
        print(proc.stdout)
        if proc.returncode != 0:
            print(proc.stderr, file=sys.stderr)
            return proc.returncode
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
