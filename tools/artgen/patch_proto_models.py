"""Point the schema unit prototypes at the dedicated building / NPC model kinds.

The demo map's town hall, barracks, farm, gold mine, shops and NPCs used to fall back to ``tower`` or
``footman`` art because their prototypes carried no ``model_kind`` field. This patch writes the
``model_kind`` that the new GLBs in the art pack answer to.

The edit is surgical (one inserted/updated JSON line per prototype) so the surrounding formatting and
any concurrent content work in these files stay untouched. Safe to re-run.

Usage:
  python tools/artgen/patch_proto_models.py          # patch the schema files
  python tools/artgen/patch_proto_models.py --check  # report current values only
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SCHEMAS = ROOT / "schemas"
sys.path.insert(0, str(Path(__file__).resolve().parent))

from buildings import PROTO_MODEL_KINDS, PROTO_SCALES  # noqa: E402


def current_kind(text: str, pid: str):
    """Return the model_kind currently declared for a prototype, or None."""
    m = re.search(r'"id"\s*:\s*"' + re.escape(pid) + r'"', text)
    if not m:
        return "absent"
    tail = text[m.end():]
    block_end = tail.find('"id"')
    block = tail if block_end < 0 else tail[:block_end]
    mk = re.search(r'"model_kind"\s*:\s*"([^"]*)"', block)
    return mk.group(1) if mk else None


def patch_text(text: str, pid: str, kind: str):
    """Insert or replace model_kind inside the prototype's fields block."""
    m = re.search(r'"id"\s*:\s*"' + re.escape(pid) + r'"', text)
    if not m:
        return text, "absent"
    tail_start = m.end()
    block_end = text.find('"id"', tail_start)
    block = text[tail_start:] if block_end < 0 else text[tail_start:block_end]

    existing = re.search(r'("model_kind"\s*:\s*)"([^"]*)"', block)
    if existing:
        if existing.group(2) == kind:
            return text, "ok"
        new_block = block[:existing.start()] + f'{existing.group(1)}"{kind}"' + block[existing.end():]
        return text[:tail_start] + new_block + (text[tail_start + len(block):]), "replaced"

    fm = re.search(r'"fields"\s*:\s*\{', block)
    if not fm:
        return text, "no-fields"
    insert_at = tail_start + fm.end()
    # Match the indentation of the first key inside the fields block
    rest = text[insert_at:]
    nl = rest.find("\n")
    indent = re.match(r"\s*", rest[nl + 1:]).group(0) if nl >= 0 else "        "
    line = f'\n{indent}"model_kind": "{kind}",'
    return text[:insert_at] + line + text[insert_at:], "inserted"


def patch_scale(text: str, pid: str, scale: float):
    """Replace the prototype's scale value (only when the key already exists)."""
    m = re.search(r'"id"\s*:\s*"' + re.escape(pid) + r'"', text)
    if not m:
        return text, "absent"
    tail_start = m.end()
    block_end = text.find('"id"', tail_start)
    block = text[tail_start:] if block_end < 0 else text[tail_start:block_end]
    sc = re.search(r'("scale"\s*:\s*)([-0-9.eE+]+)', block)
    if not sc:
        return text, "no-scale"
    old = float(sc.group(2))
    if abs(old - scale) < 1e-6:
        return text, "ok"
    new_block = block[:sc.start()] + f'{sc.group(1)}{scale:g}' + block[sc.end():]
    return text[:tail_start] + new_block + (text[tail_start + len(block):]), f"{old:g}->{scale:g}"


def main():
    check = "--check" in sys.argv
    total = 0
    for name in ("builtin_prototypes.json", "class_prototypes.json", "wow_content_pack.json"):
        p = SCHEMAS / name
        if not p.exists():
            continue
        text = p.read_text(encoding="utf-8")
        print(f"[{name}]")
        file_changes = 0
        for pid, kind in PROTO_MODEL_KINDS.items():
            have = current_kind(text, pid)
            if have == "absent":
                continue
            if have == kind:
                print(f"  ok    {pid:34s} model_kind={kind}")
            else:
                if check:
                    print(f"  diff  {pid:34s} {have!r} -> {kind!r}")
                else:
                    text, action = patch_text(text, pid, kind)
                    print(f"  {action:9s} {pid:34s} {have!r} -> {kind!r}")
                file_changes += 1
            if pid in PROTO_SCALES:
                if check:
                    print(f"  scale {pid:34s} -> {PROTO_SCALES[pid]:g}")
                else:
                    text, act = patch_scale(text, pid, PROTO_SCALES[pid])
                    if act not in ("ok", "no-scale", "absent"):
                        print(f"  scale {pid:34s} {act}")
                        file_changes += 1
        total += file_changes
        if not check and file_changes:
            json.loads(text)  # validate before writing
            p.write_text(text, encoding="utf-8")
            print(f"  wrote {name}")
    print(f"total {'pending' if check else 'changes'}: {total}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())