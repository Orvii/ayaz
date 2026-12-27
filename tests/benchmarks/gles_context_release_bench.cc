// Standalone one-thread, one-context experiment. Never run alongside gameplay.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string_view>

namespace {
bool HasExtension(const char* list, std::string_view name) {
  std::string_view remaining = list ? list : "";
  while (!remaining.empty()) {
    const auto end = remaining.find(' ');
    if (remaining.substr(0, end) == name) return true;
    if (end == std::string_view::npos) break;
    remaining.remove_prefix(end + 1);
  }
  return false;
}

bool HasGlExtension(std::string_view name) {
  GLint count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &count);
  for (GLint i = 0; i < count; ++i) {
    const auto* ext = glGetStringi(GL_EXTENSIONS, i);
    if (ext && name == reinterpret_cast<const char*>(ext)) return true;
  }
  return false;
}

struct Context {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLSurface surface = EGL_NO_SURFACE;
  EGLContext context = EGL_NO_CONTEXT;
  bool initialized = false;
  ~Context() {
    if (!initialized) return;
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    eglTerminate(display);
  }
  bool Bind() const { return eglMakeCurrent(display, surface, surface, context); }
  bool Release() const {
    return eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
  }
};

int Fail(const char* step) {
  std::fprintf(stderr, "%s failed (EGL error 0x%x)\n", step, eglGetError());
  return 1;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 || (std::string_view(argv[1]) != "flush" &&
                    std::string_view(argv[1]) != "none")) {
    std::fprintf(stderr, "usage: gles-context-release-bench flush|none\n");
    return 2;
  }
  const bool no_flush = std::string_view(argv[1]) == "none";
  Context ctx;
  ctx.display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  EGLint major = 0, minor = 0;
  if (ctx.display == EGL_NO_DISPLAY ||
      !eglInitialize(ctx.display, &major, &minor))
    return Fail("eglInitialize");
  ctx.initialized = true;
  if (!HasExtension(eglQueryString(ctx.display, EGL_EXTENSIONS),
                    "EGL_KHR_context_flush_control")) {
    std::fprintf(stderr, "UNSUPPORTED: EGL_KHR_context_flush_control\n");
    return 77;
  }
  if (!eglBindAPI(EGL_OPENGL_ES_API)) return Fail("eglBindAPI");
  const EGLint config_attrs[] = {
      EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE,
      EGL_OPENGL_ES3_BIT_KHR, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8,
      EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
  EGLConfig config{};
  EGLint count = 0;
  if (!eglChooseConfig(ctx.display, config_attrs, &config, 1, &count) ||
      count != 1)
    return Fail("eglChooseConfig");
  const EGLint surface_attrs[] = {EGL_WIDTH, 32, EGL_HEIGHT, 32, EGL_NONE};
  ctx.surface = eglCreatePbufferSurface(ctx.display, config, surface_attrs);
  if (ctx.surface == EGL_NO_SURFACE) return Fail("eglCreatePbufferSurface");
  const EGLint context_attrs[] = {
      EGL_CONTEXT_CLIENT_VERSION, 3, EGL_CONTEXT_RELEASE_BEHAVIOR_KHR,
      no_flush ? EGL_CONTEXT_RELEASE_BEHAVIOR_NONE_KHR
               : EGL_CONTEXT_RELEASE_BEHAVIOR_FLUSH_KHR,
      EGL_NONE};
  ctx.context = eglCreateContext(ctx.display, config, EGL_NO_CONTEXT, context_attrs);
  if (ctx.context == EGL_NO_CONTEXT || !ctx.Bind()) return Fail("create/bind");
  if (!HasGlExtension("GL_KHR_context_flush_control")) {
    std::fprintf(stderr, "UNSUPPORTED: GL_KHR_context_flush_control\n");
    return 77;
  }
  // Verify actual GL behavior; the EGL creation request alone is not proof.
  constexpr GLenum kReleaseBehavior = 0x82FB;
  constexpr GLint kReleaseFlush = 0x82FC;
  GLint actual = -1;
  glGetIntegerv(kReleaseBehavior, &actual);
  if (glGetError() != GL_NO_ERROR || actual != (no_flush ? 0 : kReleaseFlush)) {
    std::fprintf(stderr, "UNVERIFIED: actual release behavior=0x%x\n", actual);
    return 77;
  }
  std::printf("mode=%s EGL=%d.%d renderer=%s version=%s release=0x%x\n",
              argv[1], major, minor,
              reinterpret_cast<const char*>(glGetString(GL_RENDERER)),
              reinterpret_cast<const char*>(glGetString(GL_VERSION)), actual);
  std::fflush(stdout);
  auto step = [&](int i) {
    glClearColor((i & 1) ? 1.0f : 0.0f, (i & 1) ? 0.0f : 1.0f, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    return ctx.Release() && ctx.Bind();
  };
  for (int i = 0; i < 32; ++i)
    if (!step(i)) return Fail("warmup transition");
  glFinish();
  constexpr int kPairs = 1000;
  const auto start = std::chrono::steady_clock::now();
  const auto cpu_start = std::clock();
  for (int i = 0; i < kPairs; ++i)
    if (!step(i)) return Fail("measured transition");
  // Completion is explicit and identical in both cases.
  glFinish();
  const auto cpu_end = std::clock();
  const auto end = std::chrono::steady_clock::now();
  GLubyte pixel[4]{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  if (glGetError() != GL_NO_ERROR || pixel[0] != 255 ||
      pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 255) {
    std::fprintf(stderr, "pixel/completion check failed\n");
    return 1;
  }
  const double us = std::chrono::duration<double, std::micro>(end - start).count();
  const double cpu_us = 1e6 * (cpu_end - cpu_start) / CLOCKS_PER_SEC;
  std::printf("pairs=%d wall_us=%.3f cpu_us=%.3f wall_us_per_pair=%.3f pixel=ok\n",
              kPairs, us, cpu_us, us / kPairs);
  return 0;
}
