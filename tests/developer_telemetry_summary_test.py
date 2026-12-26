import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

SPEC = importlib.util.spec_from_file_location(
    "summary",
    Path(__file__).resolve().parents[1] / "scripts/summarize_developer_telemetry.py",
)
summary = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(summary)


class DeveloperTelemetrySummaryTest(unittest.TestCase):
    def test_combines_intervals_without_mixing_presenters(self):
        header = {"schema": summary.SCHEMA, "type": "header"}
        records = [header]
        for tid, count, us in ((10, 600, 10000), (11, 200, 5000), (10, 600, 10000)):
            records.append(
                {
                    "schema": summary.SCHEMA,
                    "type": "sample",
                    "window_ns": 5_000_000_000,
                    "frames": {"primary_tid": tid, "primary_interval_us": [us] * count},
                }
            )
        result = summary.summarize(records)
        self.assertEqual(result["primary_presenter_tid"], 10)
        self.assertEqual(result["primary_frames"]["intervals"], 1200)
        self.assertEqual(result["primary_frames"]["fps"], 100)
        self.assertEqual(result["primary_frames"]["low_0_1pct"], 100)
        self.assertFalse(result["finished"])

    def test_small_capture_has_no_unreliable_low(self):
        result = summary.frame_stats([10000] * 20)
        self.assertNotIn("low_1pct", result)
        self.assertNotIn("low_0_1pct", result)

    def test_truncated_last_line_survives_but_bad_complete_record_fails(self):
        with tempfile.TemporaryDirectory() as folder:
            path = Path(folder) / "telemetry.jsonl"
            header = {"schema": summary.SCHEMA, "type": "header"}
            path.write_bytes(json.dumps(header).encode() + b"\n{")
            self.assertEqual(summary.read_capture(path), [header])
            path.write_bytes(json.dumps(header).encode() + b"\n{}\n")
            with self.assertRaises(ValueError):
                summary.read_capture(path)


if __name__ == "__main__":
    unittest.main()
