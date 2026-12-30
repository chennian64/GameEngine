"""WMAP v1 binary packer matching C++ wce::WmapArchive::saveToFile byte-for-byte.

Reference: assets/maps/azeroth_bastion_td.wmap and src/CoreBase/src/CoreBase.cpp
  - u32 LE magic    = 0x50414D57 ("WMAP")
  - u32 LE version  = 1
  - u32 LE count
  - sorted keys (ordinal / byte-wise string sort, matching std::sort on std::string)
  - per entry: writeString(path UTF-8), writeString(sha256Hex 64 chars), u32 byteLength, raw bytes
  - trailing: writeString(sha256Hex of all preceding bytes)
"""
from __future__ import annotations

import hashlib
import json
import struct
from pathlib import Path

MAGIC_WMAP = 0x50414D57
FORMAT_VERSION = 1


def sha256_hex(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class WmapBuilder:
    def __init__(self):
        self.entries: dict[str, bytes] = {}

    def add_file(self, virtual_path: str, data: bytes | bytearray) -> str:
        norm = virtual_path.replace("\\", "/").lstrip("/")
        raw = bytes(data)
        self.entries[norm] = raw
        return sha256_hex(raw)

    def add_json(self, virtual_path: str, obj) -> None:
        text = json.dumps(obj, indent=2, ensure_ascii=False)
        self.add_file(virtual_path, text.encode("utf-8"))

    def build_bytes(self) -> bytes:
        # std::string byte-wise lexicographic sort == sorting by UTF-8 bytes in Python
        keys = sorted(self.entries.keys(), key=lambda s: s.encode("utf-8"))
        parts = [struct.pack("<III", MAGIC_WMAP, FORMAT_VERSION, len(keys))]
        for k in keys:
            data = self.entries[k]
            sha = sha256_hex(data).encode("ascii")
            path_b = k.encode("utf-8")
            parts.append(struct.pack("<I", len(path_b)))
            parts.append(path_b)
            parts.append(struct.pack("<I", len(sha)))
            parts.append(sha)
            parts.append(struct.pack("<I", len(data)))
            parts.append(data)
        body = b"".join(parts)
        h = sha256_hex(body).encode("ascii")
        return body + struct.pack("<I", len(h)) + h

    def save(self, path: Path) -> dict:
        path = Path(path)
        path.parent.mkdir(parents=True, exist_ok=True)
        # [HQ master guard] Only when writing the production art pack (never temp/test archives)
        if Path(path).resolve() == (Path(__file__).resolve().parents[2] / "assets" / "wce_hd_art.wmap").resolve():
            try:
                apply_hq_master_overrides(self)
            except Exception:
                pass
        blob = self.build_bytes()
        path.write_bytes(blob)
        return {
            "path": str(path.as_posix()),
            "entries": len(self.entries),
            "size_bytes": len(blob),
            "archive_sha256": sha256_hex(blob),
        }



HQ_ALLOW_NEW_KEYS = frozenset({
    "ui/icons/wow_items/rune_socket_punch.png",
})


def apply_hq_master_overrides(builder: "WmapBuilder", assets_dir: Path | None = None, sync_disk: bool = True) -> int:
    """[HQ master guard] Re-apply curated art_hq_icons masters onto keys already in builder.

    Only replaces existing keys (plus explicit HQ_ALLOW_NEW_KEYS whitelist) and updates
    manifest.json["sha256"] entries for any replaced/added keys. Returns count of applied keys.
    """
    if assets_dir is None:
        assets_dir = Path(__file__).resolve().parents[2] / "assets"
    assets_dir = Path(assets_dir)
    hq_dir = assets_dir / "art_hq_icons"
    if not hq_dir.is_dir():
        return 0
    replaced = 0
    changed: dict[str, str] = {}
    for p in sorted(hq_dir.rglob("*.png")):
        rel = p.relative_to(hq_dir).as_posix()
        data = p.read_bytes()
        in_b = rel in builder.entries
        if (in_b and builder.entries[rel] != data) or (not in_b and rel in HQ_ALLOW_NEW_KEYS):
            builder.add_file(rel, data)
            changed[rel] = sha256_hex(data)
            replaced += 1
            in_b = True
        if sync_disk:
            disk_p = assets_dir / rel
            if (disk_p.exists() or rel in HQ_ALLOW_NEW_KEYS) and (not disk_p.exists() or disk_p.read_bytes() != data):
                disk_p.parent.mkdir(parents=True, exist_ok=True)
                disk_p.write_bytes(data)
    if changed and "manifest.json" in builder.entries:
        try:
            m = json.loads(builder.entries["manifest.json"].decode("utf-8"))
            if isinstance(m.get("sha256"), dict):
                dirty = False
                for rel, sha in changed.items():
                    if m["sha256"].get(rel) != sha:
                        m["sha256"][rel] = sha
                        dirty = True
                if dirty:
                    builder.add_json("manifest.json", m)
        except Exception:
            pass
    return replaced


def read_wmap(path: Path, verify=True) -> dict[str, bytes]:
    """Python mirror of WmapArchive::loadFromFile with full checksum verification."""
    b = Path(path).read_bytes()
    magic, ver, count = struct.unpack_from("<III", b, 0)
    assert magic == MAGIC_WMAP, f"bad magic {magic:#x}"
    assert ver == FORMAT_VERSION, f"bad version {ver}"
    off = 12
    entries = {}
    for _ in range(count):
        plen = struct.unpack_from("<I", b, off)[0]
        off += 4
        key = b[off:off + plen].decode("utf-8")
        off += plen
        slen = struct.unpack_from("<I", b, off)[0]
        off += 4
        sha = b[off:off + slen].decode("ascii")
        off += slen
        dlen = struct.unpack_from("<I", b, off)[0]
        off += 4
        data = b[off:off + dlen]
        off += dlen
        if verify:
            assert sha256_hex(data) == sha, f"checksum mismatch for {key}"
        entries[key] = data
    payload_end = off
    hlen = struct.unpack_from("<I", b, off)[0]
    off += 4
    archive_hash = b[off:off + hlen].decode("ascii")
    off += hlen
    if verify:
        assert archive_hash == sha256_hex(b[:payload_end]), "archive trailing SHA-256 mismatch"
        assert off == len(b), "trailing garbage bytes in .wmap"
    return entries
