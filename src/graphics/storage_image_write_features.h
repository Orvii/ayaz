#pragma once

#include <vulkan/vulkan.h>

#include "mocktail/graphics/haswell_pci.h"

namespace mocktail::graphics::detail {

inline bool StorageImageWriteRepairDevice(const VkPhysicalDeviceProperties& properties,
                                         bool supported, bool vr_handled) {
  return supported && !vr_handled &&
         IsHaswellIntelPciId(properties.vendorID, properties.deviceID);
}

// Own the replacement core feature structure until device creation (including
// its retry) completes. Never modify the caller's feature structures.
class StorageImageWriteFeatureRequest {
 public:
  StorageImageWriteFeatureRequest() = default;
  StorageImageWriteFeatureRequest(const StorageImageWriteFeatureRequest&) = delete;
  StorageImageWriteFeatureRequest& operator=(const StorageImageWriteFeatureRequest&) = delete;

  bool Prepare(VkDeviceCreateInfo& info, bool supported) {
    if (!supported) return false;
    const VkPhysicalDeviceFeatures2* found = nullptr;
    const auto* node = static_cast<const VkBaseInStructure*>(info.pNext);
    unsigned int count = 0;
    for (; node != nullptr && count < 64; node = node->pNext, ++count) {
      if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) {
        if (found != nullptr) return false;
        found = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(node);
      }
    }
    if (node != nullptr) return false;
    if (found != nullptr) {
      // A Features2 chain and legacy feature pointer cannot coexist.
      if (info.pEnabledFeatures != nullptr) return false;
      if (found->features.shaderStorageImageWriteWithoutFormat == VK_TRUE)
        return true;
      // Replacing a non-head node would require copying its unknown prefix.
      // Keep that request unchanged instead of mutating caller-owned memory.
      if (info.pNext != found) return false;
      features2_ = *found;
      features2_.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
      info.pNext = &features2_;
      return true;
    }
    features_ = info.pEnabledFeatures != nullptr ? *info.pEnabledFeatures
                                                : VkPhysicalDeviceFeatures{};
    features_.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    info.pEnabledFeatures = &features_;
    return true;
  }

 private:
  VkPhysicalDeviceFeatures features_{};
  VkPhysicalDeviceFeatures2 features2_{};
};

}  // namespace mocktail::graphics::detail
