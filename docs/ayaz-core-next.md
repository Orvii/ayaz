# Ayaz host-core optimization

Base: `5ca081c` (perf/host-multicore). These changes affect only the
host compatibility layer; they do not patch the Roblox payload or alter
game rules or rendering quality.

## Changes

- Runtime-dispatched AVX2 EAC alpha, SSSE3 T/H palette lookup and SSE2
  planar decode. The alpha fallback can be forced with
  `AYAZ_ETC2_SCALAR_ALPHA=1` before starting the process.
- Bounded, reusable decode workers can service independent overlapping
  batches instead of forcing every competing caller into serial fallback.
- Vulkan submit rewrite scratch storage is reused per thread only when
  a rewrite is needed; reentrant calls have independent storage.
- Single tightly packed, already mapped HOST_CACHED CPU uploads can bypass
  the intermediate compressed-data copy. Uncached, padded, untracked and
  multi-upload sources retain the old gathering path. Deferred-read tickets
  still protect asynchronous source lifetime.
- JNI strings and arrays are constructed outside the global state lock.
  Encoded object ownership, reference counts and string flags use lazy
  pages rather than per-object hash nodes. Bulk frame release subtracts
  repeated references once. Raw external pointers retain their map.

## Local A/B results (Ryzen 5 5600, Radeon RX 6600, GCC 16.2.1)

Five alternating decoder pairs, medians across runs, identical compiler
options and inputs. The numbers are host microbenchmarks, not gameplay FPS.

| Workload | Base (us) | Candidate (us) |
|---|---:|---:|
| 64x64 x32, 1 worker | 273.95 | 214.93 |
| 512x512, 1 worker | 586.26 | 443.99 |
| 1024x1024, 1 worker | 2427.20 | 1860.09 |
| 1024x1024, 5 workers | 661.90 | 497.07 |
| 1024x1024, 6 workers | 581.61 | 440.00 |

Three alternating JNI pairs, 20,000 simulated ingame frames per run,
five repeats per process. Median CPU time 93,989 -> 87,880 us;
allocations 1,153,554 -> 949,538; P99 per-frame JNI wall time
9750 -> 7930 ns; session RSS 4964 -> 4964 KiB.
The replay is synthetic, not a measurement of the complete game engine.

An independent differential executable compared output bytes against
the old decoder across all seven ETC2/EAC formats, odd and even image
sizes, multiple seeded random inputs and both alpha dispatch paths.
The SHA-256 digests were identical.

Reproduce from the project directory:

    scripts/ayaz_core_benchmark.sh 5ca081c /tmp/ayaz-core-ab

Run on an otherwise idle host. The script compiles both revisions with
the same flags, verifies byte equivalence and writes raw paired results.

## Verification on the development host

- Native player and updater built successfully; player `--help` exited 0.
- 338 enabled focused native tests passed (9 disabled manual workloads).
- All 23 decoder tests passed with AddressSanitizer/UndefinedBehaviorSanitizer
  and separately with the scalar alpha fallback.
- Historical: all 33 tests of the since-removed Rust launcher passed;
  rustfmt and Clippy passed.
- Python suite: 126 tests, 30 skipped, no failures.

## Remaining validation

Real-game A/B frame times, gameplay stability and GPU/CPU routing policy
still need a controlled playtest. Do not infer a game FPS gain from the
decoder or JNI benchmarks. Full JNI lock sharding and adaptive GPU/CPU
routing are not enabled; compressed GPU-only images must retain their
existing Vulkan path.
