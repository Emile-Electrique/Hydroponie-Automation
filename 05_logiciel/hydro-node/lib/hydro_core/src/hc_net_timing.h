// hc_net_timing.h -- when the access point comes up, and when it goes away.
//
// The decision is here, away from the radio, for one reason: it is a decision
// about TIME, and time is the part worth testing. Driving it with a simulated
// clock on the host measures the ten-second fallback exactly; running it on
// the node measures how fast the radio obeys.
//
// Every duration is monotonic and boot-relative, in microseconds. The calendar
// has no place in this file: a node with no clock at all must still come up on
// its own access point ten seconds after power-on.
#ifndef HC_NET_TIMING_H
#define HC_NET_TIMING_H

#include <stdint.h>

namespace hc {

// The node is reachable on its own access point ten seconds after power-on,
// counted from the boot timer and NOT restarted by each connection attempt.
extern const uint64_t kApFallbackDeadlineUs;
// The same ten seconds applied to a station that WAS working and stopped. One
// lost packet, a missing Internet route or a disconnected PC is not an outage.
extern const uint64_t kApOutageUs;
// The access point is not withdrawn the instant the station works: the
// operator's phone does not follow the new network by itself, and they need
// time to read the result.
extern const uint64_t kApStableStationUs;
extern const uint64_t kApIdleClientUs;
// Background retries, bounded: 30 s, 60 s, then 120 s forever. Never a reboot.
extern const uint32_t kRetryFirstMs;
extern const uint32_t kRetryMaxMs;

// Why the access point is up. Reported to the operator, and useful in tests
// to distinguish "shipped" from "the router went away".
enum ApReason {
  kApReasonNone = 0,
  kApReasonUnconfigured = 1,  // nothing saved: this is the node's normal state
  kApReasonBootDeadline = 2,  // a saved network did not answer in ten seconds
  kApReasonOutage = 3,        // a working network stopped for ten seconds
};

struct NetTiming {
  uint64_t now_us;              // boot-relative monotonic time
  bool have_credentials;        // a network is saved
  bool station_usable;          // associated AND holding an address
  bool was_connected;           // the station worked at least once this boot
  uint64_t unusable_since_us;   // 0 when usable; else when it stopped being so
  uint64_t station_ok_since_us; // 0 when unusable; else when it started working
  uint64_t last_client_us;      // last time the access point had a client
  bool candidate_pending;       // an operator-submitted attempt is in flight
};

// The access point should be serving. A node that is simply not configured
// does not wait for the deadline: there is nothing to wait for.
uint8_t apShouldServe(const NetTiming &t);

// The access point may be withdrawn: the station has been solid for a while
// and nobody has been using the access point. Never while an operator attempt
// is in flight -- that operator is reading the page over this access point.
bool apMayStop(const NetTiming &t);

// The next backoff, doubling to the ceiling and staying there.
uint32_t nextRetryBackoffMs(uint32_t current_ms);

}  // namespace hc

#endif  // HC_NET_TIMING_H
