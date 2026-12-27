#pragma once

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>

#include "io_pressure.h"
#include "runtime/write_all.h"

namespace mocktail::runtime {
// Single producer in the tee process; one consumer owns the descriptor. The
// consumer never holds the queue lock across procfs, disk or terminal I/O.
class SessionDiskWriter final {
 public:
  static constexpr std::size_t kCapacity = 2 << 20;
  static constexpr std::size_t kReserve = 128 << 10;
  static constexpr std::size_t kBatch = 64 << 10;
  using Clock = std::chrono::steady_clock;

  // Input chunks are at most 32 KiB. Reserve the tail for stderr and known
  // diagnostics without parsing, reordering or duplicating whole log lines.
  void Enqueue(std::string_view bytes, bool error_stream) {
    // Keep the invariant even for callers other than the pipe reader. A
    // rejected chunk can then only occur behind an existing batch.
    constexpr std::size_t kRead = kBatch / 2;
    while (bytes.size() > kRead) {
      Enqueue(bytes.substr(0, kRead), error_stream);
      bytes.remove_prefix(kRead);
    }
    if (bytes.empty()) return;
    const bool urgent = error_stream || bytes.find("stall") != bytes.npos ||
                        bytes.find("Error") != bytes.npos ||
                        bytes.find("[FATAL]") != bytes.npos ||
                        bytes.find("[crash]") != bytes.npos;
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_) return;
    // Alternating drops and tiny accepted writes must not create an
    // unbounded number of partially filled batches either.
    if (queue_.size() >= (urgent ? 68u : 64u) ||
        bytes.size() + queued_ > (urgent ? kCapacity : kCapacity - kReserve)) {
      dropped_ += bytes.size();
      queue_.back().lost_after += bytes.size();
      return;
    }
    if (queue_.empty() || queue_.back().lost_after ||
        queue_.back().data.size() + bytes.size() > kBatch) {
      queue_.emplace_back();
      queue_.back().data.reserve(kBatch);
    }
    queue_.back().data.append(bytes);
    queued_ += bytes.size();
    peak_ = std::max(peak_, queued_);
    urgent_ |= urgent;
    ready_.notify_one();
  }

  void Run(int fd) {
    using namespace std::chrono_literals;
    Clock::time_point next_check{};
    bool high = false;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      ready_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) break;
      if (!stopping_ && !urgent_ && Clock::now() >= next_check) {
        lock.unlock();
        high = io::Read().High();
        next_check = Clock::now() + 1s;
        lock.lock();
      }
      // Keep even split crash markers below the 100 ms log-settle poll.
      const auto deadline = queue_.front().since + (high ? 75ms : 10ms);
      ready_.wait_until(lock, deadline, [&] {
        return stopping_ || urgent_ || queued_ >= (high ? kCapacity / 2 : kBatch);
      });
      auto batch = std::move(queue_.front());
      queue_.pop_front();
      queued_ -= batch.data.size();
      if (queue_.empty()) urgent_ = false;
      lock.unlock();
      if (batch.lost_after) {
        batch.data += "\n[nightcap] disk queue overflow; dropped " +
                      std::to_string(batch.lost_after) + " bytes\n";
      }
      const bool ok = WriteAll(fd, batch.data);
      lock.lock();
      if (!ok) {
        failed_ = true;
        break;
      }
    }
    lock.unlock();
    const bool synced = fsync(fd) == 0;
    const bool closed = close(fd) == 0;
    lock.lock();
    failed_ |= !synced || !closed;
    done_ = true;
    ready_.notify_all();
  }

  struct Result {
    bool complete;
    bool failed;
    std::size_t peak;
    std::uint64_t dropped;
  };

  Result Finish(Clock::time_point deadline) {
    std::unique_lock<std::mutex> lock(mutex_);
    stopping_ = true;
    ready_.notify_all();
    ready_.wait_until(lock, deadline, [&] { return done_; });
    return {done_, failed_, peak_, dropped_};
  }

 private:
  struct Batch {
    std::string data;
    std::uint64_t lost_after = 0;
    Clock::time_point since = Clock::now();
  };
  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<Batch> queue_;
  std::size_t queued_ = 0, peak_ = 0;
  std::uint64_t dropped_ = 0;
  bool urgent_ = false, stopping_ = false, done_ = false, failed_ = false;
};
}  // namespace mocktail::runtime
