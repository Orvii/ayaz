#include "mocktail/graphics/vulkan_text_overlay_compositor.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace mocktail::graphics {
namespace {

template <typename T>
T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}

struct NativeDispatch {
  struct Submit {
    VkQueue queue;
    std::vector<VkSemaphore> waits;
    VkSemaphore signal;
  };
  VkResult submit_result = VK_SUCCESS;
  VkResult present_result = VK_SUCCESS;
  VkResult idle_result = VK_SUCCESS;
  unsigned idle_calls = 0;
  unsigned unexpected_queries = 0;
  std::vector<VkSemaphore> created;
  std::vector<VkSemaphore> destroyed;
  std::vector<Submit> submits;
  std::vector<VkSemaphore> presented;
};
NativeDispatch* dispatch = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(
    VkDevice, const VkSemaphoreCreateInfo* info,
    const VkAllocationCallbacks*, VkSemaphore* semaphore) {
  EXPECT_EQ(info->sType, VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO);
  EXPECT_EQ(info->pNext, nullptr);
  EXPECT_EQ(info->flags, 0u);
  *semaphore = Handle<VkSemaphore>(0x100 + dispatch->created.size());
  dispatch->created.push_back(*semaphore);
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySemaphore(
    VkDevice, VkSemaphore semaphore, const VkAllocationCallbacks*) {
  EXPECT_GT(dispatch->idle_calls, 0u);
  EXPECT_TRUE(dispatch->idle_result == VK_SUCCESS ||
              dispatch->idle_result == VK_ERROR_DEVICE_LOST);
  dispatch->destroyed.push_back(semaphore);
}

VKAPI_ATTR VkResult VKAPI_CALL Submit(
    VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits, VkFence fence) {
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(fence, VK_NULL_HANDLE);
  EXPECT_EQ(submits[0].commandBufferCount, 0u);
  EXPECT_EQ(submits[0].signalSemaphoreCount, 1u);
  for (std::uint32_t i = 0; i < submits[0].waitSemaphoreCount; ++i) {
    EXPECT_EQ(submits[0].pWaitDstStageMask[i], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  }
  dispatch->submits.push_back({queue,
      {submits[0].pWaitSemaphores,
       submits[0].pWaitSemaphores + submits[0].waitSemaphoreCount},
      submits[0].pSignalSemaphores[0]});
  return dispatch->submit_result;
}

VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) {
  ++dispatch->idle_calls;
  return dispatch->idle_result;
}

VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue, const VkPresentInfoKHR* info) {
  EXPECT_EQ(info->waitSemaphoreCount, 1u);
  dispatch->presented.push_back(info->pWaitSemaphores[0]);
  if (info->pResults != nullptr) info->pResults[0] = dispatch->present_result;
  return dispatch->present_result;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice, const char* name) {
#define HOST_PROC(vk_name, function) \
  if (std::strcmp(name, vk_name) == 0) \
    return reinterpret_cast<PFN_vkVoidFunction>(function)
  HOST_PROC("vkQueueSubmit", Submit);
  HOST_PROC("vkQueueWaitIdle", QueueIdle);
  HOST_PROC("vkDeviceWaitIdle", DeviceIdle);
  HOST_PROC("vkCreateSemaphore", CreateSemaphore);
  HOST_PROC("vkDestroySemaphore", DestroySemaphore);
#undef HOST_PROC
  ++dispatch->unexpected_queries;
  return nullptr;
}

class VulkanPlainPresentRegistrationTest : public testing::Test {
 protected:
  void SetUp() override { dispatch = &native; }
  void TearDown() override {
    native.idle_result = VK_SUCCESS;
    EXPECT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
    EXPECT_EQ(native.unexpected_queries, 0u);
    dispatch = nullptr;
  }

  void Register(bool drawable = true) {
    // No instance, feature chain, extensions, or libplacebo device exists.
    ASSERT_TRUE(compositor.RegisterPresentationDevice(device, 3, DeviceProc));
    ASSERT_TRUE(compositor.RegisterQueue(device, queue, 3, 0));
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.imageFormat = drawable ? VK_FORMAT_B8G8R8A8_UNORM
                               : VK_FORMAT_A2B10G10R10_UNORM_PACK32;
    info.imageExtent = {1280, 720};
    info.imageArrayLayers = drawable ? 1 : 2;
    info.imageUsage = drawable ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT
                              : VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = drawable ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                : VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR;
    const VkImage images[] = {Handle<VkImage>(0x81), Handle<VkImage>(0x82),
                              Handle<VkImage>(0x83)};
    ASSERT_TRUE(compositor.RegisterSwapchain(device, swapchain, info, images, 3));
  }

  VkResult PresentImage(std::uint32_t index, VkSemaphore guest,
                        VkQueue present_queue = VK_NULL_HANDLE) {
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &guest;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain;
    info.pImageIndices = &index;
    return compositor.QueuePresent(
        present_queue != VK_NULL_HANDLE ? present_queue : queue, &info, Present);
  }

  NativeDispatch native;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Handle<VkDevice>(0x41);
  const VkQueue queue = Handle<VkQueue>(0x51);
  const VkSwapchainKHR swapchain = Handle<VkSwapchainKHR>(0x61);
};

TEST_F(VulkanPlainPresentRegistrationTest, BridgesPerImageWithNoOverlayImport) {
  Register();
  const VkSemaphore guest[] = {Handle<VkSemaphore>(0x21),
                               Handle<VkSemaphore>(0x22)};
  const std::uint32_t indices[] = {0, 1, 2, 0};
  for (unsigned i = 0; i < 4; ++i) {
    ASSERT_EQ(PresentImage(indices[i], guest[i % 2]), VK_SUCCESS);
  }
  ASSERT_EQ(native.created.size(), 3u);
  ASSERT_EQ(native.submits.size(), 4u);
  ASSERT_EQ(native.presented.size(), 4u);
  for (unsigned i = 0; i < 4; ++i) {
    EXPECT_EQ(native.submits[i].queue, queue);
    EXPECT_EQ(native.submits[i].waits,
              std::vector<VkSemaphore>{guest[i % 2]});
    EXPECT_EQ(native.submits[i].signal, native.created[indices[i]]);
    EXPECT_EQ(native.presented[i], native.created[indices[i]]);
    EXPECT_NE(native.presented[i], guest[i % 2]);
  }
}

TEST_F(VulkanPlainPresentRegistrationTest, MissingRegistrationExposesGuestWait) {
  // Negative control: this is the former overlay-disabled adapter path.
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  ASSERT_EQ(PresentImage(0, guest), VK_SUCCESS);
  EXPECT_TRUE(native.created.empty());
  EXPECT_TRUE(native.submits.empty());
  EXPECT_EQ(native.presented, std::vector<VkSemaphore>{guest});
}

TEST_F(VulkanPlainPresentRegistrationTest, DrawingLimitationsKeepBridge) {
  Register(false);
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  ASSERT_EQ(PresentImage(1, guest), VK_SUCCESS);
  ASSERT_EQ(native.created.size(), 1u);
  EXPECT_EQ(native.presented, native.created);
}

TEST_F(VulkanPlainPresentRegistrationTest, OtherQueueKeepsOriginalDispatch) {
  Register();
  const VkQueue other = Handle<VkQueue>(0x52);
  ASSERT_TRUE(compositor.RegisterQueue(device, other, 3, 1));
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  ASSERT_EQ(PresentImage(0, guest, other), VK_SUCCESS);
  EXPECT_TRUE(native.created.empty());
  EXPECT_TRUE(native.submits.empty());
  EXPECT_EQ(native.presented, std::vector<VkSemaphore>{guest});
}

TEST_F(VulkanPlainPresentRegistrationTest, BridgeOomKeepsOriginalWaitsForRetry) {
  Register();
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  native.submit_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  EXPECT_EQ(PresentImage(0, guest), VK_ERROR_OUT_OF_HOST_MEMORY);
  EXPECT_TRUE(native.presented.empty());
  native.submit_result = VK_SUCCESS;
  EXPECT_EQ(PresentImage(0, guest), VK_SUCCESS);
  EXPECT_EQ(native.created.size(), 1u);
  EXPECT_EQ(native.presented, native.created);
}

TEST_F(VulkanPlainPresentRegistrationTest, FailedPresentDoesNotResignalSlot) {
  Register();
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  native.present_result = VK_ERROR_OUT_OF_DATE_KHR;
  EXPECT_EQ(PresentImage(0, guest), VK_ERROR_OUT_OF_DATE_KHR);
  native.present_result = VK_SUCCESS;
  EXPECT_EQ(PresentImage(0, guest), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(native.submits.size(), 1u);
  EXPECT_EQ(native.presented.size(), 1u);
}

TEST_F(VulkanPlainPresentRegistrationTest, DeviceLossAllowsNativeCleanup) {
  Register();
  ASSERT_EQ(PresentImage(0, Handle<VkSemaphore>(0x21)), VK_SUCCESS);
  native.idle_result = VK_ERROR_DEVICE_LOST;
  EXPECT_EQ(compositor.DestroyDevice(device), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(native.destroyed, native.created);
}

}  // namespace
}  // namespace mocktail::graphics
