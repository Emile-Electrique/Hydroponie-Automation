// hc_config_json.h -- validated parsing of operator configuration edits.
//
// An edit is a JSON object for ONE configuration object, expressed in human
// units (pH, mS/cm, mL, mL/s, seconds, "HH:MM"). Fields are applied onto a
// COPY of the current object; the complete result is then validated. Unknown
// keys are rejected (a typo must not be silently ignored). `null` sets a
// nullable field back to unset. Read-only keys echoed by the UI (revision,
// derived calibration values, *_set flags) are ignored.

#pragma once

#include <ArduinoJson.h>

#include "hc_config.h"

namespace hc {

bool applyObjectJson(uint8_t object, JsonObjectConst in, ConfigBundle *target, ValidationError *e);

// Write-only secrets: wifi_password, mqtt_user, mqtt_password, ota_password,
// ap_password. Empty string clears a secret (the access point then returns to
// its MAC-derived key). Returns false on invalid input.
bool applySecretsJson(JsonObjectConst in, SecretConfig *target, ValidationError *e);

// Parses "HH:MM" (00:00-23:59).
bool parseTimeOfDay(const char *s, uint16_t *minutes);

}  // namespace hc
