#pragma once

#include <dlfcn.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include "mocktail/developer-telemetry.h"

namespace mocktail::telemetry {

// Called only by Ayaz's own Vulkan adapter. No guest lookup/instrumentation.
inline __attribute__((visibility("hidden"))) Counters* AdapterCounters() {
  static Counters* const counters = []() -> Counters* {
    const char* flag = std::getenv("AYAZ_DEVELOPER_TELEMETRY");
    if (!flag || std::strcmp(flag, "1") != 0) return nullptr;
    using Connect = Counters* (*)();
    auto connect = reinterpret_cast<Connect>(
        dlsym(RTLD_DEFAULT, "mocktail_developer_telemetry_v1"));
    return connect ? connect() : nullptr;
  }();
  return counters;
}

inline void RecordPresent(Counters* counters, std::uint64_t start,
                          bool success, bool suboptimal) {
  if (!counters || !counters->active.load(std::memory_order_relaxed)) return;
  static thread_local std::uint64_t previous = 0;
  if (!success || start == 0) {
    counters->present_failures.fetch_add(1, std::memory_order_relaxed);
    previous = 0;
    return;
  }
  counters->presents.fetch_add(1, std::memory_order_relaxed);
  if (suboptimal)
    counters->suboptimal_presents.fetch_add(1, std::memory_order_relaxed);
  if (previous && start > previous) {
    const auto delta = start - previous;
    if (delta > kGapNs) {
      counters->gaps.fetch_add(1, std::memory_order_relaxed);
    } else {
      static thread_local const auto tid = static_cast<std::uint32_t>(gettid());
      counters->AddFrame({delta, tid});
    }
  }
  previous = start;
}

}  // namespace mocktail::telemetry
