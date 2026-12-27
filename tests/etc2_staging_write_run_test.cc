#include "../src/graphics/etc2_staging_write_run.h"

#include <gtest/gtest.h>
#include <array>

namespace mocktail::graphics::detail {
namespace {
TEST(Etc2StagingWriteRunTest, ReplayedSliceRequiresAnotherRun) {
  Etc2StagingWriteRun run;
  std::array<unsigned char, 128> staging{};
  const auto* first = staging.data();
  const auto* second = first + 64;
  EXPECT_FALSE(run.Contains(first));
  run.Add(first);
  EXPECT_FALSE(run.Contains(second));
  run.Add(second);
  EXPECT_TRUE(run.Contains(first));
  EXPECT_TRUE(run.Contains(second));
  run.Clear();
  EXPECT_FALSE(run.Contains(first));
  run.Add(first);
  EXPECT_TRUE(run.Contains(first));
}
TEST(Etc2StagingWriteRunTest, KeptBlockOnlyUploadDoesNotClaimStaging) {
  Etc2StagingWriteRun run;
  run.Add(nullptr);
  EXPECT_FALSE(run.Contains(nullptr));
}
}  // namespace
}  // namespace mocktail::graphics::detail
