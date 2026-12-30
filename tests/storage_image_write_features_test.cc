#include "../src/graphics/storage_image_write_features.h"
#include <gtest/gtest.h>
namespace {
using namespace mocktail::graphics::detail;
TEST(StorageImageWriteFeatures, LegacyRequestOwnsItsFeatures) {
  VkPhysicalDeviceFeatures f{};
  f.robustBufferAccess = VK_TRUE;
  VkDeviceCreateInfo i{};
  i.pEnabledFeatures = &f;
  StorageImageWriteFeatureRequest request;
  ASSERT_TRUE(request.Prepare(i, true));
  EXPECT_NE(i.pEnabledFeatures, &f);
  EXPECT_TRUE(i.pEnabledFeatures->shaderStorageImageWriteWithoutFormat);
  EXPECT_TRUE(i.pEnabledFeatures->robustBufferAccess);
  EXPECT_FALSE(f.shaderStorageImageWriteWithoutFormat);
}
TEST(StorageImageWriteFeatures, UnsupportedRequestStaysUnchanged) {
  VkDeviceCreateInfo i{};
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(i, false));
  EXPECT_EQ(i.pEnabledFeatures, nullptr);
  EXPECT_EQ(i.pNext, nullptr);
}
TEST(StorageImageWriteFeatures, CopiesHeadFeatures2PreservingTail) {
  VkPhysicalDeviceVulkan12Features tail{};
  VkPhysicalDeviceFeatures2 f{};
  f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  f.pNext = &tail;
  VkDeviceCreateInfo i{};
  i.pNext = &f;
  StorageImageWriteFeatureRequest request;
  ASSERT_TRUE(request.Prepare(i, true));
  auto *copy = static_cast<const VkPhysicalDeviceFeatures2 *>(i.pNext);
  EXPECT_NE(copy, &f);
  EXPECT_EQ(copy->pNext, &tail);
  EXPECT_TRUE(copy->features.shaderStorageImageWriteWithoutFormat);
  EXPECT_FALSE(f.features.shaderStorageImageWriteWithoutFormat);
}
TEST(StorageImageWriteFeatures, UnknownPrefixAndDuplicateFeaturesRejected) {
  VkPhysicalDeviceFeatures2 f{};
  f.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkPhysicalDeviceVulkan12Features prefix{};
  prefix.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  prefix.pNext = &f;
  VkDeviceCreateInfo i{};
  i.pNext = &prefix;
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(i, true));
  EXPECT_EQ(i.pNext, &prefix);
  f.pNext = &f;
  EXPECT_FALSE(request.Prepare(i, true));
}
TEST(StorageImageWriteFeatures, OnlySupportedNonVrHaswell) {
  VkPhysicalDeviceProperties p{};
  p.vendorID = 0x8086;
  p.deviceID = 0x0402;
  EXPECT_TRUE(StorageImageWriteRepairDevice(p, true, false));
  EXPECT_FALSE(StorageImageWriteRepairDevice(p, false, false));
  EXPECT_FALSE(StorageImageWriteRepairDevice(p, true, true));
  p.deviceID = 0x1612;
  EXPECT_FALSE(StorageImageWriteRepairDevice(p, true, false));
}
} // namespace
