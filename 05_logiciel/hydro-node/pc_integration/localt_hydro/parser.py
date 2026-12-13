"""Strict, dependency-free parser for LocalT hydroponics messages (localt.hydroponics.v1, live_only).

Validation is driven by registry.json, which tools/gen_schemas.py generates from the firmware
sources, so this parser accepts exactly the structure the firmware serializers emit. The JSON
Schemas in ../schemas express the same structure; the parser additionally enforces the rules a
JSON Schema cannot (exact 64-bit ranges, NaN/Infinity and duplicate keys, cross-object checks).

Delivery profile live_only: a node publishes each record once, at QoS 0, when it is created, and
keeps no backlog. This profile has no application ACK. A collector announces that it is ready to
store fresh records with the small heartbeat built by build_collector_status().

Typed values: decimal-string counters become int, JSON numbers become decimal.Decimal (never
float), JSON null stays None. The original payload bytes are kept unchanged for archival.

Two acquisition profiles share localt.hydroponics.v1. Records from firmware revision 7 on carry the
PHEC instrument (five channels of one Modbus frame). Earlier records carry the analog ADC
acquisition; registry.json keeps their definitions FROZEN under legacy_profiles.analog_adc_v1, and
such a record is validated with them and marked Record.profile == "analog_adc_v1", so an archive
re-read later keeps its original meaning instead of being refused or reinterpreted.
"""

from __future__ import annotations

import hashlib
import json
import re
from dataclasses import dataclass
from decimal import Decimal
from pathlib import Path
from typing import Any, Callable, Dict, List, Mapping, Optional, Tuple

PAYLOAD_SCHEMA = "localt.hydroponics.v1"
DELIVERY_MODE = "live_only"
COLLECTOR_STATUS_TOPIC = "localt/v1/collector/status"
STATUS_MESSAGES = ("availability", "meta", "health")
REGISTRY_FORMAT = 2
U64_MAX = 18446744073709551615
I64_MIN = -(2 ** 63)
I64_MAX = 2 ** 63 - 1
REGISTRY_PATH = Path(__file__).with_name("registry.json")
CURRENT_PROFILE = "current"
ANALOG_PROFILE = "analog_adc_v1"

_DECIMAL = re.compile(r"0|[1-9][0-9]*")
_IDENTIFIER = re.compile(r"[A-Za-z0-9._-]{1,64}")
_NODE_ID = re.compile(r"[A-Za-z0-9][A-Za-z0-9_-]{0,63}")
_BOOT_ID = re.compile(r"[0-9a-f]{32}")
_KIND = re.compile(r"[a-z][a-z0-9_]{0,31}")
_SECRET_KEY = re.compile(r"(^|_)(pass(word|phrase)?|secret|token|psk|credentials?)($|_)", re.IGNORECASE)
_BOTTLE_SLOTS = ["bottle-1", "bottle-2", "bottle-3", "bottle-4"]

_INTEGER_RANGES = {
    "u32": (0, 4294967295),
    "u16": (0, 65535),
    "u8": (0, 255),
    "i64": (I64_MIN, I64_MAX),
    "period_ms": (100, 600000),
}


class RecordError(ValueError):
    """A payload that does not satisfy the contract. `code` is stable; `path` locates the value."""

    def __init__(self, code: str, path: str = "$", detail: str = "") -> None:
        message = "%s at %s" % (code, path)
        if detail:
            message += ": " + detail
        super().__init__(message)
        self.code = code
        self.path = path
        self.detail = detail


def _join(path: str, key: str) -> str:
    return "%s.%s" % (path, key)


# ---------------------------------------------------------------------------
# Cross-field rules (names match registry.json "rules")
# ---------------------------------------------------------------------------
def _rule_time_validity(raw: Mapping[str, Any], path: str) -> None:
    if raw.get("time_valid") is True:
        if raw.get("utc_ms") is None:
            raise RecordError("valid_time_without_utc", _join(path, "utc_ms"))
        if raw.get("quality") not in ("synced", "holdover"):
            raise RecordError("valid_time_quality", _join(path, "quality"))
        return
    for key in ("utc_ms", "source", "sync_age_ms", "uncertainty_ms"):
        if raw.get(key) is not None:
            code = "utc_without_valid_time" if key == "utc_ms" else "time_detail_without_valid_time"
            raise RecordError(code, _join(path, key))


def _rule_mono_ordering(raw: Mapping[str, Any], path: str) -> None:
    start, mid, end = (int(raw[key]) for key in ("mono_start_us", "mono_mid_us", "mono_end_us"))
    if not start <= mid <= end:
        raise RecordError("mono_order", path, "start %d, mid %d, end %d" % (start, mid, end))


def _rule_measurement_quality(raw: Mapping[str, Any], path: str) -> None:
    """A PHEC channel: usable only with quality ok or at_full_scale; never a value without it."""
    usable = raw["quality"] in ("ok", "at_full_scale")
    if not usable:
        if raw["value"] is not None:
            raise RecordError("value_without_usable_quality", _join(path, "value"))
        if raw["valid"]:
            raise RecordError("valid_without_usable_quality", _join(path, "valid"))
    if raw["valid"]:
        for key in ("value", "age_ms"):
            if raw[key] is None:
                raise RecordError("valid_measurement_incomplete", _join(path, key))
        if raw["reason"] is not None:
            raise RecordError("valid_measurement_with_reason", _join(path, "reason"))
    elif raw["reason"] is None:
        raise RecordError("invalid_measurement_without_reason", _join(path, "reason"))


def _rule_sensor_fault_variant(raw: Mapping[str, Any], path: str) -> None:
    """The fault stop of a session names the gates; a channel outage names its channel."""
    if raw["dosing_stopped"]:
        for key in ("link_state", "ph_gate", "ec_gate", "interrupted_action_id"):
            if key not in raw:
                raise RecordError("missing_field", _join(path, key))
        return
    for key in ("sensor_instance", "unusable_for_ms"):
        if key not in raw:
            raise RecordError("missing_field", _join(path, key))
    if raw["sensor_instance"] is None:
        raise RecordError("channel_fault_without_channel", _join(path, "sensor_instance"))


# The analog profile's rules, unchanged since revision 6 (registry legacy_profiles).
def _rule_analog_measurement_quality(raw: Mapping[str, Any], path: str) -> None:
    quality = raw["quality"]
    if quality != "ok":
        for key in ("value", "filtered_value"):
            if raw[key] is not None:
                raise RecordError("value_without_ok_quality", _join(path, key))
        if raw["valid"]:
            raise RecordError("valid_without_ok_quality", _join(path, "valid"))
    if raw["valid"]:
        for key in ("value", "mono_us", "age_ms"):
            if raw[key] is None:
                raise RecordError("valid_measurement_incomplete", _join(path, key))
        if raw["reason"] is not None:
            raise RecordError("valid_measurement_with_reason", _join(path, "reason"))
    elif raw["reason"] is None:
        raise RecordError("invalid_measurement_without_reason", _join(path, "reason"))
    if quality == "disabled_in_configuration" and (raw["mono_us"] is not None or raw["age_ms"] is not None):
        raise RecordError("disabled_channel_with_time", path)


def _rule_analog_ec_temperature_provenance(raw: Mapping[str, Any], path: str) -> None:
    if raw["basis"] != "ec25_assumed_temperature" and raw["assumed_temperature_c"] is not None:
        raise RecordError("temperature_without_compensation_basis", _join(path, "assumed_temperature_c"))


def _rule_sample_context(raw: Mapping[str, Any], path: str) -> None:
    present = raw["config_revision"] is not None
    if (raw["revisions"] is not None) != present or (raw["control"]["targets"] is not None) != present:
        raise RecordError("inconsistent_sample_context", path)


def _rule_sample_live_state(raw: Mapping[str, Any], path: str) -> None:
    keys = ("output_owner", "output_generation", "schedules_suspended", "ec_loop_enabled", "ph_loop_enabled")
    present = [raw[key] is not None for key in keys]
    if any(present) and not all(present):
        raise RecordError("inconsistent_live_state", path)


def _rule_water_additions(raw: Mapping[str, Any], path: str) -> None:
    if (raw["water"] is None) != (raw["additions_estimated"] is None):
        raise RecordError("inconsistent_water_additions", path)


def _rule_measurement_freshness(raw: Mapping[str, Any], path: str) -> None:
    max_age = raw["acquisition"]["max_input_age_ms"]
    for key, channel in raw["measurements"].items():
        if channel["valid"] and (max_age is None or channel["age_ms"] > max_age):
            raise RecordError("stale_measurement_marked_valid", "%s.measurements.%s" % (path, key))


def _rule_inventory_quantity(raw: Mapping[str, Any], path: str) -> None:
    if raw["basis"] == "unknown":
        for key in ("remaining_ml", "saved_remaining_ml"):
            if raw[key] is not None:
                raise RecordError("unknown_quantity_with_value", _join(path, key))
    if raw["remaining_ml"] is None:
        for key in ("low", "empty"):
            if raw[key]:
                raise RecordError("low_or_empty_without_quantity", _join(path, key))
    # The explicit level is the controller's own judgement, so it must agree
    # with the quantity it was computed from. "unknown" is a state of its own:
    # it is never reported as "ok", and never as an empty bottle.
    level = raw.get("level_state")
    if level is not None:
        if raw["remaining_ml"] is None:
            if level != "unknown":
                raise RecordError("level_state_without_quantity", _join(path, "level_state"), str(level))
        else:
            expected = "empty" if raw["empty"] else ("low" if raw["low"] else "ok")
            if level != expected:
                raise RecordError("level_state_disagrees_with_quantity", _join(path, "level_state"),
                                  "%s != %s" % (level, expected))


def _rule_inventory_slots(raw: Mapping[str, Any], path: str) -> None:
    ids = [bottle.get("id") for bottle in raw["bottles"]]
    if ids != _BOTTLE_SLOTS:
        raise RecordError("inventory_slot_order", _join(path, "bottles"), ", ".join(str(item) for item in ids))


def _rule_no_secrets(raw: Mapping[str, Any], path: str) -> None:
    def walk(node: Any, where: str) -> None:
        if isinstance(node, dict):
            for key, value in node.items():
                here = _join(where, key)
                if _SECRET_KEY.search(key) and not isinstance(value, bool) and value is not None:
                    raise RecordError("secret_in_record", here)
                walk(value, here)
        elif isinstance(node, list):
            for index, item in enumerate(node):
                walk(item, "%s[%d]" % (where, index))

    walk(raw.get("effective"), _join(path, "effective"))


_RULES: Dict[str, Callable[[Mapping[str, Any], str], None]] = {
    "time_validity": _rule_time_validity,
    "mono_ordering": _rule_mono_ordering,
    "measurement_quality": _rule_measurement_quality,
    "sensor_fault_variant": _rule_sensor_fault_variant,
    "analog_measurement_quality": _rule_analog_measurement_quality,
    "analog_ec_temperature_provenance": _rule_analog_ec_temperature_provenance,
    "sample_context": _rule_sample_context,
    "sample_live_state": _rule_sample_live_state,
    "water_additions": _rule_water_additions,
    "measurement_freshness": _rule_measurement_freshness,
    "inventory_quantity": _rule_inventory_quantity,
    "inventory_slots": _rule_inventory_slots,
    "no_secrets": _rule_no_secrets,
}


# ---------------------------------------------------------------------------
# Registry
# ---------------------------------------------------------------------------
class LegacyProfile:
    """A frozen earlier acquisition profile: its own enums and objects over today's."""

    def __init__(self, name: str, data: Mapping[str, Any], current_enums: Mapping[str, frozenset]) -> None:
        missing = sorted(rule for rule in data["rules"] if rule not in _RULES)
        if missing:
            raise ValueError("parser has no implementation for %s rules: %s" % (name, ", ".join(missing)))
        self.name = name
        self.discriminator_path = data["discriminator"]["path"].split(".")
        self.discriminator_value = data["discriminator"]["value"]
        self.enums = dict(current_enums)
        self.enums.update({key: frozenset(values) for key, values in data["enums"].items()})
        self.objects = data["objects"]
        self.sample_fields = data["sample_fields"]
        self.event_bodies = data["event_bodies"]

    def matches(self, document: Mapping[str, Any]) -> bool:
        node: Any = document
        for part in self.discriminator_path:
            if not isinstance(node, dict) or part not in node:
                return False
            node = node[part]
        return node == self.discriminator_value


class Registry:
    """The generated contract: enumerations, objects, record kinds, limits, delivery and rules."""

    def __init__(self, data: Mapping[str, Any]) -> None:
        if data.get("registry_format") != REGISTRY_FORMAT:
            raise ValueError("unsupported registry_format %r" % data.get("registry_format"))
        if data.get("payload_schema") != PAYLOAD_SCHEMA:
            raise ValueError("registry describes %r, not %s" % (data.get("payload_schema"), PAYLOAD_SCHEMA))
        if data.get("delivery_mode") != DELIVERY_MODE:
            raise ValueError("registry describes delivery mode %r, not %s" % (data.get("delivery_mode"), DELIVERY_MODE))
        missing = sorted(name for name in data["rules"] if name not in _RULES)
        if missing:
            raise ValueError("parser has no implementation for rules: " + ", ".join(missing))
        self.data = data
        self.enums = {name: frozenset(values) for name, values in data["enums"].items()}
        self.objects = data["objects"]
        self.legacy = {name: LegacyProfile(name, profile, self.enums)
                       for name, profile in data.get("legacy_profiles", {}).items()}
        self.kinds = data["record_kinds"]
        self.limits = data["limits"]
        self.delivery = data["delivery"]

    @classmethod
    def load(cls, path: Path = REGISTRY_PATH) -> "Registry":
        with open(str(path), "rb") as handle:
            return cls(json.loads(handle.read().decode("utf-8")))

    @property
    def record_max_bytes(self) -> int:
        return max(self.limits["sample_json_max_bytes"], self.limits["event_json_max_bytes"])

    @property
    def status_max_bytes(self) -> int:
        return self.limits["status_json_max_bytes"]


_default_registry: Optional[Registry] = None


def default_registry() -> Registry:
    global _default_registry
    if _default_registry is None:
        _default_registry = Registry.load()
    return _default_registry


# ---------------------------------------------------------------------------
# JSON loading
# ---------------------------------------------------------------------------
def _reject_constant(token: str) -> Any:
    raise RecordError("non_finite_number", "$", token)


def _unique_object(pairs: List[Tuple[str, Any]]) -> Dict[str, Any]:
    result: Dict[str, Any] = {}
    for key, value in pairs:
        if key in result:
            raise RecordError("duplicate_key", "$", key)
        result[key] = value
    return result


def load_json(payload: bytes, max_bytes: int) -> Dict[str, Any]:
    """Bounded, strict JSON object loading: UTF-8 only, no NaN/Infinity, no duplicate keys."""
    if isinstance(payload, str):
        raise TypeError("payload must be the bytes received from MQTT, not str")
    data = bytes(payload)
    if len(data) > max_bytes:
        raise RecordError("too_large", "$", "%d bytes > %d" % (len(data), max_bytes))
    try:
        text = data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise RecordError("invalid_utf8", "$", str(exc))
    try:
        document = json.loads(text, parse_float=Decimal, parse_constant=_reject_constant,
                              object_pairs_hook=_unique_object)
    except RecordError:
        raise
    except ValueError as exc:
        raise RecordError("invalid_json", "$", str(exc))
    if not isinstance(document, dict):
        raise RecordError("not_an_object")
    return document


# ---------------------------------------------------------------------------
# Registry-driven validation
# ---------------------------------------------------------------------------
class _Validator:
    def __init__(self, registry: Registry, profile: Optional[LegacyProfile] = None) -> None:
        self.registry = registry
        self.enums = profile.enums if profile is not None else registry.enums
        self.objects = dict(registry.objects)
        if profile is not None:
            self.objects.update(profile.objects)

    def value(self, spec: str, value: Any, path: str) -> Any:
        nullable = spec.endswith("?")
        base = spec[:-1] if nullable else spec
        if value is None:
            if nullable or base == "null":
                return None
            raise RecordError("null_not_allowed", path)
        if base == "null":
            raise RecordError("expected_null", path)
        if base.startswith("const:"):
            expected = json.loads(base[len("const:"):])
            if type(value) is not type(expected) or value != expected:
                raise RecordError("unexpected_value", path, "expected %s" % base[len("const:"):])
            return value
        if base.startswith("arr:"):
            if not isinstance(value, list):
                raise RecordError("expected_array", path)
            item_spec = base[len("arr:"):]
            items = []
            seen = set()
            for index, item in enumerate(value):
                item_path = "%s[%d]" % (path, index)
                items.append(self.value(item_spec, item, item_path))
                if item_spec.startswith("enum:"):
                    if item in seen:
                        raise RecordError("duplicate_item", item_path, str(item))
                    seen.add(item)
            return items
        if base.startswith("enum:"):
            name = base[len("enum:"):]
            if not isinstance(value, str) or value not in self.enums[name]:
                raise RecordError("unknown_enum_value", path, "%r is not in %s" % (value, name))
            return value
        if base.startswith("ref:"):
            return self.object(base[len("ref:"):], value, path)
        return self.primitive(base, value, path)

    def primitive(self, base: str, value: Any, path: str) -> Any:
        if base in ("u64s", "u64s+"):
            if not isinstance(value, str) or _DECIMAL.fullmatch(value) is None:
                raise RecordError("expected_decimal_string", path)
            number = int(value)
            if number > U64_MAX:
                raise RecordError("u64_out_of_range", path)
            if base == "u64s+" and number == 0:
                raise RecordError("zero_not_allowed", path)
            return number
        if base in _INTEGER_RANGES:
            if isinstance(value, bool) or not isinstance(value, int):
                raise RecordError("expected_integer", path)
            low, high = _INTEGER_RANGES[base]
            if not low <= value <= high:
                raise RecordError("integer_out_of_range", path)
            return value
        if base in ("num", "num+"):
            if isinstance(value, bool) or not isinstance(value, (int, Decimal)):
                raise RecordError("expected_number", path)
            number = Decimal(value)
            if not number.is_finite():
                raise RecordError("non_finite_number", path)
            if base == "num+" and number < 0:
                raise RecordError("negative_not_allowed", path)
            return number
        if base == "bool":
            if not isinstance(value, bool):
                raise RecordError("expected_boolean", path)
            return value
        if base in ("text", "short_text", "code", "id", "node_id", "boot_id"):
            if not isinstance(value, str):
                raise RecordError("expected_string", path)
            if base == "text" and not 1 <= len(value) <= 512:
                raise RecordError("string_length", path)
            if base == "short_text" and not (value and len(value.encode("utf-8")) <= 47):
                raise RecordError("string_length", path)
            if base == "code" and len(value.encode("utf-8")) > 47:
                raise RecordError("string_length", path)
            if base == "id" and _IDENTIFIER.fullmatch(value) is None:
                raise RecordError("invalid_identifier", path)
            if base == "node_id" and _NODE_ID.fullmatch(value) is None:
                raise RecordError("invalid_node_id", path)
            if base == "boot_id" and _BOOT_ID.fullmatch(value) is None:
                raise RecordError("invalid_boot_id", path)
            return value
        if base == "obj":
            if not isinstance(value, dict):
                raise RecordError("expected_object", path)
            return value
        raise RecordError("registry_type_unsupported", path, base)

    def object(self, name: str, value: Any, path: str) -> Dict[str, Any]:
        entry = self.objects[name]
        return self.fields(entry["fields"], value, path, optional=entry.get("optional", ()),
                           rules=entry.get("rules", ()), additional=entry.get("additional_fields", False))

    def fields(self, fields: Mapping[str, str], value: Any, path: str, optional=(), rules=(),
               additional: bool = False) -> Dict[str, Any]:
        if not isinstance(value, dict):
            raise RecordError("expected_object", path)
        if not additional:
            for key in value:
                if key not in fields:
                    raise RecordError("unexpected_field", _join(path, key))
        for key in fields:
            if key not in value and key not in optional:
                raise RecordError("missing_field", _join(path, key))
        converted: Dict[str, Any] = {}
        for key, spec in fields.items():
            if key in value:
                converted[key] = self.value(spec, value[key], _join(path, key))
        for rule in rules:
            _RULES[rule](value, path)
        return converted


# ---------------------------------------------------------------------------
# Records
# ---------------------------------------------------------------------------
@dataclass(frozen=True)
class RecordKey:
    """The stable record identity (node_id, boot_id, record_seq)."""

    node_id: str
    boot_id: str
    record_seq: int

    def __str__(self) -> str:
        return "%s/%s/%d" % (self.node_id, self.boot_id, self.record_seq)


@dataclass(frozen=True)
class Envelope:
    """Identity-level view: enough to archive raw bytes and deduplicate."""

    key: RecordKey
    kind: str
    payload_schema: Optional[str]
    payload: bytes
    sha256: str


@dataclass(frozen=True)
class Record:
    """A fully validated localt.hydroponics.v1 record."""

    key: RecordKey
    kind: str
    category: str  # "sample", "engine" or "system"
    payload: bytes
    sha256: str
    fields: Dict[str, Any]
    document: Dict[str, Any]
    # "current", or the frozen earlier profile the record was validated with ("analog_adc_v1").
    profile: str = CURRENT_PROFILE

    @property
    def is_sample(self) -> bool:
        return self.category == "sample"

    @property
    def measurement_source(self) -> Optional[str]:
        """Sample records: phec_modbus_rtu, phec_simulated or analog_adc_v1; None for events."""
        if not self.is_sample:
            return None
        return ANALOG_PROFILE if self.profile == ANALOG_PROFILE else self.fields["acquisition"]["source"]

    @property
    def firmware_version(self) -> str:
        return self.fields["firmware_version"]

    @property
    def build_id(self) -> str:
        return self.fields["build_id"]

    @property
    def simulated(self) -> bool:
        return self.fields["simulated"]

    @property
    def config_revision(self) -> Optional[int]:
        return self.fields["config_revision"]

    @property
    def time(self) -> Dict[str, Any]:
        return self.fields["time"]

    @property
    def body(self) -> Optional[Dict[str, Any]]:
        return None if self.is_sample else self.fields[self.kind]


def _envelope_from(document: Dict[str, Any], data: bytes, registry: Registry) -> Envelope:
    validator = _Validator(registry)
    for key, spec in (("schema_version", "const:1"), ("node_id", "node_id"), ("boot_id", "boot_id"),
                      ("record_seq", "u64s+")):
        if key not in document:
            raise RecordError("missing_field", _join("$", key))
        validator.value(spec, document[key], _join("$", key))
    kind = document.get("kind")
    if not isinstance(kind, str) or _KIND.fullmatch(kind) is None:
        raise RecordError("invalid_kind", "$.kind")
    payload_schema = document.get("payload_schema")
    if payload_schema is not None and not isinstance(payload_schema, str):
        raise RecordError("expected_string", "$.payload_schema")
    key = RecordKey(document["node_id"], document["boot_id"], int(document["record_seq"]))
    return Envelope(key, kind, payload_schema, data, hashlib.sha256(data).hexdigest())


def parse_envelope(payload: bytes, registry: Optional[Registry] = None,
                   max_bytes: Optional[int] = None) -> Envelope:
    """Validate only the common envelope identity (any payload profile)."""
    registry = registry or default_registry()
    data = bytes(payload)
    document = load_json(data, max_bytes if max_bytes is not None else registry.record_max_bytes)
    return _envelope_from(document, data, registry)


def parse_record(payload: bytes, registry: Optional[Registry] = None) -> Record:
    """Validate a complete localt.hydroponics.v1 record; raise RecordError on any violation."""
    registry = registry or default_registry()
    data = bytes(payload)
    document = load_json(data, registry.record_max_bytes)
    envelope = _envelope_from(document, data, registry)
    if document.get("payload_schema") != PAYLOAD_SCHEMA:
        raise RecordError("unsupported_payload_schema", "$.payload_schema", repr(document.get("payload_schema")))
    spec = registry.kinds.get(envelope.kind)
    if spec is None:
        raise RecordError("unknown_kind", "$.kind", envelope.kind)
    if len(data) > spec["max_bytes"]:
        raise RecordError("too_large", "$", "%s record of %d bytes > %d" % (envelope.kind, len(data), spec["max_bytes"]))
    legacy = registry.legacy.get(ANALOG_PROFILE)
    if spec["category"] == "sample" and legacy is not None and legacy.matches(document):
        # An analog-era sample: its acquisition and measurements keep their meaning.
        sample_spec = dict(spec["fields"])
        sample_spec.update(legacy.sample_fields)
        fields = _Validator(registry, legacy).fields(sample_spec, document, "$", rules=spec["rules"])
        return Record(envelope.key, envelope.kind, spec["category"], data, envelope.sha256, fields, document,
                      ANALOG_PROFILE)
    try:
        fields = _Validator(registry).fields(spec["fields"], document, "$", rules=spec["rules"])
    except RecordError as error:
        # An event whose body is an analog-era shape (the two are disjoint). Anything else, and a
        # body that matches neither, is reported against today's contract.
        body = legacy.event_bodies.get(envelope.kind) if legacy is not None else None
        here = "$." + envelope.kind
        if body is None or not (error.path == here or error.path.startswith(here + ".")):
            raise
        event_spec = dict(spec["fields"])
        event_spec[envelope.kind] = body
        try:
            fields = _Validator(registry, legacy).fields(event_spec, document, "$", rules=spec["rules"])
        except RecordError:
            raise error
        return Record(envelope.key, envelope.kind, spec["category"], data, envelope.sha256, fields, document,
                      ANALOG_PROFILE)
    return Record(envelope.key, envelope.kind, spec["category"], data, envelope.sha256, fields, document)


# ---------------------------------------------------------------------------
# Status messages and the collector readiness heartbeat
# ---------------------------------------------------------------------------
def parse_status(message: str, payload: bytes, registry: Optional[Registry] = None) -> Dict[str, Any]:
    """Validate an availability, meta or health message (current state, never archival data)."""
    if message not in STATUS_MESSAGES:
        raise ValueError("unknown status message " + message)
    registry = registry or default_registry()
    document = load_json(bytes(payload), registry.status_max_bytes)
    return _Validator(registry).object(message, document, "$")


@dataclass(frozen=True)
class CollectorStatus:
    """A validated collector readiness heartbeat. Diagnostic only: not a command, not an ACK."""

    collector_id: str
    status: str  # ready | not_ready | stopping
    database_ready: bool
    heartbeat_seq: Optional[int]
    heartbeat_period_ms: Optional[int]
    accepted_payload_schemas: Optional[Tuple[str, ...]]

    @property
    def ready(self) -> bool:
        """What a hydroponics node concludes: ready, database ready and this payload schema accepted."""
        accepted = self.accepted_payload_schemas
        return self.status == "ready" and self.database_ready and (accepted is None or PAYLOAD_SCHEMA in accepted)


def parse_collector_status(payload: bytes, registry: Optional[Registry] = None) -> CollectorStatus:
    """Validate a heartbeat from localt/v1/collector/status (unknown extra fields are ignored)."""
    registry = registry or default_registry()
    document = load_json(bytes(payload), registry.limits["collector_status_max_bytes"])
    fields = _Validator(registry).object("collector_status", document, "$")
    accepted = fields.get("accepted_payload_schemas")
    return CollectorStatus(
        collector_id=fields["collector_id"],
        status=fields["status"],
        database_ready=fields.get("database_ready", True),
        heartbeat_seq=fields.get("heartbeat_seq"),
        heartbeat_period_ms=fields.get("heartbeat_period_ms"),
        accepted_payload_schemas=tuple(accepted) if accepted is not None else None,
    )


def build_collector_status(collector_id: str, status: str, heartbeat_seq: int, heartbeat_period_ms: int = 5000,
                           database_ready: bool = True) -> bytes:
    """The heartbeat a collector publishes on COLLECTOR_STATUS_TOPIC (QoS 0, not retained).

    Publish status "ready" about every heartbeat_period_ms while the collector is subscribed and
    its database accepts writes, "not_ready" otherwise, and "stopping" once before a clean exit.
    Nodes consider it stale 15 s after the last one.
    """
    document = {
        "schema_version": 1,
        "kind": "collector_status",
        "collector_id": collector_id,
        "status": status,
        "database_ready": database_ready,
        "heartbeat_seq": str(heartbeat_seq),
        "heartbeat_period_ms": heartbeat_period_ms,
        "accepted_payload_schemas": [PAYLOAD_SCHEMA],
    }
    payload = json.dumps(document, separators=(",", ":"), ensure_ascii=False).encode("utf-8")
    parse_collector_status(payload)  # never publish a heartbeat that the contract rejects
    return payload


def node_topic(topic: str) -> Optional[Tuple[str, str]]:
    """(node_id, suffix) of a localt/v1/nodes/<node_id>/<suffix> topic, else None."""
    parts = topic.split("/")
    if len(parts) == 5 and parts[:3] == ["localt", "v1", "nodes"] and parts[4] \
            and _NODE_ID.fullmatch(parts[3]) is not None:
        return parts[3], parts[4]
    return None


def records_topic_node(topic: str) -> Optional[str]:
    """node_id of a localt/v1/nodes/<node_id>/records topic, else None."""
    parsed = node_topic(topic)
    return parsed[0] if parsed is not None and parsed[1] == "records" else None
