#pragma once
#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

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

 private:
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
  VkPhysicalDeviceFeatures legacy_{};
  VkPhysicalDeviceFeatures2 extended_{};
};

}  // namespace mocktail::graphics::detail
