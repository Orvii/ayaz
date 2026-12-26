#include "mocktail/graphics/etc2_decoder.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>

int main() {
  using namespace mocktail::graphics;
  std::mt19937 random(42);
  for (auto format : {EtcFormat::kEtc2Rgb8, EtcFormat::kEtc2Rgba8,
                      EtcFormat::kEacR11, EtcFormat::kEacR11Signed,
                      EtcFormat::kEacRg11, EtcFormat::kEacRg11Signed}) {
    for (unsigned side : {128u, 512u, 1024u}) {
      std::vector<std::uint8_t> input(
          (side / 4) * (side / 4) * EtcBlockBytes(format));
      std::vector<std::uint8_t> output(side * side * EtcDecodedTexelBytes(format));
      for (auto& byte : input) byte = static_cast<std::uint8_t>(random());
      std::vector<double> times;
      for (int i = 0; i < 25; ++i) {
        const auto start = std::chrono::steady_clock::now();
        if (!DecodeEtcImage(format, input.data(), input.size(), side, side,
                            output.data(), output.size())) return 1;
        if (i >= 4) times.push_back(std::chrono::duration<double, std::micro>(
            std::chrono::steady_clock::now() - start).count());
      }
      std::sort(times.begin(), times.end());
      std::printf("%d,%u,%.3f\n", static_cast<int>(format), side,
                  times[times.size() / 2]);
    }
  }
}
