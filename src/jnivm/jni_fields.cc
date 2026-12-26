#include "jni_fields.h"

#include <deque>

#include "jni_references.h"

namespace jnivm::internal {
namespace {
// deque keeps element addresses as it grows, so the views stay valid.
std::deque<std::string> g_field_name_storage;
std::unordered_set<std::string_view> g_field_names;
std::unordered_map<std::string_view, jobject> g_static_object_fields;
// Names have independent lifetime and never mutate. Lookup need not contend
// with object/reference ownership. Object writers can take this lock while
// holding state, but the name intern path never takes the state lock.
std::mutex g_field_name_mutex;

// Looks up by view first, so a known name never allocates.
std::string_view InternFieldName(std::string_view name) {
  std::lock_guard<std::mutex> lock(g_field_name_mutex);
  if (const auto found = g_field_names.find(name); found != g_field_names.end()) {
    return *found;
  }
  return *g_field_names.insert(g_field_name_storage.emplace_back(name)).first;
}

// Steady-state writes hit an existing key and skip interning.
template <class Value>
Value& FieldSlot(FieldMap<Value>& fields, const char* name) {
  const std::string_view key(name);
  if (auto* found = fields.Find(key)) return *found;
  return fields.Insert(InternFieldName(key));
}

template <class Value>
Value FieldValueOr(const FieldMap<Value>& fields, const char* name,
                   Value fallback) {
  const auto* found = fields.Find(name);
  return found ? *found : fallback;
}
}  // namespace

jfieldID StoreFieldId(const char* name) {
  if (name == nullptr) return nullptr;
  return reinterpret_cast<jfieldID>(
      const_cast<char*>(InternFieldName(name).data()));
}

void SetStaticObjectFieldRaw(const char* name, jobject value) {
  if (name == nullptr) return;
  JniStateGuard lock;
  auto it = g_static_object_fields.find(name);
  if (it == g_static_object_fields.end()) {
    it = g_static_object_fields.emplace(InternFieldName(name), nullptr).first;
  }
  const jobject previous = it->second;
  if (previous == value) return;
  RetainJniReference(value);
  it->second = value;
  ReleaseJniReference(previous);
}

jobject StaticObjectFieldValue(const char* name) {
  if (name == nullptr) return nullptr;
  JniStateGuard lock;
  const auto found = g_static_object_fields.find(name);
  return found == g_static_object_fields.end()
             ? nullptr
             : NewLocalJniReference(found->second);
}

void SetObjectFieldRaw(jobject obj, const char* field_name, jobject value) {
  JniStateGuard lock;
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (pseudo_object && field_name) {
    jobject& slot = FieldSlot(pseudo_object->object_fields, field_name);
    const jobject prev = slot;
    if (prev == value) return;
    RetainJniReference(value);
    slot = value;
    if (prev != nullptr) {
      ReleaseJniReference(prev);
    }
  }
}

void SetIntFieldRaw(jobject obj, const char* field_name, jint value) {
  JniStateGuard lock;
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (pseudo_object && field_name) {
    FieldSlot(pseudo_object->int_fields, field_name) = value;
  }
}

void SetLongFieldRaw(jobject obj, const char* field_name, jlong value) {
  JniStateGuard lock;
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (pseudo_object && field_name) {
    FieldSlot(pseudo_object->long_fields, field_name) = value;
  }
}

void SetFloatFieldRaw(jobject obj, const char* field_name, jfloat value) {
  JniStateGuard lock;
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (pseudo_object && field_name) {
    FieldSlot(pseudo_object->float_fields, field_name) = value;
  }
}

void SetBooleanFieldRaw(jobject obj, const char* field_name, jboolean value) {
  JniStateGuard lock;
  PseudoJavaObject* pseudo_object = PseudoObjectFromRef(obj);
  if (pseudo_object && field_name) {
    FieldSlot(pseudo_object->boolean_fields, field_name) = value;
  }
}

jobject ObjectFieldValue(jobject obj, const char* field_name) {
  JniStateGuard lock;
  auto* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object || !field_name) {
    return nullptr;
  }
  const auto* value = pseudo_object->object_fields.Find(field_name);
  return value ? NewLocalJniReference(*value) : nullptr;
}

jint IntFieldValue(jobject obj, const char* field_name) {
  JniStateGuard lock;
  auto* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object || !field_name) {
    return 0;
  }
  return FieldValueOr(pseudo_object->int_fields, field_name, 0);
}

jboolean BooleanFieldValue(jobject obj, const char* field_name) {
  JniStateGuard lock;
  auto* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object || !field_name) {
    return JNI_FALSE;
  }
  return FieldValueOr(pseudo_object->boolean_fields, field_name,
                      static_cast<jboolean>(JNI_FALSE));
}

jlong LongFieldValue(jobject obj, const char* field_name) {
  JniStateGuard lock;
  auto* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object || !field_name) {
    return 0;
  }
  return FieldValueOr(pseudo_object->long_fields, field_name, jlong{0});
}

jfloat FloatFieldValue(jobject obj, const char* field_name) {
  JniStateGuard lock;
  auto* pseudo_object = PseudoObjectFromRef(obj);
  if (!pseudo_object || !field_name) {
    return 0.0f;
  }
  return FieldValueOr(pseudo_object->float_fields, field_name, 0.0f);
}

}  // namespace jnivm::internal
