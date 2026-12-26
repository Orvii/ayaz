#include "mocktail/graphics/etc2_decoder.h"
#include <cstdio>
#include <random>
#include <vector>
int main() {
  using namespace mocktail::graphics;
  std::mt19937 rng(0x267401);
  for (auto format : {EtcFormat::kEtc2Rgb8, EtcFormat::kEtc2Rgb8A1,
                      EtcFormat::kEtc2Rgba8, EtcFormat::kEacR11,
                      EtcFormat::kEacR11Signed, EtcFormat::kEacRg11,
                      EtcFormat::kEacRg11Signed}) {
    for (auto width : {1u, 3u, 4u, 5u, 31u, 64u, 127u, 256u, 513u, 1024u}) {
      const auto height = width == 1024 ? width : width + 3;
      const auto n = ((width+3)/4)*((height+3)/4)*EtcBlockBytes(format);
      std::vector<std::uint8_t> src(n), dst(width*height*EtcDecodedTexelBytes(format));
      for (unsigned round=0; round<3; ++round) {
        for (auto& b : src) b = rng();
        if (!DecodeEtcImage(format,src.data(),src.size(),width,height,dst.data(),dst.size())) return 1;
        if (fwrite(dst.data(),1,dst.size(),stdout)!=dst.size()) return 2;
      }
    }
  }
}
