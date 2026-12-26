#include <gtest/gtest.h>
#include <vulkan/vulkan.h>
#include "mocktail/developer-telemetry.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
SDL_Window* g_window = nullptr;
}  // namespace

// The adapter asks the host process for its window through these.
extern "C" __attribute__((visibility("default"), used)) void*
mocktail_window_backend_window() {
  return g_window;
}

extern "C" __attribute__((visibility("default"), used)) bool
mocktail_window_uses_direct_vulkan() {
  return true;
}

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

constexpr int kNoVulkan = 77;

std::string ReadAll(std::FILE* file) {
  std::string text;
  char buffer[4096];
  std::rewind(file);
  for (size_t read = 0;
       (read = std::fread(buffer, 1, sizeof(buffer), file)) != 0;) {
    text.append(buffer, read);
  }
  return text;
}

// Game instance, a library's instance and device, then the game leaving.
int RunLibraryDeviceScenario() {
  std::FILE* log = std::tmpfile();
  if (log == nullptr || dup2(fileno(log), STDERR_FILENO) < 0) return 10;
  if (!SDL_Init(SDL_INIT_VIDEO)) return kNoVulkan;
  g_window = SDL_CreateWindow("adapter test", 64, 64,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
  if (g_window == nullptr) return kNoVulkan;
  void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
  if (adapter == nullptr) return 11;
#define LOAD(name)                                                       \
  const auto name = reinterpret_cast<PFN_##name>(dlsym(adapter, #name)); \
  if (name == nullptr) return 12
  LOAD(vkCreateInstance);
  LOAD(vkDestroyInstance);
  LOAD(vkGetInstanceProcAddr);
  LOAD(vkCreateDevice);
  LOAD(vkDestroyDevice);
  LOAD(vkGetDeviceQueue);
  LOAD(vkQueueSubmit);
#undef LOAD

  VkInstanceCreateInfo instance_info{};
  instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  VkInstance game = VK_NULL_HANDLE;
  VkInstance library = VK_NULL_HANDLE;
  if (vkCreateInstance(&instance_info, nullptr, &game) != VK_SUCCESS) {
    return kNoVulkan;
  }
  if (vkCreateInstance(&instance_info, nullptr, &library) != VK_SUCCESS) {
    return 13;
  }
  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      vkGetInstanceProcAddr(library, "vkEnumeratePhysicalDevices"));
  std::uint32_t count = 0;
  if (enumerate == nullptr ||
      enumerate(library, &count, nullptr) != VK_SUCCESS || count == 0) {
    return kNoVulkan;
  }
  std::vector<VkPhysicalDevice> physical(count);
  if (enumerate(library, &count, physical.data()) != VK_SUCCESS) return 14;

  const float priority = 1.0F;
  VkDeviceQueueCreateInfo queue_info{};
  queue_info.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queue_info.queueCount = 1;
  queue_info.pQueuePriorities = &priority;
  VkDeviceCreateInfo device_info{};
  device_info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  device_info.queueCreateInfoCount = 1;
  device_info.pQueueCreateInfos = &queue_info;
  VkDevice device = VK_NULL_HANDLE;
  if (vkCreateDevice(physical[0], &device_info, nullptr, &device) !=
      VK_SUCCESS) {
    return 15;
  }
  if (ReadAll(log).find("VkDevice created for a nested caller") ==
      std::string::npos) {
    return 20;  // the library's device was adopted as the game's
  }
  VkQueue queue = VK_NULL_HANDLE;
  vkGetDeviceQueue(device, 0, 0, &queue);
  if (queue == VK_NULL_HANDLE) return 16;
  if (vkQueueSubmit(queue, 0, nullptr, VK_NULL_HANDLE) != VK_SUCCESS) return 17;

  vkDestroyInstance(game, nullptr);
  if (vkQueueSubmit(queue, 0, nullptr, VK_NULL_HANDLE) != VK_SUCCESS) {
    return 21;  // the game leaving took the library's queue with it
  }
  vkDestroyDevice(device, nullptr);
  vkDestroyInstance(library, nullptr);
  return 0;
}

TEST(VulkanLoaderAdapterTest, ALibrarysDeviceOutlivesTheGamesInstance) {
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    std::_Exit(RunLibraryDeviceScenario());
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  if (WEXITSTATUS(status) == kNoVulkan) {
    GTEST_SKIP() << "no Vulkan window or driver here";
  }
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

}  // namespace
