#include "hc_sim.h"

#include <cmath>

namespace hc {
namespace {

double clampD(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

}  // namespace

PlantSim::Params PlantSim::defaults() {
  Params p;
  p.ph_start_mph = 6400;   // fresh water, above the working band
  p.ec_start_uscm = 250;   // fresh water
  p.ph_noise_mph = 6;
  p.ec_noise_uscm = 4;
  p.mix_tau_s = 90;
  p.ph_drift_mph_per_h = 40;
  p.ec_drift_uscm_per_h = -15;
  p.up_mph_per_ml_per_l = 1500;
  p.down_mph_per_ml_per_l = -2000;
  p.a_uscm_per_ml_per_l = 600;
  p.b_uscm_per_ml_per_l = 600;
  p.nutrient_mph_per_ml_per_l = -100;
  return p;
}

PlantSim::PlantSim() : rng_(1), last_ms_(0), ph_(7000.0), ec_(0.0), pending_ph_(0.0), pending_ec_(0.0) {
  p_ = defaults();
}

void PlantSim::begin(const Params &p, uint32_t seed, uint64_t mono_ms) {
  p_ = p;
  rng_ = XorShift32(seed);
  last_ms_ = mono_ms;
  ph_ = p.ph_start_mph;
  ec_ = p.ec_start_uscm;
  pending_ph_ = 0.0;
  pending_ec_ = 0.0;
}

void PlantSim::addDelivery(uint8_t role, uint32_t ul, uint32_t volume_ml, uint64_t mono_ms) {
  advance(mono_ms);
  if (ul == 0 || volume_ml == 0) return;
  const double ml_per_l = (double)ul / (double)volume_ml;  // uL per mL == mL per L
  switch (role) {
  case kRolePhUp:
    pending_ph_ += p_.up_mph_per_ml_per_l * ml_per_l;
    break;
  case kRolePhDown:
    pending_ph_ += p_.down_mph_per_ml_per_l * ml_per_l;
    break;
  case kRoleNutrientA:
    pending_ec_ += p_.a_uscm_per_ml_per_l * ml_per_l;
    pending_ph_ += p_.nutrient_mph_per_ml_per_l * ml_per_l;
    break;
  case kRoleNutrientB:
    pending_ec_ += p_.b_uscm_per_ml_per_l * ml_per_l;
    pending_ph_ += p_.nutrient_mph_per_ml_per_l * ml_per_l;
    break;
  default:
    break;  // unassigned pump: liquid is not modelled
  }
}

void PlantSim::addWater(uint32_t added_ml, uint32_t new_volume_ml, uint64_t mono_ms) {
  advance(mono_ms);
  if (new_volume_ml == 0 || added_ml == 0 || added_ml > new_volume_ml) return;
  const double keep = (double)(new_volume_ml - added_ml) / (double)new_volume_ml;
  const double fresh = 1.0 - keep;
  const double target_ec = ec_ * keep + p_.ec_start_uscm * fresh;
  const double target_ph = ph_ * keep + p_.ph_start_mph * fresh;
  pending_ec_ += target_ec - ec_;
  pending_ph_ += target_ph - ph_;
}

void PlantSim::advance(uint64_t mono_ms) {
  if (mono_ms <= last_ms_) return;
  const double dt_s = (double)(mono_ms - last_ms_) / 1000.0;
  last_ms_ = mono_ms;
  const double f = p_.mix_tau_s == 0 ? 1.0 : 1.0 - exp(-dt_s / (double)p_.mix_tau_s);
  const double dph = pending_ph_ * f;
  const double dec = pending_ec_ * f;
  ph_ += dph;
  pending_ph_ -= dph;
  ec_ += dec;
  pending_ec_ -= dec;
  ph_ += (double)p_.ph_drift_mph_per_h * dt_s / 3600.0;
  ec_ += (double)p_.ec_drift_uscm_per_h * dt_s / 3600.0;
  ph_ = clampD(ph_, 0.0, 14000.0);
  ec_ = clampD(ec_, 0.0, 10000.0);
}

int32_t PlantSim::readPh() { return roundToI32(ph_ + rng_.symmetric() * p_.ph_noise_mph); }

int32_t PlantSim::readEc() {
  const double v = ec_ + rng_.symmetric() * p_.ec_noise_uscm;
  return roundToI32(v < 0.0 ? 0.0 : v);
}

int32_t PlantSim::truePh() const { return roundToI32(ph_); }
int32_t PlantSim::trueEc() const { return roundToI32(ec_); }

}  // namespace hc
