#include "mocktail/graphics/vulkan_text_overlay_compositor.h"
#include "../src/graphics/overlay_present_handoff.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <set>
#include <vector>

namespace mocktail::graphics {
namespace {
template <class T> T Object(std::uintptr_t value) { return reinterpret_cast<T>(value); }

struct Driver {
  std::vector<VkSemaphore> created;
  std::vector<VkSemaphore> destroyed;
  std::set<VkSemaphore> pending;
  VkSemaphore submitted_guest = VK_NULL_HANDLE;
  unsigned early = 0;
};
Driver* driver;
VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue, uint32_t count,
                                     const VkSubmitInfo* submits, VkFence) {
  if (count && submits[0].waitSemaphoreCount)
    driver->submitted_guest = submits[0].pWaitSemaphores[0];
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkSemaphoreCreateInfo*,
    const VkAllocationCallbacks*, VkSemaphore* out) {
  *out = Object<VkSemaphore>(100 + driver->created.size());
  driver->created.push_back(*out);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkSemaphore semaphore,
                                   const VkAllocationCallbacks*) {
  if (driver->pending.count(semaphore)) ++driver->early;
  driver->destroyed.push_back(semaphore);
}
VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue, const VkPresentInfoKHR* info) {
  for (uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
    driver->pending.insert(info->pWaitSemaphores[i]);
  return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, fn) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(fn)
  MAP("vkQueueSubmit", Submit);
  MAP("vkCreateSemaphore", Create);
  MAP("vkDestroySemaphore", Destroy);
  MAP("vkQueueWaitIdle", QueueIdle);
  MAP("vkDeviceWaitIdle", DeviceIdle);
#undef MAP
  return nullptr;
}

class MinimalPresentLifetime : public testing::Test {
 protected:
  void SetUp() override {
    driver = &fake;
    ASSERT_TRUE(compositor.RegisterPresentationDevice(device, 3, Get, true));
    ASSERT_TRUE(compositor.RegisterQueue(device, queue, 3, 0));
  }
  void TearDown() override {
    fake.pending.clear();
    EXPECT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
    EXPECT_EQ(fake.early, 0u);
    driver = nullptr;
  }
  void Register(VkSwapchainKHR chain, VkSwapchainKHR old = VK_NULL_HANDLE) {
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.oldSwapchain = old;
    info.imageExtent = {32, 32};
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const auto image = Object<VkImage>(200);
    ASSERT_TRUE(compositor.RegisterSwapchain(device, chain, info, &image, 1));
  }
  void Show(VkSwapchainKHR chain) {
    const auto guest = Object<VkSemaphore>(300);
    const uint32_t index = 0;
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &guest;
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    ASSERT_EQ(compositor.QueuePresent(queue, &info, Present), VK_SUCCESS);
    EXPECT_EQ(fake.submitted_guest, guest);
    EXPECT_EQ(fake.pending.count(guest), 0u);
  }
  void CompleteReplacement() {
    fake.pending.clear();
    compositor.NoteAcquire(device, second, 0, VK_NULL_HANDLE, proof);
    compositor.NoteAcquireFence(device, proof, true);
  }
  Driver fake;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Object<VkDevice>(1);
  const VkQueue queue = Object<VkQueue>(2);
  const VkSwapchainKHR first = Object<VkSwapchainKHR>(3);
  const VkSwapchainKHR second = Object<VkSwapchainKHR>(4);
  const VkFence proof = Object<VkFence>(5);
};

TEST_F(MinimalPresentLifetime, DisabledOverlayStillUsesOwnedPerImageWait) {
  Register(first);
  Show(first);
  ASSERT_EQ(fake.created.size(), 1u);
  EXPECT_EQ(fake.pending.count(fake.created[0]), 1u);
}

TEST_F(MinimalPresentLifetime, DeviceIdleDoesNotReleaseLinkedPresentWait) {
  Register(first);
  Show(first);
  Register(second, first);
  unsigned calls = 0;
  compositor.DestroySwapchain(device, first, [&] { ++calls; });
  EXPECT_EQ(calls, 0u);
  EXPECT_TRUE(fake.destroyed.empty());
  Show(second);
  CompleteReplacement();
  EXPECT_EQ(calls, 1u);
  ASSERT_EQ(fake.destroyed.size(), 1u);
}

TEST_F(MinimalPresentLifetime, ResetFenceCannotReleaseLinkedWait) {
  Register(first);
  Show(first);
  Register(second, first);
  unsigned calls = 0;
  compositor.DestroySwapchain(device, first, [&] { ++calls; });
  Show(second);
  compositor.NoteAcquire(device, second, 0, VK_NULL_HANDLE, proof);
  compositor.NoteAcquireFence(device, proof, false);
  compositor.NoteAcquireFence(device, proof, true);
  EXPECT_EQ(calls, 0u);
  EXPECT_TRUE(fake.destroyed.empty());
  CompleteReplacement();
  EXPECT_EQ(calls, 1u);
}

TEST_F(MinimalPresentLifetime, DirectAcquireWaitNeedsItsActualGuestFence) {
  Register(first);
  Show(first);
  Register(second, first);
  unsigned calls = 0;
  compositor.DestroySwapchain(device, first, [&] { ++calls; });
  Show(second);
  const auto acquire = Object<VkSemaphore>(400);
  compositor.NoteAcquire(device, second, 0, acquire, VK_NULL_HANDLE);
  VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &acquire;
  submit.pWaitDstStageMask = &stage;
  ASSERT_EQ(compositor.QueueSubmit(queue, 1, &submit, proof, Submit, proof), VK_SUCCESS);
  EXPECT_EQ(calls, 0u);
  fake.pending.clear();
  compositor.NoteAcquireFence(device, proof, true);
  EXPECT_EQ(calls, 1u);
}

TEST_F(MinimalPresentLifetime, PrivateSubmitFenceIsNotGuestCompletionEvidence) {
  Register(first);
  Show(first);
  Register(second, first);
  unsigned calls = 0;
  compositor.DestroySwapchain(device, first, [&] { ++calls; });
  Show(second);
  const auto acquire = Object<VkSemaphore>(401);
  const auto private_fence = Object<VkFence>(402);
  compositor.NoteAcquire(device, second, 0, acquire, VK_NULL_HANDLE);
  VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.waitSemaphoreCount = 1;
  submit.pWaitSemaphores = &acquire;
  submit.pWaitDstStageMask = &stage;
  ASSERT_EQ(compositor.QueueSubmit(queue, 1, &submit, private_fence, Submit, proof), VK_SUCCESS);
  compositor.NoteAcquireFence(device, private_fence, true);
  compositor.NoteAcquireFence(device, proof, true);
  EXPECT_EQ(calls, 0u);
  EXPECT_TRUE(fake.destroyed.empty());
  CompleteReplacement();
  EXPECT_EQ(calls, 1u);
}

TEST_F(MinimalPresentLifetime, InlineDestroyKeepsUnprovenOwnedSemaphores) {
  Register(first);
  Show(first);
  unsigned calls = 0;
  compositor.DestroySwapchain(device, first, [&] { ++calls; }, false);
  EXPECT_EQ(calls, 1u);
  EXPECT_TRUE(fake.destroyed.empty());
  EXPECT_EQ(fake.early, 0u);
}

TEST(MinimalPresentHandoff, FailedSubmitNeverReplaysConsumedOrUncertainWaits) {
  detail::PlainPresentSemaphore slot;
  VkPresentInfoKHR info{};
  unsigned presents = 0;
  EXPECT_EQ(detail::PresentWithImageSemaphore(info, slot,
      [] { return Object<VkSemaphore>(9); },
      [](const VkSubmitInfo*) { return VK_ERROR_DEVICE_LOST; },
      [&](const VkPresentInfoKHR*) { ++presents; return VK_SUCCESS; }), VK_ERROR_DEVICE_LOST);
  EXPECT_FALSE(slot.reusable);
  EXPECT_EQ(presents, 0u);
}
}  // namespace
}  // namespace mocktail::graphics
