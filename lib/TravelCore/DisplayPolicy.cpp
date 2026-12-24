#include "DisplayPolicy.h"

#include <algorithm>
#include <cstddef>

namespace travelcore {
namespace {

bool isAsciiAlnum(const char value) {
  return (value >= '0' && value <= '9') || (value >= 'A' && value <= 'Z') || (value >= 'a' && value <= 'z');
}

char asciiLower(const char value) {
  return (value >= 'A' && value <= 'Z') ? static_cast<char>(value - 'A' + 'a') : value;
}

bool wordEquals(const std::string_view word, const char* const lower) {
  size_t index = 0;
  while (lower[index] != '\0') {
    if (index >= word.size() || asciiLower(word[index]) != lower[index]) return false;
    ++index;
  }
  return index == word.size();
}

// Deliberately conservative: a word match anywhere blocks the whole text
// rather than trying to classify surrounding grammar.
bool isActionPromptWord(const std::string_view word) {
  static constexpr const char* BLOCKED[] = {
      "phone", "smartphone", "mobile", "app", "apps", "application", "official", "original", "download", "install",
  };
  for (const char* const blocked : BLOCKED) {
    if (wordEquals(word, blocked)) return true;
  }
  return false;
}

}  // namespace

bool textAllowedForReader(const std::string_view text) {
  size_t index = 0;
  while (index < text.size()) {
    while (index < text.size() && !isAsciiAlnum(text[index])) ++index;
    const size_t start = index;
    while (index < text.size() && isAsciiAlnum(text[index])) ++index;
    if (index == start) break;
    if (isActionPromptWord(text.substr(start, index - start))) return false;
  }
  return true;
}

bool itemRequiresTrustedTime(const Item& item) {
  // Explicit synthetic public test fixture exemption.
  if (item.kind == ItemKind::Synthetic && item.sensitivity == Sensitivity::Public) return false;
  if (item.hasStart || item.hasEnd || item.hasRefreshBy) return true;
  switch (item.kind) {
    case ItemKind::Itinerary:
    case ItemKind::BookLink:
      return false;
    default:
      return true;
  }
}

bool itemEligibleForReader(const Item& item, const ReaderTimePolicy& time) {
  if (item.status != ItemStatus::Available) return false;
  switch (item.kind) {
    case ItemKind::AppOnly:
    case ItemKind::Rotating:
    case ItemKind::Payer:
    case ItemKind::InterrailMobile:
    case ItemKind::Bc100Bound:
    case ItemKind::PersonalId:
      return false;
    default:
      break;
  }
  if (itemRequiresTrustedTime(item)) {
    if (!time.trusted) return false;
    if (item.hasStart && time.now < item.start) return false;
    if (item.hasEnd && time.now > item.end) return false;
    if (item.hasRefreshBy && time.now > item.refreshBy) return false;
  }
  return true;
}

bool symbolEligibleForReader(const Item& item, const ReaderTimePolicy& time) {
  if (!itemEligibleForReader(item, time) || !item.reviewed || item.authority != Authority::ConditionalStatic) {
    return false;
  }
  switch (item.kind) {
    case ItemKind::Voucher:
    case ItemKind::Boarding:
    case ItemKind::Event:
    case ItemKind::Synthetic:
      return true;
    default:
      return false;
  }
}

int integerScaleForFrame(const uint32_t frameWidth, const uint32_t frameHeight, const int screenWidth,
                         const int screenHeight) {
  if (frameWidth == 0 || frameHeight == 0 || screenWidth <= 0 || screenHeight <= 0) return 0;
  const int scale = std::min(screenWidth / static_cast<int>(frameWidth), screenHeight / static_cast<int>(frameHeight));
  return scale >= 1 ? scale : 0;
}

}  // namespace travelcore
