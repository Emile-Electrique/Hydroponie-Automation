#include "hc_rtc.h"

namespace hc {

namespace {

int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2 ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

void civilFromDays(int64_t z, int *y, unsigned *m, unsigned *d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t yy = (int64_t)yoe + era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  *d = doy - (153 * mp + 2) / 5 + 1;
  *m = mp < 10 ? mp + 3 : mp - 9;
  *y = (int)(yy + (*m <= 2 ? 1 : 0));
}

uint8_t toBcd(unsigned v) { return (uint8_t)(((v / 10) << 4) | (v % 10)); }

bool fromBcd(uint8_t b, uint8_t mask, unsigned lo, unsigned hi, unsigned *out) {
  b &= mask;
  const unsigned hi_d = b >> 4, lo_d = b & 0x0F;
  if (lo_d > 9 || hi_d > 9) return false;
  const unsigned v = hi_d * 10 + lo_d;
  if (v < lo || v > hi) return false;
  *out = v;
  return true;
}

unsigned daysInMonth(int y, unsigned m) {
  static const unsigned k[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (m == 2) {
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return leap ? 29 : 28;
  }
  return k[m - 1];
}

}  // namespace

bool ds3231Encode(int64_t utc_ms, uint8_t regs[7]) {
  if (utc_ms < kRtcMinUtcMs || utc_ms > kRtcMaxUtcMs) return false;
  const int64_t secs = utc_ms / 1000;
  int64_t days = secs / 86400;
  int64_t rem = secs % 86400;
  if (rem < 0) {
    rem += 86400;
    --days;
  }
  int y = 0;
  unsigned m = 0, d = 0;
  civilFromDays(days, &y, &m, &d);
  // 1970-01-01 was a Thursday; the DS3231 day-of-week is 1-7, Monday = 1 here.
  const unsigned dow = (unsigned)(((days % 7) + 7 + 3) % 7) + 1;
  regs[0] = toBcd((unsigned)(rem % 60));
  regs[1] = toBcd((unsigned)((rem / 60) % 60));
  regs[2] = toBcd((unsigned)(rem / 3600));  // bit 6 clear: 24-hour mode
  regs[3] = toBcd(dow);
  regs[4] = toBcd(d);
  // Years 2000-2099 are written as 00-99 with the century bit CLEAR; the
  // decoder accepts either state of that bit for the same 20xx years, since
  // some modules toggle it on the 99 -> 00 rollover.
  regs[5] = toBcd(m);
  regs[6] = toBcd((unsigned)(y - 2000));
  return true;
}

uint8_t ds3231Decode(const uint8_t regs[7], int64_t *utc_ms) {
  unsigned s = 0, mi = 0, h = 0, dow = 0, d = 0, mo = 0, yy = 0;
  if (regs[2] & 0x40) return kRtcDecode12Hour;
  if (!fromBcd(regs[0], 0x7F, 0, 59, &s)) return kRtcDecodeBadField;
  if (!fromBcd(regs[1], 0x7F, 0, 59, &mi)) return kRtcDecodeBadField;
  if (!fromBcd(regs[2], 0x3F, 0, 23, &h)) return kRtcDecodeBadField;
  if (!fromBcd(regs[3], 0x07, 1, 7, &dow)) return kRtcDecodeBadField;
  if (!fromBcd(regs[4], 0x3F, 1, 31, &d)) return kRtcDecodeBadField;
  if (!fromBcd(regs[5], 0x1F, 1, 12, &mo)) return kRtcDecodeBadField;
  if (!fromBcd(regs[6], 0xFF, 0, 99, &yy)) return kRtcDecodeBadField;
  const int y = 2000 + (int)yy;
  if (d > daysInMonth(y, mo)) return kRtcDecodeBadDate;
  const int64_t days = daysFromCivil(y, mo, d);
  const int64_t ms = ((days * 86400) + (int64_t)h * 3600 + (int64_t)mi * 60 + (int64_t)s) * 1000;
  if (ms < kRtcMinUtcMs || ms > kRtcMaxUtcMs) return kRtcDecodeImplausible;
  *utc_ms = ms;
  return kRtcDecodeOk;
}

const char *rtcDecodeName(uint8_t d) {
  switch (d) {
  case kRtcDecodeOk: return "ok";
  case kRtcDecodeBadField: return "bad_field";
  case kRtcDecodeBadDate: return "bad_date";
  case kRtcDecodeImplausible: return "implausible_date";
  case kRtcDecode12Hour: return "twelve_hour_mode";
  default: return "unknown";
  }
}

bool rtcShouldRefresh(bool source_trusted, bool rtc_valid, int64_t drift_ms, uint64_t since_write_ms) {
  if (!source_trusted) return false;  // never copy an unverified clock into the module
  if (!rtc_valid) return true;
  const int64_t a = drift_ms < 0 ? -drift_ms : drift_ms;
  if (a < 2000) return false;                       // within two seconds: leave it
  if (since_write_ms == UINT64_MAX) return true;    // first trusted time this boot
  return since_write_ms >= 24ull * 3600ull * 1000ull;
}

}  // namespace hc
