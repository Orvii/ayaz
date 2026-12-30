#include "mocktail/graphics/etc2_decoder.h"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>
using namespace mocktail::graphics;
int main(int argc,char**argv) {
  const unsigned workers=argc>1?std::atoi(argv[1]):1;
  for (const unsigned side : {64u,256u,1024u}) {
    const auto fmt=EtcFormat::kEtc2Rgba8;
    std::vector<std::uint8_t> src((side/4)*(side/4)*16), dst(side*side*4);
    std::uint32_t random=0x7513af2u;
    for(auto& b:src){ random^=random<<13;random^=random>>17;random^=random<<5;b=random; }
    EtcDecodeJob job{fmt,src.data(),src.size(),side,side,dst.data(),dst.size()};
    const int repeat=std::max(1u,1048576u/(side*side));
    std::vector<double> times;
    for(int i=-5;i<31;++i) {
      auto start=std::chrono::steady_clock::now();
      for(int r=0;r<repeat;++r)DecodeEtcJobs(&job,1,workers);
      auto end=std::chrono::steady_clock::now();
      if(!job.ok)return 3;
      if(i>=0)times.push_back(std::chrono::duration<double,std::micro>(end-start).count()/repeat);
    }
    std::sort(times.begin(),times.end());
    std::uint64_t hash=1469598103934665603ULL;
    for(auto b:dst)hash=(hash^b)*1099511628211ULL;
    std::printf("%u,%u,%.3f,%.3f,%.3f,%llu\n",workers,side,times.front(),times[15],times[29],(unsigned long long)hash);
  }
}
