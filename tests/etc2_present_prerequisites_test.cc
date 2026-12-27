#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <future>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace mocktail::graphics {
namespace {

using namespace std::chrono_literals;

template <class T>
T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto kDevice = Handle<VkDevice>(0x101);
const auto kOtherDevice = Handle<VkDevice>(0x201);

struct Host {
  std::uintptr_t next = 0x1000;
  std::unordered_map<VkBuffer, VkDeviceSize> buffers;
  std::unordered_map<VkDeviceMemory, std::vector<std::uint8_t>> memory;
  std::mutex mutex;
  std::condition_variable changed;
  std::uint64_t entered = 0;
  std::uint64_t released = 0;
  VkResult signal_result = VK_SUCCESS;

  template <class T>
  T New() { return Handle<T>(next++); }

  bool WaitForSignal(std::uint64_t ticket) {
    std::unique_lock lock(mutex);
    return changed.wait_for(lock, 5s, [&] { return entered >= ticket; });
  }
  void ReleaseThrough(std::uint64_t ticket) {
    std::lock_guard lock(mutex);
    released = std::max(released, ticket);
    changed.notify_all();
  }
  void ReleaseAll() {
    ReleaseThrough(std::numeric_limits<std::uint64_t>::max());
  }
};
Host* host = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice,
    const VkImageCreateInfo*, const VkAllocationCallbacks*, VkImage* image) {
  *image = host->New<VkImage>();
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice,
    const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* out) {
  *out = host->New<VkBuffer>();
  host->buffers[*out] = info->size;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice, VkBuffer buffer,
    VkMemoryRequirements* out) {
  *out = {host->buffers.at(buffer), 16, 1};
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice,
    const VkMemoryAllocateInfo* info, const VkAllocationCallbacks*,
    VkDeviceMemory* out) {
  *out = host->New<VkDeviceMemory>();
  host->memory[*out].resize(info->allocationSize);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice, VkBuffer, VkDeviceMemory,
    VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory memory,
    VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) {
  *out = host->memory.at(memory).data() + offset;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkDeviceMemory memory,
    const VkAllocationCallbacks*) { host->memory.erase(memory); }
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer buffer,
    const VkAllocationCallbacks*) { host->buffers.erase(buffer); }
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer, VkBuffer, VkImage,
    VkImageLayout, std::uint32_t, const VkBufferImageCopy*) {}
VKAPI_ATTR void VKAPI_CALL CopyImage(VkCommandBuffer, VkImage, VkImageLayout,
    VkImage, VkImageLayout, std::uint32_t, const VkImageCopy*) {}
VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(VkDevice,
    const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*, VkSemaphore* out) {
  *out = host->New<VkSemaphore>();
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroySemaphore(VkDevice, VkSemaphore,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL Signal(VkDevice,
    const VkSemaphoreSignalInfo* info) {
  std::unique_lock lock(host->mutex);
  host->entered = info->value;
  host->changed.notify_all();
  host->changed.wait(lock, [&] { return host->released >= info->value; });
  return host->signal_result;
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage", CreateImage);
  PROC("vkDestroyImage", DestroyImage);
  PROC("vkCreateBuffer", CreateBuffer);
  PROC("vkGetBufferMemoryRequirements", Requirements);
  PROC("vkAllocateMemory", Allocate);
  PROC("vkBindBufferMemory", Bind);
  PROC("vkMapMemory", Map);
  PROC("vkUnmapMemory", Unmap);
  PROC("vkFreeMemory", Free);
  PROC("vkDestroyBuffer", DestroyBuffer);
  PROC("vkCmdCopyBufferToImage", Copy);
  PROC("vkCmdCopyImage", CopyImage);
  PROC("vkCreateSemaphore", CreateSemaphore);
  PROC("vkDestroySemaphore", DestroySemaphore);
  PROC("vkSignalSemaphore", Signal);
#undef PROC
  return nullptr;
}

class Etc2PresentPrerequisitesTest : public ::testing::Test {
 protected:
  Host driver;
  VulkanEtc2Emulation emulation{4096, 0, false};

  void SetUp() override {
    host = &driver;
    Register(kDevice);
    Register(kOtherDevice);
  }
  void TearDown() override {
    driver.ReleaseAll();
    emulation.DestroyDevice(kDevice);
    emulation.DestroyDevice(kOtherDevice);
    host = nullptr;
  }
  void Register(VkDevice device) {
    VkPhysicalDeviceMemoryProperties properties{};
    properties.memoryTypeCount = 1;
    properties.memoryTypes[0].propertyFlags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    emulation.RegisterDevice(device, Handle<VkPhysicalDevice>(0x301), true,
                             properties, Get, true);
  }
  VkCommandBuffer Record(VkDevice device = kDevice, VkImage* image_out = nullptr) {
    const auto source = driver.New<VkBuffer>();
    const auto memory = driver.New<VkDeviceMemory>();
    const auto command = driver.New<VkCommandBuffer>();
    driver.memory[memory].resize(8);
    EXPECT_EQ(emulation.BindBufferMemory(device, source, memory, 0), VK_SUCCESS);
    void* mapped = nullptr;
    EXPECT_EQ(emulation.MapMemory(device, memory, 0, 8, 0, &mapped), VK_SUCCESS);
    VkImageCreateInfo image_info{};
    image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    image_info.imageType = VK_IMAGE_TYPE_2D;
    image_info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
    image_info.extent = {4, 4, 1};
    image_info.mipLevels = image_info.arrayLayers = 1;
    image_info.samples = VK_SAMPLE_COUNT_1_BIT;
    image_info.tiling = VK_IMAGE_TILING_OPTIMAL;
    image_info.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    EXPECT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image), VK_SUCCESS);
    if (image_out != nullptr) *image_out = image;
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    emulation.CmdCopyBufferToImage(device, command, source, image,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    return command;
  }
  Etc2SubmitWait PrepareAsync(VkCommandBuffer command) {
    auto prepare = std::async(std::launch::async, [&] {
      return emulation.PrepareSubmit(&command, 1, true);
    });
    const bool ready = prepare.wait_for(2s) == std::future_status::ready;
    if (!ready) driver.ReleaseAll();
    EXPECT_TRUE(ready) << "submit preparation must remain asynchronous";
    return prepare.get();
  }
  std::future<VkResult> Present(VkDevice device = kDevice) {
    return std::async(std::launch::async, [this, device] {
      return emulation.WaitForPresentPrerequisites(device);
    });
  }
};

TEST_F(Etc2PresentPrerequisitesTest, WaitsForHostSignalAfterSourceGatherCompletes) {
  const auto command = Record();
  const auto wait = PrepareAsync(command);
  ASSERT_NE(wait.semaphore, VK_NULL_HANDLE);
  const bool entered = driver.WaitForSignal(wait.value);
  if (!entered) driver.ReleaseAll();
  ASSERT_TRUE(entered);
  // This only protects guest source lifetime; it does not satisfy WSI.
  emulation.WaitForSubmitSourceReads(wait.source_read_ticket);
  auto present = Present();
  const bool blocked = present.wait_for(100ms) == std::future_status::timeout;
  driver.ReleaseAll();
  EXPECT_TRUE(blocked) << "WSI must not pass an unresolved host signal";
  EXPECT_EQ(present.get(), VK_SUCCESS);
}

TEST_F(Etc2PresentPrerequisitesTest, WaitsForNewestRequiredTicket) {
  const auto first_command = Record();
  const auto second_command = Record();
  const auto first = PrepareAsync(first_command);
  const auto second = PrepareAsync(second_command);
  ASSERT_GT(second.value, first.value);
  auto present = Present();
  driver.ReleaseThrough(first.value);
  const bool entered_second = driver.WaitForSignal(second.value);
  const bool blocked = present.wait_for(100ms) == std::future_status::timeout;
  driver.ReleaseAll();
  EXPECT_TRUE(entered_second);
  EXPECT_TRUE(blocked) << "the earlier signal cannot satisfy the newest ticket";
  EXPECT_EQ(present.get(), VK_SUCCESS);
}

TEST_F(Etc2PresentPrerequisitesTest, DoesNotWaitForAnotherDevicesPendingDecode) {
  const auto command = Record();
  const auto wait = PrepareAsync(command);
  const bool entered = driver.WaitForSignal(wait.value);
  if (!entered) driver.ReleaseAll();
  ASSERT_TRUE(entered);
  auto present = Present(kOtherDevice);
  const bool ready = present.wait_for(2s) == std::future_status::ready;
  driver.ReleaseAll();
  EXPECT_TRUE(ready);
  EXPECT_EQ(present.get(), VK_SUCCESS);
}

TEST_F(Etc2PresentPrerequisitesTest, NoWorkOrUnknownDeviceReturnsImmediately) {
  EXPECT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_SUCCESS);
  EXPECT_EQ(emulation.WaitForPresentPrerequisites(VK_NULL_HANDLE), VK_SUCCESS);
}

TEST_F(Etc2PresentPrerequisitesTest, CompletedSignalsNeedNoFurtherWait) {
  driver.ReleaseAll();
  const auto command = Record();
  const auto wait = PrepareAsync(command);
  ASSERT_GT(wait.value, 0u);
  EXPECT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_SUCCESS);
  EXPECT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_SUCCESS);
}

TEST_F(Etc2PresentPrerequisitesTest, FailedSignalPreventsPresentAndLaterDecodeSubmit) {
  {
    std::lock_guard lock(driver.mutex);
    driver.signal_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  const auto command = Record();
  const auto wait = PrepareAsync(command);
  auto present = Present();
  driver.ReleaseAll();
  EXPECT_GT(wait.value, 0u);
  EXPECT_EQ(present.get(), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_ERROR_DEVICE_LOST);
  const auto again = emulation.PrepareSubmit(&command, 1, true);
  EXPECT_EQ(again.status, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(again.semaphore, VK_NULL_HANDLE);
}

TEST_F(Etc2PresentPrerequisitesTest, FailedSignalAlsoRejectsBlockCopyOnlySubmit) {
  driver.ReleaseAll();
  VkImage destination = VK_NULL_HANDLE;
  const auto destination_upload = Record(kDevice, &destination);
  ASSERT_GT(PrepareAsync(destination_upload).value, 0u);
  ASSERT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_SUCCESS);
  {
    std::lock_guard lock(driver.mutex);
    driver.signal_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  }
  VkImage source = VK_NULL_HANDLE;
  const auto source_upload = Record(kDevice, &source);
  ASSERT_GT(PrepareAsync(source_upload).value, 0u);
  ASSERT_EQ(emulation.WaitForPresentPrerequisites(kDevice), VK_ERROR_DEVICE_LOST);
  const auto copy_command = driver.New<VkCommandBuffer>();
  VkImageCopy copy{};
  copy.srcSubresource = copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.extent = {4, 4, 1};
  emulation.CmdCopyImage(kDevice, copy_command, source,
      VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  const auto wait = emulation.PrepareSubmit(&copy_command, 1, true);
  EXPECT_EQ(wait.status, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(wait.semaphore, VK_NULL_HANDLE);
}

}  // namespace
}  // namespace mocktail::graphics
