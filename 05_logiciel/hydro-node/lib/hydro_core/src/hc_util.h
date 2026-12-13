// hc_util.h -- small dependency-free helpers shared by every hydro_core module:
// CRC32, hex, canonical decimal strings for 64-bit values, fixed-point
// formatting, text validation and explicit little-endian byte cursors.
//
// Nothing here allocates, touches globals or depends on Arduino/FreeRTOS, so
// the same code runs in the ESP32 firmware and in the MinGW host tests.

#pragma once

#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace hc {

// ---------------------------------------------------------------------------
//  Sentinels
// ---------------------------------------------------------------------------
// Zero is a meaningful configured value for many fields ("a valid zero startup
// dose means intentionally skip"), so "not configured" needs its own value and
// is never silently replaced by zero.
static const uint32_t kUnsetU32 = 0xFFFFFFFFu;
static const uint16_t kUnsetU16 = 0xFFFFu;
static const int32_t kUnsetI32 = INT32_MIN;
static const int64_t kNullI64 = INT64_MIN;

inline bool isSetU32(uint32_t v) { return v != kUnsetU32; }
inline bool isSetI32(int32_t v) { return v != kUnsetI32; }

// ---------------------------------------------------------------------------
//  Integrity and identity helpers
// ---------------------------------------------------------------------------
// IEEE 802.3 CRC32 (reflected, init/final 0xFFFFFFFF).
uint32_t crc32(const uint8_t *data, size_t len);
// Streaming form: start from 0; crc32Update(crc32Update(0,a),b) == crc32(a+b).
uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t len);

uint64_t fnv1a64(const uint8_t *data, size_t len);
uint64_t fnv1a64Continue(uint64_t hash, const uint8_t *data, size_t len);

// Lowercase hex; out must hold 2*len+1 bytes.
void hexEncode(const uint8_t *data, size_t len, char *out);
// Strict: exactly 2*out_len hex digits, either case.
bool hexDecode(const char *text, size_t text_len, uint8_t *out, size_t out_len);

// ---------------------------------------------------------------------------
//  Numbers as text
// ---------------------------------------------------------------------------
size_t u64ToString(uint64_t value, char *out);  // out >= 21 bytes
size_t i64ToString(int64_t value, char *out);   // out >= 21 bytes
// Canonical unsigned decimal: digits only, no sign, no leading zeros (except
// "0" itself), no overflow.
bool stringToU64(const char *text, size_t len, uint64_t *out);

// "-12.345" from (-12345, 3). Integer arithmetic only, so the output is
// byte-identical on every compiler. Returns length, or 0 if cap is too small.
size_t formatFixed(int64_t scaled, uint8_t decimals, char *out, size_t cap);

// Nearest integer, saturated into [INT32_MIN+1, INT32_MAX] so a finite input
// can never produce the kUnsetI32 sentinel. NaN maps to kUnsetI32.
int32_t roundToI32(double v);

// ---------------------------------------------------------------------------
//  Text
// ---------------------------------------------------------------------------
// Always NUL-terminates; truncates at a UTF-8 boundary when too long.
void copyString(char *dst, size_t cap, const char *src);
// Letters, digits, '.', '_', '-' only (may be empty).
bool isIdentifierSafe(const char *s);
// Well-formed UTF-8 with no C0 control characters and no DEL.
bool isSafeUtf8Text(const char *s);
bool isPrintableAscii(const char *s);

// ---------------------------------------------------------------------------
//  Deterministic PRNG for the simulator and tests -- NOT for secrets.
// ---------------------------------------------------------------------------
struct XorShift32 {
  uint32_t state;
  explicit XorShift32(uint32_t seed = 2463534242u) : state(seed ? seed : 1u) {}
  uint32_t next() {
    uint32_t x = state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    state = x;
    return x;
  }
  // Uniform in [-1, 1].
  double symmetric() { return (double)next() / 2147483647.5 - 1.0; }
};

// ---------------------------------------------------------------------------
//  Explicit little-endian cursors. No struct is ever dumped to storage, so
//  padding and ABI changes cannot corrupt persisted state.
// ---------------------------------------------------------------------------
struct ByteWriter {
  uint8_t *buf;
  size_t cap;
  size_t at;
  bool ok;

  ByteWriter(uint8_t *b, size_t c) : buf(b), cap(c), at(0), ok(true) {}

  bool room(size_t n) {
    if (!ok || at + n > cap) {
      ok = false;
      return false;
    }
    return true;
  }
  void u8(uint8_t v) {
    if (room(1)) buf[at++] = v;
  }
  void u16(uint16_t v) {
    if (room(2)) {
      buf[at++] = (uint8_t)(v & 0xFF);
      buf[at++] = (uint8_t)(v >> 8);
    }
  }
  void u32(uint32_t v) {
    if (room(4)) {
      for (int i = 0; i < 4; ++i) buf[at++] = (uint8_t)((v >> (8 * i)) & 0xFF);
    }
  }
  void u64(uint64_t v) {
    if (room(8)) {
      for (int i = 0; i < 8; ++i) buf[at++] = (uint8_t)((v >> (8 * i)) & 0xFF);
    }
  }
  void i16(int16_t v) { u16((uint16_t)v); }
  void i32(int32_t v) { u32((uint32_t)v); }
  void i64(int64_t v) { u64((uint64_t)v); }
  void f32(float v) {
    uint32_t bits = 0;
    memcpy(&bits, &v, 4);
    u32(bits);
  }
  void bytes(const uint8_t *p, size_t n) {
    if (room(n)) {
      memcpy(buf + at, p, n);
      at += n;
    }
  }
  // Length-prefixed string (<= 255 bytes), NUL not stored.
  void str(const char *s, size_t field_cap) {
    size_t n = 0;
    while (n < field_cap && s[n] != '\0') ++n;
    if (n > 255) n = 255;
    u8((uint8_t)n);
    bytes((const uint8_t *)s, n);
  }
};

struct ByteReader {
  const uint8_t *buf;
  size_t len;
  size_t at;
  bool ok;

  ByteReader(const uint8_t *b, size_t l) : buf(b), len(l), at(0), ok(true) {}

  bool room(size_t n) {
    if (!ok || at + n > len) {
      ok = false;
      return false;
    }
    return true;
  }
  uint8_t u8() { return room(1) ? buf[at++] : 0; }
  uint16_t u16() {
    if (!room(2)) return 0;
    uint16_t v = (uint16_t)(buf[at] | ((uint16_t)buf[at + 1] << 8));
    at += 2;
    return v;
  }
  uint32_t u32() {
    if (!room(4)) return 0;
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) v |= (uint32_t)buf[at + i] << (8 * i);
    at += 4;
    return v;
  }
  uint64_t u64() {
    if (!room(8)) return 0;
    uint64_t v = 0;
    for (int i = 0; i < 8; ++i) v |= (uint64_t)buf[at + i] << (8 * i);
    at += 8;
    return v;
  }
  int16_t i16() { return (int16_t)u16(); }
  int32_t i32() { return (int32_t)u32(); }
  int64_t i64() { return (int64_t)u64(); }
  float f32() {
    uint32_t bits = u32();
    float v = 0;
    memcpy(&v, &bits, 4);
    return v;
  }
  void bytes(uint8_t *p, size_t n) {
    if (room(n)) {
      memcpy(p, buf + at, n);
      at += n;
    }
  }
  // A stored string longer than the destination is rejected, never truncated:
  // silently shortening an identifier would corrupt provenance.
  void str(char *out, size_t field_cap) {
    uint8_t n = u8();
    if (!ok) return;
    if ((size_t)n >= field_cap || !room(n)) {
      ok = false;
      if (field_cap > 0) out[0] = '\0';
      return;
    }
    memcpy(out, buf + at, n);
    out[n] = '\0';
    at += n;
  }
  bool atEnd() const { return ok && at == len; }
};

}  // namespace hc
