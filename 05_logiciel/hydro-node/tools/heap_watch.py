#!/usr/bin/env python3
"""Runtime heap check for a running hydro node -- read-only, over the network.

Compilation proves nothing about runtime heap. Revision 2.1 reached a 25,636 B minimum free heap
after three HTTP requests (acceptance >= 40 KiB). This tool measures the new firmware the same way,
in three phases, and reports the free heap, the boot-time minimum and the largest free block the node
publishes in GET /api/status -> system:

  1. polling   the node alone: sensor polling, control, Wi-Fi; no page open
  2. pages     repeated full page loads (/, app.js, app.css, ... and /api/status, /api/config)
  3. reconnect repeated WebSocket connections to /ws, each read for a few seconds then dropped

Every request is a GET or a read-only WebSocket (the node ignores anything sent on /ws). Nothing is
written, no output moves, no serial port is opened. Run it only against a node you are allowed to
probe, and note that the probe's own /api/status reads are part of the load it measures.

    python tools/heap_watch.py --host hydro-node.local --csv heap.csv
    python tools/heap_watch.py --host 192.168.4.1 --polling-s 300 --page-loads 30 --reconnects 30

Exit status 0 when the lowest heap_min and heap_largest_block stay at or above the thresholds, 1 when
not, 2 when the node could not be read. A pass is evidence for this run only.
"""

from __future__ import annotations

import argparse
import base64
import csv
import json
import os
import socket
import sys
import time
import urllib.request
from typing import Dict, List, Optional

# What a browser fetches on a cold load since the page became two files
# (index.html with the styles inlined, and one bundle): see tools/build_web_assets.py.
PAGE_ASSETS = ["/", "/app.bundle.js", "/favicon.svg",
               "/api/status", "/api/config", "/api/sensor"]


def get(host: str, path: str, timeout: float) -> bytes:
    with urllib.request.urlopen("http://%s%s" % (host, path), timeout=timeout) as response:
        return response.read()


def sample(host: str, timeout: float) -> Optional[Dict[str, object]]:
    try:
        doc = json.loads(get(host, "/api/status", timeout).decode("utf-8"))
    except Exception as exc:  # the node may be busy or rebooting: recorded, not hidden
        return {"error": str(exc)}
    system = doc.get("system") or {}
    node = doc.get("node") or {}
    sensors = doc.get("sensors") or {}
    return {
        "uptime_s": node.get("uptime_s"),
        "boot_id": node.get("boot_id"),
        "heap_free": system.get("heap_free"),
        "heap_min": system.get("heap_min"),
        "heap_largest_block": system.get("heap_largest_block"),
        "websocket_clients": system.get("websocket_clients"),
        "sensor_link": sensors.get("link"),
        "sample_seq": sensors.get("sample_seq"),
    }


def websocket_session(host: str, seconds: float, timeout: float) -> int:
    """Open /ws, read frames for `seconds`, then drop the connection. Returns bytes received."""
    name, _, port = host.partition(":")
    sock = socket.create_connection((name, int(port or 80)), timeout=timeout)
    key = base64.b64encode(os.urandom(16)).decode("ascii")
    sock.sendall(("GET /ws HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                  "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (host, key)).encode("ascii"))
    received = 0
    deadline = time.monotonic() + seconds
    sock.settimeout(0.5)
    try:
        while time.monotonic() < deadline:
            try:
                chunk = sock.recv(8192)
            except socket.timeout:
                continue
            if not chunk:
                break
            received += len(chunk)
    finally:
        sock.close()
    return received


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--host", required=True, help="node address, e.g. hydro-node.local or 192.168.4.1[:port]")
    parser.add_argument("--polling-s", type=float, default=120.0, help="phase 1 duration")
    parser.add_argument("--page-loads", type=int, default=20, help="phase 2 full page loads")
    parser.add_argument("--reconnects", type=int, default=20, help="phase 3 WebSocket sessions")
    parser.add_argument("--ws-seconds", type=float, default=4.0, help="read time per WebSocket session")
    parser.add_argument("--sample-every-s", type=float, default=3.0, help="spacing of /api/status probes")
    parser.add_argument("--timeout-s", type=float, default=8.0)
    parser.add_argument("--min-free-threshold", type=int, default=40960, help="acceptance for heap_min (bytes)")
    parser.add_argument("--min-block-threshold", type=int, default=16384,
                        help="acceptance for heap_largest_block (bytes); the live push skips a frame below "
                             "its size + 4 KiB")
    parser.add_argument("--csv", help="write every probe to this CSV file")
    args = parser.parse_args()

    rows: List[Dict[str, object]] = []

    def probe(phase: str, note: str = "") -> None:
        row = sample(args.host, args.timeout_s) or {}
        row.update({"t_s": round(time.monotonic() - start, 1), "phase": phase, "note": note})
        rows.append(row)
        if "error" in row:
            print("%7.1f s  %-9s  unreadable: %s" % (row["t_s"], phase, row["error"]))
        else:
            print("%7.1f s  %-9s  free %7s  min %7s  block %7s  ws %s  link %s %s" % (
                row["t_s"], phase, row["heap_free"], row["heap_min"], row["heap_largest_block"],
                row["websocket_clients"], row["sensor_link"], note))

    start = time.monotonic()
    first = sample(args.host, args.timeout_s)
    if not first or "error" in first:
        print("node not readable at http://%s/api/status: %s" % (args.host, (first or {}).get("error")))
        return 2

    # 1. The node alone.
    end = time.monotonic() + args.polling_s
    while time.monotonic() < end:
        probe("polling")
        time.sleep(args.sample_every_s)

    # 2. Full page loads, as a browser opening the interface.
    for index in range(args.page_loads):
        failures = 0
        for path in PAGE_ASSETS:
            try:
                get(args.host, path, args.timeout_s)
            except Exception:
                failures += 1
        probe("pages", "load %d%s" % (index + 1, " (%d asset failures)" % failures if failures else ""))

    # 3. Browser reconnections: a WebSocket opened, read and dropped, repeatedly.
    for index in range(args.reconnects):
        try:
            got = websocket_session(args.host, args.ws_seconds, args.timeout_s)
            note = "session %d, %d bytes" % (index + 1, got)
        except Exception as exc:
            note = "session %d failed: %s" % (index + 1, exc)
        probe("reconnect", note)

    probe("end")
    readable = [row for row in rows if "error" not in row and row.get("heap_min") is not None]
    boots = {row["boot_id"] for row in readable}
    if args.csv:
        keys = ["t_s", "phase", "note", "uptime_s", "boot_id", "heap_free", "heap_min", "heap_largest_block",
                "websocket_clients", "sensor_link", "sample_seq", "error"]
        with open(args.csv, "w", newline="", encoding="utf-8") as handle:
            writer = csv.DictWriter(handle, fieldnames=keys, extrasaction="ignore")
            writer.writeheader()
            writer.writerows(rows)
    if not readable:
        print("no readable probe")
        return 2
    lowest_min = min(int(row["heap_min"]) for row in readable)
    lowest_block = min(int(row["heap_largest_block"]) for row in readable)
    print()
    for phase in ("polling", "pages", "reconnect"):
        part = [row for row in readable if row["phase"] == phase]
        if part:
            print("%-9s free %6d..%6d  block min %6d  heap_min at end %6d" % (
                phase, min(int(r["heap_free"]) for r in part), max(int(r["heap_free"]) for r in part),
                min(int(r["heap_largest_block"]) for r in part), int(part[-1]["heap_min"])))
    print("lowest heap_min %d B (threshold %d), lowest largest block %d B (threshold %d)%s" % (
        lowest_min, args.min_free_threshold, lowest_block, args.min_block_threshold,
        "; THE NODE REBOOTED DURING THE RUN" if len(boots) > 1 else ""))
    ok = lowest_min >= args.min_free_threshold and lowest_block >= args.min_block_threshold and len(boots) == 1
    print("PASS for this run" if ok else "FAIL for this run")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
