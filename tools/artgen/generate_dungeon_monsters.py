"""Build 15 bespoke dungeon monsters: 3D PBR GLBs, portraits, icons, schema prototypes,
loot tables, and DungeonSystem theme pool bindings.

Usage:
  python tools/artgen/generate_dungeon_monsters.py
  python tools/artgen/pack_dungeon_monsters.py
"""
from __future__ import annotations

import json
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from dungeon_monster_models import MONSTER_BUILDERS
from gltf_kit import LoadedGLB, render_loaded, render_mesh
from class_icon_motifs import S, draw_bevel_frame, glow_circle, radial_bg, rgba_layer
from PIL import ImageFilter

# Monster definition table:
# key, unit_id, base_id, zh_name, en_name, tier ("normal"/"elite"), model_kind, scale, color_hex,
# fields overrides, ability_list, theme, style_of_icon (rarity border color)
MONSTER_SPECS = [
    # 血色修道院 Scarlet Monastery
    ("scarlet_zealot", "unit.dgn.scarlet_zealot", "unit.base.melee", "血色狂热者", "Scarlet Zealot", "normal",
     "scarlet_zealot", 1.08, "#e2e8f0",
     {"max_hp": 380, "armor": 8, "armor_type": "heavy", "attack_damage": 32, "attack_cooldown": 1.05, "move_speed": 4.3,
      "crit_chance": 0.12, "bounty_gold": 42, "bounty_exp": 62, "loot_table": "loot.dungeon.normal"},
     "ability.base.battle_roar", "ScarletMonastery", "normal"),
    ("scarlet_arcanist", "unit.dgn.scarlet_arcanist", "unit.base.ranged", "血色秘术师", "Scarlet Arcanist", "normal",
     "scarlet_arcanist", 1.06, "#f87171",
     {"max_hp": 240, "armor": 3, "magic_resist": 0.2, "attack_damage": 36, "attack_range": 8.5, "attack_cooldown": 1.4,
      "projectile_speed": 20.0, "damage_type": "magic", "max_mana": 150, "bounty_gold": 46, "bounty_exp": 68,
      "loot_table": "loot.dungeon.normal"},
     "ability.base.fire_storm", "ScarletMonastery", "ranged"),
    ("scarlet_paladin", "unit.dgn.scarlet_paladin", "unit.base.melee", "血色圣殿骑士长", "Scarlet Paladin Commander", "elite",
     "scarlet_paladin", 1.28, "#facc15",
     {"max_hp": 980, "armor": 15, "armor_type": "heavy", "attack_damage": 52, "attack_cooldown": 1.15, "move_speed": 3.9,
      "magic_resist": 0.2, "bounty_gold": 95, "bounty_exp": 140, "loot_table": "loot.dungeon.heroic"},
     "ability.base.holy_light", "ScarletMonastery", "elite"),

    # 熔火之心 Molten Core
    ("molten_firelord", "unit.dgn.molten_firelord", "unit.base.melee", "熔火烈焰领主", "Molten Firelord", "normal",
     "molten_firelord", 1.22, "#f97316",
     {"max_hp": 560, "armor": 10, "armor_type": "heavy", "attack_damage": 46, "attack_cooldown": 1.1, "move_speed": 4.2,
      "bounty_gold": 58, "bounty_exp": 86, "loot_table": "loot.dungeon.normal"},
     "ability.class.lava_burst", "MoltenCore", "normal"),
    ("molten_magma_hound", "unit.dgn.molten_magma_hound", "unit.base.melee", "熔核猎犬暴君", "Molten Core Hound", "normal",
     "molten_magma_hound", 1.2, "#fb923c",
     {"max_hp": 470, "armor": 7, "attack_damage": 42, "attack_cooldown": 0.85, "move_speed": 5.4, "crit_chance": 0.16,
      "bounty_gold": 52, "bounty_exp": 76, "loot_table": "loot.dungeon.normal"},
     "ability.class.charge", "MoltenCore", "hound"),
    ("molten_core_brute", "unit.dgn.molten_core_brute", "unit.base.melee", "熔岩巨核魔像", "Molten Core Colossus", "elite",
     "molten_core_brute", 1.38, "#ea580c",
     {"max_hp": 1450, "armor": 18, "armor_type": "heavy", "attack_damage": 68, "attack_range": 2.2, "attack_cooldown": 1.5,
      "move_speed": 3.2, "magic_resist": 0.22, "bounty_gold": 115, "bounty_exp": 170, "loot_table": "loot.dungeon.heroic"},
     "ability.base.war_stomp", "MoltenCore", "elite"),

    # 冰冠堡垒 Icecrown Citadel
    ("ice_frost_reaver", "unit.dgn.ice_frost_reaver", "unit.base.melee", "冰霜掠夺者", "Frost Reaver", "normal",
     "ice_frost_reaver", 1.1, "#7dd3fc",
     {"max_hp": 460, "armor": 11, "armor_type": "heavy", "attack_damage": 42, "attack_cooldown": 1.0, "move_speed": 4.4,
      "bounty_gold": 56, "bounty_exp": 82, "loot_table": "loot.dungeon.normal"},
     "ability.class.frost_shock", "IcecrownCitadel", "normal"),
    ("ice_cult_necro", "unit.dgn.ice_cult_necro", "unit.base.ranged", "诅咒教派死灵法师", "Cult of the Damned Necromancer", "normal",
     "ice_cult_necro", 1.08, "#38bdf8",
     {"max_hp": 290, "armor": 4, "magic_resist": 0.3, "attack_damage": 46, "attack_range": 9.0, "attack_cooldown": 1.5,
      "projectile_speed": 18.0, "damage_type": "magic", "max_mana": 180, "bounty_gold": 62, "bounty_exp": 92,
      "loot_table": "loot.dungeon.normal"},
     "ability.base.shadow_bolt", "IcecrownCitadel", "ranged"),
    ("ice_sindragosa_guard", "unit.dgn.ice_sindragosa_guard", "unit.base.melee", "辛达苟萨龙翼卫士", "Frostwyrm Wingguard", "elite",
     "ice_sindragosa_guard", 1.3, "#38bdf8",
     {"max_hp": 1220, "armor": 17, "armor_type": "heavy", "attack_damage": 62, "attack_cooldown": 1.1, "move_speed": 4.1,
      "magic_resist": 0.28, "bounty_gold": 120, "bounty_exp": 180, "loot_table": "loot.dungeon.heroic"},
     "ability.wow.blizzard", "IcecrownCitadel", "elite"),

    # 斯坦索姆 Stratholme
    ("strath_crypt_ghoul", "unit.dgn.strath_crypt_ghoul", "unit.base.melee", "墓穴瘟疫食尸鬼", "Crypt Plague Ghoul", "normal",
     "strath_crypt_ghoul", 1.12, "#a3e635",
     {"max_hp": 340, "armor": 5, "attack_damage": 34, "attack_cooldown": 0.8, "move_speed": 5.0, "crit_chance": 0.14,
      "bounty_gold": 38, "bounty_exp": 58, "loot_table": "loot.dungeon.normal"},
     "ability.base.taunt_roar", "Stratholme", "ghoul"),
    ("strath_plague_alchemist", "unit.dgn.strath_plague_alchemist", "unit.base.ranged", "瘟疫炼金术士", "Plague Alchemist", "normal",
     "strath_plague_alchemist", 1.08, "#84cc16",
     {"max_hp": 310, "armor": 5, "attack_damage": 40, "attack_range": 8.0, "attack_cooldown": 1.35,
      "projectile_speed": 17.0, "damage_type": "magic", "max_mana": 140, "bounty_gold": 54, "bounty_exp": 80,
      "loot_table": "loot.dungeon.normal"},
     "ability.base.dispel_magic", "Stratholme", "ranged"),
    ("strath_abomination", "unit.dgn.strath_abomination", "unit.base.melee", "血肉缝合憎恶", "Stitched Abomination", "elite",
     "strath_abomination", 1.42, "#65a30d",
     {"max_hp": 1580, "armor": 16, "armor_type": "heavy", "attack_damage": 64, "attack_range": 2.3, "attack_cooldown": 1.45,
      "move_speed": 3.1, "bounty_gold": 118, "bounty_exp": 175, "loot_table": "loot.dungeon.heroic"},
     "ability.base.war_stomp", "Stratholme", "elite"),

    # 黑暗神殿 Black Temple
    ("bt_fel_guard", "unit.dgn.bt_fel_guard", "unit.base.melee", "邪能魔血卫士", "Felblood Legionnaire", "normal",
     "bt_fel_guard", 1.2, "#22c55e",
     {"max_hp": 580, "armor": 13, "armor_type": "heavy", "attack_damage": 48, "attack_cooldown": 1.05, "move_speed": 4.3,
      "bounty_gold": 60, "bounty_exp": 88, "loot_table": "loot.dungeon.normal"},
     "ability.base.power_word_shield", "BlackTemple", "normal"),
    ("bt_shadow_acolyte", "unit.dgn.bt_shadow_acolyte", "unit.base.ranged", "暗影议会侍僧", "Shadow Council Acolyte", "normal",
     "bt_shadow_acolyte", 1.08, "#a855f7",
     {"max_hp": 300, "armor": 4, "magic_resist": 0.32, "attack_damage": 48, "attack_range": 9.2, "attack_cooldown": 1.4,
      "projectile_speed": 21.0, "damage_type": "magic", "max_mana": 180, "bounty_gold": 64, "bounty_exp": 95,
      "loot_table": "loot.dungeon.normal"},
     "ability.class.curse_agony", "BlackTemple", "ranged"),
    ("bt_demon_hunter", "unit.dgn.bt_demon_hunter", "unit.base.melee", "伊利达雷恶魔猎手", "Illidari Demon Hunter", "elite",
     "bt_demon_hunter", 1.26, "#4ade80",
     {"max_hp": 1080, "armor": 13, "attack_damage": 68, "attack_cooldown": 0.82, "move_speed": 5.0, "dodge_chance": 0.16,
      "crit_chance": 0.22, "bounty_gold": 125, "bounty_exp": 190, "loot_table": "loot.dungeon.heroic"},
     "ability.class.eviscerate", "BlackTemple", "elite"),
]

# Also repair unit.custom.ghoul / ogre in schemas so dungeons never reference map-only derived IDs
THEME_BOSSES = {
    "ScarletMonastery": ["unit.boss.archimonde", "unit.wow.ragnaros"],  # thematic raid bosses; keep strong iconic bosses per theme below
}
# Carefully chosen thematic bosses (all exist in schemas and are BossCaster):
THEME_BOSS_POOL = {
    "ScarletMonastery": ["unit.base.boss_warlord", "unit.boss.tichondrius"],
    "MoltenCore": ["unit.wow.ragnaros", "unit.boss.archimonde"],
    "IcecrownCitadel": ["unit.wow.lich_king", "unit.boss.kelthuzad"],
    "Stratholme": ["unit.boss.kelthuzad", "unit.wow.lich_king"],
    "BlackTemple": ["unit.wow.illidan", "unit.boss.kiljaeden"],
}


# ---------------------------------------------------------------------------
# Icon drawing for monsters (stylized monster portrait emblems)
# ---------------------------------------------------------------------------

def make_monster_icon(kind, style, tier):
    palettes = {
        "normal": (64, 150, 110), "ranged": (72, 120, 210), "elite": (176, 72, 230),
        "hound": (220, 108, 38), "ghoul": (112, 172, 52),
    }
    inner = palettes.get(style, (80, 130, 160))
    outer = (16, 14, 22)
    canvas = radial_bg(inner, outer).convert("RGBA")
    canvas = glow_circle(canvas, (S * 0.5, S * 0.45), S * 0.28, inner, blur=80, strength=0.75)
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    cx, cy = S * 0.5, S * 0.52
    # Palette by monster family
    skin_map = {
        "scarlet_zealot": ((196, 206, 222), (152, 26, 32)),
        "scarlet_arcanist": ((238, 212, 190), (176, 36, 46)),
        "scarlet_paladin": ((244, 210, 108), (176, 28, 34)),
        "molten_firelord": ((74, 64, 68), (255, 124, 32)),
        "molten_magma_hound": ((86, 62, 56), (255, 152, 44)),
        "molten_core_brute": ((96, 88, 88), (255, 176, 56)),
        "ice_frost_reaver": ((178, 214, 242), (60, 180, 250)),
        "ice_cult_necro": ((24, 40, 78), (110, 232, 255)),
        "ice_sindragosa_guard": ((132, 192, 236), (140, 245, 255)),
        "strath_crypt_ghoul": ((126, 156, 112), (170, 255, 80)),
        "strath_plague_alchemist": ((68, 86, 50), (180, 255, 70)),
        "strath_abomination": ((146, 170, 110), (196, 255, 90)),
        "bt_fel_guard": ((66, 76, 86), (110, 255, 88)),
        "bt_shadow_acolyte": ((40, 24, 68), (200, 120, 255)),
        "bt_demon_hunter": ((158, 120, 104), (104, 255, 76)),
    }
    skin, acc = skin_map.get(kind, ((180, 180, 190), (120, 220, 255)))
    dark = tuple(int(c * 0.5) for c in skin)
    # Shoulders / armor
    d.ellipse([S * 0.14, S * 0.68, S * 0.86, S * 1.12], fill=skin, outline=acc, width=10)
    # Head silhouette (horned helm or hood)
    hood_kinds = ("scarlet_arcanist", "ice_cult_necro", "strath_plague_alchemist", "bt_shadow_acolyte")
    hound_kinds = ("molten_magma_hound", "strath_crypt_ghoul")
    if kind in hood_kinds:
        d.polygon([(cx, S * 0.1), (S * 0.8, S * 0.38), (S * 0.72, S * 0.74), (S * 0.28, S * 0.74), (S * 0.2, S * 0.38)],
                  fill=skin, outline=acc, width=12)
        d.ellipse([S * 0.34, S * 0.34, S * 0.66, S * 0.66], fill=(14, 12, 20))
        for sx in (-1, 1):
            ex = cx + sx * S * 0.075
            d.ellipse([ex - 22, cy - 38, ex + 22, cy + 6], fill=acc)
    else:
        # Helm / skull dome
        d.rounded_rectangle([S * 0.28, S * 0.22, S * 0.72, S * 0.72], radius=90, fill=skin, outline=acc, width=12)
        if kind in hound_kinds or kind in ("molten_core_brute", "strath_abomination", "bt_fel_guard"):
            for sx in (-1, 1):
                d.polygon([(cx + sx * S * 0.22, S * 0.3), (cx + sx * S * 0.44, S * 0.1), (cx + sx * S * 0.4, S * 0.38)],
                          fill=acc if "molten" in kind or "fel" in kind else (230, 220, 190))
            # Muzzle & fangs
            d.polygon([(S * 0.34, S * 0.56), (S * 0.66, S * 0.56), (S * 0.6, S * 0.76), (S * 0.4, S * 0.76)], fill=dark)
            for fx in (0.39, 0.57):
                d.polygon([(S * fx, S * 0.56), (S * (fx + 0.045), S * 0.56), (S * (fx + 0.022), S * 0.68)], fill=(248, 240, 220))
            for sx in (-1, 1):
                ex = cx + sx * S * 0.09
                d.ellipse([ex - 26, cy - 80, ex + 26, cy - 28], fill=acc)
        else:
            # Visor slit / T-visor for knights
            d.polygon([(S * 0.31, S * 0.4), (S * 0.69, S * 0.4), (S * 0.69, S * 0.48), (S * 0.54, S * 0.48),
                       (S * 0.54, S * 0.68), (S * 0.46, S * 0.68), (S * 0.46, S * 0.48), (S * 0.31, S * 0.48)], fill=(18, 20, 28))
            # Horn crest
            for sx in (-1, 1):
                d.polygon([(cx + sx * S * 0.24, S * 0.32), (cx + sx * S * 0.4, S * 0.14), (cx + sx * S * 0.32, S * 0.38)], fill=acc)
    # Crossed weapon glint at bottom corners
    d.line([(S * 0.2, S * 0.86), (S * 0.36, S * 0.7)], fill=(230, 236, 245), width=14)
    d.line([(S * 0.8, S * 0.86), (S * 0.64, S * 0.7)], fill=(230, 236, 245), width=14)
    canvas = Image.alpha_composite(canvas, layer)
    border = (232, 182, 74) if tier == "elite" else (172, 184, 202)
    return draw_bevel_frame(canvas, border, gem=acc)


# Portrait renderer tuned for humanoid monsters (exclude held weapons by checking Hand bind pos)
def make_monster_portrait(mesh: LoadedGLB, out_path: Path, size=256):
    import numpy as np
    ov = {
        "Hips": (0, 0, 0), "Spine": (0, 0, 0), "Chest": (0, 0, 0), "Neck": (0, 0, 0),
        "Head": (0.02, -0.06, 0),
        "Arm_L": (-0.28, 0.18, 0.28), "Forearm_L": (-0.45, 0, 0.12), "Hand_L": (0, 0, 0),
        "Arm_R": (-0.28, -0.18, -0.28), "Forearm_R": (-0.45, 0, -0.12), "Hand_R": (0, 0, 0),
        "Clavicle_L": (0, -0.06, 0.04), "Clavicle_R": (0, 0.06, -0.04),
        "Thigh_L": (0, 0, 0.04), "Thigh_R": (0, 0, -0.04), "Shin_L": (0, 0, 0), "Shin_R": (0, 0, 0),
    }
    pos, nrm = mesh.pose("Idle", 0.0, override_rot=ov)
    hy_j = float(mesh.joint_world_pos("Head", "Idle", 0.0, override_rot=ov)[1])
    win_h = 0.82
    center_y = hy_j + 0.16 - win_h * 0.28
    arr = render_mesh(pos, mesh.col, mesh.idx.reshape(-1, 3), out_size=512, yaw=0.22, pitch=0.05,
                      bg=(20, 26, 38, 255), center_y=center_y, scale_px=512.0 / win_h,
                      uvs=mesh.uv, tex=mesh.albedo_np, normals=nrm)
    im = Image.fromarray(arr).convert("RGBA")
    draw = ImageDraw.Draw(im)
    draw.rounded_rectangle([4, 4, 507, 507], radius=48, outline=(214, 188, 120, 255), width=8)
    out_path.parent.mkdir(parents=True, exist_ok=True)
    im.save(out_path)
    im.resize((size, size), Image.Resampling.LANCZOS).save(out_path.with_name(out_path.stem.replace("_512", "") + ".png") if "_512" in out_path.stem else out_path)


def dump_wow_pack_compact(data):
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


def validate_schema(data, all_ids):
    schema = json.loads((ROOT / "schemas/object_schema.json").read_text(encoding="utf-8"))
    fields_by_kind = {k: {f["key"] for f in v} for k, v in schema["kinds"].items()}
    errs = []
    for o in data["objects"]:
        kind = o["kind"]
        for k, v in o.get("fields", {}).items():
            if k not in fields_by_kind.get(kind, set()):
                errs.append(f"{o['id']}: unknown field {k} for kind {kind}")
            if k in ("apply_buff", "summon_proto", "prereq_talent", "use_buff", "set_id") and v:
                if v not in all_ids:
                    errs.append(f"{o['id']}: broken ref {k}={v}")
    return errs


def main():
    models_meta = {}
    # 1. Build GLBs + previews + portraits + icons
    prev_dir = ASSETS / "previews" / "dungeon_monsters"
    prev_dir.mkdir(parents=True, exist_ok=True)
    for spec in MONSTER_SPECS:
        kind = spec[0]
        rm = MONSTER_BUILDERS[kind]()
        out_glb = ASSETS / f"models/units/{kind}.glb"
        rm.save_glb(out_glb)
        lm = LoadedGLB(out_glb)
        # Portrait 256 + 512
        make_monster_portrait(lm, ASSETS / f"ui/portraits/{kind}_512.png", size=512)
        # Thumbnail full body
        Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=384, yaw=0.62, pitch=0.16,
                                      zoom=0.95, bg=(20, 26, 38, 255))).save(ASSETS / f"previews/thumbs/{kind}.png")
        # Preview hero card
        lm_arr = render_loaded(lm, "Idle", 0.25, out_size=512, yaw=0.68, pitch=0.14,
                               zoom=1.0, bg=(20, 26, 38, 255))
        Image.fromarray(lm_arr).save(prev_dir / f"{kind}.png")
        # Icon
        icon = make_monster_icon(kind, spec[10], spec[5])
        icon_dir = ASSETS / "ui/icons/units"
        icon_dir.mkdir(parents=True, exist_ok=True)
        icon.save(icon_dir / f"{kind}.png")
        icon.resize((256, 256), Image.Resampling.LANCZOS).save(icon_dir / f"{kind}_256.png")

        anims = {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()}
        models_meta[kind] = {
            "path": f"models/units/{kind}.glb",
            "animations": anims,
            "bones": len(rm.joint_names),
            "joint_names": rm.joint_names,
            "vertices": int(len(rm.geo.pos)),
            "triangles": int(len(rm.geo.indices) // 3),
            "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"],
            "default_scale": spec[7],
            "collision_radius": 0.55 if spec[5] == "elite" else 0.45,
            "thumbnail": f"previews/thumbs/{kind}.png",
            "portrait": f"ui/portraits/{kind}.png",
            "portrait_512": f"ui/portraits/{kind}_512.png",
        }
        print(f"[OK] {kind}: {models_meta[kind]['vertices']} verts, {models_meta[kind]['triangles']} tris", flush=True)

    (ASSETS / "models/units/dungeon_monster_meta.json").write_text(
        json.dumps(models_meta, indent=2, ensure_ascii=False), encoding="utf-8")

    # 2. Patch schemas/wow_content_pack.json
    wc_path = ROOT / "schemas" / "wow_content_pack.json"
    wc = json.loads(wc_path.read_text(encoding="utf-8"))
    en, zh = wc["strings"]["en-US"], wc["strings"]["zh-CN"]
    objs = {o["id"]: o for o in wc["objects"]}

    all_ids = set()
    for rel in ("schemas/builtin_prototypes.json", "schemas/class_prototypes.json", "schemas/wow_content_pack.json"):
        for o in json.loads((ROOT / rel).read_text(encoding="utf-8"))["objects"]:
            all_ids.add(o["id"])
    for spec in MONSTER_SPECS:
        all_ids.add(spec[1])

    # Add / update 15 dungeon monsters
    for spec in MONSTER_SPECS:
        kind, uid, base_id, zh_name, en_name, tier, mk, scale, col, f_over, abil, theme, icon_style = spec
        nk = f"str.unit.dgn_{kind}"
        en[nk], zh[nk] = en_name, zh_name
        fields = {
            "name_key": nk,
            "model_kind": mk,
            "resource_type": "mana",
            "scale": float(scale),
            "color_hex": col,
            "ai_profile": "guard_leash",
            "collision_radius": 0.6 if tier == "elite" else 0.48,
            "mass": 3.0 if tier == "elite" else 1.5,
            "acquire_range": 8.0,
            "leash_range": 13.0,
            "ability_list": abil,
            **f_over,
        }
        # Ability mana requirement: ensure units have enough mana for their spell
        fields.setdefault("max_mana", 120.0)
        rec = {"id": uid, "kind": "unit", "base_id": base_id, "readonly": True, "fields": fields}
        if uid in objs:
            objs[uid]["fields"].update(fields)
        else:
            wc["objects"].append(rec)
            objs[uid] = rec

    # Give existing WoW dungeon monsters proper model_kind & max_mana so summons/casts never look broken
    existing_fix = {
        "unit.wow.core_hound": ("molten_magma_hound", 100.0),
        "unit.wow.scourge_abom": ("strath_abomination", 100.0),
        "unit.wow.scarlet_crusader": ("scarlet_zealot", 100.0),
        "unit.wow.infernal_golem": ("molten_core_brute", 120.0),
    }
    for uid, (mk, mana) in existing_fix.items():
        if uid in objs:
            objs[uid]["fields"]["model_kind"] = mk
            objs[uid]["fields"].setdefault("max_mana", mana)

    # Define schema-level replacements for unit.custom.ghoul / ogre so non-demo maps spawning dungeons also find them
    # (named unit.dgn.* avoids colliding with MapPacker's createDerived("unit.custom.ghoul"))
    for uid, base_id, name_zh, name_en, mk, col, hp, dmg, spd, armor in (
        ("unit.dgn.ghoul_raider", "unit.base.melee", "食尸鬼掠袭者", "Ghoul Raider", "ghoul", "#84cc16", 280, 30, 4.8, 4),
        ("unit.dgn.ogre_mauler", "unit.base.melee", "食人魔重击者", "Ogre Mauler", "ogre", "#a855f7", 560, 42, 3.4, 7),
    ):
        if uid not in objs:
            nk = f"str.unit.dgn_{uid.split('.')[-1]}"
            en[nk], zh[nk] = name_en, name_zh
            rec = {"id": uid, "kind": "unit", "base_id": base_id, "readonly": True,
                   "fields": {"name_key": nk, "model_kind": mk, "color_hex": col, "scale": 1.15 if mk == "ogre" else 1.0,
                              "max_hp": float(hp), "attack_damage": float(dmg), "move_speed": spd, "armor": float(armor),
                              "ai_profile": "guard_leash", "bounty_gold": 35, "bounty_exp": 50,
                              "loot_table": "loot.dungeon.normal"}}
            wc["objects"].append(rec)
            objs[uid] = rec
            all_ids.add(uid)

    # Bind 5 elite lieutenant minibosses for elite rooms (guard_leash so they don't trigger boss clear early!)
    # (Already covered by the 5 tier=='elite' monsters; ensure their fields are guard_leash.)

    errs = validate_schema(wc, all_ids)
    if errs:
        raise RuntimeError("Schema errors: " + "; ".join(errs))

    wc_path.write_text(dump_wow_pack_compact(wc), encoding="utf-8")
    print(f"[OK] wow_content_pack.json updated with {len(MONSTER_SPECS)} dungeon monsters (+2 fallback creeps)")

    # 3. Write pool manifest for C++ DungeonSystem reference / documentation
    pools = {}
    for theme in ("ScarletMonastery", "MoltenCore", "IcecrownCitadel", "Stratholme", "BlackTemple"):
        members = [s for s in MONSTER_SPECS if s[11] == theme]
        pools[theme] = {
            "trash_pool": [s[1] for s in members if s[5] == "normal"],
            "elite_pool": [s[1] for s in members if s[5] == "elite"],
            "boss_pool": THEME_BOSS_POOL[theme],
        }
    (ASSETS / "models/units/dungeon_monster_pools.json").write_text(
        json.dumps({"monsters": pools, "models": models_meta}, indent=2, ensure_ascii=False), encoding="utf-8")
    print("[OK] Wrote dungeon_monster_pools.json and dungeon_monster_meta.json")


if __name__ == "__main__":
    main()
