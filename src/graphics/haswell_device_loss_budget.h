#pragma once

#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

// Protected by the adapter mutex. Repeated errors on a lost device must not
// consume the allowance for its replacement.
class HaswellDeviceLossBudget {
 public:
  bool Observe(bool guarded, bool& lost, VkResult result) {
    if (lost || result != VK_ERROR_DEVICE_LOST) return false;
    lost = true;
    if (guarded && AllowsCreation(true)) ++lost_devices_;
    return true;
  }

  bool AllowsCreation(bool guarded) const { return !guarded || lost_devices_ < 2; }

 private:
  unsigned lost_devices_ = 0;
};

}  // namespace mocktail::graphics::detail
