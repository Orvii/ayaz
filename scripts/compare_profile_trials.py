#!/usr/bin/env python3
# Copyright 2026 Mocktail Project Authors
# Licensed under the Apache License, Version 2.0.
"""Compare repeated, counterbalanced Vulkan --profile captures offline."""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import hashlib
import json
import math
import os
from pathlib import Path
import stat
import statistics
import sys


FRAME = "frame interval (ms)"
CPU = "process cpu (ms)"
US = 1_000_000
MIN_FRAMES = 1000
MAX_TRACE_BYTES = 128 * 1024 * 1024
CAP_FIELDS = ("game_cap_fps", "host_cap_fps")
TEXT_FIELDS = {
    "build", "roblox_build", "machine", "driver", "backend", "display_stack",
    "scene", "graphics", "power_profile", "background_load", "cache_state",
    "present_policy", "present_mode", "discord_capture", "pump_rest", "texture_policy",
}
CONTROLS = TEXT_FIELDS | set(CAP_FIELDS) | {"refresh_hz", "vsync", "sharing", "pump_eligible"}
FACTORS = {
    "build", "sharing", "discord_capture", "refresh_hz", "game_cap_fps",
    "host_cap_fps", "pump_rest", "texture_policy",
}


class InputError(ValueError):
    """Static diagnostics safe to print without exposing user input."""


def require(condition: bool, message: str) -> None:
    if not condition:
        raise InputError(message)


def exact_fields(value: object, fields: set[str], message: str) -> None:
    require(isinstance(value, dict) and value.keys() == fields, message)


def number(value: object, lower: float, upper: float) -> bool:
    # Bounds also reject JSON NaN/infinity and integers too large for float.
    return type(value) in (int, float) and lower <= value <= upper


def whole_seconds(value: object, lower: int, upper: int) -> bool:
    return type(value) is int and lower <= value <= upper


def unique_object(pairs: list[tuple[str, object]]) -> dict[str, object]:
    result: dict[str, object] = {}
    for key, value in pairs:
        require(key not in result, "duplicate JSON object key")
        result[key] = value
    return result


def read_json(path: Path, limit: int) -> tuple[object, bytes]:
    try:
        fd = os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC)
        with os.fdopen(fd, "rb") as stream:
            before = os.fstat(stream.fileno())
            require(stat.S_ISREG(before.st_mode) and before.st_size <= limit,
                    "expected a regular local file within the size limit")
            raw = stream.read(before.st_size + 1)
            after = os.fstat(stream.fileno())
            require(len(raw) == before.st_size
                    and before.st_mtime_ns == after.st_mtime_ns,
                    "input changed during the read")
        return json.loads(raw, object_pairs_hook=unique_object), hashlib.sha256(raw).digest()
    except InputError:
        raise
    except (OSError, ValueError, RecursionError):
        raise InputError("could not read valid local JSON") from None


def validate_manifest(data: object) -> None:
    exact_fields(data, {"version", "factor", "trace_mode", "warmup_s",
                        "duration_s", "hitch_ms", "p99_floor_ms", "runs"},
                 "unexpected manifest fields")
    require(type(data["version"]) is int and data["version"] == 1,
            "unsupported manifest version")
    factor = data["factor"]
    require(isinstance(factor, str) and factor in FACTORS, "unknown trial factor")
    require(data["trace_mode"] in ("frames-only", "full"), "unknown trace mode")
    require(whole_seconds(data["warmup_s"], 10, 20), "warmup must be 10–20 s")
    require(whole_seconds(data["duration_s"], 30, 600),
            "observation must be 30–600 s")
    require(number(data["hitch_ms"], 1, 1000), "invalid hitch threshold")
    require(number(data["p99_floor_ms"], 0.1, 1000), "invalid P99 effect floor")
    runs = data["runs"]
    require(isinstance(runs, list) and 8 <= len(runs) <= 40 and len(runs) % 4 == 0,
            "need 2–10 complete four-run counterbalanced blocks")

    arms = {}
    reference = None
    for index, run in enumerate(runs, 1):
        try:
            exact_fields(run, {"arm", "trace", "scene_offset_s", "completed",
                               "ac_power", "throttled", "disturbed", "controls"},
                         "unexpected run fields")
            require(run["arm"] in ("A", "B"), "unknown arm")
            require(isinstance(run["trace"], str) and bool(run["trace"]),
                    "missing trace path")
            require(whole_seconds(run["scene_offset_s"], 0, 3600),
                    "invalid scene onset offset")
            require(run["completed"] is True and run["ac_power"] is True
                    and run["throttled"] is False and run["disturbed"] is False,
                    "run invalid or not verified (completion/power/thermal/disturbance)")
            controls = run["controls"]
            exact_fields(controls, CONTROLS, "missing or unexpected control fields")
            for key in sorted(TEXT_FIELDS):
                value = controls[key]
                require(isinstance(value, str) and value == value.strip()
                        and 0 < len(value) <= 128
                        and value.lower() not in {"?", "unknown", "unverified", "n/a"},
                        f"missing or invalid control: {key}")
            require(controls["backend"] == "vulkan",
                    "this comparator requires Vulkan per-present counters")
            for key in CAP_FIELDS:
                require(number(controls[key], 0, 10000), f"invalid cap: {key}")
            require(number(controls["refresh_hz"], 1, 1000), "invalid refresh rate")
            require(all(type(controls[key]) is bool for key in ("vsync", "sharing", "pump_eligible")),
                    "VSync, sharing, and pump eligibility require verified boolean values")
            if factor == "pump_rest":
                require(controls["pump_eligible"] is True
                        and controls["present_policy"] in {"unthrottled", "immediate"},
                        "pump rest comparison requires an exercised rest path")
            matched = {key: controls[key] for key in CONTROLS - {factor}}
            if reference is None:
                reference = matched
            differences = sorted(key for key in matched if matched[key] != reference[key])
            require(not differences, "confounded control(s): " + ", ".join(differences))
            target = controls[factor]
            require(arms.setdefault(run["arm"], target) == target,
                    "factor changed within an arm")
        except InputError as error:
            raise InputError(f"run {index}: {error}") from None

    for offset in range(0, len(runs), 4):
        order = "".join(run["arm"] for run in runs[offset:offset + 4])
        require(order in {"ABBA", "BAAB"}, "each chronological block must be ABBA or BAAB")
    require(arms["A"] != arms["B"], "declared factor does not change between arms")


@dataclass(frozen=True)
class Trial:
    frames: int
    metrics: tuple[float, ...]


def extract_trial(events: object, start_offset: int, duration: int,
                  hitch_ms: float, full: bool) -> Trial:
    require(isinstance(events, list), "expected the --profile JSON event array")
    counters = {FRAME: {}, CPU: {}}
    for event in events:
        require(isinstance(event, dict), "invalid JSON trace event")
        name = event.get("name")
        if event.get("ph") != "C" or name not in (FRAME, CPU):
            continue
        ts, pid, tid = (event.get(key) for key in ("ts", "pid", "tid"))
        args = event.get("args")
        require(type(ts) is int and 0 <= ts < 2**63
                and type(pid) is int and type(tid) is int and pid > 0 and tid > 0
                and isinstance(args, dict), "invalid per-present counter")
        value = args.get("value")
        require(number(value, 0, 1e12) and (name == CPU or value > 0),
                "invalid per-present counter value")
        counter = counters[name]
        require(ts not in counter, "duplicate per-present timestamp")
        counter[ts] = (value, pid, tid)

    frames, cpu = counters[FRAME], counters[CPU]
    require(bool(frames), "no frame interval counter (Vulkan --profile required)")
    require(full or not cpu, "CPU counters are incompatible with frames-only mode")
    first, last = min(frames), max(frames)
    start = first + start_offset * US
    end = start + duration * US
    require(last >= end, "trace does not cover the full observation")
    timestamps = sorted(frames)
    intervals, cpu_ms = [], []
    streams = set()
    for previous, ts in zip(timestamps, timestamps[1:]):
        if ts <= start or previous >= end:
            continue
        value, pid, tid = frames[ts]
        streams.update((frames[previous][1:], (pid, tid)))
        # The writer floors each endpoint to microseconds. Its counter value
        # uses the unrounded nanosecond interval. Reject missing samples.
        require(abs((ts - previous) / 1000 - value) <= 0.002,
                "missing or inconsistent frame interval in observation")
        if previous < start or ts > end:
            continue
        intervals.append(value)
        if full:
            sample = cpu.get(ts)
            require(sample is not None and sample[1:] == (pid, tid),
                    "missing matched process CPU counter (full mode)")
            cpu_ms.append(sample[0])

    require(len(streams) == 1, "mixed present streams in observation")
    count = len(intervals)
    require(count >= MIN_FRAMES, "need at least 1000 complete frame intervals per run")
    ordered = sorted(intervals)
    tail = ordered[-((count + 99) // 100):]
    span = sum(ordered)
    require(span >= duration * 950, "boundary intervals leave less than 95% coverage")
    metrics = (statistics.median(ordered), ordered[(95 * count + 99) // 100 - 1],
               ordered[(99 * count + 99) // 100 - 1],
               100 * sum(i >= hitch_ms for i in ordered) / count,
               1000 / statistics.mean(tail), max(ordered))
    if full:
        metrics += (100 * sum(cpu_ms) / span,)
    return Trial(count, metrics)


def compare(path: Path) -> str:
    data, _ = read_json(path, 64 * 1024)
    validate_manifest(data)
    trials = []
    seen = set()
    for index, run in enumerate(data["runs"], 1):
        try:
            events, digest = read_json(path.parent / run["trace"], MAX_TRACE_BYTES)
            require(digest not in seen, "duplicate capture (including identical copies)")
            seen.add(digest)
            trials.append(extract_trial(events, run["scene_offset_s"] + data["warmup_s"],
                                        data["duration_s"], data["hitch_ms"],
                                        data["trace_mode"] == "full"))
        except InputError as error:
            raise InputError(f"run {index}: {error}") from None
    return render(data, trials)


def render(data: dict, trials: list[Trial]) -> str:
    arms = [run["arm"] for run in data["runs"]]
    labels = ["Median ms", "P95 ms", "P99 ms", "Hitches %", "1% low FPS", "Max ms"]
    if data["trace_mode"] == "full":
        labels.append("Process CPU %")
    capped = [any(run["controls"][key] != 0 for key in CAP_FIELDS)
              or run["controls"]["vsync"]
              or run["controls"]["present_mode"] != "immediate"
              for run in data["runs"]]

    def row(cells: list[str]) -> str:
        return "| " + " | ".join(cells) + " |"

    def cells(values: tuple[float, ...]) -> list[str]:
        return [f"{value:.1f}" for value in values]

    lines = ["# Repeated Vulkan present comparison", "",
             f"Factor: `{data['factor']}`. Trial order: `{' '.join(arms)}`.",
             f"Observation: {data['duration_s']} s after {data['warmup_s']} s scene warmup; "
             f"hitch: interval ≥ {data['hitch_ms']:g} ms.",
             "Controls are operator-attested, not independently measured by the trace.",
             "Adapter present intervals are not scanout or proof of a speedup/cause.", "",
             row(["Run", "Arm", "Cap/VSync", "Frames", *labels]),
             row(["---"] * (4 + len(labels)))]
    for index, (arm, trial, cap) in enumerate(zip(arms, trials, capped), 1):
        lines.append(row([str(index), arm, "flagged" if cap else "not reported active",
                          str(trial.frames), *cells(trial.metrics)]))
    if any(capped):
        lines += ["", "Cap/VSync flagged: pacing may mask available performance; "
                  "a non-immediate presentation mode is also flagged."]
    groups = {arm: [trial.metrics for actual, trial in zip(arms, trials) if actual == arm]
              for arm in ("A", "B")}
    medians = {arm: tuple(statistics.median(metric) for metric in zip(*metrics))
               for arm, metrics in groups.items()}
    pairs = []
    for index in range(0, len(trials), 2):
        a, b = trials[index:index + 2]
        if arms[index] == "B":
            a, b = b, a
        pairs.append(tuple(y - x for x, y in zip(a.metrics, b.metrics)))
    deltas = tuple(statistics.median(metric) for metric in zip(*pairs))
    p99s = [[metrics[2] for metrics in group] for group in groups.values()]
    spread = max(max(p99) - min(p99) for p99 in p99s)
    floor = max(data["p99_floor_ms"], spread)
    paired_p99 = [delta[2] for delta in pairs]
    if abs(deltas[2]) <= floor:
        verdict = "No meaningful difference detected at this threshold (not equivalence)."
    elif min(paired_p99) > floor or max(paired_p99) < -floor:
        verdict = "Consistent difference above the reporting threshold in these runs."
    else:
        verdict = "Inconclusive: paired results are not consistently beyond the threshold."
    lines += ["", row(["Run-level summary", *labels]), row(["---"] * (1 + len(labels))),
              row(["A median", *cells(medians["A"])]),
              row(["B median", *cells(medians["B"])]),
              row(["Median paired B − A", *cells(deltas)]), "",
              "Paired P99 B − A (ms), chronological: "
              + ", ".join(f"{delta:+.1f}" for delta in paired_p99) + ".",
              "Same-arm P99 drift (first to last block, ms): " + "; ".join(
                  f"{arm} {statistics.median(p99[:2]):.1f} → {statistics.median(p99[-2:]):.1f}"
                  for arm, p99 in zip(("A", "B"), p99s)) + ".",
              f"P99 reporting threshold: {floor:.1f} ms (declared floor "
              f"{data['p99_floor_ms']:.1f} ms; max within-arm range {spread:.1f} ms).",
              f"P99: {verdict}",
              "Descriptive results only; no statistical confidence or causality established."]
    return "\n".join(lines)


def main(arguments: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("manifest", type=Path, help="local JSON manifest")
    args = parser.parse_args(arguments)
    try:
        print(compare(args.manifest))
    except InputError as error:
        print(f"comparison refused: {error}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
