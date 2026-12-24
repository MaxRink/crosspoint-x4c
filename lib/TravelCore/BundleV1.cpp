#include "BundleV1.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>
#include <utility>

#include "Sha256.h"

namespace travelcore {
namespace {

constexpr size_t ENVELOPE_PREFIX_SIZE = 5 + 4;
constexpr size_t AUTH_TAG_SIZE = 32;
constexpr size_t MAX_CBOR_DEPTH = 8;
constexpr size_t MAX_CBOR_CONTAINER_ITEMS = 100000;
constexpr uint64_t MAX_INT64 = 0x7fffffffffffffffULL;
constexpr uint8_t AUTH_PREFIX[16] = {'X', '4', 'C', 'T', '1', '-', 'b', 'u', 'n', 'd', 'l', 'e', '-', 'v', '1', 0};

constexpr uint8_t MAJOR_UINT = 0;
constexpr uint8_t MAJOR_NINT = 1;
constexpr uint8_t MAJOR_BYTES = 2;
constexpr uint8_t MAJOR_TEXT = 3;
constexpr uint8_t MAJOR_ARRAY = 4;
constexpr uint8_t MAJOR_MAP = 5;
constexpr uint8_t MAJOR_SIMPLE = 7;

constexpr uint64_t SIMPLE_FALSE = 20;
constexpr uint64_t SIMPLE_TRUE = 21;
constexpr uint64_t SIMPLE_NULL = 22;

struct Head {
  uint8_t major = 0;
  uint64_t argument = 0;
};

bool validRange(const ByteRange range) { return range.size == 0 || range.data != nullptr; }

uint32_t readBigEndian32(const uint8_t* data) {
  return (static_cast<uint32_t>(data[0]) << 24) | (static_cast<uint32_t>(data[1]) << 16) |
         (static_cast<uint32_t>(data[2]) << 8) | static_cast<uint32_t>(data[3]);
}

bool isContinuation(const uint8_t value) { return (value & 0xc0U) == 0x80U; }

// Strict UTF-8 (RFC 3629): rejects overlong forms, surrogates, > U+10FFFF and
// truncated sequences.
bool isUtf8(const uint8_t* data, size_t size) {
  size_t index = 0;
  while (index < size) {
    const uint8_t lead = data[index++];
    if (lead < 0x80U) continue;
    if (lead >= 0xc2U && lead <= 0xdfU) {
      if (index >= size || !isContinuation(data[index])) return false;
      ++index;
      continue;
    }
    if (lead == 0xe0U) {
      if (index + 1 >= size || data[index] < 0xa0U || data[index] > 0xbfU || !isContinuation(data[index + 1])) {
        return false;
      }
      index += 2;
      continue;
    }
    if (lead >= 0xe1U && lead <= 0xecU) {
      if (index + 1 >= size || !isContinuation(data[index]) || !isContinuation(data[index + 1])) return false;
      index += 2;
      continue;
    }
    if (lead == 0xedU) {
      if (index + 1 >= size || data[index] < 0x80U || data[index] > 0x9fU || !isContinuation(data[index + 1])) {
        return false;
      }
      index += 2;
      continue;
    }
    if (lead >= 0xeeU && lead <= 0xefU) {
      if (index + 1 >= size || !isContinuation(data[index]) || !isContinuation(data[index + 1])) return false;
      index += 2;
      continue;
    }
    if (lead == 0xf0U) {
      if (index + 2 >= size || data[index] < 0x90U || data[index] > 0xbfU || !isContinuation(data[index + 1]) ||
          !isContinuation(data[index + 2])) {
        return false;
      }
      index += 3;
      continue;
    }
    if (lead >= 0xf1U && lead <= 0xf3U) {
      if (index + 2 >= size || !isContinuation(data[index]) || !isContinuation(data[index + 1]) ||
          !isContinuation(data[index + 2])) {
        return false;
      }
      index += 3;
      continue;
    }
    if (lead == 0xf4U) {
      if (index + 2 >= size || data[index] < 0x80U || data[index] > 0x8fU || !isContinuation(data[index + 1]) ||
          !isContinuation(data[index + 2])) {
        return false;
      }
      index += 3;
      continue;
    }
    return false;
  }
  return true;
}

Status readArgument(const uint8_t* data, size_t size, size_t& pos, uint8_t info, uint64_t& value) {
  if (info < 24) {
    value = info;
    return Status::Ok;
  }

  size_t length = 0;
  switch (info) {
    case 24:
      length = 1;
      break;
    case 25:
      length = 2;
      break;
    case 26:
      length = 4;
      break;
    case 27:
      length = 8;
      break;
    case 31:
      return Status::IndefiniteLength;
    default:
      return Status::MalformedCbor;
  }
  if (size - pos < length) return Status::Truncated;

  value = 0;
  for (size_t i = 0; i < length; ++i) value = (value << 8) | data[pos++];

  // RFC 8949 core deterministic encoding requires the shortest argument form.
  if ((length == 1 && value < 24) || (length == 2 && value <= 0xffULL) || (length == 4 && value <= 0xffffULL) ||
      (length == 8 && value <= 0xffffffffULL)) {
    return Status::NonCanonicalCbor;
  }
  return Status::Ok;
}

Status readHeadAt(const uint8_t* data, size_t size, size_t& pos, Head& head) {
  if (pos >= size) return Status::Truncated;
  const uint8_t initial = data[pos++];
  head.major = static_cast<uint8_t>(initial >> 5);
  const uint8_t info = static_cast<uint8_t>(initial & 0x1fU);

  if (head.major == MAJOR_SIMPLE) {
    if (info == SIMPLE_FALSE || info == SIMPLE_TRUE || info == SIMPLE_NULL) {
      head.argument = info;
      return Status::Ok;
    }
    if (info == 31) return Status::IndefiniteLength;
    return Status::MalformedCbor;
  }
  return readArgument(data, size, pos, info, head.argument);
}

Status skipBytes(const uint8_t* /*data*/, size_t size, size_t& pos, uint64_t count) {
  if (count > static_cast<uint64_t>(size - pos)) return Status::Truncated;
  pos += static_cast<size_t>(count);
  return Status::Ok;
}

int compareBytes(const ByteRange left, const ByteRange right) {
  const size_t common = std::min(left.size, right.size);
  const int order = common == 0 ? 0 : std::memcmp(left.data, right.data, common);
  if (order != 0) return order < 0 ? -1 : 1;
  if (left.size < right.size) return -1;
  if (left.size > right.size) return 1;
  return 0;
}

bool keyIs(const ByteRange key, const std::string_view name) {
  return key.size == name.size() && (name.empty() || std::memcmp(key.data, name.data(), key.size) == 0);
}

std::string_view asView(const ByteRange range) {
  if (range.size == 0) return std::string_view();
  return std::string_view(reinterpret_cast<const char*>(range.data), range.size);
}

// Allocates nothing. Enforces definite lengths, shortest forms, sorted unique
// text map keys, UTF-8, depth and container size limits.
Status scanValue(const uint8_t* data, size_t size, size_t& pos, size_t depth) {
  if (depth > MAX_CBOR_DEPTH) return Status::NestingTooDeep;

  Head head;
  const Status headStatus = readHeadAt(data, size, pos, head);
  if (headStatus != Status::Ok) return headStatus;

  switch (head.major) {
    case MAJOR_UINT:
    case MAJOR_NINT:
    case MAJOR_SIMPLE:
      return Status::Ok;

    case MAJOR_BYTES:
      return skipBytes(data, size, pos, head.argument);

    case MAJOR_TEXT: {
      if (head.argument > BUNDLE_STRING_LIMIT) return Status::StringTooLong;
      const size_t start = pos;
      const Status status = skipBytes(data, size, pos, head.argument);
      if (status != Status::Ok) return status;
      return isUtf8(data + start, static_cast<size_t>(head.argument)) ? Status::Ok : Status::InvalidUtf8;
    }

    case MAJOR_ARRAY: {
      if (head.argument > MAX_CBOR_CONTAINER_ITEMS) return Status::TooManyContainerItems;
      if (head.argument > static_cast<uint64_t>(size - pos)) return Status::Truncated;
      const size_t count = static_cast<size_t>(head.argument);
      for (size_t i = 0; i < count; ++i) {
        const Status status = scanValue(data, size, pos, depth + 1);
        if (status != Status::Ok) return status;
      }
      return Status::Ok;
    }

    case MAJOR_MAP: {
      if (head.argument > MAX_CBOR_CONTAINER_ITEMS) return Status::TooManyContainerItems;
      if (head.argument > static_cast<uint64_t>((size - pos) / 2)) return Status::Truncated;
      const size_t count = static_cast<size_t>(head.argument);
      ByteRange previous{};
      bool hasPrevious = false;
      for (size_t i = 0; i < count; ++i) {
        const size_t keyStart = pos;
        Head keyHead;
        const Status keyHeadStatus = readHeadAt(data, size, pos, keyHead);
        if (keyHeadStatus != Status::Ok) return keyHeadStatus;
        if (keyHead.major != MAJOR_TEXT) return Status::InvalidKeyType;
        if (keyHead.argument > BUNDLE_STRING_LIMIT) return Status::StringTooLong;
        const size_t payloadStart = pos;
        const Status keyBytesStatus = skipBytes(data, size, pos, keyHead.argument);
        if (keyBytesStatus != Status::Ok) return keyBytesStatus;
        if (!isUtf8(data + payloadStart, static_cast<size_t>(keyHead.argument))) return Status::InvalidUtf8;

        const ByteRange encoded{data + keyStart, pos - keyStart};
        if (hasPrevious) {
          const int order = compareBytes(encoded, previous);
          if (order == 0) return Status::DuplicateKey;
          if (order < 0) return Status::NonCanonicalMapOrder;
        }
        previous = encoded;
        hasPrevious = true;

        const Status valueStatus = scanValue(data, size, pos, depth + 1);
        if (valueStatus != Status::Ok) return valueStatus;
      }
      return Status::Ok;
    }

    default:
      return Status::MalformedCbor;
  }
}

Status scanCanonicalCbor(const uint8_t* data, size_t size) {
  size_t pos = 0;
  const Status status = scanValue(data, size, pos, 0);
  if (status != Status::Ok) return status;
  return pos == size ? Status::Ok : Status::TrailingBytes;
}

bool constantTimeEqual(const uint8_t* left, const uint8_t* right, size_t size) {
  uint8_t difference = 0;
  for (size_t i = 0; i < size; ++i) difference = static_cast<uint8_t>(difference | (left[i] ^ right[i]));
  return difference == 0;
}

class Cursor {
 public:
  Cursor(const uint8_t* data, size_t size) : data_(data), size_(size) {}

  const uint8_t* data() const { return data_; }
  size_t position() const { return pos_; }

  Status readHead(Head& head) { return readHeadAt(data_, size_, pos_, head); }

  Status readUint(uint64_t& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_UINT) return Status::InvalidValue;
    value = head.argument;
    return Status::Ok;
  }

  Status readInt(int64_t& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.argument > MAX_INT64) return Status::InvalidValue;
    if (head.major == MAJOR_UINT) {
      value = static_cast<int64_t>(head.argument);
      return Status::Ok;
    }
    if (head.major == MAJOR_NINT) {
      value = -1 - static_cast<int64_t>(head.argument);
      return Status::Ok;
    }
    return Status::InvalidValue;
  }

  Status readBool(bool& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_SIMPLE) return Status::InvalidValue;
    if (head.argument == SIMPLE_TRUE) {
      value = true;
      return Status::Ok;
    }
    if (head.argument == SIMPLE_FALSE) {
      value = false;
      return Status::Ok;
    }
    return Status::InvalidValue;
  }

  Status readBytes(ByteRange& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_BYTES) return Status::InvalidValue;
    if (head.argument > static_cast<uint64_t>(size_ - pos_)) return Status::Truncated;
    const size_t length = static_cast<size_t>(head.argument);
    value = {data_ + pos_, length};
    pos_ += length;
    return Status::Ok;
  }

  Status readText(ByteRange& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_TEXT) return Status::InvalidValue;
    if (head.argument > BUNDLE_STRING_LIMIT) return Status::StringTooLong;
    if (head.argument > static_cast<uint64_t>(size_ - pos_)) return Status::Truncated;
    const size_t length = static_cast<size_t>(head.argument);
    value = {data_ + pos_, length};
    pos_ += length;
    if (!isUtf8(value.data, value.size)) return Status::InvalidUtf8;
    return Status::Ok;
  }

  Status readArray(size_t& count) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_ARRAY) return Status::InvalidValue;
    if (head.argument > MAX_CBOR_CONTAINER_ITEMS) return Status::TooManyContainerItems;
    if (head.argument > static_cast<uint64_t>(size_ - pos_)) return Status::Truncated;
    count = static_cast<size_t>(head.argument);
    return Status::Ok;
  }

  Status readMap(size_t& count) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major != MAJOR_MAP) return Status::InvalidValue;
    if (head.argument > MAX_CBOR_CONTAINER_ITEMS) return Status::TooManyContainerItems;
    if (head.argument > static_cast<uint64_t>((size_ - pos_) / 2)) return Status::Truncated;
    count = static_cast<size_t>(head.argument);
    return Status::Ok;
  }

  Status readOptionalUint(bool& present, uint64_t& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major == MAJOR_SIMPLE) {
      if (head.argument == SIMPLE_NULL) {
        present = false;
        return Status::Ok;
      }
      return Status::InvalidValue;
    }
    if (head.major != MAJOR_UINT) return Status::InvalidValue;
    present = true;
    value = head.argument;
    return Status::Ok;
  }

  Status readOptionalBytes(size_t expectedSize, bool& present, ByteRange& value) {
    Head head;
    const Status status = readHead(head);
    if (status != Status::Ok) return status;
    if (head.major == MAJOR_SIMPLE) {
      if (head.argument == SIMPLE_NULL) {
        present = false;
        return Status::Ok;
      }
      return Status::InvalidValue;
    }
    if (head.major != MAJOR_BYTES) return Status::InvalidValue;
    if (head.argument != expectedSize) return Status::InvalidValue;
    if (head.argument > static_cast<uint64_t>(size_ - pos_)) return Status::Truncated;
    value = {data_ + pos_, expectedSize};
    pos_ += expectedSize;
    present = true;
    return Status::Ok;
  }

 private:
  const uint8_t* data_;
  size_t size_;
  size_t pos_ = 0;
};

Status readKey(Cursor& cursor, ByteRange& previous, bool& hasPrevious, ByteRange& key) {
  const size_t start = cursor.position();
  ByteRange text;
  const Status status = cursor.readText(text);
  if (status != Status::Ok) return status;
  const ByteRange encoded{cursor.data() + start, cursor.position() - start};
  if (hasPrevious) {
    const int order = compareBytes(encoded, previous);
    if (order == 0) return Status::DuplicateKey;
    if (order < 0) return Status::NonCanonicalMapOrder;
  }
  previous = encoded;
  hasPrevious = true;
  key = text;
  return Status::Ok;
}

Status readId(Cursor& cursor, BundleId& id) {
  ByteRange bytes;
  const Status status = cursor.readBytes(bytes);
  if (status != Status::Ok) return status;
  if (bytes.size != BUNDLE_ID_BYTES) return Status::InvalidValue;
  std::memcpy(id.data(), bytes.data, BUNDLE_ID_BYTES);
  return Status::Ok;
}

Status readDigest(Cursor& cursor, BundleDigest& digest) {
  ByteRange bytes;
  const Status status = cursor.readBytes(bytes);
  if (status != Status::Ok) return status;
  if (bytes.size != BUNDLE_DIGEST_BYTES) return Status::InvalidValue;
  std::memcpy(digest.data(), bytes.data, BUNDLE_DIGEST_BYTES);
  return Status::Ok;
}

Status readOptionalId(Cursor& cursor, bool& present, BundleId& id) {
  ByteRange bytes;
  const Status status = cursor.readOptionalBytes(BUNDLE_ID_BYTES, present, bytes);
  if (status != Status::Ok) return status;
  if (present) std::memcpy(id.data(), bytes.data, BUNDLE_ID_BYTES);
  return Status::Ok;
}

Status parseRole(const ByteRange text, AssetRole& role) {
  const std::string_view value = asView(text);
  if (value == "details") {
    role = AssetRole::Details;
    return Status::Ok;
  }
  if (value == "symbol") {
    role = AssetRole::Symbol;
    return Status::Ok;
  }
  return Status::InvalidValue;
}

Status parseKind(const ByteRange text, ItemKind& kind) {
  const std::string_view value = asView(text);
  if (value == "personal-id") {
    kind = ItemKind::PersonalId;
  } else if (value == "bc100-bound") {
    kind = ItemKind::Bc100Bound;
  } else if (value == "interrail-mobile") {
    kind = ItemKind::InterrailMobile;
  } else if (value == "event") {
    kind = ItemKind::Event;
  } else if (value == "boarding") {
    kind = ItemKind::Boarding;
  } else if (value == "rotating") {
    kind = ItemKind::Rotating;
  } else if (value == "voucher") {
    kind = ItemKind::Voucher;
  } else if (value == "request") {
    kind = ItemKind::Request;
  } else if (value == "bonus-proof") {
    kind = ItemKind::BonusProof;
  } else if (value == "app-only") {
    kind = ItemKind::AppOnly;
  } else if (value == "itinerary") {
    kind = ItemKind::Itinerary;
  } else if (value == "book-link") {
    kind = ItemKind::BookLink;
  } else if (value == "payer") {
    kind = ItemKind::Payer;
  } else if (value == "synthetic") {
    kind = ItemKind::Synthetic;
  } else {
    return Status::InvalidValue;
  }
  return Status::Ok;
}

Status parseSource(const ByteRange text, ItemSource& source) {
  const std::string_view value = asView(text);
  if (value == "manual") {
    source = ItemSource::Manual;
  } else if (value == "pdf") {
    source = ItemSource::Pdf;
  } else if (value == "pkpass") {
    source = ItemSource::Pkpass;
  } else if (value == "image") {
    source = ItemSource::Image;
  } else if (value == "feed") {
    source = ItemSource::Feed;
  } else if (value == "synthetic") {
    source = ItemSource::Synthetic;
  } else {
    return Status::InvalidValue;
  }
  return Status::Ok;
}

Status parseAuthority(const ByteRange text, Authority& authority) {
  const std::string_view value = asView(text);
  if (value == "details") {
    authority = Authority::Details;
  } else if (value == "issuer-only") {
    authority = Authority::IssuerOnly;
  } else if (value == "conditional-static") {
    authority = Authority::ConditionalStatic;
  } else if (value == "pilot") {
    authority = Authority::Pilot;
  } else {
    return Status::InvalidValue;
  }
  return Status::Ok;
}

Status parseSensitivity(const ByteRange text, Sensitivity& sensitivity) {
  const std::string_view value = asView(text);
  if (value == "public") {
    sensitivity = Sensitivity::Public;
  } else if (value == "personal") {
    sensitivity = Sensitivity::Personal;
  } else if (value == "bearer") {
    sensitivity = Sensitivity::Bearer;
  } else {
    return Status::InvalidValue;
  }
  return Status::Ok;
}

Status parseItemStatus(const ByteRange text, ItemStatus& status) {
  const std::string_view value = asView(text);
  if (value == "available") {
    status = ItemStatus::Available;
  } else if (value == "unverified") {
    status = ItemStatus::Unverified;
  } else if (value == "withdrawn") {
    status = ItemStatus::Withdrawn;
  } else {
    return Status::InvalidValue;
  }
  return Status::Ok;
}

// Bundle-v1 section 4 kind/authority matrix; must stay in sync with the
// reference KIND_AUTHORITIES table.
bool kindAuthorityAllowed(const ItemKind kind, const Authority authority) {
  switch (kind) {
    case ItemKind::Synthetic:
      return authority == Authority::Details || authority == Authority::ConditionalStatic;
    case ItemKind::Itinerary:
    case ItemKind::BookLink:
      return authority == Authority::Details;
    case ItemKind::AppOnly:
    case ItemKind::Rotating:
    case ItemKind::Payer:
    case ItemKind::InterrailMobile:
      return authority == Authority::IssuerOnly;
    case ItemKind::BonusProof:
    case ItemKind::Voucher:
    case ItemKind::Request:
    case ItemKind::Boarding:
    case ItemKind::Event:
      return authority == Authority::Details || authority == Authority::ConditionalStatic;
    case ItemKind::PersonalId:
      return authority == Authority::ConditionalStatic || authority == Authority::Pilot;
    case ItemKind::Bc100Bound:
      return authority == Authority::IssuerOnly || authority == Authority::Pilot;
  }
  return false;
}

class ManifestParser {
 public:
  ManifestParser(const uint8_t* manifest, size_t manifestSize, const uint8_t* blob, size_t blobSize,
                 const bool verifyBlob = true)
      : cursor_(manifest, manifestSize), blob_(blob), blobSize_(blobSize), verifyBlob_(verifyBlob) {}

  Status parse(Manifest& manifest) { return parseRoot(manifest); }

 private:
  Status parseRoot(Manifest& manifest) {
    size_t count = 0;
    Status status = cursor_.readMap(count);
    if (status != Status::Ok) return status;
    if (count > 8) return Status::UnknownKey;

    uint32_t seen = 0;
    ByteRange previous{};
    bool hasPrevious = false;
    for (size_t i = 0; i < count; ++i) {
      ByteRange key;
      status = readKey(cursor_, previous, hasPrevious, key);
      if (status != Status::Ok) return status;

      if (keyIs(key, "v")) {
        seen |= 1U << 0;
        uint64_t version = 0;
        status = cursor_.readUint(version);
        if (status != Status::Ok) return status;
        if (version != 1) return Status::UnsupportedSchema;
        manifest.version = version;
      } else if (keyIs(key, "sender")) {
        seen |= 1U << 1;
        status = readId(cursor_, manifest.sender);
        if (status != Status::Ok) return status;
      } else if (keyIs(key, "recipient")) {
        seen |= 1U << 2;
        status = readId(cursor_, manifest.recipient);
        if (status != Status::Ok) return status;
      } else if (keyIs(key, "generation")) {
        seen |= 1U << 3;
        uint64_t generation = 0;
        status = cursor_.readUint(generation);
        if (status != Status::Ok) return status;
        if (generation == 0) return Status::InvalidValue;
        manifest.generation = generation;
      } else if (keyIs(key, "created")) {
        seen |= 1U << 4;
        status = cursor_.readInt(manifest.created);
        if (status != Status::Ok) return status;
      } else if (keyIs(key, "items")) {
        seen |= 1U << 5;
        status = parseItems(manifest);
        if (status != Status::Ok) return status;
      } else if (keyIs(key, "assets")) {
        seen |= 1U << 6;
        status = parseAssets(manifest);
        if (status != Status::Ok) return status;
      } else if (keyIs(key, "revoked")) {
        seen |= 1U << 7;
        status = parseRevoked(manifest);
        if (status != Status::Ok) return status;
      } else {
        return Status::UnknownKey;
      }
    }

    if (seen != 0xffU) return Status::MissingKey;
    return crossValidate(manifest);
  }

  Status parseItems(Manifest& manifest) {
    size_t count = 0;
    Status status = cursor_.readArray(count);
    if (status != Status::Ok) return status;
    if (count > BUNDLE_ITEM_LIMIT) return Status::TooManyItems;
    manifest.items.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      Item item;
      status = parseItem(item);
      if (status != Status::Ok) return status;
      for (const Item& existing : manifest.items) {
        if (existing.id == item.id) return Status::DuplicateItem;
      }
      manifest.items.push_back(std::move(item));
    }
    return Status::Ok;
  }

  Status parseItem(Item& item) {
    size_t count = 0;
    Status status = cursor_.readMap(count);
    if (status != Status::Ok) return status;
    if (count > 15) return Status::UnknownKey;

    uint32_t seen = 0;
    ByteRange previous{};
    bool hasPrevious = false;
    for (size_t i = 0; i < count; ++i) {
      ByteRange key;
      status = readKey(cursor_, previous, hasPrevious, key);
      if (status != Status::Ok) return status;

      if (keyIs(key, "id")) {
        seen |= 1U << 0;
        status = readId(cursor_, item.id);
      } else if (keyIs(key, "rev")) {
        seen |= 1U << 1;
        status = cursor_.readUint(item.rev);
        if (status == Status::Ok && item.rev == 0) return Status::InvalidValue;
      } else if (keyIs(key, "kind")) {
        seen |= 1U << 2;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) status = parseKind(text, item.kind);
      } else if (keyIs(key, "source")) {
        seen |= 1U << 3;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) status = parseSource(text, item.source);
      } else if (keyIs(key, "authority")) {
        seen |= 1U << 4;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) status = parseAuthority(text, item.authority);
      } else if (keyIs(key, "sensitivity")) {
        seen |= 1U << 5;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) status = parseSensitivity(text, item.sensitivity);
      } else if (keyIs(key, "status")) {
        seen |= 1U << 6;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) status = parseItemStatus(text, item.status);
      } else if (keyIs(key, "checked")) {
        seen |= 1U << 7;
        status = cursor_.readInt(item.checked);
      } else if (keyIs(key, "start")) {
        seen |= 1U << 8;
        status = readOptionalTime(item.hasStart, item.start);
      } else if (keyIs(key, "end")) {
        seen |= 1U << 9;
        status = readOptionalTime(item.hasEnd, item.end);
      } else if (keyIs(key, "refreshBy")) {
        seen |= 1U << 10;
        status = readOptionalTime(item.hasRefreshBy, item.refreshBy);
      } else if (keyIs(key, "leg")) {
        seen |= 1U << 11;
        status = readOptionalId(cursor_, item.hasLeg, item.leg);
      } else if (keyIs(key, "label")) {
        seen |= 1U << 12;
        ByteRange text;
        status = cursor_.readText(text);
        if (status == Status::Ok) {
          if (text.size == 0) return Status::InvalidValue;
          item.label.assign(reinterpret_cast<const char*>(text.data), text.size);
        }
      } else if (keyIs(key, "views")) {
        seen |= 1U << 13;
        status = parseViews(item.views);
      } else if (keyIs(key, "reviewed")) {
        seen |= 1U << 14;
        status = cursor_.readBool(item.reviewed);
      } else {
        return Status::UnknownKey;
      }
      if (status != Status::Ok) return status;
    }

    if (seen != 0x7fffU) return Status::MissingKey;
    if (item.kind == ItemKind::Payer) return Status::ForbiddenKind;
    if (!kindAuthorityAllowed(item.kind, item.authority)) return Status::PolicyViolation;
    if (item.hasStart && item.hasEnd && item.start > item.end) return Status::InvalidValue;
    return Status::Ok;
  }

  Status readOptionalTime(bool& present, int64_t& value) {
    Head head;
    Status status = cursor_.readHead(head);
    if (status != Status::Ok) return status;
    if (head.major == MAJOR_SIMPLE) {
      if (head.argument == SIMPLE_NULL) {
        present = false;
        return Status::Ok;
      }
      return Status::InvalidValue;
    }
    if (head.argument > MAX_INT64) return Status::InvalidValue;
    if (head.major == MAJOR_UINT) {
      value = static_cast<int64_t>(head.argument);
      present = true;
      return Status::Ok;
    }
    if (head.major == MAJOR_NINT) {
      value = -1 - static_cast<int64_t>(head.argument);
      present = true;
      return Status::Ok;
    }
    return Status::InvalidValue;
  }

  Status parseViews(std::vector<BundleId>& views) {
    size_t count = 0;
    Status status = cursor_.readArray(count);
    if (status != Status::Ok) return status;
    if (count == 0) return Status::InvalidValue;
    if (count > BUNDLE_VIEW_LIMIT) return Status::TooManyViews;
    views.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      BundleId view{};
      status = readId(cursor_, view);
      if (status != Status::Ok) return status;
      for (const BundleId& existing : views) {
        if (existing == view) return Status::DuplicateView;
      }
      views.push_back(view);
    }
    return Status::Ok;
  }

  Status parseAssets(Manifest& manifest) {
    size_t count = 0;
    Status status = cursor_.readArray(count);
    if (status != Status::Ok) return status;
    if (count > BUNDLE_ASSET_LIMIT) return Status::TooManyAssets;
    manifest.assets.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      Asset asset;
      status = parseAsset(asset);
      if (status != Status::Ok) return status;
      for (const Asset& existing : manifest.assets) {
        if (existing.id == asset.id) return Status::DuplicateAsset;
      }
      manifest.assets.push_back(std::move(asset));
    }
    if (verifyBlob_ && assetOffset_ != blobSize_) return Status::TrailingAssetBytes;
    return Status::Ok;
  }

  Status parseAsset(Asset& asset) {
    size_t count = 0;
    Status status = cursor_.readMap(count);
    if (status != Status::Ok) return status;
    if (count > 7) return Status::UnknownKey;

    uint32_t seen = 0;
    ByteRange previous{};
    bool hasPrevious = false;
    ByteRange roleText{};
    uint64_t width = 0;
    uint64_t height = 0;
    bool hasWidth = false;
    bool hasHeight = false;
    uint64_t size = 0;
    BundleDigest digest{};

    for (size_t i = 0; i < count; ++i) {
      ByteRange key;
      status = readKey(cursor_, previous, hasPrevious, key);
      if (status != Status::Ok) return status;

      if (keyIs(key, "id")) {
        seen |= 1U << 0;
        status = readId(cursor_, asset.id);
      } else if (keyIs(key, "owner")) {
        seen |= 1U << 1;
        status = readId(cursor_, asset.owner);
      } else if (keyIs(key, "role")) {
        seen |= 1U << 2;
        status = cursor_.readText(roleText);
      } else if (keyIs(key, "width")) {
        seen |= 1U << 3;
        bool present = false;
        status = cursor_.readOptionalUint(present, width);
        if (status == Status::Ok) hasWidth = present;
      } else if (keyIs(key, "height")) {
        seen |= 1U << 4;
        bool present = false;
        status = cursor_.readOptionalUint(present, height);
        if (status == Status::Ok) hasHeight = present;
      } else if (keyIs(key, "size")) {
        seen |= 1U << 5;
        status = cursor_.readUint(size);
      } else if (keyIs(key, "sha256")) {
        seen |= 1U << 6;
        status = readDigest(cursor_, digest);
      } else {
        return Status::UnknownKey;
      }
      if (status != Status::Ok) return status;
    }

    if (seen != 0x7fU) return Status::MissingKey;
    status = parseRole(roleText, asset.role);
    if (status != Status::Ok) return status;

    if (size > BUNDLE_TRANSFER_LIMIT) return Status::InvalidAsset;
    asset.declaredSize = static_cast<uint32_t>(size);
    asset.sha256 = digest;

    if (verifyBlob_) {
      if (size > static_cast<uint64_t>(blobSize_ - assetOffset_)) return Status::AssetSizeMismatch;
      asset.data = {blob_ + assetOffset_, static_cast<size_t>(size)};
      assetOffset_ += asset.data.size;

      const Sha256Digest actualDigest = sha256(asset.data);
      if (actualDigest != digest) return Status::AssetDigestMismatch;
    }

    if (asset.role == AssetRole::Symbol) {
      if (!hasWidth || !hasHeight) return Status::InvalidAsset;
      const bool validGeometry = (width == 480 && height == 800) || (width == 800 && height == 480);
      if (!validGeometry) return Status::InvalidAsset;
      if (size != BUNDLE_FRAME_BYTES) return Status::InvalidAsset;
      if (verifyBlob_) {
        bool nonBlank = false;
        for (size_t i = 0; i < asset.data.size; ++i) {
          if (asset.data.data[i] != 0) {
            nonBlank = true;
            break;
          }
        }
        if (!nonBlank) return Status::BlankFrame;
      }
      asset.hasDimensions = true;
      asset.width = static_cast<uint32_t>(width);
      asset.height = static_cast<uint32_t>(height);
    } else {
      if (hasWidth || hasHeight) return Status::InvalidAsset;
      if (verifyBlob_ && !isUtf8(asset.data.data, asset.data.size)) return Status::InvalidUtf8;
      asset.hasDimensions = false;
    }
    return Status::Ok;
  }

  Status parseRevoked(Manifest& manifest) {
    size_t count = 0;
    Status status = cursor_.readArray(count);
    if (status != Status::Ok) return status;
    if (count > BUNDLE_REVOCATION_LIMIT) return Status::TooManyRevocations;
    manifest.revoked.reserve(count);
    for (size_t i = 0; i < count; ++i) {
      Revocation revocation;
      status = parseRevocation(revocation);
      if (status != Status::Ok) return status;
      for (const Revocation& existing : manifest.revoked) {
        if (existing.id == revocation.id) return Status::DuplicateRevocation;
      }
      manifest.revoked.push_back(revocation);
    }
    return Status::Ok;
  }

  Status parseRevocation(Revocation& revocation) {
    size_t count = 0;
    Status status = cursor_.readMap(count);
    if (status != Status::Ok) return status;
    if (count > 2) return Status::UnknownKey;

    uint32_t seen = 0;
    ByteRange previous{};
    bool hasPrevious = false;
    for (size_t i = 0; i < count; ++i) {
      ByteRange key;
      status = readKey(cursor_, previous, hasPrevious, key);
      if (status != Status::Ok) return status;
      if (keyIs(key, "id")) {
        seen |= 1U << 0;
        status = readId(cursor_, revocation.id);
      } else if (keyIs(key, "rev")) {
        seen |= 1U << 1;
        status = cursor_.readUint(revocation.rev);
      } else {
        return Status::UnknownKey;
      }
      if (status != Status::Ok) return status;
    }
    if (seen != 0x3U) return Status::MissingKey;
    if (revocation.rev == 0) return Status::InvalidValue;
    return Status::Ok;
  }

  static size_t findAssetIndex(const Manifest& manifest, const BundleId& id) {
    for (size_t i = 0; i < manifest.assets.size(); ++i) {
      if (manifest.assets[i].id == id) return i;
    }
    return manifest.assets.size();
  }

  static Status checkSymbolPolicy(const Item& item) {
    if (item.status == ItemStatus::Withdrawn) return Status::PolicyViolation;
    if (!item.reviewed) return Status::PolicyViolation;
    if (item.authority != Authority::ConditionalStatic && item.authority != Authority::Pilot) {
      return Status::PolicyViolation;
    }
    switch (item.kind) {
      case ItemKind::Itinerary:
      case ItemKind::BookLink:
      case ItemKind::AppOnly:
      case ItemKind::Rotating:
      case ItemKind::InterrailMobile:
      case ItemKind::BonusProof:
      case ItemKind::Request:
        return Status::PolicyViolation;
      case ItemKind::Bc100Bound:
        if (item.authority != Authority::Pilot) return Status::PolicyViolation;
        break;
      case ItemKind::Boarding:
      case ItemKind::Event:
        if (item.authority != Authority::ConditionalStatic) return Status::PolicyViolation;
        break;
      case ItemKind::Voucher:
      case ItemKind::Synthetic:
        if (item.authority != Authority::ConditionalStatic) return Status::PolicyViolation;
        break;
      default:
        break;
    }
    const bool sensitivityAllowed = item.sensitivity == Sensitivity::Personal ||
                                    item.sensitivity == Sensitivity::Bearer ||
                                    (item.kind == ItemKind::Synthetic && item.sensitivity == Sensitivity::Public);
    if (!sensitivityAllowed) return Status::PolicyViolation;
    return Status::Ok;
  }

  static Status crossValidate(Manifest& manifest) {
    std::vector<uint8_t> referenced(manifest.assets.size(), 0);
    for (const Item& item : manifest.items) {
      bool hasSymbol = false;
      for (const BundleId& view : item.views) {
        const size_t index = findAssetIndex(manifest, view);
        if (index == manifest.assets.size()) return Status::MissingAsset;
        const Asset& asset = manifest.assets[index];
        if (!(asset.owner == item.id)) return Status::AssetOwnerMismatch;
        referenced[index] = 1;
        if (asset.role == AssetRole::Symbol) hasSymbol = true;
      }
      if (hasSymbol) {
        const Status status = checkSymbolPolicy(item);
        if (status != Status::Ok) return status;
      }
    }
    for (const uint8_t used : referenced) {
      if (used == 0) return Status::OrphanAsset;
    }
    for (const Revocation& revocation : manifest.revoked) {
      for (const Item& item : manifest.items) {
        if (item.id == revocation.id) return Status::RevokedItemPresent;
      }
    }
    return Status::Ok;
  }

  Cursor cursor_;
  const uint8_t* blob_;
  size_t blobSize_;
  bool verifyBlob_;
  size_t assetOffset_ = 0;
};

}  // namespace

const char* statusName(const Status status) {
  switch (status) {
    case Status::Ok:
      return "ok";
    case Status::InvalidArgument:
      return "invalid-argument";
    case Status::Truncated:
      return "truncated";
    case Status::BadMagic:
      return "bad-magic";
    case Status::BadManifestLength:
      return "bad-manifest-length";
    case Status::TransferTooLarge:
      return "transfer-too-large";
    case Status::AuthenticationFailed:
      return "authentication-failed";
    case Status::MalformedCbor:
      return "malformed-cbor";
    case Status::IndefiniteLength:
      return "indefinite-length";
    case Status::NonCanonicalCbor:
      return "non-canonical-cbor";
    case Status::NonCanonicalMapOrder:
      return "non-canonical-map-order";
    case Status::DuplicateKey:
      return "duplicate-key";
    case Status::InvalidKeyType:
      return "invalid-key-type";
    case Status::UnknownKey:
      return "unknown-key";
    case Status::MissingKey:
      return "missing-key";
    case Status::NestingTooDeep:
      return "nesting-too-deep";
    case Status::TrailingBytes:
      return "trailing-bytes";
    case Status::InvalidUtf8:
      return "invalid-utf8";
    case Status::StringTooLong:
      return "string-too-long";
    case Status::InvalidValue:
      return "invalid-value";
    case Status::UnsupportedSchema:
      return "unsupported-schema";
    case Status::TooManyItems:
      return "too-many-items";
    case Status::TooManyAssets:
      return "too-many-assets";
    case Status::TooManyRevocations:
      return "too-many-revocations";
    case Status::TooManyViews:
      return "too-many-views";
    case Status::TooManyContainerItems:
      return "too-many-container-items";
    case Status::DuplicateItem:
      return "duplicate-item";
    case Status::DuplicateAsset:
      return "duplicate-asset";
    case Status::DuplicateView:
      return "duplicate-view";
    case Status::AssetSizeMismatch:
      return "asset-size-mismatch";
    case Status::TrailingAssetBytes:
      return "trailing-asset-bytes";
    case Status::AssetDigestMismatch:
      return "asset-digest-mismatch";
    case Status::InvalidAsset:
      return "invalid-asset";
    case Status::BlankFrame:
      return "blank-frame";
    case Status::AssetOwnerMismatch:
      return "asset-owner-mismatch";
    case Status::MissingAsset:
      return "missing-asset";
    case Status::OrphanAsset:
      return "orphan-asset";
    case Status::DuplicateRevocation:
      return "duplicate-revocation";
    case Status::RevokedItemPresent:
      return "revoked-item-present";
    case Status::ForbiddenKind:
      return "forbidden-kind";
    case Status::PolicyViolation:
      return "policy-violation";
  }
  return "unknown";
}

Status parseBundle(const ByteRange bundle, const ByteRange key, Manifest& out) {
  out = Manifest{};
  if (!validRange(bundle) || !validRange(key)) return Status::InvalidArgument;
  if (bundle.size < ENVELOPE_PREFIX_SIZE + AUTH_TAG_SIZE) return Status::Truncated;
  if (std::memcmp(bundle.data, BUNDLE_MAGIC, sizeof(BUNDLE_MAGIC)) != 0) return Status::BadMagic;

  const uint8_t* const manifestLengthBytes = bundle.data + sizeof(BUNDLE_MAGIC);
  const uint32_t manifestLength = readBigEndian32(manifestLengthBytes);
  if (manifestLength == 0 || manifestLength > BUNDLE_MANIFEST_LIMIT) return Status::BadManifestLength;

  const size_t bodyLength = bundle.size - ENVELOPE_PREFIX_SIZE - AUTH_TAG_SIZE;
  if (bodyLength > BUNDLE_TRANSFER_LIMIT) return Status::TransferTooLarge;
  if (bodyLength < manifestLength) return Status::Truncated;

  const uint8_t* const manifest = manifestLengthBytes + 4;
  const size_t blobLength = bodyLength - manifestLength;
  const ByteRange authParts[] = {
      {AUTH_PREFIX, sizeof(AUTH_PREFIX)},
      {manifestLengthBytes, 4},
      {manifest, manifestLength},
      {manifest + manifestLength, blobLength},
  };
  Sha256Digest expectedTag{};
  hmacSha256(key, authParts, sizeof(authParts) / sizeof(authParts[0]), expectedTag);
  const uint8_t* const tag = bundle.data + bundle.size - AUTH_TAG_SIZE;
  if (!constantTimeEqual(expectedTag.data(), tag, AUTH_TAG_SIZE)) return Status::AuthenticationFailed;

  Status status = scanCanonicalCbor(manifest, manifestLength);
  if (status != Status::Ok) return status;

  Manifest parsed;
  ManifestParser parser(manifest, manifestLength, manifest + manifestLength, blobLength);
  status = parser.parse(parsed);
  if (status != Status::Ok) return status;

  out = std::move(parsed);
  return Status::Ok;
}

Status parseManifest(const ByteRange manifest, Manifest& out) {
  out = Manifest{};
  if (!validRange(manifest)) return Status::InvalidArgument;
  Status status = scanCanonicalCbor(manifest.data, manifest.size);
  if (status != Status::Ok) return status;

  Manifest parsed;
  ManifestParser parser(manifest.data, manifest.size, nullptr, 0, false);
  status = parser.parse(parsed);
  if (status != Status::Ok) return status;

  uint64_t total = manifest.size;
  for (const Asset& asset : parsed.assets) total += asset.declaredSize;
  if (total > BUNDLE_TRANSFER_LIMIT) return Status::TransferTooLarge;

  out = std::move(parsed);
  return Status::Ok;
}

}  // namespace travelcore
