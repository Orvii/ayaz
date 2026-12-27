// Synthetic native GLES buffer streaming fixture; no guest data.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>
#include <vector>

namespace {
struct Context {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLSurface surface = EGL_NO_SURFACE;
  EGLContext context = EGL_NO_CONTEXT;
  bool Init() {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display, nullptr, nullptr) ||
        !eglBindAPI(EGL_OPENGL_ES_API))
      return false;
    const EGLint attrs[] = {EGL_SURFACE_TYPE,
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
    EGLConfig config;
    EGLint count = 0;
    if (!eglChooseConfig(display, attrs, &config, 1, &count) || !count)
      return false;
    const EGLint size[] = {EGL_WIDTH, 64, EGL_HEIGHT, 64, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, size);
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, version);
    return surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT &&
           eglMakeCurrent(display, surface, surface, context);
  }
  ~Context() {
    if (display == EGL_NO_DISPLAY) return;
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display, surface);
    eglTerminate(display);
  }
};

GLuint Compile(GLenum type, const char* source) {
  const GLuint shader = glCreateShader(type);
  glShaderSource(shader, 1, &source, nullptr);
  glCompileShader(shader);
  GLint ok = 0;
  glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[512]{};
    glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
    std::fprintf(stderr, "%s\n", log);
    glDeleteShader(shader);
    return 0;
  }
  return shader;
}
struct Vertex {
  GLfloat x, y, r, g, b;
};
constexpr int kTiles = 64;
constexpr int kFrames = 32;
constexpr int kWarmup = 4;

int Color(int tile, int phase) { return (tile + phase * 3) % 8; }

bool CheckPixels(int phase) {
  std::array<GLubyte, 64 * 64 * 4> pixels{};
  glReadPixels(0, 0, 64, 64, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
  if (glGetError() != GL_NO_ERROR) return false;
  for (int y = 0; y < 64; ++y) {
    for (int x = 0; x < 64; ++x) {
      const int c = Color((y / 8) * 8 + x / 8, phase);
      const auto* p = pixels.data() + (y * 64 + x) * 4;
      if (p[0] != ((c & 1) ? 255 : 0) || p[1] != ((c & 2) ? 255 : 0) ||
          p[2] != ((c & 4) ? 255 : 0) || p[3] != 255)
        return false;
    }
  }
  return true;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const std::string_view mode = argv[1], size = argv[2];
  if (mode != "subdata" && mode != "replace" && mode != "map") return 2;
  if (size != "small" && size != "large") return 2;
  const int vertices = size == "small" ? 64 : 512;
  const GLsizeiptr bytes = vertices * sizeof(Vertex);
  Context egl;
  if (!egl.Init()) return 3;
  std::printf("renderer=%s version=%s\n", glGetString(GL_RENDERER),
              glGetString(GL_VERSION));
  const GLuint vs = Compile(
      GL_VERTEX_SHADER,
      "#version 300 es\nlayout(location=0) in vec2 pos;"
      "layout(location=1) in vec3 color;out vec3 rgb;"
      "void main(){gl_Position=vec4(pos,0,1);gl_PointSize=1.;rgb=color;}");
  const GLuint fs =
      Compile(GL_FRAGMENT_SHADER,
              "#version 300 es\nprecision highp float;in vec3 rgb;out vec4 c;"
              "void main(){c=vec4(rgb,1);}");
  if (!vs || !fs) return 4;
  const GLuint program = glCreateProgram();
  glAttachShader(program, vs);
  glAttachShader(program, fs);
  glLinkProgram(program);
  GLint linked = 0;
  glGetProgramiv(program, GL_LINK_STATUS, &linked);
  if (!linked) return 5;
  glUseProgram(program);
  glDeleteShader(vs);
  glDeleteShader(fs);
  GLuint vao = 0, buffer = 0;
  glGenVertexArrays(1, &vao);
  glBindVertexArray(vao);
  glGenBuffers(1, &buffer);
  glBindBuffer(GL_ARRAY_BUFFER, buffer);
  glBufferData(GL_ARRAY_BUFFER, bytes, nullptr, GL_STREAM_DRAW);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(Vertex), nullptr);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, sizeof(Vertex),
                        reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
  glEnableVertexAttribArray(0);
  glEnableVertexAttribArray(1);
  glViewport(0, 0, 64, 64);
  glDisable(GL_DITHER);
  glClearColor(0, 0, 0, 0);
  if (glGetError() != GL_NO_ERROR) return 6;

  // All vertices and both alternating color sets are prepared before timing.
  std::vector<Vertex> data(2 * kTiles * vertices);
  for (int phase = 0; phase < 2; ++phase) {
    for (int tile = 0; tile < kTiles; ++tile) {
      const int color = Color(tile, phase);
      for (int i = 0; i < vertices; ++i) {
        const int x = (tile % 8) * 8 + i % 8;
        const int y = (tile / 8) * 8 + (i / 8) % 8;
        data[(phase * kTiles + tile) * vertices + i] = {
            (x + 0.5f) / 32.f - 1.f, (y + 0.5f) / 32.f - 1.f,
            float(bool(color & 1)), float(bool(color & 2)),
            float(bool(color & 4))};
      }
    }
  }
  double wall_ms = 0, cpu_ms = 0;
  for (int frame = 0; frame < kWarmup + kFrames; ++frame) {
    const int phase = frame % 2;
    const auto start = std::chrono::steady_clock::now();
    const auto cpu = std::clock();
    glClear(GL_COLOR_BUFFER_BIT);
    for (int tile = 0; tile < kTiles; ++tile) {
      const auto* input = data.data() + (phase * kTiles + tile) * vertices;
      if (mode == "subdata") {
        glBufferSubData(GL_ARRAY_BUFFER, 0, bytes, input);
      } else if (mode == "replace") {
        glBufferData(GL_ARRAY_BUFFER, bytes, input, GL_STREAM_DRAW);
      } else {
        void* ptr =
            glMapBufferRange(GL_ARRAY_BUFFER, 0, bytes,
                             GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT);
        if (!ptr) return 7;
        std::memcpy(ptr, input, bytes);
        if (glUnmapBuffer(GL_ARRAY_BUFFER) != GL_TRUE) return 8;
      }
      glDrawArrays(GL_POINTS, 0, vertices);
    }
    glFinish();
    const auto cpu_end = std::clock();
    const auto end = std::chrono::steady_clock::now();
    if (glGetError() != GL_NO_ERROR || !CheckPixels(phase)) {
      std::fprintf(stderr, "frame %d failed\n", frame);
      return 9;
    }
    if (frame >= kWarmup) {
      wall_ms += std::chrono::duration<double, std::milli>(end - start).count();
      cpu_ms += 1000.0 * (cpu_end - cpu) / CLOCKS_PER_SEC;
    }
  }
  std::printf(
      "mode=%s size=%s bytes=%td frames=%d draws=%d wall_ms=%.3f "
      "cpu_ms=%.3f pixels=ok gl_error=0\n",
      argv[1], argv[2], bytes, kFrames, kFrames * kTiles, wall_ms, cpu_ms);
  glDeleteBuffers(1, &buffer);
  glDeleteVertexArrays(1, &vao);
  glDeleteProgram(program);
  return glGetError() == GL_NO_ERROR ? 0 : 10;
}
