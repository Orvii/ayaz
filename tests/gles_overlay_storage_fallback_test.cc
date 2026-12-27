#include <GLES3/gl3.h>
#include <SDL3/SDL.h>
#include <gtest/gtest.h>

#include <array>
#include <cstring>
#include <memory>

#include "mocktail/graphics/gles_text_overlay_compositor.h"

namespace {
using namespace mocktail::graphics;
MocktailTextOverlayFrameInfo frame;
std::array<unsigned char, 16> pixels;
int copies, allocations, updates, queries;
bool mismatch;
PFNGLTEXIMAGE2DPROC real_image;
PFNGLTEXSUBIMAGE2DPROC real_subimage;

void GL_APIENTRY Image(GLenum target, GLint level, GLint internal,
                       GLsizei width, GLsizei height, GLint border,
                       GLenum format, GLenum type, const void* data) {
  ++allocations;
  real_image(target, level, internal, width, height, border, format, type,
             data);
}
void GL_APIENTRY SubImage(GLenum target, GLint level, GLint x, GLint y,
                          GLsizei width, GLsizei height, GLenum format,
                          GLenum type, const void* data) {
  ++updates;
  real_subimage(target, level, x, y, width, height, format, type, data);
}
void GL_APIENTRY QueryStorage(GLenum target, GLint level, GLenum name,
                              GLint* value);
bool Query(MocktailTextOverlayFrameInfo* out) {
  *out = frame;
  return true;
}
bool Copy(std::uint64_t revision, void* out, std::size_t size) {
  ++copies;
  if (revision != frame.revision || size != pixels.size()) return false;
  std::memcpy(out, pixels.data(), size);
  return true;
}
}  // namespace
extern "C" SDL_FunctionPointer SDLCALL
__real_SDL_GL_GetProcAddress(const char*);
namespace {
void GL_APIENTRY QueryStorage(GLenum target, GLint level, GLenum name,
                              GLint* value) {
  ++queries;
  if (mismatch) {
    *value = 0;
    return;
  }
  using Fn = void(GL_APIENTRY*)(GLenum, GLint, GLenum, GLint*);
  auto real = reinterpret_cast<Fn>(
      __real_SDL_GL_GetProcAddress("glGetTexLevelParameteriv"));
  if (real) real(target, level, name, value);
}
}  // namespace
extern "C" SDL_FunctionPointer SDLCALL
__wrap_SDL_GL_GetProcAddress(const char* name) {
  auto raw = __real_SDL_GL_GetProcAddress(name);
  if (std::strcmp(name, "glTexImage2D") == 0 && raw) {
    real_image = reinterpret_cast<PFNGLTEXIMAGE2DPROC>(raw);
    return reinterpret_cast<SDL_FunctionPointer>(Image);
  }
  if (std::strcmp(name, "glTexSubImage2D") == 0 && raw) {
    real_subimage = reinterpret_cast<PFNGLTEXSUBIMAGE2DPROC>(raw);
    return reinterpret_cast<SDL_FunctionPointer>(SubImage);
  }
  if (std::strcmp(name, "glGetTexLevelParameteriv") == 0 && raw)
    return reinterpret_cast<SDL_FunctionPointer>(QueryStorage);
  return raw;
}

namespace {
#define GL(name)                         \
  reinterpret_cast<decltype(&gl##name)>( \
      __real_SDL_GL_GetProcAddress("gl" #name))
class GlesOverlayStorageFallbackTest : public testing::Test {
 protected:
  void SetUp() override {
    SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
    if (!SDL_Init(SDL_INIT_VIDEO)) GTEST_SKIP() << SDL_GetError();
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_RED_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_GREEN_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_BLUE_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_ALPHA_SIZE, 8);
    window = SDL_CreateWindow("Overlay fallback test", 64, 64,
                              SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
    if (!window) GTEST_SKIP() << SDL_GetError();
    context = SDL_GL_CreateContext(window);
    if (!context) GTEST_SKIP() << SDL_GetError();
    GLint major = 0, minor = 0;
    GL(GetIntegerv)(GL_MAJOR_VERSION, &major);
    GL(GetIntegerv)(GL_MINOR_VERSION, &minor);
    if (major < 3 || (major == 3 && minor < 1) ||
        !__real_SDL_GL_GetProcAddress("glGetTexLevelParameteriv"))
      GTEST_SKIP() << "GLES 3.1 storage query unavailable";
    frame = {};
    frame.visible = 1;
    frame.revision = 1;
    frame.coordinate_width = frame.coordinate_height = 64;
    frame.x = frame.y = 8;
    frame.width = frame.height = 2;
    frame.row_bytes = 8;
    frame.rgba_bytes = 16;
    copies = allocations = updates = queries = 0;
    mismatch = true;
    compositor = std::make_unique<GlesTextOverlayCompositor>(
        GlesTextOverlaySource{nullptr, Query, Copy});
  }
  void TearDown() override {
    compositor.reset();
    if (context) SDL_GL_DestroyContext(context);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
  }
  void DrawColor(std::array<unsigned char, 4> color) {
    for (std::size_t i = 0; i < pixels.size(); i += 4)
      std::memcpy(pixels.data() + i, color.data(), 4);
    GL(ClearColor)(0, 0, 0, 1);
    GL(Clear)(GL_COLOR_BUFFER_BIT);
    ASSERT_TRUE(compositor->Draw(window));
    std::array<unsigned char, 4> actual{};
    GL(ReadPixels)(8, 55, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, actual.data());
    EXPECT_EQ(actual, color);
    EXPECT_EQ(GL(GetError)(), GL_NO_ERROR);
  }
  SDL_Window* window = nullptr;
  SDL_GLContext context = nullptr;
  std::unique_ptr<GlesTextOverlayCompositor> compositor;
};
TEST_F(GlesOverlayStorageFallbackTest,
       MismatchKeepsLayerAndAvoidsRepeatedUpload) {
  DrawColor({255, 0, 0, 255});
  EXPECT_EQ(allocations, 1);
  EXPECT_EQ(copies, 1);
  EXPECT_EQ(queries, 3);
  DrawColor({255, 0, 0, 255});
  EXPECT_EQ(allocations, 1);
  EXPECT_EQ(copies, 1);
  EXPECT_EQ(queries, 3);
  ++frame.revision;
  DrawColor({0, 255, 0, 255});
  EXPECT_EQ(allocations, 2);
  EXPECT_EQ(copies, 2);
  EXPECT_EQ(updates, 0);
  EXPECT_EQ(queries, 6);
  // A later successful verification may re-enable the fast update path.
  mismatch = false;
  ++frame.revision;
  DrawColor({0, 0, 255, 255});
  EXPECT_EQ(allocations, 3);
  EXPECT_EQ(queries, 9);
  ++frame.revision;
  DrawColor({255, 255, 0, 255});
  EXPECT_EQ(allocations, 3);
  EXPECT_EQ(updates, 1);
}
#undef GL
}  // namespace
