#include "../src/graphics/haswell_robust_buffers.h"

#include <gtest/gtest.h>
#include <cstring>

namespace {
using mocktail::graphics::detail::HaswellRobustBuffer2Request;
bool feature = true;
bool extension = true;
bool khr = false;
unsigned queries = 0;
VKAPI_ATTR VkResult VKAPI_CALL Extensions(VkPhysicalDevice, const char*,
    uint32_t* count, VkExtensionProperties* out) {
  if (!out) { *count = extension ? 1u : 0u; return VK_SUCCESS; }
  if (extension && *count) {
    std::strcpy(out[0].extensionName, khr ? VK_KHR_ROBUSTNESS_2_EXTENSION_NAME
                                          : VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
    out[0].specVersion = 1;
    *count = 1;
  }
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Features(VkPhysicalDevice, VkPhysicalDeviceFeatures2* out) {
  ++queries;
  out->features.robustBufferAccess = VK_TRUE;
  auto* extra = static_cast<VkPhysicalDeviceRobustness2FeaturesKHR*>(out->pNext);
  extra->robustBufferAccess2 = feature;
  extra->robustImageAccess2 = VK_TRUE;
  extra->nullDescriptor = VK_TRUE;
}
class HaswellRobustBuffer2Test : public testing::Test {
 protected:
  void SetUp() override {
    feature = extension = true; khr = false; queries = 0;
    core.robustBufferAccess = VK_TRUE;
    info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
    info.pEnabledFeatures = &core;
  }
  bool Prepare(HaswellRobustBuffer2Request& request) {
    return request.Prepare(info, VK_NULL_HANDLE, VK_API_VERSION_1_2,
                           VK_API_VERSION_1_2, Features, Extensions);
  }
  VkPhysicalDeviceFeatures core{};
  VkDeviceCreateInfo info{};
};
TEST_F(HaswellRobustBuffer2Test, LegacyChainRequestsOnlyBufferFeature) {
  HaswellRobustBuffer2Request request;
  const char* names[] = {"VK_KHR_swapchain"};
  info.enabledExtensionCount = 1;
  info.ppEnabledExtensionNames = names;
  ASSERT_TRUE(Prepare(request));
  const auto* extra = static_cast<const VkPhysicalDeviceRobustness2FeaturesKHR*>(info.pNext);
  EXPECT_EQ(extra->robustBufferAccess2, VK_TRUE);
  EXPECT_EQ(extra->robustImageAccess2, VK_FALSE);
  EXPECT_EQ(extra->nullDescriptor, VK_FALSE);
  EXPECT_EQ(extra->pNext, nullptr);
  EXPECT_EQ(info.pEnabledFeatures, &core);
  ASSERT_EQ(info.enabledExtensionCount, 2u);
  EXPECT_STREQ(info.ppEnabledExtensionNames[0], names[0]);
  EXPECT_STREQ(info.ppEnabledExtensionNames[1], VK_EXT_ROBUSTNESS_2_EXTENSION_NAME);
}
TEST_F(HaswellRobustBuffer2Test, ExistingKhrAliasNotDuplicatedAndRootUntouched) {
  HaswellRobustBuffer2Request request;
  khr = true;
  VkPhysicalDeviceFeatures2 root{};
  root.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  root.features.robustBufferAccess = VK_TRUE;
  const char* names[] = {VK_KHR_ROBUSTNESS_2_EXTENSION_NAME};
  info.pEnabledFeatures = nullptr;
  info.pNext = &root;
  info.enabledExtensionCount = 1;
  info.ppEnabledExtensionNames = names;
  ASSERT_TRUE(Prepare(request));
  EXPECT_EQ(info.enabledExtensionCount, 1u);
  EXPECT_STREQ(info.ppEnabledExtensionNames[0], names[0]);
  const auto* extra = static_cast<const VkPhysicalDeviceRobustness2FeaturesKHR*>(info.pNext);
  EXPECT_EQ(extra->pNext, &root);
  EXPECT_EQ(root.pNext, nullptr);
}
TEST_F(HaswellRobustBuffer2Test, MissingExtensionFeatureOrCoreLeavesRequestUnchanged) {
  for (int cause = 0; cause < 3; ++cause) {
    HaswellRobustBuffer2Request request;
    extension = cause != 0;
    feature = cause != 1;
    core.robustBufferAccess = cause != 2;
    EXPECT_FALSE(Prepare(request));
    EXPECT_EQ(info.pNext, nullptr);
    EXPECT_EQ(info.enabledExtensionCount, 0u);
    EXPECT_EQ(info.pEnabledFeatures, &core);
  }
}
TEST_F(HaswellRobustBuffer2Test, GuestFeatureAndUpdateAfterBindAreNotRewritten) {
  HaswellRobustBuffer2Request request;
  VkPhysicalDeviceRobustness2FeaturesKHR guest{};
  guest.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR;
  info.pNext = &guest;
  EXPECT_FALSE(Prepare(request));
  EXPECT_EQ(info.pNext, &guest);
  EXPECT_EQ(guest.robustBufferAccess2, VK_FALSE);
  VkPhysicalDeviceVulkan12Features indexing{};
  indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  indexing.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
  info.pNext = &indexing;
  EXPECT_FALSE(Prepare(request));
  EXPECT_EQ(info.pNext, &indexing);
  EXPECT_EQ(queries, 0u);
}
}
