#include <gtest/gtest.h>

#include <cstring>
#include <vector>

#include "gles_release_policy.h"
#include "mocktail/graphics/gles_context_policy.h"

namespace {
SDL_EGLIntArrayCallback callback;
void* userdata;
bool egl_extension, gl_extension, destroy_ok, fail_first;
int behavior;
int creates, destroys, installs, clears;
int handles[8];
std::vector<int> attrs;
const char* Query(SDL_EGLDisplay, int) {
  return egl_extension ? "EGL_KHR_context_flush_control" : "";
}
void GetInteger(unsigned int, int* out) { *out = behavior; }
}  // namespace

extern "C" {
void SDLCALL __wrap_SDL_EGL_SetAttributeCallbacks(
    SDL_EGLAttribArrayCallback platform, SDL_EGLIntArrayCallback surface,
    SDL_EGLIntArrayCallback context, void* data) {
  EXPECT_EQ(platform, nullptr);
  EXPECT_EQ(surface, nullptr);
  callback = context;
  userdata = data;
  if (context)
    ++installs;
  else {
    ++clears;
    EXPECT_EQ(data, nullptr);
  }
}
SDL_FunctionPointer SDLCALL __wrap_SDL_EGL_GetProcAddress(const char* name) {
  EXPECT_STREQ(name, "eglQueryString");
  return reinterpret_cast<SDL_FunctionPointer>(Query);
}
SDL_FunctionPointer SDLCALL __wrap_SDL_GL_GetProcAddress(const char* name) {
  EXPECT_STREQ(name, "glGetIntegerv");
  return reinterpret_cast<SDL_FunctionPointer>(GetInteger);
}
bool SDLCALL __wrap_SDL_GL_ExtensionSupported(const char* name) {
  EXPECT_STREQ(name, "GL_KHR_context_flush_control");
  return gl_extension;
}
SDL_GLContext SDLCALL __wrap_SDL_GL_CreateContext(SDL_Window*) {
  ++creates;
  if (callback) {
    auto* values = callback(userdata, nullptr, nullptr);
    EXPECT_NE(values, nullptr);
    if (values) {
      for (int i = 0; i < 3; ++i) {
        attrs.push_back(values[i]);
        if (values[i] == 0x3038) break;
      }
      SDL_free(values);
    }
  } else {
    EXPECT_EQ(userdata, nullptr);
  }
  if (fail_first && creates == 1) return nullptr;
  return reinterpret_cast<SDL_GLContext>(&handles[creates]);
}
bool SDLCALL __wrap_SDL_GL_DestroyContext(SDL_GLContext context) {
  EXPECT_EQ(context, reinterpret_cast<SDL_GLContext>(&handles[1]));
  EXPECT_EQ(callback, nullptr);
  ++destroys;
  return destroy_ok;
}
}
namespace mocktail::graphics {
namespace {
class GlesReleaseContextTest : public testing::Test {
 protected:
  void SetUp() override {
    callback = nullptr;
    userdata = nullptr;
    egl_extension = gl_extension = destroy_ok = true;
    fail_first = false;
    behavior = 0;
    creates = destroys = installs = clears = 0;
    attrs.clear();
  }
  void ExpectCleared() {
    EXPECT_EQ(callback, nullptr);
    EXPECT_EQ(userdata, nullptr);
    EXPECT_EQ(installs, 1);
    EXPECT_EQ(clears, 1);
  }
};
TEST_F(GlesReleaseContextTest, VerifiedContextIsKept) {
  EXPECT_EQ(CreateGlesReleaseContext(nullptr, true),
            reinterpret_cast<SDL_GLContext>(&handles[1]));
  EXPECT_EQ(attrs, (std::vector<int>{0x2097, 0, 0x3038}));
  EXPECT_EQ(creates, 1);
  EXPECT_EQ(destroys, 0);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest, MissingEglExtensionUsesNormalContext) {
  egl_extension = false;
  EXPECT_NE(CreateGlesReleaseContext(nullptr, true), nullptr);
  EXPECT_EQ(attrs, (std::vector<int>{0x3038}));
  EXPECT_EQ(creates, 1);
  EXPECT_EQ(destroys, 0);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest,
       AdvertisedButWrongBehaviorRetriesWithoutCallback) {
  behavior = 0x82FC;
  EXPECT_EQ(CreateGlesReleaseContext(nullptr, true),
            reinterpret_cast<SDL_GLContext>(&handles[2]));
  EXPECT_EQ(creates, 2);
  EXPECT_EQ(destroys, 1);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest, MissingGlExtensionRetriesWithoutCallback) {
  gl_extension = false;
  EXPECT_NE(CreateGlesReleaseContext(nullptr, true), nullptr);
  EXPECT_EQ(creates, 2);
  EXPECT_EQ(destroys, 1);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest, FailedCreateRetriesWithoutCallback) {
  fail_first = true;
  EXPECT_NE(CreateGlesReleaseContext(nullptr, true), nullptr);
  EXPECT_EQ(creates, 2);
  EXPECT_EQ(destroys, 0);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest, FailedDestroyDoesNotCreateAnotherContext) {
  behavior = 1;
  destroy_ok = false;
  EXPECT_EQ(CreateGlesReleaseContext(nullptr, true), nullptr);
  EXPECT_EQ(creates, 1);
  EXPECT_EQ(destroys, 1);
  ExpectCleared();
}
TEST_F(GlesReleaseContextTest, DisabledDoesNotInstallCallback) {
  EXPECT_NE(CreateGlesReleaseContext(nullptr, false), nullptr);
  EXPECT_EQ(creates, 1);
  EXPECT_EQ(installs, 0);
  EXPECT_EQ(clears, 0);
}
TEST_F(GlesReleaseContextTest, VersionRetryUsesFirstSuccessfulMinor) {
  std::vector<int> attempts;
  auto result = CreateGlesContext(true, [&](int minor) -> SDL_GLContext {
    attempts.push_back(minor);
    if (minor == 2) return nullptr;
    return CreateGlesReleaseContext(nullptr, true);
  });
  EXPECT_NE(result, nullptr);
  EXPECT_EQ(attempts, (std::vector<int>{2, 1}));
  ExpectCleared();
}
TEST(GlesNativePolicyTest, ExplicitLibrariesAndAngleKeepOldDefaults) {
  EXPECT_TRUE(UseNativeDesktopGlesDefaults(true, false, nullptr, nullptr));
  EXPECT_FALSE(UseNativeDesktopGlesDefaults(true, true, nullptr, nullptr));
  EXPECT_FALSE(
      UseNativeDesktopGlesDefaults(true, false, "custom-egl", nullptr));
  EXPECT_FALSE(
      UseNativeDesktopGlesDefaults(true, false, nullptr, "custom-gles"));
  EXPECT_FALSE(UseNativeDesktopGlesDefaults(false, false, nullptr, nullptr));
}
}  // namespace
}  // namespace mocktail::graphics
