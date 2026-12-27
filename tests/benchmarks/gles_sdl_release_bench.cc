// Tests the same SDL context attribute path used by the desktop runtime.
#include "gles_release_policy.h"
#include <GLES3/gl3.h>

#include <chrono>
#include <cstdio>
#include <ctime>
#include <string_view>

namespace {
struct Window {
  SDL_Window* window = nullptr;
  SDL_GLContext context = nullptr;
  ~Window() {
    if (context) SDL_GL_DestroyContext(context);
    if (window) SDL_DestroyWindow(window);
    SDL_Quit();
  }
};
}  // namespace

int main(int argc, char** argv) {
  if (argc != 2 || (std::string_view(argv[1]) != "flush" &&
                    std::string_view(argv[1]) != "none")) return 2;
  const bool none = std::string_view(argv[1]) == "none";
  if (!SDL_Init(SDL_INIT_VIDEO)) return 3;
  Window w;
  SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 2);
  w.window = SDL_CreateWindow("release benchmark", 32, 32,
                               SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!w.window) return 4;
  w.context = mocktail::graphics::CreateGlesReleaseContext(w.window, none);
  if (!w.context) return 5;
  if (!SDL_GL_ExtensionSupported("GL_KHR_context_flush_control")) return 77;
#define GL(name) reinterpret_cast<decltype(&gl##name)>(SDL_GL_GetProcAddress("gl" #name))
  auto get = GL(GetIntegerv);
  auto error = GL(GetError);
  auto str = GL(GetString);
  auto clear_color = GL(ClearColor);
  auto clear = GL(Clear);
  auto finish = GL(Finish);
  auto read = GL(ReadPixels);
  if (!get || !error || !str || !clear_color || !clear || !finish || !read) return 6;
  GLint behavior = -1;
  get(0x82FB, &behavior);
  if (error() != GL_NO_ERROR || behavior != (none ? 0 : 0x82FC)) return 77;
  std::printf("mode=%s renderer=%s version=%s release=0x%x\n", argv[1],
              reinterpret_cast<const char*>(str(GL_RENDERER)),
              reinterpret_cast<const char*>(str(GL_VERSION)), behavior);
  auto step = [&](int i) {
    clear_color((i & 1) ? 1.0f : 0.0f, (i & 1) ? 0.0f : 1.0f, 0, 1);
    clear(GL_COLOR_BUFFER_BIT);
    return SDL_GL_MakeCurrent(w.window, nullptr) &&
           SDL_GL_MakeCurrent(w.window, w.context);
  };
  for (int i = 0; i < 32; ++i) if (!step(i)) return 7;
  finish();
  const auto start = std::chrono::steady_clock::now();
  const auto cpu = std::clock();
  for (int i = 0; i < 1000; ++i) if (!step(i)) return 8;
  finish();
  const auto cpu_end = std::clock();
  const auto end = std::chrono::steady_clock::now();
  GLubyte pixel[4]{};
  read(0, 0, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  if (error() != GL_NO_ERROR || pixel[0] != 255 ||
      pixel[1] != 0 || pixel[2] != 0 || pixel[3] != 255) return 9;
  std::printf("pairs=1000 wall_us=%.3f cpu_us=%.3f pixel=ok\n",
              std::chrono::duration<double, std::micro>(end-start).count(),
              1e6 * (cpu_end-cpu) / CLOCKS_PER_SEC);
#undef GL
}
