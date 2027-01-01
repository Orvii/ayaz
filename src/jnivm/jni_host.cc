#include "jni_host.h"

#include "jnivm/jni_core.h"

#include <cstdlib>
#include <fstream>
#include <string>

namespace jnivm::internal {
namespace {

std::string HostHomePath(const char* suffix) {
  const char* home = std::getenv("HOME");
  if (home == nullptr || home[0] == '\0') {
    return {};
  }
  std::string path = home;
  path += suffix != nullptr ? suffix : "";
  return path;
}

}  // namespace

std::string HostReadTextFile(const std::string& path) {
  if (path.empty()) {
    return {};
  }
  std::ifstream file(path);
  if (!file) {
    return {};
  }
  std::string content;
  std::string line;
  while (std::getline(file, line)) {
    if (!content.empty()) {
      content.push_back('\n');
    }
    content += line;
  }
  return content;
}

std::string HostConfigRoot() {
  const char* root = std::getenv("MOCKTAIL_CONFIG_ROOT");
  if (root != nullptr && root[0] != '\0') {
    return root;
  }
  return HostHomePath("/.config/mocktail");
}

std::string HostLoadNormalizedCookieHeader() {
  const char* env_cookie = std::getenv("MOCKTAIL_ROBLOX_COOKIES");
  std::string header = NormalizeCookieHeaderCore(env_cookie != nullptr
                                                     ? env_cookie
                                                     : "");
  if (!header.empty()) {
    return header;
  }
  const char* cookie_file = std::getenv("MOCKTAIL_COOKIE_FILE");
  if (cookie_file != nullptr && cookie_file[0] != '\0') {
    header = NormalizeCookieHeaderCore(HostReadTextFile(cookie_file));
  }
  if (header.empty()) {
    header = NormalizeCookieHeaderCore(HostReadTextFile(
        HostConfigRoot() + "/cookie"));
  }
  return header;
}

}  // namespace jnivm::internal
