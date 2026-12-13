#include "phec_service.h"

#include <esp_random.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>

#include <cstdio>
#include <cstring>

#include "app_config.h"
#include "config_store.h"
#include "control_service.h"
#include "hc_json_writer.h"
#include "hc_sim.h"
#include "ledger_store.h"
#include "node_identity.h"
#include "rs485_transport.h"
#include "shared_state.h"
#include "time_service.h"

namespace phec {
namespace {

using hc::kUnsetI32;
using hc::kUnsetU32;

const char *kJournalKey = "phecj";
const uint32_t kLeaseMs = 60000;            // calibration page heartbeat expiry
const uint32_t kVerifyTimeoutMs = 600000;   // a post-command stable window must come within 10 min
const uint32_t kConfigRefreshMs = 60000;    // low-priority read of the actual settings
const uint32_t kBackoffStartMs = 2000;      // offline reconnect cadence: 2 s ... 10 s
const uint32_t kBackoffMaxMs = 10000;
const uint32_t kTraceWindowMs = 600000;     // raw tracing switches itself off after 10 min
const uint32_t kReportTestMaxMs = 60000;    // a reporting test captures at most one minute
const uint32_t kDiscoveryProbeMs = 200;     // per-probe deadline while scanning

inline uint64_t monoUs() { return (uint64_t)esp_timer_get_time(); }
inline uint64_t monoMs() { return monoUs() / 1000ull; }

SemaphoreHandle_t g_mutex = NULL;
TaskHandle_t g_task = NULL;

struct Lock {
  bool held;
  explicit Lock(uint32_t wait_ms = 200)
      : held(g_mutex != NULL && xSemaphoreTake(g_mutex, pdMS_TO_TICKS(wait_ms)) == pdTRUE) {}
  ~Lock() {
    if (held) xSemaphoreGive(g_mutex);
  }
};

// ---------------------------------------------------------------------------
//  State (written by the bus worker; readers take g_mutex)
// ---------------------------------------------------------------------------
hc::SensorConfig g_cfg;
uint32_t g_cfg_rev = 0xFFFFFFFFu;
hc::SensorJournal g_journal;
uint8_t g_journal_buf[hc::kSensorJournalEncodedMax];
hc::AcquisitionQuality g_q;

struct Observed {
  bool valid;
  uint16_t regs[hc::kPhecConfigRegisters];  // 0x0030..0x0033 as read
  uint64_t read_ms;
};
Observed g_observed;

struct Diag {
  uint32_t requests;
  uint32_t replies;
  uint32_t timeouts;
  uint32_t crc_errors;
  uint32_t wrong_address;
  uint32_t wrong_function;
  uint32_t wrong_length;
  uint32_t wrong_echo;
  uint32_t exceptions;
  uint32_t extra_bytes;
  uint32_t truncated;
  uint32_t uart_errors;
  uint32_t bus_errors;
  uint8_t last_exception;
  uint8_t last_status;
  uint32_t latency_last_us;
  uint32_t latency_max_us;
  uint64_t latency_sum_us;
  uint32_t latency_n;
  uint32_t polls_ok;
  uint32_t polls_failed;
  uint32_t reconnects;
  uint32_t config_reads;
  uint32_t transport_failures;
};
Diag g_d;

enum { kTraceMax = 20, kTraceBytes = 22 };
struct TraceEntry {
  uint32_t t_ms;
  uint8_t dir;  // 0 = request, 1 = reply, 2 = unsolicited
  uint8_t len;
  uint8_t b[kTraceBytes];
};
TraceEntry g_trace[kTraceMax];
uint8_t g_trace_head = 0;
uint8_t g_trace_count = 0;
bool g_trace_on = false;
uint64_t g_trace_until_ms = 0;

enum { kOpSlots = 8 };
struct Op {
  uint32_t id;
  uint8_t type;
  uint8_t state;
  char request_id[hc::kRequestIdMax];
  uint64_t body_hash;
  uint32_t value;
  uint8_t address;
  uint32_t baud;
  uint8_t parity;
  bool confirm;
  char note[24];
  int32_t uncertainty;
  uint64_t created_ms;
  uint64_t updated_ms;
  uint8_t tx_count;     // transmissions of THE write: never more than one
  int32_t old_v;        // old -> requested -> observed
  int32_t req_v;
  int32_t obs_v;
  char code[36];
  char detail[80];
};
Op g_ops[kOpSlots];
uint32_t g_next_op = 1;

struct Wizard {
  bool active;
  uint8_t kind;               // 1 = pH, 2 = EC
  uint8_t step[3];            // hc::CalResult per point (EC uses [0])
  int32_t before[3];
  int32_t after[3];
  int32_t temp[3];
  uint64_t immersed_ms;       // EC: when the electrode went into the standard
  bool verifying;
  uint8_t verify_point;
  uint32_t verify_op;
  uint64_t verify_since_ms;
  uint64_t lease_ms;
  bool lease_expired;
  bool restored;              // re-established after a reboot
  char note[24];
  int32_t uncertainty;
};
Wizard g_wiz;
hc::CalWindow g_win;

struct Found {
  uint8_t address;
  uint32_t baud;
};
struct Discovery {
  bool running;
  bool cancel;
  uint32_t op_id;
  uint8_t phase;      // 0 saved tuple, 1 factory tuple, 2 scan
  uint8_t baud_idx;
  uint16_t addr;
  uint16_t probes;
  uint16_t total;
  uint8_t found_n;
  Found found[4];
  uint32_t found_baud;
};
Discovery g_disc;

struct ReportTest {
  bool active;
  bool stop_requested;
  bool restore_failed;
  uint32_t seconds;
  uint64_t until_ms;
  uint16_t chunks;
  uint32_t bytes;
  uint32_t op_id;
};
ReportTest g_rt;

// A CRC-valid frame from the instrument (a reply or a Modbus exception) since
// the bus was opened with the current wiring: the only proof that TX/RX are
// the right way round and that the converter switches direction.
bool g_wiring_verified = false;

bool g_paused = false;         // measurement polling paused by a maintenance operation
uint64_t g_next_poll_ms = 0;
uint32_t g_backoff_ms = kBackoffStartMs;
bool g_was_offline = false;
bool g_need_config_read = true;
uint64_t g_last_config_ms = 0;
uint64_t g_last_publish_ms = 0;
bool g_journal_storage_ok = false;

#ifdef HYDRO_SIMULATION
hc::PlantSim g_sim;
portMUX_TYPE g_sim_mux = portMUX_INITIALIZER_UNLOCKED;
uint32_t g_sim_volume_ml = 40000;
uint16_t g_sim_cfg[hc::kPhecConfigRegisters] = {1, 0x9600, 0, 0};
#endif

// ---------------------------------------------------------------------------
//  Journal
// ---------------------------------------------------------------------------
void saveJournal() {
  const size_t n = hc::encodeSensorJournal(g_journal, g_journal_buf, sizeof(g_journal_buf));
  g_journal_storage_ok = n > 0 && g_ledger_store.saveBlob(kJournalKey, g_journal_buf, n);
  if (!g_journal_storage_ok) log_e("phec: sensor journal not stored");
}

void loadJournal() {
  hc::sensorJournalInit(&g_journal);
  size_t n = 0;
  if (g_ledger_store.loadBlob(kJournalKey, g_journal_buf, sizeof(g_journal_buf), &n) && n > 0) {
    hc::SensorJournal j;
    if (hc::decodeSensorJournal(g_journal_buf, n, &j)) {
      g_journal = j;
      g_journal_storage_ok = true;
      return;
    }
    log_e("phec: stored sensor journal unreadable; the documented factory tuple is used");
  }
  g_journal_storage_ok = g_ledger_store.available();
}

// ---------------------------------------------------------------------------
//  Trace
// ---------------------------------------------------------------------------
void traceAdd(uint8_t dir, const uint8_t *b, size_t n) {
  if (!g_trace_on) return;
  Lock lock(20);
  TraceEntry &t = g_trace[(g_trace_head + g_trace_count) % kTraceMax];
  if (g_trace_count == kTraceMax) {
    g_trace_head = (uint8_t)((g_trace_head + 1) % kTraceMax);
  } else {
    ++g_trace_count;
  }
  t.t_ms = (uint32_t)monoMs();
  t.dir = dir;
  t.len = (uint8_t)(n > 255 ? 255 : n);
  memcpy(t.b, b, n < kTraceBytes ? n : kTraceBytes);
}

// ---------------------------------------------------------------------------
//  Transport
// ---------------------------------------------------------------------------
#ifndef HYDRO_SIMULATION
rs485::Settings settingsFor(const hc::SerialTuple &t) {
  rs485::Settings s;
  s.tx_pin = g_cfg.tx_pin;
  s.rx_pin = g_cfg.rx_pin;
  s.de_pin = g_cfg.transceiver == hc::kXcvrManualDeRe ? g_cfg.de_pin : hc::kSensorNoPin;
  s.de_active_high = g_cfg.de_active_high != 0;
  s.baud = t.baud;
  s.parity = t.parity;
  return s;
}

#endif

bool openFor(const hc::SerialTuple &t) {
#ifdef HYDRO_SIMULATION
  (void)t;
  return true;
#else
  if (g_cfg.transceiver == hc::kXcvrUnconfirmed) {
    rs485::close();
    return false;
  }
  const bool ok = rs485::open(settingsFor(t));
  if (!ok) ++g_d.transport_failures;
  return ok;
#endif
}

bool busConfigured() { return g_cfg.transceiver != hc::kXcvrUnconfirmed; }

#ifndef HYDRO_SIMULATION
uint32_t recoveryMs() {
  const uint32_t us = hc::rtuFrameUs(hc::kRtuMaxFrame, g_journal.host.baud, g_journal.host.parity) +
                      2u * hc::rtuInterFrameUs(g_journal.host.baud, g_journal.host.parity);
  return us / 1000u + 2u;
}

#endif

#ifdef HYDRO_SIMULATION
// The simulation build has no bus: the plant model stands in for the
// instrument and answers exactly what a correct instrument would.
uint8_t simExchange(const hc::RtuRequest &req, hc::RtuReply *rep) {
  memset(rep, 0, sizeof(*rep));
  if (req.fc == hc::kFcWriteSingle) {
    if (req.reg >= hc::kPhecRegAddress && req.reg <= hc::kPhecRegReport) {
      g_sim_cfg[req.reg - hc::kPhecRegAddress] = req.value;
    }
    rep->status = hc::kRtuOk;
    rep->count = 1;
    rep->regs[0] = req.value;
    return hc::kRtuOk;
  }
  if (!req.vendor_query && req.addr != (uint8_t)g_sim_cfg[0]) return hc::kRtuTimeout;
  if (req.reg == hc::kPhecRegAddress) {
    rep->status = hc::kRtuOk;
    rep->count = (uint8_t)req.value;
    for (uint8_t i = 0; i < rep->count && i < hc::kPhecConfigRegisters; ++i) rep->regs[i] = g_sim_cfg[i];
    return hc::kRtuOk;
  }
  int32_t ph = 0, ec = 0;
  portENTER_CRITICAL(&g_sim_mux);
  g_sim.advance(monoMs());
  ph = g_sim.readPh();
  ec = g_sim.readEc();
  portEXIT_CRITICAL(&g_sim_mux);
  const hc::ElectrodeSpec *spec = hc::electrodeSpec(g_cfg.electrode);
  const int32_t scale = spec != NULL ? spec->raw_scale_centi : 100;
  const int32_t ec_raw = (int32_t)((int64_t)ec * 100 / scale);
  rep->status = hc::kRtuOk;
  rep->count = 5;
  rep->regs[0] = (uint16_t)(ph < 0 ? 0 : (ph + 5) / 10);
  rep->regs[1] = (uint16_t)(ec_raw < 0 ? 0 : (ec_raw > 65535 ? 65535 : ec_raw));
  rep->regs[2] = (uint16_t)(int16_t)(215 + (int16_t)(esp_random() % 5));
  rep->regs[3] = (uint16_t)(rep->regs[1] / 2);
  rep->regs[4] = (uint16_t)((uint32_t)rep->regs[1] * 65u / 100u);
  return hc::kRtuOk;
}
#endif

// One request/response transaction, validated against its own request and
// counted. Timeouts and malformed replies are followed by a bounded drain so
// a late reply can never be taken for the next request's.
uint8_t exchange(const hc::RtuRequest &req, hc::RtuReply *rep, uint32_t timeout_ms) {
  memset(rep, 0, sizeof(*rep));
  ++g_d.requests;
  traceAdd(0, req.frame, hc::kRtuRequestBytes);
  uint8_t st;
#ifdef HYDRO_SIMULATION
  (void)timeout_ms;
  vTaskDelay(pdMS_TO_TICKS(25));  // the 9600-baud exchange time, roughly
  st = simExchange(req, rep);
  if (st == hc::kRtuOk) {
    uint8_t fake[hc::kRtuMaxFrame];
    fake[0] = req.addr;
    fake[1] = req.fc;
    traceAdd(1, fake, 2);
  }
#else
  rs485::Exchange ex;
  rs485::transact(req, timeout_ms, &ex);
  if (ex.rx_len > 0) traceAdd(1, ex.rx, ex.rx_len);
  st = ex.status;
  if (st == hc::kRtuPending) {
    hc::rtuValidate(req, ex.rx, ex.rx_len, rep);
    st = rep->status == hc::kRtuPending ? (uint8_t)hc::kRtuTruncated : rep->status;
  }
  if (st == hc::kRtuOk || st == hc::kRtuException) {
    g_d.latency_last_us = ex.latency_us;
    if (ex.latency_us > g_d.latency_max_us) g_d.latency_max_us = ex.latency_us;
    g_d.latency_sum_us += ex.latency_us;
    ++g_d.latency_n;
  }
#endif
  rep->status = st;
  g_d.last_status = st;
  switch (st) {
  case hc::kRtuOk: ++g_d.replies; break;
  case hc::kRtuException:
    ++g_d.exceptions;
    g_d.last_exception = rep->exception;
    break;
  case hc::kRtuBadCrc: ++g_d.crc_errors; break;
  case hc::kRtuWrongAddress: ++g_d.wrong_address; break;
  case hc::kRtuWrongFunction: ++g_d.wrong_function; break;
  case hc::kRtuWrongByteCount: ++g_d.wrong_length; break;
  case hc::kRtuWrongEcho: ++g_d.wrong_echo; break;
  case hc::kRtuExtraBytes: ++g_d.extra_bytes; break;
  case hc::kRtuTimeout: ++g_d.timeouts; break;
  case hc::kRtuTruncated: ++g_d.truncated; break;
  case hc::kRtuUartError: ++g_d.uart_errors; break;
  default: ++g_d.bus_errors; break;
  }
#ifndef HYDRO_SIMULATION
  if (st != hc::kRtuOk && st != hc::kRtuException) rs485::drain(recoveryMs());
#endif
  if ((st == hc::kRtuOk || st == hc::kRtuException) && !g_wiring_verified) {
    g_wiring_verified = true;
    Serial.printf("PHEC: valid reply from address %u on TX GPIO%u / RX GPIO%u (%s): wiring verified\n",
                  (unsigned)req.addr, (unsigned)g_cfg.tx_pin, (unsigned)g_cfg.rx_pin,
                  hc::transceiverProfileName(g_cfg.transceiver));
  }
  return st;
}

uint8_t exchangeDefault(const hc::RtuRequest &req, hc::RtuReply *rep) {
  return exchange(req, rep, g_cfg.response_timeout_ms);
}

// ---------------------------------------------------------------------------
//  Maintenance ownership (through the controller, which refuses it while
//  anything doses)
// ---------------------------------------------------------------------------
void release() {
  char code[40];
  control::sensorMaintenance(hc::kMaintNone, code, sizeof(code), 1000);
}

bool acquire(uint8_t kind, char *code, size_t cap) {
  if (control::sensorMaintenance(kind, code, cap, 1000)) return true;
  // An answer that may still arrive late is undone, so the controller never
  // keeps an instrument nobody is using.
  if (strcmp(code, "controller_timeout") == 0) release();
  return false;
}

// ---------------------------------------------------------------------------
//  Publication
// ---------------------------------------------------------------------------
void publish(bool new_sample) {
  const uint64_t now_ms = monoMs();
  const uint8_t ph_gate = g_q.gate(false, now_ms);
  const uint8_t ec_gate = g_q.gate(true, now_ms);
  const hc::PhecMeasurement &m = g_q.last();
  if (g_state.lock(20)) {
    PhecSnap &p = g_state.mut().phec;
    p.simulated = app::kSimulation;
    p.link = g_q.link();
    p.measurement = g_q.state(now_ms);
    p.ph_gate = ph_gate;
    p.ec_gate = ec_gate;
    p.maintenance = g_q.maintenance();
    p.profile = g_cfg.electrode;
    p.seq = g_q.seq();
    p.rx_mono_us = g_q.haveSample() ? g_q.lastValidMs() * 1000ull : 0;
    p.boundaries = g_q.boundaries();
    for (int i = 0; i < hc::kPhecChannels; ++i) {
      p.raw[i] = m.raw[i];
      p.value[i] = m.value[i];
      p.decoded[i] = m.decoded[i];
      p.quality[i] = m.quality[i];
    }
    p.saturated = m.ec_saturated;
    p.ph_control = g_q.phControl();
    p.ec_control_uscm = g_q.ecControlUscm();
    p.poll_period_ms = g_cfg.poll_period_ms;
    p.freshness_ms = g_cfg.freshness_ms;
    p.polls_ok = g_d.polls_ok;
    p.polls_failed = g_d.polls_failed;
    p.sensor_rev = g_journal.revision;
    p.calibration_rev = g_journal.calibration_revision;
    p.reporting_verified = g_q.reportingVerified();
    p.outcome_unknown = g_q.outcomeUnknown();
    p.settle_until_us = g_q.settleUntil() * 1000ull;
    p.good = g_q.consecutiveGood();
    p.failed = g_q.consecutiveFailed();
    p.wiring_confirmed = busConfigured();
    p.ui_smoothing_ms = g_cfg.ui_smoothing_ms;
    g_state.unlock();
  }
  hc::Observation o;
  hc::observationClear(&o);
  o.seq = g_q.seq();
  o.new_sample = new_sample;
  o.link = g_q.link();
  o.measurement = g_q.state(now_ms);
  o.ph_gate = ph_gate;
  o.ec_gate = ec_gate;
  const uint64_t at = g_q.lastValidMs();
  o.ph.mono_ms = at;
  o.ec.mono_ms = at;
  o.temp.mono_ms = at;
  if (ph_gate == hc::kGateReady && g_q.phControl() != kUnsetI32) {
    o.ph.quality = hc::kQualOk;
    o.ph.value = g_q.phControl();
  } else {
    o.ph.quality = m.quality[hc::kPhecPh] == hc::kQualOk ? (uint8_t)hc::kQualNotAcquired : m.quality[hc::kPhecPh];
  }
  if (ec_gate == hc::kGateReady && g_q.ecControlUscm() != kUnsetI32) {
    o.ec.quality = hc::kQualOk;
    o.ec.value = g_q.ecControlUscm();
  } else {
    o.ec.quality = m.quality[hc::kPhecEc] == hc::kQualOk ? (uint8_t)hc::kQualNotAcquired : m.quality[hc::kPhecEc];
  }
  o.temp.quality = m.quality[hc::kPhecTemp];
  o.temp.value = m.value[hc::kPhecTemp];
  o.published_us = monoUs();
  control::postObservation(o);
  g_last_publish_ms = now_ms;
}

// ---------------------------------------------------------------------------
//  Configuration adoption
// ---------------------------------------------------------------------------
bool sameWiring(const hc::SensorConfig &a, const hc::SensorConfig &b) {
  return a.transceiver == b.transceiver && a.tx_pin == b.tx_pin && a.rx_pin == b.rx_pin && a.de_pin == b.de_pin &&
         a.de_active_high == b.de_active_high;
}

void adoptConfig(bool first) {
  const uint32_t rev = g_config.revision();
  if (!first && rev == g_cfg_rev) return;
  hc::SensorConfig next;
  uint32_t next_rev = 0;
  g_config.getSensor(&next, &next_rev);
  g_cfg_rev = next_rev;
  const hc::SensorConfig prev = g_cfg;
  {
    Lock lock;
    g_cfg = next;
  }
  hc::QualityParams p;
  hc::qualityParamsFrom(g_cfg, &p);
  const uint64_t now = monoMs();
  if (g_q.configure(p, now)) g_need_config_read = true;
  if (first || !sameWiring(prev, g_cfg)) {
    // New wiring: the bus is (re)opened only once the operator confirmed it,
    // and only a valid reply on it verifies it again.
    g_wiring_verified = false;
    if (busConfigured()) {
      openFor(g_journal.host);
      g_q.restart(now, g_cfg.settle_s * 1000u);
      g_q.setReportingVerified(false);
      g_need_config_read = true;
      g_next_poll_ms = now;
    } else {
#ifndef HYDRO_SIMULATION
      rs485::close();
#endif
    }
  }
}

// ---------------------------------------------------------------------------
//  Polling
// ---------------------------------------------------------------------------
bool readConfigRegisters(uint16_t out[hc::kPhecConfigRegisters], uint8_t *status) {
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeRead(&req, g_journal.host.address, hc::kPhecRegAddress, hc::kPhecConfigRegisters);
  uint8_t st = exchangeDefault(req, &rep);
  if (st == hc::kRtuException) {
    // Some instruments refuse a block read here: read the four one by one.
    for (uint8_t i = 0; i < hc::kPhecConfigRegisters; ++i) {
      hc::rtuMakeRead(&req, g_journal.host.address, (uint16_t)(hc::kPhecRegAddress + i), 1);
      st = exchangeDefault(req, &rep);
      if (st != hc::kRtuOk) break;
      out[i] = rep.regs[0];
    }
  } else if (st == hc::kRtuOk) {
    for (uint8_t i = 0; i < hc::kPhecConfigRegisters; ++i) out[i] = rep.regs[i];
  }
  *status = st;
  return st == hc::kRtuOk;
}

bool readConfig() {
  uint16_t regs[hc::kPhecConfigRegisters];
  uint8_t st = 0;
  const bool ok = readConfigRegisters(regs, &st);
  if (ok) {
    Lock lock;
    g_observed.valid = true;
    memcpy(g_observed.regs, regs, sizeof(regs));
    g_observed.read_ms = monoMs();
    ++g_d.config_reads;
    // Production polling requires active reporting OFF, observed.
    g_q.setReportingVerified(regs[3] == 0);
  }
  g_last_config_ms = monoMs();
  g_need_config_read = !ok;
  return ok;
}

void noteWorkingTuple() {
  if (g_journal.host_confirmed && g_journal.lkw_valid && hc::serialTupleEqual(g_journal.lkw, g_journal.host)) return;
  Lock lock;
  g_journal.host_confirmed = 1;
  g_journal.lkw = g_journal.host;
  g_journal.lkw_valid = 1;
  saveJournal();
}

void pollOnce() {
  const uint64_t now = monoMs();
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeRead(&req, g_journal.host.address, hc::kPhecRegPh, hc::kPhecChannels);
  uint8_t st = exchangeDefault(req, &rep);
  for (uint8_t r = 0; st != hc::kRtuOk && r < g_cfg.read_retries; ++r) st = exchangeDefault(req, &rep);
  if (st == hc::kRtuOk) {
    ++g_d.polls_ok;
    const bool reconnect = g_was_offline;
    g_q.onSuccess(rep.regs, monoMs());
    if (reconnect) {
      // Back from offline: settle and requalify, and read the settings again.
      ++g_d.reconnects;
      g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
      g_q.setReportingVerified(false);
      g_need_config_read = true;
    }
    g_was_offline = false;
    g_backoff_ms = kBackoffStartMs;
    noteWorkingTuple();
    if (g_wiz.active) {
      const hc::PhecMeasurement &m = g_q.last();
      const uint8_t ch = g_wiz.kind == 1 ? hc::kPhecPh : hc::kPhecEc;
      if (m.quality[ch] == hc::kQualOk && m.quality[hc::kPhecTemp] == hc::kQualOk) {
        g_win.push(monoMs(), m.value[ch], m.value[hc::kPhecTemp]);
      } else {
        g_win.reset();
      }
    }
  } else {
    ++g_d.polls_failed;
    g_q.onFailure(monoMs());
    if (g_wiz.active) g_win.reset();
    if (g_q.link() == hc::kLinkOffline) {
      if (g_was_offline && g_backoff_ms < kBackoffMaxMs) {
        g_backoff_ms = g_backoff_ms * 2u > kBackoffMaxMs ? kBackoffMaxMs : g_backoff_ms * 2u;
      }
      g_was_offline = true;
    }
  }
  (void)now;
  publish(st == hc::kRtuOk);
}

// ---------------------------------------------------------------------------
//  Operations
// ---------------------------------------------------------------------------
Op *findOp(uint32_t id) {
  for (int i = 0; i < kOpSlots; ++i) {
    if (g_ops[i].id == id) return &g_ops[i];
  }
  return NULL;
}

void setOp(Op &op, uint8_t state, const char *code, const char *detail) {
  Lock lock;
  op.state = state;
  op.updated_ms = monoMs();
  if (code != NULL) hc::copyString(op.code, sizeof(op.code), code);
  if (detail != NULL) hc::copyString(op.detail, sizeof(op.detail), detail);
}

Op *nextQueued() {
  Op *best = NULL;
  for (int i = 0; i < kOpSlots; ++i) {
    Op &o = g_ops[i];
    if (o.id != 0 && o.state == hc::kSopQueued && (best == NULL || o.id < best->id)) best = &o;
  }
  return best;
}

int64_t utcNow() { return g_time.utcForMono(monoUs()); }

void addCalRecord(uint8_t kind, uint8_t point, uint8_t result, int32_t reference, int32_t before, int32_t after,
                  int32_t temp) {
  hc::CalRecord r;
  memset(&r, 0, sizeof(r));
  r.kind = kind;
  r.point = point;
  r.result = result;
  r.reference = reference;
  r.before = before;
  r.after = after;
  r.temp_cc = temp;
  // The controller's own time of record, never a date read from the
  // instrument; without a valid clock, boot and monotonic evidence only.
  r.utc_ms = utcNow();
  r.boot_seq = g_identity.boot_seq;
  r.mono_s = (uint32_t)(monoMs() / 1000ull);
  r.calibration_revision = g_journal.calibration_revision;
  hc::copyString(r.note, sizeof(r.note), g_wiz.note);
  hc::sensorJournalAddRecord(&g_journal, r);
}

void updateLastCalRecord(uint8_t kind, uint8_t point, uint8_t result, int32_t after) {
  for (int i = (int)g_journal.history_count - 1; i >= 0; --i) {
    hc::CalRecord &r = g_journal.history[i];
    if (r.kind == kind && r.point == point) {
      r.result = result;
      r.after = after;
      return;
    }
  }
}

int32_t calReference(uint8_t kind, uint8_t point) {
  if (kind == 1) return hc::phecPhStandardMph(point);
  const hc::ElectrodeSpec *spec = hc::electrodeSpec(g_cfg.electrode);
  return spec != NULL ? spec->standard_cuscm : kUnsetI32;
}

hc::CalWindow::Result calStability(uint64_t now) {
  const uint32_t window_ms = g_cfg.cal_window_s * 1000u;
  if (g_wiz.kind == 1) {
    return g_win.evaluate(now, window_ms, g_cfg.cal_min_samples, g_cfg.cal_ph_p2p_mph, g_cfg.cal_temp_p2p_cc);
  }
  const hc::ElectrodeSpec *spec = hc::electrodeSpec(g_cfg.electrode);
  hc::CalWindow::Result first = g_win.evaluate(now, window_ms, g_cfg.cal_min_samples, 0x7FFFFFFF, g_cfg.cal_temp_p2p_cc);
  if (spec == NULL || first.samples == 0) {
    first.stable = false;
    return first;
  }
  const int32_t limit = hc::ecStabilityLimitCuscm(*spec, first.mean);
  return g_win.evaluate(now, window_ms, g_cfg.cal_min_samples, limit, g_cfg.cal_temp_p2p_cc);
}

// ---- address / baud / parity: one parameter per operation --------------------
void runSerialChange(Op &op) {
  char code[40];
  if (!acquire(hc::kMaintCommunication, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  g_q.setMaintenance(hc::kMaintCommunication);
  publish(false);
  const hc::SerialTuple old_t = g_journal.host;
  hc::SerialTuple new_t = old_t;
  uint16_t reg = 0, value = 0;
  uint8_t pend = hc::kPendNone;
  if (op.type == hc::kSopSetAddress) {
    reg = hc::kPhecRegAddress;
    value = (uint16_t)op.value;
    new_t.address = (uint8_t)op.value;
    pend = hc::kPendAddress;
  } else if (op.type == hc::kSopSetBaud) {
    reg = hc::kPhecRegBaud;
    hc::phecBaudCode(op.value, &value);
    new_t.baud = op.value;
    pend = hc::kPendBaud;
  } else {
    reg = hc::kPhecRegParity;
    value = (uint16_t)op.value;
    new_t.parity = (uint8_t)op.value;
    pend = hc::kPendParity;
  }
  {
    Lock lock;
    op.old_v = op.type == hc::kSopSetAddress ? old_t.address : (op.type == hc::kSopSetBaud ? (int32_t)old_t.baud : old_t.parity);
    op.req_v = (int32_t)op.value;
    // The journal records the uncertainty BEFORE anything is sent: a reboot in
    // the middle cannot erase it and silently replay the write.
    g_journal.pending_kind = pend;
    g_journal.pending_state = hc::kSopRunning;
    g_journal.pending_old = old_t;
    g_journal.pending_new = new_t;
    g_journal.pending_value = value;
    g_journal.pending_op_id = op.id;
    g_journal.pending_boot = g_identity.boot_seq;
    saveJournal();
  }
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeWrite(&req, old_t.address, reg, value);
  op.tx_count = 1;
  const uint8_t st = exchangeDefault(req, &rep);
  const bool echoed = st == hc::kRtuOk;
  if (st == hc::kRtuException) {
    // A definite refusal: nothing changed in the instrument.
    Lock lock;
    g_journal.pending_kind = hc::kPendNone;
    saveJournal();
  } else {
    if (echoed) setOp(op, hc::kSopAcknowledged, "write_acknowledged", "verifying with the requested settings");
    // Device turnaround, then the host follows the requested tuple and checks
    // with read-only requests. A missing echo alone is not a failure.
    vTaskDelay(pdMS_TO_TICKS(250));
    hc::SerialTuple confirmed = old_t;
    bool verified = false;
    uint16_t regs[hc::kPhecConfigRegisters];
    uint8_t rst = 0;
    g_journal.host = new_t;
    if (new_t.baud != old_t.baud || new_t.parity != old_t.parity) openFor(new_t);
    if (readConfigRegisters(regs, &rst) && regs[reg - hc::kPhecRegAddress] == value) {
      verified = true;
      confirmed = new_t;
      op.obs_v = op.type == hc::kSopSetBaud ? (int32_t)new_t.baud : (int32_t)regs[reg - hc::kPhecRegAddress];
    } else {
      // The old tuple, the only explicitly expected alternative. No second write.
      g_journal.host = old_t;
      openFor(old_t);
      if (readConfigRegisters(regs, &rst)) {
        confirmed = old_t;
        op.obs_v = op.type == hc::kSopSetBaud ? (int32_t)old_t.baud : (int32_t)regs[reg - hc::kPhecRegAddress];
      } else {
        confirmed.address = 0;  // neither tuple answers
      }
    }
    Lock lock;
    if (verified) {
      g_journal.host = new_t;
      g_journal.host_confirmed = 1;
      g_journal.lkw = new_t;
      g_journal.lkw_valid = 1;
      g_journal.pending_kind = hc::kPendNone;
      ++g_journal.revision;
      saveJournal();
      g_observed.valid = true;
      memcpy(g_observed.regs, regs, sizeof(regs));
      g_observed.read_ms = monoMs();
    } else if (confirmed.address != 0) {
      g_journal.host = old_t;
      g_journal.pending_kind = hc::kPendNone;
      saveJournal();
    } else {
      // Neither tuple can be established: the truth is unknown, and dosing
      // stays inhibited until discovery or an explicit decision resolves it.
      g_journal.host = old_t;
      g_journal.pending_state = hc::kSopOutcomeUnknown;
      g_journal.unknown_kind = 3;
      saveJournal();
      g_q.setOutcomeUnknown(true);
    }
  }
  if (!echoed && st != hc::kRtuException) openFor(g_journal.host);
  g_q.setMaintenance(hc::kMaintNone);
  g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
  g_q.setReportingVerified(false);
  g_need_config_read = true;
  g_paused = false;
  release();
  if (st == hc::kRtuException) {
    char d[112];
    snprintf(d, sizeof(d), "Modbus exception %u: the instrument refused the write", (unsigned)rep.exception);
    return setOp(op, hc::kSopFailed, "modbus_exception", d);
  }
  if (hc::serialTupleEqual(g_journal.host, new_t)) {
    return setOp(op, hc::kSopVerified, "verified", "readback agrees with the requested setting");
  }
  if (g_q.outcomeUnknown()) {
    return setOp(op, hc::kSopOutcomeUnknown, "outcome_unknown",
                 "neither the old nor the requested settings answer; run discovery or decide explicitly");
  }
  setOp(op, hc::kSopFailed, echoed ? "not_applied" : "no_acknowledgement",
        "the instrument still answers with the previous settings");
}

// ---- reporting interval ---------------------------------------------------
bool writeVerified(uint16_t reg, uint16_t value, Op &op, uint8_t *status) {
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeWrite(&req, g_journal.host.address, reg, value);
  op.tx_count = 1;
  uint8_t st = exchangeDefault(req, &rep);
  *status = st;
  if (st == hc::kRtuOk) setOp(op, hc::kSopAcknowledged, "write_acknowledged", NULL);
  if (st == hc::kRtuException) return false;
  // Readback is the verification, whatever happened to the echo.
  hc::rtuMakeRead(&req, g_journal.host.address, reg, 1);
  const uint8_t rst = exchangeDefault(req, &rep);
  if (rst != hc::kRtuOk) return false;
  op.obs_v = rep.regs[0];
  if (reg == hc::kPhecRegReport) {
    Lock lock;
    g_observed.regs[3] = rep.regs[0];
    g_observed.read_ms = monoMs();
  }
  return rep.regs[0] == value;
}

void runDisableReporting(Op &op) {
  char code[40];
  if (!acquire(hc::kMaintCommunication, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  op.old_v = g_observed.valid ? g_observed.regs[3] : -1;
  op.req_v = 0;
  uint8_t st = 0;
  const bool ok = writeVerified(hc::kPhecRegReport, 0, op, &st);
  g_q.setReportingVerified(ok);
  g_paused = false;
  release();
  if (ok) {
    Lock lock;
    ++g_journal.revision;
    saveJournal();
  }
  if (ok) return setOp(op, hc::kSopVerified, "reporting_disabled_verified", "register 0x0033 reads 0");
  setOp(op, st == hc::kRtuOk ? hc::kSopFailed : hc::kSopOutcomeUnknown, "reporting_not_verified",
        "register 0x0033 could not be read back as 0");
}

void runReportingTestStart(Op &op) {
  char code[40];
  if (!acquire(hc::kMaintReportingTest, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  g_q.setMaintenance(hc::kMaintReportingTest);
  publish(false);
  op.old_v = 0;
  op.req_v = (int32_t)op.value;
  uint8_t st = 0;
  const bool ok = writeVerified(hc::kPhecRegReport, (uint16_t)op.value, op, &st);
  if (!ok) {
    // Restore what can be restored and leave nothing half-enabled.
    uint8_t rst = 0;
    Op tmp;
    memset(&tmp, 0, sizeof(tmp));
    const bool restored = writeVerified(hc::kPhecRegReport, 0, tmp, &rst);
    g_q.setReportingVerified(restored);
    g_q.setMaintenance(restored ? hc::kMaintNone : hc::kMaintReportingTest);
    g_paused = !restored;
    if (restored) release();
    return setOp(op, hc::kSopFailed, "reporting_test_not_started", restored ? NULL : "restore of 0 not verified");
  }
  {
    Lock lock;
    g_rt.active = true;
    g_rt.stop_requested = false;
    g_rt.restore_failed = false;
    g_rt.seconds = op.value;
    g_rt.until_ms = monoMs() + kReportTestMaxMs;
    g_rt.chunks = 0;
    g_rt.bytes = 0;
    g_rt.op_id = op.id;
    g_trace_on = true;
    g_trace_until_ms = monoMs() + kTraceWindowMs;
  }
  setOp(op, hc::kSopVerified, "reporting_test_running",
        "dosing disabled, polling paused; raw frames are captured without interpretation");
}

void finishReportingTest(Op *op) {
  uint8_t st = 0;
  Op tmp;
  memset(&tmp, 0, sizeof(tmp));
  const bool restored = writeVerified(hc::kPhecRegReport, 0, op != NULL ? *op : tmp, &st);
  {
    Lock lock;
    if (restored) {
      g_rt.active = false;
      g_rt.restore_failed = false;
      ++g_journal.revision;
      saveJournal();
    } else {
      // Never declare the bus ready: stay in maintenance until 0 is verified.
      g_rt.restore_failed = true;
      g_rt.stop_requested = false;
    }
    if (op != NULL) {
      op->state = restored ? hc::kSopVerified : hc::kSopFailed;
      op->updated_ms = monoMs();
      hc::copyString(op->code, sizeof(op->code), restored ? "reporting_disabled_verified" : "restore_not_verified");
    }
  }
  if (restored) {
    g_q.setReportingVerified(true);
    g_q.setMaintenance(hc::kMaintNone);
    g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
    g_paused = false;
    release();
  }
}

void stepReportingTest() {
  if (!g_rt.active) return;
  if (!g_rt.restore_failed) {
#ifndef HYDRO_SIMULATION
    uint8_t buf[48];
    const size_t n = rs485::listen(buf, sizeof(buf), 200);
    if (n > 0) {
      traceAdd(2, buf, n);
      Lock lock;
      ++g_rt.chunks;
      g_rt.bytes += (uint32_t)n;
    }
#else
    vTaskDelay(pdMS_TO_TICKS(200));
#endif
  }
  if (g_rt.stop_requested || (!g_rt.restore_failed && monoMs() >= g_rt.until_ms)) {
    Op *op = NULL;
    for (int i = 0; i < kOpSlots; ++i) {
      if (g_ops[i].id != 0 && g_ops[i].type == hc::kSopReportingTestStop && g_ops[i].state == hc::kSopRunning) {
        op = &g_ops[i];
      }
    }
    finishReportingTest(op);
  }
}

// ---- calibration ----------------------------------------------------------
void runCalBegin(Op &op) {
  const uint8_t kind = op.value == 2 ? 2 : 1;
  if (kind == 2 && hc::electrodeSpec(g_cfg.electrode) == NULL) {
    return setOp(op, hc::kSopFailed, "electrode_profile_unconfirmed",
                 "the EC standard depends on the confirmed electrode constant");
  }
  if (g_wiz.active) {
    if (g_wiz.kind == kind) return setOp(op, hc::kSopVerified, "calibration_already_open", NULL);
    return setOp(op, hc::kSopFailed, "other_calibration_open", NULL);
  }
  char code[40];
  const uint8_t mk = kind == 1 ? hc::kMaintCalibrationPh : hc::kMaintCalibrationEc;
  if (!acquire(mk, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  {
    Lock lock;
    memset(&g_wiz, 0, sizeof(g_wiz));
    g_wiz.active = true;
    g_wiz.kind = kind;
    for (int i = 0; i < 3; ++i) {
      g_wiz.before[i] = kUnsetI32;
      g_wiz.after[i] = kUnsetI32;
      g_wiz.temp[i] = kUnsetI32;
    }
    g_wiz.lease_ms = monoMs();
    g_wiz.uncertainty = op.uncertainty;
    hc::copyString(g_wiz.note, sizeof(g_wiz.note), op.note);
    g_win.reset();
    g_journal.maint_kind = mk;
    g_journal.maint_boot = g_identity.boot_seq;
    memset(g_journal.maint_steps, 0, sizeof(g_journal.maint_steps));
    saveJournal();
  }
  g_q.setMaintenance(mk);
  publish(false);
  setOp(op, hc::kSopVerified, "calibration_started", "dosing blocked; live readings continue for the wizard");
}

void runCalImmersed(Op &op) {
  if (!g_wiz.active || g_wiz.kind != 2) return setOp(op, hc::kSopFailed, "ec_calibration_not_open", NULL);
  {
    Lock lock;
    g_wiz.immersed_ms = monoMs();
    g_win.reset();
  }
  setOp(op, hc::kSopVerified, "immersion_recorded", NULL);
}

void runCalPoint(Op &op) {
  if (!g_wiz.active) return setOp(op, hc::kSopFailed, "calibration_not_open", NULL);
  if (g_wiz.lease_expired) return setOp(op, hc::kSopCancelled, "lease_expired", NULL);
  const uint8_t kind = g_wiz.kind;
  const uint8_t point = kind == 1 ? (uint8_t)op.value : 0;
  if (kind == 1 && (point < 1 || point > 3)) return setOp(op, hc::kSopFailed, "invalid_point", NULL);
  if (g_wiz.verifying) return setOp(op, hc::kSopFailed, "verification_in_progress", NULL);
  const uint64_t now = monoMs();
  if (kind == 2) {
    const uint64_t wait_ms = (uint64_t)g_cfg.cal_ec_immersion_s * 1000ull;
    if (g_wiz.immersed_ms == 0) return setOp(op, hc::kSopFailed, "immersion_not_confirmed", NULL);
    if (now - g_wiz.immersed_ms < wait_ms) {
      char d[112];
      snprintf(d, sizeof(d), "wait %lu s more after immersion", (unsigned long)((wait_ms - (now - g_wiz.immersed_ms)) / 1000ull + 1));
      return setOp(op, hc::kSopFailed, "immersion_wait", d);
    }
  }
  const hc::CalWindow::Result r = calStability(now);
  if (!r.stable) {
    char d[112];
    snprintf(d, sizeof(d), "%u samples over %lu s, spread %ld, temperature spread %ld", (unsigned)r.samples,
             (unsigned long)(r.span_ms / 1000u), (long)r.p2p, (long)r.temp_p2p);
    return setOp(op, hc::kSopFailed, "not_stable", d);
  }
  const int32_t reference = calReference(kind, point);
  const uint8_t idx = kind == 1 ? (uint8_t)(point - 1) : 0;
  {
    Lock lock;
    g_wiz.before[idx] = r.mean;
    g_wiz.temp[idx] = r.temp_mean;
    op.old_v = r.mean;
    op.req_v = reference;
  }
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeWrite(&req, g_journal.host.address, kind == 1 ? hc::kPhecRegPhCal : hc::kPhecRegEcCal,
                   kind == 1 ? point : 1);
  op.tx_count = 1;  // one transmission per accepted operation, never retried
  const uint8_t st = exchangeDefault(req, &rep);
  Lock lock;
  if (st == hc::kRtuOk) {
    ++g_journal.calibration_revision;
    g_wiz.step[idx] = hc::kCalResAcknowledged;
    g_journal.maint_steps[idx] = hc::kCalResAcknowledged;
    addCalRecord(kind, point, hc::kCalResAcknowledged, reference, r.mean, kUnsetI32, r.temp_mean);
    saveJournal();
    g_wiz.verifying = true;
    g_wiz.verify_point = idx;
    g_wiz.verify_op = op.id;
    g_wiz.verify_since_ms = monoMs();
    g_win.reset();  // verification needs readings taken AFTER the command
    op.state = hc::kSopAcknowledged;
    op.updated_ms = monoMs();
    hc::copyString(op.code, sizeof(op.code), "command_acknowledged");
    hc::copyString(op.detail, sizeof(op.detail), "waiting for a fresh stable reading to verify");
  } else if (st == hc::kRtuException) {
    op.state = hc::kSopFailed;
    op.updated_ms = monoMs();
    hc::copyString(op.code, sizeof(op.code), "modbus_exception");
    snprintf(op.detail, sizeof(op.detail), "the instrument refused the command (exception %u)", (unsigned)rep.exception);
  } else {
    // The command may or may not have run. It is not sent again, not undone,
    // and not called a success: inspection and an operator decision follow.
    ++g_journal.calibration_revision;
    g_wiz.step[idx] = hc::kCalResOutcomeUnknown;
    g_journal.maint_steps[idx] = hc::kCalResOutcomeUnknown;
    g_journal.unknown_kind = kind;
    addCalRecord(kind, point, hc::kCalResOutcomeUnknown, reference, r.mean, kUnsetI32, r.temp_mean);
    saveJournal();
    g_q.setOutcomeUnknown(true);
    op.state = hc::kSopOutcomeUnknown;
    op.updated_ms = monoMs();
    hc::copyString(op.code, sizeof(op.code), "outcome_unknown");
    snprintf(op.detail, sizeof(op.detail), "%s: no valid acknowledgement", hc::rtuStatusName(st));
  }
}

void stepVerification() {
  if (!g_wiz.active || !g_wiz.verifying) return;
  const uint64_t now = monoMs();
  Op *op = findOp(g_wiz.verify_op);
  const hc::CalWindow::Result r = calStability(now);
  const uint8_t idx = g_wiz.verify_point;
  const uint8_t point = g_wiz.kind == 1 ? (uint8_t)(idx + 1) : 0;
  if (!r.stable) {
    if (now - g_wiz.verify_since_ms > kVerifyTimeoutMs) {
      Lock lock;
      g_wiz.verifying = false;
      if (op != NULL) {
        op->updated_ms = now;
        hc::copyString(op->code, sizeof(op->code), "verification_not_stable");
        hc::copyString(op->detail, sizeof(op->detail), "acknowledged; no stable reading came to verify it");
      }
    }
    return;
  }
  const int32_t reference = calReference(g_wiz.kind, point);
  int32_t tol = g_cfg.cal_ph_verify_mph;
  if (g_wiz.kind == 2) {
    const hc::ElectrodeSpec *spec = hc::electrodeSpec(g_cfg.electrode);
    tol = spec != NULL ? hc::ecVerifyToleranceCuscm(*spec, g_wiz.uncertainty) : 0;
  }
  const int32_t err = r.mean - reference;
  const bool ok = reference != kUnsetI32 && (err < 0 ? -err : err) <= tol;
  Lock lock;
  g_wiz.verifying = false;
  g_wiz.after[idx] = r.mean;
  g_wiz.step[idx] = ok ? hc::kCalResVerified : hc::kCalResVerifyFailed;
  g_journal.maint_steps[idx] = g_wiz.step[idx];
  updateLastCalRecord(g_wiz.kind, point, g_wiz.step[idx], r.mean);
  saveJournal();
  if (op != NULL) {
    op->state = ok ? hc::kSopVerified : hc::kSopFailed;
    op->obs_v = r.mean;
    op->updated_ms = now;
    hc::copyString(op->code, sizeof(op->code), ok ? "reading_verified" : "verification_failed");
    snprintf(op->detail, sizeof(op->detail), "after %ld vs reference %ld, tolerance %ld", (long)r.mean,
             (long)reference, (long)tol);
  }
}

void runCalEnd(Op &op, bool cancel) {
  if (!g_wiz.active) return setOp(op, hc::kSopVerified, "calibration_not_open", NULL);
  if (!op.confirm) {
    return setOp(op, hc::kSopFailed, "probes_not_confirmed",
                 "confirm that the probes are rinsed and back in the reservoir");
  }
  {
    Lock lock;
    // Unsent actions are dropped; an acknowledged or uncertain command stays
    // exactly what it was.
    for (int i = 0; i < kOpSlots; ++i) {
      Op &o = g_ops[i];
      if (o.id != 0 && o.state == hc::kSopQueued && o.type == hc::kSopCalPoint) {
        o.state = hc::kSopCancelled;
        hc::copyString(o.code, sizeof(o.code), "calibration_closed");
      }
    }
    if (g_wiz.verifying) {
      Op *vop = findOp(g_wiz.verify_op);
      if (vop != NULL) hc::copyString(vop->code, sizeof(vop->code), "closed_before_verification");
    }
    memset(&g_wiz, 0, sizeof(g_wiz));
    g_win.reset();
    g_journal.maint_kind = hc::kMaintNone;
    saveJournal();
  }
  g_q.setMaintenance(hc::kMaintNone);
  // Back in the reservoir: settle (20 s at least) and requalify from scratch.
  const uint32_t settle = g_cfg.cal_exit_settle_s > g_cfg.settle_s ? g_cfg.cal_exit_settle_s : g_cfg.settle_s;
  g_q.restart(monoMs(), settle * 1000u);
  release();
  publish(false);
  setOp(op, hc::kSopVerified, cancel ? "calibration_cancelled" : "calibration_finished",
        "readings requalify before dosing is eligible; no session starts by itself");
}

// ---- discovery --------------------------------------------------------------
void runDiscoverStart(Op &op) {
  if (g_disc.running) return setOp(op, hc::kSopFailed, "discovery_running", NULL);
  char code[40];
  if (!acquire(hc::kMaintDiscovery, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  g_q.setMaintenance(hc::kMaintDiscovery);
  publish(false);
  Lock lock;
  memset(&g_disc, 0, sizeof(g_disc));
  g_disc.running = true;
  g_disc.op_id = op.id;
  g_disc.addr = 1;
  const uint16_t per_baud = g_cfg.extended_address ? 253 : 247;
  g_disc.total = (uint16_t)(2 + 5 * per_baud);
  op.state = hc::kSopRunning;
  hc::copyString(op.code, sizeof(op.code), "scanning");
}

bool probe(uint8_t address, uint32_t baud) {
  hc::SerialTuple t = g_journal.host;
  t.address = address;
  t.baud = baud;
  t.parity = hc::kParityNone;
  if (rs485::isOpen() == false || rs485::settings().baud != baud || rs485::settings().parity != hc::kParityNone) {
    openFor(t);
  }
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeRead(&req, address, hc::kPhecRegAddress, 1);
  const uint32_t timeout = g_cfg.response_timeout_ms < kDiscoveryProbeMs ? g_cfg.response_timeout_ms : kDiscoveryProbeMs;
  return exchange(req, &rep, timeout) == hc::kRtuOk;
}

void finishDiscovery(bool cancelled) {
  Op *op = findOp(g_disc.op_id);
  openFor(g_journal.host);
  g_paused = false;
  g_q.setMaintenance(hc::kMaintNone);
  g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
  g_q.setReportingVerified(false);
  g_need_config_read = true;
  release();
  Lock lock;
  g_disc.running = false;
  if (op == NULL) return;
  op->updated_ms = monoMs();
  if (cancelled) {
    op->state = hc::kSopCancelled;
    hc::copyString(op->code, sizeof(op->code), "discovery_cancelled");
  } else if (g_disc.found_n == 0) {
    op->state = hc::kSopFailed;
    hc::copyString(op->code, sizeof(op->code), "nothing_found");
  } else if (g_disc.found_n > 1) {
    op->state = hc::kSopFailed;
    hc::copyString(op->code, sizeof(op->code), "multiple_responders");
  } else {
    op->state = hc::kSopVerified;
    hc::copyString(op->code, sizeof(op->code), "one_responder");
  }
  char d[112];
  int at = snprintf(d, sizeof(d), "%u found:", (unsigned)g_disc.found_n);
  for (uint8_t i = 0; i < g_disc.found_n && at > 0 && at < (int)sizeof(d); ++i) {
    at += snprintf(d + at, sizeof(d) - at, " %u@%lu", (unsigned)g_disc.found[i].address,
                   (unsigned long)g_disc.found[i].baud);
  }
  hc::copyString(op->detail, sizeof(op->detail), d);
}

void stepDiscovery() {
  if (!g_disc.running) return;
  if (g_disc.cancel) return finishDiscovery(true);
  // 9600 first: the documented default.
  static const uint8_t kOrder[5] = {1, 0, 2, 3, 4};
  const uint8_t phase = g_disc.phase;
  uint8_t addr = 0;
  uint32_t baud = 0;
  bool probed = true;
  if (phase == 0) {
    addr = g_journal.host.address;
    baud = g_journal.host.baud;
  } else if (phase == 1) {
    addr = 1;
    baud = 9600;
    probed = !(g_journal.host.address == 1 && g_journal.host.baud == 9600);
  } else {
    addr = (uint8_t)g_disc.addr;
    baud = hc::kPhecBauds[kOrder[g_disc.baud_idx]];
  }
  const bool hit = probed && probe(addr, baud);
  bool done = false;
  {
    Lock lock;
    ++g_disc.probes;
    if (hit && g_disc.found_n < 4) {
      bool dup = false;
      for (uint8_t i = 0; i < g_disc.found_n; ++i) {
        if (g_disc.found[i].address == addr && g_disc.found[i].baud == baud) dup = true;
      }
      if (!dup) {
        g_disc.found[g_disc.found_n].address = addr;
        g_disc.found[g_disc.found_n].baud = baud;
        ++g_disc.found_n;
        g_disc.found_baud = baud;
      }
    }
    const uint16_t max_addr = g_cfg.extended_address ? 253 : 247;
    if (phase < 2) {
      g_disc.phase = (uint8_t)(phase + 1);
      // The saved or the factory settings answered: no scan is needed.
      if (g_disc.found_n > 0) done = true;
    } else if (g_disc.found_n > 1) {
      done = true;  // ambiguous: stop and report what answered
    } else if (g_disc.addr >= max_addr) {
      // A baud with a responder is scanned completely, so a second instrument
      // would be seen rather than guessed away; then the scan stops.
      if (g_disc.found_n > 0 || g_disc.baud_idx >= 4) {
        done = true;
      } else {
        ++g_disc.baud_idx;
        g_disc.addr = 1;
      }
    } else {
      ++g_disc.addr;
    }
  }
  if (done) finishDiscovery(false);
}

void runVendorQuery(Op &op) {
  if (!op.confirm) {
    return setOp(op, hc::kSopFailed, "single_instrument_not_confirmed",
                 "the 0xFE query is only allowed with exactly one instrument on the bus");
  }
  char code[40];
  if (!acquire(hc::kMaintDiscovery, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeVendorAddressQuery(&req);
  const uint8_t st = exchangeDefault(req, &rep);
  g_paused = false;
  release();
  if (st == hc::kRtuOk) {
    op.obs_v = rep.regs[0];
    char d[112];
    snprintf(d, sizeof(d), "the instrument reports address %u (reply from 0x%02X)", (unsigned)rep.regs[0],
             (unsigned)rep.addr);
    return setOp(op, hc::kSopVerified, "address_reported", d);
  }
  setOp(op, hc::kSopFailed, hc::rtuStatusName(st), NULL);
}

void runHostTuple(Op &op) {
  hc::SerialTuple t;
  t.address = op.address;
  t.baud = op.baud;
  t.parity = op.parity;
  char code[40];
  if (!acquire(hc::kMaintCommunication, code, sizeof(code))) return setOp(op, hc::kSopFailed, code, NULL);
  g_paused = true;
  const hc::SerialTuple old_t = g_journal.host;
  g_journal.host = t;
  openFor(t);
  uint16_t regs[hc::kPhecConfigRegisters];
  uint8_t st = 0;
  const bool ok = readConfigRegisters(regs, &st);
  {
    Lock lock;
    if (ok) {
      g_journal.host_confirmed = 1;
      g_journal.lkw = t;
      g_journal.lkw_valid = 1;
      ++g_journal.revision;
      g_observed.valid = true;
      memcpy(g_observed.regs, regs, sizeof(regs));
      g_observed.read_ms = monoMs();
      saveJournal();
    } else {
      g_journal.host = old_t;
    }
  }
  if (!ok) openFor(old_t);
  g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
  g_q.setReportingVerified(ok && regs[3] == 0);
  g_paused = false;
  release();
  if (ok) return setOp(op, hc::kSopVerified, "host_settings_confirmed", "the instrument answers with these settings");
  setOp(op, hc::kSopFailed, "no_response_with_requested_settings", "the previous host settings were kept");
}

void runResolveUnknown(Op &op) {
  if (!op.confirm) return setOp(op, hc::kSopFailed, "decision_not_confirmed", NULL);
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeRead(&req, g_journal.host.address, hc::kPhecRegPh, hc::kPhecChannels);
  const uint8_t st = exchangeDefault(req, &rep);
  if (st != hc::kRtuOk) {
    return setOp(op, hc::kSopFailed, "instrument_not_answering", "resolve only on a working link");
  }
  {
    Lock lock;
    g_journal.pending_kind = hc::kPendNone;
    g_journal.unknown_kind = 0;
    ++g_journal.revision;
    saveJournal();
  }
  g_q.setOutcomeUnknown(false);
  g_q.restart(monoMs(), g_cfg.settle_s * 1000u);
  g_need_config_read = true;
  setOp(op, hc::kSopVerified, "decision_recorded",
        "the uncertain outcome is closed by the operator; readings requalify");
}

void runTestLink(Op &op) {
  hc::RtuRequest req;
  hc::RtuReply rep;
  hc::rtuMakeRead(&req, g_journal.host.address, hc::kPhecRegPh, hc::kPhecChannels);
  const uint8_t st = exchangeDefault(req, &rep);
  if (st != hc::kRtuOk) return setOp(op, hc::kSopFailed, hc::rtuStatusName(st), NULL);
  hc::PhecMeasurement m;
  hc::phecDecode(rep.regs, g_cfg.electrode, &m);
  const bool cfg_ok = readConfig();
  char d[112];
  snprintf(d, sizeof(d), "raw %04X %04X %04X %04X %04X; settings %s", rep.regs[0], rep.regs[1], rep.regs[2],
           rep.regs[3], rep.regs[4], cfg_ok ? "read" : "not read");
  setOp(op, hc::kSopVerified, "link_ok", d);
}

void runOp(Op &op) {
  setOp(op, hc::kSopRunning, "running", NULL);
  if (!busConfigured() && op.type != hc::kSopTrace) {
    return setOp(op, hc::kSopFailed, "wiring_unconfirmed", "confirm the transceiver wiring first");
  }
  switch (op.type) {
  case hc::kSopTestLink: return runTestLink(op);
  case hc::kSopReadConfig:
    if (readConfig()) return setOp(op, hc::kSopVerified, "settings_read", NULL);
    return setOp(op, hc::kSopFailed, hc::rtuStatusName(g_d.last_status), NULL);
  case hc::kSopSetAddress:
  case hc::kSopSetBaud:
  case hc::kSopSetParity: return runSerialChange(op);
  case hc::kSopDisableReporting: return runDisableReporting(op);
  case hc::kSopReportingTestStart: return runReportingTestStart(op);
  case hc::kSopReportingTestStop:
    if (!g_rt.active) return setOp(op, hc::kSopVerified, "no_reporting_test", NULL);
    g_rt.stop_requested = true;
    return;  // completed by stepReportingTest()
  case hc::kSopCalBegin: return runCalBegin(op);
  case hc::kSopCalImmersed: return runCalImmersed(op);
  case hc::kSopCalPoint: return runCalPoint(op);
  case hc::kSopCalFinish: return runCalEnd(op, false);
  case hc::kSopCalCancel: return runCalEnd(op, true);
  case hc::kSopDiscover: return runDiscoverStart(op);
  case hc::kSopVendorAddressQuery: return runVendorQuery(op);
  case hc::kSopSetHostTuple: return runHostTuple(op);
  case hc::kSopResolveUnknown: return runResolveUnknown(op);
  default: return setOp(op, hc::kSopFailed, "unsupported_operation", NULL);
  }
}

// ---------------------------------------------------------------------------
//  Boot restoration
// ---------------------------------------------------------------------------
void restoreFromJournal() {
  bool dirty = false;
  if (g_journal.pending_kind != hc::kPendNone && g_journal.pending_state == hc::kSopRunning) {
    // A reboot interrupted a communication change: its outcome is unknown,
    // and it is NOT replayed.
    g_journal.pending_state = hc::kSopOutcomeUnknown;
    g_journal.unknown_kind = 3;
    dirty = true;
  }
  if (g_journal.unknown_kind != 0) g_q.setOutcomeUnknown(true);
  if (g_journal.maint_kind == hc::kMaintCalibrationPh || g_journal.maint_kind == hc::kMaintCalibrationEc) {
    // The probes may still be in a standard: dosing stays blocked until the
    // operator ends the calibration with the probes-returned confirmation.
    char code[40];
    if (acquire(g_journal.maint_kind, code, sizeof(code))) {
      memset(&g_wiz, 0, sizeof(g_wiz));
      g_wiz.active = true;
      g_wiz.kind = g_journal.maint_kind == hc::kMaintCalibrationPh ? 1 : 2;
      for (int i = 0; i < 3; ++i) {
        g_wiz.step[i] = g_journal.maint_steps[i];
        g_wiz.before[i] = kUnsetI32;
        g_wiz.after[i] = kUnsetI32;
        g_wiz.temp[i] = kUnsetI32;
      }
      g_wiz.lease_expired = true;
      g_wiz.restored = true;
      g_q.setMaintenance(g_journal.maint_kind);
    } else {
      log_e("phec: calibration interrupted by a reset could not re-take the instrument (%s)", code);
    }
  } else if (g_journal.maint_kind != hc::kMaintNone) {
    g_journal.maint_kind = hc::kMaintNone;  // communication work never survives a reset
    dirty = true;
  }
  if (dirty) saveJournal();
}

void maintainLeaseAndTrace() {
  const uint64_t now = monoMs();
  Lock lock;
  if (g_trace_on && now >= g_trace_until_ms) g_trace_on = false;
  if (g_wiz.active && !g_wiz.lease_expired && now - g_wiz.lease_ms > kLeaseMs) {
    // The page went away: unsent actions are cancelled, nothing in flight is
    // repeated or undone, and the probes stay protected.
    g_wiz.lease_expired = true;
    for (int i = 0; i < kOpSlots; ++i) {
      Op &o = g_ops[i];
      if (o.id != 0 && o.state == hc::kSopQueued && o.type == hc::kSopCalPoint) {
        o.state = hc::kSopCancelled;
        hc::copyString(o.code, sizeof(o.code), "lease_expired");
      }
    }
  }
}

void run(void *) {
  esp_task_wdt_add(NULL);
  restoreFromJournal();
  adoptConfig(true);
  g_next_poll_ms = monoMs();
  for (;;) {
    esp_task_wdt_reset();
    adoptConfig(false);
    maintainLeaseAndTrace();

    Op *op = nextQueued();
    if (op != NULL) runOp(*op);
    stepDiscovery();
    stepReportingTest();

    const uint64_t now = monoMs();
    if (busConfigured() && !g_paused && now >= g_next_poll_ms) {
      pollOnce();
      stepVerification();
      // The low-priority settings read fits in the cycle the poll left, and
      // never displaces a measurement poll.
      if (g_q.link() == hc::kLinkOnline &&
          (g_need_config_read || monoMs() - g_last_config_ms >= kConfigRefreshMs)) {
        readConfig();
      }
      const uint32_t period = g_q.link() == hc::kLinkOffline ? g_backoff_ms : g_cfg.poll_period_ms;
      g_next_poll_ms += period;
      // After a delay the cadence restarts: no burst of catch-up requests.
      if (g_next_poll_ms <= monoMs()) g_next_poll_ms = monoMs() + period;
    } else if (now - g_last_publish_ms >= 500ull) {
      publish(false);
    }
    const uint64_t after = monoMs();
    uint32_t wait = 20;
    if (busConfigured() && !g_paused && g_next_poll_ms > after && g_next_poll_ms - after < wait) {
      wait = (uint32_t)(g_next_poll_ms - after);
    }
    ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(wait == 0 ? 1 : wait));
  }
}

// ---------------------------------------------------------------------------
//  JSON helpers
// ---------------------------------------------------------------------------
const char *const kChannelKeys[5] = {"ph", "ec_ms_cm", "temperature_c", "tds_ppm", "salinity_ppm"};
const char *const kChannelUnits[5] = {"pH", "mS/cm", "°C", "ppm", "ppm"};
const uint8_t kChannelDecimals[5] = {2, 3, 1, 0, 0};

void writeTuple(hc::JsonWriter &w, const char *key, const hc::SerialTuple &t, bool present) {
  w.key(key);
  if (!present) {
    w.valueNull();
    return;
  }
  w.beginObject();
  w.kvI64("address", t.address);
  w.kvI64("baud", t.baud);
  w.kvStr("parity", hc::serialParityName(t.parity));
  w.kvI64("data_bits", 8);
  w.kvI64("stop_bits", 1);
  w.endObject();
}

void writeOpJson(hc::JsonWriter &w, const Op &o) {
  w.beginObject();
  w.kvU64("op_id", o.id);
  w.kvStr("type", hc::sensorOpName(o.type));
  w.kvStr("state", hc::sensorOpStateName(o.state));
  w.kvStrOrNull("code", o.code);
  w.kvStrOrNull("detail", o.detail);
  w.kvStrOrNull("request_id", o.request_id);
  w.kvU64("transmissions", o.tx_count);
  w.kvI64("old", o.old_v);
  w.kvI64("requested", o.req_v);
  w.kvI64("observed", o.obs_v);
  w.kvU64("age_ms", monoMs() - o.created_ms);
  w.endObject();
}

void writeCalRecord(hc::JsonWriter &w, const hc::CalRecord &r) {
  const uint8_t dec = r.kind == 1 ? 3 : 2;
  w.beginObject();
  w.kvStr("kind", r.kind == 1 ? "ph" : "ec");
  w.kvI64("point", r.point);
  w.kvStr("result", hc::calResultName(r.result));
  // pH in pH, EC in uS/cm (the decoder's hundredths).
  w.kvFixedI32OrNull("reference", r.reference, dec);
  w.kvFixedI32OrNull("before", r.before, dec);
  w.kvFixedI32OrNull("after", r.after, dec);
  w.kvFixedI32OrNull("temperature_c", r.temp_cc, 2);
  w.kvI64OrNull("utc_ms", r.utc_ms);
  w.kvI64("boot_seq", r.boot_seq);
  w.kvU64("uptime_s", r.mono_s);
  w.kvI64("calibration_revision", r.calibration_revision);
  w.kvStrOrNull("note", r.note);
  w.kvStr("source", "recorded_by_the_controller");
  w.endObject();
}

}  // namespace

// ===========================================================================
//  Public
// ===========================================================================
void opRequestClear(OpRequest *r) {
  memset(r, 0, sizeof(*r));
  r->uncertainty_cuscm = kUnsetI32;
}

bool begin() {
  g_mutex = xSemaphoreCreateMutex();
  if (g_mutex == NULL) return false;
  memset(&g_d, 0, sizeof(g_d));
  memset(&g_observed, 0, sizeof(g_observed));
  memset(g_ops, 0, sizeof(g_ops));
  memset(&g_wiz, 0, sizeof(g_wiz));
  memset(&g_disc, 0, sizeof(g_disc));
  memset(&g_rt, 0, sizeof(g_rt));
  loadJournal();
  g_config.getSensor(&g_cfg, NULL);
#ifdef HYDRO_SIMULATION
  g_sim.begin(hc::PlantSim::defaults(), (uint32_t)esp_random(), monoMs());
  g_sim_cfg[0] = g_journal.host.address;
  uint16_t code = 0x9600;
  hc::phecBaudCode(g_journal.host.baud, &code);
  g_sim_cfg[1] = code;
#endif
  publish(false);
  return xTaskCreatePinnedToCore(&run, "phec", app::kPhecStack, NULL, app::kPhecPrio, &g_task, 1) == pdPASS;
}

TaskHandle_t taskHandle() { return g_task; }

OpReceipt submit(const OpRequest &r) {
  OpReceipt rc;
  memset(&rc, 0, sizeof(rc));
  rc.http = 400;
  hc::copyString(rc.state, sizeof(rc.state), "REJECTED");
  auto reject = [&rc](uint16_t http, const char *code, const char *msg) -> OpReceipt {
    rc.http = http;
    rc.ok = false;
    hc::copyString(rc.code, sizeof(rc.code), code);
    hc::copyString(rc.message, sizeof(rc.message), msg != NULL ? msg : "");
    return rc;
  };
  if (r.type == hc::kSopNone || r.type > hc::kSopResolveUnknown) return reject(400, "unknown_operation", NULL);
  Lock lock(300);
  if (!lock.held) return reject(503, "sensor_busy", "retry with the same request_id");
  // The same request id is the same operation: a retried click or HTTP retry
  // never transmits a second command.
  for (int i = 0; i < kOpSlots; ++i) {
    const Op &o = g_ops[i];
    if (o.id != 0 && r.request_id[0] != '\0' && strcmp(o.request_id, r.request_id) == 0) {
      if (o.body_hash != r.body_hash) return reject(409, "request_id_reused_with_different_content", NULL);
      rc.http = 200;
      rc.ok = true;
      rc.op_id = o.id;
      hc::copyString(rc.state, sizeof(rc.state), hc::sensorOpStateName(o.state));
      hc::copyString(rc.code, sizeof(rc.code), "already_submitted");
      return rc;
    }
  }
  // Static validation, before anything is queued.
  const bool mutating = r.type == hc::kSopSetAddress || r.type == hc::kSopSetBaud || r.type == hc::kSopSetParity ||
                        r.type == hc::kSopDisableReporting || r.type == hc::kSopReportingTestStart ||
                        r.type == hc::kSopCalPoint || r.type == hc::kSopSetHostTuple ||
                        r.type == hc::kSopResolveUnknown;
  if (mutating && r.expected_revision != g_journal.revision) {
    return reject(409, "stale_sensor_revision", "the sensor state changed; reload and review before retrying");
  }
  if ((r.type == hc::kSopSetAddress || r.type == hc::kSopSetBaud || r.type == hc::kSopSetParity) &&
      (g_journal.pending_kind != hc::kPendNone || g_q.outcomeUnknown())) {
    return reject(409, "unresolved_change", "resolve the uncertain operation first");
  }
  switch (r.type) {
  case hc::kSopSetAddress: {
    const uint32_t max_addr = g_cfg.extended_address ? 253u : 247u;
    if (r.value < 1 || r.value > max_addr) return reject(400, "invalid_address", g_cfg.extended_address ? "1-253" : "1-247");
    if (r.value == g_journal.host.address) return reject(400, "unchanged", NULL);
    break;
  }
  case hc::kSopSetBaud:
    if (!hc::phecSupportedBaud(r.value)) return reject(400, "unsupported_baud", "4800, 9600, 19200, 57600 or 115200");
    if (r.value == g_journal.host.baud) return reject(400, "unchanged", NULL);
    break;
  case hc::kSopSetParity:
    if (r.value > hc::kParityEven) return reject(400, "invalid_parity", NULL);
    if (r.value != hc::kParityNone && !g_cfg.parity_capability) {
      return reject(409, "parity_capability_unconfirmed",
                    "odd/even writes need a supplier-confirmed capability; the manual's parity table is defective");
    }
    if (r.value == g_journal.host.parity) return reject(400, "unchanged", NULL);
    break;
  case hc::kSopReportingTestStart:
    if (r.value < 1 || r.value > 65535) return reject(400, "invalid_interval", "1-65535 s");
    break;
  case hc::kSopCalBegin:
    if (r.value != 1 && r.value != 2) return reject(400, "invalid_kind", "1 = pH, 2 = EC");
    break;
  case hc::kSopSetHostTuple: {
    hc::SerialTuple t = {r.address, r.baud, r.parity};
    if (!hc::serialTupleValid(t, g_cfg.extended_address != 0)) return reject(400, "invalid_tuple", NULL);
    break;
  }
  case hc::kSopTrace: {
    // Immediate: no bus access.
    g_trace_on = r.value != 0;
    g_trace_until_ms = monoMs() + kTraceWindowMs;
    if (g_trace_on) {
      g_trace_head = 0;
      g_trace_count = 0;
    }
    break;
  }
  case hc::kSopDiscoverCancel:
    g_disc.cancel = true;
    break;
  default:
    break;
  }
  // A free slot: never more than eight operations, and excess maintenance
  // commands are told the worker is busy rather than queued without bound.
  Op *slot = NULL;
  int queued = 0;
  for (int i = 0; i < kOpSlots; ++i) {
    Op &o = g_ops[i];
    if (o.id != 0 && !hc::sensorOpFinal(o.state) && o.state != hc::kSopAcknowledged) ++queued;
  }
  if (queued >= 4 && r.type != hc::kSopCalCancel && r.type != hc::kSopDiscoverCancel) {
    return reject(503, "sensor_busy", "operations are already queued");
  }
  for (int i = 0; i < kOpSlots; ++i) {
    Op &o = g_ops[i];
    if (o.id == 0) {
      slot = &o;
      break;
    }
    if (hc::sensorOpFinal(o.state) && (slot == NULL || o.id < slot->id)) slot = &o;
  }
  if (slot == NULL) return reject(503, "sensor_busy", "operations are already queued");
  memset(slot, 0, sizeof(*slot));
  slot->id = g_next_op++;
  slot->type = r.type;
  slot->state = (r.type == hc::kSopTrace || r.type == hc::kSopDiscoverCancel) ? (uint8_t)hc::kSopVerified
                                                                               : (uint8_t)hc::kSopQueued;
  hc::copyString(slot->request_id, sizeof(slot->request_id), r.request_id);
  slot->body_hash = r.body_hash;
  slot->value = r.value;
  slot->address = r.address;
  slot->baud = r.baud;
  slot->parity = r.parity;
  slot->confirm = r.confirm;
  hc::copyString(slot->note, sizeof(slot->note), r.note);
  slot->uncertainty = r.uncertainty_cuscm;
  slot->created_ms = monoMs();
  slot->updated_ms = slot->created_ms;
  slot->old_v = -1;
  slot->req_v = -1;
  slot->obs_v = -1;
  hc::copyString(slot->code, sizeof(slot->code), slot->state == hc::kSopQueued ? "queued" : "applied");
  rc.http = 202;
  rc.ok = true;
  rc.op_id = slot->id;
  hc::copyString(rc.state, sizeof(rc.state), hc::sensorOpStateName(slot->state));
  hc::copyString(rc.code, sizeof(rc.code), slot->state == hc::kSopQueued ? "queued" : "applied");
  if (g_task != NULL) xTaskNotifyGive(g_task);
  return rc;
}

void leaseHeartbeat() {
  Lock lock(50);
  if (!lock.held || !g_wiz.active) return;
  g_wiz.lease_ms = monoMs();
  g_wiz.lease_expired = false;
}

uint16_t calibrationRevision() { return g_journal.calibration_revision; }
uint16_t sensorRevision() { return g_journal.revision; }

size_t opJson(uint32_t op_id, char *out, size_t cap) {
  Lock lock;
  if (!lock.held) return 0;
  const Op *o = findOp(op_id);
  if (o == NULL) return 0;
  hc::JsonWriter w(out, cap);
  writeOpJson(w, *o);
  return w.ok() ? w.length() : 0;
}

size_t sensorJson(char *out, size_t cap) {
  Lock lock;
  if (!lock.held) return 0;
  const uint64_t now = monoMs();
  const hc::PhecMeasurement &m = g_q.last();
  const hc::ElectrodeSpec *spec = hc::electrodeSpec(g_cfg.electrode);
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvStr("source", app::kSimulation ? hc::kSimulatedMeasurementSource : hc::kMeasurementSource);
  w.kvI64("revision", g_journal.revision);
  w.kvI64("calibration_revision", g_journal.calibration_revision);
  w.kvStr("link", hc::linkStateName(g_q.link()));
  w.kvStr("state", hc::measureStateName(g_q.state(now)));
  w.key("gates");
  w.beginObject();
  w.kvStr("ph", hc::sensorGateName(g_q.gate(false, now)));
  w.kvStr("ec", hc::sensorGateName(g_q.gate(true, now)));
  w.endObject();
  w.kvU64("sample_seq", g_q.seq());
  w.kvU32OrNull("age_ms", g_q.haveSample() ? (uint32_t)(now - g_q.lastValidMs()) : kUnsetU32);
  w.kvU64("settle_remaining_ms", g_q.settleUntil() > now ? g_q.settleUntil() - now : 0);
  w.kvU64("consecutive_good", g_q.consecutiveGood());
  w.kvU64("consecutive_failed", g_q.consecutiveFailed());
  w.kvU64("ready_polls", g_cfg.ready_polls);
  w.key("measurements");
  w.beginObject();
  for (uint8_t i = 0; i < hc::kPhecChannels; ++i) {
    w.key(kChannelKeys[i]);
    w.beginObject();
    // EC is published in mS/cm (internal uS/cm x100 / 100000), the others in
    // their own unit; raw words and decoded evidence beside the usable value.
    const uint8_t dec = i == hc::kPhecPh ? 3 : (i == hc::kPhecEc ? 5 : 2);
    w.kvFixedI32OrNull("value", g_q.haveSample() ? m.value[i] : kUnsetI32, dec);
    w.kvFixedI32OrNull("decoded", g_q.haveSample() ? m.decoded[i] : kUnsetI32, dec);
    w.key("raw");
    if (g_q.haveSample()) {
      w.valueU64(m.raw[i]);
    } else {
      w.valueNull();
    }
    w.kvStr("quality", hc::channelQualityName(g_q.haveSample() ? m.quality[i] : (uint8_t)hc::kQualNotAcquired));
    w.kvStr("unit", kChannelUnits[i]);
    w.kvI64("display_decimals", i == hc::kPhecEc ? (spec != NULL && spec->id == hc::kElectrodeK0_1 ? 5 : 3)
                                                 : kChannelDecimals[i]);
    w.endObject();
  }
  w.endObject();
  w.key("control");
  w.beginObject();
  w.kvFixedI32OrNull("ph", g_q.phControl(), 3);
  w.kvFixedI32OrNull("ec_ms_cm", g_q.ecControlUscm(), 3);
  w.kvI64("median_window", g_cfg.median_window);
  w.kvBool("ph_filter_ready", g_q.filterReady(false));
  w.kvBool("ec_filter_ready", g_q.filterReady(true));
  w.endObject();
  w.key("hardware");
  w.beginObject();
  w.kvStr("transceiver", hc::transceiverProfileName(g_cfg.transceiver));
  w.kvBool("confirmed", busConfigured());
  w.kvBool("verified_by_reply", busConfigured() && g_wiring_verified);
  w.kvBool("installed_profile", hc::sensorWiringIsInstalled(g_cfg));
  w.kvI64("tx_pin", g_cfg.tx_pin);
  w.kvI64("rx_pin", g_cfg.rx_pin);
  w.key("de_pin");
  if (g_cfg.transceiver == hc::kXcvrManualDeRe) {
    w.valueI64(g_cfg.de_pin);
  } else {
    w.valueNull();
  }
  w.kvBool("de_active_high", g_cfg.de_active_high != 0);
  w.kvStr("uart", "UART2");
#ifdef HYDRO_SIMULATION
  w.kvBool("bus_open", busConfigured());
#else
  w.kvBool("bus_open", rs485::isOpen());
#endif
  w.endObject();
  writeTuple(w, "host", g_journal.host, true);
  w.kvBool("host_confirmed", g_journal.host_confirmed != 0);
  writeTuple(w, "last_known_working", g_journal.lkw, g_journal.lkw_valid != 0);
  w.key("observed");
  if (g_observed.valid) {
    w.beginObject();
    w.kvI64("address", g_observed.regs[0]);
    char hex[8];
    snprintf(hex, sizeof(hex), "0x%04X", g_observed.regs[1]);
    w.kvStr("baud_code", hex);
    uint32_t baud = 0;
    w.key("baud");
    if (hc::phecBaudFromCode(g_observed.regs[1], &baud)) {
      w.valueI64(baud);
    } else {
      w.valueNull();
    }
    w.kvI64("parity_code", g_observed.regs[2]);
    w.kvStr("parity_meaning", hc::phecParityCodeMeaning(g_observed.regs[2]));
    w.kvI64("reporting_interval_s", g_observed.regs[3]);
    w.kvU64("read_age_ms", now - g_observed.read_ms);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.kvBool("reporting_verified_off", g_q.reportingVerified());
  w.kvBool("outcome_unknown", g_q.outcomeUnknown());
  w.key("pending_change");
  if (g_journal.pending_kind != hc::kPendNone) {
    w.beginObject();
    static const char *const kPend[5] = {"none", "address", "baud", "parity", "reporting"};
    w.kvStr("kind", kPend[g_journal.pending_kind < 5 ? g_journal.pending_kind : 0]);
    w.kvStr("state", hc::sensorOpStateName(g_journal.pending_state));
    writeTuple(w, "old", g_journal.pending_old, true);
    writeTuple(w, "requested", g_journal.pending_new, true);
    w.endObject();
  } else {
    w.valueNull();
  }
  w.key("electrode");
  w.beginObject();
  w.kvStr("profile", hc::electrodeProfileName(g_cfg.electrode));
  w.kvBool("confirmed", spec != NULL);
  if (spec != NULL) {
    w.kvFixed("k_cm", spec->k_milli, 3);
    w.kvFixed("ec_max_us_cm", spec->ec_max_cuscm, 2);
    w.kvFixed("ec_resolution_us_cm", spec->ec_res_cuscm, 2);
    w.kvFixed("ec_accuracy_us_cm", spec->accuracy_cuscm, 2);
    w.kvFixed("tds_max_ppm", spec->tds_max_cppm, 2);
    w.kvFixed("salinity_max_ppm", spec->sal_max_cppm, 2);
    w.kvFixed("calibration_standard_us_cm", spec->standard_cuscm, 2);
  }
  w.endObject();
  w.key("specifications");
  w.beginObject();
  w.kvFixed("ph_resolution", hc::kPhecPhResolutionMph, 3);
  w.kvFixed("ph_accuracy", hc::kPhecPhAccuracyMph, 3);
  w.kvStr("ec_accuracy", "1 % of full scale");
  w.kvFixed("temperature_min_c", hc::kPhecTempMinCc, 2);
  w.kvFixed("temperature_max_c", hc::kPhecTempMaxCc, 2);
  w.kvStr("source", "PHEC Five-in-One Sensor Product User Manual V1.1, pp. 3-4");
  w.endObject();
  w.kvStr("compensation", "sensor_reported_not_documented");
  w.kvStr("maintenance", hc::maintenanceKindName(g_q.maintenance()));
  w.key("calibration");
  w.beginObject();
  w.kvBool("active", g_wiz.active);
  w.kvStrOrNull("kind", g_wiz.active ? (g_wiz.kind == 1 ? "ph" : "ec") : NULL);
  w.kvBool("lease_expired", g_wiz.lease_expired);
  w.kvBool("restored_after_reset", g_wiz.restored);
  w.kvBool("verifying", g_wiz.verifying);
  w.key("steps");
  w.beginArray();
  for (int i = 0; i < 3; ++i) {
    w.beginObject();
    w.kvStr("result", hc::calResultName(g_wiz.step[i]));
    const uint8_t dec = g_wiz.kind == 2 ? 2 : 3;
    w.kvFixedI32OrNull("before", g_wiz.before[i], dec);
    w.kvFixedI32OrNull("after", g_wiz.after[i], dec);
    w.kvFixedI32OrNull("temperature_c", g_wiz.temp[i], 2);
    w.endObject();
  }
  w.endArray();
  if (g_wiz.active) {
    const hc::CalWindow::Result r = calStability(now);
    w.key("stability");
    w.beginObject();
    w.kvBool("stable", r.stable);
    w.kvBool("covered", r.covered);
    w.kvU64("samples", r.samples);
    w.kvU64("span_s", r.span_ms / 1000u);
    const uint8_t dec = g_wiz.kind == 2 ? 2 : 3;
    w.kvFixedI32OrNull("mean", r.samples ? r.mean : kUnsetI32, dec);
    w.kvFixedI32OrNull("spread", r.samples ? r.p2p : kUnsetI32, dec);
    w.kvFixedI32OrNull("temperature_spread_c", r.samples ? r.temp_p2p : kUnsetI32, 2);
    int32_t limit = g_cfg.cal_ph_p2p_mph;
    if (g_wiz.kind == 2 && spec != NULL) limit = hc::ecStabilityLimitCuscm(*spec, r.mean);
    w.kvFixed("spread_limit", limit, dec);
    w.kvFixed("temperature_spread_limit_c", g_cfg.cal_temp_p2p_cc, 2);
    w.kvU64("window_s", g_cfg.cal_window_s);
    w.kvU64("min_samples", g_cfg.cal_min_samples);
    w.endObject();
    w.key("immersed_s");
    if (g_wiz.kind == 2 && g_wiz.immersed_ms != 0) {
      w.valueU64((now - g_wiz.immersed_ms) / 1000ull);
    } else {
      w.valueNull();
    }
    w.kvU64("immersion_wait_s", g_cfg.cal_ec_immersion_s);
  }
  w.kvFixed("ph_verify_tolerance", g_cfg.cal_ph_verify_mph, 3);
  w.key("ec_verify_tolerance_us_cm");
  if (spec != NULL) {
    w.valueFixed(hc::ecVerifyToleranceCuscm(*spec, kUnsetI32), 2);
  } else {
    w.valueNull();
  }
  w.kvU64("reminder_days", g_cfg.cal_reminder_days);
  w.key("history");
  w.beginArray();
  for (int i = (int)g_journal.history_count - 1; i >= 0; --i) writeCalRecord(w, g_journal.history[i]);
  w.endArray();
  w.endObject();
  w.key("operations");
  w.beginArray();
  {
    // Newest first.
    uint32_t last = 0xFFFFFFFFu;
    for (int n = 0; n < kOpSlots; ++n) {
      const Op *best = NULL;
      for (int i = 0; i < kOpSlots; ++i) {
        const Op &o = g_ops[i];
        if (o.id == 0 || o.id >= last) continue;
        if (best == NULL || o.id > best->id) best = &o;
      }
      if (best == NULL) break;
      writeOpJson(w, *best);
      last = best->id;
    }
  }
  w.endArray();
  w.key("discovery");
  w.beginObject();
  w.kvBool("running", g_disc.running);
  w.kvU64("probes", g_disc.probes);
  w.kvU64("total", g_disc.total);
  w.key("found");
  w.beginArray();
  for (uint8_t i = 0; i < g_disc.found_n; ++i) {
    w.beginObject();
    w.kvI64("address", g_disc.found[i].address);
    w.kvI64("baud", g_disc.found[i].baud);
    w.endObject();
  }
  w.endArray();
  w.endObject();
  w.key("reporting_test");
  w.beginObject();
  w.kvBool("active", g_rt.active);
  w.kvBool("restore_failed", g_rt.restore_failed);
  w.kvU64("interval_s", g_rt.seconds);
  w.kvU64("chunks", g_rt.chunks);
  w.kvU64("bytes", g_rt.bytes);
  w.endObject();
  w.kvBool("journal_stored", g_journal_storage_ok);
  w.endObject();
  return w.ok() ? w.length() : 0;
}

size_t diagnosticsJson(char *out, size_t cap) {
  Lock lock;
  if (!lock.held) return 0;
  const uint64_t now = monoMs();
  hc::JsonWriter w(out, cap);
  w.beginObject();
  w.kvStr("link", hc::linkStateName(g_q.link()));
  w.kvStr("state", hc::measureStateName(g_q.state(now)));
  w.kvU32OrNull("last_valid_frame_age_ms", g_q.haveSample() ? (uint32_t)(now - g_q.lastValidMs()) : kUnsetU32);
  w.key("channel_quality");
  w.beginObject();
  for (uint8_t i = 0; i < hc::kPhecChannels; ++i) {
    w.kvStr(kChannelKeys[i], hc::channelQualityName(g_q.haveSample() ? g_q.last().quality[i] : (uint8_t)hc::kQualNotAcquired));
  }
  w.endObject();
  w.kvU64("poll_period_ms", g_cfg.poll_period_ms);
  w.kvU64("response_timeout_ms", g_cfg.response_timeout_ms);
  w.kvU64("read_retries", g_cfg.read_retries);
  w.kvU64("freshness_ms", g_cfg.freshness_ms);
  w.kvU64("offline_retry_ms", g_q.link() == hc::kLinkOffline ? g_backoff_ms : 0);
  w.key("uart");
  w.beginObject();
  w.kvStr("port", "UART2");
  w.kvI64("baud", g_journal.host.baud);
  char framing[8];
  snprintf(framing, sizeof(framing), "8%c1", g_journal.host.parity == hc::kParityNone ? 'N'
                                             : g_journal.host.parity == hc::kParityOdd ? 'O' : 'E');
  w.kvStr("framing", framing);
  w.kvU64("inter_frame_us", hc::rtuInterFrameUs(g_journal.host.baud, g_journal.host.parity));
  w.kvU64("poll_budget_us", hc::sensorPollBudgetUs(g_cfg, g_journal.host.baud, g_journal.host.parity));
#ifndef HYDRO_SIMULATION
  const rs485::Counters c = rs485::counters();
  w.kvU64("frames_sent", c.frames_sent);
  w.kvU64("bytes_received", c.bytes_received);
  w.kvU64("bytes_discarded", c.bytes_discarded);
  w.kvU64("parity_errors", c.parity_errors);
  w.kvU64("framing_errors", c.framing_errors);
  w.kvU64("overflows", c.overflows);
#endif
  w.kvU64("open_failures", g_d.transport_failures);
  w.endObject();
  w.key("counters");
  w.beginObject();
  w.kvU64("requests", g_d.requests);
  w.kvU64("valid_replies", g_d.replies);
  w.kvU64("timeouts", g_d.timeouts);
  w.kvU64("crc_errors", g_d.crc_errors);
  w.kvU64("wrong_address", g_d.wrong_address);
  w.kvU64("wrong_function", g_d.wrong_function);
  w.kvU64("wrong_length", g_d.wrong_length);
  w.kvU64("wrong_echo", g_d.wrong_echo);
  w.kvU64("modbus_exceptions", g_d.exceptions);
  w.kvU64("extra_bytes", g_d.extra_bytes);
  w.kvU64("truncated_frames", g_d.truncated);
  w.kvU64("uart_errors", g_d.uart_errors);
  w.kvU64("polls_ok", g_d.polls_ok);
  w.kvU64("polls_failed", g_d.polls_failed);
  w.kvU64("reconnects", g_d.reconnects);
  w.kvU64("settings_reads", g_d.config_reads);
  w.endObject();
  w.key("latency_ms");
  w.beginObject();
  w.kvFixed("last", g_d.latency_last_us, 3);
  w.kvFixed("max", g_d.latency_max_us, 3);
  w.key("mean");
  if (g_d.latency_n > 0) {
    w.valueFixed((int64_t)(g_d.latency_sum_us / g_d.latency_n), 3);
  } else {
    w.valueNull();
  }
  w.endObject();
  w.kvStr("last_status", hc::rtuStatusName(g_d.last_status));
  w.key("last_exception");
  if (g_d.exceptions > 0) {
    w.valueI64(g_d.last_exception);
  } else {
    w.valueNull();
  }
  // The last configuration operation, newest first among the mutating kinds.
  const Op *last_cfg = NULL;
  for (int i = 0; i < kOpSlots; ++i) {
    const Op &o = g_ops[i];
    if (o.id == 0) continue;
    if (o.type == hc::kSopTestLink || o.type == hc::kSopReadConfig || o.type == hc::kSopTrace) continue;
    if (last_cfg == NULL || o.id > last_cfg->id) last_cfg = &o;
  }
  w.key("last_configuration_operation");
  if (last_cfg != NULL) {
    writeOpJson(w, *last_cfg);
  } else {
    w.valueNull();
  }
  w.kvBool("trace_enabled", g_trace_on);
  w.kvU64("trace_remaining_s", g_trace_on && g_trace_until_ms > now ? (g_trace_until_ms - now) / 1000ull : 0);
  w.key("trace");
  w.beginArray();
  for (uint8_t i = 0; i < g_trace_count; ++i) {
    const TraceEntry &t = g_trace[(g_trace_head + i) % kTraceMax];
    w.beginObject();
    w.kvU64("t_ms", t.t_ms);
    w.kvStr("dir", t.dir == 0 ? "tx" : (t.dir == 1 ? "rx" : "unsolicited"));
    char hex[3 * kTraceBytes + 4];
    int at = 0;
    const uint8_t shown = t.len < kTraceBytes ? t.len : (uint8_t)kTraceBytes;
    for (uint8_t b = 0; b < shown; ++b) at += snprintf(hex + at, sizeof(hex) - at, b ? " %02X" : "%02X", t.b[b]);
    if (t.len > kTraceBytes) snprintf(hex + at, sizeof(hex) - at, " …");
    w.kvStr("hex", hex);
    w.kvU64("length", t.len);
    w.endObject();
  }
  w.endArray();
  w.endObject();
  return w.ok() ? w.length() : 0;
}

void simDelivery(uint8_t pump, uint32_t elapsed_ms) {
#ifdef HYDRO_SIMULATION
  if (pump >= hc::kPumpCount) return;
  hc::PumpConfig p;
  g_config.getPump(pump, &p);
  const uint32_t ul = hc::volumeForDuration(elapsed_ms, p.rate_ul_per_s == kUnsetU32 ? 0 : p.rate_ul_per_s);
  if (ul == kUnsetU32) return;
  portENTER_CRITICAL(&g_sim_mux);
  g_sim.addDelivery(p.role, ul, g_sim_volume_ml, monoMs());
  portEXIT_CRITICAL(&g_sim_mux);
#else
  (void)pump;
  (void)elapsed_ms;
#endif
}

void simWater(uint32_t added_ml, uint32_t new_volume_ml) {
#ifdef HYDRO_SIMULATION
  portENTER_CRITICAL(&g_sim_mux);
  g_sim.addWater(added_ml, new_volume_ml, monoMs());
  if (new_volume_ml > 0) g_sim_volume_ml = new_volume_ml;
  portEXIT_CRITICAL(&g_sim_mux);
#else
  (void)added_ml;
  (void)new_volume_ml;
#endif
}

}  // namespace phec
