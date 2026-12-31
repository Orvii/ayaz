#include "runtime/server_locations.h"

#include <cstdio>
#include <string>
#include <utility>

#include "runtime/json_file.h"

namespace nightcap::servers {

ServerLocationList::ServerLocationList(ServerListSource source,
                                       std::filesystem::path cache_file, Fetch fetch,
                                       Clock clock)
    : source_(source),
      cache_file_(std::move(cache_file)),
      fetch_(std::move(fetch)),
      clock_(std::move(clock)) {}

std::string ServerLocationList::Find(std::string_view address,
                                     const std::atomic<bool>* cancel) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) Load();
  Refresh(clock_(), cancel);
  return core_.Find(address);
}

std::optional<std::uint32_t> ServerLocationList::StunBlockFor(std::string_view address) {
  const std::lock_guard<std::mutex> lock(mutex_);
  if (!loaded_) Load();
  return core_.StunBlockFor(address);
}

void ServerLocationList::Load() {
  loaded_ = true;
  if (cache_file_.empty()) return;
  const mocktail::runtime::JsonFileReadResult read =
      mocktail::runtime::ReadJsonObjectFile(cache_file_, source_.name);
  if (read.status != mocktail::runtime::JsonFileStatus::kReady) return;
  core_.LoadCache(read.value.dump());
}

void ServerLocationList::Refresh(std::int64_t now, const std::atomic<bool>* cancel) {
  if (!fetch_ || !core_.BeginRefresh(now, source_.refresh_seconds)) return;
  const std::optional<std::string> body = fetch_(std::string(source_.url), cancel);
  std::optional<std::string_view> body_view;
  if (body) body_view = *body;
  if (core_.CompleteRefresh(now, body_view) == RefreshOutcome::kRejected) {
    std::fprintf(stderr, "  [server-info] %.*s not downloaded; %s\n",
                 static_cast<int>(source_.name.size()), source_.name.data(),
                 core_.empty() ? "skipping it" : "keeping the last copy");
    return;
  }
  std::fprintf(stderr, "  [server-info] %.*s: %zu blocks\n",
               static_cast<int>(source_.name.size()), source_.name.data(),
               core_.range_count());
  if (cache_file_.empty()) return;
  std::string error;
  std::error_code ignored;
  std::filesystem::create_directories(cache_file_.parent_path(), ignored);
  if (!mocktail::runtime::WriteFileAtomically(
          cache_file_, core_.SerializeCache(now),
          {std::string(source_.name), cache_file_.filename().string(), ".servers-"},
          &error)) {
    std::fprintf(stderr, "  [server-info] %.*s not cached: %s\n",
                 static_cast<int>(source_.name.size()), source_.name.data(), error.c_str());
  }
}

}  // namespace nightcap::servers
