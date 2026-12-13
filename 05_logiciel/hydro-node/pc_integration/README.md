# PC integration handoff: `localt.hydroponics.v1` (live-only delivery)

The LocalT PC repository (Mosquitto collector, PostgreSQL schema, FastAPI, React/Plotly UI) was
**not available** while the hydroponics firmware was written. Nothing here claims that the deployed
collector, database or UI has been changed or tested: **integration is pending**. This directory is
a self-contained handoff for the owner of that repository, generated from and tested against the
real firmware serializers.

## The delivery profile in one paragraph

The hydroponics node publishes its records **live**: one record per publication period (5 s by
default) built from a fresh acquisition, plus control and output events, at **QoS 0, not retained**,
on `localt/v1/nodes/<node_id>/records`, and only while PC logging is enabled and the broker is
connected. It keeps **no backlog**: nothing is stored for later, retried, replayed or backfilled, and
the node does not subscribe to `/ack`. Its retained `/meta` says `"delivery_mode": "live_only"`.
Losing individual records is acceptable for this profile; a stretch the collector did not receive is
an **expected coverage gap**. The bottle and batch state inside a sample after a reconnection is the
node's present state, not a replay of missed transactions. Other LocalT profiles (AS7341) keep their
own acknowledgement contract unchanged.

Collector readiness is separate from the broker connection: the collector publishes a small
heartbeat on `localt/v1/collector/status` (QoS 0, not retained, about every 5 s), and the node shows
"collector ready" only while a heartbeat younger than 15 s says so. Readiness never gates the node's
control loop or its manual outputs.

## Evidence levels

| Level | Status |
| --- | --- |
| Firmware serializers ↔ JSON Schemas ↔ parser | **Tested.** Serializer-generated records covering every record kind of revision 7 (PHEC), the `/meta`, `/health` and both `/availability` documents, the collector heartbeats and deliberate violations; the JSON Schemas and the parser accept and reject exactly the same files (52 tests). |
| Historical analog records (revisions 1–6) | **Tested** against two fixtures **reconstructed** from the frozen revision-6 definitions (`fixtures/legacy/`), not captured from a node: parsed with `profile == "analog_adc_v1"`, normalized into analog rows, stored with their own columns. |
| Live storage logic (deduplication, conflicts, raw storage of invalid content, bottle-state changes, readiness heartbeat, live-contract watch) | **Tested offline** with SQLite (`tests/test_collector.py`). |
| Transport through a real broker (node → Mosquitto → harness; heartbeat → node badge) | **Not tested.** No broker, paho-mqtt or connected node was available. `harness/run_harness.py` is written for it. |
| PostgreSQL store and `sql/` | **Not executed.** |
| Production PC adapter, API, charts, exports | **Not implemented** (repository absent); see `COLLECTOR_CHECKLIST.md`. |

## Contents

| Path | Content |
| --- | --- |
| `schemas/`, `fixtures/`, `localt_hydro/registry.json` | Copies of `docs/schemas/` written by `tools/gen_schemas.py` |
| `localt_hydro/` | Pure-Python parser, normalizer and heartbeat builder, standard library only |
| `tests/` | Unit tests (`test_parser.py`, `test_collector.py`) |
| `harness/collector_core.py` | Live collector logic, SQLite and PostgreSQL stores, readiness heartbeat, live-contract watch |
| `harness/run_harness.py` | MQTT harness for a real node (paho-mqtt 2) |
| `harness/publish_fixtures.py` | Publishes the fixtures into a test broker to check a collector under development |
| `harness/mosquitto/`, `harness/docker-compose.yml`, `harness/requirements.txt` | Development broker, database and Python dependencies |
| `sql/` | PostgreSQL schema of the harness and storage guidance |
| `COLLECTOR_CHECKLIST.md` | What to locate in the real collector, API and UI, and what to implement and accept |

## Run the tests

From the firmware repository root (Python 3.8 or newer; `jsonschema`, when installed, enables the
schema cross-check):

    python -m unittest discover -s pc_integration/tests -v

## Use the parser

```python
from localt_hydro import (COLLECTOR_STATUS_TOPIC, RecordError, bottle_rows, build_collector_status,
                          measurement_rows, parse_record)

try:
    record = parse_record(payload)        # the bytes received on .../records
except RecordError as error:
    print(error.code, error.path)         # e.g. unknown_quantity_with_value at $.inventory.bottles[0]...
else:
    rows = measurement_rows(record) if record.is_sample else []
    bottles = bottle_rows(record) if record.is_sample else []   # unknown quantities stay None

# About every 5 s while subscribed and the database accepts writes (QoS 0, not retained):
heartbeat = build_collector_status("localt-pc-collector", "ready", heartbeat_seq=118)
```

Numbers are `decimal.Decimal`, decimal-string counters are `int`, JSON `null` is `None`, and
`record.payload` keeps the original bytes.

## Two acquisition profiles: PHEC rows and historical analog rows

Revision 7 reads one PHEC instrument over RS-485: a sample carries **five** channels of one Modbus
frame (`phec-0/ph`, `/ec`, `/temperature`, `/tds`, `/salinity`), identified by
`(node_id, boot_id, acquisition.sample_sequence)`, each with its raw register word and decoded value.
Its EC is sensor-reported with an undocumented temperature basis — `compensation:
"sensor_reported_not_documented"`, never EC25.

Records from revisions 1–6 (`acquisition.method: "trimmed_mean_64_samples_drop_8_each_side"`) keep
their **original** interpretation: `parse_record` validates them with the frozen definitions in
`registry.json` → `legacy_profiles.analog_adc_v1` and sets `record.profile = "analog_adc_v1"`;
`measurement_rows` gives two rows (`ph-0`, `ec-0`) with their per-channel time, ADC word,
millivolts, calibration id and EC basis. Every `MeasurementRow` carries `measurement_source`
(`phec_modbus_rtu`, `phec_simulated` or `analog_adc_v1`). Never aggregate across sources, and never
compare a PHEC EC with an analog `ec25_ms_cm`.

**Database migration** (`sql/localt_hydroponics_postgres.sql`, idempotent): existing analog rows keep
every column and value; new columns (`measurement_source`, `sample_sequence`, `decoded_value`,
`raw_register`, `control_value`, `gate`, `us_cm`, `compensation`, `electrode_profile`, `link_state`,
`measurement_state`) are added and stay `NULL` on them, so `measurement_source IS NULL` means an
analog row written before this column existed; `value` widens to `NUMERIC(16,5)` (exact for stored
values) because PHEC EC keeps 0.01 µS/cm.

## What a live-only collector does

1. Subscribe to `localt/v1/nodes/+/records` at **QoS 0 with a clean session**. The broker must not
   queue this stream for an offline collector (see `harness/mosquitto/mosquitto.conf`).
2. Validate the envelope identity and check that the topic's node equals `node_id`. Without a valid
   identity: log it and store nothing.
3. In **one transaction**, store the original bytes under `(node_id, boot_id, record_seq)` with the
   typed rows of a fully valid record. The same key with identical bytes is a duplicate (counted, not
   stored twice); with different bytes it is a conflict (recorded, never a replacement). An
   identity-valid record whose content fails validation is stored raw with a visible parse error
   (`--unparsed archive`) or discarded with a log line (`--unparsed discard`).
4. Publish **nothing** back to the node: no ACK, no history request, no command.
5. Publish the readiness heartbeat: `ready` while subscribed and the database accepts writes,
   `not_ready` otherwise, `stopping` once before a clean exit.
6. Show missing stretches as coverage gaps (`normalize.coverage_gaps`, SQL view
   `hydro_sample_coverage_gap`). Never interpolate or synthesize samples.

## Harness with a real node

Prerequisites: Mosquitto 2 on the PC (native, or `harness/docker-compose.yml`), and

    python -m pip install -r pc_integration/harness/requirements.txt

1. Broker accounts and ACL: `harness/mosquitto/mosquitto.conf` and `acl.conf.example` (one account per
   node whose username is its `node_id`; a collector account that reads `/records` and writes
   `localt/v1/collector/status`). Never commit the password file.
2. Start the harness; it prompts for the broker password without echoing it:

       python pc_integration/harness/run_harness.py --broker <pc-ip> --username localt-collector --ask-password

3. On the node (Connectivité page, or serial console `mqtt-host`, `mqtt-user`, `mqtt-password`,
   `logging on`): point it at the broker and enable PC logging. Use the simulation build
   (`esp32dev_sim`, identity `sim-…`) or a node whose dosing is unarmed; the harness commands nothing.
4. Read the JSON lines: retained `availability` and `meta` (with `delivery_mode: live_only`), then
   `record` lines with `outcome`, `heartbeat` lines, and `watch` lines.

| Experiment | Expected node behaviour | Evidence |
| --- | --- | --- |
| Harness running (`--heartbeat ready`, default) | Web badge "PC : collecteur prêt"; records every publication period | `record` lines `inserted`; `/health` `state.collector: ready` |
| `--heartbeat not-ready` | Badge "collecteur pas prêt"; control and manual outputs unaffected | `/health` `state.collector: not_ready` |
| `--heartbeat off`, or harness stopped | Badge "aucun battement récent" after 15 s; a broker connection alone is never shown as data saved | `/health` `state.collector: no_recent_heartbeat` |
| Harness stopped a few minutes, then restarted | Node keeps controlling; nothing from the outage arrives later | a `hydro_sample_coverage_gap` row; no `burst` finding |
| Broker stopped a while | Node reconnects with jittered 1–60 s backoff; records created while disconnected are discarded, never sent later | no `burst`, `record_seq_regression` or `late_sample` finding |
| Node rebooted | New `boot_id`, `record_seq` from 1; manual latches not restored | `new_boot` observation; `/meta` `boot.outputs_at_boot` |

Findings make the harness exit with status 1: `identity_reused_with_different_bytes`,
`record_seq_regression`, `record_from_previous_boot`, `burst` (more than 20 records of one node in
1 s, as a backlog flush would produce), `late_sample` (a sample whose valid UTC was older than 60 s
when received) and `retained_record`. `sequence_gap`, `new_boot` and `identical_duplicate` are
observations: expected under QoS 0.

`harness/publish_fixtures.py --confirm-test-archive --db <test archive>` waits for a ready heartbeat,
publishes every valid fixture once at QoS 0 into a **test** broker, and checks that the collector
under development stored and parsed each identity.

## Known compatibility gaps

| Gap | Consequence | Resolution |
| --- | --- | --- |
| No `localt.hydroponics.v1` adapter in the PC collector | Records are not searchable or graphable on the PC | `COLLECTOR_CHECKLIST.md` |
| No collector readiness heartbeat on the PC | The node shows "no recent heartbeat" permanently; control is unaffected | Reuse the collector's existing readiness indicator by publishing it in this format, or add the loop of `harness/run_harness.py` |
| A collector that ACKs every record | Harmless: the node does not subscribe to `/ack` | Keep it for durable profiles; optionally skip ACKs when `delivery_mode` is `live_only` |
| Persistent collector session or queued QoS 0 on the broker | Old records could arrive in a burst after a reconnection | Clean session for this subscription; `queue_qos0_messages false` |
| `record_seq` column type in the PC database | A signed `BIGINT` cast fails above 2^63 − 1 | `NUMERIC(20,0)` with a range check, or the order-preserving offset in `sql/README.md` |
| Broker accounts and ACLs on the PC | Unknown | `harness/mosquitto/acl.conf.example` |
| Remote commands | Deliberately absent: the node does not subscribe to `/commands` | Future extension with a command protocol and PC authorization |
