#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
TEST(VulkanHaswellPolicyTest, HaswellCompatibilityDefaultsAndOptIns) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  for (auto id : {0x0402u, 0x0416u, 0x0a26u, 0x0c22u, 0x0d26u}) {
    SCOPED_TRACE(id);
    props.deviceID = id;
    EXPECT_FALSE(VulkanHostObjectReuseSupported(props));
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(props, "1"), Etc2GpuDecodePolicy::kEnabled);
    for (auto value : {static_cast<const char*>(nullptr), "0", "auto", "1"}) {
      const bool enabled = value != nullptr && value[0] == '1';
      EXPECT_EQ(Etc2AsyncDecodeSupported(props, value), enabled);
      EXPECT_EQ(VulkanTextOverlaySupported(props, value),
                value == nullptr || value[0] != '0');
    }
  }
}
TEST(VulkanHaswellPolicyTest, OtherGpuDefaultsAndOptOuts) {
  VkPhysicalDeviceProperties props{};
  const auto check = [&] {
    SCOPED_TRACE(props.vendorID);
    SCOPED_TRACE(props.deviceID);
    EXPECT_TRUE(VulkanHostObjectReuseSupported(props));
    for (auto value : {static_cast<const char*>(nullptr), "0", "auto", "1"}) {
      const bool enabled = value == nullptr || value[0] != '0';
      EXPECT_EQ(Etc2AsyncDecodeSupported(props, value), enabled);
      EXPECT_EQ(VulkanTextOverlaySupported(props, value), enabled);
    }
  };
  props.vendorID = 0x8086;
  for (auto id : {0x0162u, 0x0f31u, 0x22b0u, 0x1616u, 0x56a0u}) {
    props.deviceID = id;
    check();
  }
  props.deviceID = 0x0402;
  for (auto vendor : {0x1002u, 0x10deu, 0x10005u}) {
    props.vendorID = vendor;
    check();
  }
}
}  // namespace
}  // namespace mocktail::graphics
