#!/usr/bin/env python3
"""Compare Mesa cache modes using only newly created synthetic cache files."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def eviction_hints(root):
    count = size = 0
    for path in sorted(root.rglob("*")):
        if path.is_symlink() or not path.is_file():
            continue
        with path.open("rb") as file:
            os.fsync(file.fileno())
            os.posix_fadvise(file.fileno(), 0, 0, os.POSIX_FADV_DONTNEED)
            count += 1
            size += os.fstat(file.fileno()).st_size
    print("fixture eviction hints", count, size, flush=True)


def main():
    if len(sys.argv) != 3:
        raise SystemExit("usage: gles_shader_cache_disk_trial.py BENCH CACHE_PARENT")
    bench = Path(sys.argv[1]).resolve(strict=True)
    parent = Path(sys.argv[2]).resolve(strict=True)
    # Always create an owned, unique subtree; never walk the real Mesa cache.
    with tempfile.TemporaryDirectory(prefix="ayaz-shader-probe.", dir=parent) as temp:
        root = Path(temp)
        print("synthetic cache parent:", parent, flush=True)
        for pair in range(1, 4):
            for mode in ("multi", "db"):
                cache = root / f"{pair}-{mode}"
                cache.mkdir()
                env = dict(os.environ, EGL_PLATFORM="surfaceless",
                           MESA_SHADER_CACHE_DIR=str(cache),
                           MESA_SHADER_CACHE_DISABLE="false",
                           MESA_SHADER_CACHE_SHOW_STATS="true",
                           MESA_DISK_CACHE_DATABASE=str(int(mode == "db")),
                           MESA_DISK_CACHE_MULTI_FILE=str(int(mode == "multi")),
                           MESA_DISK_CACHE_SINGLE_FILE="0")
                for state in ("populate", "eviction-hints", "warm-pages"):
                    print(pair, mode, state, flush=True)
                    if state == "eviction-hints":
                        eviction_hints(cache)
                    subprocess.run([str(bench), "default"], env=env,
                                   check=True, timeout=35)


if __name__ == "__main__":
    main()
