# OpenGL engine-pump A/B (Ayaz #33)

Use this procedure to test the low-core-count OpenGL stall hypothesis without
changing the engine-pump policy or logging implementation. The reporter's
hardware and game are required for a gameplay conclusion.

1. Build one clean revision and use its exact executable path throughout.
   Record the commit, binary SHA-256, build type, machine, Mesa/kernel versions,
   Roblox build, effective profile, governor, desktop backend, and test date.
   Reconfigure CMake after checkout so the embedded commit is current.
2. Keep the same OpenGL scene/camera, graphics quality, actual game FPS cap,
   VSync, compositor, worker settings, GameMode, and background workload.
   Do not rely on Ayaz's Vulkan-only Host FPS limiter for OpenGL.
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
logged display/context/swap policy, and insufficient observation coverage.
It reads regular files only, up to 256 MiB, 64 KiB per line and 10,000 present
samples per session.
If swap policy is absent from both logs, verify it separately. Same binary
hash, hardware, game, configuration, actual display backend, cap, and
background load still require human confirmation; the script cannot prove
these from log lines. Share only the aggregate JSON and non-identifying
setup information, not raw session logs or paths.

The five-second samples record interval maxima, not individual frames.
The script includes only full intervals inside the requested observation,
requires at least 80% time coverage, reports the coverage and actual
observation duration, and normalizes long-window counts per minute. A long
stall crossing an observation boundary can be excluded; insufficient
coverage is an error, and even accepted runs do not describe the omitted
intervals. "Presents per second" measures host present events, not display
scanout or game render FPS. Do not interpret a window maximum percentile
as per-frame p99 or a window count as a count of individual long frames.

Report per-run results and medians; fewer than three pairs are exploratory.
For CPU/memory/I/O pressure use the existing local diagnostics separately,
keeping collection settings identical. Do not add per-frame disk logging
on the low-memory machine. #35 tracks logger/pressure improvements separately.
If sleep lowers stall rates without an unacceptable pacing cost, investigate
an affinity-aware automatic policy with independent review; otherwise
continue the compositor/worker/memory investigation. No speedup or fix is
claimed by the analysis tool itself.
