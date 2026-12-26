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
The base #23 CI still has failures; do not merge this draft until the
base blockers, complete CI, integrated validation and required independent
reviewers are resolved.
