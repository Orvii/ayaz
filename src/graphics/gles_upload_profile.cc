#include "gles_upload_profile.h"

#include <GLES3/gl3.h>
#include <atomic>
#include <cstring>
#include "gles_slow_call_trace.h"

#include "mocktail/graphics/gles_trace_session.h"

namespace mocktail::graphics {
namespace {

// A returned wrapper may remain in a guest dispatch table. Do not retarget it
// if SDL subsequently supplies a different function address.
template <typename Fn, typename Tag>
struct Hook {
  static inline std::atomic<Fn> original{nullptr};
  static void* Resolve(void* raw, Fn wrapper) {
    const auto next = reinterpret_cast<Fn>(raw);
    Fn expected = nullptr;
    if (!original.compare_exchange_strong(expected, next,
                                          std::memory_order_relaxed) &&
        expected != next)
      return raw;
    return reinterpret_cast<void*>(wrapper);
  }
  static Fn Get() { return original.load(std::memory_order_relaxed); }
};

struct ImageTag {};
struct SubImageTag {};
struct StorageTag {};
struct CompressedTag {};
struct CompressedSubTag {};
struct BufferTag {};
using Image = Hook<PFNGLTEXIMAGE2DPROC, ImageTag>;
using SubImage = Hook<PFNGLTEXSUBIMAGE2DPROC, SubImageTag>;
using Storage = Hook<PFNGLTEXSTORAGE2DPROC, StorageTag>;
using Compressed = Hook<PFNGLCOMPRESSEDTEXIMAGE2DPROC, CompressedTag>;
using CompressedSub = Hook<PFNGLCOMPRESSEDTEXSUBIMAGE2DPROC, CompressedSubTag>;
using Buffer = Hook<PFNGLBINDBUFFERPROC, BufferTag>;

// Detailed mode only. Slow-call slices keep the trace small even when
// the guest polls fences frequently. Never inspect pointers or object IDs.
template <typename Fn, typename Tag>
struct SlowCall;
template <typename R, typename... Args, typename Tag>
struct SlowCall<R (GL_APIENTRY *)(Args...), Tag> {
  using Fn = R (GL_APIENTRY *)(Args...);
  using Dispatch = Hook<Fn, Tag>;
  static R GL_APIENTRY Call(Args... args) {
    return TraceSlowGlesCall(ActiveGlesProfileTrace(), Tag::name_string,
                            Tag::category, TraceClockNanos,
                            [&] { return Dispatch::Get()(args...); });
  }
  static void* Resolve(void* raw) { return Dispatch::Resolve(raw, Call); }
};

#define SLOW_GLES_CALLS(F) \
  F(PFNGLCOMPILESHADERPROC, CompileShader, "gles shader") \
  F(PFNGLLINKPROGRAMPROC, LinkProgram, "gles shader") \
  F(PFNGLPROGRAMBINARYPROC, ProgramBinary, "gles shader") \
  F(PFNGLFINISHPROC, Finish, "gles sync") \
  F(PFNGLCLIENTWAITSYNCPROC, ClientWaitSync, "gles sync") \
  F(PFNGLREADPIXELSPROC, ReadPixels, "gles sync")
#define DECLARE_SLOW(type, name, group) \
  struct name##Tag { \
    static constexpr const char* name_string = "gl" #name; \
    static constexpr const char* category = group; \
  }; \
  using name##Slow = SlowCall<type, name##Tag>;
SLOW_GLES_CALLS(DECLARE_SLOW)
#undef DECLARE_SLOW

ChromeTraceWriter* TextureTrace(GLenum target) {
  return target == GL_TEXTURE_2D ? ActiveGlesProfileTrace() : nullptr;
}

void Dimensions(TraceScope& scope, GLsizei width, GLsizei height,
                GLint level, GLenum format) {
  scope.Arg("width", width);
  scope.Arg("height", height);
  scope.Arg("level", level);
  scope.Arg("format", format);
}

void GL_APIENTRY TraceImage(GLenum target, GLint level, GLint internalformat,
                           GLsizei width, GLsizei height, GLint border,
                           GLenum format, GLenum type, const void* pixels) {
  TraceScope scope(TextureTrace(target), "glTexImage2D", "gles texture");
  Dimensions(scope, width, height, level, internalformat);
  Image::Get()(target, level, internalformat, width, height, border,
               format, type, pixels);
}

void GL_APIENTRY TraceSubImage(GLenum target, GLint level, GLint x, GLint y,
                              GLsizei width, GLsizei height, GLenum format,
                              GLenum type, const void* pixels) {
  TraceScope scope(TextureTrace(target),
                   x || y ? "glTexSubImage2D offset" : "glTexSubImage2D",
                   "gles texture");
  Dimensions(scope, width, height, level, format);
  SubImage::Get()(target, level, x, y, width, height, format, type, pixels);
}

void GL_APIENTRY TraceStorage(GLenum target, GLsizei levels, GLenum format,
                             GLsizei width, GLsizei height) {
  TraceScope scope(TextureTrace(target), "glTexStorage2D", "gles texture");
  scope.Arg("width", width);
  scope.Arg("height", height);
  scope.Arg("levels", levels);
  scope.Arg("format", format);
  Storage::Get()(target, levels, format, width, height);
}

void GL_APIENTRY TraceCompressed(GLenum target, GLint level, GLenum format,
                                GLsizei width, GLsizei height, GLint border,
                                GLsizei bytes, const void* pixels) {
  TraceScope scope(TextureTrace(target), "glCompressedTexImage2D", "gles texture");
  Dimensions(scope, width, height, level, format);
  Compressed::Get()(target, level, format, width, height, border, bytes, pixels);
}

void GL_APIENTRY TraceCompressedSub(GLenum target, GLint level, GLint x,
                                   GLint y, GLsizei width, GLsizei height,
                                   GLenum format, GLsizei bytes,
                                   const void* pixels) {
  TraceScope scope(TextureTrace(target),
                   x || y ? "glCompressedTexSubImage2D offset"
                          : "glCompressedTexSubImage2D",
                   "gles texture");
  Dimensions(scope, width, height, level, format);
  CompressedSub::Get()(target, level, x, y, width, height, format, bytes, pixels);
}

void GL_APIENTRY TraceBuffer(GLenum target, GLuint buffer) {
  TraceScope scope(target == GL_PIXEL_UNPACK_BUFFER ? ActiveGlesProfileTrace() : nullptr,
                   "glBindBuffer pixel unpack", "gles texture");
  scope.Arg("bound", buffer != 0);
  Buffer::Get()(target, buffer);
}

}  // namespace

void* WrapGlesUploadProfile(const char* name, void* raw, bool enabled) {
  if (!enabled || !name || !raw) return raw;
  if (std::strcmp(name, "glTexImage2D") == 0)
    return Image::Resolve(raw, TraceImage);
  if (std::strcmp(name, "glTexSubImage2D") == 0)
    return SubImage::Resolve(raw, TraceSubImage);
  if (std::strcmp(name, "glTexStorage2D") == 0)
    return Storage::Resolve(raw, TraceStorage);
  if (std::strcmp(name, "glCompressedTexImage2D") == 0)
    return Compressed::Resolve(raw, TraceCompressed);
  if (std::strcmp(name, "glCompressedTexSubImage2D") == 0)
    return CompressedSub::Resolve(raw, TraceCompressedSub);
  if (std::strcmp(name, "glBindBuffer") == 0)
    return Buffer::Resolve(raw, TraceBuffer);
#define RESOLVE_SLOW(type, function, group) \
  if (std::strcmp(name, "gl" #function) == 0) return function##Slow::Resolve(raw);
  SLOW_GLES_CALLS(RESOLVE_SLOW)
#undef RESOLVE_SLOW
#undef SLOW_GLES_CALLS
  return raw;
}

}  // namespace mocktail::graphics
