"""Compatibility entry point -> delegates to HD generator (generate_hd.py).

The original low-poly first-pass generator was superseded by the HD pipeline.
Running this script now produces the HD models + assets/wce_hd_art.wmap archive.
"""
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

from generate_hd import generate_hd, verify_hd  # noqa: E402

if __name__ == "__main__":
    wp = HERE.parent.parent / "assets" / "wce_hd_art.wmap"
    if "--check-only" not in sys.argv:
        wp = generate_hd()
    ok = verify_hd(wp)
    sys.exit(0 if ok else 1)
