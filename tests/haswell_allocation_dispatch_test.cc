// Exercise allocation provenance through the production Vulkan dispatch.
// The synthetic host pads the deliberately short allocation so that the
// regression case cannot read beyond its actual CPU allocation.
#include <gtest/gtest.h>
#include <SDL3/SDL.h>
#include <SDL3/SDL_vulkan.h>
#include <vulkan/vulkan.h>
#include <dlfcn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
template <typename T> T Handle(std::uintptr_t n) {
  return reinterpret_cast<T>(n);
}
PFN_vkGetInstanceProcAddr host_instance;
PFN_vkGetDeviceProcAddr host_device;
VkDeviceMemory guest_memory = VK_NULL_HANDLE;
bool allocating_guest = false;
unsigned guest_maps = 0;

VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice device,
    const VkMemoryAllocateInfo* info, const VkAllocationCallbacks* allocator,
    VkDeviceMemory* out) {
  const auto host = reinterpret_cast<PFN_vkAllocateMemory>(
      host_device(device, "vkAllocateMemory"));
  VkMemoryAllocateInfo padded = *info;
  if (allocating_guest)
    padded.allocationSize = std::max<VkDeviceSize>(4096, info->allocationSize);
  const VkResult result = host(device, &padded, allocator, out);
  if (allocating_guest && result == VK_SUCCESS) guest_memory = *out;
  return result;
}
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice device, VkDeviceMemory memory,
    VkDeviceSize offset, VkDeviceSize size, VkMemoryMapFlags flags, void** out) {
  if (memory == guest_memory) ++guest_maps;
  return reinterpret_cast<PFN_vkMapMemory>(
      host_device(device, "vkMapMemory"))(device, memory, offset, size, flags, out);
}
VKAPI_ATTR void VKAPI_CALL MemoryProperties(VkPhysicalDevice physical,
    VkPhysicalDeviceMemoryProperties* out) {
  reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(
      host_instance(VK_NULL_HANDLE, "vkGetPhysicalDeviceMemoryProperties"))(physical, out);
  out->memoryTypeCount = 2;
  out->memoryTypes[1].heapIndex = 0;
  out->memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(VkDevice device,
    const char* name) {
  if (std::strcmp(name, "vkAllocateMemory") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(Allocate);
  if (std::strcmp(name, "vkMapMemory") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(Map);
  return host_device(device, name);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL InstanceProc(VkInstance instance,
    const char* name) {
  if (std::strcmp(name, "vkGetDeviceProcAddr") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(DeviceProc);
  if (std::strcmp(name, "vkGetPhysicalDeviceMemoryProperties") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(MemoryProperties);
  if (std::strcmp(name, "vkAllocateMemory") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(Allocate);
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
void Upload(unsigned memory_type, VkDeviceSize allocation_size,
            bool instance_lookup, bool valid) {
  Adapter a;
  ASSERT_NO_FATAL_FAILURE(a.Init());
  VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
  bi.size = 16;
  bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  VkBuffer buffer{};
  ASSERT_EQ(a.Get<PFN_vkCreateBuffer>("vkCreateBuffer")(
      a.device, &bi, nullptr, &buffer), VK_SUCCESS);
  VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
  ai.allocationSize = allocation_size;
  ai.memoryTypeIndex = memory_type;
  VkDeviceMemory memory{};
  auto allocate = instance_lookup ? reinterpret_cast<PFN_vkAllocateMemory>(
      a.gipa(a.instance, "vkAllocateMemory")) :
      a.Get<PFN_vkAllocateMemory>("vkAllocateMemory");
  ASSERT_NE(allocate, nullptr);
  allocating_guest = true;
  const auto allocated = allocate(a.device, &ai, nullptr, &memory);
  allocating_guest = false;
  ASSERT_EQ(allocated, VK_SUCCESS);
  ASSERT_EQ(a.Get<PFN_vkBindBufferMemory>("vkBindBufferMemory")(
      a.device, buffer, memory, 0), VK_SUCCESS);
  VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  ii.imageType = VK_IMAGE_TYPE_2D;
  ii.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
  ii.extent = {4, 4, 1};
  ii.mipLevels = ii.arrayLayers = 1;
  ii.samples = VK_SAMPLE_COUNT_1_BIT;
  ii.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImage image{};
  ASSERT_EQ(a.Get<PFN_vkCreateImage>("vkCreateImage")(
      a.device, &ii, nullptr, &image), VK_SUCCESS);
  VkCommandBufferAllocateInfo ci{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
  ci.commandPool = Handle<VkCommandPool>(90);
  ci.commandBufferCount = 1;
  VkCommandBuffer command{};
  ASSERT_EQ(a.Get<PFN_vkAllocateCommandBuffers>("vkAllocateCommandBuffers")(
      a.device, &ci, &command), VK_SUCCESS);
  VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
  ASSERT_EQ(a.Get<PFN_vkBeginCommandBuffer>("vkBeginCommandBuffer")(
      command, &begin), VK_SUCCESS);
  VkBufferImageCopy copy{};
  copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.imageExtent = {4, 4, 1};
  a.Get<PFN_vkCmdCopyBufferToImage>("vkCmdCopyBufferToImage")(
      command, buffer, image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  ASSERT_EQ(a.Get<PFN_vkEndCommandBuffer>("vkEndCommandBuffer")(command), VK_SUCCESS);
  VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  EXPECT_EQ(a.Get<PFN_vkQueueSubmit>("vkQueueSubmit")(
      a.queue, 1, &submit, Handle<VkFence>(91)),
      valid ? VK_SUCCESS : VK_ERROR_UNKNOWN);
  EXPECT_EQ(guest_maps, valid ? 1u : 0u);
  EXPECT_EQ(a.counter(12), valid ? 1u : 0u);
}
void Isolated(unsigned type, VkDeviceSize size, bool instance_lookup, bool valid) {
  std::fflush(nullptr);
  const pid_t child = fork();
  ASSERT_GE(child, 0);
  if (child == 0) {
    alarm(15);
    Upload(type, size, instance_lookup, valid);
    std::fflush(nullptr);
    std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
  }
  int status = 0;
  ASSERT_EQ(waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFEXITED(status));
  EXPECT_EQ(WEXITSTATUS(status), 0);
}
TEST(HaswellAllocationDispatch, NonVisibleSourceNeverMapsOrSubmits) {
  for (bool instance : {false, true}) Isolated(1, 4096, instance, false);
}
TEST(HaswellAllocationDispatch, ShortAllocationNeverMapsOrSubmits) {
  for (bool instance : {false, true}) Isolated(0, 8, instance, false);
}
TEST(HaswellAllocationDispatch, ValidVisibleSourceStillUploads) {
  for (bool instance : {false, true}) Isolated(0, 4096, instance, true);
}
}
