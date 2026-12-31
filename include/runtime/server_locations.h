#ifndef NIGHTCAP_RUNTIME_SERVER_LOCATIONS_H_
#define NIGHTCAP_RUNTIME_SERVER_LOCATIONS_H_

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>

#include "runtime/server_location_core.h"

namespace nightcap::servers {

// Imperative shell around ServerLocationCore. It owns cache file IO, the
// loader fetch callback, mutex protection, and diagnostics logging.
class ServerLocationList {
 public:
  using Fetch = std::function<std::optional<std::string>(
      const std::string& url, const std::atomic<bool>* cancel)>;
  using Clock = std::function<std::int64_t()>;

  ServerLocationList(ServerListSource source, std::filesystem::path cache_file, Fetch fetch,
                     Clock clock);

  std::string Find(std::string_view address, const std::atomic<bool>* cancel);
  std::optional<std::uint32_t> StunBlockFor(std::string_view address);
  const ServerListSource& source() const { return source_; }

 private:
  void Load();
  void Refresh(std::int64_t now, const std::atomic<bool>* cancel);

  ServerListSource source_;
  std::filesystem::path cache_file_;
  Fetch fetch_;
  Clock clock_;
  std::mutex mutex_;
  bool loaded_ = false;
  ServerLocationCore core_;
};

}

#endif  // NIGHTCAP_RUNTIME_SERVER_LOCATIONS_H_
