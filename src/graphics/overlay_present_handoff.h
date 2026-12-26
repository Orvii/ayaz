#ifndef MOCKTAIL_GRAPHICS_OVERLAY_PRESENT_HANDOFF_H_
#define MOCKTAIL_GRAPHICS_OVERLAY_PRESENT_HANDOFF_H_

#include <vulkan/vulkan.h>
#include <vector>

namespace mocktail::graphics::detail {

inline VkResult OverlayPresentFailure(const VkPresentInfoKHR& info,
                                     VkResult result) {
  if (info.pResults != nullptr) {
    for (uint32_t i = 0; i < info.swapchainCount; ++i)
      info.pResults[i] = result;
  }
  return result;
}

// See vkQueuePresentKHR: once the original waits have been consumed,
// a failure that cannot preserve their state requires device loss. WSI
// rejections below still enqueue the semaphore waits.
inline bool OverlayPresentWaitsEnqueued(VkResult result) {
  switch (result) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
    case VK_ERROR_OUT_OF_DATE_KHR:
    case VK_ERROR_SURFACE_LOST_KHR:
    case VK_ERROR_FULL_SCREEN_EXCLUSIVE_MODE_LOST_EXT:
    case VK_ERROR_PRESENT_TIMING_QUEUE_FULL_EXT:
      return true;
    default:
      return false;
  }
}

template <typename Handoff, typename Present>
VkResult CompleteOverlayPresent(const VkPresentInfoKHR& original,
                                VkResult bridge_result, Handoff&& handoff,
                                Present&& present) {
  if (bridge_result != VK_SUCCESS) {
    // An OOM submit failure preserves synchronization state. Otherwise
    // conservatively treat the logical device as lost, without presenting.
    const VkResult result =
        bridge_result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                bridge_result == VK_ERROR_OUT_OF_DEVICE_MEMORY
            ? bridge_result : VK_ERROR_DEVICE_LOST;
    return OverlayPresentFailure(original, result);
  }
  std::vector<VkSemaphore> done;
  if (!handoff(done) || done.empty()) {
    return OverlayPresentFailure(original, VK_ERROR_DEVICE_LOST);
  }
  VkPresentInfoKHR host = original;
  host.waitSemaphoreCount = static_cast<uint32_t>(done.size());
  host.pWaitSemaphores = done.data();
  const VkResult result = present(&host);
  if (!OverlayPresentWaitsEnqueued(result)) {
    return OverlayPresentFailure(original, VK_ERROR_DEVICE_LOST);
  }
  return result;
}

}  // namespace mocktail::graphics::detail

#endif
