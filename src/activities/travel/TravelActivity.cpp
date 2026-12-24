#include "FeatureFlags.h"

#if CROSSPOINT_TRAVEL_VIEW

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <TrustedTime.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "DisplayPolicy.h"
#include "HalTravelStoreFs.h"
#include "MappedInputManager.h"
#include "TravelActivity.h"
#include "TravelStore.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

#ifdef SIMULATOR
constexpr char DEFAULT_BUNDLE_PATH[] = "/travel/synthetic-g1.x4ct";
// Public reference-kit test key from x4c-travel/fixtures/keys/synthetic.json.
// Synthetic simulator fixtures only; never compiled into device builds and
// never used for private content.
constexpr std::array<uint8_t, 32> SYNTHETIC_TEST_KEY = {
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
};

travelcore::ReaderTimePolicy currentReaderTimePolicy() {
  travelcore::ReaderTimePolicy time;
  time.now = trustedtime::trustedNow();
  time.trusted = time.now != 0;
  return time;
}
#endif

// Details text is laid out synchronously on the render task; longer assets are
// omitted in this slice rather than copied into a second large buffer.
constexpr size_t MAX_DISPLAY_TEXT_BYTES = 4096;

bool textAllowed(const travelcore::ByteRange data) {
  if (data.size == 0) return true;
  return travelcore::textAllowedForReader(std::string_view(reinterpret_cast<const char*>(data.data), data.size));
}

const travelcore::Asset* findAsset(const travelcore::Manifest& manifest, const travelcore::BundleId& id,
                                   size_t* indexOut = nullptr) {
  for (size_t i = 0; i < manifest.assets.size(); ++i) {
    if (manifest.assets[i].id == id) {
      if (indexOut != nullptr) *indexOut = i;
      return &manifest.assets[i];
    }
  }
  return nullptr;
}

void drawWrappedDetails(const GfxRenderer& renderer, const std::string& text, const int x, const int y,
                        const int maxWidth, const int maxY) {
  const int lineHeight = renderer.getLineHeight(UI_10_FONT_ID);
  size_t start = 0;
  int lineY = y;
  while (start <= text.size()) {
    const size_t end = text.find('\n', start);
    std::string paragraph = text.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (!paragraph.empty() && paragraph.back() == '\r') paragraph.pop_back();

    const int remainingLines = maxY > lineY ? (maxY - lineY) / lineHeight : 0;
    if (remainingLines <= 0) break;
    if (paragraph.empty()) {
      lineY += lineHeight;
    } else {
      const auto lines = renderer.wrappedText(UI_10_FONT_ID, paragraph.c_str(), maxWidth, remainingLines);
      for (const std::string& line : lines) {
        renderer.drawText(UI_10_FONT_ID, x, lineY, line.c_str());
        lineY += lineHeight;
      }
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
}

}  // namespace

std::string TravelActivity::defaultBundlePath() {
#ifdef SIMULATOR
  if (const char* overridePath = std::getenv("CROSSPOINT_SIM_TRAVEL_BUNDLE");
      overridePath != nullptr && overridePath[0] != '\0') {
    return overridePath;
  }
  return DEFAULT_BUNDLE_PATH;
#else
  return {};
#endif
}

bool TravelActivity::hasFixtureOverride() {
#ifdef SIMULATOR
  const char* overridePath = std::getenv("CROSSPOINT_SIM_TRAVEL_BUNDLE");
  return overridePath != nullptr && overridePath[0] != '\0';
#else
  return false;
#endif
}

void TravelActivity::clearTransientData() {
  if (symbolBytes) {
    std::memset(symbolBytes.get(), 0, travelcore::BUNDLE_FRAME_BYTES);
    symbolBytes.reset();
  }
  symbolData = {};
  std::fill(label.begin(), label.end(), '\0');
  label.clear();
  std::fill(detailsText.begin(), detailsText.end(), '\0');
  detailsText.clear();
  symbolWidth = 0;
  symbolHeight = 0;
  hasDetails = false;
  hasSymbol = false;
}

void TravelActivity::onEnter() {
  Activity::onEnter();
  savedOrientation = static_cast<uint8_t>(renderer.getOrientation());
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  loadBundle();
  view = (hasDetails || !label.empty()) ? View::Details : View::Symbol;
  requestUpdate();
}

void TravelActivity::prepareForSleep() {
  // Drop and wipe transient card content before plugin/network sleep work.
  // Sleep proceeds to SleepActivity, which renders a neutral frame.
  clearTransientData();
  renderer.clearScreen();
}

void TravelActivity::onExit() {
  Activity::onExit();
  clearTransientData();
  renderer.setOrientation(static_cast<GfxRenderer::Orientation>(savedOrientation));
  // Do not leave private card pixels in the shared framebuffer for the next
  // activity or a sleep/screenshot path racing the repaint.
  renderer.clearScreen();
}

void TravelActivity::loadBundle() {
  clearTransientData();
  loadState = LoadState::Failed;

#ifdef SIMULATOR
  HalTravelStoreFs storeFs;
  travelcore::TravelStore store(storeFs);
  const travelcore::ByteRange key{SYNTHETIC_TEST_KEY.data(), SYNTHETIC_TEST_KEY.size()};
  const travelcore::ReaderTimePolicy timePolicy = currentReaderTimePolicy();

  auto loadFromManifest = [this, timePolicy](const travelcore::Manifest& source, auto&& readAsset) {
    bool foundDisplayable = false;
    for (const travelcore::Item& item : source.items) {
      if (!travelcore::itemEligibleForReader(item, timePolicy)) continue;

      std::string candidateLabel;
      if (travelcore::textAllowedForReader(item.label)) candidateLabel = item.label;
      std::string candidateDetails;
      bool candidateHasDetails = false;
      std::unique_ptr<uint8_t[]> candidateSymbolBytes;
      uint32_t candidateSymbolWidth = 0;
      uint32_t candidateSymbolHeight = 0;
      bool candidateHasSymbol = false;

      for (const travelcore::BundleId& viewId : item.views) {
        size_t assetIndex = 0;
        const travelcore::Asset* asset = findAsset(source, viewId, &assetIndex);
        if (asset == nullptr || !(asset->owner == item.id)) continue;

        if (asset->role == travelcore::AssetRole::Details) {
          if (candidateHasDetails || asset->declaredSize == 0 || asset->declaredSize > MAX_DISPLAY_TEXT_BYTES) {
            continue;
          }
          std::string candidate(asset->declaredSize, '\0');
          if (!readAsset(assetIndex, reinterpret_cast<uint8_t*>(candidate.data()), candidate.size())) continue;
          if (!textAllowed({reinterpret_cast<const uint8_t*>(candidate.data()), candidate.size()})) continue;
          candidateDetails = std::move(candidate);
          candidateHasDetails = true;
        } else if (asset->role == travelcore::AssetRole::Symbol) {
          if (candidateHasSymbol || !travelcore::symbolEligibleForReader(item, timePolicy) ||
              asset->declaredSize != travelcore::BUNDLE_FRAME_BYTES || !asset->hasDimensions) {
            continue;
          }
          if (travelcore::integerScaleForFrame(asset->width, asset->height, renderer.getScreenWidth(),
                                               renderer.getScreenHeight()) == 0) {
            LOG_ERR("TRVL", "symbol frame does not fit");
            continue;
          }
          auto bytes = makeUniqueNoThrow<uint8_t[]>(travelcore::BUNDLE_FRAME_BYTES);
          if (!bytes) {
            LOG_ERR("TRVL", "OOM: symbol buffer");
            continue;
          }
          if (!readAsset(assetIndex, bytes.get(), travelcore::BUNDLE_FRAME_BYTES)) continue;
          candidateSymbolBytes = std::move(bytes);
          candidateSymbolWidth = asset->width;
          candidateSymbolHeight = asset->height;
          candidateHasSymbol = true;
        }
      }

      if (candidateLabel.empty() && !candidateHasDetails && !candidateHasSymbol) continue;
      label = std::move(candidateLabel);
      detailsText = std::move(candidateDetails);
      hasDetails = candidateHasDetails;
      symbolBytes = std::move(candidateSymbolBytes);
      symbolWidth = candidateSymbolWidth;
      symbolHeight = candidateSymbolHeight;
      hasSymbol = candidateHasSymbol;
      if (hasSymbol) {
        symbolData = {symbolBytes.get(), travelcore::BUNDLE_FRAME_BYTES};
      } else {
        symbolBytes.reset();
        symbolData = {};
      }
      foundDisplayable = true;
      break;
    }

    if (!foundDisplayable) {
      symbolBytes.reset();
      symbolData = {};
      loadState = LoadState::NoDisplayableItem;
      return;
    }
    loadState = LoadState::Ready;
  };

  if (!fixtureOverride) {
    travelcore::ImportInfo importInfo;
    const travelcore::StoreError importError = store.importStaging(key, &importInfo);
    if (importInfo.imported > 0) {
      LOG_INF("TRVL", "Imported %d staged bundle(s)", importInfo.imported);
    }
    if (importInfo.rejected > 0 || importInfo.stale > 0) {
      LOG_ERR("TRVL", "staging import skipped: %s (%s)", travelcore::storeErrorName(importInfo.lastError),
              travelcore::statusName(importInfo.lastBundleStatus));
    }
    if (importError != travelcore::StoreError::Ok) {
      LOG_ERR("TRVL", "staging import failed: %s", travelcore::storeErrorName(importError));
      return;
    }

    travelcore::ActiveBundle active;
    const travelcore::StoreError activeError = store.loadActive(key, active);
    if (activeError == travelcore::StoreError::Ok) {
      auto readActive = [&store, &active](size_t index, uint8_t* destination, size_t capacity) {
        return store.readActiveAsset(active, active.manifest.assets[index], destination, capacity) ==
               travelcore::StoreError::Ok;
      };
      LOG_INF("TRVL", "Using active slot %c generation %llu", active.slot,
              static_cast<unsigned long long>(active.generation));
      loadFromManifest(active.manifest, readActive);
      return;
    }
    if (activeError == travelcore::StoreError::StateInvalid) {
      LOG_ERR("TRVL", "travel store state invalid; hiding travel cards");
      return;
    }
    if (activeError != travelcore::StoreError::NoActive) {
      LOG_ERR("TRVL", "travel store load failed: %s", travelcore::storeErrorName(activeError));
      return;
    }
  }

  if (!Storage.exists(bundlePath.c_str())) {
    LOG_ERR("TRVL", "cannot open bundle");
    return;
  }
  travelcore::EnvelopeFile envelope;
  travelcore::Status bundleStatus = travelcore::Status::Ok;
  const travelcore::StoreError envelopeError = store.verifyEnvelopeFile(bundlePath, key, envelope, &bundleStatus);
  if (envelopeError != travelcore::StoreError::Ok) {
    if (envelopeError == travelcore::StoreError::BundleInvalid) {
      LOG_ERR("TRVL", "bundle rejected: %s", travelcore::statusName(bundleStatus));
    } else {
      LOG_ERR("TRVL", "bundle read failed: %s", travelcore::storeErrorName(envelopeError));
    }
    return;
  }
  auto readEnvelope = [&store, &envelope](size_t index, uint8_t* destination, size_t capacity) {
    return store.readEnvelopeAsset(envelope, index, destination, capacity) == travelcore::StoreError::Ok;
  };
  loadFromManifest(envelope.manifest, readEnvelope);
#else
  // Device builds have no enrolled production trust anchor or key-custody
  // implementation yet (W10/link-v1). Refuse to load anything rather than fall
  // back to the public synthetic test key.
  LOG_ERR("TRVL", "no provisioned travel trust anchor; refusing bundles");
#endif
}

void TravelActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (activityManager.isReaderActivity()) {
      finish();
    } else {
      onGoHome(HomeMenuItem::TRAVEL);
    }
    return;
  }
  if (loadState != LoadState::Ready || !hasSymbol || (label.empty() && !hasDetails)) return;

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    view = view == View::Details ? View::Symbol : View::Details;
    requestUpdate();
    return;
  }
  if ((mappedInput.wasReleased(MappedInputManager::Button::Right) ||
       mappedInput.wasReleased(MappedInputManager::Button::Down)) &&
      view != View::Symbol) {
    view = View::Symbol;
    requestUpdate();
  } else if ((mappedInput.wasReleased(MappedInputManager::Button::Left) ||
              mappedInput.wasReleased(MappedInputManager::Button::Up)) &&
             view != View::Details) {
    view = View::Details;
    requestUpdate();
  }
}

void TravelActivity::render(RenderLock&&) {
  if (loadState != LoadState::Ready) {
    renderMessage();
    return;
  }
  if (view == View::Symbol && hasSymbol) {
    renderSymbol();
    return;
  }
  renderDetails();
}

void TravelActivity::renderMessage() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_TRAVEL));
  renderer.drawCenteredText(UI_10_FONT_ID, pageHeight / 2 - 20, tr(STR_TRAVEL_UNAVAILABLE));

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), "", "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void TravelActivity::renderDetails() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  const auto pageHeight = renderer.getScreenHeight();
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int x = content.x + metrics.contentSidePadding;
  const int maxWidth = content.width - metrics.contentSidePadding * 2;
  const int maxY = content.y + content.height - metrics.buttonHintsHeight - metrics.verticalSpacing;

  renderer.clearScreen();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, tr(STR_TRAVEL));

  int y = content.y + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  if (!label.empty()) {
    const auto labelLines = renderer.wrappedText(UI_12_FONT_ID, label.c_str(), maxWidth, 2, EpdFontFamily::BOLD);
    for (const std::string& line : labelLines) {
      renderer.drawText(UI_12_FONT_ID, x, y, line.c_str(), true, EpdFontFamily::BOLD);
      y += renderer.getLineHeight(UI_12_FONT_ID);
    }
    y += metrics.verticalSpacing;
  }
  if (hasDetails) drawWrappedDetails(renderer, detailsText, x, y, maxWidth, maxY);

  const char* const secondLabel = hasSymbol ? tr(STR_PREVIEW) : "";
  const auto labels = mappedInput.mapLabels(tr(STR_BACK), secondLabel, "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void TravelActivity::renderSymbol() {
  const int screenWidth = renderer.getScreenWidth();
  const int screenHeight = renderer.getScreenHeight();
  const int scale = travelcore::integerScaleForFrame(symbolWidth, symbolHeight, screenWidth, screenHeight);
  if (scale <= 0 || symbolData.data == nullptr || symbolData.size != travelcore::BUNDLE_FRAME_BYTES) {
    renderMessage();
    return;
  }

  const int frameWidth = static_cast<int>(symbolWidth);
  const int frameHeight = static_cast<int>(symbolHeight);
  const int offsetX = (screenWidth - frameWidth * scale) / 2;
  const int offsetY = (screenHeight - frameHeight * scale) / 2;
  const size_t rowBytes = static_cast<size_t>(frameWidth) / 8;

  renderer.clearScreen();
  for (int y = 0; y < frameHeight; ++y) {
    const uint8_t* const row = symbolData.data + static_cast<size_t>(y) * rowBytes;
    for (int x = 0; x < frameWidth; ++x) {
      if ((row[x / 8] & (0x80U >> (x % 8))) == 0) continue;
      if (scale == 1) {
        renderer.drawPixel(offsetX + x, offsetY + y, true);
      } else {
        renderer.fillRect(offsetX + x * scale, offsetY + y * scale, scale, scale, true);
      }
    }
  }
  renderer.displayBuffer(HalDisplay::FULL_REFRESH);
}

#endif
