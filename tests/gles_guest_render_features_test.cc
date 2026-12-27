#include "mocktail/graphics/gles_guest_features.h"
#include <gtest/gtest.h>
#include <set>
#include <string>

namespace mocktail::graphics {
namespace {
std::set<std::string> CollectRender(const GlesGuestFeatures &features,
                                    const char *missing = "") {
  std::set<std::string> names;
  int address = 0;
  RegisterGlesGuestRenderFeatures(
      features,
      [&](const char *name) -> void * {
        return std::string(name) == missing ? nullptr : &address;
      },
      [&](const char *name, void *resolved) {
        EXPECT_EQ(resolved, &address);
        EXPECT_TRUE(names.insert(name).second);
      });
  return names;
}
TEST(GlesGuestRenderFeaturesTest, OnlySupportedNativeVersions) {
  EXPECT_TRUE(CollectRender({}).empty());
  EXPECT_TRUE(CollectRender({2, 0, 0, false, false, false, true}).empty());
  auto core = CollectRender({3, 0});
  EXPECT_EQ(core.size(), 8u);
  EXPECT_TRUE(core.count("glFramebufferTextureLayer"));
  EXPECT_TRUE(core.count("glTexStorage2D"));
  EXPECT_FALSE(core.count("glFramebufferTexture"));
  EXPECT_FALSE(core.count("glMaxShaderCompilerThreadsKHR"));
  auto es31 = CollectRender({3, 1});
  EXPECT_EQ(es31.size(), 10u);
  EXPECT_TRUE(es31.count("glFramebufferParameteri"));
  EXPECT_FALSE(es31.count("glFramebufferTexture"));
}
TEST(GlesGuestRenderFeaturesTest, CompilerExtensionAndMissingAddress) {
  auto names = CollectRender({3, 2, 1, true, true, true, true},
                             "glFramebufferTextureLayer");
  EXPECT_EQ(names.size(), 11u);
  EXPECT_TRUE(names.count("glFramebufferTexture"));
  EXPECT_TRUE(names.count("glMaxShaderCompilerThreadsKHR"));
  EXPECT_FALSE(names.count("glFramebufferTextureLayer"));
}
} // namespace
} // namespace mocktail::graphics
