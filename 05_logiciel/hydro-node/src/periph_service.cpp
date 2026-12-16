#include "periph_service.h"

#include <VL53L0X.h>
#include <Wire.h>
#include <driver/gpio.h>
#include <esp_timer.h>
#include <soc/gpio_struct.h>

#include <cstring>

#include "config_store.h"
#include "hc_config.h"
#include "hc_rtc.h"
#include "shared_state.h"
#include "time_service.h"

namespace periph {
namespace {

constexpr uint8_t kSdaPin = 21;
constexpr uint8_t kSclPin = 22;
constexpr uint32_t kI2cHz = 100000;
constexpr uint16_t kI2cTimeoutMs = 20;
constexpr uint32_t kTickMs = 10;
constexpr uint32_t kPublishMs = 200;
constexpr uint32_t kRtcPollMs = 60000;
// The HC-SR04 needs >= 60 ms between measurements; two of them are kept
// 70 ms apart so neither hears the other's burst.
constexpr uint32_t kUltrasonicGapMs = 70;
// The echo of a 4 m target is ~23 ms; a module seeing nothing holds ECHO
// high for ~38 ms. Past this the measurement is abandoned.
constexpr uint32_t kEchoTimeoutMs = 45;
constexpr uint32_t kEchoMinUs = 116;     // 20 mm
constexpr uint32_t kEchoMaxUs = 23400;   // 4000 mm
constexpr uint32_t kVlReadyTimeoutMs = 500;
// Ranging timing budget. ST's "high accuracy" profile (UM2039 table 9) uses
// 200 ms: longer than the 33 ms default, so each range averages more photons
// and the reading of a liquid surface spreads less. The unit ranges back to
// back at this pace; the task still takes one sample per tank period.
constexpr uint32_t kVlBudgetUs = 200000;
constexpr uint8_t kFailLimit = 5;        // consecutive failures before a reset
constexpr uint32_t kRetryMs = 10000;
constexpr uint32_t kTaskStack = 3584;
constexpr UBaseType_t kTaskPrio = 2;     // below control (4) and PHEC (5)

SemaphoreHandle_t g_bus = NULL;
bool g_bus_started = false;
char g_bus_error[32] = "";
TaskHandle_t g_task = NULL;
volatile bool g_reload = true;
portMUX_TYPE g_mux = portMUX_INITIALIZER_UNLOCKED;
SolutionForControl g_sol = {0, false, hc::kUnsetU32, false};

// What the task needs from the configuration, not the whole 2.3 KB bundle.
struct PeriphCfg {
  hc::TankSet tanks;
  uint32_t reservoir_ml;   // the solution tank's manual volume
  uint8_t rtc_enabled;
  uint8_t phec_de_pin;
};
PeriphCfg g_cfg;

struct Echo {
  volatile int64_t rise_us;
  volatile int64_t fall_us;
  volatile uint8_t edges;
  uint8_t pin;
};
Echo g_echo[hc::kTankCount];

// What one tank's acquisition is doing, with the settings it was started
// with (so a configuration change knows what to tear down).
struct Slot {
  uint8_t source;
  uint8_t xshut;
  uint8_t addr;
  uint8_t trig;
  uint8_t echo;
  uint8_t window;
  bool started;
  bool irq;
  hc::TankFilter filter;
  hc::TankAlarmState alarm;
  uint16_t last_raw;
  bool last_raw_valid;
  uint64_t next_due_ms;
  uint64_t busy_since_ms;   // HC-SR04 trigger time / VL53L0X wait for data, 0 = idle
  uint8_t fails;
  uint64_t retry_at_ms;
  uint32_t ok;
  uint32_t bad;
  char error[24];
  bool logged_fail;         // a failed VL53L0X start was already printed
};
Slot g_slot[hc::kTankCount];
VL53L0X g_vl[hc::kTankCount];
uint64_t g_last_trigger_ms = 0;
uint64_t g_next_publish_ms = 0;

RtcSnap g_rtc;
uint64_t g_rtc_next_ms = 0;
uint64_t g_rtc_written_ms = 0;  // 0 = never this boot
hc::TankReading g_read[hc::kTankCount];

uint64_t nowMs() { return (uint64_t)esp_timer_get_time() / 1000ull; }

bool busLock(uint32_t ms) { return g_bus != NULL && xSemaphoreTake(g_bus, pdMS_TO_TICKS(ms)) == pdTRUE; }
void busUnlock() { xSemaphoreGive(g_bus); }

bool probe(uint8_t addr) {
  Wire.beginTransmission(addr);
  return Wire.endTransmission() == 0;
}

void setError(char *dst, size_t cap, const char *e) { hc::copyString(dst, cap, e == NULL ? "" : e); }

// Starts the bus when something needs it. The pins are refused when the
// PHEC transceiver uses one of them for its direction line.
bool ensureBus() {
  if (g_bus_started) return true;
  if (g_cfg.phec_de_pin == kSdaPin || g_cfg.phec_de_pin == kSclPin) {
    setError(g_bus_error, sizeof(g_bus_error), "pins_used_by_phec_direction");
    return false;
  }
  if (!Wire.begin(kSdaPin, kSclPin, kI2cHz)) {
    setError(g_bus_error, sizeof(g_bus_error), "i2c_start_failed");
    return false;
  }
  Wire.setTimeOut(kI2cTimeoutMs);
  g_bus_started = true;
  g_bus_error[0] = '\0';
  return true;
}

void loadCfg() { g_config.getPeriph(&g_cfg.tanks, &g_cfg.reservoir_ml, &g_cfg.rtc_enabled, &g_cfg.phec_de_pin, NULL); }

bool busNeeded() {
  if (g_cfg.rtc_enabled) return true;
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    if (g_cfg.tanks.tank[i].source == hc::kTankSrcVl53l0x) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
//  DS3231
// ---------------------------------------------------------------------------
bool rtcReadRegs(uint8_t regs[7], uint8_t *status) {
  Wire.beginTransmission(hc::kDs3231Address);
  Wire.write(hc::kDs3231RegTime);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)hc::kDs3231Address, (uint8_t)7) != 7) return false;
  for (int i = 0; i < 7; ++i) regs[i] = (uint8_t)Wire.read();
  Wire.beginTransmission(hc::kDs3231Address);
  Wire.write(hc::kDs3231RegStatus);
  if (Wire.endTransmission(false) != 0) return false;
  if (Wire.requestFrom((uint8_t)hc::kDs3231Address, (uint8_t)1) != 1) return false;
  *status = (uint8_t)Wire.read();
  return true;
}

// One detection/read, bus already locked. Updates g_rtc.
void rtcPollLocked() {
  g_rtc.probed = true;
  g_rtc.present = probe(hc::kDs3231Address);
  g_rtc.read_mono_us = (uint64_t)esp_timer_get_time();
  if (!g_rtc.present) {
    g_rtc.valid = false;
    g_rtc.utc_ms = hc::kNullI64;
    g_rtc.drift_ms = hc::kNullI64;
    setError(g_rtc.error, sizeof(g_rtc.error), "rtc_absent");
    return;
  }
  uint8_t regs[7] = {0};
  uint8_t status = 0;
  if (!rtcReadRegs(regs, &status)) {
    g_rtc.valid = false;
    setError(g_rtc.error, sizeof(g_rtc.error), "read_failed");
    return;
  }
  int64_t utc = hc::kNullI64;
  g_rtc.decode = hc::ds3231Decode(regs, &utc);
  g_rtc.osf = (status & hc::kDs3231Osf) != 0;
  g_rtc.utc_ms = g_rtc.decode == hc::kRtcDecodeOk ? utc : hc::kNullI64;
  g_rtc.valid = !g_rtc.osf && g_rtc.decode == hc::kRtcDecodeOk;
  if (g_rtc.osf) setError(g_rtc.error, sizeof(g_rtc.error), "oscillator_stopped");
  else if (g_rtc.decode != hc::kRtcDecodeOk) setError(g_rtc.error, sizeof(g_rtc.error), hc::rtcDecodeName(g_rtc.decode));
  else g_rtc.error[0] = '\0';
  const int64_t node = g_time.utcForMono(g_rtc.read_mono_us);
  g_rtc.drift_ms = (g_rtc.valid && node != hc::kNullI64) ? utc - node : hc::kNullI64;
}

bool rtcWriteLocked(int64_t utc_ms, char *err, size_t cap) {
  uint8_t regs[7];
  if (!hc::ds3231Encode(utc_ms, regs)) {
    setError(err, cap, "implausible_time");
    return false;
  }
  if (!probe(hc::kDs3231Address)) {
    setError(err, cap, "rtc_absent");
    return false;
  }
  Wire.beginTransmission(hc::kDs3231Address);
  Wire.write(hc::kDs3231RegTime);
  Wire.write(regs, 7);
  if (Wire.endTransmission() != 0) {
    setError(err, cap, "write_failed");
    return false;
  }
  // Clear OSF only now that a valid time is in the registers; the other
  // status bits (32 kHz output, alarm flags) are left as they were.
  uint8_t back[7] = {0};
  uint8_t status = 0;
  if (!rtcReadRegs(back, &status)) {
    setError(err, cap, "readback_failed");
    return false;
  }
  Wire.beginTransmission(hc::kDs3231Address);
  Wire.write(hc::kDs3231RegStatus);
  Wire.write((uint8_t)(status & (uint8_t)~hc::kDs3231Osf));
  if (Wire.endTransmission() != 0) {
    setError(err, cap, "write_failed");
    return false;
  }
  // Read back: the time we wrote (within two seconds) and OSF clear.
  if (!rtcReadRegs(back, &status)) {
    setError(err, cap, "readback_failed");
    return false;
  }
  int64_t got = 0;
  const uint8_t d = hc::ds3231Decode(back, &got);
  const int64_t diff = got - (utc_ms / 1000) * 1000;
  if (d != hc::kRtcDecodeOk || (status & hc::kDs3231Osf) != 0 || diff < -2000 || diff > 2000) {
    setError(err, cap, "readback_mismatch");
    return false;
  }
  setError(err, cap, "");
  return true;
}

void noteRtcWrite(bool ok, const char *err) {
  g_rtc.write_mono_us = (uint64_t)esp_timer_get_time();
  g_rtc.write_ok = ok;
  if (ok) {
    ++g_rtc.writes;
    g_rtc_written_ms = nowMs();
    if (g_rtc_written_ms == 0) g_rtc_written_ms = 1;
  } else {
    setError(g_rtc.error, sizeof(g_rtc.error), err);
  }
}

// ---------------------------------------------------------------------------
//  HC-SR04
// ---------------------------------------------------------------------------
void IRAM_ATTR echoIsr(void *arg) {
  Echo *e = (Echo *)arg;
  const int64_t t = esp_timer_get_time();
  const uint32_t level = e->pin < 32 ? ((GPIO.in >> e->pin) & 1u) : ((GPIO.in1.data >> (e->pin - 32)) & 1u);
  if (level) {
    e->rise_us = t;
    e->fall_us = 0;
    e->edges = 1;
  } else if (e->edges == 1) {
    e->fall_us = t;
    e->edges = 2;
  }
}

// ---------------------------------------------------------------------------
//  Slots
// ---------------------------------------------------------------------------
void record(uint8_t i, uint16_t mm, bool valid, uint64_t now) {
  Slot &s = g_slot[i];
  s.last_raw = mm;
  s.last_raw_valid = valid;
  if (valid) {
    hc::tankFilterPush(&s.filter, mm, s.window, now);
    ++s.ok;
  } else {
    ++s.bad;
  }
}

void teardown(uint8_t i) {
  Slot &s = g_slot[i];
  if (s.irq) {
    detachInterrupt(s.echo);
    s.irq = false;
  }
  if (s.source == hc::kTankSrcHcsr04 && s.started) {
    pinMode(s.trig, INPUT);  // released, never left driving
  }
  if (s.source == hc::kTankSrcVl53l0x && s.started && s.xshut != hc::kTankNoPin) {
    pinMode(s.xshut, INPUT);  // the breakout's pull-up keeps it running
  }
  s.started = false;
  s.busy_since_ms = 0;
}

// A start that failed: the error the page shows, and one console line for the
// first failure of a run (the retry every 10 s does not repeat it).
void vlStartFailed(uint8_t i, const char *why) {
  Slot &s = g_slot[i];
  setError(s.error, sizeof(s.error), why);
  if (!s.logged_fail) Serial.printf("level: %s VL53L0X not started: %s\n", hc::tankIdName(i), why);
  s.logged_fail = true;
}

// Bus locked. Wakes ONE VL53L0X (the others are held in reset or already
// moved) and gives it its tank's address.
bool vlStartLocked(uint8_t i) {
  Slot &s = g_slot[i];
  VL53L0X &d = g_vl[i];
  if (s.xshut != hc::kTankNoPin) {
    pinMode(s.xshut, INPUT);
    vTaskDelay(pdMS_TO_TICKS(3));  // tBOOT is 1.2 ms
  }
  // A fresh driver object at every start. The library writes the new address
  // through the object's CURRENT one, and an object kept from an earlier start
  // still points at the tank's address while the XSHUT reset above has put the
  // unit back at 0x29: the write went nowhere and the tank stayed in
  // address_not_taken until the next reboot (seen on hydro-node2, 2026-12-16,
  // after switching the source to manual and back).
  d = VL53L0X();
  d.setBus(&Wire);
  d.setTimeout(100);
  const bool at_default = probe(hc::kVl53l0xDefaultAddress);
  const bool at_own = !at_default && probe(s.addr);
  if (!at_default && !at_own) {
    vlStartFailed(i, "absent");
    return false;
  }
  // setAddress() writes through the object's current address (0x29 for a
  // fresh object). A unit that kept its address across an ESP32 restart
  // ignores that write, and the object follows it to the same address.
  d.setAddress(s.addr);
  if (!probe(s.addr)) {
    vlStartFailed(i, "address_not_taken");
    return false;
  }
  if (!d.init() || !d.setMeasurementTimingBudget(kVlBudgetUs)) {
    vlStartFailed(i, "init_failed");
    return false;
  }
  d.setTimeout(50);
  d.startContinuous(0);
  s.started = true;
  s.fails = 0;
  s.busy_since_ms = 0;
  s.error[0] = '\0';
  // One console line per start: where the unit answered tells whether its
  // XSHUT line really reset it (0x29) or it kept its address (no XSHUT).
  char xs[8] = "none";
  if (s.xshut != hc::kTankNoPin) snprintf(xs, sizeof(xs), "GPIO%u", (unsigned)s.xshut);
  Serial.printf("level: %s VL53L0X at 0x%02X (answered at 0x%02X), XSHUT %s, budget %lu ms\n", hc::tankIdName(i),
                (unsigned)s.addr, (unsigned)(at_default ? hc::kVl53l0xDefaultAddress : s.addr), xs,
                (unsigned long)(kVlBudgetUs / 1000));
  s.logged_fail = false;
  return true;
}

// Starts every configured VL53L0X in sequence: all held in reset first, then
// released and addressed one by one.
void vlStartAll() {
  bool any = false;
  for (uint8_t i = 0; i < hc::kTankCount; ++i) any |= g_slot[i].source == hc::kTankSrcVl53l0x;
  if (!any) return;
  if (!ensureBus()) {
    for (uint8_t i = 0; i < hc::kTankCount; ++i) {
      if (g_slot[i].source == hc::kTankSrcVl53l0x) setError(g_slot[i].error, sizeof(g_slot[i].error), "bus_unavailable");
    }
    return;
  }
  if (!busLock(500)) return;
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    const Slot &s = g_slot[i];
    if (s.source == hc::kTankSrcVl53l0x && s.xshut != hc::kTankNoPin) {
      pinMode(s.xshut, OUTPUT);
      digitalWrite(s.xshut, LOW);
    }
  }
  vTaskDelay(pdMS_TO_TICKS(10));
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    if (g_slot[i].source != hc::kTankSrcVl53l0x) continue;
    if (!vlStartLocked(i)) g_slot[i].retry_at_ms = nowMs() + kRetryMs;
  }
  busUnlock();
}

// One unit failed repeatedly: reset it ALONE (the other keeps its address).
void vlRestart(uint8_t i) {
  Slot &s = g_slot[i];
  if (!ensureBus() || !busLock(200)) return;
  if (s.xshut != hc::kTankNoPin) {
    pinMode(s.xshut, OUTPUT);
    digitalWrite(s.xshut, LOW);
    vTaskDelay(pdMS_TO_TICKS(10));
  }
  s.started = false;
  if (!vlStartLocked(i)) s.retry_at_ms = nowMs() + kRetryMs;
  busUnlock();
}

void vlFail(uint8_t i, const char *why, uint64_t now) {
  Slot &s = g_slot[i];
  record(i, hc::kUnsetU16, false, now);
  s.busy_since_ms = 0;
  if (++s.fails >= kFailLimit) {
    setError(s.error, sizeof(s.error), why);
    s.started = false;
    s.retry_at_ms = now + kRetryMs;
  }
}

void vlSample(uint8_t i, uint64_t now) {
  Slot &s = g_slot[i];
  VL53L0X &d = g_vl[i];
  if (!busLock(20)) return;  // the RTC holds the bus: next tick
  const uint8_t ready = d.readReg(VL53L0X::RESULT_INTERRUPT_STATUS);
  if (d.last_status != 0) {
    busUnlock();
    vlFail(i, "i2c_error", now);
    s.next_due_ms = now + g_cfg.tanks.tank[i].period_ms;
    return;
  }
  if ((ready & 0x07) == 0) {
    busUnlock();
    if (s.busy_since_ms == 0) s.busy_since_ms = now;
    if (now - s.busy_since_ms > kVlReadyTimeoutMs) {
      vlFail(i, "timeout", now);
      s.next_due_ms = now + g_cfg.tanks.tank[i].period_ms;
    }
    return;  // not ready yet: look again next tick
  }
  const uint8_t rs = d.readReg(VL53L0X::RESULT_RANGE_STATUS);
  const uint16_t mm = d.readReg16Bit(VL53L0X::RESULT_RANGE_STATUS + 10);
  d.writeReg(VL53L0X::SYSTEM_INTERRUPT_CLEAR, 0x01);
  const uint8_t bus_status = d.last_status;
  busUnlock();
  s.busy_since_ms = 0;
  s.next_due_ms = now + g_cfg.tanks.tank[i].period_ms;
  if (bus_status != 0) {
    vlFail(i, "i2c_error", now);
    return;
  }
  s.fails = 0;
  s.error[0] = '\0';
  // Device range status 11 = valid; 8190/8191 = nothing in range.
  uint16_t lo = 0, hi = 0;
  hc::tankSensorRange(hc::kTankSrcVl53l0x, &lo, &hi);
  const bool valid = ((rs & 0x78) >> 3) == 11 && mm >= lo && mm <= hi;
  record(i, mm, valid, now);
}

void hcTrigger(uint8_t i, uint64_t now) {
  Slot &s = g_slot[i];
  Echo &e = g_echo[i];
  const uint32_t level = s.echo < 32 ? ((GPIO.in >> s.echo) & 1u) : ((GPIO.in1.data >> (s.echo - 32)) & 1u);
  if (level) {  // still high from a previous burst: try again shortly
    s.next_due_ms = now + kUltrasonicGapMs;
    return;
  }
  e.edges = 0;
  e.rise_us = 0;
  e.fall_us = 0;
  digitalWrite(s.trig, HIGH);
  esp_rom_delay_us(10);
  digitalWrite(s.trig, LOW);
  s.busy_since_ms = now == 0 ? 1 : now;
  g_last_trigger_ms = now;
}

void hcCheck(uint8_t i, uint64_t now) {
  Slot &s = g_slot[i];
  Echo &e = g_echo[i];
  const uint32_t period = g_cfg.tanks.tank[i].period_ms;
  if (e.edges >= 2 && e.fall_us > e.rise_us) {
    const uint32_t us = (uint32_t)(e.fall_us - e.rise_us);
    // 343 m/s at 20 degC, there and back: mm = us * 0.343 / 2.
    const uint16_t mm = (uint16_t)(((uint64_t)us * 343u + 1000u) / 2000u);
    const bool valid = us >= kEchoMinUs && us <= kEchoMaxUs;
    record(i, valid ? mm : (us > kEchoMaxUs ? (uint16_t)4001 : mm), valid, now);
    s.fails = 0;
    s.error[0] = '\0';
    s.busy_since_ms = 0;
    s.next_due_ms = now + period;
    return;
  }
  if (now - s.busy_since_ms < kEchoTimeoutMs) return;
  // No echo at all: the module is absent, unpowered or miswired; a rising
  // edge without its fall: nothing within range.
  const bool none = e.edges == 0;
  record(i, hc::kUnsetU16, false, now);
  s.busy_since_ms = 0;
  s.next_due_ms = now + period;
  if (none) {
    if (++s.fails >= kFailLimit) setError(s.error, sizeof(s.error), "no_echo");
  } else {
    s.fails = 0;
  }
}

void hcStart(uint8_t i) {
  Slot &s = g_slot[i];
  Echo &e = g_echo[i];
  pinMode(s.trig, OUTPUT);
  digitalWrite(s.trig, LOW);
  pinMode(s.echo, INPUT);
  e.pin = s.echo;
  e.edges = 0;
  attachInterruptArg(s.echo, echoIsr, &e, CHANGE);
  s.irq = true;
  s.started = true;
  s.fails = 0;
  s.error[0] = '\0';
  // Two ultrasonic tanks start half a period apart.
  s.next_due_ms = nowMs() + 200 + (uint64_t)i * 500;
}

// Applies the configuration the task just copied. A tank whose sensor
// settings did not change keeps its filter and alarms.
void applyConfig() {
  bool vl_changed = false;
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    const hc::TankConfig &t = g_cfg.tanks.tank[i];
    Slot &s = g_slot[i];
    const bool same = s.source == t.source && s.xshut == t.xshut_pin && s.addr == t.i2c_address &&
                      s.trig == t.trig_pin && s.echo == t.echo_pin;
    if (s.window != t.median_window) {
      hc::tankFilterReset(&s.filter);
      s.window = t.median_window;
    }
    if (same && (s.started || t.source == hc::kTankSrcManual)) continue;
    if (s.source == hc::kTankSrcVl53l0x || t.source == hc::kTankSrcVl53l0x) vl_changed = true;
    teardown(i);
    s.source = t.source;
    s.xshut = t.xshut_pin;
    s.addr = t.i2c_address;
    s.trig = t.trig_pin;
    s.echo = t.echo_pin;
    s.window = t.median_window;
    hc::tankFilterReset(&s.filter);
    hc::tankAlarmReset(&s.alarm);
    s.last_raw = hc::kUnsetU16;
    s.last_raw_valid = false;
    s.fails = 0;
    s.retry_at_ms = 0;
    s.error[0] = '\0';
    s.logged_fail = false;
    if (t.source == hc::kTankSrcHcsr04) hcStart(i);
  }
  if (vl_changed) {
    for (uint8_t i = 0; i < hc::kTankCount; ++i) {
      if (g_slot[i].source == hc::kTankSrcVl53l0x) {
        teardown(i);
        hc::tankFilterReset(&g_slot[i].filter);
      }
    }
    vlStartAll();
    for (uint8_t i = 0; i < hc::kTankCount; ++i) {
      if (g_slot[i].source == hc::kTankSrcVl53l0x) g_slot[i].next_due_ms = nowMs() + 150;
    }
  }
  g_rtc.enabled = g_cfg.rtc_enabled != 0;
  if (busNeeded()) ensureBus();
}

void evaluate(uint64_t now) {
  SolutionForControl sol = {g_cfg.tanks.revision, false, hc::kUnsetU32, false};
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    const hc::TankConfig &t = g_cfg.tanks.tank[i];
    Slot &s = g_slot[i];
    const uint32_t manual = i == hc::kTankSolution ? g_cfg.reservoir_ml : t.manual_ml;
    hc::tankEvaluate(t, manual, s.filter, s.last_raw, s.last_raw_valid, s.error, s.started, now, &g_read[i]);
    hc::tankAlarmUpdate(&s.alarm, t, g_read[i].usable, g_read[i].volume_ml, now);
    g_read[i].low_alarm = s.alarm.low_active;
    g_read[i].high_alarm = s.alarm.high_active;
    if (i == hc::kTankSolution) {
      sol.usable = g_read[i].usable;
      sol.ml = g_read[i].usable ? g_read[i].volume_ml : hc::kUnsetU32;
      sol.low_alarm = s.alarm.low_active != 0 && t.low_blocks_dosing != 0;
    }
  }
  portENTER_CRITICAL(&g_mux);
  g_sol = sol;
  portEXIT_CRITICAL(&g_mux);
}

void publish() {
  if (!g_state.lock(20)) return;
  PeriphSnap &p = g_state.mut().periph;
  p.bus_started = g_bus_started;
  hc::copyString(p.bus_error, sizeof(p.bus_error), g_bus_error);
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    p.tank[i].r = g_read[i];
    p.tank[i].configured = g_slot[i].source != hc::kTankSrcManual;
    p.tank[i].tanks_revision = g_cfg.tanks.revision;
    p.tank[i].samples_ok = g_slot[i].ok;
    p.tank[i].samples_bad = g_slot[i].bad;
  }
  p.rtc = g_rtc;
  g_state.unlock();
}

void rtcMaintain(uint64_t now) {
  if (!g_cfg.rtc_enabled) return;
  const bool trusted_sync = g_time.takeTrustedSync();
  if (!trusted_sync && now < g_rtc_next_ms) return;
  g_rtc_next_ms = now + kRtcPollMs;
  if (!ensureBus() || !busLock(100)) return;
  rtcPollLocked();
  // After NTP or a deliberate operator act: refresh the module when it is
  // invalid or has drifted, at most once a day otherwise.
  if (g_rtc.present && g_time.trustedSource()) {
    const uint64_t since = g_rtc_written_ms == 0 ? UINT64_MAX : now - g_rtc_written_ms;
    const int64_t drift = g_rtc.drift_ms == hc::kNullI64 ? INT64_MAX / 2 : g_rtc.drift_ms;
    if ((trusted_sync || since != UINT64_MAX) && hc::rtcShouldRefresh(true, g_rtc.valid, drift, since)) {
      char err[24];
      const int64_t utc = g_time.utcForMono((uint64_t)esp_timer_get_time());
      const bool ok = utc != hc::kNullI64 && rtcWriteLocked(utc, err, sizeof(err));
      noteRtcWrite(ok, ok ? "" : err);
      if (ok) {
        log_i("rtc: DS3231 refreshed from the node clock");
        rtcPollLocked();
      }
    }
  }
  busUnlock();
}

void task(void *) {
  for (;;) {
    const uint64_t now = nowMs();
    if (g_reload) {
      g_reload = false;
      loadCfg();
      applyConfig();
    }
    for (uint8_t i = 0; i < hc::kTankCount; ++i) {
      Slot &s = g_slot[i];
      if (s.source == hc::kTankSrcManual) continue;
      if (!s.started) {
        if (s.source == hc::kTankSrcVl53l0x && s.retry_at_ms != 0 && now >= s.retry_at_ms) {
          s.retry_at_ms = 0;
          vlRestart(i);
          s.next_due_ms = nowMs() + 150;
        }
        continue;
      }
      if (s.source == hc::kTankSrcHcsr04) {
        if (s.busy_since_ms != 0) {
          hcCheck(i, now);
        } else if (now >= s.next_due_ms) {
          bool other_busy = false;
          for (uint8_t k = 0; k < hc::kTankCount; ++k) {
            if (k != i && g_slot[k].source == hc::kTankSrcHcsr04 && g_slot[k].busy_since_ms != 0) other_busy = true;
          }
          if (!other_busy && now - g_last_trigger_ms >= kUltrasonicGapMs) hcTrigger(i, now);
        }
      } else if (s.source == hc::kTankSrcVl53l0x) {
        if (s.busy_since_ms != 0 || now >= s.next_due_ms) vlSample(i, now);
      }
    }
    rtcMaintain(now);
    if (now >= g_next_publish_ms) {
      g_next_publish_ms = now + kPublishMs;
      evaluate(now);
      publish();
    }
    vTaskDelay(pdMS_TO_TICKS(kTickMs));
  }
}

}  // namespace

bool begin() {
  g_bus = xSemaphoreCreateMutex();
  memset(&g_rtc, 0, sizeof(g_rtc));
  g_rtc.utc_ms = hc::kNullI64;
  g_rtc.drift_ms = hc::kNullI64;
  for (uint8_t i = 0; i < hc::kTankCount; ++i) {
    memset(&g_slot[i], 0, sizeof(g_slot[i]));
    g_slot[i].source = hc::kTankSrcManual;
    g_slot[i].last_raw = hc::kUnsetU16;
    hc::tankReadingClear(&g_read[i]);
  }
  loadCfg();
  g_rtc.enabled = g_cfg.rtc_enabled != 0;
  // The RTC first, before anything else uses the clock: at boot the node
  // adopts a valid module time (OSF clear, fields valid) as its calendar.
  if (g_rtc.enabled && ensureBus() && busLock(200)) {
    rtcPollLocked();
    busUnlock();
    if (g_rtc.valid && g_time.setFromRtc(g_rtc.utc_ms, g_rtc.read_mono_us)) {
      g_rtc.used_at_boot = true;
      g_rtc.drift_ms = 0;
    }
    Serial.printf("rtc: DS3231 %s%s\n", g_rtc.present ? (g_rtc.valid ? "valid, clock set from it" : "present, time not valid: ")
                                                    : "absent",
                  g_rtc.present && !g_rtc.valid ? g_rtc.error : "");
  } else if (g_rtc.enabled) {
    Serial.printf("rtc: bus unavailable (%s)\n", g_bus_error);
  }
  g_rtc_next_ms = nowMs() + kRtcPollMs;
  publish();
  g_reload = true;
  return xTaskCreatePinnedToCore(task, "periph", kTaskStack, NULL, kTaskPrio, &g_task, 1) == pdPASS;
}

void configChanged() { g_reload = true; }

TaskHandle_t taskHandle() { return g_task; }
uint32_t stackBytes() { return kTaskStack; }

void solutionForControl(SolutionForControl *out) {
  portENTER_CRITICAL(&g_mux);
  *out = g_sol;
  portEXIT_CRITICAL(&g_mux);
}

bool rtcWrite(int64_t utc_ms, char *err, size_t cap) {
  if (!g_cfg.rtc_enabled) {
    setError(err, cap, "rtc_disabled");
    return false;
  }
  if (!g_bus_started) {
    setError(err, cap, "bus_unavailable");
    return false;
  }
  if (!busLock(300)) {
    setError(err, cap, "bus_busy");
    return false;
  }
  const bool ok = rtcWriteLocked(utc_ms, err, cap);
  noteRtcWrite(ok, ok ? "" : err);
  rtcPollLocked();
  busUnlock();
  publish();
  return ok;
}

int i2cScan(uint8_t *found, int cap, char *err, size_t err_cap, int *sda_level, int *scl_level) {
  setError(err, err_cap, "");
  if (sda_level != NULL) *sda_level = -1;
  if (scl_level != NULL) *scl_level = -1;
  // Read-only: the bus is never started for a scan (only a configured RTC or
  // VL53L0X starts it), and every probe holds the bus mutex like any other
  // transaction, so the acquisition task is never interleaved with.
  if (g_bus == NULL || !g_bus_started) {
    setError(err, err_cap, g_bus_error[0] != '\0' ? g_bus_error : "bus_not_started");
    return -1;
  }
  // The idle level of both lines, read from the pads between transactions: a
  // line held low (a short, or a module without power clamping it) is told
  // apart from a healthy bus where simply nobody answers.
  if (busLock(300)) {
    if (sda_level != NULL) *sda_level = gpio_get_level((gpio_num_t)kSdaPin);
    if (scl_level != NULL) *scl_level = gpio_get_level((gpio_num_t)kSclPin);
    busUnlock();
  }
  int n = 0;
  for (uint8_t a = 0x08; a <= 0x77; ++a) {
    if (!busLock(300)) {
      setError(err, err_cap, "bus_busy");
      return -1;
    }
    const bool hit = probe(a);
    busUnlock();
    if (hit) {
      if (found != NULL && n < cap) found[n] = a;
      ++n;
    }
  }
  return n;
}

}  // namespace periph
