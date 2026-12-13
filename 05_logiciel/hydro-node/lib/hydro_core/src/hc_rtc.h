// hc_rtc.h -- the DS3231 real-time clock's register image, pure logic only.
//
// The module keeps time on its own coin cell while the node is unpowered; it
// does NOT power the ESP32 or the pumps. Its time is stored and read as UTC.
// The configured time zone (POSIX TZ) turns it into local time for the light
// schedules and the display, so a DST change never rewrites the module.
//
// Validity, from the datasheet (Analog Devices DS3231, registers 00h-06h and
// the status register 0Fh):
//   - the Oscillator Stop Flag (OSF, 0Fh bit 7) set means the oscillator
//     stopped at some point -- first power-up, a flat or missing cell -- so
//     the time is NOT trusted. It is evidence of invalid time, not a battery
//     gauge: no percentage is ever derived from it.
//   - every BCD field must decode within its range and the date must exist;
//   - the year must be plausible (2024-2099) for this installation.
// OSF is cleared only after a deliberate, valid write that reads back.
//
// The bus driver (src/periph_service.cpp) moves these seven bytes over I2C.

#pragma once

#include <cstdint>

namespace hc {

static const uint8_t kDs3231Address = 0x68;
static const uint8_t kDs3231RegTime = 0x00;     // 7 bytes: s, min, h, dow, date, month|century, year
static const uint8_t kDs3231RegControl = 0x0E;
static const uint8_t kDs3231RegStatus = 0x0F;
static const uint8_t kDs3231Osf = 0x80;         // status bit 7

// First plausible instant (2024-01-01T00:00:00Z) and the last the two-digit
// year can express with the century bit (2099-12-31T23:59:59Z).
static const int64_t kRtcMinUtcMs = 1704067200000ll;
static const int64_t kRtcMaxUtcMs = 4102444799000ll;

// Encodes `utc_ms` (whole seconds) into the seven time registers, 24-hour
// mode. False when outside the plausible range.
bool ds3231Encode(int64_t utc_ms, uint8_t regs[7]);

enum RtcDecode : uint8_t {
  kRtcDecodeOk = 0,
  kRtcDecodeBadField = 1,     // a BCD digit or field out of range
  kRtcDecodeBadDate = 2,      // e.g. 31 February
  kRtcDecodeImplausible = 3,  // before 2024 or after 2099
  kRtcDecode12Hour = 4,       // 12-hour mode: never written by this firmware
};
// Decodes the seven time registers to UTC milliseconds.
uint8_t ds3231Decode(const uint8_t regs[7], int64_t *utc_ms);
const char *rtcDecodeName(uint8_t d);

// When the node should write the module, given what it knows. Writes are
// rare on purpose: once when a trustworthy source first sets the clock in a
// boot, then at most daily, and only when the module drifted or is invalid.
//   source_trusted  the system clock came from NTP or a deliberate operator act
//   rtc_valid       the module read back valid (OSF clear, fields valid)
//   drift_ms        |module - system| at the last comparison
//   since_write_ms  since the last write this boot, UINT64 max = never
bool rtcShouldRefresh(bool source_trusted, bool rtc_valid, int64_t drift_ms, uint64_t since_write_ms);

}  // namespace hc
