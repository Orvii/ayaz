#ifndef MOCKTAIL_GRAPHICS_GLES_CONTEXT_POLICY_H_
#define MOCKTAIL_GRAPHICS_GLES_CONTEXT_POLICY_H_

#include <string_view>

namespace mocktail::graphics {

// Desktop GLES requests the newest supported version by default. Preserve
// the existing context request for XR and legacy GLES2 research.
inline bool PreferNewestGles(const char* vr, bool legacy_gles2_research) {
  return !(vr && std::string_view(vr) == "1") && !legacy_gles2_research;
}

// Explicit library injection may be ANGLE even when the backend name says
// OpenGL. Do not infer the driver from a path or filename.
inline bool UseNativeDesktopGlesDefaults(bool newest, bool angle,
                                        const char* egl, const char* gles) {
  return newest && !angle && !(egl && *egl) && !(gles && *gles);
}

// Keep the existing ES3.0 request as the final attempt, without pretending
// that a requested version is the version the driver actually grants.
template <typename Attempt>
auto CreateGlesContext(bool newest, Attempt attempt) {
  if (newest) {
    if (auto context = attempt(2)) return context;
    if (auto context = attempt(1)) return context;
  }
  return attempt(0);
}

}  // namespace mocktail::graphics
#endif
