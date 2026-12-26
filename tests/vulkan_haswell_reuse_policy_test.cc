#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
TEST(VulkanHaswellReusePolicyTest, DisablesReuseForHaswellRegardlessOfDecodeOverride) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  for (auto id : {0x0402u, 0x0416u, 0x0a26u, 0x0c22u, 0x0d26u}) {
    props.deviceID = id;
    EXPECT_FALSE(VulkanHostObjectReuseSupported(props));
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(props, "1"), Etc2GpuDecodePolicy::kEnabled);
    EXPECT_FALSE(VulkanHostObjectReuseSupported(props));
  }
}
TEST(VulkanHaswellReusePolicyTest, LeavesOtherGpusUnchanged) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  for (auto id : {0x0162u, 0x0f31u, 0x22b0u, 0x1616u, 0x56a0u}) {
    props.deviceID = id;
    EXPECT_TRUE(VulkanHostObjectReuseSupported(props));
  }
  props.deviceID = 0x0402;
  for (auto vendor : {0x1002u, 0x10deu, 0x10005u}) {
    props.vendorID = vendor;
    EXPECT_TRUE(VulkanHostObjectReuseSupported(props));
  }
}
}  // namespace
}  // namespace mocktail::graphics
