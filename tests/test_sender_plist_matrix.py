#!/usr/bin/env python3
"""Cross-check Sender binary plist wire-format boundary cases with plistlib."""

import plistlib
import sys
from pathlib import Path


def expected_ask(file_name, file_type, file_size, sender_name):
    transfer_id = "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A"
    return {
        "BundleID": "com.apple.finder",
        "ConvertMediaFormats": False,
        "Files": [
            {
                "ConvertMediaFormats": False,
                "FileBomPath": "./" + file_name,
                "FileIsDirectory": False,
                "FileName": file_name,
                "FileSize": file_size,
                "FileType": file_type,
            }
        ],
        "SenderComputerName": sender_name,
        "SenderID": "0123456789ab",
        "SenderModelName": "ESP32-S3",
        "TransferID": {"id": transfer_id},
        "TransferType": {"files": {}},
    }


def main() -> int:
    build_dir = Path(sys.argv[1] if len(sys.argv) > 1 else ".")
    failures = 0

    discover_path = build_dir / "sender_discover_body.bin"
    try:
        discover = plistlib.loads(discover_path.read_bytes())
    except Exception as exc:
        print(f"FAIL discover body: {exc}")
        failures += 1
    else:
        if discover != {}:
            print(f"FAIL discover body expected empty dict, got {discover!r}")
            failures += 1
        else:
            print(
                f"PASS discover_body ({discover_path.stat().st_size} bytes, plistlib verified)"
            )

    cases = [
        (
            "sender_ask_body_boundary13.bin",
            "a" * 13,
            "public.jpeg",
            255,
            "s3bridge",
        ),
        (
            "sender_ask_body_boundary255.bin",
            "b" * 255,
            "public.data",
            65536,
            "ESP32 Bridge",
        ),
        (
            "sender_ask_body_utf16_15.bin",
            "\u4e2d" * 11 + ".txt",
            "public.plain-text",
            256,
            "ESP32 Bridge",
        ),
        (
            "sender_ask_body_utf16_emoji.bin",
            "\U0001f4c4" * 8 + ".txt",
            "public.plain-text",
            0,
            "ESP32 Bridge",
        ),
        (
            "sender_ask_body_uint64.bin",
            "big.bin",
            "public.data",
            4294967296,
            "S" * 260,
        ),
    ]

    for dump_name, wire_name, file_type, file_size, sender_name in cases:
        path = build_dir / dump_name
        try:
            parsed = plistlib.loads(path.read_bytes())
        except Exception as exc:
            print(f"FAIL {dump_name}: {exc}")
            failures += 1
            continue
        expected = expected_ask(wire_name, file_type, file_size, sender_name)
        if parsed != expected:
            print(f"FAIL {dump_name}: parsed fields differ")
            print("  parsed:  ", parsed)
            print("  expected:", expected)
            failures += 1
        else:
            print(f"PASS {dump_name} ({path.stat().st_size} bytes, plistlib verified)")

    if failures != 0:
        print(f"sender_ask_plist_matrix: {failures} failure(s)")
        return 1
    print("sender_ask_plist_matrix: all checks passed")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
