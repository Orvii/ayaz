# Host performance controls

Build the launcher and Ayaz Player from the same tree. Old Player builds ignore the texture worker cap and transient geometry. The legacy Nightcap compatibility profile does not accept the new host controls. These settings do not require modifying the game package. Ayaz is an unofficial Linux compatibility layer; none of the profiles is a guarantee of account safety or higher FPS.

## Choose one change at a time

- **Maximum FPS** (`max`) requests Direct Vulkan, GameMode auto, unthrottled presentation, sleeping between engine polls, BC texture compression and its encoding budget. It disables small-texture enlargement, Ayaz's FPS HUD, asset overlay and texture replacements. It leaves game worker scheduling on auto and suppresses the panel's optional FastFlags. It is not an FPS unlocker; game, driver and compositor limits may still apply. Other runtime defaults and user configuration are not removed. PC profiles no longer force dynamic resolution off.
- **Automatic** keeps the existing lightweight `share` selection for four or fewer available logical CPUs or an active OpenH264 helper. It also selects `share` if a single DRM card reports up to 4096 MiB of VRAM. Otherwise it uses `base`. It does not force Gamescope.
- **Graphics and CPU → Texture workers** controls CPU ETC2 work only, not game scripts or GPU decoding. `auto` counts physical cores in the calling thread's allowed CPU set on first use. It budgets one fewer worker on three or more cores, falling back to half the logical CPUs for missing topology and serial processing for unknown affinity. Manual `1` through `8` includes the caller and is bounded by allowed logical CPUs. The small-job threshold can reduce this further. This is not core pinning. Compare `auto` and `2` during a repeatable loading sequence, not just a stationary view.
- **Gamescope** is optional. Native does not use it. The other presets
  request a fullscreen nested 960×540, 1280×720 or 1600×900 window scaled
  to 1920×1080, including the UI. Linear uses simple filtering; FSR 1 and
  720p NIS offer alternative reconstruction. 540p renders one quarter of
  the 1080p pixels, but this is not a fourfold FPS guarantee. A recent
  Gamescope with Wayland exposure and forced nested fullscreen is required.
  The nested window does not load or save normal desktop geometry. Lower
  resolution can cost sharpness and adds a compositor. If launching fails
  or input behaves differently, select Native.
- **Texture quality** is independent of resolution. Profile default
  preserves the existing profile behavior. Prioritize texture quality
  requests decoded textures with the existing low-VRAM BC safety fallback,
  disables the fast encoding budget, and disables extra texture
  enlargement. Prioritize FPS/memory prefers BC compression, retains the
  encoding budget, and disables extra enlargement; BC encoding is lossy.
  Neither selection changes game flags. These choices apply at next launch.

Preview without launching anything:
`nightcap-perf 'max-record@4:540-linear:quality' --dry-run`.
The suffix is optional:
`@<auto|1..8>:<native|900-fsr|900-linear|720-fsr|720-nis|720-linear|540-fsr|540-linear>[:<auto|quality|memory>]`.
Profile exports store `workers`, `scale` and `texture` separately.
Old profiles default to `auto`, `native` and profile-default textures.

## Evidence

1. For steady-state A/B runs keep the game build, scene, camera, graphics quality, FPS limit and background load constant. Warm up first. Alternate baseline and candidate for at least three pairs. Compare median results for average FPS, slowest 1% FPS and P99 frame time. Separately measure a traversal that loads new content. Do not mix image-quality changes with equal-quality comparisons.
2. Use frame-only recordings on both sides (`base-record`, `play-record`, `auto-record`, `perf-record`, `max-record` or `trace-N`). The legacy `record` command for sharing captures a full trace and has different overhead. The panel reads the full trace after the game exits; the 15-second measurement reads only new events. Intervals measure Vulkan presentation calls, not physical display refreshes.
3. CPU load and run queue wait refer to the same busiest surviving thread (TID and start time). This need not be the main game thread. Run queue wait measures time runnable but not scheduled, not GPU waits, sleep, or the share of CPU doing useful work. Missing scheduler counters are omitted. GPU busy and peak VRAM are device-wide readings for the busiest supported card, not per-game attribution. Advice is a suggested comparison, not a diagnosis.
4. Run the decoder benchmark described in `nightcap-perf/README.md` against both versions with identical compiler settings. It compares output bytes against the serial decoder and reports median, P95 and average process CPU time per batch. It does not predict gameplay FPS.

## Present-thread analysis

Select Maximum FPS → Profile the present thread (`max-analysis`). This also enables frame recording, with the same overwrite prompt as a normal GUI recording. The CLI starts a new recording without a prompt. After warming up, choose Measurements → Measure for 15 seconds. Use `nightcap-perf frames FILE` for a completed trace. Use the matching player and launcher; a missing host breakdown does not mean zero cost.

The report shows exclusive thread CPU time and elapsed time in microseconds per presentation interval. Elapsed includes CPU. The difference is not proof of a GPU stall or lock contention. Lock rows measure acquisition (including clock overhead), not time spent holding the lock. Per-thread windows close at the first present after 200 ms; the initial boundary and incomplete tail are not samples. Counts can differ from the frame-only counter, particularly with multiple presenters or a live measurement straddling a flush.

- Host submit, present, acquire and fence rows cover the host API calls, not GPU execution. Preparation includes encoder work and ETC2 submit rewrites. Overlay includes composition and its internal bridge/recovery calls; overlay lock timing covers selected queue and compositor acquisitions.
- Texture decode covers synchronous decode and emit on the presenting thread, not asynchronous workers. JNI state covers sections protected by the global JNI state mutex, not every JNI call. Nested operations are charged to the innermost measured area.
- Unattributed includes client work, uninstrumented host and driver calls, and measurement overhead. Do not assign it to the engine alone. Recording covers explicit event emission, not all instrumentation costs. Use `max-record`, not `max-analysis`, for FPS comparisons. No new client settings are applied by analysis.
