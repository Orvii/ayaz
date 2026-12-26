#include "jni_references.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <utility>

// Exported by the player, resolved once by its own Vulkan adapter. Both
// sides use the same calling thread, so no process-wide lock is needed.
extern "C" mocktail::profile::Tracker* mocktail_host_profile_v1() {
  static thread_local mocktail::profile::Tracker tracker;
  mocktail::profile::Local() = &tracker;
  return &tracker;
}

namespace jnivm {
// Encoded handles are also read by the guest ABI boundary.
void* my_segment[100000] = {};
int g_jni_ref_index = 1;
}  // namespace jnivm

namespace jnivm::internal {

enum class SegmentType : uint8_t {
  kEmpty = 0,
  kObject = 1,
  kClass = 2,
};

// Class handles are interned by binary name. Real JNI resolves the same class
// to the same runtime class object, and class handles are never released, so
// every FindClass/GetObjectClass used to consume a fresh permanent segment
// slot and exhaust the table during long sessions.
// Most JNI calls hold just a handful of local references. Keep those in
// the thread's frame itself, without hashing or allocating a node for every
// input/string/object. Large frames retain O(1) lookup via the overflow map.
class LocalFrame {
 public:
  void Add(jobject obj) {
    for (std::size_t i = 0; i < size_; ++i) {
      if (local_[i].first == obj) {
        ++local_[i].second;
        return;
      }
    }
    if (!overflow_.empty()) {
      auto it = overflow_.find(obj);
      if (it != overflow_.end()) {
        ++it->second;
        return;
      }
    }
    if (size_ < local_.size()) {
      local_[size_++] = {obj, 1};
    } else {
      ++overflow_[obj];
    }
  }

  bool Remove(jobject obj) {
    for (std::size_t i = 0; i < size_; ++i) {
      if (local_[i].first != obj) continue;
      if (--local_[i].second == 0) {
        local_[i] = local_[--size_];
      }
      return true;
    }
    auto it = overflow_.find(obj);
    if (it == overflow_.end()) return false;
    if (--it->second == 0) overflow_.erase(it);
    return true;
  }

  template <class Fn>
  void ForEach(Fn fn) const {
    for (std::size_t i = 0; i < size_; ++i)
      fn(local_[i].first, local_[i].second);
    for (const auto& [obj, count] : overflow_) fn(obj, count);
  }

  bool Small() const { return overflow_.empty(); }

  void Clear() {
    size_ = 0;
    overflow_.clear();
  }

 private:
  std::array<std::pair<jobject, uint32_t>, 8> local_{};
  std::size_t size_ = 0;
  std::unordered_map<jobject, uint32_t> overflow_;
};
// Retain upstream TLS lifetime: detach may occur in a pthread-key destructor.
thread_local std::vector<LocalFrame>* g_local_frames = nullptr;
std::recursive_mutex g_jni_state_mutex;
// Encoded handles already carry a bounded index. Group ownership, counts
// and string flags in lazily allocated pages: no per-object hash allocation
// and no resident metadata for the unused tail of the 100,000-slot table.
constexpr std::size_t kSlotPageSize = 1024;
struct SlotMetadata {
  std::unique_ptr<Object> object;
  uint32_t refs = 0;
  bool is_string = false;
  bool singleton = false;
};
using SlotPage = std::array<SlotMetadata, kSlotPageSize>;
static std::array<std::unique_ptr<SlotPage>,
                  (kJniSegmentCapacity + kSlotPageSize - 1) / kSlotPageSize>
    g_slot_pages;
static std::size_t g_live_object_count = 0;
// External handles (including raw array pointers) retain their original map.
static std::unordered_map<jobject, uint32_t> g_external_ref_counts;
std::shared_ptr<void> g_segment_owners[kJniSegmentCapacity];
// One handle per Class. Class slots are never freed, so the table holds at
// most one slot per distinct class.
std::unordered_map<const Class*, jclass> g_class_handles;
std::unordered_map<std::string, jobject> g_singleton_objects;
std::unordered_map<std::string, std::shared_ptr<Class>> g_fallback_classes;
std::unordered_map<jarray, std::unique_ptr<PseudoArray>> g_array_storage;
static std::atomic<uint8_t> g_segment_types[kJniSegmentCapacity] = {};
std::vector<int> g_free_slots;

static bool g_shutting_down_jnivm = false;

struct JniVmShutdownHook {
  JniVmShutdownHook() {
    std::atexit([]() { g_shutting_down_jnivm = true; });
  }
};
static JniVmShutdownHook g_shutdown_hook;

bool TraceEnabled() {
  static const bool enabled = std::getenv("MOCKTAIL_JNI_TRACE") != nullptr;
  return enabled;
}

jobject JniHandleFromIndex(uint32_t index) {
  return reinterpret_cast<jobject>(static_cast<uintptr_t>(index)
                                   << kJniHandleShift);
}

uint32_t JniIndexFromHandle(jobject obj) {
  return static_cast<uint32_t>(reinterpret_cast<uintptr_t>(obj) >>
                               kJniHandleShift);
}

// All metadata access is protected by g_jni_state_mutex. Pages remain
// allocated until shutdown, so a slot's storage does not move.
static SlotMetadata* FindSlot(uint32_t index) {
  auto& page = g_slot_pages[index / kSlotPageSize];
  return page ? &(*page)[index % kSlotPageSize] : nullptr;
}

static SlotMetadata& EnsureSlot(uint32_t index) {
  auto& page = g_slot_pages[index / kSlotPageSize];
  if (!page) page = std::make_unique<SlotPage>();
  return (*page)[index % kSlotPageSize];
}

static uint32_t& RefCount(jobject obj) {
  if (IsSegmentHandle(obj)) return EnsureSlot(JniIndexFromHandle(obj)).refs;
  return g_external_ref_counts[obj];
}

static bool DropRefCount(jobject obj, uint32_t count) {
  if (IsSegmentHandle(obj)) {
    auto* slot = FindSlot(JniIndexFromHandle(obj));
    if (!slot || !slot->refs) return false;
    if (slot->refs > count) {
      slot->refs -= count;
      return false;
    }
    slot->refs = 0;
    return true;
  }
  auto it = g_external_ref_counts.find(obj);
  if (it == g_external_ref_counts.end()) return false;
  if (it->second > count) {
    it->second -= count;
    return false;
  }
  g_external_ref_counts.erase(it);
  return true;
}

bool IsKnownString(jstring str) {
  const auto obj = reinterpret_cast<jobject>(str);
  const auto* slot = IsSegmentHandle(obj) ? FindSlot(JniIndexFromHandle(obj))
                                          : nullptr;
  return slot && slot->is_string;
}

void MarkKnownString(jstring str) {
  const auto obj = reinterpret_cast<jobject>(str);
  if (IsSegmentHandle(obj)) {
    if (auto* slot = FindSlot(JniIndexFromHandle(obj))) slot->is_string = true;
  }
}

static void ReleaseJniReferences(jobject obj, uint32_t count);

void ReleaseLocalFrame(const LocalFrame& frame) {
  if (frame.Small()) {
    JniStateGuard lock;
    frame.ForEach(ReleaseJniReferences);
  } else {
    frame.ForEach(ReleaseJniReferences);
  }
}

void EnsureLocalFrame() {
  if (g_local_frames == nullptr) {
    g_local_frames = new std::vector<LocalFrame>(1);
  }
}

void RegisterLocalRef(jobject obj) {
  if (obj == nullptr) {
    return;
  }
  EnsureLocalFrame();
  g_local_frames->back().Add(obj);
}

void UnregisterLocalRef(jobject obj) {
  if (obj == nullptr || g_local_frames == nullptr) {
    return;
  }
  for (auto frame = g_local_frames->rbegin(); frame != g_local_frames->rend();
       ++frame) {
    if (frame->Remove(obj)) return;
  }
}

// A detached thread can no longer use its local references, so they go the
// way ART drops them on detach.
void ReleaseThreadLocalRefs() {
  const std::unique_ptr<std::vector<LocalFrame>> frames(
      std::exchange(g_local_frames, nullptr));
  if (frames == nullptr) {
    return;
  }
  for (const LocalFrame& frame : *frames) {
    ReleaseLocalFrame(frame);
  }
}

void RetainJniReference(jobject obj) {
  if (obj == nullptr) {
    return;
  }
  JniStateGuard lock;
  ++RefCount(obj);
}

void ReportHandleTableFull();

// Warns once as live slots first pass each mark, so a leak shows in the log
// before the table fills. The caller holds g_jni_state_mutex.
void ReportHandleTableFill() {
  static constexpr std::array<uint32_t, 3> kPercents = {50, 75, 90};
  static std::size_t next = 0;
  if (next >= kPercents.size()) {
    return;
  }
  const std::size_t live =
      static_cast<std::size_t>(g_jni_ref_index - 1) - g_free_slots.size();
  while (next < kPercents.size() &&
         live * 100 >= std::size_t{kJniSegmentCapacity} * kPercents[next]) {
    fprintf(stderr,
            "[JNI] handle table %u%% full: %zu of %u slots live, %zu objects, "
            "%zu arrays\n",
            kPercents[next], live, kJniSegmentCapacity,
            g_live_object_count, g_array_storage.size());
    ++next;
  }
}

int AllocateSegmentSlot(void* value, std::shared_ptr<void> owner = nullptr,
                        SegmentType type = SegmentType::kObject) {
  JniStateGuard lock;
  int index = 0;
  if (!g_free_slots.empty()) {
    index = g_free_slots.back();
    g_free_slots.pop_back();
  } else if (g_jni_ref_index > 0 &&
             static_cast<uint32_t>(g_jni_ref_index) < kJniSegmentCapacity) {
    index = g_jni_ref_index++;
  } else {
    ReportHandleTableFull();
    return 0;
  }
  my_segment[index] = value;
  g_segment_owners[index] = std::move(owner);
  g_segment_types[index].store(static_cast<uint8_t>(type),
                               std::memory_order_release);
  ReportHandleTableFill();
  return index;
}

std::shared_ptr<Class> FallbackClassForName(const std::string& class_name) {
  JniStateGuard lock;
  auto it = g_fallback_classes.find(class_name);
  if (it != g_fallback_classes.end()) {
    return it->second;
  }
  auto cls = std::make_shared<Class>(class_name);
  g_fallback_classes[class_name] = cls;
  return cls;
}

std::shared_ptr<Class> ClassFromJClass(jclass clazz) {
  JniStateGuard lock;
  if (!clazz) {
    return nullptr;
  }
  const uint32_t index = JniIndexFromHandle(reinterpret_cast<jobject>(clazz));
  Class* cls = nullptr;
  if (index > 0 && index < kJniSegmentCapacity) {
    cls = reinterpret_cast<Class*>(my_segment[index]);
    if (g_segment_owners[index]) {
      return std::static_pointer_cast<Class>(g_segment_owners[index]);
    }
  } else {
    cls = reinterpret_cast<Class*>(clazz);
  }
  if (!cls) {
    return nullptr;
  }
  return FallbackClassForName(cls->GetName());
}

jclass StoreClass(std::shared_ptr<Class> cls) {
  JniStateGuard lock;
  if (!cls) {
    return nullptr;
  }
  Class* raw_ptr = cls.get();
  if (const auto cached = g_class_handles.find(raw_ptr);
      cached != g_class_handles.end()) {
    return cached->second;
  }
  int index = AllocateSegmentSlot(raw_ptr, cls, SegmentType::kClass);
  if (index <= 0) {
    return nullptr;
  }
  jclass handle = reinterpret_cast<jclass>(
      JniHandleFromIndex(static_cast<uint32_t>(index)));
  g_class_handles.emplace(raw_ptr, handle);
  return handle;
}

jobject StoreObject(std::unique_ptr<Object> object) {
  JniStateGuard lock;
  Object* raw_ptr = object.get();
  int index = AllocateSegmentSlot(raw_ptr, nullptr, SegmentType::kObject);
  if (index <= 0) {
    return nullptr;
  }
  jobject handle = JniHandleFromIndex(static_cast<uint32_t>(index));
  auto& slot = EnsureSlot(index);
  slot.object = std::move(object);
  slot.refs = 1;
  slot.is_string = false;
  slot.singleton = false;
  ++g_live_object_count;
  RegisterLocalRef(handle);
  return handle;
}

static void ReleaseJniReferences(jobject obj, uint32_t count) {
  if (obj == nullptr || count == 0 || g_shutting_down_jnivm) {
    return;
  }
  JniStateGuard lock;
  if (g_shutting_down_jnivm) {
    return;
  }
  // Every live object and array holds a count, so a handle without one was
  // already released. Releasing it again would queue its slot twice.
  if (!DropRefCount(obj, count)) return;

  if (IsSegmentHandle(obj)) {
    const uint32_t index = JniIndexFromHandle(obj);
    auto* slot = FindSlot(index);
    if (g_segment_types[index].load(std::memory_order_relaxed) ==
        static_cast<uint8_t>(SegmentType::kClass) ||
        (slot && slot->singleton)) return;
    if (slot) slot->is_string = false;
    g_segment_types[index].store(static_cast<uint8_t>(SegmentType::kEmpty),
                                 std::memory_order_release);
    my_segment[index] = nullptr;
    g_segment_owners[index].reset();
    g_free_slots.push_back(static_cast<int>(index));
    // Move out before the destructor can recursively release other slots.
    if (slot) {
      auto dying_object = std::move(slot->object);
      if (dying_object) --g_live_object_count;
    }
    return;
  }
  auto arr_it = g_array_storage.find(reinterpret_cast<jarray>(obj));
  if (arr_it != g_array_storage.end()) {
    std::unique_ptr<PseudoArray> dying_array = std::move(arr_it->second);
    std::vector<jobject> elements = std::move(dying_array->objects);
    g_array_storage.erase(arr_it);
    for (jobject element : elements) ReleaseJniReference(element);
  }
}

void ReleaseJniReference(jobject obj) {
  ReleaseJniReferences(obj, 1);
}

PseudoJavaObject* PseudoObjectFromRef(jobject obj) {
  if (__builtin_expect(obj == nullptr, 0)) {
    return nullptr;
  }
  const uint32_t index = JniIndexFromHandle(obj);
  if (__builtin_expect(index > 0 && index < kJniSegmentCapacity, 1)) {
    const uint8_t type = g_segment_types[index].load(std::memory_order_acquire);
    if (__builtin_expect(type == static_cast<uint8_t>(SegmentType::kObject),
                         1)) {
      void* raw_ptr = my_segment[index];
      if (__builtin_expect(raw_ptr != nullptr, 1)) {
        return static_cast<PseudoJavaObject*>(
            reinterpret_cast<Object*>(raw_ptr));
      }
    }
  }
  return nullptr;
}

bool IsSegmentHandle(jobject obj) {
  const uintptr_t value = reinterpret_cast<uintptr_t>(obj);
  return value != 0 && (value & 0xffff) == 0 &&
         (value >> kJniHandleShift) < kJniSegmentCapacity;
}

jobject MakeObjectForClass(const std::string& class_name) {
  auto cls = FallbackClassForName(class_name);
  return StoreObject(std::make_unique<PseudoJavaObject>(std::move(cls)));
}

jobject MakeObject(jclass clazz) {
  auto cls = ClassFromJClass(clazz);
  if (!cls) {
    cls = FallbackClassForName("java/lang/Object");
  }
  return StoreObject(std::make_unique<PseudoJavaObject>(std::move(cls)));
}

jobject SingletonObject(const std::string& class_name) {
  JniStateGuard lock;
  auto it = g_singleton_objects.find(class_name);
  if (it != g_singleton_objects.end()) {
    return it->second;
  }
  jobject object = MakeObjectForClass(class_name);
  g_singleton_objects[class_name] = object;
  MarkSingletonHandle(object);
  return object;
}

std::string_view ObjectClassName(jobject obj) {
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object) {
    return {};
  }
  const std::shared_ptr<Class>& cls = pseudo_object->GetClass();
  if (!cls) {
    return {};
  }
  return cls->GetName();
}

void MarkSingletonHandle(jobject obj) {
  JniStateGuard lock;
  if (IsSegmentHandle(obj)) {
    if (auto* slot = FindSlot(JniIndexFromHandle(obj))) slot->singleton = true;
  }
}

// Logs once per process which classes hold the live handles, so the leak
// behind a later null FindClass or NewStringUTF can be named.
void ReportHandleTableFull() {
  JniStateGuard lock;
  static bool reported = false;
  if (reported) {
    return;
  }
  reported = true;
  std::unordered_map<std::string_view, std::size_t> live_by_class;
  for (uint32_t index = 1; index < kJniSegmentCapacity; ++index) {
    const auto* slot = FindSlot(index);
    if (!slot || !slot->object) continue;
    std::string_view name = ObjectClassName(JniHandleFromIndex(index));
    ++live_by_class[name.empty() ? std::string_view("<unknown>") : name];
  }
  std::vector<std::pair<std::string_view, std::size_t>> ranked(
      live_by_class.begin(), live_by_class.end());
  const std::size_t shown = std::min<std::size_t>(ranked.size(), 10);
  std::partial_sort(ranked.begin(), ranked.begin() + shown, ranked.end(),
                    [](const auto& a, const auto& b) {
                      return a.second > b.second;
                    });
  fprintf(stderr,
          "[JNI] handle table full (%u slots): %zu objects, %zu classes, "
          "%zu arrays live; new objects return null\n",
          kJniSegmentCapacity, g_live_object_count,
          g_class_handles.size(), g_array_storage.size());
  for (std::size_t i = 0; i < shown; ++i) {
    fprintf(stderr, "[JNI]   %zu x %.*s\n", ranked[i].second,
            static_cast<int>(ranked[i].first.size()), ranked[i].first.data());
  }
}

PseudoArray* ArrayFromRef(jarray array) {
  JniStateGuard lock;
  auto it = g_array_storage.find(array);
  return it == g_array_storage.end() ? nullptr : it->second.get();
}

jbyteArray MakeByteArray(jsize len) {
  auto array = std::make_unique<PseudoArray>();
  if (len > 0) {
    array->bytes.resize(static_cast<std::size_t>(len));
  }
  JniStateGuard lock;
  jbyteArray ref = reinterpret_cast<jbyteArray>(array.get());
  g_array_storage[ref] = std::move(array);
  RefCount(reinterpret_cast<jobject>(ref)) = 1;
  RegisterLocalRef(reinterpret_cast<jobject>(ref));
  return ref;
}

jfloatArray MakeFloatArray(jsize len) {
  auto array = std::make_unique<PseudoArray>();
  if (len > 0) {
    array->floats.resize(static_cast<std::size_t>(len));
  }
  JniStateGuard lock;
  jfloatArray ref = reinterpret_cast<jfloatArray>(array.get());
  g_array_storage[ref] = std::move(array);
  RefCount(reinterpret_cast<jobject>(ref)) = 1;
  RegisterLocalRef(reinterpret_cast<jobject>(ref));
  return ref;
}

jobjectArray MakeObjectArray(jsize len, jobject init) {
  auto array = std::make_unique<PseudoArray>();
  if (len > 0) {
    array->objects.resize(static_cast<std::size_t>(len), init);
  }
  JniStateGuard lock;
  if (len > 0 && init != nullptr) {
    RefCount(init) += static_cast<uint32_t>(len);
  }
  jobjectArray ref = reinterpret_cast<jobjectArray>(array.get());
  g_array_storage[ref] = std::move(array);
  RefCount(reinterpret_cast<jobject>(ref)) = 1;
  RegisterLocalRef(reinterpret_cast<jobject>(ref));
  return ref;
}

PseudoJavaObject::~PseudoJavaObject() {
  object_fields.ForEach(ReleaseJniReference);
}

jobject NewLocalJniReference(jobject obj) {
  if (obj != nullptr) {
    RetainJniReference(obj);
    RegisterLocalRef(obj);
  }
  return obj;
}

void DeleteLocalJniReference(jobject obj) {
  UnregisterLocalRef(obj);
  ReleaseJniReference(obj);
}

void PushLocalJniFrame() {
  EnsureLocalFrame();
  g_local_frames->emplace_back();
}

jobject PopLocalJniFrame(jobject result) {
  EnsureLocalFrame();
  RetainJniReference(result);
  LocalFrame frame = std::move(g_local_frames->back());
  if (g_local_frames->size() > 1)
    g_local_frames->pop_back();
  else
    g_local_frames->back().Clear();
  ReleaseLocalFrame(frame);
  RegisterLocalRef(result);
  return result;
}

}  // namespace jnivm::internal
