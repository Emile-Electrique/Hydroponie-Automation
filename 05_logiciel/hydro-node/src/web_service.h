// web_service.h -- the offline local web interface and its bounded API.
//
// Static assets (gzip, embedded in the firmware image, no external resource)
// plus a versioned JSON API. Reads never trigger an acquisition: every
// response is formatted from the shared snapshots. Writes require a local
// operator session (except the stop operation), a same-origin custom header,
// a unique request_id, the current target_boot_id and the relevant expected
// revision; they are executed by the control task and never actuate here.
//
// Live data: WebSocket /ws pushes one snapshot every 2 s to at most 4
// clients; a slow client's superseded frames are dropped, never queued
// without bound. The page falls back to polling GET /api/status.

#pragma once

#include <Arduino.h>

namespace web {

bool begin();
void loop();  // Arduino loop task: WebSocket push and client cleanup
uint32_t clients();

}  // namespace web
