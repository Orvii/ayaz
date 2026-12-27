#!/usr/bin/env python3
"""Check synthetic or sanitized observation records, without collecting them."""

import argparse
import json
import sys


def read_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate field")
        result[key] = value
    return result


def require_fields(record, *fields):
    if not isinstance(record, dict) or record.keys() != set(fields):
        raise ValueError("unexpected or missing fields")


def count(value):
    if type(value) is not int or not 0 <= value <= 1_000_000:
        raise ValueError("invalid count")
    return value


def boolean(value):
    if type(value) is not bool:
        raise ValueError("invalid boolean")
    return value


def check_workers(data):
    require_fields(data, "kind", "synthetic", "baseline", "comparison", "target")
    synthetic = boolean(data["synthetic"])
    baseline = data["baseline"]
    comparison = data["comparison"]
    target = data["target"]
    if not isinstance(baseline, list) or len(baseline) < 2:
        raise ValueError("at least two baseline samples required")
    baseline = [count(value) for value in baseline]
    result = {"baseline_min": min(baseline), "baseline_max": max(baseline)}
    if not synthetic:
        if comparison is not None or target is not None:
            raise ValueError("live worker comparison is not supported")
        return False, {"status": "baseline-only", **result}
    if not isinstance(comparison, list) or len(comparison) != len(baseline):
        raise ValueError("synthetic counts must use equal-length windows")
    comparison = [count(value) for value in comparison]
    target = count(target)
    return True, {
        "status": "synthetic-only",
        **result,
        "synthetic_target": target,
        "comparison_min": min(comparison),
        "comparison_max": max(comparison),
        "target_sample_matches": sum(value == target for value in comparison),
        "samples": len(comparison),
    }


def check_texture_run(run):
    require_fields(run, "arm", "host_etc2", "ayaz_emulated", "etc2_images",
                   "bc_preferred", "bc_allocs")
    arm = run["arm"]
    if arm not in ("A", "B", "C"):
        raise ValueError("invalid arm")
    host = boolean(run["host_etc2"])
    emulated = boolean(run["ayaz_emulated"])
    images = count(run["etc2_images"])
    preferred = run["bc_preferred"]
    if preferred is not None:
        boolean(preferred)
    allocs = run["bc_allocs"]
    if allocs is not None:
        count(allocs)
    if allocs is not None and allocs > images:
        raise ValueError("BC image count exceeds observed ETC2 image count")
    if images == 0:
        return "no-etc2-texture-use"
    if arm == "C":
        if not host or emulated or preferred is not None or allocs is not None:
            return "host-route-mismatch"
    else:
        expected_preference = arm == "A"
        if host or not emulated or preferred != expected_preference:
            return "ayaz-route-mismatch"
        if allocs is None:
            return "bc-format-coverage-missing"
        if arm == "A" and allocs == 0:
            return "no-bc-allocations-observed"
        if arm == "B" and allocs != 0:
            return "bc-fallback-or-route-mismatch"
    return "consistent"


def check_textures(data):
    require_fields(data, "kind", "synthetic", "runs")
    synthetic = boolean(data["synthetic"])
    runs = data["runs"]
    if not isinstance(runs, list) or len(runs) != 4:
        raise ValueError("exactly four counterbalanced runs required")
    reasons = [check_texture_run(run) for run in runs]
    first, second, third, last = (run["arm"] for run in runs)
    if not (first == last and second == third and first != second):
        raise ValueError("runs must form one counterbalanced pair")
    consistent = all(reason == "consistent" for reason in reasons)
    return consistent, {
        "status": "route-consistent" if consistent else "route-unverified",
        "synthetic": synthetic,
        "runs": [{"arm": arm, "route": reason}
                 for arm, reason in zip((first, second, third, last), reasons)],
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixture", help="sanitized JSON observation record")
    args = parser.parse_args()
    try:
        with open(args.fixture, "rb") as fixture:
            payload = fixture.read(65_537)
        if len(payload) > 65_536:
            raise ValueError("record exceeds size limit")
        data = json.loads(payload, object_pairs_hook=read_object)
        if not isinstance(data, dict):
            raise ValueError("record must be an object")
        if data.get("kind") == "workers":
            consistent, report = check_workers(data)
        elif data.get("kind") == "etc2":
            consistent, report = check_textures(data)
        else:
            raise ValueError("unknown record kind")
    except (OSError, ValueError, RecursionError):
        # Do not echo file paths, keys, source lines, or unexpected values.
        print("Invalid fixture: see the performance edge evidence schema.", file=sys.stderr)
        return 2
    print(json.dumps(report, sort_keys=True))
    return 0 if consistent else 1


if __name__ == "__main__":
    raise SystemExit(main())
