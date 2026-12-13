#include "hc_tank.h"

#include <cstdio>
#include <cstring>

#include "hc_config.h"
#include "hc_json_writer.h"

namespace hc {

namespace {

bool tfail(ValidationError *e, const char *field, const char *msg) {
  if (e != NULL) {
    copyString(e->field, sizeof(e->field), field);
    copyString(e->message, sizeof(e->message), msg);
  }
  return false;
}

// Minimum separation of two references: closer than this, a centimetre of
// sensor noise would decide the whole slope.
const uint16_t kMinSeparationMm = 10;
const uint32_t kMinSeparationMl = 100;   // 0.1 L

}  // namespace

const char *tankIdName(uint8_t id) { return id == kTankReserve ? "reserve" : "solution"; }

bool tankIdFromName(const char *s, uint8_t *out) {
  if (s == NULL) return false;
  if (strcmp(s, "solution") == 0) { *out = kTankSolution; return true; }
  if (strcmp(s, "reserve") == 0) { *out = kTankReserve; return true; }
  return false;
}

const char *tankSourceName(uint8_t s) {
  switch (s) {
  case kTankSrcVl53l0x: return "vl53l0x";
  case kTankSrcHcsr04: return "hcsr04";
  default: return "manual";
  }
}

bool tankSourceFromName(const char *s, uint8_t *out) {
  if (s == NULL) return false;
  if (strcmp(s, "manual") == 0) { *out = kTankSrcManual; return true; }
  if (strcmp(s, "vl53l0x") == 0) { *out = kTankSrcVl53l0x; return true; }
  if (strcmp(s, "hcsr04") == 0) { *out = kTankSrcHcsr04; return true; }
  return false;
}

const char *tankCalKindName(uint8_t k) {
  switch (k) {
  case kTankCalTwoPoint: return "two_point";
  case kTankCalTable: return "table";
  default: return "none";
  }
}

bool tankCalKindFromName(const char *s, uint8_t *out) {
  if (s == NULL) return false;
  if (strcmp(s, "none") == 0) { *out = kTankCalNone; return true; }
  if (strcmp(s, "two_point") == 0) { *out = kTankCalTwoPoint; return true; }
  if (strcmp(s, "table") == 0) { *out = kTankCalTable; return true; }
  return false;
}

const char *tankStateName(uint8_t s) {
  switch (s) {
  case kTankOk: return "ok";
  case kTankManualUnset: return "manual_unset";
  case kTankNotStarted: return "not_started";
  case kTankSensorFault: return "sensor_fault";
  case kTankStale: return "stale";
  case kTankUncalibrated: return "uncalibrated";
  case kTankExtrapolated: return "extrapolated";
  case kTankNoRange: return "out_of_range";
  default: return "unknown";
  }
}

// Default pins are distinct across the two tanks for every combination of
// sources (docs/hardware_baseline.md section 9): the reserve's XSHUT and ECHO
// share GPIO33 because one tank uses only one source at a time.
void tankDefaults(TankConfig *t, uint8_t id) {
  memset(t, 0, sizeof(*t));
  copyString(t->name, sizeof(t->name), id == kTankReserve ? "R\xC3\xA9serve d\xE2\x80\x99" "eau" : "Solution nutritive");
  t->capacity_ml = kUnsetU32;
  t->source = kTankSrcManual;
  t->manual_ml = kUnsetU32;
  t->xshut_pin = id == kTankReserve ? 33 : 19;
  t->i2c_address = id == kTankReserve ? 0x31 : 0x30;
  t->trig_pin = id == kTankReserve ? 14 : 13;
  t->echo_pin = id == kTankReserve ? 33 : 35;
  t->period_ms = 1000u;
  t->median_window = 5;
  t->stale_ms = 5000u;
  t->stable_mm = 8;
  t->cal.kind = kTankCalNone;
  t->cal.count = 0;
  t->cal.source = kTankSrcManual;
  t->cal.utc_ms = kNullI64;
  t->low_ml = kUnsetU32;
  t->high_ml = kUnsetU32;
  t->hysteresis_ml = kUnsetU32;
  t->alarm_delay_s = 10u;
  t->low_blocks_dosing = id == kTankSolution ? 1 : 0;
}

void tankSetDefaults(TankSet *s) {
  s->revision = 1;
  for (uint8_t i = 0; i < kTankCount; ++i) tankDefaults(&s->tank[i], i);
}

bool tankOutputPinAllowed(uint8_t pin) {
  return pin == 13 || pin == 14 || pin == 19 || pin == 33;
}

bool tankInputPinAllowed(uint8_t pin) {
  return tankOutputPinAllowed(pin) || pin == 35 || pin == 36 || pin == 39;
}

bool tankAddressAllowed(uint8_t addr) {
  if (addr < 0x08 || addr > 0x77) return false;
  if (addr == kRtcAddress) return false;
  if (addr >= 0x50 && addr <= 0x57) return false;
  return true;
}

void tankSensorRange(uint8_t source, uint16_t *min_mm, uint16_t *max_mm) {
  if (source == kTankSrcVl53l0x) {
    // ST datasheet: up to 2 m in long-range conditions; ranging below ~30 mm
    // is not specified.
    *min_mm = 30;
    *max_mm = 2000;
  } else if (source == kTankSrcHcsr04) {
    // ElecFreaks datasheet: 2 cm - 4 m.
    *min_mm = 20;
    *max_mm = 4000;
  } else {
    *min_mm = 0;
    *max_mm = 0;
  }
}

bool validateTankCalibration(const TankCalibration &c, uint32_t capacity_ml, ValidationError *e,
                             const char *field) {
  if (c.kind == kTankCalNone) {
    if (c.count != 0) return tfail(e, field, "no calibration holds no reference");
    return true;
  }
  if (c.kind > kTankCalTable) return tfail(e, field, "unknown calibration kind");
  if (c.source != kTankSrcVl53l0x && c.source != kTankSrcHcsr04) {
    return tfail(e, field, "a calibration belongs to a distance sensor");
  }
  if (c.kind == kTankCalTwoPoint && c.count != 2) return tfail(e, field, "two references required");
  if (c.kind == kTankCalTable && (c.count < 2 || c.count > kTankCalPointsMax)) {
    return tfail(e, field, "a table holds 2 to 8 references");
  }
  uint16_t lo = 0, hi = 0;
  tankSensorRange(c.source, &lo, &hi);
  for (uint8_t i = 0; i < c.count; ++i) {
    const TankCalPoint &p = c.pts[i];
    if (p.distance_mm < lo || p.distance_mm > hi) {
      char msg[112];
      snprintf(msg, sizeof(msg), "reference %u: distance outside the sensor's %u-%u mm", (unsigned)(i + 1),
               (unsigned)lo, (unsigned)hi);
      return tfail(e, field, msg);
    }
    if (p.volume_ml > kMaxReservoirMl) return tfail(e, field, "reference volume above 10000 L");
    if (isSetU32(capacity_ml) && p.volume_ml > capacity_ml) {
      return tfail(e, field, "a reference volume exceeds the tank capacity");
    }
    if (p.captured > 1) return tfail(e, field, "invalid capture flag");
    if (i == 0) continue;
    const TankCalPoint &q = c.pts[i - 1];
    if (p.volume_ml <= q.volume_ml) return tfail(e, field, "references must be ordered by increasing volume");
    if (p.distance_mm >= q.distance_mm) {
      return tfail(e, field, "reversed references: a fuller tank must read a SHORTER distance");
    }
    if (q.distance_mm - p.distance_mm < kMinSeparationMm) {
      return tfail(e, field, "references closer than 10 mm: not enough separation");
    }
    if (p.volume_ml - q.volume_ml < kMinSeparationMl) {
      return tfail(e, field, "references closer than 0.1 L: not enough separation");
    }
  }
  return true;
}

bool validateTankSet(const TankSet &s, uint8_t phec_de_pin, ValidationError *e) {
  uint8_t used[2][2];  // active pins per tank
  uint8_t vl_count = 0;
  for (uint8_t i = 0; i < kTankCount; ++i) {
    const TankConfig &t = s.tank[i];
    const char *pre = i == kTankReserve ? "tanks.reserve" : "tanks.solution";
    char field[48];
    snprintf(field, sizeof(field), "%s.name", pre);
    if (t.name[0] == '\0' || strlen(t.name) >= kTankNameMax || !isSafeUtf8Text(t.name)) {
      return tfail(e, field, "a name of 1 to 23 bytes");
    }
    snprintf(field, sizeof(field), "%s.capacity_l", pre);
    if (isSetU32(t.capacity_ml) && (t.capacity_ml == 0 || t.capacity_ml > kMaxReservoirMl)) {
      return tfail(e, field, "capacity: above 0 and at most 10000 L, or none");
    }
    snprintf(field, sizeof(field), "%s.manual_l", pre);
    if (isSetU32(t.manual_ml) && t.manual_ml > kMaxReservoirMl) return tfail(e, field, "at most 10000 L");
    if (isSetU32(t.manual_ml) && isSetU32(t.capacity_ml) && t.manual_ml > t.capacity_ml) {
      return tfail(e, field, "the current volume exceeds the capacity");
    }
    snprintf(field, sizeof(field), "%s.source", pre);
    if (t.source > kTankSrcHcsr04) return tfail(e, field, "manual, vl53l0x or hcsr04");
    used[i][0] = kTankNoPin;
    used[i][1] = kTankNoPin;
    if (t.source == kTankSrcVl53l0x) {
      ++vl_count;
      snprintf(field, sizeof(field), "%s.xshut_pin", pre);
      if (t.xshut_pin != kTankNoPin && !tankOutputPinAllowed(t.xshut_pin)) {
        return tfail(e, field, "XSHUT: GPIO13, 14, 19 or 33, or none");
      }
      snprintf(field, sizeof(field), "%s.i2c_address", pre);
      if (!tankAddressAllowed(t.i2c_address)) {
        return tfail(e, field, "address 0x08-0x77, not 0x50-0x57 or 0x68 (RTC module)");
      }
      used[i][0] = t.xshut_pin;
    } else if (t.source == kTankSrcHcsr04) {
      snprintf(field, sizeof(field), "%s.trig_pin", pre);
      if (!tankOutputPinAllowed(t.trig_pin)) return tfail(e, field, "TRIG: GPIO13, 14, 19 or 33");
      snprintf(field, sizeof(field), "%s.echo_pin", pre);
      if (!tankInputPinAllowed(t.echo_pin)) return tfail(e, field, "ECHO: GPIO13, 14, 19, 33, 35, 36 or 39");
      if (t.echo_pin == t.trig_pin) return tfail(e, field, "TRIG and ECHO must be different pins");
      used[i][0] = t.trig_pin;
      used[i][1] = t.echo_pin;
    }
    snprintf(field, sizeof(field), "%s.period_ms", pre);
    if (t.period_ms < 200u || t.period_ms > 10000u) return tfail(e, field, "sample period: 200 to 10000 ms");
    snprintf(field, sizeof(field), "%s.median_window", pre);
    if (t.median_window < 1 || t.median_window > kTankMedianMax) return tfail(e, field, "median of 1 to 9 samples");
    snprintf(field, sizeof(field), "%s.stale_ms", pre);
    if (t.stale_ms < 1000u || t.stale_ms > 60000u || t.stale_ms < t.period_ms) {
      return tfail(e, field, "stale after 1 to 60 s, and at least one sample period");
    }
    snprintf(field, sizeof(field), "%s.stable_mm", pre);
    if (t.stable_mm < 1 || t.stable_mm > 200) return tfail(e, field, "stable capture spread: 1 to 200 mm");
    snprintf(field, sizeof(field), "%s.calibration", pre);
    if (!validateTankCalibration(t.cal, t.capacity_ml, e, field)) return false;
    snprintf(field, sizeof(field), "%s.alarms", pre);
    if (isSetU32(t.low_ml) && t.low_ml > kMaxReservoirMl) return tfail(e, field, "low alarm: at most 10000 L");
    if (isSetU32(t.high_ml) && t.high_ml > kMaxReservoirMl) return tfail(e, field, "high alarm: at most 10000 L");
    if (isSetU32(t.low_ml) && isSetU32(t.high_ml) && t.low_ml >= t.high_ml) {
      return tfail(e, field, "the low alarm must be below the high alarm");
    }
    if ((isSetU32(t.low_ml) || isSetU32(t.high_ml)) && !isSetU32(t.hysteresis_ml)) {
      return tfail(e, field, "an alarm needs a hysteresis (0 allowed)");
    }
    if (isSetU32(t.hysteresis_ml) && t.hysteresis_ml > kMaxReservoirMl) return tfail(e, field, "hysteresis too large");
    if (isSetU32(t.low_ml) && isSetU32(t.high_ml) && isSetU32(t.hysteresis_ml) &&
        t.low_ml + t.hysteresis_ml >= t.high_ml) {
      return tfail(e, field, "the hysteresis must leave room between the low and high alarms");
    }
    if (t.alarm_delay_s > 3600u) return tfail(e, field, "alarm delay: 0 to 3600 s");
    if (t.low_blocks_dosing > 1) return tfail(e, field, "invalid flag");
  }
  // Two time-of-flight sensors both answer 0x29 at power-up: each needs its
  // own XSHUT so they can be given distinct addresses one at a time.
  if (vl_count == 2) {
    const TankConfig &a = s.tank[0];
    const TankConfig &b = s.tank[1];
    if (a.xshut_pin == kTankNoPin || b.xshut_pin == kTankNoPin) {
      return tfail(e, "tanks.xshut_pin", "two VL53L0X need one XSHUT line each");
    }
    if (a.i2c_address == b.i2c_address) return tfail(e, "tanks.i2c_address", "two VL53L0X need distinct addresses");
  }
  for (uint8_t i = 0; i < kTankCount; ++i) {
    for (uint8_t k = 0; k < 2; ++k) {
      const uint8_t p = used[i][k];
      if (p == kTankNoPin) continue;
      if (p == phec_de_pin) return tfail(e, "tanks", "a tank pin is the PHEC direction output");
      for (uint8_t m = 0; m < 2; ++m) {
        if (used[1 - i][m] == p) return tfail(e, "tanks", "the two tanks cannot share a sensor pin");
      }
    }
  }
  return true;
}

bool tankCalibrationUsable(const TankConfig &t) {
  if (t.source == kTankSrcManual) return false;
  if (t.cal.kind == kTankCalNone || t.cal.count < 2) return false;
  if (t.cal.source != t.source) return false;
  return validateTankCalibration(t.cal, t.capacity_ml, NULL, "");
}

// Linear through two references, for a top-mounted sensor:
//   V(d) = V_a + (d_a - d) / (d_a - d_b) * (V_b - V_a),  d_a > d_b, V_b > V_a.
// Integer arithmetic in 64 bits, rounded to the nearest millilitre.
static int64_t lerpVolume(const TankCalPoint &a, const TankCalPoint &b, uint16_t d) {
  const int64_t dd = (int64_t)a.distance_mm - (int64_t)b.distance_mm;  // > 0
  const int64_t num = ((int64_t)a.distance_mm - (int64_t)d) * ((int64_t)b.volume_ml - (int64_t)a.volume_ml);
  int64_t q = num >= 0 ? (num + dd / 2) / dd : -((-num + dd / 2) / dd);
  return (int64_t)a.volume_ml + q;
}

bool tankVolumeForDistance(const TankCalibration &c, uint16_t d, uint32_t *ml, bool *extrapolated) {
  *extrapolated = false;
  if (c.kind == kTankCalNone || c.count < 2) return false;
  // pts[0] is the emptiest reference (largest distance), pts[n-1] the fullest.
  const uint8_t n = c.count;
  int64_t v = 0;
  if (d > c.pts[0].distance_mm) {
    *extrapolated = true;
    v = lerpVolume(c.pts[0], c.pts[1], d);
  } else if (d < c.pts[n - 1].distance_mm) {
    *extrapolated = true;
    v = lerpVolume(c.pts[n - 2], c.pts[n - 1], d);
  } else {
    uint8_t k = 1;
    while (k < n - 1 && d < c.pts[k].distance_mm) ++k;
    v = lerpVolume(c.pts[k - 1], c.pts[k], d);
  }
  if (v < 0) {
    v = 0;
    *extrapolated = true;
  }
  if (v > (int64_t)kMaxReservoirMl) v = kMaxReservoirMl;
  *ml = (uint32_t)v;
  return true;
}

void tankFilterReset(TankFilter *f) { memset(f, 0, sizeof(*f)); }

void tankFilterPush(TankFilter *f, uint16_t mm, uint8_t window, uint64_t now_ms) {
  if (window < 1) window = 1;
  if (window > kTankMedianMax) window = kTankMedianMax;
  if (f->head >= window) f->head = 0;
  f->ring[f->head] = mm;
  f->head = (uint8_t)((f->head + 1) % window);
  if (f->count < window) ++f->count;
  f->last_valid_ms = now_ms == 0 ? 1 : now_ms;
  f->last_raw_mm = mm;
}

bool tankFilterMedian(const TankFilter &f, uint8_t window, uint16_t *median_mm, uint16_t *spread_mm) {
  uint8_t n = f.count;
  if (window < 1) window = 1;
  if (n > window) n = window;
  if (n == 0) return false;
  uint16_t v[kTankMedianMax];
  for (uint8_t i = 0; i < n; ++i) v[i] = f.ring[i];
  for (uint8_t i = 1; i < n; ++i) {  // insertion sort, n <= 9
    const uint16_t x = v[i];
    int j = i - 1;
    while (j >= 0 && v[j] > x) {
      v[j + 1] = v[j];
      --j;
    }
    v[j + 1] = x;
  }
  *median_mm = (n % 2) ? v[n / 2] : (uint16_t)(((uint32_t)v[n / 2 - 1] + v[n / 2] + 1) / 2);
  *spread_mm = (uint16_t)(v[n - 1] - v[0]);
  return true;
}

void tankAlarmReset(TankAlarmState *a) { memset(a, 0, sizeof(*a)); }

// One threshold. `raise_cond` is true when the condition that would RAISE the
// alarm holds, `clear_cond` when the one that would CLEAR it does; each must
// persist for `delay_ms` before the state changes.
static void stepAlarm(uint8_t *active, uint64_t *since, bool raise_cond, bool clear_cond, uint64_t delay_ms,
                      uint64_t now_ms) {
  const bool toward = *active ? clear_cond : raise_cond;
  if (!toward) {
    *since = 0;
    return;
  }
  if (*since == 0) *since = now_ms == 0 ? 1 : now_ms;
  if (now_ms - *since >= delay_ms) {
    *active = *active ? 0 : 1;
    *since = 0;
  }
}

void tankAlarmUpdate(TankAlarmState *a, const TankConfig &t, bool valid, uint32_t ml, uint64_t now_ms) {
  const uint64_t delay = (uint64_t)t.alarm_delay_s * 1000ull;
  const uint32_t hyst = isSetU32(t.hysteresis_ml) ? t.hysteresis_ml : 0;
  if (!isSetU32(t.low_ml)) {
    a->low_active = 0;
    a->low_since_ms = 0;
  } else if (valid) {
    stepAlarm(&a->low_active, &a->low_since_ms, ml < t.low_ml, (uint64_t)ml >= (uint64_t)t.low_ml + hyst, delay,
              now_ms);
  } else {
    a->low_since_ms = 0;  // unknown: neither raised nor cleared
  }
  if (!isSetU32(t.high_ml)) {
    a->high_active = 0;
    a->high_since_ms = 0;
  } else if (valid) {
    const bool clear = t.high_ml >= hyst ? ml + hyst <= t.high_ml : ml == 0;
    stepAlarm(&a->high_active, &a->high_since_ms, ml > t.high_ml, clear, delay, now_ms);
  } else {
    a->high_since_ms = 0;
  }
}

void tankReadingClear(TankReading *r) {
  memset(r, 0, sizeof(*r));
  r->volume_ml = kUnsetU32;
  r->filtered_mm = kUnsetU16;
  r->raw_mm = kUnsetU16;
  r->age_ms = kUnsetU32;
}

void tankEvaluate(const TankConfig &t, uint32_t manual_ml, const TankFilter &f, uint16_t last_raw_mm,
                  bool last_raw_valid, const char *device_fault, bool started, uint64_t now_ms,
                  TankReading *out) {
  tankReadingClear(out);
  out->source = t.source;
  if (t.source == kTankSrcManual) {
    out->volume_ml = manual_ml;
    out->usable = isSetU32(manual_ml);
    out->state = isSetU32(manual_ml) ? kTankOk : kTankManualUnset;
    return;
  }
  if (device_fault != NULL) copyString(out->error, sizeof(out->error), device_fault);
  out->raw_mm = last_raw_mm;
  out->raw_valid = last_raw_valid ? 1 : 0;
  uint16_t med = 0, spread = 0;
  const bool have = tankFilterMedian(f, t.median_window, &med, &spread);
  if (have) {
    out->filtered_mm = med;
    out->spread_mm = spread;
    out->samples = f.count < t.median_window ? f.count : t.median_window;
  }
  if (f.last_valid_ms != 0 && now_ms >= f.last_valid_ms) out->age_ms = (uint32_t)(now_ms - f.last_valid_ms);
  const bool stale = f.last_valid_ms == 0 || now_ms - f.last_valid_ms > t.stale_ms;
  if (!started) {
    out->state = device_fault != NULL && device_fault[0] != '\0' ? kTankSensorFault : kTankNotStarted;
    return;
  }
  if (stale) {
    if (device_fault != NULL && device_fault[0] != '\0') out->state = kTankSensorFault;
    else if (f.last_valid_ms == 0 && last_raw_mm != kUnsetU16 && !last_raw_valid) out->state = kTankNoRange;
    else out->state = f.last_valid_ms == 0 ? kTankNotStarted : kTankStale;
    return;
  }
  if (!tankCalibrationUsable(t)) {
    out->state = kTankUncalibrated;
    return;
  }
  uint32_t ml = 0;
  bool extra = false;
  if (!tankVolumeForDistance(t.cal, med, &ml, &extra)) {
    out->state = kTankUncalibrated;
    return;
  }
  out->volume_ml = ml;
  out->extrapolated = extra;
  out->state = extra ? kTankExtrapolated : kTankOk;
  out->usable = !extra;
}

// ---------------------------------------------------------------------------
//  Encoding
// ---------------------------------------------------------------------------
void encodeTankSet(ByteWriter &w, const TankSet &s) {
  w.u16(s.revision);
  for (uint8_t i = 0; i < kTankCount; ++i) {
    const TankConfig &t = s.tank[i];
    w.str(t.name, sizeof(t.name));
    w.u32(t.capacity_ml);
    w.u8(t.source);
    w.u32(t.manual_ml);
    w.u8(t.xshut_pin);
    w.u8(t.i2c_address);
    w.u8(t.trig_pin);
    w.u8(t.echo_pin);
    w.u32(t.period_ms);
    w.u8(t.median_window);
    w.u32(t.stale_ms);
    w.u16(t.stable_mm);
    w.u8(t.cal.kind);
    w.u8(t.cal.count);
    w.u8(t.cal.source);
    w.i64(t.cal.utc_ms);
    for (uint8_t k = 0; k < t.cal.count && k < kTankCalPointsMax; ++k) {
      w.u16(t.cal.pts[k].distance_mm);
      w.u32(t.cal.pts[k].volume_ml);
      w.u8(t.cal.pts[k].captured);
    }
    w.u32(t.low_ml);
    w.u32(t.high_ml);
    w.u32(t.hysteresis_ml);
    w.u32(t.alarm_delay_s);
    w.u8(t.low_blocks_dosing);
  }
}

void decodeTankSet(ByteReader &r, TankSet *s) {
  s->revision = r.u16();
  for (uint8_t i = 0; i < kTankCount; ++i) {
    TankConfig &t = s->tank[i];
    r.str(t.name, sizeof(t.name));
    t.capacity_ml = r.u32();
    t.source = r.u8();
    t.manual_ml = r.u32();
    t.xshut_pin = r.u8();
    t.i2c_address = r.u8();
    t.trig_pin = r.u8();
    t.echo_pin = r.u8();
    t.period_ms = r.u32();
    t.median_window = r.u8();
    t.stale_ms = r.u32();
    t.stable_mm = r.u16();
    t.cal.kind = r.u8();
    t.cal.count = r.u8();
    t.cal.source = r.u8();
    t.cal.utc_ms = r.i64();
    if (t.cal.count > kTankCalPointsMax) {
      r.ok = false;
      return;
    }
    memset(t.cal.pts, 0, sizeof(t.cal.pts));
    for (uint8_t k = 0; k < t.cal.count; ++k) {
      t.cal.pts[k].distance_mm = r.u16();
      t.cal.pts[k].volume_ml = r.u32();
      t.cal.pts[k].captured = r.u8();
    }
    t.low_ml = r.u32();
    t.high_ml = r.u32();
    t.hysteresis_ml = r.u32();
    t.alarm_delay_s = r.u32();
    t.low_blocks_dosing = r.u8();
  }
}

// ---------------------------------------------------------------------------
//  JSON
// ---------------------------------------------------------------------------
static void writeOneTankJson(JsonWriter &w, const TankConfig &t, uint8_t id, uint32_t solution_manual_ml) {
  w.beginObject();
  w.kvStr("id", tankIdName(id));
  w.kvStr("name", t.name);
  w.kvFixedU32OrNull("capacity_l", t.capacity_ml, 3);
  w.kvStr("source", tankSourceName(t.source));
  w.kvFixedU32OrNull("manual_l", id == kTankSolution ? solution_manual_ml : t.manual_ml, 3);
  w.key("vl53l0x");
  w.beginObject();
  if (t.xshut_pin == kTankNoPin) w.kvNull("xshut_pin");
  else w.kvU64("xshut_pin", t.xshut_pin);
  w.kvU64("i2c_address", t.i2c_address);
  w.endObject();
  w.key("hcsr04");
  w.beginObject();
  w.kvU64("trig_pin", t.trig_pin);
  w.kvU64("echo_pin", t.echo_pin);
  w.endObject();
  w.kvU64("period_ms", t.period_ms);
  w.kvU64("median_window", t.median_window);
  w.kvU64("stale_ms", t.stale_ms);
  w.kvU64("stable_mm", t.stable_mm);
  w.key("calibration");
  w.beginObject();
  w.kvStr("kind", tankCalKindName(t.cal.kind));
  w.kvStr("source", tankSourceName(t.cal.source));
  w.kvBool("usable", tankCalibrationUsable(t));
  w.kvBool("matches_source", t.cal.kind != kTankCalNone && t.cal.source == t.source);
  w.kvI64OrNull("utc_ms", t.cal.utc_ms);
  w.key("points");
  w.beginArray();
  for (uint8_t k = 0; k < t.cal.count && k < kTankCalPointsMax; ++k) {
    w.beginObject();
    w.kvU64("distance_mm", t.cal.pts[k].distance_mm);
    w.kvFixed("volume_l", t.cal.pts[k].volume_ml, 3);
    w.kvBool("captured", t.cal.pts[k].captured != 0);
    w.endObject();
  }
  w.endArray();
  w.endObject();
  w.key("alarms");
  w.beginObject();
  w.kvFixedU32OrNull("low_l", t.low_ml, 3);
  w.kvFixedU32OrNull("high_l", t.high_ml, 3);
  w.kvFixedU32OrNull("hysteresis_l", t.hysteresis_ml, 3);
  w.kvU64("delay_s", t.alarm_delay_s);
  if (id == kTankSolution) w.kvBool("low_blocks_dosing", t.low_blocks_dosing != 0);
  w.endObject();
  w.endObject();
}

void writeTankSetJson(JsonWriter &w, const TankSet &s, uint32_t solution_manual_ml) {
  w.beginObject();
  w.kvU64("revision", s.revision);
  w.key("tanks");
  w.beginArray();
  for (uint8_t i = 0; i < kTankCount; ++i) writeOneTankJson(w, s.tank[i], i, solution_manual_ml);
  w.endArray();
  w.key("bus");
  w.beginObject();
  w.kvU64("sda_pin", 21);
  w.kvU64("scl_pin", 22);
  w.endObject();
  w.endObject();
}

}  // namespace hc
