#!/usr/bin/env python3
"""Generate the machine-readable localt.hydroponics.v1 contract from the firmware sources.

Enumerations are parsed from the name tables in lib/hydro_core/src and src/shared_state.cpp, so
the registry and the schemas cannot drift from what the firmware transmits. The structure
specification in this file is the single source for both the JSON Schemas and the pure-Python
parser in pc_integration/localt_hydro, which interprets registry.json at run time.

Delivery profile: live_only. The node publishes a record at QoS 0 when it is created and never
stores, retries or replays it; there is no application ACK for this profile. The PC collector
announces that it is ready to store fresh records with a small heartbeat on
localt/v1/collector/status.

Outputs
  docs/schemas/registry.json
  docs/schemas/localt.hydroponics.v1.record.schema.json        /records (samples and events)
  docs/schemas/localt.hydroponics.v1.availability.schema.json  /availability
  docs/schemas/localt.hydroponics.v1.meta.schema.json          /meta
  docs/schemas/localt.hydroponics.v1.health.schema.json        /health
  docs/schemas/localt.v1.collector-status.schema.json          localt/v1/collector/status
  pc_integration/localt_hydro/registry.json                    copy read by the parser
  pc_integration/schemas/, pc_integration/fixtures/            copies for a self-contained handoff

Usage
  python tools/gen_schemas.py            write the outputs and remove retired copies
  python tools/gen_schemas.py --check    exit 1 if an output is missing, stale or retired

Needs only the Python standard library and no network access.
"""

from __future__ import annotations

import argparse
import json
import re
import sys
from collections import OrderedDict
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CORE = ROOT / "lib" / "hydro_core" / "src"
APP = ROOT / "src"
DOCS = ROOT / "docs" / "schemas"
PC = ROOT / "pc_integration"

PAYLOAD_SCHEMA = "localt.hydroponics.v1"
DELIVERY_MODE = "live_only"
COLLECTOR_STATUS_TOPIC = "localt/v1/collector/status"
INVENTORY_ESTIMATE = "commanded_on_time_x_calibrated_rate_not_measured_flow"
U64_MAX = 18446744073709551615
DRAFT = "https://json-schema.org/draft/2020-12/schema"


def fail(message):
    raise SystemExit("gen_schemas: " + message)


def text_of(path):
    return path.read_text(encoding="utf-8")


def rel(path):
    return path.relative_to(ROOT).as_posix()


# ===========================================================================
#  Enumerations parsed from the firmware
# ===========================================================================
# (registry name, source file, C function, keep the default branch as a real value)
NAME_TABLES = [
    ("channel_quality", CORE / "hc_types.cpp", "channelQualityName", False),
    ("control_mode", CORE / "hc_types.cpp", "controlModeName", False),
    ("phase", CORE / "hc_types.cpp", "phaseName", False),
    ("action_state", CORE / "hc_types.cpp", "actionStateName", False),
    ("pump_role", CORE / "hc_types.cpp", "pumpRoleName", False),
    ("action_kind", CORE / "hc_types.cpp", "actionKindName", False),
    ("action_outcome", CORE / "hc_types.cpp", "actionOutcomeName", False),
    ("stop_reason", CORE / "hc_types.cpp", "stopReasonName", False),
    ("hold_reason", CORE / "hc_types.cpp", "holdReasonName", False),
    ("inhibition", CORE / "hc_types.cpp", "inhibitName", False),
    ("alarm", CORE / "hc_types.cpp", "alarmName", False),
    ("time_quality", CORE / "hc_types.cpp", "timeQualityName", True),
    ("ec_basis", CORE / "hc_types.cpp", "ecBasisName", True),
    ("volume_basis", CORE / "hc_types.cpp", "volumeBasisName", True),
    ("output_mode", CORE / "hc_types.cpp", "outputModeName", True),
    ("event_type", CORE / "hc_types.cpp", "eventTypeName", False),
    ("circulation_reason", CORE / "hc_records.cpp", "circulationReasonName", True),
    ("sample_error", CORE / "hc_records.cpp", "sampleErrorName", False),
    ("output_owner", CORE / "hc_outputs.cpp", "outputOwnerName", True),
    ("inventory_basis", CORE / "hc_inventory.cpp", "inventoryBasisName", True),
    ("inventory_uncertainty", CORE / "hc_inventory.cpp", "inventoryUncertaintyName", False),
    ("bottle_level", CORE / "hc_inventory.cpp", "bottleLevelName", False),
    ("inventory_run", CORE / "hc_inventory.cpp", "inventoryRunName", False),
    ("inventory_action", CORE / "hc_inventory.cpp", "inventoryActionName", False),
    ("inventory_gate", CORE / "hc_inventory.cpp", "inventoryGateName", True),
    ("collector_readiness", CORE / "hc_live.cpp", "collectorReadinessName", True),
    ("dose_check", CORE / "hc_dose.cpp", "doseCheckName", False),
    ("operator_command", CORE / "hc_engine.cpp", "operatorCommandName", False),
    ("config_object", CORE / "hc_config.cpp", "configObjectName", False),
    ("commissioning_missing", CORE / "hc_config.cpp", "commissionMissingName", False),
    ("wifi_state", APP / "shared_state.cpp", "wifiStateName", True),
    ("broker_state", APP / "shared_state.cpp", "brokerStateName", False),
    ("ota_state", APP / "shared_state.cpp", "otaStateName", True),
    # Revision 7: the PHEC instrument on RS-485 / Modbus RTU.
    ("link_state", CORE / "hc_phec.cpp", "linkStateName", False),
    ("measurement_state", CORE / "hc_phec.cpp", "measureStateName", False),
    ("sensor_gate", CORE / "hc_phec.cpp", "sensorGateName", False),
    ("maintenance_kind", CORE / "hc_phec.cpp", "maintenanceKindName", True),
]

# Event type names that stay reserved in hc_types but are never published by the live-only
# profile: the retired telemetry journal's records and the boot record (an event from before
# the broker connection is never delivered later; this boot's facts are in /meta).
RESERVED_EVENT_KINDS = ["boot", "time_anchor", "data_gap", "legacy_import"]

OUTPUT_INSTANCES = ["pump-1", "pump-2", "pump-3", "pump-4", "circulation-0", "light-1", "light-2", "spare-mosfet-0"]

# Enumerations written as literals by the serializers (verified below).
SERIALIZER_ENUMS = OrderedDict([
    ("response_direction", ["ph_up", "ph_down", "ec_increase"]),
    ("response_result", ["expected_direction", "wrong_direction", "insufficient_response",
                         "check_disabled_uncharacterized"]),
    ("sensor_instance", ["phec-0/ph", "phec-0/ec", "phec-0/temperature", "phec-0/tds", "phec-0/salinity"]),
    ("electrode_profile", ["unconfirmed", "k0_1", "k1", "k10"]),
    ("measurement_source", ["phec_modbus_rtu", "phec_simulated"]),
    ("pump_instance", ["pump-1", "pump-2", "pump-3", "pump-4"]),
    ("actuator_instance", OUTPUT_INSTANCES),
    ("bottle_id", ["bottle-1", "bottle-2", "bottle-3", "bottle-4"]),
    ("operator_stop_scope", ["all_outputs", "dosing_pumps"]),
    ("availability_state", ["online", "updating", "offline"]),
    ("collector_status", ["ready", "not_ready", "stopping"]),
])

# Reason codes seen in engine events: informational, not a closed set. The
# codes of the retired startup recipe, scheduled feeding and global manual mode
# are gone with them; the loop and recipe-phase codes are new in revision 3.
ENGINE_REASON_CODES = [
    "grow_session_started", "fresh_valid_acquisitions", "actuator_refused",
    "running_action_stopping", "session_ended_by_operator", "no_action_running", "operator_acknowledged",
    "loops_selected", "session_age_set_by_operator",
    "operator_estimate", "operator_start", "recovery_continue", "stopped_after_recovery",
    "recovery_end_session", "repeated_insufficient_response", "phase_duration_elapsed",
    "final_phase_maintained", "loop_activation_changed", "run_cut_by_reset_last_saved_estimate_kept",
    "migrated_format1_capacity_remaining_unknown",
    # Revision 7: the PHEC instrument. A fault stop ends the session with
    # sensor_fault; the first boot on the new source ends an analog-era
    # session; the bus worker takes and releases the instrument.
    "sensor_fault", "sensor_source_changed", "maintenance_granted", "maintenance_released",
]

# Reason codes of output events emitted by the control task (src/control_service.cpp).
CONTROL_REASON_CODES = ["tout_arreter", "all_outputs_off", "operator_resume_schedules",
                        "display_counters_only_budgets_unchanged"]

LITERALS = [
    (CORE / "hc_records.cpp", [
        PAYLOAD_SCHEMA, DELIVERY_MODE, "hydroponics-system", "reservoir-0", "phec-0/ph", "phec-0/ec",
        "phec-0/temperature", "phec-0/tds", "phec-0/salinity", "pump-1", "pump-4",
        "circulation-0", "light-1", "light-2", "spare-mosfet-0", "modbus_rtu_fc03_five_registers",
        "phec_modbus_rtu", "phec_simulated", "sensor_reported_not_documented",
        "required_inputs_for_selected_loops", "software_timer_estimate_not_measured_flow",
        "no_replay_explicit_review_required", "operator_entered_estimate_no_level_sensor",
        "missed_feedings_never_caught_up", "secrets_never_included",
        "ph_up", "ph_down", "ec_increase", "all_outputs", "dosing_pumps",
        "all_commanded_off", "all_eight_outputs", "latch_cleared_nothing_started", INVENTORY_ESTIMATE,
    ]),
    (CORE / "hc_phec.cpp", ["unconfirmed", "k0_1", "k1", "k10"]),
    (CORE / "hc_outputs.cpp", OUTPUT_INSTANCES),
    (CORE / "hc_inventory.cpp", ["bottle-1", "bottle-4", INVENTORY_ESTIMATE]),
    (CORE / "hc_live.cpp", [
        COLLECTOR_STATUS_TOPIC, "collector_status", "ready", "not_ready", "stopping", "peristaltic_dosing_pump",
        "circulation_pump_relay", "light_relay", "unused_mosfet_output", "none",
        "fresh_acquisition_published_when_connected_else_discarded", "published_only_while_connected",
        "all_off_schedules_evaluated_when_time_is_reliable", "meta", "health", "offline", "last_will",
    ]),
    (CORE / "hc_engine.cpp", SERIALIZER_ENUMS["response_result"] + ENGINE_REASON_CODES),
    (APP / "control_service.cpp", CONTROL_REASON_CODES),
    (APP / "mqtt_service.cpp", ["online", "offline", "updating"]),
]


def name_table(path, function):
    match = re.search(r"const char \*" + re.escape(function) + r"\([^)]*\)\s*\{(.*?)\n\}", text_of(path), re.S)
    if match is None:
        fail("name table %s() not found in %s" % (function, rel(path)))
    body = match.group(1)
    cases = re.findall(r'case\s+\w+\s*:\s*return\s+"([^"]+)"\s*;', body)
    defaults = re.findall(r'default\s*:\s*return\s+"([^"]+)"\s*;', body)
    if not cases or len(defaults) != 1:
        fail("cannot parse name table %s() in %s" % (function, rel(path)))
    return list(OrderedDict.fromkeys(cases)), defaults[0]


def check_literals():
    for path, words in LITERALS:
        text = text_of(path)
        for word in words:
            if '"%s"' % word not in text:
                fail('literal "%s" no longer appears in %s' % (word, rel(path)))


def constant(path, name):
    match = re.search(r"\b%s\s*=\s*(\d+)" % re.escape(name), text_of(path))
    if match is None:
        fail("constant %s not found in %s" % (name, rel(path)))
    return int(match.group(1))


def build_enums():
    enums = OrderedDict()
    for name, path, function, keep_default in NAME_TABLES:
        cases, default = name_table(path, function)
        values = list(cases)
        if keep_default and default not in values:
            values.append(default)
        enums[name] = values
    _, hold_default = name_table(CORE / "hc_types.cpp", "holdReasonName")
    if hold_default != "none":
        fail("holdReasonName() default is no longer 'none'")
    enums["hold_reason_name"] = [hold_default] + enums["hold_reason"]
    enums["time_quality_valid"] = [q for q in enums["time_quality"] if q != "unsynced"]
    if len(enums["time_quality_valid"]) != 2:
        fail("unexpected time quality names: %r" % enums["time_quality"])
    missing = [kind for kind in RESERVED_EVENT_KINDS if kind not in enums["event_type"]]
    if missing:
        fail("reserved event kinds no longer named in eventTypeName(): %s" % missing)
    enums["event_kind"] = [kind for kind in enums.pop("event_type") if kind not in RESERVED_EVENT_KINDS]
    enums["record_kind"] = ["sample"] + enums["event_kind"]
    for name, values in SERIALIZER_ENUMS.items():
        enums[name] = list(values)
    return enums


# ===========================================================================
#  Type codes
# ===========================================================================
PRIMITIVES = OrderedDict([
    ("u64s", ({"type": "string", "pattern": "^(0|[1-9][0-9]{0,19})$"},
              "unsigned 64-bit integer as a canonical decimal string (no sign, no leading zero); "
              "parsers must also check <= 18446744073709551615")),
    ("u64s+", ({"type": "string", "pattern": "^[1-9][0-9]{0,19}$"}, "as u64s, non-zero")),
    ("u32", ({"type": "integer", "minimum": 0, "maximum": 4294967295}, "JSON integer 0..4294967295")),
    ("u16", ({"type": "integer", "minimum": 0, "maximum": 65535}, "JSON integer 0..65535")),
    ("u8", ({"type": "integer", "minimum": 0, "maximum": 255}, "JSON integer 0..255")),
    ("i64", ({"type": "integer", "minimum": -9223372036854775808, "maximum": 9223372036854775807},
             "JSON integer in the signed 64-bit range")),
    ("period_ms", ({"type": "integer", "minimum": 100, "maximum": 600000}, "JSON integer 100..600000 (milliseconds)")),
    ("num", ({"type": "number"}, "finite JSON number written by integer fixed-point arithmetic; keep it as an exact decimal")),
    ("num+", ({"type": "number", "minimum": 0}, "as num, >= 0")),
    ("bool", ({"type": "boolean"}, "JSON boolean")),
    ("null", ({"type": "null"}, "always JSON null, for example feedback that does not exist on this hardware")),
    ("text", ({"type": "string", "minLength": 1, "maxLength": 512}, "non-empty UTF-8 string")),
    ("short_text", ({"type": "string", "minLength": 1, "maxLength": 47}, "non-empty UTF-8 string of at most 47 bytes")),
    ("code", ({"type": "string", "maxLength": 47}, "machine-readable reason code, at most 47 bytes")),
    ("id", ({"type": "string", "pattern": "^[A-Za-z0-9._-]{1,64}$"}, "batch or request identifier")),
    ("node_id", ({"type": "string", "pattern": "^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$"},
                 "stable node identity, safe inside an MQTT topic level")),
    ("boot_id", ({"type": "string", "pattern": "^[0-9a-f]{32}$"}, "128-bit boot identity, 32 lowercase hex characters")),
    ("obj", ({"type": "object"}, "any JSON object (redacted configuration snapshot)")),
])

TYPE_SYNTAX = OrderedDict([
    ("<code>?", "the value may also be JSON null"),
    ("const:<json>", "exactly this JSON value (type-exact: 1 is not true)"),
    ("enum:<name>", "one string of enums.<name>"),
    ("arr:enum:<name>", "JSON array of distinct strings of enums.<name>"),
    ("ref:<object>", "JSON object described by objects.<object>"),
    ("arr:ref:<object>", "JSON array of objects.<object>"),
    ("arr:<code>", "JSON array of values of the primitive <code>"),
])

# ===========================================================================
#  Cross-field rules
# ===========================================================================
RULES = OrderedDict([
    ("time_validity", (True, "time_valid true requires an integer utc_ms and quality synced or holdover; time_valid "
                             "false requires utc_ms, source, sync_age_ms and uncertainty_ms to be null. quality "
                             "unsynced therefore never has time_valid true.")),
    ("mono_ordering", (False, "mono_start_us <= mono_mid_us <= mono_end_us.")),
    ("measurement_quality", (True, "a channel with a quality other than ok or at_full_scale has value null and valid "
                                   "false; valid true requires quality ok or at_full_scale, a value, reason null and "
                                   "age_ms; valid false requires a reason (stale when the value aged out).")),
    ("sensor_fault_variant", (True, "dosing_stopped true (the fault stop of a session or reservoir dose) carries "
                                    "link_state, ph_gate, ec_gate and interrupted_action_id; dosing_stopped false (a "
                                    "channel that stayed unusable) carries sensor_instance and unusable_for_ms.")),
    ("sample_context", (True, "config_revision, revisions and control.targets are all null (no configuration context) "
                              "or all present.")),
    ("sample_live_state", (True, "output_owner, output_generation, schedules_suspended and "
                                 "ec_loop_enabled and ph_loop_enabled are all null (no present-state extras) or all "
                                 "present.")),
    ("water_additions", (True, "water and additions_estimated are both null (no batch volume) or both present.")),
    ("measurement_freshness", (False, "a measurement with valid true has age_ms <= acquisition.max_input_age_ms of "
                                      "the same record.")),
    ("inventory_quantity", (True, "basis unknown requires remaining_ml and saved_remaining_ml to be null; without a "
                                  "remaining_ml value, low and empty are false. An unknown quantity is never zero.")),
    ("inventory_slots", (True, "bottles lists exactly bottle-1, bottle-2, bottle-3 and bottle-4, in that order.")),
    ("no_secrets", (False, "config_changed.effective never holds a string or number under a key naming a password, "
                           "passphrase, secret, token, psk or credential; secrets appear only as boolean presence flags.")),
])


def rule_fragments(rule, enums):
    if rule == "time_validity":
        return [{
            "if": {"properties": {"time_valid": {"const": True}}, "required": ["time_valid"]},
            "then": {"properties": {"utc_ms": {"type": "integer"}, "quality": {"enum": enums["time_quality_valid"]}}},
            "else": {"properties": OrderedDict((key, {"type": "null"}) for key in (
                "utc_ms", "source", "sync_age_ms", "uncertainty_ms"))},
        }]
    if rule == "measurement_quality":
        return [
            {"if": {"properties": {"quality": {"not": {"enum": ["ok", "at_full_scale"]}}}, "required": ["quality"]},
             "then": {"properties": {"value": {"type": "null"}, "valid": {"const": False}}}},
            {"if": {"properties": {"valid": {"const": True}}, "required": ["valid"]},
             "then": {"properties": {"quality": {"enum": ["ok", "at_full_scale"]}, "value": {"type": "number"},
                                     "reason": {"type": "null"}, "age_ms": {"type": "integer"}}},
             "else": {"properties": {"reason": {"type": "string"}}}},
        ]
    if rule == "sensor_fault_variant":
        return [{"if": {"properties": {"dosing_stopped": {"const": True}}, "required": ["dosing_stopped"]},
                 "then": {"required": ["link_state", "ph_gate", "ec_gate", "interrupted_action_id"]},
                 "else": {"required": ["sensor_instance", "unusable_for_ms"],
                          "properties": {"sensor_instance": {"type": "string"}}}}]
    if rule == "sample_context":
        return [{"if": {"properties": {"config_revision": {"type": "null"}}, "required": ["config_revision"]},
                 "then": {"properties": {"revisions": {"type": "null"},
                                         "control": {"properties": {"targets": {"type": "null"}}}}},
                 "else": {"properties": {"revisions": {"type": "object"},
                                         "control": {"properties": {"targets": {"type": "object"}}}}}}]
    if rule == "sample_live_state":
        return [{"if": {"properties": {"output_owner": {"type": "null"}}, "required": ["output_owner"]},
                 "then": {"properties": {"output_generation": {"type": "null"}, "schedules_suspended": {"type": "null"},
                                         "ec_loop_enabled": {"type": "null"},
                                         "ph_loop_enabled": {"type": "null"}}},
                 "else": {"properties": {"output_generation": {"type": "integer"},
                                         "schedules_suspended": {"type": "boolean"},
                                         "ec_loop_enabled": {"type": "boolean"},
                                         "ph_loop_enabled": {"type": "boolean"}}}}]
    if rule == "water_additions":
        return [{"if": {"properties": {"water": {"type": "null"}}, "required": ["water"]},
                 "then": {"properties": {"additions_estimated": {"type": "null"}}},
                 "else": {"properties": {"additions_estimated": {"type": "object"}}}}]
    if rule == "inventory_quantity":
        return [
            {"if": {"properties": {"basis": {"const": "unknown"}}, "required": ["basis"]},
             "then": {"properties": {"remaining_ml": {"type": "null"}, "saved_remaining_ml": {"type": "null"}}}},
            {"if": {"properties": {"remaining_ml": {"type": "null"}}, "required": ["remaining_ml"]},
             "then": {"properties": {"low": {"const": False}, "empty": {"const": False}}}},
        ]
    if rule == "inventory_slots":
        return [{"properties": {"bottles": {"minItems": 4, "maxItems": 4, "prefixItems": [
            {"properties": {"id": {"const": "bottle-%d" % (index + 1)}}} for index in range(4)]}}}]
    return []  # parser-only rule


# ===========================================================================
#  Structure
# ===========================================================================
OBJECTS = OrderedDict()


def define(name, description, fields, rules=(), optional=(), additional=False):
    if name in OBJECTS:
        fail("object defined twice: " + name)
    entry = OrderedDict([("description", description), ("fields", OrderedDict(fields))])
    if optional:
        entry["optional"] = list(optional)
    if rules:
        entry["rules"] = list(rules)
    if additional:
        entry["additional_fields"] = True
    OBJECTS[name] = entry


def const_str(value):
    return "const:" + json.dumps(value)


TIME_TAIL = [
    ("utc_ms", "i64?"), ("time_valid", "bool"), ("quality", "enum:time_quality"), ("source", "text?"),
    ("sync_age_ms", "u32?"), ("uncertainty_ms", "u32?"),
]

ENVELOPE = OrderedDict([
    ("schema_version", "const:1"),
    ("kind", "enum:record_kind"),
    ("payload_schema", const_str(PAYLOAD_SCHEMA)),
    ("node_id", "node_id"),
    ("boot_id", "boot_id"),
    ("record_seq", "u64s+"),
    ("firmware_version", "text"),
    ("build_id", "text"),
    ("simulated", "bool"),
    ("config_revision", "u32?"),
])

SAMPLE_FIELDS = OrderedDict([
    ("revisions", "ref:revisions?"),
    ("sensor", const_str("hydroponics-system")),
    ("sensor_instance", const_str("reservoir-0")),
    ("batch_id", "id?"),
    ("time", "ref:sample_time"),
    ("acquisition", "ref:acquisition"),
    ("measurements", "ref:measurements"),
    ("control", "ref:sample_control"),
    ("water", "ref:water?"),
    ("additions_estimated", "ref:additions_estimated?"),
    ("actuators", "ref:actuators"),
    ("inventory", "ref:inventory?"),
    ("quality", "ref:sample_quality"),
])


def measurement_fields(unit, instance, tail):
    # One channel of ONE PHEC frame: all five share the frame's receipt time
    # (time.mono_start_us) and identity (acquisition.sample_sequence).
    return [
        ("value", "num?"), ("unit", const_str(unit)), ("valid", "bool"), ("quality", "enum:channel_quality"),
        ("reason", "enum:channel_quality?"), ("sensor_instance", const_str(instance)), ("age_ms", "u32?"),
        ("decoded_value", "num?"), ("raw", "u16?"),
    ] + tail


def define_objects():
    define("sample_time", "Acquisition cycle of a sample: monotonic bounds in microseconds since boot, and the "
                          "node's UTC estimate of the cycle start when its clock was valid at creation.",
           [("mono_start_us", "u64s"), ("mono_end_us", "u64s"), ("mono_mid_us", "u64s")] + TIME_TAIL,
           rules=["time_validity", "mono_ordering"])
    define("event_time", "When an event happened on this boot's monotonic clock, with the UTC estimate at creation.",
           [("mono_us", "u64s")] + TIME_TAIL, rules=["time_validity"])
    define("revisions", "Configuration object revisions in effect when the record was created.",
           [(key, "u16") for key in ("profile", "recipe", "installation", "calibration", "timing", "schedule",
                                     "control", "sensor", "sensor_calibration")])
    define("acquisition", "The PHEC frame a sample carries: its source, identity (deduplicate on node_id, boot_id "
                          "and sample_sequence), link and measurement state, the electrode profile that decoded it and "
                          "its five raw register words.",
           [("source", "enum:measurement_source"), ("period_ms", "u32?"), ("publication_period_ms", "u32?"),
            ("max_input_age_ms", "u32?"), ("method", const_str("modbus_rtu_fc03_five_registers")),
            ("sample_sequence", "u64s+?"), ("link_state", "enum:link_state"),
            ("measurement_state", "enum:measurement_state"), ("electrode_profile", "enum:electrode_profile?"),
            ("raw_registers", "arr:u16?")])
    define("measurement_ph", "pH (phec-0/ph): register 0x0000 / 100. control_value is the controller's median.",
           measurement_fields("pH", "phec-0/ph", [("control_value", "num?"), ("gate", "enum:sensor_gate")]),
           rules=["measurement_quality"])
    define("measurement_ec_ms_cm", "EC (phec-0/ec) in mS/cm: register 0x0001 x the confirmed electrode scale. "
                                   "Compensation is sensor-reported with an undocumented basis: never relabelled EC25.",
           measurement_fields("mS/cm", "phec-0/ec", [("control_value", "num?"), ("gate", "enum:sensor_gate"),
                                                    ("us_cm", "num?"),
                                                    ("compensation", const_str("sensor_reported_not_documented"))]),
           rules=["measurement_quality"])
    define("measurement_temperature_c", "Solution temperature (phec-0/temperature): register 0x0002, signed / 10. "
                                        "Outside 0-60 degC it is decoded but not usable.",
           measurement_fields("degC", "phec-0/temperature", []), rules=["measurement_quality"])
    define("measurement_tds_ppm", "TDS (phec-0/tds): register 0x0003 x the electrode scale, read from the instrument.",
           measurement_fields("ppm", "phec-0/tds", []), rules=["measurement_quality"])
    define("measurement_salinity_ppm", "Salinity (phec-0/salinity): register 0x0004 x the electrode scale.",
           measurement_fields("ppm", "phec-0/salinity", []), rules=["measurement_quality"])
    define("measurements", "The five channels of ONE coherent PHEC bus read (not a guarantee of simultaneous "
                           "physical sampling).",
           [("ph", "ref:measurement_ph"), ("ec_ms_cm", "ref:measurement_ec_ms_cm"),
            ("temperature_c", "ref:measurement_temperature_c"), ("tds_ppm", "ref:measurement_tds_ppm"),
            ("salinity_ppm", "ref:measurement_salinity_ppm")])
    define("targets", "Targets and working bands in effect when the record was created (EC null when disabled).",
           [("ph_target", "num"), ("ph_band_low", "num"), ("ph_band_high", "num"), ("ec_target_ms_cm", "num?"),
            ("ec_band_low_ms_cm", "num?"), ("ec_band_high_ms_cm", "num?")])
    define("sample_control", "Controller and output-ownership state at the end of the cycle.",
           [("mode", "enum:control_mode"), ("phase", "enum:phase"), ("action_state", "enum:action_state"),
            ("hold_reason", "enum:hold_reason?"), ("inhibitions", "arr:enum:inhibition"),
            ("alarms", "arr:enum:alarm"), ("mix_remaining_s", "u32?"), ("cooldown_remaining_s", "u32?"),
            ("next_decision_s", "u32?"), ("active_action_id", "u64s+?"), ("targets", "ref:targets?"),
            ("output_owner", "enum:output_owner?"), ("output_generation", "u32?"),
            ("schedules_suspended", "bool?"), ("ec_loop_enabled", "bool?"), ("ph_loop_enabled", "bool?")],
           rules=["sample_live_state"])
    define("water", "Operator-entered effective volume (an estimate: no level sensor).",
           [("volume_l", "num+"), ("basis", "enum:volume_basis"), ("confirmation_age_s", "u32?"),
            ("confirmation_expired", "bool"), ("estimated", "const:true")])
    define("pump_addition", "Estimated batch additions through one pump; uncertain reservations are kept until "
                            "reconciled.",
           [("role", "enum:pump_role?"), ("estimated_ml", "num+"), ("uncertain_reserved_ml", "num+")])
    define("additions_estimated", "Per physical pump instance; the role is the configuration at record time.",
           [("pump-%d" % index, "ref:pump_addition") for index in range(1, 5)])
    define("output", "Commanded software output state; feedback does not exist on this hardware.",
           [("commanded_on", "bool"), ("feedback", "null")])
    define("circulation_output", "Commanded circulation output and the reason for its state.",
           [("commanded_on", "bool"), ("reason", "enum:circulation_reason"), ("feedback", "null")])
    define("spare_output", "The unused MOSFET gate output on GPIO17: no load is connected. It is not an EC switch "
                           "and never a bottle channel.",
           [("commanded_on", "bool"), ("connected", "const:false"), ("feedback", "null")])
    define("actuators", "All eight commanded outputs at the end of the cycle (not measured flow or light).",
           [("pump-1", "ref:output"), ("pump-2", "ref:output"), ("pump-3", "ref:output"), ("pump-4", "ref:output"),
            ("circulation-0", "ref:circulation_output"), ("light-1", "ref:output"), ("light-2", "ref:output"),
            ("spare-mosfet-0", "ref:spare_output")])
    define("bottle", "One persistent container slot. remaining_ml is the present estimate (entered quantity minus "
                     "commanded ON time x calibrated rate, including a manual run not yet saved); "
                     "saved_remaining_ml is the value in control storage.",
           [("id", "enum:bottle_id"), ("label", "text?"), ("pump", "enum:pump_instance?"), ("role", "enum:pump_role?"),
            ("capacity_ml", "num+?"), ("remaining_ml", "num+?"), ("saved_remaining_ml", "num+?"),
            ("basis", "enum:inventory_basis"), ("uncertain", "bool"), ("uncertainty", "arr:enum:inventory_uncertainty"),
            ("low_ml", "num+?"), ("low", "bool"), ("empty", "bool"),
            ("level_state", "enum:bottle_level"), ("running", "enum:inventory_run?"),
            ("revision", "u16"), ("updated_utc_ms", "i64?")],
           rules=["inventory_quantity"])
    define("inventory", "Present state of the four bottle slots (not a transaction history).",
           [("revision", "u16"), ("estimate_basis", const_str(INVENTORY_ESTIMATE)), ("bottles", "arr:ref:bottle")],
           rules=["inventory_slots"])
    define("sample_quality", "Overall validity for the loops selected: every input those loops need is fresh "
                             "and usable.",
           [("sample_valid", "bool"), ("validity_basis", const_str("required_inputs_for_selected_loops")),
            ("errors", "arr:enum:sample_error")])
    define("event_control", "Controller context of an engine or output event.",
           [("mode", "enum:control_mode"), ("phase", "enum:phase"), ("prior_phase", "enum:phase"),
            ("hold_reason", "enum:hold_reason?")])

    # ---- messages other than records ----
    define("availability", "Retained /availability message (QoS 1); the broker publishes the last-will form on an "
                           "unexpected disconnect.",
           [("schema_version", "const:1"), ("node_id", "node_id"), ("boot_id", "boot_id"),
            ("state", "enum:availability_state"), ("firmware_version", "text"),
            ("payload_schema", const_str(PAYLOAD_SCHEMA)), ("delivery_mode", const_str(DELIVERY_MODE)),
            ("simulated", "bool"), ("uptime_s", "u32"), ("reason", const_str("last_will"))],
           optional=["firmware_version", "payload_schema", "delivery_mode", "simulated", "uptime_s", "reason"])
    define("meta_boot", "Facts of the boot this /meta describes (the live-only profile has no boot record).",
           [("boot_sequence", "u16"), ("reset_reason", "text?"), ("control_storage_available", "bool"),
            ("uncertain_actions_at_boot", "u8"), ("bottles_uncertain_at_boot", "arr:enum:bottle_id"),
            ("configuration_loaded_from_storage", "bool"),
            ("outputs_at_boot", const_str("all_off_schedules_evaluated_when_time_is_reliable"))])
    define("meta_sensor", "One channel of the PHEC instrument advertised in /meta.",
           [("instance", "enum:sensor_instance"), ("measurement", "text"), ("unit", "text"), ("interface", "text"),
            ("electrode_profile", "enum:electrode_profile"),
            ("compensation", const_str("sensor_reported_not_documented")), ("instrument_label", "text?")],
           optional=["electrode_profile", "compensation"])
    define("meta_actuator", "One output advertised in /meta.",
           [("instance", "enum:actuator_instance"), ("type", "text"), ("role", "enum:pump_role"), ("gpio", "u8"),
            ("connected", "bool"), ("feedback", "null")], optional=["role", "gpio"])
    define("meta_delivery", "The live-only delivery contract of this node.",
           [("mode", const_str(DELIVERY_MODE)), ("records_qos", "const:0"), ("records_retained", "const:false"),
            ("application_ack", "const:false"), ("node_backlog", const_str("none")),
            ("reconnect_replay", "const:false"), ("sample_period_ms", "u32"),
            ("samples", const_str("fresh_acquisition_published_when_connected_else_discarded")),
            ("events", const_str("published_only_while_connected")),
            ("collector_status_topic", const_str(COLLECTOR_STATUS_TOPIC)), ("collector_status_stale_ms", "u32")])
    define("meta_capabilities", "Capabilities advertised in /meta.",
           [("local_autonomous_control", "bool"), ("independent_ec_ph_loops", "bool"),
            ("ec_recipe_phases", "bool"), ("operator_finite_doses", "bool"),
            ("bottle_inventory", "bool"), ("browser_session_graphs", "bool"), ("node_history", "const:false"),
            ("remote_commands", "const:false"), ("ota", "bool"), ("local_web_interface", "bool"),
            ("max_record_bytes", "u32")])
    define("meta_topics", "Full topic names used by this node.",
           [("records", "text?"), ("availability", "text?"), ("meta", "text?"), ("health", "text?"),
            ("collector_status", const_str(COLLECTOR_STATUS_TOPIC))])
    define("meta", "Retained /meta message (QoS 1), republished on every connection. Current state, not history.",
           [("schema_version", "const:1"), ("kind", const_str("meta")), ("node_id", "node_id"), ("boot_id", "boot_id"),
            ("hostname", "text?"), ("ip", "text?"), ("machine_name", "text"), ("location", "text?"),
            ("firmware_version", "text"), ("build_id", "text"),
            ("simulated", "bool"), ("payload_schema", const_str(PAYLOAD_SCHEMA)),
            ("delivery_mode", const_str(DELIVERY_MODE)), ("config_format_version", "u16"),
            ("ledger_format_version", "u16"), ("config_revision", "u32"), ("hardware_profile", "text?"),
            ("partition_layout", "text?"), ("sensor", const_str("hydroponics-system")),
            ("sensor_instance", const_str("reservoir-0")), ("control_mode", "enum:control_mode"), ("uptime_s", "u32"),
            ("boot", "ref:meta_boot?"), ("sensor_instances", "arr:ref:meta_sensor"),
            ("actuator_instances", "arr:ref:meta_actuator"), ("delivery", "ref:meta_delivery"),
            ("capabilities", "ref:meta_capabilities"), ("topics", "ref:meta_topics")], additional=True,
           # Format 10 (21-Nov): the machine's display name and location label the
           # node for people; node_id alone identifies it. Older firmware omits them.
           optional=["machine_name", "location"])
    define("health_state", "Separate service states: Wi-Fi, broker, collector readiness, clock, control storage, OTA "
                           "and output ownership.",
           [("wifi", "enum:wifi_state"), ("broker", "enum:broker_state"), ("collector", "enum:collector_readiness"),
            ("clock", "enum:time_quality"), ("control_storage_available", "bool"), ("ota", "enum:ota_state"),
            ("output_owner", "enum:output_owner"), ("schedules_suspended", "bool")])
    define("health_transport", "Live transport counters since boot; a QoS 0 publication is not a confirmed delivery.",
           [("records_published_qos0_not_confirmed", "u32"), ("records_discarded", "u32"),
            ("events_published", "u32"), ("events_discarded", "u32"), ("publish_failures", "u32"),
            ("broker_disconnects", "u32"), ("collector_heartbeat_age_ms", "u32?")])
    define("health_control", "Controller summary.",
           [("mode", "enum:control_mode"), ("phase", "enum:phase"), ("action_state", "enum:action_state"),
            ("hold_reason", "enum:hold_reason?"), ("batch_id", "id?"), ("inhibitions", "arr:enum:inhibition"),
            ("alarms", "arr:enum:alarm"), ("uncertain_actions", "u32"),
            ("ec_loop_enabled", "bool"), ("ph_loop_enabled", "bool")])
    define("health_channel", "Latest value of one channel on its control basis.",
           [("value", "num?"), ("unit", "text"), ("quality", "enum:channel_quality"), ("valid", "bool"),
            ("age_ms", "u32?")])
    define("health_latest", "Latest values.", [("ph", "ref:health_channel"), ("ec_ms_cm", "ref:health_channel")])
    define("health", "/health message (QoS 0, not retained, every heartbeat or on a state change, at most every "
                     "5 s): current diagnostics, never archival data.",
           [("schema_version", "const:1"), ("kind", const_str("health")), ("node_id", "node_id"),
            ("boot_id", "boot_id"), ("payload_schema", const_str(PAYLOAD_SCHEMA)),
            ("delivery_mode", const_str(DELIVERY_MODE)), ("simulated", "bool"), ("uptime_s", "u32"),
            ("heap_free", "u32"), ("heap_min", "u32"), ("heap_largest_block", "u32"), ("rssi_dbm", "i64"),
            ("state", "ref:health_state"), ("transport", "ref:health_transport"), ("control", "ref:health_control"),
            ("latest", "ref:health_latest")], additional=True)
    define("collector_status", "Readiness heartbeat published by the PC collector on %s (QoS 0, not retained), about "
                               "every 5 s while the collector and its database are ready to store fresh records. "
                               "Diagnostic only: not a command, not an acknowledgement, not a request for history."
                               % COLLECTOR_STATUS_TOPIC,
           [("schema_version", "const:1"), ("kind", const_str("collector_status")), ("collector_id", "short_text"),
            ("status", "enum:collector_status"), ("database_ready", "bool"), ("heartbeat_seq", "u64s"),
            ("heartbeat_period_ms", "period_ms"), ("accepted_payload_schemas", "arr:text")],
           optional=["database_ready", "heartbeat_seq", "heartbeat_period_ms", "accepted_payload_schemas"],
           additional=True)


# ---- event bodies ----
HOLD_FIELDS = [("hold_reason_name", "enum:hold_reason_name"), ("reason", "code?"), ("request_id", "id?")]
REQUEST_TAIL = [("request_id", "id?"), ("reason", "code?")]

BODY_GROUPS = OrderedDict([
    ("action", [
        ("action_id", "u64s"), ("op_id", "u64s+?"), ("request_id", "id?"), ("actuator_instance", "enum:pump_instance?"),
        ("role_at_action", "enum:pump_role"), ("action_kind", "enum:action_kind"), ("outcome", "enum:action_outcome"),
        ("startup_stage", "u8?"), ("requested_ml", "num+?"), ("commanded_runtime_ms", "u32?"),
        ("elapsed_on_ms", "u32?"), ("estimated_delivered_ml", "num+?"), ("budget_reserved_ml", "num+?"),
        ("into_reservoir", "bool?"), ("delivery_rate_ml_per_s", "num+?"), ("measured_feedback", "null"),
        ("delivery_basis", const_str("software_timer_estimate_not_measured_flow")), ("reason", "code?"),
    ]),
    ("hold", HOLD_FIELDS),
    ("recovery_hold", HOLD_FIELDS + [
        ("uncertain_actions", "u32"), ("uncertain_reserved_ml", "num+"), ("last_uncertain_action_id", "u64s+?"),
        ("policy", const_str("no_replay_explicit_review_required")),
    ]),
    ("operator_stop", HOLD_FIELDS + [("scope", "enum:operator_stop_scope"), ("action_id", "u64s+?")]),
    ("alarm", [("alarm", "enum:alarm"), ("sensor_instance", "enum:sensor_instance?"), ("value", "num?")]),
    ("alarm_acknowledged", [("alarms", "arr:enum:alarm"), ("request_id", "id?")]),
    ("batch_created", [("request_id", "id?"), ("volume_l", "num+"), ("volume_basis", "enum:volume_basis"),
                       ("config_revision_at_creation", "i64"), ("reason", "code?")]),
    ("batch_ended", [("volume_l", "num+"), ("ph_pulses", "u32"), ("ec_increments", "i64"),
                     ("scheduled_feeds", "i64"), ("uncertain_reserved_ml_total", "num+"), ("reason", "code?")]),
    ("baseline_complete", [("ph", "num?"), ("ec_ms_cm", "num?"), ("reason", "code?")]),
    ("startup_complete", [("stages", "u32"), ("startup_a_planned_ml", "num+"), ("startup_b_planned_ml", "num+"),
                          ("reason", "code?")]),
    ("mode_changed", [("from", "enum:control_mode"), ("to", "enum:control_mode"), ("reason", "code?")]),
    ("budget_hold", [("check", "code")]),
    ("sensor_fault", [("sensor_instance", "enum:sensor_instance?"), ("reason", "code?"), ("dosing_stopped", "bool"),
                      ("link_state", "enum:link_state"), ("ph_gate", "enum:sensor_gate"), ("ec_gate", "enum:sensor_gate"),
                      ("interrupted_action_id", "u64s+?"), ("unusable_for_ms", "u32?")]),
    ("sensor_recovered", [("sensor_instance", "enum:sensor_instance?"), ("reason", "code?"), ("dosing_stopped", "bool"),
                          ("outage_ms", "u32?")]),
    ("sensor_maintenance", [("maintenance", "enum:maintenance_kind"), ("request_id", "id?"), ("reason", "code?")]),
    ("sensor_fault_acknowledged", [("request_id", "id?"), ("acknowledged_fault", "code?"),
                                   ("effect", const_str("latch_cleared_nothing_started"))]),
    ("response_check", [("sensor_instance", "enum:sensor_instance"), ("direction", "enum:response_direction"),
                        ("before_stable_mean", "num?"), ("after_stable_mean", "num?"), ("minimum_response", "num?"),
                        ("result", "enum:response_result"), ("consecutive_insufficient", "u32")]),
    ("water", [("request_id", "id?"), ("old_volume_l", "num+"), ("new_volume_l", "num+"), ("added_l", "num?"),
               ("basis", "enum:volume_basis"),
               ("volume_measurement", const_str("operator_entered_estimate_no_level_sensor"))]),
    ("schedule_skipped", [("reason", "code"), ("occurrence_local_minute_index", "u32?"),
                          ("policy", const_str("missed_feedings_never_caught_up"))]),
    ("generic", [("reason", "code?")]),
    ("manual_mode_entered", [
        ("previous_mode", "enum:control_mode"), ("batch_paused", "bool"), ("interrupted_action_id", "u64s+?"),
        ("outputs", const_str("all_commanded_off_before_manual_ownership"))] + REQUEST_TAIL),
    ("manual_mode_exited", [
        ("next_mode", "enum:control_mode"), ("batch_review_required", "bool"), ("schedules_suspended", "const:true"),
        ("outputs", const_str("all_commanded_off"))] + REQUEST_TAIL),
    ("manual_output", [
        ("actuator_instance", "enum:actuator_instance"), ("commanded_on", "bool"), ("output_generation", "u32"),
        ("latched_on_ms", "u32?"), ("measured_feedback", "null")] + REQUEST_TAIL),
    ("all_outputs_off", [
        ("scope", const_str("all_eight_outputs")), ("output_generation", "u32"), ("schedules_suspended", "const:true"),
        ("interrupted_action_id", "u64s+?")] + REQUEST_TAIL),
    ("schedules", [("outputs", const_str("circulation-0, light-1, light-2"))] + REQUEST_TAIL),
    ("inventory_changed", [
        ("bottle", "enum:bottle_id"), ("action", "enum:inventory_action"), ("pump", "enum:pump_instance?"),
        ("remaining_ml", "num+?"), ("capacity_ml", "num+?"), ("added_ml", "num+?"), ("bottle_revision", "u32"),
        ("uncertainty", "arr:enum:inventory_uncertainty"), ("estimate_basis", const_str(INVENTORY_ESTIMATE))]
     + REQUEST_TAIL),
    ("inventory_uncertain", [
        ("bottle", "enum:bottle_id"), ("pump", "enum:pump_instance?"), ("remaining_ml", "num+?"),
        ("uncertainty", "arr:enum:inventory_uncertainty"), ("estimate_basis", const_str(INVENTORY_ESTIMATE))]
     + REQUEST_TAIL),
    ("bottle_level", [
        ("bottle", "enum:bottle_id"), ("pump", "enum:pump_instance?"), ("remaining_ml", "num+?"),
        ("low_ml", "num+?"), ("previous_state", "enum:bottle_level"), ("state", "enum:bottle_level")]
     + REQUEST_TAIL),
    ("config_changed", [
        ("object", "enum:config_object"), ("object_revision", "u16"), ("previous_object_revision", "u16"),
        ("request_id", "id?"), ("source", "text?"), ("effective", "obj?"),
        ("redaction", const_str("secrets_never_included")),
    ]),
    ("ota_started", [("outputs_off_before_write", "bool"), ("interrupted_action_id", "u64s+?"), ("detail", "text?")]),
    ("ota_failed", [("error_code", "i64"), ("stage", "u8"), ("bytes_written", "u32"), ("detail", "text?")]),
    ("storage_fault", [("store", "text?"), ("operation", "text?"), ("error_code", "i64"), ("detail", "text?")]),
])

# System events have no batch_id or control object.
SYSTEM_KINDS = ["config_changed", "ota_started", "ota_failed", "storage_fault"]

ENGINE_KINDS = OrderedDict([
    ("sensor_fault", "sensor_fault"), ("sensor_recovered", "sensor_recovered"),
    ("batch_created", "batch_created"), ("batch_ended", "batch_ended"),
    ("baseline_complete", "baseline_complete"), ("startup_complete", "startup_complete"),
    ("mode_changed", "mode_changed"),
    ("action_intent", "action"), ("action_started", "action"), ("action_ended", "action"),
    ("action_refused", "action"), ("action_reconciled", "action"),
    ("hold_entered", "hold"), ("hold_cleared", "hold"), ("paused", "hold"), ("resumed", "hold"),
    ("recovery_hold", "recovery_hold"), ("operator_stop", "operator_stop"),
    ("alarm_raised", "alarm"), ("alarm_cleared", "alarm"), ("alarm_acknowledged", "alarm_acknowledged"),
    ("budget_hold", "budget_hold"), ("circulation_loss", "generic"),
    ("water_top_up", "water"), ("volume_confirmed", "water"), ("solution_replaced", "water"),
    ("schedule_skipped", "schedule_skipped"), ("response_check", "response_check"),
    ("runtime_counter_reset", "generic"),
    ("manual_mode_entered", "manual_mode_entered"), ("manual_mode_exited", "manual_mode_exited"),
    ("manual_output_changed", "manual_output"), ("all_outputs_off", "all_outputs_off"),
    ("schedules_suspended", "schedules"), ("schedules_resumed", "schedules"),
    ("inventory_changed", "inventory_changed"), ("inventory_uncertain", "inventory_uncertain"),
    ("bottle_level_changed", "bottle_level"),
    # Revision 3: independent loops, the EC recipe phase clock, and the light
    # and circulation outputs the operator now owns directly.
    ("ec_phase_advanced", "generic"), ("loop_enabled", "generic"),
    ("light_override", "generic"), ("circulation_set", "generic"),
    # Revision 7: the PHEC instrument.
    ("sensor_maintenance", "sensor_maintenance"), ("sensor_fault_acknowledged", "sensor_fault_acknowledged"),
])

_NOT_INTENT_OR_ENDED = OrderedDict([("elapsed_on_ms", "null"), ("budget_reserved_ml", "null"),
                                    ("into_reservoir", "null"), ("delivery_rate_ml_per_s", "null")])
BODY_OVERRIDES = {
    "action_intent": OrderedDict([("elapsed_on_ms", "null"), ("into_reservoir", "bool")]),
    "action_started": _NOT_INTENT_OR_ENDED,
    "action_ended": OrderedDict([("into_reservoir", "bool")]),
    "action_refused": _NOT_INTENT_OR_ENDED,
    "action_reconciled": OrderedDict(list(_NOT_INTENT_OR_ENDED.items()) + [("commanded_runtime_ms", "null")]),
}
BODY_RULES = {"config_changed": ["no_secrets"], "sensor_fault": ["sensor_fault_variant"]}
# Fields present in only one variant of an event body.
BODY_OPTIONAL = {
    "sensor_fault": ["link_state", "ph_gate", "ec_gate", "interrupted_action_id", "unusable_for_ms"],
}

SAMPLE_DESCRIPTION = ("One record per publication period, built from the newest PHEC frame (five channels of one "
                      "Modbus response) and published live. A period without a new cycle, without a broker connection or without a timely "
                      "publication produces no record; values are never refreshed from a cache and nothing is sent "
                      "later.")
EVENT_DESCRIPTIONS = OrderedDict([
    ("config_changed", "A configuration object revision, stored before it was applied; carries the redacted effective "
                       "object."),
    ("sensor_fault", "Either a PHEC channel stayed unusable for the freshness limit (sensor_instance set, "
                     "dosing_stopped false), or a fault gate stopped every dosing output of a running session or "
                     "reservoir dose, ended the session (reason sensor_fault) and latched until acknowledged "
                     "(dosing_stopped true; link_state and the two loop gates say why)."),
    ("sensor_recovered", "A faulted channel produced fresh valid acquisitions again; decision windows are rebuilt."),
    ("sensor_maintenance", "The PHEC bus worker took the instrument for calibration, a communication change, "
                           "discovery or a reporting test (maintenance_granted), or released it; dosing is refused "
                           "while it is held."),
    ("sensor_fault_acknowledged", "The operator cleared a latched sensor fault on a recovered sensor. Nothing starts: "
                                  "Départ remains the operator's next gesture."),
    ("ota_started", "An OTA update started after every output was commanded OFF and control state was committed."),
    ("ota_failed", "An OTA update failed; the node keeps its current image and an interrupted dose stays in review."),
    ("batch_created", "Operator created a batch; persisted before any action."),
    ("batch_ended", "Batch ended, with totals."),
    ("baseline_complete", "Stable fresh-water baseline accepted."),
    ("startup_complete", "Startup recipe recorded complete; it is never repeated."),
    ("mode_changed", "Control strategy changed by an explicit, logged configuration change."),
    ("action_intent", "Dose intent persisted before the pump is commanded ON; budget reserved and the bottle's run "
                      "marker saved."),
    ("action_started", "The output arbiter confirmed the pump was commanded ON."),
    ("action_ended", "Pump commanded OFF: completed or interrupted, with measured ON time and the estimate; the "
                     "bottle's consumption is saved with this outcome."),
    ("action_refused", "A dose was refused before ON (limits, bottle policy, ledger, output arbiter)."),
    ("action_reconciled", "Operator reconciled an uncertain action with an estimate."),
    ("hold_entered", "Automatic control entered a hold."),
    ("hold_cleared", "A hold was cleared by an explicit operator decision."),
    ("paused", "Automatic dosing paused (operator request, a finite manual action or manual mode)."),
    ("resumed", "Automatic operation resumed; mixing, stability and interval windows restart."),
    ("recovery_hold", "Reset with an active batch or an uncertain action: review required, nothing replayed."),
    ("alarm_raised", "Alarm condition raised."),
    ("alarm_cleared", "Alarm condition cleared (with hysteresis)."),
    ("alarm_acknowledged", "Operator acknowledged alarms; conditions and budgets are unchanged."),
    ("budget_hold", "An automatic addition was blocked by a dose limit, budget or bottle policy."),
    ("circulation_loss", "Circulation was not commanded while required."),
    ("water_top_up", "Operator recorded a water top-up; mixing gates restart, startup does not."),
    ("volume_confirmed", "Operator confirmed the effective volume."),
    ("solution_replaced", "Operator recorded a solution replacement."),
    ("schedule_skipped", "A scheduled feeding was skipped; missed feedings are never caught up."),
    ("response_check", "Measured response after a correction compared with the configured minimum."),
    ("storage_fault", "A persistent storage operation failed (configuration or control storage)."),
    ("operator_stop", "Operator stop: the dosing pumps (ARRÊT DOSAGE) or all eight outputs (TOUT ARRÊTER) commanded "
                      "OFF."),
    ("runtime_counter_reset", "Displayed ON-time counters were reset; dose budgets and bottles are unaffected."),
    ("manual_mode_entered", "RETIRED in revision 3 and never emitted again. Kept so an archive written by an "
                            "earlier firmware still decodes: the operator had taken manual ownership of the "
                            "outputs."),
    ("manual_mode_exited", "RETIRED in revision 3 and never emitted again. Kept so an earlier archive still "
                           "decodes: manual ownership ended, every output OFF."),
    ("manual_output_changed", "RETIRED in revision 3 and never emitted again. Kept so an earlier archive still "
                              "decodes: one latched output was switched by the operator."),
    ("all_outputs_off", "TOUT ARRÊTER: all eight outputs commanded OFF, pending requests invalidated, schedules "
                        "suspended."),
    ("schedules_suspended", "Circulation and light schedules stopped writing their outputs."),
    ("schedules_resumed", "Circulation and light schedules write their outputs again after an explicit resume."),
    ("inventory_changed", "An operator edit of one bottle slot (configure, refill, replace, correct), or a migrated "
                          "capacity."),
    ("bottle_level_changed", "A bottle crossed into a different level state (ok, low, empty or unknown). Emitted "
                             "once per transition, computed on the controller from the same quantity and threshold "
                             "the interface shows; every sample also carries the current state."),
    ("inventory_uncertain", "A bottle's estimate became uncertain, for example a run cut by a reset: the last saved "
                            "estimate is kept, never presented as exact."),
    ("ec_phase_advanced", "The EC recipe entered the next phase: its duration elapsed in grow-session calendar time. "
                          "After the last phase the final target is maintained, never restarted."),
    ("loop_enabled", "The operator enabled or disabled a regulation loop. The two loops are independent: the other "
                     "loop and the grow session are untouched."),
    ("light_override", "A light's override was set or released. An override HOLDS until that light's own schedule "
                       "is applied again: no boundary, phase change, dosing Start/Stop, reconnection or reboot "
                       "clears it, and there is no expiry time."),
    ("circulation_set", "The operator selected the circulation output ON or OFF. No dosing decision switches it."),
])

MEASUREMENTS = [
    OrderedDict([
        ("key", "ph"), ("json_path", "measurements.ph"), ("sensor_instance", "phec-0/ph"), ("unit", "pH"),
        ("value_type", "decimal, 3 fractional digits (instrument resolution 0.01)"), ("display_name", OrderedDict([("fr", "pH"), ("en", "pH")])),
        ("value_field", "value"), ("valid_field", "valid"), ("quality_field", "quality"), ("reason_field", "reason"),
        ("observation_time_field", "time.mono_start_us (controller receipt of the frame)"), ("age_field", "age_ms"),
        ("identity_fields", "node_id, boot_id, acquisition.sample_sequence"),
        ("raw_fields", OrderedDict([
            ("raw", OrderedDict([("unit", "register word"), ("meaning", "register 0x0000, unsigned / 100")])),
            ("decoded_value", OrderedDict([("unit", "pH"), ("meaning", "decoded regardless of validity; diagnostic only")])),
        ])),
        ("interface", "PHEC five-in-one instrument, RS-485 Modbus RTU FC03 0x0000-0x0004, one transaction per frame"),
        ("controller_value_field", "control_value"), ("gate_field", "gate"),
        ("aggregation", "aggregate valid values only; never across electrode_profile, sensor calibration revision or source changes"),
        ("charting", "plot value where valid; break the line at invalid samples, boot_id changes and gaps longer than "
                     "1.5 x acquisition.publication_period_ms; draw bands from each record's control.targets"),
    ]),
    OrderedDict([
        ("key", "ec_ms_cm"), ("json_path", "measurements.ec_ms_cm"), ("sensor_instance", "phec-0/ec"), ("unit", "mS/cm"),
        ("value_type", "decimal, 5 fractional digits (uS/cm x 0.001; K = 0.1 keeps 0.01 uS/cm)"), ("display_name", OrderedDict([("fr", "Conductivité (EC)"), ("en", "Electrical conductivity (EC)")])),
        ("value_field", "value"), ("valid_field", "valid"), ("quality_field", "quality"), ("reason_field", "reason"),
        ("observation_time_field", "time.mono_start_us (controller receipt of the frame)"), ("age_field", "age_ms"),
        ("identity_fields", "node_id, boot_id, acquisition.sample_sequence"),
        ("raw_fields", OrderedDict([
            ("raw", OrderedDict([("unit", "register word"), ("meaning", "register 0x0001 x the confirmed electrode scale (0.01 or 1 uS/cm per count)")])),
            ("decoded_value", OrderedDict([("unit", "mS/cm"), ("meaning", "decoded regardless of validity; diagnostic only")])),
        ])),
        ("interface", "PHEC five-in-one instrument, RS-485 Modbus RTU FC03 0x0000-0x0004, one transaction per frame"),
        ("controller_value_field", "control_value"), ("gate_field", "gate"), ("uscm_field", "us_cm"),
        ("compensation_field", "compensation"),
        ("aggregation", "never combine values decoded under different electrode profiles"),
        ("unprofiled_representation", "without a confirmed electrode profile: value and decoded_value null, quality "
                                      "electrode_profile_unconfirmed; the raw word is kept; never zero"),
        ("charting", "as ph; EC is sensor-reported with an undocumented temperature basis: never label it EC25"),
    ]),
    OrderedDict([
        ("key", "temperature_c"), ("json_path", "measurements.temperature_c"), ("sensor_instance", "phec-0/temperature"), ("unit", "degC"),
        ("value_type", "decimal, 2 fractional digits (instrument resolution 0.1)"), ("display_name", OrderedDict([("fr", "Température"), ("en", "Temperature")])),
        ("value_field", "value"), ("valid_field", "valid"), ("quality_field", "quality"), ("reason_field", "reason"),
        ("observation_time_field", "time.mono_start_us (controller receipt of the frame)"), ("age_field", "age_ms"),
        ("identity_fields", "node_id, boot_id, acquisition.sample_sequence"),
        ("raw_fields", OrderedDict([
            ("raw", OrderedDict([("unit", "register word"), ("meaning", "register 0x0002, signed two's complement / 10")])),
            ("decoded_value", OrderedDict([("unit", "degC"), ("meaning", "decoded regardless of validity; diagnostic only")])),
        ])),
        ("interface", "PHEC five-in-one instrument, RS-485 Modbus RTU FC03 0x0000-0x0004, one transaction per frame"),
        ("aggregation", "aggregate valid values only"),
        ("charting", "its own scale; outside 0-60 degC the value is null with reason outside_operating_range"),
    ]),
    OrderedDict([
        ("key", "tds_ppm"), ("json_path", "measurements.tds_ppm"), ("sensor_instance", "phec-0/tds"), ("unit", "ppm"),
        ("value_type", "decimal, 2 fractional digits"), ("display_name", OrderedDict([("fr", "TDS"), ("en", "Total dissolved solids")])),
        ("value_field", "value"), ("valid_field", "valid"), ("quality_field", "quality"), ("reason_field", "reason"),
        ("observation_time_field", "time.mono_start_us (controller receipt of the frame)"), ("age_field", "age_ms"),
        ("identity_fields", "node_id, boot_id, acquisition.sample_sequence"),
        ("raw_fields", OrderedDict([
            ("raw", OrderedDict([("unit", "register word"), ("meaning", "register 0x0003 x the confirmed electrode scale")])),
            ("decoded_value", OrderedDict([("unit", "ppm"), ("meaning", "decoded regardless of validity; diagnostic only")])),
        ])),
        ("interface", "PHEC five-in-one instrument, RS-485 Modbus RTU FC03 0x0000-0x0004, one transaction per frame"),
        ("aggregation", "monitoring only: read from the instrument, never recomputed from EC"),
        ("charting", "its own scale"),
    ]),
    OrderedDict([
        ("key", "salinity_ppm"), ("json_path", "measurements.salinity_ppm"), ("sensor_instance", "phec-0/salinity"), ("unit", "ppm"),
        ("value_type", "decimal, 2 fractional digits"), ("display_name", OrderedDict([("fr", "Salinité"), ("en", "Salinity")])),
        ("value_field", "value"), ("valid_field", "valid"), ("quality_field", "quality"), ("reason_field", "reason"),
        ("observation_time_field", "time.mono_start_us (controller receipt of the frame)"), ("age_field", "age_ms"),
        ("identity_fields", "node_id, boot_id, acquisition.sample_sequence"),
        ("raw_fields", OrderedDict([
            ("raw", OrderedDict([("unit", "register word"), ("meaning", "register 0x0004 x the confirmed electrode scale")])),
            ("decoded_value", OrderedDict([("unit", "ppm"), ("meaning", "decoded regardless of validity; diagnostic only")])),
        ])),
        ("interface", "PHEC five-in-one instrument, RS-485 Modbus RTU FC03 0x0000-0x0004, one transaction per frame"),
        ("aggregation", "monitoring only: read from the instrument"),
        ("charting", "its own scale"),
    ]),
]

ACTUATORS = [
    OrderedDict([("instance", "pump-%d" % (index + 1)), ("type", "peristaltic_dosing_pump"), ("gpio", gpio),
                 ("connected", True), ("commanded_field", "actuators.pump-%d.commanded_on" % (index + 1)),
                 ("feedback", None),
                 ("role", "configuration: additions_estimated.pump-%d.role in samples, role_at_action in action "
                          "events; the bottle it draws from is inventory.bottles[].pump" % (index + 1))])
    for index, gpio in enumerate((4, 2, 15, 16))
] + [
    OrderedDict([("instance", "circulation-0"), ("type", "circulation_pump_relay"), ("gpio", 25), ("connected", True),
                 ("commanded_field", "actuators.circulation-0.commanded_on"), ("reason_field", "reason"),
                 ("feedback", None)]),
    OrderedDict([("instance", "light-1"), ("type", "light_relay"), ("gpio", 26), ("connected", True),
                 ("commanded_field", "actuators.light-1.commanded_on"), ("feedback", None)]),
    OrderedDict([("instance", "light-2"), ("type", "light_relay"), ("gpio", 27), ("connected", True),
                 ("commanded_field", "actuators.light-2.commanded_on"), ("feedback", None)]),
    OrderedDict([("instance", "spare-mosfet-0"), ("type", "unused_mosfet_output"), ("gpio", 17), ("connected", False),
                 ("commanded_field", "actuators.spare-mosfet-0.commanded_on"), ("feedback", None),
                 ("note", "no load connected; not an EC switch and never a bottle channel; switched only in manual "
                          "mode")]),
]


# ===========================================================================
#  Assembly
# ===========================================================================
def build_record_kinds(enums, limits):
    covered = set(SYSTEM_KINDS) | set(ENGINE_KINDS)
    declared = set(enums["event_kind"])
    if covered != declared:
        fail("event kinds without a body mapping: %s; mappings without a kind: %s"
             % (sorted(declared - covered), sorted(covered - declared)))
    if set(EVENT_DESCRIPTIONS) != declared:
        fail("event descriptions do not match the event kinds: missing %s, extra %s"
             % (sorted(declared - set(EVENT_DESCRIPTIONS)), sorted(set(EVENT_DESCRIPTIONS) - declared)))
    kinds = OrderedDict()
    fields = OrderedDict(ENVELOPE)
    fields["kind"] = const_str("sample")
    fields.update(SAMPLE_FIELDS)
    kinds["sample"] = OrderedDict([
        ("category", "sample"), ("description", SAMPLE_DESCRIPTION), ("max_bytes", limits["sample_json_max_bytes"]),
        ("fields", fields), ("rules", ["sample_context", "water_additions", "measurement_freshness"]),
    ])
    for kind in enums["event_kind"]:
        system = kind in SYSTEM_KINDS
        group = kind if system else ENGINE_KINDS[kind]
        body = OrderedDict(BODY_GROUPS[group])
        for key, spec in BODY_OVERRIDES.get(kind, {}).items():
            if key not in body:
                fail("override %s.%s names no field" % (kind, key))
            body[key] = spec
        define("body_" + kind, EVENT_DESCRIPTIONS[kind], list(body.items()), rules=BODY_RULES.get(kind, ()),
               optional=BODY_OPTIONAL.get(kind, ()))
        fields = OrderedDict(ENVELOPE)
        fields["kind"] = const_str(kind)
        fields["config_revision"] = "u32"
        if not system:
            fields["batch_id"] = "id?"
        fields["time"] = "ref:event_time"
        if not system:
            fields["control"] = "ref:event_control"
        fields[kind] = "ref:body_" + kind
        kinds[kind] = OrderedDict([
            ("category", "system" if system else "engine"), ("description", EVENT_DESCRIPTIONS[kind]),
            ("max_bytes", limits["event_json_max_bytes"]), ("fields", fields), ("rules", []),
        ])
    return kinds


# ===========================================================================
#  FROZEN: the analog acquisition profile (firmware revisions 1 to 6)
# ===========================================================================
# Records published before the PHEC instrument carry acquisition.method
# "trimmed_mean_64_samples_drop_8_each_side": pH from a 4-20 mA loop on an ADC,
# EC from an analog board, with per-channel acquisition times, ADC words and a
# selectable EC basis (EC25 with an assumed temperature, or uncompensated).
# They keep THAT meaning. A collector re-reading an archive validates them with
# these definitions -- exactly as revision 6 published them -- and never
# reinterprets their values as PHEC values (the PHEC EC is sensor-reported with
# an undocumented basis and is never EC25). This block describes history, not
# the firmware: it is not derived from today's sources and must not change.
# The names of adc_calibration_scheme were read back from a revision-3 build.
LEGACY_ANALOG_METHOD = "trimmed_mean_64_samples_drop_8_each_side"


def _legacy_measurement(unit, instance, tail):
    return OrderedDict([
        ("value", "num?"), ("unit", const_str(unit)), ("valid", "bool"), ("quality", "enum:analog_channel_quality"),
        ("reason", "enum:analog_channel_quality?"), ("sensor_instance", const_str(instance)), ("mono_us", "u64s?"),
        ("age_ms", "u32?"), ("calibration_id", "text?"), ("filtered_value", "num?"), ("raw_adc", "u16?"),
        ("adc_mv", "u16?"),
    ] + tail + [("warnings", "arr:enum:adc_warning")])


LEGACY_ANALOG = OrderedDict([
    ("profile", "analog_adc_v1"),
    ("description", "Firmware revisions 1-6: pH 4-20 mA loop and analog EC on the ESP32 ADC (GPIO34 / GPIO32), "
                    "trimmed mean of 64 samples. Values keep their original interpretation; they are never merged "
                    "with PHEC values. EC is on the basis named in measurements.ec_ms_cm.basis."),
    ("discriminator", OrderedDict([("path", "acquisition.method"), ("value", LEGACY_ANALOG_METHOD)])),
    ("enums", OrderedDict([
        ("analog_sensor_instance", ["ph-0", "ec-0"]),
        ("analog_channel_quality", ["ok", "not_acquired", "disabled_in_configuration", "uncalibrated",
                                    "adc_clipped_high", "adc_clipped_low", "loop_current_low", "loop_current_high",
                                    "outside_measurable_range", "implausible", "acquisition_failed", "stale",
                                    "unknown"]),
        ("adc_calibration_scheme", ["efuse_vref", "efuse_two_point", "default_vref", "efuse_two_point_fit",
                                    "simulated", "unknown"]),
        ("adc_warning", ["above_recommended_adc_range", "below_recommended_adc_range"]),
        ("analog_ec_basis", ["ec_uncompensated", "ec25_assumed_temperature"]),
    ])),
    ("objects", OrderedDict([
        ("analog_revisions", OrderedDict([
            ("description", "Configuration object revisions (revision 6: no sensor object)."),
            ("fields", OrderedDict((key, "u16") for key in ("profile", "recipe", "installation", "calibration",
                                                           "timing", "schedule", "control")))])),
        ("analog_adc_calibration", OrderedDict([
            ("description", "ADC voltage characterization scheme per channel."),
            ("fields", OrderedDict([("ph", "enum:adc_calibration_scheme?"), ("ec", "enum:adc_calibration_scheme?")]))])),
        ("analog_acquisition", OrderedDict([
            ("description", "Acquisition cadence, publication period and the ADC method."),
            ("fields", OrderedDict([("period_ms", "u32?"), ("publication_period_ms", "u32?"),
                                    ("max_input_age_ms", "u32?"), ("method", const_str(LEGACY_ANALOG_METHOD)),
                                    ("adc_calibration", "ref:analog_adc_calibration")]))])),
        ("analog_measurement_ph", OrderedDict([
            ("description", "pH channel ph-0: calibrated from the 4-20 mA loop current, with its own acquisition time."),
            ("fields", _legacy_measurement("pH", "ph-0", [("loop_current_ma", "num?")])),
            ("rules", ["analog_measurement_quality"])])),
        ("analog_measurement_ec_ms_cm", OrderedDict([
            ("description", "EC channel ec-0 in mS/cm on the SELECTED basis; uncompensated and EC25 values beside it."),
            ("fields", _legacy_measurement("mS/cm", "ec-0", [("basis", "enum:analog_ec_basis?"),
                                                             ("uncompensated_ms_cm", "num?"), ("ec25_ms_cm", "num?"),
                                                             ("assumed_temperature_c", "num?")])),
            ("rules", ["analog_measurement_quality", "analog_ec_temperature_provenance"])])),
        ("analog_sample_quality", OrderedDict([
            ("description", "Overall validity for the selected control mode (revision 6 wording)."),
            ("fields", OrderedDict([("sample_valid", "bool"),
                                    ("validity_basis", const_str("required_inputs_for_selected_mode")),
                                    ("errors", "arr:enum:sample_error")]))])),
        ("analog_measurements", OrderedDict([
            ("description", "Both analog channels; each keeps its own acquisition time and quality."),
            ("fields", OrderedDict([("ph", "ref:analog_measurement_ph"),
                                    ("ec_ms_cm", "ref:analog_measurement_ec_ms_cm")]))])),
        ("analog_body_sensor_fault", OrderedDict([
            ("description", "A channel stayed unusable for the input age limit."),
            ("fields", OrderedDict([("sensor_instance", "enum:analog_sensor_instance"), ("quality", "code?"),
                                    ("unusable_for_ms", "u32?")]))])),
        ("analog_body_sensor_recovered", OrderedDict([
            ("description", "A faulted channel produced fresh valid acquisitions again."),
            ("fields", OrderedDict([("sensor_instance", "enum:analog_sensor_instance"), ("quality", "code?"),
                                    ("outage_ms", "u32?")]))])),
        ("analog_body_alarm", OrderedDict([
            ("description", "Alarm raised or cleared, naming the analog channel."),
            ("fields", OrderedDict([("alarm", "enum:alarm"), ("sensor_instance", "enum:analog_sensor_instance?"),
                                    ("value", "num?")]))])),
        ("analog_body_response_check", OrderedDict([
            ("description", "Response check on an analog channel."),
            ("fields", OrderedDict([("sensor_instance", "enum:analog_sensor_instance"),
                                    ("direction", "enum:response_direction"), ("before_stable_mean", "num?"),
                                    ("after_stable_mean", "num?"), ("minimum_response", "num?"),
                                    ("result", "enum:response_result"), ("consecutive_insufficient", "u32")]))])),
    ])),
    ("rules", OrderedDict([
        ("analog_measurement_quality", "quality other than ok requires value and filtered_value null and valid "
                                       "false; valid true requires quality ok, a value, reason null and a "
                                       "per-channel mono_us and age_ms; valid false requires a reason; a channel "
                                       "disabled_in_configuration has null mono_us and age_ms."),
        ("analog_ec_temperature_provenance", "assumed_temperature_c is null unless basis is "
                                             "ec25_assumed_temperature."),
    ])),
    # A sample with the analog discriminator replaces these three fields.
    ("sample_fields", OrderedDict([("revisions", "ref:analog_revisions?"), ("acquisition", "ref:analog_acquisition"),
                                   ("measurements", "ref:analog_measurements"),
                                   ("quality", "ref:analog_sample_quality")])),
    # An event body that does not validate as today's and validates as one of
    # these is an analog-era event (the shapes are disjoint).
    ("event_bodies", OrderedDict([
        ("sensor_fault", "ref:analog_body_sensor_fault"), ("sensor_recovered", "ref:analog_body_sensor_recovered"),
        ("alarm_raised", "ref:analog_body_alarm"), ("alarm_cleared", "ref:analog_body_alarm"),
        ("response_check", "ref:analog_body_response_check"),
    ])),
])


def check_legacy(enums, kinds):
    """The frozen profile may only name enums, objects and kinds that exist (its own or today's)."""
    own_enums = LEGACY_ANALOG["enums"]
    own_objects = LEGACY_ANALOG["objects"]

    def check(spec, where):
        base = base_of(spec)
        if base.startswith(("enum:", "arr:enum:")):
            name = base.split(":")[-1]
            if name not in own_enums and name not in enums:
                fail("frozen analog profile names an unknown enum in %s: %s" % (where, spec))
        elif base.startswith(("ref:", "arr:ref:")):
            name = base.split(":")[-1]
            if name not in own_objects and name not in OBJECTS:
                fail("frozen analog profile names an unknown object in %s: %s" % (where, spec))
    for name, entry in own_objects.items():
        for key, spec in entry["fields"].items():
            check(spec, name + "." + key)
        for rule in entry.get("rules", []):
            if rule not in LEGACY_ANALOG["rules"]:
                fail("frozen analog profile names an unknown rule %s on %s" % (rule, name))
    for key, spec in LEGACY_ANALOG["sample_fields"].items():
        if key not in kinds["sample"]["fields"]:
            fail("frozen analog profile replaces %s, which a sample no longer has" % key)
        check(spec, "sample." + key)
    for kind, spec in LEGACY_ANALOG["event_bodies"].items():
        if kind not in kinds:
            fail("frozen analog profile describes %s, which is no longer an event kind" % kind)
        check(spec, kind)


def base_of(spec):
    return spec[:-1] if spec.endswith("?") else spec


def check_specs(enums, kinds):
    def check(spec, where):
        base = base_of(spec)
        if base.startswith("const:"):
            json.loads(base[len("const:"):])
        elif base.startswith(("enum:", "arr:enum:")):
            if base.split(":")[-1] not in enums:
                fail("unknown enum in %s: %s" % (where, spec))
        elif base.startswith(("ref:", "arr:ref:")):
            if base.split(":")[-1] not in OBJECTS:
                fail("unknown object in %s: %s" % (where, spec))
        elif base.startswith("arr:"):
            if base[len("arr:"):] not in PRIMITIVES:
                fail("unknown array item type in %s: %s" % (where, spec))
        elif base not in PRIMITIVES:
            fail("unknown type in %s: %s" % (where, spec))

    for name, entry in OBJECTS.items():
        for key, spec in entry["fields"].items():
            check(spec, name + "." + key)
        for key in entry.get("optional", []):
            if key not in entry["fields"]:
                fail("optional field %s.%s is not a field" % (name, key))
        for rule in entry.get("rules", []):
            if rule not in RULES:
                fail("unknown rule %s on %s" % (rule, name))
    for kind, record in kinds.items():
        for key, spec in record["fields"].items():
            check(spec, kind + "." + key)
        for rule in record["rules"]:
            if rule not in RULES:
                fail("unknown rule %s on record %s" % (rule, kind))


def spec_schema(spec):
    nullable = spec.endswith("?")
    base = base_of(spec)
    if base.startswith("const:"):
        schema = {"const": json.loads(base[len("const:"):])}
    elif base.startswith("arr:enum:"):
        schema = {"type": "array", "items": {"$ref": "#/$defs/enum_" + base[len("arr:enum:"):]}, "uniqueItems": True}
    elif base.startswith("arr:ref:"):
        schema = {"type": "array", "items": {"$ref": "#/$defs/" + base[len("arr:ref:"):]}}
    elif base.startswith("arr:"):
        schema = {"type": "array", "items": json.loads(json.dumps(PRIMITIVES[base[len("arr:"):]][0]))}
    elif base.startswith("enum:"):
        schema = {"$ref": "#/$defs/enum_" + base[len("enum:"):]}
    elif base.startswith("ref:"):
        schema = {"$ref": "#/$defs/" + base[len("ref:"):]}
    else:
        schema = json.loads(json.dumps(PRIMITIVES[base][0]))
    if nullable:
        return {"anyOf": [{"type": "null"}, schema]}
    return schema


def object_schema(entry, enums):
    fields = entry["fields"]
    optional = set(entry.get("optional", []))
    schema = OrderedDict()
    schema["type"] = "object"
    if entry.get("description"):
        schema["description"] = entry["description"]
    schema["required"] = [key for key in fields if key not in optional]
    schema["properties"] = OrderedDict((key, spec_schema(spec)) for key, spec in fields.items())
    schema["additionalProperties"] = bool(entry.get("additional_fields", False))
    fragments = []
    for rule in entry.get("rules", []):
        fragments.extend(rule_fragments(rule, enums))
    if fragments:
        schema["allOf"] = fragments
    return schema


def referenced(specs):
    enum_names, object_names = set(), set()
    stack = list(specs)
    while stack:
        base = base_of(stack.pop())
        if base.startswith(("enum:", "arr:enum:")):
            enum_names.add(base.split(":")[-1])
        elif base.startswith(("ref:", "arr:ref:")):
            name = base.split(":")[-1]
            if name not in object_names:
                object_names.add(name)
                stack.extend(OBJECTS[name]["fields"].values())
    return enum_names, object_names


def defs_for(specs, enums):
    enum_names, object_names = referenced(specs)
    defs = OrderedDict()
    for name in sorted(enum_names):
        defs["enum_" + name] = {"enum": enums[name]}
    for name in OBJECTS:
        if name in object_names:
            defs[name] = object_schema(OBJECTS[name], enums)
    return defs


def record_schema(kinds, enums):
    specs = []
    for record in kinds.values():
        specs.extend(record["fields"].values())
    defs = defs_for(specs, enums)
    defs["enum_record_kind"] = {"enum": enums["record_kind"]}
    for kind, record in kinds.items():
        entry = OrderedDict([("description", record["description"]), ("fields", record["fields"]),
                             ("rules", record["rules"])])
        defs["record_" + kind] = object_schema(entry, enums)
    schema = OrderedDict()
    schema["$schema"] = DRAFT
    schema["$id"] = "urn:localt:schema:%s:record" % PAYLOAD_SCHEMA
    schema["title"] = "LocalT hydroponics record (%s)" % PAYLOAD_SCHEMA
    schema["description"] = (
        "One message on localt/v1/nodes/<node_id>/records (QoS 0, not retained, delivery_mode live_only), generated "
        "by tools/gen_schemas.py from the firmware sources. A conforming parser must additionally reject NaN/Infinity "
        "tokens and duplicate object keys, check every decimal-string counter against 18446744073709551615, enforce "
        "max_bytes per kind and apply the parser-only rules listed in registry.json.")
    schema["type"] = "object"
    schema["required"] = ["kind"]
    schema["properties"] = OrderedDict([("kind", {"$ref": "#/$defs/enum_record_kind"})])
    schema["allOf"] = [
        {"if": {"properties": {"kind": {"const": kind}}, "required": ["kind"]}, "then": {"$ref": "#/$defs/record_" + kind}}
        for kind in kinds
    ]
    schema["$defs"] = defs
    return schema


def standalone_schema(name, urn, title, enums):
    defs = defs_for(["ref:" + name], enums)
    root = defs.pop(name)
    schema = OrderedDict([("$schema", DRAFT), ("$id", "urn:localt:schema:" + urn), ("title", title)])
    schema.update(root)
    if defs:
        schema["$defs"] = defs
    return schema


def build_registry(enums, kinds, limits, versions, delivery):
    sources = sorted({rel(path) for _, path, _, _ in NAME_TABLES} | {rel(path) for path, _ in LITERALS}
                     | {rel(CORE / name) for name in ("hc_records.h", "hc_live.h", "hc_config.h", "hc_ledger.h",
                                                       "hc_inventory.h")}
                     | {rel(APP / "app_config.h")})
    registry = OrderedDict()
    registry["registry_format"] = 2
    registry["payload_schema"] = PAYLOAD_SCHEMA
    registry["delivery_mode"] = DELIVERY_MODE
    registry["transport_schema_version"] = versions["transport_schema_version"]
    registry["config_format_version"] = versions["config_format_version"]
    registry["ledger_format_version"] = versions["ledger_format_version"]
    registry["generated_by"] = "tools/gen_schemas.py"
    registry["sources"] = sources
    registry["identity"] = OrderedDict([
        ("dedup_key", ["node_id", "boot_id", "record_seq"]),
        ("node_id", "stable identity: lt-<12 hex digits of the factory Wi-Fi station MAC>; sim-<mac> for the "
                    "simulation build; independent of the hostname"),
        ("boot_id", "128 random bits per boot, 32 lowercase hexadecimal characters"),
        ("record_seq", "unsigned 64-bit counter of the records this boot handed to the MQTT client (samples and "
                       "events share it), starting at 1, serialized as a decimal string; store it in an exact type "
                       "such as NUMERIC(20,0), never a signed BIGINT cast"),
        ("immutability", "a record's bytes never change; the same key with different bytes is a conflict"),
        ("sequence_gaps", "a gap in record_seq within one boot means a record was lost in transit (QoS 0) or its "
                          "publication failed. A period in which nothing could be published (logging disabled, broker "
                          "unavailable, sample no longer fresh) consumes no record_seq. Neither is ever replayed."),
    ])
    registry["delivery"] = OrderedDict([
        ("mode", DELIVERY_MODE),
        ("sample_max_publish_delay_ms", delivery["sample_max_publish_delay_ms"]),
        ("collector_status_stale_ms", delivery["collector_status_stale_ms"]),
        ("rules", [
            "records are published at QoS 0, not retained, when they are created; the node keeps no backlog and "
            "never retries, replays or backfills",
            "a sample is built only while PC logging is enabled and the broker is connected, from an acquisition cycle "
            "newer than the previous sample, and is discarded if it cannot be handed to the broker within "
            "sample_max_publish_delay_ms; it is never re-stamped as fresh",
            "events are published only while connected; events and samples pending in RAM are cleared on every "
            "connection change",
            "the node does not subscribe to /ack and never waits for an acknowledgement from this profile's collector",
            "a missing stretch of records is an expected coverage gap, not an error; a (re)started collector stores "
            "what it receives from then on and never requests node history",
            "collector readiness is reported by the node only from a fresh collector_status heartbeat (younger than "
            "collector_status_stale_ms by node monotonic time); a broker connection alone is never shown as data "
            "saved. Readiness never gates local control or manual outputs",
            "the retained /meta carries this boot's facts and the current bottle and output-ownership state is in "
            "every sample: present state, not a replay of missed transactions",
        ]),
    ])
    registry["topics"] = OrderedDict([
        ("root", "localt/v1/nodes/<node_id>"),
        ("records", OrderedDict([("direction", "node_to_collector"), ("qos", 0), ("retained", False),
                                 ("delivery_mode", DELIVERY_MODE),
                                 ("schema", "localt.hydroponics.v1.record.schema.json")])),
        ("availability", OrderedDict([("direction", "node_and_broker_last_will"), ("qos", 1), ("retained", True),
                                      ("schema", "localt.hydroponics.v1.availability.schema.json")])),
        ("meta", OrderedDict([("direction", "node_to_observers"), ("qos", 1), ("retained", True),
                              ("schema", "localt.hydroponics.v1.meta.schema.json")])),
        ("health", OrderedDict([("direction", "node_to_observers"), ("qos", 0), ("retained", False),
                                ("schema", "localt.hydroponics.v1.health.schema.json")])),
        ("collector_status", OrderedDict([("topic", COLLECTOR_STATUS_TOPIC), ("direction", "collector_to_nodes"),
                                          ("qos", 0), ("retained", False), ("recommended_period_ms", 5000),
                                          ("stale_after_ms", delivery["collector_status_stale_ms"]),
                                          ("schema", "localt.v1.collector-status.schema.json"),
                                          ("meaning", "the collector and its database are ready to store fresh "
                                                      "records; diagnostic only")])),
        ("ack", OrderedDict([("subscribed", False),
                             ("note", "not used by the live_only profile; other LocalT profiles keep their own "
                                      "acknowledgement contract unchanged")])),
        ("commands", OrderedDict([("subscribed", False),
                                  ("note", "PC-to-node actuation is not part of this firmware version")])),
    ])
    registry["limits"] = OrderedDict(list(limits.items()) + [("u64_max", str(U64_MAX))])
    registry["type_codes"] = OrderedDict((name, description) for name, (_, description) in PRIMITIVES.items())
    registry["type_syntax"] = TYPE_SYNTAX
    rules = OrderedDict()
    for name, (in_schema, text) in RULES.items():
        applies = [obj for obj, entry in OBJECTS.items() if name in entry.get("rules", [])]
        applies += ["record:" + kind for kind, record in kinds.items() if name in record["rules"]]
        rules[name] = OrderedDict([("expressed_in_json_schema", in_schema), ("applies_to", applies), ("text", text)])
    registry["rules"] = rules
    registry["measurements"] = MEASUREMENTS
    registry["actuators"] = ACTUATORS
    registry["record_kinds"] = kinds
    registry["reserved_event_kinds"] = OrderedDict([
        ("kinds", RESERVED_EVENT_KINDS),
        ("note", "named by earlier firmware (telemetry journal records and the boot record); never published by the "
                 "live_only profile"),
    ])
    registry["objects"] = OBJECTS
    registry["enums"] = enums
    # Historical records keep their meaning: see LEGACY_ANALOG.
    registry["legacy_profiles"] = OrderedDict([("analog_adc_v1", LEGACY_ANALOG)])
    registry["informational_reason_codes"] = OrderedDict([
        ("note", "reason fields also carry dose_check, stop_reason, alarm, channel_quality, action_kind and "
                 "volume_basis names; this list is informational, not a closed set"),
        ("engine", ENGINE_REASON_CODES),
        ("control", CONTROL_REASON_CODES),
    ])
    return registry


def dumps(value):
    return (json.dumps(value, indent=2, ensure_ascii=False) + "\n").encode("utf-8")


SCHEMA_FILES = [
    "localt.hydroponics.v1.record.schema.json",
    "localt.hydroponics.v1.availability.schema.json",
    "localt.hydroponics.v1.meta.schema.json",
    "localt.hydroponics.v1.health.schema.json",
    "localt.v1.collector-status.schema.json",
]


def planned_outputs():
    check_literals()
    enums = build_enums()
    limits = OrderedDict([
        ("sample_json_max_bytes", constant(CORE / "hc_records.h", "kMaxSampleJson")),
        ("event_json_max_bytes", constant(CORE / "hc_records.h", "kMaxEventJson")),
        # /meta and /health are formatted in a buffer of kMaxRecordJson (= kMaxSampleJson) bytes.
        ("status_json_max_bytes", constant(CORE / "hc_records.h", "kMaxSampleJson")),
        ("collector_status_max_bytes", constant(CORE / "hc_live.h", "kCollectorStatusMaxJson")),
    ])
    versions = {
        "transport_schema_version": constant(CORE / "hc_records.h", "kSchemaVersion"),
        "config_format_version": constant(CORE / "hc_config.h", "kConfigFormatVersion"),
        "ledger_format_version": constant(CORE / "hc_ledger.h", "kLedgerFormatVersion"),
    }
    delivery = {
        "sample_max_publish_delay_ms": constant(APP / "app_config.h", "kSampleMaxPublishDelayMs"),
        "collector_status_stale_ms": constant(CORE / "hc_live.h", "kCollectorStaleMs"),
    }
    OBJECTS.clear()
    define_objects()
    kinds = build_record_kinds(enums, limits)
    check_specs(enums, kinds)
    check_legacy(enums, kinds)

    documents = OrderedDict()
    documents["registry.json"] = dumps(build_registry(enums, kinds, limits, versions, delivery))
    documents[SCHEMA_FILES[0]] = dumps(record_schema(kinds, enums))
    documents[SCHEMA_FILES[1]] = dumps(standalone_schema(
        "availability", PAYLOAD_SCHEMA + ":availability", "LocalT hydroponics node availability", enums))
    documents[SCHEMA_FILES[2]] = dumps(standalone_schema(
        "meta", PAYLOAD_SCHEMA + ":meta", "LocalT hydroponics node metadata", enums))
    documents[SCHEMA_FILES[3]] = dumps(standalone_schema(
        "health", PAYLOAD_SCHEMA + ":health", "LocalT hydroponics node health", enums))
    documents[SCHEMA_FILES[4]] = dumps(standalone_schema(
        "collector_status", "localt.v1:collector-status", "LocalT collector readiness heartbeat", enums))

    files = OrderedDict()
    for name, data in documents.items():
        files[DOCS / name] = data
    files[PC / "localt_hydro" / "registry.json"] = documents["registry.json"]
    for name in SCHEMA_FILES:
        files[PC / "schemas" / name] = documents[name]
    fixtures = DOCS / "fixtures"
    for path in sorted(fixtures.rglob("*.json")):
        files[PC / "fixtures" / path.relative_to(fixtures)] = path.read_bytes()
    return files


def retired_files(files):
    """Schema and fixture copies that are no longer generated (for example the retired ACK schema)."""
    candidates = []
    for folder, pattern in ((DOCS, "*.schema.json"), (PC / "schemas", "*.schema.json"), (PC / "fixtures", "**/*.json")):
        if folder.exists():
            candidates.extend(folder.glob(pattern))
    return sorted(path for path in set(candidates) if path not in files)


def main():
    parser = argparse.ArgumentParser(description="Generate the localt.hydroponics.v1 registry and JSON schemas.")
    parser.add_argument("--check", action="store_true", help="verify that every output is up to date")
    args = parser.parse_args()

    files = planned_outputs()
    stale = [path for path, data in files.items() if not path.exists() or path.read_bytes() != data]
    extra = retired_files(files)
    if args.check:
        for path in stale:
            print("stale: " + rel(path))
        for path in extra:
            print("retired: " + rel(path))
        print("%d outputs checked: %s" % (len(files), "up to date" if not (stale or extra) else "OUT OF DATE"))
        return 1 if (stale or extra) else 0
    for path in stale:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(files[path])
        print("wrote " + rel(path))
    for path in extra:
        path.unlink()
        print("removed " + rel(path))
    print("%d outputs: %d written, %d removed" % (len(files), len(stale), len(extra)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
