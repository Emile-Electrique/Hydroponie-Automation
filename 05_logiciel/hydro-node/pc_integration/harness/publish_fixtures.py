#!/usr/bin/env python3
"""Publish the serializer-generated record fixtures into a TEST broker, as a live-only node would,
and check what the collector under test stored.

Steps, each with a timeout:
  1. wait for a collector readiness heartbeat with status "ready" on localt/v1/collector/status;
  2. publish every valid record fixture once, at QoS 0, not retained, with no retry (as the node);
  3. with --db, check that each fixture identity was stored and parsed. QoS 0 gives no delivery
     confirmation, so without --db the script can only report what it published.
It never waits for an acknowledgement: the live_only profile has none.

The fixtures carry the illustrative identity lt-a1b2c3d4e5f6, not an enrolled node. Run this only
against a test broker and a test archive; it must never feed a production database. The broker
account needs write access to localt/v1/nodes/lt-a1b2c3d4e5f6/records and read access to
localt/v1/collector/status.

Requirements: Python 3.8+, paho-mqtt 2.x (psycopg 3 for a PostgreSQL --db).
"""

from __future__ import annotations

import argparse
import getpass
import os
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE.parent) not in sys.path:
    sys.path.insert(0, str(HERE.parent))

from localt_hydro import parser as lp  # noqa: E402

FIXTURES = HERE.parent / "fixtures"
NODE = "lt-a1b2c3d4e5f6"
RECORDS_TOPIC = "localt/v1/nodes/%s/records" % NODE


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description="Publish LocalT hydroponics fixtures into a test broker (live_only).")
    ap.add_argument("--broker", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=1883)
    ap.add_argument("--username")
    ap.add_argument("--ask-password", action="store_true", help="prompt for the broker password without echo")
    ap.add_argument("--password-env", default="LOCALT_HARNESS_MQTT_PASSWORD")
    ap.add_argument("--db", help="test archive written by the collector under test, for example "
                                 "sqlite:///localt_harness.sqlite3, to confirm what was stored")
    ap.add_argument("--timeout", type=float, default=15.0,
                    help="seconds to wait for a ready heartbeat and for stored records (default 15)")
    ap.add_argument("--spacing", type=float, default=0.1, help="seconds between publications (default 0.1)")
    ap.add_argument("--skip-heartbeat", action="store_true", help="publish without waiting for a ready heartbeat")
    ap.add_argument("--confirm-test-archive", action="store_true",
                    help="required: confirms the broker and collector under test are not production")
    args = ap.parse_args(argv)
    if not args.confirm_test_archive:
        print("refusing to publish fixture records without --confirm-test-archive (test systems only)",
              file=sys.stderr)
        return 2
    try:
        import paho.mqtt.client as mqtt
    except ImportError:
        print('paho-mqtt 2.x is required: python -m pip install "paho-mqtt>=2,<3"', file=sys.stderr)
        return 2

    store = None
    if args.db:
        from harness.collector_core import open_store
        store = open_store(args.db)

    paths = sorted((FIXTURES / "valid").rglob("*.json"))
    fixtures = []
    for path in paths:
        data = path.read_bytes().rstrip(b"\n")
        fixtures.append((path.relative_to(FIXTURES).as_posix(), data, lp.parse_envelope(data).key))
    already = {key for _, _, key in fixtures if store is not None and store.contains(key) is not None}

    password = getpass.getpass("broker password: ") if args.ask_password else (
        os.environ.get(args.password_env) or None)
    ready = threading.Event()
    heartbeats = []
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="localt-fixture-publish-%d" % os.getpid(),
                         clean_session=True)
    if args.username:
        client.username_pw_set(args.username, password)

    def on_message(client_, userdata, message):
        try:
            status = lp.parse_collector_status(bytes(message.payload))
        except lp.RecordError as exc:
            print("note: invalid collector heartbeat ignored: %s" % exc)
            return
        heartbeats.append(status)
        if status.ready:
            ready.set()

    client.on_connect = lambda c, u, f, rc, p: None if rc.is_failure else c.subscribe(lp.COLLECTOR_STATUS_TOPIC, qos=0)
    client.on_message = on_message
    client.connect(args.broker, args.port, keepalive=30)
    client.loop_start()
    try:
        if not args.skip_heartbeat and not ready.wait(args.timeout):
            last = heartbeats[-1] if heartbeats else None
            print("FAIL no ready collector heartbeat within %.0f s (last: %s)" % (
                args.timeout, "%s from %s" % (last.status, last.collector_id) if last else "none received"))
            return 1
        for _, data, _ in fixtures:
            client.publish(RECORDS_TOPIC, data, qos=0, retain=False).wait_for_publish(args.timeout)
            time.sleep(args.spacing)
        print("published %d fixture records at QoS 0 (no delivery confirmation at this level)" % len(fixtures))
    finally:
        client.loop_stop()
        client.disconnect()

    if store is None:
        print("no --db given: look for these identities in the collector's archive")
        return 0
    try:
        pending = [item for item in fixtures if item[2] not in already]
        deadline = time.monotonic() + args.timeout
        while pending and time.monotonic() < deadline:
            pending = [item for item in pending if store.contains(item[2]) != "parsed"]
            if pending:
                time.sleep(0.5)
        missing = {key for _, _, key in pending}
        for label, _, key in fixtures:
            if key in already:
                verdict = "SKIP already stored before this run"
            elif key in missing:
                verdict = "FAIL not stored as parsed (%s)" % (store.contains(key) or "absent")
            else:
                verdict = "PASS stored and parsed"
            print("%-58s %s" % (label, verdict))
    finally:
        store.close()
    if already:
        print("note: %d identities were already stored; use a fresh test archive for a complete check" % len(already))
    print("%d fixtures: %d stored, %d missing, %d not checked" % (
        len(fixtures), len(fixtures) - len(missing) - len(already), len(missing), len(already)))
    return 1 if missing else 0


if __name__ == "__main__":
    sys.exit(main())
