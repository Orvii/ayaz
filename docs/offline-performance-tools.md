# Offline performance tools

These tools do not launch Ayaz or Roblox, update settings, or upload data.
Keep input traces, manifests, and local reports private. Review output before
sharing, and do not commit raw captures or generated reports.

| Task | Tool | What it establishes |
| --- | --- | --- |
| [Hardware and display advisory](hardware-advisory.md) | `scripts/hardware_advisory.py` | One-shot local hardware snapshot and starting recommendations; no automatic tuning. |
| [Repeated Vulkan profile trials](repeated-profile-trials.md) | `scripts/compare_profile_trials.py` | Compares matched completed Vulkan traces; does not collect them. |
| [OpenGL engine-pump A/B](engine-pump-ab.md) | `scripts/compare_engine_pump_runs.py` | Summarizes present-window maxima from completed session logs, not per-frame percentiles. |
| [Edge evidence checks](performance-edge-evidence.md) | `scripts/check_performance_edge_fixture.py` | Checks small fixtures for worker-count and ETC2 route consistency; does not verify their provenance. |
| [Host allocator A/B](host-allocator-ab.md) | `scripts/run_host_allocator_ab.py` | Benchmarks a standalone allocation workload; does not measure gameplay or change its allocator. |

Start with the [benchmarking guide](BENCHMARKING.md) for matched conditions
and interpretation. Report what each observation actually measures.
