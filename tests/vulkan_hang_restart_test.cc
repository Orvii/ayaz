#include "window/vulkan_hang_restart_gate.h"
#include "runtime/running_instance.h"

#include <gtest/gtest.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <sys/file.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <thread>

namespace mocktail::window {
namespace {

TEST(VulkanHangRestartTest, RequiresContinuousSameFocusedHostPresent) {
  VulkanHangRestartGate gate;
  constexpr uint64_t t = VulkanHangRestartGate::kThresholdNs;
  VulkanPresentStallReport report;
  report.stage = VulkanPresentStallStage::kInsideHostPresent;
  report.call_sequence = 1;
  report.frame_count = 123;
  report.thread_id = report.last_present_thread_id = 42;
  report.elapsed_ns = 400'000'000;
  EXPECT_FALSE(gate.Observe(1, true, &report));
  EXPECT_FALSE(gate.Observe(t, true, &report));
  report.elapsed_ns = t;
  EXPECT_FALSE(gate.Observe(t + 1, false, &report));
  EXPECT_FALSE(gate.Observe(t + 2, true, &report));
  ++report.call_sequence;
  EXPECT_FALSE(gate.Observe(2 * t + 2, true, &report));
  ++report.frame_count;
  EXPECT_FALSE(gate.Observe(3 * t + 2, true, &report));
  EXPECT_FALSE(gate.Observe(4 * t + 1, true, &report));
  EXPECT_TRUE(gate.Observe(4 * t + 2, true, &report));
  EXPECT_FALSE(gate.Observe(4 * t + 3, true, nullptr));
  EXPECT_FALSE(gate.Observe(5 * t + 3, true, &report));
  report.stage = VulkanPresentStallStage::kInsideVulkanCall;
  EXPECT_FALSE(gate.Observe(6 * t + 3, true, &report));
  report.stage = VulkanPresentStallStage::kInsideHostPresent;
  report.thread_id = 43;
  EXPECT_FALSE(gate.Observe(7 * t + 3, true, &report));
}

TEST(VulkanHangRestartTest, RecognizesAdapterPresentButNotOtherCalls) {
  VulkanHangRestartGate gate;
  constexpr uint64_t t = VulkanHangRestartGate::kThresholdNs;
  VulkanPresentStallReport report;
  report.stage = VulkanPresentStallStage::kInsideVulkanCall;
  report.call_name = "vkQueuePresentKHR(adapter)";
  report.call_sequence = 7;
  report.frame_count = 123;
  report.thread_id = report.last_present_thread_id = 42;
  report.elapsed_ns = 400'000'000;
  EXPECT_FALSE(gate.Observe(1, true, &report));
  report.elapsed_ns = t;
  EXPECT_FALSE(gate.Observe(t, true, &report));
  EXPECT_TRUE(gate.Observe(t + 1, true, &report));
  report.call_name = "vkWaitForFences";
  EXPECT_FALSE(gate.Observe(2 * t + 1, true, &report));
  report.call_name = "vkQueuePresentKHR(adapter)";
  EXPECT_FALSE(gate.Observe(3 * t + 1, true, &report));
  // Host-present sequence numbers use a different counter. Never combine
  // time from different stages, even if their numeric IDs match.
  report.stage = VulkanPresentStallStage::kInsideHostPresent;
  EXPECT_FALSE(gate.Observe(4 * t + 1, true, &report));
  EXPECT_TRUE(gate.Observe(5 * t + 1, true, &report));
}

TEST(VulkanHangRestartTest, HelperRestartsOnlyAfterExitAndClosesInheritedFds) {
  char directory[] = "/tmp/ayaz-hang-restart-test.XXXXXX";
  ASSERT_NE(mkdtemp(directory), nullptr);
  const auto root = std::filesystem::path(directory);
  const auto marker = root / "restarted";
  const auto lock = root / "instance.lock";
  // Model the fork-only logger retaining the old process's lock after exit.
  const int held = open(lock.c_str(), O_CREAT | O_RDWR, 0600);
  ASSERT_GE(held, 0);
  ASSERT_EQ(flock(held, LOCK_EX | LOCK_NB), 0);
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    const int fd = open("/dev/null", O_RDONLY);
    if (fd < 0 || dup2(fd, 97) != 97) std::_Exit(2);
    if (fd != 97) close(fd);
    runtime::LaunchCommand command;
    command.arguments = {"sh", "-c",
      "test \"$MOCKTAIL_VULKAN_HANG_RESTARTED\" = 1 && "
      "test ! -e /proc/self/fd/97 && test ! -e \"/proc/$2/fd/97\" && "
      "printf ok > \"$1\"", "sh", marker.string(), std::to_string(getpid())};
    command.environment = {"PATH=/usr/bin:/bin"};
    if (!runtime::ArmVulkanHangRestart("/bin/sh", std::move(command), {lock})) std::_Exit(77);
    if (!runtime::VulkanHangRestartArmed() || std::filesystem::exists(marker)) std::_Exit(3);
    runtime::RequestVulkanHangRestart();
    std::_Exit(4);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  if (WEXITSTATUS(status) == 77) {
    close(held);
    std::filesystem::remove_all(root);
    GTEST_SKIP() << "pidfd or close_range not supported";
  }
  EXPECT_EQ(WEXITSTATUS(status), EXIT_FAILURE);
  std::this_thread::sleep_for(std::chrono::milliseconds(250));
  EXPECT_FALSE(std::filesystem::exists(marker));
  close(held);
  for (int i = 0; i < 100 && !std::filesystem::exists(marker); ++i) {
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  EXPECT_TRUE(std::filesystem::exists(marker));
  std::filesystem::remove_all(root);
}

TEST(VulkanHangRestartTest, RestartMarkerPreventsSecondHelper) {
  runtime::LaunchCommand command;
  command.arguments = {"sh"};
  command.environment = {"MOCKTAIL_VULKAN_HANG_RESTARTED=1"};
  EXPECT_FALSE(runtime::ArmVulkanHangRestart("/bin/sh", std::move(command)));
  EXPECT_FALSE(runtime::VulkanHangRestartArmed());
}

}  // namespace
}  // namespace mocktail::window
