// Manual synthetic instrumentation benchmark, not Roblox FPS.
// Run in a fresh process for each mode, on an idle host.
#include "mocktail/developer-telemetry.h"
#include "../../src/graphics/developer-telemetry.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

using namespace mocktail::telemetry;
namespace {
volatile std::uint64_t sink = 0;
[[gnu::noinline]] void Work() { sink = sink * 1664525u + 1013904223u; }

template <Metric metric, unsigned every = kSampleEvery>
void Call(bool instrument, Counters* counters) {
  if (instrument) {
    Timer<metric, every> timer(counters);
    Work();
  } else {
    Work();
  }
}
}

int main(int argc, char** argv) {
  if (argc != 3) {
    std::fprintf(stderr, "usage: %s base|off|on private-output-directory\n", argv[0]);
    return 2;
  }
  const bool enabled = std::strcmp(argv[1], "on") == 0;
  const bool instrument = enabled || std::strcmp(argv[1], "off") == 0;
  if (!instrument && std::strcmp(argv[1], "base") != 0) return 2;
  Session session;
  if (enabled && !session.Start(argv[2])) return 1;
  auto* counters = LocalCounters();
  std::vector<std::uint64_t> cpu;
  cpu.reserve(1440);
  auto deadline = std::chrono::steady_clock::now();
  constexpr auto period = std::chrono::nanoseconds(1'000'000'000 / 240);
  for (unsigned frame = 0; frame < 1440; ++frame) {
    deadline += period;
    const auto start = Clock(CLOCK_THREAD_CPUTIME_ID);
    for (unsigned i = 0; i < 500; ++i) Call<Metric::Barrier>(instrument, counters);
    for (unsigned i = 0; i < 100; ++i) Call<Metric::Descriptor>(instrument, counters);
    for (unsigned i = 0; i < 4; ++i) Call<Metric::Submit>(instrument, counters);
    Call<Metric::Acquire>(instrument, counters);
    Call<Metric::Present, 1>(instrument, counters);
    if (enabled) RecordPresent(counters, Clock(), true, false);
    cpu.push_back(Clock(CLOCK_THREAD_CPUTIME_ID) - start);
    std::this_thread::sleep_until(deadline);
  }
  session.Stop(0);
  std::sort(cpu.begin(), cpu.end());
  std::uint64_t total = 0;
  for (auto ns : cpu) total += ns;
  std::printf("%s: median %llu ns/frame, mean %.1f ns/frame, p99 %llu ns/frame\n",
      argv[1], static_cast<unsigned long long>(cpu[cpu.size()/2]),
      double(total)/cpu.size(), static_cast<unsigned long long>(cpu[cpu.size()*99/100]));
  if (enabled) std::printf("capture: %s\n", session.path().c_str());
}
