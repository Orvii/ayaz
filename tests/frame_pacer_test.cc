#include "mocktail/graphics/frame_pacer.h"

#include <gtest/gtest.h>

namespace mocktail::graphics {
namespace {
using namespace std::chrono_literals;

TEST(FramePacerTest, DesktopUsesExistingCapAndSkipsVr) {
  EXPECT_EQ(DesktopGlHostFps("60", "0"), 60);
  EXPECT_EQ(DesktopGlHostFps("120", nullptr), 120);
  EXPECT_EQ(DesktopGlHostFps("60", "1"), 0);
  EXPECT_EQ(DesktopGlHostFps(nullptr, "0"), 0);
  EXPECT_EQ(DesktopGlHostFps("0", "0"), 0);
  EXPECT_EQ(DesktopGlHostFps("29", "0"), 0);
  EXPECT_EQ(DesktopGlHostFps("241", "0"), 0);
  EXPECT_EQ(DesktopGlHostFps("60fps", "0"), 0);
}

TEST(FramePacerTest, FirstFrameIsImmediateAndNextIsPaced) {
  FramePacer pacer(100);
  const auto now = FramePacer::Time(1s);
  EXPECT_EQ(pacer.Deadline(now), now);
  EXPECT_EQ(pacer.Deadline(now + 1ms), now + 10ms);
}

TEST(FramePacerTest, SmallJitterDoesNotResetCadence) {
  FramePacer pacer(100);
  const auto now = FramePacer::Time(1s);
  EXPECT_EQ(pacer.Deadline(now), now);
  EXPECT_EQ(pacer.Deadline(now + 10ms + 200us), now + 10ms);
  EXPECT_EQ(pacer.Deadline(now + 11ms), now + 20ms);
}

TEST(FramePacerTest, LongFrameStartsNewCadence) {
  FramePacer pacer(100);
  const auto now = FramePacer::Time(1s);
  EXPECT_EQ(pacer.Deadline(now), now);
  EXPECT_EQ(pacer.Deadline(now + 80ms), now + 80ms);
  EXPECT_EQ(pacer.Deadline(now + 81ms), now + 90ms);
}
}  // namespace
}  // namespace mocktail::graphics
