// hc_types.h -- the shared vocabulary of the hydroponics profile.
//
// Numeric values of every enum below appear in persisted state (dose ledger,
// bottle inventory and configuration blobs) and on the wire. NEVER renumber an
// existing value; only append. Wire names (the *Name() functions) are part of
// the localt.hydroponics.v1 payload contract and are documented in
// docs/localt_hydroponics_profile.md.
//
// Units used throughout hydro_core (scaled integers, so decisions are
// identical on the ESP32 and in host tests):
//   pH                 milli-pH        (5800 = pH 5.800)
//   EC                 microsiemens/cm (1500 = 1.500 mS/cm)
//   liquid volumes     microlitres     (reservoir volume in millilitres)
//   pump rates         microlitres/second
//   temperatures       centi-degrees Celsius
//
// The PHEC instrument's own measurements (hc_phec) keep hundredths of their
// unit so the K = 0.1 electrode's 0.01 uS/cm resolution survives decoding:
// EC uS/cm x100, TDS and salinity ppm x100. The engine regulates on whole
// uS/cm, converted once at that boundary.

#pragma once

#include <cstdint>

namespace hc {

// ---------------------------------------------------------------------------
//  Measurement quality
// ---------------------------------------------------------------------------
enum ChannelQuality : uint8_t {
  kQualOk = 0,
  kQualNotAcquired = 1,
  kQualDisabled = 2,
  kQualUncalibrated = 3,
  kQualClippedHigh = 4,
  kQualClippedLow = 5,
  kQualLoopLow = 6,
  kQualLoopHigh = 7,
  kQualOutOfRange = 8,
  kQualImplausible = 9,
  kQualAcqFailed = 10,
  kQualStale = 11,
  // Value 12 is reserved and never produced. It was once set aside for an EC
  // switching sequence; this hardware has none (GPIO17 is an unused output).
  kQualReserved12 = 12,
  // The PHEC instrument (RS-485). Values 2-7 and 10 belonged to the retired
  // analog acquisition and are never produced by it.
  kQualProfileUnconfirmed = 13,  // EC/TDS/salinity word without a confirmed electrode profile
  kQualSaturated = 14,           // EC at or within one resolution step of full scale (value kept)
  kQualOutsideOperating = 15,    // decoded, but outside the assembly's operating range
  kQualMaintenance = 16,         // read while calibration owns the probes: not a reservoir reading
};
const char *channelQualityName(uint8_t q);

// ---------------------------------------------------------------------------
//  Control strategy (independent from lifecycle and from PC logging)
// ---------------------------------------------------------------------------
// Since revision 3 the operator no longer selects a mutually exclusive mode:
// the EC and pH loops are enabled independently in ControlConfig. `mode` is
// DERIVED from those two flags and kept only so records, events and the PC
// profile keep a stable vocabulary. Values 1..4 are never produced any more;
// they are still decoded so an older configuration migrates.
enum ControlMode : uint8_t {
  kModeMonitor = 0,            // neither loop enabled: monitoring only
  kModePhEcAuto = 1,           // retired selector, migrated to ec+ph enabled
  kModePhAuto = 2,             // retired selector, migrated to ph enabled
  kModePhAutoScheduled = 3,    // retired selector, migrated to ph enabled
  kModeManual = 4,             // retired global manual ownership of the outputs
  kModeLoops = 5,              // at least one independent loop enabled
};
const char *controlModeName(uint8_t m);
bool controlModeFromName(const char *name, uint8_t *out);
inline bool modeIsAutomatic(uint8_t m) { return m == kModeLoops; }
// Maps a legacy selector onto the independent loop flags.
void controlModeToLoops(uint8_t legacy_mode, uint8_t *ec_enabled, uint8_t *ph_enabled);

// Why an enabled loop cannot regulate right now. One value per loop, so a
// blocked EC loop never hides a working pH loop.
enum LoopBlock : uint8_t {
  kLoopOk = 0,
  kLoopDisabled = 1,        // the operator did not enable this loop
  kLoopStopped = 2,         // dosing is stopped (Arrêt)
  kLoopNoSession = 3,
  kLoopSensor = 4,          // measurement missing, stale or invalid
  kLoopUncalibrated = 5,
  kLoopSetup = 6,           // pump role, flow rate, limits or targets missing
  kLoopPhaseUnknown = 7,    // EC phase timing could not be reconstructed
  kLoopReservoir = 8,       // reservoir volume unknown or empty
  kLoopCirculation = 9,
  kLoopLedger = 10,
  kLoopBottle = 11,
  kLoopBudget = 12,
  kLoopHold = 13,
  kLoopManualDose = 14,
  kLoopMixing = 15,
  kLoopUnstable = 16,
  kLoopCooldown = 17,
  kLoopInBand = 18,         // nothing to correct: the value is inside its band
  kLoopAboveTarget = 19,    // EC above target: no nutrient can lower it
  kLoopSensorFault = 20,    // a sensor fault stopped dosing and awaits acknowledgement
  kLoopSensorMaintenance = 21,  // configuration or calibration owns the instrument
  kLoopSensorRange = 22,    // EC target outside the confirmed electrode's range
  // Format 9: the solution tank reads its volume from a sensor, and that
  // volume is stale, invalid, uncalibrated or outside the calibrated range.
  kLoopSolutionVolume = 23,
  kLoopSolutionLow = 24,    // the solution tank's low alarm blocks dosing
};
const char *loopBlockName(uint8_t b);

// ---------------------------------------------------------------------------
//  Lifecycle phase and action substate
// ---------------------------------------------------------------------------
enum Phase : uint8_t {
  kPhaseUncommissioned = 0,
  kPhaseIdle = 1,
  kPhaseBaseline = 2,
  kPhaseStartup = 3,
  kPhaseMaintenance = 4,
  kPhasePaused = 5,
  kPhaseFaultHold = 6,
  kPhaseRecoveryHold = 7,
  kPhaseOta = 8,
};
const char *phaseName(uint8_t p);

enum ActionState : uint8_t {
  kActReady = 0,
  kActDosing = 1,
  kActInterStageMix = 2,
  kActFinalMix = 3,
  kActWaitStable = 4,
  kActCooldown = 5,
};
const char *actionStateName(uint8_t s);

// ---------------------------------------------------------------------------
//  Pumps and actions
// ---------------------------------------------------------------------------
// A role is CONFIGURATION assigned to a physical pump (pump-1..pump-4). It is
// never inferred from the GPIO order.
enum PumpRole : uint8_t {
  kRoleUnassigned = 0,
  kRoleNutrientA = 1,
  kRoleNutrientB = 2,
  kRolePhUp = 3,
  kRolePhDown = 4,
};
const char *pumpRoleName(uint8_t r);
bool pumpRoleFromName(const char *name, uint8_t *out);

enum ActionKind : uint8_t {
  kKindNone = 0,
  kKindPhCorrection = 1,
  kKindEcIncrementA = 2,
  kKindEcIncrementB = 3,
  kKindStartupA = 4,
  kKindStartupB = 5,
  kKindFeedA = 6,
  kKindFeedB = 7,
  kKindManualAddition = 8,
  kKindTestPulse = 9,
  kKindFlowCalibration = 10,
};
const char *actionKindName(uint8_t k);
inline bool actionKindAutomatic(uint8_t k) { return k >= kKindPhCorrection && k <= kKindFeedB; }

enum ActionOutcome : uint8_t {
  kOutEmpty = 0,
  kOutIntent = 1,        // intent persisted, output may or may not have run
  kOutCompleted = 2,     // software timer ended normally (NOT proof of flow)
  kOutInterrupted = 3,   // stopped early; delivered quantity uncertain
  kOutRefused = 4,       // actuator refused; never commanded ON
  kOutReconciled = 5,    // operator reviewed an uncertain action
  kOutUncertainReboot = 6, // intent found after reset; outcome unknown
};
const char *actionOutcomeName(uint8_t o);
inline bool outcomeUncertain(uint8_t o) { return o == kOutInterrupted || o == kOutUncertainReboot || o == kOutIntent; }

// Why a finite dose was switched OFF before its deadline.
enum StopReason : uint8_t {
  kStopNone = 0,
  kStopOperator = 1,
  kStopInputInvalid = 2,
  kStopCirculation = 3,
  kStopHardLockout = 4,
  kStopOta = 5,
  kStopPause = 6,
  kStopLedger = 7,
  kStopFault = 8,
  kStopStartTimeout = 9,
  kStopManualMode = 10,  // the operator took manual ownership of the outputs
  kStopAllOff = 11,      // TOUT ARRÊTER: every output commanded OFF
  kStopSensorFault = 12, // the PHEC link or a required channel failed: the session ends
};
const char *stopReasonName(uint8_t r);

// ---------------------------------------------------------------------------
//  Holds (why FAULT_HOLD / RECOVERY_HOLD was entered, or why a pause needs review)
// ---------------------------------------------------------------------------
enum HoldReason : uint8_t {
  kHoldNone = 0,
  kHoldLedgerFailure = 1,
  kHoldPhHardLockout = 2,
  kHoldEcHardLockout = 3,
  kHoldSensorFault = 4,
  kHoldCirculationLoss = 5,
  kHoldSettleTimeout = 6,
  kHoldWrongDirection = 7,
  kHoldIneffective = 8,
  kHoldReversalReview = 9,
  kHoldStartupResultReview = 10,
  kHoldBaselineReview = 11,
  kHoldActionInterrupted = 12,
  kHoldOperatorStop = 13,
  kHoldDoseRefused = 14,
  kHoldBottleEmpty = 15,
  kHoldOtaInterrupted = 16,
  kHoldEcHighReview = 17,
  kHoldBootRecovery = 18,
  kHoldScheduleReview = 19,
  kHoldManualIntervention = 20,  // manual mode was used while the batch was active
};
const char *holdReasonName(uint8_t h);

// ---------------------------------------------------------------------------
//  Inhibitions: every simultaneous reason the next automatic action cannot run.
// ---------------------------------------------------------------------------
enum InhibitBit : uint32_t {
  kInhNotCommissioned = 1u << 0,
  kInhNoBatch = 1u << 1,
  kInhModeMonitor = 1u << 2,
  kInhPaused = 1u << 3,
  kInhFaultHold = 1u << 4,
  kInhRecoveryHold = 1u << 5,
  kInhOta = 1u << 6,
  kInhLedgerUnavailable = 1u << 7,
  kInhPhUnavailable = 1u << 8,
  kInhEcUnavailable = 1u << 9,
  kInhCirculationOff = 1u << 10,
  kInhVolumeUnconfirmed = 1u << 11,
  kInhMixing = 1u << 12,
  kInhUnstable = 1u << 13,
  kInhCooldown = 1u << 14,
  kInhPersistence = 1u << 15,
  kInhBudget = 1u << 16,
  kInhHardLockout = 1u << 17,
  kInhEcHighReview = 1u << 18,
  kInhBelowMinPulse = 1u << 19,
  kInhConfigIncomplete = 1u << 20,
  kInhActionInFlight = 1u << 21,
  kInhManualOperation = 1u << 22,
  kInhCalendarTime = 1u << 23,
  kInhDecisionWait = 1u << 24,
  kInhBottleEmpty = 1u << 25,
  kInhInBand = 1u << 26,
  kInhWarmup = 1u << 27,
  kInhModeManual = 1u << 28,
  kInhInventoryUnknown = 1u << 29,
  kInhPhaseUnknown = 1u << 30,     // EC phase timing unavailable (clock/session)
  kInhReservoirUnknown = 1u << 31, // reservoir volume unknown or zero
};
// Bits produced only by the retired mode selector and the retired global
// manual ownership. They are never set any more and are kept so a decoded
// legacy value still has a name.
inline bool inhibitRetired(uint32_t bit) {
  return bit == kInhModeManual || bit == kInhManualOperation || bit == kInhCalendarTime ||
         bit == kInhVolumeUnconfirmed || bit == kInhEcHighReview;
}
const char *inhibitName(uint32_t bit);

enum AlarmBit : uint32_t {
  kAlmPhWarnLow = 1u << 0,
  kAlmPhWarnHigh = 1u << 1,
  kAlmPhHardLow = 1u << 2,
  kAlmPhHardHigh = 1u << 3,
  kAlmEcWarnLow = 1u << 4,
  kAlmEcWarnHigh = 1u << 5,
  kAlmEcHardLow = 1u << 6,
  kAlmEcHardHigh = 1u << 7,
  kAlmPhSensor = 1u << 8,
  kAlmEcSensor = 1u << 9,
  kAlmLedger = 1u << 10,
  kAlmCirculation = 1u << 11,
  kAlmSettleTimeout = 1u << 12,
  kAlmWrongDirection = 1u << 13,
  kAlmIneffective = 1u << 14,
  kAlmVolumeDue = 1u << 15,
  kAlmBottleLow = 1u << 16,
  kAlmUncertainAction = 1u << 17,
  kAlmReversal = 1u << 18,
  kAlmStartupReview = 1u << 19,
  kAlmInventoryUncertain = 1u << 20,
};
const char *alarmName(uint32_t bit);

// ---------------------------------------------------------------------------
//  Time, EC basis, volumes, output schedules
// ---------------------------------------------------------------------------
enum TimeQuality : uint8_t {
  kTimeUnsynced = 0,
  kTimeSynced = 1,
  kTimeHoldover = 2,
};
const char *timeQualityName(uint8_t q);

// Where a valid clock came from. Losing synchronization changes the QUALITY to
// holdover ("locally maintained"); it does not change the source.
enum TimeSource : uint8_t {
  kTimeSourceNone = 0,      // no clock has ever been established
  kTimeSourceNtp = 1,       // the configured LAN time server
  kTimeSourceOperator = 2,  // supplied by the operator's browser (or typed by hand)
  kTimeSourceRtc = 3,       // the DS3231 module, read at boot (format 9)
};
const char *timeSourceName(uint8_t s);

// How the age of a grow session is known.
enum SessionAgeBasis : uint8_t {
  kAgeNone = 0,        // no session
  kAgeCalendar = 1,    // a reliable UTC start anchor: age includes downtime
  kAgeMonotonic = 2,   // started without a clock; valid while this boot lasts
  kAgeUnresolved = 3,  // the session outlived the boot that anchored it
};
const char *sessionAgeBasisName(uint8_t b);

enum EcBasis : uint8_t {
  kEcBasisUncompensated = 0,
  kEcBasisAssumedTemperature = 1,
};
const char *ecBasisName(uint8_t b);

enum VolumeBasis : uint8_t {
  kVolNone = 0,
  kVolOperatorEntered = 1,
  kVolMeasured = 2,
  kVolTopUpComputed = 3,
  kVolSensor = 4,           // the solution tank's calibrated level sensor
};
const char *volumeBasisName(uint8_t b);

// Legacy circulation/light modes, preserved from the validated firmware.
enum OutputMode : uint8_t {
  kOutModeScheduled = 0,
  kOutModeAlwaysOn = 1,
  kOutModeAlwaysOff = 2,
};
const char *outputModeName(uint8_t m);
bool outputModeFromName(const char *name, uint8_t *out);

// ---------------------------------------------------------------------------
//  Event record types (wire `kind` names)
// ---------------------------------------------------------------------------
// Values 2 (time_anchor), 6 (data_gap) and 75 (legacy_import) belonged to the
// retired telemetry journal. They stay reserved and are never emitted.
enum EventType : uint16_t {
  kEvNone = 0,
  kEvBoot = 1,
  kEvTimeAnchor = 2,
  kEvConfigChanged = 3,
  kEvSensorFault = 4,
  kEvSensorRecovered = 5,
  kEvDataGap = 6,
  kEvOtaStarted = 7,
  kEvOtaFailed = 8,
  kEvBatchCreated = 20,
  kEvBatchEnded = 21,
  kEvBaselineComplete = 22,
  kEvStartupComplete = 23,
  kEvModeChanged = 24,
  kEvActionIntent = 30,
  kEvActionStarted = 31,
  kEvActionEnded = 32,
  kEvActionRefused = 33,
  kEvActionReconciled = 34,
  kEvHoldEntered = 40,
  kEvHoldCleared = 41,
  kEvPaused = 42,
  kEvResumed = 43,
  kEvRecoveryHold = 44,
  kEvAlarmRaised = 50,
  kEvAlarmCleared = 51,
  kEvAlarmAcknowledged = 52,
  kEvBudgetHold = 55,
  kEvCirculationLoss = 56,
  kEvWaterTopUp = 60,
  kEvVolumeConfirmed = 61,
  kEvSolutionReplaced = 62,
  kEvScheduleSkipped = 70,
  kEvResponseCheck = 71,
  kEvStorageFault = 72,
  kEvOperatorStop = 73,
  kEvRuntimeCounterReset = 74,
  kEvLegacyImport = 75,
  kEvManualModeEntered = 80,
  kEvManualModeExited = 81,
  kEvManualOutput = 82,
  kEvAllOutputsOff = 83,
  kEvSchedulesSuspended = 84,
  kEvSchedulesResumed = 85,
  kEvInventoryChanged = 90,
  kEvInventoryUncertain = 91,
  kEvBottleLevel = 92,        // a bottle crossed into ok / low / empty / unknown
  kEvPhaseAdvanced = 25,      // the EC recipe entered the next phase
  kEvLoopEnabled = 26,        // an EC/pH loop was enabled or disabled
  kEvLightOverride = 86,      // Forcer ON/OFF set, expired or released
  kEvCirculationSet = 87,     // operator circulation selection
  kEvSensorMaintenance = 93,  // PHEC configuration / calibration operation or maintenance marker
  kEvSensorFaultAcknowledged = 94,  // the operator cleared a recovered, latched sensor fault
};
const char *eventTypeName(uint16_t t);

// ---------------------------------------------------------------------------
//  The PHEC instrument on RS-485 (persisted in the configuration)
// ---------------------------------------------------------------------------
// How the UART reaches the differential bus. Unconfirmed is the shipped state:
// the bus is not operated until the operator confirms the actual wiring.
enum TransceiverProfile : uint8_t {
  kXcvrUnconfirmed = 0,
  kXcvrAutoDirection = 1,  // the module switches direction by itself
  kXcvrManualDeRe = 2,     // a verified GPIO drives DE and /RE
};
const char *transceiverProfileName(uint8_t p);
bool transceiverProfileFromName(const char *name, uint8_t *out);

// The EC cell constant of the installed electrode, confirmed by the operator.
enum ElectrodeProfile : uint8_t {
  kElectrodeUnconfirmed = 0,
  kElectrodeK0_1 = 1,  // K = 0.1 cm-1, 0-200 uS/cm
  kElectrodeK1 = 2,    // K = 1.0 cm-1, 0-2000 uS/cm
  kElectrodeK10 = 3,   // K = 10 cm-1, 0-20000 uS/cm
};

enum SerialParity : uint8_t {
  kParityNone = 0,
  kParityOdd = 1,
  kParityEven = 2,
};
const char *serialParityName(uint8_t p);
bool serialParityFromName(const char *name, uint8_t *out);

}  // namespace hc
