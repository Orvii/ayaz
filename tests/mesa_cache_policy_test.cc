#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

#include "runtime/graphics_launch_policy.h"

namespace mocktail::runtime {
namespace {

using Env = std::vector<std::pair<const char*, const char*>>;
constexpr const char* kDatabase = "MESA_DISK_CACHE_DATABASE";
constexpr const char* kMulti = "MESA_DISK_CACHE_MULTI_FILE";
constexpr const char* kSingle = "MESA_DISK_CACHE_SINGLE_FILE";
constexpr const char* kAngle = "MOCKTAIL_ANGLE_LIB_DIR";

void ExpectCachePolicy(const char* backend, const Env& initial,
                       const Env& expected) {
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    for (const char* key :
         {kDatabase, kMulti, kSingle, kAngle, "MOCKTAIL_EGL_LIBRARY", "MOCKTAIL_GLES_LIBRARY", "MESA_SHADER_CACHE_DISABLE",
          "MESA_SHADER_CACHE_DIR", "MESA_SHADER_CACHE_MAX_SIZE",
          "MESA_DISK_CACHE_READ_ONLY_FOZ_DBS",
          "MESA_DISK_CACHE_READ_ONLY_FOZ_DBS_DYNAMIC_LIST",
          "MOCKTAIL_VR_ENABLED", "MOCKTAIL_VR_MODE"}) {
      if (unsetenv(key) != 0) std::_Exit(10);
    }
    if (setenv("MOCKTAIL_GRAPHICS_BACKEND", backend, 1) != 0) std::_Exit(11);
    for (auto [key, value] : initial)
      if (setenv(key, value, 1) != 0) std::_Exit(12);
    RuntimeConfig config = RuntimeConfig::FromEnvironment(ProcessEnvironment{});
    const auto probe = +[] { return HostVulkanDevices::kHardware; };
    const auto gpus = +[] { return std::vector<HostGpu>{}; };
    if (!ApplyGraphicsLaunchPolicy(&config, nullptr, probe, gpus))
      std::_Exit(13);
    for (auto [key, value] : expected) {
      const char* actual = std::getenv(key);
      if (value ? (!actual || std::string(actual) != value) : actual != nullptr)
        std::_Exit(14);
    }
    std::_Exit(0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(MesaCachePolicyTest, NativeOpenGlDefaultsToDatabase) {
  ExpectCachePolicy("opengl", {},
                    {{kDatabase, "1"}, {kMulti, "0"}, {kSingle, "0"}});
}
TEST(MesaCachePolicyTest, ExplicitMultiFileIsPreserved) {
  ExpectCachePolicy("opengl", {{kMulti, "1"}},
                    {{kDatabase, nullptr}, {kMulti, "1"}, {kSingle, nullptr}});
}
TEST(MesaCachePolicyTest, ExplicitDatabaseDisableIsPreserved) {
  ExpectCachePolicy("opengl", {{kDatabase, "0"}},
                    {{kDatabase, "0"}, {kMulti, nullptr}, {kSingle, nullptr}});
}
TEST(MesaCachePolicyTest, FossilizeIsPreserved) {
  ExpectCachePolicy("opengl", {{kSingle, "1"}},
                    {{kDatabase, nullptr}, {kMulti, nullptr}, {kSingle, "1"}});
  ExpectCachePolicy(
      "opengl", {{"MESA_DISK_CACHE_READ_ONLY_FOZ_DBS", "fixture"}},
      {{kDatabase, nullptr}, {kMulti, nullptr}, {kSingle, nullptr}});
}
TEST(MesaCachePolicyTest, CacheControlsArePreserved) {
  const Env initial{{"MESA_SHADER_CACHE_DISABLE", "true"},
                    {"MESA_SHADER_CACHE_DIR", "/synthetic/cache"},
                    {"MESA_SHADER_CACHE_MAX_SIZE", "32M"}};
  auto expected = initial;
  expected.insert(expected.end(),
                  {{kDatabase, "1"}, {kMulti, "0"}, {kSingle, "0"}});
  ExpectCachePolicy("opengl", initial, expected);
}
TEST(MesaCachePolicyTest, AngleAndVrAreUnchanged) {
  const Env expected{
      {kDatabase, nullptr}, {kMulti, nullptr}, {kSingle, nullptr}};
  ExpectCachePolicy("opengl", {{kAngle, "/synthetic/angle"}}, expected);
  ExpectCachePolicy("opengl", {{"MOCKTAIL_VR_ENABLED", "1"}}, expected);
}
TEST(MesaCachePolicyTest, ExplicitLibraryInjectionIsUnchanged) {
  const Env expected{
      {kDatabase, nullptr}, {kMulti, nullptr}, {kSingle, nullptr}};
  ExpectCachePolicy("opengl", {{"MOCKTAIL_EGL_LIBRARY", "/synthetic/egl"}}, expected);
  ExpectCachePolicy("opengl", {{"MOCKTAIL_GLES_LIBRARY", "/synthetic/gles"}}, expected);
}
TEST(MesaCachePolicyTest, VulkanIsUnchanged) {
  ExpectCachePolicy(
      "direct-vulkan", {},
      {{kDatabase, nullptr}, {kMulti, nullptr}, {kSingle, nullptr}});
}

}  // namespace
}  // namespace mocktail::runtime
