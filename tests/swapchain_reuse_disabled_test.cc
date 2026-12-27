#include "mocktail/graphics/swapchain_retirement.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
const auto kDevice = reinterpret_cast<VkDevice>(0x100);
const auto kOther = reinterpret_cast<VkDevice>(0x101);
const auto kSurface = reinterpret_cast<VkSurfaceKHR>(0x200);
const auto kFirst = reinterpret_cast<VkSwapchainKHR>(0x300);
const auto kSecond = reinterpret_cast<VkSwapchainKHR>(0x301);

TEST(SwapchainReuseDisabledTest, FreshCreatesAndImmediateRetirement) {
  SwapchainRetirement retirement;
  SwapchainShape shape;
  retirement.DisableReuse(kDevice);
  retirement.Enable();  // A previous slow destroy must not override policy.
  retirement.Created(kFirst, kSurface, VK_NULL_HANDLE, kDevice, shape);
  retirement.NoteAcquired(kFirst, 0);
  retirement.NotePresentResult(kFirst, 0, VK_SUCCESS);
  EXPECT_EQ(retirement.Reuse(kDevice, kFirst, shape), VK_NULL_HANDLE);
  EXPECT_FALSE(retirement.DropReference(kFirst));
  auto destroy = retirement.Destroyed(kDevice, kFirst, nullptr);
  EXPECT_EQ(destroy.swapchain, kFirst);
  EXPECT_FALSE(destroy.reusable);
  EXPECT_FALSE(retirement.Release());
  EXPECT_EQ(retirement.Reuse(kDevice, VK_NULL_HANDLE, shape), VK_NULL_HANDLE);
}

TEST(SwapchainReuseDisabledTest, DoesNotAdoptPreviouslyHeldSwapchain) {
  SwapchainRetirement retirement;
  SwapchainShape shape;
  retirement.Created(kFirst, kSurface, VK_NULL_HANDLE, kDevice, shape);
  EXPECT_FALSE(retirement.Destroyed(kDevice, kFirst, nullptr));
  retirement.DisableReuse(kDevice);
  EXPECT_EQ(retirement.Reuse(kDevice, VK_NULL_HANDLE, shape), VK_NULL_HANDLE);
  VkSwapchainKHR old = VK_NULL_HANDLE;
  EXPECT_EQ(retirement.TakeForCreate(kDevice, &old).swapchain, kFirst);
  EXPECT_EQ(old, VK_NULL_HANDLE);
}

TEST(SwapchainReuseDisabledTest, OtherDevicesAndNewHandleGenerationUnaffected) {
  SwapchainRetirement retirement;
  SwapchainShape shape;
  retirement.DisableReuse(kDevice);
  retirement.Created(kSecond, kSurface, VK_NULL_HANDLE, kOther, shape);
  EXPECT_EQ(retirement.Reuse(kOther, kSecond, shape), kSecond);
  EXPECT_TRUE(retirement.ReuseDisabled(kDevice));
  EXPECT_FALSE(retirement.ReuseDisabled(kOther));
  retirement.ForgetDevice(kDevice);
  EXPECT_FALSE(retirement.ReuseDisabled(kDevice));
  retirement.Created(kFirst, kSurface, VK_NULL_HANDLE, kDevice, shape);
  EXPECT_EQ(retirement.Reuse(kDevice, kFirst, shape), kFirst);
}
}  // namespace
}  // namespace mocktail::graphics
