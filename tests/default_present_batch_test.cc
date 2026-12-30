#include "mocktail/graphics/vulkan_text_overlay_compositor.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>

namespace mocktail::graphics {
namespace {
template <typename T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
struct Driver {
  unsigned pools = 0, pool_destroys = 0, submits = 0, presents = 0;
  unsigned recorded = 0, idle = 0;
  bool fail_recording = false;
  VkSemaphore ready = VK_NULL_HANDLE;
};
Driver* driver;
VKAPI_ATTR VkResult VKAPI_CALL CreatePool(VkDevice, const VkCommandPoolCreateInfo* info,
    const VkAllocationCallbacks*, VkCommandPool* pool) {
  EXPECT_EQ(info->queueFamilyIndex, 3u);
  ++driver->pools;
  *pool = Handle<VkCommandPool>(20);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {
  EXPECT_TRUE(driver->fail_recording || driver->idle > 0);
  ++driver->pool_destroys;
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkCommandBufferAllocateInfo* info,
    VkCommandBuffer* command) {
  EXPECT_EQ(info->level, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
  EXPECT_EQ(info->commandBufferCount, 1u);
  *command = Handle<VkCommandBuffer>(21);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Begin(VkCommandBuffer, const VkCommandBufferBeginInfo* info) {
  EXPECT_EQ(info->flags, VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL End(VkCommandBuffer) {
  return driver->fail_recording ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(VkDevice, const VkSemaphoreCreateInfo*,
    const VkAllocationCallbacks*, VkSemaphore* semaphore) {
  *semaphore = driver->ready = Handle<VkSemaphore>(22);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroySemaphore(VkDevice, VkSemaphore, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue, uint32_t count, const VkSubmitInfo* info, VkFence fence) {
  ++driver->submits;
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(fence, VK_NULL_HANDLE);
  EXPECT_EQ(info->waitSemaphoreCount, 1u);
  EXPECT_EQ(info->pWaitSemaphores[0], Handle<VkSemaphore>(30));
  EXPECT_EQ(info->pWaitDstStageMask[0], VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  EXPECT_EQ(info->signalSemaphoreCount, 1u);
  EXPECT_EQ(info->pSignalSemaphores[0], driver->ready);
  if (info->commandBufferCount) {
    ++driver->recorded;
    EXPECT_EQ(info->commandBufferCount, 1u);
    EXPECT_EQ(info->pCommandBuffers[0], Handle<VkCommandBuffer>(21));
  }
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) { ++driver->idle; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Present(VkQueue, const VkPresentInfoKHR* info) {
  ++driver->presents;
  if (driver->submits && info->waitSemaphoreCount) {
    EXPECT_EQ(info->waitSemaphoreCount, 1u);
    EXPECT_EQ(info->pWaitSemaphores[0], driver->ready);
  }
  return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  MAP("vkCreateCommandPool", CreatePool);
  MAP("vkDestroyCommandPool", DestroyPool);
  MAP("vkAllocateCommandBuffers", Allocate);
  MAP("vkBeginCommandBuffer", Begin);
  MAP("vkEndCommandBuffer", End);
  MAP("vkCreateSemaphore", CreateSemaphore);
  MAP("vkDestroySemaphore", DestroySemaphore);
  MAP("vkQueueSubmit", Submit);
  MAP("vkQueueWaitIdle", QueueIdle);
  MAP("vkDeviceWaitIdle", DeviceIdle);
#undef MAP
  return nullptr;
}
class DefaultPresentBatchTest : public testing::Test {
 protected:
  void SetUp() override { driver = &fake; }
  void TearDown() override {
    EXPECT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
    driver = nullptr;
  }
  void Register(bool defer, unsigned family = 3) {
    ASSERT_TRUE(compositor.RegisterPresentationDevice(device, 3, Get, defer));
    ASSERT_TRUE(compositor.RegisterQueue(device, queue, family, 0));
    VkSwapchainCreateInfoKHR ci{};
    ci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    ci.imageExtent = {64, 64};
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const VkImage image = Handle<VkImage>(4);
    ASSERT_TRUE(compositor.RegisterSwapchain(device, chain, ci, &image, 1));
  }
  VkResult Show(bool wait = true) {
    const uint32_t index = 0;
    const auto guest = Handle<VkSemaphore>(30);
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    info.waitSemaphoreCount = wait ? 1 : 0;
    info.pWaitSemaphores = wait ? &guest : nullptr;
    return compositor.QueuePresent(queue, &info, Present);
  }
  Driver fake;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Handle<VkDevice>(1);
  const VkQueue queue = Handle<VkQueue>(2);
  const VkSwapchainKHR chain = Handle<VkSwapchainKHR>(3);
};

TEST_F(DefaultPresentBatchTest, RecordedBridgeWithoutHaswellRetirementPolicy) {
  Register(false);
  ASSERT_EQ(Show(), VK_SUCCESS);
  EXPECT_EQ(fake.recorded, 1u);
  EXPECT_EQ(fake.presents, 1u);
  EXPECT_EQ(fake.pools, 1u);
  EXPECT_EQ(fake.pool_destroys, 0u);
  ASSERT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
  EXPECT_EQ(fake.pool_destroys, 1u);
}

TEST_F(DefaultPresentBatchTest, RecordedBridgeWithHaswellRetirementPolicy) {
  Register(true);
  ASSERT_EQ(Show(), VK_SUCCESS);
  EXPECT_EQ(fake.recorded, 1u);
  EXPECT_EQ(fake.pools, 1u);
}

TEST_F(DefaultPresentBatchTest, NoWaitDoesNotManufactureBridge) {
  Register(false);
  ASSERT_EQ(Show(false), VK_SUCCESS);
  EXPECT_EQ(fake.submits, 0u);
  EXPECT_EQ(fake.pools, 0u);
  EXPECT_EQ(fake.presents, 1u);
  ASSERT_EQ(Show(), VK_SUCCESS);
  EXPECT_EQ(fake.recorded, 1u);
}

TEST_F(DefaultPresentBatchTest, IneligibleQueueDoesNotCreateBatch) {
  Register(false, 4);
  ASSERT_EQ(Show(), VK_SUCCESS);
  EXPECT_EQ(fake.submits, 0u);
  EXPECT_EQ(fake.pools, 0u);
  EXPECT_EQ(fake.presents, 1u);
}

TEST_F(DefaultPresentBatchTest, RecordingFailureKeepsOriginalWaitSignalChain) {
  fake.fail_recording = true;
  Register(false);
  ASSERT_EQ(Show(), VK_SUCCESS);
  EXPECT_EQ(fake.pools, 1u);
  EXPECT_EQ(fake.pool_destroys, 1u);
  EXPECT_EQ(fake.submits, 1u);
  EXPECT_EQ(fake.recorded, 0u);
  EXPECT_EQ(fake.presents, 1u);
}
}  // namespace
}  // namespace mocktail::graphics
