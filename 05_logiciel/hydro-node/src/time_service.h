// time_service.h -- monotonic/UTC mapping, LAN SNTP, calendar.
//
// Every elapsed-time decision in this firmware uses esp_timer_get_time().
// UTC is only a label: it starts unknown at every boot (no RTC), becomes
// "synced" when a source answers, and "holdover" after the configured period
// without an accepted resynchronization. Holdover means LOCALLY MAINTAINED,
// not unusable: the calendar keeps advancing from the last anchor, so light
// schedules and session ages survive losing the router, the PC or the
// Internet. A clock correction never changes an output duration, a mixing
// timer or a deadline.
//
// Two sources, both local: the configured LAN time server, and the operator's
// own browser through the access point. The browser path exists so a node with
// no Internet and no router can still be given a calendar; it never overwrites
// an already valid clock on its own.
//
// Records are published live, so each one carries its own UTC label (or null)
// at creation; there is no stored history to re-date later and no time-anchor
// record. The SNTP client in use does not expose round-trip delay or stratum,
// so uncertainty is reported as null rather than invented.

#pragma once

#include <Arduino.h>

#include "hc_records.h"
#include "shared_state.h"

class TimeService {
public:
  void begin();
  // Call after the network interface exists. Idempotent.
  void configure(const char *ntp_host, const char *tz, uint32_t holdover_ms);
  void tick(uint64_t mono_us);

  void stamp(uint64_t mono_us, hc::RecordTime *out);
  int64_t utcForMono(uint64_t mono_us);
  uint8_t quality();
  // Local calendar for calendar schedules; false when UTC or timezone is unknown.
  bool calendar(uint64_t mono_us, uint32_t *local_day, uint16_t *local_minute);

  void source(char *out, size_t cap);
  uint8_t sourceKind();
  // Adopt a UTC timestamp supplied by the operator's browser. Refused when a
  // clock is already established unless `force`, so merely opening the page on
  // another phone cannot move the installation's clock. Returns false when the
  // value is implausible or when an existing clock was kept.
  bool setFromOperator(int64_t utc_ms, bool force, uint64_t mono_us);
  // The DS3231 at boot: adopted only while no clock exists. Its quality is
  // "holdover" (maintained locally, not a network synchronization) and its
  // source says where it came from.
  bool setFromRtc(int64_t utc_ms, uint64_t mono_us);
  // True once after NTP or the operator set the clock: the RTC may then be
  // refreshed from it (hc::rtcShouldRefresh). A clock that came FROM the RTC
  // never raises it, so the module is never written with its own drift.
  bool takeTrustedSync();
  // The current clock came from NTP or a deliberate operator act.
  bool trustedSource();
  // Asks the configured server for the time now. False when none is set.
  bool requestNtpSync();
  void fill(TimeSnap *out, uint64_t mono_us);

private:
  static void syncCallback(struct timeval *tv);
  void applyPendingSync();

  SemaphoreHandle_t mutex_ = NULL;
  char host_[64] = {0};
  char tz_[48] = {0};
  bool sntp_running_ = false;
  uint32_t holdover_ms_ = 900000u;

  uint8_t quality_ = 0;
  uint8_t source_kind_ = 0;  // hc::TimeSource
  uint64_t anchor_mono_us_ = 0;  // mono/UTC pair of the last accepted synchronization
  int64_t anchor_utc_ms_ = 0;
  uint64_t last_sync_mono_us_ = 0;
  uint32_t sync_count_ = 0;

  volatile bool pending_ = false;
  volatile bool trusted_sync_ = false;
  uint64_t pending_mono_us_ = 0;
  int64_t pending_utc_ms_ = 0;
};

extern TimeService g_time;
