#!/usr/bin/env python3
"""Summarize a local Ayaz developer JSONL capture. No network access."""

import argparse
import json
import math
import sys
from collections import defaultdict
from pathlib import Path

SCHEMA = "ayaz.telemetry.v1"
MAX_BYTES = 16 * 1024 * 1024


def read_capture(path):
    if path.stat().st_size > MAX_BYTES:
        raise ValueError("Capture exceeds the telemetry file limit.")
    records = []
    with path.open("rb") as stream:
        for line in stream:
            # A killed process can leave one incomplete trailing line.
            if not line.endswith(b"\n"):
                break
            record = json.loads(line)
            if not isinstance(record, dict) or record.get("schema") != SCHEMA:
                raise ValueError("Unexpected telemetry schema.")
            records.append(record)
    if not records or records[0].get("type") != "header":
        raise ValueError("Missing telemetry header.")
    return records


def frame_stats(values):
    values = sorted(v for v in values if isinstance(v, int) and 0 < v <= 2_000_000)
    if not values:
        return {}
    n = len(values)
    result = {
        "intervals": n,
        "fps": 1_000_000 * n / sum(values),
        "p50_ms": values[(n + 1) // 2 - 1] / 1000,
        "p95_ms": values[math.ceil(n * 0.95) - 1] / 1000,
        "max_ms": values[-1] / 1000,
    }
    for ratio, name, percentile in (
        (100, "low_1pct", "p99_ms"),
        (1000, "low_0_1pct", "p999_ms"),
    ):
        if n >= ratio:
            count = (n + ratio - 1) // ratio
            result[name] = 1_000_000 * count / sum(values[-count:])
            result[percentile] = values[n - n // ratio - 1] / 1000
    return result


def summarize(records):
    header = records[0]
    windows = [r for r in records[1:] if r.get("type") in ("sample", "final")]
    streams = defaultdict(list)
    totals = defaultdict(int)
    metrics = defaultdict(lambda: {"samples": 0, "wall_ns": 0, "max_ns": 0})
    gpu = defaultdict(
        lambda: {"samples": 0, "busy_sum": 0.0, "peak": 0, "vram_peak_bytes": 0}
    )
    elapsed_ns = 0
    collector_ns = 0
    cpu_weighted = 0.0
    cpu_time = 0
    peak_rss = 0
    for w in windows:
        window = max(0, w.get("window_ns", 0))
        elapsed_ns += window
        collector_ns += max(0, w.get("collector_cpu_since_previous_ns", 0))
        frames = w.get("frames", {})
        if "primary_tid" in frames:
            streams[frames["primary_tid"]].extend(frames.get("primary_interval_us", []))
        for key in (
            "presents",
            "failed_presents",
            "suboptimal_presents",
            "dropped_intervals",
            "gaps_over_2s",
        ):
            totals[key] += frames.get(key, 0)
        proc = w.get("process", {})
        peak_rss = max(peak_rss, proc.get("rss_kib", 0), proc.get("peak_rss_kib", 0))
        if "cpu_core_pct" in proc:
            cpu_weighted += proc["cpu_core_pct"] * window
            cpu_time += window
        for name, timing in w.get("host_timings", {}).items():
            m = metrics[name]
            m["samples"] += timing.get("samples", 0)
            m["wall_ns"] += timing.get("wall_ns", 0)
            m["max_ns"] = max(m["max_ns"], timing.get("session_max_ns", 0))
        for card in w.get("gpus", []):
            g = gpu[card["card"]]
            count = card.get("busy_samples", 0)
            g["samples"] += count
            g["busy_sum"] += count * card.get("busy_avg_pct", 0)
            g["peak"] = max(g["peak"], card.get("busy_peak_pct", 0))
            g["vram_peak_bytes"] = max(
                g["vram_peak_bytes"], card.get("vram_peak_bytes", 0)
            )
    primary = max(streams, key=lambda tid: len(streams[tid]), default=None)
    timings = {}
    for name, m in sorted(metrics.items(), key=lambda pair: -pair[1]["wall_ns"]):
        if not m["samples"]:
            continue
        timings[name] = {**m, "mean_us": m["wall_ns"] / m["samples"] / 1000}
    gpus = {}
    for name, g in gpu.items():
        gpus[name] = {"vram_peak_mib": g["vram_peak_bytes"] / 2**20}
        if g["samples"]:
            gpus[name].update(
                busy_avg_pct=g["busy_sum"] / g["samples"],
                busy_peak_pct=g["peak"],
                samples=g["samples"],
            )
    result = {
        "version": header.get("version"),
        "commit": header.get("commit"),
        "elapsed_seconds": elapsed_ns / 1e9,
        "windows": len(windows),
        "finished": records[-1].get("type") == "final",
        "stop_reason": records[-1].get("reason"),
        "frame_counts": dict(totals),
        "primary_presenter_tid": primary,
        "primary_frames": frame_stats(streams.get(primary, [])),
        "presenter_streams": len(streams),
        "process_peak_rss_mib": peak_rss / 1024,
        "host_timing_samples": timings,
        "gpus_device_wide": gpus,
        "textures_reported": windows[-1].get("textures", {}) if windows else {},
    }
    if cpu_time:
        result["process_cpu_core_pct"] = cpu_weighted / cpu_time
    if elapsed_ns:
        result["collector_cpu_core_pct"] = 100 * collector_ns / elapsed_ns
    if result["finished"]:
        result["exit_status"] = records[-1].get("exit_status")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", type=Path)
    args = parser.parse_args()
    try:
        result = summarize(read_capture(args.capture))
    except (OSError, ValueError, KeyError, TypeError) as exc:
        parser.exit(1, f"Invalid or unreadable capture: {exc}\n")
    json.dump(result, sys.stdout, indent=2, allow_nan=False)
    print()


if __name__ == "__main__":
    main()
