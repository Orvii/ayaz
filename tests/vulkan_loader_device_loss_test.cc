#include <gtest/gtest.h>
#include <vulkan/vulkan.h>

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
bool g_inject_loss = false;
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
  if (real && std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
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

// Interpose only in the forked fault test; all other lookups use SDL as usual.
extern "C" SDL_FunctionPointer SDLCALL SDL_Vulkan_GetVkGetInstanceProcAddr() {
  const auto real = reinterpret_cast<decltype(&SDL_Vulkan_GetVkGetInstanceProcAddr)>(
      dlsym(RTLD_NEXT, "SDL_Vulkan_GetVkGetInstanceProcAddr"));
  if (real == nullptr) return nullptr;
  const auto proc = real();
  if (!g_inject_loss || proc == nullptr) return proc;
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
constexpr int kNoVulkan = 77;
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
    // A later successful host result cannot revive the lost logical device.
    g_query_lost_device = VK_NULL_HANDLE;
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
  if (g_host_destroys != 1) return 50;
  VkDevice reused = VK_NULL_HANDLE;
  if (vkCreateDevice(physical[0], &info, nullptr, &reused) != VK_SUCCESS ||
      g_host_creates != 2 || reused != healthy) return 51;
  return 0;
}

TEST(VulkanLoaderDeviceLossTest, LostDevicesAreDestroyedAndHealthyDevicesReused) {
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
