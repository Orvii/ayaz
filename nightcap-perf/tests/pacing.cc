#include "mocktail/graphics/frame_pacer.h"
#include <cassert>
#include <iostream>
using namespace mocktail::graphics;
using namespace std::chrono_literals;
int main() {
  assert(ParseHostFps(nullptr)==0);
  for(auto raw: {"","-1","0","29","60x","241","9999999999"})
    assert(ParseHostFps(raw)==0);
  for(auto fps:{30,60,75,90,100,120,144,165,240}) {
    assert(ParseHostFps(std::to_string(fps).c_str())==fps);
    FramePacer f(fps);
    const auto origin=FramePacer::Time{}+1s;
    const auto t=std::chrono::nanoseconds(1000000000LL/fps);
    assert(f.Deadline(origin)==origin);
    assert(f.Deadline(origin+1ms)==origin+t);
    assert(f.Deadline(origin+t*2+50us)==origin+t*2);
    assert(f.Deadline(origin+500ms)==origin+500ms);
    assert(f.Deadline(origin+501ms)==origin+500ms+t);
  }
  int target=ParseHostFps(std::getenv("NIGHTCAP_HOST_FPS"));
  assert(target);
  PaceHostFrame();
  auto start=FramePacer::Clock::now();
  for(int i=0;i<target*2;++i) PaceHostFrame();
  std::cout<<target<<" -> "<<target*2/std::chrono::duration<double>(FramePacer::Clock::now()-start).count()<<" Hz\n";
}
