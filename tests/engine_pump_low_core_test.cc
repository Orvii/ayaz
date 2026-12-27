#include "runtime/engine_pump_rest.h"

#include <gtest/gtest.h>

namespace mocktail::runtime {
TEST(EnginePumpLowCoreTest, OnlyNativeGlesSmallKnownAffinityAvoidsSpin) {
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,false,true,1}),
            EnginePumpRestMode::kSleep);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,false,true,2}),
            EnginePumpRestMode::kSleep);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,false,true,0}),
            EnginePumpRestMode::kSpin);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,false,true,3}),
            EnginePumpRestMode::kSpin);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,false,false,2}),
            EnginePumpRestMode::kSpin);
}
TEST(EnginePumpLowCoreTest, OverridesAndExistingHardwarePoliciesWin) {
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,"spin",false,true,2}),
            EnginePumpRestMode::kSpin);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,true,nullptr,false,true,2}),
            EnginePumpRestMode::kTpause);
  EXPECT_EQ(ChooseEnginePumpRestMode({false,false,nullptr,true,true,2}),
            EnginePumpRestMode::kMwaitx);
  EXPECT_EQ(ChooseEnginePumpRestMode({true,false,nullptr,false,false,2}),
            EnginePumpRestMode::kSleep);
}
}
