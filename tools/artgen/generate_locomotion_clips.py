"""Generate Jump / Fall / Land / Strafe_L / Strafe_R / Backpedal clips for biped GLBs and pack them.

What it does:
  1. Appends `add_locomotion_clips(RiggedModel)` for full artgen model rebuilds.
  2. Injects the 6 locomotion clips directly into existing GLB binaries (loose files + wce_hd_art.wmap)
     without rebuilding geometry, textures or weapon IK.
  3. Refreshes `manifest.json` / `assets/asset_manifest.json` hashes & `art_catalog.models[*].animations`,
     `class_model_meta.json`, and renders a pose contact sheet for visual verification.

Usage:
  python tools/artgen/generate_locomotion_clips.py
"""
from __future__ import annotations

import json
import math
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE))

from gltf_kit import LoadedGLB, quat_from_euler, render_mesh  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402
from locomotion_clips import (  # noqa: E402
    BIPED_REQUIRED_JOINTS, LOCOMOTION_SPECS, locomotion_pose,
)


def add_locomotion_clips(rm) -> list[str]:
    """Add the 6 standard locomotion clips to a RiggedModel in-place."""
    added = []
    for name, (dur, fps, _loop) in LOCOMOTION_SPECS.items():
        rm.add_clip(name, dur, fps, lambda t, n=name, d=dur: locomotion_pose(n, t, d))
        added.append(name)
    return added


def _append_f32_accessor(gltf, binc: bytearray, arr: np.ndarray, comp_type: int, type_name: str, minmax: bool):
    arr = np.ascontiguousarray(arr, dtype="<f4")
    while len(binc) % 4:
        binc.append(0)
    offset = len(binc)
    raw = arr.tobytes()
    binc.extend(raw)
    bv_idx = len(gltf["bufferViews"])
    gltf["bufferViews"].append({"buffer": 0, "byteOffset": offset, "byteLength": len(raw)})
    acc = {
        "bufferView": bv_idx,
        "componentType": comp_type,
        "count": int(arr.shape[0]),
        "type": type_name,
    }
    if minmax:
        acc["min"] = [float(arr.min())]
        acc["max"] = [float(arr.max())]
    acc_idx = len(gltf["accessors"])
    gltf["accessors"].append(acc)
    return acc_idx


def sample_existing_clip_rotation(glb: LoadedGLB, clip_name: str, node_idx: int, t_sec: float) -> np.ndarray:
    """Sample an existing clip's rotation channel (or node rest rotation) as a quaternion."""
    nodes = glb.gltf["nodes"]
    rest = nodes[node_idx].get("rotation", [0.0, 0.0, 0.0, 1.0])
    for a in glb.gltf.get("animations", []):
        if a["name"] != clip_name:
            continue
        for ch in a["channels"]:
            if ch["target"]["node"] != node_idx or ch["target"]["path"] != "rotation":
                continue
            s = a["samplers"][ch["sampler"]]
            times = glb.read_acc(s["input"]).reshape(-1)
            vals = glb.read_acc(s["output"])
            t = min(max(0.0, t_sec), float(times[-1]))
            idx = int(np.searchsorted(times, t, side="right"))
            i1 = min(max(idx, 1), len(times) - 1)
            i0 = i1 - 1
            dt = float(times[i1] - times[i0])
            f = (t - float(times[i0])) / dt if dt > 1e-6 else 0.0
            from gltf_kit import quat_slerp
            return quat_slerp(vals[i0], vals[i1], f).astype(np.float32)
    return np.asarray(rest, dtype=np.float32)


def build_injection_clip(glb: LoadedGLB, name: str, dur: float, fps: float) -> dict:
    """Build glTF animation dict for one locomotion clip using the GLB's own rest/Idle upper body.

    Non-root joints absent from our rot map inherit their Idle-pose rotations (not raw rest bind),
    so a sword/staff/bow grip or two-handed stance is preserved during Strafe/Backpedal/Land.
    """
    nodes = glb.gltf["nodes"]
    frames = max(2, int(round(dur * fps)) + 1)
    times = np.linspace(0.0, dur, frames, dtype=np.float32)
    n = len(nodes)
    rot_arrays = [[None] * n for _ in range(frames)]
    hips_base = np.asarray(nodes[1].get("translation", [0, 1, 0]), dtype=np.float64) if len(nodes) > 1 else np.zeros(3)
    trans_hips = np.zeros((frames, 3), dtype=np.float64)

    for fi, t in enumerate(times):
        rmap, root_off = locomotion_pose(name, float(t), dur)
        # Loop closure in pose space for looping clips (Jump/Land stay one-shot).
        for ni in range(n):
            jn = nodes[ni].get("name", "")
            if jn in rmap:
                q = quat_from_euler(*rmap[jn]).astype(np.float32)
            else:
                q = sample_existing_clip_rotation(glb, "Idle", ni, float(t) % 2.4)
            rot_arrays[fi][ni] = q
        # Apply root offset onto Hips (or Root if Hips missing) so Root stays clean.
        for ni in range(n):
            if nodes[ni].get("name") == "Hips":
                trans_hips[fi] = hips_base + np.asarray(root_off, dtype=np.float64)
                break
    if name not in ("Jump", "Land"):
        rot_arrays[-1] = list(rot_arrays[0])
        trans_hips[-1] = trans_hips[0]

    binc = bytearray(glb.binc)
    gltf = glb.gltf
    t_acc = _append_f32_accessor(gltf, binc, times.reshape(-1, 1), 5126, "SCALAR", True)
    samplers, channels = [], []
    # Only export rotation channels for joints that actually deviate from their rest rotation.
    for ni in range(n):
        arr = np.stack([rot_arrays[fi][ni] for fi in range(frames)], axis=0)
        rest_q = np.asarray(nodes[ni].get("rotation", [0.0, 0.0, 0.0, 1.0]), dtype=np.float32)
        if float(np.max(np.abs(arr - rest_q[None, :]))) < 1e-5:
            continue
        r_acc = _append_f32_accessor(gltf, binc, arr, 5126, "VEC4", False)
        samplers.append({"input": t_acc, "output": r_acc, "interpolation": "LINEAR"})
        channels.append({"sampler": len(samplers) - 1, "target": {"node": ni, "path": "rotation"}})
    hips_idx = next((i for i, nd in enumerate(nodes) if nd.get("name") == "Hips"), -1)
    if hips_idx >= 0:
        tr_acc = _append_f32_accessor(gltf, binc, trans_hips, 5126, "VEC3", False)
        samplers.append({"input": t_acc, "output": tr_acc, "interpolation": "LINEAR"})
        channels.append({"sampler": len(samplers) - 1, "target": {"node": hips_idx, "path": "translation"}})
    gltf["animations"].append({"name": name, "samplers": samplers, "channels": channels})
    glb.binc = bytes(binc)
    return glb


def serialize_glb(glb: LoadedGLB) -> bytes:
    g = json.loads(json.dumps(glb.gltf))
    binc = bytearray(glb.binc)
    while len(binc) % 4:
        binc.append(0)
    g["buffers"][0]["byteLength"] = len(binc)
    # Remove existing animations buffer references from byteOffset assumptions? Accessors point to bufferViews,
    # which remain valid; just ensure bin chunk length matches the last bufferView end.
    max_end = max(bv.get("byteOffset", 0) + bv["byteLength"] for bv in g["bufferViews"])
    while len(binc) < max_end:
        binc.append(0)
    jb = json.dumps(g, separators=(",", ":")).encode("utf-8")
    while len(jb) % 4:
        jb += b" "
    total = 12 + 8 + len(jb) + 8 + len(binc)
    out = bytearray(struct.pack("<III", 0x46546C67, 2, total))
    out += struct.pack("<II", len(jb), 0x4E4F534A) + jb
    out += struct.pack("<II", len(binc), 0x004E4942) + bytes(binc)
    return bytes(out)


def has_biped_rig(glb: LoadedGLB) -> bool:
    names = {nd.get("name", "") for nd in glb.gltf.get("nodes", [])}
    return BIPED_REQUIRED_JOINTS.issubset(names)


def inject_locomotion_bytes(glb_bytes: bytes, tmp_dir: Path) -> tuple[bytes, dict[str, float]]:
    tmp_path = tmp_dir / "_loco_work.glb"
    tmp_path.write_bytes(glb_bytes)
    glb = LoadedGLB(tmp_path)
    if not has_biped_rig(glb):
        return glb_bytes, {}
    # Drop stale copies of our target clips so the script is idempotent.
    target = set(LOCOMOTION_SPECS.keys())
    glb.gltf["animations"] = [a for a in glb.gltf.get("animations", []) if a.get("name") not in target]
    added = {}
    for name, (dur, fps, _loop) in LOCOMOTION_SPECS.items():
        build_injection_clip(glb, name, dur, fps)
        added[name] = round(dur, 4)
    out = serialize_glb(glb)
    tmp_path.unlink(missing_ok=True)
    return out, added


def update_manifest_entry(cat_entry: dict, anims: dict[str, float]):
    cat_entry.setdefault("animations", {}).update(anims)


def render_contact_sheet(root: Path) -> Path:
    """Render warrior key poses of all 6 new clips onto one contact sheet for visual QA."""
    tmp = root / "build" / "_loco_preview"
    tmp.mkdir(parents=True, exist_ok=True)
    glb_path = tmp / "warrior.glb"
    glb_path.write_bytes((root / "assets/models/classes/warrior.glb").read_bytes())
    mesh = LoadedGLB(glb_path)

    rows = [
        ("Jump", [0.0, 0.09, 0.21]),
        ("Fall", [0.0, 0.2, 0.4]),
        ("Land", [0.0, 0.12, 0.28]),
        ("Strafe_L", [0.0, 0.18, 0.36]),
        ("Strafe_R", [0.0, 0.18, 0.36]),
        ("Backpedal", [0.0, 0.23, 0.46]),
    ]
    tile_w, tile_h = 230, 300
    sheet = Image.new("RGB", (tile_w * 3, tile_h * len(rows)), (24, 26, 34))
    draw = ImageDraw.Draw(sheet)
    for row, (name, ts) in enumerate(rows):
        for col, ts_sec in enumerate(ts):
            pos, nrm = mesh.pose(name, ts_sec)
            arr = render_mesh(pos, mesh.col, mesh.idx.reshape(-1, 3), out_size=tile_h, yaw=0.55, pitch=0.12)
            im = Image.fromarray(arr[..., :3].astype(np.uint8), "RGB").resize((tile_w, tile_h))
            sheet.paste(im, (col * tile_w, row * tile_h))
            draw.text((col * tile_w + 8, row * tile_h + 8), f"{name} t={ts_sec:.2f}s", fill=(240, 235, 210))
    out_path = root / "screenshots" / "locomotion_clips_sheet.png"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    sheet.save(out_path)
    return out_path


def main():
    root = ROOT
    tmp_dir = root / "build" / "_loco_tmp"
    tmp_dir.mkdir(parents=True, exist_ok=True)

    wmap_path = root / "assets/wce_hd_art.wmap"
    entries = read_wmap(wmap_path, verify=True)
    changed_entries = {}
    total_updated = 0
    for key, data in list(entries.items()):
        if not (key.startswith("models/") and key.endswith(".glb")):
            continue
        new_bytes, anims = inject_locomotion_bytes(data, tmp_dir)
        if not anims:
            continue
        entries[key] = new_bytes
        changed_entries[key] = new_bytes
        total_updated += 1

        # Mirror loose file when present.
        loose = root / "assets" / key
        if loose.exists():
            loose.write_bytes(new_bytes)

    # Update embedded manifest.json (root-relative sha256 & art_catalog animations).
    manifest = json.loads(entries["manifest.json"].decode("utf-8"))
    for key, data in changed_entries.items():
        manifest.setdefault("sha256", {})[key] = sha256_hex(data)
        entry = manifest.get("art_catalog", {}).get("models", {}).get(Path(key).stem)
        if entry is not None:
            update_manifest_entry(entry, {n: d for n, (d, _, _) in LOCOMOTION_SPECS.items()})
    manifest["art_catalog"]["art_pack_version"] = max(4, int(manifest["art_catalog"].get("art_pack_version", 3)))
    new_manifest_bytes = json.dumps(manifest, indent=2, ensure_ascii=False).encode("utf-8")
    entries["manifest.json"] = new_manifest_bytes
    changed_entries["manifest.json"] = new_manifest_bytes

    # Rebuild wmap with sorted keys and full SHA verification.
    builder = WmapBuilder()
    for k, v in entries.items():
        builder.add_file(k, v)
    info = builder.save(wmap_path)
    print(f"[locomotion] wmap updated: {info['entries']} entries, {total_updated} biped models, {info['size_bytes']} bytes")

    # Loose asset_manifest.json (assets/-prefixed sha256 + art_catalog).
    am_path = root / "assets/asset_manifest.json"
    if am_path.exists():
        am = json.loads(am_path.read_text(encoding="utf-8"))
        for key, data in changed_entries.items():
            am.setdefault("sha256", {})[f"assets/{key}"] = sha256_hex(data)
            entry = am.get("art_catalog", {}).get("models", {}).get(Path(key).stem)
            if entry is not None:
                update_manifest_entry(entry, {n: d for n, (d, _, _) in LOCOMOTION_SPECS.items()})
        am["art_catalog"]["art_pack_version"] = manifest["art_catalog"]["art_pack_version"]
        am_path.write_text(json.dumps(am, indent=2, ensure_ascii=False), encoding="utf-8")

    # Update class_model_meta.json animation lists.
    cm_meta_path = root / "assets/models/classes/class_model_meta.json"
    if cm_meta_path.exists():
        meta = json.loads(cm_meta_path.read_text(encoding="utf-8"))
        for cid, rec in meta.items():
            an = rec.setdefault("animations", [])
            for n in LOCOMOTION_SPECS:
                if n not in an:
                    an.append(n)
        cm_meta_path.write_text(json.dumps(meta, indent=2, ensure_ascii=False), encoding="utf-8")

    try:
        sheet = render_contact_sheet(root)
        print(f"[locomotion] contact sheet: {sheet}")
    except Exception as ex:  # preview failure must not block asset generation
        print(f"[locomotion] warning: contact sheet skipped ({ex})")

    # Clean up temp dir
    for p in tmp_dir.glob("*"):
        if p.is_file():
            p.unlink()
    try:
        tmp_dir.rmdir()
    except OSError:
        pass


if __name__ == "__main__":
    main()
