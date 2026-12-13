# Collector implementation checklist: `localt.hydroponics.v1` (live-only)

For the owner of the LocalT PC repository. That repository was not available, so its file names are
unknown here: each row says what to locate and suggests search terms. Keep the change small: a live
subscription, the hydroponics parser, readiness, and normal database insertion.

## Locate in the PC repository

| # | Hook | Search for |
| --- | --- | --- |
| 1 | Collector MQTT subscription, session options and message callback | `localt/v1/nodes`, `subscribe(`, `clean_session`, `on_message` |
| 2 | Common envelope validation | `schema_version`, `boot_id`, `record_seq` |
| 3 | Payload-profile dispatch, including the AS7341 adapter | `payload_schema`, `as7341`, `f1_415` |
| 4 | Deduplicating insert and the declared type of `record_seq` | `ON CONFLICT`, `UNIQUE`, migrations creating the record table |
| 5 | ACK publication for durable profiles (leave it unchanged) | `"stored"`, `/ack`, `publish(` |
| 6 | An existing collector readiness or health indicator | `heartbeat`, `ready`, `health`, `status` |
| 7 | Sensor/measurement registry used by the API and charts | `unit`, `measurement`, `sensor_instance` |
| 8 | History, series and CSV export endpoints | FastAPI routers, `csv`, `StreamingResponse` |
| 9 | React/Plotly series, band, gap and marker configuration | `react-plotly`, `Plotly`, trace definitions |
| 10 | Retention worker | `retention`, `365`, scheduler |
| 11 | Node inventory from retained `/availability` and `/meta` | `availability`, `retain`, `meta` |

## Implement

- [ ] Port or vendor `localt_hydro/` with its `registry.json`; dispatch `payload_schema ==
      "localt.hydroponics.v1"` to it. Keep the AS7341 adapter, its ACKs and its stored records unchanged.
- [ ] Subscribe to `localt/v1/nodes/+/records` at QoS 0 with a clean, non-persistent session for this
      profile; the broker must not queue it for an offline collector.
- [ ] Validate the envelope identity first; the topic's node must equal `node_id`.
- [ ] Store `record_seq` exactly (see `sql/README.md`), with the raw bytes, their SHA-256 and a
      conflicts table.
- [ ] One transaction for the raw row and the typed rows. No ACK is needed for this profile (an ACK
      sent anyway is ignored by the node). Never request node history.
- [ ] Identity-valid record whose content fails validation: store it raw with a visible parse error,
      or discard it with a log entry.
- [ ] Measurement rows per instance with unit, validity, quality, reason, calibration id, EC basis and
      the uncompensated EC value; nulls preserved.
- [ ] Sample state with mode, phase, output owner and generation, schedules suspended, manual-review
      flag and all eight commanded outputs (`spare-mosfet-0` on GPIO17 is an unused output with no
      load: never a bottle channel).
- [ ] Bottle state from each sample's `inventory`: present state, estimated from commanded ON time;
      an unknown quantity stays NULL, never 0. Storing only changes is enough.
- [ ] Discrete events and the action lifecycle joined on `(node_id, boot_id, action_id)`; manual output
      events are commanded state, not feedback.
- [ ] Readiness heartbeat on `localt/v1/collector/status`: reuse the collector's existing readiness
      indicator if there is one, else add a 5 s loop with `build_collector_status` (`ready` only while
      subscribed and the database accepts writes; `stopping` on a clean exit).
- [ ] Charts: pH and EC per instance; break lines at invalid values, boot changes and gaps longer than
      1.5 × `acquisition.publication_period_ms`; historical bands from each record's targets; markers
      for actions, holds, alarms, manual mode, all-outputs-off, schedules and bottle edits.
- [ ] Show coverage gaps as expected ("collecteur arrêté ou PC déconnecté"), not as errors; never
      interpolate or backfill.
- [ ] Full-resolution CSV export of stored rows; retention up to 365 days by record UTC, else by
      reception time for unsynced records (labelled as reception time).
- [ ] Inventory from retained `/meta` (`delivery_mode`, capabilities) and `/availability`
      (`online`, `updating`, `offline`); `/health` shown as current diagnostics only.
- [ ] Broker accounts and ACLs as in `harness/mosquitto/acl.conf.example`; the collector account has
      no command authority.

## Accept

- [ ] `python -m unittest discover -s pc_integration/tests -v` passes with the vendored parser.
- [ ] `harness/publish_fixtures.py --confirm-test-archive --db <test archive>` against the collector on
      a test broker: every fixture PASS.
- [ ] A simulation node (`esp32dev_sim`, identity `sim-…`) logs through the collector: rows appear, and
      the node's badge says the collector is ready only while the heartbeat is fresh.
- [ ] Collector stopped for 5 minutes, then restarted: the node kept controlling; nothing from the
      outage arrives later; a coverage gap is shown; no duplicates or conflicts.
- [ ] Node rebooted: new `boot_id`; a gap at the boot change; nothing re-dated with the new boot's clock.
- [ ] Existing AS7341 records still ingest, chart, export and acknowledge as before.
