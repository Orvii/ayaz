#include "runtime/graphics_launch_policy.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string>
#include <vector>

namespace mocktail::runtime {
namespace {

std::vector<HostGpu> Haswell() { return {{0x8086, "i915", 0x0402}}; }
std::vector<HostGpu> Broadwell() { return {{0x8086, "i915", 0x1612}}; }
std::vector<HostGpu> Multiple() {
  return {{0x8086, "i915", 0x0402}, {0x8086, "i915", 0x1612}};
}

TEST(HaswellSyncCpuDecodeTest, LegacyAsyncEnvironmentIsNotRewritten) {
  struct Case {
    HostGpuDetector detector;
    const char* backend;
    const char* vr;
    const char* inherited;
    const char* expected;
  };
  for (const auto& c : {
           Case{Haswell, "direct-vulkan", "0", "1", "1"},
           Case{Haswell, "direct-vulkan", "0", nullptr, nullptr},
           Case{Haswell, "direct-vulkan", "0", "0", "0"},
           Case{Haswell, "direct-vulkan", "1", "1", "1"},
           Case{Haswell, "opengl", "0", "1", "1"},
           Case{Broadwell, "direct-vulkan", "0", "1", "1"},
           Case{Multiple, "direct-vulkan", "0", "1", "1"},
           Case{Broadwell, "direct-vulkan", "0", nullptr, nullptr}}) {
    SCOPED_TRACE(c.backend);
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      if (setenv("VK_DRIVER_FILES", "/nonexistent/test-icd.json", 1) ||
          setenv("MOCKTAIL_GRAPHICS_BACKEND", c.backend, 1) ||
          setenv("MOCKTAIL_VR_ENABLED", c.vr, 1) ||
          unsetenv("MOCKTAIL_ETC2_ASYNC_DECODE") ||
          (c.inherited && setenv("MOCKTAIL_ETC2_ASYNC_DECODE", c.inherited, 1)))
        std::_Exit(1);
      ProcessEnvironment env;
      auto config = RuntimeConfig::FromEnvironment(env);
      if (!ApplyGraphicsLaunchPolicy(&config, nullptr, nullptr, c.detector,
                                     nullptr))
        std::_Exit(2);
      const char* actual = std::getenv("MOCKTAIL_ETC2_ASYNC_DECODE");
      const bool matches = c.expected ? actual && std::string(actual) == c.expected
                                      : actual == nullptr;
      std::_Exit(matches ? 0 : 3);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }
}

}  // namespace
}  // namespace mocktail::runtime
