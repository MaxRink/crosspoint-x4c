#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "BundleV1.h"
#include "BundleV1TestUtil.h"

namespace {

using bundle_test::AssetSpec;
using bundle_test::Built;
using bundle_test::Bytes;
using bundle_test::ManifestSpec;
using travelcore::Manifest;
using travelcore::Status;

Built buildWithRootPairs(const ManifestSpec& spec, std::vector<cbor_test::Pair> pairs, const bool sortKeys = true) {
  return {cbor_test::map(std::move(pairs), sortKeys), bundle_test::buildBlob(spec)};
}

void setItemEnum(ManifestSpec& spec, const char* key, const char* value) {
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], key, cbor_test::text(value)));
}

}  // namespace

TEST(BundleV1Manifest, RejectsNonCanonicalInteger) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "v", Bytes{0x18, 0x01}));
  EXPECT_TRUE(
      bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::NonCanonicalCbor));
}

TEST(BundleV1Manifest, RejectsDuplicateRootKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  pairs.push_back(bundle_test::kv("v", cbor_test::uint(1)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::DuplicateKey));
}

TEST(BundleV1Manifest, RejectsNonCanonicalMapOrder) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::sortedRootPairs(spec);
  ASSERT_GE(pairs.size(), 2U);
  std::swap(pairs[0], pairs[1]);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs, false)),
                                    Status::NonCanonicalMapOrder));
}

TEST(BundleV1Manifest, RejectsUnknownRootKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  pairs.push_back(bundle_test::kv("zz", cbor_test::null()));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::UnknownKey));
}

TEST(BundleV1Manifest, RejectsMissingRootKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::removeValue(pairs, "created"));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::MissingKey));
}

TEST(BundleV1Manifest, RejectsNonTextMapKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  pairs.insert(pairs.begin(), cbor_test::Pair{cbor_test::uint(1), cbor_test::uint(1)});
  EXPECT_TRUE(
      bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs, false)), Status::InvalidKeyType));
}

TEST(BundleV1Manifest, RejectsUnsupportedSchema) {
  ManifestSpec spec;
  spec.version = 2;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::UnsupportedSchema));

  spec.version = 0;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::UnsupportedSchema));
}

TEST(BundleV1Manifest, RejectsWrongSchemaType) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "v", cbor_test::byteString({0x01})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsBooleanSchemaVersion) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "v", cbor_test::boolean(true)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsTrailingManifestBytes) {
  ManifestSpec spec;
  Built built = bundle_test::build(spec);
  built.manifest.push_back(0x00);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(built), Status::TrailingBytes));
}

TEST(BundleV1Manifest, RejectsManifestTruncatedInsideItem) {
  ManifestSpec spec;
  Built built = bundle_test::build(spec);
  const Bytes itemId = bundle_test::toBytes(bundle_test::ITEM_ID);
  const auto itemIdStart = std::search(built.manifest.begin(), built.manifest.end(), itemId.begin(), itemId.end());
  ASSERT_NE(itemIdStart, built.manifest.end());
  ASSERT_LT(static_cast<size_t>(itemIdStart - built.manifest.begin()), 32U);
  built.manifest.resize(static_cast<size_t>(itemIdStart - built.manifest.begin()) + 8);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(built), Status::Truncated));
}

TEST(BundleV1Manifest, RejectsIndefiniteLength) {
  ManifestSpec spec;
  Bytes manifest{0xbf};
  const Bytes body = cbor_test::encodePairs(bundle_test::rootPairs(spec));
  manifest.insert(manifest.end(), body.begin(), body.end());
  manifest.push_back(0xff);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt({manifest, bundle_test::buildBlob(spec)}),
                                    Status::IndefiniteLength));
}

TEST(BundleV1Manifest, RejectsTags) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "v", Bytes{0xc1, 0x01}));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::MalformedCbor));
}

TEST(BundleV1Manifest, RejectsFloats) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "created", Bytes{0xfb, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::MalformedCbor));
}

TEST(BundleV1Manifest, RejectsNestingDeeperThanEight) {
  ManifestSpec spec;
  Bytes nested = cbor_test::null();
  for (int i = 0; i < 9; ++i) nested = cbor_test::array({nested});
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", nested));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::NestingTooDeep));
}

TEST(BundleV1Manifest, RejectsInvalidUtf8) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", cbor_test::textBytes({0xc0, 0x80})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidUtf8));
}

TEST(BundleV1Manifest, RejectsStringLongerThan256Bytes) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", cbor_test::text(std::string(257, 'a'))));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::StringTooLong));
}

TEST(BundleV1Manifest, AcceptsStringAt256Bytes) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", cbor_test::text(std::string(256, 'a'))));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::Ok));
}

TEST(BundleV1Manifest, RejectsEmptyLabel) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", cbor_test::text("")));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsUnknownItemKey) {
  ManifestSpec spec;
  spec.items[0].push_back(bundle_test::kv("zz", cbor_test::null()));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::UnknownKey));
}

TEST(BundleV1Manifest, RejectsMissingItemKey) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::removeValue(spec.items[0], "label"));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::MissingKey));
}

TEST(BundleV1Manifest, RejectsUnknownEnums) {
  struct Case {
    const char* key;
    const char* value;
  };
  const Case cases[] = {
      {"kind", "wat"}, {"source", "wat"}, {"authority", "wat"}, {"sensitivity", "wat"}, {"status", "wat"},
  };
  for (const Case& testCase : cases) {
    SCOPED_TRACE(testCase.key);
    ManifestSpec spec;
    setItemEnum(spec, testCase.key, testCase.value);
    EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
  }
}

TEST(BundleV1Manifest, RejectsPayer) {
  ManifestSpec spec;
  setItemEnum(spec, "kind", "payer");
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::ForbiddenKind));
}

TEST(BundleV1Manifest, KindAuthorityMatrix) {
  struct KindCase {
    const char* kind;
    std::array<bool, 4> allowed;
  };
  // Order matches authorities below: details, issuer-only, conditional-static, pilot.
  const KindCase kinds[] = {
      {"synthetic", {true, false, true, false}},         {"itinerary", {true, false, false, false}},
      {"book-link", {true, false, false, false}},        {"app-only", {false, true, false, false}},
      {"rotating", {false, true, false, false}},         {"payer", {false, true, false, false}},
      {"interrail-mobile", {false, true, false, false}}, {"bonus-proof", {true, false, true, false}},
      {"voucher", {true, false, true, false}},           {"request", {true, false, true, false}},
      {"boarding", {true, false, true, false}},          {"event", {true, false, true, false}},
      {"personal-id", {false, false, true, true}},       {"bc100-bound", {false, true, false, true}},
  };
  const char* authorities[] = {"details", "issuer-only", "conditional-static", "pilot"};

  for (const KindCase& kindCase : kinds) {
    for (size_t authorityIndex = 0; authorityIndex < 4; ++authorityIndex) {
      SCOPED_TRACE(std::string(kindCase.kind) + "/" + authorities[authorityIndex]);
      ManifestSpec spec;
      // Details-only views isolate this matrix from the symbol rules.
      spec.assets = {bundle_test::detailsSpec()};
      ASSERT_TRUE(bundle_test::setValue(
          spec.items[0], "views",
          cbor_test::array({cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID))})));
      setItemEnum(spec, "kind", kindCase.kind);
      setItemEnum(spec, "authority", authorities[authorityIndex]);

      const Status expected = std::string_view(kindCase.kind) == "payer"
                                  ? Status::ForbiddenKind
                                  : (kindCase.allowed[authorityIndex] ? Status::Ok : Status::PolicyViolation);
      EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), expected));
    }
  }
}

TEST(BundleV1Manifest, RejectsZeroAndNegativeRevisions) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "rev", cbor_test::uint(0)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));

  spec = ManifestSpec{};
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "rev", cbor_test::integer(-1)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsStartAfterEnd) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "start", cbor_test::integer(200)));
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "end", cbor_test::integer(100)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, AcceptsSignedTimesRoundTrip) {
  ManifestSpec spec;
  spec.created = -100;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "checked", cbor_test::integer(-1)));
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "start", cbor_test::integer(-100)));
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "end", cbor_test::integer(0)));
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "refreshBy", cbor_test::integer(-5)));

  const Built built = bundle_test::build(spec);
  const Bytes envelope = bundle_test::makeEnvelope(built.manifest, built.blob, bundle_test::KEY);
  Manifest manifest;
  ASSERT_EQ(travelcore::parseBundle({envelope.data(), envelope.size()},
                                    {bundle_test::KEY.data(), bundle_test::KEY.size()}, manifest),
            Status::Ok);
  EXPECT_EQ(manifest.created, -100);
  ASSERT_EQ(manifest.items.size(), 1U);
  EXPECT_EQ(manifest.items[0].checked, -1);
  EXPECT_TRUE(manifest.items[0].hasStart);
  EXPECT_EQ(manifest.items[0].start, -100);
  EXPECT_TRUE(manifest.items[0].hasEnd);
  EXPECT_EQ(manifest.items[0].end, 0);
  EXPECT_TRUE(manifest.items[0].hasRefreshBy);
  EXPECT_EQ(manifest.items[0].refreshBy, -5);
}

TEST(BundleV1Manifest, ParsesOptionalLeg) {
  ManifestSpec spec;
  ASSERT_TRUE(
      bundle_test::setValue(spec.items[0], "leg", cbor_test::byteString(bundle_test::toBytes(bundle_test::LEG_ID))));
  const Built built = bundle_test::build(spec);
  const Bytes envelope = bundle_test::makeEnvelope(built.manifest, built.blob, bundle_test::KEY);
  Manifest manifest;
  ASSERT_EQ(travelcore::parseBundle({envelope.data(), envelope.size()},
                                    {bundle_test::KEY.data(), bundle_test::KEY.size()}, manifest),
            Status::Ok);
  ASSERT_EQ(manifest.items.size(), 1U);
  EXPECT_TRUE(manifest.items[0].hasLeg);
  EXPECT_EQ(manifest.items[0].leg, bundle_test::LEG_ID);
}

TEST(BundleV1Manifest, RejectsZeroGeneration) {
  ManifestSpec spec;
  spec.generation = 0;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsNegativeGeneration) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "generation", cbor_test::integer(-1)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsWrongIdentifierSize) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  ASSERT_TRUE(bundle_test::setValue(pairs, "sender", cbor_test::byteString({0x00})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsEmptyViews) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "views", cbor_test::array({})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsTooManyViews) {
  ManifestSpec spec;
  std::vector<Bytes> views;
  for (int i = 0; i < 9; ++i) {
    views.push_back(cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID)));
  }
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "views", cbor_test::array(views)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TooManyViews));
}

TEST(BundleV1Manifest, RejectsOversizedGenericContainer) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(spec.items[0], "label", cbor_test::head(4, 100001)));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TooManyContainerItems));
}

TEST(BundleV1Manifest, RejectsDuplicateView) {
  ManifestSpec spec;
  ASSERT_TRUE(
      bundle_test::setValue(spec.items[0], "views",
                            cbor_test::array({cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID)),
                                              cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID))})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::DuplicateView));
}

TEST(BundleV1Manifest, RejectsMissingAsset) {
  ManifestSpec spec;
  ASSERT_TRUE(bundle_test::setValue(
      spec.items[0], "views",
      cbor_test::array({cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID)),
                        cbor_test::byteString(bundle_test::toBytes(bundle_test::FRAME_ID)),
                        cbor_test::byteString(bundle_test::toBytes(bundle_test::idFromIndex(999)))})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::MissingAsset));
}

TEST(BundleV1Manifest, RejectsOrphanAsset) {
  ManifestSpec spec;
  ASSERT_TRUE(
      bundle_test::setValue(spec.items[0], "views",
                            cbor_test::array({cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID))})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::OrphanAsset));
}

TEST(BundleV1Manifest, RejectsAssetOwnerMismatch) {
  ManifestSpec spec;
  spec.assets[1].owner = bundle_test::REVOKED_ID;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::AssetOwnerMismatch));
}

TEST(BundleV1Manifest, RejectsDuplicateItem) {
  ManifestSpec spec;
  spec.items.push_back(spec.items[0]);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::DuplicateItem));
}

TEST(BundleV1Manifest, RejectsDuplicateAsset) {
  ManifestSpec spec;
  spec.assets.push_back(spec.assets[0]);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::DuplicateAsset));
}

TEST(BundleV1Manifest, RejectsDuplicateRevocation) {
  ManifestSpec spec;
  spec.revoked.push_back(spec.revoked[0]);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::DuplicateRevocation));
}

TEST(BundleV1Manifest, RejectsRevokedItemPresent) {
  ManifestSpec spec;
  spec.revoked[0].id = bundle_test::ITEM_ID;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::RevokedItemPresent));
}

TEST(BundleV1Manifest, RejectsZeroRevocationRevision) {
  ManifestSpec spec;
  spec.revoked[0].rev = 0;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsUnknownAssetKey) {
  ManifestSpec spec;
  spec.assets[0].extra.push_back(bundle_test::kv("zz", cbor_test::null()));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::UnknownKey));
}

TEST(BundleV1Manifest, RejectsMissingAssetKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  std::vector<cbor_test::Pair> entries = bundle_test::assetEntries(spec.assets[0]);
  ASSERT_TRUE(bundle_test::removeValue(entries, "role"));
  ASSERT_TRUE(bundle_test::setValue(
      pairs, "assets",
      cbor_test::array({cbor_test::map(entries), cbor_test::map(bundle_test::assetEntries(spec.assets[1]))})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::MissingKey));
}

TEST(BundleV1Manifest, RejectsUnknownRevocationKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  std::vector<cbor_test::Pair> entries = bundle_test::revocationEntries(spec.revoked[0]);
  entries.push_back(bundle_test::kv("zz", cbor_test::null()));
  ASSERT_TRUE(bundle_test::setValue(pairs, "revoked", cbor_test::array({cbor_test::map(entries)})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::UnknownKey));
}

TEST(BundleV1Manifest, RejectsMissingRevocationKey) {
  ManifestSpec spec;
  std::vector<cbor_test::Pair> pairs = bundle_test::rootPairs(spec);
  std::vector<cbor_test::Pair> entries = bundle_test::revocationEntries(spec.revoked[0]);
  ASSERT_TRUE(bundle_test::removeValue(entries, "rev"));
  ASSERT_TRUE(bundle_test::setValue(pairs, "revoked", cbor_test::array({cbor_test::map(entries)})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(buildWithRootPairs(spec, pairs)), Status::MissingKey));
}

TEST(BundleV1Manifest, RejectsInvalidAssetRole) {
  ManifestSpec spec;
  spec.assets[0].role = "wat";
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidValue));
}

TEST(BundleV1Manifest, RejectsAssetDigestMismatch) {
  ManifestSpec spec;
  spec.assets[1].digestOverride = true;
  spec.assets[1].digest = travelcore::sha256({spec.assets[1].data.data(), spec.assets[1].data.size()});
  spec.assets[1].digest[0] ^= 0xffU;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::AssetDigestMismatch));
}

TEST(BundleV1Manifest, RejectsAssetSizeBeyondBlob) {
  ManifestSpec spec;
  spec.assets[1].sizeOverride = true;
  spec.assets[1].size = travelcore::BUNDLE_FRAME_BYTES + 1;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::AssetSizeMismatch));
}

TEST(BundleV1Manifest, RejectsTrailingAssetBytes) {
  ManifestSpec spec;
  spec.assets = {bundle_test::detailsSpec()};
  spec.assets[0].data = Bytes(155, 'a');
  spec.assets[0].sizeOverride = true;
  spec.assets[0].size = 100;
  const Bytes firstHundred(spec.assets[0].data.begin(), spec.assets[0].data.begin() + 100);
  spec.assets[0].digestOverride = true;
  spec.assets[0].digest = travelcore::sha256({firstHundred.data(), firstHundred.size()});
  ASSERT_TRUE(
      bundle_test::setValue(spec.items[0], "views",
                            cbor_test::array({cbor_test::byteString(bundle_test::toBytes(bundle_test::DETAILS_ID))})));
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TrailingAssetBytes));
}

TEST(BundleV1Manifest, RejectsWrongFrameDimensions) {
  ManifestSpec spec;
  spec.assets[1].width = 500;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidAsset));
}

TEST(BundleV1Manifest, AcceptsLandscapeFrame) {
  ManifestSpec spec;
  spec.assets[1].width = 800;
  spec.assets[1].height = 480;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::Ok));
}

TEST(BundleV1Manifest, RejectsBlankFrame) {
  ManifestSpec spec;
  spec.assets[1].data.assign(travelcore::BUNDLE_FRAME_BYTES, 0x00);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::BlankFrame));
}

TEST(BundleV1Manifest, RejectsFrameWithWrongLength) {
  ManifestSpec spec;
  spec.assets[1].data.resize(travelcore::BUNDLE_FRAME_BYTES - 1);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidAsset));
}

TEST(BundleV1Manifest, RejectsDetailsAssetWithDimensions) {
  ManifestSpec spec;
  spec.assets[0].hasDimensions = true;
  spec.assets[0].width = 480;
  spec.assets[0].height = 800;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidAsset));
}

TEST(BundleV1Manifest, RejectsSymbolWithoutDimensions) {
  ManifestSpec spec;
  spec.assets[1].hasDimensions = false;
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidAsset));
}

TEST(BundleV1Manifest, RejectsInvalidUtf8TextAsset) {
  ManifestSpec spec;
  spec.assets[0].data = {0xff, 0xfe};
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::InvalidUtf8));
}

TEST(BundleV1Manifest, SymbolPolicy) {
  struct Case {
    const char* kind;
    const char* authority;
    const char* sensitivity;
    const char* status;
    bool reviewed;
    Status expected;
  };
  const Case cases[] = {
      {"synthetic", "conditional-static", "public", "available", true, Status::Ok},
      {"synthetic", "conditional-static", "bearer", "available", true, Status::Ok},
      {"synthetic", "pilot", "public", "available", true, Status::PolicyViolation},
      {"synthetic", "conditional-static", "public", "withdrawn", true, Status::PolicyViolation},
      {"synthetic", "conditional-static", "public", "available", false, Status::PolicyViolation},
      {"synthetic", "details", "public", "available", true, Status::PolicyViolation},
      {"itinerary", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"book-link", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"app-only", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"rotating", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"interrail-mobile", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"bonus-proof", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"request", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"bc100-bound", "conditional-static", "personal", "available", true, Status::PolicyViolation},
      {"bc100-bound", "pilot", "personal", "available", true, Status::Ok},
      {"boarding", "pilot", "personal", "available", true, Status::PolicyViolation},
      {"boarding", "conditional-static", "personal", "available", true, Status::Ok},
      {"event", "pilot", "personal", "available", true, Status::PolicyViolation},
      {"event", "conditional-static", "personal", "available", true, Status::Ok},
      {"voucher", "pilot", "personal", "available", true, Status::PolicyViolation},
      {"voucher", "conditional-static", "personal", "available", true, Status::Ok},
      {"personal-id", "conditional-static", "personal", "available", true, Status::Ok},
      {"personal-id", "pilot", "bearer", "available", true, Status::Ok},
      {"personal-id", "conditional-static", "public", "available", true, Status::PolicyViolation},
  };

  for (const Case& testCase : cases) {
    SCOPED_TRACE(std::string(testCase.kind) + "/" + testCase.authority + "/" + testCase.sensitivity);
    ManifestSpec spec;
    setItemEnum(spec, "kind", testCase.kind);
    setItemEnum(spec, "authority", testCase.authority);
    setItemEnum(spec, "sensitivity", testCase.sensitivity);
    setItemEnum(spec, "status", testCase.status);
    ASSERT_TRUE(bundle_test::setValue(spec.items[0], "reviewed", cbor_test::boolean(testCase.reviewed)));
    EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), testCase.expected));
  }
}

TEST(BundleV1Manifest, RejectsTooManyItems) {
  ManifestSpec spec;
  spec.items.assign(travelcore::BUNDLE_ITEM_LIMIT + 1, bundle_test::baselineItem());
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TooManyItems));
}

TEST(BundleV1Manifest, RejectsTooManyAssets) {
  ManifestSpec spec;
  spec.assets.clear();
  for (size_t i = 0; i < travelcore::BUNDLE_ASSET_LIMIT + 1; ++i) {
    AssetSpec asset;
    asset.id = bundle_test::idFromIndex(i + 1000);
    asset.owner = bundle_test::ITEM_ID;
    asset.role = "details";
    spec.assets.push_back(asset);
  }
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TooManyAssets));
}

TEST(BundleV1Manifest, RejectsTooManyRevocations) {
  ManifestSpec spec;
  spec.revoked.clear();
  for (size_t i = 0; i < travelcore::BUNDLE_REVOCATION_LIMIT + 1; ++i) {
    travelcore::Revocation revocation;
    revocation.id = bundle_test::idFromIndex(i + 2000);
    revocation.rev = 1;
    spec.revoked.push_back(revocation);
  }
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(bundle_test::build(spec)), Status::TooManyRevocations));
}

TEST(BundleV1Manifest, RejectsManifestAboveLimit) {
  ManifestSpec spec;
  spec.items.clear();
  for (size_t i = 0; i < travelcore::BUNDLE_ITEM_LIMIT; ++i) {
    std::vector<cbor_test::Pair> item = bundle_test::baselineItem();
    ASSERT_TRUE(bundle_test::setValue(item, "label", cbor_test::text(std::string(256, 'a'))));
    spec.items.push_back(std::move(item));
  }
  for (size_t i = 0; i < travelcore::BUNDLE_ASSET_LIMIT; ++i) {
    AssetSpec asset;
    asset.id = bundle_test::idFromIndex(i + 3000);
    asset.owner = bundle_test::ITEM_ID;
    asset.role = "details";
    spec.assets.push_back(asset);
  }
  const Built built = bundle_test::build(spec);
  EXPECT_GT(built.manifest.size(), travelcore::BUNDLE_MANIFEST_LIMIT);
  EXPECT_TRUE(bundle_test::statusIs(bundle_test::parseBuilt(built), Status::BadManifestLength));
}
