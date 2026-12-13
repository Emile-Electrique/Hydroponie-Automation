"""Pure-Python parser and normalizer for LocalT hydroponics messages (localt.hydroponics.v1, live_only).

Standard library only. Validation is driven by registry.json, generated from the firmware sources
by tools/gen_schemas.py in the firmware repository.
"""

from .normalize import (
    ActionRow,
    BottleRow,
    CoverageGap,
    EventRow,
    MeasurementRow,
    SampleStateRow,
    action_row,
    bottle_rows,
    coverage_gaps,
    event_row,
    measurement_rows,
    sample_state_row,
)
from .parser import (
    COLLECTOR_STATUS_TOPIC,
    DELIVERY_MODE,
    PAYLOAD_SCHEMA,
    U64_MAX,
    CollectorStatus,
    Envelope,
    Record,
    RecordError,
    RecordKey,
    Registry,
    build_collector_status,
    default_registry,
    load_json,
    node_topic,
    parse_collector_status,
    parse_envelope,
    parse_record,
    parse_status,
    records_topic_node,
)

__version__ = "0.2.0"

__all__ = [
    "ActionRow", "BottleRow", "COLLECTOR_STATUS_TOPIC", "CollectorStatus", "CoverageGap", "DELIVERY_MODE",
    "Envelope", "EventRow", "MeasurementRow", "PAYLOAD_SCHEMA", "Record", "RecordError", "RecordKey", "Registry",
    "SampleStateRow", "U64_MAX", "action_row", "bottle_rows", "build_collector_status", "coverage_gaps",
    "default_registry", "event_row", "load_json", "measurement_rows", "node_topic", "parse_collector_status",
    "parse_envelope", "parse_record", "parse_status", "records_topic_node", "sample_state_row",
]
