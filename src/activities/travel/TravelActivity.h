#pragma once

#include "FeatureFlags.h"

#if CROSSPOINT_TRAVEL_VIEW

#include <cstdint>
#include <memory>
#include <string>

#include "BundleV1.h"
#include "activities/Activity.h"

class TravelActivity final : public Activity {
 public:
  explicit TravelActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Travel", renderer, mappedInput), bundlePath(defaultBundlePath()) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  enum class LoadState { Failed, NoDisplayableItem, Ready };
  enum class View { Details, Symbol };

  static std::string defaultBundlePath();
  void loadBundle();
  void renderMessage();
  void renderDetails();
  void renderSymbol();

  std::string bundlePath;
  std::unique_ptr<uint8_t[]> bundleBytes;
  travelcore::Manifest manifest;
  LoadState loadState = LoadState::Failed;
  View view = View::Details;
  std::string label;
  std::string detailsText;
  travelcore::ByteRange symbolData{};
  uint32_t symbolWidth = 0;
  uint32_t symbolHeight = 0;
  bool hasDetails = false;
  bool hasSymbol = false;
};

#endif
