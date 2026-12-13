#include "hc_types.h"

#include <cstring>

namespace hc {

const char *channelQualityName(uint8_t q) {
  switch (q) {
  case kQualOk: return "ok";
  case kQualNotAcquired: return "not_acquired";
  case kQualDisabled: return "disabled_in_configuration";
  case kQualUncalibrated: return "uncalibrated";
  case kQualClippedHigh: return "adc_clipped_high";
  case kQualClippedLow: return "adc_clipped_low";
  case kQualLoopLow: return "loop_current_low";
  case kQualLoopHigh: return "loop_current_high";
  case kQualOutOfRange: return "outside_measurable_range";
  case kQualImplausible: return "implausible";
  case kQualAcqFailed: return "acquisition_failed";
  case kQualStale: return "stale";
  case kQualProfileUnconfirmed: return "electrode_profile_unconfirmed";
  case kQualSaturated: return "at_full_scale";
  case kQualOutsideOperating: return "outside_operating_range";
  case kQualMaintenance: return "maintenance_reading";
  default: return "unknown";  // includes the reserved value 12
  }
}

const char *controlModeName(uint8_t m) {
  switch (m) {
  case kModeMonitor: return "monitor";
  case kModePhEcAuto: return "ph_ec_auto";
  case kModePhAuto: return "ph_only_auto";
  case kModePhAutoScheduled: return "ph_only_scheduled_nutrients";
  case kModeManual: return "manual";
  case kModeLoops: return "loops";
  default: return "unknown";
  }
}

bool controlModeFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t m = 0; m <= kModeLoops; ++m) {
    if (strcmp(name, controlModeName(m)) == 0) {
      *out = m;
      return true;
    }
  }
  return false;
}

void controlModeToLoops(uint8_t legacy_mode, uint8_t *ec_enabled, uint8_t *ph_enabled) {
  uint8_t ec = 0, ph = 0;
  switch (legacy_mode) {
  case kModePhEcAuto: ec = 1; ph = 1; break;
  case kModePhAuto:
  case kModePhAutoScheduled: ph = 1; break;
  case kModeLoops: ec = 1; ph = 1; break;  // only reached for an unusable bundle
  default: break;                          // monitor and the retired manual mode: nothing enabled
  }
  if (ec_enabled != NULL) *ec_enabled = ec;
  if (ph_enabled != NULL) *ph_enabled = ph;
}

const char *loopBlockName(uint8_t b) {
  switch (b) {
  case kLoopOk: return "ok";
  case kLoopDisabled: return "disabled";
  case kLoopStopped: return "dosing_stopped";
  case kLoopNoSession: return "no_session";
  case kLoopSensor: return "measurement_unavailable";
  case kLoopUncalibrated: return "sensor_not_calibrated";
  case kLoopSetup: return "setup_incomplete";
  case kLoopPhaseUnknown: return "phase_timing_unknown";
  case kLoopReservoir: return "reservoir_volume_unknown";
  case kLoopCirculation: return "circulation_off";
  case kLoopLedger: return "dose_ledger_unavailable";
  case kLoopBottle: return "bottle_empty";
  case kLoopBudget: return "dose_limit_reached";
  case kLoopHold: return "fault_hold";
  case kLoopManualDose: return "manual_dose_running";
  case kLoopMixing: return "mixing";
  case kLoopUnstable: return "waiting_for_stability";
  case kLoopCooldown: return "cooldown";
  case kLoopInBand: return "in_band";
  case kLoopAboveTarget: return "above_target";
  case kLoopSensorFault: return "sensor_fault_latched";
  case kLoopSensorMaintenance: return "sensor_maintenance";
  case kLoopSensorRange: return "ec_target_outside_sensor_range";
  case kLoopSolutionVolume: return "solution_volume_unavailable";
  case kLoopSolutionLow: return "solution_low";
  default: return "unknown";
  }
}

const char *phaseName(uint8_t p) {
  switch (p) {
  case kPhaseUncommissioned: return "uncommissioned";
  case kPhaseIdle: return "idle";
  case kPhaseBaseline: return "baseline";
  case kPhaseStartup: return "startup_recipe";
  case kPhaseMaintenance: return "maintenance";
  case kPhasePaused: return "paused";
  case kPhaseFaultHold: return "fault_hold";
  case kPhaseRecoveryHold: return "recovery_hold";
  case kPhaseOta: return "ota_maintenance";
  default: return "unknown";
  }
}

const char *actionStateName(uint8_t s) {
  switch (s) {
  case kActReady: return "ready";
  case kActDosing: return "dosing";
  case kActInterStageMix: return "inter_stage_mix";
  case kActFinalMix: return "final_mix";
  case kActWaitStable: return "wait_stable";
  case kActCooldown: return "cooldown";
  default: return "unknown";
  }
}

const char *pumpRoleName(uint8_t r) {
  switch (r) {
  case kRoleUnassigned: return "unassigned";
  case kRoleNutrientA: return "nutrient_a";
  case kRoleNutrientB: return "nutrient_b";
  case kRolePhUp: return "ph_up";
  case kRolePhDown: return "ph_down";
  default: return "unknown";
  }
}

bool pumpRoleFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t r = 0; r <= kRolePhDown; ++r) {
    if (strcmp(name, pumpRoleName(r)) == 0) {
      *out = r;
      return true;
    }
  }
  return false;
}

const char *actionKindName(uint8_t k) {
  switch (k) {
  case kKindPhCorrection: return "ph_correction";
  case kKindEcIncrementA: return "ec_increment_a";
  case kKindEcIncrementB: return "ec_increment_b";
  case kKindStartupA: return "startup_a";
  case kKindStartupB: return "startup_b";
  case kKindFeedA: return "scheduled_feed_a";
  case kKindFeedB: return "scheduled_feed_b";
  case kKindManualAddition: return "manual_addition";
  case kKindTestPulse: return "test_pulse";
  case kKindFlowCalibration: return "flow_calibration";
  default: return "none";
  }
}

const char *actionOutcomeName(uint8_t o) {
  switch (o) {
  case kOutIntent: return "intent";
  case kOutCompleted: return "completed";
  case kOutInterrupted: return "interrupted";
  case kOutRefused: return "refused";
  case kOutReconciled: return "reconciled";
  case kOutUncertainReboot: return "uncertain_after_reset";
  default: return "empty";
  }
}

const char *stopReasonName(uint8_t r) {
  switch (r) {
  case kStopOperator: return "operator_stop";
  case kStopInputInvalid: return "required_input_invalid_or_stale";
  case kStopCirculation: return "circulation_not_commanded";
  case kStopHardLockout: return "hard_lockout";
  case kStopOta: return "ota_maintenance";
  case kStopPause: return "operator_pause";
  case kStopLedger: return "dose_ledger_failure";
  case kStopFault: return "fault_hold";
  case kStopStartTimeout: return "actuator_start_unconfirmed";
  case kStopManualMode: return "manual_mode_entered";
  case kStopAllOff: return "all_outputs_off";
  case kStopSensorFault: return "sensor_fault";
  default: return "none";
  }
}

const char *holdReasonName(uint8_t h) {
  switch (h) {
  case kHoldLedgerFailure: return "dose_ledger_failure";
  case kHoldPhHardLockout: return "ph_hard_lockout";
  case kHoldEcHardLockout: return "ec_hard_lockout";
  case kHoldSensorFault: return "sensor_fault";
  case kHoldCirculationLoss: return "circulation_loss";
  case kHoldSettleTimeout: return "settle_timeout";
  case kHoldWrongDirection: return "wrong_direction_response";
  case kHoldIneffective: return "correction_ineffective";
  case kHoldReversalReview: return "reversal_review";
  case kHoldStartupResultReview: return "startup_result_review";
  case kHoldBaselineReview: return "baseline_review";
  case kHoldActionInterrupted: return "action_interrupted";
  case kHoldOperatorStop: return "operator_stop";
  case kHoldDoseRefused: return "dose_refused";
  case kHoldBottleEmpty: return "bottle_estimated_empty";
  case kHoldOtaInterrupted: return "ota_interrupted_action";
  case kHoldEcHighReview: return "ec_high_solution_review";
  case kHoldBootRecovery: return "boot_recovery";
  case kHoldScheduleReview: return "schedule_review";
  case kHoldManualIntervention: return "manual_intervention_review";
  default: return "none";
  }
}

const char *inhibitName(uint32_t bit) {
  switch (bit) {
  case kInhNotCommissioned: return "not_commissioned";
  case kInhNoBatch: return "no_active_batch";
  case kInhModeMonitor: return "monitor_mode";
  case kInhPaused: return "paused";
  case kInhFaultHold: return "fault_hold";
  case kInhRecoveryHold: return "recovery_hold";
  case kInhOta: return "ota_maintenance";
  case kInhLedgerUnavailable: return "dose_ledger_unavailable";
  case kInhPhUnavailable: return "ph_input_unavailable";
  case kInhEcUnavailable: return "ec_input_unavailable";
  case kInhCirculationOff: return "circulation_not_commanded";
  case kInhVolumeUnconfirmed: return "volume_confirmation_expired";
  case kInhMixing: return "mixing";
  case kInhUnstable: return "waiting_for_stability";
  case kInhCooldown: return "correction_interval";
  case kInhPersistence: return "deviation_not_persistent";
  case kInhBudget: return "dose_budget";
  case kInhHardLockout: return "hard_lockout";
  case kInhEcHighReview: return "ec_high_review";
  case kInhBelowMinPulse: return "below_minimum_reliable_pulse";
  case kInhConfigIncomplete: return "configuration_incomplete";
  case kInhActionInFlight: return "action_in_progress";
  case kInhManualOperation: return "manual_operation";
  case kInhCalendarTime: return "calendar_time_invalid";
  case kInhDecisionWait: return "decision_interval";
  case kInhBottleEmpty: return "bottle_estimated_empty";
  case kInhInBand: return "within_working_band";
  case kInhWarmup: return "input_window_filling";
  case kInhModeManual: return "manual_mode";
  case kInhInventoryUnknown: return "bottle_inventory_unknown";
  case kInhPhaseUnknown: return "phase_timing_unknown";
  case kInhReservoirUnknown: return "reservoir_volume_unknown";
  default: return "unknown";
  }
}

const char *alarmName(uint32_t bit) {
  switch (bit) {
  case kAlmPhWarnLow: return "ph_warning_low";
  case kAlmPhWarnHigh: return "ph_warning_high";
  case kAlmPhHardLow: return "ph_hard_low";
  case kAlmPhHardHigh: return "ph_hard_high";
  case kAlmEcWarnLow: return "ec_warning_low";
  case kAlmEcWarnHigh: return "ec_warning_high";
  case kAlmEcHardLow: return "ec_hard_low";
  case kAlmEcHardHigh: return "ec_hard_high";
  case kAlmPhSensor: return "ph_sensor_fault";
  case kAlmEcSensor: return "ec_sensor_fault";
  case kAlmLedger: return "dose_ledger_fault";
  case kAlmCirculation: return "circulation_loss";
  case kAlmSettleTimeout: return "settle_timeout";
  case kAlmWrongDirection: return "wrong_direction_response";
  case kAlmIneffective: return "correction_ineffective";
  case kAlmVolumeDue: return "volume_confirmation_due";
  case kAlmBottleLow: return "bottle_estimated_low";
  case kAlmUncertainAction: return "uncertain_action_unreconciled";
  case kAlmReversal: return "reversal_review";
  case kAlmStartupReview: return "startup_review";
  case kAlmInventoryUncertain: return "bottle_inventory_uncertain";
  default: return "unknown";
  }
}

const char *timeSourceName(uint8_t s) {
  switch (s) {
  case kTimeSourceNtp: return "time_server";
  case kTimeSourceOperator: return "operator_browser";
  case kTimeSourceRtc: return "rtc_ds3231";
  default: return "none";
  }
}

const char *sessionAgeBasisName(uint8_t b) {
  switch (b) {
  case kAgeCalendar: return "calendar";
  case kAgeMonotonic: return "monotonic_this_boot";
  case kAgeUnresolved: return "unresolved";
  default: return "none";
  }
}

const char *timeQualityName(uint8_t q) {
  switch (q) {
  case kTimeSynced: return "synced";
  case kTimeHoldover: return "holdover";
  default: return "unsynced";
  }
}

const char *ecBasisName(uint8_t b) {
  switch (b) {
  case kEcBasisAssumedTemperature: return "ec25_assumed_temperature";
  default: return "ec_uncompensated";
  }
}

const char *volumeBasisName(uint8_t b) {
  switch (b) {
  case kVolOperatorEntered: return "operator_entered";
  case kVolMeasured: return "operator_measured";
  case kVolTopUpComputed: return "top_up_computed";
  case kVolSensor: return "level_sensor";
  default: return "none";
  }
}

const char *outputModeName(uint8_t m) {
  switch (m) {
  case kOutModeAlwaysOn: return "always_on";
  case kOutModeAlwaysOff: return "always_off";
  default: return "scheduled";
  }
}

bool outputModeFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t m = 0; m <= kOutModeAlwaysOff; ++m) {
    if (strcmp(name, outputModeName(m)) == 0) {
      *out = m;
      return true;
    }
  }
  return false;
}

const char *eventTypeName(uint16_t t) {
  switch (t) {
  case kEvBoot: return "boot";
  case kEvTimeAnchor: return "time_anchor";
  case kEvConfigChanged: return "config_changed";
  case kEvSensorFault: return "sensor_fault";
  case kEvSensorRecovered: return "sensor_recovered";
  case kEvDataGap: return "data_gap";
  case kEvOtaStarted: return "ota_started";
  case kEvOtaFailed: return "ota_failed";
  case kEvBatchCreated: return "batch_created";
  case kEvBatchEnded: return "batch_ended";
  case kEvBaselineComplete: return "baseline_complete";
  case kEvStartupComplete: return "startup_complete";
  case kEvModeChanged: return "mode_changed";
  case kEvActionIntent: return "action_intent";
  case kEvActionStarted: return "action_started";
  case kEvActionEnded: return "action_ended";
  case kEvActionRefused: return "action_refused";
  case kEvActionReconciled: return "action_reconciled";
  case kEvHoldEntered: return "hold_entered";
  case kEvHoldCleared: return "hold_cleared";
  case kEvPaused: return "paused";
  case kEvResumed: return "resumed";
  case kEvRecoveryHold: return "recovery_hold";
  case kEvAlarmRaised: return "alarm_raised";
  case kEvAlarmCleared: return "alarm_cleared";
  case kEvAlarmAcknowledged: return "alarm_acknowledged";
  case kEvBudgetHold: return "budget_hold";
  case kEvCirculationLoss: return "circulation_loss";
  case kEvWaterTopUp: return "water_top_up";
  case kEvVolumeConfirmed: return "volume_confirmed";
  case kEvSolutionReplaced: return "solution_replaced";
  case kEvScheduleSkipped: return "schedule_skipped";
  case kEvResponseCheck: return "response_check";
  case kEvStorageFault: return "storage_fault";
  case kEvOperatorStop: return "operator_stop";
  case kEvRuntimeCounterReset: return "runtime_counter_reset";
  case kEvLegacyImport: return "legacy_import";
  case kEvManualModeEntered: return "manual_mode_entered";
  case kEvManualModeExited: return "manual_mode_exited";
  case kEvManualOutput: return "manual_output_changed";
  case kEvAllOutputsOff: return "all_outputs_off";
  case kEvSchedulesSuspended: return "schedules_suspended";
  case kEvSchedulesResumed: return "schedules_resumed";
  case kEvInventoryChanged: return "inventory_changed";
  case kEvInventoryUncertain: return "inventory_uncertain";
  case kEvBottleLevel: return "bottle_level_changed";
  case kEvPhaseAdvanced: return "ec_phase_advanced";
  case kEvLoopEnabled: return "loop_enabled";
  case kEvLightOverride: return "light_override";
  case kEvCirculationSet: return "circulation_set";
  case kEvSensorMaintenance: return "sensor_maintenance";
  case kEvSensorFaultAcknowledged: return "sensor_fault_acknowledged";
  default: return "unknown";
  }
}

const char *transceiverProfileName(uint8_t p) {
  switch (p) {
  case kXcvrAutoDirection: return "auto_direction";
  case kXcvrManualDeRe: return "manual_de_re";
  default: return "unconfirmed";
  }
}

bool transceiverProfileFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t p = 0; p <= kXcvrManualDeRe; ++p) {
    if (strcmp(name, transceiverProfileName(p)) == 0) {
      *out = p;
      return true;
    }
  }
  return false;
}

const char *serialParityName(uint8_t p) {
  switch (p) {
  case kParityNone: return "none";
  case kParityOdd: return "odd";
  case kParityEven: return "even";
  default: return "unknown";
  }
}

bool serialParityFromName(const char *name, uint8_t *out) {
  if (name == NULL) return false;
  for (uint8_t p = 0; p <= kParityEven; ++p) {
    if (strcmp(name, serialParityName(p)) == 0) {
      *out = p;
      return true;
    }
  }
  return false;
}

}  // namespace hc
