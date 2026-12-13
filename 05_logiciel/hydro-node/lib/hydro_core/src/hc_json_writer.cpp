#include "hc_json_writer.h"

#include <cstring>

#include "hc_util.h"

namespace hc {

JsonWriter::JsonWriter(char *buf, size_t cap)
    : buf_(buf), cap_(cap), len_(0), ok_(cap > 0), after_key_(false), depth_(0),
      has_elem_(0) {
  if (cap_ > 0) buf_[0] = '\0';
}

void JsonWriter::put(char c) {
  if (!ok_ || len_ + 1 >= cap_) {
    ok_ = false;
    return;
  }
  buf_[len_++] = c;
  buf_[len_] = '\0';
}

void JsonWriter::putN(const char *s, size_t n) {
  if (!ok_ || len_ + n >= cap_) {
    ok_ = false;
    return;
  }
  memcpy(buf_ + len_, s, n);
  len_ += n;
  buf_[len_] = '\0';
}

void JsonWriter::beforeValue() {
  if (after_key_) {
    after_key_ = false;
    return;
  }
  if (depth_ > 0) {
    const uint32_t bit = 1u << (depth_ - 1);
    if (has_elem_ & bit) put(',');
    has_elem_ |= bit;
  }
}

void JsonWriter::push() {
  if (depth_ >= 31) {
    ok_ = false;
    return;
  }
  ++depth_;
  has_elem_ &= ~(1u << (depth_ - 1));
}

void JsonWriter::pop() {
  if (depth_ == 0 || after_key_) {
    ok_ = false;
    return;
  }
  --depth_;
}

void JsonWriter::beginObject() {
  beforeValue();
  put('{');
  push();
}

void JsonWriter::endObject() {
  pop();
  put('}');
}

void JsonWriter::beginArray() {
  beforeValue();
  put('[');
  push();
}

void JsonWriter::endArray() {
  pop();
  put(']');
}

void JsonWriter::key(const char *k) {
  if (depth_ == 0 || after_key_) {
    ok_ = false;
    return;
  }
  const uint32_t bit = 1u << (depth_ - 1);
  if (has_elem_ & bit) put(',');
  has_elem_ |= bit;
  put('"');
  escape(k, strlen(k));
  put('"');
  put(':');
  after_key_ = true;
}

void JsonWriter::escape(const char *s, size_t n) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < n; ++i) {
    const unsigned char c = (unsigned char)s[i];
    switch (c) {
    case '"':
      putN("\\\"", 2);
      break;
    case '\\':
      putN("\\\\", 2);
      break;
    case '\n':
      putN("\\n", 2);
      break;
    case '\r':
      putN("\\r", 2);
      break;
    case '\t':
      putN("\\t", 2);
      break;
    default:
      if (c < 0x20 || c == 0x7F) {
        char u[6] = {'\\', 'u', '0', '0', kHex[c >> 4], kHex[c & 0x0F]};
        putN(u, 6);
      } else {
        put((char)c);
      }
    }
  }
}

void JsonWriter::valueStr(const char *s) {
  if (s == NULL) {
    valueNull();
    return;
  }
  valueStrN(s, strlen(s));
}

void JsonWriter::valueStrN(const char *s, size_t n) {
  beforeValue();
  put('"');
  escape(s, n);
  put('"');
}

void JsonWriter::valueNull() {
  beforeValue();
  putN("null", 4);
}

void JsonWriter::valueBool(bool b) {
  beforeValue();
  if (b) {
    putN("true", 4);
  } else {
    putN("false", 5);
  }
}

void JsonWriter::valueI64(int64_t v) {
  char tmp[24];
  const size_t n = i64ToString(v, tmp);
  beforeValue();
  putN(tmp, n);
}

void JsonWriter::valueU64(uint64_t v) {
  char tmp[24];
  const size_t n = u64ToString(v, tmp);
  beforeValue();
  putN(tmp, n);
}

void JsonWriter::valueU64Str(uint64_t v) {
  char tmp[24];
  const size_t n = u64ToString(v, tmp);
  beforeValue();
  put('"');
  putN(tmp, n);
  put('"');
}

void JsonWriter::valueFixed(int64_t scaled, uint8_t decimals) {
  char tmp[40];
  const size_t n = formatFixed(scaled, decimals, tmp, sizeof(tmp));
  if (n == 0) {
    ok_ = false;
    return;
  }
  beforeValue();
  putN(tmp, n);
}

void JsonWriter::valueRaw(const char *raw, size_t len) {
  beforeValue();
  putN(raw, len);
}

void JsonWriter::kvStrOrNull(const char *k, const char *s) {
  key(k);
  if (s == NULL || s[0] == '\0') {
    valueNull();
  } else {
    valueStr(s);
  }
}

void JsonWriter::kvU32OrNull(const char *k, uint32_t v) {
  key(k);
  if (v == kUnsetU32) {
    valueNull();
  } else {
    valueU64(v);
  }
}

void JsonWriter::kvI32OrNull(const char *k, int32_t v) {
  key(k);
  if (v == kUnsetI32) {
    valueNull();
  } else {
    valueI64(v);
  }
}

void JsonWriter::kvFixedI32OrNull(const char *k, int32_t scaled, uint8_t dec) {
  key(k);
  if (scaled == kUnsetI32) {
    valueNull();
  } else {
    valueFixed(scaled, dec);
  }
}

void JsonWriter::kvFixedU32OrNull(const char *k, uint32_t scaled, uint8_t dec) {
  key(k);
  if (scaled == kUnsetU32) {
    valueNull();
  } else {
    valueFixed((int64_t)scaled, dec);
  }
}

void JsonWriter::kvI64OrNull(const char *k, int64_t v) {
  key(k);
  if (v == kNullI64) {
    valueNull();
  } else {
    valueI64(v);
  }
}

void JsonWriter::kvU64StrOrNull(const char *k, uint64_t v, bool present) {
  key(k);
  if (!present) {
    valueNull();
  } else {
    valueU64Str(v);
  }
}

}  // namespace hc
