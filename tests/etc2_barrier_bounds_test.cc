#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace mocktail::graphics {
namespace {
template <typename T> T Handle(uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto kDevice = Handle<VkDevice>(0x101);
const auto kNative = Handle<VkDevice>(0x102);
const auto kImage = Handle<VkImage>(0x103);
const auto kCommand = Handle<VkCommandBuffer>(0x104);
std::vector<VkImageSubresourceRange> ranges;
std::vector<std::string> diagnostic_names;
VKAPI_ATTR VkResult VKAPI_CALL NameImage(
    VkDevice, const VkDebugUtilsObjectNameInfoEXT* info) {
  EXPECT_EQ(info->sType, VK_STRUCTURE_TYPE_DEBUG_UTILS_OBJECT_NAME_INFO_EXT);
  EXPECT_EQ(info->objectType, VK_OBJECT_TYPE_IMAGE);
  EXPECT_EQ(info->objectHandle, 0x103u);
  diagnostic_names.emplace_back(info->pObjectName);
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo*,
    const VkAllocationCallbacks*, VkImage* out) {
  *out = kImage;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Barrier(
    VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags,
    VkDependencyFlags, uint32_t, const VkMemoryBarrier*, uint32_t,
    const VkBufferMemoryBarrier*, uint32_t count,
    const VkImageMemoryBarrier* images) {
  for (uint32_t i = 0; i < count; ++i) ranges.push_back(images[i].subresourceRange);
}
VKAPI_ATTR void VKAPI_CALL Barrier2(VkCommandBuffer, const VkDependencyInfo* info) {
  for (uint32_t i = 0; i < info->imageMemoryBarrierCount; ++i)
    ranges.push_back(info->pImageMemoryBarriers[i].subresourceRange);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage", CreateImage);
  PROC("vkSetDebugUtilsObjectNameEXT", NameImage);
  PROC("vkDestroyImage", DestroyImage);
  PROC("vkCmdPipelineBarrier", Barrier);
  PROC("vkCmdPipelineBarrier2", Barrier2);
#undef PROC
  return nullptr;
}
void Register(VulkanEtc2Emulation& emulation, VkDevice device, bool emulated) {
  VkPhysicalDeviceMemoryProperties memory{};
  emulation.RegisterDevice(device, Handle<VkPhysicalDevice>(0x105),
                           emulated, memory, Get);
}
void MakeImage(VulkanEtc2Emulation& emulation, VkDevice device) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  info.extent = {8, 8, 1};
  info.mipLevels = 4;
  info.arrayLayers = 1;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &info, nullptr, &image), VK_SUCCESS);
  ASSERT_EQ(image, kImage);
}
void Record(VulkanEtc2Emulation& emulation, VkDevice device,
            VkImageSubresourceRange range) {
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.image = kImage;
  barrier.subresourceRange = range;
  emulation.CmdPipelineBarrier(device, kCommand, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
}
TEST(Etc2BarrierBoundsTest, OnlyOwnerDeviceRemapsIdenticalImageHandle) {
  ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "4", 1), 0);
  VulkanEtc2Emulation emulation(4096, 0, false);
  ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  Register(emulation, kDevice, true);
  Register(emulation, kNative, false);
  MakeImage(emulation, kDevice);
  MakeImage(emulation, kNative);
  ranges.clear();
  Record(emulation, kDevice, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1});
  Record(emulation, kNative, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1});
  ASSERT_EQ(ranges.size(), 2u);
  EXPECT_EQ(ranges[0].baseMipLevel, 3u);
  EXPECT_EQ(ranges[1].baseMipLevel, 1u);
  emulation.DestroyDevice(kDevice);
  Register(emulation, kDevice, false);
  Record(emulation, kDevice, {VK_IMAGE_ASPECT_COLOR_BIT, 1, 1, 0, 1});
  ASSERT_EQ(ranges.size(), 3u);
  EXPECT_EQ(ranges[2].baseMipLevel, 1u);
  emulation.DestroyDevice(kDevice);
  emulation.DestroyDevice(kNative);
}
TEST(Etc2BarrierBoundsTest, InvalidRemapNeverReachesDriverOrSubmit) {
  ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "4", 1), 0);
  VulkanEtc2Emulation emulation(4096, 0, false);
  ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  Register(emulation, kDevice, true);
  MakeImage(emulation, kDevice);
  ranges.clear();
  for (auto range : {VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,4,1,0,1},
                     VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,0,5,0,1},
                     VkImageSubresourceRange{VK_IMAGE_ASPECT_COLOR_BIT,0,1,1,1}}) {
    Record(emulation, kDevice, range);
    EXPECT_TRUE(ranges.empty());
    EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
    emulation.ReleaseCommandBuffer(kCommand);
  }
  VkImageMemoryBarrier2 barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
  barrier.image = kImage;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 3, 2, 0, 1};
  VkDependencyInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  info.imageMemoryBarrierCount = 1;
  info.pImageMemoryBarriers = &barrier;
  emulation.CmdPipelineBarrier2(kDevice, kCommand, &info);
  EXPECT_TRUE(ranges.empty());
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  emulation.ReleaseCommandBuffer(kCommand);
  barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
  emulation.CmdPipelineBarrier2(kDevice, kCommand, &info);
  ASSERT_EQ(ranges.size(), 1u);
  EXPECT_EQ(ranges[0].baseMipLevel, 5u);
  EXPECT_EQ(ranges[0].levelCount, VK_REMAINING_MIP_LEVELS);
  emulation.DestroyDevice(kDevice);
}
TEST(Etc2BarrierBoundsTest, DiagnosticImageNamesIdentifyRemappingOnlyWhenEnabled) {
  ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "4", 1), 0);
  VulkanEtc2Emulation emulation(4096, 0, false);
  ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  diagnostic_names.clear();
  Register(emulation, kDevice, true);
  MakeImage(emulation, kDevice);
  EXPECT_TRUE(diagnostic_names.empty());
  emulation.DestroyDevice(kDevice);

  VkPhysicalDeviceMemoryProperties memory{};
  emulation.RegisterDevice(kDevice, Handle<VkPhysicalDevice>(0x105),
                           true, memory, Get, false, false, false, false,
                           true);
  MakeImage(emulation, kDevice);
  ASSERT_EQ(diagnostic_names.size(), 1u);
  EXPECT_NE(diagnostic_names[0].find("ayaz etc2"), std::string::npos);
  EXPECT_NE(diagnostic_names[0].find("extent=8x8x1 host_extent=32x32x1"),
            std::string::npos);
  EXPECT_NE(diagnostic_names[0].find("mips=4 host_mips=6 layers=1 top=2 initial=0"),
            std::string::npos);
  emulation.DestroyDevice(kDevice);

  emulation.RegisterDevice(kNative, Handle<VkPhysicalDevice>(0x105),
                           false, memory, Get, false, false, false, false,
                           true);
  MakeImage(emulation, kNative);
  ASSERT_EQ(diagnostic_names.size(), 2u);
  EXPECT_NE(diagnostic_names[1].find("ayaz native"), std::string::npos);
  EXPECT_NE(diagnostic_names[1].find("extent=8x8x1 host_extent=8x8x1"),
            std::string::npos);
  EXPECT_NE(diagnostic_names[1].find("mips=4 host_mips=4 layers=1 top=0 initial=0"),
            std::string::npos);
  emulation.DestroyDevice(kNative);
}

}  // namespace
}  // namespace mocktail::graphics
