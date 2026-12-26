#pragma once

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <time.h>

namespace mocktail::telemetry {

// Versioned, process-local bridge shared by the player and its own adapter.
// No guest addresses, names, paths, strings, content or call arguments.
enum class Metric : unsigned {
  Present, Submit, Acquire, Fence, Semaphore, Barrier, Descriptor, Upload,
  Decode, JniLock, JniState, Pipeline, Count
};
inline constexpr unsigned kMetrics = static_cast<unsigned>(Metric::Count);
inline constexpr unsigned kSampleEvery = 64;
inline constexpr unsigned kJniSampleEvery = 128;
inline constexpr std::size_t kFrameCapacity = 8192;
inline constexpr std::uint64_t kGapNs = 2'000'000'000ULL;

inline std::uint64_t Clock(clockid_t id = CLOCK_MONOTONIC) {
  timespec ts{};
  if (clock_gettime(id, &ts) != 0) return 0;
  return std::uint64_t(ts.tv_sec) * 1'000'000'000ULL + ts.tv_nsec;
}

struct Timing {
  std::atomic<std::uint64_t> samples{0}, total_ns{0}, max_ns{0};
  void Add(std::uint64_t ns) {
    total_ns.fetch_add(ns, std::memory_order_relaxed);
    auto prior = max_ns.load(std::memory_order_relaxed);
    while (prior < ns && !max_ns.compare_exchange_weak(
               prior, ns, std::memory_order_relaxed)) {}
    samples.fetch_add(1, std::memory_order_relaxed);
  }
};

struct Frame {
  std::uint64_t ns;
  std::uint32_t thread;
};
struct FrameBatch {
  std::array<Frame, kFrameCapacity> items;
  std::size_t count = 0;
};

// Presenters never wait for the collector. A missed record is counted;
// no unbounded queue, allocation, filesystem or string formatting here.
struct Counters {
  std::atomic<bool> active{false};
  std::array<Timing, kMetrics> timings{};
  std::atomic<std::uint64_t> dropped_frames{0}, presents{0},
      present_failures{0}, suboptimal_presents{0}, gaps{0};
  std::atomic<std::uint64_t> texture_uploads{0}, compressed_bytes{0},
      decoded_bytes{0}, gpu_upload_attempts{0}, gpu_source_span_bytes{0},
      gpu_output_bytes{0}, gpu_command_record_attempts{0},
      barrier_remaps{0}, bc_transcodes{0}, bc_upscales{0},
      bc_fast{0}, bc_estimated_ns{0};
  std::atomic<std::uint64_t> texture_gpu_bytes{0}, texture_upscaled_bytes{0},
      texture_cpu_bytes{0}, texture_budget_bytes{0}, texture_free_bytes{0},
      texture_stats_at_ns{0};
  std::atomic<bool> texture_memory_known{false}, texture_free_known{false};

  void AddFrame(Frame frame) {
    std::unique_lock<std::mutex> lock(frame_mutex, std::try_to_lock);
    if (!lock || frames.count == frames.items.size()) {
      dropped_frames.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    frames.items[frames.count++] = frame;
  }

  void DrainFrames(FrameBatch& out) {
    std::lock_guard<std::mutex> lock(frame_mutex);
    out.count = frames.count;
    // Bounded copy (normally a few thousand bytes) on collector only.
    for (std::size_t i = 0; i < out.count; ++i) out.items[i] = frames.items[i];
    frames.count = 0;
  }

 private:
  std::mutex frame_mutex;
  FrameBatch frames;
};

inline __attribute__((visibility("hidden"))) std::atomic<Counters*>& Local() {
  static std::atomic<Counters*> counters{nullptr};
  return counters;
}
inline Counters* LocalCounters() {
  return Local().load(std::memory_order_acquire);
}

template <Metric metric, unsigned every = kSampleEvery>
inline bool ShouldSample() {
  // Per-thread/per-category periodic sampling with a pseudorandom phase
  // for each block. No global increment in the unsampled path.
  static_assert(every > 0 && (every & (every - 1)) == 0);
  if constexpr (every == 1) return true;
  static thread_local unsigned sequence = 0;
  static thread_local unsigned phase = 0;
  const unsigned index = sequence++ & (every - 1);
  if (index == 0)
    phase = ((sequence * 2654435761u) >> 16) & (every - 1);
  return index == phase;
}

template <Metric metric, unsigned every = kSampleEvery>
class Timer {
 public:
  explicit Timer(Counters* counters) {
    if (!counters || !counters->active.load(std::memory_order_relaxed)) return;
    if (!ShouldSample<metric, every>()) return;
    counters_ = counters;
    start_ = Clock();
  }
  ~Timer() { Finish(); }
  Timer(const Timer&) = delete;
  Timer& operator=(const Timer&) = delete;
  void Finish() {
    if (!counters_) return;
    const auto end = Clock();
    if (start_ && end >= start_)
      counters_->timings[static_cast<unsigned>(metric)].Add(end - start_);
    counters_ = nullptr;
  }
 private:
  Counters* counters_ = nullptr;
  std::uint64_t start_ = 0;
};

// Session owner lives in main, not the guest. Stop explicitly before _Exit.
// All I/O and OS sampling are in its collector thread.
class Session {
 public:
  Session();
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;
  bool Start(const std::filesystem::path& directory,
             std::chrono::milliseconds interval = std::chrono::seconds(5));
  void Stop(int exit_status = -1);
  std::filesystem::path path() const;
 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace mocktail::telemetry
