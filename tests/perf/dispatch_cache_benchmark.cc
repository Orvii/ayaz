#include "../../src/graphics/dispatch-cache.h"
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <algorithm>

struct Dispatch {
  std::array<std::uintptr_t, 24> entries{};
};

template <std::size_t Capacity>
double Measure(unsigned handles) {
  using mocktail::graphics::detail::DispatchCache;
  DispatchCache<unsigned, Dispatch, Capacity> cache;
  std::unordered_map<unsigned, Dispatch> registry;
  std::mutex mutex;
  std::atomic<std::uint64_t> generation{1};
  for (unsigned i = 1; i <= handles; ++i) {
    Dispatch value;
    value.entries[0] = i;
    registry.emplace(i, value);
  }
  volatile std::uintptr_t sum = 0;
  constexpr unsigned calls = 2000000;
  const auto start = std::chrono::steady_clock::now();
  for (unsigned i = 0; i < calls; ++i) {
    const auto handle = 1 + i % handles;
    const auto gen = generation.load(std::memory_order_acquire);
    auto* value = cache.Find(handle, gen);
    if (!value) {
      std::lock_guard<std::mutex> lock(mutex);
      value = &cache.Store(handle, gen, registry.at(handle));
    }
    sum += value->entries[0];
  }
  if (sum == 0) return -1;
  return std::chrono::duration<double, std::nano>(
      std::chrono::steady_clock::now() - start).count() / calls;
}

int main() {
  for (unsigned handles : {1u, 2u, 4u, 8u}) {
    std::vector<double> old, next;
    for (unsigned round = 0; round < 7; ++round) {
      if (round % 2) {
        next.push_back(Measure<4>(handles));
        old.push_back(Measure<1>(handles));
      } else {
        old.push_back(Measure<1>(handles));
        next.push_back(Measure<4>(handles));
      }
    }
    std::sort(old.begin(), old.end());
    std::sort(next.begin(), next.end());
    std::printf("%u handles: %.2f -> %.2f ns/call\n",
                handles, old[3], next[3]);
  }
}
