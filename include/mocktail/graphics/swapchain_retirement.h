#ifndef MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_H_
#define MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_H_

#include <atomic>
#include <mutex>
#include <optional>

#include "mocktail/graphics/swapchain_retirement_core.h"

namespace mocktail::graphics {

// The one host surface for the SDL window. NVIDIA's Wayland driver crashes on
// present once a second VkSurfaceKHR exists for the window, which Roblox makes
// on every game join, so later creates get this one back and the game's
// destroys keep it until its instance goes. This wrapper owns the lock; state
// transitions are in SharedWindowSurfaceCore.
class SharedWindowSurface final {
 public:
  VkSurfaceKHR Acquire(VkInstance instance,
                       const VkAllocationCallbacks* allocator) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Acquire(instance, allocator);
  }
  void Store(VkInstance instance, VkSurfaceKHR surface,
             const VkAllocationCallbacks* allocator) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.Store(instance, surface, allocator);
  }
  bool Holds(VkSurfaceKHR surface) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Holds(surface);
  }
  VkSurfaceKHR Release(VkInstance instance) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Release(instance);
  }

 private:
  std::mutex mutex_;
  SharedWindowSurfaceCore core_;
};

// Keeps the driver from destroying and creating swapchains Roblox rebuilds
// unchanged. NVIDIA on X11 with PRIME blocks ~22 s in each swapchain destroy or
// retiring create. Roblox rebuilds an identical swapchain on every view change
// and destroys its swapchain and surface on every game join, so an identical
// create gets the current or the last destroyed swapchain back. Every surface
// is the one SDL window, so a swapchain may serve or retire into any surface;
// a surface the game destroys stays alive until no swapchain uses it.
//
// This class is the imperative shell: it owns the lock and the on/off switch.
// The lifetime state machine is SwapchainRetirementCore.
class SwapchainRetirement final {
 public:
  void Enable() { enabled_.store(true, std::memory_order_relaxed); }
  bool Enabled() const { return enabled_.load(std::memory_order_relaxed); }

  void Created(VkSwapchainKHR swapchain, VkSurfaceKHR surface,
               VkSwapchainKHR old_swapchain, VkDevice device = VK_NULL_HANDLE,
               const std::optional<SwapchainShape>& shape = std::nullopt) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.Created(swapchain, surface, old_swapchain, device, shape);
  }
  VkSwapchainKHR Reuse(VkDevice device, VkSwapchainKHR old_swapchain,
                       const SwapchainShape& shape) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Reuse(device, old_swapchain, shape);
  }
  bool DropReference(VkSwapchainKHR swapchain) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.DropReference(swapchain);
  }
  void NoteAcquired(VkSwapchainKHR swapchain, std::uint32_t image_index) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.NoteAcquired(swapchain, image_index);
  }
  void NotePresented(VkSwapchainKHR swapchain, std::uint32_t image_index) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.NotePresented(swapchain, image_index);
  }
  void NoteResult(VkSwapchainKHR swapchain, VkResult result) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.NoteResult(swapchain, result);
  }
  // A failed create still retires its oldSwapchain.
  void Retired(VkSwapchainKHR old_swapchain) {
    std::lock_guard<std::mutex> lock(mutex_);
    core_.Retired(old_swapchain);
  }
  // Returns what to destroy now; the last live swapchain is held instead.
  HeldSwapchain Destroyed(VkDevice device, VkSwapchainKHR swapchain,
                          const VkAllocationCallbacks* allocator) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Destroyed(device, swapchain, allocator);
  }
  HeldSwapchain TakeForCreate(VkDevice device, VkSwapchainKHR* old_swapchain) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.TakeForCreate(device, old_swapchain);
  }
  HeldSwapchain ReleaseIfDevice(VkDevice device) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.ReleaseIfDevice(device);
  }
  HeldSwapchain Release() {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.Release();
  }
  // True when a swapchain still uses `surface`, so its host destroy waits.
  bool SurfaceDestroyed(VkSurfaceKHR surface, VkInstance instance,
                        const VkAllocationCallbacks* allocator) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.SurfaceDestroyed(surface, instance, allocator);
  }
  // Call once a swapchain on `surface` goes to the driver for destroy; returns
  // the surface when the game destroyed it and nothing else uses it.
  KeptSurface SwapchainGone(VkSurfaceKHR surface) {
    std::lock_guard<std::mutex> lock(mutex_);
    return core_.SwapchainGone(surface);
  }

 private:
  std::mutex mutex_;
  SwapchainRetirementCore core_;
  std::atomic<bool> enabled_{false};
};

}  // namespace mocktail::graphics

#endif  // MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_H_
