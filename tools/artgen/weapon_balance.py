"""Shared physical/caster weapon balance rules (WoW-style swing interval semantics).

`weapon_attack_speed` in item prototypes is **seconds per swing**:
  - dagger:     1.4 .. 2.0 s
  - one-hand:   1.8 .. 2.8 s
  - two-hand:   2.8 .. 4.0 s
Higher rarity moves toward the slow end of its category ("极品武器攻速更慢"), while
weapon DPS is derived from item level + rarity so physical classes scale with level.
"""
from __future__ import annotations

import hashlib

RARITY_MULT = {
    "common": 0.92,
    "uncommon": 1.00,
    "rare": 1.12,
    "epic": 1.25,
    "legendary": 1.35,
    "mythic": 1.45,
}

# 0 = fast end, 1 = slow end. Rarity gaps stay larger than the deterministic jitter.
RARITY_SLOW_POS = {
    "common": 0.05,
    "uncommon": 0.25,
    "rare": 0.45,
    "epic": 0.65,
    "legendary": 0.85,
    "mythic": 1.00,
}

SWING_RANGES = {
    "dagger": (1.4, 2.0),
    "one_hand": (1.8, 2.8),
    "two_hand": (2.8, 4.0),
}

# Caster staves/scepters keep their original fast cadence (stored as seconds/swing)
# because caster DPS weaves basic attacks between spells; slow physical ranges only
# apply to physical-class weapons.
LEGACY_CASTER_APS = {
    "one_hand": 1.35,
    "two_hand": 1.05,
}

CASTER_DPS_COEFF = {
    "one_hand": 0.43,  # same budget as old one-hand caster scepters
    "two_hand": 0.42,  # same budget as old caster staves
}

RANGED_TWO_HAND_TYPES = {"bow", "crossbow", "gun"}


def weapon_family(weapon_type: str, handedness: str) -> str:
    wt = (weapon_type or "").lower()
    if wt == "dagger":
        return "dagger"
    if (handedness or "").lower() == "two_hand":
        return "two_hand"
    return "one_hand"


def is_caster_weapon_fields(fields: dict) -> bool:
    """Caster staves/wands and pure spell-power scepters keep their low melee DPS budget."""
    wt = str(fields.get("weapon_type", "") or "").lower()
    if wt in ("staff", "wand"):
        return True
    sp = float(fields.get("bonus_spell_damage", 0.0) or 0.0)
    ap = float(fields.get("bonus_attack_power", 0.0) or 0.0)
    if sp > 0.0 and ap <= 0.0 and wt in ("mace_1h", "mace_2h", "dagger", "sword_1h", "sword_2h"):
        return True
    return False


def weapon_swing_seconds(item_id: str, weapon_type: str, handedness: str, rarity: str,
                         caster: bool = False) -> float:
    family = weapon_family(weapon_type, handedness)
    if caster:
        return round(1.0 / LEGACY_CASTER_APS[family], 4)
    lo, hi = SWING_RANGES[family]
    pos = RARITY_SLOW_POS.get((rarity or "").lower(), RARITY_SLOW_POS["uncommon"])
    digest = hashlib.sha256((item_id or "").encode("utf-8")).hexdigest()
    jitter = ((int(digest[:8], 16) % 7) - 3) * 0.01  # -0.03 .. +0.03 s, deterministic
    speed = lo + (hi - lo) * pos + jitter
    speed = max(lo, min(hi, speed))
    return round(speed, 2)


def target_weapon_dps(item_level: float, rarity: str, weapon_type: str, handedness: str,
                      caster: bool = False) -> float:
    lvl = max(1.0, float(item_level))
    budget = (0.82 * lvl + 10.0) * RARITY_MULT.get((rarity or "").lower(), 1.0)
    family = weapon_family(weapon_type, handedness)
    if caster:
        return budget * CASTER_DPS_COEFF[family]
    if family == "two_hand":
        if (weapon_type or "").lower() in RANGED_TWO_HAND_TYPES:
            return budget * 1.06
        return budget
    # One-hand weapons and daggers: 0.95x of the two-hand budget (dual-wield off-hand adds 0.5x).
    return budget * 0.95


def weapon_stats(item_id: str, item_level: float, rarity: str, weapon_type: str,
                 handedness: str, caster: bool | None = None) -> dict:
    if caster is None:
        caster = (weapon_type or "").lower() in ("staff", "wand")
    speed = weapon_swing_seconds(item_id, weapon_type, handedness, rarity, caster=caster)
    dps = target_weapon_dps(item_level, rarity, weapon_type, handedness, caster=caster)
    mean_hit = dps * speed
    wmin = max(1, int(round(mean_hit * 0.80)))
    wmax = max(wmin + 1, int(round(2.0 * mean_hit - wmin)))
    return {
        "weapon_min_dmg": wmin,
        "weapon_max_dmg": wmax,
        "weapon_attack_speed": speed,
    }