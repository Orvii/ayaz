#!/usr/bin/env python3
"""Build and run the standalone Linux/glibc host allocator comparison."""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import tempfile


SOURCE = Path(__file__).resolve().parents[1] / "tests/benchmarks/host_allocator_bench.cc"
FLAGS = ["-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-pthread"]
METRICS = ("lifetimes_per_second", "p50_ns", "p95_ns", "p99_ns", "cpu_usec",
           "peak_rss_kib", "baseline_rss_kib", "live_rss_kib", "drained_rss_kib",
           "idle_rss_kib", "baseline_pss_kib", "live_pss_kib", "drained_pss_kib",
           "idle_pss_kib", "live_swap_kib", "idle_swap_kib", "major_faults", "minor_faults")


def bounded(low, high):
    def parse(text):
        number = int(text)
        if not low <= number <= high:
            raise argparse.ArgumentTypeError(f"expected {low}..{high}")
        return number
    return parse


def read_optional(path):
    try:
        return Path(path).read_text().strip()
    except OSError:
        return None


def host_snapshot():
    meminfo = (read_optional("/proc/meminfo") or "").splitlines()
    vmstat = (read_optional("/proc/vmstat") or "").splitlines()
    return {
        "utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "loadavg": os.getloadavg(),
        "psi": {kind: read_optional(f"/proc/pressure/{kind}")
                for kind in ("cpu", "memory", "io")},
        "memory": [line for line in meminfo if line.startswith(("MemAvailable:", "SwapTotal:", "SwapFree:"))],
        "swap_pages": [line for line in vmstat if line.startswith(("pswpin ", "pswpout "))],
    }


def run_child(executable, args, env, allocator, library):
    env = env.copy()
    identity = "glibc"
    if allocator == "jemalloc":
        identity = str(library)
        env["LD_PRELOAD"] = identity
    before = host_snapshot()
    child = subprocess.run([executable, identity, str(args.rounds), str(args.idle_ms)],
                           env=env, capture_output=True, text=True, timeout=90)
    after = host_snapshot()
    if child.returncode or child.stderr:
        raise ValueError(f"{allocator} child exit {child.returncode}: {child.stderr.strip()}")
    values = {}
    for line in child.stdout.splitlines():
        key, value = line.split("=", 1)
        if key in {"allocator_path", "allocator_version", "correctness"}:
            values[key] = value
        elif key in {"lifetimes_per_second", "elapsed_seconds"}:
            values[key] = float(value)
        else:
            values[key] = int(value)
    if values.get("correctness") != "passed" or values.get("handoff_frees") != args.rounds * 512:
        raise ValueError(f"{allocator} did not finish correctness and handoff checks")
    return {"allocator": allocator, "metrics": values, "host_before": before, "host_after": after}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--jemalloc", type=Path, help="trusted, installed absolute jemalloc .so path")
    group.add_argument("--baseline-only", action="store_true", help="run one glibc sample (not an A/B)")
    parser.add_argument("--pairs", type=bounded(3, 9), default=3)
    parser.add_argument("--rounds", type=bounded(1, 16384), default=8192)
    parser.add_argument("--idle-ms", type=bounded(0, 30000), default=2000)
    args = parser.parse_args()
    if not sys.platform.startswith("linux"):
        parser.error("the standalone harness requires Linux/glibc")

    library = None
    if args.jemalloc is not None:
        if not args.jemalloc.is_absolute():
            parser.error("--jemalloc must be an absolute path")
        try:
            library = args.jemalloc.resolve(strict=True)
        except (OSError, RuntimeError):
            library = None
        if library is None or not library.is_file() or not os.access(library, os.R_OK):
            print("SKIPPED: jemalloc library missing or unreadable; no A/B ran", file=sys.stderr)
            return 77
        if any(char.isspace() or char == ":" for char in str(library)):
            parser.error("jemalloc path cannot contain loader separators (whitespace or colon)")

    # Do not propagate inherited loader, allocator, or tracing knobs to either child.
    env = {key: value for key, value in os.environ.items()
           if not key.startswith(("LD_", "MALLOC", "GLIBC_TUNABLES", "MIMALLOC_"))}
    env["LC_ALL"] = "C"
    compiler = shutil.which("c++", path=env.get("PATH"))
    if not compiler:
        print("ERROR: c++ compiler not found (no install attempted)", file=sys.stderr)
        return 1

    try:
        with tempfile.TemporaryDirectory(prefix="ayaz-host-alloc-") as directory:
            exe = Path(directory) / "bench"
            version = subprocess.run([compiler, "--version"], env=env, capture_output=True,
                                     text=True, check=True, timeout=15).stdout.splitlines()[0]
            subprocess.run([compiler, *FLAGS, SOURCE, "-o", exe, "-ldl"], env=env,
                           check=True, timeout=60)
            orders = [["glibc"]] if args.baseline_only else [
                ["glibc", "jemalloc"] if pair % 2 == 0 else ["jemalloc", "glibc"]
                for pair in range(args.pairs)]
            runs = [dict(run_child(exe, args, env, allocator, library), pair=pair)
                    for pair, order in enumerate(orders, 1) for allocator in order]
        summaries = {}
        for allocator in dict.fromkeys(run["allocator"] for run in runs):
            rows = [run["metrics"] for run in runs if run["allocator"] == allocator]
            summaries[allocator] = {metric: statistics.median(row[metric] for row in rows)
                                    for metric in METRICS if all(row[metric] >= 0 for row in rows)}
            summaries[allocator]["max_lifetimes_per_second"] = max(row["lifetimes_per_second"] for row in rows)
        print(json.dumps({
            "schema_version": 1, "workload": "standalone host allocation proxy",
            "kernel": platform.release(), "machine": platform.machine(),
            "cpu_model": next((line.split(":", 1)[-1].strip()
                               for line in (read_optional("/proc/cpuinfo") or "").splitlines()
                               if line.startswith("model name")), None),
            "cpu_affinity": sorted(os.sched_getaffinity(0)),
            "cgroup_cpu_max": read_optional("/sys/fs/cgroup/cpu.max"),
            "cgroup_memory_max": read_optional("/sys/fs/cgroup/memory.max"),
            "compiler": version, "flags": FLAGS,
            "source_sha256": hashlib.sha256(SOURCE.read_bytes()).hexdigest(),
            "allocator_settings": "defaults; inherited MALLOC*, GLIBC_TUNABLES and LD_* removed",
            "rounds": args.rounds, "workers": 4, "idle_ms": args.idle_ms,
            "orders": orders, "runs": runs, "summary_medians": summaries,
        }, indent=2, allow_nan=False))
    except (OSError, ValueError, KeyError, subprocess.SubprocessError) as error:
        print(f"ERROR: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
