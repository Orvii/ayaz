# OpenGL engine-pump A/B (Ayaz #33)

Use this procedure to test the low-core-count OpenGL stall hypothesis without
changing the engine-pump policy or logging implementation. The reporter's
hardware and game are required for a gameplay conclusion.

1. Build one clean revision and use its exact executable path throughout.
   Record the commit, binary SHA-256, build type, machine, Mesa/kernel versions,
   Roblox build, effective profile, governor, desktop backend, and test date.
   Reconfigure CMake after checkout so the embedded commit is current.
2. Keep the same OpenGL scene/camera, graphics quality, actual game FPS cap,
   compositor, worker settings, GameMode, and background workload. Keep the
   Ayaz presentation policy unthrottled (for the reported setup, VSync off and
   present mode auto). A startup rest-mode line only confirms selection: the
   main loop calls that rest function only on its unthrottled path. Do not use
   FIFO, mailbox, or VSync-on as the control for this test. Do not rely on Ayaz's
   Vulkan-only Host FPS limiter for OpenGL.
3. With the game closed, launch the same binary with only the rest override
   changed. Do not modify the active session, config, governor or shader cache.
   For example:

       MOCKTAIL_ENGINE_PUMP_REST=spin /path/to/mocktail --play
       MOCKTAIL_ENGINE_PUMP_REST=sleep /path/to/mocktail --play

   Check the startup rest mode, OpenGL ES context, and actual swap interval
   (if logged). Enter the same scene before the chosen warmup ends. Collect
   at least three pairs with alternating order (spin/sleep, sleep/spin,
   spin/sleep). Keep the game in the same scene through the measurement end
   and long enough for the following present sample. Close the game normally
   before processing its session log.
4. Use the separate completed session log for each launch, not latest.log.
   The script does not start the game, collect raw data, or write a trace
   during gameplay. Example, with 60 seconds of warmup after first present
   and a 120-second observation:

       python3 scripts/compare_engine_pump_runs.py \
         --warmup-seconds 60 --duration-seconds 120 \
         --pair spin1.log sleep1.log \
         --pair spin2.log sleep2.log \
         --pair spin3.log sleep3.log

The JSON contains only known build/presentation metadata and numerical
aggregates. It rejects mixed/dirty builds, missing or inconsistent recorded
modes, duplicate files, truncated or non-increasing samples, mismatched
logged display/context/swap/scheduler policy, a logged presentation policy
that bypasses pump rest, and insufficient observation coverage.
It reads regular files only, up to 256 MiB, 64 KiB per line and 10,000 present
samples per session.
If swap policy is absent from all logs (possible with auto present mode),
verify the effective configuration separately. If reported, the scheduler
target and configured VSync are not the actual game cap or applied EGL swap
interval. An immediate policy can still use the unthrottled pump path when
EGL falls back to swap interval 1. Same binary hash, hardware, game,
configuration, actual display backend, cap, and background load still require
human confirmation. Share only aggregate JSON and non-identifying setup
information, not raw session logs or paths.

The five-second samples record interval maxima, not individual frames.
The script includes only full intervals inside the requested observation,
requires at least 80% time coverage, reports the coverage and actual
observation duration, and normalizes long-window counts per minute. A long
stall crossing an observation boundary can be excluded; insufficient
coverage is an error, and even accepted runs do not describe the omitted
intervals. "Presents per second" measures host present events, not display
scanout or game render FPS. Do not interpret a window maximum percentile
as per-frame p99 or a window count as a count of individual long frames.

### Remaining evidence for #33

The reporter's Haswell logs show OpenGL ES/EGL on Wayland, including a render
thread waiting in Wayland/Mesa during a watchdog stall. The passive spin and
sleep samples had substantially different I/O and memory pressure and do not
establish a pacing difference or a regression. A local synthetic empty-poll
benchmark is not gameplay evidence.

- On the affected machine, collect the six completed logs above (60 s warmup
  and 120 s observation per run). For that same observation, collect CPU,
  memory and I/O PSI, swap-in/out and major-fault deltas, process RSS/swap,
  and pump/render/worker CPU and runnable wait where available. Record updater
  activity and pressure spikes; repeat confounded pairs. Keep collection
  identical and lightweight. For each watchdog event, retain the no-frame
  duration, logger overhead, and a sanitized render-wait classification (e.g.
  EGL/Wayland, futex, or other), plus the overlapping present gap. Do not add
  per-frame disk logging. #35 tracks logger/pressure improvements separately.
- Report each pair and its median by mode; fewer than three pairs are
  exploratory. If a per-frame p95/p99 is needed, use a low-overhead OpenGL
  frame-timing capture in both arms, and report which timings it measures.
- To test a revision regression, independently alternate verified known-good
  and suspected revisions, with the same settings and one fixed rest mode.
  A checkout hash or binary build type alone does not identify the executable.
  Then isolate worker settings or Wayland versus X11 in separate comparisons.
  Ayaz's Vulkan ETC2 compute/decode/Wave32/texture budget policy does not
  explain an OpenGL capture. Only test those knobs on an independently
  reproduced Vulkan workload, one factor at a time. This does not rule out
  driver-side or game texture work in the OpenGL workload.

Only if matched pairs show reduced stalling without a pacing cost should an
affinity-aware automatic policy be investigated. No speedup or fix is claimed
by this tool.
