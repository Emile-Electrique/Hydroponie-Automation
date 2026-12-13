#!/usr/bin/env python3
"""Live-only MQTT development harness for LocalT hydroponics nodes (localt.hydroponics.v1).

DEVELOPMENT HARNESS, NOT THE PRODUCTION PC COLLECTOR. It subscribes with a clean session to
localt/v1/nodes/+/records at QoS 0, stores each record it receives in SQLite or PostgreSQL, and
publishes the collector readiness heartbeat on localt/v1/collector/status while the database
accepts writes. It never publishes to /ack or /commands and never asks a node for history. One
JSON line is logged per observation; a summary with any live-contract findings is printed at the
end.

Requirements: Python 3.8+, paho-mqtt 2.x; PostgreSQL additionally needs psycopg 3.

Examples (from the repository root):
  python pc_integration/harness/run_harness.py --broker 192.168.1.50 --username localt-collector --ask-password
  python pc_integration/harness/run_harness.py --heartbeat not-ready --duration 120
  python pc_integration/harness/run_harness.py --db postgresql://localt_harness@127.0.0.1/localt_harness

Where a production collector already announces readiness for the same nodes, run this harness
with --heartbeat off: two collectors reporting different readiness make the node's badge
meaningless.
"""

from __future__ import annotations

import argparse
import getpass
import json
import os
import sys
import threading
import time
from collections import Counter, OrderedDict
from pathlib import Path

HERE = Path(__file__).resolve().parent
if str(HERE.parent) not in sys.path:
    sys.path.insert(0, str(HERE.parent))

from harness.collector_core import (  # noqa: E402
    UNPARSED_POLICIES,
    Collector,
    CollectorHeartbeat,
    LiveWatch,
    open_store,
)
from localt_hydro import parser as lp  # noqa: E402

RECORDS_SUBSCRIPTION = "localt/v1/nodes/+/records"
SUBSCRIPTIONS = [
    (RECORDS_SUBSCRIPTION, 0),  # live_only: QoS 0 with a clean session, nothing queued while offline
    ("localt/v1/nodes/+/availability", 1),
    ("localt/v1/nodes/+/meta", 1),
    ("localt/v1/nodes/+/health", 0),
    (lp.COLLECTOR_STATUS_TOPIC, 0),  # only to notice another collector announcing readiness
]

HEARTBEAT_MODES = OrderedDict([
    ("ready", "announce ready while subscribed and the database accepts writes, else not_ready (default)"),
    ("not-ready", "always announce not_ready, to check the node's status badge"),
    ("off", "publish no heartbeat; the node must show no recent heartbeat after 15 s"),
])

_print_lock = threading.Lock()


def log(event: str, **fields) -> None:
    fields["event"] = event
    fields["harness_utc"] = time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())  # for reading logs only
    with _print_lock:
        print(json.dumps(fields, sort_keys=True, default=str), flush=True)


def build_arguments() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description="LocalT hydroponics live-only development harness.")
    ap.add_argument("--broker", default="127.0.0.1", help="broker host (default 127.0.0.1)")
    ap.add_argument("--port", type=int, default=1883, help="broker port (default 1883)")
    ap.add_argument("--username", help="broker account allowed to read /records and write the collector status")
    ap.add_argument("--ask-password", action="store_true", help="prompt for the broker password without echo")
    ap.add_argument("--password-env", default="LOCALT_HARNESS_MQTT_PASSWORD",
                    help="environment variable read for the broker password when --ask-password is not given")
    ap.add_argument("--db", default="sqlite:///localt_harness.sqlite3",
                    help="sqlite:///<file> or postgresql://<user>@<host>/<database>; give PostgreSQL passwords "
                         "through PGPASSWORD or a .pgpass file, never on the command line")
    ap.add_argument("--unparsed", choices=list(UNPARSED_POLICIES), default="archive",
                    help="identity-valid records that fail profile validation: store the raw bytes with a visible "
                         "parse error (default) or discard them")
    ap.add_argument("--collector-id", default="localt-harness", help="collector_id announced in the heartbeat")
    ap.add_argument("--heartbeat", choices=list(HEARTBEAT_MODES), default="ready",
                    help="; ".join("%s: %s" % item for item in HEARTBEAT_MODES.items()))
    ap.add_argument("--heartbeat-period-ms", type=int, default=5000, help="heartbeat period (default 5000)")
    ap.add_argument("--late-sample-ms", type=int, default=60000,
                    help="report a sample whose valid UTC is older than this when received (default 60000)")
    ap.add_argument("--node", action="append", default=[], help="only handle this node_id (repeatable)")
    ap.add_argument("--duration", type=float, default=0.0, help="stop after this many seconds (default: Ctrl+C)")
    ap.add_argument("--verbose", action="store_true", help="also log every /health message and heartbeat")
    return ap


def main(argv=None) -> int:
    args = build_arguments().parse_args(argv)
    try:
        import paho.mqtt.client as mqtt
    except ImportError:
        print('paho-mqtt 2.x is required: python -m pip install "paho-mqtt>=2,<3"', file=sys.stderr)
        return 2
    if not hasattr(mqtt, "CallbackAPIVersion"):
        print("paho-mqtt 2.x is required; an older 1.x release is installed", file=sys.stderr)
        return 2

    password = None
    if args.ask_password:
        password = getpass.getpass("broker password for %s: " % (args.username or "(no user)"))
    elif args.password_env:
        password = os.environ.get(args.password_env) or None

    heartbeat = CollectorHeartbeat(args.collector_id, args.heartbeat_period_ms)
    store = open_store(args.db)
    collector = Collector(store, unparsed=args.unparsed)
    watch = LiveWatch(late_sample_ms=args.late_sample_ms)
    counters = Counter()
    handling = threading.Lock()
    subscribed = threading.Event()
    stop = threading.Event()
    last_status = [None]

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="localt-harness-%d" % os.getpid(),
                         clean_session=True)
    if args.username:
        client.username_pw_set(args.username, password)

    def beat(stopping: bool = False):
        if args.heartbeat == "off" or not subscribed.is_set():
            return None
        database_ready = store.healthy()
        payload = heartbeat.next(database_ready, stopping=stopping, force_not_ready=args.heartbeat == "not-ready")
        status = lp.parse_collector_status(payload).status
        info = client.publish(lp.COLLECTOR_STATUS_TOPIC, payload, qos=0, retain=False)
        counters["heartbeat_" + status] += 1
        if status != last_status[0] or args.verbose:
            log("heartbeat", status=status, database_ready=database_ready, heartbeat_seq=heartbeat.seq, rc=info.rc)
            last_status[0] = status
        return info

    def heartbeat_loop() -> None:
        while not stop.is_set():
            beat()
            stop.wait(args.heartbeat_period_ms / 1000.0)

    def on_connect(client_, userdata, flags, reason_code, properties):
        log("broker_connect", reason=str(reason_code))
        if not reason_code.is_failure:
            client_.subscribe(SUBSCRIPTIONS)

    def on_subscribe(client_, userdata, mid, reason_codes, properties):
        codes = list(reason_codes)
        if not codes or codes[0].is_failure:
            log("subscribe_refused", topic=RECORDS_SUBSCRIPTION, reason=str(codes[0]) if codes else None)
            return
        refused = [SUBSCRIPTIONS[index][0] for index, code in enumerate(codes) if code.is_failure]
        if refused:
            log("subscribe_refused", topics=refused)
        subscribed.set()
        log("subscribed", topics=[topic for topic, _ in SUBSCRIPTIONS])

    def on_disconnect(client_, userdata, flags, reason_code, properties):
        subscribed.clear()
        log("broker_disconnect", reason=str(reason_code))

    def on_message(client_, userdata, message):
        payload = bytes(message.payload)
        if message.topic == lp.COLLECTOR_STATUS_TOPIC:
            try:
                status = lp.parse_collector_status(payload)
            except lp.RecordError as exc:
                counters["collector_status_invalid"] += 1
                log("collector_status_invalid", error=str(exc))
                return
            if status.collector_id != args.collector_id:
                counters["other_collector_heartbeat"] += 1
                log("other_collector_heartbeat", collector_id=status.collector_id, status=status.status)
            return
        parsed = lp.node_topic(message.topic)
        if parsed is None:
            return
        node, suffix = parsed
        if args.node and node not in args.node:
            return
        if suffix in lp.STATUS_MESSAGES:
            try:
                status_message = lp.parse_status(suffix, payload)
            except lp.RecordError as exc:
                counters[suffix + "_invalid"] += 1
                log(suffix + "_invalid", node=node, retained=bool(message.retain), error=str(exc))
                return
            counters[suffix] += 1
            if suffix != "health" or args.verbose:
                log(suffix, node=node, retained=bool(message.retain), boot_id=status_message.get("boot_id"),
                    state=status_message.get("state"), delivery_mode=status_message.get("delivery_mode"),
                    firmware_version=status_message.get("firmware_version"))
            return
        if suffix != "records":
            return
        with handling:
            if message.retain:
                # A live node never retains records: this is an old message kept by the broker.
                counters["ignored_retained"] += 1
                finding = {"finding": "retained_record", "topic": message.topic, "bytes": len(payload)}
                watch.findings.append(finding)
                log("watch", node=node, **finding)
                return
            decision = collector.handle(message.topic, payload, int(time.time() * 1000))
            counters[decision.outcome] += 1
            log("record", node=node, key=str(decision.key) if decision.key else None,
                kind=decision.envelope.kind if decision.envelope else None, outcome=decision.outcome,
                parse_error=decision.parse_error, bytes=len(payload), bottle_rows=decision.bottle_rows or None,
                detail=decision.detail or None)
            if decision.envelope is not None:
                for note in watch.on_record(decision.envelope, decision.record):
                    log("watch", node=node, **note)

    client.on_connect = on_connect
    client.on_subscribe = on_subscribe
    client.on_disconnect = on_disconnect
    client.on_message = on_message
    client.reconnect_delay_set(min_delay=1, max_delay=30)
    log("harness_start", broker=args.broker, port=args.port, db=args.db.split("@")[-1],
        delivery_mode=lp.DELIVERY_MODE, heartbeat=args.heartbeat, collector_id=args.collector_id,
        unparsed=args.unparsed, nodes=args.node or "all")
    try:
        client.connect(args.broker, args.port, keepalive=30)
    except OSError as exc:
        log("broker_unreachable", broker=args.broker, port=args.port, error=str(exc))
        store.close()
        return 2

    client.loop_start()
    beater = threading.Thread(target=heartbeat_loop, name="collector-heartbeat", daemon=True)
    beater.start()
    deadline = time.monotonic() + args.duration if args.duration > 0 else None
    try:
        while deadline is None or time.monotonic() < deadline:
            time.sleep(0.5)
    except KeyboardInterrupt:
        pass
    finally:
        stop.set()
        beater.join(timeout=5)
        info = beat(stopping=True)
        if info is not None:
            info.wait_for_publish(2)
        client.loop_stop()
        client.disconnect()
        store.close()
    log("summary", counters=dict(counters), findings=watch.findings, delivery_mode=lp.DELIVERY_MODE)
    return 1 if watch.findings else 0


if __name__ == "__main__":
    sys.exit(main())
