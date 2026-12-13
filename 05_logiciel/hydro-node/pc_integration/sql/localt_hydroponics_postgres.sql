-- localt_hydroponics_postgres.sql
--
-- PostgreSQL tables used by the LocalT hydroponics DEVELOPMENT HARNESS
-- (pc_integration/harness) for the live_only delivery profile, and a concrete
-- starting point for the production collector's migration. The production PC
-- database schema was not available when this file was written: map these
-- tables onto its existing common record table, profile/measurement registry and
-- retention worker instead of creating a parallel database or per-device tables.
-- See pc_integration/sql/README.md.
--
-- Live-only: rows exist only for records the collector received while it was
-- running. Missing stretches are expected coverage gaps (hydro_sample_coverage_gap);
-- nothing is backfilled and nothing is acknowledged to the node.
--
-- Idempotent: safe to execute repeatedly, including on a database created by the
-- earlier harness release (new columns are added; existing tables, including the
-- no longer written localt_time_anchor, keep their rows). Written for PostgreSQL 12
-- or newer; not executed against a PostgreSQL server in the firmware repository.

-- ---------------------------------------------------------------------------
-- Common archive: one row per (node_id, boot_id, record_seq), original bytes.
-- ---------------------------------------------------------------------------
CREATE TABLE IF NOT EXISTS localt_record (
    node_id           TEXT          NOT NULL CHECK (node_id ~ '^[A-Za-z0-9][A-Za-z0-9_-]{0,63}$'),
    boot_id           TEXT          NOT NULL CHECK (boot_id ~ '^[0-9a-f]{32}$'),
    record_seq        NUMERIC(20,0) NOT NULL CHECK (record_seq BETWEEN 1 AND 18446744073709551615),
    payload_schema    TEXT,
    kind              TEXT          NOT NULL,
    payload           BYTEA         NOT NULL,  -- original bytes, never rewritten
    payload_sha256    BYTEA         NOT NULL CHECK (octet_length(payload_sha256) = 32),
    parse_status      TEXT          NOT NULL CHECK (parse_status IN ('parsed', 'unparsed')),
    parse_error       TEXT,
    first_received_at TIMESTAMPTZ   NOT NULL DEFAULT now(),
    last_received_at  TIMESTAMPTZ   NOT NULL DEFAULT now(),
    receive_count     INTEGER       NOT NULL DEFAULT 1,
    PRIMARY KEY (node_id, boot_id, record_seq)
);

-- Different bytes under a stored identity: observable, never a replacement.
CREATE TABLE IF NOT EXISTS localt_record_conflict (
    id               BIGSERIAL     PRIMARY KEY,
    node_id          TEXT          NOT NULL,
    boot_id          TEXT          NOT NULL,
    record_seq       NUMERIC(20,0) NOT NULL,
    stored_sha256    BYTEA         NOT NULL,
    received_sha256  BYTEA         NOT NULL,
    received_payload BYTEA         NOT NULL,
    received_at      TIMESTAMPTZ   NOT NULL DEFAULT now()
);

-- ---------------------------------------------------------------------------
-- Typed hydroponics rows (written in the same transaction as localt_record).
-- ---------------------------------------------------------------------------
-- One row per sample record and sensor instance, including unavailable channels: value is
-- NULL with valid = false and a reason, never zero.
--
-- Two acquisition sources, never mixed (measurement_source):
--   phec_modbus_rtu / phec_simulated  firmware revision 7 on: five rows per sample
--       (phec-0/ph, /ec, /temperature, /tds, /salinity) from ONE Modbus frame, identified by
--       (node_id, boot_id, sample_sequence). EC is sensor-reported with an UNDOCUMENTED
--       temperature basis: it is never EC25 and never comparable with an analog EC25 value.
--   analog_adc_v1  firmware revisions 1-6: two rows (ph-0, ec-0) from the ESP32 ADC, each with
--       its own acquisition time, ADC word and millivolts; EC on the basis named in `basis`.
--       Rows written before this column existed have measurement_source NULL: they are
--       analog_adc_v1 and keep exactly the meaning they were stored with.
CREATE TABLE IF NOT EXISTS hydro_measurement (
    node_id               TEXT          NOT NULL,
    boot_id               TEXT          NOT NULL,
    record_seq            NUMERIC(20,0) NOT NULL,
    sensor_instance       TEXT          NOT NULL,
    measurement_source    TEXT,                     -- phec_modbus_rtu | phec_simulated | analog_adc_v1
    measurement_key       TEXT          NOT NULL,   -- ph | ec_ms_cm | temperature_c | tds_ppm | salinity_ppm
    unit                  TEXT          NOT NULL,   -- pH | mS/cm | degC | ppm
    value                 NUMERIC(16,5),            -- analog EC: selected basis; PHEC EC: sensor-reported
    valid                 BOOLEAN       NOT NULL,
    quality               TEXT          NOT NULL,
    reason                TEXT,
    observation_mono_us   NUMERIC(20,0),            -- analog: the channel's own time; PHEC: the frame's
    age_ms                BIGINT,
    -- PHEC only
    sample_sequence       NUMERIC(20,0),            -- frame identity with node_id and boot_id
    decoded_value         NUMERIC(16,5),            -- decoded regardless of validity (diagnostic)
    raw_register          INTEGER,                  -- the Modbus register word
    control_value         NUMERIC(16,5),            -- pH and EC: the controller's median
    gate                  TEXT,                     -- pH and EC: the loop's sensor gate
    us_cm                 NUMERIC(14,2),            -- EC in uS/cm
    compensation          TEXT,                     -- EC: sensor_reported_not_documented
    electrode_profile     TEXT,                     -- k0_1 | k1 | k10 | unconfirmed
    link_state            TEXT,
    measurement_state     TEXT,
    -- analog only (and calibration_revision: analog calibration object / PHEC sensor calibration)
    calibration_id        TEXT,
    calibration_revision  INTEGER,
    basis                 TEXT,                     -- EC: ec_uncompensated | ec25_assumed_temperature
    uncompensated_ms_cm   NUMERIC(14,3),
    ec25_ms_cm            NUMERIC(14,3),
    assumed_temperature_c NUMERIC(8,2),
    filtered_value        NUMERIC(14,3),
    raw_adc               INTEGER,
    adc_mv                INTEGER,
    loop_current_ma       NUMERIC(10,3),
    record_mono_start_us  NUMERIC(20,0) NOT NULL,
    record_utc_ms         BIGINT,                   -- original UTC of the cycle start, NULL if unsynced
    observation_utc_ms    BIGINT,                   -- from the record's own UTC only
    time_quality          TEXT          NOT NULL,
    config_revision       BIGINT,
    firmware_version      TEXT          NOT NULL,
    simulated             BOOLEAN       NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq, sensor_instance),
    FOREIGN KEY (node_id, boot_id, record_seq) REFERENCES localt_record (node_id, boot_id, record_seq)
);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS uncompensated_ms_cm NUMERIC(14,3);
-- Revision 7 (PHEC). Existing analog rows keep their values and columns; the new columns stay
-- NULL on them. Widening the scale of `value` keeps every stored value exactly.
ALTER TABLE hydro_measurement ALTER COLUMN value TYPE NUMERIC(16,5);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS measurement_source TEXT;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS sample_sequence NUMERIC(20,0);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS decoded_value NUMERIC(16,5);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS raw_register INTEGER;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS control_value NUMERIC(16,5);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS gate TEXT;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS us_cm NUMERIC(14,2);
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS compensation TEXT;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS electrode_profile TEXT;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS link_state TEXT;
ALTER TABLE hydro_measurement ADD COLUMN IF NOT EXISTS measurement_state TEXT;
CREATE INDEX IF NOT EXISTS hydro_measurement_source
    ON hydro_measurement (node_id, measurement_source, sensor_instance, observation_utc_ms);
CREATE INDEX IF NOT EXISTS hydro_measurement_series
    ON hydro_measurement (node_id, sensor_instance, observation_utc_ms);

-- Discrete controller, output-ownership, water and commanded-output state per sample
-- (never averaged).
CREATE TABLE IF NOT EXISTS hydro_sample_state (
    node_id                             TEXT          NOT NULL,
    boot_id                             TEXT          NOT NULL,
    record_seq                          NUMERIC(20,0) NOT NULL,
    mono_start_us                       NUMERIC(20,0) NOT NULL,
    mono_end_us                         NUMERIC(20,0) NOT NULL,
    utc_ms                              BIGINT,
    time_quality                        TEXT          NOT NULL,
    publication_period_ms               INTEGER,
    batch_id                            TEXT,
    mode                                TEXT          NOT NULL,
    phase                               TEXT          NOT NULL,
    action_state                        TEXT          NOT NULL,
    hold_reason                         TEXT,
    inhibitions                         TEXT[]        NOT NULL,
    alarms                              TEXT[]        NOT NULL,
    sample_valid                        BOOLEAN       NOT NULL,
    errors                              TEXT[]        NOT NULL,
    active_action_id                    NUMERIC(20,0),
    volume_l                            NUMERIC(14,3),
    volume_basis                        TEXT,
    volume_confirmation_expired         BOOLEAN,
    outputs_commanded                   JSONB         NOT NULL,  -- all eight outputs, commanded state, not feedback
    circulation_reason                  TEXT          NOT NULL,
    output_owner                        TEXT,                    -- automatic | manual | maintenance
    output_generation                   BIGINT,
    schedules_suspended                 BOOLEAN,
    ec_loop_enabled BOOLEAN,
    ph_loop_enabled BOOLEAN,
    inventory_revision                  INTEGER,
    targets                             JSONB,                   -- bands in effect when the record was created
    config_revision                     BIGINT,
    PRIMARY KEY (node_id, boot_id, record_seq),
    FOREIGN KEY (node_id, boot_id, record_seq) REFERENCES localt_record (node_id, boot_id, record_seq)
);
ALTER TABLE hydro_sample_state
    ADD COLUMN IF NOT EXISTS publication_period_ms INTEGER,
    ADD COLUMN IF NOT EXISTS output_owner TEXT,
    ADD COLUMN IF NOT EXISTS output_generation BIGINT,
    ADD COLUMN IF NOT EXISTS schedules_suspended BOOLEAN,
    ADD COLUMN IF NOT EXISTS ec_loop_enabled BOOLEAN,
    ADD COLUMN IF NOT EXISTS ph_loop_enabled BOOLEAN,
    ADD COLUMN IF NOT EXISTS inventory_revision INTEGER;

-- Present state of a bottle slot as reported by a sample: an estimate from commanded ON
-- time x calibrated rate, never measured. The harness stores a bottle's state only when
-- it differs from the last state it stored for that node and bottle (and again after a
-- collector restart). This is not a refill/dose transaction history.
CREATE TABLE IF NOT EXISTS hydro_bottle_state (
    node_id              TEXT          NOT NULL,
    boot_id              TEXT          NOT NULL,
    record_seq           NUMERIC(20,0) NOT NULL,
    bottle_id            TEXT          NOT NULL CHECK (bottle_id IN ('bottle-1', 'bottle-2', 'bottle-3', 'bottle-4')),
    label                TEXT,
    pump                 TEXT,
    role                 TEXT,
    capacity_ml          NUMERIC(14,3),
    remaining_ml         NUMERIC(14,3),            -- NULL when unknown: never zero
    saved_remaining_ml   NUMERIC(14,3),
    basis                TEXT          NOT NULL,   -- entered | estimated | unknown
    uncertain            BOOLEAN       NOT NULL,
    uncertainty          TEXT[]        NOT NULL,
    low_ml               NUMERIC(14,3),
    low                  BOOLEAN       NOT NULL,
    empty                BOOLEAN       NOT NULL,
    running              TEXT,                     -- finite_action | manual_latch
    bottle_revision      INTEGER       NOT NULL,
    inventory_revision   INTEGER       NOT NULL,
    updated_utc_ms       BIGINT,
    record_mono_start_us NUMERIC(20,0) NOT NULL,
    record_utc_ms        BIGINT,
    time_quality         TEXT          NOT NULL,
    estimate_basis       TEXT          NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq, bottle_id),
    FOREIGN KEY (node_id, boot_id, record_seq) REFERENCES localt_record (node_id, boot_id, record_seq),
    CHECK (basis <> 'unknown' OR (remaining_ml IS NULL AND saved_remaining_ml IS NULL))
);

-- One row per event record; body is the transmitted body object.
CREATE TABLE IF NOT EXISTS hydro_event (
    node_id         TEXT          NOT NULL,
    boot_id         TEXT          NOT NULL,
    record_seq      NUMERIC(20,0) NOT NULL,
    kind            TEXT          NOT NULL,
    category        TEXT          NOT NULL CHECK (category IN ('engine', 'system')),
    mono_us         NUMERIC(20,0) NOT NULL,
    utc_ms          BIGINT,
    time_quality    TEXT          NOT NULL,
    batch_id        TEXT,
    mode            TEXT,
    phase           TEXT,
    prior_phase     TEXT,
    hold_reason     TEXT,
    action_id       NUMERIC(20,0),
    request_id      TEXT,
    config_revision BIGINT,
    body            JSONB         NOT NULL,
    PRIMARY KEY (node_id, boot_id, record_seq),
    FOREIGN KEY (node_id, boot_id, record_seq) REFERENCES localt_record (node_id, boot_id, record_seq)
);
CREATE INDEX IF NOT EXISTS hydro_event_action ON hydro_event (node_id, boot_id, action_id)
    WHERE action_id IS NOT NULL;

-- ---------------------------------------------------------------------------
-- Expected coverage gaps between received samples of one node, in receive order:
-- a new boot, or two cycles of one boot more than 1.5 publication periods apart.
-- Charts break their lines here; nothing is interpolated or backfilled.
-- ---------------------------------------------------------------------------
CREATE OR REPLACE VIEW hydro_sample_coverage_gap AS
SELECT node_id,
       previous_boot_id,
       previous_record_seq,
       boot_id,
       record_seq,
       CASE WHEN previous_boot_id <> boot_id THEN 'new_boot' ELSE 'samples_not_received' END AS reason,
       CASE WHEN previous_boot_id = boot_id
            THEN ROUND((mono_start_us - previous_mono_start_us) / 1000.0)::BIGINT END AS interval_ms,
       publication_period_ms AS expected_period_ms,
       previous_received_at,
       received_at
FROM (
    SELECT s.node_id, s.boot_id, s.record_seq, s.mono_start_us, s.publication_period_ms,
           r.first_received_at                 AS received_at,
           LAG(s.boot_id) OVER w               AS previous_boot_id,
           LAG(s.record_seq) OVER w            AS previous_record_seq,
           LAG(s.mono_start_us) OVER w         AS previous_mono_start_us,
           LAG(r.first_received_at) OVER w     AS previous_received_at
    FROM hydro_sample_state s
    JOIN localt_record r
      ON r.node_id = s.node_id AND r.boot_id = s.boot_id AND r.record_seq = s.record_seq
    WINDOW w AS (PARTITION BY s.node_id ORDER BY r.first_received_at, s.boot_id, s.mono_start_us)
) ordered
WHERE previous_boot_id IS NOT NULL
  AND (previous_boot_id <> boot_id
       OR (publication_period_ms IS NOT NULL
           AND mono_start_us - previous_mono_start_us > 1.5 * 1000 * publication_period_ms));
