// periph_service.h -- the I2C bus (GPIO21 SDA / GPIO22 SCL), the optional
// DS3231 clock and the two reservoir level sensors (configuration format 9).
//
// One low-priority task owns all of it. Every bus transaction holds one mutex,
// so the RTC and up to two VL53L0X never interleave, and every operation is
// bounded: an absent device, a stuck bus or a missing echo costs at most a
// short timeout here and never delays the PHEC worker, the control task, the
// output deadlines, Arrêter or Wi-Fi, which all run at higher priority.
//
//   VL53L0X  both answer 0x29 after power-up. At start every configured unit
//            is held in reset through its XSHUT line, then released ONE AT A
//            TIME and given its tank's address before the next one wakes. A
//            unit that keeps failing is reset and re-addressed alone; the
//            other keeps its address, so a tank never takes the other's data.
//   HC-SR04  a 10 us TRIG pulse, then the ECHO width is timed by edge
//            interrupts (no busy wait). Two ultrasonic sensors are never
//            triggered within 70 ms of each other, so one never hears the
//            other's burst (the module needs >= 60 ms between measurements).
//   DS3231   read at boot (UTC) and every minute for its status; written only
//            after NTP or a deliberate operator act (hc_rtc.h policy).
//
// Nothing here switches an output: no refill pump or valve exists.

#pragma once

#include <Arduino.h>

#include "hc_tank.h"

namespace periph {

// Starts the bus, reads the RTC (and hands a valid time to g_time), then the
// acquisition task. Call after the configuration and the time service exist.
bool begin();

// The configuration changed (any object): the task reloads it, resets the
// filters of a tank whose sensor settings changed, and re-runs the sensor
// start sequence when needed.
void configChanged();

// For the task table (console `tasks`, /api/status system.tasks).
TaskHandle_t taskHandle();
uint32_t stackBytes();

// The solution tank as the controller may use it. `tanks_revision` names the
// configuration the reading was computed with; the caller ignores a reading
// made for another revision.
struct SolutionForControl {
  uint16_t tanks_revision;
  bool usable;        // fresh, calibrated, inside the calibrated range
  uint32_t ml;        // kUnsetU32 unless usable
  bool low_alarm;     // the low alarm is active (whatever the source)
};
void solutionForControl(SolutionForControl *out);

// Writes `utc_ms` into the DS3231, clears its oscillator-stop flag and reads
// it back. Synchronous (a few milliseconds of bus time). `err` names the
// failure: rtc_disabled, bus_unavailable, rtc_absent, write_failed,
// readback_mismatch, implausible_time.
bool rtcWrite(int64_t utc_ms, char *err, size_t cap);

// Console `i2c-scan`: probes 0x08-0x77 on the running bus, one address per
// mutex hold, and lists who answers (up to `cap` addresses; the return value
// is the full count). Writes nothing to any device and never starts the bus:
// -1 with `err` (bus_not_started, bus_busy, ...) when it cannot scan. The
// idle SDA / SCL pad levels (1 high, 0 low, -1 unread) come back too.
int i2cScan(uint8_t *found, int cap, char *err, size_t err_cap, int *sda_level, int *scl_level);

}  // namespace periph
