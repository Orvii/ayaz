#ifndef MOCKTAIL_RUNTIME_ROBLOX_TEXT_RENDER_FALLBACK_H_
#define MOCKTAIL_RUNTIME_ROBLOX_TEXT_RENDER_FALLBACK_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "runtime/roblox_code_patch.h"

namespace mocktail::runtime {

enum class TextRenderFallbackResult {
  kNotRequested,
  kInstalled,
  kRejected,
  // The caller must stop startup. Executable page protection could not be
  // restored, so continuing would execute an incompletely installed image.
  kUnsafe,
};

bool RobloxTextRenderFallbackRequested(const char* graphics_backend,
                                       const char* text_overlay);

// Call only from the existing pre-constructor hook, before guest execution.
// Supports only the exact loaded 2.750.2046 GNU build ID and four verified
// display instructions. The guest's input/focus state is never written.
// Default text input (type 0) retains guest glyph/caret drawing. Sensitive
// and unknown types keep the original suppression behavior.
TextRenderFallbackResult InstallRobloxTextRenderFallback(
    std::uintptr_t image_base, const char* graphics_backend,
    const char* text_overlay, std::string* error);

namespace detail {

struct TextRenderFallbackPatch {
  std::uintptr_t address = 0;
  std::array<std::uint8_t, 8> before{};
  std::array<std::uint8_t, 8> after{};
  std::size_t size = 0;
};

struct TextRenderFallbackPlan {
  std::array<TextRenderFallbackPatch, 4> patches{};
  // Offsets 0 and 32 preserve every register and produce CMP flags; offset
  // 64 changes only AL and preserves the flags, matching the original MOV.
  std::array<std::uint8_t, 96> stubs{};
};

// Pure preflight over mapped image views. This compares the actual loaded
// build-ID note and complete instruction contexts before creating a plan.
bool PrepareTextRenderFallback(
    std::uintptr_t image_base, const std::vector<CursorHookSegment>& segments,
    std::uintptr_t stub_address, TextRenderFallbackPlan* plan,
    std::string* error);

struct TextRenderProtectionOps {
  void* context = nullptr;
  // writable=true means R|W; false means R|X. Never request W|X.
  bool (*protect)(void*, std::uintptr_t, std::size_t, bool writable) = nullptr;
  void (*flush)(void*, std::uintptr_t, std::size_t) = nullptr;
};

enum class TextRenderTransactionResult { kApplied, kUnchanged, kUnsafe };

// All bytes are checked before any protection change. Permission failures
// either restore the original bytes/RX pages or report kUnsafe. No allocation
// or throwing operation occurs while any guest code page is writable.
TextRenderTransactionResult ApplyTextRenderFallback(
    const TextRenderFallbackPlan& plan, std::size_t page_size,
    TextRenderProtectionOps operations, std::string* error);

}  // namespace detail
}  // namespace mocktail::runtime

#endif  // MOCKTAIL_RUNTIME_ROBLOX_TEXT_RENDER_FALLBACK_H_
