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
      : Activity("Travel", renderer, mappedInput),
        bundlePath(defaultBundlePath()),
        fixtureOverride(hasFixtureOverride()) {}

  void onEnter() override;
  void onExit() override;
  void prepareForSleep() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool isPrivateDisplay() const override { return true; }

 private:
  enum class LoadState { Failed, NoDisplayableItem, Ready };
  enum class View { Details, Symbol };

  static std::string defaultBundlePath();
  static bool hasFixtureOverride();
  void clearTransientData();
  void loadBundle();
  void renderMessage();
  void renderDetails();
  void renderSymbol();

  std::string bundlePath;
  bool fixtureOverride = false;
  uint8_t savedOrientation = 0;
  std::unique_ptr<uint8_t[]> symbolBytes;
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
