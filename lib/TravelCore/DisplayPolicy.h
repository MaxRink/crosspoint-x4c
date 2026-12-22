#pragma once

#include <cstdint>
#include <string_view>

#include "BundleV1.h"

namespace travelcore {

// Reader admission policy for bundle-v1 content. The decoder returns raw
// manifest text; only text and items that pass these checks reach a renderer.
bool textAllowedForReader(std::string_view text);

// Unsupported items (phone-only, rotating, payer, bound mobile passes and
// personal IDs without a local consent store) are omitted silently.
bool itemEligibleForReader(const Item& item);

// Static symbol views require a reviewed conditional-static item whose kind
// allows a persistent static symbol; bound pilot ID consent is out of scope.
bool symbolEligibleForReader(const Item& item);

// Largest integer scale that fits the frame into the logical screen, or 0 when
// even 1x does not fit.
int integerScaleForFrame(uint32_t frameWidth, uint32_t frameHeight, int screenWidth, int screenHeight);

}  // namespace travelcore
