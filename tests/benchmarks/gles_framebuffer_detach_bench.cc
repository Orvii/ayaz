// Native GLES framebuffer detach regression and isolated performance trial.
#include "gles_framebuffer_detach_trial.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string_view>
using mocktail::graphics::GlesFramebufferDetach;
namespace {
EGLContext expected = EGL_NO_CONTEXT;
bool Current() { return eglGetCurrentContext() == expected; }
struct Egl {
  EGLDisplay display = EGL_NO_DISPLAY;
  EGLSurface surface = EGL_NO_SURFACE;
  EGLContext context = EGL_NO_CONTEXT;
  bool Init() {
    display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (!eglInitialize(display, nullptr, nullptr) || !eglBindAPI(EGL_OPENGL_ES_API)) return false;
    EGLint attributes[] = {EGL_SURFACE_TYPE,EGL_PBUFFER_BIT,EGL_RENDERABLE_TYPE,EGL_OPENGL_ES3_BIT_KHR,EGL_RED_SIZE,8,EGL_GREEN_SIZE,8,EGL_BLUE_SIZE,8,EGL_ALPHA_SIZE,8,EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    if (!eglChooseConfig(display, attributes, &config, 1, &count) || !count) return false;
    EGLint pbuffer[] = {EGL_WIDTH,64,EGL_HEIGHT,64,EGL_NONE};
    surface = eglCreatePbufferSurface(display, config, pbuffer);
    EGLint context_attrs[] = {EGL_CONTEXT_CLIENT_VERSION,3,EGL_NONE};
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attrs);
    return surface != EGL_NO_SURFACE && context != EGL_NO_CONTEXT &&
        eglMakeCurrent(display,surface,surface,context);
  }
  ~Egl() {
    if (display == EGL_NO_DISPLAY) return;
    eglMakeCurrent(display,EGL_NO_SURFACE,EGL_NO_SURFACE,EGL_NO_CONTEXT);
    if (context != EGL_NO_CONTEXT) eglDestroyContext(display,context);
    if (surface != EGL_NO_SURFACE) eglDestroySurface(display,surface);
    eglTerminate(display);
  }
};
}
int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const bool candidate = std::string_view(argv[1]) == "after";
  const std::string_view workload = argv[2];
  if ((!candidate && std::string_view(argv[1]) != "before") ||
      (workload != "empty" && workload != "mixed")) return 2;
  Egl egl;
  if (!egl.Init()) return 3;
  expected = egl.context;
  GlesFramebufferDetach hooks{glGetIntegerv,glGetFramebufferAttachmentParameteriv,
                            glFramebufferTexture2D,glFramebufferRenderbuffer,Current};
  auto tex = [&](GLenum target, GLenum attachment, GLenum type, GLuint name, GLint level) {
    if (candidate) hooks.Texture(target, attachment, type, name, level);
    else glFramebufferTexture2D(target,attachment,type,name,level);
  };
  auto rb = [&](GLenum target, GLenum attachment, GLenum type, GLuint name) {
    if (candidate) hooks.Renderbuffer(target,attachment,type,name);
    else glFramebufferRenderbuffer(target,attachment,type,name);
  };
  GLuint fbo[2]{}, texture=0, renderbuffer=0;
  glGenFramebuffers(2,fbo);
  glGenTextures(1,&texture);
  glBindTexture(GL_TEXTURE_2D,texture);
  glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,64,64,0,GL_RGBA,GL_UNSIGNED_BYTE,nullptr);
  glGenRenderbuffers(1,&renderbuffer);
  glBindRenderbuffer(GL_RENDERBUFFER,renderbuffer);
  glRenderbufferStorage(GL_RENDERBUFFER,GL_RGBA8,64,64);
  auto type = [](GLenum target, GLenum attachment) {
    GLint result=-1;
    glGetFramebufferAttachmentParameteriv(target,attachment,GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE,&result);
    return result;
  };
  glBindFramebuffer(GL_FRAMEBUFFER,0);
  tex(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
  if (glGetError()!=GL_INVALID_OPERATION) return 4;
  rb(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_RENDERBUFFER,0);
  if (glGetError()!=GL_INVALID_OPERATION) return 5;
  glBindFramebuffer(GL_FRAMEBUFFER,fbo[0]);
  tex(0,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,0,0);
  if (glGetError()!=GL_INVALID_ENUM) return 6;
  rb(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,0,0);
  if (glGetError()!=GL_INVALID_ENUM) return 7;
  // Out-of-band mutations and different draw/read bindings are observed.
  glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,texture,0);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER,fbo[1]);
  glFramebufferRenderbuffer(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_RENDERBUFFER,renderbuffer);
  tex(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,0,0);
  if (type(GL_READ_FRAMEBUFFER,GL_COLOR_ATTACHMENT1)!=GL_NONE ||
      type(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT1)!=GL_RENDERBUFFER) return 8;
  rb(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_RENDERBUFFER,0);
  if (type(GL_DRAW_FRAMEBUFFER,GL_COLOR_ATTACHMENT1)!=GL_NONE) return 9;
  glBindFramebuffer(GL_FRAMEBUFFER,fbo[0]);
  glFramebufferTexture2D(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT0,GL_TEXTURE_2D,texture,0);
  if (glCheckFramebufferStatus(GL_FRAMEBUFFER)!=GL_FRAMEBUFFER_COMPLETE) return 10;
  // Preserve an already pending GL error.
  glBindFramebuffer(0,0);
  tex(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,0,0);
  if (glGetError()!=GL_INVALID_ENUM || glGetError()!=GL_NO_ERROR) return 11;
  const auto step = [&] {
    if (workload=="mixed") glFramebufferRenderbuffer(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_RENDERBUFFER,renderbuffer);
    tex(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_TEXTURE_2D,0,0);
    rb(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1,GL_RENDERBUFFER,0);
    glClearColor(1,0,0,1);
    glClear(GL_COLOR_BUFFER_BIT);
  };
  for(int i=0;i<128;++i)step();
  glFinish();
  constexpr int count=8192;
  const auto start=std::chrono::steady_clock::now();
  const auto cpu=std::clock();
  for(int i=0;i<count;++i)step();
  glFinish();
  const auto ce=std::clock();
  const auto end=std::chrono::steady_clock::now();
  GLubyte rgba[4]{};
  glReadPixels(0,0,1,1,GL_RGBA,GL_UNSIGNED_BYTE,rgba);
  if (rgba[0]!=255 || rgba[1]!=0 || rgba[2]!=0 || rgba[3]!=255 ||
      type(GL_FRAMEBUFFER,GL_COLOR_ATTACHMENT1)!=GL_NONE || glGetError()!=GL_NO_ERROR) return 12;
  std::printf("mode=%s workload=%s renderer=%s version=%s iterations=%d wall_ms=%.3f cpu_ms=%.3f checks=ok\n",argv[1],argv[2],glGetString(GL_RENDERER),glGetString(GL_VERSION),count,std::chrono::duration<double,std::milli>(end-start).count(),1000.0*(ce-cpu)/CLOCKS_PER_SEC);
}
