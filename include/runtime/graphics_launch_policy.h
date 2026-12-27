#ifndef MOCKTAIL_RUNTIME_GRAPHICS_LAUNCH_POLICY_H_
#define MOCKTAIL_RUNTIME_GRAPHICS_LAUNCH_POLICY_H_

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "runtime/runtime_config.h"

namespace mocktail {
namespace runtime {

// Readable ICD manifest for `vendor` that this build can actually load, or an
// empty path. Directories are searched in order; a manifest built for another
// architecture is never selected.
std::string SelectVulkanIcdManifest(
    const std::vector<std::filesystem::path>& directories,
    std::string_view vendor);

// One GPU as the kernel reports it.
struct HostGpu {
  unsigned int vendor = 0;    // PCI vendor ID.
  std::string kernel_driver;  // Bound kernel driver; empty when unknown.
  unsigned int device = 0;    // PCI device ID; zero when unknown.
};

struct VulkanIcdSelection {
  // Empty when no GPU has a usable driver. Intel pins ANV and hasvk together
  // (colon-separated): each claims only its own GPU generations.
  std::string manifest;
  unsigned int vendor = 0;
  std::vector<std::string> skipped;  // Why each passed-over GPU was skipped.
};

// ICD manifest for the first GPU whose bound kernel driver has an installed
// Vulkan driver. NVIDIA and AMD cards are tried before Intel when
// `prefer_discrete` is set, and after it otherwise. A GPU with an unknown
// kernel driver is matched by vendor alone; one bound to a non-graphics
// driver (vfio-pci, pci-stub) is skipped.
VulkanIcdSelection SelectHostVulkanIcd(
    const std::vector<HostGpu>& gpus,
    const std::vector<std::filesystem::path>& directories,
    bool prefer_discrete);

std::vector<std::filesystem::path> VulkanIcdDirectories(
    const char* xdg_data_home, const char* xdg_data_dirs, const char* home);

enum class HostVulkanDevices { kHardware, kSoftwareOnly, kNone, kUnknown };

// Enumerates host Vulkan devices in a short-lived child process, so a driver
// that crashes or hangs on instance teardown never touches this process.
// kUnknown when the probe could not run or timed out.
HostVulkanDevices ProbeHostVulkanDevices();

using HostVulkanProbe = HostVulkanDevices (*)();

// GPUs listed under /sys/class/drm.
std::vector<HostGpu> DetectHostGpus();

using HostGpuDetector = std::vector<HostGpu> (*)();

std::vector<std::filesystem::path> HostLibraryDirectories(
    const std::filesystem::path& ld_so_conf);

std::string IcdManifestLibrary(const std::filesystem::path& manifest);

struct HostIcdLoad {
  enum class Outcome { kLoads, kFails, kUnknown };
  Outcome outcome = Outcome::kUnknown;
  std::vector<std::string> preloads;  // Dependencies first.
  std::string error;
};

// Loads `library` in a short-lived child. A dependency the running linker
// cannot find is looked up by name in `directories` and loaded by full path
// first. kUnknown when the child crashed or timed out.
HostIcdLoad ResolveHostIcdLibrary(
    const std::string& library,
    const std::vector<std::filesystem::path>& directories);

// Makes the pinned (colon-separated) ICD manifests loadable in this process,
// preloading host dependencies the bundled linker cannot see. Only acts in
// a sharun bundle (AppImage); false when no pinned driver can load.
bool LoadPinnedHostIcds(const std::string& manifests);

using HostIcdLoader = bool (*)(const std::string& manifests);

// Device-selection evidence retained for a requested VR launch that later
// falls back to the desktop. Ambiguous GPU selections leave this false.
struct VulkanTextOverlayLaunchPolicy {
  bool confirmed_haswell = false;
};

// Force the Vulkan text overlay off for confirmed Haswell desktop Vulkan. The caller
// supplies the final backend and effective VR state before guest loading.
// Active VR and other backends keep their existing overlay setting.
bool ApplyVulkanTextOverlayLaunchPolicy(
    const VulkanTextOverlayLaunchPolicy& policy, GraphicsBackend backend,
    bool effective_vr, std::string* error = nullptr);

// Publishes the resolved graphics backend before the managed payload updater
// starts. OpenGL is a strict system EGL/GLES path; it never silently retries
// through ANGLE/Vulkan or accepts a window without a real graphics context.
// A pinned driver that `load_icds` cannot load is dropped. When direct Vulkan
// then has no pinned driver and `probe` finds no hardware device, `config`
// is switched to OpenGL. The optional overlay policy is reset on entry and
// populated only after success; it remains false for a non-Vulkan backend.
// Collection does not change the overlay setting. Apply the saved evidence
// with ApplyVulkanTextOverlayLaunchPolicy after final backend/VR resolution.
bool ApplyGraphicsLaunchPolicy(RuntimeConfig* config,
                               std::string* error = nullptr,
                               HostVulkanProbe probe = ProbeHostVulkanDevices,
                               HostGpuDetector detect_gpus = DetectHostGpus,
                               HostIcdLoader load_icds = LoadPinnedHostIcds,
                               VulkanTextOverlayLaunchPolicy* overlay_policy = nullptr);

}  // namespace runtime
}  // namespace mocktail

#endif  // MOCKTAIL_RUNTIME_GRAPHICS_LAUNCH_POLICY_H_
