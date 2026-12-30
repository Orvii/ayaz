#pragma once

#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

// The Vulkan image and WSI valid-usage rules prohibit zero-sized axes.
// Do not invent a size: the window lifecycle owns recovery to a usable extent.
inline bool ValidImageExtent(VkExtent3D extent) {
  return extent.width != 0 && extent.height != 0 && extent.depth != 0;
}
inline bool ValidSwapchainExtent(VkExtent2D extent) {
  return extent.width != 0 && extent.height != 0;
}

}  // namespace mocktail::graphics::detail
