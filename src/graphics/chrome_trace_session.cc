#include "trace_session_init.h"

namespace mocktail::graphics {

ChromeTraceWriter* ActiveFrameTrace() {
  static ChromeTraceWriter* const trace = OpenSessionTrace();
  return trace;
}

ChromeTraceWriter* ActiveProfileTrace() {
  static ChromeTraceWriter* const trace = []() -> ChromeTraceWriter* {
    const char* mode = std::getenv("MOCKTAIL_FRAMES_ONLY");
    return mode != nullptr && std::strcmp(mode, "1") == 0
               ? nullptr
               : ActiveFrameTrace();
  }();
  return trace;
}

}  // namespace mocktail::graphics
