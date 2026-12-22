#!/usr/bin/env python3
"""Offline E14d analyzer for a locally captured raw x-dvzip Upload body.

Uses Python stdlib zlib only. Outputs per-block offsets/lengths/Adler/hash and
optionally writes the concatenated CPIO stream to a local path.
"""
import argparse
import hashlib
import json
import struct
import zlib
from pathlib import Path


def analyze(body: bytes):
    blocks = []
    cpio = bytearray()
    pos = 0
    index = 0
    while pos < len(body):
        if len(body) - pos < 4:
            raise ValueError("short block header at offset %d" % pos)
        header = struct.unpack_from(">I", body, pos)[0]
        pos += 4
        stored = bool(header & 0x80000000)
        length = header & 0x7fffffff
        if length == 0:
            if any(body[pos:]):
                raise ValueError("non-zero data after terminator at %d" % pos)
            blocks.append({"index": index, "offset": pos - 4, "terminator": True})
            break
        if length > len(body) - pos:
            blocks.append({"index": index, "offset": pos - 4, "stored": stored,
                           "compressed_len": length, "complete": False,
                           "available": len(body) - pos})
            raise ValueError("truncated block %d: need %d have %d" %
                             (index, length, len(body) - pos))
        payload = body[pos:pos + length]
        if stored:
            out = payload
            info = {"adler32_ok": None}
        else:
            raw = zlib.decompress(payload)
            stored_adler = struct.unpack(">I", payload[-4:])[0]
            actual_adler = zlib.adler32(raw) & 0xffffffff
            info = {"adler32_ok": stored_adler == actual_adler,
                    "adler32": "0x%08x" % actual_adler}
            out = raw
        info.update({"index": index, "offset": pos - 4, "stored": stored,
                     "compressed_len": length, "output_len": len(out),
                     "output_sha256": hashlib.sha256(out).hexdigest()})
        blocks.append(info)
        cpio.extend(out)
        pos += length
        index += 1
    return blocks, bytes(cpio)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("body")
    ap.add_argument("--cpio-out")
    args = ap.parse_args()
    body = Path(args.body).read_bytes()
    try:
        blocks, cpio = analyze(body)
    except Exception as exc:
        print(json.dumps({"input_bytes": len(body), "error": str(exc)}, ensure_ascii=False))
        return 1
    report = {
        "input_bytes": len(body),
        "input_sha256": hashlib.sha256(body).hexdigest(),
        "blocks": blocks,
        "cpio_bytes": len(cpio),
        "cpio_sha256": hashlib.sha256(cpio).hexdigest(),
        "cpio_magic": cpio[:6].decode("ascii", errors="replace"),
    }
    print(json.dumps(report, ensure_ascii=False, indent=2))
    if args.cpio_out:
        Path(args.cpio_out).write_bytes(cpio)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
