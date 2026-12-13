// hc_phec.h -- the PHEC five-in-one water-quality instrument on RS-485 /
// Modbus RTU: frame building and validation, the vendor register map,
// decoding with per-channel quality, the acquisition-quality state machine,
// the calibration-wizard arithmetic and the persisted sensor journal.
//
// Pure and deterministic: no UART, no GPIO, no clock. The firmware's PHEC
// service owns the bus and passes monotonic time in; the host tests drive the
// same code with simulated time and literal frames.
//
// Sources and their standing:
//   * PHEC Five-in-One Sensor Product User Manual V1.1: register map (pp. 18-19),
//     Modbus commands and calibration (pp. 19-23), ranges and accuracy
//     (pp. 3-4). Its printed inconsistencies are handled explicitly below
//     (parity table, the p. 21 response CRC, the K = 0.1 scale).
//   * Modbus over Serial Line V1.02: CRC-16/MODBUS, RTU framing and silence.
//   Everything else here -- polling, filtering, freshness, readiness and the
//   calibration stability criteria -- is APPLICATION DESIGN, not a
//   manufacturer guarantee, and is configurable.
//
// Register addresses are zero-based PDU addresses. PLC labels such as 40001
// are documentation only and are never transmitted.

#pragma once

#include <cstddef>
#include <cstdint>

#include "hc_config.h"
#include "hc_types.h"
#include "hc_util.h"

namespace hc {

// ===========================================================================
//  Modbus RTU
// ===========================================================================
static const uint8_t kFcReadHolding = 0x03;  // this device reads its measurements with FC03
static const uint8_t kFcWriteSingle = 0x06;
// The manual's special address query. It is a VENDOR extension, not standard
// Modbus broadcast: used only for the documented address read, only after the
// operator confirms that a single instrument is connected.
static const uint8_t kVendorQueryAddress = 0xFE;

enum {
  kRtuRequestBytes = 8,   // every request this driver sends: FC03 or FC06
  kRtuMaxRegisters = 8,
  kRtuMaxFrame = 5 + 2 * kRtuMaxRegisters,  // longest response accepted
};

// CRC-16/MODBUS: initial 0xFFFF, reflected polynomial 0xA001, no final XOR.
// The low byte is transmitted first.
uint16_t modbusCrc16(const uint8_t *data, size_t len);

enum RtuStatus : uint8_t {
  kRtuPending = 0,          // not a complete frame yet
  kRtuOk = 1,
  kRtuException = 2,        // a well-formed exception response
  kRtuBadCrc = 3,
  kRtuWrongAddress = 4,
  kRtuWrongFunction = 5,
  kRtuWrongByteCount = 6,
  kRtuWrongEcho = 7,        // an FC06 echo that differs from the request
  kRtuExtraBytes = 8,       // more bytes than the expected response
  kRtuTimeout = 9,          // assigned by the transport
  kRtuUartError = 10,       // parity / framing / overflow during the exchange
  kRtuTruncated = 11,       // bytes arrived but the frame never completed
  kRtuBusError = 12,        // the transport could not transmit
};
const char *rtuStatusName(uint8_t s);

// RTU carries no transaction identifier: the request itself is the context
// a response is validated against.
struct RtuRequest {
  uint8_t frame[kRtuRequestBytes];
  uint8_t addr;
  uint8_t fc;
  uint16_t reg;
  uint16_t value;      // FC03: register count. FC06: the value written.
  bool vendor_query;   // the 0xFE address query (its reply address differs)
};
void rtuMakeRead(RtuRequest *r, uint8_t addr, uint16_t start, uint16_t count);
void rtuMakeWrite(RtuRequest *r, uint8_t addr, uint16_t reg, uint16_t value);
void rtuMakeVendorAddressQuery(RtuRequest *r);

// Total length of the response once enough header bytes are present (5 for
// an exception, 5 + 2N for FC03, 8 for FC06), 0 while still undetermined. A
// receiver accumulates UART chunks until this many bytes are present: read
// call boundaries are not frame boundaries.
size_t rtuResponseLength(const RtuRequest &req, const uint8_t *buf, size_t len);

struct RtuReply {
  uint8_t status;     // RtuStatus
  uint8_t exception;  // Modbus exception code when status == kRtuException
  uint8_t addr;       // address byte the reply carried
  uint8_t count;      // registers decoded
  uint16_t regs[kRtuMaxRegisters];
};
// Validates `len` bytes as the ONE complete response to `req`. A truncated
// frame, a wrong-slave frame, an echo where registers were expected, a byte
// count that disagrees with the request, a bad CRC or trailing bytes are all
// rejected; nothing is shifted or resynchronised into plausible values.
void rtuValidate(const RtuRequest &req, const uint8_t *buf, size_t len, RtuReply *out);

// Character time for the framing actually used: start + 8 data + parity + 1
// stop. The instrument's documented default is 8N1 (10 bits), deliberately
// not the generic Modbus 8E1/8N2.
uint32_t rtuBitsPerChar(uint8_t parity);
uint32_t rtuCharUs(uint32_t baud, uint8_t parity);
// Silence between frames: 3.5 character times, and the recommended fixed
// 1.75 ms above 19200 baud.
uint32_t rtuInterFrameUs(uint32_t baud, uint8_t parity);
uint32_t rtuFrameUs(size_t bytes, uint32_t baud, uint8_t parity);

// ===========================================================================
//  PHEC register map (manual pp. 18-19)
// ===========================================================================
enum PhecRegister : uint16_t {
  kPhecRegPh = 0x0000,        // u16 / 100, pH
  kPhecRegEc = 0x0001,        // u16 x profile scale, uS/cm
  kPhecRegTemp = 0x0002,      // s16 / 10, degC (the only signed word)
  kPhecRegTds = 0x0003,       // u16 x profile scale, ppm
  kPhecRegSalinity = 0x0004,  // u16 x profile scale, ppm
  kPhecRegAddress = 0x0030,   // 1-253, default 1
  kPhecRegBaud = 0x0031,      // vendor code, see phecBaudCode()
  kPhecRegParity = 0x0032,    // 0 = none (default); see the parity note
  kPhecRegReport = 0x0033,    // active reporting interval, s; 0 = off
  kPhecRegPhCal = 0x006A,     // ACTION: 1 = pH 4.00, 2 = 6.86, 3 = 9.18
  kPhecRegEcCal = 0x007F,     // ACTION: write 1 in the profile's standard
};
enum {
  kPhecChannels = 5,
  kPhecConfigRegisters = 4,
};
enum PhecChannel : uint8_t {
  kPhecPh = 0,
  kPhecEc = 1,
  kPhecTemp = 2,
  kPhecTds = 3,
  kPhecSalinity = 4,
};
const char *phecChannelName(uint8_t ch);

// Baud-rate VENDOR CODES: the register holds 0x9600 for 9600 baud, which is
// not the binary value 9600. Only the five documented rates exist; 2400 and
// 38400 are deliberately absent from the normal editor.
bool phecBaudCode(uint32_t baud, uint16_t *code);
bool phecBaudFromCode(uint16_t code, uint32_t *baud);
bool phecSupportedBaud(uint32_t baud);
extern const uint32_t kPhecBauds[5];

// Parity register. The manual's table prints "0: Odd / 1: Odd / 2: Even"
// while its default column and protocol text say code 0 is NO parity. 0 is
// taken as none, as documented; the 1 = odd / 2 = even reading is plausible
// but unconfirmed, so a sensor parity write needs a supplier-confirmed
// capability (SensorConfig::parity_capability).
const char *phecParityCodeMeaning(uint16_t code);

// The only pH standards the instrument's calibration command knows.
int32_t phecPhStandardMph(uint8_t point);  // 1..3 -> 4000 / 6860 / 9180, else kUnsetI32

// ===========================================================================
//  Electrode profiles (manual pp. 3-4, 21, 23)
// ===========================================================================
// The instrument offers no register identifying its EC cell constant, so the
// profile is an operator-confirmed LOCAL setting matched to the label or the
// supplier configuration. Selecting one configures this decoder; it does not
// reconfigure the instrument. Values are hundredths of the unit, so K = 0.1
// keeps its 0.01 uS/cm resolution.
struct ElectrodeSpec {
  uint8_t id;                // ElectrodeProfile
  const char *name;          // wire name: "k0_1", "k1", "k10"
  int32_t k_milli;           // cell constant x1000 (cm^-1)
  int32_t raw_scale_centi;   // hundredths of a unit per count (1 = 0.01, 100 = 1)
  int32_t ec_max_cuscm;      // full scale, uS/cm x100
  int32_t ec_res_cuscm;      // resolution, uS/cm x100
  int32_t tds_max_cppm;
  int32_t sal_max_cppm;
  int32_t standard_cuscm;    // the calibration standard the manual names for it
  int32_t accuracy_cuscm;    // +-1 % of FULL SCALE, not of the reading
};
const ElectrodeSpec *electrodeSpec(uint8_t profile);  // NULL unless confirmed
const char *electrodeProfileName(uint8_t p);
bool electrodeProfileFromName(const char *s, uint8_t *out);

// Manual figures shown in the sensor information panel.
static const int32_t kPhecPhResolutionMph = 10;    // 0.01 pH
static const int32_t kPhecPhAccuracyMph = 20;      // +-0.02 pH
static const int32_t kPhecTempMinCc = 0;           // normal medium temperature 0-60 degC
static const int32_t kPhecTempMaxCc = 6000;
static const int32_t kPhecTempResolutionCc = 10;   // 0.1 degC

// ===========================================================================
//  Decoding
// ===========================================================================
// One coherent bus read of the five measurement words. It is a single
// transaction, not a guarantee that the instrument sampled all five physical
// channels at the same instant.
struct PhecMeasurement {
  uint16_t raw[kPhecChannels];
  uint8_t profile;                   // ElectrodeProfile used to decode
  // Decoded regardless of validity (diagnostics), kUnsetI32 when the word
  // cannot be interpreted (EC/TDS/salinity without a confirmed profile).
  int32_t decoded[kPhecChannels];
  // Usable value, kUnsetI32 when the channel is invalid: an out-of-range word
  // keeps its raw evidence but never becomes a clamped boundary or a zero.
  int32_t value[kPhecChannels];
  uint8_t quality[kPhecChannels];    // ChannelQuality
  bool ec_saturated;                 // at or within one resolution step of full scale
};
// Units: pH x1000 (milli-pH), EC uS/cm x100, temperature degC x100, TDS and
// salinity ppm x100. pH and temperature never depend on the profile.
void phecDecode(const uint16_t raw[kPhecChannels], uint8_t profile, PhecMeasurement *out);
// uS/cm x100 -> whole uS/cm (the engine's EC unit), rounded; unset passes through.
int32_t ecCentiToUscm(int32_t cuscm);

// ===========================================================================
//  Acquisition quality: link, measurement state, control filter, readiness
// ===========================================================================
enum LinkState : uint8_t {
  kLinkNotConfigured = 0,  // wiring not confirmed: the bus is not operated
  kLinkConnecting = 1,     // started, no valid reply yet
  kLinkOnline = 2,
  kLinkDegraded = 3,       // 1 .. fail_cycles-1 consecutive failed polls
  kLinkOffline = 4,        // fail_cycles consecutive failed polls
};
const char *linkStateName(uint8_t s);

enum MeasureState : uint8_t {
  kMeasUnconfigured = 0,
  kMeasSettling = 1,
  kMeasValid = 2,
  kMeasInvalid = 3,
  kMeasStale = 4,
  kMeasCalibrating = 5,
  kMeasMaintenance = 6,
};
const char *measureStateName(uint8_t s);

// Why a regulation loop may not use the measurement right now. One value per
// loop, so a missing EC profile never blocks a pH-only session.
enum SensorGate : uint8_t {
  kGateReady = 0,
  kGateWiringUnconfirmed = 1,
  kGateOffline = 2,
  kGateDegraded = 3,           // a poll failed: no new dose, qualification restarts
  kGateSettling = 4,
  kGateQualifying = 5,         // fewer than the required consecutive good polls
  kGateStale = 6,
  kGateMaintenance = 7,        // configuration or calibration owns the instrument
  kGateReportingUnverified = 8,// register 0x0033 not observed at 0 on this connection
  kGateProfileUnconfirmed = 9, // EC loop only
  kGateChannelInvalid = 10,
  kGateSaturated = 11,         // EC at full scale: not suitable for correction
  kGateTemperature = 12,       // temperature invalid or outside 0-60 degC
  kGateOutcomeUnknown = 13,    // a sensor write whose outcome is unresolved
};
const char *sensorGateName(uint8_t g);
// Gates that stop dosing and latch a sensor fault when they affect a running
// session. The others only inhibit the next dose or the next half of a pair.
bool sensorGateIsFault(uint8_t g);

enum MaintenanceKind : uint8_t {
  kMaintNone = 0,
  kMaintCalibrationPh = 1,
  kMaintCalibrationEc = 2,
  kMaintCommunication = 3,
  kMaintDiscovery = 4,
  kMaintReportingTest = 5,
};
const char *maintenanceKindName(uint8_t k);

// The control median: window 1 (pass-through) or 3. It restarts on any gap,
// so it never spans missing data, a reconnection or a profile change.
class Median3 {
public:
  Median3() : window_(3) { reset(); }
  void setWindow(uint8_t w) { window_ = (w == 1) ? 1 : 3; reset(); }
  uint8_t window() const { return window_; }
  void reset() { count_ = 0; next_ = 0; }
  void push(int32_t v);
  bool ready() const { return count_ >= window_; }
  int32_t value() const;  // kUnsetI32 until ready
  uint8_t count() const { return count_; }

private:
  int32_t v_[3];
  uint8_t window_;
  uint8_t count_;
  uint8_t next_;
};

struct QualityParams {
  bool wiring_confirmed;
  uint8_t profile;          // ElectrodeProfile
  uint32_t poll_ms;
  uint32_t freshness_ms;
  uint8_t fail_cycles;
  uint8_t ready_polls;
  uint32_t settle_ms;
  uint8_t median_window;
};
void qualityParamsFrom(const SensorConfig &c, QualityParams *out);

// Owned by the bus worker; fed one result per poll cycle. It only ever
// publishes values from new, complete, CRC-valid frames.
class AcquisitionQuality {
public:
  AcquisitionQuality();
  // Adopts new parameters. A changed profile, median window or wiring
  // restarts settling and qualification (and is a history boundary).
  bool configure(const QualityParams &p, uint64_t now_ms);
  // Reconnection, calibration exit, profile change: settle and requalify.
  void restart(uint64_t now_ms, uint32_t settle_ms);
  void onSuccess(const uint16_t raw[kPhecChannels], uint64_t now_ms);
  void onFailure(uint64_t now_ms);
  void setMaintenance(uint8_t kind) { maintenance_ = kind; }
  void setReportingVerified(bool v) { reporting_verified_ = v; }
  void setOutcomeUnknown(bool v) { outcome_unknown_ = v; }

  uint8_t link() const;
  uint8_t state(uint64_t now_ms) const;
  uint8_t gate(bool ec_loop, uint64_t now_ms) const;
  bool fresh(uint64_t now_ms) const;

  const PhecMeasurement &last() const { return last_; }
  bool haveSample() const { return seq_ != 0; }
  uint32_t seq() const { return seq_; }
  uint64_t lastValidMs() const { return last_ms_; }
  uint32_t consecutiveGood() const { return good_; }
  uint32_t consecutiveFailed() const { return failed_; }
  // Control values: the median of new accepted in-range samples, kUnsetI32
  // until the filter is full and the channel valid.
  int32_t phControl() const;
  int32_t ecControlUscm() const;
  bool filterReady(bool ec) const { return ec ? ec_med_.ready() : ph_med_.ready(); }
  uint32_t boundaries() const { return boundaries_; }  // history segments started
  uint64_t settleUntil() const { return settle_until_ms_; }
  uint8_t maintenance() const { return maintenance_; }
  bool reportingVerified() const { return reporting_verified_; }
  bool outcomeUnknown() const { return outcome_unknown_; }
  const QualityParams &params() const { return p_; }

private:
  QualityParams p_;
  PhecMeasurement last_;
  Median3 ph_med_;
  Median3 ec_med_;
  uint32_t seq_;
  uint64_t last_ms_;
  uint32_t good_;
  uint32_t failed_;
  bool ever_ok_;          // a reply since the last (re)start
  uint64_t settle_until_ms_;
  uint8_t maintenance_;
  bool reporting_verified_;
  bool outcome_unknown_;
  uint32_t boundaries_;
};

// ===========================================================================
//  Timing budget
// ===========================================================================
// Rejects settings whose request, response deadline, retries, recovery and
// bus silences cannot fit in one poll period, and freshness limits that are
// not at least two periods or exceed 10 s.
bool sensorTimingValid(const SensorConfig &c, uint32_t baud, uint8_t parity, ValidationError *e);
// Worst-case duration of one measurement poll cycle, microseconds.
uint32_t sensorPollBudgetUs(const SensorConfig &c, uint32_t baud, uint8_t parity);

// ===========================================================================
//  Calibration wizard arithmetic
// ===========================================================================
// A bounded window of recent valid readings. Application criteria (not
// sensor specifications): at least window_s of valid readings, at least
// min_samples, peak-to-peak within limits.
struct CalSample {
  uint32_t t_ds;      // deciseconds since boot
  int32_t value;      // pH x1000 or EC uS/cm x100
  int32_t temp_cc;
};
class CalWindow {
public:
  enum { kCapacity = 64 };
  CalWindow() { reset(); }
  void reset() { head_ = 0; count_ = 0; }
  void push(uint64_t mono_ms, int32_t value, int32_t temp_cc);
  uint16_t size() const { return count_; }
  struct Result {
    bool covered;        // enough samples over the whole window
    bool stable;         // covered and within both peak-to-peak limits
    uint16_t samples;
    int32_t mean;
    int32_t p2p;
    int32_t temp_mean;
    int32_t temp_p2p;
    uint32_t span_ms;
  };
  Result evaluate(uint64_t now_ms, uint32_t window_ms, uint16_t min_samples, int32_t max_p2p,
                  int32_t max_temp_p2p) const;

private:
  CalSample s_[kCapacity];
  uint16_t head_;
  uint16_t count_;
};
// EC stability limit: max(3 x resolution, 0.5 % of the mean).
int32_t ecStabilityLimitCuscm(const ElectrodeSpec &spec, int32_t mean_cuscm);
// EC verification tolerance: max(1 % of full scale, 2 x resolution, stated
// reference uncertainty). An operational comparison, not a traceable claim.
int32_t ecVerifyToleranceCuscm(const ElectrodeSpec &spec, int32_t stated_uncertainty_cuscm);

// ===========================================================================
//  Operations
// ===========================================================================
enum SensorOpType : uint8_t {
  kSopNone = 0,
  kSopTestLink = 1,
  kSopReadConfig = 2,
  kSopSetAddress = 3,
  kSopSetBaud = 4,
  kSopSetParity = 5,
  kSopDisableReporting = 6,
  kSopReportingTestStart = 7,
  kSopReportingTestStop = 8,
  kSopCalBegin = 9,
  kSopCalImmersed = 10,
  kSopCalPoint = 11,
  kSopCalFinish = 12,
  kSopCalCancel = 13,
  kSopDiscover = 14,
  kSopDiscoverCancel = 15,
  kSopVendorAddressQuery = 16,
  kSopSetHostTuple = 17,
  kSopTrace = 18,
  kSopResolveUnknown = 19,   // operator decision on an OUTCOME_UNKNOWN write
};
const char *sensorOpName(uint8_t t);
bool sensorOpFromName(const char *s, uint8_t *out);

enum SensorOpState : uint8_t {
  kSopQueued = 0,
  kSopRunning = 1,
  kSopAcknowledged = 2,   // the instrument echoed the write; not yet verified
  kSopVerified = 3,
  kSopFailed = 4,
  kSopOutcomeUnknown = 5,
  kSopCancelled = 6,
};
const char *sensorOpStateName(uint8_t s);
inline bool sensorOpFinal(uint8_t s) {
  return s == kSopVerified || s == kSopFailed || s == kSopOutcomeUnknown || s == kSopCancelled;
}

// ===========================================================================
//  Persisted sensor journal (control partition, written at transitions only)
// ===========================================================================
// The host serial tuple the node uses, the last tuple that actually worked,
// a pending communication change (so a reboot cannot erase its uncertainty),
// the maintenance session in force and the controller-recorded calibration
// history. Never written per sample.
struct SerialTuple {
  uint8_t address;
  uint32_t baud;
  uint8_t parity;   // SerialParity
};
bool serialTupleValid(const SerialTuple &t, bool extended_address);
bool serialTupleEqual(const SerialTuple &a, const SerialTuple &b);

enum CalResult : uint8_t {
  kCalResNone = 0,
  kCalResAcknowledged = 1,   // command echoed; reading not yet verified
  kCalResVerified = 2,
  kCalResVerifyFailed = 3,   // acknowledged, reading outside the tolerance
  kCalResOutcomeUnknown = 4, // no valid echo: the command may or may not have run
  kCalResCancelled = 5,
};
const char *calResultName(uint8_t r);

// One controller-recorded calibration step. The date is the controller's,
// never one read from the instrument; without a valid clock it is null and
// the boot/monotonic evidence is kept instead.
struct CalRecord {
  uint8_t kind;          // 1 = pH, 2 = EC
  uint8_t point;         // pH 1..3, EC 0
  uint8_t result;        // CalResult
  int32_t reference;     // pH x1000 or EC uS/cm x100
  int32_t before;        // stable reading before the command, kUnsetI32
  int32_t after;         // verification reading, kUnsetI32
  int32_t temp_cc;       // temperature at the command, kUnsetI32
  int64_t utc_ms;        // kNullI64 when the clock was not valid
  uint16_t boot_seq;
  uint32_t mono_s;
  uint16_t calibration_revision;
  char note[24];         // standard lot / certificate / expiry, operator text
};

enum PendingComm : uint8_t {
  kPendNone = 0,
  kPendAddress = 1,
  kPendBaud = 2,
  kPendParity = 3,
  kPendReporting = 4,
};

enum { kCalHistoryMax = 8 };

struct SensorJournal {
  uint16_t revision;             // sensor state revision (expected by writes)
  uint16_t calibration_revision; // +1 per calibration command acknowledged or uncertain
  SerialTuple host;              // what the node uses
  uint8_t host_confirmed;        // a valid reply was received with `host`
  SerialTuple lkw;               // last known working tuple
  uint8_t lkw_valid;
  // A communication-changing write whose verification has not finished.
  uint8_t pending_kind;          // PendingComm
  uint8_t pending_state;         // SensorOpState (running or outcome unknown)
  SerialTuple pending_old;
  SerialTuple pending_new;
  uint16_t pending_value;
  uint32_t pending_op_id;
  uint16_t pending_boot;
  // The maintenance session (calibration keeps dosing blocked across a reboot).
  uint8_t maint_kind;            // MaintenanceKind
  uint16_t maint_boot;
  uint8_t maint_steps[3];        // CalResult per pH point (EC uses [0])
  // An action whose outcome is unknown until the operator decides.
  uint8_t unknown_kind;          // 0 none, 1 = pH cal, 2 = EC cal, 3 = comm
  uint8_t history_count;
  CalRecord history[kCalHistoryMax];  // newest last
};
void sensorJournalInit(SensorJournal *j);
void sensorJournalAddRecord(SensorJournal *j, const CalRecord &r);
// The newest record of `kind` with a verified or acknowledged result, or NULL.
const CalRecord *sensorJournalLastCalibration(const SensorJournal &j, uint8_t kind);

static const uint16_t kSensorJournalFormat = 1;
enum { kSensorJournalEncodedMax = 640 };
size_t encodeSensorJournal(const SensorJournal &j, uint8_t *out, size_t cap);
bool decodeSensorJournal(const uint8_t *in, size_t len, SensorJournal *out);

}  // namespace hc
