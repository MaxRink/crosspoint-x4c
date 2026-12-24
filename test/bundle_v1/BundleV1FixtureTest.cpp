#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "BundleV1.h"
#include "BundleV1TestUtil.h"

namespace {

using bundle_test::Bytes;
using bundle_test::KEY;
using travelcore::AssetRole;
using travelcore::Authority;
using travelcore::ItemKind;
using travelcore::ItemSource;
using travelcore::ItemStatus;
using travelcore::Manifest;
using travelcore::Sensitivity;
using travelcore::Status;

Status parseFixture(const Bytes& bundle, Manifest& manifest) {
  return travelcore::parseBundle({bundle.data(), bundle.size()}, {KEY.data(), KEY.size()}, manifest);
}

uint32_t manifestLengthOf(const Bytes& bundle) {
  return (static_cast<uint32_t>(bundle[5]) << 24) | (static_cast<uint32_t>(bundle[6]) << 16) |
         (static_cast<uint32_t>(bundle[7]) << 8) | static_cast<uint32_t>(bundle[8]);
}

}  // namespace

TEST(BundleV1Fixture, SyntheticG1Decodes) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());

  Manifest manifest;
  ASSERT_EQ(parseFixture(bundle, manifest), Status::Ok);

  EXPECT_EQ(manifest.version, 1U);
  EXPECT_EQ(manifest.sender, bundle_test::SENDER);
  EXPECT_EQ(manifest.recipient, bundle_test::RECIPIENT);
  EXPECT_EQ(manifest.generation, 1U);
  EXPECT_EQ(manifest.created, 1766000000);

  ASSERT_EQ(manifest.items.size(), 1U);
  const travelcore::Item& item = manifest.items[0];
  EXPECT_EQ(item.id, bundle_test::ITEM_ID);
  EXPECT_EQ(item.rev, 1U);
  EXPECT_EQ(item.kind, ItemKind::Synthetic);
  EXPECT_EQ(item.source, ItemSource::Synthetic);
  EXPECT_EQ(item.authority, Authority::ConditionalStatic);
  EXPECT_EQ(item.sensitivity, Sensitivity::Public);
  EXPECT_EQ(item.status, ItemStatus::Available);
  EXPECT_EQ(item.checked, 1766000000);
  EXPECT_FALSE(item.hasStart);
  EXPECT_FALSE(item.hasEnd);
  EXPECT_FALSE(item.hasRefreshBy);
  EXPECT_FALSE(item.hasLeg);
  EXPECT_EQ(item.label, "SYNTHETIC test card");
  EXPECT_TRUE(item.reviewed);
  ASSERT_EQ(item.views.size(), 2U);
  EXPECT_EQ(item.views[0], bundle_test::DETAILS_ID);
  EXPECT_EQ(item.views[1], bundle_test::FRAME_ID);

  ASSERT_EQ(manifest.assets.size(), 2U);
  const travelcore::Asset& details = manifest.assets[0];
  EXPECT_EQ(details.id, bundle_test::DETAILS_ID);
  EXPECT_EQ(details.owner, bundle_test::ITEM_ID);
  EXPECT_EQ(details.role, AssetRole::Details);
  EXPECT_FALSE(details.hasDimensions);
  EXPECT_EQ(details.data.size, bundle_test::SYNTHETIC_TEXT.size());
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(details.data.data), details.data.size),
            bundle_test::SYNTHETIC_TEXT);
  EXPECT_EQ(details.sha256, travelcore::sha256(details.data));

  const travelcore::Asset& frame = manifest.assets[1];
  EXPECT_EQ(frame.id, bundle_test::FRAME_ID);
  EXPECT_EQ(frame.owner, bundle_test::ITEM_ID);
  EXPECT_EQ(frame.role, AssetRole::Symbol);
  EXPECT_TRUE(frame.hasDimensions);
  EXPECT_EQ(frame.width, 480U);
  EXPECT_EQ(frame.height, 800U);
  EXPECT_EQ(frame.data.size, travelcore::BUNDLE_FRAME_BYTES);
  ASSERT_NE(frame.data.data, nullptr);
  EXPECT_EQ(frame.data.data[0], 0xffU);
  EXPECT_EQ(frame.sha256, travelcore::sha256(frame.data));

  ASSERT_EQ(manifest.revoked.size(), 1U);
  EXPECT_EQ(manifest.revoked[0].id, bundle_test::REVOKED_ID);
  EXPECT_EQ(manifest.revoked[0].rev, 1U);
}

TEST(BundleV1Fixture, SyntheticG2ReplacesFrameAndBumpsRevision) {
  const Bytes g1Bytes = bundle_test::readFixture("synthetic-g1.x4ct");
  const Bytes g2Bytes = bundle_test::readFixture("synthetic-g2.x4ct");
  ASSERT_FALSE(g1Bytes.empty());
  ASSERT_FALSE(g2Bytes.empty());

  Manifest g1;
  Manifest g2;
  ASSERT_EQ(parseFixture(g1Bytes, g1), Status::Ok);
  ASSERT_EQ(parseFixture(g2Bytes, g2), Status::Ok);

  EXPECT_EQ(g2.generation, 2U);
  ASSERT_EQ(g2.items.size(), 1U);
  EXPECT_EQ(g2.items[0].rev, 2U);
  ASSERT_EQ(g1.assets.size(), 2U);
  ASSERT_EQ(g2.assets.size(), 2U);
  EXPECT_EQ(g1.assets[0].sha256, g2.assets[0].sha256);
  EXPECT_NE(g1.assets[1].sha256, g2.assets[1].sha256);
  ASSERT_EQ(g1.assets[1].data.size, g2.assets[1].data.size);
  EXPECT_NE(Bytes(g1.assets[1].data.data, g1.assets[1].data.data + g1.assets[1].data.size),
            Bytes(g2.assets[1].data.data, g2.assets[1].data.data + g2.assets[1].data.size));
  EXPECT_EQ(g1.revoked[0].id, g2.revoked[0].id);
  EXPECT_EQ(g1.revoked[0].rev, g2.revoked[0].rev);
}

TEST(BundleV1Fixture, AssetBytesBorrowTheBundleBuffer) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());

  Manifest manifest;
  ASSERT_EQ(parseFixture(bundle, manifest), Status::Ok);
  const uint8_t* const begin = bundle.data();
  const uint8_t* const end = bundle.data() + bundle.size();
  for (const travelcore::Asset& asset : manifest.assets) {
    EXPECT_GE(asset.data.data, begin);
    EXPECT_LE(asset.data.data + asset.data.size, end);
  }
}

TEST(BundleV1Fixture, RejectsWrongKey) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  std::array<uint8_t, 32> wrongKey = KEY;
  wrongKey[0] ^= 0xffU;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle, wrongKey), Status::AuthenticationFailed));
}

TEST(BundleV1Fixture, RejectsCorruptedTag) {
  Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  bundle.back() ^= 0xffU;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle), Status::AuthenticationFailed));
}

TEST(BundleV1Fixture, RejectsCorruptedManifest) {
  Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  bundle[9 + 5] ^= 0x01U;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle), Status::AuthenticationFailed));
}

TEST(BundleV1Fixture, RejectsCorruptedAsset) {
  Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  bundle[9 + manifestLengthOf(bundle) + 10] ^= 0x01U;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle), Status::AuthenticationFailed));
}

TEST(BundleV1Fixture, RejectsBadMagic) {
  Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  bundle[0] = 'Y';
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle), Status::BadMagic));
}

TEST(BundleV1Fixture, RejectsTruncatedEnvelope) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  const uint32_t manifestLength = manifestLengthOf(bundle);

  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes({}), Status::Truncated));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(Bytes(40, 0)), Status::Truncated));

  Bytes oneByteShort = bundle;
  oneByteShort.resize(9 + manifestLength + 32 - 1);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(oneByteShort), Status::Truncated));
}

TEST(BundleV1Fixture, RejectsInvalidManifestLength) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());

  Bytes zeroLength = bundle;
  zeroLength[5] = 0;
  zeroLength[6] = 0;
  zeroLength[7] = 0;
  zeroLength[8] = 0;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(zeroLength), Status::BadManifestLength));

  Bytes tooLong = bundle;
  const uint32_t overLimit = static_cast<uint32_t>(travelcore::BUNDLE_MANIFEST_LIMIT) + 1;
  tooLong[5] = static_cast<uint8_t>(overLimit >> 24);
  tooLong[6] = static_cast<uint8_t>(overLimit >> 16);
  tooLong[7] = static_cast<uint8_t>(overLimit >> 8);
  tooLong[8] = static_cast<uint8_t>(overLimit);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(tooLong), Status::BadManifestLength));
}

TEST(BundleV1Fixture, RejectsTransferAboveLimit) {
  Bytes bundle(travelcore::BUNDLE_MAGIC, travelcore::BUNDLE_MAGIC + sizeof(travelcore::BUNDLE_MAGIC));
  bundle.insert(bundle.end(), {0x00, 0x00, 0x00, 0x01});
  bundle.push_back(0x00);
  bundle.resize(bundle.size() + travelcore::BUNDLE_TRANSFER_LIMIT, 0x00);
  bundle.resize(bundle.size() + 32, 0x00);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBytes(bundle), Status::TransferTooLarge));
}

TEST(BundleV1Fixture, ResetsOutputOnFailure) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());

  Manifest manifest;
  ASSERT_EQ(parseFixture(bundle, manifest), Status::Ok);
  ASSERT_EQ(manifest.items.size(), 1U);

  Bytes corrupted = bundle;
  corrupted.back() ^= 0xffU;
  EXPECT_TRUE(bundle_test::statusIs(parseFixture(corrupted, manifest), Status::AuthenticationFailed));
  EXPECT_TRUE(manifest.items.empty());
  EXPECT_TRUE(manifest.assets.empty());
  EXPECT_TRUE(manifest.revoked.empty());
  EXPECT_EQ(manifest.version, 0U);
}

TEST(BundleV1Fixture, RejectsInvalidArguments) {
  Manifest manifest;
  EXPECT_TRUE(bundle_test::statusIs(travelcore::parseBundle({nullptr, 1}, {KEY.data(), KEY.size()}, manifest),
                                    Status::InvalidArgument));
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  EXPECT_TRUE(bundle_test::statusIs(travelcore::parseBundle({bundle.data(), bundle.size()}, {nullptr, 1}, manifest),
                                    Status::InvalidArgument));
}

TEST(BundleV1Fixture, ParseManifestMatchesAuthenticatedMetadataWithoutAssetBytes) {
  const Bytes bundle = bundle_test::readFixture("synthetic-g1.x4ct");
  ASSERT_FALSE(bundle.empty());
  const uint32_t manifestLength = (static_cast<uint32_t>(bundle[5]) << 24) |
                                  (static_cast<uint32_t>(bundle[6]) << 16) |
                                  (static_cast<uint32_t>(bundle[7]) << 8) | static_cast<uint32_t>(bundle[8]);
  Manifest manifest;
  ASSERT_EQ(travelcore::parseManifest({bundle.data() + 9, manifestLength}, manifest), Status::Ok);
  ASSERT_EQ(manifest.items.size(), 1U);
  EXPECT_EQ(manifest.generation, 1U);
  ASSERT_EQ(manifest.assets.size(), 2U);
  EXPECT_EQ(manifest.assets[0].declaredSize, bundle_test::SYNTHETIC_TEXT.size());
  EXPECT_EQ(manifest.assets[1].declaredSize, 48000U);
  EXPECT_EQ(manifest.assets[1].data.size, 0U);
  EXPECT_EQ(manifest.assets[1].data.data, nullptr);
}
