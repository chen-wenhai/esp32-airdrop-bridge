#!/usr/bin/env python3
"""Generate a binary-plist /Ask 200 response fixture for the Sender parser test."""

import plistlib


def c_array(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 12):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i : i + 12]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main() -> None:
    response = {
        "ReceiverComputerName": "iPhone",
        "IDSSessionID": "12345678-1234-1234-1234-123456789ABC",
        "ReceiverPseudonym": "pseudonym-value-123",
        "ReceiverPushToken": "push-token-value-456",
        "UnknownKey": "ignored",
        "Numeric": 42,
    }
    data = plistlib.dumps(response, fmt=plistlib.FMT_BINARY, sort_keys=True)
    print(c_array("fixture_ask_response", data))
    print(f"/* bytes={len(data)} */")


if __name__ == "__main__":
    main()
