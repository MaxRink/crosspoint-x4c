#pragma once

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BundleV1.h"
#include "CborTestWriter.h"
#include "Sha256.h"

namespace bundle_test {

using Bytes = cbor_test::Bytes;
using travelcore::AssetRole;
using travelcore::Authority;
using travelcore::BundleId;
using travelcore::ItemKind;
using travelcore::ItemSource;
using travelcore::ItemStatus;
using travelcore::Manifest;
using travelcore::Sensitivity;
using travelcore::Status;

constexpr std::array<uint8_t, 16> SENDER = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                                            0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};
constexpr std::array<uint8_t, 16> RECIPIENT = {0xff, 0xee, 0xdd, 0xcc, 0xbb, 0xaa, 0x99, 0x88,
                                               0x77, 0x66, 0x55, 0x44, 0x33, 0x22, 0x11, 0x00};
constexpr std::array<uint8_t, 16> ITEM_ID = {0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef,
                                             0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10};
constexpr std::array<uint8_t, 16> REVOKED_ID = {0xfe, 0xdc, 0xba, 0x98, 0x76, 0x54, 0x32, 0x10,
                                                0x01, 0x23, 0x45, 0x67, 0x89, 0xab, 0xcd, 0xef};
constexpr std::array<uint8_t, 16> DETAILS_ID = {0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11,
                                                0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11};
constexpr std::array<uint8_t, 16> FRAME_ID = {0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22,
                                              0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22};
constexpr std::array<uint8_t, 16> LEG_ID = {0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44,
                                            0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44, 0x44};
constexpr std::array<uint8_t, 32> KEY = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa,
                                         0xbb, 0xcc, 0xdd, 0xee, 0xff, 0x00, 0x11, 0x22, 0x33, 0x44, 0x55,
                                         0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff};

inline const std::string SYNTHETIC_TEXT =
    "SYNTHETIC TEST ITEM \xe2\x80\x94 NOT A TICKET\n"
    "This fixture exists only to exercise the reader and verifier.\n"
    "Nothing here is valid for travel, admission or payment.\n";

template <typename Container>
Bytes toBytes(const Container& value) {
  return Bytes(value.begin(), value.end());
}

inline std::array<uint8_t, 16> idFromIndex(const size_t index) {
  std::array<uint8_t, 16> id{};
  id[0] = 0xaa;
  id[1] = static_cast<uint8_t>(index >> 8);
  id[2] = static_cast<uint8_t>(index);
  id[15] = 0x55;
  return id;
}

inline Bytes readFixture(const std::string& name) {
  std::ifstream file(std::string(BUNDLE_V1_DATA_DIR) + "/" + name, std::ios::binary);
  return Bytes(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

inline Bytes textData() { return Bytes(SYNTHETIC_TEXT.begin(), SYNTHETIC_TEXT.end()); }

inline Bytes frameData() {
  Bytes frame(48000, 0x00);
  std::fill(frame.begin(), frame.begin() + 64, 0xff);
  return frame;
}

inline cbor_test::Pair kv(const std::string_view key, Bytes value) { return cbor_test::pair(key, std::move(value)); }

inline bool setValue(std::vector<cbor_test::Pair>& entries, const std::string_view key, Bytes value) {
  const Bytes encodedKey = cbor_test::text(key);
  for (cbor_test::Pair& entry : entries) {
    if (entry.key == encodedKey) {
      entry.value = std::move(value);
      return true;
    }
  }
  return false;
}

inline bool removeValue(std::vector<cbor_test::Pair>& entries, const std::string_view key) {
  const Bytes encodedKey = cbor_test::text(key);
  for (auto it = entries.begin(); it != entries.end(); ++it) {
    if (it->key == encodedKey) {
      entries.erase(it);
      return true;
    }
  }
  return false;
}

inline std::vector<cbor_test::Pair> baselineItem() {
  return {
      kv("id", cbor_test::byteString(toBytes(ITEM_ID))),
      kv("rev", cbor_test::uint(1)),
      kv("kind", cbor_test::text("synthetic")),
      kv("source", cbor_test::text("synthetic")),
      kv("authority", cbor_test::text("conditional-static")),
      kv("sensitivity", cbor_test::text("public")),
      kv("status", cbor_test::text("available")),
      kv("checked", cbor_test::integer(1766000000)),
      kv("start", cbor_test::null()),
      kv("end", cbor_test::null()),
      kv("refreshBy", cbor_test::null()),
      kv("leg", cbor_test::null()),
      kv("label", cbor_test::text("SYNTHETIC test card")),
      kv("views",
         cbor_test::array({cbor_test::byteString(toBytes(DETAILS_ID)), cbor_test::byteString(toBytes(FRAME_ID))})),
      kv("reviewed", cbor_test::boolean(true)),
  };
}

struct AssetSpec {
  std::array<uint8_t, 16> id{};
  std::array<uint8_t, 16> owner{};
  std::string role = "details";
  Bytes data;
  bool hasDimensions = false;
  uint64_t width = 0;
  uint64_t height = 0;
  bool sizeOverride = false;
  uint64_t size = 0;
  bool digestOverride = false;
  std::array<uint8_t, 32> digest{};
  std::vector<cbor_test::Pair> extra;
};

inline AssetSpec detailsSpec() {
  AssetSpec spec;
  spec.id = DETAILS_ID;
  spec.owner = ITEM_ID;
  spec.role = "details";
  spec.data = textData();
  return spec;
}

inline AssetSpec frameSpec() {
  AssetSpec spec;
  spec.id = FRAME_ID;
  spec.owner = ITEM_ID;
  spec.role = "symbol";
  spec.data = frameData();
  spec.hasDimensions = true;
  spec.width = 480;
  spec.height = 800;
  return spec;
}

inline std::vector<cbor_test::Pair> assetEntries(const AssetSpec& spec) {
  const std::array<uint8_t, 32> digest =
      spec.digestOverride ? spec.digest : travelcore::sha256({spec.data.data(), spec.data.size()});
  const uint64_t size = spec.sizeOverride ? spec.size : static_cast<uint64_t>(spec.data.size());
  std::vector<cbor_test::Pair> entries = {
      kv("id", cbor_test::byteString(toBytes(spec.id))),
      kv("owner", cbor_test::byteString(toBytes(spec.owner))),
      kv("role", cbor_test::text(spec.role)),
      kv("width", spec.hasDimensions ? cbor_test::uint(spec.width) : cbor_test::null()),
      kv("height", spec.hasDimensions ? cbor_test::uint(spec.height) : cbor_test::null()),
      kv("size", cbor_test::uint(size)),
      kv("sha256", cbor_test::byteString(toBytes(digest))),
  };
  entries.insert(entries.end(), spec.extra.begin(), spec.extra.end());
  return entries;
}

inline std::vector<cbor_test::Pair> revocationEntries(const travelcore::Revocation& revocation) {
  return {
      kv("id", cbor_test::byteString(toBytes(revocation.id))),
      kv("rev", cbor_test::uint(revocation.rev)),
  };
}

struct ManifestSpec {
  uint64_t version = 1;
  std::array<uint8_t, 16> sender = SENDER;
  std::array<uint8_t, 16> recipient = RECIPIENT;
  uint64_t generation = 1;
  int64_t created = 1766000000;
  std::vector<std::vector<cbor_test::Pair>> items = {baselineItem()};
  std::vector<AssetSpec> assets = {detailsSpec(), frameSpec()};
  std::vector<travelcore::Revocation> revoked = {{REVOKED_ID, 1}};
};

inline std::vector<cbor_test::Pair> rootPairs(const ManifestSpec& spec) {
  std::vector<Bytes> itemMaps;
  for (const std::vector<cbor_test::Pair>& item : spec.items) itemMaps.push_back(cbor_test::map(item));
  std::vector<Bytes> assetMaps;
  for (const AssetSpec& asset : spec.assets) assetMaps.push_back(cbor_test::map(assetEntries(asset)));
  std::vector<Bytes> revocationMaps;
  for (const travelcore::Revocation& revocation : spec.revoked) {
    revocationMaps.push_back(cbor_test::map(revocationEntries(revocation)));
  }

  return {
      kv("v", cbor_test::uint(spec.version)),
      kv("sender", cbor_test::byteString(toBytes(spec.sender))),
      kv("recipient", cbor_test::byteString(toBytes(spec.recipient))),
      kv("generation", cbor_test::uint(spec.generation)),
      kv("created", cbor_test::integer(spec.created)),
      kv("items", cbor_test::array(itemMaps)),
      kv("assets", cbor_test::array(assetMaps)),
      kv("revoked", cbor_test::array(revocationMaps)),
  };
}

inline Bytes buildManifest(const ManifestSpec& spec) { return cbor_test::map(rootPairs(spec)); }

inline Bytes buildBlob(const ManifestSpec& spec) {
  Bytes blob;
  for (const AssetSpec& asset : spec.assets) blob.insert(blob.end(), asset.data.begin(), asset.data.end());
  return blob;
}

struct Built {
  Bytes manifest;
  Bytes blob;
};

inline Built build(const ManifestSpec& spec) { return {buildManifest(spec), buildBlob(spec)}; }

inline Bytes makeEnvelope(const Bytes& manifest, const Bytes& blob, const std::array<uint8_t, 32>& key,
                          const bool validTag = true, const std::optional<uint32_t> declaredLength = std::nullopt) {
  Bytes out(travelcore::BUNDLE_MAGIC, travelcore::BUNDLE_MAGIC + sizeof(travelcore::BUNDLE_MAGIC));
  const uint32_t length = declaredLength.value_or(static_cast<uint32_t>(manifest.size()));
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(length >> shift));
  out.insert(out.end(), manifest.begin(), manifest.end());
  out.insert(out.end(), blob.begin(), blob.end());

  constexpr uint8_t AUTH_PREFIX[16] = {'X', '4', 'C', 'T', '1', '-', 'b', 'u', 'n', 'd', 'l', 'e', '-', 'v', '1', 0};
  const std::array<uint8_t, 4> lengthBytes = {static_cast<uint8_t>(length >> 24), static_cast<uint8_t>(length >> 16),
                                              static_cast<uint8_t>(length >> 8), static_cast<uint8_t>(length)};
  const travelcore::ByteRange parts[] = {
      {AUTH_PREFIX, sizeof(AUTH_PREFIX)},
      {lengthBytes.data(), lengthBytes.size()},
      {manifest.data(), manifest.size()},
      {blob.data(), blob.size()},
  };
  travelcore::Sha256Digest tag{};
  travelcore::hmacSha256({key.data(), key.size()}, parts, sizeof(parts) / sizeof(parts[0]), tag);
  if (!validTag) tag[0] ^= 0xff;
  out.insert(out.end(), tag.begin(), tag.end());
  return out;
}

inline Status parseBytes(const Bytes& bundle, const std::array<uint8_t, 32>& key = KEY) {
  Manifest manifest;
  return travelcore::parseBundle({bundle.data(), bundle.size()}, {key.data(), key.size()}, manifest);
}

inline Status parseBuilt(const Built& built, const std::array<uint8_t, 32>& key = KEY) {
  return parseBytes(makeEnvelope(built.manifest, built.blob, key), key);
}

inline ::testing::AssertionResult statusIs(const Status actual, const Status expected) {
  if (actual == expected) return ::testing::AssertionSuccess();
  return ::testing::AssertionFailure() << "expected " << travelcore::statusName(expected) << " but got "
                                       << travelcore::statusName(actual);
}

inline std::vector<cbor_test::Pair> sortedRootPairs(const ManifestSpec& spec) {
  std::vector<cbor_test::Pair> pairs = rootPairs(spec);
  std::sort(pairs.begin(), pairs.end(),
            [](const cbor_test::Pair& left, const cbor_test::Pair& right) { return left.key < right.key; });
  return pairs;
}

}  // namespace bundle_test
