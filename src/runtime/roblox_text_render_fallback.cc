#include "runtime/roblox_text_render_fallback.h"

#include <elf.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <iterator>
#include <mutex>

namespace mocktail::runtime {
namespace {

// Roblox 2.750.2046 x86-64, build 13370089d386084707905b264a71676e09fdd532.
// These instructions only consume native-editor state to build display data.
// Both Android focus handlers and the JNI editing callbacks remain unchanged.
constexpr std::uintptr_t kBuildIdRva = 0x2f0;
constexpr std::array<std::uint8_t, 36> kBuildIdNote = {
    0x04, 0x00, 0x00, 0x00, 0x14, 0x00, 0x00, 0x00, 0x03, 0x00, 0x00, 0x00,
    0x47, 0x4e, 0x55, 0x00, 0x13, 0x37, 0x00, 0x89, 0xd3, 0x86, 0x08, 0x47,
    0x07, 0x90, 0x5b, 0x26, 0x4a, 0x71, 0x67, 0x6e, 0x09, 0xfd, 0xd5, 0x32};
constexpr std::uint8_t kCaretTiming[] = {
    0x55, 0x48, 0x89, 0xe5, 0x53, 0x50, 0x80, 0xbf, 0xee, 0x0b, 0x00, 0x00,
    0x00, 0x75, 0x7f, 0x48, 0x89, 0xfb, 0x83, 0xbf, 0xc0, 0x0b, 0x00, 0x00,
    0x02, 0x74, 0x73};
constexpr std::uint8_t kGlyphText[] = {
    0x48, 0x85, 0xc0, 0x74, 0x35, 0x41, 0x80, 0xbe, 0xee, 0x0b, 0x00, 0x00,
    0x00, 0x74, 0x45, 0x0f, 0x57, 0xc0, 0x48, 0x8d, 0x75, 0xa0, 0x0f, 0x29,
    0x06, 0x48, 0xc7, 0x46, 0x10, 0x00, 0x00, 0x00, 0x00, 0x48, 0x89, 0xdf,
    0xe8, 0x5d, 0x6a, 0xbc, 0xfd};
constexpr std::uint8_t kGlyphFlags[] = {
    0x48, 0x8d, 0x75, 0xc0, 0x48, 0x89, 0xdf, 0xe8, 0x26, 0x6a, 0xbc, 0xfd,
    0x41, 0x8a, 0x86, 0xee, 0x0b, 0x00, 0x00, 0x34, 0x01, 0x88, 0x83, 0x22,
    0x03, 0x00, 0x00};
constexpr std::uint8_t kCaretPosition[] = {
    0x4c, 0x89, 0xf7, 0xe8, 0xd2, 0x5b, 0xff, 0xff, 0x84, 0xc0, 0x74, 0x2e,
    0x41, 0x80, 0xbe, 0xee, 0x0b, 0x00, 0x00, 0x00, 0x75, 0x24, 0x31, 0xc0,
    0x41, 0x83, 0xfc, 0xff, 0x41, 0x0f, 0x45, 0xc4, 0x44, 0x01, 0xf8, 0x39,
    0x83, 0x68, 0x02, 0x00, 0x00};

struct Site {
  std::uintptr_t context_rva;
  const std::uint8_t* context;
  std::size_t context_size;
  std::size_t instruction_offset;
  std::size_t instruction_size;
  std::size_t stub_offset;
};
constexpr std::array<Site, 4> kSites = {{
    {0x499417a, kCaretTiming, sizeof(kCaretTiming), 6, 7, 0},
    {0x499730e, kGlyphText, sizeof(kGlyphText), 5, 8, 32},
    {0x4997362, kGlyphFlags, sizeof(kGlyphFlags), 12, 7, 64},
    {0x499773b, kCaretPosition, sizeof(kCaretPosition), 12, 8, 32},
}};

// TextBox+0xaec is the textInputType copied by nativeGetTextBoxInfo in this
// exact build. Only default type 0 may bypass suppression. No other field is
// written, and every sensitive or unknown type executes the original read.
// cmp dword [rdi+0xaec],0; jne original; cmp al,al; ret;
// original: cmp byte [rdi+0xbee],0; ret.
constexpr std::uint8_t kCmpRdi[] = {
    0x83, 0xbf, 0xec, 0x0a, 0x00, 0x00, 0x00, 0x75, 0x03, 0x38, 0xc0, 0xc3,
    0x80, 0xbf, 0xee, 0x0b, 0x00, 0x00, 0x00, 0xc3};
// The same comparison with the live TextBox in r14.
constexpr std::uint8_t kCmpR14[] = {
    0x41, 0x83, 0xbe, 0xec, 0x0a, 0x00, 0x00, 0x00, 0x75, 0x03, 0x38, 0xc0,
    0xc3, 0x41, 0x80, 0xbe, 0xee, 0x0b, 0x00, 0x00, 0x00, 0xc3};
// pushfq; cmp dword [r14+0xaec],0; jne original; mov al,0; popfq; ret;
// original: mov al,[r14+0xbee]; popfq; ret. The original MOV preserves flags
// and the upper bits of RAX, so this replacement does too.
constexpr std::uint8_t kLoadR14[] = {
    0x9c, 0x41, 0x83, 0xbe, 0xec, 0x0a, 0x00, 0x00, 0x00, 0x75, 0x04, 0xb0,
    0x00, 0x9d, 0xc3, 0x41, 0x8a, 0x86, 0xee, 0x0b, 0x00, 0x00, 0x9d, 0xc3};

bool Fail(std::string* error, const char* message) {
  if (error) *error = message;
  return false;
}

const std::uint8_t* View(const std::vector<CursorHookSegment>& segments,
                         std::uintptr_t address, std::size_t size,
                         bool executable) {
  for (const auto& segment : segments) {
    if (!segment.data || (executable && !segment.executable) ||
        address < segment.address) continue;
    const auto offset = address - segment.address;
    if (offset <= segment.size && size <= segment.size - offset)
      return segment.data + offset;
  }
  return nullptr;
}

bool Rel32Reachable(std::uintptr_t from, std::uintptr_t target) {
  if (from > std::numeric_limits<std::uintptr_t>::max() - 5) return false;
  const auto next = from + 5;
  return target >= next
             ? target - next <= static_cast<std::uintptr_t>(INT32_MAX)
             : next - target <= (static_cast<std::uintptr_t>(INT32_MAX) + 1);
}

bool Protect(void*, std::uintptr_t address, std::size_t size, bool writable) {
  return mprotect(reinterpret_cast<void*>(address), size,
                  PROT_READ | (writable ? PROT_WRITE : PROT_EXEC)) == 0;
}
void Flush(void*, std::uintptr_t address, std::size_t size) {
  __builtin___clear_cache(reinterpret_cast<char*>(address),
                          reinterpret_cast<char*>(address + size));
}

std::mutex g_install_mutex;
std::uintptr_t g_installed_base = 0;

}  // namespace

bool RobloxTextRenderFallbackRequested(const char* backend, const char* overlay) {
  return backend && overlay && std::strcmp(overlay, "0") == 0 &&
         (std::strcmp(backend, "vulkan") == 0 ||
          std::strcmp(backend, "native-vulkan") == 0 ||
          std::strcmp(backend, "direct-vulkan") == 0);
}

namespace detail {

bool PrepareTextRenderFallback(
    std::uintptr_t base, const std::vector<CursorHookSegment>& segments,
    std::uintptr_t stub_address, TextRenderFallbackPlan* plan,
    std::string* error) {
  if (!plan || !base || !stub_address ||
      base > std::numeric_limits<std::uintptr_t>::max() - 0x4997800 ||
      stub_address > std::numeric_limits<std::uintptr_t>::max() - 96)
    return Fail(error, "invalid image or trampoline address");
  const auto* raw_header = View(segments, base, sizeof(Elf64_Ehdr), false);
  if (!raw_header) return Fail(error, "loaded ELF header is unavailable");
  Elf64_Ehdr header{};
  std::memcpy(&header, raw_header, sizeof(header));
  if (std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
      header.e_ident[EI_CLASS] != ELFCLASS64 ||
      header.e_ident[EI_DATA] != ELFDATA2LSB || header.e_machine != EM_X86_64 ||
      header.e_type != ET_DYN)
    return Fail(error, "text fallback requires an x86-64 ELF shared object");
  const auto* note = View(segments, base + kBuildIdRva, kBuildIdNote.size(), false);
  if (!note || std::memcmp(note, kBuildIdNote.data(), kBuildIdNote.size()) != 0)
    return Fail(error, "text fallback is unavailable for this loaded build ID");

  TextRenderFallbackPlan candidate;
  candidate.stubs.fill(0xcc);
  std::copy(std::begin(kCmpRdi), std::end(kCmpRdi), candidate.stubs.begin());
  std::copy(std::begin(kCmpR14), std::end(kCmpR14), candidate.stubs.begin() + 32);
  std::copy(std::begin(kLoadR14), std::end(kLoadR14), candidate.stubs.begin() + 64);
  for (std::size_t i = 0; i < kSites.size(); ++i) {
    const auto& site = kSites[i];
    const auto address = base + site.context_rva;
    const auto* context = View(segments, address, site.context_size, true);
    if (!context || std::memcmp(context, site.context, site.context_size) != 0)
      return Fail(error, "text display instruction context does not match");
    auto& patch = candidate.patches[i];
    patch.address = address + site.instruction_offset;
    patch.size = site.instruction_size;
    std::memcpy(patch.before.data(), context + site.instruction_offset, patch.size);
    patch.after.fill(0x90);
    const auto target = stub_address + site.stub_offset;
    if (!Rel32Reachable(patch.address, target))
      return Fail(error, "text fallback trampoline is outside rel32 range");
    EncodeRel32(0xe8, patch.address, target, patch.after.data());
  }
  *plan = candidate;
  if (error) error->clear();
  return true;
}

TextRenderTransactionResult ApplyTextRenderFallback(
    const TextRenderFallbackPlan& plan, std::size_t page_size,
    TextRenderProtectionOps operations, std::string* error) {
  // Allocate the diagnostic string before changing any memory protection.
  if (error) *error = "text fallback transaction did not complete";
  if (page_size < 8 || (page_size & (page_size - 1)) || !operations.protect ||
      !operations.flush) return TextRenderTransactionResult::kUnchanged;
  std::array<std::uintptr_t, 8> pages{};
  std::size_t page_count = 0;
  const auto mask = static_cast<std::uintptr_t>(page_size - 1);
  for (std::size_t i = 0; i < plan.patches.size(); ++i) {
    const auto& patch = plan.patches[i];
    if (!patch.address || !patch.size || patch.size > patch.before.size() ||
        patch.address > std::numeric_limits<std::uintptr_t>::max() - patch.size)
      return TextRenderTransactionResult::kUnchanged;
    for (std::size_t j = 0; j < i; ++j) {
      const auto& other = plan.patches[j];
      if (patch.address < other.address + other.size &&
          other.address < patch.address + patch.size)
        return TextRenderTransactionResult::kUnchanged;
    }
    if (std::memcmp(reinterpret_cast<const void*>(patch.address),
                    patch.before.data(), patch.size) != 0)
      return TextRenderTransactionResult::kUnchanged;
    const auto first = patch.address & ~mask;
    const auto last = (patch.address + patch.size - 1) & ~mask;
    for (const auto page : {first, last}) {
      if (std::find(pages.begin(), pages.begin() + page_count, page) ==
          pages.begin() + page_count) pages[page_count++] = page;
    }
  }

  const auto protect = [&](std::size_t count, bool writable) {
    bool success = true;
    for (std::size_t i = 0; i < count; ++i)
      success = operations.protect(operations.context, pages[i], page_size,
                                    writable) && success;
    return success;
  };
  for (std::size_t i = 0; i < page_count; ++i) {
    if (!operations.protect(operations.context, pages[i], page_size, true))
      return protect(i + 1, false) ? TextRenderTransactionResult::kUnchanged
                               : TextRenderTransactionResult::kUnsafe;
  }
  const auto write = [&](bool original) {
    for (const auto& patch : plan.patches) {
      const auto& bytes = original ? patch.before : patch.after;
      std::memcpy(reinterpret_cast<void*>(patch.address), bytes.data(), patch.size);
      operations.flush(operations.context, patch.address, patch.size);
    }
  };
  write(false);
  if (protect(page_count, false)) {
    if (error) error->clear();
    return TextRenderTransactionResult::kApplied;
  }
  // Some pages may already be RX. Reopen all pages before attempting a
  // complete rollback; never write originals through an RX mapping.
  if (!protect(page_count, true)) return TextRenderTransactionResult::kUnsafe;
  write(true);
  return protect(page_count, false) ? TextRenderTransactionResult::kUnchanged
                                    : TextRenderTransactionResult::kUnsafe;
}

}  // namespace detail

TextRenderFallbackResult InstallRobloxTextRenderFallback(
    std::uintptr_t base, const char* backend, const char* overlay,
    std::string* error) {
  if (!RobloxTextRenderFallbackRequested(backend, overlay))
    return TextRenderFallbackResult::kNotRequested;
  std::lock_guard<std::mutex> lock(g_install_mutex);
  if (g_installed_base == base && base) return TextRenderFallbackResult::kInstalled;
  if (!base || g_installed_base) {
    Fail(error, "invalid or already installed guest image");
    return TextRenderFallbackResult::kRejected;
  }
  std::uintptr_t image_end = base;
  const auto segments = LoadedImageSegments(base, &image_end);
  detail::TextRenderFallbackPlan plan;
  // A nominal in-range address permits full preflight before allocating.
  if (!detail::PrepareTextRenderFallback(base, segments, base, &plan, error))
    return TextRenderFallbackResult::kRejected;
  const long queried_page_size = sysconf(_SC_PAGESIZE);
  if (queried_page_size <= 0) {
    Fail(error, "page size is unavailable");
    return TextRenderFallbackResult::kRejected;
  }
  const auto page_size = static_cast<std::size_t>(queried_page_size);
  if (page_size < plan.stubs.size() || (page_size & (page_size - 1))) {
    Fail(error, "unsupported page size");
    return TextRenderFallbackResult::kRejected;
  }
  auto* stubs = AllocateNearImage(base, image_end, page_size);
  if (!stubs) {
    Fail(error, "cannot allocate a text fallback trampoline");
    return TextRenderFallbackResult::kRejected;
  }
  const auto stub_address = reinterpret_cast<std::uintptr_t>(stubs);
  if (!detail::PrepareTextRenderFallback(base, segments, stub_address, &plan,
                                         error)) {
    munmap(stubs, page_size);
    return TextRenderFallbackResult::kRejected;
  }
  std::memcpy(stubs, plan.stubs.data(), plan.stubs.size());
  Flush(nullptr, stub_address, plan.stubs.size());
  if (!Protect(nullptr, stub_address, page_size, false)) {
    munmap(stubs, page_size);
    Fail(error, "cannot make text fallback trampoline executable");
    return TextRenderFallbackResult::kRejected;
  }
  const auto result = detail::ApplyTextRenderFallback(
      plan, page_size, {nullptr, &Protect, &Flush}, error);
  if (result == detail::TextRenderTransactionResult::kApplied) {
    g_installed_base = base;
    // The process owns this RX allocation until its loaded guest image exits.
    return TextRenderFallbackResult::kInstalled;
  }
  if (result == detail::TextRenderTransactionResult::kUnchanged) {
    munmap(stubs, page_size);
    return TextRenderFallbackResult::kRejected;
  }
  // Keep the stubs mapped until the caller terminates startup. A failed
  // rollback must never leave a live call pointing at unmapped memory.
  return TextRenderFallbackResult::kUnsafe;
}

}  // namespace mocktail::runtime
