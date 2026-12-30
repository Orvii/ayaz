#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "../src/graphics/vulkan_extent_guard.h"

#include <gtest/gtest.h>
#include <cstdint>
#include <cstring>

namespace mocktail::graphics {
namespace {
template <class T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
unsigned creates;
unsigned destroys;
VkExtent3D last_extent;
VkFormat last_format;
VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice,
    const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out) {
  ++creates;
  last_extent = info->extent;
  last_format = info->format;
  *out = Handle<VkImage>(33);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage,
    const VkAllocationCallbacks*) { ++destroys; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
  if (std::strcmp(name, "vkCreateImage") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(CreateImage);
  if (std::strcmp(name, "vkDestroyImage") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(DestroyImage);
  return nullptr;
}

TEST(VulkanResizeExtentTest, InvalidImageNeverReachesNativeOrEmulatedDriver) {
  for (bool emulated : {false, true}) {
    SCOPED_TRACE(emulated);
    VulkanEtc2Emulation emulation;
    const auto device = Handle<VkDevice>(31);
    VkPhysicalDeviceMemoryProperties memory{};
    emulation.RegisterDevice(device, Handle<VkPhysicalDevice>(32), emulated,
                             memory, Get, false, false, false, false);
    for (VkFormat format : {VK_FORMAT_R8G8B8A8_UNORM,
                            VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK}) {
      creates = destroys = 0;
      VkImageCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
      info.imageType = VK_IMAGE_TYPE_2D;
      info.format = format;
      info.mipLevels = info.arrayLayers = 1;
      info.samples = VK_SAMPLE_COUNT_1_BIT;
      info.tiling = VK_IMAGE_TILING_OPTIMAL;
      info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
      for (VkExtent3D extent : {VkExtent3D{0, 4, 1}, VkExtent3D{4, 0, 1},
                                VkExtent3D{4, 4, 0}}) {
        info.extent = extent;
        VkImage image = VK_NULL_HANDLE;
        EXPECT_EQ(emulation.CreateImage(device, &info, nullptr, &image),
                  VK_ERROR_UNKNOWN);
        EXPECT_EQ(image, VK_NULL_HANDLE);
        EXPECT_EQ(creates, 0u);
        EXPECT_EQ(emulation.TextureBytes().decoded, 0u);
      }
      info.extent = {4, 4, 1};
      VkImage image = VK_NULL_HANDLE;
      ASSERT_EQ(emulation.CreateImage(device, &info, nullptr, &image), VK_SUCCESS);
      EXPECT_EQ(creates, 1u);
      EXPECT_GT(last_extent.width, 0u);
      EXPECT_GT(last_extent.height, 0u);
      EXPECT_EQ(last_extent.depth, 1u);
      EXPECT_EQ(last_format, emulated && format == VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK
                                 ? VK_FORMAT_R8G8B8A8_UNORM : format);
      emulation.DestroyImage(device, image, nullptr);
      EXPECT_EQ(destroys, 1u);
      EXPECT_EQ(emulation.TextureBytes().compressed, 0u);
      EXPECT_EQ(emulation.TextureBytes().decoded, 0u);
    }
    emulation.DestroyDevice(device);
  }
}

TEST(VulkanResizeExtentTest, SwapchainExtentRejectsOnlyEmptyAxes) {
  EXPECT_FALSE(detail::ValidSwapchainExtent({0, 720}));
  EXPECT_FALSE(detail::ValidSwapchainExtent({1280, 0}));
  EXPECT_FALSE(detail::ValidSwapchainExtent({0, 0}));
  EXPECT_TRUE(detail::ValidSwapchainExtent({1, 1}));
  EXPECT_TRUE(detail::ValidSwapchainExtent({1280, 720}));
}
}  // namespace
}  // namespace mocktail::graphics
