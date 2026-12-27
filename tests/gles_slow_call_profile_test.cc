#include "gles_upload_profile.h"

#include <GLES3/gl3.h>
#include <gtest/gtest.h>

#include <chrono>
#include <thread>

namespace mocktail::graphics {
namespace {
GLuint seen_shader;
GLuint seen_program;
GLenum seen_format;
GLsizei seen_length;
const void* seen_binary;
GLsync seen_sync;
GLbitfield seen_flags;
GLuint64 seen_timeout;
int finish_calls;

void GL_APIENTRY Compile(GLuint shader) { seen_shader = shader; }
void GL_APIENTRY OtherCompile(GLuint) {}
void GL_APIENTRY Binary(GLuint program, GLenum format, const void* binary,
                        GLsizei length) {
  seen_program = program;
  seen_format = format;
  seen_binary = binary;
  seen_length = length;
}
GLenum GL_APIENTRY Wait(GLsync sync, GLbitfield flags, GLuint64 timeout) {
  seen_sync = sync;
  seen_flags = flags;
  seen_timeout = timeout;
  return GL_TIMEOUT_EXPIRED;
}
void GL_APIENTRY Finish() {
  ++finish_calls;
  std::this_thread::sleep_for(std::chrono::milliseconds(3));
}

template <typename Fn>
Fn Wrap(const char* name, Fn raw, bool enabled = true) {
  return reinterpret_cast<Fn>(
      WrapGlesUploadProfile(name, reinterpret_cast<void*>(raw), enabled));
}

TEST(GlesSlowCallProfileTest, ForwardsShaderAndPreservesAlternateAddress) {
  EXPECT_EQ(Wrap("glCompileShader", Compile, false), Compile);
  auto wrapped = Wrap("glCompileShader", Compile);
  ASSERT_NE(wrapped, Compile);
  EXPECT_EQ(Wrap("glCompileShader", Compile), wrapped);
  EXPECT_EQ(Wrap("glCompileShader", OtherCompile), OtherCompile);
  wrapped(41);
  EXPECT_EQ(seen_shader, 41u);
  auto binary = Wrap("glProgramBinary", Binary);
  ASSERT_NE(binary, Binary);
  const char data[] = "fixture";
  binary(7, 99, data, sizeof(data));
  EXPECT_EQ(seen_program, 7u);
  EXPECT_EQ(seen_format, 99u);
  EXPECT_EQ(seen_binary, static_cast<const void*>(data));
  EXPECT_EQ(seen_length, sizeof(data));
}

TEST(GlesSlowCallProfileTest, ForwardsWaitResultAndSlowFinish) {
  auto wait = Wrap("glClientWaitSync", Wait);
  ASSERT_NE(wait, Wait);
  auto sync = reinterpret_cast<GLsync>(this);
  EXPECT_EQ(wait(sync, GL_SYNC_FLUSH_COMMANDS_BIT, 123456789ull),
            GL_TIMEOUT_EXPIRED);
  EXPECT_EQ(seen_sync, sync);
  EXPECT_EQ(seen_flags, GL_SYNC_FLUSH_COMMANDS_BIT);
  EXPECT_EQ(seen_timeout, 123456789ull);
  auto finish = Wrap("glFinish", Finish);
  ASSERT_NE(finish, Finish);
  finish_calls = 0;
  finish();
  EXPECT_EQ(finish_calls, 1);
}
}  // namespace
}  // namespace mocktail::graphics
