#include "mocktail/graphics/etc2_decoder.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <cstdlib>
#include <pthread.h>
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
#include <immintrin.h>
#endif

#include <atomic>
#include <condition_variable>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <string>
#include <type_traits>
#include <vector>

#include <sched.h>

#include "texture-workers.h"

namespace mocktail::graphics {
namespace {

constexpr std::array<int, 8> kDistance = {3, 6, 11, 16, 23, 32, 41, 64};

// Indexed by (msb << 1) | lsb.
constexpr int kEtc1Modifiers[8][4] = {
    {2, 8, -2, -8},     {5, 17, -5, -17},   {9, 29, -9, -29},
    {13, 42, -13, -42}, {18, 60, -18, -60}, {24, 80, -24, -80},
    {33, 106, -33, -106}, {47, 183, -47, -183},
};

constexpr int kEacModifiers[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14},  {-3, -7, -10, -13, 2, 6, 9, 12},
    {-2, -5, -8, -13, 1, 4, 7, 12},  {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11},  {-3, -7, -9, -11, 2, 6, 8, 10},
    {-4, -7, -8, -11, 3, 6, 7, 10},  {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9},   {-2, -5, -8, -10, 1, 4, 7, 9},
    {-2, -4, -8, -10, 1, 3, 7, 9},   {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9},   {-1, -2, -3, -10, 0, 1, 2, 9},
    {-4, -6, -8, -9, 3, 5, 7, 8},    {-3, -5, -7, -9, 2, 4, 6, 8},
};

std::uint8_t Clamp255(int value) {
  return static_cast<std::uint8_t>(std::clamp(value, 0, 255));
}

int Expand4(int value) { return (value << 4) | value; }
int Expand5(int value) { return (value << 3) | (value >> 2); }
int Expand6(int value) { return (value << 2) | (value >> 4); }
int Expand7(int value) { return (value << 1) | (value >> 6); }

inline std::uint32_t MakeRgba32(int r, int g, int bl, int a) {
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
  __m128i v = _mm_set_epi32(a, bl, g, r);
  __m128i p16 = _mm_packs_epi32(v, v);
  __m128i p8 = _mm_packus_epi16(p16, p16);
  return static_cast<std::uint32_t>(_mm_cvtsi128_si32(p8));
#else
  return static_cast<std::uint32_t>(Clamp255(r)) |
         (static_cast<std::uint32_t>(Clamp255(g)) << 8) |
         (static_cast<std::uint32_t>(Clamp255(bl)) << 16) |
         (static_cast<std::uint32_t>(static_cast<std::uint8_t>(a)) << 24);
#endif
}

#if defined(__SSSE3__) || defined(__x86_64__) || defined(_M_X64)
struct ColumnShuffleTable {
  alignas(16) std::uint8_t masks[256][16];
  constexpr ColumnShuffleTable() : masks{} {
    for (int m = 0; m < 16; ++m) {
      for (int l = 0; l < 16; ++l) {
        const int idx = (m << 4) | l;
        for (int p = 0; p < 4; ++p) {
          const int color_idx = (((m >> p) & 1) << 1) | ((l >> p) & 1);
          for (int b = 0; b < 4; ++b) {
            masks[idx][p * 4 + b] = static_cast<std::uint8_t>(color_idx * 4 + b);
          }
        }
      }
    }
  }
};
inline constexpr ColumnShuffleTable kColShuffleTable{};
#endif

// Compile the same decoder twice to keep SSSE3 out of the baseline path.
// This avoids both a per-block feature check and illegal instructions on
// old x86-64 CPUs. The scalar palette path still uses baseline SSE2 where
// available for packing and planar interpolation.
#define AYAZ_RGB_TARGET
#define AYAZ_RGB_DECODE DecodeRgbBlockBaseline
#define AYAZ_RGB_SHUFFLE 0
#include "etc2-rgb-block.inc"
#undef AYAZ_RGB_TARGET
#undef AYAZ_RGB_DECODE
#undef AYAZ_RGB_SHUFFLE

#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
#define AYAZ_RGB_TARGET __attribute__((target("ssse3")))
#define AYAZ_RGB_DECODE DecodeRgbBlockSsse3
#define AYAZ_RGB_SHUFFLE 1
#include "etc2-rgb-block.inc"
#undef AYAZ_RGB_TARGET
#undef AYAZ_RGB_DECODE
#undef AYAZ_RGB_SHUFFLE
#endif

using RgbDecoder = void (*)(const std::uint8_t*, bool, std::uint32_t*);
RgbDecoder SelectRgbDecoder() {
#if (defined(__GNUC__) || defined(__clang__)) && defined(__x86_64__)
  const char* baseline = std::getenv("AYAZ_ETC2_BASELINE_RGB");
  if ((!baseline || std::strcmp(baseline, "1") != 0) &&
      __builtin_cpu_supports("ssse3")) {
    return DecodeRgbBlockSsse3;
  }
#endif
  return DecodeRgbBlockBaseline;
}

// EAC 3-bit index for column-major texel (x * 4 + y).
inline std::uint64_t ReadEacBits(const std::uint8_t* b) {
  std::uint64_t bits = 0;
  for (int i = 2; i < 8; ++i) {
    bits = (bits << 8) | b[i];
  }
  return bits;
}

inline int EacIndexFromBits(std::uint64_t bits, int texel) {
  return static_cast<int>((bits >> (45 - texel * 3)) & 7);
}

// Exact EAC alpha: two groups of eight texels, with 3-bit palette indices
// extracted in parallel. Keep the original scalar path for older CPUs.
inline void ApplyEacAlphaScalar(const std::uint8_t* block,
                                std::uint32_t* cols) {
  const std::uint64_t bits = ReadEacBits(block);
  const int multiplier = block[1] >> 4;
  const auto& table = kEacModifiers[block[1] & 15];
  std::uint8_t palette[8];
  for (int i = 0; i < 8; ++i) {
    palette[i] = Clamp255(block[0] + table[i] * multiplier);
  }
  for (int i = 0; i < 16; ++i) {
    cols[i] = (cols[i] & 0x00ffffffU) |
              (static_cast<std::uint32_t>(palette[EacIndexFromBits(bits, i)])
               << 24);
  }
}

#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
// Eight palette entries, 16 selectors, and four RGBA vectors. The selector
// groups use 16-bit multiply/shift instead of AVX2 variable shifts.
__attribute__((target("ssse3")))
void ApplyEacAlphaSsse3(const std::uint8_t* block, std::uint32_t* cols) {
  const auto bits = ReadEacBits(block);
  const auto* table = kEacModifiers[block[1] & 15];
  const auto modifiers = _mm_packs_epi32(
      _mm_loadu_si128(reinterpret_cast<const __m128i*>(table)),
      _mm_loadu_si128(reinterpret_cast<const __m128i*>(table + 4)));
  const auto values = _mm_add_epi16(
      _mm_set1_epi16(block[0]),
      _mm_mullo_epi16(modifiers, _mm_set1_epi16(block[1] >> 4)));
  const auto palette = _mm_packus_epi16(values, values);
  const auto group0 = static_cast<short>((bits >> 36) & 0xfff);
  const auto group1 = static_cast<short>((bits >> 24) & 0xfff);
  const auto group2 = static_cast<short>((bits >> 12) & 0xfff);
  const auto group3 = static_cast<short>(bits & 0xfff);
  const auto shifts = _mm_setr_epi16(16, 128, 1024, 8192,
                                     16, 128, 1024, 8192);
  const auto low = _mm_srli_epi16(_mm_mullo_epi16(
      _mm_setr_epi16(group0, group0, group0, group0,
                     group1, group1, group1, group1), shifts), 13);
  const auto high = _mm_srli_epi16(_mm_mullo_epi16(
      _mm_setr_epi16(group2, group2, group2, group2,
                     group3, group3, group3, group3), shifts), 13);
  const auto alpha = _mm_shuffle_epi8(palette, _mm_packus_epi16(low, high));
  const auto zero = _mm_setzero_si128();
  const auto rgb = _mm_set1_epi32(0x00ffffff);
  const auto a0 = _mm_unpacklo_epi8(zero, alpha);
  const auto a1 = _mm_unpackhi_epi8(zero, alpha);
  const __m128i channels[] = {
      _mm_unpacklo_epi16(zero, a0), _mm_unpackhi_epi16(zero, a0),
      _mm_unpacklo_epi16(zero, a1), _mm_unpackhi_epi16(zero, a1)};
  for (unsigned row = 0; row < 4; ++row) {
    auto* pixels = reinterpret_cast<__m128i*>(cols + row * 4);
    _mm_storeu_si128(pixels,
        _mm_or_si128(_mm_and_si128(_mm_loadu_si128(pixels), rgb),
                     channels[row]));
  }
}

__attribute__((target("avx2")))
void ApplyEacAlphaAvx2(const std::uint8_t* block, std::uint32_t* cols) {
  const std::uint64_t bits = ReadEacBits(block);
  const __m256i rgb = _mm256_set1_epi32(0x00ffffff);
  const __m256i shifts = _mm256_setr_epi32(21, 18, 15, 12, 9, 6, 3, 0);
  const __m256i index_mask = _mm256_set1_epi32(7);
  const __m256i modifiers = _mm256_loadu_si256(
      reinterpret_cast<const __m256i*>(kEacModifiers[block[1] & 15]));
  const __m256i values = _mm256_add_epi32(
      _mm256_set1_epi32(block[0]),
      _mm256_mullo_epi32(modifiers, _mm256_set1_epi32(block[1] >> 4)));
  const __m256i palette = _mm256_slli_epi32(
      _mm256_min_epi32(_mm256_max_epi32(values, _mm256_setzero_si256()),
                       _mm256_set1_epi32(255)), 24);
  for (unsigned half = 0; half < 2; ++half) {
    const auto part = static_cast<std::uint32_t>(
        half == 0 ? bits >> 24 : bits & 0xffffffU);
    const __m256i indices = _mm256_and_si256(
        _mm256_srlv_epi32(_mm256_set1_epi32(part), shifts), index_mask);
    const __m256i pixels = _mm256_loadu_si256(
        reinterpret_cast<const __m256i*>(cols + half * 8));
    _mm256_storeu_si256(reinterpret_cast<__m256i*>(cols + half * 8),
        _mm256_or_si256(_mm256_and_si256(pixels, rgb),
                        _mm256_permutevar8x32_epi32(palette, indices)));
  }
}
#endif

using EacAlphaDecoder = void (*)(const std::uint8_t*, std::uint32_t*);

EacAlphaDecoder SelectEacAlphaDecoder() {
#if (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
  // The override is useful for exact fallback comparisons and diagnostics.
  const char* scalar = std::getenv("AYAZ_ETC2_SCALAR_ALPHA");
  if (!scalar || std::strcmp(scalar, "1") != 0) {
    if (__builtin_cpu_supports("avx2")) return ApplyEacAlphaAvx2;
    if (__builtin_cpu_supports("ssse3")) return ApplyEacAlphaSsse3;
  }
#endif
  return ApplyEacAlphaScalar;
}

inline std::uint16_t DecodeR11Modifier(const std::uint8_t* b, int multiplier,
                                       const int* modifier_table,
                                       int modifier_idx, bool is_signed) {
  const int modifier = modifier_table[modifier_idx];
  const int scaled = multiplier != 0 ? modifier * multiplier * 8 : modifier;
  if (!is_signed) {
    const int value = std::clamp(b[0] * 8 + 4 + scaled, 0, 2047);
    return static_cast<std::uint16_t>((value << 5) | (value >> 6));
  }
  const int base = std::max(-127, static_cast<int>(static_cast<std::int8_t>(b[0])));
  const int value = std::clamp(base * 8 + scaled, -1023, 1023);
  const int magnitude = value < 0 ? -value : value;
  const int expanded = (magnitude << 5) | (magnitude >> 5);
  return static_cast<std::uint16_t>(
      static_cast<std::int16_t>(value < 0 ? -expanded : expanded));
}

// EAC selectors are column-major. Full interior blocks can use constant
// shifts and fixed-width row writes instead of per-texel bounds checks and
// a runtime channel loop. The odd edge path below remains byte-oriented.
template <int Y, int X>
inline std::uint32_t EacRowTexel(const std::uint64_t* bits,
                                const std::uint16_t (*palette)[8],
                                bool rg) {
  constexpr int shift = 45 - (X * 4 + Y) * 3;
  const auto r = palette[0][(bits[0] >> shift) & 7];
  if (!rg) return r;
  return static_cast<std::uint32_t>(r) |
         (static_cast<std::uint32_t>(palette[1][(bits[1] >> shift) & 7]) << 16);
}

template <int Y, bool Rg>
inline void StoreEacRow(std::uint8_t* row, const std::uint64_t* bits,
                        const std::uint16_t (*palette)[8]) {
  using Pixel = std::conditional_t<Rg, std::uint32_t, std::uint16_t>;
  const Pixel pixels[4] = {
      static_cast<Pixel>(EacRowTexel<Y, 0>(bits, palette, Rg)),
      static_cast<Pixel>(EacRowTexel<Y, 1>(bits, palette, Rg)),
      static_cast<Pixel>(EacRowTexel<Y, 2>(bits, palette, Rg)),
      static_cast<Pixel>(EacRowTexel<Y, 3>(bits, palette, Rg))};
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
  std::memcpy(row, pixels, sizeof(pixels));
#else
  for (unsigned x = 0; x < 4; ++x) {
    for (unsigned byte = 0; byte < sizeof(Pixel); ++byte) {
      row[x * sizeof(Pixel) + byte] =
          static_cast<std::uint8_t>(pixels[x] >> (byte * 8));
    }
  }
#endif
}

template <bool Rg>
inline void StoreEacBlock(std::uint8_t* dst, std::size_t stride,
                          const std::uint64_t* bits,
                          const std::uint16_t (*palette)[8]) {
  StoreEacRow<0, Rg>(dst, bits, palette);
  StoreEacRow<1, Rg>(dst + stride, bits, palette);
  StoreEacRow<2, Rg>(dst + stride * 2, bits, palette);
  StoreEacRow<3, Rg>(dst + stride * 3, bits, palette);
}

}  // namespace

std::size_t EtcBlockBytes(EtcFormat format) {
  switch (format) {
    case EtcFormat::kEtc2Rgba8:
    case EtcFormat::kEacRg11:
    case EtcFormat::kEacRg11Signed:
      return 16;
    default:
      return 8;
  }
}

std::size_t EtcDecodedTexelBytes(EtcFormat format) {
  switch (format) {
    case EtcFormat::kEacR11:
    case EtcFormat::kEacR11Signed:
      return 2;
    default:
      return 4;
  }
}

namespace {

// Upper bound for a band, except when a single row is wider.
constexpr std::uint64_t kBlocksPerBand = 4096;
// Require useful work for every participant before waking a helper.
constexpr std::uint64_t kBlocksPerDecodeWorker = 1024;
constexpr std::uint64_t kMinimumDecodeBand = 512;

unsigned CountPhysicalCores(const cpu_set_t& allowed) {
  // The first sibling identifies the core even when that CPU is disallowed.
  std::set<unsigned> cores;
  for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu) {
    if (!CPU_ISSET(cpu, &allowed)) continue;
    std::ifstream topology("/sys/devices/system/cpu/cpu" +
                           std::to_string(cpu) + "/topology/thread_siblings_list");
    unsigned first_sibling = 0;
    if (!(topology >> first_sibling)) return 0;
    cores.insert(first_sibling);
    if (cores.size() > kMaxTextureWorkers) break;
  }
  return static_cast<unsigned>(cores.size());
}

bool ImageFits(EtcFormat format, const std::uint8_t* source,
               std::size_t source_bytes, std::uint32_t width,
               std::uint32_t height, const std::uint8_t* destination,
               std::size_t destination_bytes) {
  if (source == nullptr || destination == nullptr || width == 0 ||
      height == 0) {
    return false;
  }
  const std::uint64_t blocks_wide = (static_cast<std::uint64_t>(width) + 3) / 4;
  const std::uint64_t blocks_high =
      (static_cast<std::uint64_t>(height) + 3) / 4;
  return blocks_wide * blocks_high * EtcBlockBytes(format) <= source_bytes &&
         static_cast<std::uint64_t>(width) * height *
                 EtcDecodedTexelBytes(format) <=
             destination_bytes;
}

}  // namespace

unsigned DetectTextureWorkers(const char* value) {
  const unsigned requested = ParseTextureWorkers(value);
  if (requested == 1) return 1;

  cpu_set_t allowed;
  if (sched_getaffinity(0, sizeof(allowed), &allowed) != 0) {
    // An unknown affinity mask must not turn a restricted process loose.
    return 1;
  }
  const auto logical = static_cast<unsigned>(CPU_COUNT(&allowed));
  const unsigned physical = requested == 0 && logical > 1
                                ? CountPhysicalCores(allowed)
                                : 0;
  return ResolveTextureWorkers(requested, logical, physical);
}

bool DecodeEtcImage(EtcFormat format, const std::uint8_t* source,
                    std::size_t source_bytes, std::uint32_t width,
                    std::uint32_t height, std::uint8_t* destination,
                    std::size_t destination_bytes) {
  return DecodeEtcImageBlockRows(format, source, source_bytes, width, height, 0,
                                 (height + 3) / 4, destination,
                                 destination_bytes);
}

namespace {

void DecodeWholeJobs(EtcDecodeJob* jobs, std::size_t count) {
  for (std::size_t i = 0; i < count; ++i) {
    auto& job = jobs[i];
    if (job.ok) {
      job.ok = DecodeEtcImage(job.format, job.source, job.source_bytes,
                              job.width, job.height, job.destination,
                              job.destination_bytes);
    }
  }
}

struct DecodeBand {
  EtcDecodeJob* job;
  std::size_t whole_jobs;
  std::uint32_t first_block_row;
  std::uint32_t block_row_count;
};

struct DecodeBandQueue {
  std::vector<DecodeBand> bands;
  std::atomic<std::size_t> next{0};

  void Run() {
    for (;;) {
      const std::size_t index = next.fetch_add(1, std::memory_order_relaxed);
      if (index >= bands.size()) return;
      const DecodeBand& band = bands[index];
      if (band.whole_jobs != 0) {
        DecodeWholeJobs(band.job, band.whole_jobs);
        continue;
      }
      const EtcDecodeJob& job = *band.job;
      DecodeEtcImageBlockRows(job.format, job.source, job.source_bytes,
                              job.width, job.height, band.first_block_row,
                              band.block_row_count, job.destination,
                              job.destination_bytes);
    }
  }
};

// Decode workers outlive the batches that use them: creating and joining a
// thread per batch costs more than decoding a small one. The threads park on
// a condition variable and are never joined, so the pool is leaked at exit.
class DecodePool {
 public:
  static DecodePool& Instance() {
    static DecodePool* pool = new DecodePool();
    return *pool;
  }

  // Each call owns its context and completion state. Simultaneous batches
  // can borrow idle helpers instead of forcing a busy batch onto one caller.
  // The pool remains bounded and no caller waits for a helper reservation.
  bool Run(void (*run)(void*), void* context, std::size_t workers) {
    if (workers < 2) return false;
    Batch batch(run, context);
    std::size_t helpers = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      const std::size_t wanted =
          std::min(workers - 1, kHelperLimit);
      ReserveLocked(std::min(reserved_ + wanted, kHelperLimit));
      helpers = std::min(wanted, threads_ - reserved_);
      if (helpers == 0) return false;
      batch.remaining = helpers;
      reserved_ += helpers;
      for (std::size_t i = 0; i < helpers; ++i) {
        pending_[pending_count_++] = &batch;
      }
    }
    for (std::size_t i = 0; i < helpers; ++i) ready_.notify_one();
    run(context);
    std::unique_lock<std::mutex> lock(batch.mutex);
    batch.done.wait(lock, [&batch] { return batch.remaining == 0; });
    return true;
  }

 private:
  static constexpr std::size_t kHelperLimit = kMaxTextureWorkers - 1;
  struct Batch {
    Batch(void (*callback)(void*), void* value)
        : run(callback), context(value) {}
    void (*run)(void*);
    void* context;
    std::mutex mutex;
    std::condition_variable done;
    std::size_t remaining = 0;
  };

  DecodePool() = default;

  // Called with mutex_ held. A failed pthread_create leaves the remaining
  // work on existing workers or on the caller.
  void ReserveLocked(std::size_t wanted) {
    while (threads_ < wanted) {
      pthread_t worker;
      if (pthread_create(&worker, nullptr, &DecodePool::RunWorker, this) != 0) {
        break;
      }
      pthread_detach(worker);
      ++threads_;
    }
  }

  static void* RunWorker(void* pool) {
    static_cast<DecodePool*>(pool)->WorkerLoop();
    return nullptr;
  }

  void WorkerLoop() {
    for (;;) {
      Batch* batch;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        ready_.wait(lock, [this] { return pending_count_ != 0; });
        batch = pending_[--pending_count_];
      }
      batch->run(batch->context);
      {
        std::lock_guard<std::mutex> lock(mutex_);
        --reserved_;
      }
      {
        // The caller cannot destroy its stack-owned Batch until the last
        // helper drops this lock. Do not access batch after this block.
        std::lock_guard<std::mutex> lock(batch->mutex);
        if (--batch->remaining == 0) batch->done.notify_one();
      }
    }
  }

  std::mutex mutex_;
  std::condition_variable ready_;
  std::array<Batch*, kHelperLimit> pending_{};
  std::size_t pending_count_ = 0;
  std::size_t reserved_ = 0;
  std::size_t threads_ = 0;
};

}  // namespace

void DecodeEtcJobs(EtcDecodeJob* jobs, std::size_t count,
                   unsigned worker_count) {
  if (jobs == nullptr) {
    return;
  }
  // ETC blocks are 4x4. Widen before rounding to avoid wrapping huge sizes.
  const auto blocks = [](std::uint32_t size) {
    return static_cast<std::uint32_t>((std::uint64_t{size} + 3) / 4);
  };
  std::uint64_t total = 0;
  for (std::size_t i = 0; i < count; ++i) {
    auto& job = jobs[i];
    job.ok = ImageFits(job.format, job.source, job.source_bytes, job.width,
                       job.height, job.destination, job.destination_bytes);
    if (job.ok) total += std::uint64_t{blocks(job.width)} * blocks(job.height);
  }
  if (total == 0) return;
  const unsigned workers = TextureBatchWorkers(
      worker_count, worker_count, total, kBlocksPerDecodeWorker);
  if (workers == 1) {
    DecodeWholeJobs(jobs, count);
    return;
  }

  // Claim tiny jobs together, while still splitting a large image by rows.
  constexpr unsigned kBandsPerWorker = 3;
  const auto target = std::clamp<std::uint64_t>(
      total / (workers * kBandsPerWorker), kMinimumDecodeBand, kBlocksPerBand);
  DecodeBandQueue queue;
  queue.bands.reserve(total / target + workers);
  std::size_t first = 0;
  std::uint64_t pending = 0;
  const auto flush = [&](std::size_t end) {
    if (pending != 0) queue.bands.push_back({jobs + first, end - first, 0, 0});
    pending = 0;
    first = end;
  };
  for (std::size_t i = 0; i < count; ++i) {
    auto& job = jobs[i];
    if (!job.ok) continue;
    const auto width = blocks(job.width);
    const auto height = blocks(job.height);
    const auto work = std::uint64_t{width} * height;
    if (work <= target) {
      if (pending + work > target) flush(i);
      pending += work;
      continue;
    }
    flush(i);
    first = i + 1;
    const auto rows = static_cast<std::uint32_t>(
        std::max<std::uint64_t>(1, target / width));
    for (std::uint32_t row = 0; row < height; row += rows) {
      queue.bands.push_back({&job, 0, row, std::min(rows, height - row)});
    }
  }
  flush(count);
  const auto threads = std::min<std::size_t>(workers, queue.bands.size());
  RunOnDecodeWorkers(
      [](void* context) { static_cast<DecodeBandQueue*>(context)->Run(); },
      &queue, static_cast<unsigned>(threads));
}

void RunOnDecodeWorkers(void (*run)(void*), void* context,
                        unsigned worker_count) {
  if (run == nullptr) {
    return;
  }
  // If no helper is available, the caller drains the whole batch. Other
  // active batches never block this reservation.
  if (worker_count < 2 ||
      !DecodePool::Instance().Run(run, context, worker_count)) {
    run(context);
  }
}

bool DecodeEtcImageBlockRows(EtcFormat format, const std::uint8_t* source,
                             std::size_t source_bytes, std::uint32_t width,
                             std::uint32_t height,
                             std::uint32_t first_block_row,
                             std::uint32_t block_row_count,
                             std::uint8_t* destination,
                             std::size_t destination_bytes) {
  if (!ImageFits(format, source, source_bytes, width, height, destination,
                 destination_bytes)) {
    return false;
  }
  const std::uint64_t blocks_wide = (static_cast<std::uint64_t>(width) + 3) / 4;
  const std::uint64_t blocks_high =
      (static_cast<std::uint64_t>(height) + 3) / 4;
  if (static_cast<std::uint64_t>(first_block_row) + block_row_count >
      blocks_high) {
    return false;
  }
  const std::size_t texel_bytes = EtcDecodedTexelBytes(format);
  const std::size_t block_bytes = EtcBlockBytes(format);

  alignas(16) std::uint32_t cols[16];
  const std::uint64_t end_block_row =
      static_cast<std::uint64_t>(first_block_row) + block_row_count;
  const bool is_rgba_family = (format == EtcFormat::kEtc2Rgb8 ||
                               format == EtcFormat::kEtc2Rgb8A1 ||
                               format == EtcFormat::kEtc2Rgba8);

  static const EacAlphaDecoder apply_alpha = SelectEacAlphaDecoder();
  static const RgbDecoder decode_rgb = SelectRgbDecoder();

  for (std::uint64_t by = first_block_row; by < end_block_row; ++by) {
    for (std::uint64_t bx = 0; bx < blocks_wide; ++bx) {
      const std::uint8_t* block =
          source + (by * blocks_wide + bx) * block_bytes;
      const bool interior = (by * 4 + 4 <= height) && (bx * 4 + 4 <= width);

      if (is_rgba_family) {
        if (format == EtcFormat::kEtc2Rgb8 || format == EtcFormat::kEtc2Rgb8A1) {
          decode_rgb(block, format == EtcFormat::kEtc2Rgb8A1, cols);
        } else {
          decode_rgb(block + 8, false, cols);
          apply_alpha(block, cols);
        }

        if (interior) {
          std::uint32_t* dst_row = reinterpret_cast<std::uint32_t*>(
              destination + (by * 4 * width + bx * 4) * 4);
#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)
          __m128 r0 = _mm_load_ps(reinterpret_cast<const float*>(cols));
          __m128 r1 = _mm_load_ps(reinterpret_cast<const float*>(cols + 4));
          __m128 r2 = _mm_load_ps(reinterpret_cast<const float*>(cols + 8));
          __m128 r3 = _mm_load_ps(reinterpret_cast<const float*>(cols + 12));
          _MM_TRANSPOSE4_PS(r0, r1, r2, r3);
          _mm_storeu_ps(reinterpret_cast<float*>(dst_row), r0);
          dst_row += width;
          _mm_storeu_ps(reinterpret_cast<float*>(dst_row), r1);
          dst_row += width;
          _mm_storeu_ps(reinterpret_cast<float*>(dst_row), r2);
          dst_row += width;
          _mm_storeu_ps(reinterpret_cast<float*>(dst_row), r3);
#else
          for (int y = 0; y < 4; ++y) {
            dst_row[0] = cols[y];
            dst_row[1] = cols[4 + y];
            dst_row[2] = cols[8 + y];
            dst_row[3] = cols[12 + y];
            dst_row += width;
          }
#endif
        } else {
          for (std::uint32_t y = 0; y < 4 && by * 4 + y < height; ++y) {
            for (std::uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x) {
              const int texel = static_cast<int>(x * 4 + y);
              std::uint32_t* out = reinterpret_cast<std::uint32_t*>(
                  destination + ((by * 4 + y) * width + bx * 4 + x) * 4);
              *out = cols[texel];
            }
          }
        }
      } else {
        const bool is_signed = format == EtcFormat::kEacR11Signed ||
                               format == EtcFormat::kEacRg11Signed;
        const int channels = static_cast<int>(texel_bytes / 2);
        std::uint64_t channel_bits[2] = {0, 0};
        std::uint16_t channel_palette[2][8];
        for (int c = 0; c < channels; ++c) {
          const std::uint8_t* cb = block + c * 8;
          channel_bits[c] = ReadEacBits(cb);
          const int mult = cb[1] >> 4;
          const int* table = kEacModifiers[cb[1] & 15];
          for (int i = 0; i < 8; ++i) {
            channel_palette[c][i] =
                DecodeR11Modifier(cb, mult, table, i, is_signed);
          }
        }
        if (interior) {
          auto* dst = destination + (by * 4 * width + bx * 4) * texel_bytes;
          const auto stride = std::size_t{width} * texel_bytes;
          if (channels == 1) {
            StoreEacBlock<false>(dst, stride, channel_bits, channel_palette);
          } else {
            StoreEacBlock<true>(dst, stride, channel_bits, channel_palette);
          }
          continue;
        }
        for (std::uint32_t y = 0; y < 4 && by * 4 + y < height; ++y) {
          for (std::uint32_t x = 0; x < 4 && bx * 4 + x < width; ++x) {
            const int texel = static_cast<int>(x * 4 + y);
            std::uint8_t* out =
                destination + ((by * 4 + y) * width + bx * 4 + x) * texel_bytes;
            for (int channel = 0; channel < channels; ++channel) {
              const std::uint16_t value =
                  channel_palette[channel][EacIndexFromBits(channel_bits[channel],
                                                            texel)];
              out[channel * 2] = static_cast<std::uint8_t>(value);
              out[channel * 2 + 1] = static_cast<std::uint8_t>(value >> 8);
            }
          }
        }
      }
    }
  }
  return true;
}

}  // namespace mocktail::graphics
