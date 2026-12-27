#!/usr/bin/env python3
"""Parse the UTF-16BE Ask binary plist emitted for a localized filename."""

import plistlib
import sys
from pathlib import Path


def main() -> int:
    path = Path(sys.argv[1] if len(sys.argv) > 1 else "sender_ask_body_utf8.bin")
    data = path.read_bytes()
    parsed = plistlib.loads(data)
    name = "\u6d4b\u8bd5\u6587\u4ef6\U0001f4c4.txt"
    expected = {
        "BundleID": "com.apple.finder",
        "ConvertMediaFormats": False,
        "Files": [
            {
                "ConvertMediaFormats": False,
                "FileBomPath": "./" + name,
                "FileIsDirectory": False,
                "FileName": name,
                "FileSize": 123,
                "FileType": "public.plain-text",
            }
        ],
        "SenderComputerName": "ESP32 Bridge",
        "SenderID": "0123456789ab",
        "SenderModelName": "ESP32-S3",
        "TransferID": {"id": "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A"},
        "TransferType": {"files": {}},
    }
    if parsed != expected:
        print("parsed:", parsed)
        print("expected:", expected)
        return 1
    print(
        f"sender_ask_plist_utf8: {len(data)} bytes parsed by plistlib, "
        "UTF-8/UTF-16 filename fields verified"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
