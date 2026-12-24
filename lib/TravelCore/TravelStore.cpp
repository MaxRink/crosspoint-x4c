#include "TravelStore.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <utility>

#include "Sha256.h"

namespace travelcore {
namespace {

constexpr size_t STORE_CHUNK = 1024;
constexpr size_t MAX_COMMIT_BYTES = 256;
constexpr size_t MAX_TOMBSTONES = 1024;
constexpr size_t MAX_STAGING_IMPORTS = 8;
constexpr uint8_t AUTH_PREFIX[16] = {'X', '4', 'C', 'T', '1', '-', 'b', 'u', 'n', 'd', 'l', 'e', '-', 'v', '1', 0};
constexpr uint8_t REVOKED_MAGIC[8] = {'X', '4', 'C', 'T', 'R', 'E', 'V', '1'};
constexpr char FLOOR_PATH[] = "/state/floor";
constexpr char REVOKED_PATH[] = "/state/revoked";
constexpr char FLOOR_TMP_PATH[] = "/state/floor.tmp";
constexpr char REVOKED_TMP_PATH[] = "/state/revoked.tmp";

struct InspectedEnvelope {
  Manifest manifest;
  std::vector<uint64_t> assetOffsets;
  std::vector<uint8_t> manifestBytes;
  BundleDigest manifestDigest{};
  BundleDigest authTag{};
};

struct CommitData {
  uint64_t generation = 0;
  BundleDigest manifestDigest{};
  BundleDigest authTag{};
};

struct SlotCandidate {
  bool valid = false;
  Manifest manifest;
  uint64_t generation = 0;
  char slot = 0;
};

struct StoreState {
  uint64_t floor = 0;
  std::vector<Revocation> revoked;
};

enum class StateRead { Ok, Fresh, Corrupt };

uint32_t readBe32(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

uint64_t readBe64(const uint8_t* data) {
  uint64_t value = 0;
  for (size_t i = 0; i < 8; ++i) value = (value << 8) | data[i];
  return value;
}

void writeBe32(uint8_t* out, const uint32_t value) {
  out[0] = static_cast<uint8_t>(value >> 24);
  out[1] = static_cast<uint8_t>(value >> 16);
  out[2] = static_cast<uint8_t>(value >> 8);
  out[3] = static_cast<uint8_t>(value);
}

void writeBe64(uint8_t* out, const uint64_t value) {
  for (size_t i = 0; i < 8; ++i) out[i] = static_cast<uint8_t>(value >> (56 - i * 8));
}

bool constantTimeEqual(const uint8_t* left, const uint8_t* right, const size_t size) {
  uint8_t difference = 0;
  for (size_t i = 0; i < size; ++i) difference = static_cast<uint8_t>(difference | (left[i] ^ right[i]));
  return difference == 0;
}

bool validRange(const ByteRange range) { return range.size == 0 || range.data != nullptr; }

std::string slotRoot(const char slot) { return std::string(TRAVEL_DATA_ROOT) + "/" + slot; }
std::string slotCommitPath(const char slot) { return slotRoot(slot) + "/commit.cbor"; }
std::string slotManifestPath(const char slot) { return slotRoot(slot) + "/manifest.cbor"; }

std::string digestHex(const BundleDigest& digest) {
  static constexpr char HEX[] = "0123456789abcdef";
  std::string out(64, '0');
  for (size_t i = 0; i < digest.size(); ++i) {
    out[i * 2] = HEX[digest[i] >> 4];
    out[i * 2 + 1] = HEX[digest[i] & 0x0f];
  }
  return out;
}

std::string slotAssetPath(const char slot, const BundleDigest& digest) {
  return slotRoot(slot) + "/assets/" + digestHex(digest);
}

bool readExact(StoreFile& file, uint8_t* out, const size_t length) {
  size_t total = 0;
  while (total < length) {
    const int got = file.read(out + total, length - total);
    if (got <= 0) return false;
    total += static_cast<size_t>(got);
  }
  return true;
}

bool writeAll(StoreFile& file, const uint8_t* data, const size_t length) {
  size_t total = 0;
  while (total < length) {
    if (!file.write(data + total, length - total)) return false;
    total += length - total;
  }
  return true;
}

bool readFileBounded(StoreFs& fs, const std::string& path, const size_t maxBytes, std::vector<uint8_t>& out) {
  out.clear();
  if (!fs.exists(path)) return false;
  std::unique_ptr<StoreFile> file = fs.openRead(path);
  if (!file) return false;
  const uint64_t size = file->size();
  if (size > maxBytes) {
    file->close();
    return false;
  }
  out.resize(static_cast<size_t>(size));
  bool ok = true;
  if (size != 0) ok = readExact(*file, out.data(), out.size());
  ok = file->close() && ok;
  if (!ok) out.clear();
  return ok;
}

bool writeNewFile(StoreFs& fs, const std::string& path, const uint8_t* data, const size_t length) {
  std::unique_ptr<StoreFile> file = fs.openWrite(path);
  if (!file) return false;
  bool ok = writeAll(*file, data, length);
  if (ok) ok = file->flush();
  const bool closed = file->close();
  return ok && closed;
}

class Utf8StreamValidator {
 public:
  bool update(const uint8_t* data, const size_t size) {
    if (!valid_) return false;
    for (size_t i = 0; i < size; ++i) {
      const uint8_t value = data[i];
      if (remaining_ == 0) {
        if (value < 0x80U) continue;
        if (value >= 0xc2U && value <= 0xdfU) {
          remaining_ = 1;
          min_ = 0x80;
          max_ = 0xbf;
        } else if (value == 0xe0U) {
          remaining_ = 2;
          min_ = 0xa0;
          max_ = 0xbf;
        } else if ((value >= 0xe1U && value <= 0xecU) || (value >= 0xeeU && value <= 0xefU)) {
          remaining_ = 2;
          min_ = 0x80;
          max_ = 0xbf;
        } else if (value == 0xedU) {
          remaining_ = 2;
          min_ = 0x80;
          max_ = 0x9f;
        } else if (value == 0xf0U) {
          remaining_ = 3;
          min_ = 0x90;
          max_ = 0xbf;
        } else if (value >= 0xf1U && value <= 0xf3U) {
          remaining_ = 3;
          min_ = 0x80;
          max_ = 0xbf;
        } else if (value == 0xf4U) {
          remaining_ = 3;
          min_ = 0x80;
          max_ = 0x8f;
        } else {
          valid_ = false;
          return false;
        }
      } else {
        if (value < min_ || value > max_) {
          valid_ = false;
          return false;
        }
        --remaining_;
        min_ = 0x80;
        max_ = 0xbf;
      }
    }
    return true;
  }

  bool complete() const { return valid_ && remaining_ == 0; }

 private:
  bool valid_ = true;
  uint8_t remaining_ = 0;
  uint8_t min_ = 0x80;
  uint8_t max_ = 0xbf;
};

class AssetStreamValidator {
 public:
  explicit AssetStreamValidator(const Asset& descriptor) : descriptor_(descriptor) {}

  bool update(const uint8_t* data, const size_t size) {
    hasher_.update({data, size});
    if (descriptor_.role == AssetRole::Symbol) {
      if (!nonBlank_) {
        for (size_t i = 0; i < size; ++i) {
          if (data[i] != 0) {
            nonBlank_ = true;
            break;
          }
        }
      }
    } else {
      utf8_.update(data, size);
    }
    return true;
  }

  Status finish() {
    Sha256Digest digest{};
    hasher_.finish(digest);
    if (digest != descriptor_.sha256) return Status::AssetDigestMismatch;
    if (descriptor_.role == AssetRole::Symbol) return nonBlank_ ? Status::Ok : Status::BlankFrame;
    return utf8_.complete() ? Status::Ok : Status::InvalidUtf8;
  }

 private:
  const Asset& descriptor_;
  Sha256 hasher_;
  Utf8StreamValidator utf8_;
  bool nonBlank_ = false;
};

void appendHead(std::vector<uint8_t>& out, const uint8_t major, const uint64_t value) {
  const uint8_t prefix = static_cast<uint8_t>(major << 5);
  if (value < 24) {
    out.push_back(static_cast<uint8_t>(prefix | value));
  } else if (value <= 0xffULL) {
    out.push_back(static_cast<uint8_t>(prefix | 24));
    out.push_back(static_cast<uint8_t>(value));
  } else if (value <= 0xffffULL) {
    out.push_back(static_cast<uint8_t>(prefix | 25));
    out.push_back(static_cast<uint8_t>(value >> 8));
    out.push_back(static_cast<uint8_t>(value));
  } else if (value <= 0xffffffffULL) {
    out.push_back(static_cast<uint8_t>(prefix | 26));
    for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
  } else {
    out.push_back(static_cast<uint8_t>(prefix | 27));
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(value >> shift));
  }
}

void appendText(std::vector<uint8_t>& out, const char* const text) {
  const size_t length = std::strlen(text);
  appendHead(out, 3, length);
  out.insert(out.end(), text, text + length);
}

void appendBytes(std::vector<uint8_t>& out, const uint8_t* const data, const size_t length) {
  appendHead(out, 2, length);
  out.insert(out.end(), data, data + length);
}

std::vector<uint8_t> encodeCommit(const uint64_t generation, const BundleDigest& manifestDigest,
                                  const BundleDigest& authTag) {
  std::vector<uint8_t> out;
  appendHead(out, 5, 4);
  // Canonical key order by encoded bytes: "v" < "auth_tag" < "generation" < "manifest_sha256".
  appendText(out, "v");
  appendHead(out, 0, 1);
  appendText(out, "auth_tag");
  appendBytes(out, authTag.data(), authTag.size());
  appendText(out, "generation");
  appendHead(out, 0, generation);
  appendText(out, "manifest_sha256");
  appendBytes(out, manifestDigest.data(), manifestDigest.size());
  return out;
}

class CborReader {
 public:
  explicit CborReader(const std::vector<uint8_t>& data) : data_(data) {}

  bool readHead(uint8_t& major, uint64_t& value) {
    if (pos_ >= data_.size()) return false;
    const uint8_t initial = data_[pos_++];
    major = static_cast<uint8_t>(initial >> 5);
    const uint8_t info = static_cast<uint8_t>(initial & 0x1fU);
    if (info < 24) {
      value = info;
      return true;
    }
    size_t length = 0;
    if (info == 24) {
      length = 1;
    } else if (info == 25) {
      length = 2;
    } else if (info == 26) {
      length = 4;
    } else if (info == 27) {
      length = 8;
    } else {
      return false;
    }
    if (data_.size() - pos_ < length) return false;
    value = 0;
    for (size_t i = 0; i < length; ++i) value = (value << 8) | data_[pos_++];
    if ((length == 1 && value < 24) || (length == 2 && value <= 0xffULL) || (length == 4 && value <= 0xffffULL) ||
        (length == 8 && value <= 0xffffffffULL)) {
      return false;
    }
    return true;
  }

  bool readText(const char* expected) {
    uint8_t major = 0;
    uint64_t length = 0;
    if (!readHead(major, length) || major != 3) return false;
    const size_t expectedLength = std::strlen(expected);
    if (length != expectedLength || data_.size() - pos_ < length) return false;
    if (std::memcmp(data_.data() + pos_, expected, expectedLength) != 0) return false;
    pos_ += expectedLength;
    return true;
  }

  bool readUint(uint64_t& value) {
    uint8_t major = 0;
    if (!readHead(major, value) || major != 0) return false;
    return true;
  }

  bool readBytes(uint8_t* out, const size_t expectedLength) {
    uint8_t major = 0;
    uint64_t length = 0;
    if (!readHead(major, length) || major != 2 || length != expectedLength) return false;
    if (data_.size() - pos_ < expectedLength) return false;
    std::memcpy(out, data_.data() + pos_, expectedLength);
    pos_ += expectedLength;
    return true;
  }

  bool atEnd() const { return pos_ == data_.size(); }

 private:
  const std::vector<uint8_t>& data_;
  size_t pos_ = 0;
};

bool decodeCommit(const std::vector<uint8_t>& bytes, CommitData& out) {
  if (bytes.empty() || bytes.size() > MAX_COMMIT_BYTES) return false;
  CborReader reader(bytes);
  uint8_t major = 0;
  uint64_t count = 0;
  if (!reader.readHead(major, count) || major != 5 || count != 4) return false;
  if (!reader.readText("v")) return false;
  uint64_t version = 0;
  if (!reader.readUint(version) || version != 1) return false;
  if (!reader.readText("auth_tag")) return false;
  if (!reader.readBytes(out.authTag.data(), out.authTag.size())) return false;
  if (!reader.readText("generation")) return false;
  if (!reader.readUint(out.generation) || out.generation == 0) return false;
  if (!reader.readText("manifest_sha256")) return false;
  if (!reader.readBytes(out.manifestDigest.data(), out.manifestDigest.size())) return false;
  return reader.atEnd();
}

bool itemTombstoned(const std::vector<Revocation>& tombstones, const BundleId& id) {
  for (const Revocation& revocation : tombstones) {
    if (revocation.id == id) return true;
  }
  return false;
}

std::vector<Revocation> mergeTombstones(const std::vector<Revocation>& base,
                                        const std::vector<Revocation>& extra) {
  std::vector<Revocation> merged = base;
  for (const Revocation& revocation : extra) {
    bool found = false;
    for (Revocation& existing : merged) {
      if (existing.id == revocation.id) {
        if (revocation.rev > existing.rev) existing.rev = revocation.rev;
        found = true;
        break;
      }
    }
    if (!found) merged.push_back(revocation);
  }
  std::sort(merged.begin(), merged.end(),
            [](const Revocation& left, const Revocation& right) { return left.id < right.id; });
  return merged;
}

bool sameTombstones(const std::vector<Revocation>& left, const std::vector<Revocation>& right) {
  if (left.size() != right.size()) return false;
  for (size_t i = 0; i < left.size(); ++i) {
    if (!(left[i].id == right[i].id) || left[i].rev != right[i].rev) return false;
  }
  return true;
}

bool parseRevokedBytes(const std::vector<uint8_t>& revokedBytes, std::vector<Revocation>& revoked) {
  revoked.clear();
  if (revokedBytes.size() < 12 || std::memcmp(revokedBytes.data(), REVOKED_MAGIC, 8) != 0) return false;
  const uint32_t count = readBe32(revokedBytes.data() + 8);
  if (count > MAX_TOMBSTONES || revokedBytes.size() != 12 + static_cast<size_t>(count) * 24) return false;
  revoked.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    Revocation revocation;
    const uint8_t* const entry = revokedBytes.data() + 12 + i * 24;
    std::memcpy(revocation.id.data(), entry, 16);
    revocation.rev = readBe64(entry + 16);
    if (revocation.rev == 0) return false;
    if (!revoked.empty() && !(revoked.back().id < revocation.id)) return false;
    revoked.push_back(revocation);
  }
  return true;
}

StateRead readState(StoreFs& fs, StoreState& state) {
  state = StoreState{};
  const bool floorExists = fs.exists(FLOOR_PATH);
  const bool revokedExists = fs.exists(REVOKED_PATH);
  const bool slotsExist = fs.exists(std::string(TRAVEL_DATA_ROOT) + "/a") ||
                          fs.exists(std::string(TRAVEL_DATA_ROOT) + "/b");
  if (!floorExists) {
    if (slotsExist) return StateRead::Corrupt;
    if (!revokedExists) return StateRead::Fresh;
    // A crash during initial state creation can leave the empty tombstone file
    // before the floor file exists. With no slot written, that is still a fresh
    // store; any non-empty or malformed state without a floor fails closed.
    std::vector<uint8_t> revokedBytes;
    if (!readFileBounded(fs, REVOKED_PATH, 12 + MAX_TOMBSTONES * 24, revokedBytes)) return StateRead::Corrupt;
    std::vector<Revocation> revoked;
    if (!parseRevokedBytes(revokedBytes, revoked) || !revoked.empty()) return StateRead::Corrupt;
    return StateRead::Fresh;
  }

  std::vector<uint8_t> floorBytes;
  if (!readFileBounded(fs, FLOOR_PATH, 8, floorBytes) || floorBytes.size() != 8) return StateRead::Corrupt;
  state.floor = readBe64(floorBytes.data());

  // Protected state is a pair. A floor without its tombstone file (or a corrupt
  // tombstone file) must hide protected content, never silently drop tombstones.
  if (!revokedExists) return StateRead::Corrupt;
  std::vector<uint8_t> revokedBytes;
  if (!readFileBounded(fs, REVOKED_PATH, 12 + MAX_TOMBSTONES * 24, revokedBytes)) return StateRead::Corrupt;
  if (!parseRevokedBytes(revokedBytes, state.revoked)) return StateRead::Corrupt;
  return StateRead::Ok;
}

bool writeState(StoreFs& fs, const StoreState& state) {
  if (state.revoked.size() > MAX_TOMBSTONES) return false;
  for (size_t i = 1; i < state.revoked.size(); ++i) {
    if (!(state.revoked[i - 1].id < state.revoked[i].id)) return false;
  }
  if (!fs.makeDirs(TRAVEL_STATE_ROOT)) return false;

  std::vector<uint8_t> revokedBytes(12 + state.revoked.size() * 24);
  std::memcpy(revokedBytes.data(), REVOKED_MAGIC, 8);
  writeBe32(revokedBytes.data() + 8, static_cast<uint32_t>(state.revoked.size()));
  for (size_t i = 0; i < state.revoked.size(); ++i) {
    uint8_t* const entry = revokedBytes.data() + 12 + i * 24;
    std::memcpy(entry, state.revoked[i].id.data(), 16);
    writeBe64(entry + 16, state.revoked[i].rev);
  }
  uint8_t floorBytes[8];
  writeBe64(floorBytes, state.floor);

  // Write and sync both temporary files before replacing either live file. The
  // only remaining crash window is between the two renames: initial state
  // creation leaves an empty revoked file without floor (readState treats that
  // as Fresh when no slot exists), and later updates leave a valid pair.
  if (!writeNewFile(fs, REVOKED_TMP_PATH, revokedBytes.data(), revokedBytes.size())) {
    fs.remove(REVOKED_TMP_PATH);
    return false;
  }
  if (!writeNewFile(fs, FLOOR_TMP_PATH, floorBytes, sizeof(floorBytes))) {
    fs.remove(REVOKED_TMP_PATH);
    fs.remove(FLOOR_TMP_PATH);
    return false;
  }
  if (!fs.replaceFile(REVOKED_TMP_PATH, REVOKED_PATH)) {
    fs.remove(REVOKED_TMP_PATH);
    fs.remove(FLOOR_TMP_PATH);
    return false;
  }
  if (!fs.replaceFile(FLOOR_TMP_PATH, FLOOR_PATH)) {
    fs.remove(FLOOR_TMP_PATH);
    return false;
  }
  return true;
}

StoreError inspectEnvelope(StoreFs& fs, const std::string& path, const ByteRange key, InspectedEnvelope& out,
                           Status& bundleStatus) {
  bundleStatus = Status::Ok;
  if (!validRange(key)) {
    bundleStatus = Status::InvalidArgument;
    return StoreError::InvalidArgument;
  }
  std::unique_ptr<StoreFile> file = fs.openRead(path);
  if (!file) return StoreError::IoError;

  constexpr uint64_t MAX_ENVELOPE =
      sizeof(BUNDLE_MAGIC) + 4 + BUNDLE_TRANSFER_LIMIT + BUNDLE_DIGEST_BYTES;
  const uint64_t fileSize = file->size();
  if (fileSize > MAX_ENVELOPE) {
    bundleStatus = Status::TransferTooLarge;
    file->close();
    return StoreError::BundleInvalid;
  }
  if (fileSize < sizeof(BUNDLE_MAGIC) + 4 + BUNDLE_DIGEST_BYTES) {
    bundleStatus = Status::Truncated;
    file->close();
    return StoreError::BundleInvalid;
  }

  uint8_t header[sizeof(BUNDLE_MAGIC) + 4];
  if (!readExact(*file, header, sizeof(header))) {
    file->close();
    return StoreError::IoError;
  }
  if (std::memcmp(header, BUNDLE_MAGIC, sizeof(BUNDLE_MAGIC)) != 0) {
    bundleStatus = Status::BadMagic;
    file->close();
    return StoreError::BundleInvalid;
  }
  const uint32_t manifestLength = readBe32(header + sizeof(BUNDLE_MAGIC));
  if (manifestLength == 0 || manifestLength > BUNDLE_MANIFEST_LIMIT) {
    bundleStatus = Status::BadManifestLength;
    file->close();
    return StoreError::BundleInvalid;
  }
  const uint64_t bodyLength = fileSize - sizeof(header) - BUNDLE_DIGEST_BYTES;
  if (bodyLength > BUNDLE_TRANSFER_LIMIT) {
    bundleStatus = Status::TransferTooLarge;
    file->close();
    return StoreError::BundleInvalid;
  }
  if (bodyLength < manifestLength) {
    bundleStatus = Status::Truncated;
    file->close();
    return StoreError::BundleInvalid;
  }

  std::vector<uint8_t> manifestBytes(manifestLength);
  if (!readExact(*file, manifestBytes.data(), manifestBytes.size())) {
    file->close();
    return StoreError::IoError;
  }

  // Authenticate the whole envelope before parsing or allocating manifest
  // containers. The manifest bytes are buffered (<=16 KiB) but parsed only
  // after the tag matches; the asset blob is streamed for the HMAC and then
  // re-read for streaming hash/UTF-8/frame validation against the now
  // authenticated manifest.
  const uint64_t blobLength = bodyLength - manifestLength;
  const uint64_t blobOffset = sizeof(header) + manifestLength;
  HmacSha256 hmac(key);
  hmac.update({AUTH_PREFIX, sizeof(AUTH_PREFIX)});
  hmac.update({header + sizeof(BUNDLE_MAGIC), 4});
  hmac.update({manifestBytes.data(), manifestBytes.size()});

  uint8_t chunk[STORE_CHUNK];
  uint64_t remainingBlob = blobLength;
  while (remainingBlob > 0) {
    const size_t want = remainingBlob < sizeof(chunk) ? static_cast<size_t>(remainingBlob) : sizeof(chunk);
    if (!readExact(*file, chunk, want)) {
      file->close();
      return StoreError::IoError;
    }
    hmac.update({chunk, want});
    remainingBlob -= want;
  }

  BundleDigest tag{};
  if (!readExact(*file, tag.data(), tag.size())) {
    file->close();
    return StoreError::IoError;
  }
  Sha256Digest computed{};
  hmac.finish(computed);
  if (!constantTimeEqual(tag.data(), computed.data(), tag.size())) {
    bundleStatus = Status::AuthenticationFailed;
    file->close();
    return StoreError::BundleInvalid;
  }

  const Status manifestStatus = parseManifest({manifestBytes.data(), manifestBytes.size()}, out.manifest);
  if (manifestStatus != Status::Ok) {
    bundleStatus = manifestStatus;
    file->close();
    return StoreError::BundleInvalid;
  }

  out.assetOffsets.clear();
  out.assetOffsets.reserve(out.manifest.assets.size());
  uint64_t assetTotal = 0;
  for (const Asset& asset : out.manifest.assets) {
    out.assetOffsets.push_back(blobOffset + assetTotal);
    assetTotal += asset.declaredSize;
    if (assetTotal > blobLength) {
      bundleStatus = Status::AssetSizeMismatch;
      file->close();
      return StoreError::BundleInvalid;
    }
  }
  if (assetTotal != blobLength) {
    bundleStatus = Status::TrailingAssetBytes;
    file->close();
    return StoreError::BundleInvalid;
  }
  if (static_cast<uint64_t>(manifestBytes.size()) + assetTotal > BUNDLE_TRANSFER_LIMIT) {
    bundleStatus = Status::TransferTooLarge;
    file->close();
    return StoreError::BundleInvalid;
  }

  if (blobLength > 0 && !file->seek(blobOffset)) {
    file->close();
    return StoreError::IoError;
  }
  for (const Asset& asset : out.manifest.assets) {
    AssetStreamValidator validator(asset);
    uint64_t remaining = asset.declaredSize;
    while (remaining > 0) {
      const size_t want = remaining < sizeof(chunk) ? static_cast<size_t>(remaining) : sizeof(chunk);
      if (!readExact(*file, chunk, want)) {
        file->close();
        return StoreError::IoError;
      }
      validator.update(chunk, want);
      remaining -= want;
    }
    const Status assetStatus = validator.finish();
    if (assetStatus != Status::Ok) {
      bundleStatus = assetStatus;
      file->close();
      return StoreError::BundleInvalid;
    }
  }
  file->close();

  out.manifestBytes = std::move(manifestBytes);
  out.manifestDigest = sha256({out.manifestBytes.data(), out.manifestBytes.size()});
  out.authTag = tag;
  return StoreError::Ok;
}

bool verifySlotPayload(StoreFs& fs, const char slot, const Manifest& manifest, const BundleDigest& manifestDigest,
                       const std::vector<uint8_t>& expectedManifestBytes, const ByteRange key,
                       const BundleDigest& authTag, Status* failureStatus) {
  if (failureStatus != nullptr) *failureStatus = Status::Ok;
  std::vector<uint8_t> manifestBytes;
  if (!readFileBounded(fs, slotManifestPath(slot), BUNDLE_MANIFEST_LIMIT, manifestBytes)) return false;
  if (manifestBytes.size() != expectedManifestBytes.size() ||
      std::memcmp(manifestBytes.data(), expectedManifestBytes.data(), manifestBytes.size()) != 0) {
    return false;
  }
  const BundleDigest actualManifestDigest = sha256({manifestBytes.data(), manifestBytes.size()});
  if (actualManifestDigest != manifestDigest) return false;

  HmacSha256 hmac(key);
  hmac.update({AUTH_PREFIX, sizeof(AUTH_PREFIX)});
  uint8_t lengthBytes[4];
  writeBe32(lengthBytes, static_cast<uint32_t>(manifestBytes.size()));
  hmac.update({lengthBytes, sizeof(lengthBytes)});
  hmac.update({manifestBytes.data(), manifestBytes.size()});

  uint8_t chunk[STORE_CHUNK];
  uint64_t assetTotal = 0;
  for (const Asset& asset : manifest.assets) {
    std::unique_ptr<StoreFile> file = fs.openRead(slotAssetPath(slot, asset.sha256));
    if (!file) return false;
    if (file->size() != asset.declaredSize) {
      file->close();
      return false;
    }
    AssetStreamValidator validator(asset);
    uint64_t remaining = asset.declaredSize;
    while (remaining > 0) {
      const size_t want = remaining < sizeof(chunk) ? static_cast<size_t>(remaining) : sizeof(chunk);
      if (!readExact(*file, chunk, want)) {
        file->close();
        return false;
      }
      hmac.update({chunk, want});
      validator.update(chunk, want);
      remaining -= want;
    }
    uint8_t extra = 0;
    if (file->read(&extra, 1) > 0) {
      file->close();
      return false;
    }
    file->close();
    const Status status = validator.finish();
    if (status != Status::Ok) {
      if (failureStatus != nullptr) *failureStatus = status;
      return false;
    }
    assetTotal += asset.declaredSize;
  }
  if (static_cast<uint64_t>(manifestBytes.size()) + assetTotal > BUNDLE_TRANSFER_LIMIT) return false;

  Sha256Digest computed{};
  hmac.finish(computed);
  return constantTimeEqual(authTag.data(), computed.data(), authTag.size());
}

bool validateSlot(StoreFs& fs, const char slot, const ByteRange key, const uint64_t floor, SlotCandidate& out) {
  std::vector<uint8_t> commitBytes;
  if (!readFileBounded(fs, slotCommitPath(slot), MAX_COMMIT_BYTES, commitBytes)) return false;
  CommitData commit;
  if (!decodeCommit(commitBytes, commit)) return false;
  if (commit.generation < floor) return false;

  std::vector<uint8_t> manifestBytes;
  if (!readFileBounded(fs, slotManifestPath(slot), BUNDLE_MANIFEST_LIMIT, manifestBytes)) return false;
  if (manifestBytes.empty()) return false;
  const BundleDigest manifestDigest = sha256({manifestBytes.data(), manifestBytes.size()});
  if (manifestDigest != commit.manifestDigest) return false;

  Manifest manifest;
  if (parseManifest({manifestBytes.data(), manifestBytes.size()}, manifest) != Status::Ok) return false;
  if (manifest.generation != commit.generation) return false;
  if (!verifySlotPayload(fs, slot, manifest, manifestDigest, manifestBytes, key, commit.authTag, nullptr)) {
    return false;
  }
  out.valid = true;
  out.manifest = std::move(manifest);
  out.generation = commit.generation;
  out.slot = slot;
  return true;
}

void collectValidSlots(StoreFs& fs, const ByteRange key, const uint64_t floor, std::vector<SlotCandidate>& valid) {
  valid.clear();
  for (const char slot : {'a', 'b'}) {
    SlotCandidate candidate;
    if (validateSlot(fs, slot, key, floor, candidate)) valid.push_back(std::move(candidate));
  }
}

size_t bestSlotIndex(const std::vector<SlotCandidate>& valid) {
  size_t best = 0;
  for (size_t i = 1; i < valid.size(); ++i) {
    if (valid[i].generation > valid[best].generation) best = i;
  }
  return best;
}

// Revocations are retained across both valid store slots and the persisted
// protected state. A crash after writing commit.cbor but before advancing
// /state leaves the new manifest's revocations only in its slot; publishing or
// loading must merge them before deciding what is visible or publishable.
std::vector<Revocation> effectiveTombstones(const StoreState& state, const std::vector<SlotCandidate>& valid) {
  std::vector<Revocation> effective = state.revoked;
  for (const SlotCandidate& candidate : valid) {
    effective = mergeTombstones(effective, candidate.manifest.revoked);
  }
  return effective;
}

StoreError loadActiveWithState(StoreFs& fs, const StoreState& state, const ByteRange key, ActiveBundle& out) {
  std::vector<SlotCandidate> valid;
  collectValidSlots(fs, key, state.floor, valid);
  if (valid.empty()) return StoreError::NoActive;
  const size_t bestIndex = bestSlotIndex(valid);
  SlotCandidate& best = valid[bestIndex];

  const std::vector<Revocation> effective = effectiveTombstones(state, valid);
  if (state.floor != best.generation || !sameTombstones(state.revoked, effective)) {
    StoreState healed;
    healed.floor = state.floor > best.generation ? state.floor : best.generation;
    healed.revoked = effective;
    // Best effort: the in-memory filter below still applies when writes fail.
    writeState(fs, healed);
  }

  Manifest filtered = std::move(best.manifest);
  std::vector<Item> keptItems;
  keptItems.reserve(filtered.items.size());
  std::vector<uint8_t> referenced(filtered.assets.size(), 0);
  for (const Item& item : filtered.items) {
    if (itemTombstoned(effective, item.id)) continue;
    keptItems.push_back(item);
    for (const BundleId& view : item.views) {
      for (size_t i = 0; i < filtered.assets.size(); ++i) {
        if (filtered.assets[i].id == view) {
          referenced[i] = 1;
          break;
        }
      }
    }
  }
  std::vector<Asset> keptAssets;
  keptAssets.reserve(filtered.assets.size());
  for (size_t i = 0; i < filtered.assets.size(); ++i) {
    if (referenced[i] != 0) keptAssets.push_back(filtered.assets[i]);
  }
  filtered.items = std::move(keptItems);
  filtered.assets = std::move(keptAssets);

  out.manifest = std::move(filtered);
  out.slot = best.slot;
  out.generation = best.generation;
  return StoreError::Ok;
}

StoreError copyEnvelopeAsset(StoreFs& fs, const std::string& sourcePath, const uint64_t offset, const Asset& asset,
                             const std::string& destinationPath, Status& bundleStatus) {
  std::unique_ptr<StoreFile> source = fs.openRead(sourcePath);
  if (!source) return StoreError::IoError;
  if (!source->seek(offset)) {
    source->close();
    return StoreError::IoError;
  }
  std::unique_ptr<StoreFile> destination = fs.openWrite(destinationPath);
  if (!destination) {
    source->close();
    return StoreError::IoError;
  }

  AssetStreamValidator validator(asset);
  uint8_t chunk[STORE_CHUNK];
  uint64_t remaining = asset.declaredSize;
  bool ok = true;
  while (remaining > 0) {
    const size_t want = remaining < sizeof(chunk) ? static_cast<size_t>(remaining) : sizeof(chunk);
    if (!readExact(*source, chunk, want) || !writeAll(*destination, chunk, want)) {
      ok = false;
      break;
    }
    validator.update(chunk, want);
    remaining -= want;
  }
  source->close();
  if (ok) ok = destination->flush();
  if (!destination->close()) ok = false;
  if (!ok) return StoreError::IoError;
  const Status status = validator.finish();
  if (status != Status::Ok) {
    bundleStatus = status;
    return StoreError::BundleInvalid;
  }
  return StoreError::Ok;
}

StoreError copyEnvelopeToSlot(StoreFs& fs, const std::string& sourcePath, const InspectedEnvelope& envelope,
                              const char slot, const ByteRange key, Status& bundleStatus) {
  const std::string root = slotRoot(slot);
  if (!fs.makeDirs(root + "/assets")) return StoreError::IoError;

  for (size_t i = 0; i < envelope.manifest.assets.size(); ++i) {
    const Asset& asset = envelope.manifest.assets[i];
    const StoreError error =
        copyEnvelopeAsset(fs, sourcePath, envelope.assetOffsets[i], asset, slotAssetPath(slot, asset.sha256),
                          bundleStatus);
    if (error != StoreError::Ok) return error;
  }

  std::unique_ptr<StoreFile> manifest = fs.openWrite(slotManifestPath(slot));
  if (!manifest) return StoreError::IoError;
  bool ok = writeAll(*manifest, envelope.manifestBytes.data(), envelope.manifestBytes.size());
  if (ok) ok = manifest->flush();
  const bool closed = manifest->close();
  if (!ok || !closed) return StoreError::IoError;

  Status payloadStatus = Status::Ok;
  if (!verifySlotPayload(fs, slot, envelope.manifest, envelope.manifestDigest, envelope.manifestBytes, key,
                         envelope.authTag, &payloadStatus)) {
    if (payloadStatus != Status::Ok) {
      bundleStatus = payloadStatus;
      return StoreError::BundleInvalid;
    }
    return StoreError::IoError;
  }
  return StoreError::Ok;
}

}  // namespace

const char* storeErrorName(const StoreError error) {
  switch (error) {
    case StoreError::Ok:
      return "ok";
    case StoreError::InvalidArgument:
      return "invalid-argument";
    case StoreError::IoError:
      return "io-error";
    case StoreError::StateInvalid:
      return "state-invalid";
    case StoreError::GenerationNotAdvanced:
      return "generation-not-advanced";
    case StoreError::RevokedItem:
      return "revoked-item";
    case StoreError::BundleInvalid:
      return "bundle-invalid";
    case StoreError::NoActive:
      return "no-active";
  }
  return "unknown";
}

StoreError TravelStore::verifyEnvelopeFile(const std::string& path, const ByteRange key, EnvelopeFile& out,
                                           Status* bundleStatus) {
  Status status = Status::Ok;
  InspectedEnvelope inspected;
  const StoreError error = inspectEnvelope(fs_, path, key, inspected, status);
  if (bundleStatus != nullptr) *bundleStatus = status;
  if (error != StoreError::Ok) return error;
  out.manifest = std::move(inspected.manifest);
  out.assetOffsets = std::move(inspected.assetOffsets);
  out.path = path;
  return StoreError::Ok;
}

StoreError TravelStore::readEnvelopeAsset(const EnvelopeFile& envelope, const size_t assetIndex, uint8_t* destination,
                                          const size_t capacity) {
  if (assetIndex >= envelope.manifest.assets.size() || envelope.path.empty()) return StoreError::InvalidArgument;
  const Asset& asset = envelope.manifest.assets[assetIndex];
  if (capacity < asset.declaredSize || (asset.declaredSize != 0 && destination == nullptr)) {
    return StoreError::InvalidArgument;
  }
  std::unique_ptr<StoreFile> file = fs_.openRead(envelope.path);
  if (!file) return StoreError::IoError;
  if (assetIndex >= envelope.assetOffsets.size() || !file->seek(envelope.assetOffsets[assetIndex])) {
    file->close();
    return StoreError::IoError;
  }
  AssetStreamValidator validator(asset);
  if (asset.declaredSize != 0) {
    if (!readExact(*file, destination, asset.declaredSize)) {
      file->close();
      return StoreError::IoError;
    }
    validator.update(destination, asset.declaredSize);
  }
  file->close();
  return validator.finish() == Status::Ok ? StoreError::Ok : StoreError::BundleInvalid;
}

StoreError TravelStore::publishFile(const std::string& path, const ByteRange key, PublishInfo* info) {
  PublishInfo local;
  PublishInfo& result = info != nullptr ? *info : local;
  result = PublishInfo{};

  InspectedEnvelope envelope;
  Status status = Status::Ok;
  StoreError error = inspectEnvelope(fs_, path, key, envelope, status);
  result.bundleStatus = status;
  if (error != StoreError::Ok) return error;

  StoreState state;
  const StateRead stateRead = readState(fs_, state);
  if (stateRead == StateRead::Corrupt) return StoreError::StateInvalid;
  const bool initializedFresh = stateRead == StateRead::Fresh;
  if (initializedFresh) {
    // Create a valid empty protected state before touching any slot path, so a
    // power loss during the first import leaves state that can recover to
    // NoActive/retry instead of permanently failing closed as StateInvalid.
    state = StoreState{};
    if (!writeState(fs_, state)) return StoreError::IoError;
  }

  std::vector<SlotCandidate> valid;
  collectValidSlots(fs_, key, state.floor, valid);
  const std::vector<Revocation> effective = effectiveTombstones(state, valid);
  if (envelope.manifest.generation <= state.floor) return StoreError::GenerationNotAdvanced;
  for (const Item& item : envelope.manifest.items) {
    if (itemTombstoned(effective, item.id)) return StoreError::RevokedItem;
  }

  const char activeSlot = valid.empty() ? 0 : valid[bestSlotIndex(valid)].slot;
  const char slot = activeSlot != 'a' ? 'a' : 'b';
  const std::string root = slotRoot(slot);
  if (fs_.exists(root) && !fs_.removeTree(root)) return StoreError::IoError;

  Status copyStatus = Status::Ok;
  const StoreError copyError = copyEnvelopeToSlot(fs_, path, envelope, slot, key, copyStatus);
  if (copyError != StoreError::Ok) {
    if (fs_.exists(root)) fs_.removeTree(root);
    result.bundleStatus = copyStatus;
    return copyError;
  }

  const std::string commitPath = slotCommitPath(slot);
  const std::string commitTmpPath = commitPath + ".tmp";
  const std::vector<uint8_t> commitBytes = encodeCommit(envelope.manifest.generation, envelope.manifestDigest,
                                                        envelope.authTag);
  if (!writeNewFile(fs_, commitTmpPath, commitBytes.data(), commitBytes.size()) ||
      !fs_.replaceFile(commitTmpPath, commitPath)) {
    fs_.remove(commitTmpPath);
    if (fs_.exists(root)) fs_.removeTree(root);
    return StoreError::IoError;
  }

  StoreState next = state;
  next.revoked = mergeTombstones(effective, envelope.manifest.revoked);
  next.floor = envelope.manifest.generation;
  if (!writeState(fs_, next)) {
    if (initializedFresh) {
      if (fs_.exists(root)) fs_.removeTree(root);
      fs_.remove(FLOOR_PATH);
      fs_.remove(REVOKED_PATH);
      fs_.remove(FLOOR_TMP_PATH);
      fs_.remove(REVOKED_TMP_PATH);
    }
    return StoreError::IoError;
  }

  result.generation = envelope.manifest.generation;
  result.slot = slot;
  result.bundleStatus = Status::Ok;
  return StoreError::Ok;
}

StoreError TravelStore::importStaging(const ByteRange key, ImportInfo* info) {
  ImportInfo local;
  ImportInfo& result = info != nullptr ? *info : local;
  result = ImportInfo{};
  if (!fs_.exists(TRAVEL_STAGING_DIR)) return StoreError::Ok;
  std::vector<std::string> names = fs_.listDir(TRAVEL_STAGING_DIR);
  std::sort(names.begin(), names.end());
  int processed = 0;
  for (const std::string& name : names) {
    if (processed >= static_cast<int>(MAX_STAGING_IMPORTS)) break;
    if (name.size() < 5 || name.compare(name.size() - 5, 5, ".x4ct") != 0) continue;
    ++processed;
    const std::string path = std::string(TRAVEL_STAGING_DIR) + "/" + name;
    PublishInfo publish;
    const StoreError error = publishFile(path, key, &publish);
    if (error == StoreError::Ok) {
      ++result.imported;
      fs_.remove(path);
    } else if (error == StoreError::BundleInvalid) {
      ++result.rejected;
      result.lastError = error;
      result.lastBundleStatus = publish.bundleStatus;
      fs_.remove(path);
    } else if (error == StoreError::GenerationNotAdvanced || error == StoreError::RevokedItem) {
      ++result.stale;
      result.lastError = error;
      result.lastBundleStatus = publish.bundleStatus;
      fs_.remove(path);
    } else {
      result.lastError = error;
      result.lastBundleStatus = publish.bundleStatus;
      return error;
    }
  }
  return StoreError::Ok;
}

StoreError TravelStore::loadActive(const ByteRange key, ActiveBundle& out) {
  if (!validRange(key)) return StoreError::InvalidArgument;
  StoreState state;
  const StateRead stateRead = readState(fs_, state);
  if (stateRead == StateRead::Fresh) return StoreError::NoActive;
  if (stateRead == StateRead::Corrupt) return StoreError::StateInvalid;
  return loadActiveWithState(fs_, state, key, out);
}

StoreError TravelStore::readActiveAsset(const ActiveBundle& active, const Asset& asset, uint8_t* destination,
                                        const size_t capacity) {
  if ((active.slot != 'a' && active.slot != 'b') || !validRange({destination, capacity}) ||
      capacity < asset.declaredSize || (asset.declaredSize != 0 && destination == nullptr)) {
    return StoreError::InvalidArgument;
  }
  std::unique_ptr<StoreFile> file = fs_.openRead(slotAssetPath(active.slot, asset.sha256));
  if (!file) return StoreError::IoError;
  if (file->size() != asset.declaredSize) {
    file->close();
    return StoreError::BundleInvalid;
  }
  AssetStreamValidator validator(asset);
  if (asset.declaredSize != 0) {
    if (!readExact(*file, destination, asset.declaredSize)) {
      file->close();
      return StoreError::IoError;
    }
    validator.update(destination, asset.declaredSize);
  }
  uint8_t extra = 0;
  if (file->read(&extra, 1) > 0) {
    file->close();
    return StoreError::BundleInvalid;
  }
  file->close();
  return validator.finish() == Status::Ok ? StoreError::Ok : StoreError::BundleInvalid;
}

}  // namespace travelcore
