#include "mocktail/graphics/texture_wave32.h"
#include "mocktail/graphics/vulkan_object_reuse.h"

#include <gtest/gtest.h>
#include <cstring>

namespace mocktail::graphics {
namespace {

struct Capabilities {
  bool extension = true;
  bool control = true;
  std::uint32_t minimum = 32;
  std::uint32_t maximum = 64;
  std::uint32_t subgroups = 16;
  VkShaderStageFlags stages = VK_SHADER_STAGE_COMPUTE_BIT;
};
Capabilities caps;

VKAPI_ATTR VkResult VKAPI_CALL Enumerate(
    VkPhysicalDevice, const char*, std::uint32_t* count,
    VkExtensionProperties* properties) {
  if (!properties) {
    *count = caps.extension ? 1 : 0;
    return VK_SUCCESS;
  }
  if (!caps.extension) {
    *count = 0;
    return VK_SUCCESS;
  }
  if (*count < 1) return VK_INCOMPLETE;
  std::strcpy(properties[0].extensionName,
              VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
  properties[0].specVersion = 1;
  *count = 1;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Features(VkPhysicalDevice,
                                   VkPhysicalDeviceFeatures2* features) {
  auto* subgroup = static_cast<VkPhysicalDeviceSubgroupSizeControlFeatures*>(
      features->pNext);
  subgroup->subgroupSizeControl = caps.control;
  subgroup->computeFullSubgroups = VK_TRUE;
}
VKAPI_ATTR void VKAPI_CALL Properties(VkPhysicalDevice,
                                     VkPhysicalDeviceProperties2* properties) {
  auto* subgroup = static_cast<VkPhysicalDeviceSubgroupSizeControlProperties*>(
      properties->pNext);
  subgroup->minSubgroupSize = caps.minimum;
  subgroup->maxSubgroupSize = caps.maximum;
  subgroup->maxComputeWorkgroupSubgroups = caps.subgroups;
  subgroup->requiredSubgroupSizeStages = caps.stages;
}

struct TextureWave32Test : ::testing::Test {
  void SetUp() override { caps = {}; }
  VkPhysicalDevice gpu = reinterpret_cast<VkPhysicalDevice>(1);
  bool Prepare(TextureWave32Request& request, VkDeviceCreateInfo& info,
               std::uint32_t api = VK_API_VERSION_1_2,
               std::uint32_t physical_api = VK_API_VERSION_1_3) {
    return request.Prepare(info, gpu, api, physical_api, Features, Properties,
                           Enumerate);
  }
};

TEST_F(TextureWave32Test, ExactOptInAndFailurePolicy) {
  EXPECT_FALSE(TextureWave32Requested(nullptr));
  EXPECT_FALSE(TextureWave32Requested("auto"));
  EXPECT_FALSE(TextureWave32Requested("1"));
  EXPECT_FALSE(TextureWave32Requested("64"));
  EXPECT_FALSE(TextureWave32Requested("32 "));
  EXPECT_TRUE(TextureWave32Requested("32"));
  EXPECT_TRUE(CanRetryWithoutTextureWave32(VK_ERROR_FEATURE_NOT_PRESENT));
  EXPECT_TRUE(CanRetryWithoutTextureWave32(VK_ERROR_EXTENSION_NOT_PRESENT));
  EXPECT_FALSE(CanRetryWithoutTextureWave32(VK_ERROR_DEVICE_LOST));
  EXPECT_FALSE(CanRetryWithoutTextureWave32(VK_ERROR_OUT_OF_DEVICE_MEMORY));
}

TEST_F(TextureWave32Test, Vulkan12AddsOnlyOwnedExtensionAndFeature) {
  const char* extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  VkPhysicalDeviceFeatures2 root{};
  root.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkDeviceCreateInfo guest{};
  guest.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  guest.pNext = &root;
  guest.enabledExtensionCount = 1;
  guest.ppEnabledExtensionNames = extensions;
  auto host = guest;
  TextureWave32Request request;
  ASSERT_TRUE(Prepare(request, host));
  EXPECT_TRUE(request.injected());
  ASSERT_EQ(host.enabledExtensionCount, 2u);
  EXPECT_STREQ(host.ppEnabledExtensionNames[0], extensions[0]);
  EXPECT_STREQ(host.ppEnabledExtensionNames[1],
               VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
  auto* added = static_cast<const VkPhysicalDeviceSubgroupSizeControlFeatures*>(
      host.pNext);
  ASSERT_NE(added, nullptr);
  EXPECT_EQ(added->sType,
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES);
  EXPECT_EQ(added->pNext, &root);
  EXPECT_EQ(added->subgroupSizeControl, VK_TRUE);
  EXPECT_EQ(added->computeFullSubgroups, VK_FALSE);
  EXPECT_EQ(guest.pNext, &root);
  EXPECT_EQ(guest.enabledExtensionCount, 1u);
  EXPECT_EQ(root.pNext, nullptr);
  const auto enabled_key = VulkanDeviceKey(gpu, host);
  EXPECT_NE(enabled_key, VulkanDeviceKey(gpu, guest));
}

TEST_F(TextureWave32Test, Vulkan13DoesNotRequireExtension) {
  caps.extension = false;
  VkDeviceCreateInfo info{};
  TextureWave32Request request;
  EXPECT_TRUE(Prepare(request, info, VK_API_VERSION_1_3));
  EXPECT_EQ(info.enabledExtensionCount, 0u);
  EXPECT_TRUE(request.injected());
}

TEST_F(TextureWave32Test, ExistingFeatureIsReusedWithoutDuplicate) {
  const char* extensions[] = {VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME};
  VkPhysicalDeviceSubgroupSizeControlFeatures subgroup{};
  subgroup.sType =
      VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
  subgroup.subgroupSizeControl = VK_TRUE;
  VkDeviceCreateInfo info{};
  info.pNext = &subgroup;
  info.enabledExtensionCount = 1;
  info.ppEnabledExtensionNames = extensions;
  TextureWave32Request request;
  EXPECT_TRUE(Prepare(request, info));
  EXPECT_FALSE(request.injected());
  EXPECT_EQ(info.pNext, &subgroup);
  EXPECT_EQ(info.enabledExtensionCount, 1u);
  EXPECT_EQ(info.ppEnabledExtensionNames, extensions);
  auto enabled = VulkanDeviceKey(gpu, info);
  subgroup.subgroupSizeControl = VK_FALSE;
  EXPECT_NE(enabled, VulkanDeviceKey(gpu, info));
  TextureWave32Request disabled;
  EXPECT_FALSE(Prepare(disabled, info));
  EXPECT_EQ(subgroup.subgroupSizeControl, VK_FALSE);
}

TEST_F(TextureWave32Test, PromotedFeatureIsRespected) {
  VkPhysicalDeviceVulkan13Features features{};
  features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
  VkDeviceCreateInfo info{};
  info.pNext = &features;
  TextureWave32Request disabled;
  EXPECT_FALSE(Prepare(disabled, info, VK_API_VERSION_1_3));
  EXPECT_EQ(info.pNext, &features);
  EXPECT_EQ(features.subgroupSizeControl, VK_FALSE);
  features.subgroupSizeControl = VK_TRUE;
  TextureWave32Request enabled;
  EXPECT_TRUE(Prepare(enabled, info, VK_API_VERSION_1_3));
  EXPECT_FALSE(enabled.injected());
  EXPECT_EQ(info.pNext, &features);
}

TEST_F(TextureWave32Test, UnsupportedDevicesKeepUnchangedRequest) {
  const char* extension[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  for (auto unavailable : {0, 1, 2, 3, 4, 5, 6}) {
    caps = {};
    switch (unavailable) {
      case 0: caps.extension = false; break;
      case 1: caps.control = false; break;
      case 2: caps.minimum = 64; break;
      case 3: caps.maximum = 16; break;
      case 4: caps.subgroups = 1; break;
      case 5: caps.stages = VK_SHADER_STAGE_FRAGMENT_BIT; break;
      default: break;
    }
    VkDeviceCreateInfo info{};
    info.enabledExtensionCount = 1;
    info.ppEnabledExtensionNames = extension;
    TextureWave32Request request;
    EXPECT_FALSE(Prepare(request, info, unavailable == 6
                            ? VK_API_VERSION_1_0 : VK_API_VERSION_1_2))
        << unavailable;
    EXPECT_FALSE(request.injected());
    EXPECT_EQ(info.pNext, nullptr);
    EXPECT_EQ(info.enabledExtensionCount, 1u);
    EXPECT_EQ(info.ppEnabledExtensionNames, extension);
  }
}

struct PipelineFixture {
  std::vector<std::uint32_t> requests;
  VkResult wave_result = VK_SUCCESS;
  unsigned destroyed = 0;
};
PipelineFixture pipeline;
VKAPI_ATTR VkResult VKAPI_CALL CreatePipeline(
    VkDevice, VkPipelineCache, std::uint32_t count,
    const VkComputePipelineCreateInfo* info, const VkAllocationCallbacks*,
    VkPipeline* output) {
  EXPECT_EQ(count, 1u);
  auto* subgroup =
      static_cast<const VkPipelineShaderStageRequiredSubgroupSizeCreateInfo*>(
          info->stage.pNext);
  pipeline.requests.push_back(subgroup ? subgroup->requiredSubgroupSize : 0);
  if (subgroup) {
    EXPECT_EQ(subgroup->sType,
              VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO);
    if (pipeline.wave_result != VK_SUCCESS) {
      *output = VK_NULL_HANDLE;
      return pipeline.wave_result;
    }
  }
  *output = reinterpret_cast<VkPipeline>(1);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyPipeline(VkDevice, VkPipeline,
                                         const VkAllocationCallbacks*) {
  ++pipeline.destroyed;
}

TEST_F(TextureWave32Test, OnlyLocalDecodeStageGetsRequiredSubgroup) {
  for (bool requested : {false, true}) {
    pipeline = {};
    VkComputePipelineCreateInfo info{};
    VkPipeline output = VK_NULL_HANDLE;
    bool active = !requested;
    ASSERT_EQ(CreateTextureDecodePipeline(CreatePipeline, DestroyPipeline,
        VK_NULL_HANDLE, info, requested, &output, &active), VK_SUCCESS);
    EXPECT_EQ(active, requested);
    EXPECT_EQ(info.stage.pNext, nullptr);
    EXPECT_EQ(pipeline.requests,
              (std::vector<std::uint32_t>{requested ? 32u : 0u}));
  }
}

TEST_F(TextureWave32Test, OptionalPipelineFailureRetriesUnmodifiedStage) {
  pipeline = {};
  pipeline.wave_result = VK_ERROR_FEATURE_NOT_PRESENT;
  VkComputePipelineCreateInfo info{};
  VkPipeline output = VK_NULL_HANDLE;
  bool active = true;
  ASSERT_EQ(CreateTextureDecodePipeline(CreatePipeline, DestroyPipeline,
      VK_NULL_HANDLE, info, true, &output, &active), VK_SUCCESS);
  EXPECT_FALSE(active);
  EXPECT_EQ(pipeline.requests, (std::vector<std::uint32_t>{32, 0}));
  EXPECT_EQ(info.stage.pNext, nullptr);
}

TEST_F(TextureWave32Test, DeviceLossAndOomAreNotRetried) {
  for (auto error : {VK_ERROR_DEVICE_LOST, VK_ERROR_OUT_OF_DEVICE_MEMORY}) {
    pipeline = {};
    pipeline.wave_result = error;
    VkComputePipelineCreateInfo info{};
    VkPipeline output = VK_NULL_HANDLE;
    bool active = true;
    ASSERT_EQ(CreateTextureDecodePipeline(CreatePipeline, DestroyPipeline,
        VK_NULL_HANDLE, info, true, &output, &active), error);
    EXPECT_FALSE(active);
    EXPECT_EQ(pipeline.requests, (std::vector<std::uint32_t>{32}));
  }
}

}  // namespace
}  // namespace mocktail::graphics
