# Ayaz measurement guide

These steps check in game whether an Ayaz change makes a real difference. Use
the same computer, game and scene for every measurement, and repeat each case
at least twice. [BENCHMARKING.md](BENCHMARKING.md) covers traces in detail.

## Preparation

1. Pick a fixed scene, such as a game's lobby, and do not move the camera.
   Close browsers and large downloads.
2. Keep Discord open, but start with screen sharing off.
3. Settings are under Settings > Performance and Settings > Graphics. Restart
   the game after each change.

Record each run to its own file, then compare two of them:

```sh
MOCKTAIL_FRAMES_ONLY=1 mocktail --play --profile before.json
MOCKTAIL_FRAMES_ONLY=1 mocktail --play --profile after.json
scripts/summarize_profile_trace.py before.json after.json
```

With the Flatpak, write to a folder the sandbox can reach:

```sh
flatpak run --env=MOCKTAIL_FRAMES_ONLY=1 io.github.Orvii.Ayaz --play \
  --profile "$HOME/.var/app/io.github.Orvii.Ayaz/cache/before.json"
```

The old launcher's Measurements page, history and Discord comparison no longer
exist; see [native-launcher-migration.md](native-launcher-migration.md).

## 1. Ayaz and upstream Nightcap

1. Record 60 seconds of the scene in Ayaz with the **Existing settings**
   profile.
2. Record the same scene in upstream Nightcap with its own `--profile` option.
   Leave out `MOCKTAIL_FRAMES_ONLY` on both sides, since upstream does not have
   it.
3. Compare the median and P99 frame interval.

## 2. Discord screen sharing

1. Start the game with the **Streaming / low CPU** profile.
2. Record one run with sharing off and one with sharing on. Leave out
   `MOCKTAIL_FRAMES_ONLY` for both, since it also drops the CPU counters.
3. Compare the frame intervals. The `process cpu (ms)` counter is visible when
   you open a trace in [ui.perfetto.dev](https://ui.perfetto.dev).

## 3. Host FPS limit

1. Set **Host FPS limit** to the display's refresh rate, such as 144, and
   record 60 seconds.
2. Repeat with the limit off.
3. The average frame rate may drop with the limit on. The expected gain is a
   lower P99 frame time and less variation (P99 minus median).

The Vulkan ETC2 decoder can be measured without the game or a GPU. This is not a GLES upload benchmark:

```sh
mkdir -p build-perf
g++ -std=c++17 -pthread -O2 -Iinclude src/graphics/etc2_decoder.cc \
  tests/benchmarks/decoder_bench.cc -o build-perf/decoder-bench
build-perf/decoder-bench
```

## 4. Mouse on a scaled display

Ayaz forwards mouse motion unchanged on a 1:1 display and uses the older path
on scaled displays. Check both by hand:

1. Set the KDE or GNOME display scale to 125% and open Ayaz.
2. In a game, hold the right mouse button and turn the camera slowly, then
   quickly. It should turn smoothly at an even speed, and the pointer should
   not stick at an edge.
3. Repeat at 150% and 100%, both windowed and fullscreen.
4. If something is wrong, start with `MOCKTAIL_DRAG_TRACE=1` and keep the log.

Write down the date, profile, scale, median and P99, and repeat the same steps
on the next Ayaz release.

## 5. Desktop GLES version and context transitions

The OpenGL work in PR #76 is a separate experiment from Vulkan recovery.
Desktop GLES now requests ES 3.2, then 3.1, then 3.0 automatically.
This is a request, not a capability override. Record the
`[gles] actual_version` and renderer lines from each session. If the granted
version is identical, this is not evidence of a version-related improvement.
VR and legacy GLES2 research retain their previous request.

For a version-policy comparison, retain the previously measured baseline
binary and trace. Use identical build flags for the new binary and baseline;
if comparing different commits, record their exact revisions and any other
differences. Do not relabel an old trace as a new measurement.

Keep the same scene, graphics options, window mode, FPS cap and VSync.
Record at least three alternating pairs, with a separate file per run and
the same 60-second stable observation window.

```sh
MOCKTAIL_FRAMES_ONLY=1 ./build/mocktail --play --profile gl-current-1.json
python3 scripts/summarize_profile_trace.py gl-base-1.json gl-current-1.json
```

Keep the original baseline executable and its matching runtime libraries
together. Do not overwrite the baseline trace or compare a different scene.
Select OpenGL in Settings > Graphics before both runs.

Repeat with new filenames. Report median frame interval and P99, not only FPS;
record commit, build profile, compiler, CPU, GPU, driver, date and actual GLES
version. Do not promote a change if the image differs incorrectly or the
driver resets. Do not compare a full detailed trace to a frames-only trace.

For a separate diagnostic capture, unset `MOCKTAIL_FRAMES_ONLY` and record a
short detailed trace from each compared build. Inspect the `gles context` slices
(`SDL_GL_MakeCurrent bind` and `SDL_GL_MakeCurrent release`), successful
calls, already-current/released arguments and durations, and the
`gles texture` slices. These timings are CPU call durations, not GPU time.
A context-release optimization has little room to help if transitions are rare.
Native desktop GLES now requests no release flush automatically. It checks
EGL support and the granted GL release behavior; failed or unverified requests
retry with normal flush. ANGLE, explicit EGL/GLES library injection, VR and legacy GLES2 research
retain the prior context request and release-flush behavior. See [SDL EGL attribute callbacks](https://wiki.libsdl.org/SDL3/SDL_EGL_SetAttributeCallbacks)
and the KHR specification below.

Compare a retained baseline executable and matching runtime libraries against
the current build, using the same scene and settings. Record separate
frames-only traces as above. Verify that the current session logs
`release behavior=none (verified)`. The standalone benchmark below still
supports both release modes without changing the game configuration.
Stop the trial if the picture or driver becomes unstable. No-flush changes
context synchronization; a single-thread harness does not prove guest
handoff safety.

### Detailed OpenGL capture

Use separate files for the frame-only and diagnostic runs:

```sh
MOCKTAIL_FRAMES_ONLY=1 ./build/mocktail --play --profile gl-frames-1.json
env -u MOCKTAIL_FRAMES_ONLY ./build/mocktail --play --profile gl-detail-1.json
python3 scripts/summarize_profile_trace.py gl-frames-1.json
```

Inspect the detailed trace locally for these counters and categories:

| Track or category | What to compare |
| --- | --- |
| frame interval (ms) | Median, P95, P99, sample count and duration |
| process cpu (ms), present thread cpu (ms) | CPU time per frame, not GPU time |
| present | Overlay draw and SDL swap duration |
| gles context | Bind/release count, success, redundant-current indicators |
| gles texture | Image/storage/subimage and compressed upload calls, dimensions, format and mip level/count, offset classification and pixel-unpack binds |
| gles shader | Compile, link and program-binary calls lasting at least 1 ms |
| gles sync | Finish, client fence waits and readback calls lasting at least 1 ms |

Texture traces cover calls resolved through the window dispatch path, not all
possible guest dispatch routes. No texture contents, addresses or object names
are recorded by these hooks. Detailed traces add measurement overhead; use
frames-only captures for the primary frame-time comparison. Normal launches
without a profile do not install these detailed wrappers. GLES has a separate
trace session; native Vulkan and explicit Vulkan-adapter preload retain the
adapter session.

For GPU capability evidence, record the `[gles] renderer`, `actual_version`,
extension flags and elapsed/timestamp counter widths. A hardware renderer and
nonzero counter widths establish capability, not a completed GPU measurement.
Roblox may still display 0.0 ms. Do not substitute CPU or swap time for GPU time.

### Isolated release-flush A/B

Inspired by [Horizon #28848](https://github.com/horizon-rust/horizon/pull/28848),
this standalone harness compares verified flush and no-flush context attributes
using one context, one thread and a 32x32 EGL pbuffer. It never changes Ayaz's
runtime configuration. Run only after closing the game and stopping other
benchmarks. The explicit finish and final pixel check are the same on both
sides.

```sh
c++ -std=c++17 -O2 -g0 tests/benchmarks/gles_context_release_bench.cc \
  $(pkg-config --cflags --libs egl glesv2) -o /tmp/ayaz-context-release-bench
for mode in flush none none flush flush none; do
  EGL_PLATFORM=surfaceless timeout 20s /tmp/ayaz-context-release-bench "$mode" || break
done
```

Record the actual renderer, GL version, verified behavior, wall and CPU time
and pixel check for each round. Exit 77 means unsupported/unverified; do not
treat it as a zero-time result. This is not a gameplay benchmark, nor evidence
that guest cross-thread synchronization remains valid without release flush.
See [KHR_context_flush_control](https://chromium.googlesource.com/external/github.com/KhronosGroup/OpenGL-Registry/+/46a1e733936f38560ebfbe0f81b2349ce125583b/extensions/KHR/KHR_context_flush_control.txt)
and [SDL EGL context creation](https://fossies.org/linux/SDL3/src/video/SDL_egl.c).


## 6. Recorded OpenGL measurements

All local results below were collected on 27 December 2026 on a Pentium G3260,
Arch Linux, with Clang 23.1.7. These are historical observations for PR #76,
not new measurements of the latest commit. Full evidence and reproduction
details are tracked in [ORV-25](https://linear.app/orvii/issue/ORV-25),
[ORV-27](https://linear.app/orvii/issue/ORV-27) and
[ORV-29](https://linear.app/orvii/issue/ORV-29). Keep raw captures local.

### In-game version trial

Release build `53a5bb7f` (dirty), Intel HD Graphics HSW GT1, Mesa
26.3.3-arch1.1. Whole-file frames-only summaries, not matched stable windows:

| Metric | Original request | Newest request |
| --- | ---: | ---: |
| Actual GLES version | 3.2 | 3.2 |
| Samples | 11502 | 5702 |
| Duration (s) | 296.49 | 145.76 |
| Mean interval (ms) | 25.78 | 25.58 |
| Median interval (ms) | 24.13 | 22.34 |
| P95 interval (ms) | 36.76 | 38.57 |
| P99 interval (ms) | 71.82 | 87.90 |

The original summary was produced with
`python3 scripts/summarize_profile_trace.py gl-base.json gl-newest.json`.
The newest file was subsequently replaced by a different game capture;
these historical values cannot be reproduced from the current file.
The driver granted the same version in both runs, the durations differ and
P99 worsened. This is not evidence of a version-related speedup. Both sessions
advertised EXT_multi_draw_indirect and EXT_multi_draw_arrays.

### Host FPS pacing

Baseline before `aea859a9`, candidate `aea859a9`, C++17 O2/g0, 60 empty
present iterations, cap 60, XR off. Three paired runs:

| Metric (ms) | Baseline | Candidate |
| --- | --- | --- |
| Elapsed | 0.004 / 0.005 / 0.005 | 984.009 / 994.679 / 987.810 |
| Candidate process CPU | Not recorded here | 0.594 / 0.647 / 0.667 |

The intended elapsed floor is 59 intervals at 60 Hz, or 983.333 ms.
Fastest observed candidate: 984.009 ms. This checks pacing, not a speedup.
The cap-off and XR bypass paths each took 0.006 ms in one smoke run.
Original local harness: `/tmp/ayaz-gl-pacing-smoke.cc`. Actual game/VSync
interaction still needs matched captures.

### Overlay texture and draw-state work

Mesa 26.3.3 llvmpipe (LLVM 23.1.7), SDL 3.4.22 offscreen, C++17 O2/g0,
LP_NUM_THREADS=1, 64x64 overlay in a 256x192 window, 32 warmup draws and
1000 draws per case; explicit glFinish at timing boundaries. All values
are elapsed milliseconds for each full run.

| Change | Case | Baseline (three runs) | Candidate (three runs) |
| --- | --- | --- | --- |
| `95e44f04` to `edd49fed` | Cached | 143.962 / 126.140 / 149.003 | 214.663 / 516.221 / 110.389 |
| Same | Updated | 1795.974 / 240.621 / 283.289 | 644.331 / 271.895 / 485.353 |
| `edd49fed` to `3fe97cb4` | Cached | 110.124 / 118.467 / 95.415 | 199.920 / 83.413 / 323.061 |
| Same | Updated | 163.707 / 1023.994 / 448.067 | 203.764 / 385.788 / 272.051 |

Fastest candidate cached/updated times were 110.389/271.895 ms and
83.413/203.764 ms, respectively. Actual lower bounds were not established.
Large variance and background load prevent a speedup claim. The six
original GLES rendering tests and the seventh added state-restoration
regression passed. These changes affect host-owned overlay textures, not
guest texture enlargement or memory budgeting.

The local harnesses and logs are in the directories named by
`/tmp/ayaz-gl-upload-path` and `/tmp/ayaz-gl-draw-state-path`.
Build each harness with its corresponding baseline or candidate compositor:

```sh
clang++ -std=c++17 -O2 -g0 -pthread -fuse-ld=lld -Iinclude -Isrc/graphics   bench.cc src/graphics/gles_text_overlay_compositor.cc   $(pkg-config --cflags --libs sdl3) -o /tmp/ayaz-overlay-bench
SDL_VIDEODRIVER=offscreen LIBGL_ALWAYS_SOFTWARE=1 GALLIUM_DRIVER=llvmpipe   LP_NUM_THREADS=1 timeout 30s /tmp/ayaz-overlay-bench
```

Here `bench.cc` is the saved local harness, not a tracked source file.
The measured historical harnesses and their results are not gameplay
benchmarks.

### Context release flush

Standalone harness from `53a5bb7f`, run at `2dcc0711`, C++17 O2/g0,
EGL 1.5, real HSW GT1 GLES 3.2 on Mesa 26.3.3-arch1.1. The order was
flush/none/none/flush/flush/none. The harness in section 5 verifies the
actual release attribute, performs 32 warmup and 1000 timed pairs, and
checks the final pixel after explicit completion.

| Metric | Flush | None |
| --- | --- | --- |
| Wall time per pair (us) | 33.384 / 29.075 / 29.296 | 10.348 / 14.558 / 12.137 |
| Median wall time per pair (us) | 29.296 | 12.137 |
| Process CPU per 1000 pairs (us) | 23231 / 21120 / 22862 | 5835 / 5873 / 5875 |

All six pixel checks passed. Fastest candidate was 10.348 us per pair;
the actual floor is unknown. The median fell by 58.6% in this isolated
experiment. Sparse bind records in game logs do not establish a hot path.
Do not infer gameplay gains or disable release flush in the game from
this result alone. Local log: `/tmp/ayaz-horizon-context.CoBPCB/bench.log`.

### Trace proxy removal

Baseline `2dcc0711`, candidate `3fc46e10`, C++17 O2/g0, profiling disabled.
Standalone executable and shared-library fixture, 10000 warmup calls and
5 million indirect ActiveFrameTrace calls per sample; alternating
before/after/after/before/before/after.

| Metric (ns/call) | Baseline | Candidate |
| --- | --- | --- |
| Wall | 3.152 / 3.194 / 3.098 | 2.217 / 1.913 / 1.839 |
| Process CPU | 3.120 / 3.152 / 3.079 | 2.012 / 1.830 / 1.828 |
| Median wall | 3.152 | 1.913 |

Fastest candidate: 1.839 ns/call. An empty indirect function call in the
same harness measured about 1.53 ns/call, an empirical floor for call/return
and loop work, not an absolute bound. This is a disabled-trace overhead
microbenchmark, not an FPS measurement. The fixture, baseline source and
exact logs remain in `/tmp/ayaz-trace-separation.8Q0C5T` (cost.cc, empty.cc,
before.cc, cost.log). Build with Clang C++17 O2/g0, -Iinclude, -pthread,
-ldl, --export-dynamic for the executable and -fPIC -shared
-Bsymbolic-functions for the adapter; see ORV-25 for the exact old and new
source selection.

The separate GLES/Vulkan writer fixture passed disabled, frames-only and
detailed modes. The 23 trace/host-profile tests, three GLES upload tests,
five context-policy tests and four pacer tests passed in their respective
targeted runs. Full production build, independent review and matched
gameplay validation remain outstanding. Guest draw batching, 4x texture
upscaling, texture replacement and memory budgeting are not implemented.


### Verified overlay storage and bounded CPU staging

Baseline `b3621124`, candidate `bb611b15`, same Pentium G3260 and date
as above. Clang 23.1.7 C++17 O2/g0, SDL 3.4.22 offscreen, verified llvmpipe
LLVM 23.1.7, Mesa 26.3.3, LP_NUM_THREADS=1. Reused the same 64x64 overlay,
256x192 window, 32 warmup and 1000 timed draws per case. Explicit completion
at timing boundaries, alternating before/after/after/before/before/after.

| Metric (ms / 1000 draws) | Baseline | Candidate |
| --- | --- | --- |
| Cached wall | 65.549 / 66.625 / 92.008 | 65.193 / 67.736 / 66.805 |
| Updated wall | 91.576 / 108.503 / 99.524 | 91.261 / 87.354 / 87.585 |
| Cached CPU | 63.889 / 64.295 / 66.124 | 64.364 / 66.941 / 65.950 |
| Updated CPU | 88.257 / 88.792 / 88.258 | 84.343 / 84.138 / 84.541 |

Updated median wall: 99.524 to 87.585 ms; updated median CPU:
88.258 to 84.343 ms. Cached wall and CPU did not improve in the median.
Fastest candidate cached/updated wall: 65.193/87.354 ms. The true floor
is unknown; remaining copy, drawing and explicit completion are included.
All reported GL errors were zero. The eight rendering tests passed on
both baseline and candidate, including the new same-size/resize test.
These changes affect Ayaz-owned overlays only. ES 3.1+ verifies existing
storage dimensions and format before reuse; older contexts retain
reallocation. CPU scratch retains at most 1 MiB between draws and is wiped
after each use. Oversized copies are temporary.

Use the overlay harness build/run instructions above with the sources and
final logs in `/tmp/ayaz-gles-storage.hYo87v` (bench-final.log,
before.cc, bench.cc). No real gameplay speedup claim.

### SDL native no-release-flush experiment

Baseline default flush vs experimental mode at `9a8d862a` (working tree
before commit), Pentium G3260, HSW GT1, Mesa 26.3.3-arch1.1 GLES 3.2,
SDL 3.4.22 offscreen, Clang 23.1.7 C++17 O2/g0, 27 December 2026.
The same helper used in window creation installs the EGL attribute,
verifies the actual GL behavior and restores SDL callbacks. One context,
one thread, 32x32 hidden window, 32 warmup and 1000 timed release/bind
pairs, explicit completion and pixel verification. Order:
flush/none/none/flush/flush/none.

| Metric (us / 1000 pairs) | Flush | None |
| --- | --- | --- |
| Wall | 38262.361 / 32416.300 / 31758.419 | 11714.346 / 13267.914 / 20962.514 |
| CPU | 22514 / 23325 / 22328 | 6798 / 7079 / 7279 |
| Median wall | 32416.300 | 13267.914 |

Fastest candidate: 11.714 us/pair. Actual floor is unknown; the remaining
clear, context transitions and finish are included. The isolated median
wall time fell 59.1%; all six pixel checks passed and both release modes
were verified. This is not a gameplay FPS improvement.

```sh
clang++ -std=c++17 -O2 -g0 -Isrc/graphics   tests/benchmarks/gles_sdl_release_bench.cc   $(pkg-config --cflags --libs sdl3) -o /tmp/ayaz-sdl-release-bench
for mode in flush none none flush flush none; do
  SDL_VIDEODRIVER=offscreen timeout 20s /tmp/ayaz-sdl-release-bench "$mode" || break
done
```

Local log: `/tmp/ayaz-sdl-release.8KVOAP/bench.log`. At the time of this measurement no-flush was opt-in. The automatic
policy retains the normal flush fallback. Full production build, real guest
synchronization and independent review are pending.


### Automatic no-release-flush policy

Commit `7fb9b767` removes the runtime toggle and requests no release flush
on native desktop GLES by default, with the existing verified fallback.
The SDL benchmark was repeated on 27 December 2026, Pentium G3260, HSW GT1,
Mesa 26.3.3-arch1.1 GLES 3.2, SDL 3.4.22, Clang 23.1.7 C++17 O2/g0,
32x32 offscreen window and the same 32 warmup / 1000 timed pairs as above.

| Metric (us / 1000 pairs) | Flush | None |
| --- | --- | --- |
| Wall | 41379.918 / 30516.869 / 29604.584 | 10255.679 / 21271.736 / 11322.397 |
| CPU | 22074 / 21983 / 21913 | 6360 / 7275 / 6720 |

Median wall per pair: 30.517 to 11.322 us. Fastest no-flush sample:
10.256 us per pair. The absolute floor is not established; the harness
includes clear, context transitions and completion. All six verified
mode and final pixel checks passed. At the time of this trial only the
window syntax check had run. Subsequent integration at 50c5b7e passed
repository contracts and native x86_64 VR ON/OFF and aarch64 VR ON CI,
as reported in the maintainer review. Matched gameplay handoff remains unverified.
Local evidence: `/tmp/ayaz-release-default.io3DbQ/bench.log`.

### EGL swap dispatch with tracing disabled

Baseline `7fb9b767`, candidate `e3b20cfa`, Pentium G3260, Arch Linux,
Clang 23.1.7 C++17 O2/g0, 27 December 2026. The isolated fake host
benchmark contains no actual driver, GPU or swap wait. It verifies display
and surface rejection, host swap failure/success, EGL errors and exact
forwarding count. The launch-time swap trace setting is cached on first
use; the atomic debug counter increments only when tracing is enabled.
Both versions also produced the expected 1–20, 60 and 120 debug entries
in a separate trace-enabled run.

| Metric (ns / call) | Baseline | Candidate |
| --- | --- | --- |
| Wall | 353.019 / 351.420 / 365.322 | 10.239 / 10.173 / 10.211 |
| CPU | 347.766 / 349.179 / 350.322 | 10.081 / 10.070 / 10.079 |

Three alternating samples, 10000 warmup calls, one million timed calls
each. Median wall 353.019 to 10.211 ns; fastest 10.173 ns.
The absolute floor was not isolated; remaining calls include dispatch,
validation, host forwarding and thread-local error state. This is a
bridge microbenchmark, not a gameplay FPS measurement.

```sh
d=$(mktemp -d)
git show 7fb9b767:stubs/libegl_stub.cc > "$d/before.cc"
clang++ -std=c++17 -O2 -g0 -Wl,--export-dynamic   tests/benchmarks/egl_swap_dispatch_bench.cc -ldl -o "$d/bench"
clang++ -std=c++17 -O2 -g0 -fPIC -shared -Wl,-Bsymbolic-functions   "$d/before.cc" -ldl -o "$d/before.so"
clang++ -std=c++17 -O2 -g0 -fPIC -shared -Wl,-Bsymbolic-functions   stubs/libegl_stub.cc -ldl -o "$d/after.so"
for mode in before after after before before after; do
  env -u MOCKTAIL_EGL_TRACE -u MOCKTAIL_GL_TRACE -u MOCKTAIL_TRACE_ALL     -u MOCKTAIL_FULL_TRACE "$d/bench" "$d/$mode.so" timed || break
done
```

Local evidence: `/tmp/ayaz-egl-swap.l73ivz/bench.log`. The cache and
counter changes affect the EGL bridge, not the Vulkan adapter.

### Shader cache and remaining guest renderer work

The existing Mesa cache is driver-managed. A local directory size check
on the same machine and date found about 78 MiB in the conventional Mesa
cache directory. The [Mesa environment documentation](https://docs.mesa3d.org/envvars.html)
describes a default 1 GB limit and optional hit/miss statistics. Directory
size alone does not establish which cache the game uses, its hit rate or
eviction pressure. No arbitrary cache size override was added.

Guest multi-draw batching, framebuffer attachment caching, guest staging
pools, texture replacement, 4x upscaling and guest memory budgeting are
still not implemented. The guest issues GL commands directly through
the bridge; combining draws or changing texture dimensions requires
preserving ordering, object lifetimes, mip levels, framebuffer attachment
and synchronization semantics. Existing native extension support alone
does not establish that automatic batching is equivalent.


### Larger-texture game capture and native submission experiments

[Issue #82](https://github.com/Orvii/ayaz/issues/82). On 27 December 2026,
the user reported switching to a game with larger textures. The current
frames-only capture has 3413 samples: mean 41.52 ms, p50 21.37 ms, p95
134.56 ms, p99 188.01 ms and maximum 2918.59 ms. The corresponding
latest session log reports Release `08c9769b841e` (dirty), Clang 23.1.7,
Intel HD Graphics HSW GT1, Mesa 26.3.3-arch1.1, OpenGL ES 3.2 and verified
no-release-flush. The scene differs from the earlier capture; neither an
FPS regression nor a texture/shader cause is established. Only aggregate
frame intervals are recorded here.

The standalone `tests/benchmarks/gles_native_submission_bench.cc`
uses a real surfaceless EGL GLES context, a 64x64 surface and, for draw
trials, a 64x64 RGBA8 framebuffer texture with a 1x1 viewport. The shader
has no draw-ID-dependent behavior. Each trial warms up 1024 draws and
then draws 8192 triangles (128 groups of 64) with explicit completion.
The repeated-attachment case attaches the same owned texture before
each draw; the cached case attaches it once. The indirect cases use
identical indirect command records. Every timed run checks the resulting
pixel and GL error. Host: Pentium G3260, HSW GT1, Mesa 26.3.3-arch1.1,
Clang 23.1.7 C++17 O2/g0, 27 December 2026; no running game.
Baseline runtime checkout `08c9769b`, benchmark source in this change.

| Case (ms / 8192 draws) | Baseline wall | Candidate wall | Baseline CPU | Candidate CPU |
| --- | --- | --- | --- | --- |
| Indirect vs multi-indirect | 18.225 / 16.523 / 15.079 | 14.139 / 19.845 / 23.810 | 6.363 / 5.747 / 5.790 | 4.828 / 5.066 / 6.423 |
| Repeat vs cached FBO attachment | 21.280 / 9.025 / 8.372 | 2.666 / 3.016 / 6.061 | 7.976 / 7.452 / 7.972 | 1.489 / 1.790 / 2.054 |

Multi-indirect median CPU 5.790 to 5.066 ms, median wall 16.523 to
19.845 ms. No reliable elapsed-time improvement. Cached attachment
median CPU 7.972 to 1.790 ms, wall 9.025 to 3.016 ms. Fastest candidate
wall times 14.139 and 2.666 ms; remaining driver/GPU work is not isolated.
The test deliberately owns every draw and attachment; these are not
transparent guest optimizations. A guest renderer may have different
draw IDs, state, queries, barriers and object lifetimes.

The shader trial creates and links 64 synthetic programs with distinct
fragment colors, draws with each and checks the final pixel. Separate
processes use a fresh private directory per cold/warm pair; the user's
existing cache is not cleared. Mesa's multi-file and database modes
were measured with cache statistics enabled:

| Mode (ms / 64 programs) | Cold wall | Warm wall | Cold CPU | Warm CPU |
| --- | --- | --- | --- | --- |
| Multi-file | 184.644 / 124.208 / 130.144 | 50.991 / 20.727 / 26.116 | 114.725 / 113.286 / 116.470 | 25.369 / 20.188 / 21.279 |
| Mesa-DB | 300.106 / 194.704 / 322.486 | 27.695 / 28.068 / 28.569 | 219.995 / 207.614 / 238.579 | 24.879 / 25.341 / 25.727 |

All cold runs report 63 hits and 129 misses; all warm runs report 192
hits and zero misses. Fastest multi-file warm wall: 20.727 ms; database:
27.695 ms. Actual lower bound is unestablished. Warm cache reuse already
works in Mesa for this fixture. Switching to database does not improve
the median cold or warm time here. The decision at this stage was to keep
the driver-managed default. Superseded by the later HDD trial and explicit
Mesa-DB policy selection below; the negative measurement remains valid.
An additional `mesa_glthread` trial did not establish active worker
dispatch or a reliable speedup on this two-core host, so it is not
forced on.

Reproduce using the tracked standalone source:

```sh
d=$(mktemp -d)
clang++ -std=c++17 -O2 -g0 tests/benchmarks/gles_native_submission_bench.cc   $(pkg-config --cflags --libs egl glesv2) -o "$d/bench"
for mode in indirect multi-indirect multi-indirect indirect indirect multi-indirect             repeat cached cached repeat repeat cached; do
  EGL_PLATFORM=surfaceless timeout 20s "$d/bench" "$mode" || break
done
for round in 1 2 3; do
  for backend in multi db; do
    cache="$d/cache-$round-$backend"; mkdir "$cache"
    if [ "$backend" = db ]; then db=1; mf=0; else db=0; mf=1; fi
    for temp in cold warm; do
      EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DIR="$cache"         MESA_SHADER_CACHE_DISABLE=false MESA_SHADER_CACHE_SHOW_STATS=true         MESA_DISK_CACHE_DATABASE="$db" MESA_DISK_CACHE_MULTI_FILE="$mf"         timeout 30s "$d/bench" shader || break
    done
  done
done
```

Exit 77 means the required native extension/version is unavailable.
Local evidence: `/tmp/ayaz-gles-native.VMz5IO` (indirect.log,
fbo-final.log, shader.log, thread.log). Driver cache options are described
in the [Mesa documentation](https://docs.mesa3d.org/envvars.html).
No production guest command batching, framebuffer cache or new shader
cache policy was enabled by this benchmark. The current bridge can
resolve driver functions directly and cannot enforce complete guest
dispatch ownership. Full native build, independent review and matched
gameplay validation remain outstanding.


### Native guest feature registration

The native desktop GLES context snapshots its actual version, supported
multi-draw extensions and program binary format count before handing the
context to the engine thread. Supported entry points with non-null driver
addresses are registered in the guest import map and synthetic GLESv2
library. This covers explicit dynamic symbol lookups, including
program-binary retrieval/loading and direct/indirect multi-draw functions.
ANGLE, explicit EGL/GLES library injection, XR, legacy GLES2 research
and direct Vulkan retain their previous registration behavior. Existing guest shadercachegl.bin and Mesa caches
are preserved. No shader payloads are captured.

See [program binary retrieval](https://docs.gl/es3/glGetProgramBinary)
and [EXT_multi_draw_indirect](https://registry.khronos.org/OpenGL/extensions/EXT/EXT_multi_draw_indirect.txt).
Four new feature-selection tests passed on Pentium G3260, Arch Linux,
Clang 23.1.7 C++17 O2/g0, GTest 1.18.0, 27 December 2026.
Both window and legacy-runtime translation units passed syntax checks
using the existing configured Ninja compiler arguments. Subsequent full
integration at 50c5b7e passed native CI, as reported by the maintainer;
this does not establish a gameplay speedup. Reproduce
the targeted policy tests with:

```sh
clang++ -std=c++17 -O2 -g0 -pthread -Iinclude   tests/gles_guest_features_test.cc $(pkg-config --cflags --libs gtest_main)   -o /tmp/ayaz-guest-features-test
/tmp/ayaz-guest-features-test
```

This is an entry-point availability change, not automatic draw batching,
an attachment shadow cache or a new binary-cache implementation.
Guest use of the newly registered symbols and a speedup have not been
established. Full production link and gameplay validation are outstanding.

### Original-game reference capture

The user returned to Jujutsu Shenanigans. The local file
`gl-newest-tsb.json` (27 December 2026, 16:14:42 local time) contains
5015 frame intervals, spanning 144.25 seconds: mean 28.79 ms,
p50 18.82 ms, p95 56.84 ms, p99 130.44 ms and maximum 9111.41 ms.
This is a separate reference, not a matched comparison with the
larger-texture game. The recording predates the guest feature registration
change. No causal attribution is possible from frame intervals alone.


### Low-core native GLES engine-pump contention

[Issue #83](https://github.com/Orvii/ayaz/issues/83). The two recent
Jujutsu Shenanigans sessions reported the spin fallback. On 27 December
2026 this Pentium G3260 host had two available CPUs, the schedutil
governor and neither WAITPKG nor MWAITX. Native desktop GLES now uses
the existing 100 us sleep when its otherwise selected fallback would
be spin and the process affinity mask contains one or two CPUs.
Explicit valid overrides, the performance governor and hardware-wait
policies retain priority. An unknown affinity count retains the prior
fallback. ANGLE, XR and Vulkan are excluded.

Baseline `4429d378` versus the candidate: Clang 23.1.7 C++17 O2/g0,
Arch Linux, no running game. Two synthetic CPU workers each perform
100 fixed jobs of one million dependent integer operations. The main
thread performs synthetic 1000-operation polls with the real rest
policy until both workers finish. Three alternating samples, with
checksums verified outside the timing interval.

| Metric (ms) | Spin | Sleep |
| --- | --- | --- |
| Wall, 200 jobs | 321.248 / 586.657 / 360.708 | 212.987 / 208.044 / 208.622 |
| Process CPU | 633.685 / 625.812 / 577.730 | 389.819 / 389.168 / 389.291 |
| Pump thread CPU | 253.108 / 241.339 / 195.247 | 5.627 / 5.484 / 5.496 |
| Job p50 | 3.341 / 5.464 / 2.616 | 2.004 / 2.004 / 2.006 |
| Job p95 | 4.330 / 8.282 / 6.230 | 2.808 / 2.240 / 2.349 |

The median total elapsed time is 360.708 versus 208.622 ms.
Fastest candidate 208.044 ms. A no-pump control produced
552.994 / 376.480 / 197.274 ms; the fastest no-pump sample is an
empirical reference, not an absolute floor. Background scheduling
variation remains. Remaining work includes the fixed CPU jobs and
their scheduling. The benchmark does not measure real engine message
latency, GPU performance or gameplay FPS. Sleep may reduce clock
frequency or delay polling; an in-game comparison remains necessary.

```sh
d=$(mktemp -d)
git show 4429d378:src/runtime/engine_pump_rest.cc > "$d/before.cc"
for mode in before after; do
  source="$d/before.cc"
  [ "$mode" = before ] || source=src/runtime/engine_pump_rest.cc
  clang++ -std=c++17 -O2 -g0 -pthread -Iinclude \
    tests/benchmarks/engine_pump_contention_bench.cc "$source" -o "$d/$mode"
done
for mode in before after after before before after; do
  env -u MOCKTAIL_ENGINE_PUMP_REST -u MOCKTAIL_VR_ENABLED \
    -u MOCKTAIL_ANGLE_LIB_DIR MOCKTAIL_GRAPHICS_BACKEND=opengl \
    "$d/$mode" policy || break
done
for i in 1 2 3; do
  env -u MOCKTAIL_ENGINE_PUMP_REST -u MOCKTAIL_VR_ENABLED \
    -u MOCKTAIL_ANGLE_LIB_DIR MOCKTAIL_GRAPHICS_BACKEND=opengl \
    "$d/after" no-pump || break
done
```

Targeted tests: 10 passed, two skipped because the CPU lacks WAITPKG
and MWAITX; existing assertions unchanged. Both new policy tests
passed. Local logs: `/tmp/ayaz-low-core-pump.ksMGYe`. On the next
matched gameplay trial confirm the startup log says engine pump rest:
sleep. Compare against the existing explicit `spin` override if the
automatic policy performs worse. Full build and independent review
remain pending.


### Rejected framebuffer query fast path

[Issue #82](https://github.com/Orvii/ayaz/issues/82). On the same
Pentium G3260, Mesa 26.3.3-arch1.1, HSW GT1, GLES 3.2, Arch Linux,
Clang 23.1.7 C++17 O2/g0, 27 December 2026, a proposed shortcut
queried the actual bound FBO and attachment type before skipping
zero-object detaches. It deliberately avoided cached object names,
which may become stale when texture names are reused. See the
[attachment query contract](https://docs.gl/es3/glGetFramebufferAttachmentParameteriv),
[texture attachment contract](https://docs.gl/es3/glFramebufferTexture2D)
and [renderbuffer attachment contract](https://docs.gl/es3/glFramebufferRenderbuffer).

The full standalone helper was compared with direct driver calls on a
64x64 surfaceless EGL pbuffer, 128 warmups and 8192 iterations with two
detach attempts and a clear per iteration. The mixed case first attaches
a renderbuffer. Timing includes explicit completion. All 12 trials
passed pixel, out-of-band attachment, distinct read/draw framebuffer
and GL error checks.

| Metric (ms) | Direct | Query shortcut |
| --- | --- | --- |
| Empty wall | 4.663 / 4.576 / 4.653 | 8.918 / 8.543 / 8.477 |
| Empty CPU | 5.134 / 5.080 / 5.172 | 9.324 / 9.201 / 9.157 |
| Mixed wall | 6.759 / 6.374 / 5.339 | 13.274 / 13.082 / 13.072 |
| Mixed CPU | 6.652 / 6.129 / 5.997 | 13.782 / 13.649 / 13.733 |

Fastest candidate 8.477 ms (empty) and 13.072 ms (mixed); both
slower than the fastest direct case. The actual floor was not isolated.
The extra driver queries outweighed the saved calls in this workload.
Earlier isolated draw-loop probes were insufficient to justify enabling
a wrapper. The proposed window dispatch hook was removed before commit.
This is test-only evidence, not a production attachment cache.

```sh
clang++ -std=c++17 -O2 -g0 \
  tests/benchmarks/gles_framebuffer_detach_bench.cc \
  $(pkg-config --cflags --libs egl glesv2) -o /tmp/ayaz-detach
for workload in empty mixed; do
  for mode in before after after before before after; do
    EGL_PLATFORM=surfaceless timeout 30s /tmp/ayaz-detach "$mode" "$workload" || break
  done
done
```

Local evidence: `/tmp/ayaz-median-state.9MsJDH/detach.log`.
Native driver FBO binding and viewport query probes also failed to
establish a reliable gain. A general guest framebuffer cache still
requires complete dispatch and lifetime tracking. No production
batching, shader cache replacement or additional texture memory was
introduced by this experiment.


### Native GLES framebuffer and compiler entry points

Refs #82. Native desktop GLES publishes the ES3 framebuffer-layer,
attachment-query, blit, invalidation, multisample renderbuffer and
immutable texture-storage operations in the guest symbol map.
Framebuffer parameters require ES 3.1, whole-texture attachment
requires ES 3.2, and the parallel shader compiler hint requires
GL_KHR_parallel_shader_compile. Every published address must resolve
successfully. No command reordering, shader-thread hint override or
new shader cache is enabled. These exports are compatibility work,
not measured per-frame savings. The existing four tests and two new
selection tests passed; both affected translation units passed syntax
checks.

The [KHR parallel shader compile overview](https://registry.khronos.org/webgl/extensions/KHR_parallel_shader_compile/)
explains nonblocking completion queries. Native GLES exposes the
compiler hint only when advertised by the driver.

### Program binary reuse probe

Pentium G3260, Haswell GT1, Mesa 26.3.3-arch1.1 GLES 3.2, Arch Linux,
Clang 23.1.7 C++17 O2/g0, 27 December 2026. A synthetic program is
compiled, linked with the retrievable hint, drawn, and exported into
memory before timing. Each process then creates, draws and destroys
64 programs, either relinking identical source or loading the same
binary. All six trials report one binary format and correct pixels.

| Metric (ms / 64 programs) | Source | Binary |
| --- | --- | --- |
| Wall | 34.718 / 16.345 / 16.663 | 16.395 / 15.196 / 15.943 |
| CPU | 34.334 / 14.648 / 14.847 | 13.453 / 13.606 / 13.023 |

Median wall 16.663 vs 15.943 ms; fastest binary 15.196 ms.
The absolute floor is unknown: driver program creation, validation,
draw execution and completion remain. The existing warm Mesa cache
already reduces repeated source compilation; this probe does not
justify replacing it. No guest shader source or binary was captured.
No gameplay improvement is established.

```sh
clang++ -std=c++17 -O2 -g0 tests/benchmarks/gles_program_binary_bench.cc \
  $(pkg-config --cflags --libs egl glesv2) -o /tmp/ayaz-program-binary
for mode in source binary binary source source binary; do
  EGL_PLATFORM=surfaceless timeout 20s /tmp/ayaz-program-binary "$mode" || break
done
```

### Rejected follow-up trials

Same host, driver, compiler and date. The native driver marshalling
probe corrected the worker-name check to include GL and Mesa worker
names (Mesa's [glthread implementation](https://fossies.org/linux/misc/mesa-26.2.2.tar.xz/mesa-26.2.2/src/mesa/main/glthread.c)
initializes a queue named gl). No matching worker appeared.
With 8192 repeated-attachment draws, mesa_glthread=false wall
7.021 / 6.202 / 11.595 ms and CPU 7.385 / 6.962 / 7.482 ms;
true wall 6.372 / 6.215 / 6.870 ms and CPU 7.358 / 7.025 / 7.257 ms.
Fastest true 6.215 ms; absolute floor unknown. All pixel checks passed.
No worker activation established, and the option is not forced on.

The proposed overlay binding tracker removed repeated texture binds
within one draw scope. On llvmpipe LLVM 23.1.7, SDL offscreen,
LP_NUM_THREADS=1, 256x192 window, 64x64 overlay, 32 warmups and 1000
draws, both versions passed all eight tests. Updated median wall
86.886 to 89.920 ms and cached median 70.027 to 71.255 ms.
Fastest candidate updated 87.423 ms, cached 68.538 ms; actual floors
unestablished. The trial was reverted before commit. Local logs and
exact sources are retained under the directories identified by
/tmp/ayaz-mesa-marshal-path, /tmp/ayaz-overlay-bind-path and
/tmp/ayaz-native-render-features-path. Full production build and
independent review remain pending. Automatic guest batching and
a complete framebuffer state cache are not implemented.

### Native GLES dynamic buffer streaming probe

[Issue #84](https://github.com/Orvii/ayaz/issues/84), baseline
`c24be51d`. The standalone fixture owns a mutable GL_STREAM_DRAW
vertex buffer, replaces every byte on each update and draws all
vertices. Compare direct subdata, replacement with glBufferData, and
write-only invalidate-buffer mapping with normal synchronization.
The [GLES mapping contract](https://docs.gl/es3/glMapBufferRange)
does not allow relying on discarded contents. No unsynchronized
mapping, guest payload capture, or guest dispatch rewrite is used.

Pentium G3260 (two CPUs), Haswell GT1, Arch Linux,
Mesa 26.3.3-arch1.1 GLES 3.2, Clang 23.1.7 C++17 O2/g0,
schedutil, 27 December 2026. Surfaceless 64x64 EGL pbuffer; 64 tiles
per frame, four warmup and 32 timed frames, 2048 updates and draws
per sample. Small updates are 1280 bytes, large 10240 bytes.
Two alternating vertex-color sets are prepared before timing.
Each frame ends with glFinish; all 4096 pixels are checked outside
the timing interval, including warmups. All 18 samples pass, every
unmap succeeds, and all GL error checks pass.

| Workload | Method | Wall ms (three trials) | Process CPU ms (three trials) |
| --- | --- | --- | --- |
| Small | Subdata | 9.733 / 8.598 / 8.396 | 7.550 / 7.641 / 7.640 |
| Small | Replace | 9.738 / 9.712 / 9.135 | 7.575 / 7.641 / 7.480 |
| Small | Map | 9.608 / 9.777 / 9.592 | 7.603 / 7.645 / 7.676 |
| Large | Subdata | 27.916 / 29.106 / 28.832 | 10.826 / 11.402 / 11.115 |
| Large | Replace | 20.725 / 29.659 / 28.619 | 11.155 / 12.152 / 11.255 |
| Large | Map | 30.696 / 28.309 / 29.994 | 11.392 / 11.500 / 11.796 |

Median wall: small 8.598 / 9.712 / 9.608 ms; large 28.832 /
28.619 / 29.994 ms (subdata / replace / map). Fastest observed
small 8.396 ms (subdata), large 20.725 ms (replace).
The remaining floor is not isolated; each sample includes driver
submission, vertex/fragment processing and completion. The fastest
large replacement sample is not representative of the median, and
replacement does not lower large-update median CPU time. A reliable
benefit is not established. No runtime policy or guest staging cache
is enabled; partial updates, immutable storage, mapping and object
lifetimes would require additional ownership guarantees. This is not
a gameplay FPS or latency measurement.

```sh
d=$(mktemp -d)
clang++ -std=c++17 -O2 -g0 -Wall -Wextra -Werror \
  tests/benchmarks/gles_buffer_stream_bench.cc \
  $(pkg-config --cflags --libs egl glesv2) -o "$d/bench"
for size in small large; do
  for mode in subdata replace map map replace subdata replace subdata map; do
    EGL_PLATFORM=surfaceless timeout 20s "$d/bench" "$mode" "$size" || exit $?
  done
done
```

Local original evidence: `/tmp/ayaz-buffer-stream.B2Unks/bench.log`.
Full native suite and independent review remain outstanding.

### Avoid unchanged private overlay uniforms

Refs [#77](https://github.com/Orvii/ayaz/issues/77) and #76. Baseline
`d9da1a6c`. The compositor owns its linked program and never relinks it.
The [GLES uniform contract](https://docs.gl/es3/glUniform) initializes
the sampler to zero on successful link. Use that default and remember
the last submitted four float bounds in this private program, updating
them on a change. Keep per-layer draws, state restoration, texture
bindings, and guest dispatch unchanged. No guest state is cached.

Pentium G3260, Arch Linux, Haswell GT1, Mesa 26.3.3-arch1.1,
Clang 23.1.7 C++17 O2/g0, SDL offscreen native GLES, schedutil,
27 December 2026. The benchmark verifies the actual HSW GT1 renderer;
256x192 window, one 64x64 opaque red overlay, 32 warmups, 1000 draws
per mode with completion at each boundary. An untimed check moves
the layer without changing the texture revision and validates pixels
at both positions. All six final runs pass these checks and report
zero GL errors. Existing eight GLES compositor tests pass before
and after (offscreen, no forced software driver).

| Workload | Baseline wall ms | Candidate wall ms | Baseline CPU ms | Candidate CPU ms |
| --- | --- | --- | --- | --- |
| Cached | 22.704 / 3.610 / 30.349 | 2.516 / 8.256 / 15.649 | 3.492 / 3.041 / 4.327 | 2.933 / 3.171 / 3.488 |
| Updated | 104.679 / 35.044 / 138.653 | 31.302 / 51.243 / 93.015 | 37.023 / 26.495 / 45.724 | 24.732 / 31.257 / 34.015 |

An earlier fixed-position fixture also reduced cached median CPU
3.429 to 2.983 ms and updated median CPU 33.645 to 33.414 ms.
Final cached median CPU is 3.492 to 3.171 ms; updated 37.023 to
31.257 ms. Final fastest candidate wall is 2.516 ms cached and
31.302 ms updated; the actual floor is unverified. Driver work,
rasterization and upload costs remain. Wall-time variance is high;
do not extrapolate to gameplay FPS or guest draw batching.

```sh
d=$(mktemp -d)
git show d9da1a6c:src/graphics/gles_text_overlay_compositor.cc > "$d/before.cc"
for mode in before after; do
  source="$d/before.cc"
  [ "$mode" = before ] || source=src/graphics/gles_text_overlay_compositor.cc
  clang++ -std=c++17 -O2 -g0 -pthread -fuse-ld=lld -Iinclude -Isrc/graphics \
    tests/benchmarks/gles_overlay_uniform_bench.cc "$source" \
    $(pkg-config --cflags --libs sdl3) -o "$d/$mode"
done
for mode in before after after before before after; do
  env -u LIBGL_ALWAYS_SOFTWARE -u GALLIUM_DRIVER SDL_VIDEODRIVER=offscreen \
    EGL_PLATFORM=surfaceless timeout 20s "$d/$mode" || exit $?
done
```

Local evidence: directory named by `/tmp/ayaz-overlay-uniform-path`
(bench.log, final.log, test-before.log, test-after.log).
Full native suite and independent review remain outstanding.

### Attribute native GLES stalls before changing policy

Refs [#85](https://github.com/Orvii/ayaz/issues/85) and #76.
The 27 December 2026 TSB2 session log confirms the native engine
pump selected sleep rather than spin. Four stall samples show
render-thread waits in DRM synchronization, Gallium/ext4 I/O, guest
futex and Wayland polling. These are snapshots, not proven causes.
The first 171.4 seconds of the old and new frame-only captures yield
35.121/35.349 FPS, P50 22.193/21.681 ms, P95 47.529/47.670 ms
and P99 115.624/115.100 ms. Scene, executable revision and quality
are not independently confirmed. Seven new intervals exceed 1 s;
the trace has no cause-specific slices.

Only detailed window-resolved GLES dispatch now records slow
shader compile/link/binary, finish, client fence waits and readback.
The threshold is 1 ms of wall-clock CPU call duration, not GPU time.
A call that never returns cannot emit a complete slice; use the
existing stall watchdog for that case. No shader source, binary,
pixels, object IDs or addresses are recorded. Unknown and alternate
driver addresses remain unchanged. Frames-only and unprofiled
dispatch are unchanged; the wrapper does not change driver behavior.
Do not infer complete guest coverage or absence of a stall from a
missing slice.

Targeted validation: Pentium G3260, Arch Linux, Clang 23.1.7 C++17
O2/g0, 27 December 2026. Five tests passed in each of detailed,
frames-only and unprofiled runs. The synthetic 3 ms finish produced
a 3036 us slice; fast compile, binary and wait calls did not emit
slices in that run. Frames-only emitted no trace for these isolated
wrapper tests. No existing test changed. This is a diagnostic
change, not a measured game optimization. Full native suite,
independent review and real detailed gameplay capture are outstanding.

```sh
d=$(mktemp -d)
clang++ -std=c++17 -O2 -g0 -pthread -Iinclude -Isrc/graphics \
  tests/gles_upload_profile_test.cc tests/gles_slow_call_profile_test.cc \
  src/graphics/gles_upload_profile.cc src/graphics/gles_trace_session.cc \
  src/graphics/chrome_trace_writer.cc \
  $(pkg-config --cflags --libs gtest_main) -o "$d/test"
env -u MOCKTAIL_FRAMES_ONLY -u MOCKTAIL_PRELOAD_VULKAN_SHIM \
  MOCKTAIL_GRAPHICS_BACKEND=opengl MOCKTAIL_PROFILE_TRACE="$d/trace.json" \
  "$d/test"
```

### Shader compiler and HDD cache policy trial

Refs [#82](https://github.com/Orvii/ayaz/issues/82) and
[#85](https://github.com/Orvii/ayaz/issues/85). The TSB detailed
trace recorded a median 11.776 ms client fence wait and 18.506 ms
shader link call among calls lasting at least 1 ms. These are CPU
wall durations, not GPU execution time. No fence bypass, shader
payload capture or guest state rewriting is introduced.

Pentium G3260, Haswell GT1, Arch Linux, Mesa 26.3.3-arch1.1 GLES 3.2,
Clang 23.1.7 O2/g0, schedutil, 27 December 2026.
Surfaceless 64x64 EGL pbuffer, 64 distinct synthetic programs with
64 dependent trigonometric expressions per fragment shader.
Each program is compiled, linked, checked and drawn; final completion,
pixel and GL error checks are required. The disk-cache-disabled
compiler hint trial confirmed KHR_parallel_shader_compile and read
back each requested hint (default -1). All twelve runs passed.

| Compiler hint | Wall ms | Process CPU ms |
| --- | --- | --- |
| Default | 1213.119 / 1260.310 / 1202.928 | 835.606 / 877.392 / 838.476 |
| 0 | 1315.366 / 1386.950 / 1768.508 | 853.638 / 847.883 / 854.815 |
| 1 | 1593.488 / 1355.163 / 1753.700 | 868.956 / 874.165 / 875.980 |
| 2 | 1693.626 / 1119.858 / 1319.719 | 887.494 / 825.648 / 846.334 |

No requested thread limit improves median wall or CPU together.
Fastest sample 1119.858 ms at hint 2, not a reliable policy benefit.
Crocus also accepts the
[shader_precompile debug option](https://chromium.googlesource.com/external/gitlab.freedesktop.org/mesa/mesa/+/73b612fb508fdfb3b0199ba56d271a2053f1c3a8/src/gallium/drivers/crocus/crocus_screen.c).
With disk cache disabled, true wall 833.097 / 806.778 / 833.515 ms,
CPU 792.541 / 788.286 / 791.632 ms; false wall 774.773 / 830.834 /
779.894 ms, CPU 783.865 / 793.284 / 789.061 ms.
Fastest false 774.773 ms. The option may shift compilation to draws;
this synthetic result does not justify disabling precompilation.

A separate cache trial placed only synthetic fixtures on the host's
rotational ext4 filesystem under a new private directory in HOME's
.cache. Three pairs use default multi-file and Mesa-DB, respectively.
Each new cache is populated, then its own regular files are fsynced
and receive POSIX_FADV_DONTNEED hints before a second run, followed by
a third run without eviction hints. No global cache drop, user cache
modification or guest program capture. Page residency was not
independently confirmed; metadata may remain cached. All 18 runs
passed the final pixel and GL error check, with 63 hits / 129 misses
on population and 192 hits / zero misses on both reuse runs.

| Mode | Populate wall ms | Eviction-hint reuse wall ms | Warm reuse wall ms |
| --- | --- | --- | --- |
| Multi-file | 1249.564 / 869.453 / 1027.042 | 336.359 / 173.397 / 286.938 | 162.087 / 91.014 / 92.283 |
| Mesa-DB | 1055.537 / 966.054 / 933.828 | 168.395 / 302.941 / 155.537 | 96.903 / 220.343 / 96.333 |

| Mode | Populate CPU ms | Eviction-hint reuse CPU ms | Warm reuse CPU ms |
| --- | --- | --- | --- |
| Multi-file | 897.606 / 838.238 / 877.900 | 103.446 / 96.533 / 191.735 | 95.683 / 81.706 / 83.109 |
| Mesa-DB | 966.382 / 952.680 / 937.084 | 95.850 / 108.245 / 97.138 | 88.237 / 107.651 / 87.876 |

Eviction-hint reuse median wall 286.938 to 168.395 ms (41.3% lower);
warm reuse median 92.283 to 96.903 ms. Fastest DB reuse 155.537 ms
after eviction hints and 96.333 ms warm. Absolute floor unknown:
driver program reconstruction, I/O, draw and completion remain.
Variation and uncertain page residency limit inference. This is a
candidate for an explicit HDD gameplay A/B at the time of the trial.
The subsequent maintainer-selected default is documented below.
Mesa-DB uses a separate cache directory; existing multi-file cache
remains available. Do not compare a cold new DB cache with a warm
existing multi-file cache as a performance claim. See
[Mesa cache options](https://docs.mesa3d.org/envvars.html).
This trial did not change defaults or synchronization. The subsequent
Mesa-DB default supersedes the cache-policy decision, not the measurements.

```sh
d=$(mktemp -d)
clang++ -std=c++17 -O2 -g0 tests/benchmarks/gles_shader_tuning_bench.cc \
  $(pkg-config --cflags --libs egl glesv2) -o "$d/bench"
for mode in default 1 2 0 0 2 1 default default 2 0 1; do
  EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true \
    timeout 30s "$d/bench" "$mode" || exit $?
done
for mode in true false false true true false; do
  EGL_PLATFORM=surfaceless MESA_SHADER_CACHE_DISABLE=true \
    shader_precompile="$mode" timeout 30s "$d/bench" default || exit $?
done
# Run the disk comparison only on an explicitly selected test filesystem.
python3 tests/benchmarks/gles_shader_cache_disk_trial.py "$d/bench" "$HOME/.cache"
```

For separate, matched gameplay trials on the current machine, use
the existing native Mesa settings (OpenGL selected in Ayaz).
Use a new private test directory for both profiles and warm each
profile before recording the comparison. Repeat the same scene and
graphics settings.

```sh
cache=$(mktemp -d "$HOME/.cache/ayaz-cache-ab.XXXXXX")
# Run once to populate each backend, then repeat with distinct trace names.
MESA_SHADER_CACHE_DIR="$cache" MESA_DISK_CACHE_DATABASE=0 \
  MESA_DISK_CACHE_MULTI_FILE=1 MESA_DISK_CACHE_SINGLE_FILE=0 \
  MOCKTAIL_FRAMES_ONLY=1 ./build/mocktail --play --profile gl-tsb-cache-multi.json
MESA_SHADER_CACHE_DIR="$cache" MESA_DISK_CACHE_DATABASE=1 \
  MESA_DISK_CACHE_MULTI_FILE=0 MESA_DISK_CACHE_SINGLE_FILE=0 \
  MOCKTAIL_FRAMES_ONLY=1 ./build/mocktail --play --profile gl-tsb-cache-db.json
```

Local original evidence: directory named by
`/tmp/ayaz-shader-tuning-path` (threads.log, precompile.log, disk.log).
Full native suite, gameplay A/B and independent review remain outstanding.

### Default Mesa-DB for native desktop GLES

Refs [#82](https://github.com/Orvii/ayaz/issues/82) and
[#85](https://github.com/Orvii/ayaz/issues/85). Following the
rotational-cache trial and the user's explicit policy selection,
native desktop OpenGL now selects the Mesa-DB cache before graphics
initialization, unless the caller has selected a cache backend.
The [Mesa environment documentation](https://docs.mesa3d.org/envvars.html)
describes the database and multi-file selectors and their separate
cache directories. Explicit selectors (including zero values),
Fossilize read-only settings, cache disable, cache directory and size
are preserved. VR, ANGLE, explicit EGL/GLES library injection and direct Vulkan retain
their prior policy.
No existing cache is deleted, migrated or copied. No fence or shader
execution semantics change.

The 27 December 2026 first Mesa-DB gameplay capture on Pentium
G3260 / Haswell GT1, Mesa 26.3.3 GLES 3.2, Arch Linux, had 7193
intervals in 189.553 s; in the 60–160 s window the previous detailed
multi-file run and new detailed DB run had FPS 41.333 / 46.182,
P50 23.959 / 19.965 ms, P95 34.982 / 35.374 ms and P99
45.945 / 60.821 ms. These unmatched scenes and cold/warm cache
states are not a causal speedup claim. The earlier isolated
rotational-cache trial above remains the controlled evidence;
the absolute floor is unknown. A matched warm-cache frames-only
gameplay comparison and independent review remain required.

To retain the old multi-file behavior:

```sh
MESA_DISK_CACHE_MULTI_FILE=1 MOCKTAIL_FRAMES_ONLY=1 \
  ./build/mocktail --play --profile gl-tsb-cache-multi.json
```

Seven new fork-isolated policy tests passed on 27 December 2026
with Clang 23.1.7 O2/g0, LLD and the existing Release runtime
archive. Existing test sources are unchanged.


### Review corrections and split

The maintainer reviewed 50c5b7e against 951ad7b and reported green
repository contracts, native x86_64 VR ON/OFF and aarch64 VR ON CI.
That is historical evidence for that head, not the split revisions.
The reported CTest 2166 failure remains tracked in #86; no test was removed.

The overlay now treats a storage-query mismatch as a reason to use
TexImage2D on changed revisions, not to discard the uploaded layer.
A targeted SDL offscreen GLES test injects a failed query while forwarding
real texture uploads, checks pixels, counts uploads across cached and new
revisions, and verifies reuse can resume after a successful query.
Explicit EGL/GLES library injection is conservatively excluded from the
new native context, guest-symbol, pump and cache defaults; paths do not
prove that a library is Mesa rather than ANGLE.

The release-context fixture wraps SDL calls and invokes the actual
attribute callback to check installation, clearing, verification, destruction
and fallback; it also checks version retry and explicit library exclusion.
It requires no GPU. The slow-call fixture uses an injected clock with a
real Chrome trace writer; 999999 ns emits no event, 1000000 ns and
2000000 ns emit shader and sync events, with no payload. Clock reversal
and a null writer do not emit. No wall-clock scheduling assumption is used.

27 December 2026, Pentium G3260 / Arch Linux, Clang 23.1.7 C++17 O2/g0,
GTest 1.18.0: 14 context-policy/release tests, 6 upload/slow-call tests,
9 overlay rendering/fallback tests and 8 Mesa cache policy tests passed.
Historical CI: https://github.com/Orvii/ayaz/actions/runs/52124250550. The overlay run used SDL
offscreen, EGL surfaceless, with software forcing unset; actual renderer
was not independently captured for this run. These are targeted correctness
tests, not new performance measurements. Full CI and independent review
of the split revisions remain required.
