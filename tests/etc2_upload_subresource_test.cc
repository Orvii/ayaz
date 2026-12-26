#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>
#include <array>
#include <cstring>
#include <limits>

namespace mocktail::graphics {
namespace {

template <class T> T Handle(uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto kDevice = Handle<VkDevice>(0x100);
const auto kPhysical = Handle<VkPhysicalDevice>(0x101);
const auto kSource = Handle<VkBuffer>(0x102);
const auto kMemory = Handle<VkDeviceMemory>(0x103);
const auto kStagingMemory = Handle<VkDeviceMemory>(0x104);
const auto kCommand = Handle<VkCommandBuffer>(0x105);
std::array<unsigned char, 4096> source_bytes{}, staging{};
unsigned source_maps = 0;
std::vector<VkBufferImageCopy> recorded_copies;

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo*,
    const VkAllocationCallbacks*, VkImage* out) {
  *out = Handle<VkImage>(0x107);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice, const VkBufferCreateInfo*,
    const VkAllocationCallbacks*, VkBuffer* out) {
  *out = Handle<VkBuffer>(0x108);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice, VkBuffer,
    VkMemoryRequirements* out) {
  *out = {4096, 16, 1};
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkMemoryAllocateInfo*,
    const VkAllocationCallbacks*, VkDeviceMemory* out) {
  *out = kStagingMemory;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice, VkBuffer, VkDeviceMemory,
    VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory mem,
    VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) {
  if (mem == kMemory) {
    ++source_maps;
    *out = source_bytes.data() + offset;
  } else {
    *out = staging.data() + offset;
  }
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkDeviceMemory,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer, VkBuffer, VkImage,
    VkImageLayout, uint32_t count, const VkBufferImageCopy* regions) {
  recorded_copies.insert(recorded_copies.end(), regions, regions + count);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage", CreateImage);
  PROC("vkCreateBuffer", CreateBuffer);
  PROC("vkGetBufferMemoryRequirements", Requirements);
  PROC("vkAllocateMemory", Allocate);
  PROC("vkBindBufferMemory", Bind);
  PROC("vkMapMemory", Map);
  PROC("vkUnmapMemory", Unmap);
  PROC("vkFreeMemory", Free);
  PROC("vkDestroyBuffer", DestroyBuffer);
  PROC("vkCmdCopyBufferToImage", Copy);
#undef PROC
  return nullptr;
}
void Register(VulkanEtc2Emulation& emulation) {
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, memory, Get);
}
void Record(VulkanEtc2Emulation& emulation, VkBufferImageCopy region) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  info.extent = {4, 4, 1};
  info.mipLevels = 3;
  info.arrayLayers = 2;
  info.imageType = VK_IMAGE_TYPE_2D;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice, &info, nullptr, &image), VK_SUCCESS);
  emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, image,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ASSERT_TRUE(emulation.HasCommands());
}

void Track(VulkanEtc2Emulation& emulation, VkDeviceSize size) {
  VkMemoryAllocateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  info.allocationSize = size;
  info.memoryTypeIndex = 0;
  emulation.TrackAllocation(kDevice, &info, kMemory);
}

TEST(Etc2UploadSubresourceTest, RejectsInvalidMipLayerAndOffsetBeforeCopy) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  for (int i = 0; i < 5; ++i) {
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    if (i == 0) region.imageSubresource.mipLevel = 3;
    if (i == 1) region.imageSubresource.mipLevel = 32;
    if (i == 2) region.imageSubresource.baseArrayLayer = 2;
    if (i == 3) region.imageOffset.x = -1;
    if (i == 4) region.imageExtent.width = 8;
    recorded_copies.clear();
    Record(emulation, region);
    EXPECT_TRUE(recorded_copies.empty());
    EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
    emulation.ReleaseCommandBuffer(kCommand);
  }
  emulation.DestroyDevice(kDevice);
}
TEST(Etc2UploadSubresourceTest, ClipsBlockRoundedMipForAllLayers) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  staging.fill(0xaa);
  source_bytes.fill(0);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 0, 2};
  region.imageExtent = {4, 4, 1};
  recorded_copies.clear();
  Record(emulation, region);
  ASSERT_EQ(recorded_copies.size(), 1u);
  EXPECT_EQ(recorded_copies[0].imageExtent.width, 1u);
  EXPECT_EQ(recorded_copies[0].imageExtent.height, 1u);
  EXPECT_EQ(recorded_copies[0].imageSubresource.layerCount, 2u);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  const auto offset = recorded_copies[0].bufferOffset;
  EXPECT_NE(staging[offset], 0xaa);
  EXPECT_NE(staging[offset + 2], 0xaa);
  EXPECT_EQ(staging[offset + 4], 0xaa);
  emulation.DestroyDevice(kDevice);
}
}  // namespace
}  // namespace mocktail::graphics
