#pragma once

#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {

// The default command-bearing form of an eligible plain semaphore bridge.
// The immutable primary can be in flight more than once. Its pool is owned
// by the presentation device and must only be destroyed after device idle
// (or device loss), not when an individual swapchain is retired.
class PlainPresentBatch {
 public:
  PlainPresentBatch() = default;
  PlainPresentBatch(const PlainPresentBatch&) = delete;
  PlainPresentBatch& operator=(const PlainPresentBatch&) = delete;

  bool Init(VkDevice device, uint32_t family, PFN_vkGetDeviceProcAddr get) {
    if (!device || !get || pool_) return false;
    const auto create = reinterpret_cast<PFN_vkCreateCommandPool>(
        get(device, "vkCreateCommandPool"));
    const auto destroy = reinterpret_cast<PFN_vkDestroyCommandPool>(
        get(device, "vkDestroyCommandPool"));
    const auto allocate = reinterpret_cast<PFN_vkAllocateCommandBuffers>(
        get(device, "vkAllocateCommandBuffers"));
    const auto begin = reinterpret_cast<PFN_vkBeginCommandBuffer>(
        get(device, "vkBeginCommandBuffer"));
    const auto end = reinterpret_cast<PFN_vkEndCommandBuffer>(
        get(device, "vkEndCommandBuffer"));
    if (!create || !destroy || !allocate || !begin || !end) return false;

    VkCommandPoolCreateInfo pool_info{};
    pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
    pool_info.queueFamilyIndex = family;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (create(device, &pool_info, nullptr, &pool) != VK_SUCCESS) return false;
    VkCommandBufferAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocation.commandPool = pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    VkCommandBufferBeginInfo begin_info{};
    begin_info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin_info.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    if (allocate(device, &allocation, &command) != VK_SUCCESS ||
        begin(command, &begin_info) != VK_SUCCESS ||
        end(command) != VK_SUCCESS) {
      destroy(device, pool, nullptr);
      return false;
    }
    device_ = device;
    pool_ = pool;
    command_ = command;
    destroy_ = destroy;
    return true;
  }

  VkResult Submit(VkQueue queue, const VkSubmitInfo* info,
                  PFN_vkQueueSubmit submit) const {
    if (!submit || !info) return VK_ERROR_INITIALIZATION_FAILED;
    if (!command_) return submit(queue, 1, info, VK_NULL_HANDLE);
    VkSubmitInfo recorded = *info;
    // The caller provides a plain semaphore-only bridge.
    if (recorded.commandBufferCount != 0 || recorded.pNext)
      return VK_ERROR_INITIALIZATION_FAILED;
    recorded.commandBufferCount = 1;
    recorded.pCommandBuffers = &command_;
    return submit(queue, 1, &recorded, VK_NULL_HANDLE);
  }

  void ResetAfterIdle() {
    if (pool_) destroy_(device_, pool_, nullptr);
    pool_ = VK_NULL_HANDLE;
    command_ = VK_NULL_HANDLE;
    device_ = VK_NULL_HANDLE;
    destroy_ = nullptr;
  }

  bool Active() const { return command_ != VK_NULL_HANDLE; }

 private:
  VkDevice device_ = VK_NULL_HANDLE;
  VkCommandPool pool_ = VK_NULL_HANDLE;
  VkCommandBuffer command_ = VK_NULL_HANDLE;
  PFN_vkDestroyCommandPool destroy_ = nullptr;
};

}  // namespace mocktail::graphics::detail
