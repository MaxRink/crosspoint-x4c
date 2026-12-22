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
  EXPECT_TRUE(travelcore::symbolEligibleForReader(item));
  item.kind = ItemKind::Itinerary;
  EXPECT_FALSE(travelcore::symbolEligibleForReader(item));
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
