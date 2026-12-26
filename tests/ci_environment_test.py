"""Exercise the shared CI launcher without a Docker daemon."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
SCRIPT = ROOT / "scripts" / "test-ci.sh"
IMAGE = "sha256:" + "a" * 64


class CIEnvironmentTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="ayaz-ci-launcher-")
        self.addCleanup(self.temp.cleanup)
        path = Path(self.temp.name)
        self.log = path / "calls.jsonl"
        docker = path / "docker"
        docker.write_text(
            "#!/usr/bin/env python3\n"
            "import json, os, pathlib, sys\n"
            "args = sys.argv[1:]\n"
            "with open(os.environ['AYAZ_CI_MOCK_LOG'], 'a') as log:\n"
            "    log.write(json.dumps(args) + '\\n')\n"
            "if args[0] == 'build':\n"
            "    pathlib.Path(args[args.index('--iidfile') + 1]).write_text("
            + repr(IMAGE) + ")\n"
            "elif args[:2] == ['image', 'inspect']:\n"
            "    print(" + repr(IMAGE) + ")\n"
            "elif args[0] == 'run':\n"
            "    sys.exit(int(os.environ.get('AYAZ_CI_MOCK_EXIT', '0')))\n",
            encoding="utf-8",
        )
        docker.chmod(0o755)
        self.env = dict(os.environ, PATH=str(path) + os.pathsep + os.environ["PATH"],
                        AYAZ_CI_MOCK_LOG=str(self.log))

    def invoke(self, *args, exit_code=0):
        result = subprocess.run(["bash", str(SCRIPT), *args], cwd=ROOT,
                                env=dict(self.env, AYAZ_CI_MOCK_EXIT=str(exit_code)),
                                capture_output=True, text=True, timeout=20)
        calls = ([json.loads(line) for line in self.log.read_text().splitlines()]
                 if self.log.exists() else [])
        return result, calls

    def test_native_low_profile_uses_exact_built_image(self):
        result, calls = self.invoke()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual([c[0] for c in calls], ["info", "build", "image", "run"])
        self.assertEqual(calls[1][calls[1].index("--target") + 1], "native")
        run = calls[-1]
        self.assertIn(IMAGE, run)
        self.assertEqual(run[run.index("--user") + 1], f"{os.getuid()}:{os.getgid()}")
        self.assertEqual(run[run.index("--jobs") + 1], "2")
        self.assertEqual(run[run.index("--test-jobs") + 1], "1")
        self.assertEqual(run[run.index("--timeout") + 1], "120")
        self.assertIn("--init", run)
        self.assertNotIn("--privileged", run)
        self.assertNotIn("--device", run)
        self.assertNotIn("/dev/dri", " ".join(run))

    def test_contracts_image_and_ci_profile(self):
        result, calls = self.invoke("--suite", "contracts", "--profile", "ci")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(calls[1][calls[1].index("--target") + 1], "contracts")
        run = calls[-1]
        self.assertEqual(run[run.index("--jobs") + 1], "4")
        self.assertEqual(run[run.index("--test-jobs") + 1], "4")

    def test_existing_image_and_failed_test_exit_propagation(self):
        result, calls = self.invoke("--image", IMAGE, "--vr", "ON",
                                    "--jobs", "1", "--timeout", "300", "--filter", "Jni", exit_code=7)
        self.assertEqual(result.returncode, 7)
        self.assertEqual([c[0] for c in calls], ["info", "image", "run"])
        run = calls[-1]
        self.assertEqual(run[run.index("--vr") + 1], "ON")
        self.assertEqual(run[run.index("--jobs") + 1], "1")
        self.assertEqual(run[run.index("--filter") + 1], "Jni")
        self.assertEqual(run[run.index("--timeout") + 1], "300")

    def test_bad_arguments_fail_before_docker(self):
        for args in [("--jobs", "0"), ("--suite", "hardware"),
                     ("--vr", "maybe"), ("--jobs",), ("--unknown",), ("--timeout", "0"),
                     ("--suite", "contracts", "--filter", "Foo")]:
            with self.subTest(args=args):
                result, calls = self.invoke(*args)
                self.assertNotEqual(result.returncode, 0)
                self.assertEqual(calls, [])


if __name__ == "__main__":
    unittest.main()
