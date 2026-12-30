#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <vector>

namespace mocktail::graphics {

inline bool TextureWave32Requested(const char* value) {
  return value != nullptr &&
         (std::strcmp(value, "1") == 0 || std::strcmp(value, "32") == 0);
}

inline bool CanRetryWithoutTextureWave32(VkResult result) {
  return result == VK_ERROR_FEATURE_NOT_PRESENT ||
         result == VK_ERROR_EXTENSION_NOT_PRESENT ||
         result == VK_ERROR_INITIALIZATION_FAILED;
}

// Owns only the optional host feature/extension additions. The guest's
// feature structs, extension array and API version are never changed.
// Lives until vkCreateDevice returns; a failed optional request can be
// retried using the original host create info.
class TextureWave32Request {
 public:
  TextureWave32Request() = default;
  TextureWave32Request(const TextureWave32Request&) = delete;
  TextureWave32Request& operator=(const TextureWave32Request&) = delete;

  bool Prepare(VkDeviceCreateInfo& info, VkPhysicalDevice physical,
               std::uint32_t instance_api, std::uint32_t physical_api,
               PFN_vkGetPhysicalDeviceFeatures2 get_features,
               PFN_vkGetPhysicalDeviceProperties2 get_properties,
               PFN_vkEnumerateDeviceExtensionProperties enumerate) {
    const auto api = std::min(instance_api, physical_api);
    if (api < VK_API_VERSION_1_1 || !get_features || !get_properties)
      return false;

    const bool core = api >= VK_API_VERSION_1_3;
    bool requested_extension = false;
    for (std::uint32_t i = 0; i < info.enabledExtensionCount; ++i) {
      if (info.ppEnabledExtensionNames[i] &&
          std::strcmp(info.ppEnabledExtensionNames[i],
                      VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) == 0)
        requested_extension = true;
    }

    if (!core) {
      if (!enumerate) return false;
      std::uint32_t count = 0;
      if (enumerate(physical, nullptr, &count, nullptr) != VK_SUCCESS ||
          count == 0 || count > 4096)
        return false;
      std::vector<VkExtensionProperties> available(count);
      if (enumerate(physical, nullptr, &count, available.data()) != VK_SUCCESS)
        return false;
      available.resize(count);
      if (std::none_of(available.begin(), available.end(), [](const auto& ext) {
            return std::strcmp(ext.extensionName,
                               VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME) == 0;
          }))
        return false;
    }

    // Do not add duplicate promoted structs or override explicitly
    // disabled features. Reuse a compatible, already enabled feature.
    bool existing = false;
    for (auto* next = static_cast<const VkBaseInStructure*>(info.pNext);
         next; next = next->pNext) {
      if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) {
        if (!core || existing ||
            !reinterpret_cast<const VkPhysicalDeviceVulkan13Features*>(next)
                 ->subgroupSizeControl)
          return false;
        existing = true;
      }
      if (next->sType ==
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES) {
        if (existing || (!core && !requested_extension) ||
            !reinterpret_cast<const VkPhysicalDeviceSubgroupSizeControlFeatures*>(
                 next)->subgroupSizeControl)
          return false;
        existing = true;
      }
    }

    VkPhysicalDeviceSubgroupSizeControlFeatures supported{};
    supported.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &supported;
    get_features(physical, &features);
    if (supported.subgroupSizeControl != VK_TRUE) return false;

    VkPhysicalDeviceSubgroupSizeControlProperties sizes{};
    sizes.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_PROPERTIES;
    VkPhysicalDeviceProperties2 properties{};
    properties.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
    properties.pNext = &sizes;
    get_properties(physical, &properties);
    // The ETC2 decoder's local size is 8x8. Wave32 requires two subgroups.
    if (sizes.minSubgroupSize == 0 || sizes.minSubgroupSize > 32 ||
        sizes.maxSubgroupSize < 32 ||
        sizes.maxComputeWorkgroupSubgroups < 2 ||
        !(sizes.requiredSubgroupSizeStages & VK_SHADER_STAGE_COMPUTE_BIT))
      return false;
    if (existing) return true;

    if (!core && !requested_extension) {
      extensions_.reserve(info.enabledExtensionCount + 1);
      for (std::uint32_t i = 0; i < info.enabledExtensionCount; ++i)
        extensions_.push_back(info.ppEnabledExtensionNames[i]);
      extensions_.push_back(VK_EXT_SUBGROUP_SIZE_CONTROL_EXTENSION_NAME);
      info.enabledExtensionCount = static_cast<std::uint32_t>(extensions_.size());
      info.ppEnabledExtensionNames = extensions_.data();
    }
    feature_.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES;
    feature_.pNext = const_cast<void*>(info.pNext);
    feature_.subgroupSizeControl = VK_TRUE;
    // No full-subgroups request and no global wave-size override.
    info.pNext = &feature_;
    injected_ = true;
    return true;
  }

  bool injected() const { return injected_; }

 private:
  std::vector<const char*> extensions_;
  VkPhysicalDeviceSubgroupSizeControlFeatures feature_{};
  bool injected_ = false;
};

// The create info belongs to the ETC2 decode pipeline. Other pipelines
// never receive the temporary stage chain. Do not retry OOM/device-lost.
inline VkResult CreateTextureDecodePipeline(
    PFN_vkCreateComputePipelines create, PFN_vkDestroyPipeline destroy,
    VkDevice device, VkComputePipelineCreateInfo info, bool request,
    VkPipeline* output, bool* wave32) {
  *wave32 = false;
  if (request && info.stage.pNext == nullptr) {
    VkPipelineShaderStageRequiredSubgroupSizeCreateInfo subgroup{};
    subgroup.sType =
        VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_REQUIRED_SUBGROUP_SIZE_CREATE_INFO;
    subgroup.requiredSubgroupSize = 32;
    info.stage.pNext = &subgroup;
    const VkResult result =
        create(device, VK_NULL_HANDLE, 1, &info, nullptr, output);
    info.stage.pNext = nullptr;
    if (result == VK_SUCCESS) {
      *wave32 = true;
      return result;
    }
    if (*output != VK_NULL_HANDLE) {
      destroy(device, *output, nullptr);
      *output = VK_NULL_HANDLE;
    }
    if (!CanRetryWithoutTextureWave32(result) && result != VK_ERROR_UNKNOWN)
      return result;
  }
  return create(device, VK_NULL_HANDLE, 1, &info, nullptr, output);
}

}  // namespace mocktail::graphics
