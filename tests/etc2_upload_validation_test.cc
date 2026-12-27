#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <condition_variable>
#include <future>
#include <mutex>
#include <cstring>
#include <limits>

namespace mocktail::graphics {
namespace {

template <class T> T Handle(uintptr_t value) {
  return reinterpret_cast<T>(value);
}
const auto kDevice = Handle<VkDevice>(0x100);
const auto kPhysical = Handle<VkPhysicalDevice>(0x101);
const auto kSource = Handle<VkBuffer>(0x102);
const auto kMemory = Handle<VkDeviceMemory>(0x103);
const auto kStagingMemory = Handle<VkDeviceMemory>(0x104);
const auto kCommand = Handle<VkCommandBuffer>(0x105);
std::array<unsigned char, 4096> source_bytes{}, staging{};
unsigned source_maps = 0;
VkResult source_map_result = VK_SUCCESS;
std::vector<VkBufferImageCopy> recorded_copies;

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo*,
    const VkAllocationCallbacks*, VkImage* out) {
  *out = Handle<VkImage>(0x107);
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice, const VkBufferCreateInfo* info,
    const VkAllocationCallbacks*, VkBuffer* out) {
  *out = info->size == 4096 ? Handle<VkBuffer>(0x108) : kSource;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice, VkBuffer,
    VkMemoryRequirements* out) {
  *out = {4096, 16, 1};
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkMemoryAllocateInfo*,
    const VkAllocationCallbacks*, VkDeviceMemory* out) {
  *out = kStagingMemory;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice, VkBuffer, VkDeviceMemory,
    VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory mem,
    VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) {
  if (mem == kMemory) {
    ++source_maps;
    if (source_map_result != VK_SUCCESS) return source_map_result;
    *out = source_bytes.data() + offset;
  } else {
    *out = staging.data() + offset;
  }
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkDeviceMemory,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer, VkBuffer, VkImage,
    VkImageLayout, uint32_t count, const VkBufferImageCopy* regions) {
  recorded_copies.insert(recorded_copies.end(), regions, regions + count);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage", CreateImage);
  PROC("vkCreateBuffer", CreateBuffer);
  PROC("vkGetBufferMemoryRequirements", Requirements);
  PROC("vkAllocateMemory", Allocate);
  PROC("vkBindBufferMemory", Bind);
  PROC("vkMapMemory", Map);
  PROC("vkUnmapMemory", Unmap);
  PROC("vkFreeMemory", Free);
  PROC("vkDestroyBuffer", DestroyBuffer);
  PROC("vkCmdCopyBufferToImage", Copy);
#undef PROC
  return nullptr;
}
void Register(VulkanEtc2Emulation& emulation) {
  source_map_result = VK_SUCCESS;
  source_maps = 0;
  recorded_copies.clear();
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, memory, Get);
}
void Record(VulkanEtc2Emulation& emulation, VkBufferImageCopy region,
            uint32_t mips = 3, uint32_t layers = 2) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  info.extent = {4, 4, 1};
  info.mipLevels = mips;
  info.arrayLayers = layers;
  info.imageType = VK_IMAGE_TYPE_2D;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice, &info, nullptr, &image), VK_SUCCESS);
  emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, image,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ASSERT_TRUE(emulation.HasCommands());
}

void Track(VulkanEtc2Emulation& emulation, VkDeviceSize size) {
  VkMemoryAllocateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  info.allocationSize = size;
  info.memoryTypeIndex = 0;
  emulation.TrackAllocation(kDevice, &info, kMemory);
}

void Record(VulkanEtc2Emulation& emulation, VkDeviceSize offset = 0) {
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {4, 4, 1};
  region.bufferOffset = offset;
  Record(emulation, region, 1, 1);
}

void MakeBuffer(VulkanEtc2Emulation& emulation, VkDeviceSize size) {
  VkBufferCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  info.size = size;
  info.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  VkBuffer buffer = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateBuffer(kDevice, &info, nullptr, &buffer), VK_SUCCESS);
  ASSERT_EQ(buffer, kSource);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, buffer, kMemory, 0), VK_SUCCESS);
}
// A host mapping is exclusive even while the driver is returning it.
struct MappingRaceDriver {
  std::mutex mutex;
  std::condition_variable changed;
  bool mapped = false;
  bool entered = false;
  bool proceed = false;
};
MappingRaceDriver* mapping_race = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL BlockingSourceMap(
    VkDevice device, VkDeviceMemory memory, VkDeviceSize offset,
    VkDeviceSize size, VkMemoryMapFlags flags, void** out) {
  if (memory != kMemory) return Map(device, memory, offset, size, flags, out);
  auto& race = *mapping_race;
  std::unique_lock<std::mutex> lock(race.mutex);
  if (race.mapped) return VK_ERROR_MEMORY_MAP_FAILED;
  race.mapped = true;
  if (!race.entered) {
    race.entered = true;
    race.changed.notify_all();
    race.changed.wait(lock, [&] { return race.proceed; });
  }
  *out = source_bytes.data() + offset;
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL BlockingSourceUnmap(VkDevice, VkDeviceMemory memory) {
  if (memory != kMemory) return;
  std::lock_guard<std::mutex> lock(mapping_race->mutex);
  mapping_race->mapped = false;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL MappingRaceGet(VkDevice device,
                                                        const char* name) {
  if (std::strcmp(name, "vkMapMemory") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BlockingSourceMap);
  if (std::strcmp(name, "vkUnmapMemory") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(BlockingSourceUnmap);
  return Get(device, name);
}

TEST(Etc2MappingLifetimeTest, GuestMapWaitsForTemporarySourceMap) {
  MappingRaceDriver race;
  mapping_race = &race;
  VulkanEtc2Emulation emulation(4096, 0, false);
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, memory, MappingRaceGet);
  Track(emulation, source_bytes.size());
  MakeBuffer(emulation, 64);
  Record(emulation);
  auto submit = std::async(std::launch::async, [&] {
    return emulation.PrepareSubmit(&kCommand, 1, false).status;
  });
  bool entered;
  {
    std::unique_lock<std::mutex> lock(race.mutex);
    entered = race.changed.wait_for(lock, std::chrono::seconds(2),
                                   [&] { return race.entered; });
    if (!entered) {
      race.proceed = true;
      race.changed.notify_all();
    }
  }
  if (!entered) {
    submit.wait();
    FAIL() << "temporary map was not reached";
  }

  std::promise<void> starting;
  auto started = starting.get_future();
  auto guest = std::async(std::launch::async, [&] {
    starting.set_value();
    void* mapped = nullptr;
    return emulation.MapMemory(kDevice, kMemory, 0, 64, 0, &mapped);
  });
  started.wait();
  const bool waited = guest.wait_for(std::chrono::milliseconds(100)) ==
                      std::future_status::timeout;
  {
    std::lock_guard<std::mutex> lock(race.mutex);
    race.proceed = true;
    race.changed.notify_all();
  }
  EXPECT_EQ(submit.get(), VK_SUCCESS);
  const auto mapped = guest.get();
  EXPECT_TRUE(waited);
  EXPECT_EQ(mapped, VK_SUCCESS);
  if (mapped == VK_SUCCESS) emulation.UnmapMemory(kDevice, kMemory);
  emulation.DestroyDevice(kDevice);
  mapping_race = nullptr;
}

TEST(Etc2CpuUploadFailureTest, MissingBindingRejectsPreparation) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Record(emulation);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2CpuUploadFailureTest, OutsideMappingRejectsPreparation) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  source_map_result = VK_SUCCESS;
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 16), VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(kDevice, kMemory, 0, 8, 0, &mapped), VK_SUCCESS);
  Record(emulation);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2CpuUploadFailureTest, MappingFailureReturnsSubmitErrorAndAllowsRetry) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  Record(emulation);
  source_map_result = VK_ERROR_MEMORY_MAP_FAILED;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status,
            VK_ERROR_UNKNOWN);
  source_map_result = VK_ERROR_OUT_OF_HOST_MEMORY;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status,
            VK_ERROR_OUT_OF_HOST_MEMORY);
  source_map_result = VK_ERROR_DEVICE_LOST;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status,
            VK_ERROR_DEVICE_LOST);
  source_map_result = VK_SUCCESS;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2UploadBoundsTest, WholeSizeMapRespectsAllocationEnd) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 24);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 16), VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(kDevice, kMemory, 0, VK_WHOLE_SIZE, 0, &mapped),
            VK_SUCCESS);
  Record(emulation);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  emulation.ReleaseCommandBuffer(kCommand);
  Record(emulation, 8);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2UploadBoundsTest, OutOfAllocationNeverTemporarilyMaps) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 23);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 16), VK_SUCCESS);
  Record(emulation);
  source_maps = 0;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  EXPECT_EQ(source_maps, 0u);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2UploadBoundsTest, RejectsOffsetAndSpanOverflowWithoutMapping) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  const auto max = std::numeric_limits<VkDeviceSize>::max();
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, max - 3),
            VK_SUCCESS);
  for (auto offset : {VkDeviceSize{0}, VkDeviceSize{8}}) {
    Record(emulation, offset);
    source_maps = 0;
    EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status,
              VK_ERROR_UNKNOWN);
    EXPECT_EQ(source_maps, 0u);
    emulation.ReleaseCommandBuffer(kCommand);
  }
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2BufferBoundsTest, RejectsReadPastBufferInsideAllocation) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  MakeBuffer(emulation, 16);
  Record(emulation, 8);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  emulation.ReleaseCommandBuffer(kCommand);
  Record(emulation, 16);
  source_maps = 0;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
  EXPECT_EQ(source_maps, 0u);
  emulation.DestroyDevice(kDevice);
}
TEST(Etc2BufferBoundsTest, RecreatedBufferUsesNewSize) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  MakeBuffer(emulation, 8);
  emulation.DestroyBuffer(kDevice, kSource, nullptr);
  MakeBuffer(emulation, 16);
  Record(emulation, 8);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2UploadSubresourceTest, RejectsInvalidMipLayerAndOffsetBeforeCopy) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  for (int i = 0; i < 5; ++i) {
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    if (i == 0) region.imageSubresource.mipLevel = 3;
    if (i == 1) region.imageSubresource.mipLevel = 32;
    if (i == 2) region.imageSubresource.baseArrayLayer = 2;
    if (i == 3) region.imageOffset.x = -1;
    if (i == 4) region.imageExtent.width = 8;
    recorded_copies.clear();
    Record(emulation, region);
    EXPECT_TRUE(recorded_copies.empty());
    EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_ERROR_UNKNOWN);
    emulation.ReleaseCommandBuffer(kCommand);
  }
  emulation.DestroyDevice(kDevice);
}
TEST(Etc2UploadSubresourceTest, ClipsBlockRoundedMipForAllLayers) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  staging.fill(0xaa);
  source_bytes.fill(0);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 0, 2};
  region.imageExtent = {4, 4, 1};
  recorded_copies.clear();
  Record(emulation, region);
  ASSERT_EQ(recorded_copies.size(), 1u);
  EXPECT_EQ(recorded_copies[0].imageExtent.width, 1u);
  EXPECT_EQ(recorded_copies[0].imageExtent.height, 1u);
  EXPECT_EQ(recorded_copies[0].imageSubresource.layerCount, 2u);
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  const auto offset = recorded_copies[0].bufferOffset;
  EXPECT_NE(staging[offset], 0xaa);
  EXPECT_NE(staging[offset + 2], 0xaa);
  EXPECT_EQ(staging[offset + 4], 0xaa);
  emulation.DestroyDevice(kDevice);
}

TEST(Etc2UploadSubresourceTest, AlignsConsecutiveClippedR16Regions) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  Register(emulation);
  Track(emulation, 128);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kMemory, 0), VK_SUCCESS);
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  info.extent = {4, 4, 1};
  info.mipLevels = 3;
  info.arrayLayers = 2;
  info.imageType = VK_IMAGE_TYPE_2D;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice, &info, nullptr, &image), VK_SUCCESS);
  VkBufferImageCopy regions[2]{};
  regions[0].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 0, 1};
  regions[0].imageExtent = {4, 4, 1};
  regions[1] = regions[0];
  regions[1].imageSubresource.baseArrayLayer = 1;
  regions[1].bufferOffset = 8;
  staging.fill(0xaa);
  source_bytes.fill(0);
  recorded_copies.clear();
  emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, image,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2, regions);
  ASSERT_EQ(recorded_copies.size(), 2u);
  const auto first = recorded_copies[0].bufferOffset;
  const auto second = recorded_copies[1].bufferOffset;
  EXPECT_EQ(first % 4, 0u);
  EXPECT_EQ(second, first + 4);
  ASSERT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  EXPECT_NE(staging[first], 0xaa);
  EXPECT_EQ(staging[first + 2], 0xaa);
  EXPECT_NE(staging[second], 0xaa);
  emulation.DestroyDevice(kDevice);
}


// VK_EXT_map_memory_placed guarantees the memory remains mapped when
// a reserved unmap fails with VK_ERROR_MEMORY_MAP_FAILED.
VKAPI_ATTR VkResult VKAPI_CALL ReserveUnmap(
    VkDevice, const VkMemoryUnmapInfo* info) {
  return (info->flags & VK_MEMORY_UNMAP_RESERVE_BIT_EXT)
             ? VK_ERROR_MEMORY_MAP_FAILED : VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ReserveUnmapGet(
    VkDevice device, const char* name) {
  if (std::strcmp(name, "vkUnmapMemory2") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(ReserveUnmap);
  return Get(device, name);
}

TEST(Etc2MappingLifetimeTest, FailedReservedUnmapRetainsSourceMapping) {
  VulkanEtc2Emulation emulation(4096, 0, false);
  source_map_result = VK_SUCCESS;
  source_maps = 0;
  recorded_copies.clear();
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, memory, ReserveUnmapGet);
  Track(emulation, 128);
  MakeBuffer(emulation, 64);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(kDevice, kMemory, 0, 64, 0, &mapped), VK_SUCCESS);
  ASSERT_NE(mapped, nullptr);
  ASSERT_EQ(source_maps, 1u);
  Record(emulation);

  VkMemoryUnmapInfo unmap{};
  unmap.sType = VK_STRUCTURE_TYPE_MEMORY_UNMAP_INFO;
  unmap.memory = kMemory;
  unmap.flags = VK_MEMORY_UNMAP_RESERVE_BIT_EXT;
  ASSERT_EQ(emulation.UnmapMemory2(kDevice, &unmap), VK_ERROR_MEMORY_MAP_FAILED);

  // The original mapping remains valid, and a second host map would fail.
  source_map_result = VK_ERROR_MEMORY_MAP_FAILED;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  EXPECT_EQ(source_maps, 1u);

  // A later successful ordinary unmap must clear the cached mapping.
  unmap.flags = 0;
  EXPECT_EQ(emulation.UnmapMemory2(kDevice, &unmap), VK_SUCCESS);
  source_map_result = VK_SUCCESS;
  const unsigned maps_before = source_maps;
  EXPECT_EQ(emulation.PrepareSubmit(&kCommand, 1, false).status, VK_SUCCESS);
  EXPECT_EQ(source_maps, maps_before + 1);
  emulation.DestroyDevice(kDevice);
}

}  // namespace
}  // namespace mocktail::graphics
