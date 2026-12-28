#include "runtime/graphics_launch_policy.h"
#include "mocktail/graphics/present_mode_policy.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string>

namespace mocktail::runtime {
namespace {

std::vector<HostGpu> Haswell() { return {{0x8086, "i915", 0x0402}}; }
std::vector<HostGpu> Broadwell() { return {{0x8086, "i915", 0x1612}}; }

TEST(HaswellPresentPrecedenceTest, VsyncOffAutoAndExplicitOverrides) {
  using graphics::PresentModePolicy;
  struct Case {
    HostGpuDetector detect;
    const char* mode;
    const char* mesa;
    const char* expected_mesa;
    PresentModePolicy expected_policy;
    VkPresentModeKHR expected_mode;
    const char* expected_fifo;
  };
  for (const auto& c : {
           Case{Haswell, "auto", nullptr, "fifo",
                PresentModePolicy::kFifo, VK_PRESENT_MODE_FIFO_KHR, "1"},
           Case{Haswell, "mailbox", nullptr, nullptr,
                PresentModePolicy::kMailbox, VK_PRESENT_MODE_MAILBOX_KHR, "0"},
           Case{Haswell, "immediate", nullptr, nullptr,
                PresentModePolicy::kImmediate, VK_PRESENT_MODE_IMMEDIATE_KHR, "0"},
           Case{Haswell, "fifo", nullptr, nullptr,
                PresentModePolicy::kFifo, VK_PRESENT_MODE_FIFO_KHR, "0"},
           Case{Haswell, "auto", "mailbox", "mailbox",
                PresentModePolicy::kUnthrottled, VK_PRESENT_MODE_IMMEDIATE_KHR, "0"},
           Case{Haswell, "mailbox", "immediate", "immediate",
                PresentModePolicy::kMailbox, VK_PRESENT_MODE_MAILBOX_KHR, "0"},
           Case{Broadwell, "auto", nullptr, "immediate",
                PresentModePolicy::kUnthrottled, VK_PRESENT_MODE_IMMEDIATE_KHR, "0"}}) {
    SCOPED_TRACE(c.mode);
    SCOPED_TRACE(c.mesa ? c.mesa : "unset");
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      // A synthetic driver pin avoids GPU probing. Fork before the cached
      // present policy is first evaluated, so each case has its own cache.
      if (setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1) ||
          setenv("MOCKTAIL_GRAPHICS_BACKEND", "direct-vulkan", 1) ||
          setenv("MOCKTAIL_VR_ENABLED", "0", 1) ||
          setenv("MOCKTAIL_VSYNC", "off", 1) ||
          setenv("MOCKTAIL_FRAME_RATE_LIMIT", "unlimited", 1) ||
          setenv("MOCKTAIL_PRESENT_MODE", c.mode, 1) ||
          unsetenv("MESA_VK_WSI_PRESENT_MODE") ||
          (c.mesa && setenv("MESA_VK_WSI_PRESENT_MODE", c.mesa, 1)))
        std::_Exit(1);
      ProcessEnvironment environment;
      auto config = RuntimeConfig::FromEnvironment(environment);
      if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr, c.detect, nullptr))
        std::_Exit(2);
      const char* mesa = std::getenv("MESA_VK_WSI_PRESENT_MODE");
      const char* fifo = std::getenv("MOCKTAIL_VULKAN_HASWELL_FIFO");
      if (!fifo || std::string(fifo) != c.expected_fifo)
        std::_Exit(3);
      if (c.expected_mesa ? (!mesa || std::string(mesa) != c.expected_mesa)
                          : mesa != nullptr)
        std::_Exit(4);
      const auto policy = graphics::CachedPresentModePolicy();
      if (policy != c.expected_policy) std::_Exit(5);
      const auto modes = graphics::FilterPresentModes(
          policy, {VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_MAILBOX_KHR,
                   VK_PRESENT_MODE_IMMEDIATE_KHR});
      std::_Exit(modes.size() == 1 && modes.front() == c.expected_mode ? 0 : 6);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}

}  // namespace
}  // namespace mocktail::runtime
