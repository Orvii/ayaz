#include "window/vulkan_present_progress_gate.h"

#include <gtest/gtest.h>

namespace mocktail::window {
namespace {

class VulkanPresentNestedCallTest : public testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(gate.Activate());
    gate.NotifyFramePresented(kFrame, 7, kRender);
  }

  static constexpr uint64_t kFrame = 1000;
  static constexpr uint64_t kOuter = 2000;
  static constexpr uint64_t kRender = 42;
  static constexpr uint64_t kWorker = 43;
  static constexpr uint64_t kSample =
      kOuter + VulkanPresentProgressGate::kStallThresholdNs;
  VulkanPresentProgressGate gate;
  VulkanPresentStallReport report;
};

TEST_F(VulkanPresentNestedCallTest, YoungInnerCallKeepsOuterStallAndDedup) {
  const auto outer = gate.NotifyCallBegin("vkQueuePresentKHR(adapter)",
                                          kOuter, kRender);
  const auto inner = gate.NotifyCallBegin("vkQueueSubmit(plain-present)",
                                          kSample - 1, kRender);
  ASSERT_NE(outer, 0u);
  ASSERT_NE(inner, 0u);
  ASSERT_TRUE(gate.Poll(kSample, true, &report));
  EXPECT_EQ(report.stage, VulkanPresentStallStage::kInsideVulkanCall);
  EXPECT_EQ(report.call_sequence, outer);
  EXPECT_EQ(report.oldest_active_call_sequence, outer);
  EXPECT_STREQ(report.latest_render_call_name, "vkQueueSubmit(plain-present)");
  EXPECT_EQ(report.latest_render_call_sequence, inner);
  EXPECT_EQ(report.latest_render_call_thread_id, kRender);
  EXPECT_EQ(report.latest_render_call_elapsed_ns, 1u);

  gate.NotifyCallEnd(inner, -4, kSample + 1, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample + 2, 1, &report));
  EXPECT_EQ(report.call_sequence, outer);
  EXPECT_EQ(report.latest_render_call_sequence, outer);
  EXPECT_EQ(report.last_completed_call_sequence, inner);
  EXPECT_EQ(report.last_completed_call_result, -4);
  EXPECT_FALSE(gate.Poll(kSample + 2, true, &report));
}

TEST_F(VulkanPresentNestedCallTest, EqualStartUsesSequenceAndIgnoresWorker) {
  const auto outer = gate.NotifyCallBegin("outer", kOuter, kRender);
  const auto earlier = gate.NotifyCallBegin("earlier", kOuter + 10, kRender);
  const auto later = gate.NotifyCallBegin("later", kOuter + 10, kRender);
  const auto worker = gate.NotifyCallBegin("worker", kOuter + 20, kWorker);
  ASSERT_NE(worker, 0u);
  ASSERT_TRUE(gate.SnapshotStall(kSample, 1, &report));
  EXPECT_EQ(report.call_sequence, outer);
  EXPECT_EQ(report.oldest_active_call_sequence, outer);
  EXPECT_EQ(report.latest_render_call_sequence, later);
  EXPECT_STREQ(report.latest_render_call_name, "later");

  gate.NotifyCallEnd(later, 0, kSample, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample + 1, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, earlier);
  EXPECT_STREQ(report.latest_render_call_name, "earlier");
}

TEST_F(VulkanPresentNestedCallTest, SlotReuseDoesNotKeepCompletedCallFields) {
  const auto first = gate.NotifyCallBegin("first", kOuter, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, first);
  gate.NotifyCallEnd(first, 0, kSample, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample + 1, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, 0u);
  EXPECT_EQ(report.latest_render_call_name, nullptr);
  EXPECT_EQ(report.latest_render_call_thread_id, 0u);
  EXPECT_EQ(report.latest_render_call_elapsed_ns, 0u);

  const auto next = gate.NotifyCallBegin("replacement", kSample + 2, kRender);
  // A stale completion must not clear a new record using the same slot.
  gate.NotifyCallEnd(first, -4, kSample + 3, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample + 4, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, next);
  EXPECT_STREQ(report.latest_render_call_name, "replacement");
  EXPECT_EQ(report.latest_render_call_elapsed_ns, 2u);
}

TEST_F(VulkanPresentNestedCallTest, ReactivationIgnoresOlderLifetime) {
  const auto stale = gate.NotifyCallBegin("stale", kSample - 1, kRender);
  gate.Deactivate();
  ASSERT_TRUE(gate.Activate());
  gate.NotifyFramePresented(kFrame + 1, 8, kRender);
  const auto current = gate.NotifyCallBegin("current", kOuter, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, current);
  EXPECT_STREQ(report.latest_render_call_name, "current");

  gate.NotifyCallEnd(stale, -4, kSample + 1, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample + 2, 1, &report));
  EXPECT_EQ(report.latest_render_call_sequence, current);
  EXPECT_NE(report.last_completed_call_sequence, stale);
}

TEST_F(VulkanPresentNestedCallTest, HostPresentKeepsPrimaryPriority) {
  const auto outer = gate.NotifyCallBegin("outer", kOuter, kRender);
  const auto host = gate.NotifyHostPresentBegin(kOuter + 10, kRender);
  ASSERT_TRUE(gate.SnapshotStall(kSample, 1, &report));
  EXPECT_EQ(report.stage, VulkanPresentStallStage::kInsideHostPresent);
  EXPECT_STREQ(report.call_name, "vkQueuePresentKHR(host)");
  EXPECT_EQ(report.call_sequence, host);
  EXPECT_EQ(report.latest_render_call_sequence, outer);
}

TEST(VulkanPresentNestedCallUnknownThreadTest, DoesNotGuessTheRenderThread) {
  VulkanPresentProgressGate gate;
  ASSERT_TRUE(gate.Activate());
  gate.NotifyFramePresented(1000, 1);
  const auto call = gate.NotifyCallBegin("unidentified", 2000, 42);
  VulkanPresentStallReport report;
  ASSERT_TRUE(gate.SnapshotStall(3000, 1, &report));
  EXPECT_EQ(report.call_sequence, call);
  EXPECT_EQ(report.latest_render_call_sequence, 0u);
  EXPECT_EQ(report.latest_render_call_name, nullptr);
}

}  // namespace
}  // namespace mocktail::window
