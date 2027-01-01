// Verifies pure JNI/Vulkan policy cores stay allocation-free on hot paths.
#include "jnivm/jni_core.h"
#include "mocktail/graphics/present_mode_policy.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <new>
#include <string>
#include <vector>

namespace {
thread_local bool g_counting = false;
thread_local std::size_t g_allocations = 0;

void* CountedAllocate(std::size_t size) noexcept {
  if (g_counting) {
    ++g_allocations;
  }
  return std::malloc(size == 0 ? 1 : size);
}
}  // namespace

void* operator new(std::size_t size) {
  if (void* memory = CountedAllocate(size)) {
    return memory;
  }
  throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return operator new(size); }
void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  return CountedAllocate(size);
}
void* operator new[](std::size_t size, const std::nothrow_t&) noexcept {
  return CountedAllocate(size);
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept {
  std::free(memory);
}

namespace {

TEST(JniMethodRegistryCoreTest, RepeatedLookupDoesNotAllocate) {
  jnivm::JniMethodRegistryCore registry;
  const auto* descriptor =
      registry.Intern("getUserId", "()J");
  ASSERT_NE(descriptor, nullptr);
  EXPECT_STREQ(descriptor->name, "getUserId");
  EXPECT_STREQ(descriptor->signature, "()J");
  EXPECT_STREQ(descriptor->getter_field, "userId");

  const auto* other = registry.Intern("setBaseUrl", "(Ljava/lang/String;)V");
  ASSERT_NE(other, nullptr);
  EXPECT_STREQ(other->getter_field, "setBaseUrl");

  g_allocations = 0;
  g_counting = true;
  for (int i = 0; i < 128; ++i) {
    const auto* found = registry.Find("getUserId", "()J");
    ASSERT_EQ(found, descriptor);
    EXPECT_EQ(registry.Intern("getUserId", "()J"), descriptor);
  }
  g_counting = false;
  EXPECT_EQ(g_allocations, 0u);
}

TEST(JniLocalFrameCoreTest, SteadyStateFramesAndRefsDoNotAllocate) {
  jnivm::JniLocalFrameCore core;
  int a = 0;
  int b = 0;
  std::vector<jnivm::JniLocalFrameCore::Entry> released;
  released.reserve(4);

  // Warm both reusable frames and their entry capacities.
  core.Push();
  core.Register(&a);
  core.Unregister(&a);
  core.Pop(&released);
  core.Push();
  core.Register(&b);
  core.Register(&a);
  core.Unregister(&a);
  core.Pop(&released);
  core.Register(&a);
  core.Register(&a);
  core.Push();
  core.Register(&b);
  ASSERT_EQ(core.active_entry_count(), 2u);

  g_allocations = 0;
  g_counting = true;
  for (int i = 0; i < 128; ++i) {
    core.Register(&a);
    core.Unregister(&a);
    core.Pop(&released);
    ASSERT_EQ(released.size(), 1u);
    core.Push();
    core.Register(&b);
  }
  g_counting = false;
  EXPECT_EQ(g_allocations, 0u);
}

TEST(JniStringCoreTest, SteadyStateCodecDoesNotAllocate) {
  const std::array<std::uint16_t, 6> text{0x0041, 0x00e9, 0x0000,
                                           0x4e2d, 0xd83d, 0xde00};
  std::array<char, 32> output{};

  g_allocations = 0;
  g_counting = true;
  for (int i = 0; i < 128; ++i) {
    EXPECT_EQ(jnivm::ModifiedUtf8LengthCore(text.data(), text.size(), 0,
                                            text.size()),
              14u);
    jnivm::EncodeModifiedUtf8Core(text.data(), text.size(), output.data());
  }
  g_counting = false;
  EXPECT_EQ(g_allocations, 0u);
}

TEST(PresentModePolicyCoreTest, FilterIntoDoesNotAllocate) {
  const std::array<VkPresentModeKHR, 4> host_modes{
      VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_IMMEDIATE_KHR,
      VK_PRESENT_MODE_FIFO_KHR, VK_PRESENT_MODE_FIFO_RELAXED_KHR};
  std::array<VkPresentModeKHR, 4> visible{};

  g_allocations = 0;
  g_counting = true;
  for (int i = 0; i < 128; ++i) {
    const std::size_t count = mocktail::graphics::FilterPresentModesInto(
        mocktail::graphics::PresentModePolicy::kMailbox, host_modes.data(),
        host_modes.size(), visible.data(), visible.size());
    EXPECT_EQ(count, 1u);
    EXPECT_EQ(visible[0], VK_PRESENT_MODE_MAILBOX_KHR);
  }
  g_counting = false;
  EXPECT_EQ(g_allocations, 0u);
}

TEST(CookieCoreTest, NormalizesCookieHeaders) {
  EXPECT_EQ(jnivm::NormalizeCookieHeaderCore("  .ROBLOSECURITY=abc; Path=/  "),
            ".ROBLOSECURITY=abc");
  EXPECT_EQ(jnivm::NormalizeCookieHeaderCore("abc"), ".ROBLOSECURITY=abc");
  EXPECT_EQ(jnivm::NormalizeCookieHeaderCore(""),
            "");
  EXPECT_EQ(jnivm::CookieValueFromHeaderCore(".ROBLOSECURITY=abc; Path=/"),
            "abc");
}

}  // namespace
