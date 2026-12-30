#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

namespace mocktail::graphics::detail {

inline VkResult OverlayPresentFailure(const VkPresentInfoKHR& info,
                                     VkResult result) {
  if (info.pResults)
    for (std::uint32_t i = 0; i < info.swapchainCount; ++i)
      info.pResults[i] = result;
  return result;
}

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

// Owned by the swapchain image, never by a frame-in-flight index. A failed
// WSI operation keeps the semaphore alive but cannot make it reusable.
struct PlainPresentSemaphore {
  VkSemaphore ready = VK_NULL_HANDLE;
  bool reusable = true;
  // A submitted bridge without an enqueued present has no WSI proof.
  // An uncertain submit failure also requires conservative cleanup.
  bool untracked_submission = false;
};

template <typename Create, typename Submit, typename Present>
VkResult PresentWithImageSemaphore(const VkPresentInfoKHR& info,
                                   PlainPresentSemaphore& slot,
                                   Create&& create, Submit&& submit,
                                   Present&& present) {
  if (!slot.reusable)
    return OverlayPresentFailure(info, VK_ERROR_DEVICE_LOST);
  if (!slot.ready) slot.ready = create();
  if (!slot.ready)
    return OverlayPresentFailure(info, VK_ERROR_OUT_OF_DEVICE_MEMORY);
  std::vector<VkPipelineStageFlags> stages(
      info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
  VkSubmitInfo bridge{};
  bridge.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  bridge.waitSemaphoreCount = info.waitSemaphoreCount;
  bridge.pWaitSemaphores = info.pWaitSemaphores;
  bridge.pWaitDstStageMask = stages.data();
  bridge.signalSemaphoreCount = 1;
  bridge.pSignalSemaphores = &slot.ready;
  const VkResult submitted = submit(&bridge);
  if (submitted != VK_SUCCESS) {
    if (submitted == VK_ERROR_OUT_OF_HOST_MEMORY ||
        submitted == VK_ERROR_OUT_OF_DEVICE_MEMORY)
      return OverlayPresentFailure(info, submitted);
    slot.reusable = false;
    slot.untracked_submission = true;
    return OverlayPresentFailure(info, VK_ERROR_DEVICE_LOST);
  }
  VkPresentInfoKHR host = info;
  host.waitSemaphoreCount = 1;
  host.pWaitSemaphores = &slot.ready;
  const VkResult result = present(&host);
  slot.reusable = (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) &&
      (!info.pResults || info.pResults[0] == VK_SUCCESS ||
       info.pResults[0] == VK_SUBOPTIMAL_KHR);
  slot.untracked_submission = !OverlayPresentWaitsEnqueued(result);
  return !slot.untracked_submission
      ? result : OverlayPresentFailure(info, VK_ERROR_DEVICE_LOST);
}

}  // namespace mocktail::graphics::detail
