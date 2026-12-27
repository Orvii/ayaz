#include "../src/runtime/session_disk_writer.h"

#include <fcntl.h>
#include <gtest/gtest.h>
#include <poll.h>
#include <unistd.h>

#include <chrono>
#include <cstdio>
#include <sstream>
#include <string>
#include <thread>

namespace mocktail::runtime {
namespace {
using namespace std::chrono_literals;
using Writer = SessionDiskWriter;

TEST(SessionDiskWriterTest, BlockedSinkCannotStopProducerOrExtendDeadline) {
  int sink[2];
  ASSERT_EQ(pipe(sink), 0);
  // Keep the first batch in flight even on hosts whose default pipe could
  // otherwise accept several batches and split the gaps.
  const int capacity = fcntl(sink[1], F_SETPIPE_SZ, 4096);
  ASSERT_GT(capacity, 0);
  ASSERT_LT(capacity, 32768);
  Writer writer;
  std::thread consumer([&] { writer.Run(sink[1]); });
  const std::string chunk(32768, 'x');
  writer.Enqueue(chunk, true);
  pollfd read_end{sink[0], POLLIN, 0};
  EXPECT_EQ(poll(&read_end, 1, 2000), 1);
  for (int i = 0; i < 256; ++i) writer.Enqueue(chunk, false);
  writer.Enqueue("fatal report\n", true);
  const auto start = Writer::Clock::now();
  const auto stalled = writer.Finish(start + 50ms);
  EXPECT_FALSE(stalled.complete);
  EXPECT_LT(Writer::Clock::now() - start, 1s);
  EXPECT_LE(stalled.peak, Writer::kCapacity);
  EXPECT_GT(stalled.dropped, 0u);
  std::string output;
  char buffer[8192];
  for (;;) {
    const auto n = read(sink[0], buffer, sizeof(buffer));
    if (n <= 0) break;
    output.append(buffer, n);
  }
  close(sink[0]);
  consumer.join();
  EXPECT_TRUE(writer.Finish(Writer::Clock::now()).complete);
  EXPECT_NE(output.find("dropped " + std::to_string(stalled.dropped) + " bytes\n"),
            std::string::npos);
  EXPECT_EQ(output.substr(output.size() - 13), "fatal report\n");
}

TEST(SessionDiskWriterTest, SaturationMarkersPreserveOrderAndExactCounts) {
  auto* file = std::tmpfile();
  ASSERT_NE(file, nullptr);
  Writer writer;
  const std::string chunk(32768, 'a');
  for (std::size_t i = 0; i < Writer::kCapacity - Writer::kReserve;
       i += chunk.size()) {
    writer.Enqueue(chunk, false);
  }
  writer.Enqueue("omit", false);
  writer.Enqueue("stall summary", false);
  writer.Enqueue("omit again", false);
  writer.Enqueue("fatal", true);
  const int fd = dup(fileno(file));
  ASSERT_GE(fd, 0);
  std::thread consumer([&] { writer.Run(fd); });
  const auto result = writer.Finish(Writer::Clock::now() + 2s);
  consumer.join();
  EXPECT_TRUE(result.complete);
  EXPECT_FALSE(result.failed);
  EXPECT_EQ(result.dropped, 14u);
  ASSERT_EQ(std::fseek(file, Writer::kCapacity - Writer::kReserve, SEEK_SET),
            0);
  char tail[256]{};
  const auto size = std::fread(tail, 1, sizeof(tail), file);
  std::fclose(file);
  EXPECT_EQ(std::string(tail, size),
            "\n[nightcap] disk queue overflow; dropped 4 bytes\nstall summary"
            "\n[nightcap] disk queue overflow; dropped 10 bytes\nfatal");
}

TEST(SessionDiskWriterTest, UrgentInputStillObeysTheQueuedByteCap) {
  Writer writer;
  // Overflow input is split by the writer; urgent status must not turn it into
  // an unbounded allocation or bypass the byte budget.
  writer.Enqueue(std::string(Writer::kCapacity + Writer::kRead, 'E'), true);
  const auto result = writer.Finish(Writer::Clock::now());
  EXPECT_FALSE(result.complete);
  EXPECT_EQ(result.peak, Writer::kCapacity);
  EXPECT_EQ(result.dropped, Writer::kRead);
}

TEST(SessionDiskWriterTest, DiskFailureIsReported) {
  Writer writer;
  writer.Enqueue("test", true);
  std::thread consumer([&] { writer.Run(-1); });
  const auto result = writer.Finish(Writer::Clock::now() + 1s);
  consumer.join();
  EXPECT_TRUE(result.complete);
  EXPECT_TRUE(result.failed);
}

TEST(SessionDiskWriterTest, OversizedFirstInputIsSplitAndAccountedFor) {
  Writer writer;
  writer.Enqueue(std::string(Writer::kCapacity + 7, 'x'), true);
  const auto result = writer.Finish(Writer::Clock::now());
  EXPECT_FALSE(result.complete);
  EXPECT_EQ(result.peak, Writer::kCapacity);
  EXPECT_EQ(result.dropped, 7u);
}

TEST(IoPressureTest, UsesOnlyKnownFieldsAndValidDeltas) {
  std::istringstream input(
      "some avg10=5.00 avg60=4 total=198\n"
      "full avg10=0.0 total=12\n"
      "cpu avg10=garbage total=-1\n");
  io::Snapshot sample;
  sample.pressure = io::Parse(input);
  EXPECT_TRUE(sample.pressure.High());
  EXPECT_EQ(sample.pressure.some_avg, 5.0);
  EXPECT_EQ(sample.pressure.full_avg, 0.0);
  EXPECT_EQ(io::Delta(sample.pressure.some_us, 180), 18u);
  EXPECT_EQ(io::Delta(sample.pressure.full_us, 11), 1u);
  EXPECT_FALSE(io::Delta(1, 2));
  EXPECT_FALSE(io::Delta({}, 2));
  std::istringstream vm(
      "pswpin 3\n"
      "pswpout 7\n"
      "pgmajfault 21 extra\n"
      "other 100\n");
  sample.ReadVm(vm);
  EXPECT_EQ(sample.swap_in, 3u);
  EXPECT_EQ(sample.swap_out, 7u);
  EXPECT_FALSE(sample.major_faults);
  std::istringstream bad(
      "some avg10=101 total=-1\n"
      "full avg10=x total=2mb\n");
  const auto missing = io::Parse(bad);
  EXPECT_FALSE(missing.High());
  EXPECT_FALSE(missing.some_us);
  EXPECT_FALSE(missing.full_us);
}

TEST(IoPressureTest, RecoveryDeadlineAndStopBypassDeferral) {
  EXPECT_TRUE(io::Defer(true, false, 999ms));
  EXPECT_FALSE(io::Defer(true, false, 1s));
  EXPECT_FALSE(io::Defer(false, false, 100ms));
  EXPECT_FALSE(io::Defer(true, true, 0ms));
}
}  // namespace
}  // namespace mocktail::runtime
