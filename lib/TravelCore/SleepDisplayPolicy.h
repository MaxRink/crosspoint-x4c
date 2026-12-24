#pragma once

namespace travelcore {

// Privacy decisions for a private (Travel) view in the foreground when the
// device sleeps or a screenshot is requested. With no private view the stock
// behavior is preserved.
struct SleepPrivacyDecision {
  bool forceNeutralFrame = false;
  bool allowQuickResume = true;
  bool allowTransparentRetain = true;
  bool allowScreenshots = true;
};

SleepPrivacyDecision sleepPrivacyFor(bool privateForeground);

}  // namespace travelcore
