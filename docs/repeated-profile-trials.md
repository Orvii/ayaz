# Repeated Vulkan profile trials

This is the offline trial workflow for [#5](https://github.com/Orvii/ayaz/issues/5).
Use it to compare one factor at a time with separate captures of the same
scene. The [in-game guide](AYAZ_OLCUM.md) covers capture and basic checks;
[the trace guide](BENCHMARKING.md) covers profiling individual traces and
subsystem slices. This workflow neither restores the old launcher panel nor
automatically changes settings. It is not a live benchmark result.

## Collect and compare

1. Pick a repeatable scene, camera, and workload; match hardware, driver,
   desktop/compositor, Roblox build, quality, cache state, background load,
   GameMode/governor, effective caps and presentation policy. Use verified
   executable IDs, not just checkout revisions. Choose the observation length,
   hitch threshold and smallest practically useful/resolvable P99 difference
   **before** comparing the arms. Estimate ordinary noise from a same-setting
   pilot if available; the existing trace guide notes 2 ms or more of P99
   variation on repeat runs. Do not assume that 2 ms is a universal floor.
2. Relaunch and collect a separate completed trace for each run. Use the
   chronological order A–B–B–A, then B–A–A–B; add more complete blocks as
   needed. For Discord use A = not sharing, B = sharing. This starts off→on
   as in #13 and reverses subsequent adjacent pairs to balance time/order.
   Restart from the same stabilized conditions. Keep manual trial notes
   locally. Battery limits, thermal throttling, updater activity, focus loss,
   scene transitions or unstable background load invalidate a run. Keep the
   invalid record and repeat the **whole** block rather than cherry-picking or
   reordering files. End a capture normally and record long enough to cover
   the observation and a little extra on both sides of the endpoint.
3. Use `--profile path.json`. `MOCKTAIL_FRAMES_ONLY=1` is appropriate for
   Ayaz frame-only comparisons; leave it out for all CPU comparisons and
   against upstream Nightcap. Verify the upstream revision emits the same
   frame/CPU counters, otherwise this comparator cannot compare it. Do not mix
   trace modes or use OpenGL window maxima, telemetry JSONL, or exported
   Perfetto data as substitutes.
4. Save a local JSON manifest. The example below shows one run of eight;
   expand `runs` in chronological `ABBABAAB` order. Change `arm`, `trace`, and
   the effective `sharing` value for B; `scene_offset_s` is each run's offset
   from its **first recorded frame counter**, not from launch or wall-clock
   time. Record when the selected scene becomes stable, then the tool skips
   an additional 10–20 seconds. The offset is in whole seconds; allow a margin
   rather than starting before the intended scene.

```json
{
  "version": 1,
  "factor": "sharing",
  "trace_mode": "full",
  "warmup_s": 15,
  "duration_s": 60,
  "hitch_ms": 50,
  "p99_floor_ms": 3,
  "runs": [
    {
      "arm": "A",
      "trace": "run-01.json",
      "scene_offset_s": 5,
      "completed": true,
      "ac_power": true,
      "throttled": false,
      "disturbed": false,
      "controls": {
        "build": "verified-binary-id",
        "roblox_build": "verified-client-version",
        "machine": "local-test-machine",
        "driver": "same-driver-version",
        "backend": "vulkan",
        "display_stack": "wayland-fixed-compositor-mode",
        "scene": "fixed-scene-and-camera",
        "graphics": "effective-quality-settings-id",
        "power_profile": "same-governor-and-gamemode",
        "background_load": "discord-open-other-load-idle",
        "cache_state": "warm",
        "present_policy": "fifo",
        "present_mode": "fifo",
        "refresh_hz": 99.65,
        "vsync": true,
        "game_cap_fps": 120,
        "host_cap_fps": 0,
        "sharing": false,
        "discord_capture": "same-source-encoder-resolution-fps",
        "pump_rest": "same-effective-rest-mode",
        "pump_eligible": false,
        "texture_policy": "same-effective-small-texture-settings"
      }
    }
  ]
}
```

Replace sample values with verified local values. `0` denotes no effective
game/Host cap (not “unknown”), and `ac_power: true` means operating on mains
power (including desktops). For a capture mode that applies only when sharing,
use the capture configuration planned for both arms. `disturbed: false`
attests that no known external confound occurred; it does not excuse dropping
a slow run. Confirm actual applied settings, including compositor presentation
behavior. The tool checks that exactly the declared `factor` differs between
arms; it does not automatically detect throttling, subtle load shifts, cache
warming, a mislabeled trace, or reset boundaries. A valid JSON trace alone
cannot establish clean exit. Check effective graphics and capture settings
even when the user-facing preset label is unchanged.

`present_policy` is Ayaz's effective policy; `present_mode` is the applied
Vulkan swapchain mode, which can differ when the driver falls back. For a
`pump_rest` comparison, `pump_eligible: true` attests the rest hook is actually
exercised in the measurement and the policy is `unthrottled` or `immediate`.
If you only know that a rest mode was selected, do not attest eligibility.
For other factors keep the eligibility declaration the same in both arms.

```sh
python3 scripts/compare_profile_trials.py /path/to/local-manifest.json
PYTHONDONTWRITEBYTECODE=1 python3 -m unittest discover -s tests -p 'compare_profile_trials_test.py'
```

Paths are relative to the manifest (or absolute); the tool reads only named
local regular files, with a 64 KiB manifest and 128 MiB per trace limit. It
does not start the game, upload, write trial state, or output raw trace data,
paths, metadata values, notes, or hashes. Use an owner-only working directory
and `umask 077` when capturing. Share only reviewed aggregate Markdown and
sanitized non-identifying setup notes; keep raw captures and the manifest
local. The tests use synthetic Chrome events, not gameplay data.

## Interpret the report

- `frame interval (ms)` is the time between Vulkan adapter presents, not
  actual scanout FPS, GPU duration, or a game render queue timing. The writer
  stores counter timestamps in microseconds, with the interval in milliseconds.
  It can contain multiple swapchains on one thread, which the comparator
  cannot distinguish; use a known single gameplay present stream. Files must
  cover the whole observation, with at least 1,000 complete intervals and 95%
  of the window represented after dropping boundary crossers. Select a longer
  duration up front at low FPS; do not retime just one run. A long boundary
  stall that prevents valid coverage is a sampling limitation; retain and
  report it separately rather than hiding it.
- Each run reports the conventional median, nearest-rank P95/P99, percentage
  of intervals at or above the predeclared hitch threshold, maximum complete
  interval, and the 1% low FPS (1,000 divided by the mean of the slowest
  `ceil(n/100)` intervals in ms, **not** `1000/P99`). Full mode sums paired
  `process cpu (ms)` and divides by the included frame time; 100% is one
  fully busy core, not the whole machine or Discord CPU.
- Arms use medians of **runs**, not a frame pool. Each adjacent A/B pair has a
  signed B−A difference; the report shows the median paired change and the
  chronological P99 differences. First/last-block same-arm P99 helps flag
  drift. Cap/VSync/presentation flags mean the intervals may reflect pacing
  instead of available performance.
- The P99 reporting threshold is the larger of the predeclared P99 floor and
  the largest observed within-arm P99 range. This conservative descriptive
  rule is **not** a statistical power/precision estimate or a confidence
  interval. At or below the threshold the report says “No meaningful difference
  detected,” not equivalence or a guarantee a smaller change is absent. Only
  same-direction pairs all beyond the threshold get a “consistent difference”
  label. Other larger changes are inconclusive. Metrics are displayed to one
  decimal, decisions made before rounding; other metrics are descriptive only.

## Outstanding controlled matrix

These are proposed measurements, not completed tests. Reuse #13's baseline
setup wherever it matches, but collect fresh blocks after changed conditions.
For each Vulkan sharing comparison, keep the base settings fixed within the
block (`factor: "sharing"`). No claim should be carried over from the single
historical #13 run.

| Issue / question | A → B (one varied factor) | Fixed controls / evidence needed |
| --- | --- | --- |
| [#13](https://github.com/Orvii/ayaz/issues/13), baseline + drift | Sharing off → on; effective game cap 120, default Discord capture | Record actual native refresh, backend, cap, capture source/encoder/rate, CPU, P99 and lows. Rerun this same setup after the matrix to check drift between sessions; also inspect same-arm drift inside each block sequence. |
| #13, fractional refresh | Sharing off → on at **99.65 Hz**, cap **100 FPS** | Verify applied refresh and actual game cap. Keep the Host cap constant. |
| #13, fractional refresh at higher cap | Sharing off → on at **99.65 Hz**, cap **120 FPS** | Same settings as preceding row except effective game cap. A direct cap-only comparison uses `factor: "game_cap_fps"`, sharing fixed. |
| #13, lower cap | Sharing off → on, cap **90 FPS** | Use baseline refresh and Discord settings; record applied pacing. |
| #13, Discord encode/load | Sharing off → on at **720p30**, cap 120 | Match baseline refresh/capture source. For a direct default vs 720p30 comparison, share in both arms and use `factor: "discord_capture"`. |
| #13, upstream comparison | Ayaz (Existing settings) → upstream Nightcap | `factor: "build"`, full `--profile` on each, verified equivalent effective settings and counter definitions. Compare observed cadence, not upstream features or causes. |
| #13, scaled pointer | At 100%, then test 125% and 150% separately | Manual right-drag, slow and fast, windowed and fullscreen; compare speed consistency, jumps and edge sticking. Use the [in-game procedure](AYAZ_OLCUM.md#4-mouse-on-a-scaled-display); per-frame statistics cannot validate input behavior. |
| [#10](https://github.com/Orvii/ayaz/issues/10), Streaming pump sleep | With Discord sharing **on** in both arms: explicit spin (no rest) → sleep | `factor: "pump_rest"`, full profiling for process CPU and 1% low; keep effective backend, VSync/present policy and saved cap unchanged. Confirm that input pacing does not bypass the rest hook and presentation permits it. Selection in a startup log does not establish invocation; an auto/VSync bypass is not an exercised A/B. If testing an eligible policy separately, don't generalize to the native default. |
| #10, small textures | Factor 1 → chosen enlargement | Separate Vulkan comparison (`factor: "texture_policy"`), pump/capture fixed. Inspect image quality and texture cost independently; a timing change alone does not settle the preset decision. Do not restore the old forced-unlimited cap. |
| [#33](https://github.com/Orvii/ayaz/issues/33), affected Haswell | Run the existing [OpenGL pump-rest procedure](engine-pump-ab.md) and follow [PR #37](https://github.com/Orvii/ayaz/pull/37); do not run this Vulkan comparator on its logs | Still needs actual matched spin/sleep runs and synchronized pressure/watchdog evidence. Verify the binary and effective cap (the Host FPS limit is Vulkan-only). Collect PSI, swap/faults, process memory, watchdog durations/render-wait category and overlapping gaps per that protocol. Window maxima cannot give per-frame P99. |
| #33, revision and other branches | Separately test known-good vs suspected revision with fixed pump rest, then worker policy, compositor, or controlled pressure individually if needed | Revisions must be verified binaries; align workload, game version, governor, caps and background/updater timing. Keep Wave32 at driver default; investigate Vulkan ETC2/texture policy only after an independent Vulkan reproduction. Nearby warnings or pressure are not proof of causation. |

Until matched runs exist, neither this workflow nor #37 establishes a native
performance improvement, a regression, a recommended preset, or the cause of
the Haswell stalls.
