#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {
const auto kQueue = reinterpret_cast<VkQueue>(0x100);
const auto kCommand = reinterpret_cast<VkCommandBuffer>(0x200);
const auto kDecode = reinterpret_cast<VkCommandBuffer>(0x300);
const auto kWait = reinterpret_cast<VkSemaphore>(0x400);

struct Decoder {
  bool async_seen = true;
  unsigned calls = 0;
  bool HasCommands() const { return true; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer*, uint32_t,
                               bool allow_async, VkQueue) {
    ++calls;
    async_seen = allow_async;
    Etc2SubmitWait result;
    if (allow_async) {
      result.semaphore = kWait;
      result.value = 1;
    }
    result.decode_commands.push_back(kDecode);
    return result;
  }
};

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

}  // namespace
}  // namespace mocktail::graphics::detail
