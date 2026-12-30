"""Generate jewelry (neck, ring*2) and shoulder icons + slot placeholder icons, patch schema
slots and 6-piece set bonuses, fill set pieces up to 6 distinct slots, and pack into wce_hd_art.wmap.

Deterministic (no hash(), fixed colors/motifs). Safe to re-run (idempotent).
Usage: python tools/artgen/generate_jewelry_shoulder_art.py
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

sys.path.insert(0, str(Path(__file__).resolve().parent))
from class_icon_motifs import (
    RARITY_COLORS,
    S,
    draw_bevel_frame,
    glow_circle,
    radial_bg,
    regular_poly,
    rgba_layer,
)
from generate_equipment_and_icons import draw_amulet, draw_ring
from wmap_packer import WmapBuilder, read_wmap, sha256_hex

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
SCHEMA_DIR = ROOT / "schemas"
PROTO_FILES = ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json")

RARITY_HEX = {
    "common": "#d6c8a0", "uncommon": "#40dc60", "rare": "#3088ff",
    "epic": "#b252ff", "legendary": "#ff941c", "mythic": "#eb405c",
}


def draw_pauldron(d, S, c_main=(170, 188, 214), c_trim=(244, 204, 88), c_acc=(90, 200, 255), heavy=True):
    """Stylized pauldron icon: layered curved plates, rim, rivets, spikes and center gem."""
    c_dark = tuple(int(c * 0.52) for c in c_main)
    c_hi = tuple(min(255, int(c * 1.2)) for c in c_main)
    cx = S * 0.5
    # Back spikes on shoulder rim
    for sx in (-1, 1):
        d.polygon([(cx + sx * S * 0.28, S * 0.36), (cx + sx * S * 0.46, S * 0.14),
                   (cx + sx * S * 0.40, S * 0.42)], fill=c_trim, outline=c_dark, width=8)
    # Upper dome plate
    d.pieslice([cx - S * 0.36, S * 0.16, cx + S * 0.36, S * 0.82], 180, 360, fill=c_main, outline=c_dark, width=14)
    # Middle overlapping lame
    d.pieslice([cx - S * 0.38, S * 0.30, cx + S * 0.38, S * 0.86], 0, 180, fill=c_hi, outline=c_dark, width=12)
    # Lower hanging lame
    d.polygon([(cx - S * 0.34, S * 0.58), (cx + S * 0.34, S * 0.58),
               (cx + S * 0.27, S * 0.86), (cx - S * 0.27, S * 0.86)],
              fill=c_dark, outline=c_trim, width=10)
    # Gold rim bands
    d.arc([cx - S * 0.36, S * 0.16, cx + S * 0.36, S * 0.82], 180, 360, fill=c_trim, width=18)
    d.line([(cx - S * 0.35, S * 0.56), (cx + S * 0.35, S * 0.56)], fill=c_trim, width=14)
    # Highlight sheen
    d.arc([cx - S * 0.28, S * 0.24, cx + S * 0.10, S * 0.52], 195, 265, fill=(250, 252, 255), width=12)
    # Rivets
    for i in range(7):
        a = math.radians(190 + i * 26)
        rx, ry = cx + math.cos(a) * S * 0.30, S * 0.49 + math.sin(a) * S * 0.30
        d.ellipse([rx - 11, ry - 11, rx + 11, ry + 11], fill=c_trim, outline=c_dark)
    # Center gem
    d.polygon(regular_poly(cx, S * 0.40, S * 0.11, 6, math.pi / 6), fill=c_trim, outline=c_dark)
    d.polygon(regular_poly(cx, S * 0.40, S * 0.075, 6, math.pi / 6), fill=c_acc, outline=(255, 255, 255), width=6)


def draw_item_icon(kind, style, rarity):
    border = RARITY_COLORS.get(rarity, (210, 200, 160))
    inner = tuple(min(255, int(border[k] * 0.55 + 40)) for k in range(3))
    canvas = radial_bg(inner, (14, 14, 22)).convert("RGBA")
    canvas = glow_circle(canvas, (S * 0.5, S * 0.48), S * 0.26, border, blur=90, strength=0.5)
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    if kind == "neck":
        draw_amulet(d, S, tuple(style[0]), tuple(style[1]))
    elif kind == "ring":
        draw_ring(d, S, tuple(style[0]), tuple(style[1]))
    elif kind == "shoulder":
        draw_pauldron(d, S, tuple(style[0]), tuple(style[1]), tuple(style[2]))
    elif kind == "legs":
        c_main, c_trim, c_acc = tuple(style[0]), tuple(style[1]), tuple(style[2])
        c_dark = tuple(int(c * 0.55) for c in c_main)
        for sx in (-1, 1):
            lx = S * (0.5 + sx * 0.13)
            d.polygon([(lx - S * 0.12, S * 0.14), (lx + S * 0.12, S * 0.14), (lx + S * 0.095, S * 0.86), (lx - S * 0.095, S * 0.86)],
                      fill=c_main, outline=c_dark, width=10)
            d.rounded_rectangle([lx - S * 0.1, S * 0.12, lx + S * 0.1, S * 0.2], radius=12, fill=c_trim)
            d.ellipse([lx - S * 0.105, S * 0.43, lx + S * 0.105, S * 0.60], fill=c_dark, outline=c_trim, width=8)
            d.polygon(regular_poly(lx, S * 0.515, S * 0.045, 6, math.pi / 6), fill=c_acc)
        d.rectangle([S * 0.34, S * 0.12, S * 0.66, S * 0.17], fill=c_trim, outline=c_dark, width=6)
    elif kind == "feet":
        c_main, c_trim, c_acc = tuple(style[0]), tuple(style[1]), tuple(style[2])
        c_dark = tuple(int(c * 0.52) for c in c_main)
        for sx, off in ((-1, 0.0), (1, 0.04)):
            bx = S * (0.5 + sx * 0.19)
            by = S * (0.16 + off)
            d.polygon([(bx - S * 0.11, by), (bx + S * 0.11, by), (bx + S * 0.12, by + S * 0.48),
                       (bx + S * 0.21, by + S * 0.58), (bx + S * 0.21, by + S * 0.66), (bx - S * 0.12, by + S * 0.66)],
                      fill=c_main, outline=c_dark, width=10)
            d.rectangle([bx - S * 0.12, by, bx + S * 0.12, by + S * 0.07], fill=c_trim)
            d.line([(bx - S * 0.1, by + S * 0.62), (bx + S * 0.19, by + S * 0.62)], fill=c_trim, width=10)
            d.polygon(regular_poly(bx, by + S * 0.32, S * 0.04, 4, 0), fill=c_acc)
    else:  # gauntlets / generic hands
        from generate_equipment_and_icons import draw_gauntlets
        draw_gauntlets(d, S, tuple(style[0]), tuple(style[1]), tuple(style[2]))
    im = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(im, border, gem=border)


def draw_slot_placeholder(kind):
    """Clean dark-bronze watermark icon for an empty paperdoll socket (256x256)."""
    SZ = 256
    im = Image.new("RGBA", (SZ, SZ), (18, 15, 12, 255))
    d = ImageDraw.Draw(im)
    col = (132, 108, 66, 255)
    hi = (186, 152, 92, 255)
    (ASSETS / "ui/icons/slots").mkdir(parents=True, exist_ok=True)
    if kind == "neck":
        d.arc([48, 28, 208, 188], 15, 165, fill=col, width=10)
        d.polygon(regular_poly(128, 168, 34, 8, math.pi / 8), fill=(30, 25, 20, 255), outline=hi, width=6)
        d.polygon(regular_poly(128, 168, 18, 6, math.pi / 6), fill=col)
    elif kind == "ring":
        d.ellipse([56, 56, 200, 200], outline=col, width=16)
        d.ellipse([76, 76, 180, 180], outline=hi, width=3)
        d.polygon([(128, 26), (154, 52), (128, 78), (102, 52)], fill=col, outline=hi)
    elif kind == "shoulder":
        cx = 128
        d.pieslice([cx - 86, 42, cx + 86, 206], 180, 360, fill=(38, 32, 25, 255), outline=col, width=9)
        d.line([(cx - 84, 126), (cx + 84, 126)], fill=col, width=10)
        d.polygon([(cx - 76, 128), (cx + 76, 128), (cx + 60, 200), (cx - 60, 200)],
                  fill=(38, 32, 25, 255), outline=col, width=8)
    im.save(ASSETS / f"ui/icons/slots/slot_{kind}.png")


def update_slot_models_colors():
    """Per-set color palettes (primary, trim, accent) used for generated set pieces."""
    return {
        "set.base.crusader":       ((188, 202, 222), (246, 206, 90), (58, 116, 205)),
        "set.base.frostwolf":      ((196, 214, 236), (86, 210, 255), (160, 236, 255)),
        "set.class.archmage":      ((44, 112, 210), (210, 178, 90), (120, 205, 255)),
        "set.class.oracle":        ((242, 236, 220), (248, 200, 78), (255, 248, 210)),
        "set.class.might":         ((168, 46, 38), (240, 192, 78), (130, 140, 160)),
        "set.class.bloodfang":     ((58, 52, 64), (195, 44, 50), (230, 205, 120)),
        "set.class.nemesis":       ((40, 26, 58), (175, 52, 205), (110, 230, 90)),
        "set.class.cenarion":      ((98, 68, 38), (74, 168, 66), (165, 220, 110)),
        "set.class.earthfury":     ((56, 86, 110), (105, 205, 250), (205, 158, 78)),
        "set.class.dragonstalker": ((110, 118, 138), (236, 196, 96), (96, 210, 255)),
        "set.wow.judgement":       ((220, 196, 120), (252, 226, 130), (120, 196, 255)),
        "set.wow.netherwind":      ((68, 58, 156), (196, 168, 96), (168, 120, 255)),
        "set.wow.dreadnaught":     ((128, 134, 150), (196, 74, 58), (230, 228, 220)),
        "set.equip.sunwell":       ((98, 62, 168), (246, 206, 104), (210, 150, 255)),
        "set.equip.wildheart":     ((96, 68, 38), (166, 218, 108), (190, 240, 130)),
        "set.equip.doomforge":     ((74, 68, 78), (206, 68, 44), (110, 255, 110)),
    }


TIER6_BY_SET = {
    "set.base.crusader":       {"pieces_6_hp": 600, "pieces_6_armor": 14, "pieces_6_str": 18},
    "set.base.frostwolf":      {"pieces_6_crit": 0.12, "pieces_6_dmg_pct": 0.25, "pieces_6_speed_pct": 0.12},
    "set.class.archmage":      {"pieces_6_int": 45, "pieces_6_dmg_pct": 0.22, "pieces_6_magic_res": 0.1},
    "set.class.oracle":        {"pieces_6_hp": 480, "pieces_6_spi": 40, "pieces_6_hp_regen": 22.0},
    "set.class.might":         {"pieces_6_hp": 700, "pieces_6_armor": 20, "pieces_6_str": 35},
    "set.class.bloodfang":     {"pieces_6_agi": 45, "pieces_6_crit": 0.15, "pieces_6_aspd_pct": 0.3},
    "set.class.nemesis":       {"pieces_6_int": 40, "pieces_6_crit": 0.12, "pieces_6_dmg_pct": 0.25},
    "set.class.cenarion":      {"pieces_6_agi": 35, "pieces_6_sta": 35, "pieces_6_speed_pct": 0.15},
    "set.class.earthfury":     {"pieces_6_str": 32, "pieces_6_agi": 25, "pieces_6_hp_regen": 24.0},
    "set.class.dragonstalker": {"pieces_6_agi": 38, "pieces_6_crit": 0.14, "pieces_6_dmg_pct": 0.24},
    "set.wow.judgement":       {"pieces_6_hp": 650, "pieces_6_int": 35, "pieces_6_dmg_pct": 0.24},
    "set.wow.netherwind":      {"pieces_6_int": 48, "pieces_6_dmg_pct": 0.26, "pieces_6_crit": 0.12},
    "set.wow.dreadnaught":     {"pieces_6_hp": 900, "pieces_6_armor": 26, "pieces_6_str": 36},
    "set.equip.sunwell":       {"pieces_6_int": 42, "pieces_6_dmg_pct": 0.24, "pieces_6_crit": 0.1},
    "set.equip.wildheart":     {"pieces_6_agi": 42, "pieces_6_crit": 0.14, "pieces_6_speed_pct": 0.15},
    "set.equip.doomforge":     {"pieces_6_str": 45, "pieces_6_hp": 650, "pieces_6_dmg_pct": 0.2},
}


def compact_dump(data):
    lines = ["{", '  "strings": {']
    for locale in ("en-US", "zh-CN"):
        s_dict = data["strings"][locale]
        keys = list(s_dict.keys())
        lines.append(f'    "{locale}": {{')
        for i, k in enumerate(keys):
            comma = "," if i + 1 < len(keys) else ""
            lines.append(f'      {json.dumps(k, ensure_ascii=False)}: {json.dumps(s_dict[k], ensure_ascii=False)}{comma}')
        lines.append("    }" + ("," if locale != "zh-CN" else ""))
    lines.extend(["  },", '  "objects": ['])
    objs = data["objects"]
    for i, o in enumerate(objs):
        comma = "," if i + 1 < len(objs) else ""
        ro = "true" if o.get("readonly", True) else "false"
        lines.append("    {")
        lines.append(f'      "id": {json.dumps(o["id"])}, "kind": {json.dumps(o["kind"])}, "base_id": {json.dumps(o.get("base_id", ""))}, "readonly": {ro},')
        f_items = ", ".join(f"{json.dumps(k)}: {json.dumps(v, ensure_ascii=False)}" for k, v in o["fields"].items())
        lines.append(f'      "fields": {{ {f_items} }}')
        lines.append(f"    }}{comma}")
    lines.extend(["  ]", "}"])
    return "\n".join(lines) + "\n"


def patch_schema_and_prototypes():
    # 1. object_schema.json: document new equip_slot strings and add pieces_6_* fields
    schema_path = SCHEMA_DIR / "object_schema.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    for f in schema["kinds"]["item"]:
        if f["key"] == "equip_slot":
            f["description"] = "部位: none/main_hand/off_hand/head/neck(amulet)/shoulder/chest/legs/feet/hands/accessory/ring(ring1)/ring2"
    existing_set_keys = {f["key"] for f in schema["kinds"]["set"]}
    new_set_fields = [
        ("pieces_6_hp", 50000.0), ("pieces_6_armor", 500.0), ("pieces_6_crit", 1.0),
        ("pieces_6_aspd_pct", 3.0), ("pieces_6_dmg_pct", 5.0), ("pieces_6_speed_pct", 2.0),
        ("pieces_6_magic_res", 0.8), ("pieces_6_hp_regen", 500.0),
        ("pieces_6_str", 5000.0), ("pieces_6_agi", 5000.0), ("pieces_6_int", 5000.0),
        ("pieces_6_sta", 5000.0), ("pieces_6_spi", 5000.0),
    ]
    for key, mx in new_set_fields:
        if key not in existing_set_keys:
            schema["kinds"]["set"].append({
                "key": key, "type": "float", "category": "6件套效果",
                "min": 0.0, "max": mx, "default": 0.0,
            })
    schema_path.write_text(json.dumps(schema, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    data_by_name = {}
    for name in PROTO_FILES:
        p = SCHEMA_DIR / name
        data_by_name[name] = (p, json.loads(p.read_text(encoding="utf-8")))

    # 2. Re-slot existing jewelry prototypes
    for name, (_, d) in data_by_name.items():
        for o in d["objects"]:
            if o["id"] == "item.base.frostwolf_ring":
                o["fields"]["equip_slot"] = "ring1"
                for loc, val in (("zh-CN", "霜狼血怒指环"), ("en-US", "Frostwolf War Ring")):
                    nk = o["fields"]["name_key"]
                    if nk in d["strings"][loc]:
                        d["strings"][loc][nk] = val
            elif o["id"] == "item.equip.arcane_signet":
                o["fields"]["equip_slot"] = "ring1"
            elif o["id"] == "item.equip.spirit_pendant":
                o["fields"]["equip_slot"] = "neck"

    # 3. Standalone jewelry & shoulder items -> put in builtin_prototypes.json
    bp_path, bp = data_by_name["builtin_prototypes.json"]
    standalone = [
        ("item.jewel.sapphire_amulet", "sapphire_amulet", "碧蓝护符", "Sapphire Amulet",
         "neck", "neck", ((224, 190, 86), (96, 210, 255)), "rare", 68,
         {"bonus_mana": 260, "bonus_int": 20, "bonus_magic_resist": 0.12, "gold_cost": 520}),
        ("item.jewel.ruby_ring", "ruby_ring", "绯红宝石指环", "Ruby Signet Ring",
         "ring1", "ring", ((232, 192, 92), (245, 86, 96)), "epic", 78,
         {"bonus_str": 18, "bonus_crit": 0.08, "bonus_damage": 16, "gold_cost": 640}),
        ("item.jewel.topaz_band", "topaz_band", "黄晶王者指环", "Topaz Sovereign Band",
         "ring2", "ring", ((226, 198, 118), (255, 214, 84)), "epic", 78,
         {"bonus_agi": 18, "bonus_aspd_pct": 0.12, "bonus_crit": 0.06, "gold_cost": 640}),
        ("item.jewel.titan_pauldrons", "titan_pauldrons", "泰坦精钢肩铠", "Titansteel Pauldrons",
         "shoulder", "shoulder", ((186, 198, 218), (244, 204, 92), (110, 210, 255)), "epic", 80,
         {"armor_class": "plate", "armor_type_grant": "heavy", "bonus_hp": 260, "bonus_armor": 16,
          "bonus_str": 20, "gold_cost": 720}),
        ("item.jewel.mooncloth_mantle", "mooncloth_mantle", "月布魔纹肩饰", "Mooncloth Mantle",
         "shoulder", "shoulder", ((126, 108, 196), (232, 206, 120), (150, 220, 255)), "epic", 76,
         {"armor_class": "cloth", "bonus_mana": 280, "bonus_int": 22, "bonus_armor": 8, "gold_cost": 620}),
    ]
    icon_plan = {}  # iid -> (file_stem, kind, style, rarity)
    bp_ids = {o["id"] for o in bp["objects"]}
    for iid, stem, zh, en, slot, art_kind, style, rarity, ilvl, extra in standalone:
        nk = f"str.{iid}"
        bp["strings"]["zh-CN"][nk] = zh
        bp["strings"]["en-US"][nk] = en
        fields = {"name_key": nk, "item_kind": "equipment", "rarity": rarity, "item_level": ilvl, "equip_slot": slot}
        if "armor_class" in extra:
            fields["armor_class"] = extra.pop("armor_class")
        fields.update(extra)
        rec = {"id": iid, "kind": "item", "base_id": "", "readonly": True, "fields": fields}
        if iid in bp_ids:
            next(o for o in bp["objects"] if o["id"] == iid)["fields"] = fields
        else:
            bp["objects"].append(rec)
        icon_plan[iid] = (stem, art_kind, style, rarity)

    # 4. Configure 6pc bonuses & fill member pieces up to 6 distinct slots for non-weapon sets
    palettes = update_slot_models_colors()
    # Collect all sets and existing member items across files
    sets_info = {}
    for name, (_, d) in data_by_name.items():
        for o in d["objects"]:
            if o["kind"] == "set":
                sets_info[o["id"]] = (name, o)
    cp_path, cp = data_by_name["class_prototypes.json"]
    cp_ids = {o["id"] for o in cp["objects"]}
    # Only fill classic/class armor sets (not weapon-only sets)
    fill_targets = set(TIER6_BY_SET.keys())

    for sid, (fname, sobj) in sets_info.items():
        t6 = TIER6_BY_SET.get(sid, {})
        for k, v in t6.items():
            sobj["fields"][k] = v

    # Build member lookup across all prototypes
    all_objs = [o for _, (_, d) in data_by_name.items() for o in d["objects"]]
    slot_zh = {"shoulder": ("肩铠", "Pauldrons"), "hands": ("护手", "Gauntlets"),
               "legs": ("护腿", "Legguards"), "feet": ("战靴", "Greaves"),
               "neck": ("护符", "Amulet")}
    for sid in sorted(fill_targets):
        members = [o for o in all_objs if o.get("kind") == "item" and o["fields"].get("set_id") == sid]
        occupied = {o["fields"].get("equip_slot") for o in members}
        sname_zh = ""
        for name, (_, d) in data_by_name.items():
            if name == sets_info[sid][0]:
                nk = sets_info[sid][1]["fields"].get("name_key", "")
                sname_zh = d["strings"]["zh-CN"].get(nk, sid.split(".")[-1])
        style = palettes.get(sid, ((160, 172, 192), (232, 194, 92), (110, 200, 255)))
        armor_cls = "none"
        for m in members:
            ac = m["fields"].get("armor_class")
            if ac and ac != "none":
                armor_cls = ac
                break
        ilvl = max((m["fields"].get("item_level", 65) for m in members), default=70)
        rarity = "epic"
        short_set = sid.rsplit(".", 1)[-1]
        for slot in ("shoulder", "hands", "legs", "feet", "neck"):
            if len(occupied) >= 6:
                break
            if slot in occupied:
                continue
            iid = f"item.set6.{short_set}_{slot}"
            nk = f"str.{iid}"
            zh_part, en_part = slot_zh[slot]
            cp["strings"]["zh-CN"][nk] = f"{sname_zh}{zh_part}"
            cp["strings"]["en-US"][nk] = f"{short_set.title()} {en_part}"
            fields = {
                "name_key": nk, "item_kind": "equipment", "rarity": rarity,
                "item_level": min(100, ilvl), "equip_slot": slot, "set_id": sid,
                "gold_cost": 560,
            }
            if armor_cls != "none":
                fields["armor_class"] = armor_cls
                fields["armor_type_grant"] = {"plate": "heavy", "mail": "medium", "leather": "light", "cloth": "light"}[armor_cls]
            if slot == "shoulder":
                fields.update({"bonus_hp": 210, "bonus_armor": 11, "bonus_str": 14, "bonus_crit": 0.04})
                icon_plan[iid] = (f"set6_{short_set}_{slot}", "legs" if slot == "legs" else ("feet" if slot == "feet" else "shoulder"), style, rarity)
            elif slot == "hands":
                fields.update({"bonus_str": 12, "bonus_agi": 12, "bonus_aspd_pct": 0.12})
                icon_plan[iid] = (f"set6_{short_set}_{slot}", "hands", style, rarity)
            elif slot == "legs":
                fields.update({"bonus_hp": 240, "bonus_armor": 12, "bonus_sta": 12})
                icon_plan[iid] = (f"set6_{short_set}_{slot}", "legs" if slot == "legs" else ("feet" if slot == "feet" else "shoulder"), style, rarity)
            elif slot == "feet":
                fields.update({"bonus_hp": 180, "bonus_armor": 9, "bonus_speed_pct": 0.1})
                icon_plan[iid] = (f"set6_{short_set}_{slot}", "legs" if slot == "legs" else ("feet" if slot == "feet" else "shoulder"), style, rarity)
            else:  # neck
                fields.update({"bonus_hp": 200, "bonus_crit": 0.06, "bonus_magic_resist": 0.1})
                icon_plan[iid] = (f"set6_{short_set}_{slot}", "neck", (style[1], style[2]), rarity)
            rec = {"id": iid, "kind": "item", "base_id": "", "readonly": True, "fields": fields}
            if iid in cp_ids:
                next(o for o in cp["objects"] if o["id"] == iid)["fields"] = fields
            else:
                cp["objects"].append(rec)
            occupied.add(slot)
            all_objs.append(rec)

    # Always plan icons for all item.set6.* entries (even on re-run after partial patch)
    kind_by_slot = {"shoulder": "shoulder", "hands": "hands", "legs": "legs", "feet": "feet", "neck": "neck"}
    for name, (_, d) in data_by_name.items():
        for o in d["objects"]:
            oid = o["id"]
            if o.get("kind") == "item" and oid.startswith("item.set6."):
                sid = o["fields"].get("set_id", "")
                slot = o["fields"].get("equip_slot", "shoulder")
                short_set = sid.rsplit(".", 1)[-1]
                st = palettes.get(sid, ((160, 172, 192), (232, 194, 92), (110, 200, 255)))
                style = (st[1], st[2]) if slot == "neck" else st
                icon_plan[oid] = (f"set6_{short_set}_{slot}", kind_by_slot.get(slot, "shoulder"), style, "epic")

    # 5. Add standalone items + a few signature set pieces to quartermaster shop
    wc_path, wc = data_by_name["wow_content_pack.json"]
    qm = next((o for o in wc["objects"] if o["id"] == "unit.npc.wow_quartermaster"), None)
    if qm is not None:
        cur = [s.strip() for s in qm["fields"].get("shop_items", "").split(",") if s.strip()]
        extra_shop = [s[0] for s in standalone]
        for s in extra_shop:
            if s not in cur:
                cur.append(s)
        qm["fields"]["shop_items"] = ",".join(cur)

    for name, (p, d) in data_by_name.items():
        p.write_text(compact_dump(d), encoding="utf-8")

    # Also keep legacy generator from reverting jewelry slots if re-run later
    gen_path = ROOT / "tools/artgen/generate_equipment_and_icons.py"
    gt = gen_path.read_text(encoding="utf-8")
    gt = gt.replace('"Frostwolf Band", "accessory", "ring_frost"', '"Frostwolf Band", "ring1", "ring_frost"')
    gt = gt.replace('"Signet of the Arcane Lord", "accessory", "ring_arcane"', '"Signet of the Arcane Lord", "ring1", "ring_arcane"')
    gt = gt.replace('"Pendant of the Emerald Dream", "accessory", "amulet_nature"', '"Pendant of the Emerald Dream", "neck", "amulet_nature"')
    gt = gt.replace('if slot not in ("none", "main_hand", "accessory"):', 'if slot not in ("none", "main_hand", "accessory", "neck", "ring1", "ring2", "shoulder"):')
    gt = gt.replace('if ac and ac != "none" and slot not in ("none", "accessory"):', 'if ac and ac != "none" and slot not in ("none", "accessory", "neck", "ring1", "ring2"):')
    gen_path.write_text(gt, encoding="utf-8")

    return icon_plan


def pack_into_wmap(icon_plan):
    # Draw item icons (1024 + 256)
    for iid, (stem, kind, style, rarity) in sorted(icon_plan.items()):
        im = draw_item_icon(kind, style, rarity)
        p = ASSETS / f"ui/icons/class_items/{stem}.png"
        im.save(p)
        im.resize((256, 256), Image.Resampling.LANCZOS).save(p.with_name(f"{stem}_256.png"))
    # Draw slot placeholders
    for k in ("neck", "ring", "shoulder"):
        draw_slot_placeholder(k)

    # Read all items from schemas
    items = {}
    for name in PROTO_FILES:
        d = json.loads((SCHEMA_DIR / name).read_text(encoding="utf-8"))
        for o in d["objects"]:
            if o["kind"] == "item":
                items[o["id"]] = o["fields"]

    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest.get("art_catalog", {})
    ui = cat.setdefault("ui", {})
    items_cat = dict(ui.get("icons_items", {}))

    # Add all class_items icons (including newly generated ones) and slot icons
    for p in sorted((ASSETS / "ui/icons/class_items").glob("*.png")):
        rel = p.relative_to(ASSETS).as_posix()
        builder.add_file(rel, p.read_bytes())
    for p in sorted((ASSETS / "ui/icons/slots").glob("*.png")):
        rel = p.relative_to(ASSETS).as_posix()
        builder.add_file(rel, p.read_bytes())

    for iid, flds in items.items():
        stem = iid.rsplit(".", 1)[-1]
        if iid in icon_plan:
            items_cat[iid] = f"ui/icons/class_items/{icon_plan[iid][0]}.png"
        else:
            for cand in (f"ui/icons/class_items/{stem}.png", f"ui/icons/wow_items/{stem}.png"):
                if cand in builder.entries:
                    items_cat[iid] = cand
                    break
    ui["icons_items"] = dict(sorted(items_cat.items()))

    protos_cat = cat.setdefault("prototypes", {})
    for iid, icon_rel in ui["icons_items"].items():
        protos_cat.setdefault(iid, {})["icon"] = icon_rel
    cat["prototypes"] = protos_cat
    pkg_manifest["art_catalog"] = cat

    # Update class_art_registry.json (also sync equip_slot for existing items)
    creg_rel = "ui/class_art_registry.json"
    creg = json.loads((builder.entries[creg_rel]).decode("utf-8"))
    creg.setdefault("items", {})
    for iid, icon_rel in ui["icons_items"].items():
        flds = items.get(iid, {})
        if iid not in creg["items"]:
            rarity = flds.get("rarity", "epic")
            creg["items"][iid] = {
                "icon": icon_rel,
                "rarity": rarity,
                "rarity_border_hex": RARITY_HEX.get(rarity, "#d6c8a0"),
                "equip_slot": flds.get("equip_slot", "none"),
                "armor_class": flds.get("armor_class", "none"),
                "set_id": flds.get("set_id", ""),
                "name_key": flds.get("name_key", ""),
            }
        else:
            creg["items"][iid]["icon"] = icon_rel
            if "equip_slot" in flds:
                creg["items"][iid]["equip_slot"] = flds["equip_slot"]
    creg_bytes = (json.dumps(creg, indent=2, ensure_ascii=False) + "\n").encode("utf-8")
    builder.add_file(creg_rel, creg_bytes)
    (ASSETS / "ui/class_art_registry.json").write_bytes(creg_bytes)

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Update disk asset_manifest.json hashes for changed files
    disk_manifest_path = ASSETS / "asset_manifest.json"
    disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))
    disk_manifest["art_catalog"] = cat  # catalog paths here are root-relative; re-prefix like pack_equipment_art
    def prefix_assets(obj):
        if isinstance(obj, dict):
            return {k: prefix_assets(v) for k, v in obj.items()}
        if isinstance(obj, list):
            return [prefix_assets(v) for v in obj]
        if isinstance(obj, str) and obj.split("/", 1)[0] in ("models", "textures", "ui", "previews"):
            return "assets/" + obj
        return obj
    disk_manifest["art_catalog"] = prefix_assets(cat)
    disk_sha = disk_manifest.get("sha256", {})
    for rel, h in sha_table.items():
        disk_sha[f"assets/{rel}"] = h
    disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
    disk_manifest_path.write_text(json.dumps(disk_manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    # Verify checksums
    after = read_wmap(wmap_path, verify=True)
    for iid, icon_rel in ui["icons_items"].items():
        assert icon_rel in after, f"missing {icon_rel} for {iid}"
    for k in ("neck", "ring", "shoulder"):
        assert f"ui/icons/slots/slot_{k}.png" in after
    print(f"[OK] Verified {len(items_cat)} item icons and slot icons in archive")


def main():
    plan = patch_schema_and_prototypes()
    print(f"[OK] Patched schemas & prototypes ({len(plan)} custom item icons planned)")
    pack_into_wmap(plan)


if __name__ == "__main__":
    main()
