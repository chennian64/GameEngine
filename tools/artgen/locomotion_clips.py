"""Standard locomotion clips (Jump / Fall / Land / Strafe_L / Strafe_R / Backpedal) for biped rigs.

Coordinate convention of the WCE biped rig (Root -> Hips -> Spine -> Chest, Thigh_L at -X, Thigh_R at +X):
  - Model faces local +Z; rx < 0 on Thigh swings the leg forward (+Z), rx > 0 on Shin bends the knee back.
  - Strafe_L moves the body toward local -X (Thigh_L side); Strafe_R mirrors it toward local +X.
  - Jump and Land are one-shots (final frame is NOT loop-closed); Fall / Strafe_* / Backpedal loop cleanly.
"""
from __future__ import annotations

import math

LOCOMOTION_SPECS = {
    "Jump": (0.22, 30, False),
    "Fall": (0.80, 24, True),
    "Land": (0.28, 30, False),
    "Strafe_L": (0.72, 30, True),
    "Strafe_R": (0.72, 30, True),
    "Backpedal": (0.92, 30, True),
}

LOCO_CLIP_NAMES = tuple(LOCOMOTION_SPECS.keys())

BIPED_REQUIRED_JOINTS = frozenset({
    "Root", "Hips", "Spine", "Chest", "Head", "Thigh_L", "Thigh_R", "Shin_L", "Shin_R",
})


def _lerp(a, b, t):
    return a + (b - a) * t


def _lerp3(a, b, t):
    return (_lerp(a[0], b[0], t), _lerp(a[1], b[1], t), _lerp(a[2], b[2], t))


def _sample_keys(keys, u):
    """keys: [(t_norm, pose_dict, dy)], pose_dict values are (rx, ry, rz)."""
    u = max(0.0, min(1.0, u))
    for i in range(len(keys) - 1):
        t0, p0, y0 = keys[i]
        t1, p1, y1 = keys[i + 1]
        if u <= t1:
            f = (u - t0) / max(1e-6, t1 - t0)
            f = f * f * (3.0 - 2.0 * f)
            out = {}
            for jn in set(p0) | set(p1):
                out[jn] = _lerp3(p0.get(jn, (0.0, 0.0, 0.0)), p1.get(jn, (0.0, 0.0, 0.0)), f)
            return out, (0.0, _lerp(y0, y1, f), 0.0)
    _, pl, yl = keys[-1]
    return dict(pl), (0.0, yl, 0.0)


def locomotion_pose(clip_name: str, t_sec: float, duration: float):
    """Return (rot_map, root_offset) for the requested clip at local time t_sec."""
    u = (t_sec % duration) / duration if duration > 1e-6 else 0.0
    w = 2.0 * math.pi * u
    s = math.sin(w)

    if clip_name == "Jump":
        keys = [
            (0.0, {
                "Hips": (0.06, 0.0, 0.0), "Spine": (0.22, 0.0, 0.0), "Chest": (0.12, 0.0, 0.0), "Head": (-0.12, 0.0, 0.0),
                "Thigh_L": (-0.78, 0.06, 0.04), "Thigh_R": (-0.72, -0.06, -0.04),
                "Shin_L": (1.08, 0, 0), "Shin_R": (1.02, 0, 0),
                "Foot_L": (-0.24, 0, 0), "Foot_R": (-0.22, 0, 0),
                "Arm_L": (-0.55, 0.12, 0.22), "Arm_R": (-0.50, -0.12, -0.22),
                "Forearm_L": (-0.95, 0, 0), "Forearm_R": (-0.85, 0, 0),
            }, -0.10),
            (0.32, {  # explosive extension off the ground
                "Hips": (-0.04, 0.0, 0.0), "Spine": (-0.08, 0.0, 0.0), "Chest": (-0.04, 0.0, 0.0), "Head": (-0.04, 0.0, 0.0),
                "Thigh_L": (-0.18, 0.02, 0.03), "Thigh_R": (-0.06, -0.02, -0.03),
                "Shin_L": (0.18, 0, 0), "Shin_R": (0.12, 0, 0),
                "Foot_L": (0.25, 0, 0), "Foot_R": (0.25, 0, 0),
                "Arm_L": (-2.15, 0.08, 0.20), "Arm_R": (-1.95, -0.08, -0.20),
                "Forearm_L": (-0.28, 0, 0), "Forearm_R": (-0.30, 0, 0),
                "Cape_1": (-0.25, 0, 0),
            }, 0.04),
            (1.0, {  # lead knee rises into the air
                "Hips": (0.02, 0.0, 0.0), "Spine": (0.06, 0.0, 0.0), "Chest": (0.04, 0.0, 0.0), "Head": (-0.06, 0.0, 0.0),
                "Thigh_L": (-0.92, 0.05, 0.04), "Thigh_R": (-0.28, -0.04, -0.04),
                "Shin_L": (0.85, 0, 0), "Shin_R": (0.42, 0, 0),
                "Foot_L": (0.12, 0, 0), "Foot_R": (0.18, 0, 0),
                "Arm_L": (-1.75, 0.12, 0.28), "Arm_R": (-1.35, -0.12, -0.26),
                "Forearm_L": (-0.55, 0, 0), "Forearm_R": (-0.75, 0, 0),
                "Cape_1": (-0.32, 0, 0),
            }, 0.02),
        ]
        return _sample_keys(keys, t_sec / max(1e-6, duration))

    if clip_name == "Fall":
        bob = math.sin(w) * 0.03
        sway = math.sin(w) * 0.06
        rot = {
            "Hips": (0.03, sway * 0.4, sway), "Spine": (-0.06, 0.0, -sway * 0.5), "Chest": (-0.05, sway * 0.5, -sway * 0.4),
            "Head": (-0.04, -sway, 0.0),
            "Thigh_L": (-0.72 + sway, 0.06, 0.10 + s * 0.04), "Thigh_R": (-0.34 - sway, -0.06, -0.10 + s * 0.04),
            "Shin_L": (0.72 + s * 0.08, 0, 0), "Shin_R": (0.88 - s * 0.08, 0, 0),
            "Foot_L": (0.18, 0, 0), "Foot_R": (0.12, 0, 0),
            "Arm_L": (-1.35 + s * 0.12, 0.18, 0.42 + s * 0.05), "Arm_R": (-1.25 - s * 0.12, -0.18, -0.42 + s * 0.05),
            "Forearm_L": (-0.55, 0, 0), "Forearm_R": (-0.62, 0, 0),
            "Cape_1": (-0.42 + s * 0.08, 0, 0), "Cape_2": (-0.20 + s * 0.10, 0, 0),
        }
        return rot, (0.0, bob, 0.0)

    if clip_name == "Land":
        keys = [
            (0.0, {  # impact absorption
                "Hips": (0.12, 0.0, 0.0), "Spine": (0.32, 0.0, 0.0), "Chest": (0.18, 0.0, 0.0), "Head": (-0.22, 0.0, 0.0),
                "Thigh_L": (-0.92, 0.08, 0.05), "Thigh_R": (-0.88, -0.08, -0.05),
                "Shin_L": (1.22, 0, 0), "Shin_R": (1.18, 0, 0),
                "Foot_L": (-0.22, 0, 0), "Foot_R": (-0.22, 0, 0),
                "Arm_L": (-0.85, 0.15, 0.45), "Arm_R": (-0.82, -0.15, -0.45),
                "Forearm_L": (-0.75, 0, 0), "Forearm_R": (-0.75, 0, 0),
                "Cape_1": (0.35, 0, 0),
            }, -0.14),
            (0.45, {  # rebound
                "Hips": (0.04, 0.0, 0.0), "Spine": (0.12, 0.0, 0.0), "Chest": (0.06, 0.0, 0.0), "Head": (-0.08, 0.0, 0.0),
                "Thigh_L": (-0.32, 0.04, 0.03), "Thigh_R": (-0.28, -0.04, -0.03),
                "Shin_L": (0.42, 0, 0), "Shin_R": (0.40, 0, 0),
                "Foot_L": (-0.06, 0, 0), "Foot_R": (-0.06, 0, 0),
                "Arm_L": (-0.65, 0.12, 0.24), "Arm_R": (-0.60, -0.12, -0.24),
                "Forearm_L": (-0.75, 0, 0), "Forearm_R": (-0.70, 0, 0),
            }, -0.05),
            (1.0, {
                "Hips": (0.0, 0.0, 0.0), "Spine": (0.03, 0.0, 0.0), "Chest": (0.02, 0.0, 0.0), "Head": (0.0, 0.0, 0.0),
                "Thigh_L": (-0.10, 0.03, 0.02), "Thigh_R": (-0.08, -0.03, -0.02),
                "Shin_L": (0.16, 0, 0), "Shin_R": (0.12, 0, 0),
                "Arm_L": (-0.50, 0.12, 0.14), "Arm_R": (-0.50, -0.12, -0.14),
                "Forearm_L": (-0.80, 0, 0), "Forearm_R": (-0.75, 0, 0),
            }, 0.0),
        ]
        return _sample_keys(keys, t_sec / max(1e-6, duration))

    if clip_name in ("Strafe_L", "Strafe_R"):
        # side = +1 reaches toward local +X (A key: strafe left), -1 toward local -X (D key: strafe right).
        side = 1.0 if clip_name == "Strafe_L" else -1.0
        # Lateral stepping: the leading leg reaches toward `side`, trailing leg closes in.
        # With character facing +Z, a point (0, -L, 0) rotated by rz reaches x = L*sin(rz).
        # So reaching toward -X requires rz < 0.
        lead_swing = 0.46 * side  # positive -> +X, negative -> -X
        step = math.sin(w)
        lead_lift = max(0.0, math.cos(w))
        trail_lift = max(0.0, -math.cos(w))
        rot = {
            "Hips": (0.04, -side * 0.10, side * 0.06 * math.cos(w)),
            "Spine": (0.08, side * 0.12, -side * 0.05),
            "Chest": (0.04, side * 0.08, -side * 0.04),
            "Head": (-0.04, -side * 0.14, 0.0),
            "Thigh_L": (-0.14 + (step if side > 0 else -step) * 0.30,
                        0.04,
                        lead_swing * (lead_lift * 1.4 if side > 0 else trail_lift * 1.4) - 0.06 * side),
            "Thigh_R": (-0.12 - (step if side > 0 else -step) * 0.30,
                        -0.04,
                        lead_swing * (trail_lift * 1.4 if side > 0 else lead_lift * 1.4) + 0.06 * side),
            "Shin_L": (0.18 + trail_lift * 0.55, 0, 0),
            "Shin_R": (0.18 + lead_lift * 0.55, 0, 0),
            "Foot_L": (-0.06, 0, side * 0.12 * step),
            "Foot_R": (-0.06, 0, side * 0.12 * step),
            "Arm_L": (-0.82 + s * 0.12, 0.22, 0.30 - side * 0.08),
            "Arm_R": (-0.70 - s * 0.12, -0.22, -0.30 - side * 0.08),
            "Forearm_L": (-1.05, 0.15, 0), "Forearm_R": (-0.90, 0, 0),
            "Clavicle_L": (0, -0.10, 0.05), "Clavicle_R": (0, 0.10, -0.05),
            "Cape_1": (0.22 + s * 0.05, 0, side * 0.12 * math.cos(w)),
        }
        # Lateral hip translation (local X) keeps feet offset over the stepping direction.
        hip_x = side * 0.07 * math.cos(w)
        return rot, (hip_x, -0.03 + abs(s) * 0.035, 0.0)

    if clip_name == "Backpedal":
        # Deliberate backward steps: short stride, torso upright/slightly leaned back, guard raised.
        step_s = math.sin(w)
        c = math.cos(w)
        bounce = abs(math.sin(w)) * 0.03
        rot = {
            "Hips": (-0.05, step_s * 0.08, step_s * 0.03),
            "Spine": (-0.10, -step_s * 0.08, 0), "Chest": (-0.06, -step_s * 0.08, 0),
            "Neck": (-0.04, 0, 0), "Head": (-0.06, -step_s * 0.04, 0),
            # Positive Thigh rx swings foot toward -Z (behind the character).
            "Thigh_L": (step_s * 0.38 + 0.06, 0.05, 0.03),
            "Thigh_R": (-step_s * 0.38 + 0.06, -0.05, -0.03),
            "Shin_L": (0.22 + max(0.0, c) * 0.42, 0, 0),
            "Shin_R": (0.22 + max(0.0, -c) * 0.42, 0, 0),
            "Foot_L": (-0.12 + step_s * 0.12, 0.04, 0),
            "Foot_R": (-0.12 - step_s * 0.12, -0.04, 0),
            "Toe_L": (max(0.0, -step_s) * 0.25, 0, 0),
            "Toe_R": (max(0.0, step_s) * 0.25, 0, 0),
            "Arm_L": (-0.88 - step_s * 0.10, 0.24, 0.20), "Forearm_L": (-1.15, 0.2, 0),
            "Arm_R": (-0.78 + step_s * 0.10, -0.20, -0.20), "Forearm_R": (-0.95, 0, 0),
            "Cape_1": (-0.12 + c * 0.05, 0, 0), "Cape_2": (-0.06 + c * 0.05, 0, 0),
        }
        return rot, (0.0, -0.02 + bounce, 0.0)

    raise KeyError(f"unknown locomotion clip: {clip_name}")
