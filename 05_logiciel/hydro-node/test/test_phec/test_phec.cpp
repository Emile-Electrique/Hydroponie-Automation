// The PHEC instrument on Modbus RTU: frames, validation, decoding, the
// acquisition-quality state machine, calibration arithmetic and the journal.
//
// The golden frames are the independent vectors of the migration note
// (Claude_Hydroponics_RS485_PHEC_Update.md section 10), checked byte for byte.
// They are protocol fixtures, not observations of the installed instrument.

#include <unity.h>

#include <cstring>

#include "hc_config.h"
#include "hc_phec.h"

using namespace hc;

void setUp(void) {}
void tearDown(void) {}

static void assertFrame(const uint8_t *expected, const uint8_t *actual, size_t n) {
  TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, actual, n);
}

// Builds a complete frame from a payload with an independently computed CRC.
static size_t withCrc(const uint8_t *payload, size_t n, uint8_t *out) {
  memcpy(out, payload, n);
  const uint16_t crc = modbusCrc16(payload, n);
  out[n] = (uint8_t)(crc & 0xFF);
  out[n + 1] = (uint8_t)(crc >> 8);
  return n + 2;
}

// ===========================================================================
//  Golden request frames
// ===========================================================================
static void test_request_frames_match_the_golden_vectors(void) {
  RtuRequest r;
  rtuMakeRead(&r, 1, kPhecRegPh, 5);
  const uint8_t read5[] = {0x01, 0x03, 0x00, 0x00, 0x00, 0x05, 0x85, 0xC9};
  assertFrame(read5, r.frame, 8);

  rtuMakeVendorAddressQuery(&r);
  const uint8_t vendor[] = {0xFE, 0x03, 0x00, 0x30, 0x00, 0x01, 0x90, 0x0A};
  assertFrame(vendor, r.frame, 8);
  TEST_ASSERT_TRUE(r.vendor_query);

  rtuMakeWrite(&r, 1, kPhecRegAddress, 2);
  const uint8_t addr2[] = {0x01, 0x06, 0x00, 0x30, 0x00, 0x02, 0x08, 0x04};
  assertFrame(addr2, r.frame, 8);

  uint16_t code = 0;
  TEST_ASSERT_TRUE(phecBaudCode(4800, &code));
  rtuMakeWrite(&r, 1, kPhecRegBaud, code);
  const uint8_t baud4800[] = {0x01, 0x06, 0x00, 0x31, 0x48, 0x00, 0xEE, 0x05};
  assertFrame(baud4800, r.frame, 8);

  rtuMakeWrite(&r, 1, kPhecRegReport, 2);
  const uint8_t report2[] = {0x01, 0x06, 0x00, 0x33, 0x00, 0x02, 0xF8, 0x04};
  assertFrame(report2, r.frame, 8);

  const uint8_t ph400[] = {0x01, 0x06, 0x00, 0x6A, 0x00, 0x01, 0x68, 0x16};
  const uint8_t ph686[] = {0x01, 0x06, 0x00, 0x6A, 0x00, 0x02, 0x28, 0x17};
  const uint8_t ph918[] = {0x01, 0x06, 0x00, 0x6A, 0x00, 0x03, 0xE9, 0xD7};
  rtuMakeWrite(&r, 1, kPhecRegPhCal, 1);
  assertFrame(ph400, r.frame, 8);
  rtuMakeWrite(&r, 1, kPhecRegPhCal, 2);
  assertFrame(ph686, r.frame, 8);
  rtuMakeWrite(&r, 1, kPhecRegPhCal, 3);
  assertFrame(ph918, r.frame, 8);

  rtuMakeWrite(&r, 1, kPhecRegEcCal, 1);
  const uint8_t ec[] = {0x01, 0x06, 0x00, 0x7F, 0x00, 0x01, 0x79, 0xD2};
  assertFrame(ec, r.frame, 8);
}

// ===========================================================================
//  The example reply
// ===========================================================================
static const uint8_t kGoldenReply[] = {0x01, 0x03, 0x0A, 0x02, 0xAE, 0x04, 0xD2, 0x00,
                                       0xFF, 0x02, 0x69, 0x03, 0x22, 0x87, 0xBC};

static void test_corrected_golden_reply_decodes_all_five_values(void) {
  RtuRequest req;
  rtuMakeRead(&req, 1, kPhecRegPh, 5);
  TEST_ASSERT_EQUAL_UINT32(15, rtuResponseLength(req, kGoldenReply, sizeof(kGoldenReply)));
  RtuReply rep;
  rtuValidate(req, kGoldenReply, sizeof(kGoldenReply), &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuOk, rep.status);
  TEST_ASSERT_EQUAL_UINT8(5, rep.count);

  PhecMeasurement m;
  phecDecode(rep.regs, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_INT32(6860, m.value[kPhecPh]);         // pH 6.86
  TEST_ASSERT_EQUAL_INT32(123400, m.value[kPhecEc]);       // 1234 uS/cm
  TEST_ASSERT_EQUAL_INT32(1234, ecCentiToUscm(m.value[kPhecEc]));  // = 1.234 mS/cm
  TEST_ASSERT_EQUAL_INT32(2550, m.value[kPhecTemp]);       // 25.5 degC
  TEST_ASSERT_EQUAL_INT32(61700, m.value[kPhecTds]);       // 617 ppm
  TEST_ASSERT_EQUAL_INT32(80200, m.value[kPhecSalinity]);  // 802 ppm
  for (int i = 0; i < kPhecChannels; ++i) TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[i]);
  TEST_ASSERT_FALSE(m.ec_saturated);
}

// The manual prints this reply with CRC bytes 23 70, which do not match its
// payload. It must be rejected -- CRC checking is never weakened to accept it.
static void test_the_manuals_printed_crc_and_bit_errors_are_rejected(void) {
  RtuRequest req;
  rtuMakeRead(&req, 1, kPhecRegPh, 5);
  uint8_t bad[sizeof(kGoldenReply)];
  memcpy(bad, kGoldenReply, sizeof(bad));
  bad[13] = 0x23;
  bad[14] = 0x70;
  RtuReply rep;
  rtuValidate(req, bad, sizeof(bad), &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuBadCrc, rep.status);
  TEST_ASSERT_EQUAL_UINT8(0, rep.count);

  // Every single-bit corruption of the payload is caught.
  for (size_t byte = 0; byte < 13; ++byte) {
    for (int bit = 0; bit < 8; ++bit) {
      memcpy(bad, kGoldenReply, sizeof(bad));
      bad[byte] ^= (uint8_t)(1u << bit);
      rtuValidate(req, bad, sizeof(bad), &rep);
      TEST_ASSERT_NOT_EQUAL(kRtuOk, rep.status);
    }
  }
}

// ===========================================================================
//  Transaction context
// ===========================================================================
static void test_chunked_extra_and_foreign_frames(void) {
  RtuRequest req;
  rtuMakeRead(&req, 1, kPhecRegPh, 5);
  RtuReply rep;
  // Arriving one byte at a time: never complete before the 15th byte, and the
  // length is known as soon as the byte count is.
  for (size_t n = 0; n < sizeof(kGoldenReply); ++n) {
    rtuValidate(req, kGoldenReply, n, &rep);
    TEST_ASSERT_EQUAL_UINT8_MESSAGE(kRtuPending, rep.status, "a partial frame was accepted");
    if (n >= 3) TEST_ASSERT_EQUAL_UINT32(15, rtuResponseLength(req, kGoldenReply, n));
  }
  // A trailing byte is not silently dropped: the frame is refused.
  uint8_t longer[sizeof(kGoldenReply) + 1];
  memcpy(longer, kGoldenReply, sizeof(kGoldenReply));
  longer[sizeof(kGoldenReply)] = 0x00;
  rtuValidate(req, longer, sizeof(longer), &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuExtraBytes, rep.status);

  // A well-formed reply from another slave.
  uint8_t other[16];
  const uint8_t payload2[] = {0x02, 0x03, 0x0A, 0x02, 0xAE, 0x04, 0xD2, 0x00, 0xFF, 0x02, 0x69, 0x03, 0x22};
  size_t n2 = withCrc(payload2, sizeof(payload2), other);
  rtuValidate(req, other, n2, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuWrongAddress, rep.status);

  // An FC06 echo is never a measurement.
  uint8_t echo[8];
  const uint8_t echo_payload[] = {0x01, 0x06, 0x00, 0x00, 0x00, 0x05};
  n2 = withCrc(echo_payload, sizeof(echo_payload), echo);
  rtuValidate(req, echo, n2, &rep);
  TEST_ASSERT_NOT_EQUAL(kRtuOk, rep.status);

  // A byte count that disagrees with the five registers requested.
  uint8_t short4[16];
  const uint8_t p4[] = {0x01, 0x03, 0x08, 0x02, 0xAE, 0x04, 0xD2, 0x00, 0xFF, 0x02, 0x69};
  n2 = withCrc(p4, sizeof(p4), short4);
  rtuValidate(req, short4, n2, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuWrongByteCount, rep.status);

  // A Modbus exception is recognised, with its code, at its own length.
  uint8_t ex[5];
  const uint8_t exp[] = {0x01, 0x83, 0x02};
  n2 = withCrc(exp, sizeof(exp), ex);
  TEST_ASSERT_EQUAL_UINT32(5, rtuResponseLength(req, ex, 2));
  rtuValidate(req, ex, n2, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuException, rep.status);
  TEST_ASSERT_EQUAL_UINT8(2, rep.exception);
}

static void test_write_echo_must_repeat_the_request(void) {
  RtuRequest req;
  rtuMakeWrite(&req, 1, kPhecRegPhCal, 1);
  RtuReply rep;
  rtuValidate(req, req.frame, 8, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuOk, rep.status);
  // An echo carrying another value acknowledges another write.
  uint8_t other[8];
  const uint8_t p[] = {0x01, 0x06, 0x00, 0x6A, 0x00, 0x02};
  withCrc(p, sizeof(p), other);
  rtuValidate(req, other, 8, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuWrongEcho, rep.status);
}

static void test_vendor_address_query_has_its_own_validation(void) {
  RtuRequest req;
  rtuMakeVendorAddressQuery(&req);
  RtuReply rep;
  uint8_t f[8];
  const uint8_t from_fe[] = {0xFE, 0x03, 0x02, 0x00, 0x05};
  size_t n = withCrc(from_fe, sizeof(from_fe), f);
  rtuValidate(req, f, n, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuOk, rep.status);
  TEST_ASSERT_EQUAL_UINT16(5, rep.regs[0]);
  // From its real address, which must then be the value it reports.
  const uint8_t from_5[] = {0x05, 0x03, 0x02, 0x00, 0x05};
  n = withCrc(from_5, sizeof(from_5), f);
  rtuValidate(req, f, n, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuOk, rep.status);
  const uint8_t from_7[] = {0x07, 0x03, 0x02, 0x00, 0x05};
  n = withCrc(from_7, sizeof(from_7), f);
  rtuValidate(req, f, n, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuWrongAddress, rep.status);
  // The ordinary path still rejects a reply addressed from 0xFE.
  RtuRequest normal;
  rtuMakeRead(&normal, 1, kPhecRegAddress, 1);
  n = withCrc(from_fe, sizeof(from_fe), f);
  rtuValidate(normal, f, n, &rep);
  TEST_ASSERT_EQUAL_UINT8(kRtuWrongAddress, rep.status);
}

// ===========================================================================
//  Decoding
// ===========================================================================
static void test_signed_temperature_and_every_electrode_profile(void) {
  uint16_t raw[5] = {686, 14650, 0xFFCE, 7325, 9000};
  PhecMeasurement m;
  // -5.0 degC: decoded correctly, but outside the assembly's 0-60 degC range.
  phecDecode(raw, kElectrodeK0_1, &m);
  TEST_ASSERT_EQUAL_INT32(-500, m.decoded[kPhecTemp]);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.value[kPhecTemp]);
  TEST_ASSERT_EQUAL_UINT8(kQualOutsideOperating, m.quality[kPhecTemp]);
  // K = 0.1: 14650 counts = 146.50 uS/cm; 7325 = 73.25 ppm.
  TEST_ASSERT_EQUAL_INT32(14650, m.value[kPhecEc]);
  TEST_ASSERT_EQUAL_INT32(7325, m.value[kPhecTds]);
  // 90.00 ppm salinity is inside 0-130 ppm.
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecSalinity]);

  raw[kPhecTemp] = 0x00FF;
  phecDecode(raw, kElectrodeK0_1, &m);
  TEST_ASSERT_EQUAL_INT32(2550, m.value[kPhecTemp]);

  // K = 10: 12850 counts are 12850 uS/cm, never 128500.
  raw[kPhecEc] = 12850;
  phecDecode(raw, kElectrodeK10, &m);
  TEST_ASSERT_EQUAL_INT32(1285000, m.value[kPhecEc]);
  TEST_ASSERT_EQUAL_INT32(12850, ecCentiToUscm(m.value[kPhecEc]));

  // No confirmed profile: EC, TDS and salinity are never interpreted, while
  // pH and temperature remain usable.
  phecDecode(raw, kElectrodeUnconfirmed, &m);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.value[kPhecEc]);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.decoded[kPhecEc]);
  TEST_ASSERT_EQUAL_UINT8(kQualProfileUnconfirmed, m.quality[kPhecEc]);
  TEST_ASSERT_EQUAL_UINT8(kQualProfileUnconfirmed, m.quality[kPhecTds]);
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecPh]);
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecTemp]);

  // pH above 14 keeps its raw evidence and is not usable (never clamped).
  raw[kPhecPh] = 1500;
  phecDecode(raw, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_INT32(15000, m.decoded[kPhecPh]);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.value[kPhecPh]);
  TEST_ASSERT_EQUAL_UINT8(kQualOutOfRange, m.quality[kPhecPh]);
}

static void test_full_scale_is_flagged_and_beyond_it_is_invalid(void) {
  uint16_t raw[5] = {600, 1998, 250, 900, 1100};
  PhecMeasurement m;
  phecDecode(raw, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecEc]);
  raw[kPhecEc] = 1999;  // within one resolution step of 2000 uS/cm
  phecDecode(raw, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_UINT8(kQualSaturated, m.quality[kPhecEc]);
  TEST_ASSERT_TRUE(m.ec_saturated);
  TEST_ASSERT_EQUAL_INT32(199900, m.value[kPhecEc]);  // kept for display, not for correction
  raw[kPhecEc] = 2001;
  phecDecode(raw, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_UINT8(kQualOutOfRange, m.quality[kPhecEc]);
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.value[kPhecEc]);
  // An isolated TDS/salinity excursion is visible on its own channel only.
  raw[kPhecEc] = 1200;
  raw[kPhecTds] = 1100;
  phecDecode(raw, kElectrodeK1, &m);
  TEST_ASSERT_EQUAL_UINT8(kQualOutOfRange, m.quality[kPhecTds]);
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecEc]);
}

static void test_ec_targets_outside_the_profile_range_are_refused(void) {
  SensorConfig s;
  sensorDefaults(&s);
  TEST_ASSERT_TRUE(ecTargetOutsideSensorRange(s, 1500));  // no profile: never assumed
  s.electrode = kElectrodeK1;
  TEST_ASSERT_FALSE(ecTargetOutsideSensorRange(s, 1500));
  TEST_ASSERT_FALSE(ecTargetOutsideSensorRange(s, 1998));
  TEST_ASSERT_TRUE(ecTargetOutsideSensorRange(s, 1999));
  TEST_ASSERT_TRUE(ecTargetOutsideSensorRange(s, 2500));  // 2.5 mS/cm on a K = 1.0 cell
  s.electrode = kElectrodeK10;
  TEST_ASSERT_FALSE(ecTargetOutsideSensorRange(s, 2500));
}

static void test_vendor_baud_codes_and_bus_timing(void) {
  uint16_t code = 0;
  uint32_t baud = 0;
  TEST_ASSERT_TRUE(phecBaudCode(9600, &code));
  TEST_ASSERT_EQUAL_HEX16(0x9600, code);
  TEST_ASSERT_TRUE(phecBaudCode(115200, &code));
  TEST_ASSERT_EQUAL_HEX16(0x1152, code);
  TEST_ASSERT_TRUE(phecBaudFromCode(0x1920, &baud));
  TEST_ASSERT_EQUAL_UINT32(19200, baud);
  TEST_ASSERT_FALSE(phecBaudCode(38400, &code));
  TEST_ASSERT_FALSE(phecBaudCode(2400, &code));
  TEST_ASSERT_FALSE(phecBaudFromCode(9600, &baud));  // the binary value is not a code
  // 8N1 at 9600: 10 bits per character, 3.5 characters of silence.
  TEST_ASSERT_EQUAL_UINT32(1042, rtuCharUs(9600, kParityNone));
  TEST_ASSERT_EQUAL_UINT32(3647, rtuInterFrameUs(9600, kParityNone));
  TEST_ASSERT_EQUAL_UINT32(1750, rtuInterFrameUs(57600, kParityNone));
  TEST_ASSERT_EQUAL_UINT32(1146, rtuCharUs(9600, kParityEven));
  TEST_ASSERT_EQUAL_STRING("none", phecParityCodeMeaning(0));
  TEST_ASSERT_EQUAL_STRING("odd_unconfirmed", phecParityCodeMeaning(1));
}

static void test_timing_settings_must_be_coherent(void) {
  SensorConfig s;
  sensorDefaults(&s);
  ValidationError e;
  TEST_ASSERT_TRUE_MESSAGE(validateSensor(s, &e), e.message);
  s.read_retries = 2;  // three attempts of ~380 ms at 4800 baud do not fit in 1 s
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  s.read_retries = 0;
  s.response_timeout_ms = 1000;
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  s.poll_period_ms = 2000;
  s.freshness_ms = 4000;
  TEST_ASSERT_TRUE_MESSAGE(validateSensor(s, &e), e.message);
  s.freshness_ms = 3000;  // below two periods
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  sensorDefaults(&s);
  s.freshness_ms = 12000;
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  sensorDefaults(&s);
  s.transceiver = kXcvrManualDeRe;  // needs a verified direction pin
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  s.de_pin = 17;  // the spare MOSFET output is never reused silently
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  s.de_pin = 4;   // a pump output
  TEST_ASSERT_FALSE(validateSensor(s, &e));
  s.de_pin = 21;
  TEST_ASSERT_TRUE_MESSAGE(validateSensor(s, &e), e.message);
  s.tx_pin = 17;
  TEST_ASSERT_FALSE(validateSensor(s, &e));
}

// ===========================================================================
//  Acquisition quality
// ===========================================================================
static const uint16_t kRawOk[5] = {600, 1200, 220, 600, 780};

static void readyQuality(AcquisitionQuality *q, uint64_t *now) {
  SensorConfig s;
  sensorDefaults(&s);
  s.transceiver = kXcvrAutoDirection;
  s.electrode = kElectrodeK1;
  QualityParams p;
  qualityParamsFrom(s, &p);
  q->configure(p, *now);
  q->setReportingVerified(true);
}

static void test_a_new_link_settles_and_qualifies_before_it_is_ready(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  TEST_ASSERT_EQUAL_UINT8(kLinkNotConfigured, q.link());
  TEST_ASSERT_EQUAL_UINT8(kGateWiringUnconfirmed, q.gate(false, now));
  readyQuality(&q, &now);
  TEST_ASSERT_EQUAL_UINT8(kLinkConnecting, q.link());
  TEST_ASSERT_EQUAL_UINT8(kGateOffline, q.gate(false, now));
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kLinkOnline, q.link());
  TEST_ASSERT_EQUAL_UINT8(kGateSettling, q.gate(false, now));
  // Polling continues through the settling time.
  for (int i = 0; i < 10; ++i) {
    now += 1000;
    q.onSuccess(kRawOk, now);
  }
  now += 1000;
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q.gate(false, now));
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q.gate(true, now));
  TEST_ASSERT_EQUAL_INT32(6000, q.phControl());
  TEST_ASSERT_EQUAL_INT32(1200, q.ecControlUscm());
  TEST_ASSERT_EQUAL_UINT8(kMeasValid, q.state(now));
}

static void settleReady(AcquisitionQuality *q, uint64_t *now) {
  readyQuality(q, now);
  for (int i = 0; i < 15; ++i) {
    *now += 1000;
    q->onSuccess(kRawOk, *now);
  }
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q->gate(false, *now));
}

static void test_one_failed_poll_degrades_three_take_the_link_offline(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  now += 1000;
  q.onFailure(now);
  TEST_ASSERT_EQUAL_UINT8(kLinkDegraded, q.link());
  TEST_ASSERT_EQUAL_UINT8(kGateDegraded, q.gate(false, now));
  TEST_ASSERT_FALSE(sensorGateIsFault(kGateDegraded));  // inhibits, does not fault
  // Recovery requalifies: three new consecutive good polls.
  now += 1000;
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kGateQualifying, q.gate(false, now));
  now += 1000;
  q.onSuccess(kRawOk, now);
  now += 1000;
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q.gate(false, now));
  // Three consecutive failures: offline, a fault gate.
  for (int i = 0; i < 3; ++i) {
    now += 1000;
    q.onFailure(now);
  }
  TEST_ASSERT_EQUAL_UINT8(kLinkOffline, q.link());
  TEST_ASSERT_EQUAL_UINT8(kGateOffline, q.gate(false, now));
  TEST_ASSERT_TRUE(sensorGateIsFault(kGateOffline));
  // The last values stay visible as diagnostics but are not control values.
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, q.phControl());
  TEST_ASSERT_EQUAL_UINT8(kMeasStale, q.state(now));
}

static void test_freshness_expires_before_three_failures_when_polls_are_slow(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  // Nothing at all for 3.5 s (a hung worker publishes nothing): stale.
  now += 3500;
  TEST_ASSERT_EQUAL_UINT8(kGateStale, q.gate(false, now));
  TEST_ASSERT_TRUE(sensorGateIsFault(kGateStale));
}

static void test_reporting_must_be_verified_off_before_dosing(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  q.setReportingVerified(false);
  TEST_ASSERT_EQUAL_UINT8(kGateReportingUnverified, q.gate(false, now));
  TEST_ASSERT_TRUE(sensorGateIsFault(kGateReportingUnverified));
}

static void test_profile_change_is_a_boundary_and_ec_needs_a_profile(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  const uint32_t before = q.boundaries();
  SensorConfig s;
  sensorDefaults(&s);
  s.transceiver = kXcvrAutoDirection;
  s.electrode = kElectrodeK10;
  QualityParams p;
  qualityParamsFrom(s, &p);
  TEST_ASSERT_TRUE(q.configure(p, now));
  TEST_ASSERT_EQUAL_UINT32(before + 1, q.boundaries());
  TEST_ASSERT_NOT_EQUAL(kGateReady, q.gate(true, now));
  TEST_ASSERT_EQUAL_INT32(120000, q.last().value[kPhecEc]);  // re-decoded under K = 10
  s.electrode = kElectrodeUnconfirmed;
  qualityParamsFrom(s, &p);
  q.configure(p, now);
  now += 1000;
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kGateProfileUnconfirmed, q.gate(true, now));
  TEST_ASSERT_NOT_EQUAL(kGateProfileUnconfirmed, q.gate(false, now));  // pH never needs it
}

// The installed converter with the electrode constant still unknown: the bus
// is read, pH and temperature qualify and the pH loop may become ready, while
// EC, TDS and salinity keep their raw words and wait for the profile.
static void test_unknown_electrode_still_acquires_ph_and_temperature(void) {
  SensorConfig s;
  sensorDefaults(&s);
  TEST_ASSERT_EQUAL_UINT8(kXcvrAutoDirection, s.transceiver);
  TEST_ASSERT_EQUAL_UINT8(kElectrodeUnconfirmed, s.electrode);
  AcquisitionQuality q;
  QualityParams p;
  qualityParamsFrom(s, &p);
  uint64_t now = 1000;
  q.configure(p, now);
  q.setReportingVerified(true);
  for (int i = 0; i < 12; ++i) {  // past the 10 s settling, more than three good polls
    now += 1000;
    q.onSuccess(kRawOk, now);
  }
  const PhecMeasurement &m = q.last();
  TEST_ASSERT_EQUAL_UINT8(kLinkOnline, q.link());
  TEST_ASSERT_EQUAL_UINT8(kMeasValid, q.state(now));
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecPh]);
  TEST_ASSERT_EQUAL_UINT8(kQualOk, m.quality[kPhecTemp]);
  TEST_ASSERT_EQUAL_INT32(6000, m.value[kPhecPh]);    // raw 600 = pH 6.00
  TEST_ASSERT_EQUAL_INT32(2200, m.value[kPhecTemp]);  // raw 220 = 22.0 degC
  for (int ch = kPhecEc; ch < kPhecChannels; ++ch) {
    if (ch == kPhecTemp) continue;
    TEST_ASSERT_EQUAL_UINT16(kRawOk[ch], m.raw[ch]);
    TEST_ASSERT_EQUAL_INT32(kUnsetI32, m.value[ch]);
    TEST_ASSERT_EQUAL_UINT8(kQualProfileUnconfirmed, m.quality[ch]);
  }
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q.gate(false, now));
  TEST_ASSERT_EQUAL_UINT8(kGateProfileUnconfirmed, q.gate(true, now));
  TEST_ASSERT_EQUAL_INT32(6000, q.phControl());
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, q.ecControlUscm());
}

static void test_invalid_temperature_or_channel_blocks_the_loops(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  uint16_t raw[5] = {600, 1200, 0xFFCE, 600, 780};  // -5 degC
  now += 1000;
  q.onSuccess(raw, now);
  TEST_ASSERT_EQUAL_UINT8(kGateTemperature, q.gate(false, now));
  TEST_ASSERT_EQUAL_UINT8(kGateTemperature, q.gate(true, now));
  raw[kPhecTemp] = 220;
  raw[kPhecPh] = 1500;
  now += 1000;
  q.onSuccess(raw, now);
  TEST_ASSERT_EQUAL_UINT8(kGateChannelInvalid, q.gate(false, now));
  TEST_ASSERT_NOT_EQUAL(kGateChannelInvalid, q.gate(true, now));  // EC loop does not need pH
  // EC at full scale inhibits the EC loop only, and is not a fault.
  raw[kPhecPh] = 600;
  raw[kPhecEc] = 1999;
  for (int i = 0; i < 4; ++i) {
    now += 1000;
    q.onSuccess(raw, now);
  }
  TEST_ASSERT_EQUAL_UINT8(kGateSaturated, q.gate(true, now));
  TEST_ASSERT_FALSE(sensorGateIsFault(kGateSaturated));
  TEST_ASSERT_EQUAL_UINT8(kGateReady, q.gate(false, now));
}

static void test_calibration_readings_never_qualify_control(void) {
  AcquisitionQuality q;
  uint64_t now = 1000;
  settleReady(&q, &now);
  q.setMaintenance(kMaintCalibrationPh);
  for (int i = 0; i < 5; ++i) {
    now += 1000;
    q.onSuccess(kRawOk, now);
  }
  TEST_ASSERT_EQUAL_UINT8(kGateMaintenance, q.gate(false, now));
  TEST_ASSERT_EQUAL_UINT8(kMeasCalibrating, q.state(now));
  TEST_ASSERT_EQUAL_UINT32(0, q.consecutiveGood());
  q.setMaintenance(kMaintNone);
  q.restart(now, 20000);
  now += 1000;
  q.onSuccess(kRawOk, now);
  TEST_ASSERT_EQUAL_UINT8(kGateSettling, q.gate(false, now));
}

static void test_median_window_rejects_a_single_spike(void) {
  Median3 m;
  m.push(6000);
  TEST_ASSERT_FALSE(m.ready());
  m.push(9000);
  m.push(6010);
  TEST_ASSERT_EQUAL_INT32(6010, m.value());
  m.setWindow(1);
  m.push(6200);
  TEST_ASSERT_EQUAL_INT32(6200, m.value());
}

// ===========================================================================
//  Calibration arithmetic and the journal
// ===========================================================================
static void test_calibration_stability_window(void) {
  CalWindow w;
  uint64_t t = 100000;
  for (int i = 0; i <= 20; ++i) {
    w.push(t, 6860 + (i % 2) * 10, 2500);
    t += 1000;
  }
  CalWindow::Result r = w.evaluate(t - 1000, 20000, 10, 30, 20);
  TEST_ASSERT_TRUE(r.covered);
  TEST_ASSERT_TRUE(r.stable);
  TEST_ASSERT_EQUAL_INT32(10, r.p2p);
  w.push(t, 6900, 2500);  // 0.04 pH away: not stable
  r = w.evaluate(t, 20000, 10, 30, 20);
  TEST_ASSERT_FALSE(r.stable);
  // A gap restarts the window: old readings never count as continuity.
  t += 5000;
  w.push(t, 6860, 2500);
  r = w.evaluate(t, 20000, 10, 30, 20);
  TEST_ASSERT_FALSE(r.covered);
  TEST_ASSERT_EQUAL_UINT16(1, r.samples);
}

static void test_ec_calibration_limits_follow_the_profile(void) {
  const ElectrodeSpec *k1 = electrodeSpec(kElectrodeK1);
  TEST_ASSERT_NOT_NULL(k1);
  TEST_ASSERT_EQUAL_INT32(140800, k1->standard_cuscm);  // 1408 uS/cm, not 1413
  TEST_ASSERT_EQUAL_INT32(704, ecStabilityLimitCuscm(*k1, 140800));  // 0.5 % of the mean
  TEST_ASSERT_EQUAL_INT32(2000, ecVerifyToleranceCuscm(*k1, kUnsetI32));  // 1 % of full scale
  const ElectrodeSpec *k01 = electrodeSpec(kElectrodeK0_1);
  TEST_ASSERT_EQUAL_INT32(14650, k01->standard_cuscm);
  TEST_ASSERT_EQUAL_INT32(73, ecStabilityLimitCuscm(*k01, 14650));
  const ElectrodeSpec *k10 = electrodeSpec(kElectrodeK10);
  TEST_ASSERT_EQUAL_INT32(1285000, k10->standard_cuscm);  // 12.85 mS/cm
  TEST_ASSERT_NULL(electrodeSpec(kElectrodeUnconfirmed));
  TEST_ASSERT_EQUAL_INT32(4000, phecPhStandardMph(1));
  TEST_ASSERT_EQUAL_INT32(6860, phecPhStandardMph(2));
  TEST_ASSERT_EQUAL_INT32(9180, phecPhStandardMph(3));
  TEST_ASSERT_EQUAL_INT32(kUnsetI32, phecPhStandardMph(4));  // no 7.00 or 10.01
}

static void test_journal_roundtrip_and_corruption(void) {
  SensorJournal j;
  sensorJournalInit(&j);
  TEST_ASSERT_EQUAL_UINT8(1, j.host.address);
  TEST_ASSERT_EQUAL_UINT32(9600, j.host.baud);
  j.revision = 7;
  j.pending_kind = kPendBaud;
  j.pending_state = kSopOutcomeUnknown;
  j.pending_new.baud = 19200;
  j.maint_kind = kMaintCalibrationPh;
  j.maint_steps[0] = kCalResVerified;
  j.maint_steps[1] = kCalResOutcomeUnknown;
  for (int i = 0; i < 10; ++i) {
    CalRecord r;
    memset(&r, 0, sizeof(r));
    r.kind = 1;
    r.point = (uint8_t)(i % 3 + 1);
    r.result = kCalResVerified;
    r.reference = phecPhStandardMph(r.point);
    r.before = r.reference + 30;
    r.after = r.reference;
    r.temp_cc = 2210;
    r.utc_ms = i == 9 ? kNullI64 : 1790000000000ll + i;
    r.boot_seq = 4;
    r.mono_s = (uint32_t)(100 + i);
    copyString(r.note, sizeof(r.note), "lot A12 exp 2027-05");
    sensorJournalAddRecord(&j, r);
  }
  TEST_ASSERT_EQUAL_UINT8(kCalHistoryMax, j.history_count);  // bounded ring
  static uint8_t buf[kSensorJournalEncodedMax];
  const size_t n = encodeSensorJournal(j, buf, sizeof(buf));
  TEST_ASSERT_TRUE(n > 0);
  SensorJournal back;
  TEST_ASSERT_TRUE(decodeSensorJournal(buf, n, &back));
  TEST_ASSERT_EQUAL_UINT16(7, back.revision);
  TEST_ASSERT_EQUAL_UINT8(kPendBaud, back.pending_kind);
  TEST_ASSERT_EQUAL_UINT8(kSopOutcomeUnknown, back.pending_state);
  TEST_ASSERT_EQUAL_UINT32(19200, back.pending_new.baud);
  TEST_ASSERT_EQUAL_UINT8(kCalResOutcomeUnknown, back.maint_steps[1]);
  TEST_ASSERT_EQUAL_INT64(kNullI64, back.history[kCalHistoryMax - 1].utc_ms);  // no invented date
  TEST_ASSERT_EQUAL_STRING("lot A12 exp 2027-05", back.history[0].note);
  const CalRecord *last = sensorJournalLastCalibration(back, 1);
  TEST_ASSERT_NOT_NULL(last);
  buf[10] ^= 0x01;
  TEST_ASSERT_FALSE(decodeSensorJournal(buf, n, &back));
}

static void test_operation_vocabulary(void) {
  uint8_t t = 0;
  TEST_ASSERT_TRUE(sensorOpFromName("calibration_point", &t));
  TEST_ASSERT_EQUAL_UINT8(kSopCalPoint, t);
  TEST_ASSERT_FALSE(sensorOpFromName("write_register", &t));  // no generic register write
  TEST_ASSERT_EQUAL_STRING("OUTCOME_UNKNOWN", sensorOpStateName(kSopOutcomeUnknown));
  TEST_ASSERT_TRUE(sensorOpFinal(kSopVerified));
  TEST_ASSERT_FALSE(sensorOpFinal(kSopAcknowledged));
  SerialTuple st = {248, 9600, kParityNone};
  TEST_ASSERT_FALSE(serialTupleValid(st, false));
  TEST_ASSERT_TRUE(serialTupleValid(st, true));
  st.address = 0;
  TEST_ASSERT_FALSE(serialTupleValid(st, true));  // address 0 is never routine
}

int main(int, char **) {
  UNITY_BEGIN();
  RUN_TEST(test_request_frames_match_the_golden_vectors);
  RUN_TEST(test_corrected_golden_reply_decodes_all_five_values);
  RUN_TEST(test_the_manuals_printed_crc_and_bit_errors_are_rejected);
  RUN_TEST(test_chunked_extra_and_foreign_frames);
  RUN_TEST(test_write_echo_must_repeat_the_request);
  RUN_TEST(test_vendor_address_query_has_its_own_validation);
  RUN_TEST(test_signed_temperature_and_every_electrode_profile);
  RUN_TEST(test_full_scale_is_flagged_and_beyond_it_is_invalid);
  RUN_TEST(test_ec_targets_outside_the_profile_range_are_refused);
  RUN_TEST(test_vendor_baud_codes_and_bus_timing);
  RUN_TEST(test_timing_settings_must_be_coherent);
  RUN_TEST(test_a_new_link_settles_and_qualifies_before_it_is_ready);
  RUN_TEST(test_one_failed_poll_degrades_three_take_the_link_offline);
  RUN_TEST(test_freshness_expires_before_three_failures_when_polls_are_slow);
  RUN_TEST(test_reporting_must_be_verified_off_before_dosing);
  RUN_TEST(test_profile_change_is_a_boundary_and_ec_needs_a_profile);
  RUN_TEST(test_unknown_electrode_still_acquires_ph_and_temperature);
  RUN_TEST(test_invalid_temperature_or_channel_blocks_the_loops);
  RUN_TEST(test_calibration_readings_never_qualify_control);
  RUN_TEST(test_median_window_rejects_a_single_spike);
  RUN_TEST(test_calibration_stability_window);
  RUN_TEST(test_ec_calibration_limits_follow_the_profile);
  RUN_TEST(test_journal_roundtrip_and_corruption);
  RUN_TEST(test_operation_vocabulary);
  return UNITY_END();
}
