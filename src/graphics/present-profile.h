#pragma once

#include <dlfcn.h>

#include <cstdlib>
#include <cstring>

#include "mocktail/graphics/chrome_trace_writer.h"
#include "mocktail/host-profile.h"

namespace mocktail::profile {

inline void RecordBoundary(graphics::ChromeTraceWriter& trace, Tracker& tracker,
                           Time now) {
  Sample sample;
  if (!tracker.Boundary(now, sample)) return;
  Scope recording(Area::Recorder);
  // A single, versioned line is atomic for incremental readers. The order
  // matches Area and the launcher's host-profile decoder; all times are ns.
  constexpr const char* names[][2] = {
      {"other_w", "other_c"},         {"adapter_w", "adapter_c"},
      {"prepare_w", "prepare_c"},     {"submit_w", "submit_c"},
      {"present_w", "present_c"},     {"acquire_w", "acquire_c"},
      {"fence_w", "fence_c"},         {"texture_w", "texture_c"},
      {"overlay_w", "overlay_c"},     {"graphics_lock_w", "graphics_lock_c"},
      {"jni_state_w", "jni_state_c"}, {"jni_lock_w", "jni_lock_c"},
      {"pacing_w", "pacing_c"},       {"recorder_w", "recorder_c"}};
  static_assert(sizeof(names) / sizeof(names[0]) == kAreas);
  std::array<graphics::TraceArg, 1 + 2 * kAreas> args;
  args[0] = {"frames", static_cast<std::int64_t>(sample.frames)};
  for (unsigned i = 0; i < kAreas; ++i) {
    args[1 + 2 * i] = {names[i][0],
                       static_cast<std::int64_t>(sample.times[i].wall)};
    args[2 + 2 * i] = {names[i][1],
                       static_cast<std::int64_t>(sample.times[i].cpu)};
  }
  trace.Slice("ayaz.host.v1", "profile", sample.start, now.wall, args.data(),
              args.size());
}

inline void PresentBoundary() {
  static const bool enabled = [] {
    const char* flag = std::getenv("AYAZ_HOST_PROFILE");
    return flag && std::strcmp(flag, "1") == 0;
  }();
  if (!enabled) return;
  auto* trace = graphics::ActiveFrameTrace();
  if (!trace) return;
  if (!Local()) {
    using Connect = Tracker* (*)();
    static const auto connect = reinterpret_cast<Connect>(
        dlsym(RTLD_DEFAULT, "mocktail_host_profile_v1"));
    // If this player does not provide the matching bridge, do not report
    // missing JNI coverage as zero cost.
    if (!connect) return;
    Local() = connect();
  }
  RecordBoundary(*trace, *Local(), Now());
}

}  // namespace mocktail::profile
