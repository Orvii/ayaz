// Isolate the disk branch of RunTeeProcess: identical producer and pipe, no
// terminal or game. The sink does not read for the first 200 ms.
#include "../../src/runtime/session_disk_writer.h"

#include <array>
#include <cstdio>
#include <thread>

using namespace mocktail::runtime;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

int main() {
  for (const int mib : {1, 8}) {
    for (bool queued : {false, true}) {
      int source[2], sink[2];
      if (pipe(source) || pipe(sink)) return 1;
      SessionDiskWriter disk;
      SessionDiskWriter::Result metrics{};
      std::thread receiver([&] {
        std::this_thread::sleep_for(200ms);
        char bytes[32768];
        while (read(sink[0], bytes, sizeof(bytes)) > 0) {}
        close(sink[0]);
      });
      std::thread tee([&] {
        std::thread worker;
        if (queued) worker = std::thread([&] { disk.Run(sink[1]); });
        std::array<char, 32768> bytes;
        for (;;) {
          const auto n = read(source[0], bytes.data(), bytes.size());
          if (n < 0) std::abort();
          if (!n) break;
          const std::string_view chunk(bytes.data(), static_cast<std::size_t>(n));
          if (queued) disk.Enqueue(chunk, false);
          else if (!WriteAll(sink[1], chunk)) std::abort();
        }
        close(source[0]);
        if (queued) {
          metrics = disk.Finish(Clock::now() + 1600ms);
          worker.join();
          // fsync on a pipe is unsupported; this synthetic sink only tests writes.
          if (!metrics.complete) std::abort();
        } else {
          close(sink[1]);
        }
      });
      const std::string chunk(4096, 'x');
      const auto start = Clock::now();
      Clock::duration longest{};
      for (int i = 0; i < 256 * mib; ++i) {
        const auto before = Clock::now();
        if (!WriteAll(source[1], chunk)) std::abort();
        longest = std::max(longest, Clock::now() - before);
      }
      const auto end = Clock::now();
      close(source[1]);
      tee.join();
      receiver.join();
      auto ms = [](Clock::duration t) { return std::chrono::duration<double, std::milli>(t).count(); };
      std::printf("%s %d MiB producer_ms=%.3f max_write_ms=%.3f drain_ms=%.3f peak=%zu lost=%llu\n",
                  queued ? "queued" : "sync", mib, ms(end - start), ms(longest),
                  ms(Clock::now() - end), metrics.peak,
                  static_cast<unsigned long long>(metrics.dropped));
    }
  }
}
