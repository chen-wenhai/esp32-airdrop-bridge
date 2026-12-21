#!/usr/bin/env python3
"""Generate a 1x1 PNG fixture include for the Sender upload payload."""

import struct
import zlib


def chunk(tag: bytes, data: bytes) -> bytes:
    body = tag + data
    return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)


def main() -> None:
    ihdr = struct.pack(">IIBBBBB", 1, 1, 8, 2, 0, 0, 0)
    raw = b"\x00\xff\x00\x00"
    png = (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )
    print("static const uint8_t sender_hello_png[] = {")
    for i in range(0, len(png), 12):
        print("    " + ", ".join("0x%02x" % b for b in png[i : i + 12]) + ",")
    print("};")
    print(f"/* bytes={len(png)} */")


if __name__ == "__main__":
    main()
