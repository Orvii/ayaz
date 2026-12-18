#include "mocktail/host-profile.h"

#include <gtest/gtest.h>

#include <thread>

namespace mocktail::profile {
namespace {

TEST(HostProfile, NestedSwitchesPartitionOnlyCompleteIntervals) {
  Tracker tracker;
  Sample out;
  EXPECT_FALSE(tracker.Boundary({100, 20}, out));
  tracker.Switch(Area::Adapter, {200, 60});
  tracker.Switch(Area::Submit, {300, 90});
  tracker.Switch(Area::Adapter, {700, 100});
  tracker.Switch(Area::Other, {800, 180});
  EXPECT_FALSE(tracker.Boundary({1000, 200}, out));
  EXPECT_TRUE(tracker.Boundary({200000100, 1000020}, out));
  EXPECT_EQ(out.frames, 2u);
  EXPECT_EQ(out.start, 100u);
  const auto adapter = out.times[static_cast<unsigned>(Area::Adapter)];
  EXPECT_EQ(adapter.wall, 200u);
  EXPECT_EQ(adapter.cpu, 110u);
  const auto submit = out.times[static_cast<unsigned>(Area::Submit)];
  EXPECT_EQ(submit.wall, 400u);
  EXPECT_EQ(submit.cpu, 10u);
  Time sum;
  for (auto bucket : out.times) {
    sum.wall += bucket.wall;
    sum.cpu += bucket.cpu;
  }
  EXPECT_EQ(sum.wall, 200000000u);
  EXPECT_EQ(sum.cpu, 1000000u);
  ASSERT_TRUE(tracker.Boundary({500000100, 2000020}, out));
  EXPECT_EQ(out.frames, 1u);
  EXPECT_EQ(out.times[static_cast<unsigned>(Area::Submit)].wall, 0u);
}

TEST(HostProfile, ClockRegressionAndFailedReadDropOnlyOneWindow) {
  Tracker tracker;
  Sample out;
  EXPECT_FALSE(tracker.Boundary({500, 200}, out));
  tracker.Switch(Area::Acquire, {600, 100});
  EXPECT_FALSE(tracker.Boundary({300000000, 400}, out));
  tracker.Switch(Area::Other, {0, 0});
  EXPECT_FALSE(tracker.Boundary({600000000, 700}, out));
  EXPECT_TRUE(tracker.Boundary({900000000, 900}, out));
  EXPECT_EQ(out.frames, 1u);
  EXPECT_EQ(out.times[0].cpu, 200u);
}

TEST(HostProfile, ScopeRestoresParentAndDoesNotActivateOtherThreads) {
  EXPECT_EQ(Local(), nullptr);
  Tracker tracker;
  Local() = &tracker;
  Sample out;
  tracker.Boundary(Now(), out);
  {
    Scope parent(Area::Prepare);
    Scope child(Area::Texture);
    EXPECT_EQ(tracker.current, Area::Texture);
    child.Finish();
    child.Finish();
    EXPECT_EQ(tracker.current, Area::Prepare);
    std::thread other([] {
      EXPECT_EQ(Local(), nullptr);
      Scope disabled(Area::Present);
      EXPECT_EQ(Local(), nullptr);
    });
    other.join();
  }
  EXPECT_EQ(tracker.current, Area::Other);
  Local() = nullptr;
}

TEST(HostProfile, TimedLockMeasuresAcquisitionNotLifetime) {
  std::mutex mutex;
  Tracker tracker;
  Local() = &tracker;
  Sample out;
  tracker.Boundary(Now(), out);
  {
    Scope overlay(Area::Overlay);
    TimedLock lock(mutex, Area::GraphicsLock);
    EXPECT_EQ(tracker.current, Area::Overlay);
    EXPECT_GT(
        tracker.sample.times[static_cast<unsigned>(Area::GraphicsLock)].wall,
        0u);
  }
  Local() = nullptr;
  EXPECT_TRUE(mutex.try_lock());
  mutex.unlock();
}

}  // namespace
}  // namespace mocktail::profile
