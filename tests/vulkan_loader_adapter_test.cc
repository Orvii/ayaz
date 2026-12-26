#include <gtest/gtest.h>
#include <vulkan/vulkan.h>
#include "mocktail/developer-telemetry.h"

#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
mocktail::telemetry::Counters g_test_telemetry;
}

extern "C" mocktail::telemetry::Counters* mocktail_developer_telemetry_v1() {
  return &g_test_telemetry;
}

namespace {

void ExpectAdapterDispatch(bool host_first) {
  // Isolate the ELF global symbol scope for each load order. A dependency
  // such as libplacebo can load the system Vulkan library before our adapter.
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    void* host = nullptr;
    if (host_first) {
      host = dlopen(MOCKTAIL_VULKAN_HOST_FIXTURE, RTLD_NOW | RTLD_GLOBAL);
      if (host == nullptr) std::_Exit(10);
    }
    void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
    if (adapter == nullptr) {
      std::fprintf(stderr, "Vulkan adapter load failed: %s\n", dlerror());
      std::_Exit(11);
    }
    if (!host_first) {
      host = dlopen(MOCKTAIL_VULKAN_HOST_FIXTURE, RTLD_NOW | RTLD_GLOBAL);
      if (host == nullptr) std::_Exit(12);
    }
    const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(adapter, "vkGetInstanceProcAddr"));
    if (get == nullptr) std::_Exit(13);

    for (const char* name : {"vkCreateInstance", "vkGetInstanceProcAddr",
                             "vkEnumerateInstanceExtensionProperties",
                             "vkEnumerateInstanceLayerProperties"}) {
      const auto expected =
          reinterpret_cast<PFN_vkVoidFunction>(dlsym(adapter, name));
      const auto host_function =
          reinterpret_cast<PFN_vkVoidFunction>(dlsym(host, name));
      if (expected == nullptr || expected == host_function ||
          get(VK_NULL_HANDLE, name) != expected) {
        std::fprintf(stderr, "Vulkan adapter dispatch escaped to host: %s\n",
                     name);
        std::_Exit(14);
      }
    }
    std::_Exit(0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(VulkanLoaderAdapterTest, DeveloperTelemetryBridgeIsOptInAcrossElfModules) {
  for (bool enabled : {false, true}) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      if (setenv("AYAZ_DEVELOPER_TELEMETRY", enabled ? "1" : "0", 1) != 0)
        std::_Exit(20);
      g_test_telemetry.active.store(true);
      void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
      if (!adapter) std::_Exit(21);
      auto update = reinterpret_cast<PFN_vkUpdateDescriptorSets>(
          dlsym(adapter, "vkUpdateDescriptorSets"));
      if (!update) std::_Exit(22);
      // Exercise the unregistered-device early return: no driver call or
      // real Vulkan device is involved. The wrapper still times its own work.
      for (unsigned i = 0; i < 1024; ++i)
        update(VK_NULL_HANDLE, 0, nullptr, 0, nullptr);
      const auto count = g_test_telemetry.timings[
          static_cast<unsigned>(mocktail::telemetry::Metric::Descriptor)].samples.load();
      std::_Exit(count == (enabled ? 16u : 0u) ? 0 : 23);
    }
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0) << enabled;
  }
}

TEST(VulkanLoaderAdapterTest, KeepsOwnDispatchWhenHostLoadsFirst) {
  ExpectAdapterDispatch(true);
}

TEST(VulkanLoaderAdapterTest, KeepsOwnDispatchWhenAdapterLoadsFirst) {
  ExpectAdapterDispatch(false);
}

// Barriers on upscaled ETC2 images must reach the emulation to be remapped.
TEST(VulkanLoaderAdapterTest, ExportsItsOwnBarrierCommands) {
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
    if (adapter == nullptr) std::_Exit(11);
    for (const char* name : {"vkCmdPipelineBarrier", "vkCmdPipelineBarrier2",
                             "vkCmdWaitEvents", "vkCmdWaitEvents2",
                             "vkCmdSetEvent2", "vkCmdCopyImageToBuffer",
                             "vkCmdCopyImageToBuffer2", "vkCmdBlitImage",
                             "vkCmdBlitImage2", "vkDestroySampler",
                             "vkCreateDescriptorSetLayout",
                             "vkDestroyImageView", "vkUpdateDescriptorSets",
                             "vkCmdPushDescriptorSetKHR",
                             "vkCreateDescriptorUpdateTemplate",
                             "vkDestroyDescriptorUpdateTemplate",
                             "vkUpdateDescriptorSetWithTemplate",
                             "vkCmdPushDescriptorSetWithTemplateKHR"}) {
      // dlsym also searches the adapter's dependencies, such as the system
      // Vulkan loader, so check which library defines the symbol.
      Dl_info info{};
      void* symbol = dlsym(adapter, name);
      if (symbol == nullptr || dladdr(symbol, &info) == 0 ||
          info.dli_fname == nullptr ||
          std::strcmp(info.dli_fname, MOCKTAIL_VULKAN_ADAPTER) != 0) {
        std::fprintf(stderr, "Vulkan adapter lacks %s\n", name);
        std::_Exit(14);
      }
    }
    std::_Exit(0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

}  // namespace
