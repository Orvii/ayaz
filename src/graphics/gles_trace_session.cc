#include "mocktail/graphics/gles_trace_session.h"
#include "trace_session_init.h"

#include <string_view>

namespace mocktail::graphics {

ChromeTraceWriter* ActiveGlesFrameTrace() {
  static ChromeTraceWriter* const trace = []() -> ChromeTraceWriter* {
    const char* preload = std::getenv("MOCKTAIL_PRELOAD_VULKAN_SHIM");
    const char* backend = std::getenv("MOCKTAIL_GRAPHICS_BACKEND");
    // Direct Vulkan and explicit Vulkan-adapter preload retain the original
    // adapter writer; never truncate its file from the window path.
    const std::string_view name = backend ? backend : "";
    if ((preload && preload[0] != '\0' && std::strcmp(preload, "0") != 0) ||
        name == "vulkan" || name == "native-vulkan" ||
        name == "direct-vulkan")
      return nullptr;
    return OpenSessionTrace();
  }();
  return trace;
}

ChromeTraceWriter* ActiveGlesProfileTrace() {
  static ChromeTraceWriter* const trace = []() -> ChromeTraceWriter* {
    const char* mode = std::getenv("MOCKTAIL_FRAMES_ONLY");
    return mode != nullptr && std::strcmp(mode, "1") == 0
               ? nullptr
               : ActiveGlesFrameTrace();
  }();
  return trace;
}

}  // namespace mocktail::graphics
