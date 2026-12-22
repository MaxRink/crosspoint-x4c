#include "FeatureFlags.h"

#if CROSSPOINT_TRAVEL_VIEW

#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <array>
#include <cstdlib>
#include <string_view>

#include "DisplayPolicy.h"
#include "MappedInputManager.h"
#include "TravelActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {

constexpr char DEFAULT_BUNDLE_PATH[] = "/travel/synthetic-g1.x4ct";
// Details text is laid out synchronously on the render task; longer assets are
// omitted in this slice rather than copied into a second large buffer.
constexpr size_t MAX_DISPLAY_TEXT_BYTES = 4096;

// Public reference-kit test key from x4c-travel/fixtures/keys/synthetic.json.
// Synthetic fixtures only; never use for private content.
constexpr std::array<uint8_t, 32> SYNTHETIC_TEST_KEY = {
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
    0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xaa, 0xbb, 0xcc, 0xdd, 0xee, 0xff,
};

const travelcore::Asset* findAsset(const travelcore::Manifest& manifest, const travelcore::BundleId& id) {
  for (const travelcore::Asset& asset : manifest.assets) {
    if (asset.id == id) return &asset;
  }
  return nullptr;
}

bool textAllowed(const travelcore::ByteRange data) {
  if (data.size == 0) return true;
  return travelcore::textAllowedForReader(std::string_view(reinterpret_cast<const char*>(data.data), data.size));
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
#endif
  return DEFAULT_BUNDLE_PATH;
}

void TravelActivity::onEnter() {
  Activity::onEnter();
  loadBundle();
  view = (hasDetails || !label.empty()) ? View::Details : View::Symbol;
  requestUpdate();
}

void TravelActivity::onExit() {
  Activity::onExit();
  bundleBytes.reset();
  manifest = travelcore::Manifest{};
  label.clear();
  detailsText.clear();
  symbolData = {};
  symbolWidth = 0;
  symbolHeight = 0;
  hasDetails = false;
  hasSymbol = false;
}

void TravelActivity::loadBundle() {
  bundleBytes.reset();
  manifest = travelcore::Manifest{};
  label.clear();
  detailsText.clear();
  symbolData = {};
  symbolWidth = 0;
  symbolHeight = 0;
  hasDetails = false;
  hasSymbol = false;
  loadState = LoadState::Failed;

  HalFile file;
  if (!Storage.openFileForRead("TRVL", bundlePath.c_str(), file)) {
    LOG_ERR("TRVL", "cannot open bundle");
    return;
  }

  const size_t size = file.size();
  const size_t maxEnvelope = sizeof(travelcore::BUNDLE_MAGIC) + 4 + travelcore::BUNDLE_TRANSFER_LIMIT + 32;
  if (size < sizeof(travelcore::BUNDLE_MAGIC) + 4 + 1 + 32 || size > maxEnvelope) {
    LOG_ERR("TRVL", "bundle size out of range");
    file.close();
    return;
  }

  bundleBytes = makeUniqueNoThrow<uint8_t[]>(size);
  if (!bundleBytes) {
    LOG_ERR("TRVL", "OOM: bundle buffer (%u bytes)", static_cast<unsigned>(size));
    file.close();
    return;
  }

  size_t total = 0;
  while (total < size) {
    const int bytesRead = file.read(bundleBytes.get() + total, size - total);
    if (bytesRead <= 0) {
      LOG_ERR("TRVL", "short bundle read");
      file.close();
      bundleBytes.reset();
      return;
    }
    total += static_cast<size_t>(bytesRead);
  }
  file.close();

  const travelcore::Status status = travelcore::parseBundle(
      {bundleBytes.get(), size}, {SYNTHETIC_TEST_KEY.data(), SYNTHETIC_TEST_KEY.size()}, manifest);
  if (status != travelcore::Status::Ok) {
    LOG_ERR("TRVL", "bundle rejected: %s", travelcore::statusName(status));
    manifest = travelcore::Manifest{};
    bundleBytes.reset();
    return;
  }

  bool foundDisplayable = false;
  for (const travelcore::Item& item : manifest.items) {
    if (!travelcore::itemEligibleForReader(item)) continue;

    std::string candidateLabel;
    if (travelcore::textAllowedForReader(item.label)) candidateLabel = item.label;
    std::string candidateDetails;
    bool candidateHasDetails = false;
    travelcore::ByteRange candidateSymbol{};
    uint32_t candidateSymbolWidth = 0;
    uint32_t candidateSymbolHeight = 0;
    bool candidateHasSymbol = false;

    for (const travelcore::BundleId& viewId : item.views) {
      const travelcore::Asset* asset = findAsset(manifest, viewId);
      if (asset == nullptr || !(asset->owner == item.id)) continue;

      if (asset->role == travelcore::AssetRole::Details) {
        if (candidateHasDetails || asset->data.size == 0 || asset->data.size > MAX_DISPLAY_TEXT_BYTES ||
            !textAllowed(asset->data)) {
          continue;
        }
        candidateDetails.assign(reinterpret_cast<const char*>(asset->data.data), asset->data.size);
        candidateHasDetails = true;
      } else if (asset->role == travelcore::AssetRole::Symbol) {
        if (candidateHasSymbol || !travelcore::symbolEligibleForReader(item) ||
            asset->data.size != travelcore::BUNDLE_FRAME_BYTES || !asset->hasDimensions) {
          continue;
        }
        if (travelcore::integerScaleForFrame(asset->width, asset->height, renderer.getScreenWidth(),
                                             renderer.getScreenHeight()) == 0) {
          LOG_ERR("TRVL", "symbol frame does not fit");
          continue;
        }
        candidateSymbol = asset->data;
        candidateSymbolWidth = asset->width;
        candidateSymbolHeight = asset->height;
        candidateHasSymbol = true;
      }
    }

    if (candidateLabel.empty() && !candidateHasDetails && !candidateHasSymbol) continue;
    label = std::move(candidateLabel);
    detailsText = std::move(candidateDetails);
    hasDetails = candidateHasDetails;
    symbolData = candidateSymbol;
    symbolWidth = candidateSymbolWidth;
    symbolHeight = candidateSymbolHeight;
    hasSymbol = candidateHasSymbol;
    foundDisplayable = true;
    break;
  }

  manifest = travelcore::Manifest{};
  if (!foundDisplayable) {
    bundleBytes.reset();
    loadState = LoadState::NoDisplayableItem;
    return;
  }
  if (!hasSymbol) bundleBytes.reset();
  loadState = LoadState::Ready;
}

void TravelActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    onGoHome(HomeMenuItem::TRAVEL);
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
