#include "runtime/graphics_launch_policy.h"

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

TEST(HaswellRelocationLaunchTest, DefaultsToKernelRelocation) {
  ExpectRelocationDefault(Haswell, "direct-vulkan", nullptr, "0");
}
TEST(HaswellRelocationLaunchTest, PreservesExplicitOverride) {
  ExpectRelocationDefault(Haswell, "direct-vulkan", "1", "1");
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
