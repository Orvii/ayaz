#include "mocktail/graphics/gles_guest_features.h"

#include <gtest/gtest.h>
#include <set>
#include <string>

namespace mocktail::graphics {
namespace {
std::set<std::string> Collect(const GlesGuestFeatures& features,
                              const char* missing = "") {
  std::set<std::string> names;
  int driver_address = 0;
  RegisterGlesGuestFeatures(
      features,
      [&](const char* name) -> void* {
        return std::string(name) == missing ? nullptr : &driver_address;
      },
      [&](const char* name, void* address) {
        EXPECT_EQ(address, &driver_address);
        EXPECT_TRUE(names.insert(name).second);
      });
  return names;
}

TEST(GlesGuestFeaturesTest, DisabledContextDoesNotPublishDriverStubs) {
  EXPECT_TRUE(Collect({}).empty());
  EXPECT_TRUE(Collect({2, 0, 1, true, true, true}).empty());
}

TEST(GlesGuestFeaturesTest, EsThreeZeroOnlyPublishesSupportedCoreAndExtensions) {
  EXPECT_EQ(Collect({3, 0, 1, true, true, false}),
            (std::set<std::string>{"glGetProgramBinary", "glProgramBinary",
                                   "glProgramParameteri", "glMultiDrawArraysEXT",
                                   "glMultiDrawElementsEXT"}));
}

TEST(GlesGuestFeaturesTest, NoBinaryFormatsDoesNotPublishCacheEntryPoints) {
  EXPECT_EQ(Collect({3, 1, 0, false, false, true}),
            (std::set<std::string>{"glDrawArraysIndirect",
                                   "glDrawElementsIndirect"}));
}

TEST(GlesGuestFeaturesTest, NativeExtensionsAndMissingAddress) {
  auto names = Collect({3, 2, 1, true, true, true},
                       "glMultiDrawElementsIndirectEXT");
  EXPECT_EQ(names.size(), 10u);
  EXPECT_TRUE(names.count("glGetProgramBinaryOES"));
  EXPECT_TRUE(names.count("glProgramBinaryOES"));
  EXPECT_TRUE(names.count("glMultiDrawArraysIndirectEXT"));
  EXPECT_FALSE(names.count("glMultiDrawElementsIndirectEXT"));
  EXPECT_FALSE(names.count("glMultiDrawArraysANGLE"));
}
}  // namespace
}  // namespace mocktail::graphics
