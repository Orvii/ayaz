#include "mocktail/graphics/roblox_storage_image_qualifier.h"

#include <openssl/evp.h>

#include <algorithm>

namespace mocktail::graphics {
namespace {

constexpr std::size_t kCapturedCodeSize = 9488;
constexpr detail::StorageImageShaderIdentity kCapturedIdentity{
    kCapturedCodeSize,
    {0x49, 0x39, 0xb1, 0x1c, 0xf4, 0x4c, 0xfb, 0xa3,
     0x0c, 0x27, 0x4d, 0x95, 0xc2, 0xce, 0xd2, 0x1d,
     0xf8, 0x64, 0xbb, 0x2f, 0x15, 0xaa, 0xd6, 0x3c,
     0x67, 0x7a, 0x6c, 0xb6, 0x48, 0x92, 0x25, 0x6b}};

// Exact instructions checked in addition to the complete module identity.
// Both images are signed int32 storage images; the three accesses are direct
// loads followed by writes. The captured module itself stays in private logs.
constexpr std::array<std::array<uint32_t, 9>, 18> kRequiredInstructions{{
    {0x00020011, 1},                         // OpCapability Shader
    {0x00040015, 22, 32, 1},                // OpTypeInt signed int32
    {0x00090019, 50, 22, 2, 0, 0, 0, 2, 21},  // 3D Rgba32i
    {0x00040020, 51, 0, 50},                // UniformConstant pointer
    {0x0004003b, 51, 8, 0},                 // Variable at set 1, binding 0
    {0x00090019, 61, 22, 1, 0, 0, 0, 2, 21},  // 2D Rgba32i
    {0x00040020, 62, 0, 61},                // UniformConstant pointer
    {0x0004003b, 62, 16, 0},                // Variable at set 1, binding 1
    {0x00040047, 8, 34, 1},                 // DescriptorSet
    {0x00040047, 8, 33, 0},                 // Binding
    {0x00040047, 16, 34, 1},                // DescriptorSet
    {0x00040047, 16, 33, 1},                // Binding
    {0x0004003d, 50, 101, 8},               // OpLoad image
    {0x0004003d, 61, 375, 16},              // OpLoad image
    {0x0004003d, 50, 402, 8},               // OpLoad image
    {0x00040063, 101, 85, 100},             // OpImageWrite
    {0x00040063, 375, 383, 374},            // OpImageWrite
    {0x00040063, 402, 85, 401},             // OpImageWrite
}};

}  // namespace

namespace detail {

bool QualifyStorageImageWritesForIdentity(
    const VkShaderModuleCreateInfo& info, bool write_feature_enabled,
    const StorageImageShaderIdentity& identity,
    std::vector<uint32_t>* owned_output) {
  if (!write_feature_enabled || owned_output == nullptr ||
      info.sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO ||
      info.flags != 0 || info.pCode == nullptr ||
      info.codeSize != identity.code_size || info.codeSize < 7 * sizeof(uint32_t) ||
      info.codeSize > kCapturedCodeSize ||
      info.codeSize % sizeof(uint32_t) != 0 ||
      reinterpret_cast<uintptr_t>(info.pCode) % alignof(uint32_t) != 0) {
    return false;
  }

  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned int digest_size = 0;
  if (EVP_Digest(info.pCode, info.codeSize, digest.data(), &digest_size,
                 EVP_sha256(), nullptr) != 1 ||
      digest_size != identity.sha256.size() ||
      !std::equal(identity.sha256.begin(), identity.sha256.end(), digest.begin())) {
    return false;
  }

  const uint32_t* words = info.pCode;
  const std::size_t word_count = info.codeSize / sizeof(uint32_t);
  if (words[0] != 0x07230203 || words[1] != 0x00010000 ||
      words[3] != 404 || words[4] != 0 || words[5] != 0x00020011 ||
      words[6] != 1) {
    return false;
  }

  std::array<bool, kRequiredInstructions.size()> seen{};
  std::array<std::size_t, 2> format_words{};
  std::size_t first_type = 0;
  std::size_t image_count = 0;
  bool compute_entry_point = false;
  for (std::size_t offset = 5; offset < word_count;) {
    const uint32_t instruction = words[offset];
    const std::size_t count = instruction >> 16;
    const uint32_t opcode = instruction & 0xffff;
    if (count == 0 || count > word_count - offset) {
      return false;
    }
    bool required = false;
    for (std::size_t i = 0; i < kRequiredInstructions.size(); ++i) {
      const auto& expected = kRequiredInstructions[i];
      if (count == (expected[0] >> 16) &&
          std::equal(expected.begin(), expected.begin() + count, words + offset)) {
        if (seen[i]) return false;
        seen[i] = true;
        required = true;
        break;
      }
    }
    if ((opcode == 17 || opcode == 25 || opcode == 99) && !required) {
      return false;
    }
    // No other image operations or image-texel pointers are in this recipe.
    if (opcode == 60 || (opcode >= 86 && opcode <= 107 && opcode != 99) ||
        (opcode >= 227 && opcode <= 242)) {
      return false;
    }
    if (opcode == 15) {  // OpEntryPoint GLCompute %2
      if (count < 4 || words[offset + 1] != 5 || words[offset + 2] != 2 ||
          compute_entry_point) {
        return false;
      }
      compute_entry_point = true;
    }
    if (opcode >= 19 && opcode <= 39 && first_type == 0) {
      first_type = offset;
    }
    if (opcode == 25) {
      if (image_count >= format_words.size()) return false;
      format_words[image_count++] = offset + 8;
    }
    if (opcode == 71 && count >= 2 &&
        (words[offset + 1] == 8 || words[offset + 1] == 16) &&
        (!required || first_type != 0)) {
      return false;
    }
    offset += count;
  }
  if (!compute_entry_point || first_type <= 7 || image_count != 2 ||
      !std::all_of(seen.begin(), seen.end(), [](bool value) { return value; })) {
    return false;
  }

  std::vector<uint32_t> qualified(words, words + word_count);
  for (const std::size_t offset : format_words) qualified[offset] = 0;  // Unknown
  // NonReadable is required when formatless reading is unavailable. These
  // variables are write-only; no read capability or image allocation changes.
  qualified.insert(qualified.begin() + first_type,
                   {0x00030047, 8, 25, 0x00030047, 16, 25});
  // OpCapability StorageImageWriteWithoutFormat, after the Shader capability.
  qualified.insert(qualified.begin() + 7, {0x00020011, 56});
  owned_output->swap(qualified);
  return true;
}

}  // namespace detail

bool QualifyRobloxStorageImageWrites(
    const VkShaderModuleCreateInfo& info, bool write_feature_enabled,
    std::vector<uint32_t>* owned_output) {
  return detail::QualifyStorageImageWritesForIdentity(
      info, write_feature_enabled, kCapturedIdentity, owned_output);
}

}  // namespace mocktail::graphics
