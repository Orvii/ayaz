#include "jnivm/jni_core.h"

#include <algorithm>
#include <cctype>
#include <cstring>

namespace jnivm {
namespace {

void AppendUtf8CodePoint(std::uint32_t code_point, std::string* output) {
  if (code_point <= 0x7f) {
    output->push_back(static_cast<char>(code_point));
  } else if (code_point <= 0x7ff) {
    output->push_back(static_cast<char>(0xc0 | (code_point >> 6)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
  } else if (code_point <= 0xffff) {
    output->push_back(static_cast<char>(0xe0 | (code_point >> 12)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
  } else {
    output->push_back(static_cast<char>(0xf0 | (code_point >> 18)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 12) & 0x3f)));
    output->push_back(static_cast<char>(0x80 | ((code_point >> 6) & 0x3f)));
    output->push_back(static_cast<char>(0x80 | (code_point & 0x3f)));
  }
}

void AppendUtf8CodePointToBuffer(std::uint32_t code_point, char** output) {
  char* cursor = *output;
  if (code_point <= 0x7f) {
    *cursor++ = static_cast<char>(code_point);
  } else if (code_point <= 0x7ff) {
    *cursor++ = static_cast<char>(0xc0 | (code_point >> 6));
    *cursor++ = static_cast<char>(0x80 | (code_point & 0x3f));
  } else if (code_point <= 0xffff) {
    *cursor++ = static_cast<char>(0xe0 | (code_point >> 12));
    *cursor++ = static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
    *cursor++ = static_cast<char>(0x80 | (code_point & 0x3f));
  } else {
    *cursor++ = static_cast<char>(0xf0 | (code_point >> 18));
    *cursor++ = static_cast<char>(0x80 | ((code_point >> 12) & 0x3f));
    *cursor++ = static_cast<char>(0x80 | ((code_point >> 6) & 0x3f));
    *cursor++ = static_cast<char>(0x80 | (code_point & 0x3f));
  }
  *output = cursor;
}

std::size_t ModifiedUtf8UnitLength(std::uint32_t code_unit) {
  if (code_unit == 0) {
    return 2;
  }
  if (code_unit <= 0x7f) {
    return 1;
  }
  if (code_unit <= 0x7ff) {
    return 2;
  }
  return 3;
}

void WriteModifiedUtf8Unit(std::uint32_t code_unit, char** output) {
  char* cursor = *output;
  if (code_unit == 0) {
    *cursor++ = static_cast<char>(0xc0);
    *cursor++ = static_cast<char>(0x80);
  } else if (code_unit <= 0x7f) {
    *cursor++ = static_cast<char>(code_unit);
  } else if (code_unit <= 0x7ff) {
    *cursor++ = static_cast<char>(0xc0 | (code_unit >> 6));
    *cursor++ = static_cast<char>(0x80 | (code_unit & 0x3f));
  } else {
    *cursor++ = static_cast<char>(0xe0 | (code_unit >> 12));
    *cursor++ = static_cast<char>(0x80 | ((code_unit >> 6) & 0x3f));
    *cursor++ = static_cast<char>(0x80 | (code_unit & 0x3f));
  }
  *output = cursor;
}

}  // namespace

namespace {

std::string_view TrimAsciiWhitespace(std::string_view value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         std::isspace(static_cast<unsigned char>(value[begin]))) {
    ++begin;
  }
  std::size_t end = value.size();
  while (end > begin &&
         std::isspace(static_cast<unsigned char>(value[end - 1]))) {
    --end;
  }
  return value.substr(begin, end - begin);
}

std::string CookieValueAfterEqualsCore(std::string_view text,
                                       std::size_t name_pos) {
  const std::size_t equals = text.find('=', name_pos);
  if (equals == std::string_view::npos) {
    return {};
  }
  std::size_t start = equals + 1;
  while (start < text.size() &&
         std::isspace(static_cast<unsigned char>(text[start]))) {
    ++start;
  }
  const std::size_t end = text.find_first_of(";\r\n\t", start);
  const std::string_view value =
      end == std::string_view::npos
          ? text.substr(start)
          : text.substr(start, end - start);
  return std::string(TrimAsciiWhitespace(value));
}

std::string WithCookiePrefix(std::string value) {
  if (value.empty()) {
    return {};
  }
  constexpr std::string_view kCookiePrefix = ".ROBLOSECURITY=";
  std::string result;
  result.reserve(kCookiePrefix.size() + value.size());
  result.append(kCookiePrefix);
  result.append(value);
  return result;
}

}  // namespace

std::string NormalizeCookieHeaderCore(std::string_view content) {
  constexpr std::string_view kCookieName = ".ROBLOSECURITY";
  constexpr std::string_view kCookiePrefix = ".ROBLOSECURITY=";
  const std::string_view text = TrimAsciiWhitespace(content);
  if (text.empty()) {
    return {};
  }
  const std::size_t prefixed_pos = text.find(kCookiePrefix);
  if (prefixed_pos != std::string_view::npos) {
    return WithCookiePrefix(CookieValueAfterEqualsCore(text, prefixed_pos));
  }
  const std::size_t name_pos = text.find(kCookieName);
  if (name_pos != std::string_view::npos) {
    const std::size_t after_name = name_pos + kCookieName.size();
    if (after_name < text.size() && text[after_name] == '\t') {
      const std::size_t end = text.find_first_of(";\r\n\t", after_name + 1);
      const std::string_view value =
          end == std::string_view::npos
              ? text.substr(after_name + 1)
              : text.substr(after_name + 1, end - after_name - 1);
      return WithCookiePrefix(std::string(TrimAsciiWhitespace(value)));
    }
    return WithCookiePrefix(CookieValueAfterEqualsCore(text, name_pos));
  }
  if (text.find('=') == std::string_view::npos &&
      text.find('\t') == std::string_view::npos &&
      text.find(';') == std::string_view::npos) {
    return WithCookiePrefix(std::string(text));
  }
  return {};
}

std::string CookieValueFromHeaderCore(std::string_view header) {
  constexpr std::string_view kCookiePrefix = ".ROBLOSECURITY=";
  const std::size_t pos = header.find(kCookiePrefix);
  if (pos == std::string_view::npos) {
    return {};
  }
  return CookieValueAfterEqualsCore(header, pos);
}

std::string Utf16ToUtf8Core(const std::uint16_t* utf16, std::size_t length,
                            bool* distinct) {
  std::string output;
  if (utf16 == nullptr || length == 0) {
    return output;
  }
  output.reserve(length);
  for (std::size_t index = 0; index < length; ++index) {
    std::uint32_t code_point = utf16[index];
    if (distinct != nullptr &&
        (code_point == 0 || (code_point >= 0xd800 && code_point <= 0xdfff))) {
      *distinct = true;
    }
    if (code_point >= 0xd800 && code_point <= 0xdbff &&
        index + 1 < length && utf16[index + 1] >= 0xdc00 &&
        utf16[index + 1] <= 0xdfff) {
      code_point =
          0x10000 + ((code_point - 0xd800) << 10) + (utf16[++index] - 0xdc00);
    } else if (code_point >= 0xd800 && code_point <= 0xdfff) {
      code_point = 0xfffd;
    }
    AppendUtf8CodePoint(code_point, &output);
  }
  return output;
}

std::string Utf16ToModifiedUtf8Core(const std::uint16_t* utf16,
                                    std::size_t length, std::size_t begin,
                                    std::size_t count) {
  std::string output;
  if (utf16 == nullptr || begin >= length || count == 0) {
    return output;
  }
  const std::size_t end =
      std::min(length, begin + std::min(count, length - begin));
  output.reserve((end - begin) * 3);
  for (std::size_t index = begin; index < end; ++index) {
    const std::uint32_t code_unit = utf16[index];
    if (code_unit == 0) {
      output.push_back(static_cast<char>(0xc0));
      output.push_back(static_cast<char>(0x80));
    } else if (code_unit <= 0x7f) {
      output.push_back(static_cast<char>(code_unit));
    } else if (code_unit <= 0x7ff) {
      output.push_back(static_cast<char>(0xc0 | (code_unit >> 6)));
      output.push_back(static_cast<char>(0x80 | (code_unit & 0x3f)));
    } else {
      output.push_back(static_cast<char>(0xe0 | (code_unit >> 12)));
      output.push_back(static_cast<char>(0x80 | ((code_unit >> 6) & 0x3f)));
      output.push_back(static_cast<char>(0x80 | (code_unit & 0x3f)));
    }
  }
  return output;
}

std::size_t ModifiedUtf8LengthCore(const std::uint16_t* utf16,
                                   std::size_t length, std::size_t begin,
                                   std::size_t count) {
  if (utf16 == nullptr || begin >= length || count == 0) {
    return 0;
  }
  const std::size_t end =
      std::min(length, begin + std::min(count, length - begin));
  std::size_t total = 0;
  for (std::size_t index = begin; index < end; ++index) {
    total += ModifiedUtf8UnitLength(utf16[index]);
  }
  return total;
}

void EncodeModifiedUtf8Core(const std::uint16_t* utf16, std::size_t length,
                            char* output) {
  if (utf16 == nullptr || output == nullptr) {
    return;
  }
  char* cursor = output;
  for (std::size_t index = 0; index < length; ++index) {
    WriteModifiedUtf8Unit(utf16[index], &cursor);
  }
}

std::vector<std::uint16_t> ModifiedUtf8ToUtf16Core(const char* input) {
  std::vector<std::uint16_t> output;
  if (input == nullptr) {
    return output;
  }
  const auto* bytes = reinterpret_cast<const std::uint8_t*>(input);
  const std::size_t size = std::strlen(input);
  // Each byte yields at most one UTF-16 unit.
  output.reserve(size);
  for (std::size_t index = 0; index < size;) {
    const std::uint8_t first = bytes[index];
    std::uint32_t code_point = 0xfffd;
    std::size_t consumed = 1;
    if (first != 0 && first <= 0x7f) {
      code_point = first;
    } else if ((first & 0xe0) == 0xc0 && index + 1 < size &&
               (bytes[index + 1] & 0xc0) == 0x80) {
      code_point = ((first & 0x1f) << 6) | (bytes[index + 1] & 0x3f);
      if (code_point == 0 || code_point >= 0x80) {
        consumed = 2;
      } else {
        code_point = 0xfffd;
      }
    } else if ((first & 0xf0) == 0xe0 && index + 2 < size &&
               (bytes[index + 1] & 0xc0) == 0x80 &&
               (bytes[index + 2] & 0xc0) == 0x80) {
      code_point = ((first & 0x0f) << 12) | ((bytes[index + 1] & 0x3f) << 6) |
                   (bytes[index + 2] & 0x3f);
      if (code_point >= 0x800) {
        consumed = 3;
      } else {
        code_point = 0xfffd;
      }
    } else if ((first & 0xf8) == 0xf0 && index + 3 < size &&
               (bytes[index + 1] & 0xc0) == 0x80 &&
               (bytes[index + 2] & 0xc0) == 0x80 &&
               (bytes[index + 3] & 0xc0) == 0x80) {
      code_point = ((first & 0x07) << 18) | ((bytes[index + 1] & 0x3f) << 12) |
                   ((bytes[index + 2] & 0x3f) << 6) | (bytes[index + 3] & 0x3f);
      if (code_point >= 0x10000 && code_point <= 0x10ffff) {
        consumed = 4;
      } else {
        code_point = 0xfffd;
      }
    }
    if (code_point <= 0xffff) {
      output.push_back(static_cast<std::uint16_t>(code_point));
    } else {
      code_point -= 0x10000;
      output.push_back(static_cast<std::uint16_t>(0xd800 + (code_point >> 10)));
      output.push_back(static_cast<std::uint16_t>(0xdc00 + (code_point & 0x3ff)));
    }
    index += consumed;
  }
  return output;
}

std::vector<std::uint16_t> Utf16SliceCore(const std::uint16_t* utf16,
                                          std::size_t length) {
  if (utf16 == nullptr || length == 0) {
    return {};
  }
  return std::vector<std::uint16_t>(utf16, utf16 + length);
}

std::size_t JavaStringUtf8LengthCore(const std::uint16_t* utf16,
                                     std::size_t length) {
  if (utf16 == nullptr || length == 0) {
    return 0;
  }
  std::size_t total = 0;
  for (std::size_t index = 0; index < length; ++index) {
    std::uint32_t code_point = utf16[index];
    if (code_point >= 0xd800 && code_point <= 0xdbff && index + 1 < length &&
        utf16[index + 1] >= 0xdc00 && utf16[index + 1] <= 0xdfff) {
      code_point =
          0x10000 + ((code_point - 0xd800) << 10) + (utf16[++index] - 0xdc00);
    } else if (code_point >= 0xd800 && code_point <= 0xdfff) {
      ++total;  // CharsetEncoder replaces each malformed unit with '?'.
      continue;
    }
    if (code_point <= 0x7f) {
      ++total;
    } else if (code_point <= 0x7ff) {
      total += 2;
    } else if (code_point <= 0xffff) {
      total += 3;
    } else {
      total += 4;
    }
  }
  return total;
}

void EncodeJavaStringUtf8Core(const std::uint16_t* utf16, std::size_t length,
                              char* output) {
  if (utf16 == nullptr || output == nullptr) {
    return;
  }
  char* cursor = output;
  for (std::size_t index = 0; index < length; ++index) {
    std::uint32_t code_point = utf16[index];
    if (code_point >= 0xd800 && code_point <= 0xdbff && index + 1 < length &&
        utf16[index + 1] >= 0xdc00 && utf16[index + 1] <= 0xdfff) {
      code_point =
          0x10000 + ((code_point - 0xd800) << 10) + (utf16[++index] - 0xdc00);
    } else if (code_point >= 0xd800 && code_point <= 0xdfff) {
      *cursor++ = '?';
      continue;
    }
    AppendUtf8CodePointToBuffer(code_point, &cursor);
  }
}

bool IsUtf8CharsetNameCore(std::string_view charset_name) {
  char lowered[32];
  if (charset_name.size() > sizeof(lowered)) {
    return false;
  }
  for (std::size_t index = 0; index < charset_name.size(); ++index) {
    char character = charset_name[index];
    if (character >= 'A' && character <= 'Z') {
      character = static_cast<char>(character - 'A' + 'a');
    }
    lowered[index] = character;
  }
  const std::string_view normalized(lowered, charset_name.size());
  return normalized == "utf-8" || normalized == "utf8" ||
         normalized == "unicode-1-1-utf-8";
}

std::string GetterFieldNameCore(std::string_view method_name) {
  if (method_name.empty()) {
    return {};
  }
  if (method_name.size() > 3 && method_name.substr(0, 3) == "get") {
    method_name.remove_prefix(3);
  } else if (method_name.size() > 2 && method_name.substr(0, 2) == "is") {
    method_name.remove_prefix(2);
  }
  if (method_name.empty()) {
    return {};
  }
  std::string field_name(method_name);
  field_name[0] = static_cast<char>(
      std::tolower(static_cast<unsigned char>(field_name[0])));
  return field_name;
}

std::size_t JniMethodRegistryCore::KeyHash::operator()(
    const Key& key) const noexcept {
  const std::size_t name_hash = std::hash<std::string_view>{}(key.name);
  const std::size_t signature_hash =
      std::hash<std::string_view>{}(key.signature);
  return name_hash ^
         (signature_hash + 0x9e3779b97f4a7c15ULL + (name_hash << 6) +
          (name_hash >> 2));
}

bool JniMethodRegistryCore::KeyEqual::operator()(
    const Key& left, const Key& right) const noexcept {
  return left.name == right.name && left.signature == right.signature;
}

const JniMethodRegistryCore::MethodDescriptor* JniMethodRegistryCore::Find(
    std::string_view name, std::string_view signature) const {
  const auto found = lookup_.find(Key{name, signature});
  return found == lookup_.end() ? nullptr : found->second;
}

const JniMethodRegistryCore::MethodDescriptor* JniMethodRegistryCore::Intern(
    const char* name, const char* signature) {
  if (name == nullptr) {
    return nullptr;
  }
  const std::string_view signature_view = signature != nullptr ? signature : "";
  if (const MethodDescriptor* existing = Find(name, signature_view)) {
    return existing;
  }
  name_storage_.emplace_back(name);
  signature_storage_.emplace_back(signature_view);
  getter_field_storage_.emplace_back(GetterFieldNameCore(name));
  const std::string& stored_name = name_storage_.back();
  const std::string& stored_signature = signature_storage_.back();
  descriptors_.push_back(MethodDescriptor{stored_name.c_str(),
                                          stored_signature.c_str(),
                                          getter_field_storage_.back().c_str()});
  const MethodDescriptor* descriptor = &descriptors_.back();
  lookup_.emplace(Key{stored_name, stored_signature}, descriptor);
  return descriptor;
}

void JniLocalFrameCore::EnsureFrame() {
  if (depth_ != 0) {
    return;
  }
  if (frames_.empty()) {
    frames_.emplace_back();
  }
  frames_[0].entries.clear();
  depth_ = 1;
}

void JniLocalFrameCore::Push() {
  if (depth_ == frames_.size()) {
    frames_.emplace_back();
  } else {
    frames_[depth_].entries.clear();
  }
  ++depth_;
}

void JniLocalFrameCore::Register(void* ref) {
  if (ref == nullptr) {
    return;
  }
  EnsureFrame();
  std::vector<Entry>& entries = frames_[depth_ - 1].entries;
  for (Entry& entry : entries) {
    if (entry.ref == ref) {
      ++entry.count;
      return;
    }
  }
  entries.push_back(Entry{ref, 1});
}

void JniLocalFrameCore::Unregister(void* ref) {
  if (ref == nullptr || depth_ == 0) {
    return;
  }
  for (std::size_t frame_index = depth_; frame_index > 0; --frame_index) {
    std::vector<Entry>& entries = frames_[frame_index - 1].entries;
    for (std::size_t index = 0; index < entries.size(); ++index) {
      if (entries[index].ref != ref) {
        continue;
      }
      if (--entries[index].count == 0) {
        entries[index] = entries.back();
        entries.pop_back();
      }
      return;
    }
  }
}

void JniLocalFrameCore::Pop(std::vector<Entry>* released) {
  if (released == nullptr) {
    return;
  }
  released->clear();
  if (depth_ == 0) {
    return;
  }
  std::vector<Entry>& entries = frames_[depth_ - 1].entries;
  released->assign(entries.begin(), entries.end());
  entries.clear();
  if (depth_ > 1) {
    --depth_;
  }
}

void JniLocalFrameCore::Drain(std::vector<Entry>* released) {
  if (released == nullptr) {
    return;
  }
  released->clear();
  for (std::size_t frame_index = 0; frame_index < depth_; ++frame_index) {
    std::vector<Entry>& entries = frames_[frame_index].entries;
    released->insert(released->end(), entries.begin(), entries.end());
    entries.clear();
  }
  depth_ = 0;
}

std::size_t JniLocalFrameCore::active_entry_count() const {
  std::size_t total = 0;
  for (std::size_t frame_index = 0; frame_index < depth_; ++frame_index) {
    total += frames_[frame_index].entries.size();
  }
  return total;
}

}  // namespace jnivm
