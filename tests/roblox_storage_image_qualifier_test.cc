#include "mocktail/graphics/roblox_storage_image_qualifier.h"
#include <gtest/gtest.h>
#include <openssl/evp.h>
namespace {
using namespace mocktail::graphics;
std::vector<uint32_t> Synthetic() {
  return {
      0x07230203, 0x00010000, 0,          404,        0,          0x00020011,
      1,          0x0005000f, 5,          2,          0x6e69616d, 0,
      0x00040047, 8,          34,         1,          0x00040047, 8,
      33,         0,          0x00040047, 16,         34,         1,
      0x00040047, 16,         33,         1,          0x00040015, 22,
      32,         1,          0x00090019, 50,         22,         2,
      0,          0,          0,          2,          21,         0x00040020,
      51,         0,          50,         0x0004003b, 51,         8,
      0,          0x00090019, 61,         22,         1,          0,
      0,          0,          2,          21,         0x00040020, 62,
      0,          61,         0x0004003b, 62,         16,         0,
      0x0004003d, 50,         101,        8,          0x0004003d, 61,
      375,        16,         0x0004003d, 50,         402,        8,
      0x00040063, 101,        85,         100,        0x00040063, 375,
      383,        374,        0x00040063, 402,        85,         401};
}
detail::StorageImageShaderIdentity Identity(const std::vector<uint32_t> &code) {
  detail::StorageImageShaderIdentity id{};
  id.code_size = code.size() * 4;
  unsigned size = 0;
  EVP_Digest(code.data(), id.code_size, id.sha256.data(), &size, EVP_sha256(),
             nullptr);
  return id;
}
VkShaderModuleCreateInfo Info(const std::vector<uint32_t> &code) {
  VkShaderModuleCreateInfo i{};
  i.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  i.pCode = code.data();
  i.codeSize = code.size() * 4;
  return i;
}
TEST(StorageImageQualifier, SyntheticWriteOnlyRecipeProducesOwnedCode) {
  auto code = Synthetic();
  auto before = code;
  std::vector<uint32_t> output;
  ASSERT_TRUE(detail::QualifyStorageImageWritesForIdentity(
      Info(code), true, Identity(code), &output));
  EXPECT_EQ(code, before);
  EXPECT_EQ(output.size(), code.size() + 8);
  EXPECT_EQ(output[7], 0x00020011u);
  EXPECT_EQ(output[8], 56u);
  unsigned unknown = 0, nonreadable = 0;
  for (size_t n = 5; n < output.size(); n += output[n] >> 16) {
    auto op = output[n] & 0xffff;
    if (op == 25) {
      EXPECT_EQ(output[n + 8], 0);
      ++unknown;
    }
    if (op == 71 && (output[n] >> 16) == 3 && output[n + 2] == 25)
      ++nonreadable;
  }
  EXPECT_EQ(unknown, 2);
  EXPECT_EQ(nonreadable, 2);
}
TEST(StorageImageQualifier, ProductionIdentityRejectsSyntheticCode) {
  auto code = Synthetic();
  std::vector<uint32_t> out{9};
  EXPECT_FALSE(QualifyRobloxStorageImageWrites(Info(code), true, &out));
  EXPECT_EQ(out, std::vector<uint32_t>{9});
}
TEST(StorageImageQualifier, FeatureAndIdentityAreMandatory) {
  auto code = Synthetic();
  auto id = Identity(code);
  std::vector<uint32_t> out{9};
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(Info(code), false,
                                                            id, &out));
  id.sha256[0] ^= 1;
  EXPECT_FALSE(
      detail::QualifyStorageImageWritesForIdentity(Info(code), true, id, &out));
  EXPECT_EQ(out, std::vector<uint32_t>{9});
}
TEST(StorageImageQualifier, IdentityDoesNotPermitUnexpectedImageOperations) {
  auto code = Synthetic();
  code.insert(code.end(), {0x00040062, 1, 2, 3});
  std::vector<uint32_t> out{9};
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      Info(code), true, Identity(code), &out));
  EXPECT_EQ(out, std::vector<uint32_t>{9});
}
TEST(StorageImageQualifier, ZeroLengthInstructionRejected) {
  auto code = Synthetic();
  code.push_back(0);
  std::vector<uint32_t> out;
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      Info(code), true, Identity(code), &out));
}
} // namespace
