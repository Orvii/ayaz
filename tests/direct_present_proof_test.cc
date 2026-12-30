#include "mocktail/graphics/vulkan_text_overlay_compositor.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>
#include <memory>
#include <set>

namespace mocktail::graphics {
namespace {
template <typename T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
struct Driver {
  unsigned submits = 0;
  unsigned creates = 0;
  unsigned destroys = 0;
  unsigned early = 0;
  std::set<VkSemaphore> pending;
  VkResult result = VK_SUCCESS;
  VkResult chain_result = VK_SUCCESS;
  VkResult other_result = VK_SUCCESS;
};
Driver* driver;
VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue, uint32_t, const VkSubmitInfo*, VkFence) {
  ++driver->submits;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkSemaphoreCreateInfo*,
    const VkAllocationCallbacks*, VkSemaphore* semaphore) {
  *semaphore = Handle<VkSemaphore>(100 + driver->creates++);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks*) {
  if (driver->pending.count(semaphore)) ++driver->early;
  ++driver->destroys;
}
VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue, const VkPresentInfoKHR* info) {
  if (driver->result == VK_SUCCESS || driver->result == VK_SUBOPTIMAL_KHR ||
      driver->result == VK_ERROR_OUT_OF_DATE_KHR)
    for (uint32_t i = 0; i < info->waitSemaphoreCount; ++i)
      driver->pending.insert(info->pWaitSemaphores[i]);
  if (info->pResults)
    for (uint32_t i = 0; i < info->swapchainCount; ++i)
      info->pResults[i] = i == 0 ? driver->chain_result : driver->other_result;
  return driver->result;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  MAP("vkQueueSubmit", Submit);
  MAP("vkCreateSemaphore", Create);
  MAP("vkDestroySemaphore", Destroy);
  MAP("vkQueueWaitIdle", QueueIdle);
  MAP("vkDeviceWaitIdle", DeviceIdle);
#undef MAP
  return nullptr;
}
class DirectPresentProofTest : public testing::Test {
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
  void Register(VkSwapchainKHR chain, VkSwapchainKHR predecessor = VK_NULL_HANDLE) {
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.oldSwapchain = predecessor;
    info.imageExtent = {64, 64};
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const auto image = Handle<VkImage>(200);
    ASSERT_TRUE(compositor.RegisterSwapchain(device, chain, info, &image, 1));
  }
  VkResult Show(VkSwapchainKHR chain, bool bridge) {
    const auto guest = Handle<VkSemaphore>(300);
    const uint32_t index = 0;
    VkResult individual = VK_SUCCESS;
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = bridge ? 1 : 0;
    info.pWaitSemaphores = bridge ? &guest : nullptr;
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    info.pResults = &individual;
    return compositor.QueuePresent(queue, &info, Present);
  }
  VkResult ShowPair(VkSwapchainKHR a, VkSwapchainKHR b) {
    const VkSwapchainKHR chains[] = {a, b};
    const uint32_t indices[] = {0, 0};
    VkResult results[] = {VK_SUCCESS, VK_SUCCESS};
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.swapchainCount = 2;
    info.pSwapchains = chains;
    info.pImageIndices = indices;
    info.pResults = results;
    return compositor.QueuePresent(queue, &info, Present);
  }
  void Complete(VkSwapchainKHR chain, bool signalled = true) {
    compositor.NoteAcquire(device, chain, 0, VK_NULL_HANDLE, proof);
    if (signalled) fake.pending.clear();
    compositor.NoteAcquireFence(device, proof, signalled);
  }
  std::shared_ptr<unsigned> RetireFirst() {
    auto count = std::make_shared<unsigned>(0);
    EXPECT_EQ(compositor.DestroySwapchain(device, first, [count] { ++*count; }),
              VK_SUCCESS);
    return count;
  }
  Driver fake;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Handle<VkDevice>(1);
  const VkQueue queue = Handle<VkQueue>(2);
  const VkSwapchainKHR first = Handle<VkSwapchainKHR>(3);
  const VkSwapchainKHR second = Handle<VkSwapchainKHR>(4);
  const VkFence proof = Handle<VkFence>(5);
  const VkSwapchainKHR unrelated = Handle<VkSwapchainKHR>(6);
};

TEST_F(DirectPresentProofTest, DirectReplacementReclaimsOwnedPredecessorAfterAcquire) {
  Register(first);
  ASSERT_EQ(Show(first, true), VK_SUCCESS);
  Register(second, first);
  auto count = RetireFirst();
  ASSERT_EQ(*count, 0u);
  ASSERT_EQ(Show(second, false), VK_SUCCESS);
  EXPECT_EQ(fake.submits, 1u);
  EXPECT_EQ(fake.creates, 1u);
  EXPECT_EQ(*count, 0u);
  Complete(second);
  EXPECT_EQ(*count, 1u);
  EXPECT_EQ(fake.destroys, 1u);
  EXPECT_EQ(fake.early, 0u);
}

TEST_F(DirectPresentProofTest, UnsuccessfulDirectReplacementCannotReleasePredecessor) {
  Register(first);
  ASSERT_EQ(Show(first, true), VK_SUCCESS);
  Register(second, first);
  auto count = RetireFirst();
  fake.result = fake.chain_result = VK_ERROR_OUT_OF_DATE_KHR;
  ASSERT_EQ(Show(second, false), VK_ERROR_OUT_OF_DATE_KHR);
  Complete(second);
  EXPECT_EQ(*count, 0u);
  EXPECT_EQ(fake.destroys, 0u);
  fake.result = fake.chain_result = VK_SUCCESS;
  ASSERT_EQ(Show(second, false), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(*count, 1u);
}

TEST_F(DirectPresentProofTest, DirectOnlyPredecessorOwnsNoAdapterWait) {
  Register(first);
  ASSERT_EQ(Show(first, false), VK_SUCCESS);
  Register(second, first);
  auto count = RetireFirst();
  EXPECT_EQ(*count, 1u);
  EXPECT_EQ(fake.submits, 0u);
  EXPECT_EQ(fake.creates, 0u);
  EXPECT_EQ(fake.destroys, 0u);
}

TEST_F(DirectPresentProofTest, UnsignalledFenceDoesNotProveDirectReplacement) {
  Register(first);
  ASSERT_EQ(Show(first, true), VK_SUCCESS);
  Register(second, first);
  auto count = RetireFirst();
  ASSERT_EQ(Show(second, false), VK_SUCCESS);
  Complete(second, false);
  EXPECT_EQ(*count, 0u);
  EXPECT_EQ(fake.destroys, 0u);
  fake.pending.clear();
  compositor.NoteAcquireFence(device, proof, true);
  EXPECT_EQ(*count, 0u);  // Reset invalidated that fence generation.
  ASSERT_EQ(Show(second, false), VK_SUCCESS);
  Complete(second);
  EXPECT_EQ(*count, 1u);
}

TEST_F(DirectPresentProofTest, PerChainFailureDoesNotProveReplacement) {
  Register(first);
  ASSERT_EQ(Show(first, true), VK_SUCCESS);
  Register(second, first);
  auto count = RetireFirst();
  Register(unrelated);
  fake.result = fake.chain_result = VK_ERROR_OUT_OF_DATE_KHR;
  ASSERT_EQ(ShowPair(second, unrelated), VK_ERROR_OUT_OF_DATE_KHR);
  Complete(second);
  EXPECT_EQ(*count, 0u);
  EXPECT_EQ(fake.destroys, 0u);
}

TEST_F(DirectPresentProofTest, SuccessfulChainInMixedResultStillProvidesProof) {
  Register(first);
  ASSERT_EQ(Show(first, true), VK_SUCCESS);
  Register(second, first);
  Register(unrelated);
  auto count = RetireFirst();
  fake.result = fake.other_result = VK_ERROR_OUT_OF_DATE_KHR;
  ASSERT_EQ(ShowPair(second, unrelated), VK_ERROR_OUT_OF_DATE_KHR);
  EXPECT_EQ(*count, 0u);
  Complete(second);
  EXPECT_EQ(*count, 1u);
  EXPECT_EQ(fake.destroys, 1u);
}
}  // namespace
}  // namespace mocktail::graphics
