#!/usr/bin/env python3
"""E14d local capture of tagged Upload bodies.

Only UPLOAD_CAPTURE_* marker lines are decoded. Payload hex is deliberately
omitted from the ordinary serial log; the verified binary is written under
logs/upload_capture/ (gitignored, local and potentially private).
"""
import argparse
import hashlib
import re
import sys
import time
from datetime import datetime
from pathlib import Path

try:
    import serial
except ImportError:
    serial = None


BEGIN = re.compile(r"UPLOAD_CAPTURE_BEGIN .*?\bbytes=(\d+)\s+sha256=([0-9a-f]{64})")
DATA = re.compile(r"UPLOAD_CAPTURE_DATA offset=(\d+)\s+bytes=(\d+)\s+hex=([0-9a-f]+)")
END = re.compile(r"UPLOAD_CAPTURE_END bytes=(\d+)\s+sha256=([0-9a-f]{64})")


class Capture:
    def __init__(self, out_dir: Path, stem: str):
        self.out_dir = out_dir
        self.stem = stem
        self.reset()

    def reset(self):
        self.expected_size = None
        self.expected_hash = None
        self.chunks = {}
        self.completed = []
        self.errors = []

    def feed(self, text: str):
        mb = BEGIN.search(text)
        if mb:
            if self.expected_size is not None or self.chunks:
                self.errors.append("new BEGIN before previous capture ended")
            self.reset()
            self.expected_size = int(mb.group(1))
            self.expected_hash = mb.group(2)
            return True, "BEGIN bytes=%d sha256=%s" % (
                self.expected_size, self.expected_hash)
        md = DATA.search(text)
        if md:
            if self.expected_size is None:
                self.errors.append("DATA without BEGIN")
                return True, "DATA ignored (no BEGIN)"
            offset = int(md.group(1))
            count = int(md.group(2))
            try:
                raw = bytes.fromhex(md.group(3))
            except ValueError:
                self.errors.append("invalid hex at offset %d" % offset)
                return True, "DATA invalid hex ignored"
            if len(raw) != count:
                self.errors.append("length mismatch at offset %d" % offset)
                return True, "DATA length mismatch ignored"
            self.chunks[offset] = raw
            return True, "DATA offset=%d bytes=%d payload_omitted" % (offset, count)
        me = END.search(text)
        if me:
            if self.expected_size is None:
                self.errors.append("END without BEGIN")
                return True, "END ignored (no BEGIN)"
            size = int(me.group(1))
            digest = me.group(2)
            if size != self.expected_size or digest != self.expected_hash:
                self.errors.append("END metadata differs from BEGIN")
                return True, "END metadata mismatch"
            assembled = bytearray()
            for offset in sorted(self.chunks):
                if offset != len(assembled):
                    self.errors.append("non-contiguous capture at %d" % offset)
                    return True, "END rejected: non-contiguous"
                assembled.extend(self.chunks[offset])
            if len(assembled) != size:
                self.errors.append("captured bytes %d != expected %d" % (len(assembled), size))
                return True, "END rejected: size %d != %d" % (len(assembled), size)
            actual = hashlib.sha256(assembled).hexdigest()
            if actual != digest:
                self.errors.append("sha256 mismatch actual=%s expected=%s" % (actual, digest))
                return True, "END rejected: sha256 mismatch"
            self.out_dir.mkdir(parents=True, exist_ok=True)
            stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
            path = self.out_dir / ("%s_%s.dvzip" % (self.stem, stamp))
            path.write_bytes(assembled)
            path.with_suffix(path.suffix + ".sha256").write_text(
                "%s  %s\n" % (actual, path.name), encoding="ascii")
            self.completed.append((path, len(assembled), actual))
            return True, "END saved=%s bytes=%d sha256=%s" % (path, len(assembled), actual)
        return False, None


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM5")
    ap.add_argument("--baud", type=int, default=115200)
    ap.add_argument("--duration", type=float, default=150.0)
    ap.add_argument("--output-log")
    ap.add_argument("--capture-dir", default="logs/upload_capture")
    ap.add_argument("--stem", default="upload")
    ap.add_argument("--no-reset", action="store_true")
    ap.add_argument("--from-log", help="offline parse an existing captured text log")
    args = ap.parse_args()

    cap = Capture(Path(args.capture_dir), args.stem)
    if args.from_log:
        for line in Path(args.from_log).read_text(encoding="utf-8", errors="replace").splitlines():
            cap.feed(line)
        for err in cap.errors:
            print("capture error:", err, file=sys.stderr)
        for path, size, digest in cap.completed:
            print("saved", path, size, digest)
        return 0 if cap.completed and not cap.errors else 1
    if serial is None:
        print("pyserial is required for live capture", file=sys.stderr)
        return 2
    if not args.output_log:
        print("--output-log is required for live capture", file=sys.stderr)
        return 2
    log_path = Path(args.output_log)
    log_path.parent.mkdir(parents=True, exist_ok=True)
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
        with log_path.open("w", encoding="utf-8", newline="\n") as log:
            while time.monotonic() < deadline:
                chunk = port.read(4096)
                if not chunk:
                    continue
                pending.extend(chunk)
                while True:
                    nl = pending.find(b"\n")
                    if nl < 0:
                        break
                    text = bytes(pending[:nl]).decode("utf-8", errors="replace").rstrip("\r")
                    del pending[:nl + 1]
                    elapsed = (time.monotonic() - start) * 1000.0
                    is_marker, summary = cap.feed(text)
                    if is_marker:
                        log.write("[+%10.1f ms] [UPLOAD-CAPTURE] %s\n" % (elapsed, summary))
                    else:
                        log.write("[+%10.1f ms] %s\n" % (elapsed, text))
                    log.flush()
    for err in cap.errors:
        print("capture error:", err, file=sys.stderr)
    for path, size, digest in cap.completed:
        print("saved", path, size, digest)
    if not cap.completed:
        print("no complete verified Upload body captured", file=sys.stderr)
        return 1
    return 0 if not cap.errors else 1


if __name__ == "__main__":
    raise SystemExit(main())
