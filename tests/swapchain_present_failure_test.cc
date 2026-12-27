#include "mocktail/graphics/swapchain_retirement.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
const auto kDevice = reinterpret_cast<VkDevice>(0x100);
const auto kSurface = reinterpret_cast<VkSurfaceKHR>(0x200);
const auto kSwapchain = reinterpret_cast<VkSwapchainKHR>(0x300);

TEST(SwapchainPresentFailureTest, FailedPresentCannotBeReusedEvenAfterRetry) {
  for (VkResult error : {VK_ERROR_OUT_OF_HOST_MEMORY,
                         VK_ERROR_OUT_OF_DEVICE_MEMORY,
                         VK_ERROR_OUT_OF_DATE_KHR,
                         VK_ERROR_SURFACE_LOST_KHR,
                         VK_ERROR_DEVICE_LOST, VK_ERROR_UNKNOWN}) {
    SwapchainRetirement retirement;
    SwapchainShape shape;
    retirement.Created(kSwapchain, kSurface, VK_NULL_HANDLE, kDevice, shape);
    retirement.NoteAcquired(kSwapchain, 0);
    retirement.NotePresentResult(kSwapchain, 0, error);
    EXPECT_EQ(retirement.Reuse(kDevice, kSwapchain, shape), VK_NULL_HANDLE);
    retirement.NotePresentResult(kSwapchain, 0, VK_SUCCESS);
    EXPECT_EQ(retirement.Reuse(kDevice, kSwapchain, shape), VK_NULL_HANDLE);
    retirement.Destroyed(kDevice, kSwapchain, nullptr);
    EXPECT_EQ(retirement.Reuse(kDevice, VK_NULL_HANDLE, shape), VK_NULL_HANDLE);
  }
}

TEST(SwapchainPresentFailureTest, SuccessReleasesOnlyPresentedImage) {
  SwapchainRetirement retirement;
  SwapchainShape shape;
  retirement.Created(kSwapchain, kSurface, VK_NULL_HANDLE, kDevice, shape);
  retirement.NoteAcquired(kSwapchain, 0);
  retirement.NoteAcquired(kSwapchain, 1);
  retirement.NotePresentResult(kSwapchain, 0, VK_SUCCESS);
  EXPECT_EQ(retirement.Reuse(kDevice, kSwapchain, shape), VK_NULL_HANDLE);
  retirement.NotePresentResult(kSwapchain, 1, VK_SUCCESS);
  EXPECT_EQ(retirement.Reuse(kDevice, kSwapchain, shape), kSwapchain);
}

TEST(SwapchainPresentFailureTest, SuboptimalIsNotReusable) {
  SwapchainRetirement retirement;
  SwapchainShape shape;
  retirement.Created(kSwapchain, kSurface, VK_NULL_HANDLE, kDevice, shape);
  retirement.NoteAcquired(kSwapchain, 0);
  retirement.NotePresentResult(kSwapchain, 0, VK_SUBOPTIMAL_KHR);
  EXPECT_EQ(retirement.Reuse(kDevice, kSwapchain, shape), VK_NULL_HANDLE);
}
TEST(SwapchainPresentFailureTest, DeviceLossIsStickyUntilDeviceTeardown) {
  SwapchainRetirement retirement;
  const auto other = reinterpret_cast<VkDevice>(0x101);
  EXPECT_FALSE(retirement.DeviceLost(kDevice));
  retirement.MarkDeviceLost(kDevice);
  EXPECT_TRUE(retirement.DeviceLost(kDevice));
  EXPECT_FALSE(retirement.DeviceLost(other));
  retirement.MarkDeviceLost(other);
  retirement.ForgetDevice(kDevice);
  EXPECT_FALSE(retirement.DeviceLost(kDevice));
  EXPECT_TRUE(retirement.DeviceLost(other));
  retirement.ForgetDevice(other);
  EXPECT_FALSE(retirement.DeviceLost(other));
}
}  // namespace
}  // namespace mocktail::graphics
