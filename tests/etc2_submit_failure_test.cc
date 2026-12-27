#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {

const auto kQueue = reinterpret_cast<VkQueue>(0x100);
const auto kCommand = reinterpret_cast<VkCommandBuffer>(0x200);
const auto kDecode = reinterpret_cast<VkCommandBuffer>(0x300);
const auto kWait = reinterpret_cast<VkSemaphore>(0x400);

struct Decoder {
  unsigned calls = 0;
  unsigned fail_on = 0;
  VkResult failure = VK_ERROR_DEVICE_LOST;
  bool async_seen = true;
  bool HasCommands() const { return true; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer*, uint32_t,
                               bool allow_async, VkQueue) {
    async_seen = allow_async;
    Etc2SubmitWait result;
    if (++calls == fail_on) {
      result.status = failure;
      return result;
    }
    result.decode_commands.push_back(kDecode);
    if (allow_async) {
      result.semaphore = kWait;
      result.value = calls + 10;
      result.source_read_ticket = result.value;
    }
    return result;
  }
};

TEST(Etc2SubmitFailureTest, LegacyFailureStopsArrayAndPreservesEarlierReadTicket) {
  Decoder decoder;
  decoder.fail_on = 2;
  VkSubmitInfo submits[3]{};
  for (auto& submit : submits) {
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &kCommand;
  }
  SubmitScratchLease<VkSubmitInfo> scratch;
  VkResult status = VK_SUCCESS;
  uint64_t ticket = 0;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 3, submits, scratch, true,
                              &status, &ticket), nullptr);
  EXPECT_EQ(status, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(ticket, 11u);
  EXPECT_EQ(decoder.calls, 2u);
  Decoder oom;
  oom.fail_on = 2;
  oom.failure = VK_ERROR_OUT_OF_HOST_MEMORY;
  EXPECT_EQ(PrepareEtc2Submit(oom, kQueue, 3, submits, scratch, true,
                              &status, &ticket), nullptr);
  EXPECT_EQ(status, VK_ERROR_OUT_OF_HOST_MEMORY);
  EXPECT_EQ(ticket, 11u);
  for (const auto& submit : submits) {
    EXPECT_EQ(submit.pCommandBuffers, &kCommand);
    EXPECT_EQ(submit.commandBufferCount, 1u);
  }
}

TEST(Etc2SubmitFailureTest, Submit2ReturnsExactPreparationError) {
  Decoder decoder;
  decoder.fail_on = 1;
  decoder.failure = VK_ERROR_OUT_OF_DEVICE_MEMORY;
  VkCommandBufferSubmitInfo command{};
  command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  command.commandBuffer = kCommand;
  VkSubmitInfo2 submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  submit.commandBufferInfoCount = 1;
  submit.pCommandBufferInfos = &command;
  SubmitScratch<VkSubmitInfo2> scratch;
  VkResult status = VK_SUCCESS;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &submit, scratch, false,
                              &status), nullptr);
  EXPECT_EQ(status, VK_ERROR_OUT_OF_DEVICE_MEMORY);
  EXPECT_EQ(decoder.calls, 1u);
}

TEST(Etc2SubmitFailureTest, SuccessfulRetryClearsPreviousStatus) {
  Decoder decoder;
  decoder.fail_on = 1;
  VkSubmitInfo submit{};
  submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &kCommand;
  SubmitScratch<VkSubmitInfo> scratch;
  VkResult status = VK_SUCCESS;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 1, &submit, scratch, true,
                              &status), nullptr);
  EXPECT_EQ(status, VK_ERROR_DEVICE_LOST);
  const auto* prepared =
      PrepareEtc2Submit(decoder, kQueue, 1, &submit, scratch, true, &status);
  ASSERT_NE(prepared, nullptr);
  EXPECT_EQ(status, VK_SUCCESS);
  ASSERT_EQ(prepared->commandBufferCount, 2u);
  EXPECT_EQ(prepared->pCommandBuffers[0], kDecode);
}

TEST(Etc2SubmitSync, LegacySubmitKeepsGpuCommandsButAddsNoTimelineWait) {
  Decoder decoder;
  VkSubmitInfo input{};
  input.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  input.commandBufferCount = 1;
  input.pCommandBuffers = &kCommand;
  SubmitScratch<VkSubmitInfo> scratch;
  const auto* result =
      PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch, false);
  ASSERT_EQ(decoder.calls, 1u);
  EXPECT_FALSE(decoder.async_seen);
  ASSERT_NE(result, &input);
  EXPECT_EQ(result->waitSemaphoreCount, 0u);
  EXPECT_EQ(result->pNext, nullptr);
  ASSERT_EQ(result->commandBufferCount, 2u);
  EXPECT_EQ(result->pCommandBuffers[0], kDecode);
  EXPECT_EQ(result->pCommandBuffers[1], kCommand);
}

TEST(Etc2SubmitSync, Submit2KeepsGpuCommandsButAddsNoTimelineWait) {
  Decoder decoder;
  VkCommandBufferSubmitInfo command{};
  command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
  command.commandBuffer = kCommand;
  VkSubmitInfo2 input{};
  input.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
  input.commandBufferInfoCount = 1;
  input.pCommandBufferInfos = &command;
  SubmitScratchLease<VkSubmitInfo2> scratch;
  const auto* result =
      PrepareEtc2Submit(decoder, kQueue, 1, &input, scratch, false);
  ASSERT_EQ(decoder.calls, 1u);
  EXPECT_FALSE(decoder.async_seen);
  ASSERT_NE(result, &input);
  EXPECT_EQ(result->waitSemaphoreInfoCount, 0u);
  ASSERT_EQ(result->commandBufferInfoCount, 2u);
  EXPECT_EQ(result->pCommandBufferInfos[0].commandBuffer, kDecode);
  EXPECT_EQ(result->pCommandBufferInfos[1].commandBuffer, kCommand);
}

TEST(Etc2SubmitSourceReadTest, Submit2ReportsLatestReadAndClearsOnEmptyCall) {
  Decoder decoder;
  VkCommandBufferSubmitInfo command{};
  command.commandBuffer = reinterpret_cast<VkCommandBuffer>(0x200);
  VkSubmitInfo2 submits[2]{};
  for (auto& submit : submits) {
    submit.commandBufferInfoCount = 1;
    submit.pCommandBufferInfos = &command;
  }
  SubmitScratch<VkSubmitInfo2> scratch;
  VkResult status = VK_SUCCESS;
  uint64_t ticket = 0;
  EXPECT_NE(PrepareEtc2Submit(decoder, VK_NULL_HANDLE, 2, submits, scratch,
                              true, &status, &ticket), nullptr);
  EXPECT_EQ(ticket, 12u);
  EXPECT_EQ(PrepareEtc2Submit(decoder, VK_NULL_HANDLE, 0, submits, scratch,
                              true, &status, &ticket), submits);
  EXPECT_EQ(ticket, 0u);
}

}  // namespace
}  // namespace mocktail::graphics::detail
