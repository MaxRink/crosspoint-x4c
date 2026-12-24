#include "FeatureFlags.h"

#if CROSSPOINT_TRAVEL_VIEW

#include "HalTravelStoreFs.h"

#include <HalStorage.h>

#include <cstddef>
#include <cstdint>

namespace {

class HalStoreFile final : public travelcore::StoreFile {
 public:
  HalStoreFile(HalFile&& file, const bool writable) : file_(std::move(file)), writable_(writable) {}

  uint64_t size() override { return file_.fileSize64(); }

  int read(uint8_t* buffer, const size_t length) override { return file_.read(buffer, length); }

  bool write(const uint8_t* data, const size_t length) override {
    if (!writable_) return false;
    return file_.write(data, length) == length;
  }

  bool seek(const uint64_t offset) override {
    if (offset > static_cast<uint64_t>(SIZE_MAX)) return false;
    return file_.seek(static_cast<size_t>(offset));
  }

  bool flush() override { return file_.sync(); }

  bool close() override { return file_.close(); }

 private:
  HalFile file_;
  bool writable_ = false;
};

}  // namespace

bool HalTravelStoreFs::exists(const std::string& path) { return Storage.exists(path.c_str()); }

bool HalTravelStoreFs::makeDirs(const std::string& path) {
  if (Storage.exists(path.c_str())) return true;
  return Storage.mkdir(path.c_str(), true);
}

bool HalTravelStoreFs::remove(const std::string& path) {
  if (!Storage.exists(path.c_str())) return true;
  return Storage.remove(path.c_str());
}

bool HalTravelStoreFs::removeTree(const std::string& path) {
  if (!Storage.exists(path.c_str())) return true;
  return Storage.removeDir(path.c_str());
}

bool HalTravelStoreFs::replaceFile(const std::string& tmpPath, const std::string& path) {
  return Storage.replaceFile(tmpPath.c_str(), path.c_str());
}

std::vector<std::string> HalTravelStoreFs::listDir(const std::string& path) {
  std::vector<std::string> entries;
  HalFile dir = Storage.open(path.c_str());
  if (!dir || !dir.isDirectory()) {
    if (dir.isOpen()) dir.close();
    return entries;
  }
  dir.rewindDirectory();
  for (HalFile entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (!entry.isDirectory()) {
      char name[256];
      const size_t length = entry.getName(name, sizeof(name));
      if (length > 0) entries.emplace_back(name, length);
    }
    entry.close();
  }
  dir.close();
  return entries;
}

std::unique_ptr<travelcore::StoreFile> HalTravelStoreFs::openRead(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead("TRV", path.c_str(), file)) return nullptr;
  return std::make_unique<HalStoreFile>(std::move(file), false);
}

std::unique_ptr<travelcore::StoreFile> HalTravelStoreFs::openWrite(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForWrite("TRV", path.c_str(), file)) return nullptr;
  return std::make_unique<HalStoreFile>(std::move(file), true);
}

#endif
