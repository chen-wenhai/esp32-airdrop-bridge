#!/usr/bin/env python3
"""Generate deterministic ODC CPIO and dvzip fixtures for test_airdrop_upload.c."""

import struct
import zlib


def odc_header(name: str, mode: int, size: int, ino: int) -> bytes:
    namesize = len(name) + 1
    return (
        b"070707"
        + b"000000"
        + ("%06o" % ino).encode()
        + ("%06o" % mode).encode()
        + b"000000"
        + b"000000"
        + b"000001"
        + b"000000"
        + b"00000000000"
        + ("%06o" % namesize).encode()
        + ("%011o" % size).encode()
    )


def entry(name: str, mode: int, data: bytes, ino: int) -> bytes:
    return odc_header(name, mode, len(data), ino) + name.encode() + b"\0" + data


def c_array(name: str, data: bytes) -> str:
    lines = [f"static const uint8_t {name}[] = {{"]
    for i in range(0, len(data), 12):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i : i + 12]) + ",")
    lines.append("};")
    return "\n".join(lines)


def main() -> None:
    content = b"Hello AirDrop from iPhone!\n"
    cpio = (
        entry(".", 0o040755, b"", 1)
        + entry("hello.txt", 0o100644, content, 2)
        + entry("TRAILER!!!", 0, b"", 0)
    )
    z = zlib.compress(cpio, 9)
    dv1 = struct.pack(">I", len(z)) + z
    half = len(cpio) // 2
    z1 = zlib.compress(cpio[:half], 9)
    z2 = zlib.compress(cpio[half:], 9)
    dv2 = struct.pack(">I", len(z1)) + z1 + struct.pack(">I", len(z2)) + z2
    large_payload = bytes(index & 0xff for index in range(262144))
    large_z = zlib.compress(large_payload, 9)
    dv_large = struct.pack(">I", len(large_z)) + large_z
    print(c_array("fixture_cpio", cpio))
    print(c_array("fixture_dvzip_compressed", dv1))
    print(c_array("fixture_dvzip_two_blocks", dv2))
    print(c_array("fixture_dvzip_large_compressed", dv_large))
    print(
        f"/* cpio={len(cpio)} dv1={len(dv1)} dv2={len(dv2)} "
        f"large_payload={len(large_payload)} dv_large={len(dv_large)} content={len(content)} */"
    )


if __name__ == "__main__":
    main()
