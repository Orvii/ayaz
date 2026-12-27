// Isolates guest EGL dispatch with a fake host. No GPU, overlay or presentation.
#include <dlfcn.h>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <cstdint>
#include <string_view>

namespace {
int display_token, surface_token;
bool swap_ok = true;
std::uint64_t swaps = 0;
}

extern "C" void* mocktail_egl_display() { return &display_token; }
extern "C" void* mocktail_egl_surface() { return &surface_token; }
extern "C" bool mocktail_window_swap_buffers() { ++swaps; return swap_ok; }

int main(int argc, char** argv) {
  if (argc != 3) return 2;
  auto* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
  if (!lib) { std::fprintf(stderr, "%s\n", dlerror()); return 3; }
  using Swap = std::uint32_t (*)(void*, void*);
  using Error = std::int32_t (*)();
  auto swap = reinterpret_cast<Swap>(dlsym(lib, "eglSwapBuffers"));
  auto error = reinterpret_cast<Error>(dlsym(lib, "eglGetError"));
  if (!swap || !error) return 4;
  if (std::string_view(argv[2]) == "trace") {
    for (int i=0; i<120; ++i)
      if (!swap(&display_token, &surface_token)) return 5;
    return swaps == 120 ? 0 : 6;
  }
  if (swap(nullptr, &surface_token) || error()!=0x3008) return 7;
  if (swap(&display_token, nullptr) || error()!=0x3001) return 8;
  if (swaps != 0) return 9;
  swap_ok = false;
  if (swap(&display_token, &surface_token) || error()!=0x3001) return 10;
  swap_ok = true;
  if (!swap(&display_token, &surface_token) || error()!=0x3000) return 11;
  for (int i=0; i<10000; ++i)
    if (!swap(&display_token, &surface_token)) return 12;
  constexpr int n=1000000;
  const auto start = std::chrono::steady_clock::now();
  const auto cpu = std::clock();
  for (int i=0; i<n; ++i)
    if (!swap(&display_token, &surface_token)) return 13;
  const auto cpu_end = std::clock();
  const auto end = std::chrono::steady_clock::now();
  if (swaps != n+10002 || error()!=0x3000) return 14;
  std::printf("n=%d wall_ns=%.3f cpu_ns=%.3f forwarding=ok errors=ok\n", n,
              std::chrono::duration<double,std::nano>(end-start).count()/n,
              1e9*(cpu_end-cpu)/CLOCKS_PER_SEC/n);
}
