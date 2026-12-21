#!/usr/bin/env python3
"""Summarize M4-B TLS-TRACE evidence captured from the ESP32-S3 serial log."""

import argparse
import re
from pathlib import Path

GUARD_US = 4000
KEY_VALUE = re.compile(r"(\w+)=([^\s]+)")
RESULT = re.compile(
    r"AIRDROP-TLS-RESULT connection=(\d+) .*? port=(\d+) tls=(\d+) status=(-?\d+)"
)


def parse_events(lines):
    connections = []
    current = None
    for line in lines:
        if "TLS-TRACE-BEGIN" in line:
            if current is not None:
                connections.append(current)
            fields = dict(KEY_VALUE.findall(line.split("TLS-TRACE-BEGIN", 1)[1]))
            current = {
                "connection": fields.get("connection", "?"),
                "status": int(fields.get("status", "0")),
                "tls": fields.get("tls", "?"),
                "declared_events": int(fields.get("events", "0")),
                "dropped": int(fields.get("dropped", "0")),
                "events": [],
            }
        elif "TLS-TRACE " in line and current is not None:
            fields = dict(KEY_VALUE.findall(line.split("TLS-TRACE ", 1)[1]))
            if "kind" not in fields or "t" not in fields:
                continue
            current["events"].append(
                {
                    "kind": fields["kind"],
                    "t": int(fields["t"]),
                    "win": int(fields.get("win", "0")),
                    "winlen": int(fields.get("winlen", "0")),
                    "arg": int(fields.get("arg", "0")),
                    "src": int(fields.get("src", "0")),
                    "dst": int(fields.get("dst", "0")),
                    "flags": int(fields.get("flags", "0"), 0),
                    "seq": int(fields.get("seq", "0")),
                    "ack": int(fields.get("ack", "0")),
                    "len": int(fields.get("len", "0")),
                    "tls": int(fields.get("tls", "0"), 0),
                    "hs": int(fields.get("hs", "0"), 0),
                }
            )
        elif "TLS-TRACE-END" in line and current is not None:
            connections.append(current)
            current = None
    if current is not None:
        connections.append(current)
    return connections


def first(events, predicate):
    return next((event for event in events if predicate(event)), None)


def summarize(connection, client_port=None, verbose=False):
    all_events = connection["events"]
    # The trace ring is shared by the single listener and overlapping TCP
    # attempts. When several connections are in flight, isolate the events
    # belonging to this connection's client port (from AIRDROP-TLS-RESULT).
    if client_port is not None:
        events = [
            e
            for e in all_events
            if (e["kind"] in ("RX", "INJECT") and e["src"] == client_port)
            or (e["kind"] in ("ENQ", "TX_PRE", "TX_POST") and e["dst"] == client_port)
            or e["kind"] not in ("RX", "INJECT", "ENQ", "TX_PRE", "TX_POST")
        ]
    else:
        events = all_events
    print(
        f"connection={connection['connection']} tls={connection['tls']} "
        f"status={connection['status']} port={client_port if client_port is not None else '?'} "
        f"events={len(events)}/{connection['declared_events']} dropped={connection['dropped']}"
    )
    client_hello = first(
        events, lambda e: e["kind"] == "RX" and e["tls"] == 0x16 and e["hs"] == 0x01
    )
    if client_hello is None:
        print("  ClientHello RX: none")
    else:
        print(
            f"  ClientHello RX: t={client_hello['t']} src={client_hello['src']} "
            f"dst={client_hello['dst']} seq={client_hello['seq']} len={client_hello['len']}"
        )
        injected = first(
            events,
            lambda e: e["kind"] == "INJECT"
            and e["seq"] == client_hello["seq"]
            and e["t"] >= client_hello["t"],
        )
        if injected is not None:
            print(
                f"  ClientHello INJECT: t={injected['t']} "
                f"latency={injected['t'] - client_hello['t']}us arg={injected['arg']}"
            )
        else:
            print("  ClientHello INJECT: none")

    server_enq = first(
        events, lambda e: e["kind"] == "ENQ" and e["tls"] == 0x16 and e["hs"] == 0x02
    )
    server_pre = first(
        events, lambda e: e["kind"] == "TX_PRE" and e["tls"] == 0x16 and e["hs"] == 0x02
    )
    server_post = first(
        events, lambda e: e["kind"] == "TX_POST" and e["tls"] == 0x16 and e["hs"] == 0x02
    )
    if server_enq is None:
        print("  ServerHello ENQ: none")
    else:
        print(
            f"  ServerHello ENQ: t={server_enq['t']} seq={server_enq['seq']} "
            f"len={server_enq['len']} queue_depth={server_enq['arg']}"
        )
    if server_pre is None:
        print("  ServerHello TX_PRE: none")
    else:
        offset = server_pre["t"] - server_pre["win"]
        usable_end = server_pre["winlen"] - GUARD_US
        print(
            f"  ServerHello TX_PRE: t={server_pre['t']} win={server_pre['win']} "
            f"winlen={server_pre['winlen']} offset={offset}us "
            f"usable_end={usable_end}us inside_guarded_window={offset <= usable_end}"
        )
        if server_enq is not None:
            print(f"  ENQ -> TX_PRE: {server_pre['t'] - server_enq['t']}us")
        ready = first(
            events,
            lambda e: e["kind"] == "WIN_READY" and e["win"] == server_pre["win"],
        )
        if ready is not None:
            print(
                f"  WIN_READY: t={ready['t']} win={ready['win']} late={ready['arg']}us "
                f"TX_PRE - WIN_READY={server_pre['t'] - ready['t']}us"
            )
    if server_post is None:
        print("  ServerHello TX_POST: none")
    elif server_pre is not None:
        print(
            f"  ServerHello TX_POST: t={server_post['t']} "
            f"driver_result={server_post['arg']} "
            f"call_duration={server_post['t'] - server_pre['t']}us"
        )

    if server_pre is not None:
        window_events = [
            e
            for e in events
            if e["kind"] in ("TX_PRE", "TX_POST")
            and e["win"] == server_pre["win"]
            and (client_port is None or e["dst"] == client_port)
        ]
        print(f"  Frames in ServerHello window ({len(window_events)} TX events):")
        previous_post = None
        for event in window_events:
            gap = ""
            if event["kind"] == "TX_PRE" and previous_post is not None:
                gap = f" gap_since_prev_post={event['t'] - previous_post['t']}us"
            if event["kind"] == "TX_POST":
                previous_post = event
            print(
                f"    {event['kind']:7s} t={event['t']} offset={event['t'] - event['win']}us "
                f"src={event['src']} dst={event['dst']} flags=0x{event['flags']:02x} "
                f"seq={event['seq']} len={event['len']} tls=0x{event['tls']:02x} "
                f"hs=0x{event['hs']:02x} arg={event['arg']}{gap}"
            )

    handshake_tx = [
        e
        for e in events
        if e["kind"] == "TX_POST"
        and e["tls"] == 0x16
        and e["hs"] in (0x02, 0x0B, 0x0C, 0x0E)
        and e["len"] > 0
        and (client_port is None or e["dst"] == client_port)
    ]
    if handshake_tx:
        windows = []
        for event in handshake_tx:
            if event["win"] not in windows:
                windows.append(event["win"])
        print(f"  TLS handshake flight windows={windows} (SH window={server_pre['win'] if server_pre else '?'})")
        for event in handshake_tx:
            target_ack = (event["seq"] + event["len"]) & 0xFFFFFFFF
            ack = first(
                events,
                lambda e: e["kind"] == "RX"
                and e["flags"] & 0x10
                and e["t"] >= event["t"]
                and ((e["ack"] - target_ack) & 0xFFFFFFFF) < 0x80000000,
            )
            hs_name = {0x02: "ServerHello", 0x0B: "Certificate", 0x0C: "ServerKeyExchange",
                       0x0E: "ServerHelloDone"}.get(event["hs"], f"hs=0x{event['hs']:02x}")
            ack_text = (
                "none"
                if ack is None
                else f"latency={ack['t'] - event['t']}us flags=0x{ack['flags']:02x} ack={ack['ack']}"
            )
            print(
                f"    ACK for {hs_name} seq={event['seq']} len={event['len']} "
                f"target={target_ack}: {ack_text}"
            )

    tls_up = first(events, lambda e: e["kind"] == "TLS_UP")
    tls_end = first(events, lambda e: e["kind"] == "TLS_END")
    print(
        f"  TLS_UP={'yes t=' + str(tls_up['t']) if tls_up else 'no'} "
        f"TLS_END={'t=' + str(tls_end['t']) + ' arg=' + str(tls_end['arg']) if tls_end else 'no'}"
    )

    if verbose:
        for event in events:
            print(
                f"    t={event['t']} kind={event['kind']} win={event['win']} "
                f"winlen={event['winlen']} arg={event['arg']} src={event['src']} "
                f"dst={event['dst']} flags=0x{event['flags']:02x} seq={event['seq']} "
                f"ack={event['ack']} len={event['len']} tls=0x{event['tls']:02x} "
                f"hs=0x{event['hs']:02x}"
            )


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("log")
    parser.add_argument("--verbose", action="store_true")
    args = parser.parse_args()
    text = Path(args.log).read_text(encoding="utf-8", errors="replace").splitlines()
    result_ports = {}
    for line in text:
        match = RESULT.search(line)
        if match:
            result_ports[int(match.group(1))] = int(match.group(2))
    connections = parse_events(text)
    if not connections:
        print("no complete TLS-TRACE blocks found")
        return 1
    for index, connection in enumerate(connections):
        if index:
            print()
        try:
            connection_number = int(connection["connection"])
        except ValueError:
            connection_number = None
        summarize(connection, result_ports.get(connection_number), args.verbose)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
