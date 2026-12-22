#pragma once

#include <cstddef>
#include <cstdint>

namespace travelcore {

// Borrowed bytes. The owner must outlive every value that stores the range.
struct ByteRange {
  const uint8_t* data = nullptr;
  size_t size = 0;
};

}  // namespace travelcore
