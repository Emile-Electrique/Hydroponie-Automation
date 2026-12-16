// hc_config.h -- versioned configuration objects, defaults, validation,
// commissioning checks and persistence encoding.
//
// Separate objects with separate revisions (crop profile, bottle recipe,
// installation, calibration, timing, output schedules, control mode,
// connectivity) plus a global config_revision that increments on every
// accepted change and is stamped onto every record.
//
// Calibration-dependent values start UNSET (kUnsetU32 / kUnsetI32 / method
// none). Unset means "not configured" and blocks automatic control; it is
// never silently replaced by zero. A configured zero startup dose means
// "intentionally skip".
//
// Secrets live in SecretConfig and are never serialized by any JSON writer in
// this file.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_tank.h"
#include "hc_types.h"
#include "hc_util.h"

namespace hc {

class JsonWriter;

// Persisted encoding version of ConfigBundle / SecretConfig. Independent of the
// firmware version and the MQTT schema_version.
//
//   1  original bundle (bottle capacity lived here)
//   2  capacity moved into the inventory, inventory policy, manual-mode fields
//   3  independent EC/pH loops, EC recipe phases with A:B ratios, pH band,
//      per-pump volume/time flow calibration, per-light schedule + override,
//      direct circulation selection, single reservoir volume.
//   4  up to five saved recipes with a selected one, dose strength moved out
//      of the recipe into ONE shared EC amount per litre, pH correction
//      volumes expressed per litre too, per-bottle dose bounds and post-dose
//      wait, per-loop trigger persistence, and lighting overrides that hold
//      until the schedule is applied again. Formats 1, 2 and 3 are still
//      decoded and migrated once.
//   5  offline-first network settings (no shipped credentials).
//   6  the PHEC RS-485 instrument replaces the analog pH/EC inputs: a sensor
//      object (wiring, electrode profile, acquisition and qualification).
//      The analog calibration is kept as an ARCHIVE only and is never
//      applied to a Modbus value. Every older format still decodes; the
//      first boot after this migration requires sensor commissioning.
//   7  the access point's name, chosen by the operator (empty = the
//      MAC-derived "HYDRO-XXXX"). A format-6 bundle needs nothing converted:
//      it is only stored again in the current format.
//   8  the installed PHEC converter (2026-11-17): automatic direction, ESP32
//      TX GPIO23 -> converter TXD, RX GPIO18 <- converter RXD. Same layout as
//      format 7. A stored wiring that was never confirmed, or that holds the
//      superseded proposal (TX 18 / RX 23), takes the installed one once
//      (hc_migration.h); any other confirmed wiring is kept.
//   9  two reservoirs (hc_tank.h): the nutrient solution and the water
//      reserve, each with its own source (manual / VL53L0X / HC-SR04),
//      calibration and alarms; the optional DS3231 clock (network.rtc_enabled).
//      The single reservoir volume stays control.reservoir_ml and becomes the
//      solution tank's manual volume, so nothing is moved. Missing timing
//      values receive the commissioning defaults once (hc_migration.h).
//  10  the machine's identity (21-Nov brief): a display name and an optional
//      location, stored per unit in the network section next to the hostname.
//      An older bundle reads both as unset: the page then shows the default
//      name derived from the factory MAC. Nothing else moves.
//  11  per-machine wiring of the two light relays (2026-12-16): one flag per
//      light saying that NO relay is wired to its output on this machine
//      (hydro-node2 uses neither R2 nor R3). Such an output is held OFF and
//      reported as not connected. An older bundle reads both lights as wired,
//      which is what every machine did before.
static const uint16_t kConfigFormatVersion = 11;
// The first format written for the PHEC instrument. A bundle older than this
// was interpreted with the analog inputs (hc_migration.h).
static const uint16_t kConfigFormatPhec = 6;
// The first format written knowing the installed converter's wiring.
static const uint16_t kConfigFormatInstalledWiring = 8;
// The first format holding the two reservoirs and the RTC setting.
static const uint16_t kConfigFormatTanks = 9;
// The first format holding the machine's display name and location.
static const uint16_t kConfigFormatIdentity = 10;
// The first format holding the per-machine wiring of the light relays.
static const uint16_t kConfigFormatLightWiring = 11;
static const uint16_t kSecretFormatVersion = 1;

// Physical ceiling for any single pump run, taken from the validated firmware
// (MAX_TIMED_DOSE_SECONDS = 300.0f). Every endpoint enforces it.
static const uint32_t kHardMaxPumpRunMs = 300000u;

// Commissioning defaults of a NEW installation (20-Nov brief, section 2).
// They are initial software choices, not proof of chemical or mechanical
// suitability; a stored value always wins.
static const uint32_t kDefaultMixingWaitMs = 300000u;   // 5 min after a delivery
static const uint32_t kDefaultPhPersistenceS = 30u;     // pH out of band this long
// Operator pump runs into a measuring vessel (calibration) or to fill the
// tubing (priming). Bounded here whatever the page sends, and by the pump's
// own maximum pulse when one is set.
static const uint32_t kCalRunDefaultMs = 10000u;
static const uint32_t kCalRunMinMs = 1000u;
static const uint32_t kCalRunMaxMs = 60000u;
static const uint32_t kPrimeRunMinMs = 500u;
static const uint32_t kPrimeRunMaxMs = 30000u;

enum {
  kNameMax = 48,
  kStageMax = 24,
  kLabelMax = 24,
  kCalIdMax = 24,
  kHostMax = 64,
  kTzMax = 48,
  kSsidMax = 33,
  kHostnameMax = 32,
  // The machine's display name (« Nom de la machine ») and its optional
  // location, in UTF-8 bytes including the terminator.
  kMachineNameMax = 33,
  kLocationMax = 49,
  kPumpCount = 4,
  kFeedTimesMax = 4,
  kEcPhaseMax = 8,
  // Saved EC recipes. The collection is deliberately small: it is a shelf of
  // templates, not a library, and the cap is enforced on both sides.
  kRecipeMax = 5,
};

// Largest reservoir volume the controller accepts, in millilitres. Zero is a
// distinct, meaningful value: an empty reservoir.
static const uint32_t kMaxReservoirMl = 10000000u;

// Ordered thresholds. Working band is INCLUSIVE; warnings and hard bounds are
// STRICT (value < warn_low, value > hard_high ...).
struct Band {
  int32_t hard_low;
  int32_t warn_low;
  int32_t band_low;
  int32_t target;
  int32_t band_high;
  int32_t warn_high;
  int32_t hard_high;
};

// EC has no fixed band any more: the active recipe phase supplies the target
// and these deltas place the deadband, the warnings and the hard lockout
// around it. They are the offsets a format-2 profile already held, so a
// migrated installation keeps exactly the boundaries it was configured with.
struct EcTolerance {
  int32_t band_low;   // deadband below the phase target (uS/cm, >= 0)
  int32_t band_high;  // deadband above the target
  int32_t warn_low;   // warning offsets (>= band)
  int32_t warn_high;
  int32_t hard_low;   // hard lockout offsets (>= warn)
  int32_t hard_high;
};

// Builds the working EC band around one phase target. Never goes negative.
Band ecBandForTarget(const EcTolerance &t, int32_t target_uscm);
// Recentres Band::target between band_low and band_high after the operator
// edited the pH boundaries. The target is an ordering anchor only.
void phBandRecentre(Band *b);

struct CropProfile {
  uint16_t revision;
  char name[kNameMax];
  char stage[kStageMax];
  // pH: the operator edits band_low / band_high ("pH minimum" and "pH
  // maximum"). `target` is kept only because the warning and hard bounds are
  // ordered around it; no correction ever aims at it.
  Band ph;  // milli-pH
  EcTolerance ec_tol;
};

// One ordered step of an EC recipe: how long it lasts, the EC it regulates to
// and, optionally, its own nutrient ratio.
//
// ratio_a / ratio_b are RELATIVE PARTS of delivered nutrient volume ("1:1",
// "150:100"), never millilitres and never pump run times. Both zero means the
// phase inherits the recipe ratio.
struct EcPhase {
  uint16_t days;          // duration in grow-session days (>= 1)
  int32_t target_uscm;    // EC target of this phase
  uint16_t ratio_a;       // 0 = inherit the recipe ratio
  uint16_t ratio_b;
};

// One saved recipe: what to regulate to, and in what proportion. How MUCH is
// delivered per correction is no longer part of it -- that is one shared EC
// amount per litre on the installation, so two recipes can never carry two
// different multipliers for the same pumps.
//
// `id` is stable for the life of the collection: the grow session snapshots
// the recipe it started with, and the id is how the two are related.
struct RecipeConfig {
  uint32_t id;            // stable identity, 0 = empty slot
  char name[kNameMax];    // e.g. "Laitue"
  uint8_t phase_count;    // >= 1
  uint16_t ratio_a;       // recipe default ratio, >= 1
  uint16_t ratio_b;
  EcPhase phases[kEcPhaseMax];
  uint8_t b_first;        // 0 = A then B, 1 = B then A
};

// The saved recipes and the one selected for the NEXT session. Selecting or
// editing a template never rewrites a session already under way: the engine
// regulates on the snapshot taken when that session was created.
struct RecipeBook {
  uint16_t revision;
  uint8_t count;      // 1..kRecipeMax
  uint8_t selected;   // index into items, < count
  uint32_t next_id;   // never reuses an id within this collection
  RecipeConfig items[kRecipeMax];
};

void recipeDefaults(RecipeConfig *r, uint32_t id, const char *name);
// Index of the recipe with that id, or -1.
int recipeIndexById(const RecipeBook &b, uint32_t id);
const RecipeConfig &recipeSelected(const RecipeBook &b);

// Effective parts of phase `index`, falling back to the recipe ratio. False
// when the recipe holds no usable ratio at all.
bool recipeRatio(const RecipeConfig &r, uint8_t index, uint32_t *a, uint32_t *b);
// Splits `total_ul` into the A and B shares of ratio a:b. The remainder goes
// to the second share, so a_ul + b_ul == total_ul exactly.
void splitByRatio(uint32_t total_ul, uint32_t ratio_a, uint32_t ratio_b, uint32_t *a_ul,
                  uint32_t *b_ul);
// Grow-session day at which phase `index` ends (cumulative durations).
uint32_t recipePhaseEndDay(const RecipeConfig &r, uint8_t index);
// Phase applicable after `elapsed_days` whole days. Returns phase_count - 1
// and sets *final_hold when every duration has elapsed.
uint8_t recipePhaseAt(const RecipeConfig &r, uint32_t elapsed_days, bool *final_hold);

struct PumpConfig {
  uint8_t role;                 // PumpRole; unique across pumps
  // Flow calibration as the operator measures it: a volume collected over an
  // elapsed time. rate_ul_per_s is DERIVED from that pair and is what every
  // dose computation uses.
  uint32_t cal_volume_ul;       // measured volume, kUnsetU32 = not measured
  uint32_t cal_duration_ms;     // measured elapsed time, kUnsetU32
  uint8_t cal_legacy;           // 1 = pair reconstructed from a stored rate, not a measurement
  // Format 9: how the pair was obtained and when. A timed run of this app
  // ("measured_run") and a flow the operator typed from an earlier
  // measurement ("operator_entered") are both real, but they are labelled
  // differently and never confused with a reconstructed legacy rate.
  uint8_t cal_method;           // PumpCalMethod
  int64_t cal_utc_ms;           // kNullI64 when unknown or without a valid clock
  uint32_t rate_ul_per_s;       // derived delivery rate
  uint32_t min_pulse_ms;        // measured reliable pulse range (hardware)
  uint32_t max_pulse_ms;        // <= kHardMaxPumpRunMs
  // "Minimum par dose" / "Maximum par dose": the VOLUME bounds of one dose
  // from this bottle. They are what the A:B planner scales the pair against,
  // and they are expressed in the operator's own unit rather than in run time.
  uint32_t min_action_ul;
  uint32_t max_action_ul;
  uint32_t max_hour_ul;         // rolling 1 h
  uint32_t max_24h_ul;          // rolling 24 h
  uint32_t max_batch_ul;
  // "Attente après dose": the minimum time after THIS pump turns OFF before
  // the next dosing event of its own loop may begin -- from either bottle of
  // that loop, and between the two halves of one A:B pair. kUnsetU32 = none.
  uint32_t post_dose_wait_ms;
};

enum PumpCalMethod : uint8_t {
  kPumpCalUnknown = 0,          // no flow, or stored before format 9
  kPumpCalMeasuredRun = 1,      // collected volume / measured run time of this app
  kPumpCalOperatorEntered = 2,  // volume and time typed by the operator
};
const char *pumpCalMethodName(uint8_t m);

// Which regulation loop a pump belongs to, from its configured role.
enum PumpLoop : uint8_t {
  kPumpLoopEc = 0,
  kPumpLoopPh = 1,
  kPumpLoopNone = 2,
};
uint8_t pumpLoopForRole(uint8_t role);

// rate_ul_per_s = 1000 * cal_volume_ul / cal_duration_ms, rounded. Leaves the
// rate unset when the pair is incomplete or the measured time is zero.
void computePumpRate(PumpConfig *p);

struct InstallationConfig {
  uint16_t revision;
  PumpConfig pumps[kPumpCount];
  // Preferred amounts of ONE correction, per litre of reservoir. They are
  // multiplied by the reservoir volume exactly once, then constrained by the
  // bottle bounds above.
  //
  //   ec_dose_ul_per_l  ONE shared combined A+B amount. The active phase's
  //                     ratio divides it; it is never two amounts added up.
  //   ph_*_ul_per_l     the amount of the single bottle the error calls for.
  //                     pH+ and pH- are never dispensed as a pair.
  uint32_t ec_dose_ul_per_l;
  uint32_t ph_up_ul_per_l;
  uint32_t ph_down_ul_per_l;
  uint32_t ph_max_pulses_24h;
  // How long a fresh, valid measurement must keep asking for a correction
  // before one may start. One value per loop, shared by both of its bottles.
  uint32_t ec_persistence_s;
  uint32_t ph_persistence_s;
  int32_t ph_min_response_mph;    // unset = response check disabled
  int32_t ec_min_response_uscm;   // unset = response check disabled
  uint8_t max_ineffective;
  uint8_t allow_reversal;
  uint8_t circulation_required;
  uint8_t inventory_gate;           // InventoryGate for automatic doses
  uint32_t inventory_checkpoint_s;  // retained: inventory checkpoint period
  // Configuration format 3 and older stored each pH correction as an ABSOLUTE
  // volume. With no reservoir volume to divide by it has no per-litre
  // equivalent, so the old figure is kept here FOR REFERENCE ONLY -- nothing
  // doses from it -- until the operator enters the per-litre amount, which
  // clears it. kUnsetU32 = nothing retained.
  uint32_t legacy_ph_up_pulse_ul;
  uint32_t legacy_ph_down_pulse_ul;
};

enum PhCalMethod : uint8_t {
  kPhCalNone = 0,
  kPhCalTwoPointCurrent = 1,  // two buffer solutions vs measured loop current
  kPhCalTransmitterRange = 2, // operator-entered transmitter span at 4 and 20 mA
};

enum EcCalMethod : uint8_t {
  kEcCalNone = 0,
  kEcCalTwoPointMv = 1,
  kEcCalOnePointMv = 2,  // through the origin
};

struct PhCalibration {
  uint8_t method;
  char cal_id[kCalIdMax];
  float slope_mph_per_ua;  // derived
  float offset_mph;        // derived
  int32_t p1_ua;
  int32_t p1_mph;
  int32_t p2_ua;
  int32_t p2_mph;
  uint32_t shunt_centiohm;  // 15000 = 150.00 ohm (validated source comment)
  int32_t loop_min_ua;
  int32_t loop_max_ua;
  int32_t plaus_min_mph;
  int32_t plaus_max_mph;
  int64_t calibrated_utc_ms;  // kNullI64 when the clock was not valid
};

struct EcCalibration {
  uint8_t enabled;  // EC input used by this installation
  uint8_t method;
  char cal_id[kCalIdMax];
  float slope_uscm_per_mv;
  float offset_uscm;
  int32_t p1_mv;
  int32_t p1_uscm;
  int32_t p2_mv;
  int32_t p2_uscm;
  uint8_t basis;             // EcBasis used for control targets AND archive
  int32_t assumed_temp_cc;   // centi-degC, required for assumed-temperature basis
  uint32_t alpha_ppm_per_c;  // 20000 = 2.0 %/degC
  int32_t min_valid_mv;      // configured measurable ADC range
  int32_t max_valid_mv;
  int32_t plaus_max_uscm;
  int64_t calibrated_utc_ms;
};

// RETIRED analog calibration (150 ohm shunt / ADC millivolts). Since format 6
// it is an archive kept for reference: no acquisition path reads it, no
// Modbus value is ever passed through it, and the API refuses edits.
struct CalibrationConfig {
  uint16_t revision;
  PhCalibration ph;
  EcCalibration ec;
};

// The PHEC instrument as THIS installation has it: how its transceiver is
// wired, which electrode the operator confirmed, and the application's
// acquisition and qualification settings. All of it is LOCAL: nothing here is
// stored in the instrument. The instrument's own registers (address, baud,
// parity, reporting interval) are observed at runtime, and the host serial
// tuple lives in the sensor journal, written by the bus worker only after a
// verified exchange.
struct SensorConfig {
  uint16_t revision;
  // Hardware. The default is the installed converter (sensorDefaults); with
  // `unconfirmed` the bus is not operated.
  uint8_t transceiver;          // TransceiverProfile
  uint8_t tx_pin;               // ESP32 UART TX -> the converter's input (TXD / DI)
  uint8_t rx_pin;               // ESP32 UART RX <- the converter's output (RXD / RO)
  uint8_t de_pin;               // direction output for manual DE/RE, 0xFF = none
  uint8_t de_active_high;       // 1: DE/RE driven HIGH to transmit
  // Interpretation. The instrument has no register naming its EC constant.
  uint8_t electrode;            // ElectrodeProfile, operator-confirmed
  uint8_t extended_address;     // vendor addresses 248-253 may be used
  uint8_t parity_capability;    // supplier-confirmed odd/even sensor writes
  char instrument_label[kLabelMax];  // local commissioning identity
  // Acquisition and qualification (application design, not manufacturer data).
  uint32_t poll_period_ms;      // 500-5000
  uint32_t response_timeout_ms; // 100-1000, from the end of transmission
  uint8_t read_retries;         // 0-2, only within the poll budget
  uint32_t freshness_ms;        // >= 2 polls, <= 10000 for dosing
  uint8_t fail_cycles;          // consecutive failed polls -> offline
  uint8_t ready_polls;          // consecutive good polls -> ready
  uint32_t settle_s;            // after boot and after a reconnection
  uint8_t median_window;        // control median: 1 or 3
  uint32_t ui_smoothing_ms;     // display-only time constant (0-10000)
  // Calibration wizard criteria (application criteria, not specifications).
  uint32_t cal_reminder_days;   // local reminder; the manual suggests ~3 months
  uint32_t cal_window_s;
  uint16_t cal_min_samples;
  int32_t cal_ph_p2p_mph;
  int32_t cal_temp_p2p_cc;
  int32_t cal_ph_verify_mph;
  uint32_t cal_ec_immersion_s;  // after immersion, before stability counts
  uint32_t cal_exit_settle_s;   // at least 20 s after the probes return
};

// GPIOs a direction output may use on this board: output-capable, not a
// strapping or flash pin, not a pump/light/circulation output, not GPIO17 and
// not the retired analog inputs (34, 32), whose circuitry may still be wired.
bool sensorDirectionPinAllowed(uint8_t pin);
// The installed converter (operator's wiring, 2026-11-17): a 3.3-5 V
// UART-to-RS-485 module that switches direction by itself, its TXD terminal
// on GPIO23 and its RXD terminal on GPIO18. Read as the module's input and
// output respectively, the ESP32 transmits on GPIO23 and receives on GPIO18
// (Serial2.begin(9600, SERIAL_8N1, 18, 23): RX first). That reading of the
// terminal names is confirmed only by a valid Modbus reply on the real bus.
static const uint8_t kSensorDefaultTxPin = 23;
static const uint8_t kSensorDefaultRxPin = 18;
// The proposal revision 7 shipped before the hardware existed (TX 18 / RX 23):
// a stored copy of it is replaced by the installed wiring, never used.
static const uint8_t kSensorSupersededTxPin = 18;
static const uint8_t kSensorSupersededRxPin = 23;
static const uint8_t kSensorNoPin = 0xFF;
// True when `s` is wired as the installed converter: automatic direction on
// the default pins, no direction output.
bool sensorWiringIsInstalled(const SensorConfig &s);
// Sets the installed converter's wiring; nothing else in `s` changes.
void sensorApplyInstalledWiring(SensorConfig *s);

struct TimingConfig {
  uint16_t revision;
  uint32_t acquisition_period_ms;
  uint32_t live_period_ms;
  uint32_t archive_period_ms;
  uint32_t decision_interval_s;
  uint32_t persistence_s;
  uint32_t warning_persistence_s;
  uint32_t final_mix_s;
  uint32_t stable_window_s;
  uint32_t min_correction_interval_s;
  uint32_t max_settle_s;
  uint32_t max_sensor_age_ms;
  uint32_t baseline_mix_s;
  int32_t ph_stable_range_mph;
  int32_t ph_stable_slope_mph_per_min;
  int32_t ec_stable_range_uscm;
  int32_t ec_stable_slope_uscm_per_min;
};

struct OutputSchedule {
  uint8_t mode;  // OutputMode
  uint16_t on_min;
  uint16_t off_min;
};

enum LightOverride : uint8_t {
  kLightOverrideNone = 0,
  kLightOverrideOn = 1,
  kLightOverrideOff = 2,
};
const char *lightOverrideName(uint8_t o);

// One light: a daily ON/OFF pair plus an optional override.
//
// ON is inclusive, OFF exclusive, and on_min > off_min crosses midnight. The
// current required state is derived from the interval, so a missed polling
// instant or a reconnection cannot lose a transition.
//
// An override HOLDS until the operator applies this light's schedule again.
// No boundary, phase change, dosing Start/Stop, reconnection or reboot clears
// it, and no expiry time is shown, because none exists.
//
// `unwired` (format 11) is a fact about the machine, not a schedule: 1 = no
// relay is wired to this output here. The output is then held OFF whatever the
// schedule or an override says, and it cannot be forced. Zero (the default and
// every older bundle) is a wired light, so a zero-filled LightConfig keeps the
// behaviour every machine had before.
struct LightConfig {
  uint16_t on_min;        // minutes after local midnight, kUnsetU16 = unconfigured
  uint16_t off_min;
  uint8_t override_mode;  // LightOverride
  uint8_t unwired;        // 1 = no relay on this output on this machine
};

struct ScheduleConfig {
  uint16_t revision;
  LightConfig light1;
  LightConfig light2;
  // Circulation (GPIO25) is a direct operator selection: no schedule, no
  // dosing lease. A dosing interlock acts on the dosing side instead.
  uint8_t circulation_on;
  // A format-1/2 circulation SCHEDULE has no equivalent any more. It is kept
  // for reference, with the output OFF, until the operator chooses ON or OFF
  // (any write of circulation_on clears it).
  uint8_t legacy_circ_scheduled;  // 1 = a retired schedule awaits a choice
  uint16_t legacy_circ_on_min;
  uint16_t legacy_circ_off_min;
};

// Required light state from a schedule and its override. `time_valid` false
// keeps a forced light forced and leaves a scheduled light OFF (the validated
// fail-safe). An override never expires on its own. An unwired light is OFF.
bool lightRequiredState(const LightConfig &l, bool time_valid, uint16_t local_minute);

// Whether a load is wired to output channel `ch` (hc_outputs.h) on this
// machine: never the spare MOSFET (GPIO17), a light only when it is not
// declared unwired, every other output always.
bool outputConnected(const ScheduleConfig &s, uint8_t ch);

struct ControlConfig {
  uint16_t revision;
  // The two independent regulation loops. Each may be enabled alone, together
  // or not at all; with neither enabled the node still monitors.
  uint8_t ec_enabled;
  uint8_t ph_enabled;
  // Single absolute reservoir quantity, in millilitres. kUnsetU32 = unknown
  // (distinct from a configured zero, which means empty).
  uint32_t reservoir_ml;
  // Derived from the two flags, kept so records and events keep one stable
  // vocabulary. Never selected by the operator.
  uint8_t mode;  // ControlMode
};

// mode := ec_enabled || ph_enabled ? kModeLoops : kModeMonitor
void controlDeriveMode(ControlConfig *c);

struct NetworkConfig {
  uint16_t revision;
  char wifi_ssid[kSsidMax];
  char hostname[kHostnameMax];
  uint8_t pc_logging_enabled;
  char mqtt_host[kHostMax];
  uint16_t mqtt_port;
  uint16_t mqtt_keepalive_s;
  uint32_t heartbeat_ms;
  char ntp_host[kHostMax];
  char tz[kTzMax];
  uint32_t holdover_ms;
  // The access point's name; empty = "HYDRO-" and the last four MAC digits.
  char ap_ssid[kSsidMax];
  // Optional DS3231 on the I2C bus (GPIO21/22): 1 = detect and use it, 0 =
  // never touch the bus for it. Absent hardware never blocks anything.
  uint8_t rtc_enabled;
  // Format 10. The display name of this machine; empty = not provisioned (the
  // name shown is then derived from the factory MAC: machineDisplayName()).
  // It is a label only: the canonical identity is node_id, from eFuse.
  char machine_name[kMachineNameMax];
  // Where the machine stands (« Serre, étagère du haut »); may stay empty.
  char location[kLocationMax];
};

struct ConfigBundle {
  uint32_t config_revision;
  CropProfile profile;
  RecipeBook recipes;
  InstallationConfig install;
  CalibrationConfig calib;
  TimingConfig timing;
  ScheduleConfig schedule;
  ControlConfig control;
  NetworkConfig network;
  SensorConfig sensor;
  TankSet tanks;
};

struct SecretConfig {
  char wifi_password[65];
  char mqtt_user[33];
  char mqtt_password[65];
  char ota_password[65];
  uint8_t op_salt[16];
  uint8_t op_hash[32];
  uint32_t op_iterations;  // 0 = operator password not provisioned
  // The access point's WPA2 key, 8-16 characters: the operator's, or the
  // documented MAC-derived default the node stores on first use (empty until
  // then). Kept at 16 so an older image can still read the blob.
  char ap_password[17];
};

// Which object a change targets. Values appear in config_changed events.
enum ConfigObject : uint8_t {
  kObjProfile = 1,
  kObjRecipe = 2,
  kObjInstallation = 3,
  kObjCalibration = 4,
  kObjTiming = 5,
  kObjSchedule = 6,
  kObjControl = 7,
  kObjNetwork = 8,
  kObjSensor = 9,
  kObjTanks = 10,
};
static const uint8_t kObjLast = kObjTanks;
const char *configObjectName(uint8_t o);
bool configObjectFromName(const char *name, uint8_t *out);
// Objects whose change affects dosing decisions: only accepted while no action
// is running and the controller is idle/paused/held.
inline bool configObjectAffectsControl(uint8_t o) {
  return o == kObjProfile || o == kObjRecipe || o == kObjInstallation ||
         o == kObjCalibration || o == kObjTiming || o == kObjControl || o == kObjSensor ||
         o == kObjTanks;
}

struct ValidationError {
  char field[48];
  char message[112];
};

void configDefaults(ConfigBundle *c);
void secretDefaults(SecretConfig *s);

bool validateProfile(const CropProfile &p, ValidationError *e);
bool validateRecipe(const RecipeConfig &r, ValidationError *e);
bool validateRecipeBook(const RecipeBook &b, ValidationError *e);
bool validateInstallation(const InstallationConfig &in, ValidationError *e);
bool validateCalibration(const CalibrationConfig &c, ValidationError *e);
bool validateTiming(const TimingConfig &t, ValidationError *e);
bool validateSchedule(const ScheduleConfig &s, ValidationError *e);
bool validateNetwork(const NetworkConfig &n, ValidationError *e);
bool validateControl(const ControlConfig &c, ValidationError *e);
bool validateSensor(const SensorConfig &s, ValidationError *e);
bool validateBundle(const ConfigBundle &c, ValidationError *e);
void sensorDefaults(SensorConfig *s);

bool isValidHostname(const char *s);
// A display name or location as stored: safe UTF-8, no control characters,
// no leading or trailing space. Empty is valid (unset / no location).
bool isValidMachineText(const char *s);
// The name to show: the stored display name, or « Hydro-node <last 6 hex of
// the MAC> » for a unit that was never named. `mac_hex` is 12 hex digits.
void machineDisplayName(const NetworkConfig &n, const char *mac_hex, char *out, size_t cap);
bool isValidEndpointHost(const char *s);  // empty allowed = unconfigured

// Derive slope/offset from the stored points. Returns false (and leaves the
// derived values untouched) when the points are not usable.
bool computePhCalibration(PhCalibration *cal, ValidationError *e);
bool computeEcCalibration(EcCalibration *cal, ValidationError *e);

// ---------------------------------------------------------------------------
//  Commissioning
// ---------------------------------------------------------------------------
enum CommissionMissing : uint32_t {
  kMissPhCalibration = 1u << 0,
  kMissEcCalibration = 1u << 1,
  kMissRoleA = 1u << 2,
  kMissRoleB = 1u << 3,
  kMissPhRole = 1u << 4,
  kMissPumpRate = 1u << 5,
  kMissPulseRange = 1u << 6,
  kMissPumpLimits = 1u << 7,
  kMissPhPulse = 1u << 8,
  kMissStartupQuantities = 1u << 9,   // retired with the startup recipe
  kMissIncrement = 1u << 10,          // nutrient volume of one correction
  kMissFeedSchedule = 1u << 11,       // retired with the scheduled-feeding mode
  kMissPhPulseLimit = 1u << 12,
  kMissEcDisabled = 1u << 13,
  kMissRecipe = 1u << 14,             // no usable EC phase / ratio
  kMissReservoir = 1u << 15,          // reservoir volume unknown
  kMissPersistence = 1u << 16,        // trigger duration of that loop unset
  kMissPostDoseWait = 1u << 17,       // "Attente apres dose" of a dosing pump unset
  // The PHEC instrument. kMissPhCalibration, kMissEcCalibration and
  // kMissEcDisabled belonged to the retired analog inputs and are never
  // reported any more: the instrument outputs calibrated values, and its
  // calibration is maintenance, not a precondition.
  kMissSensorWiring = 1u << 18,       // transceiver profile / pins not confirmed
  kMissElectrodeProfile = 1u << 19,   // EC loop: electrode constant not confirmed
  kMissEcRange = 1u << 20,            // an EC target outside the electrode's range
  // Format 9: the solution tank reads its volume from a distance sensor that
  // has no usable calibration (two references or a table) for that sensor.
  kMissSolutionCalibration = 1u << 21,
};
const char *commissionMissingName(uint32_t bit);
// What each loop still needs. Bits are reported per loop, so an unconfigured
// EC loop never blocks a pH-only installation.
uint32_t commissioningMissingEc(const ConfigBundle &c);
uint32_t commissioningMissingPh(const ConfigBundle &c);
// Union of the loops that are actually enabled.
uint32_t commissioningMissing(const ConfigBundle &c, uint8_t mode);

// True when the selected recipe asks the EC loop for a target the confirmed
// electrode cannot measure below its full scale (or no profile is confirmed).
bool ecTargetsOutsideSensorRange(const ConfigBundle &c);
bool ecTargetOutsideSensorRange(const SensorConfig &s, int32_t target_uscm);

// The solution volume can be known: a manual volume was entered, or the
// solution tank's distance sensor has a usable calibration. The live value
// itself (fresh, inside the calibrated range) is the engine's to check.
uint32_t solutionVolumeMissing(const ConfigBundle &c);

// Physical pump index (0..3) with that role, or -1.
int pumpIndexForRole(const InstallationConfig &in, uint8_t role);
bool pumpDeliveryConfigured(const PumpConfig &p);  // rate + pulse range
bool pumpLimitsConfigured(const PumpConfig &p);    // all budget limits

// ---------------------------------------------------------------------------
//  Persistence encoding (explicit little-endian, CRC added by the store)
// ---------------------------------------------------------------------------
// Format 9 adds about 300 bytes (two tanks with full calibration tables and
// the pump calibration provenance). test_tanks keeps the worst case in check.
enum { kBundleEncodedMax = 2560, kSecretsEncodedMax = 384 };
size_t encodeBundle(const ConfigBundle &c, uint8_t *out, size_t cap);

// Values a format-1 bundle held that format 2 keeps elsewhere.
struct LegacyBundleExtras {
  bool from_format1;
  uint32_t bottle_capacity_ul[kPumpCount];  // per pump, kUnsetU32 when unset
  // The stored bundle predates the PHEC instrument (format < 6): its values
  // came from the retired analog inputs, so a session that was running must
  // not continue on the newly interpreted source.
  bool before_phec;
};
bool decodeBundle(const uint8_t *in, size_t len, ConfigBundle *out, LegacyBundleExtras *extras = NULL);
// An absolute pH correction volume expressed per litre of `reservoir_ml`,
// rounded to the nearest uL/L; kUnsetU32 without a usable volume or when the
// result falls outside what the per-litre field accepts (0.001-20 mL/L).
uint32_t phPerLitre(uint32_t pulse_ul, uint32_t reservoir_ml);
size_t encodeSecrets(const SecretConfig &s, uint8_t *out, size_t cap);
bool decodeSecrets(const uint8_t *in, size_t len, SecretConfig *out);

// ---------------------------------------------------------------------------
//  Redacted JSON (API responses and config_changed events)
// ---------------------------------------------------------------------------
struct SecretPresence {
  bool wifi_password;
  bool mqtt_user;
  bool mqtt_password;
  bool ota_password;
  bool operator_password;
  bool ap_password;
};
SecretPresence secretPresence(const SecretConfig &s);

void writeTimeOfDay(JsonWriter &w, const char *key, uint16_t minutes);
void writeProfileJson(JsonWriter &w, const CropProfile &p);
// One recipe, with its phases resolved onto the grow-session day axis.
void writeOneRecipeJson(JsonWriter &w, const RecipeConfig &r);
// The whole collection: {revision, max, selected, recipes:[...]}.
void writeRecipeJson(JsonWriter &w, const RecipeBook &b);
void writeInstallationJson(JsonWriter &w, const InstallationConfig &in);
void writeCalibrationJson(JsonWriter &w, const CalibrationConfig &c);
void writeTimingJson(JsonWriter &w, const TimingConfig &t);
void writeScheduleJson(JsonWriter &w, const ScheduleConfig &s);
void writeControlJson(JsonWriter &w, const ControlConfig &c);
void writeNetworkJson(JsonWriter &w, const NetworkConfig &n, const SecretPresence &sp);
void writeSensorJson(JsonWriter &w, const SensorConfig &s);
void writeTanksJson(JsonWriter &w, const ConfigBundle &c);
void writeObjectJson(JsonWriter &w, const ConfigBundle &c, uint8_t object, const SecretPresence &sp);
uint16_t objectRevision(const ConfigBundle &c, uint8_t object);

}  // namespace hc
