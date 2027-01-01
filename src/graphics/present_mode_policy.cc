// Modified by vii from komaruworld/mocktail. See README "About this fork".
#include "mocktail/graphics/present_mode_policy.h"

#include <algorithm>
#include <cstdlib>

namespace mocktail {
namespace graphics {
namespace {

std::string_view EnvironmentOr(const char *name, const char *fallback) {
  const char *value = std::getenv(name);
  if (value == nullptr || value[0] == '\0') {
    return fallback;
  }
  return value;
}

} // namespace

PresentModePolicy CachedPresentModePolicy() {
  static const PresentModePolicy policy = [] {
    // main() clears MOCKTAIL_VR_ENABLED when VR cannot start for this build,
    // so the VR limit only applies while VR is actually active.
    const std::string_view vr = EnvironmentOr("MOCKTAIL_VR_ENABLED", "0");
    const bool vr_enabled = vr == "1" || vr == "true" || vr == "on";
    return ResolvePresentModePolicy(
        EnvironmentOr("MOCKTAIL_VSYNC", "auto"),
        vr_enabled ? EnvironmentOr("MOCKTAIL_VR_FRAME_RATE_LIMIT", "unlimited")
                   : EnvironmentOr("MOCKTAIL_FRAME_RATE_LIMIT", "-1"),
        EnvironmentOr("MOCKTAIL_PRESENT_MODE", "auto"));
  }();
  return policy;
}

namespace {

bool ContainsMode(const VkPresentModeKHR *modes, std::size_t count,
                  VkPresentModeKHR mode) {
  for (std::size_t index = 0; index < count; ++index) {
    if (modes[index] == mode) {
      return true;
    }
  }
  return false;
}

std::size_t EmitMode(VkPresentModeKHR mode, VkPresentModeKHR *output,
                     std::size_t output_capacity) {
  if (output != nullptr && output_capacity != 0) {
    output[0] = mode;
  }
  return 1;
}

std::size_t CopyModes(const VkPresentModeKHR *modes, std::size_t count,
                      VkPresentModeKHR *output, std::size_t output_capacity) {
  if (output != nullptr && output_capacity != 0 && modes != nullptr) {
    const std::size_t copied =
        count < output_capacity ? count : output_capacity;
    std::copy_n(modes, copied, output);
  }
  return count;
}

} // namespace

std::size_t FilterPresentModesInto(PresentModePolicy policy,
                                   const VkPresentModeKHR *host_modes,
                                   std::size_t host_mode_count,
                                   VkPresentModeKHR *output,
                                   std::size_t output_capacity) {
  if (host_modes == nullptr || host_mode_count == 0) {
    return 0;
  }
  if (policy == PresentModePolicy::kHostDefault) {
    return CopyModes(host_modes, host_mode_count, output, output_capacity);
  }
  if (const auto explicit_mode = ExplicitPresentMode(policy)) {
    if (ContainsMode(host_modes, host_mode_count, *explicit_mode)) {
      return EmitMode(*explicit_mode, output, output_capacity);
    }
    if (ContainsMode(host_modes, host_mode_count,
                     VK_PRESENT_MODE_FIFO_KHR)) {
      return EmitMode(VK_PRESENT_MODE_FIFO_KHR, output, output_capacity);
    }
    return 0;
  }
  // Late frames: FIFO waits for the next vblank. FIFO_LATEST_READY and
  // MAILBOX present the newest image instead. FIFO_RELAXED only tears if
  // the deadline was already missed.
  const VkPresentModeKHR vsync_modes[] = {
      VK_PRESENT_MODE_FIFO_LATEST_READY_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
      VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_FIFO_KHR};
  const VkPresentModeKHR unthrottled_modes[] = {
      VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
      VK_PRESENT_MODE_FIFO_RELAXED_KHR, VK_PRESENT_MODE_FIFO_KHR};
  const VkPresentModeKHR *preferred =
      policy == PresentModePolicy::kVsync ? vsync_modes : unthrottled_modes;
  const std::size_t preferred_count =
      policy == PresentModePolicy::kVsync
          ? sizeof(vsync_modes) / sizeof(vsync_modes[0])
          : sizeof(unthrottled_modes) / sizeof(unthrottled_modes[0]);
  for (std::size_t i = 0; i < preferred_count; ++i) {
    if (ContainsMode(host_modes, host_mode_count, preferred[i])) {
      return EmitMode(preferred[i], output, output_capacity);
    }
  }
  return CopyModes(host_modes, host_mode_count, output, output_capacity);
}

std::vector<VkPresentModeKHR>
FilterPresentModes(PresentModePolicy policy,
                   const std::vector<VkPresentModeKHR> &host_modes) {
  const std::size_t count = FilterPresentModesInto(
      policy, host_modes.data(), host_modes.size(), nullptr, 0);
  std::vector<VkPresentModeKHR> filtered(count);
  if (count != 0) {
    FilterPresentModesInto(policy, host_modes.data(), host_modes.size(),
                           filtered.data(), filtered.size());
  }
  return filtered;
}

std::optional<VkPresentModeKHR> ExplicitPresentMode(PresentModePolicy policy) {
  switch (policy) {
  case PresentModePolicy::kFifo: return VK_PRESENT_MODE_FIFO_KHR;
  case PresentModePolicy::kMailbox: return VK_PRESENT_MODE_MAILBOX_KHR;
  case PresentModePolicy::kImmediate: return VK_PRESENT_MODE_IMMEDIATE_KHR;
  default: return std::nullopt;
  }
}

int ResolveSwapInterval(PresentModePolicy policy, int requested) {
  switch (policy) {
  case PresentModePolicy::kHostDefault: return requested;
  case PresentModePolicy::kUnthrottled:
  case PresentModePolicy::kImmediate: return 0;
  default: return 1;
  }
}

const char *PresentModeKhrName(VkPresentModeKHR mode) {
  switch (mode) {
  case VK_PRESENT_MODE_IMMEDIATE_KHR:
    return "immediate";
  case VK_PRESENT_MODE_MAILBOX_KHR:
    return "mailbox";
  case VK_PRESENT_MODE_FIFO_KHR:
    return "fifo";
  case VK_PRESENT_MODE_FIFO_RELAXED_KHR:
    return "fifo-relaxed";
  case VK_PRESENT_MODE_FIFO_LATEST_READY_KHR:
    return "fifo-latest-ready";
  default:
    return "other";
  }
}

const char *PresentModePolicyName(PresentModePolicy policy) {
  switch (policy) {
  case PresentModePolicy::kHostDefault:
    return "host-default";
  case PresentModePolicy::kVsync:
    return "vsync";
  case PresentModePolicy::kUnthrottled:
    return "unthrottled";
  case PresentModePolicy::kFifo:
    return "fifo";
  case PresentModePolicy::kMailbox:
    return "mailbox";
  case PresentModePolicy::kImmediate:
    return "immediate";
  }
  return "unknown";
}

std::uint32_t PreferSwapchainMinImageCount(PresentModePolicy policy,
                                           std::uint32_t requested,
                                           std::uint32_t min_images,
                                           std::uint32_t max_images) {
  std::uint32_t count = std::max(requested, min_images);
  if (policy == PresentModePolicy::kUnthrottled) {
    constexpr std::uint32_t kUnthrottledImages = 5;
    count = std::max(count, kUnthrottledImages);
    if (min_images != 0) {
      count = std::max(count, min_images + 2);
    }
  } else if (policy == PresentModePolicy::kVsync) {
    constexpr std::uint32_t kVsyncImages = 4;
    count = std::max(count, kVsyncImages);
    if (min_images != 0) {
      count = std::max(count, min_images + 2);
    }
  } else if (policy == PresentModePolicy::kMailbox) {
    count = std::max(count, 3U);
  }
  if (max_images != 0) {
    count = std::min(count, max_images);
  }
  return count;
}

} // namespace graphics
} // namespace mocktail
