#include "mocktail/graphics/gles_context_policy.h"

#include <gtest/gtest.h>
#include <vector>

namespace mocktail::graphics {
namespace {
TEST(GlesContextPolicyTest, DesktopPrefersNewestUnlessXrOrLegacyResearch) {
  EXPECT_TRUE(PreferNewestGles(nullptr, false));
  EXPECT_TRUE(PreferNewestGles("0", false));
  EXPECT_FALSE(PreferNewestGles("1", false));
  EXPECT_FALSE(PreferNewestGles("0", true));
  EXPECT_FALSE(PreferNewestGles(nullptr, true));
}

TEST(GlesContextPolicyTest, DesktopStopsAtThreeTwoWhenAvailable) {
  int object = 1;
  std::vector<int> attempts;
  auto* result = CreateGlesContext(PreferNewestGles("0", false),
                                  [&](int minor) -> int* {
    attempts.push_back(minor);
    return &object;
  });
  EXPECT_EQ(result, &object);
  EXPECT_EQ(attempts, (std::vector<int>{2}));
}

TEST(GlesContextPolicyTest, XrAndLegacyUseThreeZeroRequest) {
  int object = 1;
  std::vector<int> attempts;
  auto* result = CreateGlesContext(false, [&](int minor) -> int* {
    attempts.push_back(minor);
    return &object;
  });
  EXPECT_EQ(result, &object);
  EXPECT_EQ(attempts, (std::vector<int>{0}));
}

TEST(GlesContextPolicyTest, FallsBackAndStopsAtFirstSuccessfulAttempt) {
  int object = 1;
  std::vector<int> attempts;
  auto* result = CreateGlesContext(true, [&](int minor) -> int* {
    attempts.push_back(minor);
    return minor == 1 ? &object : nullptr;
  });
  EXPECT_EQ(result, &object);
  EXPECT_EQ(attempts, (std::vector<int>{2, 1}));
}

TEST(GlesContextPolicyTest, FailureStillAttemptsThreeZero) {
  std::vector<int> attempts;
  auto* result = CreateGlesContext(true, [&](int minor) -> int* {
    attempts.push_back(minor);
    return nullptr;
  });
  EXPECT_EQ(result, nullptr);
  EXPECT_EQ(attempts, (std::vector<int>{2, 1, 0}));
}
}  // namespace
}  // namespace mocktail::graphics
