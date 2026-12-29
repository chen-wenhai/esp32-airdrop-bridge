#!/usr/bin/env python3
"""Summarize Sender pure-Upload timing from serial logs.

The firmware emits one SENDER-UPLOAD-BEGIN log when /Upload starts (after BLE,
mDNS discovery, TCP/TLS and the iPhone accept wait), one SENDER-UPLOAD-SENT log
when the last original file byte has been handed to the streaming chunk/dvzip
writer, and SENDER-RESULT when the session ends. This script reports:
  * send_rate = original file bytes / (SENT - BEGIN), excluding trailer, final
    HTTP chunk and the Upload response wait;
  * wall_rate = original file bytes / (RESULT - BEGIN), including trailer,
    final chunk and the Upload response wait;
  * timing for failed Upload attempts where BEGIN/RESULT exist.
"""

from __future__ import annotations

import argparse
import re
import statistics
import sys
from dataclasses import dataclass
from pathlib import Path

LINE_RE = re.compile(r"[IWE]\s*\(\s*(\d+)\)\s+airdrop_sender:\s+(.*)")
BEGIN_RE = re.compile(r"SENDER-UPLOAD-BEGIN\s+bytes=(\d+)")
SENT_RE = re.compile(r"SENDER-UPLOAD-SENT\s+bytes=(\d+)")
RESULT_RE = re.compile(r"SENDER-RESULT\s+ok=(\d+)\s+ask=(\d+)\s+upload=(\d+)(.*)")


@dataclass
class Run:
    source: str
    bytes: int
    begin_ms: int
    sent_ms: int | None
    result_ms: int
    ok: bool
    ask_status: int
    upload_status: int
    detail: str

    @property
    def wall_ms(self) -> int:
        return self.result_ms - self.begin_ms

    @property
    def sent_delta_ms(self) -> int | None:
        if self.sent_ms is None:
            return None
        return self.sent_ms - self.begin_ms

    @staticmethod
    def rate_kib(value: int, elapsed_ms: int | None) -> float | None:
        if elapsed_ms is None or elapsed_ms <= 0:
            return None
        return value / (elapsed_ms / 1000.0) / 1024.0


def collect_files(arguments: list[str]) -> list[Path]:
    files: list[Path] = []
    for argument in arguments:
        path = Path(argument)
        if path.is_dir():
            files.extend(sorted(path.glob("*.log")))
        elif path.is_file():
            files.append(path)
        else:
            print(f"warning: not a file/directory: {argument}", file=sys.stderr)
    return files


def parse_file(path: Path) -> list[Run]:
    runs: list[Run] = []
    pending: dict | None = None
    try:
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError as exc:
        print(f"warning: cannot read {path}: {exc}", file=sys.stderr)
        return runs
    for line in lines:
        match = LINE_RE.search(line)
        if match is None:
            continue
        timestamp_ms = int(match.group(1))
        message = match.group(2)
        begin = BEGIN_RE.search(message)
        if begin is not None:
            pending = {
                "bytes": int(begin.group(1)),
                "begin_ms": timestamp_ms,
                "sent_ms": None,
            }
            continue
        sent = SENT_RE.search(message)
        if sent is not None and pending is not None:
            pending["sent_ms"] = timestamp_ms
            continue
        result = RESULT_RE.search(message)
        if result is not None and pending is not None:
            runs.append(
                Run(
                    source=str(path),
                    bytes=pending["bytes"],
                    begin_ms=pending["begin_ms"],
                    sent_ms=pending["sent_ms"],
                    result_ms=timestamp_ms,
                    ok=result.group(1) == "1",
                    ask_status=int(result.group(2)),
                    upload_status=int(result.group(3)),
                    detail=result.group(4).strip(),
                )
            )
            pending = None
    return runs


def format_rate(rate: float | None) -> str:
    if rate is None:
        return "n/a"
    return f"{rate:.2f} KiB/s"


def print_summary(label: str, runs: list[Run]) -> None:
    ok_runs = [run for run in runs if run.ok]
    send_rates = [
        rate
        for run in ok_runs
        if (rate := run.rate_kib(run.bytes, run.sent_delta_ms)) is not None
    ]
    wall_rates = [
        rate
        for run in ok_runs
        if (rate := run.rate_kib(run.bytes, run.wall_ms)) is not None
    ]
    print(f"{label}: total={len(runs)} ok={len(ok_runs)} failed={len(runs) - len(ok_runs)}")
    if send_rates:
        print(
            "  payload send (BEGIN->SENT): "
            f"median={statistics.median(send_rates):.2f} KiB/s "
            f"min={min(send_rates):.2f} max={max(send_rates):.2f} n={len(send_rates)}"
        )
    else:
        print("  payload send (BEGIN->SENT): no completed SENT markers")
    if wall_rates:
        print(
            "  upload wall (BEGIN->RESULT): "
            f"median={statistics.median(wall_rates):.2f} KiB/s "
            f"min={min(wall_rates):.2f} max={max(wall_rates):.2f} n={len(wall_rates)}"
        )
    else:
        print("  upload wall (BEGIN->RESULT): no successful Uploads")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("paths", nargs="+", help="serial log files or directories")
    parser.add_argument(
        "--verbose", action="store_true", help="print one line per BEGIN..RESULT attempt"
    )
    args = parser.parse_args()
    files = collect_files(args.paths)
    if not files:
        print("no log files found", file=sys.stderr)
        return 2
    all_runs: list[Run] = []
    for path in files:
        runs = parse_file(path)
        all_runs.extend(runs)
        if runs:
            print_summary(str(path), runs)
            if args.verbose:
                for run in runs:
                    sent_delta = run.sent_delta_ms
                    sent_label = f"{sent_delta}ms" if sent_delta is not None else "n/a"
                    print(
                        f"  {run.source}: bytes={run.bytes} begin={run.begin_ms}ms "
                        f"sent_delta={sent_label} wall={run.wall_ms}ms ok={int(run.ok)} "
                        f"ask={run.ask_status} upload={run.upload_status} "
                        f"send_rate={format_rate(run.rate_kib(run.bytes, sent_delta))} "
                        f"wall_rate={format_rate(run.rate_kib(run.bytes, run.wall_ms))} "
                        f"{run.detail}"
                    )
    if len(files) > 1:
        print_summary("ALL", all_runs)
    if not all_runs:
        print(
            "no SENDER-UPLOAD-BEGIN..SENDER-RESULT attempts found "
            "(older firmware logs do not emit UPLOAD-BEGIN)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
