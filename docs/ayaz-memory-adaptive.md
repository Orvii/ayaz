# Ayaz host memory and texture improvements

> The implementation and measurements below describe the historical PR, before synchronous-only CPU preparation. The async dispatcher and its retained batch cache have since been removed. The opt-in worker-pressure sample now runs at most once per second during synchronous preparation.

> Historical benchmark numbers below refer to the original PR before native upstream integration. They are not measurements of the combined branch. See [integration notes](native-perf-integration.md).

Base: `89567bf` (main after PR #17). Changes are confined to host
Vulkan/CPU texture processing, diagnostics, and tests. No Roblox payload,
authentication, integrity/anti-cheat code, game rules, or graphics quality
settings are changed. An unofficial compatibility layer cannot promise
account safety.

## Implementation

- Staging blocks reuse released interior intervals, split holes and merge
  adjacent ranges, including tail reclamation. Existing command-buffer
  retirement and decode-ticket waits remain the only release mechanism.
  Empty releases and releases that cannot create a fully idle block avoid
  the old idle-list scan. Devices with known VRAM <= 2 GiB retain at most
  two standard block sizes of idle staging instead of four.
- Descriptor updates use eight inline writes and 32 inline image infos;
  larger updates fall back to independent heap storage. Unmodified inputs
  still pass directly to the host; stack storage is safe across concurrent
  and reentrant calls. Small descriptor templates use a 256-byte aligned
  scratch buffer. Same-level emit runs avoid redundant partition copies.
- Spare asynchronous decode batches have a 32 MiB total scratch retention
  limit (and still at most eight batches); active work is not capped.
- ETC2 RGB selects SSSE3 only on supporting CPUs; mapped-memory streaming
  loads select SSE4.1 only on supporting CPUs. The baseline x86-64 build
  requires neither feature. AVX2 alpha dispatch remains optional.
- R11/RG11 interior blocks use fixed selector shifts and packed row writes;
  edge handling is unchanged. All seven decoder formats compare bit-exact
  against the previous revision, including forced baseline paths.
- Vulkan 1.0 compute shaders pack ETC1/EAC modifier tables, load each EAC
  block's two words once, and extract signed modifier bytes locally. No
  approximation or change to the existing BC encode quality policy.
- Experimental `AYAZ_ADAPTIVE_TEXTURE_WORKERS=1` samples Linux system CPU
  PSI on the async dispatcher at most once per second. Two samples at or
  above 25% reduce the topology-capped worker count by one; three at or below
  8% recover one. Missing data restores the usual cap. Explicit numeric
  `AYAZ_TEXTURE_WORKERS` overrides are respected. Off by default until
  controlled gameplay A/B data exists.

## Reproducing the measurements

On an idle host with the same compiler and driver, build the base and
candidate in separate worktrees using Release configuration. Run alternating
pairs of the same commands (not in parallel).

    scripts/ayaz_core_benchmark.sh 89567bf /tmp/ayaz-core-ab
    build/tests/vulkan_etc2_emulation_test --gtest_also_run_disabled_tests --gtest_filter='*BenchmarkMultiDescriptorWrites:*BenchmarkStagingFragmentation'
    build/tests/etc2_gpu_decoder_test --gtest_also_run_disabled_tests --gtest_filter='*BenchmarkDecodeFormats'
    build/tests/etc2_gpu_transcode_test --gtest_also_run_disabled_tests --gtest_filter='*BenchmarkStages'

For a baseline Vulkan benchmark, copy the newly added **disabled benchmark
tests only** into the base's test sources; keep its implementation unchanged.
The GPU decode benchmark uses actual GPU timestamps and host-visible
storage buffers. It is not a rendering FPS benchmark.

Forced baseline paths:

    AYAZ_ETC2_BASELINE_RGB=1 AYAZ_ETC2_SCALAR_ALPHA=1 build/tests/etc2_decoder_test
    AYAZ_ETC2_BASELINE_COPY=1 build/tests/vulkan_etc2_emulation_test

Shader generation and validation:

    scripts/gen-etc2-shaders.sh --check

## Local measurements (Ryzen 5 5600 / Radeon RX 6600, RADV)

Measurements use alternating paired runs, identical inputs, Release flags.
CPU per-format medians: 21 measured iterations per process, five pairs.
GPU per-format medians: 21 timestamp measurements per process, five pairs.
Descriptor benchmark: seven pairs. Staging fixture has one live half-block
across 10,000 short-lived uploads.

| Workload | Base | Candidate | Reduction |
|---|---:|---:|---:|
| Descriptor 4x4 rewrite (ns) | 100.6 | 63.5 | 36.9% |
| Staging pinned-half buffers | 2 | 1 | 50% |
| CPU R11 signed 512px (us) | 299.559 | 254.348 | 15.1% |
| CPU RG11 signed 512px (us) | 499.418 | 406.248 | 18.7% |
| CPU RG11 unsigned 1024px (us) | 1846.900 | 1591.562 | 13.8% |
| GPU RGB 1024px decode (us) | 519.24 | 517.12 | 0.4% |
| GPU RGBA 1024px decode (us) | 579.52 | 577.44 | 0.4% |
| GPU R11 1024px decode (us) | 211.64 | 214.68 | -1.4% |
| GPU RG11 1024px decode (us) | 1302.16 | 667.88 | 48.7% |
| GPU RG11 signed 1024px decode (us) | 1195.00 | 667.80 | 44.1% |
| GPU normal 256px transcode (us) | 3004.2 | 2878.4 | 4.2% |
| GPU fast 256px transcode (us) | 1986.7 | 1858.6 | 6.4% |

Small differences can be noise; not every workload improves. Host-only tests
do not establish account safety, game FPS or gameplay stability. Disk texture
caching, moving guest work onto different Vulkan queues, and full JNI lock
sharding are intentionally outside this change because they require distinct
lifetime/compatibility validation. Existing shader caches in the driver are
not replaced.

## Validation

- Release build and CTest: 2,867 passed, zero failed, 20 skipped and 12
  disabled benchmark entries. Two additional CTest fallback suites pass.
  The Turkish-locale packaging fixture requires LC_ALL=C on this host;
  a verified zip executable was extracted into a temporary test directory
  for the archive fixture. No system package installation was necessary.
- Forced baseline RGB/alpha and mapped-memory copy suites pass; topology
  and bit-exact tests pass with single-CPU affinity. This simulates reduced
  resources, not an actual legacy CPU.
- ASan/UBSan: 24 decoder tests pass in each of native and forced-baseline
  modes (leak detection disabled for the intentionally retained worker pool).
- Seven-format differential SHA-256 matches base and both dispatch paths:
  `41b24bfdb80ced0a814bf7836be4cf50a83ec7b5879f427b01c64e3fa2f89c23`.
- Generated shader reproducibility check and Vulkan 1.0 SPIR-V validation pass.
- The GPU R11 microbenchmark is about 1.4% slower on this driver; RGB/RGBA
  are effectively unchanged. No claim is made for overall gameplay FPS.
