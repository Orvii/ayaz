#!/usr/bin/env python3
"""Normalize tracked source mtimes only in a clean hosted CI checkout.

Exact-commit build-directory caches need stable dependency timestamps.
Do not use on a developer worktree or for cross-commit build restores.
"""
import os
from pathlib import Path
import stat
import subprocess


def git(*args):
    return subprocess.check_output(["git", *args])


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("source mtime normalization is for hosted CI only")
    root = Path(os.fsdecode(git("rev-parse", "--show-toplevel").rstrip(b"\n")))
    if Path.cwd() != root:
        raise SystemExit("run from the repository root")
    if git("status", "--porcelain", "--untracked-files=normal"):
        raise SystemExit("source checkout is not clean")
    if any(line.startswith((b"-", b"+", b"U"))
           for line in git("submodule", "status", "--recursive").splitlines()):
        raise SystemExit("submodule checkout differs from the commit")

    # The exact cache key includes the commit. Use its timestamp, not the
    # time of the runner checkout; preserve symlinks and never follow them.
    timestamp_ns = int(git("show", "-s", "--format=%ct", "HEAD")) * 10**9
    count = 0
    for entry in git("ls-files", "--recurse-submodules", "-z").split(b"\0"):
        if not entry:
            continue
        path = root / os.fsdecode(entry)
        mode = path.lstat().st_mode
        if not (stat.S_ISREG(mode) or stat.S_ISLNK(mode)):
            raise SystemExit(f"unexpected tracked file type: {path.name}")
        os.utime(path, ns=(timestamp_ns, timestamp_ns), follow_symlinks=False)
        count += 1
    if git("status", "--porcelain", "--untracked-files=normal"):
        raise SystemExit("source checkout changed during normalization")
    print(f"Normalized timestamps of {count} tracked files")


if __name__ == "__main__":
    main()
