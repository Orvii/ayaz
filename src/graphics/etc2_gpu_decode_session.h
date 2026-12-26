#pragma once

#include <mutex>
#include <map>
#include <vulkan/vulkan.h>

namespace mocktail::graphics {

// A logical-device rebuild does not clear a failed decoder self-test or loss.
// This conservative session-local policy only affects future enables,
// not decoders already in use. No persistent driver blacklist is written.
class Etc2GpuDecodeSession final {
 public:
  enum class BlockReason { kNone, kFailedSelfTest, kDeviceLost };

  BlockReason Reason(VkPhysicalDevice physical_device) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = blocked_.find(physical_device);
    return found == blocked_.end() ? BlockReason::kNone : found->second;
  }

  bool MayTry(VkPhysicalDevice physical_device) {
    return Reason(physical_device) == BlockReason::kNone;
  }

  void RecordFailedSelfTest(VkPhysicalDevice physical_device) {
    std::lock_guard<std::mutex> lock(mutex_);
    blocked_.emplace(physical_device, BlockReason::kFailedSelfTest);
  }

  void RecordDeviceLoss(VkPhysicalDevice physical_device) {
    std::lock_guard<std::mutex> lock(mutex_);
    blocked_.emplace(physical_device, BlockReason::kDeviceLost);
  }

 private:
  std::mutex mutex_;
  std::map<VkPhysicalDevice, BlockReason> blocked_;
};

}  // namespace mocktail::graphics
