# `localt.hydroponics.v1` machine-readable contract (live-only delivery)

| File | Content |
| --- | --- |
| `registry.json` | Measurement, actuator and event registry; every enumeration; the structure of every record kind in a compact type syntax; size limits; the `live_only` delivery rules and topics; cross-field rules; and, under `legacy_profiles.analog_adc_v1`, the **frozen** definitions of analog-era records (revisions 1–6) |
| `localt.hydroponics.v1.record.schema.json` | JSON Schema (draft 2020-12) for `/records` in the **current** (PHEC) profile: samples and all 48 event kinds |
| `localt.hydroponics.v1.availability.schema.json` | `/availability`, including the broker's last will (retained current state) |
| `localt.hydroponics.v1.meta.schema.json` | `/meta` (retained current state, boot facts, delivery contract) |
| `localt.hydroponics.v1.health.schema.json` | `/health` (diagnostics, not archival) |
| `localt.v1.collector-status.schema.json` | `localt/v1/collector/status`: the readiness heartbeat a PC collector publishes |
| `fixtures/valid/` | Records written by the real firmware serializers: named examples, plus `kinds/` with one record per event kind and further sample variants (pH loop only, unknown inventory, K = 0.1 electrode, holdover, no batch) |
| `fixtures/legacy/` | Analog-era records (`analog_adc_v1`), **reconstructed** from the frozen revision-6 definitions rather than captured from a node, to keep the parser able to read archives |
| `fixtures/invalid/` | Records that each violate one rule |
| `fixtures/status/` | `/meta`, `/health` and both `/availability` forms, written by the real serializers |
| `fixtures/collector/valid/`, `fixtures/collector/invalid/` | Collector heartbeats the node's parser (`hc::parseCollectorStatus`, host-tested) accepts or refuses |

## How they are produced

* `tools/gen_fixtures.ps1` compiles `tools/gen_fixtures/gen_fixtures.cpp` with `lib/hydro_core`
  (the MinGW toolchain of the `host_test` environment) and writes the fixtures and
  `test/test_records/golden_records.h`, whose frozen bytes `pio test -e host_test` checks.
* `python tools/gen_schemas.py` parses the name tables and serializer literals in the firmware
  sources and writes `registry.json`, the schemas, and copies under `pc_integration/`; it also
  removes copies that are no longer generated. `python tools/gen_schemas.py --check` fails when any
  output is stale or retired (the PC tests run it).

After a serializer change, regenerate both, then run `pio test -e host_test` and
`python -m unittest discover -s pc_integration/tests -v`. Nothing on the node stores serialized
records any more, but the golden bytes freeze the wire format: change it only together with the PC
adapter.

Retired with revision 2.1: the `/ack` schema, the telemetry-journal record kinds `time_anchor`,
`data_gap` and `legacy_import`, and the `boot` record (a live-only node cannot deliver an event from
before its broker connection; the facts of the current boot are in the retained `/meta`). Their names
stay reserved in the firmware's event table and are listed in `registry.json` under
`reserved_event_kinds`; a parser refuses them.

## Beyond JSON Schema

A parser must also reject NaN/Infinity tokens and duplicate keys, range-check every decimal-string
counter against 18446744073709551615, enforce the size limits (samples 7680 bytes, events 3072
bytes, status messages 7680 bytes, collector heartbeat 512 bytes) and apply the parser-only rules
listed in `registry.json` (`mono_ordering`, `measurement_freshness`, `no_secrets`).
`pc_integration/localt_hydro` does all of this.

**Two acquisition profiles share `localt.hydroponics.v1`.** A sample whose `acquisition.method` is
`trimmed_mean_64_samples_drop_8_each_side` is an analog-era record: validate its `revisions`,
`acquisition`, `measurements` and `quality` with `legacy_profiles.analog_adc_v1`, and an event body
that does not match today's shape against that profile's `event_bodies` (the shapes are disjoint).
Keep the two apart downstream: an analog EC25 value and a PHEC sensor-reported EC are different
quantities. The JSON Schemas describe the current profile only.

Delivery is part of the contract (`registry.json` → `delivery`, `topics`): records at QoS 0, not
retained, published once when created, with no node backlog, no retry, no replay and no application
ACK; collector readiness only from a heartbeat younger than 15 s.

The fixture identity (`lt-a1b2c3d4e5f6`, boot `82ce36c0…`) is illustrative and fixture values are
not observations.
