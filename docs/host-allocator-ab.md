# Host allocator A/B (issue #40)

This experiment compares the GNU/Linux host default with an existing jemalloc
in a standalone executable. It does not launch Ayaz or Roblox, change an
allocator default, install packages, or establish an improvement to frame pacing.

## Ownership audit at `0b0adfa`

| Route | Existing boundary | Implication |
| --- | --- | --- |
| Native host | Host C/C++ and loaded DSOs use their own allocation APIs; packaging distinguishes glibc and musl (`packaging/mocktail-launcher.sh`). | The measured glibc baseline is not a claim about musl, Flatpak, or every DSO. |
| Guest Bionic C imports | `include/legacy/registered_symbols.h` lists `malloc`, `calloc`, `realloc`, and `free`. `ResolveSymbolForBionic` checks symbol ownership for exact shim addresses before process `RTLD_DEFAULT` fallback (`src/legacy/legacy_runtime.cc`); `LoadLibrary` assembles synthetic exports, with SONAME-specific overrides (`src/linker/linker.cc`). | A game-wide preload could also change guest-import targets; this audit does not prove ownership for every runtime relocation. |
| Embedded payload | `include/compat/host_abi_experiment.h` preserves embedded mimalloc and orders verified Build-ID-scoped per-thread setup. `src/runtime/process_launch_policy.cc` strips inherited `MIMALLOC_*` by default and records the Vulkan startup failure when the arena reserve is disabled. | No payload patch, environment override, bootstrap change, or freeing payload allocations through a host allocator. |
| JNI bridge | `GetStringUTFChars` and `GetByteArrayElements` expose borrowed host-backed storage; the corresponding release APIs are no-ops for those routes (`src/jnivm/jnivm.cc`). Global refs have explicit JNI lifetime operations. | Borrowers must not feed those raw pointers into guest or host `free`; JNI calls must retain their ownership/lifetime contract. |
| Third-party libraries / adapters | For example, SDL arrays and clipboard text are released with `SDL_free` (`src/platform/sdl_gamepad_manager.cc`, `src/platform/sdl_text_clipboard.cc`); adapter-owned `AConfiguration` has a paired constructor/destructor API (`stubs/libandroid_stub.cc`). | Keep library-specific allocate/destroy pairs, including DSO objects and C++ `new`/`delete` variants; C API symbol agreement in the microbench proves none of those production boundaries. |
| Threads and teardown | Bionic pthread startup owns and deletes a host `ThreadStartContext` before invoking the native initializer and guest routine (`src/compat/bionic_pthread_create_runtime.cc`); the runtime also bootstraps native TLS for host-owned guest entry. Bionic TLS has separately registered key and `__cxa_thread_atexit_impl` adapters (`src/linker/linker.cc`). | A future integration would need allocator provenance and matching frees through thread exits, TLS destructors, cross-thread handoffs, join and DSO lifetime; no integration is proposed here. |

## Reproduce offline

Requires Linux/glibc, Python 3, a C++20 compiler with threads/barriers, and
optionally a **trusted, already installed** jemalloc library. Do not use any of
these flags on the game or launcher. The runner uses an isolated temporary build
and serial fresh children. It strips inherited `LD_*`, `MALLOC*`,
`GLIBC_TUNABLES` and `MIMALLOC_*` from child environments; the optional preload is
set only in the candidate benchmark child’s environment. No persistent loader
setting changes. The executable validates same-DSO ownership for all five
measured C APIs, plus `gnu_get_libc_version` or `mallctl`, and verifies the exact
candidate file. It checks alignment, calloc zeroing and realloc growth/shrink
prefixes, then reaches success only after validated cross-thread frees, draining
live buffers and joining workers.

```sh
python3 scripts/run_host_allocator_ab.py --jemalloc /usr/lib/libjemalloc.so.2 --idle-ms 12000 > /tmp/ayaz-host-ab.json
PYTHONDONTWRITEBYTECODE=1 AYAZ_TEST_JEMALLOC=/usr/lib/libjemalloc.so.2 \
  python3 -m unittest discover -v -s tests/benchmarks -p test_host_allocator_ab.py
```

Adjust the path to your installed library. A missing/unreadable path exits 77
and emits no A/B report. A non-jemalloc object, loader failure, mixed symbol
owners or failed check exits 1. `--baseline-only` is a separate one-child smoke
run, not a comparison. Without `AYAZ_TEST_JEMALLOC` the real-library regression
is skipped; the other three tests still run.

The four-worker deterministic proxy combines short-lived bridge/request-sized
objects, rotating larger payload buffers, and producer-to-neighbor frees. It
touches each page and guards the first/last bytes to avoid benchmarking an
untouched address-space reservation. At most about 112 MiB of requested
workload block bytes are live even at worst-case sizes; bookkeeping, sample
vectors, stacks and allocator overhead are separate. The child sets a 768 MiB
virtual address-space ceiling (or preserves a stricter inherited one), and the
runner caps rounds, pairs, idle time and per-child runtime. Virtual address
space is not an RSS/cgroup memory-pressure target. No swapping or pressure is
induced intentionally.

Keep raw JSON and stderr in a private directory (`umask 077`). Reports
include the local CPU mask, compiler and kernel details, and exact timestamps;
errors can include local paths. Share only reviewed aggregates, machine and
runtime classes, the count of allowed CPUs, and a coarse run date. Do not post
the raw report or stderr.

The report records alternating `AB/BA/AB` (more pairs optional), raw per-run
metrics and medians. Throughput counts requested block lifetimes in the active
phase (not individual `malloc` or `free` calls). The p50/p95/p99 sample is the
wall time of one slot replacement, including optional free, allocation and page
touch; barrier, peer free, final drain and process startup are not individually
timed. Active-phase elapsed and CPU time include synchronization. `/proc/self/`
`smaps_rollup` snapshots record RSS/PSS/swap at baseline, active-buffer retention,
after release/join and after the selected idle interval; `-1` means unavailable.
Peak RSS is the process high-water mark through the end of the active phase,
and fault counts are active-phase deltas. PSI/swap counters describe the whole
machine across each child window (including idle); they are not attributable
to the allocator. Neither this workload nor those counters measures game frame
time, true Ayaz allocation traces, storage contention effects, or GPU behavior.

## Observed result (2026-12-26 UTC)

Ryzen 5 5600, 12 CPUs in the affinity mask, CachyOS kernel
`7.4.0-1-cachyos-bore-lto`, GCC 16.2.1, four workers × 8,192 rounds,
12 s idle, three alternating pairs. All six children passed.
glibc 2.44 vs jemalloc `5.4.0-0-g7a34f18502e7b222724097cdcd499b437d189acc`
with 48 configured arenas, dirty decay 10,000 ms, muzzy decay 0 ms, and no
background thread. Values below are medians of three runs per allocator unless
specified otherwise; process memory values include non-allocator memory.

| Metric | glibc | jemalloc |
| --- | ---: | ---: |
| Million lifetimes/s, median | 37.78 | 73.58 |
| Million lifetimes/s, min–max | 37.33–39.40 | 50.14–96.47 |
| Sampled p50 / p95 / p99, ns | 50 / 240 / 1,120 | 40 / 90 / 170 |
| Active CPU time, ms | 1,711 | 927 |
| Active peak RSS, KiB | 36,688 | 73,992 |
| Baseline → live PSS, KiB | 465 → 31,622 | 9,377 → 71,129 |
| Drained → 12 s idle PSS, KiB | 3,043 → 3,012 | 26,571 → 26,604 |
| Drained → 12 s idle RSS, KiB | 7,036 → 7,100 | 30,552 → 30,616 |
| Active minor / major faults | 81,304 / 0 | 4,717 / 0 |
| Process swap at live / idle snapshots, KiB | 0 / 0 | 0 / 0 |

Jemalloc won all three throughput pairs in this proxy. Its fastest run was
96.47 M lifetimes/s, but the run-to-run range was large. This was a shared,
unpinned host, not a controlled low-memory trial: 1-minute load at child start
varied 2.25–2.99, and machine-wide CPU/memory/I/O PSI advanced over every
window, with system-wide swap-in in all windows and swap-out in four of six.
The elapsed active phases were only ~0.22–0.56 s. No frame bottleneck was
identified; higher post-drain memory (including higher startup footprint) and
uncontrolled host contention limit the interpretation. The idle samples do not
prove eventual decay or behavior under sustained memory pressure, especially
with jemalloc background threads off.

**Recommendation:** keep production defaults unchanged. The speed trade-off is
not a low-memory win in this setup. A follow-up should first measure which host
allocation paths actually dominate on representative target hardware, then
repeat this proxy on a quiet machine with a controlled CPU/memory budget.
Any production experiment should require a separate allocator-ownership audit
and native/package compatibility review before testing frame pacing.
