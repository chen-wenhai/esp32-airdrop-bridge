#!/usr/bin/env python3
"""Validate the Receiver /Discover 200 binary plist fixture."""

import plistlib
import re
from pathlib import Path


def main() -> int:
    inc = Path(__file__).resolve().parent.parent / "firmware/components/airdrop_protocol/discover_response.inc"
    text = inc.read_text(encoding="utf-8")
    array = re.search(r"airdrop_discover_response\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not array:
        raise SystemExit("airdrop_discover_response array not found")
    data = bytes(int(token, 16) for token in re.findall(r"0x[0-9a-fA-F]{2}", array.group(1)))
    assert len(data) == 162, len(data)
    parsed = plistlib.loads(data)
    expected = {
        "ReceiverComputerName": "ESP32 Bridge",
        "ReceiverModelName": "ESP32-S3",
        # AirDrop carries this JSON text as raw plist Data, not as a nested plist.
        "ReceiverMediaCapabilities": b'{"Version": 1}',
    }
    assert parsed == expected, parsed
    assert isinstance(parsed["ReceiverMediaCapabilities"], bytes)
    assert not parsed.get("ReceiverRecordData"), "anonymous lab profile must not carry Apple identity data"
    print("discover_response_plist: 162 bytes, binary plist and media capabilities verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
