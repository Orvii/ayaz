#include "mocktail/graphics/etc2_gpu_decoder.h"

#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <type_traits>
#include <vector>

namespace mocktail::graphics {
namespace {

template <class T> T Handle() { return reinterpret_cast<T>(0x100); }
template <class T> struct Noop;
template <class R, class... Args> struct Noop<R (*)(Args...)> {
  static R Call(Args...) {
    if constexpr (!std::is_void_v<R>) return VK_SUCCESS;
  }
};
template <class Info, class H>
VkResult Create(VkDevice, const Info*, const VkAllocationCallbacks*, H* out) {
  *out = Handle<H>();
  return VK_SUCCESS;
}

struct Fake {
  std::vector<uint8_t> bytes;
  std::array<uint32_t, 32> push{};
  VkDeviceSize size = 0;
  VkBufferUsageFlags usage = 0;
  unsigned batch_jobs = 0;
  unsigned direct_jobs = 0;
  bool table_barrier = false;
  bool corrupt = false;

  void Decode(const uint32_t* job, uint32_t layers, bool batched) {
    const auto format = static_cast<EtcFormat>(job[0]);
    const auto width = job[1], height = job[2];
    const auto row_bytes = size_t(width) * EtcBlockBytes(format);
    const auto layer_bytes = Etc2GpuLayerBytes(format, width, height);
    std::vector<uint8_t> tight(row_bytes * height);
    for (uint32_t layer = 0; layer < layers; ++layer) {
      for (uint32_t row = 0; row < height; ++row) {
        const size_t start = size_t(job[3]) * 4 +
            (size_t(layer) * job[5] + size_t(row) * job[4]) *
                EtcBlockBytes(format);
        ASSERT_LE(start + row_bytes, bytes.size());
        std::memcpy(tight.data() + row * row_bytes, bytes.data() + start,
                    row_bytes);
      }
      const auto out = size_t(job[6]) * 4 + layer * layer_bytes;
      ASSERT_LE(out + layer_bytes, bytes.size());
      ASSERT_TRUE(DecodeEtcImage(format, tight.data(), tight.size(),
          width * 4, height * 4, bytes.data() + out, layer_bytes));
      if (batched && corrupt) bytes[out] ^= 1;
    }
    if (batched) ++batch_jobs;
    else ++direct_jobs;
  }
};
Fake* fake = nullptr;
VkResult MakeBuffer(VkDevice, const VkBufferCreateInfo* info,
    const VkAllocationCallbacks*, VkBuffer* out) {
  fake->size = info->size;
  fake->usage = info->usage;
  *out = Handle<VkBuffer>();
  return VK_SUCCESS;
}
void Requirements(VkDevice, VkBuffer, VkMemoryRequirements* out) {
  *out = {fake->size, 4, 1};
}
VkResult Allocate(VkDevice, const VkMemoryAllocateInfo* info,
    const VkAllocationCallbacks*, VkDeviceMemory* out) {
  fake->bytes.resize(info->allocationSize);
  *out = Handle<VkDeviceMemory>();
  return VK_SUCCESS;
}
VkResult Map(VkDevice, VkDeviceMemory, VkDeviceSize offset,
    VkDeviceSize, VkMemoryMapFlags, void** out) {
  *out = fake->bytes.data() + offset;
  return VK_SUCCESS;
}
VkResult Pipelines(VkDevice, VkPipelineCache, uint32_t count,
    const VkComputePipelineCreateInfo*, const VkAllocationCallbacks*,
    VkPipeline* out) {
  static uintptr_t next = 0x200;
  for (uint32_t i = 0; i < count; ++i)
    out[i] = reinterpret_cast<VkPipeline>(next++);
  return VK_SUCCESS;
}
VkResult Sets(VkDevice, const VkDescriptorSetAllocateInfo*,
    VkDescriptorSet* out) {
  *out = Handle<VkDescriptorSet>();
  return VK_SUCCESS;
}
VkResult Commands(VkDevice, const VkCommandBufferAllocateInfo*,
    VkCommandBuffer* out) {
  *out = Handle<VkCommandBuffer>();
  return VK_SUCCESS;
}
void Push(VkCommandBuffer, VkPipelineLayout, VkShaderStageFlags,
    uint32_t offset, uint32_t size, const void* data) {
  ASSERT_LE(offset + size, sizeof(fake->push));
  std::memcpy(reinterpret_cast<uint8_t*>(fake->push.data()) + offset,
              data, size);
}
void Update(VkCommandBuffer, VkBuffer, VkDeviceSize offset,
    VkDeviceSize size, const void* data) {
  ASSERT_TRUE(fake->usage & VK_BUFFER_USAGE_TRANSFER_DST_BIT);
  ASSERT_LE(offset + size, fake->bytes.size());
  std::memcpy(fake->bytes.data() + offset, data, size);
  fake->table_barrier = false;
}
void Barrier(VkCommandBuffer, VkPipelineStageFlags src,
    VkPipelineStageFlags dst, VkDependencyFlags, uint32_t count,
    const VkMemoryBarrier* barriers, uint32_t, const VkBufferMemoryBarrier*,
    uint32_t, const VkImageMemoryBarrier*) {
  if ((src & VK_PIPELINE_STAGE_TRANSFER_BIT) &&
      (dst & VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT) && count &&
      (barriers[0].srcAccessMask & VK_ACCESS_TRANSFER_WRITE_BIT) &&
      (barriers[0].dstAccessMask & VK_ACCESS_SHADER_READ_BIT)) {
    fake->table_barrier = true;
  }
}
void Dispatch(VkCommandBuffer, uint32_t, uint32_t, uint32_t z) {
  if (!(fake->push[8] & 2)) {
    fake->Decode(fake->push.data(), z, false);
    return;
  }
  ASSERT_TRUE(fake->table_barrier);
  ASSERT_LE(z, Etc2GpuDecoder::kMaxBatchJobs);
  for (uint32_t i = 0; i < z; ++i) {
    const auto start = size_t(fake->push[9 + i]) * 4;
    std::array<uint32_t, 9> entry{};
    ASSERT_LE(start + sizeof(entry), fake->bytes.size());
    std::memcpy(entry.data(), fake->bytes.data() + start, sizeof(entry));
    fake->Decode(entry.data(), 1, true);
  }
}
PFN_vkVoidFunction Get(VkDevice, const char* name) {
#define PROC(n, ...) if (!std::strcmp(name, #n)) return reinterpret_cast<PFN_vkVoidFunction>(__VA_ARGS__)
#define NOOP(n) PROC(n, Noop<PFN_##n>::Call)
  PROC(vkCreateShaderModule, Create<VkShaderModuleCreateInfo, VkShaderModule>);
  PROC(vkCreateDescriptorSetLayout, Create<VkDescriptorSetLayoutCreateInfo, VkDescriptorSetLayout>);
  PROC(vkCreatePipelineLayout, Create<VkPipelineLayoutCreateInfo, VkPipelineLayout>);
  PROC(vkCreateDescriptorPool, Create<VkDescriptorPoolCreateInfo, VkDescriptorPool>);
  PROC(vkCreateCommandPool, Create<VkCommandPoolCreateInfo, VkCommandPool>);
  PROC(vkCreateComputePipelines, Pipelines);
  PROC(vkAllocateDescriptorSets, Sets);
  PROC(vkAllocateCommandBuffers, Commands);
  PROC(vkCreateBuffer, MakeBuffer);
  PROC(vkGetBufferMemoryRequirements, Requirements);
  PROC(vkAllocateMemory, Allocate);
  PROC(vkMapMemory, Map);
  PROC(vkCmdPushConstants, Push);
  PROC(vkCmdUpdateBuffer, Update);
  PROC(vkCmdPipelineBarrier, Barrier);
  PROC(vkCmdDispatch, Dispatch);
  NOOP(vkDestroyShaderModule); NOOP(vkDestroyDescriptorSetLayout);
  NOOP(vkDestroyPipelineLayout); NOOP(vkDestroyPipeline);
  NOOP(vkDestroyDescriptorPool); NOOP(vkUpdateDescriptorSets);
  NOOP(vkCmdBindPipeline); NOOP(vkCmdBindDescriptorSets);
  NOOP(vkDestroyBuffer); NOOP(vkFreeMemory); NOOP(vkBindBufferMemory);
  NOOP(vkDestroyCommandPool); NOOP(vkBeginCommandBuffer);
  NOOP(vkEndCommandBuffer); NOOP(vkCmdCopyBuffer);
  NOOP(vkQueueSubmit); NOOP(vkQueueWaitIdle);
#undef NOOP
#undef PROC
  return nullptr;
}

void ExerciseSelfTest(bool corrupt) {
  Fake context;
  context.corrupt = corrupt;
  fake = &context;
  std::string error;
  auto decoder = Etc2GpuDecoder::Create(Handle<VkDevice>(), Get, &error,
                                        false, false);
  ASSERT_NE(decoder, nullptr) << error;
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  const bool passed = decoder->SelfTest(Handle<VkQueue>(), 0, memory, &error);
  EXPECT_EQ(passed, !corrupt) << error;
  EXPECT_GT(context.direct_jobs, 0u);
  EXPECT_EQ(context.batch_jobs, 7u);
  if (corrupt) EXPECT_EQ(error, "self-test batch output differs from the CPU decoder");
  decoder.reset();
  fake = nullptr;
}

TEST(Etc2GpuSelfTestBatchTest, ChecksDirectAndBatchedJobs) { ExerciseSelfTest(false); }
TEST(Etc2GpuSelfTestBatchTest, RejectsCorruptedBatchWithCorrectDirectOutput) {
  ExerciseSelfTest(true);
}

}  // namespace
}  // namespace mocktail::graphics
