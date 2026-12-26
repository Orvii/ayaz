#include "../src/graphics/overlay_present_handoff.h"
#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {
class OverlayPresentHandoffTest : public testing::Test {
 protected:
  VkSemaphore original_wait = reinterpret_cast<VkSemaphore>(0x10);
  VkSemaphore done = reinterpret_cast<VkSemaphore>(0x20);
  VkResult results[2] = {VK_NOT_READY, VK_NOT_READY};
  VkPresentInfoKHR info{};
  unsigned handoffs = 0;
  unsigned presents = 0;

  void SetUp() override {
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &original_wait;
    info.swapchainCount = 2;
    info.pResults = results;
  }
  VkResult Exercise(VkResult bridge, bool held, VkResult host_result) {
    return CompleteOverlayPresent(info, bridge,
        [&](std::vector<VkSemaphore>& waits) {
          ++handoffs;
          if (held) waits.push_back(done);
          return held;
        },
        [&](const VkPresentInfoKHR* host) {
          ++presents;
          EXPECT_EQ(host->waitSemaphoreCount, 1u);
          EXPECT_EQ(host->pWaitSemaphores[0], done);
          EXPECT_EQ(host->pResults, results);
          return host_result;
        });
  }
};

TEST_F(OverlayPresentHandoffTest, LostBridgeNeverPresentsOriginalWaits) {
  EXPECT_EQ(Exercise(VK_ERROR_DEVICE_LOST, true, VK_SUCCESS),
            VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(handoffs, 0u);
  EXPECT_EQ(presents, 0u);
  EXPECT_EQ(results[0], VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(results[1], VK_ERROR_DEVICE_LOST);
}

TEST_F(OverlayPresentHandoffTest, BridgeOomReturnsWithoutHandoff) {
  EXPECT_EQ(Exercise(VK_ERROR_OUT_OF_HOST_MEMORY, true, VK_SUCCESS),
            VK_ERROR_OUT_OF_HOST_MEMORY);
  EXPECT_EQ(handoffs, 0u);
  EXPECT_EQ(presents, 0u);
}

TEST_F(OverlayPresentHandoffTest, FailedHoldNeverPresentsWithoutWaits) {
  EXPECT_EQ(Exercise(VK_SUCCESS, false, VK_SUCCESS), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(handoffs, 1u);
  EXPECT_EQ(presents, 0u);
  EXPECT_EQ(results[0], VK_ERROR_DEVICE_LOST);
}

TEST_F(OverlayPresentHandoffTest, SuccessfulHandoffUsesOnlyDoneWaits) {
  EXPECT_EQ(Exercise(VK_SUCCESS, true, VK_SUCCESS), VK_SUCCESS);
  EXPECT_EQ(presents, 1u);
  EXPECT_EQ(info.pWaitSemaphores, &original_wait);
}

TEST_F(OverlayPresentHandoffTest, OomAfterBridgeCannotPreserveOriginalWaits) {
  EXPECT_EQ(Exercise(VK_SUCCESS, true, VK_ERROR_OUT_OF_DEVICE_MEMORY),
            VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(presents, 1u);
  EXPECT_EQ(results[1], VK_ERROR_DEVICE_LOST);
}

TEST_F(OverlayPresentHandoffTest, EnqueuedWsiRejectionIsPreserved) {
  EXPECT_EQ(Exercise(VK_SUCCESS, true, VK_ERROR_OUT_OF_DATE_KHR),
            VK_ERROR_OUT_OF_DATE_KHR);
  EXPECT_EQ(presents, 1u);
}

}  // namespace
}  // namespace mocktail::graphics::detail
