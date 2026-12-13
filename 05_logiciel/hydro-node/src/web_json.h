// web_json.h -- JSON documents of the local web interface: the live snapshot
// (HTTP /api/status and the WebSocket push), the redacted configuration and
// the capabilities. Formatted from copies of the shared snapshots; nothing
// here reads hardware or changes state.
//
// The live snapshot is the authority for what the page shows: output states,
// owner and generation come from the node, never from the browser's memory.

#pragma once

#include <Arduino.h>

#include "hc_config.h"
#include "shared_state.h"

namespace web {

// Returns bytes written, 0 when the document does not fit.
size_t buildLive(const SharedState &s, const hc::ConfigBundle &cfg, char *out, size_t cap);
size_t buildConfig(const hc::ConfigBundle &cfg, char *out, size_t cap);
extern const char kCapabilities[];
const char *outputLabel(uint8_t channel);

}  // namespace web
