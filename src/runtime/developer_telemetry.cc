#include "mocktail/developer-telemetry.h"
#include "io_pressure.h"

#include <algorithm>
#include <charconv>
#include <cerrno>
#include <ctime>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <locale>
#include <map>
#include <optional>
#include <sstream>
#include <string>
#include <vector>
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <unistd.h>

#define JSON_NOEXCEPTION 1
#include <nlohmann/json.hpp>

#ifndef MOCKTAIL_PROJECT_VERSION
#define MOCKTAIL_PROJECT_VERSION "unknown"
#endif
#ifndef MOCKTAIL_BUILD_GIT_COMMIT
#define MOCKTAIL_BUILD_GIT_COMMIT "unknown"
#endif
#ifndef MOCKTAIL_BUILD_GIT_DIRTY
#define MOCKTAIL_BUILD_GIT_DIRTY "unknown"
#endif
#ifndef MOCKTAIL_BUILD_TYPE
#define MOCKTAIL_BUILD_TYPE "unknown"
#endif

namespace mocktail::telemetry {
namespace {
using Json = nlohmann::json;
using U64 = std::uint64_t;
constexpr U64 kMaxFileBytes = 16 * 1024 * 1024;
constexpr unsigned kMaxTasks = 512;
constexpr unsigned kMaxGpus = 8;
constexpr const char* kNames[] = {
    "present", "submit", "acquire", "fence", "semaphore", "barrier",
    "descriptor", "upload", "decode", "jni_lock", "jni_state", "pipeline"};
static_assert(std::size(kNames) == kMetrics);

// Keep the bridge's address valid even after Stop: cached adapter pointers
// can still be held by late guest workers. A player has one native session.
Counters& GlobalCounters() {
  static auto* counters = new Counters;
  return *counters;
}

U64 Load(const std::atomic<U64>& counter) {
  return counter.load(std::memory_order_relaxed);
}

std::optional<U64> Number(const std::filesystem::path& path) {
  std::ifstream in(path);
  U64 value;
  if (in >> value) return value;
  return std::nullopt;
}

void Set(Json& object, const char* key, std::optional<U64> value) {
  if (value) object[key] = *value;
}

bool Digits(std::string_view s) {
  return !s.empty() && std::all_of(s.begin(), s.end(),
                                  [](char c) { return c >= '0' && c <= '9'; });
}

U64 TimevalNs(const timeval& t) {
  return U64(t.tv_sec) * 1'000'000'000ULL + U64(t.tv_usec) * 1000;
}

// Strictly allowlisted launch controls. Do not copy arbitrary environment
// values, JSON client settings, usernames, command lines or paths.
Json LaunchControls() {
  Json result = Json::object();
  const auto choice = [&](const char* name, std::initializer_list<const char*> choices) {
    if (const char* value = std::getenv(name)) {
      for (const char* allowed : choices) {
        if (std::string_view(value) == allowed) { result[name] = allowed; break; }
      }
    }
  };
  choice("MOCKTAIL_GRAPHICS_BACKEND", {"direct-vulkan", "angle", "opengl", "auto"});
  choice("MOCKTAIL_ENGINE_PUMP_REST", {"sleep", "spin", "tpause"});
  choice("MOCKTAIL_VSYNC", {"auto", "on", "off"});
  choice("MOCKTAIL_ETC2_BC_TRANSCODE", {"0", "1"});
  choice("MOCKTAIL_ETC2_ENCODE_BUDGET", {"0", "1"});
  choice("MOCKTAIL_SMALL_TEXTURE_UPSCALE", {"0", "1"});
  choice("AYAZ_TEXTURE_WORKERS", {"auto", "1", "2", "3", "4", "5", "6", "7", "8"});
  choice("AYAZ_TEXTURE_WORKER_RESERVE", {"1", "2"});
  for (const char* name : {"NIGHTCAP_HOST_FPS", "MOCKTAIL_WIN_WIDTH", "MOCKTAIL_WIN_HEIGHT"}) {
    const char* value = std::getenv(name);
    if (!value) continue;
    const std::string_view field(value);
    if (field.size() > 5 || !Digits(field)) continue;
    unsigned number = 0;
    if (std::from_chars(field.data(), field.data() + field.size(), number).ec ==
        std::errc{} && number > 0 && number <= 32768) result[name] = number;
  }
  return result;
}

Json Process() {
  Json result = Json::object();
  rusage usage{};
  if (getrusage(RUSAGE_SELF, &usage) == 0) {
    result = {{"user_ns", TimevalNs(usage.ru_utime)},
              {"system_ns", TimevalNs(usage.ru_stime)},
              {"peak_rss_kib", usage.ru_maxrss},
              {"minor_faults", usage.ru_minflt}, {"major_faults", usage.ru_majflt},
              {"voluntary_switches", usage.ru_nvcsw},
              {"involuntary_switches", usage.ru_nivcsw}};
  }
  // Numeric allowlist only: never copy process names, command lines or env.
  std::ifstream in("/proc/self/status");
  std::string line;
  while (std::getline(in, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    const auto key = line.substr(0, colon);
    const char* name = key == "VmRSS" ? "rss_kib" :
                       key == "VmSwap" ? "swap_kib" :
                       key == "Threads" ? "threads" : nullptr;
    if (!name) continue;
    std::istringstream parser(line.substr(colon + 1));
    U64 value;
    if (parser >> value) result[name] = value;
  }
  std::ifstream io("/proc/self/io");
  while (std::getline(io, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    const auto key = line.substr(0, colon);
    if (key != "read_bytes" && key != "write_bytes") continue;
    std::istringstream parser(line.substr(colon + 1));
    U64 value;
    if (parser >> value) result[key] = value;
  }
  return result;
}

Json SystemMemory() {
  Json result = Json::object();
  std::ifstream in("/proc/meminfo");
  std::string line;
  while (std::getline(in, line)) {
    const auto colon = line.find(':');
    if (colon == std::string::npos) continue;
    const auto key = line.substr(0, colon);
    const char* name = key == "MemTotal" ? "total_kib" :
                       key == "MemAvailable" ? "available_kib" :
                       key == "SwapFree" ? "swap_free_kib" : nullptr;
    if (!name) continue;
    std::istringstream parser(line.substr(colon + 1));
    U64 value;
    if (parser >> value) result[name] = value;
  }
  return result;
}

Json Pressure(const io::Pressure& pressure) {
  Json result = Json::object();
  if (pressure.some_avg) result["some_avg10_pct"] = *pressure.some_avg;
  if (pressure.full_avg) result["full_avg10_pct"] = *pressure.full_avg;
  return result;
}

Json IoWindow(const io::Snapshot& current, const io::Snapshot& prior, U64 now) {
  auto result = Pressure(current.pressure);
  result["monotonic_ns"] = now;
  const auto counter = [&](const std::string& name, io::Count value, io::Count old) {
    Set(result, (name + "_total").c_str(), value);
    Set(result, (name + "_delta").c_str(), io::Delta(value, old));
  };
  counter("some_us", current.pressure.some_us, prior.pressure.some_us);
  counter("full_us", current.pressure.full_us, prior.pressure.full_us);
  counter("swap_in_pages", current.swap_in, prior.swap_in);
  counter("swap_out_pages", current.swap_out, prior.swap_out);
  counter("major_faults", current.major_faults, prior.major_faults);
  return result;
}

struct Task {
  U64 start = 0, cpu_ticks = 0;
  std::optional<U64> wait_ns;
};
using Tasks = std::map<unsigned, Task>;

Tasks ReadTasks(bool& truncated) {
  Tasks tasks;
  std::error_code error;
  std::filesystem::directory_iterator it("/proc/self/task", error), end;
  for (; !error && it != end; it.increment(error)) {
    if (tasks.size() == kMaxTasks) { truncated = true; break; }
    const auto name = it->path().filename().string();
    if (!Digits(name)) continue;
    unsigned tid = 0;
    if (std::from_chars(name.data(), name.data() + name.size(), tid).ec !=
        std::errc{}) continue;
    std::ifstream stat(it->path() / "stat");
    std::string line;
    if (!std::getline(stat, line)) continue;
    const auto close = line.rfind(") ");
    if (close == std::string::npos) continue;
    std::istringstream fields(line.substr(close + 2));
    std::string field;
    U64 user = 0, system = 0, start = 0;
    bool valid = true;
    for (unsigned index = 3; index <= 22; ++index) {
      if (!(fields >> field)) { valid = false; break; }
      U64* target = index == 14 ? &user : index == 15 ? &system :
                    index == 22 ? &start : nullptr;
      if (target && std::from_chars(field.data(), field.data() + field.size(),
                                   *target).ec != std::errc{}) {
        valid = false; break;
      }
    }
    if (!valid) continue;
    Task task{start, user + system, {}};
    std::ifstream sched(it->path() / "schedstat");
    U64 run, wait;
    if (sched >> run >> wait && (run || wait)) task.wait_ns = wait;
    tasks.emplace(tid, task);
  }
  return tasks;
}

Json ThreadDeltas(const Tasks& previous, const Tasks& current, U64 elapsed,
                  long ticks) {
  struct Entry { unsigned tid; U64 cpu; std::optional<U64> wait; };
  std::vector<Entry> entries;
  if (ticks <= 0 || elapsed == 0) return Json::array();
  for (const auto& [tid, task] : current) {
    auto old = previous.find(tid);
    if (old == previous.end() || old->second.start != task.start ||
        task.cpu_ticks < old->second.cpu_ticks) continue;
    Entry entry{tid, task.cpu_ticks - old->second.cpu_ticks, {}};
    if (task.wait_ns && old->second.wait_ns &&
        *task.wait_ns >= *old->second.wait_ns)
      entry.wait = *task.wait_ns - *old->second.wait_ns;
    entries.push_back(entry);
  }
  std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
    return a.cpu > b.cpu;
  });
  Json result = Json::array();
  for (std::size_t i = 0; i < std::min<std::size_t>(8, entries.size()); ++i) {
    const auto& e = entries[i];
    Json item = {{"tid", e.tid},
                 {"cpu_pct", 100.0 * double(e.cpu) * 1e9 / ticks / elapsed}};
    if (e.wait) item["runnable_wait_ns"] = *e.wait;
    result.push_back(std::move(item));
  }
  return result;
}

Json Gpus() {
  Json result = Json::array();
  std::error_code error;
  std::filesystem::directory_iterator it("/sys/class/drm", error), end;
  for (; !error && it != end && result.size() < kMaxGpus; it.increment(error)) {
    const auto name = it->path().filename().string();
    if (name.rfind("card", 0) != 0 || !Digits(std::string_view(name).substr(4)))
      continue;
    const auto device = it->path() / "device";
    Json gpu = Json::object();
    Set(gpu, "busy_pct", Number(device / "gpu_busy_percent"));
    Set(gpu, "vram_used_bytes", Number(device / "mem_info_vram_used"));
    Set(gpu, "vram_total_bytes", Number(device / "mem_info_vram_total"));
    Set(gpu, "gtt_used_bytes", Number(device / "mem_info_gtt_used"));
    Set(gpu, "gtt_total_bytes", Number(device / "mem_info_gtt_total"));
    if (!gpu.empty()) {
      gpu["card"] = name;
      result.push_back(std::move(gpu));
    }
  }
  return result;
}

// Device-wide load is sampled more often than the disk report. Keep a
// per-card average and peak; never mix samples from different devices.
struct GpuWindow {
  struct Card {
    Json latest;
    U64 samples = 0, busy_sum = 0, busy_peak = 0, vram_peak = 0;
  };
  std::map<std::string, Card> cards;

  void Poll() {
    for (auto& gpu : Gpus()) {
      const auto name = gpu["card"].get<std::string>();
      if (cards.size() >= kMaxGpus && !cards.count(name)) continue;
      auto& card = cards[name];
      if (gpu.contains("busy_pct")) {
        const auto busy = gpu["busy_pct"].get<U64>();
        if (busy <= 100) {
          ++card.samples;
          card.busy_sum += busy;
          card.busy_peak = std::max(card.busy_peak, busy);
        }
      }
      if (gpu.contains("vram_used_bytes"))
        card.vram_peak = std::max(card.vram_peak, gpu["vram_used_bytes"].get<U64>());
      card.latest = std::move(gpu);
    }
  }

  Json Take() {
    Json result = Json::array();
    for (auto& [name, card] : cards) {
      if (card.samples) {
        card.latest["busy_samples"] = card.samples;
        card.latest["busy_avg_pct"] = double(card.busy_sum) / card.samples;
        card.latest["busy_peak_pct"] = card.busy_peak;
      }
      if (card.latest.contains("vram_used_bytes"))
        card.latest["vram_peak_bytes"] = card.vram_peak;
      result.push_back(std::move(card.latest));
    }
    cards.clear();
    return result;
  }
};

Json FrameStats(FrameBatch& batch) {
  // Choose the busiest presenter rather than counting multiple independent
  // present streams as physical display FPS. TIDs are local numeric IDs.
  std::map<unsigned, std::vector<U64>> streams;
  for (std::size_t i = 0; i < batch.count; ++i) {
    if (batch.items[i].ns > 0 && batch.items[i].ns <= kGapNs)
      streams[batch.items[i].thread].push_back(batch.items[i].ns);
  }
  Json result = {{"intervals_all", batch.count}, {"presenter_threads", streams.size()}};
  if (streams.empty()) return result;
  auto primary = std::max_element(streams.begin(), streams.end(),
      [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
  auto& values = primary->second;
  // Preserve chronological primary intervals at microsecond precision for
  // offline analysis across windows, including session-wide 0.1% lows.
  result["primary_interval_us"] = Json::array();
  for (U64 ns : values)
    result["primary_interval_us"].push_back(std::max<U64>(1, (ns + 500) / 1000));
  std::sort(values.begin(), values.end());
  const std::size_t n = values.size();
  U64 sum = 0;
  for (U64 ns : values) sum += ns;
  const auto quantile = [&](std::size_t numerator, std::size_t denominator) {
    const auto rank = (n * numerator + denominator - 1) / denominator;
    return values[rank - 1];
  };
  const auto low = [&](std::size_t denominator) {
    const std::size_t count = (n + denominator - 1) / denominator;
    U64 total = 0;
    for (std::size_t i = n - count; i < n; ++i) total += values[i];
    return 1e9 * count / double(total);
  };
  result["primary_tid"] = primary->first;
  result["intervals"] = n;
  result["fps"] = 1e9 * n / double(sum);
  result["mean_ns"] = double(sum) / n;
  result["p50_ns"] = quantile(1, 2);
  result["p95_ns"] = quantile(95, 100);
  result["max_ns"] = values.back();
  if (n >= 100) {
    result["p99_ns"] = quantile(99, 100);
    result["low_1pct_fps"] = low(100);
  }
  if (n >= 1000) {
    result["p999_ns"] = quantile(999, 1000);
    result["low_0_1pct_fps"] = low(1000);
  }
  result["over_33ms"] = std::count_if(values.begin(), values.end(),
                                     [](U64 ns) { return ns > 33'333'333; });
  result["over_50ms"] = std::count_if(values.begin(), values.end(),
                                     [](U64 ns) { return ns > 50'000'000; });
  return result;
}
}  // namespace

struct Session::Impl {
  Counters& counters = GlobalCounters();
  std::filesystem::path file_path;
  std::FILE* file = nullptr;
  U64 bytes = 0;
  std::mutex mutex;
  std::condition_variable ready;
  bool stop = false;
  bool running = false;
  bool failed = false;
  int exit_status = -1;
  pthread_t thread{};
  std::chrono::milliseconds interval{5000};
  Json launch_controls;

  bool Write(const Json& record) {
    if (failed || !file) return false;
    const auto line = record.dump();
    if (line.size() + 1 + 128 > kMaxFileBytes - bytes) {
      constexpr char footer[] =
          "{\"schema\":\"ayaz.telemetry.v1\",\"type\":\"stopped\",\"reason\":\"size_limit\"}\n";
      if (sizeof(footer) - 1 <= kMaxFileBytes - bytes) {
        (void)std::fwrite(footer, 1, sizeof(footer) - 1, file);
        (void)std::fflush(file);
      }
      failed = true;
      counters.active.store(false, std::memory_order_release);
      return false;
    }
    if (std::fwrite(line.data(), 1, line.size(), file) != line.size() ||
        std::fputc('\n', file) == EOF || std::fflush(file) != 0) {
      failed = true;
      counters.active.store(false, std::memory_order_release);
      return false;
    }
    bytes += line.size() + 1;
    return true;
  }

  void Run() {
    const U64 start = Clock();
    U64 previous_time = start;
    const auto ticks = sysconf(_SC_CLK_TCK);
    cpu_set_t affinity;
    CPU_ZERO(&affinity);
    const int cpus = sched_getaffinity(0, sizeof(affinity), &affinity) == 0
                         ? CPU_COUNT(&affinity) : 0;
    Json header = {{"schema", "ayaz.telemetry.v1"}, {"type", "header"},
        {"version", MOCKTAIL_PROJECT_VERSION}, {"commit", MOCKTAIL_BUILD_GIT_COMMIT},
        {"dirty", MOCKTAIL_BUILD_GIT_DIRTY}, {"build_type", MOCKTAIL_BUILD_TYPE},
        {"launch_controls", launch_controls},
        {"interval_ms", interval.count()}, {"sample_every", kSampleEvery},
        {"jni_sample_every", kJniSampleEvery},
        {"frame_capacity", kFrameCapacity}, {"gap_threshold_ns", kGapNs},
        {"allowed_cpus", cpus}, {"clock_ticks_per_second", ticks},
        {"max_file_bytes", kMaxFileBytes}, {"max_tasks_sampled", kMaxTasks},
        {"gpu_scope", "device-wide"}, {"gpu_poll_ms", 1000},
        {"timing_scope", "sampled_host_wall"},
        {"full_timing_categories", {"present", "decode", "pipeline"}},
        {"primary_intervals_unit", "microseconds"}};
    utsname platform{};
    if (uname(&platform) == 0) {
      header["architecture"] = platform.machine;
      header["kernel_release"] = platform.release;
    }
    if (!Write(header)) return;
    bool truncated = false;
    Tasks previous_tasks = ReadTasks(truncated);
    FrameBatch frame_batch;
    U64 sequence = 0, prior_drops = 0, prior_presents = 0, prior_gaps = 0,
        prior_errors = 0, prior_suboptimal = 0;
    std::array<U64, kMetrics> prior_samples{}, prior_ns{};
    U64 previous_cpu = Clock(CLOCK_THREAD_CPUTIME_ID);
    U64 previous_process_cpu = Clock(CLOCK_PROCESS_CPUTIME_ID);
    GpuWindow gpu_window;
    auto prior_io = io::Sample(io::Read());
    const auto gpu_interval = std::min(interval, std::chrono::milliseconds(1000));
    auto next_report = std::chrono::steady_clock::now() + interval;
    auto wake = next_report;
    while (true) {
      bool final;
      {
        std::unique_lock<std::mutex> lock(mutex);
        const auto next_tick = std::min(wake,
            std::chrono::steady_clock::now() + gpu_interval);
        ready.wait_until(lock, next_tick, [&] { return stop; });
        final = stop;
      }
      const U64 begin_cpu = Clock(CLOCK_THREAD_CPUTIME_ID);
      gpu_window.Poll();
      const auto tick = std::chrono::steady_clock::now();
      if (!final && tick < wake) continue;
      const auto pressure = io::Read();
      if (io::Defer(pressure.High(), final, tick - next_report)) {
        wake = std::min(next_report + std::chrono::seconds(1),
                        tick + std::chrono::milliseconds(250));
        continue;
      }
      next_report = std::chrono::steady_clock::now() + interval;
      wake = next_report;
      auto current_io = io::Sample(pressure);
      const U64 now = Clock();
      const U64 process_cpu = Clock(CLOCK_PROCESS_CPUTIME_ID);
      const U64 elapsed = now > previous_time ? now - previous_time : 0;
      counters.DrainFrames(frame_batch);
      Json frames = FrameStats(frame_batch);
      const auto delta = [](U64 value, U64& prior) {
        const U64 difference = value >= prior ? value - prior : 0;
        prior = value;
        return difference;
      };
      frames["presents"] = delta(Load(counters.presents), prior_presents);
      frames["dropped_intervals"] = delta(Load(counters.dropped_frames), prior_drops);
      frames["gaps_over_2s"] = delta(Load(counters.gaps), prior_gaps);
      frames["failed_presents"] = delta(Load(counters.present_failures), prior_errors);
      frames["suboptimal_presents"] = delta(Load(counters.suboptimal_presents), prior_suboptimal);
      Json timings = Json::object();
      for (unsigned i = 0; i < kMetrics; ++i) {
        const auto& t = counters.timings[i];
        const auto count = delta(Load(t.samples), prior_samples[i]);
        const auto total = delta(Load(t.total_ns), prior_ns[i]);
        // These independent cumulative atomics can straddle one boundary;
        // sample sums/counts are not synchronized transactionally.
        if (count || total) timings[kNames[i]] = {
            {"samples", count}, {"wall_ns", total},
            {"session_max_ns", Load(t.max_ns)}};
      }
      Json textures = {
          {"cpu_uploads_total", Load(counters.texture_uploads)},
          {"cpu_compressed_bytes_total", Load(counters.compressed_bytes)},
          {"cpu_decoded_bytes_total", Load(counters.decoded_bytes)},
          {"gpu_upload_attempts_total", Load(counters.gpu_upload_attempts)},
          {"gpu_source_span_bytes_total", Load(counters.gpu_source_span_bytes)},
          {"gpu_output_bytes_estimate_total", Load(counters.gpu_output_bytes)},
          {"gpu_command_record_attempts_total", Load(counters.gpu_command_record_attempts)},
          {"barriers_remapped_total", Load(counters.barrier_remaps)},
          {"bc_transcodes_total", Load(counters.bc_transcodes)},
          {"bc_upscales_total", Load(counters.bc_upscales)},
          {"bc_fast_total", Load(counters.bc_fast)},
          {"bc_estimated_gpu_ns_total", Load(counters.bc_estimated_ns)}};
      if (counters.texture_memory_known.load(std::memory_order_acquire)) {
        const auto at = Load(counters.texture_stats_at_ns);
        if (now >= at && at) textures["memory_sample_age_ns"] = now - at;
        textures["gpu_bytes"] = Load(counters.texture_gpu_bytes);
        textures["upscaled_bytes"] = Load(counters.texture_upscaled_bytes);
        textures["cpu_blocks_bytes"] = Load(counters.texture_cpu_bytes);
        textures["upscale_budget_bytes"] = Load(counters.texture_budget_bytes);
        if (counters.texture_free_known.load(std::memory_order_relaxed))
          textures["reported_free_bytes"] = Load(counters.texture_free_bytes);
      }
      truncated = false;
      auto tasks = ReadTasks(truncated);
      Json record = {{"schema", "ayaz.telemetry.v1"},
          {"type", final ? "final" : "sample"}, {"sequence", ++sequence},
          {"elapsed_ns", now >= start ? now - start : 0},
          {"window_ns", elapsed}, {"frames", std::move(frames)},
          {"host_timings", std::move(timings)}, {"textures", std::move(textures)},
          {"process", Process()}, {"top_threads", ThreadDeltas(previous_tasks, tasks, elapsed, ticks)},
          {"tasks_sampled", tasks.size()}, {"tasks_truncated", truncated},
          {"cpu_pressure", Pressure(io::Read("/proc/pressure/cpu"))},
          {"memory_pressure", Pressure(io::Read("/proc/pressure/memory"))},
          {"system_memory", SystemMemory()},
          {"io_pressure", IoWindow(current_io, prior_io, now)},
          {"gpus", gpu_window.Take()}};
      if (elapsed && process_cpu >= previous_process_cpu)
        record["process"]["cpu_core_pct"] =
            100.0 * double(process_cpu - previous_process_cpu) / elapsed;
      previous_process_cpu = process_cpu;
      if (final && exit_status >= 0) record["exit_status"] = exit_status;
      const U64 end_cpu = Clock(CLOCK_THREAD_CPUTIME_ID);
      record["collector_sample_cpu_ns"] = end_cpu >= begin_cpu ? end_cpu - begin_cpu : 0;
      record["collector_cpu_since_previous_ns"] =
          end_cpu >= previous_cpu ? end_cpu - previous_cpu : 0;
      previous_cpu = end_cpu;
      if (!Write(record) || final) break;
      previous_time = now;
      prior_io = current_io;
      previous_tasks = std::move(tasks);
    }
  }
};

Session::Session() = default;
Session::~Session() { Stop(); }

bool Session::Start(const std::filesystem::path& directory,
                    std::chrono::milliseconds interval) {
  if (impl_ || interval.count() <= 0 || LocalCounters()) return false;
  std::error_code error;
  std::filesystem::create_directories(directory.parent_path(), error);
  if (error) return false;
  if (mkdir(directory.c_str(), 0700) != 0 && errno != EEXIST) return false;
  struct stat info{};
  if (lstat(directory.c_str(), &info) != 0 || !S_ISDIR(info.st_mode) ||
      info.st_uid != geteuid() || (info.st_mode & 0077) != 0) return false;
  auto impl = std::make_unique<Impl>();
  impl->interval = interval;
  impl->launch_controls = LaunchControls();
  const auto time = std::time(nullptr);
  std::tm tm{};
  char stamp[32]{};
  if (!gmtime_r(&time, &tm) || !std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", &tm))
    return false;
  std::string name = (directory / (std::string("telemetry-") + stamp + "-XXXXXX.jsonl")).string();
  const int fd = mkostemps(name.data(), 6, O_CLOEXEC);
  if (fd < 0) return false;
  impl->file_path = name;
  impl->file = fdopen(fd, "w");
  if (!impl->file) { close(fd); unlink(name.c_str()); return false; }
  impl->counters.active.store(true, std::memory_order_release);
  if (pthread_create(&impl->thread, nullptr, [](void* ptr) -> void* {
        static_cast<Impl*>(ptr)->Run();
        return nullptr;
      }, impl.get()) != 0) {
    impl->counters.active.store(false, std::memory_order_release);
    std::fclose(impl->file);
    unlink(name.c_str());
    return false;
  }
  impl->running = true;
  Local().store(&impl->counters, std::memory_order_release);
  impl_ = std::move(impl);
  return true;
}

void Session::Stop(int exit_status) {
  if (!impl_ || !impl_->running) return;
  impl_->counters.active.store(false, std::memory_order_release);
  {
    std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->stop = true;
    impl_->exit_status = exit_status;
  }
  impl_->ready.notify_one();
  pthread_join(impl_->thread, nullptr);
  impl_->running = false;
  std::fclose(impl_->file);
  impl_->file = nullptr;
}

std::filesystem::path Session::path() const {
  return impl_ ? impl_->file_path : std::filesystem::path{};
}
}  // namespace mocktail::telemetry

extern "C" mocktail::telemetry::Counters* mocktail_developer_telemetry_v1() {
  return &mocktail::telemetry::GlobalCounters();
}
