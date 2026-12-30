#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "developer-telemetry.h"

#include "vulkan_etc2_policy.h"
#include "vulkan_extent_guard.h"
#include "etc2_checked_sizes.h"
#include "etc2_staging_write_run.h"
#include "etc2_gpu_decode_session.h"
#include "mocktail/graphics/bc_decoder.h"
#include "mocktail/graphics/chrome_trace_writer.h"
#include "mocktail/graphics/etc2_gpu_decoder.h"
#include "mocktail/graphics/texture_override.h"
#include "mocktail/host-profile.h"
#include "texture-workers.h"

#include <algorithm>
#include <array>
#include <limits>

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <map>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <mutex>
#include <set>
#include <shared_mutex>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#if defined(__x86_64__)
#include <immintrin.h>
#endif

namespace mocktail::graphics {

namespace {

bool EmulationDisabledByEnvironment() {
  static const bool disabled = [] {
    const char* value = std::getenv("MOCKTAIL_DISABLE_ETC2_EMULATION");
    return value != nullptr && value[0] != '\0' && std::strcmp(value, "0") != 0;
  }();
  return disabled;
}

bool GpuDecodeDisabledByEnvironment() {
  const char* value = std::getenv("MOCKTAIL_ETC2_GPU_DECODE");
  return value != nullptr && std::strcmp(value, "0") == 0;
}

// Bytes as KiB below 1 MiB, else MiB with one decimal.
std::string FormatBytes(std::uint64_t bytes) {
  char text[32];
  if (bytes < (1U << 20)) {
    std::snprintf(text, sizeof(text), "%llu KiB",
                  static_cast<unsigned long long>(bytes / 1024));
  } else {
    std::snprintf(text, sizeof(text), "%.1f MiB",
                  static_cast<double>(bytes) / (1U << 20));
  }
  return text;
}

VkDeviceSize HostTextureBytes(EtcFormat format, const VkImageCreateInfo& info,
                              std::uint32_t scale, bool transcoded) {
  if (transcoded) {
    return Etc2HostBlockCount(info.extent, info.mipLevels, info.arrayLayers,
                              scale) *
           BcBlockBytes(BcFormatFor(format));
  }
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  if (!Etc2ImageByteCounts(format, info.extent, info.mipLevels,
                           info.arrayLayers, scale, &compressed, &decoded)) {
    return 0;
  }
  return decoded;
}

bool ShouldLog(std::atomic<unsigned>* counter, unsigned limit) {
  // Once saturated, the render and upload threads can share a read-only line.
  return counter->load(std::memory_order_relaxed) < limit &&
         counter->fetch_add(1, std::memory_order_relaxed) < limit;
}

// Initialize on the decode path, after the host has configured affinity.
unsigned ConfiguredDecodeWorkerCount() {
  static const unsigned count = DetectTextureWorkers(std::getenv("AYAZ_TEXTURE_WORKERS"));
  return count;
}

// Images whose encode the budget decided since `since_ns`, by host scale.
struct EncodeStats {
  std::uint64_t by_scale[9] = {};
  // [0] transcoded at 1x, [1] upscaled, by SizeBucket.
  std::uint64_t by_size[2][3] = {};
  // Encoded fast because the budget was dry.
  std::uint64_t fast = 0;
  // Encoded, unbudgeted, because video memory was low with Compress
  // Textures off.
  std::uint64_t low_memory = 0;
  double estimated_ns = 0;
  // The part of estimated_ns that is upscaling.
  double upscale_ns = 0;
  std::uint64_t since_ns = 0;
};

constexpr std::uint64_t kEncodeLogIntervalNs = 5'000'000'000;
constexpr std::uint64_t kVideoFreeRefreshNs = 250'000'000;
// Crosshairs and cursors: cheap enough to keep 4x until the budget is full.
constexpr std::uint32_t kSharpestMaxExtent = 32;

// MiB from MOCKTAIL_ETC2_VIDEO_MEMORY_MB, or 0 when unset or not a number.
std::uint64_t VideoMemoryOverrideMib(const char* value) {
  if (value == nullptr || value[0] < '0' || value[0] > '9') {
    return 0;
  }
  const unsigned long long parsed = std::strtoull(value, nullptr, 10);
  return parsed > (1ULL << 30) ? 0 : parsed;
}

// A line every kEncodeLogIntervalNs while images are created, so a session
// log shows how often the budget fell back to fast encodes on the
// reporter's GPU.
// Index of an image's largest side: at most 64, at most 256, or larger.
std::size_t SizeBucket(const VkExtent3D& extent) {
  const std::uint32_t side = std::max(extent.width, extent.height);
  return side <= 64 ? 0 : side <= 256 ? 1 : 2;
}

// Counts an image's encode by scale and size, or takes it back.
void CountEncode(EncodeStats* stats, std::uint32_t scale,
                 const VkExtent3D& extent, bool add) {
  std::uint64_t& by_scale = stats->by_scale[std::min<std::uint32_t>(scale, 8)];
  std::uint64_t& by_size =
      stats->by_size[scale > 1 ? 1 : 0][SizeBucket(extent)];
  if (add) {
    ++by_scale;
    ++by_size;
  } else {
    by_scale -= by_scale > 0 ? 1 : 0;
    by_size -= by_size > 0 ? 1 : 0;
  }
}

std::string TakeEncodeLog(EncodeStats* stats, std::uint64_t now) {
  if (stats->since_ns == 0) {
    stats->since_ns = now;
  }
  if (now - stats->since_ns < kEncodeLogIntervalNs) {
    return {};
  }
  std::string line = "  [vulkan] BC encodes over ";
  char part[64];
  std::snprintf(part, sizeof(part), "%.1f s:",
                static_cast<double>(now - stats->since_ns) / 1e9);
  line += part;
  static constexpr const char* kSizes[3] = {"<=64px", "<=256px", ">256px"};
  for (std::uint32_t kind = 0; kind < 2; ++kind) {
    std::uint64_t total = 0;
    for (std::uint64_t count : stats->by_size[kind]) {
      total += count;
    }
    std::snprintf(part, sizeof(part), "%s %llu (",
                  kind == 0 ? " transcode" : ", upscale",
                  static_cast<unsigned long long>(total));
    line += part;
    for (std::size_t size = 0; size < 3; ++size) {
      std::snprintf(part, sizeof(part), "%s%s %llu", size == 0 ? "" : ", ",
                    kSizes[size],
                    static_cast<unsigned long long>(stats->by_size[kind][size]));
      line += part;
    }
    if (kind == 1) {
      bool first = true;
      for (std::uint32_t scale = 8; scale >= 2; --scale) {
        if (stats->by_scale[scale] != 0) {
          std::snprintf(part, sizeof(part), "%s%ux %llu",
                        first ? "; " : ", ", scale,
                        static_cast<unsigned long long>(stats->by_scale[scale]));
          line += part;
          first = false;
        }
      }
    }
    line += ")";
  }
  std::snprintf(part, sizeof(part), " fast %llu;",
                static_cast<unsigned long long>(stats->fast));
  line += part;
  if (stats->low_memory != 0) {
    std::snprintf(part, sizeof(part), " low memory %llu;",
                  static_cast<unsigned long long>(stats->low_memory));
    line += part;
  }
  std::snprintf(part, sizeof(part), " est %.1f ms GPU (upscale %.1f ms)\n",
                stats->estimated_ns / 1e6, stats->upscale_ns / 1e6);
  line += part;
  if (auto* counters = telemetry::AdapterCounters();
      counters && counters->active.load(std::memory_order_relaxed)) {
    for (std::uint32_t kind = 0; kind < 2; ++kind) {
      std::uint64_t total = 0;
      for (auto count : stats->by_size[kind]) total += count;
      (kind == 0 ? counters->bc_transcodes : counters->bc_upscales)
          .fetch_add(total, std::memory_order_relaxed);
    }
    counters->bc_fast.fetch_add(stats->fast, std::memory_order_relaxed);
    counters->bc_estimated_ns.fetch_add(
        static_cast<std::uint64_t>(std::max(0.0, stats->estimated_ns)),
        std::memory_order_relaxed);
  }
  *stats = {};
  stats->since_ns = now;
  return line;
}

struct HostDevice {
  VkDevice device = VK_NULL_HANDLE;
  VkPhysicalDevice physical_device = VK_NULL_HANDLE;
  bool emulated = false;
  bool track_gpu_reads = false;
  bool haswell_adaptive_upscale = false;
  VkDeviceSize haswell_upscale_budget = 0;
  VkDeviceSize haswell_keep_free = 0;
  bool bc_textures = false;
  bool decode_wave32 = false;
  // BC only while video memory is low, which `bc_low_memory` tracks.
  bool bc_fallback = false;
  mutable std::atomic<bool> bc_low_memory{false};
  VkPhysicalDeviceMemoryProperties memory{};
  PFN_vkCreateImage create_image = nullptr;
  PFN_vkDestroyImage destroy_image = nullptr;
  PFN_vkCreateImageView create_image_view = nullptr;
  PFN_vkCreateSampler create_sampler = nullptr;
  PFN_vkCreateDescriptorSetLayout create_descriptor_set_layout = nullptr;
  PFN_vkBindBufferMemory bind_buffer_memory = nullptr;
  PFN_vkBindBufferMemory2 bind_buffer_memory2 = nullptr;
  PFN_vkMapMemory map_memory = nullptr;
  PFN_vkMapMemory2 map_memory2 = nullptr;
  PFN_vkUnmapMemory unmap_memory = nullptr;
  PFN_vkUnmapMemory2 unmap_memory2 = nullptr;
  PFN_vkFreeMemory free_memory = nullptr;
  PFN_vkDestroyBuffer destroy_buffer = nullptr;
  PFN_vkCmdCopyBufferToImage copy_buffer_to_image = nullptr;
  PFN_vkCmdCopyBufferToImage2 copy_buffer_to_image2 = nullptr;
  PFN_vkCmdCopyImage copy_image = nullptr;
  PFN_vkCmdCopyImage2 copy_image2 = nullptr;
  PFN_vkCmdBlitImage blit_image = nullptr;
  PFN_vkCmdBlitImage2 blit_image2 = nullptr;
  PFN_vkCmdCopyImageToBuffer copy_image_to_buffer = nullptr;
  PFN_vkCmdCopyImageToBuffer2 copy_image_to_buffer2 = nullptr;
  PFN_vkDestroySampler destroy_sampler = nullptr;
  PFN_vkDestroyImageView destroy_image_view = nullptr;
  PFN_vkUpdateDescriptorSets update_descriptor_sets = nullptr;
  PFN_vkCmdPushDescriptorSetKHR push_descriptor_set = nullptr;
  PFN_vkCreateDescriptorUpdateTemplate create_update_template = nullptr;
  PFN_vkDestroyDescriptorUpdateTemplate destroy_update_template = nullptr;
  PFN_vkUpdateDescriptorSetWithTemplate update_with_template = nullptr;
  PFN_vkCmdPushDescriptorSetWithTemplateKHR push_with_template = nullptr;
  PFN_vkCmdExecuteCommands execute_commands = nullptr;
  PFN_vkCreateBuffer create_buffer = nullptr;
  PFN_vkAllocateMemory allocate_memory = nullptr;
  PFN_vkGetBufferMemoryRequirements get_buffer_memory_requirements = nullptr;
  PFN_vkCmdPipelineBarrier pipeline_barrier = nullptr;
  PFN_vkCmdPipelineBarrier2 pipeline_barrier2 = nullptr;
  PFN_vkCmdWaitEvents wait_events = nullptr;
  PFN_vkCmdWaitEvents2 wait_events2 = nullptr;
  PFN_vkCmdSetEvent2 set_event2 = nullptr;
  PFN_vkGetDeviceProcAddr get_device_proc_addr = nullptr;
  PFN_vkCmdCopyBuffer copy_buffer = nullptr;
  PFN_vkCreateCommandPool create_command_pool = nullptr;
  PFN_vkDestroyCommandPool destroy_command_pool = nullptr;
  PFN_vkAllocateCommandBuffers allocate_command_buffers = nullptr;
  PFN_vkFreeCommandBuffers free_command_buffers = nullptr;
  PFN_vkBeginCommandBuffer begin_command_buffer = nullptr;
  PFN_vkEndCommandBuffer end_command_buffer = nullptr;
  std::unique_ptr<Etc2GpuDecoder> gpu;
  // From the startup probe; zero leaves encodes unbudgeted.
  Etc2GpuSpeed speed;
  // Guarded by State::mutex.
  mutable Etc2EncodeBudget budget{kEncodeBudgetShare, kEncodeBudgetBurstNs};
  mutable EncodeStats stats;
  std::uint32_t decode_family = 0;
  std::future<bool> encoder_build;
  std::future<bool> encoder_check;
  // The self-test's comparison, held until the speed probe is done.
  std::function<bool()> encoder_test;
  std::chrono::steady_clock::time_point encoder_started;
  std::chrono::steady_clock::duration encoder_blocking{};
  std::atomic<bool> encoder_pending{false};
  std::atomic<bool> encoder_busy{false};
};

template <typename Function>
Function DeviceProc(PFN_vkGetDeviceProcAddr get, VkDevice device,
                    const char* name, const char* alias = nullptr) {
  PFN_vkVoidFunction proc = get(device, name);
  if (proc == nullptr && alias != nullptr) {
    proc = get(device, alias);
  }
  return reinterpret_cast<Function>(proc);
}

struct BufferBinding {
  VkDevice device = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
};

struct Mapping {
  VkDevice device = VK_NULL_HANDLE;
  void* data = nullptr;
  VkDeviceSize offset = 0;
  VkDeviceSize size = VK_WHOLE_SIZE;
};

struct ImageRecord {
  VkDevice device = VK_NULL_HANDLE;
  Etc2EmulatedFormat format;
  // Host image dimensions are the application's times this factor.
  std::uint32_t scale = 1;
  // Host levels above the application's, upscaled from its level 0. The
  // application's level k is host level `top + k`, at its own size.
  std::uint32_t top = 0;
  // Recorded commands add this to the application's mip level.
  std::uint32_t mip_offset = 0;
  // Application-side level-0 extent; mip extents derive from it.
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t mip_levels = 0;
  std::uint32_t array_layers = 0;
  std::shared_ptr<const RgbaImage> override_image;
  EmulatedTextureBytes bytes;
  // The host image is BC7/BC4/BC5 and uploads are transcoded on the GPU.
  bool transcoded = false;
  // Created while new images were BC, so a decoded one keeps its blocks for
  // copies into them.
  bool beside_bc = false;
  // Encode budget taken at creation and not yet spent by an upload.
  double prepaid_ns = 0;
  bool fast_encode = false;
  // An override file names this image's size, so its uploads decode on the
  // CPU where they can be hashed and replaced.
  bool may_override = false;
  // The scale before the upscale budget; above `scale` when it stepped down.
  std::uint32_t asked_scale = 1;
  // Compressed blocks of each full-mip upload to a scaled or decoded image,
  // by mip. Copies into a BC image are transcoded from them.
  std::vector<std::shared_ptr<const std::vector<std::uint8_t>>> blocks;
};

// The application's levels of an image, planned unscaled and recorded
// below its top levels.
ImageRecord NativeRecord(const ImageRecord& record) {
  ImageRecord native = record;
  native.scale = 1;
  native.top = 0;
  native.mip_offset = record.top;
  return native;
}

// Top host level `level`: level 0 planned at the factor that level has.
// `top` stays, so its uploads are marked as top levels.
ImageRecord TopRecord(const ImageRecord& record, std::uint32_t level) {
  ImageRecord top = record;
  top.scale = record.scale >> level;
  top.mip_offset = level;
  return top;
}

// Moves a range of the application's levels onto the host levels of an
// image with `top` levels above them; a range from level 0 takes those too.
void HostLevels(std::uint32_t top, std::uint32_t* base, std::uint32_t* count) {
  if (*base != 0) {
    *base += top;
  } else if (*count != VK_REMAINING_MIP_LEVELS) {
    *count += top;
  }
}

template <typename Region>
void ShiftUploadLevels(std::vector<Region>* regions, std::uint32_t offset) {
  for (Region& region : *regions) {
    region.imageSubresource.mipLevel += offset;
  }
}

// The BC format an emulated ETC2/EAC format is kept in.
bool BcHostFormat(VkFormat format, VkFormat* out) {
  switch (format) {
    case VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK:
    case VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK:
    case VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK:
      *out = VK_FORMAT_BC7_UNORM_BLOCK;
      return true;
    case VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK:
    case VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK:
    case VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK:
      *out = VK_FORMAT_BC7_SRGB_BLOCK;
      return true;
    case VK_FORMAT_EAC_R11_UNORM_BLOCK:
      *out = VK_FORMAT_BC4_UNORM_BLOCK;
      return true;
    case VK_FORMAT_EAC_R11_SNORM_BLOCK:
      *out = VK_FORMAT_BC4_SNORM_BLOCK;
      return true;
    case VK_FORMAT_EAC_R11G11_UNORM_BLOCK:
      *out = VK_FORMAT_BC5_UNORM_BLOCK;
      return true;
    case VK_FORMAT_EAC_R11G11_SNORM_BLOCK:
      *out = VK_FORMAT_BC5_SNORM_BLOCK;
      return true;
    default:
      return false;
  }
}

// `now` is read under the lock that produced `totals`, so concurrent changes
// reach the trace in the order they happened.
void TraceTextureBytes(const EmulatedTextureBytes& totals, std::uint64_t now) {
  ChromeTraceWriter* const trace = ActiveProfileTrace();
  if (trace == nullptr) {
    return;
  }
  constexpr double kMegabyte = 1024.0 * 1024.0;
  trace->Counter("emulated texture (MB)", now, totals.decoded / kMegabyte);
  trace->Counter("compressed texture (MB)", now, totals.compressed / kMegabyte);
}

bool IsColorFormat(EtcFormat format) {
  return format == EtcFormat::kEtc2Rgb8 || format == EtcFormat::kEtc2Rgb8A1 ||
         format == EtcFormat::kEtc2Rgba8;
}

// A host-visible transfer buffer that stays mapped for its whole life.
// Uploads take ranges of it front to back, and once every range has been
// released it starts over from the front. Creating a buffer and destroying
// it each cost the driver a kernel call of a tenth of a millisecond or more,
// so a join's thousands of uploads share a few blocks instead.
struct StagingBlock {
  VkDevice device = VK_NULL_HANDLE;
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkDeviceSize capacity = 0;
  std::uint8_t* mapped = nullptr;
  // Bump allocation remains the fast path. Reclaimed intervals below the
  // high-water mark are sorted and coalesced; command-buffer retirement is
  // the only operation that releases ranges.
  struct Range {
    VkDeviceSize offset;
    VkDeviceSize bytes;
  };
  VkDeviceSize head = 0;
  std::size_t live = 0;
  std::uint64_t idle_since_ns = 0;
  std::vector<Range> free_ranges;

  bool Allocate(VkDeviceSize bytes, VkDeviceSize* offset) {
    for (auto it = free_ranges.begin(); it != free_ranges.end(); ++it) {
      if (it->bytes < bytes) continue;
      *offset = it->offset;
      it->offset += bytes;
      it->bytes -= bytes;
      if (it->bytes == 0) free_ranges.erase(it);
      ++live;
      return true;
    }
    if (capacity - head < bytes) return false;
    *offset = head;
    head += bytes;
    ++live;
    return true;
  }

  void Release(VkDeviceSize offset, VkDeviceSize bytes) {
    if (--live == 0) {
      head = 0;
      free_ranges.clear();
      return;
    }
    // Common LIFO releases need neither a new node nor a search.
    if (offset + bytes == head) {
      head = offset;
      if (!free_ranges.empty() &&
          free_ranges.back().offset + free_ranges.back().bytes == head) {
        head = free_ranges.back().offset;
        free_ranges.pop_back();
      }
      return;
    }
    auto next = std::lower_bound(free_ranges.begin(), free_ranges.end(), offset,
        [](const Range& range, VkDeviceSize value) { return range.offset < value; });
    if (next != free_ranges.begin()) {
      auto prior = next - 1;
      if (prior->offset + prior->bytes == offset) {
        prior->bytes += bytes;
        if (next != free_ranges.end() &&
            prior->offset + prior->bytes == next->offset) {
          prior->bytes += next->bytes;
          free_ranges.erase(next);
        }
        return;
      }
    }
    if (next != free_ranges.end() && offset + bytes == next->offset) {
      next->offset = offset;
      next->bytes += bytes;
      return;
    }
    free_ranges.insert(next, {offset, bytes});
  }
  bool device_local = false;
  bool compact_cache = false;
  bool release_when_empty = false;
  Etc2GpuBinding binding;
};

// One recorded copy's range of a staging block.
struct Staging {
  StagingBlock* block = nullptr;
  VkDeviceSize offset = 0;
  VkDeviceSize bytes = 0;
};

// Ranges start on this boundary. It meets the bufferOffset rule of every
// host format and keeps ranges written by different threads off shared cache
// lines.
constexpr VkDeviceSize kStagingAlignment = 256;
// Empty blocks kept for reuse, counted in block sizes; the rest are
// destroyed.
constexpr VkDeviceSize kIdleStagingBlocks = 4;
// Device-local staging for one GPU upload is capped at this many blocks,
// 128 MiB at the default block size.
constexpr VkDeviceSize kMaxGpuStagingBlocks = 8;
// Bound decoded heap scratch on the shared-memory desktop Haswell path.
// A single indivisible upload may exceed this window.
constexpr VkDeviceSize kHaswellCpuDecodeWindowBytes = 16 * 1024 * 1024;
constexpr VkDeviceSize kHaswellCompressedScratchCacheBytes = 4 * 1024 * 1024;
// A growable byte buffer that leaves new bytes uninitialized. The gather
// writes every byte it later reads, and zeroing a multi-megabyte buffer is
// itself frame-visible work.
class RawBuffer {
 public:
  void EnsureSize(std::size_t bytes) {
    if (bytes <= size_) {
      return;
    }
    // new[] on a trivial type default-initializes, so nothing is zeroed.
    data_.reset(new std::uint8_t[bytes]);
    size_ = bytes;
  }
  std::uint8_t* data() { return data_.get(); }
  std::size_t size() const { return size_; }
  void Reset() {
    data_.reset();
    size_ = 0;
  }

 private:
  std::unique_ptr<std::uint8_t[]> data_;
  std::size_t size_ = 0;
};

struct PendingUpload {
  VkDevice device = VK_NULL_HANDLE;
  VkBuffer source = VK_NULL_HANDLE;
  VkDeviceSize source_offset = 0;
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  // Source pitch in bytes from bufferRowLength/bufferImageHeight, and the
  // bytes the region spans from `source_offset` including that padding.
  // `compressed` stays the packed size the decoder consumes.
  VkDeviceSize source_row_stride = 0;
  VkDeviceSize source_layer_stride = 0;
  VkDeviceSize source_span = 0;
  VkDeviceSize target_offset = 0;
  EtcFormat format = EtcFormat::kEtc2Rgb8;
  VkImage image = VK_NULL_HANDLE;
  std::uint32_t mip_level = 0;
  // Application-side region; `decoded` covers width x height texels.
  std::uint32_t width = 0;
  std::uint32_t height = 0;
  std::uint32_t layers = 0;
  std::uint32_t base_array_layer = 0;
  std::uint32_t scale = 1;
  // Texels of the region inside the application mip (block-rounded
  // regions overhang it) and the host region they map to, which takes
  // `target_bytes`.
  std::uint32_t source_width = 0;
  std::uint32_t source_height = 0;
  std::uint32_t target_width = 0;
  std::uint32_t target_height = 0;
  // The region covers the whole application mip.
  bool full_mip = false;
  VkDeviceSize target_bytes = 0;
  std::uint8_t* target = nullptr;
  // Zero means the CPU decodes and scales this upload.
  std::uint32_t scale_row_blocks = 0;
  // Only the blocks are kept, for later copies into an upscaled BC image;
  // the GPU writes the texels.
  bool keep_only = false;
  // Level 0 resampled into a top level; its blocks are kept by the image's
  // own level-0 upload.
  bool top_level = false;
  // Application texel offset of the region inside its mip.
  std::uint32_t region_x = 0;
  std::uint32_t region_y = 0;
  // Part of an upscaled mip: the whole mip is scaled again from its kept
  // blocks with this region patched in, so the filter sees the texels
  // around the region. source_* and target_* then cover the whole mip.
  bool widened = false;
  // Place among the uploads and block copies of its submit, which replay in
  // that order because each may read kept blocks another writes.
  std::uint64_t order = 0;
};

template <typename Region>
struct GpuCopy {
  VkBuffer staging = VK_NULL_HANDLE;
  std::vector<Region> regions;
};

struct GpuUpload {
  VkDevice device = VK_NULL_HANDLE;
  VkBuffer source = VK_NULL_HANDLE;
  VkDeviceSize source_offset = 0;
  VkDeviceSize source_span = 0;
  VkBuffer staging = VK_NULL_HANDLE;
  Etc2GpuBinding binding;
  Etc2GpuJob job;
  // A decode run before every job, whose output the scale job reads, and a
  // BC7 encode of the scale job's output, run after every job.
  bool decode = false;
  Etc2GpuJob decoding;
  bool encode = false;
  Etc2GpuJob encoding;
  // Batch entries in staging for decoding, job and encoding, in that order.
  VkDeviceSize entries = 0;
};

// Whether any of the upload's jobs runs batched, reading its staged entry.
bool UsesBatch(const GpuUpload& gpu) {
  return (gpu.decode && Etc2GpuDecoder::Batchable(gpu.decoding)) ||
         Etc2GpuDecoder::Batchable(gpu.job) ||
         (gpu.encode && Etc2GpuDecoder::Batchable(gpu.encoding));
}

// Decode, scale and optional BC encode of a scale source. The caller sets the
// source buffer, offset and span.
GpuUpload ScaleJob(VkDevice device, EtcFormat format,
                   std::uint32_t blocks_wide, std::uint32_t blocks_high,
                   std::uint32_t target_width, std::uint32_t target_height,
                   bool encode) {
  GpuUpload gpu;
  gpu.device = device;
  gpu.decode = true;
  gpu.decoding.format = format;
  gpu.decoding.blocks_wide = blocks_wide;
  gpu.decoding.blocks_high = blocks_high;
  gpu.decoding.source_row_blocks = blocks_wide;
  gpu.decoding.source_layer_blocks = blocks_wide * blocks_high;
  gpu.job.format = format;
  gpu.job.scale = true;
  gpu.job.scale_width = target_width;
  gpu.job.scale_height = target_height;
  gpu.job.blocks_wide = (target_width + 3) / 4;
  gpu.job.blocks_high = (target_height + 3) / 4;
  if (encode) {
    gpu.encode = true;
    gpu.encoding.format = format;
    gpu.encoding.rgba_source = true;
    gpu.encoding.transcode = true;
    gpu.encoding.blocks_wide = gpu.job.blocks_wide;
    gpu.encoding.blocks_high = gpu.job.blocks_high;
    gpu.encoding.source_row_blocks = gpu.job.blocks_wide;
    gpu.encoding.source_layer_blocks =
        gpu.job.blocks_wide * gpu.job.blocks_high;
  }
  return gpu;
}

struct DecodeCommands {
  VkDevice device = VK_NULL_HANDLE;
  std::uint32_t family = 0;
  VkCommandBuffer buffer = VK_NULL_HANDLE;
};

// A copy between images, replayed on the kept ETC2 blocks at submit, after
// the uploads before it have stored theirs. It writes the source region into
// staging for a GPU encode, updates the destination's kept blocks, or both.
struct BlockCopy {
  VkImage image = VK_NULL_HANDLE;
  std::uint32_t mip = 0;
  std::uint32_t mip_blocks_wide = 0;
  std::uint32_t mip_blocks_high = 0;
  std::uint32_t x = 0;
  std::uint32_t y = 0;
  std::uint32_t wide = 0;
  std::uint32_t high = 0;
  std::size_t block_bytes = 0;
  // Staging for the region's blocks, or null when only the destination's
  // kept blocks change.
  std::uint8_t* target = nullptr;
  // The target is a scale source: a header naming the mip's texels comes
  // before the blocks.
  bool scale_header = false;
  std::uint32_t texels_wide = 0;
  std::uint32_t texels_high = 0;
  // The destination whose kept blocks of `keep_mip`, `keep_blocks_wide` x
  // `keep_blocks_high` blocks, take the region at block `keep_x`, `keep_y`.
  VkImage keep = VK_NULL_HANDLE;
  std::uint32_t keep_mip = 0;
  std::uint32_t keep_x = 0;
  std::uint32_t keep_y = 0;
  std::uint32_t keep_blocks_wide = 0;
  std::uint32_t keep_blocks_high = 0;
  // As PendingUpload::order.
  std::uint64_t order = 0;
};

void KeepIn(BlockCopy* copy, VkImage destination, const ImageRecord& record,
            std::uint32_t mip, VkOffset3D offset) {
  copy->keep = destination;
  copy->keep_mip = mip;
  copy->keep_x = static_cast<std::uint32_t>(std::max(offset.x, 0)) / 4;
  copy->keep_y = static_cast<std::uint32_t>(std::max(offset.y, 0)) / 4;
  copy->keep_blocks_wide =
      (std::max<std::uint32_t>(1, record.width >> mip) + 3) / 4;
  copy->keep_blocks_high =
      (std::max<std::uint32_t>(1, record.height >> mip) + 3) / 4;
}

bool IsSmallMip(const ImageRecord& record, std::uint32_t mip) {
  return std::max<std::uint32_t>(record.width >> mip, record.height >> mip) <=
         kSmallTextureMaxExtent;
}

// New images become BC: always with Compress Textures on, and while video
// memory is low with it off.
bool CompressesTextures(const HostDevice& dev) {
  return dev.bc_textures ||
         (dev.bc_fallback && dev.bc_low_memory.load(std::memory_order_acquire));
}

bool DecodesOnCpu(const HostDevice& dev, const ImageRecord& record) {
  return dev.gpu == nullptr || dev.copy_buffer == nullptr ||
         record.scale != 1 || record.may_override;
}

// Mips whose ETC2 blocks stay on the CPU, so a copy out of them can be
// scaled or encoded again: every mip of an upscaled image, of a colour image
// the CPU decodes and of a decoded one beside BC images, and the small mips
// of the rest.
bool KeepsMipBlocks(const HostDevice& dev, const ImageRecord& record,
                    std::uint32_t mip) {
  if (record.scale > 1) {
    return true;
  }
  if (!record.transcoded && IsColorFormat(record.format.etc_format) &&
      (DecodesOnCpu(dev, record) ||
       (record.beside_bc && dev.gpu->TranscodeExpected()))) {
    return true;
  }
  return IsSmallMip(record, mip);
}

// The kept blocks that follow a copy into layer 0 of `destination`. A copy
// from another layer leaves them unknown, which a null source image records.
BlockCopy KeepCopy(VkImage source, const ImageRecord& source_record,
                   VkImage destination, const ImageRecord& destination_record,
                   const VkImageCopy& region) {
  const std::uint32_t source_mip = region.srcSubresource.mipLevel;
  BlockCopy keep;
  if (region.srcSubresource.baseArrayLayer == 0 &&
      region.srcSubresource.layerCount == 1) {
    keep.image = source;
  }
  keep.mip = source_mip;
  keep.block_bytes = EtcBlockBytes(source_record.format.etc_format);
  keep.mip_blocks_wide =
      (std::max<std::uint32_t>(1, source_record.width >> source_mip) + 3) / 4;
  keep.mip_blocks_high =
      (std::max<std::uint32_t>(1, source_record.height >> source_mip) + 3) / 4;
  keep.x = static_cast<std::uint32_t>(std::max(region.srcOffset.x, 0)) / 4;
  keep.y = static_cast<std::uint32_t>(std::max(region.srcOffset.y, 0)) / 4;
  keep.wide = (region.extent.width + 3) / 4;
  keep.high = (region.extent.height + 3) / 4;
  KeepIn(&keep, destination, destination_record,
         region.dstSubresource.mipLevel, region.dstOffset);
  return keep;
}

// A whole mip's kept blocks with `upload`'s region written in, or null when
// there are none to patch or the region does not fit them.
std::shared_ptr<const std::vector<std::uint8_t>> PatchKeptBlocks(
    const std::vector<std::uint8_t>* kept, const ImageRecord& record,
    const PendingUpload& upload, const std::uint8_t* compressed) {
  const std::uint32_t mip = upload.mip_level;
  const std::size_t block_bytes = EtcBlockBytes(upload.format);
  const std::uint32_t wide =
      (std::max<std::uint32_t>(1, record.width >> mip) + 3) / 4;
  const std::uint32_t high =
      (std::max<std::uint32_t>(1, record.height >> mip) + 3) / 4;
  const std::uint32_t x = upload.region_x / 4;
  const std::uint32_t y = upload.region_y / 4;
  const std::uint32_t region_wide = (upload.width + 3) / 4;
  const std::uint32_t region_high = (upload.height + 3) / 4;
  if (kept == nullptr || upload.layers != 1 ||
      kept->size() != std::size_t{wide} * high * block_bytes ||
      upload.region_x % 4 != 0 || upload.region_y % 4 != 0 ||
      x + region_wide > wide || y + region_high > high) {
    return nullptr;
  }
  auto patched = std::make_shared<std::vector<std::uint8_t>>(*kept);
  const std::size_t row_bytes = std::size_t{region_wide} * block_bytes;
  for (std::uint32_t row = 0; row < region_high; ++row) {
    std::memcpy(patched->data() +
                    (std::size_t{y + row} * wide + x) * block_bytes,
                compressed + row * row_bytes, row_bytes);
  }
  return patched;
}

struct GpuReadCompletion {
  VkDevice device = VK_NULL_HANDLE;
  VkFence fence = VK_NULL_HANDLE;
  bool owned = false;
  std::atomic<bool> complete{false};
  // Each handle is checked against this exact completion object before
  // retiring its recording. An older fence cannot release a newer begin.
  std::vector<VkCommandBuffer> one_time_commands;
};

struct CommandRecord {
  VkDevice device = VK_NULL_HANDLE;
  std::vector<PendingUpload> uploads;
  std::vector<BlockCopy> block_copies;
  // Recording order of the uploads and block copies above.
  std::uint64_t next_order = 0;
  VkResult preparation_error = VK_SUCCESS;

  void AddUploads(const std::vector<PendingUpload>& added) {
    for (const PendingUpload& upload : added) {
      uploads.push_back(upload);
      uploads.back().order = next_order++;
    }
  }

  void AddBlockCopies(const std::vector<BlockCopy>& added) {
    for (const BlockCopy& copy : added) {
      block_copies.push_back(copy);
      block_copies.back().order = next_order++;
    }
  }

  std::vector<GpuUpload> gpu_uploads;
  std::vector<DecodeCommands> decode_commands;
  std::vector<Staging> staging;
  std::vector<VkCommandBuffer> secondaries;
  // Where each of `secondaries` replays among this record's orders; its
  // uploads and block copies take that many orders from next_order.
  std::vector<std::uint64_t> secondary_orders;
  std::shared_ptr<GpuReadCompletion> gpu_read;
};

std::atomic<unsigned> g_image_logs{0};
std::atomic<unsigned> g_transcoded_image_logs{0};
std::atomic<unsigned> g_decode_logs{0};
std::atomic<unsigned> g_sampler_logs{0};
std::atomic<unsigned> g_scaled_copy_logs{0};
// Messages are literals, keyed by address.
struct FailureCounts {
  std::mutex mutex;
  std::unordered_map<const char*, std::uint64_t> counts;
};

FailureCounts& Failures() {
  static FailureCounts* failures = new FailureCounts;
  return *failures;
}

// Counts a failure; true for the first eight of each message, so a frequent
// one cannot hide a rarer one.
bool CountFailure(const char* message) {
  FailureCounts& failures = Failures();
  std::lock_guard<std::mutex> lock(failures.mutex);
  return ++failures.counts[message] <= 8;
}

void LogFailure(const char* message) {
  if (CountFailure(message)) {
    std::fprintf(stderr, "  [vulkan] ETC2 emulation: %s\n", message);
  }
}

bool CreateStagingBlock(const HostDevice& dev, VkDeviceSize size,
                        StagingBlock* block, bool device_local = false) {
  if (dev.create_buffer == nullptr || dev.allocate_memory == nullptr ||
      dev.get_buffer_memory_requirements == nullptr ||
      dev.bind_buffer_memory == nullptr || dev.map_memory == nullptr ||
      dev.destroy_buffer == nullptr || dev.free_memory == nullptr ||
      size == 0 || (device_local && dev.gpu == nullptr)) {
    return false;
  }
  VkBufferCreateInfo buffer_info{};
  buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_info.size = size;
  buffer_info.usage =
      device_local ? VK_BUFFER_USAGE_TRANSFER_SRC_BIT |
                         VK_BUFFER_USAGE_TRANSFER_DST_BIT |
                         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT
                   : VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
  buffer_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  VkBuffer buffer = VK_NULL_HANDLE;
  if (dev.create_buffer(dev.device, &buffer_info, nullptr, &buffer) !=
      VK_SUCCESS) {
    return false;
  }
  VkMemoryRequirements requirements{};
  dev.get_buffer_memory_requirements(dev.device, buffer, &requirements);
  const VkMemoryPropertyFlags required =
      device_local ? VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT
                   : VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                         VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  // Device-local staging falls back to any type the buffer allows, such as
  // host memory the GPU reads over PCIe, once video memory runs out.
  std::vector<std::uint32_t> types;
  for (const VkMemoryPropertyFlags wanted :
       {required, device_local ? VkMemoryPropertyFlags{0} : required}) {
    for (std::uint32_t index = 0; index < dev.memory.memoryTypeCount;
         ++index) {
      if ((requirements.memoryTypeBits & (1U << index)) != 0 &&
          (dev.memory.memoryTypes[index].propertyFlags & wanted) == wanted &&
          std::find(types.begin(), types.end(), index) == types.end()) {
        types.push_back(index);
      }
    }
  }
  VkDeviceMemory memory = VK_NULL_HANDLE;
  VkMemoryAllocateInfo allocate_info{};
  allocate_info.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocate_info.allocationSize = requirements.size;
  void* data = nullptr;
  for (const std::uint32_t type : types) {
    allocate_info.memoryTypeIndex = type;
    if (dev.allocate_memory(dev.device, &allocate_info, nullptr, &memory) ==
        VK_SUCCESS) {
      break;
    }
    memory = VK_NULL_HANDLE;
  }
  if (memory == VK_NULL_HANDLE) {
    dev.destroy_buffer(dev.device, buffer, nullptr);
    return false;
  }
  if (dev.bind_buffer_memory(dev.device, buffer, memory, 0) != VK_SUCCESS ||
      (device_local
           ? !dev.gpu->CreateBinding(buffer, buffer, &block->binding)
           : dev.map_memory(dev.device, memory, 0, VK_WHOLE_SIZE, 0, &data) !=
                 VK_SUCCESS)) {
    dev.destroy_buffer(dev.device, buffer, nullptr);
    dev.free_memory(dev.device, memory, nullptr);
    return false;
  }
  block->device_local = device_local;
  block->device = dev.device;
  block->buffer = buffer;
  block->memory = memory;
  block->capacity = size;
  block->mapped = static_cast<std::uint8_t*>(data);
  return true;
}

#if defined(__x86_64__)
__attribute__((target("sse4.1")))
void CopyHostVisibleMemorySse41(std::uint8_t* dst, const std::uint8_t* src,
                                  std::size_t bytes) {
  if ((reinterpret_cast<std::uintptr_t>(src) & 15) != 0 || bytes < 16) {
    std::memcpy(dst, src, bytes);
    return;
  }
  std::size_t i = 0;
  for (; i + 64 <= bytes; i += 64) {
    __m128i c0 = _mm_stream_load_si128(
        reinterpret_cast<__m128i*>(const_cast<std::uint8_t*>(src + i)));
    __m128i c1 = _mm_stream_load_si128(
        reinterpret_cast<__m128i*>(const_cast<std::uint8_t*>(src + i + 16)));
    __m128i c2 = _mm_stream_load_si128(
        reinterpret_cast<__m128i*>(const_cast<std::uint8_t*>(src + i + 32)));
    __m128i c3 = _mm_stream_load_si128(
        reinterpret_cast<__m128i*>(const_cast<std::uint8_t*>(src + i + 48)));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), c0);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 16), c1);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 32), c2);
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i + 48), c3);
  }
  for (; i + 16 <= bytes; i += 16) {
    __m128i c = _mm_stream_load_si128(
        reinterpret_cast<__m128i*>(const_cast<std::uint8_t*>(src + i)));
    _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), c);
  }
  if (i < bytes) {
    std::memcpy(dst + i, src + i, bytes - i);
  }
}
#endif

inline void CopyHostVisibleMemory(std::uint8_t* dst, const std::uint8_t* src,
                                  std::size_t bytes) {
#if defined(__x86_64__)
  static const bool stream_load = [] {
    const char* baseline = std::getenv("AYAZ_ETC2_BASELINE_COPY");
    return (!baseline || std::strcmp(baseline, "1") != 0) &&
           __builtin_cpu_supports("sse4.1");
  }();
  if (stream_load && bytes >= 16 &&
      (reinterpret_cast<std::uintptr_t>(src) & 15) == 0) {
    CopyHostVisibleMemorySse41(dst, src, bytes);
    return;
  }
#endif
  std::memcpy(dst, src, bytes);
}

// Packs each upload's compressed bytes into `destination`, dropping the row
// and layer padding the application may have asked for. Sources are parallel
// to `uploads`.
void GatherCompressed(const std::vector<PendingUpload>& uploads,
                      const std::vector<const std::uint8_t*>& sources,
                      std::uint8_t* destination) {
  VkDeviceSize offset = 0;
  for (std::size_t index = 0; index < uploads.size(); ++index) {
    const PendingUpload& upload = uploads[index];
    const std::uint8_t* source = sources[index];
    std::uint8_t* target = destination + offset;
    const VkDeviceSize compressed_layer = upload.compressed / upload.layers;
    if (upload.source_span == upload.compressed) {
      CopyHostVisibleMemory(target, source, upload.compressed);
    } else {
      const VkDeviceSize block_rows =
          (static_cast<VkDeviceSize>(upload.height) + 3) / 4;
      const VkDeviceSize packed_row = compressed_layer / block_rows;
      for (std::uint32_t layer = 0; layer < upload.layers; ++layer) {
        for (VkDeviceSize row = 0; row < block_rows; ++row) {
          CopyHostVisibleMemory(
              target + layer * compressed_layer + row * packed_row,
              source + layer * upload.source_layer_stride +
                  row * upload.source_row_stride,
              packed_row);
        }
      }
    }
    offset += upload.compressed;
  }
}

// Preserve the explicit host-write to transfer-read dependency for staging.
// Synchronous CPU preparation completes before the queue submission.
void RecordHostWriteBarrier(const HostDevice& dev,
                            VkCommandBuffer command_buffer) {
  if (dev.pipeline_barrier == nullptr) {
    return;
  }
  VkMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
  barrier.srcAccessMask = VK_ACCESS_HOST_WRITE_BIT;
  barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
  dev.pipeline_barrier(command_buffer, VK_PIPELINE_STAGE_HOST_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &barrier, 0,
                       nullptr, 0, nullptr);
}

// Freeing mapped memory unmaps it implicitly.
void DestroyStagingBlock(const HostDevice& dev, const StagingBlock& block) {
  if (block.binding.pool != VK_NULL_HANDLE && dev.gpu != nullptr) {
    dev.gpu->DestroyBinding(block.binding);
  }
  if (dev.destroy_buffer != nullptr) {
    dev.destroy_buffer(dev.device, block.buffer, nullptr);
  }
  if (dev.free_memory != nullptr) {
    dev.free_memory(dev.device, block.memory, nullptr);
  }
}

// Grows with the adaptive upscaler and shrinks with a box filter.
void ScaleRgba(const std::uint8_t* source, std::uint32_t source_width,
               std::uint32_t source_height, std::size_t stride,
               std::uint32_t width, std::uint32_t height,
               std::uint8_t* destination) {
  if (width >= source_width && height >= source_height &&
      (width > source_width || height > source_height)) {
    UpscaleRgba(source, source_width, source_height, stride, width, height,
                destination);
  } else {
    ResampleRgba(source, source_width, source_height, stride, width, height,
                 destination);
  }
}

// Maps one axis of an application region at `mip` onto the host image of a
// scaled record. A region reaching the application mip's edge reaches the
// host mip's edge; block-rounded overhang is dropped rather than scaled.
// `texels` receives the application texels inside the mip.
bool ScaledAxis(std::uint32_t base, std::uint32_t scale, std::uint32_t mip,
                std::int32_t offset, std::uint32_t extent,
                std::uint32_t* texels, std::uint32_t* host_start,
                std::uint32_t* host_end) {
  if (base == 0 || scale == 0 || mip >= 32 || extent == 0 ||
      VkDeviceSize{base} * scale > std::numeric_limits<std::uint32_t>::max()) {
    return false;
  }
  const std::uint32_t app_mip = std::max<std::uint32_t>(1, base >> mip);
  const std::uint32_t host_mip =
      std::max<std::uint32_t>(1, (base * scale) >> mip);
  if (offset < 0 || static_cast<std::uint32_t>(offset) >= app_mip) {
    return false;
  }
  const std::uint32_t app_end = static_cast<std::uint32_t>(
      std::min<VkDeviceSize>(app_mip,
                            VkDeviceSize{static_cast<std::uint32_t>(offset)} +
                                extent));
  const std::uint32_t start = static_cast<std::uint32_t>(offset) * scale;
  const std::uint32_t end =
      app_end == app_mip ? host_mip : std::min(host_mip, app_end * scale);
  if (end <= start) {
    return false;
  }
  *texels = app_end - static_cast<std::uint32_t>(offset);
  *host_start = start;
  *host_end = end;
  return true;
}

// Host-side bounds of an application region on one image; unscaled images
// keep the region as given.
bool HostRegion(const ImageRecord* record, std::uint32_t mip,
                VkOffset3D offset, VkExtent3D extent, VkOffset3D* start,
                VkOffset3D* end) {
  if (record == nullptr || record->scale <= 1) {
    *start = offset;
    *end = {offset.x + static_cast<std::int32_t>(extent.width),
            offset.y + static_cast<std::int32_t>(extent.height),
            offset.z + static_cast<std::int32_t>(extent.depth)};
    return true;
  }
  std::uint32_t texels = 0;
  std::uint32_t x0 = 0;
  std::uint32_t x1 = 0;
  std::uint32_t y0 = 0;
  std::uint32_t y1 = 0;
  if (!ScaledAxis(record->width, record->scale, mip, offset.x, extent.width,
                  &texels, &x0, &x1) ||
      !ScaledAxis(record->height, record->scale, mip, offset.y,
                  extent.height, &texels, &y0, &y1)) {
    return false;
  }
  *start = {static_cast<std::int32_t>(x0), static_cast<std::int32_t>(y0), 0};
  *end = {static_cast<std::int32_t>(x1), static_cast<std::int32_t>(y1), 1};
  return true;
}

// Splits regions of a transcoded upload so each one stages within `cap`
// bytes: first into single layers, then into bands of block rows.
template <typename Region>
bool SplitForStaging(const ImageRecord& record, std::uint32_t count,
                     const Region* regions, VkDeviceSize cap,
                     std::vector<Region>* out) {
  const auto align = [](VkDeviceSize bytes) {
    return (bytes + kStagingAlignment - 1) / kStagingAlignment *
           kStagingAlignment;
  };
  const EtcFormat format = record.format.etc_format;
  const VkDeviceSize block_bytes = EtcBlockBytes(format);
  for (std::uint32_t index = 0; index < count; ++index) {
    const Region& region = regions[index];
    const std::uint32_t width = region.imageExtent.width;
    const std::uint32_t height = region.imageExtent.height;
    VkDeviceSize row_stride = 0, layer_stride = 0, span = 0;
    if (!detail::CompressedSourceLayout(
            width, height, region.imageSubresource.layerCount,
            region.bufferRowLength, region.bufferImageHeight, block_bytes,
            &row_stride, &layer_stride, &span) ||
        span > std::numeric_limits<VkDeviceSize>::max() - region.bufferOffset) {
      return false;
    }
    const std::uint32_t blocks_high =
        static_cast<std::uint32_t>((VkDeviceSize{height} + 3) / 4);
    const auto need = [&](std::uint32_t rows, std::uint32_t layers) {
      Etc2GpuJob job;
      job.format = format;
      job.blocks_wide = (width + 3) / 4;
      job.blocks_high = rows;
      job.layers = layers;
      job.transcode = true;
      return align((layers - 1) * layer_stride + (rows - 1) * row_stride +
                   job.blocks_wide * block_bytes) +
             align(Etc2GpuOutputBytes(job));
    };
    const std::uint32_t layers = region.imageSubresource.layerCount;
    if (width == 0 || height == 0 || layers == 0 ||
        need(blocks_high, layers) <= cap) {
      out->push_back(region);
      continue;
    }
    if (need(1, 1) > cap) {
      return false;
    }
    std::uint32_t band = 1;
    for (std::uint32_t high = blocks_high; band < high;) {
      const std::uint32_t middle = band + (high - band + 1) / 2;
      if (need(middle, 1) <= cap) {
        band = middle;
      } else {
        high = middle - 1;
      }
    }
    for (std::uint32_t layer = 0; layer < layers; ++layer) {
      for (std::uint32_t row = 0; row < blocks_high; row += band) {
        Region piece = region;
        piece.bufferOffset += layer * layer_stride + row * row_stride;
        piece.bufferImageHeight = 0;
        piece.imageSubresource.baseArrayLayer += layer;
        piece.imageSubresource.layerCount = 1;
        piece.imageOffset.y += static_cast<std::int32_t>(row * 4);
        piece.imageExtent.height = std::min(band * 4, height - row * 4);
        out->push_back(piece);
      }
    }
  }
  return true;
}

// Validate the application's subresources before shifting host mip indices
// or computing the dimensions of kept ETC2 blocks.
bool ValidCopySubresource(const ImageRecord& record,
                          const VkImageSubresourceLayers& sub) {
  return sub.mipLevel < 32 &&
         (record.mip_levels == 0 || sub.mipLevel < record.mip_levels) &&
         sub.aspectMask == VK_IMAGE_ASPECT_COLOR_BIT &&
         sub.layerCount != 0 &&
         (record.array_layers == 0 ||
          (sub.baseArrayLayer < record.array_layers &&
           (sub.layerCount == VK_REMAINING_ARRAY_LAYERS ||
            sub.layerCount <= record.array_layers - sub.baseArrayLayer)));
}

// Readbacks access the native host mip, not its rounded ETC2 block grid.
template <typename Region>
bool ValidReadbackRegion(const ImageRecord& record, const Region& region) {
  if (!ValidCopySubresource(record, region.imageSubresource) ||
      (region.imageSubresource.layerCount == VK_REMAINING_ARRAY_LAYERS &&
       record.array_layers == 0) ||
      region.imageOffset.z != 0 || region.imageExtent.depth != 1) {
    return false;
  }
  const auto axis = [mip = region.imageSubresource.mipLevel](
                        std::uint32_t base, std::int32_t offset,
                        std::uint32_t extent) {
    return base != 0 && offset >= 0 && extent != 0 &&
           VkDeviceSize{static_cast<std::uint32_t>(offset)} + extent <=
               std::max<std::uint32_t>(1, base >> mip);
  };
  return axis(record.width, region.imageOffset.x, region.imageExtent.width) &&
         axis(record.height, region.imageOffset.y, region.imageExtent.height);
}

// The driver sees uncompressed texels, not the application's block grid.
template <typename Region>
bool ValidUploadRegion(const ImageRecord& record, const Region& region) {
  const auto& sub = region.imageSubresource;
  const auto mip = sub.mipLevel;
  if (mip >= 32 || (record.mip_levels != 0 && mip >= record.mip_levels) ||
      sub.layerCount == 0 ||
      (record.array_layers != 0 &&
       (sub.baseArrayLayer >= record.array_layers ||
        sub.layerCount > record.array_layers - sub.baseArrayLayer)) ||
      region.imageOffset.z != 0 || region.imageExtent.depth != 1) {
    return false;
  }
  const auto axis = [](std::uint32_t base, std::uint32_t mip,
                       std::int32_t offset, std::uint32_t extent) {
    if (base == 0 || offset < 0 || extent == 0) return false;
    const VkDeviceSize edge = std::max<std::uint32_t>(1, base >> mip);
    const auto start = static_cast<VkDeviceSize>(offset);
    if (start >= edge) return false;
    // Accept block-rounded edge extents, as the existing upscaler does.
    const VkDeviceSize remaining = edge - start;
    return extent <= ((remaining + 3) / 4) * 4;
  };
  return axis(record.width, mip, region.imageOffset.x, region.imageExtent.width) &&
         axis(record.height, mip, region.imageOffset.y, region.imageExtent.height);
}

template <typename Region>
bool PlanRegions(const ImageRecord& record, VkDevice device, VkBuffer source,
                 VkImage destination, std::uint32_t count,
                 const Region* regions, std::vector<Region>* rewritten,
                 std::vector<PendingUpload>* uploads, VkDeviceSize* total) {
  *total = 0;
  if (regions == nullptr || count == 0) {
    return false;
  }
  const std::uint32_t scale = record.scale;
  for (std::uint32_t index = 0; index < count; ++index) {
    const Region& region = regions[index];
    PendingUpload upload;
    if (!ValidUploadRegion(record, region) ||
        !Etc2UploadByteCounts(record.format.etc_format, region.imageExtent,
                              region.imageSubresource.layerCount,
                              &upload.compressed, &upload.decoded)) {
      return false;
    }
    if (scale > 1 && region.imageSubresource.layerCount != 1) {
      return false;
    }
    upload.device = device;
    upload.source = source;
    upload.source_offset = region.bufferOffset;
    upload.target_offset = *total;
    upload.format = record.format.etc_format;
    upload.image = destination;
    upload.mip_level = region.imageSubresource.mipLevel;
    upload.width = region.imageExtent.width;
    upload.height = region.imageExtent.height;
    upload.layers = region.imageSubresource.layerCount;
    upload.base_array_layer = region.imageSubresource.baseArrayLayer;
    upload.scale = scale;
    upload.source_width = upload.width;
    upload.source_height = upload.height;
    upload.target_width = upload.width;
    upload.target_height = upload.height;
    upload.target_bytes = upload.decoded;
    upload.region_x = static_cast<std::uint32_t>(region.imageOffset.x);
    upload.region_y = static_cast<std::uint32_t>(region.imageOffset.y);
    if (!detail::CompressedSourceLayout(
            upload.width, upload.height, upload.layers, region.bufferRowLength,
            region.bufferImageHeight, EtcBlockBytes(upload.format),
            &upload.source_row_stride, &upload.source_layer_stride,
            &upload.source_span)) {
      return false;
    }
    Region copy = region;
    copy.bufferOffset = *total;
    copy.bufferRowLength = 0;
    copy.bufferImageHeight = 0;
    // An upscaled image's own levels are uncompressed on the host, so a
    // block-rounded region stops at the mip's edge as a scaled one does.
    if (scale > 1 || record.mip_offset != 0 || !record.transcoded) {
      const std::uint32_t mip = region.imageSubresource.mipLevel;
      const auto axis = [&](std::uint32_t base, std::int32_t offset,
                            std::uint32_t extent, std::uint32_t* source,
                            std::uint32_t* target, std::int32_t* host_offset,
                            std::uint32_t* host_extent) {
        std::uint32_t start = 0;
        std::uint32_t end = 0;
        if (!ScaledAxis(base, scale, mip, offset, extent, source, &start,
                        &end)) {
          return false;
        }
        *target = end - start;
        *host_offset = static_cast<std::int32_t>(start);
        *host_extent = end - start;
        return true;
      };
      if (!axis(record.width, region.imageOffset.x, region.imageExtent.width,
                &upload.source_width, &upload.target_width,
                &copy.imageOffset.x, &copy.imageExtent.width) ||
          !axis(record.height, region.imageOffset.y,
                region.imageExtent.height, &upload.source_height,
                &upload.target_height, &copy.imageOffset.y,
                &copy.imageExtent.height)) {
        return false;
      }
      if (!detail::MulSize(upload.target_width, upload.target_height,
                           &upload.target_bytes) ||
          !detail::MulSize(upload.target_bytes,
                           EtcDecodedTexelBytes(upload.format),
                           &upload.target_bytes) ||
          !detail::MulSize(upload.target_bytes, upload.layers,
                           &upload.target_bytes)) return false;
      upload.full_mip =
          upload.layers == 1 && region.imageOffset.x == 0 && region.imageOffset.y == 0 &&
          upload.source_width == std::max<std::uint32_t>(1, record.width >> mip) &&
          upload.source_height == std::max<std::uint32_t>(1, record.height >> mip);
    } else {
      const std::uint32_t mip = region.imageSubresource.mipLevel;
      upload.full_mip =
          region.imageSubresource.layerCount == 1 &&
          region.imageOffset.x == 0 && region.imageOffset.y == 0 &&
          upload.width == std::max<std::uint32_t>(1, record.width >> mip) &&
          upload.height == std::max<std::uint32_t>(1, record.height >> mip);
    }
    upload.top_level = record.mip_offset < record.top;
    rewritten->push_back(copy);
    uploads->push_back(upload);
    if (!detail::AddSize(*total, upload.target_bytes, total)) return false;
  }
  return true;
}

}  // namespace

// Bumped whenever any emulation's device list changes, or a new emulation is
// built at an address a destroyed one used, so per-thread lookups stay valid.
std::atomic<std::uint64_t> g_devices_generation{1};
// Bumped with every change to an emulation's clamped samplers or top views,
// and by a new emulation, so per-thread sampler caches stay valid.
std::atomic<std::uint64_t> g_lod_generation{1};

struct VulkanEtc2Emulation::State {
  State(VkDeviceSize block_bytes, std::uint64_t idle_ns, bool background)
      : staging_block_bytes(block_bytes),
        staging_idle_ns(idle_ns),
        background_staging(background) {
    g_devices_generation.fetch_add(1, std::memory_order_acq_rel);
    g_lod_generation.fetch_add(1, std::memory_order_acq_rel);
  }

  // Protect guest mappings through synchronous gathering, decoding and
  // emission. Acquire before the state mutex.
  std::mutex mapping_mutex;
  std::mutex mutex;
  std::mutex devices_mutex;
  std::unordered_map<VkPhysicalDevice, bool> physical_devices;
  Etc2GpuDecodeSession gpu_decode_session;
  std::vector<std::unique_ptr<HostDevice>> devices;
  // A ready decoder whose VkDevice the adapter kept for the next rejoin.
  // Guarded by devices_mutex.
  struct ParkedGpuDecoder {
    VkDevice device = VK_NULL_HANDLE;
    std::unique_ptr<Etc2GpuDecoder> gpu;
    Etc2GpuSpeed speed;
    std::uint32_t decode_family = 0;
    bool decode_wave32 = false;
  };
  ParkedGpuDecoder parked_gpu;
  std::unordered_map<VkImage, ImageRecord> images;
  // Sum over `images`; guarded by `mutex`.
  EmulatedTextureBytes texture_bytes;
  // GPU bytes of upscaled images, and the most a small texture's upscale may
  // add to them: an eighth of video memory, 0 when unknown. Roblox sizes its
  // texture budget for the textures it sent, not for upscaled ones.
  VkDeviceSize upscaled_bytes = 0;
  VkDeviceSize upscale_budget = 0;
  // Live free video memory from VK_EXT_memory_budget, refreshed at most
  // every kVideoFreeRefreshNs. Upscales reserved since then are subtracted,
  // as the driver has not seen them yet, and KeepFree() stays free for
  // Roblox.
  VulkanEtc2Emulation::MemoryBudgetQuery budget_query;
  VkDevice budget_device = VK_NULL_HANDLE;
  std::uint32_t video_heap = VK_MAX_MEMORY_HEAPS;
  VkDeviceSize video_memory = 0;
  bool video_memory_overridden = false;
  bool video_free_known = false;
  VkDeviceSize video_free = 0;
  VkDeviceSize reserved_since_free = 0;
  std::uint64_t video_free_ns = 0;
  bool video_free_query_active = false;
  unsigned stepped_down_logged = 0;
  // Top level counts of upscaled images, read by every barrier the
  // application records, so it has a lock of its own. `top_images` lets a
  // session without upscaled images skip the lock.
  std::shared_mutex top_mutex;
  struct TopImageKey {
    VkDevice device;
    VkImage image;
    bool operator==(const TopImageKey& other) const {
      return device == other.device && image == other.image;
    }
  };
  struct TopImageHash {
    std::size_t operator()(const TopImageKey& key) const {
      return std::hash<VkImage>{}(key.image) ^
             (std::hash<VkDevice>{}(key.device) << 1);
    }
  };
  struct TopImageInfo {
    std::uint32_t top;
    std::uint32_t mip_levels;
    std::uint32_t array_layers;
  };
  std::unordered_map<TopImageKey, TopImageInfo, TopImageHash> top_levels;
  std::atomic<std::size_t> top_images{0};
  // Counts of `top_levels` keys per hash slot, read without the lock: a
  // barrier on an image whose slot is 0 has no top levels. 128 KiB; with 4k
  // upscaled images about 6% of other images still take the lock.
  static constexpr std::size_t kTopFilterSlots = std::size_t{1} << 16;
  std::unique_ptr<std::atomic<std::uint16_t>[]> top_filter{
      new std::atomic<std::uint16_t>[kTopFilterSlots]()};

  static std::size_t TopSlot(VkImage image) {
    std::uint64_t key = reinterpret_cast<std::uintptr_t>(image);
    key ^= key >> 29;
    return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 48);
  }

  void AddTopLevels(VkDevice device, VkImage image, std::uint32_t top,
                    std::uint32_t mip_levels, std::uint32_t array_layers) {
    std::unique_lock<std::shared_mutex> lock(top_mutex);
    if (top_levels.insert_or_assign(
            TopImageKey{device, image},
            TopImageInfo{top, mip_levels, array_layers}).second) {
      top_filter[TopSlot(image)].fetch_add(1, std::memory_order_release);
    }
    top_images.store(top_levels.size(), std::memory_order_release);
  }

  void LogRemappedBarriers() {
    const std::uint64_t now = TraceClockNanos();
    std::uint64_t since = barrier_log_ns.load(std::memory_order_relaxed);
    if (since == 0) {
      barrier_log_ns.compare_exchange_strong(since, now,
                                             std::memory_order_relaxed);
      return;
    }
    if (now - since < kEncodeLogIntervalNs ||
        !barrier_log_ns.compare_exchange_strong(since, now,
                                                std::memory_order_relaxed)) {
      return;
    }
    const auto remaps = remapped_barriers.exchange(0, std::memory_order_relaxed);
    if (auto* counters = telemetry::AdapterCounters();
        counters && counters->active.load(std::memory_order_relaxed))
      counters->barrier_remaps.fetch_add(remaps, std::memory_order_relaxed);
    std::fprintf(stderr,
                 "  [vulkan] %llu barriers on upscaled images remapped over "
                 "%.1f s\n",
                 static_cast<unsigned long long>(remaps),
                 static_cast<double>(now - since) / 1e9);
  }

  // Callers hold `lod_mutex` exclusively.
  void UpdatePairsPossible() {
    g_lod_generation.fetch_add(1, std::memory_order_acq_rel);
    clamped_count.store(clamped_samplers.size(), std::memory_order_release);
    pairs_possible.store(!clamped_samplers.empty() && !top_views.empty(),
                         std::memory_order_release);
  }

  // Under an exclusive `lod_mutex`, before UpdatePairsPossible.
  void AddClampedSampler(VkSampler sampler) {
    clamped_filter[ClampedSlot(sampler)].fetch_add(1,
                                                   std::memory_order_release);
  }
  void RemoveClampedSampler(VkSampler sampler) {
    clamped_filter[ClampedSlot(sampler)].fetch_sub(1,
                                                   std::memory_order_release);
  }

  // `sampler`, or its copy shifted by the top levels `view` includes.
  // Every combined image sampler write asks, so plain samplers stop at the
  // filter and repeated pairs at a per-thread cache.
  VkSampler ShiftedSampler(VkSampler sampler, VkImageView view) {
    if (clamped_filter[ClampedSlot(sampler)].load(std::memory_order_acquire) ==
        0) {
      return sampler;
    }
    struct Pair {
      const State* state = nullptr;
      std::uint64_t generation = 0;
      VkSampler sampler = VK_NULL_HANDLE;
      VkImageView view = VK_NULL_HANDLE;
      VkSampler result = VK_NULL_HANDLE;
    };
    thread_local Pair cache[16];
    const std::uint64_t generation =
        g_lod_generation.load(std::memory_order_acquire);
    Pair& slot = cache[(reinterpret_cast<std::uintptr_t>(view) >> 4 ^
                        reinterpret_cast<std::uintptr_t>(sampler) >> 4) &
                       15];
    if (slot.state == this && slot.generation == generation &&
        slot.sampler == sampler && slot.view == view) {
      return slot.result;
    }
    const VkSampler result = LookupShiftedSampler(sampler, view);
    slot = {this, generation, sampler, view, result};
    return result;
  }

  VkSampler LookupShiftedSampler(VkSampler sampler, VkImageView view) {
    std::uint32_t top = 0;
    {
      std::shared_lock<std::shared_mutex> lock(lod_mutex);
      const auto clamped = clamped_samplers.find(sampler);
      if (clamped == clamped_samplers.end()) {
        return sampler;
      }
      const auto top_view = top_views.find(view);
      NoteBound(&clamped->second, view,
                top_view == top_views.end() ? 0 : top_view->second.top);
      if (top_view == top_views.end()) {
        return sampler;
      }
      top = top_view->second.top;
      const auto it = clamped->second.shifted.find(top);
      if (it != clamped->second.shifted.end()) {
        return it->second;
      }
    }
    std::unique_lock<std::shared_mutex> lock(lod_mutex);
    const auto clamped = clamped_samplers.find(sampler);
    if (clamped == clamped_samplers.end()) {
      return sampler;
    }
    const auto it = clamped->second.shifted.find(top);
    if (it != clamped->second.shifted.end()) {
      return it->second;
    }
    const HostDevice* dev = Find(clamped->second.device);
    if (dev == nullptr || dev->create_sampler == nullptr) {
      return sampler;
    }
    // A minLod of 0 stays 0 so magnified draws still reach the top levels.
    VkSamplerCreateInfo info = clamped->second.info;
    if (info.minLod > 0) {
      info.minLod += static_cast<float>(top);
    }
    if (info.maxLod < VK_LOD_CLAMP_NONE) {
      info.maxLod += static_cast<float>(top);
    }
    VkSampler shifted = VK_NULL_HANDLE;
    if (dev->create_sampler(dev->device, &info, nullptr, &shifted) !=
        VK_SUCCESS) {
      LogFailure("could not create a sampler shifted past top levels");
      return sampler;
    }
    clamped->second.shifted.emplace(top, shifted);
    if (ShouldLog(&g_sampler_logs, 4)) {
      std::fprintf(stderr,
                   "  [vulkan] sampler lod min=%g max=%g shifted by %u for "
                   "upscaled views\n",
                   clamped->second.info.minLod, clamped->second.info.maxLod,
                   top);
    }
    return shifted;
  }

  // Logs each way a clamped sampler is bound once; a view of 0 is a
  // separate sampler descriptor. Under a shared `lod_mutex`.
  // A template only because ClampedSampler is declared further down.
  template <typename Clamped>
  void NoteBound(Clamped* clamped, VkImageView view,
                 std::uint32_t top) {
    const std::uint8_t way = view == VK_NULL_HANDLE ? kBoundSeparate
                             : top == 0             ? kBoundOwnView
                                                    : kBoundTopView;
    if ((clamped->bound_ways.fetch_or(way, std::memory_order_relaxed) &
         way) != 0 ||
        !ShouldLog(&bound_logs, kBoundLogs)) {
      return;
    }
    char how[48] = "as a separate sampler";
    if (way == kBoundOwnView) {
      std::snprintf(how, sizeof(how), "with a view without top levels");
    } else if (way == kBoundTopView) {
      std::snprintf(how, sizeof(how), "with an upscaled view (top=%u)", top);
    }
    std::fprintf(stderr, "  [vulkan] sampler lod min=%g max=%g bound %s\n",
                 clamped->info.minLod, clamped->info.maxLod, how);
  }

  // Descriptor updates also look up clamped samplers while bind logs are
  // left, even before any view has top levels.
  bool NotingBinds() const {
    return clamped_count.load(std::memory_order_acquire) != 0 &&
           bound_logs.load(std::memory_order_relaxed) < kBoundLogs;
  }

  struct DescriptorScratch {
    static constexpr std::size_t kInlineWrites = 8;
    static constexpr std::size_t kInlineImages = 32;
    std::array<VkWriteDescriptorSet, kInlineWrites> inline_writes;
    std::array<VkDescriptorImageInfo, kInlineImages> inline_images;
    std::size_t used_images = 0;
    VkWriteDescriptorSet* patched_writes = nullptr;
    std::vector<VkWriteDescriptorSet> heap_writes;
    std::vector<std::vector<VkDescriptorImageInfo>> heap_images;

    void CopyWrites(std::uint32_t count, const VkWriteDescriptorSet* writes) {
      if (patched_writes) return;
      if (count <= inline_writes.size()) {
        patched_writes = inline_writes.data();
      } else {
        heap_writes.resize(count);
        patched_writes = heap_writes.data();
      }
      // The ignored descriptor fields may be indeterminate.
      std::memcpy(patched_writes, writes, count * sizeof(*writes));
    }

    VkDescriptorImageInfo* CopyImages(const VkDescriptorImageInfo* images,
                                      std::uint32_t count) {
      VkDescriptorImageInfo* target;
      if (count <= inline_images.size() - used_images) {
        target = inline_images.data() + used_images;
        used_images += count;
      } else {
        heap_images.emplace_back(count);
        target = heap_images.back().data();
      }
      std::memcpy(target, images, count * sizeof(*images));
      return target;
    }
  };

  // All patched pointers stay alive until the host call returns, including
  // concurrent and reentrant descriptor updates. Ordinary writes are passed
  // through untouched; a common multi-write rewrite needs no allocation.
  const VkWriteDescriptorSet* ShiftWriteSamplers(
      std::uint32_t count, const VkWriteDescriptorSet* writes,
      DescriptorScratch& storage) {
    if (count == 0 || writes == nullptr ||
        (!pairs_possible.load(std::memory_order_acquire) && !NotingBinds())) {
      return writes;
    }
    for (std::uint32_t index = 0; index < count; ++index) {
      const VkWriteDescriptorSet& write = writes[index];
      const bool separate = write.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER;
      if ((!separate && write.descriptorType !=
                            VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) ||
          write.pImageInfo == nullptr) {
        continue;
      }
      VkDescriptorImageInfo* patched = nullptr;
      for (std::uint32_t element = 0; element < write.descriptorCount; ++element) {
        const VkDescriptorImageInfo& info = write.pImageInfo[element];
        const VkSampler shifted = ShiftedSampler(
            info.sampler, separate ? VK_NULL_HANDLE : info.imageView);
        if (shifted == info.sampler) continue;
        if (count == 1 && write.descriptorCount == 1) {
          std::memcpy(storage.inline_images.data(), &info, sizeof(info));
          storage.inline_images[0].sampler = shifted;
          std::memcpy(storage.inline_writes.data(), &write, sizeof(write));
          storage.inline_writes[0].pImageInfo = storage.inline_images.data();
          return storage.inline_writes.data();
        }
        if (!patched) {
          storage.CopyWrites(count, writes);
          patched = storage.CopyImages(write.pImageInfo, write.descriptorCount);
          storage.patched_writes[index].pImageInfo = patched;
        }
        patched[element].sampler = shifted;
      }
    }
    return storage.patched_writes ? storage.patched_writes : writes;
  }

  struct TemplateScratch {
    alignas(std::max_align_t) std::array<std::uint8_t, 256> local;
    std::vector<std::uint8_t> heap;
    std::uint8_t* patched = nullptr;

    void Copy(const std::uint8_t* bytes, std::size_t size) {
      if (size <= local.size()) {
        patched = local.data();
      } else {
        heap.resize(size);
        patched = heap.data();
      }
      std::memcpy(patched, bytes, size);
    }
  };

  // The application's template data, or a copy in scratch with shifted
  // samplers. Entries sit at arbitrary offsets, so they are read by memcpy.
  const void* ShiftTemplateSamplers(VkDescriptorUpdateTemplate update,
                                    const void* data,
                                    TemplateScratch& scratch) {
    if (data == nullptr ||
        (!pairs_possible.load(std::memory_order_acquire) && !NotingBinds())) {
      return data;
    }
    std::shared_ptr<const TemplateImages> images;
    {
      std::shared_lock<std::shared_mutex> lock(lod_mutex);
      const auto it = templates.find(update);
      if (it == templates.end()) {
        return data;
      }
      images = it->second;
    }
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (const VkDescriptorUpdateTemplateEntry& entry : images->entries) {
      for (std::uint32_t element = 0; element < entry.descriptorCount;
           ++element) {
        const std::size_t offset = entry.offset + element * entry.stride;
        VkDescriptorImageInfo info;
        std::memcpy(&info, bytes + offset, sizeof(info));
        const VkSampler shifted = ShiftedSampler(
            info.sampler,
            entry.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER
                ? VK_NULL_HANDLE
                : info.imageView);
        if (shifted == info.sampler) {
          continue;
        }
        if (!scratch.patched) {
          scratch.Copy(bytes, images->data_size);
        }
        std::memcpy(scratch.patched + offset +
                        offsetof(VkDescriptorImageInfo, sampler),
                    &shifted, sizeof(shifted));
      }
    }
    return scratch.patched ? scratch.patched : data;
  }

  // Top level count of `image`, 0 for an image without any.
  std::uint32_t TopLevelsOf(VkDevice device, VkImage image) {
    if (top_filter[TopSlot(image)].load(std::memory_order_acquire) == 0) {
      return 0;
    }
    std::shared_lock<std::shared_mutex> lock(top_mutex);
    const auto it = top_levels.find({device, image});
    return it == top_levels.end() ? 0 : it->second.top;
  }

  void EraseTopLevels(VkDevice device, VkImage image) {
    if (top_images.load(std::memory_order_acquire) == 0) return;
    std::unique_lock<std::shared_mutex> lock(top_mutex);
    if (top_levels.erase({device, image}) != 0) {
      top_filter[TopSlot(image)].fetch_sub(1, std::memory_order_release);
    }
    top_images.store(top_levels.size(), std::memory_order_release);
  }

  void EraseDeviceTopLevels(VkDevice device) {
    std::unique_lock<std::shared_mutex> lock(top_mutex);
    for (auto it = top_levels.begin(); it != top_levels.end();) {
      if (it->first.device == device) {
        top_filter[TopSlot(it->first.image)].fetch_sub(
            1, std::memory_order_release);
        it = top_levels.erase(it);
      } else {
        ++it;
      }
    }
    top_images.store(top_levels.size(), std::memory_order_release);
  }
  // Samplers with minLod above 0, views that include top levels, and image
  // descriptor entries of update templates, all under `lod_mutex`.
  // `pairs_possible` lets descriptor updates skip the lock while either map
  // is empty.
  struct ClampedSampler {
    VkDevice device = VK_NULL_HANDLE;
    VkSamplerCreateInfo info{};
    std::map<std::uint32_t, VkSampler> shifted;
    // kBound* bits of the ways already logged.
    std::atomic<std::uint8_t> bound_ways{0};
  };
  static constexpr std::uint8_t kBoundSeparate = 1;
  static constexpr std::uint8_t kBoundOwnView = 2;
  static constexpr std::uint8_t kBoundTopView = 4;
  static constexpr std::uint8_t kBoundImmutable = 8;
  static constexpr unsigned kBoundLogs = 8;
  std::atomic<std::size_t> clamped_count{0};
  std::atomic<unsigned> bound_logs{0};
  struct TopView {
    VkDevice device = VK_NULL_HANDLE;
    std::uint32_t top = 0;
  };
  struct TemplateImages {
    VkDevice device = VK_NULL_HANDLE;
    std::size_t data_size = 0;
    std::vector<VkDescriptorUpdateTemplateEntry> entries;
  };
  std::shared_mutex lod_mutex;
  std::unordered_map<VkSampler, ClampedSampler> clamped_samplers;
  std::unordered_map<VkImageView, TopView> top_views;
  // Shared so a descriptor update reads entries without copying them.
  std::unordered_map<VkDescriptorUpdateTemplate,
                     std::shared_ptr<const TemplateImages>>
      templates;
  std::atomic<bool> pairs_possible{false};
  // Clamped samplers per hash slot, read without the lock as `top_filter`.
  static constexpr std::size_t kClampedFilterSlots = std::size_t{1} << 12;
  std::unique_ptr<std::atomic<std::uint16_t>[]> clamped_filter{
      new std::atomic<std::uint16_t>[kClampedFilterSlots]()};

  static std::size_t ClampedSlot(VkSampler sampler) {
    std::uint64_t key = reinterpret_cast<std::uintptr_t>(sampler);
    key ^= key >> 29;
    return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ull) >> 52);
  }
  // Logged every kEncodeLogIntervalNs so reporters' logs show the hook's load.
  std::atomic<std::uint64_t> remapped_barriers{0};
  std::atomic<std::uint64_t> barrier_log_ns{0};
  std::unordered_map<VkBuffer, BufferBinding> buffers;
  struct BufferSize {
    VkDevice device;
    VkDeviceSize size;
  };
  std::unordered_map<VkBuffer, BufferSize> buffer_sizes;
  std::unordered_map<VkDeviceMemory, Mapping> mappings;
  struct Allocation {
    VkDevice device = VK_NULL_HANDLE;
    VkMemoryPropertyFlags flags = 0;
    VkDeviceSize size = 0;
  };
  std::unordered_map<VkDeviceMemory, Allocation> allocation_flags;
  std::unordered_map<VkCommandBuffer, CommandRecord> commands;
  // Keep begin flags separate from upload records: flag-only draw command
  // buffers must not turn on preparation for unrelated submissions.
  std::unordered_map<VkCommandBuffer, VkDevice> one_time_recordings;
  std::atomic<bool> has_one_time_recordings{false};
  // The adapter holds this across preparation and the actual host submit.
  // Keep private fences alive even after a guest command record is retired.
  std::mutex gpu_read_submit_mutex;
  std::vector<std::shared_ptr<GpuReadCompletion>> gpu_reads;
  struct QueueFamily {
    VkDevice device = VK_NULL_HANDLE;
    std::uint32_t family = 0;
  };
  std::unordered_map<VkQueue, QueueFamily> queue_families;
  std::atomic<bool> has_commands{false};
  // Keep staging alive until tracked GPU reads finish. CPU preparation
  // finishes before submission. A later release reclaims completed entries.
  struct ParkedRelease {
    std::vector<Staging> staging;
    std::vector<DecodeCommands> decode_commands;
    std::shared_ptr<GpuReadCompletion> gpu_read;
  };
  std::vector<ParkedRelease> parked_releases;
  std::atomic<bool> has_parked_releases{false};
  std::optional<std::chrono::milliseconds> encoder_build_wait;
  std::atomic<int> encoders_pending{0};
  std::mutex pool_mutex;
  std::map<std::pair<VkDevice, std::uint32_t>, VkCommandPool> pools;
  // Blocks of every device, in creation order. Guarded by `mutex`; a block's
  // address is stable until it is destroyed.
  const VkDeviceSize staging_block_bytes;
  const std::uint64_t staging_idle_ns;
  const bool background_staging;
  // Blocks made by the staging thread and at an upload, for the peak log.
  std::uint64_t staging_made_ahead = 0;
  std::uint64_t staging_made_at_upload = 0;
  std::vector<std::unique_ptr<StagingBlock>> staging_blocks;
  std::atomic<bool> staging_trim_due{false};
  VkDeviceSize staging_peak_bytes = 0;
  // Heap buffers reused across submits; large Haswell scratch is trimmed.
  std::mutex scratch_mutex;
  RawBuffer scratch_source;
  std::vector<std::uint8_t> scratch_decoded;
  Etc2CpuScratchBytes cpu_scratch_stats;
  VkDeviceSize cpu_scratch_logged_batch = 0;
  TextureOverrides overrides = TextureOverrides::FromEnvironment();
  const std::uint32_t upscale =
      SmallTextureUpscale(std::getenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"));
  // Whether any image can have top levels.
  const bool upscales = upscale > 1 || overrides.upscales();
  const bool encode_budget =
      OnUnlessZero(std::getenv("MOCKTAIL_ETC2_ENCODE_BUDGET"));
  std::uint64_t memory_log_ns = 0;

  // What emulated textures cost, at the first image and then every
  // kEncodeLogIntervalNs while images are created, so a reporter's log
  // shows the upscale's share. Called with `mutex` held.
  std::string TakeMemoryLogLocked(std::uint64_t now, const HostDevice& dev) {
    const VkDeviceSize effective_budget = dev.haswell_adaptive_upscale
        ? dev.haswell_upscale_budget : upscale_budget;
    if (memory_log_ns != 0 && now - memory_log_ns < kEncodeLogIntervalNs) {
      return {};
    }
    memory_log_ns = now;
    std::size_t kept = 0;
    // Small textures by the scale they got: 1x, 2x, 4x, 8x.
    std::size_t at_scale[4] = {};
    for (const auto& [image, record] : images) {
      for (const auto& blocks : record.blocks) {
        kept += blocks == nullptr ? 0 : blocks->size();
      }
      if (record.asked_scale > 1) {
        ++at_scale[std::min<std::uint32_t>(3, TopLevelCount(record.scale))];
      }
    }
    if (auto* counters = telemetry::AdapterCounters();
        counters && counters->active.load(std::memory_order_relaxed)) {
      counters->texture_gpu_bytes.store(texture_bytes.decoded, std::memory_order_relaxed);
      counters->texture_upscaled_bytes.store(upscaled_bytes, std::memory_order_relaxed);
      counters->texture_cpu_bytes.store(kept, std::memory_order_relaxed);
      counters->texture_budget_bytes.store(effective_budget, std::memory_order_relaxed);
      counters->texture_free_bytes.store(video_free, std::memory_order_relaxed);
      counters->texture_free_known.store(video_free_known, std::memory_order_relaxed);
      counters->texture_stats_at_ns.store(now, std::memory_order_relaxed);
      counters->texture_memory_known.store(true, std::memory_order_release);
    }
    std::string budget;
    if (effective_budget != 0) {
      budget = " (budget " + FormatBytes(effective_budget);
      if (video_free_known) {
        budget += ", " + FormatBytes(video_free) + " free";
      }
      budget += "; ";
      if (at_scale[3] != 0) {
        budget += "8x " + std::to_string(at_scale[3]) + ", ";
      }
      budget += "4x " + std::to_string(at_scale[2]) + ", 2x " +
                std::to_string(at_scale[1]) + ", 1x " +
                std::to_string(at_scale[0]) + ")";
    }
    return "  [vulkan] ETC2 textures: " + FormatBytes(texture_bytes.decoded) +
           " on the GPU, " + FormatBytes(upscaled_bytes) + " of it upscaled" +
           budget + "; " + FormatBytes(kept) + " of blocks kept on the CPU\n";
  }

  // The next enlargement decision should see real freed backing memory,
  // not a guessed credit for destroying a guest-owned image object.
  void InvalidateVideoFreeAfterRelease(VkDevice device) {
    std::lock_guard<std::mutex> lock(mutex);
    if (budget_device == device) video_free_ns = 0;
  }

  void RefreshVideoFree() {
    VulkanEtc2Emulation::MemoryBudgetQuery query;
    std::uint32_t heap = VK_MAX_MEMORY_HEAPS;
    VkDevice queried_device = VK_NULL_HANDLE;
    VkDeviceSize reserved_before = 0;
    const std::uint64_t now = TraceClockNanos();
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!budget_query || video_memory_overridden || video_free_query_active ||
          (video_free_ns != 0 && now - video_free_ns < kVideoFreeRefreshNs)) {
        return;
      }
      video_free_ns = now;
      video_free_query_active = true;
      query = budget_query;
      queried_device = budget_device;
      heap = video_heap;
      reserved_before = reserved_since_free;
    }
    VkPhysicalDeviceMemoryBudgetPropertiesEXT budget{};
    budget.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MEMORY_BUDGET_PROPERTIES_EXT;
    const bool known = heap < VK_MAX_MEMORY_HEAPS && query(&budget) &&
                       budget.heapBudget[heap] != 0;
    std::lock_guard<std::mutex> lock(mutex);
    video_free_query_active = false;
    if (queried_device != budget_device) return;
    video_free_known = known;
    video_free = known && budget.heapBudget[heap] > budget.heapUsage[heap]
                     ? budget.heapBudget[heap] - budget.heapUsage[heap]
                     : 0;
    // Reservations made while the query ran are not in its count.
    reserved_since_free -= std::min(reserved_since_free, reserved_before);
  }

  // Video memory upscaling leaves free: a tenth, and at least what one
  // 250 ms refresh of a loading burst can take (about 17 decoded 1024 px
  // textures with mips in a 2-core reporter's log, ~90 MiB).
  VkDeviceSize KeepFree() const {
    return std::max<VkDeviceSize>(video_memory / 10, VkDeviceSize{96} << 20);
  }

  // Free video memory under which the fallback compresses: twice
  // KeepFree(), at most 1 GiB, so a large card is not low with gigabytes
  // free. Decoded textures are up to 8x their BC size, and a 2 GB card ran
  // out at about 600 MiB of them.
  VkDeviceSize LowFree() const {
    return std::min<VkDeviceSize>(KeepFree() * 2, VkDeviceSize{1} << 30);
  }

  // With Compress Textures off, `bc_low_memory` is set under LowFree() free
  // by the driver's count and cleared over half as much again; without its
  // count, set over a fifth of video memory in textures and cleared under a
  // sixth. The gap keeps it from flipping on every image.
  void UpdateLowMemory(const HostDevice& dev) {
    if (!dev.bc_fallback || dev.gpu == nullptr || !dev.gpu->CanTranscode()) {
      return;
    }
    RefreshVideoFree();
    char text[256];
    {
      std::lock_guard<std::mutex> lock(mutex);
      const bool was = dev.bc_low_memory.load(std::memory_order_acquire);
      bool low = false;
      if (video_free_known) {
        const VkDeviceSize line = was ? LowFree() + LowFree() / 2 : LowFree();
        low = video_free < reserved_since_free + line;
      } else {
        low = video_memory != 0 &&
              texture_bytes.decoded >
                  (was ? video_memory / 6 : video_memory / 5);
      }
      if (low == was) {
        return;
      }
      dev.bc_low_memory.store(low, std::memory_order_release);
      std::snprintf(text, sizeof(text),
                    low ? "  [vulkan] video memory low (%s free, %s of "
                          "textures): compressing new textures as "
                          "BC7/BC4/BC5\n"
                        : "  [vulkan] video memory recovered (%s free, %s of "
                          "textures): new textures stay decoded again\n",
                    video_free_known ? FormatBytes(video_free).c_str()
                                     : "unknown",
                    FormatBytes(texture_bytes.decoded).c_str());
    }
    std::fputs(text, stderr);
  }

  void ReleaseUpscale(VkDeviceSize reserved) {
    std::lock_guard<std::mutex> lock(mutex);
    upscaled_bytes -= reserved;
    reserved_since_free -= std::min(reserved_since_free, reserved);
  }

  struct UpscaleRung {
    std::uint32_t scale = 1;
    VkDeviceSize cost = 0;
  };

  // Reserves the first rung that fits and returns its index, or
  // rungs.size() when none does. Unless the driver reports twice KeepFree()
  // free, textures above kSharpestMaxExtent take 4x only in the first half
  // of the budget, so the cheaper ones keep it longest.
  std::size_t ReserveUpscale(const HostDevice& dev,
                             const std::vector<UpscaleRung>& rungs,
                             bool larger, std::string* log) {
    std::lock_guard<std::mutex> lock(mutex);
    const bool haswell = dev.haswell_adaptive_upscale;
    const VkDeviceSize budget = haswell ? dev.haswell_upscale_budget : upscale_budget;
    const VkDeviceSize keep_free = haswell ? dev.haswell_keep_free : KeepFree();
    const bool free_known = video_free_known && (!haswell || budget_device == dev.device);
    std::size_t pick = 0;
    for (; pick < rungs.size(); ++pick) {
      const UpscaleRung& rung = rungs[pick];
      const auto free_after = [&](VkDeviceSize headroom) {
        return free_known && reserved_since_free <= video_free &&
               rung.cost <= video_free - reserved_since_free &&
               headroom <= video_free - reserved_since_free - rung.cost;
      };
      const bool high_scale = rung.scale >= 4;
      const bool tight = !free_after(keep_free * 2);
      // Haswell's high rung always uses the first half of its smaller
      // budget, even when the shared-memory driver reports ample free space.
      const VkDeviceSize limit =
          high_scale && (haswell || (larger && tight)) ? budget / 2 : budget;
      const bool in_budget = (!haswell && budget == 0) ||
          (upscaled_bytes <= limit && rung.cost <= limit - upscaled_bytes);
      const bool in_free = !free_known ||
          free_after(haswell && high_scale ? keep_free * 2 : keep_free);
      if (haswell && rung.cost == 0) continue;
      if (in_budget && in_free) {
        upscaled_bytes += rung.cost;
        reserved_since_free += rung.cost;
        break;
      }
    }
    if (pick == 0) {
      return pick;
    }
    const std::uint32_t scale =
        pick < rungs.size() ? rungs[pick].scale : rungs.back().scale / 2;
    const unsigned bit = 1u << TopLevelCount(scale);
    if ((stepped_down_logged & bit) == 0) {
      stepped_down_logged |= bit;
      char text[256];
      std::snprintf(text, sizeof(text),
                    "  [vulkan] small texture upscaling stepped down to %ux: "
                    "%s of a %s budget used, %s free\n",
                    scale, FormatBytes(upscaled_bytes).c_str(),
                    FormatBytes(budget).c_str(),
                    free_known ? FormatBytes(video_free).c_str()
                                     : "unknown");
      *log = text;
    }
    return pick;
  }

  // Prepays an image's first full upload at probe-measured ns per block.
  // A dry budget never leaves an image decoded: it goes into debt for the
  // fast encode instead, about half the cost.
  double BudgetEncode(const HostDevice& dev, const VkImageCreateInfo& info,
                      std::uint32_t scale, bool* fast) {
    std::string line;
    double prepaid = 0;
    {
      std::lock_guard<std::mutex> lock(mutex);
      // Read under the lock so the budget and log never see time go back.
      const std::uint64_t now = TraceClockNanos();
      // The image's own levels are only transcoded; the top levels above
      // them are upscaled.
      const auto own = static_cast<double>(Etc2HostBlockCount(
          info.extent, info.mipLevels, info.arrayLayers, 1));
      const double top =
          static_cast<double>(Etc2HostBlockCount(
              info.extent, info.mipLevels, info.arrayLayers, scale)) -
          own;
      const double cost =
          own * dev.speed.transcode_ns + top * dev.speed.upscale_ns;
      CountEncode(&dev.stats, scale, info.extent, true);
      if (dev.budget.Take(cost, now)) {
        prepaid = cost;
      } else {
        // Upscales encode texels, which the fast path barely speeds up.
        prepaid = own * dev.speed.fast_transcode_ns + top * dev.speed.upscale_ns;
        dev.budget.Charge(prepaid, now);
        ++dev.stats.fast;
        *fast = true;
      }
      line = TakeEncodeLog(&dev.stats, now);
    }
    if (!line.empty()) {
      std::fputs(line.c_str(), stderr);
    }
    return prepaid;
  }

  // The application's barriers, or a copy in `scratch` whose barriers on
  // upscaled images cover their host levels.
  template <typename Barrier>
  const Barrier* RemapBarriers(VkDevice device, VkCommandBuffer command_buffer,
                               std::uint32_t count, const Barrier* barriers,
                               std::vector<Barrier>* scratch) {
    if (count == 0 || barriers == nullptr ||
        top_images.load(std::memory_order_acquire) == 0) {
      return barriers;
    }
    bool candidate = false;
    for (std::uint32_t index = 0; index < count && !candidate; ++index) {
      candidate = top_filter[TopSlot(barriers[index].image)].load(
                      std::memory_order_acquire) != 0;
    }
    if (!candidate) {
      return barriers;
    }
    std::uint64_t remapped = 0;
    bool invalid = false;
    {
      std::shared_lock<std::shared_mutex> lock(top_mutex);
      for (std::uint32_t index = 0; index < count; ++index) {
        const auto it = top_levels.find({device, barriers[index].image});
        if (it == top_levels.end()) {
          continue;
        }
        const auto& info = it->second;
        const auto& range = barriers[index].subresourceRange;
        const auto in_range = [](std::uint32_t base, std::uint32_t count,
                                 std::uint32_t limit, std::uint32_t remaining) {
          return count != 0 && base < limit &&
                 (count == remaining || count <= limit - base);
        };
        if (!in_range(range.baseMipLevel, range.levelCount, info.mip_levels,
                      VK_REMAINING_MIP_LEVELS) ||
            !in_range(range.baseArrayLayer, range.layerCount, info.array_layers,
                      VK_REMAINING_ARRAY_LAYERS)) {
          invalid = true;
          break;
        }
        if (scratch->empty()) {
          scratch->assign(barriers, barriers + count);
        }
        auto& host_range = (*scratch)[index].subresourceRange;
        HostLevels(info.top, &host_range.baseMipLevel, &host_range.levelCount);
        ++remapped;
      }
    }
    if (invalid) {
      // Drop the top-level lock before taking the command-record mutex.
      LogFailure("invalid ETC2 image barrier subresource range");
      RecordPreparationError(device, command_buffer, VK_ERROR_UNKNOWN);
      return nullptr;
    }
    if (remapped != 0) {
      remapped_barriers.fetch_add(remapped, std::memory_order_relaxed);
      LogRemappedBarriers();
    }
    return scratch->empty() ? barriers : scratch->data();
  }

  void RefundEncode(const HostDevice& dev, double prepaid,
                    std::uint32_t scale, bool fast,
                    const VkExtent3D& extent) {
    if (prepaid > 0) {
      std::lock_guard<std::mutex> lock(mutex);
      dev.budget.Refund(prepaid);
      CountEncode(&dev.stats, scale, extent, false);
      if (fast) {
        dev.stats.fast -= dev.stats.fast > 0 ? 1 : 0;
      }
    }
  }

  // Level-0 colour uploads are hashed, dumped and matched against override
  // files; the match is kept on the image so its mip levels follow.
  std::shared_ptr<const RgbaImage> FindOverride(const PendingUpload& upload,
                                                const std::uint8_t* compressed,
                                                const std::uint8_t* decoded) {
    if (!overrides.enabled() || upload.layers != 1 ||
        !IsColorFormat(upload.format)) {
      return nullptr;
    }
    std::shared_ptr<const RgbaImage> replacement;
    if (upload.mip_level == 0) {
      replacement = LookupOverride(upload, compressed, decoded);
      std::lock_guard<std::mutex> lock(mutex);
      const auto record = images.find(upload.image);
      if (record != images.end()) {
        record->second.override_image = replacement;
      }
    } else {
      std::lock_guard<std::mutex> lock(mutex);
      const auto record = images.find(upload.image);
      if (record != images.end()) {
        replacement = record->second.override_image;
      }
    }
    return replacement;
  }

  std::shared_ptr<const RgbaImage> LookupOverride(
      const PendingUpload& upload, const std::uint8_t* compressed,
      const std::uint8_t* decoded) {
    const std::uint64_t hash = HashBytes(compressed, upload.compressed);
    overrides.Dump(hash, upload.width, upload.height, decoded);
    return overrides.Lookup(hash);
  }

  // `picked` is level 0's override when DecodeAndEmit chose it already.
  void EmitUpload(const PendingUpload& upload, const std::uint8_t* compressed,
                  const std::uint8_t* decoded,
                  const std::shared_ptr<const RgbaImage>* picked = nullptr) {
    if (upload.keep_only) {
      StoreScaledUpload(upload, compressed);
      return;
    }
    if (upload.scale_row_blocks != 0) {
      EmitScaleSource(upload, compressed);
      return;
    }
    const std::shared_ptr<const RgbaImage> replacement =
        picked != nullptr ? *picked : FindOverride(upload, compressed, decoded);
    if (replacement != nullptr) {
      ResampleRgba(*replacement, upload.target_width, upload.target_height,
                   upload.target);
    } else if (upload.widened) {
      const std::shared_ptr<const std::vector<std::uint8_t>> blocks =
          WidenedBlocks(upload, compressed, StoreScaledUpload(upload, compressed));
      std::vector<std::uint8_t> mip(std::size_t{upload.source_width} *
                                    upload.source_height * 4);
      if (!DecodeEtcImage(upload.format, blocks->data(), blocks->size(),
                          upload.source_width, upload.source_height,
                          mip.data(), mip.size())) {
        LogFailure("could not decode a widened upload");
        return;
      }
      ScaleRgba(mip.data(), upload.source_width, upload.source_height,
                std::size_t{upload.source_width} * 4, upload.target_width,
                upload.target_height, upload.target);
    } else if (upload.scale > 1) {
      StoreScaledUpload(upload, compressed);
      ScaleRgba(decoded, upload.source_width, upload.source_height,
                std::size_t{upload.width} * 4, upload.target_width,
                upload.target_height, upload.target);
    } else {
      // The blocks are kept so a later copy into a BC image can re-encode
      // them.
      StoreScaledUpload(upload, compressed);
      if (upload.target_bytes == upload.decoded) {
        std::memcpy(upload.target, decoded, upload.decoded);
        return;
      }
      const std::size_t texel = EtcDecodedTexelBytes(upload.format);
      const std::size_t row = std::size_t{upload.target_width} * texel;
      const auto src_layer = upload.decoded / upload.layers;
      const auto dst_layer = upload.target_bytes / upload.layers;
      for (std::uint32_t layer = 0; layer < upload.layers; ++layer) {
        for (std::uint32_t y = 0; y < upload.target_height; ++y) {
          std::memcpy(upload.target + layer * dst_layer + y * row,
                      decoded + layer * src_layer +
                          std::size_t{y} * upload.width * texel, row);
        }
      }
    }
  }

  void EmitScaleSource(const PendingUpload& upload,
                       const std::uint8_t* compressed) {
    std::shared_ptr<const std::vector<std::uint8_t>> stored =
        StoreScaledUpload(upload, compressed);
    const std::size_t block_bytes = EtcBlockBytes(upload.format);
    const std::size_t pitch = std::size_t{upload.scale_row_blocks} * block_bytes;
    std::uint8_t* blocks = upload.target + kEtc2ScaleHeaderBytes;
    const std::uint32_t header[4] = {upload.source_width, upload.source_height,
                                     upload.scale_row_blocks * 4, 0};
    if (upload.widened) {
      const std::shared_ptr<const std::vector<std::uint8_t>> mip =
          WidenedBlocks(upload, compressed, std::move(stored));
      const std::size_t own = (std::size_t{upload.source_width} + 3) / 4 *
                              block_bytes;
      for (std::uint32_t row = 0; row < (upload.source_height + 3) / 4; ++row) {
        std::memcpy(blocks + row * pitch, mip->data() + row * own, own);
      }
    } else {
      const std::size_t own = (std::size_t{upload.width} + 3) / 4 * block_bytes;
      for (std::uint32_t row = 0; row < (upload.height + 3) / 4; ++row) {
        std::memcpy(blocks + row * pitch, compressed + row * own, own);
      }
    }
    std::memcpy(upload.target, header, sizeof(header));
  }

  // A widened upload's whole mip: its kept blocks with the region patched
  // in, which `stored` already is when StoreScaledUpload kept them. Without
  // kept blocks the region's edge blocks fill the rest.
  std::shared_ptr<const std::vector<std::uint8_t>> WidenedBlocks(
      const PendingUpload& upload, const std::uint8_t* compressed,
      std::shared_ptr<const std::vector<std::uint8_t>> stored) {
    if (stored != nullptr) {
      return stored;
    }
    std::shared_ptr<const std::vector<std::uint8_t>> kept;
    ImageRecord record;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto found = images.find(upload.image);
      if (found != images.end()) {
        // PatchKeptBlocks reads only the extent.
        record.width = found->second.width;
        record.height = found->second.height;
        if (upload.mip_level < found->second.blocks.size()) {
          kept = found->second.blocks[upload.mip_level];
        }
      }
    }
    const std::shared_ptr<const std::vector<std::uint8_t>> patched =
        PatchKeptBlocks(kept.get(), record, upload, compressed);
    if (patched != nullptr) {
      return patched;
    }
    LogFailure("rescaled part of an upscaled mip without its kept blocks");
    const std::size_t block_bytes = EtcBlockBytes(upload.format);
    const std::uint32_t wide = (upload.source_width + 3) / 4;
    const std::uint32_t high = (upload.source_height + 3) / 4;
    const std::uint32_t region_wide = (upload.width + 3) / 4;
    const std::uint32_t region_high = (upload.height + 3) / 4;
    const std::int32_t x = static_cast<std::int32_t>(upload.region_x / 4);
    const std::int32_t y = static_cast<std::int32_t>(upload.region_y / 4);
    auto mip =
        std::make_shared<std::vector<std::uint8_t>>(std::size_t{wide} * high * block_bytes);
    for (std::uint32_t by = 0; by < high; ++by) {
      for (std::uint32_t bx = 0; bx < wide; ++bx) {
        const std::int32_t sx = std::clamp(static_cast<std::int32_t>(bx) - x, 0,
                                           static_cast<std::int32_t>(region_wide) - 1);
        const std::int32_t sy = std::clamp(static_cast<std::int32_t>(by) - y, 0,
                                           static_cast<std::int32_t>(region_high) - 1);
        std::memcpy(mip->data() + (std::size_t{by} * wide + bx) * block_bytes,
                    compressed + (static_cast<std::size_t>(sy) * region_wide +
                                  static_cast<std::size_t>(sx)) *
                                     block_bytes,
                    block_bytes);
      }
    }
    return mip;
  }

  // Returns the patched blocks a partial upload stored, else null.
  std::shared_ptr<const std::vector<std::uint8_t>> StoreScaledUpload(
      const PendingUpload& upload, const std::uint8_t* compressed) {
    // Kept blocks represent layer 0, never another array layer.
    if (upload.top_level || upload.base_array_layer != 0) {
      return nullptr;
    }
    if (upload.full_mip) {
      auto blocks = std::make_shared<const std::vector<std::uint8_t>>(
          compressed, compressed + upload.compressed);
      std::lock_guard<std::mutex> lock(mutex);
      const auto record = images.find(upload.image);
      if (record != images.end()) {
        std::vector<std::shared_ptr<const std::vector<std::uint8_t>>>& mips =
            record->second.blocks;
        if (mips.size() <= upload.mip_level) {
          mips.resize(upload.mip_level + 1);
        }
        mips[upload.mip_level] = std::move(blocks);
      }
    } else {
      // Dropped when there is nothing to patch, so no copy reads stale
      // texels.
      std::lock_guard<std::mutex> lock(mutex);
      const auto record = images.find(upload.image);
      if (record != images.end() &&
          upload.mip_level < record->second.blocks.size()) {
        std::shared_ptr<const std::vector<std::uint8_t>>& kept =
            record->second.blocks[upload.mip_level];
        kept = PatchKeptBlocks(kept.get(), record->second, upload, compressed);
        return kept;
      }
    }
    return nullptr;
  }

  struct EmitJob {
    const PendingUpload* upload = nullptr;
    const std::uint8_t* compressed = nullptr;
    const std::uint8_t* decoded = nullptr;
    bool picked = false;
    std::shared_ptr<const RgbaImage> replacement;
  };

  struct EmitQueue {
    State* state = nullptr;
    std::vector<EmitJob> jobs;
    std::atomic<std::size_t> next{0};

    void Run() {
      for (;;) {
        const std::size_t index = next.fetch_add(1, std::memory_order_relaxed);
        if (index >= jobs.size()) {
          return;
        }
        const EmitJob& job = jobs[index];
        state->EmitUpload(*job.upload, job.compressed, job.decoded,
                          job.picked ? &job.replacement : nullptr);
      }
    }
  };

  // Resampling a batch costs sixteen times the decoded texels at the default
  // upscale, so uploads are emitted across the decode worker pool. They write
  // disjoint staging ranges, and level 0 is emitted before the rest because it
  // picks the override the other mips are resampled from.
  void EmitBatch(std::vector<EmitJob> jobs, unsigned worker_count) {
    if (jobs.empty()) {
      return;
    }
    if (jobs.size() == 1) {
      const EmitJob& job = jobs.front();
      EmitUpload(*job.upload, job.compressed, job.decoded,
                 job.picked ? &job.replacement : nullptr);
      return;
    }
    // DecodeAndEmit keeps uploads that share kept blocks in separate
    // batches, so a batch needs no order of its own.
    // Avoid partition allocations for uniform runs, while preserving the
    // existing level-zero-before-rest order for mixed runs.
    const bool level_zero_first = jobs.front().upload->mip_level == 0;
    if (std::all_of(jobs.begin(), jobs.end(), [&](const EmitJob& job) {
          return (job.upload->mip_level == 0) == level_zero_first;
        })) {
      EmitPass(std::move(jobs), worker_count);
      return;
    }
    std::vector<EmitJob> level_zero;
    std::vector<EmitJob> rest;
    for (auto& job : jobs) {
      (job.upload->mip_level == 0 ? level_zero : rest).push_back(std::move(job));
    }
    EmitPass(std::move(level_zero), worker_count);
    EmitPass(std::move(rest), worker_count);
  }

  // Hashing level 0 is the cost, so lookups run across the decode workers.
  // The images then take their matches in order, so the last level 0 of an
  // image wins, as when they were picked one at a time.
  void PickOverrides(std::vector<EmitJob>* jobs) {
    struct Picks {
      State* state = nullptr;
      std::vector<EmitJob*> jobs;
      std::atomic<std::size_t> next{0};
    } picks;
    picks.state = this;
    for (EmitJob& job : *jobs) {
      const PendingUpload& upload = *job.upload;
      if (upload.mip_level == 0 && !upload.keep_only &&
          upload.scale_row_blocks == 0) {
        job.picked = true;
        if (upload.layers == 1 && IsColorFormat(upload.format)) {
          picks.jobs.push_back(&job);
        }
      }
    }
    if (picks.jobs.empty()) {
      return;
    }
    const auto threads = static_cast<unsigned>(std::min<std::size_t>(
        std::max(DecodeWorkerCount(), 1U), picks.jobs.size()));
    RunOnDecodeWorkers(
        [](void* context) {
          auto* picks = static_cast<Picks*>(context);
          for (;;) {
            const std::size_t index =
                picks->next.fetch_add(1, std::memory_order_relaxed);
            if (index >= picks->jobs.size()) {
              return;
            }
            EmitJob& job = *picks->jobs[index];
            job.replacement = picks->state->LookupOverride(
                *job.upload, job.compressed, job.decoded);
          }
        },
        &picks, threads);
    std::lock_guard<std::mutex> lock(mutex);
    for (const EmitJob* job : picks.jobs) {
      const auto record =
          images.find(job->upload->image);
      if (record != images.end()) {
        record->second.override_image = job->replacement;
      }
    }
  }

  void EmitPass(std::vector<EmitJob> jobs, unsigned worker_count) {
    if (jobs.empty()) {
      return;
    }
    // Memcpy needs more bytes per wake than a CPU resample. Estimate the
    // regular CPU path only; keep the existing scheduling for other paths.
    constexpr std::uint64_t kCopyBytesPerWorker = 64 * 1024;
    constexpr std::uint64_t kScaleBytesPerWorker = 4 * 1024;
    std::uint64_t work = 0;
    bool regular = worker_count > 1;
    for (const EmitJob& job : jobs) {
      const PendingUpload& upload = *job.upload;
      if (overrides.enabled() || upload.keep_only || upload.widened ||
          upload.scale_row_blocks != 0) {
        regular = false;
        break;
      }
      work += upload.target_bytes *
              (upload.scale > 1 ? kCopyBytesPerWorker / kScaleBytesPerWorker
                                : 1);
    }
    const unsigned threads = regular
        ? TextureBatchWorkers(worker_count, jobs.size(), work,
                              kCopyBytesPerWorker)
        : static_cast<unsigned>(std::min<std::size_t>(worker_count, jobs.size()));
    if (threads <= 1) {
      for (const EmitJob& job : jobs) {
        EmitUpload(*job.upload, job.compressed, job.decoded,
                   job.picked ? &job.replacement : nullptr);
      }
      return;
    }
    EmitQueue queue;
    queue.state = this;
    queue.jobs = std::move(jobs);
    RunOnDecodeWorkers(
        [](void* context) { static_cast<EmitQueue*>(context)->Run(); }, &queue,
        threads);
  }

  VkDeviceSize MaxGpuStagingBytes() const {
    return kMaxGpuStagingBlocks * staging_block_bytes;
  }

  // Takes `size` bytes from the first block of the device with room for
  // them, or from a new block of at least `staging_block_bytes`.
  bool AcquireStaging(const HostDevice& dev, VkDeviceSize size,
                      Staging* staging, bool device_local = false) {
    if (size == 0 || size >
        std::numeric_limits<VkDeviceSize>::max() - (kStagingAlignment - 1)) {
      return false;
    }
    const VkDeviceSize aligned =
        (size + kStagingAlignment - 1) / kStagingAlignment * kStagingAlignment;
    if (device_local && aligned > MaxGpuStagingBytes()) {
      return false;
    }
    bool taken = false;
    bool low = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (const auto& block : staging_blocks) {
        VkDeviceSize offset;
        if (block->device == dev.device &&
            block->device_local == device_local &&
            block->Allocate(aligned, &offset)) {
          *staging = {block.get(), offset, aligned};
          taken = true;
          break;
        }
      }
      low = taken && StagingLow(dev.device, device_local);
    }
    if (taken) {
      if (low) {
        RequestSpare(dev.device, device_local);
      }
      return true;
    }
    // Created outside the lock, which the decode workers also take.
    auto block = std::make_unique<StagingBlock>();
    {
      const VkDeviceSize capacity = std::max(staging_block_bytes, aligned);
      TraceScope trace_scope(ActiveProfileTrace(), "etc2 staging create",
                             "texture");
      trace_scope.Arg("bytes", static_cast<std::int64_t>(capacity));
      if (!CreateStagingBlock(dev, capacity, block.get(), device_local)) {
        return false;
      }
    }
    block->compact_cache = dev.track_gpu_reads;
    block->release_when_empty =
        dev.haswell_adaptive_upscale && dev.track_gpu_reads;
    block->head = aligned;
    block->live = 1;
    *staging = {block.get(), 0, aligned};
    if (AddStagingBlock(std::move(block), false)) {
      RequestSpare(dev.device, device_local);
    }
    return true;
  }

  // Under `mutex`. Less than half a block left of a kind leaves the staging
  // thread a burst's ~40 ms to make the next one.
  bool StagingLow(VkDevice device, bool device_local) const {
    if (!background_staging) {
      return false;
    }
    VkDeviceSize room = 0;
    for (const auto& block : staging_blocks) {
      if (block->device == device && block->device_local == device_local) {
        room += block->capacity - block->head;
        for (const auto& range : block->free_ranges) room += range.bytes;
      }
    }
    return room < staging_block_bytes / 2;
  }

  // Snapshot under mutex. Allocations not yet attached to a command record
  // (or detached while being released) remain reserved but unclassified.
  Etc2StagingBytes StagingBytesLocked(VkDevice device) const {
    Etc2StagingBytes bytes;
    const auto matches = [device](VkDevice owner) {
      return device == VK_NULL_HANDLE || owner == device;
    };
    for (const auto& block : staging_blocks) {
      if (!matches(block->device)) continue;
      bytes.capacity += block->capacity;
      VkDeviceSize used = block->head;
      for (const auto& range : block->free_ranges) used -= range.bytes;
      bytes.reserved += used;
    }
    const auto count = [&](const std::vector<Staging>& ranges,
                           const std::shared_ptr<GpuReadCompletion>& read) {
      VkDeviceSize& bucket = !read ? bytes.recorded_no_fence :
          read->complete.load(std::memory_order_acquire) ? bytes.completed :
                                                          bytes.pending;
      for (const auto& range : ranges)
        if (matches(range.block->device)) bucket += range.bytes;
    };
    for (const auto& [command, record] : commands)
      count(record.staging, record.gpu_read);
    for (const auto& parked : parked_releases)
      count(parked.staging, parked.gpu_read);
    const auto classified =
        bytes.recorded_no_fence + bytes.pending + bytes.completed;
    bytes.unclassified = classified <= bytes.reserved ?
        bytes.reserved - classified : 0;
    return bytes;
  }

  // Pools `block` and logs a new peak. Returns StagingLow for its kind.
  bool AddStagingBlock(std::unique_ptr<StagingBlock> block, bool ahead) {
    const VkDevice device = block->device;
    const bool device_local = block->device_local;
    char text[640] = {};
    bool low = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      ++(ahead ? staging_made_ahead : staging_made_at_upload);
      staging_blocks.push_back(std::move(block));
      VkDeviceSize total = 0;
      VkDeviceSize idle = 0;
      for (const auto& each : staging_blocks) {
        total += each->capacity;
        if (each->live == 0) idle += each->capacity;
      }
      if (total > staging_peak_bytes &&
          total > kIdleStagingBlocks * staging_block_bytes) {
        staging_peak_bytes = total;
        const auto bytes = StagingBytesLocked(VK_NULL_HANDLE);
        std::snprintf(text, sizeof(text),
                      "  [vulkan] ETC2 staging peak %s in %zu blocks (%llu "
                      "made ahead, %llu at an upload; live-block capacity %s, "
                      "empty capacity %s) time_us=%llu; reserved %s, "
                      "recorded/no-fence %s, pending %s, completed %s, "
                      "unclassified %s\n",
                      FormatBytes(total).c_str(), staging_blocks.size(),
                      static_cast<unsigned long long>(staging_made_ahead),
                      static_cast<unsigned long long>(staging_made_at_upload),
                      FormatBytes(total - idle).c_str(), FormatBytes(idle).c_str(),
                      (unsigned long long)(TraceClockNanos() / 1000),
                      FormatBytes(bytes.reserved).c_str(),
                      FormatBytes(bytes.recorded_no_fence).c_str(),
                      FormatBytes(bytes.pending).c_str(),
                      FormatBytes(bytes.completed).c_str(),
                      FormatBytes(bytes.unclassified).c_str());
      }
      low = StagingLow(device, device_local);
    }
    if (text[0] != '\0') {
      std::fputs(text, stderr);
    }
    return low;
  }

  // The staging thread. A host-visible block costs the driver 2-4 ms to make
  // and about 1 ms to free, which on the recording thread drops frames.
  // At most one spare per device and kind is pending or being made.
  struct SpareRequest {
    VkDevice device = VK_NULL_HANDLE;
    bool device_local = false;
  };
  std::mutex staging_work_mutex;
  std::condition_variable staging_work_ready;
  std::condition_variable staging_work_idle;
  // A request stays queued until its block is pooled.
  std::vector<SpareRequest> spare_requests;
  std::vector<std::unique_ptr<StagingBlock>> staging_doomed;
  bool staging_working = false;
  bool staging_stopping = false;
  std::thread staging_thread;

  // Under staging_work_mutex.
  void WakeStagingThread() {
    if (!staging_thread.joinable()) {
      staging_thread = std::thread([this] { RunStagingThread(); });
    }
    staging_work_ready.notify_one();
  }

  void RequestSpare(VkDevice device, bool device_local) {
    const auto* dev = Find(device);
    if (dev && dev->track_gpu_reads) return;
    std::lock_guard<std::mutex> lock(staging_work_mutex);
    if (staging_stopping ||
        std::any_of(spare_requests.begin(), spare_requests.end(),
                    [&](const SpareRequest& request) {
                      return request.device == device &&
                             request.device_local == device_local;
                    })) {
      return;
    }
    spare_requests.push_back({device, device_local});
    WakeStagingThread();
  }

  void RunStagingThread() {
    std::unique_lock<std::mutex> lock(staging_work_mutex);
    for (;;) {
      staging_work_ready.wait(lock, [this] {
        return staging_stopping || !spare_requests.empty() ||
               !staging_doomed.empty();
      });
      if (!staging_doomed.empty()) {
        std::vector<std::unique_ptr<StagingBlock>> doomed;
        doomed.swap(staging_doomed);
        staging_working = true;
        lock.unlock();
        for (const auto& block : doomed) {
          TraceScope trace_scope(ActiveProfileTrace(), "etc2 staging destroy",
                                 "texture");
          if (const HostDevice* dev = Find(block->device); dev != nullptr) {
            DestroyStagingBlock(*dev, *block);
          }
        }
        lock.lock();
        staging_working = false;
      } else if (!staging_stopping) {
        const SpareRequest request = spare_requests.front();
        staging_working = true;
        lock.unlock();
        MakeSpare(request);
        lock.lock();
        spare_requests.erase(spare_requests.begin());
        staging_working = false;
      } else {
        spare_requests.clear();
        staging_work_idle.notify_all();
        return;
      }
      if (spare_requests.empty() && staging_doomed.empty()) {
        staging_work_idle.notify_all();
      }
    }
  }

  void MakeSpare(const SpareRequest& request) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (!StagingLow(request.device, request.device_local)) {
        return;
      }
    }
    const HostDevice* dev = Find(request.device);
    if (dev == nullptr) {
      return;
    }
    auto block = std::make_unique<StagingBlock>();
    {
      TraceScope trace_scope(ActiveProfileTrace(), "etc2 staging create ahead",
                             "texture");
      if (!CreateStagingBlock(*dev, staging_block_bytes, block.get(),
                              request.device_local)) {
        return;
      }
    }
    block->idle_since_ns = TraceClockNanos();
    AddStagingBlock(std::move(block), true);
  }

  void FinishStagingWork() {
    std::unique_lock<std::mutex> lock(staging_work_mutex);
    staging_work_idle.wait(lock, [this] {
      return spare_requests.empty() && staging_doomed.empty() &&
             !staging_working;
    });
  }

  // Frees what is queued first, so no block outlives the emulation.
  void StopStagingThread() {
    std::thread worker;
    {
      std::lock_guard<std::mutex> lock(staging_work_mutex);
      staging_stopping = true;
      staging_work_ready.notify_all();
      worker = std::move(staging_thread);
    }
    if (worker.joinable()) {
      worker.join();
    }
  }

  // Returns ranges to their blocks. A block with no ranges left starts over
  // from its front.
  void ReleaseStaging(const std::vector<Staging>& released) {
    const std::uint64_t now = TraceClockNanos();
    {
      std::lock_guard<std::mutex> lock(mutex);
      for (const Staging& staging : released) {
        staging.block->Release(staging.offset, staging.bytes);
        if (staging.block->live == 0) {
          staging.block->idle_since_ns = now;
        }
      }
    }
    TrimIdleStaging(now);
  }

  // Haswell returns every safe empty block inline. Other compact devices
  // queue excess empty blocks; ordinary devices retain delayed trimming.
  void TrimIdleStaging(std::uint64_t now) {
    std::vector<std::unique_ptr<StagingBlock>> immediate;
    std::vector<std::unique_ptr<StagingBlock>> doomed;
    bool normal_trimmed = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const VkDeviceSize idle_blocks = video_memory != 0 &&
          video_memory <= (VkDeviceSize{2} << 30) ? 2 : kIdleStagingBlocks;
      const VkDeviceSize idle_limit = idle_blocks * staging_block_bytes;
      VkDeviceSize idle_bytes = 0;
      VkDeviceSize compact_idle_bytes = 0;
      bool waiting = false;
      for (auto it = staging_blocks.begin(); it != staging_blocks.end();) {
        StagingBlock& block = **it;
        if (block.live != 0) {
          ++it;
          continue;
        }
        if (block.release_when_empty) {
          immediate.push_back(std::move(*it));
          it = staging_blocks.erase(it);
          continue;
        }
        auto& kept = block.compact_cache ? compact_idle_bytes : idle_bytes;
        const auto limit = block.compact_cache ? staging_block_bytes : idle_limit;
        if (block.capacity <= limit - kept) {
          kept += block.capacity;
          ++it;
          continue;
        }
        if (block.compact_cache || (!normal_trimmed &&
            now >= block.idle_since_ns &&
            now - block.idle_since_ns >= staging_idle_ns)) {
          normal_trimmed |= !block.compact_cache;
          doomed.push_back(std::move(*it));
          it = staging_blocks.erase(it);
          continue;
        }
        waiting = true;
        ++it;
      }
      staging_trim_due.store(waiting, std::memory_order_release);
    }
    for (const auto& block : immediate) {
      TraceScope trace_scope(ActiveProfileTrace(), "etc2 staging destroy",
                             "texture");
      if (const HostDevice* dev = Find(block->device); dev != nullptr) {
        DestroyStagingBlock(*dev, *block);
        InvalidateVideoFreeAfterRelease(block->device);
      }
    }
    if (doomed.empty()) {
      return;
    }
    if (background_staging) {
      std::lock_guard<std::mutex> lock(staging_work_mutex);
      if (!staging_stopping) {
        for (auto& block : doomed) staging_doomed.push_back(std::move(block));
        WakeStagingThread();
        return;
      }
    }
    for (const auto& block : doomed) {
      TraceScope trace_scope(ActiveProfileTrace(), "etc2 staging destroy",
                             "texture");
      if (const HostDevice* dev = Find(block->device); dev != nullptr) {
        DestroyStagingBlock(*dev, *block);
      }
    }
  }

  // Every recorded barrier looks its device up, so the last hit is cached per
  // thread instead of taking `devices_mutex`.
  const HostDevice* Find(VkDevice device) {
    struct Cache {
      const State* state = nullptr;
      std::uint64_t generation = 0;
      VkDevice device = VK_NULL_HANDLE;
      const HostDevice* found = nullptr;
    };
    thread_local Cache cache;
    const std::uint64_t generation =
        g_devices_generation.load(std::memory_order_acquire);
    if (cache.state == this && cache.device == device &&
        cache.generation == generation) {
      return cache.found;
    }
    const HostDevice* found = FindMutable(device);
    cache = {this, generation, device, found};
    return found;
  }

  HostDevice* FindMutable(VkDevice device) {
    std::lock_guard<std::mutex> lock(devices_mutex);
    for (const auto& candidate : devices) {
      if (candidate->device == device) {
        return candidate.get();
      }
    }
    return nullptr;
  }

  // Stages an upload for GPU decode or transcode. Each returned copy reads
  // one device-local staging range. Decoded uploads take one range or none;
  // transcoded images have no CPU path, so their regions are split across
  // ranges under the cap.
  template <typename Region>
  bool PlanGpuUpload(const HostDevice& dev, VkCommandBuffer command_buffer,
                     const ImageRecord& record, VkBuffer source,
                     VkImage destination, std::uint32_t count,
                     const Region* regions,
                     std::vector<GpuCopy<Region>>* copies,
                     bool keep_small_mips = true) {
    copies->clear();
    if (DecodesOnCpu(dev, record)) {
      return false;
    }
    std::vector<Region> split;
    if (record.transcoded) {
      if (regions == nullptr ||
          !SplitForStaging(record, count, regions, MaxGpuStagingBytes(),
                           &split)) {
        return false;
      }
      regions = split.data();
      count = static_cast<std::uint32_t>(split.size());
    }
    std::vector<PendingUpload> uploads;
    std::vector<Region> rewritten;
    VkDeviceSize ignored = 0;
    if (!PlanRegions(record, dev.device, source, destination, count, regions,
                     &rewritten, &uploads, &ignored)) {
      return false;
    }
    std::vector<GpuUpload> gpus;
    for (const PendingUpload& upload : uploads) {
      const VkDeviceSize block_bytes = EtcBlockBytes(upload.format);
      GpuUpload gpu;
      gpu.device = dev.device;
      gpu.source = source;
      gpu.source_offset = upload.source_offset;
      gpu.source_span = upload.source_span;
      gpu.job.format = upload.format;
      gpu.job.blocks_wide = (upload.width + 3) / 4;
      gpu.job.blocks_high = (upload.height + 3) / 4;
      gpu.job.layers = upload.layers;
      gpu.job.source_row_blocks =
          static_cast<std::uint32_t>(upload.source_row_stride / block_bytes);
      gpu.job.source_layer_blocks =
          static_cast<std::uint32_t>(upload.source_layer_stride / block_bytes);
      gpu.job.transcode = record.transcoded;
      gpus.push_back(gpu);
    }
    if (!StageGpuJobs(dev, command_buffer, destination, std::move(gpus),
                      rewritten, copies)) {
      return false;
    }
    // Small mips keep their blocks on the CPU, so a copy into an upscaled
    // image can be scaled (and encoded, for BC) from them.
    std::vector<PendingUpload> kept;
    for (const PendingUpload& upload : uploads) {
      // Blocks kept by an earlier CPU fallback are refreshed, not left stale.
      if (keep_small_mips &&
          (KeepsMipBlocks(dev, record, upload.mip_level) ||
           HasKeptBlocks(destination, upload.mip_level))) {
        PendingUpload keep = upload;
        keep.keep_only = true;
        keep.decoded = 0;
        keep.target_offset = 0;
        keep.target_bytes = 0;
        keep.target = nullptr;
        kept.push_back(keep);
      }
    }
    if (!kept.empty()) {
      std::lock_guard<std::mutex> lock(mutex);
      CommandRecord& command = commands[command_buffer];
      command.device = dev.device;
      command.AddUploads(kept);
      has_commands.store(true, std::memory_order_release);
    }
    return true;
  }

  // Ignores work still recorded in a command buffer; see BlocksWillBeKept.
  bool HasKeptBlocks(VkImage image, std::uint32_t mip) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = images.find(image);
    return found != images.end() && mip < found->second.blocks.size() &&
           found->second.blocks[mip] != nullptr;
  }

  // Whether `image` will hold whole kept blocks of `mip` when the work
  // recorded so far in `command_buffer` replays at submit. Another command
  // buffer submitted in between is not seen; a copy then logs no blocks.
  bool BlocksWillBeKept(VkCommandBuffer command_buffer, VkImage image,
                        std::uint32_t mip) {
    std::lock_guard<std::mutex> lock(mutex);
    return BlocksWillBeKeptLocked(command_buffer, image, mip,
                                  std::numeric_limits<std::uint64_t>::max(),
                                  0);
  }

  bool BlocksWillBeKeptLocked(VkCommandBuffer command_buffer, VkImage image,
                              std::uint32_t mip, std::uint64_t before,
                              unsigned depth) {
    const auto found = images.find(image);
    if (found == images.end() || depth > 4) {
      return false;
    }
    const ImageRecord& record = found->second;
    const std::size_t bytes =
        std::size_t{(std::max<std::uint32_t>(1, record.width >> mip) + 3) / 4} *
        ((std::max<std::uint32_t>(1, record.height >> mip) + 3) / 4) *
        EtcBlockBytes(record.format.etc_format);
    bool kept = mip < record.blocks.size() && record.blocks[mip] != nullptr &&
                record.blocks[mip]->size() == bytes;
    const auto command = commands.find(command_buffer);
    if (command == commands.end()) {
      return kept;
    }
    const std::vector<PendingUpload>& uploads = command->second.uploads;
    const std::vector<BlockCopy>& copies = command->second.block_copies;
    std::size_t next_upload = 0;
    std::size_t next_copy = 0;
    while (true) {
      const bool upload_next =
          next_upload < uploads.size() &&
          uploads[next_upload].order < before &&
          (next_copy >= copies.size() ||
           uploads[next_upload].order < copies[next_copy].order);
      if (upload_next) {
        const PendingUpload& upload = uploads[next_upload++];
        if (upload.image == image && upload.mip_level == mip &&
            !upload.top_level && upload.base_array_layer == 0) {
          if (upload.full_mip && upload.layers == 1) {
            kept = true;
          } else if (upload.layers != 1) {
            // StoreScaledUpload invalidates the single-layer cache.
            kept = false;
          }
        }
        continue;
      }
      if (next_copy >= copies.size() || copies[next_copy].order >= before) {
        break;
      }
      const BlockCopy& copy = copies[next_copy++];
      if (copy.keep != image || copy.keep_mip != mip) {
        continue;
      }
      const bool whole = copy.keep_x == 0 && copy.keep_y == 0 &&
                         copy.wide == copy.keep_blocks_wide &&
                         copy.high == copy.keep_blocks_high;
      kept = (whole || kept) &&
             BlocksWillBeKeptLocked(command_buffer, copy.image, copy.mip,
                                    copy.order, depth + 1);
    }
    return kept;
  }

  // A part upload into an upscaled mip whose blocks will be kept is widened
  // to the whole mip, so the filter sees the texels around it. Overrides are
  // matched on the region, so those records are not widened.
  template <typename Region>
  void WidenPartialUploads(VkCommandBuffer command_buffer,
                           const ImageRecord& record, VkImage destination,
                           std::vector<PendingUpload>* uploads,
                           std::vector<Region>* rewritten) {
    if (record.scale <= 1 || record.may_override) {
      return;
    }
    for (std::size_t index = 0; index < uploads->size(); ++index) {
      PendingUpload& upload = (*uploads)[index];
      if (upload.full_mip || upload.layers != 1 ||
          upload.base_array_layer != 0) {
        continue;
      }
      const std::uint32_t mip = upload.mip_level;
      const std::uint32_t wide = std::max<std::uint32_t>(1, record.width >> mip);
      const std::uint32_t high =
          std::max<std::uint32_t>(1, record.height >> mip);
      const bool filled_before = std::any_of(
          uploads->begin(), uploads->begin() + static_cast<std::ptrdiff_t>(index),
          [&](const PendingUpload& earlier) {
            return earlier.mip_level == mip && earlier.full_mip &&
                   earlier.layers == 1 && earlier.base_array_layer == 0;
          });
      if (!filled_before &&
          !BlocksWillBeKept(command_buffer, destination, mip)) {
        continue;
      }
      std::uint32_t texels = 0;
      std::uint32_t start = 0;
      std::uint32_t host_wide = 0;
      std::uint32_t host_high = 0;
      if (!ScaledAxis(record.width, record.scale, mip, 0, wide, &texels,
                      &start, &host_wide) ||
          !ScaledAxis(record.height, record.scale, mip, 0, high, &texels,
                      &start, &host_high)) {
        continue;
      }
      VkDeviceSize widened_bytes = 0;
      if (!detail::MulSize(host_wide, host_high, &widened_bytes) ||
          !detail::MulSize(widened_bytes, EtcDecodedTexelBytes(upload.format),
                           &widened_bytes)) continue;
      upload.widened = true;
      upload.source_width = wide;
      upload.source_height = high;
      upload.target_width = host_wide;
      upload.target_height = host_high;
      upload.target_bytes = widened_bytes;
      Region& region = (*rewritten)[index];
      region.imageOffset.x = 0;
      region.imageOffset.y = 0;
      region.imageExtent.width = host_wide;
      region.imageExtent.height = host_high;
    }
  }

  // Upscaled images: the CPU only copies ETC2 blocks to staging at submit;
  // the GPU decodes, scales, then encodes BC7 for a compressed image.
  template <typename Region>
  bool PlanScaledGpuUpload(const HostDevice& dev,
                           VkCommandBuffer command_buffer,
                           const ImageRecord& record, VkBuffer source,
                           VkImage destination, std::uint32_t count,
                           const Region* regions,
                           std::vector<GpuCopy<Region>>* copies) {
    copies->clear();
    std::vector<PendingUpload> uploads;
    std::vector<Region> rewritten;
    VkDeviceSize total = 0;
    if (dev.gpu == nullptr || !dev.gpu->CanScale() ||
        dev.copy_buffer == nullptr || record.may_override ||
        !PlanRegions(record, dev.device, source, destination, count, regions,
                     &rewritten, &uploads, &total)) {
      return false;
    }
    WidenPartialUploads(command_buffer, record, destination, &uploads,
                        &rewritten);
    // Every source fits the level-0 block grid, the largest it scales from.
    const std::uint32_t row_blocks = (record.width + 3) / 4;
    const std::uint32_t rows = (record.height + 3) / 4;
    total = 0;
    for (PendingUpload& upload : uploads) {
      upload.scale_row_blocks = row_blocks;
      upload.decoded = 0;
      upload.target_offset = total;
      upload.target_bytes = kEtc2ScaleHeaderBytes +
                            VkDeviceSize{row_blocks} * rows *
                                EtcBlockBytes(upload.format);
      total += (upload.target_bytes + 3) / 4 * 4;
    }
    Staging texels;
    if (!AcquireStaging(dev, total, &texels)) {
      return false;
    }
    std::vector<GpuUpload> gpus;
    for (PendingUpload& upload : uploads) {
      upload.target =
          texels.block->mapped + texels.offset + upload.target_offset;
      GpuUpload gpu = ScaleJob(dev.device, upload.format, row_blocks, rows,
                               upload.target_width, upload.target_height,
                               record.transcoded);
      gpu.source = texels.block->buffer;
      gpu.source_offset = texels.offset + upload.target_offset;
      gpu.source_span = upload.target_bytes;
      gpus.push_back(gpu);
    }
    if (!StageGpuJobs(dev, command_buffer, destination, std::move(gpus),
                      rewritten, copies)) {
      ReleaseStaging({texels});
      return false;
    }
    Record(command_buffer, std::move(uploads), texels);
    return true;
  }

  // Uploads into an upscaled image go to its own levels, then level 0 again
  // to each top level. `emit` records a copy of host regions from staging.
  template <typename Region, typename Emit>
  void UploadImage(const HostDevice& dev, VkCommandBuffer command_buffer,
                   const ImageRecord& record, VkBuffer source,
                   VkImage destination, VkImageLayout layout,
                   std::uint32_t count, const Region* regions, const Emit& emit) {
    if (regions == nullptr || count == 0 ||
        std::any_of(regions, regions + count, [&](const Region& region) {
          return !ValidUploadRegion(record, region);
        })) {
      LogFailure("invalid ETC2 upload mip, layer or extent");
      RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
      return;
    }
    if (record.top == 0) {
      UploadRecord(dev, command_buffer, record, source, destination, layout,
                   count, regions, emit);
      return;
    }
    UploadRecord(dev, command_buffer, NativeRecord(record), source,
                 destination, layout, count, regions, emit);
    std::vector<Region> level_zero;
    for (std::uint32_t index = 0; regions != nullptr && index < count;
         ++index) {
      if (regions[index].imageSubresource.mipLevel == 0) {
        level_zero.push_back(regions[index]);
      }
    }
    for (std::uint32_t level = 0; !level_zero.empty() && level < record.top;
         ++level) {
      UploadRecord(dev, command_buffer, TopRecord(record, level), source,
                   destination, layout,
                   static_cast<std::uint32_t>(level_zero.size()),
                   level_zero.data(), emit);
    }
  }

  template <typename Region, typename Emit>
  void UploadRecord(const HostDevice& dev, VkCommandBuffer command_buffer,
                    const ImageRecord& record, VkBuffer source,
                    VkImage destination, VkImageLayout layout,
                    std::uint32_t count, const Region* regions, const Emit& emit) {
    const auto record_copy = [&](VkBuffer staging, std::vector<Region> host) {
      ShiftUploadLevels(&host, record.mip_offset);
      emit(staging, host);
    };
    std::vector<GpuCopy<Region>> copies;
    if (PlanGpuUpload(dev, command_buffer, record, source, destination, count,
                      regions, &copies) ||
        (record.scale > 1 &&
         PlanScaledGpuUpload(dev, command_buffer, record, source, destination,
                             count, regions, &copies))) {
      for (const GpuCopy<Region>& copy : copies) {
        record_copy(copy.staging, copy.regions);
      }
      return;
    }
    if (record.transcoded) {
      LogFailure("skipped an upload into a compressed image");
      return;
    }
    std::vector<Region> rewritten;
    std::vector<PendingUpload> uploads;
    VkDeviceSize total = 0;
    Staging staging;
    if (!PlanRegions(record, dev.device, source, destination, count, regions,
                     &rewritten, &uploads, &total)) {
      LogFailure("skipped an upload with an unsupported region");
      RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
      return;
    }
    WidenPartialUploads(command_buffer, record, destination, &uploads,
                        &rewritten);
    std::vector<std::size_t> expanded;
    for (std::size_t i = 0; i < uploads.size(); ++i)
      if (uploads[i].widened) expanded.push_back(i);
    if (!expanded.empty() && !dev.pipeline_barrier) {
      RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
      return;
    }
    total = 0;
    for (std::size_t index = 0; index < uploads.size(); ++index) {
      // Transfer-only queues require 4-byte buffer offsets, including R16
      // regions whose clipped decoded size is not a multiple of four.
      const VkDeviceSize padding = (4 - total % 4) % 4;
      if (!detail::AddSize(total, padding, &total)) {
        LogFailure("CPU staging offset overflows");
        RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
        return;
      }
      uploads[index].target_offset = total;
      rewritten[index].bufferOffset = total;
      if (!detail::AddSize(total, uploads[index].target_bytes, &total)) {
        LogFailure("CPU staging size overflows");
        RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
        return;
      }
    }
    if (!AcquireStaging(dev, total, &staging)) {
      LogFailure("could not allocate a host-visible staging buffer");
      RecordPreparationError(dev.device, command_buffer,
                             VK_ERROR_OUT_OF_DEVICE_MEMORY);
      return;
    }
    for (PendingUpload& upload : uploads) {
      upload.target =
          staging.block->mapped + staging.offset + upload.target_offset;
    }
    for (Region& region : rewritten) {
      region.bufferOffset += staging.offset;
    }
    Record(command_buffer, std::move(uploads), staging);
    RecordHostWriteBarrier(dev, command_buffer);
    if (expanded.empty()) {
      record_copy(staging.block->buffer, std::move(rewritten));
      return;
    }
    static std::atomic<bool> expanded_ordering_logged{false};
    if (!expanded_ordering_logged.exchange(true, std::memory_order_relaxed))
      std::fprintf(stderr, "  [vulkan] ordering expanded CPU ETC2 mip writes\n");
    // The guest can write disjoint rectangles without a dependency. A
    // neighbour-aware CPU upscale expands a partial rectangle to its whole
    // host mip, so it can introduce overlapping reads/writes that the guest
    // could not have synchronized. Order only those expanded copies on
    // this queue, including adjacent ordinary writes. Keep the full-mip
    // filter and use the already-shifted host subresource in the dependency.
    ShiftUploadLevels(&rewritten, record.mip_offset);
    std::size_t first = 0;
    const auto emit_range = [&](std::size_t begin, std::size_t end) {
      if (begin == end) return;
      std::vector<Region> group(rewritten.begin() + begin,
                                rewritten.begin() + end);
      emit(staging.block->buffer, group);
    };
    for (auto index : expanded) {
      emit_range(first, index);
      const auto& sub = rewritten[index].imageSubresource;
      VkImageMemoryBarrier barrier{};
      barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
      barrier.oldLayout = barrier.newLayout = layout;
      barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex =
          VK_QUEUE_FAMILY_IGNORED;
      barrier.image = destination;
      barrier.subresourceRange = {sub.aspectMask, sub.mipLevel, 1,
                                  sub.baseArrayLayer, sub.layerCount};
      barrier.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      dev.pipeline_barrier(command_buffer, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
          VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
      emit_range(index, index + 1);
      barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
      barrier.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
      dev.pipeline_barrier(command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
          VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
      first = index + 1;
    }
    emit_range(first, rewritten.size());
  }

  // Transcoded jobs are grouped into device-local ranges under the cap.
  template <typename Region>
  bool StageGpuJobs(const HostDevice& dev, VkCommandBuffer command_buffer,
                    VkImage image, std::vector<GpuUpload> gpus,
                    const std::vector<Region>& rewritten,
                    std::vector<GpuCopy<Region>>* copies) {
    const auto align = [](VkDeviceSize bytes) {
      return (bytes + kStagingAlignment - 1) / kStagingAlignment *
             kStagingAlignment;
    };
    // Offsets are relative to the range of their group until it is staged.
    std::vector<std::vector<GpuUpload>> groups(1);
    std::vector<VkDeviceSize> totals(1, 0);
    copies->assign(1, {});
    for (std::size_t index = 0; index < gpus.size(); ++index) {
      GpuUpload& gpu = gpus[index];
      const VkDeviceSize entry_bytes =
          UsesBatch(gpu) ? align(3 * Etc2GpuDecoder::kJobEntryBytes) : 0;
      const VkDeviceSize need =
          align(gpu.source_span) +
          (gpu.decode ? align(Etc2GpuOutputBytes(gpu.decoding)) : 0) +
          align(Etc2GpuOutputBytes(gpu.job)) +
          (gpu.encode ? align(Etc2GpuOutputBytes(gpu.encoding)) : 0) +
          entry_bytes;
      if ((gpu.job.transcode || gpu.job.scale) && !groups.back().empty() &&
          totals.back() + need > MaxGpuStagingBytes()) {
        groups.emplace_back();
        totals.push_back(0);
        copies->emplace_back();
      }
      VkDeviceSize cursor = totals.back() + align(gpu.source_span);
      if (gpu.decode) {
        gpu.decoding.source_offset = totals.back() + kEtc2ScaleHeaderBytes;
        gpu.decoding.destination_offset = cursor;
        gpu.job.scale_texels_offset = cursor;
        cursor += align(Etc2GpuOutputBytes(gpu.decoding));
      }
      gpu.job.source_offset = totals.back();
      gpu.job.destination_offset = cursor;
      gpu.encoding.source_offset = gpu.job.destination_offset;
      gpu.encoding.destination_offset =
          gpu.job.destination_offset + align(Etc2GpuOutputBytes(gpu.job));
      gpu.entries = totals.back() + need - entry_bytes;
      totals.back() += need;
      const Etc2GpuJob& last = gpu.encode ? gpu.encoding : gpu.job;
      Region region = rewritten[index];
      region.bufferOffset = last.destination_offset;
      region.bufferRowLength = last.transcode || last.scale
                                   ? last.blocks_wide * 4
                                   : Etc2GpuRowTexels(last.blocks_wide);
      region.bufferImageHeight = last.blocks_high * 4;
      copies->back().regions.push_back(region);
      groups.back().push_back(gpu);
    }
    std::vector<Staging> staged;
    for (std::size_t group = 0; group < groups.size(); ++group) {
      Staging staging;
      if (!AcquireStaging(dev, totals[group], &staging, true)) {
        ReleaseStaging(staged);
        copies->clear();
        return false;
      }
      staged.push_back(staging);
      for (GpuUpload& gpu : groups[group]) {
        gpu.staging = staging.block->buffer;
        gpu.binding = staging.block->binding;
        gpu.job.source_offset += staging.offset;
        gpu.job.destination_offset += staging.offset;
        if (gpu.decode) {
          gpu.decoding.source_offset += staging.offset;
          gpu.decoding.destination_offset += staging.offset;
          gpu.job.scale_texels_offset += staging.offset;
        }
        gpu.encoding.source_offset += staging.offset;
        gpu.encoding.destination_offset += staging.offset;
        gpu.entries += staging.offset;
      }
      (*copies)[group].staging = staging.block->buffer;
      for (Region& region : (*copies)[group].regions) {
        region.bufferOffset += staging.offset;
      }
    }
    std::lock_guard<std::mutex> lock(mutex);
    const auto record = images.find(image);
    // Upscales are charged and encoded in full; only transcodes go fast.
    const bool fast = record != images.end() && record->second.fast_encode;
    double encode_ns = 0;
    double upscale_part = 0;
    const auto blocks = [](const Etc2GpuJob& job) {
      return static_cast<double>(job.blocks_wide) * job.blocks_high *
             job.layers;
    };
    for (std::vector<GpuUpload>& group : groups) {
      for (GpuUpload& gpu : group) {
        gpu.job.fast = fast;
        if (encode_budget && gpu.encode) {
          const double cost = blocks(gpu.encoding) * dev.speed.upscale_ns;
          encode_ns += cost;
          upscale_part += cost;
        } else if (encode_budget && gpu.job.transcode) {
          encode_ns += blocks(gpu.job) * (fast ? dev.speed.fast_transcode_ns
                                               : dev.speed.transcode_ns);
        }
      }
    }
    if (encode_ns > 0 && encode_budget) {
      // Re-uploads too: only the first is prepaid at creation.
      double prepaid = 0;
      if (record != images.end()) {
        prepaid = std::min(record->second.prepaid_ns, encode_ns);
        record->second.prepaid_ns -= prepaid;
      }
      dev.budget.Charge(encode_ns - prepaid, TraceClockNanos());
      dev.stats.estimated_ns += encode_ns;
      dev.stats.upscale_ns += upscale_part;
    }
    CommandRecord& command = commands[command_buffer];
    command.device = dev.device;
    for (const std::vector<GpuUpload>& group : groups) {
      command.gpu_uploads.insert(command.gpu_uploads.end(), group.begin(),
                                 group.end());
    }
    command.staging.insert(command.staging.end(), staged.begin(),
                           staged.end());
    has_commands.store(true, std::memory_order_release);
    return true;
  }

  VkCommandBuffer RecordDecodeCommands(const HostDevice& dev,
                                       std::uint32_t family,
                                       const std::vector<GpuUpload>& uploads,
                                       VkResult& status) {
    std::lock_guard<std::mutex> lock(pool_mutex);
    VkCommandPool& pool = pools[{dev.device, family}];
    if (pool == VK_NULL_HANDLE) {
      VkCommandPoolCreateInfo pool_info{};
      pool_info.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
      pool_info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
      pool_info.queueFamilyIndex = family;
      status = dev.create_command_pool(dev.device, &pool_info, nullptr, &pool);
      if (status != VK_SUCCESS) {
        pool = VK_NULL_HANDLE;
        return VK_NULL_HANDLE;
      }
    }
    VkCommandBufferAllocateInfo allocate{};
    allocate.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
    allocate.commandPool = pool;
    allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocate.commandBufferCount = 1;
    VkCommandBuffer command_buffer = VK_NULL_HANDLE;
    status = dev.allocate_command_buffers(dev.device, &allocate, &command_buffer);
    if (status != VK_SUCCESS) {
      return VK_NULL_HANDLE;
    }
    VkCommandBufferBeginInfo begin{};
    begin.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
    status = dev.begin_command_buffer(command_buffer, &begin);
    bool ok = status == VK_SUCCESS;
    const auto barrier = [&](VkPipelineStageFlags source_stage,
                             VkAccessFlags source_access,
                             VkPipelineStageFlags destination_stage,
                             VkAccessFlags destination_access) {
      VkMemoryBarrier memory{};
      memory.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
      memory.srcAccessMask = source_access;
      memory.dstAccessMask = destination_access;
      dev.pipeline_barrier(command_buffer, source_stage, destination_stage, 0, 1,
                           &memory, 0, nullptr, 0, nullptr);
    };
    constexpr VkPipelineStageFlags kStages =
        VK_PIPELINE_STAGE_TRANSFER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
    if (ok) {
      // Host writes cover texels the CPU upscaled for an encode.
      barrier(kStages | VK_PIPELINE_STAGE_HOST_BIT,
              VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                  VK_ACCESS_HOST_WRITE_BIT,
              kStages,
              VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT |
                  VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT);
      for (const GpuUpload& upload : uploads) {
        const VkBufferCopy copy{upload.source_offset, upload.job.source_offset,
                                upload.source_span};
        dev.copy_buffer(command_buffer, upload.source, upload.staging, 1, &copy);
      }
      // After every copy: interleaved with them, the writes cost about 1 us
      // each.
      for (const GpuUpload& upload : uploads) {
        const Etc2GpuJob entries[3] = {upload.decoding, upload.job,
                                       upload.encoding};
        if (UsesBatch(upload)) {
          ok = ok && dev.gpu->RecordJobEntries(command_buffer, upload.staging,
                                               upload.entries, entries, 3);
        }
      }
      barrier(VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT,
              VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
      // Small jobs share dispatches, by staging block; see RecordBatch.
      const auto record_phase = [&](std::size_t phase) {
        struct Batch {
          Etc2GpuBinding binding;
          std::vector<Etc2GpuJob> jobs;
          std::vector<VkDeviceSize> entries;
        };
        std::vector<Batch> batches;
        for (const GpuUpload& upload : uploads) {
          const Etc2GpuJob* job =
              phase == 0   ? (upload.decode ? &upload.decoding : nullptr)
              : phase == 1 ? &upload.job
                           : (upload.encode ? &upload.encoding : nullptr);
          if (job == nullptr) {
            continue;
          }
          if (!Etc2GpuDecoder::Batchable(*job)) {
            ok = ok && dev.gpu->Record(command_buffer, upload.binding, job, 1);
            continue;
          }
          auto batch = std::find_if(
              batches.begin(), batches.end(), [&](const Batch& candidate) {
                return candidate.binding.set == upload.binding.set;
              });
          if (batch == batches.end()) {
            batch = batches.insert(batches.end(), Batch{upload.binding, {}, {}});
          }
          batch->jobs.push_back(*job);
          batch->entries.push_back(upload.entries +
                                   phase * Etc2GpuDecoder::kJobEntryBytes);
        }
        for (const Batch& batch : batches) {
          ok = ok && dev.gpu->RecordBatch(command_buffer, batch.binding,
                                          batch.jobs.data(),
                                          batch.entries.data(),
                                          batch.jobs.size());
        }
      };
      record_phase(0);
      if (std::any_of(uploads.begin(), uploads.end(),
                      [](const GpuUpload& upload) { return upload.decode; })) {
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
      }
      record_phase(1);
      if (std::any_of(uploads.begin(), uploads.end(),
                      [](const GpuUpload& upload) { return upload.encode; })) {
        barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
                VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
        record_phase(2);
      }
      barrier(VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_ACCESS_SHADER_WRITE_BIT,
              VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT);
      status = dev.end_command_buffer(command_buffer);
      ok = status == VK_SUCCESS && ok;
    }
    if (!ok) {
      dev.free_command_buffers(dev.device, pool, 1, &command_buffer);
      // A local recording/validation failure cannot safely be submitted.
      if (status == VK_SUCCESS) status = VK_ERROR_UNKNOWN;
      return VK_NULL_HANDLE;
    }
    return command_buffer;
  }

  // The caller holds mutex across both GPU collection and CPU gathering.
  // A miss here skips the second traversal, including unrelated submissions
  // while a different thread still owns staged texture uploads.
  bool CollectGpuDecodesLocked(
      const VkCommandBuffer* command_buffers, std::uint32_t count,
      VkQueue queue, std::vector<VkCommandBuffer>& out, VkResult& status) {
    bool cpu_work = false;
    ChromeTraceWriter* const trace = ActiveProfileTrace();
    const std::uint64_t start_ns = trace != nullptr ? TraceClockNanos() : 0;
    std::int64_t uploads = 0;
    std::int64_t compressed_bytes = 0;
    std::int64_t decoded_bytes = 0;
    std::int64_t recorded_buffers = 0;
    auto* counters = telemetry::AdapterCounters();
    const bool dev_record = counters && counters->active.load(std::memory_order_relaxed);
    const auto queue_record = queue_families.find(queue);
    const auto add = [&](CommandRecord& record) {
      if (record.preparation_error != VK_SUCCESS) {
        status = record.preparation_error;
        return;
      }
      cpu_work |= !record.uploads.empty() || !record.block_copies.empty();
      if (record.gpu_uploads.empty()) return;
      if (queue_record == queue_families.end() ||
          queue_record->second.device != record.device) {
        LogFailure("GPU-decoded upload submitted to an unknown or mismatched queue");
        status = VK_ERROR_UNKNOWN;
        return;
      }
      if (trace != nullptr || dev_record) {
        for (const GpuUpload& upload : record.gpu_uploads) {
          ++uploads;
          compressed_bytes += static_cast<std::int64_t>(upload.source_span);
          decoded_bytes += static_cast<std::int64_t>(Etc2GpuOutputBytes(upload.job));
        }
      }
      const std::uint32_t family = queue_record->second.family;
      for (const DecodeCommands& recorded : record.decode_commands) {
        if (recorded.family == family) {
          out.push_back(recorded.buffer);
          return;
        }
      }
      ++recorded_buffers;
      const VkDevice device = record.gpu_uploads.front().device;
      const HostDevice* dev = Find(device);
      if (dev == nullptr || dev->gpu == nullptr) {
        status = VK_ERROR_UNKNOWN;
        return;
      }
      const VkCommandBuffer recorded = RecordDecodeCommands(
          *dev, family, record.gpu_uploads, status);
      if (recorded == VK_NULL_HANDLE) {
        LogFailure("could not record the GPU decode commands");
        return;
      }
      record.decode_commands.push_back({device, family, recorded});
      out.push_back(recorded);
    };
    for (std::uint32_t index = 0; index < count; ++index) {
      const auto record = commands.find(command_buffers[index]);
      if (record == commands.end()) continue;
      add(record->second);
      if (status != VK_SUCCESS) return false;
      for (VkCommandBuffer secondary : record->second.secondaries) {
        const auto child = commands.find(secondary);
        if (child != commands.end()) add(child->second);
        if (status != VK_SUCCESS) return false;
      }
    }
    if (dev_record && uploads > 0) {
      counters->gpu_upload_attempts.fetch_add(uploads, std::memory_order_relaxed);
      counters->gpu_source_span_bytes.fetch_add(compressed_bytes, std::memory_order_relaxed);
      counters->gpu_output_bytes.fetch_add(decoded_bytes, std::memory_order_relaxed);
      counters->gpu_command_record_attempts.fetch_add(recorded_buffers, std::memory_order_relaxed);
    }
    if (trace != nullptr && uploads > 0) {
      trace->Slice("etc2 gpu decode", "texture", start_ns, TraceClockNanos(),
                   {{"uploads", uploads},
                    {"compressed_bytes", compressed_bytes},
                    {"decoded_bytes", decoded_bytes},
                    {"recorded", recorded_buffers}});
    }
    return cpu_work;
  }

  void FreeDecodeCommands(const std::vector<DecodeCommands>& doomed) {
    if (doomed.empty()) {
      return;
    }
    std::lock_guard<std::mutex> lock(pool_mutex);
    for (const DecodeCommands& decode : doomed) {
      const HostDevice* dev = Find(decode.device);
      const auto pool = pools.find({decode.device, decode.family});
      if (dev != nullptr && pool != pools.end() &&
          dev->free_command_buffers != nullptr) {
        dev->free_command_buffers(dev->device, pool->second, 1,
                                  &decode.buffer);
      }
    }
  }

  bool RedirectImageCopy(const HostDevice& dev, VkCommandBuffer command_buffer,
                         VkImage source, VkImageLayout source_layout,
                         VkImage destination,
                         VkImageLayout destination_layout, std::uint32_t count,
                         const VkImageCopy* regions,
                         const VkCopyImageInfo2* modern = nullptr);

  // RedirectImageCopy for records already looked up. Returns false when the
  // copy can pass through with each side's mip_offset added.
  bool RedirectRecords(const HostDevice& dev, VkCommandBuffer command_buffer,
                       VkImage source, VkImageLayout source_layout,
                       const ImageRecord& source_record, bool source_found,
                       VkImage destination, VkImageLayout destination_layout,
                       const ImageRecord& destination_record,
                       bool destination_found, std::uint32_t count,
                       const VkImageCopy* regions);

  void CopyTopImageRegions(const HostDevice& dev,
                           VkCommandBuffer command_buffer, VkImage source,
                           VkImageLayout source_layout,
                           const ImageRecord& source_record, bool source_found,
                           VkImage destination,
                           VkImageLayout destination_layout,
                           const ImageRecord& destination_record,
                           bool destination_found, std::uint32_t count,
                           const VkImageCopy* regions);

  void TranscodeCopy(const HostDevice& dev, VkCommandBuffer command_buffer,
                     VkImage source_image, const ImageRecord& source,
                     VkImage destination,
                     const ImageRecord& destination_record,
                     VkImageLayout destination_layout, std::uint32_t count,
                     const VkImageCopy* regions);

  bool ScaledTranscodeCopy(const HostDevice& dev,
                           VkCommandBuffer command_buffer,
                           VkImage source_image, const ImageRecord& source,
                           VkImage destination,
                           const ImageRecord& destination_record,
                           VkImageLayout destination_layout,
                           std::uint32_t count, const VkImageCopy* regions);

  bool CopyScaledBlocks(const HostDevice& dev, VkCommandBuffer command_buffer,
                        VkImage source, VkImageLayout source_layout,
                        const ImageRecord& source_record, VkImage destination,
                        VkImageLayout destination_layout,
                        const ImageRecord& destination_record,
                        std::uint32_t count, const VkImageCopy* regions);

  bool LookupImage(const HostDevice& dev, VkImage image,
                   ImageRecord* record) {
    if (!dev.emulated) {
      return false;
    }
    std::lock_guard<std::mutex> lock(mutex);
    const auto found = images.find(image);
    if (found == images.end() || found->second.device != dev.device) {
      return false;
    }
    *record = found->second;
    return true;
  }

  template <typename Region>
  bool ReadbackFits(VkDevice device, VkImage source, VkBuffer destination,
                    std::uint32_t count, const Region* regions) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto image = images.find(source);
    const auto buffer = buffer_sizes.find(destination);
    if (image == images.end() || image->second.device != device) {
      return true;
    }
    if (count == 0 || regions == nullptr) return false;
    const bool buffer_known =
        buffer != buffer_sizes.end() && buffer->second.device == device;
    const auto& record = image->second;
    const VkDeviceSize block = record.transcoded ? 4 : 1;
    const VkDeviceSize bytes = record.transcoded
        ? BcBlockBytes(BcFormatFor(record.format.etc_format))
        : EtcDecodedTexelBytes(record.format.etc_format);
    for (std::uint32_t index = 0; index < count; ++index) {
      const auto& region = regions[index];
      if (!ValidReadbackRegion(record, region)) return false;
      if (!buffer_known) continue;
      const auto& sub = region.imageSubresource;
      const auto layers = sub.layerCount == VK_REMAINING_ARRAY_LAYERS
          ? record.array_layers - sub.baseArrayLayer : sub.layerCount;
      VkDeviceSize span = 0;
      if (!detail::HostImageCopySpan(
              region.imageExtent, layers,
              region.bufferRowLength, region.bufferImageHeight, block, bytes,
              &span) ||
          region.bufferOffset > buffer->second.size ||
          span > buffer->second.size - region.bufferOffset) {
        return false;
      }
    }
    return true;
  }

  void RecordPreparationError(VkDevice device, VkCommandBuffer command_buffer,
                              VkResult error) {
    std::lock_guard<std::mutex> lock(mutex);
    CommandRecord& record = commands[command_buffer];
    record.device = device;
    if (record.preparation_error == VK_SUCCESS) record.preparation_error = error;
    has_commands.store(true, std::memory_order_release);
  }

  void Record(VkCommandBuffer command_buffer,
              std::vector<PendingUpload> uploads, const Staging& staging) {
    std::lock_guard<std::mutex> lock(mutex);
    CommandRecord& record = commands[command_buffer];
    record.device = staging.block->device;
    record.AddUploads(uploads);
    record.staging.push_back(staging);
    has_commands.store(true, std::memory_order_release);
  }

  // Opt-in pressure sampling is serialized with synchronous CPU preparation.
  const bool adaptive_workers = [] {
    const char* enabled = std::getenv("AYAZ_ADAPTIVE_TEXTURE_WORKERS");
    return enabled && std::strcmp(enabled, "1") == 0 &&
           ParseTextureWorkers(std::getenv("AYAZ_TEXTURE_WORKERS")) == 0;
  }();
  TexturePressureBudget pressure_budget;
  std::atomic<unsigned> pressure_worker_limit{0};
  std::uint64_t last_pressure_ns = 0;

  unsigned DecodeWorkerCount() const {
    if (!adaptive_workers) return ConfiguredDecodeWorkerCount();
    const unsigned limit = pressure_worker_limit.load(std::memory_order_relaxed);
    return limit != 0 ? limit : ConfiguredDecodeWorkerCount();
  }

  void RefreshWorkerPressure() {
    if (!adaptive_workers) return;
    const auto now = TraceClockNanos();
    if (last_pressure_ns != 0 && now - last_pressure_ns < 1000000000ULL) return;
    last_pressure_ns = now;
    int pressure = -1;
#if defined(__linux__)
    if (FILE* file = std::fopen("/proc/pressure/cpu", "r")) {
      char line[256];
      if (std::fgets(line, sizeof(line), file)) pressure = CpuPressurePercent(line);
      std::fclose(file);
    }
#endif
    const unsigned limit =
        pressure_budget.Update(ConfiguredDecodeWorkerCount(), pressure);
    pressure_worker_limit.store(limit, std::memory_order_relaxed);
  }

  void DecodeAndEmit(const std::vector<PendingUpload>& uploads,
                     const std::uint8_t* source_base, std::uint8_t* decoded_base,
                     const std::vector<BlockCopy>& block_copies) {
    profile::Scope texture(profile::Area::Texture);
    auto* counters = telemetry::AdapterCounters();
    telemetry::Timer<telemetry::Metric::Decode, 1> telemetry_decode(counters);
    if (counters && counters->active.load(std::memory_order_relaxed)) {
      std::uint64_t compressed = 0, decoded = 0;
      for (const auto& upload : uploads) {
        compressed += upload.compressed;
        decoded += upload.decoded;
      }
      counters->texture_uploads.fetch_add(uploads.size(), std::memory_order_relaxed);
      counters->compressed_bytes.fetch_add(compressed, std::memory_order_relaxed);
      counters->decoded_bytes.fetch_add(decoded, std::memory_order_relaxed);
    }
    std::vector<EtcDecodeJob> jobs;
    jobs.reserve(uploads.size());
    std::vector<EmitJob> emit_jobs;
    emit_jobs.reserve(uploads.size());
    VkDeviceSize compressed_offset = 0;
    VkDeviceSize decoded_offset = 0;
    for (const PendingUpload& upload : uploads) {
      const std::uint8_t* source = source_base + compressed_offset;
      std::uint8_t* decoded = decoded_base + decoded_offset;
      const VkDeviceSize compressed_layer = upload.compressed / upload.layers;
      const VkDeviceSize decoded_layer = upload.decoded / upload.layers;
      // A widened upload decodes its whole mip when emitted; only an
      // override dump still reads the region.
      const bool decodes = upload.scale_row_blocks == 0 && !upload.keep_only &&
                           !(upload.widened && !overrides.enabled());
      EmitJob emit;
      emit.upload = &upload;
      emit.compressed = source;
      emit.decoded = decoded;
      // Consecutive synthetic top levels normally consume the same level 0.
      // Compare the packed snapshot, not a mutable buffer handle. Never reuse
      // across submits, partial updates, overrides, layers or format changes.
      if (decodes && upload.top_level && upload.full_mip && !upload.widened &&
          upload.layers == 1 && !overrides.enabled() && !emit_jobs.empty()) {
        const EmitJob& prior = emit_jobs.back();
        const PendingUpload& from = *prior.upload;
        if (!from.keep_only && from.scale_row_blocks == 0 && !from.widened &&
            from.full_mip && from.layers == 1 && from.image == upload.image &&
            from.mip_level == 0 && from.format == upload.format &&
            from.width == upload.width && from.height == upload.height &&
            from.decoded == upload.decoded && from.compressed == upload.compressed &&
            std::memcmp(prior.compressed, source, upload.compressed) == 0) {
          emit.decoded = prior.decoded;
        }
      }
      const bool needs_decode = decodes && emit.decoded == decoded;
      emit_jobs.push_back(std::move(emit));
      for (std::uint32_t layer = 0; needs_decode && layer < upload.layers;
           ++layer) {
        EtcDecodeJob job;
        job.format = upload.format;
        job.source = source + layer * compressed_layer;
        job.source_bytes = compressed_layer;
        job.width = upload.width;
        job.height = upload.height;
        job.destination = decoded + layer * decoded_layer;
        job.destination_bytes = decoded_layer;
        jobs.push_back(job);
      }
      compressed_offset += upload.compressed;
      decoded_offset += upload.decoded;
      if (!upload.keep_only && ShouldLog(&g_decode_logs, 4)) {
        std::fprintf(stderr, "  [vulkan] ETC2 upload decoded %ux%u layers=%u\n",
                     upload.width, upload.height, upload.layers);
      }
    }
    DecodeEtcJobs(jobs.data(), jobs.size(), DecodeWorkerCount());
    for (const EtcDecodeJob& job : jobs) {
      if (!job.ok) {
        LogFailure("could not decode an upload layer");
      }
    }
    // Uploads emit across the workers in runs. A run never holds two writers
    // of one mip's kept blocks, or a writer and a reader, and a copy that
    // touches a mip the run writes waits for it.
    const auto by_order = [](const auto& a, const auto& b) {
      return a.order < b.order;
    };
    const auto earlier = [&](const EmitJob& a, const EmitJob& b) {
      return by_order(*a.upload, *b.upload);
    };
    if (!std::is_sorted(emit_jobs.begin(), emit_jobs.end(), earlier)) {
      std::stable_sort(emit_jobs.begin(), emit_jobs.end(), earlier);
    }
    // Level 0 picks the override its image's other mips are resampled from,
    // so every level 0 of the submit picks first, as when one batch emitted
    // them all ahead of the rest; runs could otherwise reorder them.
    if (overrides.enabled()) {
      PickOverrides(&emit_jobs);
    }
    std::vector<const BlockCopy*> copies;
    copies.reserve(block_copies.size());
    for (const BlockCopy& copy : block_copies) {
      copies.push_back(&copy);
    }
    std::stable_sort(copies.begin(), copies.end(),
                     [&](const BlockCopy* a, const BlockCopy* b) {
                       return by_order(*a, *b);
                     });
    using MipKey = std::pair<VkImage, std::uint32_t>;
    std::vector<EmitJob> run;
    std::set<MipKey> run_writes;
    std::set<MipKey> run_reads;
    detail::Etc2StagingWriteRun run_targets;
    const auto flush = [&]() {
      EmitBatch(std::move(run), DecodeWorkerCount());
      run.clear();
      run_writes.clear();
      run_reads.clear();
      run_targets.Clear();
    };
    // Every upload but a top level's stores or patches kept blocks; a
    // widened one also reads them.
    const auto add = [&](const EmitJob& job) {
      const PendingUpload& upload = *job.upload;
      const MipKey key{upload.image, upload.mip_level};
      const bool writes = !upload.top_level;
      const bool reads = upload.widened;
      // Top-level uploads do not write kept blocks, but replaying one can
      // still alias its staging destination. Never hand identical targets
      // to separate emit workers in the same run.
      const void* target = upload.keep_only ? nullptr : upload.target;
      if ((writes && (run_writes.count(key) != 0 ||
                      run_reads.count(key) != 0)) ||
          (reads && run_writes.count(key) != 0) ||
          run_targets.Contains(target)) {
        flush();
      }
      run_targets.Add(target);
      if (writes) {
        run_writes.insert(key);
      }
      if (reads) {
        run_reads.insert(key);
      }
      run.push_back(job);
    };
    std::size_t next = 0;
    for (const BlockCopy* copy : copies) {
      while (next < emit_jobs.size() &&
             emit_jobs[next].upload->order < copy->order) {
        add(emit_jobs[next++]);
      }
      const MipKey read{copy->image, copy->mip};
      const MipKey write{copy->keep, copy->keep_mip};
      if (run_writes.count(read) != 0 || run_writes.count(write) != 0 ||
          run_reads.count(write) != 0) {
        flush();
      }
      FillBlockCopy(*copy);
    }
    while (next < emit_jobs.size()) {
      add(emit_jobs[next++]);
    }
    flush();
  }

  // Writes `region` (copy.wide x copy.high blocks, or null when unknown) into
  // the destination's kept blocks. A region that covers only part of the mip
  // patches the kept blocks, and drops them when there are none to patch, so
  // no later copy reads stale texels.
  // A whole-mip `region` is moved into the kept entry.
  void KeepBlocks(const BlockCopy& copy, std::vector<std::uint8_t>* region) {
    if (copy.keep == VK_NULL_HANDLE) {
      return;
    }
    const std::size_t row_bytes = std::size_t{copy.wide} * copy.block_bytes;
    const std::size_t mip_bytes = std::size_t{copy.keep_blocks_wide} *
                                  copy.keep_blocks_high * copy.block_bytes;
    const bool fits = copy.keep_x + copy.wide <= copy.keep_blocks_wide &&
                      copy.keep_y + copy.high <= copy.keep_blocks_high;
    const bool whole = fits && copy.keep_x == 0 && copy.keep_y == 0 &&
                       copy.wide == copy.keep_blocks_wide &&
                       copy.high == copy.keep_blocks_high;
    std::lock_guard<std::mutex> lock(mutex);
    const auto record = images.find(copy.keep);
    if (record == images.end()) {
      return;
    }
    auto& mips = record->second.blocks;
    if (mips.size() <= copy.keep_mip) {
      mips.resize(copy.keep_mip + 1);
    }
    std::shared_ptr<const std::vector<std::uint8_t>>& kept = mips[copy.keep_mip];
    if (region == nullptr || !fits) {
      kept = nullptr;
    } else if (whole) {
      kept = std::make_shared<const std::vector<std::uint8_t>>(
          std::move(*region));
    } else if (kept != nullptr && kept->size() == mip_bytes) {
      auto patched = std::make_shared<std::vector<std::uint8_t>>(*kept);
      for (std::uint32_t row = 0; row < copy.high; ++row) {
        std::memcpy(patched->data() +
                        (std::size_t{copy.keep_y + row} * copy.keep_blocks_wide +
                         copy.keep_x) *
                            copy.block_bytes,
                    region->data() + row * row_bytes, row_bytes);
      }
      kept = std::move(patched);
    } else {
      kept = nullptr;
    }
  }

  // Names the source of a copy written black, so a reporter's log shows
  // which textures lack kept blocks.
  void LogMissingSource(const BlockCopy& copy, const ImageRecord* source,
                        bool has_blocks) {
    if (!CountFailure("copied into a compressed image without its source")) {
      return;
    }
    if (source == nullptr) {
      std::fprintf(stderr,
                   "  [vulkan] ETC2 emulation: copied into a compressed image "
                   "without its source: %s\n",
                   copy.image == VK_NULL_HANDLE ? "a layer other than 0"
                                                : "unknown image");
      return;
    }
    const char* reason = has_blocks ? "region outside them" : "no kept blocks";
    std::fprintf(stderr,
                 "  [vulkan] ETC2 emulation: copied into a compressed image "
                 "without its source: %ux%u %s mip %u, %s\n",
                 source->width, source->height,
                 source->scale > 1
                     ? (source->transcoded ? "upscaled BC" : "upscaled RGBA8")
                     : (source->transcoded ? "BC" : "RGBA8"),
                 copy.mip, reason);
  }

  // Collected primary first, then its secondaries, so they run by order.
  void FillBlockCopies(const std::vector<BlockCopy>& block_copies) {
    std::vector<const BlockCopy*> ordered;
    ordered.reserve(block_copies.size());
    for (const BlockCopy& copy : block_copies) {
      ordered.push_back(&copy);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const BlockCopy* a, const BlockCopy* b) {
                       return a->order < b->order;
                     });
    for (const BlockCopy* copy : ordered) {
      FillBlockCopy(*copy);
    }
  }

  void FillBlockCopy(const BlockCopy& copy) {
    const std::size_t row_bytes = std::size_t{copy.wide} * copy.block_bytes;
    std::uint8_t* const target =
        copy.target == nullptr
            ? nullptr
            : copy.target + (copy.scale_header ? kEtc2ScaleHeaderBytes : 0);
    if (copy.scale_header && copy.target != nullptr) {
      const std::uint32_t header[4] = {copy.texels_wide, copy.texels_high,
                                       copy.wide * 4, 0};
      std::memcpy(copy.target, header, sizeof(header));
    }
    std::shared_ptr<const std::vector<std::uint8_t>> blocks;
    ImageRecord source;
    bool found = false;
    {
      std::lock_guard<std::mutex> lock(mutex);
      const auto record = images.find(copy.image);
      if (record != images.end()) {
        found = true;
        // Only what the log names; the blocks and override stay behind.
        source.width = record->second.width;
        source.height = record->second.height;
        source.scale = record->second.scale;
        source.transcoded = record->second.transcoded;
        if (copy.mip < record->second.blocks.size()) {
          blocks = record->second.blocks[copy.mip];
        }
      }
    }
    if (blocks == nullptr || copy.x + copy.wide > copy.mip_blocks_wide ||
        copy.y + copy.high > copy.mip_blocks_high ||
        blocks->size() < std::size_t{copy.mip_blocks_wide} *
                             copy.mip_blocks_high * copy.block_bytes) {
      if (target != nullptr) {
        LogMissingSource(copy, found ? &source : nullptr, blocks != nullptr);
        std::memset(target, 0, row_bytes * copy.high);
      }
      KeepBlocks(copy, nullptr);
      return;
    }
    std::vector<std::uint8_t> region(row_bytes * copy.high);
    for (std::uint32_t row = 0; row < copy.high; ++row) {
      std::memcpy(region.data() + row * row_bytes,
                  blocks->data() +
                      (std::size_t{copy.y + row} * copy.mip_blocks_wide +
                       copy.x) *
                          copy.block_bytes,
                  row_bytes);
    }
    if (target != nullptr) {
      std::memcpy(target, region.data(), region.size());
    }
    KeepBlocks(copy, &region);
  }


};

VulkanEtc2Emulation::VulkanEtc2Emulation(VkDeviceSize staging_block_bytes,
                                         std::uint64_t staging_idle_ns,
                                         bool background_staging)
    : state_(new State(staging_block_bytes, staging_idle_ns,
                       background_staging)) {}

VulkanEtc2Emulation::~VulkanEtc2Emulation() {
  state_->StopStagingThread();
  delete state_;
}

void VulkanEtc2Emulation::FinishStagingWork() { state_->FinishStagingWork(); }

bool VulkanEtc2Emulation::PhysicalDeviceNeedsEmulation(
    VkPhysicalDevice physical_device, PFN_vkGetPhysicalDeviceFeatures host) {
  if (EmulationDisabledByEnvironment() || host == nullptr ||
      physical_device == VK_NULL_HANDLE) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto found = state_->physical_devices.find(physical_device);
    if (found != state_->physical_devices.end()) {
      return found->second;
    }
  }
  VkPhysicalDeviceFeatures features{};
  host(physical_device, &features);
  const bool needed = features.textureCompressionETC2 != VK_TRUE;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->physical_devices[physical_device] = needed;
  return needed;
}

void VulkanEtc2Emulation::RegisterDevice(
    VkDevice device, VkPhysicalDevice physical_device, bool emulated,
    const VkPhysicalDeviceMemoryProperties& memory,
    PFN_vkGetDeviceProcAddr get_device_proc_addr, bool /*legacy_timeline*/,
    bool bc_textures, bool bc_fallback, bool decode_wave32,
    bool track_gpu_reads, bool haswell_adaptive_upscale) {
  if (device == VK_NULL_HANDLE || get_device_proc_addr == nullptr) {
    return;
  }
  auto dev = std::make_unique<HostDevice>();
  const auto get = get_device_proc_addr;
  dev->device = device;
  dev->physical_device = physical_device;
  dev->emulated = emulated;
  dev->track_gpu_reads = emulated && track_gpu_reads;
  dev->haswell_adaptive_upscale = emulated && haswell_adaptive_upscale;
  dev->decode_wave32 = emulated && decode_wave32;
  dev->bc_textures = emulated && bc_textures;
  dev->bc_fallback = emulated && !bc_textures && bc_fallback;
  dev->memory = memory;
  if (emulated) {
    VkDeviceSize video_memory = 0;
    std::uint32_t video_heap = VK_MAX_MEMORY_HEAPS;
    for (std::uint32_t heap = 0;
         heap < memory.memoryHeapCount && heap < VK_MAX_MEMORY_HEAPS; ++heap) {
      if ((memory.memoryHeaps[heap].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) !=
              0 &&
          memory.memoryHeaps[heap].size > video_memory) {
        video_memory = memory.memoryHeaps[heap].size;
        video_heap = heap;
      }
    }
    // Lets a large card act as a small one; the driver's free memory is then
    // not read.
    const std::uint64_t overridden =
        VideoMemoryOverrideMib(std::getenv("MOCKTAIL_ETC2_VIDEO_MEMORY_MB"));
    if (overridden != 0) {
      video_memory = overridden << 20;
    }
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->video_memory = video_memory;
    state_->video_heap = video_heap;
    state_->video_memory_overridden = overridden != 0;
    state_->upscale_budget = video_memory / 8;
    if (dev->haswell_adaptive_upscale) {
      // This is a conservative allocation policy, not a measured GPU limit.
      // With no heap size, retain a bounded 32 MiB fallback instead of
      // treating an unknown heap as unlimited.
      dev->haswell_upscale_budget = video_memory == 0
          ? VkDeviceSize{32} << 20
          : std::min<VkDeviceSize>(video_memory / 16, VkDeviceSize{64} << 20);
      dev->haswell_keep_free =
          std::max<VkDeviceSize>(video_memory / 10, VkDeviceSize{96} << 20);
    }
  }
  dev->create_image = DeviceProc<PFN_vkCreateImage>(get, device, "vkCreateImage");
  dev->destroy_image =
      DeviceProc<PFN_vkDestroyImage>(get, device, "vkDestroyImage");
  dev->create_image_view =
      DeviceProc<PFN_vkCreateImageView>(get, device, "vkCreateImageView");
  dev->bind_buffer_memory =
      DeviceProc<PFN_vkBindBufferMemory>(get, device, "vkBindBufferMemory");
  dev->bind_buffer_memory2 = DeviceProc<PFN_vkBindBufferMemory2>(
      get, device, "vkBindBufferMemory2", "vkBindBufferMemory2KHR");
  dev->map_memory = DeviceProc<PFN_vkMapMemory>(get, device, "vkMapMemory");
  dev->map_memory2 = DeviceProc<PFN_vkMapMemory2>(get, device, "vkMapMemory2",
                                                  "vkMapMemory2KHR");
  dev->unmap_memory =
      DeviceProc<PFN_vkUnmapMemory>(get, device, "vkUnmapMemory");
  dev->unmap_memory2 = DeviceProc<PFN_vkUnmapMemory2>(
      get, device, "vkUnmapMemory2", "vkUnmapMemory2KHR");
  dev->free_memory = DeviceProc<PFN_vkFreeMemory>(get, device, "vkFreeMemory");
  dev->destroy_buffer =
      DeviceProc<PFN_vkDestroyBuffer>(get, device, "vkDestroyBuffer");
  dev->copy_buffer_to_image = DeviceProc<PFN_vkCmdCopyBufferToImage>(
      get, device, "vkCmdCopyBufferToImage");
  dev->copy_buffer_to_image2 = DeviceProc<PFN_vkCmdCopyBufferToImage2>(
      get, device, "vkCmdCopyBufferToImage2", "vkCmdCopyBufferToImage2KHR");
  dev->copy_image = DeviceProc<PFN_vkCmdCopyImage>(get, device, "vkCmdCopyImage");
  dev->copy_image2 = DeviceProc<PFN_vkCmdCopyImage2>(
      get, device, "vkCmdCopyImage2", "vkCmdCopyImage2KHR");
  dev->blit_image = DeviceProc<PFN_vkCmdBlitImage>(get, device, "vkCmdBlitImage");
  dev->execute_commands =
      DeviceProc<PFN_vkCmdExecuteCommands>(get, device, "vkCmdExecuteCommands");
  dev->create_buffer =
      DeviceProc<PFN_vkCreateBuffer>(get, device, "vkCreateBuffer");
  dev->allocate_memory =
      DeviceProc<PFN_vkAllocateMemory>(get, device, "vkAllocateMemory");
  dev->get_buffer_memory_requirements =
      DeviceProc<PFN_vkGetBufferMemoryRequirements>(
          get, device, "vkGetBufferMemoryRequirements");
  dev->pipeline_barrier =
      DeviceProc<PFN_vkCmdPipelineBarrier>(get, device, "vkCmdPipelineBarrier");
  dev->create_sampler =
      DeviceProc<PFN_vkCreateSampler>(get, device, "vkCreateSampler");
  dev->create_descriptor_set_layout =
      DeviceProc<PFN_vkCreateDescriptorSetLayout>(
          get, device, "vkCreateDescriptorSetLayout");
  dev->pipeline_barrier2 = DeviceProc<PFN_vkCmdPipelineBarrier2>(
      get, device, "vkCmdPipelineBarrier2", "vkCmdPipelineBarrier2KHR");
  dev->wait_events =
      DeviceProc<PFN_vkCmdWaitEvents>(get, device, "vkCmdWaitEvents");
  dev->wait_events2 = DeviceProc<PFN_vkCmdWaitEvents2>(
      get, device, "vkCmdWaitEvents2", "vkCmdWaitEvents2KHR");
  dev->set_event2 = DeviceProc<PFN_vkCmdSetEvent2>(
      get, device, "vkCmdSetEvent2", "vkCmdSetEvent2KHR");
  dev->blit_image2 = DeviceProc<PFN_vkCmdBlitImage2>(
      get, device, "vkCmdBlitImage2", "vkCmdBlitImage2KHR");
  dev->copy_image_to_buffer = DeviceProc<PFN_vkCmdCopyImageToBuffer>(
      get, device, "vkCmdCopyImageToBuffer");
  dev->copy_image_to_buffer2 = DeviceProc<PFN_vkCmdCopyImageToBuffer2>(
      get, device, "vkCmdCopyImageToBuffer2", "vkCmdCopyImageToBuffer2KHR");
  dev->destroy_sampler =
      DeviceProc<PFN_vkDestroySampler>(get, device, "vkDestroySampler");
  dev->destroy_image_view =
      DeviceProc<PFN_vkDestroyImageView>(get, device, "vkDestroyImageView");
  dev->update_descriptor_sets = DeviceProc<PFN_vkUpdateDescriptorSets>(
      get, device, "vkUpdateDescriptorSets");
  dev->push_descriptor_set = DeviceProc<PFN_vkCmdPushDescriptorSetKHR>(
      get, device, "vkCmdPushDescriptorSetKHR", "vkCmdPushDescriptorSet");
  dev->create_update_template =
      DeviceProc<PFN_vkCreateDescriptorUpdateTemplate>(
          get, device, "vkCreateDescriptorUpdateTemplate",
          "vkCreateDescriptorUpdateTemplateKHR");
  dev->destroy_update_template =
      DeviceProc<PFN_vkDestroyDescriptorUpdateTemplate>(
          get, device, "vkDestroyDescriptorUpdateTemplate",
          "vkDestroyDescriptorUpdateTemplateKHR");
  dev->update_with_template =
      DeviceProc<PFN_vkUpdateDescriptorSetWithTemplate>(
          get, device, "vkUpdateDescriptorSetWithTemplate",
          "vkUpdateDescriptorSetWithTemplateKHR");
  dev->push_with_template =
      DeviceProc<PFN_vkCmdPushDescriptorSetWithTemplateKHR>(
          get, device, "vkCmdPushDescriptorSetWithTemplateKHR",
          "vkCmdPushDescriptorSetWithTemplate");
  dev->get_device_proc_addr = get;
  dev->copy_buffer = DeviceProc<PFN_vkCmdCopyBuffer>(get, device, "vkCmdCopyBuffer");
  dev->create_command_pool =
      DeviceProc<PFN_vkCreateCommandPool>(get, device, "vkCreateCommandPool");
  dev->destroy_command_pool =
      DeviceProc<PFN_vkDestroyCommandPool>(get, device, "vkDestroyCommandPool");
  dev->allocate_command_buffers = DeviceProc<PFN_vkAllocateCommandBuffers>(
      get, device, "vkAllocateCommandBuffers");
  dev->free_command_buffers =
      DeviceProc<PFN_vkFreeCommandBuffers>(get, device, "vkFreeCommandBuffers");
  dev->begin_command_buffer =
      DeviceProc<PFN_vkBeginCommandBuffer>(get, device, "vkBeginCommandBuffer");
  dev->end_command_buffer =
      DeviceProc<PFN_vkEndCommandBuffer>(get, device, "vkEndCommandBuffer");
  if (emulated) {
    std::fprintf(stderr,
                 "  [vulkan] ETC2/EAC emulation enabled: compressed uploads "
                 "decode to RGBA8/R16 host images\n");
  }
  std::lock_guard<std::mutex> lock(state_->devices_mutex);
  state_->devices.erase(
      std::remove_if(state_->devices.begin(), state_->devices.end(),
                     [device](const std::unique_ptr<HostDevice>& candidate) {
                       return candidate->device == device;
                     }),
      state_->devices.end());
  state_->devices.push_back(std::move(dev));
  g_devices_generation.fetch_add(1, std::memory_order_acq_rel);
}

void VulkanEtc2Emulation::SetMemoryBudgetQuery(VkDevice device,
                                               MemoryBudgetQuery query) {
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->budget_query = std::move(query);
  state_->budget_device = device;
  state_->video_free_known = false;
  state_->video_free_ns = 0;
}

void VulkanEtc2Emulation::DropParkedGpuDecoder(VkDevice device) {
  std::unique_ptr<Etc2GpuDecoder> doomed;
  {
    std::lock_guard<std::mutex> lock(state_->devices_mutex);
    if (state_->parked_gpu.device != device) {
      return;
    }
    doomed = std::move(state_->parked_gpu.gpu);
    state_->parked_gpu = {};
  }
}

void VulkanEtc2Emulation::DestroyDevice(VkDevice device,
                                        bool park_gpu_decoder,
                                        bool device_lost) {
  HostDevice* const building = state_->FindMutable(device);
  if (device_lost) {
    park_gpu_decoder = false;
    if (building != nullptr && building->gpu != nullptr) {
      state_->gpu_decode_session.RecordDeviceLoss(building->physical_device);
    }
  }
  if (building != nullptr && building->encoder_build.valid()) {
    building->encoder_build.wait();
  }
  if (building != nullptr && building->encoder_check.valid()) {
    building->encoder_check.wait();
  }
  // An encoder that never reached EndEncoder is not in a known state.
  bool encoder_unfinished = false;
  if (building != nullptr &&
      building->encoder_pending.exchange(false, std::memory_order_acq_rel)) {
    state_->encoders_pending.fetch_sub(1, std::memory_order_acq_rel);
    encoder_unfinished = true;
  }
  // Serialize teardown with any synchronous source preparation.
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex);
  // The adapter has already finished the device or observed device loss.
  // Internal fences must be destroyed before the host device disappears.
  std::vector<std::shared_ptr<GpuReadCompletion>> retired_reads;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    auto& reads = state_->gpu_reads;
    for (auto it = reads.begin(); it != reads.end();) {
      if ((*it)->device == device) {
        retired_reads.push_back(*it);
        it = reads.erase(it);
      } else {
        ++it;
      }
    }
  }
  if (building != nullptr) {
    const auto destroy = DeviceProc<PFN_vkDestroyFence>(
        building->get_device_proc_addr, device, "vkDestroyFence");
    for (const auto& read : retired_reads)
      if (read->owned && destroy) destroy(device, read->fence, nullptr);
  }
  // A spare being made would be pooled after the blocks are collected.
  state_->FinishStagingWork();
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (state_->budget_device == device) {
      state_->budget_query = nullptr;
      state_->budget_device = VK_NULL_HANDLE;
      state_->video_free_known = false;
    }
  }
  std::vector<VkSampler> shifted;
  {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    const auto erase_device = [device](auto* map, auto&& on_erase) {
      for (auto it = map->begin(); it != map->end();) {
        if (it->second.device == device) {
          on_erase(it->second);
          it = map->erase(it);
        } else {
          ++it;
        }
      }
    };
    for (const auto& [sampler, clamped] : state_->clamped_samplers) {
      if (clamped.device == device) {
        state_->RemoveClampedSampler(sampler);
      }
    }
    erase_device(&state_->clamped_samplers,
                 [&shifted](const State::ClampedSampler& clamped) {
                   for (const auto& [top, copy] : clamped.shifted) {
                     shifted.push_back(copy);
                   }
                 });
    erase_device(&state_->top_views, [](const State::TopView&) {});
    for (auto it = state_->templates.begin(); it != state_->templates.end();) {
      it = it->second->device == device ? state_->templates.erase(it)
                                        : std::next(it);
    }
    state_->UpdatePairsPossible();
  }
  if (const HostDevice* dev = state_->Find(device);
      dev != nullptr && dev->destroy_sampler != nullptr) {
    for (VkSampler copy : shifted) {
      dev->destroy_sampler(device, copy, nullptr);
    }
  }
  std::vector<std::unique_ptr<StagingBlock>> doomed;
  EmulatedTextureBytes totals;
  std::uint64_t now = 0;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (auto it = state_->commands.begin(); it != state_->commands.end();) {
      it = it->second.device == device ? state_->commands.erase(it)
                                       : std::next(it);
    }
    for (auto it = state_->one_time_recordings.begin();
         it != state_->one_time_recordings.end();) {
      it = it->second == device ? state_->one_time_recordings.erase(it)
                                : std::next(it);
    }
    state_->has_one_time_recordings.store(
        !state_->one_time_recordings.empty(), std::memory_order_release);
    // Drop guest bookkeeping before a new logical device can reuse handles.
    // This also covers loss teardown where the guest did not free each object.
    const auto erase_owned = [device](auto& entries) {
      for (auto it = entries.begin(); it != entries.end();) {
        it = it->second.device == device ? entries.erase(it) : std::next(it);
      }
    };
    erase_owned(state_->buffers);
    erase_owned(state_->buffer_sizes);
    erase_owned(state_->mappings);
    erase_owned(state_->allocation_flags);
    auto& parked = state_->parked_releases;
    parked.erase(
        std::remove_if(
            parked.begin(), parked.end(),
            [device](const State::ParkedRelease& entry) {
              return std::any_of(entry.staging.begin(), entry.staging.end(),
                                 [device](const Staging& staging) {
                                   return staging.block->device == device;
                                 }) ||
                     std::any_of(entry.decode_commands.begin(),
                                 entry.decode_commands.end(),
                                 [device](const DecodeCommands& decode) {
                                   return decode.device == device;
                                 });
            }),
        parked.end());
    state_->has_parked_releases.store(!parked.empty(),
                                      std::memory_order_release);
    auto& blocks = state_->staging_blocks;
    for (auto it = blocks.begin(); it != blocks.end();) {
      if ((*it)->device == device) {
        doomed.push_back(std::move(*it));
        it = blocks.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = state_->images.begin(); it != state_->images.end();) {
      if (it->second.device == device) {
        state_->texture_bytes.compressed -= it->second.bytes.compressed;
        state_->texture_bytes.decoded -= it->second.bytes.decoded;
        if (it->second.scale > 1) {
          state_->upscaled_bytes -= it->second.bytes.decoded;
        }
        it = state_->images.erase(it);
      } else {
        ++it;
      }
    }
    for (auto it = state_->queue_families.begin();
         it != state_->queue_families.end();) {
      it = it->second.device == device ? state_->queue_families.erase(it)
                                       : std::next(it);
    }
    totals = state_->texture_bytes;
    now = TraceClockNanos();
    state_->has_commands.store(!state_->commands.empty(),
                               std::memory_order_release);
  }
  TraceTextureBytes(totals, now);
  state_->EraseDeviceTopLevels(device);
  // Another device's submit may have trimmed one of these blocks just before.
  state_->FinishStagingWork();
  if (const HostDevice* dev = state_->Find(device); dev != nullptr) {
    {
      std::lock_guard<std::mutex> lock(state_->pool_mutex);
      for (auto it = state_->pools.begin(); it != state_->pools.end();) {
        if (it->first.first == device) {
          if (it->second != VK_NULL_HANDLE &&
              dev->destroy_command_pool != nullptr) {
            dev->destroy_command_pool(device, it->second, nullptr);
          }
          it = state_->pools.erase(it);
        } else {
          ++it;
        }
      }
    }
    for (const auto& block : doomed) {
      DestroyStagingBlock(*dev, *block);
    }
  }
  std::lock_guard<std::mutex> lock(state_->devices_mutex);
  if (park_gpu_decoder && building != nullptr && building->gpu != nullptr &&
      !encoder_unfinished && state_->parked_gpu.gpu == nullptr) {
    state_->parked_gpu.device = device;
    state_->parked_gpu.gpu = std::move(building->gpu);
    state_->parked_gpu.speed = building->speed;
    state_->parked_gpu.decode_family = building->decode_family;
    state_->parked_gpu.decode_wave32 = building->decode_wave32;
  }
  state_->devices.erase(
      std::remove_if(state_->devices.begin(), state_->devices.end(),
                     [device](const std::unique_ptr<HostDevice>& candidate) {
                       return candidate->device == device;
                     }),
      state_->devices.end());
  g_devices_generation.fetch_add(1, std::memory_order_acq_rel);
}

VkResult VulkanEtc2Emulation::CreateImage(VkDevice device,
                                          const VkImageCreateInfo* create_info,
                                          const VkAllocationCallbacks* allocator,
                                          VkImage* image) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_image == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  if (!create_info || !image ||
      !detail::ValidImageExtent(create_info->extent)) {
    return VK_ERROR_UNKNOWN;
  }
  Etc2EmulatedFormat format;
  if (!dev->emulated ||
      !LookupEmulatedEtc2Format(create_info->format, &format)) {
    return dev->create_image(device, create_info, allocator, image);
  }
  VkImageCreateInfo host_info = *create_info;
  host_info.flags &= ~static_cast<VkImageCreateFlags>(
      VK_IMAGE_CREATE_BLOCK_TEXEL_VIEW_COMPATIBLE_BIT);
  std::uint32_t scale = 1;
  std::uint32_t override_scale = 1;
  if (IsColorFormat(format.etc_format) &&
      create_info->imageType == VK_IMAGE_TYPE_2D &&
      create_info->tiling == VK_IMAGE_TILING_OPTIMAL &&
      create_info->arrayLayers == 1 && create_info->extent.depth == 1) {
    const std::uint32_t override_upscale = state_->overrides.UpscaleFor(
        create_info->extent.width, create_info->extent.height);
    const auto max_scale = dev->haswell_adaptive_upscale
        ? std::min(state_->upscale, 4u) : state_->upscale;
    scale = SmallTextureScale(create_info->extent.width,
                              create_info->extent.height, max_scale,
                              override_upscale);
    override_scale =
        SmallTextureScale(create_info->extent.width,
                          create_info->extent.height, 1, override_upscale);
  }
  const bool may_override =
      IsColorFormat(format.etc_format) && create_info->arrayLayers == 1 &&
      state_->overrides.MayReplace(create_info->extent.width,
                                   create_info->extent.height);
  constexpr VkImageUsageFlags kBcUsage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                                         VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                                         VK_IMAGE_USAGE_SAMPLED_BIT;
  // A mutable image may carry a view format list naming ETC2 formats, which
  // only the decoded path has always passed through. Drivers rarely support
  // BC with linear tiling.
  VkFormat bc_format = VK_FORMAT_UNDEFINED;
  const bool bc_format_known = BcHostFormat(create_info->format, &bc_format);
  if (bc_format_known) {
    state_->UpdateLowMemory(*dev);
  }
  // Read once: another thread may latch low memory while this image is sized.
  const bool compresses = CompressesTextures(*dev);
  const bool can_transcode = dev->gpu != nullptr && dev->gpu->CanTranscode();
  const auto bc_eligible = [&](std::uint32_t at_scale) {
    return bc_format_known && compresses && can_transcode && !may_override &&
           (at_scale == 1 || dev->gpu->CanScale()) &&
           create_info->imageType == VK_IMAGE_TYPE_2D &&
           create_info->tiling == VK_IMAGE_TILING_OPTIMAL &&
           (create_info->usage & ~kBcUsage) == 0 &&
           (create_info->flags & VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT) == 0;
  };
  // Over budget the scale halves, down to an override's or the texture's
  // own; the reservation is settled against the real size once created.
  const std::uint32_t asked_scale = scale;
  VkDeviceSize reserved = 0;
  const auto reserve = [&](bool bc) {
    scale = asked_scale;
    reserved = 0;
    if (scale <= override_scale) {
      return;
    }
    state_->RefreshVideoFree();
    std::vector<State::UpscaleRung> rungs;
    for (std::uint32_t rung = scale; rung > override_scale; rung /= 2) {
      rungs.push_back({rung, HostTextureBytes(format.etc_format, *create_info,
                                              rung, bc && bc_eligible(rung))});
    }
    std::string log;
    const std::size_t pick = state_->ReserveUpscale(
        *dev, rungs,
        std::max(create_info->extent.width, create_info->extent.height) >
            kSharpestMaxExtent,
        &log);
    if (pick < rungs.size()) {
      scale = rungs[pick].scale;
      reserved = rungs[pick].cost;
    } else {
      scale = override_scale;
    }
    if (!log.empty()) {
      std::fputs(log.c_str(), stderr);
    }
  };
  reserve(true);
  // Left decoded, a texture priced as BC is up to 8x larger, so its scale
  // is picked again at the decoded size and the budget holds.
  const auto reserve_decoded = [&] {
    if (reserved != 0 && bc_eligible(scale)) {
      state_->ReleaseUpscale(reserved);
      reserve(false);
    }
  };
  bool transcoded = bc_eligible(scale);
  double prepaid = 0;
  bool fast = false;
  // The fallback has no measured speed, so it never takes the fast encoder.
  if (transcoded && dev->bc_textures && state_->encode_budget &&
      dev->speed.transcode_ns > 0) {
    prepaid = state_->BudgetEncode(*dev, *create_info, scale, &fast);
  }
  if (transcoded) {
    format.host_format = bc_format;
  }
  std::uint32_t top = 0;
  const auto size_host = [&] {
    host_info.extent.width = create_info->extent.width * scale;
    host_info.extent.height = create_info->extent.height * scale;
    top = TopLevelCount(scale);
    host_info.mipLevels = create_info->mipLevels + top;
    host_info.format = format.host_format;
  };
  size_host();
  VkResult result = dev->create_image(device, &host_info, allocator, image);
  if (transcoded && result != VK_SUCCESS) {
    state_->RefundEncode(*dev, prepaid, scale, fast, create_info->extent);
    prepaid = 0;
    fast = false;
    transcoded = false;
    reserve_decoded();
    LookupEmulatedEtc2Format(create_info->format, &format);
    size_host();
    result = dev->create_image(device, &host_info, allocator, image);
  }
  if (result == VK_SUCCESS && image != nullptr) {
    EmulatedTextureBytes bytes;
    if (!Etc2ImageByteCounts(format.etc_format, create_info->extent,
                             create_info->mipLevels, create_info->arrayLayers,
                             scale, &bytes.compressed, &bytes.decoded)) {
      bytes = {};
    }
    if (transcoded) {
      bytes.decoded =
          HostTextureBytes(format.etc_format, *create_info, scale, true);
    }
    EmulatedTextureBytes totals;
    std::uint64_t now = 0;
    std::string memory_log;
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      ImageRecord& record = state_->images[*image];
      record = {};
      record.device = device;
      record.format = format;
      record.scale = scale;
      record.top = top;
      record.width = create_info->extent.width;
      record.height = create_info->extent.height;
      record.mip_levels = create_info->mipLevels;
      record.array_layers = create_info->arrayLayers;
      record.bytes = bytes;
      record.transcoded = transcoded;
      record.beside_bc = compresses;
      record.prepaid_ns = prepaid;
      record.fast_encode = fast;
      record.may_override = may_override;
      record.asked_scale = asked_scale;
      state_->texture_bytes.compressed += bytes.compressed;
      state_->texture_bytes.decoded += bytes.decoded;
      // A failed BC image creation leaves the image decoded, larger than the
      // BC size reserved, so both counts take the real size. Only the
      // difference moves reserved_since_free: a refresh since the
      // reservation may already have taken it out.
      const VkDeviceSize settled = scale > 1 ? bytes.decoded : 0;
      state_->upscaled_bytes = state_->upscaled_bytes - reserved + settled;
      if (settled >= reserved) {
        state_->reserved_since_free += settled - reserved;
      } else {
        state_->reserved_since_free -=
            std::min(state_->reserved_since_free, reserved - settled);
      }
      totals = state_->texture_bytes;
      now = TraceClockNanos();
      memory_log = state_->TakeMemoryLogLocked(now, *dev);
      if (transcoded && !dev->bc_textures) {
        ++dev->stats.low_memory;
        CountEncode(&dev->stats, scale, create_info->extent, true);
        memory_log += TakeEncodeLog(&dev->stats, now);
      }
    }
    TraceTextureBytes(totals, now);
    if (!memory_log.empty()) {
      std::fputs(memory_log.c_str(), stderr);
    }
    if (top > 0) {
      state_->AddTopLevels(device, *image, top, create_info->mipLevels,
                           create_info->arrayLayers);
    }
    if (ShouldLog(transcoded ? &g_transcoded_image_logs : &g_image_logs, 4)) {
      std::fprintf(stderr,
                   "  [vulkan] ETC2 image %ux%u mips=%u format=%d -> host "
                   "format=%d top=%u\n",
                   create_info->extent.width, create_info->extent.height,
                   create_info->mipLevels,
                   static_cast<int>(create_info->format),
                   static_cast<int>(format.host_format), top);
    }
  } else {
    if (reserved != 0) {
      state_->ReleaseUpscale(reserved);
    }
  }
  return result;
}

void VulkanEtc2Emulation::DestroyImage(VkDevice device, VkImage image,
                                       const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->destroy_image == nullptr) {
    return;
  }
  if (dev->emulated) {
    // No deferred CPU batch can retain this image.
    std::lock_guard<std::mutex> mapping_lock(state_->mapping_mutex);
    EmulatedTextureBytes totals;
    std::uint64_t now = 0;
    bool changed = false;
    {
      std::lock_guard<std::mutex> lock(state_->mutex);
      const auto it = state_->images.find(image);
      if (it != state_->images.end() && it->second.device == device) {
        dev->budget.Refund(it->second.prepaid_ns);
        state_->texture_bytes.compressed -= it->second.bytes.compressed;
        state_->texture_bytes.decoded -= it->second.bytes.decoded;
        if (it->second.scale > 1) {
          state_->upscaled_bytes -= it->second.bytes.decoded;
        }
        state_->images.erase(it);
        totals = state_->texture_bytes;
        now = TraceClockNanos();
        changed = true;
      }
    }
    if (changed) {
      TraceTextureBytes(totals, now);
    }
    state_->EraseTopLevels(device, image);
  }
  dev->destroy_image(device, image, allocator);
}

EmulatedTextureBytes VulkanEtc2Emulation::TextureBytes() const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->texture_bytes;
}

Etc2CpuScratchBytes VulkanEtc2Emulation::CpuScratchBytes() const {
  std::lock_guard<std::mutex> lock(state_->scratch_mutex);
  auto stats = state_->cpu_scratch_stats;
  stats.retained_compressed = state_->scratch_source.size();
  stats.retained_decoded = state_->scratch_decoded.capacity();
  return stats;
}

Etc2StagingBytes VulkanEtc2Emulation::StagingBytes(VkDevice device) const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  return state_->StagingBytesLocked(device);
}

Etc2GpuSpeed VulkanEtc2Emulation::GpuSpeed(VkDevice device) const {
  const HostDevice* dev = state_->Find(device);
  return dev == nullptr ? Etc2GpuSpeed{} : dev->speed;
}

bool VulkanEtc2Emulation::EncodesFast(VkImage image) const {
  std::lock_guard<std::mutex> lock(state_->mutex);
  const auto it = state_->images.find(image);
  return it != state_->images.end() && it->second.fast_encode;
}

VkResult VulkanEtc2Emulation::CreateImageView(
    VkDevice device, const VkImageViewCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkImageView* view) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_image_view == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  Etc2EmulatedFormat format;
  if (!dev->emulated || create_info == nullptr ||
      !LookupEmulatedEtc2Format(create_info->format, &format)) {
    return dev->create_image_view(device, create_info, allocator, view);
  }
  VkImageViewCreateInfo host_info = *create_info;
  host_info.format = format.host_format;
  ImageRecord record;
  if (state_->LookupImage(*dev, create_info->image, &record)) {
    if (record.transcoded) {
      BcHostFormat(create_info->format, &host_info.format);
    }
    HostLevels(record.top, &host_info.subresourceRange.baseMipLevel,
               &host_info.subresourceRange.levelCount);
  }
  const VkResult result =
      dev->create_image_view(device, &host_info, allocator, view);
  if (result == VK_SUCCESS && record.top > 0 &&
      create_info->subresourceRange.baseMipLevel == 0) {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    state_->top_views[*view] = {device, record.top};
    state_->UpdatePairsPossible();
  }
  return result;
}

void VulkanEtc2Emulation::DestroyImageView(
    VkDevice device, VkImageView view, const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->destroy_image_view == nullptr) {
    return;
  }
  if (view != VK_NULL_HANDLE) {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    if (state_->top_views.erase(view) != 0) {
      state_->UpdatePairsPossible();
    }
  }
  dev->destroy_image_view(device, view, allocator);
}

VkResult VulkanEtc2Emulation::CreateSampler(
    VkDevice device, const VkSamplerCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkSampler* sampler) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_sampler == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result =
      dev->create_sampler(device, create_info, allocator, sampler);
  // Both clamps count the application's levels; an unclamped maxLod and a
  // minLod of 0 need no shift.
  if (result != VK_SUCCESS || !dev->emulated || create_info == nullptr ||
      !state_->upscales ||
      (create_info->minLod <= 0 && create_info->maxLod >= VK_LOD_CLAMP_NONE)) {
    return result;
  }
  // Extension structs are owned by the caller, so a copy can't be made later.
  if (create_info->pNext != nullptr) {
    LogFailure("kept the LOD clamps of a sampler with extension structs");
    return result;
  }
  std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
  State::ClampedSampler& clamped = state_->clamped_samplers[*sampler];
  if (clamped.device == VK_NULL_HANDLE) {
    state_->AddClampedSampler(*sampler);
  }
  clamped.device = device;
  clamped.info = *create_info;
  state_->UpdatePairsPossible();
  return result;
}

VkResult VulkanEtc2Emulation::CreateDescriptorSetLayout(
    VkDevice device, const VkDescriptorSetLayoutCreateInfo* create_info,
    const VkAllocationCallbacks* allocator, VkDescriptorSetLayout* layout) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_descriptor_set_layout == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = dev->create_descriptor_set_layout(
      device, create_info, allocator, layout);
  if (result != VK_SUCCESS || create_info == nullptr ||
      create_info->pBindings == nullptr ||
      state_->clamped_count.load(std::memory_order_acquire) == 0) {
    return result;
  }
  std::shared_lock<std::shared_mutex> lock(state_->lod_mutex);
  for (std::uint32_t index = 0; index < create_info->bindingCount; ++index) {
    const VkDescriptorSetLayoutBinding& binding = create_info->pBindings[index];
    if ((binding.descriptorType != VK_DESCRIPTOR_TYPE_SAMPLER &&
         binding.descriptorType !=
             VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER) ||
        binding.pImmutableSamplers == nullptr) {
      continue;
    }
    for (std::uint32_t element = 0; element < binding.descriptorCount;
         ++element) {
      const auto it =
          state_->clamped_samplers.find(binding.pImmutableSamplers[element]);
      if (it == state_->clamped_samplers.end() ||
          (it->second.bound_ways.fetch_or(State::kBoundImmutable,
                                          std::memory_order_relaxed) &
           State::kBoundImmutable) != 0 ||
          !ShouldLog(&state_->bound_logs, State::kBoundLogs)) {
        continue;
      }
      std::fprintf(stderr,
                   "  [vulkan] sampler lod min=%g max=%g is immutable in a "
                   "descriptor set layout (binding %u), so it keeps its "
                   "clamps\n",
                   it->second.info.minLod, it->second.info.maxLod,
                   binding.binding);
    }
  }
  return result;
}

void VulkanEtc2Emulation::DestroySampler(
    VkDevice device, VkSampler sampler, const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->destroy_sampler == nullptr) {
    return;
  }
  std::vector<VkSampler> shifted;
  if (sampler != VK_NULL_HANDLE) {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    const auto it = state_->clamped_samplers.find(sampler);
    if (it != state_->clamped_samplers.end()) {
      for (const auto& [top, copy] : it->second.shifted) {
        shifted.push_back(copy);
      }
      state_->clamped_samplers.erase(it);
      state_->RemoveClampedSampler(sampler);
      state_->UpdatePairsPossible();
    }
  }
  for (VkSampler copy : shifted) {
    dev->destroy_sampler(device, copy, nullptr);
  }
  dev->destroy_sampler(device, sampler, allocator);
}

void VulkanEtc2Emulation::UpdateDescriptorSets(
    VkDevice device, std::uint32_t write_count,
    const VkWriteDescriptorSet* writes, std::uint32_t copy_count,
    const VkCopyDescriptorSet* copies) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->update_descriptor_sets == nullptr) {
    return;
  }
  State::DescriptorScratch scratch;
  dev->update_descriptor_sets(
      device, write_count,
      state_->ShiftWriteSamplers(write_count, writes, scratch),
      copy_count, copies);
}

void VulkanEtc2Emulation::CmdPushDescriptorSet(
    VkDevice device, VkCommandBuffer command_buffer,
    VkPipelineBindPoint bind_point, VkPipelineLayout layout,
    std::uint32_t set, std::uint32_t write_count,
    const VkWriteDescriptorSet* writes) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->push_descriptor_set == nullptr) {
    return;
  }
  State::DescriptorScratch scratch;
  dev->push_descriptor_set(
      command_buffer, bind_point, layout, set, write_count,
      state_->ShiftWriteSamplers(write_count, writes, scratch));
}

namespace {

// Bytes one template entry reads from the update data, 0 when unknown.
std::size_t TemplateEntryEnd(const VkDescriptorUpdateTemplateEntry& entry) {
  if (entry.descriptorCount == 0) {
    return entry.offset;
  }
  std::size_t element = 0;
  switch (entry.descriptorType) {
    case VK_DESCRIPTOR_TYPE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER:
    case VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE:
    case VK_DESCRIPTOR_TYPE_STORAGE_IMAGE:
    case VK_DESCRIPTOR_TYPE_INPUT_ATTACHMENT:
      element = sizeof(VkDescriptorImageInfo);
      break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER:
    case VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC:
    case VK_DESCRIPTOR_TYPE_STORAGE_BUFFER_DYNAMIC:
      element = sizeof(VkDescriptorBufferInfo);
      break;
    case VK_DESCRIPTOR_TYPE_UNIFORM_TEXEL_BUFFER:
    case VK_DESCRIPTOR_TYPE_STORAGE_TEXEL_BUFFER:
      element = sizeof(VkBufferView);
      break;
    case VK_DESCRIPTOR_TYPE_INLINE_UNIFORM_BLOCK:
      return entry.offset + entry.descriptorCount;
    default:
      return 0;
  }
  return entry.offset + (entry.descriptorCount - 1) * entry.stride + element;
}

}  // namespace

VkResult VulkanEtc2Emulation::CreateDescriptorUpdateTemplate(
    VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* create_info,
    const VkAllocationCallbacks* allocator,
    VkDescriptorUpdateTemplate* update_template) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_update_template == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = dev->create_update_template(device, create_info,
                                                      allocator, update_template);
  if (result != VK_SUCCESS || !dev->emulated || create_info == nullptr ||
      !state_->upscales) {
    return result;
  }
  State::TemplateImages images;
  images.device = device;
  for (std::uint32_t index = 0; index < create_info->descriptorUpdateEntryCount;
       ++index) {
    const VkDescriptorUpdateTemplateEntry& entry =
        create_info->pDescriptorUpdateEntries[index];
    const std::size_t end = TemplateEntryEnd(entry);
    if (end == 0 && entry.descriptorCount != 0) {
      LogFailure("kept the samplers of a template with unknown descriptors");
      return result;
    }
    images.data_size = std::max(images.data_size, end);
    if (entry.descriptorType == VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER ||
        entry.descriptorType == VK_DESCRIPTOR_TYPE_SAMPLER) {
      images.entries.push_back(entry);
    }
  }
  if (!images.entries.empty()) {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    state_->templates[*update_template] =
        std::make_shared<const State::TemplateImages>(std::move(images));
  }
  return result;
}

void VulkanEtc2Emulation::DestroyDescriptorUpdateTemplate(
    VkDevice device, VkDescriptorUpdateTemplate update_template,
    const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->destroy_update_template == nullptr) {
    return;
  }
  if (update_template != VK_NULL_HANDLE) {
    std::unique_lock<std::shared_mutex> lock(state_->lod_mutex);
    state_->templates.erase(update_template);
  }
  dev->destroy_update_template(device, update_template, allocator);
}

void VulkanEtc2Emulation::UpdateDescriptorSetWithTemplate(
    VkDevice device, VkDescriptorSet set,
    VkDescriptorUpdateTemplate update_template, const void* data) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->update_with_template == nullptr) {
    return;
  }
  State::TemplateScratch scratch;
  dev->update_with_template(
      device, set, update_template,
      state_->ShiftTemplateSamplers(update_template, data, scratch));
}

void VulkanEtc2Emulation::CmdPushDescriptorSetWithTemplate(
    VkDevice device, VkCommandBuffer command_buffer,
    VkDescriptorUpdateTemplate update_template, VkPipelineLayout layout,
    std::uint32_t set, const void* data) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->push_with_template == nullptr) {
    return;
  }
  State::TemplateScratch scratch;
  dev->push_with_template(
      command_buffer, update_template, layout, set,
      state_->ShiftTemplateSamplers(update_template, data, scratch));
}

std::uint64_t Etc2FailureCount(const char* message) {
  FailureCounts& failures = Failures();
  std::lock_guard<std::mutex> lock(failures.mutex);
  std::uint64_t total = 0;
  for (const auto& [key, count] : failures.counts) {
    if (std::strcmp(key, message) == 0) {
      total += count;
    }
  }
  return total;
}

VkResult VulkanEtc2Emulation::CreateBuffer(
    VkDevice device, const VkBufferCreateInfo* info,
    const VkAllocationCallbacks* allocator, VkBuffer* buffer) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->create_buffer == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = dev->create_buffer(device, info, allocator, buffer);
  if (result == VK_SUCCESS && dev->emulated && info != nullptr &&
      buffer != nullptr && *buffer != VK_NULL_HANDLE) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->buffer_sizes[*buffer] = {device, info->size};
  }
  return result;
}

bool VulkanEtc2Emulation::ValidateGeometryBindings(
    VkDevice device, VkCommandBuffer command_buffer, std::uint32_t count,
    const VkBuffer* buffers, const VkDeviceSize* offsets,
    const VkDeviceSize* sizes) {
  const HostDevice* dev = state_->Find(device);
  if (!dev || !dev->haswell_adaptive_upscale || !buffers || !offsets ||
      count == 0) {
    return true;
  }
  bool invalid = false;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (std::uint32_t i = 0; i < count; ++i) {
      // Null bindings may be legal with nullDescriptor; the host validates
      // them. Never infer a size for an untracked or foreign handle.
      if (buffers[i] == VK_NULL_HANDLE) continue;
      const auto found = state_->buffer_sizes.find(buffers[i]);
      if (found == state_->buffer_sizes.end() ||
          found->second.device != device) continue;
      const VkDeviceSize length = found->second.size;
      if (offsets[i] >= length ||
          (sizes && sizes[i] != VK_WHOLE_SIZE &&
           sizes[i] > length - offsets[i])) {
        invalid = true;
        break;
      }
    }
  }
  if (invalid) {
    LogFailure("vertex/index binding lies outside its buffer");
    state_->RecordPreparationError(device, command_buffer, VK_ERROR_UNKNOWN);
    return false;
  }
  return true;
}

void VulkanEtc2Emulation::TrackAllocation(VkDevice device,
                                          const VkMemoryAllocateInfo* info,
                                          VkDeviceMemory memory) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || !dev->emulated || info == nullptr ||
      memory == VK_NULL_HANDLE ||
      info->memoryTypeIndex >= dev->memory.memoryTypeCount) {
    return;
  }
  const auto flags = dev->memory.memoryTypes[info->memoryTypeIndex].propertyFlags;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->allocation_flags[memory] = {device, flags, info->allocationSize};
}

VkResult VulkanEtc2Emulation::BindBufferMemory(VkDevice device, VkBuffer buffer,
                                               VkDeviceMemory memory,
                                               VkDeviceSize offset) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->bind_buffer_memory == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result =
      dev->bind_buffer_memory(device, buffer, memory, offset);
  if (result == VK_SUCCESS && dev->emulated) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->buffers[buffer] = {device, memory, offset};
  }
  return result;
}

VkResult VulkanEtc2Emulation::BindBufferMemory2(
    VkDevice device, std::uint32_t count, const VkBindBufferMemoryInfo* infos) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->bind_buffer_memory2 == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  const VkResult result = dev->bind_buffer_memory2(device, count, infos);
  if (result == VK_SUCCESS && dev->emulated && infos != nullptr) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (std::uint32_t index = 0; index < count; ++index) {
      state_->buffers[infos[index].buffer] = {device, infos[index].memory,
                                              infos[index].memoryOffset};
    }
  }
  return result;
}

VkResult VulkanEtc2Emulation::MapMemory(VkDevice device, VkDeviceMemory memory,
                                        VkDeviceSize offset, VkDeviceSize size,
                                        VkMemoryMapFlags flags, void** data) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->map_memory == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex,
                                             std::defer_lock);
  if (dev->emulated) mapping_lock.lock();
  const VkResult result =
      dev->map_memory(device, memory, offset, size, flags, data);
  if (result == VK_SUCCESS && dev->emulated && data != nullptr) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->mappings[memory] = {device, *data, offset, size};
  }
  return result;
}

VkResult VulkanEtc2Emulation::MapMemory2(VkDevice device,
                                         const VkMemoryMapInfo* info,
                                         void** data) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->map_memory2 == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex,
                                             std::defer_lock);
  if (dev->emulated) mapping_lock.lock();
  const VkResult result = dev->map_memory2(device, info, data);
  if (result == VK_SUCCESS && dev->emulated && info != nullptr &&
      data != nullptr) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->mappings[info->memory] = {device, *data, info->offset, info->size};
  }
  return result;
}

void VulkanEtc2Emulation::UnmapMemory(VkDevice device, VkDeviceMemory memory) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->unmap_memory == nullptr) {
    return;
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex,
                                             std::defer_lock);
  if (dev->emulated) mapping_lock.lock();
  if (dev->emulated) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->mappings.erase(memory);
  }
  dev->unmap_memory(device, memory);
}

VkResult VulkanEtc2Emulation::UnmapMemory2(VkDevice device,
                                           const VkMemoryUnmapInfo* info) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->unmap_memory2 == nullptr) {
    return VK_ERROR_INITIALIZATION_FAILED;
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex,
                                             std::defer_lock);
  if (dev->emulated) mapping_lock.lock();
  const VkResult result = dev->unmap_memory2(device, info);
  if (dev->emulated && info != nullptr) {
    // VK_EXT_map_memory_placed explicitly preserves the host mapping if
    // reserving its address range fails. Keep our record in that case.
    const bool remains_mapped = result == VK_ERROR_MEMORY_MAP_FAILED &&
        (info->flags & VK_MEMORY_UNMAP_RESERVE_BIT_EXT) != 0;
    if (!remains_mapped) {
      std::lock_guard<std::mutex> lock(state_->mutex);
      state_->mappings.erase(info->memory);
    }
  }
  return result;
}

void VulkanEtc2Emulation::FreeMemory(VkDevice device, VkDeviceMemory memory,
                                     const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->free_memory == nullptr) {
    return;
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex,
                                             std::defer_lock);
  if (dev->emulated) mapping_lock.lock();
  if (dev->emulated) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->mappings.erase(memory);
    state_->allocation_flags.erase(memory);
  }
  dev->free_memory(device, memory, allocator);
  if (dev->haswell_adaptive_upscale && memory != VK_NULL_HANDLE) {
    state_->InvalidateVideoFreeAfterRelease(device);
  }
}

void VulkanEtc2Emulation::DestroyBuffer(VkDevice device, VkBuffer buffer,
                                        const VkAllocationCallbacks* allocator) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->destroy_buffer == nullptr) {
    return;
  }
  if (dev->emulated) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    state_->buffers.erase(buffer);
    state_->buffer_sizes.erase(buffer);
  }
  dev->destroy_buffer(device, buffer, allocator);
}

void VulkanEtc2Emulation::CmdCopyBufferToImage(
    VkDevice device, VkCommandBuffer command_buffer, VkBuffer source,
    VkImage destination, VkImageLayout layout, std::uint32_t region_count,
    const VkBufferImageCopy* regions) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_buffer_to_image == nullptr) {
    return;
  }
  ImageRecord record;
  if (!state_->LookupImage(*dev, destination, &record)) {
    dev->copy_buffer_to_image(command_buffer, source, destination, layout,
                              region_count, regions);
    return;
  }
  state_->UploadImage(
      *dev, command_buffer, record, source, destination, layout, region_count, regions,
      [&](VkBuffer staging, const std::vector<VkBufferImageCopy>& host) {
        dev->copy_buffer_to_image(command_buffer, staging, destination, layout,
                                  static_cast<std::uint32_t>(host.size()),
                                  host.data());
      });
}

void VulkanEtc2Emulation::CmdCopyBufferToImage2(
    VkDevice device, VkCommandBuffer command_buffer,
    const VkCopyBufferToImageInfo2* info) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_buffer_to_image2 == nullptr ||
      info == nullptr) {
    return;
  }
  ImageRecord record;
  if (!state_->LookupImage(*dev, info->dstImage, &record)) {
    dev->copy_buffer_to_image2(command_buffer, info);
    return;
  }
  state_->UploadImage(
      *dev, command_buffer, record, info->srcBuffer, info->dstImage,
      info->dstImageLayout, info->regionCount, info->pRegions,
      [&](VkBuffer staging, const std::vector<VkBufferImageCopy2>& host) {
        VkCopyBufferToImageInfo2 host_info = *info;
        host_info.srcBuffer = staging;
        host_info.regionCount = static_cast<std::uint32_t>(host.size());
        host_info.pRegions = host.data();
        dev->copy_buffer_to_image2(command_buffer, &host_info);
      });
}

// Re-encodes the compressed blocks kept for a scaled source into a BC
// destination, through the same GPU transcode as an upload.
void VulkanEtc2Emulation::State::TranscodeCopy(
    const HostDevice& dev, VkCommandBuffer command_buffer,
    VkImage source_image, const ImageRecord& source, VkImage destination,
    const ImageRecord& destination_record, VkImageLayout destination_layout,
    std::uint32_t count, const VkImageCopy* regions) {
  const VkDeviceSize block_bytes = EtcBlockBytes(source.format.etc_format);
  if (dev.copy_buffer_to_image == nullptr ||
      source.format.etc_format != destination_record.format.etc_format) {
    LogFailure("skipped a copy between different ETC2 formats");
    return;
  }
  std::vector<BlockCopy> pieces;
  std::vector<VkBufferImageCopy> uploads;
  VkDeviceSize total = 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    const VkImageCopy& region = regions[index];
    const std::uint32_t mip = region.srcSubresource.mipLevel;
    const std::uint32_t mip_wide =
        (std::max<std::uint32_t>(1, source.width >> mip) + 3) / 4;
    const std::uint32_t mip_high =
        (std::max<std::uint32_t>(1, source.height >> mip) + 3) / 4;
    BlockCopy piece;
    piece.image = source_image;
    piece.mip = mip;
    piece.block_bytes = block_bytes;
    piece.mip_blocks_wide = mip_wide;
    piece.mip_blocks_high = mip_high;
    piece.wide = (region.extent.width + 3) / 4;
    piece.high = (region.extent.height + 3) / 4;
    if (region.srcSubresource.layerCount != 1 ||
        region.srcSubresource.baseArrayLayer != 0 ||
        region.dstSubresource.layerCount != 1 || region.srcOffset.x < 0 ||
        region.srcOffset.y < 0 || region.srcOffset.x % 4 != 0 ||
        region.srcOffset.y % 4 != 0 || piece.wide == 0 || piece.high == 0) {
      LogFailure("skipped a copy into a compressed image with a bad region");
      continue;
    }
    piece.x = static_cast<std::uint32_t>(region.srcOffset.x) / 4;
    piece.y = static_cast<std::uint32_t>(region.srcOffset.y) / 4;
    if (piece.x + piece.wide > mip_wide || piece.y + piece.high > mip_high) {
      LogFailure("skipped a copy into a compressed image with a bad region");
      continue;
    }
    // Kept blocks hold layer 0 only.
    if (region.dstSubresource.baseArrayLayer == 0 &&
        KeepsMipBlocks(dev, destination_record,
                       region.dstSubresource.mipLevel)) {
      KeepIn(&piece, destination, destination_record,
             region.dstSubresource.mipLevel, region.dstOffset);
    }
    VkBufferImageCopy upload{};
    upload.bufferOffset = total;
    upload.imageSubresource = region.dstSubresource;
    upload.imageOffset = region.dstOffset;
    upload.imageExtent = region.extent;
    uploads.push_back(upload);
    pieces.push_back(piece);
    total += VkDeviceSize{piece.wide} * piece.high * block_bytes;
  }
  Staging staging;
  if (uploads.empty() || !AcquireStaging(dev, total, &staging)) {
    return;
  }
  for (std::size_t index = 0; index < pieces.size(); ++index) {
    pieces[index].target =
        staging.block->mapped + staging.offset + uploads[index].bufferOffset;
    uploads[index].bufferOffset += staging.offset;
  }
  std::vector<GpuCopy<VkBufferImageCopy>> copies;
  if (!PlanGpuUpload(dev, command_buffer, destination_record,
                     staging.block->buffer, destination,
                     static_cast<std::uint32_t>(uploads.size()),
                     uploads.data(), &copies, false)) {
    ReleaseStaging({staging});
    LogFailure("skipped a copy into a compressed image");
    return;
  }
  {
    std::lock_guard<std::mutex> lock(mutex);
    CommandRecord& command = commands[command_buffer];
    command.device = dev.device;
    command.staging.push_back(staging);
    command.AddBlockCopies(pieces);
    has_commands.store(true, std::memory_order_release);
  }
  for (GpuCopy<VkBufferImageCopy>& copy : copies) {
    ShiftUploadLevels(&copy.regions, destination_record.mip_offset);
    dev.copy_buffer_to_image(command_buffer, copy.staging, destination,
                             destination_layout,
                             static_cast<std::uint32_t>(copy.regions.size()),
                             copy.regions.data());
  }
}

// A copy from an unscaled image that fills a whole mip of an upscaled image
// is decoded and scaled on the GPU from the source mip's kept blocks, and
// encoded when the destination is BC. The destination mip then keeps the
// blocks as its own. False when the copy does not fit; a decoded
// destination then falls back to a blit.
bool VulkanEtc2Emulation::State::ScaledTranscodeCopy(
    const HostDevice& dev, VkCommandBuffer command_buffer,
    VkImage source_image, const ImageRecord& source, VkImage destination,
    const ImageRecord& destination_record, VkImageLayout destination_layout,
    std::uint32_t count, const VkImageCopy* regions) {
  const bool encode = destination_record.transcoded;
  const auto fail = [encode](const char* why) {
    if (encode) {
      LogFailure(why);
    }
    return false;
  };
  const EtcFormat format = source.format.etc_format;
  if (dev.copy_buffer_to_image == nullptr || dev.gpu == nullptr ||
      !dev.gpu->CanScale() || dev.copy_buffer == nullptr ||
      format != destination_record.format.etc_format) {
    return fail("skipped a copy into an upscaled compressed image");
  }
  const VkDeviceSize block_bytes = EtcBlockBytes(format);
  std::vector<BlockCopy> pieces;
  // Offset of each piece's scale source in the texel staging.
  std::vector<VkDeviceSize> offsets;
  std::vector<VkBufferImageCopy> rewritten;
  std::vector<GpuUpload> gpus;
  VkDeviceSize total = 0;
  for (std::uint32_t index = 0; index < count; ++index) {
    const VkImageCopy& region = regions[index];
    const std::uint32_t source_mip = region.srcSubresource.mipLevel;
    const std::uint32_t destination_mip = region.dstSubresource.mipLevel;
    // The region fills the whole destination mip from a block-aligned part
    // of the source mip.
    const std::uint32_t wide = std::max<std::uint32_t>(
        1, destination_record.width >> destination_mip);
    const std::uint32_t high = std::max<std::uint32_t>(
        1, destination_record.height >> destination_mip);
    const std::uint32_t source_wide =
        std::max<std::uint32_t>(1, source.width >> source_mip);
    const std::uint32_t source_high =
        std::max<std::uint32_t>(1, source.height >> source_mip);
    // Kept blocks are read as layer 0.
    if (region.srcSubresource.layerCount != 1 ||
        region.srcSubresource.baseArrayLayer != 0 ||
        region.dstSubresource.layerCount != 1 || region.srcOffset.x < 0 ||
        region.srcOffset.y < 0 || region.srcOffset.x % 4 != 0 ||
        region.srcOffset.y % 4 != 0 || region.dstOffset.x != 0 ||
        region.dstOffset.y != 0 || region.extent.width < wide ||
        region.extent.height < high ||
        static_cast<std::uint32_t>(region.srcOffset.x) + wide > source_wide ||
        static_cast<std::uint32_t>(region.srcOffset.y) + high >
            source_high) {
      return fail("skipped a copy into an upscaled compressed image");
    }
    if (!KeepsMipBlocks(dev, source, source_mip)) {
      return fail("skipped a copy from a mip too large to keep");
    }
    // A decoded destination blits instead when the blocks will be missing,
    // which would otherwise write black.
    if (!encode &&
        !BlocksWillBeKept(command_buffer, source_image, source_mip)) {
      return false;
    }
    VkBufferImageCopy app{};
    app.imageSubresource = region.dstSubresource;
    app.imageExtent = {wide, high, 1};
    std::vector<VkBufferImageCopy> host;
    std::vector<PendingUpload> planned;
    VkDeviceSize ignored = 0;
    if (!PlanRegions(destination_record, dev.device, VK_NULL_HANDLE,
                     destination, 1, &app, &host, &planned, &ignored)) {
      return fail("skipped a copy into an upscaled compressed image");
    }
    BlockCopy piece;
    piece.image = source_image;
    piece.mip = source_mip;
    piece.block_bytes = block_bytes;
    piece.mip_blocks_wide = (source_wide + 3) / 4;
    piece.mip_blocks_high = (source_high + 3) / 4;
    piece.x = static_cast<std::uint32_t>(region.srcOffset.x) / 4;
    piece.y = static_cast<std::uint32_t>(region.srcOffset.y) / 4;
    piece.wide = (wide + 3) / 4;
    piece.high = (high + 3) / 4;
    KeepIn(&piece, destination, destination_record, destination_mip,
           {0, 0, 0});
    piece.scale_header = true;
    piece.texels_wide = wide;
    piece.texels_high = high;
    const VkDeviceSize bytes =
        kEtc2ScaleHeaderBytes +
        VkDeviceSize{piece.wide} * piece.high * block_bytes;
    GpuUpload gpu = ScaleJob(dev.device, format, piece.wide, piece.high,
                             planned.front().target_width,
                             planned.front().target_height, encode);
    gpu.source_offset = total;
    gpu.source_span = bytes;
    gpus.push_back(gpu);
    rewritten.push_back(host.front());
    pieces.push_back(piece);
    offsets.push_back(total);
    total += (bytes + 3) / 4 * 4;
  }
  Staging texels;
  if (gpus.empty() || !AcquireStaging(dev, total, &texels)) {
    return fail("skipped a copy into an upscaled compressed image");
  }
  for (std::size_t index = 0; index < pieces.size(); ++index) {
    pieces[index].target = texels.block->mapped + texels.offset + offsets[index];
  }
  for (GpuUpload& gpu : gpus) {
    gpu.source = texels.block->buffer;
    gpu.source_offset += texels.offset;
  }
  std::vector<GpuCopy<VkBufferImageCopy>> copies;
  if (!StageGpuJobs(dev, command_buffer, destination, std::move(gpus),
                    rewritten, &copies)) {
    ReleaseStaging({texels});
    return fail("skipped a copy into an upscaled compressed image");
  }
  {
    std::lock_guard<std::mutex> lock(mutex);
    CommandRecord& command = commands[command_buffer];
    command.device = dev.device;
    command.staging.push_back(texels);
    command.AddBlockCopies(pieces);
    has_commands.store(true, std::memory_order_release);
  }
  for (GpuCopy<VkBufferImageCopy>& copy : copies) {
    ShiftUploadLevels(&copy.regions, destination_record.mip_offset);
    dev.copy_buffer_to_image(command_buffer, copy.staging, destination,
                             destination_layout,
                             static_cast<std::uint32_t>(copy.regions.size()),
                             copy.regions.data());
  }
  return true;
}

// Copies between upscaled BC7 images of one scale move whole blocks on host
// bounds, and update the destination's kept blocks to match.
bool VulkanEtc2Emulation::State::CopyScaledBlocks(
    const HostDevice& dev, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, const ImageRecord& source_record,
    VkImage destination, VkImageLayout destination_layout,
    const ImageRecord& destination_record, std::uint32_t count,
    const VkImageCopy* regions) {
  if (dev.copy_image == nullptr) {
    LogFailure("skipped a copy between upscaled compressed images");
    return true;
  }
  std::vector<VkImageCopy> copies;
  copies.reserve(count);
  std::vector<BlockCopy> kept;
  for (std::uint32_t index = 0; index < count; ++index) {
    // Kept blocks hold layer 0 only.
    if (regions[index].dstSubresource.baseArrayLayer == 0) {
      kept.push_back(KeepCopy(source, source_record, destination,
                              destination_record, regions[index]));
    }
    VkImageCopy copy = regions[index];
    VkOffset3D source_end{};
    VkOffset3D destination_end{};
    if (!HostRegion(&source_record, copy.srcSubresource.mipLevel,
                    regions[index].srcOffset, regions[index].extent,
                    &copy.srcOffset, &source_end) ||
        !HostRegion(&destination_record, copy.dstSubresource.mipLevel,
                    regions[index].dstOffset, regions[index].extent,
                    &copy.dstOffset, &destination_end)) {
      LogFailure("skipped an image copy with an unsupported region");
      return true;
    }
    copy.extent = {
        static_cast<std::uint32_t>(std::min(source_end.x - copy.srcOffset.x,
                                            destination_end.x -
                                                copy.dstOffset.x)),
        static_cast<std::uint32_t>(std::min(source_end.y - copy.srcOffset.y,
                                            destination_end.y -
                                                copy.dstOffset.y)),
        1};
    copy.srcSubresource.mipLevel += source_record.mip_offset;
    copy.dstSubresource.mipLevel += destination_record.mip_offset;
    copies.push_back(copy);
  }
  if (!kept.empty()) {
    std::lock_guard<std::mutex> lock(mutex);
    CommandRecord& command = commands[command_buffer];
    command.device = dev.device;
    command.AddBlockCopies(kept);
    has_commands.store(true, std::memory_order_release);
  }
  dev.copy_image(command_buffer, source, source_layout, destination,
                 destination_layout, static_cast<std::uint32_t>(copies.size()),
                 copies.data());
  return true;
}

// Copies between host images that differ in scale or block size: a scaled
// side becomes a blit onto its own host bounds, a BC source is decompressed
// by a blit, and a BC destination is transcoded again. Returns false when the
// copy can pass through unchanged.
bool VulkanEtc2Emulation::State::RedirectImageCopy(
    const HostDevice& dev, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, VkImage destination,
    VkImageLayout destination_layout, std::uint32_t count,
    const VkImageCopy* regions, const VkCopyImageInfo2* modern) {
  ImageRecord source_record;
  ImageRecord destination_record;
  const bool source_found = LookupImage(dev, source, &source_record);
  const bool destination_found =
      LookupImage(dev, destination, &destination_record);
  if (!source_found && !destination_found) {
    return false;
  }
  if (regions == nullptr || count == 0 ||
      std::any_of(regions, regions + count, [&](const VkImageCopy& region) {
        return (source_found &&
                !ValidCopySubresource(source_record, region.srcSubresource)) ||
               (destination_found &&
                !ValidCopySubresource(destination_record, region.dstSubresource)) ||
               (source_found && destination_found &&
                (region.srcOffset.z != 0 || region.dstOffset.z != 0 ||
                 region.extent.depth != 1));
      })) {
    LogFailure("invalid ETC2 image copy subresource");
    RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
    return true;
  }
  // Streamed ETC2 tails may use a block-rounded extent (4x4 for a
  // 2x2 or 1x1 mip). Unlike the guest compressed image, the decoded
  // 1x host image has one-texel blocks. The upscaled copy path already
  // clamps its native levels; the plain copy used to miss that step.
  if (dev.haswell_adaptive_upscale && source_found && destination_found &&
      !source_record.transcoded && !destination_record.transcoded &&
      source_record.scale == 1 && destination_record.scale == 1 &&
      source_record.top == 0 && destination_record.top == 0) {
    const auto clip_axis = [](std::uint32_t base, std::uint32_t mip,
                              std::int32_t offset, std::uint32_t extent,
                              std::uint32_t* clipped) {
      if (base == 0 || offset < 0 || extent == 0) return false;
      const auto edge = std::max(1u, base >> mip);
      const auto start = static_cast<std::uint32_t>(offset);
      if (start >= edge) return false;
      const auto remaining = edge - start;
      if (VkDeviceSize{extent} > ((VkDeviceSize{remaining} + 3) / 4) * 4)
        return false;
      *clipped = std::min(*clipped, remaining);
      return true;
    };
    std::vector<VkImageCopy> clipped;
    for (std::uint32_t i = 0; i < count; ++i) {
      const auto& r = regions[i];
      auto extent = r.extent;
      if (!clip_axis(source_record.width, r.srcSubresource.mipLevel,
                     r.srcOffset.x, r.extent.width, &extent.width) ||
          !clip_axis(source_record.height, r.srcSubresource.mipLevel,
                     r.srcOffset.y, r.extent.height, &extent.height) ||
          !clip_axis(destination_record.width, r.dstSubresource.mipLevel,
                     r.dstOffset.x, r.extent.width, &extent.width) ||
          !clip_axis(destination_record.height, r.dstSubresource.mipLevel,
                     r.dstOffset.y, r.extent.height, &extent.height)) {
        LogFailure("invalid decoded ETC2 image copy extent");
        RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
        return true;
      }
      if (extent.width != r.extent.width || extent.height != r.extent.height) {
        if (clipped.empty()) clipped.assign(regions, regions + count);
        clipped[i].extent = extent;
      }
    }
    if (!clipped.empty()) {
      if (modern && (modern->pNext ||
          std::any_of(modern->pRegions, modern->pRegions + count,
                      [](const VkImageCopy2& r) { return r.pNext != nullptr; }))) {
        // Do not reinterpret extension-defined copy geometry.
        LogFailure("unsupported extended decoded ETC2 image copy extent");
        RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
        return true;
      }
      if (RedirectRecords(dev, command_buffer, source, source_layout,
                          source_record, source_found, destination,
                          destination_layout, destination_record,
                          destination_found, count, clipped.data()))
        return true;
      static std::atomic<bool> clipped_copy_logged{false};
      if (!clipped_copy_logged.exchange(true, std::memory_order_relaxed))
        std::fprintf(stderr, "  [vulkan] clipped block-rounded decoded ETC2 image copy\n");
      if (modern) {
        std::vector<VkImageCopy2> host(modern->pRegions, modern->pRegions + count);
        for (std::uint32_t i = 0; i < count; ++i) host[i].extent = clipped[i].extent;
        auto info = *modern;
        info.pRegions = host.data();
        dev.copy_image2(command_buffer, &info);
      } else {
        dev.copy_image(command_buffer, source, source_layout, destination,
                       destination_layout, count, clipped.data());
      }
      return true;
    }
  }
  if (source_record.top != 0 || destination_record.top != 0) {
    if (dev.haswell_adaptive_upscale && modern &&
        (modern->pNext ||
         std::any_of(modern->pRegions, modern->pRegions + count,
                     [](const VkImageCopy2& r) { return r.pNext != nullptr; }))) {
      // Remapping to native and top mips lowers the copy to legacy commands.
      // Extension-defined geometry cannot be represented by that sequence.
      LogFailure("unsupported extended upscaled ETC2 image copy");
      RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
      return true;
    }
    CopyTopImageRegions(dev, command_buffer, source, source_layout,
                        source_record, source_found, destination,
                        destination_layout, destination_record,
                        destination_found, count, regions);
    return true;
  }
  return RedirectRecords(dev, command_buffer, source, source_layout,
                         source_record, source_found, destination,
                         destination_layout, destination_record,
                         destination_found, count, regions);
}

namespace {

// Clamps a copy to the edges of both mips. A side without a record is left
// as given.
bool ClampToMips(const ImageRecord* source, const ImageRecord* destination,
                 VkImageCopy* copy, bool strict_block_bounds) {
  const auto clamp = [strict_block_bounds](const ImageRecord* record,
                        const VkImageSubresourceLayers& layers,
                        const VkOffset3D& offset, VkExtent3D* extent) {
    std::uint32_t texels = 0;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    if (record == nullptr) {
      return true;
    }
    if (!ScaledAxis(record->width, 1, layers.mipLevel, offset.x,
                    extent->width, &texels, &start, &end)) {
      return false;
    }
    // Only block-rounded edge overhang is supported. Clamping an arbitrary
    // oversized region would hide invalid copy geometry and record a partial
    // command that cannot match the application's intent.
    if (strict_block_bounds &&
        VkDeviceSize{extent->width} > ((VkDeviceSize{texels} + 3) / 4) * 4)
      return false;
    extent->width = end - start;
    if (!ScaledAxis(record->height, 1, layers.mipLevel, offset.y,
                    extent->height, &texels, &start, &end)) {
      return false;
    }
    if (strict_block_bounds &&
        VkDeviceSize{extent->height} > ((VkDeviceSize{texels} + 3) / 4) * 4)
      return false;
    extent->height = end - start;
    return true;
  };
  VkExtent3D source_extent = copy->extent;
  VkExtent3D destination_extent = copy->extent;
  if (!clamp(source, copy->srcSubresource, copy->srcOffset, &source_extent) ||
      !clamp(destination, copy->dstSubresource, copy->dstOffset,
             &destination_extent)) {
    return false;
  }
  copy->extent.width = std::min(source_extent.width, destination_extent.width);
  copy->extent.height =
      std::min(source_extent.height, destination_extent.height);
  return true;
}

}  // namespace

// An upscaled image's own levels copy as unscaled ones below its top levels.
// A copy into level 0 also refills the destination's top levels: copied from
// the source's when it has the same ones, scaled from the copy otherwise.
void VulkanEtc2Emulation::State::CopyTopImageRegions(
    const HostDevice& dev, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, const ImageRecord& source_record,
    bool source_found, VkImage destination, VkImageLayout destination_layout,
    const ImageRecord& destination_record, bool destination_found,
    std::uint32_t count, const VkImageCopy* regions) {
  const ImageRecord source_native = NativeRecord(source_record);
  const ImageRecord destination_native = NativeRecord(destination_record);
  std::vector<VkImageCopy> native;
  native.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    VkImageCopy copy = regions[index];
    if (!ClampToMips(source_found ? &source_record : nullptr,
                     destination_found ? &destination_record : nullptr,
                     &copy, dev.haswell_adaptive_upscale)) {
      LogFailure("skipped an image copy with an unsupported region");
      if (dev.haswell_adaptive_upscale) {
        // Validate the entire batch before recording any native or top copy.
        RecordPreparationError(dev.device, command_buffer, VK_ERROR_UNKNOWN);
        return;
      }
      continue;
    }
    native.push_back(copy);
  }
  if (native.empty()) {
    return;
  }
  const auto native_count = static_cast<std::uint32_t>(native.size());
  if (!RedirectRecords(dev, command_buffer, source, source_layout,
                       source_native, source_found, destination,
                       destination_layout, destination_native,
                       destination_found, native_count, native.data())) {
    std::vector<VkImageCopy> host = native;
    for (VkImageCopy& copy : host) {
      copy.srcSubresource.mipLevel += source_native.mip_offset;
      copy.dstSubresource.mipLevel += destination_native.mip_offset;
    }
    if (dev.copy_image != nullptr) {
      dev.copy_image(command_buffer, source, source_layout, destination,
                     destination_layout, native_count, host.data());
    }
  }
  for (const VkImageCopy& region : native) {
    if (region.dstSubresource.mipLevel != 0 || destination_record.top == 0) {
      continue;
    }
    const bool same_top =
        source_record.top == destination_record.top &&
        region.srcSubresource.mipLevel == 0 &&
        source_record.transcoded == destination_record.transcoded;
    // Rebuilding BC top levels re-encodes the source's kept blocks; without
    // them the top levels keep their old content. Logged once, not per level.
    if (!same_top && destination_record.transcoded && source_found &&
        !KeepsMipBlocks(dev, source_record, region.srcSubresource.mipLevel)) {
      LogFailure("skipped a copy from a mip too large to keep");
      continue;
    }
    // The native pass already logged an unknown source.
    if (!same_top && destination_record.transcoded && !source_found) {
      continue;
    }
    for (std::uint32_t level = 0; level < destination_record.top; ++level) {
      const ImageRecord destination_top = TopRecord(destination_record, level);
      if (same_top) {
        CopyScaledBlocks(dev, command_buffer, source, source_layout,
                         TopRecord(source_record, level), destination,
                         destination_layout, destination_top, 1, &region);
      } else {
        RedirectRecords(dev, command_buffer, source, source_layout,
                        source_native, source_found, destination,
                        destination_layout, destination_top,
                        destination_found, 1, &region);
      }
    }
  }
}

bool VulkanEtc2Emulation::State::RedirectRecords(
    const HostDevice& dev, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, const ImageRecord& source_record,
    bool source_found, VkImage destination, VkImageLayout destination_layout,
    const ImageRecord& destination_record, bool destination_found,
    std::uint32_t count, const VkImageCopy* regions) {
  const bool source_scaled = source_record.scale > 1;
  const bool destination_scaled = destination_record.scale > 1;
  const bool decompress = source_record.transcoded && destination_found &&
                          !destination_record.transcoded;
  // Kept blocks follow copies between BC images below top levels too.
  const bool shifted =
      source_record.mip_offset != 0 || destination_record.mip_offset != 0;
  // The first few copies into an upscaled image, so a reporter's log shows
  // whether Roblox fills textures this way and which filter they got.
  const auto log_scaled_copy = [&](const char* filter) {
    if (!destination_scaled || source_scaled || count == 0 ||
        !ShouldLog(&g_scaled_copy_logs, 8)) {
      return;
    }
    std::fprintf(stderr,
                 "  [vulkan] copy into a %ux upscaled %ux%u image, mip %u from "
                 "%ux%u mip %u: %s\n",
                 destination_record.scale, destination_record.width,
                 destination_record.height, regions[0].dstSubresource.mipLevel,
                 source_record.width, source_record.height,
                 regions[0].srcSubresource.mipLevel, filter);
  };
  // A plain copy between unscaled images: the destination's kept blocks
  // follow it, so a later copy into an upscaled image scales the new ones.
  const auto keep_plain_copy = [&]() {
    std::vector<BlockCopy> kept;
    for (std::uint32_t index = 0; destination_found && index < count;
         ++index) {
      const VkImageCopy& region = regions[index];
      if (region.dstSubresource.baseArrayLayer == 0 &&
          (KeepsMipBlocks(dev, destination_record,
                          region.dstSubresource.mipLevel) ||
           HasKeptBlocks(destination, region.dstSubresource.mipLevel))) {
        kept.push_back(KeepCopy(source, source_record, destination,
                                destination_record, region));
      }
    }
    if (!kept.empty()) {
      std::lock_guard<std::mutex> lock(mutex);
      CommandRecord& command = commands[command_buffer];
      command.device = dev.device;
      command.AddBlockCopies(kept);
      has_commands.store(true, std::memory_order_release);
    }
  };
  if (destination_record.transcoded) {
    if (source_record.transcoded &&
        source_record.scale == destination_record.scale) {
      if (!source_scaled && !shifted) {
        keep_plain_copy();
        return false;
      }
      return CopyScaledBlocks(dev, command_buffer, source, source_layout,
                              source_record, destination, destination_layout,
                              destination_record, count, regions);
    }
    if (!destination_scaled && source_found &&
        (source_scaled || !source_record.transcoded)) {
      TranscodeCopy(dev, command_buffer, source, source_record, destination,
                    destination_record, destination_layout, count, regions);
    } else if (destination_scaled && source_found && !source_scaled) {
      log_scaled_copy(ScaledTranscodeCopy(dev, command_buffer, source,
                                          source_record, destination,
                                          destination_record,
                                          destination_layout, count, regions)
                          ? "sharp, BC"
                          : "skipped");
    } else {
      LogFailure("skipped a copy into a compressed image");
    }
    return true;
  }
  if (!source_scaled && !destination_scaled && !decompress) {
    keep_plain_copy();
    return false;
  }
  // Into an upscaled decoded image with the same filter as an upload, not a
  // bilinear stretch.
  if (destination_scaled && source_found && !source_scaled &&
      !source_record.transcoded &&
      ScaledTranscodeCopy(dev, command_buffer, source, source_record,
                          destination, destination_record, destination_layout,
                          count, regions)) {
    log_scaled_copy("sharp");
    return true;
  }
  log_scaled_copy("bilinear blit");
  if (dev.blit_image == nullptr) {
    LogFailure("skipped an image copy that needs a blit");
    return true;
  }
  // A blit must stay inside the mip, where a compressed copy may run to the
  // end of the edge block.
  const auto clamp = [decompress](const ImageRecord& record, std::uint32_t mip,
                                  VkOffset3D* end) {
    if (decompress && record.width != 0 && record.scale == 1) {
      end->x = std::min<std::int32_t>(
          end->x, std::max<std::uint32_t>(1, record.width >> mip));
      end->y = std::min<std::int32_t>(
          end->y, std::max<std::uint32_t>(1, record.height >> mip));
    }
  };
  std::vector<VkImageBlit> blits;
  blits.reserve(count);
  for (std::uint32_t index = 0; index < count; ++index) {
    const VkImageCopy& region = regions[index];
    VkImageBlit blit{};
    blit.srcSubresource = region.srcSubresource;
    blit.dstSubresource = region.dstSubresource;
    if (!HostRegion(source_scaled ? &source_record : nullptr,
                    region.srcSubresource.mipLevel, region.srcOffset,
                    region.extent, &blit.srcOffsets[0], &blit.srcOffsets[1]) ||
        !HostRegion(destination_scaled ? &destination_record : nullptr,
                    region.dstSubresource.mipLevel, region.dstOffset,
                    region.extent, &blit.dstOffsets[0], &blit.dstOffsets[1])) {
      LogFailure("skipped an image copy with an unsupported region");
      return true;
    }
    clamp(source_record, region.srcSubresource.mipLevel, &blit.srcOffsets[1]);
    clamp(destination_record, region.dstSubresource.mipLevel,
          &blit.dstOffsets[1]);
    blit.srcSubresource.mipLevel += source_record.mip_offset;
    blit.dstSubresource.mipLevel += destination_record.mip_offset;
    blits.push_back(blit);
  }
  // The blit does not carry kept blocks, so they follow it here; a later copy
  // into a BC image otherwise has no source and writes black. Top levels
  // share their image's level 0 blocks. A top level's record sits below its
  // image's own levels.
  const bool top_level =
      destination_record.mip_offset < destination_record.top;
  if (!top_level) {
    keep_plain_copy();
  }
  const bool same_scale = source_record.scale == destination_record.scale;
  dev.blit_image(command_buffer, source, source_layout, destination,
                 destination_layout, static_cast<std::uint32_t>(blits.size()),
                 blits.data(), same_scale ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
  return true;
}

void VulkanEtc2Emulation::CmdCopyImage(
    VkDevice device, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, VkImage destination,
    VkImageLayout destination_layout, std::uint32_t region_count,
    const VkImageCopy* regions) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_image == nullptr) {
    return;
  }
  if (dev->emulated &&
      state_->RedirectImageCopy(*dev, command_buffer, source, source_layout,
                                destination, destination_layout, region_count,
                                regions)) {
    return;
  }
  dev->copy_image(command_buffer, source, source_layout, destination,
                  destination_layout, region_count, regions);
}

void VulkanEtc2Emulation::CmdCopyImage2(VkDevice device,
                                        VkCommandBuffer command_buffer,
                                        const VkCopyImageInfo2* info) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_image2 == nullptr || info == nullptr) {
    return;
  }
  if (dev->emulated && info->pRegions != nullptr) {
    std::vector<VkImageCopy> regions;
    regions.reserve(info->regionCount);
    for (std::uint32_t index = 0; index < info->regionCount; ++index) {
      const VkImageCopy2& region = info->pRegions[index];
      regions.push_back({region.srcSubresource, region.srcOffset,
                         region.dstSubresource, region.dstOffset,
                         region.extent});
    }
    if (state_->RedirectImageCopy(*dev, command_buffer, info->srcImage,
                                  info->srcImageLayout, info->dstImage,
                                  info->dstImageLayout, info->regionCount,
                                  regions.data(), info)) {
      return;
    }
  }
  dev->copy_image2(command_buffer, info);
}

namespace {

// The app's regions, or a copy in `scratch` with `shift` applied to each.
template <typename Region, typename Shift>
const Region* ShiftRegions(std::uint32_t count, const Region* regions,
                           bool any, std::vector<Region>* scratch,
                           Shift shift) {
  if (!any || count == 0 || regions == nullptr) {
    return regions;
  }
  scratch->assign(regions, regions + count);
  for (Region& region : *scratch) {
    shift(&region);
  }
  return scratch->data();
}

}  // namespace

void VulkanEtc2Emulation::CmdCopyImageToBuffer(
    VkDevice device, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout layout, VkBuffer destination, std::uint32_t region_count,
    const VkBufferImageCopy* regions) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_image_to_buffer == nullptr) {
    return;
  }
  if (dev->emulated &&
      !state_->ReadbackFits(device, source, destination, region_count, regions)) {
    LogFailure("invalid ETC2 readback source or destination bounds");
    state_->RecordPreparationError(device, command_buffer, VK_ERROR_UNKNOWN);
    return;
  }
  const std::uint32_t top = state_->TopLevelsOf(device, source);
  std::vector<VkBufferImageCopy> shifted;
  dev->copy_image_to_buffer(
      command_buffer, source, layout, destination, region_count,
      ShiftRegions(region_count, regions, top != 0, &shifted,
                   [top](VkBufferImageCopy* region) {
                     region->imageSubresource.mipLevel += top;
                   }));
}

void VulkanEtc2Emulation::CmdCopyImageToBuffer2(
    VkDevice device, VkCommandBuffer command_buffer,
    const VkCopyImageToBufferInfo2* info) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->copy_image_to_buffer2 == nullptr) {
    return;
  }
  if (dev->emulated && info != nullptr &&
      !state_->ReadbackFits(device, info->srcImage, info->dstBuffer,
                            info->regionCount, info->pRegions)) {
    LogFailure("invalid ETC2 readback source or destination bounds");
    state_->RecordPreparationError(device, command_buffer, VK_ERROR_UNKNOWN);
    return;
  }
  const std::uint32_t top =
      info == nullptr ? 0 : state_->TopLevelsOf(device, info->srcImage);
  if (top == 0) {
    dev->copy_image_to_buffer2(command_buffer, info);
    return;
  }
  std::vector<VkBufferImageCopy2> shifted;
  VkCopyImageToBufferInfo2 copy = *info;
  copy.pRegions = ShiftRegions(info->regionCount, info->pRegions, true,
                               &shifted, [top](VkBufferImageCopy2* region) {
                                 region->imageSubresource.mipLevel += top;
                               });
  dev->copy_image_to_buffer2(command_buffer, &copy);
}

void VulkanEtc2Emulation::CmdBlitImage(
    VkDevice device, VkCommandBuffer command_buffer, VkImage source,
    VkImageLayout source_layout, VkImage destination,
    VkImageLayout destination_layout, std::uint32_t region_count,
    const VkImageBlit* regions, VkFilter filter) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->blit_image == nullptr) {
    return;
  }
  const std::uint32_t source_top = state_->TopLevelsOf(device, source);
  const std::uint32_t destination_top = state_->TopLevelsOf(device, destination);
  std::vector<VkImageBlit> shifted;
  dev->blit_image(
      command_buffer, source, source_layout, destination, destination_layout,
      region_count,
      ShiftRegions(region_count, regions,
                   source_top != 0 || destination_top != 0, &shifted,
                   [&](VkImageBlit* region) {
                     region->srcSubresource.mipLevel += source_top;
                     region->dstSubresource.mipLevel += destination_top;
                   }),
      filter);
}

void VulkanEtc2Emulation::CmdBlitImage2(VkDevice device,
                                        VkCommandBuffer command_buffer,
                                        const VkBlitImageInfo2* info) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->blit_image2 == nullptr) {
    return;
  }
  const std::uint32_t source_top =
      info == nullptr ? 0 : state_->TopLevelsOf(device, info->srcImage);
  const std::uint32_t destination_top =
      info == nullptr ? 0 : state_->TopLevelsOf(device, info->dstImage);
  if (source_top == 0 && destination_top == 0) {
    dev->blit_image2(command_buffer, info);
    return;
  }
  std::vector<VkImageBlit2> shifted;
  VkBlitImageInfo2 blit = *info;
  blit.pRegions = ShiftRegions(info->regionCount, info->pRegions, true,
                               &shifted, [&](VkImageBlit2* region) {
                                 region->srcSubresource.mipLevel += source_top;
                                 region->dstSubresource.mipLevel +=
                                     destination_top;
                               });
  dev->blit_image2(command_buffer, &blit);
}

void VulkanEtc2Emulation::CmdPipelineBarrier(
    VkDevice device, VkCommandBuffer command_buffer,
    VkPipelineStageFlags source_stage, VkPipelineStageFlags destination_stage,
    VkDependencyFlags flags, std::uint32_t memory_count,
    const VkMemoryBarrier* memory, std::uint32_t buffer_count,
    const VkBufferMemoryBarrier* buffers, std::uint32_t image_count,
    const VkImageMemoryBarrier* images) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->pipeline_barrier == nullptr) {
    return;
  }
  std::vector<VkImageMemoryBarrier> remapped;
  const auto* host_images = state_->RemapBarriers(
      device, command_buffer, image_count, images, &remapped);
  if (images != nullptr && host_images == nullptr) return;
  dev->pipeline_barrier(command_buffer, source_stage, destination_stage, flags,
                        memory_count, memory, buffer_count, buffers,
                        image_count, host_images);
}

namespace {

const VkDependencyInfo* RemapDependency(VulkanEtc2Emulation::State* state,
                                        VkDevice device,
                                        VkCommandBuffer command_buffer,
                                        const VkDependencyInfo* dependency,
                                        VkDependencyInfo* scratch,
                                        std::vector<VkImageMemoryBarrier2>* barriers);

}  // namespace

void VulkanEtc2Emulation::CmdPipelineBarrier2(
    VkDevice device, VkCommandBuffer command_buffer,
    const VkDependencyInfo* dependency) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->pipeline_barrier2 == nullptr) {
    return;
  }
  VkDependencyInfo remapped{};
  std::vector<VkImageMemoryBarrier2> barriers;
  const auto* host = RemapDependency(
      state_, device, command_buffer, dependency, &remapped, &barriers);
  if (dependency != nullptr && host == nullptr) return;
  dev->pipeline_barrier2(command_buffer, host);
}

void VulkanEtc2Emulation::CmdWaitEvents(
    VkDevice device, VkCommandBuffer command_buffer, std::uint32_t event_count,
    const VkEvent* events, VkPipelineStageFlags source_stage,
    VkPipelineStageFlags destination_stage, std::uint32_t memory_count,
    const VkMemoryBarrier* memory, std::uint32_t buffer_count,
    const VkBufferMemoryBarrier* buffers, std::uint32_t image_count,
    const VkImageMemoryBarrier* images) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->wait_events == nullptr) {
    return;
  }
  std::vector<VkImageMemoryBarrier> remapped;
  const auto* host_images = state_->RemapBarriers(
      device, command_buffer, image_count, images, &remapped);
  if (images != nullptr && host_images == nullptr) return;
  dev->wait_events(command_buffer, event_count, events, source_stage,
                   destination_stage, memory_count, memory, buffer_count,
                   buffers, image_count, host_images);
}

void VulkanEtc2Emulation::CmdWaitEvents2(
    VkDevice device, VkCommandBuffer command_buffer, std::uint32_t event_count,
    const VkEvent* events, const VkDependencyInfo* dependencies) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->wait_events2 == nullptr) {
    return;
  }
  if (dependencies == nullptr ||
      state_->top_images.load(std::memory_order_acquire) == 0) {
    dev->wait_events2(command_buffer, event_count, events, dependencies);
    return;
  }
  // Copied only once a dependency names an upscaled image.
  std::vector<VkDependencyInfo> infos;
  std::vector<std::vector<VkImageMemoryBarrier2>> barriers;
  for (std::uint32_t index = 0; index < event_count; ++index) {
    VkDependencyInfo remapped{};
    std::vector<VkImageMemoryBarrier2> local;
    const auto* host = RemapDependency(
        state_, device, command_buffer, &dependencies[index], &remapped, &local);
    if (host == nullptr) return;
    if (host == &dependencies[index]) {
      continue;
    }
    if (infos.empty()) {
      infos.assign(dependencies, dependencies + event_count);
      barriers.resize(event_count);
    }
    // Moving keeps the buffer `remapped` points at.
    barriers[index] = std::move(local);
    infos[index] = remapped;
  }
  dev->wait_events2(command_buffer, event_count, events,
                    infos.empty() ? dependencies : infos.data());
}

void VulkanEtc2Emulation::CmdSetEvent2(VkDevice device,
                                       VkCommandBuffer command_buffer,
                                       VkEvent event,
                                       const VkDependencyInfo* dependency) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->set_event2 == nullptr) {
    return;
  }
  VkDependencyInfo remapped{};
  std::vector<VkImageMemoryBarrier2> barriers;
  const auto* host = RemapDependency(
      state_, device, command_buffer, dependency, &remapped, &barriers);
  if (dependency != nullptr && host == nullptr) return;
  dev->set_event2(command_buffer, event, host);
}

namespace {

const VkDependencyInfo* RemapDependency(VulkanEtc2Emulation::State* state,
                                        VkDevice device,
                                        VkCommandBuffer command_buffer,
                                        const VkDependencyInfo* dependency,
                                        VkDependencyInfo* scratch,
                                        std::vector<VkImageMemoryBarrier2>* barriers) {
  if (dependency == nullptr) {
    return dependency;
  }
  const VkImageMemoryBarrier2* remapped = state->RemapBarriers(
      device, command_buffer, dependency->imageMemoryBarrierCount,
      dependency->pImageMemoryBarriers, barriers);
  if (dependency->pImageMemoryBarriers != nullptr && remapped == nullptr)
    return nullptr;
  if (remapped == dependency->pImageMemoryBarriers) {
    return dependency;
  }
  *scratch = *dependency;
  scratch->pImageMemoryBarriers = remapped;
  return scratch;
}

}  // namespace

void VulkanEtc2Emulation::CmdExecuteCommands(
    VkDevice device, VkCommandBuffer command_buffer, std::uint32_t count,
    const VkCommandBuffer* secondaries) {
  const HostDevice* dev = state_->Find(device);
  if (dev == nullptr || dev->execute_commands == nullptr) {
    return;
  }
  if (dev->emulated && secondaries != nullptr &&
      state_->has_commands.load(std::memory_order_acquire)) {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (std::uint32_t index = 0; index < count; ++index) {
      const auto secondary = state_->commands.find(secondaries[index]);
      if (secondary != state_->commands.end()) {
        const std::uint64_t span = secondary->second.next_order;
        CommandRecord& primary = state_->commands[command_buffer];
        primary.device = device;
        primary.secondaries.push_back(secondaries[index]);
        primary.secondary_orders.push_back(primary.next_order);
        primary.next_order += span;
      }
    }
  }
  dev->execute_commands(command_buffer, count, secondaries);
}

void VulkanEtc2Emulation::RegisterQueue(VkDevice device, VkQueue queue,
                                        std::uint32_t queue_family) {
  if (device == VK_NULL_HANDLE || queue == VK_NULL_HANDLE) {
    return;
  }
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->queue_families[queue] = {device, queue_family};
}

void VulkanEtc2Emulation::SetEncoderBuildWait(std::chrono::milliseconds wait) {
  state_->encoder_build_wait = wait;
}

namespace {

void ReportEncoder(const HostDevice& dev, bool encode_budget) {
  const bool built = dev.gpu->TranscodeBuilt();
  if (dev.bc_textures) {
    std::fprintf(stderr,
                 built ? "  [vulkan] ETC2/EAC textures stay compressed as "
                         "BC7/BC4/BC5\n"
                       : "  [vulkan] BC transcode unavailable or failed its "
                         "self-test; textures stay decoded\n");
  } else if (dev.bc_fallback) {
    std::fprintf(stderr,
                 built ? "  [vulkan] ETC2/EAC textures stay decoded until video "
                         "memory runs low\n"
                       : "  [vulkan] BC transcode unavailable or failed its "
                         "self-test; textures stay decoded even when video "
                         "memory runs low\n");
  }
  if (dev.bc_textures && !encode_budget) {
    std::fprintf(stderr, "  [vulkan] BC encode budget off\n");
  }
}

void ReportProbeFailure(const std::string& error) {
  std::fprintf(stderr,
               "  [vulkan] BC encode speed probe failed (%s); encodes "
               "are not budgeted\n",
               error.c_str());
}

void PrepareProbe(Etc2GpuDecoder& decoder, std::uint32_t queue_family,
                  const VkPhysicalDeviceMemoryProperties& memory) {
  std::string error;
  if (!decoder.PrepareSpeedProbe(queue_family, memory, true, &error)) {
    ReportProbeFailure(error);
  }
}

// Runs the next part of the speed probe. True once none is left, or when
// there is no probe.
bool StepProbe(HostDevice& dev, VkQueue queue, std::uint32_t upscale) {
  if (!dev.gpu->SpeedProbePrepared()) {
    return true;
  }
  const auto started = std::chrono::steady_clock::now();
  Etc2GpuSpeed speed;
  std::string error;
  const Etc2GpuDecoder::ProbeStep step =
      dev.gpu->StepSpeedProbe(queue, &speed, &error);
  dev.encoder_blocking += std::chrono::steady_clock::now() - started;
  switch (step) {
    case Etc2GpuDecoder::ProbeStep::kMore:
      return false;
    case Etc2GpuDecoder::ProbeStep::kDone:
      dev.speed = speed;
      std::fprintf(stderr,
                   "  [vulkan] BC encode speed: transcode %.1f ns/block "
                   "(fast %.1f), upscale %.1f ns/block; small texture upscale "
                   "%ux; encode budget on\n",
                   speed.transcode_ns, speed.fast_transcode_ns,
                   speed.upscale_ns, upscale);
      break;
    case Etc2GpuDecoder::ProbeStep::kFailed:
      ReportProbeFailure(error);
      break;
  }
  return true;
}

// Runs the built encoder's self-test on the queue and leaves its comparison
// in `encoder_test`, or none when it failed.
void StartEncoder(HostDevice& dev, VkQueue queue, bool encode_budget) {
  const auto started = std::chrono::steady_clock::now();
  std::string error;
  if (dev.encoder_build.get() &&
      !dev.gpu->SelfTest(queue, dev.decode_family, dev.memory, &error,
                         &dev.encoder_test)) {
    dev.gpu->DisableTranscode();
  }
  ReportEncoder(dev, encode_budget);
  dev.encoder_blocking += std::chrono::steady_clock::now() - started;
}

void EndEncoder(HostDevice& dev, bool passed) {
  Etc2GpuDecoder& decoder = *dev.gpu;
  if (passed) {
    decoder.EnableTranscode();
  } else {
    decoder.DisableTranscode();
  }
  const auto ms = [](auto span) {
    return static_cast<long long>(
        std::chrono::duration_cast<std::chrono::milliseconds>(span).count());
  };
  std::fprintf(stderr,
               "  [vulkan] BC7 encoder %s %lld ms after the device started; "
               "setup held the queue for %lld ms\n",
               decoder.CanTranscode() ? "ready" : "failed its self-test",
               ms(std::chrono::steady_clock::now() - dev.encoder_started),
               ms(dev.encoder_blocking));
}

}

bool VulkanEtc2Emulation::EnableGpuDecode(
    VkDevice device, VkQueue queue, std::uint32_t queue_family,
    Etc2GpuDecodePolicy policy) {
  HostDevice* dev = state_->FindMutable(device);
  if (dev == nullptr || !dev->emulated || queue == VK_NULL_HANDLE) {
    return false;
  }
  const auto premake_staging = [this, device](bool device_local) {
    if (state_->background_staging) {
      state_->RequestSpare(device, device_local);
    }
  };
  premake_staging(false);
  const auto enabled = [&premake_staging] {
    premake_staging(true);
    return true;
  };
  if (policy == Etc2GpuDecodePolicy::kDisabledByEnvironment ||
      GpuDecodeDisabledByEnvironment()) {
    std::fprintf(stderr,
                 "  [vulkan] ETC2 GPU decode off (MOCKTAIL_ETC2_GPU_DECODE=0)\n");
    return false;
  }
  if (policy == Etc2GpuDecodePolicy::kHaswellCpuFallback) {
    std::fprintf(stderr, "  [vulkan] ETC2 GPU decode off on Haswell; "
                         "decoding on the CPU (#28)\n");
    return false;
  }
  const auto reason = state_->gpu_decode_session.Reason(dev->physical_device);
  if (reason != Etc2GpuDecodeSession::BlockReason::kNone) {
    std::fprintf(stderr,
                 "  [vulkan] ETC2 GPU decode remains off after %s "
                 "on this physical device; decoding on the CPU\n",
                 reason == Etc2GpuDecodeSession::BlockReason::kDeviceLost
                     ? "device loss" : "failed self-test");
    return false;
  }
  if (dev->copy_buffer == nullptr || dev->create_command_pool == nullptr ||
      dev->destroy_command_pool == nullptr ||
      dev->allocate_command_buffers == nullptr ||
      dev->free_command_buffers == nullptr ||
      dev->begin_command_buffer == nullptr ||
      dev->end_command_buffer == nullptr || dev->pipeline_barrier == nullptr) {
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(state_->devices_mutex);
    if (state_->parked_gpu.device == device &&
        state_->parked_gpu.decode_family == queue_family &&
        state_->parked_gpu.decode_wave32 == dev->decode_wave32) {
      dev->gpu = std::move(state_->parked_gpu.gpu);
      dev->speed = state_->parked_gpu.speed;
      dev->decode_family = queue_family;
      state_->parked_gpu = {};
    }
  }
  if (dev->gpu != nullptr) {
    std::fprintf(stderr,
                 "  [vulkan] ETC2 GPU decode enabled; reusing the decoder%s of "
                 "the kept device (%s)\n",
                 dev->gpu->TranscodeBuilt() ? " and BC encoder" : "",
                 dev->gpu->DecodeWave32() ? "Wave32" : "driver default");
    return enabled();
  }
  const bool any_bc = dev->bc_textures || dev->bc_fallback;
  const bool background = any_bc && state_->encoder_build_wait.has_value();
  std::string error;
  auto make_decoder = [&](bool wave32) {
    auto candidate = Etc2GpuDecoder::Create(
        device, dev->get_device_proc_addr, &error, any_bc && !background,
        wave32);
    if (candidate != nullptr && !any_bc) candidate->DisableTranscode();
    return candidate;
  };
  std::unique_ptr<Etc2GpuDecoder> decoder = make_decoder(dev->decode_wave32);
  bool self_test_failed = false;
  if (decoder && !decoder->SelfTest(queue, queue_family, dev->memory, &error)) {
    self_test_failed = true;
    // A valid optional pipeline that fails the existing correctness check
    // must not be used. Try the normal GPU path before CPU fallback.
    const bool retry = decoder->DecodeWave32();
    decoder.reset();
    if (retry) {
      std::fprintf(stderr, "  [vulkan] ETC2 Wave32 self-test failed; "
                           "retrying driver default\n");
      error.clear();
      decoder = make_decoder(false);
      if (decoder && !decoder->SelfTest(queue, queue_family, dev->memory, &error))
        decoder.reset();
    }
  }
  if (decoder != nullptr && !any_bc) {
    std::fprintf(stderr, "  [vulkan] BC7 encoder not built; no texture is "
                         "kept as BC on this device\n");
  }
  if (decoder == nullptr) {
    // A failed self-test is not undone by recreating only the logical device.
    // A successful driver-default retry after Wave32 failure is still allowed.
    if (self_test_failed) {
      state_->gpu_decode_session.RecordFailedSelfTest(dev->physical_device);
    }
    std::fprintf(stderr,
                 "  [vulkan] ETC2 GPU decode unavailable (%s); decoding on "
                 "the CPU\n",
                 error.c_str());
    return false;
  }
  std::fprintf(stderr, "  [vulkan] ETC2 GPU decode enabled (%s)\n",
               decoder->DecodeWave32() ? "Wave32" : "driver default");
  dev->decode_family = queue_family;
  dev->gpu = std::move(decoder);
  Etc2GpuDecoder* const building = dev->gpu.get();
  const bool probes =
      dev->bc_textures && state_->encode_budget && building->CanScale();
  if (!background) {
    ReportEncoder(*dev, state_->encode_budget);
    if (probes && building->TranscodeBuilt()) {
      PrepareProbe(*building, queue_family, dev->memory);
      while (!StepProbe(*dev, queue, state_->upscale)) {
      }
      building->DropSpeedProbe();
    }
    return enabled();
  }
  dev->encoder_started = std::chrono::steady_clock::now();
  dev->encoder_build = std::async(
      std::launch::async,
      [building, probes, queue_family, memory = dev->memory] {
        if (!building->BuildTranscode()) {
          return false;
        }
        if (probes) {
          PrepareProbe(*building, queue_family, memory);
        }
        return true;
      });
  const std::chrono::milliseconds wait = *state_->encoder_build_wait;
  if (wait.count() > 0 &&
      dev->encoder_build.wait_for(wait) == std::future_status::ready) {
    StartEncoder(*dev, queue, state_->encode_budget);
    bool passed = false;
    if (dev->encoder_test) {
      while (!StepProbe(*dev, queue, state_->upscale)) {
      }
      building->DropSpeedProbe();
      passed = dev->encoder_test();
      dev->encoder_test = nullptr;
    }
    EndEncoder(*dev, passed);
    return enabled();
  }
  dev->encoder_pending.store(true, std::memory_order_release);
  state_->encoders_pending.fetch_add(1, std::memory_order_acq_rel);
  std::fprintf(stderr,
               "  [vulkan] BC7 encoder still compiling after %lld ms; textures "
               "load uncompressed until it is ready\n",
               static_cast<long long>(wait.count()));
  return enabled();
}

bool VulkanEtc2Emulation::EncoderBuilding(VkDevice device) {
  const HostDevice* dev = state_->FindMutable(device);
  if (dev == nullptr) {
    return false;
  }
  const auto running = [](const std::future<bool>& future) {
    return future.valid() &&
           future.wait_for(std::chrono::seconds(0)) != std::future_status::ready;
  };
  return running(dev->encoder_build) || running(dev->encoder_check);
}

bool VulkanEtc2Emulation::EncoderPending() const {
  return state_->encoders_pending.load(std::memory_order_acquire) > 0;
}

void VulkanEtc2Emulation::FinishEncoder(VkQueue queue) {
  if (queue == VK_NULL_HANDLE || !EncoderPending()) {
    return;
  }
  const auto ready = [](const std::future<bool>& future) {
    return future.wait_for(std::chrono::seconds(0)) ==
           std::future_status::ready;
  };
  State::QueueFamily owner;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto found = state_->queue_families.find(queue);
    if (found == state_->queue_families.end()) {
      return;
    }
    owner = found->second;
  }
  HostDevice* const dev = state_->FindMutable(owner.device);
  if (dev == nullptr ||
      !dev->encoder_pending.load(std::memory_order_acquire) ||
      owner.family != dev->decode_family ||
      dev->encoder_busy.exchange(true, std::memory_order_acq_rel)) {
    return;
  }
  struct Release {
    std::atomic<bool>& busy;
    ~Release() { busy.store(false, std::memory_order_release); }
  } release{dev->encoder_busy};
  bool passed = false;
  if (dev->encoder_check.valid()) {
    if (!ready(dev->encoder_check)) {
      return;
    }
    passed = dev->encoder_check.get();
  } else if (dev->encoder_test) {
    if (!StepProbe(*dev, queue, state_->upscale)) {
      return;
    }
    // Freeing the probe takes the driver a few ms, so it goes there too.
    dev->encoder_check = std::async(
        std::launch::async,
        [decoder = dev->gpu.get(), test = std::move(dev->encoder_test)] {
          decoder->DropSpeedProbe();
          return test();
        });
    dev->encoder_test = nullptr;
    return;
  } else {
    if (!ready(dev->encoder_build)) {
      return;
    }
    StartEncoder(*dev, queue, state_->encode_budget);
    if (dev->encoder_test) {
      return;
    }
  }
  if (dev->encoder_pending.exchange(false, std::memory_order_acq_rel)) {
    state_->encoders_pending.fetch_sub(1, std::memory_order_acq_rel);
  }
  EndEncoder(*dev, passed);
}

Etc2SubmitWait VulkanEtc2Emulation::PrepareSubmit(
    const VkCommandBuffer* command_buffers, std::uint32_t count,
    bool /*legacy_allow_async*/, VkQueue queue) {
  Etc2SubmitWait result;
  if (state_->staging_trim_due.load(std::memory_order_acquire)) {
    state_->TrimIdleStaging(TraceClockNanos());
  }
  if (command_buffers == nullptr || count == 0 ||
      !state_->has_commands.load(std::memory_order_acquire)) {
    return result;
  }
  // A recorded command buffer contains fixed staging offsets. Before
  // rewriting them, finish its previous GPU read, including secondaries.
  // Do not hold the mapping or state mutex across a driver wait.
  std::vector<std::shared_ptr<GpuReadCompletion>> previous;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto collect = [&](VkCommandBuffer command) {
      const auto it = state_->commands.find(command);
      if (it == state_->commands.end() || it->second.staging.empty()) return;
      const auto* dev = state_->Find(it->second.device);
      if (dev == nullptr || !dev->track_gpu_reads) return;
      if (std::find(result.staging_commands.begin(), result.staging_commands.end(),
                    command) != result.staging_commands.end()) return;
      result.staging_commands.push_back(command);
      if (it->second.gpu_read &&
          std::find(previous.begin(), previous.end(), it->second.gpu_read) ==
              previous.end()) previous.push_back(it->second.gpu_read);
    };
    for (std::uint32_t i = 0; i < count; ++i) {
      collect(command_buffers[i]);
      const auto record = state_->commands.find(command_buffers[i]);
      if (record != state_->commands.end())
        for (auto secondary : record->second.secondaries) collect(secondary);
    }
  }
  for (const auto& read : previous) {
    if (read->complete.load(std::memory_order_acquire)) continue;
    const auto* dev = state_->Find(read->device);
    const auto wait = dev ? DeviceProc<PFN_vkWaitForFences>(
        dev->get_device_proc_addr, read->device, "vkWaitForFences") : nullptr;
    // Diagnostic policy: never rewrite on a failed or unresolved wait.
    // Bound the wait because a legal future submission might unblock it.
    const VkResult status = wait ? wait(read->device, 1, &read->fence,
                                      VK_TRUE, 2'000'000'000ULL)
                                 : VK_ERROR_UNKNOWN;
    if (status != VK_SUCCESS) {
      LogFailure("previous GPU staging read did not complete");
      result.status = status == VK_TIMEOUT ? VK_ERROR_UNKNOWN : status;
      return result;
    }
    read->complete.store(true, std::memory_order_release);
  }
  std::unique_lock<std::mutex> mapping_lock(state_->mapping_mutex);
  struct Work {
    PendingUpload upload;
    std::uint8_t* source = nullptr;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkDeviceSize memory_offset = 0;
    bool host_cached = false;
  };
  std::vector<Work> work;
  std::vector<BlockCopy> block_copies;
  // Orders are per command buffer; command buffers follow in submit order.
  std::uint64_t submit_order = 0;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    if (!state_->CollectGpuDecodesLocked(command_buffers, count, queue,
                                         result.decode_commands, result.status)) {
      return result;
    }
    // A secondary's orders sit where vkCmdExecuteCommands recorded it.
    auto collect = [this, &work, &block_copies, &result](const CommandRecord& record,
                                                std::uint64_t base) {
      for (const BlockCopy& copy : record.block_copies) {
        block_copies.push_back(copy);
        block_copies.back().order += base;
      }
      for (const PendingUpload& upload : record.uploads) {
        const auto size = state_->buffer_sizes.find(upload.source);
        if (size != state_->buffer_sizes.end() &&
            size->second.device == upload.device &&
            (upload.source_offset > size->second.size ||
             upload.source_span > size->second.size - upload.source_offset)) {
          LogFailure("upload source lies outside its buffer");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        const auto binding = state_->buffers.find(upload.source);
        if (binding == state_->buffers.end() ||
            binding->second.device != upload.device) {
          LogFailure("upload source buffer has no tracked memory binding");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        Work item;
        item.upload = upload;
        item.upload.order += base;
        constexpr auto max_offset = std::numeric_limits<VkDeviceSize>::max();
        if (upload.source_offset > max_offset - binding->second.offset) {
          LogFailure("upload source offset overflows");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        const VkDeviceSize absolute =
            binding->second.offset + upload.source_offset;
        if (upload.source_span > max_offset - absolute) {
          LogFailure("upload source span overflows");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        auto mapping = state_->mappings.find(binding->second.memory);
        if (mapping != state_->mappings.end() &&
            mapping->second.device != upload.device) {
          mapping = state_->mappings.end();
        }
        auto allocation = state_->allocation_flags.find(binding->second.memory);
        if (allocation != state_->allocation_flags.end() &&
            allocation->second.device != upload.device) {
          allocation = state_->allocation_flags.end();
        }
        if (allocation != state_->allocation_flags.end() &&
            (absolute > allocation->second.size ||
             upload.source_span > allocation->second.size - absolute)) {
          LogFailure("upload source lies outside its memory allocation");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        const auto flags = allocation == state_->allocation_flags.end()
                               ? VkMemoryPropertyFlags{0}
                               : allocation->second.flags;
        item.host_cached = (flags & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) != 0;
        if (mapping == state_->mappings.end() &&
            allocation != state_->allocation_flags.end() &&
            (flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) == 0) {
          LogFailure(upload.keep_only
                         ? "kept no blocks of an upload the host cannot read"
                         : "upload source is in memory the host cannot read");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        if (mapping == state_->mappings.end()) {
          item.memory = binding->second.memory;
          item.memory_offset = absolute;
        } else if (mapping->second.data != nullptr &&
                   absolute >= mapping->second.offset &&
                   (mapping->second.size == VK_WHOLE_SIZE ||
                    (absolute - mapping->second.offset <=
                         mapping->second.size &&
                     upload.source_span <= mapping->second.size -
                                               (absolute -
                                                mapping->second.offset)))) {
          item.source = static_cast<std::uint8_t*>(mapping->second.data) +
                        (absolute - mapping->second.offset);
        } else {
          LogFailure("upload source lies outside the mapped range");
          if (!upload.keep_only) result.status = VK_ERROR_UNKNOWN;
          continue;
        }
        work.push_back(item);
      }
    };
    for (std::uint32_t index = 0; index < count; ++index) {
      const auto record = state_->commands.find(command_buffers[index]);
      if (record == state_->commands.end()) {
        continue;
      }
      const std::uint64_t base = submit_order;
      submit_order += record->second.next_order;
      collect(record->second, base);
      const CommandRecord& primary = record->second;
      for (std::size_t inner = 0; inner < primary.secondaries.size();
           ++inner) {
        const auto child = state_->commands.find(primary.secondaries[inner]);
        if (child != state_->commands.end()) {
          collect(child->second, base + primary.secondary_orders[inner]);
        }
      }
    }
  }
  // The recorded GPU copies still reference the staging slices. A missing
  // required CPU upload cannot be treated as a successful preparation.
  if (result.status != VK_SUCCESS ||
      (work.empty() && block_copies.empty())) {
    return result;
  }
  const auto* batch_device = work.empty() ? nullptr :
      state_->Find(work.front().upload.device);
  const bool haswell_batch = batch_device && batch_device->haswell_adaptive_upscale &&
      std::all_of(work.begin(), work.end(), [&](const Work& item) {
        return item.upload.device == batch_device->device;
      });
  const bool windowed = haswell_batch && !state_->overrides.enabled();
  const VkDeviceSize window_limit = std::max<VkDeviceSize>(1,
      std::min(state_->staging_block_bytes, kHaswellCpuDecodeWindowBytes));
  // The compressed snapshot and its uploads must use the same order.
  // In particular, secondaries are collected after their primary.
  if (windowed) {
    const auto earlier = [](const Work& a, const Work& b) {
      return a.upload.order < b.upload.order;
    };
    if (!std::is_sorted(work.begin(), work.end(), earlier))
      std::stable_sort(work.begin(), work.end(), earlier);
  }
  TraceScope trace_scope(ActiveProfileTrace(), "etc2 decode", "texture");
  // Mapped Vulkan memory is uncached or write-combined, which makes the
  // decoder's scattered byte reads and writes tens of times slower than on
  // heap memory. Compressed bytes are streamed into a heap scratch buffer,
  // decoded heap to heap, and the result streamed into the staging buffer.
  // Vulkan forbids mapping one memory object twice, so each unmapped source
  // memory is mapped once for the whole batch and unmapped after copying.
  struct TemporaryMapping {
    const HostDevice* dev = nullptr;
    std::uint8_t* data = nullptr;
  };
  std::unordered_map<VkDeviceMemory, TemporaryMapping> temporary;
  // Build the final owned upload and source arrays in one pass, rather than
  // allocating two intermediate vectors and walking them again.
  std::vector<PendingUpload> uploads;
  std::vector<const std::uint8_t*> sources;
  uploads.reserve(work.size());
  sources.reserve(work.size());
  VkDeviceSize compressed_total = 0;
  VkDeviceSize decoded_total = 0;
  bool all_cached = true;
  for (const Work& item : work) {
    const PendingUpload& upload = item.upload;
    const std::uint8_t* source = item.source;
    if (source == nullptr) {
      auto found = temporary.find(item.memory);
      if (found == temporary.end()) {
        const HostDevice* dev = state_->Find(upload.device);
        void* data = nullptr;
        const VkResult mapped = dev != nullptr && dev->map_memory != nullptr
            ? dev->map_memory(dev->device, item.memory, 0, VK_WHOLE_SIZE, 0,
                              &data)
            : VK_ERROR_UNKNOWN;
        if (mapped != VK_SUCCESS || data == nullptr) {
          LogFailure("could not map an unmapped upload source");
          if (mapped == VK_ERROR_DEVICE_LOST || !upload.keep_only) {
            // Queue submit cannot return VK_ERROR_MEMORY_MAP_FAILED.
            result.status =
                mapped == VK_ERROR_DEVICE_LOST ||
                        mapped == VK_ERROR_OUT_OF_HOST_MEMORY ||
                        mapped == VK_ERROR_OUT_OF_DEVICE_MEMORY
                    ? mapped : VK_ERROR_UNKNOWN;
            break;
          }
          continue;
        }
        found = temporary
                    .emplace(item.memory,
                             TemporaryMapping{
                                 dev, static_cast<std::uint8_t*>(data)})
                    .first;
      }
      source = found->second.data + item.memory_offset;
    }
    uploads.push_back(upload);
    sources.push_back(source);
    all_cached = all_cached && item.host_cached && item.source != nullptr;
    if (!detail::AddSize(compressed_total, upload.compressed, &compressed_total) ||
        !detail::AddSize(decoded_total, upload.decoded, &decoded_total)) {
      LogFailure("CPU decode batch size overflows");
      result.status = VK_ERROR_UNKNOWN;
      break;
    }
  }
  if (result.status != VK_SUCCESS) {
    for (const auto& [memory, mapping] : temporary) {
      if (mapping.dev->unmap_memory != nullptr) {
        mapping.dev->unmap_memory(mapping.dev->device, memory);
      }
    }
    return result;
  }
  trace_scope.Arg("uploads", static_cast<std::int64_t>(uploads.size()));
  trace_scope.Arg("compressed_bytes",
                  static_cast<std::int64_t>(compressed_total));
  trace_scope.Arg("decoded_bytes", static_cast<std::int64_t>(decoded_total));

  // Only one tightly packed, already mapped HOST_CACHED source may bypass
  // the gather; mapping_mutex protects that source until all workers finish.
  const bool direct_cached_source = all_cached && temporary.empty() &&
      uploads.size() == 1 &&
      uploads.front().source_span == uploads.front().compressed;
  std::lock_guard<std::mutex> scratch_lock(state_->scratch_mutex);
  state_->RefreshWorkerPressure();
  if (uploads.empty()) {
    state_->FillBlockCopies(block_copies);
    return result;
  }
  const std::uint8_t* compressed = nullptr;
  if (direct_cached_source) {
    compressed = sources.front();
    trace_scope.Arg("direct_cached_source", 1);
  } else {
    state_->scratch_source.EnsureSize(compressed_total);
    GatherCompressed(uploads, sources, state_->scratch_source.data());
    compressed = state_->scratch_source.data();
  }
  for (const auto& [memory, mapping] : temporary) {
    if (mapping.dev->unmap_memory != nullptr) {
      mapping.dev->unmap_memory(mapping.dev->device, memory);
    }
  }
  auto& stats = state_->cpu_scratch_stats;
  stats.last_batch_decoded = decoded_total;
  stats.last_window_decoded = decoded_total;
  if (windowed && decoded_total > window_limit) {
    // Reserve once for the largest possible window, not the whole submit.
    // Avoid vector growth rounding this allocation up on later windows.
    VkDeviceSize capacity = window_limit;
    for (const auto& upload : uploads)
      capacity = std::max(capacity, upload.decoded);
    if (state_->scratch_decoded.size() < capacity ||
        state_->scratch_decoded.capacity() > capacity) {
      std::vector<std::uint8_t>(capacity).swap(state_->scratch_decoded);
    }
    std::stable_sort(block_copies.begin(), block_copies.end(),
        [](const BlockCopy& a, const BlockCopy& b) { return a.order < b.order; });
    std::vector<PendingUpload> window_uploads;
    std::vector<BlockCopy> window_copies;
    VkDeviceSize source_offset = 0;
    std::size_t copy_begin = 0;
    stats.last_window_decoded = 0;
    for (std::size_t begin = 0; begin < uploads.size();) {
      VkDeviceSize decoded_bytes = 0;
      VkDeviceSize compressed_bytes = 0;
      std::size_t end = begin;
      while (end < uploads.size()) {
        const auto& upload = uploads[end];
        if (end != begin && (decoded_bytes >= window_limit ||
            upload.decoded > window_limit - decoded_bytes)) break;
        decoded_bytes += upload.decoded;
        compressed_bytes += upload.compressed;
        ++end;
      }
      // Copies with equal order precede uploads, just as DecodeAndEmit
      // does. Include any trailing copies in the final window.
      std::size_t copy_end = copy_begin;
      while (copy_end < block_copies.size() &&
             (end == uploads.size() ||
              block_copies[copy_end].order <= uploads[end - 1].order)) {
        ++copy_end;
      }
      window_uploads.assign(uploads.begin() + begin, uploads.begin() + end);
      window_copies.assign(block_copies.begin() + copy_begin,
                           block_copies.begin() + copy_end);
      state_->DecodeAndEmit(window_uploads, compressed + source_offset,
                            state_->scratch_decoded.data(), window_copies);
      stats.last_window_decoded = std::max(stats.last_window_decoded, decoded_bytes);
      source_offset += compressed_bytes;
      copy_begin = copy_end;
      begin = end;
    }
  } else {
    if (state_->scratch_decoded.size() < decoded_total) {
      state_->scratch_decoded.resize(decoded_total);
    }
    state_->DecodeAndEmit(uploads, compressed,
                          state_->scratch_decoded.data(), block_copies);
  }
  if (haswell_batch) {
    // Keep the small common case reusable; release oversized heap storage
    // only after all decode and emit workers have joined.
    if (state_->scratch_decoded.capacity() > window_limit)
      std::vector<std::uint8_t>().swap(state_->scratch_decoded);
    if (state_->scratch_source.size() > kHaswellCompressedScratchCacheBytes)
      state_->scratch_source.Reset();
    if (decoded_total > window_limit &&
        decoded_total > state_->cpu_scratch_logged_batch) {
      state_->cpu_scratch_logged_batch = decoded_total;
      std::fprintf(stderr,
          "  [vulkan] ETC2 CPU scratch batch %s, largest window %s, "
          "compressed snapshot %s, retained decoded %s, retained compressed %s\n",
          FormatBytes(decoded_total).c_str(),
          FormatBytes(stats.last_window_decoded).c_str(),
          FormatBytes(compressed_total).c_str(),
          FormatBytes(state_->scratch_decoded.capacity()).c_str(),
          FormatBytes(state_->scratch_source.size()).c_str());
    }
  }
  trace_scope.Arg("decoded_window_bytes",
                  static_cast<std::int64_t>(stats.last_window_decoded));
  return result;
}

bool VulkanEtc2Emulation::HasTrackedGpuReadCommands(
    VkDevice device, const VkCommandBuffer* commands, std::uint32_t count) const {
  const auto* dev = state_->Find(device);
  if (!dev || !dev->track_gpu_reads || !commands ||
      !state_->has_commands.load(std::memory_order_acquire)) return false;
  std::lock_guard<std::mutex> lock(state_->mutex);
  for (std::uint32_t i = 0; i < count; ++i) {
    const auto record = state_->commands.find(commands[i]);
    if (record == state_->commands.end()) continue;
    if (!record->second.staging.empty()) return true;
    for (auto secondary : record->second.secondaries) {
      const auto child = state_->commands.find(secondary);
      if (child != state_->commands.end() && !child->second.staging.empty())
        return true;
    }
  }
  return false;
}

std::unique_lock<std::mutex> VulkanEtc2Emulation::LockGpuReadSubmissions(
    VkDevice device) {
  const auto* dev = state_->Find(device);
  if (dev == nullptr || !dev->track_gpu_reads) return {};
  return std::unique_lock<std::mutex>(state_->gpu_read_submit_mutex);
}

VkResult VulkanEtc2Emulation::PollGpuReadDependencies(
    VkDevice device, const VkCommandBuffer* commands, std::uint32_t count) {
  const auto* dev = state_->Find(device);
  if (!dev || !dev->track_gpu_reads || !commands) return VK_SUCCESS;
  std::vector<std::shared_ptr<GpuReadCompletion>> pending;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto collect = [&](VkCommandBuffer command) {
      const auto it = state_->commands.find(command);
      if (it == state_->commands.end() || it->second.device != device ||
          it->second.staging.empty()) return;
      const auto& read = it->second.gpu_read;
      if (read && !read->complete.load(std::memory_order_acquire) &&
          std::find(pending.begin(), pending.end(), read) == pending.end())
        pending.push_back(read);
    };
    for (std::uint32_t i = 0; i < count; ++i) {
      collect(commands[i]);
      const auto it = state_->commands.find(commands[i]);
      if (it != state_->commands.end() && it->second.device == device)
        for (auto secondary : it->second.secondaries) collect(secondary);
    }
  }
  if (pending.empty()) return VK_SUCCESS;
  const auto get_status = DeviceProc<PFN_vkGetFenceStatus>(
      dev->get_device_proc_addr, device, "vkGetFenceStatus");
  if (!get_status) return VK_ERROR_UNKNOWN;
  VkResult result = VK_SUCCESS;
  for (const auto& read : pending) {
    const VkResult status = get_status(device, read->fence);
    if (status == VK_SUCCESS)
      read->complete.store(true, std::memory_order_release);
    else if (status == VK_NOT_READY)
      result = VK_NOT_READY;
    else
      return status;
  }
  return result;
}

VkResult VulkanEtc2Emulation::CollectCompletedGpuReads(VkDevice device) {
  const auto* dev = state_->Find(device);
  if (!dev || !dev->track_gpu_reads) return VK_SUCCESS;
  const auto get_status = DeviceProc<PFN_vkGetFenceStatus>(
      dev->get_device_proc_addr, device, "vkGetFenceStatus");
  const auto destroy = DeviceProc<PFN_vkDestroyFence>(
      dev->get_device_proc_addr, device, "vkDestroyFence");
  if (!get_status || !destroy) return VK_ERROR_UNKNOWN;
  std::vector<std::shared_ptr<GpuReadCompletion>> pending;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (const auto& read : state_->gpu_reads)
      if (read->device == device) pending.push_back(read);
  }
  VkResult error = VK_SUCCESS;
  for (const auto& read : pending) {
    if (!read->complete.load(std::memory_order_acquire)) {
      const VkResult status = get_status(device, read->fence);
      if (status == VK_SUCCESS)
        read->complete.store(true, std::memory_order_release);
      else if (status != VK_NOT_READY && error == VK_SUCCESS)
        error = status;
    }
    if (read->owned && read->complete.load(std::memory_order_acquire)) {
      destroy(device, read->fence, nullptr);
      read->owned = false;
    }
  }
  RetireCompletedOneTimeReads(device);
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    auto& reads = state_->gpu_reads;
    reads.erase(std::remove_if(reads.begin(), reads.end(),
        [&](const auto& read) {
          return read->device == device &&
                 read->complete.load(std::memory_order_acquire);
        }), reads.end());
  }
  ReleaseCommandBuffer(VK_NULL_HANDLE);
  return error;
}

VkResult VulkanEtc2Emulation::CreateGpuReadFence(
    VkDevice device, VkFence guest, VkFence* host) {
  *host = guest;
  const auto* dev = state_->Find(device);
  if (!dev || !dev->track_gpu_reads) return VK_ERROR_UNKNOWN;
  const auto wait = DeviceProc<PFN_vkWaitForFences>(
      dev->get_device_proc_addr, device, "vkWaitForFences");
  if (!wait) return VK_ERROR_UNKNOWN;
  const VkResult collected = CollectCompletedGpuReads(device);
  if (collected != VK_SUCCESS) return collected;
  if (guest != VK_NULL_HANDLE) return VK_SUCCESS;
  const auto create = DeviceProc<PFN_vkCreateFence>(
      dev->get_device_proc_addr, device, "vkCreateFence");
  VkFenceCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
  return create ? create(device, &info, nullptr, host) : VK_ERROR_UNKNOWN;
}

void VulkanEtc2Emulation::NoteGpuReadSubmission(VkDevice device,
    const std::vector<VkCommandBuffer>& commands, VkFence guest,
    VkFence host, VkResult result) {
  if (commands.empty() || host == VK_NULL_HANDLE) return;
  if (result != VK_SUCCESS) {
    if (guest == VK_NULL_HANDLE) {
      const auto* dev = state_->Find(device);
      const auto destroy = dev ? DeviceProc<PFN_vkDestroyFence>(
          dev->get_device_proc_addr, device, "vkDestroyFence") : nullptr;
      if (destroy) destroy(device, host, nullptr);
    }
    return;
  }
  auto read = std::make_shared<GpuReadCompletion>();
  read->device = device;
  read->fence = host;
  read->owned = guest == VK_NULL_HANDLE;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->gpu_reads.push_back(read);
  for (auto command : commands) {
    const auto it = state_->commands.find(command);
    if (it == state_->commands.end() || it->second.device != device) continue;
    it->second.gpu_read = read;
    const auto recording = state_->one_time_recordings.find(command);
    // Only retire CPU upload records. GPU decoder command ownership is
    // unchanged, even if its guest recording is marked one-time.
    if (recording != state_->one_time_recordings.end() &&
        recording->second == device && it->second.gpu_uploads.empty() &&
        it->second.decode_commands.empty() && !it->second.staging.empty())
      read->one_time_commands.push_back(command);
  }
}

void VulkanEtc2Emulation::RetireCompletedOneTimeReads(VkDevice device) {
  if (!state_->has_one_time_recordings.load(std::memory_order_acquire)) return;
  std::vector<Staging> released;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (const auto& read : state_->gpu_reads) {
      if (read->device != device ||
          !read->complete.load(std::memory_order_acquire)) continue;
      for (VkCommandBuffer command : read->one_time_commands) {
        const auto it = state_->commands.find(command);
        const auto recording = state_->one_time_recordings.find(command);
        if (it == state_->commands.end() || it->second.gpu_read != read ||
            recording == state_->one_time_recordings.end() ||
            recording->second != device) continue;
        auto& staging = it->second.staging;
        released.insert(released.end(), staging.begin(), staging.end());
        state_->commands.erase(it);
        state_->one_time_recordings.erase(recording);
      }
      read->one_time_commands.clear();
    }
    state_->has_commands.store(!state_->commands.empty(),
                               std::memory_order_release);
    state_->has_one_time_recordings.store(!state_->one_time_recordings.empty(),
                                         std::memory_order_release);
  }
  if (!released.empty()) {
    VkDeviceSize bytes = 0;
    for (const auto& range : released) bytes += range.bytes;
    state_->ReleaseStaging(released);
    // Only report large retired batches. The regular submit path stays quiet.
    if (bytes >= kHaswellCpuDecodeWindowBytes) {
      const auto usage = StagingBytes(device);
      std::fprintf(stderr,
          "  [vulkan] ETC2 one-time staging retired %s; capacity %s, "
          "reserved %s, recorded/no-fence %s, pending %s, completed %s, "
          "unclassified %s\n",
          FormatBytes(bytes).c_str(), FormatBytes(usage.capacity).c_str(),
          FormatBytes(usage.reserved).c_str(),
          FormatBytes(usage.recorded_no_fence).c_str(),
          FormatBytes(usage.pending).c_str(),
          FormatBytes(usage.completed).c_str(),
          FormatBytes(usage.unclassified).c_str());
    }
  }
}

void VulkanEtc2Emulation::CompleteGpuReadFence(VkDevice device, VkFence fence) {
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    for (const auto& read : state_->gpu_reads)
      if (read->device == device && !read->owned && read->fence == fence)
        read->complete.store(true, std::memory_order_release);
  }
  RetireCompletedOneTimeReads(device);
  ReleaseCommandBuffer(VK_NULL_HANDLE);
}

bool VulkanEtc2Emulation::HasCommands() const {
  return state_->has_commands.load(std::memory_order_acquire) ||
         state_->has_parked_releases.load(std::memory_order_acquire);
}

bool VulkanEtc2Emulation::HasCommandRecordings() const {
  return HasCommands() ||
         state_->has_one_time_recordings.load(std::memory_order_acquire);
}

void VulkanEtc2Emulation::BeginCommandBuffer(
    VkDevice device, VkCommandBuffer command_buffer,
    VkCommandBufferUsageFlags flags) {
  ReleaseCommandBuffer(command_buffer);
  const auto* dev = state_->Find(device);
  if (!dev || !dev->track_gpu_reads || !dev->haswell_adaptive_upscale ||
      !(flags & VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT) ||
      (flags & VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT)) return;
  std::lock_guard<std::mutex> lock(state_->mutex);
  state_->one_time_recordings[command_buffer] = device;
  state_->has_one_time_recordings.store(true, std::memory_order_release);
}

void VulkanEtc2Emulation::ReleaseCommandBuffer(VkCommandBuffer command_buffer) {
  if (!HasCommandRecordings()) {
    return;
  }
  // A pending GPU read keeps its staging and decode commands parked rather
  // than making every reset block on a fence.
  std::vector<Staging> doomed;
  std::vector<DecodeCommands> decode_commands;
  bool released = false;
  {
    std::lock_guard<std::mutex> lock(state_->mutex);
    const auto take = [&](std::vector<Staging>* staging,
                          std::vector<DecodeCommands>* decode) {
      doomed.insert(doomed.end(), staging->begin(), staging->end());
      decode_commands.insert(decode_commands.end(), decode->begin(),
                             decode->end());
      released = true;
    };
    auto& parked = state_->parked_releases;
    for (auto it = parked.begin(); it != parked.end();) {
      if (it->gpu_read &&
          !it->gpu_read->complete.load(std::memory_order_acquire)) {
        ++it;
        continue;
      }
      take(&it->staging, &it->decode_commands);
      it = parked.erase(it);
    }
    if (command_buffer != VK_NULL_HANDLE &&
        state_->one_time_recordings.erase(command_buffer) != 0) {
      state_->has_one_time_recordings.store(!state_->one_time_recordings.empty(),
                                           std::memory_order_release);
    }
    const auto record = state_->commands.find(command_buffer);
    if (record != state_->commands.end()) {
      CommandRecord& command = record->second;
      if (command.gpu_read &&
          !command.gpu_read->complete.load(std::memory_order_acquire)) {
        parked.push_back({std::move(command.staging),
                          std::move(command.decode_commands),
                          std::move(command.gpu_read)});
      } else {
        take(&command.staging, &command.decode_commands);
      }
      state_->commands.erase(record);
      state_->has_commands.store(!state_->commands.empty(),
                                 std::memory_order_release);
    }
    state_->has_parked_releases.store(!parked.empty(),
                                      std::memory_order_release);
  }
  if (released) {
    state_->FreeDecodeCommands(decode_commands);
    state_->ReleaseStaging(doomed);
  }
}

}  // namespace mocktail::graphics
