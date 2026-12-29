#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <type_traits>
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

// One reusable slot per submitting thread. Reentrant calls use an independent
// local owner, and abnormal submissions do not retain unbounded scratch space.
template <class Submit>
class SubmitScratchLease {
 public:
  SubmitScratchLease() = default;
  ~SubmitScratchLease() {
    if (!owns_) return;
    auto& scratch = slot_->scratch;
    // Only a rewritten submission could have increased retained storage.
    if (!scratch.rewritten.empty()) {
      bool oversized = scratch.rewritten.capacity() > 64 ||
                       scratch.arrays.capacity() > 64;
      for (const auto& data : scratch.arrays) {
        oversized = oversized || data.commands.capacity() > 1024 ||
                    data.waits.capacity() > 1024;
        if constexpr (std::is_same_v<Submit, VkSubmitInfo>) {
          oversized = oversized || data.stages.capacity() > 1024 ||
                      data.wait_values.capacity() > 1024 ||
                      data.signal_values.capacity() > 1024;
        }
      }
      if (oversized) scratch = {};
    }
    slot_->busy = false;
  }
  SubmitScratchLease(const SubmitScratchLease&) = delete;
  SubmitScratchLease& operator=(const SubmitScratchLease&) = delete;

  SubmitScratch<Submit>& Get() {
    if (!slot_) {
      slot_ = &GetSlot();
      if (!slot_->busy) {
        slot_->busy = true;
        owns_ = true;
      }
    }
    return owns_ ? slot_->scratch : local_;
  }

 private:
  struct Slot {
    SubmitScratch<Submit> scratch;
    bool busy = false;
  };
  static Slot& GetSlot() {
    static thread_local Slot slot;
    return slot;
  }
  Slot* slot_ = nullptr;
  SubmitScratch<Submit> local_;
  bool owns_ = false;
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
  data.waits.clear();
  data.stages.clear();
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
  data.wait_values.assign(data.waits.size(), 0);
  data.wait_values.back() = wait.value;
  auto& timeline = data.timeline;
  timeline = {};
  timeline.sType = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
  timeline.pNext = original.pNext;
  timeline.waitSemaphoreValueCount =
      static_cast<std::uint32_t>(data.waits.size());
  timeline.pWaitSemaphoreValues = data.wait_values.data();
  if (original.signalSemaphoreCount != 0) {
    data.signal_values.assign(original.signalSemaphoreCount, 0);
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
    data.commands.clear();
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
  data.waits.clear();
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
                          const VkSubmitInfo& submit, bool allow_async = true) {
  if (submit.commandBufferCount == 0) return {};
  // A wait cannot be appended without growing the extension's parallel arrays.
  const bool fixed =
      FindFeature(submit.pNext,
                  VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) ||
      FindFeature(submit.pNext, VK_STRUCTURE_TYPE_DEVICE_GROUP_SUBMIT_INFO);
  return etc2.PrepareSubmit(submit.pCommandBuffers, submit.commandBufferCount,
                            allow_async && !fixed, queue);
}

template <class Emulation>
Etc2SubmitWait DecodeWait(Emulation& etc2, VkQueue queue,
                          const VkSubmitInfo2& submit, bool allow_async = true) {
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
  return etc2.PrepareSubmit(handles, count, allow_async, queue);
}

// Do not hold the staging transaction lock for unrelated queue work: it
// may signal a dependency of an earlier tracked submission.
template <class Submit>
std::unique_lock<std::mutex> LockStagingSubmit(
    VulkanEtc2Emulation& etc2, VkDevice device,
    std::uint32_t count, const Submit* submits) {
  if (!submits || !etc2.HasCommands()) return {};
  for (std::uint32_t i = 0; i < count; ++i) {
    if constexpr (std::is_same_v<Submit, VkSubmitInfo>) {
      if (etc2.HasTrackedGpuReadCommands(device, submits[i].pCommandBuffers,
                                         submits[i].commandBufferCount))
        return etc2.LockGpuReadSubmissions(device);
    } else {
      for (std::uint32_t j = 0; j < submits[i].commandBufferInfoCount; ++j)
        if (etc2.HasTrackedGpuReadCommands(
                device, &submits[i].pCommandBufferInfos[j].commandBuffer, 1))
          return etc2.LockGpuReadSubmissions(device);
    }
  }
  return {};
}

template <class Emulation, class Submit, class GetScratch>
const Submit* PrepareEtc2SubmitImpl(Emulation& etc2, VkQueue queue,
                                    std::uint32_t count, const Submit* submits,
                                    GetScratch get_scratch, bool allow_async,
                                    VkResult* status,
                                    std::uint64_t* source_read_ticket,
                                    std::vector<VkCommandBuffer>* staging_commands) {
  if (status) *status = VK_SUCCESS;
  if (source_read_ticket) *source_read_ticket = 0;
  if (staging_commands) staging_commands->clear();
  if (submits == nullptr || count == 0 || !etc2.HasCommands()) return submits;
  SubmitScratch<Submit>* scratch = nullptr;
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto wait = DecodeWait(etc2, queue, submits[i], allow_async);
    if (source_read_ticket) {
      *source_read_ticket = std::max(*source_read_ticket, wait.source_read_ticket);
    }
    if (staging_commands) {
      for (auto command : wait.staging_commands)
        if (std::find(staging_commands->begin(), staging_commands->end(), command) ==
            staging_commands->end()) staging_commands->push_back(command);
    }
    if (wait.status != VK_SUCCESS) {
      if (status) *status = wait.status;
      return nullptr;
    }
    if (wait.semaphore == VK_NULL_HANDLE && wait.decode_commands.empty())
      continue;
    if (!scratch) {
      // Ordinary submits never even access thread-local scratch storage.
      scratch = &get_scratch();
      scratch->rewritten.assign(submits, submits + count);
      scratch->arrays.resize(count);
    }
    AddDecode(submits[i], scratch->rewritten[i], scratch->arrays[i], wait);
  }
  return scratch ? scratch->rewritten.data() : submits;
}

template <class Emulation, class Submit>
const Submit* PrepareEtc2Submit(Emulation& etc2, VkQueue queue,
                                std::uint32_t count, const Submit* submits,
                                SubmitScratch<Submit>& scratch,
                                bool allow_async = true,
                                VkResult* status = nullptr,
                                std::uint64_t* source_read_ticket = nullptr,
                                std::vector<VkCommandBuffer>* staging_commands = nullptr) {
  scratch.rewritten.clear();
  return PrepareEtc2SubmitImpl(etc2, queue, count, submits,
                              [&]() -> auto& { return scratch; }, allow_async, status, source_read_ticket, staging_commands);
}

template <class Emulation, class Submit>
const Submit* PrepareEtc2Submit(Emulation& etc2, VkQueue queue,
                                std::uint32_t count, const Submit* submits,
                                SubmitScratchLease<Submit>& scratch,
                                bool allow_async = true,
                                VkResult* status = nullptr,
                                std::uint64_t* source_read_ticket = nullptr,
                                std::vector<VkCommandBuffer>* staging_commands = nullptr) {
  return PrepareEtc2SubmitImpl(etc2, queue, count, submits,
                              [&]() -> auto& { return scratch.Get(); }, allow_async, status, source_read_ticket, staging_commands);
}

}  // namespace mocktail::graphics::detail
