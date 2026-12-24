#pragma once

#include <cstdint>
#include <string_view>

#include "BundleV1.h"

namespace travelcore {

// Reader admission policy for bundle-v1 content. The decoder returns raw
// manifest text; only text and items that pass these checks reach a renderer.
bool textAllowedForReader(std::string_view text);

// Trusted wall-clock snapshot for display admission. `trusted == false` means
// the reader has no trustworthy time (cold boot, rollback, no sync); validity
// and freshness checks fail closed. Synthetic public fixtures are explicitly
// exempt so the reference test pattern remains displayable without a clock.
struct ReaderTimePolicy {
  bool trusted = false;
  int64_t now = 0;
};

// True when the item carries validity/freshness semantics that must not be
// evaluated without a trusted clock. Synthetic public fixtures are the explicit
// exception; local text-only itinerary/book-link items without times are also
// time-independent.
bool itemRequiresTrustedTime(const Item& item);

// Unsupported items (phone-only, rotating, payer, bound mobile passes and
// personal IDs without a local consent store) are omitted silently. Items that
// require trusted time are omitted while the clock is unknown, before start,
// after end, or past refreshBy.
bool itemEligibleForReader(const Item& item, const ReaderTimePolicy& time = {});
bool symbolEligibleForReader(const Item& item, const ReaderTimePolicy& time = {});

// Largest integer scale that fits the frame into the logical screen, or 0 when
// even 1x does not fit.
int integerScaleForFrame(uint32_t frameWidth, uint32_t frameHeight, int screenWidth, int screenHeight);

}  // namespace travelcore
