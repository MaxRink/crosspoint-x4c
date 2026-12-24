#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "Sha256.h"

namespace {

using travelcore::ByteRange;
using travelcore::Sha256;
using travelcore::Sha256Digest;

std::vector<uint8_t> fromHex(const std::string_view text) {
  std::vector<uint8_t> out;
  out.reserve(text.size() / 2);
  for (size_t i = 0; i + 1 < text.size(); i += 2) {
    const auto nibble = [](const char value) -> uint8_t {
      if (value >= '0' && value <= '9') return static_cast<uint8_t>(value - '0');
      if (value >= 'a' && value <= 'f') return static_cast<uint8_t>(value - 'a' + 10);
      if (value >= 'A' && value <= 'F') return static_cast<uint8_t>(value - 'A' + 10);
      return 0;
    };
    out.push_back(static_cast<uint8_t>((nibble(text[i]) << 4) | nibble(text[i + 1])));
  }
  return out;
}

std::string toHex(const Sha256Digest& digest) {
  static constexpr char HEX[] = "0123456789abcdef";
  std::string out;
  out.reserve(digest.size() * 2);
  for (const uint8_t byte : digest) {
    out.push_back(HEX[byte >> 4]);
    out.push_back(HEX[byte & 0x0fU]);
  }
  return out;
}

Sha256Digest digestOf(const std::string_view text) {
  return travelcore::sha256({reinterpret_cast<const uint8_t*>(text.data()), text.size()});
}

Sha256Digest hmacOf(const std::vector<uint8_t>& key, const std::string_view message) {
  const ByteRange parts[] = {{reinterpret_cast<const uint8_t*>(message.data()), message.size()}};
  Sha256Digest digest{};
  travelcore::hmacSha256({key.data(), key.size()}, parts, 1, digest);
  return digest;
}

}  // namespace

TEST(Sha256, EmptyMessage) {
  EXPECT_EQ(toHex(digestOf("")), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

TEST(Sha256, Abc) {
  EXPECT_EQ(toHex(digestOf("abc")), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
}

TEST(Sha256, TwoBlockMessage) {
  EXPECT_EQ(toHex(digestOf("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")),
            "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
}

TEST(Sha256, MillionA) {
  const std::string message(1000000, 'a');
  Sha256 hasher;
  size_t offset = 0;
  while (offset < message.size()) {
    const size_t chunk = std::min<size_t>(997, message.size() - offset);
    hasher.update({reinterpret_cast<const uint8_t*>(message.data() + offset), chunk});
    offset += chunk;
  }
  Sha256Digest digest{};
  hasher.finish(digest);
  EXPECT_EQ(toHex(digest), "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
}

TEST(Sha256, StreamingMatchesOneShot) {
  const std::string message = "The quick brown fox jumps over the lazy dog";
  Sha256 hasher;
  for (const char value : message) {
    const uint8_t byte = static_cast<uint8_t>(value);
    hasher.update({&byte, 1});
  }
  Sha256Digest streamed{};
  hasher.finish(streamed);
  EXPECT_EQ(streamed, digestOf(message));
}

TEST(HmacSha256, Rfc4231Case1) {
  const std::vector<uint8_t> key(20, 0x0b);
  EXPECT_EQ(toHex(hmacOf(key, "Hi There")), "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
}

TEST(HmacSha256, Rfc4231Case2) {
  const std::vector<uint8_t> key = fromHex("4a656665");
  EXPECT_EQ(toHex(hmacOf(key, "what do ya want for nothing?")),
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
}

TEST(HmacSha256, Rfc4231Case6) {
  const std::vector<uint8_t> key(131, 0xaa);
  EXPECT_EQ(toHex(hmacOf(key, "Test Using Larger Than Block-Size Key - Hash Key First")),
            "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
}

TEST(HmacSha256, Rfc4231Case7) {
  const std::vector<uint8_t> key(131, 0xaa);
  const std::string message =
      "This is a test using a larger than block-size key and a larger than block-size data. The key needs to be "
      "hashed before being used by the HMAC algorithm.";
  EXPECT_EQ(toHex(hmacOf(key, message)), "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

TEST(HmacSha256, EmptyKeyAndMessage) {
  const std::vector<uint8_t> key;
  EXPECT_EQ(toHex(hmacOf(key, "")), "b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad");
}

TEST(HmacSha256, PartsConcatenate) {
  const std::vector<uint8_t> key = fromHex("00112233445566778899aabbccddeeff");
  const std::string first = "bundle";
  const std::string second = "-auth";
  const ByteRange parts[] = {{reinterpret_cast<const uint8_t*>(first.data()), first.size()},
                             {reinterpret_cast<const uint8_t*>(second.data()), second.size()}};
  Sha256Digest split{};
  travelcore::hmacSha256({key.data(), key.size()}, parts, 2, split);
  EXPECT_EQ(toHex(split), toHex(hmacOf(key, "bundle-auth")));
}

TEST(HmacSha256, StreamingChunksMatchOneShot) {
  const std::vector<uint8_t> key = fromHex("00112233445566778899aabbccddeeff");
  const std::string message = "streamed bundle auth parts across several chunks";
  travelcore::HmacSha256 hmac({key.data(), key.size()});
  size_t offset = 0;
  while (offset < message.size()) {
    const size_t chunk = std::min<size_t>(7, message.size() - offset);
    hmac.update({reinterpret_cast<const uint8_t*>(message.data() + offset), chunk});
    offset += chunk;
  }
  Sha256Digest streamed{};
  hmac.finish(streamed);
  EXPECT_EQ(streamed, hmacOf(key, message));
}
