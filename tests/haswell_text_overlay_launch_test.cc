#include "runtime/graphics_launch_policy.h"
#include "runtime/roblox_text_render_fallback.h"
#include "runtime/runtime_config_file.h"

#include <gtest/gtest.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>

namespace mocktail::runtime {
namespace {

std::vector<HostGpu> Haswell() { return {{0x8086, "i915", 0x0402}}; }
std::vector<HostGpu> HaswellUnknownDriver() { return {{0x8086, "", 0x0402}}; }
std::vector<HostGpu> Broadwell() { return {{0x8086, "i915", 0x1612}}; }
std::vector<HostGpu> UnknownIntel() { return {{0x8086, "i915", 0}}; }
std::vector<HostGpu> PassthroughHaswell() {
  return {{0x8086, "vfio-pci", 0x0402}};
}
std::vector<HostGpu> Amd() { return {{0x1002, "amdgpu", 0x0402}}; }
std::vector<HostGpu> NoGpus() { return {}; }
std::vector<HostGpu> HaswellAndAmd() {
  return {{0x8086, "i915", 0x0402}, {0x1002, "amdgpu", 0x67df}};
}
std::vector<HostGpu> HaswellAndBroadwell() {
  return {{0x8086, "i915", 0x0402}, {0x8086, "i915", 0x1612}};
}

HostVulkanDevices HardwareVulkan() { return HostVulkanDevices::kHardware; }
HostVulkanDevices NoVulkan() { return HostVulkanDevices::kNone; }
HostVulkanDevices SoftwareVulkan() { return HostVulkanDevices::kSoftwareOnly; }
bool AcceptIcd(const std::string&) { return true; }
bool RejectIcd(const std::string&) { return false; }

class LaunchEnvironment final : public Environment {
 public:
  LaunchEnvironment(const char* backend, bool vr) : backend_(backend), vr_(vr) {}
  std::optional<std::string> Get(std::string_view name) const override {
    if (name == "MOCKTAIL_GRAPHICS_BACKEND") return backend_;
    if (name == "MOCKTAIL_VR_ENABLED") return vr_ ? "1" : "0";
    return std::nullopt;
  }

 private:
  std::string backend_;
  bool vr_;
};

// Read just the settings whose process publication the reload must honor;
// unrelated inherited options cannot make these policy tests nondeterministic.
class PublishedGraphicsEnvironment final : public Environment {
 public:
  std::optional<std::string> Get(std::string_view name) const override {
    if (name == "MOCKTAIL_GRAPHICS_BACKEND" || name == "MOCKTAIL_VR_ENABLED")
      return ProcessEnvironment().Get(name);
    return std::nullopt;
  }
};

class HaswellTextOverlayLaunchTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::string pattern =
        (std::filesystem::temp_directory_path() / "ayaz-overlay-policy-XXXXXX")
            .string();
    const char* made = mkdtemp(pattern.data());
    ASSERT_NE(made, nullptr);
    root_ = made;
    // Readable manifests make vendor selection independent of installed
    // drivers. AcceptIcd/RejectIcd and fake probes never load a Vulkan driver.
    const char* const manifests[][2] = {
        {"vulkan/icd.d/intel_icd.json", "libvulkan_intel.so"},
        {"vulkan/icd.d/intel_hasvk_icd.json", "libvulkan_intel_hasvk.so"},
        {"vulkan/icd.d/radeon_icd.json", "libvulkan_radeon.so"},
        {"pins/cpu.json", "/nonexistent/libvulkan_lvp.so"},
        {"pins/unknown.json", "/nonexistent/custom-vulkan.so"},
        {"pins/intel_hasvk_icd.json", "libvulkan_lvp.so"},
        {"pins/renamed.json", "../lib/libvulkan_intel_hasvk.so"},
        {"pins/absolute.json", "/nonexistent/libvulkan_intel_hasvk.so"},
    };
    for (const auto& manifest : manifests) {
      const auto path = root_ / manifest[0];
      std::filesystem::create_directories(path.parent_path());
      std::ofstream file(path);
      file << "{\"file_format_version\":\"1.0.1\",\"ICD\":{"
              "\"api_version\":\"1.2.0\",\"library_path\":\""
           << manifest[1] << "\"}}";
      file.close();
      ASSERT_TRUE(file.good());
    }
    std::ofstream malformed(root_ / "pins/malformed.json");
    malformed << "{";
    malformed.close();
    ASSERT_TRUE(malformed.good());
  }

  void TearDown() override {
    if (!root_.empty()) {
      std::error_code error;
      std::filesystem::remove_all(root_, error);
      EXPECT_FALSE(error);
    }
  }

  template <typename Callback>
  void InChild(Callback callback) {
    std::fflush(nullptr);
    const pid_t child = fork();
    ASSERT_GE(child, 0);
    if (child == 0) {
      // Only the child changes process settings. Preserve the real HOME and
      // keep all fixture files under the private temporary directory.
      for (const char* name : {"VK_DRIVER_FILES", "VK_ICD_FILENAMES",
                               "VK_LOADER_DRIVERS_DISABLE",
                               "MOCKTAIL_VULKAN_TEXT_OVERLAY",
                               "MOCKTAIL_VULKAN_REUSE_WINDOW_SURFACE",
                               "MOCKTAIL_VULKAN_HASWELL_FIFO",
                               "HASVK_USERSPACE_RELOCS",
                               "MESA_VK_WSI_PRESENT_MODE", "NODEVICE_SELECT"}) {
        if (unsetenv(name) != 0) std::_Exit(10);
      }
      if (setenv("VK_DRIVER_FILES",
                 (root_ / "vulkan/icd.d/intel_hasvk_icd.json").c_str(), 1) ||
          setenv("XDG_DATA_HOME", root_.c_str(), 1) ||
          setenv("XDG_DATA_DIRS", root_.c_str(), 1) ||
          setenv("DRI_PRIME", "1", 1) ||
          setenv("__NV_PRIME_RENDER_OFFLOAD", "1", 1) ||
          setenv("INTEL_DEBUG", "", 1)) {
        std::_Exit(11);
      }
      callback();
      std::fflush(nullptr);
      std::_Exit(::testing::Test::HasFailure() ? 1 : 0);
    }
    int status = 0;
    pid_t waited;
    do {
      waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    ASSERT_EQ(waited, child);
    ASSERT_TRUE(WIFEXITED(status));
    EXPECT_EQ(WEXITSTATUS(status), 0);
  }

  static RuntimeConfig Config(const char* backend = "direct-vulkan",
                              bool vr = false) {
    return RuntimeConfig::FromEnvironment(LaunchEnvironment(backend, vr));
  }

  static void ExpectOverlay(const char* expected) {
    const char* actual = std::getenv("MOCKTAIL_VULKAN_TEXT_OVERLAY");
    if (expected == nullptr) {
      EXPECT_EQ(actual, nullptr);
    } else {
      ASSERT_NE(actual, nullptr);
      EXPECT_STREQ(actual, expected);
    }
  }

  void ExpectPolicy(HostGpuDetector detect, const char* backend, bool vr,
                    const char* existing, const char* expected,
                    bool confirmed_haswell, bool pinned = true,
                    const char* prime = "1") {
    InChild([&] {
      ASSERT_EQ(setenv("DRI_PRIME", prime, 1), 0);
      if (!pinned) {
        ASSERT_EQ(unsetenv("VK_DRIVER_FILES"), 0);
      }
      if (existing) {
        ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", existing, 1), 0);
      }
      auto config = Config(backend, vr);
      VulkanTextOverlayLaunchPolicy policy{true};
      std::string error;
      ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
          &config, &error, HardwareVulkan, detect, AcceptIcd, &policy)) << error;
      EXPECT_EQ(policy.confirmed_haswell, confirmed_haswell);
      // Evidence collection must not affect a later VR configuration reload.
      ExpectOverlay(existing);
      ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
          policy, config.graphics_backend(), config.vr_enabled(), &error))
          << error;
      ExpectOverlay(expected);
    });
  }

  std::string Pin(const char* relative) const {
    return (root_ / relative).string();
  }

  void ExpectPins(std::optional<std::string> modern,
                  std::optional<std::string> legacy, bool confirmed_haswell,
                  HostGpuDetector detect = Haswell) {
    InChild([&] {
      ASSERT_EQ(modern ? setenv("VK_DRIVER_FILES", modern->c_str(), 1)
                       : unsetenv("VK_DRIVER_FILES"), 0);
      ASSERT_EQ(legacy ? setenv("VK_ICD_FILENAMES", legacy->c_str(), 1)
                       : unsetenv("VK_ICD_FILENAMES"), 0);
      ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
      auto config = Config();
      VulkanTextOverlayLaunchPolicy policy{true};
      std::string error;
      ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
          &config, &error, HardwareVulkan, detect, AcceptIcd, &policy)) << error;
      EXPECT_EQ(policy.confirmed_haswell, confirmed_haswell);
      ExpectOverlay("1");
      ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
          policy, config.graphics_backend(), false, &error)) << error;
      ExpectOverlay(confirmed_haswell ? "0" : "1");
    });
  }

  std::filesystem::path root_;
};

TEST_F(HaswellTextOverlayLaunchTest, DesktopHaswellForcesOffIncludingExplicitOn) {
  for (const char* existing :
       std::initializer_list<const char*>{nullptr, "", "0", "1", "on"}) {
    SCOPED_TRACE(existing ? existing : "unset");
    ExpectPolicy(Haswell, "direct-vulkan", false, existing, "0", true);
  }
  ExpectPolicy(Haswell, "direct-vulkan", false, "1", "0", true, false);
}

TEST_F(HaswellTextOverlayLaunchTest, CoversEveryDirectVulkanAlias) {
  for (const char* backend : {"direct-vulkan", "vulkan", "native-vulkan"}) {
    SCOPED_TRACE(backend);
    ExpectPolicy(Haswell, backend, false, "1", "0", true);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, ActiveVrKeepsItsExistingSetting) {
  for (const char* existing :
       std::initializer_list<const char*>{nullptr, "", "0", "1"}) {
    SCOPED_TRACE(existing ? existing : "unset");
    ExpectPolicy(Haswell, "direct-vulkan", true, existing, existing, true);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, VrDesktopFallbackUsesEffectiveVrState) {
  InChild([&] {
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config("direct-vulkan", true);
    VulkanTextOverlayLaunchPolicy policy;
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_TRUE(policy.confirmed_haswell);
    ExpectOverlay("1");
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), true));
    ExpectOverlay("1");
    // The loaded guest can reject requested VR while config still says on.
    ASSERT_TRUE(config.vr_enabled());
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("0");
    EXPECT_TRUE(RobloxTextRenderFallbackRequested(
        config.graphics_backend_name().c_str(),
        std::getenv("MOCKTAIL_VULKAN_TEXT_OVERLAY")));
  });
}

TEST_F(HaswellTextOverlayLaunchTest, NonVulkanBackendsKeepTheirSetting) {
  for (const char* backend : {"opengl", "gles", "system", "angle-vulkan",
                              "angle-swiftshader"}) {
    SCOPED_TRACE(backend);
    ExpectPolicy(Haswell, backend, false, "1", "1", false);
  }
  InChild([&] {
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config("opengl");
    VulkanTextOverlayLaunchPolicy policy{true};
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_FALSE(policy.confirmed_haswell);
    // The published backend wins over a changed YAML file on reload; an
    // OpenGL launch cannot become Vulkan without fresh selection evidence.
    auto reloaded = LoadRuntimeConfigText(PublishedGraphicsEnvironment(),
        "version: 1\ngraphics:\n  backend: direct-vulkan\n");
    ASSERT_TRUE(reloaded) << reloaded.error;
    EXPECT_EQ(reloaded.config.graphics_backend(), GraphicsBackend::kSystem);
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, reloaded.config.graphics_backend(), false));
    ExpectOverlay("1");
  });
}

TEST_F(HaswellTextOverlayLaunchTest, OtherOrUnidentifiedGpusKeepTheirSetting) {
  for (auto detect : {Broadwell, UnknownIntel, PassthroughHaswell, Amd, NoGpus}) {
    ExpectPolicy(detect, "direct-vulkan", false, nullptr, nullptr, false);
    ExpectPolicy(detect, "direct-vulkan", false, "1", "1", false);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, KnownHaswellWorksWithoutKernelDriverLink) {
  ExpectPolicy(HaswellUnknownDriver, "direct-vulkan", false, "1", "0", true);
}

TEST_F(HaswellTextOverlayLaunchTest, AmbiguousUserPinnedMultiGpuKeepsItsSetting) {
  for (auto detect : {HaswellAndAmd, HaswellAndBroadwell}) {
    ExpectPins(Pin("pins/unknown.json"), std::nullopt, false, detect);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, SelectedNonIntelIcdKeepsItsSetting) {
  ExpectPolicy(HaswellAndAmd, "direct-vulkan", false, "1", "1", false,
               false, "1");
}

TEST_F(HaswellTextOverlayLaunchTest, SelectedHaswellIntelIcdDisablesOnHybrid) {
  ExpectPolicy(HaswellAndAmd, "direct-vulkan", false, "1", "0", true,
               false, "0");
}

TEST_F(HaswellTextOverlayLaunchTest, AmbiguousIntelGenerationKeepsItsSetting) {
  ExpectPolicy(HaswellAndBroadwell, "direct-vulkan", false, "1", "1", false,
               false, "0");
}

TEST_F(HaswellTextOverlayLaunchTest, SoftwareOrMissingVulkanClearsEvidence) {
  for (auto probe : {SoftwareVulkan, NoVulkan}) {
    InChild([&] {
      ASSERT_EQ(unsetenv("VK_DRIVER_FILES"), 0);
      ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
      auto config = Config();
      VulkanTextOverlayLaunchPolicy policy{true};
      ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
          &config, nullptr, probe, Haswell, RejectIcd, &policy));
      EXPECT_EQ(config.graphics_backend(), GraphicsBackend::kSystem);
      EXPECT_FALSE(policy.confirmed_haswell);
      ExpectOverlay("1");
      ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
          policy, config.graphics_backend(), false));
      ExpectOverlay("1");
    });
  }
}

TEST_F(HaswellTextOverlayLaunchTest, FailedPolicyClearsEvidence) {
  InChild([&] {
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config("invalid-backend");
    VulkanTextOverlayLaunchPolicy policy{true};
    std::string error;
    EXPECT_FALSE(ApplyGraphicsLaunchPolicy(
        &config, &error, HardwareVulkan, Haswell, AcceptIcd, &policy));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(policy.confirmed_haswell);
    ExpectOverlay("1");
  });
}

TEST_F(HaswellTextOverlayLaunchTest, ReusedOutputCannotCarryOldGpuEvidence) {
  InChild([&] {
    auto config = Config();
    VulkanTextOverlayLaunchPolicy policy;
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_TRUE(policy.confirmed_haswell);
    ExpectOverlay(nullptr);
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("0");
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Broadwell, AcceptIcd, &policy));
    EXPECT_FALSE(policy.confirmed_haswell);
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("1");
  });
}

TEST_F(HaswellTextOverlayLaunchTest, LateApplicationUsesFinalBackendAndReloadedVr) {
  InChild([&] {
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config("direct-vulkan", true);
    VulkanTextOverlayLaunchPolicy policy;
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_TRUE(policy.confirmed_haswell);
    config.UseGraphicsBackend("opengl");
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("1");
  });
  InChild([&] {
    ASSERT_EQ(unsetenv("MOCKTAIL_VR_ENABLED"), 0);
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config("direct-vulkan", false);
    VulkanTextOverlayLaunchPolicy policy;
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_TRUE(policy.confirmed_haswell);
    ExpectOverlay("1");
    auto reloaded = LoadRuntimeConfigText(PublishedGraphicsEnvironment(),
        "version: 1\nvr:\n  mode: on\n");
    ASSERT_TRUE(reloaded) << reloaded.error;
    ASSERT_TRUE(reloaded.config.vr_enabled());
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, reloaded.config.graphics_backend(),
        reloaded.config.vr_enabled()));
    ExpectOverlay("1");
  });
}

TEST_F(HaswellTextOverlayLaunchTest, ExportRetainsSettingForGuestTextFallback) {
  InChild([&] {
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config();
    VulkanTextOverlayLaunchPolicy policy;
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, AcceptIcd, &policy));
    ASSERT_TRUE(ExportRuntimeConfigEnvironment(config));
    ExpectOverlay("1");
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("0");
    EXPECT_TRUE(RobloxTextRenderFallbackRequested(
        std::getenv("MOCKTAIL_GRAPHICS_BACKEND"),
        std::getenv("MOCKTAIL_VULKAN_TEXT_OVERLAY")));
  });
}

TEST_F(HaswellTextOverlayLaunchTest, UnknownOrCpuPinDoesNotIdentifyPhysicalHaswell) {
  for (const char* path : {"pins/cpu.json", "pins/unknown.json",
                           "pins/intel_hasvk_icd.json", "pins/malformed.json",
                           "pins/nonexistent.json", "pins"}) {
    SCOPED_TRACE(path);
    ExpectPins(Pin(path), std::nullopt, false);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, KnownIntelListNeedsHasvkAndExcludesOtherDrivers) {
  const auto hasvk = Pin("vulkan/icd.d/intel_hasvk_icd.json");
  const auto anv = Pin("vulkan/icd.d/intel_icd.json");
  ExpectPins(hasvk + ":" + anv, std::nullopt, true);
  ExpectPins(anv + ":" + hasvk, std::nullopt, true);
  ExpectPins(hasvk, std::nullopt, true, HaswellAndAmd);
  ExpectPins(anv, std::nullopt, false);
  for (const auto& pin : {
           hasvk + ":" + Pin("pins/cpu.json"),
           hasvk + ":" + Pin("vulkan/icd.d/radeon_icd.json"),
           hasvk + ":" + Pin("pins/unknown.json"),
           hasvk + ":" + Pin("pins/nonexistent.json"),
           hasvk + ":", ":" + hasvk, hasvk + "::" + anv}) {
    SCOPED_TRACE(pin);
    ExpectPins(pin, std::nullopt, false);
  }
}

TEST_F(HaswellTextOverlayLaunchTest, PinIdentityComesFromLibraryNotManifestName) {
  ExpectPins(Pin("pins/renamed.json"), std::nullopt, true);
  ExpectPins(Pin("pins/absolute.json"), std::nullopt, true);
  ExpectPins(Pin("pins/intel_hasvk_icd.json"), std::nullopt, false);
}

TEST_F(HaswellTextOverlayLaunchTest, ModernPinTakesPrecedenceOverLegacyPin) {
  const auto hasvk = Pin("vulkan/icd.d/intel_hasvk_icd.json");
  const auto cpu = Pin("pins/cpu.json");
  ExpectPins(cpu, hasvk, false);
  ExpectPins(hasvk, cpu, true);
  ExpectPins(std::string(), hasvk, false);
  ExpectPins(Pin("pins/nonexistent.json"), hasvk, false);
  ExpectPins(std::nullopt, hasvk, true);
  ExpectPins(std::nullopt, cpu, false);
}

TEST_F(HaswellTextOverlayLaunchTest, EmptyPinStaysUnknownBeforeAutoSelection) {
  ExpectPins(std::string(), std::nullopt, false);
  ExpectPins(std::nullopt, std::string(), false);
  ExpectPins(std::string(), std::string(), false);
  ExpectPins(std::nullopt, std::nullopt, true);
}

TEST_F(HaswellTextOverlayLaunchTest, UnclassifiedHardwareCannotBorrowPhysicalIdentity) {
  InChild([&] {
    ASSERT_EQ(unsetenv("VK_DRIVER_FILES"), 0);
    ASSERT_EQ(setenv("MOCKTAIL_VULKAN_TEXT_OVERLAY", "1", 1), 0);
    auto config = Config();
    VulkanTextOverlayLaunchPolicy policy{true};
    ASSERT_TRUE(ApplyGraphicsLaunchPolicy(
        &config, nullptr, HardwareVulkan, Haswell, RejectIcd, &policy));
    EXPECT_EQ(config.graphics_backend(), GraphicsBackend::kVulkan);
    EXPECT_FALSE(policy.confirmed_haswell);
    ASSERT_TRUE(ApplyVulkanTextOverlayLaunchPolicy(
        policy, config.graphics_backend(), false));
    ExpectOverlay("1");
  });
}

}  // namespace
}  // namespace mocktail::runtime
