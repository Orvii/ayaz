#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mocktail::graphics::detail {

// A small positive-only, per-thread cache. The generation is published under
// the registry lock; stale handles never hit after a rebind or destruction.
// A repeated handle stays on the last-hit fast path; alternating recording
// buffers and graphics/transfer queues use the remaining slots.
template <class Handle, class Value, std::size_t Capacity = 4>
class DispatchCache {
 public:
  static_assert(Capacity > 0);

  const Value* Find(Handle handle, std::uint64_t generation) {
    if (handle == Handle{} || generation != generation_) return nullptr;
    if (entries_[last_].handle == handle) return &entries_[last_].value;
    for (std::size_t i = 0; i < Capacity; ++i) {
      if (entries_[i].handle != handle) continue;
      last_ = i;
      return &entries_[i].value;
    }
    return nullptr;
  }

  const Value& Store(Handle handle, std::uint64_t generation,
                     const Value& value) {
    if (generation != generation_) {
      // Do not clear/copy the large value payloads on a generation change.
      for (auto& entry : entries_) entry.handle = Handle{};
      generation_ = generation;
      next_ = 0;
    }
    last_ = next_;
    next_ = (next_ + 1) % Capacity;
    auto& entry = entries_[last_];
    entry.handle = handle;
    entry.value = value;
    return entry.value;
  }

 private:
  struct Entry {
    Handle handle{};
    Value value{};
  };
  std::array<Entry, Capacity> entries_{};
  std::uint64_t generation_ = 0;
  std::size_t last_ = 0;
  std::size_t next_ = 0;
};

}  // namespace mocktail::graphics::detail
