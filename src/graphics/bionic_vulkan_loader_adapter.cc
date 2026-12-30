// Modified by vii from komaruworld/mocktail. See README "About this fork".
// Android Vulkan loader ABI -> host Vulkan loader + SDL3 WSI.

#include <dlfcn.h>
#include <pthread.h>
#include <time.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <iterator>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "etc2-submit.h"
#include "vulkan_extent_guard.h"
#include "native_atlas_layout.h"
#include "storage_image_write_features.h"
#include "haswell_robust_buffers.h"
#include "mocktail/graphics/roblox_storage_image_qualifier.h"
#include "present-profile.h"
#include "developer-telemetry.h"
#include "mocktail/graphics/android_vulkan_wsi_adapter.h"
#include "mocktail/graphics/chrome_trace_writer.h"
#include "mocktail/graphics/frame_pacer.h"
#include "mocktail/graphics/deferred_teardown.h"
#include "mocktail/graphics/swapchain_retirement.h"
#include "mocktail/graphics/vulkan_object_reuse.h"
#include "mocktail/graphics/haswell_pci.h"
#include "haswell_device_loss_budget.h"
#include "mocktail/graphics/texture_wave32.h"
#include "mocktail/graphics/vulkan_driver_pin.h"
#include "mocktail/graphics/present_mode_policy.h"
#include "mocktail/graphics/sdl_vulkan_wsi.h"
#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "mocktail/graphics/vulkan_text_overlay_compositor.h"

extern "C" {
VKAPI_ATTR VkResult VKAPI_CALL
mocktail_vulkan_idle_synchronized(PFN_vkDeviceWaitIdle raw, VkDevice device);
VKAPI_ATTR VkResult VKAPI_CALL mocktail_vulkan_submit_synchronized(
    PFN_vkQueueSubmit raw, VkDevice device, VkQueue queue, uint32_t count,
    const VkSubmitInfo *submits, VkFence fence);

VKAPI_ATTR VkResult VKAPI_CALL
vkCreateInstance(const VkInstanceCreateInfo *create_info,
                 const VkAllocationCallbacks *allocator, VkInstance *instance);
VKAPI_ATTR void VKAPI_CALL
vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateAndroidSurfaceKHR(
    VkInstance instance, const void* create_info,
    const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface);
VKAPI_ATTR void VKAPI_CALL
vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                    const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(
    const char* layer_name, std::uint32_t* property_count,
    VkExtensionProperties* properties);
VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(
    std::uint32_t* property_count, VkLayerProperties* properties);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char* name);
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device,
                                                             const char* name);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(
    VkPhysicalDevice physical_device, const VkDeviceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkDevice* device);
VKAPI_ATTR void VKAPI_CALL
vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator);
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice device,
                                            std::uint32_t queue_family_index,
                                            std::uint32_t queue_index,
                                            VkQueue* queue);
VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue2(
    VkDevice device, const VkDeviceQueueInfo2* queue_info, VkQueue* queue);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR* create_info,
    const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain);
VKAPI_ATTR void VKAPI_CALL
vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                      const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(
    VkDevice device, VkSwapchainKHR swapchain, std::uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, std::uint32_t* image_index);
VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImage2KHR(
    VkDevice device, const VkAcquireNextImageInfoKHR *acquire_info,
    std::uint32_t *image_index);
VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(VkDevice device,
                                               std::uint32_t fence_count,
                                               const VkFence *fences,
                                               VkBool32 wait_all,
                                               std::uint64_t timeout);
VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(VkDevice device,
                                             std::uint32_t fence_count,
                                             const VkFence *fences);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(
    VkDevice device, const VkCommandPoolCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkCommandPool *pool);
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(
    VkCommandBuffer command, VkPipelineStageFlags src, VkPipelineStageFlags dst,
    VkDependencyFlags flags, uint32_t memory_count,
    const VkMemoryBarrier *memory, uint32_t buffer_count,
    const VkBufferMemoryBarrier *buffers, uint32_t image_count,
    const VkImageMemoryBarrier *images);
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer command,
                                                 const VkDependencyInfo *info);
VKAPI_ATTR void VKAPI_CALL
vkCmdPipelineBarrier2KHR(VkCommandBuffer command, const VkDependencyInfo *info);
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(
    VkDevice device, VkCommandPool command_pool,
    VkCommandPoolResetFlags flags);
VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(
    VkDevice device, VkQueryPool query_pool, std::uint32_t first_query,
    std::uint32_t query_count, std::size_t data_size, void* data,
    VkDeviceSize stride, VkQueryResultFlags flags);
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(
    VkDevice device, const VkCommandBufferAllocateInfo* allocate_info,
    VkCommandBuffer* command_buffers);
VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(
    VkDevice device, VkCommandPool command_pool,
    std::uint32_t command_buffer_count,
    const VkCommandBuffer* command_buffers);
VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(
    VkDevice device, VkCommandPool command_pool,
    const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(
    VkCommandBuffer command_buffer,
    const VkCommandBufferBeginInfo* begin_info);
VKAPI_ATTR VkResult VKAPI_CALL
vkEndCommandBuffer(VkCommandBuffer command_buffer);
VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(
    VkCommandBuffer command_buffer, VkCommandBufferResetFlags flags);
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(
    VkDevice device, const VkSemaphoreWaitInfo* wait_info,
    std::uint64_t timeout);
VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphoresKHR(
    VkDevice device, const VkSemaphoreWaitInfo* wait_info,
    std::uint64_t timeout);
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo* submits,
    VkFence fence);
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo2* submits,
    VkFence fence);
VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2KHR(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo2* submits,
    VkFence fence);
VKAPI_ATTR VkResult VKAPI_CALL vkQueueBindSparse(
    VkQueue queue, std::uint32_t bind_info_count,
    const VkBindSparseInfo* bind_info, VkFence fence);
VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue);
VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice device);
VKAPI_ATTR VkResult VKAPI_CALL
vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info);
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physical_device, VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR* capabilities);
VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physical_device, VkSurfaceKHR surface,
    std::uint32_t* present_mode_count, VkPresentModeKHR* present_modes);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(
    VkDevice device, const VkImageCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkImage* image);
VKAPI_ATTR void VKAPI_CALL vkDestroyImage(VkDevice device, VkImage image,
                                          const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(
    VkDevice device, const VkImageViewCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkImageView* view);
VKAPI_ATTR void VKAPI_CALL
vkDestroyImageView(VkDevice device, VkImageView image_view,
                   const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(
    VkDevice device, const VkFramebufferCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkFramebuffer* framebuffer);
VKAPI_ATTR void VKAPI_CALL
vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
                     const VkAllocationCallbacks* allocator);
VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(
    VkDevice device, const VkRenderPassCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkRenderPass* render_pass);
VKAPI_ATTR void VKAPI_CALL
vkDestroyRenderPass(VkDevice device, VkRenderPass render_pass,
                    const VkAllocationCallbacks* allocator);
VKAPI_ATTR void VKAPI_CALL
vkCmdBeginRenderPass(VkCommandBuffer command_buffer,
                     const VkRenderPassBeginInfo* begin_info,
                     VkSubpassContents contents);
}

namespace {

using BackendWindowFn = void* (*)();
using UsesDirectVulkanFn = bool (*)();
using NotePresentFn = void (*)();
using mocktail::profile::Area;
using mocktail::profile::Scope;
using NoteHostPresentBeginFn = void (*)();
using NoteHostPresentEndFn = void (*)(std::int32_t);
using NoteVrPresentBeginFn = void (*)();
using VrXrCreateInstanceFn = bool (*)(const VkInstanceCreateInfo*,
                                      const VkAllocationCallbacks*,
                                      VkInstance*, VkResult*);
using VrXrCreateDeviceFn = bool (*)(VkPhysicalDevice,
                                    const VkDeviceCreateInfo*,
                                    const VkAllocationCallbacks*, VkDevice*,
                                    VkResult*);
using VrXrNoteDeviceDestroyedFn = void (*)(VkDevice);
using VrXrNoteQueueFn = void (*)(VkDevice, VkQueue, std::uint32_t,
                                 std::uint32_t);
using VrXrRecordImageFn = void (*)(VkDevice, VkImage,
                                   const VkImageCreateInfo*);
using VrXrRecordImageViewFn = void (*)(VkImageView, VkImage);
using VrXrRecordFramebufferFn = void (*)(VkFramebuffer,
                                         const VkFramebufferCreateInfo*);
using VrXrRecordRenderPassFn = void (*)(VkRenderPass,
                                        const VkRenderPassCreateInfo*);
using VrXrNoteDestroyImageFn = void (*)(VkImage);
using VrXrNoteDestroyImageViewFn = void (*)(VkImageView);
using VrXrNoteDestroyFramebufferFn = void (*)(VkFramebuffer);
using VrXrNoteRenderPassBeginFn = void (*)(VkCommandBuffer,
                                           const VkRenderPassBeginInfo*);
using VrXrNotePresentFn = void (*)(VkQueue, VkDevice);
using NoteVulkanCallBeginFn = std::uint64_t (*)(const char*);
using NoteVulkanCallEndFn = void (*)(std::uint64_t, std::int32_t);
using NoteSurfaceOutOfDateFn = void (*)();
using WindowDimensionFn = int (*)();

struct AdapterState {
  struct DeviceDispatch {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical_device = VK_NULL_HANDLE;
    PFN_vkQueuePresentKHR queue_present = nullptr;
    PFN_vkQueueSubmit queue_submit = nullptr;
    PFN_vkQueueSubmit2 queue_submit2 = nullptr;
    PFN_vkQueueSubmit2KHR queue_submit2_khr = nullptr;
    PFN_vkQueueBindSparse queue_bind_sparse = nullptr;
    PFN_vkQueueWaitIdle queue_wait_idle = nullptr;
    PFN_vkAcquireNextImageKHR acquire_next_image = nullptr;
    PFN_vkAcquireNextImage2KHR acquire_next_image2 = nullptr;
    PFN_vkWaitForFences wait_for_fences = nullptr;
    PFN_vkWaitSemaphores wait_semaphores = nullptr;
    PFN_vkWaitSemaphoresKHR wait_semaphores_khr = nullptr;
    PFN_vkDeviceWaitIdle device_wait_idle = nullptr;
    PFN_vkResetFences reset_fences = nullptr;
    PFN_vkResetCommandPool reset_command_pool = nullptr;
    PFN_vkGetQueryPoolResults get_query_pool_results = nullptr;
    PFN_vkAllocateCommandBuffers allocate_command_buffers = nullptr;
    PFN_vkFreeCommandBuffers free_command_buffers = nullptr;
    PFN_vkDestroyCommandPool destroy_command_pool = nullptr;
    PFN_vkBeginCommandBuffer begin_command_buffer = nullptr;
    PFN_vkEndCommandBuffer end_command_buffer = nullptr;
    PFN_vkResetCommandBuffer reset_command_buffer = nullptr;
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkDestroyImage destroy_image = nullptr;
    PFN_vkCreateImageView create_image_view = nullptr;
    PFN_vkDestroyImageView destroy_image_view = nullptr;
    PFN_vkCreateFramebuffer create_framebuffer = nullptr;
    PFN_vkDestroyFramebuffer destroy_framebuffer = nullptr;
    PFN_vkCreateRenderPass create_render_pass = nullptr;
    PFN_vkDestroyRenderPass destroy_render_pass = nullptr;
    PFN_vkCmdBeginRenderPass cmd_begin_render_pass = nullptr;
    PFN_vkCmdBindVertexBuffers cmd_bind_vertex_buffers = nullptr;
    PFN_vkCmdBindVertexBuffers2 cmd_bind_vertex_buffers2 = nullptr;
    PFN_vkCmdBindVertexBuffers2EXT cmd_bind_vertex_buffers2_ext = nullptr;
    PFN_vkCmdBindIndexBuffer cmd_bind_index_buffer = nullptr;
    PFN_vkCmdBindIndexBuffer2 cmd_bind_index_buffer2 = nullptr;
    PFN_vkCmdBindIndexBuffer2KHR cmd_bind_index_buffer2_khr = nullptr;
  };

  struct QueueBinding {
    VkQueue queue = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
  };

  struct CommandBufferBinding {
    VkDevice device = VK_NULL_HANDLE;
    VkCommandPool command_pool = VK_NULL_HANDLE;
  };

  std::mutex mutex;
  mocktail::graphics::SdlVulkanWsi host_wsi;
  PFN_vkGetInstanceProcAddr host_get_instance_proc_addr = nullptr;
  std::atomic<PFN_vkGetDeviceProcAddr> host_get_device_proc_addr{nullptr};
  std::vector<DeviceDispatch> device_dispatches;
  std::vector<QueueBinding> queue_bindings;
  // Looked up on every command-buffer call that misses the thread cache.
  std::unordered_map<VkCommandBuffer, CommandBufferBinding>
      command_buffer_bindings;
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR host_surface_capabilities =
      nullptr;
  PFN_vkGetPhysicalDeviceSurfacePresentModesKHR host_surface_present_modes =
      nullptr;
  VkInstance latest_instance = VK_NULL_HANDLE;
  std::uint32_t latest_instance_api = VK_API_VERSION_1_0;
  std::string latest_instance_key;
  size_t active_instance_count = 0;
  // The game destroys and recreates its device on every rejoin, and the
  // NVIDIA driver can take 12 s to destroy one that ran a game. Like the Mac
  // build's one shared device, the host objects are kept and handed back to
  // the next identical create instead.
  mocktail::graphics::KeptVulkanObject<VkInstance> kept_instance;
  mocktail::graphics::KeptVulkanObject<VkDevice> kept_device;
  PFN_vkDestroyDevice kept_device_destroy = nullptr;
  // The instance the kept device was made from. It is never destroyed while
  // that device lives, so a stale kept device can still be destroyed later.
  VkInstance kept_device_instance = VK_NULL_HANDLE;
  // The allocator the kept device was created with, which its destroy needs.
  bool kept_device_has_allocator = false;
  VkAllocationCallbacks kept_device_allocator{};
  struct DeviceRecord {
    VkDevice device = VK_NULL_HANDLE;
    std::string key;
    bool desktop_haswell = false;
    bool storage_image_write_repair = false;
    bool loss_guard = false;
    bool lost = false;
    VkInstance instance = VK_NULL_HANDLE;
    bool has_allocator = false;
    VkAllocationCallbacks allocator{};
  };
  std::vector<DeviceRecord> device_records;
  mocktail::graphics::detail::HaswellDeviceLossBudget loss_budget;
  // Re-entrant creates by in-process libraries; never adopted into the
  // app-facing state above. An instance's physical devices tell the library's
  // device creates apart.
  std::unordered_map<VkInstance, std::vector<VkPhysicalDevice>>
      nested_instances;
  std::unordered_set<VkDevice> nested_devices;
  mocktail::graphics::VulkanTextOverlayCompositor text_overlay;
  mocktail::graphics::VulkanEtc2Emulation etc2;
  mocktail::graphics::detail::NativeAtlasLayouts native_layouts;
  std::atomic<NotePresentFn> note_present{nullptr};
  std::atomic<NoteHostPresentBeginFn> note_host_present_begin{nullptr};
  std::atomic<NoteHostPresentEndFn> note_host_present_end{nullptr};
  std::atomic<NoteVrPresentBeginFn> note_vr_present_begin{nullptr};
  std::atomic<VrXrCreateInstanceFn> vr_create_instance{nullptr};
  std::atomic<VrXrCreateDeviceFn> vr_create_device{nullptr};
  std::atomic<VrXrNoteDeviceDestroyedFn> vr_note_device_destroyed{nullptr};
  std::atomic<VrXrNoteQueueFn> vr_note_queue{nullptr};
  std::atomic<VrXrRecordImageFn> vr_record_image{nullptr};
  std::atomic<VrXrRecordImageViewFn> vr_record_image_view{nullptr};
  std::atomic<VrXrRecordFramebufferFn> vr_record_framebuffer{nullptr};
  std::atomic<VrXrRecordRenderPassFn> vr_record_render_pass{nullptr};
  std::atomic<VrXrNoteDestroyImageFn> vr_note_destroy_image{nullptr};
  std::atomic<VrXrNoteDestroyImageViewFn> vr_note_destroy_image_view{nullptr};
  std::atomic<VrXrNoteDestroyFramebufferFn>
      vr_note_destroy_framebuffer{nullptr};
  std::atomic<VrXrNoteRenderPassBeginFn> vr_note_render_pass_begin{nullptr};
  std::atomic<VrXrNotePresentFn> vr_note_present{nullptr};
  std::atomic<NoteVulkanCallBeginFn> note_vulkan_call_begin{nullptr};
  std::atomic<NoteVulkanCallEndFn> note_vulkan_call_end{nullptr};
  std::atomic<NoteSurfaceOutOfDateFn> note_surface_out_of_date{nullptr};
  bool extent_translation_logged = false;
  bool present_policy_logged = false;
  bool initialized = false;
};

static std::atomic<bool> g_vulkan_call_observation_active{false};

AdapterState& State() {
  static AdapterState state;
  return state;
}

mocktail::graphics::DeferredTeardown& Teardown() {
  static mocktail::graphics::DeferredTeardown teardown;
  return teardown;
}

mocktail::graphics::SwapchainRetirement& Retirement() {
  static mocktail::graphics::SwapchainRetirement retirement;
  return retirement;
}

mocktail::graphics::SharedWindowSurface& WindowSurface() {
  static mocktail::graphics::SharedWindowSurface surface;
  return surface;
}

void NoteSwapchainResult(VkResult result, const char* call) {
  if (result != VK_ERROR_OUT_OF_DATE_KHR &&
      result != VK_ERROR_SURFACE_LOST_KHR) {
    return;
  }
  if (result == VK_ERROR_SURFACE_LOST_KHR) {
    static std::atomic<unsigned long long> lost_count{0};
    const unsigned long long count =
        lost_count.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((count & (count - 1)) == 0) {
      std::fprintf(stderr,
                   "  [vulkan] %s lost the window surface "
                   "(VK_ERROR_SURFACE_LOST_KHR, count=%llu); recreating it\n",
                   call, count);
    }
  }
  const NoteSurfaceOutOfDateFn note_surface_out_of_date =
      State().note_surface_out_of_date.load(std::memory_order_acquire);
  if (note_surface_out_of_date != nullptr) {
    note_surface_out_of_date();
  }
}

void* HoldLibraryOf(const void* function) {
  Dl_info info{};
  if (function == nullptr || dladdr(function, &info) == 0 ||
      info.dli_fname == nullptr) {
    return nullptr;
  }
  return dlopen(info.dli_fname, RTLD_NOW | RTLD_NOLOAD);
}

void ReleaseLibrary(void* handle) {
  if (handle != nullptr) {
    dlclose(handle);
  }
}

template <typename Function>
Function ResolveProcessFunction(const char* name) {
  return reinterpret_cast<Function>(dlsym(RTLD_DEFAULT, name));
}

// After the window closes the process is about to exit: a real destroy then
// only delays it (13 s for an OpenXR-created device on NVIDIA), so host
// objects are left to the exit, as kept ones already are.
bool AppExiting() {
  static const auto exiting =
      ResolveProcessFunction<bool (*)()>("nightcap_window_app_exiting");
  return exiting != nullptr && exiting();
}

// The guest synchronizes its own queue use. An armed OpenXR backend adds
// another user of the same queue (eye copies, and the runtime inside
// xrEndFrame), so only then must every queue call be serialized: queue calls
// share a per-device gate and a per-queue mutex, and device idle takes the
// gate exclusively. Without VR (or in a build without it) nothing is locked.
// Latched once the VR backend reports it armed; never cleared, since the
// runtime may use the queue until the process ends. The backend lives in the
// executable and arms before this library is loaded, so it is asked here.
std::atomic<bool> g_queue_sharing{false};

bool QueueSharingActive() {
  if (g_queue_sharing.load(std::memory_order_acquire))
    return true;
  static const auto requested = ResolveProcessFunction<bool (*)()>(
      "mocktail_vr_xr_queue_sharing_requested");
  if (requested == nullptr || !requested())
    return false;
  g_queue_sharing.store(true, std::memory_order_release);
  return true;
}

std::shared_ptr<std::shared_mutex> DeviceIdleGate(VkDevice device) {
  static std::mutex registry_mutex;
  static std::unordered_map<VkDevice, std::shared_ptr<std::shared_mutex>>
      registry;
  std::lock_guard<std::mutex> lock(registry_mutex);
  auto &gate = registry[device];
  if (!gate)
    gate = std::make_shared<std::shared_mutex>();
  return gate;
}
std::shared_ptr<std::mutex> QueueCallMutex(VkQueue queue) {
  static std::mutex registry_mutex;
  static std::unordered_map<VkQueue, std::shared_ptr<std::mutex>> registry;
  std::lock_guard<std::mutex> lock(registry_mutex);
  auto &mutex = registry[queue];
  if (!mutex)
    mutex = std::make_shared<std::mutex>();
  return mutex;
}

// Held for one queue call while VR shares the queue; a no-op otherwise.
// Release it before fence waits and backend callbacks.
class QueueCallGuard {
public:
  QueueCallGuard(VkDevice device, VkQueue queue) {
    if (!QueueSharingActive())
      return;
    gate_ = DeviceIdleGate(device);
    gate_lock_ = std::shared_lock<std::shared_mutex>(*gate_);
    mutex_ = QueueCallMutex(queue);
    lock_ = std::unique_lock<std::mutex>(*mutex_);
  }

private:
  std::shared_ptr<std::shared_mutex> gate_;
  std::shared_lock<std::shared_mutex> gate_lock_;
  std::shared_ptr<std::mutex> mutex_;
  std::unique_lock<std::mutex> lock_;
};

// Exclusive device idle while VR shares the queue; a no-op otherwise.
class DeviceIdleGuard {
public:
  explicit DeviceIdleGuard(VkDevice device) {
    if (!QueueSharingActive())
      return;
    gate_ = DeviceIdleGate(device);
    lock_ = std::unique_lock<std::shared_mutex>(*gate_);
  }

private:
  std::shared_ptr<std::shared_mutex> gate_;
  std::unique_lock<std::shared_mutex> lock_;
};

void NoteVrSubmitted(VkQueue queue, uint32_t count,
                     const VkSubmitInfo *submits) {
  static const auto note = ResolveProcessFunction<void (*)(
      VkQueue, unsigned, const VkCommandBuffer *)>("mocktail_vr_xr_submitted");
  if (note && submits)
    for (uint32_t i = 0; i < count; ++i)
      note(queue, submits[i].commandBufferCount, submits[i].pCommandBuffers);
}
void NoteVrSubmitted2(VkQueue queue, uint32_t count,
                      const VkSubmitInfo2 *submits) {
  static const auto note = ResolveProcessFunction<void (*)(
      VkQueue, unsigned, const VkCommandBuffer *)>("mocktail_vr_xr_submitted");
  if (note && submits)
    for (uint32_t i = 0; i < count; ++i)
      for (uint32_t j = 0; j < submits[i].commandBufferInfoCount; ++j)
        note(queue, 1, &submits[i].pCommandBufferInfos[j].commandBuffer);
}

bool EnsureInitialized() {
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.initialized) {
    return true;
  }

  const auto register_submit =
      ResolveProcessFunction<void (*)(VkResult(VKAPI_PTR *)(
          PFN_vkQueueSubmit, VkDevice, VkQueue, uint32_t, const VkSubmitInfo *,
          VkFence))>("mocktail_vr_xr_queue_submit_adapter");
  if (register_submit)
    register_submit(mocktail_vulkan_submit_synchronized);
  const auto register_idle = ResolveProcessFunction<void (*)(
      VkResult(VKAPI_PTR *)(PFN_vkDeviceWaitIdle, VkDevice))>(
      "mocktail_vr_xr_device_idle_adapter");
  if (register_idle)
    register_idle(mocktail_vulkan_idle_synchronized);

  const BackendWindowFn backend_window =
      ResolveProcessFunction<BackendWindowFn>("mocktail_window_backend_window");
  const UsesDirectVulkanFn uses_direct_vulkan =
      ResolveProcessFunction<UsesDirectVulkanFn>(
          "mocktail_window_uses_direct_vulkan");
  state.note_present.store(ResolveProcessFunction<NotePresentFn>(
                                "mocktail_window_note_vulkan_present"),
                           std::memory_order_release);
  state.note_host_present_begin.store(
      ResolveProcessFunction<NoteHostPresentBeginFn>(
          "mocktail_window_note_vulkan_host_present_begin"),
      std::memory_order_release);
  state.note_host_present_end.store(
      ResolveProcessFunction<NoteHostPresentEndFn>(
          "mocktail_window_note_vulkan_host_present_end"),
      std::memory_order_release);
  state.note_vr_present_begin.store(
      ResolveProcessFunction<NoteVrPresentBeginFn>(
          "mocktail_vr_note_host_present_begin"),
      std::memory_order_release);
  state.vr_create_instance.store(
      ResolveProcessFunction<VrXrCreateInstanceFn>(
          "mocktail_vr_xr_create_vulkan_instance"),
      std::memory_order_release);
  state.vr_create_device.store(
      ResolveProcessFunction<VrXrCreateDeviceFn>(
          "mocktail_vr_xr_create_vulkan_device"),
      std::memory_order_release);
  state.vr_note_device_destroyed.store(
      ResolveProcessFunction<VrXrNoteDeviceDestroyedFn>(
          "mocktail_vr_xr_note_device_destroyed"),
      std::memory_order_release);
  state.vr_note_queue.store(
      ResolveProcessFunction<VrXrNoteQueueFn>("mocktail_vr_xr_note_queue"),
      std::memory_order_release);
  state.vr_record_image.store(
      ResolveProcessFunction<VrXrRecordImageFn>("mocktail_vr_xr_record_image"),
      std::memory_order_release);
  state.vr_record_image_view.store(
      ResolveProcessFunction<VrXrRecordImageViewFn>(
          "mocktail_vr_xr_record_image_view"),
      std::memory_order_release);
  state.vr_record_framebuffer.store(
      ResolveProcessFunction<VrXrRecordFramebufferFn>(
          "mocktail_vr_xr_record_framebuffer"),
      std::memory_order_release);
  state.vr_record_render_pass.store(
      ResolveProcessFunction<VrXrRecordRenderPassFn>(
          "mocktail_vr_xr_record_render_pass"),
      std::memory_order_release);
  state.vr_note_destroy_image.store(
      ResolveProcessFunction<VrXrNoteDestroyImageFn>(
          "mocktail_vr_xr_note_destroy_image"),
      std::memory_order_release);
  state.vr_note_destroy_image_view.store(
      ResolveProcessFunction<VrXrNoteDestroyImageViewFn>(
          "mocktail_vr_xr_note_destroy_image_view"),
      std::memory_order_release);
  state.vr_note_destroy_framebuffer.store(
      ResolveProcessFunction<VrXrNoteDestroyFramebufferFn>(
          "mocktail_vr_xr_note_destroy_framebuffer"),
      std::memory_order_release);
  state.vr_note_render_pass_begin.store(
      ResolveProcessFunction<VrXrNoteRenderPassBeginFn>(
          "mocktail_vr_xr_note_render_pass_begin"),
      std::memory_order_release);
  state.vr_note_present.store(
      ResolveProcessFunction<VrXrNotePresentFn>("mocktail_vr_xr_note_present"),
      std::memory_order_release);
  const auto call_begin = ResolveProcessFunction<NoteVulkanCallBeginFn>(
      "mocktail_window_note_vulkan_call_begin");
  const auto call_end = ResolveProcessFunction<NoteVulkanCallEndFn>(
      "mocktail_window_note_vulkan_call_end");
  state.note_vulkan_call_begin.store(call_begin, std::memory_order_release);
  state.note_vulkan_call_end.store(call_end, std::memory_order_release);
  g_vulkan_call_observation_active.store(
      call_begin != nullptr && call_end != nullptr, std::memory_order_release);
  state.note_surface_out_of_date.store(
      ResolveProcessFunction<NoteSurfaceOutOfDateFn>(
          "mocktail_window_note_vulkan_surface_out_of_date"),
      std::memory_order_release);
  if (backend_window == nullptr || uses_direct_vulkan == nullptr ||
      !uses_direct_vulkan() || backend_window() == nullptr) {
    std::fprintf(stderr,
                 "  [vulkan] direct SDL Vulkan window is unavailable\n");
    return false;
  }

  const mocktail::Status status =
      state.host_wsi.Initialize(static_cast<SDL_Window*>(backend_window()));
  if (!status.ok()) {
    std::fprintf(stderr, "  [vulkan] SDL WSI initialization failed: %s\n",
                 status.message().c_str());
    return false;
  }
  state.host_get_instance_proc_addr =
      reinterpret_cast<PFN_vkGetInstanceProcAddr>(
          state.host_wsi.GetInstanceProcAddress());
  if (state.host_get_instance_proc_addr == nullptr) {
    state.host_wsi.Shutdown();
    return false;
  }
  state.initialized = true;
  std::fprintf(stderr, "  [vulkan] Android WSI -> SDL3 host adapter ready\n");
  return true;
}

void NoteSuboptimalTranslation() {
  static std::atomic<bool> logged{false};
  if (!logged.exchange(true, std::memory_order_relaxed)) {
    std::fprintf(stderr,
                 "  [vulkan] accepted VK_SUBOPTIMAL_KHR; the acquired image "
                 "remains usable\n");
  }
}

VkResult NormalizeSwapchainResult(VkResult result) {
  if (result == VK_SUBOPTIMAL_KHR) {
    NoteSuboptimalTranslation();
  }
  return mocktail::graphics::NormalizeAndroidSwapchainResult(result);
}

PFN_vkVoidFunction HostInstanceProc(VkInstance instance, const char* name) {
  if (!EnsureInitialized() || name == nullptr) {
    return nullptr;
  }
  return State().host_get_instance_proc_addr(instance, name);
}

PFN_vkVoidFunction HostDeviceProc(VkDevice device, const char* name) {
  if (!EnsureInitialized() || name == nullptr) {
    return nullptr;
  }
  const PFN_vkGetDeviceProcAddr host_get_device_proc_addr =
      State().host_get_device_proc_addr.load(std::memory_order_acquire);
  return host_get_device_proc_addr != nullptr
             ? host_get_device_proc_addr(device, name)
             : nullptr;
}

// Device dispatch tables change only when a device comes or goes. Handle to
// device bindings change far more often (command buffers are freed every
// frame), so they carry their own generation and leave the per-thread
// dispatch copies alone.
static std::atomic<uint64_t> g_device_generation{1};
static std::atomic<uint64_t> g_binding_generation{1};

struct ThreadDeviceDispatchCache {
  uint64_t generation = 0;
  VkDevice device = VK_NULL_HANDLE;
  AdapterState::DeviceDispatch dispatch{};
};
static thread_local ThreadDeviceDispatchCache t_device_cache;

// Direct-mapped, so a thread recording into several command buffers in turn
// does not evict its own entries.
template <typename Handle>
struct ThreadHandleDeviceCache {
  struct Slot {
    uint64_t generation = 0;
    Handle handle = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
  };
  std::array<Slot, 16> slots{};

  Slot& SlotFor(Handle handle) {
    const auto bits = reinterpret_cast<std::uintptr_t>(handle);
    return slots[((bits >> 4) ^ (bits >> 12)) % slots.size()];
  }
};
static thread_local ThreadHandleDeviceCache<VkQueue> t_queue_devices;
static thread_local ThreadHandleDeviceCache<VkCommandBuffer>
    t_command_buffer_devices;

// Re-entrancy guard. In-process libraries resolve Vulkan with dlopen, which
// lands on this adapter: lsfg-vk's frame generator, for example, creates its
// own instance and device inside the app's first vkCreateSwapchainKHR. Such
// creates belong to the library and must not touch the app-facing state.
static thread_local int t_adapter_call_depth = 0;

class AdapterCallScope final {
 public:
  AdapterCallScope() { ++t_adapter_call_depth; }
  ~AdapterCallScope() { --t_adapter_call_depth; }
  AdapterCallScope(const AdapterCallScope&) = delete;
  AdapterCallScope& operator=(const AdapterCallScope&) = delete;
};

bool AdapterCallInProgress() { return t_adapter_call_depth > 0; }

void InvalidateHandleBindingCaches() {
  g_binding_generation.fetch_add(1, std::memory_order_release);
}

void InvalidateFastDispatchCaches() {
  g_device_generation.fetch_add(1, std::memory_order_release);
  InvalidateHandleBindingCaches();
}

static const AdapterState::DeviceDispatch kEmptyDeviceDispatch{};

const AdapterState::DeviceDispatch& HostDispatchForDevice(VkDevice device) {
  const uint64_t gen = g_device_generation.load(std::memory_order_acquire);
  if (__builtin_expect(device != VK_NULL_HANDLE &&
                           t_device_cache.device == device &&
                           t_device_cache.generation == gen,
                       1)) {
    return t_device_cache.dispatch;
  }
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto dispatch = std::find_if(
      state.device_dispatches.begin(), state.device_dispatches.end(),
      [device](const AdapterState::DeviceDispatch& candidate) {
        return candidate.device == device;
      });
  if (dispatch != state.device_dispatches.end()) {
    t_device_cache.generation = gen;
    t_device_cache.device = device;
    t_device_cache.dispatch = *dispatch;
    return t_device_cache.dispatch;
  }
  return kEmptyDeviceDispatch;
}

const AdapterState::DeviceDispatch& HostDispatchForQueue(VkQueue queue) {
  if (queue == VK_NULL_HANDLE) {
    return kEmptyDeviceDispatch;
  }
  const uint64_t gen = g_binding_generation.load(std::memory_order_acquire);
  auto& slot = t_queue_devices.SlotFor(queue);
  if (__builtin_expect(slot.handle == queue && slot.generation == gen, 1)) {
    return HostDispatchForDevice(slot.device);
  }
  VkDevice device = VK_NULL_HANDLE;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto binding =
        std::find_if(state.queue_bindings.begin(), state.queue_bindings.end(),
                     [queue](const AdapterState::QueueBinding& candidate) {
                       return candidate.queue == queue;
                     });
    if (binding == state.queue_bindings.end()) {
      return kEmptyDeviceDispatch;
    }
    device = binding->device;
  }
  slot = {gen, queue, device};
  return HostDispatchForDevice(device);
}

const AdapterState::DeviceDispatch& HostDispatchForCommandBuffer(
    VkCommandBuffer command_buffer) {
  if (command_buffer == VK_NULL_HANDLE) {
    return kEmptyDeviceDispatch;
  }
  const uint64_t gen = g_binding_generation.load(std::memory_order_acquire);
  auto& slot = t_command_buffer_devices.SlotFor(command_buffer);
  if (__builtin_expect(slot.handle == command_buffer && slot.generation == gen,
                       1)) {
    return HostDispatchForDevice(slot.device);
  }
  VkDevice device = VK_NULL_HANDLE;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    const auto binding = state.command_buffer_bindings.find(command_buffer);
    if (binding == state.command_buffer_bindings.end()) {
      return kEmptyDeviceDispatch;
    }
    device = binding->second.device;
  }
  slot = {gen, command_buffer, device};
  return HostDispatchForDevice(device);
}

VkResult VKAPI_CALL LockedHostSubmit(VkQueue queue, uint32_t count,
                                     const VkSubmitInfo *submits,
                                     VkFence fence) {
  return mocktail_vulkan_submit_synchronized(
      HostDispatchForQueue(queue).queue_submit,
      HostDispatchForQueue(queue).device, queue, count, submits, fence);
}
VkResult VKAPI_CALL LockedHostSubmit2(VkQueue queue, uint32_t count,
                                      const VkSubmitInfo2 *submits,
                                      VkFence fence) {
  const auto raw = HostDispatchForQueue(queue).queue_submit2;
  const QueueCallGuard guard(HostDispatchForQueue(queue).device, queue);
  return raw(queue, count, submits, fence);
}
VkResult VKAPI_CALL LockedHostSubmit2KHR(VkQueue queue, uint32_t count,
                                         const VkSubmitInfo2 *submits,
                                         VkFence fence) {
  const auto raw = HostDispatchForQueue(queue).queue_submit2_khr;
  const QueueCallGuard guard(HostDispatchForQueue(queue).device, queue);
  return raw(queue, count, submits, fence);
}
VkResult VKAPI_CALL LockedHostBindSparse(VkQueue queue, uint32_t count,
                                         const VkBindSparseInfo *binds,
                                         VkFence fence) {
  const auto raw = HostDispatchForQueue(queue).queue_bind_sparse;
  const QueueCallGuard guard(HostDispatchForQueue(queue).device, queue);
  return raw(queue, count, binds, fence);
}
VkResult VKAPI_CALL LockedHostQueueWaitIdle(VkQueue queue) {
  const auto raw = HostDispatchForQueue(queue).queue_wait_idle;
  const QueueCallGuard guard(HostDispatchForQueue(queue).device, queue);
  return raw(queue);
}

VkResult VKAPI_CALL LockedHostDeviceWaitIdle(VkDevice device) {
  return mocktail_vulkan_idle_synchronized(
      HostDispatchForDevice(device).device_wait_idle, device);
}

void RegisterHostDeviceDispatch(VkDevice device,
                                VkPhysicalDevice physical_device,
                                PFN_vkGetDeviceProcAddr get_device_proc_addr) {
  if (device == VK_NULL_HANDLE || get_device_proc_addr == nullptr) {
    return;
  }
  AdapterState::DeviceDispatch dispatch;
  dispatch.device = device;
  dispatch.physical_device = physical_device;
  dispatch.queue_present = reinterpret_cast<PFN_vkQueuePresentKHR>(
      get_device_proc_addr(device, "vkQueuePresentKHR"));
  dispatch.queue_submit = reinterpret_cast<PFN_vkQueueSubmit>(
      get_device_proc_addr(device, "vkQueueSubmit"));
  dispatch.queue_submit2 = reinterpret_cast<PFN_vkQueueSubmit2>(
      get_device_proc_addr(device, "vkQueueSubmit2"));
  dispatch.queue_submit2_khr = reinterpret_cast<PFN_vkQueueSubmit2KHR>(
      get_device_proc_addr(device, "vkQueueSubmit2KHR"));
  dispatch.queue_bind_sparse = reinterpret_cast<PFN_vkQueueBindSparse>(
      get_device_proc_addr(device, "vkQueueBindSparse"));
  dispatch.queue_wait_idle = reinterpret_cast<PFN_vkQueueWaitIdle>(
      get_device_proc_addr(device, "vkQueueWaitIdle"));
  dispatch.acquire_next_image = reinterpret_cast<PFN_vkAcquireNextImageKHR>(
      get_device_proc_addr(device, "vkAcquireNextImageKHR"));
  dispatch.acquire_next_image2 = reinterpret_cast<PFN_vkAcquireNextImage2KHR>(
      get_device_proc_addr(device, "vkAcquireNextImage2KHR"));
  dispatch.wait_for_fences = reinterpret_cast<PFN_vkWaitForFences>(
      get_device_proc_addr(device, "vkWaitForFences"));
  dispatch.wait_semaphores = reinterpret_cast<PFN_vkWaitSemaphores>(
      get_device_proc_addr(device, "vkWaitSemaphores"));
  dispatch.wait_semaphores_khr = reinterpret_cast<PFN_vkWaitSemaphoresKHR>(
      get_device_proc_addr(device, "vkWaitSemaphoresKHR"));
  dispatch.device_wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(
      get_device_proc_addr(device, "vkDeviceWaitIdle"));
  dispatch.reset_fences = reinterpret_cast<PFN_vkResetFences>(
      get_device_proc_addr(device, "vkResetFences"));
  dispatch.reset_command_pool = reinterpret_cast<PFN_vkResetCommandPool>(
      get_device_proc_addr(device, "vkResetCommandPool"));
  dispatch.get_query_pool_results =
      reinterpret_cast<PFN_vkGetQueryPoolResults>(
          get_device_proc_addr(device, "vkGetQueryPoolResults"));
  dispatch.allocate_command_buffers =
      reinterpret_cast<PFN_vkAllocateCommandBuffers>(
          get_device_proc_addr(device, "vkAllocateCommandBuffers"));
  dispatch.free_command_buffers = reinterpret_cast<PFN_vkFreeCommandBuffers>(
      get_device_proc_addr(device, "vkFreeCommandBuffers"));
  dispatch.destroy_command_pool = reinterpret_cast<PFN_vkDestroyCommandPool>(
      get_device_proc_addr(device, "vkDestroyCommandPool"));
  dispatch.begin_command_buffer = reinterpret_cast<PFN_vkBeginCommandBuffer>(
      get_device_proc_addr(device, "vkBeginCommandBuffer"));
  dispatch.end_command_buffer = reinterpret_cast<PFN_vkEndCommandBuffer>(
      get_device_proc_addr(device, "vkEndCommandBuffer"));
  dispatch.reset_command_buffer = reinterpret_cast<PFN_vkResetCommandBuffer>(
      get_device_proc_addr(device, "vkResetCommandBuffer"));
  dispatch.create_image = reinterpret_cast<PFN_vkCreateImage>(
      get_device_proc_addr(device, "vkCreateImage"));
  dispatch.destroy_image = reinterpret_cast<PFN_vkDestroyImage>(
      get_device_proc_addr(device, "vkDestroyImage"));
  dispatch.create_image_view = reinterpret_cast<PFN_vkCreateImageView>(
      get_device_proc_addr(device, "vkCreateImageView"));
  dispatch.destroy_image_view = reinterpret_cast<PFN_vkDestroyImageView>(
      get_device_proc_addr(device, "vkDestroyImageView"));
  dispatch.create_framebuffer = reinterpret_cast<PFN_vkCreateFramebuffer>(
      get_device_proc_addr(device, "vkCreateFramebuffer"));
  dispatch.destroy_framebuffer = reinterpret_cast<PFN_vkDestroyFramebuffer>(
      get_device_proc_addr(device, "vkDestroyFramebuffer"));
  dispatch.create_render_pass = reinterpret_cast<PFN_vkCreateRenderPass>(
      get_device_proc_addr(device, "vkCreateRenderPass"));
  dispatch.destroy_render_pass = reinterpret_cast<PFN_vkDestroyRenderPass>(
      get_device_proc_addr(device, "vkDestroyRenderPass"));
  dispatch.cmd_begin_render_pass = reinterpret_cast<PFN_vkCmdBeginRenderPass>(
      get_device_proc_addr(device, "vkCmdBeginRenderPass"));
  dispatch.cmd_bind_vertex_buffers = reinterpret_cast<PFN_vkCmdBindVertexBuffers>(
      get_device_proc_addr(device, "vkCmdBindVertexBuffers"));
  dispatch.cmd_bind_vertex_buffers2 = reinterpret_cast<PFN_vkCmdBindVertexBuffers2>(
      get_device_proc_addr(device, "vkCmdBindVertexBuffers2"));
  dispatch.cmd_bind_vertex_buffers2_ext = reinterpret_cast<PFN_vkCmdBindVertexBuffers2EXT>(
      get_device_proc_addr(device, "vkCmdBindVertexBuffers2EXT"));
  dispatch.cmd_bind_index_buffer = reinterpret_cast<PFN_vkCmdBindIndexBuffer>(
      get_device_proc_addr(device, "vkCmdBindIndexBuffer"));
  dispatch.cmd_bind_index_buffer2 = reinterpret_cast<PFN_vkCmdBindIndexBuffer2>(
      get_device_proc_addr(device, "vkCmdBindIndexBuffer2"));
  dispatch.cmd_bind_index_buffer2_khr = reinterpret_cast<PFN_vkCmdBindIndexBuffer2KHR>(
      get_device_proc_addr(device, "vkCmdBindIndexBuffer2KHR"));

  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto existing = std::find_if(
      state.device_dispatches.begin(), state.device_dispatches.end(),
      [device](const AdapterState::DeviceDispatch& candidate) {
        return candidate.device == device;
      });
  if (existing != state.device_dispatches.end()) {
    *existing = dispatch;
  } else {
    state.device_dispatches.push_back(dispatch);
  }
  InvalidateFastDispatchCaches();
}

void RegisterHostQueueBinding(VkDevice device, VkQueue queue) {
  if (device == VK_NULL_HANDLE || queue == VK_NULL_HANDLE) {
    return;
  }
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto existing =
      std::find_if(state.queue_bindings.begin(), state.queue_bindings.end(),
                   [queue](const AdapterState::QueueBinding& candidate) {
                     return candidate.queue == queue;
                   });
  if (existing == state.queue_bindings.end()) {
    state.queue_bindings.push_back({queue, device});
  } else if (existing->device != device) {
    existing->device = device;
    InvalidateHandleBindingCaches();
  }
}

template <typename Predicate>
void EraseCommandBufferBindingsIf(AdapterState* state, Predicate predicate) {
  for (auto it = state->command_buffer_bindings.begin();
       it != state->command_buffer_bindings.end();) {
    it = predicate(it->second) ? state->command_buffer_bindings.erase(it)
                               : std::next(it);
  }
}

void RegisterHostCommandBuffers(VkDevice device, VkCommandPool command_pool,
                                std::uint32_t command_buffer_count,
                                const VkCommandBuffer* command_buffers) {
  if (device == VK_NULL_HANDLE || command_buffers == nullptr) {
    return;
  }
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  bool rebound = false;
  for (std::uint32_t index = 0; index < command_buffer_count; ++index) {
    const VkCommandBuffer command_buffer = command_buffers[index];
    if (command_buffer == VK_NULL_HANDLE) {
      continue;
    }
    auto& binding = state.command_buffer_bindings[command_buffer];
    rebound |= binding.device != VK_NULL_HANDLE && binding.device != device;
    binding = {device, command_pool};
  }
  // A fresh handle has no cached entry; only a moved one needs a flush.
  if (rebound) {
    InvalidateHandleBindingCaches();
  }
}

void RemoveHostCommandBuffers(VkDevice device, VkCommandPool command_pool,
                              std::uint32_t command_buffer_count,
                              const VkCommandBuffer* command_buffers) {
  if (command_buffers == nullptr || command_buffer_count == 0) {
    return;
  }
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (std::uint32_t index = 0; index < command_buffer_count; ++index) {
    const auto binding =
        state.command_buffer_bindings.find(command_buffers[index]);
    if (binding != state.command_buffer_bindings.end() &&
        binding->second.device == device &&
        binding->second.command_pool == command_pool) {
      state.command_buffer_bindings.erase(binding);
    }
  }
  InvalidateHandleBindingCaches();
}

void RemoveHostCommandPoolBindings(VkDevice device,
                                   VkCommandPool command_pool) {
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  EraseCommandBufferBindingsIf(
      &state, [device, command_pool](const auto& binding) {
        return binding.device == device && binding.command_pool == command_pool;
      });
  InvalidateHandleBindingCaches();
}

// Drops dispatch state as the game's instance goes. A library's devices can
// outlive it, so theirs stays. The caller holds the state mutex.
void ForgetGameDevices(AdapterState* state) {
  const auto games = [state](VkDevice device) {
    return state->nested_devices.count(device) == 0;
  };
  state->queue_bindings.erase(
      std::remove_if(state->queue_bindings.begin(), state->queue_bindings.end(),
                     [&games](const AdapterState::QueueBinding& binding) {
                       return games(binding.device);
                     }),
      state->queue_bindings.end());
  EraseCommandBufferBindingsIf(
      state, [&games](const auto& binding) { return games(binding.device); });
  state->device_dispatches.erase(
      std::remove_if(state->device_dispatches.begin(),
                     state->device_dispatches.end(),
                     [&games](const AdapterState::DeviceDispatch& dispatch) {
                       return games(dispatch.device);
                     }),
      state->device_dispatches.end());
  if (state->nested_devices.empty()) {
    state->host_get_device_proc_addr.store(nullptr, std::memory_order_release);
  }
}

void RemoveHostDeviceDispatch(VkDevice device) {
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  state.queue_bindings.erase(
      std::remove_if(state.queue_bindings.begin(), state.queue_bindings.end(),
                     [device](const AdapterState::QueueBinding& binding) {
                       return binding.device == device;
                     }),
      state.queue_bindings.end());
  EraseCommandBufferBindingsIf(&state, [device](const auto& binding) {
    return binding.device == device;
  });
  state.device_dispatches.erase(
      std::remove_if(
          state.device_dispatches.begin(), state.device_dispatches.end(),
          [device](const AdapterState::DeviceDispatch& dispatch) {
            return dispatch.device == device;
          }),
      state.device_dispatches.end());
  InvalidateFastDispatchCaches();
}

bool IsHostWsiExtension(const char* name) {
  if (name == nullptr) {
    return false;
  }
  const auto& extensions = State().host_wsi.required_instance_extensions();
  return std::find(extensions.begin(), extensions.end(), name) !=
         extensions.end();
}

std::vector<VkExtensionProperties> AndroidVisibleExtensions(
    const char* layer_name, VkResult* result) {
  std::vector<VkExtensionProperties> output;
  const auto host_enumerate =
      reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(
          HostInstanceProc(VK_NULL_HANDLE,
                           "vkEnumerateInstanceExtensionProperties"));
  if (host_enumerate == nullptr) {
    *result = VK_ERROR_INITIALIZATION_FAILED;
    return output;
  }
  std::uint32_t count = 0;
  *result = host_enumerate(layer_name, &count, nullptr);
  if (*result != VK_SUCCESS || count == 0) {
    return output;
  }
  output.resize(count);
  *result = host_enumerate(layer_name, &count, output.data());
  if (*result != VK_SUCCESS && *result != VK_INCOMPLETE) {
    output.clear();
    return output;
  }
  output.resize(count);
  if (layer_name != nullptr) {
    return output;
  }

  output.erase(
      std::remove_if(output.begin(), output.end(),
                     [](const auto& property) {
                       return IsHostWsiExtension(property.extensionName) &&
                              std::strcmp(property.extensionName,
                                          VK_KHR_SURFACE_EXTENSION_NAME) != 0;
                     }),
      output.end());
  const bool has_android =
      std::any_of(output.begin(), output.end(), [](const auto& property) {
        return std::strcmp(property.extensionName,
                           mocktail::graphics::kAndroidSurfaceExtension) == 0;
      });
  if (!has_android) {
    VkExtensionProperties android{};
    std::strncpy(android.extensionName,
                 mocktail::graphics::kAndroidSurfaceExtension,
                 sizeof(android.extensionName) - 1);
    android.specVersion = 6;
    output.push_back(android);
  }
  *result = VK_SUCCESS;
  return output;
}

PFN_vkVoidFunction AdapterProc(const char* name) {
  if (name == nullptr) {
    return nullptr;
  }
#define MOCKTAIL_VK_PROC(function)                                             \
  if (std::strcmp(name, #function) == 0) {                                     \
    return reinterpret_cast<PFN_vkVoidFunction>(function);                     \
  }
  MOCKTAIL_VK_PROC(vkCreateInstance)
  MOCKTAIL_VK_PROC(vkDestroyInstance)
  MOCKTAIL_VK_PROC(vkCreateAndroidSurfaceKHR)
  MOCKTAIL_VK_PROC(vkDestroySurfaceKHR)
  MOCKTAIL_VK_PROC(vkEnumerateInstanceExtensionProperties)
  MOCKTAIL_VK_PROC(vkEnumerateInstanceLayerProperties)
  MOCKTAIL_VK_PROC(vkGetInstanceProcAddr)
  MOCKTAIL_VK_PROC(vkGetDeviceProcAddr)
  MOCKTAIL_VK_PROC(vkCreateDevice)
  MOCKTAIL_VK_PROC(vkDestroyDevice)
  MOCKTAIL_VK_PROC(vkGetDeviceQueue)
  MOCKTAIL_VK_PROC(vkGetDeviceQueue2)
  MOCKTAIL_VK_PROC(vkCreateSwapchainKHR)
  MOCKTAIL_VK_PROC(vkDestroySwapchainKHR)
  MOCKTAIL_VK_PROC(vkAcquireNextImageKHR)
  MOCKTAIL_VK_PROC(vkAcquireNextImage2KHR)
  MOCKTAIL_VK_PROC(vkWaitForFences)
  MOCKTAIL_VK_PROC(vkGetFenceStatus)
  MOCKTAIL_VK_PROC(vkDestroyFence)
  MOCKTAIL_VK_PROC(vkDestroySemaphore)
  MOCKTAIL_VK_PROC(vkResetFences)
  MOCKTAIL_VK_PROC(vkCreateCommandPool)
  MOCKTAIL_VK_PROC(vkCmdPipelineBarrier)
  MOCKTAIL_VK_PROC(vkCmdPipelineBarrier2)
  MOCKTAIL_VK_PROC(vkCmdPipelineBarrier2KHR)
  MOCKTAIL_VK_PROC(vkResetCommandPool)
  MOCKTAIL_VK_PROC(vkGetQueryPoolResults)
  MOCKTAIL_VK_PROC(vkAllocateCommandBuffers)
  MOCKTAIL_VK_PROC(vkFreeCommandBuffers)
  MOCKTAIL_VK_PROC(vkDestroyCommandPool)
  MOCKTAIL_VK_PROC(vkBeginCommandBuffer)
  MOCKTAIL_VK_PROC(vkEndCommandBuffer)
  MOCKTAIL_VK_PROC(vkResetCommandBuffer)
  MOCKTAIL_VK_PROC(vkWaitSemaphores)
  MOCKTAIL_VK_PROC(vkWaitSemaphoresKHR)
  MOCKTAIL_VK_PROC(vkQueueSubmit)
  MOCKTAIL_VK_PROC(vkQueueSubmit2)
  MOCKTAIL_VK_PROC(vkQueueSubmit2KHR)
  MOCKTAIL_VK_PROC(vkQueueBindSparse)
  MOCKTAIL_VK_PROC(vkQueueWaitIdle)
  MOCKTAIL_VK_PROC(vkDeviceWaitIdle)
  MOCKTAIL_VK_PROC(vkQueuePresentKHR)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceFeatures)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceFeatures2)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceFormatProperties)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceFormatProperties2)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceImageFormatProperties)
  MOCKTAIL_VK_PROC(vkGetPhysicalDeviceImageFormatProperties2)
  MOCKTAIL_VK_PROC(vkCreateImage)
  MOCKTAIL_VK_PROC(vkDestroyImage)
  MOCKTAIL_VK_PROC(vkCreateImageView)
  MOCKTAIL_VK_PROC(vkCreateFramebuffer)
  MOCKTAIL_VK_PROC(vkDestroyFramebuffer)
  MOCKTAIL_VK_PROC(vkCreateRenderPass)
  MOCKTAIL_VK_PROC(vkDestroyRenderPass)
  MOCKTAIL_VK_PROC(vkCmdBeginRenderPass)
  MOCKTAIL_VK_PROC(vkCreateSampler)
  MOCKTAIL_VK_PROC(vkCreateBuffer)
  MOCKTAIL_VK_PROC(vkCmdBindVertexBuffers)
  MOCKTAIL_VK_PROC(vkCmdBindVertexBuffers2)
  MOCKTAIL_VK_PROC(vkCmdBindVertexBuffers2EXT)
  MOCKTAIL_VK_PROC(vkCmdBindIndexBuffer)
  MOCKTAIL_VK_PROC(vkCmdBindIndexBuffer2)
  MOCKTAIL_VK_PROC(vkCmdBindIndexBuffer2KHR)
  MOCKTAIL_VK_PROC(vkAllocateMemory)
  MOCKTAIL_VK_PROC(vkBindBufferMemory)
  MOCKTAIL_VK_PROC(vkBindBufferMemory2)
  MOCKTAIL_VK_PROC(vkMapMemory)
  MOCKTAIL_VK_PROC(vkMapMemory2)
  MOCKTAIL_VK_PROC(vkUnmapMemory)
  MOCKTAIL_VK_PROC(vkUnmapMemory2)
  MOCKTAIL_VK_PROC(vkFreeMemory)
  MOCKTAIL_VK_PROC(vkDestroyBuffer)
  MOCKTAIL_VK_PROC(vkCmdCopyBufferToImage)
  MOCKTAIL_VK_PROC(vkCmdCopyImage)
  MOCKTAIL_VK_PROC(vkCmdCopyImage2)
  MOCKTAIL_VK_PROC(vkCmdCopyBufferToImage2)
  MOCKTAIL_VK_PROC(vkCmdExecuteCommands)
  MOCKTAIL_VK_PROC(vkCmdWaitEvents)
  MOCKTAIL_VK_PROC(vkCmdWaitEvents2)
  MOCKTAIL_VK_PROC(vkCmdSetEvent2)
  MOCKTAIL_VK_PROC(vkCmdCopyImageToBuffer)
  MOCKTAIL_VK_PROC(vkCmdCopyImageToBuffer2)
  MOCKTAIL_VK_PROC(vkCmdBlitImage)
  MOCKTAIL_VK_PROC(vkCmdBlitImage2)
  MOCKTAIL_VK_PROC(vkDestroySampler)
  MOCKTAIL_VK_PROC(vkCreateDescriptorSetLayout)
  MOCKTAIL_VK_PROC(vkDestroyImageView)
  MOCKTAIL_VK_PROC(vkUpdateDescriptorSets)
  MOCKTAIL_VK_PROC(vkCmdPushDescriptorSetKHR)
  MOCKTAIL_VK_PROC(vkCreateDescriptorUpdateTemplate)
  MOCKTAIL_VK_PROC(vkDestroyDescriptorUpdateTemplate)
  MOCKTAIL_VK_PROC(vkUpdateDescriptorSetWithTemplate)
  MOCKTAIL_VK_PROC(vkCmdPushDescriptorSetWithTemplateKHR)
#undef MOCKTAIL_VK_PROC
#define MOCKTAIL_VK_ALIAS(alias, function)                 \
  if (std::strcmp(name, #alias) == 0) {                    \
    return reinterpret_cast<PFN_vkVoidFunction>(function); \
  }
  MOCKTAIL_VK_ALIAS(vkGetPhysicalDeviceFeatures2KHR,
                    vkGetPhysicalDeviceFeatures2)
  MOCKTAIL_VK_ALIAS(vkGetPhysicalDeviceFormatProperties2KHR,
                    vkGetPhysicalDeviceFormatProperties2)
  MOCKTAIL_VK_ALIAS(vkGetPhysicalDeviceImageFormatProperties2KHR,
                    vkGetPhysicalDeviceImageFormatProperties2)
  MOCKTAIL_VK_ALIAS(vkBindBufferMemory2KHR, vkBindBufferMemory2)
  MOCKTAIL_VK_ALIAS(vkCmdCopyImage2KHR, vkCmdCopyImage2)
  MOCKTAIL_VK_ALIAS(vkMapMemory2KHR, vkMapMemory2)
  MOCKTAIL_VK_ALIAS(vkUnmapMemory2KHR, vkUnmapMemory2)
  MOCKTAIL_VK_ALIAS(vkCmdCopyBufferToImage2KHR, vkCmdCopyBufferToImage2)
  MOCKTAIL_VK_ALIAS(vkCmdWaitEvents2KHR, vkCmdWaitEvents2)
  MOCKTAIL_VK_ALIAS(vkCmdSetEvent2KHR, vkCmdSetEvent2)
  MOCKTAIL_VK_ALIAS(vkCmdCopyImageToBuffer2KHR, vkCmdCopyImageToBuffer2)
  MOCKTAIL_VK_ALIAS(vkCmdBlitImage2KHR, vkCmdBlitImage2)
  MOCKTAIL_VK_ALIAS(vkCmdPushDescriptorSet, vkCmdPushDescriptorSetKHR)
  MOCKTAIL_VK_ALIAS(vkCreateDescriptorUpdateTemplateKHR,
                    vkCreateDescriptorUpdateTemplate)
  MOCKTAIL_VK_ALIAS(vkDestroyDescriptorUpdateTemplateKHR,
                    vkDestroyDescriptorUpdateTemplate)
  MOCKTAIL_VK_ALIAS(vkUpdateDescriptorSetWithTemplateKHR,
                    vkUpdateDescriptorSetWithTemplate)
  MOCKTAIL_VK_ALIAS(vkCmdPushDescriptorSetWithTemplate,
                    vkCmdPushDescriptorSetWithTemplateKHR)
#undef MOCKTAIL_VK_ALIAS
  return nullptr;
}

// Loader-level names in AdapterProc. The adapter answers these itself; it
// hands out any other name only when the driver has it too.
bool IsLoaderAdapterProc(const char* name) {
  static constexpr const char* kNames[] = {
      "vkCreateInstance",
      "vkDestroyInstance",
      "vkCreateAndroidSurfaceKHR",
      "vkDestroySurfaceKHR",
      "vkEnumerateInstanceExtensionProperties",
      "vkEnumerateInstanceLayerProperties",
      "vkGetInstanceProcAddr",
      "vkGetDeviceProcAddr",
      "vkCreateDevice",
  };
  return std::any_of(std::begin(kNames), std::end(kNames),
                     [name](const char* candidate) {
                       return std::strcmp(name, candidate) == 0;
                     });
}

bool IsPhysicalDeviceProc(const char* name) {
  return std::string_view(name).rfind("vkGetPhysicalDevice", 0) == 0;
}

bool IsGlobalAdapterProc(const char* name) {
  return name != nullptr &&
         (std::strcmp(name, "vkCreateInstance") == 0 ||
          std::strcmp(name, "vkEnumerateInstanceExtensionProperties") == 0 ||
          std::strcmp(name, "vkEnumerateInstanceLayerProperties") == 0 ||
          std::strcmp(name, "vkGetInstanceProcAddr") == 0);
}

using mocktail::graphics::detail::FindFeature;
using mocktail::graphics::detail::PrepareEtc2Submit;
using mocktail::graphics::detail::SubmitScratchLease;

struct EnabledDeviceFeatures {
  VkPhysicalDeviceFeatures2 root{};
  VkPhysicalDeviceVulkan11Features vulkan11{};
  VkPhysicalDeviceVulkan12Features vulkan12{};
  bool placebo_required = false;

  EnabledDeviceFeatures() {
    root.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    vulkan11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
    vulkan12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    root.pNext = &vulkan11;
    vulkan11.pNext = &vulkan12;
  }
};

EnabledDeviceFeatures InspectEnabledFeatures(
    const VkDeviceCreateInfo& create_info) {
  EnabledDeviceFeatures enabled;
  if (create_info.pEnabledFeatures != nullptr) {
    enabled.root.features = *create_info.pEnabledFeatures;
  }
  if (const auto* features2 =
          reinterpret_cast<const VkPhysicalDeviceFeatures2*>(FindFeature(
              create_info.pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2));
      features2 != nullptr) {
    enabled.root.features = features2->features;
  }

  bool timeline = false;
  bool host_query_reset = false;
  if (const auto* vulkan12 =
          reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(FindFeature(
              create_info.pNext,
              VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES));
      vulkan12 != nullptr) {
    timeline = vulkan12->timelineSemaphore == VK_TRUE;
    host_query_reset = vulkan12->hostQueryReset == VK_TRUE;
  }
  if (const auto* timeline_features = reinterpret_cast<
          const VkPhysicalDeviceTimelineSemaphoreFeatures*>(FindFeature(
          create_info.pNext,
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES));
      timeline_features != nullptr) {
    timeline = timeline_features->timelineSemaphore == VK_TRUE;
  }
  if (const auto* host_query_features =
          reinterpret_cast<const VkPhysicalDeviceHostQueryResetFeatures*>(
              FindFeature(
                  create_info.pNext,
                  VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES));
      host_query_features != nullptr) {
    host_query_reset = host_query_features->hostQueryReset == VK_TRUE;
  }
  enabled.vulkan12.timelineSemaphore = timeline;
  enabled.vulkan12.hostQueryReset = host_query_reset;
  enabled.placebo_required = timeline && host_query_reset;
  return enabled;
}

bool HasRequiredFeatureStructs(const VkDeviceCreateInfo& create_info) {
  return FindFeature(create_info.pNext,
                     VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) !=
             nullptr ||
         FindFeature(
             create_info.pNext,
             VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) !=
             nullptr ||
         FindFeature(
             create_info.pNext,
             VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_HOST_QUERY_RESET_FEATURES) !=
             nullptr;
}

bool ShouldLogNegativeVulkanResult(VkResult result, std::uint64_t* occurrence) {
  static std::atomic<std::uint64_t> device_lost_count{0};
  static std::atomic<std::uint64_t> other_error_count{0};
  std::atomic<std::uint64_t>& counter =
      result == VK_ERROR_DEVICE_LOST ? device_lost_count : other_error_count;
  const std::uint64_t count =
      counter.fetch_add(1, std::memory_order_relaxed) + 1;
  if (occurrence != nullptr) {
    *occurrence = count;
  }
  return count <= 4 || (count & (count - 1)) == 0;
}

void ObserveDeviceLoss(VkDevice device, VkResult result) {
  if (result != VK_ERROR_DEVICE_LOST || device == VK_NULL_HANDLE) return;
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (auto& record : state.device_records) {
    if (record.device == device) {
      if (state.loss_budget.Observe(record.loss_guard, record.lost, result)) {
        Retirement().MarkDeviceLost(device);
        std::fprintf(stderr, "  [vulkan] lost host VkDevice; disabling reuse\n");
      }
      return;
    }
  }
}

bool MayReuseSwapchain(VkDevice device) {
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (const auto& record : state.device_records)
    if (record.device == device) return !record.desktop_haswell && !record.lost;
  return true;
}

class VulkanCallObservation final {
 public:
  explicit VulkanCallObservation(const char* call_name)
      : call_name_(call_name) {
    if (__builtin_expect(
            g_vulkan_call_observation_active.load(std::memory_order_relaxed),
            0)) {
      AdapterState& state = State();
      begin_ = state.note_vulkan_call_begin.load(std::memory_order_acquire);
      end_ = state.note_vulkan_call_end.load(std::memory_order_acquire);
      if (begin_ != nullptr && end_ != nullptr) {
        sequence_ = begin_(call_name);
      }
    }
  }

  ~VulkanCallObservation() {
    if (__builtin_expect(sequence_ != 0 && end_ != nullptr, 0)) {
      end_(sequence_, static_cast<std::int32_t>(result_));
    }
  }

  VulkanCallObservation(const VulkanCallObservation&) = delete;
  VulkanCallObservation& operator=(const VulkanCallObservation&) = delete;

  // Only an observed device loss is sticky. Keep wait and destruction
  // entrypoints available for cleanup, and do not treat a timeout as loss.
  bool RejectLostDevice(VkDevice device) {
    if (!Retirement().DeviceLost(device)) return false;
    SetResult(VK_ERROR_DEVICE_LOST, device);
    return true;
  }

  void SetResult(VkResult result, VkDevice device = VK_NULL_HANDLE) {
    result_ = result;
    ObserveDeviceLoss(device, result);
    if (__builtin_expect(
            result < VK_SUCCESS && result != VK_ERROR_OUT_OF_DATE_KHR, 0)) {
      std::uint64_t occurrence = 0;
      if (ShouldLogNegativeVulkanResult(result, &occurrence)) {
        std::fprintf(stderr,
                     "  [vulkan] unexpected negative result: call=%s "
                     "result=%d device_lost=%u occurrence=%llu\n",
                     call_name_ != nullptr ? call_name_ : "unknown",
                     static_cast<int>(result),
                     result == VK_ERROR_DEVICE_LOST ? 1U : 0U,
                     static_cast<unsigned long long>(occurrence));
      }
    }
  }

 private:
  NoteVulkanCallBeginFn begin_ = nullptr;
  NoteVulkanCallEndFn end_ = nullptr;
  const char* call_name_ = nullptr;
  std::uint64_t sequence_ = 0;
  VkResult result_ = VK_ERROR_UNKNOWN;
};

VkResult VKAPI_CALL ObservedPlainPresentSubmit(VkQueue queue, uint32_t count,
    const VkSubmitInfo* submits, VkFence fence) {
  VulkanCallObservation observation("vkQueueSubmit(plain-present)");
  const VkDevice device = HostDispatchForQueue(queue).device;
  if (observation.RejectLostDevice(device)) return VK_ERROR_DEVICE_LOST;
  const auto host = HostDispatchForQueue(queue).queue_submit;
  const VkResult result = host ? LockedHostSubmit(queue, count, submits, fence)
                               : VK_ERROR_INITIALIZATION_FAILED;
  observation.SetResult(result, device);
  return result;
}

VkResult WaitForSemaphoresObserved(const char* call_name,
                                   PFN_vkWaitSemaphores host_wait,
                                   VkDevice device,
                                   const VkSemaphoreWaitInfo* wait_info,
                                   std::uint64_t timeout,
                                   VulkanCallObservation* observation) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Semaphore>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  if (host_wait == nullptr) {
    if (observation != nullptr) {
      observation->SetResult(VK_ERROR_INITIALIZATION_FAILED);
    }
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       call_name, "wait");
  const VkResult result = host_wait(device, wait_info, timeout);
  if (observation != nullptr) {
    observation->SetResult(result, device);
  }
  return result;
}

bool FpsTraceEnabled() {
  static const bool enabled = [] {
    const char* value = std::getenv("MOCKTAIL_TRACE_FPS");
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
  }();
  return enabled;
}

std::uint64_t MonotonicNanos() {
  timespec ts{};
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
    return 0;
  }
  return static_cast<std::uint64_t>(ts.tv_sec) * 1000000000ULL +
         static_cast<std::uint64_t>(ts.tv_nsec);
}

struct FpsWaitTrace {
  const char* name = nullptr;
  std::atomic<std::uint64_t> samples{0};
  std::atomic<std::uint64_t> total_ns{0};
  std::atomic<std::uint64_t> max_ns{0};
  std::atomic<std::uint64_t> window_start_ns{0};
  // Longest time between consecutive call starts; for present, a frame time.
  std::atomic<std::uint64_t> max_gap_ns{0};
  std::atomic<std::uint64_t> last_start_ns{0};

  void Record(std::uint64_t start_ns) {
    if (name == nullptr || start_ns == 0) {
      return;
    }
    const std::uint64_t previous_start =
        last_start_ns.exchange(start_ns, std::memory_order_relaxed);
    if (previous_start != 0 && start_ns > previous_start) {
      const std::uint64_t gap_ns = start_ns - previous_start;
      std::uint64_t max_gap = max_gap_ns.load(std::memory_order_relaxed);
      while (gap_ns > max_gap &&
             !max_gap_ns.compare_exchange_weak(max_gap, gap_ns,
                                               std::memory_order_relaxed)) {
      }
    }
    const std::uint64_t wait_ns = MonotonicNanos() - start_ns;
    total_ns.fetch_add(wait_ns, std::memory_order_relaxed);
    std::uint64_t max_wait = max_ns.load(std::memory_order_relaxed);
    while (wait_ns > max_wait &&
           !max_ns.compare_exchange_weak(max_wait, wait_ns,
                                         std::memory_order_relaxed)) {
    }
    const std::uint64_t n = samples.fetch_add(1, std::memory_order_relaxed) + 1;
    std::uint64_t window = window_start_ns.load(std::memory_order_relaxed);
    if (window == 0) {
      window_start_ns.compare_exchange_strong(window, start_ns,
                                              std::memory_order_relaxed);
      window = window_start_ns.load(std::memory_order_relaxed);
    }
    if (start_ns - window < 1000000000ULL || n == 0) {
      return;
    }
    const std::uint64_t total = total_ns.exchange(0, std::memory_order_relaxed);
    const std::uint64_t peak = max_ns.exchange(0, std::memory_order_relaxed);
    const std::uint64_t count = samples.exchange(0, std::memory_order_relaxed);
    const std::uint64_t gap_peak =
        max_gap_ns.exchange(0, std::memory_order_relaxed);
    window_start_ns.store(start_ns, std::memory_order_relaxed);
    if (count == 0) {
      return;
    }
    std::fprintf(stderr,
                 "  [fps] %s n=%llu avg=%llu us max=%llu us gap_max=%llu us\n",
                 name, static_cast<unsigned long long>(count),
                 static_cast<unsigned long long>(total / count / 1000ULL),
                 static_cast<unsigned long long>(peak / 1000ULL),
                 static_cast<unsigned long long>(gap_peak / 1000ULL));
  }
};

FpsWaitTrace& PresentWaitTrace() {
  static FpsWaitTrace trace{"vkQueuePresentKHR"};
  return trace;
}

FpsWaitTrace& AcquireWaitTrace() {
  static FpsWaitTrace trace{"vkAcquireNextImageKHR"};
  return trace;
}

FpsWaitTrace& FenceWaitTrace() {
  static FpsWaitTrace trace{"vkWaitForFences"};
  return trace;
}

FpsWaitTrace& QueueIdleWaitTrace() {
  static FpsWaitTrace trace{"vkQueueWaitIdle"};
  return trace;
}

VkResult VKAPI_CALL
ObservedHostQueuePresent(VkQueue queue, const VkPresentInfoKHR* present_info) {
  AdapterState& state = State();
  const PFN_vkQueuePresentKHR host_present =
      HostDispatchForQueue(queue).queue_present;
  if (host_present == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const NoteHostPresentBeginFn note_begin =
      state.note_host_present_begin.load(std::memory_order_acquire);
  if (note_begin != nullptr) {
    note_begin();
  }
  const NoteVrPresentBeginFn vr_note_begin =
      state.note_vr_present_begin.load(std::memory_order_acquire);
  if (vr_note_begin != nullptr) {
    vr_note_begin();
  }
  const VrXrNotePresentFn vr_note_present =
      state.vr_note_present.load(std::memory_order_acquire);
  VkPresentInfoKHR synchronized{};
  VkSemaphore ready = VK_NULL_HANDLE;
  if (vr_note_present != nullptr) {
    static const auto prepare = ResolveProcessFunction<VkResult (*)(
        VkQueue, VkDevice, const VkPresentInfoKHR *, VkSemaphore *)>(
        "mocktail_vr_xr_prepare_present");
    // Mirror/overlay may have replaced waits; use the final dependency list.
    const VkResult prepared =
        prepare ? prepare(queue, HostDispatchForQueue(queue).device,
                          present_info, &ready)
                : VK_NOT_READY;
    if (prepared < 0)
      return prepared;
    if (prepared == VK_SUCCESS) {
      vr_note_present(queue, HostDispatchForQueue(queue).device);
      // The waits went to the GPU; present after the semaphore they signal.
      synchronized = *present_info;
      synchronized.waitSemaphoreCount = ready != VK_NULL_HANDLE ? 1 : 0;
      synchronized.pWaitSemaphores = ready != VK_NULL_HANDLE ? &ready : nullptr;
      present_info = &synchronized;
    }
  }
  const bool fps_trace = FpsTraceEnabled();
  const std::uint64_t present_start_ns = fps_trace ? MonotonicNanos() : 0;
  const VkResult result = [&] {
    const QueueCallGuard guard(HostDispatchForQueue(queue).device, queue);
    mocktail::graphics::TraceScope scope(
        mocktail::graphics::ActiveProfileTrace(), "host present", "present");
    return host_present(queue, present_info);
  }();
  if (fps_trace) {
    PresentWaitTrace().Record(present_start_ns);
  }
  const NoteHostPresentEndFn note_end =
      state.note_host_present_end.load(std::memory_order_acquire);
  if (note_end != nullptr) {
    note_end(static_cast<std::int32_t>(result));
  }
  return result;
}

// Samples the time between successive adapter present calls, and the CPU
// time the presenting thread and the whole process used in it.
void RecordProfiledFrame(mocktail::graphics::ChromeTraceWriter* trace,
                         std::uint64_t present_start_ns, bool sample_cpu) {
  static std::atomic<std::uint64_t> previous_start_ns{0};
  static mocktail::graphics::FrameCpuSampler cpu_sampler;
  const std::uint64_t previous =
      previous_start_ns.exchange(present_start_ns, std::memory_order_relaxed);
  if (previous != 0 && present_start_ns > previous) {
    trace->Counter("frame interval (ms)", present_start_ns,
                   static_cast<double>(present_start_ns - previous) / 1e6);
  }
  if (!sample_cpu) return;
  mocktail::graphics::FrameCpuSample cpu;
  if (cpu_sampler.Sample(static_cast<std::uint64_t>(pthread_self()),
                         mocktail::graphics::TraceThreadCpuNanos(),
                         mocktail::graphics::TraceProcessCpuNanos(), &cpu)) {
    trace->Counter("process cpu (ms)", present_start_ns, cpu.process_ms);
    if (cpu.has_thread) {
      trace->Counter("present thread cpu (ms)", present_start_ns,
                     cpu.thread_ms);
    }
  }
}

// Pipeline creation is profiled on demand; shader creation also applies the
// narrowly identified Haswell storage-image compatibility repair.
VkResult VKAPI_CALL ProfiledCreateGraphicsPipelines(
    VkDevice device, VkPipelineCache cache, std::uint32_t count,
    const VkGraphicsPipelineCreateInfo* infos,
    const VkAllocationCallbacks* allocator, VkPipeline* pipelines) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Pipeline, 1>
      telemetry_pipeline(mocktail::telemetry::AdapterCounters());
  const auto host = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(
      HostDeviceProc(device, "vkCreateGraphicsPipelines"));
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkCreateGraphicsPipelines",
                                       "pipeline");
  const VkResult result =
      host(device, cache, count, infos, allocator, pipelines);
  scope.Arg("count", count);
  scope.Arg("cache", cache != VK_NULL_HANDLE);
  scope.Arg("result", result);
  return result;
}

VkResult VKAPI_CALL ProfiledCreateComputePipelines(
    VkDevice device, VkPipelineCache cache, std::uint32_t count,
    const VkComputePipelineCreateInfo* infos,
    const VkAllocationCallbacks* allocator, VkPipeline* pipelines) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Pipeline, 1>
      telemetry_pipeline(mocktail::telemetry::AdapterCounters());
  const auto host = reinterpret_cast<PFN_vkCreateComputePipelines>(
      HostDeviceProc(device, "vkCreateComputePipelines"));
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkCreateComputePipelines",
                                       "pipeline");
  const VkResult result =
      host(device, cache, count, infos, allocator, pipelines);
  scope.Arg("count", count);
  scope.Arg("cache", cache != VK_NULL_HANDLE);
  scope.Arg("result", result);
  return result;
}

VkResult VKAPI_CALL ProfiledCreateShaderModule(
    VkDevice device, const VkShaderModuleCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkShaderModule* shader_module) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Pipeline, 1>
      telemetry_pipeline(mocktail::telemetry::AdapterCounters());
  const auto host = reinterpret_cast<PFN_vkCreateShaderModule>(
      HostDeviceProc(device, "vkCreateShaderModule"));
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkCreateShaderModule", "pipeline");
  bool write_repair = false;
  {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    for (const auto& record : state.device_records)
      if (record.device == device) {
        write_repair = record.storage_image_write_repair;
        break;
      }
  }
  std::vector<uint32_t> code;
  VkShaderModuleCreateInfo rewritten{};
  const auto* host_info = create_info;
  if (create_info && mocktail::graphics::QualifyRobloxStorageImageWrites(
                         *create_info, write_repair, &code)) {
    rewritten = *create_info;
    rewritten.pCode = code.data();
    rewritten.codeSize = code.size() * sizeof(uint32_t);
    host_info = &rewritten;
  }
  const VkResult result = host(device, host_info, allocator, shader_module);
  scope.Arg("bytes", create_info != nullptr
                         ? static_cast<std::int64_t>(create_info->codeSize)
                         : 0);
  scope.Arg("result", result);
  return result;
}

VkResult VKAPI_CALL ProfiledCreatePipelineCache(
    VkDevice device, const VkPipelineCacheCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkPipelineCache* cache) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Pipeline, 1>
      telemetry_pipeline(mocktail::telemetry::AdapterCounters());
  const auto host = reinterpret_cast<PFN_vkCreatePipelineCache>(
      HostDeviceProc(device, "vkCreatePipelineCache"));
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkCreatePipelineCache", "pipeline");
  const VkResult result = host(device, create_info, allocator, cache);
  scope.Arg("initial_bytes",
            create_info != nullptr
                ? static_cast<std::int64_t>(create_info->initialDataSize)
                : 0);
  scope.Arg("result", result);
  return result;
}

VkResult VKAPI_CALL TrackedAllocateMemory(
    VkDevice device, const VkMemoryAllocateInfo* allocate_info,
    const VkAllocationCallbacks* allocator, VkDeviceMemory* memory) {
  const auto host = reinterpret_cast<PFN_vkAllocateMemory>(
      HostDeviceProc(device, "vkAllocateMemory"));
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkAllocateMemory", "memory");
  const VkResult result = host(device, allocate_info, allocator, memory);
  if (result == VK_SUCCESS && memory != nullptr) {
    State().etc2.TrackAllocation(device, allocate_info, *memory);
  }
  scope.Arg("bytes", allocate_info != nullptr
                         ? static_cast<std::int64_t>(
                               allocate_info->allocationSize)
                         : 0);
  scope.Arg("type", allocate_info != nullptr
                        ? static_cast<std::int64_t>(
                              allocate_info->memoryTypeIndex)
                        : -1);
  scope.Arg("result", result);
  return result;
}

// Null unless profiling is on and `name` is a profiled device command.
// These take precedence over the ETC2 wrappers, so a command both wrap is
// timed inside its adapter function instead.
PFN_vkVoidFunction ProfileAdapterProc(const char* name) {
  if (name == nullptr) return nullptr;
  if (std::strcmp(name, "vkCreateShaderModule") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(ProfiledCreateShaderModule);
  const bool detailed = mocktail::graphics::ActiveProfileTrace() != nullptr;
  const auto* telemetry = mocktail::telemetry::AdapterCounters();
  if (!detailed && !(telemetry && telemetry->active.load(std::memory_order_relaxed)))
    return nullptr;
  if (std::strcmp(name, "vkCreateGraphicsPipelines") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        ProfiledCreateGraphicsPipelines);
  }
  if (std::strcmp(name, "vkCreateComputePipelines") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(
        ProfiledCreateComputePipelines);
  }
  if (std::strcmp(name, "vkCreatePipelineCache") == 0) {
    return reinterpret_cast<PFN_vkVoidFunction>(ProfiledCreatePipelineCache);
  }
  return nullptr;
}

template <typename Function>
Function HostPhysicalDeviceProc(const char* name, const char* alias) {
  VkInstance instance = VK_NULL_HANDLE;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    instance = state.latest_instance;
  }
  PFN_vkVoidFunction proc = HostInstanceProc(instance, name);
  if (proc == nullptr && alias != nullptr) {
    proc = HostInstanceProc(instance, alias);
  }
  return reinterpret_cast<Function>(proc);
}

bool Etc2EmulatedPhysicalDevice(VkPhysicalDevice physical_device) {
  return State().etc2.PhysicalDeviceNeedsEmulation(
      physical_device, HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceFeatures>(
                           "vkGetPhysicalDeviceFeatures", nullptr));
}

void ReleaseEtc2PoolCommandBuffers(VkDevice device,
                                   VkCommandPool command_pool) {
  // Runs on every pool reset, which the game does each frame per thread.
  if (!State().etc2.HasCommandRecordings() && !State().native_layouts.HasCommands()) {
    return;
  }
  std::vector<VkCommandBuffer> command_buffers;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    for (const auto& [command_buffer, binding] :
         state.command_buffer_bindings) {
      if (binding.device == device && binding.command_pool == command_pool) {
        command_buffers.push_back(command_buffer);
      }
    }
  }
  for (VkCommandBuffer command_buffer : command_buffers) {
    State().etc2.ReleaseCommandBuffer(command_buffer);
    State().native_layouts.Reset(command_buffer);
  }
}

void FinishEtc2Encoder(VkQueue queue) {
  if (State().etc2.EncoderPending()) {
    State().text_overlay.WithQueue(
        queue, [queue] { State().etc2.FinishEncoder(queue); });
  }
}

AdapterState::DeviceRecord TakeDeviceRecord(VkDevice device) {
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  const auto found = std::find_if(
      state.device_records.begin(), state.device_records.end(),
      [device](const auto& record) { return record.device == device; });
  if (found == state.device_records.end()) {
    return {};
  }
  AdapterState::DeviceRecord record = std::move(*found);
  state.device_records.erase(found);
  return record;
}

// Probe before parking decoder objects: an unwrapped call can lose the
// device even when no previous observation recorded it.
bool CanKeepHostDevice(VkDevice device, AdapterState::DeviceRecord& record) {
  if (record.key.empty() || record.lost || record.desktop_haswell) return false;
  {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.kept_device.Held() != VK_NULL_HANDLE) return false;
  }
  const auto wait_idle = reinterpret_cast<PFN_vkDeviceWaitIdle>(
      HostDeviceProc(device, "vkDeviceWaitIdle"));
  if (!wait_idle) return false;
  const VkResult idle = wait_idle(device);
  if (idle != VK_SUCCESS) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.loss_budget.Observe(record.loss_guard, record.lost, idle))
      Retirement().MarkDeviceLost(device);
    return false;
  }
  return true;
}

bool KeepHostDevice(VkDevice device, AdapterState::DeviceRecord record,
                    PFN_vkDestroyDevice host_destroy) {
  auto& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.kept_device.Held() != VK_NULL_HANDLE) return false;
  state.kept_device.Keep(device, std::move(record.key));
  state.kept_device_destroy = host_destroy;
  state.kept_device_instance = record.instance;
  state.kept_device_has_allocator = record.has_allocator;
  state.kept_device_allocator = record.allocator;
  return true;
}

void PostSwapchainDestroy(const mocktail::graphics::HeldSwapchain& held,
                          bool inline_destroy = false);

// Destroys a kept device that a create with a different key could not reuse,
// in the background, so the slot is free for the device replacing it.
// Its parent instance stays alive, as every replaced instance does:
// destroying an older instance after a newer one exists crashes the NVIDIA
// driver.
void DestroyStaleKeptDevice(VkDevice device, PFN_vkDestroyDevice host_destroy,
                            bool has_allocator,
                            VkAllocationCallbacks allocator) {
  if (device == VK_NULL_HANDLE || host_destroy == nullptr) {
    return;
  }
  std::fprintf(stderr,
               "  [vulkan] the kept host VkDevice does not match this create; "
               "destroying it in the background\n");
  PostSwapchainDestroy(Retirement().ReleaseIfDevice(device));
  void* const library =
      HoldLibraryOf(reinterpret_cast<const void*>(host_destroy));
  Teardown().Post([device, host_destroy, library, has_allocator, allocator] {
    State().etc2.DropParkedGpuDecoder(device);
    host_destroy(device, has_allocator ? &allocator : nullptr);
    ReleaseLibrary(library);
  });
}

std::vector<VkPhysicalDevice> HostPhysicalDevices(VkInstance instance) {
  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      HostInstanceProc(instance, "vkEnumeratePhysicalDevices"));
  std::uint32_t count = 0;
  if (enumerate == nullptr ||
      enumerate(instance, &count, nullptr) != VK_SUCCESS) {
    return {};
  }
  std::vector<VkPhysicalDevice> devices(count);
  if (enumerate(instance, &count, devices.data()) != VK_SUCCESS) {
    return {};
  }
  devices.resize(count);
  return devices;
}

// The library instance a physical device came from, if any.
VkInstance NestedInstanceOf(VkPhysicalDevice physical_device) {
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  for (const auto& [instance, devices] : state.nested_instances) {
    if (std::find(devices.begin(), devices.end(), physical_device) !=
        devices.end()) {
      return instance;
    }
  }
  return VK_NULL_HANDLE;
}

// Forwards a library's device create to the host unmodified, bypassing
// the adapter's device management while still registering dispatch so
// the adapter's wrappers continue working for its calls.
VkResult CreateNestedDevice(VkInstance owner, VkPhysicalDevice physical_device,
                            const VkDeviceCreateInfo* create_info,
                            const VkAllocationCallbacks* allocator,
                            VkDevice* device) {
  if (!EnsureInitialized()) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  VkInstance instance = owner;
  PFN_vkGetInstanceProcAddr host_get_instance_proc_addr = nullptr;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    host_get_instance_proc_addr = state.host_get_instance_proc_addr;
    if (instance == VK_NULL_HANDLE) {
      instance = state.latest_instance;
    }
  }
  const auto host_create = reinterpret_cast<PFN_vkCreateDevice>(
      HostInstanceProc(instance, "vkCreateDevice"));
  if (host_create == nullptr || host_get_instance_proc_addr == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  // Any create arriving inside this host call is nested as well.
  const AdapterCallScope nested_call;
  const VkResult result =
      host_create(physical_device, create_info, allocator, device);
  if (result != VK_SUCCESS) {
    return result;
  }
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    state.nested_devices.insert(*device);
  }
  const auto nested_get_device_proc_addr =
      reinterpret_cast<PFN_vkGetDeviceProcAddr>(
          host_get_instance_proc_addr(instance, "vkGetDeviceProcAddr"));
  if (nested_get_device_proc_addr != nullptr) {
    RegisterHostDeviceDispatch(*device, physical_device,
                               nested_get_device_proc_addr);
  }
  std::fprintf(stderr,
               "  [vulkan] host VkDevice created for a nested caller; passing "
               "it through\n");
  return result;
}

void PostSwapchainDestroy(const mocktail::graphics::HeldSwapchain& held,
                          bool inline_destroy) {
  if (!held) {
    return;
  }
  const auto host_destroy = reinterpret_cast<PFN_vkDestroySwapchainKHR>(
      HostDeviceProc(held.device, "vkDestroySwapchainKHR"));
  if (host_destroy == nullptr) {
    return;
  }
  void* const library =
      HoldLibraryOf(reinterpret_cast<const void*>(host_destroy));
  // No-reuse devices retire the host object inline once WSI proof allows
  // it. Keep the concurrent slow-driver path for other devices.
  auto destroy = [held, host_destroy, library, inline_destroy] {
    const std::uint64_t start_ns = MonotonicNanos();
    host_destroy(held.device, held.swapchain, held.Allocator());
    const std::uint64_t elapsed_ms = (MonotonicNanos() - start_ns) / 1000000;
    if (elapsed_ms >= 100) {
      if (!inline_destroy) Retirement().Enable();
      std::fprintf(stderr,
                   "  [vulkan] old swapchain destroyed %s after %llu ms\n",
                   inline_destroy ? "inline" : "in the background",
                   static_cast<unsigned long long>(elapsed_ms));
    }
    ReleaseLibrary(library);
  };
  if (inline_destroy)
    destroy();
  else
    Teardown().PostConcurrent(std::move(destroy));
  const mocktail::graphics::KeptSurface kept =
      Retirement().SwapchainGone(held.surface);
  if (!kept) {
    return;
  }
  const auto host_destroy_surface = reinterpret_cast<PFN_vkDestroySurfaceKHR>(
      HostInstanceProc(kept.instance, "vkDestroySurfaceKHR"));
  if (host_destroy_surface == nullptr) {
    return;
  }
  void* const surface_library =
      HoldLibraryOf(reinterpret_cast<const void*>(host_destroy_surface));
  // Queued, so it runs after the swapchain destroy above.
  Teardown().Post([kept, host_destroy_surface, surface_library] {
    host_destroy_surface(kept.instance, kept.surface, kept.Allocator());
    ReleaseLibrary(surface_library);
  });
}

void RegisterOverlaySwapchain(VkDevice device, VkSwapchainKHR swapchain,
                              const VkSwapchainCreateInfoKHR& create_info,
                              bool converted_to_concurrent) {
  const auto host_get_images = reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(
      HostDeviceProc(device, "vkGetSwapchainImagesKHR"));
  std::uint32_t image_count = 0;
  if (host_get_images == nullptr ||
      host_get_images(device, swapchain, &image_count, nullptr) != VK_SUCCESS ||
      image_count == 0) {
    return;
  }
  std::vector<VkImage> images(image_count);
  const VkResult images_result =
      host_get_images(device, swapchain, &image_count, images.data());
  if (images_result == VK_SUCCESS || images_result == VK_INCOMPLETE) {
    images.resize(image_count);
    static const auto record = ResolveProcessFunction<void (*)(
        VkDevice, VkSwapchainKHR, const VkSwapchainCreateInfoKHR*,
        const VkImage*, unsigned, bool)>(
        "mocktail_vr_desktop_swapchain_shared");
    if (record) {
      record(device, swapchain, &create_info, images.data(), image_count,
             converted_to_concurrent);
    }
    (void)State().text_overlay.RegisterSwapchain(
        device, swapchain, create_info, images.data(), image_count);
  }
}

void NoteAcquireResult(VkSwapchainKHR swapchain, VkResult result,
                       const std::uint32_t* image_index) {
  if ((result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) &&
      image_index != nullptr) {
    Retirement().NoteAcquired(swapchain, *image_index);
  }
  Retirement().NoteResult(swapchain, result);
}

}  // namespace

extern "C" {

VKAPI_ATTR VkResult VKAPI_CALL
vkCreateInstance(const VkInstanceCreateInfo* create_info,
                 const VkAllocationCallbacks* allocator, VkInstance* instance) {
  if (!EnsureInitialized() || create_info == nullptr || instance == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  // Captured before the scope below, which marks this call itself.
  const bool reentrant = AdapterCallInProgress();
  const AdapterCallScope call_scope;
  std::vector<std::string> requested;
  requested.reserve(create_info->enabledExtensionCount);
  for (std::uint32_t index = 0; index < create_info->enabledExtensionCount;
       ++index) {
    const char* extension = create_info->ppEnabledExtensionNames[index];
    if (extension == nullptr) {
      return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    requested.emplace_back(extension);
  }
  std::vector<std::string> translated;
  const mocktail::Status status =
      mocktail::graphics::TranslateAndroidVulkanInstanceExtensions(
          requested, State().host_wsi.required_instance_extensions(),
          &translated);
  if (!status.ok()) {
    std::fprintf(stderr, "  [vulkan] instance extension rewrite failed: %s\n",
                 status.message().c_str());
    return VK_ERROR_EXTENSION_NOT_PRESENT;
  }
  std::vector<const char*> translated_names;
  translated_names.reserve(translated.size());
  for (const std::string& extension : translated) {
    translated_names.push_back(extension.c_str());
  }
  VkInstanceCreateInfo host_info = *create_info;
  host_info.enabledExtensionCount =
      static_cast<std::uint32_t>(translated_names.size());
  host_info.ppEnabledExtensionNames = translated_names.data();
  VkApplicationInfo host_application_info{};
  if (create_info->pApplicationInfo != nullptr) {
    host_application_info = *create_info->pApplicationInfo;
  } else {
    host_application_info.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  }
  const std::uint32_t requested_api = host_application_info.apiVersion;
  const auto host_enumerate_version =
      reinterpret_cast<PFN_vkEnumerateInstanceVersion>(
          HostInstanceProc(VK_NULL_HANDLE, "vkEnumerateInstanceVersion"));
  std::uint32_t host_api = VK_API_VERSION_1_0;
  if (host_enumerate_version != nullptr) {
    (void)host_enumerate_version(&host_api);
  }
  if (host_api >= VK_API_VERSION_1_2 && requested_api < VK_API_VERSION_1_2) {
    host_application_info.apiVersion = VK_API_VERSION_1_2;
    host_info.pApplicationInfo = &host_application_info;
  }
  const auto host_create = reinterpret_cast<PFN_vkCreateInstance>(
      HostInstanceProc(VK_NULL_HANDLE, "vkCreateInstance"));
  if (host_create == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  bool nested = false;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    // While the game's instance is active, or inside another adapter call,
    // a create belongs to a library, not the game.
    nested = state.active_instance_count != 0 || reentrant;
  }
  VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  bool vr_handled = false;
  const auto vr_create_instance =
      State().vr_create_instance.load(std::memory_order_acquire);
  if (!nested && vr_create_instance != nullptr) {
    // The XR backend creates the instance through xrCreateVulkanInstanceKHR
    // so the runtime's required instance extensions are enabled on the very
    // instance Roblox renders with.
    vr_handled =
        vr_create_instance(&host_info, allocator, instance, &result);
  }
  std::string key;
  if (!vr_handled) {
    key = mocktail::graphics::VulkanInstanceKey(host_info);
    VkInstance kept = VK_NULL_HANDLE;
    if (!nested) {
      AdapterState& state = State();
      std::lock_guard<std::mutex> lock(state.mutex);
      kept = state.kept_instance.Take(key);
    }
    if (kept != VK_NULL_HANDLE) {
      *instance = kept;
      result = VK_SUCCESS;
      std::fprintf(stderr, "  [vulkan] reusing the kept host VkInstance\n");
    } else {
      result = host_create(&host_info, allocator, instance);
    }
  }
  std::vector<VkPhysicalDevice> nested_physical_devices;
  if (result == VK_SUCCESS && nested) {
    nested_physical_devices = HostPhysicalDevices(*instance);
  }
  if (result == VK_SUCCESS) {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (nested) {
      state.nested_instances[*instance] = std::move(nested_physical_devices);
      std::fprintf(stderr,
                   "  [vulkan] host VkInstance created for a nested caller; "
                   "passing it through\n");
    } else {
      ++state.active_instance_count;
      state.latest_instance = *instance;
      state.latest_instance_api = host_application_info.apiVersion;
      state.latest_instance_key = std::move(key);
      state.host_get_device_proc_addr.store(
          reinterpret_cast<PFN_vkGetDeviceProcAddr>(
              state.host_get_instance_proc_addr(*instance,
                                                "vkGetDeviceProcAddr")),
          std::memory_order_release);
      std::fprintf(stderr, "  [vulkan] host VkInstance created\n");
      mocktail::graphics::PinLoadedVulkanDrivers();
      if (host_application_info.apiVersion != requested_api) {
        std::fprintf(stderr,
                     "  [vulkan] instance API raised to 1.2 for imported "
                     "libplacebo device interop\n");
      }
    }
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
  const auto note = ResolveProcessFunction<void (*)(VkInstance)>(
      "mocktail_vr_xr_note_instance_destroyed");
  if (note != nullptr) note(instance);

  const auto host_destroy = reinterpret_cast<PFN_vkDestroyInstance>(
      HostInstanceProc(instance, "vkDestroyInstance"));
  bool nested = false;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    nested = state.nested_instances.erase(instance) != 0;
  }
  if (nested) {
    if (host_destroy != nullptr) {
      host_destroy(instance, allocator);
    }
    return;
  }
  bool kept = false;
  bool parent_of_kept_device = false;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.latest_instance_key.empty() &&
        instance == state.latest_instance &&
        state.kept_instance.Held() == VK_NULL_HANDLE) {
      state.kept_instance.Keep(instance, state.latest_instance_key);
      kept = true;
    }
    parent_of_kept_device = state.kept_device.Held() != VK_NULL_HANDLE &&
                            state.kept_device_instance == instance;
  }
  // A leaked instance leaks its surface too; the next instance makes its own.
  const VkSurfaceKHR window_surface =
      kept ? VK_NULL_HANDLE : WindowSurface().Release(instance);
  if (kept) {
    std::fprintf(stderr,
                 "  [vulkan] keeping the host VkInstance for the next "
                 "create\n");
  } else if (parent_of_kept_device) {
    std::fprintf(stderr,
                 "  [vulkan] keeping the old Vulkan instance; the kept "
                 "device still belongs to it\n");
  } else if (host_destroy != nullptr && Teardown().Busy()) {
    std::fprintf(stderr,
                 "  [vulkan] keeping the old Vulkan instance; destroying it "
                 "after the new one crashes the NVIDIA driver\n");
  } else if (host_destroy != nullptr && AppExiting()) {
    std::fprintf(stderr,
                 "  [vulkan] app exiting; leaving the VkInstance to process "
                 "exit\n");
  } else if (host_destroy != nullptr) {
    const std::uint64_t start_ns = MonotonicNanos();
    if (window_surface != VK_NULL_HANDLE) {
      State().host_wsi.DestroySurface(instance, window_surface, nullptr);
    }
    host_destroy(instance, allocator);
    const std::uint64_t elapsed_ms = (MonotonicNanos() - start_ns) / 1000000;
    if (elapsed_ms >= 100) {
      std::fprintf(stderr, "  [vulkan] instance destroy took %llu ms\n",
                   static_cast<unsigned long long>(elapsed_ms));
    }
  }
  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (state.active_instance_count != 0) {
    --state.active_instance_count;
  }
  if (state.active_instance_count == 0 && state.initialized) {
    state.host_wsi.Shutdown();
    state.host_get_instance_proc_addr = nullptr;
    ForgetGameDevices(&state);
    InvalidateFastDispatchCaches();
    state.host_surface_capabilities = nullptr;
    state.host_surface_present_modes = nullptr;
    state.latest_instance = VK_NULL_HANDLE;
    state.latest_instance_api = VK_API_VERSION_1_0;
    state.note_present.store(nullptr, std::memory_order_release);
    state.note_host_present_begin.store(nullptr, std::memory_order_release);
    state.note_host_present_end.store(nullptr, std::memory_order_release);
    state.note_vr_present_begin.store(nullptr, std::memory_order_release);
    state.vr_create_instance.store(nullptr, std::memory_order_release);
    state.vr_create_device.store(nullptr, std::memory_order_release);
    state.vr_note_device_destroyed.store(nullptr, std::memory_order_release);
    state.vr_note_queue.store(nullptr, std::memory_order_release);
    state.vr_record_image.store(nullptr, std::memory_order_release);
    state.vr_record_image_view.store(nullptr, std::memory_order_release);
    state.vr_record_framebuffer.store(nullptr, std::memory_order_release);
    state.vr_record_render_pass.store(nullptr, std::memory_order_release);
    state.vr_note_destroy_image.store(nullptr, std::memory_order_release);
    state.vr_note_destroy_image_view.store(nullptr, std::memory_order_release);
    state.vr_note_destroy_framebuffer.store(nullptr,
                                            std::memory_order_release);
    state.vr_note_render_pass_begin.store(nullptr, std::memory_order_release);
    state.vr_note_present.store(nullptr, std::memory_order_release);
    state.note_vulkan_call_begin.store(nullptr, std::memory_order_release);
    state.note_vulkan_call_end.store(nullptr, std::memory_order_release);
    g_vulkan_call_observation_active.store(false, std::memory_order_release);
    state.note_surface_out_of_date.store(nullptr, std::memory_order_release);
    state.extent_translation_logged = false;
    state.present_policy_logged = false;
    state.initialized = false;
    std::fprintf(stderr, "  [vulkan] SDL WSI adapter shut down\n");
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateAndroidSurfaceKHR(
    VkInstance instance, const void* create_info,
    const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
  if (!EnsureInitialized()) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (const VkSurfaceKHR shared = WindowSurface().Acquire(instance, allocator);
      shared != VK_NULL_HANDLE && surface != nullptr) {
    *surface = shared;
    std::fprintf(stderr,
                 "  [vulkan] reusing the window's host surface for the new "
                 "Android surface\n");
    return VK_SUCCESS;
  }
  // SDL alone creates the host surface; the guest's native window is ignored.
  static_cast<void>(create_info);
  if (surface != nullptr) {
    *surface = VK_NULL_HANDLE;
  }
  if (!State().host_wsi.CreateSurface(instance, allocator, surface).ok()) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  WindowSurface().Store(instance, *surface, allocator);
  std::fprintf(stderr, "  [vulkan] Android surface mapped to SDL WSI\n");
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroySurfaceKHR(VkInstance instance, VkSurfaceKHR surface,
                    const VkAllocationCallbacks* allocator) {
  if (!EnsureInitialized()) {
    return;
  }
  if (WindowSurface().Holds(surface)) {
    std::fprintf(stderr,
                 "  [vulkan] keeping the window's host surface for the next "
                 "Android surface\n");
    return;
  }
  if (Retirement().SurfaceDestroyed(surface, instance, allocator)) {
    std::fprintf(stderr,
                 "  [vulkan] keeping the old surface until its swapchain is "
                 "destroyed\n");
    return;
  }
  const auto host_destroy = reinterpret_cast<PFN_vkDestroySurfaceKHR>(
      HostInstanceProc(instance, "vkDestroySurfaceKHR"));
  if (host_destroy == nullptr || !Teardown().Busy()) {
    State().host_wsi.DestroySurface(instance, surface, allocator);
    return;
  }
  // Its swapchain is still being destroyed in the background.
  const bool has_allocator = allocator != nullptr;
  const VkAllocationCallbacks allocator_copy =
      has_allocator ? *allocator : VkAllocationCallbacks{};
  void* const library =
      HoldLibraryOf(reinterpret_cast<const void*>(host_destroy));
  Teardown().Post([instance, surface, has_allocator, allocator_copy,
                   host_destroy, library] {
    host_destroy(instance, surface, has_allocator ? &allocator_copy : nullptr);
    ReleaseLibrary(library);
  });
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceExtensionProperties(
    const char* layer_name, std::uint32_t* property_count,
    VkExtensionProperties* properties) {
  if (property_count == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  VkResult result = VK_SUCCESS;
  const std::vector<VkExtensionProperties> visible =
      AndroidVisibleExtensions(layer_name, &result);
  if (result != VK_SUCCESS) {
    return result;
  }
  if (properties == nullptr) {
    *property_count = static_cast<std::uint32_t>(visible.size());
    return VK_SUCCESS;
  }
  const std::uint32_t capacity = *property_count;
  const std::uint32_t copied =
      std::min(capacity, static_cast<std::uint32_t>(visible.size()));
  std::copy_n(visible.begin(), copied, properties);
  *property_count = copied;
  return copied < visible.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL vkEnumerateInstanceLayerProperties(
    std::uint32_t* property_count, VkLayerProperties* properties) {
  const auto host_enumerate =
      reinterpret_cast<PFN_vkEnumerateInstanceLayerProperties>(HostInstanceProc(
          VK_NULL_HANDLE, "vkEnumerateInstanceLayerProperties"));
  return host_enumerate != nullptr ? host_enumerate(property_count, properties)
                                   : VK_ERROR_INITIALIZATION_FAILED;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL
vkGetInstanceProcAddr(VkInstance instance, const char* name) {
  if (instance == VK_NULL_HANDLE) {
    const PFN_vkVoidFunction adapter = AdapterProc(name);
    return adapter != nullptr && IsGlobalAdapterProc(name)
               ? adapter
               : HostInstanceProc(VK_NULL_HANDLE, name);
  }
  if (name != nullptr &&
      std::strcmp(name, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0) {
    const PFN_vkVoidFunction host = HostInstanceProc(instance, name);
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (instance != state.latest_instance) {
      return host;
    }
    state.host_surface_capabilities =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(host);
    return host != nullptr ? reinterpret_cast<PFN_vkVoidFunction>(
                                 vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
                           : nullptr;
  }
  if (name != nullptr &&
      std::strcmp(name, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0) {
    const PFN_vkVoidFunction host = HostInstanceProc(instance, name);
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (instance != state.latest_instance) {
      return host;
    }
    state.host_surface_present_modes =
        reinterpret_cast<PFN_vkGetPhysicalDeviceSurfacePresentModesKHR>(host);
    return host != nullptr ? reinterpret_cast<PFN_vkVoidFunction>(
                                 vkGetPhysicalDeviceSurfacePresentModesKHR)
                           : nullptr;
  }
  if (const PFN_vkVoidFunction profiled = ProfileAdapterProc(name);
      profiled != nullptr) {
    return HostInstanceProc(instance, name) != nullptr ? profiled : nullptr;
  }
  if (const PFN_vkVoidFunction adapter = AdapterProc(name);
      adapter != nullptr) {
    if (!IsLoaderAdapterProc(name) &&
        HostInstanceProc(instance, name) == nullptr) {
      return nullptr;
    }
    return adapter;
  }
  return HostInstanceProc(instance, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device,
                                                             const char* name) {
  if (name == nullptr || !EnsureInitialized()) {
    return nullptr;
  }
  const PFN_vkGetDeviceProcAddr host_get_device_proc_addr =
      State().host_get_device_proc_addr.load(std::memory_order_acquire);
  const PFN_vkVoidFunction host = host_get_device_proc_addr != nullptr
                                      ? host_get_device_proc_addr(device, name)
                                      : nullptr;
  if (const PFN_vkVoidFunction profiled = ProfileAdapterProc(name);
      profiled != nullptr) {
    return host != nullptr ? profiled : nullptr;
  }
  if (host == nullptr || IsLoaderAdapterProc(name) ||
      IsPhysicalDeviceProc(name)) {
    return host;
  }
  const PFN_vkVoidFunction adapter = AdapterProc(name);
  return adapter != nullptr ? adapter : host;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDevice(
    VkPhysicalDevice physical_device, const VkDeviceCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkDevice* device) {
  if (create_info == nullptr || device == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  // Checked before the scope below, so only outer calls count.
  const VkInstance owner = NestedInstanceOf(physical_device);
  if (owner != VK_NULL_HANDLE || AdapterCallInProgress()) {
    return CreateNestedDevice(owner, physical_device, create_info, allocator,
                              device);
  }
  const AdapterCallScope call_scope;
  VkInstance instance = VK_NULL_HANDLE;
  std::uint32_t instance_api = VK_API_VERSION_1_0;
  PFN_vkGetInstanceProcAddr host_get_instance_proc_addr = nullptr;
  PFN_vkGetDeviceProcAddr host_get_device_proc_addr = nullptr;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    instance = state.latest_instance;
    instance_api = state.latest_instance_api;
    host_get_instance_proc_addr = state.host_get_instance_proc_addr;
    host_get_device_proc_addr =
        state.host_get_device_proc_addr.load(std::memory_order_acquire);
  }
  const auto host_create = reinterpret_cast<PFN_vkCreateDevice>(
      HostInstanceProc(instance, "vkCreateDevice"));
  if (host_create == nullptr || host_get_instance_proc_addr == nullptr ||
      host_get_device_proc_addr == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }

  VkPhysicalDeviceProperties properties{};
  const auto host_get_properties =
      reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
          HostInstanceProc(instance, "vkGetPhysicalDeviceProperties"));
  if (host_get_properties != nullptr) {
    host_get_properties(physical_device, &properties);
  }

  const bool desktop_haswell = !QueueSharingActive() &&
      mocktail::graphics::IsHaswellIntelPciId(properties.vendorID, properties.deviceID);
  const char* loss_setting = std::getenv("MOCKTAIL_VULKAN_HASWELL_LOSS_GUARD");
  const bool loss_guard = desktop_haswell && loss_setting && std::strcmp(loss_setting, "1") == 0;
  if (loss_guard) {
    auto& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.loss_budget.AllowsCreation(true)) {
      *device = VK_NULL_HANDLE;
      return VK_ERROR_INITIALIZATION_FAILED;
    }
  }

  VkDeviceCreateInfo host_info = *create_info;
  EnabledDeviceFeatures enabled = InspectEnabledFeatures(*create_info);
  const bool etc2_emulated = State().etc2.PhysicalDeviceNeedsEmulation(
      physical_device, reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
                           HostInstanceProc(instance,
                                            "vkGetPhysicalDeviceFeatures")));
  VkPhysicalDeviceFeatures host_enabled_features{};
  VkPhysicalDeviceFeatures2* requested_features2 = nullptr;
  VkBool32 requested_features2_etc2 = VK_FALSE;
  if (etc2_emulated) {
    enabled.root.features.textureCompressionETC2 = VK_FALSE;
    if (create_info->pEnabledFeatures != nullptr) {
      host_enabled_features = *create_info->pEnabledFeatures;
      host_enabled_features.textureCompressionETC2 = VK_FALSE;
      host_info.pEnabledFeatures = &host_enabled_features;
    }
    // The feature chain is caller-owned; clear the emulated bit only for the
    // host call and restore it afterwards.
    requested_features2 = const_cast<VkPhysicalDeviceFeatures2*>(
        reinterpret_cast<const VkPhysicalDeviceFeatures2*>(FindFeature(
            create_info->pNext, VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)));
    if (requested_features2 != nullptr) {
      requested_features2_etc2 =
          requested_features2->features.textureCompressionETC2;
      requested_features2->features.textureCompressionETC2 = VK_FALSE;
    }
  }
  // BC images need textureCompressionBC, which an Android app never asks for.
  // A GPU that cannot encode BC keeps decoding. With Compress Textures off the
  // feature stays on, so textures can still be BC once video memory runs low.
  bool bc_textures = false;
  VkBool32 requested_features2_bc = VK_FALSE;
  const bool gpu_bc = mocktail::graphics::GpuBcTranscodeSupported(properties);
  if (etc2_emulated && !gpu_bc &&
      properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU) {
    std::fprintf(stderr,
                 "  [vulkan] BC textures off on %s (%04x:%04x): the BC7 "
                 "encoder can hang it, so ETC2/EAC textures stay decoded\n",
                 properties.deviceName, properties.vendorID,
                 properties.deviceID);
  }
  if (etc2_emulated && gpu_bc) {
    VkPhysicalDeviceFeatures supported{};
    if (const auto host_get_features =
            reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
                HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures"));
        host_get_features != nullptr) {
      host_get_features(physical_device, &supported);
    }
    bc_textures = supported.textureCompressionBC == VK_TRUE;
  }
  if (bc_textures) {
    enabled.root.features.textureCompressionBC = VK_TRUE;
    if (requested_features2 != nullptr) {
      requested_features2_bc = requested_features2->features.textureCompressionBC;
      requested_features2->features.textureCompressionBC = VK_TRUE;
    } else {
      if (create_info->pEnabledFeatures == nullptr) {
        host_enabled_features = {};
      }
      host_enabled_features.textureCompressionBC = VK_TRUE;
      host_info.pEnabledFeatures = &host_enabled_features;
    }
  }
  enabled.root.pNext = &enabled.vulkan11;
  enabled.vulkan11.pNext = &enabled.vulkan12;
  enabled.vulkan12.pNext = nullptr;
  VkPhysicalDeviceVulkan12Features injected{};
  injected.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
  bool injected_required_features = false;
  if (properties.apiVersion >= VK_API_VERSION_1_2 &&
      !enabled.placebo_required && !HasRequiredFeatureStructs(*create_info)) {
    VkPhysicalDeviceFeatures2 supported{};
    supported.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
    VkPhysicalDeviceVulkan12Features supported_vulkan12{};
    supported_vulkan12.sType =
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
    supported.pNext = &supported_vulkan12;
    const auto host_get_features2 =
        reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
            HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures2"));
    if (host_get_features2 != nullptr) {
      host_get_features2(physical_device, &supported);
      if (supported_vulkan12.timelineSemaphore == VK_TRUE &&
          supported_vulkan12.hostQueryReset == VK_TRUE) {
        injected.timelineSemaphore = VK_TRUE;
        injected.hostQueryReset = VK_TRUE;
        injected.pNext = const_cast<void*>(host_info.pNext);
        host_info.pNext = &injected;
        enabled.vulkan12.timelineSemaphore = VK_TRUE;
        enabled.vulkan12.hostQueryReset = VK_TRUE;
        enabled.placebo_required = true;
        injected_required_features = true;
      }
    }
  }

  VkResult result = VK_ERROR_INITIALIZATION_FAILED;
  bool vr_handled = false;
  const auto vr_create_device =
      State().vr_create_device.load(std::memory_order_acquire);
  if (vr_create_device != nullptr) {
    // The XR backend creates the device through xrCreateVulkanDeviceKHR and
    // binds the OpenXR session to it; falling back afterwards would create a
    // second, XR-incompatible device, so the hook result is final.
    vr_handled = vr_create_device(physical_device, &host_info, allocator,
                                  device, &result);
  }

  mocktail::graphics::detail::StorageImageWriteFeatureRequest write_request;
  bool storage_image_write_repair = false;
  if (!vr_handled && mocktail::graphics::IsHaswellIntelPciId(
                         properties.vendorID, properties.deviceID)) {
    VkPhysicalDeviceFeatures supported{};
    if (const auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
            HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures")))
      get(physical_device, &supported);
    if (mocktail::graphics::detail::StorageImageWriteRepairDevice(
            properties, supported.shaderStorageImageWriteWithoutFormat, vr_handled)) {
      const bool owned_prefix = injected_required_features && host_info.pNext == &injected;
      if (owned_prefix) host_info.pNext = injected.pNext;
      storage_image_write_repair = write_request.Prepare(host_info, true);
      if (owned_prefix) {
        injected.pNext = const_cast<void*>(host_info.pNext);
        host_info.pNext = &injected;
      }
      if (storage_image_write_repair)
        enabled.root.features.shaderStorageImageWriteWithoutFormat = VK_TRUE;
    }
  }

  mocktail::graphics::detail::HaswellRobustBufferRequest robust_request;
  bool robust_diagnostic = false;
  bool robust2_requested = false;
  if (!vr_handled && desktop_haswell) {
    using mocktail::graphics::detail::HaswellRobustBufferMode;
    const auto mode = mocktail::graphics::detail::SelectHaswellRobustBufferMode(
        std::getenv("MOCKTAIL_HASWELL_ROBUST_BUFFERS"));
    const bool guest_robust = enabled.root.features.robustBufferAccess == VK_TRUE;
    robust2_requested = mode == HaswellRobustBufferMode::kRobust2;
    if (mode != HaswellRobustBufferMode::kGuestOnly && !guest_robust) {
      VkPhysicalDeviceFeatures supported{};
      if (const auto get = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
              HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures")))
        get(physical_device, &supported);
      const bool owned_prefix = injected_required_features && host_info.pNext == &injected;
      if (owned_prefix) host_info.pNext = injected.pNext;
      robust_diagnostic = robust_request.Prepare(
          host_info, supported.robustBufferAccess == VK_TRUE);
      if (owned_prefix) {
        injected.pNext = const_cast<void*>(host_info.pNext);
        host_info.pNext = &injected;
      }
      if (robust_diagnostic)
        enabled.root.features.robustBufferAccess = VK_TRUE;
    }
    std::fprintf(stderr,
                 "  [vulkan] Haswell robust buffers: guest=%u diagnostic=%u effective=%u\n",
                 unsigned(guest_robust), unsigned(robust_diagnostic),
                 unsigned(enabled.root.features.robustBufferAccess));
  }

  const VkDeviceCreateInfo without_robust2 = host_info;
  mocktail::graphics::detail::HaswellRobustBuffer2Request robust2_request;
  bool robust2_diagnostic = robust2_requested && robust2_request.Prepare(
      host_info, physical_device, instance_api, properties.apiVersion,
      reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
          HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures2")),
      reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
          HostInstanceProc(instance, "vkEnumerateDeviceExtensionProperties")));
  const VkDeviceCreateInfo without_wave32 = host_info;
  mocktail::graphics::TextureWave32Request wave32_request;
  const auto gpu_decode_policy = mocktail::graphics::SelectEtc2GpuDecodePolicy(
      properties, std::getenv("MOCKTAIL_ETC2_GPU_DECODE"));
  const bool gpu_decode_allowed =
      etc2_emulated && gpu_decode_policy ==
                           mocktail::graphics::Etc2GpuDecodePolicy::kEnabled;
  const bool wave32_requested = gpu_decode_allowed && !vr_handled &&
      mocktail::graphics::TextureWave32Requested(
          std::getenv("AYAZ_ETC2_WAVE_SIZE"));
  bool decode_wave32 = wave32_requested && wave32_request.Prepare(
      host_info, physical_device, instance_api, properties.apiVersion,
      reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
          HostInstanceProc(instance, "vkGetPhysicalDeviceFeatures2")),
      reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
          HostInstanceProc(instance, "vkGetPhysicalDeviceProperties2")),
      reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
          HostInstanceProc(instance, "vkEnumerateDeviceExtensionProperties")));
  // Also key the decoder policy when the guest already enabled the feature.
  // A parked decoder must never leak its policy into a different request.
  auto make_device_key = [&] {
    auto key = mocktail::graphics::VulkanDeviceKey(physical_device, host_info);
    key.push_back(decode_wave32 ? '\1' : '\0');
    key.push_back(gpu_decode_allowed ? '\1' : '\0');
    return key;
  };

  std::string device_key;
  VkDevice kept = VK_NULL_HANDLE;
  VkInstance kept_parent = VK_NULL_HANDLE;
  bool reused_has_allocator = false;
  VkAllocationCallbacks reused_allocator{};
  if (!vr_handled) {
    device_key = make_device_key();
    VkDevice stale = VK_NULL_HANDLE;
    PFN_vkDestroyDevice stale_destroy = nullptr;
    bool stale_has_allocator = false;
    VkAllocationCallbacks stale_allocator{};
    // A reused device keeps the parent and allocator it was created with.
    {
      AdapterState& state = State();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (!desktop_haswell) kept = state.kept_device.Take(device_key);
      kept_parent = state.kept_device_instance;
      if (kept == VK_NULL_HANDLE) {
        stale = state.kept_device.Keep(VK_NULL_HANDLE, {});
      }
      stale_destroy = state.kept_device_destroy;
      stale_has_allocator = state.kept_device_has_allocator;
      stale_allocator = state.kept_device_allocator;
      state.kept_device_destroy = nullptr;
      state.kept_device_instance = VK_NULL_HANDLE;
      state.kept_device_has_allocator = false;
    }
    reused_has_allocator = stale_has_allocator;
    reused_allocator = stale_allocator;
    if (kept != VK_NULL_HANDLE) {
      stale_has_allocator = false;
    }
    DestroyStaleKeptDevice(stale, stale_destroy, stale_has_allocator,
                           stale_allocator);
    if (kept != VK_NULL_HANDLE) {
      *device = kept;
      result = VK_SUCCESS;
      std::fprintf(stderr, "  [vulkan] reusing the kept host VkDevice\n");
    } else {
      result = host_create(physical_device, &host_info, allocator, device);
      if (decode_wave32 && wave32_request.injected() &&
          mocktail::graphics::CanRetryWithoutTextureWave32(result)) {
        host_info = without_wave32;
        decode_wave32 = false;
        device_key = make_device_key();
        result = host_create(physical_device, &host_info, allocator, device);
      }
      if (robust2_diagnostic && (result == VK_ERROR_FEATURE_NOT_PRESENT ||
                                 result == VK_ERROR_EXTENSION_NOT_PRESENT)) {
        host_info = without_robust2;
        robust2_diagnostic = false;
        decode_wave32 = false;
        device_key = make_device_key();
        result = host_create(physical_device, &host_info, allocator, device);
      }
    }
  }
  if (requested_features2 != nullptr) {
    requested_features2->features.textureCompressionETC2 =
        requested_features2_etc2;
    if (bc_textures) {
      requested_features2->features.textureCompressionBC =
          requested_features2_bc;
    }
  }
  if (result != VK_SUCCESS) {
    return result;
  }
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    AdapterState::DeviceRecord record;
    record.device = *device;
    record.key = std::move(device_key);
    record.desktop_haswell = desktop_haswell && !vr_handled;
    record.storage_image_write_repair = storage_image_write_repair;
    record.loss_guard = loss_guard && !vr_handled;
    if (kept != VK_NULL_HANDLE) {
      record.instance = kept_parent;
      record.has_allocator = reused_has_allocator;
      record.allocator = reused_allocator;
    } else {
      record.instance = instance;
      if (allocator != nullptr) {
        record.has_allocator = true;
        record.allocator = *allocator;
      }
    }
    state.device_records.push_back(std::move(record));
  }
  if (robust2_requested)
    std::fprintf(stderr, "  [vulkan] Haswell robust buffer access 2: %s\n",
                 robust2_diagnostic ? "enabled" : "not injected; existing policy retained");
  RegisterHostDeviceDispatch(*device, physical_device,
                             host_get_device_proc_addr);
  VkPhysicalDeviceMemoryProperties memory_properties{};
  if (const auto host_memory_properties =
          reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
              HostInstanceProc(instance,
                               "vkGetPhysicalDeviceMemoryProperties"));
      host_memory_properties != nullptr) {
    host_memory_properties(physical_device, &memory_properties);
  }
  const bool bc_preferred =
      bc_textures && mocktail::graphics::Etc2BcTranscodeEnabled(
                         std::getenv("MOCKTAIL_ETC2_BC_TRANSCODE"));
  State().etc2.RegisterDevice(*device, physical_device, etc2_emulated,
                              memory_properties, host_get_device_proc_addr,
                              false,  // No emulation-owned CPU decode timeline.
                              bc_preferred, bc_textures && !bc_preferred,
                              decode_wave32, desktop_haswell && !vr_handled,
                              desktop_haswell && !vr_handled);
  if (wave32_requested && !decode_wave32)
    std::fprintf(stderr, "  [vulkan] ETC2 Wave32 unavailable; using driver default\n");
  // A physical-device query of a supported device extension needs no
  // enabling on the device, only Vulkan 1.1.
  const auto host_memory_properties2 =
      reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties2>(
          HostInstanceProc(instance, "vkGetPhysicalDeviceMemoryProperties2"));
  const auto host_device_extensions =
      reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
          HostInstanceProc(instance, "vkEnumerateDeviceExtensionProperties"));
  if (etc2_emulated && properties.apiVersion >= VK_API_VERSION_1_1 &&
      host_memory_properties2 != nullptr &&
      host_device_extensions != nullptr) {
    std::uint32_t count = 0;
    host_device_extensions(physical_device, nullptr, &count, nullptr);
    std::vector<VkExtensionProperties> extensions(count);
    host_device_extensions(physical_device, nullptr, &count,
                           extensions.data());
    extensions.resize(count);
    const bool has_budget = std::any_of(
        extensions.begin(), extensions.end(),
        [](const VkExtensionProperties& extension) {
          return std::strcmp(extension.extensionName,
                             VK_EXT_MEMORY_BUDGET_EXTENSION_NAME) == 0;
        });
    if (has_budget) {
      State().etc2.SetMemoryBudgetQuery(
          *device, [host_memory_properties2, physical_device](
                       VkPhysicalDeviceMemoryBudgetPropertiesEXT* budget) {
            VkPhysicalDeviceMemoryProperties2 memory{};
            memory.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_PROPERTIES_2;
            budget->pNext = nullptr;
            memory.pNext = budget;
            host_memory_properties2(physical_device, &memory);
            return true;
          });
    }
  }

  std::uint32_t queue_family_count = 0;
  const auto host_get_queue_families =
      reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
          HostInstanceProc(instance,
                           "vkGetPhysicalDeviceQueueFamilyProperties"));
  if (host_get_queue_families != nullptr) {
    host_get_queue_families(physical_device, &queue_family_count, nullptr);
  }
  std::vector<VkQueueFamilyProperties> queue_families(queue_family_count);
  if (host_get_queue_families != nullptr && queue_family_count != 0) {
    host_get_queue_families(physical_device, &queue_family_count,
                            queue_families.data());
    queue_families.resize(queue_family_count);
  }
  std::uint32_t graphics_family = UINT32_MAX;
  std::uint32_t graphics_count = 0;
  VkDeviceQueueCreateFlags graphics_queue_flags = 0;
  for (std::uint32_t index = 0; index < create_info->queueCreateInfoCount;
       ++index) {
    const VkDeviceQueueCreateInfo& queue_info =
        create_info->pQueueCreateInfos[index];
    if (queue_info.queueFamilyIndex >= queue_families.size() ||
        queue_info.queueCount == 0 ||
        (queue_families[queue_info.queueFamilyIndex].queueFlags &
         VK_QUEUE_GRAPHICS_BIT) == 0) {
      continue;
    }
    graphics_family = queue_info.queueFamilyIndex;
    graphics_count = 1;
    graphics_queue_flags = queue_info.flags;
    break;
  }
  // These adapter-owned command buffers and semaphore bridges assume one
  // unprotected graphics queue and no device-group submission semantics.
  const bool single_plain_graphics_queue =
      graphics_family != UINT32_MAX &&
      create_info->queueCreateInfoCount == 1 &&
      create_info->pQueueCreateInfos[0].queueCount == 1 &&
      graphics_queue_flags == 0 &&
      !FindFeature(create_info->pNext,
                   VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO);
  if (desktop_haswell && !vr_handled && single_plain_graphics_queue)
    State().native_layouts.Enable(*device, graphics_family, host_get_device_proc_addr);
  bool every_family_computes = true;
  for (std::uint32_t index = 0; index < create_info->queueCreateInfoCount;
       ++index) {
    const std::uint32_t family =
        create_info->pQueueCreateInfos[index].queueFamilyIndex;
    if (family >= queue_families.size() ||
        (queue_families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) == 0) {
      every_family_computes = false;
    }
  }
  if (etc2_emulated && graphics_family != UINT32_MAX && !every_family_computes) {
    std::fprintf(stderr,
                 "  [vulkan] ETC2 GPU decode off: a requested queue family has "
                 "no compute\n");
  }
  if (etc2_emulated && graphics_family != UINT32_MAX && every_family_computes &&
      graphics_queue_flags == 0) {
    const auto host_get_queue = reinterpret_cast<PFN_vkGetDeviceQueue>(
        HostDeviceProc(*device, "vkGetDeviceQueue"));
    VkQueue decode_queue = VK_NULL_HANDLE;
    if (host_get_queue != nullptr) {
      host_get_queue(*device, graphics_family, 0, &decode_queue);
    }
    State().etc2.SetEncoderBuildWait(std::chrono::milliseconds(200));
    State().etc2.EnableGpuDecode(*device, decode_queue, graphics_family,
                                 gpu_decode_policy);
  }

  const bool overlay_allowed = !(desktop_haswell && !vr_handled) &&
      mocktail::graphics::VulkanTextOverlaySupported(
          std::getenv("MOCKTAIL_VULKAN_TEXT_OVERLAY"));
  const bool registered =
      overlay_allowed && enabled.placebo_required && graphics_family != UINT32_MAX &&
      State().text_overlay.RegisterDevice(
          instance, physical_device, *device, VK_API_VERSION_1_2,
          create_info->ppEnabledExtensionNames,
          create_info->enabledExtensionCount, graphics_family, graphics_count,
          &enabled.root, host_get_instance_proc_addr,
          host_get_device_proc_addr, single_plain_graphics_queue,
          ObservedPlainPresentSubmit);
  if (!registered && single_plain_graphics_queue) {
    const bool haswell_plain = desktop_haswell && !vr_handled && !overlay_allowed;
    State().text_overlay.RegisterPresentationDevice(
        *device, graphics_family, host_get_device_proc_addr, haswell_plain,
        ObservedPlainPresentSubmit);
  }
  if (overlay_allowed && !registered) {
    std::fprintf(stderr,
                 "  [vulkan] same-surface text compositor unavailable for "
                 "this VkDevice\n");
  } else if (injected_required_features) {
    std::fprintf(stderr,
                 "  [vulkan] enabled Vulkan 1.2 timeline/host-query features "
                 "for libplacebo interop\n");
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
  const auto host_destroy = reinterpret_cast<PFN_vkDestroyDevice>(
      HostDeviceProc(device, "vkDestroyDevice"));
  bool nested = false;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    nested = state.nested_devices.erase(device) != 0;
  }
  if (nested) {
    RemoveHostDeviceDispatch(device);
    if (host_destroy != nullptr) {
      host_destroy(device, allocator);
    }
    return;
  }
  const auto vr_note_device_destroyed =
      State().vr_note_device_destroyed.load(std::memory_order_acquire);
  if (vr_note_device_destroyed != nullptr) {
    // Runs while the device is still valid so the XR backend can destroy
    // its session and swapchain resources first.
    vr_note_device_destroyed(device);
  }
  ObserveDeviceLoss(device, State().text_overlay.DestroyDevice(device));
  State().native_layouts.DestroyDevice(device);
  auto record = TakeDeviceRecord(device);
  if (State().etc2.EncoderBuilding(device)) {
    PostSwapchainDestroy(Retirement().ReleaseIfDevice(device));
    Retirement().ForgetDevice(device);
    std::fprintf(stderr,
                 "  [vulkan] BC7 encoder still compiling; destroying the old "
                 "device in the background\n");
    RemoveHostDeviceDispatch(device);
    void* const library =
        HoldLibraryOf(reinterpret_cast<const void*>(host_destroy));
    Teardown().Post([device, allocator, host_destroy, library, record] {
      State().etc2.DestroyDevice(device, false, record.lost);
      State().etc2.DropParkedGpuDecoder(device);
      if (host_destroy != nullptr) {
        host_destroy(device, allocator);
      }
      ReleaseLibrary(library);
    });
  } else {
    const bool keep = CanKeepHostDevice(device, record);
    State().etc2.DestroyDevice(device, /*park_gpu_decoder=*/keep, record.lost);
    if (keep && KeepHostDevice(device, record, host_destroy)) {
      std::fprintf(stderr,
                   "  [vulkan] keeping the host VkDevice for the next "
                   "create\n");
    } else {
      // A kept device keeps its held swapchain for the next create.
      PostSwapchainDestroy(Retirement().ReleaseIfDevice(device));
      Retirement().ForgetDevice(device);
      State().etc2.DropParkedGpuDecoder(device);
      if (host_destroy != nullptr && AppExiting()) {
        std::fprintf(stderr,
                     "  [vulkan] app exiting; leaving the VkDevice to process "
                     "exit\n");
      } else if (host_destroy != nullptr) {
        const std::uint64_t start_ns = MonotonicNanos();
        if (Teardown().Busy()) {
          std::fprintf(stderr,
                       "  [vulkan] waiting for background destroys before "
                       "destroying the device\n");
          Teardown().Drain();  // Its swapchains may still be on the worker.
        }
        host_destroy(device, allocator);
        const std::uint64_t elapsed_ms = (MonotonicNanos() - start_ns) / 1000000;
        if (elapsed_ms >= 100) {
          std::fprintf(stderr, "  [vulkan] device destroy took %llu ms\n",
                       static_cast<unsigned long long>(elapsed_ms));
        }
      }
    }
    RemoveHostDeviceDispatch(device);
  }
  if (auto* trace = mocktail::graphics::ActiveProfileTrace();
      trace != nullptr) {
    trace->Flush();
  }
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue(VkDevice device,
                                            std::uint32_t queue_family_index,
                                            std::uint32_t queue_index,
                                            VkQueue* queue) {
  const auto host_get_queue = reinterpret_cast<PFN_vkGetDeviceQueue>(
      HostDeviceProc(device, "vkGetDeviceQueue"));
  if (host_get_queue == nullptr || queue == nullptr) {
    return;
  }
  host_get_queue(device, queue_family_index, queue_index, queue);
  if (*queue != VK_NULL_HANDLE) {
    RegisterHostQueueBinding(device, *queue);
    State().etc2.RegisterQueue(device, *queue, queue_family_index);
    (void)State().text_overlay.RegisterQueue(device, *queue, queue_family_index,
                                             queue_index);
    const auto vr_note_queue =
        State().vr_note_queue.load(std::memory_order_acquire);
    if (vr_note_queue != nullptr) {
      vr_note_queue(device, *queue, queue_family_index, queue_index);
    }
  }
}

VKAPI_ATTR void VKAPI_CALL vkGetDeviceQueue2(
    VkDevice device, const VkDeviceQueueInfo2* queue_info, VkQueue* queue) {
  const auto host_get_queue = reinterpret_cast<PFN_vkGetDeviceQueue2>(
      HostDeviceProc(device, "vkGetDeviceQueue2"));
  if (host_get_queue == nullptr || queue_info == nullptr || queue == nullptr) {
    return;
  }
  host_get_queue(device, queue_info, queue);
  if (*queue != VK_NULL_HANDLE) {
    RegisterHostQueueBinding(device, *queue);
    State().etc2.RegisterQueue(device, *queue, queue_info->queueFamilyIndex);
    (void)State().text_overlay.RegisterQueue(
        device, *queue, queue_info->queueFamilyIndex, queue_info->queueIndex);
    const auto vr_note_queue =
        State().vr_note_queue.load(std::memory_order_acquire);
    if (vr_note_queue != nullptr) {
      vr_note_queue(device, *queue, queue_info->queueFamilyIndex,
                    queue_info->queueIndex);
    }
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR* create_info,
    const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
  VulkanCallObservation observation("vkCreateSwapchainKHR");
  if (observation.RejectLostDevice(device)) return VK_ERROR_DEVICE_LOST;
  const AdapterCallScope nested_call;
  const auto host_create = reinterpret_cast<PFN_vkCreateSwapchainKHR>(
      HostDeviceProc(device, "vkCreateSwapchainKHR"));
  if (host_create == nullptr || create_info == nullptr ||
      swapchain == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  // Zero extent is not a usable swapchain. Leave the existing chain alone
  // and let the caller retry after the window lifecycle observes a usable size.
  if (!mocktail::graphics::detail::ValidSwapchainExtent(
          create_info->imageExtent)) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  VkSwapchainCreateInfoKHR host_info = *create_info;
  unsigned vr_families[256]{};
  bool converted_to_concurrent = false;
  static const auto shared_families =
      ResolveProcessFunction<unsigned (*)(VkDevice, unsigned, unsigned *)>(
          "mocktail_vr_desktop_queue_families");
  if (shared_families &&
      host_info.imageSharingMode == VK_SHARING_MODE_EXCLUSIVE) {
    const unsigned count = shared_families(device, 256, vr_families);
    if (count > 1) {
      host_info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
      host_info.queueFamilyIndexCount = count;
      host_info.pQueueFamilyIndices = vr_families;
      converted_to_concurrent = true;
    }
  }
  static const auto vr_desktop_enabled =
      ResolveProcessFunction<bool (*)()>("mocktail_vr_desktop_enabled");
  if (vr_desktop_enabled && vr_desktop_enabled()) {
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR caps;
    { std::lock_guard<std::mutex> lock(State().mutex); caps = State().host_surface_capabilities; }
    VkSurfaceCapabilitiesKHR supported{};
    if (caps && caps(HostDispatchForDevice(device).physical_device, host_info.surface,
                     &supported) == VK_SUCCESS &&
        (supported.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
      host_info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  }
  const mocktail::graphics::PresentModePolicy present_policy =
      mocktail::graphics::CachedPresentModePolicy();
  const auto explicit_mode = mocktail::graphics::ExplicitPresentMode(present_policy);
  const bool disable_fifo = mocktail::graphics::HaswellFifoDisabled();
  auto image_count_policy = present_policy;
  if (disable_fifo || present_policy != mocktail::graphics::PresentModePolicy::kHostDefault) {
    bool mode_selected = false;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR host_caps = nullptr;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR host_modes_query = nullptr;
    {
      AdapterState& state = State();
      std::lock_guard<std::mutex> lock(state.mutex);
      host_caps = state.host_surface_capabilities;
      host_modes_query = state.host_surface_present_modes;
    }
    const VkPhysicalDevice physical_device =
        HostDispatchForDevice(device).physical_device;
    if (host_modes_query != nullptr && physical_device != VK_NULL_HANDLE) {
      std::uint32_t host_count = 0;
      if (host_modes_query(physical_device, create_info->surface, &host_count,
                           nullptr) == VK_SUCCESS &&
          host_count != 0) {
        std::vector<VkPresentModeKHR> host_modes(host_count);
        const VkResult modes_result = host_modes_query(
            physical_device, create_info->surface, &host_count,
            host_modes.data());
        if (modes_result == VK_SUCCESS || modes_result == VK_INCOMPLETE) {
          host_modes.resize(host_count);
          const std::vector<VkPresentModeKHR> selected =
              mocktail::graphics::FilterPresentModes(present_policy,
                                                     host_modes, disable_fifo);
          if (!selected.empty()) {
            static std::atomic<bool> mode_logged{false};
            if (!mode_logged.exchange(true, std::memory_order_relaxed)) {
              std::fprintf(
                  stderr,
                  "  [vulkan] present_mode=%s requested=%s applied=%s%s\n",
                  mocktail::graphics::PresentModePolicyName(present_policy),
                  mocktail::graphics::PresentModeKhrName(
                      create_info->presentMode),
                  mocktail::graphics::PresentModeKhrName(selected.front()),
                  explicit_mode && selected.front() != *explicit_mode
                      ? " (requested mode unsupported; using supported alternative)" : "");
            }
            host_info.presentMode = selected.front();
            mode_selected = true;
            if (explicit_mode && selected.front() != *explicit_mode) {
              image_count_policy = selected.front() == VK_PRESENT_MODE_MAILBOX_KHR
                  ? mocktail::graphics::PresentModePolicy::kMailbox
                  : selected.front() == VK_PRESENT_MODE_IMMEDIATE_KHR
                      ? mocktail::graphics::PresentModePolicy::kImmediate
                      : mocktail::graphics::PresentModePolicy::kFifo;
            }
          }
        }
      }
    }
    if ((explicit_mode || disable_fifo) && !mode_selected) {
      std::fprintf(stderr, "  [vulkan] cannot resolve present_mode=%s for surface\n",
                   mocktail::graphics::PresentModePolicyName(present_policy));
      observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
      return VK_ERROR_INITIALIZATION_FAILED;
    }
    VkSurfaceCapabilitiesKHR capabilities{};
    if (host_caps != nullptr && physical_device != VK_NULL_HANDLE &&
        host_caps(physical_device, create_info->surface, &capabilities) ==
            VK_SUCCESS) {
      const std::uint32_t preferred =
          mocktail::graphics::PreferSwapchainMinImageCount(
              image_count_policy, create_info->minImageCount,
              capabilities.minImageCount, capabilities.maxImageCount);
      if (preferred != host_info.minImageCount) {
        host_info.minImageCount = preferred;
        static std::atomic<bool> logged{false};
        if (!logged.exchange(true, std::memory_order_relaxed)) {
          std::fprintf(stderr,
                       "  [vulkan] present policy=%s swapchain "
                       "minImageCount=%u (requested=%u max=%u)\n",
                       mocktail::graphics::PresentModePolicyName(
                           present_policy),
                       preferred, create_info->minImageCount,
                       capabilities.maxImageCount);
        }
      }
    }
  }
  const std::optional<mocktail::graphics::SwapchainShape> shape =
      mocktail::graphics::SwapchainShape::From(host_info);
  if (shape && MayReuseSwapchain(device)) {
    const VkSwapchainKHR reused =
        Retirement().Reuse(device, create_info->oldSwapchain, *shape);
    if (reused != VK_NULL_HANDLE) {
      *swapchain = reused;
      std::fprintf(stderr,
                   "  [vulkan] reusing the %s swapchain for an identical "
                   "create\n",
                   reused == create_info->oldSwapchain ? "current" : "kept");
      RegisterOverlaySwapchain(device, reused, host_info,
                               converted_to_concurrent);
      observation.SetResult(VK_SUCCESS);
      return VK_SUCCESS;
    }
  }
  const mocktail::graphics::HeldSwapchain held =
      Retirement().TakeForCreate(device, &host_info.oldSwapchain);
  const bool retires_held = held && host_info.oldSwapchain == held.swapchain;
  if (!retires_held) {
    PostSwapchainDestroy(held);
  }
  bool first_attempt = true;
  const VkResult result =
      mocktail::graphics::CreateSwapchainWithPresentModeFallback(
          host_info, disable_fifo ? host_info.presentMode : create_info->presentMode,
          [&](const VkSwapchainCreateInfoKHR& attempt) {
            VkSwapchainCreateInfoKHR info = attempt;
            if (!first_attempt) {
              info.oldSwapchain = VK_NULL_HANDLE;  // Retired by the failure.
            }
            first_attempt = false;
            VkResult created = host_create(device, &info, allocator, swapchain);
            if (created == VK_ERROR_NATIVE_WINDOW_IN_USE_KHR &&
                Teardown().Busy()) {
              std::fprintf(stderr,
                           "  [vulkan] waiting for the old swapchain's "
                           "background destroy to free the window\n");
              Teardown().Drain();
              info.oldSwapchain = VK_NULL_HANDLE;
              created = host_create(device, &info, allocator, swapchain);
            }
            return created;
          });
  if (retires_held) {
    PostSwapchainDestroy(held);  // Retired even when the create failed.
  }
  observation.SetResult(result, device);
  if (result != VK_SUCCESS) {
    Retirement().Retired(create_info->oldSwapchain);
    return result;
  }
  Retirement().Created(*swapchain, create_info->surface,
                       create_info->oldSwapchain, device, shape);
  // TakeForCreate may replace oldSwapchain for the host; WSI retirement
  // must retain the predecessor the guest actually linked.
  auto overlay_info = host_info;
  overlay_info.oldSwapchain = create_info->oldSwapchain;
  RegisterOverlaySwapchain(device, *swapchain, overlay_info,
                           converted_to_concurrent);
  return result;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                      const VkAllocationCallbacks* allocator) {
  if (swapchain == VK_NULL_HANDLE) {
    return;
  }
  if (Retirement().DropReference(swapchain)) {
    return;  // A reused swapchain the game still holds as its new one.
  }
  static const auto record = ResolveProcessFunction<void (*)(
      VkDevice, VkSwapchainKHR, const VkSwapchainCreateInfoKHR*,
      const VkImage*, unsigned)>("mocktail_vr_desktop_swapchain");
  if (record) record(device, swapchain, nullptr, nullptr, 0);
  if (!MayReuseSwapchain(device)) {
    // The generic retirement cache must not retain a Haswell swapchain. Mark
    // it retired so Destroyed returns this object rather than parking it.
    Retirement().Retired(swapchain);
    const auto held = Retirement().Destroyed(device, swapchain, allocator);
    // HeldSwapchain owns a copy of allocation callbacks; never capture the
    // caller's callback structure across a deferred completion notification.
    ObserveDeviceLoss(device, State().text_overlay.DestroySwapchain(
        device, swapchain, [held] { PostSwapchainDestroy(held, true); },
        allocator == nullptr));
    return;
  }
  ObserveDeviceLoss(device, State().text_overlay.DestroySwapchain(device, swapchain));
  const mocktail::graphics::HeldSwapchain now =
      Retirement().Destroyed(device, swapchain, allocator);
  if (!now) {
    return;
  }
  PostSwapchainDestroy(now);
  if (Retirement().Enabled()) {
    return;
  }
  // A healthy driver finishes in a few ms; the slow NVIDIA case takes ~22 s.
  constexpr std::chrono::milliseconds kInlineBudget{100};
  if (!Teardown().WaitIdleFor(kInlineBudget)) {
    Retirement().Enable();
    std::fprintf(stderr,
                 "  [vulkan] vkDestroySwapchainKHR still running after %lld "
                 "ms; destroying old swapchains in the background from now "
                 "on\n",
                 static_cast<long long>(kInlineBudget.count()));
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImageKHR(
    VkDevice device, VkSwapchainKHR swapchain, std::uint64_t timeout,
    VkSemaphore semaphore, VkFence fence, std::uint32_t* image_index) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Acquire>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkAcquireNextImageKHR");
  if (observation.RejectLostDevice(device)) return VK_ERROR_DEVICE_LOST;
  const AdapterCallScope nested_call;
  const PFN_vkAcquireNextImageKHR host_acquire =
      HostDispatchForDevice(device).acquire_next_image;
  if (host_acquire == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkAcquireNextImageKHR", "wait");
  const bool fps_trace = FpsTraceEnabled();
  const std::uint64_t acquire_start_ns = fps_trace ? MonotonicNanos() : 0;
  Scope driver(Area::Acquire);
  const VkResult host_result = host_acquire(
      device, swapchain, timeout, semaphore, fence, image_index);
  driver.Finish();
  if (fps_trace) {
    AcquireWaitTrace().Record(acquire_start_ns);
  }
  if ((host_result == VK_SUCCESS || host_result == VK_SUBOPTIMAL_KHR) && image_index)
    State().text_overlay.NoteAcquire(device, swapchain, *image_index, semaphore, fence);
  NoteAcquireResult(swapchain, host_result, image_index);
  const VkResult result = NormalizeSwapchainResult(host_result);
  NoteSwapchainResult(result, "vkAcquireNextImageKHR");
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAcquireNextImage2KHR(
    VkDevice device, const VkAcquireNextImageInfoKHR* acquire_info,
    std::uint32_t* image_index) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Acquire>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkAcquireNextImage2KHR");
  if (observation.RejectLostDevice(device)) return VK_ERROR_DEVICE_LOST;
  const AdapterCallScope nested_call;
  const PFN_vkAcquireNextImage2KHR host_acquire =
      HostDispatchForDevice(device).acquire_next_image2;
  if (host_acquire == nullptr || acquire_info == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkAcquireNextImage2KHR", "wait");
  Scope driver(Area::Acquire);
  const VkResult host_result =
      host_acquire(device, acquire_info, image_index);
  driver.Finish();
  if ((host_result == VK_SUCCESS || host_result == VK_SUBOPTIMAL_KHR) && image_index)
    State().text_overlay.NoteAcquire(device, acquire_info->swapchain, *image_index,
                                    acquire_info->semaphore, acquire_info->fence);
  NoteAcquireResult(acquire_info->swapchain, host_result, image_index);
  const VkResult result = NormalizeSwapchainResult(host_result);
  NoteSwapchainResult(result, "vkAcquireNextImage2KHR");
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitForFences(
    VkDevice device, std::uint32_t fence_count, const VkFence* fences,
    VkBool32 wait_all, std::uint64_t timeout) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Fence>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkWaitForFences");
  const PFN_vkWaitForFences host_wait =
      HostDispatchForDevice(device).wait_for_fences;
  if (host_wait == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkWaitForFences", "wait");
  const bool fps_trace = FpsTraceEnabled();
  const std::uint64_t fence_start_ns = fps_trace ? MonotonicNanos() : 0;
  Scope driver(Area::Fence);
  const VkResult result =
      host_wait(device, fence_count, fences, wait_all, timeout);
  driver.Finish();
  if (fps_trace) {
    FenceWaitTrace().Record(fence_start_ns);
  }
  if (result == VK_SUCCESS && fences != nullptr) {
    // A successful wait-any establishes completion only for signalled fences.
    const auto status = reinterpret_cast<PFN_vkGetFenceStatus>(
        HostDeviceProc(device, "vkGetFenceStatus"));
    auto guard = State().etc2.LockGpuReadSubmissions(device);
    if (wait_all || fence_count == 1) {
      if (guard.owns_lock()) {
        for (std::uint32_t i = 0; i < fence_count; ++i)
          State().etc2.CompleteGpuReadFence(device, fences[i]);
        guard.unlock();
      }
      for (std::uint32_t i = 0; i < fence_count; ++i)
        State().text_overlay.NoteAcquireFence(device, fences[i], true);
    } else if (status) {
      std::vector<VkFence> completed;
      for (std::uint32_t i = 0; i < fence_count; ++i) {
        if (status(device, fences[i]) != VK_SUCCESS) continue;
        if (guard.owns_lock()) State().etc2.CompleteGpuReadFence(device, fences[i]);
        completed.push_back(fences[i]);
      }
      if (guard.owns_lock()) guard.unlock();
      for (VkFence fence : completed)
        State().text_overlay.NoteAcquireFence(device, fence, true);
    }
  }
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetFenceStatus(VkDevice device, VkFence fence) {
  const auto host = reinterpret_cast<PFN_vkGetFenceStatus>(
      HostDeviceProc(device, "vkGetFenceStatus"));
  const VkResult result = host ? host(device, fence) : VK_ERROR_INITIALIZATION_FAILED;
  if (result == VK_SUCCESS) {
    auto guard = State().etc2.LockGpuReadSubmissions(device);
    if (guard.owns_lock()) {
      State().etc2.CompleteGpuReadFence(device, fence);
      guard.unlock();
    }
    State().text_overlay.NoteAcquireFence(device, fence, true);
  }
  ObserveDeviceLoss(device, result);
  return result;
}

VKAPI_ATTR void VKAPI_CALL vkDestroySemaphore(
    VkDevice device, VkSemaphore semaphore, const VkAllocationCallbacks* allocator) {
  const auto host = reinterpret_cast<PFN_vkDestroySemaphore>(
      HostDeviceProc(device, "vkDestroySemaphore"));
  if (!host) return;
  State().text_overlay.NoteSemaphoreDestroyed(device, semaphore);
  host(device, semaphore, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyFence(
    VkDevice device, VkFence fence, const VkAllocationCallbacks* allocator) {
  const auto host = reinterpret_cast<PFN_vkDestroyFence>(
      HostDeviceProc(device, "vkDestroyFence"));
  if (!host) return;
  {
    auto guard = State().etc2.LockGpuReadSubmissions(device);
    // Vulkan requires pending fence uses to complete before destruction.
    if (guard.owns_lock()) State().etc2.CompleteGpuReadFence(device, fence);
  }
  State().text_overlay.NoteAcquireFence(device, fence, false);
  host(device, fence, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetFences(
    VkDevice device, std::uint32_t fence_count, const VkFence* fences) {
  VulkanCallObservation observation("vkResetFences");
  const PFN_vkResetFences host_reset =
      HostDispatchForDevice(device).reset_fences;
  if (host_reset == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  auto guard = State().etc2.LockGpuReadSubmissions(device);
  const VkResult result = host_reset(device, fence_count, fences);
  if (result == VK_SUCCESS && guard.owns_lock() && fences)
    for (std::uint32_t i = 0; i < fence_count; ++i)
      State().etc2.CompleteGpuReadFence(device, fences[i]);
  if (guard.owns_lock()) guard.unlock();
  if (result == VK_SUCCESS && fences)
    for (std::uint32_t i = 0; i < fence_count; ++i)
      State().text_overlay.NoteAcquireFence(device, fences[i], false);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandPool(
    VkDevice device, VkCommandPool command_pool,
    VkCommandPoolResetFlags flags) {
  VulkanCallObservation observation("vkResetCommandPool");
  const PFN_vkResetCommandPool host_reset =
      HostDispatchForDevice(device).reset_command_pool;
  if (host_reset == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_reset(device, command_pool, flags);
  if (result == VK_SUCCESS) ReleaseEtc2PoolCommandBuffers(device, command_pool);
  static const auto note = ResolveProcessFunction<void (*)(VkCommandPool)>(
      "mocktail_vr_xr_reset_pool");
  if (result == VK_SUCCESS && note)
    note(command_pool);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetQueryPoolResults(
    VkDevice device, VkQueryPool query_pool, std::uint32_t first_query,
    std::uint32_t query_count, std::size_t data_size, void* data,
    VkDeviceSize stride, VkQueryResultFlags flags) {
  VulkanCallObservation observation("vkGetQueryPoolResults");
  const PFN_vkGetQueryPoolResults host_get_results =
      HostDispatchForDevice(device).get_query_pool_results;
  if (host_get_results == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_get_results(device, query_pool, first_query,
                                           query_count, data_size, data,
                                           stride, flags);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkAllocateCommandBuffers(
    VkDevice device, const VkCommandBufferAllocateInfo* allocate_info,
    VkCommandBuffer* command_buffers) {
  VulkanCallObservation observation("vkAllocateCommandBuffers");
  const PFN_vkAllocateCommandBuffers host_allocate =
      HostDispatchForDevice(device).allocate_command_buffers;
  if (host_allocate == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result =
      host_allocate(device, allocate_info, command_buffers);
  if (result == VK_SUCCESS && allocate_info != nullptr &&
      command_buffers != nullptr) {
    RegisterHostCommandBuffers(device, allocate_info->commandPool,
                               allocate_info->commandBufferCount,
                               command_buffers);
    static const auto note = ResolveProcessFunction<void (*)(
        VkDevice, VkCommandPool, unsigned, const VkCommandBuffer *)>(
        "mocktail_vr_xr_command_buffers");
    if (note)
      note(device, allocate_info->commandPool,
           allocate_info->commandBufferCount, command_buffers);
  }
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR void VKAPI_CALL vkFreeCommandBuffers(
    VkDevice device, VkCommandPool command_pool,
    std::uint32_t command_buffer_count,
    const VkCommandBuffer* command_buffers) {
  VulkanCallObservation observation("vkFreeCommandBuffers");
  const PFN_vkFreeCommandBuffers host_free =
      HostDispatchForDevice(device).free_command_buffers;
  if (host_free == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return;
  }
  if (command_buffers != nullptr) {
    for (std::uint32_t index = 0; index < command_buffer_count; ++index) {
      State().etc2.ReleaseCommandBuffer(command_buffers[index]);
      State().native_layouts.Reset(command_buffers[index]);
    }
  }
  static const auto note = ResolveProcessFunction<void (*)(
      VkDevice, VkCommandPool, unsigned, const VkCommandBuffer *)>(
      "mocktail_vr_xr_command_buffers");
  if (note)
    note(device, VK_NULL_HANDLE, command_buffer_count, command_buffers);
  host_free(device, command_pool, command_buffer_count, command_buffers);
  RemoveHostCommandBuffers(device, command_pool, command_buffer_count,
                           command_buffers);
  observation.SetResult(VK_SUCCESS);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyCommandPool(
    VkDevice device, VkCommandPool command_pool,
    const VkAllocationCallbacks* allocator) {
  VulkanCallObservation observation("vkDestroyCommandPool");
  const PFN_vkDestroyCommandPool host_destroy =
      HostDispatchForDevice(device).destroy_command_pool;
  if (host_destroy == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return;
  }
  ReleaseEtc2PoolCommandBuffers(device, command_pool);
  static const auto note =
      ResolveProcessFunction<void (*)(VkDevice, VkCommandPool, unsigned)>(
          "mocktail_vr_xr_command_pool");
  if (note)
    note(device, command_pool, UINT32_MAX);
  host_destroy(device, command_pool, allocator);
  RemoveHostCommandPoolBindings(device, command_pool);
  observation.SetResult(VK_SUCCESS);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBeginCommandBuffer(
    VkCommandBuffer command_buffer,
    const VkCommandBufferBeginInfo* begin_info) {
  VulkanCallObservation observation("vkBeginCommandBuffer");
  const PFN_vkBeginCommandBuffer host_begin =
      HostDispatchForCommandBuffer(command_buffer).begin_command_buffer;
  if (host_begin == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_begin(command_buffer, begin_info);
  if (result == VK_SUCCESS) {
    State().etc2.BeginCommandBuffer(
        HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
        begin_info ? begin_info->flags : VkCommandBufferUsageFlags{0});
    State().native_layouts.Reset(command_buffer);
  }
  static const auto note = ResolveProcessFunction<void (*)(VkCommandBuffer)>(
      "mocktail_vr_xr_reset_command");
  if (result == VK_SUCCESS && note)
    note(command_buffer);
  observation.SetResult(result, HostDispatchForCommandBuffer(command_buffer).device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL
vkEndCommandBuffer(VkCommandBuffer command_buffer) {
  VulkanCallObservation observation("vkEndCommandBuffer");
  const PFN_vkEndCommandBuffer host_end =
      HostDispatchForCommandBuffer(command_buffer).end_command_buffer;
  if (host_end == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_end(command_buffer);
  observation.SetResult(result, HostDispatchForCommandBuffer(command_buffer).device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkResetCommandBuffer(
    VkCommandBuffer command_buffer, VkCommandBufferResetFlags flags) {
  VulkanCallObservation observation("vkResetCommandBuffer");
  const PFN_vkResetCommandBuffer host_reset =
      HostDispatchForCommandBuffer(command_buffer).reset_command_buffer;
  if (host_reset == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_reset(command_buffer, flags);
  if (result == VK_SUCCESS) {
    State().etc2.ReleaseCommandBuffer(command_buffer);
    State().native_layouts.Reset(command_buffer);
  }
  static const auto note = ResolveProcessFunction<void (*)(VkCommandBuffer)>(
      "mocktail_vr_xr_reset_command");
  if (result == VK_SUCCESS && note)
    note(command_buffer);
  observation.SetResult(result, HostDispatchForCommandBuffer(command_buffer).device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphores(
    VkDevice device, const VkSemaphoreWaitInfo* wait_info,
    std::uint64_t timeout) {
  VulkanCallObservation observation("vkWaitSemaphores");
  const PFN_vkWaitSemaphores host_wait =
      HostDispatchForDevice(device).wait_semaphores;
  return WaitForSemaphoresObserved("vkWaitSemaphores", host_wait, device,
                                   wait_info, timeout, &observation);
}

VKAPI_ATTR VkResult VKAPI_CALL vkWaitSemaphoresKHR(
    VkDevice device, const VkSemaphoreWaitInfo* wait_info,
    std::uint64_t timeout) {
  VulkanCallObservation observation("vkWaitSemaphoresKHR");
  const PFN_vkWaitSemaphoresKHR host_wait =
      HostDispatchForDevice(device).wait_semaphores_khr;
  return WaitForSemaphoresObserved(
      "vkWaitSemaphoresKHR", reinterpret_cast<PFN_vkWaitSemaphores>(host_wait),
      device, wait_info, timeout, &observation);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo* submits,
    VkFence fence) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Submit>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkQueueSubmit");
  if (observation.RejectLostDevice(HostDispatchForQueue(queue).device))
    return VK_ERROR_DEVICE_LOST;
  const PFN_vkQueueSubmit host_submit =
      HostDispatchForQueue(queue).queue_submit;
  if (host_submit == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkQueueSubmit", "submit");
  scope.Arg("submits", submit_count);
  Scope preparation(Area::Prepare);
  FinishEtc2Encoder(queue);
  const VkDevice device = HostDispatchForQueue(queue).device;
  VkResult prepare_status = VK_SUCCESS;
  auto staging_guard = mocktail::graphics::detail::WaitForStagingSubmit(
      State().etc2, device, submit_count, submits, &prepare_status);
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  SubmitScratchLease<VkSubmitInfo> scratch;
  std::vector<VkCommandBuffer> staging_commands;
  const VkSubmitInfo* prepared = PrepareEtc2Submit(
      State().etc2, queue, submit_count, submits, scratch,
      false, &prepare_status, nullptr, &staging_commands);
  VkFence host_fence = fence;
  if (prepare_status == VK_SUCCESS && !staging_commands.empty())
    prepare_status = State().etc2.CreateGpuReadFence(device, fence, &host_fence);
  preparation.Finish();
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  const VkResult result = State().native_layouts.Forward(
      device, submit_count, prepared, [&](const VkSubmitInfo* native) {
        return State().text_overlay.QueueSubmit(
            queue, submit_count, native, host_fence, LockedHostSubmit, fence);
      });
  State().etc2.NoteGpuReadSubmission(device, staging_commands, fence,
                                     host_fence, result);
  ObserveDeviceLoss(device, result);
  if (result == VK_SUCCESS)
    NoteVrSubmitted(queue, submit_count, prepared);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo2* submits,
    VkFence fence) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Submit>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkQueueSubmit2");
  if (observation.RejectLostDevice(HostDispatchForQueue(queue).device))
    return VK_ERROR_DEVICE_LOST;
  const PFN_vkQueueSubmit2 host_submit =
      HostDispatchForQueue(queue).queue_submit2;
  if (host_submit == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkQueueSubmit2", "submit");
  scope.Arg("submits", submit_count);
  Scope preparation(Area::Prepare);
  FinishEtc2Encoder(queue);
  const VkDevice device = HostDispatchForQueue(queue).device;
  VkResult prepare_status = VK_SUCCESS;
  auto staging_guard = mocktail::graphics::detail::WaitForStagingSubmit(
      State().etc2, device, submit_count, submits, &prepare_status);
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  SubmitScratchLease<VkSubmitInfo2> scratch;
  std::vector<VkCommandBuffer> staging_commands;
  const VkSubmitInfo2* prepared = PrepareEtc2Submit(
      State().etc2, queue, submit_count, submits, scratch,
      false, &prepare_status, nullptr, &staging_commands);
  VkFence host_fence = fence;
  if (prepare_status == VK_SUCCESS && !staging_commands.empty())
    prepare_status = State().etc2.CreateGpuReadFence(device, fence, &host_fence);
  preparation.Finish();
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  const VkResult result = State().native_layouts.Forward(
      device, submit_count, prepared, [&](const VkSubmitInfo2* native) {
        return State().text_overlay.QueueSubmit2(
            queue, submit_count, native, host_fence, LockedHostSubmit2, fence);
      });
  State().etc2.NoteGpuReadSubmission(device, staging_commands, fence,
                                     host_fence, result);
  if (result == VK_SUCCESS)
    NoteVrSubmitted2(queue, submit_count, prepared);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueSubmit2KHR(
    VkQueue queue, std::uint32_t submit_count, const VkSubmitInfo2* submits,
    VkFence fence) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Submit>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkQueueSubmit2KHR");
  if (observation.RejectLostDevice(HostDispatchForQueue(queue).device))
    return VK_ERROR_DEVICE_LOST;
  const PFN_vkQueueSubmit2KHR host_submit =
      HostDispatchForQueue(queue).queue_submit2_khr;
  if (host_submit == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkQueueSubmit2KHR", "submit");
  scope.Arg("submits", submit_count);
  Scope preparation(Area::Prepare);
  FinishEtc2Encoder(queue);
  const VkDevice device = HostDispatchForQueue(queue).device;
  VkResult prepare_status = VK_SUCCESS;
  auto staging_guard = mocktail::graphics::detail::WaitForStagingSubmit(
      State().etc2, device, submit_count, submits, &prepare_status);
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  SubmitScratchLease<VkSubmitInfo2> scratch;
  std::vector<VkCommandBuffer> staging_commands;
  const VkSubmitInfo2* prepared = PrepareEtc2Submit(
      State().etc2, queue, submit_count, submits, scratch,
      false, &prepare_status, nullptr, &staging_commands);
  VkFence host_fence = fence;
  if (prepare_status == VK_SUCCESS && !staging_commands.empty())
    prepare_status = State().etc2.CreateGpuReadFence(device, fence, &host_fence);
  preparation.Finish();
  if (prepare_status != VK_SUCCESS) {
    observation.SetResult(prepare_status, device);
    return prepare_status;
  }
  const VkResult result = State().native_layouts.Forward(
      device, submit_count, prepared, [&](const VkSubmitInfo2* native) {
        return State().text_overlay.QueueSubmit2(
            queue, submit_count, native, host_fence, LockedHostSubmit2KHR, fence);
      });
  State().etc2.NoteGpuReadSubmission(device, staging_commands, fence,
                                     host_fence, result);
  if (result == VK_SUCCESS)
    NoteVrSubmitted2(queue, submit_count, prepared);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueBindSparse(
    VkQueue queue, std::uint32_t bind_info_count,
    const VkBindSparseInfo* bind_info, VkFence fence) {
  VulkanCallObservation observation("vkQueueBindSparse");
  if (observation.RejectLostDevice(HostDispatchForQueue(queue).device))
    return VK_ERROR_DEVICE_LOST;
  const PFN_vkQueueBindSparse host_bind =
      HostDispatchForQueue(queue).queue_bind_sparse;
  if (host_bind == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = State().text_overlay.QueueBindSparse(
      queue, bind_info_count, bind_info, fence, LockedHostBindSparse);
  observation.SetResult(result, HostDispatchForQueue(queue).device);
  return result;
}

// Poll under the same fence-generation lock used by submits and reset.
// Do not infer completion on other queues or of WSI presentation waits.
static void CollectEtc2AfterIdle(VkDevice device) {
  auto guard = State().etc2.LockGpuReadSubmissions(device);
  if (!guard.owns_lock()) return;
  const VkResult collected = State().etc2.CollectCompletedGpuReads(device);
  guard.unlock();
  ObserveDeviceLoss(device, collected);
}

VKAPI_ATTR VkResult VKAPI_CALL vkQueueWaitIdle(VkQueue queue) {
  VulkanCallObservation observation("vkQueueWaitIdle");
  const PFN_vkQueueWaitIdle host_wait =
      HostDispatchForQueue(queue).queue_wait_idle;
  if (host_wait == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkQueueWaitIdle", "wait");
  const bool fps_trace = FpsTraceEnabled();
  const std::uint64_t idle_start_ns = fps_trace ? MonotonicNanos() : 0;
  const VkResult result =
      State().text_overlay.QueueWaitIdle(queue, LockedHostQueueWaitIdle);
  if (fps_trace) {
    QueueIdleWaitTrace().Record(idle_start_ns);
  }
  const VkDevice device = HostDispatchForQueue(queue).device;
  if (result == VK_SUCCESS) CollectEtc2AfterIdle(device);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkDeviceWaitIdle(VkDevice device) {
  VulkanCallObservation observation("vkDeviceWaitIdle");
  const PFN_vkDeviceWaitIdle host_wait =
      HostDispatchForDevice(device).device_wait_idle;
  if (host_wait == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkDeviceWaitIdle", "wait");
  const VkResult result =
      State().text_overlay.DeviceWaitIdle(device, LockedHostDeviceWaitIdle);
  if (result == VK_SUCCESS) CollectEtc2AfterIdle(device);
  observation.SetResult(result, device);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physical_device, VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR* capabilities) {
  PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR host_capabilities = nullptr;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    host_capabilities = state.host_surface_capabilities;
  }
  if (host_capabilities == nullptr || capabilities == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result =
      host_capabilities(physical_device, surface, capabilities);
  if (result != VK_SUCCESS ||
      (capabilities->currentExtent.width != UINT32_MAX &&
       capabilities->currentExtent.height != UINT32_MAX)) {
    return result;
  }

  static const WindowDimensionFn window_width =
      ResolveProcessFunction<WindowDimensionFn>("mocktail_window_width");
  static const WindowDimensionFn window_height =
      ResolveProcessFunction<WindowDimensionFn>("mocktail_window_height");
  if (window_width == nullptr || window_height == nullptr) {
    return result;
  }
  const int width = window_width();
  const int height = window_height();
  if (width <= 0 || height <= 0) {
    return result;
  }
  capabilities->currentExtent.width = std::clamp(
      static_cast<std::uint32_t>(width), capabilities->minImageExtent.width,
      capabilities->maxImageExtent.width);
  capabilities->currentExtent.height = std::clamp(
      static_cast<std::uint32_t>(height), capabilities->minImageExtent.height,
      capabilities->maxImageExtent.height);

  AdapterState& state = State();
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.extent_translation_logged) {
    state.extent_translation_logged = true;
    std::fprintf(
        stderr, "  [vulkan] Android currentExtent translated to %ux%u\n",
        capabilities->currentExtent.width, capabilities->currentExtent.height);
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physical_device, VkSurfaceKHR surface,
    std::uint32_t* present_mode_count, VkPresentModeKHR* present_modes) {
  if (present_mode_count == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  PFN_vkGetPhysicalDeviceSurfacePresentModesKHR host_query = nullptr;
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    host_query = state.host_surface_present_modes;
  }
  if (host_query == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::uint32_t host_count = 0;
  VkResult result = host_query(physical_device, surface, &host_count, nullptr);
  if (result != VK_SUCCESS) {
    return result;
  }
  std::vector<VkPresentModeKHR> host_modes(host_count);
  if (host_count != 0) {
    result =
        host_query(physical_device, surface, &host_count, host_modes.data());
    if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
      return result;
    }
    host_modes.resize(host_count);
  }
  const mocktail::graphics::PresentModePolicy policy = mocktail::graphics::CachedPresentModePolicy();
  const bool disable_fifo = mocktail::graphics::HaswellFifoDisabled();
  const std::vector<VkPresentModeKHR> visible =
      mocktail::graphics::FilterPresentModes(policy, host_modes, disable_fifo);
  if (disable_fifo && visible.empty()) {
    *present_mode_count = 0;
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  {
    AdapterState& state = State();
    std::lock_guard<std::mutex> lock(state.mutex);
    if (!state.present_policy_logged) {
      state.present_policy_logged = true;
      std::fprintf(stderr, "  [vulkan] present policy=%s modes=%zu\n",
                   mocktail::graphics::PresentModePolicyName(policy),
                   visible.size());
    }
  }
  if (present_modes == nullptr) {
    *present_mode_count = static_cast<std::uint32_t>(visible.size());
    return VK_SUCCESS;
  }
  const std::uint32_t capacity = *present_mode_count;
  const std::uint32_t copied =
      std::min(capacity, static_cast<std::uint32_t>(visible.size()));
  std::copy_n(visible.begin(), copied, present_modes);
  *present_mode_count = copied;
  return copied < visible.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* present_info) {
  auto* telemetry = mocktail::telemetry::AdapterCounters();
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Present, 1>
      telemetry_present(telemetry);
  mocktail::profile::PresentBoundary();
  Scope adapter(Area::Adapter);
  VulkanCallObservation observation("vkQueuePresentKHR(adapter)");
  const AdapterCallScope nested_call;
  AdapterState& state = State();
  const auto& dispatch = HostDispatchForQueue(queue);
  if (observation.RejectLostDevice(dispatch.device)) {
    if (present_info != nullptr && present_info->pResults != nullptr) {
      std::fill_n(present_info->pResults, present_info->swapchainCount,
                  VK_ERROR_DEVICE_LOST);
    }
    return VK_ERROR_DEVICE_LOST;
  }
  const PFN_vkQueuePresentKHR host_present = dispatch.queue_present;
  const NotePresentFn note_present =
      state.note_present.load(std::memory_order_acquire);
  if (host_present == nullptr) {
    observation.SetResult(VK_ERROR_INITIALIZATION_FAILED);
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (present_info != nullptr && present_info->swapchainCount > 0) {
    Scope pacing(Area::Pacing);
    mocktail::graphics::PaceHostFrame();
  }
  mocktail::graphics::ChromeTraceWriter* const trace =
      mocktail::graphics::ActiveProfileTrace();
  mocktail::graphics::TraceScope scope(trace, "vkQueuePresentKHR", "present");
  if (auto* frames = mocktail::graphics::ActiveFrameTrace()) {
    Scope recording(Area::Recorder);
    RecordProfiledFrame(frames, mocktail::graphics::TraceClockNanos(),
                        trace != nullptr);
  }
  static const auto mirror = ResolveProcessFunction<VkResult (*)(
      VkQueue, const VkPresentInfoKHR*, VkSemaphore*)>(
      "mocktail_vr_desktop_present");
  VkPresentInfoKHR mirrored{};
  VkSemaphore mirror_ready = VK_NULL_HANDLE;
  if (mirror && present_info) {
    const VkResult mirror_result = mirror(queue, present_info, &mirror_ready);
    if (mirror_result < 0) {
      observation.SetResult(mirror_result, HostDispatchForQueue(queue).device);
      return mirror_result;
    }
    if (mirror_result == VK_SUCCESS) {
      // The blit consumed the guest's waits and signals mirror_ready.
      mirrored = *present_info;
      mirrored.waitSemaphoreCount = 1;
      mirrored.pWaitSemaphores = &mirror_ready;
      present_info = &mirrored;
    }
  }
  const auto telemetry_start =
      telemetry && telemetry->active.load(std::memory_order_relaxed) &&
          present_info && present_info->swapchainCount > 0
          ? mocktail::telemetry::Clock() : 0;
  const VkResult result = state.text_overlay.QueuePresent(
      queue, present_info, ObservedHostQueuePresent);
  if (telemetry_start)
    mocktail::telemetry::RecordPresent(
        telemetry, telemetry_start,
        result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR,
        result == VK_SUBOPTIMAL_KHR);
  scope.Arg("result", result);
  if (present_info != nullptr) {
    for (std::uint32_t index = 0; index < present_info->swapchainCount;
         ++index) {
      const VkSwapchainKHR presented = present_info->pSwapchains[index];
      const auto chain_result = present_info->pResults ? present_info->pResults[index] : result;
      if ((result == VK_SUCCESS || result == VK_SUBOPTIMAL_KHR) &&
          (chain_result == VK_SUCCESS || chain_result == VK_SUBOPTIMAL_KHR)) {
        Retirement().NotePresented(presented, present_info->pImageIndices[index]);
      }
      ObserveDeviceLoss(HostDispatchForQueue(queue).device, chain_result);
      Retirement().NoteResult(presented, chain_result);
    }
  }
  const VkResult normalized_result = NormalizeSwapchainResult(result);
  NoteSwapchainResult(normalized_result, "vkQueuePresentKHR");
  if (normalized_result == VK_SUCCESS && note_present != nullptr) {
    note_present();
  }
  if (present_info != nullptr && present_info->pResults != nullptr) {
    for (std::uint32_t index = 0; index < present_info->swapchainCount;
         ++index) {
      present_info->pResults[index] =
          NormalizeSwapchainResult(present_info->pResults[index]);
    }
  }
  observation.SetResult(normalized_result, HostDispatchForQueue(queue).device);
  return normalized_result;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures(
    VkPhysicalDevice physical_device, VkPhysicalDeviceFeatures* features) {
  const auto host = HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceFeatures>(
      "vkGetPhysicalDeviceFeatures", nullptr);
  if (host == nullptr || features == nullptr) {
    return;
  }
  host(physical_device, features);
  if (Etc2EmulatedPhysicalDevice(physical_device) &&
      mocktail::graphics::Etc2SupportAdvertised()) {
    features->textureCompressionETC2 = VK_TRUE;
  }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFeatures2(
    VkPhysicalDevice physical_device, VkPhysicalDeviceFeatures2* features) {
  const auto host = HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceFeatures2>(
      "vkGetPhysicalDeviceFeatures2", "vkGetPhysicalDeviceFeatures2KHR");
  if (host == nullptr || features == nullptr) {
    return;
  }
  host(physical_device, features);
  if (Etc2EmulatedPhysicalDevice(physical_device) &&
      mocktail::graphics::Etc2SupportAdvertised()) {
    features->features.textureCompressionETC2 = VK_TRUE;
  }
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties(
    VkPhysicalDevice physical_device, VkFormat format,
    VkFormatProperties* properties) {
  const auto host =
      HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceFormatProperties>(
          "vkGetPhysicalDeviceFormatProperties", nullptr);
  if (host == nullptr || properties == nullptr) {
    return;
  }
  mocktail::graphics::Etc2EmulatedFormat mapped;
  if (!mocktail::graphics::LookupEmulatedEtc2Format(format, &mapped) ||
      !Etc2EmulatedPhysicalDevice(physical_device)) {
    host(physical_device, format, properties);
    return;
  }
  host(physical_device, mapped.host_format, properties);
  properties->linearTilingFeatures = 0;
  properties->optimalTilingFeatures =
      mocktail::graphics::EmulatedEtc2FormatFeatures(
          properties->optimalTilingFeatures);
  properties->bufferFeatures = 0;
}

VKAPI_ATTR void VKAPI_CALL vkGetPhysicalDeviceFormatProperties2(
    VkPhysicalDevice physical_device, VkFormat format,
    VkFormatProperties2* properties) {
  const auto host =
      HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceFormatProperties2>(
          "vkGetPhysicalDeviceFormatProperties2",
          "vkGetPhysicalDeviceFormatProperties2KHR");
  if (host == nullptr || properties == nullptr) {
    return;
  }
  mocktail::graphics::Etc2EmulatedFormat mapped;
  if (!mocktail::graphics::LookupEmulatedEtc2Format(format, &mapped) ||
      !Etc2EmulatedPhysicalDevice(physical_device)) {
    host(physical_device, format, properties);
    return;
  }
  host(physical_device, mapped.host_format, properties);
  VkFormatProperties& base = properties->formatProperties;
  base.linearTilingFeatures = 0;
  base.optimalTilingFeatures =
      mocktail::graphics::EmulatedEtc2FormatFeatures(base.optimalTilingFeatures);
  base.bufferFeatures = 0;
  if (auto* extended = const_cast<VkFormatProperties3*>(
          reinterpret_cast<const VkFormatProperties3*>(FindFeature(
              properties->pNext, VK_STRUCTURE_TYPE_FORMAT_PROPERTIES_3)));
      extended != nullptr) {
    extended->linearTilingFeatures = 0;
    extended->optimalTilingFeatures =
        mocktail::graphics::EmulatedEtc2FormatFeatures(
            static_cast<VkFormatFeatureFlags>(
                extended->optimalTilingFeatures));
    extended->bufferFeatures = 0;
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties(
    VkPhysicalDevice physical_device, VkFormat format, VkImageType type,
    VkImageTiling tiling, VkImageUsageFlags usage, VkImageCreateFlags flags,
    VkImageFormatProperties* properties) {
  const auto host =
      HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceImageFormatProperties>(
          "vkGetPhysicalDeviceImageFormatProperties", nullptr);
  if (host == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::Etc2EmulatedFormat mapped;
  if (!mocktail::graphics::LookupEmulatedEtc2Format(format, &mapped) ||
      !Etc2EmulatedPhysicalDevice(physical_device)) {
    return host(physical_device, format, type, tiling, usage, flags,
                properties);
  }
  if (tiling != VK_IMAGE_TILING_OPTIMAL || type != VK_IMAGE_TYPE_2D) {
    return VK_ERROR_FORMAT_NOT_SUPPORTED;
  }
  return host(physical_device, mapped.host_format, type, tiling, usage,
              flags & ~static_cast<VkImageCreateFlags>(
                          VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT),
              properties);
}

VKAPI_ATTR VkResult VKAPI_CALL vkGetPhysicalDeviceImageFormatProperties2(
    VkPhysicalDevice physical_device,
    const VkPhysicalDeviceImageFormatInfo2* info,
    VkImageFormatProperties2* properties) {
  const auto host =
      HostPhysicalDeviceProc<PFN_vkGetPhysicalDeviceImageFormatProperties2>(
          "vkGetPhysicalDeviceImageFormatProperties2",
          "vkGetPhysicalDeviceImageFormatProperties2KHR");
  if (host == nullptr || info == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  mocktail::graphics::Etc2EmulatedFormat mapped;
  if (!mocktail::graphics::LookupEmulatedEtc2Format(info->format, &mapped) ||
      !Etc2EmulatedPhysicalDevice(physical_device)) {
    return host(physical_device, info, properties);
  }
  if (info->tiling != VK_IMAGE_TILING_OPTIMAL ||
      info->type != VK_IMAGE_TYPE_2D) {
    return VK_ERROR_FORMAT_NOT_SUPPORTED;
  }
  VkPhysicalDeviceImageFormatInfo2 host_info = *info;
  host_info.format = mapped.host_format;
  host_info.flags &= ~static_cast<VkImageCreateFlags>(
      VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT);
  return host(physical_device, &host_info, properties);
}

// ---- VR backend resource provenance wrappers -------------------------------
// Thin pass-throughs to the host dispatch with optional notifications for the
// experimental OpenXR backend. Creation/destruction calls are rare; the only
// per-frame entry (vkCmdBeginRenderPass) costs one atomic load and stops
// doing work once both eye bindings are established.

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImage(
    VkDevice device, const VkImageCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkImage* image) {
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkCreateImage", "memory");
  const VkResult result =
      State().etc2.CreateImage(device, create_info, allocator, image);
  if (result == VK_SUCCESS && image && create_info)
    State().native_layouts.Created(device, *image, *create_info);
  const auto record = State().vr_record_image.load(std::memory_order_acquire);
  if (result == VK_SUCCESS && record != nullptr && image != nullptr) {
    record(device, *image, create_info);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImage(
    VkDevice device, VkImage image, const VkAllocationCallbacks* allocator) {
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkDestroyImage", "memory");
  const auto note = State().vr_note_destroy_image.load(std::memory_order_acquire);
  if (note != nullptr && image != VK_NULL_HANDLE) {
    note(image);
  }
  State().native_layouts.Destroyed(device, image);
  State().etc2.DestroyImage(device, image, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateImageView(
    VkDevice device, const VkImageViewCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkImageView* view) {
  const VkResult result =
      State().etc2.CreateImageView(device, create_info, allocator, view);
  const auto record =
      State().vr_record_image_view.load(std::memory_order_acquire);
  if (result == VK_SUCCESS && record != nullptr && create_info != nullptr &&
      view != nullptr) {
    record(*view, create_info->image);
  }
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateSampler(
    VkDevice device, const VkSamplerCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkSampler* sampler) {
  return State().etc2.CreateSampler(device, create_info, allocator, sampler);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers(
    VkCommandBuffer command_buffer, std::uint32_t first_binding,
    std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_vertex_buffers &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            count, buffers, offsets)) {
    dispatch.cmd_bind_vertex_buffers(command_buffer, first_binding, count, buffers, offsets);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers2(
    VkCommandBuffer command_buffer, std::uint32_t first_binding,
    std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets,
    const VkDeviceSize* sizes, const VkDeviceSize* strides) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_vertex_buffers2 &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            count, buffers, offsets, sizes)) {
    dispatch.cmd_bind_vertex_buffers2(command_buffer, first_binding, count, buffers, offsets, sizes, strides);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindVertexBuffers2EXT(
    VkCommandBuffer command_buffer, std::uint32_t first_binding,
    std::uint32_t count, const VkBuffer* buffers, const VkDeviceSize* offsets,
    const VkDeviceSize* sizes, const VkDeviceSize* strides) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_vertex_buffers2_ext &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            count, buffers, offsets, sizes)) {
    dispatch.cmd_bind_vertex_buffers2_ext(command_buffer, first_binding, count, buffers, offsets, sizes, strides);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer(
    VkCommandBuffer command_buffer, VkBuffer buffer, VkDeviceSize offset,
    VkIndexType index_type) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_index_buffer &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            1, &buffer, &offset)) {
    dispatch.cmd_bind_index_buffer(command_buffer, buffer, offset, index_type);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer2(
    VkCommandBuffer command_buffer, VkBuffer buffer, VkDeviceSize offset,
    VkDeviceSize size, VkIndexType index_type) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_index_buffer2 &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            1, &buffer, &offset, &size)) {
    dispatch.cmd_bind_index_buffer2(command_buffer, buffer, offset, size, index_type);
  }
}

VKAPI_ATTR void VKAPI_CALL vkCmdBindIndexBuffer2KHR(
    VkCommandBuffer command_buffer, VkBuffer buffer, VkDeviceSize offset,
    VkDeviceSize size, VkIndexType index_type) {
  const auto& dispatch = HostDispatchForCommandBuffer(command_buffer);
  if (dispatch.cmd_bind_index_buffer2_khr &&
      State().etc2.ValidateGeometryBindings(dispatch.device, command_buffer,
                                            1, &buffer, &offset, &size)) {
    dispatch.cmd_bind_index_buffer2_khr(command_buffer, buffer, offset, size, index_type);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateBuffer(
    VkDevice device, const VkBufferCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkBuffer* buffer) {
  return State().etc2.CreateBuffer(device, info, allocator, buffer);
}

// Allocation bounds and memory properties are needed even without tracing.
VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(
    VkDevice device, const VkMemoryAllocateInfo* allocate_info,
    const VkAllocationCallbacks* allocator, VkDeviceMemory* memory) {
  return TrackedAllocateMemory(device, allocate_info, allocator, memory);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory(VkDevice device,
                                                  VkBuffer buffer,
                                                  VkDeviceMemory memory,
                                                  VkDeviceSize offset) {
  return State().etc2.BindBufferMemory(device, buffer, memory, offset);
}

VKAPI_ATTR VkResult VKAPI_CALL vkBindBufferMemory2(
    VkDevice device, std::uint32_t count,
    const VkBindBufferMemoryInfo* infos) {
  return State().etc2.BindBufferMemory2(device, count, infos);
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory(VkDevice device,
                                           VkDeviceMemory memory,
                                           VkDeviceSize offset,
                                           VkDeviceSize size,
                                           VkMemoryMapFlags flags,
                                           void** data) {
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkMapMemory", "memory");
  return State().etc2.MapMemory(device, memory, offset, size, flags, data);
}

VKAPI_ATTR VkResult VKAPI_CALL vkMapMemory2(VkDevice device,
                                            const VkMemoryMapInfo* info,
                                            void** data) {
  return State().etc2.MapMemory2(device, info, data);
}

VKAPI_ATTR void VKAPI_CALL vkUnmapMemory(VkDevice device,
                                         VkDeviceMemory memory) {
  // Includes waiting for ETC2 decodes that still read this memory.
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkUnmapMemory", "memory");
  State().etc2.UnmapMemory(device, memory);
}

VKAPI_ATTR VkResult VKAPI_CALL vkUnmapMemory2(VkDevice device,
                                              const VkMemoryUnmapInfo* info) {
  return State().etc2.UnmapMemory2(device, info);
}

VKAPI_ATTR void VKAPI_CALL vkFreeMemory(
    VkDevice device, VkDeviceMemory memory,
    const VkAllocationCallbacks* allocator) {
  // Includes waiting for ETC2 decodes that still read this memory.
  mocktail::graphics::TraceScope scope(mocktail::graphics::ActiveProfileTrace(),
                                       "vkFreeMemory", "memory");
  State().etc2.FreeMemory(device, memory, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyBuffer(
    VkDevice device, VkBuffer buffer, const VkAllocationCallbacks* allocator) {
  State().etc2.DestroyBuffer(device, buffer, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage(
    VkCommandBuffer command_buffer, VkBuffer source, VkImage destination,
    VkImageLayout layout, std::uint32_t region_count,
    const VkBufferImageCopy* regions) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Upload>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  State().etc2.CmdCopyBufferToImage(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      source, destination, layout, region_count, regions);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyBufferToImage2(
    VkCommandBuffer command_buffer, const VkCopyBufferToImageInfo2* info) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Upload>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  State().etc2.CmdCopyBufferToImage2(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage(
    VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, VkImage destination,
    VkImageLayout destination_layout, std::uint32_t region_count,
    const VkImageCopy* regions) {
  State().etc2.CmdCopyImage(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      source, source_layout, destination, destination_layout, region_count,
      regions);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImage2(VkCommandBuffer command_buffer,
                                           const VkCopyImageInfo2* info) {
  State().etc2.CmdCopyImage2(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer(
    VkCommandBuffer command_buffer, VkImage source, VkImageLayout layout,
    VkBuffer destination, std::uint32_t region_count,
    const VkBufferImageCopy* regions) {
  State().etc2.CmdCopyImageToBuffer(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      source, layout, destination, region_count, regions);
}

VKAPI_ATTR void VKAPI_CALL vkCmdCopyImageToBuffer2(
    VkCommandBuffer command_buffer, const VkCopyImageToBufferInfo2* info) {
  State().etc2.CmdCopyImageToBuffer2(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      info);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage(
    VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, VkImage destination,
    VkImageLayout destination_layout, std::uint32_t region_count,
    const VkImageBlit* regions, VkFilter filter) {
  State().etc2.CmdBlitImage(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      source, source_layout, destination, destination_layout, region_count,
      regions, filter);
}

VKAPI_ATTR void VKAPI_CALL vkCmdBlitImage2(VkCommandBuffer command_buffer,
                                           const VkBlitImageInfo2* info) {
  State().etc2.CmdBlitImage2(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      info);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorSetLayout(
    VkDevice device, const VkDescriptorSetLayoutCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkDescriptorSetLayout* layout) {
  return State().etc2.CreateDescriptorSetLayout(device, create_info, allocator,
                                                layout);
}

VKAPI_ATTR void VKAPI_CALL vkDestroySampler(
    VkDevice device, VkSampler sampler,
    const VkAllocationCallbacks* allocator) {
  State().etc2.DestroySampler(device, sampler, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyImageView(
    VkDevice device, VkImageView view,
    const VkAllocationCallbacks* allocator) {
  const auto note =
      State().vr_note_destroy_image_view.load(std::memory_order_acquire);
  if (note != nullptr && view != VK_NULL_HANDLE) {
    note(view);
  }
  State().etc2.DestroyImageView(device, view, allocator);
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSets(
    VkDevice device, std::uint32_t write_count,
    const VkWriteDescriptorSet* writes, std::uint32_t copy_count,
    const VkCopyDescriptorSet* copies) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Descriptor>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  State().etc2.UpdateDescriptorSets(device, write_count, writes, copy_count,
                                    copies);
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSetKHR(
    VkCommandBuffer command_buffer, VkPipelineBindPoint bind_point,
    VkPipelineLayout layout, std::uint32_t set, std::uint32_t write_count,
    const VkWriteDescriptorSet* writes) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Descriptor>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  State().etc2.CmdPushDescriptorSet(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      bind_point, layout, set, write_count, writes);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateDescriptorUpdateTemplate(
    VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkDescriptorUpdateTemplate* update_template) {
  return State().etc2.CreateDescriptorUpdateTemplate(device, create_info,
                                                     allocator, update_template);
}

VKAPI_ATTR void VKAPI_CALL vkDestroyDescriptorUpdateTemplate(
    VkDevice device, VkDescriptorUpdateTemplate update_template,
    const VkAllocationCallbacks* allocator) {
  State().etc2.DestroyDescriptorUpdateTemplate(device, update_template,
                                               allocator);
}

VKAPI_ATTR void VKAPI_CALL vkUpdateDescriptorSetWithTemplate(
    VkDevice device, VkDescriptorSet set,
    VkDescriptorUpdateTemplate update_template, const void* data) {
  State().etc2.UpdateDescriptorSetWithTemplate(device, set, update_template,
                                               data);
}

VKAPI_ATTR void VKAPI_CALL vkCmdPushDescriptorSetWithTemplateKHR(
    VkCommandBuffer command_buffer,
    VkDescriptorUpdateTemplate update_template, VkPipelineLayout layout,
    std::uint32_t set, const void* data) {
  State().etc2.CmdPushDescriptorSetWithTemplate(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      update_template, layout, set, data);
}

VKAPI_ATTR void VKAPI_CALL vkCmdExecuteCommands(
    VkCommandBuffer command_buffer, std::uint32_t count,
    const VkCommandBuffer* secondaries) {
  const auto device = HostDispatchForCommandBuffer(command_buffer).device;
  State().native_layouts.Execute(device, command_buffer, count, secondaries);
  State().etc2.CmdExecuteCommands(device, command_buffer, count, secondaries);
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateFramebuffer(
    VkDevice device, const VkFramebufferCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkFramebuffer* framebuffer) {
  const PFN_vkCreateFramebuffer host_create =
      HostDispatchForDevice(device).create_framebuffer;
  if (host_create == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_create(device, create_info, allocator, framebuffer);
  const auto record =
      State().vr_record_framebuffer.load(std::memory_order_acquire);
  if (result == VK_SUCCESS && record != nullptr) {
    record(*framebuffer, create_info);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroyFramebuffer(VkDevice device, VkFramebuffer framebuffer,
                     const VkAllocationCallbacks* allocator) {
  const auto note =
      State().vr_note_destroy_framebuffer.load(std::memory_order_acquire);
  if (note != nullptr && framebuffer != VK_NULL_HANDLE) {
    note(framebuffer);
  }
  const PFN_vkDestroyFramebuffer host_destroy =
      HostDispatchForDevice(device).destroy_framebuffer;
  if (host_destroy != nullptr) {
    host_destroy(device, framebuffer, allocator);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateRenderPass(
    VkDevice device, const VkRenderPassCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkRenderPass* render_pass) {
  const PFN_vkCreateRenderPass host_create =
      HostDispatchForDevice(device).create_render_pass;
  if (host_create == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = host_create(device, create_info, allocator, render_pass);
  const auto record =
      State().vr_record_render_pass.load(std::memory_order_acquire);
  if (result == VK_SUCCESS && record != nullptr) {
    record(*render_pass, create_info);
  }
  return result;
}

VKAPI_ATTR void VKAPI_CALL
vkDestroyRenderPass(VkDevice device, VkRenderPass render_pass,
                    const VkAllocationCallbacks* allocator) {
  const PFN_vkDestroyRenderPass host_destroy =
      HostDispatchForDevice(device).destroy_render_pass;
  if (host_destroy != nullptr) {
    host_destroy(device, render_pass, allocator);
  }
}

VKAPI_ATTR void VKAPI_CALL
vkCmdBeginRenderPass(VkCommandBuffer command_buffer,
                     const VkRenderPassBeginInfo* begin_info,
                     VkSubpassContents contents) {
  const auto note =
      State().vr_note_render_pass_begin.load(std::memory_order_acquire);
  if (note != nullptr) {
    note(command_buffer, begin_info);
  }
  const PFN_vkCmdBeginRenderPass host_begin =
      HostDispatchForCommandBuffer(command_buffer).cmd_begin_render_pass;
  if (host_begin != nullptr) {
    host_begin(command_buffer, begin_info, contents);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL vkCreateCommandPool(
    VkDevice device, const VkCommandPoolCreateInfo *info,
    const VkAllocationCallbacks *allocator, VkCommandPool *pool) {
  const auto create = reinterpret_cast<PFN_vkCreateCommandPool>(
      HostDeviceProc(device, "vkCreateCommandPool"));
  if (!create)
    return VK_ERROR_INITIALIZATION_FAILED;
  const VkResult result = create(device, info, allocator, pool);
  static const auto note =
      ResolveProcessFunction<void (*)(VkDevice, VkCommandPool, unsigned)>(
          "mocktail_vr_xr_command_pool");
  if (result == VK_SUCCESS && note && info && pool)
    note(device, *pool, info->queueFamilyIndex);
  return result;
}

// Barriers on the VR desktop mirror are normalized first, then pass through
// ETC2 emulation so those on upscaled images reach their host levels.
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier(
    VkCommandBuffer command, VkPipelineStageFlags src, VkPipelineStageFlags dst,
    VkDependencyFlags flags, uint32_t memory_count,
    const VkMemoryBarrier *memory, uint32_t buffer_count,
    const VkBufferMemoryBarrier *buffers, uint32_t image_count,
    const VkImageMemoryBarrier *images) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Barrier>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  static const auto normalize = ResolveProcessFunction<VkImageLayout (*)(
      VkCommandBuffer, VkImage, unsigned *, unsigned *, VkImageLayout *,
      VkImageLayout)>("mocktail_vr_xr_desktop_barrier");
  std::vector<VkImageMemoryBarrier> adjusted;
  if (normalize && images && image_count) {
    adjusted.assign(images, images + image_count);
    for (auto &image : adjusted)
      image.newLayout = normalize(
          command, image.image, &image.srcQueueFamilyIndex,
          &image.dstQueueFamilyIndex, &image.oldLayout, image.newLayout);
    images = adjusted.data();
  }
  const auto device = HostDispatchForCommandBuffer(command).device;
  std::vector<VkImageMemoryBarrier> repaired;
  images = State().native_layouts.RepairBarrierScopes(
      device, image_count, images, &src, &dst, &repaired);
  State().native_layouts.Record(device, command, image_count, images);
  State().etc2.CmdPipelineBarrier(device,
                                  command, src, dst, flags, memory_count,
                                  memory, buffer_count, buffers, image_count,
                                  images);
}

static void ForwardVrBarrier2(VkCommandBuffer command,
                              const VkDependencyInfo *info) {
  mocktail::telemetry::Timer<mocktail::telemetry::Metric::Barrier>
      telemetry_timer(mocktail::telemetry::AdapterCounters());
  static const auto normalize = ResolveProcessFunction<VkImageLayout (*)(
      VkCommandBuffer, VkImage, unsigned *, unsigned *, VkImageLayout *,
      VkImageLayout)>("mocktail_vr_xr_desktop_barrier");
  VkDependencyInfo adjusted_info{};
  std::vector<VkImageMemoryBarrier2> adjusted;
  if (normalize && info && info->pImageMemoryBarriers &&
      info->imageMemoryBarrierCount) {
    adjusted_info = *info;
    adjusted.assign(info->pImageMemoryBarriers,
                    info->pImageMemoryBarriers + info->imageMemoryBarrierCount);
    for (auto &image : adjusted)
      image.newLayout = normalize(
          command, image.image, &image.srcQueueFamilyIndex,
          &image.dstQueueFamilyIndex, &image.oldLayout, image.newLayout);
    adjusted_info.pImageMemoryBarriers = adjusted.data();
    info = &adjusted_info;
  }
  const auto device = HostDispatchForCommandBuffer(command).device;
  std::vector<VkImageMemoryBarrier2> repaired;
  VkDependencyInfo repaired_info{};
  if (info) {
    const auto* images = info->pImageMemoryBarriers;
    // Extension chains can change dependency semantics; the compatibility
    // repair only understands the core dependency form.
    if (!info->pNext) {
      images = State().native_layouts.RepairBarrierScopes2(
          device, info->imageMemoryBarrierCount, images, &repaired);
    }
    if (images != info->pImageMemoryBarriers) {
      repaired_info = *info;
      repaired_info.pImageMemoryBarriers = images;
      info = &repaired_info;
    }
    State().native_layouts.Record(device, command, info->imageMemoryBarrierCount,
                                  info->pImageMemoryBarriers, !info->pNext);
  }
  State().etc2.CmdPipelineBarrier2(device, command, info);
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2(VkCommandBuffer command,
                                                 const VkDependencyInfo *info) {
  ForwardVrBarrier2(command, info);
}
VKAPI_ATTR void VKAPI_CALL vkCmdPipelineBarrier2KHR(
    VkCommandBuffer command, const VkDependencyInfo *info) {
  ForwardVrBarrier2(command, info);
}

VKAPI_ATTR VkResult VKAPI_CALL mocktail_vulkan_submit_synchronized(
    PFN_vkQueueSubmit raw, VkDevice device, VkQueue queue, uint32_t count,
    const VkSubmitInfo *submits, VkFence fence) {
  if (!raw)
    return VK_ERROR_INITIALIZATION_FAILED;
  const VkResult result = [&] {
    const QueueCallGuard guard(device, queue);
    // Preparation or a previous internal submit may have observed loss since
    // the outer adapter entry point checked the device.
    if (Retirement().DeviceLost(device))
      return VK_ERROR_DEVICE_LOST;
    return raw(queue, count, submits, fence);
  }();
  ObserveDeviceLoss(device, result);
  return result;
}

VKAPI_ATTR VkResult VKAPI_CALL
mocktail_vulkan_idle_synchronized(PFN_vkDeviceWaitIdle raw, VkDevice device) {
  if (!raw)
    return VK_ERROR_INITIALIZATION_FAILED;
  const DeviceIdleGuard guard(device);
  return raw(device);
}

VKAPI_ATTR void VKAPI_CALL vkCmdWaitEvents(
    VkCommandBuffer command_buffer, std::uint32_t event_count,
    const VkEvent* events, VkPipelineStageFlags source_stage,
    VkPipelineStageFlags destination_stage, std::uint32_t memory_count,
    const VkMemoryBarrier* memory, std::uint32_t buffer_count,
    const VkBufferMemoryBarrier* buffers, std::uint32_t image_count,
    const VkImageMemoryBarrier* images) {
  const auto device = HostDispatchForCommandBuffer(command_buffer).device;
  State().native_layouts.Record(device, command_buffer, image_count, images, false);
  State().etc2.CmdWaitEvents(
      device, command_buffer,
      event_count, events, source_stage, destination_stage, memory_count,
      memory, buffer_count, buffers, image_count, images);
}

VKAPI_ATTR void VKAPI_CALL vkCmdWaitEvents2(
    VkCommandBuffer command_buffer, std::uint32_t event_count,
    const VkEvent* events, const VkDependencyInfo* dependencies) {
  const auto device = HostDispatchForCommandBuffer(command_buffer).device;
  if (dependencies)
    for (uint32_t i = 0; i < event_count; ++i)
      State().native_layouts.Record(device, command_buffer,
          dependencies[i].imageMemoryBarrierCount,
          dependencies[i].pImageMemoryBarriers, false);
  State().etc2.CmdWaitEvents2(
      device, command_buffer,
      event_count, events, dependencies);
}

VKAPI_ATTR void VKAPI_CALL vkCmdSetEvent2(VkCommandBuffer command_buffer,
                                          VkEvent event,
                                          const VkDependencyInfo* dependency) {
  State().etc2.CmdSetEvent2(
      HostDispatchForCommandBuffer(command_buffer).device, command_buffer,
      event, dependency);
}

} // extern "C"
