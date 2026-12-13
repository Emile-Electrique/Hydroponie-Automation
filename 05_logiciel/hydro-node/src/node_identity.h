// node_identity.h -- stable node identity and per-boot identity.
//
//   node_id    lt-<12 hex factory station MAC>   (sim-<mac> in simulation)
//   boot_id    128 random bits per boot, 32 hex characters on the wire
//   boot_seq   persisted boot counter used by the dose ledger's time
//              references (never shown as a clock)
//   hostname   the enrolled legacy name when built with HYDRO_LEGACY_HOSTNAME,
//              otherwise hydro-<last 6 hex of the MAC>; independent of node_id

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_records.h"

struct NodeIdentity {
  uint8_t mac[6];
  char mac_hex[13];
  char node_id[hc::kNodeIdMax];
  char default_hostname[32];
  char topic_root[64];
  uint8_t boot_id[hc::kBootIdBytes];
  char boot_id_hex[2 * hc::kBootIdBytes + 1];
  uint16_t boot_seq;
  bool boot_seq_persisted;
};

bool identityInit(NodeIdentity *out);
// Must run before the ADC and the radio are started (uses the bootloader
// entropy source).
void identityGenerateBootId(NodeIdentity *out);
bool identityTopic(const NodeIdentity &id, const char *suffix, char *out, size_t cap);
void identityOrigin(const NodeIdentity &id, hc::RecordOrigin *out);

extern NodeIdentity g_identity;
