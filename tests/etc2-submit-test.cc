#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>

#include <array>

namespace mocktail::graphics::detail {
namespace {

const auto kQueue = reinterpret_cast<VkQueue>(0x100);
const auto kCommand = reinterpret_cast<VkCommandBuffer>(0x200);
const auto kDecode = reinterpret_cast<VkCommandBuffer>(0x300);
const auto kWait = reinterpret_cast<VkSemaphore>(0x400);
const auto kBinary = reinterpret_cast<VkSemaphore>(0x500);

struct Decoder {
  bool tracked = true;
  bool decode = true;
  bool signal = true;
  std::vector<bool> async;
  std::vector<VkCommandBuffer> seen;

  bool HasCommands() const { return tracked; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer* buffers, uint32_t count,
                               bool allow_async, VkQueue queue) {
    EXPECT_EQ(queue, kQueue);
    async.push_back(allow_async);
    seen.insert(seen.end(), buffers, buffers + count);
    Etc2SubmitWait result;
    if (signal && allow_async) {
      result.semaphore = kWait;
      result.value = async.size();
    }
    if (decode) result.decode_commands.push_back(kDecode);
    return result;
  }
};

TEST(Etc2Submit, SkipsUntrackedWorkAndPreservesEmptyCalls) {
  Decoder decoder;
  decoder.tracked = false;
  VkCommandBufferSubmitInfo buffer{};
  buffer.commandBuffer = kCommand;
  VkSubmitInfo2 input{};
  input.commandBufferInfoCount = 1;
  input.pCommandBufferInfos = &buffer;
  SubmitScratch<VkSubmitInfo2> scratch;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch), &input);
  decoder.tracked = true;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 0, &input, scratch), &input);
  input.commandBufferInfoCount = 0;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch), &input);
  EXPECT_TRUE(decoder.async.empty());
  EXPECT_EQ(scratch.rewritten.capacity(), 0u);
  EXPECT_EQ(scratch.arrays.capacity(), 0u);
}

TEST(Etc2Submit, PreservesBinaryWaitsSignalsAndEarlierTimelinePointers) {
  Decoder decoder;
  VkProtectedSubmitInfo extension{};
  extension.sType = VK_STRUCTURE_TYPE_PROTECTED_SUBMIT_INFO;
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  VkSubmitInfo input[4]{};
  for (auto i : {1, 3}) {
    input[i].pNext = &extension;
    input[i].commandBufferCount = 1;
    input[i].pCommandBuffers = &kCommand;
    input[i].waitSemaphoreCount = 1;
    input[i].pWaitSemaphores = &kBinary;
    input[i].pWaitDstStageMask = &stage;
    input[i].signalSemaphoreCount = 1;
    input[i].pSignalSemaphores = &kBinary;
  }
  SubmitScratch<VkSubmitInfo> scratch;
  const auto* result = PrepareEtc2Submit(decoder, kQueue, 4, input, scratch);
  ASSERT_NE(result, &input[0]);
  EXPECT_EQ(result[0].pNext, nullptr);
  EXPECT_EQ(result[2].commandBufferCount, 0u);
  for (auto i : {1, 3}) {
    ASSERT_EQ(result[i].commandBufferCount, 2u);
    EXPECT_EQ(result[i].pCommandBuffers[0], kDecode);
    EXPECT_EQ(result[i].pCommandBuffers[1], kCommand);
    ASSERT_EQ(result[i].waitSemaphoreCount, 2u);
    EXPECT_EQ(result[i].pWaitSemaphores[0], kBinary);
    EXPECT_EQ(result[i].pWaitSemaphores[1], kWait);
    EXPECT_EQ(result[i].pWaitDstStageMask[0], stage);
    EXPECT_EQ(result[i].pWaitDstStageMask[1], VK_PIPELINE_STAGE_TRANSFER_BIT);
    const auto* timeline =
        static_cast<const VkTimelineSemaphoreSubmitInfo*>(result[i].pNext);
    ASSERT_NE(timeline, nullptr);
    EXPECT_EQ(timeline->pNext, &extension);
    ASSERT_EQ(timeline->waitSemaphoreValueCount, 2u);
    EXPECT_EQ(timeline->pWaitSemaphoreValues[0], 0u);
    EXPECT_EQ(timeline->pWaitSemaphoreValues[1], i == 1 ? 1u : 2u);
    ASSERT_EQ(timeline->signalSemaphoreValueCount, 1u);
    EXPECT_EQ(timeline->pSignalSemaphoreValues[0], 0u);
    EXPECT_EQ(input[i].pNext, &extension);
    EXPECT_EQ(input[i].commandBufferCount, 1u);
  }
}

TEST(Etc2Submit, FixedExtensionArraysDisableAsyncAndRespectDeviceGroups) {
  Decoder decoder;
  VkTimelineSemaphoreSubmitInfo timeline{};
  timeline.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
  VkDeviceGroupSubmitInfo group{};
  group.sType = VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO;
  VkSubmitInfo input[2]{};
  input[0].pNext = &timeline;
  input[1].pNext = &group;
  for (auto& submit : input) {
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &kCommand;
  }
  SubmitScratch<VkSubmitInfo> scratch;
  const auto* result = PrepareEtc2Submit(decoder, kQueue, 2, input, scratch);
  EXPECT_EQ(decoder.async, (std::vector<bool>{false, false}));
  EXPECT_EQ(result[0].pNext, &timeline);
  EXPECT_EQ(result[0].commandBufferCount, 2u);
  EXPECT_EQ(result[1].pNext, &group);
  EXPECT_EQ(result[1].pCommandBuffers, &kCommand);
}

TEST(Etc2Submit, Submit2KeepsOrderOnBothSidesOfInlineLimit) {
  std::array<VkCommandBufferSubmitInfo, 9> buffers{};
  for (std::size_t i = 0; i < buffers.size(); ++i) {
    buffers[i].commandBuffer = reinterpret_cast<VkCommandBuffer>(i + 1);
    buffers[i].deviceMask = 1;
  }
  VkSemaphoreSubmitInfo binary{};
  binary.semaphore = kBinary;
  for (auto count : {1u, 8u, 9u}) {
    Decoder decoder;
    VkSubmitInfo2 input{};
    input.commandBufferInfoCount = count;
    input.pCommandBufferInfos = buffers.data();
    input.waitSemaphoreInfoCount = 1;
    input.pWaitSemaphoreInfos = &binary;
    SubmitScratch<VkSubmitInfo2> scratch;
    const auto* result = PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch);
    ASSERT_NE(result, &input);
    ASSERT_EQ(decoder.seen.size(), count);
    ASSERT_EQ(result->commandBufferInfoCount, count + 1);
    EXPECT_EQ(result->pCommandBufferInfos[0].commandBuffer, kDecode);
    for (std::size_t i = 0; i < count; ++i) {
      EXPECT_EQ(decoder.seen[i], buffers[i].commandBuffer);
      EXPECT_EQ(result->pCommandBufferInfos[i + 1].commandBuffer,
                decoder.seen[i]);
      EXPECT_EQ(result->pCommandBufferInfos[i + 1].deviceMask, 1u);
    }
    ASSERT_EQ(result->waitSemaphoreInfoCount, 2u);
    EXPECT_EQ(result->pWaitSemaphoreInfos[0].semaphore, kBinary);
    EXPECT_EQ(result->pWaitSemaphoreInfos[1].semaphore, kWait);
    EXPECT_EQ(result->pWaitSemaphoreInfos[1].value, 1u);
    EXPECT_EQ(result->pWaitSemaphoreInfos[1].stageMask,
              VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT);
    EXPECT_EQ(input.commandBufferInfoCount, count);
  }
}

TEST(Etc2Submit, NoMatchReturnsOriginalAndWaitOnlyKeepsCommands) {
  Decoder decoder;
  decoder.decode = false;
  VkSubmitInfo input{};
  input.commandBufferCount = 1;
  input.pCommandBuffers = &kCommand;
  for (bool signal : {false, true}) {
    decoder.signal = signal;
    SubmitScratch<VkSubmitInfo> scratch;
    const auto* result = PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch);
    EXPECT_EQ(result == &input, !signal);
    EXPECT_EQ(result->pCommandBuffers, &kCommand);
    EXPECT_EQ(result->waitSemaphoreCount, signal ? 1u : 0u);
    EXPECT_EQ(scratch.arrays.empty(), !signal);
  }
}

TEST(Etc2Submit, ReuseClearsTimelineAndBinaryWaits) {
  Decoder decoder;
  VkSubmitInfo input{};
  input.commandBufferCount = 1;
  input.pCommandBuffers = &kCommand;
  const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
  input.waitSemaphoreCount = 1;
  input.pWaitSemaphores = &kBinary;
  input.pWaitDstStageMask = &stage;
  input.signalSemaphoreCount = 1;
  input.pSignalSemaphores = &kBinary;
  SubmitScratch<VkSubmitInfo> scratch;
  ASSERT_NE(PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch), &input);
  input.waitSemaphoreCount = input.signalSemaphoreCount = 0;
  input.pWaitSemaphores = input.pSignalSemaphores = nullptr;
  input.pWaitDstStageMask = nullptr;
  const auto* result = PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch);
  ASSERT_NE(result, &input);
  ASSERT_EQ(result->waitSemaphoreCount, 1u);
  EXPECT_EQ(result->pWaitSemaphores[0], kWait);
  const auto* timeline =
      static_cast<const VkTimelineSemaphoreSubmitInfo*>(result->pNext);
  ASSERT_NE(timeline, nullptr);
  EXPECT_EQ(timeline->waitSemaphoreValueCount, 1u);
  EXPECT_EQ(timeline->pWaitSemaphoreValues[0], 2u);
  EXPECT_EQ(timeline->signalSemaphoreValueCount, 0u);
  EXPECT_EQ(timeline->pSignalSemaphoreValues, nullptr);
  decoder.tracked = false;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch), &input);
}

TEST(Etc2Submit, ScratchLeaseReusesStorageButIsReentrant) {
  Decoder decoder;
  VkCommandBufferSubmitInfo buffer{};
  buffer.commandBuffer = kCommand;
  VkSubmitInfo2 input{};
  input.commandBufferInfoCount = 1;
  input.pCommandBufferInfos = &buffer;
  SubmitScratch<VkSubmitInfo2>* address = nullptr;
  {
    SubmitScratchLease<VkSubmitInfo2> outer;
    address = &outer.Get();
    const auto* first = PrepareEtc2Submit(decoder, kQueue, 1, &input, outer);
    ASSERT_NE(first, &input);
    {
      SubmitScratchLease<VkSubmitInfo2> inner;
      EXPECT_NE(&inner.Get(), address);
      ASSERT_NE(PrepareEtc2Submit(decoder, kQueue, 1, &input, inner), &input);
    }
    EXPECT_EQ(first->commandBufferInfoCount, 2u);
    EXPECT_EQ(first->pCommandBufferInfos[0].commandBuffer, kDecode);
  }
  SubmitScratchLease<VkSubmitInfo2> no_work;
  decoder.tracked = false;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &input, no_work), &input);
  decoder.tracked = true;
  SubmitScratchLease<VkSubmitInfo2> next;
  EXPECT_EQ(&next.Get(), address);
  const auto* second = PrepareEtc2Submit(decoder, kQueue, 1, &input, next);
  ASSERT_EQ(second->commandBufferInfoCount, 2u);
  EXPECT_EQ(second->pCommandBufferInfos[1].commandBuffer, kCommand);
  EXPECT_EQ(second->waitSemaphoreInfoCount, 1u);
}

}  // namespace
}  // namespace mocktail::graphics::detail
