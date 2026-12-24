#include "Sha256.h"

#include <algorithm>
#include <cstring>

namespace travelcore {
namespace {

constexpr uint32_t ROUND_CONSTANTS[64] = {
    0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U, 0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
    0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U, 0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
    0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU, 0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
    0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U, 0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
    0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U, 0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
    0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U, 0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
    0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U, 0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
    0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U, 0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
};

constexpr uint32_t rotateRight(uint32_t value, unsigned count) { return (value >> count) | (value << (32U - count)); }

void secureZero(void* data, size_t size) {
  volatile uint8_t* bytes = static_cast<volatile uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) bytes[i] = 0;
}

}  // namespace

Sha256::Sha256()
    : state_{0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU, 0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U} {}

Sha256::~Sha256() {
  secureZero(state_.data(), state_.size() * sizeof(uint32_t));
  secureZero(buffer_.data(), buffer_.size());
}

void Sha256::transform(const uint8_t* block) {
  uint32_t schedule[64];
  for (size_t i = 0; i < 16; ++i) {
    schedule[i] = (static_cast<uint32_t>(block[i * 4]) << 24) | (static_cast<uint32_t>(block[i * 4 + 1]) << 16) |
                  (static_cast<uint32_t>(block[i * 4 + 2]) << 8) | static_cast<uint32_t>(block[i * 4 + 3]);
  }
  for (size_t i = 16; i < 64; ++i) {
    const uint32_t s0 = rotateRight(schedule[i - 15], 7) ^ rotateRight(schedule[i - 15], 18) ^ (schedule[i - 15] >> 3);
    const uint32_t s1 = rotateRight(schedule[i - 2], 17) ^ rotateRight(schedule[i - 2], 19) ^ (schedule[i - 2] >> 10);
    schedule[i] = schedule[i - 16] + s0 + schedule[i - 7] + s1;
  }

  uint32_t a = state_[0];
  uint32_t b = state_[1];
  uint32_t c = state_[2];
  uint32_t d = state_[3];
  uint32_t e = state_[4];
  uint32_t f = state_[5];
  uint32_t g = state_[6];
  uint32_t h = state_[7];

  for (size_t i = 0; i < 64; ++i) {
    const uint32_t s1 = rotateRight(e, 6) ^ rotateRight(e, 11) ^ rotateRight(e, 25);
    const uint32_t ch = (e & f) ^ (~e & g);
    const uint32_t temp1 = h + s1 + ch + ROUND_CONSTANTS[i] + schedule[i];
    const uint32_t s0 = rotateRight(a, 2) ^ rotateRight(a, 13) ^ rotateRight(a, 22);
    const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
    const uint32_t temp2 = s0 + maj;

    h = g;
    g = f;
    f = e;
    e = d + temp1;
    d = c;
    c = b;
    b = a;
    a = temp1 + temp2;
  }

  state_[0] += a;
  state_[1] += b;
  state_[2] += c;
  state_[3] += d;
  state_[4] += e;
  state_[5] += f;
  state_[6] += g;
  state_[7] += h;
}

void Sha256::update(ByteRange data) {
  if (data.size == 0) return;
  const uint8_t* cursor = data.data;
  size_t remaining = data.size;
  bitCount_ += static_cast<uint64_t>(remaining) * 8;

  if (bufferSize_ != 0) {
    const size_t take = std::min(remaining, buffer_.size() - bufferSize_);
    std::memcpy(buffer_.data() + bufferSize_, cursor, take);
    bufferSize_ += take;
    cursor += take;
    remaining -= take;
    if (bufferSize_ == buffer_.size()) {
      transform(buffer_.data());
      bufferSize_ = 0;
    }
  }

  while (remaining >= buffer_.size()) {
    transform(cursor);
    cursor += buffer_.size();
    remaining -= buffer_.size();
  }

  if (remaining != 0) {
    std::memcpy(buffer_.data(), cursor, remaining);
    bufferSize_ = remaining;
  }
}

void Sha256::finish(Sha256Digest& digest) {
  const uint64_t messageBits = bitCount_;

  buffer_[bufferSize_++] = 0x80;
  if (bufferSize_ > 56) {
    std::memset(buffer_.data() + bufferSize_, 0, buffer_.size() - bufferSize_);
    transform(buffer_.data());
    bufferSize_ = 0;
  }
  std::memset(buffer_.data() + bufferSize_, 0, 56 - bufferSize_);
  for (size_t i = 0; i < 8; ++i) {
    buffer_[56 + i] = static_cast<uint8_t>(messageBits >> (56 - i * 8));
  }
  transform(buffer_.data());

  for (size_t i = 0; i < 8; ++i) {
    digest[i * 4] = static_cast<uint8_t>(state_[i] >> 24);
    digest[i * 4 + 1] = static_cast<uint8_t>(state_[i] >> 16);
    digest[i * 4 + 2] = static_cast<uint8_t>(state_[i] >> 8);
    digest[i * 4 + 3] = static_cast<uint8_t>(state_[i]);
  }
}

Sha256Digest sha256(ByteRange data) {
  Sha256 hasher;
  hasher.update(data);
  Sha256Digest digest{};
  hasher.finish(digest);
  return digest;
}

HmacSha256::HmacSha256(const ByteRange key) {
  std::array<uint8_t, 64> block{};
  if (key.size > block.size()) {
    Sha256Digest keyDigest = sha256(key);
    std::memcpy(block.data(), keyDigest.data(), keyDigest.size());
    secureZero(keyDigest.data(), keyDigest.size());
  } else if (key.size != 0) {
    std::memcpy(block.data(), key.data, key.size);
  }
  for (size_t i = 0; i < block.size(); ++i) {
    innerPad_[i] = static_cast<uint8_t>(block[i] ^ 0x36U);
    outerPad_[i] = static_cast<uint8_t>(block[i] ^ 0x5cU);
  }
  secureZero(block.data(), block.size());
  inner_.update({innerPad_.data(), innerPad_.size()});
  outer_.update({outerPad_.data(), outerPad_.size()});
}

HmacSha256::~HmacSha256() {
  secureZero(innerPad_.data(), innerPad_.size());
  secureZero(outerPad_.data(), outerPad_.size());
}

void HmacSha256::update(const ByteRange data) {
  if (!finished_) inner_.update(data);
}

void HmacSha256::finish(Sha256Digest& digest) {
  if (finished_) return;
  finished_ = true;
  Sha256Digest innerDigest{};
  inner_.finish(innerDigest);
  outer_.update({innerDigest.data(), innerDigest.size()});
  outer_.finish(digest);
  secureZero(innerDigest.data(), innerDigest.size());
}

void hmacSha256(ByteRange key, const ByteRange* parts, size_t partCount, Sha256Digest& digest) {
  HmacSha256 hmac(key);
  for (size_t i = 0; i < partCount; ++i) hmac.update(parts[i]);
  hmac.finish(digest);
}

}  // namespace travelcore
