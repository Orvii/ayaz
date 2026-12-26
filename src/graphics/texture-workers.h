#ifndef MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_
#define MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace mocktail::graphics {

constexpr unsigned kMaxTextureWorkers = 8;

// Zero denotes auto, including unset or malformed overrides.
inline unsigned ParseTextureWorkers(const char* value) {
  if (value == nullptr) return 0;
  unsigned count = 0;
  const char* end = value + std::strlen(value);
  const auto parsed = std::from_chars(value, end, count);
  return parsed.ec == std::errc{} && parsed.ptr == end && count >= 1 &&
                 count <= kMaxTextureWorkers
             ? count
             : 0;
}

inline unsigned ResolveTextureWorkers(unsigned requested, unsigned logical,
                                      unsigned physical) {
  logical = std::max(1U, logical);
  if (requested == 0) {
    // Without SMT topology, half the allowed logical CPUs is conservative.
    physical = physical == 0 ? std::max(1U, logical / 2)
                             : std::min(physical, logical);
    requested = physical >= 3 ? physical - 1 : physical;
  }
  return std::min({requested, logical, kMaxTextureWorkers});
}

unsigned DetectTextureWorkers(const char* value);

// Linux PSI reports how much time runnable work was delayed by contention.
// Use the integer part of avg10, not a locale-sensitive floating parser.
// Missing, malformed or unsupported data returns -1.
inline int CpuPressurePercent(std::string_view line) {
  if (line.substr(0, 5) != "some ") return -1;
  const auto marker = line.find("avg10=");
  if (marker == std::string_view::npos) return -1;
  const auto field = line.substr(marker + 6);
  int percent = -1;
  const auto parsed = std::from_chars(field.data(), field.data() + field.size(),
                                      percent);
  if (parsed.ec != std::errc{} || percent < 0 || percent > 100) return -1;
  const char* end = field.data() + field.size();
  const char* tail = parsed.ptr;
  if (tail != end && *tail == '.') {
    const char* digits = ++tail;
    while (tail != end && *tail >= '0' && *tail <= '9') ++tail;
    if (tail == digits) return -1;
  }
  if (tail != end && *tail != ' ' && *tail != '\n') return -1;
  return percent;
}

// Bounded, hysteretic pressure feedback. This never increases the original
// topology cap, and invalid samples restore the ordinary behavior.
// It is only used by the experimental auto-worker mode.
class TexturePressureBudget {
 public:
  unsigned Update(unsigned cap, int pressure) {
    cap = std::clamp(cap, 1U, kMaxTextureWorkers);
    if (limit_ == 0 || limit_ > cap) limit_ = cap;
    if (pressure < 0 || pressure > 100) {
      limit_ = cap;
      busy_ = quiet_ = 0;
    } else if (pressure >= 25) {
      quiet_ = 0;
      if (++busy_ >= 2) {
        limit_ = std::max(1U, limit_ - 1);
        busy_ = 0;
      }
    } else if (pressure <= 8) {
      busy_ = 0;
      if (++quiet_ >= 3) {
        limit_ = std::min(cap, limit_ + 1);
        quiet_ = 0;
      }
    } else {
      busy_ = quiet_ = 0;
    }
    return limit_;
  }

 private:
  unsigned limit_ = 0;
  unsigned busy_ = 0;
  unsigned quiet_ = 0;
};

inline unsigned TextureBatchWorkers(unsigned cap, std::size_t tasks,
                                    std::uint64_t work,
                                    std::uint64_t work_per_worker) {
  return static_cast<unsigned>(std::max<std::uint64_t>(
      1, std::min<std::uint64_t>({cap, tasks, work / work_per_worker})));
}

}  // namespace mocktail::graphics

#endif  // MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_
