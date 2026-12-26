# Ayaz measurement guide

These steps check in game whether an Ayaz change makes a real difference. Use
the same computer, game and scene for every measurement, and repeat each case
at least twice. [BENCHMARKING.md](BENCHMARKING.md) covers traces in detail.

## Preparation

1. Pick a fixed scene, such as a game's lobby, and do not move the camera.
   Close browsers and large downloads.
2. Keep Discord open, but start with screen sharing off.
3. Settings are under Settings > Performance and Settings > Graphics. Restart
   the game after each change.

Record each run to its own file, then compare two of them:

```sh
MOCKTAIL_FRAMES_ONLY=1 mocktail --play --profile before.json
MOCKTAIL_FRAMES_ONLY=1 mocktail --play --profile after.json
scripts/summarize_profile_trace.py before.json after.json
```

With the Flatpak, write to a folder the sandbox can reach:

```sh
flatpak run --env=MOCKTAIL_FRAMES_ONLY=1 io.github.Orvii.Ayaz --play \
  --profile "$HOME/.var/app/io.github.Orvii.Ayaz/cache/before.json"
```

The old launcher's Measurements page, history and Discord comparison no longer
exist; see [native-launcher-migration.md](native-launcher-migration.md).

## 1. Ayaz and upstream Nightcap

1. Record 60 seconds of the scene in Ayaz with the **Existing settings**
   profile.
2. Record the same scene in upstream Nightcap with its own `--profile` option.
   Leave out `MOCKTAIL_FRAMES_ONLY` on both sides, since upstream does not have
   it.
3. Compare the median and P99 frame interval.

## 2. Discord screen sharing

1. Start the game with the **Streaming / low CPU** profile.
2. Record one run with sharing off and one with sharing on. Leave out
   `MOCKTAIL_FRAMES_ONLY` for both, since it also drops the CPU counters.
3. Compare the frame intervals. The `process cpu (ms)` counter is visible when
   you open a trace in [ui.perfetto.dev](https://ui.perfetto.dev).

## 3. Host FPS limit

1. Set **Host FPS limit** to the display's refresh rate, such as 144, and
   record 60 seconds.
2. Repeat with the limit off.
3. The average frame rate may drop with the limit on. The expected gain is a
   lower P99 frame time and less variation (P99 minus median).

ETC2 texture decoding can be measured without the game or a GPU:

```sh
mkdir -p build-perf
g++ -std=c++17 -pthread -O2 -Iinclude src/graphics/etc2_decoder.cc \
  tests/benchmarks/decoder_bench.cc -o build-perf/decoder-bench
build-perf/decoder-bench
```

## 4. Mouse on a scaled display

Ayaz forwards mouse motion unchanged on a 1:1 display and uses the older path
on scaled displays. Check both by hand:

1. Set the KDE or GNOME display scale to 125% and open Ayaz.
2. In a game, hold the right mouse button and turn the camera slowly, then
   quickly. It should turn smoothly at an even speed, and the pointer should
   not stick at an edge.
3. Repeat at 150% and 100%, both windowed and fullscreen.
4. If something is wrong, start with `MOCKTAIL_DRAG_TRACE=1` and keep the log.

Write down the date, profile, scale, median and P99, and repeat the same steps
on the next Ayaz release.
