#ifndef MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_CORE_H_
#define MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_CORE_H_

#include <vulkan/vulkan.h>

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <unordered_set>

namespace mocktail::graphics {

struct SwapchainShape {
  VkSwapchainCreateFlagsKHR flags = 0;
  std::uint32_t min_image_count = 0;
  VkFormat format = VK_FORMAT_UNDEFINED;
  VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
  VkExtent2D extent{};
  std::uint32_t array_layers = 0;
  VkImageUsageFlags usage = 0;
  VkSurfaceTransformFlagBitsKHR transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
  VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  VkPresentModeKHR present_mode = VK_PRESENT_MODE_FIFO_KHR;
  VkBool32 clipped = VK_FALSE;

  // None for chained or concurrent-sharing creates, which are never reused.
  static std::optional<SwapchainShape> From(const VkSwapchainCreateInfoKHR& info);
  bool operator==(const SwapchainShape& other) const;
};

struct HeldSwapchain {
  VkDevice device = VK_NULL_HANDLE;
  VkSwapchainKHR swapchain = VK_NULL_HANDLE;
  // The host surface the swapchain was created on.
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  // A copy: the game's callbacks struct need not outlive its destroy call.
  bool has_allocator = false;
  VkAllocationCallbacks allocator{};
  const VkAllocationCallbacks* Allocator() const {
    return has_allocator ? &allocator : nullptr;
  }
  std::optional<SwapchainShape> reusable;
  explicit operator bool() const { return swapchain != VK_NULL_HANDLE; }
};

struct KeptSurface {
  VkInstance instance = VK_NULL_HANDLE;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  bool has_allocator = false;
  VkAllocationCallbacks allocator{};
  const VkAllocationCallbacks* Allocator() const {
    return has_allocator ? &allocator : nullptr;
  }
  explicit operator bool() const { return surface != VK_NULL_HANDLE; }
};

// Thread-agnostic state for the one host surface for the SDL window. The
// imperative wrapper adds the lock; this core never calls Vulkan.
class SharedWindowSurfaceCore final {
 public:
  VkSurfaceKHR Acquire(VkInstance instance,
                       const VkAllocationCallbacks* allocator);
  void Store(VkInstance instance, VkSurfaceKHR surface,
             const VkAllocationCallbacks* allocator);
  bool Holds(VkSurfaceKHR surface) const;
  VkSurfaceKHR Release(VkInstance instance);

 private:
  VkInstance instance_ = VK_NULL_HANDLE;
  VkSurfaceKHR surface_ = VK_NULL_HANDLE;
};

// Deterministic swapchain lifetime/ownership state machine. It only mutates
// handles and records; Vulkan driver calls, locking, and thread coordination
// belong to the shell.
class SwapchainRetirementCore final {
 public:
  void Created(VkSwapchainKHR swapchain, VkSurfaceKHR surface,
               VkSwapchainKHR old_swapchain, VkDevice device = VK_NULL_HANDLE,
               const std::optional<SwapchainShape>& shape = std::nullopt);
  VkSwapchainKHR Reuse(VkDevice device, VkSwapchainKHR old_swapchain,
                       const SwapchainShape& shape);
  bool DropReference(VkSwapchainKHR swapchain);
  void NoteAcquired(VkSwapchainKHR swapchain, std::uint32_t image_index);
  void NotePresented(VkSwapchainKHR swapchain, std::uint32_t image_index);
  void NoteResult(VkSwapchainKHR swapchain, VkResult result);
  void Retired(VkSwapchainKHR old_swapchain);
  HeldSwapchain Destroyed(VkDevice device, VkSwapchainKHR swapchain,
                          const VkAllocationCallbacks* allocator);
  HeldSwapchain TakeForCreate(VkDevice device, VkSwapchainKHR* old_swapchain);
  HeldSwapchain ReleaseIfDevice(VkDevice device);
  HeldSwapchain Release();
  bool SurfaceDestroyed(VkSurfaceKHR surface, VkInstance instance,
                        const VkAllocationCallbacks* allocator);
  KeptSurface SwapchainGone(VkSurfaceKHR surface);

 private:
  struct Live {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    std::optional<SwapchainShape> shape;
    int references = 1;
    std::uint64_t acquired = 0;
    bool stale = false;
    bool Reusable() const { return shape.has_value() && acquired == 0 && !stale; }
  };
  struct SurfaceUse {
    int swapchains = 0;
    bool destroyed = false;
    KeptSurface kept;
  };
  std::unordered_map<VkSwapchainKHR, Live> live_;
  std::unordered_set<VkSwapchainKHR> retired_;
  std::unordered_map<VkSurfaceKHR, SurfaceUse> surfaces_;
  HeldSwapchain held_;
};

}  // namespace mocktail::graphics

#endif  // MOCKTAIL_GRAPHICS_SWAPCHAIN_RETIREMENT_CORE_H_
