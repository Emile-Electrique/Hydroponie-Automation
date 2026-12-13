// hc_migration.h -- the first boot on a configuration written by an older
// firmware: what can be carried over only with BOTH the configuration and the
// dose ledger in hand.
//
// decodeBundle() converts everything a stored configuration holds by itself.
// Two things also need the ledger:
//   * a format-1/2 configuration has no reservoir volume, but the session that
//     was active when the firmware changed recorded the volume its operator
//     entered;
//   * a format-1..3 ledger saved no post-dose waits, but its action ring says
//     when each loop last dosed.
// Nothing is invented. A value that still cannot be derived stays unset, its
// old figure stays retained for reference, and the loop that needs it reports
// the gap until the operator enters it.
//
// Format 8 adds one step for every older configuration that already had a
// sensor object: its wiring becomes the installed converter's when it was
// never confirmed or still held the superseded TX 18 / RX 23 proposal
// (hc_config.h). A different wiring an operator confirmed is kept and named.
//
// Pure: the caller loads both stores, runs this once before the controller
// starts, saves whatever it changed and keeps the report for the page.

#pragma once

#include <cstdint>

#include "hc_config.h"
#include "hc_json_writer.h"
#include "hc_ledger.h"

namespace hc {

enum MigrationReservoir : uint8_t {
  kMigResKept = 0,         // the configuration already held one (or none was needed)
  kMigResFromSession = 1,  // taken from the active session's recorded volume
  kMigResUnknown = 2,      // none anywhere: the operator enters it
};
const char *migrationReservoirName(uint8_t r);

enum MigrationPh : uint8_t {
  kMigPhNone = 0,       // nothing to carry over
  kMigPhConverted = 1,  // old absolute volume / reservoir volume = per-litre amount
  kMigPhRetained = 2,   // not convertible: old figure kept for reference, re-entry required
};
const char *migrationPhName(uint8_t p);

enum MigrationWiring : uint8_t {
  kMigWiringNone = 0,       // already the installed converter, or nothing stored
  kMigWiringInstalled = 1,  // unconfirmed or superseded wiring replaced by the installed one
  kMigWiringKept = 2,       // a different wiring an operator confirmed: kept
};
const char *migrationWiringName(uint8_t w);

struct MigrationReport {
  uint16_t config_from;       // stored configuration format; 0 = nothing was migrated
  uint16_t ledger_from;       // stored ledger format when older than the current one, else 0
  bool before_phec;           // the configuration predates the PHEC instrument
  uint8_t sensor_wiring;      // MigrationWiring
  uint8_t wiring_from_transceiver;  // the stored wiring, before the step
  uint8_t wiring_from_tx;
  uint8_t wiring_from_rx;
  uint8_t wiring_from_de;
  uint8_t reservoir;          // MigrationReservoir
  uint32_t reservoir_ml;      // in force afterwards, kUnsetU32 = unknown
  uint8_t ph_up;              // MigrationPh
  uint8_t ph_down;
  uint32_t ph_up_ul_per_l;    // converted amount, kUnsetU32 otherwise
  uint32_t ph_down_ul_per_l;
  uint32_t legacy_ph_up_ul;   // the old absolute figure, kUnsetU32 when none
  uint32_t legacy_ph_down_ul;
  bool circulation_choice;    // a retired circulation schedule awaits ON/OFF
  uint16_t legacy_circ_on_min;
  uint16_t legacy_circ_off_min;
  uint8_t waits_restored;     // post-dose waits rebuilt from the action ring (0..2)
  bool pump_rates_legacy;     // a pump delivers from a reconstructed rate, not a measurement
  bool tanks_from_reservoir;  // format < 9: the reservoir volume is now the solution tank's
  uint8_t waits_defaulted;    // bit per pump: unset mixing wait given the 5 min default
  bool session_ended;         // set by the caller when the controller ended a session
  bool config_changed;        // the configuration must be saved
  bool ledger_changed;        // the ledger must be saved
};

void migrationReportClear(MigrationReport *r);

// `config_from` / `ledger_from`: the formats the stores actually read (0 when
// nothing was stored). Changes are made in place; revisions are bumped for
// every configuration object that changed.
void completeMigration(ConfigBundle *cfg, LedgerState *ledger, uint16_t config_from, uint16_t ledger_from,
                       MigrationReport *out);

// The report as the page reads it, or JSON null when nothing was migrated.
void writeMigrationJson(JsonWriter &w, const MigrationReport &r);

}  // namespace hc
