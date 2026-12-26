#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
TEST(Etc2AsyncDecodePolicyTest, HaswellRequiresExplicitAsyncOptIn) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  for (auto id : {0x0402u, 0x0416u, 0x0a26u, 0x0c22u, 0x0d26u}) {
    props.deviceID = id;
    EXPECT_FALSE(Etc2AsyncDecodeSupported(props, nullptr));
    EXPECT_FALSE(Etc2AsyncDecodeSupported(props, "0"));
    EXPECT_FALSE(Etc2AsyncDecodeSupported(props, "auto"));
    EXPECT_TRUE(Etc2AsyncDecodeSupported(props, "1"));
  }
}
TEST(Etc2AsyncDecodePolicyTest, OtherGpuDefaultsAreUnchanged) {
  VkPhysicalDeviceProperties props{};
  props.vendorID = 0x8086;
  props.deviceID = 0x1616;
  EXPECT_TRUE(Etc2AsyncDecodeSupported(props, nullptr));
  EXPECT_TRUE(Etc2AsyncDecodeSupported(props, "auto"));
  EXPECT_FALSE(Etc2AsyncDecodeSupported(props, "0"));
  EXPECT_TRUE(Etc2AsyncDecodeSupported(props, "1"));
  props.vendorID = 0x1002;
  props.deviceID = 0x0402;
  EXPECT_TRUE(Etc2AsyncDecodeSupported(props, nullptr));
  EXPECT_FALSE(Etc2AsyncDecodeSupported(props, "0"));
}
}  // namespace
}  // namespace mocktail::graphics
