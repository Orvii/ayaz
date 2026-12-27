#ifndef MOCKTAIL_GRAPHICS_TRACE_SESSION_INIT_H_
#define MOCKTAIL_GRAPHICS_TRACE_SESSION_INIT_H_

#include "mocktail/graphics/chrome_trace_writer.h"

#include <cstdlib>
#include <cstring>

namespace mocktail::graphics {
namespace {

ChromeTraceWriter* OpenSessionTrace() {
  const char* path = std::getenv(kProfileTraceEnvironment);
  if (path == nullptr || path[0] == '\0') {
    return nullptr;
  }
  std::string error;
  std::unique_ptr<ChromeTraceWriter> writer =
      ChromeTraceWriter::Open(path, &error);
  if (writer == nullptr) {
    std::fprintf(stderr, "  [profile] %s\n", error.c_str());
    return nullptr;
  }
  std::fprintf(stderr, "  [profile] writing Chrome trace to %s\n", path);
  // Bind the panel's launch metadata to this file, even if a later launch fails.
  constexpr std::size_t kIdLength = 32;
  const char* id = std::getenv("AYAZ_TRACE_ID");
  if (id != nullptr && std::strlen(id) == kIdLength &&
      std::strspn(id, "0123456789abcdefABCDEF") == kIdLength) {
    const std::string marker = std::string("ayaz:") + id;
    writer->Counter(marker.c_str(), TraceClockNanos(), 1.0);
  }
  // Leaked so threads still recording during exit never touch a destroyed
  // writer; they find it closed instead.
  static struct CloseAtExit {
    ChromeTraceWriter* writer;
    ~CloseAtExit() { writer->Close(); }
  } close_at_exit{writer.get()};
  return writer.release();
}

}  // namespace
}  // namespace mocktail::graphics
#endif
