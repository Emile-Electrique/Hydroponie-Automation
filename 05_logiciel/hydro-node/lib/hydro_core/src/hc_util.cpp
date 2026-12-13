#include "hc_util.h"

#include <cmath>

namespace hc {

uint32_t crc32Update(uint32_t crc, const uint8_t *data, size_t len) {
  uint32_t c = ~crc;
  for (size_t i = 0; i < len; ++i) {
    c ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      const uint32_t mask = (uint32_t)(-(int32_t)(c & 1u));
      c = (c >> 1) ^ (0xEDB88320u & mask);
    }
  }
  return ~c;
}

uint32_t crc32(const uint8_t *data, size_t len) { return crc32Update(0, data, len); }

uint64_t fnv1a64Continue(uint64_t hash, const uint8_t *data, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    hash ^= data[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

uint64_t fnv1a64(const uint8_t *data, size_t len) {
  return fnv1a64Continue(14695981039346656037ull, data, len);
}

void hexEncode(const uint8_t *data, size_t len, char *out) {
  static const char kHex[] = "0123456789abcdef";
  for (size_t i = 0; i < len; ++i) {
    out[2 * i] = kHex[data[i] >> 4];
    out[2 * i + 1] = kHex[data[i] & 0x0F];
  }
  out[2 * len] = '\0';
}

bool hexDecode(const char *text, size_t text_len, uint8_t *out, size_t out_len) {
  if (text == NULL || text_len != out_len * 2) return false;
  for (size_t i = 0; i < out_len; ++i) {
    uint8_t byte = 0;
    for (int half = 0; half < 2; ++half) {
      const char c = text[2 * i + half];
      uint8_t nibble;
      if (c >= '0' && c <= '9') {
        nibble = (uint8_t)(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        nibble = (uint8_t)(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        nibble = (uint8_t)(c - 'A' + 10);
      } else {
        return false;
      }
      byte = (uint8_t)((byte << 4) | nibble);
    }
    out[i] = byte;
  }
  return true;
}

size_t u64ToString(uint64_t value, char *out) {
  char tmp[21];
  size_t n = 0;
  if (value == 0) tmp[n++] = '0';
  while (value > 0) {
    tmp[n++] = (char)('0' + (int)(value % 10u));
    value /= 10u;
  }
  for (size_t i = 0; i < n; ++i) out[i] = tmp[n - 1 - i];
  out[n] = '\0';
  return n;
}

size_t i64ToString(int64_t value, char *out) {
  if (value < 0) {
    out[0] = '-';
    const uint64_t magnitude = (uint64_t)0 - (uint64_t)value;  // no INT64_MIN UB
    return 1 + u64ToString(magnitude, out + 1);
  }
  return u64ToString((uint64_t)value, out);
}

bool stringToU64(const char *text, size_t len, uint64_t *out) {
  if (text == NULL || len == 0 || len > 20) return false;
  if (len > 1 && text[0] == '0') return false;
  uint64_t value = 0;
  for (size_t i = 0; i < len; ++i) {
    const char c = text[i];
    if (c < '0' || c > '9') return false;
    const uint64_t digit = (uint64_t)(c - '0');
    if (value > (UINT64_MAX - digit) / 10ull) return false;
    value = value * 10ull + digit;
  }
  *out = value;
  return true;
}

size_t formatFixed(int64_t scaled, uint8_t decimals, char *out, size_t cap) {
  char digits[24];
  const bool negative = scaled < 0;
  uint64_t magnitude = negative ? (uint64_t)0 - (uint64_t)scaled : (uint64_t)scaled;
  size_t nd = u64ToString(magnitude, digits);
  // Left-pad with zeros so there is at least one integer digit.
  char padded[32];
  size_t np = 0;
  while (nd + np < (size_t)decimals + 1 && np < sizeof(padded) - 1) padded[np++] = '0';
  if (np + nd >= sizeof(padded)) return 0;
  memcpy(padded + np, digits, nd);
  np += nd;
  const size_t int_len = np - decimals;
  const size_t needed = (negative ? 1 : 0) + int_len + (decimals ? 1 + decimals : 0);
  if (needed + 1 > cap) return 0;
  size_t at = 0;
  if (negative && magnitude != 0) out[at++] = '-';
  memcpy(out + at, padded, int_len);
  at += int_len;
  if (decimals) {
    out[at++] = '.';
    memcpy(out + at, padded + int_len, decimals);
    at += decimals;
  }
  out[at] = '\0';
  return at;
}

int32_t roundToI32(double v) {
  if (v != v) return kUnsetI32;  // NaN
  if (v >= 2147483647.0) return INT32_MAX;
  if (v <= -2147483647.0) return -INT32_MAX;
  return (int32_t)(v >= 0 ? floor(v + 0.5) : ceil(v - 0.5));
}

void copyString(char *dst, size_t cap, const char *src) {
  if (cap == 0) return;
  if (src == NULL) {
    dst[0] = '\0';
    return;
  }
  size_t n = strlen(src);
  if (n >= cap) {
    n = cap - 1;
    // Do not cut a UTF-8 sequence in half.
    while (n > 0 && (((unsigned char)src[n]) & 0xC0) == 0x80) --n;
  }
  memcpy(dst, src, n);
  dst[n] = '\0';
}

bool isIdentifierSafe(const char *s) {
  for (const char *p = s; *p != '\0'; ++p) {
    const char c = *p;
    const bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
    if (!ok) return false;
  }
  return true;
}

bool isPrintableAscii(const char *s) {
  for (const char *p = s; *p != '\0'; ++p) {
    const unsigned char c = (unsigned char)*p;
    if (c < 0x20 || c > 0x7E) return false;
  }
  return true;
}

bool isSafeUtf8Text(const char *s) {
  const unsigned char *p = (const unsigned char *)s;
  while (*p != 0) {
    const unsigned char c = *p;
    if (c < 0x80) {
      if (c < 0x20 || c == 0x7F) return false;
      ++p;
      continue;
    }
    int extra = 0;
    uint32_t cp = 0;
    if ((c & 0xE0) == 0xC0) {
      extra = 1;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      extra = 2;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      extra = 3;
      cp = c & 0x07;
    } else {
      return false;
    }
    for (int i = 1; i <= extra; ++i) {
      if ((p[i] & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (p[i] & 0x3F);
    }
    // Reject overlong encodings, surrogates and out-of-range code points.
    if ((extra == 1 && cp < 0x80) || (extra == 2 && cp < 0x800) ||
        (extra == 3 && cp < 0x10000) || cp > 0x10FFFF ||
        (cp >= 0xD800 && cp <= 0xDFFF)) {
      return false;
    }
    p += extra + 1;
  }
  return true;
}

}  // namespace hc
