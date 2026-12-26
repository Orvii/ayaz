#ifndef MOCKTAIL_JNIVM_JNI_REFERENCES_H_
#define MOCKTAIL_JNIVM_JNI_REFERENCES_H_

#include <string_view>
#include <unordered_set>

#include "jnivm/jnivm.h"
#include "mocktail/host-profile.h"
#include "mocktail/developer-telemetry.h"

namespace jnivm::internal {

// Shared by reference ownership and object/field access. Callers retaining a
// raw PseudoJavaObject pointer must keep its JNI reference alive.
extern std::recursive_mutex g_jni_state_mutex;

// Time only the outer state section. Nested reference helpers acquire the
// same recursive mutex; counting those acquisitions would inflate lock cost.
class JniStateGuard {
 public:
  JniStateGuard() : tracker_(mocktail::profile::Local()) {
    // The default-disabled path has one predictable pointer check. Sample
    // acquisition and hold together, and publish both only after unlock.
    if (auto* telemetry = mocktail::telemetry::LocalCounters();
        __builtin_expect(telemetry != nullptr, false) &&
        telemetry->active.load(std::memory_order_relaxed) &&
        mocktail::telemetry::ShouldSample<mocktail::telemetry::Metric::JniLock,
                                           mocktail::telemetry::kJniSampleEvery>()) {
      AcquireTelemetry();
      return;
    }
    Acquire();
  }
  ~JniStateGuard() {
    g_jni_state_mutex.unlock();
    if (tracker_) FinishProfiled();
    if (__builtin_expect(telemetry_acquired_ != 0, false)) FinishTelemetry();
  }
  JniStateGuard(const JniStateGuard&) = delete;
  JniStateGuard& operator=(const JniStateGuard&) = delete;

 private:
  void Acquire() {
    if (tracker_ == nullptr) {
      g_jni_state_mutex.lock();
      return;
    }
    AcquireProfiled();
  }
  [[gnu::noinline]] void AcquireTelemetry() {
    const auto start = mocktail::telemetry::Clock();
    Acquire();
    telemetry_acquired_ = mocktail::telemetry::Clock();
    telemetry_lock_ns_ = start && telemetry_acquired_ >= start
                            ? telemetry_acquired_ - start : 0;
  }
  [[gnu::noinline]] void FinishTelemetry() {
    using namespace mocktail::telemetry;
    const auto end = Clock();
    if (auto* counters = LocalCounters()) {
      counters->timings[static_cast<unsigned>(Metric::JniLock)].Add(telemetry_lock_ns_);
      if (end >= telemetry_acquired_)
        counters->timings[static_cast<unsigned>(Metric::JniState)].Add(end - telemetry_acquired_);
    }
  }
  // Keep the clock calls out of non-profiled JNI helpers.
  [[gnu::noinline]] void AcquireProfiled() {
    using namespace mocktail::profile;
    if (tracker_->current == Area::JniState) {
      tracker_ = nullptr;
      g_jni_state_mutex.lock();
      return;
    }
    previous_ = tracker_->current;
    tracker_->Switch(Area::JniLock, Now());
    g_jni_state_mutex.lock();
    tracker_->Switch(Area::JniState, Now());
  }
  [[gnu::noinline]] void FinishProfiled() {
    tracker_->Switch(previous_, mocktail::profile::Now());
  }
  mocktail::profile::Tracker* tracker_;
  std::uint64_t telemetry_acquired_ = 0;
  std::uint64_t telemetry_lock_ns_;
  mocktail::profile::Area previous_ = mocktail::profile::Area::Other;
};

// The caller holds the JNI state lock.
bool IsKnownString(jstring str);
void MarkKnownString(jstring str);

inline constexpr uint32_t kJniSegmentCapacity = 100000;
inline constexpr uint32_t kJniHandleShift = 16;

struct PseudoArray {
  std::vector<jbyte> bytes;
  std::vector<jfloat> floats;
  std::vector<jobject> objects;
};

struct PseudoJavaObject : Object {
  explicit PseudoJavaObject(std::shared_ptr<Class> cls)
      : Object(std::move(cls)) {}

  ~PseudoJavaObject() override;

  // Keys point into the interned field-name table, which is never freed.
  std::unordered_map<std::string_view, jobject> object_fields;
  std::unordered_map<std::string_view, jint> int_fields;
  std::unordered_map<std::string_view, jlong> long_fields;
  std::unordered_map<std::string_view, jfloat> float_fields;
  std::unordered_map<std::string_view, jboolean> boolean_fields;
};

bool TraceEnabled();
void RegisterLocalRef(jobject obj);
void UnregisterLocalRef(jobject obj);
void ReleaseThreadLocalRefs();
void RetainJniReference(jobject obj);
void ReleaseJniReference(jobject obj);
jobject NewLocalJniReference(jobject obj);
void DeleteLocalJniReference(jobject obj);
void PushLocalJniFrame();
jobject PopLocalJniFrame(jobject result);
std::shared_ptr<Class> FallbackClassForName(const std::string& name);
std::shared_ptr<Class> ClassFromJClass(jclass clazz);
jclass StoreClass(std::shared_ptr<Class> cls);
jobject StoreObject(std::unique_ptr<Object> object);
PseudoJavaObject* PseudoObjectFromRef(jobject obj);
bool IsSegmentHandle(jobject obj);
jobject MakeObjectForClass(const std::string& name);
jobject MakeObject(jclass clazz);
jobject SingletonObject(const std::string& name);
// Marks a VM-owned handle so detaching its creating thread does not free it.
void MarkSingletonHandle(jobject obj);
std::string_view ObjectClassName(jobject obj);
PseudoArray* ArrayFromRef(jarray array);
jbyteArray MakeByteArray(jsize len);
jfloatArray MakeFloatArray(jsize len);
jobjectArray MakeObjectArray(jsize len, jobject init);

}  // namespace jnivm::internal
#endif
