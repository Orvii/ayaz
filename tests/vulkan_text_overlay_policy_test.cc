#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {

TEST(VulkanTextOverlayPolicyTest, HaswellDefaultsToDirectPresent) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  for (auto id : {0x0402u, 0x0416u, 0x0a26u, 0x0c22u, 0x0d26u}) {
    props.deviceID = id;
    EXPECT_FALSE(VulkanTextOverlaySupported(props, nullptr));
    EXPECT_FALSE(VulkanTextOverlaySupported(props, "0"));
    EXPECT_FALSE(VulkanTextOverlaySupported(props, "auto"));
    EXPECT_TRUE(VulkanTextOverlaySupported(props, "1"));
  }
}

TEST(VulkanTextOverlayPolicyTest, OtherGpuDefaultsRemainEnabled) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  props.deviceID = 0x1616;
  EXPECT_TRUE(VulkanTextOverlaySupported(props, nullptr));
  EXPECT_TRUE(VulkanTextOverlaySupported(props, "1"));
  EXPECT_FALSE(VulkanTextOverlaySupported(props, "0"));
  for (auto vendor : {0x1002u, 0x10deu, 0x10005u}) {
    props.vendorID = vendor;
    props.deviceID = 0x0402;
    EXPECT_TRUE(VulkanTextOverlaySupported(props, nullptr));
    EXPECT_FALSE(VulkanTextOverlaySupported(props, "0"));
  }
}

}  // namespace
}  // namespace mocktail::graphics
