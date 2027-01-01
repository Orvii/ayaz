#include "jni_strings.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>

#include "jnivm/jni_core.h"
#include "jni_references.h"

namespace jnivm::internal {
namespace {
constexpr jchar kEmptyUtf16[] = {0};

struct PseudoStringObject : PseudoJavaObject {
  PseudoStringObject(std::shared_ptr<Class> cls, std::vector<std::uint16_t> text)
      : PseudoJavaObject(std::move(cls)), chars(std::move(text)) {
    // Modified UTF-8 differs only for NUL and surrogate code units. Keep a
    // single immutable buffer for the common case, including non-ASCII BMP.
    bool distinct = false;
    value = Utf16ToUtf8Core(chars.data(), chars.size(), &distinct);
    if (distinct) {
      modified_utf8 = Utf16ToModifiedUtf8Core(chars.data(), chars.size());
    }
  }

  const std::string& ModifiedUtf8() const {
    return modified_utf8.empty() ? value : modified_utf8;
  }

  std::vector<std::uint16_t> chars;
  std::string value;
  std::string modified_utf8;
};

}  // namespace

static inline bool IsRawStringPointer(jstring str) {
  const uintptr_t val = reinterpret_cast<uintptr_t>(str);
  if (val < 0x10000) {
    return false;
  }
  if (IsSegmentHandle(reinterpret_cast<jobject>(str))) {
    return false;
  }
  return true;
}

// Fallback classes are never freed, so one lookup serves every string.
static std::shared_ptr<Class> StringClass() {
  static const std::shared_ptr<Class> cls =
      FallbackClassForName("java/lang/String");
  return cls;
}

jstring MakeString(const char* utf) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  auto object = std::make_unique<PseudoStringObject>(
      StringClass(), ModifiedUtf8ToUtf16Core(utf));
  jobject handle = StoreObject(std::move(object));
  jstring str = reinterpret_cast<jstring>(handle);
  g_known_strings.insert(str);
  return str;
}

jstring MakeUtf16String(const jchar* utf16, jsize length) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  auto object = std::make_unique<PseudoStringObject>(
      StringClass(), Utf16SliceCore(utf16, length > 0 ? length : 0));
  jobject handle = StoreObject(std::move(object));
  jstring str = reinterpret_cast<jstring>(handle);
  g_known_strings.insert(str);
  return str;
}

std::string_view StringViewFromJString(jstring str) {
  if (__builtin_expect(!str, 0)) {
    return {};
  }
  auto* string_object = static_cast<PseudoStringObject*>(
      PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
  if (string_object) {
    return string_object->value;
  }
  if (!IsRawStringPointer(str)) {
    return {};
  }
  const char* utf = reinterpret_cast<const char*>(str);
  return std::string_view(utf);
}

std::string StringFromJString(jstring str) {
  const std::string_view sv = StringViewFromJString(str);
  return std::string(sv);
}

bool IsUtf8CharsetName(jstring charset_name) {
  return IsUtf8CharsetNameCore(StringViewFromJString(charset_name));
}

jbyteArray JavaStringGetUtf8Bytes(jobject obj, jstring charset_name) {
  if (!IsUtf8CharsetName(charset_name)) {
    if (TraceEnabled()) {
      std::fprintf(stderr,
                   "  [JNI] java/lang/String.getBytes rejected unsupported "
                   "charset\n");
    }
    return nullptr;
  }

  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  auto* string_object =
      dynamic_cast<PseudoStringObject*>(PseudoObjectFromRef(obj));
  if (string_object == nullptr) {
    return nullptr;
  }
  const std::size_t byte_length =
      JavaStringUtf8LengthCore(string_object->chars.data(),
                               string_object->chars.size());
  if (byte_length >
      static_cast<std::size_t>(std::numeric_limits<jsize>::max())) {
    return nullptr;
  }

  jbyteArray result = MakeByteArray(static_cast<jsize>(byte_length));
  PseudoArray* array = ArrayFromRef(result);
  if (array == nullptr || array->bytes.size() != byte_length) {
    return nullptr;
  }
  if (byte_length != 0) {
    EncodeJavaStringUtf8Core(
        string_object->chars.data(), string_object->chars.size(),
        reinterpret_cast<char*>(array->bytes.data()));
  }
  return result;
}

const char* StringChars(jstring str) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  if (!str) {
    return nullptr;
  }
  if (g_known_strings.find(str) != g_known_strings.end()) {
    auto* string_object = static_cast<PseudoStringObject*>(
        PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
    return string_object != nullptr ? string_object->ModifiedUtf8().c_str() : "";
  }
  if (!IsRawStringPointer(str)) {
    return "";
  }
  return reinterpret_cast<const char*>(str);
}

const jchar* StringUtf16Chars(jstring str) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  if (!str) {
    return nullptr;
  }
  if (g_known_strings.find(str) != g_known_strings.end()) {
    auto* string_object = static_cast<PseudoStringObject*>(
        PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
    return string_object && !string_object->chars.empty()
               ? reinterpret_cast<const jchar*>(string_object->chars.data())
               : kEmptyUtf16;
  }
  if (!IsRawStringPointer(str)) {
    return kEmptyUtf16;
  }
  return reinterpret_cast<const jchar*>(str);
}

jsize StringUtf16Length(jstring str) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  if (g_known_strings.find(str) != g_known_strings.end()) {
    auto* string_object = static_cast<PseudoStringObject*>(
        PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
    return string_object != nullptr
               ? static_cast<jsize>(string_object->chars.size())
               : 0;
  }
  if (!IsRawStringPointer(str)) {
    return 0;
  }
  const char* bytes = reinterpret_cast<const char*>(str);
  return bytes != nullptr ? static_cast<jsize>(std::strlen(bytes)) : 0;
}

jsize StringModifiedUtf8Length(jstring str) {
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  if (g_known_strings.find(str) != g_known_strings.end()) {
    auto* string_object = static_cast<PseudoStringObject*>(
        PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
    return string_object != nullptr
               ? static_cast<jsize>(string_object->ModifiedUtf8().size())
               : 0;
  }
  if (!IsRawStringPointer(str)) {
    return 0;
  }
  const char* bytes = reinterpret_cast<const char*>(str);
  return bytes != nullptr ? static_cast<jsize>(std::strlen(bytes)) : 0;
}

void CopyStringRegion(jstring str, jsize start, jsize length, jchar* output) {
  if (str == nullptr || output == nullptr || start < 0 || length <= 0) {
    return;
  }
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  auto* string_object = static_cast<PseudoStringObject*>(
      PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
  if (string_object == nullptr ||
      static_cast<std::size_t>(start) >= string_object->chars.size()) {
    return;
  }
  const std::size_t count =
      std::min(static_cast<std::size_t>(length),
               string_object->chars.size() - static_cast<std::size_t>(start));
  std::copy_n(reinterpret_cast<const jchar*>(string_object->chars.data()) +
                  start,
              count, output);
}

void CopyStringModifiedUtf8Region(jstring str, jsize start, jsize length,
                                  char* output) {
  if (str == nullptr || output == nullptr || start < 0 || length < 0) {
    return;
  }
  std::lock_guard<std::recursive_mutex> lock(g_jni_state_mutex);
  auto* string_object = static_cast<PseudoStringObject*>(
      PseudoObjectFromRef(reinterpret_cast<jobject>(str)));
  if (string_object == nullptr ||
      static_cast<std::size_t>(start) > string_object->chars.size()) {
    return;
  }
  const std::size_t count =
      std::min(static_cast<std::size_t>(length),
               string_object->chars.size() - static_cast<std::size_t>(start));
  const std::size_t written = ModifiedUtf8LengthCore(
      string_object->chars.data(), string_object->chars.size(),
      static_cast<std::size_t>(start), count);
  if (count != 0) {
    EncodeModifiedUtf8Core(
        string_object->chars.data() + static_cast<std::size_t>(start), count,
        output);
  }
  // ART terminates the region, including an empty one at the end.
  output[written] = '\0';
}

}  // namespace jnivm::internal
