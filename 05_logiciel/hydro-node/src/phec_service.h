// phec_service.h -- the PHEC bus worker: the ONLY owner of the RS-485
// transport, its direction control, the Modbus RTU transaction sequence and
// the instrument's maintenance operations.
//
// Everything that talks to the instrument -- the continuous measurement poll,
// the configuration refresh, a link test from a browser, a calibration
// command, a communication change, discovery -- is a request executed here,
// one transaction at a time; no other task performs serial I/O. There are
// never two live requests on the bus.
//
// Results:
//   * after every poll cycle, successful or not, an hc::Observation for the
//     controller (control values, gates, link and measurement state) and the
//     PhecSnap section of the shared state;
//   * GET documents rendered under this service's lock (snapshot +
//     capabilities + observed configuration, diagnostics, one operation).
//
// Operations are typed (hc::SensorOpType), validated, identified and stateful
// (QUEUED -> RUNNING -> ACKNOWLEDGED -> VERIFIED / FAILED / OUTCOME_UNKNOWN /
// CANCELLED). A write is transmitted at most once per accepted operation and
// never retried blindly; a lost echo is OUTCOME_UNKNOWN until the operator
// decides. There is no endpoint for arbitrary registers.
//
// Writes need the instrument exclusively: the worker asks the controller for
// sensor maintenance (refused while a session runs or a dose is in flight)
// and keeps it until the work is finished -- for calibration, until the
// operator confirms the probes are back in the reservoir.

#pragma once

#include <Arduino.h>

#include "hc_phec.h"
#include "hc_requests.h"

namespace phec {

bool begin();
TaskHandle_t taskHandle();

struct OpRequest {
  uint8_t type;                         // hc::SensorOpType
  char request_id[hc::kRequestIdMax];
  uint64_t body_hash;
  uint16_t expected_revision;           // the sensor revision the page last saw
  uint32_t value;                       // address, baud, parity code, seconds, point, kind, on/off
  uint8_t address;                      // set_host_tuple
  uint32_t baud;                        // set_host_tuple
  uint8_t parity;                       // set_host_tuple
  bool confirm;                         // probes returned / single instrument / decision taken
  char note[24];                        // calibration standard lot / certificate / expiry
  int32_t uncertainty_cuscm;            // stated uncertainty of an EC standard, kUnsetI32
};
void opRequestClear(OpRequest *r);

struct OpReceipt {
  uint16_t http;
  bool ok;
  uint32_t op_id;
  char state[20];
  char code[40];
  char message[112];
};
// From the web service. Never touches the bus: validates, deduplicates by
// request_id, queues (eight operations at most) and returns a receipt.
OpReceipt submit(const OpRequest &r);

size_t sensorJson(char *out, size_t cap);
size_t diagnosticsJson(char *out, size_t cap);
size_t opJson(uint32_t op_id, char *out, size_t cap);

// The calibration page is still open. Without a heartbeat for 60 s the lease
// expires: unsent actions are cancelled, the probes stay protected.
void leaseHeartbeat();
uint16_t calibrationRevision();
uint16_t sensorRevision();

// Simulation build only (no-ops otherwise): actual pump ON time and water.
void simDelivery(uint8_t pump, uint32_t elapsed_ms);
void simWater(uint32_t added_ml, uint32_t new_volume_ml);

}  // namespace phec
