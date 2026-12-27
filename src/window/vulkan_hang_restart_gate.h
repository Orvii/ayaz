#pragma once

#include "window/vulkan_present_progress_gate.h"

namespace mocktail::window {

class VulkanHangRestartGate final {
 public:
  static constexpr uint64_t kThresholdNs = 30'000'000'000ULL;

  bool Observe(uint64_t now, bool eligible,
               const VulkanPresentStallReport* report) {
    if (!eligible || report == nullptr ||
        report->stage != VulkanPresentStallStage::kInsideHostPresent ||
        report->call_sequence == 0 || report->last_present_thread_id == 0 ||
        report->thread_id != report->last_present_thread_id) {
      sequence_ = 0;
      return false;
    }
    if (sequence_ != report->call_sequence || frame_ != report->frame_count ||
        thread_ != report->thread_id || now < first_seen_) {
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
  uint64_t sequence_ = 0, frame_ = 0, thread_ = 0, first_seen_ = 0;
};

}  // namespace mocktail::window
