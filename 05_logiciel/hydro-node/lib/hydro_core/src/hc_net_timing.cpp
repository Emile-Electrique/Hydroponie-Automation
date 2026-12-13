#include "hc_net_timing.h"

namespace hc {

const uint64_t kApFallbackDeadlineUs = 10ull * 1000000ull;
const uint64_t kApOutageUs = 10ull * 1000000ull;
const uint64_t kApStableStationUs = 30ull * 1000000ull;
const uint64_t kApIdleClientUs = 30ull * 1000000ull;
const uint32_t kRetryFirstMs = 30000u;
const uint32_t kRetryMaxMs = 120000u;

uint8_t apShouldServe(const NetTiming &t) {
  // An operator attempt is in flight: they are watching the page over the
  // access point that is already up. Nothing is decided underneath them.
  if (t.candidate_pending) return kApReasonNone;
  // Nothing saved. This is a node out of its box, and its access point is not
  // a fallback but its ordinary state -- available as soon as the radio is.
  if (!t.have_credentials) return kApReasonUnconfigured;
  if (t.station_usable) return kApReasonNone;
  if (t.was_connected) {
    // The saved network has worked this boot, so the boot deadline is spent
    // and no longer decides anything: what matters now is whether the network
    // has really gone. Ten seconds of CONTINUOUS failure, measured from when
    // it stopped -- otherwise one lost beacon would raise the access point
    // every few minutes, moving the operator's page onto another address for
    // no reason.
    if (t.unusable_since_us != 0 && t.now_us >= t.unusable_since_us &&
        (t.now_us - t.unusable_since_us) >= kApOutageUs) {
      return kApReasonOutage;
    }
    return kApReasonNone;
  }
  // A saved network that has not answered yet. The deadline is counted from
  // power-on, so a node whose router is off is reachable ten seconds later
  // however many attempts it has made in the meantime.
  if (t.now_us >= kApFallbackDeadlineUs) return kApReasonBootDeadline;
  return kApReasonNone;
}

bool apMayStop(const NetTiming &t) {
  if (t.candidate_pending) return false;
  if (!t.have_credentials) return false;  // there is nothing else to be on
  if (!t.station_usable || t.station_ok_since_us == 0) return false;
  // A stamp later than `now` -- the access point started, or a client was seen,
  // after the caller read its clock -- is "just now", never a wrapped
  // subtraction. On hardware (2026-11-17) the console's `ap on` stamped the
  // start after the loop's clock read, and the access point it had just raised
  // was withdrawn in the same pass.
  if (t.now_us < t.station_ok_since_us || (t.now_us - t.station_ok_since_us) < kApStableStationUs) return false;
  if (t.now_us < t.last_client_us) return false;
  return (t.now_us - t.last_client_us) >= kApIdleClientUs;
}

uint32_t nextRetryBackoffMs(uint32_t current_ms) {
  if (current_ms == 0) return kRetryFirstMs;
  const uint32_t doubled = current_ms * 2u;
  return doubled > kRetryMaxMs || doubled < current_ms ? kRetryMaxMs : doubled;
}

}  // namespace hc
