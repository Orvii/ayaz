#include "mocktail/graphics/roblox_storage_image_qualifier.h"

#include <gtest/gtest.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>

namespace mocktail::graphics {
namespace {

using Words = std::vector<uint32_t>;

void Instruction(Words* words, uint32_t opcode,
                 std::initializer_list<uint32_t> operands) {
  words->push_back((static_cast<uint32_t>(operands.size() + 1) << 16) | opcode);
  words->insert(words->end(), operands);
}

// An original, minimal compute shader with the recipe's IDs. It writes constants
// to both images; none of the captured application's code is included here.
// Nops give it the captured byte size so production rejection checks the digest.
Words SyntheticModule() {
  Words words{0x07230203, 0x00010000, 0, 404, 0};
  Instruction(&words, 17, {1});                       // Shader
  Instruction(&words, 14, {0, 1});                    // Logical GLSL450
  Instruction(&words, 15, {5, 2, 0x6e69616d, 0});    // GLCompute main
  Instruction(&words, 16, {2, 17, 8, 8, 1});         // LocalSize
  Instruction(&words, 71, {8, 34, 1});
  Instruction(&words, 71, {8, 33, 0});
  Instruction(&words, 71, {16, 34, 1});
  Instruction(&words, 71, {16, 33, 1});
  Instruction(&words, 19, {17});                      // void
  Instruction(&words, 33, {18, 17});                 // function type
  Instruction(&words, 21, {22, 32, 1});              // signed int32
  Instruction(&words, 23, {23, 22, 3});
  Instruction(&words, 23, {24, 22, 2});
  Instruction(&words, 23, {48, 22, 4});
  Instruction(&words, 25, {50, 22, 2, 0, 0, 0, 2, 21});
  Instruction(&words, 32, {51, 0, 50});
  Instruction(&words, 59, {51, 8, 0});
  Instruction(&words, 25, {61, 22, 1, 0, 0, 0, 2, 21});
  Instruction(&words, 32, {62, 0, 61});
  Instruction(&words, 59, {62, 16, 0});
  Instruction(&words, 43, {22, 26, 0});
  Instruction(&words, 43, {22, 27, 1});
  Instruction(&words, 44, {23, 85, 26, 26, 26});       // 3D coordinate
  Instruction(&words, 44, {24, 383, 26, 26});          // 2D coordinate
  Instruction(&words, 44, {48, 100, 27, 26, 26, 26});
  Instruction(&words, 44, {48, 374, 27, 26, 26, 26});
  Instruction(&words, 44, {48, 401, 27, 26, 26, 26});
  Instruction(&words, 54, {17, 2, 0, 18});            // main
  Instruction(&words, 248, {3});
  Instruction(&words, 61, {50, 101, 8});
  Instruction(&words, 99, {101, 85, 100});
  Instruction(&words, 61, {61, 375, 16});
  Instruction(&words, 99, {375, 383, 374});
  Instruction(&words, 61, {50, 402, 8});
  Instruction(&words, 99, {402, 85, 401});
  Instruction(&words, 253, {});
  Instruction(&words, 56, {});
  words.insert(words.end() - 2, 9488 / sizeof(uint32_t) - words.size(),
               0x00010000);                          // OpNop
  return words;
}

VkShaderModuleCreateInfo CreateInfo(const Words& words) {
  VkShaderModuleCreateInfo info{};
  info.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  info.codeSize = words.size() * sizeof(uint32_t);
  info.pCode = words.data();
  return info;
}

detail::StorageImageShaderIdentity Identity(const Words& words) {
  detail::StorageImageShaderIdentity identity{words.size() * sizeof(uint32_t), {}};
  unsigned int digest_size = 0;
  EXPECT_EQ(EVP_Digest(words.data(), identity.code_size, identity.sha256.data(),
                       &digest_size, EVP_sha256(), nullptr), 1);
  EXPECT_EQ(digest_size, identity.sha256.size());
  return identity;
}

std::size_t Find(const Words& words, uint32_t opcode, uint32_t first_operand) {
  for (std::size_t offset = 5; offset < words.size();) {
    const std::size_t count = words[offset] >> 16;
    if (count == 0 || count > words.size() - offset) break;
    if ((words[offset] & 0xffff) == opcode && count >= 2 &&
        words[offset + 1] == first_operand) {
      return offset;
    }
    offset += count;
  }
  return words.size();
}

void ExpectRejected(const Words& words,
                    const detail::StorageImageShaderIdentity& identity,
                    bool enabled = true) {
  const Words before = words;
  Words output{0xa5a5a5a5, 0x5a5a5a5a};
  const Words output_before = output;
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      CreateInfo(words), enabled, identity, &output));
  EXPECT_EQ(words, before);
  EXPECT_EQ(output, output_before);
}

TEST(RobloxStorageImageQualifierTest, OnlyAddsWriteQualifiersAndUnknownFormats) {
  const Words source = SyntheticModule();
  const Words before = source;
  const auto info = CreateInfo(source);
  Words output{0x12345678};
  ASSERT_TRUE(detail::QualifyStorageImageWritesForIdentity(
      info, true, Identity(source), &output));
  EXPECT_EQ(source, before);
  EXPECT_EQ(info.pCode, source.data());
  EXPECT_EQ(info.codeSize, 9488u);
  EXPECT_NE(output.data(), source.data());
  ASSERT_EQ(output.size(), source.size() + 8);

  Words restored(output.begin(), output.begin() + 5);
  unsigned capabilities = 0;
  unsigned nonreadable[2] = {};
  unsigned images = 0;
  bool type_seen = false;
  for (std::size_t offset = 5; offset < output.size();) {
    const auto count = output[offset] >> 16;
    const auto opcode = output[offset] & 0xffff;
    ASSERT_GT(count, 0u);
    ASSERT_LE(count, output.size() - offset);
    if (opcode >= 19 && opcode <= 39) type_seen = true;
    if (opcode == 17 && count == 2 && output[offset + 1] == 56) {
      EXPECT_EQ(offset, 7u);
      ++capabilities;
    } else if (opcode == 71 && count == 3 && output[offset + 2] == 25) {
      EXPECT_FALSE(type_seen);
      ASSERT_TRUE(output[offset + 1] == 8 || output[offset + 1] == 16);
      ++nonreadable[output[offset + 1] == 8 ? 0 : 1];
    } else {
      restored.insert(restored.end(), output.begin() + offset,
                      output.begin() + offset + count);
      if (opcode == 25) {
        ASSERT_EQ(count, 9u);
        EXPECT_EQ(restored.back(), 0u);
        restored.back() = 21;  // Restore Rgba32i for exact comparison.
        ++images;
      }
    }
    offset += count;
  }
  EXPECT_EQ(capabilities, 1u);
  EXPECT_EQ(nonreadable[0], 1u);
  EXPECT_EQ(nonreadable[1], 1u);
  EXPECT_EQ(images, 2u);
  EXPECT_EQ(restored, source);
}

TEST(RobloxStorageImageQualifierTest, ProductionRejectsSyntheticOfCapturedSize) {
  const Words source = SyntheticModule();
  Words output{0x12345678};
  EXPECT_FALSE(QualifyRobloxStorageImageWrites(CreateInfo(source), true, &output));
  EXPECT_EQ(output, Words({0x12345678}));
}

TEST(RobloxStorageImageQualifierTest, DisabledFeatureDoesNotChangeAnything) {
  const Words source = SyntheticModule();
  ExpectRejected(source, Identity(source), false);
}

TEST(RobloxStorageImageQualifierTest, DigestCoversTheLastInstructionWords) {
  Words source = SyntheticModule();
  const auto identity = Identity(source);
  source[source.size() - 3] ^= 1;
  ExpectRejected(source, identity);
}

TEST(RobloxStorageImageQualifierTest, NullOutputAndNullCodeAreRejected) {
  const Words source = SyntheticModule();
  auto info = CreateInfo(source);
  const auto identity = Identity(source);
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      info, true, identity, nullptr));
  info.pCode = nullptr;
  Words output{7};
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      info, true, identity, &output));
  EXPECT_EQ(output, Words({7}));
}

TEST(RobloxStorageImageQualifierTest, ShortHeaderIsRejectedBeforeReadingPastIt) {
  for (const std::size_t count : {5u, 6u}) {
    Words source{0x07230203, 0x00010000, 0, 404, 0, 0x00020011};
    source.resize(count);
    ExpectRejected(source, Identity(source));
  }
}

TEST(RobloxStorageImageQualifierTest, UnalignedPointerAndSizeAreRejected) {
  const Words source = SyntheticModule();
  const auto identity = Identity(source);
  std::vector<unsigned char> bytes(identity.code_size + 1);
  std::memcpy(bytes.data() + 1, source.data(), identity.code_size);
  auto info = CreateInfo(source);
  info.pCode = reinterpret_cast<const uint32_t*>(bytes.data() + 1);
  Words output{7};
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      info, true, identity, &output));
  EXPECT_EQ(output, Words({7}));
  info = CreateInfo(source);
  --info.codeSize;
  auto short_identity = identity;
  --short_identity.code_size;
  EXPECT_FALSE(detail::QualifyStorageImageWritesForIdentity(
      info, true, short_identity, &output));
  EXPECT_EQ(output, Words({7}));
}

TEST(RobloxStorageImageQualifierTest, ZeroAndOverrunInstructionLengthsAreRejected) {
  for (const uint32_t instruction : {0u, 0xffff0000u}) {
    Words source = SyntheticModule();
    source[source.size() - 3] = instruction;
    ExpectRejected(source, Identity(source));
  }
}

TEST(RobloxStorageImageQualifierTest, ChangedFormatFailsEvenWithMatchingIdentity) {
  Words source = SyntheticModule();
  const auto offset = Find(source, 25, 50);
  ASSERT_LT(offset, source.size());
  source[offset + 8] = 24;  // R32i is not the approved input declaration.
  ExpectRejected(source, Identity(source));
}

TEST(RobloxStorageImageQualifierTest, AnImageReadIsOutsideTheFixedRecipe) {
  Words source = SyntheticModule();
  const auto offset = Find(source, 99, 101);
  ASSERT_LT(offset, source.size());
  // Original test-only read, after loading the image and before its write.
  source.insert(source.begin() + offset, {0x00050062, 48, 110, 101, 85});
  source.erase(source.end() - 7, source.end() - 2);  // Remove five padding Nops.
  ExpectRejected(source, Identity(source));
}

TEST(RobloxStorageImageQualifierTest, MissingOrDuplicateBindingIsRejected) {
  const Words base = SyntheticModule();
  const auto offset = Find(base, 71, 8);
  ASSERT_LT(offset, base.size());
  Words missing = base;
  missing.erase(missing.begin() + offset, missing.begin() + offset + 4);
  ExpectRejected(missing, Identity(missing));

  Words duplicate = base;
  duplicate.insert(duplicate.begin() + offset,
                   base.begin() + offset, base.begin() + offset + 4);
  duplicate.erase(duplicate.end() - 6, duplicate.end() - 2);
  ExpectRejected(duplicate, Identity(duplicate));
}

TEST(RobloxStorageImageQualifierTest, QualifiedOutputIsNotRewrittenAgain) {
  const Words source = SyntheticModule();
  Words qualified;
  ASSERT_TRUE(detail::QualifyStorageImageWritesForIdentity(
      CreateInfo(source), true, Identity(source), &qualified));
  ExpectRejected(qualified, Identity(qualified));
}

}  // namespace
}  // namespace mocktail::graphics
