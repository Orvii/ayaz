#pragma once

#include <vulkan/vulkan.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mocktail::graphics::detail {

// Compatibility for the native 3D atlases whose first submitted barrier
// assumes shader-read layout. The caller enables this only on a Haswell
// device with exactly one unprotected graphics queue.
class NativeAtlasLayouts {
 public:
  void Enable(VkDevice device, uint32_t family, PFN_vkGetDeviceProcAddr get) {
    Device d;
    d.family = family;
#define PROC(member, name) d.member = reinterpret_cast<PFN_##name>(get(device, #name))
    PROC(create_pool, vkCreateCommandPool);
    PROC(destroy_pool, vkDestroyCommandPool);
    PROC(allocate, vkAllocateCommandBuffers);
    PROC(free, vkFreeCommandBuffers);
    PROC(begin, vkBeginCommandBuffer);
    PROC(end, vkEndCommandBuffer);
    PROC(barrier, vkCmdPipelineBarrier);
#undef PROC
    if (!d.create_pool || !d.destroy_pool || !d.allocate || !d.free ||
        !d.begin || !d.end || !d.barrier) return;
    std::lock_guard<std::mutex> lock(mutex_);
    devices_.try_emplace(device, std::move(d));
    enabled_.store(true, std::memory_order_release);
  }

  bool Enabled() const { return enabled_.load(std::memory_order_acquire); }
  bool HasCommands() const {
    return has_commands_.load(std::memory_order_acquire);
  }

  // Restrict the workaround to the two observed native atlas descriptions.
  static bool Candidate(const VkImageCreateInfo& i) {
    return !i.pNext && i.flags == 0 && i.imageType == VK_IMAGE_TYPE_3D &&
           (i.format == VK_FORMAT_R8G8B8A8_UNORM ||
            i.format == VK_FORMAT_R8G8_UNORM) &&
           i.extent.width == 256 && i.extent.height == 256 &&
           i.extent.depth == 64 && i.mipLevels == 1 && i.arrayLayers == 1 &&
           i.samples == VK_SAMPLE_COUNT_1_BIT &&
           i.tiling == VK_IMAGE_TILING_OPTIMAL &&
           i.usage == (VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                       VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                       VK_IMAGE_USAGE_SAMPLED_BIT) &&
           i.sharingMode == VK_SHARING_MODE_EXCLUSIVE &&
           i.initialLayout == VK_IMAGE_LAYOUT_UNDEFINED;
  }

  void Created(VkDevice device, VkImage image, const VkImageCreateInfo& info) {
    if (!Enabled() || !Candidate(info)) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    // At most 16 candidates in a device generation, including retired ones.
    // Successful initialization buffers live until device teardown.
    if (d == devices_.end() || d->second.created >= 16) return;
    if (d->second.pending.emplace(image, ++generation_).second) {
      ++d->second.created;
      ++pending_;
      d->second.candidates[image] = generation_;
      if (d->second.created == 1)
        std::fprintf(stderr, "  [vulkan] tracking fresh native 3D atlas layouts\n");
    }
  }

  void Destroyed(VkDevice device, VkImage image) {
    if (!Enabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d != devices_.end()) {
      if (d->second.pending.erase(image)) --pending_;
      d->second.candidates.erase(image);
    }
  }

  // The observed atlas transition names transfer stages but no destination
  // access. Layout transitions write image memory, so its following copy
  // needs TRANSFER_WRITE visibility. Repeated uploads also need execution
  // ordering after earlier shader reads; no source access is needed for WAR.
  // Limit the repair to this exact native image and whole, same-owner
  // SHADER_READ_ONLY -> TRANSFER_DST transition. Preserve all guest scopes.
  const VkImageMemoryBarrier* RepairBarrierScopes(
      VkDevice device, uint32_t count, const VkImageMemoryBarrier* barriers,
      VkPipelineStageFlags* source_stage,
      VkPipelineStageFlags* destination_stage,
      std::vector<VkImageMemoryBarrier>* scratch) {
    if (!Enabled() || !barriers || !count || !source_stage ||
        !destination_stage || !scratch) return barriers;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end()) return barriers;
    bool copied = false;
    for (uint32_t index = 0; index < count; ++index) {
      const auto& b = barriers[index];
      if (!NeedsTransferScope(d->second, b)) continue;
      *source_stage |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
      if ((*destination_stage & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT) == 0)
        *destination_stage |= VK_PIPELINE_STAGE_TRANSFER_BIT;
      if ((b.dstAccessMask & (VK_ACCESS_TRANSFER_WRITE_BIT |
                             VK_ACCESS_MEMORY_WRITE_BIT)) != 0) continue;
      if (!copied) {
        scratch->assign(barriers, barriers + count);
        copied = true;
      }
      (*scratch)[index].dstAccessMask |= VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    return copied ? scratch->data() : barriers;
  }

  const VkImageMemoryBarrier2* RepairBarrierScopes2(
      VkDevice device, uint32_t count, const VkImageMemoryBarrier2* barriers,
      std::vector<VkImageMemoryBarrier2>* scratch) {
    if (!Enabled() || !barriers || !count || !scratch) return barriers;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end()) return barriers;
    bool copied = false;
    for (uint32_t index = 0; index < count; ++index) {
      const auto& b = barriers[index];
      if (!NeedsTransferScope(d->second, b)) continue;
      const bool source_scoped =
          (b.srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT) != 0;
      const bool destination_scoped =
          (b.dstStageMask & (VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT |
                            VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT |
                            VK_PIPELINE_STAGE_2_COPY_BIT)) != 0;
      const bool destination_visible =
          (b.dstAccessMask & (VK_ACCESS_2_TRANSFER_WRITE_BIT |
                             VK_ACCESS_2_MEMORY_WRITE_BIT)) != 0;
      if (source_scoped && destination_scoped && destination_visible) continue;
      if (!copied) {
        scratch->assign(barriers, barriers + count);
        copied = true;
      }
      auto& repaired = (*scratch)[index];
      repaired.srcStageMask |= VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      if (!destination_scoped)
        repaired.dstStageMask |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
      if (!destination_visible)
        repaired.dstAccessMask |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    }
    return copied ? scratch->data() : barriers;
  }

  void Reset(VkCommandBuffer command) {
    if (!HasCommands()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.erase(command);
    has_commands_.store(!commands_.empty(), std::memory_order_release);
  }

  void DestroyDevice(VkDevice device) {
    if (!Enabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end()) return;
    pending_ -= d->second.pending.size();
    if (d->second.pool)
      d->second.destroy_pool(device, d->second.pool, nullptr);
    devices_.erase(d);
    for (auto i = commands_.begin(); i != commands_.end();) {
      if (i->second.device == device) i = commands_.erase(i);
      else ++i;
    }
    enabled_.store(!devices_.empty(), std::memory_order_release);
    has_commands_.store(!commands_.empty(), std::memory_order_release);
  }

  template<class Barrier>
  void Record(VkDevice device, VkCommandBuffer command, uint32_t count,
              const Barrier* barriers, bool may_repair = true) {
    if (!pending_.load(std::memory_order_acquire) || !barriers) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end() || d->second.pending.empty()) return;
    for (uint32_t i = 0; i < count; ++i) {
      const auto& b = barriers[i];
      auto image = d->second.pending.find(b.image);
      if (image == d->second.pending.end()) continue;
      const auto& r = b.subresourceRange;
      const bool complete =
          r.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
          r.baseMipLevel == 0 && (r.levelCount == 1 ||
                                  r.levelCount == VK_REMAINING_MIP_LEVELS) &&
          r.baseArrayLayer == 0 && (r.layerCount == 1 ||
                                   r.layerCount == VK_REMAINING_ARRAY_LAYERS);
      const bool owned = b.srcQueueFamilyIndex == b.dstQueueFamilyIndex &&
          (b.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED ||
           b.srcQueueFamilyIndex == d->second.family);
      const bool repair = may_repair && !b.pNext && complete && owned &&
          b.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
          (b.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ||
           b.newLayout == VK_IMAGE_LAYOUT_GENERAL);
      Add(command, device, {b.image, image->second, repair});
    }
  }

  void Execute(VkDevice device, VkCommandBuffer primary, uint32_t count,
               const VkCommandBuffer* secondaries) {
    if (!pending_.load(std::memory_order_acquire) || !secondaries) return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (uint32_t i = 0; i < count; ++i) {
      auto child = commands_.find(secondaries[i]);
      if (child == commands_.end() || child->second.device != device ||
          secondaries[i] == primary) continue;
      // A valid executable primary cannot replay a subsequently reset
      // secondary. Preserve the child's position in primary recording order.
      const auto uses = child->second.uses;
      for (const auto& use : uses) Add(primary, device, use);
    }
  }

  template<class Info, class Host>
  VkResult Forward(VkDevice device, uint32_t count, const Info* infos,
                   Host&& host) {
    if (!pending_.load(std::memory_order_acquire) || !infos || !count)
      return host(infos);
    std::unique_lock<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end() || d->second.pending.empty()) {
      lock.unlock();
      return host(infos);
    }
    using Cmd = std::conditional_t<std::is_same_v<Info, VkSubmitInfo>,
                                   VkCommandBuffer, VkCommandBufferSubmitInfo>;
    std::vector<Use> observed;
    std::vector<VkCommandBuffer> allocated;
    std::vector<Info> rewritten;
    std::vector<std::vector<Cmd>> commands;
    unsigned repaired = 0;
    for (uint32_t i = 0; i < count; ++i) {
      const auto& info = infos[i];
      const bool supported = Supported(info);
      std::vector<VkImageMemoryBarrier> init;
      ForCommands(info, [&](VkCommandBuffer command) {
        auto c = commands_.find(command);
        if (c == commands_.end() || c->second.device != device) return;
        for (const Use& use : c->second.uses) {
          auto image = d->second.pending.find(use.image);
          if (image == d->second.pending.end() || image->second != use.generation ||
              Contains(observed, use)) continue;
          observed.push_back(use);
          if (!supported || !use.repair) continue;
          VkImageMemoryBarrier b{};
          b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
          b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
          b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
          b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
          b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
          b.image = use.image;
          b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
          init.push_back(b);
        }
      });
      if (init.empty()) continue;
      VkCommandBuffer prelude = VK_NULL_HANDLE;
      VkResult result = Prelude(device, d->second, init, &prelude);
      if (result != VK_SUCCESS) {
        Free(device, d->second, allocated);
        return result;
      }
      allocated.push_back(prelude);
      repaired += init.size();
      if (rewritten.empty()) {
        rewritten.assign(infos, infos + count);
        commands.resize(count);
      }
      Prepend(info, prelude, rewritten[i], commands[i]);
    }
    // The sole guest queue is externally synchronized by its caller. The
    // existing overlay queue lock still surrounds the real host submission.
    lock.unlock();
    const VkResult result = host(rewritten.empty() ? infos : rewritten.data());
    lock.lock();
    d = devices_.find(device);
    if (d != devices_.end()) {
      if (result == VK_SUCCESS) {
        for (const Use& use : observed) {
          auto image = d->second.pending.find(use.image);
          if (image != d->second.pending.end() && image->second == use.generation) {
            d->second.pending.erase(image);
            --pending_;
          }
        }
        if (repaired)
          std::fprintf(stderr, "  [vulkan] initialized %u fresh native 3D atlas layouts before first submit\n", repaired);
      } else if (result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                 result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        // Vulkan guarantees no referenced resources were changed on OOM.
        Free(device, d->second, allocated);
      } else {
        // Uncertain execution: keep buffers until teardown, never retry.
        pending_ -= d->second.pending.size();
        d->second.pending.clear();
      }
    }
    return result;
  }

 private:
  struct Use { VkImage image; uint64_t generation; bool repair; };
  struct Command { VkDevice device; std::vector<Use> uses; };
  struct Device {
    uint32_t family = 0;
    unsigned created = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::unordered_map<VkImage, uint64_t> pending;
    std::unordered_map<VkImage, uint64_t> candidates;
    PFN_vkCreateCommandPool create_pool = nullptr;
    PFN_vkDestroyCommandPool destroy_pool = nullptr;
    PFN_vkAllocateCommandBuffers allocate = nullptr;
    PFN_vkFreeCommandBuffers free = nullptr;
    PFN_vkBeginCommandBuffer begin = nullptr;
    PFN_vkEndCommandBuffer end = nullptr;
    PFN_vkCmdPipelineBarrier barrier = nullptr;
  };

  template<class Barrier>
  static bool NeedsTransferScope(const Device& device, const Barrier& barrier) {
    if (device.candidates.find(barrier.image) == device.candidates.end() ||
        barrier.pNext ||
        barrier.oldLayout != VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ||
        barrier.newLayout != VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL)
      return false;
    const auto& range = barrier.subresourceRange;
    return range.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
        range.baseMipLevel == 0 &&
        (range.levelCount == 1 || range.levelCount == VK_REMAINING_MIP_LEVELS) &&
        range.baseArrayLayer == 0 &&
        (range.layerCount == 1 ||
         range.layerCount == VK_REMAINING_ARRAY_LAYERS) &&
        barrier.srcQueueFamilyIndex == barrier.dstQueueFamilyIndex &&
        (barrier.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED ||
         barrier.srcQueueFamilyIndex == device.family);
  }
  static bool Contains(const std::vector<Use>& uses, const Use& use) {
    return std::any_of(uses.begin(), uses.end(), [&](const Use& u) {
      return u.image == use.image && u.generation == use.generation;
    });
  }
  void Add(VkCommandBuffer command, VkDevice device, const Use& use) {
    auto& c = commands_.try_emplace(command, Command{device, {}}).first->second;
    if (c.device == device && !Contains(c.uses, use)) {
      c.uses.push_back(use);
      has_commands_.store(true, std::memory_order_release);
    }
  }
  static bool Supported(const VkSubmitInfo& info) {
    for (auto* p = static_cast<const VkBaseInStructure*>(info.pNext);
         p; p = p->pNext)
      if (p->sType != VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO) return false;
    return true;
  }
  static bool Supported(const VkSubmitInfo2& info) {
    if (info.pNext || info.flags) return false;
    for (uint32_t i = 0; i < info.commandBufferInfoCount; ++i)
      if (info.pCommandBufferInfos[i].pNext ||
          info.pCommandBufferInfos[i].deviceMask > 1) return false;
    return true;
  }
  template<class F> static void ForCommands(const VkSubmitInfo& i, F f) {
    for (uint32_t k = 0; k < i.commandBufferCount; ++k) f(i.pCommandBuffers[k]);
  }
  template<class F> static void ForCommands(const VkSubmitInfo2& i, F f) {
    for (uint32_t k = 0; k < i.commandBufferInfoCount; ++k)
      f(i.pCommandBufferInfos[k].commandBuffer);
  }
  static void Prepend(const VkSubmitInfo& i, VkCommandBuffer pre,
                      VkSubmitInfo& out, std::vector<VkCommandBuffer>& v) {
    v.push_back(pre);
    v.insert(v.end(), i.pCommandBuffers, i.pCommandBuffers + i.commandBufferCount);
    out.commandBufferCount = static_cast<uint32_t>(v.size());
    out.pCommandBuffers = v.data();
  }
  static void Prepend(const VkSubmitInfo2& i, VkCommandBuffer pre,
                      VkSubmitInfo2& out, std::vector<VkCommandBufferSubmitInfo>& v) {
    VkCommandBufferSubmitInfo cb{};
    cb.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    cb.commandBuffer = pre;
    cb.deviceMask = 1;
    v.push_back(cb);
    v.insert(v.end(), i.pCommandBufferInfos,
             i.pCommandBufferInfos + i.commandBufferInfoCount);
    out.commandBufferInfoCount = static_cast<uint32_t>(v.size());
    out.pCommandBufferInfos = v.data();
  }
  static VkResult Prelude(VkDevice device, Device& d,
                          const std::vector<VkImageMemoryBarrier>& barriers,
                          VkCommandBuffer* out) {
    if (!d.pool) {
      VkCommandPoolCreateInfo i{};
      i.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
      i.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      i.queueFamilyIndex = d.family;
      VkCommandPool pool = VK_NULL_HANDLE;
      const auto r = d.create_pool(device, &i, nullptr, &pool);
      if (r != VK_SUCCESS) return r;
      d.pool = pool;
    }
    VkCommandBufferAllocateInfo a{};
    a.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    a.commandPool = d.pool;
    a.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    a.commandBufferCount = 1;
    VkResult result = d.allocate(device, &a, out);
    if (result != VK_SUCCESS) return result;
    VkCommandBufferBeginInfo b{};
    b.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    b.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = d.begin(*out, &b);
    if (result == VK_SUCCESS) {
      d.barrier(*out, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                0, nullptr, static_cast<uint32_t>(barriers.size()), barriers.data());
      result = d.end(*out);
    }
    if (result != VK_SUCCESS) d.free(device, d.pool, 1, out);
    return result;
  }
  static void Free(VkDevice device, Device& d,
                   const std::vector<VkCommandBuffer>& buffers) {
    if (!buffers.empty()) d.free(device, d.pool,
        static_cast<uint32_t>(buffers.size()), buffers.data());
  }

  std::mutex mutex_;
  std::atomic<bool> enabled_{false};
  std::atomic<bool> has_commands_{false};
  std::atomic<size_t> pending_{0};
  uint64_t generation_ = 0;
  std::unordered_map<VkDevice, Device> devices_;
  std::unordered_map<VkCommandBuffer, Command> commands_;
};

}  // namespace mocktail::graphics::detail
