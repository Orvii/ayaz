#include "runtime/server_location_core.h"

#include <arpa/inet.h>

#include <algorithm>
#include <charconv>
#include <utility>

#include <nlohmann/json.hpp>

#include "runtime/place_metadata.h"

namespace nightcap::servers {
namespace {

constexpr std::size_t kMaximumNameBytes = 48;
// 2 added each block's STUN flag; an older cache is fetched again.
constexpr int kCacheFormat = 2;

struct Country {
  std::string_view name;
  std::string_view code;
};

constexpr Country kCountries[] = {
    {"Argentina", "AR"},      {"Australia", "AU"},     {"Austria", "AT"},
    {"Belgium", "BE"},        {"Brazil", "BR"},        {"Canada", "CA"},
    {"Chile", "CL"},          {"Colombia", "CO"},      {"Denmark", "DK"},
    {"Finland", "FI"},        {"France", "FR"},        {"Germany", "DE"},
    {"Greece", "GR"},         {"Hong Kong", "HK"},     {"India", "IN"},
    {"Indonesia", "ID"},      {"Ireland", "IE"},       {"Israel", "IL"},
    {"Italy", "IT"},          {"Japan", "JP"},         {"Malaysia", "MY"},
    {"Mexico", "MX"},         {"Netherlands", "NL"},   {"New Zealand", "NZ"},
    {"Norway", "NO"},         {"Peru", "PE"},          {"Philippines", "PH"},
    {"Poland", "PL"},         {"Portugal", "PT"},      {"Qatar", "QA"},
    {"Saudi Arabia", "SA"},   {"Singapore", "SG"},     {"South Africa", "ZA"},
    {"South Korea", "KR"},    {"Spain", "ES"},         {"Sweden", "SE"},
    {"Switzerland", "CH"},    {"Taiwan", "TW"},        {"Thailand", "TH"},
    {"Turkey", "TR"},         {"United Arab Emirates", "AE"},
    {"United Kingdom", "GB"}, {"United States", "US"}, {"Vietnam", "VN"},
};

std::string Clean(std::string text) {
  text.erase(std::remove_if(text.begin(), text.end(),
                            [](char c) {
                              const auto byte = static_cast<unsigned char>(c);
                              return byte < 0x20 || byte == 0x7f;
                            }),
             text.end());
  return places::TruncateUtf8(std::move(text), kMaximumNameBytes);
}

std::string Text(const nlohmann::json& object, const char* key) {
  const auto found = object.find(key);
  return found != object.end() && found->is_string() ? Clean(found->get<std::string>())
                                                     : std::string();
}

std::optional<std::uint32_t> ParseV4(std::string_view text) {
  if (text.size() >= INET_ADDRSTRLEN) return std::nullopt;
  const std::string copy(text);
  in_addr parsed{};
  if (inet_pton(AF_INET, copy.c_str(), &parsed) != 1) return std::nullopt;
  return ntohl(parsed.s_addr);
}

std::uint32_t Mask(int prefix) {
  return prefix == 0 ? 0 : ~std::uint32_t{0} << (32 - prefix);
}

std::optional<ServerRange> ParseBlock(std::string_view cidr) {
  const std::size_t slash = cidr.find('/');
  if (slash == std::string_view::npos) return std::nullopt;
  const std::optional<std::uint32_t> network = ParseV4(cidr.substr(0, slash));
  const std::string_view digits = cidr.substr(slash + 1);
  int prefix = 0;
  const auto [end, error] =
      std::from_chars(digits.data(), digits.data() + digits.size(), prefix);
  // Wider than a /8 is no single site.
  if (!network || error != std::errc() || end != digits.data() + digits.size() ||
      prefix < 8 || prefix > 32) {
    return std::nullopt;
  }
  return ServerRange{*network & Mask(prefix), prefix, {}};
}

std::string BlockText(const ServerRange& range) {
  in_addr address{};
  address.s_addr = htonl(range.network);
  char text[INET_ADDRSTRLEN] = {};
  inet_ntop(AF_INET, &address, text, sizeof(text));
  return std::string(text) + "/" + std::to_string(range.prefix);
}

std::vector<std::string_view> Objects(std::string_view text) {
  std::vector<std::string_view> out;
  int depth = 0;
  bool quoted = false;
  bool escaped = false;
  std::size_t start = 0;
  for (std::size_t i = 0; i < text.size() && out.size() < kMaximumRanges; ++i) {
    const char c = text[i];
    if (quoted) {
      if (escaped) {
        escaped = false;
      } else if (c == '\\') {
        escaped = true;
      } else if (c == '"') {
        quoted = false;
      }
    } else if (c == '"') {
      quoted = true;
    } else if (c == '{') {
      if (depth++ == 0) start = i;
    } else if (c == '}' && depth > 0 && --depth == 0) {
      out.push_back(text.substr(start, i - start + 1));
    }
  }
  return out;
}

}  // namespace

std::string CountryCode(std::string_view country) {
  for (const Country& known : kCountries) {
    if (known.name == country) return std::string(known.code);
  }
  return std::string(country);
}

std::vector<ServerRange> ParseServerLocationList(std::string_view text) {
  std::vector<ServerRange> out;
  if (text.size() > kMaximumListBytes) return out;
  for (const std::string_view piece : Objects(text)) {
    const nlohmann::json entry = nlohmann::json::parse(piece, nullptr, false);
    if (entry.is_discarded() || !entry.is_object()) continue;
    std::string block = Text(entry, "cidr");
    if (block.empty()) block = Text(entry, "cdir");
    std::optional<ServerRange> range = ParseBlock(block);
    if (!range) continue;
    std::string place = Text(entry, "city");
    if (place.empty()) place = Text(entry, "region");
    const std::string country = CountryCode(Text(entry, "country"));
    if (place.empty()) {
      place = country;
    } else if (!country.empty()) {
      place += ", " + country;
    }
    if (place.empty()) continue;
    range->place = std::move(place);
    range->stun = !Text(entry, "pop").empty();
    out.push_back(std::move(*range));
  }
  return out;
}

std::string FindServerPlace(const std::vector<ServerRange>& ranges,
                            std::string_view address) {
  const std::optional<std::uint32_t> host = ParseV4(address);
  if (!host) return {};
  const ServerRange* best = nullptr;
  for (const ServerRange& range : ranges) {
    if ((*host & Mask(range.prefix)) == range.network &&
        (best == nullptr || range.prefix > best->prefix)) {
      best = &range;
    }
  }
  return best != nullptr ? best->place : std::string();
}

std::optional<std::uint32_t> FindStunBlock(const std::vector<ServerRange>& ranges,
                                           std::string_view address) {
  const std::optional<std::uint32_t> host = ParseV4(address);
  if (!host) return std::nullopt;
  const ServerRange* own = nullptr;
  for (const ServerRange& range : ranges) {
    if ((*host & Mask(range.prefix)) == range.network &&
        (own == nullptr || range.prefix > own->prefix)) {
      own = &range;
    }
  }
  if (own == nullptr || own->stun) return std::nullopt;
  for (const ServerRange& range : ranges) {
    if (range.stun && range.place == own->place) return range.network;
  }
  return std::nullopt;
}

bool ServerLocationCore::LoadCache(std::string_view text) {
  const nlohmann::json stored = nlohmann::json::parse(text, nullptr, false);
  if (stored.is_discarded() || !stored.is_object()) return false;
  const auto fetched = stored.find("fetched");
  const auto ranges = stored.find("ranges");
  const auto format = stored.find("format");
  if (format == stored.end() || *format != kCacheFormat || fetched == stored.end() ||
      !fetched->is_number_integer() ||
      ranges == stored.end() || !ranges->is_array()) {
    return false;
  }
  std::vector<ServerRange> loaded;
  for (const nlohmann::json& entry : *ranges) {
    if (loaded.size() >= kMaximumRanges) break;
    if (!entry.is_array() || entry.size() < 2 || entry.size() > 3 || !entry[0].is_string() ||
        !entry[1].is_string() || (entry.size() == 3 && !entry[2].is_boolean())) {
      continue;
    }
    std::optional<ServerRange> range = ParseBlock(entry[0].get<std::string>());
    std::string place = Clean(entry[1].get<std::string>());
    if (!range || place.empty()) continue;
    range->place = std::move(place);
    range->stun = entry.size() == 3 && entry[2].get<bool>();
    loaded.push_back(std::move(*range));
  }
  ranges_ = std::move(loaded);
  fetched_at_ = fetched->get<std::int64_t>();
  return true;
}

bool ServerLocationCore::BeginRefresh(std::int64_t now,
                                      std::int64_t refresh_seconds) {
  const bool stale = ranges_.empty() || fetched_at_ > now ||
                     now - fetched_at_ >= refresh_seconds;
  const bool may_try =
      tried_at_ == 0 || tried_at_ > now || now - tried_at_ >= kListRetrySeconds;
  if (!stale || !may_try) return false;
  tried_at_ = now;
  return true;
}

RefreshOutcome ServerLocationCore::CompleteRefresh(
    std::int64_t now, std::optional<std::string_view> body) {
  if (!body.has_value()) return RefreshOutcome::kRejected;
  std::vector<ServerRange> fresh = ParseServerLocationList(*body);
  if (fresh.empty()) return RefreshOutcome::kRejected;
  ranges_ = std::move(fresh);
  fetched_at_ = now;
  return RefreshOutcome::kUpdated;
}

std::string ServerLocationCore::SerializeCache(std::int64_t now) const {
  nlohmann::json stored_ranges = nlohmann::json::array();
  for (const ServerRange& range : ranges_) {
    nlohmann::json row = {BlockText(range), range.place};
    if (range.stun) row.push_back(true);
    stored_ranges.push_back(std::move(row));
  }
  const nlohmann::json snapshot = {
      {"format", kCacheFormat}, {"fetched", now}, {"ranges", std::move(stored_ranges)}};
  return snapshot.dump();
}

std::string ServerLocationCore::Find(std::string_view address) const {
  return FindServerPlace(ranges_, address);
}

std::optional<std::uint32_t> ServerLocationCore::StunBlockFor(
    std::string_view address) const {
  return FindStunBlock(ranges_, address);
}

}  // namespace nightcap::servers
