// Executes the production adapter against a synthetic host, without SDL video
// initialization, a physical GPU, a game image, or a Vulkan driver/ICD.
#include <gtest/gtest.h>
#include "../src/graphics/haswell_robust_buffers.h"
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cstring>

namespace {
void* fixture;
PFN_vkGetInstanceProcAddr host_get;
}
// These executable exports replace only the SDL boundary used by the adapter.
// All device/WSI behavior under test still passes through production wrappers.
extern "C" {
void* mocktail_window_backend_window() { return reinterpret_cast<void*>(1); }
bool mocktail_window_uses_direct_vulkan() { return true; }
bool SDLCALL SDL_Vulkan_LoadLibrary(const char*) { return true; }
void SDLCALL SDL_Vulkan_UnloadLibrary() {}
SDL_FunctionPointer SDLCALL SDL_Vulkan_GetVkGetInstanceProcAddr() {
  return reinterpret_cast<SDL_FunctionPointer>(host_get);
}
const char* const* SDLCALL SDL_Vulkan_GetInstanceExtensions(Uint32* count) {
  static const char* names[] = {VK_KHR_SURFACE_EXTENSION_NAME};
  *count = 1;
  return names;
}
}
namespace {
template <typename T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
struct Adapter {
  void* library = nullptr;
  VkInstance instance = VK_NULL_HANDLE;
  VkDevice device = VK_NULL_HANDLE;
  VkQueue queue = VK_NULL_HANDLE;
  using Configure = void (*)(int, int);
  using Counter = unsigned (*)(unsigned);
  using Complete = void (*)(VkFence);
  Configure configure = nullptr;
  Counter counter = nullptr;
  Complete complete = nullptr;
  template <typename T> T Get(const char* name) {
    // Device commands must use the adapter's actual dispatch entrypoint;
    // dlsym can otherwise silently return its system-loader dependency.
    if (device != VK_NULL_HANDLE && std::strcmp(name, "vkGetInstanceProcAddr") != 0) {
      auto get = reinterpret_cast<PFN_vkGetDeviceProcAddr>(dlsym(library, "vkGetDeviceProcAddr"));
      if (get) return reinterpret_cast<T>(get(device, name));
    }
    return reinterpret_cast<T>(dlsym(library, name));
  }
  bool Initialize(unsigned queue_count = 1, bool device_group = false,
                  const char* upscale = "1", bool robust = false,
                  bool robust_supported = true, bool features2 = false,
                  bool default_robust = false) {
    fixture = dlopen(MOCKTAIL_HASWELL_HOST_FIXTURE, RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
    if (!fixture) { std::fprintf(stderr, "fixture: %s\n", dlerror()); return false; }
    host_get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(fixture, "vkGetInstanceProcAddr"));
    configure = reinterpret_cast<Configure>(dlsym(fixture, "haswell_fixture_configure"));
    counter = reinterpret_cast<Counter>(dlsym(fixture, "haswell_fixture_counter"));
    complete = reinterpret_cast<Complete>(dlsym(fixture, "haswell_fixture_complete"));
    if (!host_get || !configure || !counter || !complete) return false;
    configure(0, 0);
    auto set_queues = reinterpret_cast<void (*)(uint32_t)>(dlsym(fixture, "haswell_fixture_queue_count"));
    if (!set_queues || queue_count < 1 || queue_count > 2) return false;
    set_queues(queue_count);
    auto support_robust = reinterpret_cast<void (*)(int)>(dlsym(fixture, "haswell_fixture_robust_support"));
    if (!support_robust) return false;
    support_robust(robust_supported);
    if (default_robust) unsetenv("MOCKTAIL_HASWELL_ROBUST_BUFFERS");
    else setenv("MOCKTAIL_HASWELL_ROBUST_BUFFERS", robust ? "1" : "0", 1);
    setenv("MOCKTAIL_ETC2_ASYNC_DECODE", "1", 1);
    unsetenv("MOCKTAIL_ETC2_GPU_DECODE");
    setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "0", 1);
    setenv("MOCKTAIL_VULKAN_HASWELL_NO_FIFO", "1", 1);
    setenv("MOCKTAIL_PRESENT_MODE", "mailbox", 1);
    setenv("MOCKTAIL_VR_ENABLED", "0", 1);
    setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", upscale, 1);
    library = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
    if (!library) { std::fprintf(stderr, "adapter: %s\n", dlerror()); return false; }
    auto create_instance = Get<PFN_vkCreateInstance>("vkCreateInstance");
    auto create_device = Get<PFN_vkCreateDevice>("vkCreateDevice");
    auto get_queue = Get<PFN_vkGetDeviceQueue>("vkGetDeviceQueue");
    if (!create_instance || !create_device || !get_queue) return false;
    VkInstanceCreateInfo instance_info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    if (create_instance(&instance_info, nullptr, &instance) != VK_SUCCESS) return false;
    auto get = Get<PFN_vkGetInstanceProcAddr>("vkGetInstanceProcAddr");
    if (!get || !get(instance, "vkGetPhysicalDeviceSurfacePresentModesKHR") ||
        !get(instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) return false;
    const float priorities[] = {1, 1};
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueCount = queue_count;
    queue_info.pQueuePriorities = priorities;
    VkDeviceCreateInfo info{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    info.queueCreateInfoCount = 1;
    info.pQueueCreateInfos = &queue_info;
    VkPhysicalDeviceTimelineSemaphoreFeatures timeline{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    timeline.timelineSemaphore = VK_TRUE;
    info.pNext = &timeline;
    const VkPhysicalDevice physical = Handle<VkPhysicalDevice>(2);
    VkDeviceGroupDeviceCreateInfo group{VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO};
    group.physicalDeviceCount = 1;
    group.pPhysicalDevices = &physical;
    group.pNext = &timeline;
    if (device_group) info.pNext = &group;
    VkPhysicalDeviceFeatures2 root{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (features2) { root.pNext = const_cast<void*>(info.pNext); info.pNext = &root; }
    if (create_device(physical, &info, nullptr, &device) != VK_SUCCESS) return false;
    if (root.features.robustBufferAccess) return false;
    get_queue(device, 0, 0, &queue);
    return queue != VK_NULL_HANDLE;
  }
  VkResult Create(VkSwapchainKHR* out, VkSwapchainKHR old = VK_NULL_HANDLE) {
    VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    info.surface = Handle<VkSurfaceKHR>(5);
    info.minImageCount = 2;
    info.imageFormat = VK_FORMAT_R8G8B8A8_UNORM;
    info.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    info.imageExtent = {64, 64};
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    info.oldSwapchain = old;
    return Get<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR")(device, &info, nullptr, out);
  }
  void Present(VkSwapchainKHR chain) {
    uint32_t index = 0;
    VkSemaphore ready = Handle<VkSemaphore>(60);
    VkPresentInfoKHR info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &ready;
    info.swapchainCount = 1;
    info.pSwapchains = &chain;
    info.pImageIndices = &index;
    ASSERT_EQ(Get<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(queue, &info), VK_SUCCESS);
  }
};

void Isolated(const std::function<void(Adapter&)>& scenario,
              unsigned queue_count = 1, bool device_group = false,
              const char* upscale = "1", bool robust = false,
              bool robust_supported = true, bool features2 = false,
                  bool default_robust = false) {
  std::fflush(nullptr);
  pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    alarm(15);
    Adapter adapter;
    if (!adapter.Initialize(queue_count, device_group, upscale, robust, robust_supported, features2, default_robust)) std::_Exit(80);
    scenario(adapter);
    std::fflush(nullptr);
    std::_Exit(::testing::Test::HasFailure() ? 81 : 0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status)) << "child status=" << status;
  EXPECT_EQ(WEXITSTATUS(status), 0);
}

TEST(HaswellAdapterIntegration, RobustBufferDiagnosticReachesHostOnlyWhenSupportedAndRequested) {
  for (bool features2 : {false, true}) {
    for (bool requested : {false, true}) {
      for (bool supported : {false, true}) {
        Isolated([=](Adapter& a) {
          EXPECT_EQ(a.counter(21), unsigned(requested && supported));
          EXPECT_EQ(a.counter(10), 1u);
        }, 1, false, "1", requested, supported, features2);
      }
    }
  }
}

TEST(HaswellAdapterIntegration, RobustBufferDefaultRequiresHostSupport) {
  for (bool supported : {false, true}) {
    Isolated([=](Adapter& a) {
      EXPECT_EQ(a.counter(21), unsigned(supported));
    }, 1, false, "1", false, supported, true, true);
  }
}

TEST(HaswellRobustBufferRequestTest, RefusesUpdateAfterBindAndUnownedPrefix) {
  mocktail::graphics::detail::HaswellRobustBufferRequest request;
  VkPhysicalDeviceFeatures2 root{};
  root.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
  VkPhysicalDeviceDescriptorIndexingFeatures indexing{};
  indexing.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DESCRIPTOR_INDEXING_FEATURES;
  indexing.descriptorBindingStorageBufferUpdateAfterBind = VK_TRUE;
  root.pNext = &indexing;
  VkDeviceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  info.pNext = &root;
  EXPECT_FALSE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &root);
  EXPECT_FALSE(root.features.robustBufferAccess);
  indexing.descriptorBindingStorageBufferUpdateAfterBind = VK_FALSE;
  indexing.pNext = nullptr;
  root.pNext = nullptr;
  indexing.pNext = &root;
  info.pNext = &indexing;
  EXPECT_FALSE(request.Prepare(info, true));
  EXPECT_EQ(info.pNext, &indexing);
  EXPECT_FALSE(root.features.robustBufferAccess);
}

TEST(HaswellAdapterIntegration, MultipleQueuesDoNotUseSingleQueuePresentBridge) {
  Isolated([](Adapter& a) {
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    ASSERT_EQ(a.Create(&chain), VK_SUCCESS);
    a.Present(chain);
    EXPECT_EQ(a.counter(4), 1u);
    EXPECT_EQ(a.counter(12), 0u) << "no synthetic single-queue bridge";
  }, 2);
}
TEST(HaswellAdapterIntegration, DeviceGroupDoesNotUseSingleQueuePresentBridge) {
  Isolated([](Adapter& a) {
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    ASSERT_EQ(a.Create(&chain), VK_SUCCESS);
    a.Present(chain);
    EXPECT_EQ(a.counter(4), 1u);
    EXPECT_EQ(a.counter(12), 0u) << "no synthetic device-group bridge";
  }, 1, true);
}
TEST(HaswellAdapterIntegration, GuestFifoIsReplacedBySupportedMailbox) {
  Isolated([](Adapter& a) {
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    ASSERT_EQ(a.Create(&chain), VK_SUCCESS);
    EXPECT_EQ(a.counter(0), 1u);
    EXPECT_EQ(a.counter(1), unsigned(VK_PRESENT_MODE_MAILBOX_KHR));
  });
}
TEST(HaswellAdapterIntegration, FifoOnlySurfaceFailsBeforeHostCreation) {
  Isolated([](Adapter& a) {
    a.configure(1, 0);
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    EXPECT_NE(a.Create(&chain), VK_SUCCESS);
    EXPECT_EQ(a.counter(0), 0u);
  });
}
TEST(HaswellAdapterIntegration, FailedMailboxNeverRetriesGuestFifo) {
  Isolated([](Adapter& a) {
    a.configure(0, 1);
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    EXPECT_NE(a.Create(&chain), VK_SUCCESS);
    EXPECT_EQ(a.counter(0), 1u);
    EXPECT_EQ(a.counter(1), unsigned(VK_PRESENT_MODE_MAILBOX_KHR));
  });
}
TEST(HaswellAdapterIntegration, ExtendedDependencyKeepsGuestBarrierAndNoPrelude) {
  Isolated([](Adapter& a) {
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    VkCommandPool pool = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkCreateCommandPool>("vkCreateCommandPool")(a.device, &pool_info, nullptr, &pool), VK_SUCCESS);
    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(a.device, &allocation, &command), VK_SUCCESS);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    ASSERT_EQ(a.Get<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(command, &begin), VK_SUCCESS);
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_3D;
    image_info.format = VK_FORMAT_R8G8_UNORM;
    image_info.extent = {256, 256, 64};
    image_info.mipLevels = image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkCreateImage>("vkCreateImage")(a.device, &image_info, nullptr, &image), VK_SUCCESS);
    VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
    barrier.srcStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    barrier.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    barrier.image = image;
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    // Synthetic boundary test: the fixture records an opaque, non-null chain.
    // It does not claim support for this extension on physical Haswell.
    VkMemoryRangeBarriersInfoKHR extension{VK_STRUCTURE_TYPE_MEMORY_RANGE_BARRIERS_INFO_KHR};
    VkDependencyInfo info{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
    info.pNext = &extension;
    info.imageMemoryBarrierCount = 1;
    info.pImageMemoryBarriers = &barrier;
    auto pipeline_barrier = a.Get<PFN_vkCmdPipelineBarrier2>("vkCmdPipelineBarrier2");
    ASSERT_NE(pipeline_barrier, nullptr);
    pipeline_barrier(command, &info);
    EXPECT_EQ(a.counter(16), 1u);
    EXPECT_EQ(a.counter(18), 1u);
    EXPECT_EQ(a.counter(17), 0u);
    // An ordinary dependency still receives the compatibility repair.
    info.pNext = nullptr;
    pipeline_barrier(command, &info);
    EXPECT_EQ(a.counter(16), 2u);
    EXPECT_EQ(a.counter(17), 1u);
    EXPECT_EQ(barrier.dstAccessMask, 0u);
    ASSERT_EQ(a.Get<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(command), VK_SUCCESS);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    EXPECT_EQ(a.Get<PFN_vkQueueSubmit>("vkQueueSubmit")(a.queue, 1, &submit, VK_NULL_HANDLE), VK_SUCCESS);
    // First use carried an extension; do not synthesize its initial layout.
    EXPECT_EQ(a.counter(19), 0u);
  });
}
TEST(HaswellAdapterIntegration, HaswellUpscaleStepsDownAndRecovers) {
  Isolated([](Adapter& a) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
    info.extent = {64, 64, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    auto create = a.Get<PFN_vkCreateImage>("vkCreateImage");
    auto destroy = a.Get<PFN_vkDestroyImage>("vkDestroyImage");
    ASSERT_TRUE(create && destroy);
    std::vector<VkImage> images;
    // A 256 MiB synthetic local heap: 8 MiB for 4x, 16 MiB total.
    // A 64px image with one guest mip costs 336 KiB at 4x, 80 KiB at 2x.
    for (unsigned i = 0; i < 129; ++i) {
      VkImage image = VK_NULL_HANDLE;
      ASSERT_EQ(create(a.device, &info, nullptr, &image), VK_SUCCESS);
      images.push_back(image);
      EXPECT_EQ(a.counter(20), i < 24 ? 256u : i < 128 ? 128u : 64u)
          << "image " << i;
    }
    for (auto image : images) destroy(a.device, image, nullptr);
    VkImage recovered = VK_NULL_HANDLE;
    ASSERT_EQ(create(a.device, &info, nullptr, &recovered), VK_SUCCESS);
    EXPECT_EQ(a.counter(20), 256u);
    destroy(a.device, recovered, nullptr);
  }, 1, false, "4");
}
TEST(HaswellAdapterIntegration, Etc2ImageReachesHostAsDecodedFormat) {
  Isolated([](Adapter& a) {
    VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
    info.extent = {4, 4, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkCreateImage>("vkCreateImage")(a.device, &info, nullptr, &image), VK_SUCCESS);
    EXPECT_EQ(a.counter(5), unsigned(VK_FORMAT_R8G8B8A8_UNORM));
    EXPECT_EQ(a.counter(6), 0u);
  });
}

TEST(HaswellAdapterIntegration, ForcedSyncUploadIgnoresInheritedAsyncOverride) {
  Isolated([](Adapter& a) {
    VkBufferCreateInfo buffer_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    buffer_info.size = 16;
    buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    VkBuffer buffer = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkCreateBuffer>("vkCreateBuffer")(a.device, &buffer_info, nullptr, &buffer), VK_SUCCESS);
    VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocate.allocationSize = 4096;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkAllocateMemory>("vkAllocateMemory")(a.device, &allocate, nullptr, &memory), VK_SUCCESS);
    ASSERT_EQ(a.Get<PFN_vkBindBufferMemory>("vkBindBufferMemory")(a.device, buffer, memory, 0), VK_SUCCESS);
    void* mapped = nullptr;
    ASSERT_EQ(a.Get<PFN_vkMapMemory>("vkMapMemory")(a.device, memory, 0, 16, 0, &mapped), VK_SUCCESS);
    std::memset(mapped, 0, 16);
    VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
    image_info.extent = {4, 4, 1};
    image_info.mipLevels = image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkCreateImage>("vkCreateImage")(a.device, &image_info, nullptr, &image), VK_SUCCESS);
    VkCommandBufferAllocateInfo commands{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commands.commandPool = Handle<VkCommandPool>(90);
    commands.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    ASSERT_EQ(a.Get<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(a.device, &commands, &command), VK_SUCCESS);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    ASSERT_EQ(a.Get<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(command, &begin), VK_SUCCESS);
    VkBufferImageCopy copy{};
    copy.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    copy.imageSubresource.layerCount = 1;
    copy.imageExtent = {4, 4, 1};
    a.Get<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
    ASSERT_EQ(a.Get<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(command), VK_SUCCESS);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
    ASSERT_EQ(a.Get<PFN_vkQueueSubmit>("vkQueueSubmit")(a.queue, 1, &submit, Handle<VkFence>(91)), VK_SUCCESS);
    EXPECT_EQ(a.counter(10), 1u) << "the guest explicitly enabled timeline support";
    EXPECT_EQ(a.counter(7), 0u) << "Haswell must not create an asynchronous CPU timeline";
    EXPECT_GT(a.counter(9), 0u) << "the upload must actually reach the host";
    EXPECT_EQ(a.counter(8), 0u) << "synchronous preparation must not forward a CPU timeline wait";
  });
}

void AcquireRetirement(Adapter& a, bool modern_acquire, unsigned submit_variant,
                       bool reset_fence) {
  VkSwapchainKHR old = VK_NULL_HANDLE, successor = VK_NULL_HANDLE;
  ASSERT_EQ(a.Create(&old), VK_SUCCESS);
  a.Present(old);
  ASSERT_EQ(a.Create(&successor, old), VK_SUCCESS);
  a.Present(successor);
  const VkSemaphore acquired = Handle<VkSemaphore>(70);
  const VkFence fence = Handle<VkFence>(71);
  uint32_t index = 0;
  VkResult acquired_result;
  if (modern_acquire) {
    VkAcquireNextImageInfoKHR info{VK_STRUCTURE_TYPE_ACQUIRE_NEXT_IMAGE_INFO_KHR};
    info.swapchain = successor;
    info.semaphore = acquired;
    info.deviceMask = 1;
    acquired_result = a.Get<PFN_vkAcquireNextImage2KHR>("vkAcquireNextImage2KHR")(a.device, &info, &index);
  } else {
    acquired_result = a.Get<PFN_vkAcquireNextImageKHR>("vkAcquireNextImageKHR")(a.device, successor, 0, acquired, VK_NULL_HANDLE, &index);
  }
  ASSERT_TRUE(acquired_result == VK_SUCCESS || acquired_result == VK_SUBOPTIMAL_KHR);
  if (submit_variant == 0) {
    const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &acquired;
    info.pWaitDstStageMask = &stage;
    ASSERT_EQ(a.Get<PFN_vkQueueSubmit>("vkQueueSubmit")(a.queue, 1, &info, fence), VK_SUCCESS);
  } else {
    VkSemaphoreSubmitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO};
    wait.semaphore = acquired;
    wait.stageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
    VkSubmitInfo2 info{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    info.waitSemaphoreInfoCount = 1;
    info.pWaitSemaphoreInfos = &wait;
    const char* name = submit_variant == 1 ? "vkQueueSubmit2" : "vkQueueSubmit2KHR";
    ASSERT_EQ(a.Get<PFN_vkQueueSubmit2>(name)(a.queue, 1, &info, fence), VK_SUCCESS);
  }
  a.Get<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(a.device, old, nullptr);
  EXPECT_EQ(a.counter(2), 0u) << "host destruction must await successor proof";
  EXPECT_EQ(a.Get<PFN_vkGetFenceStatus>("vkGetFenceStatus")(a.device, fence), VK_NOT_READY);
  EXPECT_EQ(a.counter(2), 0u);
  if (reset_fence) ASSERT_EQ(a.Get<PFN_vkResetFences>("vkResetFences")(a.device, 1, &fence), VK_SUCCESS);
  a.complete(fence);
  ASSERT_EQ(a.Get<PFN_vkGetFenceStatus>("vkGetFenceStatus")(a.device, fence), VK_SUCCESS);
  // After actual successor completion, Haswell retirement must finish
  // on the caller before the completion wrapper returns.
  EXPECT_EQ(a.counter(2), reset_fence ? 0u : 1u);
  EXPECT_EQ(a.counter(11), 0u);
}
TEST(HaswellAdapterIntegration, UnlinkedDestroyFinishesInlineWithoutDroppingOwnedWait) {
  Isolated([](Adapter& a) {
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    ASSERT_EQ(a.Create(&chain), VK_SUCCESS);
    a.Present(chain);
    a.Get<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(a.device, chain, nullptr);
    EXPECT_EQ(a.counter(2), 1u);
    EXPECT_EQ(a.counter(11), 0u);
    EXPECT_EQ(a.counter(3), 0u) << "unproven WSI wait must remain owned";
  });
}
TEST(HaswellAdapterIntegration, AcquireAndGuestFenceReleaseLinkedSwapchain) {
  Isolated([](Adapter& a) { AcquireRetirement(a, false, 0, false); });
}
TEST(HaswellAdapterIntegration, Acquire2AndSubmit2ForwardGuestFence) {
  Isolated([](Adapter& a) { AcquireRetirement(a, true, 1, false); });
}
TEST(HaswellAdapterIntegration, Acquire2AndSubmit2KhrForwardGuestFence) {
  Isolated([](Adapter& a) { AcquireRetirement(a, true, 2, false); });
}
TEST(HaswellAdapterIntegration, ReportedDeviceLossRejectsNewWorkButAllowsCleanup) {
  Isolated([](Adapter& a) {
    auto inject = reinterpret_cast<void (*)(int)>(
        dlsym(fixture, "haswell_fixture_next_submit_result"));
    ASSERT_NE(inject, nullptr);
    VkSwapchainKHR chain = VK_NULL_HANDLE;
    ASSERT_EQ(a.Create(&chain), VK_SUCCESS);
    auto submit = a.Get<PFN_vkQueueSubmit>("vkQueueSubmit");
    auto submit2 = a.Get<PFN_vkQueueSubmit2>("vkQueueSubmit2");
    auto submit2khr = a.Get<PFN_vkQueueSubmit2KHR>("vkQueueSubmit2KHR");
    auto sparse = a.Get<PFN_vkQueueBindSparse>("vkQueueBindSparse");
    auto present = a.Get<PFN_vkQueuePresentKHR>("vkQueuePresentKHR");
    auto acquire = a.Get<PFN_vkAcquireNextImageKHR>("vkAcquireNextImageKHR");
    auto acquire2 = a.Get<PFN_vkAcquireNextImage2KHR>("vkAcquireNextImage2KHR");
    auto idle = a.Get<PFN_vkQueueWaitIdle>("vkQueueWaitIdle");
    ASSERT_TRUE(submit && submit2 && submit2khr && sparse && present && acquire && acquire2 && idle);
    VkSubmitInfo info{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    inject(VK_ERROR_OUT_OF_HOST_MEMORY);
    EXPECT_EQ(submit(a.queue, 1, &info, VK_NULL_HANDLE), VK_ERROR_OUT_OF_HOST_MEMORY);
    EXPECT_EQ(submit(a.queue, 1, &info, VK_NULL_HANDLE), VK_SUCCESS);
    inject(VK_ERROR_DEVICE_LOST);
    ASSERT_EQ(submit(a.queue, 1, &info, VK_NULL_HANDLE), VK_ERROR_DEVICE_LOST);
    const unsigned submits = a.counter(12);
    EXPECT_EQ(submit(a.queue, 1, &info, VK_NULL_HANDLE), VK_ERROR_DEVICE_LOST);
    VkSubmitInfo2 modern{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
    EXPECT_EQ(submit2(a.queue, 1, &modern, VK_NULL_HANDLE), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(submit2khr(a.queue, 1, &modern, VK_NULL_HANDLE), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(a.counter(12), submits);
    VkBindSparseInfo bind{VK_STRUCTURE_TYPE_BIND_SPARSE_INFO};
    EXPECT_EQ(sparse(a.queue, 1, &bind, VK_NULL_HANDLE), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(a.counter(14), 0u);
    uint32_t image = 0;
    VkResult individual = VK_SUCCESS;
    VkPresentInfoKHR frame{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    frame.swapchainCount = 1;
    frame.pSwapchains = &chain;
    frame.pImageIndices = &image;
    frame.pResults = &individual;
    EXPECT_EQ(present(a.queue, &frame), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(individual, VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(a.counter(4), 0u);
    EXPECT_EQ(acquire(a.device, chain, 0, VK_NULL_HANDLE,
                      Handle<VkFence>(70), &image), VK_ERROR_DEVICE_LOST);
    VkAcquireNextImageInfoKHR next{VK_STRUCTURE_TYPE_ACQUIRE_NEXT_IMAGE_INFO_KHR};
    next.swapchain = chain;
    next.fence = Handle<VkFence>(71);
    next.deviceMask = 1;
    EXPECT_EQ(acquire2(a.device, &next, &image), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(a.counter(13), 0u);
    VkSwapchainKHR replacement = VK_NULL_HANDLE;
    EXPECT_EQ(a.Create(&replacement, chain), VK_ERROR_DEVICE_LOST);
    EXPECT_EQ(a.counter(0), 1u);
    EXPECT_EQ(idle(a.queue), VK_SUCCESS);
    EXPECT_EQ(a.counter(15), 1u);
    a.Get<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(a.device, chain, nullptr);
    EXPECT_EQ(a.counter(2), 1u);
    a.Get<PFN_vkDestroyDevice>("vkDestroyDevice")(a.device, nullptr);
    // The fixture recycles the numeric device handle. A new generation is not lost.
    const float priority = 1;
    VkDeviceQueueCreateInfo queue_info{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queue_info.queueCount = 1;
    queue_info.pQueuePriorities = &priority;
    VkDeviceCreateInfo create{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    create.queueCreateInfoCount = 1;
    create.pQueueCreateInfos = &queue_info;
    auto create_device = reinterpret_cast<PFN_vkCreateDevice>(
        dlsym(a.library, "vkCreateDevice"));
    auto get_queue = reinterpret_cast<PFN_vkGetDeviceQueue>(
        dlsym(a.library, "vkGetDeviceQueue"));
    ASSERT_TRUE(create_device && get_queue);
    ASSERT_EQ(create_device(Handle<VkPhysicalDevice>(2), &create, nullptr, &a.device), VK_SUCCESS);
    get_queue(a.device, 0, 0, &a.queue);
    EXPECT_EQ(a.Get<PFN_vkQueueSubmit>("vkQueueSubmit")(a.queue, 1, &info, VK_NULL_HANDLE), VK_SUCCESS);
  });
}
TEST(HaswellAdapterIntegration, FenceResetInvalidatesAcquireGeneration) {
  Isolated([](Adapter& a) { AcquireRetirement(a, false, 0, true); });
}
}  // namespace
