#!/usr/bin/env python3
"""Parse the Ask binary plist emitted by test_airdrop_sender with plistlib."""

import plistlib
import sys
from pathlib import Path


def main() -> int:
    path = Path(sys.argv[1] if len(sys.argv) > 1 else "sender_ask_body.bin")
    data = path.read_bytes()
    parsed = plistlib.loads(data)
    expected = {
        "BundleID": "com.apple.finder",
        "ConvertMediaFormats": False,
        "Files": [
            {
                "ConvertMediaFormats": False,
                "FileBomPath": "./hello.jpg",
                "FileIsDirectory": False,
                "FileName": "hello.jpg",
                "FileSize": 445,
                "FileType": "public.jpeg",
            }
        ],
        "SenderComputerName": "s3bridge",
        "SenderID": "0123456789ab",
        "SenderModelName": "ESP32-S3",
        "TransferID": {"id": "1BE2D7FB-3F6E-4ED3-AF50-0D778B3A674A"},
        "TransferType": {"files": {}},
    }
    if parsed != expected:
        print("parsed:", parsed)
        print("expected:", expected)
        return 1
    print(f"sender_ask_plist: {len(data)} bytes parsed by plistlib, fields verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
