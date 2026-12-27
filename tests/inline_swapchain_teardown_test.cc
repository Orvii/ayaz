#include "mocktail/graphics/deferred_teardown.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <future>
#include <thread>

namespace mocktail::graphics {
namespace {

TEST(InlineSwapchainTeardownTest, CompletesWithoutDrainingUnrelatedWork) {
  DeferredTeardown teardown;
  std::promise<void> release;
  auto released = release.get_future().share();
  std::promise<void> background_started;
  auto started = background_started.get_future();
  teardown.PostConcurrent([&background_started, released] {
    background_started.set_value();
    released.wait();
  });
  started.wait();
  std::atomic<bool> completed_inline{false};
  auto destroy = std::async(std::launch::async, [&] {
    const auto caller = std::this_thread::get_id();
    teardown.RunOrPostConcurrent(true, [&, caller] {
      completed_inline = std::this_thread::get_id() == caller;
    });
    return completed_inline.load();
  });
  const auto result = destroy.wait_for(std::chrono::seconds(2));
  EXPECT_EQ(result, std::future_status::ready);
  EXPECT_TRUE(teardown.Busy());
  release.set_value();
  EXPECT_TRUE(destroy.get());
  teardown.Drain();
}

TEST(InlineSwapchainTeardownTest, ReusePathRetainsBackgroundDispatch) {
  DeferredTeardown teardown;
  std::promise<void> release;
  auto released = release.get_future().share();
  std::atomic<bool> ran_on_worker{false};
  auto post = std::async(std::launch::async, [&] {
    const auto caller = std::this_thread::get_id();
    teardown.RunOrPostConcurrent(false, [&, caller] {
      released.wait();
      ran_on_worker = std::this_thread::get_id() != caller;
    });
  });
  EXPECT_EQ(post.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_TRUE(teardown.Busy());
  EXPECT_FALSE(ran_on_worker);
  release.set_value();
  post.get();
  teardown.Drain();
  EXPECT_TRUE(ran_on_worker);
}

}  // namespace
}  // namespace mocktail::graphics
