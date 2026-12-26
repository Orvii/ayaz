# Native performance integration (draft)

Base: #23, commit `18c9ea850f5e4056a1e5eaec5649978bb990e8b9`. The
original #19, #20, #24 and #25 branches remain available. This stacked
integration does not change the upstream branch or main.

- #19: preserve asynchronous upstream staging creation and delayed trim;
  reuse retired holes, with a smaller idle budget on low-VRAM hardware.
  Regenerate the merged shader sources rather than choosing one generated header.
- #20: retain upstream's 16-slot handle-to-device cache and reentrant dispatch.
  Port inline JNI frames/fields and method cache changes, retaining upstream
  pthread-key detach lifetime handling. The older independent dispatch-cache
  implementation is superseded, not layered on top.
- #24: retain upstream VR present/barrier handling and sample the outer
  JNI state guard. Native local telemetry is an explicit saved opt-in, default
  off. The old launcher-specific one-shot checkbox is not present.
- #25: request Wave32 only for the own ETC2 decoder on a supported desktop
  device; preserve nested callers, XR-owned creation and asynchronous encoder
  setup. Keep normal pipeline fallback and key the parked decoder policy.

Native settings expose texture quality, adaptive workers, Wave32 and local
telemetry. Gamescope host-side scaling presets, measurement history and
Discord A/B report UI require a separate native launcher migration. The
original PRs contain those historical implementations; they have not been
silently marked complete.

## Evidence

On 2026-12-26, Ryzen 5 5600 / RX 6600 RADV, Mesa 26.3.3-arch3.1, GCC
16.2.1, Release build, VR disabled: 379 enabled tests passed across
10 selected native binaries (CPU/GPU decoder, GPU transcode/emulation,
staging, JNI, dispatch, telemetry and Wave32); 14 manual workloads were
disabled. The real Vulkan Wave32-vs-CPU format test passed.
Three offline telemetry summary tests passed. The generated shader check
passed. These results do not establish game FPS or full CI success.
These initial checks were made before the later #23 fixes. Do not merge
this draft until the current base, complete CI, integrated validation and
required independent reviews are resolved.

### Integrated configuration checks

On the initial integration snapshot, all 80 runtime config tests passed, including the retired texture-upscale
compatibility case and the bootstrap/example consistency case. The native
settings suite passed 77/79 tests, including the new Ayaz control mapping
test; the two failures also occurred in the earlier #23 CI
(`TheCustomizeSectionHoldsAppearanceAndFiles` and
`TheLastPageIsAboutWithNightcapsOwnUpdates`). No existing test was disabled
or weakened to make the stack pass.

### Matched microbenchmarks

Same machine and compiler as above; four alternating baseline/candidate
process pairs, identical C++17 -O3 -DNDEBUG flags. Baseline is #23
(`18c9ea8`); the CPU decoder and JNI sources are unchanged from the
earlier `c7e68c5` snapshot. JNI synthetic session: 20,000 frames, five
repetitions per process. CPU decoder: 1024x1024 textures, 21 measured
iterations after four warmups per process. Medians across the four pairs:

| Metric | #23 | Integration | Change |
| --- | ---: | ---: | ---: |
| JNI session CPU (us) | 87,104 | 81,956.5 | -5.91% |
| JNI session wall (us) | 59,937.5 | 56,008 | -6.56% |
| JNI allocation count | 949,539 | 564,695 | -40.53% |
| JNI allocated KiB | 81,041 | 38,114 | -52.97% |
| JNI frame p99 (ns) | 6,935 | 6,460 | -6.85% |
| ETC2 RGB8 decode (us) | 1,424.39 | 1,440.76 | +1.15% |
| ETC2 RGBA8 decode (us) | 1,867.95 | 1,873.36 | +0.29% |
| EAC R11 decode (us) | 1,108.10 | 1,007.49 | -9.08% |
| EAC signed R11 decode (us) | 1,200.07 | 1,024.02 | -14.67% |
| EAC RG11 decode (us) | 1,884.28 | 1,467.01 | -22.15% |
| EAC signed RG11 decode (us) | 2,082.58 | 1,687.80 | -18.96% |

These are narrow synthetic workloads, not frame-rate predictions. RGB8
and RGBA8 have small measured slowdowns; do not characterize every format
as faster. No significance estimate is claimed. All seven decoded format
outputs, including RGB8A1, matched the baseline and scalar fallback
byte-for-byte (SHA-256 `41b24bfdb80ced0a814bf7836be4cf50a83ec7b5879f427b01c64e3fa2f89c23`).


### Synchronization with #23 after the shared CI merge

On 2026-12-26 the stack was synchronized to #23 commit
`62f23165a9854a345c4ffcc0de7a505bb55306c0`, including #27's shared
Docker CI environment. The previously rebased stack `ab37f1b` failed
all three native build jobs because both branches defined the same
`small_texture_upscale` accessor/member and environment mapping/export.
The duplicate integration definitions were removed; the upstream
single implementation retains unset defaults, profile budgets, and
environment override precedence. The native opt-in controls remain.

On the same Linux x86_64 host with GCC 16.2.1, Release, VR OFF,
the runtime configuration suite passed **82/82** and the settings
model suite passed **79/79**, including both upstream effective-profile
regressions and the integration opt-in checks. Four shared CI launcher
Python tests also passed. No existing test assertion was modified in
this synchronization. The graphics and JNI source trees match the
previously benchmarked integration snapshot. Those historical measurements
were not rerun for this config-only fix. Full shared-container CI, real
gameplay and platform/VR validation remain separate gates.
