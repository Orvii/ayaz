// CPU-only fixture for both versions of the writer and the Rust reader.
#include "mocktail/graphics/chrome_trace_writer.h"
#include <iostream>
#include <thread>
#include <vector>
int main(int argc, char** argv) {
  using namespace mocktail::graphics;
  if (argc != 2) return 2;
  std::string error;
  auto writer = ChromeTraceWriter::Open(argv[1], &error);
  if (!writer) return 1;
  writer->Counter("quote\"\\\n", 0, 0);
  std::vector<std::thread> workers;
  const auto start = TraceProcessCpuNanos();
  for (int t = 0; t < 3; ++t) {
    workers.emplace_back([&, t] {
      for (int i = 1; i <= 50000; ++i) {
        if (t == 0) writer->Counter("frame interval (ms)", i * 10000000ULL, 10);
        else writer->Slice("host present", "present", i * 10000000ULL,
                           i * 10000000ULL + 1000);
      }
    });
  }
  for (auto& worker : workers) worker.join();
  writer->Close();
  std::cout << (TraceProcessCpuNanos() - start) / 1e6 << '\n';
}
