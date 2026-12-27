#!/usr/bin/env python3
# Copyright 2026 Mocktail Project Authors
# Licensed under the Apache License, Version 2.0.

import hashlib
import json
from pathlib import Path
import tempfile
import unittest

from compare_profile_trials_test import compare, manifest, trace


class DuplicateJsonKeysTest(unittest.TestCase):
    def test_manifest_rejects_contradictory_completion(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "manifest.json"
            raw = json.dumps(manifest()).replace(
                '"completed": true', '"completed": false, "completed": true', 1
            )
            path.write_text(raw, encoding="utf-8")
            with self.assertRaisesRegex(compare.InputError, "^duplicate JSON object key$"):
                compare.compare(path)

    def test_trace_rejects_duplicate_counter_value(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            data = manifest()
            path = root / "manifest.json"
            path.write_text(json.dumps(data), encoding="utf-8")
            raw = json.dumps(trace()).replace(
                '"value": 10', '"value": 900, "value": 10', 1
            )
            (root / data["runs"][0]["trace"]).write_text(raw, encoding="utf-8")
            with self.assertRaisesRegex(compare.InputError, "^run 1: duplicate JSON object key$"):
                compare.compare(path)

    def test_identical_duplicate_and_private_key_are_rejected_without_echo(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            path.write_text('{"PRIVATE_KEY": 1, "PRIVATE_KEY": 1}', encoding="utf-8")
            with self.assertRaisesRegex(compare.InputError, "^duplicate JSON object key$"):
                compare.read_json(path, 1024)

    def test_distinct_objects_and_original_digest_are_preserved(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "input.json"
            raw = b'[{"value": 1}, {"value": 2}]'
            path.write_bytes(raw)
            self.assertEqual(compare.read_json(path, 1024),
                             ([{"value": 1}, {"value": 2}], hashlib.sha256(raw).digest()))


if __name__ == "__main__":
    unittest.main()
