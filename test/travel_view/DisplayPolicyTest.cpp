#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "BundleV1.h"
#include "DisplayPolicy.h"

namespace {

using travelcore::Asset;
using travelcore::AssetRole;
using travelcore::Authority;
using travelcore::BundleId;
using travelcore::Item;
using travelcore::ItemKind;
using travelcore::ItemStatus;
using travelcore::Manifest;

constexpr std::array<uint8_t, 32> KEY = {
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
};

std::vector<uint8_t> readFixture(const char* name) {
  std::ifstream file(std::string(TRAVEL_VIEW_DATA_DIR) + "/" + name, std::ios::binary);
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
}

bool parseFixture(const std::vector<uint8_t>& bytes, Manifest& manifest) {
  return travelcore::parseBundle({bytes.data(), bytes.size()}, {KEY.data(), KEY.size()}, manifest) ==
         travelcore::Status::Ok;
}

const Asset* findRole(const Manifest& manifest, const AssetRole role) {
  for (const Asset& asset : manifest.assets) {
    if (asset.role == role) return &asset;
  }
  return nullptr;
}

Item eligibleItem() {
  Item item;
  item.kind = ItemKind::Synthetic;
  item.status = ItemStatus::Available;
  item.authority = Authority::ConditionalStatic;
  item.reviewed = true;
  return item;
}

}  // namespace

TEST(DisplayPolicy, AllowsSelfContainedFixtureText) {
  EXPECT_TRUE(travelcore::textAllowedForReader("SYNTHETIC TEST ITEM \xe2\x80\x94 NOT A TICKET"));
  EXPECT_TRUE(travelcore::textAllowedForReader("Checked 12:40"));
  EXPECT_TRUE(travelcore::textAllowedForReader("Platform 3, Coach 7"));
  EXPECT_TRUE(travelcore::textAllowedForReader("Apply within the printed validity"));
  EXPECT_TRUE(travelcore::textAllowedForReader("mapping"));
  EXPECT_TRUE(travelcore::textAllowedForReader(""));
}

TEST(DisplayPolicy, RejectsActionPromptsCaseInsensitively) {
  const char* blocked[] = {
      "Official app required", "Open the app",
      "Phone required",        "Missing original",
      "Use your phone",        "See the official application",
      "Download the app",      "Install the mobile app",
      "SMARTPHONE only",       "original",
  };
  for (const char* text : blocked) {
    EXPECT_FALSE(travelcore::textAllowedForReader(text)) << text;
  }
}

TEST(DisplayPolicy, FixturePassesReaderPolicy) {
  const auto g1Bytes = readFixture("synthetic-g1.x4ct");
  const auto g2Bytes = readFixture("synthetic-g2.x4ct");
  ASSERT_FALSE(g1Bytes.empty());
  ASSERT_FALSE(g2Bytes.empty());

  for (const auto* bytes : {&g1Bytes, &g2Bytes}) {
    Manifest manifest;
    ASSERT_TRUE(parseFixture(*bytes, manifest));
    ASSERT_EQ(manifest.items.size(), 1U);
    const Item& item = manifest.items[0];
    EXPECT_TRUE(travelcore::itemEligibleForReader(item));
    EXPECT_TRUE(travelcore::symbolEligibleForReader(item));
    EXPECT_TRUE(travelcore::textAllowedForReader(item.label));

    const Asset* details = findRole(manifest, AssetRole::Details);
    ASSERT_NE(details, nullptr);
    EXPECT_TRUE(travelcore::textAllowedForReader(
        std::string_view(reinterpret_cast<const char*>(details->data.data), details->data.size)));

    const Asset* frame = findRole(manifest, AssetRole::Symbol);
    ASSERT_NE(frame, nullptr);
    EXPECT_TRUE(frame->hasDimensions);
    EXPECT_EQ(frame->width, 480U);
    EXPECT_EQ(frame->height, 800U);
    EXPECT_EQ(travelcore::integerScaleForFrame(frame->width, frame->height, 480, 800), 1);
  }
}

TEST(DisplayPolicy, OmitsUnsupportedItems) {
  for (const ItemKind kind : {ItemKind::AppOnly, ItemKind::Rotating, ItemKind::Payer, ItemKind::InterrailMobile,
                              ItemKind::Bc100Bound, ItemKind::PersonalId}) {
    Item item = eligibleItem();
    item.kind = kind;
    EXPECT_FALSE(travelcore::itemEligibleForReader(item));
    EXPECT_FALSE(travelcore::symbolEligibleForReader(item));
  }

  Item item = eligibleItem();
  item.status = ItemStatus::Withdrawn;
  EXPECT_FALSE(travelcore::itemEligibleForReader(item));
  item.status = ItemStatus::Unverified;
  EXPECT_FALSE(travelcore::itemEligibleForReader(item));
  item.status = ItemStatus::Available;
  EXPECT_TRUE(travelcore::itemEligibleForReader(item));

  item.reviewed = false;
  EXPECT_TRUE(travelcore::itemEligibleForReader(item));
  EXPECT_FALSE(travelcore::symbolEligibleForReader(item));
  item.reviewed = true;
  item.authority = Authority::Details;
  EXPECT_FALSE(travelcore::symbolEligibleForReader(item));
  item.authority = Authority::Pilot;
  EXPECT_FALSE(travelcore::symbolEligibleForReader(item));
  item.authority = Authority::ConditionalStatic;
  item.kind = ItemKind::Voucher;
  const travelcore::ReaderTimePolicy trusted{true, 1766000000};
  EXPECT_TRUE(travelcore::symbolEligibleForReader(item, trusted));
  item.kind = ItemKind::Itinerary;
  EXPECT_FALSE(travelcore::symbolEligibleForReader(item, trusted));
}

TEST(DisplayPolicy, TimePolicyFailsClosedWithoutTrustedClockExceptSyntheticFixture) {
  Item synthetic = eligibleItem();
  synthetic.sensitivity = travelcore::Sensitivity::Public;
  EXPECT_FALSE(travelcore::itemRequiresTrustedTime(synthetic));
  EXPECT_TRUE(travelcore::itemEligibleForReader(synthetic, {}));
  EXPECT_TRUE(travelcore::symbolEligibleForReader(synthetic, {}));

  // A synthetic item that is not the explicit public fixture is not exempt.
  Item syntheticPersonal = eligibleItem();
  syntheticPersonal.sensitivity = travelcore::Sensitivity::Personal;
  EXPECT_TRUE(travelcore::itemRequiresTrustedTime(syntheticPersonal));
  EXPECT_FALSE(travelcore::itemEligibleForReader(syntheticPersonal, {}));

  // Validity-sensitive symbols are hidden while the clock is unknown.
  Item voucher = eligibleItem();
  voucher.kind = ItemKind::Voucher;
  voucher.sensitivity = travelcore::Sensitivity::Personal;
  EXPECT_TRUE(travelcore::itemRequiresTrustedTime(voucher));
  EXPECT_FALSE(travelcore::itemEligibleForReader(voucher, {}));
  EXPECT_FALSE(travelcore::symbolEligibleForReader(voucher, {}));

  const travelcore::ReaderTimePolicy trusted{true, 2000};
  EXPECT_TRUE(travelcore::itemEligibleForReader(voucher, trusted));
  EXPECT_TRUE(travelcore::symbolEligibleForReader(voucher, trusted));

  voucher.hasStart = true;
  voucher.start = 2100;
  EXPECT_FALSE(travelcore::itemEligibleForReader(voucher, trusted));
  voucher.start = 1900;
  voucher.hasEnd = true;
  voucher.end = 1950;
  EXPECT_FALSE(travelcore::itemEligibleForReader(voucher, trusted));
  voucher.end = 2000;
  EXPECT_TRUE(travelcore::itemEligibleForReader(voucher, trusted));
  voucher.hasRefreshBy = true;
  voucher.refreshBy = 1999;
  EXPECT_FALSE(travelcore::itemEligibleForReader(voucher, trusted));
  voucher.refreshBy = 2000;
  EXPECT_TRUE(travelcore::itemEligibleForReader(voucher, trusted));

  // Self-contained local itinerary details without times are not time-gated;
  // adding an explicit validity time makes them require trusted time.
  Item itinerary = eligibleItem();
  itinerary.kind = ItemKind::Itinerary;
  itinerary.authority = Authority::Details;
  itinerary.reviewed = false;
  itinerary.sensitivity = travelcore::Sensitivity::Personal;
  EXPECT_FALSE(travelcore::itemRequiresTrustedTime(itinerary));
  EXPECT_TRUE(travelcore::itemEligibleForReader(itinerary, {}));
  EXPECT_FALSE(travelcore::symbolEligibleForReader(itinerary, trusted));
  itinerary.hasEnd = true;
  itinerary.end = 2000;
  EXPECT_TRUE(travelcore::itemRequiresTrustedTime(itinerary));
  EXPECT_FALSE(travelcore::itemEligibleForReader(itinerary, {}));
  EXPECT_TRUE(travelcore::itemEligibleForReader(itinerary, trusted));
}

TEST(DisplayPolicy, IntegerScaleForFrame) {
  EXPECT_EQ(travelcore::integerScaleForFrame(480, 800, 480, 800), 1);
  EXPECT_EQ(travelcore::integerScaleForFrame(480, 800, 960, 1600), 2);
  EXPECT_EQ(travelcore::integerScaleForFrame(480, 800, 481, 800), 1);
  EXPECT_EQ(travelcore::integerScaleForFrame(800, 480, 800, 480), 1);
  EXPECT_EQ(travelcore::integerScaleForFrame(800, 480, 480, 800), 0);
  EXPECT_EQ(travelcore::integerScaleForFrame(0, 800, 480, 800), 0);
  EXPECT_EQ(travelcore::integerScaleForFrame(480, 800, 0, 800), 0);
}
