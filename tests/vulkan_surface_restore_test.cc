#include "window/vulkan_surface_recovery_gate.h"
#include "window/window_surface_lifecycle.h"

#include <gtest/gtest.h>

namespace mocktail::window {
namespace {
TEST(VulkanSurfaceRestoreTest, NativeRestoreDoesNotReplayObsoleteRequest) {
  WindowSurfaceLifecycle life;
  VulkanSurfaceRecoveryGate gate;
  ASSERT_TRUE(life.Activate(0x44, 1280, 720).ok());
  ASSERT_TRUE(gate.Activate());
  gate.NotifyOutOfDate();
  ASSERT_TRUE(life.Observe(0, 0, 0).ok());
  VulkanSurfaceRecoveryRequest request;
  EXPECT_FALSE(gate.TakeRebindRequest(100, &request, life.Snapshot().available));
  const auto before = gate.ErrorCount();
  ASSERT_TRUE(life.Observe(0x55, 1280, 720).ok());
  gate.AcknowledgeNativeRestore(before);
  EXPECT_FALSE(gate.TakeRebindRequest(101, &request, life.Snapshot().available));
  EXPECT_EQ(life.Snapshot().generation, 2u);
  gate.NotifyOutOfDate();
  ASSERT_TRUE(gate.TakeRebindRequest(102, &request, life.Snapshot().available));
  EXPECT_EQ(request.coalesced_error_count, 1u);
  ASSERT_TRUE(life.Recreate().ok());
  EXPECT_EQ(life.Snapshot().generation, 3u);
}
TEST(VulkanSurfaceRestoreTest, RetainsConcurrentEvidenceAndSameHandleTinyExtent) {
  WindowSurfaceLifecycle life;
  VulkanSurfaceRecoveryGate gate;
  ASSERT_TRUE(life.Activate(0x44, 1280, 720).ok());
  ASSERT_TRUE(gate.Activate());
  gate.NotifyOutOfDate();
  ASSERT_TRUE(life.Observe(0x44, 1, 1).ok());
  EXPECT_EQ(life.Snapshot().generation, 1u);
  VulkanSurfaceRecoveryRequest request;
  EXPECT_TRUE(gate.TakeRebindRequest(100, &request, life.Snapshot().available));
  gate.NotifyOutOfDate();
  const auto before = gate.ErrorCount();
  gate.NotifyOutOfDate();
  ASSERT_TRUE(life.Observe(0x55, 1280, 720).ok());
  gate.AcknowledgeNativeRestore(before);
  ASSERT_TRUE(gate.TakeRebindRequest(101, &request, life.Snapshot().available));
  EXPECT_EQ(request.coalesced_error_count, 1u);
  EXPECT_FALSE(request.retry);
}
}  // namespace
}  // namespace mocktail::window
