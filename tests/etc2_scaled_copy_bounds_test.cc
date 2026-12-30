#include "mocktail/graphics/vulkan_etc2_emulation.h"

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace mocktail::graphics {
namespace {
template <typename T> T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}
struct CopyDriver {
  std::uintptr_t next = 400;
  std::vector<VkImageCreateInfo> images;
  std::vector<VkImageCopy> copies;
  std::vector<VkImageBlit> blits;
  unsigned modern = 0;
};
CopyDriver* driver;
VKAPI_ATTR VkResult VKAPI_CALL Create(VkDevice, const VkImageCreateInfo* info,
    const VkAllocationCallbacks*, VkImage* out) {
  driver->images.push_back(*info);
  *out = Handle<VkImage>(driver->next++);
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Destroy(VkDevice, VkImage, const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer, VkImage, VkImageLayout,
    VkImage, VkImageLayout, uint32_t count, const VkImageCopy* regions) {
  driver->copies.insert(driver->copies.end(), regions, regions + count);
}
VKAPI_ATTR void VKAPI_CALL Copy2(VkCommandBuffer, const VkCopyImageInfo2*) {
  ++driver->modern;
}
VKAPI_ATTR void VKAPI_CALL Blit(VkCommandBuffer, VkImage, VkImageLayout,
    VkImage, VkImageLayout, uint32_t count, const VkImageBlit* regions, VkFilter) {
  driver->blits.insert(driver->blits.end(), regions, regions + count);
}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define MAP(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  MAP("vkCreateImage", Create);
  MAP("vkDestroyImage", Destroy);
  MAP("vkCmdCopyImage", Copy);
  MAP("vkCmdCopyImage2", Copy2);
  MAP("vkCmdBlitImage", Blit);
#undef MAP
  return nullptr;
}
class HaswellScaledCopyTest : public testing::Test {
 protected:
  void SetUp() override {
    driver = &fake;
    const char* old = std::getenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE");
    const std::string saved = old ? old : "";
    const bool had = old != nullptr;
    ASSERT_EQ(setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", "4", 1), 0);
    em = std::make_unique<VulkanEtc2Emulation>(4096, 0, false);
    if (had) setenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE", saved.c_str(), 1);
    else unsetenv("MOCKTAIL_SMALL_TEXTURE_UPSCALE");
    VkPhysicalDeviceMemoryProperties mem{};
    mem.memoryTypeCount = 1;
    mem.memoryTypes[0].propertyFlags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    em->RegisterDevice(device, Handle<VkPhysicalDevice>(12), true, mem, Get,
                       false, false, false, false, true, true);
  }
  void TearDown() override {
    if (em) {
      em->ReleaseCommandBuffer(command);
      em->DestroyDevice(device);
      em.reset();
    }
    driver = nullptr;
  }
  VkImage Image(unsigned side, unsigned mips) {
    VkImageCreateInfo info{};
    info.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    info.imageType = VK_IMAGE_TYPE_2D;
    info.format = VK_FORMAT_ETC2_R8G8B8A8_UNORM_BLOCK;
    info.extent = {side, side, 1};
    info.mipLevels = mips;
    info.arrayLayers = 1;
    info.samples = VK_SAMPLE_COUNT_1_BIT;
    info.tiling = VK_IMAGE_TILING_OPTIMAL;
    info.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                 VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage image = VK_NULL_HANDLE;
    EXPECT_EQ(em->CreateImage(device, &info, nullptr, &image), VK_SUCCESS);
    return image;
  }
  VkImageCopy Region(unsigned src_mip, unsigned dst_mip, unsigned extent) {
    VkImageCopy r{};
    r.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, src_mip, 0, 1};
    r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, dst_mip, 0, 1};
    r.extent = {extent, extent, 1};
    return r;
  }
  void Legacy(VkImage src, VkImage dst, const VkImageCopy* regions, unsigned count) {
    em->CmdCopyImage(device, command, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                     dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
  }
  void Modern(VkImage src, VkImage dst, const VkImageCopy& r, const void* extra = nullptr) {
    VkImageCopy2 region{};
    region.sType = VK_STRUCTURE_TYPE_IMAGE_COPY_2;
    region.pNext = extra;
    region.srcSubresource = r.srcSubresource;
    region.dstSubresource = r.dstSubresource;
    region.srcOffset = r.srcOffset;
    region.dstOffset = r.dstOffset;
    region.extent = r.extent;
    VkCopyImageInfo2 info{};
    info.sType = VK_STRUCTURE_TYPE_COPY_IMAGE_INFO_2;
    info.srcImage = src;
    info.srcImageLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    info.dstImage = dst;
    info.dstImageLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    info.regionCount = 1;
    info.pRegions = &region;
    em->CmdCopyImage2(device, command, &info);
  }
  VkResult Status() { return em->PrepareSubmit(&command, 1).status; }
  CopyDriver fake;
  std::unique_ptr<VulkanEtc2Emulation> em;
  const VkDevice device = Handle<VkDevice>(11);
  const VkCommandBuffer command = Handle<VkCommandBuffer>(13);
};

TEST_F(HaswellScaledCopyTest, InvalidRoundedRegionRejectsEntireBatchBeforeRecording) {
  const auto src = Image(8, 4);
  const auto dst = Image(8, 4);
  ASSERT_EQ(fake.images[0].mipLevels, 6u);
  ASSERT_EQ(fake.images[1].mipLevels, 6u);
  const VkImageCopy regions[] = {Region(1, 1, 4), Region(2, 2, 8)};
  Legacy(src, dst, regions, 2);
  EXPECT_TRUE(fake.copies.empty());
  EXPECT_TRUE(fake.blits.empty());
  EXPECT_EQ(Status(), VK_ERROR_UNKNOWN);
}

TEST_F(HaswellScaledCopyTest, ValidRoundedTailBetweenNativeAndScaledImages) {
  const auto src = Image(128, 8);
  const auto dst = Image(8, 4);
  ASSERT_EQ(fake.images[0].mipLevels, 8u);
  ASSERT_EQ(fake.images[1].mipLevels, 6u);
  const auto r = Region(6, 2, 4);
  Modern(src, dst, r);
  ASSERT_EQ(fake.copies.size(), 1u);
  EXPECT_EQ(fake.copies[0].srcSubresource.mipLevel, 6u);
  EXPECT_EQ(fake.copies[0].dstSubresource.mipLevel, 4u);
  EXPECT_EQ(fake.copies[0].extent.width, 2u);
  EXPECT_EQ(fake.copies[0].extent.height, 2u);
  EXPECT_TRUE(fake.blits.empty());
  EXPECT_EQ(Status(), VK_SUCCESS);
}

TEST_F(HaswellScaledCopyTest, ModernExtensionGeometryIsNotSilentlyDropped) {
  const auto src = Image(8, 4);
  const auto dst = Image(8, 4);
  ASSERT_EQ(fake.images[0].mipLevels, 6u);
  // Synthetic extension marker: the adapter cannot lower unknown pNext
  // geometry into a legacy copy. The host must not receive a partial rewrite.
  VkBaseInStructure extra{};
  extra.sType = VK_STRUCTURE_TYPE_MAX_ENUM;
  Modern(src, dst, Region(1, 1, 4), &extra);
  EXPECT_TRUE(fake.copies.empty());
  EXPECT_TRUE(fake.blits.empty());
  EXPECT_EQ(fake.modern, 0u);
  EXPECT_EQ(Status(), VK_ERROR_UNKNOWN);
}

TEST_F(HaswellScaledCopyTest, CrossScaleLevelZeroRebuildsEveryTopLevel) {
  const auto src = Image(128, 8);
  const auto dst = Image(8, 4);
  ASSERT_EQ(fake.images[0].mipLevels, 8u);
  ASSERT_EQ(fake.images[1].mipLevels, 6u);
  const auto r = Region(4, 0, 8);
  Legacy(src, dst, &r, 1);
  ASSERT_EQ(fake.copies.size(), 1u);
  EXPECT_EQ(fake.copies[0].dstSubresource.mipLevel, 2u);
  ASSERT_EQ(fake.blits.size(), 2u);
  for (unsigned level = 0; level < 2; ++level) {
    EXPECT_EQ(fake.blits[level].srcSubresource.mipLevel, 4u);
    EXPECT_EQ(fake.blits[level].dstSubresource.mipLevel, level);
    EXPECT_EQ(fake.blits[level].srcOffsets[1].x, 8);
    EXPECT_EQ(fake.blits[level].dstOffsets[1].x, 32 >> level);
    EXPECT_EQ(fake.blits[level].dstOffsets[1].y, 32 >> level);
  }
  EXPECT_EQ(Status(), VK_SUCCESS);
}
}  // namespace
}  // namespace mocktail::graphics
