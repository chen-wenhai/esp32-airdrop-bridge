#!/usr/bin/env python3
"""Validate the Receiver /Ask 200 binary plist fixture."""

import plistlib
import re
from pathlib import Path


def main() -> int:
    inc = Path(__file__).resolve().parent.parent / "firmware/components/airdrop_protocol/ask_response.inc"
    text = inc.read_text(encoding="utf-8")
    array = re.search(r"airdrop_ask_response\[\]\s*=\s*\{(.*?)\};", text, re.S)
    if not array:
        raise SystemExit("airdrop_ask_response array not found")
    data = bytes(int(token, 16) for token in re.findall(r"0x[0-9a-fA-F]{2}", array.group(1)))
    assert len(data) == 115, len(data)
    parsed = plistlib.loads(data)
    assert parsed == {
        "ReceiverComputerName": "ESP32 Bridge",
        "ReceiverModelName": "ESP32-S3",
    }, parsed
    print("ask_response_plist: 115 bytes, binary plist fields verified")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
