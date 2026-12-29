#include "window/vulkan_present_progress_gate.h"

#include <gtest/gtest.h>

#include <thread>

namespace mocktail::window {
namespace {

TEST(VulkanProgressWatchdogThreadTest, ObservesBlockedRenderWithoutEventPump) {
  VulkanPresentProgressGate gate;
  ASSERT_TRUE(gate.Activate());
  constexpr uint64_t kPresent = 1000;
  constexpr uint64_t kWait = 2000;
  constexpr uint64_t kRenderThread = 42;
  gate.NotifyFramePresented(kPresent, 1, kRenderThread);
  const auto call = gate.NotifyCallBegin("vkWaitForFences", kWait, kRenderThread);
  ASSERT_NE(call, 0u);

  // The caller remains inside its simulated host wait. Only the watchdog
  // thread polls; no event-pump callback or call completion is needed.
  VulkanPresentStallReport report;
  bool hidden_report = true;
  bool reported = false;
  bool duplicate = true;
  std::thread watchdog([&] {
    const auto now = kWait + VulkanPresentProgressGate::kStallThresholdNs;
    hidden_report = gate.Poll(now, false, &report);
    reported = gate.Poll(now, true, &report);
    VulkanPresentStallReport repeated;
    duplicate = gate.Poll(now + 1, true, &repeated);
  });
  watchdog.join();

  EXPECT_FALSE(hidden_report);
  ASSERT_TRUE(reported);
  EXPECT_EQ(report.stage, VulkanPresentStallStage::kInsideVulkanCall);
  EXPECT_STREQ(report.call_name, "vkWaitForFences");
  EXPECT_EQ(report.call_sequence, call);
  EXPECT_EQ(report.thread_id, kRenderThread);
  EXPECT_FALSE(duplicate);

  gate.NotifyCallEnd(call, 0, kWait + VulkanPresentProgressGate::kStallThresholdNs + 2,
                     kRenderThread);
  gate.Deactivate();
  EXPECT_FALSE(gate.Poll(kWait + VulkanPresentProgressGate::kStallThresholdNs + 3,
                         true, &report));
}

}  // namespace
}  // namespace mocktail::window
