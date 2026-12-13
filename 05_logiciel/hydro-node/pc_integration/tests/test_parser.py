"""Tests for the pure-Python localt.hydroponics.v1 parser and normalizer (live_only profile).

Run from the repository root:
    python -m unittest discover -s pc_integration/tests -v
"""

from __future__ import annotations

import dataclasses
import json
import subprocess
import sys
import unittest
from decimal import Decimal
from pathlib import Path

PC = Path(__file__).resolve().parent.parent
if str(PC) not in sys.path:
    sys.path.insert(0, str(PC))

from localt_hydro import normalize, parser  # noqa: E402
from localt_hydro.parser import RecordError, RecordKey  # noqa: E402

try:
    import jsonschema
except ImportError:  # optional cross-check
    jsonschema = None

FIXTURES = PC / "fixtures"
SCHEMAS = PC / "schemas"
GENERATOR = PC.parent / "tools" / "gen_schemas.py"
NODE = "lt-a1b2c3d4e5f6"
BOOT = "82ce36c025864d4baf536c939c663821"

EXPECTED_INVALID = {
    "sample_record_seq_as_number.json": "expected_decimal_string",
    "sample_ambiguous_ec_key.json": "unexpected_field",
    "sample_wrong_payload_schema.json": "unsupported_payload_schema",
    "sample_missing_boot_id.json": "missing_field",
    "sample_zero_instead_of_null.json": "value_without_usable_quality",
    "sample_utc_without_valid_time.json": "utc_without_valid_time",
    "sample_nan_value.json": "non_finite_number",
    "sample_unknown_bottle_as_zero.json": "unknown_quantity_with_value",
    "sample_spare_output_connected.json": "unexpected_value",
    "event_manual_output_unknown_instance.json": "unknown_enum_value",
}

EXPECTED_COLLECTOR_INVALID = {
    "unknown_status.json": "unknown_enum_value",
    "wrong_kind.json": "unexpected_value",
    "period_as_string.json": "expected_integer",
}


def wire(name: str) -> bytes:
    """Fixture bytes as they travel over MQTT (the fixture files end with a newline)."""
    return (FIXTURES / name).read_bytes().rstrip(b"\n")


def record_fixtures():
    return sorted((FIXTURES / "valid").rglob("*.json"))


def mutate(name: str, old: str, new: str) -> bytes:
    text = wire(name).decode("utf-8")
    if old not in text:
        raise AssertionError("mutation anchor missing in %s: %s" % (name, old))
    return text.replace(old, new, 1).encode("utf-8")


ANALOG_SAMPLE = "legacy/sample_analog_adc_v1.json"
ANALOG_EVENT = "legacy/event_sensor_fault_analog_adc_v1.json"


def edit(name: str, change) -> bytes:
    """A fixture with one structural change, re-serialized compactly like the firmware writes it."""
    document = json.loads(wire(name).decode("utf-8"))
    change(document)
    return json.dumps(document, separators=(",", ":"), ensure_ascii=False).encode("utf-8")


def _reject_constant(token):
    raise ValueError("non-finite token " + token)


class CodeAssertions(unittest.TestCase):
    def assertCode(self, code, function, *args):
        with self.assertRaises(RecordError) as caught:
            function(*args)
        self.assertEqual(caught.exception.code, code, str(caught.exception))


class ValidFixtures(CodeAssertions):
    def test_every_valid_record_fixture_parses(self):
        paths = record_fixtures()
        self.assertGreaterEqual(len(paths), 50)
        for path in paths:
            with self.subTest(fixture=path.name):
                data = path.read_bytes().rstrip(b"\n")
                record = parser.parse_record(data)
                self.assertEqual(record.key.node_id, NODE)
                self.assertEqual(record.key.boot_id, BOOT)
                self.assertEqual(record.payload, data)
                if path.parent.name == "kinds" and not path.stem.startswith("sample"):
                    self.assertEqual(record.kind, path.stem)

    def test_every_record_kind_has_a_serializer_fixture(self):
        kinds = {parser.parse_record(p.read_bytes().rstrip(b"\n")).kind for p in record_fixtures()}
        self.assertEqual(set(parser.default_registry().kinds), kinds)

    def test_fixture_identities_are_unique(self):
        keys = [parser.parse_envelope(p.read_bytes().rstrip(b"\n")).key for p in record_fixtures()]
        self.assertEqual(len(keys), len(set(keys)))

    def test_retired_record_kinds_are_not_accepted(self):
        registry = parser.default_registry()
        retired = registry.data["reserved_event_kinds"]["kinds"]
        self.assertEqual(sorted(retired), ["boot", "data_gap", "legacy_import", "time_anchor"])
        for kind in retired:
            with self.subTest(kind=kind):
                self.assertNotIn(kind, registry.kinds)
                self.assertCode("unknown_kind", parser.parse_record,
                                mutate("valid/kinds/runtime_counter_reset.json", '"kind":"runtime_counter_reset"',
                                       '"kind":"%s"' % kind))


class InvalidFixtures(CodeAssertions):
    def test_every_invalid_fixture_has_an_expectation(self):
        self.assertEqual({p.name for p in (FIXTURES / "invalid").glob("*.json")}, set(EXPECTED_INVALID))
        self.assertEqual({p.name for p in (FIXTURES / "collector" / "invalid").glob("*.json")},
                         set(EXPECTED_COLLECTOR_INVALID))

    def test_invalid_fixtures_fail_with_the_expected_code(self):
        for name, code in sorted(EXPECTED_INVALID.items()):
            with self.subTest(fixture=name):
                self.assertCode(code, parser.parse_record, wire("invalid/" + name))
        for name, code in sorted(EXPECTED_COLLECTOR_INVALID.items()):
            with self.subTest(fixture="collector/" + name):
                self.assertCode(code, parser.parse_collector_status, wire("collector/invalid/" + name))


class ParserEdges(CodeAssertions):
    SAMPLE = "valid/sample_ph_ec_unsynced.json"

    def test_record_seq_uses_the_full_unsigned_64_bit_range(self):
        record = parser.parse_record(mutate(self.SAMPLE, '"record_seq":"42"', '"record_seq":"18446744073709551615"'))
        self.assertEqual(record.key.record_seq, parser.U64_MAX)
        self.assertCode("u64_out_of_range", parser.parse_record,
                        mutate(self.SAMPLE, '"record_seq":"42"', '"record_seq":"18446744073709551616"'))
        for bad in ('"0"', '"042"', '"-1"', '"4 2"', '"42\\n"', '""'):
            with self.subTest(record_seq=bad):
                with self.assertRaises(RecordError):
                    parser.parse_record(mutate(self.SAMPLE, '"record_seq":"42"', '"record_seq":' + bad))

    def test_duplicate_keys_and_non_finite_numbers_are_rejected(self):
        data = wire(self.SAMPLE)
        self.assertCode("duplicate_key", parser.parse_record, data[:-1] + b',"kind":"sample"}')
        for token in ("Infinity", "-Infinity", "NaN"):
            with self.subTest(token=token):
                self.assertCode("non_finite_number", parser.parse_record,
                                mutate(self.SAMPLE, '"value":6.860', '"value":' + token))

    def test_size_limits_apply_per_kind(self):
        limits = parser.default_registry().limits
        event = wire("valid/event_action_ended_completed.json")
        self.assertCode("too_large", parser.parse_record,
                        event + b" " * (limits["event_json_max_bytes"] + 1 - len(event)))
        sample = wire(self.SAMPLE)
        sample_max = limits["sample_json_max_bytes"]
        self.assertEqual(parser.parse_record(sample + b" " * (sample_max - len(sample))).kind, "sample")
        self.assertCode("too_large", parser.parse_record, sample + b" " * (sample_max + 1 - len(sample)))

    def test_encoding_and_shape_errors(self):
        cases = {b"\xff\xfe": "invalid_utf8", b"[]": "not_an_object", b"{": "invalid_json", b"": "invalid_json"}
        for payload, code in cases.items():
            with self.subTest(payload=payload):
                self.assertCode(code, parser.parse_record, payload)
        with self.assertRaises(TypeError):
            parser.parse_record(wire(self.SAMPLE).decode("utf-8"))

    def test_cross_field_rules(self):
        manual = "valid/kinds/sample_ph_loop_only.json"
        unknown = "valid/kinds/sample_inventory_unknown.json"
        cases = [
            (self.SAMPLE, '"age_ms":51', '"age_ms":10001', "stale_measurement_marked_valid"),
            (self.SAMPLE, '"reason":null,"sensor_instance":"phec-0/ph"',
             '"reason":"stale","sensor_instance":"phec-0/ph"', "valid_measurement_with_reason"),
            # An unusable quality never carries a value (an unconfirmed electrode is not a zero).
            ("valid/sample_ph_only_ec_disabled.json", '"value":null,"unit":"mS/cm"', '"value":1.23400,"unit":"mS/cm"',
             "value_without_usable_quality"),
            ("valid/sample_synced_dosing.json", '"time_valid":true,"quality":"synced"',
             '"time_valid":true,"quality":"unsynced"', "valid_time_quality"),
            (self.SAMPLE, '"mono_end_us":"120000000"', '"mono_end_us":"119000000"', "mono_order"),
            (self.SAMPLE, '"config_revision":7', '"config_revision":null', "inconsistent_sample_context"),
            # The PHEC EC is sensor-reported: it is never relabelled EC25.
            (self.SAMPLE, '"compensation":"sensor_reported_not_documented"', '"compensation":"ec25"',
             "unexpected_value"),
            # Analog-era rules still apply to analog-era records.
            (ANALOG_SAMPLE, '"basis":"ec25_assumed_temperature"', '"basis":"ec_uncompensated"',
             "temperature_without_compensation_basis"),
            (ANALOG_SAMPLE, '"quality":"ok","reason":null,"sensor_instance":"ph-0"',
             '"quality":"implausible","reason":null,"sensor_instance":"ph-0"', "value_without_ok_quality"),
            # The two profiles never mix: no analog channel in a PHEC frame, no PHEC field in an analog one.
            (self.SAMPLE, '"sensor_instance":"phec-0/ph"', '"sensor_instance":"ph-0"', "unexpected_value"),
            (ANALOG_SAMPLE, '"raw_adc":1987', '"raw_adc":1987,"gate":"ready"', "unexpected_field"),
            ("valid/kinds/config_changed.json", '"wifi_password_set":true',
             '"wifi_password":"example-not-a-real-secret"', "secret_in_record"),
            ("valid/kinds/action_started.json", '"elapsed_on_ms":null', '"elapsed_on_ms":2004', "expected_null"),
            (self.SAMPLE, '"inhibitions":["decision_interval","within_working_band"]',
             '"inhibitions":["decision_interval","decision_interval"]', "duplicate_item"),
            (self.SAMPLE, '"mode":"loops"', '"mode":"turbo"', "unknown_enum_value"),
            (self.SAMPLE, '"feedback":null', '"feedback":false', "expected_null"),
            (self.SAMPLE, '"batch_id":"b3-12"', '"batch_id":"b3 12"', "invalid_identifier"),
            (manual, '"output_generation":12', '"output_generation":null', "inconsistent_live_state"),
            (manual, '"id":"bottle-2"', '"id":"bottle-1"', "inventory_slot_order"),
            (manual, '"connected":false', '"connected":true', "unexpected_value"),
            (unknown, '"low":false', '"low":true', "low_or_empty_without_quantity"),
            (unknown, '"saved_remaining_ml":null', '"saved_remaining_ml":0.0', "unknown_quantity_with_value"),
            ("valid/kinds/manual_output_changed.json", '"measured_feedback":null', '"measured_feedback":false',
             "expected_null"),
            ("valid/kinds/manual_output_changed.json", '"actuator_instance":"pump-2"',
             '"actuator_instance":"ec-switch"', "unknown_enum_value"),
        ]
        for name, old, new, code in cases:
            with self.subTest(code=code, fixture=name):
                self.assertCode(code, parser.parse_record, mutate(name, old, new))

    def test_sensor_fault_variants(self):
        # The fault stop of a session names the link and both gates; a channel outage names its channel.
        stop = "valid/kinds/sensor_fault.json"
        record = parser.parse_record(wire(stop))
        body = record.body
        self.assertTrue(body["dosing_stopped"])
        self.assertIsNone(body["sensor_instance"])
        self.assertEqual(record.profile, parser.CURRENT_PROFILE)
        self.assertCode("missing_field", parser.parse_record,
                        edit(stop, lambda d: d["sensor_fault"].pop("ec_gate")))

        def outage(document):
            fault = document["sensor_fault"]
            for key in ("link_state", "ph_gate", "ec_gate", "interrupted_action_id"):
                fault.pop(key)
            fault.update({"sensor_instance": "phec-0/ec", "dosing_stopped": False, "unusable_for_ms": 3200})

        self.assertEqual(parser.parse_record(edit(stop, outage)).body["unusable_for_ms"], 3200)
        self.assertCode("missing_field", parser.parse_record,
                        edit(stop, lambda d: (outage(d), d["sensor_fault"].pop("unusable_for_ms"))))

    def test_historical_analog_records_keep_their_meaning(self):
        sample = parser.parse_record(wire(ANALOG_SAMPLE))
        self.assertEqual((sample.profile, sample.measurement_source), (parser.ANALOG_PROFILE, "analog_adc_v1"))
        self.assertEqual(sample.fields["acquisition"]["method"], "trimmed_mean_64_samples_drop_8_each_side")
        self.assertEqual(set(sample.fields["measurements"]), {"ph", "ec_ms_cm"})
        event = parser.parse_record(wire(ANALOG_EVENT))
        self.assertEqual((event.kind, event.profile), ("sensor_fault", parser.ANALOG_PROFILE))
        self.assertEqual(event.body["sensor_instance"], "ec-0")
        # A body that is neither shape is reported against today's contract.
        self.assertCode("missing_field", parser.parse_record,
                        edit(ANALOG_EVENT, lambda d: d["sensor_fault"].pop("quality")))
        # The frozen profile is part of the generated registry.
        frozen = parser.default_registry().data["legacy_profiles"]["analog_adc_v1"]
        self.assertEqual(frozen["discriminator"]["value"], "trimmed_mean_64_samples_drop_8_each_side")
        disabled = edit(ANALOG_SAMPLE, lambda d: d["measurements"]["ec_ms_cm"].update({
            "value": None, "valid": False, "quality": "disabled_in_configuration",
            "reason": "disabled_in_configuration", "age_ms": None, "filtered_value": None, "ec25_ms_cm": None,
            "uncompensated_ms_cm": None, "assumed_temperature_c": None, "basis": None}))
        self.assertCode("disabled_channel_with_time", parser.parse_record, disabled)


class LiveDeliveryContract(unittest.TestCase):
    def test_registry_declares_live_only_delivery_without_ack(self):
        registry = parser.default_registry()
        topics = registry.data["topics"]
        self.assertEqual(registry.data["delivery_mode"], "live_only")
        self.assertEqual((topics["records"]["qos"], topics["records"]["retained"]), (0, False))
        self.assertFalse(topics["ack"]["subscribed"])
        self.assertFalse(topics["commands"]["subscribed"])
        self.assertEqual(topics["collector_status"]["topic"], parser.COLLECTOR_STATUS_TOPIC)
        self.assertEqual((topics["collector_status"]["qos"], topics["collector_status"]["retained"]), (0, False))
        self.assertEqual(registry.delivery["collector_status_stale_ms"], 15000)
        self.assertEqual(registry.delivery["sample_max_publish_delay_ms"], 2000)
        self.assertNotIn("ack", registry.objects)
        for name in ("build_ack", "parse_ack", "ack_topic"):
            self.assertFalse(hasattr(parser, name), name)


class CollectorStatusMessages(CodeAssertions):
    def test_valid_heartbeats_and_the_node_readiness_rule(self):
        ready = parser.parse_collector_status(wire("collector/valid/ready.json"))
        self.assertEqual((ready.collector_id, ready.status, ready.heartbeat_seq, ready.heartbeat_period_ms),
                         ("localt-pc-collector", "ready", 118, 5000))
        self.assertTrue(ready.ready)
        self.assertFalse(parser.parse_collector_status(wire("collector/valid/not_ready.json")).ready)
        other_profile = mutate("collector/valid/ready.json", '["localt.hydroponics.v1"]', '["localt.as7341.v1"]')
        self.assertFalse(parser.parse_collector_status(other_profile).ready)
        minimal = (b'{"schema_version":1,"kind":"collector_status","collector_id":"c1","status":"ready",'
                   b'"detail":"extra fields are ignored"}')
        status = parser.parse_collector_status(minimal)
        self.assertTrue(status.ready and status.database_ready)
        self.assertIsNone(status.heartbeat_period_ms)
        self.assertIsNone(status.accepted_payload_schemas)

    def test_build_collector_status_reproduces_the_fixture_bytes(self):
        self.assertEqual(parser.build_collector_status("localt-pc-collector", "ready", 118),
                         wire("collector/valid/ready.json"))
        self.assertEqual(parser.build_collector_status("localt-pc-collector", "not_ready", 119, database_ready=False),
                         wire("collector/valid/not_ready.json"))
        self.assertEqual(parser.COLLECTOR_STATUS_TOPIC, "localt/v1/collector/status")
        with self.assertRaises(RecordError):
            parser.build_collector_status("", "ready", 1)

    def test_heartbeat_rejections(self):
        good = wire("collector/valid/ready.json")
        cases = [
            (good[:-1] + b',"padding":"' + b"x" * 400 + b'"}', "too_large"),
            (good.replace(b'"localt-pc-collector"', b'"' + b"c" * 48 + b'"'), "string_length"),
            (good.replace(b'"heartbeat_period_ms":5000', b'"heartbeat_period_ms":50'), "integer_out_of_range"),
            (good.replace(b'"schema_version":1', b'"schema_version":true'), "unexpected_value"),
            (good.replace(b'"database_ready":true', b'"database_ready":1'), "expected_boolean"),
        ]
        for payload, code in cases:
            with self.subTest(code=code):
                self.assertCode(code, parser.parse_collector_status, payload)


class Normalization(unittest.TestCase):
    def rows(self, name):
        return normalize.measurement_rows(parser.parse_record(wire(name)))

    def test_phec_rows_are_one_frame_with_exact_decimals(self):
        rows = self.rows("valid/sample_ph_ec_unsynced.json")
        self.assertEqual([row.sensor_instance for row in rows],
                         ["phec-0/ph", "phec-0/ec", "phec-0/temperature", "phec-0/tds", "phec-0/salinity"])
        ph, ec, temperature = rows[0], rows[1], rows[2]
        self.assertEqual(str(ph.value), "6.860")
        self.assertEqual(str(ec.value), "1.23400")
        self.assertEqual([row.unit for row in rows], ["pH", "mS/cm", "degC", "ppm", "ppm"])
        self.assertTrue(all(row.valid for row in rows))
        # Five channels of ONE frame: one identity, one receipt time.
        self.assertEqual({row.sample_sequence for row in rows}, {118})
        self.assertEqual({row.observation_mono_us for row in rows}, {120000000})
        self.assertEqual({row.measurement_source for row in rows}, {"phec_modbus_rtu"})
        self.assertIsNone(ph.observation_utc_ms)
        self.assertEqual((ph.raw_register, ec.raw_register, temperature.raw_register), (686, 1234, 255))
        self.assertEqual((ph.gate, ph.control_value), ("ready", Decimal("6.850")))
        self.assertEqual((ec.us_cm, ec.compensation), (Decimal("1234.00"), "sensor_reported_not_documented"))
        # Never EC25, and none of the analog columns.
        self.assertIsNone(ec.basis)
        self.assertIsNone(ec.ec25_ms_cm)
        self.assertIsNone(ph.raw_adc)
        self.assertEqual((ec.electrode_profile, ph.calibration_revision), ("k1", 2))

    def test_analog_rows_keep_their_own_time_basis_and_adc_words(self):
        rows = self.rows("legacy/sample_analog_adc_v1.json")
        self.assertEqual([row.sensor_instance for row in rows], ["ph-0", "ec-0"])
        ph, ec = rows
        self.assertEqual({row.measurement_source for row in rows}, {"analog_adc_v1"})
        self.assertEqual(ph.observation_mono_us - ph.record_mono_start_us, 180000)
        self.assertEqual(ec.observation_mono_us - ec.record_mono_start_us, 620000)
        self.assertEqual((ec.basis, ec.ec25_ms_cm, ec.uncompensated_ms_cm),
                         ("ec25_assumed_temperature", ec.value, Decimal("1.421")))
        self.assertEqual((ph.raw_adc, ph.adc_mv, ph.loop_current_ma), (1987, 1612, Decimal("10.747")))
        self.assertEqual((ph.calibration_id, ph.calibration_revision), ("ph-cal-example-1", 4))
        self.assertIsNone(ec.compensation)
        self.assertIsNone(ec.sample_sequence)
        self.assertIsNone(ph.raw_register)

    def test_unprofiled_ec_is_null_with_its_raw_word_not_zero(self):
        ec = self.rows("valid/sample_ph_only_ec_disabled.json")[1]
        self.assertIsNone(ec.value)
        self.assertIsNone(ec.decoded_value)
        self.assertFalse(ec.valid)
        self.assertEqual(ec.reason, "electrode_profile_unconfirmed")
        self.assertEqual(ec.raw_register, 1234)

    def test_stale_channel_keeps_its_original_time(self):
        ph = self.rows("valid/sample_partial_failure.json")[0]
        self.assertFalse(ph.valid)
        # The record keeps the old frame's receipt time; age_ms says how old it was when published.
        self.assertEqual((ph.reason, ph.age_ms, ph.observation_mono_us), ("stale", 4061, 950000000))
        self.assertEqual(ph.observation_mono_us, ph.record_mono_start_us)
        self.assertEqual(ph.decoded_value, Decimal("6.860"))
        temperature = self.rows("valid/sample_partial_failure.json")[2]
        self.assertEqual((temperature.reason, temperature.decoded_value), ("outside_operating_range", Decimal("-5.00")))

    def test_observation_utc_comes_only_from_the_records_own_time(self):
        ph = self.rows("valid/sample_synced_dosing.json")[0]
        self.assertEqual((ph.record_utc_ms, ph.observation_utc_ms), (1789200000000, 1789200000000))
        analog = self.rows("legacy/sample_analog_adc_v1.json")[0]
        self.assertEqual(analog.observation_utc_ms, analog.record_utc_ms + 180)

    def test_sample_state_is_discrete(self):
        state = normalize.sample_state_row(parser.parse_record(wire("valid/sample_synced_dosing.json")))
        self.assertEqual(state.action_state, "dosing")
        self.assertEqual(state.inhibitions, ("action_in_progress",))
        self.assertTrue(state.outputs_commanded["pump-4"])
        self.assertEqual(state.circulation_reason, "batch_mixing_lease")
        self.assertEqual(state.active_action_id, 58)
        self.assertEqual(state.volume_l, Decimal("40.000"))
        idle = normalize.sample_state_row(parser.parse_record(wire("valid/kinds/sample_no_batch.json")))
        self.assertIsNone(idle.volume_l)
        self.assertIsNone(idle.batch_id)
        self.assertIsNone(idle.additions_estimated)

    def test_sample_state_carries_loop_activation_and_all_eight_outputs(self):
        state = normalize.sample_state_row(parser.parse_record(wire("valid/kinds/sample_ph_loop_only.json")))
        self.assertEqual((state.output_owner, state.output_generation), ("automatic", 12))
        # The two loops are independent: a pH-only sample says so explicitly
        # rather than leaving the PC to infer it from a retired mode selector.
        self.assertFalse(state.ec_loop_enabled)
        self.assertTrue(state.ph_loop_enabled)
        self.assertEqual(state.publication_period_ms, 5000)
        self.assertEqual(state.inventory_revision, 9)
        self.assertEqual(len(state.outputs_commanded), 8)
        self.assertFalse(state.outputs_commanded["spare-mosfet-0"])
        self.assertEqual(state.circulation_reason, "mode_always_off")

    def test_bottle_rows_keep_unknown_quantities_unknown(self):
        rows = normalize.bottle_rows(parser.parse_record(wire("valid/kinds/sample_inventory_unknown.json")))
        self.assertEqual([row.bottle_id for row in rows], ["bottle-1", "bottle-2", "bottle-3", "bottle-4"])
        for row in rows:
            self.assertEqual(row.basis, "unknown")
            self.assertIsNone(row.remaining_ml)
            self.assertIsNone(row.pump)
            self.assertFalse(row.low or row.empty)
        manual = normalize.bottle_rows(parser.parse_record(wire("valid/kinds/sample_ph_loop_only.json")))
        first = manual[0]
        self.assertEqual((first.pump, first.role, first.basis), ("pump-1", "nutrient_a", "estimated"))
        self.assertEqual((first.remaining_ml, first.capacity_ml), (Decimal("742.5"), Decimal("1000.0")))
        self.assertEqual(first.estimate_basis, "commanded_on_time_x_calibrated_rate_not_measured_flow")
        self.assertEqual(first.inventory_revision, 9)
        self.assertEqual(normalize.bottle_rows(parser.parse_record(wire("valid/sample_context_unavailable.json"))),
                         normalize.bottle_rows(parser.parse_record(wire("valid/sample_context_unavailable.json"))))

    def test_action_rows_separate_requested_commanded_elapsed_and_estimated(self):
        record = parser.parse_record(wire("valid/event_action_ended_interrupted.json"))
        action = normalize.action_row(record)
        self.assertEqual(action.outcome, "interrupted")
        self.assertEqual(action.requested_ml, Decimal("2.000"))
        self.assertEqual((action.commanded_runtime_ms, action.elapsed_on_ms), (2000, 1200))
        self.assertEqual(action.estimated_delivered_ml, Decimal("1.200"))
        self.assertEqual(action.budget_reserved_ml, Decimal("2.000"))
        self.assertEqual(action.delivery_basis, "software_timer_estimate_not_measured_flow")
        self.assertIsNone(normalize.action_row(parser.parse_record(wire("valid/event_config_changed_profile.json"))))
        event = normalize.event_row(record)
        self.assertEqual((event.kind, event.category, event.action_id), ("action_ended", "engine", 58))
        self.assertIsNone(event.body["measured_feedback"])

    def test_coverage_gaps_are_reported_not_filled(self):
        first = normalize.sample_state_row(parser.parse_record(wire("valid/kinds/sample_ph_loop_only.json")))
        on_time = dataclasses.replace(first, record_seq=first.record_seq + 1,
                                      mono_start_us=first.mono_start_us + 5000000)
        after_outage = dataclasses.replace(first, record_seq=first.record_seq + 9,
                                           mono_start_us=first.mono_start_us + 45000000)
        rebooted = dataclasses.replace(first, boot_id="0" * 32, record_seq=1, mono_start_us=3000000)
        gaps = normalize.coverage_gaps([first, on_time, after_outage, rebooted])
        self.assertEqual([gap.reason for gap in gaps], ["samples_not_received", "new_boot"])
        self.assertEqual((gaps[0].interval_ms, gaps[0].expected_period_ms), (40000, 5000))
        self.assertEqual(gaps[0].before, RecordKey(NODE, BOOT, first.record_seq + 1))
        self.assertIsNone(gaps[1].interval_ms)
        self.assertEqual(normalize.coverage_gaps([first, on_time]), [])


class StatusMessages(CodeAssertions):
    def test_status_fixtures_from_the_firmware_serializers(self):
        meta = parser.parse_status("meta", wire("status/meta.json"))
        self.assertEqual(meta["delivery_mode"], "live_only")
        self.assertEqual((meta["delivery"]["records_qos"], meta["delivery"]["application_ack"]), (0, False))
        self.assertFalse(meta["capabilities"]["node_history"])
        self.assertEqual(meta["boot"]["outputs_at_boot"], "all_off_schedules_evaluated_when_time_is_reliable")
        spare = [item for item in meta["actuator_instances"] if item["instance"] == "spare-mosfet-0"][0]
        self.assertEqual((spare["gpio"], spare["connected"], spare["type"]), (17, False, "unused_mosfet_output"))
        self.assertNotIn("role", spare)
        health = parser.parse_status("health", wire("status/health.json"))
        self.assertEqual(health["kind"], "health")
        self.assertIn(health["state"]["collector"], parser.default_registry().enums["collector_readiness"])
        online = parser.parse_status("availability", wire("status/availability_online.json"))
        self.assertEqual((online["state"], online["delivery_mode"]), ("online", "live_only"))
        will = parser.parse_status("availability", wire("status/availability_last_will.json"))
        self.assertEqual((will["state"], will["reason"]), ("offline", "last_will"))

    def test_status_rejections(self):
        self.assertCode("unknown_enum_value", parser.parse_status, "availability",
                        mutate("status/availability_online.json", '"online"', '"asleep"'))
        self.assertCode("unexpected_value", parser.parse_status, "meta",
                        mutate("status/meta.json", '"records_qos":0', '"records_qos":1'))
        self.assertCode("unexpected_value", parser.parse_status, "meta",
                        mutate("status/meta.json", '"node_history":false', '"node_history":true'))
        with self.assertRaises(ValueError):
            parser.parse_status("records", wire("status/meta.json"))


@unittest.skipIf(jsonschema is None, "jsonschema is not installed (optional cross-check)")
class SchemaAgreement(unittest.TestCase):
    @staticmethod
    def classify(path):
        top = path.relative_to(FIXTURES).parts
        if top[0] == "collector":
            return "localt.v1.collector-status.schema.json", parser.parse_collector_status, top[1] == "valid"
        if top[0] == "status":
            message = "availability" if path.stem.startswith("availability") else path.stem
            return ("localt.hydroponics.v1.%s.schema.json" % message,
                    lambda data: parser.parse_status(message, data), True)
        return "localt.hydroponics.v1.record.schema.json", parser.parse_record, top[0] == "valid"

    # The JSON Schemas describe today's profile. Historical analog records are accepted by the
    # parser through registry.json legacy_profiles, which the JSON Schemas do not repeat.
    def test_json_schemas_and_parser_accept_and_reject_the_same_fixtures(self):
        validators = {}
        for name in sorted(SCHEMAS.glob("*.schema.json")):
            schema = json.loads(name.read_text(encoding="utf-8"))
            jsonschema.Draft202012Validator.check_schema(schema)
            validators[name.name] = jsonschema.Draft202012Validator(schema)
        paths = sorted(path for path in FIXTURES.rglob("*.json")
                       if path.relative_to(FIXTURES).parts[0] != "legacy")
        self.assertGreaterEqual(len(paths), 80)
        for path in paths:
            with self.subTest(fixture=path.relative_to(FIXTURES).as_posix()):
                data = path.read_bytes().rstrip(b"\n")
                schema_name, parse, expected = self.classify(path)
                try:
                    parse(data)
                    parser_ok = True
                except RecordError:
                    parser_ok = False
                try:
                    schema_ok = validators[schema_name].is_valid(
                        json.loads(data.decode("utf-8"), parse_constant=_reject_constant))
                except ValueError:
                    schema_ok = False
                self.assertEqual(parser_ok, expected)
                self.assertEqual(schema_ok, parser_ok)


@unittest.skipUnless(GENERATOR.exists(), "not inside the firmware repository")
class GeneratedContract(unittest.TestCase):
    def test_registry_schemas_and_fixture_copies_are_current(self):
        result = subprocess.run([sys.executable, str(GENERATOR), "--check"], stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, universal_newlines=True)
        self.assertEqual(result.returncode, 0, result.stdout)


if __name__ == "__main__":
    unittest.main()
