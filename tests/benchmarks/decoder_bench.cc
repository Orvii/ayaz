#include "mocktail/graphics/etc2_decoder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <random>
#include <vector>

namespace {
using namespace mocktail::graphics;
constexpr unsigned kWarmups = 8;
constexpr unsigned kSamples = 51;
constexpr auto kFormat = EtcFormat::kEtc2Rgba8;

bool Measure(unsigned side, unsigned count, unsigned workers) {
  std::mt19937 rng(54);
  const std::size_t blocks = (side + 3) / 4;
  const std::size_t bytes = blocks * blocks * EtcBlockBytes(kFormat);
  const std::size_t pixels = side * side * EtcDecodedTexelBytes(kFormat);
  std::vector<std::uint8_t> src(bytes * count), dst(pixels * count),
      ref(dst.size());
  for (auto &b : src)
    b = rng();
  std::vector<EtcDecodeJob> jobs;
  for (unsigned i = 0; i < count; ++i) {
    const auto *input = src.data() + i * bytes;
    if (!DecodeEtcImage(kFormat, input, bytes, side, side,
                        ref.data() + i * pixels, pixels)) {
      return false;
    }
    jobs.push_back(
        {kFormat, input, bytes, side, side, dst.data() + i * pixels, pixels});
  }
  std::vector<double> timings;
  double cpu_us = 0;
  for (unsigned n = 0; n < kWarmups + kSamples; ++n) {
    for (auto &job : jobs)
      job.ok = false;
    std::fill(dst.begin(), dst.end(), static_cast<std::uint8_t>(n));
    const auto cpu = std::clock();
    const auto start = std::chrono::steady_clock::now();
    DecodeEtcJobs(jobs.data(), jobs.size(), workers);
    const auto elapsed = std::chrono::steady_clock::now() - start;
    const auto work = std::clock() - cpu;
    if (std::any_of(jobs.begin(), jobs.end(),
                    [](const auto &job) { return !job.ok; }) ||
        dst != ref)
      return false;
    if (n >= kWarmups) {
      timings.push_back(
          std::chrono::duration<double, std::micro>(elapsed).count());
      cpu_us += static_cast<double>(work) * 1e6 / CLOCKS_PER_SEC;
    }
  }
  std::sort(timings.begin(), timings.end());
  std::printf("%u,%u,%u,%.2f,%.2f,%.2f\n", side, count, workers,
              timings[kSamples / 2], timings[(kSamples * 95 - 1) / 100],
              cpu_us / kSamples);
  return true;
}
} // namespace

int main() {
  std::puts("side,jobs,worker_cap,median_us,p95_us,mean_cpu_us");
  for (unsigned side : {64, 128, 256, 384, 512, 1024}) {
    for (unsigned workers : {1, 2, 4, 5, 6}) {
      if (!Measure(side, 1, workers))
        return 1;
      if (side == 64 && !Measure(7, 704, workers))
        return 1;
      if (side == 64 && !Measure(side, 32, workers))
        return 1;
    }
  }
}
