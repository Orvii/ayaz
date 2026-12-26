# Ayaz per-frame host fast paths

> Historical benchmark numbers below refer to the original PR before native upstream integration. They are not measurements of the combined branch. See [integration notes](native-perf-integration.md).

Base: 89567bf (PR #17 merged). Independent of graphics PR #19.
No guest payload, client flags, anti-cheat, authentication, integrity,
rendering rules or synchronization guarantees are changed.

## Changes

- Local JNI reference frames store up to eight distinct handles inline.
  Duplicate counts and overflow map semantics are preserved. Small frame
  release batches reuse the existing global state lock, whereas large
  frames do not add a new outer lock. Nested state guards skip redundant
  recursive mutex operations without removing ownership synchronization.
- Pseudo-object fields use compact small maps and promote to hash maps
  above eight entries. Identical object-field assignments do not repeat
  retain/release. Encoded slot metadata distinguishes singleton/class
  handles without extra hash lookups; external arrays use the old path.
- Immutable method and field name interning no longer uses the ownership
  mutex. Method cache keys are stable name/signature views, with a bounded
  positive thread-local cache. Getter fallback names are computed once.
- Vulkan command and queue dispatch use four positive entries per thread.
  Command buffer changes invalidate the command generation only; device
  changes invalidate all generations. New bindings cannot invalidate
  existing positive entries. Removal/rebind invalidates affected caches.
  No driver calls, barriers, fences or waits are omitted.
- Optional Gamescope 540p FSR/Linear, 720p Linear, 900p Linear and independent
  texture quality preferences. Native and profile-default options remain
  the defaults. See host-performance.md for CLI and quality tradeoffs.

## Paired Release microbenchmarks

Ryzen 5 5600 / RX 6600. Seven alternating baseline/candidate runs of the
existing JNI synthetic session benchmark, 20,000 frames and five repeats
per process, identical GCC -O3 -DNDEBUG -std=c++17 flags.

| In-game synthetic workload | Base | Candidate | Reduction |
|---|---:|---:|---:|
| Session wall time (us) | 56754 | 51046 | 10.1% |
| Session CPU (us) | 84933 | 77526 | 8.7% |
| Heap allocations | 949538 | 564694 | 40.5% |
| Allocated KiB | 81041 | 38114 | 53.0% |
| Frame JNI P50 (ns) | 2070 | 1810 | 12.6% |
| Frame JNI P99 (ns) | 6040 | 4980 | 17.5% |
| Session RSS (KiB) | 4948 | 4972 | -0.5% |

Separate menu workload: CPU 80498 -> 70171 us (12.8% reduction);
allocation count 710729 -> 414379 (41.7% reduction).

Dispatch-cache synthetic registry benchmark (seven paired rounds,
2 million calls per round, with real mutex and map lookups on misses):

| Rotating handles | One entry (ns) | Four entries (ns) |
|---|---:|---:|
| 1 | 1.40 | 1.38 |
| 2 | 7.99 | 1.41 |
| 4 | 7.91 | 1.76 |
| 8 | 7.86 | 8.03 |

This benchmark isolates cache capacity, not the complete Vulkan adapter
or GPU. Eight rotating handles are slightly slower; the cache remains
small to limit TLS storage. Neither microbenchmark establishes actual
gameplay FPS. The existing older present-thread recording shows most time
unattributed to host categories; no inference about guest CPU or GPU time
can be made from that residual.

## Reproduce

Build baseline and candidate in separate worktrees with the same flags.
For the JNI benchmark:

    cmake --build build --target jnivm_session_benchmark
    build/jnivm_session_benchmark --profile ingame --frames 20000 --repeat 5

For the dispatch-cache comparison:

    g++ -std=c++17 -O3 -pthread tests/perf/dispatch_cache_benchmark.cc -o /tmp/dispatch-bench
    /tmp/dispatch-bench

Alternate runs on an idle machine. Real-game comparisons should keep
resolution, quality, scene, FPS cap, driver, and client build equal;
test lower-resolution modes separately.

## Validation

- Full local Release build and CTest: 2868 passed, 0 failed, 20 skipped,
  9 disabled manual benchmark entries (2897 total).
- 13 JNI field tests under ASan/UBSan, with leak checks disabled for process-lifetime metadata.
- 34 Rust launcher tests, rustfmt and Clippy.
- Turkish and English Qt offscreen preview and profile validation.
- Gamescope 540p Linear and FSR each completed a 60-frame headless vkcube
  smoke test on RX 6600; first run was blocked by an existing LSFG layer
  with a missing shader DLL. DISABLE_LSFGVK=1 was scoped to the two
  successful test commands only. No system configuration or game was changed.
- Actual old hardware and live-game FPS remain unverified. Full JNI lock
  sharding, affinity changes and PGO are not enabled without further
  profiling and lifetime validation.
