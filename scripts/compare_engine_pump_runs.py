#!/usr/bin/env python3
# Copyright 2026 Mocktail Project Authors
# Licensed under the Apache License, Version 2.0.
"""Compare completed OpenGL sessions using existing present-window samples.

Read only explicit local logs. Output only allowlisted aggregates, not paths,
raw lines, usernames, or stack traces. This is not a per-frame latency trace.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import stat
import statistics
import sys


HEADER = re.compile(
    rb"\[nightcap\] version=\S+ commit=([0-9a-f]{7,40}) "
    rb"build=(Debug|Release|RelWithDebInfo|MinSizeRel) compiler=.*"
)
GRAPHICS = re.compile(rb".* display=(wayland|x11) graphics=opengl")
CONTEXT = re.compile(rb"\[window\] OpenGL ES context version=([0-9]+\.[0-9]+)")
REST = re.compile(rb"\[main\] engine pump rest: (spin|sleep)(?: \(.*\))?")
SCHEDULER = re.compile(
    rb"\[runtime\] (vr )?frame-rate mode=unlimited "
    rb"scheduler_target=([1-9][0-9]{0,3}) vsync=(auto|on|off)"
)
PRESENT = re.compile(
    rb"\[perf\] present_sample frame=([0-9]{1,12}) "
    rb"monotonic_ns=([0-9]{1,20}) worst_ms=([0-9]{1,15}(?:\.[0-9]{1,6})?)"
)
SWAP = re.compile(
    rb"\[window\] present_mode=(host-default|vsync|unthrottled|fifo|mailbox|immediate) "
    rb"swap_interval=(-?[0-9]{1,3})"
    rb"(?: \(.*\))?"
)
NS = 1_000_000_000
MAX_LOG_BYTES = 256 * 1024 * 1024
MAX_LINE_BYTES = 64 * 1024
MAX_PRESENT_SAMPLES = 10_000
MIN_COVERAGE = 0.8


@dataclass(frozen=True)
class Present:
    frame: int
    ns: int
    worst_ms: float


def one(values: list, name: str):
    if len(values) != 1:
        raise ValueError(f"expected exactly one {name} record")
    return values[0]


def read_run(path: Path, expected_mode: str, warmup: int, duration: int) -> dict:
    headers, graphics, contexts, modes, swaps, schedulers = [], [], [], [], [], []
    samples = []
    # Nonblocking open prevents a mistaken FIFO path from hanging the tool.
    fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
    with os.fdopen(fd, "rb") as stream:
        info = os.fstat(stream.fileno())
        if not stat.S_ISREG(info.st_mode) or info.st_size > MAX_LOG_BYTES:
            raise ValueError("expected a regular session log of at most 256 MiB")
        # The log is completed, not an actively growing stream. Bound reads
        # even if a writer changes it after stat.
        remaining = info.st_size
        while remaining:
            raw = stream.readline(min(MAX_LINE_BYTES + 1, remaining))
            if not raw:
                raise ValueError("log changed while reading")
            remaining -= len(raw)
            if len(raw) > MAX_LINE_BYTES:
                raise ValueError("session log contains an overlong line")
            line = raw.strip()
            if line.startswith(b"[nightcap] version="):
                match = HEADER.fullmatch(line)
                if not match:
                    raise ValueError("missing clean build commit/type in session header")
                headers.append(tuple(v.decode("ascii") for v in match.groups()))
            elif line.startswith(b"[nightcap] cpu="):
                match = GRAPHICS.fullmatch(line)
                if not match:
                    raise ValueError("expected configured OpenGL on Wayland or X11")
                graphics.append(match[1].decode("ascii"))
            elif line.startswith(b"[window] OpenGL ES context version="):
                match = CONTEXT.fullmatch(line)
                if not match:
                    raise ValueError("invalid OpenGL context record")
                contexts.append(match[1].decode("ascii"))
            elif line.startswith(b"[main] engine pump rest:"):
                match = REST.fullmatch(line)
                if not match:
                    raise ValueError("expected a spin or sleep engine-pump record")
                modes.append(match[1].decode("ascii"))
            elif line.startswith((b"[runtime] frame-rate mode=unlimited ",
                                  b"[runtime] vr frame-rate mode=unlimited ")):
                match = SCHEDULER.fullmatch(line)
                if not match:
                    raise ValueError("invalid logged scheduler policy")
                schedulers.append({"vr": bool(match[1]), "target": int(match[2]),
                                   "vsync": match[3].decode("ascii")})
            elif line.startswith(b"[window] present_mode="):
                match = SWAP.fullmatch(line)
                if not match:
                    raise ValueError("invalid OpenGL swap interval record")
                swaps.append((match[1].decode("ascii"), int(match[2])))
            elif line.startswith(b"[perf] present_sample"):
                match = PRESENT.fullmatch(line)
                if not match:
                    raise ValueError("invalid present sample")
                sample = Present(int(match[1]), int(match[2]), float(match[3]))
                if (sample.frame < 1 or sample.ns < 1
                        or (samples and (sample.frame <= samples[-1].frame
                                         or sample.ns <= samples[-1].ns))):
                    raise ValueError("non-increasing present sample sequence")
                if len(samples) >= MAX_PRESENT_SAMPLES:
                    raise ValueError("too many present samples for one session")
                if not raw.endswith(b"\n"):
                    raise ValueError("incomplete present sample line")
                samples.append(sample)
            if any(len(records) > 1 for records in
                   (headers, graphics, contexts, modes, swaps, schedulers)):
                raise ValueError("multiple session metadata records")
        if stream.read(1):
            raise ValueError("log grew while reading")

    commit, build = one(headers, "clean build header")
    display = one(graphics, "graphics header")
    context = one(contexts, "OpenGL context")
    mode = one(modes, "engine-pump mode")
    if mode != expected_mode:
        raise ValueError("logged engine-pump mode differs from pair label")
    if swaps and swaps[0][0] not in ("unthrottled", "immediate"):
        raise ValueError("logged presentation policy bypasses engine-pump rest")
    if len(samples) < 3 or samples[0].frame != 1:
        raise ValueError("expected a complete session starting at present frame 1")

    start = samples[0].ns + warmup * NS
    stop = start + duration * NS
    if samples[-1].ns < stop:
        raise ValueError("session ends before requested observation interval")
    # Each worst_ms describes the entire interval since the previous sample.
    # Never count a partial boundary window or the initial frame-1 sample.
    windows = [(a, b) for a, b in zip(samples, samples[1:])
               if a.ns >= start and b.ns <= stop]
    if len(windows) < 2:
        raise ValueError("fewer than two complete observation windows")
    first, last = windows[0][0], windows[-1][1]
    observed = (last.ns - first.ns) / NS
    coverage = observed / duration
    if coverage < MIN_COVERAGE:
        raise ValueError("less than 80% complete-window coverage; boundary gaps may hide stalls")
    maxima = [b.worst_ms for _, b in windows]
    return {
        "mode": mode,
        "build": {"commit": commit, "type": build, "display": display,
                  "opengl_es": context, "swap_policy": list(swaps[0]) if swaps else None,
                  "scheduler_policy": schedulers[0] if schedulers else None},
        "observed_seconds": round(observed, 3),
        "coverage": round(coverage, 4),
        "windows": len(windows),
        "presents_per_second": round((last.frame - first.frame) / observed, 3),
        "median_window_max_ms": round(statistics.median(maxima), 3),
        "worst_observed_gap_ms": max(maxima),
        "windows_over_100ms": sum(v > 100 for v in maxima),
        "windows_over_400ms": sum(v > 400 for v in maxima),
        "windows_over_100ms_per_min": round(sum(v > 100 for v in maxima) * 60 / observed, 3),
        "windows_over_400ms_per_min": round(sum(v > 400 for v in maxima) * 60 / observed, 3),
    }


def compare(pairs: list[list[Path]], warmup: int, duration: int) -> dict:
    if warmup < 0 or duration < 15:
        raise ValueError("warmup must be nonnegative and duration at least 15 seconds")
    seen = set()
    runs = []
    common = None
    for pair in pairs:
        if len(pair) != 2:
            raise ValueError("each pair must contain spin and sleep logs")
        row = {}
        for mode, path in zip(("spin", "sleep"), pair):
            info = path.stat()
            if not stat.S_ISREG(info.st_mode):
                raise ValueError("expected a regular session log")
            identity = (info.st_dev, info.st_ino)
            if identity in seen:
                raise ValueError("session log reused in multiple pair entries")
            seen.add(identity)
            result = read_run(path, mode, warmup, duration)
            if common is None:
                common = result["build"]
            elif result["build"] != common:
                raise ValueError("build, display, context, swap or scheduler policy differs")
            row[mode] = {k: v for k, v in result.items() if k not in ("mode", "build")}
        runs.append(row)
    if not runs:
        raise ValueError("at least one pair is required")
    metrics = tuple(runs[0]["spin"])
    medians = {mode: {k: round(statistics.median(r[mode][k] for r in runs), 4)
                      for k in metrics} for mode in ("spin", "sleep")}
    return {
        "schema_version": 1,
        "build": common,
        "warmup_seconds_from_first_present": warmup,
        "requested_observation_seconds": duration,
        "pair_count": len(runs),
        "minimum_three_pairs_met": len(runs) >= 3,
        "pairs": runs,
        "median_by_mode": medians,
        "note": "Window maxima, not per-frame percentiles. "
                "Same hardware, game, cap, scene, governor and load require manual verification.",
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pair", nargs=2, action="append", required=True,
                        type=Path, metavar=("SPIN_LOG", "SLEEP_LOG"))
    parser.add_argument("--warmup-seconds", type=int, required=True)
    parser.add_argument("--duration-seconds", type=int, default=120)
    args = parser.parse_args(argv)
    try:
        result = compare(args.pair, args.warmup_seconds, args.duration_seconds)
    except OSError:
        print("comparison failed: could not read a session log", file=sys.stderr)
        return 1
    except ValueError as exc:
        print(f"comparison failed: {exc}", file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
