#ifndef MOCKTAIL_GRAPHICS_GLES_UPLOAD_PROFILE_H_
#define MOCKTAIL_GRAPHICS_GLES_UPLOAD_PROFILE_H_

namespace mocktail::graphics {

// Only used for opt-in desktop profiling. Keep unknown functions and a
// different driver address unwrapped. Never read texture, shader or buffer contents.
void* WrapGlesUploadProfile(const char* name, void* raw, bool enabled);

}  // namespace mocktail::graphics
#endif
