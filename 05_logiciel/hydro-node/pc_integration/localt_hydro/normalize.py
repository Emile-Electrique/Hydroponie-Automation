"""Typed rows for PC storage, derived from validated localt.hydroponics.v1 records (live_only).

One measurement row per sample and sensor instance; discrete controller, output-ownership and
water state per sample; the present state of the four bottle slots; one row per event; action
lifecycle rows. Nothing here averages, interpolates, re-dates or fills data: unavailable values
stay None and a record's original time fields are never rewritten.

Every measurement row says where its value came from (measurement_source). PHEC rows
(phec_modbus_rtu / phec_simulated) carry the five channels of one Modbus frame with the raw
register word and the decoded value; their EC is sensor-reported with an undocumented
temperature basis and is NEVER EC25. Analog rows (analog_adc_v1, firmware revisions 1-6) keep
their own columns -- ADC word, millivolts, per-channel acquisition time, EC basis -- exactly as
they were published. Never aggregate or compare across sources without that distinction.

The node publishes live and never backfills, so a stretch without samples (collector, broker or
database unavailable, node rebooting) is an expected coverage gap. coverage_gaps() reports those
gaps from the samples that were received; it never synthesizes values for them.
"""

from __future__ import annotations

from dataclasses import dataclass
from decimal import Decimal
from typing import Any, Dict, Iterable, List, Optional, Tuple

from .parser import ANALOG_PROFILE, Record, RecordKey

PHEC_CHANNELS = ("ph", "ec_ms_cm", "temperature_c", "tds_ppm", "salinity_ppm")
ANALOG_CHANNELS = ("ph", "ec_ms_cm")


def _round_div(numerator: int, denominator: int) -> int:
    """Integer division rounded to the nearest integer, halves away from zero."""
    quotient, remainder = divmod(abs(numerator), denominator)
    if 2 * remainder >= denominator:
        quotient += 1
    return quotient if numerator >= 0 else -quotient


@dataclass(frozen=True)
class MeasurementRow:
    node_id: str
    boot_id: str
    record_seq: int
    measurement_source: str  # phec_modbus_rtu | phec_simulated | analog_adc_v1
    sensor_instance: str
    measurement_key: str
    unit: str
    value: Optional[Decimal]  # analog EC: on the selected basis; PHEC EC: sensor-reported, never EC25
    valid: bool
    quality: str
    reason: Optional[str]
    observation_mono_us: Optional[int]  # analog: the channel's own acquisition; PHEC: the frame's receipt
    age_ms: Optional[int]
    calibration_revision: Optional[int]  # analog: calibration object; PHEC: sensor calibration revision
    # PHEC only (None on analog rows)
    sample_sequence: Optional[int]  # with node_id and boot_id: the frame identity
    decoded_value: Optional[Decimal]  # decoded whether or not usable; diagnostic only
    raw_register: Optional[int]
    control_value: Optional[Decimal]  # pH and EC: the controller's median
    gate: Optional[str]  # pH and EC: the loop's sensor gate
    us_cm: Optional[Decimal]  # EC in uS/cm
    compensation: Optional[str]  # EC: sensor_reported_not_documented
    electrode_profile: Optional[str]
    link_state: Optional[str]
    measurement_state: Optional[str]
    # Analog only (None on PHEC rows)
    calibration_id: Optional[str]
    basis: Optional[str]  # EC only
    uncompensated_ms_cm: Optional[Decimal]  # EC only
    ec25_ms_cm: Optional[Decimal]  # EC only
    assumed_temperature_c: Optional[Decimal]
    filtered_value: Optional[Decimal]
    raw_adc: Optional[int]
    adc_mv: Optional[int]
    loop_current_ma: Optional[Decimal]  # pH only
    warnings: Tuple[str, ...]
    record_mono_start_us: int
    record_utc_ms: Optional[int]  # original UTC of the cycle start, None when the node had none
    observation_utc_ms: Optional[int]  # from the record's own UTC only; never from another record
    time_quality: str
    config_revision: Optional[int]
    firmware_version: str
    simulated: bool


@dataclass(frozen=True)
class SampleStateRow:
    node_id: str
    boot_id: str
    record_seq: int
    mono_start_us: int
    mono_end_us: int
    utc_ms: Optional[int]
    time_quality: str
    publication_period_ms: Optional[int]
    batch_id: Optional[str]
    mode: str
    phase: str
    action_state: str
    hold_reason: Optional[str]
    inhibitions: Tuple[str, ...]
    alarms: Tuple[str, ...]
    mix_remaining_s: Optional[int]
    cooldown_remaining_s: Optional[int]
    next_decision_s: Optional[int]
    active_action_id: Optional[int]
    targets: Optional[Dict[str, Any]]
    sample_valid: bool
    errors: Tuple[str, ...]
    volume_l: Optional[Decimal]
    volume_basis: Optional[str]
    volume_confirmation_age_s: Optional[int]
    volume_confirmation_expired: Optional[bool]
    outputs_commanded: Dict[str, bool]  # commanded software state of all eight outputs, not feedback
    circulation_reason: str
    output_owner: Optional[str]  # automatic | manual | maintenance
    output_generation: Optional[int]
    schedules_suspended: Optional[bool]
    # The two independent regulation loops, as the node had them at this sample.
    ec_loop_enabled: Optional[bool]
    ph_loop_enabled: Optional[bool]
    inventory_revision: Optional[int]
    additions_estimated: Optional[Dict[str, Any]]
    revisions: Optional[Dict[str, int]]
    config_revision: Optional[int]


@dataclass(frozen=True)
class BottleRow:
    """Present state of one bottle slot in one sample: an estimate from commanded ON time, not measured."""

    node_id: str
    boot_id: str
    record_seq: int
    bottle_id: str
    label: Optional[str]
    pump: Optional[str]
    role: Optional[str]
    capacity_ml: Optional[Decimal]
    remaining_ml: Optional[Decimal]  # None when unknown: never zero
    saved_remaining_ml: Optional[Decimal]
    basis: str  # entered | estimated | unknown
    uncertain: bool
    uncertainty: Tuple[str, ...]
    low_ml: Optional[Decimal]
    low: bool
    empty: bool
    level_state: str  # ok | low | empty | unknown -- computed on the controller
    running: Optional[str]
    bottle_revision: int
    inventory_revision: int
    updated_utc_ms: Optional[int]
    record_mono_start_us: int
    record_utc_ms: Optional[int]
    time_quality: str
    estimate_basis: str

    def state_key(self) -> Tuple[Any, ...]:
        """The bottle's own state without record identity, time or the other slots' revision."""
        return (self.label, self.pump, self.role, self.capacity_ml, self.remaining_ml, self.saved_remaining_ml,
                self.basis, self.uncertain, self.uncertainty, self.low_ml, self.low, self.empty,
                self.level_state, self.running, self.bottle_revision, self.updated_utc_ms)


@dataclass(frozen=True)
class EventRow:
    node_id: str
    boot_id: str
    record_seq: int
    kind: str
    category: str  # "engine" or "system"
    mono_us: int
    utc_ms: Optional[int]
    time_quality: str
    batch_id: Optional[str]
    mode: Optional[str]
    phase: Optional[str]
    prior_phase: Optional[str]
    hold_reason: Optional[str]
    action_id: Optional[int]
    request_id: Optional[str]
    config_revision: int
    body: Dict[str, Any]  # as transmitted: decimal strings stay strings, numbers are Decimal


@dataclass(frozen=True)
class ActionRow:
    node_id: str
    boot_id: str
    record_seq: int
    event_kind: str
    action_id: int
    op_id: Optional[int]
    request_id: Optional[str]
    batch_id: Optional[str]
    actuator_instance: Optional[str]
    role_at_action: str
    action_kind: str
    outcome: str
    startup_stage: Optional[int]
    requested_ml: Optional[Decimal]
    commanded_runtime_ms: Optional[int]
    elapsed_on_ms: Optional[int]  # measured ON time; not proof that liquid moved
    estimated_delivered_ml: Optional[Decimal]
    budget_reserved_ml: Optional[Decimal]
    into_reservoir: Optional[bool]
    delivery_rate_ml_per_s: Optional[Decimal]
    delivery_basis: str
    reason: Optional[str]
    mono_us: int
    utc_ms: Optional[int]


@dataclass(frozen=True)
class CoverageGap:
    """A stretch without received samples between two samples of one node. Expected; never filled."""

    node_id: str
    before: RecordKey  # last sample received before the gap
    after: RecordKey  # first sample received after it
    reason: str  # "new_boot" or "samples_not_received"
    interval_ms: Optional[int]  # monotonic time between the two cycles; None across boots
    expected_period_ms: Optional[int]


def measurement_rows(record: Record) -> List[MeasurementRow]:
    """One row per channel, including unavailable ones.

    PHEC samples: five rows (phec-0/ph, /ec, /temperature, /tds, /salinity) from one frame.
    Analog samples (firmware revisions 1-6): two rows (ph-0, ec-0) with their original fields.
    """
    if not record.is_sample:
        raise ValueError("measurement rows come from sample records only")
    analog = record.profile == ANALOG_PROFILE
    fields = record.fields
    time = fields["time"]
    revisions = fields["revisions"]
    acquisition = fields["acquisition"]
    source = record.measurement_source
    rows = []
    for key in (ANALOG_CHANNELS if analog else PHEC_CHANNELS):
        channel = fields["measurements"][key]
        if analog:
            # Each analog channel was acquired at its own time.
            observation = channel["mono_us"]
            calibration_revision = revisions["calibration"] if revisions is not None else None
        else:
            # The five PHEC channels are one frame, received at the start of the cycle.
            observation = time["mono_start_us"] if channel["raw"] is not None else None
            calibration_revision = revisions["sensor_calibration"] if revisions is not None else None
        observation_utc = None
        if time["utc_ms"] is not None and observation is not None:
            observation_utc = time["utc_ms"] + _round_div(observation - time["mono_start_us"], 1000)
        rows.append(MeasurementRow(
            node_id=record.key.node_id,
            boot_id=record.key.boot_id,
            record_seq=record.key.record_seq,
            measurement_source=source,
            sensor_instance=channel["sensor_instance"],
            measurement_key=key,
            unit=channel["unit"],
            value=channel["value"],
            valid=channel["valid"],
            quality=channel["quality"],
            reason=channel["reason"],
            observation_mono_us=observation,
            age_ms=channel["age_ms"],
            calibration_revision=calibration_revision,
            sample_sequence=None if analog else acquisition["sample_sequence"],
            decoded_value=None if analog else channel["decoded_value"],
            raw_register=None if analog else channel["raw"],
            control_value=None if analog else channel.get("control_value"),
            gate=None if analog else channel.get("gate"),
            us_cm=None if analog else channel.get("us_cm"),
            compensation=None if analog else channel.get("compensation"),
            electrode_profile=None if analog else acquisition["electrode_profile"],
            link_state=None if analog else acquisition["link_state"],
            measurement_state=None if analog else acquisition["measurement_state"],
            calibration_id=channel["calibration_id"] if analog else None,
            basis=channel.get("basis") if analog else None,
            uncompensated_ms_cm=channel.get("uncompensated_ms_cm") if analog else None,
            ec25_ms_cm=channel.get("ec25_ms_cm") if analog else None,
            assumed_temperature_c=channel.get("assumed_temperature_c") if analog else None,
            filtered_value=channel["filtered_value"] if analog else None,
            raw_adc=channel["raw_adc"] if analog else None,
            adc_mv=channel["adc_mv"] if analog else None,
            loop_current_ma=channel.get("loop_current_ma") if analog else None,
            warnings=tuple(channel["warnings"]) if analog else (),
            record_mono_start_us=time["mono_start_us"],
            record_utc_ms=time["utc_ms"],
            observation_utc_ms=observation_utc,
            time_quality=time["quality"],
            config_revision=fields["config_revision"],
            firmware_version=fields["firmware_version"],
            simulated=fields["simulated"],
        ))
    return rows


def sample_state_row(record: Record) -> SampleStateRow:
    """Discrete controller, ownership, water and output state of one sample (never averaged)."""
    if not record.is_sample:
        raise ValueError("sample state comes from sample records only")
    fields = record.fields
    time = fields["time"]
    control = fields["control"]
    water = fields["water"]
    actuators = fields["actuators"]
    inventory = fields["inventory"]
    return SampleStateRow(
        node_id=record.key.node_id,
        boot_id=record.key.boot_id,
        record_seq=record.key.record_seq,
        mono_start_us=time["mono_start_us"],
        mono_end_us=time["mono_end_us"],
        utc_ms=time["utc_ms"],
        time_quality=time["quality"],
        publication_period_ms=fields["acquisition"]["publication_period_ms"],
        batch_id=fields["batch_id"],
        mode=control["mode"],
        phase=control["phase"],
        action_state=control["action_state"],
        hold_reason=control["hold_reason"],
        inhibitions=tuple(control["inhibitions"]),
        alarms=tuple(control["alarms"]),
        mix_remaining_s=control["mix_remaining_s"],
        cooldown_remaining_s=control["cooldown_remaining_s"],
        next_decision_s=control["next_decision_s"],
        active_action_id=control["active_action_id"],
        targets=control["targets"],
        sample_valid=fields["quality"]["sample_valid"],
        errors=tuple(fields["quality"]["errors"]),
        volume_l=water["volume_l"] if water is not None else None,
        volume_basis=water["basis"] if water is not None else None,
        volume_confirmation_age_s=water["confirmation_age_s"] if water is not None else None,
        volume_confirmation_expired=water["confirmation_expired"] if water is not None else None,
        outputs_commanded={name: output["commanded_on"] for name, output in actuators.items()},
        circulation_reason=actuators["circulation-0"]["reason"],
        output_owner=control["output_owner"],
        output_generation=control["output_generation"],
        schedules_suspended=control["schedules_suspended"],
        ec_loop_enabled=control["ec_loop_enabled"],
        ph_loop_enabled=control["ph_loop_enabled"],
        inventory_revision=inventory["revision"] if inventory is not None else None,
        additions_estimated=fields["additions_estimated"],
        revisions=fields["revisions"],
        config_revision=fields["config_revision"],
    )


def bottle_rows(record: Record) -> List[BottleRow]:
    """The four bottle slots of a sample (present state, not a transaction history); [] without inventory."""
    if not record.is_sample:
        raise ValueError("bottle rows come from sample records only")
    fields = record.fields
    inventory = fields["inventory"]
    if inventory is None:
        return []
    time = fields["time"]
    return [
        BottleRow(
            node_id=record.key.node_id,
            boot_id=record.key.boot_id,
            record_seq=record.key.record_seq,
            bottle_id=bottle["id"],
            label=bottle["label"],
            pump=bottle["pump"],
            role=bottle["role"],
            capacity_ml=bottle["capacity_ml"],
            remaining_ml=bottle["remaining_ml"],
            saved_remaining_ml=bottle["saved_remaining_ml"],
            basis=bottle["basis"],
            uncertain=bottle["uncertain"],
            uncertainty=tuple(bottle["uncertainty"]),
            low_ml=bottle["low_ml"],
            low=bottle["low"],
            empty=bottle["empty"],
            level_state=bottle["level_state"],
            running=bottle["running"],
            bottle_revision=bottle["revision"],
            inventory_revision=inventory["revision"],
            updated_utc_ms=bottle["updated_utc_ms"],
            record_mono_start_us=time["mono_start_us"],
            record_utc_ms=time["utc_ms"],
            time_quality=time["quality"],
            estimate_basis=inventory["estimate_basis"],
        )
        for bottle in inventory["bottles"]
    ]


def event_row(record: Record) -> EventRow:
    if record.is_sample:
        raise ValueError("event rows come from event records only")
    fields = record.fields
    time = fields["time"]
    body = fields[record.kind]
    control = fields.get("control")
    return EventRow(
        node_id=record.key.node_id,
        boot_id=record.key.boot_id,
        record_seq=record.key.record_seq,
        kind=record.kind,
        category=record.category,
        mono_us=time["mono_us"],
        utc_ms=time["utc_ms"],
        time_quality=time["quality"],
        batch_id=fields.get("batch_id"),
        mode=control["mode"] if control is not None else None,
        phase=control["phase"] if control is not None else None,
        prior_phase=control["prior_phase"] if control is not None else None,
        hold_reason=control["hold_reason"] if control is not None else None,
        action_id=body.get("action_id"),
        request_id=body.get("request_id"),
        config_revision=fields["config_revision"],
        body=record.document[record.kind],
    )


def action_row(record: Record) -> Optional[ActionRow]:
    """Action lifecycle row for action_* events, else None."""
    if record.is_sample or not record.kind.startswith("action_"):
        return None
    body = record.fields[record.kind]
    time = record.fields["time"]
    return ActionRow(
        node_id=record.key.node_id,
        boot_id=record.key.boot_id,
        record_seq=record.key.record_seq,
        event_kind=record.kind,
        action_id=body["action_id"],
        op_id=body["op_id"],
        request_id=body["request_id"],
        batch_id=record.fields["batch_id"],
        actuator_instance=body["actuator_instance"],
        role_at_action=body["role_at_action"],
        action_kind=body["action_kind"],
        outcome=body["outcome"],
        startup_stage=body["startup_stage"],
        requested_ml=body["requested_ml"],
        commanded_runtime_ms=body["commanded_runtime_ms"],
        elapsed_on_ms=body["elapsed_on_ms"],
        estimated_delivered_ml=body["estimated_delivered_ml"],
        budget_reserved_ml=body["budget_reserved_ml"],
        into_reservoir=body["into_reservoir"],
        delivery_rate_ml_per_s=body["delivery_rate_ml_per_s"],
        delivery_basis=body["delivery_basis"],
        reason=body["reason"],
        mono_us=time["mono_us"],
        utc_ms=time["utc_ms"],
    )


def coverage_gaps(samples: Iterable[SampleStateRow], factor: Decimal = Decimal("1.5")) -> List[CoverageGap]:
    """Gaps between consecutive samples of each node, taken in the order given (normally receive order).

    A gap is a new boot_id, or two cycles of the same boot further apart than factor x the
    publication period of the later sample. Charts break their lines there; nothing is filled in.
    """
    last: Dict[str, SampleStateRow] = {}
    gaps: List[CoverageGap] = []
    for row in samples:
        previous = last.get(row.node_id)
        last[row.node_id] = row
        if previous is None:
            continue
        before = RecordKey(previous.node_id, previous.boot_id, previous.record_seq)
        after = RecordKey(row.node_id, row.boot_id, row.record_seq)
        if previous.boot_id != row.boot_id:
            gaps.append(CoverageGap(row.node_id, before, after, "new_boot", None, row.publication_period_ms))
            continue
        period = row.publication_period_ms
        interval_us = row.mono_start_us - previous.mono_start_us
        if period is not None and interval_us > factor * period * 1000:
            gaps.append(CoverageGap(row.node_id, before, after, "samples_not_received",
                                    _round_div(interval_us, 1000), period))
    return gaps
