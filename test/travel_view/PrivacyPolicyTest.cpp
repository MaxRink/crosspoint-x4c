#include <gtest/gtest.h>

#include "SleepDisplayPolicy.h"

TEST(SleepDisplayPolicy, StockForegroundKeepsExistingSleepAndScreenshotBehavior) {
  const auto decision = travelcore::sleepPrivacyFor(false);
  EXPECT_FALSE(decision.forceNeutralFrame);
  EXPECT_TRUE(decision.allowQuickResume);
  EXPECT_TRUE(decision.allowTransparentRetain);
  EXPECT_TRUE(decision.allowScreenshots);
}

TEST(SleepDisplayPolicy, PrivateForegroundForcesNeutralFrameAndDeniesCacheAndScreenshots) {
  const auto decision = travelcore::sleepPrivacyFor(true);
  EXPECT_TRUE(decision.forceNeutralFrame);
  EXPECT_FALSE(decision.allowQuickResume);
  EXPECT_FALSE(decision.allowTransparentRetain);
  EXPECT_FALSE(decision.allowScreenshots);
}
