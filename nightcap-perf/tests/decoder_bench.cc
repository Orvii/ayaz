#include "mocktail/graphics/etc2_decoder.h"
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <random>
#include <vector>
using namespace mocktail::graphics;
int main(){
  for(unsigned side : {64,256,384,512,1024}) {
    std::mt19937 rng(54);
    std::vector<uint8_t> src(side*side),dst(side*side*4),ref(dst.size());
    for(auto& b:src) b=rng();
    auto format=EtcFormat::kEtc2Rgba8;
    if(!DecodeEtcImage(format,src.data(),src.size(),side,side,ref.data(),ref.size()))return 2;
    EtcDecodeJob job{format,src.data(),src.size(),side,side,dst.data(),dst.size()};
    std::vector<double> timings;
    for(int n=0;n<55;n++){
      const auto start=std::chrono::steady_clock::now();
      DecodeEtcJobs(&job,1,6);
      auto elapsed=std::chrono::steady_clock::now()-start;
      if(!job.ok||dst!=ref)return 3;
      if(n>=5)timings.push_back(std::chrono::duration<double,std::micro>(elapsed).count());
    }
    std::sort(timings.begin(),timings.end());
    std::printf("%u %.1f us\n",side,timings[25]);
  }
}
