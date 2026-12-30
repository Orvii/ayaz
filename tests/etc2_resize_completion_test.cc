#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "../src/graphics/etc2-submit.h"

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
  MAP("vkCreateFence", CreateFence);
  MAP("vkDestroyFence", DestroyFence);
  MAP("vkGetFenceStatus", Status);
  MAP("vkWaitForFences", Wait);
#undef MAP
  return nullptr;
}

class Etc2ResizeCompletionTest : public testing::Test {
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

TEST_F(Etc2ResizeCompletionTest, DependentTrackedSubmitCanProgressDuringPriorRead) {
  PendingA();
  ASSERT_NE(Record(command_b), VK_NULL_HANDLE);
  VkSubmitInfo a{};
  a.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  a.commandBufferCount = 1;
  a.pCommandBuffers = &command_a;
  VkSubmitInfo b = a;
  b.pCommandBuffers = &command_b;
  std::atomic<VkResult> other{VK_ERROR_UNKNOWN};
  std::thread signaler([&] {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(1);
    while (!fake.polls.load() && !fake.waits.load() &&
           std::chrono::steady_clock::now() < end)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    auto lock = detail::LockStagingSubmit(emulation, device, 1, &b);
    if (lock.owns_lock()) {
      other = emulation.PrepareSubmit(&command_b, 1).status;
      // Model a separate tracked submission satisfying the earlier dependency.
      fake.complete = true;
    }
  });
  VkResult result = VK_SUCCESS;
  auto guard = detail::WaitForStagingSubmit(emulation, device, 1, &a, &result);
  if (result == VK_SUCCESS)
    result = emulation.PrepareSubmit(&command_a, 1).status;
  if (guard.owns_lock()) guard.unlock();
  signaler.join();
  EXPECT_EQ(other.load(), VK_SUCCESS);
  EXPECT_EQ(result, VK_SUCCESS);
  EXPECT_EQ(fake.waits.load(), 0u);
}

TEST_F(Etc2ResizeCompletionTest, UnresolvedReadDoesNotRewriteStaging) {
  PendingA();
  const auto old = fake.page;
  fake.input.fill(0xff);
  VkCommandBufferSubmitInfo command{};
  command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  command.commandBuffer = command_a;
  VkSubmitInfo2 submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit.commandBufferInfoCount = 1;
  submit.pCommandBufferInfos = &command;
  VkResult status = VK_SUCCESS;
  auto guard = detail::WaitForStagingSubmit(emulation, device, 1, &submit,
                                            &status, std::chrono::milliseconds(20));
  EXPECT_EQ(status, VK_ERROR_UNKNOWN);
  EXPECT_FALSE(guard.owns_lock());
  EXPECT_EQ(fake.page, old);
  EXPECT_EQ(fake.waits.load(), 0u);
  EXPECT_GT(fake.polls.load(), 0u);
}
TEST_F(Etc2ResizeCompletionTest, IdleCollectionRetainsPendingAndFreesCompletedPrivateRead) {
  PendingA(true);
  emulation.ReleaseCommandBuffer(command_a);
  auto lock = emulation.LockGpuReadSubmissions(device);
  ASSERT_TRUE(lock.owns_lock());
  EXPECT_EQ(emulation.CollectCompletedGpuReads(device), VK_SUCCESS);
  EXPECT_EQ(fake.frees, 0u);
  EXPECT_EQ(fake.fence_frees, 0u);
  fake.complete = true;
  EXPECT_EQ(emulation.CollectCompletedGpuReads(device), VK_SUCCESS);
  EXPECT_EQ(fake.frees, 1u);
  EXPECT_EQ(fake.fence_frees, 1u);
  EXPECT_EQ(emulation.CollectCompletedGpuReads(device), VK_SUCCESS);
  EXPECT_EQ(fake.frees, 1u);
  EXPECT_EQ(fake.fence_frees, 1u);
  EXPECT_FALSE(fake.early_free);
}

TEST_F(Etc2ResizeCompletionTest, CompletedReadKeepsRecordedSliceUntilRelease) {
  PendingA(true);
  fake.complete = true;
  auto lock = emulation.LockGpuReadSubmissions(device);
  ASSERT_TRUE(lock.owns_lock());
  EXPECT_EQ(emulation.CollectCompletedGpuReads(device), VK_SUCCESS);
  EXPECT_EQ(fake.fence_frees, 1u);
  EXPECT_EQ(fake.frees, 0u);
  emulation.ReleaseCommandBuffer(command_a);
  EXPECT_EQ(fake.frees, 1u);
  EXPECT_FALSE(fake.early_free);
}

TEST_F(Etc2ResizeCompletionTest, RepeatedTextureUnloadReleasesAllOwnedResources) {
  for (unsigned cycle = 0; cycle < 32; ++cycle) {
    fake.complete = false;
    const auto image = Record(command_a);
    ASSERT_NE(image, VK_NULL_HANDLE);
    const auto prepared = emulation.PrepareSubmit(&command_a, 1);
    ASSERT_EQ(prepared.status, VK_SUCCESS);
    auto lock = emulation.LockGpuReadSubmissions(device);
    VkFence host = VK_NULL_HANDLE;
    ASSERT_EQ(emulation.CreateGpuReadFence(device, VK_NULL_HANDLE, &host), VK_SUCCESS);
    emulation.NoteGpuReadSubmission(device, prepared.staging_commands,
                                    VK_NULL_HANDLE, host, VK_SUCCESS);
    EXPECT_EQ(emulation.TextureBytes().decoded, 32u);
    emulation.ReleaseCommandBuffer(command_a);
    EXPECT_EQ(fake.frees, cycle);
    EXPECT_EQ(fake.fence_frees, cycle);
    fake.complete = true;
    EXPECT_EQ(emulation.CollectCompletedGpuReads(device), VK_SUCCESS);
    emulation.DestroyImage(device, image, nullptr);
    EXPECT_EQ(emulation.TextureBytes().decoded, 0u);
    EXPECT_EQ(emulation.TextureBytes().compressed, 0u);
    EXPECT_EQ(fake.frees, cycle + 1);
    EXPECT_EQ(fake.fence_frees, cycle + 1);
  }
  EXPECT_FALSE(fake.early_free);
}

}  // namespace
}  // namespace mocktail::graphics
