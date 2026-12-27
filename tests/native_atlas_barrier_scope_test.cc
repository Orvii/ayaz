#include "../src/graphics/native_atlas_layout.h"

#include <gtest/gtest.h>
#include <cstring>

namespace mocktail::graphics::detail {
namespace {
template<class T> T ScopeHandle(uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto device = ScopeHandle<VkDevice>(0x11);
const auto atlas = ScopeHandle<VkImage>(0x12);
const auto command = ScopeHandle<VkCommandBuffer>(0x13);
unsigned prelude_count = 0;
VKAPI_ATTR VkResult VKAPI_CALL CreatePool(VkDevice,
    const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* out) {
  *out = ScopeHandle<VkCommandPool>(0x14);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyPool(VkDevice, VkCommandPool,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice,
    const VkCommandBufferAllocateInfo*, VkCommandBuffer* out) {
  *out = ScopeHandle<VkCommandBuffer>(0x100 + ++prelude_count);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkCommandPool, uint32_t,
    const VkCommandBuffer*) {}
VKAPI_ATTR VkResult VKAPI_CALL Begin(VkCommandBuffer,
    const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL End(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL PreludeBarrier(VkCommandBuffer,
    VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags,
    uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*,
    uint32_t count, const VkImageMemoryBarrier* barriers) {
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(barriers[0].oldLayout, VK_IMAGE_LAYOUT_UNDEFINED);
  EXPECT_EQ(barriers[0].newLayout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  EXPECT_EQ(barriers[0].image, atlas);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateCommandPool", CreatePool);
  PROC("vkDestroyCommandPool", DestroyPool);
  PROC("vkAllocateCommandBuffers", Allocate);
  PROC("vkFreeCommandBuffers", Free);
  PROC("vkBeginCommandBuffer", Begin);
  PROC("vkEndCommandBuffer", End);
  PROC("vkCmdPipelineBarrier", PreludeBarrier);
#undef PROC
  return nullptr;
}
VkImageCreateInfo ScopeImage() {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.imageType = VK_IMAGE_TYPE_3D;
  info.format = VK_FORMAT_R8G8B8A8_UNORM;
  info.extent = {256, 256, 64};
  info.mipLevels = info.arrayLayers = 1;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
               VK_IMAGE_USAGE_SAMPLED_BIT;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  return info;
}
VkImageMemoryBarrier ScopeBarrier() {
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.image = atlas;
  barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  return barrier;
}
class NativeAtlasBarrierScopeTest : public testing::Test {
 protected:
  NativeAtlasLayouts layouts;
  void SetUp() override {
    prelude_count = 0;
    layouts.Enable(device, 0, Get);
    layouts.Created(device, atlas, ScopeImage());
  }
  void TearDown() override { layouts.DestroyDevice(device); }
  void ExpectUnchanged(const VkImageMemoryBarrier& barrier) {
    VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkPipelineStageFlags destination = VK_PIPELINE_STAGE_TRANSFER_BIT;
    std::vector<VkImageMemoryBarrier> scratch;
    EXPECT_EQ(layouts.RepairBarrierScopes(device, 1, &barrier, &source,
                                         &destination, &scratch), &barrier);
    EXPECT_EQ(source, VK_PIPELINE_STAGE_TRANSFER_BIT);
    EXPECT_EQ(destination, VK_PIPELINE_STAGE_TRANSFER_BIT);
    EXPECT_TRUE(scratch.empty());
  }
};

TEST_F(NativeAtlasBarrierScopeTest, ObservedZeroAccessTransferTransitionOrdersCopy) {
  // Captured on Haswell: SHADER_READ_ONLY -> TRANSFER_DST, transfer stages,
  // zero access masks, followed by a 32x32x16 vkCmdCopyImage atlas write.
  const auto guest = ScopeBarrier();
  VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkPipelineStageFlags destination = VK_PIPELINE_STAGE_TRANSFER_BIT;
  std::vector<VkImageMemoryBarrier> scratch;
  const auto* host = layouts.RepairBarrierScopes(device, 1, &guest, &source,
                                                &destination, &scratch);
  ASSERT_NE(host, &guest);
  EXPECT_TRUE(source & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  EXPECT_TRUE(destination & VK_PIPELINE_STAGE_TRANSFER_BIT);
  EXPECT_TRUE(host[0].dstAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT);
  EXPECT_EQ(host[0].srcAccessMask, 0u);  // Prior sampled reads need execution order.
  EXPECT_EQ(host[0].oldLayout, guest.oldLayout);
  EXPECT_EQ(host[0].newLayout, guest.newLayout);
  EXPECT_EQ(guest.srcAccessMask, 0u);
  EXPECT_EQ(guest.dstAccessMask, 0u);
}

TEST_F(NativeAtlasBarrierScopeTest, FreshPreludeAndLaterUploadsBothRemainValid) {
  auto guest = ScopeBarrier();
  for (unsigned iteration = 0; iteration < 2; ++iteration) {
    VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
    VkPipelineStageFlags destination = VK_PIPELINE_STAGE_TRANSFER_BIT;
    std::vector<VkImageMemoryBarrier> scratch;
    const auto* host = layouts.RepairBarrierScopes(device, 1, &guest, &source,
                                                  &destination, &scratch);
    EXPECT_TRUE(host->dstAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT);
    EXPECT_TRUE(source & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
    layouts.Record(device, command, 1, host);
    VkSubmitInfo submit{};
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* forwarded) {
      EXPECT_EQ(forwarded->commandBufferCount, iteration == 0 ? 2u : 1u);
      EXPECT_EQ(forwarded->pCommandBuffers[forwarded->commandBufferCount - 1], command);
      return VK_SUCCESS;
    }), VK_SUCCESS);
    layouts.Reset(command);
  }
  EXPECT_EQ(prelude_count, 1u);
}

TEST_F(NativeAtlasBarrierScopeTest, ExistingScopesAndUnrelatedTransitionsArePreserved) {
  VkImageMemoryBarrier guest[] = {ScopeBarrier(), ScopeBarrier()};
  guest[0].srcAccessMask = VK_ACCESS_MEMORY_READ_BIT;
  guest[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  guest[1].image = ScopeHandle<VkImage>(0x99);
  guest[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
  VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkPipelineStageFlags destination = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  std::vector<VkImageMemoryBarrier> scratch;
  const auto* host = layouts.RepairBarrierScopes(device, 2, guest, &source,
                                                &destination, &scratch);
  ASSERT_NE(host, guest);
  EXPECT_EQ(host[0].srcAccessMask, guest[0].srcAccessMask);
  EXPECT_EQ(host[0].dstAccessMask,
            VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT);
  EXPECT_EQ(host[1].dstAccessMask, 0u);
  EXPECT_EQ(host[1].image, guest[1].image);
  EXPECT_TRUE(destination & VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT);
  EXPECT_TRUE(destination & VK_PIPELINE_STAGE_TRANSFER_BIT);
}

TEST_F(NativeAtlasBarrierScopeTest, CompleteMemoryWriteScopeNeedsNoBarrierCopy) {
  auto guest = ScopeBarrier();
  guest.dstAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
  VkPipelineStageFlags source = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  VkPipelineStageFlags destination = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
  std::vector<VkImageMemoryBarrier> scratch;
  EXPECT_EQ(layouts.RepairBarrierScopes(device, 1, &guest, &source,
                                       &destination, &scratch), &guest);
  EXPECT_EQ(source, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  EXPECT_EQ(destination, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  EXPECT_TRUE(scratch.empty());
}

TEST_F(NativeAtlasBarrierScopeTest, UnsupportedTransitionsStayUntouched) {
  auto guest = ScopeBarrier();
  guest.image = VK_NULL_HANDLE;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.newLayout = VK_IMAGE_LAYOUT_GENERAL;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.dstQueueFamilyIndex = 2;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.subresourceRange.levelCount = 0;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.subresourceRange.layerCount = 0;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  guest.srcQueueFamilyIndex = guest.dstQueueFamilyIndex = 2;
  ExpectUnchanged(guest);
  guest = ScopeBarrier();
  VkBaseInStructure extension{};
  guest.pNext = &extension;
  ExpectUnchanged(guest);
}

TEST_F(NativeAtlasBarrierScopeTest, CapturedEtc2MipGetsScopesWithoutAnAtlasPrelude) {
  const auto texture = ScopeHandle<VkImage>(0x77);
  auto image = ScopeImage();
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image.extent = {128, 128, 1};
  image.mipLevels = 8;
  ASSERT_FALSE(NativeAtlasLayouts::Candidate(image));
  layouts.Created(device, texture, image);
  auto guest = ScopeBarrier();
  guest.image = texture;
  guest.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1};
  VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkPipelineStageFlags destination = VK_PIPELINE_STAGE_TRANSFER_BIT;
  std::vector<VkImageMemoryBarrier> scratch;
  const auto* host = layouts.RepairBarrierScopes(device, 1, &guest, &source,
                                                &destination, &scratch);
  ASSERT_NE(host, &guest);
  EXPECT_TRUE(host->dstAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT);
  EXPECT_TRUE(source & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  EXPECT_EQ(host->subresourceRange.baseMipLevel, 1u);
  EXPECT_EQ(host->subresourceRange.levelCount, 1u);
  EXPECT_EQ(host->subresourceRange.baseArrayLayer, 0u);
  EXPECT_EQ(host->subresourceRange.layerCount, 1u);
  EXPECT_EQ(host->oldLayout, guest.oldLayout);
  EXPECT_EQ(host->newLayout, guest.newLayout);
  EXPECT_EQ(guest.dstAccessMask, 0u);
  layouts.Record(device, command, 1, host);
  EXPECT_FALSE(layouts.HasCommands());
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  EXPECT_EQ(layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* forwarded) {
    EXPECT_EQ(forwarded, &submit);
    EXPECT_EQ(forwarded->commandBufferCount, 1u);
    return VK_SUCCESS;
  }), VK_SUCCESS);
  EXPECT_EQ(prelude_count, 0u);
}

TEST_F(NativeAtlasBarrierScopeTest, DestroyedDeviceStopsScopeRepair) {
  layouts.DestroyDevice(device);
  ExpectUnchanged(ScopeBarrier());
}

TEST_F(NativeAtlasBarrierScopeTest, ModernBarrierRepairsSameHazardAndPreservesGuest) {
  const auto legacy = ScopeBarrier();
  VkImageMemoryBarrier2 guest{};
  guest.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  guest.image = legacy.image;
  guest.oldLayout = legacy.oldLayout;
  guest.newLayout = legacy.newLayout;
  guest.srcQueueFamilyIndex = legacy.srcQueueFamilyIndex;
  guest.dstQueueFamilyIndex = legacy.dstQueueFamilyIndex;
  guest.subresourceRange = legacy.subresourceRange;
  guest.srcStageMask = guest.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  std::vector<VkImageMemoryBarrier2> scratch;
  const auto* host = layouts.RepairBarrierScopes2(device, 1, &guest, &scratch);
  ASSERT_NE(host, &guest);
  EXPECT_TRUE(host->srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  EXPECT_EQ(host->dstStageMask, VK_PIPELINE_STAGE_2_COPY_BIT);
  EXPECT_TRUE(host->dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
  EXPECT_EQ(host->srcAccessMask, 0u);
  EXPECT_EQ(guest.dstAccessMask, 0u);
  EXPECT_EQ(guest.srcStageMask, VK_PIPELINE_STAGE_2_COPY_BIT);
  std::vector<VkImageMemoryBarrier2> already_scoped;
  EXPECT_EQ(layouts.RepairBarrierScopes2(device, 1, host, &already_scoped), host);
  EXPECT_TRUE(already_scoped.empty());
}

TEST_F(NativeAtlasBarrierScopeTest, ModernPartialMipAndLayerRangesStayExact) {
  VkImageMemoryBarrier2 guest{};
  guest.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  guest.image = ScopeHandle<VkImage>(0x78);
  guest.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  guest.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  guest.srcQueueFamilyIndex = guest.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  guest.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 3, 1, 2};
  guest.srcStageMask = guest.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT;
  std::vector<VkImageMemoryBarrier2> scratch;
  const auto* host = layouts.RepairBarrierScopes2(device, 1, &guest, &scratch);
  ASSERT_NE(host, &guest);
  EXPECT_TRUE(host->srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT);
  EXPECT_EQ(host->dstStageMask, VK_PIPELINE_STAGE_2_COPY_BIT);
  EXPECT_TRUE(host->dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT);
  EXPECT_EQ(host->subresourceRange.baseMipLevel, 2u);
  EXPECT_EQ(host->subresourceRange.levelCount, 3u);
  EXPECT_EQ(host->subresourceRange.baseArrayLayer, 1u);
  EXPECT_EQ(host->subresourceRange.layerCount, 2u);
  EXPECT_EQ(guest.dstAccessMask, 0u);
  VkBaseInStructure extension{};
  guest.pNext = &extension;
  std::vector<VkImageMemoryBarrier2> excluded;
  EXPECT_EQ(layouts.RepairBarrierScopes2(device, 1, &guest, &excluded), &guest);
  EXPECT_TRUE(excluded.empty());
}

TEST_F(NativeAtlasBarrierScopeTest, OtherDeviceCannotRepairAtlas) {
  auto guest = ScopeBarrier();
  VkPipelineStageFlags source = VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkPipelineStageFlags destination = VK_PIPELINE_STAGE_TRANSFER_BIT;
  std::vector<VkImageMemoryBarrier> scratch;
  EXPECT_EQ(layouts.RepairBarrierScopes(ScopeHandle<VkDevice>(0x88), 1,
      &guest, &source, &destination, &scratch), &guest);
  EXPECT_TRUE(scratch.empty());
  EXPECT_EQ(source, VK_PIPELINE_STAGE_TRANSFER_BIT);
}

}  // namespace
}  // namespace mocktail::graphics::detail
