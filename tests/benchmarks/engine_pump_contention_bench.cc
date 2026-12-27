// Fixed synthetic worker jobs competing with the actual engine-pump policy.
// This is CPU contention evidence, not a game or GPU benchmark.
#include "runtime/engine_pump_rest.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string_view>
#include <thread>
#include <vector>
using namespace mocktail::runtime;
using Clock = std::chrono::steady_clock;
uint64_t Work(uint64_t x, unsigned count) {
  for (unsigned i=0;i<count;++i) {
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
  }
  return x;
}
int main(int argc, char** argv) {
  if (argc!=2) return 2;
  const bool no_pump=std::string_view(argv[1])=="no-pump";
  if (!no_pump && std::string_view(argv[1])!="policy") return 2;
  auto mode=ActiveEnginePumpRestMode();
  std::atomic<unsigned> ready{0}, done{0};
  std::atomic<bool> go{false};
  std::vector<double> samples[2];
  uint64_t result[2]{};
  auto worker=[&](unsigned index) {
    samples[index].reserve(100);
    ready.fetch_add(1);
    while(!go.load(std::memory_order_acquire)) std::this_thread::yield();
    uint64_t x=index+1;
    for(unsigned i=0;i<100;++i) {
      const auto start=Clock::now();
      x=Work(x,1000000);
      samples[index].push_back(std::chrono::duration<double,std::milli>(Clock::now()-start).count());
    }
    result[index]=x;
    done.fetch_add(1);
  };
  std::thread a(worker,0),b(worker,1);
  while(ready.load()!=2) std::this_thread::yield();
  const auto start=Clock::now();
  const auto cpu=std::clock();
  go.store(true,std::memory_order_release);
  uint64_t polls=0,checksum=1;
  timespec p0{},p1{};
  clock_gettime(CLOCK_THREAD_CPUTIME_ID,&p0);
  if (!no_pump) {
    while(done.load()!=2) {
      checksum=Work(checksum,1000);
      ++polls;
      RestAfterEnginePump(mode);
    }
  }
  a.join();b.join();
  clock_gettime(CLOCK_THREAD_CPUTIME_ID,&p1);
  const double pump_ms=(p1.tv_sec-p0.tv_sec)*1000.0+(p1.tv_nsec-p0.tv_nsec)/1e6;
  const auto end=Clock::now();
  const auto ce=std::clock();
  if(result[0]!=Work(1,100000000)||result[1]!=Work(2,100000000)||checksum==0)return 3;
  samples[0].insert(samples[0].end(),samples[1].begin(),samples[1].end());
  std::sort(samples[0].begin(),samples[0].end());
  printf("mode=%s jobs=200 wall_ms=%.3f cpu_ms=%.3f pump_cpu_ms=%.3f job_p50_ms=%.3f job_p95_ms=%.3f polls=%llu checks=ok\n",
         no_pump?"no-pump":EnginePumpRestModeName(mode),
         std::chrono::duration<double,std::milli>(end-start).count(),
         1000.0*(ce-cpu)/CLOCKS_PER_SEC,pump_ms,
         (samples[0][99]+samples[0][100])/2,samples[0][189],
         static_cast<unsigned long long>(polls));
}
