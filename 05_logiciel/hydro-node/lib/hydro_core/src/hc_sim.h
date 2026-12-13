// hc_sim.h -- deterministic reservoir model for the SIMULATION build.
//
// It exists to exercise state transitions, timing, holds, recovery and the
// archive path end to end with outputs disconnected. It is NOT a chemical
// model: the response coefficients are illustrative round numbers chosen so
// that commissioning-like settings produce visible, plausible-looking
// transitions. Nothing produced here is ever an observation; records from the
// simulation build carry "simulated": true and a sim-<mac> node identity.
//
// Model: each delivery adds a pending change proportional to mL per litre of
// solution; pending changes mix in with a first-order time constant; slow
// linear drift (pH rising, EC falling through uptake) and bounded uniform
// noise are applied on reading.

#pragma once

#include <cstdint>

#include "hc_types.h"
#include "hc_util.h"

namespace hc {

class PlantSim {
public:
  struct Params {
    int32_t ph_start_mph;
    int32_t ec_start_uscm;
    int32_t ph_noise_mph;
    int32_t ec_noise_uscm;
    uint32_t mix_tau_s;
    int32_t ph_drift_mph_per_h;
    int32_t ec_drift_uscm_per_h;
    int32_t up_mph_per_ml_per_l;
    int32_t down_mph_per_ml_per_l;
    int32_t a_uscm_per_ml_per_l;
    int32_t b_uscm_per_ml_per_l;
    int32_t nutrient_mph_per_ml_per_l;
  };

  static Params defaults();

  PlantSim();
  void begin(const Params &p, uint32_t seed, uint64_t mono_ms);
  // `ul` delivered by a pump whose configured role is `role` into `volume_ml`.
  void addDelivery(uint8_t role, uint32_t ul, uint32_t volume_ml, uint64_t mono_ms);
  // Operator water change: dilution towards fresh water by added/new volume.
  void addWater(uint32_t added_ml, uint32_t new_volume_ml, uint64_t mono_ms);
  void advance(uint64_t mono_ms);

  int32_t readPh();
  int32_t readEc();
  int32_t truePh() const;
  int32_t trueEc() const;

private:
  Params p_;
  XorShift32 rng_;
  uint64_t last_ms_;
  double ph_;
  double ec_;
  double pending_ph_;
  double pending_ec_;
};

}  // namespace hc
