#ifndef MOCKTAIL_GRAPHICS_VULKAN_ETC2_EMULATION_H_
#define MOCKTAIL_GRAPHICS_VULKAN_ETC2_EMULATION_H_

#include <vulkan/vulkan.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <vector>

#include "mocktail/graphics/etc2_decoder.h"
#include "mocktail/graphics/etc2_gpu_decoder.h"

namespace mocktail::graphics {

// Host format that stores a decoded ETC2/EAC image, with its block encoding.
struct Etc2EmulatedFormat {
  VkFormat host_format = VK_FORMAT_UNDEFINED;
  EtcFormat etc_format = EtcFormat::kEtc2Rgb8;
};

// Maps an ETC2/EAC Vulkan format to its decoded host format. Returns false for
// every other format.
bool LookupEmulatedEtc2Format(VkFormat format, Etc2EmulatedFormat* out);

// Format features reported for an emulated ETC2/EAC format: the host format's
// sampling and transfer features only, as for a native compressed format.
VkFormatFeatureFlags EmulatedEtc2FormatFeatures(
    VkFormatFeatureFlags host_features);

// Staging bytes consumed and decoded bytes produced by one 2D upload region.
// Returns false for an empty extent, a depth other than 1, or no layers.
bool Etc2UploadByteCounts(EtcFormat format, const VkExtent3D& extent,
                          std::uint32_t layer_count, VkDeviceSize* compressed,
                          VkDeviceSize* decoded);

// Sums every mip level and layer; a `scale` above 1 adds log2(scale) host
// levels above level 0, up to `scale` times its width and height.
bool Etc2ImageByteCounts(EtcFormat format, const VkExtent3D& extent,
                         std::uint32_t mip_levels, std::uint32_t layers,
                         std::uint32_t scale, VkDeviceSize* compressed,
                         VkDeviceSize* decoded);

struct EmulatedTextureBytes {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
};

// CPU scratch allocation sizes, not driver residency or process RSS.
struct Etc2CpuScratchBytes {
  VkDeviceSize last_batch_decoded = 0;
  VkDeviceSize last_window_decoded = 0;
  VkDeviceSize retained_compressed = 0;
  VkDeviceSize retained_decoded = 0;
};

// Staging allocator accounting, not driver-resident memory. A reserved
// range can be larger than the upload due to alignment. No-fence ranges
// include unsubmitted recordings and paths without GPU read tracking.
struct Etc2StagingBytes {
  VkDeviceSize capacity = 0;
  VkDeviceSize reserved = 0;
  VkDeviceSize recorded_no_fence = 0;
  VkDeviceSize pending = 0;
  VkDeviceSize completed = 0;
  VkDeviceSize unclassified = 0;
};

// Whether emulated ETC2 is reported to the application as a supported
// feature, from the MOCKTAIL_ADVERTISE_ETC2 value: "0" hides it, anything
// else (or unset) reports it. Hidden ETC2 still decodes ETC2 images the
// application creates; it only steers the application toward other formats.
bool Etc2SupportAdvertised(const char* value);
bool Etc2SupportAdvertised();

// Whether ETC2/EAC images are kept compressed as BC7/BC4/BC5 where the GPU
// supports it, from the MOCKTAIL_ETC2_BC_TRANSCODE value: "0" keeps them
// decoded, anything else (or unset) transcodes.
bool Etc2BcTranscodeEnabled(const char* value);

// Whether the GPU may encode BC textures. Software Vulkan encodes about a
// hundred times slower than a GPU. Our BC7 encoder hangs Haswell's GPU and the
// device is lost; Ivy Bridge, Bay Trail and Cherry View, on the same Mesa
// driver, are skipped with it, matched by PCI ID.
bool GpuBcTranscodeSupported(const VkPhysicalDeviceProperties& properties);

// Haswell needs fresh host devices and swapchains across guest recreation.
// Independent of the GPU decoder override.
bool VulkanHostObjectReuseSupported(const VkPhysicalDeviceProperties& properties);

// Same-surface Vulkan text compositing defaults on for every GPU.
// "0" disables it for diagnostic isolation.
bool VulkanTextOverlaySupported(const char* value);

// Independent of the BC encoder policy: only Haswell defaults to CPU ETC2
// decode (#28). "0" disables GPU decode everywhere; exact "1" explicitly
// opts into the existing GPU decoder on Haswell for diagnostic use.
enum class Etc2GpuDecodePolicy {
  kEnabled,
  kDisabledByEnvironment,
  kHaswellCpuFallback,
};
Etc2GpuDecodePolicy SelectEtc2GpuDecodePolicy(
    const VkPhysicalDeviceProperties& properties, const char* value);

// Factor for ETC2 colour images up to kSmallTextureMaxExtent: 1 leaves them;
// 2, 4 or 8 add log2(factor) levels above the image's own, upscaled from
// level 0. 4 unless MOCKTAIL_SMALL_TEXTURE_UPSCALE holds a number, which is
// clamped to 1..8 and rounded down to a power of two.
inline constexpr std::uint32_t kSmallTextureMaxExtent = 64;
std::uint32_t SmallTextureUpscale(const char* value);

// The larger of `upscale` and `override_upscale`, each within its max extent.
std::uint32_t SmallTextureScale(std::uint32_t width, std::uint32_t height,
                                std::uint32_t upscale,
                                std::uint32_t override_upscale);

// Every mip level and layer, plus the levels a `scale` above 1 adds.
VkDeviceSize Etc2HostBlockCount(const VkExtent3D& extent,
                                std::uint32_t mip_levels, std::uint32_t layers,
                                std::uint32_t scale);

// GPU-time token bucket. A cost above the burst runs from a full bucket and
// leaves it negative until wall time pays it back. Take asks before work is
// planned; Charge books work already recorded, down to four bursts of debt;
// Refund returns a Take whose work never ran.
inline constexpr double kEncodeBudgetShare = 0.1;
inline constexpr double kEncodeBudgetBurstNs = 16e6;
class Etc2EncodeBudget {
 public:
  Etc2EncodeBudget(double share, double burst_ns)
      : share_(share), burst_ns_(burst_ns), available_ns_(burst_ns) {}
  bool Take(double cost_ns, std::uint64_t now_ns);
  void Charge(double cost_ns, std::uint64_t now_ns);
  void Refund(double cost_ns);

 private:
  void Refill(std::uint64_t now_ns);

  double share_;
  double burst_ns_;
  double available_ns_;
  std::uint64_t last_ns_ = 0;
};

// Staging for decoded uploads is carved out of host-visible blocks this
// large; an upload that needs more gets a block of its own.
inline constexpr VkDeviceSize kEtc2StagingBlockBytes = 16 * 1024 * 1024;

// Empty staging blocks over the four kept are freed after this long idle,
// so a loading burst reuses the last burst's blocks.
inline constexpr std::uint64_t kEtc2StagingIdleNs = 30'000'000'000;

// CPU uploads are complete when PrepareSubmit returns. The semaphore/value
// fields remain temporarily for source compatibility with the old tests;
// production never returns an emulation-owned timeline wait.
struct Etc2SubmitWait {
  VkSemaphore semaphore = VK_NULL_HANDLE;
  std::uint64_t value = 0;
  std::vector<VkCommandBuffer> decode_commands;
  VkResult status = VK_SUCCESS;
  // Legacy test compatibility; synchronous preparation never publishes a ticket.
  std::uint64_t source_read_ticket = 0;
  // Recorded staging slices that the forwarded GPU submission will read.
  std::vector<VkCommandBuffer> staging_commands;
};

// How many times this process has hit the ETC2 failure `message`, including
// the times past its log cap.
std::uint64_t Etc2FailureCount(const char* message);

// Reports ETC2/EAC support on hosts without native ETC2 (desktop GPUs) and
// stores those textures decoded. Images are created with the host format;
// each staged upload into one is redirected to a host-visible staging buffer
// that is filled by decoding the application's staging bytes when the
// command buffer is submitted. Every submit decodes again, as a native copy
// re-reads its source on each execution.
// Staging ranges live until their command buffer is begun, reset or freed.
// Tracked Haswell CPU one-time recordings may release them earlier, after
// confirmed completion of the submitted recording.
// MOCKTAIL_DISABLE_ETC2_EMULATION=1 turns the emulation off.
class VulkanEtc2Emulation final {
 public:
  // `background_staging` makes staging blocks ahead of the uploads and frees
  // idle ones on a thread of its own, off the recording thread.
  explicit VulkanEtc2Emulation(
      VkDeviceSize staging_block_bytes = kEtc2StagingBlockBytes,
      std::uint64_t staging_idle_ns = kEtc2StagingIdleNs,
      bool background_staging = true);
  ~VulkanEtc2Emulation();
  VulkanEtc2Emulation(const VulkanEtc2Emulation&) = delete;
  VulkanEtc2Emulation& operator=(const VulkanEtc2Emulation&) = delete;

  // True when this physical device lacks native ETC2 and emulation is on.
  bool PhysicalDeviceNeedsEmulation(VkPhysicalDevice physical_device,
                                    PFN_vkGetPhysicalDeviceFeatures host);

  // The legacy_timeline argument is ignored; CPU decoding is synchronous.
  // `bc_textures`: the device has textureCompressionBC enabled, so once the
  // transcode self-test passes, images become BC7/BC4/BC5. Upscaled images,
  // texture overrides, and usages or flags BC lacks stay decoded.
  // `bc_fallback`: textureCompressionBC is enabled but `bc_textures` is off,
  // so new images are BC only while video memory is low.
  // Desktop Haswell uses a smaller adaptive enlargement budget.
  void RegisterDevice(VkDevice device, VkPhysicalDevice physical_device,
                      bool emulated,
                      const VkPhysicalDeviceMemoryProperties& memory,
                      PFN_vkGetDeviceProcAddr get_device_proc_addr,
                      bool legacy_timeline = false,
                      bool bc_textures = false, bool bc_fallback = false,
                      bool decode_wave32 = false,
                      bool track_gpu_reads = false,
                      bool haswell_adaptive_upscale = false);
  // False when VK_EXT_memory_budget is unavailable. With it, small texture
  // upscaling also leaves a tenth of video memory, and at least 96 MiB, free
  // by the driver's count.
  using MemoryBudgetQuery =
      std::function<bool(VkPhysicalDeviceMemoryBudgetPropertiesEXT*)>;
  void SetMemoryBudgetQuery(VkDevice device, MemoryBudgetQuery query);
  // `park_gpu_decoder` keeps a ready decoder for the next EnableGpuDecode on
  // the same kept VkDevice. It owns objects on that device, so
  // DropParkedGpuDecoder must run before the device is destroyed.
  // A lost device with an active GPU decoder is not eligible for GPU decode
  // again on this physical device during this emulation session.
  void DestroyDevice(VkDevice device, bool park_gpu_decoder = false,
                     bool device_lost = false);
  void DropParkedGpuDecoder(VkDevice device);

  void RegisterQueue(VkDevice device, VkQueue queue,
                     std::uint32_t queue_family);
  bool EnableGpuDecode(
      VkDevice device, VkQueue queue, std::uint32_t queue_family,
      Etc2GpuDecodePolicy policy = Etc2GpuDecodePolicy::kEnabled);
  void SetEncoderBuildWait(std::chrono::milliseconds wait);
  bool EncoderPending() const;
  bool EncoderBuilding(VkDevice device);
  void FinishEncoder(VkQueue queue);

  VkResult CreateImage(VkDevice device, const VkImageCreateInfo* create_info,
                       const VkAllocationCallbacks* allocator, VkImage* image);
  void DestroyImage(VkDevice device, VkImage image,
                    const VkAllocationCallbacks* allocator);
  VkResult CreateImageView(VkDevice device,
                           const VkImageViewCreateInfo* create_info,
                           const VkAllocationCallbacks* allocator,
                           VkImageView* view);
  // A sampler's minLod and maxLod count the application's levels. On a view
  // that includes an upscaled image's top levels, a sampler with minLod above
  // 0 or a finite maxLod is swapped for a copy with those clamps shifted by
  // them; a minLod of 0 stays 0. Immutable samplers and separate sampler
  // descriptors can't be paired with a view and keep theirs.
  VkResult CreateSampler(VkDevice device, const VkSamplerCreateInfo* create_info,
                         const VkAllocationCallbacks* allocator,
                         VkSampler* sampler);
  // Logs clamped samplers baked into the layout, which can't be swapped.
  VkResult CreateDescriptorSetLayout(
      VkDevice device, const VkDescriptorSetLayoutCreateInfo* create_info,
      const VkAllocationCallbacks* allocator, VkDescriptorSetLayout* layout);
  // Called after a successful vkAllocateMemory, so the CPU never maps memory
  // the host cannot read.
  VkResult CreateBuffer(VkDevice device, const VkBufferCreateInfo* info,
                        const VkAllocationCallbacks* allocator, VkBuffer* buffer);
  // Desktop Haswell: reject provably invalid known vertex/index binding
  // ranges as a recording error. Unknown handles remain host-controlled.
  bool ValidateGeometryBindings(VkDevice device, VkCommandBuffer command_buffer,
                                std::uint32_t count, const VkBuffer* buffers,
                                const VkDeviceSize* offsets,
                                const VkDeviceSize* sizes = nullptr);
  void TrackAllocation(VkDevice device, const VkMemoryAllocateInfo* info,
                       VkDeviceMemory memory);
  VkResult BindBufferMemory(VkDevice device, VkBuffer buffer,
                            VkDeviceMemory memory, VkDeviceSize offset);
  VkResult BindBufferMemory2(VkDevice device, std::uint32_t count,
                             const VkBindBufferMemoryInfo* infos);
  VkResult MapMemory(VkDevice device, VkDeviceMemory memory,
                     VkDeviceSize offset, VkDeviceSize size,
                     VkMemoryMapFlags flags, void** data);
  VkResult MapMemory2(VkDevice device, const VkMemoryMapInfo* info,
                      void** data);
  void UnmapMemory(VkDevice device, VkDeviceMemory memory);
  VkResult UnmapMemory2(VkDevice device, const VkMemoryUnmapInfo* info);
  void FreeMemory(VkDevice device, VkDeviceMemory memory,
                  const VkAllocationCallbacks* allocator);
  void DestroyBuffer(VkDevice device, VkBuffer buffer,
                     const VkAllocationCallbacks* allocator);
  void CmdCopyBufferToImage(VkDevice device, VkCommandBuffer command_buffer,
                            VkBuffer source, VkImage destination,
                            VkImageLayout layout, std::uint32_t region_count,
                            const VkBufferImageCopy* regions);
  void CmdCopyBufferToImage2(VkDevice device, VkCommandBuffer command_buffer,
                             const VkCopyBufferToImageInfo2* info);
  void CmdCopyImage(VkDevice device, VkCommandBuffer command_buffer,
                    VkImage source, VkImageLayout source_layout,
                    VkImage destination, VkImageLayout destination_layout,
                    std::uint32_t region_count, const VkImageCopy* regions);
  void CmdCopyImage2(VkDevice device, VkCommandBuffer command_buffer,
                     const VkCopyImageInfo2* info);
  // Readbacks and blits from an upscaled image read its own levels.
  void CmdCopyImageToBuffer(VkDevice device, VkCommandBuffer command_buffer,
                            VkImage source, VkImageLayout layout,
                            VkBuffer destination, std::uint32_t region_count,
                            const VkBufferImageCopy* regions);
  void CmdCopyImageToBuffer2(VkDevice device, VkCommandBuffer command_buffer,
                             const VkCopyImageToBufferInfo2* info);
  void CmdBlitImage(VkDevice device, VkCommandBuffer command_buffer,
                    VkImage source, VkImageLayout source_layout,
                    VkImage destination, VkImageLayout destination_layout,
                    std::uint32_t region_count, const VkImageBlit* regions,
                    VkFilter filter);
  void CmdBlitImage2(VkDevice device, VkCommandBuffer command_buffer,
                     const VkBlitImageInfo2* info);
  // Image barriers on an upscaled image move onto its host levels.
  void CmdPipelineBarrier(VkDevice device, VkCommandBuffer command_buffer,
                          VkPipelineStageFlags source_stage,
                          VkPipelineStageFlags destination_stage,
                          VkDependencyFlags flags, std::uint32_t memory_count,
                          const VkMemoryBarrier* memory,
                          std::uint32_t buffer_count,
                          const VkBufferMemoryBarrier* buffers,
                          std::uint32_t image_count,
                          const VkImageMemoryBarrier* images);
  void CmdPipelineBarrier2(VkDevice device, VkCommandBuffer command_buffer,
                           const VkDependencyInfo* dependency);
  void CmdWaitEvents(VkDevice device, VkCommandBuffer command_buffer,
                     std::uint32_t event_count, const VkEvent* events,
                     VkPipelineStageFlags source_stage,
                     VkPipelineStageFlags destination_stage,
                     std::uint32_t memory_count, const VkMemoryBarrier* memory,
                     std::uint32_t buffer_count,
                     const VkBufferMemoryBarrier* buffers,
                     std::uint32_t image_count,
                     const VkImageMemoryBarrier* images);
  void CmdWaitEvents2(VkDevice device, VkCommandBuffer command_buffer,
                      std::uint32_t event_count, const VkEvent* events,
                      const VkDependencyInfo* dependencies);
  // Remapped like vkCmdWaitEvents2, whose dependency must match this one.
  void CmdSetEvent2(VkDevice device, VkCommandBuffer command_buffer,
                    VkEvent event, const VkDependencyInfo* dependency);
  void DestroySampler(VkDevice device, VkSampler sampler,
                      const VkAllocationCallbacks* allocator);
  void DestroyImageView(VkDevice device, VkImageView view,
                        const VkAllocationCallbacks* allocator);
  void UpdateDescriptorSets(VkDevice device, std::uint32_t write_count,
                            const VkWriteDescriptorSet* writes,
                            std::uint32_t copy_count,
                            const VkCopyDescriptorSet* copies);
  void CmdPushDescriptorSet(VkDevice device, VkCommandBuffer command_buffer,
                            VkPipelineBindPoint bind_point,
                            VkPipelineLayout layout, std::uint32_t set,
                            std::uint32_t write_count,
                            const VkWriteDescriptorSet* writes);
  VkResult CreateDescriptorUpdateTemplate(
      VkDevice device, const VkDescriptorUpdateTemplateCreateInfo* create_info,
      const VkAllocationCallbacks* allocator,
      VkDescriptorUpdateTemplate* update_template);
  void DestroyDescriptorUpdateTemplate(VkDevice device,
                                       VkDescriptorUpdateTemplate update_template,
                                       const VkAllocationCallbacks* allocator);
  void UpdateDescriptorSetWithTemplate(VkDevice device, VkDescriptorSet set,
                                       VkDescriptorUpdateTemplate update_template,
                                       const void* data);
  void CmdPushDescriptorSetWithTemplate(
      VkDevice device, VkCommandBuffer command_buffer,
      VkDescriptorUpdateTemplate update_template, VkPipelineLayout layout,
      std::uint32_t set, const void* data);
  void CmdExecuteCommands(VkDevice device, VkCommandBuffer command_buffer,
                          std::uint32_t count,
                          const VkCommandBuffer* secondaries);

  // Decodes every upload recorded into these command buffers and the
  // secondary command buffers they execute.
  //
  // All CPU source reads and writes complete before returning. The legacy
  // async argument is ignored. GPU decode commands may still be prepended.
  Etc2SubmitWait PrepareSubmit(const VkCommandBuffer* command_buffers,
                               std::uint32_t count, bool legacy_allow_async = false,
                               VkQueue queue = VK_NULL_HANDLE);
  // Serialize preparation, forwarding and fence retirement on tracked devices.
  bool HasTrackedGpuReadCommands(VkDevice device,
      const VkCommandBuffer* commands, std::uint32_t count) const;
  std::unique_lock<std::mutex> LockGpuReadSubmissions(VkDevice device);
  // Caller holds the staging transaction lock. Poll rather than wait so
  // another tracked submit can satisfy an earlier queue dependency.
  VkResult PollGpuReadDependencies(VkDevice device,
      const VkCommandBuffer* commands, std::uint32_t count);
  // Caller holds the staging transaction lock. Collect only signalled fences;
  // a queue-idle result is not completion proof for other queues.
  VkResult CollectCompletedGpuReads(VkDevice device);
  VkResult CreateGpuReadFence(VkDevice device, VkFence guest, VkFence* host);
  void NoteGpuReadSubmission(VkDevice device,
      const std::vector<VkCommandBuffer>& commands, VkFence guest,
      VkFence host, VkResult result);
  void CompleteGpuReadFence(VkDevice device, VkFence fence);
  // Called after a successful host begin. Preserve one-time intent for the
  // new recording only, never from a recycled command-buffer handle.
  void BeginCommandBuffer(VkDevice device, VkCommandBuffer command_buffer,
                          VkCommandBufferUsageFlags flags);
  // Retire staging only after its tracked GPU reads complete.
  void ReleaseCommandBuffer(VkCommandBuffer command_buffer);
  bool HasCommands() const;
  // Includes flag-only recordings that need pool reset/free bookkeeping.
  bool HasCommandRecordings() const;
  // Waits for the staging blocks being made or freed in the background.
  void FinishStagingWork();

  // Traced as the "emulated texture (MB)" and "compressed texture (MB)"
  // counters.
  EmulatedTextureBytes TextureBytes() const;
  Etc2CpuScratchBytes CpuScratchBytes() const;
  Etc2StagingBytes StagingBytes(VkDevice device = VK_NULL_HANDLE) const;
  // The startup speed probe's result; zero when it did not run.
  Etc2GpuSpeed GpuSpeed(VkDevice device) const;
  // The encode budget was dry when `image` was created, so its BC encodes
  // take the fast path.
  bool EncodesFast(VkImage image) const;

  struct State;

 private:
  // Caller holds the tracked submission transaction lock.
  void RetireCompletedOneTimeReads(VkDevice device);
  State* state_;
};

}  // namespace mocktail::graphics

#endif  // MOCKTAIL_GRAPHICS_VULKAN_ETC2_EMULATION_H_
