// Standalone CPU benchmark. Link instead of roblox_text_input_jni_bridge_test.cc
// and use --gtest_filter=TextPumpBench.Count to select just this workload.
#include "../../tests/roblox_text_input_jni_bridge_test.cc"
#include <cstdlib>
#include <cstdio>
#include <new>

static thread_local std::size_t allocations;
void* operator new(std::size_t n) {
  ++allocations;
  if (auto* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }

namespace mocktail::runtime {
TEST(TextPumpBench, Count) {
  jnivm::VM vm;
  auto backend = std::make_shared<FakeBackend>();
  std::unique_ptr<RobloxTextInputJniBridge> bridge;
  ASSERT_TRUE(
      RobloxTextInputJniBridge::CreateForTesting(&vm, backend, &bridge).ok());
  ASSERT_TRUE(vm.DispatchRobloxTextInputShow(ShowRequest(42, "draft")));
  ASSERT_TRUE(backend->Pump());
  backend->calls.reserve(10001);
  const auto before = allocations;
  for (int i = 0; i < 80000; ++i) {
    if (!backend->Pump()) FAIL();
  }
  const auto delta = allocations - before;
  EXPECT_EQ(backend->query_calls, 10000);
  std::printf("allocations=%zu\n", delta);
  EXPECT_TRUE(bridge->Shutdown().ok());
}
}  // namespace mocktail::runtime
