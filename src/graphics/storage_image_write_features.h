#pragma once

#include "mocktail/graphics/haswell_pci.h"
#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

inline bool StorageImageWriteRepairDevice(const VkPhysicalDeviceProperties &p,
                                          bool supported, bool vr_handled) {
  return supported && !vr_handled &&
         IsHaswellIntelPciId(p.vendorID, p.deviceID);
}

// Replacement feature storage must outlive the host create, including retries.
// Unknown prefixes are not copied and caller-owned nodes are never modified.
class StorageImageWriteFeatureRequest {
public:
  StorageImageWriteFeatureRequest() = default;
  StorageImageWriteFeatureRequest(const StorageImageWriteFeatureRequest &) =
      delete;
  StorageImageWriteFeatureRequest &
  operator=(const StorageImageWriteFeatureRequest &) = delete;

  bool Prepare(VkDeviceCreateInfo &info, bool supported) {
    if (!supported)
      return false;
    const VkPhysicalDeviceFeatures2 *features = nullptr;
    auto *node = static_cast<const VkBaseInStructure *>(info.pNext);
    for (unsigned count = 0; node && count < 64; ++count, node = node->pNext) {
      if (node->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
        continue;
      if (features)
        return false;
      features = reinterpret_cast<const VkPhysicalDeviceFeatures2 *>(node);
    }
    if (node)
      return false;
    if (!features) {
      legacy_ = info.pEnabledFeatures ? *info.pEnabledFeatures
                                      : VkPhysicalDeviceFeatures{};
      legacy_.shaderStorageImageWriteWithoutFormat = VK_TRUE;
      info.pEnabledFeatures = &legacy_;
      return true;
    }
    if (info.pEnabledFeatures)
      return false;
    if (features->features.shaderStorageImageWriteWithoutFormat)
      return true;
    if (info.pNext != features)
      return false;
    extended_ = *features;
    extended_.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    info.pNext = &extended_;
    return true;
  }

private:
  VkPhysicalDeviceFeatures legacy_{};
  VkPhysicalDeviceFeatures2 extended_{};
};
} // namespace mocktail::graphics::detail
