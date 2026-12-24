#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "BundleV1TestUtil.h"
#include "BundleV1.h"
#include "CborTestWriter.h"
#include "Sha256.h"
#include "TravelStore.h"

namespace {

using bundle_test::Bytes;
using travelcore::AssetRole;
using travelcore::BundleDigest;
using travelcore::Manifest;
using travelcore::Status;
using travelcore::StoreError;

constexpr std::array<uint8_t, 32> KEY = bundle_test::KEY;

class MemoryStoreFs;

class MemoryStoreFile final : public travelcore::StoreFile {
 public:
  MemoryStoreFile(MemoryStoreFs& fs, std::string path, bool writable, size_t position)
      : fs_(fs), path_(std::move(path)), writable_(writable), position_(position) {}

  uint64_t size() override;
  int read(uint8_t* buffer, size_t length) override;
  bool write(const uint8_t* data, size_t length) override;
  bool seek(uint64_t offset) override;
  bool flush() override { return true; }
  bool close() override { return true; }

 private:
  void writeRaw(const uint8_t* data, size_t length);

  MemoryStoreFs& fs_;
  std::string path_;
  bool writable_;
  size_t position_;
};

class MemoryStoreFs final : public travelcore::StoreFs {
 public:
  std::map<std::string, Bytes> files;
  std::set<std::string> dirs;
  std::string faultWritePathContains;
  size_t writeBudget = SIZE_MAX;
  size_t replaceBudget = SIZE_MAX;
  bool failOpenWrite = false;
  // When set, the first injected write fault freezes all further filesystem
  // mutations, emulating a power cut where the process never runs cleanup.
  bool freezeAfterFault = false;
  bool frozen = false;

  void putFile(const std::string& path, const Bytes& bytes) {
    addParentDirs(path);
    files[path] = bytes;
  }

  Bytes getFile(const std::string& path) const {
    auto it = files.find(path);
    return it == files.end() ? Bytes{} : it->second;
  }

  bool exists(const std::string& path) override {
    if (files.find(path) != files.end()) return true;
    if (dirs.find(path) != dirs.end()) return true;
    const std::string prefix = path == "/" ? "/" : path + "/";
    for (const auto& entry : files) {
      if (entry.first.rfind(prefix, 0) == 0) return true;
    }
    return false;
  }

  bool makeDirs(const std::string& path) override {
    if (frozen) return false;
    addParentDirs(path + "/x");
    dirs.insert(path);
    return true;
  }

  bool remove(const std::string& path) override {
    if (frozen) return false;
    files.erase(path);
    dirs.erase(path);
    return true;
  }

  bool removeTree(const std::string& path) override {
    if (frozen) return false;
    const std::string prefix = path + "/";
    for (auto it = files.begin(); it != files.end();) {
      if (it->first == path || it->first.rfind(prefix, 0) == 0) {
        it = files.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = dirs.begin(); it != dirs.end();) {
      if (*it == path || it->rfind(prefix, 0) == 0) {
        it = dirs.erase(it);
      } else {
        ++it;
      }
    }
    return true;
  }

  bool replaceFile(const std::string& tmpPath, const std::string& path) override {
    if (frozen) return false;
    if (replaceBudget == 0) {
      if (freezeAfterFault) frozen = true;
      return false;
    }
    if (replaceBudget != SIZE_MAX) --replaceBudget;
    auto it = files.find(tmpPath);
    if (it == files.end()) return false;
    bytesAt(path) = std::move(it->second);
    files.erase(it);
    return true;
  }

  std::vector<std::string> listDir(const std::string& path) override {
    std::vector<std::string> out;
    const std::string prefix = path + "/";
    for (const auto& entry : files) {
      if (entry.first.rfind(prefix, 0) != 0) continue;
      const std::string rest = entry.first.substr(prefix.size());
      if (rest.find('/') != std::string::npos) continue;
      out.push_back(rest);
    }
    return out;
  }

  std::unique_ptr<travelcore::StoreFile> openRead(const std::string& path) override {
    auto it = files.find(path);
    if (it == files.end()) return nullptr;
    return std::make_unique<MemoryStoreFile>(*this, path, false, 0);
  }

  std::unique_ptr<travelcore::StoreFile> openWrite(const std::string& path) override {
    if (frozen || failOpenWrite) return nullptr;
    addParentDirs(path);
    files[path].clear();
    return std::make_unique<MemoryStoreFile>(*this, path, true, 0);
  }

  Bytes& bytesAt(const std::string& path) {
    addParentDirs(path);
    return files[path];
  }

  void addParentDirs(const std::string& path) {
    size_t slash = path.find('/', 1);
    while (slash != std::string::npos) {
      dirs.insert(path.substr(0, slash));
      slash = path.find('/', slash + 1);
    }
  }
};

uint64_t MemoryStoreFile::size() {
  auto it = fs_.files.find(path_);
  return it == fs_.files.end() ? 0 : it->second.size();
}

int MemoryStoreFile::read(uint8_t* buffer, size_t length) {
  auto it = fs_.files.find(path_);
  if (it == fs_.files.end()) return -1;
  const Bytes& bytes = it->second;
  if (position_ >= bytes.size()) return 0;
  const size_t take = std::min(length, bytes.size() - position_);
  std::memcpy(buffer, bytes.data() + position_, take);
  position_ += take;
  return static_cast<int>(take);
}

void MemoryStoreFile::writeRaw(const uint8_t* data, size_t length) {
  Bytes& bytes = fs_.bytesAt(path_);
  if (position_ + length > bytes.size()) bytes.resize(position_ + length, 0);
  std::memcpy(bytes.data() + position_, data, length);
  position_ += length;
}

bool MemoryStoreFile::write(const uint8_t* data, size_t length) {
  if (!writable_) return false;
  if (fs_.frozen) return false;
  if (!fs_.faultWritePathContains.empty() && path_.find(fs_.faultWritePathContains) != std::string::npos) {
    if (fs_.writeBudget == 0) {
      if (fs_.freezeAfterFault) fs_.frozen = true;
      return false;
    }
    if (length > fs_.writeBudget) {
      if (fs_.writeBudget > 0) {
        writeRaw(data, fs_.writeBudget);
        fs_.writeBudget = 0;
      }
      if (fs_.freezeAfterFault) fs_.frozen = true;
      return false;
    }
    fs_.writeBudget -= length;
  }
  writeRaw(data, length);
  return true;
}

bool MemoryStoreFile::seek(uint64_t offset) {
  auto it = fs_.files.find(path_);
  const uint64_t fileSize = it == fs_.files.end() ? 0 : it->second.size();
  if (offset > fileSize) return false;
  position_ = static_cast<size_t>(offset);
  return true;
}

struct StoreFixture {
  MemoryStoreFs fs;
  travelcore::TravelStore store{fs};
  Bytes g1 = bundle_test::readFixture("synthetic-g1.x4ct");
  Bytes g2 = bundle_test::readFixture("synthetic-g2.x4ct");
  travelcore::ByteRange key{KEY.data(), KEY.size()};

  void stage(const std::string& path, const Bytes& bundle) { fs.putFile(path, bundle); }

  StoreError publish(const std::string& path, travelcore::PublishInfo* info = nullptr) {
    return store.publishFile(path, key, info);
  }
};

Bytes makeBundle(const bundle_test::ManifestSpec& spec) {
  const bundle_test::Built built = bundle_test::build(spec);
  return bundle_test::makeEnvelope(built.manifest, built.blob, KEY);
}

Bytes bundleWithRevocation(const uint64_t generation, const std::array<uint8_t, 16>& revokedId,
                           const uint64_t revokedRev) {
  bundle_test::ManifestSpec spec;
  spec.generation = generation;
  spec.items.clear();
  spec.assets.clear();
  spec.revoked = {{revokedId, revokedRev}};
  return makeBundle(spec);
}

}  // namespace

TEST(TravelStore, FreshStoreHasNoActiveAndPublishesTwoSlots) {
  StoreFixture fixture;
  travelcore::ActiveBundle active;
  EXPECT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::NoActive);

  fixture.stage("/travel/import/g1.x4ct", fixture.g1);
  travelcore::PublishInfo info;
  ASSERT_EQ(fixture.publish("/travel/import/g1.x4ct", &info), StoreError::Ok);
  EXPECT_EQ(info.generation, 1U);
  EXPECT_EQ(info.slot, 'a');
  EXPECT_EQ(info.bundleStatus, Status::Ok);
  EXPECT_TRUE(fixture.fs.exists("/travel-data/a/manifest.cbor"));
  EXPECT_TRUE(fixture.fs.exists("/travel-data/a/commit.cbor"));
  EXPECT_TRUE(fixture.fs.exists("/state/floor"));
  EXPECT_TRUE(fixture.fs.exists("/state/revoked"));

  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);
  EXPECT_EQ(active.slot, 'a');
  ASSERT_EQ(active.manifest.items.size(), 1U);
  EXPECT_EQ(active.manifest.items[0].label, "SYNTHETIC test card");
  ASSERT_EQ(active.manifest.assets.size(), 2U);

  const travelcore::Asset& frame = active.manifest.assets[1];
  ASSERT_EQ(frame.role, AssetRole::Symbol);
  std::vector<uint8_t> frameBytes(frame.declaredSize);
  ASSERT_EQ(fixture.store.readActiveAsset(active, frame, frameBytes.data(), frameBytes.size()), StoreError::Ok);
  const travelcore::Sha256Digest digest = travelcore::sha256({frameBytes.data(), frameBytes.size()});
  EXPECT_TRUE(std::equal(digest.begin(), digest.end(), frame.sha256.begin()));

  fixture.stage("/travel/import/g2.x4ct", fixture.g2);
  ASSERT_EQ(fixture.publish("/travel/import/g2.x4ct", &info), StoreError::Ok);
  EXPECT_EQ(info.generation, 2U);
  EXPECT_EQ(info.slot, 'b');
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  EXPECT_EQ(active.slot, 'b');
  ASSERT_EQ(active.manifest.items.size(), 1U);
  EXPECT_EQ(active.manifest.items[0].rev, 2U);
}

TEST(TravelStore, ReadsEnvelopeAndAssetsWithoutContiguousBuffer) {
  StoreFixture fixture;
  fixture.stage("/fixture.x4ct", fixture.g1);
  travelcore::EnvelopeFile envelope;
  Status status = Status::InvalidValue;
  ASSERT_EQ(fixture.store.verifyEnvelopeFile("/fixture.x4ct", fixture.key, envelope, &status), StoreError::Ok);
  EXPECT_EQ(status, Status::Ok);
  ASSERT_EQ(envelope.manifest.items.size(), 1U);
  ASSERT_EQ(envelope.manifest.assets.size(), 2U);
  EXPECT_EQ(envelope.manifest.assets[0].declaredSize, bundle_test::SYNTHETIC_TEXT.size());

  std::vector<uint8_t> frame(envelope.manifest.assets[1].declaredSize);
  ASSERT_EQ(fixture.store.readEnvelopeAsset(envelope, 1, frame.data(), frame.size()), StoreError::Ok);
  const travelcore::Sha256Digest digest = travelcore::sha256({frame.data(), frame.size()});
  EXPECT_TRUE(
      std::equal(digest.begin(), digest.end(), envelope.manifest.assets[1].sha256.begin()));

  Bytes corrupt = fixture.g1;
  corrupt.back() ^= 0xffU;
  fixture.stage("/corrupt.x4ct", corrupt);
  EXPECT_EQ(fixture.store.verifyEnvelopeFile("/corrupt.x4ct", fixture.key, envelope, &status),
            StoreError::BundleInvalid);
  EXPECT_EQ(status, Status::AuthenticationFailed);
}

TEST(TravelStore, RejectsStaleGenerationAndFloorBlocksRollback) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);
  fixture.stage("/g2.x4ct", fixture.g2);
  ASSERT_EQ(fixture.publish("/g2.x4ct"), StoreError::Ok);

  travelcore::PublishInfo info;
  fixture.stage("/g1-again.x4ct", fixture.g1);
  EXPECT_EQ(fixture.publish("/g1-again.x4ct", &info), StoreError::GenerationNotAdvanced);

  // An authenticated older-generation slot is rejected by the floor.
  travelcore::ActiveBundle active;
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  fixture.fs.removeTree("/travel-data/b");
  EXPECT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::NoActive);
}

TEST(TravelStore, RevocationTombstoneSuppressesReplayedHigherRevisionSlot) {
  StoreFixture fixture;
  // Generation 1 has the item; generation 2 revokes it and has no items.
  bundle_test::ManifestSpec one;
  one.generation = 1;
  const Bytes g1 = makeBundle(one);
  const Bytes g2 = bundleWithRevocation(2, bundle_test::ITEM_ID, 1);
  fixture.stage("/g1.x4ct", g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);
  fixture.stage("/g2.x4ct", g2);
  ASSERT_EQ(fixture.publish("/g2.x4ct"), StoreError::Ok);

  travelcore::ActiveBundle active;
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  EXPECT_TRUE(active.manifest.items.empty());

  // Re-publishing the revoked id in a newer generation is rejected by the
  // persisted tombstone even though its item revision is higher.
  bundle_test::ManifestSpec resurrectSpec;
  resurrectSpec.generation = 3;
  bundle_test::setValue(resurrectSpec.items[0], "rev", cbor_test::uint(99));
  resurrectSpec.revoked.clear();
  const Bytes resurrect = makeBundle(resurrectSpec);
  fixture.stage("/resurrect.x4ct", resurrect);
  EXPECT_EQ(fixture.publish("/resurrect.x4ct"), StoreError::RevokedItem);
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);

  // Build a valid slot in an isolated store where the same id is reissued at a
  // higher item revision in a higher generation, then replay that slot into the
  // real store while keeping its floor/tombstones. The tombstone must hide it.
  StoreFixture isolated;
  bundle_test::ManifestSpec three;
  three.generation = 3;
  bundle_test::setValue(three.items[0], "rev", cbor_test::uint(99));
  three.revoked.clear();
  const Bytes g3 = makeBundle(three);
  isolated.stage("/g3.x4ct", g3);
  ASSERT_EQ(isolated.publish("/g3.x4ct"), StoreError::Ok);

  for (const auto& entry : isolated.fs.files) {
    if (entry.first.rfind("/travel-data/a/", 0) == 0) {
      fixture.fs.putFile("/travel-data/b/" + entry.first.substr(std::string("/travel-data/a/").size()), entry.second);
    }
  }
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 3U);
  EXPECT_TRUE(active.manifest.items.empty());
  EXPECT_TRUE(active.manifest.assets.empty());
}

TEST(TravelStore, CorruptSlotAssetManifestCommitAndStateFailClosed) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);
  travelcore::ActiveBundle active;

  // Corrupt asset: expected digest mismatch fails the slot.
  MemoryStoreFs fs = fixture.fs;
  travelcore::TravelStore store(fs);
  std::string assetPath;
  for (const auto& entry : fs.files) {
    if (entry.first.rfind("/travel-data/a/assets/", 0) == 0 && entry.second.size() == travelcore::BUNDLE_FRAME_BYTES) {
      assetPath = entry.first;
    }
  }
  ASSERT_FALSE(assetPath.empty());
  fs.files[assetPath][10] ^= 0x55U;
  EXPECT_NE(store.loadActive(fixture.key, active), StoreError::Ok);

  // Corrupt manifest bytes.
  fs = fixture.fs;
  fs.files["/travel-data/a/manifest.cbor"][0] ^= 0x01U;
  EXPECT_NE(store.loadActive(fixture.key, active), StoreError::Ok);

  // Corrupt commit CBOR.
  fs = fixture.fs;
  fs.files["/travel-data/a/commit.cbor"][0] = 0xffU;
  EXPECT_NE(store.loadActive(fixture.key, active), StoreError::Ok);

  // Wrong envelope tag in an otherwise intact slot. Layout:
  // map head(1), "v"(2), int(1), key head(1) + "auth_tag"(8), bytes head(2),
  // then 32 tag bytes starting at offset 15.
  fs = fixture.fs;
  Bytes& commit = fs.files["/travel-data/a/commit.cbor"];
  ASSERT_GT(commit.size(), 15U + 31U);
  ASSERT_EQ(commit[13], 0x58U);
  ASSERT_EQ(commit[14], 0x20U);
  commit[15] ^= 0x01U;
  {
    travelcore::TravelStore badStore(fs);
    EXPECT_EQ(badStore.loadActive(fixture.key, active), StoreError::NoActive);
  }

  // Missing asset file.
  fs = fixture.fs;
  fs.files.erase(assetPath);
  EXPECT_NE(store.loadActive(fixture.key, active), StoreError::Ok);

  // Corrupt floor or tombstone state fails closed.
  fs = fixture.fs;
  fs.files["/state/floor"] = Bytes{0x00};
  {
    travelcore::TravelStore badStore(fs);
    EXPECT_EQ(badStore.loadActive(fixture.key, active), StoreError::StateInvalid);
  }

  fs = fixture.fs;
  fs.files["/state/revoked"][0] ^= 0x01U;
  {
    travelcore::TravelStore badStore(fs);
    EXPECT_EQ(badStore.loadActive(fixture.key, active), StoreError::StateInvalid);
  }

  // Slots without protected state must hide protected content.
  fs = fixture.fs;
  fs.files.erase("/state/floor");
  {
    travelcore::TravelStore badStore(fs);
    EXPECT_EQ(badStore.loadActive(fixture.key, active), StoreError::StateInvalid);
  }

  // A floor without its tombstone file is missing protected state too; it must
  // fail closed instead of silently dropping revocations.
  fs = fixture.fs;
  fs.files.erase("/state/revoked");
  {
    travelcore::TravelStore badStore(fs);
    EXPECT_EQ(badStore.loadActive(fixture.key, active), StoreError::StateInvalid);
    fs.putFile("/g2.x4ct", fixture.g2);
    EXPECT_EQ(badStore.publishFile("/g2.x4ct", fixture.key), StoreError::StateInvalid);
  }

  // Fresh store with no state/slots is simply empty.
  MemoryStoreFs fresh;
  travelcore::TravelStore freshStore(fresh);
  EXPECT_EQ(freshStore.loadActive(fixture.key, active), StoreError::NoActive);
}

TEST(TravelStore, ImportStagingCommitsValidAndCleansRejectedOrStale) {
  StoreFixture fixture;
  fixture.stage("/travel/import/one.x4ct", fixture.g1);
  travelcore::ImportInfo info;
  ASSERT_EQ(fixture.store.importStaging(fixture.key, &info), StoreError::Ok);
  EXPECT_EQ(info.imported, 1);
  EXPECT_EQ(info.rejected, 0);
  EXPECT_FALSE(fixture.fs.exists("/travel/import/one.x4ct"));
  travelcore::ActiveBundle active;
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);

  Bytes corrupt = fixture.g1;
  corrupt.back() ^= 0xffU;
  fixture.stage("/travel/import/bad.x4ct", corrupt);
  ASSERT_EQ(fixture.store.importStaging(fixture.key, &info), StoreError::Ok);
  EXPECT_EQ(info.imported, 0);
  EXPECT_EQ(info.rejected, 1);
  EXPECT_EQ(info.lastError, StoreError::BundleInvalid);
  EXPECT_EQ(info.lastBundleStatus, Status::AuthenticationFailed);
  EXPECT_FALSE(fixture.fs.exists("/travel/import/bad.x4ct"));
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);

  fixture.stage("/travel/import/two.x4ct", fixture.g2);
  ASSERT_EQ(fixture.store.importStaging(fixture.key, &info), StoreError::Ok);
  EXPECT_EQ(info.imported, 1);
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);

  fixture.stage("/travel/import/old.x4ct", fixture.g1);
  ASSERT_EQ(fixture.store.importStaging(fixture.key, &info), StoreError::Ok);
  EXPECT_EQ(info.stale, 1);
  EXPECT_EQ(info.lastError, StoreError::GenerationNotAdvanced);
  EXPECT_FALSE(fixture.fs.exists("/travel/import/old.x4ct"));
}

TEST(TravelStore, PowerLossMidStageAndMidCommitKeepsActiveSlot) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);

  const std::string assetSubstring = "/travel-data/b/assets/";
  const struct {
    const char* pathContains;
    size_t budget;
  } cases[] = {
      {assetSubstring.c_str(), 100},
      {"/travel-data/b/assets/", 0},
      {"/travel-data/b/manifest.cbor", 5},
      {"/travel-data/b/commit.cbor.tmp", 5},
      {"/state/revoked.tmp", 5},
      {"/state/floor.tmp", 4},
  };
  for (const auto& testCase : cases) {
    MemoryStoreFs fs = fixture.fs;
    travelcore::TravelStore store(fs);
    fs.faultWritePathContains = testCase.pathContains;
    fs.writeBudget = testCase.budget;
    fs.replaceBudget = SIZE_MAX;
    fs.putFile("/g2.x4ct", fixture.g2);
    const StoreError error = store.publishFile("/g2.x4ct", fixture.key);
    EXPECT_NE(error, StoreError::Ok) << testCase.pathContains;
    fs.faultWritePathContains.clear();
    fs.writeBudget = SIZE_MAX;

    travelcore::ActiveBundle active;
    const StoreError loadError = store.loadActive(fixture.key, active);
    // Stage/manifest/commit failures leave generation 1 intact. State write
    // failures happen after a verified commit, so the new slot is selected and
    // protected state is healed on load.
    if (std::string(testCase.pathContains).find("/travel-data/b/") == 0) {
      ASSERT_EQ(loadError, StoreError::Ok) << testCase.pathContains;
      EXPECT_EQ(active.generation, 1U) << testCase.pathContains;
    } else {
      ASSERT_EQ(loadError, StoreError::Ok) << testCase.pathContains;
      EXPECT_EQ(active.generation, 2U) << testCase.pathContains;
    }
  }
}

TEST(TravelStore, FailedCommitReplaceLeavesActiveSlotAndCleansInactive) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);

  MemoryStoreFs fs = fixture.fs;
  travelcore::TravelStore store(fs);
  fs.replaceBudget = 0;  // commit.cbor.tmp cannot replace commit.cbor
  fs.putFile("/g2.x4ct", fixture.g2);
  EXPECT_EQ(store.publishFile("/g2.x4ct", fixture.key), StoreError::IoError);
  EXPECT_FALSE(fs.exists("/travel-data/b/commit.cbor"));
  EXPECT_FALSE(fs.exists("/travel-data/b/commit.cbor.tmp"));
  EXPECT_FALSE(fs.exists("/travel-data/b/manifest.cbor"));

  travelcore::ActiveBundle active;
  ASSERT_EQ(store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);
  EXPECT_EQ(active.slot, 'a');

  // A later publish succeeds and switches to slot b.
  fs.replaceBudget = SIZE_MAX;
  fs.putFile("/g2.x4ct", fixture.g2);
  ASSERT_EQ(store.publishFile("/g2.x4ct", fixture.key), StoreError::Ok);
  ASSERT_EQ(store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  EXPECT_EQ(active.slot, 'b');
}

TEST(TravelStore, StateFailureAfterCommitHealsOnLoad) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);

  // Allow the commit replace, fail the tombstone replace.
  MemoryStoreFs fs = fixture.fs;
  travelcore::TravelStore store(fs);
  fs.replaceBudget = 1;
  fs.putFile("/g2.x4ct", fixture.g2);
  EXPECT_EQ(store.publishFile("/g2.x4ct", fixture.key), StoreError::IoError);
  fs.replaceBudget = SIZE_MAX;

  travelcore::ActiveBundle active;
  ASSERT_EQ(store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  EXPECT_EQ(active.slot, 'b');

  // Healed floor now blocks generation 1.
  fs.removeTree("/travel-data/b");
  EXPECT_EQ(store.loadActive(fixture.key, active), StoreError::NoActive);
}

TEST(TravelStore, RejectsUnauthenticatedMalformedManifestBeforeParsing) {
  StoreFixture fixture;
  const Bytes malformed = {0xff};
  const Bytes wrongTag = bundle_test::makeEnvelope(malformed, Bytes{}, KEY, false);
  fixture.stage("/wrong-tag.x4ct", wrongTag);
  travelcore::EnvelopeFile envelope;
  Status status = Status::Ok;
  EXPECT_EQ(fixture.store.verifyEnvelopeFile("/wrong-tag.x4ct", fixture.key, envelope, &status),
            StoreError::BundleInvalid);
  EXPECT_EQ(status, Status::AuthenticationFailed);

  // With a valid tag the same malformed manifest reaches the parser and fails
  // on its schema/CBOR error instead, proving auth happens first.
  const Bytes validTag = bundle_test::makeEnvelope(malformed, Bytes{}, KEY, true);
  fixture.stage("/valid-tag.x4ct", validTag);
  status = Status::Ok;
  EXPECT_EQ(fixture.store.verifyEnvelopeFile("/valid-tag.x4ct", fixture.key, envelope, &status),
            StoreError::BundleInvalid);
  EXPECT_NE(status, Status::AuthenticationFailed);
  EXPECT_NE(status, Status::Ok);
}

TEST(TravelStore, FreshImportPowerLossMidAssetLeavesRecoverableState) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  fixture.fs.faultWritePathContains = "/travel-data/a/assets/";
  fixture.fs.writeBudget = 100;
  fixture.fs.freezeAfterFault = true;
  EXPECT_EQ(fixture.publish("/g1.x4ct"), StoreError::IoError);
  // Protected state was initialized before the slot; the partial slot remains
  // because a real power cut never executes cleanup.
  ASSERT_TRUE(fixture.fs.exists("/state/floor"));
  ASSERT_TRUE(fixture.fs.exists("/state/revoked"));
  ASSERT_TRUE(fixture.fs.exists("/travel-data/a"));

  fixture.fs.freezeAfterFault = false;
  fixture.fs.frozen = false;
  fixture.fs.faultWritePathContains.clear();
  fixture.fs.writeBudget = SIZE_MAX;
  travelcore::TravelStore rebooted(fixture.fs);
  travelcore::ActiveBundle active;
  EXPECT_EQ(rebooted.loadActive(fixture.key, active), StoreError::NoActive);
  ASSERT_EQ(rebooted.publishFile("/g1.x4ct", fixture.key), StoreError::Ok);
  ASSERT_EQ(rebooted.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);
}

TEST(TravelStore, FreshImportPowerLossAfterCommitHealsOnLoad) {
  StoreFixture fixture;
  fixture.stage("/g1.x4ct", fixture.g1);
  // Fresh init uses two replaces (revoked, floor), commit uses the third; the
  // post-commit state update then fails and the simulated power cut freezes
  // cleanup so the committed slot survives.
  fixture.fs.replaceBudget = 3;
  fixture.fs.freezeAfterFault = true;
  EXPECT_EQ(fixture.publish("/g1.x4ct"), StoreError::IoError);
  ASSERT_TRUE(fixture.fs.exists("/travel-data/a/commit.cbor"));
  ASSERT_TRUE(fixture.fs.exists("/state/floor"));

  fixture.fs.replaceBudget = SIZE_MAX;
  fixture.fs.freezeAfterFault = false;
  fixture.fs.frozen = false;
  travelcore::TravelStore rebooted(fixture.fs);
  travelcore::ActiveBundle active;
  ASSERT_EQ(rebooted.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);
  EXPECT_EQ(active.slot, 'a');
}

TEST(TravelStore, IncompleteInitialRevokedFileRecoversAsFresh) {
  StoreFixture fixture;
  const Bytes emptyRevoked = {'X', '4', 'C', 'T', 'R', 'E', 'V', '1', 0, 0, 0, 0};
  fixture.fs.putFile("/state/revoked", emptyRevoked);
  travelcore::ActiveBundle active;
  EXPECT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::NoActive);
  fixture.stage("/g1.x4ct", fixture.g1);
  EXPECT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);
  ASSERT_EQ(fixture.store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 1U);
}

TEST(TravelStore, CrashAfterRevokingCommitCannotResurrectItemOnNextPublish) {
  StoreFixture fixture;
  bundle_test::ManifestSpec one;
  one.generation = 1;
  const Bytes g1 = makeBundle(one);
  fixture.stage("/g1.x4ct", g1);
  ASSERT_EQ(fixture.publish("/g1.x4ct"), StoreError::Ok);

  MemoryStoreFs fs = fixture.fs;
  travelcore::TravelStore store(fs);
  const Bytes revoking = bundleWithRevocation(2, bundle_test::ITEM_ID, 1);
  fs.putFile("/g2.x4ct", revoking);
  // Commit slot b, but fail the state update before tombstones/floor persist.
  fs.faultWritePathContains = "/state/revoked.tmp";
  fs.writeBudget = 5;
  EXPECT_EQ(store.publishFile("/g2.x4ct", fixture.key), StoreError::IoError);
  fs.faultWritePathContains.clear();
  fs.writeBudget = SIZE_MAX;

  // A higher-generation bundle reissuing the item must be rejected even before
  // any loadActive() heals the stale state.
  bundle_test::ManifestSpec reissue;
  reissue.generation = 3;
  reissue.revoked.clear();
  const Bytes g3 = makeBundle(reissue);
  fs.putFile("/g3.x4ct", g3);
  EXPECT_EQ(store.publishFile("/g3.x4ct", fixture.key), StoreError::RevokedItem);

  // Loading heals floor and tombstones from both valid slots.
  travelcore::ActiveBundle active;
  ASSERT_EQ(store.loadActive(fixture.key, active), StoreError::Ok);
  EXPECT_EQ(active.generation, 2U);
  EXPECT_TRUE(active.manifest.items.empty());

  bundle_test::ManifestSpec later;
  later.generation = 4;
  later.revoked.clear();
  const Bytes g4 = makeBundle(later);
  fs.putFile("/g4.x4ct", g4);
  EXPECT_EQ(store.publishFile("/g4.x4ct", fixture.key), StoreError::RevokedItem);
}
