#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cbor_test {

using Bytes = std::vector<uint8_t>;

inline Bytes head(const uint8_t major, const uint64_t value) {
  Bytes out;
  if (value < 24) {
    out.push_back(static_cast<uint8_t>((major << 5) | value));
  } else if (value <= 0xffULL) {
    out.push_back(static_cast<uint8_t>((major << 5) | 24));
    out.push_back(static_cast<uint8_t>(value));
  } else if (value <= 0xffffULL) {
    out.push_back(static_cast<uint8_t>((major << 5) | 25));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
  } else if (value <= 0xffffffffULL) {
    out.push_back(static_cast<uint8_t>((major << 5) | 26));
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
  } else {
    out.push_back(static_cast<uint8_t>((major << 5) | 27));
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
  }
  return out;
}

inline Bytes uint(const uint64_t value) { return head(0, value); }

inline Bytes integer(const int64_t value) {
  if (value >= 0) return head(0, static_cast<uint64_t>(value));
  return head(1, ~static_cast<uint64_t>(value));
}

inline Bytes byteString(const Bytes& value) {
  Bytes out = head(2, value.size());
  out.insert(out.end(), value.begin(), value.end());
  return out;
}

inline Bytes byteString(const std::initializer_list<uint8_t> value) { return byteString(Bytes(value)); }

inline Bytes text(const std::string_view value) {
  Bytes out = head(3, value.size());
  out.insert(out.end(), value.begin(), value.end());
  return out;
}

// Emits a text string without UTF-8 validation so tests can build invalid input.
inline Bytes textBytes(const Bytes& value) {
  Bytes out = head(3, value.size());
  out.insert(out.end(), value.begin(), value.end());
  return out;
}

inline Bytes array(const std::vector<Bytes>& values) {
  Bytes out = head(4, values.size());
  for (const Bytes& value : values) out.insert(out.end(), value.begin(), value.end());
  return out;
}

inline Bytes boolean(const bool value) { return Bytes{static_cast<uint8_t>(value ? 0xf5 : 0xf4)}; }

inline Bytes null() { return Bytes{0xf6}; }

struct Pair {
  Bytes key;
  Bytes value;
};

inline Pair pair(const std::string_view key, Bytes value) { return {text(key), std::move(value)}; }

inline Bytes encodePairs(const std::vector<Pair>& entries) {
  Bytes out;
  for (const Pair& entry : entries) {
    out.insert(out.end(), entry.key.begin(), entry.key.end());
    out.insert(out.end(), entry.value.begin(), entry.value.end());
  }
  return out;
}

// Sorts encoded keys bytewise, as RFC 8949 core deterministic encoding requires.
inline Bytes map(std::vector<Pair> entries, const bool sortKeys = true) {
  if (sortKeys) {
    std::stable_sort(entries.begin(), entries.end(),
                     [](const Pair& left, const Pair& right) { return left.key < right.key; });
  }
  Bytes out = head(5, entries.size());
  const Bytes body = encodePairs(entries);
  out.insert(out.end(), body.begin(), body.end());
  return out;
}

}  // namespace cbor_test
