"""Pack generated skill icons, base/new equipment icons, 3D weapon GLBs and prototype bindings
into assets/wce_hd_art.wmap and update assets/asset_manifest.json.

Preserves WMAP v1 format, root-relative paths inside the archive, and `assets/`-prefixed paths in
the loose-file asset_manifest.json. Runs verify_hd for SHA-256 / PBR / archive integrity.
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, read_wmap, sha256_hex
from generate_hd import verify_hd

NEW_SKILL_NAMES_ZH = {
    "ability.base.devotion_aura": "虔诚光环",
    "ability.base.dispel_magic": "驱散魔法",
    "ability.base.power_word_shield": "真言术·盾",
    "ability.base.summon_elemental": "召唤水元素",
    "ability.base.taunt_roar": "嘲讽怒吼",
    "ability.base.war_stomp": "战争践踏",
    "ability.mage.evocation": "唤醒",
    "ability.custom.super_nova": "超级新星",
}

NEW_SKILL_STEMS = {
    "ability.base.devotion_aura": "devotion_aura",
    "ability.base.dispel_magic": "dispel_magic",
    "ability.base.power_word_shield": "power_word_shield",
    "ability.base.summon_elemental": "summon_elemental",
    "ability.base.taunt_roar": "taunt_roar",
    "ability.base.war_stomp": "war_stomp",
    "ability.mage.evocation": "evocation",
    "ability.custom.super_nova": "super_nova",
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


EXTRACTED_WEAPON_GLB = {
    "wep_warrior_axe": "models/classes/warrior.glb",
    "wep_paladin_sword": "models/classes/paladin.glb",
    "wep_paladin_shield": "models/classes/paladin.glb",
    "wep_rogue_glaive_r": "models/classes/rogue.glb",
    "wep_rogue_glaive_l": "models/classes/rogue.glb",
    "wep_mage_staff": "models/classes/mage.glb",
    "wep_priest_staff": "models/classes/priest.glb",
    "wep_warlock_staff": "models/classes/warlock.glb",
    "wep_druid_staff": "models/classes/druid.glb",
    "wep_shaman_mace": "models/classes/shaman.glb",
    "wep_shaman_shield": "models/classes/shaman.glb",
    "wep_hunter_bow": "models/classes/hunter.glb",
}


def parse_weapon_type(s: str) -> str:
    """Mirror ObjectDB ParseWeaponType (returns canonical enum key or 'none')."""
    mapping = {
        "unarmed": "unarmed", "sword_1h": "sword_1h", "sword": "sword_1h",
        "sword_2h": "sword_2h", "greatsword": "sword_2h", "axe_1h": "axe_1h", "axe": "axe_1h",
        "axe_2h": "axe_2h", "greataxe": "axe_2h", "mace_1h": "mace_1h", "mace": "mace_1h",
        "scepter": "mace_1h", "mace_2h": "mace_2h", "hammer_2h": "mace_2h", "dagger": "dagger",
        "staff": "staff", "polearm": "polearm", "spear": "polearm", "halberd": "polearm",
        "fist": "fist", "claw": "fist", "bow": "bow", "crossbow": "crossbow", "gun": "gun", "wand": "wand",
    }
    return mapping.get(s or "", "none")


def infer_weapon_type(iid: str, name_key: str, hand: str, range_bonus: float) -> str:
    if hand in ("none", "off_hand_shield"):
        return "none"
    two = hand == "two_hand"
    def has(n):
        return n in iid or n in (name_key or "")
    if has("crossbow"): return "crossbow"
    if has("gun") or has("rifle") or has("blunderbuss"): return "gun"
    if has("bow") or has("rhokdelar") or has("windrunner") or has("quiver"): return "bow"
    if has("wand"): return "wand"
    if has("staff") or has("atiesh") or has("benediction"): return "staff"
    if has("dagger") or has("fang") or has("perdition") or has("shiv") or has("dirk"): return "dagger"
    if has("fist") or has("claw") or has("knuckle"): return "fist"
    if has("polearm") or has("halberd") or has("spear") or has("glaive_pole") or has("lance"): return "polearm"
    if has("greataxe") or has("gorehowl") or has("arcanite_reaper"): return "axe_2h"
    if has("axe"): return "axe_2h" if two else "axe_1h"
    if has("greatsword") or has("ashbringer") or has("frostmourne") or has("claymore"): return "sword_2h"
    if has("mace") or has("hammer") or has("doomhammer") or has("scepter") or has("sulfuras") or has("maul"):
        return "mace_2h" if two else "mace_1h"
    if has("sword") or has("blade") or has("warglaive") or has("thunderfury") or has("sabre") or has("scimitar"):
        return "sword_2h" if two else "sword_1h"
    if range_bonus >= 3.0: return "bow"
    return "sword_2h" if two else "sword_1h"


def resolve_runtime_weapon_model(item_id: str, fields: dict):
    """Mirror SceneRenderer::ResolveWeaponAttachment modelKey resolution.

    Returns (model_key, source_glb_path, is_extracted_class_mesh) or None if no 3D weapon is mounted.
    """
    hand = fields.get("weapon_handedness", "none") or "none"
    if hand not in ("one_hand", "two_hand", "off_hand_shield"):
        hand = "none"
    is_off = fields.get("equip_slot", "") == "off_hand"
    if hand == "off_hand_shield":
        mk = "wep_shaman_shield" if item_id == "item.weapon.totem_shield" else "wep_paladin_shield"
        return mk, EXTRACTED_WEAPON_GLB[mk], True

    wt = parse_weapon_type(fields.get("weapon_type", "") or "")
    if wt == "none" and hand != "none":
        wt = infer_weapon_type(item_id, fields.get("name_key", item_id), hand,
                               float(fields.get("weapon_range_bonus", 0) or 0))
    if wt in ("none", "unarmed"):
        return None
    if is_off and hand == "none":
        return None

    special = {
        "item.wow.thunderfury": ("thunderfury", "models/weapons/thunderfury.glb", False),
        "item.wow.frostmourne_mythic": ("frostmourne_weapon", "models/weapons/frostmourne_weapon.glb", False),
        "item.wow.corrupted_ashbringer": ("ashbringer", "models/weapons/ashbringer.glb", False),
        "item.class.gorehowl": ("wep_warrior_axe", EXTRACTED_WEAPON_GLB["wep_warrior_axe"], True),
        "item.wow.shadowmourne": ("gorehowl_weapon", "models/weapons/gorehowl_weapon.glb", False),
        "item.equip.fel_greataxe": ("gorehowl_weapon", "models/weapons/gorehowl_weapon.glb", False),
        "item.weapon.doomhammer": ("wep_shaman_mace", EXTRACTED_WEAPON_GLB["wep_shaman_mace"], True),
        "item.wow.sulfuras": ("doomhammer_weapon", "models/weapons/doomhammer_weapon.glb", False),
        "item.weapon.warglaive_mh": ("wep_rogue_glaive_r", EXTRACTED_WEAPON_GLB["wep_rogue_glaive_r"], True),
        "item.weapon.warglaive_oh": ("wep_rogue_glaive_l", EXTRACTED_WEAPON_GLB["wep_rogue_glaive_l"], True),
        "item.class.mage_staff": ("wep_mage_staff", EXTRACTED_WEAPON_GLB["wep_mage_staff"], True),
        "item.equip.sunwell_staff": ("wep_mage_staff", EXTRACTED_WEAPON_GLB["wep_mage_staff"], True),
        "item.class.priest_staff": ("wep_priest_staff", EXTRACTED_WEAPON_GLB["wep_priest_staff"], True),
        "item.class.guldan_staff": ("wep_warlock_staff", EXTRACTED_WEAPON_GLB["wep_warlock_staff"], True),
        "item.classic.cthun_eye_staff": ("wep_warlock_staff", EXTRACTED_WEAPON_GLB["wep_warlock_staff"], True),
        "item.class.druid_staff": ("wep_druid_staff", EXTRACTED_WEAPON_GLB["wep_druid_staff"], True),
        "item.class.rhokdelar": ("wep_hunter_bow", EXTRACTED_WEAPON_GLB["wep_hunter_bow"], True),
        "item.equip.wildheart_bow": ("starfall_bow", "models/weapons/starfall_bow.glb", False),
        "item.wow.thoridal": ("starfall_bow", "models/weapons/starfall_bow.glb", False),
        "item.base.frost_blade": ("wep_paladin_sword", EXTRACTED_WEAPON_GLB["wep_paladin_sword"], True),
    }
    if item_id in special:
        return special[item_id]

    generic = {
        "sword_1h": "wep_paladin_sword", "sword_2h": "ashbringer", "axe_1h": "gorehowl_weapon",
        "axe_2h": "gorehowl_weapon", "mace_1h": "doomhammer_weapon", "mace_2h": "doomhammer_weapon",
        "dagger": "wep_paladin_sword", "staff": "wep_mage_staff", "polearm": "wep_warrior_axe",
        "fist": ("wep_rogue_glaive_l" if is_off else "wep_rogue_glaive_r"), "bow": "wep_hunter_bow",
        "crossbow": "starfall_bow", "gun": "starfall_bow", "wand": "wep_priest_staff",
    }
    mk = generic.get(wt)
    if not mk:
        return None
    if mk in EXTRACTED_WEAPON_GLB:
        return mk, EXTRACTED_WEAPON_GLB[mk], True
    return mk, f"models/weapons/{mk}.glb", False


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

    # 1. New skill icons -> class_skills dir (included in art_catalog.ui.icons_class_skills)
    new_skill_map = {}
    for ab_id, stem in NEW_SKILL_STEMS.items():
        rel = f"ui/icons/class_skills/{stem}.png"
        p256 = ASSETS / f"ui/icons/class_skills/{stem}_256.png"
        for rel_p in (rel, f"ui/icons/class_skills/{stem}_256.png"):
            fp = ASSETS / rel_p
            if fp.exists():
                builder.add_file(rel_p, fp.read_bytes())
        new_skill_map[ab_id] = rel

    ui["icons_class_skills"] = {**ui.get("icons_class_skills", {}), **new_skill_map}

    # 2. Item icons: include every item prototype's icon from class_items + wow_items + hunter_items
    items_cat = dict(ui.get("icons_items", {}))
    item_dirs = ("ui/icons/class_items", "ui/icons/wow_items", "ui/icons/hunter_items")
    for d in item_dirs:
        base = ASSETS / d
        for p in sorted(base.rglob("*.png")):
            if "_256" in p.stem:
                continue
            rel = p.relative_to(ASSETS).as_posix()
            builder.add_file(rel, p.read_bytes())

    # Map every known item prototype to an existing icon file in the archive
    proto_files = ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json", "schemas/wow_content_pack.json")
    item_ids = []
    ability_ids = []
    for rel in proto_files:
        data = json.loads((ROOT / rel).read_text(encoding="utf-8"))
        for o in data["objects"]:
            if o["kind"] == "item":
                item_ids.append((o["id"], o.get("fields", {})))
            elif o["kind"] == "ability":
                ability_ids.append(o["id"])

    existing_skill_maps = {**ui.get("icons_class_skills", {}), **ui.get("icons_wow_skills", {}), **ui.get("icons_hunter_skills", {})}
    # Preserve existing valid mappings first, and never steal a stem icon already assigned to a different item.
    claimed_paths = {v for v in items_cat.values() if v in builder.entries}
    for iid, fields in item_ids:
        if iid in items_cat and items_cat[iid] in builder.entries:
            continue
        stem = iid.rsplit(".", 1)[-1]
        # For item.wow.* prefer wow_items over class_items to avoid cross-set stem collisions.
        stems = ((f"ui/icons/wow_items/{stem}.png", f"ui/icons/class_items/{stem}.png")
                 if iid.startswith("item.wow.") else
                 (f"ui/icons/class_items/{stem}.png", f"ui/icons/wow_items/{stem}.png"))
        for cand in (*stems, f"ui/icons/hunter_items/{stem}.png"):
            if cand in builder.entries and cand not in claimed_paths:
                items_cat[iid] = cand
                claimed_paths.add(cand)
                break
        # Special filename aliases in wow_items (e.g. frostmourne_mythic -> frostmourne.png)
        if iid not in items_cat:
            alias = ui.get("icons_wow_items", {}).get(iid)
            if alias and alias in builder.entries:
                items_cat[iid] = alias

    # Ensure wow item icon mappings and hunter item icon mappings are registered
    for k, v in ui.get("icons_wow_items", {}).items():
        items_cat.setdefault(k, v)
    hreg_path = ASSETS / "ui/hunter_art_registry.json"
    if hreg_path.exists():
        hr = json.loads(hreg_path.read_text(encoding="utf-8"))
        for iid, ij in hr.get("items", {}).items():
            ic = ij.get("icon", "")
            if ic and (ASSETS / ic).exists():
                builder.add_file(ic, (ASSETS / ic).read_bytes())
                items_cat[iid] = ic
    ui["icons_items"] = dict(sorted(items_cat.items()))

    # Also publish hunter item icons under a dedicated key for symmetry with icons_hunter_skills
    ui["icons_hunter_items"] = {k: v for k, v in items_cat.items() if v.startswith("ui/icons/hunter_items/")}

    # 3. Register all 3D weapon models (rhokdelar + 6 new) and item -> weapon model mapping
    wmeta_path = ASSETS / "models/weapons/equipment_weapon_meta.json"
    wmeta = json.loads(wmeta_path.read_text(encoding="utf-8"))
    wmodels = cat.setdefault("weapon_models", {})
    builder.add_file("models/weapons/equipment_weapon_meta.json", wmeta_path.read_bytes())
    for p in sorted((ASSETS / "previews/weapons").glob("*.png")):
        rel = p.relative_to(ASSETS).as_posix()
        builder.add_file(rel, p.read_bytes())

    for key, m in wmeta.items():
        rel = m["glb"]
        builder.add_file(rel, (ASSETS / rel).read_bytes())
        wmodels[key] = {
            "path": rel,
            "name_zh": m["name_zh"],
            "animations": {a: 1.0 for a in m["animations"]},
            "bones": 1,
            "joint_names": ["Root"],
            "vertices": m["vertices"],
            "triangles": m["triangles"],
            "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"],
            "item_id": m["item_id"],
            "preview": m["preview"],
        }

    # Item -> 3D model metadata must mirror SceneRenderer::ResolveWeaponAttachment exactly
    # (it resolves the 3D weapon actually mounted in hand, not just WEAPON_MODEL_DEFS ownership).
    item_weapon_models = {}
    weapon_model_glb_path = {}
    for iid, fields in item_ids:
        slot = fields.get("equip_slot", "")
        if slot not in ("main_hand", "off_hand"):
            continue
        info = resolve_runtime_weapon_model(iid, fields)
        if not info:
            continue
        wk, src_glb, extracted = info
        if src_glb not in builder.entries:
            continue
        item_weapon_models[iid] = wk
        weapon_model_glb_path[iid] = (src_glb, extracted)
    cat["item_weapon_models"] = dict(sorted(item_weapon_models.items()))

    # 4. Prototype icon metadata (root-relative inside package)
    protos_cat = cat.setdefault("prototypes", {})
    for ab_id, icon_rel in ui["icons_class_skills"].items():
        protos_cat.setdefault(ab_id, {})["icon"] = icon_rel
    for ab_id, icon_rel in ui.get("icons_wow_skills", {}).items():
        protos_cat.setdefault(ab_id, {})["icon"] = icon_rel
    for iid, icon_rel in ui["icons_items"].items():
        protos_cat.setdefault(iid, {})["icon"] = icon_rel
    for iid, fields in item_ids:
        pr = protos_cat.setdefault(iid, {})
        if iid in item_weapon_models:
            wk = item_weapon_models[iid]
            src_glb, extracted = weapon_model_glb_path[iid]
            pr["weapon_model"] = wk
            pr["weapon_model_path"] = src_glb
            pr["weapon_model_extracted"] = extracted
        else:
            for k in ("weapon_model", "weapon_model_path", "weapon_model_extracted"):
                pr.pop(k, None)

    # 5. Update class_art_registry.json skills & items tables so parseClassArtRegistry() sees them all
    creg_path = ASSETS / "ui/class_art_registry.json"
    creg = json.loads(creg_path.read_text(encoding="utf-8"))
    for ab_id, stem in NEW_SKILL_STEMS.items():
        if ab_id in NEW_SKILL_NAMES_ZH:
            creg["skills"][ab_id] = {
                "icon": f"ui/icons/class_skills/{stem}.png",
                "name_zh": NEW_SKILL_NAMES_ZH[ab_id],
                "icon_key": stem,
            }
    # Also merge any icons_class_skills not already in registry skills
    for ab_id, icon_rel in ui["icons_class_skills"].items():
        if ab_id not in creg["skills"]:
            creg["skills"][ab_id] = {"icon": icon_rel, "icon_key": ab_id.rsplit(".", 1)[-1]}

    rarity_hex = {
        "common": "#d6c8a0", "uncommon": "#40dc60", "rare": "#3088ff",
        "epic": "#b252ff", "legendary": "#ff941c", "mythic": "#eb405c",
    }
    fields_by_id = dict(item_ids)
    for iid, icon_rel in ui["icons_items"].items():
        if iid not in creg["items"]:
            f = fields_by_id.get(iid, {})
            rarity = f.get("rarity", "epic")
            creg["items"][iid] = {
                "icon": icon_rel,
                "rarity": rarity,
                "rarity_border_hex": rarity_hex.get(rarity, "#d6c8a0"),
                "equip_slot": f.get("equip_slot", "none"),
                "armor_class": f.get("armor_class", "none"),
                "set_id": f.get("set_id", ""),
                "name_key": f.get("name_key", ""),
            }
    # New equipment set badges -> reuse class_icons? Add set entries pointing to a member icon so UI set lookup never misses
    for s_id in ("set.equip.sunwell", "set.equip.wildheart", "set.equip.doomforge"):
        members = [iid for iid, f in item_ids if f.get("set_id") == s_id]
        if members and s_id not in creg["sets"]:
            first_icon = items_cat.get(members[0], "ui/icons/class_items/sword_1h.png")
            creg["sets"][s_id] = {
                "icon": first_icon,
                "member_items": members,
            }

    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file("ui/class_art_registry.json", creg_bytes)
    creg_path.write_bytes(creg_bytes)

    # Include overview previews
    for ov in ("equip_skill_icons_overview.png", "equip_item_icons_overview.png", "equip_weapons_overview.png"):
        fp = ASSETS / "previews" / ov
        if fp.exists():
            builder.add_file(f"previews/{ov}", fp.read_bytes())

    # 6. Save archive with recomputed SHA-256 manifest
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Loose manifest
    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    # Remove stale hashes for files no longer present or update all
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    print(f"[OK] Updated asset_manifest.json (sha256 entries: {len(disk_manifest['sha256'])})")

    # Integrity check: verify_hd checks models in cat["models"]; also verify weapon_models GLBs here
    entries_after = read_wmap(wmap_path, verify=True)
    for wk, wm in cat["weapon_models"].items():
        assert wm["path"] in entries_after, f"missing weapon model {wm['path']} in wmap"
    for iid, ic in ui["icons_items"].items():
        assert ic in entries_after, f"item icon {ic} for {iid} missing from wmap"
    verify_hd(wmap_path)
    print("[OK] All item icons, weapon models and SHA-256 checksums verified in archive")


if __name__ == "__main__":
    main()
