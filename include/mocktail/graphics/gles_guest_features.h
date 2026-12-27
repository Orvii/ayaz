#ifndef MOCKTAIL_GRAPHICS_GLES_GUEST_FEATURES_H_
#define MOCKTAIL_GRAPHICS_GLES_GUEST_FEATURES_H_

#include <initializer_list>

namespace mocktail::graphics {

// Snapshot while the native GLES context is current. A non-null resolver
// result alone is not proof that a driver supports a GL extension.
struct GlesGuestFeatures {
  int major = 0;
  int minor = 0;
  int binary_formats = 0;
  bool multi_draw = false;
  bool multi_draw_indirect = false;
  bool oes_program_binary = false;
  bool parallel_shader_compile = false;
};

template <class Resolve, class Register>
void RegisterGlesGuestFeatures(const GlesGuestFeatures& features,
                               Resolve resolve, Register publish) {
  const auto add = [&](const char* name) {
    if (void* address = resolve(name)) publish(name, address);
  };
  if (features.major < 3) return;
  if (features.binary_formats > 0) {
    add("glGetProgramBinary");
    add("glProgramBinary");
    add("glProgramParameteri");
    if (features.oes_program_binary) {
      add("glGetProgramBinaryOES");
      add("glProgramBinaryOES");
    }
  }
  if (features.multi_draw) {
    add("glMultiDrawArraysEXT");
    add("glMultiDrawElementsEXT");
  }
  if (features.major > 3 || features.minor >= 1) {
    add("glDrawArraysIndirect");
    add("glDrawElementsIndirect");
    if (features.multi_draw_indirect) {
      add("glMultiDrawArraysIndirectEXT");
      add("glMultiDrawElementsIndirectEXT");
    }
  }
}

// Publish the native framebuffer lifecycle and shader compiler operations
// used by ES3 applications, including optional nonblocking compilation.
// No shadow state, queued draws or replacement shader binaries are introduced.
template <class Resolve, class Register>
void RegisterGlesGuestRenderFeatures(const GlesGuestFeatures& features,
                                     Resolve resolve, Register publish) {
  if (features.major < 3) return;
  const auto add = [&](const char* name) {
    if (void* address = resolve(name)) publish(name, address);
  };
  for (const char* name : {
           "glFramebufferTextureLayer", "glGetFramebufferAttachmentParameteriv",
           "glBlitFramebuffer", "glInvalidateFramebuffer",
           "glInvalidateSubFramebuffer", "glRenderbufferStorageMultisample",
           "glTexStorage2D", "glTexStorage3D"})
    add(name);
  if (features.major > 3 || features.minor >= 1) {
    add("glFramebufferParameteri");
    add("glGetFramebufferParameteriv");
  }
  if (features.major > 3 || features.minor >= 2)
    add("glFramebufferTexture");
  if (features.parallel_shader_compile)
    add("glMaxShaderCompilerThreadsKHR");
}

}  // namespace mocktail::graphics
#endif
