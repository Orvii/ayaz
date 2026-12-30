#include "../src/graphics/plain_present_batch.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>

namespace mocktail::graphics::detail {
namespace {
template <typename T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
struct Driver {
  bool fail_end = false;
  unsigned creates = 0;
  unsigned destroys = 0;
  unsigned submits = 0;
  unsigned commands = 0;
  uint32_t family = 0;
  VkCommandBufferUsageFlags usage = 0;
  VkSemaphore wait = VK_NULL_HANDLE;
  VkSemaphore signal = VK_NULL_HANDLE;
  VkPipelineStageFlags stage = 0;
};
Driver* driver;
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkCommandPoolCreateInfo* info,
    const VkAllocationCallbacks*, VkCommandPool* out) {
  ++driver->creates;
  driver->family = info->queueFamilyIndex;
  *out = Handle<VkCommandPool>(4);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {
  ++driver->destroys;
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkCommandBufferAllocateInfo* info,
    VkCommandBuffer* out) {
  EXPECT_EQ(info->level, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
  EXPECT_EQ(info->commandBufferCount, 1u);
  *out = Handle<VkCommandBuffer>(5);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Begin(VkCommandBuffer, const VkCommandBufferBeginInfo* info) {
  driver->usage = info->flags;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL End(VkCommandBuffer) {
  return driver->fail_end ? VK_ERROR_OUT_OF_DEVICE_MEMORY : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Submit(VkQueue, uint32_t count, const VkSubmitInfo* info,
    VkFence fence) {
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(fence, VK_NULL_HANDLE);
  ++driver->submits;
  driver->commands = info->commandBufferCount;
  if (driver->commands) EXPECT_EQ(info->pCommandBuffers[0], Handle<VkCommandBuffer>(5));
  EXPECT_EQ(info->waitSemaphoreCount, 1u);
  EXPECT_EQ(info->signalSemaphoreCount, 1u);
  driver->wait = info->pWaitSemaphores[0];
  driver->signal = info->pSignalSemaphores[0];
  driver->stage = info->pWaitDstStageMask[0];
  return VK_SUCCESS;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  MAP("vkCreateCommandPool", Create);
  MAP("vkDestroyCommandPool", Destroy);
  MAP("vkAllocateCommandBuffers", Allocate);
  MAP("vkBeginCommandBuffer", Begin);
  MAP("vkEndCommandBuffer", End);
#undef MAP
  return nullptr;
}
class PlainPresentBatchTest : public testing::Test {
 protected:
  void SetUp() override {
    driver = &fake;
    info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    info.waitSemaphoreCount = info.signalSemaphoreCount = 1;
    info.pWaitSemaphores = &wait;
    info.pSignalSemaphores = &signal;
    info.pWaitDstStageMask = &stage;
  }
  void TearDown() override {
    batch.ResetAfterIdle();
    driver = nullptr;
  }
  void CheckDependencies() {
    EXPECT_EQ(fake.wait, wait);
    EXPECT_EQ(fake.signal, signal);
    EXPECT_EQ(fake.stage, stage);
    EXPECT_EQ(info.commandBufferCount, 0u);
    EXPECT_EQ(info.pCommandBuffers, nullptr);
  }
  Driver fake;
  PlainPresentBatch batch;
  VkSubmitInfo info{};
  const VkDevice device = Handle<VkDevice>(1);
  const VkQueue queue = Handle<VkQueue>(2);
  const VkSemaphore wait = Handle<VkSemaphore>(6);
  const VkSemaphore signal = Handle<VkSemaphore>(7);
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
};
TEST_F(PlainPresentBatchTest, RecordedBatchPreservesWaitsAndSignals) {
  ASSERT_TRUE(batch.Init(device, 3, Get));
  EXPECT_EQ(fake.family, 3u);
  EXPECT_EQ(fake.usage, VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT);
  for (int i = 0; i < 2; ++i) {
    ASSERT_EQ(batch.Submit(queue, &info, Submit), VK_SUCCESS);
    EXPECT_EQ(fake.commands, 1u);
    CheckDependencies();
  }
  EXPECT_EQ(fake.creates, 1u);
  EXPECT_EQ(fake.destroys, 0u);
  batch.ResetAfterIdle();
  EXPECT_EQ(fake.destroys, 1u);
  EXPECT_FALSE(batch.Active());
}
TEST_F(PlainPresentBatchTest, FailedRecordingRetainsEmptyFallback) {
  fake.fail_end = true;
  EXPECT_FALSE(batch.Init(device, 3, Get));
  EXPECT_EQ(fake.destroys, 1u);
  ASSERT_EQ(batch.Submit(queue, &info, Submit), VK_SUCCESS);
  EXPECT_EQ(fake.commands, 0u);
  CheckDependencies();
}
TEST_F(PlainPresentBatchTest, DefaultPathDoesNotCreateCommands) {
  ASSERT_EQ(batch.Submit(queue, &info, Submit), VK_SUCCESS);
  EXPECT_EQ(fake.creates, 0u);
  EXPECT_EQ(fake.commands, 0u);
  CheckDependencies();
}
}
}
