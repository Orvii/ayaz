#include "../src/graphics/native_atlas_layout.h"

#include <gtest/gtest.h>
#include <cstring>

namespace mocktail::graphics::detail {
namespace {
template<class T> T H(uintptr_t n) { return reinterpret_cast<T>(n); }
const auto device = H<VkDevice>(1);
const auto atlas = H<VkImage>(2);
const auto a = H<VkCommandBuffer>(3);
const auto b = H<VkCommandBuffer>(4);
const auto pool = H<VkCommandPool>(5);
std::vector<VkImageMemoryBarrier> emitted;
unsigned allocations = 0, frees = 0, destroys = 0;
VKAPI_ATTR VkResult VKAPI_CALL CreatePool(VkDevice, const VkCommandPoolCreateInfo* i,
    const VkAllocationCallbacks*, VkCommandPool* p) {
  EXPECT_EQ(i->queueFamilyIndex, 0u);
  *p = pool;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyPool(VkDevice, VkCommandPool p,
    const VkAllocationCallbacks*) { EXPECT_EQ(p, pool); ++destroys; }
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkCommandBufferAllocateInfo* i,
    VkCommandBuffer* out) {
  EXPECT_EQ(i->level, VK_COMMAND_BUFFER_LEVEL_PRIMARY);
  EXPECT_EQ(i->commandPool, pool);
  *out = H<VkCommandBuffer>(100 + ++allocations);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkCommandPool, uint32_t n,
    const VkCommandBuffer*) { frees += n; }
VKAPI_ATTR VkResult VKAPI_CALL Begin(VkCommandBuffer, const VkCommandBufferBeginInfo* i) {
  EXPECT_EQ(i->flags, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL End(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL Barrier(VkCommandBuffer, VkPipelineStageFlags src,
    VkPipelineStageFlags dst, VkDependencyFlags, uint32_t, const VkMemoryBarrier*,
    uint32_t, const VkBufferMemoryBarrier*, uint32_t n, const VkImageMemoryBarrier* p) {
  EXPECT_EQ(src, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT);
  EXPECT_EQ(dst, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  emitted.insert(emitted.end(), p, p + n);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateCommandPool", CreatePool);
  PROC("vkDestroyCommandPool", DestroyPool);
  PROC("vkAllocateCommandBuffers", Allocate);
  PROC("vkFreeCommandBuffers", Free);
  PROC("vkBeginCommandBuffer", Begin);
  PROC("vkEndCommandBuffer", End);
  PROC("vkCmdPipelineBarrier", Barrier);
#undef PROC
  return nullptr;
}
VkImageCreateInfo Image() {
  VkImageCreateInfo i{};
  i.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  i.imageType = VK_IMAGE_TYPE_3D;
  i.format = VK_FORMAT_R8G8B8A8_UNORM;
  i.extent = {256, 256, 64};
  i.mipLevels = i.arrayLayers = 1;
  i.samples = VK_SAMPLE_COUNT_1_BIT;
  i.tiling = VK_IMAGE_TILING_OPTIMAL;
  i.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
            VK_IMAGE_USAGE_SAMPLED_BIT;
  i.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  i.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  return i;
}
VkImageMemoryBarrier Upload(VkImageLayout old = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
  VkImageMemoryBarrier i{};
  i.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  i.image = atlas;
  i.oldLayout = old;
  i.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  i.srcQueueFamilyIndex = i.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  i.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return i;
}
VkSubmitInfo Submit(const VkCommandBuffer* p, unsigned n = 1) {
  VkSubmitInfo i{};
  i.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  i.commandBufferCount = n;
  i.pCommandBuffers = p;
  return i;
}
class NativeAtlasLayoutTest : public ::testing::Test {
 protected:
  NativeAtlasLayouts layouts;
  void SetUp() override {
    emitted.clear();
    allocations = frees = destroys = 0;
    layouts.Enable(device, 0, Get);
    layouts.Created(device, atlas, Image());
  }
  void TearDown() override { layouts.DestroyDevice(device); }
  void Record(VkCommandBuffer cmd, VkImageLayout old = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL) {
    const auto barrier = Upload(old);
    layouts.Record(device, cmd, 1, &barrier);
  }
};

TEST_F(NativeAtlasLayoutTest, PrependsOnlyOncePreservingGuestSubmit) {
  Record(a);
  const VkSemaphore wait = H<VkSemaphore>(6), signal = H<VkSemaphore>(7);
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
  auto submit = Submit(&a);
  submit.waitSemaphoreCount = submit.signalSemaphoreCount = 1;
  submit.pWaitSemaphores = &wait;
  submit.pWaitDstStageMask = &stage;
  submit.pSignalSemaphores = &signal;
  auto forward = [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host->commandBufferCount, 2u);
    EXPECT_NE(host->pCommandBuffers[0], a);
    EXPECT_EQ(host->pCommandBuffers[1], a);
    EXPECT_EQ(host->pWaitSemaphores, &wait);
    EXPECT_EQ(host->pWaitDstStageMask, &stage);
    EXPECT_EQ(host->pSignalSemaphores, &signal);
    return VK_SUCCESS;
  };
  EXPECT_EQ(layouts.Forward(device, 1, &submit, forward), VK_SUCCESS);
  ASSERT_EQ(emitted.size(), 1u);
  EXPECT_EQ(emitted[0].oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
  EXPECT_EQ(emitted[0].newLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  EXPECT_EQ(emitted[0].image, atlas);
  EXPECT_EQ(emitted[0].dstAccessMask, VK_ACCESS_SHADER_READ_BIT);
  EXPECT_EQ(submit.commandBufferCount, 1u);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(allocations, 1u);
  EXPECT_EQ(frees, 0u);
}

TEST_F(NativeAtlasLayoutTest, SubmissionOrderWinsOverRecordingOrder) {
  Record(b);
  Record(a, VK_IMAGE_LAYOUT_UNDEFINED);
  VkCommandBuffer order[] = {a, b};
  const auto submit = Submit(order, 2);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_TRUE(emitted.empty());
  const auto repeat = Submit(&b);
  EXPECT_EQ(layouts.Forward(device, 1, &repeat, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &repeat);
    return VK_SUCCESS;
  }), VK_SUCCESS);
}

TEST_F(NativeAtlasLayoutTest, SecondaryOrderAndOomRetry) {
  Record(b);
  layouts.Execute(device, a, 1, &b);
  Record(a, VK_IMAGE_LAYOUT_UNDEFINED);
  const auto submit = Submit(&a);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host->commandBufferCount, 2u);
    return VK_ERROR_OUT_OF_DEVICE_MEMORY;
  }), VK_ERROR_OUT_OF_DEVICE_MEMORY);
  EXPECT_EQ(frees, 1u);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host->commandBufferCount, 2u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(allocations, 2u);
  EXPECT_EQ(frees, 1u);
}

TEST_F(NativeAtlasLayoutTest, ReusedImageHandleDoesNotMatchOldRecording) {
  Record(a);
  layouts.Destroyed(device, atlas);
  layouts.Created(device, atlas, Image());
  const auto old = Submit(&a);
  EXPECT_EQ(layouts.Forward(device, 1, &old, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &old);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  layouts.Reset(a);
  Record(a);
  EXPECT_EQ(layouts.Forward(device, 1, &old, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host->commandBufferCount, 2u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(allocations, 1u);
}

TEST_F(NativeAtlasLayoutTest, ModernSubmitRetainsWaitsAndDeviceMask) {
  Record(a);
  VkCommandBufferSubmitInfo command{};
  command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  command.commandBuffer = a;
  command.deviceMask = 1;
  VkSemaphoreSubmitInfo wait{};
  wait.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
  wait.semaphore = H<VkSemaphore>(8);
  wait.stageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  VkSubmitInfo2 submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit.commandBufferInfoCount = submit.waitSemaphoreInfoCount = 1;
  submit.pCommandBufferInfos = &command;
  submit.pWaitSemaphoreInfos = &wait;
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo2* host) {
    EXPECT_EQ(host->commandBufferInfoCount, 2u);
    EXPECT_EQ(host->pCommandBufferInfos[0].deviceMask, 1u);
    EXPECT_EQ(host->pCommandBufferInfos[1].commandBuffer, a);
    EXPECT_EQ(host->pWaitSemaphoreInfos, &wait);
    return VK_SUCCESS;
  }), VK_SUCCESS);
}

TEST_F(NativeAtlasLayoutTest, UnsupportedOwnershipAndImageAreNotRepaired) {
  auto barrier = Upload();
  barrier.dstQueueFamilyIndex = 2;
  layouts.Record(device, a, 1, &barrier);
  auto other = Image();
  other.extent.depth = 32;
  EXPECT_FALSE(NativeAtlasLayouts::Candidate(other));
  const auto submit = Submit(&a);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_TRUE(emitted.empty());
}
TEST_F(NativeAtlasLayoutTest, EarlierSubmitInSameCallWins) {
  Record(b);
  Record(a, VK_IMAGE_LAYOUT_UNDEFINED);
  const VkSubmitInfo submits[] = {Submit(&a), Submit(&b)};
  EXPECT_EQ(layouts.Forward(device, 2, submits, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, submits);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_TRUE(emitted.empty());
}

TEST_F(NativeAtlasLayoutTest, DeviceGroupSubmitIsNotRewritten) {
  Record(a);
  VkDeviceGroupSubmitInfo group{};
  group.sType = VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO;
  auto submit = Submit(&a);
  submit.pNext = &group;
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_TRUE(emitted.empty());
  submit.pNext = nullptr;
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_TRUE(emitted.empty());
}

TEST_F(NativeAtlasLayoutTest, DeviceLossDoesNotRetryOrFreeUncertainWork) {
  Record(a);
  const auto submit = Submit(&a);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host->commandBufferCount, 2u);
    return VK_ERROR_DEVICE_LOST;
  }), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(frees, 0u);
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* host) {
    EXPECT_EQ(host, &submit);
    return VK_ERROR_DEVICE_LOST;
  }), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(allocations, 1u);
}
}  // namespace
}  // namespace mocktail::graphics::detail
