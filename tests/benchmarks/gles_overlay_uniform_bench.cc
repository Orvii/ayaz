#include <GLES3/gl3.h>
#include <SDL3/SDL.h>

#include <array>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>

#include "mocktail/graphics/gles_text_overlay_compositor.h"
using namespace mocktail::graphics;
MocktailTextOverlayFrameInfo frame;
std::array<unsigned char, 64 * 64 * 4> pixels{};
bool Query(MocktailTextOverlayFrameInfo* f) {
  *f = frame;
  return true;
}
bool Copy(std::uint64_t r, void* p, std::size_t n) {
  if (r != frame.revision || n != pixels.size()) return false;
  std::memcpy(p, pixels.data(), n);
  return true;
}
int main() {
  if (!SDL_Init(SDL_INIT_VIDEO)) return 2;
  SDL_SetHint(SDL_HINT_VIDEO_FORCE_EGL, "1");
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3);
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
  auto* w = SDL_CreateWindow("offscreen", 256, 192,
                             SDL_WINDOW_OPENGL | SDL_WINDOW_HIDDEN);
  if (!w) return 3;
  auto c = SDL_GL_CreateContext(w);
  if (!c || !SDL_GL_MakeCurrent(w, c)) return 4;
  auto get = reinterpret_cast<decltype(&glGetString)>(
      SDL_GL_GetProcAddress("glGetString"));
  auto finish =
      reinterpret_cast<decltype(&glFinish)>(SDL_GL_GetProcAddress("glFinish"));
  auto err = reinterpret_cast<decltype(&glGetError)>(
      SDL_GL_GetProcAddress("glGetError"));
  auto read = reinterpret_cast<decltype(&glReadPixels)>(
      SDL_GL_GetProcAddress("glReadPixels"));
  auto clear =
      reinterpret_cast<decltype(&glClear)>(SDL_GL_GetProcAddress("glClear"));
  auto clearColor = reinterpret_cast<decltype(&glClearColor)>(
      SDL_GL_GetProcAddress("glClearColor"));
  auto renderer = reinterpret_cast<const char*>(get(GL_RENDERER));
  std::printf("renderer=%s\n", renderer ? renderer : "unknown");
  std::fflush(stdout);
  if (!renderer ||
      std::string_view(renderer).find("HSW GT1") == std::string_view::npos)
    return 5;
  frame.visible = 1;
  frame.revision = 1;
  frame.width = 64;
  frame.height = 64;
  frame.coordinate_width = 256;
  frame.coordinate_height = 192;
  frame.row_bytes = 256;
  frame.rgba_bytes = pixels.size();
  for (std::size_t i = 0; i < pixels.size(); i += 4) {
    pixels[i] = 255;
    pixels[i + 1] = 0;
    pixels[i + 2] = 0;
    pixels[i + 3] = 255;
  }
  {
    GlesTextOverlayCompositor overlay({nullptr, Query, Copy});
    // A move without a new texture revision must invalidate the bounds, not
    // the texture. Check the old and new locations after every draw.
    clearColor(0, 0, 0, 1);
    for (int x : {0, 80, 80, 0}) {
      frame.x = x;
      clear(GL_COLOR_BUFFER_BIT);
      if (!overlay.Draw(w)) return 8;
      std::array<unsigned char, 4> a{}, b{};
      read(16, 176, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, a.data());
      read(96, 176, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, b.data());
      if (a[0] != (x == 0 ? 255 : 0) || b[0] != (x == 80 ? 255 : 0) ||
          a[1] != 0 || b[1] != 0 || a[2] != 0 || b[2] != 0 ||
          err() != GL_NO_ERROR)
        return 9;
    }
    frame.x = 0;
    for (int i = 0; i < 32; ++i)
      if (!overlay.Draw(w)) return 6;
    finish();
    for (bool changed : {false, true}) {
      auto start = std::chrono::steady_clock::now();
      auto cpu = std::clock();
      for (int i = 0; i < 1000; ++i) {
        if (changed) ++frame.revision;
        if (!overlay.Draw(w)) return 7;
      }
      finish();
      auto end = std::chrono::steady_clock::now();
      const auto error = err();
      std::printf(
          "changed=%d n=1000 elapsed_ms=%.3f cpu_ms=%.3f gl_error=%u\n",
          changed,
          std::chrono::duration<double, std::milli>(end - start).count(),
          1000.0 * (std::clock() - cpu) / CLOCKS_PER_SEC, error);
      if (error != GL_NO_ERROR) return 10;
    }
  }
  SDL_GL_DestroyContext(c);
  SDL_DestroyWindow(w);
  SDL_Quit();
}
