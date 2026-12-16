// app_config.h -- build-wide constants: versions, identity prefixes, task
// layout and local service parameters.

#pragma once

#include <Arduino.h>

#include <cstdint>

#ifndef HYDRO_FIRMWARE_VERSION
#define HYDRO_FIRMWARE_VERSION "0.0.0-dev"
#endif
#ifndef HYDRO_BUILD_ID
#define HYDRO_BUILD_ID "unstamped"
#endif
#ifndef HYDRO_BUILD_ENV
#define HYDRO_BUILD_ENV "unknown"
#endif

namespace app {

#ifdef HYDRO_SIMULATION
// Outputs are held OFF and never driven ON; a plant model answers in place of
// the PHEC instrument;
// the identity is sim-<mac> so simulated records can never be mistaken for
// observations of an enrolled node.
constexpr bool kSimulation = true;
constexpr const char *kNodeIdPrefix = "sim-";
#else
constexpr bool kSimulation = false;
constexpr const char *kNodeIdPrefix = "lt-";
#endif

#ifdef HYDRO_LEGACY_HOSTNAME
constexpr const char *kLegacyHostname = HYDRO_LEGACY_HOSTNAME;
#else
constexpr const char *kLegacyHostname = "";
#endif

constexpr const char *kFirmwareVersion = HYDRO_FIRMWARE_VERSION;
constexpr const char *kBuildId = HYDRO_BUILD_ID;
constexpr const char *kBuildEnv = HYDRO_BUILD_ENV;
constexpr const char *kHardwareProfile = "esp32dev-hydro-node-v3-phec-rs485-autodir-tx23-rx18";
constexpr const char *kPartitionLayout = "hydro_4mb_v1";
constexpr const char *kTopicNamespace = "localt/v1/nodes";
// The page and the firmware share one schema of /api/status and /api/config.
// The page carries the same number (web/app.js UI_CONTRACT): an old page kept
// by a browser cache sees a different one and asks to be reloaded instead of
// silently misreading a newer document.
constexpr uint32_t kUiContract = 11;

// ---------------------------------------------------------------------------
//  Execution contexts
// ---------------------------------------------------------------------------
// Core 1: PHEC bus worker (5) > control (4, also owns the output arbiter's
//         periodic work) > Arduino loop (1: Wi-Fi supervision, OTA, console,
//         WebSocket).
// Core 0: Wi-Fi/lwIP, AsyncTCP (3, see platformio.ini) and MQTT (2), the MQTT
//         task being created only once PC logging is enabled.
// esp_timer task: the finite-dose deadline callback (switches the pump OFF).
constexpr uint32_t kPhecStack = 5120;
constexpr UBaseType_t kPhecPrio = 5;
constexpr uint32_t kControlStack = 8192;
constexpr UBaseType_t kControlPrio = 4;
constexpr uint32_t kMqttStack = 8192;
constexpr UBaseType_t kMqttPrio = 2;

constexpr uint32_t kControlQueueDepth = 8;
constexpr uint32_t kLiveEventQueueDepth = 8;  // events waiting for the MQTT task, dropped when full

// ---------------------------------------------------------------------------
//  Local services
// ---------------------------------------------------------------------------
constexpr uint16_t kHttpPort = 80;
constexpr uint16_t kOtaPort = 3232;

// ---------------------------------------------------------------------------
//  Local operator web authentication (temporary mode switch)
// ---------------------------------------------------------------------------
// HYDRO_WEB_AUTH=1 restores the local operator password on the web interface
// and its operational APIs. It defaults to 0 for the requested build: the page
// opens directly and EVERY CLIENT THAT CAN REACH THE NODE CAN OPERATE IT.
// Wi-Fi, MQTT and OTA credentials and the stored operator password hash are
// untouched by this switch -- nothing is erased, and rebuilding with
// -D HYDRO_WEB_AUTH=1 restores the previous behaviour with the stored
// password. Same-origin checks, request/boot ids, revision and generation
// checks, validation and every control interlock stay active in both modes.
#ifndef HYDRO_WEB_AUTH
#define HYDRO_WEB_AUTH 0
#endif
constexpr bool kWebAuthEnabled = HYDRO_WEB_AUTH != 0;
constexpr const char *kWebAuthMode = kWebAuthEnabled ? "operator_password" : "disabled_temporarily";

// ---------------------------------------------------------------------------
//  Live publication cadence (browser snapshots)
// ---------------------------------------------------------------------------
// The effective cadence is timing.live_period_ms clamped to the configuration
// validator's bounds. It drives the WebSocket push, the HTTP fallback polling
// and the browser's freshness watchdog: the node publishes it in the live
// document ("live":{"period_ms":...}) so the page holds no contradictory
// constant of its own.
constexpr uint32_t kLivePeriodMinMs = 1000;
constexpr uint32_t kLivePeriodMaxMs = 10000;
constexpr uint32_t kLivePeriodDefaultMs = 2000;
inline uint32_t livePeriodMs(uint32_t configured) {
  if (configured < kLivePeriodMinMs) return kLivePeriodMinMs;
  if (configured > kLivePeriodMaxMs) return kLivePeriodMaxMs;
  return configured;
}

constexpr size_t kMaxRequestBody = 4096;
constexpr uint32_t kRequestWaitMs = 400;  // then 202 + polling by request_id
// One render buffer shared by HTTP responses and WebSocket pushes (a typical
// live document is well under half of it; the bound covers every inhibition,
// alarm and uncertain action at once).
constexpr size_t kRenderBufBytes = 16384;

// ---------------------------------------------------------------------------
//  Live-only PC logging
// ---------------------------------------------------------------------------
// A sample not handed to the broker within this delay of its creation is
// discarded (never re-stamped as fresh).
constexpr uint32_t kSampleMaxPublishDelayMs = 2000;
constexpr uint32_t kHealthMinGapMs = 5000;

// Rollback confirmation: the new image must run this long with its local
// services healthy before it is marked valid.
constexpr uint32_t kRollbackConfirmMs = 60000;

}  // namespace app
