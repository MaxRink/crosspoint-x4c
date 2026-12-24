#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ByteRange.h"

namespace travelcore {

// Bundle v1 reader: verifies the envelope HMAC, scans strict deterministic
// CBOR and validates the manifest against the v1 schema. The envelope HMAC is
// the reference-kit authenticator only, not a production design.

inline constexpr uint8_t BUNDLE_MAGIC[5] = {'X', '4', 'C', 'T', '1'};
inline constexpr size_t BUNDLE_MANIFEST_LIMIT = 16 * 1024;
// Caps manifest_len + asset_blob (the envelope body), not the asset blob alone.
inline constexpr size_t BUNDLE_TRANSFER_LIMIT = 4 * 1024 * 1024;
inline constexpr size_t BUNDLE_ITEM_LIMIT = 32;
inline constexpr size_t BUNDLE_ASSET_LIMIT = 64;
inline constexpr size_t BUNDLE_REVOCATION_LIMIT = 64;
inline constexpr size_t BUNDLE_VIEW_LIMIT = 8;
inline constexpr size_t BUNDLE_STRING_LIMIT = 256;
inline constexpr size_t BUNDLE_ID_BYTES = 16;
inline constexpr size_t BUNDLE_DIGEST_BYTES = 32;
inline constexpr size_t BUNDLE_FRAME_BYTES = 480 * 800 / 8;

using BundleId = std::array<uint8_t, BUNDLE_ID_BYTES>;
using BundleDigest = std::array<uint8_t, BUNDLE_DIGEST_BYTES>;

enum class Status : uint8_t {
  Ok = 0,
  InvalidArgument,
  Truncated,
  BadMagic,
  BadManifestLength,
  TransferTooLarge,
  AuthenticationFailed,
  MalformedCbor,
  IndefiniteLength,
  NonCanonicalCbor,
  NonCanonicalMapOrder,
  DuplicateKey,
  InvalidKeyType,
  UnknownKey,
  MissingKey,
  NestingTooDeep,
  TrailingBytes,
  InvalidUtf8,
  StringTooLong,
  InvalidValue,
  UnsupportedSchema,
  TooManyItems,
  TooManyAssets,
  TooManyRevocations,
  TooManyViews,
  TooManyContainerItems,
  DuplicateItem,
  DuplicateAsset,
  DuplicateView,
  AssetSizeMismatch,
  TrailingAssetBytes,
  AssetDigestMismatch,
  InvalidAsset,
  BlankFrame,
  AssetOwnerMismatch,
  MissingAsset,
  OrphanAsset,
  DuplicateRevocation,
  RevokedItemPresent,
  ForbiddenKind,
  PolicyViolation,
};

// Stable short error name for logs and tests; contains no payload bytes.
const char* statusName(Status status);

enum class ItemKind : uint8_t {
  PersonalId,
  Bc100Bound,
  InterrailMobile,
  Event,
  Boarding,
  Rotating,
  Voucher,
  Request,
  BonusProof,
  AppOnly,
  Itinerary,
  BookLink,
  Payer,
  Synthetic,
};

enum class ItemSource : uint8_t { Manual, Pdf, Pkpass, Image, Feed, Synthetic };
enum class Authority : uint8_t { Details, IssuerOnly, ConditionalStatic, Pilot };
enum class Sensitivity : uint8_t { Public, Personal, Bearer };
enum class ItemStatus : uint8_t { Available, Unverified, Withdrawn };
enum class AssetRole : uint8_t { Details, Symbol };

struct Asset {
  BundleId id{};
  BundleId owner{};
  AssetRole role = AssetRole::Details;
  bool hasDimensions = false;
  uint32_t width = 0;
  uint32_t height = 0;
  BundleDigest sha256{};
  // Exact descriptor size. Set even when the asset bytes are not contiguous.
  uint32_t declaredSize = 0;
  // Exact asset bytes borrowed from the bundle buffer passed to parseBundle.
  // Empty after parseManifest().
  ByteRange data{};
};

struct Item {
  BundleId id{};
  uint64_t rev = 0;
  ItemKind kind = ItemKind::Synthetic;
  ItemSource source = ItemSource::Synthetic;
  Authority authority = Authority::Details;
  Sensitivity sensitivity = Sensitivity::Public;
  ItemStatus status = ItemStatus::Available;
  int64_t checked = 0;
  bool hasStart = false;
  int64_t start = 0;
  bool hasEnd = false;
  int64_t end = 0;
  bool hasRefreshBy = false;
  int64_t refreshBy = 0;
  bool hasLeg = false;
  BundleId leg{};
  std::string label;
  std::vector<BundleId> views;
  bool reviewed = false;
};

struct Revocation {
  BundleId id{};
  uint64_t rev = 0;
};

struct Manifest {
  uint64_t version = 0;
  BundleId sender{};
  BundleId recipient{};
  uint64_t generation = 0;
  int64_t created = 0;
  std::vector<Item> items;
  std::vector<Asset> assets;
  std::vector<Revocation> revoked;
};

// Decodes and verifies one bundle envelope. On success `out` owns the parsed
// manifest and its asset ranges borrow `bundle`; keep `bundle` unchanged and
// alive while using the result. On failure `out` is reset and holds no data.
// This function allocates only after applying the manifest, item, asset,
// revocation and view limits.
//
// It never throws for malformed input and never logs; the caller owns logging.
// Firmware builds use -fno-exceptions, so an allocation failure aborts instead
// of returning an error. The API requires the complete envelope body (manifest
// plus asset blob, capped at 4 MiB) to be contiguous. That is host/test-only on
// the ~380 KB-RAM target; firmware use needs a streaming API first.
Status parseBundle(ByteRange bundle, ByteRange key, Manifest& out);

// Decodes and schema-validates an already-authenticated manifest without
// needing the asset blob contiguous. Descriptor size/geometry/role/ownership
// checks still run; callers must verify each asset file's bytes against
// Asset::sha256 and Asset::declaredSize and check UTF-8/frame content before
// display. Asset::data is left empty. On failure `out` is reset.
Status parseManifest(ByteRange manifest, Manifest& out);

}  // namespace travelcore
