#pragma once

#include "FeatureFlags.h"

#if CROSSPOINT_TRAVEL_VIEW

#include <memory>
#include <string>
#include <vector>

#include "TravelStore.h"

// HalStorage-backed StoreFs used by the device/simulator travel store.
class HalTravelStoreFs final : public travelcore::StoreFs {
 public:
  bool exists(const std::string& path) override;
  bool makeDirs(const std::string& path) override;
  bool remove(const std::string& path) override;
  bool removeTree(const std::string& path) override;
  bool replaceFile(const std::string& tmpPath, const std::string& path) override;
  std::vector<std::string> listDir(const std::string& path) override;
  std::unique_ptr<travelcore::StoreFile> openRead(const std::string& path) override;
  std::unique_ptr<travelcore::StoreFile> openWrite(const std::string& path) override;
};

#endif
