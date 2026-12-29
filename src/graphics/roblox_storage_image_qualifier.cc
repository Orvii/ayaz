#include "mocktail/graphics/roblox_storage_image_qualifier.h"
#include <algorithm>
#include <openssl/evp.h>

namespace mocktail::graphics {
namespace {
constexpr detail::StorageImageShaderIdentity kKnownShader{
    9488, {0x49, 0x39, 0xb1, 0x1c, 0xf4, 0x4c, 0xfb, 0xa3, 0x0c, 0x27, 0x4d,
           0x95, 0xc2, 0xce, 0xd2, 0x1d, 0xf8, 0x64, 0xbb, 0x2f, 0x15, 0xaa,
           0xd6, 0x3c, 0x67, 0x7a, 0x6c, 0xb6, 0x48, 0x92, 0x25, 0x6b}};
// Bounded recipe in addition to full-module identity: signed storage images,
// fixed descriptor bindings, and direct writes only. No captured shader ships.
constexpr std::array<std::array<uint32_t, 9>, 18> kRecipe{
    {{0x00020011, 1},
     {0x00040015, 22, 32, 1},
     {0x00090019, 50, 22, 2, 0, 0, 0, 2, 21},
     {0x00040020, 51, 0, 50},
     {0x0004003b, 51, 8, 0},
     {0x00090019, 61, 22, 1, 0, 0, 0, 2, 21},
     {0x00040020, 62, 0, 61},
     {0x0004003b, 62, 16, 0},
     {0x00040047, 8, 34, 1},
     {0x00040047, 8, 33, 0},
     {0x00040047, 16, 34, 1},
     {0x00040047, 16, 33, 1},
     {0x0004003d, 50, 101, 8},
     {0x0004003d, 61, 375, 16},
     {0x0004003d, 50, 402, 8},
     {0x00040063, 101, 85, 100},
     {0x00040063, 375, 383, 374},
     {0x00040063, 402, 85, 401}}};
} // namespace
namespace detail {
bool QualifyStorageImageWritesForIdentity(
    const VkShaderModuleCreateInfo &info, bool enabled,
    const StorageImageShaderIdentity &identity, std::vector<uint32_t> *output) {
  if (!enabled || !output ||
      info.sType != VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO || info.flags ||
      !info.pCode || info.codeSize != identity.code_size ||
      info.codeSize < 28 || info.codeSize > kKnownShader.code_size ||
      info.codeSize % 4 ||
      reinterpret_cast<uintptr_t>(info.pCode) % alignof(uint32_t))
    return false;
  std::array<unsigned char, EVP_MAX_MD_SIZE> digest{};
  unsigned length = 0;
  if (EVP_Digest(info.pCode, info.codeSize, digest.data(), &length,
                 EVP_sha256(), nullptr) != 1 ||
      length != identity.sha256.size() ||
      !std::equal(identity.sha256.begin(), identity.sha256.end(),
                  digest.begin()))
    return false;
  const auto *code = info.pCode;
  const auto size = info.codeSize / 4;
  if (code[0] != 0x07230203 || code[1] != 0x00010000 || code[3] != 404 ||
      code[4] || code[5] != 0x00020011 || code[6] != 1)
    return false;
  std::array<bool, kRecipe.size()> seen{};
  std::array<std::size_t, 2> formats{};
  std::size_t first_type = 0, images = 0;
  bool compute = false;
  for (std::size_t at = 5; at < size;) {
    const auto count = code[at] >> 16;
    const auto op = code[at] & 0xffff;
    if (!count || count > size - at)
      return false;
    bool expected = false;
    for (std::size_t r = 0; r < kRecipe.size(); ++r) {
      const auto &recipe = kRecipe[r];
      if (count != recipe[0] >> 16 ||
          !std::equal(recipe.begin(), recipe.begin() + count, code + at))
        continue;
      if (seen[r])
        return false;
      expected = seen[r] = true;
      break;
    }
    if ((op == 17 || op == 25 || op == 99) && !expected)
      return false;
    if (op == 60 || (op >= 86 && op <= 107 && op != 99) ||
        (op >= 227 && op <= 242))
      return false;
    if (op == 15) {
      if (count < 4 || code[at + 1] != 5 || code[at + 2] != 2 || compute)
        return false;
      compute = true;
    }
    if (op >= 19 && op <= 39 && !first_type)
      first_type = at;
    if (op == 25) {
      if (images == formats.size())
        return false;
      formats[images++] = at + 8;
    }
    if (op == 71 && count >= 2 && (code[at + 1] == 8 || code[at + 1] == 16) &&
        (!expected || first_type))
      return false;
    at += count;
  }
  if (!compute || first_type <= 7 || images != 2 ||
      !std::all_of(seen.begin(), seen.end(), [](bool v) { return v; }))
    return false;
  std::vector<uint32_t> rewritten(code, code + size);
  for (auto at : formats)
    rewritten[at] = 0;
  // NonReadable decorations before types, capability after OpCapability Shader.
  rewritten.insert(rewritten.begin() + first_type,
                   {0x00030047, 8, 25, 0x00030047, 16, 25});
  rewritten.insert(rewritten.begin() + 7, {0x00020011, 56});
  output->swap(rewritten);
  return true;
}
} // namespace detail
bool QualifyRobloxStorageImageWrites(const VkShaderModuleCreateInfo &info,
                                     bool enabled,
                                     std::vector<uint32_t> *output) {
  return detail::QualifyStorageImageWritesForIdentity(info, enabled,
                                                      kKnownShader, output);
}
} // namespace mocktail::graphics
