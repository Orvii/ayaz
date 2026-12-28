#include "../src/graphics/storage_image_write_features.h"

#include <gtest/gtest.h>
#include <cstring>

namespace mocktail::graphics::detail {
namespace {
VkDeviceCreateInfo DeviceInfo() {
  VkDeviceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  return info;
}

TEST(StorageImageWriteFeaturesTest, RestrictsPolicyToSupportedNonVrHaswell) {
  VkPhysicalDeviceProperties properties{};
  properties.vendorID = 0x8086;
  properties.deviceID = 0x0402;
  EXPECT_TRUE(StorageImageWriteRepairDevice(properties, true, false));
  EXPECT_FALSE(StorageImageWriteRepairDevice(properties, false, false));
  EXPECT_FALSE(StorageImageWriteRepairDevice(properties, true, true));
  properties.deviceID = 0x1234;
  EXPECT_FALSE(StorageImageWriteRepairDevice(properties, true, false));
  properties.deviceID = 0x0402;
  properties.vendorID = 0x1002;
  EXPECT_FALSE(StorageImageWriteRepairDevice(properties, true, false));
}

TEST(StorageImageWriteFeaturesTest, UnsupportedRequestIsUnchanged) {
  VkPhysicalDeviceFeatures original{};
  original.geometryShader = VK_TRUE;
  auto info = DeviceInfo();
  info.pEnabledFeatures = &original;
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(info, false));
  EXPECT_EQ(info.pEnabledFeatures, &original);
  EXPECT_EQ(original.geometryShader, VK_TRUE);
  EXPECT_EQ(original.shaderStorageImageWriteWithoutFormat, VK_FALSE);
}

TEST(StorageImageWriteFeaturesTest, LegacyCopyPreservesAllOtherFeatureBits) {
  VkPhysicalDeviceFeatures original{};
  original.textureCompressionETC2 = VK_FALSE;
  original.textureCompressionBC = VK_TRUE;
  original.geometryShader = VK_TRUE;
  original.shaderInt64 = VK_TRUE;
  const auto before = original;
  auto expected = original;
  expected.shaderStorageImageWriteWithoutFormat = VK_TRUE;
  auto info = DeviceInfo();
  info.pEnabledFeatures = &original;
  StorageImageWriteFeatureRequest request;
  ASSERT_TRUE(request.Prepare(info, true));
  EXPECT_NE(info.pEnabledFeatures, &original);
  EXPECT_EQ(std::memcmp(info.pEnabledFeatures, &expected, sizeof(expected)), 0);
  EXPECT_EQ(std::memcmp(&original, &before, sizeof(original)), 0);
  EXPECT_EQ(info.pEnabledFeatures->shaderStorageImageReadWithoutFormat, VK_FALSE);
  // Both the initial host request and its retry refer to the same owned copy.
  const auto retry = info;
  EXPECT_EQ(retry.pEnabledFeatures, info.pEnabledFeatures);
  EXPECT_EQ(retry.pEnabledFeatures->shaderStorageImageWriteWithoutFormat, VK_TRUE);
}

TEST(StorageImageWriteFeaturesTest, NullLegacyRequestEnablesOnlyWriting) {
  auto info = DeviceInfo();
  StorageImageWriteFeatureRequest request;
  ASSERT_TRUE(request.Prepare(info, true));
  VkPhysicalDeviceFeatures expected{};
  expected.shaderStorageImageWriteWithoutFormat = VK_TRUE;
  EXPECT_EQ(std::memcmp(info.pEnabledFeatures, &expected, sizeof(expected)), 0);
  EXPECT_EQ(info.pNext, nullptr);
}

TEST(StorageImageWriteFeaturesTest, HeadFeatures2CopyPreservesCallerAndTail) {
  VkPhysicalDeviceVulkan12Features tail{};
  tail.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  tail.timelineSemaphore = VK_TRUE;
  VkPhysicalDeviceFeatures2 original{};
  original.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  original.pNext = &tail;
  original.features.shaderInt16 = VK_TRUE;
  original.features.textureCompressionBC = VK_TRUE;
  const auto before = original;
  auto info = DeviceInfo();
  info.pNext = &original;
  StorageImageWriteFeatureRequest request;
  ASSERT_TRUE(request.Prepare(info, true));
  ASSERT_NE(info.pNext, &original);
  const auto* patched = static_cast<const VkPhysicalDeviceFeatures2*>(info.pNext);
  EXPECT_EQ(info.pEnabledFeatures, nullptr);
  EXPECT_EQ(patched->pNext, &tail);
  auto expected = original.features;
  expected.shaderStorageImageWriteWithoutFormat = VK_TRUE;
  EXPECT_EQ(std::memcmp(&patched->features, &expected, sizeof(expected)), 0);
  EXPECT_EQ(std::memcmp(&original, &before, sizeof(original)), 0);
  EXPECT_EQ(tail.timelineSemaphore, VK_TRUE);
}

TEST(StorageImageWriteFeaturesTest, UnknownPrefixIsNotModifiedToEnableFeature) {
  VkPhysicalDeviceFeatures2 original{};
  original.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkPhysicalDeviceVulkan12Features prefix{};
  prefix.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  prefix.pNext = &original;
  auto info = DeviceInfo();
  info.pNext = &prefix;
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &prefix);
  EXPECT_EQ(prefix.pNext, &original);
  EXPECT_EQ(original.features.shaderStorageImageWriteWithoutFormat, VK_FALSE);
}

TEST(StorageImageWriteFeaturesTest, AlreadyEnabledNestedFeatureNeedsNoMutation) {
  VkPhysicalDeviceFeatures2 original{};
  original.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  original.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
  VkPhysicalDeviceVulkan12Features prefix{};
  prefix.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  prefix.pNext = &original;
  auto info = DeviceInfo();
  info.pNext = &prefix;
  StorageImageWriteFeatureRequest request;
  EXPECT_TRUE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &prefix);
  EXPECT_EQ(prefix.pNext, &original);
  EXPECT_EQ(info.pEnabledFeatures, nullptr);
  EXPECT_EQ(original.features.shaderStorageImageReadWithoutFormat, VK_FALSE);
}

TEST(StorageImageWriteFeaturesTest, InvalidDualFeatureFormsRemainUnchanged) {
  VkPhysicalDeviceFeatures legacy{};
  VkPhysicalDeviceFeatures2 root{};
  root.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  auto info = DeviceInfo();
  info.pEnabledFeatures = &legacy;
  info.pNext = &root;
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &root);
  EXPECT_EQ(info.pEnabledFeatures, &legacy);
  EXPECT_EQ(root.features.shaderStorageImageWriteWithoutFormat, VK_FALSE);
}

TEST(StorageImageWriteFeaturesTest, RepeatedFeatures2AreRejectedWithoutMutation) {
  VkPhysicalDeviceFeatures2 second{};
  second.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkPhysicalDeviceFeatures2 first{};
  first.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  first.pNext = &second;
  auto info = DeviceInfo();
  info.pNext = &first;
  StorageImageWriteFeatureRequest request;
  EXPECT_FALSE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &first);
  EXPECT_EQ(first.features.shaderStorageImageWriteWithoutFormat, VK_FALSE);
  EXPECT_EQ(second.features.shaderStorageImageWriteWithoutFormat, VK_FALSE);
}
}  // namespace
}  // namespace mocktail::graphics::detail
