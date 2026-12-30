#include "mocktail/graphics/vulkan_etc2_emulation.h"
#include "../src/graphics/etc2-submit.h"

#include <gtest/gtest.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace mocktail::graphics {
namespace {

template <class T> T Handle(std::uintptr_t n) {
  return reinterpret_cast<T>(n);
}
const auto kDevice = Handle<VkDevice>(0x801);
const auto kPhysical = Handle<VkPhysicalDevice>(0x802);
const auto kSource = Handle<VkBuffer>(0x803);
const auto kSourceMemory = Handle<VkDeviceMemory>(0x804);
const auto kStaging = Handle<VkBuffer>(0x805);
const auto kStagingMemory = Handle<VkDeviceMemory>(0x806);
const auto kCommand = Handle<VkCommandBuffer>(0x807);
const auto kImage = Handle<VkImage>(0x808);
const auto kFence = Handle<VkFence>(0x809);
const auto kPrimary = Handle<VkCommandBuffer>(0x810);

struct FakeDriver {
  std::array<unsigned char, 64> source{};
  unsigned char* staging = nullptr;
  VkBufferImageCopy copy{};
  unsigned copies = 0;
  unsigned submissions = 0;
  bool gpu_read_pending = false;
  bool fail_wait = false;
  unsigned waits = 0;
  unsigned fence_creates = 0;
  unsigned fence_destroys = 0;
  bool destroyed_pending_fence = false;
  unsigned staging_frees = 0;
  unsigned staging_destroys = 0;
  bool destroyed_pending_staging = false;

  // A CPU-write detector, not an implementation of GPU memory protection.
  // The fake GPU retains the recorded staging slice until Complete().
  bool Submit() {
    ++submissions;
    gpu_read_pending = true;
    return mprotect(staging, 4096, PROT_READ) == 0;
  }
  bool Complete() {
    gpu_read_pending = false;
    return mprotect(staging, 4096, PROT_READ | PROT_WRITE) == 0;
  }
};
FakeDriver* driver = nullptr;

void WriteFault(int, siginfo_t* info, void*) {
  const auto address = reinterpret_cast<std::uintptr_t>(info->si_addr);
  const auto begin = reinterpret_cast<std::uintptr_t>(driver->staging);
  // Distinguish a protection fault on staging from an unrelated crash.
  std::_Exit(info->si_code == SEGV_ACCERR && address >= begin &&
                    address - begin < 4096 ? 90 : 91);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateImage(VkDevice, const VkImageCreateInfo*,
    const VkAllocationCallbacks*, VkImage* out) {
  *out = kImage;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL CreateBuffer(VkDevice,
    const VkBufferCreateInfo* info, const VkAllocationCallbacks*, VkBuffer* out) {
  *out = info->size == 4096 ? kStaging : kSource;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Requirements(VkDevice, VkBuffer, VkMemoryRequirements* out) {
  *out = {4096, 16, 1};
}
VKAPI_ATTR VkResult VKAPI_CALL Allocate(VkDevice, const VkMemoryAllocateInfo*,
    const VkAllocationCallbacks*, VkDeviceMemory* out) {
  *out = kStagingMemory;
  return VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL Bind(VkDevice, VkBuffer, VkDeviceMemory,
    VkDeviceSize) { return VK_SUCCESS; }
VKAPI_ATTR VkResult VKAPI_CALL Map(VkDevice, VkDeviceMemory memory,
    VkDeviceSize offset, VkDeviceSize, VkMemoryMapFlags, void** out) {
  *out = memory == kSourceMemory ? driver->source.data() + offset
                                : driver->staging + offset;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL Unmap(VkDevice, VkDeviceMemory) {}
VKAPI_ATTR void VKAPI_CALL Free(VkDevice, VkDeviceMemory memory,
    const VkAllocationCallbacks*) {
  if (memory == kStagingMemory) {
    ++driver->staging_frees;
    driver->destroyed_pending_staging |= driver->gpu_read_pending;
  }
}
VKAPI_ATTR void VKAPI_CALL DestroyBuffer(VkDevice, VkBuffer buffer,
    const VkAllocationCallbacks*) {
  if (buffer == kStaging) {
    ++driver->staging_destroys;
    driver->destroyed_pending_staging |= driver->gpu_read_pending;
  }
}
VKAPI_ATTR void VKAPI_CALL DestroyImage(VkDevice, VkImage,
    const VkAllocationCallbacks*) {}
VKAPI_ATTR void VKAPI_CALL Copy(VkCommandBuffer command, VkBuffer buffer,
    VkImage, VkImageLayout, std::uint32_t count, const VkBufferImageCopy* regions) {
  if (command == kCommand && buffer == kStaging && count == 1) {
    driver->copy = regions[0];
    ++driver->copies;
  }
}
VKAPI_ATTR VkResult VKAPI_CALL CreateFence(VkDevice, const VkFenceCreateInfo*,
    const VkAllocationCallbacks*, VkFence* out) {
  *out = kFence;
  ++driver->fence_creates;
  return VK_SUCCESS;
}
VKAPI_ATTR void VKAPI_CALL DestroyFence(VkDevice, VkFence,
    const VkAllocationCallbacks*) {
  ++driver->fence_destroys;
  driver->destroyed_pending_fence |= driver->gpu_read_pending;
}
VKAPI_ATTR VkResult VKAPI_CALL FenceStatus(VkDevice, VkFence) {
  return driver->gpu_read_pending ? VK_NOT_READY : VK_SUCCESS;
}
VKAPI_ATTR VkResult VKAPI_CALL WaitFence(VkDevice, std::uint32_t count,
    const VkFence* fences, VkBool32, std::uint64_t) {
  if (count != 1 || fences[0] != kFence) return VK_ERROR_UNKNOWN;
  ++driver->waits;
  if (driver->fail_wait) return VK_TIMEOUT;
  return driver->Complete() ? VK_SUCCESS : VK_ERROR_UNKNOWN;
}

VKAPI_ATTR void VKAPI_CALL Execute(VkCommandBuffer, std::uint32_t,
    const VkCommandBuffer*) {}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Get(VkDevice, const char* name) {
#define PROC(n, f) if (std::strcmp(name, n) == 0) return reinterpret_cast<PFN_vkVoidFunction>(f)
  PROC("vkCreateImage", CreateImage);
  PROC("vkDestroyImage", DestroyImage);
  PROC("vkCreateBuffer", CreateBuffer);
  PROC("vkGetBufferMemoryRequirements", Requirements);
  PROC("vkAllocateMemory", Allocate);
  PROC("vkBindBufferMemory", Bind);
  PROC("vkMapMemory", Map);
  PROC("vkUnmapMemory", Unmap);
  PROC("vkFreeMemory", Free);
  PROC("vkDestroyBuffer", DestroyBuffer);
  PROC("vkCmdCopyBufferToImage", Copy);
  PROC("vkCreateFence", CreateFence);
  PROC("vkDestroyFence", DestroyFence);
  PROC("vkGetFenceStatus", FenceStatus);
  PROC("vkWaitForFences", WaitFence);
  PROC("vkCmdExecuteCommands", Execute);
#undef PROC
  return nullptr;
}

int Scenario(bool complete_before_resubmit, bool timeout = false,
             bool use_guest_fence = false, bool failed_submit = false,
             bool secondary = false, bool park = false, bool submit2 = false) {
  // Only the child can fault; never write a core or invoke the real GPU.
  const rlimit no_core{0, 0};
  if (setrlimit(RLIMIT_CORE, &no_core) != 0) return 1;
  alarm(5);
  FakeDriver fake;
  driver = &fake;
  void* page = mmap(nullptr, 4096, PROT_READ | PROT_WRITE,
                    MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (page == MAP_FAILED) return 2;
  fake.staging = static_cast<unsigned char*>(page);
  std::memset(fake.staging, 0xaa, 4096);

  VulkanEtc2Emulation emulation(4096, 0, false);
  VkPhysicalDeviceMemoryProperties properties{};
  properties.memoryTypeCount = 1;
  properties.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, properties, Get,
                           false, false, false, false, true);
  VkMemoryAllocateInfo allocation{};
  allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocation.allocationSize = fake.source.size();
  emulation.TrackAllocation(kDevice, &allocation, kSourceMemory);
  if (emulation.BindBufferMemory(kDevice, kSource, kSourceMemory, 0) != VK_SUCCESS)
    return 3;
  VkImageCreateInfo image{};
  image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  image.extent = {4, 4, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImage handle = VK_NULL_HANDLE;
  if (emulation.CreateImage(kDevice, &image, nullptr, &handle) != VK_SUCCESS)
    return 4;
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {4, 4, 1};
  emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, handle,
      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
  const VkCommandBuffer submitted = secondary ? kPrimary : kCommand;
  if (secondary) emulation.CmdExecuteCommands(kDevice, kPrimary, 1, &kCommand);
  const auto prepare = [&] {
    if (!secondary) return emulation.PrepareSubmit(&submitted, 1, false);
    Etc2SubmitWait wait;
    if (submit2) {
      VkCommandBufferSubmitInfo command{};
      command.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO;
      command.commandBuffer = submitted;
      VkSubmitInfo2 submit{};
      submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2;
      submit.commandBufferInfoCount = 1;
      submit.pCommandBufferInfos = &command;
      detail::SubmitScratch<VkSubmitInfo2> scratch;
      detail::PrepareEtc2Submit(emulation, VK_NULL_HANDLE, 1, &submit, scratch,
          false, &wait.status, nullptr, &wait.staging_commands);
    } else {
      VkSubmitInfo submit{};
      submit.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
      submit.commandBufferCount = 1;
      submit.pCommandBuffers = &submitted;
      detail::SubmitScratch<VkSubmitInfo> scratch;
      detail::PrepareEtc2Submit(emulation, VK_NULL_HANDLE, 1, &submit, scratch,
          false, &wait.status, nullptr, &wait.staging_commands);
    }
    return wait;
  };
  if (!emulation.HasTrackedGpuReadCommands(kDevice, &submitted, 1)) return 19;
  VkSubmitInfo empty{};
  if (detail::LockStagingSubmit(emulation, kDevice, 1, &empty).owns_lock())
    return 20;
  const auto first = prepare();
  if (fake.copies != 1 || fake.copy.bufferOffset >= 4096 ||
      first.status != VK_SUCCESS || first.staging_commands.size() != 1 ||
      first.staging_commands.front() != kCommand ||
      fake.staging[fake.copy.bufferOffset] == 0xaa) return 5;

  // Model the adapter's successful forwarding and completion registration.
  VkFence fence = VK_NULL_HANDLE;
  const VkFence guest = use_guest_fence ? kFence : VK_NULL_HANDLE;
  if (emulation.CreateGpuReadFence(kDevice, guest, &fence) != VK_SUCCESS ||
      fence != kFence) return 11;
  if (failed_submit) {
    emulation.NoteGpuReadSubmission(kDevice, first.staging_commands, guest,
                                    fence, VK_ERROR_OUT_OF_HOST_MEMORY);
    if (fake.fence_destroys != (use_guest_fence ? 0u : 1u)) return 12;
    if (prepare().status != VK_SUCCESS ||
        fake.waits != 0) return 13;
    emulation.ReleaseCommandBuffer(kCommand);
    emulation.DestroyDevice(kDevice);
    munmap(page, 4096);
    return 0;
  }
  if (!fake.Submit()) return 6;
  emulation.NoteGpuReadSubmission(kDevice, first.staging_commands, guest,
                                  fence, VK_SUCCESS);
  struct sigaction action{};
  action.sa_sigaction = WriteFault;
  action.sa_flags = SA_SIGINFO;
  sigemptyset(&action.sa_mask);
  if (sigaction(SIGSEGV, &action, nullptr) != 0) return 10;
  if (park) {
    const auto old_offset = fake.copy.bufferOffset;
    emulation.ReleaseCommandBuffer(kCommand);
    emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, handle,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    if (fake.copies != 2 || fake.copy.bufferOffset == old_offset) return 18;
  }
  if (complete_before_resubmit && !fake.Complete()) return 7;
  if (complete_before_resubmit && use_guest_fence)
    emulation.CompleteGpuReadFence(kDevice, guest);
  // The protected page remains unwritable until the fake GPU fence completes.
  fake.fail_wait = timeout;
  auto second = prepare();
  if (timeout) {
    if (second.status != VK_ERROR_UNKNOWN || !fake.gpu_read_pending ||
        fake.waits != 1) return 14;
    fake.fail_wait = false;
    second = prepare();
  }
  if (second.status != VK_SUCCESS || fake.gpu_read_pending ||
      second.staging_commands.size() != 1) return 8;
  if (fake.waits != (timeout ? 2u :
      complete_before_resubmit && use_guest_fence ? 0u : 1u)) return 15;
  if (emulation.CreateGpuReadFence(kDevice, guest, &fence) != VK_SUCCESS ||
      !fake.Submit() || fake.submissions != 2) return 9;
  emulation.NoteGpuReadSubmission(kDevice, second.staging_commands, guest,
                                  fence, VK_SUCCESS);
  if (!fake.Complete()) return 16;
  if (use_guest_fence) emulation.CompleteGpuReadFence(kDevice, guest);
  emulation.ReleaseCommandBuffer(kCommand);
  emulation.DestroyDevice(kDevice);
  if (fake.destroyed_pending_fence || fake.fence_creates != fake.fence_destroys ||
      fake.fence_creates != (use_guest_fence ? 0u : 2u)) return 17;
  munmap(page, 4096);
  return 0;
}

int RunChild(bool complete_before_resubmit, bool timeout = false,
             bool use_guest_fence = false, bool failed_submit = false,
             bool secondary = false, bool park = false, bool submit2 = false) {
  const pid_t child = fork();
  if (child < 0) return -1;
  if (child == 0) std::_Exit(Scenario(complete_before_resubmit, timeout,
                                      use_guest_fence, failed_submit,
                                      secondary, park, submit2));
  int status = 0;
  if (waitpid(child, &status, 0) != child) return -1;
  if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
  return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

TEST(Etc2PendingStagingTest, CompletedReadAllowsRepeatedPreparation) {
  EXPECT_EQ(RunChild(true), 0);
}

TEST(Etc2PendingStagingTest, PendingReadMustNotBeOverwritten) {
  EXPECT_EQ(RunChild(false), 0)
      << "90 identifies a protection fault inside the fake pending GPU read page";
}

TEST(Etc2PendingStagingTest, TimeoutDoesNotRewritePendingStaging) {
  EXPECT_EQ(RunChild(false, true), 0);
}

TEST(Etc2PendingStagingTest, RetiredGuestFenceDoesNotWaitOnReusedHandle) {
  EXPECT_EQ(RunChild(true, false, true), 0);
}

TEST(Etc2PendingStagingTest, FailedSubmitDoesNotRecordGpuRead) {
  EXPECT_EQ(RunChild(false, false, false, true), 0);
}

TEST(Etc2PendingStagingTest, SecondaryReadsAreTrackedThroughLegacySubmit) {
  EXPECT_EQ(RunChild(false, false, false, false, true), 0);
}

TEST(Etc2PendingStagingTest, SecondaryReadsAreTrackedThroughSubmit2) {
  EXPECT_EQ(RunChild(false, false, false, false, true, false, true), 0);
}

TEST(Etc2PendingStagingTest, PendingReleaseParksStagingUntilCompletion) {
  EXPECT_EQ(RunChild(true, false, true, false, false, true), 0);
}

// Independent ownership check: a completed GPU read does not remove the
// recorded command's references. Only command retirement may return its slice.
VKAPI_ATTR void VKAPI_CALL CaptureOwnershipCopy(VkCommandBuffer, VkBuffer buffer,
    VkImage, VkImageLayout, std::uint32_t count, const VkBufferImageCopy* regions) {
  if (buffer == kStaging && count == 1) {
    driver->copy = regions[0];
    ++driver->copies;
  }
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL OwnershipGet(VkDevice device, const char* name) {
  if (std::strcmp(name, "vkCmdCopyBufferToImage") == 0)
    return reinterpret_cast<PFN_vkVoidFunction>(CaptureOwnershipCopy);
  return Get(device, name);
}

void VerifyOwnership(bool release_while_pending) {
  FakeDriver fake;
  std::array<unsigned char, 4096> page{};
  // This fixture only observes ranges. The original tests cover protected
  // GPU-read pages; do not apply mprotect to the test process's stack.
  fake.staging = page.data();
  driver = &fake;
  VulkanEtc2Emulation emulation(4096, 0, false);
  VkPhysicalDeviceMemoryProperties properties{};
  properties.memoryTypeCount = 1;
  properties.memoryTypes[0].propertyFlags =
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
  emulation.RegisterDevice(kDevice, kPhysical, true, properties, OwnershipGet,
                           false, false, false, false, true);
  VkMemoryAllocateInfo allocation{};
  allocation.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  allocation.allocationSize = fake.source.size();
  emulation.TrackAllocation(kDevice, &allocation, kSourceMemory);
  ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kSourceMemory, 0), VK_SUCCESS);
  VkImageCreateInfo image{};
  image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  image.imageType = VK_IMAGE_TYPE_2D;
  image.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
  image.extent = {4, 4, 1};
  image.mipLevels = image.arrayLayers = 1;
  image.samples = VK_SAMPLE_COUNT_1_BIT;
  image.tiling = VK_IMAGE_TILING_OPTIMAL;
  image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  VkImage target = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateImage(kDevice, &image, nullptr, &target), VK_SUCCESS);
  VkBufferImageCopy region{};
  region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  region.imageExtent = {4, 4, 1};
  auto record = [&](VkCommandBuffer command) {
    const auto before = fake.copies;
    emulation.CmdCopyBufferToImage(kDevice, command, kSource, target,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    EXPECT_EQ(fake.copies, before + 1);
    return fake.copy.bufferOffset;
  };
  const auto a = kCommand;
  const auto b = Handle<VkCommandBuffer>(0x820);
  const auto c = Handle<VkCommandBuffer>(0x821);
  const auto original = record(a);
  const auto first = emulation.PrepareSubmit(&a, 1, false);
  ASSERT_EQ(first.status, VK_SUCCESS);
  ASSERT_EQ(first.staging_commands.size(), 1u);
  VkFence host = VK_NULL_HANDLE;
  ASSERT_EQ(emulation.CreateGpuReadFence(kDevice, kFence, &host), VK_SUCCESS);
  ASSERT_EQ(host, kFence);
  fake.gpu_read_pending = true;
  emulation.NoteGpuReadSubmission(kDevice, first.staging_commands, kFence,
                                  host, VK_SUCCESS);

  if (release_while_pending) {
    // Deliberately model a premature guest retirement. The parked range must
    // stay unavailable until explicit GPU completion.
    emulation.ReleaseCommandBuffer(a);
  } else {
    fake.gpu_read_pending = false;
    emulation.CompleteGpuReadFence(kDevice, kFence);
  }
  const auto other = record(b);
  EXPECT_NE(other, original);
  if (release_while_pending) {
    fake.gpu_read_pending = false;
    emulation.CompleteGpuReadFence(kDevice, kFence);
  } else {
    emulation.ReleaseCommandBuffer(a);
  }
  // No extra submit, idle or fence wait is needed to reclaim a safe range.
  EXPECT_EQ(record(c), original);
  EXPECT_EQ(fake.waits, 0u);
  emulation.ReleaseCommandBuffer(b);
  emulation.ReleaseCommandBuffer(c);
  emulation.DestroyDevice(kDevice);
  driver = nullptr;
}

TEST(Etc2PendingStagingTest, CompletedReadStillOwnsRecordedSliceUntilRelease) {
  VerifyOwnership(false);
}

TEST(Etc2PendingStagingTest, ReleasedPendingSliceReclaimedOnlyOnCompletion) {
  VerifyOwnership(true);
}

TEST(Etc2PendingStagingTest, HaswellFreesEmptyBlockImmediatelyAfterBothOwnersRelease) {
  for (bool retire_first : {false, true}) {
    SCOPED_TRACE(retire_first);
    FakeDriver fake;
    std::array<unsigned char, 4096> page{};
    fake.staging = page.data();
    driver = &fake;
    VulkanEtc2Emulation emulation(4096, kEtc2StagingIdleNs, true);
    VkPhysicalDeviceMemoryProperties properties{};
    properties.memoryTypeCount = 1;
    properties.memoryTypes[0].propertyFlags =
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    emulation.RegisterDevice(kDevice, kPhysical, true, properties, Get,
                             false, false, false, false, true, true);
    VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    allocation.allocationSize = fake.source.size();
    emulation.TrackAllocation(kDevice, &allocation, kSourceMemory);
    ASSERT_EQ(emulation.BindBufferMemory(kDevice, kSource, kSourceMemory, 0),
              VK_SUCCESS);
    VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    image.imageType = VK_IMAGE_TYPE_2D;
    image.format = VK_FORMAT_EAC_R11_UNORM_BLOCK;
    image.extent = {4, 4, 1};
    image.mipLevels = image.arrayLayers = 1;
    image.samples = VK_SAMPLE_COUNT_1_BIT;
    image.tiling = VK_IMAGE_TILING_OPTIMAL;
    image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    VkImage target = VK_NULL_HANDLE;
    ASSERT_EQ(emulation.CreateImage(kDevice, &image, nullptr, &target), VK_SUCCESS);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {4, 4, 1};
    emulation.CmdCopyBufferToImage(kDevice, kCommand, kSource, target,
        VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    const auto prepared = emulation.PrepareSubmit(&kCommand, 1);
    ASSERT_EQ(prepared.status, VK_SUCCESS);
    ASSERT_EQ(prepared.staging_commands.size(), 1u);
    VkFence host = VK_NULL_HANDLE;
    ASSERT_EQ(emulation.CreateGpuReadFence(kDevice, kFence, &host), VK_SUCCESS);
    fake.gpu_read_pending = true;
    emulation.NoteGpuReadSubmission(kDevice, prepared.staging_commands,
                                    kFence, host, VK_SUCCESS);
    if (retire_first) {
      emulation.ReleaseCommandBuffer(kCommand);
    } else {
      fake.gpu_read_pending = false;
      emulation.CompleteGpuReadFence(kDevice, kFence);
    }
    EXPECT_EQ(fake.staging_frees, 0u);
    EXPECT_EQ(fake.staging_destroys, 0u);
    if (retire_first) {
      fake.gpu_read_pending = false;
      emulation.CompleteGpuReadFence(kDevice, kFence);
    } else {
      emulation.ReleaseCommandBuffer(kCommand);
    }
    // No subsequent submit, sleep, or worker drain is required.
    EXPECT_EQ(fake.staging_frees, 1u);
    EXPECT_EQ(fake.staging_destroys, 1u);
    EXPECT_FALSE(fake.destroyed_pending_staging);
    emulation.DestroyDevice(kDevice);
    EXPECT_EQ(fake.staging_frees, 1u);
    driver = nullptr;
  }
}

}  // namespace
}  // namespace mocktail::graphics
