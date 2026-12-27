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

TEST(PlainPresentSemaphoreTest, DifferentImagesDoNotReuseGuestWaits) {
  VkSemaphore guest[] = {reinterpret_cast<VkSemaphore>(0x10),
                         reinterpret_cast<VkSemaphore>(0x11)};
  VkSemaphore ready[] = {reinterpret_cast<VkSemaphore>(0x20),
                         reinterpret_cast<VkSemaphore>(0x21)};
  PlainPresentSemaphore slots[2];
  VkResult result = VK_NOT_READY;
  VkPresentInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  info.waitSemaphoreCount = 2;
  info.pWaitSemaphores = guest;
  info.swapchainCount = 1;
  info.pResults = &result;
  unsigned created = 0;
  unsigned submitted = 0;
  unsigned presented = 0;
  for (unsigned index : {0u, 1u, 0u}) {
    EXPECT_EQ(PresentWithImageSemaphore(info, slots[index],
        [&] {
          ++created;
          return ready[index];
        },
        [&](const VkSubmitInfo* submit) {
          ++submitted;
          EXPECT_EQ(submit->waitSemaphoreCount, 2u);
          EXPECT_EQ(submit->pWaitSemaphores, guest);
          EXPECT_EQ(submit->pWaitDstStageMask[0], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
          EXPECT_EQ(submit->pWaitDstStageMask[1], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
          EXPECT_EQ(submit->commandBufferCount, 0u);
          EXPECT_EQ(submit->signalSemaphoreCount, 1u);
          EXPECT_EQ(submit->pSignalSemaphores[0], ready[index]);
          return VK_SUCCESS;
        },
        [&](const VkPresentInfoKHR* host) {
          ++presented;
          EXPECT_EQ(host->waitSemaphoreCount, 1u);
          EXPECT_EQ(host->pWaitSemaphores[0], ready[index]);
          EXPECT_EQ(host->pResults, &result);
          result = VK_SUCCESS;
          return VK_SUCCESS;
        }), VK_SUCCESS);
    EXPECT_EQ(info.pWaitSemaphores, guest);
  }
  EXPECT_EQ(created, 2u);
  EXPECT_EQ(submitted, 3u);
  EXPECT_EQ(presented, 3u);
}

TEST(PlainPresentSemaphoreTest, FailedPresentNeverResignalsSlot) {
  PlainPresentSemaphore slot;
  VkSemaphore guest = reinterpret_cast<VkSemaphore>(0x10);
  VkPresentInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  info.swapchainCount = 1;
  info.waitSemaphoreCount = 1;
  info.pWaitSemaphores = &guest;
  unsigned submits = 0;
  unsigned presents = 0;
  auto create = [] { return reinterpret_cast<VkSemaphore>(0x20); };
  auto submit = [&](const VkSubmitInfo*) { ++submits; return VK_SUCCESS; };
  auto present = [&](const VkPresentInfoKHR*) {
    ++presents;
    return VK_ERROR_OUT_OF_DATE_KHR;
  };
  EXPECT_EQ(PresentWithImageSemaphore(info, slot, create, submit, present),
            VK_ERROR_OUT_OF_DATE_KHR);
  EXPECT_EQ(PresentWithImageSemaphore(info, slot, create, submit, present),
            VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(submits, 1u);
  EXPECT_EQ(presents, 1u);
}

TEST(PlainPresentSemaphoreTest, OomBeforeBridgeDoesNotConsumeWaits) {
  PlainPresentSemaphore slot;
  VkSemaphore guest = reinterpret_cast<VkSemaphore>(0x10);
  VkPresentInfoKHR info{};
  info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  info.swapchainCount = 1;
  info.waitSemaphoreCount = 1;
  info.pWaitSemaphores = &guest;
  unsigned submits = 0;
  unsigned presents = 0;
  auto submit = [&](const VkSubmitInfo*) {
    ++submits;
    return VK_ERROR_OUT_OF_HOST_MEMORY;
  };
  auto present = [&](const VkPresentInfoKHR*) {
    ++presents;
    return VK_SUCCESS;
  };
  EXPECT_EQ(PresentWithImageSemaphore(info, slot,
      []() -> VkSemaphore { return VK_NULL_HANDLE; }, submit, present),
      VK_ERROR_OUT_OF_DEVICE_MEMORY);
  EXPECT_EQ(submits, 0u);
  EXPECT_EQ(PresentWithImageSemaphore(info, slot,
      [] { return reinterpret_cast<VkSemaphore>(0x20); }, submit, present),
      VK_ERROR_OUT_OF_HOST_MEMORY);
  EXPECT_EQ(submits, 1u);
  EXPECT_EQ(presents, 0u);
  EXPECT_TRUE(slot.reusable);
}

}  // namespace
}  // namespace mocktail::graphics::detail
