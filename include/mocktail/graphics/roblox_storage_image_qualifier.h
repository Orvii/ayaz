#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <vulkan/vulkan.h>

namespace mocktail::graphics {
// Rewrites only the identified write-only shader and only after the actual
// device enabled formatless writes. Failure leaves output untouched.
bool QualifyRobloxStorageImageWrites(const VkShaderModuleCreateInfo &info,
                                     bool write_feature_enabled,
                                     std::vector<uint32_t> *output);
namespace detail {
struct StorageImageShaderIdentity {
  std::size_t code_size;
  std::array<unsigned char, 32> sha256;
};
// Identity injection is for synthetic tests; the instruction recipe is fixed.
bool QualifyStorageImageWritesForIdentity(
    const VkShaderModuleCreateInfo &info, bool write_feature_enabled,
    const StorageImageShaderIdentity &identity, std::vector<uint32_t> *output);
} // namespace detail
} // namespace mocktail::graphics
