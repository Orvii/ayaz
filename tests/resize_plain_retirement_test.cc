#include "mocktail/graphics/vulkan_text_overlay_compositor.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>

namespace mocktail::graphics {
namespace {
template <class T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}

struct FakeDriver {
  unsigned idle_calls = 0;
  unsigned next_semaphore = 100;
  unsigned early_destroys = 0;
  unsigned destroyed = 0;
  std::set<VkSemaphore> pending;
  std::set<VkSemaphore> pending_bridge;
  VkResult present_result = VK_SUCCESS;
};
FakeDriver* driver = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue, uint32_t count,
                                      const VkSubmitInfo* submits, VkFence) {
  for (uint32_t i = 0; i < count; ++i)
    for (uint32_t j = 0; j < submits[i].signalSemaphoreCount; ++j)
      driver->pending_bridge.insert(submits[i].pSignalSemaphores[j]);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkSemaphoreCreateInfo*,
    const VkAllocationCallbacks*, VkSemaphore* semaphore) {
  *semaphore = Handle<VkSemaphore>(driver->next_semaphore++);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkSemaphore semaphore,
                                  const VkAllocationCallbacks*) {
  if (driver->pending.count(semaphore) || driver->pending_bridge.count(semaphore))
    ++driver->early_destroys;
  ++driver->destroyed;
}
VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) {
  ++driver->idle_calls;
  driver->pending_bridge.clear();
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue, const VkPresentInfoKHR* info) {
  if (driver->present_result == VK_SUCCESS ||
      driver->present_result == VK_ERROR_OUT_OF_DATE_KHR)
    for (uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
      driver->pending.insert(info->pWaitSemaphores[i]);
  return driver->present_result;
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

class ResizePlainRetirementTest : public testing::Test {
 protected:
  void SetUp() override {
    driver = &fake;
    ASSERT_TRUE(compositor.RegisterPresentationDevice(device, 3, Get, true));
    ASSERT_TRUE(compositor.RegisterQueue(device, queue, 3, 0));
  }
  void TearDown() override {
    fake.pending.clear();
    fake.pending_bridge.clear();
    EXPECT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
    EXPECT_EQ(fake.early_destroys, 0u);
    driver = nullptr;
  }
  void Register(VkSwapchainKHR chain, VkSwapchainKHR old = VK_NULL_HANDLE,
                uint32_t count = 1) {
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.oldSwapchain = old;
    info.imageExtent = {64, 64};
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const VkImage images[] = {Handle<VkImage>(200), Handle<VkImage>(201)};
    ASSERT_LE(count, 2u);
    ASSERT_TRUE(compositor.RegisterSwapchain(device, chain, info, images, count));
  }
  VkResult Show(VkSwapchainKHR chain, uint32_t index = 0) {
    const auto guest = Handle<VkSemaphore>(300 + index);
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &guest;
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    return compositor.QueuePresent(queue, &info, Present);
  }
  void Complete(VkSwapchainKHR chain) {
    fake.pending.clear();
    fake.pending_bridge.clear();
    compositor.NoteAcquire(device, chain, 0, VK_NULL_HANDLE, proof);
    compositor.NoteAcquireFence(device, proof, true);
  }
  FakeDriver fake;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Handle<VkDevice>(1);
  const VkQueue queue = Handle<VkQueue>(2);
  const VkSwapchainKHR first = Handle<VkSwapchainKHR>(3);
  const VkSwapchainKHR second = Handle<VkSwapchainKHR>(4);
  const VkSwapchainKHR third = Handle<VkSwapchainKHR>(5);
  const VkFence proof = Handle<VkFence>(6);
};

TEST_F(ResizePlainRetirementTest, LinkedDeferredRetirementDoesNotWaitDeviceIdle) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  unsigned callbacks = 0;
  ASSERT_EQ(compositor.DestroySwapchain(device, first, [&] { ++callbacks; }), VK_SUCCESS);
  EXPECT_EQ(fake.idle_calls, 0u);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 1u);
  EXPECT_EQ(fake.early_destroys, 0u);
}

TEST_F(ResizePlainRetirementTest, RapidLinkedRecreationRetiresAfterLatestProof) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Register(third, second);
  compositor.DestroySwapchain(device, second, [&] { ++callbacks; });
  EXPECT_EQ(fake.idle_calls, 0u);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  ASSERT_EQ(Show(third), VK_SUCCESS);
  Complete(third);
  EXPECT_EQ(callbacks, 2u);
  EXPECT_EQ(fake.destroyed, 2u);
}

TEST_F(ResizePlainRetirementTest, MiddleChainDestroyedBeforeOldestKeepsSuccessor) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Register(third, second);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, second, [&] { ++callbacks; });
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  EXPECT_EQ(fake.idle_calls, 0u);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  ASSERT_EQ(Show(third), VK_SUCCESS);
  Complete(third);
  EXPECT_EQ(callbacks, 2u);
  EXPECT_EQ(fake.destroyed, 2u);
}

TEST_F(ResizePlainRetirementTest, InlineRetirementStillWaitsAndKeepsPendingSemaphore) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; }, false);
  EXPECT_EQ(fake.idle_calls, 1u);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 0u);
}

TEST_F(ResizePlainRetirementTest, OutOfDatePresentWithEnqueuedWaitsStillDefers) {
  Register(first);
  fake.present_result = VK_ERROR_OUT_OF_DATE_KHR;
  ASSERT_EQ(Show(first), VK_ERROR_OUT_OF_DATE_KHR);
  Register(second, first);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  EXPECT_EQ(fake.idle_calls, 0u);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  fake.present_result = VK_SUCCESS;
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 1u);
}
TEST_F(ResizePlainRetirementTest, UnenqueuedPresentKeepsConservativeIdlePath) {
  Register(first);
  fake.present_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  // A bridge was submitted, but the driver did not enqueue the WSI wait.
  ASSERT_EQ(Show(first), VK_ERROR_DEVICE_LOST);
  ASSERT_EQ(fake.pending_bridge.size(), 1u);
  EXPECT_TRUE(fake.pending.empty());
  Register(second, first);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  EXPECT_EQ(fake.idle_calls, 1u);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 1u);
  EXPECT_EQ(fake.early_destroys, 0u);
}

TEST_F(ResizePlainRetirementTest, TrackedAndUntrackedImagesStillRequireIdle) {
  Register(first, VK_NULL_HANDLE, 2);
  ASSERT_EQ(Show(first, 0), VK_SUCCESS);
  fake.present_result = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  ASSERT_EQ(Show(first, 1), VK_ERROR_DEVICE_LOST);
  Register(second, first);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  EXPECT_EQ(fake.idle_calls, 1u);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  fake.present_result = VK_SUCCESS;
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 2u);
  EXPECT_EQ(fake.early_destroys, 0u);
}

TEST_F(ResizePlainRetirementTest, LatePredecessorPresentNeedsNewerProof) {
  Register(first, VK_NULL_HANDLE, 2);
  ASSERT_EQ(Show(first, 0), VK_SUCCESS);
  Register(second, first);
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  // An image acquired before retirement can be presented afterwards.
  ASSERT_EQ(Show(first, 1), VK_SUCCESS);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 2u);
}

TEST_F(ResizePlainRetirementTest, UnrelatedPresentDoesNotReleasePredecessor) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  Register(third);
  unsigned callbacks = 0;
  compositor.DestroySwapchain(device, first, [&] { ++callbacks; });
  ASSERT_EQ(Show(third), VK_SUCCESS);
  Complete(third);
  EXPECT_EQ(callbacks, 0u);
  EXPECT_EQ(fake.destroyed, 0u);
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(callbacks, 1u);
  EXPECT_EQ(fake.destroyed, 1u);
}

TEST_F(ResizePlainRetirementTest, LastSuccessorDestroyedReleasesOrphanedHostChains) {
  Register(first);
  ASSERT_EQ(Show(first), VK_SUCCESS);
  Register(second, first);
  auto callbacks = std::make_shared<unsigned>(0);
  compositor.DestroySwapchain(device, first, [callbacks] { ++*callbacks; });
  ASSERT_EQ(Show(second), VK_SUCCESS);
  Register(third, second);
  compositor.DestroySwapchain(device, second, [callbacks] { ++*callbacks; });
  ASSERT_EQ(Show(third), VK_SUCCESS);
  EXPECT_EQ(*callbacks, 0u);
  // No replacement can now provide WSI proof. Host chains should not remain
  // parked forever, but their unproven wait semaphores must stay alive.
  compositor.DestroySwapchain(device, third, [callbacks] { ++*callbacks; });
  EXPECT_EQ(*callbacks, 3u);
  EXPECT_EQ(fake.idle_calls, 1u);
  EXPECT_EQ(fake.destroyed, 0u);
  EXPECT_EQ(fake.early_destroys, 0u);
}

}  // namespace
}  // namespace mocktail::graphics
