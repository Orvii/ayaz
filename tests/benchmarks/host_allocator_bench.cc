// Standalone Linux allocation proxy. Do not link this into Ayaz.
#include <algorithm>
#include <array>
#include <barrier>
#include <chrono>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>

namespace {
using Clock = std::chrono::steady_clock;
constexpr size_t kWorkers = 4, kSlots = 512, kHandoff = 128, kBurst = 32;
constexpr size_t kAddressLimit = 768ULL << 20;
size_t page_size;

[[noreturn]] void Fail(const char* why) {
  std::fprintf(stderr, "host allocator benchmark: %s\n", why);
  std::exit(1);
}

void Limit(int resource, rlim_t cap) {
  struct rlimit limit{};
  if (getrlimit(resource, &limit) != 0) Fail("getrlimit");
  limit.rlim_cur = std::min(limit.rlim_cur, cap);
  if (setrlimit(resource, &limit) != 0) Fail("setrlimit");
}

void* owner;

template <typename T>
T Symbol(const char* name, const char* expected_file = nullptr) {
  void* address = dlsym(RTLD_DEFAULT, name);
  Dl_info info{};
  if (!address || !dladdr(address, &info)) Fail(name);
  if (!owner) {
    owner = info.dli_fbase;
    std::printf("allocator_path=%s\n", info.dli_fname);
  }
  if (owner != info.dli_fbase) Fail("mixed allocator symbol owners");
  if (expected_file) {
    char resolved[PATH_MAX];
    if (!realpath(info.dli_fname, resolved) ||
        std::strcmp(resolved, expected_file) != 0) {
      Fail("allocator owner does not match requested library");
    }
  }
  return reinterpret_cast<T>(address);
}

struct Allocator {
  decltype(&std::malloc) allocate;
  decltype(&std::calloc) zero;
  decltype(&std::realloc) resize;
  decltype(&std::free) release;
  decltype(&posix_memalign) aligned;
};

template <typename T, typename Control>
T Option(Control control, const char* name) {
  T value{};
  size_t size = sizeof(value);
  if (control(name, &value, &size, nullptr, 0) != 0 || size != sizeof(value)) {
    Fail(name);
  }
  return value;
}

struct Block {
  unsigned char* data{};
  size_t size{};
  unsigned char tag{};
};

void Touch(Block block) {
  for (size_t i = 0; i < block.size; i += page_size) block.data[i] = block.tag;
  block.data[block.size - 1] = block.tag;
}

Block Make(const Allocator& allocator, size_t size, unsigned char tag) {
  auto* data = static_cast<unsigned char*>(allocator.allocate(size));
  if (!data) Fail("malloc under memory cap");
  const Block block{data, size, tag};
  Touch(block);
  return block;
}

void Release(const Allocator& allocator, Block& block) {
  if (!block.data) return;
  if (block.data[0] != block.tag || block.data[block.size - 1] != block.tag) {
    Fail("allocation contents or handoff corrupted");
  }
  allocator.release(block.data);
  block = {};
}

void Check(const Allocator& allocator) {
  auto* data = static_cast<unsigned char*>(allocator.zero(257, 3));
  if (!data) Fail("calloc");
  for (size_t i = 0; i < 771; ++i) {
    if (data[i]) Fail("calloc did not clear memory");
    data[i] = static_cast<unsigned char>(i);
  }
  for (const size_t length : {size_t{4097}, size_t{511}}) {
    data = static_cast<unsigned char*>(allocator.resize(data, length));
    if (!data) Fail("realloc");
    for (size_t i = 0; i < std::min(length, size_t{771}); ++i) {
      if (data[i] != static_cast<unsigned char>(i)) Fail("realloc prefix lost");
    }
  }
  allocator.release(data);
  void* aligned = nullptr;
  if (allocator.aligned(&aligned, 4096, 5017) != 0 || !aligned ||
      reinterpret_cast<uintptr_t>(aligned) % 4096 != 0) {
    Fail("posix_memalign alignment");
  }
  allocator.release(aligned);
}

void Snapshot(const char* phase) {
  FILE* file = std::fopen("/proc/self/smaps_rollup", "r");
  long rss = -1, pss = -1, swap = -1;
  if (file) {
    char line[256];
    while (std::fgets(line, sizeof(line), file)) {
      if (std::sscanf(line, "Rss: %ld", &rss) == 1) continue;
      if (std::sscanf(line, "Pss: %ld", &pss) == 1) continue;
      std::sscanf(line, "Swap: %ld", &swap);
    }
    std::fclose(file);
  }
  std::printf("%s_rss_kib=%ld\n%s_pss_kib=%ld\n%s_swap_kib=%ld\n",
              phase, rss, phase, pss, phase, swap);
}

using Handoff = std::array<Block, kHandoff>;

uint64_t Next(uint64_t& rng) {
  rng ^= rng << 13;
  rng ^= rng >> 7;
  rng ^= rng << 17;
  return rng;
}

size_t ChurnSize(uint64_t value) {
  if (value % 100 < 82) return 32 + ((value >> 8) % 481);
  if (value % 100 < 98) return 1024 + ((value >> 8) % 7169);
  return 16 * 1024 + ((value >> 8) % (16 * 1024 + 1));
}

long Micros(const timeval& time) {
  return time.tv_sec * 1000000L + time.tv_usec;
}

void Run(const Allocator& allocator, int rounds, int idle_ms) {
  std::array<Handoff, kWorkers> queues{};
  std::array<std::vector<long long>, kWorkers> samples{};
  std::barrier peers(static_cast<ptrdiff_t>(kWorkers));
  std::barrier phases(static_cast<ptrdiff_t>(kWorkers + 1));
  std::array<std::thread, kWorkers> threads;
  for (size_t worker = 0; worker < kWorkers; ++worker) {
    samples[worker].reserve(static_cast<size_t>(rounds) * 8);
    threads[worker] = std::thread([&, worker] {
      std::array<Block, kSlots> slots{};
      std::array<Block, kBurst> burst{};
      uint64_t rng = 0x12345678abcdeULL + worker;
      // Stable large-buffer layer with every other buffer replaced at intervals.
      // This leaves long-lived allocations intermixed with shorter-lived ones.
      phases.arrive_and_wait();  // start (all threads created)
      for (int round = 0; round < rounds; ++round) {
        if (round % 16 == 0) {
          for (size_t i = round == 0 ? 0 : 1; i < kBurst; i += round == 0 ? 1 : 2) {
            Release(allocator, burst[i]);
            const auto value = Next(rng);
            burst[i] = Make(allocator, 32768 + value % 229377,
                            static_cast<unsigned char>(value));
          }
        }
        for (size_t i = 0; i < kSlots; ++i) {
          const auto value = Next(rng);
          Block& block = slots[(value >> 32) % kSlots];
          const bool sample = i % 64 == 0;
          const auto started = sample ? Clock::now() : Clock::time_point{};
          Release(allocator, block);
          block = Make(allocator, ChurnSize(value), static_cast<unsigned char>(value));
          if (sample) {
            samples[worker].push_back(std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now() - started).count());
          }
        }
        for (Block& block : queues[worker]) {
          const auto value = Next(rng);
          block = Make(allocator, ChurnSize(value), static_cast<unsigned char>(value));
        }
        peers.arrive_and_wait();
        for (Block& block : queues[(worker + 1) % kWorkers]) Release(allocator, block);
        peers.arrive_and_wait();  // do not overwrite a queue before the consumer is done
      }
      phases.arrive_and_wait();  // all work finished, live allocations retained
      phases.arrive_and_wait();  // release only after live snapshot
      for (Block& block : slots) Release(allocator, block);
      for (Block& block : burst) Release(allocator, block);
    });
  }
  Snapshot("baseline");
  struct rusage before{}, after{};
  if (getrusage(RUSAGE_SELF, &before) != 0) Fail("getrusage");
  const auto started = Clock::now();
  phases.arrive_and_wait();
  phases.arrive_and_wait();
  const double elapsed = std::chrono::duration<double>(Clock::now() - started).count();
  if (getrusage(RUSAGE_SELF, &after) != 0) Fail("getrusage");
  Snapshot("live");
  phases.arrive_and_wait();
  for (auto& thread : threads) thread.join();
  Snapshot("drained");
  std::this_thread::sleep_for(std::chrono::milliseconds(idle_ms));
  Snapshot("idle");
  // Report quantiles after memory snapshots so aggregation does not skew them.
  std::vector<long long> latency;
  for (const auto& worker : samples) latency.insert(latency.end(), worker.begin(), worker.end());
  std::sort(latency.begin(), latency.end());
  const auto percentile = [&](size_t pct) { return latency[(latency.size() * pct + 99) / 100 - 1]; };
  const size_t lifetimes = kWorkers * (rounds * (kSlots + kHandoff) +
      kBurst + ((rounds - 1) / 16) * (kBurst / 2));
  std::printf("lifetimes=%zu\nhandoff_frees=%zu\nelapsed_seconds=%.9f\n"
              "lifetimes_per_second=%.3f\nsamples=%zu\np50_ns=%lld\np95_ns=%lld\np99_ns=%lld\n"
              "cpu_usec=%ld\npeak_rss_kib=%ld\nmajor_faults=%ld\nminor_faults=%ld\n",
              lifetimes, kWorkers * rounds * kHandoff, elapsed, lifetimes / elapsed,
              latency.size(), percentile(50), percentile(95), percentile(99),
              Micros(after.ru_utime) + Micros(after.ru_stime) - Micros(before.ru_utime) -
                  Micros(before.ru_stime),
              after.ru_maxrss, after.ru_majflt - before.ru_majflt, after.ru_minflt - before.ru_minflt);
}
}  // namespace

int main(int argc, char** argv) {
  if (argc != 4) Fail("use run_host_allocator_ab.py");
  const auto parse = [](const char* arg, long min, long max) {
    char* end = nullptr;
    const long n = std::strtol(arg, &end, 10);
    if (end == arg || *end != '\0' || n < min || n > max) Fail("invalid numeric argument");
    return static_cast<int>(n);
  };
  const int rounds = parse(argv[2], 1, 16384);
  const int idle_ms = parse(argv[3], 0, 30000);
  const long system_page_size = sysconf(_SC_PAGESIZE);
  if (system_page_size <= 0) Fail("invalid system page size");
  page_size = static_cast<size_t>(system_page_size);
  Limit(RLIMIT_CORE, 0);
  Limit(RLIMIT_AS, kAddressLimit);
  struct rlimit address_limit{};
  if (getrlimit(RLIMIT_AS, &address_limit) != 0) Fail("getrlimit");
  std::printf("address_limit_bytes=%llu\n", static_cast<unsigned long long>(address_limit.rlim_cur));

  const bool glibc = std::strcmp(argv[1], "glibc") == 0;
  const Allocator allocator{
      Symbol<decltype(Allocator::allocate)>("malloc", glibc ? nullptr : argv[1]),
      Symbol<decltype(Allocator::zero)>("calloc"), Symbol<decltype(Allocator::resize)>("realloc"),
      Symbol<decltype(Allocator::release)>("free"), Symbol<decltype(Allocator::aligned)>("posix_memalign")};
  if (glibc) {
    const auto version = Symbol<const char* (*)()>("gnu_get_libc_version");
    std::printf("allocator_version=%s\n", version());
  } else {
    const auto control = Symbol<int (*)(const char*, void*, size_t*, void*, size_t)>("mallctl");
    std::printf("allocator_version=%s\narenas=%u\ndirty_decay_ms=%zd\nmuzzy_decay_ms=%zd\n"
                "background_thread=%d\n",
                Option<const char*>(control, "version"), Option<unsigned>(control, "opt.narenas"),
                Option<ssize_t>(control, "opt.dirty_decay_ms"),
                Option<ssize_t>(control, "opt.muzzy_decay_ms"),
                Option<bool>(control, "opt.background_thread"));
  }
  Check(allocator);
  Run(allocator, rounds, idle_ms);
  std::puts("correctness=passed");
}
