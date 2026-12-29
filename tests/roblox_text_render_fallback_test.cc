#include "runtime/roblox_text_render_fallback.h"

#include <gtest/gtest.h>

namespace mocktail::runtime {
namespace {

TEST(RobloxTextRenderFallbackTest, RequiresDirectVulkanAndDisabledOverlay) {
  for (const char* backend : {"vulkan", "native-vulkan", "direct-vulkan"}) {
    EXPECT_TRUE(RobloxTextRenderFallbackRequested(backend, "0"));
    EXPECT_FALSE(RobloxTextRenderFallbackRequested(backend, "1"));
    EXPECT_FALSE(RobloxTextRenderFallbackRequested(backend, nullptr));
  }
  EXPECT_FALSE(RobloxTextRenderFallbackRequested("opengl", "0"));
  EXPECT_FALSE(RobloxTextRenderFallbackRequested(nullptr, "0"));
}

TEST(RobloxTextRenderFallbackTest, RejectsMissingImageWithoutChangingPlan) {
  detail::TextRenderFallbackPlan plan;
  plan.stubs.fill(0x5a);
  std::string error;
  EXPECT_FALSE(detail::PrepareTextRenderFallback(
      0x100000, {}, 0x200000, &plan, &error));
  EXPECT_FALSE(error.empty());
  for (auto byte : plan.stubs) EXPECT_EQ(byte, 0x5a);
}

TEST(RobloxTextRenderFallbackTest, DisabledPathDoesNotInspectGuestMemory) {
  std::string error;
  EXPECT_EQ(InstallRobloxTextRenderFallback(0, "opengl", "0", &error),
            TextRenderFallbackResult::kNotRequested);
  EXPECT_EQ(InstallRobloxTextRenderFallback(0, "direct-vulkan", "1", &error),
            TextRenderFallbackResult::kNotRequested);
}

TEST(RobloxTextRenderFallbackTest, InvalidTransactionDoesNotChangePermissions) {
  detail::TextRenderFallbackPlan plan;
  int protection_calls = 0;
  const detail::TextRenderProtectionOps ops{
      &protection_calls,
      [](void* context, std::uintptr_t, std::size_t, bool) {
        ++*static_cast<int*>(context);
        return true;
      },
      [](void*, std::uintptr_t, std::size_t) {}};
  std::string error;
  EXPECT_EQ(detail::ApplyTextRenderFallback(plan, 0, ops, &error),
            detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(protection_calls, 0);
}

}  // namespace
}  // namespace mocktail::runtime
