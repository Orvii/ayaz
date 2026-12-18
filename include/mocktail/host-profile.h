#pragma once

#include <time.h>

#include <array>
#include <cstdint>
#include <mutex>

namespace mocktail::profile {

// Shared by the executable and Vulkan adapter from the same build. No guest
// addresses, arguments or return values enter the measurement.
enum class Area : unsigned {
  Other,
  Adapter,
  Prepare,
  Submit,
  Present,
  Acquire,
  Fence,
  Texture,
  Overlay,
  GraphicsLock,
  JniState,
  JniLock,
  Pacing,
  Recorder,
  Count
};
constexpr auto kAreas = static_cast<unsigned>(Area::Count);

struct Time {
  std::uint64_t wall = 0;
  std::uint64_t cpu = 0;
};

inline std::uint64_t Nanos(clockid_t id) {
  timespec now{};
  if (clock_gettime(id, &now) != 0) return 0;
  return static_cast<std::uint64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec;
}

inline Time Now() {
  return {Nanos(CLOCK_MONOTONIC), Nanos(CLOCK_THREAD_CPUTIME_ID)};
}

struct Sample {
  std::array<Time, kAreas> times{};
  std::uint64_t frames = 0;
  std::uint64_t start = 0;
};

// A transition charges only the innermost area. Each thread has its own
// baseline, even when multiple queues present in alternating order.
struct Tracker {
  Sample sample;
  Time last;
  Area current = Area::Other;
  bool active = false;
  bool invalid = false;

  void Switch(Area next, Time now) {
    if (!now.wall || !now.cpu || now.wall < last.wall || now.cpu < last.cpu) {
      invalid = true;
    } else {
      auto& bucket = sample.times[static_cast<unsigned>(current)];
      bucket.wall += now.wall - last.wall;
      bucket.cpu += now.cpu - last.cpu;
    }
    current = next;
    last = now;
  }

  bool Boundary(Time now, Sample& out) {
    constexpr std::uint64_t kPeriodNs = 200'000'000;
    bool emit = false;
    if (active) {
      Switch(current, now);
      ++sample.frames;
      if (!invalid && now.wall - sample.start < kPeriodNs) return false;
      emit = !invalid;
      if (emit) out = sample;
    }
    active = now.wall != 0 && now.cpu != 0;
    invalid = false;
    sample = {};
    sample.start = now.wall;
    last = now;
    return emit;
  }
};

// A hidden TLS slot per ELF module avoids depending on symbol interposition.
// The adapter binds its slot on the first present to the executable's tracker.
inline __attribute__((visibility("hidden"))) Tracker*& Local() {
  static thread_local Tracker* tracker = nullptr;
  return tracker;
}

class Scope {
 public:
  explicit Scope(Area area) : tracker_(Local()) {
    if (tracker_) {
      previous_ = tracker_->current;
      tracker_->Switch(area, Now());
    }
  }
  ~Scope() { Finish(); }
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;
  void Finish() {
    if (!tracker_) return;
    tracker_->Switch(previous_, Now());
    tracker_ = nullptr;
  }

 private:
  Tracker* tracker_;
  Area previous_ = Area::Other;
};

// Acquire the original mutex exactly once, without probing it via try_lock.
template <typename Mutex>
class TimedLock {
 public:
  TimedLock(Mutex& mutex, Area area) : lock_(mutex, std::defer_lock) {
    Scope acquire(area);
    lock_.lock();
  }

 private:
  std::unique_lock<Mutex> lock_;
};

}  // namespace mocktail::profile
