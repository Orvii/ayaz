#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>
#include <array>
#include <cstdint>
#include <cstring>

namespace mocktail::graphics {
namespace {
template<class T> T Handle(std::uintptr_t v) { return reinterpret_cast<T>(v); }

const auto kDevice = Handle<VkDevice>(1);
const auto kPhysical = Handle<VkPhysicalDevice>(2);
const auto kSource = Handle<VkBuffer>(3);
const auto kSourceMemory = Handle<VkDeviceMemory>(4);
const auto kStaging = Handle<VkBuffer>(5);
const auto kStagingMemory = Handle<VkDeviceMemory>(6);
const auto kImage = Handle<VkImage>(7);
const auto kCommand = Handle<VkCommandBuffer>(8);
std::array<unsigned char, 64> source;
std::array<unsigned char, 4096> staging;
VkDeviceSize copied_offset;
unsigned copies, timeline_creates, timeline_signals;
VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice,const VkImageCreateInfo*,const VkAllocationCallbacks*,VkImage* out) {
  *out=kImage; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice,VkImage,const VkAllocationCallbacks*) {}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice,const VkBufferCreateInfo*,const VkAllocationCallbacks*,VkBuffer* out) {
  *out=kStaging; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice,VkBuffer,VkMemoryRequirements* out) { *out={4096,16,1}; }
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice,const VkMemoryAllocateInfo*,const VkAllocationCallbacks*,VkDeviceMemory* out) {
  *out=kStagingMemory; return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice,VkBuffer,VkDeviceMemory,VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice,VkDeviceMemory memory,VkDeviceSize offset,VkDeviceSize,VkMemoryMapFlags,void** out) {
  *out=(memory==kSourceMemory?source.data():staging.data())+offset; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice,VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice,VkDeviceMemory,const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice,VkBuffer,const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer,VkBuffer buffer,VkImage,VkImageLayout,uint32_t count,const VkBufferImageCopy* regions) {
  if(buffer==kStaging && count==1) { ++copies; copied_offset=regions[0].bufferOffset; }
}
VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(VkDevice,const VkSemaphoreCreateInfo*,const VkAllocationCallbacks*,VkSemaphore* out) {
  ++timeline_creates; *out=Handle<VkSemaphore>(9); return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL SignalSemaphore(VkDevice,const VkSemaphoreSignalInfo*) {
  ++timeline_signals; return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroySemaphore(VkDevice,VkSemaphore,const VkAllocationCallbacks*) {}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice,const char* name) {
#define PROC(n,f) if(std::strcmp(name,n)==0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage",CreateImage); PROC("vkDestroyImage",DestroyImage);
  PROC("vkCreateBuffer",CreateBuffer); PROC("vkGetBufferMemoryRequirements",Requirements);
  PROC("vkAllocateMemory",Allocate); PROC("vkBindBufferMemory",Bind);
  PROC("vkMapMemory",Map); PROC("vkUnmapMemory",Unmap);
  PROC("vkFreeMemory",Free); PROC("vkDestroyBuffer",DestroyBuffer);
  PROC("vkCmdCopyBufferToImage",Copy); PROC("vkCreateSemaphore",CreateSemaphore);
  PROC("vkSignalSemaphore",SignalSemaphore); PROC("vkDestroySemaphore",DestroySemaphore);
#undef PROC
  return nullptr;
}

TEST(Etc2SyncOnlyTest, LegacyAsyncRequestCompletesUploadWithoutHostTimeline) {
  source.fill(0);
  staging.fill(0xaa);
  copies=timeline_creates=timeline_signals=0;
  VulkanEtc2Emulation emulation(4096,0,false);
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount=1;
  memory.memoryTypes[0].propertyFlags=VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  // A legacy caller can request timeline support, but the emulation must
  // neither create a timeline nor defer any source read.
  emulation.RegisterDevice(kDevice,kPhysical,true,memory,Get,true);
  VkMemoryAllocateInfo allocation{};
  allocation.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocation.allocationSize=source.size();
  emulation.TrackAllocation(kDevice,&allocation,kSourceMemory);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice,kSource,kSourceMemory,0),VK_SUCCESS);
  VkImageCreateInfo image{};
  image.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image.imageType=VK_IMAGE_TYPE_2D;
  image.format=VK_FORMAT_EAC_R11_UNORM_BLOCK;
  image.extent={4,4,1};
  image.mipLevels=image.arrayLayers=1;
  image.samples=VK_SAMPLE_COUNT_1_BIT;
  image.usage=VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImage result=VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice,&image,nullptr,&result),VK_SUCCESS);
  VkBufferImageCopy region{};
  region.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
  region.imageExtent={4,4,1};
  emulation.CmdCopyBufferToImage(kDevice,kCommand,kSource,result,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,1,&region);
  const auto prepared=emulation.PrepareSubmit(&kCommand,1,true);
  EXPECT_EQ(prepared.status,VK_SUCCESS);
  EXPECT_EQ(prepared.semaphore,VK_NULL_HANDLE);
  EXPECT_EQ(prepared.value,0u);
  EXPECT_EQ(prepared.source_read_ticket,0u);
  EXPECT_EQ(timeline_creates,0u);
  EXPECT_EQ(timeline_signals,0u);
  ASSERT_EQ(copies,1u);
  ASSERT_LT(copied_offset,staging.size());
  EXPECT_NE(staging[copied_offset],0xaa);
  emulation.ReleaseCommandBuffer(kCommand);
  emulation.DestroyDevice(kDevice);
}

struct LegacyWaitDecoder {
  bool HasCommands() const { return true; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer*,uint32_t,bool allow_async,VkQueue) {
    EXPECT_FALSE(allow_async);
    Etc2SubmitWait result;
    // Deliberately return obsolete fields; forwarding must ignore them.
    result.semaphore=Handle<VkSemaphore>(99);
    result.value=12;
    return result;
  }
};
TEST(Etc2SyncOnlyTest, LeavesGuestWaitArraysAndTimelineValuesIntact) {
  LegacyWaitDecoder decoder;
  VkSemaphore guest=Handle<VkSemaphore>(10);
  uint64_t value=42;
  VkPipelineStageFlags stage=VK_PIPELINE_STAGE_TRANSFER_BIT;
  VkTimelineSemaphoreSubmitInfo timeline{};
  timeline.sType=VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
  timeline.waitSemaphoreValueCount=1;
  timeline.pWaitSemaphoreValues=&value;
  VkSubmitInfo submit{};
  submit.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.pNext=&timeline;
  submit.waitSemaphoreCount=1;
  submit.pWaitSemaphores=&guest;
  submit.pWaitDstStageMask=&stage;
  submit.commandBufferCount=1;
  submit.pCommandBuffers=&kCommand;
  detail::SubmitScratch<VkSubmitInfo> scratch;
  EXPECT_EQ(detail::PrepareEtc2Submit(decoder,VK_NULL_HANDLE,1,&submit,scratch,true),&submit);
  VkCommandBufferSubmitInfo command{};
  command.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  command.commandBuffer=kCommand;
  VkSemaphoreSubmitInfo wait{};
  wait.sType=VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
  wait.semaphore=guest;
  wait.value=value;
  wait.stageMask=VK_PIPELINE_STAGE_2_TRANSFER_BIT;
  VkSubmitInfo2 submit2{};
  submit2.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit2.waitSemaphoreInfoCount=1;
  submit2.pWaitSemaphoreInfos=&wait;
  submit2.commandBufferInfoCount=1;
  submit2.pCommandBufferInfos=&command;
  detail::SubmitScratch<VkSubmitInfo2> scratch2;
  EXPECT_EQ(detail::PrepareEtc2Submit(decoder,VK_NULL_HANDLE,1,&submit2,scratch2,true),&submit2);
}
}  // namespace
}  // namespace mocktail::graphics
