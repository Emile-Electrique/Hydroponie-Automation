"""Storage logic of the LocalT hydroponics live-only development harness.

DEVELOPMENT AND COMPATIBILITY HARNESS, NOT THE PRODUCTION PC COLLECTOR. It shows the small
behaviour a collector needs for the live_only delivery profile of localt.hydroponics.v1:

1. subscribe to localt/v1/nodes/+/records with a clean, non-persistent session at QoS 0;
2. validate the envelope identity (node_id, boot_id, record_seq) and that it matches the topic;
3. store the original bytes and, for a fully valid record, its typed rows in one transaction,
   deduplicating on that identity;
4. publish nothing back to the node: the profile has no application ACK and no history request;
5. announce readiness on localt/v1/collector/status while the database accepts writes
   (CollectorHeartbeat).

A record that was not received while the collector, broker or database was unavailable is an
expected coverage gap: nothing asks the node for it and nothing synthesizes it.
"""

from __future__ import annotations

import json
import sqlite3
import threading
import time
from collections import OrderedDict
from dataclasses import dataclass
from decimal import Decimal
from pathlib import Path
from typing import Any, Callable, Dict, Iterable, List, Optional, Sequence, Set, Tuple

from localt_hydro import normalize as ln
from localt_hydro import parser as lp

OUTCOME_INSERTED = "inserted"
OUTCOME_DUPLICATE = "identical_duplicate"
OUTCOME_CONFLICT = "conflict"
UNPARSED_POLICIES = ("archive", "discard")
POSTGRES_SQL = Path(__file__).resolve().parent.parent / "sql" / "localt_hydroponics_postgres.sql"

Rows = List[Tuple[str, "OrderedDict[str, Any]"]]


@dataclass(frozen=True)
class Decision:
    """What the collector did with one /records message. Nothing is ever sent back to the node."""

    # inserted | identical_duplicate | conflict | rejected | wrong_topic | topic_node_mismatch | discarded_unparsed
    outcome: str
    key: Optional[lp.RecordKey]
    parse_error: Optional[str] = None
    detail: str = ""
    bottle_rows: int = 0  # bottle states stored with this record (unchanged states are not repeated)
    envelope: Optional[lp.Envelope] = None
    record: Optional[lp.Record] = None


# ---------------------------------------------------------------------------
# Typed rows (store-neutral Python values)
# ---------------------------------------------------------------------------
def _json_default(value: Any) -> Any:
    if isinstance(value, Decimal):
        return float(value)  # 3-decimal fixed-point values round-trip exactly through repr
    raise TypeError("not JSON serializable: %r" % (value,))


def to_json(value: Any) -> str:
    return json.dumps(value, default=_json_default, separators=(",", ":"), ensure_ascii=False)


def typed_rows(record: lp.Record, bottles: Optional[Sequence[ln.BottleRow]] = None) -> Rows:
    """(table, column -> value) rows for a validated record.

    bottles: the bottle states to store with a sample (default: all four slots of the record).
    """
    key = record.key
    base = [("node_id", key.node_id), ("boot_id", key.boot_id), ("record_seq", key.record_seq)]
    rows: Rows = []
    if record.is_sample:
        for m in ln.measurement_rows(record):
            rows.append(("hydro_measurement", OrderedDict(base + [
                ("measurement_source", m.measurement_source),
                ("sensor_instance", m.sensor_instance), ("measurement_key", m.measurement_key), ("unit", m.unit),
                ("value", m.value), ("valid", m.valid), ("quality", m.quality), ("reason", m.reason),
                ("observation_mono_us", m.observation_mono_us), ("age_ms", m.age_ms),
                ("sample_sequence", m.sample_sequence), ("decoded_value", m.decoded_value),
                ("raw_register", m.raw_register), ("control_value", m.control_value), ("gate", m.gate),
                ("us_cm", m.us_cm), ("compensation", m.compensation), ("electrode_profile", m.electrode_profile),
                ("link_state", m.link_state), ("measurement_state", m.measurement_state),
                ("calibration_id", m.calibration_id), ("calibration_revision", m.calibration_revision),
                ("basis", m.basis), ("uncompensated_ms_cm", m.uncompensated_ms_cm), ("ec25_ms_cm", m.ec25_ms_cm),
                ("assumed_temperature_c", m.assumed_temperature_c), ("filtered_value", m.filtered_value),
                ("raw_adc", m.raw_adc), ("adc_mv", m.adc_mv), ("loop_current_ma", m.loop_current_ma),
                ("record_mono_start_us", m.record_mono_start_us), ("record_utc_ms", m.record_utc_ms),
                ("observation_utc_ms", m.observation_utc_ms), ("time_quality", m.time_quality),
                ("config_revision", m.config_revision), ("firmware_version", m.firmware_version),
                ("simulated", m.simulated),
            ])))
        s = ln.sample_state_row(record)
        rows.append(("hydro_sample_state", OrderedDict(base + [
            ("mono_start_us", s.mono_start_us), ("mono_end_us", s.mono_end_us), ("utc_ms", s.utc_ms),
            ("time_quality", s.time_quality), ("publication_period_ms", s.publication_period_ms),
            ("batch_id", s.batch_id), ("mode", s.mode), ("phase", s.phase), ("action_state", s.action_state),
            ("hold_reason", s.hold_reason), ("inhibitions", list(s.inhibitions)), ("alarms", list(s.alarms)),
            ("sample_valid", s.sample_valid), ("errors", list(s.errors)), ("active_action_id", s.active_action_id),
            ("volume_l", s.volume_l), ("volume_basis", s.volume_basis),
            ("volume_confirmation_expired", s.volume_confirmation_expired),
            ("outputs_commanded", s.outputs_commanded), ("circulation_reason", s.circulation_reason),
            ("output_owner", s.output_owner), ("output_generation", s.output_generation),
            ("schedules_suspended", s.schedules_suspended),
            ("ec_loop_enabled", s.ec_loop_enabled),
            ("ph_loop_enabled", s.ph_loop_enabled),
            ("inventory_revision", s.inventory_revision), ("targets", s.targets),
            ("config_revision", s.config_revision),
        ])))
        for b in (ln.bottle_rows(record) if bottles is None else bottles):
            rows.append(("hydro_bottle_state", OrderedDict(base + [
                ("bottle_id", b.bottle_id), ("label", b.label), ("pump", b.pump), ("role", b.role),
                ("capacity_ml", b.capacity_ml), ("remaining_ml", b.remaining_ml),
                ("saved_remaining_ml", b.saved_remaining_ml), ("basis", b.basis), ("uncertain", b.uncertain),
                ("uncertainty", list(b.uncertainty)), ("low_ml", b.low_ml), ("low", b.low), ("empty", b.empty),
                ("running", b.running), ("bottle_revision", b.bottle_revision),
                ("inventory_revision", b.inventory_revision), ("updated_utc_ms", b.updated_utc_ms),
                ("record_mono_start_us", b.record_mono_start_us), ("record_utc_ms", b.record_utc_ms),
                ("time_quality", b.time_quality), ("estimate_basis", b.estimate_basis),
            ])))
    else:
        e = ln.event_row(record)
        rows.append(("hydro_event", OrderedDict(base + [
            ("kind", e.kind), ("category", e.category), ("mono_us", e.mono_us), ("utc_ms", e.utc_ms),
            ("time_quality", e.time_quality), ("batch_id", e.batch_id), ("mode", e.mode), ("phase", e.phase),
            ("prior_phase", e.prior_phase), ("hold_reason", e.hold_reason), ("action_id", e.action_id),
            ("request_id", e.request_id), ("config_revision", e.config_revision), ("body", e.body),
        ])))
    return rows


class BottleChanges:
    """Last stored state of each (node_id, bottle): unchanged bottle states are not stored again.

    In memory only. After a collector restart the first sample stores the present state of every
    bottle again, which is what a newly started collection period should begin with.
    """

    def __init__(self) -> None:
        self._last: Dict[Tuple[str, str], Tuple[Any, ...]] = {}

    def changed(self, row: ln.BottleRow) -> bool:
        return self._last.get((row.node_id, row.bottle_id)) != row.state_key()

    def remember(self, rows: Iterable[ln.BottleRow]) -> None:
        for row in rows:
            self._last[(row.node_id, row.bottle_id)] = row.state_key()


def _error_text(error: Optional[lp.RecordError]) -> Optional[str]:
    return None if error is None else str(error)


# ---------------------------------------------------------------------------
# Stores
# ---------------------------------------------------------------------------
class RecordStore:
    def commit(self, envelope: lp.Envelope, parse_error: Optional[lp.RecordError], rows: Optional[Rows],
               received_ms: Optional[int] = None) -> str:
        """Store in one transaction; return an OUTCOME_* only after the transaction committed.

        rows is None for a record that failed profile validation (archived raw, visibly unparsed).
        """
        raise NotImplementedError

    def healthy(self) -> bool:
        """True while the database accepts writes: the condition for a "ready" heartbeat."""
        raise NotImplementedError

    def contains(self, key: lp.RecordKey) -> Optional[str]:
        """parse_status of a stored identity ("parsed" or "unparsed"), or None."""
        raise NotImplementedError

    def close(self) -> None:
        pass


SQLITE_SCHEMA = """
CREATE TABLE IF NOT EXISTS localt_record (
    node_id           TEXT    NOT NULL,
    boot_id           TEXT    NOT NULL,
    record_seq        TEXT    NOT NULL,  -- exact unsigned 64-bit decimal
    payload_schema    TEXT,
    kind              TEXT    NOT NULL,
    payload           BLOB    NOT NULL,  -- original bytes, never rewritten
    payload_sha256    TEXT    NOT NULL,
    parse_status      TEXT    NOT NULL CHECK (parse_status IN ('parsed', 'unparsed')),
    parse_error       TEXT,
    first_received_ms INTEGER NOT NULL,
    last_received_ms  INTEGER NOT NULL,
    receive_count     INTEGER NOT NULL DEFAULT 1,
    PRIMARY KEY (node_id, boot_id, record_seq)
);
CREATE TABLE IF NOT EXISTS localt_record_conflict (
    id               INTEGER PRIMARY KEY AUTOINCREMENT,
    node_id          TEXT    NOT NULL,
    boot_id          TEXT    NOT NULL,
    record_seq       TEXT    NOT NULL,
    stored_sha256    TEXT    NOT NULL,
    received_sha256  TEXT    NOT NULL,
    received_payload BLOB    NOT NULL,
    received_ms      INTEGER NOT NULL
);
CREATE TABLE IF NOT EXISTS hydro_measurement (
    node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
    measurement_source TEXT,
    sensor_instance TEXT NOT NULL, measurement_key TEXT NOT NULL, unit TEXT NOT NULL,
    value TEXT, valid INTEGER NOT NULL, quality TEXT NOT NULL, reason TEXT,
    observation_mono_us TEXT, age_ms INTEGER,
    sample_sequence TEXT, decoded_value TEXT, raw_register INTEGER, control_value TEXT, gate TEXT,
    us_cm TEXT, compensation TEXT, electrode_profile TEXT, link_state TEXT, measurement_state TEXT,
    calibration_id TEXT, calibration_revision INTEGER,
    basis TEXT, uncompensated_ms_cm TEXT, ec25_ms_cm TEXT, assumed_temperature_c TEXT, filtered_value TEXT,
    raw_adc INTEGER, adc_mv INTEGER, loop_current_ma TEXT,
    record_mono_start_us TEXT NOT NULL, record_utc_ms INTEGER, observation_utc_ms INTEGER,
    time_quality TEXT NOT NULL, config_revision INTEGER, firmware_version TEXT NOT NULL, simulated INTEGER NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq, sensor_instance)
);
CREATE TABLE IF NOT EXISTS hydro_sample_state (
    node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
    mono_start_us TEXT NOT NULL, mono_end_us TEXT NOT NULL, utc_ms INTEGER, time_quality TEXT NOT NULL,
    publication_period_ms INTEGER,
    batch_id TEXT, mode TEXT NOT NULL, phase TEXT NOT NULL, action_state TEXT NOT NULL, hold_reason TEXT,
    inhibitions TEXT NOT NULL, alarms TEXT NOT NULL, sample_valid INTEGER NOT NULL, errors TEXT NOT NULL,
    active_action_id TEXT, volume_l TEXT, volume_basis TEXT, volume_confirmation_expired INTEGER,
    outputs_commanded TEXT NOT NULL, circulation_reason TEXT NOT NULL,
    output_owner TEXT, output_generation INTEGER, schedules_suspended INTEGER,
    ec_loop_enabled INTEGER, ph_loop_enabled INTEGER, inventory_revision INTEGER,
    targets TEXT, config_revision INTEGER,
    PRIMARY KEY (node_id, boot_id, record_seq)
);
CREATE TABLE IF NOT EXISTS hydro_bottle_state (
    node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
    bottle_id TEXT NOT NULL, label TEXT, pump TEXT, role TEXT,
    capacity_ml TEXT, remaining_ml TEXT, saved_remaining_ml TEXT,  -- NULL when unknown, never zero
    basis TEXT NOT NULL, uncertain INTEGER NOT NULL, uncertainty TEXT NOT NULL,
    low_ml TEXT, low INTEGER NOT NULL, empty INTEGER NOT NULL, running TEXT,
    bottle_revision INTEGER NOT NULL, inventory_revision INTEGER NOT NULL, updated_utc_ms INTEGER,
    record_mono_start_us TEXT NOT NULL, record_utc_ms INTEGER, time_quality TEXT NOT NULL,
    estimate_basis TEXT NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq, bottle_id),
    CHECK (basis <> 'unknown' OR (remaining_ml IS NULL AND saved_remaining_ml IS NULL))
);
CREATE TABLE IF NOT EXISTS hydro_event (
    node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
    kind TEXT NOT NULL, category TEXT NOT NULL, mono_us TEXT NOT NULL, utc_ms INTEGER, time_quality TEXT NOT NULL,
    batch_id TEXT, mode TEXT, phase TEXT, prior_phase TEXT, hold_reason TEXT,
    action_id TEXT, request_id TEXT, config_revision INTEGER, body TEXT NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq)
);
"""

# Columns added since the first harness release, for SQLite files created by it. Tables that the
# live profile no longer writes (localt_time_anchor) are left untouched with their rows.
_SQLITE_ADDED_COLUMNS = OrderedDict([
    # Revision 7: the PHEC instrument. Rows written earlier keep their analog columns and get NULL
    # here; measurement_source NULL on such a row means analog_adc_v1.
    ("hydro_measurement", [("uncompensated_ms_cm", "TEXT"), ("measurement_source", "TEXT"),
                           ("sample_sequence", "TEXT"), ("decoded_value", "TEXT"), ("raw_register", "INTEGER"),
                           ("control_value", "TEXT"), ("gate", "TEXT"), ("us_cm", "TEXT"),
                           ("compensation", "TEXT"), ("electrode_profile", "TEXT"), ("link_state", "TEXT"),
                           ("measurement_state", "TEXT")]),
    ("hydro_sample_state", [("publication_period_ms", "INTEGER"), ("output_owner", "TEXT"),
                            ("output_generation", "INTEGER"), ("schedules_suspended", "INTEGER"),
                            ("ec_loop_enabled", "INTEGER"), ("ph_loop_enabled", "INTEGER"),
                            ("inventory_revision", "INTEGER")]),
])

# SQLite integers are signed 64-bit: unsigned 64-bit columns are stored as exact decimal text.
_SQLITE_U64_COLUMNS = frozenset([
    "record_seq", "observation_mono_us", "record_mono_start_us", "mono_start_us", "mono_end_us", "mono_us",
    "active_action_id", "action_id", "sample_sequence",
])


def _sqlite_value(column: str, value: Any) -> Any:
    if value is None:
        return None
    if isinstance(value, bool):
        return int(value)
    if isinstance(value, Decimal):
        return str(value)
    if isinstance(value, int) and column in _SQLITE_U64_COLUMNS:
        return str(value)
    if isinstance(value, (list, tuple, dict)):
        return to_json(value)
    return value


class SqliteStore(RecordStore):
    """Single-file store for offline tests and quick bench runs (WAL, synchronous=FULL)."""

    def __init__(self, path: str) -> None:
        self._conn = sqlite3.connect(path, isolation_level=None, check_same_thread=False)
        self._lock = threading.Lock()
        self._conn.execute("PRAGMA journal_mode=WAL")
        self._conn.execute("PRAGMA synchronous=FULL")
        self._conn.executescript(SQLITE_SCHEMA)
        for table, columns in _SQLITE_ADDED_COLUMNS.items():
            existing = {row[1] for row in self._conn.execute("PRAGMA table_info(%s)" % table)}
            for name, sql_type in columns:
                if name not in existing:
                    self._conn.execute("ALTER TABLE %s ADD COLUMN %s %s" % (table, name, sql_type))

    def close(self) -> None:
        self._conn.close()

    def healthy(self) -> bool:
        try:
            with self._lock:
                self._conn.execute("BEGIN IMMEDIATE")  # takes the write lock without writing
                self._conn.execute("ROLLBACK")
            return True
        except sqlite3.Error:
            return False

    def contains(self, key: lp.RecordKey) -> Optional[str]:
        with self._lock:
            row = self._conn.execute(
                "SELECT parse_status FROM localt_record WHERE node_id = ? AND boot_id = ? AND record_seq = ?",
                (key.node_id, key.boot_id, str(key.record_seq))).fetchone()
        return row[0] if row is not None else None

    def commit(self, envelope, parse_error, rows, received_ms=None):
        now = int(time.time() * 1000) if received_ms is None else received_ms
        key = envelope.key
        ident = (key.node_id, key.boot_id, str(key.record_seq))
        with self._lock:
            cursor = self._conn.cursor()
            cursor.execute("BEGIN IMMEDIATE")
            try:
                row = cursor.execute(
                    "SELECT payload_sha256 FROM localt_record WHERE node_id = ? AND boot_id = ? AND record_seq = ?",
                    ident).fetchone()
                if row is None:
                    cursor.execute(
                        "INSERT INTO localt_record (node_id, boot_id, record_seq, payload_schema, kind, payload, "
                        "payload_sha256, parse_status, parse_error, first_received_ms, last_received_ms) "
                        "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?)",
                        ident + (envelope.payload_schema, envelope.kind, envelope.payload, envelope.sha256,
                                 "parsed" if rows is not None else "unparsed", _error_text(parse_error), now, now))
                    for table, columns in rows or ():
                        cursor.execute(
                            "INSERT INTO %s (%s) VALUES (%s)" % (table, ", ".join(columns),
                                                                  ", ".join("?" for _ in columns)),
                            tuple(_sqlite_value(name, value) for name, value in columns.items()))
                    outcome = OUTCOME_INSERTED
                elif row[0] == envelope.sha256:
                    cursor.execute(
                        "UPDATE localt_record SET last_received_ms = ?, receive_count = receive_count + 1 "
                        "WHERE node_id = ? AND boot_id = ? AND record_seq = ?", (now,) + ident)
                    outcome = OUTCOME_DUPLICATE
                else:
                    cursor.execute(
                        "INSERT INTO localt_record_conflict (node_id, boot_id, record_seq, stored_sha256, "
                        "received_sha256, received_payload, received_ms) VALUES (?, ?, ?, ?, ?, ?, ?)",
                        ident + (row[0], envelope.sha256, envelope.payload, now))
                    outcome = OUTCOME_CONFLICT
                cursor.execute("COMMIT")
            except BaseException:
                cursor.execute("ROLLBACK")
                raise
        return outcome


class PostgresStore(RecordStore):
    """PostgreSQL store (psycopg 3). Creates or extends the tables of sql/localt_hydroponics_postgres.sql.

    Written against the psycopg 3 API; not executed in the firmware repository's test run, because
    neither PostgreSQL nor psycopg was installed there.
    """

    def __init__(self, dsn: str, schema_sql: Path = POSTGRES_SQL) -> None:
        try:
            import psycopg
            from psycopg.types.json import Jsonb
        except ImportError as exc:  # pragma: no cover - depends on the environment
            raise RuntimeError("PostgreSQL needs psycopg 3: python -m pip install \"psycopg[binary]>=3.1\"") from exc
        self._jsonb = Jsonb
        self._conn = psycopg.connect(dsn, autocommit=True)
        self._lock = threading.Lock()
        self._conn.execute(schema_sql.read_text(encoding="utf-8"))

    def close(self) -> None:
        self._conn.close()

    def healthy(self) -> bool:
        try:
            with self._lock:
                row = self._conn.execute(
                    "SELECT NOT pg_is_in_recovery() AND current_setting('transaction_read_only') = 'off'").fetchone()
            return bool(row and row[0])
        except Exception:  # any driver or connection error means "not ready"
            return False

    def contains(self, key: lp.RecordKey) -> Optional[str]:
        with self._lock:
            row = self._conn.execute(
                "SELECT parse_status FROM localt_record WHERE node_id = %s AND boot_id = %s AND record_seq = %s",
                (key.node_id, key.boot_id, key.record_seq)).fetchone()
        return row[0] if row is not None else None

    def _value(self, value: Any) -> Any:
        if isinstance(value, dict):
            return self._jsonb(value, dumps=to_json)
        if isinstance(value, tuple):
            return list(value)
        return value

    def commit(self, envelope, parse_error, rows, received_ms=None):
        key = envelope.key
        ident = (key.node_id, key.boot_id, key.record_seq)
        digest = bytes.fromhex(envelope.sha256)
        with self._lock:
            with self._conn.transaction():  # COMMIT happens when this block exits normally
                cursor = self._conn.cursor()
                cursor.execute(
                    "INSERT INTO localt_record (node_id, boot_id, record_seq, payload_schema, kind, payload, "
                    "payload_sha256, parse_status, parse_error) VALUES (%s, %s, %s, %s, %s, %s, %s, %s, %s) "
                    "ON CONFLICT (node_id, boot_id, record_seq) DO NOTHING RETURNING 1",
                    ident + (envelope.payload_schema, envelope.kind, envelope.payload, digest,
                             "parsed" if rows is not None else "unparsed", _error_text(parse_error)))
                if cursor.fetchone() is not None:
                    for table, columns in rows or ():
                        cursor.execute(
                            "INSERT INTO %s (%s) VALUES (%s)" % (table, ", ".join(columns),
                                                                  ", ".join("%s" for _ in columns)),
                            tuple(self._value(value) for value in columns.values()))
                    outcome = OUTCOME_INSERTED
                else:
                    cursor.execute(
                        "SELECT payload_sha256 FROM localt_record WHERE node_id = %s AND boot_id = %s "
                        "AND record_seq = %s FOR UPDATE", ident)
                    stored = bytes(cursor.fetchone()[0])
                    if stored == digest:
                        cursor.execute(
                            "UPDATE localt_record SET last_received_at = now(), receive_count = receive_count + 1 "
                            "WHERE node_id = %s AND boot_id = %s AND record_seq = %s", ident)
                        outcome = OUTCOME_DUPLICATE
                    else:
                        cursor.execute(
                            "INSERT INTO localt_record_conflict (node_id, boot_id, record_seq, stored_sha256, "
                            "received_sha256, received_payload) VALUES (%s, %s, %s, %s, %s, %s)",
                            ident + (stored, digest, envelope.payload))
                        outcome = OUTCOME_CONFLICT
        return outcome


def open_store(url: str) -> RecordStore:
    if url.startswith("sqlite:///"):
        return SqliteStore(url[len("sqlite:///"):])
    if url.startswith(("postgresql://", "postgres://")):
        return PostgresStore(url)
    raise ValueError("database URL must start with sqlite:/// or postgresql://")


# ---------------------------------------------------------------------------
# Collector
# ---------------------------------------------------------------------------
class Collector:
    """Stores fresh /records messages. It has no way to publish: nothing goes back to the node."""

    def __init__(self, store: RecordStore, unparsed: str = "archive", registry: Optional[lp.Registry] = None,
                 bottles: Optional[BottleChanges] = None) -> None:
        if unparsed not in UNPARSED_POLICIES:
            raise ValueError("unparsed policy must be one of %s" % (UNPARSED_POLICIES,))
        self.store = store
        self.unparsed = unparsed
        self.registry = registry or lp.default_registry()
        self.bottles = bottles if bottles is not None else BottleChanges()

    def handle(self, topic: str, payload: bytes, received_ms: Optional[int] = None) -> Decision:
        topic_node = lp.records_topic_node(topic)
        if topic_node is None:
            return Decision("wrong_topic", None)
        try:
            envelope = lp.parse_envelope(payload, self.registry)
        except lp.RecordError as exc:
            return Decision("rejected", None, exc.code, str(exc))
        if envelope.key.node_id != topic_node:
            return Decision("topic_node_mismatch", envelope.key, None,
                            "record of %s published on the topic of %s" % (envelope.key.node_id, topic_node),
                            envelope=envelope)
        record: Optional[lp.Record] = None
        error: Optional[lp.RecordError] = None
        try:
            record = lp.parse_record(payload, self.registry)
        except lp.RecordError as exc:
            error = exc
        if error is not None and self.unparsed == "discard":
            return Decision("discarded_unparsed", envelope.key, error.code, str(error), envelope=envelope)

        bottles: List[ln.BottleRow] = []
        rows: Optional[Rows] = None
        if record is not None:
            if record.is_sample:
                bottles = [row for row in ln.bottle_rows(record) if self.bottles.changed(row)]
            rows = typed_rows(record, bottles)
        outcome = self.store.commit(envelope, error, rows, received_ms)  # returns after COMMIT
        stored_bottles = 0
        if outcome == OUTCOME_INSERTED:
            self.bottles.remember(bottles)
            stored_bottles = len(bottles)
        detail = str(error) if error is not None else ""
        if outcome == OUTCOME_CONFLICT:
            detail = "different bytes under a stored identity"
        return Decision(outcome, envelope.key, error.code if error is not None else None, detail, stored_bottles,
                        envelope, record)


# ---------------------------------------------------------------------------
# Readiness heartbeat
# ---------------------------------------------------------------------------
class CollectorHeartbeat:
    """Heartbeat payloads for localt/v1/collector/status (QoS 0, not retained), with increasing seq.

    "ready" only while the collector is subscribed and its database accepts writes; nodes show
    "no recent heartbeat" 15 s after the last one. Diagnostic only: no node waits for it before
    controlling, and it never asks a node for anything.
    """

    def __init__(self, collector_id: str, period_ms: int = 5000) -> None:
        lp.build_collector_status(collector_id, "ready", 0, period_ms)  # validates the id and the period
        self.collector_id = collector_id
        self.period_ms = period_ms
        self.seq = 0

    def next(self, database_ready: bool, stopping: bool = False, force_not_ready: bool = False) -> bytes:
        self.seq += 1
        if stopping:
            status = "stopping"
        elif database_ready and not force_not_ready:
            status = "ready"
        else:
            status = "not_ready"
        return lp.build_collector_status(self.collector_id, status, self.seq, self.period_ms, database_ready)


# ---------------------------------------------------------------------------
# Live contract observer
# ---------------------------------------------------------------------------
class LiveWatch:
    """Checks what nodes transmit against the live_only contract.

    Findings (contract violations):
      identity_reused_with_different_bytes  same (node_id, boot_id, record_seq), different bytes
      record_seq_regression                 an older record of the current boot after a newer one
      record_from_previous_boot             a record of an earlier boot after a newer boot began
      burst                                 more than burst_limit records of one node within 1 s,
                                            as a backlog flush or a replay would produce
      late_sample                           a sample whose valid UTC is older than late_sample_ms
                                            when received: an old snapshot published as current
    Observations (expected under live_only): identical_duplicate, sequence_gap, new_boot.
    """

    def __init__(self, clock: Callable[[], float] = time.monotonic, wall_ms: Optional[Callable[[], int]] = None,
                 burst_limit: int = 20, late_sample_ms: int = 60000, remember: int = 4096) -> None:
        self._clock = clock
        self._wall_ms = wall_ms if wall_ms is not None else (lambda: int(time.time() * 1000))
        self.burst_limit = burst_limit
        self.late_sample_ms = late_sample_ms
        self._remember = remember
        self._recent: "OrderedDict[lp.RecordKey, str]" = OrderedDict()
        self._last: Dict[str, lp.RecordKey] = {}
        self._boots: Dict[str, Set[str]] = {}
        self._arrivals: Dict[str, List[float]] = {}
        self._burst_quiet_until: Dict[str, float] = {}
        self.findings: List[Dict[str, Any]] = []

    def on_record(self, envelope: lp.Envelope, record: Optional[lp.Record] = None) -> List[Dict[str, Any]]:
        now = self._clock()
        key = envelope.key
        notes: List[Dict[str, Any]] = []
        known = self._recent.get(key)
        if known is not None:
            if known == envelope.sha256:
                notes.append({"observation": "identical_duplicate", "key": str(key)})
            else:
                notes.append({"finding": "identity_reused_with_different_bytes", "key": str(key)})
        else:
            last = self._last.get(key.node_id)
            boots = self._boots.setdefault(key.node_id, set())
            if last is None or last.boot_id == key.boot_id:
                if last is not None and key.record_seq <= last.record_seq:
                    notes.append({"finding": "record_seq_regression", "previous": str(last), "received": str(key)})
                else:
                    if last is not None and key.record_seq > last.record_seq + 1:
                        notes.append({"observation": "sequence_gap", "after": str(last), "received": str(key),
                                      "missing_records": key.record_seq - last.record_seq - 1})
                    self._last[key.node_id] = key
            elif key.boot_id in boots:
                notes.append({"finding": "record_from_previous_boot", "current": str(last), "received": str(key)})
            else:
                notes.append({"observation": "new_boot", "previous": str(last), "received": str(key)})
                self._last[key.node_id] = key
            boots.add(key.boot_id)

        arrivals = [at for at in self._arrivals.get(key.node_id, []) if now - at < 1.0]
        arrivals.append(now)
        self._arrivals[key.node_id] = arrivals
        if len(arrivals) > self.burst_limit and now >= self._burst_quiet_until.get(key.node_id, float("-inf")):
            notes.append({"finding": "burst", "node_id": key.node_id, "records_within_1s": len(arrivals)})
            self._burst_quiet_until[key.node_id] = now + 1.0

        if record is not None and record.is_sample:
            record_time = record.time
            if record_time["time_valid"] and record_time["utc_ms"] is not None:
                age_ms = self._wall_ms() - record_time["utc_ms"]
                if age_ms > self.late_sample_ms:
                    notes.append({"finding": "late_sample", "key": str(key), "age_ms": age_ms})

        self._recent[key] = envelope.sha256
        self._recent.move_to_end(key)
        while len(self._recent) > self._remember:
            self._recent.popitem(last=False)
        self.findings.extend(note for note in notes if "finding" in note)
        return notes
