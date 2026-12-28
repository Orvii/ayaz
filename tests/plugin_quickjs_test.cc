// The engine as Nightcap builds it: no quickjs-libc, so no file, network or
// process access, and allocation stops at the runtime's memory limit.
#include <string>

#include <gtest/gtest.h>
#include <quickjs.h>

namespace {

class QuickJsTest : public testing::Test {
 protected:
  void SetUp() override {
    runtime_ = JS_NewRuntime();
    ASSERT_NE(runtime_, nullptr);
    JS_SetMemoryLimit(runtime_, 8 * 1024 * 1024);
    context_ = JS_NewContext(runtime_);
    ASSERT_NE(context_, nullptr);
  }
  void TearDown() override {
    JS_FreeContext(context_);
    JS_FreeRuntime(runtime_);
  }

  // The result as a string, or "throw: <message>".
  std::string Eval(const std::string& source) {
    JSValue value = JS_Eval(context_, source.c_str(), source.size(), "<test>",
                            JS_EVAL_TYPE_GLOBAL);
    std::string text;
    if (JS_IsException(value)) {
      JSValue exception = JS_GetException(context_);
      const char* message = JS_ToCString(context_, exception);
      text = std::string("throw: ") + (message ? message : "?");
      JS_FreeCString(context_, message);
      JS_FreeValue(context_, exception);
    } else {
      const char* result = JS_ToCString(context_, value);
      text = result ? result : "";
      JS_FreeCString(context_, result);
    }
    JS_FreeValue(context_, value);
    return text;
  }

  JSRuntime* runtime_ = nullptr;
  JSContext* context_ = nullptr;
};

TEST_F(QuickJsTest, Evaluates) { EXPECT_EQ(Eval("[1, 2, 3].map(x => x * 2).join()"), "2,4,6"); }

TEST_F(QuickJsTest, HasNoHostAccess) {
  EXPECT_EQ(Eval("[typeof std, typeof os, typeof require, typeof Deno, "
                 "typeof process, typeof fetch].join()"),
            "undefined,undefined,undefined,undefined,undefined,undefined");
}

TEST_F(QuickJsTest, StopsAtTheMemoryLimit) {
  const std::string result =
      Eval("const keep = []; for (;;) keep.push(new Array(65536).fill(1));");
  EXPECT_EQ(result.rfind("throw: ", 0), 0u) << result;
  EXPECT_NE(result.find("out of memory"), std::string::npos) << result;
  EXPECT_EQ(Eval("1 + 1"), "2");
}

TEST(QuickJsEntropyTest, ExplicitEntropyFailureDoesNotFallBackToOs) {
  unsigned calls = 0;
  JSRuntimeOptions options{};
  options.version = JS_RUNTIME_OPTIONS_VERSION;
  options.random_opaque = &calls;
  options.random_bytes = [](void* opaque, uint8_t*, size_t) -> int {
    ++*static_cast<unsigned*>(opaque);
    return -1;
  };
  JSRuntime* runtime = JS_NewRuntime3(&options);
  EXPECT_EQ(runtime, nullptr);
  EXPECT_EQ(calls, 1u);
  if (runtime != nullptr) JS_FreeRuntime(runtime);
}

TEST(QuickJsEntropyTest, ExplicitEntropyCallbackSeedsRuntimeAndContext) {
  unsigned calls = 0;
  JSRuntimeOptions options{};
  options.version = JS_RUNTIME_OPTIONS_VERSION;
  options.random_opaque = &calls;
  options.random_bytes = [](void* opaque, uint8_t* bytes, size_t size) -> int {
    ++*static_cast<unsigned*>(opaque);
    // Deterministic only for this test.
    for (size_t i = 0; i < size; ++i) bytes[i] = static_cast<uint8_t>(i + 1);
    return 0;
  };
  JSRuntime* runtime = JS_NewRuntime3(&options);
  ASSERT_NE(runtime, nullptr);
  const unsigned after_runtime = calls;
  JSContext* context = JS_NewContext(runtime);
  EXPECT_NE(context, nullptr);
  EXPECT_GT(after_runtime, 0u);
  EXPECT_GT(calls, after_runtime);
  if (context != nullptr) JS_FreeContext(context);
  JS_FreeRuntime(runtime);
}

}  // namespace
