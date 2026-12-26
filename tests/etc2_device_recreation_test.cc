#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>
#include <array>
#include <cstring>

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
const auto kPrimary = Handle<VkCommandBuffer>(0x106);
std::array<unsigned char, 4096> old_bytes{}, new_bytes{}, staging{};
bool new_generation = false;
unsigned source_maps = 0;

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
    *out = (new_generation ? new_bytes.data() : old_bytes.data()) + offset;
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
    VkImageLayout, uint32_t, const VkBufferImageCopy*) {}
VKAPI_ATTR void VKAPI_CALL Execute(VkCommandBuffer, uint32_t,
    const VkCommandBuffer*) {}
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
  PROC("vkCmdExecuteCommands", Execute);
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
void Record(VulkanEtc2Emulation& emulation) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  info.extent = {4, 4, 1};
  info.mipLevels = 1;
  info.arrayLayers = 1;
  info.imageType = VK_IMAGE_TYPE_2D;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice, &info, nullptr, &image), VK_SUCCESS);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {4, 4, 1};
  emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, image,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ASSERT_TRUE(emulation.HasCommands());
}

TEST(Etc2DeviceRecreationTest, DiscardsStaginglessPrimary) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Record(emulation);
  emulation.CmdExecuteCommands(kDevice, kPrimary, 1, &kCommand);
  emulation.DestroyDevice(kDevice);
  EXPECT_FALSE(emulation.HasCommands());
}

TEST(Etc2DeviceRecreationTest, RecycledMemoryHandleIsMappedAnew) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  new_generation = false;
  source_maps = 0;
  Register(emulation);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(kDevice, kMemory, 0, old_bytes.size(), 0,
      &mapped), VK_SUCCESS);
  ASSERT_EQ(source_maps, 1u);
  emulation.DestroyDevice(kDevice);
  new_generation = true;
  Register(emulation);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  Record(emulation);
  emulation.PrepareSubmit(&kCommand, 1, false);
  EXPECT_EQ(source_maps, 2u);
  emulation.DestroyDevice(kDevice);
}

}  // namespace
}  // namespace mocktail::graphics
