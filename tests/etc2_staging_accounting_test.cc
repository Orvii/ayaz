#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <thread>

namespace mocktail::graphics {
namespace {
template <class T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto device = Handle<VkDevice>(101);
const auto physical = Handle<VkPhysicalDevice>(102);
const auto source = Handle<VkBuffer>(103);
const auto source_memory = Handle<VkDeviceMemory>(104);
const auto staging = Handle<VkBuffer>(105);
const auto staging_memory = Handle<VkDeviceMemory>(106);
const auto command_a = Handle<VkCommandBuffer>(107);
const auto command_b = Handle<VkCommandBuffer>(108);
const auto fence_a = Handle<VkFence>(109);

struct Driver {
  std::array<unsigned char, 64> input{};
  std::array<unsigned char, 4096> page{};
  std::atomic<bool> complete{false};
  std::atomic<unsigned> polls{0};
  std::atomic<unsigned> waits{0};
  unsigned image_count = 0;
  unsigned frees = 0;
  unsigned fence_frees = 0;
  bool early_free = false;
};
Driver* driver = nullptr;
VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice,
    const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* out) {
  *out = Handle<VkImage>(200 + driver->image_count++);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice,
    const VkBufferCreateInfo*, const VkAllocationCallbacks*, VkBuffer* out) {
  *out = staging;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice, VkBuffer, VkMemoryRequirements* out) {
  *out = {4096, 16, 1};
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkMemoryAllocateInfo*,
    const VkAllocationCallbacks*, VkDeviceMemory* out) {
  *out = staging_memory;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize) {
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory memory,
    VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) {
  *out = memory == source_memory ? driver->input.data() + offset
                                 : driver->page.data() + offset;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkDeviceMemory memory,
    const VkAllocationCallbacks*) {
  if (memory == staging_memory) {
    ++driver->frees;
    driver->early_free |= !driver->complete.load();
  }
}
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer, VkBuffer, VkImage,
    VkImageLayout, std::uint32_t, const VkBufferImageCopy*) {}
VKAPI_ATTR VkResult VKAPI_CALL CreateFence(VkDevice, const VkFenceCreateInfo*,
    const VkAllocationCallbacks*, VkFence* out) {
  *out = fence_a;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyFence(VkDevice, VkFence,
    const VkAllocationCallbacks*) {
  ++driver->fence_frees;
  driver->early_free |= !driver->complete.load();
}
VKAPI_ATTR VkResult VKAPI_CALL Status(VkDevice, VkFence fence) {
  if (fence != fence_a) return VK_ERROR_UNKNOWN;
  ++driver->polls;
  return driver->complete.load() ? VK_SUCCESS : VK_NOT_READY;
}
VKAPI_ATTR VkResult VKAPI_CALL Wait(VkDevice, std::uint32_t, const VkFence*,
    VkBool32, std::uint64_t) {
  ++driver->waits;
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
  while (!driver->complete.load() && std::chrono::steady_clock::now() < end)
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  return driver->complete.load() ? VK_SUCCESS : VK_TIMEOUT;
}
VKAPI_ATTR void VKAPI_CALL Execute(VkCommandBuffer, uint32_t, const VkCommandBuffer*) {}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  MAP("vkCreateImage", CreateImage);
  MAP("vkDestroyImage", DestroyImage);
  MAP("vkCreateBuffer", CreateBuffer);
  MAP("vkGetBufferMemoryRequirements", Requirements);
  MAP("vkAllocateMemory", Allocate);
  MAP("vkBindBufferMemory", Bind);
  MAP("vkMapMemory", Map);
  MAP("vkUnmapMemory", Unmap);
  MAP("vkFreeMemory", Free);
  MAP("vkDestroyBuffer", DestroyBuffer);
  MAP("vkCmdCopyBufferToImage", Copy);
  MAP("vkCmdExecuteCommands", Execute);
  MAP("vkCreateFence", CreateFence);
  MAP("vkDestroyFence", DestroyFence);
  MAP("vkGetFenceStatus", Status);
  MAP("vkWaitForFences", Wait);
#undef MAP
  return nullptr;
}

class Etc2StagingAccountingTest : public testing::Test {
 protected:
  void SetUp() override {
    driver = &fake;
    VkPhysicalDeviceMemoryProperties memory{};
    memory.memoryTypeCount = 1;
    memory.memoryTypes[0].propertyFlags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    emulation.RegisterDevice(device, physical, true, memory, Get,
                             false, false, false, false, true, true);
    VkMemoryAllocateInfo allocation{};
    allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    allocation.allocationSize = fake.input.size();
    emulation.TrackAllocation(device, &allocation, source_memory);
    ASSERT_EQ(emulation.BindBufferMemory(device, source, source_memory, 0), VK_SUCCESS);
  }
  void TearDown() override {
    fake.complete = true;
    emulation.DestroyDevice(device);
    driver = nullptr;
  }
  VkImage Record(VkCommandBuffer command) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
    info.extent = {4, 4, 1};
    info.mipLevels = info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    if (emulation.CreateImage(device, &info, nullptr, &image) != VK_SUCCESS)
      return VK_NULL_HANDLE;
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    emulation.CmdCopyBufferToImage(device, command, source, image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return image;
  }
  void Begin(VkCommandBuffer command, VkCommandBufferUsageFlags flags) {
    emulation.BeginCommandBuffer(device, command, flags);
  }
  void PendingA(bool private_fence = false) {
    ASSERT_NE(Record(command_a), VK_NULL_HANDLE);
    const auto prepared = emulation.PrepareSubmit(&command_a, 1);
    ASSERT_EQ(prepared.status, VK_SUCCESS);
    ASSERT_EQ(prepared.staging_commands.size(), 1u);
    const VkFence guest = private_fence ? VK_NULL_HANDLE : fence_a;
    VkFence host = VK_NULL_HANDLE;
    ASSERT_EQ(emulation.CreateGpuReadFence(device, guest, &host), VK_SUCCESS);
    ASSERT_EQ(host, fence_a);
    emulation.NoteGpuReadSubmission(device, prepared.staging_commands,
                                    guest, host, VK_SUCCESS);
  }
  Driver fake;
  VulkanEtc2Emulation emulation{4096, 0, false};
};

TEST_F(Etc2StagingAccountingTest, TracksReservedPendingAndCompletedRanges) {
  Begin(command_a, 0);
  ASSERT_NE(Record(command_a), VK_NULL_HANDLE);
  auto bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.capacity, 4096u);
  EXPECT_EQ(bytes.reserved, 256u);
  EXPECT_EQ(bytes.recorded_no_fence, 256u);
  EXPECT_EQ(bytes.pending, 0u);
  EXPECT_EQ(bytes.completed, 0u);
  EXPECT_EQ(bytes.unclassified, 0u);
  const auto prep = emulation.PrepareSubmit(&command_a, 1);
  ASSERT_EQ(prep.status, VK_SUCCESS);
  ASSERT_EQ(prep.staging_commands.size(), 1u);
  emulation.NoteGpuReadSubmission(device, prep.staging_commands,
                                  fence_a, fence_a, VK_SUCCESS);
  bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.recorded_no_fence, 0u);
  EXPECT_EQ(bytes.pending, 256u);
  EXPECT_EQ(bytes.completed, 0u);
  fake.complete = true;
  emulation.CompleteGpuReadFence(device, fence_a);
  bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.pending, 0u);
  EXPECT_EQ(bytes.completed, 256u);
  EXPECT_EQ(bytes.reserved, 256u);
  emulation.ReleaseCommandBuffer(command_a);
  bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.capacity, 0u);
  EXPECT_EQ(bytes.reserved, 0u);
  EXPECT_EQ(bytes.completed, 0u);
}
TEST_F(Etc2StagingAccountingTest, PendingParkedSliceRemainsAccountedUntilProof) {
  Begin(command_a, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT);
  PendingA();
  emulation.ReleaseCommandBuffer(command_a);
  auto bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.capacity, 4096u);
  EXPECT_EQ(bytes.reserved, 256u);
  EXPECT_EQ(bytes.pending, 256u);
  EXPECT_EQ(bytes.unclassified, 0u);
  fake.complete = true;
  emulation.CompleteGpuReadFence(device, fence_a);
  bytes = emulation.StagingBytes(device);
  EXPECT_EQ(bytes.capacity, 0u);
  EXPECT_EQ(bytes.reserved, 0u);
  EXPECT_EQ(bytes.pending, 0u);
}
}  // namespace
}  // namespace mocktail::graphics
