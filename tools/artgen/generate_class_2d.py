"""Generate 2D class assets (icons, emblems, armor mastery badges, set badges) and class_art_registry.json,
plus the missing vfx_kind flipbooks so every ability's vfx_kind has a matching sheet.

Usage (called from generate_classes.py or standalone):
  python tools/artgen/generate_class_2d.py
"""
from __future__ import annotations

import json
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

from class_icon_motifs import (
    ARMOR_MASTERIES,
    EMBLEM_MAP,
    ITEM_DRAW_STYLE,
    RARITY_COLORS,
    S,
    draw_armor_item,
    draw_bevel_frame,
    draw_weapon_item,
    emblem_druid,
    make_128,
    m_blink,
    m_chain_lightning,
    m_charge,
    m_consecration,
    m_curse_agony,
    m_entangling_roots,
    m_eviscerate,
    m_fan_of_knives,
    m_fire_storm,
    m_frost_nova,
    m_frost_shock,
    m_holy_light,
    m_holy_nova,
    m_judgement,
    m_lava_burst,
    m_mind_blast,
    m_moonfire,
    m_polymorph,
    m_rain_of_fire,
    m_shadow_bolt,
    m_shadow_bolt_leech,
    m_shadowstep,
    m_starfall,
    m_thunder_clap,
    m_war_roar,
    m_whirlwind,
    radial_bg,
    rgba_layer,
    glow_circle,
    regular_poly,
    t_avenging_wrath,
    t_chaos_flame,
    t_divine_shield,
    t_eclipse,
    t_elemental_overload,
    t_fire_combust,
    t_frost_shatter,
    t_holy_infuse,
    t_nature_blessing,
    t_poison_master,
    t_shadow_form,
    t_shadow_kill,
    t_shield_wall,
    t_soul_siphon,
    t_stormstrike,
    t_titan_grip,
)
from textures import make_flipbook

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"

# Ability icon key by ability ID (includes base abilities referenced in class Q/W/E/R slots)
ABILITY_VISUALS = {
    "ability.base.frost_nova": ("frost_nova", m_frost_nova, (34, 112, 188), (10, 34, 80)),
    "ability.base.fire_storm": ("fire_storm", m_fire_storm, (198, 74, 26), (62, 16, 8)),
    "ability.base.polymorph": ("polymorph", m_polymorph, (132, 72, 204), (38, 16, 82)),
    "ability.base.blink": ("blink", m_blink, (36, 120, 224), (12, 32, 88)),
    "ability.base.holy_light": ("holy_light", m_holy_light, (192, 146, 40), (56, 38, 8)),
    "ability.base.shadow_bolt": ("shadow_bolt", m_shadow_bolt, (108, 42, 168), (32, 10, 62)),
    "ability.base.entangling_roots": ("entangling_roots", m_entangling_roots, (44, 138, 54), (12, 46, 18)),
    "ability.base.thunder_clap": ("thunder_clap", m_thunder_clap, (180, 130, 32), (56, 36, 8)),
    "ability.base.battle_roar": ("battle_roar", m_war_roar, (176, 58, 32), (56, 14, 10)),
    "ability.class.mind_blast": ("mind_blast", m_mind_blast, (120, 44, 190), (34, 10, 64)),
    "ability.class.holy_nova": ("holy_nova", m_holy_nova, (198, 158, 46), (62, 42, 10)),
    "ability.class.charge": ("charge", m_charge, (192, 56, 32), (58, 12, 10)),
    "ability.class.whirlwind": ("whirlwind", m_whirlwind, (148, 54, 46), (42, 16, 18)),
    "ability.class.shadowstep": ("shadowstep", m_shadowstep, (74, 48, 128), (20, 12, 38)),
    "ability.class.fan_of_knives": ("fan_of_knives", m_fan_of_knives, (64, 136, 56), (16, 44, 18)),
    "ability.class.eviscerate": ("eviscerate", m_eviscerate, (156, 32, 40), (44, 8, 12)),
    "ability.class.rain_of_fire": ("rain_of_fire", m_rain_of_fire, (178, 40, 26), (52, 10, 12)),
    "ability.class.curse_agony": ("curse_agony", m_curse_agony, (116, 34, 158), (32, 8, 48)),
    "ability.class.judgement": ("judgement", m_judgement, (196, 146, 40), (58, 38, 8)),
    "ability.class.consecration": ("consecration", m_consecration, (188, 124, 28), (52, 32, 8)),
    "ability.class.moonfire": ("moonfire", m_moonfire, (48, 74, 170), (14, 20, 62)),
    "ability.class.starfall": ("starfall", m_starfall, (38, 118, 132), (10, 34, 52)),
    "ability.class.chain_lightning": ("chain_lightning", m_chain_lightning, (26, 116, 204), (8, 34, 78)),
    "ability.class.frost_shock": ("frost_shock", m_frost_shock, (34, 138, 192), (10, 40, 68)),
    "ability.class.lava_burst": ("lava_burst", m_lava_burst, (196, 56, 18), (56, 12, 8)),
}
# Give warlock's shadow bolt (吸血) a distinct icon id when bound in warlock Q slot (handled via slot-specific icon too)

TALENT_VISUALS = {
    "talent.mage.frost": ("t_mage_frost", t_frost_shatter, (40, 126, 208), (12, 36, 84), "冰霜"),
    "talent.mage.fire": ("t_mage_fire", t_fire_combust, (206, 72, 24), (60, 14, 8), "火焰"),
    "talent.priest.holy": ("t_priest_holy", t_holy_infuse, (198, 154, 48), (58, 40, 10), "神圣"),
    "talent.priest.shadow": ("t_priest_shadow", t_shadow_form, (102, 40, 168), (24, 8, 46), "暗影"),
    "talent.warrior.arms": ("t_warrior_arms", t_titan_grip, (176, 62, 38), (50, 16, 12), "武器"),
    "talent.warrior.prot": ("t_warrior_prot", t_shield_wall, (86, 104, 138), (24, 32, 48), "防护"),
    "talent.rogue.poison": ("t_rogue_poison", t_poison_master, (62, 140, 48), (16, 44, 14), "刺杀"),
    "talent.rogue.shadow": ("t_rogue_shadow", t_shadow_kill, (68, 42, 114), (18, 10, 34), "敏锐"),
    "talent.warlock.affl": ("t_warlock_affl", t_soul_siphon, (48, 134, 62), (12, 40, 18), "痛苦"),
    "talent.warlock.destro": ("t_warlock_destro", t_chaos_flame, (76, 156, 48), (20, 48, 14), "毁灭"),
    "talent.paladin.ret": ("t_paladin_ret", t_avenging_wrath, (200, 138, 32), (58, 34, 8), "惩戒"),
    "talent.paladin.prot": ("t_paladin_prot", t_divine_shield, (212, 172, 54), (64, 44, 10), "防护"),
    "talent.druid.bal": ("t_druid_bal", t_eclipse, (56, 88, 184), (14, 22, 60), "平衡"),
    "talent.druid.rest": ("t_druid_rest", t_nature_blessing, (42, 138, 66), (12, 42, 20), "恢复"),
    "talent.shaman.elem": ("t_shaman_elem", t_elemental_overload, (28, 118, 204), (8, 36, 76), "元素"),
    "talent.shaman.enh": ("t_shaman_enh", t_stormstrike, (46, 122, 196), (12, 36, 72), "增强"),
}

# Explicit user table mapping: 8 classes -> Q/W/E/R, armor mastery, sets & weapon sets, talent chain
CLASS_TABLE = [
    {
        "class_id": "mage", "name_zh": "法师", "hero_name_zh": "大法师", "unit_id": "unit.hero.mage",
        "armor_mastery": "cloth", "armor_mastery_text": "布甲（仅布甲）", "allowed_armor": ["cloth"],
        "damage_schools": "冰霜 / 火焰 / 奥术",
        "skills": [
            ("Q", "冰霜新星", "ability.base.frost_nova"),
            ("W", "烈焰风暴", "ability.base.fire_storm"),
            ("E", "变形术(变羊)", "ability.base.polymorph"),
            ("R", "奥术闪烁", "ability.base.blink"),
        ],
        "armor_set_name": "《大法师奥秘布甲》2件", "armor_set_ids": ["set.class.archmage"],
        "armor_item_ids": ["item.class.mage_hat", "item.class.mage_robe"],
        "weapon_set_name": "传奇《埃提耶什法杖》", "weapon_set_ids": [], "weapon_item_ids": ["item.class.mage_staff"],
        "special_note": "",
        "talents": ["talent.mage.frost", "talent.mage.fire"],
        "accent": "#38bdf8",
    },
    {
        "class_id": "priest", "name_zh": "牧师", "hero_name_zh": "大祭司", "unit_id": "unit.hero.priest",
        "armor_mastery": "cloth", "armor_mastery_text": "布甲（仅布甲）", "allowed_armor": ["cloth"],
        "damage_schools": "神圣治疗 / 暗影 / 奥术",
        "skills": [
            ("Q", "圣光术", "ability.base.holy_light"),
            ("W", "心灵震爆", "ability.class.mind_blast"),
            ("E", "暗影箭", "ability.base.shadow_bolt"),
            ("R", "神圣新星", "ability.class.holy_nova"),
        ],
        "armor_set_name": "《神谕圣徒布甲》2件", "armor_set_ids": ["set.class.oracle"],
        "armor_item_ids": ["item.class.priest_crown", "item.class.priest_robe"],
        "weapon_set_name": "传奇《祈福权杖》", "weapon_set_ids": [], "weapon_item_ids": ["item.class.priest_staff"],
        "special_note": "",
        "talents": ["talent.priest.holy", "talent.priest.shadow"],
        "accent": "#f8fafc",
    },
    {
        "class_id": "warrior", "name_zh": "战士", "hero_name_zh": "战神", "unit_id": "unit.hero.warrior",
        "armor_mastery": "plate", "armor_mastery_text": "板甲（全护甲）", "allowed_armor": ["plate", "mail", "leather", "cloth"],
        "damage_schools": "物理（重甲格挡）",
        "skills": [
            ("Q", "英勇冲锋", "ability.class.charge"),
            ("W", "雷霆一击", "ability.base.thunder_clap"),
            ("E", "旋风斩", "ability.class.whirlwind"),
            ("R", "战吼狂怒", "ability.base.battle_roar"),
        ],
        "armor_set_name": "《力量战神板甲》2件", "armor_set_ids": ["set.class.might"],
        "armor_item_ids": ["item.class.might_helm", "item.class.might_chest"],
        "weapon_set_name": "传奇双手《血吼战斧》", "weapon_set_ids": [], "weapon_item_ids": ["item.class.gorehowl"],
        "special_note": "",
        "talents": ["talent.warrior.arms", "talent.warrior.prot"],
        "accent": "#dc2626",
    },
    {
        "class_id": "rogue", "name_zh": "盗贼", "hero_name_zh": "暗影刺客", "unit_id": "unit.hero.rogue",
        "armor_mastery": "leather", "armor_mastery_text": "皮甲（皮/布甲）", "allowed_armor": ["leather", "cloth"],
        "damage_schools": "物理 + 自然剧毒",
        "skills": [
            ("Q", "暗影步伏击", "ability.class.shadowstep"),
            ("W", "剧毒刀扇", "ability.class.fan_of_knives"),
            ("E", "战吼狂怒", "ability.base.battle_roar"),
            ("R", "剔骨终结", "ability.class.eviscerate"),
        ],
        "armor_set_name": "《血牙刺客皮甲》2件", "armor_set_ids": ["set.class.bloodfang"],
        "armor_item_ids": ["item.class.bloodfang_hood", "item.class.bloodfang_chest"],
        "weapon_set_name": "《埃辛诺斯双刃》双持武器套装 2 件", "weapon_set_ids": ["set.weapon.warglaives"],
        "weapon_item_ids": ["item.weapon.warglaive_mh", "item.weapon.warglaive_oh"],
        "special_note": "双套装同时激活（血牙刺客 2 件 + 埃辛诺斯双刃 2 件）",
        "talents": ["talent.rogue.poison", "talent.rogue.shadow"],
        "accent": "#facc15",
    },
    {
        "class_id": "warlock", "name_zh": "术士", "hero_name_zh": "恶魔术士", "unit_id": "unit.hero.warlock",
        "armor_mastery": "cloth", "armor_mastery_text": "布甲（仅布甲）", "allowed_armor": ["cloth"],
        "damage_schools": "暗影 / 火焰",
        "skills": [
            ("Q", "暗影箭(吸血)", "ability.base.shadow_bolt"),
            ("W", "火焰之雨", "ability.class.rain_of_fire"),
            ("E", "痛苦诅咒", "ability.class.curse_agony"),
            ("R", "变形术", "ability.base.polymorph"),
        ],
        "armor_set_name": "《复仇恶魔布甲》2件", "armor_set_ids": ["set.class.nemesis"],
        "armor_item_ids": ["item.class.nemesis_skull", "item.class.nemesis_robe"],
        "weapon_set_name": "传奇《古尔丹法杖》", "weapon_set_ids": [], "weapon_item_ids": ["item.class.guldan_staff"],
        "special_note": "",
        "talents": ["talent.warlock.affl", "talent.warlock.destro"],
        "accent": "#9333ea",
    },
    {
        "class_id": "paladin", "name_zh": "圣骑士", "hero_name_zh": "白银之手", "unit_id": "unit.hero.paladin",
        "armor_mastery": "plate", "armor_mastery_text": "板甲（全护甲）", "allowed_armor": ["plate", "mail", "leather", "cloth"],
        "damage_schools": "物理 + 神圣奥术 + 火焰",
        "skills": [
            ("Q", "圣光审判", "ability.class.judgement"),
            ("W", "圣光奉献", "ability.class.consecration"),
            ("E", "圣光术", "ability.base.holy_light"),
            ("R", "战吼狂怒", "ability.base.battle_roar"),
        ],
        "armor_set_name": "《圣光十字军板甲》4件", "armor_set_ids": ["set.base.crusader"],
        "armor_item_ids": ["item.base.crusader_helm", "item.base.crusader_chest", "item.base.crusader_legs", "item.base.crusader_boots"],
        "weapon_set_name": "《骑士长剑+圣盾壁垒》", "weapon_set_ids": [],
        "weapon_item_ids": ["item.base.sword_1h", "item.base.shield_off"],
        "special_note": "",
        "talents": ["talent.paladin.ret", "talent.paladin.prot"],
        "accent": "#f59e0b",
    },
    {
        "class_id": "druid", "name_zh": "德鲁伊", "hero_name_zh": "丛林守护者", "unit_id": "unit.hero.druid",
        "armor_mastery": "leather", "armor_mastery_text": "皮甲（皮/布甲）", "allowed_armor": ["leather", "cloth"],
        "damage_schools": "自然 / 奥术 / 治疗",
        "skills": [
            ("Q", "自然缠绕(定身)", "ability.base.entangling_roots"),
            ("W", "月火术", "ability.class.moonfire"),
            ("E", "圣光愈合", "ability.base.holy_light"),
            ("R", "星辰坠落", "ability.class.starfall"),
        ],
        "armor_set_name": "《塞纳里奥丛林皮甲》2件", "armor_set_ids": ["set.class.cenarion"],
        "armor_item_ids": ["item.class.cenarion_helm", "item.class.cenarion_chest"],
        "weapon_set_name": "传奇《自然守护法杖》", "weapon_set_ids": [], "weapon_item_ids": ["item.class.druid_staff"],
        "special_note": "",
        "talents": ["talent.druid.bal", "talent.druid.rest"],
        "accent": "#22c55e",
    },
    {
        "class_id": "shaman", "name_zh": "萨满", "hero_name_zh": "先知萨满", "unit_id": "unit.hero.shaman",
        "armor_mastery": "mail", "armor_mastery_text": "锁甲（锁/皮/布甲）", "allowed_armor": ["mail", "leather", "cloth"],
        "damage_schools": "自然闪电 / 冰霜 / 火焰",
        "skills": [
            ("Q", "闪电链", "ability.class.chain_lightning"),
            ("W", "冰霜震击", "ability.class.frost_shock"),
            ("E", "熔岩爆裂", "ability.class.lava_burst"),
            ("R", "嗜血战吼", "ability.base.battle_roar"),
        ],
        "armor_set_name": "《大地之怒锁甲》2件", "armor_set_ids": ["set.class.earthfury"],
        "armor_item_ids": ["item.class.earthfury_helm", "item.class.earthfury_chest"],
        "weapon_set_name": "《毁灭之锤+风暴图腾盾》武器套装 2 件", "weapon_set_ids": ["set.weapon.doomhammer"],
        "weapon_item_ids": ["item.weapon.doomhammer", "item.weapon.totem_shield"],
        "special_note": "双套装同时激活（大地之怒 2 件 + 毁灭之锤与风暴图腾 2 件）",
        "talents": ["talent.shaman.elem", "talent.shaman.enh"],
        "accent": "#0ea5e9",
    },
]


def hex_rgb(h: str):
    h = h.lstrip("#")
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


def draw_skill_icon(ab_id: str, override_fn=None, bg_cols=None) -> Image.Image:
    key, fn, inner, outer = ABILITY_VISUALS[ab_id]
    if override_fn is not None:
        fn = override_fn
    if bg_cols is not None:
        inner, outer = bg_cols
    canvas = radial_bg(inner, outer).convert("RGBA")
    # Glow behind subject for luminous readability
    glow_c = (min(255, int(c * 1.4)) for c in inner)
    canvas = glow_circle(canvas, (S * 0.5, S * 0.5), S * 0.3, tuple(glow_c), blur=70, strength=0.7)
    layer = rgba_layer()
    fn(ImageDraw.Draw(layer), S)
    canvas = Image.alpha_composite(canvas, layer)
    border = tuple(min(255, int(c * 1.15)) for c in inner)
    return draw_bevel_frame(canvas, border, gem=(border if key in ("holy_light", "thunder_clap") else None))


def draw_talent_icon(talent_id: str) -> Image.Image:
    _, fn, inner, outer, branch = TALENT_VISUALS[talent_id]
    canvas = radial_bg(inner, outer).convert("RGBA")
    # Golden talent-tree frame base
    layer = rgba_layer()
    fn(ImageDraw.Draw(layer), S)
    canvas = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(canvas, (238, 190, 82), inner_line=(72, 48, 12), gem=(255, 215, 95))


def draw_item_icon(item_id: str, rarity: str, armor_class: str) -> Image.Image:
    slot, style = ITEM_DRAW_STYLE[item_id]
    border = RARITY_COLORS.get(rarity, (210, 200, 160))
    # Rich dark background with rarity-tinted inner glow so epic purple / legendary orange pop
    inner = tuple(min(255, int(border[k] * 0.55 + 40)) for k in range(3))
    outer = (16, 14, 22)
    canvas = radial_bg(inner, outer).convert("RGBA")
    layer = rgba_layer()
    d = ImageDraw.Draw(layer)
    if slot == "weapon":
        draw_weapon_item(d, S, style)
    else:
        draw_armor_item(d, S, slot, style, armor_class or "plate")
    canvas = Image.alpha_composite(canvas, layer)
    return draw_bevel_frame(canvas, border, gem=border)


def generate_all_class_2d():
    from PIL import ImageFont
    font_path = "C:/Windows/Fonts/msyh.ttc"
    font_bold = "C:/Windows/Fonts/msyhbd.ttc"

    reg_path = ASSETS / "ui" / "class_art_registry.json"
    icon_root = ASSETS / "ui" / "icons"

    registry = {
        "version": 1,
        "description": "WCE 8-class art & progression registry (matches schemas/class_prototypes.json object IDs)",
        "path_convention": "Paths inside wce_hd_art.wmap are root-relative; when mounting directory assets/, prefix with 'assets/'.",
        "armor_masteries": {},
        "classes": {},
        "skills": {},
        "talents": {},
        "items": {},
        "sets": {},
        "fx_vfx_map": {},
    }

    # --- 1. Armor mastery badges (4 icons with crisp emblem + Chinese armor type tag) ---
    mastery_badge_motifs = {
        "cloth": lambda d: d.polygon([(S*0.28,S*0.2),(S*0.72,S*0.2),(S*0.84,S*0.46),(S*0.66,S*0.5),(S*0.7,S*0.84),(S*0.3,S*0.84),(S*0.34,S*0.5),(S*0.16,S*0.46)], fill=(110,170,255), outline=(225,242,255), width=10),
        "leather": lambda d: d.polygon([(S*0.3,S*0.2),(S*0.7,S*0.2),(S*0.78,S*0.82),(S*0.22,S*0.82)], fill=(160,104,50), outline=(235,195,135), width=10),
        "mail": lambda d: None,  # drawn separately
        "plate": lambda d: d.polygon([(S*0.26,S*0.18),(S*0.74,S*0.18),(S*0.82,S*0.44),(S*0.74,S*0.82),(S*0.26,S*0.82),(S*0.18,S*0.44)], fill=(205,214,230), outline=(250,214,100), width=12),
    }
    for m_key, (label_zh, (inner, outer)) in ARMOR_MASTERIES.items():
        c = radial_bg(inner, outer).convert("RGBA")
        lay = rgba_layer()
        d = ImageDraw.Draw(lay)
        if m_key == "mail":
            # chainmail ring cluster
            for r in range(6):
                for col in range(6):
                    cx = S * (0.26 + col * 0.095) + (S * 0.045 if r % 2 else 0)
                    cy = S * (0.24 + r * 0.1)
                    d.ellipse([cx - S*0.045, cy - S*0.045, cx + S*0.045, cy + S*0.045], outline=(215, 232, 248), width=10)
                    d.ellipse([cx - S*0.03, cy - S*0.03, cx + S*0.03, cy + S*0.03], outline=(70, 100, 130), width=5)
        elif m_key == "leather":
            # hide vest with stitched seams
            d.polygon([(S*0.3,S*0.2),(S*0.46,S*0.2),(S*0.5,S*0.38),(S*0.54,S*0.2),(S*0.7,S*0.2),(S*0.78,S*0.82),(S*0.22,S*0.82)], fill=(166,108,54), outline=(240,204,142), width=10)
            for y in range(int(S*0.28), int(S*0.76), int(S*0.08)):
                d.line([(S*0.47, y), (S*0.53, y+12)], fill=(255, 226, 170), width=6)
        else:
            mastery_badge_motifs[m_key](d)
        c = Image.alpha_composite(c, lay)
        c = draw_bevel_frame(c, (220, 190, 120))
        rel = f"ui/icons/armor_mastery/{m_key}.png"
        make_128(c, ASSETS / rel)
        registry["armor_masteries"][m_key] = {
            "label_zh": label_zh, "icon": rel,
            "allowed_for_classes": [cl["class_id"] for cl in CLASS_TABLE if m_key in cl["allowed_armor"]],
        }

    # --- 2. Per-class emblem, skills Q/W/E/R, talents, sets & items ---
    set_meta_cache = {}
    cp_path = ROOT / "schemas" / "class_prototypes.json"
    bp_path = ROOT / "schemas" / "builtin_prototypes.json"
    all_protos = []
    all_zh = {}
    for p in (bp_path, cp_path):
        if p.exists():
            j = json.loads(p.read_text(encoding="utf-8"))
            all_protos.extend(j.get("objects", []))
            all_zh.update(j.get("strings", {}).get("zh-CN", {}))
    proto_by_id = {o["id"]: o for o in all_protos}

    # Skill icons (all distinct skill IDs, plus custom leech icon variant for warlock Q)
    for ab_id, (key, fn, inner, outer) in ABILITY_VISUALS.items():
        icon = draw_skill_icon(ab_id)
        rel = f"ui/icons/class_skills/{key}.png"
        make_128(icon, ASSETS / rel)
        name_zh = all_zh.get(proto_by_id.get(ab_id, {}).get("fields", {}).get("name_key", ""), key)
        registry["skills"][ab_id] = {
            "icon": rel, "name_key": proto_by_id.get(ab_id, {}).get("fields", {}).get("name_key", ""),
            "name_zh": name_zh, "icon_key": key,
        }
    # Special leeching shadow bolt icon used by warlock Q display
    leech_icon = draw_skill_icon("ability.base.shadow_bolt", override_fn=m_shadow_bolt_leech,
                                 bg_cols=(138, 28, 88), inner=None) if False else None
    canvas_leech = draw_skill_icon("ability.base.shadow_bolt", override_fn=m_shadow_bolt_leech)
    make_128(canvas_leech, ASSETS / "ui/icons/class_skills/shadow_bolt_leech.png")
    registry["skills"]["ability.class.shadow_bolt_leech"] = {
        "icon": "ui/icons/class_skills/shadow_bolt_leech.png",
        "name_zh": "暗影箭(吸血)", "base_ability_id": "ability.base.shadow_bolt", "icon_key": "shadow_bolt_leech",
    }

    # Talent icons
    for t_id, (t_key, fn, inner, outer, branch) in TALENT_VISUALS.items():
        ic = draw_talent_icon(t_id)
        rel = f"ui/icons/talents/{t_key}.png"
        make_128(ic, ASSETS / rel, size=128)
        make_128(ic, ASSETS / f"ui/icons/talents/{t_key}_256.png", size=256)
        proto = proto_by_id.get(t_id, {}).get("fields", {})
        registry["talents"][t_id] = {
            "icon": rel, "icon_256": f"ui/icons/talents/{t_key}_256.png",
            "name_key": proto.get("name_key", ""), "name_zh": all_zh.get(proto.get("name_key", ""), t_id),
            "branch": branch, "tier": proto.get("tier", 1), "max_rank": proto.get("max_rank", 3),
            "prereq_talent": proto.get("prereq_talent", ""), "class_restriction": proto.get("class_restriction", ""),
        }

    # Item icons
    for item_id, (slot, style) in ITEM_DRAW_STYLE.items():
        p = proto_by_id.get(item_id, {}).get("fields", {})
        rarity = p.get("rarity", "rare")
        ac = p.get("armor_class") or "plate"
        ic = draw_item_icon(item_id, rarity, ac)
        short = item_id.replace("item.class.", "class/").replace("item.weapon.", "weapon/").replace("item.base.", "base/")
        rel = f"ui/icons/class_items/{short}.png"
        make_128(ic, ASSETS / rel)
        # Flat alias path by clean item key (e.g. ui/icons/class_items/mage_staff.png)
        flat_name = style + ".png"
        flat_rel = f"ui/icons/class_items/{flat_name}"
        make_128(ic, ASSETS / flat_rel)
        registry["items"][item_id] = {
            "icon": flat_rel, "icon_full": rel,
            "rarity": rarity, "rarity_border_hex": "#%02x%02x%02x" % RARITY_COLORS.get(rarity, (200, 200, 200)),
            "equip_slot": p.get("equip_slot", slot), "armor_class": p.get("armor_class", ""),
            "set_id": p.get("set_id", ""),
            "name_key": p.get("name_key", ""), "name_zh": all_zh.get(p.get("name_key", ""), style),
        }

    # Set badges (9 sets + paladin crusader already 1 of the 9 total across schemas)
    all_set_ids = sorted({o["id"] for o in all_protos if o["kind"] == "set"})
    for s_id in all_set_ids:
        p = proto_by_id[s_id]["fields"]
        s_key = s_id.replace("set.class.", "").replace("set.weapon.", "").replace("set.base.", "")
        # Set emblem uses class emblem style if class set, else weapon set dual motif
        class_hint = s_key if s_key in EMBLEM_MAP else {
            "archmage": "mage", "oracle": "priest", "might": "warrior", "bloodfang": "rogue",
            "nemesis": "warlock", "cenarion": "druid", "earthfury": "shaman", "crusader": "paladin",
            "warglaives": "rogue", "doomhammer": "shaman",
        }.get(s_key, "warrior")
        emblem_fn, inner, outer, border = EMBLEM_MAP[class_hint]
        c = radial_bg(inner, outer).convert("RGBA")
        lay = rgba_layer()
        emblem_fn(ImageDraw.Draw(lay), S)
        c = Image.alpha_composite(c, lay)
        # Gold set medallion double-ring frame
        from PIL import ImageDraw as IDraw
        from class_icon_motifs import draw_bevel_frame as dbf
        c = dbf(c, (245, 198, 85) if "weapon" not in s_id else (190, 225, 255))
        # Set piece bonus text rendered on bottom banner
        banner = Image.new("RGBA", (S, 170), (16, 14, 24, 230))
        bd = ImageDraw.Draw(banner)
        try:
            f_small = ImageFont.truetype(font_path, 64)
        except Exception:
            f_small = ImageFont.load_default()
        bonus_txt = "2件套 + 4件套" if p.get("pieces_4_dmg_pct") or p.get("pieces_4_hp_regen") else "2件套激活"
        bbox = bd.textbbox((0, 0), bonus_txt, font=f_small)
        bd.text(((S - (bbox[2] - bbox[0])) / 2, 48), bonus_txt, font=f_small, fill=(255, 228, 130, 255))
        c.paste(banner, (0, S - 175), banner)
        rel = f"ui/icons/sets/{s_key}.png"
        make_128(c, ASSETS / rel, size=256)
        registry["sets"][s_id] = {
            "icon": rel, "name_key": p.get("name_key", ""),
            "name_zh": all_zh.get(p.get("name_key", ""), s_key),
            "pieces_2": {k: v for k, v in p.items() if k.startswith("pieces_2_") and v},
            "pieces_4": {k: v for k, v in p.items() if k.startswith("pieces_4_") and v},
            "member_items": [iid for iid, f in ((iid, proto_by_id[iid]["fields"]) for iid in ITEM_DRAW_STYLE if iid in proto_by_id) if f.get("set_id") == s_id],
        }

    # Class entries
    for cl in CLASS_TABLE:
        cid = cl["class_id"]
        emblem_fn, e_inner, e_outer, e_border = EMBLEM_MAP[cid]
        ec = radial_bg(e_inner, e_outer).convert("RGBA")
        lay = rgba_layer()
        emblem_fn(ImageDraw.Draw(lay), S)
        ec = Image.alpha_composite(ec, lay)
        ec = draw_bevel_frame(ec, e_border)
        emblem_rel = f"ui/icons/classes/{cid}_emblem.png"
        make_128(ec, ASSETS / emblem_rel, size=256)
        # Also plain emblem badge without QWER decoration

        skills_qwer = {}
        for key, label_zh, ab_id in cl["skills"]:
            icon_ref = registry["skills"][ab_id]["icon"]
            # Warlock Q custom leech icon
            if cid == "warlock" and key == "Q":
                icon_ref = "ui/icons/class_skills/shadow_bolt_leech.png"
            elif cid == "druid" and key == "E":
                # Druid E 圣光愈合 -> dedicated healing leaf/light icon (holy_light shared base visual tinted emerald)
                heal_leaf = draw_skill_icon("ability.base.holy_light", override_fn=m_holy_light, bg_cols=((34, 150, 92), (10, 48, 28)))
                make_128(heal_leaf, ASSETS / "ui/icons/class_skills/holy_heal_leaf.png")
                icon_ref = "ui/icons/class_skills/holy_heal_leaf.png"
            elif cid == "shaman" and key == "R":
                # Bloodlust war roar -> crimson/cyan bloodlust rune icon
                blood_roar = draw_skill_icon("ability.base.battle_roar", bg_cols=((196, 38, 48), (52, 6, 14)))
                make_128(blood_roar, ASSETS / "ui/icons/class_skills/bloodlust_roar.png")
                icon_ref = "ui/icons/class_skills/bloodlust_roar.png"
            skills_qwer[key] = {
                "label_zh": label_zh, "ability_id": ab_id, "icon": icon_ref,
            }

        # Class talent tree structure (tier 1 -> tier 2 vertical chain with prereq link)
        t1, t2 = cl["talents"]
        t1_info = registry["talents"][t1]
        t2_info = registry["talents"][t2]
        talent_tree = {
            "class_restriction": cid,
            "nodes": [
                {
                    "id": t1, "name_zh": t1_info["name_zh"], "branch": t1_info["branch"], "tier": t1_info["tier"],
                    "max_rank": t1_info["max_rank"], "icon": t1_info["icon"], "prereq": None,
                    "pos": {"x": 0.5, "y": 0.22},
                },
                {
                    "id": t2, "name_zh": t2_info["name_zh"], "branch": t2_info["branch"], "tier": t2_info["tier"],
                    "max_rank": t2_info["max_rank"], "icon": t2_info["icon"], "prereq": t1,
                    "pos": {"x": 0.5, "y": 0.72},
                },
            ],
            "edges": [{"from": t1, "to": t2, "prereq_rule": f"learn {t1} before {t2}"}],
            "chain_text_zh": f"{t1_info['name_zh'].split('（')[0]} → {t2_info['name_zh'].split('（')[0]}",
        }

        registry["classes"][cid] = {
            "name_zh": cl["name_zh"],
            "hero_name_zh": cl["hero_name_zh"],
            "unit_id": cl["unit_id"],
            "model_kind": cid,  # matches model registry key models/<class>
            "model_path": f"models/classes/{cid}.glb",
            "icon": emblem_rel,
            "emblem": emblem_rel,
            "portrait": f"ui/portraits/{cid}.png",
            "portrait_512": f"ui/portraits/{cid}_512.png",
            "accent_hex": cl["accent"],
            "armor_mastery": cl["armor_mastery"],
            "armor_mastery_text": cl["armor_mastery_text"],
            "armor_mastery_icon": registry["armor_masteries"][cl["armor_mastery"]]["icon"],
            "allowed_armor_classes": cl["allowed_armor"],
            "damage_schools_text": cl["damage_schools"],
            "skills_qwer": skills_qwer,
            "equipment_combo": {
                "armor_set_name": cl["armor_set_name"],
                "armor_set_ids": cl["armor_set_ids"],
                "armor_item_ids": cl["armor_item_ids"],
                "armor_item_icons": [registry["items"][i]["icon"] for i in cl["armor_item_ids"] if i in registry["items"]],
                "weapon_set_name": cl["weapon_set_name"],
                "weapon_set_ids": cl["weapon_set_ids"],
                "weapon_item_ids": cl["weapon_item_ids"],
                "weapon_item_icons": [registry["items"][i]["icon"] for i in cl["weapon_item_ids"] if i in registry["items"]],
                "active_sets_together": list(cl["armor_set_ids"]) + list(cl["weapon_set_ids"]),
                "special_note": cl["special_note"],
            },
            "talent_tree": talent_tree,
        }

    # --- 3. Missing vfx_kind flipbooks (9 vfx_kind values across builtin + class prototypes) ---
    fx_dir = ASSETS / "textures" / "fx"
    fx_dir.mkdir(parents=True, exist_ok=True)
    all_vfx = ["blink", "death", "entangling_roots", "fire_storm", "frost_nova", "holy_light", "polymorph", "shadow_bolt", "thunder_clap"]
    for vk in all_vfx:
        info = make_flipbook(vk, fx_dir, frame_size=256, cols=4, rows=4, fps=30)
        # map path relative to assets root
        registry["fx_vfx_map"][vk] = info["sheet"]

    reg_path.parent.mkdir(parents=True, exist_ok=True)
    reg_path.write_text(json.dumps(registry, indent=2, ensure_ascii=False), encoding="utf-8")

    # Generate icon contact sheet for visual verification
    save_class_2d_overview(registry)
    print(f"[OK] Wrote {reg_path} ({len(registry['skills'])} skills, {len(registry['talents'])} talents, "
          f"{len(registry['items'])} items, {len(registry['sets'])} sets, {len(registry['fx_vfx_map'])} FX sheets)")
    return registry


def save_class_2d_overview(reg):
    out = ASSETS / "previews" / "class_2d_overview.png"
    W, H = 1960, 2180
    canvas = Image.new("RGB", (W, H), (20, 24, 34))
    d = ImageDraw.Draw(canvas)
    try:
        f_title = ImageFont.truetype("C:/Windows/Fonts/msyhbd.ttc", 30)
        f_txt = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 20)
        f_sm = ImageFont.truetype("C:/Windows/Fonts/msyh.ttc", 16)
    except Exception:
        f_title = f_txt = f_sm = ImageFont.load_default()

    d.text((28, 18), "WCE 8 职业专属美术：徽章 / Q·W·E·R / 套装武器图标 / 限定天赋树", font=f_title, fill=(248, 222, 140))
    row_h = 250
    for i, (cid, cl) in enumerate(reg["classes"].items()):
        y0 = 80 + i * row_h
        d.rounded_rectangle([20, y0, W - 20, y0 + row_h - 12], radius=18, fill=(30, 37, 50), outline=hex_rgb(cl["accent_hex"]), width=2)
        # Emblem + name
        em = Image.open(ASSETS / cl["icon"]).convert("RGBA").resize((110, 110), Image.Resampling.LANCZOS)
        canvas.paste(em, (34, y0 + 18), em)
        short_armor = {"mage": "布甲", "priest": "布甲", "warrior": "板甲", "rogue": "皮/布", "warlock": "布甲", "paladin": "板甲", "druid": "皮/布", "shaman": "锁/皮/布"}[cid]
        d.text((38, y0 + 132), f"{cl['name_zh']} [{short_armor}]", font=f_sm, fill=(230, 236, 245))

        # Q/W/E/R icons + labels
        d.text((176, y0 + 12), f"伤害学派: {cl['damage_schools_text']}", font=f_sm, fill=(205, 214, 228))
        for j, hk in enumerate(("Q", "W", "E", "R")):
            sk = cl["skills_qwer"][hk]
            ic = Image.open(ASSETS / sk["icon"]).convert("RGBA").resize((92, 92), Image.Resampling.LANCZOS)
            x = 176 + j * 146
            canvas.paste(ic, (x, y0 + 42), ic)
            d.rectangle([x + 2, y0 + 44, x + 26, y0 + 66], fill=(20, 24, 32))
            d.text((x + 6, y0 + 44), hk, font=f_sm, fill=(255, 215, 95))
            label = sk["label_zh"]
            d.text((x, y0 + 138), label if len(label) <= 7 else label[:7], font=f_sm, fill=(240, 244, 250))

        # Armor + weapon item icons
        d.text((794, y0 + 12), cl["equipment_combo"]["armor_set_name"], font=f_sm, fill=(210, 170, 255))
        for k, p_rel in enumerate(cl["equipment_combo"]["armor_item_icons"]):
            ic = Image.open(ASSETS / p_rel).convert("RGBA").resize((84, 84), Image.Resampling.LANCZOS)
            canvas.paste(ic, (794 + k * 90, y0 + 40), ic)
        d.text((1246, y0 + 12), "武器:" + cl["equipment_combo"]["weapon_set_name"], font=f_sm, fill=(255, 176, 86))
        for k, p_rel in enumerate(cl["equipment_combo"]["weapon_item_icons"]):
            ic = Image.open(ASSETS / p_rel).convert("RGBA").resize((84, 84), Image.Resampling.LANCZOS)
            canvas.paste(ic, (1246 + k * 90, y0 + 40), ic)

        # 2 talent icons with chain arrow
        t_nodes = cl["talent_tree"]["nodes"]
        for k, nd in enumerate(t_nodes):
            ic = Image.open(ASSETS / nd["icon"]).convert("RGBA").resize((88, 88), Image.Resampling.LANCZOS)
            x = 1620 + k * 150
            canvas.paste(ic, (x, y0 + 38), ic)
            d.text((x - 4, y0 + 130), nd["name_zh"].split("（")[0], font=f_sm, fill=(255, 230, 140))
        if len(t_nodes) == 2:
            d.line([(1620 + 94, y0 + 82), (1620 + 140, y0 + 82)], fill=(255, 215, 95), width=4)
            d.polygon([(1620 + 140, y0 + 82), (1620 + 128, y0 + 75), (1620 + 128, y0 + 89)], fill=(255, 215, 95))

        # Note / mastery strip at bottom of row
        note = cl["equipment_combo"]["special_note"] or f"限定天赋：{cl['talent_tree']['chain_text_zh']}"
        d.text((176, y0 + 182), note, font=f_sm, fill=(185, 210, 240))

    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out)


if __name__ == "__main__":
    generate_all_class_2d()
