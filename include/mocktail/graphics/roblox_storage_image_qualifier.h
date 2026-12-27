#ifndef MOCKTAIL_GRAPHICS_ROBLOX_STORAGE_IMAGE_QUALIFIER_H_
#define MOCKTAIL_GRAPHICS_ROBLOX_STORAGE_IMAGE_QUALIFIER_H_

#include <vulkan/vulkan.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace mocktail::graphics {

// Qualifies one identified write-only shader for its existing signed image views.
// The caller must pass the feature enabled on the actual logical device.
// Success replaces owned_output with an owned module. Failure changes nothing.
bool QualifyRobloxStorageImageWrites(
    const VkShaderModuleCreateInfo& info, bool write_feature_enabled,
    std::vector<uint32_t>* owned_output);

namespace detail {

// Internal identity seam for original synthetic tests. The production entry
// point always supplies its fixed captured identity; the instruction recipe is
// fixed in either case. This is not a general SPIR-V transformation interface.
struct StorageImageShaderIdentity {
  std::size_t code_size;
  std::array<unsigned char, 32> sha256;
};

bool QualifyStorageImageWritesForIdentity(
    const VkShaderModuleCreateInfo& info, bool write_feature_enabled,
    const StorageImageShaderIdentity& identity,
    std::vector<uint32_t>* owned_output);

}  // namespace detail
}  // namespace mocktail::graphics

#endif
