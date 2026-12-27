// Synthetic driver-owned GLES workload. Never captures guest commands or
// shaders. Run outside gameplay, with a fresh temporary cache for cold/warm
// shader trials.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include <GLES2/gl2ext.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
struct Egl {
  EGLDisplay d = EGL_NO_DISPLAY;
  EGLSurface s = EGL_NO_SURFACE;
  EGLContext c = EGL_NO_CONTEXT;
  ~Egl() {
    if (d != EGL_NO_DISPLAY) {
      eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (c != EGL_NO_CONTEXT)
        eglDestroyContext(d, c);
      if (s != EGL_NO_SURFACE)
        eglDestroySurface(d, s);
      eglTerminate(d);
    }
  }
  bool init() {
    d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(d, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API))
      return false;
    EGLint a[] = {EGL_SURFACE_TYPE,
                  EGL_PBUFFER_BIT,
                  EGL_RENDERABLE_TYPE,
                  EGL_OPENGL_ES3_BIT_KHR,
                  EGL_RED_SIZE,
                  8,
                  EGL_GREEN_SIZE,
                  8,
                  EGL_BLUE_SIZE,
                  8,
                  EGL_ALPHA_SIZE,
                  8,
                  EGL_NONE};
    EGLConfig cfg;
    EGLint n = 0;
    if (!eglChooseConfig(d, a, &cfg, 1, &n) || !n)
      return false;
    EGLint p[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    s = eglCreatePbufferSurface(d, cfg, p);
    EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ca);
    return s != EGL_NO_SURFACE && c != EGL_NO_CONTEXT &&
           eglMakeCurrent(d, s, s, c);
  }
};
GLuint shader(GLenum kind, const char *src) {
  auto sh = glCreateShader(kind);
  glShaderSource(sh, 1, &src, nullptr);
  glCompileShader(sh);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char b[512]{};
    glGetShaderInfoLog(sh, sizeof b, nullptr, b);
    fprintf(stderr, "%s\n", b);
    exit(6);
  }
  return sh;
}
GLuint program(int variant) {
  auto vs =
      shader(GL_VERTEX_SHADER, "#version 300 es\nvoid main(){vec2 "
                               "p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3))"
                               ";gl_Position=vec4(p[gl_VertexID%3],0,1);}");
  std::string f = "#version 300 es\nprecision highp float;out vec4 c;void "
                  "main(){c=vec4(1,0,0,1);";
  if (variant >= 0)
    f += "c.g=float(" + std::to_string(variant) + ")/255.0;";
  f += "}";
  auto fs = shader(GL_FRAGMENT_SHADER, f.c_str());
  auto pr = glCreateProgram();
  glAttachShader(pr, vs);
  glAttachShader(pr, fs);
  glLinkProgram(pr);
  GLint ok = 0;
  glGetProgramiv(pr, GL_LINK_STATUS, &ok);
  glDeleteShader(vs);
  glDeleteShader(fs);
  if (!ok)
    exit(7);
  return pr;
}
bool pixel(int green) {
  GLubyte rgba[4]{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  return rgba[0] == 255 && rgba[1] == green && rgba[2] == 0 && rgba[3] == 255 &&
         glGetError() == GL_NO_ERROR;
}
void workers() {
  unsigned n = 0;
  for (auto &e : std::filesystem::directory_iterator("/proc/self/task")) {
    std::ifstream f(e.path() / "comm");
    std::string s;
    std::getline(f, s);
    if (s.find("glthread") != std::string::npos)
      ++n;
  }
  printf("glthread_named_workers=%u\n", n);
}
int main(int argc, char **argv) {
  if (argc != 2)
    return 2;
  Egl e;
  if (!e.init())
    return 3;
  printf("renderer=%s version=%s\n", glGetString(GL_RENDERER),
         glGetString(GL_VERSION));
  workers();
  std::string_view mode = argv[1];
  GLuint vao = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  if (mode == "shader") {
    auto t = std::chrono::steady_clock::now();
    auto cpu = std::clock();
    for (int i = 0; i < 64; ++i) {
      GLuint p = program(i);
      glUseProgram(p);
      glDrawArrays(GL_TRIANGLES, 0, 3);
      glDeleteProgram(p);
    }
    glFinish();
    auto end = std::chrono::steady_clock::now();
    auto ce = std::clock();
    if (!pixel(63))
      return 8;
    printf("shader programs=64 wall_ms=%.3f cpu_ms=%.3f pixel=ok\n",
           std::chrono::duration<double, std::milli>(end - t).count(),
           1000.0 * (ce - cpu) / CLOCKS_PER_SEC);
    return 0;
  }
  if (mode != "single" && mode != "multi" && mode != "cached" &&
      mode != "repeat" && mode != "indirect" && mode != "multi-indirect")
    return 2;
  auto multi = reinterpret_cast<PFNGLMULTIDRAWARRAYSEXTPROC>(
      eglGetProcAddress("glMultiDrawArraysEXT"));
  bool ext = false;
  GLint extn = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &extn);
  for (GLint i = 0; i < extn; ++i)
    if (std::strcmp((const char *)glGetStringi(GL_EXTENSIONS, i),
                    "GL_EXT_multi_draw_arrays") == 0)
      ext = true;
  if (mode == "multi" && (!ext || !multi))
    return 77;
  using MultiIndirect =
      void(GL_APIENTRY *)(GLenum, const void *, GLsizei, GLsizei);
  auto mdi = reinterpret_cast<MultiIndirect>(
      eglGetProcAddress("glMultiDrawArraysIndirectEXT"));
  bool mdi_ext = false;
  for (GLint i = 0; i < extn; ++i)
    if (std::strcmp((const char *)glGetStringi(GL_EXTENSIONS, i),
                    "GL_EXT_multi_draw_indirect") == 0)
      mdi_ext = true;
  GLint major = 0, minor = 0;
  glGetIntegerv(GL_MAJOR_VERSION, &major);
  glGetIntegerv(GL_MINOR_VERSION, &minor);
  if ((mode == "indirect" || mode == "multi-indirect") &&
      (major < 3 || (major == 3 && minor < 1)))
    return 77;
  if (mode == "multi-indirect" && (!mdi_ext || !mdi))
    return 77;
  GLuint p = program(-1);
  glUseProgram(p);
  GLuint tex = 0, fbo = 0;
  glGenTextures(1, &tex);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 64, 64, 0, GL_RGBA, GL_UNSIGNED_BYTE,
               nullptr);
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                         tex, 0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
    return 9;
  glViewport(0, 0, 1, 1);
  std::array<GLint, 64> first{};
  std::array<GLsizei, 64> count{};
  count.fill(3);
  GLuint indirect_buffer = 0;
  if (mode == "indirect" || mode == "multi-indirect") {
    std::array<std::array<GLuint, 4>, 64> commands{};
    for (auto &cmd : commands)
      cmd = {3, 1, 0, 0};
    glGenBuffers(1, &indirect_buffer);
    glBindBuffer(GL_DRAW_INDIRECT_BUFFER, indirect_buffer);
    glBufferData(GL_DRAW_INDIRECT_BUFFER, sizeof(commands), commands.data(),
                 GL_STATIC_DRAW);
  }
  auto step = [&] {
    if (mode == "multi")
      multi(GL_TRIANGLES, first.data(), count.data(), 64);
    else if (mode == "multi-indirect")
      mdi(GL_TRIANGLES, nullptr, 64, 0);
    else if (mode == "indirect")
      for (std::uintptr_t i = 0; i < 64; ++i)
        glDrawArraysIndirect(GL_TRIANGLES, reinterpret_cast<const void *>(
                                               i * 4 * sizeof(GLuint)));
    else if (mode == "single")
      for (int i = 0; i < 64; ++i)
        glDrawArrays(GL_TRIANGLES, 0, 3);
    else {
      for (int i = 0; i < 64; ++i) {
        if (mode == "repeat")
          glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                 GL_TEXTURE_2D, tex, 0);
        glDrawArrays(GL_TRIANGLES, 0, 3);
      }
    }
  };
  for (int i = 0; i < 16; ++i)
    step();
  glFinish();
  auto t = std::chrono::steady_clock::now();
  auto cpu = std::clock();
  for (int i = 0; i < 128; ++i)
    step();
  glFinish();
  auto ce = std::clock();
  auto end = std::chrono::steady_clock::now();
  if (!pixel(0))
    return 10;
  printf("mode=%s draws=8192 wall_ms=%.3f cpu_ms=%.3f pixel=ok\n", argv[1],
         std::chrono::duration<double, std::milli>(end - t).count(),
         1000.0 * (ce - cpu) / CLOCKS_PER_SEC);
}
