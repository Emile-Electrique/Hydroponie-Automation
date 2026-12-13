// hc_migration.cpp -- see hc_migration.h.

#include "hc_migration.h"

#include <cstring>

#include "hc_types.h"
#include "hc_util.h"

namespace hc {

const char *migrationReservoirName(uint8_t r) {
  switch (r) {
  case kMigResKept: return "kept";
  case kMigResFromSession: return "from_active_session";
  case kMigResUnknown: return "unknown_enter_it";
  default: return "unknown";
  }
}

const char *migrationPhName(uint8_t p) {
  switch (p) {
  case kMigPhNone: return "nothing_to_migrate";
  case kMigPhConverted: return "converted_per_litre";
  case kMigPhRetained: return "retained_enter_per_litre";
  default: return "unknown";
  }
}

const char *migrationWiringName(uint8_t w) {
  switch (w) {
  case kMigWiringNone: return "already_installed";
  case kMigWiringInstalled: return "installed_converter";
  case kMigWiringKept: return "kept_confirmed_wiring";
  default: return "unknown";
  }
}

void migrationReportClear(MigrationReport *r) {
  memset(r, 0, sizeof(*r));
  r->reservoir_ml = kUnsetU32;
  r->ph_up_ul_per_l = kUnsetU32;
  r->ph_down_ul_per_l = kUnsetU32;
  r->legacy_ph_up_ul = kUnsetU32;
  r->legacy_ph_down_ul = kUnsetU32;
  r->legacy_circ_on_min = kUnsetU16;
  r->legacy_circ_off_min = kUnsetU16;
}

namespace {

// One pH bottle: an old absolute volume becomes a per-litre amount only with a
// known reservoir volume, and only when the result is a value the per-litre
// field accepts. Otherwise the old figure stays where it is.
uint8_t migratePh(uint32_t *legacy_ul, uint32_t *per_l, uint32_t reservoir_ml, uint32_t *converted_out) {
  if (!isSetU32(*legacy_ul)) return kMigPhNone;
  if (isSetU32(*per_l)) {
    // The operator already entered an amount: it wins, the reference goes.
    *legacy_ul = kUnsetU32;
    return kMigPhNone;
  }
  const uint32_t v = phPerLitre(*legacy_ul, reservoir_ml);
  if (!isSetU32(v)) return kMigPhRetained;
  *per_l = v;
  *converted_out = v;
  *legacy_ul = kUnsetU32;
  return kMigPhConverted;
}

// Whether a recorded action may have put liquid into the reservoir.
bool mayHaveDosed(const ActionEntry &e) {
  if (e.action_id == 0 || e.boot_seq == 0 || e.into_reservoir == 0) return false;
  switch (e.outcome) {
  case kOutIntent:
  case kOutCompleted:
  case kOutInterrupted:
  case kOutReconciled:
  case kOutUncertainReboot:
    return true;
  default:
    return false;  // refused or empty: the pump was never commanded ON
  }
}

bool later(const ActionEntry &a, const ActionEntry &b) {
  if (a.boot_seq != b.boot_seq) return a.boot_seq > b.boot_seq;
  return a.intent_mono_ms > b.intent_mono_ms;
}

// The newest dose of `loop` in the ring becomes that loop's wait, measured
// from when the pump stopped, with the wait the bottle has NOW (which the
// configuration migration already set to the longer of the retired timers).
// loopWaitRemainingMs() then serves it on this boot: exactly by the calendar
// when both clocks are known, otherwise in full again from boot -- later than
// it really ends, never earlier.
bool rebuildWait(const ConfigBundle &cfg, const LedgerState &l, uint8_t loop, LoopWait *out) {
  const ActionEntry *newest = NULL;
  for (uint8_t i = 0; i < l.ring_count; ++i) {
    const ActionEntry &e = l.ring[(l.ring_head + i) % kLedgerRing];
    if (!mayHaveDosed(e) || e.pump >= kPumpCount || pumpLoopForRole(e.role) != loop) continue;
    if (newest == NULL || later(e, *newest)) newest = &e;
  }
  if (newest == NULL) return false;
  const uint32_t wait_ms = cfg.install.pumps[newest->pump].post_dose_wait_ms;
  if (!isSetU32(wait_ms) || wait_ms == 0) return false;
  // An uncertain or unfinished action is taken to have run its full command.
  const uint32_t ran = isSetU32(newest->elapsed_ms) ? newest->elapsed_ms
                       : isSetU32(newest->commanded_ms) ? newest->commanded_ms : 0u;
  out->boot = newest->boot_seq;
  out->until_mono_ms = newest->intent_mono_ms + ran + wait_ms;
  out->until_utc_ms = newest->intent_utc_ms == kNullI64 ? kNullI64
                                                        : newest->intent_utc_ms + (int64_t)ran + (int64_t)wait_ms;
  out->total_ms = wait_ms;
  return true;
}

}  // namespace

void completeMigration(ConfigBundle *cfg, LedgerState *ledger, uint16_t config_from, uint16_t ledger_from,
                       MigrationReport *out) {
  migrationReportClear(out);
  // Everything below concerns a configuration from before the PHEC instrument.
  // A newer one (format 6 read by format 7, which only added the access
  // point's name) needs nothing carried over and is not reported as a
  // migration; the store still writes it once in the current format.
  const bool cfg_old = config_from >= 1 && config_from < kConfigFormatPhec;
  const bool ledger_old = ledger_from >= 1 && ledger_from < kLedgerFormatVersion;
  out->before_phec = cfg_old;
  out->ledger_from = ledger_old ? ledger_from : 0;
  bool install_changed = false;
  bool control_changed = false;
  bool sensor_changed = false;

  // 0. The sensor wiring of a configuration written before the installed
  //    converter was known. A pre-PHEC one decoded with the defaults, which
  //    already are the installed wiring.
  if (config_from >= 1 && config_from < kConfigFormatInstalledWiring) {
    SensorConfig &sn = cfg->sensor;
    out->wiring_from_transceiver = sn.transceiver;
    out->wiring_from_tx = sn.tx_pin;
    out->wiring_from_rx = sn.rx_pin;
    out->wiring_from_de = sn.de_pin;
    const bool superseded = sn.tx_pin == kSensorSupersededTxPin && sn.rx_pin == kSensorSupersededRxPin;
    if (sensorWiringIsInstalled(sn)) {
      out->sensor_wiring = kMigWiringNone;
    } else if (sn.transceiver == kXcvrUnconfirmed || superseded) {
      sensorApplyInstalledWiring(&sn);
      out->sensor_wiring = kMigWiringInstalled;
      sensor_changed = true;
    } else {
      out->sensor_wiring = kMigWiringKept;
    }
  }
  out->config_from = (cfg_old || out->sensor_wiring != kMigWiringNone) ? config_from : 0;

  if (cfg_old) {
    // 1. The reservoir volume. Formats 1 and 2 kept it only on the session.
    out->reservoir = kMigResKept;
    if (config_from <= 2 && !isSetU32(cfg->control.reservoir_ml)) {
      const BatchState &b = ledger->batch;
      if (b.active && b.volume_basis != kVolNone && b.volume_ml > 0 && b.volume_ml <= kMaxReservoirMl) {
        cfg->control.reservoir_ml = b.volume_ml;
        out->reservoir = kMigResFromSession;
        control_changed = true;
      } else {
        out->reservoir = kMigResUnknown;
      }
    }
    out->reservoir_ml = cfg->control.reservoir_ml;

    // 2. The pH corrections, converted with that volume or left retained.
    InstallationConfig &in = cfg->install;
    out->legacy_ph_up_ul = in.legacy_ph_up_pulse_ul;
    out->legacy_ph_down_ul = in.legacy_ph_down_pulse_ul;
    const uint32_t up_before = in.legacy_ph_up_pulse_ul;
    const uint32_t down_before = in.legacy_ph_down_pulse_ul;
    out->ph_up = migratePh(&in.legacy_ph_up_pulse_ul, &in.ph_up_ul_per_l, cfg->control.reservoir_ml,
                           &out->ph_up_ul_per_l);
    out->ph_down = migratePh(&in.legacy_ph_down_pulse_ul, &in.ph_down_ul_per_l, cfg->control.reservoir_ml,
                             &out->ph_down_ul_per_l);
    if (in.legacy_ph_up_pulse_ul != up_before || in.legacy_ph_down_pulse_ul != down_before) install_changed = true;

    // 3. What stays for the operator to decide.
    out->circulation_choice = cfg->schedule.legacy_circ_scheduled != 0;
    out->legacy_circ_on_min = cfg->schedule.legacy_circ_on_min;
    out->legacy_circ_off_min = cfg->schedule.legacy_circ_off_min;
    for (int i = 0; i < kPumpCount; ++i) {
      if (cfg->install.pumps[i].cal_legacy) out->pump_rates_legacy = true;
    }
  }

  // 3b. Format 9 (20-Nov brief). The single reservoir volume already is the
  //     solution tank's manual volume (control.reservoir_ml): nothing moves,
  //     and the water reserve starts manual with nothing entered. A mixing
  //     wait that was never configured receives the commissioning default
  //     once, so it no longer blocks the loop on a field few operators find;
  //     the page lists it for review. A configured value, zero included, is
  //     never touched.
  if (config_from >= 1 && config_from < kConfigFormatTanks) {
    out->tanks_from_reservoir = true;
    for (int i = 0; i < kPumpCount; ++i) {
      PumpConfig &p = cfg->install.pumps[i];
      if (isSetU32(p.post_dose_wait_ms)) continue;
      p.post_dose_wait_ms = kDefaultMixingWaitMs;
      out->waits_defaulted |= (uint8_t)(1u << i);
      install_changed = true;
    }
    if (out->config_from == 0) out->config_from = config_from;
    out->reservoir_ml = cfg->control.reservoir_ml;
  }

  // 4. Post-dose waits owed when the firmware changed.
  if (ledger_old) {
    for (uint8_t loop = kPumpLoopEc; loop <= kPumpLoopPh; ++loop) {
      if (ledger->loop_wait[loop].boot != 0) continue;  // a saved wait is never replaced
      if (rebuildWait(*cfg, *ledger, loop, &ledger->loop_wait[loop])) {
        ++out->waits_restored;
        out->ledger_changed = true;
      }
    }
  }

  if (install_changed) {
    cfg->install.revision++;
    cfg->config_revision++;
  }
  if (control_changed) {
    cfg->control.revision++;
    cfg->config_revision++;
  }
  if (sensor_changed) {
    cfg->sensor.revision++;
    cfg->config_revision++;
  }
  out->config_changed = install_changed || control_changed || sensor_changed;
}

namespace {

void writeWiring(JsonWriter &w, const char *key, uint8_t transceiver, uint8_t tx, uint8_t rx, uint8_t de) {
  w.key(key);
  w.beginObject();
  w.kvStr("transceiver", transceiverProfileName(transceiver));
  w.kvI64("tx_pin", tx);
  w.kvI64("rx_pin", rx);
  w.key("de_pin");
  if (de != kSensorNoPin) {
    w.valueI64(de);
  } else {
    w.valueNull();
  }
  w.endObject();
}

}  // namespace

void writeMigrationJson(JsonWriter &w, const MigrationReport &r) {
  if (r.config_from == 0 && r.ledger_from == 0) {
    w.valueNull();
    return;
  }
  w.beginObject();
  w.kvI64OrNull("from_config_format", r.config_from ? (int64_t)r.config_from : kNullI64);
  w.kvI64("to_config_format", kConfigFormatVersion);
  w.kvI64OrNull("from_ledger_format", r.ledger_from ? (int64_t)r.ledger_from : kNullI64);
  w.kvBool("session_ended", r.session_ended);
  w.kvStr("reservoir", migrationReservoirName(r.reservoir));
  w.kvBool("reservoir_to_solution_tank", r.tanks_from_reservoir);
  w.key("mixing_wait_defaulted");
  w.beginArray();
  for (int i = 0; i < kPumpCount; ++i) {
    if (r.waits_defaulted & (1u << i)) {
      char inst[8] = "pump-0";
      inst[5] = (char)('1' + i);
      w.valueStr(inst);
    }
  }
  w.endArray();
  w.kvFixedU32OrNull("mixing_wait_default_s", kDefaultMixingWaitMs, 3);
  w.kvFixedU32OrNull("reservoir_l", r.reservoir_ml, 3);
  const char *keys[2] = {"ph_up", "ph_down"};
  const uint8_t results[2] = {r.ph_up, r.ph_down};
  const uint32_t legacy[2] = {r.legacy_ph_up_ul, r.legacy_ph_down_ul};
  const uint32_t per_l[2] = {r.ph_up_ul_per_l, r.ph_down_ul_per_l};
  for (int i = 0; i < 2; ++i) {
    w.key(keys[i]);
    w.beginObject();
    w.kvStr("result", migrationPhName(results[i]));
    w.kvFixedU32OrNull("legacy_ml_per_correction", legacy[i], 3);
    w.kvFixedU32OrNull("ml_per_l", per_l[i], 3);
    w.endObject();
  }
  w.key("circulation");
  if (r.circulation_choice) {
    w.beginObject();
    w.kvStr("result", "schedule_retired_output_off_choose_on_or_off");
    writeTimeOfDay(w, "legacy_on", r.legacy_circ_on_min);
    writeTimeOfDay(w, "legacy_off", r.legacy_circ_off_min);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvI64("post_dose_waits_restored", r.waits_restored);
  w.kvBool("pump_rates_from_legacy", r.pump_rates_legacy);
  w.kvBool("before_phec", r.before_phec);
  w.kvStrOrNull("analog_calibration", r.before_phec ? "archived_read_only_unused" : "");
  w.key("sensor_wiring");
  if (r.sensor_wiring == kMigWiringNone) {
    w.valueNull();
  } else {
    w.beginObject();
    w.kvStr("result", migrationWiringName(r.sensor_wiring));
    writeWiring(w, "from", r.wiring_from_transceiver, r.wiring_from_tx, r.wiring_from_rx, r.wiring_from_de);
    if (r.sensor_wiring == kMigWiringInstalled) {
      writeWiring(w, "to", kXcvrAutoDirection, kSensorDefaultTxPin, kSensorDefaultRxPin, kSensorNoPin);
    }
    w.endObject();
  }
  w.endObject();
}

}  // namespace hc
