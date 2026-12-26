#include "mocktail/developer-telemetry.h"
#include "../src/graphics/developer-telemetry.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>
#include <sys/stat.h>
#include <unistd.h>

using namespace mocktail::telemetry;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {
struct TempDir {
  TempDir() {
    char pattern[] = "/tmp/ayaz-telemetry-test-XXXXXX";
    if (const char* created = mkdtemp(pattern)) path = created;
  }
  ~TempDir() {
    if (!path.empty()) {
      std::error_code error;
      std::filesystem::remove_all(path, error);
    }
  }
  std::filesystem::path path;
};
}

TEST(DeveloperTelemetryTest, BufferIsBoundedAndAccountsForDrops) {
  auto counters = std::make_unique<Counters>();
  for (std::size_t i = 0; i < kFrameCapacity + 19; ++i)
    counters->AddFrame({i + 1, 1});
  EXPECT_EQ(counters->dropped_frames.load(), 19u);
  auto batch = std::make_unique<FrameBatch>();
  counters->DrainFrames(*batch);
  ASSERT_EQ(batch->count, kFrameCapacity);
  EXPECT_EQ(batch->items[0].ns, 1u);
  EXPECT_EQ(batch->items[kFrameCapacity - 1].ns, kFrameCapacity);
  counters->DrainFrames(*batch);
  EXPECT_EQ(batch->count, 0u);
}

TEST(DeveloperTelemetryTest, ConcurrentProducersNeverBlockAndAccountForAll) {
  auto counters = std::make_unique<Counters>();
  std::array<std::thread, 4> producers;
  for (unsigned t = 0; t < producers.size(); ++t) {
    producers[t] = std::thread([&, t] {
      for (unsigned i = 0; i < 1500; ++i)
        counters->AddFrame({1'000'000 + i, t + 1});
    });
  }
  for (auto& t : producers) t.join();
  auto batch = std::make_unique<FrameBatch>();
  counters->DrainFrames(*batch);
  EXPECT_EQ(batch->count + counters->dropped_frames.load(), 6000u);
  for (std::size_t i = 0; i < batch->count; ++i) {
    EXPECT_GE(batch->items[i].thread, 1u);
    EXPECT_LE(batch->items[i].thread, 4u);
    EXPECT_GE(batch->items[i].ns, 1'000'000u);
  }
}

TEST(DeveloperTelemetryTest, TimerDisabledAndSamplingCounts) {
  auto counters = std::make_unique<Counters>();
  constexpr auto metric = static_cast<unsigned>(Metric::JniLock);
  {
    Timer<Metric::JniLock, 1> disabled(counters.get());
  }
  EXPECT_EQ(counters->timings[metric].samples.load(), 0u);
  counters->active = true;
  for (unsigned i = 0; i < 1024; ++i) {
    Timer<Metric::JniLock> sampled(counters.get());
  }
  EXPECT_EQ(counters->timings[metric].samples.load(), 16u);
  EXPECT_GE(counters->timings[metric].total_ns.load(),
            counters->timings[metric].max_ns.load());
}

TEST(DeveloperTelemetryTest, RejectsUnsafeDirectoryWithoutChangingIt) {
  TempDir root;
  ASSERT_FALSE(root.path.empty());
  auto loose = root.path / "loose";
  ASSERT_EQ(mkdir(loose.c_str(), 0755), 0);
  ASSERT_EQ(chmod(loose.c_str(), 0755), 0);
  Session session;
  EXPECT_FALSE(session.Start(loose, 20ms));
  EXPECT_TRUE(std::filesystem::is_empty(loose));
  auto symlink = root.path / "link";
  std::filesystem::create_directory_symlink(loose, symlink);
  EXPECT_FALSE(session.Start(symlink, 20ms));
}

TEST(DeveloperTelemetryTest, SessionProducesPrivateBoundedJsonlAndFinalRecord) {
  TempDir root;
  ASSERT_FALSE(root.path.empty());
  ASSERT_EQ(setenv("AYAZ_DEVELOPER_TELEMETRY", "1", 1), 0);
  // Resolve the bridge before Start, like a preloaded Vulkan adapter.
  auto* cached = AdapterCounters();
  ASSERT_NE(cached, nullptr);
  EXPECT_FALSE(cached->active.load());
  Session session;
  const auto folder = root.path / "telemetry";
  ASSERT_TRUE(session.Start(folder, 200ms));
  ASSERT_EQ(LocalCounters(), cached);
  ASSERT_TRUE(cached->active.load());
  const auto file = session.path();
  ASSERT_FALSE(file.empty());
  EXPECT_EQ(file.extension(), ".jsonl");
  struct stat mode{};
  ASSERT_EQ(stat(file.c_str(), &mode), 0);
  EXPECT_EQ(mode.st_mode & 0777, 0600u);
  ASSERT_EQ(stat(folder.c_str(), &mode), 0);
  EXPECT_EQ(mode.st_mode & 0777, 0700u);
  auto start = Clock();
  // Feed 1200 chronological synthetic intervals on one presenter.
  for (unsigned i = 0; i <= 1200; ++i) {
    RecordPresent(cached, start + 10'000'000ULL * i, true, false);
  }
  RecordPresent(cached, start + 12'010'000'000ULL, false, false);
  RecordPresent(cached, start + 12'020'000'000ULL, true, true);
  RecordPresent(cached, start + 15'020'000'000ULL, true, false);
  cached->texture_uploads.store(7);
  {
    Timer<Metric::Decode, 1> decode(cached);
  }
  // Wait for a real periodic report rather than relying on CI scheduling.
  bool sampled = false;
  for (unsigned i = 0; i < 100 && !sampled; ++i) {
    std::ifstream snapshot(file);
    std::string line;
    while (std::getline(snapshot, line))
      if (line.find("\"type\":\"sample\"") != std::string::npos) sampled = true;
    if (!sampled) std::this_thread::sleep_for(20ms);
  }
  EXPECT_TRUE(sampled);
  session.Stop(0);
  EXPECT_FALSE(cached->active.load());
  std::ifstream input(file);
  std::string line;
  std::vector<Json> records;
  while (std::getline(input, line)) {
    auto record = Json::parse(line, nullptr, false);
    ASSERT_FALSE(record.is_discarded());
    EXPECT_EQ(record["schema"], "ayaz.telemetry.v1");
    records.push_back(std::move(record));
  }
  ASSERT_GE(records.size(), 3u);
  EXPECT_EQ(records.front()["type"], "header");
  EXPECT_EQ(records.back()["type"], "final");
  EXPECT_EQ(records.back()["exit_status"], 0);
  EXPECT_EQ(records.back()["textures"]["cpu_uploads_total"], 7);
  std::size_t intervals = 0;
  std::uint64_t failed = 0, gaps = 0, suboptimal = 0;
  for (const auto& r : records) {
    if (r.value("type", "") == "header") continue;
    const auto& frames = r["frames"];
    failed += frames.value("failed_presents", 0u);
    gaps += frames.value("gaps_over_2s", 0u);
    suboptimal += frames.value("suboptimal_presents", 0u);
    const auto count = frames.value("intervals", 0u);
    if (count) {
      intervals += count;
      EXPECT_NEAR(frames["fps"].get<double>(), 100., 0.01);
      EXPECT_EQ(frames["primary_interval_us"].size(), count);
      if (count >= 100) {
        EXPECT_EQ(frames["p99_ns"], 10'000'000);
      }
      if (count >= 1000) {
        EXPECT_EQ(frames["p999_ns"], 10'000'000);
        EXPECT_NEAR(frames["low_0_1pct_fps"].get<double>(), 100., .01);
      }
    }
  }
  EXPECT_EQ(intervals, 1200u);
  EXPECT_EQ(failed, 1u);
  EXPECT_EQ(gaps, 1u);
  EXPECT_EQ(suboptimal, 1u);
  EXPECT_LT(std::filesystem::file_size(file), 16u * 1024u * 1024u);
}
