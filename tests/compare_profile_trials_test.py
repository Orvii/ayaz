#!/usr/bin/env python3
# Copyright 2026 Mocktail Project Authors
# Licensed under the Apache License, Version 2.0.

from __future__ import annotations

import contextlib
import copy
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).parents[1] / "scripts/compare_profile_trials.py"
SPEC = importlib.util.spec_from_file_location("compare_profile_trials", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
compare = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = compare
SPEC.loader.exec_module(compare)


def event(ts, interval, name=compare.FRAME, pid=10, tid=11):
    return {"name": name, "ph": "C", "ts": ts, "pid": pid, "tid": tid,
            "args": {"value": interval}}


def trace(interval=10, start=5_000_000, full=False):
    result = [{"name": "PRIVATE_UNKNOWN_EVENT", "ph": "X"}]
    step = int(interval * 1000)
    for ts in range(start, start + 41_000_001, step):
        result.append(event(ts, interval))
        if full:
            result.append(event(ts, interval * 1.25, compare.CPU))
    return result


def manifest():
    controls = {key: "PRIVATE_CONTROL" for key in compare.TEXT_FIELDS}
    controls.update(backend="vulkan", refresh_hz=99.65, game_cap_fps=120,
                    host_cap_fps=0, vsync=False, pump_eligible=False)
    return {
        "version": 1, "factor": "sharing", "trace_mode": "frames-only",
        "warmup_s": 10, "duration_s": 30, "hitch_ms": 15,
        "p99_floor_ms": 2, "runs": [
            {"arm": arm, "trace": f"PRIVATE_TRACE_{index}.json", "scene_offset_s": 0,
             "completed": True, "ac_power": True, "throttled": False, "disturbed": False,
             "controls": dict(controls, sharing=arm == "B")}
            for index, arm in enumerate("ABBABAAB")],
    }


class TrialTraceTest(unittest.TestCase):
    def test_window_uses_whole_intervals_and_time_weighted_cpu(self):
        values = compare.extract_trial(trace(16, full=True), 10, 30, 16, True)
        self.assertEqual(values.frames, 1875)
        self.assertEqual(values.metrics, (16, 16, 16, 100, 62.5, 16, 125))
        # Boundary crosses both ends at this cadence. Intervals are not clipped.
        self.assertEqual(compare.extract_trial(trace(17), 10, 30, 50, False).frames,
                         1763)

    def test_quantiles_hitches_and_lows_follow_distinct_definitions(self):
        values = [10] * 944 + [20] * 45 + [30] * 10 + [40]
        rows = [event(0, 1), event(10_000_000, 10000)]
        ts = 10_000_000
        for value in values:
            ts += value * 1000
            rows.append(event(ts, value))
        rows.append(event(21_100_000, (21_100_000 - ts) / 1000))
        # The large final interval is outside the selected window.
        actual = compare.extract_trial(list(reversed(rows)), 10, 11, 20, False)
        self.assertEqual(actual.frames, 1000)
        self.assertEqual(actual.metrics[:4], (10, 20, 30, 5.6))
        self.assertAlmostEqual(actual.metrics[4], 1000 / 31)
        self.assertEqual(actual.metrics[5], 40)

    def test_warmup_and_boundary_crossers_are_excluded(self):
        rows = trace(17)
        rows[2]["args"]["value"] = 900  # Before the observation; not used.
        expected = compare.extract_trial(trace(17), 10, 30, 50, False)
        self.assertEqual(compare.extract_trial(rows, 10, 30, 50, False), expected)

    def test_late_scene_offset_needs_enough_trace(self):
        with self.assertRaisesRegex(compare.InputError, "full observation"):
            compare.extract_trial(trace(), 12, 30, 50, False)

    def test_absent_tail_sample_resolution_is_rejected(self):
        with self.assertRaisesRegex(compare.InputError, "at least 1000"):
            compare.extract_trial(trace(40), 10, 30, 50, False)

    def test_mostly_complete_run_cannot_hide_a_long_boundary_stall(self):
        rows = [item for item in trace() if item.get("ts", 0) < 43_000_000]
        rows.append(event(45_100_000, 2110))
        with self.assertRaisesRegex(compare.InputError, "95% coverage"):
            compare.extract_trial(rows, 10, 30, 50, False)

    def test_a_missing_frame_or_duplicate_timestamp_is_rejected(self):
        rows = trace()
        removed = rows.pop(1011)
        with self.assertRaisesRegex(compare.InputError, "missing or inconsistent"):
            compare.extract_trial(rows, 10, 30, 50, False)
        rows.extend([removed, removed])
        with self.assertRaisesRegex(compare.InputError, "duplicate"):
            compare.extract_trial(rows, 10, 30, 50, False)

    def test_wrong_shape_mixed_streams_missing_cpu_and_trace_mode(self):
        rows = trace()
        rows[1011]["tid"] = 99
        for entries, full, message in (
            ({"traceEvents": rows}, False, "event array"),
            ([{"ph": "C", "name": "worst_ms"}], False, "no frame interval"),
            (rows, False, "mixed present streams"),
            (trace(), True, "missing matched process CPU"),
            (trace(full=True), False, "incompatible with frames-only"),
        ):
            with self.subTest(message=message):
                with self.assertRaisesRegex(compare.InputError, message):
                    compare.extract_trial(entries, 10, 30, 50, full)

    def test_bad_frame_values_and_timestamps_are_rejected(self):
        for value in [True, float("nan"), float("inf"), -2, 0, "16"]:
            with self.subTest(value=value):
                with self.assertRaisesRegex(compare.InputError, "invalid per-present"):
                    compare.extract_trial([event(100, value)], 10, 30, 50, False)
        with self.assertRaisesRegex(compare.InputError, "invalid per-present"):
            compare.extract_trial([event(100.0, 5)], 10, 30, 50, False)


class TrialComparisonTest(unittest.TestCase):
    def test_manifest_rejects_guards_and_confounds(self):
        valid = manifest()
        compare.validate_manifest(valid)
        invalid = [
            ({"warmup_s": 9}, {}, {}, "warmup"),
            ({"duration_s": 29}, {}, {}, "observation"),
            ({"runs": valid["runs"][:4]}, {}, {}, "2–10"),
            ({}, {"completed": False}, {}, "completion"),
            ({}, {"ac_power": False}, {}, "power"),
            ({}, {"throttled": True}, {}, "thermal"),
            ({}, {"disturbed": None}, {}, "disturbance"),
            ({}, {}, {"driver": "different"}, "confounded control.*driver"),
            ({}, {}, {"vsync": 0}, "verified boolean"),
            ({}, {}, {"backend": "opengl"}, "Vulkan"),
            ({}, {}, {"game_cap_fps": -1}, "invalid cap"),
            ({}, {}, {"sharing": True}, "factor changed within an arm"),
            ({}, {}, {"build": "unknown"}, "invalid control: build"),
        ]
        for top, run, controls, message in invalid:
            with self.subTest(message=message):
                data = copy.deepcopy(valid)
                data["runs"][0].update(run)
                data["runs"][0]["controls"].update(controls)
                data.update(top)
                with self.assertRaisesRegex(compare.InputError, message):
                    compare.validate_manifest(data)

    def test_an_unbalanced_order_or_no_factor_change_is_rejected(self):
        data = manifest()
        data["runs"][2], data["runs"][3] = data["runs"][3], data["runs"][2]
        with self.assertRaisesRegex(compare.InputError, "ABBA or BAAB"):
            compare.validate_manifest(data)
        data = manifest()
        for run in data["runs"]:
            run["controls"]["sharing"] = False
        with self.assertRaisesRegex(compare.InputError, "does not change"):
            compare.validate_manifest(data)

    def test_pump_factor_requires_unthrottled_exercised_hook(self):
        data = manifest()
        data["factor"] = "pump_rest"
        for run in data["runs"]:
            run["controls"].update(sharing=True, present_policy="fifo",
                                   pump_rest="spin" if run["arm"] == "A" else "sleep")
        with self.assertRaisesRegex(compare.InputError, "exercised rest path"):
            compare.validate_manifest(data)
        for run in data["runs"]:
            run["controls"].update(present_policy="unthrottled", pump_eligible=True)
        compare.validate_manifest(data)

    def test_decision_uses_run_variance_and_paired_directions_not_frame_counts(self):
        for p99_values, message in (
            ([10, 15, 15, 10, 15, 10, 10, 15], "Consistent difference"),
            ([10, 11, 18, 10, 18, 10, 10, 15], "No meaningful difference"),
            ([10, 15, 15, 10, 15, 10, 13, 15], "Inconclusive"),
        ):
            with self.subTest(message=message):
                trials = [compare.Trial(1000 * index, (9, 9, p99, 0, 99, 50))
                          for index, p99 in enumerate(p99_values, 1)]
                output = compare.render(manifest(), trials)
                self.assertIn(message, output)
                self.assertIn("Cap/VSync flagged", output)
                self.assertIn("no statistical confidence or causality", output)
        self.assertIn("+5.0, +5.0, +5.0, +2.0", output)

    def test_cli_is_path_safe_and_refuses_duplicate_capture_copies(self):
        with tempfile.TemporaryDirectory(prefix="PRIVATE_BENCH_") as directory:
            path = Path(directory) / "PRIVATE_MANIFEST.json"
            data = manifest()
            path.write_text(json.dumps(data))
            for index, run in enumerate(data["runs"]):
                frames = trace(10 if run["arm"] == "A" else 16,
                               start=5_000_000 + index * 50_000_000)
                (path.parent / run["trace"]).write_text(json.dumps(frames))
            output = io.StringIO()
            with contextlib.redirect_stdout(output):
                self.assertEqual(compare.main([str(path)]), 0)
            self.assertIn("Consistent difference", output.getvalue())
            self.assertIn("| A median | 10.0 | 10.0 | 10.0 |", output.getvalue())
            self.assertNotIn("PRIVATE_", output.getvalue())

            duplicate = path.parent / data["runs"][1]["trace"]
            duplicate.write_bytes((path.parent / data["runs"][0]["trace"]).read_bytes())
            error = io.StringIO()
            with contextlib.redirect_stderr(error):
                self.assertEqual(compare.main([str(path)]), 2)
            self.assertIn("run 2: duplicate capture", error.getvalue())
            self.assertNotIn("PRIVATE_", error.getvalue())

    def test_cli_rejects_non_regular_and_malformed_input_without_leaking_paths(self):
        with tempfile.TemporaryDirectory() as directory:
            fifo = Path(directory) / "PRIVATE_FIFO"
            os.mkfifo(fifo)
            for path in (fifo, fifo.parent, fifo.with_suffix(".missing")):
                error = io.StringIO()
                with self.subTest(path=path), contextlib.redirect_stderr(error):
                    self.assertEqual(compare.main([str(path)]), 2)
                self.assertNotIn(str(path), error.getvalue())
            raw = fifo.with_suffix(".json")
            raw.write_text("PRIVATE_INCOMPLETE_JSON")
            with self.assertRaisesRegex(compare.InputError, "could not read valid local JSON"):
                compare.compare(raw)


if __name__ == "__main__":
    unittest.main()
