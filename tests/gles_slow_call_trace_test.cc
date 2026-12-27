#include "gles_slow_call_trace.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

namespace mocktail::graphics {
namespace {
TEST(GlesSlowCallTraceTest, WritesOnlyAtOrAboveThreshold) {
  char pattern[] = "/tmp/ayaz-slow-call-XXXXXX";
  const int fd = mkstemp(pattern);
  ASSERT_GE(fd, 0);
  close(fd);
  struct Cleanup {
    const char* path;
    ~Cleanup() { unlink(path); }
  } cleanup{pattern};
  std::string error;
  auto trace = ChromeTraceWriter::Open(pattern, &error);
  ASSERT_TRUE(trace) << error;
  std::uint64_t now = 10'000'000;
  auto clock = [&] { return now; };
  int calls = 0;
  TraceSlowGlesCall(trace.get(), "glCompileShader", "gles shader", clock, [&] {
    ++calls;
    now += 999'999;
  });
  TraceSlowGlesCall(trace.get(), "glLinkProgram", "gles shader", clock, [&] {
    ++calls;
    now += 1'000'000;
  });
  EXPECT_EQ(
      TraceSlowGlesCall(trace.get(), "glClientWaitSync", "gles sync", clock,
                        [&] {
                          ++calls;
                          now += 2'000'000;
                          return 7;
                        }),
      7);
  TraceSlowGlesCall(trace.get(), "glFinish", "gles sync", clock, [&] {
    ++calls;
    now -= 1;
  });
  TraceSlowGlesCall(
      nullptr, "glFinish", "gles sync",
      []() -> std::uint64_t {
        ADD_FAILURE();
        return 0;
      },
      [&] { ++calls; });
  EXPECT_EQ(calls, 5);
  trace->Close();
  std::ifstream in(pattern);
  const auto events = nlohmann::json::parse(in);
  ASSERT_EQ(events.size(), 2u);
  EXPECT_EQ(events[0]["name"], "glLinkProgram");
  EXPECT_EQ(events[0]["cat"], "gles shader");
  EXPECT_EQ(events[0]["ph"], "X");
  EXPECT_EQ(events[0]["dur"], 1000);
  EXPECT_EQ(events[1]["name"], "glClientWaitSync");
  EXPECT_EQ(events[1]["cat"], "gles sync");
  EXPECT_EQ(events[1]["dur"], 2000);
  EXPECT_FALSE(events[0].contains("args"));
  EXPECT_FALSE(events[1].contains("args"));
}
}  // namespace
}  // namespace mocktail::graphics
