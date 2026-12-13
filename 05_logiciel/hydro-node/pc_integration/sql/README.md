# Storage guidance for `localt.hydroponics.v1` (live-only)

Mapped to the common LocalT identity contract. The PC database schema was not available, so the
tables in `localt_hydroponics_postgres.sql` are the development harness schema and a starting
point, **not** a migration for the production database. Map them onto its existing common record
table, profile/measurement registry and retention worker. Do not create another database or
per-device tables, and leave the AS7341 tables and adapter untouched.

## 1. Identity, deduplication, conflicts

* The key is `(node_id, boot_id, record_seq)`, shared by every payload profile.
* `record_seq` is an unsigned 64-bit counter sent as a decimal string. Store it exactly:
  `NUMERIC(20,0)` with `CHECK (record_seq BETWEEN 1 AND 18446744073709551615)`. If an integer column
  is mandatory, store `record_seq - 9223372036854775808` in a `BIGINT` (order-preserving and
  reversible) and convert at the edges. Never cast the value itself into a signed `BIGINT`.
* Keep the original payload bytes (`BYTEA`) and their SHA-256. The same key with identical bytes is a
  duplicate: count it. The same key with different bytes is a conflict: keep the stored row
  unchanged, record the conflict and alert.
* A live-only node never re-sends a record, so duplicates are rare (a broker bridge, a test tool).

## 2. Transaction

Insert the raw row and the typed rows in **one** transaction. Nothing is acknowledged to the node.
A record lost before the commit (collector crash, database down) is simply not stored: under this
profile that is an expected coverage gap, and the node will not send it again.

## 3. Typed rows

| Table | One row per | Notes |
| --- | --- | --- |
| `hydro_measurement` | sample record × sensor instance (`ph-0`, `ec-0`) | unavailable channels too: `value` NULL, `valid` false, `reason` set |
| `hydro_sample_state` | sample record | mode, phase, action state, hold, inhibitions, alarms, volume, output owner and generation, schedules suspended, manual-review flag, eight commanded outputs, targets in effect |
| `hydro_bottle_state` | changed bottle state | present state of a bottle slot; the harness stores a state only when it differs from the last one it stored (and again after a restart) |
| `hydro_event` | event record | common context columns plus the transmitted body as JSONB |
| (index on `hydro_event`) | `(node_id, boot_id, action_id)` | action lifecycle: `action_intent` → `action_started` → `action_ended`, or `action_refused`, later `action_reconciled` |

The earlier harness release also wrote `localt_time_anchor` (and defined the view
`hydro_measurement_dated`). The live-only profile retired time-anchor records; the script neither
writes nor drops them, so existing rows stay.

Rules:

* JSON `null` stays SQL `NULL`, never 0. Decimals are fixed-point with three fractional digits:
  store them as `NUMERIC`, never as floating point.
* Treat `valid = false` as a gap. Never average across a `calibration_id` change or across EC `basis`
  values (`ec_uncompensated` versus `ec25_assumed_temperature`).
* `phase`, `action_state`, `hold_reason`, `inhibitions`, `alarms`, output ownership and commanded
  outputs are discrete states: show them as steps or annotations, never as averaged analog series.
* Delivered volumes and bottle remainders are estimates from commanded ON time × calibrated rate
  (`delivery_basis`, `estimate_basis`); commanded outputs are not measured flow or light. An unknown
  bottle quantity is `NULL` (`basis = 'unknown'`), never 0, and a refill is not assumed to fill the
  bottle. Label all of them accordingly.
* `spare-mosfet-0` (GPIO17) is an unused MOSFET output with no load connected.

## 4. Time

* `record_utc_ms` and `observation_utc_ms` are the node's own UTC, NULL while it was unsynced.
* The live-only profile has no time-anchor records, so an unsynced record stays undated: order it
  within its boot by monotonic time, and never date it with another boot's clock.
* `first_received_at` is the collector's reception time. A live record is published within about 2 s
  of its acquisition, so reception time is a close upper bound, but show it as reception time, not as
  measurement time.
* The firmware's SNTP client reports no uncertainty (`uncertainty_ms` null).

## 5. Coverage gaps

The view `hydro_sample_coverage_gap` lists, per node and in reception order, each new `boot_id` and
each pair of samples of one boot more than 1.5 publication periods apart. These gaps are expected
(collector stopped, PC or broker offline, node rebooting). Show them; never fill them.

## 6. Retention (up to 365 days)

Age a record by its original UTC, else by `first_received_at`. Delete typed and raw rows together;
keep conflict rows at least as long as the raw row.

## 7. Charts and exports

* Series per `node_id` + `sensor_instance` + `unit` (+ `basis` for EC). Break lines at invalid values,
  `boot_id` changes and coverage gaps.
* Draw target lines and bands from each record's `targets`, not from current settings.
* Event markers: `action_*` (pump instance, role at the time, requested and estimated mL), `hold_*`,
  `alarm_*`, `water_*`, `manual_mode_*`, `manual_output_changed`, `all_outputs_off`, `schedules_*`,
  `inventory_*`, `config_changed`, `ota_*`.
* Full-resolution CSV columns: `node_id, boot_id, record_seq, sensor_instance, measurement_key, unit,
  value, valid, quality, reason, calibration_id, basis, observation_mono_us, record_utc_ms,
  received_at, time_quality, firmware_version, config_revision, simulated`.

## 8. Pending (needs the PC repository)

Mapping onto the real tables, migration scripts, API endpoints, UI registration and their tests.
