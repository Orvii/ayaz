#ifndef MOCKTAIL_GRAPHICS_GLES_FRAMEBUFFER_DETACH_H_
#define MOCKTAIL_GRAPHICS_GLES_FRAMEBUFFER_DETACH_H_

#include <GLES3/gl3.h>

namespace mocktail::graphics {

// No shadow attachment IDs: query the actual current framebuffer. Restrict
// the shortcut to valid core ES3 zero-object detaches. Nonzero attachments,
// default framebuffer, combined depth/stencil and unusual arguments go to GL.
struct GlesFramebufferDetach {
  using IsCurrent = bool (*)();
  PFNGLGETINTEGERVPROC get = nullptr;
  PFNGLGETFRAMEBUFFERATTACHMENTPARAMETERIVPROC query = nullptr;
  PFNGLFRAMEBUFFERTEXTURE2DPROC texture = nullptr;
  PFNGLFRAMEBUFFERRENDERBUFFERPROC renderbuffer = nullptr;
  IsCurrent current = nullptr;

  bool Empty(GLenum target, GLenum attachment) const {
    GLenum binding;
    switch (target) {
      case GL_FRAMEBUFFER:
      case GL_DRAW_FRAMEBUFFER:
        binding = GL_DRAW_FRAMEBUFFER_BINDING;
        break;
      case GL_READ_FRAMEBUFFER:
        binding = GL_READ_FRAMEBUFFER_BINDING;
        break;
      default:
        return false;
    }
    // ES3 guarantees at least four color attachments.
    if (!(attachment >= GL_COLOR_ATTACHMENT0 &&
          attachment <= GL_COLOR_ATTACHMENT3) &&
        attachment != GL_DEPTH_ATTACHMENT &&
        attachment != GL_STENCIL_ATTACHMENT)
      return false;
    if (!get || !query || !current || !current()) return false;
    GLint framebuffer = 0;
    get(binding, &framebuffer);
    if (!framebuffer) return false;
    GLint type = -1;
    query(target, attachment, GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
    return type == GL_NONE;
  }

  void Texture(GLenum target, GLenum attachment, GLenum textarget,
               GLuint name, GLint level) const {
    if (name != 0 || level != 0 || textarget != GL_TEXTURE_2D ||
        !Empty(target, attachment))
      texture(target, attachment, textarget, name, level);
  }

  void Renderbuffer(GLenum target, GLenum attachment, GLenum rbtarget,
                    GLuint name) const {
    if (name != 0 || rbtarget != GL_RENDERBUFFER || !Empty(target, attachment))
      renderbuffer(target, attachment, rbtarget, name);
  }
};

}  // namespace mocktail::graphics
#endif
