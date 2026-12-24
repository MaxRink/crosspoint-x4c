#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "BundleV1.h"

namespace travelcore {

// Small storage abstraction shared by the SD adapter and the host fault tests.
// Streams are chunked by the store so the envelope never has to be contiguous.
class StoreFile {
 public:
  virtual ~StoreFile() = default;
  virtual uint64_t size() = 0;
  // Returns bytes read (>0), 0 at EOF, or -1 on I/O error.
  virtual int read(uint8_t* buffer, size_t length) = 0;
  virtual bool write(const uint8_t* data, size_t length) = 0;
  virtual bool seek(uint64_t offset) = 0;
  virtual bool flush() = 0;
  virtual bool close() = 0;
};

class StoreFs {
 public:
  virtual ~StoreFs() = default;
  virtual bool exists(const std::string& path) = 0;
  virtual bool makeDirs(const std::string& path) = 0;
  virtual bool remove(const std::string& path) = 0;
  virtual bool removeTree(const std::string& path) = 0;
  // Replaces `path` with the fully synced `tmpPath` (same-directory rename).
  virtual bool replaceFile(const std::string& tmpPath, const std::string& path) = 0;
  // Returns entry basenames, or an empty vector when the directory is absent.
  virtual std::vector<std::string> listDir(const std::string& path) = 0;
  virtual std::unique_ptr<StoreFile> openRead(const std::string& path) = 0;
  virtual std::unique_ptr<StoreFile> openWrite(const std::string& path) = 0;
};

enum class StoreError : uint8_t {
  Ok = 0,
  InvalidArgument,
  IoError,
  // Protected state exists but is unreadable or malformed. Fail closed.
  StateInvalid,
  // A valid envelope whose generation is not above the stored floor.
  GenerationNotAdvanced,
  // An item id matches a stored revocation tombstone.
  RevokedItem,
  // The envelope or one of its assets failed format/authentication/hash checks.
  // PublishInfo::bundleStatus carries the detailed decoder status.
  BundleInvalid,
  NoActive,
};

const char* storeErrorName(StoreError error);

// SD layout from spec/bundle-v1.md section 8, plus persistent tombstones:
//   /travel-data/a|b/manifest.cbor
//   /travel-data/a|b/assets/<sha256-hex>
//   /travel-data/a|b/commit.cbor
//   /state/floor                 (8-byte big-endian generation floor)
//   /state/revoked               (revocation tombstones kept outside the slots)
// Staging imports are read from /travel/import/*.x4ct.
inline constexpr char TRAVEL_DATA_ROOT[] = "/travel-data";
inline constexpr char TRAVEL_STATE_ROOT[] = "/state";
inline constexpr char TRAVEL_STAGING_DIR[] = "/travel/import";

struct EnvelopeFile {
  Manifest manifest;
  std::vector<uint64_t> assetOffsets;
  std::string path;
};

struct PublishInfo {
  uint64_t generation = 0;
  char slot = 0;
  Status bundleStatus = Status::Ok;
};

struct ImportInfo {
  int imported = 0;
  int rejected = 0;
  int stale = 0;
  StoreError lastError = StoreError::Ok;
  Status lastBundleStatus = Status::Ok;
};

struct ActiveBundle {
  Manifest manifest;
  char slot = 0;
  uint64_t generation = 0;
};

// Persistent two-slot travel bundle store. Validation, import and loading are
// streaming; only the manifest (<=16 KiB) and one 1 KiB chunk are resident.
class TravelStore {
 public:
  explicit TravelStore(StoreFs& fs) : fs_(fs) {}

  // Validates one standalone .x4ct envelope without touching the store.
  StoreError verifyEnvelopeFile(const std::string& path, ByteRange key, EnvelopeFile& out,
                                Status* bundleStatus = nullptr);
  // Reads asset `assetIndex` (in manifest.assets order) from that envelope.
  StoreError readEnvelopeAsset(const EnvelopeFile& envelope, size_t assetIndex, uint8_t* destination,
                               size_t capacity);

  // Verifies a staged envelope and atomically replaces the inactive slot.
  StoreError publishFile(const std::string& path, ByteRange key, PublishInfo* info = nullptr);
  // Imports every *.x4ct in TRAVEL_STAGING_DIR in sorted order. Successfully
  // committed and definitively rejected/stale files are removed from staging;
  // files left on I/O or state errors can be retried.
  StoreError importStaging(ByteRange key, ImportInfo* info = nullptr);

  // Selects the highest valid slot at or above the floor and applies stored
  // plus manifest revocations. Protected state that is present but corrupt
  // fails closed with StateInvalid.
  StoreError loadActive(ByteRange key, ActiveBundle& out);
  StoreError readActiveAsset(const ActiveBundle& active, const Asset& asset, uint8_t* destination,
                             size_t capacity);

 private:
  StoreFs& fs_;
};

}  // namespace travelcore
