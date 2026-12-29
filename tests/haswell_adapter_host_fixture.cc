// Synthetic Vulkan host for adapter integration tests; no system driver is used.
#include <vulkan/vulkan.h>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <thread>
#include <unordered_map>
#include <unordered_set>

namespace {
template <typename T> T Handle(std::uintptr_t n) { return reinterpret_cast<T>(n); }
unsigned next_handle = 100;
std::atomic<unsigned> destroyed_swapchains{0}, destroyed_semaphores{0};
std::atomic<unsigned> off_caller_destroys{0};
std::thread::id caller_thread;
unsigned present_calls = 0;
unsigned submit_calls = 0, acquire_calls = 0, sparse_calls = 0, idle_calls = 0;
uint32_t advertised_queue_count = 1;
bool supports_robust_buffers = true;
unsigned requested_robust_buffers = 0;
unsigned barrier2_calls = 0, barrier2_transfer_writes = 0, barrier2_extensions = 0;
unsigned atlas_preludes = 0;
VkResult next_submit_result = VK_SUCCESS;
unsigned create_calls = 0, compute_pipelines = 0, timeline_semaphores = 0;
bool fifo_only = false, fail_create = false;
VkPresentModeKHR last_mode = VK_PRESENT_MODE_MAX_ENUM_KHR;
VkFormat last_format = VK_FORMAT_UNDEFINED;
uint32_t last_image_width = 0;
VkFence completed_fence = VK_NULL_HANDLE;
std::unordered_map<VkDeviceMemory, void*> allocations;
std::unordered_set<VkSemaphore> timelines;
unsigned submitted_timeline_waits = 0, recorded_copies = 0, requested_timeline = 0;
}
extern "C" {
void haswell_fixture_configure(int only_fifo, int fail) { fifo_only = only_fifo; fail_create = fail; caller_thread = std::this_thread::get_id(); }
unsigned haswell_fixture_counter(unsigned which) {
  switch (which) {
    case 0: return create_calls;
    case 1: return static_cast<unsigned>(last_mode);
    case 2: return destroyed_swapchains;
    case 3: return destroyed_semaphores;
    case 4: return present_calls;
    case 5: return static_cast<unsigned>(last_format);
    case 6: return compute_pipelines;
    case 7: return timeline_semaphores;
    case 8: return submitted_timeline_waits;
    case 9: return recorded_copies;
    case 10: return requested_timeline;
    case 11: return off_caller_destroys;
    case 12: return submit_calls;
    case 13: return acquire_calls;
    case 14: return sparse_calls;
    case 15: return idle_calls;
    case 16: return barrier2_calls;
    case 17: return barrier2_transfer_writes;
    case 18: return barrier2_extensions;
    case 19: return atlas_preludes;
    case 20: return last_image_width;
    case 21: return requested_robust_buffers;
    default: return ~0u;
  }
}
void haswell_fixture_complete(VkFence fence) { completed_fence = fence; }
void haswell_fixture_queue_count(uint32_t count) { advertised_queue_count = count; }
void haswell_fixture_robust_support(int supported) { supports_robust_buffers = supported; }
void haswell_fixture_next_submit_result(int result) { next_submit_result = static_cast<VkResult>(result); }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateInstance(const VkInstanceCreateInfo*, const VkAllocationCallbacks*, VkInstance* out) { *out = Handle<VkInstance>(1); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceVersion(uint32_t* out) { *out = VK_API_VERSION_1_0; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyInstance(VkInstance, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkEnumeratePhysicalDevices(VkInstance, uint32_t* count, VkPhysicalDevice* out) { if (out && *count) *out = Handle<VkPhysicalDevice>(2); *count = 1; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceProperties(VkPhysicalDevice, VkPhysicalDeviceProperties* out) { *out = {}; out->apiVersion = VK_API_VERSION_1_0; out->vendorID = 0x8086; out->deviceID = 0x0402; out->deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU; std::strcpy(out->deviceName, "Synthetic Haswell"); }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(VkPhysicalDevice, VkPhysicalDeviceFeatures* out) { *out = {}; out->robustBufferAccess = supports_robust_buffers; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceMemoryProperties(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties* out) { *out = {}; out->memoryTypeCount = 1; out->memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT; out->memoryHeapCount = 1; out->memoryHeaps[0].size = 1u << 28; out->memoryHeaps[0].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT; }
VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceQueueFamilyProperties(VkPhysicalDevice, uint32_t* count, VkQueueFamilyProperties* out) { if (out && *count) { *out = {}; out->queueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT; out->queueCount = advertised_queue_count; } *count = 1; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(VkPhysicalDevice, const VkDeviceCreateInfo* info, const VkAllocationCallbacks*, VkDevice* out) { requested_robust_buffers = info->pEnabledFeatures ? info->pEnabledFeatures->robustBufferAccess : 0; for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext); next; next = next->pNext) { if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) requested_timeline = reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(next)->timelineSemaphore; if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2) requested_robust_buffers = reinterpret_cast<const VkPhysicalDeviceFeatures2*>(next)->features.robustBufferAccess; } *out = Handle<VkDevice>(3); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyDevice(VkDevice, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice, uint32_t, uint32_t, VkQueue* out) { *out = Handle<VkQueue>(4); }
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue) { ++idle_calls; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR* out) { *out = {}; out->minImageCount = 2; out->maxImageCount = 4; out->currentExtent = {64, 64}; out->supportedUsageFlags = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(VkPhysicalDevice, VkSurfaceKHR, uint32_t* count, VkPresentModeKHR* out) { const uint32_t size = fifo_only ? 1 : 2; if (out) { const uint32_t capacity = *count; if (capacity) out[0] = VK_PRESENT_MODE_FIFO_KHR; if (capacity > 1 && !fifo_only) out[1] = VK_PRESENT_MODE_MAILBOX_KHR; *count = std::min(capacity, size); return capacity < size ? VK_INCOMPLETE : VK_SUCCESS; } *count = size; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(VkDevice, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks*, VkSwapchainKHR* out) { ++create_calls; last_mode = info->presentMode; if (fail_create) return VK_ERROR_INITIALIZATION_FAILED; *out = Handle<VkSwapchainKHR>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySwapchainKHR(VkDevice, VkSwapchainKHR, const VkAllocationCallbacks*) {
  if (std::this_thread::get_id() != caller_thread) ++off_caller_destroys;
  ++destroyed_swapchains;
}
VKAPI_ATTR VkResult VKAPI_CALL vkGetSwapchainImagesKHR(VkDevice, VkSwapchainKHR chain, uint32_t* count, VkImage* out) { if (out && *count) *out = Handle<VkImage>(reinterpret_cast<std::uintptr_t>(chain) + 1000); *count = 1; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t* out) { ++acquire_calls; *out = 0; return VK_SUBOPTIMAL_KHR; }
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImage2KHR(VkDevice, const VkAcquireNextImageInfoKHR*, uint32_t* out) { ++acquire_calls; *out = 0; return VK_SUBOPTIMAL_KHR; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSemaphore(VkDevice, const VkSemaphoreCreateInfo* info, const VkAllocationCallbacks*, VkSemaphore* out) { *out = Handle<VkSemaphore>(++next_handle); if (info->pNext) { ++timeline_semaphores; timelines.insert(*out); } return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkSignalSemaphore(VkDevice, const VkSemaphoreSignalInfo*) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(VkDevice, VkSemaphore, const VkAllocationCallbacks*) { ++destroyed_semaphores; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(VkQueue, uint32_t count, const VkSubmitInfo* submits, VkFence) { ++submit_calls; for (uint32_t i = 0; i < count; ++i) for (uint32_t j = 0; j < submits[i].waitSemaphoreCount; ++j) if (timelines.count(submits[i].pWaitSemaphores[j])) ++submitted_timeline_waits; const auto result = next_submit_result; next_submit_result = VK_SUCCESS; return result; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(VkQueue, uint32_t, const VkSubmitInfo2*, VkFence) { ++submit_calls; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueueBindSparse(VkQueue, uint32_t, const VkBindSparseInfo*, VkFence) { ++sparse_calls; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue, const VkPresentInfoKHR*) { ++present_calls; return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice, VkFence fence) { return fence == completed_fence ? VK_SUCCESS : VK_NOT_READY; }
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice, uint32_t count, const VkFence* fences, VkBool32 all, uint64_t) { bool any = false; for (uint32_t i = 0; i < count; ++i) { bool ready = fences[i] == completed_fence; if (all && !ready) return VK_TIMEOUT; any |= ready; } return any ? VK_SUCCESS : VK_TIMEOUT; }
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice, uint32_t, const VkFence*) { completed_fence = VK_NULL_HANDLE; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyFence(VkDevice, VkFence, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(VkDevice, const VkImageCreateInfo* info, const VkAllocationCallbacks*, VkImage* out) { last_format = info->format; last_image_width = info->extent.width; *out = Handle<VkImage>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice, VkImage, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(VkDevice, const VkBufferCreateInfo*, const VkAllocationCallbacks*, VkBuffer* out) { *out = Handle<VkBuffer>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(VkDevice, VkBuffer, const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice, const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*, VkDeviceMemory* out) { *out = Handle<VkDeviceMemory>(++next_handle); allocations[*out] = std::calloc(1, info->allocationSize); return allocations[*out] ? VK_SUCCESS : VK_ERROR_OUT_OF_HOST_MEMORY; }
VKAPI_ATTR void VKAPI_CALL vkFreeMemory(VkDevice, VkDeviceMemory memory, const VkAllocationCallbacks*) { std::free(allocations[memory]); allocations.erase(memory); }
VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkGetBufferMemoryRequirements(VkDevice, VkBuffer, VkMemoryRequirements* out) { *out = {}; out->size = 4096; out->alignment = 16; out->memoryTypeBits = 1; }
VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice, VkDeviceMemory memory, VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) { *out = static_cast<char*>(allocations[memory]) + offset; return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(VkDevice, const VkCommandPoolCreateInfo*, const VkAllocationCallbacks*, VkCommandPool* out) { *out = Handle<VkCommandPool>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(VkDevice, VkCommandPool, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(VkDevice, VkCommandPool, uint32_t, const VkCommandBuffer*) {}
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(VkDevice, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* out) { for (uint32_t i = 0; i < info->commandBufferCount; ++i) out[i] = Handle<VkCommandBuffer>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(VkCommandBuffer, const VkCommandBufferBeginInfo*) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkEndCommandBuffer(VkCommandBuffer) { return VK_SUCCESS; }
VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(VkCommandBuffer, VkBuffer, VkImage, VkImageLayout, uint32_t, const VkBufferImageCopy*) { ++recorded_copies; }
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(VkCommandBuffer, VkPipelineStageFlags, VkPipelineStageFlags, VkDependencyFlags, uint32_t, const VkMemoryBarrier*, uint32_t, const VkBufferMemoryBarrier*, uint32_t count, const VkImageMemoryBarrier* barriers) {
  for (uint32_t i = 0; i < count; ++i)
    if (barriers[i].oldLayout == VK_IMAGE_LAYOUT_UNDEFINED &&
        barriers[i].newLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)
      ++atlas_preludes;
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer, const VkDependencyInfo* info) {
  ++barrier2_calls;
  if (info->pNext) ++barrier2_extensions;
  for (uint32_t i = 0; i < info->imageMemoryBarrierCount; ++i)
    if (info->pImageMemoryBarriers[i].dstAccessMask & VK_ACCESS_2_TRANSFER_WRITE_BIT)
      ++barrier2_transfer_writes;
}
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFence(VkDevice, const VkFenceCreateInfo*, const VkAllocationCallbacks*, VkFence* out) { *out = Handle<VkFence>(++next_handle); return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL vkCreateComputePipelines(VkDevice, VkPipelineCache, uint32_t, const VkComputePipelineCreateInfo*, const VkAllocationCallbacks*, VkPipeline*) { ++compute_pipelines; return VK_ERROR_FEATURE_NOT_PRESENT; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance, const char* name) {
#define PROC(fn) if (std::strcmp(name, #fn) == 0) return reinterpret_cast<PFN_vkVoidFunction>(fn)
  PROC(vkCreateInstance); PROC(vkEnumerateInstanceVersion); PROC(vkDestroyInstance); PROC(vkEnumeratePhysicalDevices); PROC(vkGetPhysicalDeviceProperties); PROC(vkGetPhysicalDeviceFeatures); PROC(vkGetPhysicalDeviceMemoryProperties); PROC(vkGetPhysicalDeviceQueueFamilyProperties); PROC(vkCreateDevice); PROC(vkGetDeviceProcAddr); PROC(vkGetInstanceProcAddr); PROC(vkGetPhysicalDeviceSurfaceCapabilitiesKHR); PROC(vkGetPhysicalDeviceSurfacePresentModesKHR);
#undef PROC
  return vkGetDeviceProcAddr(VK_NULL_HANDLE, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice, const char* name) {
#define PROC(fn) if (std::strcmp(name, #fn) == 0) return reinterpret_cast<PFN_vkVoidFunction>(fn)
  if (std::strcmp(name, "vkQueueSubmit2KHR") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(vkQueueSubmit2);
  PROC(vkCreateBuffer); PROC(vkDestroyBuffer); PROC(vkAllocateMemory); PROC(vkFreeMemory); PROC(vkBindBufferMemory); PROC(vkGetBufferMemoryRequirements); PROC(vkMapMemory); PROC(vkUnmapMemory); PROC(vkCreateCommandPool); PROC(vkDestroyCommandPool); PROC(vkFreeCommandBuffers); PROC(vkAllocateCommandBuffers); PROC(vkBeginCommandBuffer); PROC(vkEndCommandBuffer); PROC(vkCmdCopyBufferToImage); PROC(vkCmdPipelineBarrier); PROC(vkCmdPipelineBarrier2); PROC(vkCreateFence); PROC(vkSignalSemaphore);
  PROC(vkDestroyDevice); PROC(vkGetDeviceQueue); PROC(vkDeviceWaitIdle); PROC(vkQueueWaitIdle); PROC(vkCreateSwapchainKHR); PROC(vkDestroySwapchainKHR); PROC(vkGetSwapchainImagesKHR); PROC(vkAcquireNextImageKHR); PROC(vkAcquireNextImage2KHR); PROC(vkCreateSemaphore); PROC(vkDestroySemaphore); PROC(vkQueueSubmit); PROC(vkQueueSubmit2); PROC(vkQueueBindSparse); PROC(vkQueuePresentKHR); PROC(vkGetFenceStatus); PROC(vkWaitForFences); PROC(vkResetFences); PROC(vkDestroyFence); PROC(vkCreateImage); PROC(vkDestroyImage); PROC(vkCreateComputePipelines);
#undef PROC
  return nullptr;
}
}  // extern "C"
