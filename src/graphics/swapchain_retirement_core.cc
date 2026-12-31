#include "mocktail/graphics/swapchain_retirement_core.h"

#include <utility>

namespace mocktail::graphics {

std::optional<SwapchainShape> SwapchainShape::From(
    const VkSwapchainCreateInfoKHR& info) {
  if (info.pNext != nullptr ||
      info.imageSharingMode != VK_SHARING_MODE_EXCLUSIVE) {
    return std::nullopt;
  }
  SwapchainShape shape;
  shape.flags = info.flags;
  shape.min_image_count = info.minImageCount;
  shape.format = info.imageFormat;
  shape.color_space = info.imageColorSpace;
  shape.extent = info.imageExtent;
  shape.array_layers = info.imageArrayLayers;
  shape.usage = info.imageUsage;
  shape.transform = info.preTransform;
  shape.alpha = info.compositeAlpha;
  shape.present_mode = info.presentMode;
  shape.clipped = info.clipped;
  return shape;
}

bool SwapchainShape::operator==(const SwapchainShape& other) const {
  return flags == other.flags && min_image_count == other.min_image_count &&
         format == other.format && color_space == other.color_space &&
         extent.width == other.extent.width &&
         extent.height == other.extent.height &&
         array_layers == other.array_layers && usage == other.usage &&
         transform == other.transform && alpha == other.alpha &&
         present_mode == other.present_mode && clipped == other.clipped;
}

VkSurfaceKHR SharedWindowSurfaceCore::Acquire(
    VkInstance instance, const VkAllocationCallbacks* allocator) {
  return allocator == nullptr && instance == instance_ ? surface_
                                                       : VK_NULL_HANDLE;
}

void SharedWindowSurfaceCore::Store(VkInstance instance,
                                    VkSurfaceKHR surface,
                                    const VkAllocationCallbacks* allocator) {
  if (allocator == nullptr && surface_ == VK_NULL_HANDLE) {
    instance_ = instance;
    surface_ = surface;
  }
}

bool SharedWindowSurfaceCore::Holds(VkSurfaceKHR surface) const {
  return surface != VK_NULL_HANDLE && surface == surface_;
}

VkSurfaceKHR SharedWindowSurfaceCore::Release(VkInstance instance) {
  if (instance != instance_) {
    return VK_NULL_HANDLE;
  }
  instance_ = VK_NULL_HANDLE;
  return std::exchange(surface_, VK_NULL_HANDLE);
}

void SwapchainRetirementCore::Created(VkSwapchainKHR swapchain,
                                      VkSurfaceKHR surface,
                                      VkSwapchainKHR old_swapchain,
                                      VkDevice device,
                                      const std::optional<SwapchainShape>& shape) {
  Live live;
  live.surface = surface;
  live.device = device;
  live.shape = shape;
  live_[swapchain] = live;
  ++surfaces_[surface].swapchains;
  if (old_swapchain != VK_NULL_HANDLE) {
    retired_.insert(old_swapchain);
  }
}

VkSwapchainKHR SwapchainRetirementCore::Reuse(
    VkDevice device, VkSwapchainKHR old_swapchain,
    const SwapchainShape& shape) {
  if (old_swapchain != VK_NULL_HANDLE) {
    const auto found = live_.find(old_swapchain);
    if (found == live_.end() || retired_.count(old_swapchain) != 0) {
      return VK_NULL_HANDLE;
    }
    Live& live = found->second;
    if (live.device != device || !live.Reusable() || !(*live.shape == shape)) {
      return VK_NULL_HANDLE;
    }
    ++live.references;
    return old_swapchain;
  }
  if (!held_ || !held_.reusable || held_.device != device ||
      !(*held_.reusable == shape)) {
    return VK_NULL_HANDLE;
  }
  const HeldSwapchain held = std::exchange(held_, HeldSwapchain{});
  Live live;
  live.surface = held.surface;
  live.device = device;
  live.shape = shape;
  live_[held.swapchain] = live;
  return held.swapchain;
}

bool SwapchainRetirementCore::DropReference(VkSwapchainKHR swapchain) {
  const auto found = live_.find(swapchain);
  if (found == live_.end() || found->second.references <= 1) {
    return false;
  }
  --found->second.references;
  return true;
}

void SwapchainRetirementCore::NoteAcquired(VkSwapchainKHR swapchain,
                                           std::uint32_t image_index) {
  const auto found = live_.find(swapchain);
  if (found == live_.end()) {
    return;
  }
  if (image_index >= 64) {
    found->second.stale = true;
    return;
  }
  found->second.acquired |= std::uint64_t{1} << image_index;
}

void SwapchainRetirementCore::NotePresented(VkSwapchainKHR swapchain,
                                            std::uint32_t image_index) {
  if (image_index >= 64) {
    return;
  }
  const auto found = live_.find(swapchain);
  if (found != live_.end()) {
    found->second.acquired &= ~(std::uint64_t{1} << image_index);
  }
}

void SwapchainRetirementCore::NoteResult(VkSwapchainKHR swapchain,
                                         VkResult result) {
  if (result != VK_SUBOPTIMAL_KHR && result != VK_ERROR_OUT_OF_DATE_KHR &&
      result != VK_ERROR_SURFACE_LOST_KHR) {
    return;
  }
  const auto found = live_.find(swapchain);
  if (found != live_.end()) {
    found->second.stale = true;
  }
}

void SwapchainRetirementCore::Retired(VkSwapchainKHR old_swapchain) {
  if (old_swapchain == VK_NULL_HANDLE) {
    return;
  }
  retired_.insert(old_swapchain);
}

HeldSwapchain SwapchainRetirementCore::Destroyed(
    VkDevice device, VkSwapchainKHR swapchain,
    const VkAllocationCallbacks* allocator) {
  HeldSwapchain destroyed;
  destroyed.device = device;
  destroyed.swapchain = swapchain;
  if (allocator != nullptr) {
    destroyed.has_allocator = true;
    destroyed.allocator = *allocator;
  }
  if (const auto found = live_.find(swapchain); found != live_.end()) {
    destroyed.surface = found->second.surface;
    if (found->second.Reusable()) {
      destroyed.reusable = found->second.shape;
    }
    live_.erase(found);
  }
  if (retired_.erase(swapchain) != 0) {
    destroyed.reusable.reset();
    return destroyed;
  }
  return std::exchange(held_, destroyed);
}

HeldSwapchain SwapchainRetirementCore::TakeForCreate(
    VkDevice device, VkSwapchainKHR* old_swapchain) {
  if (held_ && held_.device == device && old_swapchain != nullptr &&
      *old_swapchain == VK_NULL_HANDLE) {
    *old_swapchain = held_.swapchain;
  }
  return std::exchange(held_, HeldSwapchain{});
}

HeldSwapchain SwapchainRetirementCore::ReleaseIfDevice(VkDevice device) {
  return held_.device == device ? std::exchange(held_, HeldSwapchain{})
                                : HeldSwapchain{};
}

HeldSwapchain SwapchainRetirementCore::Release() {
  return std::exchange(held_, HeldSwapchain{});
}

bool SwapchainRetirementCore::SurfaceDestroyed(
    VkSurfaceKHR surface, VkInstance instance,
    const VkAllocationCallbacks* allocator) {
  const auto found = surfaces_.find(surface);
  if (found == surfaces_.end() || found->second.swapchains <= 0) {
    if (found != surfaces_.end()) {
      surfaces_.erase(found);
    }
    return false;
  }
  SurfaceUse& use = found->second;
  use.destroyed = true;
  use.kept.instance = instance;
  use.kept.surface = surface;
  use.kept.has_allocator = allocator != nullptr;
  if (allocator != nullptr) {
    use.kept.allocator = *allocator;
  }
  return true;
}

KeptSurface SwapchainRetirementCore::SwapchainGone(VkSurfaceKHR surface) {
  const auto found = surfaces_.find(surface);
  if (found == surfaces_.end()) {
    return KeptSurface{};
  }
  SurfaceUse& use = found->second;
  if (use.swapchains > 0) {
    --use.swapchains;
  }
  if (use.swapchains > 0 || !use.destroyed) {
    return KeptSurface{};
  }
  const KeptSurface kept = use.kept;
  surfaces_.erase(found);
  return kept;
}

}  // namespace mocktail::graphics
