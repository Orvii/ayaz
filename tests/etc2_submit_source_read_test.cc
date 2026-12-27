#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>

namespace mocktail::graphics::detail {
namespace {
struct Decoder {
  unsigned calls = 0;
  unsigned fail_on = 0;
  bool HasCommands() const { return true; }
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer*, uint32_t, bool, VkQueue) {
    Etc2SubmitWait wait;
    if (++calls == fail_on) {
      wait.status = VK_ERROR_OUT_OF_HOST_MEMORY;
    } else {
      wait.semaphore = reinterpret_cast<VkSemaphore>(0x100);
      wait.value = calls + 10;
      wait.source_read_ticket = wait.value;
    }
    return wait;
  }
};

TEST(Etc2SubmitSourceReadTest, EarlierReadsSurvivePreparationFailure) {
  Decoder decoder;
  decoder.fail_on = 2;
  const auto command = reinterpret_cast<VkCommandBuffer>(0x200);
  VkSubmitInfo submits[2]{};
  for (auto& submit : submits) {
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &command;
  }
  SubmitScratchLease<VkSubmitInfo> scratch;
  VkResult status = VK_SUCCESS;
  uint64_t ticket = 0;
  EXPECT_EQ(PrepareEtc2Submit(decoder, VK_NULL_HANDLE, 2, submits, scratch,
                              true, &status, &ticket), nullptr);
  EXPECT_EQ(status, VK_ERROR_OUT_OF_HOST_MEMORY);
  EXPECT_EQ(ticket, 11u);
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
