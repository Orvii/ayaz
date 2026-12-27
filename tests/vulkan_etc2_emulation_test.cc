#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include "mocktail/graphics/etc2_decoder.h"
#include "mocktail/graphics/texture_override.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

namespace mocktail::graphics {
namespace {

void ExpectMapping(VkFormat format, VkFormat host, EtcFormat etc) {
  Etc2EmulatedFormat mapped;
  ASSERT_TRUE(LookupEmulatedEtc2Format(format, &mapped)) << format;
  EXPECT_EQ(mapped.host_format, host) << format;
  EXPECT_EQ(mapped.etc_format, etc) << format;
}

TEST(VulkanEtc2EmulationTest, MapsEveryEtc2AndEacFormat) {
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM,
                EtcFormat::kEtc2Rgb8);
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB,
                EtcFormat::kEtc2Rgb8);
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8A1_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM,
                EtcFormat::kEtc2Rgb8A1);
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8A1_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB,
                EtcFormat::kEtc2Rgb8A1);
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK, VK_FORMAT_R8G8B8A8_UNORM,
                EtcFormat::kEtc2Rgba8);
  ExpectMapping(VK_FORMAT_ETC2_R8G8B8A8_SRGB_BLOCK, VK_FORMAT_R8G8B8A8_SRGB,
                EtcFormat::kEtc2Rgba8);
  ExpectMapping(VK_FORMAT_EAC_R11_UNORM_BLOCK, VK_FORMAT_R16_UNORM,
                EtcFormat::kEacR11);
  ExpectMapping(VK_FORMAT_EAC_R11_SNORM_BLOCK, VK_FORMAT_R16_SNORM,
                EtcFormat::kEacR11Signed);
  ExpectMapping(VK_FORMAT_EAC_R11G11_UNORM_BLOCK, VK_FORMAT_R16G16_UNORM,
                EtcFormat::kEacRg11);
  ExpectMapping(VK_FORMAT_EAC_R11G11_SNORM_BLOCK, VK_FORMAT_R16G16_SNORM,
                EtcFormat::kEacRg11Signed);
}

TEST(VulkanEtc2EmulationTest, AdvertisesEtc2UnlessSwitchedOff) {
  EXPECT_TRUE(Etc2SupportAdvertised(nullptr));
  EXPECT_TRUE(Etc2SupportAdvertised(""));
  EXPECT_TRUE(Etc2SupportAdvertised("1"));
  EXPECT_FALSE(Etc2SupportAdvertised("0"));
}

TEST(VulkanEtc2EmulationTest, TranscodesToBcUnlessSwitchedOff) {
  EXPECT_TRUE(Etc2BcTranscodeEnabled(nullptr));
  EXPECT_TRUE(Etc2BcTranscodeEnabled(""));
  EXPECT_TRUE(Etc2BcTranscodeEnabled("1"));
  EXPECT_FALSE(Etc2BcTranscodeEnabled("0"));
}

TEST(VulkanEtc2EmulationTest, SkipsGpuBcTranscodeOnSoftwareAndHasvkIntel) {
  VkPhysicalDeviceProperties properties{};
  properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU;
  properties.vendorID = 0x10de;
  properties.apiVersion = VK_API_VERSION_1_2;
  EXPECT_TRUE(GpuBcTranscodeSupported(properties));

  properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_CPU;
  properties.vendorID = 0x10005;
  properties.apiVersion = VK_API_VERSION_1_4;
  EXPECT_FALSE(GpuBcTranscodeSupported(properties));

  // Ivy Bridge, Haswell, Bay Trail and Cherry View are matched by PCI ID, so
  // hasvk_report_vk_1_3_version=true does not bring the hang back.
  properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
  properties.vendorID = 0x8086;
  for (const std::uint32_t id : {0x0162u, 0x0412u, 0x0d26u, 0x0f31u, 0x22b0u}) {
    SCOPED_TRACE(id);
    properties.deviceID = id;
    properties.apiVersion = VK_MAKE_API_VERSION(0, 1, 2, 335);
    EXPECT_FALSE(GpuBcTranscodeSupported(properties));
    properties.apiVersion = VK_API_VERSION_1_3;
    EXPECT_FALSE(GpuBcTranscodeSupported(properties));
  }
  // Broadwell, and Skylake on a Mesa older than 22.0 that reports 1.2.
  for (const std::uint32_t id : {0x1616u, 0x1916u}) {
    SCOPED_TRACE(id);
    properties.deviceID = id;
    properties.apiVersion = VK_API_VERSION_1_2;
    EXPECT_TRUE(GpuBcTranscodeSupported(properties));
  }
}

TEST(VulkanEtc2EmulationTest, HaswellGpuDecodeDefaultsToCpu) {
  VkPhysicalDeviceProperties properties{};
  properties.vendorID = 0x8086;
  properties.deviceType = VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU;
  for (const auto id : {0x0402u, 0x0412u, 0x0416u, 0x0a16u, 0x0a26u,
                        0x0c22u, 0x0d26u}) {
    SCOPED_TRACE(id);
    properties.deviceID = id;
    for (const auto version : {VK_API_VERSION_1_2, VK_API_VERSION_1_3}) {
      properties.apiVersion = version;
      EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, nullptr),
                Etc2GpuDecodePolicy::kHaswellCpuFallback);
      EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, ""),
                Etc2GpuDecodePolicy::kHaswellCpuFallback);
      EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, "invalid"),
                Etc2GpuDecodePolicy::kHaswellCpuFallback);
      EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, "0"),
                Etc2GpuDecodePolicy::kDisabledByEnvironment);
      EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, "1"),
                Etc2GpuDecodePolicy::kEnabled);
      EXPECT_FALSE(GpuBcTranscodeSupported(properties));
    }
    EXPECT_FALSE(VulkanHostObjectReuseSupported(properties));
    for (auto value : {static_cast<const char*>(nullptr), "0", "auto", "1"}) {
      EXPECT_EQ(Etc2AsyncDecodeSupported(properties, value),
                value == nullptr || value[0] != '0');
      EXPECT_EQ(VulkanTextOverlaySupported(properties, value),
                value == nullptr || value[0] != '0');
    }
  }
}

TEST(VulkanEtc2EmulationTest, HaswellGpuDecodePolicyLeavesOtherDevicesUnchanged) {
  VkPhysicalDeviceProperties properties{};
  for (const auto& ids : std::array<std::array<std::uint32_t, 2>, 10>{{
           {0x8086, 0x0162}, {0x8086, 0x0f31}, {0x8086, 0x22b0},
           {0x8086, 0x1616}, {0x8086, 0x1916}, {0x8086, 0x56a0},
           {0x1002, 0x0402}, {0x10de, 0x0402}, {0x10005, 0x0000},
           {0x10005, 0x0402},
       }}) {
    SCOPED_TRACE(ids[0]);
    SCOPED_TRACE(ids[1]);
    properties.vendorID = ids[0];
    properties.deviceID = ids[1];
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, nullptr),
              Etc2GpuDecodePolicy::kEnabled);
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, ""),
              Etc2GpuDecodePolicy::kEnabled);
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, "0"),
              Etc2GpuDecodePolicy::kDisabledByEnvironment);
    EXPECT_EQ(SelectEtc2GpuDecodePolicy(properties, "1"),
              Etc2GpuDecodePolicy::kEnabled);
    EXPECT_TRUE(VulkanHostObjectReuseSupported(properties));
    for (auto value : {static_cast<const char*>(nullptr), "0", "auto", "1"}) {
      const bool enabled = value == nullptr || value[0] != '0';
      EXPECT_EQ(Etc2AsyncDecodeSupported(properties, value), enabled);
      EXPECT_EQ(VulkanTextOverlaySupported(properties, value), enabled);
    }
  }
}

TEST(VulkanEtc2EmulationTest, ParsesSmallTextureUpscale) {
  EXPECT_EQ(SmallTextureUpscale(nullptr), 4u);
  EXPECT_EQ(SmallTextureUpscale(""), 4u);
  EXPECT_EQ(SmallTextureUpscale("abc"), 4u);
  EXPECT_EQ(SmallTextureUpscale("0"), 1u);
  EXPECT_EQ(SmallTextureUpscale("1"), 1u);
  EXPECT_EQ(SmallTextureUpscale("2"), 2u);
  EXPECT_EQ(SmallTextureUpscale("99"), 8u);
}

// Each halving of the factor is one level added above the texture's own.
TEST(VulkanEtc2EmulationTest, RoundsTheUpscaleDownToAPowerOfTwo) {
  EXPECT_EQ(SmallTextureUpscale("3"), 2u);
  EXPECT_EQ(SmallTextureUpscale("4"), 4u);
  EXPECT_EQ(SmallTextureUpscale("7"), 4u);
  EXPECT_EQ(SmallTextureUpscale("8"), 8u);
}

// Textures up to 64 px take the upscale; an override file sized for a
// texture sets its own.
TEST(VulkanEtc2EmulationTest, ScalesTexturesUpTo64PxOrToTheirOverride) {
  EXPECT_EQ(SmallTextureScale(32, 32, 4, 1), 4u);
  EXPECT_EQ(SmallTextureScale(16, 64, 4, 1), 4u);
  EXPECT_EQ(SmallTextureScale(64, 64, 4, 1), 4u);
  EXPECT_EQ(SmallTextureScale(65, 64, 4, 1), 1u);
  EXPECT_EQ(SmallTextureScale(64, 64, 4, 8), 8u);
  EXPECT_EQ(SmallTextureScale(32, 32, 1, 1), 1u);
  EXPECT_EQ(SmallTextureScale(32, 32, 1, 4), 4u);
  EXPECT_EQ(SmallTextureScale(64, 65, 4, 4), 1u);
  EXPECT_EQ(SmallTextureScale(512, 512, 4, 8), 1u);
}

TEST(VulkanEtc2EmulationTest, CountsHostBlocksOfAScaledChain) {
  // 256 and 128 texels square above the texture's own 64 down to 1.
  EXPECT_EQ(Etc2HostBlockCount({64, 64, 1}, 7, 1, 4), 4096u + 1024 + 343);
  // 64 down to 1 texel; the last three levels take a block each.
  EXPECT_EQ(Etc2HostBlockCount({64, 64, 1}, 7, 1, 1), 343u);
  EXPECT_EQ(Etc2HostBlockCount({64, 32, 1}, 1, 3, 2),
            3u * (32 * 16 + 16 * 8));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetRefillsWithWallTime) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  EXPECT_TRUE(budget.Take(10e6, kStart));
  EXPECT_TRUE(budget.Take(6e6, kStart));
  EXPECT_FALSE(budget.Take(1e3, kStart));
  // 10 ms of wall time refills 1 ms.
  EXPECT_TRUE(budget.Take(1e6, kStart + 10'000'000));
  EXPECT_FALSE(budget.Take(1e3, kStart + 10'000'000));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetHoldsAtMostItsBurst) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  EXPECT_TRUE(budget.Take(16e6, kStart));
  // An hour idle still refills only the burst.
  const std::uint64_t later = kStart + 3'600'000'000'000;
  EXPECT_TRUE(budget.Take(16e6, later));
  EXPECT_FALSE(budget.Take(1e3, later));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetLetsALargeEncodeRunWhenFull) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  // More than the burst runs from a full budget and is paid back over time.
  EXPECT_TRUE(budget.Take(48e6, kStart));
  EXPECT_FALSE(budget.Take(1e3, kStart + 300'000'000));
  EXPECT_TRUE(budget.Take(1e3, kStart + 330'000'000));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetChargesWorkAlreadyRecorded) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  // A charge is never refused and can leave the budget in debt.
  budget.Charge(20e6, kStart);
  EXPECT_FALSE(budget.Take(1e3, kStart + 30'000'000));
  EXPECT_TRUE(budget.Take(1e3, kStart + 50'000'000));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetCapsTheDebtOfCharges) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  // Charges stop at four bursts of debt, so a long burst of fast encodes is
  // paid back within 0.64 s of wall time.
  for (int charge = 0; charge < 100; ++charge) {
    budget.Charge(10e6, kStart);
  }
  EXPECT_FALSE(budget.Take(1e3, kStart + 630'000'000));
  EXPECT_TRUE(budget.Take(1e3, kStart + 650'000'000));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetKeepsTheDebtOfALargeEncode) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  // A Take past the cap stays in debt; a later charge does not forgive it.
  EXPECT_TRUE(budget.Take(116e6, kStart));
  budget.Charge(1e6, kStart);
  EXPECT_FALSE(budget.Take(1e3, kStart + 1'000'000'000));
  EXPECT_TRUE(budget.Take(1e3, kStart + 1'020'000'000));
}

TEST(VulkanEtc2EmulationTest, EncodeBudgetTakesBackARefund) {
  constexpr std::uint64_t kStart = 1'000'000'000;
  Etc2EncodeBudget budget(0.1, 16e6);
  EXPECT_TRUE(budget.Take(16e6, kStart));
  budget.Refund(10e6);
  EXPECT_TRUE(budget.Take(10e6, kStart));
  EXPECT_FALSE(budget.Take(1e3, kStart));
  // A refund fills the budget no further than its burst.
  budget.Refund(100e6);
  EXPECT_TRUE(budget.Take(16e6, kStart));
  EXPECT_FALSE(budget.Take(1e3, kStart));
}

TEST(VulkanEtc2EmulationTest, IgnoresOtherFormats) {
  Etc2EmulatedFormat mapped;
  EXPECT_FALSE(LookupEmulatedEtc2Format(VK_FORMAT_R8G8B8A8_UNORM, &mapped));
  EXPECT_FALSE(LookupEmulatedEtc2Format(VK_FORMAT_BC7_UNORM_BLOCK, &mapped));
  EXPECT_FALSE(
      LookupEmulatedEtc2Format(VK_FORMAT_ASTC_4x4_UNORM_BLOCK, &mapped));
}

TEST(VulkanEtc2EmulationTest, KeepsOnlySamplingAndTransferFeatures) {
  const VkFormatFeatureFlags host =
      VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
      VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
      VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT |
      VK_FORMAT_FEATURE_TRANSFER_SRC_BIT | VK_FORMAT_FEATURE_TRANSFER_DST_BIT |
      VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT |
      VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT;
  EXPECT_EQ(EmulatedEtc2FormatFeatures(host),
            static_cast<VkFormatFeatureFlags>(
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |
                VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                VK_FORMAT_FEATURE_BLIT_SRC_BIT |
                VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                VK_FORMAT_FEATURE_TRANSFER_DST_BIT));
  EXPECT_EQ(EmulatedEtc2FormatFeatures(VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT),
            0U);
}

TEST(VulkanEtc2EmulationTest, CountsUploadBytesPerRegion) {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  ASSERT_TRUE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgba8, {5, 3, 1}, 2,
                                   &compressed, &decoded));
  EXPECT_EQ(compressed, 64U);
  EXPECT_EQ(decoded, 120U);

  ASSERT_TRUE(Etc2UploadByteCounts(EtcFormat::kEacR11, {1, 1, 1}, 1,
                                   &compressed, &decoded));
  EXPECT_EQ(compressed, 8U);
  EXPECT_EQ(decoded, 2U);
}

TEST(VulkanEtc2EmulationTest, CountsWholeImageBytesAcrossMipsAndLayers) {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  // 64x64 with a full chain: 64, 32, 16, 8, 4, 2, 1.
  ASSERT_TRUE(Etc2ImageByteCounts(EtcFormat::kEtc2Rgb8, {64, 64, 1}, 7, 1, 1,
                                  &compressed, &decoded));
  EXPECT_EQ(compressed, 343U * 8U);
  EXPECT_EQ(decoded, 5461U * 4U);

  // Two layers of EAC R11, 2 bytes per decoded texel.
  ASSERT_TRUE(Etc2ImageByteCounts(EtcFormat::kEacR11, {8, 4, 1}, 1, 2, 1,
                                  &compressed, &decoded));
  EXPECT_EQ(compressed, 2U * 2U * 8U);
  EXPECT_EQ(decoded, 2U * 32U * 2U);
}

TEST(VulkanEtc2EmulationTest, CountsDecodedBytesAtTheUpscaledExtent) {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  // The host image is 256x256: 256 and 128 above the 7 levels of 64 down
  // to 1.
  ASSERT_TRUE(Etc2ImageByteCounts(EtcFormat::kEtc2Rgba8, {64, 64, 1}, 7, 1, 4,
                                  &compressed, &decoded));
  EXPECT_EQ(compressed, 343U * 16U);
  EXPECT_EQ(decoded, (65536U + 16384U + 5461U) * 4U);

  EXPECT_FALSE(Etc2ImageByteCounts(EtcFormat::kEtc2Rgb8, {0, 4, 1}, 1, 1, 1,
                                   &compressed, &decoded));
  EXPECT_FALSE(Etc2ImageByteCounts(EtcFormat::kEtc2Rgb8, {4, 4, 1}, 0, 1, 1,
                                   &compressed, &decoded));
}

TEST(VulkanEtc2EmulationTest, RejectsUnsupportedRegions) {
  VkDeviceSize compressed = 0;
  VkDeviceSize decoded = 0;
  EXPECT_FALSE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {4, 4, 2}, 1,
                                    &compressed, &decoded));
  EXPECT_FALSE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {0, 4, 1}, 1,
                                    &compressed, &decoded));
  EXPECT_FALSE(Etc2UploadByteCounts(EtcFormat::kEtc2Rgb8, {4, 4, 1}, 0,
                                    &compressed, &decoded));
}

template <typename Handle>
Handle FakeHandle(std::uintptr_t value) {
  return reinterpret_cast<Handle>(value);
}

constexpr std::uintptr_t kSourceMemory = 0x300;
constexpr std::uintptr_t kStagingBuffer = 0x500;
constexpr std::uintptr_t kStagingMemory = 0x600;

std::array<std::uint8_t, 64> g_source{};
// Every staging allocation maps here. Staging blocks are larger, but these
// tests write only the first few kilobytes of any block.
std::array<std::uint8_t, 64 * 1024> g_staging{};
VkExtent3D g_created_extent{};
VkExtent3D g_copied_extent{};
VkDeviceSize g_created_buffer_size = 0;
std::uintptr_t g_next_image = 0x100;
std::uint32_t g_copy_image_calls = 0;
std::uint32_t g_create_buffer_calls = 0;
std::uint32_t g_allocate_memory_calls = 0;
std::uint32_t g_destroy_buffer_calls = 0;
std::uint32_t g_free_memory_calls = 0;
std::thread::id g_create_buffer_thread;
std::thread::id g_destroy_buffer_thread;
VkImageBlit g_blit{};
VkFilter g_blit_filter = VK_FILTER_NEAREST;
std::uint32_t g_blit_calls = 0;
std::uint32_t g_created_mip_levels = 0;
// Appended by every call until a test clears them.
std::vector<VkBufferImageCopy> g_uploaded_regions;
std::vector<VkImageCopy> g_image_copies;
std::vector<VkImageBlit> g_blits;
VkImageSubresourceRange g_view_range{};
std::vector<VkImageMemoryBarrier> g_image_barriers;
std::vector<VkImageMemoryBarrier2> g_image_barriers2;
const void* g_image_barrier_array = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateImage(VkDevice,
                                               const VkImageCreateInfo* info,
                                               const VkAllocationCallbacks*,
                                               VkImage* image) {
  g_created_extent = info->extent;
  g_created_mip_levels = info->mipLevels;
  *image = FakeHandle<VkImage>(g_next_image++);
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeDestroyImage(VkDevice, VkImage,
                                            const VkAllocationCallbacks*) {}

VKAPI_ATTR void VKAPI_CALL FakeCopyImage(VkCommandBuffer, VkImage,
                                         VkImageLayout, VkImage, VkImageLayout,
                                         std::uint32_t count,
                                         const VkImageCopy* copies) {
  ++g_copy_image_calls;
  g_image_copies.insert(g_image_copies.end(), copies, copies + count);
}

VKAPI_ATTR void VKAPI_CALL FakeCopyImage2ForBoundsTest(
    VkCommandBuffer, const VkCopyImageInfo2* info) {
  ++g_copy_image_calls;
  for (uint32_t i = 0; i < info->regionCount; ++i) {
    const auto& r = info->pRegions[i];
    g_image_copies.push_back({r.srcSubresource, r.srcOffset,
                              r.dstSubresource, r.dstOffset, r.extent});
  }
}

VKAPI_ATTR void VKAPI_CALL FakeBlitImage(VkCommandBuffer, VkImage,
                                         VkImageLayout, VkImage, VkImageLayout,
                                         std::uint32_t count,
                                         const VkImageBlit* blits,
                                         VkFilter filter) {
  g_blit = count > 0 ? blits[0] : VkImageBlit{};
  g_blit_filter = filter;
  ++g_blit_calls;
  g_blits.insert(g_blits.end(), blits, blits + count);
}

VKAPI_ATTR void VKAPI_CALL FakeBlitImage2(VkCommandBuffer,
                                          const VkBlitImageInfo2* info) {
  for (std::uint32_t index = 0; index < info->regionCount; ++index) {
    VkImageBlit blit{};
    blit.srcSubresource = info->pRegions[index].srcSubresource;
    blit.dstSubresource = info->pRegions[index].dstSubresource;
    g_blits.push_back(blit);
  }
}

std::vector<std::uint32_t> g_readback_mips;

VKAPI_ATTR void VKAPI_CALL FakeCopyImageToBuffer(
    VkCommandBuffer, VkImage, VkImageLayout, VkBuffer, std::uint32_t count,
    const VkBufferImageCopy* regions) {
  for (std::uint32_t index = 0; index < count; ++index) {
    g_readback_mips.push_back(regions[index].imageSubresource.mipLevel);
  }
}

VKAPI_ATTR void VKAPI_CALL FakeCopyImageToBuffer2(
    VkCommandBuffer, const VkCopyImageToBufferInfo2* info) {
  for (std::uint32_t index = 0; index < info->regionCount; ++index) {
    g_readback_mips.push_back(info->pRegions[index].imageSubresource.mipLevel);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateBuffer(VkDevice,
                                                const VkBufferCreateInfo* info,
                                                const VkAllocationCallbacks*,
                                                VkBuffer* buffer) {
  g_created_buffer_size = info->size;
  g_create_buffer_thread = std::this_thread::get_id();
  *buffer = FakeHandle<VkBuffer>(kStagingBuffer + g_create_buffer_calls);
  ++g_create_buffer_calls;
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeBufferRequirements(
    VkDevice, VkBuffer, VkMemoryRequirements* requirements) {
  requirements->size = g_created_buffer_size;
  requirements->memoryTypeBits = 1;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeAllocateMemory(
    VkDevice, const VkMemoryAllocateInfo*, const VkAllocationCallbacks*,
    VkDeviceMemory* memory) {
  *memory = FakeHandle<VkDeviceMemory>(kStagingMemory);
  ++g_allocate_memory_calls;
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeBindBufferMemory(VkDevice, VkBuffer,
                                                    VkDeviceMemory,
                                                    VkDeviceSize) {
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL FakeMapMemory(VkDevice, VkDeviceMemory memory,
                                             VkDeviceSize offset, VkDeviceSize,
                                             VkMemoryMapFlags, void** data) {
  *data = memory == FakeHandle<VkDeviceMemory>(kSourceMemory)
              ? g_source.data() + offset
              : g_staging.data() + offset;
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeUnmapMemory(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL FakeDestroyBuffer(VkDevice, VkBuffer,
                                             const VkAllocationCallbacks*) {
  g_destroy_buffer_thread = std::this_thread::get_id();
  ++g_destroy_buffer_calls;
}
VKAPI_ATTR void VKAPI_CALL FakeFreeMemory(VkDevice, VkDeviceMemory,
                                          const VkAllocationCallbacks*) {
  ++g_free_memory_calls;
}
// Records the host-write barrier that must precede each staged copy, so the
// decode's writes are visible to the device even though they land after the
// submit that reads them.
std::uint32_t g_barriers_before_copy = 0;
VkPipelineStageFlags g_barrier_src_stage = 0;
VkPipelineStageFlags g_barrier_dst_stage = 0;
VkAccessFlags g_barrier_src_access = 0;
VkAccessFlags g_barrier_dst_access = 0;
std::uint32_t g_pending_barriers = 0;
// Set by the barrier benchmark, whose threads must not touch the globals.
std::atomic<bool> g_quiet_barriers{false};

VKAPI_ATTR void VKAPI_CALL FakePipelineBarrier(
    VkCommandBuffer, VkPipelineStageFlags src_stage,
    VkPipelineStageFlags dst_stage, VkDependencyFlags, std::uint32_t count,
    const VkMemoryBarrier* barriers, std::uint32_t, const VkBufferMemoryBarrier*,
    std::uint32_t image_count, const VkImageMemoryBarrier* images) {
  if (g_quiet_barriers.load(std::memory_order_relaxed)) {
    return;
  }
  g_image_barrier_array = images;
  g_image_barriers.insert(g_image_barriers.end(), images, images + image_count);
  g_barrier_src_stage = src_stage;
  g_barrier_dst_stage = dst_stage;
  if (count > 0) {
    g_barrier_src_access = barriers[0].srcAccessMask;
    g_barrier_dst_access = barriers[0].dstAccessMask;
  }
  ++g_pending_barriers;
}

void RecordDependency(const VkDependencyInfo* info) {
  g_image_barrier_array = info->pImageMemoryBarriers;
  g_image_barriers2.insert(
      g_image_barriers2.end(), info->pImageMemoryBarriers,
      info->pImageMemoryBarriers + info->imageMemoryBarrierCount);
}

VKAPI_ATTR void VKAPI_CALL FakePipelineBarrier2(VkCommandBuffer,
                                                const VkDependencyInfo* info) {
  RecordDependency(info);
}

VKAPI_ATTR void VKAPI_CALL FakeWaitEvents(
    VkCommandBuffer, std::uint32_t, const VkEvent*, VkPipelineStageFlags,
    VkPipelineStageFlags, std::uint32_t, const VkMemoryBarrier*,
    std::uint32_t, const VkBufferMemoryBarrier*, std::uint32_t image_count,
    const VkImageMemoryBarrier* images) {
  g_image_barrier_array = images;
  g_image_barriers.insert(g_image_barriers.end(), images, images + image_count);
}

VKAPI_ATTR void VKAPI_CALL FakeSetEvent2(VkCommandBuffer, VkEvent,
                                         const VkDependencyInfo* info) {
  RecordDependency(info);
}

VKAPI_ATTR void VKAPI_CALL FakeWaitEvents2(VkCommandBuffer,
                                           std::uint32_t count,
                                           const VkEvent*,
                                           const VkDependencyInfo* infos) {
  for (std::uint32_t index = 0; index < count; ++index) {
    RecordDependency(&infos[index]);
  }
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateImageView(
    VkDevice, const VkImageViewCreateInfo* info, const VkAllocationCallbacks*,
    VkImageView* view) {
  static std::uintptr_t next = 0x800;
  g_view_range = info->subresourceRange;
  *view = FakeHandle<VkImageView>(next++);
  return VK_SUCCESS;
}

bool g_fail_sampler = false;
std::uint32_t g_create_sampler_calls = 0;
std::vector<std::pair<VkSampler, VkSamplerCreateInfo>> g_created_samplers;
std::vector<VkSampler> g_destroyed_samplers;

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateSampler(
    VkDevice, const VkSamplerCreateInfo* info, const VkAllocationCallbacks*,
    VkSampler* sampler) {
  if (g_fail_sampler) return VK_ERROR_OUT_OF_HOST_MEMORY;
  *sampler = FakeHandle<VkSampler>(0x810 + g_create_sampler_calls);
  ++g_create_sampler_calls;
  g_created_samplers.emplace_back(*sampler, *info);
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeDestroySampler(VkDevice, VkSampler sampler,
                                              const VkAllocationCallbacks*) {
  g_destroyed_samplers.push_back(sampler);
}

VKAPI_ATTR void VKAPI_CALL FakeDestroyImageView(VkDevice, VkImageView,
                                                const VkAllocationCallbacks*) {}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateDescriptorSetLayout(
    VkDevice, const VkDescriptorSetLayoutCreateInfo*,
    const VkAllocationCallbacks*, VkDescriptorSetLayout* layout) {
  *layout = FakeHandle<VkDescriptorSetLayout>(0x840);
  return VK_SUCCESS;
}

// Samplers of the image descriptors each descriptor command recorded.
std::vector<VkSampler> g_written_samplers;
const VkWriteDescriptorSet* g_expected_single = nullptr;

void RecordWrites(std::uint32_t count, const VkWriteDescriptorSet* writes) {
  if (g_quiet_barriers.load(std::memory_order_relaxed)) {
    return;
  }
  if (g_expected_single != nullptr) {
    ASSERT_EQ(count, 1u);
    ASSERT_EQ(writes->descriptorCount, 1u);
    ASSERT_NE(writes->pImageInfo, nullptr);
    EXPECT_EQ(writes->pNext, g_expected_single->pNext);
    EXPECT_EQ(writes->dstBinding, g_expected_single->dstBinding);
    EXPECT_EQ(writes->pImageInfo->imageView, g_expected_single->pImageInfo->imageView);
    EXPECT_EQ(writes->pImageInfo->imageLayout, g_expected_single->pImageInfo->imageLayout);
    if (writes->pImageInfo->sampler == g_expected_single->pImageInfo->sampler) {
      EXPECT_EQ(writes, g_expected_single);
    }
  }
  for (std::uint32_t index = 0; index < count; ++index) {
    for (std::uint32_t element = 0; element < writes[index].descriptorCount;
         ++element) {
      g_written_samplers.push_back(writes[index].pImageInfo[element].sampler);
    }
  }
}

VKAPI_ATTR void VKAPI_CALL FakeUpdateDescriptorSets(
    VkDevice, std::uint32_t count, const VkWriteDescriptorSet* writes,
    std::uint32_t, const VkCopyDescriptorSet*) {
  RecordWrites(count, writes);
}

VKAPI_ATTR void VKAPI_CALL FakePushDescriptorSet(
    VkCommandBuffer, VkPipelineBindPoint, VkPipelineLayout, std::uint32_t,
    std::uint32_t count, const VkWriteDescriptorSet* writes) {
  RecordWrites(count, writes);
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateDescriptorUpdateTemplate(
    VkDevice, const VkDescriptorUpdateTemplateCreateInfo*,
    const VkAllocationCallbacks*, VkDescriptorUpdateTemplate* update) {
  *update = FakeHandle<VkDescriptorUpdateTemplate>(0x830);
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeDestroyDescriptorUpdateTemplate(
    VkDevice, VkDescriptorUpdateTemplate, const VkAllocationCallbacks*) {}

// The test's templates hold one image descriptor at offset 0.
VKAPI_ATTR void VKAPI_CALL FakeUpdateDescriptorSetWithTemplate(
    VkDevice, VkDescriptorSet, VkDescriptorUpdateTemplate, const void* data) {
  g_written_samplers.push_back(
      static_cast<const VkDescriptorImageInfo*>(data)->sampler);
}

VKAPI_ATTR void VKAPI_CALL FakePushDescriptorSetWithTemplate(
    VkCommandBuffer, VkDescriptorUpdateTemplate, VkPipelineLayout,
    std::uint32_t, const void* data) {
  g_written_samplers.push_back(
      static_cast<const VkDescriptorImageInfo*>(data)->sampler);
}

// Staging buffer and offset of each recorded copy's first region.
struct StagedCopy {
  VkBuffer buffer = VK_NULL_HANDLE;
  VkDeviceSize offset = 0;
};
std::vector<StagedCopy> g_staged_copies;

VKAPI_ATTR void VKAPI_CALL FakeCopyBufferToImage(
    VkCommandBuffer, VkBuffer buffer, VkImage, VkImageLayout,
    std::uint32_t count, const VkBufferImageCopy* regions) {
  g_copied_extent = count > 0 ? regions[0].imageExtent : VkExtent3D{};
  g_uploaded_regions.insert(g_uploaded_regions.end(), regions,
                            regions + count);
  g_barriers_before_copy = g_pending_barriers;
  if (count > 0) {
    g_staged_copies.push_back({buffer, regions[0].bufferOffset});
  }
}

constexpr std::uintptr_t kTimelineSemaphore = 0x900;

std::mutex g_signal_mutex;
std::vector<std::uint64_t> g_signalled;
std::condition_variable g_signal_changed;
bool g_hold_signals = false;
bool g_signal_held = false;

void HoldDecodeSignals(bool hold) {
  std::lock_guard<std::mutex> lock(g_signal_mutex);
  g_hold_signals = hold;
  g_signal_held = false;
  g_signal_changed.notify_all();
}

bool WaitForHeldSignal() {
  std::unique_lock<std::mutex> lock(g_signal_mutex);
  return g_signal_changed.wait_for(lock, std::chrono::seconds(5),
                                   [] { return g_signal_held; });
}

VKAPI_ATTR VkResult VKAPI_CALL FakeCreateSemaphore(
    VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*,
    VkSemaphore* semaphore) {
  *semaphore = FakeHandle<VkSemaphore>(kTimelineSemaphore);
  return VK_SUCCESS;
}

VKAPI_ATTR VkResult VKAPI_CALL
FakeSignalSemaphore(VkDevice, const VkSemaphoreSignalInfo* info) {
  std::unique_lock<std::mutex> lock(g_signal_mutex);
  if (g_hold_signals) {
    g_signal_held = true;
    g_signal_changed.notify_all();
    g_signal_changed.wait(lock, [] { return !g_hold_signals; });
  }
  g_signalled.push_back(info->value);
  g_signal_changed.notify_all();
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL FakeDestroySemaphore(VkDevice, VkSemaphore,
                                                const VkAllocationCallbacks*) {}

std::vector<std::uint64_t> SignalledValues() {
  std::lock_guard<std::mutex> lock(g_signal_mutex);
  return g_signalled;
}

void ResetSignalledValues() {
  std::lock_guard<std::mutex> lock(g_signal_mutex);
  g_signalled.clear();
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL FakeGetDeviceProcAddr(
    VkDevice, const char* name) {
  const auto is = [name](const char* candidate) {
    return std::strcmp(name, candidate) == 0;
  };
  if (is("vkCreateSemaphore"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateSemaphore);
  if (is("vkSignalSemaphore"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeSignalSemaphore);
  if (is("vkDestroySemaphore"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroySemaphore);
  if (is("vkCreateImage")) return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateImage);
  if (is("vkDestroyImage")) return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyImage);
  if (is("vkCreateBuffer")) return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateBuffer);
  if (is("vkGetBufferMemoryRequirements"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeBufferRequirements);
  if (is("vkAllocateMemory")) return reinterpret_cast<PFN_vkVoidFunction>(FakeAllocateMemory);
  if (is("vkBindBufferMemory")) return reinterpret_cast<PFN_vkVoidFunction>(FakeBindBufferMemory);
  if (is("vkMapMemory")) return reinterpret_cast<PFN_vkVoidFunction>(FakeMapMemory);
  if (is("vkUnmapMemory")) return reinterpret_cast<PFN_vkVoidFunction>(FakeUnmapMemory);
  if (is("vkDestroyBuffer")) return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyBuffer);
  if (is("vkFreeMemory")) return reinterpret_cast<PFN_vkVoidFunction>(FakeFreeMemory);
  if (is("vkCmdCopyBufferToImage"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCopyBufferToImage);
  if (is("vkCmdPipelineBarrier"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakePipelineBarrier);
  if (is("vkCmdPipelineBarrier2"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakePipelineBarrier2);
  if (is("vkCmdWaitEvents"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeWaitEvents);
  if (is("vkCmdWaitEvents2"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeWaitEvents2);
  if (is("vkCmdSetEvent2"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeSetEvent2);
  if (is("vkCreateImageView"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateImageView);
  if (is("vkCreateSampler"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateSampler);
  if (is("vkDestroySampler"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroySampler);
  if (is("vkDestroyImageView"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeDestroyImageView);
  if (is("vkCreateDescriptorSetLayout"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCreateDescriptorSetLayout);
  if (is("vkUpdateDescriptorSets"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeUpdateDescriptorSets);
  if (is("vkCmdPushDescriptorSetKHR"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakePushDescriptorSet);
  if (is("vkCreateDescriptorUpdateTemplate"))
    return reinterpret_cast<PFN_vkVoidFunction>(
        FakeCreateDescriptorUpdateTemplate);
  if (is("vkDestroyDescriptorUpdateTemplate"))
    return reinterpret_cast<PFN_vkVoidFunction>(
        FakeDestroyDescriptorUpdateTemplate);
  if (is("vkUpdateDescriptorSetWithTemplate"))
    return reinterpret_cast<PFN_vkVoidFunction>(
        FakeUpdateDescriptorSetWithTemplate);
  if (is("vkCmdPushDescriptorSetWithTemplateKHR"))
    return reinterpret_cast<PFN_vkVoidFunction>(
        FakePushDescriptorSetWithTemplate);
  if (is("vkCmdCopyImage")) return reinterpret_cast<PFN_vkVoidFunction>(FakeCopyImage);
  if (is("vkCmdBlitImage")) return reinterpret_cast<PFN_vkVoidFunction>(FakeBlitImage);
  if (is("vkCmdBlitImage2"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeBlitImage2);
  if (is("vkCmdCopyImageToBuffer"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCopyImageToBuffer);
  if (is("vkCmdCopyImageToBuffer2"))
    return reinterpret_cast<PFN_vkVoidFunction>(FakeCopyImageToBuffer2);
  return nullptr;
}

TEST(VulkanEtc2EmulationTest, TotalsTheBytesOfLiveEmulatedImages) {
  const VkDevice device = FakeHandle<VkDevice>(0x12);
  VkPhysicalDeviceMemoryProperties memory{};
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x20), true,
                           memory, FakeGetDeviceProcAddr);

  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.imageType = VK_IMAGE_TYPE_3D;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.extent = {8, 8, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  VkImage first = VK_NULL_HANDLE;
  VkImage second = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &first),
            VK_SUCCESS);
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &second),
            VK_SUCCESS);
  image_info.format = VK_FORMAT_R8G8B8A8_UNORM;
  VkImage plain = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &plain),
            VK_SUCCESS);

  EmulatedTextureBytes totals = emulation.TextureBytes();
  EXPECT_EQ(totals.compressed, 2U * 4U * 8U);
  EXPECT_EQ(totals.decoded, 2U * 64U * 4U);

  emulation.DestroyImage(device, first, nullptr);
  emulation.DestroyImage(device, plain, nullptr);
  totals = emulation.TextureBytes();
  EXPECT_EQ(totals.compressed, 4U * 8U);
  EXPECT_EQ(totals.decoded, 64U * 4U);

  emulation.DestroyDevice(device);
  totals = emulation.TextureBytes();
  EXPECT_EQ(totals.compressed, 0U);
  EXPECT_EQ(totals.decoded, 0U);
}

TEST(VulkanEtc2EmulationTest, SkipsUploadOutsideTheMappedWindow) {
  const VkDevice device = FakeHandle<VkDevice>(0x10);
  const VkBuffer source = FakeHandle<VkBuffer>(0x200);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x700);
  g_source.fill(0);
  g_staging.fill(0xAA);

  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x20), true,
                           memory, FakeGetDeviceProcAddr);

  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.extent = {4, 4, 1};
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);

  // The 8-byte block sits at memory offset 16, but only [0, 8) is mapped.
  ASSERT_EQ(emulation.BindBufferMemory(device, source, source_memory, 16),
            VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(device, source_memory, 0, 8, 0, &mapped),
            VK_SUCCESS);

  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {4, 4, 1};
  emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                 &region);
  emulation.PrepareSubmit(&command_buffer, 1);

  EXPECT_EQ(g_staging[0], 0xAA);
  emulation.ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, DecodesAgainOnEveryResubmit) {
  const VkDevice device = FakeHandle<VkDevice>(0x11);
  const VkBuffer source = FakeHandle<VkBuffer>(0x201);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x701);
  g_source.fill(0);
  g_staging.fill(0xAA);

  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x21), true,
                           memory, FakeGetDeviceProcAddr);

  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.extent = {4, 4, 1};
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);
  ASSERT_EQ(emulation.BindBufferMemory(device, source, source_memory, 0),
            VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(device, source_memory, 0, g_source.size(), 0,
                                &mapped),
            VK_SUCCESS);

  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {4, 4, 1};
  emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                 &region);

  // Differential block: every texel decodes to 134.
  const std::array<std::uint8_t, 8> first = {0x81, 0x81, 0x81, 0x02,
                                             0,    0,    0,    0};
  std::memcpy(g_source.data(), first.data(), first.size());
  emulation.PrepareSubmit(&command_buffer, 1);
  EXPECT_EQ(g_staging[0], 134);

  // Individual block: every texel decodes to 138.
  const std::array<std::uint8_t, 8> second = {0x88, 0x88, 0x88, 0x00,
                                              0,    0,    0,    0};
  std::memcpy(g_source.data(), second.data(), second.size());
  emulation.PrepareSubmit(&command_buffer, 1);
  EXPECT_EQ(g_staging[0], 138);
  emulation.ReleaseCommandBuffer(command_buffer);
}

VkPhysicalDeviceMemoryProperties CoherentMemory() {
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  return memory;
}

// The factor is read when the emulation is built; null builds the default.
std::unique_ptr<VulkanEtc2Emulation> UpscalingEmulation(
    const char* upscale, VkDevice device, VkPhysicalDevice physical_device) {
  if (upscale != nullptr) {
    EXPECT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", upscale, 1), 0);
  } else {
    EXPECT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  }
  auto emulation = std::make_unique<VulkanEtc2Emulation>();
  EXPECT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  emulation->RegisterDevice(device, physical_device, true, CoherentMemory(),
                            FakeGetDeviceProcAddr);
  return emulation;
}

VkImage CreateEtc2Image(VulkanEtc2Emulation& emulation, VkDevice device,
                        std::uint32_t size, std::uint32_t mips) {
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.extent = {size, size, 1};
  info.mipLevels = mips;
  info.arrayLayers = 1;
  VkImage image = VK_NULL_HANDLE;
  EXPECT_EQ(emulation.CreateImage(device, &info, nullptr, &image), VK_SUCCESS);
  return image;
}

void MapSource(VulkanEtc2Emulation& emulation, VkDevice device,
               VkBuffer source) {
  const VkDeviceMemory memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  ASSERT_EQ(emulation.BindBufferMemory(device, source, memory, 0), VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(device, memory, 0, g_source.size(), 0, &mapped),
            VK_SUCCESS);
}

// A differential block whose every texel decodes to one grey.
std::array<std::uint8_t, 8> GreyBlock(std::uint8_t base) {
  return {base, base, base, 0x02, 0, 0, 0, 0};
}

std::vector<std::uint8_t> DecodeSquare(const std::uint8_t* blocks,
                                       std::size_t bytes, std::uint32_t size) {
  std::vector<std::uint8_t> texels(std::size_t{size} * size * 4);
  EXPECT_TRUE(DecodeEtcImage(EtcFormat::kEtc2Rgb8, blocks, bytes, size, size,
                             texels.data(), texels.size()));
  return texels;
}

std::vector<std::uint8_t> UpscaleSquare(const std::vector<std::uint8_t>& texels,
                                        std::uint32_t size,
                                        std::uint32_t target) {
  std::vector<std::uint8_t> scaled(std::size_t{target} * target * 4);
  UpscaleRgba(texels.data(), size, size, std::size_t{size} * 4, target, target,
              scaled.data());
  return scaled;
}

// The upload recorded into host level `mip`, or null.
const VkBufferImageCopy* UploadedLevel(std::uint32_t mip) {
  for (const VkBufferImageCopy& region : g_uploaded_regions) {
    if (region.imageSubresource.mipLevel == mip) {
      return &region;
    }
  }
  return nullptr;
}

void ExpectStaged(const VkBufferImageCopy& region,
                  const std::vector<std::uint8_t>& texels) {
  ASSERT_LE(region.bufferOffset + texels.size(), g_staging.size());
  EXPECT_TRUE(std::equal(texels.begin(), texels.end(),
                         g_staging.begin() + region.bufferOffset));
}

// 2x adds one level above the texture: level 0 upscaled, then the texture's
// own level 0 at its size.
TEST(VulkanEtc2EmulationTest, UpscalesLevelZeroIntoTheTopLevel) {
  const VkDevice device = FakeHandle<VkDevice>(0x12);
  const VkBuffer source = FakeHandle<VkBuffer>(0x202);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x702);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_uploaded_regions.clear();
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x22));
  const VkImage image = CreateEtc2Image(*emulation, device, 4, 1);
  EXPECT_EQ(g_created_extent.width, 8u);
  EXPECT_EQ(g_created_extent.height, 8u);
  EXPECT_EQ(g_created_mip_levels, 2u);
  MapSource(*emulation, device, source);

  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &region);
  const auto block = GreyBlock(0x81);
  std::memcpy(g_source.data(), block.data(), block.size());
  emulation->PrepareSubmit(&command_buffer, 1);

  const std::vector<std::uint8_t> level0 =
      DecodeSquare(block.data(), block.size(), 4);
  ASSERT_EQ(g_uploaded_regions.size(), 2u);
  const VkBufferImageCopy* top = UploadedLevel(0);
  const VkBufferImageCopy* own = UploadedLevel(1);
  ASSERT_NE(top, nullptr);
  ASSERT_NE(own, nullptr);
  EXPECT_EQ(top->imageExtent.width, 8u);
  EXPECT_EQ(top->imageExtent.height, 8u);
  ExpectStaged(*top, UpscaleSquare(level0, 4, 8));
  EXPECT_EQ(own->imageExtent.width, 4u);
  EXPECT_EQ(own->imageExtent.height, 4u);
  ExpectStaged(*own, level0);
  const auto next = GreyBlock(0x42);
  std::memcpy(g_source.data(), next.data(), next.size());
  emulation->PrepareSubmit(&command_buffer, 1);
  const auto updated = DecodeSquare(next.data(), next.size(), 4);
  ASSERT_NE(updated, level0);
  ExpectStaged(*own, updated);
  ExpectStaged(*top, UpscaleSquare(updated, 4, 8));
  emulation->ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, EmitsSmallAndLargeBatchesByteForByte) {
  const VkDevice device = FakeHandle<VkDevice>(0x51);
  const VkBuffer source = FakeHandle<VkBuffer>(0x251);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x751);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x52));
  MapSource(*emulation, device, source);
  for (std::size_t i = 0; i < g_source.size(); ++i) {
    g_source[i] = static_cast<std::uint8_t>(i * 37 + 11);
  }
  for (const std::uint32_t side : {4u, 8u}) {
    const unsigned count = side == 4 ? 2 : 8;
    const std::size_t compressed = (side / 4) * (side / 4) * 8;
    g_staging.fill(0xAA);
    g_uploaded_regions.clear();
    for (unsigned i = 0; i < count; ++i) {
      const VkImage image = CreateEtc2Image(*emulation, device, side, 1);
      VkBufferImageCopy region{};
      region.bufferOffset = (i % 2) * compressed;
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
      region.imageExtent = {side, side, 1};
      emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &region);
    }
    emulation->PrepareSubmit(&command_buffer, 1);
    ASSERT_EQ(g_uploaded_regions.size(), count * 3);
    for (std::size_t i = 0; i < g_uploaded_regions.size(); ++i) {
      const auto& region = g_uploaded_regions[i];
      const auto texels = DecodeSquare(
          g_source.data() + ((i / 3) % 2) * compressed, compressed, side);
      const auto target = 4 * side >> region.imageSubresource.mipLevel;
      ASSERT_EQ(region.imageExtent.width, target);
      ExpectStaged(region, target == side ? texels
                                         : UpscaleSquare(texels, side, target));
    }
    emulation->ReleaseCommandBuffer(command_buffer);
  }
}

// Level 0 uploads of one submit look up their overrides across the decode
// workers, and each distinct texture is dumped once.
TEST(VulkanEtc2EmulationTest, DumpsEveryLevelZeroOfASubmit) {
  const VkDevice device = FakeHandle<VkDevice>(0x1d);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20d);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x70d);
  const std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("mocktail_dump_test_" + std::to_string(getpid()));
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  ASSERT_EQ(setenv("MOCKTAIL_TEXTURE_DUMP_DIR", dir.c_str(), 1), 0);
  auto emulation =
      UpscalingEmulation("1", device, FakeHandle<VkPhysicalDevice>(0x2d));
  ASSERT_EQ(unsetenv("MOCKTAIL_TEXTURE_DUMP_DIR"), 0);
  MapSource(*emulation, device, source);
  g_source.fill(0);
  // As many 8-byte blocks as the mapped source holds.
  constexpr std::uint32_t kImages = 8;
  for (std::uint32_t index = 0; index < kImages; ++index) {
    const VkImage image = CreateEtc2Image(*emulation, device, 4, 1);
    const auto block = GreyBlock(static_cast<std::uint8_t>(index * 7));
    std::memcpy(g_source.data() + index * block.size(), block.data(),
                block.size());
    VkBufferImageCopy region{};
    region.bufferOffset = index * block.size();
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                    &region);
  }
  emulation->PrepareSubmit(&command_buffer, 1);
  emulation->ReleaseCommandBuffer(command_buffer);

  std::size_t dumped = 0;
  for (const auto& entry : std::filesystem::directory_iterator(dir)) {
    dumped += entry.path().extension() == ".png";
  }
  EXPECT_EQ(dumped, kImages);
  std::filesystem::remove_all(dir);
}

// The memory upscaling costs reaches the session log: a 32 px texture at
// 4x is 128 + 64 + 32 px of RGBA8 on the GPU, all of it upscaled.
TEST(VulkanEtc2EmulationTest, LogsTheMemoryOfUpscaledTextures) {
  const VkDevice device = FakeHandle<VkDevice>(0x16);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x26));
  ::testing::internal::CaptureStderr();
  CreateEtc2Image(*emulation, device, 32, 1);
  const std::string log = ::testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("[vulkan] ETC2 textures: 84 KiB on the GPU, 84 KiB of "
                     "it upscaled; 0 KiB of blocks kept on the CPU"),
            std::string::npos)
      << log;
}

// Heap 0 stands for system memory, heap 1 for the card's video memory.
std::unique_ptr<VulkanEtc2Emulation> EmulationWithVideoMemory(
    VkDevice device, std::uint64_t video_mib) {
  EXPECT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "4", 1), 0);
  auto emulation = std::make_unique<VulkanEtc2Emulation>();
  EXPECT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  VkPhysicalDeviceMemoryProperties memory = CoherentMemory();
  memory.memoryTypeCount = 2;
  memory.memoryTypes[1].propertyFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
  memory.memoryTypes[1].heapIndex = 1;
  memory.memoryHeapCount = 2;
  memory.memoryHeaps[0].size = VkDeviceSize{64} << 20;
  memory.memoryHeaps[1].size = VkDeviceSize{video_mib} << 20;
  memory.memoryHeaps[1].flags = VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
  emulation->RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x29), true,
                            memory, FakeGetDeviceProcAddr);
  return emulation;
}

// Upscaled textures take at most an eighth of video memory, 128 KiB on a
// 1 MiB card. A 32 px texture costs 84 KiB at 4x and 20 KiB at 2x, so past
// the budget the next ones step down to 2x, then 1x, and destroying one
// makes room for 4x again.
TEST(VulkanEtc2EmulationTest, StepsDownTheUpscaleWithinAShareOfVideoMemory) {
  const VkDevice device = FakeHandle<VkDevice>(0x17);
  auto emulation = EmulationWithVideoMemory(device, 1);

  ::testing::internal::CaptureStderr();
  const VkImage first = CreateEtc2Image(*emulation, device, 32, 1);
  std::string log = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(g_created_extent.width, 128u);
  EXPECT_NE(log.find("84 KiB of it upscaled (budget 128 KiB; 4x 1, 2x 0, "
                     "1x 0)"),
            std::string::npos)
      << log;

  ::testing::internal::CaptureStderr();
  CreateEtc2Image(*emulation, device, 32, 1);
  log = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(g_created_extent.width, 64u);
  EXPECT_EQ(g_created_mip_levels, 2u);
  EXPECT_NE(log.find("[vulkan] small texture upscaling stepped down to 2x: "
                     "104 KiB of a 128 KiB budget used, unknown free"),
            std::string::npos)
      << log;
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 64u);

  ::testing::internal::CaptureStderr();
  const VkImage fourth = CreateEtc2Image(*emulation, device, 32, 1);
  log = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(g_created_extent.width, 32u);
  EXPECT_EQ(g_created_mip_levels, 1u);
  EXPECT_NE(log.find("stepped down to 1x"), std::string::npos) << log;

  emulation->DestroyImage(device, first, nullptr);
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
  emulation->DestroyImage(device, fourth, nullptr);
}

// Past half the budget, textures above 32 px take 2x while 32 px ones still
// take 4x. On an 8 MiB card (1 MiB budget) a 64 px texture costs 336 KiB at
// 4x and 80 KiB at 2x.
TEST(VulkanEtc2EmulationTest, LargerSmallTexturesStepDownFirst) {
  const VkDevice device = FakeHandle<VkDevice>(0x18);
  auto emulation = EmulationWithVideoMemory(device, 8);
  CreateEtc2Image(*emulation, device, 64, 1);
  EXPECT_EQ(g_created_extent.width, 256u);
  CreateEtc2Image(*emulation, device, 64, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
}

// With more than twice the kept-free share of video memory free by the
// driver's count, larger small textures keep 4x past half the budget.
TEST(VulkanEtc2EmulationTest, LargerSmallTexturesKeep4xWithPlentyFree) {
  const VkDevice device = FakeHandle<VkDevice>(0x1b);
  auto emulation = EmulationWithVideoMemory(device, 8);
  emulation->SetMemoryBudgetQuery(
      device, [](VkPhysicalDeviceMemoryBudgetPropertiesEXT* budget) {
        budget->heapBudget[1] = VkDeviceSize{1} << 30;
        budget->heapUsage[1] = 0;
        return true;
      });
  CreateEtc2Image(*emulation, device, 64, 1);
  EXPECT_EQ(g_created_extent.width, 256u);
  CreateEtc2Image(*emulation, device, 64, 1);
  EXPECT_EQ(g_created_extent.width, 256u);
}

// On a small card a tenth of video memory is less than one loading burst of
// Roblox's own textures, so at least 96 MiB stays free: on a 512 MiB card
// with 96 MiB plus 100 KiB free, one 32 px texture fits at 4x (84 KiB) and
// the next fits at neither 4x nor 2x.
TEST(VulkanEtc2EmulationTest, KeepsAFixedFloorFreeOnASmallCard) {
  const VkDevice device = FakeHandle<VkDevice>(0x1c);
  auto emulation = EmulationWithVideoMemory(device, 512);
  emulation->SetMemoryBudgetQuery(
      device, [](VkPhysicalDeviceMemoryBudgetPropertiesEXT* budget) {
        budget->heapBudget[1] = VkDeviceSize{512} << 20;
        budget->heapUsage[1] =
            budget->heapBudget[1] - (VkDeviceSize{96} << 20) - 100 * 1024;
        return true;
      });
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 32u);
}

// The driver's free video memory gates upscaling too, keeping a tenth of
// video memory free for Roblox: with a tenth plus 100 KiB free, one 32 px
// texture fits at 4x (84 KiB) and the next fits at neither 4x nor 2x.
TEST(VulkanEtc2EmulationTest, KeepsATenthOfVideoMemoryFree) {
  const VkDevice device = FakeHandle<VkDevice>(0x19);
  auto emulation = EmulationWithVideoMemory(device, 1024);
  int queries = 0;
  emulation->SetMemoryBudgetQuery(
      device, [&queries](VkPhysicalDeviceMemoryBudgetPropertiesEXT* budget) {
        ++queries;
        budget->heapBudget[1] = VkDeviceSize{1} << 30;
        budget->heapUsage[1] =
            budget->heapBudget[1] - budget->heapBudget[1] / 10 - 100 * 1024;
        return true;
      });
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
  ::testing::internal::CaptureStderr();
  CreateEtc2Image(*emulation, device, 32, 1);
  const std::string log = ::testing::internal::GetCapturedStderr();
  EXPECT_EQ(g_created_extent.width, 32u);
  EXPECT_NE(log.find("stepped down to 1x: 84 KiB of a 128.0 MiB budget used, "
                     "102.5 MiB free"),
            std::string::npos)
      << log;
  // Both images fell within one refresh interval.
  EXPECT_EQ(queries, 1);
}

// MOCKTAIL_ETC2_VIDEO_MEMORY_MB makes a large card act as a small one, and
// the driver's own free memory is then not read.
TEST(VulkanEtc2EmulationTest, VideoMemoryOverrideActsAsASmallCard) {
  const VkDevice device = FakeHandle<VkDevice>(0x1a);
  EXPECT_EQ(setenv("MOCKTAIL_ETC2_VIDEO_MEMORY_MB", "1", 1), 0);
  auto emulation = EmulationWithVideoMemory(device, 1024);
  EXPECT_EQ(unsetenv("MOCKTAIL_ETC2_VIDEO_MEMORY_MB"), 0);
  int queries = 0;
  emulation->SetMemoryBudgetQuery(
      device, [&queries](VkPhysicalDeviceMemoryBudgetPropertiesEXT*) {
        ++queries;
        return false;
      });
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 128u);
  CreateEtc2Image(*emulation, device, 32, 1);
  EXPECT_EQ(g_created_extent.width, 64u);
  EXPECT_EQ(queries, 0);
}

// An upload of part of level 0 scales the whole level again, the new block
// among its kept neighbours, so the filter does not see a cut edge.
TEST(VulkanEtc2EmulationTest, UpscalesAPartialUploadWithItsNeighbours) {
  const VkDevice device = FakeHandle<VkDevice>(0x15);
  const VkBuffer source = FakeHandle<VkBuffer>(0x205);
  const VkCommandBuffer first = FakeHandle<VkCommandBuffer>(0x705);
  const VkCommandBuffer second = FakeHandle<VkCommandBuffer>(0x706);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_uploaded_regions.clear();
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x25));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
  MapSource(*emulation, device, source);

  std::vector<std::uint8_t> blocks;
  for (const std::uint8_t grey : {0x20, 0x60, 0xA0, 0xE0}) {
    const auto block = GreyBlock(grey);
    blocks.insert(blocks.end(), block.begin(), block.end());
  }
  VkBufferImageCopy whole{};
  whole.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  whole.imageExtent = {8, 8, 1};
  emulation->CmdCopyBufferToImage(device, first, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &whole);
  std::memcpy(g_source.data(), blocks.data(), blocks.size());
  emulation->PrepareSubmit(&first, 1);

  g_uploaded_regions.clear();
  VkBufferImageCopy part{};
  part.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  part.imageOffset = {4, 4, 0};
  part.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, second, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &part);
  const auto patch = GreyBlock(0x10);
  std::memcpy(g_source.data(), patch.data(), patch.size());
  emulation->PrepareSubmit(&second, 1);

  std::memcpy(blocks.data() + 3 * 8, patch.data(), patch.size());
  const VkBufferImageCopy* top = UploadedLevel(0);
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(top->imageOffset.x, 0);
  EXPECT_EQ(top->imageOffset.y, 0);
  EXPECT_EQ(top->imageExtent.width, 16u);
  EXPECT_EQ(top->imageExtent.height, 16u);
  ExpectStaged(*top,
               UpscaleSquare(DecodeSquare(blocks.data(), blocks.size(), 8), 8,
                             16));
  emulation->ReleaseCommandBuffer(first);
  emulation->ReleaseCommandBuffer(second);
}

// A later array-layer upload must not replace the layer-zero blocks used
// by a copy into a streamed, upscaled image and its subsequent partial update.
TEST(VulkanEtc2EmulationTest, LayerOneUploadDoesNotPoisonLayerZeroUpscale) {
  const VkDevice device = FakeHandle<VkDevice>(0x65);
  const VkBuffer source = FakeHandle<VkBuffer>(0x265);
  const VkCommandBuffer command = FakeHandle<VkCommandBuffer>(0x765);
  auto emulation = UpscalingEmulation("4", device,
                                      FakeHandle<VkPhysicalDevice>(0x66));
  MapSource(*emulation, device, source);
  VkImageCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  info.imageType = VK_IMAGE_TYPE_2D;
  info.extent = {8, 8, 1};
  info.mipLevels = 1;
  info.arrayLayers = 2;
  VkImage array = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateImage(device, &info, nullptr, &array), VK_SUCCESS);
  const VkImage destination = CreateEtc2Image(*emulation, device, 8, 1);
  ASSERT_EQ(g_created_extent.width, 32u);
  const auto layer_zero = GreyBlock(0x30);
  const auto layer_one = GreyBlock(0xB0);
  for (unsigned layer = 0; layer < 2; ++layer) {
    const auto& block = layer == 0 ? layer_zero : layer_one;
    for (unsigned i = 0; i < 4; ++i)
      std::memcpy(g_source.data() + i * 8, block.data(), 8);
    VkBufferImageCopy upload{};
    upload.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, layer, 1};
    upload.imageExtent = {8, 8, 1};
    emulation->CmdCopyBufferToImage(device, command, source, array,
                                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    1, &upload);
    ASSERT_EQ(emulation->PrepareSubmit(&command, 1, false).status, VK_SUCCESS);
    emulation->ReleaseCommandBuffer(command);
  }
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = copy.srcSubresource;
  copy.extent = {8, 8, 1};
  emulation->CmdCopyImage(device, command, array,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  ASSERT_EQ(emulation->PrepareSubmit(&command, 1, false).status, VK_SUCCESS);
  emulation->ReleaseCommandBuffer(command);
  g_uploaded_regions.clear();
  g_staging.fill(0xAA);
  const auto patch = GreyBlock(0x70);
  std::memcpy(g_source.data(), patch.data(), 8);
  VkBufferImageCopy part{};
  part.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  part.imageOffset = {4, 4, 0};
  part.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, command, source, destination,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &part);
  ASSERT_EQ(emulation->PrepareSubmit(&command, 1, false).status, VK_SUCCESS);
  std::array<std::uint8_t, 32> expected{};
  for (unsigned i = 0; i < 3; ++i)
    std::memcpy(expected.data() + i * 8, layer_zero.data(), 8);
  std::memcpy(expected.data() + 24, patch.data(), 8);
  const auto* top = UploadedLevel(0);
  ASSERT_NE(top, nullptr);
  ASSERT_EQ(top->imageExtent.width, 32u);
  ExpectStaged(*top, UpscaleSquare(DecodeSquare(expected.data(), 32, 8), 8, 32));
  emulation->ReleaseCommandBuffer(command);
}

// Block-rounded uploads (a 1x1 mip sent as 4x4) stop at the mip's edge.
TEST(VulkanEtc2EmulationTest, ClampsBlockRoundedUploadsToTheMip) {
  const VkDevice device = FakeHandle<VkDevice>(0x14);
  const VkBuffer source = FakeHandle<VkBuffer>(0x204);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x704);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_uploaded_regions.clear();
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x24));
  const VkImage image = CreateEtc2Image(*emulation, device, 4, 3);
  MapSource(*emulation, device, source);

  // Mip 2 is 1x1, and lands in host level 3 below the one top level.
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 0, 1};
  region.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &region);
  const auto block = GreyBlock(0x81);
  std::memcpy(g_source.data(), block.data(), block.size());
  emulation->PrepareSubmit(&command_buffer, 1);

  ASSERT_EQ(g_uploaded_regions.size(), 1u);
  const VkBufferImageCopy& uploaded = g_uploaded_regions[0];
  EXPECT_EQ(uploaded.imageSubresource.mipLevel, 3u);
  EXPECT_EQ(uploaded.imageExtent.width, 1u);
  EXPECT_EQ(uploaded.imageExtent.height, 1u);
  ExpectStaged(uploaded, {134, 134, 134, 255});
  EXPECT_EQ(g_staging[uploaded.bufferOffset + 4], 0xAA);
  emulation->ReleaseCommandBuffer(command_buffer);
}

// Levels 0 and 1 hold different texels. Each keeps its own below the top
// level, which is built from level 0 whichever order they are recorded in.
void ExpectEachLevelKept(bool level_zero_last) {
  const VkDevice device = FakeHandle<VkDevice>(0x15);
  const VkBuffer source = FakeHandle<VkBuffer>(0x205);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x705);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_uploaded_regions.clear();
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x25));
  const VkImage image = CreateEtc2Image(*emulation, device, 4, 3);
  MapSource(*emulation, device, source);

  const auto level0 = GreyBlock(0x81);
  const auto level1 = GreyBlock(0x88);
  std::memcpy(g_source.data(), level0.data(), level0.size());
  std::memcpy(g_source.data() + 8, level1.data(), level1.size());
  std::array<VkBufferImageCopy, 2> regions{};
  regions[0].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  regions[0].imageExtent = {4, 4, 1};
  regions[1].bufferOffset = 8;
  regions[1].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
  regions[1].imageExtent = {2, 2, 1};
  if (level_zero_last) {
    std::swap(regions[0], regions[1]);
  }
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 2,
                                  regions.data());
  emulation->PrepareSubmit(&command_buffer, 1);

  const std::vector<std::uint8_t> texels0 =
      DecodeSquare(level0.data(), level0.size(), 4);
  const std::vector<std::uint8_t> texels1 =
      DecodeSquare(level1.data(), level1.size(), 2);
  ASSERT_NE(texels0[0], texels1[0]);
  ASSERT_EQ(g_uploaded_regions.size(), 3u);
  for (std::uint32_t mip = 0; mip < 3; ++mip) {
    ASSERT_NE(UploadedLevel(mip), nullptr) << mip;
  }
  ExpectStaged(*UploadedLevel(0), UpscaleSquare(texels0, 4, 8));
  ExpectStaged(*UploadedLevel(1), texels0);
  ExpectStaged(*UploadedLevel(2), texels1);
  emulation->ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, KeepsEachLevelsOwnTexels) {
  ExpectEachLevelKept(false);
}

TEST(VulkanEtc2EmulationTest, KeepsEachLevelsOwnTexelsWithLevelZeroLast) {
  ExpectEachLevelKept(true);
}

// Ported from upstream's DefaultPreservesStreamedMipChain. Roblox streams a
// texture's levels, each with its own content, and moves the levels it has
// into a larger image as a sharper one arrives. `upscale` is the
// MOCKTAIL_SMALL_TEXTURE_UPSCALE value, or null for the default; `top` is
// the levels it adds above the texture's own.
void ExpectStreamedMipChainKept(const char* upscale, std::uint32_t top) {
  const VkDevice device = FakeHandle<VkDevice>(0x2a);
  const VkBuffer source = FakeHandle<VkBuffer>(0x22a);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x72a);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_uploaded_regions.clear();
  auto emulation =
      UpscalingEmulation(upscale, device, FakeHandle<VkPhysicalDevice>(0x3a));

  // 8x8 with 4 levels, so every level fits the 64-byte source.
  constexpr std::uint32_t kMips = 4;
  const VkImage image = CreateEtc2Image(*emulation, device, 8, kMips);
  EXPECT_EQ(g_created_extent.width, 8u << top);
  EXPECT_EQ(g_created_extent.height, 8u << top);
  EXPECT_EQ(g_created_mip_levels, kMips + top);
  MapSource(*emulation, device, source);

  // Each level gets its own grey: rebuilding a level from level 0 loses it.
  std::array<VkBufferImageCopy, kMips> regions{};
  std::vector<std::vector<std::uint8_t>> expected(kMips);
  VkDeviceSize offset = 0;
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    const std::uint32_t size = 8u >> mip;
    const std::uint32_t blocks = ((size + 3) / 4) * ((size + 3) / 4);
    const auto block = GreyBlock(static_cast<std::uint8_t>(0x80 + mip * 0x10));
    for (std::uint32_t index = 0; index < blocks; ++index) {
      std::memcpy(g_source.data() + offset + index * 8, block.data(), 8);
    }
    expected[mip] = DecodeSquare(g_source.data() + offset, blocks * 8, size);
    regions[mip].bufferOffset = offset;
    regions[mip].imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
    regions[mip].imageExtent = {size, size, 1};
    offset += blocks * 8;
  }
  ASSERT_NE(expected[0], expected[1]);
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kMips,
                                  regions.data());
  emulation->PrepareSubmit(&command_buffer, 1);
  ASSERT_EQ(g_uploaded_regions.size(), kMips + top);
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    SCOPED_TRACE(mip);
    const VkBufferImageCopy* uploaded = UploadedLevel(mip + top);
    ASSERT_NE(uploaded, nullptr);
    EXPECT_EQ(uploaded->imageExtent.width, 8u >> mip);
    EXPECT_EQ(uploaded->imageExtent.height, 8u >> mip);
    ExpectStaged(*uploaded, expected[mip]);
  }
  for (std::uint32_t level = 0; level < top; ++level) {
    SCOPED_TRACE(level);
    const std::uint32_t size = (8u << top) >> level;
    const VkBufferImageCopy* uploaded = UploadedLevel(level);
    ASSERT_NE(uploaded, nullptr);
    EXPECT_EQ(uploaded->imageExtent.width, size);
    ExpectStaged(*uploaded, UpscaleSquare(expected[0], 8, size));
  }
  emulation->ReleaseCommandBuffer(command_buffer);

  // A sharper level arrives: the existing levels move down one in a 16x16
  // image, copied as they are rather than scaled.
  const VkImage larger = CreateEtc2Image(*emulation, device, 16, kMips + 1);
  std::array<VkImageCopy, kMips> copies{};
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    copies[mip].srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip, 0, 1};
    copies[mip].dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, mip + 1, 0, 1};
    copies[mip].extent = {8u >> mip, 8u >> mip, 1};
  }
  g_blit_calls = 0;
  g_image_copies.clear();
  emulation->CmdCopyImage(device, command_buffer, image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, larger,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, kMips,
                          copies.data());
  EXPECT_EQ(g_blit_calls, 0u);
  ASSERT_EQ(g_image_copies.size(), kMips);
  for (std::uint32_t mip = 0; mip < kMips; ++mip) {
    SCOPED_TRACE(mip);
    EXPECT_EQ(g_image_copies[mip].srcSubresource.mipLevel, mip + top);
    EXPECT_EQ(g_image_copies[mip].dstSubresource.mipLevel, mip + 1 + top);
    EXPECT_EQ(g_image_copies[mip].extent.width, 8u >> mip);
    EXPECT_EQ(g_image_copies[mip].extent.height, 8u >> mip);
  }
  emulation->DestroyImage(device, larger, nullptr);
  emulation->DestroyImage(device, image, nullptr);
}

TEST(VulkanEtc2EmulationTest, OneTimesUpscaleKeepsTheStreamedMipChain) {
  ExpectStreamedMipChainKept("1", 0);
}

TEST(VulkanEtc2EmulationTest, TwoTimesUpscaleKeepsTheStreamedMipChain) {
  ExpectStreamedMipChainKept("2", 1);
}

TEST(VulkanEtc2EmulationTest, FourTimesUpscaleKeepsTheStreamedMipChain) {
  ExpectStreamedMipChainKept("4", 2);
}

// Moving streamed levels into a larger image while their decode still runs
// blocked the submitting thread until it finished.
TEST(VulkanEtc2EmulationTest, StreamedLevelCopiesLeaveTheDecodeWaitToTheGpu) {
  const VkDevice device = FakeHandle<VkDevice>(0x2f);
  const VkBuffer source = FakeHandle<VkBuffer>(0x22f);
  const VkCommandBuffer upload_buffer = FakeHandle<VkCommandBuffer>(0x72f);
  const VkCommandBuffer copy_buffer = FakeHandle<VkCommandBuffer>(0x730);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();
  EXPECT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "2", 1), 0);
  auto emulation = std::make_unique<VulkanEtc2Emulation>();
  EXPECT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  emulation->RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x3f), true,
                            CoherentMemory(), FakeGetDeviceProcAddr, true);
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
  MapSource(*emulation, device, source);
  const auto block = GreyBlock(0x90);
  for (std::size_t index = 0; index < 4; ++index) {
    std::memcpy(g_source.data() + index * 8, block.data(), 8);
  }
  VkBufferImageCopy upload{};
  upload.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  upload.imageExtent = {8, 8, 1};
  emulation->CmdCopyBufferToImage(device, upload_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &upload);
  HoldDecodeSignals(true);
  const Etc2SubmitWait decode =
      emulation->PrepareSubmit(&upload_buffer, 1, true);
  ASSERT_NE(decode.semaphore, VK_NULL_HANDLE);
  ASSERT_TRUE(WaitForHeldSignal());

  const VkImage larger = CreateEtc2Image(*emulation, device, 16, 2);
  VkImageCopy copy{};
  copy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  copy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
  copy.extent = {8, 8, 1};
  emulation->CmdCopyImage(device, copy_buffer, image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, larger,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);
  auto submit = std::async(std::launch::async, [&] {
    return emulation->PrepareSubmit(&copy_buffer, 1, true);
  });
  const bool returned =
      submit.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
  HoldDecodeSignals(false);
  ASSERT_TRUE(returned) << "the copy submit waited for the decode";
  const Etc2SubmitWait wait = submit.get();
  EXPECT_EQ(wait.semaphore, decode.semaphore);
  EXPECT_GT(wait.value, decode.value);
  emulation->ReleaseCommandBuffer(copy_buffer);
  emulation->ReleaseCommandBuffer(upload_buffer);
  emulation->DestroyImage(device, larger, nullptr);
  emulation->DestroyImage(device, image, nullptr);
}

bool WaitForSignalled(std::uint64_t value) {
  std::unique_lock<std::mutex> lock(g_signal_mutex);
  return g_signal_changed.wait_for(lock, std::chrono::seconds(5), [value] {
    return std::find(g_signalled.begin(), g_signalled.end(), value) !=
           g_signalled.end();
  });
}

// An emulation that decodes off the submitting thread, 2x upscaled, with an
// 8x8 grey source mapped.
std::unique_ptr<VulkanEtc2Emulation> AsyncUpscalingEmulation(VkDevice device,
                                                             VkBuffer source) {
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();
  EXPECT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "2", 1), 0);
  auto emulation = std::make_unique<VulkanEtc2Emulation>();
  EXPECT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  emulation->RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x3f), true,
                            CoherentMemory(), FakeGetDeviceProcAddr, true);
  MapSource(*emulation, device, source);
  const auto block = GreyBlock(0x90);
  for (std::size_t index = 0; index < 4; ++index) {
    std::memcpy(g_source.data() + index * 8, block.data(), 8);
  }
  return emulation;
}

void UploadWhole8x8(VulkanEtc2Emulation& emulation, VkDevice device,
                    VkCommandBuffer command_buffer, VkBuffer source,
                    VkImage image) {
  VkBufferImageCopy whole{};
  whole.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  whole.imageExtent = {8, 8, 1};
  emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                 &whole);
}

// Restarting a level destroys textures whose decode is still queued, and the
// driver hands their handles straight back.
TEST(VulkanEtc2EmulationTest, AReusedImageHandleNeitherWaitsNorTakesOldBlocks) {
  const VkDevice device = FakeHandle<VkDevice>(0x40);
  const VkBuffer source = FakeHandle<VkBuffer>(0x240);
  const VkCommandBuffer held = FakeHandle<VkCommandBuffer>(0x740);
  const VkCommandBuffer queued = FakeHandle<VkCommandBuffer>(0x741);
  const VkCommandBuffer part_buffer = FakeHandle<VkCommandBuffer>(0x742);
  auto emulation = AsyncUpscalingEmulation(device, source);

  // The decode thread stops on the first batch, so the second stays queued.
  const VkImage first = CreateEtc2Image(*emulation, device, 8, 1);
  UploadWhole8x8(*emulation, device, held, source, first);
  HoldDecodeSignals(true);
  ASSERT_NE(emulation->PrepareSubmit(&held, 1, true).semaphore,
            VK_NULL_HANDLE);
  ASSERT_TRUE(WaitForHeldSignal());
  const VkImage old = CreateEtc2Image(*emulation, device, 8, 1);
  UploadWhole8x8(*emulation, device, queued, source, old);
  const Etc2SubmitWait old_decode =
      emulation->PrepareSubmit(&queued, 1, true);
  ASSERT_NE(old_decode.semaphore, VK_NULL_HANDLE);
  emulation->DestroyImage(device, old, nullptr);

  g_next_image = reinterpret_cast<std::uintptr_t>(old);
  auto create = std::async(std::launch::async, [&] {
    return CreateEtc2Image(*emulation, device, 8, 1);
  });
  const bool returned =
      create.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
  HoldDecodeSignals(false);
  ASSERT_TRUE(returned) << "creating the image waited for the old decode";
  const VkImage reused = create.get();
  ASSERT_EQ(reused, old);
  ASSERT_TRUE(WaitForSignalled(old_decode.value));

  // With the old image's blocks, a part upload would be widened to the mip.
  g_uploaded_regions.clear();
  VkBufferImageCopy part{};
  part.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  part.imageOffset = {4, 4, 0};
  part.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, part_buffer, source, reused,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &part);
  emulation->PrepareSubmit(&part_buffer, 1);
  const VkBufferImageCopy* top = UploadedLevel(0);
  ASSERT_NE(top, nullptr);
  EXPECT_EQ(top->imageExtent.width, 8u)
      << "the new image scaled the old image's blocks";
  emulation->ReleaseCommandBuffer(part_buffer);
  emulation->ReleaseCommandBuffer(queued);
  emulation->ReleaseCommandBuffer(held);
  emulation->DestroyImage(device, reused, nullptr);
  emulation->DestroyImage(device, first, nullptr);
}

// Resetting a command buffer whose decode is still queued does not wait for
// it; the staging goes back once the decode is done.
TEST(VulkanEtc2EmulationTest, ReleasingACommandBufferDoesNotWaitForItsDecode) {
  const VkDevice device = FakeHandle<VkDevice>(0x41);
  const VkBuffer source = FakeHandle<VkBuffer>(0x241);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x743);
  auto emulation = AsyncUpscalingEmulation(device, source);
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
  UploadWhole8x8(*emulation, device, command_buffer, source, image);
  HoldDecodeSignals(true);
  const Etc2SubmitWait decode =
      emulation->PrepareSubmit(&command_buffer, 1, true);
  ASSERT_NE(decode.semaphore, VK_NULL_HANDLE);
  ASSERT_TRUE(WaitForHeldSignal());

  auto release = std::async(std::launch::async, [&] {
    emulation->ReleaseCommandBuffer(command_buffer);
  });
  const bool returned =
      release.wait_for(std::chrono::seconds(2)) == std::future_status::ready;
  HoldDecodeSignals(false);
  ASSERT_TRUE(returned) << "releasing the command buffer waited for its decode";
  release.get();
  EXPECT_TRUE(emulation->HasCommands()) << "the staging went back too early";

  // A later release hands the staging back once the decode is done.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (emulation->HasCommands() &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
    emulation->ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_FALSE(emulation->HasCommands());
  emulation->DestroyImage(device, image, nullptr);
}

// A view starting at level 0 takes the top levels too; one starting lower
// moves down past them.
TEST(VulkanEtc2EmulationTest, ViewsOfAnUpscaledImageIncludeTheTopLevels) {
  const VkDevice device = FakeHandle<VkDevice>(0x2b);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3b));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  const VkImage large = CreateEtc2Image(*emulation, device, 128, 8);

  const auto view_of = [&](VkImage target, std::uint32_t base,
                           std::uint32_t count) {
    VkImageViewCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = target;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base, count, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateImageView(device, &info, nullptr, &view),
              VK_SUCCESS);
    return g_view_range;
  };
  VkImageSubresourceRange range = view_of(image, 0, 4);
  EXPECT_EQ(range.baseMipLevel, 0u);
  EXPECT_EQ(range.levelCount, 6u);
  range = view_of(image, 1, 3);
  EXPECT_EQ(range.baseMipLevel, 3u);
  EXPECT_EQ(range.levelCount, 3u);
  range = view_of(image, 0, VK_REMAINING_MIP_LEVELS);
  EXPECT_EQ(range.baseMipLevel, 0u);
  EXPECT_EQ(range.levelCount, VK_REMAINING_MIP_LEVELS);
  range = view_of(large, 1, 2);
  EXPECT_EQ(range.baseMipLevel, 1u);
  EXPECT_EQ(range.levelCount, 2u);
}

TEST(VulkanEtc2EmulationTest, CreatesSamplersThroughTheHost) {
  const VkDevice device = FakeHandle<VkDevice>(0x2d);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3d));
  VkSamplerCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  info.maxLod = VK_LOD_CLAMP_NONE;
  VkSampler sampler = VK_NULL_HANDLE;
  g_create_sampler_calls = 0;
  EXPECT_EQ(emulation->CreateSampler(device, &info, nullptr, &sampler),
            VK_SUCCESS);
  EXPECT_EQ(sampler, FakeHandle<VkSampler>(0x810));
  EXPECT_EQ(g_create_sampler_calls, 1u);
}

// Layout transitions must reach the top levels and the shifted ones, through
// every command that carries image barriers.
TEST(VulkanEtc2EmulationTest, BarriersOnAnUpscaledImageCoverTheTopLevels) {
  const VkDevice device = FakeHandle<VkDevice>(0x2c);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x72c);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3c));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  const VkImage large = CreateEtc2Image(*emulation, device, 128, 8);

  std::array<VkImageMemoryBarrier, 3> barriers{};
  for (VkImageMemoryBarrier& barrier : barriers) {
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = image;
  }
  barriers[0].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  barriers[1].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 1, 0, 1};
  barriers[2].image = large;
  barriers[2].subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 2, 1, 0, 1};
  const auto expect_remapped = [](std::uint32_t base0, std::uint32_t count0,
                                  std::uint32_t base1, std::uint32_t base2) {
    EXPECT_EQ(base0, 0u);
    EXPECT_EQ(count0, 6u);
    EXPECT_EQ(base1, 4u);
    EXPECT_EQ(base2, 2u);
  };

  g_image_barriers.clear();
  emulation->CmdPipelineBarrier(
      device, command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 3,
      barriers.data());
  ASSERT_EQ(g_image_barriers.size(), 3u);
  expect_remapped(g_image_barriers[0].subresourceRange.baseMipLevel,
                  g_image_barriers[0].subresourceRange.levelCount,
                  g_image_barriers[1].subresourceRange.baseMipLevel,
                  g_image_barriers[2].subresourceRange.baseMipLevel);

  g_image_barriers.clear();
  const VkEvent event = FakeHandle<VkEvent>(0x90);
  emulation->CmdWaitEvents(device, command_buffer, 1, &event,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, nullptr,
                           0, nullptr, 3, barriers.data());
  ASSERT_EQ(g_image_barriers.size(), 3u);
  expect_remapped(g_image_barriers[0].subresourceRange.baseMipLevel,
                  g_image_barriers[0].subresourceRange.levelCount,
                  g_image_barriers[1].subresourceRange.baseMipLevel,
                  g_image_barriers[2].subresourceRange.baseMipLevel);

  std::array<VkImageMemoryBarrier2, 3> barriers2{};
  for (std::size_t index = 0; index < barriers2.size(); ++index) {
    barriers2[index].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    barriers2[index].image = barriers[index].image;
    barriers2[index].subresourceRange = barriers[index].subresourceRange;
  }
  VkDependencyInfo dependency{};
  dependency.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
  dependency.imageMemoryBarrierCount = 3;
  dependency.pImageMemoryBarriers = barriers2.data();
  g_image_barriers2.clear();
  emulation->CmdPipelineBarrier2(device, command_buffer, &dependency);
  ASSERT_EQ(g_image_barriers2.size(), 3u);
  expect_remapped(g_image_barriers2[0].subresourceRange.baseMipLevel,
                  g_image_barriers2[0].subresourceRange.levelCount,
                  g_image_barriers2[1].subresourceRange.baseMipLevel,
                  g_image_barriers2[2].subresourceRange.baseMipLevel);

  g_image_barriers2.clear();
  emulation->CmdWaitEvents2(device, command_buffer, 1, &event, &dependency);
  ASSERT_EQ(g_image_barriers2.size(), 3u);
  expect_remapped(g_image_barriers2[0].subresourceRange.baseMipLevel,
                  g_image_barriers2[0].subresourceRange.levelCount,
                  g_image_barriers2[1].subresourceRange.baseMipLevel,
                  g_image_barriers2[2].subresourceRange.baseMipLevel);

  // vkCmdWaitEvents2 must see the dependency vkCmdSetEvent2 was given.
  g_image_barriers2.clear();
  emulation->CmdSetEvent2(device, command_buffer, event, &dependency);
  ASSERT_EQ(g_image_barriers2.size(), 3u);
  expect_remapped(g_image_barriers2[0].subresourceRange.baseMipLevel,
                  g_image_barriers2[0].subresourceRange.levelCount,
                  g_image_barriers2[1].subresourceRange.baseMipLevel,
                  g_image_barriers2[2].subresourceRange.baseMipLevel);

  // Barriers on images without top levels reach the driver untouched.
  emulation->CmdPipelineBarrier(
      device, command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
      &barriers[2]);
  EXPECT_EQ(g_image_barrier_array, &barriers[2]);
  dependency.imageMemoryBarrierCount = 1;
  dependency.pImageMemoryBarriers = &barriers2[2];
  emulation->CmdPipelineBarrier2(device, command_buffer, &dependency);
  EXPECT_EQ(g_image_barrier_array, &barriers2[2]);
}

// A sampler whose minLod skips the app's level 0 must skip the top levels
// too, so it is swapped for one shifted by them wherever it meets a view that
// includes them.
// Reporters' logs show how a clamped sampler reaches the shader, once per
// way, so a sampler the swap can't cover is visible.
TEST(VulkanEtc2EmulationTest, LogsHowClampedSamplersAreBound) {
  const VkDevice device = FakeHandle<VkDevice>(0x2a);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3a));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  const auto view_of = [&](std::uint32_t base) {
    VkImageViewCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base,
                             VK_REMAINING_MIP_LEVELS, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateImageView(device, &info, nullptr, &view),
              VK_SUCCESS);
    return view;
  };
  const VkImageView with_top = view_of(0);
  const VkImageView own = view_of(1);
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.minLod = 1;
  sampler_info.maxLod = VK_LOD_CLAMP_NONE;
  VkSampler clamped = VK_NULL_HANDLE;
  ASSERT_EQ(
      emulation->CreateSampler(device, &sampler_info, nullptr, &clamped),
      VK_SUCCESS);
  const auto write = [&](VkDescriptorType type, VkImageView view) {
    const VkDescriptorImageInfo info{clamped, view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.descriptorType = type;
    write.descriptorCount = 1;
    write.pImageInfo = &info;
    emulation->UpdateDescriptorSets(device, 1, &write, 0, nullptr);
  };
  testing::internal::CaptureStderr();
  write(VK_DESCRIPTOR_TYPE_SAMPLER, VK_NULL_HANDLE);
  write(VK_DESCRIPTOR_TYPE_SAMPLER, VK_NULL_HANDLE);
  write(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, own);
  write(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, with_top);
  VkDescriptorSetLayoutBinding binding{};
  binding.binding = 3;
  binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  binding.descriptorCount = 1;
  binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
  binding.pImmutableSamplers = &clamped;
  VkDescriptorSetLayoutCreateInfo layout_info{};
  layout_info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
  layout_info.bindingCount = 1;
  layout_info.pBindings = &binding;
  VkDescriptorSetLayout layout = VK_NULL_HANDLE;
  EXPECT_EQ(emulation->CreateDescriptorSetLayout(device, &layout_info,
                                                 nullptr, &layout),
            VK_SUCCESS);
  const std::string log = testing::internal::GetCapturedStderr();
  const auto count = [&log](const std::string& text) {
    std::size_t found = 0;
    for (std::size_t at = log.find(text); at != std::string::npos;
         at = log.find(text, at + 1)) {
      ++found;
    }
    return found;
  };
  EXPECT_EQ(count("sampler lod min=1 max=1000 bound as a separate sampler"),
            1u)
      << log;
  EXPECT_EQ(count("sampler lod min=1 max=1000 bound with a view without top "
                  "levels"),
            1u)
      << log;
  EXPECT_EQ(count("sampler lod min=1 max=1000 bound with an upscaled view "
                  "(top=2)"),
            1u)
      << log;
  EXPECT_EQ(count("sampler lod min=1 max=1000 is immutable in a descriptor "
                  "set layout (binding 3), so it keeps its clamps"),
            1u)
      << log;
}

TEST(VulkanEtc2EmulationTest, ShiftsClampedSamplersOnViewsWithTopLevels) {
  const VkDevice device = FakeHandle<VkDevice>(0x28);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x728);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x38));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  const auto view_of = [&](std::uint32_t base) {
    VkImageViewCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    info.image = image;
    info.viewType = VK_IMAGE_VIEW_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
    info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, base,
                             VK_REMAINING_MIP_LEVELS, 0, 1};
    VkImageView view = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateImageView(device, &info, nullptr, &view),
              VK_SUCCESS);
    return view;
  };
  const VkImageView with_top = view_of(0);
  const VkImageView own = view_of(1);
  const auto sampler_of = [&](float min_lod) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.minLod = min_lod;
    info.maxLod = min_lod > 0 ? 8 : VK_LOD_CLAMP_NONE;
    VkSampler sampler = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateSampler(device, &info, nullptr, &sampler),
              VK_SUCCESS);
    return sampler;
  };
  g_create_sampler_calls = 0;
  g_created_samplers.clear();
  const VkSampler clamped = sampler_of(1);
  const VkSampler plain = sampler_of(0);

  std::array<VkDescriptorImageInfo, 4> images{{
      {clamped, with_top, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {plain, with_top, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {clamped, own, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {clamped, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED},
  }};
  std::array<VkWriteDescriptorSet, 2> writes{};
  for (VkWriteDescriptorSet& write : writes) {
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  }
  writes[0].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  writes[0].descriptorCount = 3;
  writes[0].pImageInfo = images.data();
  writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
  writes[1].descriptorCount = 1;
  writes[1].pImageInfo = &images[3];
  g_written_samplers.clear();
  emulation->UpdateDescriptorSets(device, 2, writes.data(), 0, nullptr);
  ASSERT_EQ(g_written_samplers.size(), 4u);
  const VkSampler shifted = g_written_samplers[0];
  EXPECT_NE(shifted, clamped);
  EXPECT_EQ(g_written_samplers[1], plain);
  EXPECT_EQ(g_written_samplers[2], clamped);
  EXPECT_EQ(g_written_samplers[3], clamped);
  ASSERT_EQ(g_created_samplers.size(), 3u);
  EXPECT_EQ(g_created_samplers[2].first, shifted);
  EXPECT_EQ(g_created_samplers[2].second.minLod, 3.0f);
  EXPECT_EQ(g_created_samplers[2].second.maxLod, 10.0f);
  // The application's descriptors are left as they were.
  EXPECT_EQ(images[0].sampler, clamped);

  // The shifted sampler is made once, and every other path uses it.
  g_written_samplers.clear();
  emulation->UpdateDescriptorSets(device, 1, writes.data(), 0, nullptr);
  emulation->CmdPushDescriptorSet(device, command_buffer,
                                  VK_PIPELINE_BIND_POINT_GRAPHICS,
                                  VK_NULL_HANDLE, 0, 1, writes.data());
  VkDescriptorUpdateTemplateEntry entry{};
  entry.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  entry.descriptorCount = 1;
  entry.stride = sizeof(VkDescriptorImageInfo);
  VkDescriptorUpdateTemplateCreateInfo template_info{};
  template_info.sType =
      VK_STRUCTURE_TYPE_DESCRIPTOR_UPDATE_TEMPLATE_CREATE_INFO;
  template_info.descriptorUpdateEntryCount = 1;
  template_info.pDescriptorUpdateEntries = &entry;
  VkDescriptorUpdateTemplate update = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateDescriptorUpdateTemplate(device, &template_info,
                                                      nullptr, &update),
            VK_SUCCESS);
  emulation->UpdateDescriptorSetWithTemplate(device, VK_NULL_HANDLE, update,
                                             images.data());
  emulation->CmdPushDescriptorSetWithTemplate(
      device, command_buffer, update, VK_NULL_HANDLE, 0, images.data());
  EXPECT_EQ(g_written_samplers,
            (std::vector<VkSampler>{shifted, plain, clamped, shifted, plain,
                                    clamped, shifted, shifted}));
  EXPECT_EQ(g_created_samplers.size(), 3u);
  EXPECT_EQ(images[0].sampler, clamped);

  VkBaseInStructure extension{};
  // Combined samplers ignore pBufferInfo and pTexelBufferView. Deliberately
  // leave both uninitialized, including on the shifted update and push paths.
  VkWriteDescriptorSet single;
  single.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  single.pNext = &extension;
  single.dstSet = FakeHandle<VkDescriptorSet>(0x820);
  single.dstBinding = 7;
  single.dstArrayElement = 0;
  single.descriptorCount = 1;
  single.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  const auto check_single = [&](const VkDescriptorImageInfo& info,
                                VkSampler expected) {
    single.pImageInfo = &info;
    g_written_samplers.clear();
    g_expected_single = &single;
    emulation->UpdateDescriptorSets(device, 1, &single, 0, nullptr);
    emulation->CmdPushDescriptorSet(device, command_buffer,
                                    VK_PIPELINE_BIND_POINT_GRAPHICS,
                                    VK_NULL_HANDLE, 0, 1, &single);
    g_expected_single = nullptr;
    EXPECT_EQ(g_written_samplers, (std::vector<VkSampler>{expected, expected}));
    EXPECT_EQ(single.pImageInfo, &info);
  };
  check_single(images[0], shifted);
  check_single(images[1], plain);
  check_single(images[2], clamped);
  EXPECT_EQ(images[0].sampler, clamped);
  const VkSampler failed = sampler_of(2);
  const VkDescriptorImageInfo fallback{failed, with_top, images[0].imageLayout};
  g_fail_sampler = true;
  check_single(fallback, failed);
  g_fail_sampler = false;
  emulation->DestroySampler(device, failed, nullptr);

  // Exercise both inline and overflow scratch, with multiple heap-backed
  // writes and mixed shifted/unshifted inputs. Pointer stability matters
  // when the outer vector grows while it holds previous image arrays.
  for (unsigned count : {4u, 12u}) {
    std::vector<VkDescriptorImageInfo> many(count * 40);
    std::vector<VkWriteDescriptorSet> many_writes(count);
    for (unsigned i = 0; i < count; ++i) {
      auto& write = many_writes[i];
      write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
      write.descriptorCount = 40;
      write.pImageInfo = many.data() + i * 40;
      for (unsigned j = 0; j < 40; ++j) {
        many[i * 40 + j] = (j % 2 == 0) ? images[0] : images[1];
      }
    }
    g_written_samplers.clear();
    emulation->UpdateDescriptorSets(device, count, many_writes.data(), 0, nullptr);
    ASSERT_EQ(g_written_samplers.size(), many.size());
    for (std::size_t j = 0; j < many.size(); ++j) {
      EXPECT_EQ(g_written_samplers[j], j % 2 == 0 ? shifted : plain);
      EXPECT_EQ(many[j].sampler, j % 2 == 0 ? clamped : plain);
    }
  }

  // A destroyed view is forgotten, and a destroyed sampler takes its shifted
  // copy with it.
  emulation->DestroyImageView(device, with_top, nullptr);
  g_written_samplers.clear();
  emulation->UpdateDescriptorSets(device, 1, writes.data(), 0, nullptr);
  EXPECT_EQ(g_written_samplers[0], clamped);
  g_destroyed_samplers.clear();
  emulation->DestroySampler(device, clamped, nullptr);
  EXPECT_EQ(g_destroyed_samplers,
            (std::vector<VkSampler>{shifted, clamped}));
  emulation->DestroyDescriptorUpdateTemplate(device, update, nullptr);
}

// A finite maxLod counts the app's levels, so it is shifted past the top
// levels too, while a minLod of 0 stays 0 to keep them reachable.
TEST(VulkanEtc2EmulationTest, ShiftsTheMaxLodOfSamplersOnViewsWithTopLevels) {
  const VkDevice device = FakeHandle<VkDevice>(0x26);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x36));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  VkImageViewCreateInfo view_info{};
  view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view_info.image = image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateImageView(device, &view_info, nullptr, &view),
            VK_SUCCESS);
  const auto sampler_of = [&](float max_lod) {
    VkSamplerCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    info.maxLod = max_lod;
    VkSampler sampler = VK_NULL_HANDLE;
    EXPECT_EQ(emulation->CreateSampler(device, &info, nullptr, &sampler),
              VK_SUCCESS);
    return sampler;
  };
  g_create_sampler_calls = 0;
  g_created_samplers.clear();
  const VkSampler finite = sampler_of(3);
  const VkSampler unclamped = sampler_of(VK_LOD_CLAMP_NONE);
  const std::array<VkDescriptorImageInfo, 2> images{{
      {finite, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
      {unclamped, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
  }};
  VkWriteDescriptorSet write{};
  write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
  write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  write.descriptorCount = 2;
  write.pImageInfo = images.data();
  g_written_samplers.clear();
  emulation->UpdateDescriptorSets(device, 1, &write, 0, nullptr);
  ASSERT_EQ(g_written_samplers.size(), 2u);
  EXPECT_NE(g_written_samplers[0], finite);
  EXPECT_EQ(g_written_samplers[1], unclamped);
  ASSERT_EQ(g_created_samplers.size(), 3u);
  EXPECT_EQ(g_created_samplers[2].second.minLod, 0.0f);
  EXPECT_EQ(g_created_samplers[2].second.maxLod, 5.0f);
}

// Reading back or blitting from an upscaled image reaches its own levels, not
// the top levels above them.
TEST(VulkanEtc2EmulationTest, ReadsAndBlitsTheOwnLevelsOfAnUpscaledImage) {
  const VkDevice device = FakeHandle<VkDevice>(0x2a);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x72a);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3a));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  const VkImage other = FakeHandle<VkImage>(0x5a);
  const VkBuffer buffer = FakeHandle<VkBuffer>(0x6a);

  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
  region.imageExtent = {4, 4, 1};
  g_readback_mips.clear();
  emulation->CmdCopyImageToBuffer(device, command_buffer, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer,
                                  1, &region);
  VkBufferImageCopy2 region2{};
  region2.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
  region2.imageSubresource = region.imageSubresource;
  region2.imageExtent = region.imageExtent;
  VkCopyImageToBufferInfo2 info{};
  info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2;
  info.srcImage = image;
  info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  info.dstBuffer = buffer;
  info.regionCount = 1;
  info.pRegions = &region2;
  emulation->CmdCopyImageToBuffer2(device, command_buffer, &info);
  info.srcImage = other;
  emulation->CmdCopyImageToBuffer2(device, command_buffer, &info);
  EXPECT_EQ(g_readback_mips, (std::vector<std::uint32_t>{3, 3, 1}));

  VkImageBlit blit{};
  blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  g_blits.clear();
  emulation->CmdBlitImage(device, command_buffer, image,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, other,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
                          VK_FILTER_LINEAR);
  VkImageBlit2 blit2{};
  blit2.sType = VK_STRUCTURE_TYPE_IMAGE_BLIT_2;
  blit2.srcSubresource = blit.srcSubresource;
  blit2.dstSubresource = blit.dstSubresource;
  VkBlitImageInfo2 blit_info{};
  blit_info.sType = VK_STRUCTURE_TYPE_BLIT_IMAGE_INFO_2;
  blit_info.srcImage = image;
  blit_info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
  blit_info.dstImage = other;
  blit_info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  blit_info.regionCount = 1;
  blit_info.pRegions = &blit2;
  blit_info.filter = VK_FILTER_LINEAR;
  emulation->CmdBlitImage2(device, command_buffer, &blit_info);
  ASSERT_EQ(g_blits.size(), 2u);
  for (const VkImageBlit& recorded : g_blits) {
    EXPECT_EQ(recorded.srcSubresource.mipLevel, 2u);
    EXPECT_EQ(recorded.dstSubresource.mipLevel, 0u);
  }
}

TEST(VulkanEtc2EmulationTest, ReadbackCannotWriteDecodedTexelsPastGuestBuffer) {
  const VkDevice device = FakeHandle<VkDevice>(0x2a);
  const VkCommandBuffer command = FakeHandle<VkCommandBuffer>(0x72a);
  auto emulation = UpscalingEmulation(
      "4", device, FakeHandle<VkPhysicalDevice>(0x3a));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
  region.imageExtent = {4, 4, 1};
  VkBufferCreateInfo buffer_info{};
  buffer_info.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
  buffer_info.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
  for (bool modern : {false, true}) {
    for (auto size : {VkDeviceSize{8}, VkDeviceSize{63}, VkDeviceSize{64}}) {
      SCOPED_TRACE(size);
      buffer_info.size = size;
      VkBuffer buffer = VK_NULL_HANDLE;
      ASSERT_EQ(emulation->CreateBuffer(device, &buffer_info, nullptr, &buffer),
                VK_SUCCESS);
      g_readback_mips.clear();
      if (modern) {
        VkBufferImageCopy2 region2{};
        region2.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
        region2.imageSubresource = region.imageSubresource;
        region2.imageExtent = region.imageExtent;
        VkCopyImageToBufferInfo2 info{};
        info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2;
        info.srcImage = image;
        info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        info.dstBuffer = buffer;
        info.regionCount = 1;
        info.pRegions = &region2;
        emulation->CmdCopyImageToBuffer2(device, command, &info);
      } else {
        emulation->CmdCopyImageToBuffer(device, command, image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
      }
      EXPECT_EQ(g_readback_mips.size(), size == 64 ? 1u : 0u);
      EXPECT_EQ(emulation->PrepareSubmit(&command, 1, false).status,
                size == 64 ? VK_SUCCESS : VK_ERROR_UNKNOWN);
      emulation->ReleaseCommandBuffer(command);
      emulation->DestroyBuffer(device, buffer, nullptr);
    }
  }
}

TEST(VulkanEtc2EmulationTest, RejectsInvalidGuestCopySubresourcesBeforeHost) {
  const VkDevice device = FakeHandle<VkDevice>(0x68);
  const auto command = FakeHandle<VkCommandBuffer>(0x768);
  const auto get = +[](VkDevice d, const char* name) -> PFN_vkVoidFunction {
    if (std::strcmp(name, "vkCmdCopyImage2") == 0)
      return reinterpret_cast<PFN_vkVoidFunction>(FakeCopyImage2ForBoundsTest);
    return FakeGetDeviceProcAddr(d, name);
  };
  for (const char* scale : {"1", "4"}) {
    ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", scale, 1), 0);
    VulkanEtc2Emulation emulation;
    ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
    emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x69),
                             true, CoherentMemory(), get);
    const auto src = CreateEtc2Image(emulation, device, 8, 2);
    const auto dst = CreateEtc2Image(emulation, device, 8, 2);
    const VkImageCopy valid{{VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1},
                            {0, 0, 0},
                            {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1},
                            {0, 0, 0}, {4, 4, 1}};
    for (bool modern : {false, true}) {
      for (unsigned bad = 0; bad < 5; ++bad) {
        SCOPED_TRACE(scale);
        SCOPED_TRACE(modern);
        SCOPED_TRACE(bad);
        auto region = valid;
        if (bad == 1) region.srcSubresource.mipLevel = 2;
        if (bad == 2) region.dstSubresource.mipLevel = 2;
        if (bad == 3) region.srcSubresource.baseArrayLayer = 1;
        if (bad == 4) region.dstSubresource.layerCount = 2;
        g_image_copies.clear();
        g_blits.clear();
        if (modern) {
          VkImageCopy2 r{};
          r.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
          r.srcSubresource = region.srcSubresource;
          r.dstSubresource = region.dstSubresource;
          r.extent = region.extent;
          VkCopyImageInfo2 info{};
          info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2;
          info.srcImage = src;
          info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
          info.dstImage = dst;
          info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
          info.regionCount = 1;
          info.pRegions = &r;
          emulation.CmdCopyImage2(device, command, &info);
        } else {
          emulation.CmdCopyImage(device, command, src,
              VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
              VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
        EXPECT_EQ(g_image_copies.size(), bad == 0 ? 1u : 0u);
        EXPECT_TRUE(g_blits.empty());
        EXPECT_EQ(emulation.PrepareSubmit(&command, 1, false).status,
                  bad == 0 ? VK_SUCCESS : VK_ERROR_UNKNOWN);
        emulation.ReleaseCommandBuffer(command);
      }
    }
  }
}

TEST(VulkanEtc2EmulationTest, ReadbackChecksSourceEvenWithoutTrackedBuffer) {
  const VkDevice device = FakeHandle<VkDevice>(0x6b);
  const auto command = FakeHandle<VkCommandBuffer>(0x76b);
  const auto buffer = FakeHandle<VkBuffer>(0x26b);
  auto emulation = UpscalingEmulation("4", device,
                                      FakeHandle<VkPhysicalDevice>(0x6c));
  const auto image = CreateEtc2Image(*emulation, device, 8, 2);
  for (bool modern : {false, true}) {
    for (unsigned bad = 0; bad < 5; ++bad) {
      SCOPED_TRACE(modern);
      SCOPED_TRACE(bad);
      VkBufferImageCopy region{};
      region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
      region.imageExtent = {4, 4, 1};
      if (bad == 1) region.imageSubresource.mipLevel = 2;
      if (bad == 2) region.imageSubresource.baseArrayLayer = 1;
      if (bad == 3) region.imageOffset.x = 1;
      if (bad == 4) region.imageExtent.height = 5;
      g_readback_mips.clear();
      if (modern) {
        VkBufferImageCopy2 r{};
        r.sType = VK_STRUCTURE_TYPE_BUFFER_IMAGE_COPY_2;
        r.imageSubresource = region.imageSubresource;
        r.imageOffset = region.imageOffset;
        r.imageExtent = region.imageExtent;
        VkCopyImageToBufferInfo2 info{};
        info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_TO_BUFFER_INFO_2;
        info.srcImage = image;
        info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        info.dstBuffer = buffer;
        info.regionCount = 1;
        info.pRegions = &r;
        emulation->CmdCopyImageToBuffer2(device, command, &info);
      } else {
        emulation->CmdCopyImageToBuffer(device, command, image,
            VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, buffer, 1, &region);
      }
      EXPECT_EQ(g_readback_mips.size(), bad == 0 ? 1u : 0u);
      EXPECT_EQ(emulation->PrepareSubmit(&command, 1, false).status,
                bad == 0 ? VK_SUCCESS : VK_ERROR_UNKNOWN);
      emulation->ReleaseCommandBuffer(command);
    }
  }
}

// Barriers find their device again after it is destroyed and registered anew.
TEST(VulkanEtc2EmulationTest, BarriersFollowADeviceRegisteredAgain) {
  const VkDevice device = FakeHandle<VkDevice>(0x2f);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x72f);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3f));
  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.image = FakeHandle<VkImage>(0x5f);
  const auto record = [&] {
    g_image_barriers.clear();
    emulation->CmdPipelineBarrier(
        device, command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
        &barrier);
    return g_image_barriers.size();
  };
  EXPECT_EQ(record(), 1u);
  emulation->DestroyDevice(device);
  EXPECT_EQ(record(), 0u);
  emulation->RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x3f), true,
                            CoherentMemory(), FakeGetDeviceProcAddr);
  EXPECT_EQ(record(), 1u);
  // A second emulation with the same device handle has its own registration.
  VulkanEtc2Emulation other;
  g_image_barriers.clear();
  other.CmdPipelineBarrier(device, command_buffer,
                           VK_PIPELINE_STAGE_TRANSFER_BIT,
                           VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr,
                           0, nullptr, 1, &barrier);
  EXPECT_TRUE(g_image_barriers.empty());
  EXPECT_EQ(record(), 1u);
}

// Another command buffer owns a pending texture upload. Most submits still
// have no work for the emulation, even though HasCommands() is true.
TEST(VulkanEtc2EmulationTest, UnrelatedSubmitsLeaveTrackedUploadsIntact) {
  const VkDevice device = FakeHandle<VkDevice>(0x29);
  const VkBuffer source = FakeHandle<VkBuffer>(0x229);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x729);
  for (std::size_t index = 0; index < 32; ++index) {
    g_source[index] = static_cast<std::uint8_t>(index * 37 + 11);
  }
  const char* upscale = "1";
  auto emulation =
      UpscalingEmulation(upscale, device, FakeHandle<VkPhysicalDevice>(0x39));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
  MapSource(*emulation, device, source);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {8, 8, 1};
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &region);
  ASSERT_TRUE(emulation->HasCommands());
  std::array<VkCommandBuffer, 32> unrelated{};
  for (std::size_t i = 0; i < unrelated.size(); ++i) {
    unrelated[i] = FakeHandle<VkCommandBuffer>(0x900 + i);
  }
  const auto wait =
      emulation->PrepareSubmit(unrelated.data(), unrelated.size());
  EXPECT_EQ(wait.semaphore, VK_NULL_HANDLE);
  EXPECT_TRUE(wait.decode_commands.empty());
  EXPECT_TRUE(emulation->HasCommands());
  std::array<std::uint8_t, 8> block{0x81, 0x81, 0x81, 0x02, 0, 0, 0, 0};
  std::memcpy(g_source.data(), block.data(), block.size());
  unrelated[unrelated.size() / 2] = command_buffer;
  emulation->PrepareSubmit(unrelated.data(), unrelated.size());
  EXPECT_EQ(g_staging[0], 134);
  emulation->ReleaseCommandBuffer(command_buffer);
  EXPECT_FALSE(emulation->HasCommands());
}

TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkUnrelatedSubmits) {
  const VkDevice device = FakeHandle<VkDevice>(0x29);
  const VkBuffer source = FakeHandle<VkBuffer>(0x229);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x729);
  for (std::size_t index = 0; index < 32; ++index) {
    g_source[index] = static_cast<std::uint8_t>(index * 37 + 11);
  }
  const char* upscale = "1";
  auto emulation =
      UpscalingEmulation(upscale, device, FakeHandle<VkPhysicalDevice>(0x39));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
  MapSource(*emulation, device, source);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {8, 8, 1};
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &region);
  ASSERT_TRUE(emulation->HasCommands());
  std::array<VkCommandBuffer, 32> unrelated{};
  for (std::size_t i = 0; i < unrelated.size(); ++i) {
    unrelated[i] = FakeHandle<VkCommandBuffer>(0x900 + i);
  }
  constexpr int kCalls = 300000;
  for (const unsigned count : {1u, 8u, 32u}) {
    const auto start = std::chrono::steady_clock::now();
    for (int i = 0; i < kCalls; ++i) {
      const auto wait = emulation->PrepareSubmit(unrelated.data(), count);
      if (wait.semaphore || !wait.decode_commands.empty()) FAIL();
    }
    const double ns = std::chrono::duration<double, std::nano>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    std::printf("unrelated %u buffers %.2f ns/submit\n", count, ns / kCalls);
  }
  emulation->PrepareSubmit(&command_buffer, 1);
  emulation->ReleaseCommandBuffer(command_buffer);
  EXPECT_FALSE(emulation->HasCommands());
}

// Run with --gtest_also_run_disabled_tests. CPU cost of level-0 uploads into
// a 4x upscaled 8x8 image, which also fill its two top levels.
TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkUpscaledUploads) {
  const VkDevice device = FakeHandle<VkDevice>(0x29);
  const VkBuffer source = FakeHandle<VkBuffer>(0x229);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x729);
  for (std::size_t index = 0; index < 32; ++index) {
    g_source[index] = static_cast<std::uint8_t>(index * 37 + 11);
  }
  for (const char* upscale : {"1", "4"}) {
    auto emulation =
        UpscalingEmulation(upscale, device, FakeHandle<VkPhysicalDevice>(0x39));
    const VkImage image = CreateEtc2Image(*emulation, device, 8, 1);
    MapSource(*emulation, device, source);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {8, 8, 1};
    constexpr int kUploads = 20'000;
    const auto start = std::chrono::steady_clock::now();
    for (int upload = 0; upload < kUploads; ++upload) {
      g_uploaded_regions.clear();
      emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                      &region);
      emulation->PrepareSubmit(&command_buffer, 1);
      emulation->ReleaseCommandBuffer(command_buffer);
    }
    const double us = std::chrono::duration<double, std::micro>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    std::printf("8x8 upload at %sx: %.2f us each\n", upscale, us / kUploads);
  }
}

// Run with --gtest_also_run_disabled_tests. Two threads write one combined
// image sampler per call while a clamped sampler and a view with top levels
// exist, so every write is looked up.
TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkDescriptorWrites) {
  const VkDevice device = FakeHandle<VkDevice>(0x27);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x37));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  VkImageViewCreateInfo view_info{};
  view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view_info.image = image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateImageView(device, &view_info, nullptr, &view),
            VK_SUCCESS);
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.maxLod = VK_LOD_CLAMP_NONE;
  VkSampler plain = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateSampler(device, &sampler_info, nullptr, &plain),
            VK_SUCCESS);
  sampler_info.minLod = 1;
  VkSampler clamped = VK_NULL_HANDLE;
  ASSERT_EQ(
      emulation->CreateSampler(device, &sampler_info, nullptr, &clamped),
      VK_SUCCESS);
  constexpr int kCalls = 1'000'000;
  for (const VkSampler sampler : {plain, clamped}) {
    const VkDescriptorImageInfo info{sampler, view,
                                     VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
    VkWriteDescriptorSet write{};
    write.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    write.descriptorCount = 1;
    write.pImageInfo = &info;
    g_quiet_barriers.store(true);
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    for (int thread = 0; thread < 2; ++thread) {
      threads.emplace_back([&] {
        for (int call = 0; call < kCalls; ++call) {
          emulation->UpdateDescriptorSets(device, 1, &write, 0, nullptr);
        }
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    const double ns = std::chrono::duration<double, std::nano>(
                          std::chrono::steady_clock::now() - start)
                          .count();
    g_quiet_barriers.store(false);
    std::printf("descriptor write, %s sampler: %.1f ns/call (2 threads)\n",
                sampler == plain ? "plain" : "clamped",
                ns / (kCalls * threads.size()));
  }
}

// Run with --gtest_also_run_disabled_tests. Two threads record barriers on
// one device while an upscaled image exists, as Roblox's render threads do.
TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkMultiDescriptorWrites) {
  const VkDevice device = FakeHandle<VkDevice>(0x77);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x87));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  VkImageViewCreateInfo view_info{};
  view_info.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  view_info.image = image;
  view_info.viewType = VK_IMAGE_VIEW_TYPE_2D;
  view_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  view_info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  VkImageView view = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateImageView(device, &view_info, nullptr, &view),
            VK_SUCCESS);
  VkSamplerCreateInfo sampler_info{};
  sampler_info.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  sampler_info.minLod = 1;
  sampler_info.maxLod = 8;
  VkSampler sampler = VK_NULL_HANDLE;
  ASSERT_EQ(emulation->CreateSampler(device, &sampler_info, nullptr, &sampler),
            VK_SUCCESS);
  std::array<VkDescriptorImageInfo, 16> images;
  images.fill({sampler, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL});
  std::array<VkWriteDescriptorSet, 4> writes{};
  for (std::size_t i = 0; i < writes.size(); ++i) {
    writes[i].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[i].descriptorCount = 4;
    writes[i].pImageInfo = images.data() + 4 * i;
  }
  // Materialize the shifted sampler before timing.
  g_written_samplers.clear();
  emulation->UpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
  ASSERT_EQ(g_written_samplers.size(), images.size());
  ASSERT_NE(g_written_samplers.front(), sampler);
  g_quiet_barriers.store(true);
  constexpr int kCalls = 200000;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kCalls; ++i)
    emulation->UpdateDescriptorSets(device, writes.size(), writes.data(), 0, nullptr);
  const double ns = std::chrono::duration<double, std::nano>(
      std::chrono::steady_clock::now() - start).count();
  g_quiet_barriers.store(false);
  std::printf("multi descriptor (4x4): %.1f ns/call\n", ns / kCalls);
}

TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkBarriers) {
  const VkDevice device = FakeHandle<VkDevice>(0x2b);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3b));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  constexpr int kCalls = 2'000'000;
  for (const bool with_top : {false, true}) {
    VkImageMemoryBarrier barrier{};
    barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    barrier.image = with_top ? image : FakeHandle<VkImage>(0x5b);
    barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    g_quiet_barriers.store(true);
    const auto start = std::chrono::steady_clock::now();
    std::vector<std::thread> threads;
    for (int thread = 0; thread < 2; ++thread) {
      threads.emplace_back([&, thread] {
        const VkCommandBuffer command_buffer =
            FakeHandle<VkCommandBuffer>(0x900 + thread);
        for (int call = 0; call < kCalls; ++call) {
          emulation->CmdPipelineBarrier(
              device, command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
              VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0,
              nullptr, 1, &barrier);
        }
      });
    }
    for (std::thread& thread : threads) {
      thread.join();
    }
    const double ns =
        std::chrono::duration<double, std::nano>(
            std::chrono::steady_clock::now() - start)
            .count();
    g_quiet_barriers.store(false);
    std::printf("barrier on %s image: %.1f ns/call (2 threads)\n",
                with_top ? "an upscaled" : "another", ns / kCalls);
  }
}

// A destroyed device takes its images' top levels with it, so a later image
// that reuses a handle is not remapped.
TEST(VulkanEtc2EmulationTest, ForgetsTopLevelsWithTheirDevice) {
  const VkDevice device = FakeHandle<VkDevice>(0x2e);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x72e);
  auto emulation =
      UpscalingEmulation("4", device, FakeHandle<VkPhysicalDevice>(0x3e));
  const VkImage image = CreateEtc2Image(*emulation, device, 8, 4);
  emulation->DestroyDevice(device);
  emulation->RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x3e), true,
                            CoherentMemory(), FakeGetDeviceProcAddr);

  VkImageMemoryBarrier barrier{};
  barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  barrier.image = image;
  barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 4, 0, 1};
  g_image_barriers.clear();
  emulation->CmdPipelineBarrier(
      device, command_buffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
      VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1,
      &barrier);
  EXPECT_EQ(g_image_barrier_array, &barrier);
  ASSERT_EQ(g_image_barriers.size(), 1u);
  EXPECT_EQ(g_image_barriers[0].subresourceRange.levelCount, 4u);
}

TEST(VulkanEtc2EmulationTest, ReusesStagingBuffersAcrossCommandBuffers) {
  const VkDevice device = FakeHandle<VkDevice>(0x17);
  const VkBuffer source = FakeHandle<VkBuffer>(0x207);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  g_source.fill(0);

  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x27), true,
                           memory, FakeGetDeviceProcAddr);

  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.extent = {4, 4, 1};
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);
  ASSERT_EQ(emulation.BindBufferMemory(device, source, source_memory, 0),
            VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(device, source_memory, 0, g_source.size(), 0,
                                &mapped),
            VK_SUCCESS);

  g_create_buffer_calls = 0;
  g_allocate_memory_calls = 0;
  g_destroy_buffer_calls = 0;
  g_free_memory_calls = 0;
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {4, 4, 1};
  for (std::uintptr_t frame = 0; frame < 8; ++frame) {
    const VkCommandBuffer command_buffer =
        FakeHandle<VkCommandBuffer>(0x780 + frame);
    emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &region);
    emulation.PrepareSubmit(&command_buffer, 1);
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_create_buffer_calls, 1u);
  EXPECT_EQ(g_allocate_memory_calls, 1u);
  EXPECT_EQ(g_destroy_buffer_calls, 0u);

  emulation.DestroyDevice(device);
  EXPECT_EQ(g_destroy_buffer_calls, 1u);
  EXPECT_EQ(g_free_memory_calls, 1u);
}

// Registers `device` and creates an EAC R11 image of `extent` whose uploads
// read from `source`. EAC is never upscaled, so staging bytes are the
// decoded size: two bytes per texel.
VkImage SetUpStagingTest(VulkanEtc2Emulation& emulation, VkDevice device,
                         VkBuffer source, VkExtent3D extent) {
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x28), true,
                           memory, FakeGetDeviceProcAddr);
  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.extent = extent;
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  VkImage image = VK_NULL_HANDLE;
  EXPECT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);
  EXPECT_EQ(emulation.BindBufferMemory(
                device, source, FakeHandle<VkDeviceMemory>(kSourceMemory), 0),
            VK_SUCCESS);
  g_create_buffer_calls = 0;
  g_destroy_buffer_calls = 0;
  g_staged_copies.clear();
  return image;
}

void RecordUpload(VulkanEtc2Emulation& emulation, VkDevice device,
                  VkCommandBuffer command_buffer, VkBuffer source,
                  VkImage image, VkExtent3D extent) {
  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = extent;
  emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                 &region);
}

// One buffer and allocation per upload costs the render thread a driver call
// on each side of the upload's life, so uploads share large blocks.
TEST(VulkanEtc2EmulationTest, SubAllocatesUploadsFromOneStagingBlock) {
  const VkDevice device = FakeHandle<VkDevice>(0x18);
  const VkBuffer source = FakeHandle<VkBuffer>(0x208);
  VulkanEtc2Emulation emulation;
  const VkImage image = SetUpStagingTest(emulation, device, source, {4, 4, 1});

  std::vector<VkCommandBuffer> command_buffers;
  for (std::uintptr_t index = 0; index < 8; ++index) {
    command_buffers.push_back(FakeHandle<VkCommandBuffer>(0x790 + index));
    RecordUpload(emulation, device, command_buffers.back(), source, image,
                 {4, 4, 1});
  }
  EXPECT_EQ(g_create_buffer_calls, 1u);
  ASSERT_EQ(g_staged_copies.size(), 8u);
  for (std::size_t index = 0; index < g_staged_copies.size(); ++index) {
    EXPECT_EQ(g_staged_copies[index].buffer, g_staged_copies[0].buffer);
    EXPECT_EQ(g_staged_copies[index].offset % 4, 0u) << index;
    if (index > 0) {
      // Each upload takes 4 x 4 texels of 2 bytes, clear of the one before.
      EXPECT_GE(g_staged_copies[index].offset,
                g_staged_copies[index - 1].offset + 4 * 4 * 2)
          << index;
    }
  }
  for (VkCommandBuffer command_buffer : command_buffers) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_destroy_buffer_calls, 0u);
  emulation.DestroyDevice(device);
  EXPECT_EQ(g_destroy_buffer_calls, 1u);
}

TEST(VulkanEtc2EmulationTest, StartsANewStagingBlockWhenTheCurrentIsFull) {
  const VkDevice device = FakeHandle<VkDevice>(0x19);
  const VkBuffer source = FakeHandle<VkBuffer>(0x209);
  VulkanEtc2Emulation emulation(1024, kEtc2StagingIdleNs, false);
  // 16 x 16 texels of 2 bytes: two uploads fill a block.
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x7a0);
  for (int upload = 0; upload < 3; ++upload) {
    RecordUpload(emulation, device, command_buffer, source, image,
                 {16, 16, 1});
  }
  EXPECT_EQ(g_create_buffer_calls, 2u);
  ASSERT_EQ(g_staged_copies.size(), 3u);
  EXPECT_EQ(g_staged_copies[1].buffer, g_staged_copies[0].buffer);
  EXPECT_NE(g_staged_copies[2].buffer, g_staged_copies[0].buffer);
  EXPECT_EQ(g_staged_copies[2].offset, 0u);
  emulation.ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, GivesAnUploadLargerThanABlockItsOwnBlock) {
  const VkDevice device = FakeHandle<VkDevice>(0x1a);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20a);
  VulkanEtc2Emulation emulation(1024, kEtc2StagingIdleNs, false);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {32, 32, 1});
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x7a1);
  RecordUpload(emulation, device, command_buffer, source, image, {32, 32, 1});
  EXPECT_EQ(g_create_buffer_calls, 1u);
  EXPECT_GE(g_created_buffer_size, 32u * 32u * 2u);
  emulation.ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, RefillsAStagingBlockOnceItsCopiesAreReleased) {
  const VkDevice device = FakeHandle<VkDevice>(0x1b);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20b);
  VulkanEtc2Emulation emulation(1024, kEtc2StagingIdleNs, false);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  const VkCommandBuffer first = FakeHandle<VkCommandBuffer>(0x7a2);
  const VkCommandBuffer second = FakeHandle<VkCommandBuffer>(0x7a3);
  RecordUpload(emulation, device, first, source, image, {16, 16, 1});
  RecordUpload(emulation, device, first, source, image, {16, 16, 1});
  emulation.ReleaseCommandBuffer(first);
  RecordUpload(emulation, device, second, source, image, {16, 16, 1});
  EXPECT_EQ(g_create_buffer_calls, 1u);
  ASSERT_EQ(g_staged_copies.size(), 3u);
  EXPECT_EQ(g_staged_copies[2].buffer, g_staged_copies[0].buffer);
  EXPECT_EQ(g_staged_copies[2].offset, 0u);
  emulation.ReleaseCommandBuffer(second);
}

// Keep one half of a block live across many uploads. The old bump-only
// allocator needs a second block; a range recycler needs only one.
TEST(VulkanEtc2EmulationTest, DISABLED_BenchmarkStagingFragmentation) {
  const VkDevice device = FakeHandle<VkDevice>(0x75);
  const VkBuffer source = FakeHandle<VkBuffer>(0x275);
  VulkanEtc2Emulation emulation(1024, 0, false);
  const VkImage image = SetUpStagingTest(emulation, device, source, {16, 16, 1});
  const auto pinned = FakeHandle<VkCommandBuffer>(0x775);
  const auto transient = FakeHandle<VkCommandBuffer>(0x776);
  RecordUpload(emulation, device, pinned, source, image, {16, 16, 1});
  constexpr int kCalls = 10000;
  const auto start = std::chrono::steady_clock::now();
  for (int i = 0; i < kCalls; ++i) {
    RecordUpload(emulation, device, transient, source, image, {16, 16, 1});
    emulation.ReleaseCommandBuffer(transient);
  }
  const double ns = std::chrono::duration<double, std::nano>(
      std::chrono::steady_clock::now() - start).count();
  std::printf("staging pinned-half: %.1f ns/upload, %u buffers\n",
              ns / kCalls, g_create_buffer_calls);
  emulation.ReleaseCommandBuffer(pinned);
}

TEST(VulkanEtc2EmulationTest, ReusesInteriorHolesWithoutTouchingLiveRanges) {
  const auto device = FakeHandle<VkDevice>(0x78);
  const auto source = FakeHandle<VkBuffer>(0x278);
  for (bool background : {false, true}) {
    SCOPED_TRACE(background);
    VulkanEtc2Emulation emulation(2048, kEtc2StagingIdleNs, background);
    const auto image = SetUpStagingTest(emulation, device, source, {16, 16, 1});
    std::array<VkCommandBuffer, 4> buffers;
    for (std::size_t i = 0; i < buffers.size(); ++i) {
      buffers[i] = FakeHandle<VkCommandBuffer>(0x780 + i);
      RecordUpload(emulation, device, buffers[i], source, image, {16, 16, 1});
    }
    emulation.FinishStagingWork();
    // A full block requests one spare only in background mode. Wait for it
    // before reading the fake driver's allocation counters.
    ASSERT_EQ(g_create_buffer_calls, background ? 2u : 1u);
    ASSERT_EQ(g_staged_copies.size(), 4u);
    for (std::size_t i = 0; i < buffers.size(); ++i) {
      EXPECT_EQ(g_staged_copies[i].buffer, g_staged_copies[0].buffer);
      EXPECT_EQ(g_staged_copies[i].offset, i * 512u);
    }
    emulation.ReleaseCommandBuffer(buffers[1]);
    emulation.ReleaseCommandBuffer(buffers[2]);
    // Two adjacent 512-byte holes should coalesce. A 16x32 EAC upload uses
    // 1024 bytes; create a separate image without replacing the device.
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.extent = {16, 32, 1};
    info.mipLevels = 1;
    info.arrayLayers = 1;
    VkImage large = VK_NULL_HANDLE;
    ASSERT_EQ(emulation.CreateImage(device, &info, nullptr, &large), VK_SUCCESS);
    const auto merged = FakeHandle<VkCommandBuffer>(0x789);
    RecordUpload(emulation, device, merged, source, large, {16, 32, 1});
    ASSERT_EQ(g_staged_copies.size(), 5u);
    emulation.FinishStagingWork();
    EXPECT_EQ(g_create_buffer_calls, background ? 2u : 1u);
    EXPECT_EQ(g_staged_copies[4].buffer, g_staged_copies[0].buffer);
    EXPECT_EQ(g_staged_copies[4].offset, 512u);
    EXPECT_EQ(g_staged_copies[3].offset, 1536u);
    emulation.ReleaseCommandBuffer(merged);
    emulation.ReleaseCommandBuffer(buffers[0]);
    emulation.ReleaseCommandBuffer(buffers[3]);
  }
}

TEST(VulkanEtc2EmulationTest, RecyclingTailCoalescesInteriorHoles) {
  const auto device = FakeHandle<VkDevice>(0x79);
  const auto source = FakeHandle<VkBuffer>(0x279);
  VulkanEtc2Emulation emulation(2048, 0, false);
  const auto image = SetUpStagingTest(emulation, device, source, {16, 16, 1});
  const auto a = FakeHandle<VkCommandBuffer>(0x780);
  const auto b = FakeHandle<VkCommandBuffer>(0x781);
  const auto c = FakeHandle<VkCommandBuffer>(0x782);
  RecordUpload(emulation, device, a, source, image, {16, 16, 1});
  RecordUpload(emulation, device, b, source, image, {16, 16, 1});
  RecordUpload(emulation, device, c, source, image, {16, 16, 1});
  emulation.ReleaseCommandBuffer(b);
  emulation.ReleaseCommandBuffer(c);
  RecordUpload(emulation, device, b, source, image, {16, 16, 1});
  ASSERT_EQ(g_staged_copies.size(), 4u);
  EXPECT_EQ(g_staged_copies[3].offset, 512u);
  EXPECT_EQ(g_create_buffer_calls, 1u);
  emulation.ReleaseCommandBuffer(a);
  emulation.ReleaseCommandBuffer(b);
}

TEST(VulkanEtc2EmulationTest, KeepsFourIdleStagingBlocksAndDestroysTheRest) {
  const VkDevice device = FakeHandle<VkDevice>(0x1c);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20c);
  VulkanEtc2Emulation emulation(1024, 0, false);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  // Six command buffers each fill a block of their own.
  std::vector<VkCommandBuffer> command_buffers;
  for (std::uintptr_t index = 0; index < 6; ++index) {
    command_buffers.push_back(FakeHandle<VkCommandBuffer>(0x7b0 + index));
    RecordUpload(emulation, device, command_buffers.back(), source, image,
                 {16, 16, 1});
    RecordUpload(emulation, device, command_buffers.back(), source, image,
                 {16, 16, 1});
  }
  ASSERT_EQ(g_create_buffer_calls, 6u);
  for (VkCommandBuffer command_buffer : command_buffers) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_destroy_buffer_calls, 2u);

  const VkCommandBuffer again = FakeHandle<VkCommandBuffer>(0x7c0);
  RecordUpload(emulation, device, again, source, image, {16, 16, 1});
  EXPECT_EQ(g_create_buffer_calls, 6u);
  emulation.ReleaseCommandBuffer(again);
}

std::vector<VkCommandBuffer> RecordStagingBurst(VulkanEtc2Emulation& emulation,
                                                VkDevice device,
                                                VkBuffer source, VkImage image,
                                                std::uintptr_t first_handle) {
  std::vector<VkCommandBuffer> command_buffers;
  for (std::uintptr_t index = 0; index < 6; ++index) {
    command_buffers.push_back(
        FakeHandle<VkCommandBuffer>(first_handle + index));
    for (int upload = 0; upload < 2; ++upload) {
      RecordUpload(emulation, device, command_buffers.back(), source, image,
                   {16, 16, 1});
    }
  }
  return command_buffers;
}

// Texture loading comes in bursts. Freeing a burst's extra blocks as soon as
// it ends made the next burst allocate them again on the render thread.
TEST(VulkanEtc2EmulationTest, KeepsABurstsStagingBlocksForTheNextBurst) {
  const VkDevice device = FakeHandle<VkDevice>(0x1d);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20d);
  VulkanEtc2Emulation emulation(1024, 3'600'000'000'000, false);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  for (VkCommandBuffer command_buffer :
       RecordStagingBurst(emulation, device, source, image, 0x7d0)) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_destroy_buffer_calls, 0u);
  for (VkCommandBuffer command_buffer :
       RecordStagingBurst(emulation, device, source, image, 0x7e0)) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_create_buffer_calls, 6u);
  EXPECT_EQ(g_destroy_buffer_calls, 0u);
}

// With no releases left, submits free the extra idle blocks, one per submit.
TEST(VulkanEtc2EmulationTest, SubmitsFreeStagingBlocksLeftIdle) {
  const VkDevice device = FakeHandle<VkDevice>(0x1e);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20e);
  VulkanEtc2Emulation emulation(1024, 50'000'000, false);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  for (VkCommandBuffer command_buffer :
       RecordStagingBurst(emulation, device, source, image, 0x7f0)) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  EXPECT_EQ(g_destroy_buffer_calls, 0u);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  const VkCommandBuffer frame = FakeHandle<VkCommandBuffer>(0x800);
  emulation.PrepareSubmit(&frame, 1);
  EXPECT_EQ(g_destroy_buffer_calls, 1u);
  emulation.PrepareSubmit(&frame, 1);
  emulation.PrepareSubmit(&frame, 1);
  EXPECT_EQ(g_destroy_buffer_calls, 2u);
}

// A host-visible block costs the driver 2-4 ms, so once less than half a
// block is left the next one is made off the recording thread, and the upload
// that needs it finds it ready.
TEST(VulkanEtc2EmulationTest, MakesTheNextStagingBlockAheadOfTheUploads) {
  const VkDevice device = FakeHandle<VkDevice>(0x1f);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20f);
  VulkanEtc2Emulation emulation(1024);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x810);
  RecordUpload(emulation, device, command_buffer, source, image, {16, 16, 1});
  RecordUpload(emulation, device, command_buffer, source, image, {16, 16, 1});
  emulation.FinishStagingWork();
  ASSERT_EQ(g_create_buffer_calls, 2u);
  EXPECT_NE(g_create_buffer_thread, std::this_thread::get_id());

  RecordUpload(emulation, device, command_buffer, source, image, {16, 16, 1});
  EXPECT_EQ(g_create_buffer_calls, 2u);
  ASSERT_EQ(g_staged_copies.size(), 3u);
  EXPECT_NE(g_staged_copies[2].buffer, g_staged_copies[0].buffer);
  EXPECT_EQ(g_staged_copies[2].offset, 0u);
  emulation.ReleaseCommandBuffer(command_buffer);
  emulation.DestroyDevice(device);
  EXPECT_EQ(g_destroy_buffer_calls, 2u);
}

// Freeing a host-visible block costs the driver about a millisecond.
TEST(VulkanEtc2EmulationTest, FreesIdleStagingBlocksOffTheSubmittingThread) {
  const VkDevice device = FakeHandle<VkDevice>(0x20);
  const VkBuffer source = FakeHandle<VkBuffer>(0x210);
  VulkanEtc2Emulation emulation(1024, 50'000'000);
  const VkImage image =
      SetUpStagingTest(emulation, device, source, {16, 16, 1});
  std::vector<VkCommandBuffer> command_buffers;
  for (std::uintptr_t index = 0; index < 6; ++index) {
    command_buffers.push_back(FakeHandle<VkCommandBuffer>(0x820 + index));
    for (int upload = 0; upload < 2; ++upload) {
      RecordUpload(emulation, device, command_buffers.back(), source, image,
                   {16, 16, 1});
      emulation.FinishStagingWork();
    }
  }
  ASSERT_EQ(g_create_buffer_calls, 7u);
  for (VkCommandBuffer command_buffer : command_buffers) {
    emulation.ReleaseCommandBuffer(command_buffer);
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  const VkCommandBuffer frame = FakeHandle<VkCommandBuffer>(0x830);
  emulation.PrepareSubmit(&frame, 1);
  emulation.FinishStagingWork();
  EXPECT_EQ(g_destroy_buffer_calls, 1u);
  EXPECT_NE(g_destroy_buffer_thread, std::this_thread::get_id());
  emulation.DestroyDevice(device);
  EXPECT_EQ(g_destroy_buffer_calls, 7u);
}

TEST(VulkanEtc2EmulationTest, RandomRetirementsNeverOverlapLiveRanges) {
  const auto device = FakeHandle<VkDevice>(0x7f);
  const auto source = FakeHandle<VkBuffer>(0x27f);
  VulkanEtc2Emulation emulation(2048, 0, false);
  const auto image = SetUpStagingTest(emulation, device, source, {16, 16, 1});
  struct Live {
    VkCommandBuffer command;
    StagedCopy range;
  };
  std::vector<Live> live;
  std::mt19937 rng(671);
  for (unsigned i = 0; i < 1000; ++i) {
    if (!live.empty() && (live.size() == 16 || rng() % 2 == 0)) {
      const auto pos = rng() % live.size();
      emulation.ReleaseCommandBuffer(live[pos].command);
      live.erase(live.begin() + pos);
      continue;
    }
    const auto command = FakeHandle<VkCommandBuffer>(0x1000 + i);
    RecordUpload(emulation, device, command, source, image, {16, 16, 1});
    ASSERT_FALSE(g_staged_copies.empty());
    const auto range = g_staged_copies.back();
    for (const auto& current : live) {
      if (current.range.buffer == range.buffer) {
        EXPECT_TRUE(range.offset + 512 <= current.range.offset ||
                    current.range.offset + 512 <= range.offset);
      }
    }
    live.push_back({command, range});
  }
  for (const auto& entry : live) emulation.ReleaseCommandBuffer(entry.command);
}

TEST(VulkanEtc2EmulationTest, LowVramKeepsOnlyTwoIdleStagingBlocks) {
  const auto device = FakeHandle<VkDevice>(0x7e);
  const auto source = FakeHandle<VkBuffer>(0x27e);
  VulkanEtc2Emulation emulation(1024, 0, false);
  ASSERT_EQ(setenv("MOCKTAIL_ETC2_VIDEO_MEMORY_MB", "1024", 1), 0);
  const auto image = SetUpStagingTest(emulation, device, source, {16, 16, 1});
  EXPECT_EQ(unsetenv("MOCKTAIL_ETC2_VIDEO_MEMORY_MB"), 0);
  std::array<VkCommandBuffer, 5> buffers;
  for (std::size_t i = 0; i < buffers.size(); ++i) {
    buffers[i] = FakeHandle<VkCommandBuffer>(0x7d0 + i);
    RecordUpload(emulation, device, buffers[i], source, image, {16, 16, 1});
    RecordUpload(emulation, device, buffers[i], source, image, {16, 16, 1});
  }
  ASSERT_EQ(g_create_buffer_calls, 5u);
  for (auto buffer : buffers) emulation.ReleaseCommandBuffer(buffer);
  EXPECT_EQ(g_destroy_buffer_calls, 3u);
}

// Copies out of a scaled image cover its host bounds and shrink back onto
// an unscaled destination, which a plain copy cannot do.
// The texture's own levels sit below the top ones at their own size, so a
// copy between them needs no blit; it only stops at the mip's edge.
TEST(VulkanEtc2EmulationTest, CopiesTheOwnLevelsOfAnUpscaledImageAsTheyAre) {
  const VkDevice device = FakeHandle<VkDevice>(0x16);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x706);
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x26));
  const VkImage small = CreateEtc2Image(*emulation, device, 4, 3);
  const VkImage large = CreateEtc2Image(*emulation, device, 128, 8);

  // Mip 1 of the small image (2x2, block-rounded to 4x4) lands in mip 6 of
  // the large one.
  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 1, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 6, 0, 1};
  region.extent = {4, 4, 1};
  g_copy_image_calls = 0;
  g_blit_calls = 0;
  g_image_copies.clear();
  emulation->CmdCopyImage(device, command_buffer, small,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, large,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  EXPECT_EQ(g_blit_calls, 0u);
  ASSERT_EQ(g_image_copies.size(), 1u);
  EXPECT_EQ(g_image_copies[0].srcSubresource.mipLevel, 2u);
  EXPECT_EQ(g_image_copies[0].dstSubresource.mipLevel, 6u);
  EXPECT_EQ(g_image_copies[0].extent.width, 2u);
  EXPECT_EQ(g_image_copies[0].extent.height, 2u);

  g_image_copies.clear();
  emulation->CmdCopyImage(device, command_buffer, large,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, large,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ASSERT_EQ(g_image_copies.size(), 1u);
  EXPECT_EQ(g_image_copies[0].extent.width, 4u);
  EXPECT_EQ(g_copy_image_calls, 2u);
}

// Level 0 between images of one factor brings its top levels along.
TEST(VulkanEtc2EmulationTest, CopiesTheTopLevelsWithLevelZero) {
  const VkDevice device = FakeHandle<VkDevice>(0x17);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x707);
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x27));
  const VkImage source = CreateEtc2Image(*emulation, device, 8, 1);
  const VkImage destination = CreateEtc2Image(*emulation, device, 8, 1);

  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.dstSubresource = region.srcSubresource;
  region.extent = {8, 8, 1};
  g_blit_calls = 0;
  g_image_copies.clear();
  emulation->CmdCopyImage(device, command_buffer, source,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, destination,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  EXPECT_EQ(g_blit_calls, 0u);
  ASSERT_EQ(g_image_copies.size(), 2u);
  const auto level = [](std::uint32_t mip) -> const VkImageCopy* {
    for (const VkImageCopy& copy : g_image_copies) {
      if (copy.dstSubresource.mipLevel == mip) {
        return &copy;
      }
    }
    return nullptr;
  };
  ASSERT_NE(level(0), nullptr);
  ASSERT_NE(level(1), nullptr);
  EXPECT_EQ(level(0)->srcSubresource.mipLevel, 0u);
  EXPECT_EQ(level(0)->extent.width, 16u);
  EXPECT_EQ(level(0)->extent.height, 16u);
  EXPECT_EQ(level(1)->srcSubresource.mipLevel, 1u);
  EXPECT_EQ(level(1)->extent.width, 8u);
}

// Level 0 copied from an image without top levels has none to bring, so the
// destination's are scaled up from the copied texels.
TEST(VulkanEtc2EmulationTest, RebuildsTheTopLevelsOfACopiedLevelZero) {
  const VkDevice device = FakeHandle<VkDevice>(0x19);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x709);
  auto emulation =
      UpscalingEmulation("2", device, FakeHandle<VkPhysicalDevice>(0x29));
  const VkImage large = CreateEtc2Image(*emulation, device, 128, 8);
  const VkImage small = CreateEtc2Image(*emulation, device, 8, 1);

  VkImageCopy region{};
  region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 4, 0, 1};
  region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.extent = {8, 8, 1};
  g_blits.clear();
  g_image_copies.clear();
  emulation->CmdCopyImage(device, command_buffer, large,
                          VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, small,
                          VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  ASSERT_EQ(g_image_copies.size(), 1u);
  EXPECT_EQ(g_image_copies[0].srcSubresource.mipLevel, 4u);
  EXPECT_EQ(g_image_copies[0].dstSubresource.mipLevel, 1u);
  EXPECT_EQ(g_image_copies[0].extent.width, 8u);
  ASSERT_EQ(g_blits.size(), 1u);
  EXPECT_EQ(g_blits[0].srcSubresource.mipLevel, 4u);
  EXPECT_EQ(g_blits[0].srcOffsets[1].x, 8);
  EXPECT_EQ(g_blits[0].srcOffsets[1].y, 8);
  EXPECT_EQ(g_blits[0].dstSubresource.mipLevel, 0u);
  EXPECT_EQ(g_blits[0].dstOffsets[1].x, 16);
  EXPECT_EQ(g_blits[0].dstOffsets[1].y, 16);
  EXPECT_EQ(g_blit_filter, VK_FILTER_LINEAR);
}

// bufferRowLength counts texels of source pitch, not of the copied region, so
// a padded row holds blocks the region does not cover.
TEST(VulkanEtc2EmulationTest, ReadsCompressedRowsAtTheRequestedStride) {
  const VkDevice device = FakeHandle<VkDevice>(0x18);
  const VkBuffer source = FakeHandle<VkBuffer>(0x208);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x708);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "1", 1), 0);

  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  VulkanEtc2Emulation emulation;
  ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x28), true,
                           memory, FakeGetDeviceProcAddr);

  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.imageType = VK_IMAGE_TYPE_2D;
  image_info.extent = {8, 8, 1};
  image_info.mipLevels = 1;
  image_info.arrayLayers = 1;
  VkImage image = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);
  ASSERT_EQ(g_created_extent.width, 8u);
  ASSERT_EQ(emulation.BindBufferMemory(device, source, source_memory, 0),
            VK_SUCCESS);
  void* mapped = nullptr;
  ASSERT_EQ(emulation.MapMemory(device, source_memory, 0, g_source.size(), 0,
                                &mapped),
            VK_SUCCESS);

  // Differential block: every texel decodes to 134.
  const std::array<std::uint8_t, 8> covered = {0x81, 0x81, 0x81, 0x02,
                                               0,    0,    0,    0};
  // Individual block: every texel decodes to 138.
  const std::array<std::uint8_t, 8> padding = {0x88, 0x88, 0x88, 0x00,
                                               0,    0,    0,    0};
  // 16 texels of pitch is 4 blocks per row; the 8x8 region covers the first 2.
  const std::array<const std::uint8_t*, 6> layout = {
      covered.data(), covered.data(), padding.data(),
      padding.data(), covered.data(), covered.data()};
  for (std::size_t block = 0; block < layout.size(); ++block) {
    std::memcpy(g_source.data() + block * 8, layout[block], 8);
  }

  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {8, 8, 1};
  region.bufferRowLength = 16;
  emulation.CmdCopyBufferToImage(device, command_buffer, source, image,
                                 VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                 &region);
  emulation.PrepareSubmit(&command_buffer, 1);

  std::array<std::uint8_t, 32> packed{};
  for (std::size_t block = 0; block < 4; ++block) {
    std::memcpy(packed.data() + block * 8, covered.data(), covered.size());
  }
  std::array<std::uint8_t, 8 * 8 * 4> expected{};
  ASSERT_TRUE(DecodeEtcImage(EtcFormat::kEtc2Rgb8, packed.data(), packed.size(),
                             8, 8, expected.data(), expected.size()));
  for (std::size_t index = 0; index < expected.size(); ++index) {
    ASSERT_EQ(g_staging[index], expected[index]) << "byte " << index;
  }
  emulation.ReleaseCommandBuffer(command_buffer);
}

// Records one 4x4 ETC2 differential block (first texel 134, second
// sub-block 142), and returns the image it targets.
VkImage RecordDecodeOf134(VulkanEtc2Emulation* emulation, VkDevice device,
                          VkBuffer source, VkDeviceMemory source_memory,
                          VkCommandBuffer command_buffer) {
  VkImageCreateInfo image_info{};
  image_info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image_info.format = VK_FORMAT_ETC2_R8G8B8_UNORM_BLOCK;
  image_info.extent = {4, 4, 1};
  VkImage image = VK_NULL_HANDLE;
  EXPECT_EQ(emulation->CreateImage(device, &image_info, nullptr, &image),
            VK_SUCCESS);
  EXPECT_EQ(emulation->BindBufferMemory(device, source, source_memory, 0),
            VK_SUCCESS);
  void* mapped = nullptr;
  EXPECT_EQ(emulation->MapMemory(device, source_memory, 0, g_source.size(), 0,
                                 &mapped),
            VK_SUCCESS);

  const std::array<std::uint8_t, 8> block = {0x81, 0x81, 0x81, 0x02,
                                             0,    0,    0,    0};
  std::memcpy(g_source.data(), block.data(), block.size());

  VkBufferImageCopy region{};
  region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
  region.imageSubresource.layerCount = 1;
  region.imageExtent = {4, 4, 1};
  emulation->CmdCopyBufferToImage(device, command_buffer, source, image,
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                  &region);
  return image;
}

VkPhysicalDeviceMemoryProperties HostVisibleMemory() {
  VkPhysicalDeviceMemoryProperties memory{};
  memory.memoryTypeCount = 1;
  memory.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  return memory;
}

TEST(VulkanEtc2EmulationTest, DecodesOffTheCallingThreadWithATimeline) {
  const VkDevice device = FakeHandle<VkDevice>(0x18);
  const VkBuffer source = FakeHandle<VkBuffer>(0x208);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x708);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x28), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);

  const Etc2SubmitWait wait =
      emulation.PrepareSubmit(&command_buffer, 1, true);
  EXPECT_EQ(wait.semaphore, FakeHandle<VkSemaphore>(kTimelineSemaphore));
  EXPECT_GT(wait.value, 0U);

  ASSERT_TRUE(WaitForSignalled(wait.value));
  emulation.ReleaseCommandBuffer(command_buffer);
  EXPECT_EQ(g_staging[0], 134);
  EXPECT_EQ(SignalledValues(), std::vector<std::uint64_t>{wait.value});
}

TEST(VulkanEtc2EmulationTest, CachedMappedUploadPreservesBytesAndLifetime) {
  const VkDevice device = FakeHandle<VkDevice>(0x68);
  const VkBuffer source = FakeHandle<VkBuffer>(0x268);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x768);
  for (const char* upscale : {"1", "4"}) {
    SCOPED_TRACE(upscale);
    for (bool async : {false, true}) {
      g_source.fill(0);
      g_staging.fill(0xAA);
      ResetSignalledValues();
      auto memory = HostVisibleMemory();
      memory.memoryTypes[0].propertyFlags |= VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
      // At 1x the single packed upload can read cached memory directly.
      // At 4x synthetic top levels require an owned gathered copy instead.
      ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", upscale, 1), 0);
      VulkanEtc2Emulation emulation;
      ASSERT_EQ(unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE"), 0);
      emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x69), true,
                               memory, FakeGetDeviceProcAddr, async);
      VkMemoryAllocateInfo allocation{};
      allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
      allocation.memoryTypeIndex = 0;
      allocation.allocationSize = g_source.size();
      emulation.TrackAllocation(device, &allocation, source_memory);
      // Exercise both a fresh batch and a recycled one; neither may read from
      // unallocated/stale scratch storage on the cached direct-source path.
      for (int iteration = 0; iteration < 2; ++iteration) {
        SCOPED_TRACE(async);
        SCOPED_TRACE(iteration);
        g_staging.fill(0xAA);
        g_uploaded_regions.clear();
        RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);
        ASSERT_FALSE(g_uploaded_regions.empty());
        // A release can park the previous range until completed_ticket is
        // published. The next upload need not start at offset zero, even
        // after the previous timeline signal. Inspect the recorded copies.
        const auto decoded = DecodeSquare(g_source.data(), 8, 4);
        ASSERT_EQ(decoded.front(), 134);
        const auto expect_bytes = [&] {
          for (const auto& copy : g_uploaded_regions) {
            const auto width = copy.imageExtent.width;
            ASSERT_EQ(copy.imageExtent.height, width);
            ASSERT_GE(width, 4u);
            ASSERT_EQ(copy.imageExtent.depth, 1u);
            ASSERT_EQ(copy.imageSubresource.layerCount, 1u);
            const auto expected = width == 4 ? decoded
                                             : UpscaleSquare(decoded, 4, width);
            ExpectStaged(copy, expected);
          }
        };
        if (async) HoldDecodeSignals(true);
        const auto wait = emulation.PrepareSubmit(&command_buffer, 1, async);
        EXPECT_EQ(wait.semaphore != VK_NULL_HANDLE, async);
        if (async) {
          // Unmap must wait for the direct cached source read, not for the
          // later timeline signal. Hold that signal to exercise the boundary
          // deterministically, then verify it separately after releasing it.
          auto unmap = std::async(std::launch::async, [&] {
            emulation.UnmapMemory(device, source_memory);
          });
          const bool returned = unmap.wait_for(std::chrono::seconds(2)) ==
                                std::future_status::ready;
          if (returned) {
            if (std::strcmp(upscale, "1") == 0) {
              // Direct reads and emission are finished at the unmap boundary.
              expect_bytes();
            }
            // The copied path may still be decoding after unmap. The held
            // signal is reached only after all output bytes are available.
            const bool held = WaitForHeldSignal();
            EXPECT_TRUE(held);
            if (held) {
              expect_bytes();
            }
            const auto signalled = SignalledValues();
            EXPECT_TRUE(signalled.empty() || signalled.back() < wait.value);
          }
          // Always release the fake driver before joining or asserting.
          HoldDecodeSignals(false);
          unmap.get();
          ASSERT_TRUE(returned) << "unmap waited for the timeline signal";
          ASSERT_TRUE(WaitForSignalled(wait.value));
          expect_bytes();
          ASSERT_FALSE(SignalledValues().empty());
          EXPECT_GE(SignalledValues().back(), wait.value);
        } else {
          emulation.UnmapMemory(device, source_memory);
          expect_bytes();
        }
        emulation.ReleaseCommandBuffer(command_buffer);
      }
    }
  }
}

TEST(VulkanEtc2EmulationTest, DecodesOnTheCallerWithoutATimeline) {
  const VkDevice device = FakeHandle<VkDevice>(0x19);
  const VkBuffer source = FakeHandle<VkBuffer>(0x209);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x709);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x29), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, false);
  RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);

  const Etc2SubmitWait wait =
      emulation.PrepareSubmit(&command_buffer, 1, true);
  EXPECT_EQ(wait.semaphore, VK_NULL_HANDLE);
  EXPECT_EQ(wait.value, 0U);
  // Decoded before the call returned, so no wait is owed.
  EXPECT_EQ(g_staging[0], 134);
  EXPECT_TRUE(SignalledValues().empty());
  emulation.ReleaseCommandBuffer(command_buffer);
}

// The dispatcher reads the application's mapping in the gather only; the
// decode after it uses its own copy.
void ExpectReleaseWaitsOnlyForTheGather(
    std::uintptr_t id,
    void (*release)(VulkanEtc2Emulation&, VkDevice, VkDeviceMemory)) {
  const VkDevice device = FakeHandle<VkDevice>(id);
  const VkBuffer source = FakeHandle<VkBuffer>(0x200 + id);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer first = FakeHandle<VkCommandBuffer>(0x7000 + id);
  const VkCommandBuffer second = FakeHandle<VkCommandBuffer>(0x7100 + id);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2C), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, source_memory, first);
  const auto release_async = [&] {
    return std::async(std::launch::async,
                      [&] { release(emulation, device, source_memory); });
  };

  HoldDecodeSignals(true);
  const Etc2SubmitWait one = emulation.PrepareSubmit(&first, 1, true);
  const bool held = one.semaphore != VK_NULL_HANDLE && WaitForHeldSignal();
  if (!held) {
    HoldDecodeSignals(false);
  }
  ASSERT_TRUE(held) << "no deferred decode reached its signal";
  std::future<void> gathered = release_async();
  const bool returned = gathered.wait_for(std::chrono::seconds(2)) ==
                        std::future_status::ready;
  if (!returned) {
    HoldDecodeSignals(false);
  }
  gathered.wait();
  ASSERT_TRUE(returned) << "waited for a decode that no longer reads it";

  // The dispatcher is held, so the second batch is not gathered yet.
  RecordDecodeOf134(&emulation, device, source, source_memory, second);
  const Etc2SubmitWait two = emulation.PrepareSubmit(&second, 1, true);
  std::future<void> waiting = release_async();
  const bool waited = waiting.wait_for(std::chrono::milliseconds(100)) ==
                      std::future_status::timeout;
  HoldDecodeSignals(false);
  waiting.wait();
  EXPECT_TRUE(waited) << "returned before the memory was read";
  EXPECT_TRUE(WaitForSignalled(two.value));
  EXPECT_EQ(g_staging[0], 134);
  emulation.ReleaseCommandBuffer(first);
  emulation.ReleaseCommandBuffer(second);
}

TEST(VulkanEtc2EmulationTest, FailedSubmitWaitsForDeferredSourceReads) {
  const auto device = FakeHandle<VkDevice>(0x53);
  const auto source = FakeHandle<VkBuffer>(0x253);
  const auto memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const auto first = FakeHandle<VkCommandBuffer>(0x7530);
  const auto second = FakeHandle<VkCommandBuffer>(0x7531);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2C), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, memory, first);
  HoldDecodeSignals(true);
  const auto one = emulation.PrepareSubmit(&first, 1, true);
  const bool held = one.semaphore != VK_NULL_HANDLE && WaitForHeldSignal();
  if (!held) HoldDecodeSignals(false);
  ASSERT_TRUE(held);
  EXPECT_NE(one.source_read_ticket, 0u);
  // The first gather is complete even though the driver signal is blocked.
  auto gathered = std::async(std::launch::async, [&] {
    emulation.WaitForSubmitSourceReads(one.source_read_ticket);
  });
  const bool ready = gathered.wait_for(std::chrono::seconds(2)) ==
                     std::future_status::ready;
  if (!ready) HoldDecodeSignals(false);
  gathered.wait();
  ASSERT_TRUE(ready);

  RecordDecodeOf134(&emulation, device, source, memory, second);
  const auto two = emulation.PrepareSubmit(&second, 1, true);
  EXPECT_GT(two.source_read_ticket, one.source_read_ticket);
  // Simulate a failed host submission: no GPU wait can protect this source.
  auto pending = std::async(std::launch::async, [&] {
    emulation.WaitForSubmitSourceReads(two.source_read_ticket);
  });
  const bool waited = pending.wait_for(std::chrono::milliseconds(100)) ==
                      std::future_status::timeout;
  HoldDecodeSignals(false);
  pending.wait();
  EXPECT_TRUE(waited);
  EXPECT_TRUE(WaitForSignalled(two.value));
  emulation.ReleaseCommandBuffer(first);
  emulation.ReleaseCommandBuffer(second);
  emulation.DestroyDevice(device);
}

TEST(VulkanEtc2EmulationTest, UnmapWaitsOnlyForTheGather) {
  ExpectReleaseWaitsOnlyForTheGather(
      0x50, [](VulkanEtc2Emulation& emulation, VkDevice device,
               VkDeviceMemory memory) { emulation.UnmapMemory(device, memory); });
}

TEST(VulkanEtc2EmulationTest, FreeMemoryWaitsOnlyForTheGather) {
  ExpectReleaseWaitsOnlyForTheGather(
      0x51, [](VulkanEtc2Emulation& emulation, VkDevice device,
               VkDeviceMemory memory) {
        emulation.FreeMemory(device, memory, nullptr);
      });
}

// The first upload finds its staging made. DestroyDevice waits for the
// staging thread, so the count is final.
TEST(VulkanEtc2EmulationTest, MakesStagingBeforeTheFirstUpload) {
  const VkDevice device = FakeHandle<VkDevice>(0x52);
  g_create_buffer_calls = 0;
  g_destroy_buffer_calls = 0;
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2D), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  emulation.EnableGpuDecode(device, FakeHandle<VkQueue>(0x53), 0);
  emulation.DestroyDevice(device);
  EXPECT_EQ(g_create_buffer_calls, 1u);
  EXPECT_EQ(g_destroy_buffer_calls, 1u);
}

TEST(VulkanEtc2EmulationTest, HaswellFallbackKeepsCpuStagingAndDecodes) {
  const VkDevice device = FakeHandle<VkDevice>(0x90);
  const VkBuffer source = FakeHandle<VkBuffer>(0x290);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x790);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();
  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x91), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  VkPhysicalDeviceProperties properties{};
  properties.vendorID = 0x8086;
  properties.deviceID = 0x0402;
  ::testing::internal::CaptureStderr();
  const bool enabled = emulation.EnableGpuDecode(
      device, FakeHandle<VkQueue>(0x92), 0,
      SelectEtc2GpuDecodePolicy(properties, nullptr));
  const std::string log = ::testing::internal::GetCapturedStderr();
  EXPECT_FALSE(enabled);
  EXPECT_NE(log.find("ETC2 GPU decode off on Haswell"), std::string::npos)
      << log;
  RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);
  const Etc2SubmitWait wait =
      emulation.PrepareSubmit(&command_buffer, 1, true);
  ASSERT_NE(wait.semaphore, VK_NULL_HANDLE);
  ASSERT_TRUE(WaitForSignalled(wait.value));
  emulation.ReleaseCommandBuffer(command_buffer);
  EXPECT_EQ(g_staging[0], 134);
  emulation.DestroyDevice(device);
}

TEST(VulkanEtc2EmulationTest, ReleasingOtherMemoryDoesNotWaitForDecodes) {
  const VkDevice device = FakeHandle<VkDevice>(0x1E);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20E);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkDeviceMemory other_memory = FakeHandle<VkDeviceMemory>(0x310);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x70F);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2E), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);

  HoldDecodeSignals(true);
  const Etc2SubmitWait wait =
      emulation.PrepareSubmit(&command_buffer, 1, true);
  const bool held = wait.semaphore != VK_NULL_HANDLE && WaitForHeldSignal();
  if (!held) {
    HoldDecodeSignals(false);
  }
  ASSERT_TRUE(held) << "no deferred decode reached its signal";

  std::future<void> released = std::async(std::launch::async, [&] {
    emulation.UnmapMemory(device, other_memory);
    emulation.FreeMemory(device, other_memory, nullptr);
  });
  const bool returned = released.wait_for(std::chrono::seconds(2)) ==
                        std::future_status::ready;
  HoldDecodeSignals(false);
  released.wait();
  EXPECT_TRUE(returned) << "releasing other memory waited for a decode";
  emulation.ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, GuardsStagedCopiesWithAHostWriteBarrier) {
  const VkDevice device = FakeHandle<VkDevice>(0x1B);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20B);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer command_buffer = FakeHandle<VkCommandBuffer>(0x70C);
  g_source.fill(0);
  g_staging.fill(0xAA);
  g_pending_barriers = 0;
  g_barriers_before_copy = 0;

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2B), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, source_memory, command_buffer);

  // An asynchronous decode writes the staging after the submit that reads it,
  // so the queue submission's host-to-device domain operation does not cover
  // those writes; the copy must be preceded by an explicit barrier.
  EXPECT_EQ(g_barriers_before_copy, 1U);
  EXPECT_EQ(g_barrier_src_stage,
            static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_HOST_BIT));
  EXPECT_NE(g_barrier_dst_stage &
                static_cast<VkPipelineStageFlags>(VK_PIPELINE_STAGE_TRANSFER_BIT),
            0U);
  EXPECT_EQ(g_barrier_src_access,
            static_cast<VkAccessFlags>(VK_ACCESS_HOST_WRITE_BIT));
  EXPECT_NE(g_barrier_dst_access &
                static_cast<VkAccessFlags>(VK_ACCESS_TRANSFER_READ_BIT),
            0U);
  emulation.PrepareSubmit(&command_buffer, 1, true);
  emulation.ReleaseCommandBuffer(command_buffer);
}

TEST(VulkanEtc2EmulationTest, SignalsDecodeValuesInHandOutOrder) {
  const VkDevice device = FakeHandle<VkDevice>(0x1A);
  const VkBuffer source = FakeHandle<VkBuffer>(0x20A);
  const VkDeviceMemory source_memory = FakeHandle<VkDeviceMemory>(kSourceMemory);
  const VkCommandBuffer first = FakeHandle<VkCommandBuffer>(0x70A);
  const VkCommandBuffer second = FakeHandle<VkCommandBuffer>(0x70B);
  g_source.fill(0);
  g_staging.fill(0xAA);
  ResetSignalledValues();

  VulkanEtc2Emulation emulation;
  emulation.RegisterDevice(device, FakeHandle<VkPhysicalDevice>(0x2A), true,
                           HostVisibleMemory(), FakeGetDeviceProcAddr, true);
  RecordDecodeOf134(&emulation, device, source, source_memory, first);
  RecordDecodeOf134(&emulation, device, source, source_memory, second);

  const Etc2SubmitWait one = emulation.PrepareSubmit(&first, 1, true);
  const Etc2SubmitWait two = emulation.PrepareSubmit(&second, 1, true);
  EXPECT_GT(two.value, one.value);

  ASSERT_TRUE(WaitForSignalled(two.value));
  emulation.ReleaseCommandBuffer(first);
  emulation.ReleaseCommandBuffer(second);

  const std::vector<std::uint64_t> signalled = SignalledValues();
  ASSERT_FALSE(signalled.empty());
  EXPECT_EQ(signalled.back(), two.value);
  for (std::size_t index = 1; index < signalled.size(); ++index) {
    EXPECT_GT(signalled[index], signalled[index - 1]) << "at " << index;
  }
}

}  // namespace
}  // namespace mocktail::graphics
