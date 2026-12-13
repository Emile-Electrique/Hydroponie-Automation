#include "hc_phec.h"

#include <cstring>

namespace hc {

// ===========================================================================
//  Modbus RTU
// ===========================================================================
uint16_t modbusCrc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int b = 0; b < 8; ++b) {
      if (crc & 1u) {
        crc = (uint16_t)((crc >> 1) ^ 0xA001u);
      } else {
        crc = (uint16_t)(crc >> 1);
      }
    }
  }
  return crc;
}

const char *rtuStatusName(uint8_t s) {
  switch (s) {
  case kRtuPending: return "pending";
  case kRtuOk: return "ok";
  case kRtuException: return "modbus_exception";
  case kRtuBadCrc: return "crc_error";
  case kRtuWrongAddress: return "wrong_address";
  case kRtuWrongFunction: return "wrong_function";
  case kRtuWrongByteCount: return "wrong_length";
  case kRtuWrongEcho: return "wrong_echo";
  case kRtuExtraBytes: return "extra_bytes";
  case kRtuTimeout: return "timeout";
  case kRtuUartError: return "uart_error";
  case kRtuTruncated: return "truncated_frame";
  case kRtuBusError: return "bus_error";
  default: return "unknown";
  }
}

namespace {

void finishFrame(RtuRequest *r) {
  const uint16_t crc = modbusCrc16(r->frame, 6);
  r->frame[6] = (uint8_t)(crc & 0xFF);  // CRC: low byte first
  r->frame[7] = (uint8_t)(crc >> 8);
}

void fillRequest(RtuRequest *r, uint8_t addr, uint8_t fc, uint16_t reg, uint16_t value) {
  memset(r, 0, sizeof(*r));
  r->addr = addr;
  r->fc = fc;
  r->reg = reg;
  r->value = value;
  r->frame[0] = addr;
  r->frame[1] = fc;
  r->frame[2] = (uint8_t)(reg >> 8);  // data words: high byte first
  r->frame[3] = (uint8_t)(reg & 0xFF);
  r->frame[4] = (uint8_t)(value >> 8);
  r->frame[5] = (uint8_t)(value & 0xFF);
  finishFrame(r);
}

}  // namespace

void rtuMakeRead(RtuRequest *r, uint8_t addr, uint16_t start, uint16_t count) {
  fillRequest(r, addr, kFcReadHolding, start, count);
}

void rtuMakeWrite(RtuRequest *r, uint8_t addr, uint16_t reg, uint16_t value) {
  fillRequest(r, addr, kFcWriteSingle, reg, value);
}

void rtuMakeVendorAddressQuery(RtuRequest *r) {
  fillRequest(r, kVendorQueryAddress, kFcReadHolding, kPhecRegAddress, 1);
  r->vendor_query = true;
}

size_t rtuResponseLength(const RtuRequest &req, const uint8_t *buf, size_t len) {
  if (len < 2) return 0;
  if (buf[1] == (uint8_t)(req.fc | 0x80u)) return 5;  // address, fc|0x80, code, CRC
  if (req.fc == kFcWriteSingle) return 8;              // the exact echo
  const size_t expected = 5u + 2u * (size_t)req.value;
  if (len < 3) return 0;
  // A plausible byte count says how long the frame really is, so a reply of
  // the wrong length is consumed whole and then rejected; an implausible one
  // never makes the receiver wait for 255 bytes of noise.
  const uint8_t bc = buf[2];
  if ((bc & 1u) == 0 && bc > 0 && bc <= 2 * kRtuMaxRegisters) return 5u + bc;
  return expected;
}

void rtuValidate(const RtuRequest &req, const uint8_t *buf, size_t len, RtuReply *out) {
  memset(out, 0, sizeof(*out));
  out->status = kRtuPending;
  const size_t need = rtuResponseLength(req, buf, len);
  if (need == 0 || len < need) return;
  if (len > need) {
    out->status = kRtuExtraBytes;
    return;
  }
  const uint16_t crc = modbusCrc16(buf, len - 2);
  if (buf[len - 2] != (uint8_t)(crc & 0xFF) || buf[len - 1] != (uint8_t)(crc >> 8)) {
    out->status = kRtuBadCrc;
    return;
  }
  out->addr = buf[0];
  if (!req.vendor_query && buf[0] != req.addr) {
    out->status = kRtuWrongAddress;
    return;
  }
  if (buf[1] == (uint8_t)(req.fc | 0x80u)) {
    if (req.vendor_query && buf[0] != kVendorQueryAddress && (buf[0] < 1 || buf[0] > 253)) {
      out->status = kRtuWrongAddress;
      return;
    }
    out->status = kRtuException;
    out->exception = buf[2];
    return;
  }
  if (buf[1] != req.fc) {
    out->status = kRtuWrongFunction;
    return;
  }
  if (req.fc == kFcWriteSingle) {
    // The echo must repeat the request exactly; anything else is not an
    // acknowledgement of THIS write.
    if (memcmp(buf, req.frame, 6) != 0) {
      out->status = kRtuWrongEcho;
      return;
    }
    out->count = 1;
    out->regs[0] = req.value;
    out->status = kRtuOk;
    return;
  }
  if (buf[2] != (uint8_t)(2u * req.value) || req.value > kRtuMaxRegisters) {
    out->status = kRtuWrongByteCount;
    return;
  }
  out->count = (uint8_t)req.value;
  for (uint8_t i = 0; i < out->count; ++i) {
    out->regs[i] = (uint16_t)(((uint16_t)buf[3 + 2 * i] << 8) | buf[4 + 2 * i]);
  }
  if (req.vendor_query) {
    // The documented address query: the reply may come from the instrument's
    // real address, which must then be the value it reports.
    const uint16_t a = out->regs[0];
    const bool addr_ok = buf[0] == kVendorQueryAddress || (buf[0] >= 1 && buf[0] <= 253 && a == buf[0]);
    if (!addr_ok || a < 1 || a > 253) {
      out->status = kRtuWrongAddress;
      return;
    }
  }
  out->status = kRtuOk;
}

uint32_t rtuBitsPerChar(uint8_t parity) { return parity == kParityNone ? 10u : 11u; }

uint32_t rtuCharUs(uint32_t baud, uint8_t parity) {
  if (baud == 0) return 0;
  return (uint32_t)(((uint64_t)rtuBitsPerChar(parity) * 1000000ull + baud - 1) / baud);
}

uint32_t rtuInterFrameUs(uint32_t baud, uint8_t parity) {
  if (baud > 19200u) return 1750u;
  return (uint32_t)(((uint64_t)rtuCharUs(baud, parity) * 7u + 1u) / 2u);
}

uint32_t rtuFrameUs(size_t bytes, uint32_t baud, uint8_t parity) {
  return (uint32_t)((uint64_t)bytes * rtuCharUs(baud, parity));
}

// ===========================================================================
//  PHEC register map
// ===========================================================================
const uint32_t kPhecBauds[5] = {4800u, 9600u, 19200u, 57600u, 115200u};
static const uint16_t kPhecBaudCodes[5] = {0x4800u, 0x9600u, 0x1920u, 0x5760u, 0x1152u};

const char *phecChannelName(uint8_t ch) {
  switch (ch) {
  case kPhecPh: return "ph";
  case kPhecEc: return "ec";
  case kPhecTemp: return "temperature";
  case kPhecTds: return "tds";
  case kPhecSalinity: return "salinity";
  default: return "unknown";
  }
}

bool phecBaudCode(uint32_t baud, uint16_t *code) {
  for (int i = 0; i < 5; ++i) {
    if (kPhecBauds[i] == baud) {
      *code = kPhecBaudCodes[i];
      return true;
    }
  }
  return false;
}

bool phecBaudFromCode(uint16_t code, uint32_t *baud) {
  for (int i = 0; i < 5; ++i) {
    if (kPhecBaudCodes[i] == code) {
      *baud = kPhecBauds[i];
      return true;
    }
  }
  return false;
}

bool phecSupportedBaud(uint32_t baud) {
  uint16_t code = 0;
  return phecBaudCode(baud, &code);
}

const char *phecParityCodeMeaning(uint16_t code) {
  switch (code) {
  case 0: return "none";
  case 1: return "odd_unconfirmed";
  case 2: return "even_unconfirmed";
  default: return "undocumented";
  }
}

int32_t phecPhStandardMph(uint8_t point) {
  switch (point) {
  case 1: return 4000;
  case 2: return 6860;
  case 3: return 9180;
  default: return kUnsetI32;
  }
}

// ===========================================================================
//  Electrode profiles
// ===========================================================================
namespace {

// K = 0.1: the 0.01 scale follows the manual's two-decimal resolution; it is
// to be checked against a known solution during commissioning. K = 1.0: the
// p. 21 example is explicit. K = 10: 1 uS/cm per count, so 12850 is 12850
// uS/cm and never 128500. The conductivity read is never multiplied by K.
const ElectrodeSpec kSpecs[3] = {
    {kElectrodeK0_1, "k0_1", 100, 1, 20000, 1, 10000, 13000, 14650, 200},
    {kElectrodeK1, "k1", 1000, 100, 200000, 100, 100000, 130000, 140800, 2000},
    {kElectrodeK10, "k10", 10000, 100, 2000000, 100, 1000000, 1300000, 1285000, 20000},
};

}  // namespace

const ElectrodeSpec *electrodeSpec(uint8_t profile) {
  for (int i = 0; i < 3; ++i) {
    if (kSpecs[i].id == profile) return &kSpecs[i];
  }
  return NULL;
}

const char *electrodeProfileName(uint8_t p) {
  const ElectrodeSpec *s = electrodeSpec(p);
  return s != NULL ? s->name : "unconfirmed";
}

bool electrodeProfileFromName(const char *s, uint8_t *out) {
  if (s == NULL) return false;
  if (strcmp(s, "unconfirmed") == 0) {
    *out = kElectrodeUnconfirmed;
    return true;
  }
  for (int i = 0; i < 3; ++i) {
    if (strcmp(s, kSpecs[i].name) == 0) {
      *out = kSpecs[i].id;
      return true;
    }
  }
  return false;
}

// ===========================================================================
//  Decoding
// ===========================================================================
void phecDecode(const uint16_t raw[kPhecChannels], uint8_t profile, PhecMeasurement *out) {
  memset(out, 0, sizeof(*out));
  out->profile = profile;
  for (int i = 0; i < kPhecChannels; ++i) {
    out->raw[i] = raw[i];
    out->decoded[i] = kUnsetI32;
    out->value[i] = kUnsetI32;
    out->quality[i] = kQualNotAcquired;
  }
  // pH: unsigned / 100, 0-14.
  out->decoded[kPhecPh] = (int32_t)raw[kPhecPh] * 10;
  if (raw[kPhecPh] <= 1400u) {
    out->value[kPhecPh] = out->decoded[kPhecPh];
    out->quality[kPhecPh] = kQualOk;
  } else {
    out->quality[kPhecPh] = kQualOutOfRange;
  }
  // Temperature: the only signed word, two's complement / 10. Decoded below
  // zero too, but outside 0-60 degC it is outside this assembly's operating
  // specification and is not a usable measurement.
  const int32_t t = (int32_t)(int16_t)raw[kPhecTemp] * 10;
  out->decoded[kPhecTemp] = t;
  if (t >= kPhecTempMinCc && t <= kPhecTempMaxCc) {
    out->value[kPhecTemp] = t;
    out->quality[kPhecTemp] = kQualOk;
  } else {
    out->quality[kPhecTemp] = kQualOutsideOperating;
  }
  const ElectrodeSpec *spec = electrodeSpec(profile);
  if (spec == NULL) {
    out->quality[kPhecEc] = kQualProfileUnconfirmed;
    out->quality[kPhecTds] = kQualProfileUnconfirmed;
    out->quality[kPhecSalinity] = kQualProfileUnconfirmed;
    return;
  }
  const int32_t ec = (int32_t)raw[kPhecEc] * spec->raw_scale_centi;
  out->decoded[kPhecEc] = ec;
  if (ec > spec->ec_max_cuscm) {
    out->quality[kPhecEc] = kQualOutOfRange;
  } else if (ec >= spec->ec_max_cuscm - spec->ec_res_cuscm) {
    out->value[kPhecEc] = ec;
    out->quality[kPhecEc] = kQualSaturated;
    out->ec_saturated = true;
  } else {
    out->value[kPhecEc] = ec;
    out->quality[kPhecEc] = kQualOk;
  }
  const int32_t tds = (int32_t)raw[kPhecTds] * spec->raw_scale_centi;
  out->decoded[kPhecTds] = tds;
  if (tds <= spec->tds_max_cppm) {
    out->value[kPhecTds] = tds;
    out->quality[kPhecTds] = kQualOk;
  } else {
    out->quality[kPhecTds] = kQualOutOfRange;
  }
  const int32_t sal = (int32_t)raw[kPhecSalinity] * spec->raw_scale_centi;
  out->decoded[kPhecSalinity] = sal;
  if (sal <= spec->sal_max_cppm) {
    out->value[kPhecSalinity] = sal;
    out->quality[kPhecSalinity] = kQualOk;
  } else {
    out->quality[kPhecSalinity] = kQualOutOfRange;
  }
}

int32_t ecCentiToUscm(int32_t cuscm) {
  if (!isSetI32(cuscm)) return kUnsetI32;
  return cuscm >= 0 ? (cuscm + 50) / 100 : -((-cuscm + 50) / 100);
}

// ===========================================================================
//  Acquisition quality
// ===========================================================================
const char *linkStateName(uint8_t s) {
  switch (s) {
  case kLinkNotConfigured: return "not_configured";
  case kLinkConnecting: return "connecting";
  case kLinkOnline: return "online";
  case kLinkDegraded: return "degraded";
  case kLinkOffline: return "offline";
  default: return "unknown";
  }
}

const char *measureStateName(uint8_t s) {
  switch (s) {
  case kMeasUnconfigured: return "unconfigured";
  case kMeasSettling: return "settling";
  case kMeasValid: return "valid";
  case kMeasInvalid: return "invalid";
  case kMeasStale: return "stale";
  case kMeasCalibrating: return "calibrating";
  case kMeasMaintenance: return "maintenance";
  default: return "unknown";
  }
}

const char *sensorGateName(uint8_t g) {
  switch (g) {
  case kGateReady: return "ready";
  case kGateWiringUnconfirmed: return "wiring_unconfirmed";
  case kGateOffline: return "offline";
  case kGateDegraded: return "degraded";
  case kGateSettling: return "settling";
  case kGateQualifying: return "qualifying";
  case kGateStale: return "stale";
  case kGateMaintenance: return "maintenance";
  case kGateReportingUnverified: return "reporting_unverified";
  case kGateProfileUnconfirmed: return "electrode_profile_unconfirmed";
  case kGateChannelInvalid: return "channel_invalid";
  case kGateSaturated: return "at_full_scale";
  case kGateTemperature: return "temperature_invalid";
  case kGateOutcomeUnknown: return "write_outcome_unknown";
  default: return "unknown";
  }
}

bool sensorGateIsFault(uint8_t g) {
  switch (g) {
  case kGateReady:
  case kGateDegraded:
  case kGateSettling:
  case kGateQualifying:
  case kGateSaturated:
    return false;
  default:
    return true;
  }
}

const char *maintenanceKindName(uint8_t k) {
  switch (k) {
  case kMaintCalibrationPh: return "calibration_ph";
  case kMaintCalibrationEc: return "calibration_ec";
  case kMaintCommunication: return "communication";
  case kMaintDiscovery: return "discovery";
  case kMaintReportingTest: return "reporting_test";
  default: return "none";
  }
}

void Median3::push(int32_t v) {
  v_[next_] = v;
  next_ = (uint8_t)((next_ + 1) % 3);
  if (count_ < 3) ++count_;
}

int32_t Median3::value() const {
  if (!ready()) return kUnsetI32;
  if (window_ == 1) return v_[(next_ + 2) % 3];  // the newest value
  int32_t a = v_[0], b = v_[1], c = v_[2];
  if (a > b) { const int32_t t = a; a = b; b = t; }
  if (b > c) { const int32_t t = b; b = c; c = t; }
  if (a > b) { const int32_t t = a; a = b; b = t; }
  return b;
}

void qualityParamsFrom(const SensorConfig &c, QualityParams *out) {
  out->wiring_confirmed = c.transceiver != kXcvrUnconfirmed;
  out->profile = c.electrode;
  out->poll_ms = c.poll_period_ms;
  out->freshness_ms = c.freshness_ms;
  out->fail_cycles = c.fail_cycles < 1 ? 1 : c.fail_cycles;
  out->ready_polls = c.ready_polls < 1 ? 1 : c.ready_polls;
  out->settle_ms = c.settle_s * 1000u;
  out->median_window = c.median_window == 1 ? 1 : 3;
}

AcquisitionQuality::AcquisitionQuality() {
  memset(&p_, 0, sizeof(p_));
  memset(&last_, 0, sizeof(last_));
  for (int i = 0; i < kPhecChannels; ++i) {
    last_.decoded[i] = kUnsetI32;
    last_.value[i] = kUnsetI32;
    last_.quality[i] = kQualNotAcquired;
  }
  p_.fail_cycles = 3;
  p_.ready_polls = 3;
  p_.median_window = 3;
  p_.freshness_ms = 3000;
  p_.poll_ms = 1000;
  seq_ = 0;
  last_ms_ = 0;
  good_ = 0;
  failed_ = 0;
  ever_ok_ = false;
  settle_until_ms_ = 0;
  maintenance_ = kMaintNone;
  reporting_verified_ = false;
  outcome_unknown_ = false;
  boundaries_ = 0;
}

bool AcquisitionQuality::configure(const QualityParams &p, uint64_t now_ms) {
  const bool boundary = p.wiring_confirmed != p_.wiring_confirmed || p.profile != p_.profile ||
                        p.median_window != p_.median_window;
  p_ = p;
  if (ph_med_.window() != p.median_window) ph_med_.setWindow(p.median_window);
  if (ec_med_.window() != p.median_window) ec_med_.setWindow(p.median_window);
  if (boundary) {
    // A new interpretation is a new segment: nothing filtered or qualified
    // under the old one carries over, and the last frame is decoded again.
    good_ = 0;
    ph_med_.reset();
    ec_med_.reset();
    settle_until_ms_ = now_ms + p_.settle_ms;
    ++boundaries_;
    if (seq_ != 0) {
      const PhecMeasurement prev = last_;
      phecDecode(prev.raw, p_.profile, &last_);
    }
  }
  return boundary;
}

void AcquisitionQuality::restart(uint64_t now_ms, uint32_t settle_ms) {
  good_ = 0;
  ph_med_.reset();
  ec_med_.reset();
  settle_until_ms_ = now_ms + settle_ms;
  ++boundaries_;
}

void AcquisitionQuality::onSuccess(const uint16_t raw[kPhecChannels], uint64_t now_ms) {
  phecDecode(raw, p_.profile, &last_);
  ++seq_;
  if (seq_ == 0) seq_ = 1;  // never wraps to "no sample"
  last_ms_ = now_ms;
  failed_ = 0;
  ever_ok_ = true;
  if (maintenance_ != kMaintNone) {
    // Calibration readings are shown to the wizard and never qualify control.
    good_ = 0;
    ph_med_.reset();
    ec_med_.reset();
    return;
  }
  if (good_ < 0xFFFFu) ++good_;
  if (last_.quality[kPhecPh] == kQualOk) {
    ph_med_.push(last_.value[kPhecPh]);
  } else {
    ph_med_.reset();
  }
  if (last_.quality[kPhecEc] == kQualOk) {
    ec_med_.push(last_.value[kPhecEc]);
  } else {
    ec_med_.reset();
  }
}

void AcquisitionQuality::onFailure(uint64_t now_ms) {
  (void)now_ms;
  if (failed_ < 0xFFFFu) ++failed_;
  // A failed cycle is a gap: the filter never spans it, and readiness needs
  // fresh consecutive good polls again.
  good_ = 0;
  ph_med_.reset();
  ec_med_.reset();
}

uint8_t AcquisitionQuality::link() const {
  if (!p_.wiring_confirmed) return kLinkNotConfigured;
  if (failed_ >= p_.fail_cycles) return kLinkOffline;
  if (!ever_ok_) return kLinkConnecting;
  if (failed_ > 0) return kLinkDegraded;
  return kLinkOnline;
}

bool AcquisitionQuality::fresh(uint64_t now_ms) const {
  if (seq_ == 0 || !ever_ok_) return false;
  if (now_ms < last_ms_) return true;
  return now_ms - last_ms_ <= p_.freshness_ms;
}

uint8_t AcquisitionQuality::state(uint64_t now_ms) const {
  if (!p_.wiring_confirmed) return kMeasUnconfigured;
  if (maintenance_ == kMaintCalibrationPh || maintenance_ == kMaintCalibrationEc) return kMeasCalibrating;
  if (maintenance_ != kMaintNone) return kMeasMaintenance;
  const uint8_t l = link();
  if (!fresh(now_ms) || l == kLinkOffline || l == kLinkConnecting) return kMeasStale;
  const bool ph_bad = last_.quality[kPhecPh] != kQualOk;
  const bool temp_bad = last_.quality[kPhecTemp] != kQualOk;
  const bool ec_bad = electrodeSpec(p_.profile) != NULL && last_.quality[kPhecEc] != kQualOk &&
                      last_.quality[kPhecEc] != kQualSaturated;
  if (ph_bad || temp_bad || ec_bad) return kMeasInvalid;
  if (now_ms < settle_until_ms_ || good_ < p_.ready_polls || !ph_med_.ready()) return kMeasSettling;
  return kMeasValid;
}

uint8_t AcquisitionQuality::gate(bool ec_loop, uint64_t now_ms) const {
  if (!p_.wiring_confirmed) return kGateWiringUnconfirmed;
  if (maintenance_ != kMaintNone) return kGateMaintenance;
  if (outcome_unknown_) return kGateOutcomeUnknown;
  const uint8_t l = link();
  if (l == kLinkOffline || l == kLinkConnecting) return kGateOffline;
  if (!fresh(now_ms)) return kGateStale;
  if (l == kLinkDegraded) return kGateDegraded;
  if (ec_loop && electrodeSpec(p_.profile) == NULL) return kGateProfileUnconfirmed;
  if (ec_loop) {
    const uint8_t q = last_.quality[kPhecEc];
    if (q != kQualOk && q != kQualSaturated) return kGateChannelInvalid;
  } else if (last_.quality[kPhecPh] != kQualOk) {
    return kGateChannelInvalid;
  }
  if (last_.quality[kPhecTemp] != kQualOk) return kGateTemperature;
  if (ec_loop && last_.ec_saturated) return kGateSaturated;
  if (!reporting_verified_) return kGateReportingUnverified;
  if (now_ms < settle_until_ms_) return kGateSettling;
  if (good_ < p_.ready_polls || !(ec_loop ? ec_med_.ready() : ph_med_.ready())) return kGateQualifying;
  return kGateReady;
}

int32_t AcquisitionQuality::phControl() const {
  if (last_.quality[kPhecPh] != kQualOk) return kUnsetI32;
  return ph_med_.value();
}

int32_t AcquisitionQuality::ecControlUscm() const {
  if (last_.quality[kPhecEc] != kQualOk) return kUnsetI32;
  return ecCentiToUscm(ec_med_.value());
}

// ===========================================================================
//  Timing budget
// ===========================================================================
uint32_t sensorPollBudgetUs(const SensorConfig &c, uint32_t baud, uint8_t parity) {
  const uint64_t silence = rtuInterFrameUs(baud, parity);
  const uint64_t request = rtuFrameUs(kRtuRequestBytes, baud, parity);
  const uint64_t timeout = (uint64_t)c.response_timeout_ms * 1000ull;
  // After a timeout, late bytes are drained for the time the longest reply
  // needs to finish arriving, plus a silence on each side.
  const uint64_t recovery = rtuFrameUs(kRtuMaxFrame, baud, parity) + 2ull * silence;
  const uint64_t attempt = silence + request + timeout + recovery;
  const uint64_t total = attempt * (1ull + c.read_retries);
  return total > 0xFFFFFFFEull ? 0xFFFFFFFEu : (uint32_t)total;
}

bool sensorTimingValid(const SensorConfig &c, uint32_t baud, uint8_t parity, ValidationError *e) {
  if (c.freshness_ms < 2u * c.poll_period_ms) {
    if (e != NULL) {
      copyString(e->field, sizeof(e->field), "sensor.freshness_ms");
      copyString(e->message, sizeof(e->message), "must be at least twice the poll period");
    }
    return false;
  }
  if (c.freshness_ms > 10000u) {
    if (e != NULL) {
      copyString(e->field, sizeof(e->field), "sensor.freshness_ms");
      copyString(e->message, sizeof(e->message), "must not exceed 10000 ms for dosing");
    }
    return false;
  }
  if (sensorPollBudgetUs(c, baud, parity) > c.poll_period_ms * 1000u) {
    if (e != NULL) {
      copyString(e->field, sizeof(e->field), "sensor.response_timeout_ms");
      copyString(e->message, sizeof(e->message),
                 "request, response deadline, retries and recovery do not fit in one poll period");
    }
    return false;
  }
  return true;
}

// ===========================================================================
//  Calibration wizard arithmetic
// ===========================================================================
void CalWindow::push(uint64_t mono_ms, int32_t value, int32_t temp_cc) {
  const uint32_t ds = (uint32_t)(mono_ms / 100ull);
  if (count_ > 0) {
    const CalSample &last = s_[(head_ + count_ - 1) % kCapacity];
    // A gap means the readings were not continuous: stability restarts.
    if (ds < last.t_ds || ds - last.t_ds > 30u) reset();
  }
  if (count_ == kCapacity) {
    head_ = (uint16_t)((head_ + 1) % kCapacity);
    --count_;
  }
  CalSample &n = s_[(head_ + count_) % kCapacity];
  n.t_ds = ds;
  n.value = value;
  n.temp_cc = temp_cc;
  ++count_;
}

CalWindow::Result CalWindow::evaluate(uint64_t now_ms, uint32_t window_ms, uint16_t min_samples,
                                      int32_t max_p2p, int32_t max_temp_p2p) const {
  Result r;
  memset(&r, 0, sizeof(r));
  if (count_ == 0) return r;
  const uint64_t start = now_ms > window_ms ? now_ms - window_ms : 0;
  int64_t sum = 0, tsum = 0;
  int32_t lo = 0, hi = 0, tlo = 0, thi = 0;
  uint32_t first_ds = 0, last_ds = 0;
  for (uint16_t i = 0; i < count_; ++i) {
    const CalSample &c = s_[(head_ + i) % kCapacity];
    if ((uint64_t)c.t_ds * 100ull < start) continue;
    if (r.samples == 0) {
      lo = hi = c.value;
      tlo = thi = c.temp_cc;
      first_ds = c.t_ds;
    }
    if (c.value < lo) lo = c.value;
    if (c.value > hi) hi = c.value;
    if (c.temp_cc < tlo) tlo = c.temp_cc;
    if (c.temp_cc > thi) thi = c.temp_cc;
    sum += c.value;
    tsum += c.temp_cc;
    last_ds = c.t_ds;
    ++r.samples;
  }
  if (r.samples == 0) return r;
  r.mean = (int32_t)(sum / r.samples);
  r.temp_mean = (int32_t)(tsum / r.samples);
  r.p2p = hi - lo;
  r.temp_p2p = thi - tlo;
  r.span_ms = (last_ds - first_ds) * 100u;
  const uint64_t newest_age = now_ms > (uint64_t)last_ds * 100ull ? now_ms - (uint64_t)last_ds * 100ull : 0;
  r.covered = r.samples >= min_samples && r.span_ms + 1500u >= window_ms && newest_age <= 3000u;
  r.stable = r.covered && r.p2p <= max_p2p && r.temp_p2p <= max_temp_p2p;
  return r;
}

int32_t ecStabilityLimitCuscm(const ElectrodeSpec &spec, int32_t mean_cuscm) {
  const int32_t by_res = 3 * spec.ec_res_cuscm;
  const int32_t by_mean = (int32_t)(((int64_t)(mean_cuscm < 0 ? -mean_cuscm : mean_cuscm) * 5 + 500) / 1000);
  return by_res > by_mean ? by_res : by_mean;
}

int32_t ecVerifyToleranceCuscm(const ElectrodeSpec &spec, int32_t stated_uncertainty_cuscm) {
  int32_t t = spec.accuracy_cuscm;
  if (2 * spec.ec_res_cuscm > t) t = 2 * spec.ec_res_cuscm;
  if (isSetI32(stated_uncertainty_cuscm) && stated_uncertainty_cuscm > t) t = stated_uncertainty_cuscm;
  return t;
}

// ===========================================================================
//  Operations
// ===========================================================================
const char *sensorOpName(uint8_t t) {
  switch (t) {
  case kSopTestLink: return "test_link";
  case kSopReadConfig: return "read_config";
  case kSopSetAddress: return "set_address";
  case kSopSetBaud: return "set_baud";
  case kSopSetParity: return "set_parity";
  case kSopDisableReporting: return "disable_reporting";
  case kSopReportingTestStart: return "reporting_test_start";
  case kSopReportingTestStop: return "reporting_test_stop";
  case kSopCalBegin: return "calibration_begin";
  case kSopCalImmersed: return "calibration_immersed";
  case kSopCalPoint: return "calibration_point";
  case kSopCalFinish: return "calibration_finish";
  case kSopCalCancel: return "calibration_cancel";
  case kSopDiscover: return "discover";
  case kSopDiscoverCancel: return "discover_cancel";
  case kSopVendorAddressQuery: return "vendor_address_query";
  case kSopSetHostTuple: return "set_host_tuple";
  case kSopTrace: return "trace";
  case kSopResolveUnknown: return "resolve_unknown";
  default: return "none";
  }
}

bool sensorOpFromName(const char *s, uint8_t *out) {
  if (s == NULL) return false;
  for (uint8_t t = kSopTestLink; t <= kSopResolveUnknown; ++t) {
    if (strcmp(s, sensorOpName(t)) == 0) {
      *out = t;
      return true;
    }
  }
  return false;
}

const char *sensorOpStateName(uint8_t s) {
  switch (s) {
  case kSopQueued: return "QUEUED";
  case kSopRunning: return "RUNNING";
  case kSopAcknowledged: return "ACKNOWLEDGED";
  case kSopVerified: return "VERIFIED";
  case kSopFailed: return "FAILED";
  case kSopOutcomeUnknown: return "OUTCOME_UNKNOWN";
  case kSopCancelled: return "CANCELLED";
  default: return "UNKNOWN";
  }
}

// ===========================================================================
//  Journal
// ===========================================================================
bool serialTupleValid(const SerialTuple &t, bool extended_address) {
  const uint8_t max_addr = extended_address ? 253 : 247;
  return t.address >= 1 && t.address <= max_addr && phecSupportedBaud(t.baud) && t.parity <= kParityEven;
}

bool serialTupleEqual(const SerialTuple &a, const SerialTuple &b) {
  return a.address == b.address && a.baud == b.baud && a.parity == b.parity;
}

const char *calResultName(uint8_t r) {
  switch (r) {
  case kCalResAcknowledged: return "acknowledged";
  case kCalResVerified: return "verified";
  case kCalResVerifyFailed: return "verification_failed";
  case kCalResOutcomeUnknown: return "outcome_unknown";
  case kCalResCancelled: return "cancelled";
  default: return "none";
  }
}

void sensorJournalInit(SensorJournal *j) {
  memset(j, 0, sizeof(*j));
  j->revision = 1;
  // The documented factory tuple (manual p. 19): 9600 baud, 8N1, address 1.
  // It is used as-is only by an installation that has never confirmed one.
  j->host.address = 1;
  j->host.baud = 9600u;
  j->host.parity = kParityNone;
  j->lkw = j->host;
  j->pending_old = j->host;
  j->pending_new = j->host;
}

void sensorJournalAddRecord(SensorJournal *j, const CalRecord &r) {
  if (j->history_count == kCalHistoryMax) {
    memmove(&j->history[0], &j->history[1], sizeof(CalRecord) * (kCalHistoryMax - 1));
    --j->history_count;
  }
  j->history[j->history_count++] = r;
}

const CalRecord *sensorJournalLastCalibration(const SensorJournal &j, uint8_t kind) {
  for (int i = (int)j.history_count - 1; i >= 0; --i) {
    const CalRecord &r = j.history[i];
    if (r.kind == kind && (r.result == kCalResVerified || r.result == kCalResAcknowledged)) return &r;
  }
  return NULL;
}

namespace {

void encodeTuple(ByteWriter &w, const SerialTuple &t) {
  w.u8(t.address);
  w.u32(t.baud);
  w.u8(t.parity);
}

void decodeTuple(ByteReader &r, SerialTuple *t) {
  t->address = r.u8();
  t->baud = r.u32();
  t->parity = r.u8();
}

}  // namespace

size_t encodeSensorJournal(const SensorJournal &j, uint8_t *out, size_t cap) {
  ByteWriter w(out, cap);
  w.u16(kSensorJournalFormat);
  w.u16(j.revision);
  w.u16(j.calibration_revision);
  encodeTuple(w, j.host);
  w.u8(j.host_confirmed);
  encodeTuple(w, j.lkw);
  w.u8(j.lkw_valid);
  w.u8(j.pending_kind);
  w.u8(j.pending_state);
  encodeTuple(w, j.pending_old);
  encodeTuple(w, j.pending_new);
  w.u16(j.pending_value);
  w.u32(j.pending_op_id);
  w.u16(j.pending_boot);
  w.u8(j.maint_kind);
  w.u16(j.maint_boot);
  for (int i = 0; i < 3; ++i) w.u8(j.maint_steps[i]);
  w.u8(j.unknown_kind);
  const uint8_t n = j.history_count > kCalHistoryMax ? (uint8_t)kCalHistoryMax : j.history_count;
  w.u8(n);
  for (uint8_t i = 0; i < n; ++i) {
    const CalRecord &r = j.history[i];
    w.u8(r.kind);
    w.u8(r.point);
    w.u8(r.result);
    w.i32(r.reference);
    w.i32(r.before);
    w.i32(r.after);
    w.i32(r.temp_cc);
    w.i64(r.utc_ms);
    w.u16(r.boot_seq);
    w.u32(r.mono_s);
    w.u16(r.calibration_revision);
    w.str(r.note, sizeof(r.note));
  }
  if (!w.ok) return 0;
  const uint32_t crc = crc32(out, w.at);
  w.u32(crc);
  return w.ok ? w.at : 0;
}

bool decodeSensorJournal(const uint8_t *in, size_t len, SensorJournal *out) {
  if (len < 6) return false;
  const uint32_t stored = (uint32_t)in[len - 4] | ((uint32_t)in[len - 3] << 8) | ((uint32_t)in[len - 2] << 16) |
                          ((uint32_t)in[len - 1] << 24);
  if (crc32(in, len - 4) != stored) return false;
  ByteReader r(in, len - 4);
  if (r.u16() != kSensorJournalFormat) return false;
  SensorJournal j;
  sensorJournalInit(&j);
  j.revision = r.u16();
  j.calibration_revision = r.u16();
  decodeTuple(r, &j.host);
  j.host_confirmed = r.u8();
  decodeTuple(r, &j.lkw);
  j.lkw_valid = r.u8();
  j.pending_kind = r.u8();
  j.pending_state = r.u8();
  decodeTuple(r, &j.pending_old);
  decodeTuple(r, &j.pending_new);
  j.pending_value = r.u16();
  j.pending_op_id = r.u32();
  j.pending_boot = r.u16();
  j.maint_kind = r.u8();
  j.maint_boot = r.u16();
  for (int i = 0; i < 3; ++i) j.maint_steps[i] = r.u8();
  j.unknown_kind = r.u8();
  const uint8_t n = r.u8();
  if (n > kCalHistoryMax) return false;
  j.history_count = n;
  for (uint8_t i = 0; i < n; ++i) {
    CalRecord &c = j.history[i];
    c.kind = r.u8();
    c.point = r.u8();
    c.result = r.u8();
    c.reference = r.i32();
    c.before = r.i32();
    c.after = r.i32();
    c.temp_cc = r.i32();
    c.utc_ms = r.i64();
    c.boot_seq = r.u16();
    c.mono_s = r.u32();
    c.calibration_revision = r.u16();
    r.str(c.note, sizeof(c.note));
  }
  if (!r.atEnd()) return false;
  if (!phecSupportedBaud(j.host.baud) || j.host.address == 0) return false;
  *out = j;
  return true;
}

}  // namespace hc
