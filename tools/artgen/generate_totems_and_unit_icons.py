"""Generate 4 dedicated shaman elemental totems + unit icons for remaining prototypes.

- `unit.totem.{stoneskin,windfury,searing,healing_stream}` previously all shared `bone_totem`
  and had neither portrait nor icon. Builds 4 distinct carved elemental totem GLBs under
  `models/units/<kind>.glb` and updates their schema `model_kind` + catalog entries.
- Adds framed `ui/icons/units/<kind>.png` icons (and portrait fallbacks) for bosses/summons
  that lacked a unit-directory icon (`cthun`, `kaelthas`, `onyxia`, `vashj`, `cthun_tentacle`, `phoenix`).

Deterministic (fixed seeds). Packs into `assets/wce_hd_art.wmap` and syncs disk manifests.
"""
from __future__ import annotations

import io
import json
import math
import sys
from pathlib import Path

from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parents[2]
ASSETS = ROOT / "assets"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from environment_assets import _new_model, _env_clips, _box  # noqa: E402
from buildings import _beam  # noqa: E402
from hd_common import WHITE as W  # noqa: E402
from gltf_kit import LoadedGLB  # noqa: E402
from generate_hd import make_hd_portrait  # noqa: E402
from pack_environment_assets import save_model_icon  # noqa: E402
from wmap_packer import WmapBuilder, read_wmap, sha256_hex  # noqa: E402


TOTEM_SPECS = {
    "totem_stoneskin": {"seed": 5101, "stone": (158, 132, 92), "glow": "stone", "accent": "gold"},
    "totem_windfury": {"seed": 5102, "stone": (92, 122, 158), "glow": "ice", "accent": "crystal"},
    "totem_searing": {"seed": 5103, "stone": (138, 76, 58), "glow": "ember", "accent": "copper"},
    "totem_healing_stream": {"seed": 5104, "stone": (76, 132, 112), "glow": "crystal", "accent": "gold"},
}


def _build_elemental_totem(kind: str):
    spec = TOTEM_SPECS[kind]
    rm, R = _new_model(kind, "building", spec["seed"])
    root = rm.add_joint("Root", (0, 0, 0))
    body = rm.add_joint("Body", (0, 0.7, 0), root)
    head = rm.add_joint("Head", (0, 2.15, 0), body)
    g = rm.geo
    # Octagonal carved stone totem column on stepped plinth (~2.5m tall total)
    g.add_revolve([(0.62, 0.0), (0.62, 0.18), (0.48, 0.22)], 8, W, root, region=R["stone_dark"])
    g.add_revolve([(0.40, 0.20), (0.44, 0.55), (0.38, 1.35), (0.44, 2.05), (0.38, 2.32)], 8, W, body, region=R["granite"])
    # Painted elemental bands + rope lashings
    band_key = {"totem_stoneskin": "cloth_blue", "totem_windfury": "cloth_blue",
                "totem_searing": "cloth_red", "totem_healing_stream": "cloth_green"}[kind]
    for yy in (0.55, 1.32, 2.08):
        g.add_torus((0, yy, 0), 0.43, 0.045, (0, 1, 0), W, body, segs_R=16, segs_r=6, region=R[band_key])
        g.add_torus((0, yy + 0.08, 0), 0.42, 0.022, (0, 1, 0), W, body, segs_R=16, segs_r=5, region=R["timber"])
    # Carved face on top block + elemental crest
    _box(g, (0, 1.74, 0.36), (0.46, 0.52, 0.12), body, R, "timber", r=0.03)
    for sx in (-1, 1):
        # Glowing eyes + brow ridges
        _box(g, (sx * 0.11, 1.84, 0.42), (0.09, 0.06, 0.04), body, R, spec["glow"], r=0.01)
        _box(g, (sx * 0.11, 1.90, 0.43), (0.14, 0.04, 0.05), body, R, "timber", r=0.01)
        # Side carved wings / horns
        g.add_tube([(sx * 0.36, 1.95, 0), (sx * 0.68, 2.28, 0.02), (sx * 0.76, 2.56, 0.05)],
                   [0.07, 0.05, 0.015], 7, W, head, region=R["bone"])

    # Distinct elemental crown per totem
    if kind == "totem_stoneskin":
        # Earth shield tablet + crystal geodes on shoulders
        _box(g, (0, 2.48, 0), (0.86, 0.52, 0.32), head, R, "stone", r=0.05)
        for sx in (-1, 1):
            _box(g, (sx * 0.42, 1.05, 0), (0.24, 0.62, 0.36), body, R, "stone", r=0.04)
        for k in range(5):
            a = (k - 2) * 0.38
            _box(g, (math.sin(a) * 0.36, 2.86 - abs(k - 2) * 0.05, math.cos(a) * 0.08),
                 (0.12, 0.28, 0.14), head, R, "gold", r=0.02)
    elif kind == "totem_windfury":
        # Forked lightning rod spire with arcane-blue arc spheres
        g.add_tube([(0, 2.30, 0), (0, 2.95, 0), (0, 3.25, 0)], [0.09, 0.06, 0.02], 8, W, head, region=R["iron"])
        for sx in (-1, 1):
            g.add_tube([(0, 2.45, 0), (sx * 0.38, 2.78, 0), (sx * 0.46, 3.10, 0)], [0.06, 0.045, 0.02], 7, W, head, region=R["iron"])
            g.add_sphere((sx * 0.46, 3.12, 0), 0.065, W, head, rings=6, segs=8, region=R["ice"])
        g.add_sphere((0, 3.28, 0), 0.10, W, head, rings=7, segs=10, region=R["ice"])
        g.add_torus((0, 2.68, 0), 0.24, 0.022, (0, 0, 1), W, head, segs_R=18, segs_r=6, region=R["crystal"])
    elif kind == "totem_searing":
        # Flaming brazier bowl + tongues of fire + skull totem faces
        g.add_revolve([(0.34, 2.26), (0.58, 2.48), (0.54, 2.64), (0.38, 2.56)], 12, W, head, region=R["iron"])
        for k in range(8):
            a = k * math.pi * 0.25
            px, pz = math.cos(a) * 0.34, math.sin(a) * 0.34
            g.add_tube([(px, 2.56, pz), (px * 1.25, 2.95, pz * 1.25), (px * 0.6, 3.12, pz * 0.6)],
                       [0.085, 0.06, 0.012], 7, W, head, region=R["ember"])
        g.add_sphere((0, 2.74, 0), 0.24, W, head, rings=7, segs=10, region=R["ember"])
    else:
        # Water basin + rising droplet crystals + curved shell halo
        g.add_revolve([(0.30, 2.28), (0.56, 2.44), (0.52, 2.60), (0.28, 2.50)], 14, W, head, region=R["copper"])
        for k in range(5):
            a = math.pi + (k / 4.0) * math.pi
            g.add_sphere((math.cos(a) * 0.48, 2.70 + math.sin(a) * -0.22, -0.08), 0.075, W, head, rings=6, segs=8, region=R["ice"])
        g.add_sphere((0, 2.78, 0), 0.11, W, head, rings=7, segs=9, region=R["crystal"])
        for sx in (-1, 1):
            g.add_sphere((sx * 0.24, 2.86, 0), 0.065, W, head, rings=5, segs=7, region=R["ice"])

    _env_clips(rm, ["Body", "Head"], sway_amp=0.012, dead_tilt=-0.9, dead_sink=0.22)
    return rm


def main():
    wmap_path = ASSETS / "wce_hd_art.wmap"
    existing = read_wmap(wmap_path, verify=True)
    builder = WmapBuilder()
    for k, v in existing.items():
        if k != "manifest.json":
            builder.add_file(k, v)
    pkg_manifest = json.loads(existing["manifest.json"].decode("utf-8"))
    cat = pkg_manifest["art_catalog"]
    protos = cat.setdefault("prototypes", {})

    schema_path = ROOT / "schemas" / "class_prototypes.json"
    schema = json.loads(schema_path.read_text(encoding="utf-8"))
    totem_kind_by_id = {
        "unit.totem.stoneskin": "totem_stoneskin",
        "unit.totem.windfury": "totem_windfury",
        "unit.totem.searing": "totem_searing",
        "unit.totem.healing_stream": "totem_healing_stream",
    }
    for o in schema.get("objects", []):
        if o.get("id") in totem_kind_by_id:
            o["fields"]["model_kind"] = totem_kind_by_id[o["id"]]
    schema_path.write_text(json.dumps(schema, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")

    loaded_for_prev = {}
    for kind in TOTEM_SPECS:
        rm = _build_elemental_totem(kind)
        rel = f"models/units/{kind}.glb"
        out = ASSETS / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        rm.save_glb(out)
        builder.add_file(rel, out.read_bytes())
        lm = LoadedGLB(out)
        loaded_for_prev[kind] = lm

        port = f"ui/portraits/{kind}.png"
        port512 = f"ui/portraits/{kind}_512.png"
        icon = f"ui/icons/units/{kind}.png"
        thumb = f"previews/thumbs/{kind}.png"
        make_hd_portrait(lm, ASSETS / port, size=256, is_structure=True, kind=kind)
        make_hd_portrait(lm, ASSETS / port512, size=512, is_structure=True, kind=kind)
        save_model_icon(lm, ASSETS / icon)
        thumb_p = ASSETS / thumb
        thumb_p.parent.mkdir(parents=True, exist_ok=True)
        Image.open(ASSETS / port).save(thumb_p)
        for r in (port, port512, icon, thumb):
            builder.add_file(r, (ASSETS / r).read_bytes())

        cat.setdefault("characters_extra", {})[kind] = {
            "path": rel, "category": "totem", "portrait": port, "icon": icon,
            "vertices": int(len(rm.geo.pos)), "triangles": int(len(rm.geo.indices) // 3),
            "animations": {cn: round(float(c["times"][-1]), 4) for cn, c in rm.clips.items()},
        }
        for pid, mk in totem_kind_by_id.items():
            if mk == kind:
                protos[pid] = {**protos.get(pid, {}), "model_kind": kind, "model": rel,
                               "portrait": port, "icon": icon}
        print(f"[TOTEM] {kind:22s} verts={len(rm.geo.pos)}")

    # Remaining missing ui/icons/units/<kind>.png for bosses/summons: derive framed icon from portrait
    for kind in ("cthun", "kaelthas", "onyxia", "vashj", "cthun_tentacle", "phoenix"):
        icon = f"ui/icons/units/{kind}.png"
        p512 = f"ui/portraits/{kind}_512.png"
        src_rel = p512 if p512 in existing else f"ui/portraits/{kind}.png"
        im = Image.open(io.BytesIO(existing[src_rel])).convert("RGBA").resize((256, 256), Image.Resampling.LANCZOS)
        im.save(ASSETS / icon)
        builder.add_file(icon, (ASSETS / icon).read_bytes())
        # Only overwrite catalog icon if there wasn't one
        pid_matches = [pid for pid, pv in protos.items() if isinstance(pv, dict) and pv.get("model_kind") == kind]
        for pid in pid_matches:
            protos[pid] = dict(protos[pid], icon=icon)

    # Also fill catalog icons for totem protos with schema defaults (they were absent in cat.prototypes)
    for pid, mk in totem_kind_by_id.items():
        protos[pid] = {**protos.get(pid, {}), "model_kind": mk, "model": f"models/units/{mk}.glb",
                       "portrait": f"ui/portraits/{mk}.png", "icon": f"ui/icons/units/{mk}.png"}

    cat["prototypes"] = protos
    pkg_manifest["art_catalog"] = cat
    sha_table = {k: sha256_hex(v) for k, v in builder.entries.items() if k != "manifest.json"}
    pkg_manifest["sha256"] = dict(sorted(sha_table.items()))
    builder.add_json("manifest.json", pkg_manifest)
    info = builder.save(wmap_path)
    print(f"[OK] Saved {info['path']}: {info['entries']} entries, {info['size_bytes']/1048576:.2f} MiB")

    # Sync disk manifest
    dm_path = ASSETS / "asset_manifest.json"
    dm = json.loads(dm_path.read_text(encoding="utf-8"))

    def pref(o):
        if isinstance(o, dict):
            return {k: pref(v) for k, v in o.items()}
        if isinstance(o, list):
            return [pref(v) for v in o]
        if isinstance(o, str) and o.split("/", 1)[0] in ("models", "textures", "ui", "previews", "audio"):
            return "assets/" + o
        return o
    dm["art_catalog"] = pref(cat)
    dsha = dm.setdefault("sha256", {})
    for rel, h in sha_table.items():
        dsha[f"assets/{rel}"] = h
    dm_path.write_text(json.dumps(dm, indent=2, ensure_ascii=False), encoding="utf-8")

    # Preview 4 totems
    from gltf_kit import render_loaded
    sheet = Image.new("RGB", (4 * 360, 360), (22, 28, 38))
    for i, (kind, lm) in enumerate(loaded_for_prev.items()):
        sheet.paste(Image.fromarray(render_loaded(lm, "Idle", 0.2, out_size=360, yaw=0.5, pitch=0.2, zoom=0.95)), (i * 360, 0))
    sheet.save(ASSETS / "previews" / "shaman_totems_overview.png")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
