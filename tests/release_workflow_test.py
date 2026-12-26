"""Run the release workflow's tag gate in disposable Git repositories."""
import os
from pathlib import Path
import re
import subprocess
import tempfile
import textwrap
import unittest

ROOT = Path(__file__).resolve().parents[1]
WORKFLOW = ROOT / ".github" / "workflows" / "release.yml"


class ReleaseWorkflowTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        # Use the actual Bash body from this single-job workflow without adding
        # a YAML dependency to repository contracts. Fail if the layout changes.
        cls.steps = re.split(r"(?m)^      - name: ", WORKFLOW.read_text())[1:]
        cls.gate = cls.steps[1]
        cls.gate_body = textwrap.dedent(cls.gate.partition("        run: |\n")[2])

    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix="ayaz-release-gate-")
        self.addCleanup(temp.cleanup)
        self.repo = Path(temp.name)
        self.env = dict(os.environ, GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        for name in self.git("rev-parse", "--local-env-vars").stdout.splitlines():
            self.env.pop(name, None)
        self.env.update(GIT_CONFIG_NOSYSTEM="1", GIT_CONFIG_GLOBAL=os.devnull)
        self.git("init", "--quiet", "--initial-branch=main")
        scripts = self.repo / "scripts"
        scripts.mkdir()
        (scripts / "check_release_tag.sh").write_bytes(
            (ROOT / "scripts" / "check_release_tag.sh").read_bytes()
        )
        (self.repo / "CMakeLists.txt").write_text("project(Ayaz\n  VERSION 1.2.3\n)\n")
        self.git("add", ".")
        self.git("commit", "--quiet", "-m", "release commit")
        self.release = self.git("rev-parse", "HEAD").stdout.strip()
        self.git("commit", "--quiet", "--allow-empty", "-m", "later main commit")
        self.git("update-ref", "refs/remotes/origin/main", "HEAD")
        self.git("checkout", "--quiet", "--detach", self.release)

    def git(self, *args):
        return subprocess.run(
            ["git", "-c", "user.name=Release test", "-c", "user.email=test@example.invalid",
             "-c", "commit.gpgsign=false", "-c", "tag.gpgsign=false", *args],
            cwd=self.repo, env=self.env, capture_output=True, text=True, check=True, timeout=10,
        )

    def run_gate(self, tag, *, ref=None, sha=None):
        before = self.git("show-ref", "--heads").stdout
        result = subprocess.run(
            ["bash", "-c", self.gate_body], cwd=self.repo, capture_output=True, text=True, timeout=10,
            env=dict(self.env, GITHUB_REF=ref or f"refs/tags/{tag}", GITHUB_REF_NAME=tag,
                     GITHUB_SHA=sha or self.release),
        )
        self.assertEqual(self.git("show-ref", "--heads").stdout, before)
        return result

    def rejects(self, result, diagnostic):
        self.assertNotEqual(result.returncode, 0)
        self.assertIn(diagnostic, result.stderr)

    def test_gate_precedes_all_release_steps(self):
        self.assertTrue(self.steps[0].startswith("Check out source\n        uses: actions/checkout@"))
        self.assertIn("          fetch-depth: 0\n", self.steps[0])
        self.assertNotIn("        run:", self.steps[0])
        self.assertTrue(self.gate.startswith("Validate release tag\n        shell: bash\n        run: |\n"))
        self.assertTrue(self.gate_body.startswith("set -Eeuo pipefail\n"))
        self.assertIn('bash scripts/check_release_tag.sh "$GITHUB_REF_NAME" refs/remotes/origin/main',
                      self.gate_body)
        later = "".join(self.steps[2:])
        self.assertIn("git update-ref refs/heads/main HEAD\n", later)
        self.assertNotRegex(later, r"(?m)^        (if|continue-on-error):")

    def test_accepts_matching_lightweight_and_annotated_tags_on_main(self):
        self.git("tag", "v1.2.3")
        result = self.run_gate("v1.2.3")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.git("tag", "-f", "-a", "v1.2.3", "-m", "annotated release")
        tag_object = self.git("rev-parse", "refs/tags/v1.2.3").stdout.strip()
        result = self.run_gate("v1.2.3", sha=tag_object)
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_rejects_bad_versions(self):
        for tag in ("v1.2.4", "v1.2.3-ayaz.1", "1.2.3"):
            with self.subTest(tag=tag):
                self.git("tag", tag)
                self.rejects(self.run_gate(tag), "does not match CMakeLists.txt VERSION 1.2.3")

    def test_rejects_unmerged_commit_even_if_on_local_main(self):
        self.git("commit", "--quiet", "--allow-empty", "-m", "not on origin/main")
        self.git("update-ref", "refs/heads/main", "HEAD")
        self.git("tag", "v1.2.3")
        sha = self.git("rev-parse", "HEAD").stdout.strip()
        self.rejects(self.run_gate("v1.2.3", sha=sha), "not on refs/remotes/origin/main")

    def test_rejects_missing_origin_main(self):
        self.git("update-ref", "-d", "refs/remotes/origin/main")
        self.git("tag", "v1.2.3")
        self.rejects(self.run_gate("v1.2.3"), "not on refs/remotes/origin/main")

    def test_rejects_inconsistent_event_and_checkout(self):
        diagnostic = "the pushed tag and event SHA must identify the checked-out commit"
        self.rejects(self.run_gate("v1.2.3"), diagnostic)
        self.git("tag", "v1.2.3", "refs/remotes/origin/main")
        self.rejects(self.run_gate("v1.2.3"), diagnostic)
        self.git("tag", "-f", "v1.2.3")
        other = self.git("rev-parse", "refs/remotes/origin/main").stdout.strip()
        self.rejects(self.run_gate("v1.2.3", sha=other), diagnostic)
        self.rejects(self.run_gate("v1.2.3", ref="refs/heads/v1.2.3"), diagnostic)


if __name__ == "__main__":
    unittest.main()
