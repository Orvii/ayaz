#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {

const auto kQueue = reinterpret_cast<VkQueue>(0x100);
const auto kCommand = reinterpret_cast<VkCommandBuffer>(0x200);
const auto kDecode = reinterpret_cast<VkCommandBuffer>(0x300);
const auto kWait = reinterpret_cast<VkSemaphore>(0x400);

struct FailingDecoder {
  unsigned calls = 0;
  unsigned fail_on = 1;
  VkResult failure = VK_ERROR_DEVICE_LOST;
  bool HasCommands() const { return true; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer*, uint32_t, bool, VkQueue) {
    Etc2SubmitWait result;
    if (++calls == fail_on) {
      result.status = failure;
      return result;
    }
    result.decode_commands.push_back(kDecode);
    result.semaphore = kWait;
    result.value = calls;
    return result;
  }
};

TEST(Etc2SubmitFailureTest, LegacyFailureStopsWholeSubmitArray) {
  FailingDecoder decoder;
  decoder.fail_on = 2;
  VkSubmitInfo submits[3]{};
  for (auto& submit : submits) {
    submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &kCommand;
  }
  SubmitScratchLease<VkSubmitInfo> scratch;
  VkResult status = VK_SUCCESS;
  EXPECT_EQ(PrepareEtc2Submit(decoder, kQueue, 3, submits, scratch, true,
                              &status), nullptr);
  EXPECT_EQ(status, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(decoder.calls, 2u);
  for (const auto& submit : submits) {
    EXPECT_EQ(submit.pCommandBuffers, &kCommand);
    EXPECT_EQ(submit.commandBufferCount, 1u);
  }
}

TEST(Etc2SubmitFailureTest, Submit2ReturnsExactPreparationError) {
  FailingDecoder decoder;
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
  FailingDecoder decoder;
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

}  // namespace
}  // namespace mocktail::graphics::detail
