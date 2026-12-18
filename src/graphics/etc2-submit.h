#pragma once

#include <vulkan/vulkan.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "mocktail/graphics/vulkan_etc2_emulation.h"

namespace mocktail::graphics::detail {

inline const VkBaseInStructure* FindFeature(const void* chain,
                                            VkStructureType type) {
  const auto* current = static_cast<const VkBaseInStructure*>(chain);
  while (current != nullptr && current->sType != type) {
    current = current->pNext;
  }
  return current;
}

template <class Submit>
struct SubmitArrays;

template <>
struct SubmitArrays<VkSubmitInfo> {
  std::vector<VkCommandBuffer> commands;
  std::vector<VkSemaphore> waits;
  std::vector<VkPipelineStageFlags> stages;
  std::vector<std::uint64_t> wait_values;
  std::vector<std::uint64_t> signal_values;
  VkTimelineSemaphoreSubmitInfo timeline{};
};

template <>
struct SubmitArrays<VkSubmitInfo2> {
  std::vector<VkCommandBufferSubmitInfo> commands;
  std::vector<VkSemaphoreSubmitInfo> waits;
};

// One owner per host call. Allocate only on the first rewrite and never grow
// again: even the addresses of timeline structures in earlier slots must hold.
template <class Submit>
struct SubmitScratch {
  std::vector<Submit> rewritten;
  std::vector<SubmitArrays<Submit>> arrays;
};

inline void AddDecode(const VkSubmitInfo& original, VkSubmitInfo& target,
                      SubmitArrays<VkSubmitInfo>& data,
                      const Etc2SubmitWait& wait) {
  if (!wait.decode_commands.empty()) {
    if (FindFeature(original.pNext,
                    VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO)) {
      std::fprintf(stderr,
                   "  [vulkan] ETC2 GPU decode skipped for a device-group "
                   "submit\n");
    } else {
      data.commands.reserve(wait.decode_commands.size() +
                            original.commandBufferCount);
      data.commands.assign(wait.decode_commands.begin(),
                           wait.decode_commands.end());
      data.commands.insert(
          data.commands.end(), original.pCommandBuffers,
          original.pCommandBuffers + original.commandBufferCount);
      target.commandBufferCount =
          static_cast<std::uint32_t>(data.commands.size());
      target.pCommandBuffers = data.commands.data();
    }
  }
  if (wait.semaphore == VK_NULL_HANDLE) return;

  const auto count = original.waitSemaphoreCount;
  data.waits.reserve(count + 1);
  data.stages.reserve(count + 1);
  if (count != 0) {
    data.waits.assign(original.pWaitSemaphores,
                      original.pWaitSemaphores + count);
    data.stages.assign(original.pWaitDstStageMask,
                       original.pWaitDstStageMask + count);
  }
  data.waits.push_back(wait.semaphore);
  // The earliest consumer of the decoded staging bytes is a transfer.
  data.stages.push_back(VK_PIPELINE_STAGE_TRANSFER_BIT);
  data.wait_values.resize(data.waits.size(), 0);
  data.wait_values.back() = wait.value;
  auto& timeline = data.timeline;
  timeline.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
  timeline.pNext = original.pNext;
  timeline.waitSemaphoreValueCount =
      static_cast<std::uint32_t>(data.waits.size());
  timeline.pWaitSemaphoreValues = data.wait_values.data();
  if (original.signalSemaphoreCount != 0) {
    data.signal_values.resize(original.signalSemaphoreCount, 0);
    timeline.signalSemaphoreValueCount = original.signalSemaphoreCount;
    timeline.pSignalSemaphoreValues = data.signal_values.data();
  }
  target.pNext = &timeline;
  target.waitSemaphoreCount = timeline.waitSemaphoreValueCount;
  target.pWaitSemaphores = data.waits.data();
  target.pWaitDstStageMask = data.stages.data();
}

inline void AddDecode(const VkSubmitInfo2& original, VkSubmitInfo2& target,
                      SubmitArrays<VkSubmitInfo2>& data,
                      const Etc2SubmitWait& wait) {
  if (!wait.decode_commands.empty()) {
    data.commands.reserve(wait.decode_commands.size() +
                          original.commandBufferInfoCount);
    for (VkCommandBuffer decode : wait.decode_commands) {
      VkCommandBufferSubmitInfo info{};
      info.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
      info.commandBuffer = decode;
      data.commands.push_back(info);
    }
    data.commands.insert(
        data.commands.end(), original.pCommandBufferInfos,
        original.pCommandBufferInfos + original.commandBufferInfoCount);
    target.commandBufferInfoCount =
        static_cast<std::uint32_t>(data.commands.size());
    target.pCommandBufferInfos = data.commands.data();
  }
  if (wait.semaphore == VK_NULL_HANDLE) return;
  const auto count = original.waitSemaphoreInfoCount;
  data.waits.reserve(count + 1);
  if (count != 0) {
    data.waits.assign(original.pWaitSemaphoreInfos,
                      original.pWaitSemaphoreInfos + count);
  }
  VkSemaphoreSubmitInfo decoded{};
  decoded.sType = VK_STRUCTURE_TYPE_SEMAPHORE_SUBMIT_INFO;
  decoded.semaphore = wait.semaphore;
  decoded.value = wait.value;
  decoded.stageMask = VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
  data.waits.push_back(decoded);
  target.waitSemaphoreInfoCount = static_cast<std::uint32_t>(data.waits.size());
  target.pWaitSemaphoreInfos = data.waits.data();
}

template <class Emulation>
Etc2SubmitWait DecodeWait(Emulation& etc2, VkQueue queue,
                          const VkSubmitInfo& submit) {
  if (submit.commandBufferCount == 0) return {};
  // A wait cannot be appended without growing the extension's parallel arrays.
  const bool fixed =
      FindFeature(submit.pNext,
                  VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) ||
      FindFeature(submit.pNext, VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO);
  return etc2.PrepareSubmit(submit.pCommandBuffers, submit.commandBufferCount,
                            !fixed, queue);
}

template <class Emulation>
Etc2SubmitWait DecodeWait(Emulation& etc2, VkQueue queue,
                          const VkSubmitInfo2& submit) {
  const auto count = submit.commandBufferInfoCount;
  if (count == 0) return {};
  constexpr std::size_t kInlineCommands = 8;
  std::array<VkCommandBuffer, kInlineCommands> local;
  std::vector<VkCommandBuffer> overflow;
  auto* handles = local.data();
  if (count > local.size()) {
    overflow.resize(count);
    handles = overflow.data();
  }
  for (std::uint32_t i = 0; i < count; ++i) {
    handles[i] = submit.pCommandBufferInfos[i].commandBuffer;
  }
  return etc2.PrepareSubmit(handles, count, true, queue);
}

template <class Emulation, class Submit>
const Submit* PrepareEtc2Submit(Emulation& etc2, VkQueue queue,
                                std::uint32_t count, const Submit* submits,
                                SubmitScratch<Submit>& scratch) {
  if (submits == nullptr || count == 0 || !etc2.HasCommands()) return submits;
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto wait = DecodeWait(etc2, queue, submits[i]);
    if (wait.semaphore == VK_NULL_HANDLE && wait.decode_commands.empty())
      continue;
    if (scratch.rewritten.empty()) {
      scratch.rewritten.assign(submits, submits + count);
      scratch.arrays.resize(count);
    }
    AddDecode(submits[i], scratch.rewritten[i], scratch.arrays[i], wait);
  }
  return scratch.rewritten.empty() ? submits : scratch.rewritten.data();
}

}  // namespace mocktail::graphics::detail
