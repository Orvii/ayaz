#include "runtime/roblox_text_render_fallback.h"

#include <gtest/gtest.h>
#include <elf.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

namespace mocktail::runtime {
namespace {

// Independent bytes read from the authorized 2.750.2046 ELF on 2026-12-27.
// These fixtures intentionally include the original branches and surrounding
// instructions; the tests do not import the production signature arrays.
struct ImageFixture {
  static constexpr std::uintptr_t kBase = 0x10000000;
  static constexpr std::uintptr_t kStubs = 0x18000000;
  std::array<std::uint8_t, 0x400> header{};
  std::array<std::vector<std::uint8_t>, 4> contexts{{
      {0x55,0x48,0x89,0xe5,0x53,0x50,0x80,0xbf,0xee,0x0b,0,0,0,0x75,0x7f,
       0x48,0x89,0xfb,0x83,0xbf,0xc0,0x0b,0,0,2,0x74,0x73},
      {0x48,0x85,0xc0,0x74,0x35,0x41,0x80,0xbe,0xee,0x0b,0,0,0,0x74,0x45,
       0x0f,0x57,0xc0,0x48,0x8d,0x75,0xa0,0x0f,0x29,6,0x48,0xc7,0x46,0x10,
       0,0,0,0,0x48,0x89,0xdf,0xe8,0x5d,0x6a,0xbc,0xfd},
      {0x48,0x8d,0x75,0xc0,0x48,0x89,0xdf,0xe8,0x26,0x6a,0xbc,0xfd,0x41,
       0x8a,0x86,0xee,0x0b,0,0,0x34,1,0x88,0x83,0x22,3,0,0},
      {0x4c,0x89,0xf7,0xe8,0xd2,0x5b,0xff,0xff,0x84,0xc0,0x74,0x2e,0x41,
       0x80,0xbe,0xee,0x0b,0,0,0,0x75,0x24,0x31,0xc0,0x41,0x83,0xfc,0xff,
       0x41,0x0f,0x45,0xc4,0x44,1,0xf8,0x39,0x83,0x68,2,0,0},
  }};
  std::vector<CursorHookSegment> segments;

  ImageFixture() {
    Elf64_Ehdr elf{};
    std::memcpy(elf.e_ident, ELFMAG, SELFMAG);
    elf.e_ident[EI_CLASS] = ELFCLASS64;
    elf.e_ident[EI_DATA] = ELFDATA2LSB;
    elf.e_machine = EM_X86_64;
    elf.e_type = ET_DYN;
    std::memcpy(header.data(), &elf, sizeof(elf));
    const std::uint8_t note[] = {
        4,0,0,0,20,0,0,0,3,0,0,0,'G','N','U',0,
        0x13,0x37,0,0x89,0xd3,0x86,8,0x47,7,0x90,0x5b,0x26,0x4a,0x71,
        0x67,0x6e,9,0xfd,0xd5,0x32};
    std::memcpy(header.data() + 0x2f0, note, sizeof(note));
    segments.push_back({kBase, header.data(), header.size(), false});
    const std::uintptr_t addresses[] = {0x499417a,0x499730e,0x4997362,0x499773b};
    for (std::size_t i = 0; i < contexts.size(); ++i)
      segments.push_back({kBase + addresses[i], contexts[i].data(),
                          contexts[i].size(), true});
  }
  bool Prepare(detail::TextRenderFallbackPlan* plan,
               std::uintptr_t stubs = kStubs) {
    std::string error;
    return detail::PrepareTextRenderFallback(kBase, segments, stubs, plan, &error);
  }
};

TEST(RobloxTextRenderFallbackTest, RequiresExplicitDisableAndActualDirectVulkanBackend) {
  for (const char* backend : {"vulkan", "native-vulkan", "direct-vulkan"}) {
    EXPECT_TRUE(RobloxTextRenderFallbackRequested(backend, "0"));
    for (const char* value : {"", "1", "false", "00", "no"})
      EXPECT_FALSE(RobloxTextRenderFallbackRequested(backend, value));
    EXPECT_FALSE(RobloxTextRenderFallbackRequested(backend, nullptr));
  }
  for (const char* backend : {"angle-vulkan", "angle-swiftshader", "system", "opengl", ""})
    EXPECT_FALSE(RobloxTextRenderFallbackRequested(backend, "0"));
  EXPECT_FALSE(RobloxTextRenderFallbackRequested(nullptr, "0"));
}

TEST(RobloxTextRenderFallbackTest, PlansOnlyFourWholeInstructionsAndPreservesBranches) {
  ImageFixture fixture;
  detail::TextRenderFallbackPlan plan;
  ASSERT_TRUE(fixture.Prepare(&plan));
  const std::uintptr_t addresses[] = {0x4994180,0x4997313,0x499736e,0x4997747};
  const std::size_t lengths[] = {7,8,7,8};
  const std::size_t targets[] = {0,32,64,32};
  for (std::size_t i = 0; i < plan.patches.size(); ++i) {
    const auto& patch = plan.patches[i];
    EXPECT_EQ(patch.address, ImageFixture::kBase + addresses[i]);
    ASSERT_EQ(patch.size, lengths[i]);
    EXPECT_EQ(patch.after[0], 0xe8);
    std::int32_t displacement;
    std::memcpy(&displacement, patch.after.data() + 1, sizeof(displacement));
    EXPECT_EQ(patch.address + 5 + displacement, ImageFixture::kStubs + targets[i]);
    for (std::size_t j = 5; j < patch.size; ++j) EXPECT_EQ(patch.after[j], 0x90);
  }
  EXPECT_EQ(fixture.contexts[0][13], 0x75);
  EXPECT_EQ(fixture.contexts[1][13], 0x74);
  EXPECT_EQ(fixture.contexts[3][20], 0x75);
}

TEST(RobloxTextRenderFallbackTest, RejectsUnknownLoadedBuildBeforeProducingAnyPatch) {
  ImageFixture fixture;
  fixture.header[0x300] ^= 1;
  detail::TextRenderFallbackPlan plan;
  plan.patches[0].after.fill(0xa5);
  EXPECT_FALSE(fixture.Prepare(&plan));
  EXPECT_EQ(plan.patches[0].address, 0u);
  EXPECT_EQ(plan.patches[0].after[0], 0xa5);
}

TEST(RobloxTextRenderFallbackTest, RejectsWrongArchitectureAndNonExecutableSites) {
  ImageFixture fixture;
  detail::TextRenderFallbackPlan plan;
  fixture.header[EI_CLASS] = ELFCLASS32;
  EXPECT_FALSE(fixture.Prepare(&plan));
  fixture.header[EI_CLASS] = ELFCLASS64;
  fixture.segments[4].executable = false;
  EXPECT_FALSE(fixture.Prepare(&plan));
}

TEST(RobloxTextRenderFallbackTest, RequiresEveryFullContextIncludingUnmodifiedNeighbors) {
  for (std::size_t i = 0; i < 4; ++i) {
    ImageFixture fixture;
    fixture.contexts[i].back() ^= 1;
    detail::TextRenderFallbackPlan plan;
    EXPECT_FALSE(fixture.Prepare(&plan)) << "context " << i;
    EXPECT_EQ(plan.patches[0].address, 0u);
  }
  ImageFixture fixture;
  --fixture.segments[3].size;
  detail::TextRenderFallbackPlan plan;
  EXPECT_FALSE(fixture.Prepare(&plan));
}

TEST(RobloxTextRenderFallbackTest, RejectsUnreachableTrampolineAndAddressOverflow) {
  ImageFixture fixture;
  detail::TextRenderFallbackPlan plan;
  EXPECT_FALSE(fixture.Prepare(&plan, 0x900000000ULL));
  std::string error;
  EXPECT_FALSE(detail::PrepareTextRenderFallback(
      std::numeric_limits<std::uintptr_t>::max() - 16, fixture.segments,
      ImageFixture::kStubs, &plan, &error));
}

struct TransactionFixture {
  alignas(4096) std::array<std::uint8_t, 8192> bytes{};
  std::array<std::uint8_t, 8192> original{};
  detail::TextRenderFallbackPlan plan;
  std::array<unsigned, 3> failures{};
  struct Call { std::uintptr_t address; bool writable; };
  std::array<Call, 32> calls{};
  unsigned call_count = 0, flush_count = 0;
  bool failure_after_side_effect = false;
  std::array<bool, 2> writable{};

  TransactionFixture() {
    ImageFixture image;
    EXPECT_TRUE(image.Prepare(&plan));
    bytes.fill(0xa5);
    const std::size_t offsets[] = {0x80,0x100,0x108,0x1100};
    for (std::size_t i = 0; i < plan.patches.size(); ++i) {
      auto& patch = plan.patches[i];
      patch.address = reinterpret_cast<std::uintptr_t>(bytes.data() + offsets[i]);
      std::memcpy(bytes.data() + offsets[i], patch.before.data(), patch.size);
    }
    original = bytes;
  }
  static bool Protect(void* context, std::uintptr_t address, std::size_t size,
                       bool writable) {
    auto& self = *static_cast<TransactionFixture*>(context);
    EXPECT_LT(self.call_count, self.calls.size());
    self.calls[self.call_count++] = {address, writable};
    EXPECT_EQ(size, 4096u);
    const bool fail = std::find(self.failures.begin(), self.failures.end(), self.call_count) !=
                      self.failures.end();
    const auto base = reinterpret_cast<std::uintptr_t>(self.bytes.data());
    EXPECT_TRUE(address == base || address == base + 4096);
    if (!fail || self.failure_after_side_effect)
      self.writable[(address - base) / 4096] = writable;
    return !fail;
  }
  static void Flush(void* context, std::uintptr_t, std::size_t) {
    ++static_cast<TransactionFixture*>(context)->flush_count;
  }
  detail::TextRenderTransactionResult Apply(std::size_t page_size = 4096) {
    std::string error;
    return detail::ApplyTextRenderFallback(plan, page_size,
                                            {this, &Protect, &Flush}, &error);
  }
};

TEST(RobloxTextRenderFallbackTest, TransactionChangesOnlyPlannedBytesAndRestoresRx) {
  TransactionFixture fixture;
  ASSERT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kApplied);
  auto expected = fixture.original;
  for (const auto& patch : fixture.plan.patches) {
    const auto offset = patch.address - reinterpret_cast<std::uintptr_t>(fixture.bytes.data());
    std::memcpy(expected.data() + offset, patch.after.data(), patch.size);
  }
  EXPECT_EQ(fixture.bytes, expected);
  EXPECT_EQ(fixture.writable, (std::array<bool,2>{false,false}));
  EXPECT_EQ(fixture.flush_count, 4u);
}

TEST(RobloxTextRenderFallbackTest, RechecksAllBytesBeforeAnyPermissionChange) {
  TransactionFixture fixture;
  auto* last = reinterpret_cast<std::uint8_t*>(fixture.plan.patches[3].address);
  *last ^= 1;
  const auto before = fixture.bytes;
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(fixture.bytes, before);
  EXPECT_EQ(fixture.call_count, 0u);
}

TEST(RobloxTextRenderFallbackTest, WritableFailureRestoresEarlierPagesWithoutWriting) {
  TransactionFixture fixture;
  fixture.failures = {2,0,0};
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(fixture.bytes, fixture.original);
  EXPECT_EQ(fixture.writable, (std::array<bool,2>{false,false}));
  EXPECT_EQ(fixture.flush_count, 0u);
}

TEST(RobloxTextRenderFallbackTest, WritableFailureRestoresTheFailedPageToo) {
  TransactionFixture fixture;
  fixture.failures = {2,0,0};
  fixture.failure_after_side_effect = true;
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(fixture.bytes, fixture.original);
  EXPECT_EQ(fixture.writable, (std::array<bool,2>{false,false}));
  EXPECT_EQ(fixture.call_count, 4u);
}

TEST(RobloxTextRenderFallbackTest, ExecuteRestoreFailureRollsBackAllBytes) {
  TransactionFixture fixture;
  fixture.failures = {3,0,0};
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(fixture.bytes, fixture.original);
  EXPECT_EQ(fixture.writable, (std::array<bool,2>{false,false}));
  EXPECT_EQ(fixture.flush_count, 8u);
}

TEST(RobloxTextRenderFallbackTest, ReportsUnsafeIfRollbackCannotReopenCodePages) {
  TransactionFixture fixture;
  fixture.failures = {3,5,0};
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnsafe);
  EXPECT_NE(fixture.bytes, fixture.original);
  EXPECT_EQ(fixture.flush_count, 4u);
}

TEST(RobloxTextRenderFallbackTest, ReportsUnsafeIfOriginalPageProtectionCannotBeRestored) {
  for (const auto failures : {std::array<unsigned,3>{2,3,0}, std::array<unsigned,3>{3,7,0}}) {
    TransactionFixture fixture;
    fixture.failures = failures;
    EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnsafe);
    EXPECT_EQ(fixture.bytes, fixture.original);
  }
}

TEST(RobloxTextRenderFallbackTest, RejectsOverlapAndInvalidPageSizeBeforePermissions) {
  TransactionFixture fixture;
  fixture.plan.patches[1].address = fixture.plan.patches[0].address + 1;
  EXPECT_EQ(fixture.Apply(), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(fixture.call_count, 0u);
  TransactionFixture invalid;
  EXPECT_EQ(invalid.Apply(1), detail::TextRenderTransactionResult::kUnchanged);
  EXPECT_EQ(invalid.call_count, 0u);
}

#if defined(__x86_64__)
struct StubObservation {
  std::uint64_t rax = 0, before_flags = 0, after_flags = 0;
  std::uint64_t r14 = 0, rdi = 0, rsi = 0, rdx = 0, rcx = 0;
};

class ExecutableFixtures {
 public:
  ExecutableFixtures() {
    ImageFixture image;
    detail::TextRenderFallbackPlan plan;
    if (!image.Prepare(&plan)) return;
    const long page = sysconf(_SC_PAGESIZE);
    if (page < 1024) return;
    size_ = static_cast<std::size_t>(page);
    auto* allocated = mmap(nullptr, size_, PROT_READ | PROT_WRITE,
                           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (allocated == MAP_FAILED) return;
    memory_ = static_cast<std::uint8_t*>(allocated);
    std::fill(memory_, memory_ + size_, 0xcc);
    std::copy(plan.stubs.begin(), plan.stubs.end(), memory_);
    // Wrapper arguments: rdi=synthetic TextBox, rsi=RAX canary, rdx=result.
    // It saves the ABI-owned r14, installs the live object in r14 too, sets
    // nontrivial arithmetic flags, then captures the actual helper result.
    const std::uint8_t before[] = {
        0x41,0x56,                         // push r14
        0x49,0x89,0xfe,                    // mov r14,rdi
        0x48,0x89,0xf0,                    // mov rax,rsi
        0xb9,0,0,0,0x80,                   // mov ecx,0x80000000
        0x83,0xe9,1,                       // sub ecx,1: OF/AF/PF set
        0x9c,0x59,                         // pushfq; pop rcx
        0x48,0x89,0x4a,8};                 // mov [rdx+8],rcx
    const std::uint8_t after[] = {
        0x48,0x89,0x02,                    // mov [rdx],rax
        0x9c,0x58,                         // pushfq; pop rax
        0x48,0x89,0x42,0x10,               // mov [rdx+16],rax
        0x4c,0x89,0x72,0x18,               // mov [rdx+24],r14
        0x48,0x89,0x7a,0x20,               // mov [rdx+32],rdi
        0x48,0x89,0x72,0x28,               // mov [rdx+40],rsi
        0x48,0x89,0x52,0x30,               // mov [rdx+48],rdx
        0x48,0x89,0x4a,0x38,               // mov [rdx+56],rcx
        0x41,0x5e,0xc3};                   // pop r14; ret
    // Execute the displaced original instructions as a baseline too.
    // Their wrappers share the same synthetic object, flags and ABI checks.
    for (std::size_t i = 0; i < 3; ++i) {
      auto* original = memory_ + 512 + i * 16;
      std::memcpy(original, plan.patches[i].before.data(), plan.patches[i].size);
      original[plan.patches[i].size] = 0xc3;
    }
    const std::size_t wrappers[] = {128,256,384,640,768,896};
    const std::size_t targets[] = {0,32,64,512,528,544};
    for (std::size_t i = 0; i < 6; ++i) {
      auto* wrapper = memory_ + wrappers[i];
      std::memcpy(wrapper, before, sizeof(before));
      const auto call = reinterpret_cast<std::uintptr_t>(wrapper + sizeof(before));
      EncodeRel32(0xe8, call, reinterpret_cast<std::uintptr_t>(memory_ + targets[i]),
                   wrapper + sizeof(before));
      std::memcpy(wrapper + sizeof(before) + 5, after, sizeof(after));
    }
    __builtin___clear_cache(reinterpret_cast<char*>(memory_),
                            reinterpret_cast<char*>(memory_ + size_));
    ready_ = mprotect(memory_, size_, PROT_READ | PROT_EXEC) == 0;
  }
  ~ExecutableFixtures() { if (memory_) munmap(memory_, size_); }
  bool ready() const { return ready_; }
  void Invoke(std::size_t index, void* object, std::uint64_t canary,
               StubObservation* observation) const {
    using Function = void (*)(void*, std::uint64_t, StubObservation*);
    const auto offset = index < 3 ? 128 + index * 128 : 640 + (index - 3) * 128;
    reinterpret_cast<Function>(memory_ + offset)(object, canary, observation);
  }
 private:
  std::uint8_t* memory_ = nullptr;
  std::size_t size_ = 0;
  bool ready_ = false;
};

std::uint64_t ExpectedCmpFlags(std::uint8_t value) {
  unsigned bits = 0;
  for (unsigned i = 0; i < 8; ++i) bits += (value >> i) & 1;
  return (value == 0 ? 0x40 : 0) | ((bits & 1) == 0 ? 4 : 0) |
         ((value & 0x80) ? 0x80 : 0);
}

TEST(RobloxTextRenderFallbackTest, ExecutedCmpHelpersPreserveRegistersAndSensitiveSuppression) {
  ExecutableFixtures code;
  ASSERT_TRUE(code.ready());
  constexpr std::uint64_t canary = 0x123456789abcde7fULL;
  constexpr std::uint64_t arithmetic_flags = 0x8d5;
  const std::int32_t types[] = {0,1,2,3,4,5,6,7,8,9,10,11,-1,INT32_MAX};
  for (const auto type : types) for (const std::uint8_t native : {0,1,0x80,0xff}) {
    std::array<std::uint8_t, 0xc00> object{};
    std::memcpy(object.data() + 0xaec, &type, sizeof(type));
    object[0xbee] = native;
    const auto original = object;
    for (std::size_t index = 0; index < 2; ++index) {
      SCOPED_TRACE(::testing::Message() << "helper=" << index << " type=" << type
                                       << " native=" << static_cast<unsigned>(native));
      StubObservation result;
      code.Invoke(index, object.data(), canary, &result);
      EXPECT_EQ(result.rax, canary);
      EXPECT_EQ(result.r14, reinterpret_cast<std::uintptr_t>(object.data()));
      EXPECT_EQ(result.rdi, result.r14);
      EXPECT_EQ(result.rsi, canary);
      EXPECT_EQ(result.rdx, reinterpret_cast<std::uintptr_t>(&result));
      EXPECT_EQ(result.rcx, result.before_flags);
      const auto expected = ExpectedCmpFlags(type == 0 ? 0 : native);
      EXPECT_EQ(result.after_flags & arithmetic_flags, expected);
      EXPECT_EQ(result.after_flags & ~arithmetic_flags,
                result.before_flags & ~arithmetic_flags);
      EXPECT_EQ(object, original);
    }
  }
}

TEST(RobloxTextRenderFallbackTest, ExecutedOriginalAndFixedInstructionsDifferOnlyForDefaultText) {
  ExecutableFixtures code;
  ASSERT_TRUE(code.ready());
  constexpr std::uint64_t canary = 0x123456789abcde7fULL;
  for (const std::int32_t type : {0,5,9,10,123}) {
    std::array<std::uint8_t, 0xc00> object{};
    std::memcpy(object.data() + 0xaec, &type, sizeof(type));
    object[0xbee] = 1;
    for (std::size_t index = 0; index < 3; ++index) {
      StubObservation baseline, repaired;
      code.Invoke(index + 3, object.data(), canary, &baseline);
      code.Invoke(index, object.data(), canary, &repaired);
      if (index == 2) {
        EXPECT_EQ(baseline.rax & 0xff, 1u);
        EXPECT_EQ(repaired.rax & 0xff, type == 0 ? 0u : 1u);
      } else {
        EXPECT_EQ(baseline.after_flags & 0x40, 0u);
        EXPECT_EQ(repaired.after_flags & 0x40, type == 0 ? 0x40u : 0u);
      }
    }
  }
}

TEST(RobloxTextRenderFallbackTest, ExecutedMovHelperPreservesFlagsAndOnlyChangesAl) {
  ExecutableFixtures code;
  ASSERT_TRUE(code.ready());
  constexpr std::uint64_t canary = 0x123456789abcde7fULL;
  const std::int32_t types[] = {0,1,2,3,4,5,6,7,8,9,10,11,-1,INT32_MAX};
  for (const auto type : types) for (const std::uint8_t native : {0,1,0x80,0xff}) {
    SCOPED_TRACE(::testing::Message() << "type=" << type
                                     << " native=" << static_cast<unsigned>(native));
    std::array<std::uint8_t, 0xc00> object{};
    std::memcpy(object.data() + 0xaec, &type, sizeof(type));
    object[0xbee] = native;
    const auto original = object;
    StubObservation result;
    code.Invoke(2, object.data(), canary, &result);
    EXPECT_EQ(result.rax, (canary & ~0xffULL) | (type == 0 ? 0 : native));
    EXPECT_EQ(result.after_flags, result.before_flags);
    EXPECT_EQ(result.r14, reinterpret_cast<std::uintptr_t>(object.data()));
    EXPECT_EQ(result.rdi, result.r14);
    EXPECT_EQ(result.rsi, canary);
    EXPECT_EQ(result.rdx, reinterpret_cast<std::uintptr_t>(&result));
    EXPECT_EQ(result.rcx, result.before_flags);
    EXPECT_EQ(object, original);
  }
}
#endif  // __x86_64__

}  // namespace
}  // namespace mocktail::runtime
