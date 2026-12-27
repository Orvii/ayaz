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

// One slot per swapchain image, not per frame in flight. On a single
// graphics queue the guest's render-complete wait follows acquisition of
// this image, so its previous WSI wait has completed before we signal again.
// Failed presents keep their semaphore alive but never signal it again.
struct PlainPresentSemaphore {
  VkSemaphore ready = VK_NULL_HANDLE;
  bool reusable = true;
};

template <typename Create, typename Submit, typename Present>
VkResult PresentWithImageSemaphore(const VkPresentInfoKHR& info,
                                   PlainPresentSemaphore& slot,
                                   Create&& create, Submit&& submit,
                                   Present&& present) {
  if (!slot.reusable) {
    return OverlayPresentFailure(info, VK_ERROR_DEVICE_LOST);
  }
  if (slot.ready == VK_NULL_HANDLE) {
    slot.ready = create();
    if (slot.ready == VK_NULL_HANDLE) {
      return OverlayPresentFailure(info, VK_ERROR_OUT_OF_DEVICE_MEMORY);
    }
  }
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
  const VkResult result = CompleteOverlayPresent(
      info, submitted,
      [&](std::vector<VkSemaphore>& waits) {
        waits.push_back(slot.ready);
        return true;
      },
      present);
  // A failed allocation/submit with OOM did not consume the guest waits
  // or signal the slot. Otherwise, do not reuse uncertain WSI waits.
  if (submitted == VK_SUCCESS) {
    slot.reusable =
        (result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) &&
        (info.pResults == nullptr || info.pResults[0] == VK_SUCCESS ||
         info.pResults[0] == VK_SUBOPTIMAL_KHR);
  } else if (submitted != VK_ERROR_OUT_OF_HOST_MEMORY &&
             submitted != VK_ERROR_OUT_OF_DEVICE_MEMORY) {
    slot.reusable = false;
  }
  return result;
}

}  // namespace mocktail::graphics::detail

#endif
