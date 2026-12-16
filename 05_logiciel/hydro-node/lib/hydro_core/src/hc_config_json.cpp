#include "hc_config_json.h"

#include <cmath>
#include <cstdio>
#include <cstring>

#include "hc_inventory.h"
#include "hc_phec.h"

namespace hc {
namespace {

bool fail(ValidationError *e, const char *field, const char *msg) {
  if (e != NULL) {
    copyString(e->field, sizeof(e->field), field);
    copyString(e->message, sizeof(e->message), msg);
  }
  return false;
}

bool isNumber(JsonVariantConst v) {
  return !v.isNull() && (v.is<double>() || v.is<long>()) && !v.is<bool>();
}

// Decimal value in human units -> scaled unsigned integer (nullable).
bool readScaledU32(JsonVariantConst v, uint32_t scale, uint32_t *out, const char *field,
                   ValidationError *e, bool nullable = true) {
  if (v.isNull()) {
    if (!nullable) return fail(e, field, "required");
    *out = kUnsetU32;
    return true;
  }
  if (!isNumber(v)) return fail(e, field, "must be a number");
  const double d = v.as<double>();
  if (!(d == d) || d < 0.0) return fail(e, field, "must be a non-negative number");
  const double scaled = floor(d * (double)scale + 0.5);
  if (scaled > 4294967294.0) return fail(e, field, "too large");
  *out = (uint32_t)scaled;
  return true;
}

bool readScaledI32(JsonVariantConst v, int32_t scale, int32_t *out, const char *field,
                   ValidationError *e, bool nullable = true) {
  if (v.isNull()) {
    if (!nullable) return fail(e, field, "required");
    *out = kUnsetI32;
    return true;
  }
  if (!isNumber(v)) return fail(e, field, "must be a number");
  const double d = v.as<double>();
  if (!(d == d)) return fail(e, field, "must be a number");
  const int32_t r = roundToI32(d * (double)scale);
  if (r == kUnsetI32 || r == INT32_MAX || r == -INT32_MAX) return fail(e, field, "out of range");
  *out = r;
  return true;
}

bool readBool(JsonVariantConst v, uint8_t *out, const char *field, ValidationError *e) {
  if (!v.is<bool>()) return fail(e, field, "must be true or false");
  *out = v.as<bool>() ? 1 : 0;
  return true;
}

bool readUInt(JsonVariantConst v, uint32_t lo, uint32_t hi, uint32_t *out, const char *field,
              ValidationError *e) {
  if (!isNumber(v)) return fail(e, field, "must be an integer");
  const double d = v.as<double>();
  if (d != floor(d) || d < (double)lo || d > (double)hi) {
    char msg[96];
    snprintf(msg, sizeof(msg), "must be an integer between %lu and %lu", (unsigned long)lo,
             (unsigned long)hi);
    return fail(e, field, msg);
  }
  *out = (uint32_t)d;
  return true;
}

bool readText(JsonVariantConst v, char *dst, size_t cap, const char *field, ValidationError *e) {
  if (!v.is<const char *>()) return fail(e, field, "must be a string");
  const char *s = v.as<const char *>();
  if (strlen(s) >= cap) return fail(e, field, "too long");
  if (!isSafeUtf8Text(s)) return fail(e, field, "contains invalid characters");
  copyString(dst, cap, s);
  return true;
}

bool readTimeField(JsonVariantConst v, uint16_t *out, const char *field, ValidationError *e) {
  if (!v.is<const char *>() || !parseTimeOfDay(v.as<const char *>(), out)) {
    return fail(e, field, "must be HH:MM");
  }
  return true;
}

bool isIgnoredKey(const char *k) {
  static const char *const kIgnored[] = {
      "revision", "threshold_semantics", "hardware_max_run_ms", "instance",
      "slope_ph_per_ma", "offset_ph", "slope_ms_cm_per_mv", "offset_ms_cm",
      "calibrated_utc_ms", "wifi_password_set", "mqtt_user_set", "mqtt_password_set",
      "ota_password_set", "operator_password_set", "delivery_mode",
      // Derived or informational values the page echoes back unchanged.
      "mode", "ph", "total_days", "ratio_semantics", "semantics", "scheduled",
      "cal_from_legacy_rate", "rate_ml_per_s", "cal_utc_ms", "index", "start_day", "end_day",
      "ratio_inherited", "effective_ratio_a", "effective_ratio_b", "override_until",
      // Reference values kept from an older firmware: read-only.
      "legacy_ph_up_ml_per_correction", "legacy_ph_down_ml_per_correction", "legacy_circulation"};
  for (size_t i = 0; i < sizeof(kIgnored) / sizeof(kIgnored[0]); ++i) {
    if (strcmp(k, kIgnored[i]) == 0) return true;
  }
  return false;
}

bool unknownKey(ValidationError *e, const char *prefix, const char *k) {
  char field[48];
  snprintf(field, sizeof(field), "%s.%s", prefix, k);
  return fail(e, field, "unknown field");
}

bool applyEcTolerance(JsonVariantConst v, EcTolerance *t, ValidationError *e) {
  if (!v.is<JsonObjectConst>()) return fail(e, "profile.ec_tolerance_ms_cm", "must be an object");
  for (JsonPairConst kv : v.as<JsonObjectConst>()) {
    const char *k = kv.key().c_str();
    int32_t *slot = NULL;
    if (strcmp(k, "band_low") == 0) slot = &t->band_low;
    else if (strcmp(k, "band_high") == 0) slot = &t->band_high;
    else if (strcmp(k, "warn_low") == 0) slot = &t->warn_low;
    else if (strcmp(k, "warn_high") == 0) slot = &t->warn_high;
    else if (strcmp(k, "hard_low") == 0) slot = &t->hard_low;
    else if (strcmp(k, "hard_high") == 0) slot = &t->hard_high;
    else return unknownKey(e, "profile.ec_tolerance_ms_cm", k);
    if (!readScaledI32(kv.value(), 1000, slot, "profile.ec_tolerance_ms_cm", e, false)) return false;
  }
  return true;
}

bool applyProfile(JsonObjectConst in, CropProfile *p, ValidationError *e) {
  bool band_edited = false;
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    if (strcmp(k, "name") == 0) {
      if (!readText(v, p->name, sizeof(p->name), "profile.name", e)) return false;
    } else if (strcmp(k, "stage") == 0) {
      if (!readText(v, p->stage, sizeof(p->stage), "profile.stage", e)) return false;
    } else if (strcmp(k, "ph_min") == 0) {
      // The operator edits the two pH boundaries; nothing chases a midpoint.
      if (!readScaledI32(v, 1000, &p->ph.band_low, "profile.ph_min", e, false)) return false;
      band_edited = true;
    } else if (strcmp(k, "ph_max") == 0) {
      if (!readScaledI32(v, 1000, &p->ph.band_high, "profile.ph_max", e, false)) return false;
      band_edited = true;
    } else if (strcmp(k, "ec_tolerance_ms_cm") == 0) {
      if (!applyEcTolerance(v, &p->ec_tol, e)) return false;
    } else {
      return unknownKey(e, "profile", k);
    }
  }
  if (band_edited) {
    if (p->ph.band_low >= p->ph.band_high) {
      return fail(e, "profile.ph_min", "the pH minimum must be below the pH maximum");
    }
    // Keep the warning and hard bounds outside the band the operator chose,
    // preserving their configured distance wherever it still fits.
    if (p->ph.warn_low >= p->ph.band_low) p->ph.warn_low = p->ph.band_low - 1;
    if (p->ph.hard_low >= p->ph.warn_low) p->ph.hard_low = p->ph.warn_low - 1;
    if (p->ph.warn_high <= p->ph.band_high) p->ph.warn_high = p->ph.band_high + 1;
    if (p->ph.hard_high <= p->ph.warn_high) p->ph.hard_high = p->ph.warn_high + 1;
    if (p->ph.hard_low < 0) p->ph.hard_low = 0;
    if (p->ph.warn_low <= p->ph.hard_low) p->ph.warn_low = p->ph.hard_low + 1;
    phBandRecentre(&p->ph);
  }
  return validateProfile(*p, e);
}

bool applyPhase(JsonObjectConst in, EcPhase *ph, int index, ValidationError *e) {
  char prefix[40];
  snprintf(prefix, sizeof(prefix), "recipe.phases[%d]", index);
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    uint32_t n = 0;
    if (strcmp(k, "days") == 0) {
      if (!readUInt(v, 1, 365, &n, prefix, e)) return false;
      ph->days = (uint16_t)n;
    } else if (strcmp(k, "target_ms_cm") == 0) {
      if (!readScaledI32(v, 1000, &ph->target_uscm, prefix, e, false)) return false;
    } else if (strcmp(k, "ratio_a") == 0) {
      // 0:0 means "inherit the recipe ratio"; parts are proportions of volume.
      if (v.isNull()) {
        ph->ratio_a = 0;
      } else {
        if (!readUInt(v, 0, 10000, &n, prefix, e)) return false;
        ph->ratio_a = (uint16_t)n;
      }
    } else if (strcmp(k, "ratio_b") == 0) {
      if (v.isNull()) {
        ph->ratio_b = 0;
      } else {
        if (!readUInt(v, 0, 10000, &n, prefix, e)) return false;
        ph->ratio_b = (uint16_t)n;
      }
    } else {
      return unknownKey(e, prefix, k);
    }
  }
  return true;
}

bool applyRecipe(JsonObjectConst in, RecipeConfig *r, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    uint32_t n = 0;
    if (strcmp(k, "name") == 0) {
      if (!readText(v, r->name, sizeof(r->name), "recipe.name", e)) return false;
    } else if (strcmp(k, "ratio_a") == 0) {
      if (!readUInt(v, 0, 10000, &n, "recipe.ratio_a", e)) return false;
      r->ratio_a = (uint16_t)n;
    } else if (strcmp(k, "ratio_b") == 0) {
      if (!readUInt(v, 0, 10000, &n, "recipe.ratio_b", e)) return false;
      r->ratio_b = (uint16_t)n;
    } else if (strcmp(k, "phases") == 0) {
      if (!v.is<JsonArrayConst>()) return fail(e, "recipe.phases", "must be an array");
      JsonArrayConst arr = v.as<JsonArrayConst>();
      if (arr.size() < 1) return fail(e, "recipe.phases", "a recipe keeps at least one phase");
      if (arr.size() > (size_t)kEcPhaseMax) return fail(e, "recipe.phases", "at most 8 phases");
      // A new phase defaults to 7 days and inherits the recipe ratio.
      memset(r->phases, 0, sizeof(r->phases));
      for (int i = 0; i < kEcPhaseMax; ++i) {
        r->phases[i].days = 7;
        r->phases[i].target_uscm = kUnsetI32;
      }
      int i = 0;
      for (JsonVariantConst p : arr) {
        if (!p.is<JsonObjectConst>()) return fail(e, "recipe.phases", "each phase must be an object");
        if (!applyPhase(p.as<JsonObjectConst>(), &r->phases[i], i, e)) return false;
        ++i;
      }
      r->phase_count = (uint8_t)arr.size();
    } else if (strcmp(k, "order") == 0) {
      if (!v.is<const char *>()) return fail(e, "recipe.order", "a_then_b or b_then_a");
      const char *o = v.as<const char *>();
      if (strcmp(o, "a_then_b") == 0) r->b_first = 0;
      else if (strcmp(o, "b_then_a") == 0) r->b_first = 1;
      else return fail(e, "recipe.order", "a_then_b or b_then_a");
    } else if (strcmp(k, "id") == 0) {
      // The id identifies which saved recipe is being edited; it is matched by
      // the caller and never reassigned from the wire.
      if (!readUInt(v, 1, 0xFFFFFFFEu, &n, "recipe.id", e)) return false;
      if (n != r->id) return fail(e, "recipe.id", "the recipe identity does not match");
    } else {
      return unknownKey(e, "recipe", k);
    }
  }
  return validateRecipe(*r, e);
}

// The recipe object is a small collection. A write names what it does, so a
// selection can never be mistaken for an edit and an edit can never silently
// create a duplicate:
//
//   {"selected": i}                       choose the recipe for the NEXT session
//   {"edit": {...}}                       replace the SELECTED recipe's content
//   {"create": {...}}                     add a recipe and select it (max five)
//   {"delete": id}                        remove one, never the last
bool applyRecipeBook(JsonObjectConst in, RecipeBook *b, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    uint32_t n = 0;
    if (strcmp(k, "selected") == 0) {
      if (!readUInt(v, 0, (uint32_t)(kRecipeMax - 1), &n, "recipe.selected", e)) return false;
      if (n >= b->count) return fail(e, "recipe.selected", "that recipe does not exist");
      b->selected = (uint8_t)n;
    } else if (strcmp(k, "edit") == 0) {
      if (!v.is<JsonObjectConst>()) return fail(e, "recipe.edit", "must be an object");
      RecipeConfig &target = b->items[b->selected < b->count ? b->selected : 0];
      if (!applyRecipe(v.as<JsonObjectConst>(), &target, e)) return false;
    } else if (strcmp(k, "create") == 0) {
      if (!v.is<JsonObjectConst>()) return fail(e, "recipe.create", "must be an object");
      if (b->count >= kRecipeMax) {
        return fail(e, "recipe.create", "five recipes maximum: delete one first");
      }
      RecipeConfig fresh;
      recipeDefaults(&fresh, b->next_id, "Nouvelle recette");
      if (!applyRecipe(v.as<JsonObjectConst>(), &fresh, e)) return false;
      b->items[b->count] = fresh;
      b->selected = b->count;
      ++b->count;
      ++b->next_id;
    } else if (strcmp(k, "delete") == 0) {
      if (!readUInt(v, 1, 0xFFFFFFFEu, &n, "recipe.delete", e)) return false;
      if (b->count <= 1) return fail(e, "recipe.delete", "the last recipe cannot be deleted");
      const int at = recipeIndexById(*b, n);
      if (at < 0) return fail(e, "recipe.delete", "that recipe does not exist");
      for (int i = at; i + 1 < (int)b->count; ++i) b->items[i] = b->items[i + 1];
      memset(&b->items[b->count - 1], 0, sizeof(b->items[0]));
      --b->count;
      if (b->selected >= b->count) b->selected = (uint8_t)(b->count - 1);
      else if (b->selected > (uint8_t)at) --b->selected;
    } else {
      return unknownKey(e, "recipe", k);
    }
  }
  return validateRecipeBook(*b, e);
}

bool applyPump(JsonObjectConst in, PumpConfig *p, int index, ValidationError *e) {
  char prefix[40];
  snprintf(prefix, sizeof(prefix), "installation.pumps[%d]", index);
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (strcmp(k, "instance") == 0) {
      char expected[16];
      snprintf(expected, sizeof(expected), "pump-%d", index + 1);
      if (!v.is<const char *>() || strcmp(v.as<const char *>(), expected) != 0) {
        return fail(e, prefix, "pump instance does not match its position");
      }
    } else if (strcmp(k, "role") == 0) {
      if (!v.is<const char *>() || !pumpRoleFromName(v.as<const char *>(), &p->role)) {
        return fail(e, prefix, "role must be unassigned, nutrient_a, nutrient_b, ph_up or ph_down");
      }
    } else if (strcmp(k, "cal_volume_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->cal_volume_ul, prefix, e)) return false;
      p->cal_legacy = 0;  // an entered pair is a real measurement
    } else if (strcmp(k, "cal_duration_s") == 0) {
      if (!readScaledU32(v, 1000, &p->cal_duration_ms, prefix, e)) return false;
      p->cal_legacy = 0;
      if (p->cal_method == kPumpCalUnknown) p->cal_method = kPumpCalOperatorEntered;
    } else if (strcmp(k, "cal_method") == 0) {
      const char *m = v | "";
      if (strcmp(m, "measured_run") == 0) p->cal_method = kPumpCalMeasuredRun;
      else if (strcmp(m, "operator_entered") == 0) p->cal_method = kPumpCalOperatorEntered;
      else return fail(e, prefix, "cal_method: measured_run or operator_entered");
    } else if (strcmp(k, "min_pulse_ms") == 0) {
      if (v.isNull()) p->min_pulse_ms = kUnsetU32;
      else if (!readUInt(v, 0, kHardMaxPumpRunMs, &p->min_pulse_ms, prefix, e)) return false;
    } else if (strcmp(k, "max_pulse_ms") == 0) {
      if (v.isNull()) p->max_pulse_ms = kUnsetU32;
      else if (!readUInt(v, 0, kHardMaxPumpRunMs, &p->max_pulse_ms, prefix, e)) return false;
    } else if (strcmp(k, "min_action_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->min_action_ul, prefix, e)) return false;
    } else if (strcmp(k, "max_action_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->max_action_ul, prefix, e)) return false;
    } else if (strcmp(k, "max_hour_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->max_hour_ul, prefix, e)) return false;
    } else if (strcmp(k, "max_24h_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->max_24h_ul, prefix, e)) return false;
    } else if (strcmp(k, "max_batch_ml") == 0) {
      if (!readScaledU32(v, 1000, &p->max_batch_ul, prefix, e)) return false;
    } else if (strcmp(k, "post_dose_wait_s") == 0) {
      if (!readScaledU32(v, 1000, &p->post_dose_wait_ms, prefix, e)) return false;
    } else if (strcmp(k, "loop") == 0) {
      continue;  // published for the page; the role is what decides it
    } else {
      return unknownKey(e, prefix, k);
    }
  }
  // The stored rate always follows the measured pair; a cleared pair has no
  // method.
  computePumpRate(p);
  if (!isSetU32(p->rate_ul_per_s)) p->cal_method = kPumpCalUnknown;
  return true;
}

bool applyInstallation(JsonObjectConst in, InstallationConfig *inst, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    if (strcmp(k, "pumps") == 0) {
      if (!v.is<JsonArrayConst>() || v.as<JsonArrayConst>().size() != (size_t)kPumpCount) {
        return fail(e, "installation.pumps", "must be an array of exactly 4 pumps");
      }
      int i = 0;
      for (JsonVariantConst p : v.as<JsonArrayConst>()) {
        if (!p.is<JsonObjectConst>()) return fail(e, "installation.pumps", "each pump must be an object");
        if (!applyPump(p.as<JsonObjectConst>(), &inst->pumps[i], i, e)) return false;
        ++i;
      }
    } else if (strcmp(k, "ec_dose_ml_per_l") == 0) {
      if (!readScaledU32(v, 1000, &inst->ec_dose_ul_per_l, "installation.ec_dose_ml_per_l", e)) return false;
    } else if (strcmp(k, "ph_up_ml_per_l") == 0) {
      if (!readScaledU32(v, 1000, &inst->ph_up_ul_per_l, "installation.ph_up_ml_per_l", e)) return false;
      // The operator's own per-litre amount replaces the retained old figure.
      if (isSetU32(inst->ph_up_ul_per_l)) inst->legacy_ph_up_pulse_ul = kUnsetU32;
    } else if (strcmp(k, "ph_down_ml_per_l") == 0) {
      if (!readScaledU32(v, 1000, &inst->ph_down_ul_per_l, "installation.ph_down_ml_per_l", e)) return false;
      if (isSetU32(inst->ph_down_ul_per_l)) inst->legacy_ph_down_pulse_ul = kUnsetU32;
    } else if (strcmp(k, "ec_persistence_s") == 0) {
      if (!readUInt(v, 10, 7200, &inst->ec_persistence_s, "installation.ec_persistence_s", e)) return false;
    } else if (strcmp(k, "ph_persistence_s") == 0) {
      if (!readUInt(v, 10, 7200, &inst->ph_persistence_s, "installation.ph_persistence_s", e)) return false;
    } else if (strcmp(k, "ph_max_pulses_24h") == 0) {
      if (v.isNull()) inst->ph_max_pulses_24h = kUnsetU32;
      else if (!readUInt(v, 0, 1000, &inst->ph_max_pulses_24h, "installation.ph_max_pulses_24h", e)) return false;
    } else if (strcmp(k, "ph_min_response") == 0) {
      if (!readScaledI32(v, 1000, &inst->ph_min_response_mph, "installation.ph_min_response", e)) return false;
    } else if (strcmp(k, "ec_min_response_ms_cm") == 0) {
      if (!readScaledI32(v, 1000, &inst->ec_min_response_uscm, "installation.ec_min_response_ms_cm", e)) return false;
    } else if (strcmp(k, "max_ineffective") == 0) {
      uint32_t n = 0;
      if (!readUInt(v, 0, 255, &n, "installation.max_ineffective", e)) return false;
      inst->max_ineffective = (uint8_t)n;
    } else if (strcmp(k, "allow_reversal") == 0) {
      if (!readBool(v, &inst->allow_reversal, "installation.allow_reversal", e)) return false;
    } else if (strcmp(k, "circulation_required") == 0) {
      if (!readBool(v, &inst->circulation_required, "installation.circulation_required", e)) return false;
    } else if (strcmp(k, "inventory_gate") == 0) {
      if (!v.is<const char *>() || !inventoryGateFromName(v.as<const char *>(), &inst->inventory_gate)) {
        return fail(e, "installation.inventory_gate", "warn_only, block_when_empty or require_known");
      }
    } else if (strcmp(k, "inventory_checkpoint_s") == 0) {
      if (!readUInt(v, 30, 600, &inst->inventory_checkpoint_s, "installation.inventory_checkpoint_s", e)) return false;
    } else {
      return unknownKey(e, "installation", k);
    }
  }
  return validateInstallation(*inst, e);
}

// The analog calibration parser (two-point loop current / millivolts) was
// removed with the analog inputs: that object is an archive now.

bool applyTiming(JsonObjectConst in, TimingConfig *t, ValidationError *e) {
  struct U32Field {
    const char *name;
    uint32_t *slot;
  };
  const U32Field ints[] = {
      {"acquisition_period_ms", &t->acquisition_period_ms},
      {"live_period_ms", &t->live_period_ms},
      {"archive_period_ms", &t->archive_period_ms},
      {"decision_interval_s", &t->decision_interval_s},
      {"persistence_s", &t->persistence_s},
      {"warning_persistence_s", &t->warning_persistence_s},
      {"final_mix_s", &t->final_mix_s},
      {"stable_window_s", &t->stable_window_s},
      {"min_correction_interval_s", &t->min_correction_interval_s},
      {"max_settle_s", &t->max_settle_s},
      {"max_sensor_age_ms", &t->max_sensor_age_ms},
      {"baseline_mix_s", &t->baseline_mix_s},
  };
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    bool handled = false;
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); ++i) {
      if (strcmp(k, ints[i].name) == 0) {
        char field[48];
        snprintf(field, sizeof(field), "timing.%s", k);
        if (!readUInt(v, 0, 604800000u, ints[i].slot, field, e)) return false;
        handled = true;
        break;
      }
    }
    if (handled) continue;
    if (strcmp(k, "ph_stable_range") == 0) {
      if (!readScaledI32(v, 1000, &t->ph_stable_range_mph, "timing.ph_stable_range", e, false)) return false;
    } else if (strcmp(k, "ph_stable_slope_per_min") == 0) {
      if (!readScaledI32(v, 1000, &t->ph_stable_slope_mph_per_min, "timing.ph_stable_slope_per_min", e, false)) return false;
    } else if (strcmp(k, "ec_stable_range_ms_cm") == 0) {
      if (!readScaledI32(v, 1000, &t->ec_stable_range_uscm, "timing.ec_stable_range_ms_cm", e, false)) return false;
    } else if (strcmp(k, "ec_stable_slope_ms_cm_per_min") == 0) {
      if (!readScaledI32(v, 1000, &t->ec_stable_slope_uscm_per_min, "timing.ec_stable_slope_ms_cm_per_min", e, false)) return false;
    } else {
      return unknownKey(e, "timing", k);
    }
  }
  return validateTiming(*t, e);
}

// `apply: true` is how the operator returns a light to its schedule: it saves
// the times AND releases any override, and it must work when the times did not
// change, because applying the existing schedule is exactly that gesture.
// Editing the times alone never clears an override.
bool applyLight(JsonVariantConst v, LightConfig *l, const char *prefix, ValidationError *e) {
  if (!v.is<JsonObjectConst>()) return fail(e, prefix, "must be an object");
  bool apply_schedule = false;
  bool override_given = false;
  bool unwired_now = false;
  for (JsonPairConst kv : v.as<JsonObjectConst>()) {
    const char *k = kv.key().c_str();
    JsonVariantConst val = kv.value();
    if (isIgnoredKey(k)) continue;
    if (strcmp(k, "on") == 0) {
      if (val.isNull()) l->on_min = kUnsetU16;
      else if (!readTimeField(val, &l->on_min, prefix, e)) return false;
    } else if (strcmp(k, "off") == 0) {
      if (val.isNull()) l->off_min = kUnsetU16;
      else if (!readTimeField(val, &l->off_min, prefix, e)) return false;
    } else if (strcmp(k, "override") == 0) {
      if (!val.is<const char *>()) return fail(e, prefix, "override must be none, force_on or force_off");
      const char *o = val.as<const char *>();
      uint8_t mode = kLightOverrideNone;
      if (strcmp(o, "none") == 0) mode = kLightOverrideNone;
      else if (strcmp(o, "force_on") == 0) mode = kLightOverrideOn;
      else if (strcmp(o, "force_off") == 0) mode = kLightOverrideOff;
      else return fail(e, prefix, "override must be none, force_on or force_off");
      // Setting the override already in force is idempotent, never a hidden
      // return to the schedule.
      l->override_mode = mode;
      override_given = true;
    } else if (strcmp(k, "apply") == 0) {
      if (!val.is<bool>()) return fail(e, prefix, "apply must be true or false");
      apply_schedule = val.as<bool>();
    } else if (strcmp(k, "connected") == 0) {
      // A fact about this machine's wiring (format 11), kept with the light.
      if (!val.is<bool>()) return fail(e, prefix, "connected must be true or false");
      const uint8_t unwired = val.as<bool>() ? 0 : 1;
      unwired_now = unwired && !l->unwired;
      l->unwired = unwired;
    } else {
      return unknownKey(e, prefix, k);
    }
  }
  if (apply_schedule) l->override_mode = kLightOverrideNone;
  // Declaring a light unwired releases a stored override with it (nothing can
  // be forced on an output with no relay). An override sent in the same
  // request is NOT dropped silently: validation refuses the pair.
  if (unwired_now && !override_given) l->override_mode = kLightOverrideNone;
  return true;
}

bool applySchedule(JsonObjectConst in, ScheduleConfig *s, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    if (strcmp(k, "light1") == 0) {
      if (!applyLight(v, &s->light1, "schedule.light1", e)) return false;
    } else if (strcmp(k, "light2") == 0) {
      if (!applyLight(v, &s->light2, "schedule.light2", e)) return false;
    } else if (strcmp(k, "circulation_on") == 0) {
      if (!readBool(v, &s->circulation_on, "schedule.circulation_on", e)) return false;
      // An explicit choice, ON or OFF, settles a retained old schedule.
      s->legacy_circ_scheduled = 0;
      s->legacy_circ_on_min = kUnsetU16;
      s->legacy_circ_off_min = kUnsetU16;
    } else {
      return unknownKey(e, "schedule", k);
    }
  }
  return validateSchedule(*s, e);
}

bool applyControl(JsonObjectConst in, ControlConfig *c, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    if (strcmp(k, "ec_enabled") == 0) {
      if (!readBool(v, &c->ec_enabled, "control.ec_enabled", e)) return false;
    } else if (strcmp(k, "ph_enabled") == 0) {
      if (!readBool(v, &c->ph_enabled, "control.ph_enabled", e)) return false;
    } else if (strcmp(k, "reservoir_l") == 0) {
      // One absolute value. Zero means an empty reservoir and stays distinct
      // from "unknown"; saving replaces the previous figure, never adds to it.
      if (!readScaledU32(v, 1000, &c->reservoir_ml, "control.reservoir_l", e)) return false;
    } else {
      return unknownKey(e, "control", k);
    }
  }
  controlDeriveMode(c);
  return validateControl(*c, e);
}

// The local PHEC settings. Wiring and electrode profile are LOCAL facts the
// operator confirms; nothing here writes an instrument register. Ranges and
// the poll-period budget are checked as a whole by validateSensor().
bool applySensor(JsonObjectConst in, SensorConfig *s, ValidationError *e) {
  struct U32Field {
    const char *name;
    uint32_t lo;
    uint32_t hi;
    uint32_t *slot;
  };
  const U32Field ints[] = {
      {"poll_period_ms", 0, 600000, &s->poll_period_ms},
      {"response_timeout_ms", 0, 600000, &s->response_timeout_ms},
      {"freshness_ms", 0, 600000, &s->freshness_ms},
      {"settle_s", 0, 86400, &s->settle_s},
      {"ui_smoothing_ms", 0, 600000, &s->ui_smoothing_ms},
      {"cal_reminder_days", 0, 36500, &s->cal_reminder_days},
      {"cal_window_s", 0, 86400, &s->cal_window_s},
      {"cal_ec_immersion_s", 0, 86400, &s->cal_ec_immersion_s},
      {"cal_exit_settle_s", 0, 86400, &s->cal_exit_settle_s},
  };
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    bool handled = false;
    for (size_t i = 0; i < sizeof(ints) / sizeof(ints[0]); ++i) {
      if (strcmp(k, ints[i].name) == 0) {
        char field[48];
        snprintf(field, sizeof(field), "sensor.%s", k);
        if (!readUInt(v, ints[i].lo, ints[i].hi, ints[i].slot, field, e)) return false;
        handled = true;
        break;
      }
    }
    if (handled) continue;
    uint32_t u = 0;
    if (strcmp(k, "transceiver") == 0) {
      if (!v.is<const char *>() || !transceiverProfileFromName(v.as<const char *>(), &s->transceiver)) {
        return fail(e, "sensor.transceiver", "unconfirmed, auto_direction or manual_de_re");
      }
    } else if (strcmp(k, "tx_pin") == 0) {
      if (!readUInt(v, 0, 39, &u, "sensor.tx_pin", e)) return false;
      s->tx_pin = (uint8_t)u;
    } else if (strcmp(k, "rx_pin") == 0) {
      if (!readUInt(v, 0, 39, &u, "sensor.rx_pin", e)) return false;
      s->rx_pin = (uint8_t)u;
    } else if (strcmp(k, "de_pin") == 0) {
      if (v.isNull()) {
        s->de_pin = kSensorNoPin;
      } else {
        if (!readUInt(v, 0, 39, &u, "sensor.de_pin", e)) return false;
        s->de_pin = (uint8_t)u;
      }
    } else if (strcmp(k, "de_active_high") == 0) {
      if (!readBool(v, &s->de_active_high, "sensor.de_active_high", e)) return false;
    } else if (strcmp(k, "electrode") == 0) {
      if (!v.is<const char *>() || !electrodeProfileFromName(v.as<const char *>(), &s->electrode)) {
        return fail(e, "sensor.electrode", "unconfirmed, k0_1, k1 or k10");
      }
    } else if (strcmp(k, "extended_address") == 0) {
      if (!readBool(v, &s->extended_address, "sensor.extended_address", e)) return false;
    } else if (strcmp(k, "parity_capability") == 0) {
      if (!readBool(v, &s->parity_capability, "sensor.parity_capability", e)) return false;
    } else if (strcmp(k, "instrument_label") == 0) {
      if (!readText(v, s->instrument_label, sizeof(s->instrument_label), "sensor.instrument_label", e)) return false;
    } else if (strcmp(k, "read_retries") == 0) {
      if (!readUInt(v, 0, 255, &u, "sensor.read_retries", e)) return false;
      s->read_retries = (uint8_t)u;
    } else if (strcmp(k, "fail_cycles") == 0) {
      if (!readUInt(v, 0, 255, &u, "sensor.fail_cycles", e)) return false;
      s->fail_cycles = (uint8_t)u;
    } else if (strcmp(k, "ready_polls") == 0) {
      if (!readUInt(v, 0, 255, &u, "sensor.ready_polls", e)) return false;
      s->ready_polls = (uint8_t)u;
    } else if (strcmp(k, "median_window") == 0) {
      if (!readUInt(v, 0, 255, &u, "sensor.median_window", e)) return false;
      s->median_window = (uint8_t)u;
    } else if (strcmp(k, "cal_min_samples") == 0) {
      if (!readUInt(v, 0, 65535, &u, "sensor.cal_min_samples", e)) return false;
      s->cal_min_samples = (uint16_t)u;
    } else if (strcmp(k, "cal_ph_p2p") == 0) {
      if (!readScaledI32(v, 1000, &s->cal_ph_p2p_mph, "sensor.cal_ph_p2p", e, false)) return false;
    } else if (strcmp(k, "cal_temp_p2p_c") == 0) {
      if (!readScaledI32(v, 100, &s->cal_temp_p2p_cc, "sensor.cal_temp_p2p_c", e, false)) return false;
    } else if (strcmp(k, "cal_ph_verify") == 0) {
      if (!readScaledI32(v, 1000, &s->cal_ph_verify_mph, "sensor.cal_ph_verify", e, false)) return false;
    } else {
      return unknownKey(e, "sensor", k);
    }
  }
  return validateSensor(*s, e);
}

bool applyNetwork(JsonObjectConst in, NetworkConfig *n, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (isIgnoredKey(k)) continue;
    uint32_t u = 0;
    if (strcmp(k, "wifi_ssid") == 0) {
      if (!readText(v, n->wifi_ssid, sizeof(n->wifi_ssid), "network.wifi_ssid", e)) return false;
    } else if (strcmp(k, "hostname") == 0) {
      if (!readText(v, n->hostname, sizeof(n->hostname), "network.hostname", e)) return false;
    } else if (strcmp(k, "pc_logging_enabled") == 0) {
      if (!readBool(v, &n->pc_logging_enabled, "network.pc_logging_enabled", e)) return false;
    } else if (strcmp(k, "mqtt_host") == 0) {
      if (!readText(v, n->mqtt_host, sizeof(n->mqtt_host), "network.mqtt_host", e)) return false;
    } else if (strcmp(k, "mqtt_port") == 0) {
      if (!readUInt(v, 1, 65535, &u, "network.mqtt_port", e)) return false;
      n->mqtt_port = (uint16_t)u;
    } else if (strcmp(k, "mqtt_keepalive_s") == 0) {
      if (!readUInt(v, 10, 300, &u, "network.mqtt_keepalive_s", e)) return false;
      n->mqtt_keepalive_s = (uint16_t)u;
    } else if (strcmp(k, "heartbeat_s") == 0) {
      if (!readUInt(v, 5, 600, &u, "network.heartbeat_s", e)) return false;
      n->heartbeat_ms = u * 1000u;
    } else if (strcmp(k, "ntp_host") == 0) {
      if (!readText(v, n->ntp_host, sizeof(n->ntp_host), "network.ntp_host", e)) return false;
    } else if (strcmp(k, "timezone") == 0) {
      if (!readText(v, n->tz, sizeof(n->tz), "network.timezone", e)) return false;
    } else if (strcmp(k, "holdover_min") == 0) {
      if (!readUInt(v, 1, 1440, &u, "network.holdover_min", e)) return false;
      n->holdover_ms = u * 60000u;
    } else if (strcmp(k, "ap_ssid") == 0) {
      if (!readText(v, n->ap_ssid, sizeof(n->ap_ssid), "network.ap_ssid", e)) return false;
    } else if (strcmp(k, "rtc_enabled") == 0) {
      if (!readBool(v, &n->rtc_enabled, "network.rtc_enabled", e)) return false;
    } else if (strcmp(k, "machine_name") == 0) {
      // null returns to the MAC-derived default; an empty name is refused
      // (a machine is never shown nameless).
      if (v.isNull()) {
        n->machine_name[0] = '\0';
      } else {
        if (!readText(v, n->machine_name, sizeof(n->machine_name), "network.machine_name", e)) return false;
        if (n->machine_name[0] == '\0') return fail(e, "network.machine_name", "required");
      }
    } else if (strcmp(k, "location") == 0) {
      if (v.isNull()) {
        n->location[0] = '\0';
      } else if (!readText(v, n->location, sizeof(n->location), "network.location", e)) {
        return false;
      }
    } else {
      return unknownKey(e, "network", k);
    }
  }
  return validateNetwork(*n, e);
}

// A pin field: an integer GPIO number, or null for "none" where allowed.
bool readPin(JsonVariantConst v, uint8_t *out, bool nullable, const char *field, ValidationError *e) {
  if (v.isNull()) {
    if (!nullable) return fail(e, field, "required");
    *out = kTankNoPin;
    return true;
  }
  uint32_t u = 0;
  if (!readUInt(v, 0, 39, &u, field, e)) return false;
  *out = (uint8_t)u;
  return true;
}

// The references of a calibration, in any order: they are sorted by volume
// here and the complete set is validated with the tank (validateTankSet).
bool readTankCalibration(JsonVariantConst v, TankConfig *t, const char *pre, ValidationError *e) {
  char field[48];
  snprintf(field, sizeof(field), "%s.calibration", pre);
  if (v.isNull()) {
    t->cal.kind = kTankCalNone;
    t->cal.count = 0;
    t->cal.source = kTankSrcManual;
    t->cal.utc_ms = kNullI64;
    memset(t->cal.pts, 0, sizeof(t->cal.pts));
    return true;
  }
  JsonObjectConst o = v.as<JsonObjectConst>();
  if (o.isNull()) return fail(e, field, "an object {kind, points} or null");
  uint8_t kind = kTankCalNone;
  if (!tankCalKindFromName(o["kind"] | "", &kind) || kind == kTankCalNone) {
    return fail(e, field, "kind: two_point or table");
  }
  JsonArrayConst pts = o["points"].as<JsonArrayConst>();
  if (pts.isNull() || pts.size() < 2 || pts.size() > kTankCalPointsMax) {
    return fail(e, field, "points: 2 to 8 references");
  }
  if (t->source == kTankSrcManual) return fail(e, field, "choose the distance sensor before calibrating");
  TankCalibration c;
  memset(&c, 0, sizeof(c));
  c.kind = kind;
  c.source = t->source;
  c.utc_ms = kNullI64;
  for (JsonObjectConst p : pts) {
    if (c.count >= kTankCalPointsMax) break;
    uint32_t mm = 0;
    uint32_t ml = 0;
    if (!readUInt(p["distance_mm"], 1, 10000, &mm, field, e)) return false;
    if (!readScaledU32(p["volume_l"], 1000, &ml, field, e, false)) return false;
    uint8_t captured = 0;
    if (!p["captured"].isNull() && !readBool(p["captured"], &captured, field, e)) return false;
    TankCalPoint &q = c.pts[c.count++];
    q.distance_mm = (uint16_t)mm;
    q.volume_ml = ml;
    q.captured = captured;
  }
  // Sort by volume, ascending (at most eight: insertion sort).
  for (uint8_t i = 1; i < c.count; ++i) {
    const TankCalPoint x = c.pts[i];
    int j = i - 1;
    while (j >= 0 && c.pts[j].volume_ml > x.volume_ml) {
      c.pts[j + 1] = c.pts[j];
      --j;
    }
    c.pts[j + 1] = x;
  }
  if (!validateTankCalibration(c, t->capacity_ml, e, field)) return false;
  t->cal = c;
  return true;
}

bool applyOneTank(JsonObjectConst in, TankConfig *t, uint8_t id, ValidationError *e) {
  const char *pre = id == kTankReserve ? "tanks.reserve" : "tanks.solution";
  char field[48];
  JsonVariantConst cal_in;
  bool cal_given = false;
  bool invalidate = false;
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    snprintf(field, sizeof(field), "%s.%s", pre, k);
    uint32_t u = 0;
    if (isIgnoredKey(k) || strcmp(k, "id") == 0) continue;
    if (strcmp(k, "name") == 0) {
      if (!readText(v, t->name, sizeof(t->name), field, e)) return false;
    } else if (strcmp(k, "capacity_l") == 0) {
      if (!readScaledU32(v, 1000, &t->capacity_ml, field, e)) return false;
    } else if (strcmp(k, "source") == 0) {
      if (!tankSourceFromName(v | "", &t->source)) return fail(e, field, "manual, vl53l0x or hcsr04");
    } else if (strcmp(k, "manual_l") == 0) {
      // The solution tank's manual volume is the reservoir volume of the
      // control object (Réservoir -> « Volume actuel »), never a second copy.
      if (id == kTankSolution) return fail(e, field, "set the solution volume through control.reservoir_l");
      if (!readScaledU32(v, 1000, &t->manual_ml, field, e)) return false;
    } else if (strcmp(k, "xshut_pin") == 0) {
      if (!readPin(v, &t->xshut_pin, true, field, e)) return false;
    } else if (strcmp(k, "i2c_address") == 0) {
      if (!readUInt(v, 0x08, 0x77, &u, field, e)) return false;
      t->i2c_address = (uint8_t)u;
    } else if (strcmp(k, "trig_pin") == 0) {
      if (!readPin(v, &t->trig_pin, false, field, e)) return false;
    } else if (strcmp(k, "echo_pin") == 0) {
      if (!readPin(v, &t->echo_pin, false, field, e)) return false;
    } else if (strcmp(k, "period_ms") == 0) {
      if (!readUInt(v, 200, 10000, &t->period_ms, field, e)) return false;
    } else if (strcmp(k, "median_window") == 0) {
      if (!readUInt(v, 1, kTankMedianMax, &u, field, e)) return false;
      t->median_window = (uint8_t)u;
    } else if (strcmp(k, "stale_ms") == 0) {
      if (!readUInt(v, 1000, 60000, &t->stale_ms, field, e)) return false;
    } else if (strcmp(k, "stable_mm") == 0) {
      if (!readUInt(v, 1, 200, &u, field, e)) return false;
      t->stable_mm = (uint16_t)u;
    } else if (strcmp(k, "low_l") == 0) {
      if (!readScaledU32(v, 1000, &t->low_ml, field, e)) return false;
    } else if (strcmp(k, "high_l") == 0) {
      if (!readScaledU32(v, 1000, &t->high_ml, field, e)) return false;
    } else if (strcmp(k, "hysteresis_l") == 0) {
      if (!readScaledU32(v, 1000, &t->hysteresis_ml, field, e)) return false;
    } else if (strcmp(k, "alarm_delay_s") == 0) {
      if (!readUInt(v, 0, 3600, &t->alarm_delay_s, field, e)) return false;
    } else if (strcmp(k, "low_blocks_dosing") == 0) {
      if (id != kTankSolution) return fail(e, field, "only the solution tank takes part in dosing");
      if (!readBool(v, &t->low_blocks_dosing, field, e)) return false;
    } else if (strcmp(k, "calibration") == 0) {
      cal_in = v;
      cal_given = true;
    } else if (strcmp(k, "invalidate_calibration") == 0) {
      uint8_t b = 0;
      if (!readBool(v, &b, field, e)) return false;
      invalidate = b != 0;
    } else {
      return unknownKey(e, pre, k);
    }
  }
  // The calibration is applied after the source, so it is recorded against
  // the sensor the same request selected. Renaming the tank or changing its
  // pins never touches it; a different sensor leaves it stored but unusable
  // until the original sensor is selected again or a new one is saved.
  if (invalidate) {
    JsonVariantConst none;
    if (!readTankCalibration(none, t, pre, e)) return false;
  }
  if (cal_given && !readTankCalibration(cal_in, t, pre, e)) return false;
  return true;
}

bool applyTanks(JsonObjectConst in, ConfigBundle *c, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    if (isIgnoredKey(k) || strcmp(k, "bus") == 0) continue;
    uint8_t id = 0;
    if (!tankIdFromName(k, &id)) return unknownKey(e, "tanks", k);
    JsonObjectConst o = kv.value().as<JsonObjectConst>();
    if (o.isNull()) return fail(e, k, "must be an object");
    if (!applyOneTank(o, &c->tanks.tank[id], id, e)) return false;
  }
  return validateTankSet(c->tanks, c->sensor.de_pin, e);
}

}  // namespace

bool parseTimeOfDay(const char *s, uint16_t *minutes) {
  if (s == NULL || strlen(s) != 5 || s[2] != ':') return false;
  const int digits[4] = {0, 1, 3, 4};
  for (int d = 0; d < 4; ++d) {
    const char c = s[digits[d]];
    if (c < '0' || c > '9') return false;
  }
  const int h = (s[0] - '0') * 10 + (s[1] - '0');
  const int m = (s[3] - '0') * 10 + (s[4] - '0');
  if (h > 23 || m > 59) return false;
  *minutes = (uint16_t)(h * 60 + m);
  return true;
}

bool applyObjectJson(uint8_t object, JsonObjectConst in, ConfigBundle *target, ValidationError *e) {
  if (in.isNull()) return fail(e, configObjectName(object), "must be an object");
  switch (object) {
  case kObjProfile: return applyProfile(in, &target->profile, e);
  case kObjRecipe: return applyRecipeBook(in, &target->recipes, e);
  case kObjInstallation: return applyInstallation(in, &target->install, e);
  case kObjCalibration:
    // The analog calibration is an archive since the PHEC instrument replaced
    // the analog inputs. It is never edited and never applied.
    return fail(e, "calibration", "the analog calibration is archived and read-only; use the Capteur PHEC tab");
  case kObjTiming: return applyTiming(in, &target->timing, e);
  case kObjSchedule: return applySchedule(in, &target->schedule, e);
  case kObjControl: return applyControl(in, &target->control, e);
  case kObjNetwork: return applyNetwork(in, &target->network, e);
  case kObjSensor: return applySensor(in, &target->sensor, e);
  case kObjTanks: return applyTanks(in, target, e);
  default: return fail(e, "object", "unknown configuration object");
  }
}

bool applySecretsJson(JsonObjectConst in, SecretConfig *s, ValidationError *e) {
  for (JsonPairConst kv : in) {
    const char *k = kv.key().c_str();
    JsonVariantConst v = kv.value();
    if (!v.is<const char *>()) return fail(e, k, "must be a string");
    const char *val = v.as<const char *>();
    const size_t n = strlen(val);
    if (strcmp(k, "wifi_password") == 0) {
      if (n != 0 && (n < 8 || n > 63)) return fail(e, "wifi_password", "WPA2 passphrase must be 8-63 characters");
      if (!isPrintableAscii(val)) return fail(e, "wifi_password", "printable ASCII only");
      copyString(s->wifi_password, sizeof(s->wifi_password), val);
    } else if (strcmp(k, "mqtt_user") == 0) {
      if (n >= sizeof(s->mqtt_user) || !isPrintableAscii(val)) return fail(e, "mqtt_user", "printable ASCII, at most 32 characters");
      copyString(s->mqtt_user, sizeof(s->mqtt_user), val);
    } else if (strcmp(k, "mqtt_password") == 0) {
      if (n >= sizeof(s->mqtt_password) || !isPrintableAscii(val)) return fail(e, "mqtt_password", "printable ASCII, at most 64 characters");
      copyString(s->mqtt_password, sizeof(s->mqtt_password), val);
    } else if (strcmp(k, "ota_password") == 0) {
      if (n != 0 && (n < 12 || n >= sizeof(s->ota_password))) return fail(e, "ota_password", "must be 12-64 characters");
      if (!isPrintableAscii(val)) return fail(e, "ota_password", "printable ASCII only");
      copyString(s->ota_password, sizeof(s->ota_password), val);
    } else if (strcmp(k, "ap_password") == 0) {
      // Empty restores the MAC-derived default when the access point next starts.
      if (n != 0 && (n < 8 || n >= sizeof(s->ap_password))) return fail(e, "ap_password", "WPA2 key must be 8-16 characters");
      if (!isPrintableAscii(val)) return fail(e, "ap_password", "printable ASCII only");
      copyString(s->ap_password, sizeof(s->ap_password), val);
    } else {
      return fail(e, k, "unknown secret");
    }
  }
  return true;
}

}  // namespace hc
