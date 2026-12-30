# ETC2 alpha decoding without AVX2

## Scope

The optional SSSE3 path decodes the eight alpha palette entries and sixteen
3-bit selectors with 128-bit integer operations and byte shuffles. It is
selected only on x86 CPUs advertising SSSE3 when AVX2 is unavailable. AVX2
keeps priority; `AYAZ_ETC2_SCALAR_ALPHA=1` retains the scalar fallback.
RGB, EAC R11/RG11, GPU decoding, quality and synchronization are unchanged.
This is a CPU decode optimization, not a Wave32 implementation or a GPU-hang
fix.

Related investigation: [#99](https://github.com/Orvii/ayaz/issues/99).
The baseline source at `a0a7cdcfd98a419ac45db7c8ceab46cef5dd50b4` is identical
to the decoder source at the measured resize branch `27da97ae`.

## Measurements

30 December 2026; Intel Pentium G3260 (two cores, SSSE3/SSE4.1, no AVX),
Arch Linux, Linux 7.3.10-zen1-1-zen, Clang 23.1.7, `-O3 -DNDEBUG -std=c++17`,
schedutil. No game ran. Background system load was not controlled (initial
load average 4.67); the run is preliminary CPU-only evidence. For each
worker cap and square RGBA8 size, five alternating baseline/candidate pairs,
five warmups and 31 samples per process. Small images are repeated to
approximately 1 Mi texels per sample, then divided by the repetition count.
Times are microseconds per image; medians are medians of the five process
medians. Output checksums match in every pair.

| Workers | Side | Baseline median | SSSE3 median | Reduction | Baseline process median range | SSSE3 process median range | Fastest SSSE3 sample |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1 | 64 | 9.623 | 7.872 | 18.20% | 9.132–18.800 | 7.783–8.758 | 7.331 |
| 1 | 256 | 182.664 | 154.766 | 15.27% | 173.155–203.652 | 150.971–219.934 | 140.658 |
| 1 | 1024 | 3032.620 | 2691.298 | 11.26% | 2826.143–7211.753 | 2391.824–4206.893 | 2326.019 |
| 2 | 64 | 9.494 | 7.641 | 19.52% | 9.070–9.674 | 7.550–7.816 | 7.300 |
| 2 | 256 | 190.769 | 157.723 | 17.32% | 172.109–246.464 | 149.235–164.861 | 146.864 |
| 2 | 1024 | 2820.138 | 2537.576 | 10.02% | 2733.336–3008.780 | 2430.493–2741.973 | 2068.802 |

The fastest observed 1024px result is 2068.802 us with two workers. The
remaining work includes RGB decoding, RGBA stores and worker scheduling.
Their relative costs were not isolated, so this is an observed lower result,
not a theoretical performance limit. No gameplay FPS or GPU stability
improvement is claimed.

## Reproduce

In the candidate checkout, set BASE to a separate checkout at the pinned
baseline revision. Build the same new benchmark against the two decoder
sources:

```sh
BASE=/path/to/baseline
clang++ -O3 -DNDEBUG -std=c++17 -pthread -I"$BASE/include" \
  -I"$BASE/src/graphics" tests/benchmarks/etc2_alpha_bench.cc \
  "$BASE/src/graphics/etc2_decoder.cc" -o /tmp/alpha-base
clang++ -O3 -DNDEBUG -std=c++17 -pthread -Iinclude -Isrc/graphics \
  tests/benchmarks/etc2_alpha_bench.cc src/graphics/etc2_decoder.cc \
  -o /tmp/alpha-candidate
for w in 1 2; do
  for pair in 1 2 3 4 5; do
    if [ $((pair % 2)) -eq 1 ]; then order="base candidate"; else
      order="candidate base"
    fi
    for variant in $order; do
      env -u AYAZ_ETC2_BASELINE_RGB -u AYAZ_ETC2_SCALAR_ALPHA \
        "/tmp/alpha-$variant" "$w"
    done
  done
done
```

The columns printed are worker cap, side, minimum, median, P95, and
checksum. Keep the CPU affinity, governor and other load identical.
The new exhaustive alpha test checks all 65,536 base/multiplier/table
combinations with odd image edges and serial/parallel output equality.

```sh
cmake --build build --target etc2_decoder_test
build/tests/etc2_decoder_test
AYAZ_ETC2_BASELINE_RGB=1 AYAZ_ETC2_SCALAR_ALPHA=1 build/tests/etc2_decoder_test
```

Direct Clang builds ran 26/26 tests in each mode. Full native CI and
independent review are outstanding. The benchmark source is standalone;
it adds no default test runtime.
