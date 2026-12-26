#ifndef MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_
#define MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstring>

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
                                      unsigned physical, unsigned reserve = 1) {
  logical = std::max(1U, logical);
  if (requested == 0) {
    // Without SMT topology, half the allowed logical CPUs is conservative.
    physical = physical == 0 ? std::max(1U, logical / 2)
                             : std::min(physical, logical);
    // Leave CPU headroom for rendering and, optionally, streaming.
    reserve = std::clamp(reserve, 1U, 2U);
    requested = physical >= 3 ? std::max(1U, physical - reserve) : physical;
  }
  return std::min({requested, logical, kMaxTextureWorkers});
}

unsigned DetectTextureWorkers(const char* value);

inline unsigned TextureBatchWorkers(unsigned cap, std::size_t tasks,
                                    std::uint64_t work,
                                    std::uint64_t work_per_worker) {
  return static_cast<unsigned>(std::max<std::uint64_t>(
      1, std::min<std::uint64_t>({cap, tasks, work / work_per_worker})));
}

}  // namespace mocktail::graphics

#endif  // MOCKTAIL_GRAPHICS_TEXTURE_WORKERS_H_
