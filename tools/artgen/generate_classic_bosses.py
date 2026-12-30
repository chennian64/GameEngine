"""Generate & pack classic Warcraft raid bosses (Onyxia, C'Thun, Kael'thas, Lady Vashj) plus
4 previously-unpackaged-in-dungeons raid bosses (Kel'Thuzad, Kil'jaeden, Archimonde, Nefarian).

Produces:
  - 4 new Boss GLBs + 2 summon GLBs (with PBR atlases & 5 clips) -> merged into assets/wce_hd_art.wmap
  - Portraits (256/512), turnarounds, skill icons (16), item icons (6), new VFX flipbooks (5)
  - Updates schemas/wow_content_pack.json idempotently (units, summons, abilities, items, loot tables, strings)
  - Updates manifest.json art_catalog (models, characters_extra, fx, ui icon maps, prototypes, bosses) & sha256
"""
from __future__ import annotations

import json
import math
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from wmap_packer import WmapBuilder, read_wmap, sha256_hex
from gltf_kit import LoadedGLB
from generate_hd import verify_hd
from classic_boss_models import (
    NEW_BOSS_MODEL_BUILDERS, SUMMON_MODEL_BUILDERS,
)
from generate_bosses import make_boss_portrait, make_turnaround, make_anims_sheet
from generate_boss_2d_vfx import (
    _make_skill_icon, make_item_icon, _motif_meteor, _motif_skull, _motif_ice_cube,
    _motif_fireball, _motif_storm_bolt, draw_crown_item, _motif_bloodlust,
)
import class_icon_motifs as M

# ---------------------------------------------------------------------------
# Boss metadata (models & UI cards)
# ---------------------------------------------------------------------------

NEW_BOSSES = [
    {
        "key": "onyxia", "unit_id": "unit.boss.onyxia", "model_kind": "onyxia",
        "name_zh": "奥妮克希亚", "full_name_zh": "奥妮克希亚（奥妮克希亚的巢穴首领）",
        "name_en": "Onyxia, Brood Mother of the Black Dragonflight",
        "title_zh": "黑龙军团主母 · 奥妮克希亚的巢穴", "weapon": "黑龙之息三叉戟",
        "accent": (255, 122, 32), "accent_hex": "#ff7a20", "color_hex": "#ff7a20",
        "scale": 1.9, "max_hp": 3400.0, "armor": 18.0, "attack_damage": 96.0, "attack_range": 3.6,
        "move_speed": 3.2, "projectile_speed": 0.0, "unit_level": 11, "window": (0.40, 0.86, 0.18),
        "abilities": ["ability.boss.onyxia_breath", "ability.boss.onyxia_wing_blast",
                      "ability.boss.onyxia_lair_swarm", "ability.boss.onyxia_magma_nova"],
        "loot_table": "loot.classic.onyxia",
    },
    {
        "key": "cthun", "unit_id": "unit.boss.cthun", "model_kind": "cthun",
        "name_zh": "克苏恩", "full_name_zh": "千眼之魔克苏恩（安其拉神殿首领）",
        "name_en": "C'Thun, the Old God of Madness",
        "title_zh": "千眼之魔 · 安其拉神殿", "weapon": "古神眼棱与触须",
        "accent": (196, 72, 255), "accent_hex": "#c448ff", "color_hex": "#c448ff",
        "scale": 1.75, "max_hp": 3600.0, "armor": 17.0, "attack_damage": 88.0, "attack_range": 7.0,
        "move_speed": 1.4, "projectile_speed": 22.0, "unit_level": 12, "window": (0.45, 1.05, 0.22),
        "abilities": ["ability.boss.cthun_eye_beam", "ability.boss.cthun_dark_gaze",
                      "ability.boss.cthun_summon_tentacles", "ability.boss.cthun_madness"],
        "loot_table": "loot.classic.cthun",
    },
    {
        "key": "kaelthas", "unit_id": "unit.boss.kaelthas", "model_kind": "kaelthas",
        "name_zh": "凯尔萨斯·逐日者", "full_name_zh": "凯尔萨斯·逐日者（风暴要塞首领）",
        "name_en": "Kael'thas Sunstrider, Lord of the Blood Elves",
        "title_zh": "血精灵之王 · 风暴要塞", "weapon": "逐日者烈焰法杖",
        "accent": (255, 176, 56), "accent_hex": "#ffb038", "color_hex": "#ffb038",
        "scale": 1.85, "max_hp": 3100.0, "armor": 15.0, "attack_damage": 92.0, "attack_range": 6.5,
        "move_speed": 3.4, "projectile_speed": 22.0, "unit_level": 11, "window": (0.40, 0.84, 0.18),
        "abilities": ["ability.boss.kael_pyroblast", "ability.boss.kael_phoenix_summon",
                      "ability.boss.kael_flame_strike", "ability.boss.kael_arcane_barrage"],
        "loot_table": "loot.classic.kaelthas",
    },
    {
        "key": "vashj", "unit_id": "unit.boss.vashj", "model_kind": "vashj",
        "name_zh": "瓦斯琪女士", "full_name_zh": "瓦斯琪女士（毒蛇神殿首领）",
        "name_en": "Lady Vashj, Sea Witch of Coilfang",
        "title_zh": "纳迦海妖女王 · 毒蛇神殿", "weapon": "珊瑚巨弓与蛇刃",
        "accent": (64, 232, 206), "accent_hex": "#40e8ce", "color_hex": "#40e8ce",
        "scale": 1.85, "max_hp": 3200.0, "armor": 16.0, "attack_damage": 90.0, "attack_range": 7.5,
        "move_speed": 3.3, "projectile_speed": 24.0, "unit_level": 11, "window": (0.40, 0.86, 0.18),
        "abilities": ["ability.boss.vashj_multishot", "ability.boss.vashj_lightning_chain",
                      "ability.boss.vashj_poison_nova", "ability.boss.vashj_tidal_wave"],
        "loot_table": "loot.classic.vashj",
    },
]

SUMMON_UNITS = [
    {
        "id": "unit.summon.onyx_whelp", "model_kind": "molten_magma_hound", "name_zh": "黑龙雏龙", "name_en": "Onyxia Whelp",
        "scale": 0.85, "max_hp": 260.0, "armor": 8.0, "attack_damage": 26.0, "attack_range": 1.8, "move_speed": 4.0,
        "ability_list": "",
    },
    {
        "id": "unit.summon.cthun_tentacle", "model_kind": "cthun_tentacle", "name_zh": "克苏恩触须", "name_en": "C'Thun Tentacle",
        "scale": 1.1, "max_hp": 300.0, "armor": 10.0, "attack_damage": 30.0, "attack_range": 2.2, "move_speed": 2.4,
        "ability_list": "ability.boss.cthun_tentacle_whip",
    },
    {
        "id": "unit.summon.phoenix", "model_kind": "phoenix", "name_zh": "凯尔萨斯的凤凰", "name_en": "Phoenix of Kael'thas",
        "scale": 1.3, "max_hp": 280.0, "armor": 6.0, "attack_damage": 32.0, "attack_range": 5.5, "move_speed": 4.6,
        "projectile_speed": 22.0, "ability_list": "",
    },
]

# 16 signature boss abilities (all use engine-supported spell_effect/target_type combinations)
NEW_ABILITIES = [
    # Onyxia
    ("onyxia_breath", "Q", "奥妮克希亚深呼吸", "Onyxia's Deep Breath", "point_aoe", "aoe_damage", "fire", "onyxia_breath",
     _motif_fireball, (255, 140, 36), (54, 16, 6), [210, 320, 440, 580], [11, 10, 9, 8], 5.5, 13.0,
     {"apply_buff": "buff.base.fiery_burn", "buff_duration": 5.0}),
    ("onyxia_wing_blast", "W", "龙翼打击", "Wing Buffet", "self_aoe", "dash_knockback", "physical", "thunder_clap",
     M.m_whirlwind, (232, 156, 80), (44, 26, 16), [170, 260, 360, 470], [9, 8, 7, 6], 6.5, 0.0,
     {"knockback_dist": 4.0}),
    ("onyxia_lair_swarm", "E", "召唤黑龙雏龙", "Brood of Onyxia", "point_aoe", "summon", "fire", "summon_portal",
     _motif_bloodlust, (255, 118, 42), (46, 14, 8), None, [22, 20, 18, 16], 3.0, 11.0,
     {"summon_proto": "unit.summon.onyx_whelp", "summon_count": 2, "summon_duration": 25.0}),
    ("onyxia_magma_nova", "R", "熔岩灭世新星", "Magma Cataclysm", "self_aoe", "zone_dot", "fire", "fire_storm",
     _motif_meteor, (255, 96, 20), (56, 12, 4), [480, 720, 960, 1260], [24, 21, 18, 15], 8.0, 0.0,
     {"apply_buff": "buff.base.fiery_burn", "buff_duration": 4.0}),
    # C'Thun
    ("cthun_eye_beam", "Q", "克苏恩眼棱", "Eye Beam of C'Thun", "point_aoe", "chain", "shadow", "cthun_eye_beam",
     _motif_skull, (196, 72, 255), (34, 10, 54), [150, 230, 320, 420], [8, 7, 6, 5], 6.0, 13.0,
     {"chain_bounces": 4}),
    ("cthun_dark_gaze", "W", "黑暗凝视", "Dark Gaze", "point_aoe", "aoe_damage", "shadow", "cthun_gaze",
     M.m_mind_blast if hasattr(M, "m_mind_blast") else _motif_skull, (168, 52, 232), (24, 8, 40),
     [190, 290, 400, 520], [12, 11, 10, 9], 5.5, 12.0,
     {"apply_buff": "buff.wow.sw_pain", "buff_duration": 5.0}),
    ("cthun_summon_tentacles", "E", "古神触须丛生", "Rise of the Tentacles", "point_aoe", "summon", "shadow", "summon_portal",
     _motif_skull, (176, 92, 220), (28, 16, 42), None, [22, 20, 18, 16], 3.5, 10.0,
     {"summon_proto": "unit.summon.cthun_tentacle", "summon_count": 2, "summon_duration": 28.0}),
    ("cthun_madness", "R", "疯狂陨石降临", "Meteor of Madness", "point_aoe", "meteor_summon", "shadow", "infernal_crash",
     _motif_meteor, (204, 96, 255), (36, 12, 48), [240, 360, 480, 620], [25, 22, 19, 16], 6.0, 12.0,
     {"summon_proto": "unit.summon.cthun_tentacle", "summon_count": 1, "summon_duration": 26.0,
      "apply_buff": "buff.wow.sw_pain", "buff_duration": 5.0}),
    # Kael'thas
    ("kael_pyroblast", "Q", "逐日者炎爆", "Sunstrider Pyroblast", "point_aoe", "aoe_damage", "fire", "pyroblast",
     _motif_fireball, (255, 152, 48), (58, 18, 6), [220, 340, 470, 620], [7, 6, 5, 4], 4.5, 13.0,
     {"apply_buff": "buff.base.fiery_burn", "buff_duration": 4.0}),
    ("kael_phoenix_summon", "W", "凤凰涅槃", "Summon Phoenix", "point_aoe", "summon", "fire", "kael_phoenix",
     _motif_bloodlust, (255, 186, 64), (62, 22, 8), None, [26, 23, 20, 17], 3.0, 11.0,
     {"summon_proto": "unit.summon.phoenix", "summon_count": 1, "summon_duration": 32.0}),
    ("kael_flame_strike", "E", "烈焰风暴", "Flamestrike", "point_aoe", "zone_dot", "fire", "fire_storm",
     _motif_meteor, (255, 120, 36), (56, 14, 6), [520, 780, 1040, 1380], [14, 12, 10, 9], 5.5, 12.0,
     {"apply_buff": "buff.base.fiery_burn", "buff_duration": 4.0}),
    ("kael_arcane_barrage", "R", "奥术弹幕洪流", "Arcane Barrage", "point_aoe", "chain", "arcane", "arcane_missiles",
     M.m_arcane_explosion if hasattr(M, "m_arcane_explosion") else M.m_starfall, (150, 110, 255), (22, 12, 58),
     [160, 250, 350, 460], [10, 9, 8, 7], 6.0, 12.0,
     {"chain_bounces": 5}),
    # Lady Vashj
    ("vashj_multishot", "Q", "娜迦多重射击", "Naga Multishot", "point_aoe", "chain", "nature", "hunter_multi_shot",
     M.m_fan_of_knives, (92, 238, 186), (12, 46, 38), [170, 260, 360, 470], [6, 5, 4, 3], 6.0, 14.0,
     {"chain_bounces": 3}),
    ("vashj_lightning_chain", "W", "潮汐闪电链", "Tidal Chain Lightning", "point_aoe", "chain", "nature", "chain_lightning",
     _motif_storm_bolt, (110, 232, 255), (12, 36, 54), [180, 280, 390, 510], [8, 7, 6, 5], 6.0, 13.0,
     {"chain_bounces": 6}),
    ("vashj_poison_nova", "E", "剧毒新星", "Venom Nova", "self_aoe", "aoe_damage", "nature", "vashj_nova",
     M.m_poison_fan if hasattr(M, "m_poison_fan") else M.m_consecration, (82, 248, 152), (10, 42, 24),
     [200, 310, 430, 560], [13, 11, 9, 8], 7.5, 0.0,
     {"apply_buff": "buff.base.entangled", "buff_duration": 4.0}),
    ("vashj_tidal_wave", "R", "怒涛狂潮", "Tidal Wave", "point_aoe", "aoe_damage", "frost", "blizzard",
     M.m_hurricane if hasattr(M, "m_hurricane") else M.m_blizzard if hasattr(M, "m_blizzard") else M.m_frost_shock,
     (72, 206, 255), (8, 32, 58), [240, 370, 510, 670], [15, 13, 11, 9], 6.5, 12.0,
     {"apply_buff": "buff.base.frost_slow", "buff_duration": 5.0}),
]

# Extra minor ability for summoned tentacle to use
EXTRA_ABILITY = (
    "cthun_tentacle_whip", "Q", "触须鞭笞", "Tentacle Lash", "self_aoe", "aoe_damage", "physical", "war_stomp",
    M.m_whirlwind, (168, 96, 150), (32, 16, 30), [45, 65, 90, 120], [6, 5, 4, 3], 3.6, 0.0, {},
)

# Legendary / Epic signature loot items
NEW_ITEMS = [
    ("dragon_tooth_pendant", "龙牙饰物", "Drake Fang Talisman", "epic", "accessory",
     {"bonus_attack_power": 48.0, "bonus_crit": 0.03, "bonus_hit": 0.02, "gold_cost": 800},
     "draconic_breath", (212, 68, 24)),
    ("onyxia_scale_cloak", "奥妮克希亚鳞片披风", "Onyxia Scale Cloak", "epic", "chest",
     {"bonus_armor": 120.0, "bonus_sta": 22.0, "bonus_magic_resist": 0.12, "gold_cost": 760},
     "thunder_clap", (212, 68, 24)),
    ("cthun_eye_staff", "克苏恩之眼法杖", "Staff of the Old God Eye", "legendary", "main_hand",
     {"weapon_handedness": "two_hand", "weapon_min_dmg": 72.0, "weapon_max_dmg": 108.0, "weapon_attack_speed": 0.5556,
      "bonus_spell_damage": 68.0, "bonus_int": 24.0, "bonus_sta": 18.0, "gold_cost": 1050},
     "eye_staff", (196, 72, 255)),
    ("mishundare_crown", "密苏达尔·夺脑者头冠", "Mish'undare, Circlet of the Mind Flayer", "epic", "head",
     {"bonus_int": 28.0, "bonus_spell_damage": 36.0, "bonus_mana": 200.0, "bonus_crit": 0.025, "gold_cost": 920},
     "crown", (196, 72, 255)),
    ("kt_flamestrike_blade", "烈焰之击", "Felo'melorn Flamestrike", "legendary", "main_hand",
     {"weapon_handedness": "two_hand", "weapon_min_dmg": 333.0, "weapon_max_dmg": 500.0, "weapon_attack_speed": 3.83,
      "bonus_spell_damage": 52.0, "bonus_attack_power": 90.0, "bonus_crit": 0.03, "gold_cost": 1150},
     "flame_blade", (255, 140, 32)),
    ("vashj_cobra_fang", "毒蛇神殿之牙", "Fang of the Serpent Shrink", "epic", "main_hand",
     {"weapon_handedness": "one_hand", "weapon_min_dmg": 122.0, "weapon_max_dmg": 183.0, "weapon_attack_speed": 1.76,
      "bonus_agi": 24.0, "bonus_attack_power": 58.0, "bonus_crit": 0.03, "gold_cost": 860},
     "cobra_fang", (64, 232, 206)),
]

LOOT_TABLES = [
    ("loot.classic.onyxia", "奥妮克希亚的宝藏", "item.classic.dragon_tooth_pendant:0.22,item.classic.onyxia_scale_cloak:0.24"),
    ("loot.classic.cthun", "克苏恩的古神宝藏", "item.classic.cthun_eye_staff:0.18,item.classic.mishundare_crown:0.26"),
    ("loot.classic.kaelthas", "凯尔萨斯的逐日者宝库", "item.classic.kt_flamestrike_blade:0.18,item.classic.mishundare_crown:0.2"),
    ("loot.classic.vashj", "瓦斯琪女士的潮汐宝库", "item.classic.vashj_cobra_fang:0.24,item.classic.mishundare_crown:0.18"),
]


# ---------------------------------------------------------------------------
# Item & custom icon motifs (1024x1024 canvas)
# ---------------------------------------------------------------------------

def _icon_dragon_fang(d, S):
    pts = [(S * 0.32, S * 0.16), (S * 0.68, S * 0.16), (S * 0.62, S * 0.5), (S * 0.5, S * 0.86), (S * 0.38, S * 0.5)]
    d.polygon(pts, fill=(236, 222, 192), outline=(120, 68, 32), width=14)
    d.polygon([(S * 0.32, S * 0.16), (S * 0.5, S * 0.12), (S * 0.5, S * 0.86), (S * 0.38, S * 0.5)], fill=(255, 248, 228))
    d.arc([S * 0.26, S * 0.06, S * 0.74, S * 0.34], 200, 340, fill=(255, 170, 60), width=22)


def _icon_cloak(d, S):
    d.polygon([(S * 0.3, S * 0.14), (S * 0.7, S * 0.14), (S * 0.86, S * 0.86), (S * 0.5, S * 0.76), (S * 0.14, S * 0.86)],
              fill=(96, 26, 28), outline=(236, 156, 52), width=18)
    d.polygon([(S * 0.5, S * 0.3), (S * 0.6, S * 0.5), (S * 0.5, S * 0.68), (S * 0.4, S * 0.5)], fill=(255, 128, 36))
    d.line([(S * 0.24, S * 0.82), (S * 0.5, S * 0.72), (S * 0.76, S * 0.82)], fill=(236, 156, 52), width=14)


def _icon_eye_staff(d, S):
    d.line([(S * 0.34, S * 0.9), (S * 0.62, S * 0.3)], fill=(120, 66, 96), width=36)
    d.ellipse([S * 0.36, S * 0.08, S * 0.78, S * 0.44], fill=(240, 228, 214), outline=(176, 64, 220), width=18)
    d.ellipse([S * 0.51, S * 0.14, S * 0.63, S * 0.38], fill=(48, 16, 68))
    d.ellipse([S * 0.54, S * 0.2, S * 0.6, S * 0.32], fill=(196, 92, 255))


def _icon_flame_blade(d, S):
    d.polygon([(S * 0.62, S * 0.06), (S * 0.74, S * 0.2), (S * 0.44, S * 0.68), (S * 0.34, S * 0.58)],
              fill=(255, 190, 72), outline=(255, 96, 24), width=14)
    d.polygon([(S * 0.62, S * 0.06), (S * 0.64, S * 0.28), (S * 0.39, S * 0.63), (S * 0.34, S * 0.58)], fill=(255, 244, 180))
    d.line([(S * 0.26, S * 0.5), (S * 0.52, S * 0.76)], fill=(232, 180, 68), width=26)
    d.line([(S * 0.34, S * 0.64), (S * 0.18, S * 0.88)], fill=(110, 42, 30), width=24)


def _icon_cobra_fang(d, S):
    d.polygon([(S * 0.66, S * 0.08), (S * 0.78, S * 0.14), (S * 0.46, S * 0.72), (S * 0.36, S * 0.62)],
              fill=(120, 248, 214), outline=(22, 96, 84), width=14)
    d.polygon([(S * 0.28, S * 0.52), (S * 0.54, S * 0.78), (S * 0.46, S * 0.86), (S * 0.2, S * 0.6)],
              fill=(212, 178, 84), outline=(80, 58, 20), width=10)
    d.line([(S * 0.32, S * 0.7), (S * 0.2, S * 0.9)], fill=(36, 120, 104), width=22)
    for i in range(3):
        x = S * (0.62 + i * 0.06)
        y = S * (0.16 + i * 0.1)
        d.ellipse([x, y, x + S * 0.06, y + S * 0.06], fill=(90, 255, 170))


ITEM_ICON_DRAWERS = {
    "draconic_breath": lambda d, S: _icon_dragon_fang(d, S),
    "thunder_clap": lambda d, S: _icon_cloak(d, S),
    "eye_staff": lambda d, S: _icon_eye_staff(d, S),
    "crown": lambda d, S: draw_crown_item(d, S, (188, 92, 232), (248, 204, 96), (110, 240, 255), shape="crown"),
    "flame_blade": lambda d, S: _icon_flame_blade(d, S),
    "cobra_fang": lambda d, S: _icon_cobra_fang(d, S),
}


# ---------------------------------------------------------------------------
# Procedural 4x4 additive VFX flipbooks (pure numpy, 1024x1024 per sheet)
# ---------------------------------------------------------------------------

def render_custom_vfx_frame(kind: str, u: float, seed: int) -> np.ndarray:
    S = 256
    yy, xx = np.mgrid[0:S, 0:S].astype(np.float32)
    dx = (xx / (S - 1)) * 2.0 - 1.0
    dy = (yy / (S - 1)) * 2.0 - 1.0
    rr = np.hypot(dx, dy)
    ang = np.arctan2(dy, dx)
    fade = max(0.0, 1.0 - u)
    rng = np.random.default_rng(seed + int(u * 10000))
    noise = rng.random((16, 16)).astype(np.float32)
    noise_img = np.asarray(Image.fromarray((noise * 255).astype(np.uint8)).resize((S, S), Image.Resampling.BILINEAR), dtype=np.float32) / 255.0

    R_exp = 0.15 + 0.85 * (u ** 0.55)
    ring = np.exp(-((rr - R_exp) ** 2) / 0.008) * fade
    glow = np.exp(-(rr ** 2) / (0.05 + 0.28 * u)) * fade

    if kind == "onyxia_breath":
        # Fan-shaped sweeping dragon breath cone from bottom toward top
        vx, vy = dx, dy + 0.9
        dist = np.hypot(vx, vy)
        ang_c = np.arctan2(vx, -vy)
        in_cone = np.clip((0.58 - np.abs(ang_c)) * 6.0, 0, 1)
        reach = 0.3 + 1.5 * min(1.0, u * 2.4)
        body = np.clip((reach * (0.6 + 0.6 * noise_img) - dist) * 4.0, 0, 1) * in_cone * (1 - u ** 1.6)
        core = np.exp(-(dist ** 2) / 0.12) * max(0.0, 1 - u * 2.5)
        r, g, b = 255 * (body + core), 120 * body + 220 * core, 24 * body + 120 * core
    elif kind == "cthun_eye_beam":
        # Dark violet cosmic eye-beam burst with green inner soul rays
        spokes = np.power(np.maximum(0, np.cos(ang * 9 + u * 14)), 14) * np.exp(-(rr ** 2) / 0.55) * (1 - u)
        r, g, b = 170 * (ring + spokes + glow) + 40 * ring, 60 * (ring + glow) + 220 * spokes, 255 * (ring + spokes + glow)
    elif kind == "cthun_gaze":
        # Mad gaze ripple: concentric sanity rings + swirling spiral arms
        spiral = np.power(np.maximum(0, np.sin(ang * 4 + rr * 18 - u * 22)), 3) * np.exp(-(rr ** 2) / 0.4) * fade
        ripples = np.exp(-((rr - (u * 1.1 - 0.15)) ** 2) / 0.004) * fade + np.exp(-((rr - (u * 0.85 - 0.1)) ** 2) / 0.004) * fade
        r, g, b = 195 * (spiral + ripples + glow), 60 * (spiral + ripples), 255 * (spiral + ripples + glow)
    elif kind == "kael_phoenix":
        # Rising phoenix wings of flame + starburst
        star = np.power(np.maximum(0, np.cos(ang * 6 + u * 3)), 10) * np.exp(-(rr ** 2) / (0.2 + 0.4 * u)) * fade
        plume = np.exp(-((np.abs(dx) - 0.45 * (1 - u * 0.5)) ** 2) / 0.02) * np.exp(-((dy + 0.15) ** 2) / 0.28) * (0.6 + 0.6 * noise_img) * fade
        r, g, b = 255 * (ring + star + plume + glow), 150 * (ring + star + glow) + 80 * plume, 40 * (ring + star + glow)
    else:  # vashj_nova (venom / tidal emerald wave)
        bubbles = np.zeros_like(rr)
        for k in range(24):
            a = k * math.tau / 24.0 + u * 1.5
            rad = (u * 1.05 + ((k * 7) % 5) * 0.04) % 1.15
            bx, by = math.cos(a) * rad, math.sin(a) * rad
            bubbles += np.exp(-(((dx - bx) ** 2 + (dy - by) ** 2) / 0.0018)) * fade
        wave = np.exp(-((rr - R_exp) ** 2) / 0.012) * fade + np.exp(-((rr - R_exp * 0.65) ** 2) / 0.015) * fade * 0.8
        r, g, b = 40 * (wave + bubbles) + 80 * glow, 240 * (wave + bubbles + glow), 150 * (wave + bubbles) + 220 * glow

    alpha = np.clip(np.maximum.reduce([np.abs(r), np.abs(g), np.abs(b)]) / 255.0, 0, 1)
    out = np.stack([np.clip(r, 0, 255), np.clip(g, 0, 255), np.clip(b, 0, 255), alpha * 255.0], axis=-1)
    return out.astype(np.uint8)


def generate_custom_vfx(vk: str, name_zh: str, fx_dir: Path):
    seed = 9100 + sum((i + 1) * ord(c) for i, c in enumerate(vk))
    sheet = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
    for f in range(16):
        im = Image.fromarray(render_custom_vfx_frame(vk, f / 15.0, seed), mode="RGBA")
        sheet.paste(im, ((f % 4) * 256, (f // 4) * 256))
    rel = f"textures/fx/{vk}_sheet.png"
    sheet.save(fx_dir / f"{vk}_sheet.png")
    return {
        "sheet": rel, "name_zh": name_zh,
        "frame_width": 256, "frame_height": 256, "cols": 4, "rows": 4, "frame_count": 16,
        "fps": 30, "blend": "additive",
    }


def main():
    models_bosses_dir = ASSETS / "models/bosses"
    models_summons_dir = ASSETS / "models/summons"
    portraits_dir = ASSETS / "ui/portraits"
    icons_skills_dir = ASSETS / "ui/icons/wow_skills"
    icons_items_dir = ASSETS / "ui/icons/wow_items"
    fx_dir = ASSETS / "textures/fx"
    prev_dir = ASSETS / "previews/bosses"
    for d in (models_bosses_dir, models_summons_dir, portraits_dir, icons_skills_dir, icons_items_dir, fx_dir, prev_dir):
        d.mkdir(parents=True, exist_ok=True)

    # 1. Build 3D GLB models & portraits
    model_meta_all = json.loads((models_bosses_dir / "boss_model_meta.json").read_text(encoding="utf-8")) \
        if (models_bosses_dir / "boss_model_meta.json").exists() else {}
    new_model_records = {}
    for b in NEW_BOSSES:
        key = b["key"]
        glb_path = models_bosses_dir / f"{key}.glb"
        rm = NEW_BOSS_MODEL_BUILDERS[key]()
        rm.save_glb(glb_path)
        mesh = LoadedGLB(glb_path)
        assert {a["name"] for a in mesh.gltf.get("animations", [])} == {"Idle", "Move", "Attack", "Cast", "Dead"}
        meta_entry = {
            "name_zh": b["name_zh"], "unit_id": b["unit_id"], "glb": f"models/bosses/{key}.glb",
            "icon": f"ui/portraits/{key}.png", "portrait": f"ui/portraits/{key}.png",
            "portrait_512": f"ui/portraits/{key}_512.png", "weapon": b["weapon"],
            "vertices": len(rm.geo.pos), "weapon_vertex_ranges": rm.weapon_ranges,
            "animations": ["Attack", "Cast", "Dead", "Idle", "Move"],
        }
        model_meta_all[key] = meta_entry
        info = {"name_zh": b["name_zh"], "short_zh": b["name_zh"], "title_zh": b["title_zh"],
                "unit_id": b["unit_id"], "accent": b["accent"], "weapon": b["weapon"],
                "window": b["window"]}
        # make_boss_portrait reads BOSS_INFO global: monkeypatch temporarily
        import generate_bosses as gb
        gb.BOSS_INFO[key] = info
        make_boss_portrait(key, mesh, meta_entry, portraits_dir / f"{key}_512.png", size=512)
        make_boss_portrait(key, mesh, meta_entry, portraits_dir / f"{key}.png", size=256)
        make_turnaround(mesh, prev_dir / f"{key}_turnaround.png")
        make_anims_sheet(mesh, prev_dir / f"{key}_anims.png")
        new_model_records[key] = meta_entry
        print(f"[OK] Boss model {key}: {meta_entry['vertices']} verts", flush=True)

    (models_bosses_dir / "boss_model_meta.json").write_text(json.dumps(model_meta_all, ensure_ascii=False, indent=2), encoding="utf-8")

    summon_records = {}
    for skey, fn in SUMMON_MODEL_BUILDERS.items():
        glb_path = models_summons_dir / f"{skey}.glb"
        rm = fn()
        rm.save_glb(glb_path)
        mesh = LoadedGLB(glb_path)
        pos0, _ = mesh.pose("Idle", 0.0)
        half_h = float(pos0[:, 1].max() * 0.5)
        yaw = 0.52
        im = Image.fromarray(__import__("gltf_kit").render_loaded(mesh, "Idle", 0.25, out_size=256, yaw=yaw, pitch=0.18))
        im.save(portraits_dir / f"{skey}.png")
        im.resize((512, 512), Image.Resampling.LANCZOS).save(portraits_dir / f"{skey}_512.png")
        summon_records[skey] = {
            "glb": f"models/summons/{skey}.glb", "vertices": len(rm.geo.pos),
            "icon": f"ui/portraits/{skey}.png",
        }
        print(f"[OK] Summon model {skey}: {len(rm.geo.pos)} verts", flush=True)

    # 2. Skill & item icons
    all_skills = NEW_ABILITIES + [EXTRA_ABILITY]
    skill_icon_map = {}
    for s in all_skills:
        suffix, _hk, _nz, _ne, _tt, _se, _sch, _vk, motif, inner, outer, _dmg, _cd, _r, _cr, _ex = s
        icon_im = _make_skill_icon(suffix, motif, inner, outer, gem=False)
        icon_im = icon_im.convert("RGBA").resize((128, 128), Image.Resampling.LANCZOS)
        icon_im.save(icons_skills_dir / f"{suffix}.png")
        skill_icon_map[f"ability.boss.{suffix}"] = f"ui/icons/wow_skills/{suffix}.png"

    item_icon_map = {}
    for suffix, name_zh, _ne, rarity, _slot, _bonus, motif_key, _col in NEW_ITEMS:
        item_im = make_item_icon(f"item.classic.{suffix}", ITEM_ICON_DRAWERS[motif_key], rarity)
        item_im = item_im.convert("RGBA").resize((128, 128), Image.Resampling.LANCZOS)
        item_im.save(icons_items_dir / f"{suffix}.png")
        item_icon_map[f"item.classic.{suffix}"] = f"ui/icons/wow_items/{suffix}.png"
    print(f"[OK] Icons: {len(skill_icon_map)} skills, {len(item_icon_map)} items", flush=True)

    # 3. Custom VFX sheets
    fx_new = {
        "onyxia_breath": generate_custom_vfx("onyxia_breath", "奥妮克希亚深呼吸", fx_dir),
        "cthun_eye_beam": generate_custom_vfx("cthun_eye_beam", "克苏恩眼棱", fx_dir),
        "cthun_gaze": generate_custom_vfx("cthun_gaze", "黑暗凝视", fx_dir),
        "kael_phoenix": generate_custom_vfx("kael_phoenix", "凤凰涅槃", fx_dir),
        "vashj_nova": generate_custom_vfx("vashj_nova", "剧毒新星", fx_dir),
    }
    print(f"[OK] VFX flipbooks: {list(fx_new)}", flush=True)

    # 4. Patch schemas/wow_content_pack.json (idempotent)
    wc_path = ROOT / "schemas/wow_content_pack.json"
    wc = json.loads(wc_path.read_text(encoding="utf-8"))
    by_id = {o["id"]: o for o in wc["objects"]}
    zh = wc["strings"].setdefault("zh-CN", {})
    en = wc["strings"].setdefault("en-US", {})

    def put_obj(oid, kind, base_id, fields):
        rec = by_id.get(oid)
        if rec is None:
            rec = {"id": oid, "kind": kind, "base_id": base_id, "readonly": True, "fields": fields}
            wc["objects"].append(rec)
            by_id[oid] = rec
        else:
            rec["fields"] = fields

    for s in all_skills:
        suffix, hk, nz, ne, tt, se, sch, vk, _m, _in, _out, dmg, cd, ar, cr, ex = s
        str_key = f"str.ab.boss.{suffix}"
        zh[str_key], en[str_key] = nz, ne
        fields = {
            "name_key": str_key, "target_type": tt, "spell_effect": se, "damage_school": sch,
            "vfx_kind": vk, "hotkey": hk, "max_level": 4, "mana_cost": [40, 40, 40, 40],
            "cooldown": cd, "cast_range": cr, "aoe_radius": ar, "sfx_cast": "sfx.spell",
        }
        if dmg is not None:
            fields["damage"] = dmg
        fields.update(ex)
        put_obj(f"ability.boss.{suffix}", "ability", "", fields)

    for su in SUMMON_UNITS:
        str_key = "str.unit." + su["id"].split(".")[-1]
        zh[str_key], en[str_key] = su["name_zh"], su["name_en"]
        fields = {
            "name_key": str_key, "model_kind": su["model_kind"], "color_hex": "#c084fc", "scale": su["scale"],
            "max_hp": su["max_hp"], "max_mana": 0.0, "mana_regen": 0.0, "move_speed": su["move_speed"],
            "collision_radius": 0.55, "armor": su["armor"], "armor_type": "medium", "attack_damage": su["attack_damage"],
            "attack_range": su["attack_range"], "attack_cooldown": 1.3, "acquire_range": 14.0,
            "projectile_speed": su.get("projectile_speed", 0.0), "ai_profile": "guard_leash", "leash_range": 18.0,
            "bounty_gold": 5, "bounty_exp": 10, "unit_level": 6, "unit_rank": "normal",
        }
        if su["ability_list"]:
            fields["ability_list"] = su["ability_list"]
        put_obj(su["id"], "unit", "", fields)

    for b in NEW_BOSSES:
        str_key = "str.unit.boss_" + b["key"]
        zh[str_key], en[str_key] = b["name_zh"], b["name_en"]
        ab_csv = ", ".join(b["abilities"])
        fields = {
            "name_key": str_key, "model_kind": b["model_kind"], "scale": b["scale"], "color_hex": b["color_hex"],
            "max_hp": b["max_hp"], "max_mana": 900.0, "mana_regen": 14.0, "move_speed": b["move_speed"],
            "collision_radius": 0.95, "mass": 8.0, "armor": b["armor"], "armor_type": "heavy", "magic_resist": 0.25,
            "damage_type": "chaos", "attack_damage": b["attack_damage"], "attack_range": b["attack_range"],
            "attack_cooldown": 1.05, "acquire_range": 12.0, "projectile_speed": b["projectile_speed"],
            "ai_profile": "boss_caster", "leash_range": 16.0, "bounty_gold": 420, "bounty_exp": 560,
            "loot_table": b["loot_table"], "default_ability": b["abilities"][0], "ability_list": ab_csv,
            "unit_level": b["unit_level"], "unit_rank": "boss",
        }
        put_obj(b["unit_id"], "unit", "unit.base.boss_warlord", fields)

    for suffix, nz, ne, rarity, slot, bonus, _mk, _col in NEW_ITEMS:
        str_key = "str.item." + suffix
        zh[str_key], en[str_key] = nz, ne
        fields = {"name_key": str_key, "rarity": rarity, "item_level": 86, "equip_slot": slot}
        fields.update(bonus)
        put_obj(f"item.classic.{suffix}", "item", "", fields)

    # Reuse the generic raid-boss secondary drop pool for non-signature drops
    base_raid_entries = by_id["loot.wow.raid_boss"]["fields"]["entries"]
    common_tail = ",".join(base_raid_entries.split(",")[4:])
    for lid, nz, sig_entries in LOOT_TABLES:
        str_key = "str." + lid
        zh[str_key], en[str_key] = nz, nz
        put_obj(lid, "loot_table", "", {"name_key": str_key, "drop_rolls": 2, "entries": sig_entries + "," + common_tail})

    wc_path.write_text(json.dumps(wc, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print("[OK] schemas/wow_content_pack.json updated", flush=True)

    # 5. Incremental merge into assets/wce_hd_art.wmap
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)

    for key, rec in new_model_records.items():
        builder.add_file(rec["glb"], (ASSETS / rec["glb"]).read_bytes())
        for p in (f"ui/portraits/{key}.png", f"ui/portraits/{key}_512.png"):
            builder.add_file(p, (ASSETS / p).read_bytes())
    for skey, rec in summon_records.items():
        builder.add_file(rec["glb"], (ASSETS / rec["glb"]).read_bytes())
        builder.add_file(f"ui/portraits/{skey}.png", (ASSETS / f"ui/portraits/{skey}.png").read_bytes())
        builder.add_file(f"ui/portraits/{skey}_512.png", (ASSETS / f"ui/portraits/{skey}_512.png").read_bytes())
    for p in list(icons_skills_dir.glob("*.png")):
        builder.add_file(p.relative_to(ASSETS).as_posix(), p.read_bytes())
    for p in list(icons_items_dir.glob("*.png")):
        builder.add_file(p.relative_to(ASSETS).as_posix(), p.read_bytes())
    for meta in fx_new.values():
        builder.add_file(meta["sheet"], (ASSETS / meta["sheet"]).read_bytes())

    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]

    for b in NEW_BOSSES:
        key = b["key"]
        meta = new_model_records[key]
        lm = LoadedGLB(ASSETS / meta["glb"])
        anims = {}
        for a in lm.gltf.get("animations", []):
            dur = float(max(lm.gltf["accessors"][s["input"]]["max"][0] for s in a["samplers"]))
            anims[a["name"]] = round(dur, 4)
        prim = lm.gltf["meshes"][0]["primitives"][0]
        tri_count = int(lm.gltf["accessors"][prim["indices"]]["count"] // 3)
        cat["models"][key] = {
            "path": meta["glb"], "animations": anims, "bones": len(lm.gltf["skins"][0]["joints"]),
            "vertices": meta["vertices"], "triangles": tri_count, "has_pbr_textures": True,
            "embedded_textures": ["baseColor", "metallicRoughness"], "default_scale": b["scale"],
            "collision_radius": 0.95, "is_raid_boss": True, "boss_id": key, "unit_id": b["unit_id"],
            "portrait": meta["portrait"], "portrait_512": meta["portrait_512"], "equipment_desc": b["weapon"],
        }
        cat.setdefault("bosses", {})[key] = {
            "unit_id": b["unit_id"], "name_zh": b["name_zh"], "title_zh": b["title_zh"],
            "model_kind": key, "model_path": meta["glb"], "portrait": meta["portrait"],
            "accent_hex": b["accent_hex"], "weapon": b["weapon"], "abilities": b["abilities"],
        }
        cat["prototypes"][b["unit_id"]] = {
            "model_kind": key, "model": meta["glb"], "icon": meta["portrait"],
            "portrait": meta["portrait"], "scale": b["scale"], "tint_hex": b["accent_hex"],
        }
        # Also ensure ui/boss_art_registry.json stays consistent
        reg_path = ASSETS / "ui/boss_art_registry.json"
        if reg_path.exists():
            breg = json.loads(reg_path.read_text(encoding="utf-8"))
            breg.setdefault("bosses", {})[key] = {
                "unit_id": b["unit_id"], "name_zh": b["name_zh"], "title_zh": b["title_zh"],
                "model_kind": key, "model_path": meta["glb"], "portrait": meta["portrait"],
                "portrait_512": meta["portrait_512"], "icon": meta["portrait"],
                "accent_hex": b["accent_hex"], "weapon": b["weapon"],
            }
            reg_path.write_text(json.dumps(breg, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    for skey, rec in summon_records.items():
        lm = LoadedGLB(ASSETS / rec["glb"])
        anims = {a["name"]: round(float(max(lm.gltf["accessors"][s["input"]]["max"][0] for s in a["samplers"])), 4)
                 for a in lm.gltf.get("animations", [])}
        cat.setdefault("characters_extra", {})[skey] = {
            "path": rec["glb"], "animations": anims, "vertices": rec["vertices"],
            "unit_id": "unit.summon." + skey,
        }

    for vk, meta in fx_new.items():
        cat["fx"][vk] = meta
        cat.setdefault("fx_aliases", {})[vk] = vk

    for ab_id, icon_rel in skill_icon_map.items():
        cat.setdefault("ui", {}).setdefault("icons_wow_skills", {})[ab_id] = icon_rel
        cat["ui"].setdefault("icons_class_skills", {})[ab_id] = icon_rel
        cat["prototypes"].setdefault(ab_id, {})["icon"] = icon_rel
    for iid, icon_rel in item_icon_map.items():
        cat.setdefault("ui", {}).setdefault("icons_wow_items", {})[iid] = icon_rel
        cat["ui"].setdefault("icons_items", {})[iid] = icon_rel
        cat["prototypes"].setdefault(iid, {})["icon"] = icon_rel

    builder.add_json("ui/boss_art_registry.json", json.loads((ASSETS / "ui/boss_art_registry.json").read_text(encoding="utf-8")))

    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items()}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    pkg_manifest["art_catalog"] = cat
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {wmap_path}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB", flush=True)

    # Loose asset_manifest.json sync
    disk_manifest_path = ASSETS / "asset_manifest.json"
    if disk_manifest_path.exists():
        disk_manifest = json.loads(disk_manifest_path.read_text(encoding="utf-8"))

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

        disk_manifest["art_catalog"] = prefix_assets(cat)
        disk_sha = disk_manifest.get("sha256", {})
        for rel, h in sha_table.items():
            disk_sha[f"assets/{rel}"] = h
        disk_manifest["sha256"] = dict(sorted(disk_sha.items()))
        disk_manifest_path.write_text(json.dumps(disk_manifest, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")

    verify_hd(wmap_path)
    print("[OK] All classic boss assets verified (verify_hd passed).")


if __name__ == "__main__":
    main()
