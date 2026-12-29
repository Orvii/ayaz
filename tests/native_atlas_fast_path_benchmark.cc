// Standalone empty-path microbenchmark; compile with the selected revision's
// src/graphics directory and pinned Vulkan-Headers include directory.
// No driver, game or Vulkan submission is used.
#include "native_atlas_layout.h"
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>

using mocktail::graphics::detail::NativeAtlasLayouts;

VKAPI_ATTR void VKAPI_CALL UnusedHostFunction() {}
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char*) {
  return UnusedHostFunction; // Only stored by Enable; never invoked.
}

template <bool loop_only>
void Run(bool enabled, std::uint64_t iterations) {
  NativeAtlasLayouts layouts;
  const auto device = reinterpret_cast<VkDevice>(uintptr_t{1});
  const auto command = reinterpret_cast<VkCommandBuffer>(uintptr_t{2});
  if (enabled) layouts.Enable(device, 0, Get);
  VkImageMemoryBarrier barrier{};
  VkSubmitInfo submit{};
  submit.commandBufferCount = 1;
  submit.pCommandBuffers = &command;
  std::uint64_t checksum = 0;
  const auto start = std::chrono::steady_clock::now();
  for (std::uint64_t i = 0; i < iterations; ++i) {
    asm volatile("" : : "g"(&layouts) : "memory");
    if constexpr (!loop_only) {
      checksum += layouts.Enabled();
      checksum += layouts.HasCommands();
      layouts.Record(device, command, 1, &barrier);
      layouts.Execute(device, command, 1, &command);
      if (layouts.Forward(device, 1, &submit, [&](const VkSubmitInfo* info) {
            return info == &submit ? VK_SUCCESS : VK_ERROR_UNKNOWN;
          }) != VK_SUCCESS)
        std::abort();
      layouts.Reset(command);
    } else {
      checksum += enabled;
    }
  }
  const auto elapsed = std::chrono::duration<double, std::nano>(
      std::chrono::steady_clock::now() - start).count();
  if (checksum != (enabled ? iterations : 0)) std::abort();
  std::printf("%.4f\n", elapsed / iterations);
}

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  const auto n = std::strtoull(argv[2], nullptr, 10);
  if (!n) return 2;
  if (!std::strcmp(argv[1], "floor")) Run<true>(false, n);
  else if (!std::strcmp(argv[1], "disabled")) Run<false>(false, n);
  else if (!std::strcmp(argv[1], "enabled-empty")) Run<false>(true, n);
  else return 2;
}
