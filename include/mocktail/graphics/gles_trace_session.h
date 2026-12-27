#ifndef MOCKTAIL_GRAPHICS_GLES_TRACE_SESSION_H_
#define MOCKTAIL_GRAPHICS_GLES_TRACE_SESSION_H_

#include "mocktail/graphics/chrome_trace_writer.h"

namespace mocktail::graphics {

// Desktop GLES owns only its own opt-in session. The direct Vulkan adapter
// retains its existing entry points, without a host proxy.
ChromeTraceWriter* ActiveGlesFrameTrace();
ChromeTraceWriter* ActiveGlesProfileTrace();

}  // namespace mocktail::graphics
#endif
