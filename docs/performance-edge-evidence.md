# Ayaz performance edge evidence

Source audit: `0b0adfa`, with the merged session-I/O behavior checked on
`6d5878a`. The fixture tests exercise evidence handling only. No
game was launched, and no client, host, driver, or embedded code was changed.

## #3 — Worker preset: policy and runtime are separate gates

[Issue #3](https://github.com/Orvii/ayaz/issues/3).
[`config/mocktail.example.yaml:147`](../config/mocktail.example.yaml#L147)
selects throughput. [`performance_policy.cc:225–237`](../src/runtime/performance_policy.cc#L225-L237)
computes a thread-limit setting; [`performance_policy_test.cc:263`](../tests/performance_policy_test.cc#L263)
asserts the emitted value, not the number of workers. The four throughput
entries in that block are absent from Roblox's [published local Fast Flag
allowlist announcement](https://devforum.roblox.com/t/allowlist-for-local-client-configuration-via-fast-flags/3966569).
The published list is changeable and does not establish behavior or permission
for this client/build. Do not run a throughput comparison unless Roblox has a
documented, applicable supported path for the settings under test. The baseline
must also use a supported configuration; `auto` by itself is not a compliance
claim because the same function can still emit desktop settings or render-worker
settings depending on configuration.

1. Under a separately authorized, supported baseline, sample the exact
   `RBX Worker` name from `/proc/<pid>/task/*/comm` locally at fixed times after
   warmup and during steady gameplay. Handle exited tasks as sample loss and
   do not treat a disappearing process as zero workers. Keep only counts and
   relative sample windows, never PIDs or other thread labels. No process
   observation is required for the offline fixture.
2. Only if an applicable supported worker control is confirmed, hold client and
   launcher build, scene, permitted CPU availability, workload, window, FPS
   target, and render settings fixed. Counterbalance matched baseline/control
   pairs; report configured scheduler limit separately from observed count
   range and variation. A limit need not equal the number spawned under every
   workload. An unchanged count under one workload does not prove the setting
   is ignored; a startup message does not prove it is honored. Keep topology
   pinning (#8) out of this comparison.
3. If the platform offers no approved path, report the runtime comparison as
   blocked and consider a separate review of whether to remove or simplify the
   unsupported preset. The checker deliberately accepts only synthetic worker
   comparisons; live worker records are baseline-only.

## #4 — RX 560: prove the routes before comparing frames

[Issue #4](https://github.com/Orvii/ayaz/issues/4).
[`vulkan_etc2_emulation.cc:4213–4231`](../src/graphics/vulkan_etc2_emulation.cc#L4213-L4231)
selects Ayaz emulation based on the **host** ETC2 feature; the
[adapter feature wrapper](../src/graphics/bionic_vulkan_loader_adapter.cc#L3827-L3847)
can advertise the feature to the guest itself. Its affirmative guest query is
not proof of Mesa handling. [`runtime_config_file.cc:593–666`](../src/runtime/runtime_config_file.cc#L593-L666)
maps saved texture settings and presets to preferences. Critically, the
[adapter](../src/graphics/bionic_vulkan_loader_adapter.cc#L2735-L2742) passes a
low-memory BC fallback when BC is supported but not preferred. An unset feature
or a preferred flag is not route evidence, and `texture_compression: false`
does not guarantee an uncompressed run throughout.

| Arm | Required evidence on the selected physical device and in the measured window |
| --- | --- |
| A — Ayaz BC-preferred | Host `textureCompressionETC2=false`; Ayaz registration and positive ETC2 use; BC preferred and BC backing images observed. Report their fraction: not every image necessarily transcodes. |
| B — Ayaz decoded | Host feature false; Ayaz registration and positive ETC2 use; BC not preferred; full observed format coverage with zero BC backing images. If emergency BC appears, invalidate B as a pure decoded comparison (or report it separately as mixed). |
| C — Mesa | RX 560/RADV with the issue's documented `vk_require_etc2=true`, scoped only to the authorized trial; host feature true under that driver context; confirm the application actually used ETC2/EAC via the host, not another format. Confirm no Ayaz emulation on that device. A missing startup line by itself is not proof. |

Identify the same physical device, driver/ICD, and process settings in the host
query and trial; do not use a system-wide override. The [RADV feature code](https://gitlab.freedesktop.org/mesa/mesa/-/blob/main/src/amd/vulkan/radv_physical_device.c)
can report ETC2 via emulation as well as hardware; verify the actual RX 560
driver build, rather than treating the feature bit as native support. The [Ayaz registration
message](../src/graphics/vulkan_etc2_emulation.cc#L4394-L4398) is useful for A/B,
but the [encoder message](../src/graphics/vulkan_etc2_emulation.cc#L6275-L6292)
reports eligibility, not actual allocation. The [BC telemetry
counters](../src/runtime/developer_telemetry.cc#L520-L532) are corroboration,
not a source of complete per-image format coverage: the underlying counts are
[published with batched encoder-stat logs](../src/graphics/vulkan_etc2_emulation.cc#L153-L215),
use estimated costs, and can trail events. A zero delta is not proof of no BC.
Use independently observed guest ETC2 image / host backing-format counts over
the measurement window if available, otherwise mark B UNVERIFIED. The checker
does not collect them or prove that the supplied observations are correct.

Record driver/client/launcher builds, cache state, effective profile, GPU decode
policy, encode budget and upscale settings, scene, display mode, VSync, resolution,
power and original graphics quality. Match these across A/B as far as the routes
permit. Compare three pairs in counterbalanced four-run blocks (ABBA/ACCA/BCCB)
and repeat blocks rather than pooling frames as independent trials. Record
loading separately; exclude the same 10–20 s warmup from the steady window.
Report per-run FPS, slowest-1% FPS (reciprocal of mean of slowest 1% frame
times), P95/P99 frame times, hitch rate, CPU/GPU utilization and VRAM from a
comparable host source; Ayaz's own ETC2 byte estimates do not cover Mesa's arm.
Flag capped, thermally throttled, route-ambiguous, and failed runs. Cite the
[benchmark guide](BENCHMARKING.md) and [#5](https://github.com/Orvii/ayaz/issues/5)
for run-to-run variance and meaningful difference, and defer the #6 hardware
recommendation until the matched data exists.

## #14 — Android hints and physical refresh

[Issue #14](https://github.com/Orvii/ayaz/issues/14).
No `PerformanceHintManager`, `APerformanceHint`, `AThermal`, or `GameManager`
implementation was found in the reviewed source. The `power` service returns
a [PowerManager singleton](../src/jnivm/jnivm.cc#L1888-L1912); that is not thermal
support. The fixed `60` is an [integer fallback](../src/jnivm/jnivm.cc#L373-L375).
[`CallFloatMethod` dispatch](../src/jnivm/jnivm.cc#L4102-L4127) instead uses getter
fields and can return an unhandled zero; the [A and V variants](../src/jnivm/jnivm.cc#L6487-L6501)
use the same float lookup. Verify the actual receiver and signature (including
`android/view/Display.getRefreshRate()F`) rather than assuming the integer
fallback is the client-observed result.

1. In a separate authorized diagnostics session, distinguish class and method
   lookups from actual calls, and successful dispatch from unhandled calls. The
   [`GetMethodID` traces](../src/jnivm/jnivm.cc#L5965-L5987) establish lookup only.
   Record build, known sampled scenarios (startup/join/steady/rejoin), phase,
   allowlisted class/method/signature, direction, disposition and call count.
   Only count known ADPF, thermal, game-mode and display APIs; do not retain raw
   JNI traces, pointers, string arguments or account data. Distinguish “not seen
   in sampled phases” from “never called.” JNI alone does not rule out direct
   native API use. Do not implement an ADPF bridge before use and meaningful host
   semantics are verified.
2. Reuse the real current/supported SDL refresh data shared with #1, not
   [`GetDisplayRefreshCapabilities`](../src/window/window.cc#L1818-L1839)
   unconditionally: it can deliberately advertise `240 Hz` to the engine under
   unthrottled presentation. The [native callback](../src/legacy/legacy_runtime.cc#L4222-L4251)
   is separate from the JNI getter. Specify invalid/no-display fallback explicitly,
   and coordinate in-session window/display-change behavior with #1. Test the
   identified class and signature through direct/V/A calls, unrelated lookalike
   methods, invalid data, fractional 59.94 Hz, 60/120/144 Hz, display switches
   and unthrottled mode (physical value stays physical). The existing
   [normalization tests](../tests/display_refresh_capabilities_test.cc) are
   useful precedent but do not exercise the JNI call or client pacing.

## #28 / PR #34 / PR #39 — Haswell: initial hang vs recovery

[Issue #28](https://github.com/Orvii/ayaz/issues/28).
[#34](https://github.com/Orvii/ayaz/pull/34) defaults the 60 matched Haswell IDs
to CPU ETC2 decode and preserves the 75-ID BC guard, with local policy and RADV
regressions; that is not actual Haswell validation. Historical reporter runs
with [fallback active](https://github.com/Orvii/ayaz/issues/28#issuecomment-8103007182)
also reported a kernel hang/reset, so CPU fallback is a
compatibility trial, not a demonstrated root-cause fix. Follow #34's existing
matched hardware protocol (previous build vs exact current candidate, verified
embedded identity, decode override unset, same scene/settings, join/steady/rejoin,
verify actual CPU/BC/upscale route, and compare hang/reset outcomes). Do not
reproduce a known damaging arm unnecessarily.

[#39](https://github.com/Orvii/ayaz/pull/39) invalidates a lost kept device and
its swapchains when error handling is reached. [Correctly identified #39-only
hardware trial](https://github.com/Orvii/ayaz/pull/39#issuecomment-8103620036):
kernel hang/reset, no new presents, render blocked in a host DRM wait, and no
returned device-loss error/invalidation. It therefore neither tests nor
disproves the returned-error recovery. Keep the GPU owner's blocked-call
diagnostics separate; do not duplicate #39 fault injection. Acceptance still
needs route/run identity and a sanitized monotonic sequence of wait start,
kernel event, call return (or still blocked), retirement/no reuse, and fresh
device/rejoin outcome if recovery is reached. Keep #28 open. Physical hardware
and XR acceptance remain unverified here.

## #35 / PR #41 — Log sink backpressure vs gameplay timing

[Issue #35](https://github.com/Orvii/ayaz/issues/35).
Before [#41](https://github.com/Orvii/ayaz/pull/41), the tee wrote to disk on
its drain path. The merged change (`775e362`) separates disk writes, bounds the
queue, and tests blocked sinks, overflow, and pressure deltas. See the
[session-I/O policy and benchmark](session-io.md). In its synthetic 200 ms sink
test, the 1 MiB producer went from ~200 ms to 0.51–0.64 ms without loss; the
8 MiB producer dropped 6 MiB. That verifies a throughput tradeoff,
not a #33 gameplay fix. Review normal/no-pressure and naturally pressured
matched runs on the same Haswell host with an exact base/candidate build and
identical route, logging, workload and timing settings. Align monotonic
frame gaps with producer time, PSI I/O deltas, swap/fault deltas, queue peak,
loss markers, collector CPU, crash-tail and teardown; compare distributions
and report a no-pressure control. Avoid creating pressure system-wide and
exclude GPU hangs from I/O attribution. A telemetry flush/join can still wait
on a stuck filesystem; do not claim that #41 bounds all writes or shutdown.
No duplicate writer changes or tests are included here.

## Offline checker

From the repository root:

```sh
python3 -B -m unittest discover -s tests -p check_performance_edge_fixture_test.py -v
python3 -B scripts/check_performance_edge_fixture.py sanitized-record.json
```

The tool reads one small JSON file (64 KiB max), with exact keys and bounded
nonnegative integer counts. It ignores no unexpected keys and never emits
paths, arbitrary field names or text from the file. Exit codes: `0` = consistent
route or accepted synthetic worker fixture; `1` = baseline-only or unverified
route; `2` = malformed record. There is no game/proc access, GPU call, log import,
upload, or policy modification. Example synthetic worker input:

```json
{"kind":"workers","synthetic":true,"baseline":[4,5],"comparison":[6,7],"target":7}
```

For a live baseline-only record, set `synthetic` to `false` and `comparison`
and `target` to `null`. In a synthetic fixture, `target` is simply an integer
for demonstrating exact count matches, not a recommended runtime value.

For ETC2, the top-level keys are `kind` (`"etc2"`), `synthetic` (boolean) and
`runs` (exactly four entries in counterbalanced order). Example individual
synthetic B run (use the appropriate semantics for each arm):

```json
{"arm":"B","host_etc2":false,"ayaz_emulated":true,"etc2_images":100,"bc_preferred":false,"bc_allocs":0}
```

`etc2_images` counts distinct, positively observed guest ETC2/EAC-backed images
used in the window, and `bc_allocs` counts the subset observed with BC backing
through the Ayaz path. Set `bc_allocs` to `null` when complete coverage is
unknown; C always uses `null` for both BC fields. Supply `ayaz_emulated=false`
only with independent positive evidence for the host route. A route-consistent
record is a preflight check, not performance evidence or hardware acceptance.
