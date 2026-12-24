#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "ByteRange.h"

namespace travelcore {

using Sha256Digest = std::array<uint8_t, 32>;

// Self-contained SHA-256 and HMAC-SHA256 for the bundle-v1 reference
// authenticator. No heap allocation, no Arduino dependency.
class Sha256 {
 public:
  Sha256();
  ~Sha256();

  void update(ByteRange data);
  void finish(Sha256Digest& digest);

 private:
  void transform(const uint8_t* block);

  std::array<uint32_t, 8> state_{};
  uint64_t bitCount_ = 0;
  std::array<uint8_t, 64> buffer_{};
  size_t bufferSize_ = 0;
};

Sha256Digest sha256(ByteRange data);

// Incremental HMAC-SHA256 for streaming a bundle envelope in bounded chunks.
class HmacSha256 {
 public:
  explicit HmacSha256(ByteRange key);
  ~HmacSha256();
  HmacSha256(const HmacSha256&) = delete;
  HmacSha256& operator=(const HmacSha256&) = delete;

  void update(ByteRange data);
  void finish(Sha256Digest& digest);

 private:
  std::array<uint8_t, 64> innerPad_{};
  std::array<uint8_t, 64> outerPad_{};
  Sha256 inner_;
  Sha256 outer_;
  bool finished_ = false;
};

// HMAC-SHA256 over the concatenation of parts[0..partCount). A zero-length key
// is valid (HMAC pads it); empty parts are skipped.
void hmacSha256(ByteRange key, const ByteRange* parts, size_t partCount, Sha256Digest& digest);

}  // namespace travelcore
