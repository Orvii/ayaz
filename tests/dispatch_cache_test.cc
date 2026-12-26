#include "../src/graphics/dispatch-cache.h"

#include <gtest/gtest.h>

namespace {
using mocktail::graphics::detail::DispatchCache;

TEST(DispatchCacheTest, AlternatingHandlesStayCached) {
  DispatchCache<unsigned, unsigned> cache;
  for (unsigned i = 1; i <= 4; ++i) cache.Store(i, 1, i * 10);
  for (int round = 0; round < 100; ++round) {
    for (unsigned i = 1; i <= 4; ++i) {
      const auto* value = cache.Find(i, 1);
      ASSERT_NE(value, nullptr);
      EXPECT_EQ(*value, i * 10);
    }
  }
}

TEST(DispatchCacheTest, GenerationInvalidatesAllOldHandles) {
  DispatchCache<unsigned, unsigned> cache;
  cache.Store(1, 1, 17);
  cache.Store(2, 1, 18);
  EXPECT_EQ(cache.Find(1, 2), nullptr);
  cache.Store(1, 2, 19);
  EXPECT_EQ(*cache.Find(1, 2), 19u);
  EXPECT_EQ(cache.Find(2, 2), nullptr);
  EXPECT_EQ(cache.Find(1, 1), nullptr);
  EXPECT_EQ(cache.Find(0, 2), nullptr);
}

TEST(DispatchCacheTest, EvictionDoesNotReturnWrongDispatch) {
  DispatchCache<unsigned, unsigned> cache;
  for (unsigned i = 1; i <= 5; ++i) cache.Store(i, 1, i * 10);
  EXPECT_EQ(cache.Find(1, 1), nullptr);
  for (unsigned i = 2; i <= 5; ++i) {
    ASSERT_NE(cache.Find(i, 1), nullptr);
    EXPECT_EQ(*cache.Find(i, 1), i * 10);
  }
}
}  // namespace
