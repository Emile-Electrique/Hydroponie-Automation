// hc_json_writer.h -- bounded, deterministic JSON writer.
//
// Why not ArduinoJson for output: records must be deterministic (the golden
// fixtures and the PC schemas compare exact bytes) and must not depend on the
// heap. This writer uses integer arithmetic only (fixed-point decimals, no
// float printf), never allocates, and never truncates silently: once the
// buffer is exhausted ok() stays false and the caller must discard the output.

#pragma once

#include <cstddef>
#include <cstdint>

namespace hc {

class JsonWriter {
public:
  JsonWriter(char *buf, size_t cap);

  void beginObject();
  void endObject();
  void beginArray();
  void endArray();
  void key(const char *k);

  void valueStr(const char *s);
  void valueStrN(const char *s, size_t n);
  void valueNull();
  void valueBool(bool b);
  void valueI64(int64_t v);
  void valueU64(uint64_t v);
  // 64-bit counters and microsecond timestamps as canonical decimal STRINGS so
  // a JSON double on the PC cannot round them.
  void valueU64Str(uint64_t v);
  void valueFixed(int64_t scaled, uint8_t decimals);
  // Pre-serialized JSON fragment (caller guarantees validity).
  void valueRaw(const char *raw, size_t len);

  // key/value conveniences
  void kvStr(const char *k, const char *s) { key(k); valueStr(s); }
  // null when s is NULL or empty
  void kvStrOrNull(const char *k, const char *s);
  void kvNull(const char *k) { key(k); valueNull(); }
  void kvBool(const char *k, bool b) { key(k); valueBool(b); }
  void kvI64(const char *k, int64_t v) { key(k); valueI64(v); }
  void kvU64(const char *k, uint64_t v) { key(k); valueU64(v); }
  void kvU64Str(const char *k, uint64_t v) { key(k); valueU64Str(v); }
  void kvFixed(const char *k, int64_t scaled, uint8_t dec) { key(k); valueFixed(scaled, dec); }
  // kUnsetU32 -> null
  void kvU32OrNull(const char *k, uint32_t v);
  // kUnsetI32 -> null
  void kvI32OrNull(const char *k, int32_t v);
  void kvFixedI32OrNull(const char *k, int32_t scaled, uint8_t dec);
  void kvFixedU32OrNull(const char *k, uint32_t scaled, uint8_t dec);
  // kNullI64 -> null
  void kvI64OrNull(const char *k, int64_t v);
  void kvU64StrOrNull(const char *k, uint64_t v, bool present);

  bool ok() const { return ok_ && depth_ == 0 && !after_key_; }
  bool okSoFar() const { return ok_; }
  size_t length() const { return len_; }
  const char *c_str() const { return buf_; }

private:
  void put(char c);
  void putN(const char *s, size_t n);
  void beforeValue();
  void push();
  void pop();
  void escape(const char *s, size_t n);

  char *buf_;
  size_t cap_;
  size_t len_;
  bool ok_;
  bool after_key_;
  uint8_t depth_;
  uint32_t has_elem_;
};

}  // namespace hc
