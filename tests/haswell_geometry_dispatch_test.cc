// Synthetic host: validate Vulkan binding dispatch without GPU execution.
#include <gtest/gtest.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <limits>
#include <cstdlib>
#include <cstring>

namespace {
template <typename T> T Handle(std::uintptr_t n) {
  return reinterpret_cast<T>(n);
}
PFN_vkGetInstanceProcAddr host_instance;
PFN_vkGetDeviceProcAddr host_device;
unsigned binds = 0;
VKAPI_ATTR void VKAPI_CALL BindVertices(VkCommandBuffer, uint32_t, uint32_t,
    const VkBuffer*, const VkDeviceSize*) { ++binds; }
VKAPI_ATTR void VKAPI_CALL BindVertices2(VkCommandBuffer, uint32_t, uint32_t,
    const VkBuffer*, const VkDeviceSize*, const VkDeviceSize*,
    const VkDeviceSize*) { ++binds; }
VKAPI_ATTR void VKAPI_CALL BindIndex(VkCommandBuffer, VkBuffer, VkDeviceSize,
    VkIndexType) { ++binds; }
VKAPI_ATTR void VKAPI_CALL BindIndex2(VkCommandBuffer, VkBuffer, VkDeviceSize,
    VkDeviceSize, VkIndexType) { ++binds; }
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice device,
    const char* name) {
  if (std::strcmp(name, "vkCmdBindVertexBuffers") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BindVertices);
  if (std::strcmp(name, "vkCmdBindVertexBuffers2") == 0 ||
      std::strcmp(name, "vkCmdBindVertexBuffers2EXT") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BindVertices2);
  if (std::strcmp(name, "vkCmdBindIndexBuffer") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BindIndex);
  if (std::strcmp(name, "vkCmdBindIndexBuffer2") == 0 ||
      std::strcmp(name, "vkCmdBindIndexBuffer2KHR") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BindIndex2);
  return host_device(device, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance instance,
    const char* name) {
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(DeviceProc);
  if (std::strncmp(name, "vkCmdBind", 9) == 0)
    return DeviceProc(VK_NULL_HANDLE, name);
  return host_instance(instance, name);
}
}
extern "C" {
void* mocktail_window_backend_window() { return reinterpret_cast<void*>(1); }
bool mocktail_window_uses_direct_vulkan() { return true; }
bool SDLCALL SDL_Vulkan_LoadLibrary(const char*) { return true; }
void SDLCALL SDL_Vulkan_UnloadLibrary() {}
SDL_FunctionPointer SDLCALL SDL_Vulkan_GetVkGetInstanceProcAddr() {
  return reinterpret_cast<SDL_FunctionPointer>(InstanceProc);
}
const char* const* SDLCALL SDL_Vulkan_GetInstanceExtensions(Uint32* count) {
  static const char* names[] = {VK_KHR_SURFACE_EXTENSION_NAME};
  *count = 1;
  return names;
}
}
namespace {
struct Adapter {
  VkInstance instance{};
  VkDevice device{};
  VkQueue queue{};
  void* library{};
  PFN_vkGetInstanceProcAddr gipa{};
  PFN_vkGetDeviceProcAddr gdpa{};
  unsigned (*counter)(unsigned) = nullptr;
  template <typename T> T Get(const char* name) const {
    return reinterpret_cast<T>(gdpa(device, name));
  }
  void Init() {
    void* fixture = dlopen(MOCKTAIL_HASWELL_HOST_FIXTURE,
                          RTLD_NOW | RTLD_LOCAL | RTLD_DEEPBIND);
    ASSERT_NE(fixture, nullptr);
    host_instance = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(fixture, "vkGetInstanceProcAddr"));
    host_device = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        dlsym(fixture, "vkGetDeviceProcAddr"));
    counter = reinterpret_cast<unsigned (*)(unsigned)>(
        dlsym(fixture, "haswell_fixture_counter"));
    ASSERT_TRUE(host_instance && host_device && counter);
    setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "0", 1);
    setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "1", 1);
    setenv("MOCKTAIL_VR_ENABLED", "0", 1);
    unsetenv("MOCKTAIL_ETC2_GPU_DECODE");
    library = dlopen(MOCKTAIL_VULKAN_ADAPTER, RTLD_NOW | RTLD_LOCAL);
    ASSERT_NE(library, nullptr);
    gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        dlsym(library, "vkGetInstanceProcAddr"));
    gdpa = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        dlsym(library, "vkGetDeviceProcAddr"));
    ASSERT_TRUE(gipa && gdpa);
    VkInstanceCreateInfo ii{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ASSERT_EQ(reinterpret_cast<PFN_vkCreateInstance>(gipa(nullptr, "vkCreateInstance"))(
        &ii, nullptr, &instance), VK_SUCCESS);
    float priority = 1;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo di{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    di.queueCreateInfoCount = 1;
    di.pQueueCreateInfos = &qi;
    ASSERT_EQ(reinterpret_cast<PFN_vkCreateDevice>(gipa(instance, "vkCreateDevice"))(
        Handle<VkPhysicalDevice>(2), &di, nullptr, &device), VK_SUCCESS);
    Get<PFN_vkGetDeviceQueue>("vkGetDeviceQueue")(device, 0, 0, &queue);
    ASSERT_NE(queue, VK_NULL_HANDLE);
  }
};
void Run(unsigned kind, bool instance_lookup, bool valid, bool unknown) {
  Adapter a;
  ASSERT_NO_FATAL_FAILURE(a.Init());
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = 64;
  bi.usage = VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
  VkBuffer buffer{};
  ASSERT_EQ(a.Get<PFN_vkCreateBuffer>("vkCreateBuffer")(
      a.device, &bi, nullptr, &buffer), VK_SUCCESS);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize = 4096;
  VkDeviceMemory memory{};
  ASSERT_EQ(a.Get<PFN_vkAllocateMemory>("vkAllocateMemory")(
      a.device, &ai, nullptr, &memory), VK_SUCCESS);
  ASSERT_EQ(a.Get<PFN_vkBindBufferMemory>("vkBindBufferMemory")(
      a.device, buffer, memory, 0), VK_SUCCESS);
  if (unknown) buffer = Handle<VkBuffer>(987);
  VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ci.commandPool = Handle<VkCommandPool>(90);
  ci.commandBufferCount = 1;
  VkCommandBuffer command{};
  ASSERT_EQ(a.Get<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(
      a.device, &ci, &command), VK_SUCCESS);
  const auto begin = a.Get<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer");
  const auto end = a.Get<PFN_vkEndCommandBuffer>("vkEndCommandBuffer");
  VkCommandBufferBeginInfo begin_info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  ASSERT_EQ(begin(command, &begin_info), VK_SUCCESS);
  const auto proc = [&](const char* name) {
    return instance_lookup ? a.gipa(a.instance, name) : a.gdpa(a.device, name);
  };
  VkDeviceSize offset = valid || unknown ? 16 : 64;
  VkDeviceSize size = valid ? VK_WHOLE_SIZE :
      std::numeric_limits<VkDeviceSize>::max() - 1;
  if (kind == 0) {
    auto bind = reinterpret_cast<PFN_vkCmdBindVertexBuffers>(proc("vkCmdBindVertexBuffers"));
    ASSERT_NE(bind, nullptr);
    bind(command, 0, 1, &buffer, &offset);
  } else if (kind == 1) {
    auto bind = reinterpret_cast<PFN_vkCmdBindIndexBuffer>(proc("vkCmdBindIndexBuffer"));
    ASSERT_NE(bind, nullptr);
    bind(command, buffer, offset, VK_INDEX_TYPE_UINT16);
  } else if (kind == 2 || kind == 3) {
    auto bind = reinterpret_cast<PFN_vkCmdBindVertexBuffers2>(
        proc(kind == 2 ? "vkCmdBindVertexBuffers2" : "vkCmdBindVertexBuffers2EXT"));
    ASSERT_NE(bind, nullptr);
    offset = 16;
    bind(command, 0, 1, &buffer, &offset, &size, nullptr);
  } else {
    auto bind = reinterpret_cast<PFN_vkCmdBindIndexBuffer2>(
        proc(kind == 4 ? "vkCmdBindIndexBuffer2" : "vkCmdBindIndexBuffer2KHR"));
    ASSERT_NE(bind, nullptr);
    offset = 16;
    bind(command, buffer, offset, size, VK_INDEX_TYPE_UINT16);
  }
  ASSERT_EQ(end(command), VK_SUCCESS);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  const bool forwarded = valid || unknown;
  EXPECT_EQ(binds, forwarded ? 1u : 0u);
  const auto queue_submit = a.Get<PFN_vkQueueSubmit>("vkQueueSubmit");
  EXPECT_EQ(queue_submit(a.queue, 1, &submit, Handle<VkFence>(91)),
            forwarded ? VK_SUCCESS : VK_ERROR_UNKNOWN);
  EXPECT_EQ(a.counter(12), forwarded ? 1u : 0u);
  if (!forwarded) {
    // Rerecording the same command buffer clears the rejected recording.
    ASSERT_EQ(begin(command, &begin_info), VK_SUCCESS);
    ASSERT_EQ(end(command), VK_SUCCESS);
    EXPECT_EQ(queue_submit(a.queue, 1, &submit, Handle<VkFence>(91)), VK_SUCCESS);
    EXPECT_EQ(a.counter(12), 1u);
  }
}
void Isolated(unsigned kind, bool instance_lookup, bool valid, bool unknown) {
  std::fflush(nullptr);
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    alarm(15);
    Run(kind, instance_lookup, valid, unknown);
    std::fflush(nullptr);
    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}
TEST(HaswellGeometryDispatch, LegacyBindingsRejectKnownEndOffset) {
  for (unsigned kind : {0u, 1u})
    for (bool instance : {false, true})
      Isolated(kind, instance, false, false);
}
TEST(HaswellGeometryDispatch, SizedBindingsAndAliasesRejectOverflowingRange) {
  for (unsigned kind : {2u, 3u, 4u, 5u})
    for (bool instance : {false, true})
      Isolated(kind, instance, false, false);
}
TEST(HaswellGeometryDispatch, ValidAndUntrackedBindingsRemainHostControlled) {
  for (unsigned kind = 0; kind < 6; ++kind) {
    Isolated(kind, false, true, false);
    Isolated(kind, true, false, true);
  }
}
}  // namespace
