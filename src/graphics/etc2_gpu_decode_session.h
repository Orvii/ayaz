#pragma once

#include <mutex>
#include <set>
#include <vulkan/vulkan.h>

namespace mocktail::graphics {

// A logical-device rebuild does not clear a failed decoder self-test.
// This conservative session-local policy only affects future enables,
// not decoders already in use. No persistent driver blacklist is written.
class Etc2GpuDecodeSession final {
 public:
  bool MayTry(VkPhysicalDevice physical_device) {
    std::lock_guard<std::mutex> lock(mutex_);
    return failed_.count(physical_device) == 0;
  }

  void RecordFailedSelfTest(VkPhysicalDevice physical_device) {
    std::lock_guard<std::mutex> lock(mutex_);
    failed_.insert(physical_device);
  }

 private:
  std::mutex mutex_;
  std::set<VkPhysicalDevice> failed_;
};

}  // namespace mocktail::graphics
