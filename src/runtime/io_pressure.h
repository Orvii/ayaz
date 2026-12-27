#pragma once

#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <locale>
#include <optional>
#include <sstream>
#include <string>

namespace mocktail::io {
using Count = std::optional<std::uint64_t>;

struct Pressure {
  std::optional<double> some_avg, full_avg;
  Count some_us, full_us;

  bool High() const { return some_avg.value_or(0) >= 5.0; }
};

inline Pressure Parse(std::istream& file) {
  Pressure result;
  std::string line;
  while (std::getline(file, line)) {
    std::istringstream parser(line);
    std::string type, field;
    if (!(parser >> type) || (type != "some" && type != "full")) continue;
    while (parser >> field) {
      if (field.rfind("avg10=", 0) == 0) {
        std::istringstream value(field.substr(6));
        value.imbue(std::locale::classic());
        double percent;
        if (value >> percent && value.eof() && percent >= 0 && percent <= 100)
          (type == "some" ? result.some_avg : result.full_avg) = percent;
      } else if (field.rfind("total=", 0) == 0) {
        std::uint64_t total;
        const auto* end = field.data() + field.size();
        const auto parsed = std::from_chars(field.data() + 6, end, total);
        if (parsed.ec == std::errc{} && parsed.ptr == end)
          (type == "some" ? result.some_us : result.full_us) = total;
      }
    }
  }
  return result;
}

inline Pressure Read(const char* path = "/proc/pressure/io") {
  std::ifstream file(path);
  return Parse(file);
}

struct Snapshot {
  Pressure pressure;
  Count swap_in, swap_out, major_faults;

  void ReadVm(std::istream& file) {
    std::string key;
    std::uint64_t value;
    while (file >> key >> value) {
      if (key == "pswpin") swap_in = value;
      if (key == "pswpout") swap_out = value;
      if (key == "pgmajfault") major_faults = value;
    }
  }
};

inline Snapshot Sample(Pressure pressure) {
  Snapshot sample;
  sample.pressure = pressure;
  std::ifstream file("/proc/vmstat");
  sample.ReadVm(file);
  return sample;
}

inline Count Delta(Count current, Count previous) {
  if (!current || !previous || *current < *previous) return {};
  return *current - *previous;
}

// Extend the current collector window rather than discarding frame samples or
// accumulating serialized reports. Never slide the original deadline forward.
inline bool Defer(bool high, bool final, std::chrono::steady_clock::duration late) {
  return high && !final && late < std::chrono::seconds(1);
}
}  // namespace mocktail::io
