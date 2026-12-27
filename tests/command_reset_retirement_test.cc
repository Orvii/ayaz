#include "../src/graphics/command_reset_retirement.h"
#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {

TEST(CommandResetRetirementTest, SuccessRetiresAfterHostReset) {
  bool reset_done = false;
  unsigned retired = 0;
  EXPECT_EQ(ResetThenRetire(
      [&] {
        EXPECT_EQ(retired, 0u);
        reset_done = true;
        return VK_SUCCESS;
      },
      [&] {
        EXPECT_TRUE(reset_done);
        ++retired;
      }), VK_SUCCESS);
  EXPECT_EQ(retired, 1u);
}

TEST(CommandResetRetirementTest, FailurePreservesRecordedResources) {
  unsigned retired = 0;
  for (VkResult error : {VK_ERROR_OUT_OF_HOST_MEMORY,
                         VK_ERROR_OUT_OF_DEVICE_MEMORY,
                         VK_ERROR_UNKNOWN, VK_ERROR_DEVICE_LOST}) {
    EXPECT_EQ(ResetThenRetire([&] { return error; },
                             [&] { ++retired; }), error);
  }
  EXPECT_EQ(retired, 0u);
  EXPECT_EQ(ResetThenRetire([] { return VK_SUCCESS; },
                           [&] { ++retired; }), VK_SUCCESS);
  EXPECT_EQ(retired, 1u);
}

}  // namespace
}  // namespace mocktail::graphics::detail
