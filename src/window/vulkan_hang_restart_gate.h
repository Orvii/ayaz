#pragma once

#include "window/vulkan_present_progress_gate.h"

#include <cstring>

namespace mocktail::window {

class VulkanHangRestartGate final {
 public:
  static constexpr uint64_t kThresholdNs = 10'000'000'000ULL;

  static bool IsPresentCall(const VulkanPresentStallReport& report) {
    return report.stage == VulkanPresentStallStage::kInsideHostPresent ||
           (report.stage == VulkanPresentStallStage::kInsideVulkanCall &&
            report.call_name != nullptr &&
            std::strcmp(report.call_name, "vkQueuePresentKHR(adapter)") == 0);
  }

  bool Observe(uint64_t now, bool eligible,
               const VulkanPresentStallReport* report) {
    if (!eligible || report == nullptr ||
        !IsPresentCall(*report) ||
        report->call_sequence == 0 || report->last_present_thread_id == 0 ||
        report->thread_id != report->last_present_thread_id) {
      sequence_ = 0;
      return false;
    }
    if (stage_ != report->stage || sequence_ != report->call_sequence ||
        frame_ != report->frame_count || thread_ != report->thread_id ||
        now < first_seen_) {
      stage_ = report->stage;
      sequence_ = report->call_sequence;
      frame_ = report->frame_count;
      thread_ = report->thread_id;
      first_seen_ = now;
      return false;
    }
    if (report->elapsed_ns < kThresholdNs || now - first_seen_ < kThresholdNs) {
      return false;
    }
    return true;
  }

 private:
  VulkanPresentStallStage stage_ = VulkanPresentStallStage::kBeforeHostPresent;
  uint64_t sequence_ = 0, frame_ = 0, thread_ = 0, first_seen_ = 0;
};

}  // namespace mocktail::window
