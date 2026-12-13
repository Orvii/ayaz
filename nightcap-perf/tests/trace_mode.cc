// Runs as a fresh process per mode because the settings are read once.
#include "mocktail/graphics/chrome_trace_writer.h"
#include <cstring>
int main(int argc, char** argv) {
  using namespace mocktail::graphics;
  if (argc != 2) return 1;
  auto* full = ActiveProfileTrace();
  auto* frames = ActiveFrameTrace();
  if (std::strcmp(argv[1], "off") == 0) return full || frames;
  if (!frames) return 2;
  if (std::strcmp(argv[1], "full") == 0 ? full != frames : full != nullptr)
    return 3;
  if (full) full->Slice("render", "test", 1, 1000);
  for (int i = 0; i < 100; ++i)
    frames->Counter("frame interval (ms)", 10000000ULL * i, 10.0);
  frames->Close();
}
