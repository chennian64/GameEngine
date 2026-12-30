#!/usr/bin/env python3
"""生成装备属性查看器（单文件 HTML）。

读取 schemas/ 下三份原型包，导出全部装备及属性，输出到项目根目录
equipment_viewer.html，浏览器直接打开即可（图标与武器预览按相对路径引用 assets/）。
"""
from __future__ import annotations

import json
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

PACK_FILES = [
    ("builtin", "内置原型", "schemas/builtin_prototypes.json"),
    ("wow", "WoW 内容包", "schemas/wow_content_pack.json"),
    ("class", "职业原型", "schemas/class_prototypes.json"),
]

RARITY = [
    ("common", "普通", "#d7d7d7"),
    ("uncommon", "优秀", "#2eeb3e"),
    ("rare", "稀有", "#3e94ff"),
    ("epic", "史诗", "#b856fa"),
    ("legendary", "传奇", "#ff901e"),
    ("mythic", "神话", "#ff4852"),
]

SLOTS = {
    "none": "无部位", "main_hand": "主手武器", "off_hand": "副手/盾牌",
    "head": "头部", "neck": "项链", "shoulder": "肩部", "chest": "胸甲",
    "hands": "手部", "legs": "腿部", "feet": "脚部", "ring": "指环1",
    "ring1": "指环1", "ring2": "指环2", "accessory": "饰品",
}
ARMOR_CLASS = {"none": "无材质", "cloth": "布甲", "leather": "皮甲", "mail": "锁甲", "plate": "板甲"}
HANDEDNESS = {"none": "无", "one_hand": "单手", "two_hand": "双手", "off_hand_shield": "副手盾牌"}
WEAPON_TYPES = {
    "": "自动推断", "sword_1h": "单手剑", "sword_2h": "双手剑", "axe_1h": "单手斧",
    "axe_2h": "双手斧", "mace_1h": "单手锤", "mace_2h": "双手锤", "dagger": "匕首",
    "staff": "法杖", "polearm": "长柄武器", "fist": "拳套", "bow": "弓",
    "crossbow": "弩", "gun": "火枪", "wand": "魔杖",
}
ARMOR_TYPES = {"unarmored": "无甲", "light": "轻甲", "medium": "中甲", "heavy": "重甲", "fortified": "城甲"}
CLASSES = {
    "": "通用/全职业", "mage": "法师", "priest": "牧师", "warrior": "战士", "rogue": "盗贼",
    "warlock": "术士", "paladin": "圣骑士", "druid": "德鲁伊", "shaman": "萨满", "hunter": "猎人",
}
STANDING = {
    "hated": "仇恨", "hostile": "敌对", "unfriendly": "冷淡", "neutral": "中立",
    "friendly": "友善", "honored": "尊敬", "revered": "崇敬", "exalted": "崇拜",
}
BIND = {"bop": "拾取绑定", "boe": "装备绑定"}

SET_STAT_LABELS = {
    "hp": ("生命值", False), "armor": ("护甲", False), "attack_power": ("攻击强度", False),
    "spell_damage": ("法术强度", False), "crit": ("暴击率", True), "hit": ("物理命中", True),
    "spell_hit": ("法术命中", True), "aspd_pct": ("攻击速度", True), "haste": ("全急速", True),
    "spell_haste": ("法术急速", True), "dmg_pct": ("全伤害加成", True), "crit_damage": ("暴击伤害", True),
    "speed_pct": ("移动速度", True), "magic_res": ("魔法抗性", True), "hp_regen": ("生命回复", False),
    "int": ("智力", False), "agi": ("敏捷", False), "str": ("力量", False),
    "spi": ("精神", False), "sta": ("耐力", False),
}


def load_json(rel):
    with open(os.path.join(ROOT, rel), encoding="utf-8") as f:
        return json.load(f)


def num(v):
    return f"{v:.0f}" if abs(v - round(v)) < 1e-6 else f"{v:.1f}"


def build_icon_map():
    icons = {}
    manifest = load_json("assets/asset_manifest.json")
    ui = manifest.get("art_catalog", {}).get("ui", {})
    for k in ("icons_items", "icons_wow_items", "icons_hunter_items"):
        icons.update(ui.get(k, {}))
    for rel in ("assets/ui/class_art_registry.json", "assets/ui/hunter_art_registry.json"):
        reg = load_json(rel)
        for iid, v in reg.get("items", {}).items():
            if v.get("icon"):
                icons[iid] = v["icon"]
    out = {}
    for iid, p in icons.items():
        if not p.startswith("assets/"):
            p = "assets/" + p
        if os.path.exists(os.path.join(ROOT, p)):
            out[iid] = p
    return out


def build_preview_map():
    meta = load_json("assets/models/weapons/equipment_weapon_meta.json")
    out = {}
    for v in meta.values():
        iid = v.get("item_id")
        prev = v.get("preview")
        if iid and prev and os.path.exists(os.path.join(ROOT, "assets", prev)):
            out[iid] = "assets/" + prev
    return out


def parse_set_bonus(fields):
    tiers = {}
    for k, v in fields.items():
        if not k.startswith("pieces_"):
            continue
        n, _, suffix = k[len("pieces_"):].partition("_")
        if not n.isdigit() or not suffix or not isinstance(v, (int, float)):
            continue
        label, is_pct = SET_STAT_LABELS.get(suffix, (suffix, False))
        if is_pct:
            text = f"{label} +{num(v * 100)}%"
        else:
            text = f"{label} +{num(v)}"
        tiers.setdefault(int(n), []).append(text)
    return [[n, tiers[n]] for n in sorted(tiers)]


def main():
    strings = {"zh-CN": {}, "en-US": {}}
    objects = {}
    pack_of = {}
    for key, label, rel in PACK_FILES:
        d = load_json(rel)
        for lang, m in d.get("strings", {}).items():
            strings.setdefault(lang, {}).update(m)
        for o in d.get("objects", []):
            objects[o["id"]] = o
            pack_of[o["id"]] = (key, label)

    zh = strings["zh-CN"]
    en = strings["en-US"]

    def name_of(oid):
        o = objects.get(oid)
        if not o:
            return oid
        return zh.get(o.get("fields", {}).get("name_key", ""), oid)

    sets = {}
    for oid, o in objects.items():
        if o.get("kind") != "set":
            continue
        f = o.get("fields", {})
        sets[oid] = {
            "name": zh.get(f.get("name_key", ""), oid),
            "tiers": parse_set_bonus(f),
        }

    icons = build_icon_map()
    previews = build_preview_map()

    items = []
    for oid, o in objects.items():
        if o.get("kind") != "item":
            continue
        f = o.get("fields", {})
        slot = f.get("equip_slot")
        if not slot or slot == "none":
            continue

        name = zh.get(f.get("name_key", ""), oid)
        rarity = f.get("rarity", "common")
        ilvl = int(f.get("item_level", 10))
        req_level = int(f.get("req_hero_level", 0))
        if req_level <= 0:
            req_level = 1 if ilvl < 26 else (40 if ilvl < 42 else 60)

        lines = []

        # 武器
        wmax = float(f.get("weapon_max_dmg", 0.0))
        if wmax > 0.01:
            wmin = float(f.get("weapon_min_dmg", 0.0))
            lines.append({"t": f"{num(wmin)} - {num(wmax)} 伤害", "c": "white"})
            aspd = float(f.get("weapon_attack_speed", 0.0))
            if aspd > 0.01:
                dps = 0.5 * (wmin + wmax) / aspd
                lines.append({"t": f"攻速 {aspd:.2f}秒/次   每秒伤害 {dps:.1f}", "c": "gold"})

        armor = float(f.get("bonus_armor", 0.0))
        if armor > 0.01:
            lines.append({"t": f"{num(armor)} 点护甲", "c": "white"})
        bc = float(f.get("block_chance", 0.0))
        bv = float(f.get("block_value", 0.0))
        if bc > 0.001 or bv > 0.01:
            lines.append({"t": f"格挡几率 +{num(bc * 100)}%  (格挡值 {num(bv)})", "c": "white"})

        # 主属性
        for k, label in (("bonus_sta", "耐力"), ("bonus_str", "力量"), ("bonus_agi", "敏捷"),
                         ("bonus_int", "智力"), ("bonus_spi", "精神")):
            v = float(f.get(k, 0.0))
            if v > 0.01:
                lines.append({"t": f"+{num(v)} {label}", "c": "white"})

        # 次要属性（绿字）
        green = [
            ("bonus_hp", "装备: 最大生命值提高 {v} 点。", 1),
            ("bonus_mana", "装备: 最大法力值提高 {v} 点。", 1),
            ("bonus_damage", "装备: 攻击伤害提高 {v} 点。", 1),
            ("bonus_attack_power", "装备: 攻击强度提高 {v} 点。", 1),
            ("bonus_spell_damage", "装备: 法术伤害提高 {v} 点 (治疗效果 +{v2})。", 1),
            ("bonus_crit", "装备: 致命一击几率提高 {p}%。", 1),
            ("bonus_hit", "装备: 物理命中率提高 {p}%。", 1),
            ("bonus_spell_hit", "装备: 法术命中率提高 {p}%。", 1),
            ("bonus_dodge", "装备: 闪避几率提高 {p}%。", 1),
            ("bonus_aspd_pct", "装备: 攻击速度提高 {p}%。", 1),
            ("bonus_spell_haste", "装备: 法术急速提高 {p}%。", 1),
            ("bonus_melee_haste", "装备: 近战急速提高 {p}%。", 1),
            ("bonus_ranged_haste", "装备: 远程急速提高 {p}%。", 1),
            ("bonus_haste", "装备: 全能急速提高 {p}%（法术/近战/远程）。", 1),
            ("bonus_speed_pct", "装备: 移动速度提高 {p}%。", 1),
            ("bonus_magic_resist", "装备: 全魔法抗性提高 {p}%。", 1),
        ]
        for k, tmpl, _ in green:
            v = float(f.get(k, 0.0))
            if v > 0.001:
                lines.append({"t": tmpl.format(v=num(v), v2=num(v * 2.0), p=num(v * 100)), "c": "green"})
        cd = float(f.get("bonus_crit_damage", 0.0))
        if cd > 0.001:
            lines.append({"t": f"装备: 暴击伤害倍率提高 +{num(cd * 100)}%。", "c": "gold"})

        ws = int(f.get("bonus_weapon_skill", 0))
        if ws > 0:
            wst = f.get("bonus_weapon_skill_type", "")
            if wst:
                lines.append({"t": f"装备: {WEAPON_TYPES.get(wst, wst)}武器技能提高 {ws} 点。", "c": "green"})
            else:
                lines.append({"t": f"装备: 全武器技能提高 {ws} 点。", "c": "green"})

        ga = f.get("grant_ability_id", "")
        if ga:
            lines.append({"t": f"装备解锁武器技能: [{name_of(ga)}]", "c": "gold"})

        rb = float(f.get("weapon_range_bonus", 0.0))
        if rb > 0.01:
            lines.append({"t": f"装备: 攻击射程延长 {rb:.1f} 码。", "c": "green"})

        # 类型行
        slot_label = SLOTS.get(slot, slot)
        if slot == "main_hand":
            hand = HANDEDNESS.get(f.get("weapon_handedness", "none"), "")
            wtype = WEAPON_TYPES.get(f.get("weapon_type", ""), "")
            type_line = " · ".join(x for x in (slot_label, hand, wtype if wtype != "自动推断" else "") if x)
        elif slot == "off_hand":
            hand = HANDEDNESS.get(f.get("weapon_handedness", "none"), "")
            type_line = " · ".join(x for x in (slot_label, hand if hand != "无" else "") if x)
        else:
            ac = f.get("armor_class", "")
            type_line = " · ".join(x for x in (slot_label, ARMOR_CLASS.get(ac, "")) if x and x != "无材质")
        atg = f.get("armor_type_grant", "")
        if atg:
            type_line += f" · 护甲类型 {ARMOR_TYPES.get(atg, atg)}"

        extra = []
        bind = f.get("bind_type", "")
        if bind:
            extra.append(["绑定", BIND.get(bind, bind)])
        cls = f.get("class_restriction", "")
        if cls:
            extra.append(["职业限制", CLASSES.get(cls, cls)])
        if f.get("set_id"):
            sid = f["set_id"]
            extra.append(["套装", sets.get(sid, {}).get("name", sid)])
        if f.get("gold_cost"):
            extra.append(["金币", num(float(f["gold_cost"]))])
        if f.get("lumber_cost"):
            extra.append(["木材", num(float(f["lumber_cost"]))])
        if f.get("req_faction"):
            st = STANDING.get(f.get("req_standing_min", ""), f.get("req_standing_min", ""))
            extra.append(["需求声望", f"{name_of(f['req_faction'])} · {st}"])
        if f.get("shop_req_faction"):
            st = STANDING.get(f.get("shop_req_standing_min", ""), f.get("shop_req_standing_min", ""))
            extra.append(["商店声望", f"{name_of(f['shop_req_faction'])} · {st}"])
        if f.get("rune_sockets"):
            extra.append(["符文孔", str(f["rune_sockets"])])
        if f.get("add_rune_socket"):
            lines.append({"t": f"使用: 给传奇及以上装备增加 {f['add_rune_socket']} 个宝石孔（上限 3 孔）", "c": "green"})
            extra.append(["打孔道具", "仅限传奇及以上品质装备"])
        if f.get("max_charges"):
            extra.append(["使用次数", str(f["max_charges"])])
        if f.get("max_stack"):
            extra.append(["最大堆叠", str(f["max_stack"])])
        if f.get("max_durability"):
            extra.append(["耐久上限", str(f["max_durability"])])
        if f.get("use_buff"):
            extra.append(["使用效果", name_of(f["use_buff"])])
        if f.get("recipe_inputs"):
            parts = [p.strip() for p in str(f["recipe_inputs"]).split(",") if p.strip()]
            extra.append(["合成配方", " + ".join(name_of(p) for p in parts)])

        pack_key, pack_label = pack_of.get(oid, ("", ""))

        items.append({
            "id": oid,
            "name": name,
            "nameEn": en.get(f.get("name_key", ""), ""),
            "rarity": rarity,
            "ilvl": ilvl,
            "slot": slot,
            "armorClass": f.get("armor_class", ""),
            "handedness": f.get("weapon_handedness", ""),
            "weaponType": f.get("weapon_type", ""),
            "reqLevel": req_level,
            "classRestriction": cls,
            "setId": f.get("set_id", ""),
            "pack": pack_key,
            "packLabel": pack_label,
            "icon": icons.get(oid, ""),
            "preview": previews.get(oid, ""),
            "typeLine": type_line,
            "lines": lines,
            "extra": extra,
        })

    items.sort(key=lambda it: (-it["ilvl"], it["name"]))

    data = {
        "items": items,
        "sets": sets,
        "rarity": {k: {"label": label, "color": color} for k, label, color in RARITY},
        "slots": SLOTS,
        "armorClasses": ARMOR_CLASS,
        "classes": CLASSES,
        "packs": {k: label for k, label, _ in PACK_FILES},
    }

    template_path = os.path.join(ROOT, "tools", "equipment_viewer_template.html")
    with open(template_path, encoding="utf-8") as f:
        tpl = f.read()
    blob = json.dumps(data, ensure_ascii=False).replace("</", "<\\/")
    html = tpl.replace("__DATA_JSON__", blob)

    out = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "equipment_viewer.html")
    with open(out, "w", encoding="utf-8") as f:
        f.write(html)
    print(f"wrote {out} ({len(items)} items, {len(html) // 1024} KB)")


if __name__ == "__main__":
    main()
