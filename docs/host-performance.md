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

On desktop Haswell the automatic enlargement budget is the smaller of one sixteenth of the reported local heap and 64 MiB (32 MiB if the heap size is unknown). New textures take 4x only within the first half of the budget, 2x up to the full budget, then 1x. When live free-memory information is available, 4x must also leave twice the existing free-memory reserve; 2x must leave the ordinary reserve. Destroying textures makes budget available to later images; live images are not resized. An explicit 1x or 2x maximum remains effective. Explicit replacement texture sizing retains its existing override semantics. These are conservative starting limits, not measurements of a safe GPU threshold. Haswell retains no fully empty staging block once both recorded references and GPU reads have retired. Actual backing-memory frees invalidate the cached headroom for the next enlargement decision. Image destruction alone does not imply the backing allocation has been freed. Inline frees can increase CPU-side allocation latency; live resources are not forcibly evicted. Haswell also prepares CPU uploads in ordered decoded-scratch windows of at most 16 MiB, except for a single larger upload. Compressed source bytes are gathered before emission. When replacement texture overrides are active, the original whole-batch preparation is retained. Decoded scratch above the window and compressed scratch above 4 MiB are freed after preparation. This bounds retained CPU scratch, not live staging, guest allocations, or total process RSS.

**ETC2 decode subgroup** uses the driver's default subgroup size unless you explicitly select the experimental **Wave32** option. The request applies only to Ayaz's own GPU ETC2 decoder on compatible desktop Vulkan devices, including VR-enabled builds running without an active XR backend. Unsupported or XR-owned devices retain the driver default.

The old `nightcap-perf` launcher and its commands are gone. [native-launcher-migration.md](native-launcher-migration.md) lists what was ported and what was not.

## Desktop Haswell: comparing HASVK drivers

Use the same Ayaz binary, game build, scene, display session and frame cap for both runs. Select CPU ETC2 decode, synchronous preparation and 1x textures; leave GPU ETC2 decode, GPU BC transcode, Vulkan text overlay and device/swapchain reuse off. Request Mailbox and record the **applied** mode: a guest request alone does not establish what the surface used. Keep GPU completion fences and the Vulkan watchdog enabled. This is a test profile, not a new settings preset.

CPU ETC2 upload preparation is synchronous on all Vulkan devices. The former
`MOCKTAIL_ETC2_ASYNC_DECODE` override no longer selects a decode path, and the
emulation does not create a CPU decode timeline. Parallel CPU workers, GPU
decode policy, guest timeline features and GPU completion fences remain.
On desktop Haswell, GPU ETC2 decode defaults to off; exact
`MOCKTAIL_ETC2_GPU_DECODE=1` remains a diagnostic opt-in. The settings menu
omits FIFO; Default and saved FIFO prefer Mailbox. Immediate is used only if
supported, otherwise use the other supported non-FIFO mode. Do not override
the actual WSI support list or silently retry FIFO. Other GPU configurations
and effective VR retain their existing presentation policies.

On desktop Haswell the adapter also requests core `robustBufferAccess` when
the guest has not enabled it, the host advertises it, and the feature chain
can be safely copied without update-after-bind requests. Set
`MOCKTAIL_HASWELL_ROBUST_BUFFERS=0` to disable the additional request.
This can change shader performance and limits some out-of-range buffer
access behavior. Core robustness alone is not index-buffer robustness2, a synchronization fix,
or evidence that any particular draw accessed a buffer out of bounds.

On desktop Haswell, completed CPU upload recordings declared with
`VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT` can release their staging ranges
as soon as the tracked submission fence proves completion. Reusable recordings,
including reusable secondaries, retain their staging until reset or free.
A recycled command-buffer handle does not inherit the old recording's
completion or usage flags. GPU decoder command ownership is unchanged. See
the [Vulkan command buffer lifecycle](https://docs.vulkan.org/spec/latest/chapters/cmdbuffers.html).
This reduces the lifetime of completed upload ranges, not the size of a
single pending submission or the CPU decode window.

Staging peak logs distinguish the allocation capacity from the reserved
range bytes. `recorded/no-fence` includes recordings that have no tracked
GPU fence; `pending` and `completed` reflect observed read completion.
`unclassified` covers ranges being attached to or detached from command
records. These are allocator snapshots, not driver residency or RSS.
Retirement logs appear after a one-time completion releases at least
16 MiB of aligned ranges. No hard cap drops pending or reusable uploads.

The plain semaphore bridge uses an immutable primary command buffer with
simultaneous-use enabled by default on every eligible single, unprotected
graphics queue, independent of GPU vendor. The command buffer is recorded
once, on the first eligible bridge, including plain frames on a device
imported for text overlay. No environment flag is needed. Multi-queue and
device-group restrictions remain; presentations without a bridge do not
allocate a batch. Active libplacebo overlay drawing and VR's own submission
sequence retain their existing handoffs. The original waits and signals,
swapchain ownership and completion rules are unchanged. The command pool
lives for the device lifetime and is released after idle or device loss.
If setup fails, the original empty bridge remains in use. The watchdog
reports a nested `vkQueueSubmit(plain-present)` separately from the
enclosing adapter present. This is not a proven GPU-hang fix.

Desktop Haswell defaults to the stronger bounds policy
(`MOCKTAIL_HASWELL_ROBUST_BUFFERS=2`). This also requests
`robustBufferAccess2` if a compatible feature chain, core robustness, the
host extension (KHR or EXT robustness2), and the physical-device feature
are available. Existing guest robustness2 requests are not rewritten.
Unsupported requests retain the existing policy; extension/feature rejection
by device creation retries without the extra request. VR is unchanged.
Set `MOCKTAIL_HASWELL_ROBUST_BUFFERS=1` for the earlier core-only policy.
Compare using the same scene and driver; a successful run is not proof that vertex/index lifetime is fixed.
The stronger bounds rules may cost performance. See the
[Vulkan robustness guide](https://docs.vulkan.org/guide/latest/robustness.html).

The Vulkan progress watchdog runs independently of the SDL event pump. Its bounded restart path is recovery, not a first-hang fix. The [ORV-6 investigation](https://linear.app/orvii/issue/ORV-6) records previous physical tests and distinguishes the successful CPU/Mailbox trials from later hangs. A rebuilt and passing synthetic adapter suite does not establish gameplay stability.

Alternate the two driver versions. Repeat scene loading, the same movement sequence and the same window transitions. Record texture corruption, the first GPU hang, and the outcome of recovery separately. A clean exit on one run does not establish a driver regression; a successful restart after device loss does not mean the first hang was prevented.

## Evidence

1. For steady-state A/B runs keep the game build, scene, camera, graphics quality, FPS limit and background load constant. Warm up first. Alternate baseline and candidate for at least three pairs. Compare median results for average FPS, slowest 1% FPS and P99 frame time. Separately measure a traversal that loads new content. Do not mix image-quality changes with equal-quality comparisons.
2. Record with `mocktail --play --profile FILE` on both sides and compare with `scripts/summarize_profile_trace.py BEFORE AFTER`. Set `MOCKTAIL_FRAMES_ONLY=1` on both sides to record frame data without the adapter's detailed slices. Intervals measure Vulkan presentation calls, not physical display refreshes. See [BENCHMARKING.md](BENCHMARKING.md).
3. Compare the CPU texture decoder and JNI layer of two revisions with `scripts/ayaz_core_benchmark.sh BASE_COMMIT OUTPUT_DIR`. It checks that decoded bytes match and does not predict gameplay FPS.

## Present-thread analysis

`AYAZ_HOST_PROFILE=1 mocktail --play --profile FILE` adds `ayaz.host.v1` slices to the trace. They hold exclusive thread CPU time and elapsed time per area; elapsed includes CPU. `summarize_profile_trace.py` lists the slices but not their per-area values; read those in ui.perfetto.dev. The difference is not proof of a GPU stall or lock contention. Lock areas measure acquisition (including clock overhead), not time spent holding the lock. Per-thread windows close at the first present after 200 ms; the initial boundary and incomplete tail are not samples. A missing host breakdown does not mean zero cost.

- Host submit, present, acquire and fence areas cover the host API calls, not GPU execution. Preparation includes encoder work and ETC2 submit rewrites. Overlay includes composition and its internal bridge/recovery calls; overlay lock timing covers selected queue and compositor acquisitions.
- Texture decode covers CPU decode and emit within the synchronous submit preparation, including work joined from CPU workers. JNI state covers sections protected by the global JNI state mutex, not every JNI call. Nested operations are charged to the innermost measured area.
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
may never return `VK_ERROR_DEVICE_LOST`. The watchdog reports evidence only:
it does not cancel waits, change timeouts, synthesize results, or free resources.
