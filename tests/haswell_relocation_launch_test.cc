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
std::vector<HostGpu> UnknownIntel() { return {{0x8086, "i915"}}; }
std::vector<HostGpu> PassthroughHaswell() { return {{0x8086, "vfio-pci", 0x0402}}; }
std::vector<HostGpu> Amd() { return {{0x1002, "amdgpu", 0x0402}}; }

void ExpectRelocationDefault(HostGpuDetector detect, const char* backend,
                             const char* existing, const char* expected) {
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    // A user pin bypasses actual driver loading and probing. No GPU work.
    if (setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1) != 0 ||
        setenv("MOCKTAIL_GRAPHICS_BACKEND", backend, 1) != 0 ||
        unsetenv("HASVK_USERSPACE_RELOCS") != 0 ||
        (existing && setenv("HASVK_USERSPACE_RELOCS", existing, 1) != 0)) {
      std::_Exit(1);
    }
    const ProcessEnvironment environment;
    RuntimeConfig config = RuntimeConfig::FromEnvironment(environment);
    if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr, detect, nullptr)) {
      std::_Exit(2);
    }
    const char* value = std::getenv("HASVK_USERSPACE_RELOCS");
    std::_Exit(expected ? (value && std::string(value) == expected ? 0 : 3)
                        : (value == nullptr ? 0 : 4));
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(HaswellRelocationLaunchTest, OnlySingleHaswellDefaultsToFreshSurface) {
  for (auto detect : {Haswell, Broadwell, PassthroughHaswell, Amd}) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1);
      setenv("MOCKTAIL_GRAPHICS_BACKEND", "direct-vulkan", 1);
      setenv("MOCKTAIL_VR_ENABLED", "0", 1);
      unsetenv("MOCKTAIL_VULKAN_REUSE_WINDOW_SURFACE");
      ProcessEnvironment environment;
      auto config = RuntimeConfig::FromEnvironment(environment);
      if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr, detect, nullptr)) {
        std::_Exit(2);
      }
      const char* value = std::getenv("MOCKTAIL_VULKAN_REUSE_WINDOW_SURFACE");
      std::_Exit(detect == Haswell ? (value && std::string(value) == "0" ? 0 : 3)
                                  : (value == nullptr ? 0 : 4));
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}

TEST(HaswellRelocationLaunchTest, HaswellAutoFifoMatchesDriverPolicy) {
  for (const char* mode : {"auto", "mailbox"}) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1);
      setenv("MOCKTAIL_GRAPHICS_BACKEND", "direct-vulkan", 1);
      setenv("MOCKTAIL_VR_ENABLED", "0", 1);
      setenv("MOCKTAIL_PRESENT_MODE", mode, 1);
      unsetenv("MESA_VK_WSI_PRESENT_MODE");
      ProcessEnvironment environment;
      auto config = RuntimeConfig::FromEnvironment(environment);
      if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr, Haswell, nullptr)) {
        std::_Exit(2);
      }
      const bool automatic = std::string(mode) == "auto";
      const auto policy = graphics::CachedPresentModePolicy();
      const char* mesa = std::getenv("MESA_VK_WSI_PRESENT_MODE");
      const auto host = graphics::FilterPresentModes(policy,
          {VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR});
      const auto count = graphics::PreferSwapchainMinImageCount(policy, 3, 3, 0);
      const auto expected = automatic ? VK_PRESENT_MODE_FIFO_KHR : VK_PRESENT_MODE_MAILBOX_KHR;
      std::_Exit((host.size() == 1 && host.front() == expected && count == 3 &&
          (automatic ? (mesa && std::string(mesa) == "fifo") : mesa == nullptr)) ? 0 : 3);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}

TEST(HaswellRelocationLaunchTest, PreservesMesaFastClearDefaultAndExplicitSettings) {
  struct Case {
    HostGpuDetector detect;
    const char* backend;
    const char* existing;
    const char* expected;
  };
  for (const Case& test : {
           Case{Haswell, "direct-vulkan", nullptr, nullptr},
           Case{Haswell, "direct-vulkan", "nofc", "nofc"},
           Case{Haswell, "direct-vulkan", "", ""},
           Case{Haswell, "direct-vulkan", "sync", "sync"},
           Case{Broadwell, "direct-vulkan", nullptr, nullptr},
           Case{PassthroughHaswell, "direct-vulkan", nullptr, nullptr},
           Case{Amd, "direct-vulkan", nullptr, nullptr},
           Case{Haswell, "opengl", nullptr, nullptr}}) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      if (setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1) ||
          setenv("MOCKTAIL_GRAPHICS_BACKEND", test.backend, 1) ||
          setenv("MOCKTAIL_VR_ENABLED", "0", 1) ||
          unsetenv("INTEL_DEBUG") ||
          (test.existing && setenv("INTEL_DEBUG", test.existing, 1))) {
        std::_Exit(1);
      }
      ProcessEnvironment environment;
      auto config = RuntimeConfig::FromEnvironment(environment);
      if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr,
                                     test.detect, nullptr)) std::_Exit(2);
      const char* value = std::getenv("INTEL_DEBUG");
      std::_Exit(test.expected
          ? (value && std::string(value) == test.expected ? 0 : 3)
          : (value == nullptr ? 0 : 4));
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}

TEST(HaswellRelocationLaunchTest, LeavesRelocationSelectionAtMesaDefault) {
  ExpectRelocationDefault(Haswell, "direct-vulkan", nullptr, nullptr);
}
TEST(HaswellRelocationLaunchTest, PreservesExplicitOverride) {
  for (const char* existing : {"", "0", "1"}) {
    ExpectRelocationDefault(Haswell, "direct-vulkan", existing, existing);
  }
}
TEST(HaswellRelocationLaunchTest, LeavesOtherIntelGenerationUntouched) {
  ExpectRelocationDefault(Broadwell, "direct-vulkan", nullptr, nullptr);
}
TEST(HaswellRelocationLaunchTest, RequiresKnownHaswellDeviceId) {
  ExpectRelocationDefault(UnknownIntel, "direct-vulkan", nullptr, nullptr);
}
TEST(HaswellRelocationLaunchTest, LeavesPassthroughDeviceUntouched) {
  ExpectRelocationDefault(PassthroughHaswell, "direct-vulkan", nullptr, nullptr);
}
TEST(HaswellRelocationLaunchTest, LeavesOtherVendorUntouched) {
  ExpectRelocationDefault(Amd, "direct-vulkan", nullptr, nullptr);
}
TEST(HaswellRelocationLaunchTest, LeavesOpenGlUntouched) {
  ExpectRelocationDefault(Haswell, "opengl", nullptr, nullptr);
}

}  // namespace
}  // namespace mocktail::runtime
