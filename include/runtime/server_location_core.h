#ifndef NIGHTCAP_RUNTIME_SERVER_LOCATION_CORE_H_
#define NIGHTCAP_RUNTIME_SERVER_LOCATION_CORE_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace nightcap::servers {

// Server block lists, matched locally so no address leaves the machine.
// Nightcap's list holds measured blocks; the community list covers the rest.
inline constexpr std::string_view kNightcapServerListUrl =
    "https://gist.githubusercontent.com/CoderDayton/74581a0fcf4ef7c20823161e1d7a43ef/raw/"
    "server-locations.json";
inline constexpr std::string_view kCommunityServerListUrl =
    "https://raw.githubusercontent.com/Maneetbal/roblox-server-locations/main/database.json";
inline constexpr std::size_t kMaximumListBytes = 4U << 20;
inline constexpr std::size_t kMaximumRanges = 50000;
inline constexpr std::int64_t kListRetrySeconds = 3600;

struct ServerListSource {
  std::string_view url;
  std::string_view name;  // For the log, such as "community server list".
  std::string_view tag;   // A found place's source, such as "community".
  std::string_view cache_file;
  std::int64_t refresh_seconds = 0;
};

inline constexpr ServerListSource kNightcapServerList{
    kNightcapServerListUrl, "nightcap server list", "nightcap", "nightcap-server-locations.json",
    24 * 3600};
inline constexpr ServerListSource kCommunityServerList{
    kCommunityServerListUrl, "community server list", "community", "server-locations.json",
    7 * 24 * 3600};

struct ServerRange {
  std::uint32_t network = 0;  // Host byte order.
  int prefix = 0;
  std::string place;
  bool stun = false;  // A Roblox STUN server sits in the block (the list gave its PoP).
};

// Accepts a JSON array of {cdir|cidr, city, country} objects, or the same
// objects one after another. Entries that are not IPv4 blocks are skipped.
std::vector<ServerRange> ParseServerLocationList(std::string_view text);
std::string FindServerPlace(const std::vector<ServerRange>& ranges,
                            std::string_view address);
// When the address's block has no STUN server, a block in the same place that
// has one (host byte order).
std::optional<std::uint32_t> FindStunBlock(const std::vector<ServerRange>& ranges,
                                           std::string_view address);
// "United States" becomes "US"; a name it does not know stays as it is.
std::string CountryCode(std::string_view country);

enum class RefreshOutcome {
  kRejected,  // No usable payload; the current ranges, if any, stay.
  kUpdated,   // A non-empty list replaced the current ranges.
};

// Deterministic state machine for one server-location cache. It owns no
// clock, filesystem, network, mutex, or logging: callers pass timestamps and
// downloaded bytes in and execute persistence themselves from SerializeCache.
class ServerLocationCore {
 public:
  // Loads the on-disk JSON object format. Returns false when the cache is not
  // a supported snapshot; existing state is kept in that case.
  bool LoadCache(std::string_view text);

  // True when the list is missing/stale and the retry window has elapsed.
  // A successful call records the attempt and authorizes one fetch.
  bool BeginRefresh(std::int64_t now, std::int64_t refresh_seconds);

  // Applies a completed fetch. A missing, empty, or unusable payload leaves
  // the existing ranges and fetch timestamp untouched.
  RefreshOutcome CompleteRefresh(
      std::int64_t now, std::optional<std::string_view> body);

  // Serializes the current snapshot for the shell's atomic file writer.
  std::string SerializeCache(std::int64_t now) const;

  std::string Find(std::string_view address) const;
  std::optional<std::uint32_t> StunBlockFor(std::string_view address) const;

  bool empty() const { return ranges_.empty(); }
  std::size_t range_count() const { return ranges_.size(); }
  std::int64_t fetched_at() const { return fetched_at_; }

 private:
  std::vector<ServerRange> ranges_;
  std::int64_t fetched_at_ = 0;
  std::int64_t tried_at_ = 0;
};

}  // namespace nightcap::servers

#endif  // NIGHTCAP_RUNTIME_SERVER_LOCATION_CORE_H_
