#include "window/vulkan_present_progress_gate.h"
#include <gtest/gtest.h>

namespace mocktail::window {
TEST(VulkanNestedPresentTest, ReportsBridgeWhilePreservingOuterCall) {
  VulkanPresentProgressGate gate;
  ASSERT_TRUE(gate.Activate());
  gate.NotifyFramePresented(1000, 1, 42);
  const auto outer = gate.NotifyCallBegin("vkQueuePresentKHR(adapter)", 1100, 42);
  const auto bridge = gate.NotifyCallBegin("vkQueueSubmit(plain-present)", 1200, 42);
  const auto worker = gate.NotifyCallBegin("unrelated", 1300, 43);
  ASSERT_NE(bridge, 0u);
  VulkanPresentStallReport report;
  ASSERT_TRUE(gate.SnapshotStall(1500, 400, &report));
  EXPECT_EQ(report.call_sequence, outer);
  EXPECT_STREQ(report.inner_render_call_name, "vkQueueSubmit(plain-present)");
  EXPECT_EQ(report.inner_render_call_sequence, bridge);
  EXPECT_EQ(report.inner_render_call_elapsed_ns, 300u);
  gate.NotifyCallEnd(bridge, 0, 1600, 42);
  ASSERT_TRUE(gate.SnapshotStall(1700, 400, &report));
  EXPECT_EQ(report.call_sequence, outer);
  EXPECT_EQ(report.inner_render_call_name, nullptr);
  gate.NotifyCallEnd(worker, 0, 1800, 43);
  gate.NotifyCallEnd(outer, 0, 1800, 42);
}
}
