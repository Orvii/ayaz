#include "../src/graphics/native_atlas_layout.h"
#include <cstring>
#include <gtest/gtest.h>

namespace {
using mocktail::graphics::detail::NativeAtlasLayouts;
VkDevice Device() { return reinterpret_cast<VkDevice>(uintptr_t{1}); }
VkCommandBuffer Command() {
  return reinterpret_cast<VkCommandBuffer>(uintptr_t{2});
}
VkImage Image() { return reinterpret_cast<VkImage>(uintptr_t{3}); }
unsigned initialized = 0, submitted = 0;
VKAPI_ATTR VkResult VKAPI_CALL CreatePool(VkDevice,
                                          const VkCommandPoolCreateInfo *,
                                          const VkAllocationCallbacks *,
                                          VkCommandPool *out) {
  *out = reinterpret_cast<VkCommandPool>(uintptr_t{4});
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyPool(VkDevice, VkCommandPool,
                                       const VkAllocationCallbacks *) {}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice,
                                        const VkCommandBufferAllocateInfo *,
                                        VkCommandBuffer *out) {
  *out = reinterpret_cast<VkCommandBuffer>(uintptr_t{5});
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkCommandPool, uint32_t,
                                const VkCommandBuffer *) {}
VKAPI_ATTR VkResult VKAPI_CALL Begin(VkCommandBuffer,
                                     const VkCommandBufferBeginInfo *) {
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL End(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL Barrier(VkCommandBuffer, VkPipelineStageFlags,
                                   VkPipelineStageFlags, VkDependencyFlags,
                                   uint32_t, const VkMemoryBarrier *, uint32_t,
                                   const VkBufferMemoryBarrier *,
                                   uint32_t count,
                                   const VkImageMemoryBarrier *b) {
  initialized += count;
  EXPECT_EQ(b[0].oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
  EXPECT_EQ(b[0].newLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char *name) {
#define ENTRY(n, f)                                                            \
  if (!std::strcmp(name, n))                                                   \
  return reinterpret_cast<PFN_vkVoidFunction>(f)
  ENTRY("vkCreateCommandPool", CreatePool);
  ENTRY("vkDestroyCommandPool", DestroyPool);
  ENTRY("vkAllocateCommandBuffers", Allocate);
  ENTRY("vkFreeCommandBuffers", Free);
  ENTRY("vkBeginCommandBuffer", Begin);
  ENTRY("vkEndCommandBuffer", End);
  ENTRY("vkCmdPipelineBarrier", Barrier);
#undef ENTRY
  return nullptr;
}
VkImageCreateInfo Atlas() {
  VkImageCreateInfo i{};
  i.imageType = VK_IMAGE_TYPE_3D;
  i.format = VK_FORMAT_R8G8_UNORM;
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
VkImageMemoryBarrier Transition() {
  VkImageMemoryBarrier b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b.image = Image();
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return b;
}
TEST(NativeAtlasLayout, CandidateIsNarrow) {
  auto i = Atlas();
  EXPECT_TRUE(NativeAtlasLayouts::Candidate(i));
  i.extent.depth = 1;
  EXPECT_FALSE(NativeAtlasLayouts::Candidate(i));
  i = Atlas();
  i.usage |= VK_IMAGE_USAGE_STORAGE_BIT;
  EXPECT_FALSE(NativeAtlasLayouts::Candidate(i));
}
TEST(NativeAtlasLayout, TransferRepairPreservesGuestAndSubresources) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  auto b = Transition();
  b.subresourceRange.baseMipLevel = 3;
  b.subresourceRange.levelCount = 2;
  VkPipelineStageFlags src = VK_PIPELINE_STAGE_TRANSFER_BIT,
                       dst = VK_PIPELINE_STAGE_TRANSFER_BIT;
  std::vector<VkImageMemoryBarrier> owned;
  auto *p = layouts.RepairBarrierScopes(Device(), 1, &b, &src, &dst, &owned);
  ASSERT_NE(p, &b);
  EXPECT_EQ(b.dstAccessMask, 0);
  EXPECT_TRUE(p->dstAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT);
  EXPECT_EQ(p->subresourceRange.baseMipLevel, 3);
  EXPECT_EQ(p->subresourceRange.levelCount, 2);
  EXPECT_TRUE(src & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
}
TEST(NativeAtlasLayout, OwnershipTransferIsNotRepaired) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  auto b = Transition();
  b.dstQueueFamilyIndex = 1;
  VkPipelineStageFlags src = 0, dst = 0;
  std::vector<VkImageMemoryBarrier> owned;
  EXPECT_EQ(layouts.RepairBarrierScopes(Device(), 1, &b, &src, &dst, &owned),
            &b);
  EXPECT_EQ(src, 0);
}
TEST(NativeAtlasLayout, InitializationHappensAtSubmitAndOnlyOnce) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  auto b = Transition();
  layouts.Record(Device(), Command(), 1, &b);
  initialized = submitted = 0;
  VkCommandBuffer command = Command();
  VkSubmitInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  info.commandBufferCount = 1;
  info.pCommandBuffers = &command;
  auto host = [&](const VkSubmitInfo *p) {
    submitted = p->commandBufferCount;
    return VK_SUCCESS;
  };
  EXPECT_EQ(initialized, 0);
  EXPECT_EQ(layouts.Forward(Device(), 1, &info, host), VK_SUCCESS);
  EXPECT_EQ(initialized, 1);
  EXPECT_EQ(submitted, 2);
  layouts.Forward(Device(), 1, &info, host);
  EXPECT_EQ(initialized, 1);
  EXPECT_EQ(submitted, 1);
  layouts.DestroyDevice(Device());
}
TEST(NativeAtlasLayout, ResetRemovesUnsubmittedUse) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  auto b = Transition();
  layouts.Record(Device(), Command(), 1, &b);
  layouts.Reset(Command());
  initialized = 0;
  VkCommandBuffer command = Command();
  VkSubmitInfo info{};
  info.commandBufferCount = 1;
  info.pCommandBuffers = &command;
  layouts.Forward(Device(), 1, &info,
                  [](const VkSubmitInfo *) { return VK_SUCCESS; });
  EXPECT_EQ(initialized, 0);
}
TEST(NativeAtlasLayout, OutOfMemoryAllowsRetryBeforeFirstUse) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  auto b = Transition();
  layouts.Record(Device(), Command(), 1, &b);
  VkCommandBuffer command = Command();
  VkSubmitInfo info{};
  info.commandBufferCount = 1;
  info.pCommandBuffers = &command;
  initialized = 0;
  EXPECT_EQ(layouts.Forward(Device(), 1, &info,
                            [](const VkSubmitInfo *) {
                              return VK_ERROR_OUT_OF_DEVICE_MEMORY;
                            }),
            VK_ERROR_OUT_OF_DEVICE_MEMORY);
  EXPECT_EQ(initialized, 1u);
  layouts.Forward(Device(), 1, &info,
                  [](const VkSubmitInfo *) { return VK_SUCCESS; });
  EXPECT_EQ(initialized, 2u);
  layouts.DestroyDevice(Device());
}
TEST(NativeAtlasLayout, DeviceLossNeverRetriesUncertainInitialization) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  auto b = Transition();
  layouts.Record(Device(), Command(), 1, &b);
  VkCommandBuffer command = Command();
  VkSubmitInfo info{};
  info.commandBufferCount = 1;
  info.pCommandBuffers = &command;
  initialized = 0;
  EXPECT_EQ(layouts.Forward(
                Device(), 1, &info,
                [](const VkSubmitInfo *) { return VK_ERROR_DEVICE_LOST; }),
            VK_ERROR_DEVICE_LOST);
  layouts.Forward(Device(), 1, &info, [](const VkSubmitInfo *forwarded) {
    EXPECT_EQ(forwarded->commandBufferCount, 1u);
    return VK_SUCCESS;
  });
  EXPECT_EQ(initialized, 1u);
  layouts.DestroyDevice(Device());
}
TEST(NativeAtlasLayout, Synchronization2AddsTransferVisibility) {
  NativeAtlasLayouts layouts;
  layouts.Enable(Device(), 0, Get);
  VkImageMemoryBarrier2 b{};
  b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  b.image = Image();
  b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  std::vector<VkImageMemoryBarrier2> owned;
  auto *p = layouts.RepairBarrierScopes2(Device(), 1, &b, &owned);
  ASSERT_NE(p, &b);
  EXPECT_TRUE(p->srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  EXPECT_TRUE(p->dstStageMask & VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT);
  EXPECT_TRUE(p->dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
}
TEST(NativeAtlasLayout, FastHintsFollowRecordResetAndDeviceLifetime) {
  NativeAtlasLayouts layouts;
  EXPECT_FALSE(layouts.Enabled());
  EXPECT_FALSE(layouts.HasCommands());
  layouts.Enable(Device(), 0, Get);
  EXPECT_TRUE(layouts.Enabled());
  EXPECT_FALSE(layouts.HasCommands());
  const auto other = reinterpret_cast<VkDevice>(uintptr_t{11});
  const auto other_command = reinterpret_cast<VkCommandBuffer>(uintptr_t{12});
  const auto other_image = reinterpret_cast<VkImage>(uintptr_t{13});
  layouts.Enable(other, 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  layouts.Created(other, other_image, Atlas());
  auto first = Transition();
  auto second = first;
  second.image = other_image;
  layouts.Record(Device(), Command(), 1, &first);
  layouts.Record(other, other_command, 1, &second);
  EXPECT_TRUE(layouts.HasCommands());
  layouts.Reset(Command());
  EXPECT_TRUE(layouts.HasCommands());
  layouts.DestroyDevice(Device());
  EXPECT_TRUE(layouts.Enabled());
  EXPECT_TRUE(layouts.HasCommands());
  VkSubmitInfo info{};
  info.commandBufferCount = 1;
  info.pCommandBuffers = &other_command;
  initialized = 0;
  EXPECT_EQ(layouts.Forward(other, 1, &info, [](const VkSubmitInfo *p) {
    EXPECT_EQ(p->commandBufferCount, 2u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(initialized, 1u);
  layouts.Reset(other_command);
  EXPECT_FALSE(layouts.HasCommands());
  layouts.DestroyDevice(other);
  EXPECT_FALSE(layouts.Enabled());
}

TEST(NativeAtlasLayout, PendingHintsSurviveUncertainLossOnAnotherDevice) {
  NativeAtlasLayouts layouts;
  const auto other = reinterpret_cast<VkDevice>(uintptr_t{11});
  const auto other_image = reinterpret_cast<VkImage>(uintptr_t{13});
  const auto other_command = reinterpret_cast<VkCommandBuffer>(uintptr_t{12});
  layouts.Enable(Device(), 0, Get);
  layouts.Enable(other, 0, Get);
  layouts.Created(Device(), Image(), Atlas());
  layouts.Created(other, other_image, Atlas());
  auto first = Transition();
  auto second = first;
  second.image = other_image;
  layouts.Record(Device(), Command(), 1, &first);
  layouts.Record(other, other_command, 1, &second);
  VkCommandBuffer command = Command();
  VkSubmitInfo info{};
  info.commandBufferCount = 1;
  info.pCommandBuffers = &command;
  initialized = 0;
  EXPECT_EQ(layouts.Forward(Device(), 1, &info, [](const VkSubmitInfo *) {
    return VK_ERROR_DEVICE_LOST;
  }), VK_ERROR_DEVICE_LOST);
  layouts.DestroyDevice(Device());
  info.pCommandBuffers = &other_command;
  EXPECT_EQ(layouts.Forward(other, 1, &info, [](const VkSubmitInfo *p) {
    EXPECT_EQ(p->commandBufferCount, 2u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(initialized, 2u);
  // An empty pending set must become active again on a later valid image.
  layouts.Destroyed(other, other_image);
  layouts.Created(other, other_image, Atlas());
  layouts.Reset(other_command);
  layouts.Record(other, other_command, 1, &second);
  EXPECT_EQ(layouts.Forward(other, 1, &info, [](const VkSubmitInfo *p) {
    EXPECT_EQ(p->commandBufferCount, 2u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(initialized, 3u);
  layouts.DestroyDevice(other);
}
} // namespace
