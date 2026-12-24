#include "SleepDisplayPolicy.h"

namespace travelcore {

SleepPrivacyDecision sleepPrivacyFor(const bool privateForeground) {
  if (!privateForeground) return SleepPrivacyDecision{};
  SleepPrivacyDecision decision;
  decision.forceNeutralFrame = true;
  decision.allowQuickResume = false;
  decision.allowTransparentRetain = false;
  decision.allowScreenshots = false;
  return decision;
}

}  // namespace travelcore
