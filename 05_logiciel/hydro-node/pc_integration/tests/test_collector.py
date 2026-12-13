"""Tests for the live-only development harness core (storage, heartbeat, contract watch).

Uses SQLite only, so no broker or PostgreSQL server is needed.
Run from the repository root:
    python -m unittest discover -s pc_integration/tests -v
"""

from __future__ import annotations

import os
import sqlite3
import sys
import tempfile
import unittest
from pathlib import Path

PC = Path(__file__).resolve().parent.parent
if str(PC) not in sys.path:
    sys.path.insert(0, str(PC))

from harness import collector_core as cc  # noqa: E402
from harness import run_harness  # noqa: E402
from localt_hydro import parser  # noqa: E402

FIXTURES = PC / "fixtures"
NODE = "lt-a1b2c3d4e5f6"
TOPIC = "localt/v1/nodes/%s/records" % NODE
SAMPLE = "valid/sample_ph_ec_unsynced.json"
PH_ONLY = "valid/kinds/sample_ph_loop_only.json"


def wire(name: str) -> bytes:
    return (FIXTURES / name).read_bytes().rstrip(b"\n")


def with_seq(data: bytes, old: int, new: int) -> bytes:
    anchor = b'"record_seq":"%d"' % old
    if anchor not in data:
        raise AssertionError("record_seq %d not found" % old)
    return data.replace(anchor, b'"record_seq":"%d"' % new, 1)


class LiveStorage(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.tmp.name, "harness.sqlite3")
        self.store = cc.SqliteStore(self.db)
        self.collector = cc.Collector(self.store)

    def tearDown(self):
        self.store.close()
        self.tmp.cleanup()

    def query(self, sql, *params):
        """Runs on a separate connection, which only sees committed transactions."""
        conn = sqlite3.connect(self.db)
        try:
            return conn.execute(sql, params).fetchone()[0]
        finally:
            conn.close()

    def test_record_is_committed_when_handle_returns(self):
        decision = self.collector.handle(TOPIC, wire(SAMPLE))
        self.assertEqual(decision.outcome, cc.OUTCOME_INSERTED)
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record WHERE record_seq = '42'"), 1)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement"), 5)
        self.assertEqual(self.query("SELECT value FROM hydro_measurement WHERE sensor_instance = 'phec-0/ph'"), "6.860")
        self.assertEqual(self.query("SELECT sample_sequence FROM hydro_measurement WHERE sensor_instance = 'phec-0/ec'"),
                         "118")
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement WHERE measurement_source = 'phec_modbus_rtu'"),
                         5)
        self.assertEqual(self.store.contains(decision.key), "parsed")
        self.assertIsNone(self.store.contains(parser.RecordKey(NODE, "0" * 32, 1)))

    def test_harness_subscribes_live_and_never_to_ack_or_commands(self):
        subscriptions = dict(run_harness.SUBSCRIPTIONS)
        self.assertEqual(subscriptions["localt/v1/nodes/+/records"], 0)
        self.assertEqual(subscriptions[parser.COLLECTOR_STATUS_TOPIC], 0)
        self.assertFalse([topic for topic in subscriptions if topic.endswith(("/ack", "/commands"))])
        self.assertFalse(hasattr(cc, "AckPolicy"))

    def test_identical_duplicate_is_stored_once(self):
        data = wire(SAMPLE)
        first = self.collector.handle(TOPIC, data)
        second = self.collector.handle(TOPIC, data)
        self.assertEqual((first.outcome, second.outcome), (cc.OUTCOME_INSERTED, cc.OUTCOME_DUPLICATE))
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement"), 5)
        self.assertEqual(self.query("SELECT receive_count FROM localt_record WHERE record_seq = '42'"), 2)

    def test_different_bytes_under_a_stored_identity_are_a_conflict(self):
        original = wire(SAMPLE)
        altered = original.replace(b'"build_id":"fixture"', b'"build_id":"fixture-altered"')
        self.collector.handle(TOPIC, original)
        decision = self.collector.handle(TOPIC, altered)
        self.assertEqual(decision.outcome, cc.OUTCOME_CONFLICT)
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record_conflict"), 1)
        self.assertEqual(self.query("SELECT payload FROM localt_record WHERE record_seq = '42'"), original)

    def test_record_without_identity_is_not_stored(self):
        decision = self.collector.handle(TOPIC, wire("invalid/sample_missing_boot_id.json"))
        self.assertEqual((decision.outcome, decision.parse_error), ("rejected", "missing_field"))
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record"), 0)

    def test_profile_invalid_record_is_stored_raw_and_visibly_unparsed(self):
        decision = self.collector.handle(TOPIC, wire("invalid/sample_unknown_bottle_as_zero.json"))
        self.assertEqual(decision.outcome, cc.OUTCOME_INSERTED)
        self.assertEqual(decision.parse_error, "unknown_quantity_with_value")
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record WHERE parse_status = 'unparsed'"), 1)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement"), 0)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_bottle_state"), 0)

    def test_discard_policy_stores_nothing_for_invalid_records(self):
        collector = cc.Collector(self.store, unparsed="discard")
        decision = collector.handle(TOPIC, wire("invalid/sample_zero_instead_of_null.json"))
        self.assertEqual((decision.outcome, decision.parse_error), ("discarded_unparsed", "value_without_usable_quality"))
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record"), 0)

    def test_topic_must_be_a_records_topic_of_the_same_node(self):
        decision = self.collector.handle("localt/v1/nodes/lt-000000000000/records", wire(SAMPLE))
        self.assertEqual(decision.outcome, "topic_node_mismatch")
        self.assertEqual(self.collector.handle("localt/v1/nodes/%s/health" % NODE, b"{}").outcome, "wrong_topic")
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record"), 0)

    def test_every_valid_fixture_is_stored_with_typed_rows(self):
        paths = sorted((FIXTURES / "valid").rglob("*.json"))
        samples = 0
        bottles = 0
        for path in paths:
            data = path.read_bytes().rstrip(b"\n")
            decision = self.collector.handle(TOPIC, data)
            self.assertEqual(decision.outcome, cc.OUTCOME_INSERTED, path.name)
            self.assertIsNone(decision.parse_error, path.name)
            samples += decision.record.is_sample
            bottles += decision.bottle_rows
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record WHERE parse_status = 'parsed'"), len(paths))
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement"), 5 * samples)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_sample_state"), samples)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_event"), len(paths) - samples)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_bottle_state"), bottles)
        self.assertGreater(bottles, 0)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_bottle_state WHERE basis = 'unknown' "
                                    "AND remaining_ml IS NOT NULL"), 0)

    def test_historical_analog_sample_is_stored_with_its_original_meaning(self):
        data = (FIXTURES / "legacy" / "sample_analog_adc_v1.json").read_bytes().rstrip(b"\n")
        decision = self.collector.handle(TOPIC, data)
        self.assertEqual(decision.outcome, cc.OUTCOME_INSERTED)
        self.assertIsNone(decision.parse_error)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_measurement WHERE measurement_source = 'analog_adc_v1'"), 2)
        self.assertEqual(self.query("SELECT basis FROM hydro_measurement WHERE sensor_instance = 'ec-0'"),
                         "ec25_assumed_temperature")
        self.assertEqual(self.query("SELECT raw_adc FROM hydro_measurement WHERE sensor_instance = 'ph-0'"), 1987)
        self.assertIsNone(self.query("SELECT compensation FROM hydro_measurement WHERE sensor_instance = 'ec-0'"))

    def test_unchanged_bottle_state_is_not_stored_again(self):
        data = wire(PH_ONLY)
        self.assertEqual(self.collector.handle(TOPIC, data).bottle_rows, 4)
        self.assertEqual(self.collector.handle(TOPIC, with_seq(data, 46, 146)).bottle_rows, 0)
        anchor = b'"remaining_ml":742.500'
        self.assertIn(anchor, data)
        refilled = with_seq(data, 46, 147).replace(anchor, b'"remaining_ml":700.000', 1)
        self.assertEqual(self.collector.handle(TOPIC, refilled).bottle_rows, 1)
        self.assertEqual(self.query("SELECT remaining_ml FROM hydro_bottle_state WHERE record_seq = '147'"), "700.000")
        restarted = cc.Collector(self.store)
        self.assertEqual(restarted.handle(TOPIC, with_seq(data, 46, 148)).bottle_rows, 4)
        self.assertEqual(self.query("SELECT COUNT(*) FROM hydro_bottle_state"), 9)

    def test_maximum_record_seq_round_trips_exactly(self):
        data = with_seq(wire(SAMPLE), 42, parser.U64_MAX)
        self.assertEqual(self.collector.handle(TOPIC, data).outcome, cc.OUTCOME_INSERTED)
        self.assertEqual(self.query("SELECT COUNT(*) FROM localt_record WHERE record_seq = '18446744073709551615'"), 1)

    def test_store_health_follows_the_database(self):
        self.assertTrue(self.store.healthy())
        other = cc.SqliteStore(os.path.join(self.tmp.name, "closed.sqlite3"))
        other.close()
        self.assertFalse(other.healthy())

    def test_database_from_the_earlier_harness_gains_the_new_columns(self):
        path = os.path.join(self.tmp.name, "old.sqlite3")
        conn = sqlite3.connect(path)
        conn.executescript("""
            CREATE TABLE hydro_measurement (node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
                sensor_instance TEXT NOT NULL, PRIMARY KEY (node_id, boot_id, record_seq, sensor_instance));
            CREATE TABLE hydro_sample_state (node_id TEXT NOT NULL, boot_id TEXT NOT NULL, record_seq TEXT NOT NULL,
                PRIMARY KEY (node_id, boot_id, record_seq));
            CREATE TABLE localt_time_anchor (node_id TEXT, boot_id TEXT, record_seq TEXT);
            INSERT INTO localt_time_anchor VALUES ('n', 'b', '1');
        """)
        conn.close()
        cc.SqliteStore(path).close()
        conn = sqlite3.connect(path)
        try:
            columns = {row[1] for row in conn.execute("PRAGMA table_info(hydro_sample_state)")}
            self.assertTrue({"output_owner", "publication_period_ms", "inventory_revision"} <= columns)
            measurement = {row[1] for row in conn.execute("PRAGMA table_info(hydro_measurement)")}
            self.assertIn("uncompensated_ms_cm", measurement)
            self.assertTrue({"measurement_source", "sample_sequence", "raw_register", "compensation"} <= measurement)
            self.assertEqual(conn.execute("SELECT COUNT(*) FROM localt_time_anchor").fetchone()[0], 1)
        finally:
            conn.close()


class Heartbeat(unittest.TestCase):
    def test_heartbeats_match_the_contract_fixtures(self):
        heartbeat = cc.CollectorHeartbeat("localt-pc-collector")
        heartbeat.seq = 117
        self.assertEqual(heartbeat.next(database_ready=True), wire("collector/valid/ready.json"))
        self.assertEqual(heartbeat.next(database_ready=False), wire("collector/valid/not_ready.json"))
        forced = parser.parse_collector_status(heartbeat.next(database_ready=True, force_not_ready=True))
        self.assertEqual((forced.status, forced.heartbeat_seq, forced.ready), ("not_ready", 120, False))
        stopping = parser.parse_collector_status(heartbeat.next(database_ready=True, stopping=True))
        self.assertEqual((stopping.status, stopping.ready), ("stopping", False))

    def test_invalid_collector_settings_are_refused_before_publishing(self):
        with self.assertRaises(parser.RecordError):
            cc.CollectorHeartbeat("")
        with self.assertRaises(parser.RecordError):
            cc.CollectorHeartbeat("localt-harness", period_ms=50)


class LiveWatchFindings(unittest.TestCase):
    def envelope(self, name=SAMPLE, seq=None, boot=None):
        data = wire(name)
        if seq is not None:
            data = with_seq(data, parser.parse_envelope(data).key.record_seq, seq)
        if boot is not None:
            data = data.replace(b"82ce36c025864d4baf536c939c663821", boot.encode("ascii"))
        return parser.parse_envelope(data)

    def test_gaps_and_new_boots_are_observations_not_findings(self):
        watch = cc.LiveWatch(clock=iter(range(100)).__next__)
        watch.on_record(self.envelope(seq=10))
        notes = watch.on_record(self.envelope(seq=14))
        self.assertEqual(notes[0]["observation"], "sequence_gap")
        self.assertEqual(notes[0]["missing_records"], 3)
        notes = watch.on_record(self.envelope(seq=1, boot="0123456789abcdef0123456789abcdef"))
        self.assertEqual(notes[0]["observation"], "new_boot")
        self.assertEqual(watch.findings, [])

    def test_replay_patterns_are_findings(self):
        watch = cc.LiveWatch(clock=iter(range(100)).__next__)
        watch.on_record(self.envelope(seq=10))
        watch.on_record(self.envelope(seq=11))
        watch.on_record(self.envelope(seq=9))
        watch.on_record(self.envelope(seq=1, boot="0123456789abcdef0123456789abcdef"))
        watch.on_record(self.envelope(seq=12))
        self.assertEqual([f["finding"] for f in watch.findings], ["record_seq_regression", "record_from_previous_boot"])

    def test_duplicates_and_changed_bytes(self):
        watch = cc.LiveWatch(clock=iter(range(100)).__next__)
        data = wire(SAMPLE)
        watch.on_record(parser.parse_envelope(data))
        self.assertEqual(watch.on_record(parser.parse_envelope(data))[0]["observation"], "identical_duplicate")
        watch.on_record(parser.parse_envelope(data.replace(b'"build_id":"fixture"', b'"build_id":"other"')))
        self.assertEqual([f["finding"] for f in watch.findings], ["identity_reused_with_different_bytes"])

    def test_burst_is_flagged_once_per_second(self):
        watch = cc.LiveWatch(clock=lambda: 5.0, burst_limit=20)
        for seq in range(1, 31):
            watch.on_record(self.envelope(seq=seq))
        self.assertEqual([f["finding"] for f in watch.findings], ["burst"])
        self.assertEqual(watch.findings[0]["records_within_1s"], 21)

    def test_late_sample_is_an_old_snapshot_published_as_current(self):
        data = wire("valid/sample_synced_dosing.json")
        record = parser.parse_record(data)
        utc = record.time["utc_ms"]
        fresh = cc.LiveWatch(clock=lambda: 0.0, wall_ms=lambda: utc + 3000)
        fresh.on_record(parser.parse_envelope(data), record)
        self.assertEqual(fresh.findings, [])
        late = cc.LiveWatch(clock=lambda: 0.0, wall_ms=lambda: utc + 120000)
        late.on_record(parser.parse_envelope(data), record)
        self.assertEqual([(f["finding"], f["age_ms"]) for f in late.findings], [("late_sample", 120000)])


if __name__ == "__main__":
    unittest.main()
