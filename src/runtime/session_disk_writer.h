#pragma once

#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>

#include "io_pressure.h"
#include "runtime/write_all.h"

namespace mocktail::runtime {

// Receives session log chunks from the single tee thread and writes them on
// one consumer thread. The producer never waits for procfs, disk or terminal
// I/O, and queued payload is bounded even when the sink stops reading.
class SessionDiskWriter final {
 public:
  static constexpr std::size_t kCapacity = 2 << 20;
  static constexpr std::size_t kReserve = 128 << 10;
  static constexpr std::size_t kBatch = 64 << 10;
  static constexpr std::size_t kRead = kBatch / 2;
  // Partial batches cost little continuous memory because their strings grow
  // with their payload. Limiting their count still bounds allocator overhead.
  static constexpr std::size_t kMaxBatches = 64;
  static constexpr std::size_t kMaxUrgentBatches = kMaxBatches + 4;
  using Clock = std::chrono::steady_clock;

  // Input chunks are normally at most kRead bytes, but the writer splits any
  // larger caller input so overflow accounting does not depend on that.
  void Enqueue(std::string_view bytes, bool error_stream) {
    if (bytes.empty()) return;
    const bool urgent = error_stream || ContainsUrgentMarker(bytes);
    std::lock_guard<std::mutex> lock(mutex_);
    if (failed_ || stopping_) {
      dropped_ += bytes.size();
      return;
    }
    while (!bytes.empty()) {
      const std::size_t size = std::min(bytes.size(), kRead);
      InsertLocked(bytes.substr(0, size), urgent);
      bytes.remove_prefix(size);
    }
  }

  void Run(int fd) {
    using namespace std::chrono_literals;
    Clock::time_point next_pressure_check{};
    bool high_pressure = false;
    std::unique_lock<std::mutex> lock(mutex_);
    for (;;) {
      ready_.wait(lock, [&] { return stopping_ || !queue_.empty(); });
      if (queue_.empty()) break;
      // Never hold the queue lock across procfs or a potentially blocking
      // write. Sample pressure only while ordinary output is pending.
      if (!stopping_ && !urgent_ && Clock::now() >= next_pressure_check) {
        lock.unlock();
        high_pressure = io::Read().High();
        next_pressure_check = Clock::now() + 1s;
        lock.lock();
        if (queue_.empty()) continue;
      }
      // Coalesce ordinary chunks briefly. System-wide I/O pressure backs off
      // longer so the log writer does not compete with the game's page cache.
      // Urgent chunks, backlog and shutdown bypass the delay.
      const auto deadline =
          queue_.front().since + (high_pressure ? 75ms : 10ms);
      ready_.wait_until(lock, deadline, [&] {
        return stopping_ || urgent_ ||
               queued_ >= (high_pressure ? kCapacity / 2 : kBatch);
      });
      Batch batch = std::move(queue_.front());
      queue_.pop_front();
      queued_ -= batch.data.size();
      if (queue_.empty()) urgent_ = false;
      lock.unlock();
      if (batch.lost_after != 0) {
        const std::string marker =
            "\n[nightcap] disk queue overflow; dropped " +
            std::to_string(batch.lost_after) + " bytes\n";
        batch.data += marker;
      }
      const bool ok = WriteAll(fd, batch.data);
      lock.lock();
      if (!ok) {
        failed_ = true;
        dropped_ += queued_;
        queue_.clear();
        queued_ = 0;
        break;
      }
    }
    lock.unlock();
    // The consumer owns fsync and close, so shutdown never performs disk
    // synchronization on the tee or main thread.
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

  static bool ContainsUrgentMarker(std::string_view bytes) {
    return bytes.find("stall") != std::string_view::npos ||
           bytes.find("Error") != std::string_view::npos ||
           bytes.find("[FATAL]") != std::string_view::npos ||
           bytes.find("[crash]") != std::string_view::npos;
  }

  void InsertLocked(std::string_view bytes, bool urgent) {
    const std::size_t byte_limit =
        urgent ? kCapacity : kCapacity - kReserve;
    const std::size_t batch_limit =
        urgent ? kMaxUrgentBatches : kMaxBatches;
    if (queued_ > byte_limit || bytes.size() > byte_limit - queued_ ||
        queue_.size() >= batch_limit) {
      dropped_ += bytes.size();
      if (!queue_.empty()) queue_.back().lost_after += bytes.size();
      return;
    }
    if (queue_.empty() || queue_.back().lost_after != 0 ||
        bytes.size() > kBatch - queue_.back().data.size()) {
      queue_.emplace_back();
    }
    queue_.back().data.append(bytes);
    queued_ += bytes.size();
    peak_ = std::max(peak_, queued_);
    urgent_ |= urgent;
    ready_.notify_one();
  }

  std::mutex mutex_;
  std::condition_variable ready_;
  std::deque<Batch> queue_;
  std::size_t queued_ = 0;
  std::size_t peak_ = 0;
  std::uint64_t dropped_ = 0;
  bool urgent_ = false;
  bool stopping_ = false;
  bool done_ = false;
  bool failed_ = false;
};

}  // namespace mocktail::runtime
