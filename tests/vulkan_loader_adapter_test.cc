#include <gtest/gtest.h>
#include <vulkan/vulkan.h>
#include "mocktail/developer-telemetry.h"
#include "mocktail/graphics/texture_wave32.h"
#include "mocktail/graphics/haswell_pci.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>

#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
SDL_Window* g_window = nullptr;
bool g_vr_handles_device = false;
unsigned g_vr_device_calls = 0;
bool g_vr_saw_wave32 = false;
bool g_inject_loss = false;
bool g_observe_wave32 = false;
bool g_host_saw_wave32 = false;
VkDevice g_fence_lost_device = VK_NULL_HANDLE;
VkDevice g_idle_lost_device = VK_NULL_HANDLE;
VkDevice g_query_lost_device = VK_NULL_HANDLE;
PFN_vkGetInstanceProcAddr g_real_instance_proc = nullptr;
PFN_vkGetDeviceProcAddr g_real_device_proc = nullptr;
std::atomic<unsigned> g_host_creates{0};
std::atomic<unsigned> g_host_destroys{0};

VKAPI_ATTR VkResult VKAPI_CALL InjectedWaitForFences(
    VkDevice device, std::uint32_t, const VkFence*, VkBool32, std::uint64_t) {
  return device == g_fence_lost_device ? VK_ERROR_DEVICE_LOST : VK_TIMEOUT;
}

VKAPI_ATTR VkResult VKAPI_CALL InjectedDeviceWaitIdle(VkDevice device) {
  if (device == g_idle_lost_device) return VK_ERROR_DEVICE_LOST;
  return reinterpret_cast<PFN_vkDeviceWaitIdle>(
      g_real_device_proc(device, "vkDeviceWaitIdle"))(device);
}

VKAPI_ATTR VkResult VKAPI_CALL InjectedGetQueryPoolResults(
    VkDevice device, VkQueryPool, std::uint32_t, std::uint32_t, std::size_t,
    void*, VkDeviceSize, VkQueryResultFlags) {
  return device == g_query_lost_device ? VK_ERROR_DEVICE_LOST : VK_NOT_READY;
}

VKAPI_ATTR VkResult VKAPI_CALL InjectedCreateSwapchain(
    VkDevice device, const VkSwapchainCreateInfoKHR*,
    const VkAllocationCallbacks*, VkSwapchainKHR* swapchain) {
  if (device == g_query_lost_device) return VK_ERROR_DEVICE_LOST;
  *swapchain = (VkSwapchainKHR)0x51;
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL InjectedDestroySwapchain(
    VkDevice, VkSwapchainKHR, const VkAllocationCallbacks*) {}

VKAPI_ATTR void VKAPI_CALL CountedDestroyDevice(
    VkDevice device, const VkAllocationCallbacks* allocator) {
  reinterpret_cast<PFN_vkDestroyDevice>(
      g_real_device_proc(device, "vkDestroyDevice"))(device, allocator);
  ++g_host_destroys;
}

PFN_vkCreateDevice g_real_create_device = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL CountedCreateDevice(
    VkPhysicalDevice gpu, const VkDeviceCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkDevice* device) {
  ++g_host_creates;
  if (g_observe_wave32) {
    for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext);
         next; next = next->pNext) {
      if (next->sType ==
          VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES &&
          reinterpret_cast<const VkPhysicalDeviceSubgroupSizeControlFeatures*>(
              next)->subgroupSizeControl == VK_TRUE)
        g_host_saw_wave32 = true;
    }
  }
  return g_real_create_device(gpu, info, allocator, device);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InjectedDeviceProc(
    VkDevice device, const char* name) {
  if (std::strcmp(name, "vkWaitForFences") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedWaitForFences);
  if (std::strcmp(name, "vkDeviceWaitIdle") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedDeviceWaitIdle);
  if (std::strcmp(name, "vkGetQueryPoolResults") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedGetQueryPoolResults);
  if (std::strcmp(name, "vkCreateSwapchainKHR") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedCreateSwapchain);
  if (std::strcmp(name, "vkDestroySwapchainKHR") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedDestroySwapchain);
  if (std::strcmp(name, "vkGetSwapchainImagesKHR") == 0) return nullptr;
  if (std::strcmp(name, "vkDestroyDevice") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(CountedDestroyDevice);
  return g_real_device_proc(device, name);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InjectedInstanceProc(
    VkInstance instance, const char* name) {
  const auto real = g_real_instance_proc(instance, name);
  if (g_inject_loss && real && std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
    g_real_device_proc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(InjectedDeviceProc);
  }
  if (real && std::strcmp(name, "vkCreateDevice") == 0) {
    g_real_create_device = reinterpret_cast<PFN_vkCreateDevice>(real);
    return reinterpret_cast<PFN_vkVoidFunction>(CountedCreateDevice);
  }
  return real;
}
}  // namespace

// Interpose only in forked fault and host feature forwarding tests.
extern "C" SDL_FunctionPointer SDLCALL SDL_Vulkan_GetVkGetInstanceProcAddr() {
  const auto real = reinterpret_cast<decltype(&SDL_Vulkan_GetVkGetInstanceProcAddr)>(
      dlsym(RTLD_NEXT, "SDL_Vulkan_GetVkGetInstanceProcAddr"));
  if (real == nullptr) return nullptr;
  const auto proc = real();
  if ((!g_inject_loss && !g_observe_wave32) || proc == nullptr) return proc;
  g_real_instance_proc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(proc);
  return reinterpret_cast<SDL_FunctionPointer>(InjectedInstanceProc);
}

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

// Model a VR-enabled executable whose hook is exported even when inactive.
// The active case deliberately reports a final error without creating a device.
extern "C" __attribute__((visibility("default"), used)) bool
mocktail_vr_xr_create_vulkan_device(
    VkPhysicalDevice, const VkDeviceCreateInfo* info,
    const VkAllocationCallbacks*, VkDevice* device, VkResult* result) {
  ++g_vr_device_calls;
  for (auto* next = static_cast<const VkBaseInStructure*>(info->pNext);
       next; next = next->pNext) {
    if (next->sType ==
        VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SUBGROUP_SIZE_CONTROL_FEATURES) {
      g_vr_saw_wave32 = true;
    }
  }
  if (!g_vr_handles_device) return false;
  *device = VK_NULL_HANDLE;
  *result = VK_ERROR_FEATURE_NOT_PRESENT;
  return true;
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

// Use the actual adapter and host driver. Capability checks are made using
// the host loader, not the adapter's emulated ETC2 feature advertisement.
int RunVrWave32Scenario(bool vr_handles_device) {
  std::FILE* log = std::tmpfile();
  if (log == nullptr || dup2(fileno(log), STDERR_FILENO) < 0) return 30;
  if (setenv("MOCKTAIL_DISABLE_ETC2_EMULATION", "0", 1) ||
      setenv("MOCKTAIL_ETC2_GPU_DECODE", "1", 1) ||
      setenv("AYAZ_ETC2_WAVE_SIZE", "32", 1)) return 31;
  g_vr_handles_device = vr_handles_device;
  g_observe_wave32 = true;
  if (!SDL_Init(SDL_INIT_VIDEO)) return kNoVulkan;
  g_window = SDL_CreateWindow("Wave32 adapter test", 64, 64,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
  if (g_window == nullptr) return kNoVulkan;
  void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
  void* host = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_LOCAL);
  if (adapter == nullptr || host == nullptr) return 32;
  const auto create_instance = reinterpret_cast<PFN_vkCreateInstance>(
      dlsym(adapter, "vkCreateInstance"));
  const auto create_device = reinterpret_cast<PFN_vkCreateDevice>(
      dlsym(adapter, "vkCreateDevice"));
  const auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
      dlsym(host, "vkGetInstanceProcAddr"));
  if (!create_instance || !create_device || !get) return 33;
  VkApplicationInfo app{};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.apiVersion = VK_API_VERSION_1_2;
  VkInstanceCreateInfo instance_info{};
  instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  instance_info.pApplicationInfo = &app;
  VkInstance instance = VK_NULL_HANDLE;
  if (create_instance(&instance_info, nullptr, &instance) != VK_SUCCESS)
    return kNoVulkan;
  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      get(instance, "vkEnumeratePhysicalDevices"));
  const auto features = reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures>(
      get(instance, "vkGetPhysicalDeviceFeatures"));
  const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      get(instance, "vkGetPhysicalDeviceProperties"));
  const auto queues = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
      get(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
  if (!enumerate || !features || !properties || !queues) return 34;
  std::uint32_t count = 0;
  if (enumerate(instance, &count, nullptr) != VK_SUCCESS || !count)
    return kNoVulkan;
  std::vector<VkPhysicalDevice> physical(count);
  if (enumerate(instance, &count, physical.data()) != VK_SUCCESS) return 35;
  for (auto gpu : physical) {
    VkPhysicalDeviceFeatures supported{};
    features(gpu, &supported);
    VkPhysicalDeviceProperties props{};
    properties(gpu, &props);
    std::uint32_t family_count = 0;
    queues(gpu, &family_count, nullptr);
    std::vector<VkQueueFamilyProperties> families(family_count);
    queues(gpu, &family_count, families.data());
    for (std::uint32_t family = 0; family < family_count; ++family) {
      constexpr VkQueueFlags required = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
      if (!families[family].queueCount ||
          (families[family].queueFlags & required) != required) continue;
      const float priority = 1.0F;
      VkDeviceQueueCreateInfo queue{};
      queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
      queue.queueFamilyIndex = family;
      queue.queueCount = 1;
      queue.pQueuePriorities = &priority;
      VkDeviceCreateInfo info{};
      info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
      info.queueCreateInfoCount = 1;
      info.pQueueCreateInfos = &queue;
      if (!vr_handles_device) {
        if (supported.textureCompressionETC2) continue;
        auto probe = info;
        mocktail::graphics::TextureWave32Request capability;
        if (!capability.Prepare(
                probe, gpu, app.apiVersion, props.apiVersion,
                reinterpret_cast<PFN_vkGetPhysicalDeviceFeatures2>(
                    get(instance, "vkGetPhysicalDeviceFeatures2")),
                reinterpret_cast<PFN_vkGetPhysicalDeviceProperties2>(
                    get(instance, "vkGetPhysicalDeviceProperties2")),
                reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
                    get(instance, "vkEnumerateDeviceExtensionProperties")))) continue;
      }
      VkDevice device = VK_NULL_HANDLE;
      const VkResult result = create_device(gpu, &info, nullptr, &device);
      if (g_vr_device_calls != 1 || g_vr_saw_wave32) return 36;
      if (vr_handles_device)
        return result == VK_ERROR_FEATURE_NOT_PRESENT && device == VK_NULL_HANDLE &&
                       g_host_creates == 0 && !g_host_saw_wave32
                   ? 0 : 37;
      if (result != VK_SUCCESS || device == VK_NULL_HANDLE) return 38;
      // Observe the actual device creation boundary independently of whether
      // the driver's decoder subsequently passes its pixel self-test.
      if (!g_host_saw_wave32 || g_host_creates == 0) return 39;
      const std::string output = ReadAll(log);
      if (output.find("ETC2 GPU decode enabled (Wave32)") != std::string::npos)
        return 0;
      // A rejected compute path must fall back visibly, not claim Wave32.
      // Real-driver pixel tests separately check decoder correctness.
      if (output.find("ETC2 Wave32 self-test failed; retrying driver default") !=
              std::string::npos &&
          (output.find("ETC2 GPU decode unavailable") != std::string::npos ||
           output.find("ETC2 GPU decode enabled (driver default)") != std::string::npos)) {
        std::fprintf(stdout, "Wave32 reached the host; driver self-test rejected it\n");
        return 0;
      }
      std::fprintf(stdout, "%s", output.c_str());
      std::fflush(stdout);
      return 39;
    }
  }
  return kNoVulkan;
}

void ExpectVrWave32Scenario(bool vr_handles_device) {
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) std::_Exit(RunVrWave32Scenario(vr_handles_device));
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  if (WEXITSTATUS(status) == kNoVulkan) {
    GTEST_SKIP() << "No compatible Vulkan device or SDL window";
  }
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(VulkanLoaderAdapterTest, DesktopWave32RequestReachesHostAfterInactiveVrHook) {
  ExpectVrWave32Scenario(false);
}

TEST(VulkanLoaderAdapterTest, ActiveVrHookOwnsDeviceCreationAndError) {
  ExpectVrWave32Scenario(true);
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

enum class LossPath { kFence, kIdleProbe, kQuery };

int RunDeviceLossScenario(LossPath path) {
  if (setenv("MOCKTAIL_DISABLE_ETC2_EMULATION", "1", 1) != 0) return 40;
  if (!SDL_Init(SDL_INIT_VIDEO)) return kNoVulkan;
  g_window = SDL_CreateWindow("adapter device loss test", 64, 64,
                              SDL_WINDOW_VULKAN | SDL_WINDOW_HIDDEN);
  if (g_window == nullptr) return kNoVulkan;
  g_inject_loss = true;
  void* adapter = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
  if (!adapter) return 41;
#define LOAD(name)                                                       \
  const auto name = reinterpret_cast<PFN_##name>(dlsym(adapter, #name)); \
  if (name == nullptr) return 42
  LOAD(vkCreateInstance);
  LOAD(vkGetInstanceProcAddr);
  LOAD(vkCreateDevice);
  LOAD(vkDestroyDevice);
  LOAD(vkWaitForFences);
  LOAD(vkGetQueryPoolResults);
  LOAD(vkCreateSwapchainKHR);
  LOAD(vkDestroySwapchainKHR);
#undef LOAD
  VkInstanceCreateInfo instance_info{};
  instance_info.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  VkInstance instance = VK_NULL_HANDLE;
  if (vkCreateInstance(&instance_info, nullptr, &instance) != VK_SUCCESS)
    return 43;
  const auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
      vkGetInstanceProcAddr(instance, "vkEnumeratePhysicalDevices"));
  std::uint32_t count = 0;
  if (!enumerate || enumerate(instance, &count, nullptr) != VK_SUCCESS ||
      count == 0) return kNoVulkan;
  std::vector<VkPhysicalDevice> physical(count);
  if (enumerate(instance, &count, physical.data()) != VK_SUCCESS) return 44;
  const auto properties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
      vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceProperties"));
  if (!properties) return 55;
  VkPhysicalDeviceProperties gpu_properties{};
  properties(physical[0], &gpu_properties);
  const bool haswell = mocktail::graphics::IsHaswellIntelPciId(
      gpu_properties.vendorID, gpu_properties.deviceID);
  const float priority = 1.F;
  VkDeviceQueueCreateInfo queue{};
  queue.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  queue.queueCount = 1;
  queue.pQueuePriorities = &priority;
  VkDeviceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  info.queueCreateInfoCount = 1;
  info.pQueueCreateInfos = &queue;
  VkDevice lost = VK_NULL_HANDLE;
  if (vkCreateDevice(physical[0], &info, nullptr, &lost) != VK_SUCCESS ||
      g_host_creates != 1) return 45;
  if (path == LossPath::kIdleProbe) {
    g_idle_lost_device = lost;
  } else if (path == LossPath::kQuery) {
    VkSwapchainCreateInfoKHR swap_info{};
    swap_info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    VkSwapchainKHR first = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(lost, &swap_info, nullptr, &first) != VK_SUCCESS)
      return 52;
    g_query_lost_device = lost;
    if (vkGetQueryPoolResults(lost, VK_NULL_HANDLE, 0, 0, 0, nullptr, 0, 0) !=
        VK_ERROR_DEVICE_LOST) return 53;
    swap_info.oldSwapchain = first;
    VkSwapchainKHR replacement = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(lost, &swap_info, nullptr, &replacement) !=
            VK_ERROR_DEVICE_LOST || replacement != VK_NULL_HANDLE) return 54;
    vkDestroySwapchainKHR(lost, first, nullptr);
  } else {
    g_fence_lost_device = lost;
    if (vkWaitForFences(lost, 0, nullptr, VK_TRUE, 0) != VK_ERROR_DEVICE_LOST)
      return 46;
    // The real teardown idle succeeds: it must not clear an observed loss.
  }
  vkDestroyDevice(lost, nullptr);
  if (g_host_destroys != 1) return 47;
  g_fence_lost_device = g_idle_lost_device = g_query_lost_device = VK_NULL_HANDLE;

  VkDevice healthy = VK_NULL_HANDLE;
  if (vkCreateDevice(physical[0], &info, nullptr, &healthy) != VK_SUCCESS ||
      g_host_creates != 2) return 48;
  if (vkWaitForFences(healthy, 0, nullptr, VK_TRUE, 0) != VK_TIMEOUT) return 49;
  vkDestroyDevice(healthy, nullptr);
  if (g_host_destroys != (haswell ? 2u : 1u)) return 50;
  VkDevice reused = VK_NULL_HANDLE;
  if (vkCreateDevice(physical[0], &info, nullptr, &reused) != VK_SUCCESS ||
      g_host_creates != (haswell ? 3u : 2u)) return 51;
  // A fresh host create may legally recycle the numeric handle on Haswell.
  if (!haswell && reused != healthy) return 56;
  return 0;
}

TEST(VulkanLoaderAdapterTest, LostDevicesAreDestroyedAndHealthyReuseRespectsHardware) {
  for (const auto path : {LossPath::kFence, LossPath::kIdleProbe, LossPath::kQuery}) {
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) std::_Exit(RunDeviceLossScenario(path));
    int status = 0;
    ASSERT_EQ(waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFEXITED(status));
    if (WEXITSTATUS(status) == kNoVulkan)
      GTEST_SKIP() << "no Vulkan window or driver here";
    EXPECT_EQ(WEXITSTATUS(status), 0) << static_cast<int>(path);
  }
}

}  // namespace
