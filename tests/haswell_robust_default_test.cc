#include "../src/graphics/haswell_robust_buffers.h"

#include <gtest/gtest.h>

namespace {
using mocktail::graphics::detail::HaswellRobustBufferMode;
using mocktail::graphics::detail::SelectHaswellRobustBufferMode;

TEST(HaswellRobustDefault, RequestsStrongerSupportedBoundsByDefault) {
  EXPECT_EQ(SelectHaswellRobustBufferMode(nullptr),
            HaswellRobustBufferMode::kRobust2);
  EXPECT_EQ(SelectHaswellRobustBufferMode("2"),
            HaswellRobustBufferMode::kRobust2);
}

TEST(HaswellRobustDefault, PreservesExplicitAndUnrecognizedOverrides) {
  EXPECT_EQ(SelectHaswellRobustBufferMode("1"),
            HaswellRobustBufferMode::kCore);
  EXPECT_EQ(SelectHaswellRobustBufferMode("0"),
            HaswellRobustBufferMode::kGuestOnly);
  EXPECT_EQ(SelectHaswellRobustBufferMode(""),
            HaswellRobustBufferMode::kGuestOnly);
  EXPECT_EQ(SelectHaswellRobustBufferMode("invalid"),
            HaswellRobustBufferMode::kGuestOnly);
}
}  // namespace
