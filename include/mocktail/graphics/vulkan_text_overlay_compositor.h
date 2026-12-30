#ifndef MOCKTAIL_GRAPHICS_VULKAN_TEXT_OVERLAY_COMPOSITOR_H_
#define MOCKTAIL_GRAPHICS_VULKAN_TEXT_OVERLAY_COMPOSITOR_H_

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>

namespace mocktail {
namespace graphics {

// Registered Vulkan objects remain caller-owned and must be unregistered
// before host destruction. Unsupported registrations fall back cleanly.
class VulkanTextOverlayCompositor final {
 public:
  VulkanTextOverlayCompositor();
  ~VulkanTextOverlayCompositor();

  VulkanTextOverlayCompositor(const VulkanTextOverlayCompositor&) = delete;
  VulkanTextOverlayCompositor& operator=(const VulkanTextOverlayCompositor&) =
      delete;

  // Register synchronization for an eligible single graphics queue, without
  // importing libplacebo or drawing text. The first plain bridge records its
  // reusable command buffer automatically.
  bool RegisterPresentationDevice(
      VkDevice device, std::uint32_t graphics_queue_family,
      PFN_vkGetDeviceProcAddr get_device_proc_addr,
      bool defer_plain_retirement = false,
      PFN_vkQueueSubmit observed_bridge_submit = nullptr);

  // enabled_features must match vkCreateDevice. Proc callbacks resolve host
  // functions directly, bypassing the Android adapter.
  bool RegisterDevice(VkInstance instance, VkPhysicalDevice physical_device,
                      VkDevice device, std::uint32_t api_version,
                      const char* const* enabled_extensions,
                      std::uint32_t enabled_extension_count,
                      std::uint32_t graphics_queue_family,
                      std::uint32_t graphics_queue_count,
                      const VkPhysicalDeviceFeatures2* enabled_features,
                      PFN_vkGetInstanceProcAddr get_instance_proc_addr,
                      PFN_vkGetDeviceProcAddr get_device_proc_addr,
                      bool single_plain_graphics_queue,
                      PFN_vkQueueSubmit observed_bridge_submit);
  VkResult DestroyDevice(VkDevice device);

  bool RegisterQueue(VkDevice device, VkQueue queue, std::uint32_t queue_family,
                     std::uint32_t queue_index);

  bool RegisterSwapchain(VkDevice device, VkSwapchainKHR swapchain,
                         const VkSwapchainCreateInfoKHR& create_info,
                         const VkImage* images, std::uint32_t image_count);
  VkResult DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain,
                            std::function<void()> host_destroy = {},
                            bool allow_defer = true);
  void NoteAcquire(VkDevice device, VkSwapchainKHR swapchain, std::uint32_t index,
                   VkSemaphore semaphore, VkFence fence);
  void NoteAcquireFence(VkDevice device, VkFence fence, bool completed);
  void NoteSemaphoreDestroyed(VkDevice device, VkSemaphore semaphore);

  // Adapter operations serialize only queues imported by libplacebo.
  VkResult QueueSubmit(VkQueue queue, std::uint32_t submit_count,
                       const VkSubmitInfo* submits, VkFence fence,
                       PFN_vkQueueSubmit fallback,
                       VkFence guest_fence = VK_NULL_HANDLE);
  VkResult QueueSubmit2(VkQueue queue, std::uint32_t submit_count,
                        const VkSubmitInfo2* submits, VkFence fence,
                        PFN_vkQueueSubmit2 fallback,
                        VkFence guest_fence = VK_NULL_HANDLE);
  VkResult QueueBindSparse(VkQueue queue, std::uint32_t bind_info_count,
                           const VkBindSparseInfo* bind_info, VkFence fence,
                           PFN_vkQueueBindSparse fallback);
  VkResult QueueWaitIdle(VkQueue queue, PFN_vkQueueWaitIdle fallback);
  void WithQueue(VkQueue queue, const std::function<void()>& work);
  VkResult DeviceWaitIdle(VkDevice device, PFN_vkDeviceWaitIdle fallback);

  // After wait collapse, fallback receives only compositor-owned semaphores.
  VkResult QueuePresent(VkQueue queue, const VkPresentInfoKHR* present_info,
                        PFN_vkQueuePresentKHR fallback);

 private:
  template <typename Fn, typename... Args>
  VkResult CallQueue(Fn fallback, VkQueue queue, Args... args);

  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace graphics
}  // namespace mocktail

#endif  // MOCKTAIL_GRAPHICS_VULKAN_TEXT_OVERLAY_COMPOSITOR_H_
