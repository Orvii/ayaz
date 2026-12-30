#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <mutex>
#include <type_traits>
#include <unordered_map>
#include <vector>
#include <vulkan/vulkan.h>

namespace mocktail::graphics::detail {
// Only the observed fresh native 3D atlases receive an initialization prelude.
// Guest transitions for ordinary images retain their layouts and subresources.
class NativeAtlasLayouts {
public:
  void Enable(VkDevice device, uint32_t family, PFN_vkGetDeviceProcAddr get) {
    Device entry{};
    entry.family = family;
#define LOAD(member, name)                                                     \
  entry.member = reinterpret_cast<PFN_##name>(get(device, #name))
    LOAD(create_pool, vkCreateCommandPool);
    LOAD(destroy_pool, vkDestroyCommandPool);
    LOAD(allocate, vkAllocateCommandBuffers);
    LOAD(free, vkFreeCommandBuffers);
    LOAD(begin, vkBeginCommandBuffer);
    LOAD(end, vkEndCommandBuffer);
    LOAD(barrier, vkCmdPipelineBarrier);
#undef LOAD
    if (!entry.create_pool || !entry.destroy_pool || !entry.allocate ||
        !entry.free || !entry.begin || !entry.end || !entry.barrier)
      return;
    std::lock_guard<std::mutex> lock(mutex_);
    devices_.try_emplace(device, entry);
    enabled_.store(true, std::memory_order_release);
  }
  static bool Candidate(const VkImageCreateInfo &i) {
    return !i.pNext && !i.flags && i.imageType == VK_IMAGE_TYPE_3D &&
           (i.format == VK_FORMAT_R8G8B8A8_UNORM ||
            i.format == VK_FORMAT_R8G8_UNORM) &&
           i.extent.width == 256 && i.extent.height == 256 &&
           i.extent.depth == 64 && i.mipLevels == 1 && i.arrayLayers == 1 &&
           i.samples == VK_SAMPLE_COUNT_1_BIT &&
           i.tiling == VK_IMAGE_TILING_OPTIMAL &&
           i.usage ==
               (VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT) &&
           i.sharingMode == VK_SHARING_MODE_EXCLUSIVE &&
           i.initialLayout == VK_IMAGE_LAYOUT_UNDEFINED;
  }
  void Created(VkDevice device, VkImage image, const VkImageCreateInfo &info) {
    if (!Enabled() || !Candidate(info))
      return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end() || d->second.created == 16)
      return;
    if (d->second.fresh.emplace(image, ++generation_).second) {
      ++d->second.created;
      pending_.fetch_add(1, std::memory_order_release);
    }
  }
  void Destroyed(VkDevice device, VkImage image) {
    if (!Enabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d != devices_.end() && d->second.fresh.erase(image))
      pending_.fetch_sub(1, std::memory_order_release);
  }
  // The hints only reject empty work. All real map access remains locked.
  bool HasCommands() const {
    return has_commands_.load(std::memory_order_acquire);
  }
  bool Enabled() const {
    return enabled_.load(std::memory_order_acquire);
  }
  void Reset(VkCommandBuffer command) {
    if (!HasCommands()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    commands_.erase(command);
    has_commands_.store(!commands_.empty(), std::memory_order_release);
  }
  template <class Barrier>
  void Record(VkDevice device, VkCommandBuffer command, uint32_t count,
              const Barrier *barriers, bool may_repair = true) {
    if (!pending_.load(std::memory_order_acquire) || !barriers || !count)
      return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end())
      return;
    for (uint32_t n = 0; n < count; ++n) {
      const auto &b = barriers[n];
      auto fresh = d->second.fresh.find(b.image);
      if (fresh == d->second.fresh.end())
        continue;
      const auto &r = b.subresourceRange;
      const bool whole =
          r.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT && !r.baseMipLevel &&
          !r.baseArrayLayer &&
          (r.levelCount == 1 || r.levelCount == VK_REMAINING_MIP_LEVELS) &&
          (r.layerCount == 1 || r.layerCount == VK_REMAINING_ARRAY_LAYERS);
      const bool repair =
          may_repair && !b.pNext && whole && Owned(d->second, b) &&
          b.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
          (b.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL ||
           b.newLayout == VK_IMAGE_LAYOUT_GENERAL);
      Add(command, device, {b.image, fresh->second, repair});
    }
  }
  void Execute(VkDevice device, VkCommandBuffer primary, uint32_t count,
               const VkCommandBuffer *secondary) {
    if (!pending_.load(std::memory_order_acquire) || !secondary || !count)
      return;
    std::lock_guard<std::mutex> lock(mutex_);
    for (uint32_t n = 0; n < count; ++n) {
      auto c = commands_.find(secondary[n]);
      if (c == commands_.end() || c->second.device != device ||
          primary == secondary[n])
        continue;
      const auto uses = c->second.uses;
      for (const auto &use : uses)
        Add(primary, device, use);
    }
  }
  const VkImageMemoryBarrier *
  RepairBarrierScopes(VkDevice device, uint32_t count,
                      const VkImageMemoryBarrier *barriers,
                      VkPipelineStageFlags *src, VkPipelineStageFlags *dst,
                      std::vector<VkImageMemoryBarrier> *output) {
    if (!Enabled() || !barriers || !count || !src || !dst || !output)
      return barriers;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end())
      return barriers;
    bool copied = false;
    for (uint32_t n = 0; n < count; ++n) {
      const auto &b = barriers[n];
      if (!Transfer(d->second, b))
        continue;
      *src |= VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
      if (!(*dst & VK_PIPELINE_STAGE_ALL_COMMANDS_BIT))
        *dst |= VK_PIPELINE_STAGE_TRANSFER_BIT;
      if (b.dstAccessMask &
          (VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT))
        continue;
      if (!copied) {
        output->assign(barriers, barriers + count);
        copied = true;
      }
      (*output)[n].dstAccessMask |= VK_ACCESS_TRANSFER_WRITE_BIT;
    }
    return copied ? output->data() : barriers;
  }
  const VkImageMemoryBarrier2 *
  RepairBarrierScopes2(VkDevice device, uint32_t count,
                       const VkImageMemoryBarrier2 *barriers,
                       std::vector<VkImageMemoryBarrier2> *output) {
    if (!Enabled() || !barriers || !count || !output)
      return barriers;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end())
      return barriers;
    bool copied = false;
    for (uint32_t n = 0; n < count; ++n) {
      const auto &b = barriers[n];
      if (!Transfer(d->second, b))
        continue;
      const bool src = b.srcStageMask & VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      const bool dst = b.dstStageMask & (VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT |
                                         VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT |
                                         VK_PIPELINE_STAGE_2_COPY_BIT);
      const bool visible = b.dstAccessMask & (VK_ACCESS_2_TRANSFER_WRITE_BIT |
                                              VK_ACCESS_2_MEMORY_WRITE_BIT);
      if (src && dst && visible)
        continue;
      if (!copied) {
        output->assign(barriers, barriers + count);
        copied = true;
      }
      auto &fixed = (*output)[n];
      fixed.srcStageMask |= VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
      if (!dst)
        fixed.dstStageMask |= VK_PIPELINE_STAGE_2_ALL_TRANSFER_BIT;
      if (!visible)
        fixed.dstAccessMask |= VK_ACCESS_2_TRANSFER_WRITE_BIT;
    }
    return copied ? output->data() : barriers;
  }
  template <class Info, class Host>
  VkResult Forward(VkDevice device, uint32_t count, const Info *infos,
                   Host &&host) {
    if (!pending_.load(std::memory_order_acquire) || !infos || !count)
      return host(infos);
    std::unique_lock<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end() || d->second.fresh.empty()) {
      lock.unlock();
      return host(infos);
    }
    using Command =
        std::conditional_t<std::is_same_v<Info, VkSubmitInfo>, VkCommandBuffer,
                           VkCommandBufferSubmitInfo>;
    std::vector<Use> seen;
    std::vector<VkCommandBuffer> allocated;
    std::vector<Info> rewritten;
    std::vector<std::vector<Command>> command_lists(count);
    for (uint32_t n = 0; n < count; ++n) {
      std::vector<VkImageMemoryBarrier> barriers;
      Visit(infos[n], [&](VkCommandBuffer cb) {
        auto c = commands_.find(cb);
        if (c == commands_.end() || c->second.device != device)
          return;
        for (const auto &use : c->second.uses) {
          auto fresh = d->second.fresh.find(use.image);
          if (fresh == d->second.fresh.end() ||
              fresh->second != use.generation || Contains(seen, use))
            continue;
          seen.push_back(use);
          if (!use.repair || !Supported(infos[n]))
            continue;
          VkImageMemoryBarrier b{};
          b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
          b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
          b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
          b.srcQueueFamilyIndex = b.dstQueueFamilyIndex =
              VK_QUEUE_FAMILY_IGNORED;
          b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
          b.image = use.image;
          b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
          barriers.push_back(b);
        }
      });
      if (barriers.empty())
        continue;
      VkCommandBuffer cb = VK_NULL_HANDLE;
      const auto result = Prelude(device, d->second, barriers, &cb);
      if (result != VK_SUCCESS) {
        Free(device, d->second, allocated);
        return result;
      }
      allocated.push_back(cb);
      if (rewritten.empty())
        rewritten.assign(infos, infos + count);
      Prepend(infos[n], cb, rewritten[n], command_lists[n]);
    }
    lock.unlock();
    const auto result = host(rewritten.empty() ? infos : rewritten.data());
    lock.lock();
    d = devices_.find(device);
    if (d != devices_.end()) {
      if (result == VK_SUCCESS) {
        for (const auto &use : seen) {
          auto fresh = d->second.fresh.find(use.image);
          if (fresh != d->second.fresh.end() && fresh->second == use.generation) {
            d->second.fresh.erase(fresh);
            pending_.fetch_sub(1, std::memory_order_release);
          }
        }
      } else if (result == VK_ERROR_OUT_OF_HOST_MEMORY ||
                 result == VK_ERROR_OUT_OF_DEVICE_MEMORY) {
        Free(device, d->second, allocated);
      } else {
        // Execution uncertain: retain preludes, never retry.
        pending_.fetch_sub(d->second.fresh.size(), std::memory_order_release);
        d->second.fresh.clear();
      }
    }
    return result;
  }
  void DestroyDevice(VkDevice device) {
    if (!Enabled()) return;
    std::lock_guard<std::mutex> lock(mutex_);
    auto d = devices_.find(device);
    if (d == devices_.end())
      return;
    pending_.fetch_sub(d->second.fresh.size(), std::memory_order_release);
    if (d->second.pool)
      d->second.destroy_pool(device, d->second.pool, nullptr);
    devices_.erase(d);
    for (auto c = commands_.begin(); c != commands_.end();) {
      if (c->second.device == device)
        c = commands_.erase(c);
      else
        ++c;
    }
    enabled_.store(!devices_.empty(), std::memory_order_release);
    has_commands_.store(!commands_.empty(), std::memory_order_release);
  }

private:
  struct Use {
    VkImage image;
    uint64_t generation;
    bool repair;
  };
  struct Recording {
    VkDevice device;
    std::vector<Use> uses;
  };
  struct Device {
    uint32_t family = 0;
    unsigned created = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    std::unordered_map<VkImage, uint64_t> fresh;
    PFN_vkCreateCommandPool create_pool = nullptr;
    PFN_vkDestroyCommandPool destroy_pool = nullptr;
    PFN_vkAllocateCommandBuffers allocate = nullptr;
    PFN_vkFreeCommandBuffers free = nullptr;
    PFN_vkBeginCommandBuffer begin = nullptr;
    PFN_vkEndCommandBuffer end = nullptr;
    PFN_vkCmdPipelineBarrier barrier = nullptr;
  };
  template <class B> static bool Owned(const Device &d, const B &b) {
    return b.srcQueueFamilyIndex == b.dstQueueFamilyIndex &&
           (b.srcQueueFamilyIndex == VK_QUEUE_FAMILY_IGNORED ||
            b.srcQueueFamilyIndex == d.family);
  }
  template <class B> static bool Transfer(const Device &d, const B &b) {
    return b.image && !b.pNext &&
           b.oldLayout == VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL &&
           b.newLayout == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL &&
           b.subresourceRange.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
           b.subresourceRange.levelCount && b.subresourceRange.layerCount &&
           Owned(d, b);
  }
  static bool Contains(const std::vector<Use> &uses, const Use &use) {
    return std::any_of(uses.begin(), uses.end(), [&](const Use &v) {
      return v.image == use.image && v.generation == use.generation;
    });
  }
  void Add(VkCommandBuffer cb, VkDevice device, const Use &use) {
    auto &c = commands_.try_emplace(cb, Recording{device, {}}).first->second;
    if (c.device == device && !Contains(c.uses, use)) {
      c.uses.push_back(use);
      has_commands_.store(true, std::memory_order_release);
    }
  }
  static bool Supported(const VkSubmitInfo &i) {
    for (auto *p = static_cast<const VkBaseInStructure *>(i.pNext); p;
         p = p->pNext)
      if (p->sType != VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO)
        return false;
    return true;
  }
  static bool Supported(const VkSubmitInfo2 &i) {
    if (i.pNext || i.flags)
      return false;
    for (uint32_t n = 0; n < i.commandBufferInfoCount; ++n)
      if (i.pCommandBufferInfos[n].pNext ||
          i.pCommandBufferInfos[n].deviceMask > 1)
        return false;
    return true;
  }
  template <class F> static void Visit(const VkSubmitInfo &i, F f) {
    for (uint32_t n = 0; n < i.commandBufferCount; ++n)
      f(i.pCommandBuffers[n]);
  }
  template <class F> static void Visit(const VkSubmitInfo2 &i, F f) {
    for (uint32_t n = 0; n < i.commandBufferInfoCount; ++n)
      f(i.pCommandBufferInfos[n].commandBuffer);
  }
  static void Prepend(const VkSubmitInfo &i, VkCommandBuffer cb,
                      VkSubmitInfo &out, std::vector<VkCommandBuffer> &list) {
    list.push_back(cb);
    list.insert(list.end(), i.pCommandBuffers,
                i.pCommandBuffers + i.commandBufferCount);
    out.commandBufferCount = list.size();
    out.pCommandBuffers = list.data();
  }
  static void Prepend(const VkSubmitInfo2 &i, VkCommandBuffer cb,
                      VkSubmitInfo2 &out,
                      std::vector<VkCommandBufferSubmitInfo> &list) {
    VkCommandBufferSubmitInfo item{};
    item.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
    item.commandBuffer = cb;
    item.deviceMask = 1;
    list.push_back(item);
    list.insert(list.end(), i.pCommandBufferInfos,
                i.pCommandBufferInfos + i.commandBufferInfoCount);
    out.commandBufferInfoCount = list.size();
    out.pCommandBufferInfos = list.data();
  }
  static void Free(VkDevice device, Device &d,
                   const std::vector<VkCommandBuffer> &buffers) {
    if (!buffers.empty())
      d.free(device, d.pool, buffers.size(), buffers.data());
  }
  static VkResult Prelude(VkDevice device, Device &d,
                          const std::vector<VkImageMemoryBarrier> &barriers,
                          VkCommandBuffer *cb) {
    if (!d.pool) {
      VkCommandPoolCreateInfo pool{};
      pool.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
      pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
      pool.queueFamilyIndex = d.family;
      auto r = d.create_pool(device, &pool, nullptr, &d.pool);
      if (r != VK_SUCCESS)
        return r;
    }
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = d.pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    auto result = d.allocate(device, &allocate, cb);
    if (result != VK_SUCCESS)
      return result;
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    result = d.begin(*cb, &begin);
    if (result == VK_SUCCESS) {
      d.barrier(*cb, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr,
                barriers.size(), barriers.data());
      result = d.end(*cb);
    }
    if (result != VK_SUCCESS)
      d.free(device, d.pool, 1, cb);
    return result;
  }
  std::mutex mutex_;
  std::atomic<bool> enabled_{false};
  std::atomic<bool> has_commands_{false};
  std::atomic<std::size_t> pending_{0};
  uint64_t generation_ = 0;
  std::unordered_map<VkDevice, Device> devices_;
  std::unordered_map<VkCommandBuffer, Recording> commands_;
};
} // namespace mocktail::graphics::detail
