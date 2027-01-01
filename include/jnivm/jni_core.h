#ifndef MOCKTAIL_JNIVM_JNI_CORE_H_
#define MOCKTAIL_JNIVM_JNI_CORE_H_

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace jnivm {

// Pure JNI string codec. The JNI shell supplies and owns jstring storage;
// these helpers contain the modified-UTF-8/UTF-16 conversion rules only.
std::string Utf16ToUtf8Core(const std::uint16_t* utf16, std::size_t length,
                            bool* distinct = nullptr);
std::string Utf16ToModifiedUtf8Core(const std::uint16_t* utf16,
                                    std::size_t length, std::size_t begin = 0,
                                    std::size_t count = static_cast<std::size_t>(-1));
void EncodeModifiedUtf8Core(const std::uint16_t* utf16, std::size_t length,
                            char* output);
std::size_t ModifiedUtf8LengthCore(const std::uint16_t* utf16,
                                   std::size_t length, std::size_t begin,
                                   std::size_t count);
std::vector<std::uint16_t> ModifiedUtf8ToUtf16Core(const char* input);
std::vector<std::uint16_t> Utf16SliceCore(const std::uint16_t* utf16,
                                          std::size_t length);
std::size_t JavaStringUtf8LengthCore(const std::uint16_t* utf16,
                                     std::size_t length);
void EncodeJavaStringUtf8Core(const std::uint16_t* utf16, std::size_t length,
                              char* output);
bool IsUtf8CharsetNameCore(std::string_view charset_name);

// Pure Roblox cookie header normalization. Reads no environment or files;
// the JNI host shell supplies the raw text and stores the result.
std::string NormalizeCookieHeaderCore(std::string_view content);
std::string CookieValueFromHeaderCore(std::string_view header);

// Pure method-name policy used by JNI getter dispatch and cached once per
// method id. Never touches JNI or host state.
std::string GetterFieldNameCore(std::string_view method_name);

// Interns method names/signatures once and returns stable descriptors. Lookup
// is allocation-free and independent of JNIEnv/VM state.
class JniMethodRegistryCore {
 public:
  struct MethodDescriptor {
    const char* name = "";
    const char* signature = "";
    const char* getter_field = "";
  };

  JniMethodRegistryCore() = default;
  JniMethodRegistryCore(const JniMethodRegistryCore&) = delete;
  JniMethodRegistryCore& operator=(const JniMethodRegistryCore&) = delete;

  const MethodDescriptor* Intern(const char* name, const char* signature);
  const MethodDescriptor* Find(std::string_view name,
                               std::string_view signature) const;

 private:
  struct Key {
    std::string_view name;
    std::string_view signature;
  };
  struct KeyHash {
    std::size_t operator()(const Key& key) const noexcept;
  };
  struct KeyEqual {
    bool operator()(const Key& left, const Key& right) const noexcept;
  };

  std::deque<std::string> name_storage_;
  std::deque<std::string> signature_storage_;
  std::deque<std::string> getter_field_storage_;
  std::deque<MethodDescriptor> descriptors_;
  std::unordered_map<Key, const MethodDescriptor*, KeyHash, KeyEqual> lookup_;
};

// Per-thread local-reference frame stack. References are interned per frame
// with a count, matching ART's DeleteLocalRef behavior. No locks live here.
class JniLocalFrameCore {
 public:
  struct Entry {
    void* ref = nullptr;
    std::uint32_t count = 0;
  };

  void Push();
  void Register(void* ref);
  void Unregister(void* ref);
  // Appends the popped frame's entries, retaining the caller's vector storage.
  // A single remaining frame is cleared rather than removed.
  void Pop(std::vector<Entry>* released);
  // Drains every active frame; used when a guest thread detaches.
  void Drain(std::vector<Entry>* released);

  std::size_t depth() const { return depth_; }
  std::size_t active_entry_count() const;

 private:
  struct Frame {
    std::vector<Entry> entries;
  };

  void EnsureFrame();

  std::vector<Frame> frames_;
  std::size_t depth_ = 0;
};

}  // namespace jnivm

#endif  // MOCKTAIL_JNIVM_JNI_CORE_H_
