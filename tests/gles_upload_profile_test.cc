#include "gles_upload_profile.h"

#include <GLES3/gl3.h>
#include <gtest/gtest.h>
#include <array>
#include <cstdint>

namespace mocktail::graphics {
namespace {

std::array<int, 8> args{};
const void* payload = nullptr;
int calls = 0;
void GL_APIENTRY FakeCompressedSub(GLenum target, GLint level, GLint x,
                                  GLint y, GLsizei width, GLsizei height,
                                  GLenum format, GLsizei bytes,
                                  const void* pixels) {
  args = {int(target), level, x, y, width, height, int(format), bytes};
  payload = pixels;
  ++calls;
}
void GL_APIENTRY OtherCompressedSub(GLenum, GLint, GLint, GLint, GLsizei,
                                   GLsizei, GLenum, GLsizei, const void*) {}
void GL_APIENTRY FakeStorage(GLenum target, GLsizei levels, GLenum format,
                            GLsizei width, GLsizei height) {
  args = {int(target), levels, int(format), width, height, 0, 0, 0};
  ++calls;
}
void GL_APIENTRY FakeBuffer(GLenum target, GLuint buffer) {
  args = {int(target), int(buffer), 0, 0, 0, 0, 0, 0};
  ++calls;
}

TEST(GlesUploadProfileTest, DisabledUnknownAndMissingStayUnwrapped) {
  auto raw = reinterpret_cast<void*>(FakeCompressedSub);
  EXPECT_EQ(WrapGlesUploadProfile("glCompressedTexSubImage2D", raw, false), raw);
  EXPECT_EQ(WrapGlesUploadProfile("glDrawArrays", raw, true), raw);
  EXPECT_EQ(WrapGlesUploadProfile(nullptr, raw, true), raw);
  EXPECT_EQ(WrapGlesUploadProfile("glTexImage2D", nullptr, true), nullptr);
}

TEST(GlesUploadProfileTest, CompressedUpdateForwardsEveryArgumentAndKeepsDispatch) {
  auto raw = reinterpret_cast<void*>(FakeCompressedSub);
  auto other = reinterpret_cast<void*>(OtherCompressedSub);
  auto wrapped = WrapGlesUploadProfile("glCompressedTexSubImage2D", raw, true);
  ASSERT_NE(wrapped, raw);
  EXPECT_EQ(WrapGlesUploadProfile("glCompressedTexSubImage2D", raw, true), wrapped);
  EXPECT_EQ(WrapGlesUploadProfile("glCompressedTexSubImage2D", other, true), other);
  calls = 0;
  const auto* offset = reinterpret_cast<const void*>(std::uintptr_t{32});
  reinterpret_cast<PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC>(wrapped)(
      GL_TEXTURE_2D, 2, 4, 8, 16, 12, GL_COMPRESSED_RGBA8_ETC2_EAC, 192, offset);
  EXPECT_EQ(calls, 1);
  EXPECT_EQ(payload, offset);
  EXPECT_EQ(args, (std::array<int, 8>{GL_TEXTURE_2D, 2, 4, 8, 16, 12,
                                     GL_COMPRESSED_RGBA8_ETC2_EAC, 192}));
}

TEST(GlesUploadProfileTest, StorageAndPixelUnpackBindingForwardUnchanged) {
  auto storage = reinterpret_cast<PFNGLTEXSTORAGE2DPROC>(WrapGlesUploadProfile(
      "glTexStorage2D", reinterpret_cast<void*>(FakeStorage), true));
  auto bind = reinterpret_cast<PFNGLBINDBUFFERPROC>(WrapGlesUploadProfile(
      "glBindBuffer", reinterpret_cast<void*>(FakeBuffer), true));
  calls = 0;
  storage(GL_TEXTURE_2D, 7, GL_COMPRESSED_RGB8_ETC2, 64, 32);
  EXPECT_EQ(args, (std::array<int, 8>{GL_TEXTURE_2D, 7, GL_COMPRESSED_RGB8_ETC2,
                                     64, 32, 0, 0, 0}));
  bind(GL_PIXEL_UNPACK_BUFFER, 123);
  EXPECT_EQ(args[0], GL_PIXEL_UNPACK_BUFFER);
  EXPECT_EQ(args[1], 123);
  bind(GL_ARRAY_BUFFER, 42);
  EXPECT_EQ(args[0], GL_ARRAY_BUFFER);
  EXPECT_EQ(args[1], 42);
  EXPECT_EQ(calls, 3);
}

}  // namespace
}  // namespace mocktail::graphics
