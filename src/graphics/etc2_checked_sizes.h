#ifndef MOCKTAIL_GRAPHICS_ETC2_CHECKED_SIZES_H_
#define MOCKTAIL_GRAPHICS_ETC2_CHECKED_SIZES_H_

#include <vulkan/vulkan.h>
#include <limits>

namespace mocktail::graphics::detail {

inline bool AddSize(VkDeviceSize a, VkDeviceSize b, VkDeviceSize* out) {
  if (b > std::numeric_limits<VkDeviceSize>::max() - a) return false;
  *out = a + b;
  return true;
}

inline bool MulSize(VkDeviceSize a, VkDeviceSize b, VkDeviceSize* out) {
  if (a != 0 && b > std::numeric_limits<VkDeviceSize>::max() / a)
    return false;
  *out = a * b;
  return true;
}

inline bool CompressedSourceLayout(uint32_t width, uint32_t height,
                                   uint32_t layers, uint32_t row_length,
                                   uint32_t image_height,
                                   VkDeviceSize block_bytes,
                                   VkDeviceSize* row, VkDeviceSize* layer,
                                   VkDeviceSize* span) {
  if (width == 0 || height == 0 || layers == 0 || block_bytes == 0)
    return false;
  const VkDeviceSize row_texels = row_length ? row_length : width;
  const VkDeviceSize rows = image_height ? image_height : height;
  if (row_texels < width || rows < height) return false;
  const VkDeviceSize packed_rows = (VkDeviceSize{height} + 3) / 4;
  VkDeviceSize packed_row = 0, layer_offset = 0, row_offset = 0, end = 0;
  return MulSize((row_texels + 3) / 4, block_bytes, row) &&
         MulSize(*row, (rows + 3) / 4, layer) &&
         MulSize((VkDeviceSize{width} + 3) / 4, block_bytes, &packed_row) &&
         MulSize(layers - 1, *layer, &layer_offset) &&
         MulSize(packed_rows - 1, *row, &row_offset) &&
         AddSize(layer_offset, row_offset, &end) &&
         AddSize(end, packed_row, span);
}

}  // namespace mocktail::graphics::detail

#endif
