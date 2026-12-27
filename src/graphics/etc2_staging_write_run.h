#pragma once

#include <unordered_set>

namespace mocktail::graphics::detail {

// Recorded uploads own disjoint slices, but replaying a command buffer can
// put the very same slice into one CPU emit batch more than once. Null
// targets only update kept blocks and do not write staging.
class Etc2StagingWriteRun {
 public:
  bool Contains(const void* target) const {
    return target != nullptr && targets_.count(target) != 0;
  }
  void Add(const void* target) {
    if (target != nullptr) targets_.insert(target);
  }
  void Clear() { targets_.clear(); }

 private:
  std::unordered_set<const void*> targets_;
};

}  // namespace mocktail::graphics::detail
