#include "window/window_pointer_capture_owner.h"

#include <gtest/gtest.h>

namespace mocktail::window {
namespace {

class DeferredBackend final : public PointerCaptureBackend {
 public:
  bool Apply(bool relative_mode, CursorShape, const CursorImagePtr&,
             bool, bool restore_pointer) override {
    ++calls;
    if (defer) return false;
    captured = relative_mode;
    restored = restore_pointer;
    return true;
  }
  bool ApplyDeferred() const override { return defer; }

  bool defer = false;
  bool captured = false;
  bool restored = false;
  unsigned calls = 0;
};

bool Locked(void*, MouseLock* lock) {
  lock->center = true;
  return true;
}

TEST(WindowPointerCaptureDeferredTest, FocusLossRetriesWithoutUnguardedFallback) {
  DeferredBackend backend;
  WindowPointerCaptureOwner owner(&backend);
  ASSERT_TRUE(owner.RegisterQuery(Locked, &backend));
  ASSERT_TRUE(owner.Pump(false));
  ASSERT_TRUE(owner.captured());
  ASSERT_TRUE(backend.captured);
  const auto before = backend.calls;
  backend.defer = true;
  EXPECT_TRUE(owner.OnFocusLost());
  EXPECT_EQ(backend.calls, before + 1);
  EXPECT_TRUE(owner.captured());
  EXPECT_TRUE(backend.captured);
  EXPECT_TRUE(owner.Pump(false));
  EXPECT_EQ(backend.calls, before + 2);
  backend.defer = false;
  EXPECT_TRUE(owner.Pump(false));
  EXPECT_FALSE(owner.captured());
  EXPECT_FALSE(backend.captured);
  EXPECT_FALSE(backend.restored);
}

TEST(WindowPointerCaptureDeferredTest, FocusGainRetriesCapture) {
  DeferredBackend backend;
  WindowPointerCaptureOwner owner(&backend);
  ASSERT_TRUE(owner.RegisterQuery(Locked, &backend));
  ASSERT_TRUE(owner.OnFocusLost());
  backend.defer = true;
  EXPECT_TRUE(owner.OnFocusGained(false));
  EXPECT_FALSE(owner.captured());
  EXPECT_FALSE(backend.captured);
  backend.defer = false;
  EXPECT_TRUE(owner.Pump(false));
  EXPECT_TRUE(owner.captured());
  EXPECT_TRUE(backend.captured);
}

}  // namespace
}  // namespace mocktail::window
