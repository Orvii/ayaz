#ifndef MOCKTAIL_GRAPHICS_GLES_RELEASE_POLICY_H_
#define MOCKTAIL_GRAPHICS_GLES_RELEASE_POLICY_H_

#include <SDL3/SDL.h>

#include <cstdio>
#include <string_view>

namespace mocktail::graphics {

inline bool HasEglExtension(const char* extensions, std::string_view name) {
  std::string_view rest = extensions ? extensions : "";
  while (!rest.empty()) {
    const auto end = rest.find(' ');
    if (rest.substr(0, end) == name) return true;
    if (end == std::string_view::npos) break;
    rest.remove_prefix(end + 1);
  }
  return false;
}

namespace detail {
inline SDL_EGLint* SDLCALL NoReleaseFlushAttributes(
    void* userdata, SDL_EGLDisplay display, SDL_EGLConfig) {
  auto& appended = *static_cast<bool*>(userdata);
  using Query = const char* (*)(SDL_EGLDisplay, int);
  auto query = reinterpret_cast<Query>(SDL_EGL_GetProcAddress("eglQueryString"));
  constexpr SDL_EGLint kExtensions = 0x3055;
  constexpr SDL_EGLint kNone = 0x3038;
  constexpr SDL_EGLint kReleaseBehavior = 0x2097;
  constexpr SDL_EGLint kReleaseNone = 0;
  appended = query && HasEglExtension(query(display, kExtensions),
                                     "EGL_KHR_context_flush_control");
  auto* attrs = static_cast<SDL_EGLint*>(
      SDL_malloc(sizeof(SDL_EGLint) * (appended ? 3 : 1)));
  if (!attrs) return nullptr;
  if (appended) {
    attrs[0] = kReleaseBehavior;
    attrs[1] = kReleaseNone;
    attrs[2] = kNone;
  } else {
    attrs[0] = kNone;
  }
  return attrs;
}
}  // namespace detail

// Only the native desktop caller may install this temporary SDL callback.
// Never replace ANGLE's platform callback or change XR context semantics.
// The caller is still negotiating the context, before any guest GL work.
inline SDL_GLContext CreateGlesReleaseContext(SDL_Window* window, bool no_flush) {
  if (!no_flush) return SDL_GL_CreateContext(window);
  bool appended = false;
  SDL_EGL_SetAttributeCallbacks(nullptr, nullptr,
                               detail::NoReleaseFlushAttributes, &appended);
  auto context = SDL_GL_CreateContext(window);
  SDL_EGL_SetAttributeCallbacks(nullptr, nullptr, nullptr, nullptr);
  if (context && !appended) {
    std::fprintf(stderr, "  [gles] release flush control unavailable; using default\n");
    return context;
  }
  if (context && SDL_GL_ExtensionSupported("GL_KHR_context_flush_control")) {
    using GetInteger = void (*)(unsigned int, int*);
    const auto get = reinterpret_cast<GetInteger>(
        SDL_GL_GetProcAddress("glGetIntegerv"));
    int behavior = -1;
    if (get) get(0x82FB /* GL_CONTEXT_RELEASE_BEHAVIOR */, &behavior);
    if (behavior == 0) {
      std::fprintf(stderr, "  [gles] release behavior=none (verified)\n");
      return context;
    }
  }
  if (context && !SDL_GL_DestroyContext(context)) {
    std::fprintf(stderr, "  [gles] failed to destroy unverified context\n");
    return nullptr;
  }
  std::fprintf(stderr, "  [gles] retrying with default release flush\n");
  return SDL_GL_CreateContext(window);
}

}  // namespace mocktail::graphics
#endif
