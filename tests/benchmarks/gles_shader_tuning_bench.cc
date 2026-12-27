// Synthetic driver-owned GLES workload. Never captures guest commands or
// shaders. Run outside gameplay, with a fresh temporary cache for cold/warm
// shader trials.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <string_view>
struct Egl {
  EGLDisplay d = EGL_NO_DISPLAY;
  EGLSurface s = EGL_NO_SURFACE;
  EGLContext c = EGL_NO_CONTEXT;
  ~Egl() {
    if (d != EGL_NO_DISPLAY) {
      eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
      if (c != EGL_NO_CONTEXT) eglDestroyContext(d, c);
      if (s != EGL_NO_SURFACE) eglDestroySurface(d, s);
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
    if (!eglChooseConfig(d, a, &cfg, 1, &n) || !n) return false;
    EGLint p[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    s = eglCreatePbufferSurface(d, cfg, p);
    EGLint ca[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ca);
    return s != EGL_NO_SURFACE && c != EGL_NO_CONTEXT &&
           eglMakeCurrent(d, s, s, c);
  }
};
GLuint shader(GLenum kind, const char* src) {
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
  auto vs = shader(GL_VERTEX_SHADER,
                   "#version 300 es\nvoid main(){vec2 "
                   "p[3]=vec2[3](vec2(-1,-1),vec2(3,-1),vec2(-1,3))"
                   ";gl_Position=vec4(p[gl_VertexID%3],0,1);}");
  std::string f =
      "#version 300 es\nprecision highp float;out vec4 c;void "
      "main(){c=vec4(1,0,0,1);";
  if (variant >= 0) {
    f += "float x=gl_FragCoord.x;";
    for (int j = 0; j < 64; ++j)
      f += "x=sin(x*" + std::to_string(1.01 + (j + variant) * .001) +
           ")+cos(x);";
    f +=
        "c.g=float(" + std::to_string(variant) + ")/255.0;c.b=step(10000.0,x);";
  }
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
  if (!ok) exit(7);
  return pr;
}
bool pixel(int green) {
  GLubyte rgba[4]{};
  glReadPixels(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  return rgba[0] == 255 && rgba[1] == green && rgba[2] == 0 && rgba[3] == 255 &&
         glGetError() == GL_NO_ERROR;
}
int main(int argc, char** argv) {
  if (argc != 2) return 2;
  const std::string_view mode = argv[1];
  if (mode != "default" && mode != "0" && mode != "1" && mode != "2") return 2;
  Egl e;
  if (!e.init()) return 3;
  printf("renderer=%s version=%s\n", glGetString(GL_RENDERER),
         glGetString(GL_VERSION));
  GLint extension_count = 0;
  glGetIntegerv(GL_NUM_EXTENSIONS, &extension_count);
  bool parallel = false;
  for (int i = 0; i < extension_count; ++i)
    if (std::strcmp((const char*)glGetStringi(GL_EXTENSIONS, i),
                    "GL_KHR_parallel_shader_compile") == 0)
      parallel = true;
  if (!parallel) return 77;
  using Hint = void(GL_APIENTRY*)(GLuint);
  auto hint = reinterpret_cast<Hint>(
      eglGetProcAddress("glMaxShaderCompilerThreadsKHR"));
  if (!hint) return 77;
  if (std::string_view(argv[1]) != "default")
    hint(static_cast<GLuint>(std::strtoul(argv[1], nullptr, 10)));
  GLint threads = 0;
  glGetIntegerv(0x91B0, &threads);
  if (glGetError() != GL_NO_ERROR) return 11;
  printf("compiler_hint=%d\n", threads);
  GLuint vao = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  {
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
    if (!pixel(63)) return 8;
    printf("shader programs=64 wall_ms=%.3f cpu_ms=%.3f pixel=ok\n",
           std::chrono::duration<double, std::milli>(end - t).count(),
           1000.0 * (ce - cpu) / CLOCKS_PER_SEC);
    return 0;
  }
}
