#ifndef MOCKTAIL_WINDOW_NIGHTCAP_IOCTL_DETAIL_H_
#define MOCKTAIL_WINDOW_NIGHTCAP_IOCTL_DETAIL_H_

#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace mocktail::window::detail {

// /proc/<pid>/task/<tid>/syscall supplies six arguments, SP, then PC.
// A short blocked-thread record may contain only SP and PC, not arguments.
inline std::string NightcapIoctlRequest(
    const std::vector<std::uint64_t>& syscall_values) {
  if (syscall_values.size() < 8) return {};
  std::ostringstream text;
  text << " request=0x" << std::hex << syscall_values[1];
  return text.str();
}

}  // namespace mocktail::window::detail

#endif  // MOCKTAIL_WINDOW_NIGHTCAP_IOCTL_DETAIL_H_
