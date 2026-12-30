#include "runtime/graphics_launch_policy.h"
#include "mocktail/graphics/present_mode_policy.h"
#include "ui/settings_model.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string_view>

namespace mocktail {
namespace {
using graphics::PresentModePolicy;
std::vector<runtime::HostGpu> Haswell() { return {{0x8086, "i915", 0x0402}}; }
std::vector<runtime::HostGpu> Broadwell() { return {{0x8086, "i915", 0x1612}}; }

TEST(HaswellNoFifoTest, OnlySelectsSupportedNonFifoModes) {
  using graphics::FilterPresentModes;
  const std::vector<VkPresentModeKHR> both = {
      VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
      VK_PRESENT_MODE_MAILBOX_KHR};
  EXPECT_EQ(FilterPresentModes(PresentModePolicy::kFifo, both, true),
            (std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_MAILBOX_KHR}));
  EXPECT_EQ(FilterPresentModes(PresentModePolicy::kImmediate, both, true),
            (std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_IMMEDIATE_KHR}));
  EXPECT_EQ(FilterPresentModes(PresentModePolicy::kImmediate,
      {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR}, true),
      (std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_MAILBOX_KHR}));
  EXPECT_EQ(FilterPresentModes(PresentModePolicy::kMailbox,
      {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR}, true),
      (std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_IMMEDIATE_KHR}));
  EXPECT_TRUE(FilterPresentModes(PresentModePolicy::kMailbox,
      {VK_PRESENT_MODE_FIFO_KHR}, true).empty());
  EXPECT_TRUE(FilterPresentModes(PresentModePolicy::kMailbox, {}, true).empty());
  EXPECT_EQ(FilterPresentModes(PresentModePolicy::kFifo, both),
            (std::vector<VkPresentModeKHR>{VK_PRESENT_MODE_FIFO_KHR}));
}

TEST(HaswellNoFifoTest, RejectedMailboxDoesNotRetryGuestFifo) {
  VkSwapchainCreateInfoKHR info{};
  info.presentMode = VK_PRESENT_MODE_MAILBOX_KHR;
  int attempts = 0;
  EXPECT_EQ(graphics::CreateSwapchainWithPresentModeFallback(
      info, info.presentMode, [&](const VkSwapchainCreateInfoKHR& attempt) {
        ++attempts;
        EXPECT_EQ(attempt.presentMode, VK_PRESENT_MODE_MAILBOX_KHR);
        return VK_ERROR_INITIALIZATION_FAILED;
      }), VK_ERROR_INITIALIZATION_FAILED);
  EXPECT_EQ(attempts, 1);
}

TEST(HaswellNoFifoTest, SettingsOmitFifoAndResolveSavedValue) {
  const ui::Setting* source = nullptr;
  for (const auto& page : ui::SettingsPages())
    for (const auto& group : page.groups)
      for (const auto& setting : group.settings)
        if (setting.key == "graphics.present_mode") source = &setting;
  ASSERT_NE(source, nullptr);
  const auto restricted = ui::HaswellPresentModeSetting(*source);
  ASSERT_EQ(restricted.choices.size(), 3u);
  EXPECT_EQ(restricted.choices[0].value, "");
  EXPECT_EQ(restricted.choices[1].value, "mailbox");
  EXPECT_EQ(restricted.choices[2].value, "immediate");
  EXPECT_EQ(ui::ChoiceIndex(restricted, "fifo"), 1u);
  EXPECT_EQ(ui::ChoiceIndex(restricted, "auto"), 0u);
  EXPECT_EQ(ui::ChoiceIndex(*source, "fifo"), 1u);
  EXPECT_EQ(source->choices.size(), 4u);
  EXPECT_TRUE(runtime::IsSingleHaswellI915(Haswell()));
  EXPECT_FALSE(runtime::IsSingleHaswellI915(Broadwell()));
  EXPECT_FALSE(runtime::IsSingleHaswellI915(
      {{0x8086, "i915", 0x0402}, {0x1002, "amdgpu", 0x1234}}));
  EXPECT_FALSE(runtime::IsSingleHaswellI915({}));
}

TEST(HaswellNoFifoTest, LaunchClearsMesaOverrideAndKeepsOtherGpuModes) {
  struct Case {
    runtime::HostGpuDetector detector;
    const char* mode;
    bool restricted;
    PresentModePolicy expected;
  };
  for (const auto& c : {
      Case{Haswell, "auto", true, PresentModePolicy::kMailbox},
      Case{Haswell, "fifo", true, PresentModePolicy::kMailbox},
      Case{Haswell, "mailbox", true, PresentModePolicy::kMailbox},
      Case{Haswell, "immediate", true, PresentModePolicy::kImmediate},
      Case{Broadwell, "fifo", false, PresentModePolicy::kFifo}}) {
    SCOPED_TRACE(c.mode);
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      if (setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1) ||
          setenv("MOCKTAIL_GRAPHICS_BACKEND", "direct-vulkan", 1) ||
          setenv("MOCKTAIL_VR_ENABLED", "0", 1) ||
          setenv("MOCKTAIL_PRESENT_MODE", c.mode, 1) ||
          setenv("MESA_VK_WSI_PRESENT_MODE", "fifo", 1))
        std::_Exit(1);
      runtime::ProcessEnvironment env;
      auto config = runtime::RuntimeConfig::FromEnvironment(env);
      if (!runtime::ApplyGraphicsLaunchPolicy(
              &config, nullptr, nullptr, c.detector, nullptr)) std::_Exit(2);
      if (graphics::HaswellFifoDisabled() != c.restricted ||
          graphics::CachedPresentModePolicy() != c.expected ||
          getenv("MESA_VK_WSI_PRESENT_MODE") != nullptr) std::_Exit(3);
      std::_Exit(0);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}
}  // namespace
}  // namespace mocktail
