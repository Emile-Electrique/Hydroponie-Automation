# LocalT hydroponics profile — `localt.hydroponics.v1`, delivery mode `live_only`

This is the wire contract **as implemented** by this firmware. Machine-readable JSON Schemas, the
registry and serializer-generated fixtures are in `docs/schemas/` (see its README). Fixtures are
written by `tools/gen_fixtures` from the real `hydro_core` serializers: records (`valid/`, with one
record per event kind under `valid/kinds/`), the status documents (`status/`) and collector heartbeats
(`collector/`). The host test `test_records` freezes sample and event bytes. `tools/gen_schemas.py`
derives `registry.json` and the JSON Schemas (record, availability, meta, health, collector status)
from the firmware's name tables and serializer literals.

Compatibility status: **serializers, the parser and the node's heartbeat handling are host-tested
only.** No PC collector source was available, so nothing here is verified against the deployed
collector, database or UI: integration is pending (§12).

## 1. Version domains

| Domain | Value | Where |
| --- | --- | --- |
| MQTT envelope | `schema_version: 1` | every JSON message |
| Payload profile | `payload_schema: "localt.hydroponics.v1"` | every record, `/availability`, `/meta`, `/health` |
| Delivery profile | `delivery_mode: "live_only"` | `/availability`, `/meta` (with the full `delivery` object), `/health` |
| Configuration encoding | config format 8 (formats 1–7 are read once and rewritten after the first boot completes their migration; format 6 added the PHEC sensor object and the retained older-firmware references, format 7 the access point's name, format 8 the installed converter's wiring with format 7's layout), secrets format 1 (a blob without the trailing access-point key still decodes) | `hc_config.*`, `hc_migration.*`, `src/config_store.cpp` |
| Control storage encoding | ledger format 5 (dose ledger, grow-session progress and anchors, the applied EC recipe phase and the session’s recipe snapshot, bottle inventory, the per-loop post-dose waits; formats 1–4 are read once and migrated, and a ledger without saved waits has them rebuilt from its action ring) | `hc_ledger.*`, `src/ledger_store.cpp` |
| Firmware | `firmware_version` + `build_id` (UTC minute + source digest) | every record |

The AS7341 profile and its adapter are untouched. Live-only delivery belongs to this profile only:
other LocalT nodes keep their own delivery and acknowledgement contracts.

## 2. Topics and client behaviour

Root: `localt/v1/nodes/<node_id>`.

| Topic | Direction | QoS | Retained | Content |
| --- | --- | --- | --- | --- |
| `…/records` | node → collector | **0** | no | samples and events (§5–§7), published once when created |
| `…/availability` | node, broker last will | 1 | yes | `online` / `updating` / `offline` (§4) |
| `…/meta` | node → observers | 1 | yes | identity, boot facts, delivery contract, instances, capabilities (§4) |
| `…/health` | node → observers | 0 | no | current diagnostics (§4) |
| `localt/v1/collector/status` | collector → nodes | 0 | no | collector readiness heartbeat (§8) |

Not used by this node: `…/ack` (not subscribed, never awaited) and `…/commands` (not subscribed:
PC-to-node actuation is outside this version).

Client behaviour (`src/mqtt_service.cpp`):

* MQTT client `256dpi/MQTT@2.5.3` (lwmqtt). Read buffer 768 bytes (only the collector heartbeat is
  received), write buffer 7,424 bytes.
* Client id = `node_id`; **clean session**; keepalive 30 s (configurable); command timeout 5 s; TCP
  timeout 3 s. The last will (`offline`, retained, QoS 1) is set **before** connecting.
* The only subscription is `localt/v1/collector/status` (QoS 0).
* Reconnect backoff doubles from 1 s to 60 s with ±25 % jitter and resets after 60 s of stable
  connection. No reboot on network loss.
* The Wi-Fi station beneath it is never torn down by MQTT, and a node that falls back to its own
  access point keeps serving the whole application locally; PC logging simply reports itself offline.
  Wi-Fi state is published in `network`: `phase` (`unconfigured_ap`, `connecting_before_fallback`,
  `station`, `fallback_ap`, `trying_new_network`), `saved_network`, `candidate` (`state`, `ssid`) and
  `access_point` (`active`, `ssid`, `ip`, `clients`, `ready_ms`). The access point's **password is
  never published** — not in `network`, not in `/meta`, not in records, not in logs; it is printed on
  the serial console once, when the access point comes up.
* On every connection: collector readiness becomes unknown until a heartbeat arrives; anything
  pending from before is cleared (never published later); `online` and `/meta` are published.
* PC logging disabled (the default): no MQTT task, no client and no buffers are allocated; the state
  is reported as `logging_disabled`, not as a failure.

## 3. Identity

| Field | Rule |
| --- | --- |
| `node_id` | `lt-` + 12 lowercase hex digits of the factory Wi-Fi station MAC (eFuse). Simulation build: `sim-` + MAC. Independent of hostname. |
| `boot_id` | 128 random bits per boot, 32 lowercase hex characters |
| `record_seq` | unsigned 64-bit counter of the records of a boot handed to the MQTT client (samples and events share it), starting at 1, serialized as a **decimal string** |
| Deduplication key | `(node_id, boot_id, record_seq)`; a record's bytes never change |
| Sensor instances | Revision 7: `phec-0/ph`, `phec-0/ec`, `phec-0/temperature`, `phec-0/tds`, `phec-0/salinity` — five channels of one PHEC instrument (measurement group `reservoir-0`, sensor `hydroponics-system`). Revisions 1–6: `ph-0`, `ec-0` (§6.1) |
| Frame identity | `(node_id, boot_id, acquisition.sample_sequence)`: one Modbus frame; a frame re-offered by several publication periods is one sample |
| Actuator instances | `pump-1`…`pump-4`, `circulation-0`, `light-1`, `light-2`, `spare-mosfet-0` (GPIO17, unused, `connected: false`). A bottle role is configuration (`role_at_action` in action events); it never renames an instance. |

A gap in `record_seq` within a boot means a record was lost in transit (QoS 0) or its serialization
or publication failed. A period in which nothing could be published (logging disabled, broker
unavailable, sample no longer fresh) consumes no number. Nothing is ever resent.

## 4. Availability, meta and health

`/availability` (retained, fixture `status/availability_online.json`):

```json
{"schema_version":1,"node_id":"lt-…","boot_id":"…","state":"online","firmware_version":"0.1.0",
 "payload_schema":"localt.hydroponics.v1","delivery_mode":"live_only","simulated":false,"uptime_s":42}
```

`state` is `online`, `updating` (maintenance barrier of an OTA update) or `offline` (PC logging
switched off). The last will is
`{"schema_version":1,"node_id":"…","boot_id":"…","state":"offline","reason":"last_will"}`. A retained
message is current state, not history: compare `boot_id`.

`/meta` (retained, republished on every connection; fixture `status/meta.json`, 2,861 bytes) contains
`kind: "meta"`, `node_id`, `boot_id`, `hostname`, `ip`, `firmware_version`, `build_id`, `simulated`,
`payload_schema`, `delivery_mode`, `config_format_version` (**8**), `ledger_format_version`
(**5**),
`config_revision`, `hardware_profile`, `partition_layout`, `sensor`, `sensor_instance`,
`control_mode`, `uptime_s`, and:

* `boot`: `boot_sequence`, `reset_reason`, `control_storage_available`, `uncertain_actions_at_boot`,
  `bottles_uncertain_at_boot[]`, `configuration_loaded_from_storage`,
  `outputs_at_boot: "all_off_manual_latches_never_restored"`. These replace the retired `boot` record.
* `sensor_instances[]` (instance, measurement key, unit, interface; EC `enabled` and `basis`) and
  `actuator_instances[]` (instance, type, pump `role`, `gpio`, `connected`, `feedback: null`).
* `delivery`: `mode: "live_only"`, `records_qos: 0`, `records_retained: false`,
  `application_ack: false`, `node_backlog: "none"`, `reconnect_replay: false`, `sample_period_ms`,
  `samples: "fresh_acquisition_published_when_connected_else_discarded"`,
  `events: "published_only_while_connected"`, `collector_status_topic`, `collector_status_stale_ms`.
* `capabilities`: `local_autonomous_control`, `independent_ec_ph_loops`, `ec_recipe_phases`,
  `operator_finite_doses`, `bottle_inventory`, `browser_session_graphs`, `node_history: false`,
  `remote_commands: false`, `ota`, `local_web_interface`, `max_record_bytes: 7168`; and `topics`.

**No secret is ever included.**

`/health` (QoS 0, not retained; fixture `status/health.json`) is published on connection, every
`heartbeat_s` (default 30 s) and, at most once per 5 s, when the mode, phase, action state, hold,
alarms, batch, uncertain actions, control storage, OTA, clock, Wi-Fi, output owner, schedule
suspension or collector readiness changes. It contains `uptime_s`, `heap_free`, `heap_min`,
`heap_largest_block`, `rssi_dbm`; `state` (`wifi`, `broker`, `collector`, `clock`,
`control_storage_available`, `ota`, `output_owner`, `schedules_suspended`); `transport`
(`records_published_qos0_not_confirmed`, `records_discarded`, `events_published`,
`events_discarded`, `publish_failures`, `broker_disconnects`, `collector_heartbeat_age_ms`);
`control` (mode, phase, action state, hold reason, batch, inhibitions, alarms, uncertain actions,
manual-review flag) and `latest` pH and EC (value, unit, quality, validity, age; a value older than
the input age limit is never valid). Health is **not** archival data.

## 5. Records: common envelope

| Key | Type | Meaning |
| --- | --- | --- |
| `schema_version` | integer `1` | transport envelope |
| `kind` | string | `sample` or an event kind (§7) |
| `payload_schema` | `"localt.hydroponics.v1"` | profile |
| `node_id`, `boot_id` | string | identity (§3) |
| `record_seq` | decimal string | per-boot sequence (§3) |
| `firmware_version`, `build_id` | string | the running image |
| `simulated` | boolean | `true` only in the simulation build |
| `config_revision` | integer or `null` | effective global configuration revision (`null` only for a sample without configuration context) |

JSON `null` always means *unavailable*; it is never replaced by zero. NaN and Infinity are never
written: every number is an integer or a fixed-point decimal produced by integer arithmetic.

Maximum sizes: sample JSON ≤ **7,168 bytes** (measured worst case 6,449 bytes with every inhibition,
alarm, error, warning and bottle uncertainty set; 2,726–4,432 bytes in the fixtures), event JSON
≤ **3,072 bytes** (492–1,093 bytes in the fixtures).

## 6. Sample record (`kind: "sample"`)

**Publication.** While PC logging is enabled and the broker is connected, the control task creates
one sample per publication period (default 5 s) from the newest PHEC frame (the five channels of one
Modbus response) and hands it to the MQTT task through a single-slot mailbox. A newer sample replaces one not yet
published; a sample that cannot be handed to the broker within **2 s** of its creation is discarded
and counted, never re-stamped as fresh. A period without a new acquisition cycle produces no record.
Nothing is buffered while disconnected.

| Key | Meaning |
| --- | --- |
| `revisions` | `{profile, recipe, installation, calibration, timing, schedule, control, sensor, sensor_calibration}` revisions in effect, or `null` (`calibration` is the archived analog object; `sensor_calibration` counts instrument calibrations) |
| `sensor`, `sensor_instance` | `"hydroponics-system"`, `"reservoir-0"` |
| `batch_id` | active grow session (`b<boot_seq>-<n>`), or `null` |
| `time.mono_start_us`, `mono_end_us`, `mono_mid_us` | the controller's receipt of the frame (decimal strings, µs since boot; one frame, so the three are equal) |
| `time.utc_ms` | UTC of that receipt, **`null` while unsynced** |
| `time.time_valid`, `time.quality` | `false` / `"unsynced"`, or `true` / `"synced"` / `"holdover"` |
| `time.source`, `time.sync_age_ms` | LAN time server and age of the last accepted synchronization; `null` when not valid |
| `time.uncertainty_ms` | `null` in this firmware (its SNTP client reports neither round-trip time nor dispersion) |
| `acquisition` | `source` (`phec_modbus_rtu`, or `phec_simulated` from the simulation build), `period_ms` (poll, 1 s), `publication_period_ms` (5 s), `max_input_age_ms` (the freshness limit, 3 s), `method: "modbus_rtu_fc03_five_registers"`, `sample_sequence` (decimal string), `link_state`, `measurement_state`, `electrode_profile` (`unconfirmed`, `k0_1`, `k1`, `k10`), `raw_registers` (the five words, or `null` before any frame) |
| `measurements.ph`, `.ec_ms_cm`, `.temperature_c`, `.tds_ppm`, `.salinity_ppm` | see below (never an ambiguous `ec` key) |
| `control` | `mode` (`monitor` or `loops`; the revision-2 selectors are still decodable), `phase`, `action_state`, `hold_reason`, `inhibitions[]`, `alarms[]`, `mix_remaining_s`, `cooldown_remaining_s`, `next_decision_s`, `active_action_id`, `targets` (the pH band, and the EC target and band of the **active recipe phase**; EC `null` when the loop is off or the phase is unknown), `output_owner` (`automatic`, `maintenance`), `output_generation`, `schedules_suspended`, `ec_loop_enabled`, `ph_loop_enabled` |
| `water` | `volume_l`, `basis`, `confirmation_age_s`, `confirmation_expired`, `estimated: true`; `null` without a batch |
| `additions_estimated` | per `pump-N`: `role`, `estimated_ml`, `uncertain_reserved_ml` for the batch; `null` without a batch |
| `actuators` | all eight outputs: `commanded_on` and `feedback: null`; `circulation-0` adds `reason` (`mode_always_on` / `mode_always_off` for the operator's selection, `schedules_suspended`, `maintenance`; the schedule and lease reasons are retired and never produced); `spare-mosfet-0` adds `connected: false` |
| `inventory` | present state of the four bottle slots (below); `null` only without present-state context |
| `quality` | `sample_valid`, `validity_basis: "required_inputs_for_selected_loops"`, `errors[]` (`ph_unavailable`, `ec_unavailable`, `ph_stale`, `ec_stale`, `acquisition_overrun`, `sensor_link_not_online`, `temperature_invalid`) |

Measurement object (one per channel of the frame):

| Key | Meaning |
| --- | --- |
| `value` | pH (3 decimals), EC in mS/cm (5 decimals), °C (2), ppm (2); `null` unless the quality is usable (`ok` or `at_full_scale`) **and** the frame is fresh |
| `unit` | `"pH"`, `"mS/cm"`, `"degC"`, `"ppm"` |
| `valid` | usable quality **and** age ≤ `max_input_age_ms` of the same record |
| `quality` | `ok`, `at_full_scale` (displayed, never used for an automatic correction), `electrode_profile_unconfirmed`, `outside_operating_range` (temperature outside 0–60 °C), `maintenance_reading`, `acquisition_failed`, `not_acquired`, `stale` and the other names of the enumeration |
| `reason` | `null` when valid; otherwise `stale` (value present but too old) or the quality name |
| `sensor_instance` | `phec-0/ph`, `phec-0/ec`, `phec-0/temperature`, `phec-0/tds`, `phec-0/salinity` |
| `age_ms` | age of the frame when the record was created (the time is the record's `time`) |
| `decoded_value` | the word decoded whatever its validity (diagnostic only; `null` without a confirmed electrode profile for EC/TDS/salinity) |
| `raw` | the register word, kept even when the value is unusable — never replaced by zero |
| `control_value`, `gate` | pH and EC only: the controller's median and the loop's sensor gate (`ready` or the blocking reason) |
| `us_cm`, `compensation` | EC only: µS/cm (2 decimals) and `"sensor_reported_not_documented"` — the instrument does not document its Modbus EC temperature reference, so EC is **never** EC25 |

Bottle object (`inventory.bottles[]`, always `bottle-1`…`bottle-4` in order; `inventory.revision`
and `inventory.estimate_basis: "commanded_on_time_x_calibrated_rate_not_measured_flow"`):

| Key | Meaning |
| --- | --- |
| `id`, `label` | stable slot identity and operator label |
| `pump`, `role` | the pump the bottle feeds and that pump's role, or `null` when unassigned |
| `capacity_ml` | container capacity when entered, else `null` |
| `remaining_ml` | present estimate including a manual run not yet saved; **`null` when unknown, never 0** |
| `saved_remaining_ml` | the value in control storage |
| `basis` | `entered`, `estimated` (entered value minus estimated consumption) or `unknown` |
| `uncertain`, `uncertainty[]` | `reset_during_run`, `delivery_rate_unknown`, `consumption_exceeded_estimate`, `start_unconfirmed`, `migrated_without_remaining_quantity`, `persistence_failed` |
| `low_ml`, `low`, `empty` | warning threshold; `low`/`empty` only for a known quantity (displayed remainders are clamped at 0 while the uncertainty stays) |
| `level_state` | `ok`, `low`, `empty` or `unknown` — the same judgement as one machine-readable field, computed on the controller from the quantity and threshold the interface shows. `unknown` is a state of its own: an unknown quantity is never reported as `ok`, and never as an empty bottle. Present in every sample, so a logger that connects while a bottle is already low knows immediately |
| `running` | `finite_action`, `manual_latch` or `null` |
| `revision`, `updated_utc_ms` | slot revision (every operator edit) and time of the last quantity change, `null` when the clock was unknown |

Rules the PC must preserve: a stale value keeps its **original** frame time and `age_ms` and is never
valid; an EC channel without a confirmed electrode profile is `value: null` with
`reason: "electrode_profile_unconfirmed"` and its raw word, never zero; a bottle remainder after a
reconnection is the node's present state, not a replay of the consumption that happened while the PC
was away.

### 6.1 Historical analog records (revisions 1–6)

Records published before revision 7 carry `acquisition.method:
"trimmed_mean_64_samples_drop_8_each_side"`: pH from a 4–20 mA loop and EC from an analog board, both
on the ESP32 ADC, with **per-channel** `mono_us`, `raw_adc`, `adc_mv`, `calibration_id`,
`filtered_value`, pH `loop_current_ma`, and EC on a **selected basis** (`ec_uncompensated` or
`ec25_assumed_temperature`, with `uncompensated_ms_cm`, `ec25_ms_cm`, `assumed_temperature_c`);
`revisions` without the sensor objects; `quality.validity_basis: "required_inputs_for_selected_mode"`;
and `sensor_fault` / `sensor_recovered` bodies `{sensor_instance, quality, unusable_for_ms |
outage_ms}` naming `ph-0` / `ec-0`.

Those records keep **that** meaning. `registry.json` holds their definitions frozen under
`legacy_profiles.analog_adc_v1` (written by `tools/gen_schemas.py`, not derived from today's sources),
and the Python parser validates a record with the analog discriminator against them and marks it
`profile = "analog_adc_v1"`. They are never reinterpreted as PHEC values: an analog EC25 value and a
PHEC sensor-reported EC are different quantities, and a PHEC EC is never comparable with an analog
`ec25_ms_cm`. The JSON Schemas describe the current profile only.

## 7. Event records

Events are created when they happen and offered to the MQTT task only while records are being
accepted (logging enabled and connected). Up to 8 controller events and 4 system events wait for
publication; when that queue is full, or the connection changes, they are discarded and counted.

### 7.1 Controller events

Envelope (§5) plus `batch_id`, `time` (`mono_us`, `utc_ms`, `time_valid`, `quality`, `source`,
`sync_age_ms`, `uncertainty_ms`), `control` (`mode`, `phase`, `prior_phase`, `hold_reason`) and a
body object whose key equals `kind`:

| Kind(s) | Body |
| --- | --- |
| `action_intent`, `action_started`, `action_ended`, `action_refused`, `action_reconciled` | `action_id` and `op_id` (decimal strings; `op_id` groups an A+B pair), `request_id`, `actuator_instance`, `role_at_action`, `action_kind` (`ph_correction`, `ec_increment_a/b`, `manual_addition`; `startup_a/b`, `scheduled_feed_a/b`, `test_pulse` and `flow_calibration` are retired but stay decodable), `outcome` (`intent`, `completed`, `interrupted`, `refused`, `reconciled`, `uncertain_after_reset`), `startup_stage`, `requested_ml`, `commanded_runtime_ms`, `elapsed_on_ms` (measured ON time; `action_ended` only), `estimated_delivered_ml`, `budget_reserved_ml`, `into_reservoir`, `delivery_rate_ml_per_s`, `measured_feedback: null`, `delivery_basis: "software_timer_estimate_not_measured_flow"`, `reason` |
| `hold_entered`, `hold_cleared`, `paused`, `resumed`, `recovery_hold` | `hold_reason_name`, `reason`, `request_id`; `recovery_hold` adds `uncertain_actions`, `uncertain_reserved_ml`, `last_uncertain_action_id`, `policy: "no_replay_explicit_review_required"` |
| `operator_stop` | as a hold, plus `scope` (`dosing_pumps` for « ARRÊT DOSAGE », `all_outputs`) and `action_id` |
| `alarm_raised`, `alarm_cleared` | `alarm`, `sensor_instance` (`phec-0/ph`, `phec-0/ec`, or `null`), `value` |
| `alarm_acknowledged` | `alarms[]`, `request_id` (acknowledging never clears a condition or a budget) |
| `batch_created`, `batch_ended` | the grow session. `batch_created` carries `grow_session_started` when Départ creates it and `session_age_set_by_operator` when an unresolved age is corrected; `batch_ended` carries `operator_stop` when Arrêter ends it, `sensor_fault` after a fault stop, and `sensor_source_changed` when the first boot of revision 7 ends a session that ran on the analog inputs. Volume, basis, totals. `baseline_complete`, `startup_complete` and `mode_changed` are **retired and never emitted**; they stay decodable for earlier archives |
| `ec_phase_advanced` | previous and new phase index, the new target, and the effective A:B parts. Emitted once per transition, including the move into the maintained final phase |
| `loop_enabled` | the loop activation bits before and after (bit 0 EC, bit 1 pH), `request_id`, `reason` |
| `light_override` | the light output and whether it is now forced. An override HOLDS until that light’s schedule is applied again: there is no expiry, and no `override_expired_at_boundary` reason is emitted any more |
| `circulation_set` | the circulation output and the operator's selection |
| `budget_hold` | `check` (dose-check name, including bottle-policy refusals) |
| `sensor_fault` | Two variants. A channel that stayed unusable for the freshness limit: `sensor_instance` (`phec-0/ph` or `phec-0/ec`), `reason`, `dosing_stopped: false`, `unusable_for_ms`. **The fault stop** of a running session or reservoir dose: `sensor_instance: null`, `reason`, `dosing_stopped: true`, `link_state`, `ph_gate`, `ec_gate`, `interrupted_action_id` — every dosing output was commanded OFF, the session ended (`batch_ended` reason `sensor_fault`) and a latch was set |
| `sensor_recovered` | `sensor_instance`, `reason`, `dosing_stopped: false`, `outage_ms` |
| `sensor_maintenance` | `maintenance` (`calibration_ph`, `calibration_ec`, `communication`, `discovery`, `reporting_test`, `none`), `request_id`, `reason` (`maintenance_granted` / `maintenance_released`): dosing is refused while the instrument is held |
| `sensor_fault_acknowledged` | `request_id`, `acknowledged_fault`, `effect: "latch_cleared_nothing_started"` |
| `response_check` | `sensor_instance`, `direction`, `before_stable_mean`, `after_stable_mean`, `minimum_response`, `result` (`expected_direction`, `wrong_direction`, `insufficient_response`, `check_disabled_uncharacterized`), `consecutive_insufficient` |
| `water_top_up`, `volume_confirmed`, `solution_replaced` | **Retired**: the reservoir is one absolute setting now, so a change arrives as `config_changed` on the `control` object. Kept decodable for earlier archives |
| `schedule_skipped` | **Retired with scheduled feeding**; kept decodable |
| `manual_mode_entered`, `manual_mode_exited`, `manual_output_changed` | **Retired with the global manual mode**; kept decodable for earlier archives |
| `all_outputs_off` | `scope: "all_eight_outputs"`, `output_generation`, `schedules_suspended: true`, `interrupted_action_id`, `request_id`, `reason` |
| `schedules_suspended`, `schedules_resumed` | `outputs`, `request_id`, `reason` |
| `inventory_changed` | `bottle`, `action` (`configure`, `refill`, `refill_full`, `replace`, `correct`), `pump`, `remaining_ml`, `capacity_ml`, `added_ml`, `bottle_revision`, `uncertainty[]`, `estimate_basis`, `request_id`, `reason` |
| `inventory_uncertain` | `bottle`, `pump`, `remaining_ml` (last saved estimate), `uncertainty[]`, `estimate_basis`, `request_id`, `reason` |
| `bottle_level_changed` | `bottle`, `pump`, `remaining_ml`, `low_ml`, `previous_state`, `state` — one event per real transition, seeded at boot from stored state so a restart is not four fresh alerts |
| `runtime_counter_reset`, `circulation_loss` | `reason` |

### 7.2 System events

Envelope (§5) plus `time` and a body keyed by `kind` (no `batch_id` or `control` object):

| Kind | Body |
| --- | --- |
| `config_changed` | `object`, `object_revision`, `previous_object_revision`, `request_id`, `source`, `effective` (redacted object as stored), `redaction: "secrets_never_included"` |
| `ota_started` | `outputs_off_before_write`, `interrupted_action_id`, `detail` |
| `ota_failed` | `error_code`, `stage`, `bytes_written`, `detail` |
| `storage_fault` | `store`, `operation`, `error_code`, `detail` |

### 7.3 Retired record kinds

`boot`, `time_anchor`, `data_gap` and `legacy_import` belonged to the telemetry journal of the
earlier design. They are never published; their names stay reserved (`registry.json` →
`reserved_event_kinds`). A missing stretch of records is not an event: it is an expected coverage gap.

## 8. Collector readiness heartbeat

A collector that is subscribed and whose database accepts writes publishes, about every 5 s, on
`localt/v1/collector/status` (QoS 0, not retained; fixture `collector/valid/ready.json`):

```json
{"schema_version":1,"kind":"collector_status","collector_id":"localt-pc-collector","status":"ready",
 "database_ready":true,"heartbeat_seq":"118","heartbeat_period_ms":5000,
 "accepted_payload_schemas":["localt.hydroponics.v1"]}
```

`status` is `ready`, `not_ready` or `stopping`. `database_ready`, `heartbeat_seq`,
`heartbeat_period_ms` (100–600,000) and `accepted_payload_schemas` are optional; unknown fields are
ignored; a message above 512 bytes is refused. The node (`hc::parseCollectorStatus`,
`hc::CollectorTracker`, host-tested) reports:

| Readiness | Condition |
| --- | --- |
| `logging_disabled` | PC logging switched off on the node |
| `unknown` | not connected, or connected with no heartbeat since the connection |
| `ready` | last heartbeat younger than 15 s (node monotonic time) says `ready`, `database_ready` is not false, and this payload schema is accepted |
| `not_ready` | last heartbeat younger than 15 s says otherwise |
| `no_recent_heartbeat` | the last heartbeat is older than 15 s |

A broker connection alone is never shown as "data saved". The heartbeat is diagnostic only: it is not
a command, not an acknowledgement and not a request for history, and readiness never gates local
control or manual outputs.

## 9. Delivery rules (`live_only`)

| Situation | Node behaviour |
| --- | --- |
| PC logging disabled | Nothing is created for the PC; no MQTT task or buffers |
| Broker unreachable | Control and the local interface continue; samples and events are not created for the PC; reconnection with backoff |
| Broker connected, collector stopped | Records are published at QoS 0 and lost at the broker; readiness shows `no_recent_heartbeat` or `unknown` |
| Publication fails | The attempt is counted, the connection is dropped and re-established; the record is not retried |
| Reconnection | Pending sample and events are cleared; new records start from fresh acquisitions; the first sample carries the present bottle and batch state |
| OTA maintenance | `updating`, nothing pending kept, `online` again only if the update fails |
| Reboot | New `boot_id`, `record_seq` restarts at 1; `/meta` carries the boot facts |

The PC stores what it receives while it is ready. It never requests node history and never
synthesizes missing samples; a missing stretch is shown as a coverage gap.

## 10. Time

* Every boot starts unsynced: `utc_ms: null`, `time_valid: false`, `quality: "unsynced"`. The node
  has no battery-backed clock, so this is true after every power cut, however short.
* The node polls only the configured LAN time server (no public fallback). After an accepted response
  records carry `synced`; after `holdover_min` (default 15) without resynchronization, `holdover`.
* A clock can also be supplied by an **operator's browser** (`POST /api/time`), which is the only
  source available on a node with no router and no Internet. `time.source_kind` names which it was:
  `none`, `ntp` or `operator_browser`. A node that already holds a valid clock is not overwritten
  unless the request says so explicitly, so opening the page on a device with the wrong date does
  not move the light schedules.
* There are no time-anchor records: a record created while unsynced stays undated. A PC may keep its
  own reception time beside it, labelled as reception time. A live sample is published within about
  2 s of its acquisition.
* A grow session exists exactly while it runs: Départ creates one and Arrêter ends it, so a
  `batch_ended` is always followed by a **new** `batch_id` rather than a resumption of the old one.
  Consumption, the hourly and daily budgets and any post-dose wait survive that boundary, because
  they belong to the ledger and not to the session; only the per-session totals restart.
* Output durations, mixing timers, waits, budgets, connection attempts and control deadlines use the
  monotonic clock only; a clock correction never changes them. The calendar is used for light
  schedules, the EC recipe phase and record timestamps, and for nothing else.
* A grow session may be created with no clock at all. It is then anchored on the monotonic clock and
  its records carry `utc_ms: null` as usual; when a clock arrives during the same power-on the
  session is dated retroactively, without restarting. `batch.age_basis` names the basis in force —
  `calendar`, `monotonic` or `unresolved` — and an `unresolved` age publishes `session_day` and
  `remaining_days` as `null`, never as `0`. The operator's correction is recorded as a
  `batch_created` event carrying the code `session_age_set_by_operator`.

## 11. PC-side mapping guidance

See `pc_integration/` for a tested pure-Python parser, normalizer and heartbeat builder, SQL guidance
and a Mosquitto + PostgreSQL live harness (its storage logic is tested offline with SQLite; it has not
been run against a broker). In summary:

* Subscribe at QoS 0 with a clean session; store the original JSON bytes; deduplicate on
  `(node_id, boot_id, record_seq)` with `record_seq` stored as an exact unsigned 64-bit value (for
  example `NUMERIC(20,0)` with a range check), never a blind cast to signed `BIGINT`.
* Store each measurement as one row per record and instance, with its **source**
  (`phec_modbus_rtu`, `phec_simulated`, or `analog_adc_v1` for revisions 1–6), unit, value (nullable),
  validity, quality, reason, time, age and calibration revision. PHEC rows add the frame identity
  (`sample_sequence`), the raw word, the decoded value, the control value and gate, and for EC the µS/cm
  value and the compensation provenance. Analog rows keep their per-channel time, ADC word,
  millivolts, calibration id and EC basis. Never average across sources, electrode profiles,
  calibration revisions or EC bases.
* Keep phases, holds, inhibitions, alarms, output ownership, manual outputs and actions as discrete
  events and annotations, not analog series; keep bottle quantities as estimates, `NULL` when unknown.
* Publish the readiness heartbeat; publish nothing else to the node.

## 12. Compatibility gaps (PC repository not available)

| Item | Status |
| --- | --- |
| Collector adapter for `localt.hydroponics.v1` | **Not implemented on the PC** (source absent): integration pending. Handoff in `pc_integration/`. |
| Collector readiness heartbeat | Not present on the PC as far as known; without it the node shows `no_recent_heartbeat` and control is unaffected. |
| Unsigned 64-bit `record_seq` in the database | Unverified; required by this contract. |
| pH/EC registry, charts, exports, coverage-gap display | Pending on the PC. |
| Broker ACLs | Recommended: this node may publish only `localt/v1/nodes/<node_id>/{records,availability,meta,health}` and read `localt/v1/collector/status` (`pc_integration/harness/mosquitto/acl.conf.example`). |
