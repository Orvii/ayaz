# Local developer telemetry (V1)

Enable **Geliştirici günlüğü (yerel) / Developer telemetry (local)** in the
Ayaz panel, or prefix a normal local launcher mode with `dev-`:

    nightcap-perf dev-max
    nightcap-perf 'dev-perf@auto:native'
    nightcap-perf 'dev-cap-120' --dry-run

The prefix can coexist with normal frame recording, Gamescope and login
controls. It does not change graphics quality, frame cap, scheduling,
game flags, synchronization or the Roblox payload. The compatibility
(upstream Nightcap) profile cannot enable this feature. The UI checkbox
starts unchecked; importing/exporting a profile cannot enable it silently.
Native developers can set `AYAZ_DEVELOPER_TELEMETRY=1`.

## Storage and privacy

The Player creates a unique UTC timestamp/random-suffix JSON Lines file
under its runtime state directory:

    $XDG_STATE_HOME/mocktail/logs/telemetry/telemetry-YYYYMMDD-HHMMSS-XXXXXX.jsonl

The default Ayaz Flatpak location on the host is:

    ~/.var/app/io.github.Orvii.Ayaz/.local/state/mocktail/logs/telemetry/

Use the panel's **Developer logs** button to open the folder. Each capture
is capped at 16 MiB, with a size-limit footer when space permits. Old files
are not overwritten or automatically deleted; clean up old captures when
appropriate. A capture contains one complete JSON object per line, flushed
every five seconds and at native-runtime exit. Abrupt termination may lose
the last window or leave an incomplete trailing line. Missing final status
does not alone establish a crash.

The folder is owner-only (0700), files are 0600, and unsafe directories
are rejected without changing their permissions. No telemetry is sent
over the network. No guest content, account identifiers, chat, input,
URLs, credentials, environment dumps, memory contents, raw addresses,
thread names or game/server identifiers enter the structured capture.
Numeric local thread IDs, build and hardware/OS diagnostic metadata are
included. This is separate from ordinary session logs and Chrome traces,
which have their own redaction/retention policies.

## Schema and interpretation

`ayaz.telemetry.v1` records have a header, periodic samples, and a final
sample (or size-limit stop). Durations are ns unless otherwise specified.

- Frame intervals: successful/suboptimal adapter presents, measured before
  the host present call, per presenting thread. Primary is the presenter
  with the most intervals in that window. Raw primary intervals are stored
  in chronological order, rounded to microseconds. Gaps over 2 seconds
  and failed presents are counted separately and break the sequence.
  Low FPS is the reciprocal of the mean of the slowest ceil(1% or 0.1%)
  intervals, not the percentile reciprocal. The corresponding lows
  require at least 100/1000 samples. A busy thread with multiple independent
  swapchains is not guaranteed to be a single physical display stream.
- Process CPU: 100% is one fully utilized CPU. RSS, high-water RSS, swap,
  faults, context switches, read/write bytes; cumulative OS counters.
  Top eight threads use deltas for surviving (TID, start time) pairs;
  runnable wait is separate from other blocking. At most 512 tasks are
  scanned. Missing OS counters are omitted, not reported as zero.
- CPU/memory/I/O PSI avg10, system memory available/total and free swap.
- GPU: device-wide AMD/sysfs counters when available. Poll about once a
  second, report average/peak load and VRAM per card each five seconds.
  Missing hardware support is not zero utilization or proof of a CPU
  bottleneck. GPU execution timestamps are not measured by this mode.
- Host timings: Vulkan submit, acquire, fence/semaphore waits,
  descriptors, barriers, buffer-to-image upload: one sample per 64 calls
  per thread/category. JNI lock and state hold: one per 128 guards,
  with lock and hold reported separately. Present, CPU decode and
  pipeline/shader/cache creation are fully timed. The timings measure
  host wall time, including waiting and wrapper overhead, not GPU
  execution. Nested timings overlap. Independent atomic counters may
  straddle a report boundary; session totals are more stable than an
  individual tiny window. Max is cumulative since session start.
- Textures: CPU decode work/bytes; GPU upload preparation attempts,
  source span/output estimates and command-record attempts, not GPU
  completion. BC/transcode/upscale/estimated GPU cost and remapped barrier
  totals are published at the existing renderer reporting cadence, so
  the last partial interval may not be included. Texture memory snapshots
  carry sample age. These values are not whole-device VRAM.
- Collector CPU: per-window thread CPU for the reporting tick and since
  previous report (including intermediate GPU polls and previous write).
  The final sample does not include its own file serialization cost.

## Offline analysis

    python3 scripts/summarize_developer_telemetry.py /path/to/telemetry-*.jsonl

Pass one capture path. It reads only that file, handles a truncated last
line and rejects unsupported schemas. The JSON report combines primary
intervals for the busiest recorded presenter, without mixing threads,
computes session FPS/lows, reports drops and gaps, summarizes CPU and
device-wide GPU load and host timing sample totals. It is an analysis aid,
not a diagnosis; multiple presenters, pauses, frame pacing and incomplete
records can bias results. Compare captures on the same scene, build,
quality, cap, driver and hardware. Actual display refresh FPS is not
guaranteed by adapter present intervals.

## Low-overhead implementation

No file I/O, formatting or unbounded allocation occurs on a frame producer.
A fixed 8192-entry buffer uses try-lock; contention or capacity exhaustion
drops an interval and increments a counter. The collector copies only
occupied entries, sorts/serializes and samples OS counters off the render
thread. JNI sampled timings are published after unlocking. Normal sessions
do not start a collector or create a file; there are small disabled-path
checks. No debugger, injection into the guest, new synchronization bypass
or extra graphics commands are used.

Native test/benchmark:

    cmake --build build --target developer_telemetry_test developer_telemetry_benchmark
    ctest --test-dir build -R DeveloperTelemetryTest --output-on-failure
    build/tests/developer_telemetry_benchmark base /tmp/ayaz-dev-smoke
    build/tests/developer_telemetry_benchmark off /tmp/ayaz-dev-smoke
    build/tests/developer_telemetry_benchmark on /tmp/ayaz-dev-smoke

The synthetic benchmark runs 240 iterations per second with representative
barrier/descriptor/submit calls and a real collector. It measures
instrumentation CPU overhead, not gameplay FPS. Run alternating trials
on an idle machine. The real game still requires controlled A/B testing.

## Local validation

On Ryzen 5 5600 / RX 6600 (Linux), a six-second synthetic 240 Hz
capture produced 1439 frame intervals from 1440 presents, with no
dropped intervals. Median producer CPU cost was 2710 ns without the
instrumentation, 2700 ns with it disabled, and 3320 ns with it enabled.
Collector CPU was approximately 0.057% of one core; the JSONL file was
12247 bytes.

A separate synthetic JNI workload (seven alternating triplets,
20000 iterations, five repetitions) measured median CPU time of
87665 us at baseline, 87478 us disabled, and 90991 us enabled.
Allocation counts were identical. These are workload-specific
microbenchmarks, not measurements of live Roblox performance.

The native build and full CTest suite passed (2867 passed, 20 skipped,
9 disabled benchmarks); the subsequently added cross-module adapter
test also passed, along with the focused telemetry tests. Python:
99 passed, 30 skipped. Rust: 34 passed, formatting and Clippy clean.
Qt preview and Ruff checks passed. Live gameplay and combined pending
performance PRs still require validation.
