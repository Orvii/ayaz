#pragma once
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace mocktail::graphics::detail {

enum class HaswellRobustBufferMode { kGuestOnly, kCore, kRobust2 };

// Default to the stronger supported bounds semantics on desktop Haswell.
// Keep explicit 0/1 overrides for controlled comparisons and compatibility.
inline HaswellRobustBufferMode SelectHaswellRobustBufferMode(
    const char* value) {
  if (!value || std::strcmp(value, "2") == 0)
    return HaswellRobustBufferMode::kRobust2;
  if (std::strcmp(value, "1") == 0)
    return HaswellRobustBufferMode::kCore;
  return HaswellRobustBufferMode::kGuestOnly;
}

// This is a diagnostic feature request, not a substitute for valid
// synchronization or for robustBufferAccess2 index-buffer semantics.
// Do not modify caller-owned feature chains.
class HaswellRobustBufferRequest {
 public:
  HaswellRobustBufferRequest() = default;
  HaswellRobustBufferRequest(const HaswellRobustBufferRequest&) = delete;
  HaswellRobustBufferRequest& operator=(const HaswellRobustBufferRequest&) = delete;

  bool Prepare(VkDeviceCreateInfo& info, bool supported) {
    if (!supported) return false;
    const VkPhysicalDeviceFeatures2* root = nullptr;
    auto* node = static_cast<const VkBaseInStructure*>(info.pNext);
    for (unsigned count = 0; node && count < 64; ++count, node = node->pNext) {
      switch (node->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
          if (root) return false;
          root = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node);
          break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
          if (UpdateAfterBind(*reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(node)))
            return false;
          break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES:
          if (UpdateAfterBind(*reinterpret_cast<const VkPhysicalDeviceDescriptorIndexingFeatures*>(node)))
            return false;
          break;
        default: break;
      }
    }
    if (node) return false;
    if (root) {
      if (info.pEnabledFeatures || info.pNext != root) return false;
      extended_ = *root;
      extended_.features.robustBufferAccess = VK_TRUE;
      info.pNext = &extended_;
    } else {
      legacy_ = info.pEnabledFeatures ? *info.pEnabledFeatures : VkPhysicalDeviceFeatures{};
      legacy_.robustBufferAccess = VK_TRUE;
      info.pEnabledFeatures = &legacy_;
    }
    return true;
  }

 public:
  // Conservatively skip any update-after-bind feature request. The
  // combination requires additional device properties and is not needed
  // to diagnose ordinary Haswell vertex/descriptor reads.
  template <typename T> static bool UpdateAfterBind(const T& f) {
    return f.descriptorBindingUniformBufferUpdateAfterBind ||
           f.descriptorBindingSampledImageUpdateAfterBind ||
           f.descriptorBindingStorageImageUpdateAfterBind ||
           f.descriptorBindingStorageBufferUpdateAfterBind ||
           f.descriptorBindingUniformTexelBufferUpdateAfterBind ||
           f.descriptorBindingStorageTexelBufferUpdateAfterBind;
  }
  private:
  VkPhysicalDeviceFeatures legacy_{};
  VkPhysicalDeviceFeatures2 extended_{};
};

// Keep caller-owned chains and extension
// lists intact, and never request features the physical device lacks.
class HaswellRobustBuffer2Request {
 public:
  HaswellRobustBuffer2Request() = default;
  HaswellRobustBuffer2Request(const HaswellRobustBuffer2Request&) = delete;
  HaswellRobustBuffer2Request& operator=(const HaswellRobustBuffer2Request&) = delete;

  bool Prepare(VkDeviceCreateInfo& info, VkPhysicalDevice physical,
               uint32_t instance_api, uint32_t device_api,
               PFN_vkGetPhysicalDeviceFeatures2 get_features,
               PFN_vkEnumerateDeviceExtensionProperties enumerate) {
    if (instance_api < VK_API_VERSION_1_1 || device_api < VK_API_VERSION_1_1 ||
        !get_features || !enumerate ||
        (info.enabledExtensionCount && !info.ppEnabledExtensionNames))
      return false;
    bool core = info.pEnabledFeatures && info.pEnabledFeatures->robustBufferAccess;
    bool has_root = false;
    auto* node = static_cast<const VkBaseInStructure*>(info.pNext);
    for (unsigned count = 0; node && count < 64; ++count, node = node->pNext) {
      switch (node->sType) {
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2:
          if (has_root || info.pEnabledFeatures) return false;
          has_root = true;
          core = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node)
                     ->features.robustBufferAccess;
          break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR:
        case VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO:
          return false;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES:
          if (HaswellRobustBufferRequest::UpdateAfterBind(
                  *reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(node)))
            return false;
          break;
        case VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES:
          if (HaswellRobustBufferRequest::UpdateAfterBind(
                  *reinterpret_cast<const VkPhysicalDeviceDescriptorIndexingFeatures*>(node)))
            return false;
          break;
        default: break;
      }
    }
    if (node || !core) return false;
    uint32_t count = 0;
    if (enumerate(physical, nullptr, &count, nullptr) != VK_SUCCESS || !count)
      return false;
    std::vector<VkExtensionProperties> available(count);
    if (enumerate(physical, nullptr, &count, available.data()) != VK_SUCCESS)
      return false;
    available.resize(count);
    const auto supported = [&](const char* name) {
      return std::any_of(available.begin(), available.end(), [&](const auto& ext) {
        return std::strcmp(ext.extensionName, name) == 0;
      });
    };
    const auto enabled = [&](const char* name) {
      for (uint32_t i = 0; i < info.enabledExtensionCount; ++i)
        if (std::strcmp(info.ppEnabledExtensionNames[i], name) == 0) return true;
      return false;
    };
    const char* extension = nullptr;
    // Prefer an already enabled alias rather than appending a second alias.
    for (const char* name : {VK_KHR_ROBUSTNESS_2_EXTENSION_NAME,
                             VK_EXT_ROBUSTNESS_2_EXTENSION_NAME}) {
      if (enabled(name)) {
        if (!supported(name)) return false;
        extension = name;
        break;
      }
    }
    if (!extension) {
      if (supported(VK_KHR_ROBUSTNESS_2_EXTENSION_NAME))
        extension = VK_KHR_ROBUSTNESS_2_EXTENSION_NAME;
      else if (supported(VK_EXT_ROBUSTNESS_2_EXTENSION_NAME))
        extension = VK_EXT_ROBUSTNESS_2_EXTENSION_NAME;
    }
    if (!extension) return false;
    VkPhysicalDeviceRobustness2FeaturesKHR caps{};
    caps.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR;
    VkPhysicalDeviceFeatures2 features{};
    features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    features.pNext = &caps;
    get_features(physical, &features);
    if (!features.features.robustBufferAccess || !caps.robustBufferAccess2)
      return false;

    if (info.enabledExtensionCount)
      extensions_.assign(info.ppEnabledExtensionNames,
                         info.ppEnabledExtensionNames + info.enabledExtensionCount);
    if (!enabled(extension)) extensions_.push_back(extension);
    robust_ = {};
    robust_.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ROBUSTNESS_2_FEATURES_KHR;
    robust_.robustBufferAccess2 = VK_TRUE;
    robust_.pNext = const_cast<void*>(info.pNext);
    info.pNext = &robust_;
    info.enabledExtensionCount = static_cast<uint32_t>(extensions_.size());
    info.ppEnabledExtensionNames = extensions_.data();
    return true;
  }

 private:
  VkPhysicalDeviceRobustness2FeaturesKHR robust_{};
  std::vector<const char*> extensions_;
};

}  // namespace mocktail::graphics::detail
