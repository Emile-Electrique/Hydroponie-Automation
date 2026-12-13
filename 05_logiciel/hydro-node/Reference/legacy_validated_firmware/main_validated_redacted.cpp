// main_validated_redacted.cpp -- the previously validated hydroponics firmware
// (src/main.cpp as found on 2026-09-12, image backed up as
// firmware_built_2026-06-13.bin), preserved as the hardware/behaviour reference.
//
// REDACTED: the Wi-Fi SSID, Wi-Fi password and OTA password constants were
// replaced by placeholders. Everything else is byte-for-byte the original.
// This file is reference material only and is not compiled.

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <ESPmDNS.h>
#include <ArduinoOTA.h>
#include <time.h>

// ============================================================
// WIFI / NETWORK CONFIG
// ============================================================

const char* WIFI_SSID     = "REDACTED";  // redacted (site-specific)
const char* WIFI_PASSWORD = "REDACTED";  // redacted (credential)

// Stable local name:
// http://hydro-node.local
const char* HOSTNAME = "hydro-node";

// OTA upload password
const char* OTA_PASSWORD = "REDACTED";  // redacted (credential)

// Montreal / Eastern timezone
const char* TZ_INFO = "EST5EDT,M3.2.0/2,M11.1.0/2";

// ------------------------------------------------------------
// Static IP option
// ------------------------------------------------------------

constexpr bool USE_STATIC_IP = false;

IPAddress STATIC_IP(192, 168, 1, 60);
IPAddress GATEWAY_IP(192, 168, 1, 1);
IPAddress SUBNET_MASK(255, 255, 255, 0);
IPAddress DNS_1(8, 8, 8, 8);
IPAddress DNS_2(1, 1, 1, 1);

// ============================================================
// OUTPUT POLARITY
// ============================================================

// true  = HIGH turns relay/driver ON
// false = LOW turns relay/driver ON
constexpr bool OUTPUT_ACTIVE_HIGH = true;

// ============================================================
// PINOUT
// ============================================================

constexpr uint8_t DOSING_PUMP_PINS[4] = {
  4,   // P1 -> D4
  2,   // P2 -> D2
  15,  // P3 -> D15
  16   // P4 -> D16
};

constexpr uint8_t CIRCULATION_PUMP_PIN = 25;
constexpr uint8_t LIGHT_RELAY_1_PIN    = 26;
constexpr uint8_t LIGHT_RELAY_2_PIN    = 27;

constexpr uint8_t PH_SENSOR_PIN = 34;
constexpr uint8_t EC_SENSOR_PIN = 32;

// ============================================================
// DOSING CONFIG
// ============================================================

constexpr float INITIAL_CONTAINER_VOLUME_L = 10.0f;

// Assumed flow rate for now.
// 0.04 L/s = 40 mL/s.
// Replace this with measured pump flow rates later.
constexpr float DOSING_FLOW_RATE_LPS[4] = {
  0.04f,
  0.04f,
  0.04f,
  0.04f
};

// Safety clamp for timed dosing.
// During first testing, keep this conservative.
constexpr float MAX_TIMED_DOSE_SECONDS = 300.0f;

// ============================================================
// ADC FILTER CONFIG
// ============================================================

constexpr uint8_t ADC_SAMPLE_COUNT = 64;
constexpr uint8_t ADC_TRIM_COUNT = 8;

// ============================================================
// GLOBAL OBJECTS
// ============================================================

WebServer server(80);
Preferences prefs;

// ============================================================
// STORED CONTROL MODES
// ============================================================
//
// Valid values:
//   "scheduled"
//   "always_on"
//   "always_off"
//

String circulation_mode = "scheduled";
String light1_mode = "scheduled";
String light2_mode = "scheduled";

// ============================================================
// STORED SCHEDULES
// ============================================================

String circulation_on  = "06:00";
String circulation_off = "22:00";

String light1_on  = "07:00";
String light1_off = "21:00";

String light2_on  = "08:00";
String light2_off = "20:00";

// ============================================================
// DOSING PUMP STATE
// ============================================================
//
// manualHoldState:
//   controlled by /api/dosing/hold
//
// timedDoseState:
//   controlled by /api/dosing/timed
//
// outputState:
//   actual final output state
//
// elapsedOnMs:
//   accumulated time that the pump output pin has been ON
//

bool dosingManualHoldState[4] = {false, false, false, false};
bool dosingTimedDoseState[4]  = {false, false, false, false};
bool dosingOutputState[4]     = {false, false, false, false};

uint32_t dosingTimedEndMs[4] = {0, 0, 0, 0};
uint64_t dosingElapsedOnMs[4] = {0, 0, 0, 0};

float dosingRemainingVolumeL[4] = {
  INITIAL_CONTAINER_VOLUME_L,
  INITIAL_CONTAINER_VOLUME_L,
  INITIAL_CONTAINER_VOLUME_L,
  INITIAL_CONTAINER_VOLUME_L
};

uint32_t lastDosingLogicMs = 0;

// ============================================================
// ADC READING STRUCT
// ============================================================

struct FilteredAdcReading {
  uint16_t raw;
  uint32_t millivolts;
};

// ============================================================
// LOW-LEVEL OUTPUT HELPERS
// ============================================================

void writeControlledOutput(uint8_t pin, bool enabled) {
  if (OUTPUT_ACTIVE_HIGH) {
    digitalWrite(pin, enabled ? HIGH : LOW);
  } else {
    digitalWrite(pin, enabled ? LOW : HIGH);
  }
}

void applyDosingOutputs() {
  for (uint8_t i = 0; i < 4; i++) {
    writeControlledOutput(DOSING_PUMP_PINS[i], dosingOutputState[i]);
  }
}

void turnAllDosingPumpsOff() {
  for (uint8_t i = 0; i < 4; i++) {
    dosingManualHoldState[i] = false;
    dosingTimedDoseState[i] = false;
    dosingOutputState[i] = false;
    dosingTimedEndMs[i] = 0;
  }

  applyDosingOutputs();
}

// ============================================================
// GENERAL HELPERS
// ============================================================

float clampFloat(float v, float lo, float hi) {
  if (v < lo) return lo;
  if (v > hi) return hi;
  return v;
}

bool isValidPumpNumber(int pumpNumber) {
  return pumpNumber >= 1 && pumpNumber <= 4;
}

int pumpNumberToIndex(int pumpNumber) {
  return pumpNumber - 1;
}

// ============================================================
// DOSING LOGIC
// ============================================================

void refreshDosingOutputStates() {
  for (uint8_t i = 0; i < 4; i++) {
    bool requestedOn = dosingManualHoldState[i] || dosingTimedDoseState[i];

    if (dosingRemainingVolumeL[i] <= 0.0f) {
      dosingRemainingVolumeL[i] = 0.0f;
      dosingManualHoldState[i] = false;
      dosingTimedDoseState[i] = false;
      dosingTimedEndMs[i] = 0;
      requestedOn = false;
    }

    dosingOutputState[i] = requestedOn;
  }

  applyDosingOutputs();
}

void updateDosingLogic() {
  uint32_t now = millis();

  if (lastDosingLogicMs == 0) {
    lastDosingLogicMs = now;
    refreshDosingOutputStates();
    return;
  }

  uint32_t dtMs = now - lastDosingLogicMs;
  lastDosingLogicMs = now;

  float dtSec = dtMs / 1000.0f;

  // First, account for elapsed ON time during the previous interval.
  for (uint8_t i = 0; i < 4; i++) {
    if (dosingOutputState[i]) {
      dosingElapsedOnMs[i] += dtMs;

      dosingRemainingVolumeL[i] -= dtSec * DOSING_FLOW_RATE_LPS[i];

      if (dosingRemainingVolumeL[i] <= 0.0f) {
        dosingRemainingVolumeL[i] = 0.0f;
        dosingManualHoldState[i] = false;
        dosingTimedDoseState[i] = false;
        dosingTimedEndMs[i] = 0;
      }
    }
  }

  // Then expire timed doses.
  for (uint8_t i = 0; i < 4; i++) {
    if (dosingTimedDoseState[i]) {
      if ((int32_t)(now - dosingTimedEndMs[i]) >= 0) {
        dosingTimedDoseState[i] = false;
        dosingTimedEndMs[i] = 0;
      }
    }
  }

  refreshDosingOutputStates();
}

void startTimedDosingPump(int pumpIndex, float seconds) {
  if (pumpIndex < 0 || pumpIndex >= 4) return;

  updateDosingLogic();

  seconds = clampFloat(seconds, 0.0f, MAX_TIMED_DOSE_SECONDS);

  if (seconds <= 0.0f || dosingRemainingVolumeL[pumpIndex] <= 0.0f) {
    dosingTimedDoseState[pumpIndex] = false;
    dosingTimedEndMs[pumpIndex] = 0;
    refreshDosingOutputStates();
    return;
  }

  uint32_t durationMs = (uint32_t)((seconds * 1000.0f) + 0.5f);

  dosingTimedDoseState[pumpIndex] = true;
  dosingTimedEndMs[pumpIndex] = millis() + durationMs;

  refreshDosingOutputStates();
}

void setDosingPumpHold(int pumpIndex, bool state) {
  if (pumpIndex < 0 || pumpIndex >= 4) return;

  updateDosingLogic();

  dosingManualHoldState[pumpIndex] =
    state && dosingRemainingVolumeL[pumpIndex] > 0.0f;

  refreshDosingOutputStates();
}

void resetDosingElapsedTime(int pumpIndex) {
  if (pumpIndex < 0 || pumpIndex >= 4) return;

  updateDosingLogic();

  // Reset cumulative elapsed ON time for this pump.
  // If the pump is currently ON, accumulation restarts from this moment.
  dosingElapsedOnMs[pumpIndex] = 0;
}

void resetAllDosingElapsedTimes() {
  updateDosingLogic();

  for (uint8_t i = 0; i < 4; i++) {
    dosingElapsedOnMs[i] = 0;
  }
}

float getTimedRemainingSeconds(uint8_t pumpIndex) {
  if (pumpIndex >= 4) return 0.0f;
  if (!dosingTimedDoseState[pumpIndex]) return 0.0f;

  uint32_t now = millis();
  int32_t diff = (int32_t)(dosingTimedEndMs[pumpIndex] - now);

  if (diff <= 0) return 0.0f;

  return diff / 1000.0f;
}

// ============================================================
// TIME HELPERS
// ============================================================

bool isValidTimeString(const String& t) {
  if (t.length() != 5) return false;
  if (t.charAt(2) != ':') return false;

  char h1 = t.charAt(0);
  char h2 = t.charAt(1);
  char m1 = t.charAt(3);
  char m2 = t.charAt(4);

  if (!isDigit(h1) || !isDigit(h2) || !isDigit(m1) || !isDigit(m2)) {
    return false;
  }

  int hour = t.substring(0, 2).toInt();
  int minute = t.substring(3, 5).toInt();

  return hour >= 0 && hour <= 23 && minute >= 0 && minute <= 59;
}

int timeStringToMinutes(const String& t) {
  int hour = t.substring(0, 2).toInt();
  int minute = t.substring(3, 5).toInt();
  return hour * 60 + minute;
}

bool getCurrentMinutes(int& minutesNow, String& formattedTime) {
  struct tm timeinfo;

  if (!getLocalTime(&timeinfo)) {
    return false;
  }

  minutesNow = timeinfo.tm_hour * 60 + timeinfo.tm_min;

  char buffer[6];
  snprintf(
    buffer,
    sizeof(buffer),
    "%02d:%02d",
    timeinfo.tm_hour,
    timeinfo.tm_min
  );

  formattedTime = String(buffer);
  return true;
}

// Works for:
// 06:00 -> 22:00
// 22:00 -> 06:00
bool scheduleIsActive(
  const String& onTime,
  const String& offTime,
  int nowMinutes
) {
  int onMinutes = timeStringToMinutes(onTime);
  int offMinutes = timeStringToMinutes(offTime);

  if (onMinutes == offMinutes) {
    return false;
  }

  if (onMinutes < offMinutes) {
    return nowMinutes >= onMinutes && nowMinutes < offMinutes;
  } else {
    return nowMinutes >= onMinutes || nowMinutes < offMinutes;
  }
}

// ============================================================
// MODE HELPERS
// ============================================================

bool isValidMode(const String& mode) {
  return (
    mode == "scheduled" ||
    mode == "always_on" ||
    mode == "always_off"
  );
}

bool getControlledState(
  const String& mode,
  const String& onTime,
  const String& offTime,
  int nowMinutes
) {
  if (mode == "always_on") {
    return true;
  }

  if (mode == "always_off") {
    return false;
  }

  return scheduleIsActive(onTime, offTime, nowMinutes);
}

// ============================================================
// SCHEDULED OUTPUT CONTROL
// ============================================================

void updateControlledOutputs() {
  int nowMinutes;
  String currentTime;

  if (!getCurrentMinutes(nowMinutes, currentTime)) {
    // Fail-safe until valid network time is acquired
    writeControlledOutput(CIRCULATION_PUMP_PIN, false);
    writeControlledOutput(LIGHT_RELAY_1_PIN, false);
    writeControlledOutput(LIGHT_RELAY_2_PIN, false);
    return;
  }

  bool circulationState = getControlledState(
    circulation_mode,
    circulation_on,
    circulation_off,
    nowMinutes
  );

  bool light1State = getControlledState(
    light1_mode,
    light1_on,
    light1_off,
    nowMinutes
  );

  bool light2State = getControlledState(
    light2_mode,
    light2_on,
    light2_off,
    nowMinutes
  );

  writeControlledOutput(CIRCULATION_PUMP_PIN, circulationState);
  writeControlledOutput(LIGHT_RELAY_1_PIN, light1State);
  writeControlledOutput(LIGHT_RELAY_2_PIN, light2State);
}

// ============================================================
// ADC SORTING HELPERS
// ============================================================

void sortUint16Array(uint16_t* arr, size_t count) {
  for (size_t i = 0; i < count - 1; i++) {
    for (size_t j = 0; j < count - i - 1; j++) {
      if (arr[j] > arr[j + 1]) {
        uint16_t temp = arr[j];
        arr[j] = arr[j + 1];
        arr[j + 1] = temp;
      }
    }
  }
}

void sortUint32Array(uint32_t* arr, size_t count) {
  for (size_t i = 0; i < count - 1; i++) {
    for (size_t j = 0; j < count - i - 1; j++) {
      if (arr[j] > arr[j + 1]) {
        uint32_t temp = arr[j];
        arr[j] = arr[j + 1];
        arr[j + 1] = temp;
      }
    }
  }
}

// ============================================================
// FILTERED ADC ACQUISITION
// ============================================================

FilteredAdcReading readFilteredAdc(uint8_t pin) {
  uint16_t rawSamples[ADC_SAMPLE_COUNT];
  uint32_t mvSamples[ADC_SAMPLE_COUNT];

  for (uint8_t i = 0; i < ADC_SAMPLE_COUNT; i++) {
    rawSamples[i] = analogRead(pin);
    mvSamples[i] = analogReadMilliVolts(pin);

    delayMicroseconds(200);
  }

  sortUint16Array(rawSamples, ADC_SAMPLE_COUNT);
  sortUint32Array(mvSamples, ADC_SAMPLE_COUNT);

  uint32_t rawSum = 0;
  uint32_t mvSum = 0;

  for (
    uint8_t i = ADC_TRIM_COUNT;
    i < ADC_SAMPLE_COUNT - ADC_TRIM_COUNT;
    i++
  ) {
    rawSum += rawSamples[i];
    mvSum += mvSamples[i];
  }

  constexpr uint8_t KEPT_SAMPLE_COUNT =
    ADC_SAMPLE_COUNT - (2 * ADC_TRIM_COUNT);

  FilteredAdcReading reading;
  reading.raw = rawSum / KEPT_SAMPLE_COUNT;
  reading.millivolts = mvSum / KEPT_SAMPLE_COUNT;

  return reading;
}

// ============================================================
// FLASH STORAGE
// ============================================================

void loadConfigFromFlash() {
  prefs.begin("hydroConfig", true);

  circulation_mode = prefs.getString("circ_mode", "scheduled");
  light1_mode = prefs.getString("light1_mode", "scheduled");
  light2_mode = prefs.getString("light2_mode", "scheduled");

  circulation_on  = prefs.getString("circ_on", "06:00");
  circulation_off = prefs.getString("circ_off", "22:00");

  light1_on  = prefs.getString("light1_on", "07:00");
  light1_off = prefs.getString("light1_off", "21:00");

  light2_on  = prefs.getString("light2_on", "08:00");
  light2_off = prefs.getString("light2_off", "20:00");

  prefs.end();

  if (!isValidMode(circulation_mode)) circulation_mode = "scheduled";
  if (!isValidMode(light1_mode)) light1_mode = "scheduled";
  if (!isValidMode(light2_mode)) light2_mode = "scheduled";

  if (!isValidTimeString(circulation_on)) circulation_on = "06:00";
  if (!isValidTimeString(circulation_off)) circulation_off = "22:00";

  if (!isValidTimeString(light1_on)) light1_on = "07:00";
  if (!isValidTimeString(light1_off)) light1_off = "21:00";

  if (!isValidTimeString(light2_on)) light2_on = "08:00";
  if (!isValidTimeString(light2_off)) light2_off = "20:00";
}

void saveConfigToFlash() {
  prefs.begin("hydroConfig", false);

  prefs.putString("circ_mode", circulation_mode);
  prefs.putString("light1_mode", light1_mode);
  prefs.putString("light2_mode", light2_mode);

  prefs.putString("circ_on", circulation_on);
  prefs.putString("circ_off", circulation_off);

  prefs.putString("light1_on", light1_on);
  prefs.putString("light1_off", light1_off);

  prefs.putString("light2_on", light2_on);
  prefs.putString("light2_off", light2_off);

  prefs.end();
}

// ============================================================
// HTTP HELPERS
// ============================================================

void addCorsHeaders() {
  server.sendHeader("Access-Control-Allow-Origin", "*");
  server.sendHeader("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
  server.sendHeader("Access-Control-Allow-Headers", "Content-Type");
}

void handleOptions() {
  addCorsHeaders();
  server.send(204);
}

bool parseJsonBody(JsonDocument& doc) {
  if (!server.hasArg("plain")) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"Missing JSON body\"}");
    return false;
  }

  String body = server.arg("plain");
  DeserializationError error = deserializeJson(doc, body);

  if (error) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
    return false;
  }

  return true;
}

void sendJsonDocument(JsonDocument& doc, int code = 200) {
  String response;
  serializeJson(doc, response);

  addCorsHeaders();
  server.send(code, "application/json", response);
}

// ============================================================
// JSON STATUS BUILDERS
// ============================================================

void addDosingStatusToJson(JsonDocument& doc) {
  updateDosingLogic();

  JsonArray pumps = doc["dosing_pumps"].to<JsonArray>();

  for (uint8_t i = 0; i < 4; i++) {
    JsonObject p = pumps.add<JsonObject>();

    p["pump"] = i + 1;
    p["pin"] = DOSING_PUMP_PINS[i];

    p["output_state"] = dosingOutputState[i];
    p["manual_hold_state"] = dosingManualHoldState[i];
    p["timed_dose_state"] = dosingTimedDoseState[i];

    p["timed_remaining_s"] = getTimedRemainingSeconds(i);

    p["elapsed_on_s"] = dosingElapsedOnMs[i] / 1000.0;
    p["elapsed_on_ms"] = dosingElapsedOnMs[i];

    p["remaining_volume_l"] = dosingRemainingVolumeL[i];
    p["flow_rate_lps"] = DOSING_FLOW_RATE_LPS[i];
  }

  doc["initial_container_volume_l"] = INITIAL_CONTAINER_VOLUME_L;
  doc["max_timed_dose_s"] = MAX_TIMED_DOSE_SECONDS;
}

// ============================================================
// GET /
// ============================================================

void handleRoot() {
  String message =
    "Hydroponics ESP32 node running.\n\n"
    "GET  /api/status\n"
    "GET  /api/sensors\n"
    "GET  /api/schedule\n"
    "POST /api/schedule\n"
    "GET  /api/dosing\n"
    "POST /api/dosing/timed\n"
    "POST /api/dosing/hold\n"
    "POST /api/dosing/reset_elapsed\n"
    "POST /api/dosing/reset_all_elapsed\n\n"
    "Hostname: hydro-node.local\n"
    "OTA enabled.\n";

  server.send(200, "text/plain", message);
}

// ============================================================
// GET /api/sensors
// ============================================================

void handleGetSensors() {
  FilteredAdcReading ph = readFilteredAdc(PH_SENSOR_PIN);
  FilteredAdcReading ec = readFilteredAdc(EC_SENSOR_PIN);

  JsonDocument doc;

  doc["ph_adc_raw"] = ph.raw;
  doc["ph_mv"] = ph.millivolts;

  doc["ec_adc_raw"] = ec.raw;
  doc["ec_mv"] = ec.millivolts;

  doc["sample_count"] = ADC_SAMPLE_COUNT;
  doc["trimmed_each_side"] = ADC_TRIM_COUNT;

  sendJsonDocument(doc);
}

// ============================================================
// GET /api/dosing
// ============================================================

void handleGetDosing() {
  JsonDocument doc;
  addDosingStatusToJson(doc);
  sendJsonDocument(doc);
}

// ============================================================
// POST /api/dosing/timed
// ============================================================
//
// Expected JSON:
//
// {
//   "pump": 1,
//   "seconds": 3.00
// }
//

void handlePostDosingTimed() {
  JsonDocument doc;

  if (!parseJsonBody(doc)) {
    return;
  }

  int pumpNumber = doc["pump"] | 0;
  float seconds = doc["seconds"] | -1.0f;

  if (!isValidPumpNumber(pumpNumber)) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"pump must be 1, 2, 3, or 4\"}");
    return;
  }

  if (seconds < 0.0f || seconds > MAX_TIMED_DOSE_SECONDS) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"seconds must be between 0.0 and max_timed_dose_s\"}");
    return;
  }

  int pumpIndex = pumpNumberToIndex(pumpNumber);

  startTimedDosingPump(pumpIndex, seconds);

  JsonDocument responseDoc;
  responseDoc["message"] = "Timed dosing started";
  responseDoc["pump"] = pumpNumber;
  responseDoc["seconds"] = seconds;

  addDosingStatusToJson(responseDoc);
  sendJsonDocument(responseDoc);
}

// ============================================================
// POST /api/dosing/hold
// ============================================================
//
// Expected JSON:
//
// {
//   "pump": 1,
//   "state": true
// }
//

void handlePostDosingHold() {
  JsonDocument doc;

  if (!parseJsonBody(doc)) {
    return;
  }

  int pumpNumber = doc["pump"] | 0;
  bool state = doc["state"] | false;

  if (!isValidPumpNumber(pumpNumber)) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"pump must be 1, 2, 3, or 4\"}");
    return;
  }

  int pumpIndex = pumpNumberToIndex(pumpNumber);

  setDosingPumpHold(pumpIndex, state);

  JsonDocument responseDoc;
  responseDoc["message"] = "Pump hold state updated";
  responseDoc["pump"] = pumpNumber;
  responseDoc["state"] = state;

  addDosingStatusToJson(responseDoc);
  sendJsonDocument(responseDoc);
}

// ============================================================
// POST /api/dosing/reset_elapsed
// ============================================================
//
// Expected JSON:
//
// {
//   "pump": 1
// }
//

void handlePostDosingResetElapsed() {
  JsonDocument doc;

  if (!parseJsonBody(doc)) {
    return;
  }

  int pumpNumber = doc["pump"] | 0;

  if (!isValidPumpNumber(pumpNumber)) {
    addCorsHeaders();
    server.send(400, "application/json", "{\"error\":\"pump must be 1, 2, 3, or 4\"}");
    return;
  }

  int pumpIndex = pumpNumberToIndex(pumpNumber);

  resetDosingElapsedTime(pumpIndex);

  JsonDocument responseDoc;
  responseDoc["message"] = "Pump elapsed ON time reset";
  responseDoc["pump"] = pumpNumber;

  addDosingStatusToJson(responseDoc);
  sendJsonDocument(responseDoc);
}

// ============================================================
// POST /api/dosing/reset_all_elapsed
// ============================================================

void handlePostDosingResetAllElapsed() {
  resetAllDosingElapsedTimes();

  JsonDocument responseDoc;
  responseDoc["message"] = "All pump elapsed ON times reset";

  addDosingStatusToJson(responseDoc);
  sendJsonDocument(responseDoc);
}

// ============================================================
// GET /api/schedule
// ============================================================

void handleGetSchedule() {
  JsonDocument doc;

  doc["circulation_mode"] = circulation_mode;
  doc["circulation_on"] = circulation_on;
  doc["circulation_off"] = circulation_off;

  doc["light1_mode"] = light1_mode;
  doc["light1_on"] = light1_on;
  doc["light1_off"] = light1_off;

  doc["light2_mode"] = light2_mode;
  doc["light2_on"] = light2_on;
  doc["light2_off"] = light2_off;

  int nowMinutes;
  String currentTime;
  bool timeValid = getCurrentMinutes(nowMinutes, currentTime);

  doc["time_valid"] = timeValid;
  doc["current_time"] = timeValid ? currentTime : "";

  if (timeValid) {
    doc["circulation_state"] = getControlledState(
      circulation_mode,
      circulation_on,
      circulation_off,
      nowMinutes
    );

    doc["light1_state"] = getControlledState(
      light1_mode,
      light1_on,
      light1_off,
      nowMinutes
    );

    doc["light2_state"] = getControlledState(
      light2_mode,
      light2_on,
      light2_off,
      nowMinutes
    );
  } else {
    doc["circulation_state"] = false;
    doc["light1_state"] = false;
    doc["light2_state"] = false;
  }

  sendJsonDocument(doc);
}

// ============================================================
// GET /api/status
// ============================================================

void handleGetStatus() {
  FilteredAdcReading ph = readFilteredAdc(PH_SENSOR_PIN);
  FilteredAdcReading ec = readFilteredAdc(EC_SENSOR_PIN);

  JsonDocument doc;

  doc["hostname"] = HOSTNAME;
  doc["ip_address"] = WiFi.localIP().toString();
  doc["wifi_rssi_dbm"] = WiFi.RSSI();

  int nowMinutes;
  String currentTime;
  bool timeValid = getCurrentMinutes(nowMinutes, currentTime);

  doc["time_valid"] = timeValid;
  doc["current_time"] = timeValid ? currentTime : "";

  doc["circulation_mode"] = circulation_mode;
  doc["circulation_on"] = circulation_on;
  doc["circulation_off"] = circulation_off;

  doc["light1_mode"] = light1_mode;
  doc["light1_on"] = light1_on;
  doc["light1_off"] = light1_off;

  doc["light2_mode"] = light2_mode;
  doc["light2_on"] = light2_on;
  doc["light2_off"] = light2_off;

  if (timeValid) {
    doc["circulation_state"] = getControlledState(
      circulation_mode,
      circulation_on,
      circulation_off,
      nowMinutes
    );

    doc["light1_state"] = getControlledState(
      light1_mode,
      light1_on,
      light1_off,
      nowMinutes
    );

    doc["light2_state"] = getControlledState(
      light2_mode,
      light2_on,
      light2_off,
      nowMinutes
    );
  } else {
    doc["circulation_state"] = false;
    doc["light1_state"] = false;
    doc["light2_state"] = false;
  }

  doc["ph_adc_raw"] = ph.raw;
  doc["ph_mv"] = ph.millivolts;

  doc["ec_adc_raw"] = ec.raw;
  doc["ec_mv"] = ec.millivolts;

  doc["sample_count"] = ADC_SAMPLE_COUNT;
  doc["trimmed_each_side"] = ADC_TRIM_COUNT;

  addDosingStatusToJson(doc);

  sendJsonDocument(doc);
}

// ============================================================
// POST /api/schedule
// ============================================================

void handlePostSchedule() {
  JsonDocument doc;

  if (!parseJsonBody(doc)) {
    return;
  }

  String new_circulation_mode = doc["circulation_mode"] | "";
  String new_light1_mode = doc["light1_mode"] | "";
  String new_light2_mode = doc["light2_mode"] | "";

  String new_circulation_on  = doc["circulation_on"] | "";
  String new_circulation_off = doc["circulation_off"] | "";

  String new_light1_on  = doc["light1_on"] | "";
  String new_light1_off = doc["light1_off"] | "";

  String new_light2_on  = doc["light2_on"] | "";
  String new_light2_off = doc["light2_off"] | "";

  if (
    !isValidMode(new_circulation_mode) ||
    !isValidMode(new_light1_mode) ||
    !isValidMode(new_light2_mode)
  ) {
    addCorsHeaders();
    server.send(
      400,
      "application/json",
      "{\"error\":\"Modes must be scheduled, always_on, or always_off\"}"
    );
    return;
  }

  if (
    !isValidTimeString(new_circulation_on) ||
    !isValidTimeString(new_circulation_off) ||
    !isValidTimeString(new_light1_on) ||
    !isValidTimeString(new_light1_off) ||
    !isValidTimeString(new_light2_on) ||
    !isValidTimeString(new_light2_off)
  ) {
    addCorsHeaders();
    server.send(
      400,
      "application/json",
      "{\"error\":\"All times must use HH:MM format, for example 06:30\"}"
    );
    return;
  }

  circulation_mode = new_circulation_mode;
  light1_mode = new_light1_mode;
  light2_mode = new_light2_mode;

  circulation_on = new_circulation_on;
  circulation_off = new_circulation_off;

  light1_on = new_light1_on;
  light1_off = new_light1_off;

  light2_on = new_light2_on;
  light2_off = new_light2_off;

  saveConfigToFlash();
  updateControlledOutputs();

  JsonDocument responseDoc;

  responseDoc["message"] = "Schedule updated";

  responseDoc["circulation_mode"] = circulation_mode;
  responseDoc["circulation_on"] = circulation_on;
  responseDoc["circulation_off"] = circulation_off;

  responseDoc["light1_mode"] = light1_mode;
  responseDoc["light1_on"] = light1_on;
  responseDoc["light1_off"] = light1_off;

  responseDoc["light2_mode"] = light2_mode;
  responseDoc["light2_on"] = light2_on;
  responseDoc["light2_off"] = light2_off;

  sendJsonDocument(responseDoc);
}

// ============================================================
// WIFI
// ============================================================

void connectToWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.setHostname(HOSTNAME);

  if (USE_STATIC_IP) {
    bool staticIpOk = WiFi.config(
      STATIC_IP,
      GATEWAY_IP,
      SUBNET_MASK,
      DNS_1,
      DNS_2
    );

    if (staticIpOk) {
      Serial.println("Static IP configuration accepted.");
    } else {
      Serial.println("Static IP configuration failed.");
    }
  }

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  Serial.print("Connecting to Wi-Fi");

  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }

  Serial.println();
  Serial.println("Wi-Fi connected.");

  Serial.print("IP address: ");
  Serial.println(WiFi.localIP());
}

// ============================================================
// NTP TIME
// ============================================================

void startTimeSync() {
  configTzTime(
    TZ_INFO,
    "pool.ntp.org",
    "time.nist.gov"
  );

  Serial.println("NTP time sync requested.");
}

// ============================================================
// OTA
// ============================================================

void setupOTA() {
  ArduinoOTA.setHostname(HOSTNAME);
  ArduinoOTA.setPassword(OTA_PASSWORD);

  ArduinoOTA.onStart([]() {
    Serial.println();
    Serial.println("OTA update started...");
  });

  ArduinoOTA.onEnd([]() {
    Serial.println();
    Serial.println("OTA update finished.");
  });

  ArduinoOTA.onProgress([](unsigned int progress, unsigned int total) {
    Serial.printf("OTA progress: %u%%\r", (progress * 100) / total);
  });

  ArduinoOTA.onError([](ota_error_t error) {
    Serial.printf("OTA error [%u]: ", error);

    if (error == OTA_AUTH_ERROR) {
      Serial.println("Authentication failed");
    } else if (error == OTA_BEGIN_ERROR) {
      Serial.println("Begin failed");
    } else if (error == OTA_CONNECT_ERROR) {
      Serial.println("Connection failed");
    } else if (error == OTA_RECEIVE_ERROR) {
      Serial.println("Receive failed");
    } else if (error == OTA_END_ERROR) {
      Serial.println("End failed");
    }
  });

  ArduinoOTA.begin();

  Serial.println("OTA service started.");
  Serial.print("OTA hostname: ");
  Serial.println(HOSTNAME);
}

// ============================================================
// SETUP
// ============================================================

void setup() {
  Serial.begin(115200);
  delay(1000);

  // -------------------------
  // Output pin setup
  // -------------------------

  for (uint8_t i = 0; i < 4; i++) {
    pinMode(DOSING_PUMP_PINS[i], OUTPUT);
  }

  pinMode(CIRCULATION_PUMP_PIN, OUTPUT);
  pinMode(LIGHT_RELAY_1_PIN, OUTPUT);
  pinMode(LIGHT_RELAY_2_PIN, OUTPUT);

  // Safe startup state
  turnAllDosingPumpsOff();
  writeControlledOutput(CIRCULATION_PUMP_PIN, false);
  writeControlledOutput(LIGHT_RELAY_1_PIN, false);
  writeControlledOutput(LIGHT_RELAY_2_PIN, false);

  // -------------------------
  // ADC setup
  // -------------------------

  pinMode(PH_SENSOR_PIN, INPUT);
  pinMode(EC_SENSOR_PIN, INPUT);

  analogReadResolution(12);

  // pH uses 150 Ω shunt:
  // 4 mA  -> 0.6 V
  // 20 mA -> 3.0 V
  // Needs high range.
  analogSetPinAttenuation(PH_SENSOR_PIN, ADC_11db);

  // EC signal is currently very small.
  // Use lowest attenuation for better low-voltage sensitivity.
  analogSetPinAttenuation(EC_SENSOR_PIN, ADC_0db);

  // -------------------------
  // Load flash config
  // -------------------------

  loadConfigFromFlash();

  // -------------------------
  // Network services
  // -------------------------

  connectToWiFi();
  startTimeSync();

  if (MDNS.begin(HOSTNAME)) {
    Serial.print("mDNS started: http://");
    Serial.print(HOSTNAME);
    Serial.println(".local");
  } else {
    Serial.println("mDNS failed to start.");
  }

  setupOTA();

  // -------------------------
  // HTTP routes
  // -------------------------

  server.on("/", HTTP_GET, handleRoot);

  server.on("/api/status", HTTP_GET, handleGetStatus);
  server.on("/api/sensors", HTTP_GET, handleGetSensors);

  server.on("/api/schedule", HTTP_GET, handleGetSchedule);
  server.on("/api/schedule", HTTP_POST, handlePostSchedule);
  server.on("/api/schedule", HTTP_OPTIONS, handleOptions);

  server.on("/api/dosing", HTTP_GET, handleGetDosing);
  server.on("/api/dosing", HTTP_OPTIONS, handleOptions);

  server.on("/api/dosing/timed", HTTP_POST, handlePostDosingTimed);
  server.on("/api/dosing/timed", HTTP_OPTIONS, handleOptions);

  server.on("/api/dosing/hold", HTTP_POST, handlePostDosingHold);
  server.on("/api/dosing/hold", HTTP_OPTIONS, handleOptions);

  server.on("/api/dosing/reset_elapsed", HTTP_POST, handlePostDosingResetElapsed);
  server.on("/api/dosing/reset_elapsed", HTTP_OPTIONS, handleOptions);

  server.on("/api/dosing/reset_all_elapsed", HTTP_POST, handlePostDosingResetAllElapsed);
  server.on("/api/dosing/reset_all_elapsed", HTTP_OPTIONS, handleOptions);

  server.begin();
  Serial.println("HTTP server started.");

  // -------------------------
  // Debug config printout
  // -------------------------

  Serial.println("Stored control configuration:");

  Serial.printf(
    "Circulation: mode=%s, %s -> %s\n",
    circulation_mode.c_str(),
    circulation_on.c_str(),
    circulation_off.c_str()
  );

  Serial.printf(
    "Light 1:     mode=%s, %s -> %s\n",
    light1_mode.c_str(),
    light1_on.c_str(),
    light1_off.c_str()
  );

  Serial.printf(
    "Light 2:     mode=%s, %s -> %s\n",
    light2_mode.c_str(),
    light2_on.c_str(),
    light2_off.c_str()
  );

  updateControlledOutputs();
  updateDosingLogic();
}

// ============================================================
// LOOP
// ============================================================

void loop() {
  server.handleClient();
  ArduinoOTA.handle();

  updateDosingLogic();

  static unsigned long lastAdcDebug = 0;

  if (millis() - lastAdcDebug >= 1000) {
    lastAdcDebug = millis();

    int phRawDirect = analogRead(PH_SENSOR_PIN);
    int phMvDirect = analogReadMilliVolts(PH_SENSOR_PIN);

    int ecRawDirect = analogRead(EC_SENSOR_PIN);
    int ecMvDirect = analogReadMilliVolts(EC_SENSOR_PIN);

    Serial.printf(
      "DIRECT ADC | PH raw=%d, mv=%d | EC raw=%d, mv=%d\n",
      phRawDirect,
      phMvDirect,
      ecRawDirect,
      ecMvDirect
    );
  }

  static unsigned long lastOutputRefresh = 0;
  unsigned long now = millis();

  if (now - lastOutputRefresh >= 5000) {
    lastOutputRefresh = now;
    updateControlledOutputs();
  }
}