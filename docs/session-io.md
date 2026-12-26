# Session I/O: policy and synthetic measurements (#35)

The tee preserves pipe-read order, not a global chronology across stdout and
stderr. Its terminal and disk queues are independent. Disk payload is capped
at 2 MiB queued plus one in-flight 64 KiB batch. Partial batches can reserve
more memory: at most 68 queued 64 KiB reservations plus the in-flight batch,
marker and container overhead. Drop newest chunks, reserving the final 128 KiB
and four batch slots for stderr or chunks containing `stall`, `Error`, `[FATAL]`
or `[crash]`. This is a heuristic, not a line parser. Adjacent losses share a
byte-count marker at their original position. Disk failure, timeout and overflow
also trigger a best-effort terminal summary at EOF. A blocked or saturated
terminal can miss this warning; no finite buffer guarantees lossless capture.

The disk worker samples system I/O PSI at most once per second when handling
ordinary output. At `some avg10 >= 5%`, wait up to 75 ms instead of 10 ms
for batching; backlog, priority chunks or EOF bypass the delay. The worker
owns write, final fsync and close. After EOF the tee allows 1.6 s for disk
and up to 1.75 s total including terminal drain. The parent still signals the
child at two seconds and after 100 ms grace delegates a late wait to a reaper
thread. These are scheduling budgets, not hard real-time guarantees.

Opt-in local telemetry extends a report window under the same PSI threshold,
rechecking at 250 ms for at most one second, never delaying the final report.
Existing bounded frame counters continue collecting; no backlog of JSON objects.
`io_pressure` adds `monotonic_ns` and `_total`/`_delta` fields for `some_us`,
`full_us`, `swap_in_pages`, `swap_out_pages`, `major_faults`. These are host
counters, not attribution to the game. Missing/reset deltas are omitted. No new
render-thread calls, raw traffic or identifiers. The collector still writes
and flushes synchronously on its own thread; its existing stop/join can wait
for a stalled filesystem. Deferral bounds scheduling, not kernel I/O latency.

## Reproduction

2026-12-27 local date, Ryzen 5 5600, Linux 7.4.0-1-cachyos-bore-lto x86_64,
GCC 16.2.1, C++20 -O2, nlohmann JSON 3.12.0. Run from the project root with
`JSON_INCLUDE` pointing to the directory containing `nlohmann/json.hpp`.

```sh
set -e
mkdir -p build
g++ -std=c++20 -O2 -pthread -Iinclude tests/perf/session_disk_benchmark.cc -o build/disk-bench
for i in 1 2 3; do timeout 10 build/disk-bench; done
git show 0b0adfa8:src/runtime/developer_telemetry.cc > build/base-telemetry.cc
for mode in base new; do
  src=build/base-telemetry.cc
  if [ "$mode" = new ]; then src=src/runtime/developer_telemetry.cc; fi
  g++ -std=c++20 -O2 -pthread -Iinclude -I"$JSON_INCLUDE" -Wl,--export-dynamic \
    tests/perf/developer_telemetry_benchmark.cc "$src" -ldl -o build/$mode-bench
done
for i in 1 2 3; do
  for mode in base new; do build/$mode-bench on build/$mode-data; done
done
for f in build/base-data/*.jsonl build/new-data/*.jsonl; do
  jq -s '[map(.collector_cpu_since_previous_ns // 0) | add], [.[] | select(.type=="sample") | .frames.p99_ns]' "$f"
done
```

The disk harness compares the old synchronous `WriteAll` branch with the new
writer, not whole executables. Same 4 KiB producer writes, 32 KiB reader, pipe
sink paused for 200 ms, no terminal. Ranges across three runs, in ms:

| Input / branch | Producer wall | Longest write | EOF to join | Peak queued bytes | Dropped bytes |
|---|---:|---:|---:|---:|---:|
| 1 MiB sync | 200.318–200.359 | 200.047–200.058 | 0.086–0.106 | 0 | 0 |
| 1 MiB queued | 0.512–0.638 | 0.024–0.042 | 199.767–200.366 | 917504 | 0 |
| 8 MiB sync | 202.217–203.838 | 200.041–200.065 | 0.031–0.039 | 0 | 0 |
| 8 MiB queued | 2.091–4.170 | 0.040–0.197 | 196.545–198.724 | 1966080 | 6291456 |

The measured lossless producer floor was 0.512 ms, still paying pipe syscalls,
copies and scheduling. The pause moved into drain, not out of the end-to-end
path. The 8 MiB result trades away data. The pipe cannot model disk durability,
real fsync latency or uninterruptible sleep.

Separately, the existing synthetic 240 Hz benchmark (1440 frames, telemetry on)
reported summed collector CPU of 3.382/3.545/2.873 ms before and
3.456/3.728/3.792 ms after. This includes intervening polls but excludes startup
and the last write. First periodic window p99 frame intervals were
4.231/4.202/4.205 ms before and 4.211/4.228/4.214 ms after. Collector cost
increased in these runs; no gameplay or FPS improvement is inferred. No real
game, forced host-wide pressure or diagnosis of #33 was attempted.
