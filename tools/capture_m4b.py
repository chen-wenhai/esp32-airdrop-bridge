#!/usr/bin/env python3
"""Capture timestamped ESP32-S3 UART/USB-Serial-JTAG output for M4-B runs.

Each captured line is prefixed with host monotonic milliseconds since capture
start. Device-side TLS-TRACE timestamps remain authoritative for timing math.
"""

import argparse
import sys
import time
from pathlib import Path

import serial


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--port", default="COM5")
    parser.add_argument("--baud", type=int, default=115200)
    parser.add_argument("--duration", type=float, default=75.0)
    parser.add_argument("--output", required=True)
    parser.add_argument("--no-reset", action="store_true")
    args = parser.parse_args()

    output = Path(args.output)
    output.parent.mkdir(parents=True, exist_ok=True)
    with serial.Serial(args.port, args.baud, timeout=0.05) as port:
        port.reset_input_buffer()
        if not args.no_reset:
            port.dtr = False
            port.rts = True
            time.sleep(0.12)
            port.rts = False
            time.sleep(0.05)
        start = time.monotonic()
        deadline = start + args.duration
        pending = bytearray()
        lines = 0
        with output.open("w", encoding="utf-8", newline="\n") as log:
            while time.monotonic() < deadline:
                chunk = port.read(4096)
                if not chunk:
                    continue
                pending.extend(chunk)
                while True:
                    newline = pending.find(b"\n")
                    if newline < 0:
                        break
                    raw = bytes(pending[: newline + 1])
                    del pending[: newline + 1]
                    text = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                    elapsed_ms = (time.monotonic() - start) * 1000.0
                    log.write(f"[+{elapsed_ms:10.1f} ms] {text}\n")
                    log.flush()
                    lines += 1
            if pending:
                text = bytes(pending).decode("utf-8", errors="replace").rstrip("\r\n")
                elapsed_ms = (time.monotonic() - start) * 1000.0
                log.write(f"[+{elapsed_ms:10.1f} ms] {text}\n")
                lines += 1
    print(f"captured {lines} lines in {args.duration:.1f}s -> {output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
