#!/usr/bin/env python3
# Copyright 2026 Mocktail Project Authors
# Licensed under the Apache License, Version 2.0.

import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).parents[1] / "scripts/compare_engine_pump_runs.py"
SPEC = importlib.util.spec_from_file_location("compare_engine_pump_runs", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
probe = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = probe
SPEC.loader.exec_module(probe)


def fixture(mode="spin", commit="96649e1f56a0", dirty="", swap=0,
            gaps=(0, 600, 16, 120, 400, 401, 100, 999)):
    lines = [
        f'[nightcap] version=1 commit={commit}{dirty} build=Release compiler="GCC"',
        '[nightcap] cpu="test" threads=2 ram=8 gpu="test" gpu_driver="test" display=wayland graphics=opengl',
        '  [runtime] frame-rate mode=unlimited scheduler_target=240 vsync=off',
        '  [window] OpenGL ES context version=3.2',
        f'  [main] engine pump rest: {mode} (MOCKTAIL_ENGINE_PUMP_REST=sleep|tpause|mwaitx|spin)',
        f'  [window] present_mode=unthrottled swap_interval={swap}',
        'unrelated PRIVATE_TOKEN_DO_NOT_EXPORT /home/private/file',
    ]
    for i, gap in enumerate(gaps):
        lines.append(f"  [perf] present_sample frame={1+i*300} monotonic_ns={1_000_000_000+i*5_000_000_000} worst_ms={gap:.1f}")
    return "\n".join(lines) + "\n"


class PumpComparisonTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.spin = self.write("spin.log", fixture())
        self.sleep = self.write("sleep.log", fixture(mode="sleep"))

    def write(self, name, contents):
        path = self.root / name
        path.write_text(contents)
        return path

    def test_excludes_warmup_and_boundary_windows(self):
        run = probe.read_run(self.spin, "spin", 5, 25)
        self.assertEqual(run["observed_seconds"], 25)
        self.assertEqual(run["windows"], 5)
        self.assertEqual(run["presents_per_second"], 60)
        self.assertEqual(run["worst_observed_gap_ms"], 401)
        self.assertEqual(run["median_window_max_ms"], 120)
        self.assertEqual(run["windows_over_100ms"], 3)
        self.assertEqual(run["windows_over_400ms"], 1)
        self.assertAlmostEqual(run["windows_over_100ms_per_min"], 7.2)

    def test_partial_windows_report_coverage(self):
        run = probe.read_run(self.spin, "spin", 1, 25)
        self.assertEqual(run["coverage"], 0.8)
        self.assertEqual(run["observed_seconds"], 20)

    def test_rejects_low_coverage(self):
        with self.assertRaisesRegex(ValueError, "80%"):
            probe.read_run(self.spin, "spin", 1, 23)

    def test_rejects_short_session(self):
        with self.assertRaisesRegex(ValueError, "ends before"):
            probe.read_run(self.spin, "spin", 5, 40)

    def test_rejects_wrong_rest_mode(self):
        with self.assertRaisesRegex(ValueError, "pair label"):
            probe.read_run(self.spin, "sleep", 5, 25)

    def test_rejects_concatenated_sessions(self):
        path = self.write("concat.log", fixture() + fixture())
        with self.assertRaisesRegex(ValueError, "multiple session metadata"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_truncated_head(self):
        path = self.write("cut.log", fixture().replace("frame=1 monotonic", "frame=2 monotonic"))
        with self.assertRaisesRegex(ValueError, "frame 1"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_dirty_build(self):
        path = self.write("dirty.log", fixture(dirty=" dirty=true"))
        with self.assertRaisesRegex(ValueError, "clean build"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_mixed_commits_or_swap_intervals(self):
        for path in (self.write("other.log", fixture(mode="sleep", commit="123456789abc")),
                     self.write("fifo.log", fixture(mode="sleep", swap=1))):
            with self.assertRaisesRegex(ValueError, "differs"):
                probe.compare([[self.spin, path]], 5, 25)

    def test_rejects_malformed_sample(self):
        path = self.write("bad.log", fixture().replace("worst_ms=120.0", "worst_ms=nan"))
        with self.assertRaisesRegex(ValueError, "invalid present sample"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_fifo_without_waiting(self):
        path = self.root / "pipe.log"
        os.mkfifo(path)
        with self.assertRaisesRegex(ValueError, "regular session log"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_overlong_line(self):
        path = self.write("long.log", fixture() + "a" * (probe.MAX_LINE_BYTES + 1))
        with self.assertRaisesRegex(ValueError, "overlong line"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_incomplete_present_record(self):
        path = self.write("partial.log", fixture().rstrip("\n"))
        with self.assertRaisesRegex(ValueError, "incomplete present"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_non_increasing_sample(self):
        path = self.write("repeat.log", fixture().replace("frame=301", "frame=1"))
        with self.assertRaisesRegex(ValueError, "non-increasing"):
            probe.read_run(path, "spin", 5, 25)

    def test_rejects_missing_context(self):
        path = self.write("nocontext.log", fixture().replace(
            "  [window] OpenGL ES context version=3.2", "context missing"))
        with self.assertRaisesRegex(ValueError, "OpenGL context"):
            probe.read_run(path, "spin", 5, 25)

    def test_missing_swap_policy_is_explicit(self):
        paths = []
        for mode in ("spin", "sleep"):
            paths.append(self.write(mode + "-noswap.log", fixture(mode=mode).replace(
                "  [window] present_mode=unthrottled swap_interval=0", "")))
        result = probe.compare([paths], 5, 25)
        self.assertIsNone(result["build"]["swap_policy"])

    def test_rejects_explicit_present_policy_that_bypasses_pump_rest(self):
        for policy in ("fifo", "mailbox", "vsync"):
            with self.subTest(policy=policy):
                path = self.write("throttled.log", fixture().replace(
                    "present_mode=unthrottled swap_interval=0",
                    f"present_mode={policy} swap_interval=1"))
                with self.assertRaisesRegex(ValueError, "bypasses engine-pump rest"):
                    probe.read_run(path, "spin", 5, 25)

    def test_accepts_immediate_with_egl_swap_fallback(self):
        path = self.write("fallback.log", fixture().replace(
            "present_mode=unthrottled swap_interval=0",
            "present_mode=immediate swap_interval=1 (driver fallback)"))
        result = probe.read_run(path, "spin", 5, 25)
        self.assertEqual(result["build"]["swap_policy"], ["immediate", 1])

    def test_logged_scheduler_config_must_match(self):
        for replacement in ("scheduler_target=60 vsync=off", "scheduler_target=240 vsync=on"):
            with self.subTest(replacement=replacement):
                path = self.write("other-rate.log", fixture(mode="sleep").replace(
                    "scheduler_target=240 vsync=off", replacement))
                with self.assertRaisesRegex(ValueError, "scheduler policy differs"):
                    probe.compare([[self.spin, path]], 5, 25)

    def test_missing_scheduler_record_is_not_proof_of_matching_cap(self):
        paths = [self.write(mode + "-norate.log", fixture(mode=mode).replace(
            "  [runtime] frame-rate mode=unlimited scheduler_target=240 vsync=off\n", ""))
                 for mode in ("spin", "sleep")]
        self.assertIsNone(probe.compare([paths], 5, 25)["build"]["scheduler_policy"])
        with self.assertRaisesRegex(ValueError, "scheduler policy differs"):
            probe.compare([[self.spin, paths[1]]], 5, 25)

    def test_rejects_malformed_or_repeated_scheduler_record(self):
        record = "  [runtime] frame-rate mode=unlimited scheduler_target=240 vsync=off\n"
        for replacement in (record.replace("off", "PRIVATE_TOKEN"), record * 2):
            with self.subTest(replacement=replacement):
                path = self.write("bad-rate.log", fixture().replace(record, replacement))
                with self.assertRaisesRegex(ValueError, "scheduler policy|multiple session metadata"):
                    probe.read_run(path, "spin", 5, 25)

    def test_rejects_reused_log(self):
        with self.assertRaisesRegex(ValueError, "reused"):
            probe.compare([[self.spin, self.sleep], [self.spin, self.sleep]], 5, 25)

    def test_three_pairs_report_medians_without_frame_percentiles(self):
        pairs = [[self.spin, self.sleep]]
        for i in range(2):
            pairs.append([self.write(f"s{i}.log", fixture()),
                          self.write(f"z{i}.log", fixture(mode="sleep"))])
        result = probe.compare(pairs, 5, 25)
        self.assertTrue(result["minimum_three_pairs_met"])
        self.assertEqual(result["pair_count"], 3)
        self.assertEqual(result["median_by_mode"]["sleep"]["presents_per_second"], 60)
        self.assertNotIn("p99", json.dumps(result))
        self.assertNotIn("PRIVATE_TOKEN", json.dumps(result))

    def test_cli_only_emits_allowlisted_aggregates(self):
        run = subprocess.run([sys.executable, str(SCRIPT), "--pair", str(self.spin),
                              str(self.sleep), "--warmup-seconds", "5",
                              "--duration-seconds", "25"], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertFalse(json.loads(run.stdout)["minimum_three_pairs_met"])
        self.assertNotIn(str(self.root), run.stdout)
        self.assertNotIn("PRIVATE_TOKEN", run.stdout)

    def test_cli_invalid_input_fails_without_partial_report(self):
        run = subprocess.run([sys.executable, str(SCRIPT), "--pair", str(self.spin),
                              str(self.spin), "--warmup-seconds", "5",
                              "--duration-seconds", "25"], capture_output=True, text=True)
        self.assertNotEqual(run.returncode, 0)
        self.assertEqual(run.stdout, "")
        self.assertNotIn(str(self.root), run.stderr)


if __name__ == "__main__":
    unittest.main()
