#!/usr/bin/env python3
"""Cross-check the generic bplist writer sample with Python plistlib."""

import plistlib
import sys
from pathlib import Path


def main() -> int:
    build_dir = Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    path = build_dir / "bplist_generic_sample.bin"
    expected = {
        "title": "\u6d4b\u8bd5\U0001f4c4",
        "count": 4294967296,
        "enabled": True,
        "blob": bytes([0x00, 0x01, 0x02, 0xFE, 0xFF]),
        "items": [1, "two", False],
        "nested": {"k": "v"},
    }
    try:
        parsed = plistlib.loads(path.read_bytes())
    except Exception as exc:
        print(f"FAIL bplist_generic_sample: {exc}")
        return 1
    if parsed != expected:
        print("FAIL bplist_generic_sample: parsed fields differ")
        print("  parsed:  ", parsed)
        print("  expected:", expected)
        return 1
    print(f"PASS bplist_generic_sample ({path.stat().st_size} bytes, plistlib verified)")
    print("bplist_matrix: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
