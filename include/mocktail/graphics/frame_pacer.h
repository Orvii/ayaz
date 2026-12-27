#pragma once

#include <charconv>
#include <chrono>
#include <cstdlib>
#include <string_view>
#include <thread>

namespace mocktail::graphics {

inline int ParseHostFps(const char* raw) {
  if (!raw || !*raw) return 0;
  const std::string_view text(raw);
  int fps = 0;
  const auto end = raw + text.size();
  auto result = std::from_chars(raw, end, fps);
  return result.ec == std::errc{} && result.ptr == end && fps >= 30 && fps <= 240
             ? fps : 0;
}

class FramePacer {
 public:
  using Clock = std::chrono::steady_clock;
  using Time = Clock::time_point;

  explicit FramePacer(int fps)
      : period_(fps > 0 ? 1000000000LL / fps : 0) {}

  // Preserve phase across small scheduler jitters. After a slow frame
  // start a new cadence instead of submitting several frames back to back.
  Time Deadline(Time now) {
    if (next_ == Time{} || now > next_ + period_ / 20) next_ = now;
    const auto deadline = next_;
    next_ += period_;
    return deadline;
  }

 private:
  std::chrono::nanoseconds period_;
  Time next_{};
};

inline void PaceFrame(FramePacer& pacer) {
  const auto now = FramePacer::Clock::now();
  const auto when = pacer.Deadline(now);
  if (when > now) std::this_thread::sleep_until(when);
}

inline void PaceHostFrame() {
  static const int fps = ParseHostFps(std::getenv("NIGHTCAP_HOST_FPS"));
  if (!fps) return;
  thread_local FramePacer pacer(fps);
  PaceFrame(pacer);
}

// VR has its own frame timing; the resolved launch state is exported as 1/0.
inline int DesktopGlHostFps(const char* raw, const char* vr) {
  return vr && std::string_view(vr) == "1" ? 0 : ParseHostFps(raw);
}

inline void PaceDesktopGlFrame() {
  static const int fps = DesktopGlHostFps(std::getenv("NIGHTCAP_HOST_FPS"),
                                         std::getenv("MOCKTAIL_VR_ENABLED"));
  if (!fps) return;
  thread_local FramePacer pacer(fps);
  PaceFrame(pacer);
}
}  // namespace mocktail::graphics
