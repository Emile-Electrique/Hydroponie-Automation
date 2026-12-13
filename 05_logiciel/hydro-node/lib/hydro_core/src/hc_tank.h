// hc_tank.h -- the two reservoirs (configuration format 9): the nutrient
// solution and the water reserve.
//
// They are TANKS, not the four chemical bottles. Each has a stable identity
// (solution = 0, reserve = 1), its own name, capacity, source of volume,
// sensor settings, calibration and alarm thresholds, and the two may use
// different sources at the same time.
//
//   source   Manuel     the operator enters the current volume. For the
//                       solution tank that value is the former single
//                       reservoir volume (control.reservoir_ml), so a
//                       migrated installation keeps exactly what it had.
//            VL53L0X    time-of-flight distance on the shared I2C bus, with
//                       its own XSHUT line and an address assigned at start.
//            HC-SR04    ultrasonic distance from a TRIG/ECHO pin pair.
//
// A distance becomes litres only through a CALIBRATION made on the real tank:
// two references (V(d) = V_low + (d_low - d)/(d_low - d_high) * (V_high -
// V_low), top-mounted sensor, constant cross-section) or a short monotonic
// table interpolated piecewise-linearly for an irregular container. Nothing
// is assumed about the tank's shape, and a reading outside the calibrated
// references is reported as an extrapolation that dosing never uses.
//
// Only the SOLUTION tank's volume enters nutrient and pH calculations. The
// two tanks are never summed and the reserve's capacity is never a dosing
// volume. No refill actuator exists: nothing here switches an output.
//
// Everything in this file is pure: the bus drivers live in the firmware
// (src/periph_service.cpp) and feed it raw distances.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_util.h"

namespace hc {

class JsonWriter;
struct ValidationError;

enum {
  kTankCount = 2,
  kTankNameMax = 24,
  kTankCalPointsMax = 8,
  kTankMedianMax = 9,
};

enum TankId : uint8_t {
  kTankSolution = 0,
  kTankReserve = 1,
};
const char *tankIdName(uint8_t id);          // "solution", "reserve"
bool tankIdFromName(const char *s, uint8_t *out);

enum TankSource : uint8_t {
  kTankSrcManual = 0,
  kTankSrcVl53l0x = 1,
  kTankSrcHcsr04 = 2,
};
const char *tankSourceName(uint8_t s);       // "manual", "vl53l0x", "hcsr04"
bool tankSourceFromName(const char *s, uint8_t *out);

enum TankCalKind : uint8_t {
  kTankCalNone = 0,
  kTankCalTwoPoint = 1,
  kTankCalTable = 2,
};
const char *tankCalKindName(uint8_t k);      // "none", "two_point", "table"
bool tankCalKindFromName(const char *s, uint8_t *out);

static const uint8_t kTankNoPin = 0xFF;
// The VL53L0X answers at 0x29 after power-up or an XSHUT reset.
static const uint8_t kVl53l0xDefaultAddress = 0x29;
// The DS3231 (0x68) and the AT24C32 EEPROM most DS3231 modules carry
// (0x50-0x57) share the bus: a range sensor is never given those addresses.
static const uint8_t kRtcAddress = 0x68;

// One reference of a calibration: a distance from the sensor to the liquid
// surface and the litres the tank held at that distance. `captured` tells a
// value measured live by the node (1) from one the operator typed (0).
struct TankCalPoint {
  uint32_t volume_ml;
  uint16_t distance_mm;
  uint8_t captured;
};

struct TankCalibration {
  uint8_t kind;      // TankCalKind
  uint8_t count;     // references in use: 2 for two_point, 2..8 for table
  uint8_t source;    // the TankSource the references were measured with
  // Sorted by volume, ascending; for a top-mounted sensor the distance then
  // DECREASES strictly (the surface rises towards the sensor).
  TankCalPoint pts[kTankCalPointsMax];
  int64_t utc_ms;    // when it was saved, kNullI64 without a valid clock
};

struct TankConfig {
  char name[kTankNameMax];
  uint32_t capacity_ml;       // kUnsetU32 = not entered
  uint8_t source;             // TankSource
  // Manual volume of the RESERVE tank. The solution tank's manual volume is
  // control.reservoir_ml (the pre-format-9 field), never duplicated here.
  uint32_t manual_ml;
  // VL53L0X
  uint8_t xshut_pin;          // kTankNoPin = none (only with a single VL53L0X)
  uint8_t i2c_address;        // assigned at start, 7-bit
  // HC-SR04
  uint8_t trig_pin;
  uint8_t echo_pin;
  // Acquisition (application design, not manufacturer data).
  uint32_t period_ms;         // one sample per period, 200-10000
  uint8_t median_window;      // median of this many VALID samples, 1-9
  uint32_t stale_ms;          // no valid sample for this long = stale
  uint16_t stable_mm;         // spread of the window accepted as a stable capture
  TankCalibration cal;
  // Alarms, in litres, each optional. They act after `alarm_delay_s` of
  // sustained condition and clear past the hysteresis for as long again.
  uint32_t low_ml;
  uint32_t high_ml;
  uint32_t hysteresis_ml;
  uint32_t alarm_delay_s;
  // Solution tank only: an active low alarm blocks automatic dosing.
  uint8_t low_blocks_dosing;
};

struct TankSet {
  uint16_t revision;
  TankConfig tank[kTankCount];
};

void tankDefaults(TankConfig *t, uint8_t id);
void tankSetDefaults(TankSet *s);

// GPIOs a tank sensor may use on this board. Excluded: the eight outputs
// (2, 4, 15, 16, 17, 25, 26, 27), the PHEC UART (18, 23), the I2C bus
// (21, 22), the strapping pins (0, 2, 5, 12, 15), the flash (6-11), the
// console UART (1, 3) and the retired analog inputs (32, 34), whose
// circuitry may still be wired. Output-capable: 13, 14, 19, 33. Input-only
// (ECHO): 35, 36, 39.
bool tankOutputPinAllowed(uint8_t pin);
bool tankInputPinAllowed(uint8_t pin);
// 0x08-0x77, never 0x29 unless it is the only VL53L0X, never the RTC/EEPROM.
bool tankAddressAllowed(uint8_t addr);

// Measurable distance of each sensor type, from its datasheet, in mm.
void tankSensorRange(uint8_t source, uint16_t *min_mm, uint16_t *max_mm);

// Validates both tanks together (pins must not collide across tanks or with
// the PHEC direction pin `phec_de_pin`, kTankNoPin when none).
bool validateTankSet(const TankSet &s, uint8_t phec_de_pin, ValidationError *e);
bool validateTankCalibration(const TankCalibration &c, uint32_t capacity_ml, ValidationError *e,
                             const char *field);

// The calibration is usable with the tank's current source: present, valid,
// and measured with the same kind of sensor.
bool tankCalibrationUsable(const TankConfig &t);

// Distance -> millilitres through the calibration. Returns false when there
// is no usable calibration. `*extrapolated` is set when the distance lies
// outside the calibrated references (the result then follows the nearest
// segment and is NOT a value dosing may use); a computed volume below zero is
// reported as 0 with `*extrapolated` set.
bool tankVolumeForDistance(const TankCalibration &c, uint16_t distance_mm, uint32_t *ml, bool *extrapolated);

// ---------------------------------------------------------------------------
//  Acquisition filter: only VALID samples enter it, and only they refresh
//  its age. The median of the last `window` valid samples is the reading.
// ---------------------------------------------------------------------------
struct TankFilter {
  uint16_t ring[kTankMedianMax];
  uint8_t count;     // valid samples held, <= window
  uint8_t head;      // next write position
  uint64_t last_valid_ms;  // 0 = never
  uint16_t last_raw_mm;    // last valid raw sample
};
void tankFilterReset(TankFilter *f);
void tankFilterPush(TankFilter *f, uint16_t mm, uint8_t window, uint64_t now_ms);
// Median and spread (max - min) of the held samples. False when empty.
bool tankFilterMedian(const TankFilter &f, uint8_t window, uint16_t *median_mm, uint16_t *spread_mm);

// ---------------------------------------------------------------------------
//  Alarms with persistence and hysteresis. An invalid or stale volume never
//  raises or clears an alarm: the last decided state is kept and the reading
//  is reported as unknown beside it.
// ---------------------------------------------------------------------------
struct TankAlarmState {
  uint8_t low_active;
  uint8_t high_active;
  uint64_t low_since_ms;    // condition (raise or clear) observed since, 0 = none
  uint64_t high_since_ms;
};
void tankAlarmReset(TankAlarmState *a);
void tankAlarmUpdate(TankAlarmState *a, const TankConfig &t, bool valid, uint32_t ml, uint64_t now_ms);

// What a tank reports right now.
enum TankState : uint8_t {
  kTankOk = 0,               // a valid volume inside the calibrated range
  kTankManualUnset = 1,      // manual source, no volume entered
  kTankNotStarted = 2,       // sensor configured, no sample yet
  kTankSensorFault = 3,      // device absent / bus or echo error
  kTankStale = 4,            // no valid sample within stale_ms
  kTankUncalibrated = 5,     // distance valid, no usable calibration
  kTankExtrapolated = 6,     // distance outside the calibrated references
  kTankNoRange = 7,          // samples arrive but are all out of range / invalid
};
const char *tankStateName(uint8_t s);

struct TankReading {
  uint8_t state;             // TankState
  uint8_t source;
  uint32_t volume_ml;        // kUnsetU32 when unknown (shown even if extrapolated)
  bool usable;               // volume may be used by control (solution tank)
  bool extrapolated;
  uint16_t filtered_mm;      // kUnsetU16 when none
  uint16_t spread_mm;
  uint16_t raw_mm;           // last raw sample, valid or not; kUnsetU16 when none
  uint8_t raw_valid;
  uint8_t samples;           // valid samples in the window
  uint32_t age_ms;           // since the last VALID sample, kUnsetU32 when none
  uint8_t low_alarm;
  uint8_t high_alarm;
  char error[24];            // the driver's last error for this device, "" = none
};
void tankReadingClear(TankReading *r);

// Derives a reading from a configuration, the filter and the driver state.
// `manual_ml` is the manual volume of that tank (control.reservoir_ml for the
// solution tank). `device_fault` names a driver error ("" = none).
void tankEvaluate(const TankConfig &t, uint32_t manual_ml, const TankFilter &f, uint16_t last_raw_mm,
                  bool last_raw_valid, const char *device_fault, bool started, uint64_t now_ms,
                  TankReading *out);

// Persistence encoding (appended to the configuration bundle, format 9).
void encodeTankSet(ByteWriter &w, const TankSet &s);
void decodeTankSet(ByteReader &r, TankSet *s);

// Redacted JSON of the configuration (litres and millimetres).
void writeTankSetJson(JsonWriter &w, const TankSet &s, uint32_t solution_manual_ml);

}  // namespace hc
