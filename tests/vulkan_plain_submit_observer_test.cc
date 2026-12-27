#include "mocktail/graphics/vulkan_text_overlay_compositor.h"
#include "window/vulkan_present_progress_gate.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <thread>
#include <utility>

namespace mocktail::graphics {
namespace {

using window::VulkanPresentProgressGate;
using window::VulkanPresentStallReport;
using window::VulkanPresentStallStage;

constexpr std::uint64_t kRender = 42;
constexpr std::uint64_t kFrame = 1000;
constexpr std::uint64_t kOuter = 2000;
constexpr std::uint64_t kBridge = 3000;
constexpr std::uint64_t kSample =
    kBridge + VulkanPresentProgressGate::kStallThresholdNs;

template <typename T>
T Handle(std::uintptr_t value) {
  return reinterpret_cast<T>(value);
}

struct FakeDispatch {
  VulkanPresentProgressGate gate;
  std::mutex mutex;
  std::condition_variable changed;
  bool entered = false;
  bool released = false;
  bool timed_out = false;
  std::atomic<unsigned> queries{0};
  std::atomic<unsigned> raw_calls{0};
  std::atomic<unsigned> observer_calls{0};
  std::atomic<unsigned> present_calls{0};
  std::atomic<unsigned> created{0};
  std::atomic<unsigned> destroyed{0};
  std::atomic<std::uint64_t> outer_sequence{0};
  std::atomic<std::uint64_t> bridge_sequence{0};
  std::atomic<VkResult> observed_result{VK_ERROR_UNKNOWN};
};
FakeDispatch* dispatch = nullptr;

VKAPI_ATTR VkResult VKAPI_CALL CreateSemaphore(
    VkDevice, const VkSemaphoreCreateInfo*, const VkAllocationCallbacks*,
    VkSemaphore* semaphore) {
  ++dispatch->created;
  *semaphore = Handle<VkSemaphore>(0x71);
  return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL DestroySemaphore(
    VkDevice, VkSemaphore, const VkAllocationCallbacks*) {
  ++dispatch->destroyed;
}

VKAPI_ATTR VkResult VKAPI_CALL QueueIdle(VkQueue) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL DeviceIdle(VkDevice) { return VK_SUCCESS; }

VKAPI_ATTR VkResult VKAPI_CALL BlockingSubmit(
    VkQueue queue, std::uint32_t count, const VkSubmitInfo* submits,
    VkFence fence) {
  ++dispatch->raw_calls;
  EXPECT_EQ(queue, Handle<VkQueue>(0x51));
  EXPECT_EQ(count, 1u);
  EXPECT_EQ(fence, VK_NULL_HANDLE);
  if (count != 1 || submits == nullptr) return VK_ERROR_UNKNOWN;
  EXPECT_EQ(submits[0].commandBufferCount, 0u);
  EXPECT_EQ(submits[0].waitSemaphoreCount, 1u);
  EXPECT_EQ(submits[0].signalSemaphoreCount, 1u);
  if (submits[0].waitSemaphoreCount != 1 ||
      submits[0].signalSemaphoreCount != 1 ||
      submits[0].pWaitSemaphores == nullptr ||
      submits[0].pSignalSemaphores == nullptr ||
      submits[0].pWaitDstStageMask == nullptr) return VK_ERROR_UNKNOWN;
  EXPECT_EQ(submits[0].pWaitSemaphores[0], Handle<VkSemaphore>(0x21));
  EXPECT_EQ(submits[0].pSignalSemaphores[0], Handle<VkSemaphore>(0x71));
  EXPECT_EQ(submits[0].pWaitDstStageMask[0],
            VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);

  std::unique_lock<std::mutex> lock(dispatch->mutex);
  dispatch->entered = true;
  dispatch->changed.notify_all();
  if (!dispatch->changed.wait_for(lock, std::chrono::seconds(10),
                                  [] { return dispatch->released; })) {
    dispatch->timed_out = true;
    return VK_TIMEOUT;
  }
  return VK_ERROR_DEVICE_LOST;
}

VKAPI_ATTR VkResult VKAPI_CALL HostPresent(
    VkQueue, const VkPresentInfoKHR* info) {
  ++dispatch->present_calls;
  if (info->pResults != nullptr) info->pResults[0] = VK_SUCCESS;
  return VK_SUCCESS;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL DeviceProc(
    VkDevice, const char* name) {
  ++dispatch->queries;
#define HOST_PROC(vk_name, function) \
  if (std::strcmp(name, vk_name) == 0) \
    return reinterpret_cast<PFN_vkVoidFunction>(function)
  HOST_PROC("vkQueueSubmit", BlockingSubmit);
  HOST_PROC("vkQueueWaitIdle", QueueIdle);
  HOST_PROC("vkDeviceWaitIdle", DeviceIdle);
  HOST_PROC("vkCreateSemaphore", CreateSemaphore);
  HOST_PROC("vkDestroySemaphore", DestroySemaphore);
#undef HOST_PROC
  return nullptr;
}

VkResult ObserveSubmit(PFN_vkQueueSubmit raw, VkQueue queue,
                       std::uint32_t count, const VkSubmitInfo* submits,
                       VkFence fence) {
  ++dispatch->observer_calls;
  EXPECT_EQ(raw, BlockingSubmit);
  const auto sequence = dispatch->gate.NotifyCallBegin(
      "vkQueueSubmit(plain-present)", kBridge, kRender);
  dispatch->bridge_sequence.store(sequence, std::memory_order_release);
  const VkResult result = raw(queue, count, submits, fence);
  dispatch->observed_result.store(result, std::memory_order_release);
  dispatch->gate.NotifyCallEnd(sequence, result, kSample + 1, kRender);
  return result;
}

// Release the fake call before joining, including on a fatal assertion.
class PresentRun final {
 public:
  PresentRun(FakeDispatch& state, std::thread worker)
      : state_(state), worker_(std::move(worker)) {}
  ~PresentRun() { Finish(); }

  void Finish() {
    {
      std::lock_guard<std::mutex> lock(state_.mutex);
      state_.released = true;
    }
    state_.changed.notify_all();
    if (worker_.joinable()) worker_.join();
  }

 private:
  FakeDispatch& state_;
  std::thread worker_;
};

class VulkanPlainSubmitObserverTest : public testing::Test {
 protected:
  void SetUp() override {
    dispatch = &native;
    ASSERT_TRUE(native.gate.Activate());
    native.gate.NotifyFramePresented(kFrame, 1, kRender);
  }

  void TearDown() override {
    EXPECT_EQ(compositor.DestroyDevice(device), VK_SUCCESS);
    dispatch = nullptr;
  }

  bool Register() {
    if (!compositor.RegisterPresentationDevice(device, 3, DeviceProc) ||
        !compositor.RegisterQueue(device, queue, 3, 0)) return false;
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.imageFormat = VK_FORMAT_B8G8R8A8_UNORM;
    info.imageExtent = {32, 32};
    info.imageArrayLayers = 1;
    info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    info.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    info.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    const VkImage image = Handle<VkImage>(0x81);
    return compositor.RegisterSwapchain(device, swapchain, info, &image, 1);
  }

  VkPresentInfoKHR PresentInfo(VkResult* result) const {
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.waitSemaphoreCount = 1;
    info.pWaitSemaphores = &guest;
    info.swapchainCount = 1;
    info.pSwapchains = &swapchain;
    info.pImageIndices = &image_index;
    info.pResults = result;
    return info;
  }

  FakeDispatch native;
  VulkanTextOverlayCompositor compositor;
  const VkDevice device = Handle<VkDevice>(0x41);
  const VkQueue queue = Handle<VkQueue>(0x51);
  const VkSwapchainKHR swapchain = Handle<VkSwapchainKHR>(0x61);
  const VkSemaphore guest = Handle<VkSemaphore>(0x21);
  const std::uint32_t image_index = 0;
};

TEST_F(VulkanPlainSubmitObserverTest, BlockedRawSubmitIsVisibleAndLossSkipsWsi) {
  ASSERT_TRUE(Register());
  const unsigned queries_after_registration = native.queries.load();
  ASSERT_GT(queries_after_registration, 0u);
  VkResult per_swapchain = VK_SUCCESS;
  VkResult returned = VK_SUCCESS;
  const auto info = PresentInfo(&per_swapchain);
  PresentRun run(native, std::thread([&] {
    const auto outer = native.gate.NotifyCallBegin(
        "vkQueuePresentKHR(adapter)", kOuter, kRender);
    native.outer_sequence.store(outer, std::memory_order_release);
    returned = compositor.QueuePresent(queue, &info, HostPresent, ObserveSubmit);
    native.gate.NotifyCallEnd(outer, returned, kSample + 2, kRender);
  }));

  bool entered = false;
  {
    std::unique_lock<std::mutex> lock(native.mutex);
    entered = native.changed.wait_for(lock, std::chrono::seconds(5),
                                      [&] { return native.entered; });
  }
  ASSERT_TRUE(entered);
  VulkanPresentStallReport report;
  ASSERT_TRUE(native.gate.SnapshotStall(kSample, 1, &report));
  EXPECT_EQ(report.stage, VulkanPresentStallStage::kInsideVulkanCall);
  EXPECT_EQ(report.call_sequence, native.outer_sequence.load());
  EXPECT_STREQ(report.call_name, "vkQueuePresentKHR(adapter)");
  EXPECT_EQ(report.oldest_active_call_sequence, report.call_sequence);
  EXPECT_EQ(report.latest_render_call_sequence, native.bridge_sequence.load());
  EXPECT_STREQ(report.latest_render_call_name, "vkQueueSubmit(plain-present)");
  EXPECT_EQ(report.latest_render_call_thread_id, kRender);
  EXPECT_EQ(report.latest_render_call_elapsed_ns, kSample - kBridge);
  EXPECT_EQ(native.raw_calls.load(), 1u);
  EXPECT_EQ(native.observer_calls.load(), 1u);
  EXPECT_EQ(native.present_calls.load(), 0u);
  EXPECT_EQ(native.queries.load(), queries_after_registration);

  run.Finish();
  EXPECT_FALSE(native.timed_out);
  EXPECT_EQ(native.observed_result.load(), VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(returned, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(per_swapchain, VK_ERROR_DEVICE_LOST);
  EXPECT_EQ(native.present_calls.load(), 0u);
  ASSERT_TRUE(native.gate.SnapshotStall(kSample + 3, 1, &report));
  EXPECT_EQ(report.call_sequence, 0u);
  EXPECT_EQ(report.oldest_active_call_sequence, 0u);
  EXPECT_EQ(report.latest_render_call_sequence, 0u);
  EXPECT_EQ(report.latest_render_call_name, nullptr);
  EXPECT_EQ(report.last_completed_call_sequence, native.outer_sequence.load());
  EXPECT_EQ(report.last_completed_call_result, VK_ERROR_DEVICE_LOST);
}

TEST_F(VulkanPlainSubmitObserverTest, FallbackDoesNotInventRawSubmitObservation) {
  VkResult per_swapchain = VK_ERROR_UNKNOWN;
  const auto info = PresentInfo(&per_swapchain);
  EXPECT_EQ(compositor.QueuePresent(queue, &info, HostPresent, ObserveSubmit),
            VK_SUCCESS);
  EXPECT_EQ(per_swapchain, VK_SUCCESS);
  EXPECT_EQ(native.observer_calls.load(), 0u);
  EXPECT_EQ(native.raw_calls.load(), 0u);
  EXPECT_EQ(native.present_calls.load(), 1u);
  EXPECT_EQ(native.queries.load(), 0u);
}

}  // namespace
}  // namespace mocktail::graphics
