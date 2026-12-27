#ifndef MOCKTAIL_GRAPHICS_COMMAND_RESET_RETIREMENT_H_
#define MOCKTAIL_GRAPHICS_COMMAND_RESET_RETIREMENT_H_

#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

// Keep recorded resources until the host confirms the reset (including the
// implicit reset at begin). The failure path cannot recycle their storage.
template <typename Reset, typename Retire>
VkResult ResetThenRetire(Reset&& reset, Retire&& retire) {
  const VkResult result = reset();
  if (result == VK_SUCCESS) retire();
  return result;
}

}  // namespace mocktail::graphics::detail

#endif
