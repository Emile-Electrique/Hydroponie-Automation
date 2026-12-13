#include "time_service.h"

#include <esp_sntp.h>
#include <esp_timer.h>
#include <sys/time.h>
#include <time.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "hc_util.h"

TimeService g_time;

namespace {

// A server reporting a date before 2024-01-01 is not a synchronization.
const int64_t kMinPlausibleUtcMs = 1704067200000ll;
const uint32_t kSyncIntervalMs = 300000u;  // well inside the holdover threshold
const int64_t kStepLogMs = 1000;           // log a correction larger than this

int64_t daysFromCivil(int64_t y, unsigned m, unsigned d) {
  y -= m <= 2 ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m > 2 ? m - 3 : m + 9) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int64_t)doe - 719468;
}

}  // namespace

void TimeService::begin() {
  mutex_ = xSemaphoreCreateMutex();
  quality_ = hc::kTimeUnsynced;
  source_kind_ = hc::kTimeSourceNone;
  anchor_utc_ms_ = hc::kNullI64;
  sntp_set_time_sync_notification_cb(&TimeService::syncCallback);
}

void TimeService::syncCallback(struct timeval *tv) {
  // lwIP context: copy and return.
  if (tv == NULL) return;
  g_time.pending_mono_us_ = (uint64_t)esp_timer_get_time();
  g_time.pending_utc_ms_ = (int64_t)tv->tv_sec * 1000ll + (int64_t)(tv->tv_usec / 1000);
  g_time.pending_ = true;
}

void TimeService::configure(const char *ntp_host, const char *tz, uint32_t holdover_ms) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  holdover_ms_ = holdover_ms == 0 ? 900000u : holdover_ms;
  if (strncmp(tz_, tz, sizeof(tz_)) != 0) {
    hc::copyString(tz_, sizeof(tz_), tz);
    setenv("TZ", tz_, 1);
    tzset();
  }
  const bool host_changed = strncmp(host_, ntp_host, sizeof(host_)) != 0;
  if (host_changed) hc::copyString(host_, sizeof(host_), ntp_host);
  if (host_changed || !sntp_running_) {
    if (sntp_running_) {
      esp_sntp_stop();
      sntp_running_ = false;
    }
    if (host_[0] != '\0') {
      // Only the configured LAN endpoint: never a public fallback server.
      esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
      esp_sntp_setservername(0, host_);
      sntp_set_sync_interval(kSyncIntervalMs);
      esp_sntp_init();
      sntp_running_ = true;
    }
  }
  xSemaphoreGive(mutex_);
}

void TimeService::applyPendingSync() {
  const uint64_t mono = pending_mono_us_;
  const int64_t utc = pending_utc_ms_;
  pending_ = false;
  if (utc < kMinPlausibleUtcMs) return;
  int64_t step = 0;
  const bool had_previous = quality_ != hc::kTimeUnsynced;
  if (had_previous) {
    const int64_t predicted = anchor_utc_ms_ + ((int64_t)mono - (int64_t)anchor_mono_us_) / 1000ll;
    step = utc - predicted;
  }
  anchor_mono_us_ = mono;
  anchor_utc_ms_ = utc;
  last_sync_mono_us_ = mono;
  quality_ = hc::kTimeSynced;
  source_kind_ = hc::kTimeSourceNtp;
  ++sync_count_;
  trusted_sync_ = true;
  const int64_t abs_step = step < 0 ? -step : step;
  if (abs_step > kStepLogMs) log_i("time: clock corrected by %lld ms", (long long)step);
}

void TimeService::tick(uint64_t mono_us) {
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return;
  if (pending_) applyPendingSync();
  if (quality_ == hc::kTimeSynced && mono_us - last_sync_mono_us_ >= (uint64_t)holdover_ms_ * 1000ull) {
    quality_ = hc::kTimeHoldover;
  }
  xSemaphoreGive(mutex_);
}

void TimeService::stamp(uint64_t mono_us, hc::RecordTime *out) {
  hc::recordTimeClear(out);
  out->mono_us = mono_us;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return;
  if (quality_ != hc::kTimeUnsynced) {
    out->quality = quality_;
    out->utc_ms = anchor_utc_ms_ + ((int64_t)mono_us - (int64_t)anchor_mono_us_) / 1000ll;
    out->sync_age_ms = mono_us > last_sync_mono_us_ ? (uint32_t)((mono_us - last_sync_mono_us_) / 1000ull) : 0u;
    out->uncertainty_ms = hc::kUnsetU32;
  }
  xSemaphoreGive(mutex_);
}

int64_t TimeService::utcForMono(uint64_t mono_us) {
  hc::RecordTime t;
  stamp(mono_us, &t);
  return t.utc_ms;
}

uint8_t TimeService::quality() {
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return hc::kTimeUnsynced;
  const uint8_t q = quality_;
  xSemaphoreGive(mutex_);
  return q;
}

bool TimeService::calendar(uint64_t mono_us, uint32_t *local_day, uint16_t *local_minute) {
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return false;
  bool ok = quality_ != hc::kTimeUnsynced && tz_[0] != '\0';
  if (ok) {
    const int64_t utc_ms = anchor_utc_ms_ + ((int64_t)mono_us - (int64_t)anchor_mono_us_) / 1000ll;
    time_t secs = (time_t)(utc_ms / 1000ll);
    struct tm tm;
    ok = localtime_r(&secs, &tm) != NULL;
    if (ok) {
      const int64_t day = daysFromCivil(tm.tm_year + 1900, (unsigned)(tm.tm_mon + 1), (unsigned)tm.tm_mday) -
                          daysFromCivil(2000, 1, 1);
      *local_day = day < 0 ? 0u : (uint32_t)day;
      *local_minute = (uint16_t)(tm.tm_hour * 60 + tm.tm_min);
    }
  }
  xSemaphoreGive(mutex_);
  return ok;
}

// The operator's browser as a time source. It is the only way to give a
// calendar to a node that has no Internet and no router, so it must work over
// the access point -- but a clock that is already established is kept unless
// the operator explicitly replaces it.
bool TimeService::setFromOperator(int64_t utc_ms, bool force, uint64_t mono_us) {
  if (utc_ms < kMinPlausibleUtcMs) return false;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(50)) != pdTRUE) return false;
  bool accepted = false;
  if (quality_ == hc::kTimeUnsynced || force) {
    anchor_mono_us_ = mono_us;
    anchor_utc_ms_ = utc_ms;
    last_sync_mono_us_ = mono_us;
    quality_ = hc::kTimeSynced;
    source_kind_ = hc::kTimeSourceOperator;
    ++sync_count_;
    accepted = true;
    trusted_sync_ = true;
  }
  xSemaphoreGive(mutex_);
  if (accepted) log_i("time: set from the operator's browser");
  return accepted;
}

bool TimeService::setFromRtc(int64_t utc_ms, uint64_t mono_us) {
  if (utc_ms < kMinPlausibleUtcMs) return false;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(50)) != pdTRUE) return false;
  bool accepted = false;
  if (quality_ == hc::kTimeUnsynced) {
    anchor_mono_us_ = mono_us;
    anchor_utc_ms_ = utc_ms;
    last_sync_mono_us_ = mono_us;
    // Locally maintained, not synchronized: records say "holdover", and a
    // later NTP answer is still applied as a normal synchronization.
    quality_ = hc::kTimeHoldover;
    source_kind_ = hc::kTimeSourceRtc;
    accepted = true;
  }
  xSemaphoreGive(mutex_);
  if (accepted) log_i("time: set from the DS3231 at boot");
  return accepted;
}

bool TimeService::takeTrustedSync() {
  if (!trusted_sync_) return false;
  trusted_sync_ = false;
  return true;
}

bool TimeService::trustedSource() {
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return false;
  const bool t = quality_ != hc::kTimeUnsynced &&
                 (source_kind_ == hc::kTimeSourceNtp || source_kind_ == hc::kTimeSourceOperator);
  xSemaphoreGive(mutex_);
  return t;
}

bool TimeService::requestNtpSync() {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  const bool have = host_[0] != '\0' && sntp_running_;
  xSemaphoreGive(mutex_);
  if (!have) return false;
  // Polls the configured server again now; the answer arrives through the
  // normal callback and is applied by tick().
  return sntp_restart();
}

uint8_t TimeService::sourceKind() {
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(20)) != pdTRUE) return hc::kTimeSourceNone;
  const uint8_t k = source_kind_;
  xSemaphoreGive(mutex_);
  return k;
}

void TimeService::source(char *out, size_t cap) {
  xSemaphoreTake(mutex_, portMAX_DELAY);
  hc::copyString(out, cap, host_);
  xSemaphoreGive(mutex_);
}

void TimeService::fill(TimeSnap *out, uint64_t mono_us) {
  hc::RecordTime t;
  stamp(mono_us, &t);
  out->quality = t.quality;
  out->utc_ms = t.utc_ms;
  out->sync_age_ms = t.sync_age_ms;
  uint32_t day = 0;
  uint16_t minute = 0;
  out->calendar_valid = calendar(mono_us, &day, &minute);
  out->local_minute = minute;
  out->local_time[0] = '\0';
  if (out->calendar_valid) {
    time_t secs = (time_t)(t.utc_ms / 1000ll);
    struct tm tm;
    if (localtime_r(&secs, &tm) != NULL) strftime(out->local_time, sizeof(out->local_time), "%Y-%m-%d %H:%M", &tm);
  }
  xSemaphoreTake(mutex_, portMAX_DELAY);
  out->sync_count = sync_count_;
  out->source_kind = source_kind_;
  hc::copyString(out->source, sizeof(out->source), host_);
  xSemaphoreGive(mutex_);
}
