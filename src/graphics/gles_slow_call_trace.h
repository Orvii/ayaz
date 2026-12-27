#ifndef MOCKTAIL_GRAPHICS_GLES_SLOW_CALL_TRACE_H_
#define MOCKTAIL_GRAPHICS_GLES_SLOW_CALL_TRACE_H_

#include <type_traits>

#include "mocktail/graphics/chrome_trace_writer.h"

namespace mocktail::graphics {

// Clock injection makes the exact threshold test deterministic; production
// uses the monotonic trace clock. Neither fast calls nor null writers emit.
template <typename Clock, typename Call>
auto TraceSlowGlesCall(ChromeTraceWriter* trace, const char* name,
                       const char* category, Clock clock, Call call) {
  const auto start = trace ? clock() : 0;
  const auto record = [&] {
    if (!trace) return;
    const auto end = clock();
    if (end >= start && end - start >= 1'000'000)
      trace->Slice(name, category, start, end);
  };
  if constexpr (std::is_void_v<decltype(call())>) {
    call();
    record();
  } else {
    auto result = call();
    record();
    return result;
  }
}

}  // namespace mocktail::graphics
#endif
