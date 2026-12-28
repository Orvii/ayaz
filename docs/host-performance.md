# Host performance controls

The controls are in the native settings window, under Settings > Performance. They are saved to `config.yaml` and apply on the next game launch. They do not modify the game package. Ayaz is an unofficial Linux compatibility layer; none of the profiles is a guarantee of account safety or higher FPS.

## Choose one change at a time

A setting you saved yourself overrides the profile, and an environment variable overrides both.

- **Existing settings** (`performance.profile: base`, the default) changes nothing. CPU waiting is selected from the CPU and its power governor, and small textures keep the default 4x enlargement.
- **Streaming / low CPU** (`share`) requests Direct Vulkan, GameMode auto, BC texture compression and its encoding budget, automatic VSync, and sleeping between engine polls. It disables small-texture enlargement.
- **Competitive / VSync off** (`play`) requests the same graphics settings with VSync off. CPU waiting stays automatic.
- **Maximum FPS** (`max`) is `share` with VSync off. It also disables Ayaz's FPS overlay, the asset overlay, texture replacements and multithreaded rendering, and leaves physics workers on auto. It is not an FPS unlocker; game, driver and compositor limits may still apply.
- **Host FPS limit** (`performance.host_fps`) limits Vulkan presentation independently of Roblox's own frame rate setting. It is not applied on OpenGL; for comparisons, match the actual game FPS cap and VSync instead.
- **Texture workers** (`performance.texture_workers`) controls CPU ETC2 work only, not game scripts or GPU decoding. `auto` counts physical cores in the calling thread's allowed CPU set on first use. It budgets one fewer worker on three or more cores, falling back to half the logical CPUs for missing topology and serial processing for unknown affinity. Manual `1` through `8` includes the caller and is bounded by allowed logical CPUs. The small-job threshold can reduce this further. This is not core pinning. Compare `auto` and `2` during a repeatable loading sequence, not just a stationary view.
- **CPU waiting method** (`performance.engine_pump_rest`) is described in [PERFORMANCE.md](PERFORMANCE.md#the-main-thread-pump). Set it to `auto` in `config.yaml` to keep automatic selection under a profile that sleeps.

The independent **Texture quality preset** uses the selected profile's defaults in auto mode, restores the decoder's default 4x enlargement in quality mode, and disables enlargement in memory mode. The existing GPU memory budget still applies. `MOCKTAIL_SMALL_TEXTURE_UPSCALE` overrides the enlargement factor for one run.

**ETC2 decode subgroup** uses the driver's default subgroup size unless you explicitly select the experimental **Wave32** option. The request applies only to Ayaz's own GPU ETC2 decoder on compatible desktop Vulkan devices, including VR-enabled builds running without an active XR backend. Unsupported or XR-owned devices retain the driver default.

For Intel Haswell GPUs, Ayaz defaults to CPU ETC2/EAC decoding as a
compatibility mitigation for [#28](https://github.com/Orvii/ayaz/issues/28).
This also suppresses optional Wave32 setup. Native ETC2 support and the
existing BC encoder exclusion are unchanged. Other GPU families retain the
previous decode policy. Haswell also creates fresh host VkDevice and
swapchain objects on guest recreation, rather than retaining the old
objects. This removes reuse as a variable in the investigation of #28;
it may increase recreation latency and is not a proven hang fix.
On a single desktop Intel Haswell GPU using i915 and direct Vulkan, automatic
presentation selects FIFO even when VSync is off (including the `play` and
`max` profiles). This compatibility exception takes precedence over the normal
auto resolver. An explicit present mode (`fifo`, `mailbox` or `immediate`)
or an existing nonempty `MESA_VK_WSI_PRESENT_MODE` disables the exception;
with auto, an explicit Mesa value is preserved and the adapter uses its normal
resolver. An explicit Ayaz present mode instead clears the Mesa override and
selects the requested mode (subject to host support). This does not guarantee physical refresh timing
or hardware stability.

For direct Vulkan, Ayaz leaves `INTEL_DEBUG` and `HASVK_USERSPACE_RELOCS`
unchanged. Mesa uses its default fast-clear and relocation settings unless
the caller explicitly configures them.
CPU ETC2 upload preparation defaults to the asynchronous path, including on
Haswell, when device timeline-semaphore support is enabled.
`MOCKTAIL_ETC2_ASYNC_DECODE=0` selects synchronous preparation on any GPU;
`1` retains the asynchronous policy. This leaves the guest timeline
feature, GPU decode policy and texture quality unchanged.

The same-surface Vulkan text compositor is forced off on confirmed Haswell
desktop direct-Vulkan launches, including when
`MOCKTAIL_VULKAN_TEXT_OVERLAY=1` is explicitly set. Active VR and other
hardware keep their existing setting. Where supported, the compositor
otherwise defaults on; `MOCKTAIL_VULKAN_TEXT_OVERLAY=0` disables it. This
leaves CPU ETC2 preparation and texture quality unchanged and is not a
proven hang fix.
`MOCKTAIL_ETC2_GPU_DECODE=0` still forces CPU decode;
exact `1` opts into GPU decoding on Haswell for diagnosis only and may cause
device loss. The mitigation still needs validation on affected hardware; it
is not a measured performance improvement or a proven driver fix.

The old `nightcap-perf` launcher and its commands are gone. [native-launcher-migration.md](native-launcher-migration.md) lists what was ported and what was not.

## Evidence

1. For steady-state A/B runs keep the game build, scene, camera, graphics quality, FPS limit and background load constant. Warm up first. Alternate baseline and candidate for at least three pairs. Compare median results for average FPS, slowest 1% FPS and P99 frame time. Separately measure a traversal that loads new content. Do not mix image-quality changes with equal-quality comparisons.
2. Record with `mocktail --play --profile FILE` on both sides and compare with `scripts/summarize_profile_trace.py BEFORE AFTER`. Set `MOCKTAIL_FRAMES_ONLY=1` on both sides to record frame data without the adapter's detailed slices. Intervals measure Vulkan presentation calls, not physical display refreshes. See [BENCHMARKING.md](BENCHMARKING.md).
3. Compare the CPU texture decoder and JNI layer of two revisions with `scripts/ayaz_core_benchmark.sh BASE_COMMIT OUTPUT_DIR`. It checks that decoded bytes match and does not predict gameplay FPS.

## Present-thread analysis

`AYAZ_HOST_PROFILE=1 mocktail --play --profile FILE` adds `ayaz.host.v1` slices to the trace. They hold exclusive thread CPU time and elapsed time per area; elapsed includes CPU. `summarize_profile_trace.py` lists the slices but not their per-area values; read those in ui.perfetto.dev. The difference is not proof of a GPU stall or lock contention. Lock areas measure acquisition (including clock overhead), not time spent holding the lock. Per-thread windows close at the first present after 200 ms; the initial boundary and incomplete tail are not samples. A missing host breakdown does not mean zero cost.

- Host submit, present, acquire and fence areas cover the host API calls, not GPU execution. Preparation includes encoder work and ETC2 submit rewrites. Overlay includes composition and its internal bridge/recovery calls; overlay lock timing covers selected queue and compositor acquisitions.
- Texture decode covers synchronous decode and emit on the presenting thread, not asynchronous workers. JNI state covers sections protected by the global JNI state mutex, not every JNI call. Nested operations are charged to the innermost measured area.
- Unattributed time includes client work, uninstrumented host and driver calls, and measurement overhead. Do not assign it to the engine alone. Leave `AYAZ_HOST_PROFILE` unset for FPS comparisons.

## Direct Vulkan hang diagnostics

After the first present, look for `[vulkan] progress watchdog` in the session
log. No profiling variable is needed. `source=event_thread` requires a
visible window and a responsive SDL event loop. `source=stall_thread` comes
from the separate, rate-limited thread-dump watchdog and does not need the SDL
event loop to make progress.
The stall thread can identify a call that entered after the last present even
if the individual call has not reached the frame-gap threshold. For a named
primary call, `stalled_for` is its sampled age, not proof that it caused the
frame gap.

- `inside_host_present` identifies the observed host `vkQueuePresentKHR`.
- `inside_vulkan_call` identifies a tracked adapter call on the last present
  thread. It does not distinguish driver execution from earlier work in that
  wrapper. `before_host_present` means no qualifying primary call was observed.
- `last_call` describes a completed call, not necessarily the one that stalled.
  `secondary_call` is the oldest qualifying active call sampled across tracked
  threads; it may be the same as the primary call. Untracked calls and calls
  beyond the bounded tracking table can be absent.

For [#28](https://github.com/Orvii/ayaz/issues/28), share the exact embedded
build revision, hardware/driver and settings, sanitized watchdog and thread
dump lines, and any corresponding i915 reset or returned Vulkan error. A DRM
wait stack alone does not identify the Vulkan API, and an outstanding call
may never return `VK_ERROR_DEVICE_LOST`. The diagnostic watchdog does not cancel
waits, change Vulkan timeouts, synthesize results, or free resources.
On an ordinary single-Haswell desktop launch, a separate recovery gate can
restart the Ayaz process once if the same render-thread host or adapter present
remains blocked for 10 seconds of observations while the last observed window state
is visible and focused. A pre-armed Linux helper waits for the old process to
exit and for the instance and data locks to become available before starting a
fresh client. The game session is lost, and join links are not replayed. If the
old process cannot exit or the locks remain held, no second client is started.
Set `MOCKTAIL_VULKAN_HANG_RESTART=0` to disable this fallback without disabling
the watchdog. Recovery is not prevention of a GPU hang.
