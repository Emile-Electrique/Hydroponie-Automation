#include "shared_state.h"

#include <cstring>

StateHub g_state;

const char *wifiStateName(uint8_t s) {
  switch (s) {
  case kWifiNoCredentials: return "no_credentials";
  case kWifiConnecting: return "connecting";
  case kWifiConnected: return "connected";
  case kWifiDisconnected: return "disconnected";
  default: return "off";
  }
}

const char *netPhaseName(uint8_t p) {
  switch (p) {
  case kNetBootAttempt: return "connecting_before_fallback";
  case kNetStation: return "station";
  case kNetFallbackAp: return "fallback_ap";
  case kNetCandidate: return "trying_new_network";
  default: return "unconfigured_ap";
  }
}

const char *candidateStateName(uint8_t s) {
  switch (s) {
  case kCandConnecting: return "connecting";
  case kCandConnected: return "connected";
  case kCandBadAuth: return "password_refused";
  case kCandNotFound: return "network_not_found";
  case kCandNoIp: return "no_address_obtained";
  case kCandTimeout: return "timed_out";
  case kCandUnsupported: return "authentication_not_supported";
  case kCandBusy: return "another_attempt_in_progress";
  case kCandObtainingIp: return "obtaining_address";
  default: return "idle";
  }
}

const char *brokerStateName(uint8_t s) {
  switch (s) {
  case kBrokerLoggingDisabled: return "logging_disabled";
  case kBrokerUnconfigured: return "unconfigured";
  case kBrokerWaitingNetwork: return "waiting_for_network";
  case kBrokerDisconnected: return "disconnected";
  case kBrokerConnecting: return "connecting";
  case kBrokerConnected: return "connected";
  case kBrokerQuiesced: return "quiesced_for_maintenance";
  default: return "unknown";
  }
}

const char *otaStateName(uint8_t s) {
  switch (s) {
  case kOtaReady: return "ready";
  case kOtaQuiescing: return "quiescing";
  case kOtaActive: return "writing";
  case kOtaFailed: return "failed_ready";
  default: return "needs_credential";
  }
}

const char *taskSlotName(uint8_t t) {
  switch (t) {
  case kTaskPhec: return "phec";
  case kTaskControl: return "control";
  case kTaskMqtt: return "mqtt";
  case kTaskAsyncTcp: return "async_tcp";
  case kTaskLoop: return "loop";
  case kTaskPeriph: return "periph";
  default: return "unknown";
  }
}

void StateHub::begin() {
  memset(&s_, 0, sizeof(s_));
  s_.act.active_pump = 0xFF;
  s_.time.utc_ms = hc::kNullI64;
  s_.net.collector_age_ms = hc::kUnsetU32;
  s_.ctl.mode_persisted = true;
  s_.phec.ph_control = hc::kUnsetI32;
  s_.phec.ec_control_uscm = hc::kUnsetI32;
  for (int i = 0; i < 5; ++i) {
    s_.phec.value[i] = hc::kUnsetI32;
    s_.phec.decoded[i] = hc::kUnsetI32;
    s_.phec.quality[i] = hc::kQualNotAcquired;
  }
  hc::inventoryInit(&s_.ctl.inventory);
  hc::inventoryLiveClear(&s_.ctl.inventory_live);
  mutex_ = xSemaphoreCreateMutex();
}

bool StateHub::lock(uint32_t timeout_ms) {
  return mutex_ != NULL && xSemaphoreTake(mutex_, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

void StateHub::unlock() {
  if (mutex_ != NULL) xSemaphoreGive(mutex_);
}

bool StateHub::snapshot(SharedState *out, uint32_t timeout_ms) {
  if (!lock(timeout_ms)) return false;
  memcpy(out, &s_, sizeof(s_));
  unlock();
  return true;
}
