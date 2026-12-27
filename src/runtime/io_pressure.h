#pragma once

#include <charconv>
#include <chrono>
#include <cstdint>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

namespace mocktail::io {

using Count = std::optional<std::uint64_t>;

struct Pressure {
  std::optional<double> some_avg;
  std::optional<double> full_avg;
  Count some_us;
  Count full_us;

  // PSI's "some" line covers at least one task waiting on I/O. This is a
  // throttling hint, not a measurement of the game's own I/O.
  bool High() const { return some_avg.value_or(0.0) >= 5.0; }
};

namespace detail {

inline bool NextField(std::string_view line, std::size_t* cursor,
                      std::string_view* field) {
  while (*cursor < line.size() &&
         (line[*cursor] == ' ' || line[*cursor] == '\t')) {
    ++*cursor;
  }
  if (*cursor == line.size()) return false;
  const std::size_t begin = *cursor;
  while (*cursor < line.size() && line[*cursor] != ' ' &&
         line[*cursor] != '\t') {
    ++*cursor;
  }
  *field = line.substr(begin, *cursor - begin);
  return true;
}

inline bool ParseUnsigned(std::string_view text, std::uint64_t* value) {
  if (text.empty()) return false;
  std::uint64_t parsed = 0;
  const auto result =
      std::from_chars(text.data(), text.data() + text.size(), parsed);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size()) {
    return false;
  }
  *value = parsed;
  return true;
}

inline bool ParsePercent(std::string_view text, double* value) {
  if (text.empty()) return false;
  double parsed = 0.0;
  const auto result = std::from_chars(
      text.data(), text.data() + text.size(), parsed,
      std::chars_format::general);
  if (result.ec != std::errc{} || result.ptr != text.data() + text.size() ||
      !(parsed >= 0.0 && parsed <= 100.0)) {
    return false;
  }
  *value = parsed;
  return true;
}

}  // namespace detail

// Parses the "some" and "full" lines of a Linux PSI file. Unknown fields and
// malformed values are ignored instead of poisoning the rest of the line.
inline Pressure Parse(std::istream& file) {
  Pressure result;
  std::string line;
  while (std::getline(file, line)) {
    const std::string_view fields(line);
    std::size_t cursor = 0;
    std::string_view type;
    if (!detail::NextField(fields, &cursor, &type)) continue;
    if (type != "some" && type != "full") continue;
    std::string_view field;
    while (detail::NextField(fields, &cursor, &field)) {
      constexpr std::string_view kAverage = "avg10=";
      constexpr std::string_view kTotal = "total=";
      if (field.substr(0, kAverage.size()) == kAverage) {
        double percent = 0.0;
        if (!detail::ParsePercent(field.substr(kAverage.size()), &percent)) {
          continue;
        }
        (type == "some" ? result.some_avg : result.full_avg) = percent;
      } else if (field.substr(0, kTotal.size()) == kTotal) {
        std::uint64_t total = 0;
        if (!detail::ParseUnsigned(field.substr(kTotal.size()), &total)) {
          continue;
        }
        (type == "some" ? result.some_us : result.full_us) = total;
      }
    }
  }
  return result;
}

inline Pressure Read(const char* path = "/proc/pressure/io") {
  std::ifstream file(path);
  if (!file) return {};
  return Parse(file);
}

struct Snapshot {
  Pressure pressure;
  Count swap_in;
  Count swap_out;
  Count major_faults;

  void ReadVm(std::istream& file) {
    std::string line;
    while (std::getline(file, line)) {
      const std::string_view fields(line);
      std::size_t cursor = 0;
      std::string_view key;
      std::string_view text;
      std::string_view extra;
      if (!detail::NextField(fields, &cursor, &key) ||
          !detail::NextField(fields, &cursor, &text) ||
          detail::NextField(fields, &cursor, &extra)) {
        continue;
      }
      std::uint64_t value = 0;
      if (!detail::ParseUnsigned(text, &value)) continue;
      if (key == "pswpin") {
        swap_in = value;
      } else if (key == "pswpout") {
        swap_out = value;
      } else if (key == "pgmajfault") {
        major_faults = value;
      }
    }
  }
};

inline Snapshot Sample(Pressure pressure) {
  Snapshot sample;
  sample.pressure = pressure;
  std::ifstream file("/proc/vmstat");
  if (file) sample.ReadVm(file);
  return sample;
}

// A counter can reset across suspend or namespace changes. Omit a delta
// rather than reporting an underflow as a huge activity spike.
inline Count Delta(Count current, Count previous) {
  if (!current || !previous || *current < *previous) return {};
  return *current - *previous;
}

// Delay an ordinary collector report while I/O pressure is high, but never
// extend beyond one second or postpone the final report.
inline bool Defer(bool high, bool final,
                  std::chrono::steady_clock::duration late) {
  return high && !final && late < std::chrono::seconds(1);
}

}  // namespace mocktail::io
